// SPDX-License-Identifier: GPL-2.0-or-later
#include "studio.h"
#include "view.h"
#include "live_config.h"
#include "face_mesh.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#undef GetObject

using namespace view;
using C = Control;

namespace {
using namespace winrt::Windows::Data::Json;
using Status = Tracking::Status;
enum Command {
    Toggle, RefreshDevices, FovDown10, FovDown, FovUp, FovUp10,
    GainDown10, GainDown, GainUp, GainUp10, Invert, Recenter, Begin, Capture, Cancel,
    CopyError, FlipPreview, CameraFirst = 100
};

IJsonValue request(const Tracking& t, const char* method, const char* payload = nullptr)
{
    std::unique_ptr<char,decltype(&lyra_backend_string_free)> response{
        lyra_head_tracker_call(t.handle.get(),method,payload),lyra_backend_string_free};
    if (!response) throw std::runtime_error("No response from the head tracker.");
    const auto envelope = JsonObject::Parse(winrt::to_hstring(response.get()));
    if (!envelope.GetNamedBoolean(L"ok"))
        throw std::runtime_error(winrt::to_string(envelope.GetNamedString(L"error")));
    return envelope.GetNamedValue(L"result");
}

std::string settings(const Tracking& t, bool enabled)
{
    JsonObject config;
    config.SetNamedValue(L"enabled",JsonValue::CreateBooleanValue(enabled));
    config.SetNamedValue(L"cameraIndex",JsonValue::CreateNumberValue(t.camera));
    if (!enabled) {
        config.SetNamedValue(L"cameraId",JsonValue::CreateStringValue(t.deviceId));
        config.SetNamedValue(L"flipPreview",JsonValue::CreateBooleanValue(t.flipPreview));
    }
    config.SetNamedValue(L"horizontalFovDeg",JsonValue::CreateNumberValue(t.fov));
    config.SetNamedValue(L"yawMultiplier",JsonValue::CreateNumberValue(t.multiplier));
    config.SetNamedValue(L"invertYaw",JsonValue::CreateBooleanValue(t.invert));
    config.SetNamedValue(L"yawCenterDeg",JsonValue::CreateNumberValue(t.center));
    config.SetNamedValue(L"baseFacingDeg",JsonValue::CreateNumberValue(t.baseFacing));
    return winrt::to_string(config.Stringify());
}

Status trackingStatus(const JsonObject& data)
{
    const auto state = data.GetNamedString(L"state");
    if (state==L"starting") return Status::Starting;
    if (state==L"waiting_for_face") return Status::Waiting;
    if (state==L"low_confidence") return Status::LowConfidence;
    if (state==L"tracking") return Status::Tracking;
    if (state==L"error") throw std::runtime_error(winrt::to_string(data.GetNamedString(L"error")));
    if (state==L"no_camera") {
        // Argus reports null until enumeration succeeds, not a count of zero.
        const auto count = data.GetNamedValue(L"cameraCount",nullptr);
        if (count && count.ValueType()==JsonValueType::Number && count.GetNumber()==0)
            throw std::runtime_error("No webcam detected. Connect a camera and try again.");
        throw std::runtime_error("Cannot open camera. Check the selected device and Windows camera permissions.");
    }
    throw std::runtime_error("Head tracking stopped unexpectedly.");
}

constexpr auto fileName = L"desk-tracking.json";
constexpr auto saveError = L"Could not save tracking settings. Changes apply only to this session.";

template<class Operation>
bool withTracker(Tracking& t, Operation operation)
{
    try {
        operation();
        return true;
    } catch (const std::exception& e) {
        t.stop();
        t.error = winrt::to_hstring(e.what()).c_str();
    } catch (const winrt::hresult_error& e) {
        t.stop();
        t.error = e.message().c_str();
    }
    t.status = Status::Failed;
    return false;
}
}

void Tracking::load()
{
    loaded = true;
    const auto root = live::dataFolder();
    auto file = root/fileName;
    if (!fs::exists(file)) file = root/L"head-tracking.json";
    if (!fs::exists(file)) return;
    std::ifstream in(file,std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read tracking settings.");
    const std::string text{std::istreambuf_iterator<char>(in),{}};
    const auto config = studio::call(nullptr,"head_tracking.normalize_config",text).GetObject();
    camera = int(config.GetNamedNumber(L"cameraIndex"));
    const auto saved = JsonObject::Parse(winrt::to_hstring(text));
    deviceId = saved.GetNamedString(L"cameraId",L"");
    flipPreview = saved.GetNamedBoolean(L"flipPreview",true);
    fov = config.GetNamedNumber(L"horizontalFovDeg");
    multiplier = config.GetNamedNumber(L"yawMultiplier");
    invert = config.GetNamedBoolean(L"invertYaw");
    center = config.GetNamedNumber(L"yawCenterDeg");
    baseFacing = config.GetNamedNumber(L"baseFacingDeg");
}

bool Tracking::save() const
{
    try {
        const auto root = live::dataFolder();
        fs::create_directories(root);
        live::writeAtomic(root/fileName,settings(*this,false));
        return true;
    } catch (const std::exception&) { return false; }
      catch (const winrt::hresult_error&) { return false; }
}

void Tracking::stop()
{
    auto previewDone = stopPreview();
    if (handle) {
        // Release the shared reader before Argus closes the same camera.
        // Joining the backend capture thread must not block the window thread.
        closing = std::async(std::launch::async,[previewDone,tracker=std::move(handle)]() mutable {
            if (previewDone.valid()) previewDone.wait();
            tracker.reset();
        });
    }
    status = Status::Off;
    step = 0;
    hasPose = false;
    hasMesh = false;
    nextPoll = syncAt = 0;
    error.clear();
}

void Tracking::scanDevices()
{
    if (scan.valid()) return;
    scan = std::async(std::launch::async,[] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
        return webcam::enumerate();
    });
    nextScan = GetTickCount64()+5000;
}

std::shared_future<void> Tracking::stopPreview()
{
    previewing = false;
    return preview.stop();
}

void Tracking::sync()
{
    request(*this,"sync",settings(*this,true).c_str());
    status = Status::Starting;
    hasPose = false;
    hasMesh = false;
    syncAt = nextPoll = 0;
    error.clear();
}

void Tracking::recenter(double angle)
{
    request(*this,"clear_calibration");
    center = angle;
    baseFacing = 0;
    error.clear();
    summary.clear();
}

bool Tracking::poll()
{
    const auto data = request(*this,"poll").GetObject();
    status = trackingStatus(data);
    hasMesh = lyra_head_tracker_mesh(handle.get(),mesh.data(),uint32_t(FaceMeshPoints))==FaceMeshPoints;
    if (status==Status::Tracking) {
        const auto pose = data.GetNamedObject(L"pose");
        yaw = pose.GetNamedNumber(L"yaw");
        pitch = pose.GetNamedNumber(L"pitch");
        roll = pose.GetNamedNumber(L"roll");
        rms = pose.GetNamedNumber(L"poseRms");
        hasPose = true;
        if (!step && data.GetNamedBoolean(L"needsCalibration")) {
            recenter(yaw);
            return true;
        }
    }
    return false;
}

bool Tracking::capture()
{
    error.clear();
    if (status!=Status::Tracking) {
        error = L"No reliable pose. Face the camera and press Space again.";
        return false;
    }
    if (step==1) {
        capturedCenter = yaw;
        ++step;
        return false;
    }
    const double delta = yaw-capturedCenter;
    if (std::abs(delta)<5.) {
        error = L"Turn too small ("+number(L"%+.1f°",delta)+L"). Turn farther and press Space again.";
        return false;
    }
    if (step==2) {
        leftTurn = delta;
        ++step;
        return false;
    }
    if (leftTurn*delta>=0) {
        error = L"Both turns were in the same direction. Turn the other way or restart.";
        return false;
    }
    // HeadCalibration::capture targets 90 degrees on either side of center.
    recenter(capturedCenter);
    // In the room a left turn decreases facing. Cameras can report either sign.
    invert = leftTurn>0;
    multiplier = std::clamp(180./(std::abs(leftTurn)+std::abs(delta)),.25,4.);
    summary = L"Calibrated   /   Left "+number(L"%.1f°",std::abs(leftTurn))+L"   /   Right "+
              number(L"%.1f°",std::abs(delta))+L"   /   Yaw "+number(L"%.2f×",multiplier);
    step = 0;
    return true;
}

double Tracking::facing() const
{
    const double turn = (yaw-center)*multiplier;
    return step ? 0. : std::remainder(baseFacing+(invert ? -turn : turn),360.);
}

void Desk::trackingTick()
{
    auto& t = tracking;
    const auto now = GetTickCount64();
    const bool visible = advanced && page==1 && visibleDesk();
    if (t.closing.valid() && t.closing.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        t.closing.get();
        if (visible) refresh();
    }
    if (visible && t.loaded && now>=t.nextScan) t.scanDevices();
    if (t.scan.valid() && t.scan.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto devices = t.scan.get();
            t.scanError = devices.empty() ? L"No camera detected. Connect a camera and select Refresh." : L"";
            const auto selected = std::find_if(devices.begin(),devices.end(),[&](const auto& d){return d.id==t.deviceId;});
            if (selected==devices.end() && t.active()) {
                t.stop();
                canvas.clearCamera();
                t.status = Status::Failed;
                t.error = L"The selected camera was disconnected. Reconnect it or choose another camera.";
                notify(t.error);
            }
            if (selected!=devices.end()) t.camera = int(selected-devices.begin());
            else if (!t.deviceId.empty() || size_t(t.camera)>=devices.size()) t.camera = 0;
            t.devices = std::move(devices);
            if (t.available()) t.deviceId = t.devices[t.camera].id;
            if (t.devices.empty() && menu==C::CameraMenu) menu = C::None;
        } catch (const winrt::hresult_error& e) { t.scanError = e.message(); }
          catch (const std::exception& e) { t.scanError = winrt::to_hstring(e.what()); }
        if (visible) refresh();
    }
    if (!t.active()) return;
    if (!visible && t.previewing) {
        t.stopPreview();
        canvas.clearCamera();
    }
    if (now<t.nextPoll || now<t.syncAt || (t.syncAt && !t.preview.idle())) return;
    if (!visible && t.step) {
        t.step = 0;
        t.error.clear();
    }
    if (!withTracker(t,[&] {
        if (t.syncAt) t.sync();
        t.nextPoll = now+30;
        if (t.poll() && !t.save()) notify(saveError);
        if (visible && !t.previewing && t.status!=Status::Starting && t.available()) {
            t.preview.start(t.deviceId);
            t.previewing = true;
        }
    })) {
        canvas.clearCamera();
        notify(t.error);
        return;
    }
    if (t.step || t.status==Status::Tracking) followPose(float(t.facing()));
    if (visible) refresh();
}

void Desk::followPose(float angle)
{
    if (!room.trackFacing(angle)) return;
    apply();
    if (!advanced && !mixerView && roomView) refresh();
}

void Desk::trackingSpace()
{
    if (tracking.step) trackingAction(Capture);
}

void Desk::trackingAction(int index)
{
    auto& t = tracking;
    if (index==CopyError) {
        if (!t.displayedError.empty() && copyText(t.displayedError)) notify(L"Camera error copied.");
        return;
    }
    if (index==Toggle && t.active()) {
        t.stop();
        canvas.clearCamera();
        refresh();
        return;
    }
    if (!withTracker(t,[&] {
        bool save = true;
        if (index>=CameraFirst) {
            const int next = index-CameraFirst;
            if (next==t.camera || next>15 || size_t(next)>=t.devices.size() || t.step) return;
            t.camera = next;
            t.deviceId = t.devices[next].id;
            t.error.clear();
        } else switch (index) {
        case RefreshDevices: t.scanDevices(); return;
        case Toggle:
            if (!t.available() || t.closing.valid()) return;
            t.handle.reset(lyra_head_tracker_create());
            if (!t.active()) throw std::runtime_error("Could not create the Argus head tracker.");
            t.sync();
            save = false;
            break;
        case FovDown10: case FovDown: case FovUp: case FovUp10:
            t.fov = std::clamp(t.fov+(index==FovDown10 ? -10 : index==FovDown ? -1 : index==FovUp ? 1 : 10),10.,170.);
            break;
        case GainDown10: case GainDown: case GainUp: case GainUp10:
            t.multiplier = std::clamp(t.multiplier+(index==GainDown10 ? -.5 : index==GainDown ? -.05 : index==GainUp ? .05 : .5),.25,4.);
            t.summary.clear();
            break;
        case Invert: t.invert = !t.invert; break;
        case FlipPreview: t.flipPreview = !t.flipPreview; break;
        case Cancel:
            t.step = 0;
            t.error.clear();
            save = false;
            break;
        case Begin: case Recenter: case Capture:
            if (!t.active() || t.syncAt) return;
            if (index==Begin) {
                t.step = 1;
                t.summary.clear();
                t.error.clear();
                save = false;
            } else {
                // A capture must never use an old pose after losing the face.
                t.poll();
                if (index==Capture) save = t.capture();
                else if (t.status==Status::Tracking) t.recenter(t.yaw);
                else { notify(L"Face the camera before recentering."); return; }
            }
            if (index==Begin || save) followPose(0);
            break;
        default: return;
        }
        if (index>=CameraFirst || (index>=FovDown10 && index<=FovUp10)) {
            // Coalesce quick adjustments before reopening the camera.
            if (t.active()) {
                t.stopPreview();
                canvas.clearCamera();
                t.syncAt = GetTickCount64()+350;
                t.status = Status::Starting;
                t.hasPose = false;
                t.hasMesh = false;
            }
            t.summary.clear();
        }
        if (save && !t.save()) notify(saveError);
    })) notify(t.error);
    refresh();
}

void Desk::cameraMenu()
{
    const int total = int(tracking.devices.size());
    const float left = cameraBox.left, top = cameraBox.bottom+4, w = cameraBox.right-left;
    const int rows = std::min(total,std::max(1,int((height-top-96)/35)));
    const auto list=ui::visibleRows(box(left+5,top+6,w-10,rows*35),total,35,scroll*35.f);
    scroll=list.first;
    card(box(left,top,w,rows*35+12),7);
    for (int i=list.first;i<list.last;++i) {
        const auto r=list.row(i);
        const bool hot=i<=15 && zone(r,C::SetCamera,CameraFirst+i);
        if (hot || i==tracking.camera) canvas.fill(r,raised,5);
        const auto label=std::to_wstring(i+1)+L"   "+tracking.devices[i].name;
        canvas.text(label,box(left+14,r.top,w-28,35),13,i>15 ? faint : i==tracking.camera ? accent : white,500);
    }
    if (total>rows) canvas.fill(box(left+w-5,top+6+35.f*rows*scroll/total,3,35.f*rows*rows/total),muted,2);
}

void Desk::trackingPanel()
{
    auto& t = tracking;
    if (!t.loaded) {
        try { t.load(); }
        catch (const std::exception&) { notify(L"Could not load tracking settings. Using defaults."); }
        catch (const winrt::hresult_error&) { notify(L"Invalid tracking settings. Using defaults."); }
        t.scanDevices();
    }
    const float h = height-218, settingsWidth = std::min(440.f,width*.39f);
    const float x = 28+settingsWidth+16, w = width-x-28;
    const float row = std::min(80.f,(h-182)/4);
    constexpr Color warning = 0xe8bb85;
    auto buttonAt = [&](float left, float top, float span, int id, std::wstring_view text,
                        bool enabled = true, bool selected = false) {
        action(box(left,top,span,32),C::TrackingAction,id,text,enabled,selected);
    };
    constexpr float left = 28;
    const float edge = settingsWidth+8;
    canvas.line({x-8,132},{x-8,128+h},border);
    canvas.text(L"Webcam tracking",box(left,146,settingsWidth-174,34),19,white,550);
    buttonAt(settingsWidth-126,147,134,Toggle,t.closing.valid() ? L"Stopping…" : t.active() ? L"Stop camera" : L"Start camera",
             !t.closing.valid() && (t.active() || t.available()),t.active());
    canvas.text(t.active() ? L"Tracking stays on when you leave this page." : L"Camera access lasts only for this session.",
                box(left,186,edge-left,23),13,soft);
    canvas.line({left,222},{edge,222},border);
    const bool edit = !t.step;
    auto adjust = [&](int line, std::wstring_view label, std::wstring_view value, int down,
                      bool lower, bool higher, std::wstring_view minus, std::wstring_view plus) {
        const float y = 222+(line+.5f)*row-16;
        const float right = settingsWidth+8;
        canvas.text(label,box(left,y,settingsWidth-247,32),14,soft,500);
        if (!minus.empty()) buttonAt(right-222,y,43,down-1,minus,edit && lower);
        buttonAt(right-174,y,30,down,L"−",edit && lower);
        canvas.text(value,box(right-143,y,64,32),15,white,600,1);
        buttonAt(right-78,y,30,down+1,L"+",edit && higher);
        if (!plus.empty()) buttonAt(right-43,y,43,down+2,plus,edit && higher);
    };
    cameraBox = box(left,222+row*.5f-17,settingsWidth-106,34);
    const bool hot=edit && !t.devices.empty() && zone(cameraBox,C::CameraMenu);
    if (hot || menu==C::CameraMenu) canvas.fill(cameraBox,raised,6);
    const auto label=t.available() ? std::to_wstring(t.camera+1)+L"   "+t.devices[t.camera].name :
        t.scan.valid() ? L"Looking for cameras…" : L"No camera found";
    canvas.text(label,box(left+3,cameraBox.top,settingsWidth-144,34),13,t.available() ? white : muted,500);
    icon(C::ShapeMenu,{cameraBox.right-16,cameraBox.top+17},muted);
    buttonAt(settingsWidth-70,cameraBox.top+1,78,RefreshDevices,L"Refresh",edit && !t.scan.valid());
    adjust(1,L"Horizontal FOV",number(L"%.1f°",t.fov),FovDown,t.fov>10,t.fov<170,L"−10",L"+10");
    adjust(2,L"Yaw multiplier",number(L"%.2f×",t.multiplier),GainDown,t.multiplier>.25,t.multiplier<4,L"−0.5",L"+0.5");
    const float invertY = 222+3.5f*row-16;
    const float half = (edge-left)/2;
    check(box(left,invertY,half,32),{C::TrackingAction,Invert},L"Invert yaw",t.invert,false,edit);
    check(box(left+half,invertY,half,32),{C::TrackingAction,FlipPreview},L"Flip preview",t.flipPreview);
    canvas.line({left,222+4*row},{edge,222+4*row},border);
    canvas.text(t.devices.size()>16 ? L"Argus supports the first 16 cameras." :
                L"Cameras detected: "+std::to_wstring(t.devices.size()),box(left,233+4*row,edge-left,24),13,soft);
    canvas.text(L"The first good pose sets center after each start.",box(left,257+4*row,edge-left,24),13,muted);
    const wchar_t* status = L"Camera off";
    switch (t.status) {
    case Status::Starting: status = L"Starting camera and loading Argus…"; break;
    case Status::Waiting: status = L"Waiting for face  /  Holding facing"; break;
    case Status::LowConfidence: status = L"Low confidence  /  Holding facing"; break;
    case Status::Tracking: status = t.step ? L"Calibrating" : L"Tracking"; break;
    case Status::Failed: status = L"Camera stopped"; break;
    case Status::Off: break;
    }
    const bool valid = t.status==Status::Tracking;
    canvas.circle({x+25,163},4,valid ? white : t.status==Status::Off ? faint : warning);
    canvas.text(status,box(x+40,145,w-195,36),17,white,600);
    canvas.text(room.enabled ? L"Room on" : L"Room off  /  Preview",
                box(x+w-155,145,135,36),13,soft,500,2);
    const float bottom = 128+h;
    const float info = x+w-215, span = x+w-info-16;
    const Rect preview{x+20,186,info-20,bottom-171};
    const Point dial{(preview.left+preview.right)/2,(preview.top+preview.bottom)/2};
    const auto frame=t.previewing ? t.preview.latest() : nullptr;
    const auto error=t.previewing ? t.preview.error() : std::wstring{};
    const bool shown=t.previewing && error.empty() && frame &&
        canvas.cameraFrame(preview,frame->pixels.data(),frame->width,frame->height,frame->stride,t.flipPreview);
    if (!shown) {
        if (!error.empty()) {
            canvas.clearCamera();
            canvas.text(L"Preview unavailable",preview,14,warning,500,1);
        }
        else if (t.active()) canvas.text(L"Waiting for video…",preview,14,muted,500,1);
        else {
            const float radius = std::min({112.f,(preview.bottom-preview.top)*.38f,(preview.right-preview.left)*.39f});
            canvas.ring(dial,radius,raised,1.5f);
            for (int i=0;i<36;++i) {
                const float a = i*.1745329252f, dx = std::sin(a), dy = -std::cos(a);
                const float inner = radius-(i%9 ? 5.f : 10.f);
                canvas.line({dial.x+dx*inner,dial.y+dy*inner},{dial.x+dx*radius,dial.y+dy*radius},i%9 ? raised : muted);
            }
            canvas.text(L"0°",box(dial.x-20,dial.y-radius-22,40,20),12,muted,500,1);
            canvas.text(L"L",box(dial.x-radius-22,dial.y-10,20,20),12,muted,500,1);
            canvas.text(L"R",box(dial.x+radius+2,dial.y-10,20,20),12,muted,500,1);
            const float angle = room.facing_deg*.01745329252f;
            const Point tip{dial.x+(radius-7)*std::sin(angle),dial.y-(radius-7)*std::cos(angle)};
            canvas.line(dial,tip,accent,2);
            canvas.circle(tip,4,accent);
            canvas.circle(dial,6,white);
        }
    }
    else if (t.hasMesh) {
        // Match Canvas::image's Contain fit and optional horizontal preview flip.
        const float scale=std::min((preview.right-preview.left)/float(frame->width),
                                   (preview.bottom-preview.top)/float(frame->height));
        const float imageWidth=float(frame->width)*scale, imageHeight=float(frame->height)*scale;
        const float imageLeft=(preview.left+preview.right)*.5f-imageWidth*.5f;
        const float imageTop=(preview.top+preview.bottom)*.5f-imageHeight*.5f;
        std::array<Point,Tracking::FaceMeshPoints> points{};
        for (size_t i=0;i<points.size();++i) {
            const float nx=t.mesh[i*2], ny=t.mesh[i*2+1];
            points[i]={imageLeft+(t.flipPreview ? 1.f-nx : nx)*imageWidth,imageTop+ny*imageHeight};
        }
        canvas.clip(preview);
        for (const auto& edge : faceMeshEdges)
            canvas.line(points[edge[0]],points[edge[1]],0x071018,2.2f,.35f);
        for (const auto& edge : faceMeshEdges)
            canvas.line(points[edge[0]],points[edge[1]],accent,1.f,.85f);
        canvas.unclip();
    }
    canvas.text(L"Listener facing",box(info,dial.y-74,span,24),13,muted,500);
    canvas.text(number(L"%+.1f°",room.facing_deg),box(info,dial.y-52,span,43),30,white,600);
    canvas.text(L"Center facing  "+number(L"%.1f°",t.baseFacing),box(info,dial.y-6,span,23),13,soft);
    const double originYaw = !t.step ? t.center : t.step==1 ? 0. : t.capturedCenter;
    if (t.hasPose) {
        const auto prefix = !valid ? L"Last yaw  " : t.step==1 ? L"Raw yaw  " : L"Yaw  ";
        canvas.text(prefix+number(L"%+.1f°",t.yaw-originYaw)+L"     RMS  "+number(L"%.1f px",t.rms),
                    box(info,dial.y+22,span,22),13,valid ? white : muted);
        canvas.text(L"Pitch  "+number(L"%+.1f°",t.pitch)+L"     Roll  "+number(L"%+.1f°",t.roll),
                    box(info,dial.y+45,span,22),13,valid ? white : muted);
    } else canvas.text(L"No pose yet",box(info,dial.y+22,span,22),13,muted);
    canvas.line({x+20,bottom-157},{x+w-20,bottom-157},border);
    if (t.step) {
        constexpr const wchar_t* instructions[] = {L"Face the camera",L"Turn your head left 90°",L"Turn your head right 90°"};
        canvas.text(std::to_wstring(t.step)+L" / 3     "+instructions[t.step-1],box(x+20,bottom-147,w-40,30),17,white,600);
        canvas.text(t.step==3 ? L"Left turn captured: "+number(L"%+.1f°",t.leftTurn)+L". Press Space to capture right."
                              : L"Facing is held at zero. Press Space to capture this pose.",
                    box(x+20,bottom-116,w-40,24),13,soft);
        buttonAt(x+20,bottom-52,164,Capture,L"Capture  /  Space");
        buttonAt(x+194,bottom-52,115,Cancel,L"Cancel");
    } else {
        canvas.text(L"Head orientation",box(x+20,bottom-147,w-40,30),17,white,600);
        canvas.text(L"Listener facing holds its last angle when your face is out of view.",box(x+20,bottom-116,w-40,24),13,soft);
        buttonAt(x+20,bottom-52,134,Recenter,L"Recenter",valid);
        buttonAt(x+164,bottom-52,134,Begin,L"Calibrate",t.active() && !t.syncAt);
    }
    // Copy the complete message shown at click time, even if it was ellipsized.
    t.displayedError = !t.error.empty() ? t.error : !error.empty() ? error : t.scanError;
    const bool failed = !t.displayedError.empty();
    canvas.text(failed ? t.displayedError : t.summary,box(x+20,bottom-89,w-40,26),13,failed ? warning : soft,500);
    if (failed) buttonAt(x+w-132,bottom-52,112,CopyError,L"Copy error");
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "live_config.h"
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <utility>

using C = Control;
fs::path presetFolder()
{
    PWSTR documents = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)))
        throw std::runtime_error("Cannot locate Documents");
    fs::path folder(documents);
    CoTaskMemFree(documents);
    return folder / L"Lyra EQ";
}

float Desk::freqAt(float x) const
{
    return logarithmic(std::clamp((x-plot.left)/(plot.right-plot.left),0.f,1.f),plotMinHz,maxHz());
}

float Desk::gainAt(float y) const
{
    return eq.range*std::clamp(1-2*(y-plot.top)/(plot.bottom-plot.top),-1.f,1.f);
}

Hit Desk::hitAt(Point p) const
{
    const auto hit=Host::hitAt(p);
    if (hit.id==C::Orbit) {
        const int face=camera.pick(p);
        if (face>=0) return {C::Face,face};
    }
    return hit;
}

void Desk::notify(const std::wstring& text)
{
    toast = text;
    toastUntil = GetTickCount64()+5500;
    refresh();
}

void Desk::remember()
{
    modified = true;
    if (undo.size() >= 80) undo.pop_front();
    undo.push_back({eq,room,effects});
    redo.clear();
    lastWheel = {};
}

void Desk::apply()
{
    pending = false;
    dirty = true;
    audio.apply(eq,bypass,room.active(),effects);
    syncRoutingRelay();
}

void Desk::commit(bool acoustic)
{
    if (acoustic) room.edited = true;
    else { eq.edited = true; dirty = true; }
    if (!acoustic || room.enabled) {
        // Throttle rather than debounce, so the listener follows a continuous drag.
        if (!pending) updateAt = GetTickCount64() + 40;
        pending = true;
    }
    refresh();
}

void Desk::commitEffects()
{
    modified = true;
    if (!pending) updateAt = GetTickCount64() + 40;
    pending = true;
    refresh();
}

void Desk::switchEq(Equalizer next)
{
    next.limit(maxHz());
    remember();
    eq = std::move(next);
    roomView = advanced = mixerView = effectsView = false;
    apply();
    refresh();
}

void Desk::open(const fs::path& path)
{
    menu = C::None;
    toast.clear();
    if (pending) apply();
    if (_wcsicmp(path.extension().c_str(),L".lyraroom") == 0) {
        try {
            switchRoom(Room::load(path));
        } catch (const std::exception&) {
            notify(L"Could not read that room preset.");
        }
    } else if (!_wcsicmp(path.extension().c_str(),L".txt") || !_wcsicmp(path.extension().c_str(),L".peace") ||
               !_wcsicmp(path.extension().c_str(),L".peq")) {
        try {
            switchEq(Equalizer::load(path));
        } catch (const std::exception&) {
            notify(L"Could not read that EQ preset.");
        }
    } else notify(L"Drop an Equalizer APO, Peace or Lyra room preset here.");
    refresh();
}

void Desk::pick()
{
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) {
        notify(L"File picker unavailable. Drop a file onto the curve instead.");
        return;
    }
    const COMDLG_FILTERSPEC presetType = roomView ? COMDLG_FILTERSPEC{L"Lyra rooms",L"*.lyraroom"}
                                                  : COMDLG_FILTERSPEC{L"Equalizer APO / Peace presets",L"*.txt;*.peace;*.peq"};
    dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dialog->SetTitle(roomView ? L"Open room" : L"Open EQ preset");
    dialog->SetFileTypes(1,&presetType);
    {
        Microsoft::WRL::ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(presetFolder().c_str(),nullptr,IID_PPV_ARGS(&folder))))
            dialog->SetFolder(folder.Get());
    }
    if (dialog->Show(window) != S_OK) return;
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))) {
        fs::path file(path);
        CoTaskMemFree(path);
        open(file);
    }
}

void Desk::saveAs()
{
    Microsoft::WRL::ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))) {
        notify(L"Save dialog unavailable.");
        return;
    }
    const COMDLG_FILTERSPEC type = roomView ? COMDLG_FILTERSPEC{L"Lyra rooms",L"*.lyraroom"}
                                           : COMDLG_FILTERSPEC{L"Equalizer APO",L"*.txt"};
    dialog->SetFileTypes(1,&type);
    dialog->SetDefaultExtension(roomView?L"lyraroom":L"txt");
    dialog->SetFileName((roomView?room.name:eq.name).c_str());
    const auto dir = presetFolder();
    fs::create_directories(dir);
    Microsoft::WRL::ComPtr<IShellItem> folder, file;
    if (SUCCEEDED(SHCreateItemFromParsingName(dir.c_str(),nullptr,IID_PPV_ARGS(&folder)))) dialog->SetFolder(folder.Get());
    PWSTR path = nullptr;
    if (dialog->Show(window)!=S_OK || FAILED(dialog->GetResult(&file)) || FAILED(file->GetDisplayName(SIGDN_FILESYSPATH,&path))) return;
    fs::path target(path);
    CoTaskMemFree(path);
    live::writeAtomic(target,roomView?room.presetText():eq.presetText());
    if (roomView) room.markSaved(target.stem().wstring());
    else { eq.name = target.stem().wstring(); eq.edited = false; }
    modified = true;
    notify(L"Saved "+target.filename().wstring());
}

void Desk::add(float hz, float db)
{
    remember();
    eq.selected = static_cast<int>(eq.bands.size());
    eq.bands.push_back({std::round(hz),std::round(db*10)/10,1});
    commit();
}

void Desk::assign(int face, int material)
{
    surface = face;
    inspector = 0;
    if (room.material[face] == material) return;
    remember();
    room.material[face] = material;
    commit(true);
}

void Desk::activate(Hit hit)
{
    if (pending) apply();
    auto* b = eq.current();
    const int count = static_cast<int>(eq.bands.size());
    switch (hit.id) {
    case C::Minimize: ShowWindow(window,SW_MINIMIZE); break;
    case C::Maximize: ShowWindow(window,IsZoomed(window)?SW_RESTORE:SW_MAXIMIZE); break;
    case C::Close: PostMessageW(window,WM_CLOSE,0,0); break;
    case C::Dismiss: toast.clear(); break;
    case C::PresetMenu: case C::ShapeMenu: case C::ReflectionShapeMenu: case C::Channel: menu = hit.id; break;
    case C::Outputs: case C::Refresh:
        toast.clear();
        menu = C::Outputs;
        scroll = 0;
        audio.scan();
        break;
    case C::Device: case C::Monitor: case C::Detach:
        if (size_t(hit.index)>=audio.devices.size() || !audio.devices[hit.index].physical() || audio.installing()) break;
        if (routingActive() && hit.id!=C::Detach) {
            startRouting(audio.devices[hit.index].id);
            break;
        }
        if (routePhase!=RoutePhase::Off || routingAfterInstall) break;
        if (hit.id==C::Monitor) {
            audio.watch(hit.index);
            updateHeadset();
            dirty = true;
        } else if (hit.id==C::Detach) audio.setup(hit.index,false);
        else {
            audio.select(hit.index);
            updateHeadset();
            modified = true;
            if (!audio.installing()) {
                apply();
                if (audio.message.empty()) menu = C::Outputs;
            }
        }
        break;
    case C::UpdateRoomDriver:
        if (routePhase==RoutePhase::Off) audio.updateRoomDriver();
        break;
    case C::Restore:
        if (routingActive()) stopRouting(false);
        else if (routePhase!=RoutePhase::Off) break;
        resumeOutput.clear();
        simpleOutputs.clear();
        audio.disconnect();
        modified = true;
        apply();
        break;
    case C::Hold: audio.reset(); break;
    case C::Split: split = !split; modified = true; break;
    case C::Mode: remember(); eq.clamped = !eq.clamped; commit(); break;
    case C::QMode:
        remember();
        eq.qMode = eq.qMode=="constant" ? "proportional" : eq.qMode=="proportional" ? "asymmetric" : "constant";
        commit();
        break;
    case C::BandList:
        menu = C::BandList;
        scroll = std::max(0,eq.selected-int((height-165)/68));
        break;
    case C::SelectBand: eq.selected = hit.index; dirty = true; break;
    case C::Scale: remember(); eq.range = eq.range==48?12:eq.range*2; dirty = true; break;
    case C::Flatten:
        remember();
        eq.output = 0;
        for (auto& band : eq.bands) {
            band.db = 0;
            if (!eq.clamped && !shapes[band.shape].gain) band.on = false;
        }
        commit();
        break;
    case C::CopyCurve: case C::PasteCurve: clipboard(hit.id==C::PasteCurve); break;
    case C::Library: readLibrary(); menu = C::Library; scroll = 0; break;
    case C::LoadSaved: loadSaved(hit.index); break;
    case C::DeleteSaved: deleteSaved(hit.index); break;
    case C::EqView: case C::RoomView:
        advanced = mixerView = effectsView = false;
        roomView = hit.id==C::RoomView;
        break;
    case C::EffectsView:
        advanced = mixerView = roomView = false;
        effectsView = true;
        break;
    case C::MixerView: advanced = effectsView = false; mixerView = true; break;
    case C::Advanced: mixerView = effectsView = false; advanced = true; break;
    case C::CorrectionLink: mixerView = effectsView = false; advanced = true; page = 0; break;
    case C::HearingLink: mixerView = effectsView = false; advanced = true; page = hearingPage; break;
    case C::EffectsOrder:
        if (hit.index<0 || hit.index>1 || effects.order==EffectOrder(hit.index)) break;
        remember();
        effects.order = EffectOrder(hit.index);
        commitEffects();
        break;
    case C::ReverseChannels:
        if (hit.index<0 || hit.index>2 || effects.reverse==ReverseChannels(hit.index)) break;
        remember();
        effects.reverse = ReverseChannels(hit.index);
        commitEffects();
        break;
    case C::CrossfeedFilter:
        if (hit.index<0 || hit.index>2 || effects.crossfeed==CrossfeedFilter(hit.index)) break;
        remember();
        effects.crossfeed = CrossfeedFilter(hit.index);
        commitEffects();
        break;
    case C::SavedPhones: case C::UsePhone: case C::DeletePhone: savedPhoneAction(hit); break;
    case C::Page: page = hit.index; break;
    case C::SearchField: focusSearch(true); break;
    case C::CameraMenu: menu = C::CameraMenu; scroll = std::max(0,tracking.camera-2); break;
    case C::SetCamera: trackingAction(hit.index); break;
    case C::CorrectionAction: correctionAction(hit.index); break;
    case C::TrackingAction: trackingAction(hit.index); break;
    case C::AnalysisAction: analysisAction(hit.index); break;
    case C::HearingAction: hearingAction(hit.index); break;
    case C::Units: imperial = hit.index!=0; preferences(true); break;
    case C::Theme: theme = hit.index; preferences(true); break;
    case C::CheckUpdate: checkUpdate(false); break;
    case C::StartupCheck: toggleStartupCheck(); break;
    case C::DismissUpdate: updateNotice = false; break;
    case C::InstallUpdate:
        if (updateNotice && !updateJob.valid() && !update.available.tag.empty() && !audio.installing()) {
            downloading = true;
            update.message = L"Downloading and verifying the installer…";
            updateJob = releases::install(update.available,installedDesk);
        }
        break;
    case C::Releases: ShellExecuteW(window,L"open",L"https://github.com/Peribunt/LyraEQ/releases",nullptr,nullptr,SW_SHOWNORMAL); break;
    case C::Inputs: menu = C::Inputs; scroll = 0; audio.scan(); break;
    case C::ResetInputGain:
        setValue(C::InputGain,InputMonitor::defaultGainDb);
        modified = true;
        menu = C::Inputs;
        break;
    case C::Listen:
        if (!audio.monitorInput.source().empty()) audio.monitorInput.stop();
        else if (!bypass && audio.canListen() && size_t(hit.index)<audio.inputs.size() &&
                 audio.inputs[hit.index].physical()) {
            audio.monitorInput.start(audio.inputs[hit.index],*audio.current());
        }
        if (hit.index>=0) menu = C::Inputs;
        break;
    case C::CaptureDevice:
        if (routePhase==RoutePhase::Off && size_t(hit.index)<audio.inputs.size() && audio.inputs[hit.index].physical()) {
            const auto& guid = audio.inputs[hit.index].guid;
            audio.setupInput(guid,!live::owned(guid));
        }
        break;
    case C::BypassEq:
        remember();
        room.bypassEq = !room.bypassEq;
        commit(true);
        break;
    case C::WetLimiter:
        remember();
        room.limiter = !room.limiter;
        commit(true);
        break;
    case C::AdjustPreset:
        remember();
        room.applySoundPreset(hit.index);
        commit(true);
        break;
    case C::ReflectionAdd:
        if (room.reflectionFilterCount<LYRA_MAX_REFLECTION_FILTERS) {
            remember();
            room.addReflectionFilter(2000,70);
            commit(true);
        }
        break;
    case C::ReflectionRemove:
        if (room.reflectionFilterCount>0) {
            remember();
            room.removeReflectionFilter();
            commit(true);
        }
        break;
    case C::ReflectionReset:
        if (room.reflectionFilterCount>0) {
            remember();
            room.clearReflectionFilters();
            commit(true);
        }
        break;
    case C::ReflectionEnable:
        if (room.reflectionFilterCount>0) {
            remember();
            const int index = std::clamp(room.reflectionSelected,0,room.reflectionFilterCount-1);
            room.reflectionFilters[index].on = !room.reflectionFilters[index].on;
            commit(true);
        }
        break;
    case C::ReflectionShape:
        if (room.reflectionFilterCount>0) {
            remember();
            const int index = std::clamp(room.reflectionSelected,0,room.reflectionFilterCount-1);
            room.reflectionFilters[index].shape = std::clamp(hit.index,0,int(std::size(shapes))-1);
            commit(true);
        }
        break;
    case C::ReflectionPrevious:
    case C::ReflectionNext:
        if (room.reflectionFilterCount>0) {
            const int count = room.reflectionFilterCount;
            const int index = std::clamp(room.reflectionSelected,0,count-1);
            room.reflectionSelected = (index + count + (hit.id==C::ReflectionNext?1:-1)) % count;
            refresh();
        }
        break;
    case C::AutoGain: {
        remember();
        if (inspector==Room::allTab) {
            const int mains = room.mains();
            const bool all = std::all_of(room.autoGain.begin(),room.autoGain.begin()+mains,[](bool on){ return on; });
            std::fill_n(room.autoGain.begin(),mains,!all);
        } else room.autoGain[inspector-2] = !room.autoGain[inspector-2];
        commit(true);
        break;
    }
    case C::WooferAutoGain: {
        if (room.speakerCount <= room.mains()) break;
        remember();
        const int mains = room.mains();
        const bool all = std::all_of(room.autoGain.begin()+mains,room.autoGain.begin()+room.speakerCount,[](bool on){ return on; });
        std::fill_n(room.autoGain.begin()+mains,room.speakerCount-mains,!all);
        commit(true);
        break;
    }
    case C::AutoFace:
        remember();
        room.autoFace = !room.autoFace;
        if (room.autoFace) room.faceAllSpeakers();
        commit(true);
        break;
    case C::AutoFaceWoofers:
        remember();
        room.autoFaceWoofers = !room.autoFaceWoofers;
        if (room.autoFaceWoofers) room.faceAllWoofers();
        commit(true);
        break;
    case C::ResetPlacement:
        remember();
        room.resetPlacement();
        commit(true);
        break;
    case C::MirrorPlacement:
        remember();
        room.mirrorPlacement = !room.mirrorPlacement;
        commit(true);
        break;
    case C::RoomPower:
        room.enabled = !room.enabled;
        modified = true;
        apply();
        break;
    case C::RoomSource:
        if (room.sourceMode == hit.index) break;
        remember();
        room.sourceMode = hit.index ? 1 : 0;
        roomScroll = 0;
        commit(true);
        break;
    case C::Original:
        remember();
        room.original = !room.original;
        commit(true);
        break;
    case C::Inspector: inspector = hit.index; roomScroll = 0; break;
    case C::HeadsetMenu: menu = C::HeadsetMenu; break;
    case C::SetHeadset:
        headsetChoice = Headphones(hit.index);
        updateHeadset();
        preferences(true);
        break;
    case C::AddSpeaker: case C::AddWoofer:
        if (room.speakerCount==LYRA_MAX_SPEAKERS || (hit.id==C::AddWoofer && room.wooferCount==4)) break;
        remember();
        room.addSpeaker(hit.id==C::AddWoofer);
        inspector = 1+(hit.id==C::AddWoofer ? room.speakerCount : room.mains());
        commit(true);
        break;
    case C::RemoveSpeaker:
        if (inspector<2 || inspector>room.speakerCount+1 || (room.mains()==1 && inspector==2)) break;
        remember();
        room.removeSpeaker(inspector-2);
        inspector = std::min(inspector,room.speakerCount+1);
        commit(true);
        break;
    case C::Surface: menu = C::Surface; break;
    case C::Face: case C::SelectSurface:
        surface = hit.index;
        if (hit.id == C::Face) inspector = 0;
        break;
    case C::Material: assign(surface,hit.index); break;
    case C::AllWalls:
        remember();
        std::fill_n(room.material,4,room.material[surface]);
        commit(true);
        break;
    case C::Reflections: reflections = !reflections; modified = true; break;
    case C::Readout: case C::Dimension: editSize(hit); break;
    case C::Projection:
        camera = {};
        if (hit.index) { camera.yaw = 0; camera.tilt = RoomCamera::overhead; }
        break;
    case C::Radiation: {
        const bool wantDirectional = hit.index != 0;
        if (inspector == Room::allTab) {
            bool same = true;
            for (int i=0;i<room.mains();++i)
                if ((room.aim.width_deg[i] > 0) != wantDirectional) { same = false; break; }
            if (same) break;
            remember();
            for (int i=0;i<room.mains();++i) {
                auto& width = room.aim.width_deg[i];
                if (!wantDirectional) {
                    if (width) room.lastWidth[i] = width;
                    width = 0;
                } else if (!width) width = room.lastWidth[i];
            }
            commit(true);
            break;
        }
        const int i = inspector-2;
        auto& width = room.aim.width_deg[i];
        if ((width>0)==wantDirectional) break;
        remember();
        if (width) room.lastWidth[i] = width;
        width = wantDirectional ? room.lastWidth[i] : 0;
        commit(true);
        break;
    }
    case C::Polarity:
        remember();
        if (inspector == Room::allTab) {
            bool allPositive = true;
            for (int i=0;i<room.mains();++i)
                if (room.speakers[i].polarity < 0) { allPositive = false; break; }
            const int target = allPositive ? -1 : 1;
            for (int i=0;i<room.mains();++i) room.speakers[i].polarity = target;
        } else room.speakers[inspector-2].polarity *= -1;
        commit(true);
        break;
    case C::WooferPolarity:
        if (room.speakerCount <= room.mains()) break;
        remember();
        {
            const int mains = room.mains();
            bool allPositive = true;
            for (int i=mains;i<room.speakerCount;++i)
                if (room.speakers[i].polarity < 0) { allPositive = false; break; }
            const int target = allPositive ? -1 : 1;
            for (int i=mains;i<room.speakerCount;++i) room.speakers[i].polarity = target;
        }
        commit(true);
        break;
    case C::Preset: case C::Reset:
        if (roomView) switchRoom(hit.id==C::Reset ? room.resetTarget() : Room::preset(hit.index));
        else switchEq(Equalizer::preset(hit.id == C::Reset ? 4 : hit.index));
        break;
    case C::Power:
        remember();
        undo.back().togglePower = true;
        bypass = !bypass;
        apply();
        break;
    case C::Previous: case C::Next:
        if (count) eq.selected = (eq.selected + count + (hit.id==C::Next?1:-1)) % count;
        dirty = true;
        break;
    case C::Remove:
        if (b) {
            remember();
            eq.bands.erase(eq.bands.begin()+eq.selected);
            eq.selected = std::max(0,std::min(eq.selected,count-2));
            commit();
        }
        break;
    case C::Enable: if (b) { remember(); b->on = !b->on; commit(); } break;
    case C::Shape: if (b) { remember(); b->shape = hit.index; commit(); } break;
    case C::Add: {
        // Place new nodes in the largest open interval on the logarithmic axis.
        std::vector<float> cuts{plotMinHz,maxHz()};
        for (const auto& band : eq.bands) cuts.push_back(band.hz);
        std::sort(cuts.begin(),cuts.end());
        float widest = 0, hz = 1000;
        for (size_t i = 1; i < cuts.size(); ++i) {
            const auto ratio = cuts[i]/cuts[i-1];
            if (ratio > widest) { widest = ratio; hz = std::sqrt(cuts[i]*cuts[i-1]); }
        }
        add(hz,0);
        break;
    }
    case C::Undo: case C::Redo: {
        auto& from = hit.id == C::Undo ? undo : redo;
        auto& to = hit.id == C::Undo ? redo : undo;
        if (from.empty()) break;
        auto next = from.back();
        next.eq.limit(maxHz());
        next.room.enabled = room.enabled;
        to.push_back({std::move(eq),std::move(room),effects,next.togglePower});
        if (next.togglePower) bypass = !bypass;
        eq = std::move(next.eq);
        room = std::move(next.room);
        effects = next.effects;
        if (inspector!=Room::soundTab && inspector!=Room::allTab && inspector!=Room::adjustTab)
            inspector = std::min(inspector,room.speakerCount+1);
        from.pop_back();
        lastWheel = {};
        modified = true;
        apply();
        break;
    }
    case C::OpenEq: case C::SaveEq: case C::SaveAs:
        try {
            if (hit.id == C::OpenEq) pick();
            else if (hit.id == C::SaveAs) saveAs();
            else {
                const auto file = roomView ? room.save(presetFolder()) : eq.save(presetFolder());
                if (roomView) room.markSaved(file.stem().wstring());
                else { eq.name = file.stem().wstring(); eq.edited = false; }
                modified = true;
                notify(L"Saved to Documents  /  Lyra EQ  /  " + file.filename().wstring());
            }
        } catch (const std::exception&) {
            notify(L"Cannot access the preset folder in Documents.");
        }
        break;
    case C::SetChannel:
        if (b) { remember(); b->channel = channelNames[hit.index]; commit(); }
        break;
    default:
        if (hit.id>=C::Routing && hit.id<=C::WindowsMixer) mixerActivate(hit);
        break;
    }
    if (!audio.message.empty()) notify(std::exchange(audio.message,{}));
    refresh();
}

void Desk::down(bool twice)
{
    if (editing.id!=C::None) finishSize(true);
    lastWheel = {};
    hover = hitAt(mouse);
    if (advanced && page==0 && hover.id!=C::SearchField) focusSearch(false);
    if (menu != C::None && hover.id!=C::InputGain) {
        menu = C::None;
        const Hit action = hover;
        hover = {};
        refresh();
        if (action.id != C::None) activate(action);
        return;
    }
    if (twice && hover.id == C::Plot) {
        add(freqAt(mouse.x),gainAt(mouse.y));
        return;
    }
    if (twice && hover.id == C::Node) {
        eq.selected = hover.index;
        remember();
        setValue(C::Gain,0);
        commit();
        return;
    }
    if (twice && hover.id == C::ReflectionPlot && room.reflectionFilterCount<LYRA_MAX_REFLECTION_FILTERS) {
        const float t = std::clamp((mouse.x-reflectionPlot.left)/(reflectionPlot.right-reflectionPlot.left),0.f,1.f);
        remember();
        if (room.addReflectionFilter(logarithmic(t,20,20000),65)) commit(true);
        return;
    }
    if (hover.id == C::None || hover.id == C::Plot || hover.id == C::ReflectionPlot) return;
    capture(hover);
    changed = false;
    if (pressed.id==C::AppRoute || pressed.id==C::AppVolume) { mixerDown(); return; }
    if (pressed.id == C::Node) { eq.selected = pressed.index; dirty = true; }
    if (pressed.id == C::ReflectionNode) room.reflectionSelected = pressed.index;
    if (pressed.id == C::RoomPoint) {
        if (room.headSource() && pressed.index >= 2) return;
        inspector = pressed.index;
        dragOffset = location(inspector);
    }
    if (pressed.id == C::Aim || pressed.id == C::BeamEdge) {
        if (room.headSource()) return;
        inspector = std::abs(pressed.index);
        if (pressed.id==C::BeamEdge) {
            const int i = inspector-2;
            const auto axes = camera.beamAxes(room.aim.degrees[i],room.aim.pitch_deg[i]);
            const auto edge = axes.edge(room.aim.width_deg[i]*.00872664626f,pressed.index<0?-1.f:1.f);
            dragVector = {edge.x*camera.beamSpan(),edge.y*camera.beamSpan()};
        } else {
            const auto pos = location(inspector);
            const auto center = camera.project(pos.x,pos.y,inspector==1 ? 1.2f : room.speakers[inspector-2].z);
            const auto rect = findRegion(pressed)->rect;
            dragVector = {(rect.left+rect.right)*.5f-center.x,(rect.top+rect.bottom)*.5f-center.y};
            // Drag yaw in the horizontal plane through the pitched tip.
            // Undo the projected height before converting to floor coordinates.
            if (inspector!=1) {
                const int i = inspector-2;
                const float pitch = room.aim.pitch_deg[i]*.01745329252f;
                const float f = camera.beamAxes(room.aim.degrees[i],room.aim.pitch_deg[i]).projection;
                if (f>.0001f && std::abs(pitch)<RoomCamera::overhead) {
                    const float height = std::hypot(dragVector.x,dragVector.y)*std::sin(pitch)/(camera.scale*f);
                    dragVector.y -= camera.axis[2].y*height;
                }
            }
        }
    }
    if (pressed.id == C::Orbit || pressed.id == C::Face) dragOffset = {camera.yaw,camera.tilt};
    if (pressed.id == C::Dimension) {
        const int axis = pressed.index;
        dragSize = axis==0 ? room.width : axis==1 ? room.depth : room.height;
        dragVector = camera.axis[axis];
        if ((axis==0 && camera.side==LYRA_RIGHT) || (axis==1 && camera.end==LYRA_BACK)) {
            dragVector.x *= -1;
            dragVector.y *= -1;
        }
    }
    if (parameter(pressed.id) && !pressed.index) {
        dragTrack = findRegion(pressed)->rect;
        if (pressed.id!=C::InputGain && pressed.id!=C::HearingLevel) remember();
        slide();
    }
    refresh();
}

void Desk::move(Point p)
{
    mouse = p;
    const Hit next = hitAt(mouse);
    if (!(next == hover) || next.id == C::Plot || (advanced && page==0 && menu==C::None)) refresh();
    hover = next;
    if (pressed.id==C::AppRoute || pressed.id==C::AppVolume) { mixerMove(p); return; }
    if (parameter(pressed.id) && !pressed.index) { slide(); return; }
    const float dx = mouse.x-origin.x, dy = origin.y-mouse.y;
    if (pressed.id == C::Material || pressed.id == C::Orbit || pressed.id == C::Face) {
        if (!changed && !dragged(4)) return;
        changed = true;
        if (pressed.id != C::Material) {
            camera.yaw = std::remainder(dragOffset.x+dx*.0045f,6.28318531f);
            camera.tilt = std::clamp(dragOffset.y-dy*.004f,.18f,1.42f);
        }
        refresh();
        return;
    }
    const bool aiming = pressed.id==C::Aim || pressed.id==C::BeamEdge;
    if (pressed.id == C::Aim && inspector >= 2 && room.autoFace) return;
    if (pressed.id == C::ReflectionNode) {
        if (!changed) {
            if (!dragged(2)) return;
            remember();
            changed = true;
        }
        if (room.reflectionFilterCount>0) {
            const int index = std::clamp(pressed.index,0,room.reflectionFilterCount-1);
            room.reflectionSelected = index;
            const float tx = std::clamp((mouse.x-reflectionPlot.left)/(reflectionPlot.right-reflectionPlot.left),0.f,1.f);
            const float ty = std::clamp((reflectionPlot.bottom-mouse.y)/(reflectionPlot.bottom-reflectionPlot.top),0.f,1.f);
            setValue(C::ReflectionHz,logarithmic(tx,20,20000));
            const int shape = std::clamp(room.reflectionFilters[index].shape,0,int(std::size(shapes))-1);
            if (shapes[shape].gain) setValue(C::ReflectionRate,ty*100);
            commit(true);
        }
        return;
    }
    if (pressed.id != C::Node && pressed.id != C::RoomPoint && pressed.id != C::Dimension && !aiming) return;
    if (!changed) {
        if (!dragged(2)) return;
        remember();
        changed = true;
    }
    if (aiming) {
        const Point offset{dragVector.x+dx,dragVector.y-dy};
        if (pressed.id==C::BeamEdge) {
            const int i = inspector-2;
            const auto axes = camera.beamAxes(room.aim.degrees[i],room.aim.pitch_deg[i]);
            const float span = camera.beamSpan();
            setValue(C::BeamWidth,axes.width({offset.x/span,offset.y/span}));
            commit(true);
            return;
        }
        if (offset.x || offset.y) {
            // Undo the same projection used to position the rotation grip.
            const auto delta = inspector==1 ? Point{offset.x,offset.y/camera.listenerDepth()} : camera.floorDelta(offset);
            const float angle = std::atan2(delta.x,-delta.y)*57.29577951f;
            const float reference = inspector==1 ? camera.yaw*57.29577951f : room.listenerBearing(inspector-2);
            setValue(C::Facing,std::remainder(angle-reference,360.f));
            commit(true);
        }
        return;
    }
    if (pressed.id == C::Dimension) {
        const auto v = dragVector;
        const float size = dragSize + (dx*v.x-dy*v.y)/(v.x*v.x+v.y*v.y);
        setValue(pressed.index==0 ? C::Width : pressed.index==1 ? C::Depth : C::Height,size);
        commit(true);
        return;
    }
    if (pressed.id == C::RoomPoint) {
        const auto delta = camera.floorDelta({dx,-dy});
        if (inspector>=2 && !camera.topDown() && (GetKeyState(VK_SHIFT)<0)) {
            const auto& source = undo.back().room.speakers[inspector-2];
            setValue(C::Elevation,source.z-dy/camera.axis[2].y);
        } else {
            place(inspector,{dragOffset.x+delta.x,dragOffset.y+delta.y});
            if (room.mirrorPlacement && inspector>=2) room.mirrorSpeaker(inspector-2);
        }
        commit(true);
        return;
    }
    setValue(C::Frequency,freqAt(mouse.x));
    setValue(C::Gain,gainAt(mouse.y));
    commit();
}

void Desk::slide()
{
    const float t = std::clamp((mouse.x-dragTrack.left)/(dragTrack.right-dragTrack.left),0.f,1.f);
    const C id = pressed.id;
    setValue(id,range(id).at(t));
    if (id==C::InputGain || id==C::HearingLevel) {
        if (id==C::InputGain) modified = true;
        refresh();
    } else if (id==C::Crossfeed) commitEffects();
    else commit(id >= C::Width);
}

void Desk::up()
{
    if (pressed.id==C::AppRoute || pressed.id==C::AppVolume) { mixerUp(); return; }
    const Hit action = pressed;
    const auto clicked=releasePointer();
    if (pending) apply();
    if (changed && action.id == C::Material) {
        const int face = camera.pick(mouse);
        if (face>=0) assign(face,action.index);
    } else if (changed && (action.id==C::Face || action.id==C::Orbit)) {
        hover = hitAt(mouse);
    } else if (clicked && !(changed && action.id==C::Dimension)) {
        if (parameter(action.id)) {
            if (action.index) adjust(action,static_cast<float>(action.index));
        } else if (action.id != C::None && action.id != C::Node &&
                   action.id != C::ReflectionNode && action.id != C::ReflectionPlot) activate(action);
    }
    refresh();
}

void Desk::wheel(float delta)
{
    if (mixerView && !pressed && menu==C::None) {
        mixerWheel(delta);
        return;
    }
    if (menu==C::Inputs && pressed.id==C::None && hitAt(mouse).id==C::InputGain) {
        adjust({C::InputGain},delta);
        return;
    }
    if (menu==C::Outputs || menu==C::Inputs || menu==C::CameraMenu || menu==C::SavedPhones || menu==C::Library || menu==C::BandList) {
        scroll = std::max(0,scroll-int(std::copysign(1.f,delta)));
        hover = {};
        refresh();
        return;
    }
    if (pressed.id != C::None || menu != C::None) return;
    if (roomView && (inspector == Room::allTab || inspector == Room::adjustTab) &&
        roomScrollMax > 0 && ui::contains(roomScrollBox, mouse)) {
        roomScroll = std::clamp(roomScroll - delta * roomScrollStep, 0.f, roomScrollMax);
        refresh();
        return;
    }
    if (advanced) {
        if (page==0) scrollCorrection(-int(std::copysign(3.f,delta)));
        else if (page==hearingPage && hitAt(mouse).id==C::HearingLevel) adjust({C::HearingLevel},delta);
        return;
    }
    finishSize(true);
    const auto target = hitAt(mouse);
    if (target.id==C::Orbit || target.id==C::Face || target.id==C::RoomPoint || target.id==C::Dimension) {
        camera.zoom = std::clamp(camera.zoom*std::pow(1.11f,delta),.55f,2.5f);
        refresh();
    } else adjust(target,delta);
}

void Desk::adjust(Hit target, float steps)
{
    const bool node = target.id == C::Node;
    if (node) {
        if (eq.clamped) return;
        eq.selected = target.index;
        target.id = C::Quality;
    }
    if (!parameter(target.id)) return;
    if (target.id==C::InputGain || target.id==C::HearingLevel) {
        setValue(target.id,value(target.id)+steps*range(target.id).step);
        if (target.id==C::InputGain) modified = true;
        refresh();
        return;
    }
    target.index = target.id >= C::Width ? inspector : eq.selected;
    const auto now = GetTickCount64();
    if (!(target == lastWheel) || now-wheelAt > 450) remember();
    lastWheel = target;
    wheelAt = now;
    const float current = value(target.id);
    const float step = node ? .1f : range(target.id).step;
    setValue(target.id,current+steps*step);
    if (target.id==C::Crossfeed) commitEffects();
    else commit(target.id >= C::Width);
}

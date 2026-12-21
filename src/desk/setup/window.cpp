// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include "routing_setup.h"
#include "mixer.h"
#include <roapi.h>
#include "style.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <cmath>
#include <thread>

namespace setup {
namespace {
using namespace view;
constexpr int width = 692, height = 432;
constexpr UINT finished = WM_APP+1;
enum Action { none, minimize, closeWindow, desktop, defaultOutput, keepCable, keepApo, details, cancel, primary };
const Rect reportButton = box(37,251,157,38);
const Rect button = box(width-196,361,160,44), back = box(width-302,361,94,44);
const Rect option = box(31,272,247,40);
const Rect defaultOption = box(31,218,354,50);
const Rect cableOption = box(31,202,354,50), apoOption = box(31,258,354,50);
using lyra::routing::CableStatus;
using ui::contains;

struct Wizard {
    const Package& package;
    bool removing, update;
    const bool firstInstall = !removing && !package.installed;
    InstallOptions install{package.shortcut,firstInstall};
    Playback playback = Playback::Skip;
    HWND window = nullptr;
    float dpi = 96;
    ui::Canvas canvas;
    std::thread worker;
    std::atomic<unsigned> progress{0};
    std::wstring error;
    bool done = false, keyboard = false;
    bool routesRestored = true, restartRequired = false;
    const CableStatus cable = removing ? lyra::routing::cableStatus() : CableStatus::Missing;
    live::UninstallOptions removal{cable!=CableStatus::LyraInstalled,false};
    Action hover = none, down = none, focus = primary;
    std::vector<Point> curve;
    const ULONGLONG started = GetTickCount64();
    Motion motion;
    Tween shortcutKnob;
    const live::EngineStatus engine = removing ? live::EngineStatus::Missing : live::engineStatus();

    void updateTimer()
    {
        if (!IsIconic(window) && (motion.enabled || busy())) SetTimer(window,1,32,nullptr);
        else KillTimer(window,1);
    }

    bool busy() const { return worker.joinable(); }
    ~Wizard() { if (busy()) worker.join(); }
    void redraw() { InvalidateRect(window,nullptr,FALSE); }
    Action hit(Point p) const
    {
        if (p.y<62 && p.x>=width-96) return p.x<width-50 ? minimize : busy()?none:closeWindow;
        if (busy()) return none;
        if (contains(button,p)) return primary;
        if (!error.empty() && contains(reportButton,p)) return details;
        if (!done && error.empty()) {
            if (!removing && contains(option,p)) return desktop;
            if (firstInstall && contains(defaultOption,p)) return defaultOutput;
            if (removing && contains(cableOption,p)) return keepCable;
            if (removing && contains(apoOption,p)) return keepApo;
        }
        return (!done || !removing) && contains(back,p) ? cancel : none;
    }
    void activate(Action action)
    {
        if (action==minimize) { ShowWindow(window,SW_MINIMIZE); return; }
        if (busy()) return;
        if (action==cancel || action==closeWindow) { DestroyWindow(window); return; }
        if (action==desktop || action==defaultOutput || action==keepCable || action==keepApo) {
            focus = action;
            auto& checked = action==desktop ? install.shortcut : action==defaultOutput ? install.attachDefault :
                            action==keepCable ? removal.keepCable : removal.keepApo;
            checked = !checked;
            redraw();
            return;
        }
        if (action==details) { showError(window,error); return; }
        if (action!=primary) return;
        if (done) {
            if (!removing) {
                try { package.launch(); }
                catch (const std::exception& e) {
                    error = describe(L"Launch after installation",e);
                    redraw();
                    showError(window,error);
                    return;
                }
            }
            DestroyWindow(window);
            return;
        }
        if (firstInstall && !error.empty()) {
            // Let the user opt out of device setup after a cancellation or failure.
            error.clear();
            focus = primary;
            redraw();
            return;
        }
        error.clear();
        progress = 0;
        worker = std::thread([this] {
            const auto hr = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            try {
                require(hr,L"Initialize the Windows setup worker");
                playback = package.deploy(install,removing?&removal:nullptr,progress,restartRequired);
            } catch (const std::exception& e) {
                error = describe(removing?L"Uninstall":package.installed?L"Update":L"Install",e);
            }
            if (SUCCEEDED(hr)) CoUninitialize();
            if (removing && error.empty()) {
                // The shortcut worker needs an STA; Core Audio callbacks use an MTA.
                const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
                routesRestored = SUCCEEDED(initialized);
                if (routesRestored) {
                    const auto local = package.directory.parent_path().parent_path();
                    routesRestored = mixer::restoreOutputs(local/L"Lyra EQ");
                    RoUninitialize();
                }
            }
            PostMessageW(window,finished,0,0);
        });
        updateTimer();
        redraw();
    }
    void art()
    {
        // Stagger the two crests across the stack. Elapsed time keeps motion
        // smooth even when the installer is busy or a frame is skipped.
        constexpr float turn = 6.2831853f;
        const bool animate = motion.enabled;
        const float phase = animate ? float((motion.now-started)%12000)*(turn/12000) : 0;
        curve.reserve(113);
        for (int row=0;row<30;++row) {
            const float t = row/29.f;
            const float swell = animate ? std::sin(phase-3.1f*t) : 0;
            const float drift = animate ? std::sin(phase*2-2.4f*t) : 0;
            const float echo = animate ? std::sin(phase*2-3.7f*t+1.6f) : 0;
            const float left = .36f+.29f*t+.052f*swell;
            const float right = .76f-.06f*t+.042f*echo;
            curve.clear();
            for (int j=0;j<=112;++j) {
                const float x = j/112.f;
                auto peak = [&](float at,float spread) {
                    const float v=(x-at)/spread;
                    return std::exp(-v*v);
                };
                const float rise = (92-51*t+12*drift)*peak(left,.137f+.044f*t)
                                 + (25+48*t-11*swell)*peak(right,.108f+.009f*drift)
                                 - (20+5*echo)*peak(.23f+.17f*t+.032f*swell,.091f);
                curve.push_back({393+233*x+29*t,205+83*t-42*x-rise});
            }
            canvas.path(curve,white,row==10?1.7f:1, row==10?.98f:.15f+.48f*std::sin(3.14159f*t));
        }
    }
    void checkbox(Action id, Rect row, bool checked, const wchar_t* label, const wchar_t* note)
    {
        const bool hot = hover==id;
        if (hot) canvas.fill(row,raised,7);
        const float x = row.left+7, y = row.top+7;
        const auto square = box(x,y,17,17);
        if (checked) {
            canvas.fill(square,white,4);
            canvas.line({x+3.5f,y+8.5f},{x+7,y+12},background,2);
            canvas.line({x+7,y+12},{x+14,y+5},background,2);
        } else canvas.outline(square,hot?white:soft,4,1.4f);
        canvas.text(label,box(x+29,y-4,315,24),15,white,550);
        canvas.text(note,box(x+29,y+18,315,20),13,soft);
    }
    void paint()
    {
        if (!canvas.begin(window,dpi)) throw std::runtime_error("Could not start DirectX rendering.");
        motion.begin();
        brand(canvas,width);
        canvas.text(removing?L"Uninstall":L"Setup",box(186,0,180,61),15,soft,500);
        for (Action id : {minimize,closeWindow}) {
            const Point p{width-(id==minimize?73.f:28.f),31};
            if (id==hover) canvas.fill(around(p,18),raised,6);
            if (id==minimize) canvas.line({p.x-5,31},{p.x+5,31},soft,1.3f);
            else for (float v : {-5.f,5.f}) canvas.line({p.x-5,31+v},{p.x+5,31-v},busy()?faint:soft,1.3f);
        }
        art();
        const bool working = busy();
        const bool failed = !working && !error.empty();
        const auto heading = failed ? (done?L"Could not open Desk":removing?L"Uninstall failed":package.installed?L"Update failed":L"Install failed") :
            working ? (removing?L"Removing Lyra Desk":L"Installing Lyra Desk") :
            done ? (removing?L"Lyra Desk removed":L"Lyra Desk is ready") :
            removing ? L"Remove Lyra Desk?" : package.installed?L"Update Lyra Desk":L"Install Lyra Desk";
        const bool choosing = !working && !failed && !done;
        const bool fresh = choosing && firstInstall;
        canvas.text(heading,box(35,choosing && (removing || firstInstall)?84:105,365,52),34,white,600);
        const auto line1 = removing ? (done ? L"The app and its shortcuts are gone." : L"Desk will close before the app is removed.") :
            done && playback==Playback::Attach ? L"Equalizer APO is set up on the default output." :
            done ? L"Open the app now or from the Start menu." :
            package.installed && !working ? L"Desk will close before the update." :
            working && progress>=90 ? L"Checking audio setup and applying changes…" :
            engine==live::EngineStatus::Current ? L"Equalizer APO is already up to date." :
            engine==live::EngineStatus::Update ? L"Update Equalizer APO in place." : L"Check for Equalizer APO and install if missing.";
        if (failed) {
            const auto first = error.find(L"\n\n")+2;
            canvas.text(std::wstring_view(error).substr(first,error.find(L'\n',first)-first),box(37,166,350,26),15,soft,450);
            canvas.text(L"Open the report for details or to copy it for support.",box(37,192,357,26),14,soft);
            canvas.fill(reportButton,hover==details?raised:panel,7);
            canvas.text(L"View error details",reportButton,14,white,550,1);
        } else if (choosing && removing) {
            canvas.text(L"Desk will close. Your presets and audio files stay.",box(37,139,355,26),15,soft,450);
            canvas.text(L"Lyra’s audio changes will be undone.",box(37,165,355,26),14,soft);
            checkbox(keepCable,cableOption,removal.keepCable,L"Keep VB-CABLE",
                     cable==CableStatus::Missing ? L"No standard VB-CABLE driver detected." :
                     cable==CableStatus::Unknown ? L"Could not verify the driver installation." :
                     removal.keepCable ? L"Leave the driver available to other apps." :
                     L"You’ll be asked to confirm removal for all apps.");
            checkbox(keepApo,apoOption,removal.keepApo,L"Keep Equalizer APO",
                     removal.keepApo ? L"Leave the engine installed without Lyra’s settings." :
                     L"Remove only Lyra’s private, unshared engine.");
        } else {
            canvas.text(line1,box(37,fresh?137:166,358,26),15,soft,450);
            const wchar_t* note = L"Choose playback outputs in Desk after setup.";
            if (removing) note = done && !routesRestored ? L"Check remaining app outputs in Windows Mixer." :
                                 L"Your presets and audio files stay where they are.";
            else if (!done) {
                if (install.attachDefault || engine!=live::EngineStatus::Current)
                    note = L"Audio changes need approval and pause playback.";
                else if (package.installed) note = L"Your playback device settings will stay the same.";
            } else {
                switch (playback) {
                case Playback::Attach: case Playback::Reconnect: note = L"Desk will connect to the default or saved output."; break;
                case Playback::Existing: note = L"APO already present. Choose Use output in Desk."; break;
                case Playback::Disabled: note = L"APO kept. Enable audio enhancements in Windows."; break;
                case Playback::Unavailable: note = L"No usable default output. Choose one in Desk."; break;
                case Playback::Skip: if (package.installed) note = L"Your playback device settings were preserved."; break;
                }
            }
            canvas.text(note,box(37,fresh?162:192,363,26),14,soft);
        }
        if (!working && !failed) {
            if (done) {
                canvas.ring({51,269},13,white,1.4f);
                canvas.line({45,269},{49,273},white,1.8f);
                canvas.line({49,273},{57,264},white,1.8f);
                canvas.text(restartRequired?L"Restart Windows to finish":removing?L"Uninstall complete":L"Installation complete",
                            box(76,249,300,40),15,white,550);
                if (restartRequired) canvas.text(L"Windows won’t restart automatically.",box(76,285,300,24),14,soft);
            } else if (!removing) {
                canvas.text(package.directory.native(),box(37,fresh?186:228,350,26),13,muted);
                if (fresh) checkbox(defaultOutput,defaultOption,install.attachDefault,L"Set up APO on the Windows default output",
                                    install.attachDefault ? L"Recommended  ·  Also select it in Desk" :
                                                            L"Set up a playback device later in Desk.");
                ui::draw::toggle(canvas,defaults,{37,281},motion.sample(shortcutKnob,install.shortcut?1.f:0.f),hover==desktop);
                canvas.text(L"Create a desktop shortcut",box(89,272,201,40),14,hover==desktop?white:soft,500);
            }
        } else if (working) {
            const float percent = float(progress.load())/100;
            ui::draw::progress(canvas,box(37,272,310,4),percent,raised,white);
        }
        canvas.line({0,334.5f},{width,334.5f},border);
        wchar_t detail[80];
        swprintf_s(detail,L"Windows x64     ·     v%s",releases::version);
        std::wstring info = detail;
        if (!removing && !done) {
            swprintf_s(detail,L"     ·     %.1f MB",package.bytes/1048576.);
            info += detail;
        }
        canvas.text(info,box(36,361,321,44),13,muted,450);
        if (!working) {
            if (!done || !removing) {
                if (hover==cancel) canvas.fill(back,raised,8);
                canvas.text(done?L"Close":L"Cancel",back,15,hover==cancel?white:soft,500,1);
            }
            const auto label = done ? (removing?L"Finish":L"Open Lyra Desk") : failed?(firstInstall?L"Back to setup":L"Retry") :
                               removing?L"Uninstall":package.installed?L"Update":L"Install";
            ui::draw::button(canvas,defaults,button,label,{true,false,hover==primary,down==primary},ui::ButtonStyle::Primary);
            if (keyboard) {
                auto r = focus==details?reportButton:focus==desktop?option:focus==defaultOutput?defaultOption:focus==keepCable?cableOption:
                         focus==keepApo?apoOption:focus==primary?button:back;
                canvas.outline({r.left-3,r.top-3,r.right+3,r.bottom+3},soft,10);
            }
        }
        if (!canvas.end()) throw std::runtime_error("Could not display the setup window.");
    }
    LRESULT handle(UINT msg,WPARAM wp,LPARAM lp)
    {
        auto point = [&](bool screen=false) {
            POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if (screen) ScreenToClient(window,&p);
            return Point{p.x*96.f/dpi,p.y*96.f/dpi};
        };
        switch (msg) {
        case WM_NCCALCSIZE: return 0;
        case WM_NCHITTEST: {
            const auto p = point(true);
            return p.y<62 && p.x<width-96 ? HTCAPTION : HTCLIENT;
        }
        case WM_DPICHANGED: {
            dpi = float(HIWORD(wp));
            const auto r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
            redraw(); return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(window,&ps);
            try { if (!IsIconic(window)) paint(); }
            catch (const std::exception& e) {
                EndPaint(window,&ps);
                KillTimer(window,1);
                showError(window,describe(L"Display setup window",e));
                DestroyWindow(window); return 0;
            }
            EndPaint(window,&ps); return 0;
        }
        case WM_CREATE: case WM_SETTINGCHANGE:
            motion.preferences();
            updateTimer();
            redraw();
            return 0;
        case WM_SIZE: updateTimer(); return 0;
        case WM_TIMER: redraw(); return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,window,0};
            TrackMouseEvent(&track);
            const auto next = hit(point());
            if (next!=hover) { hover = next; redraw(); }
            return 0;
        }
        case WM_MOUSELEAVE: hover = none; redraw(); return 0;
        case WM_SETCURSOR:
            if (LOWORD(lp)==HTCLIENT) { SetCursor(LoadCursorW(nullptr,hover==none?IDC_ARROW:IDC_HAND)); return TRUE; }
            break;
        case WM_LBUTTONDOWN:
            keyboard = false; down = hit(point()); SetCapture(window); redraw(); return 0;
        case WM_LBUTTONUP: {
            const auto action = down;
            ReleaseCapture();
            if (action==hit(point())) activate(action);
            return 0;
        }
        case WM_CAPTURECHANGED: down = none; redraw(); return 0;
        case WM_KEYDOWN:
            if (busy() || (lp&(1L<<30))) return 0;
            if (wp==VK_ESCAPE) activate(cancel);
            else if (wp==VK_RETURN || wp==VK_SPACE) activate(focus);
            else if (wp==VK_TAB) {
                const int count = !error.empty()?3:done?(removing?1:2):removing || firstInstall?4:3;
                const Action order[] = {primary,cancel,!error.empty()?details:removing?keepCable:firstInstall?defaultOutput:desktop,
                                        removing?keepApo:desktop};
                int i = 0;
                while (i<count && order[i]!=focus) ++i;
                focus = order[(i+(GetKeyState(VK_SHIFT)<0?count-1:1))%count];
                keyboard = true; redraw();
            }
            return 0;
        case finished:
            worker.join(); updateTimer(); done = error.empty(); focus = primary; hover = none; redraw();
            if (!done) showError(window,error);
            else if (update && !restartRequired) activate(primary);
            return 0;
        case WM_CLOSE: if (!busy()) DestroyWindow(window); return 0;
        case WM_DESTROY: PostQuitMessage(!done?1:restartRequired?ERROR_SUCCESS_REBOOT_REQUIRED:0); return 0;
        }
        return DefWindowProcW(window,msg,wp,lp);
    }
};
LRESULT CALLBACK dispatch(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    auto* wizard = reinterpret_cast<Wizard*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        wizard = static_cast<Wizard*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        wizard->window = hwnd;
        wizard->dpi = float(GetDpiForWindow(hwnd));
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(wizard));
    }
    return wizard ? wizard->handle(msg,wp,lp) : DefWindowProcW(hwnd,msg,wp,lp);
}
}

int showWizard(HINSTANCE instance,int show,const Package& package,bool removing,bool update)
{
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance = instance;
    wc.lpfnWndProc = dispatch;
    wc.lpszClassName = L"LyraDeskSetup";
    wc.hIcon = LoadIconW(instance,MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassExW(&wc)) {
        const auto code = GetLastError();
        throw Failure(windowsError(L"Register the setup window class",code));
    }
    Wizard wizard{package,removing,update};
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int scale = GetDpiForSystem(), w = MulDiv(width,scale,96), h = MulDiv(height,scale,96);
    HWND window = CreateWindowExW(0,wc.lpszClassName,removing?L"Uninstall Lyra Desk":L"Lyra Desk Setup",
        WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,(work.left+work.right-w)/2,(work.top+work.bottom-h)/2,
        w,h,nullptr,nullptr,instance,&wizard);
    if (!window) {
        const auto code = GetLastError();
        throw Failure(windowsError(L"Create the setup window",code));
    }
    const auto frame = DWMNCRP_DISABLED;
    DwmSetWindowAttribute(window,DWMWA_NCRENDERING_POLICY,&frame,sizeof frame);
    if (update) wizard.activate(primary);
    ShowWindow(window,show);
    MSG msg;
    while (GetMessageW(&msg,nullptr,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return int(msg.wParam);
}
}

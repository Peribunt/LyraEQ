// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include "live_config.h"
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
enum Action { none, minimize, closeWindow, desktop, details, cancel, primary };
const Rect reportButton = box(37,251,157,38);
const Rect button = box(width-196,361,160,44), back = box(width-302,361,94,44);
const Rect option = box(31,272,247,40);
using ui::contains;

struct Wizard {
    const Package& package;
    bool removing, shortcut;
    HWND window = nullptr;
    float dpi = 96;
    ui::Canvas canvas;
    std::thread worker;
    std::atomic<unsigned> progress{0};
    std::wstring error;
    bool done = false, keyboard = false;
    bool routesRestored = true;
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
        if (!done && !removing && error.empty() && contains(option,p)) return desktop;
        return (!done || !removing) && contains(back,p) ? cancel : none;
    }
    void activate(Action action)
    {
        if (action==minimize) { ShowWindow(window,SW_MINIMIZE); return; }
        if (busy()) return;
        if (action==cancel || action==closeWindow) { DestroyWindow(window); return; }
        if (action==desktop) { shortcut = !shortcut; redraw(); return; }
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
        error.clear();
        progress = 0;
        worker = std::thread([this] {
            const auto hr = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            try {
                require(hr,L"Initialize the Windows setup worker");
                package.deploy(removing,shortcut,progress);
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
        canvas.text(heading,box(35,105,365,52),34,white,600);
        const auto line1 = removing ? (done ? L"The app and its shortcuts are gone." : L"Desk will close before the app is removed.") :
            done ? L"Open the app now or from the Start menu." :
            package.installed && !working ? L"Desk will close before the update." :
            engine==live::EngineStatus::Current ? L"Equalizer APO is already up to date." :
            working && progress>=90 ? L"Waiting for audio setup approval…" :
            engine==live::EngineStatus::Update ? L"Update Equalizer APO in place." : L"Check for Equalizer APO and install if missing.";
        if (failed) {
            const auto first = error.find(L"\n\n")+2;
            canvas.text(std::wstring_view(error).substr(first,error.find(L'\n',first)-first),box(37,166,350,26),15,soft,450);
            canvas.text(L"Open the report for details or to copy it for support.",box(37,192,357,26),14,soft);
            canvas.fill(reportButton,hover==details?raised:panel,7);
            canvas.text(L"View error details",reportButton,14,white,550,1);
        } else {
            canvas.text(line1,box(37,166,358,26),15,soft,450);
            canvas.text(removing && done && !routesRestored ? L"Check remaining app outputs in Windows Mixer." :
                        removing ? L"Your presets and audio files stay where they are." :
                        !done && engine!=live::EngineStatus::Current ? L"Audio changes require approval and restart playback." :
                        L"Choose playback outputs in Desk after setup.",box(37,192,363,26),14,soft);
        }
        if (!working && !failed) {
            if (done) {
                canvas.ring({51,269},13,white,1.4f);
                canvas.line({45,269},{49,273},white,1.8f);
                canvas.line({49,273},{57,264},white,1.8f);
                canvas.text(removing?L"Uninstall complete":L"Installation complete",box(76,249,280,40),15,white,550);
            } else {
                canvas.text(package.directory.native(),box(37,228,350,26),13,muted);
                if (!removing) {
                    ui::draw::toggle(canvas,defaults,{37,281},motion.sample(shortcutKnob,shortcut?1.f:0.f),hover==desktop);
                    canvas.text(L"Create a desktop shortcut",box(89,272,201,40),14,hover==desktop?white:soft,500);
                }
            }
        } else if (working) {
            const float percent = float(progress.load())/100;
            ui::draw::progress(canvas,box(37,272,310,4),percent,raised,white);
        }
        canvas.line({0,334.5f},{width,334.5f},border);
        wchar_t detail[80];
        swprintf_s(detail,L"Windows x64     ·     v%s",version);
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
            const auto label = done ? (removing?L"Finish":L"Open Lyra Desk") : failed?L"Retry" :
                               removing?L"Uninstall":package.installed?L"Update":L"Install";
            ui::draw::button(canvas,defaults,button,label,{true,false,hover==primary,down==primary},ui::ButtonStyle::Primary);
            if (keyboard) {
                auto r = focus==details?reportButton:focus==desktop?option:focus==primary?button:back;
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
                const int count = done && removing?1:!error.empty()?3:done || removing?2:3;
                const Action order[] = {primary,cancel,error.empty()?desktop:details};
                int i = focus==primary?0:focus==cancel?1:2;
                focus = order[(i+(GetKeyState(VK_SHIFT)<0?count-1:1))%count];
                keyboard = true; redraw();
            }
            return 0;
        case finished:
            worker.join(); updateTimer(); done = error.empty(); focus = primary; hover = none; redraw();
            if (!done) showError(window,error);
            return 0;
        case WM_CLOSE: if (!busy()) DestroyWindow(window); return 0;
        case WM_DESTROY: PostQuitMessage(done?0:1); return 0;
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

int showWizard(HINSTANCE instance,int show,const Package& package,bool removing)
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
    Wizard wizard{package,removing,package.shortcut};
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
    ShowWindow(window,show);
    MSG msg;
    while (GetMessageW(&msg,nullptr,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return int(msg.wParam);
}
}

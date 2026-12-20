// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "live_config.h"
#include "room_geometry.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <roapi.h>
#include <windowsx.h>
#include <utility>

using C = Control;
namespace {
LRESULT CALLBACK dispatch(HWND window, UINT msg, WPARAM wp, LPARAM lp)
{
    auto* desk = reinterpret_cast<Desk*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        desk = static_cast<Desk*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(desk));
        desk->window = window;
        desk->dpi = static_cast<float>(GetDpiForWindow(window));
    }
    return desk ? desk->message(msg,wp,lp) : DefWindowProcW(window,msg,wp,lp);
}
}

bool Desk::start(const fs::path& path,bool noSync,bool checkUpdates)
{
    const auto frame = DWMNCRP_DISABLED;
    DwmSetWindowAttribute(window,DWMWA_NCRENDERING_POLICY,&frame,sizeof frame);
    motion.preferences();
    DragAcceptFiles(window,TRUE);
    audio.noSync = noSync;
    preferences(false);
    loadSession();
    if (checkUpdates && !noSync) checkUpdate(false);
    SetTimer(window,1,16,nullptr);
    if (!path.empty()) open(path);
    return true;
}

LRESULT Desk::message(UINT msg, WPARAM wp, LPARAM lp)
{
    auto point = [&](bool screen) {
        POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if (screen) ScreenToClient(window,&p);
        return Point{p.x*96.f/dpi,p.y*96.f/dpi};
    };
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp && IsZoomed(window)) {
            MONITORINFO monitor{sizeof monitor};
            GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);
            reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0] = monitor.rcWork;
        }
        return 0;
    case WM_GETMINMAXINFO: {
        const UINT scale = GetDpiForWindow(window);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {MulDiv(1000,scale,96),MulDiv(650,scale,96)};
        return 0;
    }
    case WM_NCHITTEST: {
        const auto p = point(true);
        if (!IsZoomed(window)) {
            const bool left = p.x < 6, right = p.x > width-6;
            if (p.y < 6) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (p.y > height-6) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right) return left ? HTLEFT : HTRIGHT;
        }
        return menu==C::None && p.y<62 && hitAt(p).id==C::None ? HTCAPTION : HTCLIENT;
    }
    case WM_DPICHANGED: {
        dpi = static_cast<float>(HIWORD(wp));
        const auto* r = reinterpret_cast<RECT*>(lp);
        SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        refresh();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SETTINGCHANGE: motion.preferences(); refresh(); return 0;
    case WM_SIZE: refresh(); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(window,&ps);
        const bool ok = IsIconic(window) || paint();
        EndPaint(window,&ps);
        if (!ok) SetTimer(window,2,300,nullptr);
        return 0;
    }
    case WM_TIMER: {
        if (wp == 2) { KillTimer(window,2); refresh(); return 0; }
        const auto now = GetTickCount64();
        const float l = audio.left, r = audio.right, hl = audio.holdL, hr = audio.holdR;
        const bool installing = audio.installing();
        const auto inputs = audio.inputRevision;
        const bool listening = !audio.monitorInput.source().empty();
        const bool active = installing || audio.updating(), tap = audio.tap, available = audio.available;
        const bool visible = animating();
        const bool devices = audio.tick(visible && !approximate);
        correctionTick();
        analysisTick();
        trackingTick();
        if (updateCheck.valid() && updateCheck.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            updateStatus = updateCheck.get();
            if (!advanced || page!=3) notify(updateStatus);
            refresh();
        }
        if ((menu==C::Inputs && inputs!=audio.inputRevision) || listening==audio.monitorInput.source().empty()) refresh();
        if (devices) {
            updateHeadset();
            if (menu==C::Outputs) { scroll = 0; hover = {}; }
            apply();
        }
        if (pending && now >= updateAt) apply();
        if (modified && !pending && !audio.installing() && !audio.updating() && now>=updateAt+500) {
            saveSession();
            updateAt = now+4500;
        }
        const bool moving = !waves.empty(), sounding = waves.sounding();
        const int bpm = waves.bpm();
        if (devices || !visible || approximate || !audio.available) waves.clear();
        else waves.advance(now,audio.levels,float(acoustics::soundSpeed(room)),std::hypot(room.width,room.depth));
        if ((motion.active && !IsIconic(window)) || active || devices || moving || !waves.empty() || (visible && approximate) ||
            bpm!=waves.bpm() || sounding!=waves.sounding() ||
            available!=audio.available || tap!=audio.tap || l!=audio.left || r!=audio.right ||
            hl!=audio.holdL || hr!=audio.holdR) refresh();
        if (!audio.message.empty()) notify(std::exchange(audio.message,{}));
        if (!toast.empty() && now >= toastUntil) { toast.clear(); refresh(); }
        return 0;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,window,0};
        TrackMouseEvent(&track);
        move(point(false));
        return 0;
    }
    case WM_MOUSELEAVE:
        if (pressed.id==C::None) { hover = {}; mouse = {-1,-1}; refresh(); }
        return 0;
    case WM_RBUTTONUP:
        if (roomView && !advanced && menu==C::None && pressed.id==C::None) {
            wallOrigin = point(false);
            const int face = camera.pick(wallOrigin);
            if (face>=0) {
                finishSize(true);
                surface = face;
                inspector = 0;
                menu = C::WallMenu;
                refresh();
            }
        }
        return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        mouse = point(false);
        down(msg==WM_LBUTTONDBLCLK);
        return 0;
    case WM_LBUTTONUP:
        mouse = point(false);
        up();
        return 0;
    case WM_CAPTURECHANGED: pressed = {}; refresh(); return 0;
    case WM_KILLFOCUS: finishSize(true); focusSearch(false); menu = C::None; refresh(); return 0;
    case WM_MOUSEWHEEL:
        mouse = point(true);
        wheel(GET_WHEEL_DELTA_WPARAM(wp)/static_cast<float>(WHEEL_DELTA));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp)==HTCLIENT) {
            const Hit target = pressed.id == C::None ? hover : pressed;
            const auto id = target.id;
            auto cursor = id == C::None ? IDC_ARROW : id == C::Plot ? IDC_CROSS :
                          id == C::Node || id == C::RoomPoint || id == C::Orbit || (pressed.id == C::Face && changed) ? IDC_SIZEALL :
                          id == C::Aim || id == C::BeamEdge ? IDC_CROSS :
                          id == C::SearchField || id == C::Readout || (id==C::Dimension && target==editing) ? IDC_IBEAM :
                          id == C::Dimension ? (target.index == 2 ? IDC_SIZENS : IDC_SIZEWE) :
                          parameter(id) && !target.index ? IDC_SIZEWE : IDC_HAND;
            SetCursor(LoadCursorW(nullptr,cursor));
            return TRUE;
        }
        break;
    case WM_CHAR:
        if (editing.id!=C::None) sizeChar(static_cast<wchar_t>(wp));
        else if (advanced && page==0 && menu==C::None) correctionChar(static_cast<wchar_t>(wp));
        return 0;
    case WM_KEYDOWN:
        if (editing.id!=C::None) sizeKey(wp);
        else if (advanced && page==0 && menu==C::None && correctionKey(wp)) return 0;
        else if (wp==VK_ESCAPE) {
            if (menu==C::None) advanced = false;
            menu = C::None; toast.clear(); refresh();
        }
        else if (advanced && page==1 && wp==VK_SPACE && !(lp & (1LL<<30))) trackingSpace();
        else if (GetKeyState(VK_CONTROL)<0) {
            if (wp=='Z') activate(C::Undo);
            if (wp=='Y') activate(C::Redo);
            if (wp=='S') activate(C::SaveEq);
            if (wp=='O') activate(C::OpenEq);
            if (wp=='C') activate(C::CopyCurve);
            if (wp=='V') activate(C::PasteCurve);
        } else if (wp==VK_DELETE && !advanced && menu==C::None) {
            if (!roomView) activate(C::Remove);
            else if (inspector>=2 && inspector<=room.speakerCount+1) activate(C::RemoveSpeaker);
        }
        return 0;
    case WM_DROPFILES: {
        finishSize(false);
        HDROP drop = reinterpret_cast<HDROP>(wp);
        const auto length = DragQueryFileW(drop,0,nullptr,0);
        std::wstring file(length+1,L'\0');
        DragQueryFileW(drop,0,file.data(),length+1);
        DragFinish(drop);
        file.resize(length);
        if (!file.empty()) open(file);
        return 0;
    }
    case WM_CLOSE:
        if (audio.installing()) { notify(L"Wait for output setup to finish before closing Desk."); return 0; }
        finishSize(true);
        if (pending) apply();
        if (modified) saveSession();
        DestroyWindow(window);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(),&argc);
    fs::path path;
    bool noSync = false, skipUpdate = false;
    for (int i=1;i<argc;++i) {
        const std::wstring_view arg = args[i];
        if (arg==L"--no-sync") noSync = true;
        else if (arg==L"--no-update") skipUpdate = true;
        else if (arg==L"--data-dir" && i+1<argc) live::dataOverride = fs::absolute(args[++i]);
        else if (arg==L"--config" && i+1<argc) {
            live::configOverride = fs::absolute(args[++i]);
            if (_wcsicmp(live::configOverride.extension().c_str(),L".txt")) { LocalFree(args); return 87; }
        }
        else if (arg.substr(0,2)==L"--" || !path.empty()) { LocalFree(args); return 87; }
        else path = fs::absolute(args[i]);
    }
    LocalFree(args);
    HANDLE singleton = CreateMutexW(nullptr,FALSE,noSync ? nullptr : L"Local\\LyraDesk.Controller");
    if (!singleton) return 1;
    if (!noSync && GetLastError()==ERROR_ALREADY_EXISTS) {
        if (auto existing = FindWindowW(L"LyraDesk",nullptr)) {
            if (IsIconic(existing)) ShowWindow(existing,SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(singleton);
        return 0;
    }
    struct ControllerLock { HANDLE h; ~ControllerLock(){ CloseHandle(h); } } lock{singleton};
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 1;
    struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance = instance;
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = dispatch;
    wc.lpszClassName = L"LyraDesk";
    wc.hIcon = LoadIconW(instance,MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassExW(&wc)) return 1;
    Desk desk;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int scale = GetDpiForSystem();
    const int w = std::min<int>(work.right-work.left,MulDiv(1160,scale,96));
    const int h = std::min<int>(work.bottom-work.top,MulDiv(720,scale,96));
    HWND window = CreateWindowExW(0,wc.lpszClassName,L"Lyra EQ — Desk",WS_OVERLAPPEDWINDOW,
        (work.left+work.right-w)/2,(work.top+work.bottom-h)/2,w,h,nullptr,nullptr,instance,&desk);
    if (!window) return 1;
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr,exe,std::size(exe));
    std::error_code ec;
    const bool installed = fs::is_regular_file(fs::path(exe).parent_path()/L"Uninstall.exe",ec);
    if (!desk.start(path,noSync,installed && !skipUpdate)) return 1;
    ShowWindow(window,show);
    MSG msg;
    while (GetMessageW(&msg,nullptr,0,0)>0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

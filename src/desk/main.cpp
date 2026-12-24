// SPDX-License-Identifier: GPL-2.0-or-later
#include "desk.h"
#include "live_config.h"
#include <algorithm>
#include <ui/commands.h>
#include <shellapi.h>
#include <roapi.h>
#include <windowsx.h>
#include <utility>

using C = Control;
namespace {
constexpr UINT trayEvent = WM_APP+1;
const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

bool trayIcon(HWND window,bool add,bool tracking=false)
{
    NOTIFYICONDATAW icon{sizeof icon};
    icon.hWnd = window;
    icon.uID = 1;
    if (!add) return Shell_NotifyIconW(NIM_DELETE,&icon);
    icon.uFlags = NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP;
    icon.uCallbackMessage = trayEvent;
    icon.hIcon = LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
    wcscpy_s(icon.szTip,tracking ? L"Lyra EQ · Camera on" : L"Lyra EQ");
    if (!Shell_NotifyIconW(NIM_ADD,&icon)) return false;
    icon.uVersion = NOTIFYICON_VERSION_4;
    if (Shell_NotifyIconW(NIM_SETVERSION,&icon)) return true;
    Shell_NotifyIconW(NIM_DELETE,&icon);
    return false;
}

void showDesk(HWND window)
{
    ShowWindow(window,IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
}

void trayMenu(HWND window,POINT at)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) { showDesk(window); return; }
    AppendMenuW(menu,MF_STRING,1,L"Open Lyra EQ");
    SetMenuDefaultItem(menu,1,FALSE);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,2,L"Quit Lyra EQ");
    SetForegroundWindow(window);
    const auto choice = TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|TPM_NONOTIFY,
                                      at.x,at.y,0,window,nullptr);
    DestroyMenu(menu);
    PostMessageW(window,WM_NULL,0,0);
    if (choice==1) showDesk(window);
    if (choice==2) PostMessageW(window,WM_CLOSE,live::quitDesk,0);
}

constexpr ui::Command<C> shortcuts[] = {
    {{C::Undo},L"Undo",{'Z',true}}, {{C::Redo},L"Redo",{'Y',true}},
    {{C::SaveEq},L"Save preset",{'S',true}}, {{C::OpenEq},L"Open preset",{'O',true}},
    {{C::CopyCurve},L"Copy EQ config",{'C',true}}, {{C::PasteCurve},L"Paste curve",{'V',true}}
};
}

bool Desk::start(const fs::path& path,bool noSync,bool installed,bool skipUpdate)
{
    DragAcceptFiles(window,TRUE);
    audio.noSync = noSync;
    preferences(false);
    loadSession();
    mixer.load(live::dataFolder(),noSync);
    correction.start();
    if (installed && !noSync && live::dataOverride.empty() && live::configOverride.empty()) {
        wchar_t guid[39];
        DWORD bytes = sizeof guid;
        if (RegGetValueW(HKEY_CURRENT_USER,live::uninstallKey,live::firstPlayback,RRF_RT_REG_SZ,
                         nullptr,guid,&bytes)==ERROR_SUCCESS) setupOutput = guid;
    }
    installedDesk = installed;
    if (startupCheck && !skipUpdate && !noSync) checkUpdate(true);
    SetTimer(window,1,16,nullptr);
    if (!path.empty()) open(path);
    return true;
}

LRESULT Desk::message(UINT msg, WPARAM wp, LPARAM lp)
{
    if (inTray && msg==taskbarCreated) {
        if (!trayIcon(window,true,tracking.active())) showDesk(window);
        return 0;
    }
    switch (msg) {
    case trayEvent:
        if (inTray) {
            switch (LOWORD(lp)) {
            case NIN_SELECT: case NIN_KEYSELECT: showDesk(window); break;
            case WM_CONTEXTMENU: trayMenu(window,{GET_X_LPARAM(wp),GET_Y_LPARAM(wp)}); break;
            }
        }
        return 0;
    case WM_SHOWWINDOW:
        if (wp && inTray) {
            inTray = false;
            trayIcon(window,false);
            SetTimer(window,1,16,nullptr);
            refresh();
        }
        break;
    case WM_DESTROY:
        if (inTray) trayIcon(window,false);
        break;
    case WM_NCHITTEST: {
        const auto p = pointer(lp,true);
        if (!IsZoomed(window)) {
            const bool left = p.x < 6, right = p.x > width-6;
            if (p.y < 6) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (p.y > height-6) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right) return left ? HTLEFT : HTRIGHT;
        }
        return menu==C::None && p.y<62 && hitAt(p).id==C::None ? HTCAPTION : HTCLIENT;
    }
    case WM_PAINT:
        if (pressed && roomView && !mixerView && !advanced) {
            // Continuous orbit/position paints outrank WM_TIMER. Queue a due
            // tick so the live meter and pending audio edits advance between frames.
            MSG timer;
            PeekMessageW(&timer,window,WM_TIMER,WM_TIMER,PM_NOREMOVE);
        }
        break;
    case WM_TIMER: {
        if (wp!=1) break;
        const auto now = GetTickCount64();
        const float l = audio.left, r = audio.right, hl = audio.holdL, hr = audio.holdR;
        const bool installing = audio.installing();
        const auto inputs = audio.inputRevision;
        const bool listening = !audio.monitorInput.source().empty();
        const bool active = installing || audio.updating(), tap = audio.tap, available = audio.available;
        const bool devices = audio.tick();
        // Setup may have restarted Windows Audio. Wait for that exact output,
        // not the first device to return, and never replace a saved selection.
        if (!setupOutput.empty() && devices) {
            const bool routing = !resumeOutput.empty() || routePhase!=RoutePhase::Off;
            const int target = installedPlaybackIndex(audio.devices,setupOutput);
            if (!routing && target>=0 && live::owned(setupOutput) &&
                acceptInstalledPlayback(audio.selected,audio.devices[target])) {
                audio.setOutputs(std::move(audio.selected));
                audio.watch(target);
                modified = true;
            }
            // A saved copy of this GUID may return later than the other
            // devices after Windows Audio restarts.
            const bool different = !audio.selected.empty() && std::none_of(audio.selected.begin(),audio.selected.end(),
                [&](const auto& id){ return !_wcsicmp(id.c_str(),setupOutput.c_str()); });
            if (routing || target>=0 || different) {
                RegDeleteKeyValueW(HKEY_CURRENT_USER,live::uninstallKey,live::firstPlayback);
                setupOutput.clear();
            }
        }
        routingTick(devices || inputs!=audio.inputRevision);
        mixerTick();
        correctionTick();
        analysisTick();
        hearingTick();
        trackingTick();
        updateTick();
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
        if (inTray) return 0;
        if (active || devices || animating() ||
            available!=audio.available || tap!=audio.tap || l!=audio.left || r!=audio.right ||
            hl!=audio.holdL || hr!=audio.holdR) refresh();
        if (!audio.message.empty()) notify(std::exchange(audio.message,{}));
        if (!toast.empty() && now >= toastUntil) { toast.clear(); refresh(); }
        return 0;
    }
    case WM_RBUTTONUP:
        if (roomView && !advanced && !mixerView && menu==C::None && pressed.id==C::None) {
            wallOrigin = pointer(lp);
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
    case WM_KILLFOCUS:
        hearingTest.playback.stop();
        finishSize(true);
        focusSearch(false);
        menu = C::None;
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp)==HTCLIENT) {
            const Hit target = pressed.id == C::None ? hover : pressed;
            const auto id = target.id;
            auto cursor = id == C::None || id==C::UpdatePanel ? IDC_ARROW : id == C::Plot ? IDC_CROSS :
                          id == C::Node || id == C::RoomPoint || id == C::Orbit || id == C::AppRoute || (pressed.id == C::Face && changed) ? IDC_SIZEALL :
                          id == C::Aim || id == C::BeamEdge ? IDC_CROSS :
                          id == C::SearchField || id == C::Readout || (id==C::Dimension && target==editing) ? IDC_IBEAM :
                          id == C::Dimension ? (target.index == 2 ? IDC_SIZENS : IDC_SIZEWE) :
                          id==C::AppVolume || (parameter(id) && !target.index) ? IDC_SIZEWE : IDC_HAND;
            SetCursor(LoadCursorW(nullptr,cursor));
            return TRUE;
        }
        break;
    case WM_CHAR:
        if (editing.id!=C::None) sizeChar(static_cast<wchar_t>(wp));
        else if (advanced && page==0 && menu==C::None) correctionChar(static_cast<wchar_t>(wp));
        return 0;
    case WM_KEYDOWN:
        if (wp==VK_ESCAPE && updateNotice && menu==C::None) { updateNotice = false; refresh(); }
        else if (editing.id!=C::None) sizeKey(wp);
        else if (advanced && page==0 && menu==C::None && correctionKey(wp)) return 0;
        else if (wp==VK_ESCAPE && advanced && page==hearingPage && menu==C::None &&
                 (hearingTest.stage==HearingSession::Testing || hearingTest.playback.busy())) {
            hearingTest.reset();
            refresh();
        }
        else if (wp==VK_ESCAPE && pressed.id==C::AppRoute) {
            releasePointer();
            changed = false;
            refresh();
        }
        else if (wp==VK_ESCAPE) {
            if (menu==C::None) advanced = mixerView = effectsView = false;
            menu = C::None; toast.clear(); refresh();
        }
        else if (menu==C::None && advanced && page==1 && tracking.step && wp==VK_SPACE && !(lp & (1LL<<30))) trackingSpace();
        else if (wp==VK_TAB) return Host::message(msg,wp,lp);
        else if (keyboard && focus && (wp==VK_RETURN || wp==VK_SPACE)) {
            if (lp & (1LL<<30)) return 0;
            if (parameter(focus.id)) {
                if (focus.index) adjust(focus,float(focus.index));
                else if (focus.id!=C::InputGain && focus.id!=C::HearingLevel) editSize({C::Readout,int(focus.id)});
            } else {
                menu=C::None;
                activate(focus);
            }
        } else if (keyboard && focus.id==C::AppVolume && (wp==VK_LEFT || wp==VK_RIGHT)) {
            if (mixerEnabled() && size_t(focus.index)<mixer.apps.size() && mixer.apps[focus.index].adjustable) {
                const auto volume = mixer.apps[focus.index].volume;
                mixer.volume(focus.index,std::clamp(volume+(wp==VK_LEFT ? -.01f : .01f),0.f,1.f));
                refresh();
            }
        } else if (keyboard && parameter(focus.id) && (wp==VK_LEFT || wp==VK_RIGHT)) {
            adjust(focus,wp==VK_LEFT?-1.f:1.f);
        } else if (const auto command=ui::shortcut(shortcuts,ui::Chord::current(wp))) {
            activate(command);
        } else if (wp==VK_DELETE && !advanced && !mixerView && !effectsView && menu==C::None && GetKeyState(VK_CONTROL)>=0) {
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
    case WM_ENDSESSION:
        if (!wp) return 0;
        [[fallthrough]];
    case WM_CLOSE:
        hearingTest.playback.stop();
        if (msg==WM_CLOSE && (audio.installing() || routePhase==RoutePhase::Starting || routePhase==RoutePhase::Installing)) {
            if (inTray) showDesk(window);
            notify(L"Finish audio setup before closing Desk.");
            return 0;
        }
        finishSize(true);
        if (pending) apply();
        if (modified) saveSession();
        if (msg==WM_CLOSE && wp!=live::quitDesk && !audio.noSync) {
            if (inTray) return 0;
            if (!trayIcon(window,true,tracking.active())) {
                ShowWindow(window,SW_MINIMIZE);
                return 0;
            }
            // Keep the controller, relay and mixer worker alive. Only the
            // foreground meters and previews need the display refresh rate.
            inTray = true;
            scheduleAnimation(false);
            SetTimer(window,1,tracking.active() ? 30 : 100,nullptr);
            ShowWindow(window,SW_HIDE);
            return 0;
        }
        if (routePhase!=RoutePhase::Off) stopRouting(true);
        DestroyWindow(window);
        return 0;
    }
    return Host::message(msg,wp,lp);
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
        if (auto existing = FindWindowW(L"LyraDesk",nullptr)) showDesk(existing);
        CloseHandle(singleton);
        return 0;
    }
    struct ControllerLock { HANDLE h; ~ControllerLock(){ CloseHandle(h); } } lock{singleton};
    if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED))) return 1;
    struct Apartment { ~Apartment() { RoUninitialize(); } } apartment;
    Desk desk;
    if (!desk.create(instance,{L"LyraDesk",L"Lyra EQ — Desk",1160,720,1000,650,true,
                               LoadIconW(instance,MAKEINTRESOURCEW(1))})) return 1;
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr,exe,std::size(exe));
    std::error_code ec;
    const bool installed = fs::is_regular_file(fs::path(exe).parent_path()/L"Uninstall.exe",ec);
    if (!desk.start(path,noSync,installed,skipUpdate)) return 1;
    return desk.run(show);
}

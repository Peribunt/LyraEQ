// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/window.h>
#include <dwmapi.h>

namespace ui {
namespace {
constexpr UINT_PTR animationTimer=0x4c01;
LRESULT CALLBACK dispatch(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp)
{
    auto* self=reinterpret_cast<NativeWindow*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if (msg==WM_NCCREATE) {
        self=static_cast<NativeWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        self->window=hwnd;
        self->dpi=float(GetDpiForWindow(hwnd));
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd,msg,wp,lp);
    const auto result=self->message(msg,wp,lp);
    if (msg==WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        self->window=nullptr;
    }
    return result;
}
}

NativeWindow::~NativeWindow()
{
    if (window) DestroyWindow(window);
}

bool NativeWindow::create(HINSTANCE instance,const WindowOptions& o)
{
    if (window) return false;
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance=instance;
    wc.style=CS_DBLCLKS;
    wc.lpfnWndProc=dispatch;
    wc.lpszClassName=o.className;
    wc.hIcon=o.icon;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    minWidth=o.minWidth; minHeight=o.minHeight; customFrame=o.customFrame;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    const int scale=GetDpiForSystem();
    const int w=std::min<int>(work.right-work.left,MulDiv(o.width,scale,96));
    const int h=std::min<int>(work.bottom-work.top,MulDiv(o.height,scale,96));
    if (!CreateWindowExW(0,o.className,o.title,WS_OVERLAPPEDWINDOW,(work.left+work.right-w)/2,
                         (work.top+work.bottom-h)/2,w,h,nullptr,nullptr,instance,this)) return false;
    if (customFrame) {
        const auto frame=DWMNCRP_DISABLED;
        DwmSetWindowAttribute(window,DWMWA_NCRENDERING_POLICY,&frame,sizeof frame);
    }
    return true;
}

int NativeWindow::run(int show)
{
    ShowWindow(window,show);
    MSG msg{};
    while (GetMessageW(&msg,nullptr,0,0)>0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return int(msg.wParam);
}

Point NativeWindow::pointer(LPARAM lp,bool screen) const
{
    POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if (screen) ScreenToClient(window,&p);
    return {p.x*96.f/dpi,p.y*96.f/dpi};
}

void NativeWindow::scheduleAnimation(bool active)
{
    if (active==ticking) return;
    if (active) SetTimer(window,animationTimer,16,nullptr);
    else KillTimer(window,animationTimer);
    ticking=active;
}

LRESULT NativeWindow::message(UINT msg,WPARAM wp,LPARAM lp)
{
    switch (msg) {
    case WM_NCCALCSIZE:
        if (!customFrame) break;
        if (wp && IsZoomed(window)) {
            MONITORINFO monitor{sizeof monitor};
            GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);
            reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0]=monitor.rcWork;
        }
        return 0;
    case WM_GETMINMAXINFO: {
        const auto scale=GetDpiForWindow(window);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={MulDiv(minWidth,scale,96),MulDiv(minHeight,scale,96)};
        return 0;
    }
    case WM_DPICHANGED: {
        dpi=float(HIWORD(wp));
        const auto* r=reinterpret_cast<RECT*>(lp);
        SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        refresh(); return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        if (wp==SIZE_MINIMIZED) scheduleAnimation(false);
        refresh(); return 0;
    case WM_TIMER: if (wp==animationTimer) { refresh(); return 0; } break;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}
}

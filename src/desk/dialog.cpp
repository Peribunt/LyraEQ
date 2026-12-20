// SPDX-License-Identifier: GPL-2.0-or-later
#include "dialog.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <string>

// Setup can report an error before DirectX or COM has initialized. Use the
// native modal loop, accessible child controls and a device-independent GDI skin.
namespace {
constexpr COLORREF background = RGB(23,23,22), foreground = RGB(247,246,242);
constexpr COLORREF secondary = RGB(208,208,204), border = RGB(64,64,62);
constexpr int copyId = 101, bodyId = 102;

struct Dialog {
    const wchar_t* heading;
    const wchar_t* action;
    DialogTone tone;
    std::wstring text;
    HWND window{}, body{}, title{}, copy{}, accept{}, cancel{};
    HFONT normal{}, bold{}, large{};
    HBRUSH panel = CreateSolidBrush(background);
    int dpi = 96, footer = 0;

    ~Dialog() { clearFonts(); DeleteObject(panel); }
    void clearFonts() {
        if (normal) DeleteObject(normal);
        if (large) DeleteObject(large);
        if (bold) DeleteObject(bold);
    }
    int px(int n) const { return MulDiv(n,dpi,96); }
    HFONT font(int size,int weight) const {
        return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    }
    void layout(RECT anchor) {
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&monitor);
        const auto& work = monitor.rcWork;
        const int pad = px(16), width = std::min<int>(px(464),work.right-work.left-px(32));
        clearFonts();
        normal = font(13,FW_NORMAL); bold = font(13,FW_SEMIBOLD); large = font(17,FW_SEMIBOLD);
        SendMessageW(title,WM_SETFONT,WPARAM(large),FALSE);
        SendMessageW(body,WM_SETFONT,WPARAM(normal),FALSE);
        for (auto button : {copy,cancel,accept}) if (button) SendMessageW(button,WM_SETFONT,WPARAM(bold),FALSE);
        MoveWindow(title,pad+px(28),px(12),width-2*pad-px(28),px(24),FALSE);
        const int top = px(45), content = width-2*pad;
        auto dc = GetDC(body);
        auto previous = SelectObject(dc,normal);
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc,&metrics);
        SelectObject(dc,previous);
        ReleaseDC(body,dc);
        // Measure the actual wrapped edit text, including unbroken paths and GUIDs.
        ShowScrollBar(body,SB_VERT,FALSE);
        MoveWindow(body,pad,top,content,px(50),FALSE);
        SendMessageW(body,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
        const int lines = int(SendMessageW(body,EM_GETLINECOUNT,0,0));
        const int available = std::min<int>(px(490),work.bottom-work.top-px(260));
        const int capacity = std::max(2,available/int(metrics.tmHeight));
        const int bodyHeight = std::min(lines,capacity)*metrics.tmHeight+px(4);
        MoveWindow(body,pad,top,content,bodyHeight,FALSE);
        ShowScrollBar(body,SB_VERT,lines>capacity);
        footer = top+bodyHeight+px(11);
        const int height = footer+px(52), y = footer+px(11), h = px(30);
        const int primary = px(action ? 132 : 76);
        MoveWindow(copy,pad,y,px(92),h,FALSE);
        MoveWindow(accept,width-pad-primary,y,primary,h,FALSE);
        if (cancel) MoveWindow(cancel,width-pad-primary-px(84),y,px(76),h,FALSE);
        RECT frame{0,0,width,height};
        AdjustWindowRectExForDpi(&frame,GetWindowLongW(window,GWL_STYLE),FALSE,GetWindowLongW(window,GWL_EXSTYLE),dpi);
        const int w=frame.right-frame.left, hOuter=frame.bottom-frame.top;
        const int x0 = std::max<int>(work.left,std::min<int>(work.right-w,(anchor.left+anchor.right-w)/2));
        const int y0 = std::max<int>(work.top,std::min<int>(work.bottom-hOuter,(anchor.top+anchor.bottom-hOuter)/2));
        SetWindowPos(window,nullptr,x0,y0,w,hOuter,SWP_NOZORDER|SWP_NOACTIVATE);
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_ERASE);
    }
    void copyDetails() {
        DWORD start=0,end=0;
        SendMessageW(body,EM_GETSEL,WPARAM(&start),LPARAM(&end));
        SendMessageW(body,EM_SETSEL,0,-1);
        const auto sequence = GetClipboardSequenceNumber();
        SendMessageW(body,WM_COPY,0,0);
        SendMessageW(body,EM_SETSEL,start,end);
        SetWindowTextW(copy,GetClipboardSequenceNumber()!=sequence ? L"Copied" : L"Copy failed");
        SetTimer(window,1,1600,nullptr);
    }
    static LRESULT CALLBACK control(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR ref) {
        auto& self = *reinterpret_cast<Dialog*>(ref);
        if (msg==WM_KEYDOWN && wp=='C' && GetKeyState(VK_CONTROL)<0) {
            DWORD start=0,end=0;
            SendMessageW(self.body,EM_GETSEL,WPARAM(&start),LPARAM(&end));
            if (w!=self.body || start==end) { self.copyDetails(); return 0; }
        }
        if (msg==WM_MOUSEMOVE && w!=self.body) {
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};
            TrackMouseEvent(&track);
            InvalidateRect(w,nullptr,FALSE);
        } else if (msg==WM_MOUSELEAVE) InvalidateRect(w,nullptr,FALSE);
        return DefSubclassProc(w,msg,wp,lp);
    }
    bool create() {
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window,20,&dark,sizeof(dark));
        SetWindowTextW(window,L"Lyra EQ");
        auto child = [&](const wchar_t* cls,const wchar_t* label,int id,DWORD flags) {
            const auto w = CreateWindowExW(0,cls,label,WS_CHILD|WS_VISIBLE|flags,0,0,1,1,window,
                                          HMENU(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
            if (w && id) SetWindowSubclass(w,control,1,DWORD_PTR(this));
            return w;
        };
        title = child(L"STATIC",heading,0,SS_NOPREFIX|SS_CENTERIMAGE);
        body = child(L"EDIT",text.c_str(),bodyId,ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_TABSTOP);
        copy = child(L"BUTTON",L"Copy details",copyId,BS_OWNERDRAW|WS_TABSTOP);
        if (action) cancel = child(L"BUTTON",L"Cancel",IDCANCEL,BS_OWNERDRAW|WS_TABSTOP);
        accept = child(L"BUTTON",action?action:L"Close",IDOK,BS_OWNERDRAW|WS_TABSTOP);
        if (!title || !body || !copy || !accept || (action && !cancel)) return false;
        RECT anchor{};
        const auto owner = GetWindow(window,GW_OWNER);
        if (!owner || IsIconic(owner) || !GetWindowRect(owner,&anchor)) {
            POINT pt{}; GetCursorPos(&pt);
            MONITORINFO monitor{sizeof(monitor)};
            GetMonitorInfoW(MonitorFromPoint(pt,MONITOR_DEFAULTTONEAREST),&monitor);
            anchor = monitor.rcWork;
        }
        dpi = GetDpiForWindow(window);
        layout(anchor);
        SendMessageW(window,DM_SETDEFID,action?IDCANCEL:IDOK,0);
        SetFocus(action?cancel:accept);
        return true;
    }
    void drawButton(const DRAWITEMSTRUCT& item) const {
        const auto dc = item.hDC;
        auto r = item.rcItem;
        const bool primary = item.CtlID==IDOK, focus = item.itemState&ODS_FOCUS;
        POINT pt{}; GetCursorPos(&pt); ScreenToClient(item.hwndItem,&pt);
        const bool hot = PtInRect(&r,pt), down = item.itemState&ODS_SELECTED;
        const auto fill = primary ? (down?secondary:hot?RGB(255,255,255):foreground) :
                          down?border:hot?RGB(55,55,53):item.CtlID==copyId?background:RGB(41,41,39);
        FillRect(dc,&r,panel);
        const int saved = SaveDC(dc);
        SelectObject(dc,GetStockObject(DC_PEN)); SelectObject(dc,GetStockObject(DC_BRUSH));
        SetDCPenColor(dc,focus?foreground:fill); SetDCBrushColor(dc,fill);
        RoundRect(dc,0,0,r.right,r.bottom,px(12),px(12));
        if (primary && focus) {
            SelectObject(dc,GetStockObject(NULL_BRUSH)); SetDCPenColor(dc,background);
            RoundRect(dc,px(3),px(3),r.right-px(3),r.bottom-px(3),px(8),px(8));
        }
        SelectObject(dc,bold); SetBkMode(dc,TRANSPARENT); SetTextColor(dc,primary?background:foreground);
        wchar_t label[96]; GetWindowTextW(item.hwndItem,label,96);
        DrawTextW(dc,label,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_CENTER|DT_NOPREFIX);
        RestoreDC(dc,saved);
    }
    void paint() const {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(window,&ps);
        RECT r{}; GetClientRect(window,&r);
        r.top=footer; r.bottom=footer+1;
        SetDCBrushColor(dc,border); FillRect(dc,&r,HBRUSH(GetStockObject(DC_BRUSH)));
        const COLORREF ink = tone==DialogTone::Error ? RGB(255,146,135) :
                            tone==DialogTone::Warning ? RGB(242,196,122) : foreground;
        SelectObject(dc,GetStockObject(NULL_PEN)); SelectObject(dc,GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc,ink);
        const int bars[] = {3,7,10,5,7,2};
        for (int i=0;i<6;++i) RoundRect(dc,px(16+i*3),px(24-bars[i]),px(18+i*3),px(24+bars[i]),px(2),px(2));
        EndPaint(window,&ps);
    }
    static INT_PTR CALLBACK dispatch(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto self = reinterpret_cast<Dialog*>(GetWindowLongPtrW(w,DWLP_USER));
        if (msg==WM_INITDIALOG) {
            self = reinterpret_cast<Dialog*>(lp);
            self->window=w;
            SetWindowLongPtrW(w,DWLP_USER,lp);
            if (!self->create()) EndDialog(w,IDCANCEL);
            return FALSE;
        }
        if (!self) return FALSE;
        switch (msg) {
        case WM_COMMAND:
            if (HIWORD(wp)!=BN_CLICKED) return FALSE;
            if (LOWORD(wp)==copyId) self->copyDetails();
            else if (LOWORD(wp)==IDCANCEL || LOWORD(wp)==IDOK) EndDialog(w,LOWORD(wp));
            else return FALSE;
            return TRUE;
        case WM_CLOSE: EndDialog(w,IDCANCEL); return TRUE;
        case WM_TIMER: KillTimer(w,1); SetWindowTextW(self->copy,L"Copy details"); return TRUE;
        case WM_DPICHANGED: self->dpi=HIWORD(wp); self->layout(*reinterpret_cast<RECT*>(lp)); return TRUE;
        case WM_CTLCOLORDLG: return INT_PTR(self->panel);
        case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT:
            SetTextColor(HDC(wp),HWND(lp)==self->title?foreground:secondary);
            SetBkColor(HDC(wp),background);
            return INT_PTR(self->panel);
        case WM_DRAWITEM: self->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
        case WM_PAINT: self->paint(); return TRUE;
        }
        return FALSE;
    }
};
}

extern "C" int lyraDialog(HWND owner,const wchar_t* heading,const wchar_t* text,const wchar_t* action,DialogTone tone)
{
    Dialog dialog{heading,action,tone};
    for (auto p=text;*p;++p) {
        if (*p==L'\n' && (p==text || p[-1]!=L'\r')) dialog.text+=L'\r';
        dialog.text+=*p;
    }
    struct { DLGTEMPLATE dialog; WORD menu,cls,title; } layout{};
    layout.dialog.style = WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME;
    const auto dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&layout.dialog,owner,Dialog::dispatch,LPARAM(&dialog));
    if (dpi) SetThreadDpiAwarenessContext(dpi);
    return result==IDOK;
}

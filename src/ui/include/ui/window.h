// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/widgets.h>
#include <windowsx.h>

namespace ui {
struct WindowOptions {
    const wchar_t* className;
    const wchar_t* title;
    int width = 960, height = 640;
    int minWidth = 320, minHeight = 200;
    bool customFrame = false;
    HICON icon = nullptr;
};

class NativeWindow {
public:
    HWND window = nullptr;
    float dpi = 96;
    NativeWindow() = default;
    NativeWindow(const NativeWindow&)=delete;
    NativeWindow& operator=(const NativeWindow&)=delete;
    virtual ~NativeWindow();
    bool create(HINSTANCE instance,const WindowOptions& options);
    int run(int show = SW_SHOWNORMAL);
    virtual LRESULT message(UINT msg,WPARAM wp,LPARAM lp);
    void refresh() const { if (window) InvalidateRect(window,nullptr,FALSE); }
    Point pointer(LPARAM lp,bool screen = false) const;
protected:
    void scheduleAnimation(bool active);
    bool customFrame = false;
private:
    bool ticking = false;
    int minWidth = 0, minHeight = 0;
};

// Implement compose() and activate(). Override pointer hooks only for bespoke
// gestures (canvas editing, splitters). The base owns capture and DPI conversion.
template<class Id,class Painter=Canvas>
class Window : public NativeWindow, public Surface<Id,Painter> {
public:
    using Target = Hit<Id>;
    using Surface<Id,Painter>::canvas;
    using Surface<Id,Painter>::mouse;
    using Surface<Id,Painter>::pressed;
    using Surface<Id,Painter>::hover;
    using Surface<Id,Painter>::width;
    using Surface<Id,Painter>::height;
    using Surface<Id,Painter>::motion;
    virtual void compose()=0;
    virtual void activate(Target hit)=0;
    virtual void resized() {}
    virtual Target hitAt(Point p) const { return this->pick(p); }
    virtual void wheel(float) {}
    // Resolve by ID at event time; dynamic forms never retain dangling model pointers.
    virtual TextEditor* editorFor(Target) { return nullptr; }
    virtual void edited(Target,EditResult) {}
    virtual void move(Point p)
    {
        mouse=p;
        const auto next=hitAt(p);
        if (next!=hover || pressed) refresh();
        hover=next;
        if (pressed) positionCaret(pressed,true);
    }
    virtual void down(bool)
    {
        hover=hitAt(mouse);
        capture(hover);
        if (hover) positionCaret(hover,GetKeyState(VK_SHIFT)<0);
        refresh();
    }
    virtual void up()
    {
        const auto hit=releasePointer();
        if (hit) activate(hit);
        refresh();
    }
    void capture(Target hit)
    {
        this->press(hit);
        if (hit) SetCapture(window);
    }
    Target releasePointer()
    {
        const auto hit=this->release(hitAt(mouse));
        if (GetCapture()==window) ReleaseCapture();
        return hit;
    }
    bool paint()
    {
        RECT client{};
        if (!GetClientRect(window,&client)) return false;
        const float w=client.right*96.f/dpi,h=client.bottom*96.f/dpi;
        if (w<=0 || h<=0) return true;
        if (w!=width || h!=height) { width=w; height=h; resized(); }
        if (!canvas.begin(window,dpi)) return false;
        this->beginInput();
        compose();
        this->finishFrame();
        scheduleAnimation(motion.active);
        return canvas.end();
    }
    LRESULT message(UINT msg,WPARAM wp,LPARAM lp) override
    {
        switch (msg) {
        case WM_CREATE: case WM_SETTINGCHANGE: motion.preferences(); refresh(); return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(window,&ps);
            const bool ok=IsIconic(window) || paint();
            EndPaint(window,&ps);
            if (!ok) SetTimer(window,retryTimer,300,nullptr);
            return 0;
        }
        case WM_TIMER:
            if (wp==retryTimer) { KillTimer(window,retryTimer); refresh(); return 0; }
            break;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof track,TME_LEAVE,window,0};
            TrackMouseEvent(&track);
            move(pointer(lp));
            return 0;
        }
        case WM_MOUSELEAVE:
            if (!pressed) { hover={}; mouse={-1,-1}; refresh(); }
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            mouse=pointer(lp); this->keyboard=false; down(msg==WM_LBUTTONDBLCLK); return 0;
        case WM_LBUTTONUP: mouse=pointer(lp); up(); return 0;
        case WM_CAPTURECHANGED: pressed={}; refresh(); return 0;
        case WM_MOUSEWHEEL: mouse=pointer(lp,true); wheel(GET_WHEEL_DELTA_WPARAM(wp)/float(WHEEL_DELTA)); return 0;
        case WM_KILLFOCUS:
            this->keyboard=false; this->focus={};
            if (GetCapture()==window) ReleaseCapture();
            refresh(); return 0;
        case WM_CHAR:
            if (auto* editor=editorFor(this->focus)) {
                if (editor->character(wchar_t(wp))) { edited(this->focus,EditResult::Changed); refresh(); }
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (wp==VK_TAB) { this->traverse(GetKeyState(VK_SHIFT)<0); refresh(); return 0; }
            if (auto* editor=editorFor(this->focus)) {
                const auto result=editor->key(window,wp);
                if (result!=EditResult::Ignored) { edited(this->focus,result); refresh(); return 0; }
                if (wp==VK_SPACE) return 0;
            }
            if ((wp==VK_RETURN || wp==VK_SPACE) && this->keyboard && this->focus) {
                if (!(lp&(1LL<<30))) { activate(this->focus); refresh(); }
                return 0;
            }
            break;
        case WM_SETCURSOR:
            if (LOWORD(lp)==HTCLIENT && hover) { SetCursor(LoadCursorW(nullptr,IDC_HAND)); return TRUE; }
            break;
        }
        return NativeWindow::message(msg,wp,lp);
    }
private:
    static constexpr UINT_PTR retryTimer=0x4c02;
    void positionCaret(Target hit,bool extend)
    {
        if (auto* editor=editorFor(hit)) {
            if (const auto* region=this->findRegion(hit))
                editor->hit(canvas,this->bodySize,mouse.x-region->rect.left-10,extend);
        }
    }
};
}

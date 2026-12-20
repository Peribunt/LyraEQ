// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/input.h>
#include <ui/text.h>

namespace ui {
enum class Icon { None, Add, Minus, Close, Maximize, Restore, ChevronDown, Back, Forward,
                  Reset, Redo, Undo, Trash, Power, Check, Search, Expand, Collapse };
enum class ButtonStyle { Outline, Quiet, Primary };
struct ButtonState {
    bool enabled = true, selected = false, hot = false, down = false;
    float highlight = 0;
};

// Stateless painters can also be used from hosts that manage their own routing.
namespace draw {
void icon(Canvas&,Icon,Point,Color);
void button(Canvas&,const Theme&,Rect,std::wstring_view,ButtonState,ButtonStyle,Icon = Icon::None);
void toggle(Canvas&,const Theme&,Point,float position,bool hot);
void progress(Canvas&,Rect,float fraction,Color track,Color value,float radius = 2);
void slider(Canvas&,const Theme&,Rect track,float fraction,float neutral,bool enabled,float focus,int ticks);
void field(Canvas&,const Theme&,Rect,TextEditor&,bool focused,bool hot,std::wstring_view hint);
void sparkline(Canvas&,Rect,const float* values,size_t count,float low,float high,Color,float weight = 1.5f);
}

// A surface composes typed hit regions and visual primitives. Controls never retain
// caller strings, pointers or callbacks. Mutations happen in the host's event handlers.
template<class Id,class Painter = Canvas>
class Surface : public Input<Id>, public Theme {
public:
    using Target = Hit<Id>;
    using Input<Id>::zone;
    using Input<Id>::highlight;
    using Input<Id>::pressed;
    using Input<Id>::motion;
    Painter canvas;
    float width = 0, height = 0;
    Rect bounds() const { return {0,0,width,height}; }
    void setTheme(const Theme& theme) { static_cast<Theme&>(*this) = theme; }
    void finishFrame()
    {
        if (const auto* r=this->finishInput()) {
            const auto b=r->rect;
            canvas.outline({b.left-2,b.top-2,b.right+2,b.bottom+2},accent,radius+2,1.5f);
        }
    }
    void label(Rect r,std::wstring_view text,int align=0)
    {
        canvas.text(text,r,bodySize,soft,450,align);
    }
    void card(Rect r,float rounding=9,bool outline=true)
    {
        canvas.fill(r,panel,rounding);
        if (outline) canvas.outline(r,border,rounding);
    }
    bool button(Rect r,Target hit,std::wstring_view text,ButtonStyle style=ButtonStyle::Outline,
                bool enabled=true,bool selected=false,Icon symbol=Icon::None)
    {
        const bool hot = enabled && zone(r,hit.id,hit.index);
        draw::button(canvas,*this,r,text,{enabled,selected,hot,pressed==hit,enabled?highlight(hit):0},style,symbol);
        return hot;
    }
    bool action(Rect r,Id id,int index,std::wstring_view text,bool enabled=true,bool selected=false)
    {
        return button(r,{id,index},text,ButtonStyle::Outline,enabled,selected);
    }
    void underline(Indicator& line,float left,float right,float y)
    {
        canvas.fill({motion.sample(line.left,left),y,motion.sample(line.right,right),y+2.5f},accent,1);
    }
    void tab(Rect r,Target hit,std::wstring_view text,bool selected,float lineY,Indicator& line,
             float padding=14,float size=0,bool useAccent=true)
    {
        const bool hot = zone(r,hit.id,hit.index);
        canvas.text(text,r,size ? size : tabSize,selected && useAccent ? accent : selected || hot ? white : muted,selected ? 600 : 450,1);
        if (selected) underline(line,r.left+padding,r.right-padding,lineY);
    }
    bool toggle(Rect r,Target hit,Point origin,Tween& knob,bool on)
    {
        const bool hot = zone(r,hit.id,hit.index);
        draw::toggle(canvas,*this,origin,motion.sample(knob,on ? 1.f : 0.f),hot);
        return hot;
    }
    void switchRow(Rect r,Target hit,std::wstring_view text,bool on,Color active)
    {
        const bool hot=zone(r,hit.id,hit.index);
        const float y=(r.top+r.bottom)*.5f;
        canvas.text(text,{r.left,y-15,r.right-52,y+15},tabSize,hot?white:soft,500);
        canvas.fill(box(r.right-39,y-10,39,20),on?active:faint,10);
        canvas.circle({r.right-(on?10.f:29.f),y},7,on?background:white);
    }
    void check(Rect r,Target hit,std::wstring_view text,bool checked,bool radio=false,bool enabled=true)
    {
        const bool hot=enabled && zone(r,hit.id,hit.index);
        const Point center{r.left+10,(r.top+r.bottom)*.5f};
        const Color ink=!enabled?faint:checked?accent:hot?white:muted;
        if (radio) {
            canvas.ring(center,7,ink,1.3f);
            if (checked) canvas.circle(center,3.6f,ink);
        } else {
            canvas.outline(around(center,8),ink,3,1.3f);
            if (checked) draw::icon(canvas,Icon::Check,center,ink);
        }
        canvas.text(text,{r.left+28,r.top,r.right,r.bottom},bodySize,!enabled?faint:hot?white:soft,500);
    }
    void chevron(Point p,Tween& turn,bool open)
    {
        const float offset=motion.sample(turn,open ? -2.f : 2.f);
        canvas.line({p.x-4,p.y-offset},{p.x,p.y+offset},soft,1.55f);
        canvas.line({p.x,p.y+offset},{p.x+4,p.y-offset},soft,1.55f);
    }
    void combo(Rect r,Target hit,std::wstring_view text,bool open=false,bool enabled=true)
    {
        const bool hot=enabled && zone(r,hit.id,hit.index);
        canvas.fill(r,hot||open?raised:panel,5);
        canvas.text(text,{r.left+9,r.top,r.right-24,r.bottom},bodySize,enabled?white:faint,550);
        draw::icon(canvas,Icon::ChevronDown,{r.right-14,r.top+std::ceil(heightOf(r)*.5f)},enabled?soft:faint);
    }
    bool row(Rect r,Target hit,bool selected=false,float rounding=5)
    {
        const bool hot=zone(r,hit.id,hit.index);
        if (selected || hot) canvas.fill(r,raised,rounding);
        return hot;
    }
    void menuItem(Rect r,Target hit,std::wstring_view text,bool selected=false,int align=0)
    {
        row(r,hit);
        if (align!=1) { r.left+=8; r.right-=8; }
        canvas.text(text,r,tabSize,selected?accent:soft,500,align);
    }
    void field(Rect r,Target hit,TextEditor& editor,std::wstring_view hint={})
    {
        const bool hot=zone(r,hit.id,hit.index);
        draw::field(canvas,*this,r,editor,this->focus==hit,hot,hint);
    }
    void progressBar(Rect r,float fraction) { draw::progress(canvas,r,fraction,raised,accent); }
    // A slider reserves indices -1/0/1 for step down, drag and step up.
    void sliderTrack(float x,float cy,float span,Id id,float fraction,bool enabled=true,float neutral=0,int ticks=0)
    {
        const Rect track{x+29,cy-19,x+span-29,cy+19};
        if (enabled) zone(track,id);
        draw::slider(canvas,*this,track,fraction,neutral,enabled,pressed.id==id?1.f:highlight({id}),ticks);
        if (!enabled) return;
        for (int side : {-1,1}) {
            const float cx=side<0?x+10:x+span-10;
            const bool hot=zone(box(cx-15,cy-18,30,36),id,side);
            if (hot) canvas.circle({cx,cy},13,raised);
            const Color ink=hot?white:soft;
            canvas.line({cx-5,cy},{cx+5,cy},ink,1.5f);
            if (side>0) canvas.line({cx,cy-5},{cx,cy+5},ink,1.5f);
        }
    }
    void treeItem(Rect r,Target hit,std::wstring_view text,int depth,bool expanded,bool leaf=false,bool selected=false)
    {
        const bool hot=row(r,hit,selected);
        const float x=r.left+std::max(0,depth)*18;
        if (!leaf) draw::icon(canvas,expanded?Icon::ChevronDown:Icon::Forward,{x+12,(r.top+r.bottom)/2},muted);
        canvas.text(text,{x+26,r.top,r.right-6,r.bottom},bodySize,selected?accent:hot?white:soft,500);
    }
    template<class String,size_t N> void tableRow(Rect r,int index,const String (&labels)[N])
    {
        const float w=widthOf(r)/N;
        if (index%2) canvas.fill(r,raised,4,.5f);
        for (size_t i=0;i<N;++i) canvas.text(labels[i],box(r.left+i*w,r.top,w,heightOf(r)),
            index?bodySize:bodySize-1,index?(i?soft:white):muted,i?450:550,1);
    }
    template<class Draw> void list(Rect r,int count,float rowHeight,float& offset,Draw&& render)
    {
        const auto range=visibleRows(r,count,rowHeight,offset);
        offset=range.offset;
        clipped(r,[&] {
            for (int i=range.first;i<range.last;++i) render(range.row(i),i);
        });
        if (range.maxOffset>0) {
            const float size=std::min(heightOf(r),std::max(16.f,heightOf(r)*heightOf(r)/(heightOf(r)+range.maxOffset)));
            canvas.fill(box(r.right-4,r.top+(heightOf(r)-size)*offset/range.maxOffset,3,size),muted,2);
        }
    }
    void tooltip(Rect r,std::wstring_view text)
    {
        canvas.fill(r,raised,radius);
        canvas.text(text,r,bodySize,white,buttonWeight,1);
    }
    // Register a custom child in local clipping bounds without leaving input
    // outside the viewport active. The canvas stays in window coordinates.
    template<class Draw> void clipped(Rect r,Draw&& render)
    {
        const auto old=this->clipRegions(r);
        canvas.clip(r);
        render();
        canvas.unclip();
        this->restoreRegions(old);
    }
};
}

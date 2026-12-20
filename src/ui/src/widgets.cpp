// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/widgets.h>
#include <cmath>

namespace ui::draw {
void icon(Canvas& canvas,Icon id,Point p,Color color)
{
    auto seg = [&](float x, float y, float u, float v, float weight=1.55f) {
        canvas.line({p.x+x,p.y+y}, {p.x+u,p.y+v}, color, weight);
    };
    switch (id) {
    case Icon::None: break;
    case Icon::Add: seg(-6,0,6,0); seg(0,-6,0,6); break;
    case Icon::Minus: seg(-5,0,5,0,1); break;
    case Icon::Close: seg(-5,-5,5,5,1.2f); seg(-5,5,5,-5,1.2f); break;
    case Icon::Maximize: case Icon::Restore:
        if (id==Icon::Restore) { seg(-3,-3,-3,-6,1); seg(-3,-6,6,-6,1); seg(6,-6,6,3,1); seg(6,3,4,3,1); }
        canvas.outline(around(p,4.8f),color); break;
    case Icon::ChevronDown: seg(-4,-2,0,2); seg(0,2,4,-2); break;
    case Icon::Back: case Icon::Forward: {
        const float s = id==Icon::Forward ? 1.f : -1.f;
        seg(-2*s,-4,2*s,0); seg(2*s,0,-2*s,4); break;
    }
    case Icon::Reset: {
        static thread_local std::vector<Point> arc(31);
        for (int i=0; i<=30; ++i) {
            const float a = -2.4f+i*.17f;
            arc[i]={p.x+6.6f*cosf(a),p.y+6.6f*sinf(a)};
        }
        canvas.path(arc,color,1.55f);
        seg(-5,-5,-5,-9); seg(-5,-5,-1,-5); break;
    }
    case Icon::Redo: case Icon::Undo: {
        const float s = id==Icon::Redo ? -1.f : 1.f;
        seg(-7*s,-2,-2*s,-7); seg(-7*s,-2,-2*s,3); seg(-7*s,-2,1*s,-2);
        seg(s,-2,4*s,-1.5f); seg(4*s,-1.5f,6*s,.5f); seg(6*s,.5f,7*s,3); seg(7*s,3,7*s,6); break;
    }
    case Icon::Trash:
        seg(-7,-4,7,-4); seg(-3,-6.5f,3,-6.5f); seg(-5,-2,-4,7); seg(-4,7,4,7); seg(4,7,5,-2);
        seg(-1.5f,-1,-1.5f,4,1); seg(1.5f,-1,1.5f,4,1); break;
    case Icon::Power:
        for (int i=0;i<24;++i) {
            const float a = -.92f+i*.2076f;
            seg(6.4f*cosf(a),6.4f*sinf(a),6.4f*cosf(a+.21f),6.4f*sinf(a+.21f),1.8f);
        }
        seg(0,-8,0,0,1.9f); break;
    case Icon::Check: seg(-5,0,-2,3,2); seg(-2,3,5,-4,2); break;
    case Icon::Search: canvas.ring({p.x-2,p.y-2},5,color,1.5f); seg(2,2,6,6); break;
    case Icon::Expand: case Icon::Collapse: {
        const float s = id==Icon::Expand ? 1.f : -1.f;
        seg(-5,-2*s,0,3*s); seg(0,3*s,5,-2*s); break;
    }
    }
}

void button(Canvas& canvas,const Theme& t,Rect r,std::wstring_view label,ButtonState state,ButtonStyle style,Icon symbol)
{
    const bool primary=style==ButtonStyle::Primary;
    if (primary) canvas.fill(r,!state.enabled?t.faint:state.down?t.soft:state.hot?0xffffff:t.white,9);
    else {
        if (style==ButtonStyle::Outline) canvas.fill(r,state.selected?t.accent:t.panel,t.radius);
        if (!state.selected) {
            if (state.highlight) canvas.fill(r,t.raised,t.radius,state.highlight);
            if (style==ButtonStyle::Outline) canvas.outline(r,state.hot?t.faint:t.border,t.radius);
        }
    }
    const Color ink=primary?t.background:!state.enabled?t.faint:state.selected?t.background:state.hot?t.white:t.soft;
    const bool hasIcon=symbol!=Icon::None;
    if (hasIcon) icon(canvas,symbol,{label.empty()?(r.left+r.right)/2:r.left+16,(r.top+r.bottom)/2},ink);
    if (!label.empty()) canvas.text(label,{r.left+(hasIcon?30:0),r.top,r.right,r.bottom},primary?15:t.bodySize,ink,
                                    primary?650:t.buttonWeight,hasIcon?0:1);
}

void toggle(Canvas& canvas,const Theme& t,Point p,float amount,bool hot)
{
    const auto r=box(p.x,p.y,40,22);
    if (amount<1) canvas.fill(r,hot?t.muted:t.faint,11);
    if (amount>0) canvas.fill(r,t.accent,11,amount);
    canvas.circle({p.x+11+18*amount,p.y+11},8,amount<.5f?t.white:t.background);
}

void progress(Canvas& canvas,Rect r,float fraction,Color track,Color value,float radius)
{
    canvas.fill(r,track,radius);
    if (fraction<=0) return;
    r.right=r.left+widthOf(r)*std::min(1.f,fraction);
    canvas.fill(r,value,radius);
}

void slider(Canvas& canvas,const Theme& t,Rect r,float fraction,float neutral,bool enabled,float focus,int ticks)
{
    const float left=r.left,right=r.right,cy=(r.top+r.bottom)/2;
    const float thumb=left+(right-left)*std::clamp(fraction,0.f,1.f),zero=left+(right-left)*neutral;
    canvas.fill(box(left,cy-1.5f,right-left,3),enabled?t.faint:t.border,1.5f);
    if (!enabled) return;
    if (neutral) canvas.line({zero,cy-6},{zero,cy+6},t.muted,1);
    if (ticks>0) for (int i=0;i<=ticks;++i) {
        const float tick=left+(right-left)*i/ticks;
        canvas.line({tick,cy+12},{tick,cy+(i%2?15:18)},2*i==ticks?t.soft:t.faint,1);
    }
    canvas.line({zero,cy},{thumb,cy},t.accent,3);
    canvas.circle({thumb,cy},6.5f+1.5f*focus,t.white);
}

void field(Canvas& canvas,const Theme& t,Rect r,TextEditor& editor,bool focused,bool hot,std::wstring_view hint)
{
    canvas.fill(r,t.background,t.radius);
    canvas.outline(r,focused?t.accent:hot?t.muted:t.border,t.radius);
    r.left+=10; r.right-=10;
    if (r.right<=r.left) return;
    const auto layout=editor.layout(canvas,t.bodySize,widthOf(r),focused);
    canvas.clip(r);
    const float start=r.left-layout.offset, y=(r.top+r.bottom-t.bodySize-4)*.5f;
    if (focused && editor.hasSelection()) canvas.fill(box(start+layout.selectionLeft,y,layout.selectionRight-layout.selectionLeft,t.bodySize+4),t.accent,1,.3f);
    if (editor.empty()) canvas.text(hint,r,t.bodySize,t.muted);
    else canvas.text(editor.text(),{start,r.top,std::max(r.right,start+canvas.caretX(editor.text(),t.bodySize,editor.text().size())+4),r.bottom},t.bodySize,t.white);
    if (focused && !editor.hasSelection()) canvas.fill(box(start+layout.caret,y,1.5f,t.bodySize+4),t.accent);
    canvas.unclip();
}

void sparkline(Canvas& canvas,Rect r,const float* values,size_t count,float low,float high,Color ink,float weight)
{
    if (count<2 || high<=low) return;
    auto point=[&](size_t i) {
        return Point{r.left+widthOf(r)*i/(count-1),r.bottom-heightOf(r)*std::clamp((values[i]-low)/(high-low),0.f,1.f)};
    };
    auto prev=point(0);
    for (size_t i=1;i<count;++i) {
        const auto next=point(i);
        canvas.line(prev,next,ink,weight);
        prev=next;
    }
}
}

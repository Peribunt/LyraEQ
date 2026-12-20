// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "room_presets.h"

using C = Control;
using namespace view;

bool Desk::zone(Rect r, Control id, int index)
{
    zones.push_back({{id, index}, r});
    return hover == Hit{id, index};
}

void Desk::icon(Control id, Point p, Color color)
{
    auto seg = [&](float x, float y, float u, float v, float weight=1.55f) {
        canvas.line({p.x+x,p.y+y}, {p.x+u,p.y+v}, color, weight);
    };
    switch (id) {
    case C::Add: seg(-6,0,6,0); seg(0,-6,0,6); break;
    case C::Close: case C::Dismiss: seg(-5,-5,5,5,1.2f); seg(-5,5,5,-5,1.2f); break;
    case C::Maximize:
        if (IsZoomed(window)) { seg(-3,-3,-3,-6,1); seg(-3,-6,6,-6,1); seg(6,-6,6,3,1); seg(6,3,4,3,1); }
        canvas.outline(around(p, 4.8f), color); break;
    case C::Minimize: seg(-5,0,5,0,1); break;
    case C::PresetMenu: case C::ShapeMenu: seg(-4,-2,0,2); seg(0,2,4,-2); break;
    case C::Previous: case C::Next: {
        const float s = id == C::Next ? 1.f : -1.f;
        seg(-2*s,-4,2*s,0); seg(2*s,0,-2*s,4); break;
    }
    case C::Reset: {
        arc.clear();
        for (int i=0; i<=30; ++i) {
            const float a = -2.4f+i*.17f;
            arc.push_back({p.x+6.6f*cosf(a),p.y+6.6f*sinf(a)});
        }
        canvas.path(arc,color,1.55f);
        seg(-5,-5,-5,-9); seg(-5,-5,-1,-5);
        break;
    }
    case C::Redo: case C::Undo: {
        const float s = id == C::Redo ? -1.f : 1.f;
        seg(-7*s,-2,-2*s,-7); seg(-7*s,-2,-2*s,3); seg(-7*s,-2,1*s,-2);
        seg(s,-2,4*s,-1.5f); seg(4*s,-1.5f,6*s,.5f); seg(6*s,.5f,7*s,3); seg(7*s,3,7*s,6);
        break;
    }
    case C::Remove:
        seg(-7,-4,7,-4); seg(-3,-6.5f,3,-6.5f); seg(-5,-2,-4,7); seg(-4,7,4,7); seg(4,7,5,-2);
        seg(-1.5f,-1,-1.5f,4,1); seg(1.5f,-1,1.5f,4,1); break;
    case C::Enable:
        for (int i = 0; i < 24; ++i) {
            const float a = -.92f + i * .2076f;
            seg(6.4f*cosf(a),6.4f*sinf(a),6.4f*cosf(a+.21f),6.4f*sinf(a+.21f),1.8f);
        }
        seg(0,-8,0,0,1.9f); break;
    default: break;
    }
}

float Desk::highlight(Hit hit) const
{
    if (hit==currentHover) return hoverProgress;
    return hit==previousHover ? previousAmount*(1-hoverProgress) : 0.f;
}

void Desk::chevron(Point p, Tween& turn, bool open)
{
    const float offset=motion.sample(turn,open ? -2.f : 2.f);
    canvas.line({p.x-4,p.y-offset},{p.x,p.y+offset},soft,1.55f);
    canvas.line({p.x,p.y+offset},{p.x+4,p.y-offset},soft,1.55f);
}

void Desk::button(Rect r, Control id, std::wstring_view label, bool enabled)
{
    const bool hot = enabled && zone(r, id);
    if (enabled) {
        if (const float amount=highlight({id})) canvas.fill(r,raised,6,amount);
    }
    const Color color = !enabled ? faint : hot ? white : soft;
    const float y = (r.top + r.bottom) / 2;
    const bool symbol = label.empty() || id==C::Add || id==C::Reset;
    if (symbol) icon(id, {label.empty() ? (r.left+r.right)/2 : r.left+16,y}, color);
    if (!label.empty()) canvas.text(label, {r.left+(symbol?30:0),r.top,r.right,r.bottom}, 13, color, 550,symbol?0:1);
}

void Desk::tab(Rect r, Hit hit, std::wstring_view label, bool selected, float lineY, Indicator& line)
{
    const bool hot = zone(r,hit.id,hit.index);
    canvas.text(label,r,14,selected ? accent : hot ? white : muted,selected ? 600 : 450,1);
    if (selected) motion.underline(canvas,line,r.left+14,r.right-14,lineY);
}

void Desk::header()
{
    brand(canvas,width);
    const auto preset = box(180,13,180,36);
    if (zone(preset,C::PresetMenu) || menu == C::PresetMenu) canvas.fill(preset, raised, 7);
    const auto& name = roomView ? room.name : eq.name;
    canvas.text(name + ((roomView ? room.edited : eq.edited) ? L"  ·" : L""), box(192,12,136,36), 15, white, 550);
    icon(C::PresetMenu, {342,31}, soft);
    button(box(368,14,34,34), C::Undo, L"", !undo.empty());
    button(box(404,14,34,34), C::Redo, L"", !redo.empty());
    const float center = (438+width-298)/2;
    constexpr C pages[] = {C::EqView,C::RoomView,C::Advanced};
    constexpr const wchar_t* titles[] = {L"Equalizer",L"Room",L"Advanced"};
    for (int i=0; i<3; ++i) {
        const auto r = box(center-129+i*86,9,86,44);
        tab(r,{pages[i]},titles[i],(advanced ? 2 : int(roomView))==i,59,navigation);
        if ((i==1 && room.enabled) || (i==2 && tracking.active())) canvas.circle({r.right-8,30},3,bypass && i==1 ? faint : accent);
    }
    const float x = width - 298;
    const bool hot = zone(box(x-5,11,148,40), C::Power);
    canvas.text(bypass ? L"Bypassed" : audio.connected ? L"Processing" : L"EQ on", box(x,11,82,40), 14, hot ? white : soft, 500, 2);
    motion.toggle(canvas,powerKnob,{x+95,20},!bypass,hot);
    canvas.line({width-144,20},{width-144,42},border);
    button(box(width-137,12,40,38), C::Minimize);
    button(box(width-94,12,40,38), C::Maximize);
    button(box(width-51,12,40,38), C::Close);
}

void Desk::calculateTraces()
{
    const int count = static_cast<int>(std::ceil(plot.right - plot.left));
    traces.resize(eq.bands.size()+1);
    auto& sum = traces.back();
    sum.resize(count+1);
    for (int i = 0; i <= count; ++i) sum[i] = {plot.left + i*(plot.right-plot.left)/count, yAt(0)};
    if (eq.clamped) {
        const auto knots = eq.graphicNodes();
        if (!knots.empty()) {
            size_t next = 1;
            for (auto& point : sum) {
                const float hz = freqAt(point.x);
                while (next+1<knots.size() && knots[next].hz<hz) ++next;
                const auto& a = knots[next-1];
                const auto& b = knots[next];
                point.y = yAt(a.db + normalized(hz,a.hz,b.hz)*(b.db-a.db));
            }
        }
        dirty = false;
        return;
    }
    const auto* selected = eq.current();
    for (size_t j = 0; j < eq.bands.size(); ++j) {
        const auto& b = eq.bands[j];
        if (!b.on) continue;
        const auto rate = audio.rate>=41000 ? audio.rate : 48000;
        BiQuad filter(shapes[b.shape].type, b.gain(), b.hz, rate, eq.effectiveQ(b), false);
        auto& line = traces[j];
        line.resize(count+1);
        for (int i = 0; i <= count; ++i) {
            const float db = static_cast<float>(filter.gainAt(freqAt(sum[i].x), rate));
            const float y = yAt(std::isfinite(db) ? std::clamp(db,-120.f,120.f) : -120.f);
            line[i] = {sum[i].x, y};
            if (b.channel.empty() || b.channel==(selected->channel.empty()?"L":selected->channel)) sum[i].y += y - yAt(0);
        }
    }
    dirty = false;
}

void Desk::graph()
{
    canvas.text(L"Frequency response", box(28,74,204,34), 19, white, 550);
    button(box(217,75,79,32),C::BandList,std::to_wstring(eq.bands.size())+(eq.bands.size()==1?L" band":L" bands"),!eq.bands.empty());
    button(box(297,75,120,32),C::Mode,eq.clamped?L"Graphic EQ":L"Parametric");
    button(box(419,75,82,32),C::Scale,L"±"+std::to_wstring(eq.range)+L" dB");
    if (const auto* b=eq.current(); b && !eq.clamped)
        button(box(505,75,90,32),C::Channel,b->channel.empty()?L"All channels":L"Ch. "+std::wstring(b->channel.begin(),b->channel.end()));
    if (!eq.clamped) button(box(597,75,std::min(115.f,width-915),32),C::QMode,
        eq.qMode=="constant"?L"Constant Q":eq.qMode=="asymmetric"?L"Asymmetric Q":L"Proportional Q");
    button(box(width-318,75,82,32), C::Flatten,L"Flatten");
    button(box(width-224,75,102,32), C::Add,L"Add band");
    button(box(width-109,75,82,32), C::Reset,L"Reset");
    plot = {66,135,width-44,height-247};
    zone({plot.left-8,plot.top-8,plot.right+8,plot.bottom+8}, C::Plot);
    const float zero = yAt(0);
    for (int db = -eq.range; db <= eq.range; db += eq.range/4) {
        const float y = yAt(static_cast<float>(db));
        canvas.line({plot.left,y},{plot.right,y}, soft,1,db ? .11f : .32f);
        canvas.text(db ? number(L"%+.0f",db) : L"0 dB", box(7,y-12,44,24), 12, db ? muted : soft, 450, 2);
    }
    float lastLabel = -100;
    for (int base : {1,10,100,1000,10000}) for (int i=1; i<=9; ++i) {
        const int hz = base*i;
        if (hz < plotMinHz || hz > maxHz()) continue;
        const bool major = i == 1 || i == 2 || i == 5;
        const float x = xAt(static_cast<float>(hz));
        canvas.line({x,plot.top},{x,plot.bottom},soft,1,major ? .115f : .05f);
        if (major && x-lastLabel > 40) {
            canvas.text(hz < 1000 ? std::to_wstring(hz) : std::to_wstring(hz/1000)+L"k",
                        box(x-25,plot.bottom+10,50,24),12, muted,450,1);
            lastLabel = x;
        }
    }
    if (dirty) calculateTraces();
    canvas.clip(plot);
    for (int j = 0; j < static_cast<int>(eq.bands.size()); ++j) {
        const Band& b = eq.bands[j];
        if (eq.clamped || !b.on) continue;
        const bool selected = j == eq.selected;
        const Color color = bypass ? faint : selected ? white : soft;
        const auto& line = traces[j];
        polygon.assign(line.begin(),line.end());
        polygon.push_back({plot.right,zero});
        polygon.push_back({plot.left,zero});
        const bool positive = b.gain() > 0;
        const float fade = std::max(1.5f,std::abs(b.gain())) * (zero-plot.top)/eq.range;
        const float alpha = selected ? .26f : .125f;
        canvas.area(polygon, color, positive ? zero-fade : zero, positive ? zero : zero+fade,
                    positive ? alpha : .02f, positive ? .02f : alpha);
        canvas.path(line,color,1.1f,selected ? .54f : .22f);
    }
    if (!bypass) canvas.path(traces.back(),accent,2.25f);
    else canvas.line({plot.left,zero},{plot.right,zero},soft,2);
    canvas.unclip();
    const bool cross = hover.id == C::Plot && pressed.id == C::None && menu == C::None;
    if (cross) {
        const float x = std::clamp(mouse.x,plot.left,plot.right), y = std::clamp(mouse.y,plot.top,plot.bottom);
        canvas.line({x,plot.top},{x,plot.bottom},soft,1,.28f);
        canvas.line({plot.left,y},{plot.right,y},soft,1,.18f);
        canvas.ring({x,y},5,soft,1.3f);
    }
    for (int i = 0; i < static_cast<int>(eq.bands.size()); ++i) {
        const int j = (eq.selected+1+i) % static_cast<int>(eq.bands.size());
        const auto& b = eq.bands[j];
        const Point p{std::clamp(xAt(b.hz),plot.left,plot.right),std::clamp(yAt(eq.clamped?b.db:b.gain()),plot.top,plot.bottom)};
        const bool hot = zone(around(p,15),C::Node,j);
        const bool selected = j == eq.selected;
        const Color color = bypass || !b.on ? muted : selected ? accent : hot ? white : soft;
        if (b.on && !bypass) {
            const auto& sum = traces.back();
            const auto index = std::min(sum.size()-1,static_cast<size_t>(std::round(p.x-plot.left)));
            const float curveY = std::clamp(sum[index].y,plot.top,plot.bottom);
            if (std::abs(curveY-p.y)>15) {
                canvas.line(p,{p.x,curveY},color,1,.58f);
                canvas.circle({p.x,curveY},2.8f,color);
            }
        }
        const float focus = selected ? 1.f : highlight({C::Node,j});
        if (focus) canvas.ring(p,12+4*focus,color,1.1f,.68f*focus);
        const bool solid = (hot || selected) && b.on;
        canvas.circle(p,11,solid ? color : background);
        canvas.ring(p,10.5f,color,1.8f);
        canvas.text(std::to_wstring(j+1),around(p,12),j>=99?9.f:12.f,solid ? background : color,700,1);
        if (!b.on) canvas.line({p.x-7,p.y+7},{p.x+7,p.y-7},muted,1.5f);
    }
    if (cross || hover.id == C::Node || pressed.id == C::Node) {
        const int node = pressed.id == C::Node ? pressed.index : hover.index;
        if (!cross && node >= static_cast<int>(eq.bands.size())) return;
        const float hz = cross ? freqAt(mouse.x) : eq.bands[node].hz;
        const float db = cross ? gainAt(mouse.y) : eq.clamped ? eq.bands[node].db : eq.bands[node].gain();
        const float x = std::clamp(xAt(hz)-90,plot.left,plot.right-180);
        const float y = std::clamp(yAt(db),plot.top,plot.bottom) + (yAt(db) < plot.top+50 ? 24 : -56);
        const Rect tip = box(x,y,180,31);
        canvas.fill(tip,raised,6);
        canvas.text(number(L"%.0f Hz   /   ",hz)+number(L"%+.3f dB",db),tip,13,white,550,1);
    }
}

void Desk::slider(float x, float y, float w, Control id, std::wstring_view label, bool enabled)
{
    const auto text = enabled ? reading(id) : L"—";
    canvas.text(label,box(x+4,y-36,w-8,27),13,enabled ? soft : faint,450);
    const Rect readout = box(x+w-75,y-37,74,28);
    if (enabled && zone(readout,C::Readout,int(id))) canvas.fill(readout,raised,5);
    if (editing==Hit{C::Readout,int(id)}) drawSize(readout);
    else canvas.text(text,box(x+4,y-38,w-8,30),w<160?13.f:w<185?15.f:17.f,enabled ? white : muted,600,2);
    if (enabled && id==C::Quality && eq.qMode!="constant")
        canvas.text(number(L"Effective Q   %.3f",eq.effectiveQ(*eq.current())),box(x,y+32,w,18),12,muted,450,1);
    track(x,y+17,w,id,enabled,id==C::Gain || id==C::Output ? .5f : 0);
}

void Desk::track(float x, float cy, float w, C id, bool enabled, float neutral)
{
    const float t = enabled ? range(id).fraction(value(id)) : 0;
    const float left = x+29, right = x+w-29;
    if (enabled) zone({left,cy-19,right,cy+19},id);
    const float thumb = left+(right-left)*t, zero = left+(right-left)*neutral;
    canvas.fill(box(left,cy-1.5f,right-left,3),enabled ? faint : border,1.5f);
    if (!enabled) return;
    if (neutral) canvas.line({zero,cy-6},{zero,cy+6},muted,1);
    if (id == C::Output) {
        for (int i=0; i<=12; ++i) {
            const float tick = left+(right-left)*i/12;
            canvas.line({tick,cy+12},{tick,cy+(i%2 ? 15 : 18)},i==6?soft:faint,1);
        }
    }
    canvas.line({zero,cy},{thumb,cy},accent,3);
    const float focus = pressed.id==id ? 1.f : highlight({id});
    canvas.circle({thumb,cy},6.5f+1.5f*focus,white);
    for (int side : {-1,1}) {
        const float cx = side<0 ? x+10 : x+w-10;
        const bool over = zone(box(cx-15,cy-18,30,36),id,side);
        if (over) canvas.circle({cx,cy},13,raised);
        const Color ink = over ? white : soft;
        canvas.line({cx-5,cy},{cx+5,cy},ink,1.5f);
        if (side>0) canvas.line({cx,cy-5},{cx,cy+5},ink,1.5f);
    }
}

void Desk::controls()
{
    const float top = height-193, y = top+58;
    canvas.fill(box(0,top,width,116),panel,0,.28f);
    canvas.line({0,top},{width,top},border);
    const Band* b = eq.current();
    const Color color = !b || !b->on || bypass ? muted : white;
    const float master = width-std::clamp(width*.258f,235.f,378.f);
    const float section = roomView ? 12 : 219;
    if (roomView) {
        const float step = (master-section)/4, gap = std::clamp(step*.15f,24.f,46.f);
        const float x = section+gap/2;
        slider(x,y,step-gap,C::Width,L"Width",true);
        slider(x+step,y,step-gap,C::Depth,L"Depth",true);
        slider(x+2*step,y,step-gap,C::Height,L"Height",true);
        if (room.original) slider(x+3*step,y,step-gap,C::OriginalDb,L"Dry",true);
        else slider(x+3*step,y,step-gap,C::Wet,L"Room mix",true);
    } else if (b) {
        const auto power = box(20,y-40,30,30);
        if (zone(power,C::Enable)) canvas.fill(power,raised,5);
        icon(C::Enable,{35,y-25},b->on?color:faint);
        canvas.text(L"Band " + std::to_wstring(eq.selected+1),box(56,y-41,76,32),15,color,600);
        button(box(127,y-40,26,30),C::Previous,L"",eq.bands.size()>1);
        button(box(153,y-40,26,30),C::Next,L"",eq.bands.size()>1);
        button(box(182,y-40,30,30),C::Remove);
        if (eq.clamped) canvas.text(L"Graphic EQ point",box(28,y-2,174,38),14,soft);
        else {
        const auto type = box(23,y-1,181,38);
        const bool hot = zone(type,C::ShapeMenu);
        if (hot) canvas.fill(type,raised,6);
        BiQuad symbol(shapes[b->shape].type,6,1000,48000,.9,false);
        arc.clear();
        for (int i=0; i<=24; ++i) {
            const auto response = symbol.gainAt(logarithmic(i/24.f,100,10000),48000);
            arc.push_back({24.f+i,y+21-std::clamp(float(response),-7.f,6.f)*1.35f});
        }
        canvas.path(arc,color,1.6f);
        canvas.text(shapes[b->shape].label,box(56,y-2,120,38),15,white,500);
        icon(C::ShapeMenu,{186,y+18},soft);
        }
    } else button(box(42,y-18,130,36), C::Add,L"Add band");
    const float step = (master-section)/3;
    const float gap = std::clamp(step*.16f,22.f,46.f);
    canvas.line({master,y-38},{master,y+38},border);
    if (!roomView) {
        canvas.line({section,y-29},{section,y+29},border);
        const float first = section+gap*.5f;
        slider(first,y,step-gap,C::Frequency,step-gap<165 ? L"Freq" : L"Frequency",b);
        slider(first+step,y,step-gap,C::Gain,L"Gain",b && (eq.clamped || shapes[b->shape].gain));
        slider(first+step*2,y,step-gap,C::Quality,step-gap<157 ? L"Q" : L"Width / Q",b && !eq.clamped);
    }
    slider(master+gap*.5f,y,width-master-gap*.5f-75,C::Output,L"Preamp",true);
    zone(box(width-64,y-48,50,96),C::Hold);
    for (int i=0;i<(split?2:1);++i) {
        const float x = width-55.f+i*15, w = split?9.f:24.f;
        const float peak = split ? (i ? audio.right : audio.left) : std::max(audio.left,audio.right);
        const float mark = split ? (i ? audio.holdR : audio.holdL) : std::max(audio.holdL,audio.holdR);
        const bool clip = split ? (i ? audio.clipR : audio.clipL) : audio.clipL || audio.clipR;
        auto level = [](float p){return 1 + std::log10(std::max(.001f,p))/3;};
        const float lit = level(peak)*17;
        for (int j=0;j<17;++j) canvas.fill(box(x,y+24-j*4.f,w,3),lit>j ? white : border,.8f);
        if (clip) canvas.fill(box(x-1,y-46,w+2,4),0xff6859,1);
        if (mark>.001f) canvas.fill(box(x,y+24-64*std::min(1.f,level(mark)),w,2),white);
        canvas.text(split?(i ? L"R" : L"L"):L"Peak",box(x-4,y+31,w+8,14),10,muted,550,1);
    }
    if (hover.id==C::Hold) {
        auto db = [](float p) { return p>0 ? number(L"%.2f",20*std::log10(p)) : std::wstring(L"−∞"); };
        const auto r = box(width-374,top-44,350,36);
        canvas.fill(r,raised,6);
        canvas.text(L"L / R   "+db(audio.left)+L" / "+db(audio.right)+L"    Hold   "+db(audio.holdL)+L" / "+db(audio.holdR)+L" dBFS",
                    r,13,white,500,1);
    }
}

void Desk::popup()
{
    if (menu == C::Surface) { surfaceMenu(); return; }
    if (menu == C::WallMenu) { wallMenu(); return; }
    if (menu == C::HeadsetMenu) { headphoneMenu(); return; }
    if (menu == C::BandList) {
        popupStart = zones.size();
        const int rows = std::min(int(eq.bands.size()),int((height-165)/34));
        scroll = std::min(scroll,int(eq.bands.size())-rows);
        canvas.fill(box(211,107,396,rows*34+16),panel,9);
        canvas.outline(box(211,107,396,rows*34+16),border,9);
        for (int i=scroll;i<scroll+rows;++i) {
            const auto& b = eq.bands[i];
            const auto r = box(218,115+(i-scroll)*34.f,382,34);
            if (zone(r,C::SelectBand,i) || i==eq.selected) canvas.fill(r,raised,5);
            const auto color = !b.on ? muted : i==eq.selected ? accent : soft;
            canvas.text(std::to_wstring(i+1),box(228,r.top,33,34),13,color);
            canvas.text(!b.on?L"Off":eq.clamped?L"Graphic":shapes[b.shape].label,box(263,r.top,94,34),13,color);
            canvas.text(number(L"%.0f Hz",b.hz),box(355,r.top,68,34),13,color,450,2);
            canvas.text(number(L"%+.3f dB",b.db),box(426,r.top,88,34),13,color,450,2);
            if (!eq.clamped) canvas.text(number(L"Q %.2f",eq.effectiveQ(b)),box(515,r.top,75,34),13,color,450,2);
        }
        return;
    }
    if (menu == C::Outputs || menu == C::Inputs) { outputMenu(); return; }
    if (menu == C::CameraMenu) { cameraMenu(); return; }
    if (menu == C::SavedPhones) { savedPhonesMenu(); return; }
    if (menu == C::Library) { library(); return; }
    if (menu == C::Channel) {
        popupStart = zones.size();
        canvas.fill(box(506,109,144,285),panel,9);
        canvas.outline(box(506,109,144,285),border,9);
        for (int i=0;i<int(std::size(channelNames));++i) {
            auto r = box(512,116+i*30.f,132,30);
            if (zone(r,C::SetChannel,i)) canvas.fill(r,raised,5);
            const std::string s = channelNames[i];
            canvas.text(i ? std::wstring(s.begin(),s.end()) : L"All channels",box(523,r.top,114,30),14,soft);
        }
        return;
    }
    const bool types = menu == C::ShapeMenu;
    const int count = types ? int(std::size(shapes)) : roomView ? int(std::size(acoustics::rooms)) : int(std::size(presets));
    const int n = count+(types ? 0 : roomView?4:6);
    const float step = std::min(35.f,(height-88)/n);
    const float h = 14.f+n*step+(types ? 0 : 12), x = types ? 23.f : 180.f, y = types ? height-147-h : 54;
    canvas.fill(box(x,y,222,h),panel,10);
    canvas.outline(box(x,y,222,h),border,10);
    popupStart = zones.size();
    for (int i = 0; i < n; ++i) {
        constexpr C actions[] = {C::OpenEq,C::SaveEq,C::SaveAs,C::Library,C::CopyCurve,C::PasteCurve};
        const bool file = i>=count;
        const float row = y+7+i*step+(file?12:0);
        if (file && i==count) canvas.line({x+12,row-6},{x+210,row-6},border);
        const C id = types ? C::Shape : !file ? C::Preset : actions[i-count];
        const Rect rect = box(x+6,row,210,step);
        const bool hot = zone(rect,id,i);
        if (hot) canvas.fill(rect,raised,6);
        const wchar_t* label = types ? shapes[i].label : !file ? (roomView ? acoustics::rooms[i].name : presets[i]) :
            id==C::OpenEq ? (roomView?L"Open room…":L"Import APO / Peace…") :
            id==C::SaveEq ? (roomView?L"Save room":L"Save EQ preset") :
            id==C::SaveAs ? L"Save as…" : id==C::Library ? L"Saved presets…" : id==C::CopyCurve ? L"Copy EQ config" : L"Paste curve";
        const bool selected = types ? (eq.current() && eq.current()->shape == i) :
            (!file && (roomView ? !room.edited && room.name == label : !eq.edited && eq.name == label));
        if (selected) canvas.circle({x+199,row+step/2},3.5f,white);
        canvas.text(label,box(x+18,row,171,step),14, selected || hot ? white : soft,500);
    }
}

bool Desk::paint()
{
    RECT client{};
    GetClientRect(window,&client);
    const float w = client.right*96.f/dpi, h = client.bottom*96.f/dpi;
    if (w < 560 || h < 430) return true;
    if (w!=width || h!=height) {
        dirty = true;
        navigation = settingsTabs = inspectorTabs = measurementTabs = deviceTabs = {};
    }
    width = w;
    height = h;
    if (!canvas.begin(window,dpi)) return false;
    motion.begin();
    if (!(currentHover==hover)) {
        previousHover = currentHover;
        previousAmount = hoverProgress;
        currentHover = hover;
        hoverAt = motion.now;
    }
    hoverProgress = motion.enabled ? std::min(1.f,float(motion.now-hoverAt)/100.f) : 1.f;
    if (hoverProgress<1) motion.active = true;
    zones.clear();
    header();
    if (advanced) advancedPanel();
    else {
        if (roomView) roomPanel();
        else graph();
        controls();
    }
    outputBar();
    if (!toast.empty()) {
        const float wToast = std::min({width-58,660.f,88+toast.size()*7.5f});
        const Rect r = box((width-wToast)/2,height-60,wToast,42);
        zone(r,C::Dismiss);
        canvas.fill(r,raised,9);
        canvas.outline(r,faint,9);
        canvas.text(toast,{r.left+15,r.top,r.right-45,r.bottom},13,white);
        button(box(r.right-38,r.top+5,32,32),C::Dismiss);
    }
    if (menu != C::None) popup();
    return canvas.end();
}

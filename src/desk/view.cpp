// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "room_presets.h"

using C = Control;
using namespace view;

ui::Icon Desk::symbol(Control id) const
{
    using I=ui::Icon;
    switch (id) {
    case C::Add: return I::Add;
    case C::Close: case C::Dismiss: return I::Close;
    case C::Maximize: return IsZoomed(window) ? I::Restore : I::Maximize;
    case C::Minimize: return I::Minus;
    case C::PresetMenu: case C::ShapeMenu: case C::ReflectionShapeMenu: return I::ChevronDown;
    case C::Previous: case C::ReflectionPrevious: return I::Back;
    case C::Next: case C::ReflectionNext: return I::Forward;
    case C::Reset: return I::Reset;
    case C::Redo: return I::Redo;
    case C::Undo: return I::Undo;
    case C::Remove: case C::ReflectionRemove: return I::Trash;
    case C::Enable: case C::ReflectionEnable: return I::Power;
    default: return I::None;
    }
}

void Desk::button(Rect r, Control id, std::wstring_view label, bool enabled)
{
    const auto glyph=label.empty() || id==C::Add || id==C::Reset ? symbol(id) : ui::Icon::None;
    Host::button(r,{id},label,ui::ButtonStyle::Quiet,enabled,false,glyph);
}

void Desk::header()
{
    brand(canvas,width,*this);
    const bool compact = width<1110;
    const float x = width - 298;
    const float end = compact ? x+82 : x-4;
    const float pageWidth = compact ? 340 : 400;
    const float start = std::max(440.f,(width-pageWidth)*.5f);
    const float tabs = std::min(start,(compact ? end : x-12)-pageWidth);
    if (mixerView) {
        canvas.text(L"Application mixer",box(184,12,tabs-195,36),15,soft,550);
    } else if (effectsView) {
        canvas.text(L"Effects",box(184,12,tabs-195,36),15,soft,550);
    } else {
        const float right = std::min(365.f,tabs-68);
        const auto preset = box(184,13,right-184,36);
        if (zone(preset,C::PresetMenu) || menu == C::PresetMenu) canvas.fill(preset,raised,7);
        const auto& name = roomView ? room.name : eq.name;
        canvas.text(name,box(192,12,right-219,36),14,white,550);
        icon(C::PresetMenu,{right-13,31},soft);
        button(box(right+1,14,31,34),C::Undo,L"",!undo.empty());
        button(box(right+33,14,31,34),C::Redo,L"",!redo.empty());
    }
    constexpr C pages[] = {C::EqView,C::EffectsView,C::RoomView,C::MixerView,C::Advanced};
    constexpr const wchar_t* titles[] = {L"Equalizer",L"Effects",L"Room",L"Mixer",L"Advanced"};
    const auto selected = mixerView ? C::MixerView : advanced ? C::Advanced :
                          roomView ? C::RoomView : effectsView ? C::EffectsView : C::EqView;
    for (int i=0;i<5;++i) {
        const auto r = ui::cell(box(tabs,9,pageWidth,44),i,5);
        tab(r,{pages[i]},titles[i],selected==pages[i],59,navigation);
        if (pages[i]==C::Advanced && tracking.active() && !compact) canvas.circle({r.right-7,30},3,accent);
    }
    const bool hot = toggle(compact ? box(x+86,11,57,40) : box(x-5,11,148,40),{C::Power},{x+95,20},powerKnob,!bypass);
    if (!compact) canvas.text(bypass ? L"Bypassed" : audio.connected ? L"Processing" : L"EQ on",box(x,11,82,40),14,hot ? white : soft,500,2);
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

void Desk::graph(Rect bounds)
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
    plot = {66,bounds.top+73,width-44,bounds.bottom-54};
    zone({plot.left-8,plot.top-8,plot.right+8,plot.bottom+8}, C::Plot,0,false);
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
        tooltip(tip,number(L"%.0f Hz   /   ",hz)+number(L"%+.3f dB",db));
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
    sliderTrack(x,cy,w,id,t,enabled,neutral,id==C::Output?12:0);
}

void Desk::controls(Rect bounds)
{
    const float top = bounds.top, y = top+58;
    canvas.fill(bounds,panel,0,.28f);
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
        const int rows = std::min(int(eq.bands.size()),int((height-165)/34));
        const auto list=ui::visibleRows(box(218,115,382,rows*34),int(eq.bands.size()),34,scroll*34.f);
        scroll=list.first;
        card(box(211,107,396,rows*34+16));
        for (int i=list.first;i<list.last;++i) {
            const auto& b = eq.bands[i];
            const auto r = list.row(i);
            row(r,{C::SelectBand,i},i==eq.selected);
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
        card(box(506,109,144,285));
        for (int i=0;i<int(std::size(channelNames));++i) {
            auto r = box(512,116+i*30.f,132,30);
            row(r,{C::SetChannel,i});
            const std::string s = channelNames[i];
            canvas.text(i ? std::wstring(s.begin(),s.end()) : L"All channels",box(523,r.top,114,30),14,soft);
        }
        return;
    }
    const bool reflectionShape = menu == C::ReflectionShapeMenu;
    const bool types = menu == C::ShapeMenu || reflectionShape;
    const int count = types ? int(std::size(shapes)) : roomView ? int(std::size(acoustics::rooms)) : int(std::size(presets));
    const int n = count+(types ? 0 : roomView?4:6);
    const float step = std::min(35.f,(height-88)/n);
    const float h = 14.f+n*step+(types ? 0 : 12);
    const float x = reflectionShape ? std::clamp(width-480.f+12.f,12.f,width-244.f) : types ? 23.f : 184.f;
    const float y = types ? height-147-h : 54;
    card(box(x,y,222,h),10);
    const auto* reflection = room.reflectionFilterCount>0
        ? &room.reflectionFilters[std::clamp(room.reflectionSelected,0,room.reflectionFilterCount-1)] : nullptr;
    for (int i = 0; i < n; ++i) {
        constexpr C actions[] = {C::OpenEq,C::SaveEq,C::SaveAs,C::Library,C::CopyCurve,C::PasteCurve};
        const bool file = i>=count;
        const float row = y+7+i*step+(file?12:0);
        if (file && i==count) canvas.line({x+12,row-6},{x+210,row-6},border);
        const C id = types ? (reflectionShape ? C::ReflectionShape : C::Shape) : !file ? C::Preset : actions[i-count];
        const Rect rect = box(x+6,row,210,step);
        const bool hot = zone(rect,id,i);
        if (hot) canvas.fill(rect,raised,6);
        const wchar_t* label = types ? shapes[i].label : !file ? (roomView ? acoustics::rooms[i].name : presets[i]) :
            id==C::OpenEq ? (roomView?L"Open room…":L"Import APO / Peace…") :
            id==C::SaveEq ? (roomView?L"Save room":L"Save EQ preset") :
            id==C::SaveAs ? L"Save as…" : id==C::Library ? L"Saved presets…" : id==C::CopyCurve ? L"Copy EQ config" : L"Paste curve";
        const bool selected = types ? (reflectionShape ? (reflection && reflection->shape == i) :
                                       (eq.current() && eq.current()->shape == i)) :
            (!file && (roomView ? !room.saved && !room.edited && room.name == label : !eq.edited && eq.name == label));
        if (selected) canvas.circle({x+199,row+step/2},3.5f,white);
        canvas.text(label,box(x+18,row,171,step),14, selected || hot ? white : soft,500);
    }
}

void Desk::resized()
{
    dirty = true;
    navigation = settingsTabs = inspectorTabs = measurementTabs = deviceTabs = {};
}

void Desk::compose()
{
    if (width<560 || height<430) return;
    ui::Layout page(bounds());
    page.top(62);
    const auto footer=page.bottom(77);
    header();
    if (mixerView) mixerPanel();
    else if (advanced) advancedPanel();
    else if (effectsView) effectsPanel();
    else {
        const auto parameters=page.bottom(116);
        if (roomView) roomPanel();
        else graph(page.rest());
        controls(parameters);
    }
    outputBar(footer);
    if (updateNotice && menu==C::None) updatePanel();
    if (!toast.empty()) {
        const float wToast = std::min({width-58,660.f,88+toast.size()*7.5f});
        const Rect r = box((width-wToast)/2,height-60,wToast,42);
        zone(r,C::Dismiss);
        canvas.fill(r,raised,9);
        canvas.outline(r,faint,9);
        canvas.text(toast,{r.left+15,r.top,r.right-45,r.bottom},13,white);
        button(box(r.right-38,r.top+5,32,32),C::Dismiss);
    }
    if (menu != C::None) {
        beginOverlay();
        popup();
    }
}

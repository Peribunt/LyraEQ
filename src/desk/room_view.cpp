// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "room_materials.h"

using namespace view;
using C = Control;
namespace {
constexpr const wchar_t* materials[] = {L"Drywall", L"Plaster", L"Wood", L"Glass", L"Concrete",
                                        L"Carpet", L"Hardwood", L"Tile", L"Panels", L"Brick", L"Cork", L"Curtain",
                                        L"Slate", L"Parquet", L"Wool rug", L"Felt", L"Foam", L"Wood slats", L"Bookshelf", L"Diffuser",
                                        L"Bamboo", L"Linen", L"Terrazzo", L"Metal roof"};
static_assert(std::size(materials) == LYRA_MATERIAL_COUNT);
}

void Desk::swatches(float x, float w)
{
    const bool compact = height<660;
    const float row = compact ? 32.f : 43.f;
    surfaceBox = box(x-6,121,w+12,row*.95f);
    const bool over = zone(surfaceBox,C::Surface);
    if (over) canvas.fill(surfaceBox,raised,6);
    canvas.text(surfaces[surface],box(x,121,97,row*.95f),15,white,600);
    icon(C::ShapeMenu,{x+91,121+row*.475f},soft);
    const int current = room.material[surface];
    const auto title = current==LYRA_METAL_ROOF ? L"Corrugated steel" :
                       current==LYRA_SLATS ? L"Wood slats on felt" :
                       current==LYRA_ACOUSTIC_PANEL ? L"Acoustic panels · 1 ft × 1 ft" : materials[current];
    canvas.text(title,box(x+104,121,w-104,row*.95f),w<310?12.f:14.f,soft,450,2);
    constexpr int columns = 4, rows = (LYRA_MATERIAL_COUNT+columns-1)/columns;
    const float top = 125+row, gap = w<310 ? 7.f : 11.f, span = (w+gap)/columns;
    const float step = std::min(75.f,(height-215-top-22)/rows);
    const float caption = compact ? 17.f : 22.f;
    for (int i=0; i<static_cast<int>(std::size(materials)); ++i) {
        const float left = x+(i%columns)*span, y = top+(i/columns)*step;
        const float right = left+span-gap, bottom = y+step-caption;
        const bool selected = room.material[surface]==i;
        const bool hot = zone(box(left-3,y-4,span-gap+6,step-1),C::Material,i);
        // Show a lap joint on roofing and more than one row of books.
        const float sampleWidth = i==LYRA_METAL_ROOF ? 2.1f : i==LYRA_BOOKSHELF ? 1.28f : .76f;
        canvas.material(i,{left,y},{right,y},{left,bottom},sampleWidth,sampleWidth*(bottom-y)/(right-left),1);
        if (i==LYRA_GLASS) {
            const float h = bottom-y;
            canvas.line({left+3,bottom-2},{left+h*.67f,y+2},white,3,.25f);
            canvas.line({left+9,bottom-2},{left+6+h*.67f,y+2},white,1,.36f);
        }
        canvas.outline({left-1,y-1,right+1,bottom+1},selected?white:hot?soft:faint,2,selected?2.f:1.f,selected||hot?1.f:.65f);
        if (selected) {
            const float cy = y+std::min(11.f,(bottom-y)/2);
            canvas.circle({right-10,cy},7,white);
            canvas.line({right-13,cy},{right-11,cy+2},background,1.5f);
            canvas.line({right-11,cy+2},{right-7,cy-2},background,1.5f);
        }
        canvas.text(materials[i],box(left-2,bottom,right-left+4,caption-2),compact||w<310?12.f:13.f,selected||hot?white:soft,selected?600:450,1);
    }
    const int id = pressed.id==C::Material ? pressed.index : hover.id==C::Material ? hover.index : current;
    const float info = top+rows*step;
    canvas.text(number(L"Reflectivity   %.0f%%",100*acoustics::reflectivity(id)),box(x,info,w/2,24),13,soft,500);
    canvas.text(number(L"Dispersion   %.0f%%",100*acoustics::scattering(id)),box(x+w/2,info,w/2,24),13,soft,500,2);
    if (pressed.id==C::Material && changed) {
        const int face = camera.pick(mouse);
        const auto str = std::wstring(materials[pressed.index])+(face<0?L"":std::wstring(L"   →   ")+surfaces[face]);
        auto r = box(std::clamp(mouse.x-85,12.f,width-182),std::max(8.f,mouse.y-48),170,32);
        canvas.fill(r,raised,6);
        canvas.outline(r,faint,6);
        canvas.text(str,r,13,white,550,1);
    }
}

void Desk::wallMenu()
{
    const float x = std::clamp(wallOrigin.x,12.f,width-428);
    const float y = std::clamp(wallOrigin.y,12.f,height-332);
    card(box(x,y,414,320));
    canvas.text(surfaces[surface],box(x+15,y+7,145,35),15,white,600);
    if (surface<4) button(box(x+191,y+7,211,35),C::AllWalls,L"Apply current finish to all walls");
    for (int i=0;i<LYRA_MATERIAL_COUNT;++i) {
        const auto r = ui::cell(box(x+9,y+45,396,264),i,3,8);
        row(r,{C::Material,i},false,4);
        canvas.material(i,{r.left+5,r.top+6},{r.left+28,r.top+6},{r.left+5,r.top+27},.46f,.42f,1);
        canvas.text(materials[i],box(r.left+34,r.top,97,33),13,room.material[surface]==i?accent:soft,500);
    }
}

void Desk::headphoneMenu()
{
    const float x=headsetBox.left, w=headsetBox.right-x;
    const float h=std::size(headphoneNames)*34.f+12, y=std::min(headsetBox.bottom,height-85-h);
    card(box(x,y,w,h),8);
    for (int i=0;i<int(std::size(headphoneNames));++i) {
        const auto r=box(x+5,y+6+i*34.f,w-10,34);
        menuItem(r,{C::SetHeadset,i},headphoneNames[i],i==int(headsetChoice),1);
    }
}

void Desk::roomPanel()
{
    const float cut = width-std::clamp(width*.34f,326.f,480.f);
    canvas.text(L"Room simulation",box(28,74,164,34),19,white,550);
    const bool over = toggle(box(194,73,112,38),{C::RoomPower},{202,81},roomKnob,room.enabled);
    canvas.text(room.enabled ? L"On" : L"Off",box(252,75,50,34),14,over ? white : soft,500);
    if (cut>715) {
        const int face = hover.id==C::Face ? hover.index : -1;
        const auto hint = face>=0 ? std::wstring(surfaces[face])+L"  ·  "+materials[room.material[face]] :
                          hover.id==C::Dimension ? L"Click to type · Drag to resize" :
                          hover.id==C::RoomPoint ? L"Shift + drag for height" :
                          hover.id==C::RoomSource ? L"Speakers or head as source" :
                          hover.id==C::AddWoofer ? L"Add a bass-only woofer" :
                          hover.id==C::Aim ? L"Drag to rotate" :
                          hover.id==C::BeamEdge ? L"Drag to set beam width" :
                          hover.id==C::Reflections ? L"Show simulated sound paths" :
                          hover.id==C::AddSpeaker ? L"Add speaker" :
                          hover.id==C::RemoveSpeaker ? L"Remove selected speaker" :
                          hover.id==C::Pitch ? L"− below ears  /  + above ears" :
                          hover.id==C::AutoFace ? L"Keep all speakers aimed at the listener" :
                          hover.id==C::AutoGain ? L"Nearer: quieter · Farther: louder" :
                          hover.id==C::ResetPlacement ? L"Place all speakers in a symmetric ideal layout" :
                          hover.id==C::MirrorPlacement ? L"Mirror the dragged speaker across the room center" :
                          hover.id==C::Facing && inspector!=1 ? (room.autoFace ? L"Auto-face is on (Speakers → All)" : L"0° faces the listener") :
                          hover.id==C::Orbit ? L"Drag to orbit" : L"";
        canvas.text(hint,box(294,76,cut-585,32),12,muted);
    }
    const float decay = lyra_room_rt60(&room);
    const auto metrics = number(imperial?L"%.0f ft³   ·   ":L"%.1f m³   ·   ",room.width*room.depth*room.height*(imperial?35.314667:1)) +
                         (std::isfinite(decay) ? number(L"RT60   %.2f s",decay) : L"RT60   ∞");
    canvas.text(metrics,box(298,76,cut-450,32),13,soft,450,2);
    action(box(cut-141,78,38,28),C::Units,!imperial,imperial?L"ft":L"m");
    button(box(cut-98,76,83,32),C::Reset,L"Reset");
    roomScene(cut);
    canvas.line({cut,83},{cut,height-218},border);
    const float x = cut+25, end = width-28, w = end-x;
    const bool all = inspector == Room::allTab;
    const bool adjust = inspector == Room::adjustTab;
    const bool speaker = inspector>=2 && inspector<=room.speakerCount+1;
    const bool headSource = room.headSource();
    const bool headPanel = headSource && (speaker || all);
    float left = x;
    const float tabSize = w<360 ? 12.f : 13.f;
    auto tab = [&](int i,const wchar_t* label,float fraction) {
        const Rect r = box(left,73,w*fraction,39);
        this->tab(r,{C::Inspector,i},label,i==inspector,112,inspectorTabs,6,tabSize,false);
        left = r.right;
    };
    tab(0,L"Materials",.22f);
    tab(Room::soundTab,L"Sound",.16f);
    tab(1,L"Listener",.19f);
    tab(speaker || all ? inspector : 2,L"Speakers",.21f);
    {
        const Rect r = box(left,73,w*.22f,39);
        const bool hot = zone(r,C::Inspector,Room::adjustTab);
        const Color ink = adjust ? accent : hot ? white : muted;
        canvas.text(L"Sound",box(r.left,r.top+1,r.right-r.left,18),10.5f,ink,adjust?600:450,1);
        canvas.text(L"Adjustments",box(r.left,r.top+17,r.right-r.left,19),10.5f,ink,adjust?600:450,1);
        if (adjust) underline(inspectorTabs,r.left+6,r.right-6,112);
        left = r.right;
    }
    canvas.line({x,115},{end,115},border);
    if (speaker || all) {
        const float half = (w-4)/2;
        for (int i=0;i<2;++i) {
            const auto r = box(x+i*(half+4),121,half,28);
            const bool hot = zone(r,C::RoomSource,i);
            const bool active = headSource==(i==1);
            if (active || hot) canvas.fill(r,raised,5);
            if (active) canvas.outline(r,accent,5,1.f);
            canvas.text(i==0 ? L"Speakers" : L"Head",r,12.5f,active?accent:hot?white:soft,active?600:450,1);
        }
    }
    if ((speaker || all) && !headSource) {
        const float slot = std::min(40.f,(w-108)/(room.speakerCount+1));
        for (int i=0;i<=room.speakerCount;++i) {
            const int target = i==0 ? Room::allTab : i+1;
            const auto r = box(x+i*slot,155,slot-2,28);
            const bool hot = zone(r,C::Inspector,target);
            const bool current = inspector==target;
            if (current || hot) canvas.fill(r,raised,5);
            canvas.text(i==0 ? L"All" : room.label(i-1),r,slot<32?11.f:13.f,current ? accent : hot ? white : muted,600,1);
        }
        button(box(end-106,155,28,28),C::RemoveSpeaker,L"−",speaker && (room.mains()>1 || inspector!=2));
        button(box(end-78,155,28,28),C::AddSpeaker,L"+",room.speakerCount<LYRA_MAX_SPEAKERS);
        button(box(end-50,155,50,28),C::AddWoofer,L"+ WF",room.speakerCount<LYRA_MAX_SPEAKERS && room.wooferCount<4);
    }
    const int mainCount = room.mains();
    const int wooferCount = room.speakerCount - mainCount;
    const bool hasWoofers = wooferCount > 0;
    bool allDirectional = all, allOpen = all, allPositive = all, allNegative = all;
    if (all) for (int i=0;i<mainCount;++i) {
        if (!(room.aim.width_deg[i] > 0)) allDirectional = false;
        if (room.aim.width_deg[i] != 0) allOpen = false;
        if (room.speakers[i].polarity < 0) allPositive = false;
        if (room.speakers[i].polarity > 0) allNegative = false;
    }
    bool wooferPositive = hasWoofers, wooferNegative = hasWoofers;
    if (all) for (int i=mainCount;i<room.speakerCount;++i) {
        if (room.speakers[i].polarity < 0) wooferPositive = false;
        if (room.speakers[i].polarity > 0) wooferNegative = false;
    }
    const bool directional = speaker && room.aim.width_deg[inspector-2]>0;
    const bool woofer = speaker && room.woofer(inspector-2);
    const int rows = headPanel ? 3 : adjust ? 22 : all ? 18 : speaker ? (woofer?8:10) : inspector==Room::soundTab ? 7+room.speakerCount : 5+room.speakerCount;
    const float start = headPanel ? 155.f : adjust ? 264.f : speaker || all ? 186.f : 122.f;
    const float viewportBottom = height - 209;
    const float viewportHeight = std::max(1.f, viewportBottom - start);
    const bool scrollable = !headPanel && (all || adjust);
    const float row = all ? std::min(77.f, std::max(30.f, viewportHeight / rows))
                          : adjust ? std::min(44.f, std::max(30.f, viewportHeight / rows))
                                   : std::min(77.f, viewportHeight / rows);
    const float contentHeight = rows * row;
    if (scrollable) {
        roomScrollMax = std::max(0.f, contentHeight - viewportHeight);
        roomScroll = std::clamp(roomScroll, 0.f, roomScrollMax);
        roomScrollStep = row;
        roomScrollBox = box(x, start, w, viewportHeight);
    } else {
        roomScroll = 0;
        roomScrollMax = 0;
        roomScrollBox = {};
    }
    const float contentStart = start - (scrollable ? roomScroll : 0.f);
    const auto middle = [&](int i){ return contentStart+(i+.5f)*row; };
    auto field = [&](int i, C id, const wchar_t* label, bool enabled = true) {
        const float y = middle(i);
        const float labelWidth = w < 300 ? 74 : 94;
        canvas.text(label,box(x,y-17,labelWidth,34),13,enabled?soft:faint);
        const auto r = range(id);
        const bool active = enabled &&
                             !(id==C::Facing && inspector==1 && followingHead()) &&
                             !(room.autoFace && (inspector>=2 || inspector==Room::allTab) && (id==C::Facing || id==C::Pitch));
        track(x+labelWidth,y,w-labelWidth-73,id,active,r.low<0?r.fraction(0):0);
        const auto readout = box(end-72,y-14,72,28);
        if (active && zone(readout,C::Readout,int(id))) canvas.fill(readout,raised,5);
        if (editing==Hit{C::Readout,int(id)}) drawSize(readout);
        else canvas.text(reading(id),readout,14,active?white:muted,550,2);
    };
    auto gainRows = [&](int i, int begin, int endIndex, C gainId, C autoId, bool enabled = true) {
        const bool on = endIndex > begin && std::all_of(room.autoGain.begin()+begin, room.autoGain.begin()+endIndex, [](bool b){return b;});
        const bool mixed = endIndex - begin > 1 && !on &&
                           std::any_of(room.autoGain.begin()+begin, room.autoGain.begin()+endIndex, [](bool b){return b;});
        field(i, gainId, on || mixed ? L"Trim" : L"Gain", enabled);
        const float y = middle(i+1);
        if (enabled) switchRow(box(x,y-row/2,w,row),{autoId},L"Auto gain by distance",on,accent);
        else {
            canvas.text(L"Auto gain by distance",box(x,y-15,w-52,30),14,faint,500);
            canvas.fill(box(end-39,y-10,39,20),faint,10);
            canvas.circle({end-29,y},7,background);
        }
        if (mixed || (endIndex - begin == 1 && on))
            canvas.text(mixed ? L"Mixed" : number(L"%+.1f dB",room.speakerGain(begin)),
                        box(end-124,y-14,72,28),13,enabled?soft:muted,550,2);
    };
    auto section = [&](int i, const wchar_t* title) {
        const float y = middle(i);
        canvas.line({x,y-row*.36f},{end,y-row*.36f},border);
        canvas.text(title,box(x,y-13,w,26),14,white,600);
    };
    if (adjust) {
        const float gy = 122.f;
        canvas.text(L"Reflection rate",box(x,gy,w-134,24),13,white,600);
        button(box(end-124,gy-1,28,26),C::ReflectionAdd,L"+",room.reflectionFilterCount<LYRA_MAX_REFLECTION_FILTERS);
        button(box(end-94,gy-1,28,26),C::ReflectionRemove,L"−",room.reflectionFilterCount>0);
        button(box(end-64,gy-1,64,26),C::ReflectionReset,L"Clear",room.reflectionFilterCount>0);
        const Rect plot = box(x+34,gy+24,w-40,82);
        reflectionPlot = plot;
        zone(plot,C::ReflectionPlot);
        canvas.fill(plot,raised,4,.22f);
        if (audio.available) {
            canvas.clip(plot);
            const float span = plot.right-plot.left;
            const float barWidth = std::max(2.f,span/LYRA_SPECTRUM_BANDS*.72f);
            for (int i=0;i<LYRA_SPECTRUM_BANDS;++i) {
                const float energy = std::clamp(audio.spectrum[i],0.f,1.f);
                if (energy<=.001f) continue;
                const float hz = spectrumBandHz(i);
                const float rate = std::clamp(room.reflectionRate(hz)/100.f,0.f,1.f);
                const float height = (plot.bottom-plot.top)*energy*rate;
                if (height<=.5f) continue;
                const float cx = plot.left+normalized(hz,20.f,20000.f)*span;
                const float left = std::max(plot.left,cx-barWidth*.5f);
                const float right = std::min(plot.right,cx+barWidth*.5f);
                canvas.fill({left,plot.bottom-height,right,plot.bottom},accent,1.5f,.16f+.14f*energy);
            }
            canvas.unclip();
        }
        for (int pct : {0,25,50,75,100}) {
            const float y = plot.bottom-(pct/100.f)*(plot.bottom-plot.top);
            canvas.line({plot.left,y},{plot.right,y},soft,1,pct%50 ? .08f : .22f);
            if (!(pct%50))
                canvas.text(number(L"%.0f%%",pct),box(x,y-9,30,18),10.5f,muted,450,2);
        }
        for (int hz : {20,50,100,200,500,1000,2000,5000,10000,20000}) {
            const float px = plot.left+normalized(float(hz),20.f,20000.f)*(plot.right-plot.left);
            const bool major = hz==100 || hz==1000 || hz==10000;
            canvas.line({px,plot.top},{px,plot.bottom},soft,1,major ? .18f : .06f);
            if (major) {
                const auto label = hz<1000 ? std::to_wstring(hz) : std::to_wstring(hz/1000)+L"k";
                canvas.text(label,box(px-22,plot.bottom+2,44,16),10.5f,muted,450,1);
            }
        }
        std::vector<Point> curve;
        curve.reserve(97);
        for (int i=0;i<=96;++i) {
            const float t = i/96.f;
            const float hz = logarithmic(t,20.f,20000.f);
            const float rate = room.reflectionRate(hz);
            curve.push_back({plot.left+t*(plot.right-plot.left),
                             plot.bottom-(rate/100.f)*(plot.bottom-plot.top)});
        }
        canvas.clip(plot);
        canvas.path(curve,accent,2.0f);
        for (int i=0;i<room.reflectionFilterCount;++i) {
            const auto& filter = room.reflectionFilters[i];
            const int shape = std::clamp(filter.shape,0,int(std::size(shapes))-1);
            const float hz = std::clamp(filter.hz,20.f,20000.f);
            float level = std::clamp(filter.rate,0.f,100.f);
            if (!shapes[shape].gain) {
                BiQuad response(shapes[shape].type,0.f,hz,48000,std::clamp(filter.q,.1f,20.f),false);
                level = std::clamp(float(100*std::pow(10,response.gainAt(hz,48000)/20)),0.f,100.f);
            }
            const float px = plot.left+normalized(hz,20.f,20000.f)*(plot.right-plot.left);
            const float py = plot.bottom-(level/100.f)*(plot.bottom-plot.top);
            const Point p{std::clamp(px,plot.left,plot.right),std::clamp(py,plot.top,plot.bottom)};
            const bool selected = i==room.reflectionSelected;
            const bool hot = zone(around(p,11),C::ReflectionNode,i);
            const Color color = selected ? accent : hot ? white : soft;
            if (selected) canvas.ring(p,13.5f,color,1.1f,.48f);
            const bool solid = hot || selected;
            canvas.circle(p,solid ? 8.5f : 8.f,solid ? color : background);
            canvas.ring(p,8.f,color,1.6f);
            canvas.text(std::to_wstring(i+1),around(p,12),10.f,solid ? background : color,700,1);
            if (!filter.on) canvas.line({p.x-6,p.y+6},{p.x+6,p.y-6},muted,1.5f);
        }
        canvas.unclip();
    }
    clipped(box(x,start,w,viewportHeight), [&] {
    if (headPanel) {
        const float y0 = middle(0);
        canvas.text(L"Head source active",box(x,y0-18,w,36),18,white,600);
        canvas.text(L"Headphones are the room source.",box(x,y0+18,w,24),13,soft);
        canvas.text(L"Direct L/R stays unchanged; echoes",box(x,y0+42,w,24),13,soft);
        canvas.text(L"radiate from your head position.",box(x,y0+66,w,24),13,soft);
        canvas.text(L"Speaker placement is saved for when",box(x,y0+104,w,24),13,muted);
        canvas.text(L"you switch back to Speakers.",box(x,y0+128,w,24),13,muted);
    }
    else if (!inspector) swatches(x,w);
    else if (inspector==Room::soundTab) {
        field(0,C::Order,L"Order");
        field(1,C::Time,L"Early limit");
        field(2,C::Temperature,w<300?L"Temp.":L"Temperature");
        const float originalY = middle(3);
        if (headSource) canvas.text(L"Head direct  ·  normal headphone channels",box(x,originalY-15,w,30),13,soft,500);
        else switchRow(box(x,originalY-15,w,30),{C::Original},L"Mix original channels",room.original,white);
        switchRow(box(x,middle(4)-row/2,w,row),{C::BypassEq},L"Bypass EQ for room only",room.bypassEq,accent);
        field(5,C::RoomPreamp,L"Room trim");
        canvas.line({x,middle(5)+row/2},{end,middle(5)+row/2},border);
        canvas.text(L"First reflections",box(x,middle(6)-15,145,30),14,white,550);
        surfaceBox = box(x+146,middle(6)-row/2,w-146,row);
        if (zone(surfaceBox,C::Surface)) canvas.fill(surfaceBox,raised,5);
        canvas.text(surfaces[surface],box(x+146,middle(6)-15,w-169,30),13,soft,450,2);
        icon(C::ShapeMenu,{end-8,middle(6)},soft);
        for (int i=0; i<room.speakerCount; ++i) {
            LyraReflection paths[LYRA_SURFACES];
            lyra_room_reflections_3d(&room,&room.aim,i,paths);
            const auto& path = paths[surface];
            const float y = middle(7+i);
            canvas.text(room.label(i),box(x,y-15,80,30),13,soft);
            const auto text = path.weight>0 ? number(L"%.2f ms    ·    ",path.delay_ms)+number(L"%.1f dB",20*std::log10(path.weight))
                                              : L"No reflected path";
            canvas.text(text,box(x+80,y-15,w-80,30),14,soft,550,2);
        }
    } else if (adjust) {
        const bool hasFilter = room.reflectionFilterCount>0;
        const int selectedFilter = hasFilter ? std::clamp(room.reflectionSelected,0,room.reflectionFilterCount-1) : -1;
        const auto* filter = hasFilter ? &room.reflectionFilters[selectedFilter] : nullptr;
        const bool gainShape = hasFilter && shapes[std::clamp(filter->shape,0,int(std::size(shapes))-1)].gain;
        const float sy = middle(1);
        const auto shapeBox = box(x,sy-row/2,w,row);
        const bool shapeHot = hasFilter && zone(shapeBox,C::ReflectionShapeMenu);
        if (shapeHot) canvas.fill(shapeBox,raised,6);
        if (hasFilter) {
            const int shape = std::clamp(filter->shape,0,int(std::size(shapes))-1);
            BiQuad symbol(shapes[shape].type,6,1000,48000,.9,false);
            arc.clear();
            for (int i=0;i<=24;++i) {
                const float response = symbol.gainAt(logarithmic(i/24.f,100,10000),48000);
                arc.push_back({x+i*1.4f,sy-std::clamp(float(response),-7.f,6.f)*1.2f});
            }
            canvas.path(arc,white,1.6f);
            canvas.text(shapes[shape].label,box(x+40,sy-15,w-62,30),14,white,500);
            icon(C::ShapeMenu,{end-22,sy},soft);
        } else canvas.text(L"Shape",box(x,sy-15,w,30),13,faint);
        const float ey = middle(0);
        const auto power = box(x+4,ey-14,28,28);
        const bool powerHot = hasFilter && zone(power,{C::ReflectionEnable});
        if (powerHot) canvas.fill(power,raised,5);
        const Color enabledInk = !hasFilter ? faint : filter->on ? white : muted;
        icon(C::ReflectionEnable,{x+18,ey},enabledInk);
        const auto bandLabel = hasFilter ? L"Band "+std::to_wstring(selectedFilter+1) : L"Band";
        canvas.text(bandLabel,box(x+40,ey-15,w-140,30),15,enabledInk,600);
        button(box(end-92,ey-14,28,28),C::ReflectionPrevious,L"",hasFilter && room.reflectionFilterCount>1);
        button(box(end-64,ey-14,28,28),C::ReflectionNext,L"",hasFilter && room.reflectionFilterCount>1);
        button(box(end-36,ey-14,28,28),C::ReflectionRemove,L"",hasFilter);
        field(2,C::ReflectionHz,L"Frequency",hasFilter);
        field(3,C::ReflectionQ,L"Width / Q",hasFilter);
        field(4,C::ReflectionRate,L"Reflect rate",gainShape);
        const float py = middle(5);
        canvas.text(L"Presets",box(x,py-15,64,30),13,soft);
        static constexpr const wchar_t* names[] = {L"Default",L"Dense",L"Critical",L"Live"};
        const float presetLeft = x+64;
        const float presetWidth = (end-presetLeft-12)/4;
        for (int i=0;i<4;++i) {
            const Rect r = box(presetLeft+i*(presetWidth+4),py-14,presetWidth,28);
            const bool hot = zone(r,C::AdjustPreset,i);
            if (hot) canvas.fill(r,raised,5);
            canvas.text(names[i],r,11.5f,hot?white:soft,500,1);
        }
        section(6,L"Clarity");
        field(7,C::Clarity,L"Clarity");
        field(8,C::PreDelay,L"Pre-delay");
        field(9,C::EarlyGain,L"Early refl.");
        field(10,C::TailGain,L"Late tail");
        field(11,C::HfDamping,L"HF damping");
        field(12,C::TailDecay,L"Tail decay");
        section(13,L"Dynamics");
        field(14,C::WetDucking,L"Wet ducking");
        field(15,C::PresenceDuck,L"Presence duck");
        switchRow(box(x,middle(16)-row/2,w,row),{C::WetLimiter},L"Wet limiter",room.limiter,accent);
        section(17,L"Image");
        field(18,C::WetWidth,L"Wet width");
        field(19,C::BinauralAmount,L"Binaural");
        field(20,C::BassMono,L"Bass mono");
        canvas.text(L"100% = unchanged · double-click graph to add",box(x,middle(21)-15,w,30),12,muted);
    } else if (all) {
        section(0,L"All Speakers");
        switchRow(box(x,middle(1)-row/2,w,row),{C::AutoFace},L"Auto-face all speakers",room.autoFace,accent);
        field(2,C::Elevation,L"Height");
        field(3,C::Facing,L"Aim L / R");
        field(4,C::Pitch,L"Aim ↓ / ↑");
        gainRows(5, 0, mainCount, C::SpeakerGain, C::AutoGain);
        const float cy = middle(7);
        canvas.text(L"Pattern",box(x,cy-15,74,30),14,soft);
        for (int i=0;i<2;++i) {
            const Rect r = box(end-(i?109.f:177.f),cy-15,i?109.f:66.f,30);
            const bool hot = zone(r,C::Radiation,i);
            const bool active = i ? allDirectional : allOpen;
            if (hot || active) canvas.fill(r,raised,5);
            canvas.text(i?L"Directional":L"Open",r,14,active||hot?white:muted,active?600:450,1);
        }
        if (allDirectional) field(8,C::BeamWidth,L"Beam width");
        else {
            canvas.text(L"Coverage",box(x,middle(8)-15,94,30),14,soft);
            canvas.text(allOpen?L"360°":L"Mixed",box(end-76,middle(8)-15,76,30),14,white,550,2);
        }
        const float py = middle(9);
        const bool polarityHot = zone(box(x,py-16,102,32),C::Polarity);
        canvas.text(allPositive ? L"Polarity   +" : allNegative ? L"Polarity   −" : L"Polarity   mixed",
                    box(x,py-17,150,34),14,polarityHot?white:soft,600);
        canvas.text(L"Applies to all speakers",box(x+150,py-15,w-150,30),12,muted,450,2);
        section(10,L"All Woofers");
        if (hasWoofers) switchRow(box(x,middle(11)-row/2,w,row),{C::AutoFaceWoofers},L"Auto-face all woofers",room.autoFaceWoofers,accent);
        else {
            const float y = middle(11);
            canvas.text(L"Auto-face all woofers",box(x,y-15,w-52,30),14,faint,500);
            canvas.fill(box(end-39,y-10,39,20),faint,10);
            canvas.circle({end-29,y},7,background);
        }
        field(12,C::WooferElevation,L"Height",hasWoofers);
        gainRows(13, mainCount, room.speakerCount, C::WooferGain, C::WooferAutoGain, hasWoofers);
        field(15,C::Lowpass,L"Low-pass",hasWoofers);
        const float wy = middle(16);
        const bool wooferPolarityHot = hasWoofers && zone(box(x,wy-16,102,32),C::WooferPolarity);
        const wchar_t* wooferPolarity = !hasWoofers ? L"Polarity" : wooferPositive ? L"Polarity   +" :
                                        wooferNegative ? L"Polarity   −" : L"Polarity   mixed";
        canvas.text(wooferPolarity,box(x,wy-17,150,34),14,wooferPolarityHot?white:hasWoofers?soft:muted,600);
        canvas.text(hasWoofers ? L"Syncs all woofers" : L"No woofers",box(x+150,wy-15,w-150,30),12,muted,450,2);
        button(box(x,middle(17)-15,w,30),C::ResetPlacement,L"Reset placement");
    } else {
        field(0,C::PosX,L"From left");
        field(1,C::PosY,L"From front");
        if (inspector == 1) {
            field(2,C::Facing,L"Facing");
            const float y=middle(3)+row/2, size=std::min(2*row-6,116.f);
            canvas.roomModel({x+size/2,y+.06f*size},-1,2.65f,.05f,size/36,{-.48f,.55f,.85f},0,-1,headset,false);
            const float left=x+size+12;
            canvas.text(L"Headphones",box(left,y-28,end-left,23),13,muted);
            headsetBox=box(left,y-3,end-left,31);
            const auto label=std::wstring(headsetChoice==Headphones::Auto?L"Auto · ":L"")+headphoneNames[int(headset)];
            combo(headsetBox,{C::HeadsetMenu},label);
        } else if (woofer) {
            field(2,C::Elevation,L"Height");
            gainRows(3, inspector-2, inspector-1, C::SpeakerGain, C::AutoGain);
            field(5,C::Lowpass,L"Low-pass");
            canvas.text(L"All woofers   ·   Mono   ·   24 dB/oct",box(x,middle(6)-15,w,30),13,muted);
        } else {
            field(2,C::Elevation,L"Height");
            field(3,C::Facing,L"Aim L / R");
            field(4,C::Pitch,L"Aim ↓ / ↑");
            gainRows(5, inspector-2, inspector-1, C::SpeakerGain, C::AutoGain);
            const float cy = middle(7);
            canvas.text(L"Pattern",box(x,cy-15,74,30),14,soft);
            for (int i=0;i<2;++i) {
                const Rect r = box(end-(i?109.f:177.f),cy-15,i?109.f:66.f,30);
                const bool hot = zone(r,C::Radiation,i);
                const bool active = directional==(i!=0);
                if (hot || active) canvas.fill(r,raised,5);
                canvas.text(i?L"Directional":L"Open",r,14,active||hot?white:muted,active?600:450,1);
            }
            if (directional) field(8,C::BeamWidth,L"Beam width");
            else {
                canvas.text(L"Coverage",box(x,middle(8)-15,94,30),14,soft);
                canvas.text(L"360°",box(end-76,middle(8)-15,76,30),14,white,550,2);
            }
        }
        if (speaker) {
            const float y = middle(rows-1);
            const bool hot = zone(box(x,y-16,102,32),C::Polarity);
            canvas.text(room.speakers[inspector-2].polarity > 0 ? L"Polarity   +" : L"Polarity   −",
                        box(x,y-17,135,34),14,hot?white:soft,600);
        }
        for (int i=0; i<room.speakerCount; ++i) {
            if (inspector != 1 && inspector != i+2) continue;
            const float y = middle(inspector == 1 ? 5+i : rows-1);
            const float distance = room.distance(i);
            const float ms = distance/(.3313f*std::sqrt(1+room.temperature_c/273.15f));
            if (inspector==1) canvas.text(std::wstring(room.label(i))+L" path",box(x,y-15,94,30),13,muted);
            canvas.text(number(imperial?L"%.2f ft   ·   ":L"%.2f m   ·   ",display(C::Width,distance))+number(L"%.2f ms",ms),box(x+90,y-15,w-90,30),14,soft,450,2);
        }
    }
    });
    if (scrollable && roomScrollMax > 0) {
        const float trackX = end + 10, trackTop = start + 4, trackHeight = viewportHeight - 8;
        canvas.fill(box(trackX, trackTop, 3, trackHeight), border, 1.5f);
        const float thumbHeight = std::max(18.f, trackHeight * viewportHeight / contentHeight);
        const float thumbTop = trackTop + (trackHeight - thumbHeight) * (roomScroll / roomScrollMax);
        canvas.fill(box(trackX, thumbTop, 3, thumbHeight), soft, 1.5f);
    }
}

void Desk::surfaceMenu()
{
    const float h = 14+34*std::size(surfaces), x = std::min(surfaceBox.left,width-225);
    const float y = std::min(surfaceBox.bottom,height-h-16);
    card(box(x,y,205,h));
    for (int i=0; i<LYRA_SURFACES; ++i) {
        const auto r = box(x+6,y+7+i*34,193,34);
        const bool hot = row(r,{C::SelectSurface,i});
        canvas.text(surfaces[i],box(x+17,r.top,85,34),14,hot || surface==i ? white : soft,500);
        canvas.text(materials[room.material[i]],box(x+103,r.top,87,34),12,muted,450,2);
    }
}

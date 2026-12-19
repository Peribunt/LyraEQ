// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"

using namespace view;
using C = Control;
namespace {
constexpr const wchar_t* materials[] = {L"Drywall", L"Plaster", L"Wood", L"Glass", L"Concrete",
                                        L"Carpet", L"Hardwood", L"Tile", L"Panels", L"Brick", L"Cork", L"Curtain"};
static_assert(std::size(materials) == LYRA_MATERIAL_COUNT);
constexpr const wchar_t* tabs[] = {L"Materials", L"Listener", L"Left", L"Right", L"Sound"};
}

void Desk::swatches(float x, float w, float row)
{
    surfaceBox = box(x-6,121,w+12,row*.95f);
    const bool over = zone(surfaceBox,C::Surface);
    if (over) canvas.fill(surfaceBox,raised,6);
    canvas.text(surfaces[surface],box(x,121,97,row*.95f),15,white,600);
    icon(C::ShapeMenu,{x+91,121+row*.475f},soft);
    canvas.text(materials[room.material[surface]],box(x+110,121,w-110,row*.95f),14,soft,450,2);
    const float step = row*1.08f, gap = 13, span = (w+gap)/3;
    for (int i=0; i<static_cast<int>(std::size(materials)); ++i) {
        const float left = x+(i%3)*span, y = 126+row+(i/3)*step;
        const float right = left+span-gap, bottom = y+step-26;
        const bool selected = room.material[surface]==i;
        const bool hot = zone(box(left-3,y-4,span-gap+6,step-1),C::Material,i);
        canvas.material(i,{left,y},{right,y},{left,bottom},1.4f,1.4f*(bottom-y)/(right-left),1);
        if (i==LYRA_GLASS) {
            const float h = bottom-y;
            canvas.line({left+3,bottom-2},{left+h*.67f,y+2},white,3,.25f);
            canvas.line({left+9,bottom-2},{left+6+h*.67f,y+2},white,1,.36f);
        }
        canvas.outline({left-1,y-1,right+1,bottom+1},selected?white:hot?soft:faint,2,selected?2.f:1.f,selected||hot?1.f:.65f);
        if (selected) {
            canvas.circle({right-11,y+11},7,white);
            canvas.line({right-14,y+11},{right-12,y+13},background,1.5f);
            canvas.line({right-12,y+13},{right-8,y+9},background,1.5f);
        }
        canvas.text(materials[i],box(left,bottom,right-left,21),13,selected||hot?white:soft,selected?600:450,1);
    }
    canvas.text(w<300?L"Click to apply  ·  Drag onto a surface":L"Click to apply   ·   Drag a material onto a surface",
                box(x,125+5.32f*row,w,.68f*row),12,muted,400,1);
    if (pressed.id==C::Material && changed) {
        const int face = camera.pick(mouse);
        const auto str = std::wstring(materials[pressed.index])+(face<0?L"":std::wstring(L"   →   ")+surfaces[face]);
        auto r = box(std::clamp(mouse.x-85,12.f,width-182),std::max(8.f,mouse.y-48),170,32);
        canvas.fill(r,raised,6);
        canvas.outline(r,faint,6);
        canvas.text(str,r,13,white,550,1);
    }
}

void Desk::roomPanel()
{
    const float cut = width-std::clamp(width*.34f,326.f,480.f);
    canvas.text(L"Room simulation",box(28,74,164,34),19,white,550);
    const bool over = zone(box(194,73,112,38),C::RoomPower);
    canvas.fill(box(202,81,40,22),room.enabled ? white : over ? muted : faint,11);
    canvas.circle({room.enabled ? 231.f : 213.f,92},8,room.enabled ? background : white);
    canvas.text(room.enabled ? L"On" : L"Off",box(252,75,50,34),14,over ? white : soft,500);
    if (cut>715) {
        const int face = hover.id==C::Face ? hover.index : -1;
        const auto hint = face>=0 ? std::wstring(surfaces[face])+L"  ·  "+materials[room.material[face]] :
                          hover.id==C::Dimension ? L"Click to type · Drag to resize" :
                          hover.id==C::RoomPoint ? L"Drag to position" :
                          hover.id==C::Aim ? L"Drag to rotate" :
                          hover.id==C::BeamEdge ? L"Drag to set beam width" :
                          hover.id==C::WaveMode ? (hover.index ? L"Stylized first bounces" : L"Live output · 10× slower") :
                          hover.id==C::Pitch ? L"− below ears  /  + above ears" :
                          hover.id==C::Facing && inspector!=1 ? L"0° faces the listener" :
                          hover.id==C::Orbit ? L"Drag to orbit" : L"";
        canvas.text(hint,box(294,76,cut-585,32),12,muted);
    }
    const auto metrics = number(L"%.1f m³     ·     ",room.width*room.depth*room.height) +
                         number(L"RT60   %.2f s",lyra_room_rt60(&room));
    canvas.text(metrics,box(298,76,cut-412,32),13,soft,450,2);
    button(box(cut-98,76,83,32),C::Reset,L"Reset");
    roomScene(cut);
    canvas.line({cut,83},{cut,height-218},border);
    const float x = cut+25, end = width-28, w = end-x;
    const float tabWidth[] = {.27f,.23f,.13f,.16f,.21f};
    float left = x;
    for (int i : {0,4,1,2,3}) {
        const Rect tab = box(left,73,w*tabWidth[i],39);
        const bool hot = zone(tab,C::Inspector,i);
        canvas.text(tabs[i],tab,w<310?13.f:14.f,i==inspector || hot ? white : muted,i==inspector?600:450,1);
        if (i==inspector) canvas.fill(box(left+6,112,tabWidth[i]*w-12,2),white,1);
        left = tab.right;
    }
    canvas.line({x,115},{end,115},border);
    const bool speaker = inspector==2 || inspector==3;
    const bool directional = speaker && room.aim.width_deg[inspector-2]>0;
    const int rows = speaker ? 9 : inspector==4 ? 8 : 6;
    const float row = std::min(77.f,(height-331)/rows);
    const auto middle = [&](int i){ return 122+(i+.5f)*row; };
    auto field = [&](int i, C id, const wchar_t* label) {
        const float y = middle(i);
        const float labelWidth = w < 300 ? 74 : 94;
        canvas.text(label,box(x,y-17,labelWidth,34),13,soft);
        const auto r = range(id);
        track(x+labelWidth,y,w-labelWidth-73,id,true,r.low<0?r.fraction(0):0);
        canvas.text(number(r.format,value(id)),box(end-76,y-16,76,32),14,white,550,2);
    };
    if (!inspector) swatches(x,w,row);
    else if (inspector==4) {
        field(0,C::Order,L"Order");
        field(1,C::Time,L"Early limit");
        field(2,C::Temperature,w<300?L"Temp.":L"Temperature");
        const float originalY = middle(3);
        const bool hot = zone(box(x,originalY-15,w,30),C::Original);
        canvas.text(L"Mix original channels",box(x,originalY-15,w-52,30),14,hot?white:soft,500);
        canvas.fill(box(end-39,originalY-10,39,20),room.original?white:faint,10);
        canvas.circle({end-(room.original?10.f:29.f),originalY},7,room.original?background:white);
        if (room.original) canvas.text(L"Set Dry below. Room stays at 100%.",box(x,middle(4)-15,w,30),13,muted);
        else canvas.text(L"Use Room mix for a wet / dry blend.",box(x,middle(4)-15,w,30),13,muted);
        canvas.line({x,middle(4)+row/2},{end,middle(4)+row/2},border);
        canvas.text(L"First reflections",box(x,middle(5)-15,145,30),14,white,550);
        surfaceBox = box(x+146,middle(5)-17,w-146,34);
        if (zone(surfaceBox,C::Surface)) canvas.fill(surfaceBox,raised,5);
        canvas.text(surfaces[surface],box(x+146,middle(5)-15,w-169,30),13,soft,450,2);
        icon(C::ShapeMenu,{end-8,middle(5)},soft);
        for (int i=0; i<2; ++i) {
            LyraReflection paths[LYRA_SURFACES];
            lyra_room_reflections_3d(&room,&room.aim,i,paths);
            const auto& path = paths[surface];
            const float y = middle(6+i);
            canvas.text(i?L"Right":L"Left",box(x,y-15,80,30),13,soft);
            const auto text = path.weight>0 ? number(L"%.2f ms    ·    ",path.delay_ms)+number(L"%.1f dB",20*std::log10(path.weight))
                                              : L"No reflected path";
            canvas.text(text,box(x+80,y-15,w-80,30),14,soft,550,2);
        }
    } else {
        field(0,C::PosX,L"From left");
        field(1,C::PosY,L"From front");
        if (inspector == 1) field(2,C::Facing,L"Facing");
        else {
            field(2,C::Elevation,L"Height");
            field(3,C::Facing,L"Aim L / R");
            field(4,C::Pitch,L"Aim ↓ / ↑");
            field(5,C::SpeakerGain,L"Gain");
            const float cy = middle(6);
            canvas.text(L"Pattern",box(x,cy-15,74,30),14,soft);
            for (int i=0;i<2;++i) {
                const Rect r = box(end-(i?109.f:177.f),cy-15,i?109.f:66.f,30);
                const bool hot = zone(r,C::Radiation,i);
                const bool active = directional==(i!=0);
                if (hot || active) canvas.fill(r,raised,5);
                canvas.text(i?L"Directional":L"Open",r,14,active||hot?white:muted,active?600:450,1);
            }
            if (directional) field(7,C::BeamWidth,L"Beam width");
            else {
                canvas.text(L"Coverage",box(x,middle(7)-15,94,30),14,soft);
                canvas.text(L"360°",box(end-76,middle(7)-15,76,30),14,white,550,2);
            }
            const float y = middle(rows-1);
            const bool hot = zone(box(x,y-19,135,38),C::Polarity);
            canvas.text(room.speakers[inspector-2].polarity > 0 ? L"Polarity   +" : L"Polarity   −",
                        box(x,y-17,135,34),14,hot?white:soft,600);
        }
        for (int i=0; i<2; ++i) {
            if (inspector != 1 && inspector != i+2) continue;
            const float y = middle(inspector == 1 ? 4+i : rows-1);
            const auto& s = room.speakers[i];
            const float distance = std::hypot(s.x-room.listener_x,s.y-room.listener_y,s.z-1.2f);
            const float ms = distance/(.3313f*std::sqrt(1+room.temperature_c/273.15f));
            if (inspector==1) canvas.text(i ? L"Right path" : L"Left path",box(x,y-15,94,30),13,muted);
            canvas.text(number(L"%.2f m   ·   ",distance)+number(L"%.2f ms",ms),box(x+90,y-15,w-90,30),14,soft,450,2);
        }
    }
}

void Desk::surfaceMenu()
{
    popupStart = zones.size();
    const float h = 14+34*std::size(surfaces), x = std::min(surfaceBox.left,width-225);
    const float y = std::min(surfaceBox.bottom,height-h-16);
    canvas.fill(box(x-4,y,213,h+8),0,12,.2f);
    canvas.fill(box(x,y,205,h),panel,9);
    canvas.outline(box(x,y,205,h),border,9);
    for (int i=0; i<LYRA_SURFACES; ++i) {
        const auto r = box(x+6,y+7+i*34,193,34);
        const bool hot = zone(r,C::SelectSurface,i);
        if (hot) canvas.fill(r,raised,5);
        canvas.text(surfaces[i],box(x+17,r.top,85,34),14,hot || surface==i ? white : soft,500);
        canvas.text(materials[room.material[i]],box(x+103,r.top,87,34),12,muted,450,2);
    }
}

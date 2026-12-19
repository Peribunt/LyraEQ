// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include "live_config.h"
using namespace view;
using C = Control;

namespace {
std::wstring format(const Endpoint& d)
{
    if (!d.rate) return L"Format unavailable";
    return number(d.rate%1000 ? L"%.1f kHz" : L"%.0f kHz",d.rate/1000.) + L"   ·   " +
        (d.channels==2 ? L"Stereo" : d.channels==1 ? L"Mono" : std::to_wstring(d.channels)+L" channels");
}
}

void Desk::outputBar()
{
    const float y = height-38;
    canvas.line({0,y-39},{width,y-39},border);
    const auto* d = audio.current();
    const float x = width*.43f;
    const bool hot = zone(box(17,y-31,x-29,62),C::Outputs);
    if (hot || menu==C::Outputs) canvas.fill(box(17,y-30,x-29,60),panel,8);
    for (int i=0;i<3;++i) {
        const float h = i==0 ? 11 : i==1 ? 22 : 16;
        canvas.fill(box(31+i*6.f,y-h/2,3.6f,h),soft,2);
    }
    canvas.text(d ? d->name : L"Playback outputs",box(65,y-23,x-114,24),15,white,550);
    canvas.text(d ? (d->normal?L"Default   ·   ":L"")+format(*d) : L"No active Windows output",box(65,y+1,x-114,24),13,muted);
    icon(C::ShapeMenu,{x-32,y},soft);
    canvas.line({x,y-19},{x,y+19},border);
    const float end = width-141;
    const auto count = std::count_if(audio.devices.begin(),audio.devices.end(),[&](const Endpoint& e){return audio.chosen(e) && e.attached;});
    const bool stereo = std::any_of(audio.devices.begin(),audio.devices.end(),[&](const Endpoint& e){
        return audio.chosen(e) && e.attached && e.supportsRoom();
    });
    if (audio.needsRoomUpdate && !audio.installing() && (roomView || room.enabled)) {
        const auto update = box(end-138,y-17,130,34);
        canvas.text(L"Room needs a driver update",box(x+17,y-23,end-x-160,24),14,white,550);
        canvas.text(L"Restarts Windows Audio",box(x+17,y+1,end-x-160,24),13,muted);
        canvas.fill(update,zone(update,C::UpdateRoomDriver)?white:soft,7);
        canvas.text(L"Update audio…",update,14,background,600,1);
    } else {
        std::wstring line = audio.installing() ? L"Setting up audio…" : audio.updating() ? L"Applying changes…" :
            !audio.failure.empty() ? L"Changes not applied" : !count ? (audio.selected.empty()?L"No output selected":L"Output disconnected") :
            bypass ? L"Bypassed" : audio.connected ? L"Applied to "+std::to_wstring(count)+(count==1?L" output":L" outputs") : L"Not connected";
        const auto sub = !audio.failure.empty()?L"Open the device menu for details" : !count ? L"Choose a device from the menu on the left" :
            bypass?L"Direct signal":!room.active() || (!room.original && room.mix==0)?L"Equalizer":
            !stereo?L"EQ only · Room needs front L/R":L"Equalizer   +   Room";
        canvas.text(line,box(x+22,y-23,end-x-28,24),14,white,550);
        canvas.text(sub,box(x+22,y+1,end-x-28,24),13,muted);
    }
    if (zone(box(end,y-27,118,54),C::Split)) canvas.fill(box(end,y-27,118,54),panel,6);
    canvas.text(split?L"L / R peaks":L"Peak",box(end+8,y-23,110,24),13,soft,500);
    canvas.text(audio.status,box(end+8,y+1,110,24),12,muted);
}

void Desk::outputMenu()
{
    popupStart = zones.size();
    const int total = int(audio.devices.size());
    const int shown = std::min(std::max(1,total),std::max(1,int((height-265)/61)));
    scroll = std::min(scroll,std::max(0,total-shown));
    const float w = std::min(730.f,width-52), x = (width-w)/2, h = shown*61+162, y = height-79-h, end=x+w;
    canvas.fill(box(x-7,y-4,w+14,h+13),0,16,.23f);
    canvas.fill(box(x,y,w,h),panel,12);
    canvas.outline(box(x,y,w,h),border,12);
    canvas.text(L"Playback outputs",box(x+24,y+10,256,36),19,white,600);
    canvas.text(L"Select one or more devices. Monitor changes the meter only.",box(x+24,y+43,w-130,21),13,soft);
    if (audio.needsRoomUpdate) button(box(end-248,y+16,132,34),C::UpdateRoomDriver,L"Update audio…",!audio.installing());
    button(box(end-106,y+16,90,34),C::Refresh,L"Refresh");
    if (!total) canvas.text(L"No active playback devices. Connect an output and refresh.",box(x+24,y+74,w-48,61),14,muted);
    for (int i=scroll;i<std::min(total,scroll+shown);++i) {
        const auto& d = audio.devices[i];
        const bool selected = audio.chosen(d);
        const float cy = y+104+(i-scroll)*61;
        canvas.line({x+23,cy-30.5f},{end-23,cy-30.5f},border);
        const auto monitor = box(x+15,cy-26,w-264,52);
        const bool watch = zone(monitor,C::Monitor,i);
        if (watch) canvas.fill(monitor,raised,7);
        canvas.ring({x+35,cy},7,i==audio.monitored?white:muted,1.3f);
        if (i==audio.monitored) canvas.circle({x+35,cy},3.6f,white);
        canvas.text(d.name,box(x+54,cy-23,w-310,24),15,white,550);
        const bool stereo = d.supportsRoom();
        auto desc = (d.normal?L"Default   ·   ":L"")+format(d)+(stereo?L"":L"   ·   EQ only");
        if (i==audio.monitored) desc += L"   ·   Monitoring";
        canvas.text(desc,box(x+54,cy,w-310,22),12,muted);
        const bool detach = !selected && live::owned(d.guid);
        const auto action = box(end-132,cy-18,108,36);
        const bool hit = !audio.installing() && zone(action,C::Device,i);
        if (detach) {
            const auto remove = box(end-239,cy-18,100,36);
            if (!audio.installing() && zone(remove,C::Detach,i)) canvas.fill(remove,raised,6);
            canvas.text(L"Detach",remove,13,soft,450,1);
        } else canvas.text(d.attached?L"APO ready":d.effectsOff?L"Effects off":L"Not attached",box(end-246,cy-18,105,36),13,muted,450,1);
        canvas.fill(action,selected?white:hit?faint:raised,7);
        canvas.text(selected ? (hit?L"Deselect":L"Selected") : d.attached ? L"Select" : d.effectsOff ? L"Enable FX…" : L"Set up…",action,14,selected?background:white,600,1);
    }
    if (total>shown) canvas.fill(box(end-9,y+74+61.f*shown*scroll/total,3,61.f*shown*shown/total),muted,2);
    canvas.line({x+23,y+h-88},{end-23,y+h-88},border);
    canvas.text(audio.failure.empty()?L"Setup needs administrator approval and restarts Windows Audio.":audio.failure,
                box(x+24,y+h-83,w-48,30),13,soft);
    if (!audio.selected.empty() || !audio.failure.empty()) button(box(x+16,y+h-47,216,34),C::Restore,L"Restore previous APO config");
    if (total>shown) canvas.text(L"Scroll for more outputs",box(x+w/2-82,y+h-46,164,32),12,muted,450,1);
    button(box(end-108,y+h-47,88,34),C::Dismiss,L"Done");
}

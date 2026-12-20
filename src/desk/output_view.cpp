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
    const float divider = width*.31f, x = divider+std::clamp(width*.20f,200.f,290.f);
    const bool devicesOpen=menu==C::Outputs || menu==C::Inputs;
    zone(box(17,y-31,divider-25,62),C::Outputs);
    if (const float amount=devicesOpen ? 1.f : highlight({C::Outputs}))
        canvas.fill(box(17,y-30,divider-25,60),panel,8,amount);
    for (int i=0;i<3;++i) {
        const float h = i==0 ? 11 : i==1 ? 22 : 16;
        canvas.fill(box(31+i*6.f,y-h/2,3.6f,h),soft,2);
    }
    canvas.text(d ? d->name : L"Playback outputs",box(65,y-23,divider-114,24),15,white,550);
    canvas.text(d ? (d->normal?L"Default   ·   ":L"")+format(*d) : L"No active Windows output",box(65,y+1,divider-104,24),13,muted);
    chevron({divider-28,y},outputArrow,devicesOpen);
    canvas.line({divider,y-19},{divider,y+19},border);
    const bool saved = !headphoneName.empty();
    const auto shortcut=box(divider+7,y-30,x-divider-14,60);
    const auto selector=saved ? C::SavedPhones : C::CorrectionLink;
    zone(shortcut,selector);
    const float over=menu==C::SavedPhones ? 1.f : highlight({selector});
    if (over) canvas.fill(shortcut,panel,8,over);
    if (saved) chevron({x-28,y},correctionArrow,menu==C::SavedPhones);
    const bool applied=!headphoneId.empty();
    const auto ink=applied && !bypass ? accent : soft;
    const float cx=divider+30;
    canvas.ring({cx,y-1},9,ink,1.8f);
    canvas.fill(box(cx-11,y-1,22,12),background);
    if (over) canvas.fill(box(cx-11,y-1,22,12),panel,0,over);
    for (float s : {-1.f,1.f}) canvas.fill(box(cx+s*8-2.5f,y-1,5,10),ink,2);
    const float textWidth=x-divider-(saved ? 94 : 62);
    canvas.text(saved ? headphoneName : L"Headphones",box(divider+50,y-23,textWidth,24),15,white,550);
    canvas.text(!saved ? L"Set up correction  →" : !applied ? L"Last used  ·  Off" : bypass ? L"Correction  ·  Bypassed" : L"Headphone correction",
                box(divider+50,y+1,textWidth,24),13,saved ? muted : accent);
    canvas.line({x,y-19},{x,y+19},border);
    const float end = width-141;
    const auto count = std::count_if(audio.devices.begin(),audio.devices.end(),[&](const Endpoint& e){return audio.chosen(e) && e.attached;});
    const bool stereo = std::any_of(audio.devices.begin(),audio.devices.end(),[&](const Endpoint& e){
        return audio.chosen(e) && e.attached && e.supportsRoom();
    });
    if (!audio.monitorInput.source().empty()) {
        canvas.circle({x+21,y-11},4,accent);
        canvas.text(L"Listening to input",box(x+34,y-23,end-x-147,24),14,white,550);
        canvas.text(L"Input gain  ·  "+reading(C::InputGain),box(x+18,y+1,end-x-130,24),13,muted);
        action(box(end-107,y-17,98,34),C::Listen,-1,L"Stop input");
    } else if (audio.noSync) {
        canvas.text(L"Preview mode",box(x+22,y-23,end-x-28,24),14,white,550);
        canvas.text(L"Live routing and audio setup are disabled",box(x+22,y+1,end-x-28,24),13,muted);
    } else if (audio.needsRoomUpdate && !audio.installing() && (roomView || room.enabled)) {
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
    const bool recording = menu==C::Inputs;
    const int total = int(recording ? audio.inputs.size() : audio.devices.size());
    const bool listening = !audio.monitorInput.source().empty();
    const bool ready = !bypass && audio.canListen();
    const float gainRow = recording ? 50.f : 0.f;
    const int shown = std::min(std::max(1,total),std::max(1,int((height-265-gainRow)/61)));
    scroll = std::min(scroll,std::max(0,total-shown));
    const float w = std::min(730.f,width-52), x = (width-w)/2, h = shown*61+162+gainRow, y = height-79-h, end=x+w;
    canvas.fill(box(x,y,w,h),panel,12);
    canvas.outline(box(x,y,w,h),border,12);
    tab(box(x+12,y+4,100,37),{C::Outputs},L"Playback",!recording,y+40,deviceTabs);
    tab(box(x+112,y+4,92,37),{C::Inputs},L"Inputs",recording,y+40,deviceTabs);
    if (listening) canvas.circle({x+196,y+23},3,accent);
    if (recording) {
        const auto guide=ready ? L"Listen through  ·  "+audio.current()->name :
            audio.noSync ? L"Listening is disabled in preview mode." : bypass ? L"Turn EQ on to listen through the filter." :
            L"Select a playback output and monitor it to enable filtered listening.";
        canvas.text(guide,box(x+24,y+46,w-48,21),13,soft);
    } else canvas.text(L"Click a device to monitor it and suggest headphone matches. Select to route EQ.",
                       box(x+24,y+46,w-48,21),13,soft);
    if (!recording && audio.needsRoomUpdate && !audio.noSync) button(box(end-248,y+16,132,34),C::UpdateRoomDriver,L"Update audio…",!audio.installing());
    button(box(end-106,y+16,90,34),recording ? C::Inputs : C::Refresh,L"Refresh");
    if (!total) canvas.text(recording ? L"No active recording devices." : L"No active playback devices. Connect an output and refresh.",box(x+24,y+74,w-48,61),14,muted);
    for (int i=scroll;i<std::min(total,scroll+shown);++i) {
        if (recording) {
            const auto& d = audio.inputs[i];
            const bool owned=live::owned(d.guid), active=audio.monitorInput.source()==d.id;
            const float cy = y+104+(i-scroll)*61;
            canvas.line({x+23,cy-30.5f},{end-23,cy-30.5f},border);
            canvas.text(d.name,box(x+24,cy-23,w-280,24),15,active ? accent : white,550);
            canvas.text(active ? L"Listening   ·   "+reading(C::InputGain) : owned ? L"Desk attachment" : d.attached ? L"Externally managed" :
                        d.normal ? L"Default input" : L"Recording device",box(x+24,cy,w-280,22),12,muted);
            action(box(end-246,cy-18,104,36),C::CaptureDevice,i,owned ? L"Detach…" : L"Set up…",
                   !listening && !audio.noSync && !audio.installing() && (owned || !d.attached));
            action(box(end-132,cy-18,108,36),C::Listen,i,active ? L"Stop" : L"Listen",active || (!listening && ready),active);
            continue;
        }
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
        if (audio.noSync) {
            canvas.text(L"Monitor only",box(end-200,cy-18,163,36),13,muted,450,2);
            continue;
        }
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
    if (recording) {
        const float cy=y+h-113;
        canvas.line({x+23,cy-25},{end-23,cy-25},border);
        canvas.text(L"Input gain",box(x+24,cy-18,96,36),14,white,550);
        track(x+124,cy,w-330,C::InputGain,true,range(C::InputGain).fraction(0));
        canvas.text(reading(C::InputGain),box(end-198,cy-18,88,36),14,accent,600,2);
        button(box(end-94,cy-16,74,32),C::ResetInputGain,L"Reset");
    }
    canvas.line({x+23,y+h-88},{end-23,y+h-88},border);
    canvas.text(recording ? L"Use headphones to avoid feedback. Listen needs no input setup. Set up… restarts Windows Audio." :
                audio.failure.empty()?L"Setup needs administrator approval and restarts Windows Audio.":audio.failure,
                box(x+24,y+h-83,w-48,30),13,soft);
    if (!recording && !audio.noSync && (!audio.selected.empty() || !audio.failure.empty())) button(box(x+16,y+h-47,216,34),C::Restore,L"Restore previous APO config");
    if (total>shown) canvas.text(L"Scroll for more devices",box(x+w/2-82,y+h-46,164,32),12,muted,450,1);
    button(box(end-108,y+h-47,88,34),C::Dismiss,L"Done");
}

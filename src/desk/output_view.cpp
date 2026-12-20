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

void Desk::outputBar(Rect bounds)
{
    const float y = bounds.top+39;
    canvas.line({0,bounds.top},{width,bounds.top},border);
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
    const bool applied=!headphoneId.empty() && correctionEnabled();
    const auto ink=applied && !bypass ? accent : soft;
    const float cx=divider+30;
    canvas.ring({cx,y-1},9,ink,1.8f);
    canvas.fill(box(cx-11,y-1,22,12),background);
    if (over) canvas.fill(box(cx-11,y-1,22,12),panel,0,over);
    for (float s : {-1.f,1.f}) canvas.fill(box(cx+s*8-2.5f,y-1,5,10),ink,2);
    const float textWidth=x-divider-(saved ? 94 : 62);
    canvas.text(saved ? headphoneName : L"Headphones",box(divider+50,y-23,textWidth,24),15,white,550);
    canvas.text(!saved ? L"Set up correction  →" : !correctionEnabled() ? L"Off in Mixer" :
                !applied ? L"Last used  ·  Off" : bypass ? L"Correction  ·  Bypassed" : L"Headphone correction",
                box(divider+50,y+1,textWidth,24),13,saved ? muted : accent);
    canvas.line({x,y-19},{x,y+19},border);
    const float end = width-141;
    const bool listening = !audio.monitorInput.source().empty();
    const bool update = !listening && !audio.noSync && audio.needsRoomUpdate && !audio.installing() &&
                        (roomView || room.enabled || (routing && otherRoom.enabled));
    const float right = std::min(x+290,end-(listening ? 145 : update ? 146 : 0));
    profileSelector = box(x+7,y-30,right-x-14,60);
    const bool open = menu==C::ProfileMenu;
    zone(profileSelector,C::ProfileMenu);
    if (const float amount = open ? 1.f : highlight({C::ProfileMenu}))
        canvas.fill(profileSelector,panel,8,amount);
    const float px=x+29;
    for (int i=0;i<3;++i) {
        const float sy=y+(i-1)*7.f;
        canvas.line({px-9,sy},{px+9,sy},soft,1.5f);
        canvas.circle({px+(i==1 ? 4.f : -4.f),sy},2.6f,soft);
    }
    const auto label = audio.noSync ? L"Profile  ·  Preview" : audio.installing() ? L"Setting up audio…" :
        !audio.failure.empty() ? L"Changes not applied" : update ? L"Driver update needed" :
        editingMedia && !routing ? L"Profile  ·  Not routed" :
        routing && routeIndex(editingMedia)<0 ? L"Output unavailable" : L"Audio profile";
    canvas.text(editingMedia ? L"Media" : L"Music",box(x+50,y-23,right-x-94,24),15,white,550);
    canvas.text(label,box(x+50,y+1,right-x-94,24),13,muted);
    chevron({right-28,y},profileArrow,open);
    if (listening) {
        canvas.text(L"Input  ·  "+reading(C::InputGain),box(end-145,y-27,138,22),13,accent,500,1);
        action(box(end-131,y-3,110,30),C::Listen,-1,L"Stop input");
    } else if (update) {
        const auto r = box(end-138,y-17,130,34);
        canvas.fill(r,zone(r,C::UpdateRoomDriver)?white:soft,7);
        canvas.text(L"Update audio…",r,14,background,600,1);
    }
    if (zone(box(end,y-27,118,54),C::Split)) canvas.fill(box(end,y-27,118,54),panel,6);
    canvas.text(split?L"L / R peaks":L"Peak",box(end+8,y-23,110,24),13,soft,500);
    canvas.text(audio.status,box(end+8,y+1,110,24),12,muted);
}

void Desk::profileMenu()
{
    const float x = profileSelector.left, y = profileSelector.top-128;
    const float w = std::max(240.f,ui::widthOf(profileSelector));
    card(box(x,y,w,120),10);
    for (int i=0;i<2;++i) {
        const bool selected = i==int(editingMedia);
        const auto& curve = selected ? eq : otherEq;
        const auto& space = selected ? room : otherRoom;
        const auto r = box(x+6,y+6+i*54.f,w-12,54);
        row(r,{C::SetProfile,i},selected,6);
        canvas.text(i ? L"Media" : L"Music",box(x+18,r.top+4,w-58,23),15,selected ? accent : white,550);
        canvas.text(space.enabled ? curve.name+L"  ·  "+space.name : curve.name,
                    box(x+18,r.top+26,w-58,22),13,muted);
        if (selected) ui::draw::icon(canvas,ui::Icon::Check,{x+w-25,r.top+27},accent);
    }
}

void Desk::outputMenu()
{
    const bool recording = menu==C::Inputs;
    const int total = int(recording ? audio.inputs.size() : audio.devices.size());
    const bool listening = !audio.monitorInput.source().empty();
    const bool ready = !bypass && audio.canListen();
    const float gainRow = recording ? 50.f : 0.f;
    const int shown = std::min(std::max(1,total),std::max(1,int((height-265-gainRow)/61)));
    scroll = std::min(scroll,std::max(0,total-shown));
    const float w = std::min(730.f,width-52), x = (width-w)/2, h = shown*61+162+gainRow, y = height-79-h, end=x+w;
    card(box(x,y,w,h),12);
    tab(box(x+12,y+4,100,37),{C::Outputs},L"Playback",!recording,y+40,deviceTabs);
    tab(box(x+112,y+4,92,37),{C::Inputs},L"Inputs",recording,y+40,deviceTabs);
    if (listening) canvas.circle({x+196,y+23},3,accent);
    if (recording) {
        const auto guide=ready ? L"Listen through  ·  "+audio.current()->name :
            audio.noSync ? L"Listening is disabled in preview mode." : bypass ? L"Turn EQ on to listen through the filter." :
            L"Select a playback output and monitor it to enable filtered listening.";
        canvas.text(guide,box(x+24,y+46,w-48,21),13,soft);
    } else canvas.text(routing ? L"Choose a device to monitor. Manage Music and Media outputs in Mixer." :
                       L"Click a device to monitor it and suggest headphone matches. Select to route EQ.",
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
        row(monitor,{C::Monitor,i},false,7);
        canvas.ring({x+35,cy},7,i==audio.monitored?white:muted,1.3f);
        if (i==audio.monitored) canvas.circle({x+35,cy},3.6f,white);
        canvas.text(d.name,box(x+54,cy-23,w-310,24),15,white,550);
        const bool stereo = d.supportsRoom();
        auto desc = (d.normal?L"Default   ·   ":L"")+format(d)+(stereo?L"":L"   ·   EQ only");
        if (i==audio.monitored) desc += L"   ·   Monitoring";
        canvas.text(desc,box(x+54,cy,w-310,22),12,muted);
        if (audio.noSync || routing) {
            const auto label = routing && d.guid==mediaGuid ? L"Media" : routing && d.guid==musicGuid ? L"Music" : L"Monitor only";
            canvas.text(label,box(end-200,cy-18,163,36),13,muted,450,2);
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

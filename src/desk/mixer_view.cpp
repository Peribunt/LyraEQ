// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include <shellapi.h>

using C = Control;
using namespace view;

namespace {
constexpr float appHeight = 98;

Rect column(float width,float height,bool media)
{
    return ui::cell({28,132,width-28,height-86},media ? 1 : 0,2,1,36);
}

}

void Desk::mixerPanel()
{
    const bool active = routingActive();
    const bool busy = routingAfterInstall || (routePhase!=RoutePhase::Off && !active);
    const bool canRoute = !audio.noSync && !busy && !audio.installing();
    const bool enabled = mixerEnabled();
    const Color title = enabled ? white : faint;
    const Color secondary = enabled ? muted : faint;
    const bool hot = canRoute && zone(box(25,75,177,42),C::Routing);
    canvas.text(L"App routing",box(28,75,124,42),19,hot ? accent : audio.noSync ? faint : white,600);
    ui::draw::toggle(canvas,*this,{156,85},motion.sample(routingKnob,(enabled || busy) ? 1.f : 0.f),hot);
    const std::wstring_view status = audio.noSync ? L"Preview only  ·  App moves won’t change Windows audio." :
        routePhase==RoutePhase::Installing ? L"Installing VB-CABLE…" :
        routingAfterInstall ? L"Waiting for Windows to enable VB-CABLE…" :
        routePhase==RoutePhase::Starting ? L"Starting Lyra Music…" :
        busy ? L"Setting up Lyra Music and Lyra Media…" :
        active && bypass ? L"Routing on  ·  Processing bypassed" :
        active && room.enabled && room.bypassEq ? L"Room EQ bypassed  ·  Original channels keep EQ" :
        active && !audio.connected ? L"Applying shared EQ…" :
        L"Shared EQ and headphone correction  ·  Room for Music only";
    const std::wstring_view hint = audio.noSync ? L"" : busy ? L"Approve the Windows setup prompt if shown." :
        active ? L"Use Default in each app. Reopen apps that haven’t switched." :
        L"Lower your volume first. Turning routing off restores app outputs.";
    const float rightEdge = width-198;
    canvas.text(status,box(219,73,rightEdge-219,24),14,soft,500);
    canvas.text(hint,box(219,97,rightEdge-219,22),13,muted);
    action(box(width-186,79,158,36),C::WindowsMixer,0,L"Windows mixer  ↗");
    canvas.line({28,128},{width-28,128},border);
    canvas.line({width/2,144},{width/2,height-90},border);

    const int musicCount = int(std::count_if(mixer.apps.begin(),mixer.apps.end(),[](const MixerApp& app) {
        return app.profile==Profile::Music;
    }));
    const bool arrange = canArrangeApps();
    const bool dragging = arrange && pressed.id==C::AppRoute && changed && size_t(pressed.index)<mixer.apps.size();
    Rect lifted{};
    auto appCard = [&](Rect r,int index,bool floating) {
        const auto& app = mixer.apps[index];
        const Hit route{C::AppRoute,index}, volume{C::AppVolume,index};
        const bool movable = arrange && app.routable;
        const bool live = enabled && app.adjustable;
        if (!dragging && movable) zone(r,route.id,index);
        const bool highlighted = floating || (!dragging && hover.index==index &&
            (hover.id==C::AppRoute || hover.id==C::AppVolume || hover.id==C::AppMute || hover.id==C::AppAuto));
        const auto ink = arrange ? muted : faint;
        const float x = r.left, y = r.top, edge = r.right-12;
        if (floating) canvas.fill({x-3,y+3,r.right+3,r.bottom+8},0,12,.25f);
        if (highlighted) canvas.fill(r,raised,9);
        const float grip = movable ? 22.f : 0.f;
        if (highlighted && movable) for (int i=0;i<6;++i)
            canvas.circle({edge-8+5*(i%2),y+18+5*(i/2)},1.4f,white);
        canvas.circle({x+16,y+19},3,arrange && app.active ? accent : faint);
        const auto nameEnd = edge-grip-(app.manual ? 112 : 0);
        canvas.text(app.name,{x+28,y+6,nameEnd,y+31},15,arrange ? white : faint,550);
        canvas.text(app.manual ? L"Manual" : L"Auto",box(x+28,y+29,54,20),12,arrange && app.manual ? accent : ink,500);
        canvas.text(!app.status.empty() ? app.status.c_str() : !app.routable ? L"Windows managed" : app.active ? L"Playing" : L"Idle",
                    {x+84,y+29,edge-grip,y+49},12,ink);
        // Register controls above the card. The floating copy is paint-only.
        auto control = [&](Rect bounds,Hit hit,const wchar_t* text,ui::ButtonStyle style,bool available,bool selected=false) {
            if (floating) ui::draw::button(canvas,*this,bounds,text,{available,selected},style);
            else Host::button(bounds,hit,text,style,available,selected);
        };
        if (app.manual) control(box(edge-grip-110,y+5,108,30),{C::AppAuto,index},L"Reset to auto",ui::ButtonStyle::Quiet,movable);
        const Rect track{x+20,y+51,edge-144,y+83};
        if (live && !floating) zone({track.left-8,track.top,track.right+8,track.bottom},volume.id,index);
        ui::draw::slider(canvas,*this,track,app.volume,0,live,pressed==volume ? 1.f : highlight(volume),0);
        canvas.text(number(L"%.0f%%",100.*app.volume),box(edge-137,y+51,52,32),14,!live ? faint : app.muted ? muted : soft,500,2);
        control(box(edge-74,y+52,74,30),{C::AppMute,index},app.muted ? L"Unmute" : L"Mute",ui::ButtonStyle::Outline,live,app.muted && live);
    };
    for (int side=0;side<2;++side) {
        const bool right = side==1;
        const Profile profile = right ? Profile::Media : Profile::Music;
        const auto area = column(width,height,right);
        const float x = area.left, end = area.right, w = ui::widthOf(area);
        canvas.text(right ? L"Lyra Media" : L"Lyra Music",box(x,136,118,38),20,title,600);
        const auto link = box(x+120,136,128,38);
        const bool edit = enabled && zone(link,right ? C::EqView : C::RoomView,1);
        canvas.text(right ? L"Edit shared EQ  →" : L"Edit Room  →",link,13,edit ? accent : secondary,500);

        const int count = right ? int(mixer.apps.size())-musicCount : musicCount;
        const Rect viewport{x,176,end,area.bottom};
        if (!count) {
            canvas.text(right ? L"Play audio in a browser, game or other app." : L"Start a music player or move an app here.",
                        box(x,viewport.top+14,w,46),14,secondary,450,1);
        }
        // The two lists share session indices. Walk the catalog once per column,
        // without building a second collection of rows on every paint.
        int index = -1, ordinal = -1;
        float offset = float(mixerScroll[side]);
        list(viewport,count,appHeight,offset,[&](Rect r,int rowIndex) {
            while (ordinal<rowIndex) {
                if (mixer.apps[++index].profile==profile) ++ordinal;
            }
            const Rect bounds{r.left+1,r.top+3,r.right-8,r.bottom-5};
            if (dragging && index==pressed.index) {
                const float w = ui::widthOf(bounds), h = ui::heightOf(bounds);
                const float left = std::clamp(bounds.left+mouse.x-origin.x,8.f,width-w-8);
                const float top = std::clamp(bounds.top+mouse.y-origin.y,65.f,height-h-80);
                lifted = box(left,top,w,h);
            } else appCard(bounds,index,false);
        });
        mixerScroll[side] = int(std::ceil(offset));
    }
    if (dragging && ui::widthOf(lifted)>0) appCard(lifted,pressed.index,true);
}

void Desk::mixerActivate(Hit hit)
{
    if (hit.id==C::AppRoute || hit.id==C::AppAuto) {
        if (!canArrangeApps()) return;
    } else if (hit.id!=C::Routing && hit.id!=C::WindowsMixer && !mixerEnabled()) return;
    const int i = hit.index;
    switch (hit.id) {
    case C::Routing:
        if (routingActive()) stopRouting(false);
        else if (audio.current()) startRouting(audio.current()->id);
        else notify(L"Connect a physical playback output first.");
        break;
    case C::AppRoute: case C::AppAuto: case C::AppMute:
        if (i<0 || i>=int(mixer.apps.size())) break;
        if (hit.id==C::AppMute) {
            if (mixer.apps[i].adjustable) mixer.mute(i);
        } else if (mixer.apps[i].routable) {
            if (hit.id==C::AppAuto) mixer.assign(i,std::nullopt);
            else mixer.assign(i,mixer.apps[i].profile==Profile::Music ? Profile::Media : Profile::Music);
        }
        break;
    case C::WindowsMixer:
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",L"ms-settings:apps-volume",nullptr,nullptr,SW_SHOWNORMAL))<=32)
            notify(L"Could not open the Windows volume mixer.");
        break;
    default: break;
    }
    refresh();
}

void Desk::mixerDown()
{
    if (pressed.id==C::AppVolume) {
        mixerDragTrack = findRegion(pressed)->rect;
        mixerDragTrack.left += 8;
        mixerDragTrack.right -= 8;
        mixerMove(mouse);
    }
    refresh();
}

void Desk::mixerMove(Point p)
{
    mouse = p;
    if (pressed.id==C::AppVolume) {
        if (!mixerEnabled()) return;
        const int i = pressed.index;
        if (size_t(i)>=mixer.apps.size() || !mixer.apps[i].adjustable) return;
        const float value = std::clamp((p.x-mixerDragTrack.left)/ui::widthOf(mixerDragTrack),0.f,1.f);
        if (value!=mixer.apps[i].volume) mixer.volume(i,value);
    } else if (!changed) {
        if (!canArrangeApps() || !dragged(5)) return;
        changed = true;
    }
    refresh();
}

void Desk::mixerUp()
{
    const Hit target = pressed;
    releasePointer();
    if (changed && target.id==C::AppRoute && size_t(target.index)<mixer.apps.size()) {
        const bool toMedia = mixer.apps[target.index].profile==Profile::Music;
        if (ui::contains(column(width,height,toMedia),mouse)) mixerActivate(target);
    }
    changed = false;
    hover = hitAt(mouse);
    refresh();
}

void Desk::mixerWheel(float delta)
{
    if (pressed || !delta) return;
    int& offset = mixerScroll[mouse.x>=width/2];
    offset = std::max(0,offset-int(std::round(delta*appHeight)));
    hover = {};
    refresh();
}

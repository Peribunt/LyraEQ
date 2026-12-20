// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include <shellapi.h>

using C = Control;
using namespace view;

namespace {
constexpr float appHeight = 86, deviceHeight = 51;

Rect column(float width,float height,bool media)
{
    return ui::cell({28,132,width-28,height-120},media ? 1 : 0,2,1,36);
}

const Endpoint* output(const Audio& audio,const std::wstring& guid)
{
    if (!guid.empty()) for (const auto& d : audio.devices) if (d.guid==guid) return &d;
    return nullptr;
}

bool ready(const Endpoint* device)
{
    return device && device->attached;
}
}

void Desk::mixerPanel()
{
    const auto* music = output(audio,musicGuid);
    const auto* media = output(audio,mediaGuid);
    const bool paired = ready(music) && ready(media) && music->id!=media->id;
    const bool canRoute = !audio.noSync && (routing || (paired && !audio.installing()));
    const bool hot = canRoute && zone(box(25,75,177,42),C::Routing);
    canvas.text(L"App routing",box(28,75,124,42),19,hot ? accent : white,600);
    ui::draw::toggle(canvas,*this,{156,85},motion.sample(routingKnob,routing ? 1.f : 0.f),hot);
    canvas.text(audio.noSync ? L"Preview only  ·  Windows routing and volume controls are disabled." :
                !paired ? (routing ? L"Routing paused  ·  Reconnect both outputs or choose replacements." :
                                    L"Set up two different playback outputs below to enable routing.") :
                routing ? L"Windows routes apps by profile. Some apps need to restart to switch outputs." :
                          L"Routing off  ·  Turn on to use both profiles. Volume changes are live.",
                box(219,73,width-417,24),14,soft,500);
    canvas.text(L"One headset? Use two existing virtual cables and forward both to your headset.",
                box(219,97,width-417,22),13,muted);
    action(box(width-186,79,158,36),C::WindowsMixer,0,L"Windows mixer  ↗",!audio.noSync);
    canvas.line({28,128},{width-28,128},border);
    canvas.line({width/2,144},{width/2,height-122},border);

    const int musicCount = int(std::count_if(mixer.apps.begin(),mixer.apps.end(),[](const MixerApp& app) {
        return app.profile==Profile::Music;
    }));
    const bool dragging = pressed.id==C::AppRoute && changed && pressed.index>=0 && pressed.index<int(mixer.apps.size());
    for (int side=0;side<2;++side) {
        const bool right = side==1;
        const Profile profile = right ? Profile::Media : Profile::Music;
        const auto area = column(width,height,right);
        const float x = area.left, end = area.right, w = ui::widthOf(area);
        const auto* device = right ? media : music;
        const auto& guid = right ? mediaGuid : musicGuid;
        const C selector = right ? C::RouteMedia : C::RouteMusic;
        const bool edit = zone(box(x,136,136,38),C::EditProfile,side);
        canvas.text(right ? L"Media" : L"Music",box(x,136,67,38),20,edit ? accent : white,600);
        canvas.text(L"Edit EQ  →",box(x+67,137,69,38),13,edit ? white : muted,500);
        check(box(end-312,138,181,34),{C::ProfileCorrection,side},L"Headphone correction",right ? mediaCorrection : musicCorrection);
        check(box(end-129,138,129,34),{C::ProfileTracking,side},L"Head tracking",right ? mediaTracking : musicTracking);
        combo(box(x,179,w,36),{selector},device ? device->name.c_str() : guid.empty() ? L"Choose output" : L"Output disconnected  ·  Choose another",
              menu==selector,!audio.installing());
        const auto hint = !device && !guid.empty() ? L"Reconnect this output and refresh in Outputs." :
                          device && !ready(device) ? L"Set up via Outputs to enable audio effects." :
                          right && (!device || !device->normal) ? L"Recommended: use the Windows default for Media." :
                          !device ? L"Choose a separate output for music players." :
                          device->normal ? L"Windows default" : L"Music output";
        canvas.text(hint,box(x+2,216,w-4,28),13,muted);

        const int count = right ? int(mixer.apps.size())-musicCount : musicCount;
        const Rect viewport{x,247,end,area.bottom};
        if (!count) {
            canvas.line({x,247},{end,247},border);
            canvas.text(right ? L"Play audio in a browser, game or other app." : L"Start a music player or move an app here.",
                        box(x,264,w,46),14,muted,450,1);
        }
        // The two lists share session indices. Walk the catalog once per column,
        // without building a second collection of rows on every paint.
        int index = -1, ordinal = -1;
        float offset = float(mixerScroll[side]);
        list(viewport,count,appHeight,offset,[&](Rect r,int rowIndex) {
            while (ordinal<rowIndex) {
                if (mixer.apps[++index].profile==profile) ++ordinal;
            }
            const auto& app = mixer.apps[index];
            const float y = r.top, edge = end-10;
            const Hit route{C::AppRoute,index}, volume{C::AppVolume,index};
            canvas.line({x,y},{end,y},border);
            if (app.routable) {
                zone(box(x,y+2,w-222,46),route.id,index);
                if (const float over = highlight(route)) canvas.fill(box(x,y+4,w-222,42),panel,6,over);
            }
            canvas.circle({x+10,y+18},3,app.active ? accent : faint);
            canvas.text(app.name,box(x+22,y+4,w-244,26),15,white,550);
            canvas.text(app.manual ? L"Manual" : L"Auto",box(x+22,y+28,54,20),12,app.manual ? accent : muted,500);
            canvas.text(!app.status.empty() ? app.status.c_str() : !app.routable ? L"Windows managed" : app.active ? L"Playing" : L"Idle",
                        box(x+78,y+28,w-300,20),12,muted);
            if (app.manual) Host::button(box(edge-207,y+10,107,32),{C::AppAuto,index},L"Reset to auto",ui::ButtonStyle::Quiet,app.routable);
            Host::button(box(edge-95,y+10,95,32),route,right ? L"←  Music" : L"Media  →",ui::ButtonStyle::Outline,app.routable);

            const Rect track{x+11,y+49,edge-144,y+81};
            const bool live = app.adjustable && !audio.noSync;
            if (live) zone({track.left-8,track.top,track.right+8,track.bottom},volume.id,index);
            ui::draw::slider(canvas,*this,track,app.volume,0,live,pressed==volume ? 1.f : highlight(volume),0);
            canvas.text(number(L"%.0f%%",100.*app.volume),box(edge-137,y+49,52,32),14,app.muted ? muted : soft,500,2);
            action(box(edge-74,y+50,74,30),C::AppMute,index,app.muted ? L"Unmute" : L"Mute",live,app.muted && live);
        });
        mixerScroll[side] = int(std::ceil(offset));
        if (dragging && mixer.apps[pressed.index].profile!=profile) {
            const bool over = ui::contains(area,mouse);
            canvas.outline(area,over ? accent : faint,8,over ? 2.f : 1.f);
        }
    }
    if (dragging) {
        const auto label = box(std::clamp(mouse.x-90,28.f,width-208),std::clamp(mouse.y-42,65.f,height-116),180,34);
        tooltip(label,mixer.apps[pressed.index].name);
    }
    canvas.text(L"Known music players go to Music. All other apps go to Media. Drag an app or click its arrow to override.",
                box(28,height-118,width-56,38),13,soft);
}

void Desk::mixerMenu()
{
    const bool right = menu==C::RouteMedia;
    const auto area = column(width,height,right);
    const auto& current = right ? mediaGuid : musicGuid;
    const auto& other = right ? musicGuid : mediaGuid;
    const bool canSwap = ready(output(audio,current));
    const int count = int(audio.devices.size());
    const float h = std::min(std::max(count,1)*deviceHeight,height-320);
    const Rect items{area.left+6,226,area.right-6,226+h};
    card({area.left,220,area.right,items.bottom+6},8);
    if (!count) canvas.text(L"No playback outputs. Connect a device and refresh in Outputs.",items,13,soft,450,1);
    float offset = float(routeScroll);
    list(items,count,deviceHeight,offset,[&](Rect r,int index) {
        const auto& d = audio.devices[index];
        const bool swap = d.guid==other, selected = d.guid==current;
        const bool enabled = !d.guid.empty() && (!swap || canSwap) && (ready(&d) || !audio.noSync);
        // Popup activation dismisses the menu before dispatch. Keep its side in the low bit.
        if (enabled) row(r,{C::RouteDevice,index*2+int(right)},selected);
        const Color ink = !enabled ? muted : selected ? accent : white;
        canvas.text(d.name,box(r.left+11,r.top+3,ui::widthOf(r)-24,24),15,ink,550);
        const auto detail = swap && !canSwap ? (right ? L"In use by Music" : L"In use by Media") :
                            !ready(&d) ? L"Set up via Outputs" : swap ? L"Swap Music and Media outputs" :
                            d.normal ? L"Windows default  ·  Recommended for Media" : L"Playback output";
        canvas.text(detail,box(r.left+11,r.top+26,ui::widthOf(r)-24,21),13,muted);
    });
    routeScroll = int(std::ceil(offset));
}

void Desk::mixerActivate(Hit hit)
{
    const int i = hit.index;
    switch (hit.id) {
    case C::Routing:
        if (!audio.noSync) setRouting(!routing);
        break;
    case C::RouteMusic: case C::RouteMedia:
        menu = hit.id;
        routeScroll = 0;
        break;
    case C::RouteDevice:
        if (i>=0 && i/2<int(audio.devices.size())) setRoute(i%2 ? Profile::Media : Profile::Music,i/2);
        break;
    case C::ProfileCorrection: case C::ProfileTracking: {
        auto& enabled = hit.id==C::ProfileCorrection ? (i ? mediaCorrection : musicCorrection) : (i ? mediaTracking : musicTracking);
        enabled = !enabled;
        modified = true;
        apply();
        break;
    }
    case C::AppRoute: case C::AppAuto: case C::AppMute:
        if (i<0 || i>=int(mixer.apps.size())) break;
        if (hit.id==C::AppMute) {
            if (!audio.noSync && mixer.apps[i].adjustable) mixer.mute(i);
        } else if (mixer.apps[i].routable) {
            if (hit.id==C::AppAuto) mixer.assign(i,std::nullopt);
            else mixer.assign(i,mixer.apps[i].profile==Profile::Music ? Profile::Media : Profile::Music);
        }
        break;
    case C::WindowsMixer:
        if (!audio.noSync && reinterpret_cast<INT_PTR>(ShellExecuteW(window,L"open",L"ms-settings:apps-volume",nullptr,nullptr,SW_SHOWNORMAL))<=32)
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
        const int i = pressed.index;
        if (audio.noSync || size_t(i)>=mixer.apps.size() || !mixer.apps[i].adjustable) return;
        const float value = std::clamp((p.x-mixerDragTrack.left)/ui::widthOf(mixerDragTrack),0.f,1.f);
        if (value!=mixer.apps[i].volume) mixer.volume(i,value);
    } else if (!changed) {
        if (!dragged(5)) return;
        changed = true;
    }
    refresh();
}

void Desk::mixerUp()
{
    const Hit target = pressed;
    const auto clicked = releasePointer();
    if (target.id==C::AppRoute && target.index>=0 && target.index<int(mixer.apps.size())) {
        const bool toMedia = mixer.apps[target.index].profile==Profile::Music;
        if (changed ? ui::contains(column(width,height,toMedia),mouse) : bool(clicked)) mixerActivate(target);
    }
    changed = false;
    hover = hitAt(mouse);
    refresh();
}

void Desk::mixerWheel(float delta)
{
    if (pressed || !delta) return;
    const bool devices = menu==C::RouteMusic || menu==C::RouteMedia;
    int& offset = devices ? routeScroll : mixerScroll[mouse.x>=width/2];
    const float step = devices ? deviceHeight : appHeight;
    offset = std::max(0,offset-int(std::round(delta*step)));
    hover = {};
    refresh();
}

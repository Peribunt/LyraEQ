// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"

using namespace view;
using C = Control;

namespace {
void signalPath(ui::Canvas& canvas,Rect bounds,const Effects& effects,bool bypass,Color accent)
{
    const float left = bounds.left+28, right = bounds.right-28;
    const float mid = (bounds.top+bounds.bottom)*.5f;
    const float upper = mid-24, lower = mid+36;
    const bool swap = !bypass && effects.reverse!=ReverseChannels::Off;
    const bool blend = !bypass && effects.crossfeed!=CrossfeedFilter::Off && effects.crossfeedChannels<99.99f;
    const float slot = (right-left)/(1+int(swap)+int(blend));
    const Color ink = bypass ? muted : accent;
    float x = left;
    auto stage = [&](const wchar_t* name,bool cross,bool keep) {
        const float center = x+slot/2;
        canvas.text(name,box(x,upper-37,slot,24),13,soft,500,1);
        for (float y : {upper,lower}) {
            const float other = y==upper ? lower : upper;
            const float reach = std::min(50.f,slot*.36f);
            if (cross) canvas.line({center-reach,y},{center+reach,other},ink,1.8f,keep ? 1-effects.crossfeedChannels*.008f : 1.f);
            if (keep) canvas.line({x,y},{x+slot,y},ink,1.8f);
            else {
                canvas.line({x,y},{center-reach,y},ink,1.8f);
                canvas.line({center+reach,y},{x+slot,y},ink,1.8f);
            }
            if (!cross && !bypass) {
                for (int i=-1;i<=1;++i) {
                    const float at = center+i*8;
                    canvas.line({at,y-10},{at,y+10},ink,1.4f);
                    canvas.circle({at,y+(i ? 5.f : -6.f)},2.5f,ink);
                }
            }
        }
        x += slot;
    };
    for (const auto order : {EffectOrder::Before,EffectOrder::After}) {
        if (order==EffectOrder::After) stage(bypass ? L"Bypassed" : L"Equalizer",false,true);
        const auto reverse = order==EffectOrder::Before ? ReverseChannels::Before : ReverseChannels::After;
        if (swap && effects.reverse==reverse) stage(L"Swap",true,false);
        if (blend && effects.order==order) stage(effects.crossfeedChannels<=.01f ? L"Mono" : L"Crossfeed",true,true);
    }
    for (float y : {upper,lower}) {
        const auto label = y==upper ? L"L" : L"R";
        canvas.text(label,box(left-28,y-12,18,24),13,soft,550,1);
        canvas.text(label,box(right+10,y-12,18,24),13,soft,550,1);
        canvas.line({right-6,y-4},{right,y},ink,1.8f);
        canvas.line({right-6,y+4},{right,y},ink,1.8f);
    }
}
}

void Desk::effectsPanel()
{
    const SettingsLayout layout(width,height,62);
    const float left = layout.left, right = layout.right, mid = layout.middle;
    const float top = (layout.top+mid)*.5f, lower = (mid+layout.bottom)*.5f;
    const float gap = std::min(78.f,(mid-layout.top)*.225f);
    const float path = layout.split-42;
    const float slot = std::min(180.f,(path-left-36)/3);
    auto choice = [&](float y,C id,int index,std::wstring_view label,int selected) {
        check(box(left+index*slot,y-20,slot,40),{id,index},label,index==selected,true);
    };
    canvas.text(L"Crossfeed order",box(left,top-gap-39,path-left,32),19,white,550);
    choice(top-gap+21,C::EffectsOrder,0,L"Before EQ",int(effects.order));
    choice(top-gap+21,C::EffectsOrder,1,L"After EQ",int(effects.order));
    canvas.text(L"Reverse channels",box(left,top+gap-39,path-left,32),19,white,550);
    choice(top+gap+21,C::ReverseChannels,0,L"Off",int(effects.reverse));
    choice(top+gap+21,C::ReverseChannels,1,L"Before EQ",int(effects.reverse));
    choice(top+gap+21,C::ReverseChannels,2,L"After EQ",int(effects.reverse));
    canvas.text(L"Signal path",box(path,top-gap-39,162,32),19,white,550);
    canvas.text(bypass ? L"Bypassed" : effects.active() ? L"Effects on" : L"No active effects",
                box(path+162,top-gap-39,right-path-162,32),13,muted,450,2);
    signalPath(canvas,{path,top-gap+4,right,top+gap+56},effects,bypass,accent);

    canvas.line({left,mid},{right,mid},border);
    const float slider = left+(right-left)*.43f;
    const float row = std::min(51.f,(layout.bottom-mid)*.18f);
    const float title = lower-1.7f*row;
    canvas.text(L"Crossfeed filter",box(left,title-16,slider-left,32),19,white,550);
    constexpr const wchar_t* filters[] = {L"Off",L"Chu Moy",L"Jan Meier"};
    constexpr const wchar_t* details[] = {L"No channel blending",L"700 Hz   ·   −6 dB   ·   0.26 ms",L"650 Hz   ·   −9.5 dB   ·   0.32 ms"};
    for (int i=0;i<3;++i) {
        const float y = title+(i+1.15f)*row;
        const bool selected = i==int(effects.crossfeed);
        check(box(left,y-19,slider-left-32,38),{C::CrossfeedFilter,i},filters[i],selected,true);
        canvas.text(details[i],box(left+132,y-19,slider-left-160,38),13,selected?soft:muted);
    }
    const bool enabled = effects.crossfeed!=CrossfeedFilter::Off;
    canvas.text(L"Channel blend",box(slider,title-16,240,32),19,white,550);
    const Rect readout = box(right-96,title-16,96,32);
    if (enabled && zone(readout,C::Readout,int(C::Crossfeed))) canvas.fill(readout,raised,5);
    if (editing==Hit{C::Readout,int(C::Crossfeed)}) drawSize(readout);
    else canvas.text(enabled ? reading(C::Crossfeed) : L"Off",readout,18,enabled?accent:muted,550,2);
    const float trackY = lower+.45f*row;
    track(slider,trackY,right-slider,C::Crossfeed,enabled,0);
    canvas.text(L"Mono",box(slider,trackY+18,110,22),13,enabled?soft:muted,500);
    canvas.text(L"Stereo",box(right-110,trackY+18,110,22),13,enabled?soft:muted,500,2);
    canvas.text(L"Move toward mono to blend the left and right headphone channels.",
                box(slider,title+24,right-slider,24),13,muted);
}

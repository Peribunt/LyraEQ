// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"

using namespace view;
using C = Control;

void Desk::effectsPanel()
{
    const float left = 28, right = width-28, top = 74, bottom = height-90;
    canvas.text(L"Effects",box(left,top,220,34),19,white,550);
    canvas.text(L"Channel routing and headphone crossfeed",box(left+96,top+4,right-left-96,30),13,soft,450,2);
    const float gap = 18, total = right-left;
    const float leftWidth = std::min(std::max(340.f,total*.44f),total-gap-300.f);
    const Rect orderCard{left,top+48,left+leftWidth,bottom};
    const Rect crossfeedCard{orderCard.right+gap,top+48,right,bottom};
    card(orderCard);
    card(crossfeedCard);
    const float pad = 22;

    float y = orderCard.top+20;
    const float orderWidth = orderCard.right-orderCard.left-2*pad;
    canvas.text(L"Effect order",box(orderCard.left+pad,y,orderWidth,28),18,white,600);
    y += 34;
    canvas.text(L"Apply effects before or after the equalizer.",box(orderCard.left+pad,y,orderWidth,22),13,soft);
    y += 34;
    const float orderButton = (orderWidth-10)*.5f;
    action(box(orderCard.left+pad,y,orderButton,40),C::EffectsOrder,0,L"Before EQ",true,effects.order==EffectOrder::Before);
    action(box(orderCard.left+pad+orderButton+10,y,orderButton,40),C::EffectsOrder,1,L"After EQ",true,effects.order==EffectOrder::After);
    y += 58;
    canvas.text(L"Crossfeed follows this order. Reverse channels has its own placement.",
                box(orderCard.left+pad,y,orderWidth,36),12,muted);
    y += 58;
    canvas.line({orderCard.left+pad,y},{orderCard.right-pad,y},border);
    y += 24;
    canvas.text(L"Reverse channels",box(orderCard.left+pad,y,orderWidth,28),18,white,600);
    y += 34;
    canvas.text(L"Swap left and right channels before or after EQ.",box(orderCard.left+pad,y,orderWidth,22),13,soft);
    y += 34;
    const float reverseButton = (orderWidth-20)/3;
    constexpr const wchar_t* reverseLabels[] = {L"Off",L"Before EQ",L"After EQ"};
    for (int i=0;i<3;++i) {
        action(box(orderCard.left+pad+i*(reverseButton+10),y,reverseButton,40),C::ReverseChannels,i,reverseLabels[i],
               true,effects.reverse==ReverseChannels(i));
    }

    y = crossfeedCard.top+20;
    const float crossWidth = crossfeedCard.right-crossfeedCard.left-2*pad;
    canvas.text(L"Crossfeed",box(crossfeedCard.left+pad,y,crossWidth,28),18,white,600);
    y += 34;
    canvas.text(L"Blend each channel into the opposite ear for headphone listening.",
                box(crossfeedCard.left+pad,y,crossWidth,22),13,soft);
    y += 40;
    canvas.text(L"Crossfeed filter",box(crossfeedCard.left+pad,y,crossWidth,24),14,soft,500);
    y += 30;
    const float filterButton = (crossWidth-20)/3;
    constexpr const wchar_t* filterLabels[] = {L"Off",L"Chu Moy",L"Jan Meier"};
    for (int i=0;i<3;++i) {
        action(box(crossfeedCard.left+pad+i*(filterButton+10),y,filterButton,40),C::CrossfeedFilter,i,filterLabels[i],
               true,effects.crossfeed==CrossfeedFilter(i));
    }
    y += 58;
    const wchar_t* detail = effects.crossfeed==CrossfeedFilter::Off ? L"Off  ·  no crossfeed" :
        effects.crossfeed==CrossfeedFilter::ChuMoy ? L"Chu Moy  ·  700 Hz low-pass  ·  -6 dB feed  ·  0.26 ms delay" :
        L"Jan Meier  ·  650 Hz low-pass  ·  -9.5 dB feed  ·  0.32 ms delay";
    canvas.text(detail,box(crossfeedCard.left+pad,y,crossWidth,24),13,effects.crossfeed==CrossfeedFilter::Off?muted:soft);
    y += 46;
    canvas.line({crossfeedCard.left+pad,y},{crossfeedCard.right-pad,y},border);
    y += 24;
    const bool enabled = effects.crossfeed!=CrossfeedFilter::Off;
    canvas.text(L"Crossfeed channels",box(crossfeedCard.left+pad,y,crossWidth-112,28),15,white,550);
    const Rect readout = box(crossfeedCard.right-pad-96,y-2,96,30);
    if (enabled && zone(readout,C::Readout,int(C::Crossfeed))) canvas.fill(readout,raised,5);
    if (editing==Hit{C::Readout,int(C::Crossfeed)}) drawSize(readout);
    else canvas.text(enabled ? reading(C::Crossfeed) : L"Off",readout,14,enabled?white:muted,550,2);
    y += 42;
    track(crossfeedCard.left+pad,y,crossWidth,C::Crossfeed,enabled,0);
    y += 30;
    canvas.text(L"Mono",box(crossfeedCard.left+pad,y,110,22),12,enabled?soft:muted,500);
    canvas.text(L"Stereo",box(crossfeedCard.right-pad-110,y,110,22),12,enabled?soft:muted,500,2);
    y += 30;
    canvas.text(L"Mono sums both channels equally; Stereo leaves channels separate.",
                box(crossfeedCard.left+pad,y,crossWidth,24),12,muted);
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "view.h"
#include <cstdlib>

using namespace view;
using C = Control;
namespace {
constexpr C dimensions[] = {C::Width,C::Depth,C::Height};
C editedParameter(Hit hit)
{
    return hit.id==C::Dimension ? dimensions[hit.index] : static_cast<C>(hit.index);
}
}

static bool lengthField(C id)
{
    return (id>=C::Width && id<=C::Height) || id==C::PosX || id==C::PosY || id==C::Elevation || id==C::WooferElevation;
}

float Desk::display(C id,float v) const
{
    if (!imperial) return v;
    return lengthField(id) ? v/.3048f : id==C::Temperature ? v*1.8f+32 : v;
}

float Desk::physical(C id,float v) const
{
    if (!imperial) return v;
    return lengthField(id) ? v*.3048f : id==C::Temperature ? (v-32)/1.8f : v;
}

std::wstring Desk::reading(C id) const
{
    if (id==C::BassMono && value(id)<=0) return L"Off";
    if (id==C::Crossfeed) {
        const float channels = value(id);
        if (channels<=.5f) return L"Mono";
        if (channels>=99.5f) return L"Stereo";
        return number(L"%.0f%%",channels);
    }
    const auto format = imperial && lengthField(id) ? L"%.2f ft" :
        imperial && id==C::Temperature ? L"%.1f °F" : range(id).format;
    return number(format,display(id,value(id)));
}

void Desk::editSize(Hit hit)
{
    editing = hit;
    const C id = editedParameter(hit);
    const bool precise = id==C::Gain || id==C::Output;
    numeric.setText(number(precise ? L"%.3f" : L"%.2f",display(id,value(id))),true);
    numeric.setFilter([negative=range(id).low<0,precise](std::wstring_view before, std::wstring_view input, std::wstring_view after) {
        if (before.size()+input.size()+after.size()>8) return false;
        int length = 0, dot = -1;
        for (auto part : {before,input,after}) {
            for (wchar_t ch : part) {
                if (ch==L'.' && dot<0) dot = length;
                else if (ch==L'-') {
                    if (length || !negative) return false;
                } else if (ch<L'0' || ch>L'9') return false;
                ++length;
            }
        }
        return dot<0 || length-dot-1<=(precise ? 3 : 2);
    });
    SetFocus(window);
    refresh();
}

void Desk::finishSize(bool accept, bool keepInvalid)
{
    if (editing.id==C::None) return;
    const C id = editedParameter(editing);
    if (accept) {
        const auto bounds = range(id);
        const auto& digits = numeric.text();
        wchar_t* end;
        const float entered = physical(id,std::wcstof(digits.c_str(),&end));
        const float tolerance = imperial && lengthField(id) ? .00153f : 0;
        if (!digits.empty() && !*end && entered>=bounds.low-tolerance && entered<=bounds.high+tolerance) {
            if (std::abs(value(id)-entered)>.0001f) {
                remember();
                setValue(id,entered);
                if (id==C::Crossfeed) commitEffects();
                else commit(id>=C::Width);
                apply();
            }
        } else if (keepInvalid) {
            numeric.selectAll();
            notify(number(L"Enter a value from %.2f",display(id,bounds.low))+number(L" to %.2f",display(id,bounds.high)));
            return;
        }
    }
    editing = {};
    refresh();
}

void Desk::sizeKey(WPARAM key)
{
    if (key==VK_RETURN) { finishSize(true,true); return; }
    if (key==VK_ESCAPE) { toast.clear(); finishSize(false); return; }
    const auto result = numeric.key(window,key);
    if (result==ui::EditResult::Ignored) return;
    if (result==ui::EditResult::Changed && key=='V') toast.clear();
    if (result==ui::EditResult::ClipboardUnavailable) notify(L"Clipboard unavailable.");
    if (result==ui::EditResult::CopyFailed) notify(L"Could not copy to the clipboard.");
    refresh();
}

void Desk::sizeChar(wchar_t ch)
{
    if (!numeric.character(ch==L',' ? L'.' : ch)) return;
    toast.clear();
    refresh();
}

void Desk::drawSize(Rect r)
{
    canvas.fill(r,raised,5);
    canvas.outline(r,soft,5);
    const auto id = editedParameter(editing);
    const bool metres = lengthField(id);
    const auto& digits = numeric.text();
    const size_t first = numeric.selectionStart(), end = numeric.selectionEnd();
    const float mid = (r.top+r.bottom)*.5f, x = (r.left+r.right-8*digits.size()-(metres?14:0))*.5f;
    if (numeric.hasSelection()) canvas.fill(box(x+8*first-2,mid-10,8*(end-first)+4,20),soft,3);
    for (size_t i=0; i<digits.size(); ++i)
        canvas.text(std::wstring_view(&digits[i],1),box(x+8*i-2,mid-12,12,24),14,i>=first && i<end ? background : white,550,1);
    if (!numeric.hasSelection()) canvas.fill(box(x+8*numeric.caret()-1,mid-9,1,18),white);
    if (metres) canvas.text(imperial?L"ft":L"m",box(x+8*digits.size()+4,mid-12,14,24),13,soft);
}

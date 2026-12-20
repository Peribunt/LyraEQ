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
    return (id>=C::Width && id<=C::Height) || id==C::PosX || id==C::PosY || id==C::Elevation;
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
    const auto format = imperial && lengthField(id) ? L"%.2f ft" :
        imperial && id==C::Temperature ? L"%.1f °F" : range(id).format;
    return number(format,display(id,value(id)));
}

void Desk::editSize(Hit hit)
{
    editing = hit;
    const C id = editedParameter(hit);
    digits = number(id==C::Gain || id==C::Output ? L"%.3f" : L"%.2f",display(id,value(id)));
    caret = digits.size();
    selectAll = true;
    SetFocus(window);
    refresh();
}

void Desk::finishSize(bool accept, bool keepInvalid)
{
    if (editing.id==C::None) return;
    const C id = editedParameter(editing);
    if (accept) {
        const auto bounds = range(id);
        wchar_t* end;
        const float entered = physical(id,std::wcstof(digits.c_str(),&end));
        const float tolerance = imperial && lengthField(id) ? .00153f : 0;
        if (!digits.empty() && !*end && entered>=bounds.low-tolerance && entered<=bounds.high+tolerance) {
            if (std::abs(value(id)-entered)>.0001f) {
                remember();
                setValue(id,entered);
                commit(id>=C::Width);
                apply();
            }
        } else if (keepInvalid) {
            selectAll = true;
            notify(number(L"Enter a value from %.2f",display(id,bounds.low))+number(L" to %.2f",display(id,bounds.high)));
            return;
        }
    }
    editing = {};
    refresh();
}

void Desk::sizeKey(WPARAM key)
{
    switch (key) {
    case VK_RETURN: finishSize(true,true); return;
    case VK_ESCAPE: toast.clear(); finishSize(false); return;
    case VK_HOME: caret = 0; break;
    case VK_END: caret = digits.size(); break;
    case VK_LEFT: caret = selectAll || !caret ? 0 : caret-1; break;
    case VK_RIGHT: caret = selectAll ? digits.size() : std::min(caret+1,digits.size()); break;
    case VK_DELETE: case VK_BACK:
        if (selectAll) { digits.clear(); caret = 0; }
        else if (key==VK_BACK && caret) digits.erase(--caret,1);
        else if (key==VK_DELETE) digits.erase(caret,1);
        break;
    case 'A':
        if (GetKeyState(VK_CONTROL)<0) { selectAll = true; refresh(); }
        return;
    default: return;
    }
    selectAll = false;
    refresh();
}

void Desk::sizeChar(wchar_t ch)
{
    if (ch==L',') ch=L'.';
    if (ch!=L'.' && ch!=L'-' && (ch<L'0' || ch>L'9')) return;
    if (ch==L'-' && (range(editedParameter(editing)).low>=0 || (!selectAll && (caret || digits.find(L'-')!=std::wstring::npos)))) return;
    if (selectAll) { digits.clear(); caret=0; selectAll=false; }
    const auto dot = digits.find(L'.');
    const auto id = editedParameter(editing);
    const size_t decimals = id==C::Gain || id==C::Output ? 3 : 2;
    if (ch==L'.' && (dot!=std::wstring::npos || digits.size()-caret>decimals)) return;
    if (digits.size()>=8 || (dot!=std::wstring::npos && caret>dot && digits.size()-dot>decimals)) return;
    digits.insert(caret++,1,ch);
    toast.clear();
    refresh();
}

void Desk::drawSize(Rect r)
{
    canvas.fill(r,raised,5);
    canvas.outline(r,soft,5);
    const auto id = editedParameter(editing);
    const bool metres = lengthField(id);
    const float mid = (r.top+r.bottom)*.5f, x = (r.left+r.right-8*digits.size()-(metres?14:0))*.5f;
    if (selectAll) canvas.fill(box(x-2,mid-10,8*digits.size()+4,20),soft,3);
    for (size_t i=0; i<digits.size(); ++i)
        canvas.text(std::wstring_view(&digits[i],1),box(x+8*i-2,mid-12,12,24),14,selectAll?background:white,550,1);
    if (!selectAll) canvas.fill(box(x+8*caret-1,mid-9,1,18),white);
    if (metres) canvas.text(imperial?L"ft":L"m",box(x+8*digits.size()+4,mid-12,14,24),13,soft);
}

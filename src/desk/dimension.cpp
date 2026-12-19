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

void Desk::editSize(Hit hit)
{
    editing = hit;
    digits = number(L"%.2f",value(editedParameter(hit)));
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
        const float entered = std::wcstof(digits.c_str(),&end);
        if (!digits.empty() && !*end && entered>=bounds.low && entered<=bounds.high) {
            if (std::abs(value(id)-entered)>.0001f) {
                remember();
                setValue(id,entered);
                commit(id>=C::Width);
                apply();
            }
        } else if (keepInvalid) {
            selectAll = true;
            notify(number(L"Enter a value from %.2f",bounds.low)+number(L" to %.2f",bounds.high));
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
    if (ch==L'.' && (dot!=std::wstring::npos || digits.size()-caret>2)) return;
    if (digits.size()>=8 || (dot!=std::wstring::npos && caret>dot && digits.size()-dot>2)) return;
    digits.insert(caret++,1,ch);
    toast.clear();
    refresh();
}

void Desk::drawSize(Rect r)
{
    canvas.fill(r,raised,5);
    canvas.outline(r,soft,5);
    const auto id = editedParameter(editing);
    const bool metres = id>=C::Width && id<=C::Height;
    const float mid = (r.top+r.bottom)*.5f, x = (r.left+r.right-8*digits.size()-(metres?14:0))*.5f;
    if (selectAll) canvas.fill(box(x-2,mid-10,8*digits.size()+4,20),soft,3);
    for (size_t i=0; i<digits.size(); ++i)
        canvas.text(std::wstring_view(&digits[i],1),box(x+8*i-2,mid-12,12,24),14,selectAll?background:white,550,1);
    if (!selectAll) canvas.fill(box(x+8*caret-1,mid-9,1,18),white);
    if (metres) canvas.text(L"m",box(x+8*digits.size()+4,mid-12,14,24),13,soft);
}

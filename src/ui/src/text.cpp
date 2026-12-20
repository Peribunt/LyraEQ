// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/text.h>
#include <ui/canvas.h>
#include <algorithm>
#include <cstring>

namespace ui {
namespace {
// Stop at the first control, invalid sequence, or complete character that
// does not fit. Clipboard buffers are bounded by GlobalSize, not a sentinel.
size_t lineLength(std::wstring_view text, size_t limit)
{
    const size_t end = std::min(text.size(), limit);
    size_t i = 0;
    while (i < end) {
        const wchar_t ch = text[i];
        if (ch < 32 || (ch >= 0x7f && ch <= 0x9f) || ch == 0x2028 || ch == 0x2029 || IS_LOW_SURROGATE(ch)) break;
        if (IS_HIGH_SURROGATE(ch)) {
            if (i+1 == end || !IS_LOW_SURROGATE(text[i+1])) break;
            ++i;
        }
        ++i;
    }
    return i;
}

struct Close { ~Close() { CloseClipboard(); } };
struct Unlock { HANDLE data; ~Unlock() { GlobalUnlock(data); } };
}

EditResult copyText(HWND window, std::wstring_view text)
{
    if (!OpenClipboard(window)) return EditResult::ClipboardUnavailable;
    Close close;
    const auto data = GlobalAlloc(GMEM_MOVEABLE, (text.size()+1)*sizeof(wchar_t));
    if (!data) return EditResult::CopyFailed;
    if (auto dest = static_cast<wchar_t*>(GlobalLock(data))) {
        if (!text.empty()) std::memcpy(dest, text.data(), text.size()*sizeof(wchar_t));
        dest[text.size()] = 0;
        GlobalUnlock(data);
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data)) return EditResult::Handled;
    }
    GlobalFree(data);
    return EditResult::CopyFailed;
}

void TextEditor::setText(std::wstring value, bool select)
{
    value.resize(lineLength(value, limit_));
    text_ = std::move(value);
    moveTo(text_.size());
    if (select) anchor_ = 0;
    layout_.offset = 0;
}

std::wstring_view TextEditor::selectedText() const
{
    return std::wstring_view(text_).substr(selectionStart(), selectionEnd()-selectionStart());
}

void TextEditor::moveTo(size_t position, bool extend)
{
    pendingHigh_ = 0;
    caret_ = std::min(position, text_.size());
    if (caret_ < text_.size() && IS_LOW_SURROGATE(text_[caret_])) --caret_;
    if (!extend) anchor_ = caret_;
    measuredSize_ = -1;
}

void TextEditor::selectAll()
{
    anchor_ = 0;
    moveTo(text_.size(), true);
}

bool TextEditor::insert(std::wstring_view text)
{
    pendingHigh_ = 0;
    const size_t first = selectionStart(), end = selectionEnd();
    const size_t available = limit_ - (text_.size() - (end-first));
    text = text.substr(0, lineLength(text, available));
    if (text.empty()) return false;
    const std::wstring_view current = text_;
    if (filter_ && !filter_(current.substr(0, first), text, current.substr(end))) return false;
    text_.replace(first, end-first, text);
    moveTo(first+text.size());
    return true;
}

bool TextEditor::character(wchar_t ch)
{
    const wchar_t high = std::exchange(pendingHigh_, 0);
    if (IS_HIGH_SURROGATE(ch)) {
        pendingHigh_ = ch;
        return false;
    }
    if (IS_LOW_SURROGATE(ch)) {
        if (!high) return false;
        const wchar_t pair[] = {high, ch};
        return insert({pair, 2});
    }
    return insert({&ch, 1});
}

bool TextEditor::eraseSelection()
{
    if (!hasSelection()) return false;
    const size_t first = selectionStart();
    text_.erase(first, selectionEnd()-first);
    moveTo(first);
    return true;
}

EditResult TextEditor::paste(HWND window)
{
    if (!OpenClipboard(window)) return EditResult::ClipboardUnavailable;
    Close close;
    const auto data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        if (auto text = static_cast<const wchar_t*>(GlobalLock(data))) {
            Unlock unlock{data};
            if (insert({text, GlobalSize(data)/sizeof(wchar_t)})) return EditResult::Changed;
        }
    }
    return EditResult::Handled;
}

EditResult TextEditor::key(HWND window, WPARAM key, bool ctrl, bool shift)
{
    if (ctrl) {
        switch (key) {
        case 'A': selectAll(); return EditResult::Handled;
        case 'C': case 'X':
            if (hasSelection()) {
                const auto result = copyText(window, selectedText());
                if (result != EditResult::Handled || key == 'C') return result;
                eraseSelection();
                return EditResult::Changed;
            }
            return EditResult::Handled;
        case 'V': return paste(window);
        }
    }
    if (key == VK_HOME || key == VK_END) {
        moveTo(key == VK_HOME ? 0 : text_.size(), shift);
        return EditResult::Handled;
    }
    const bool erase = key == VK_BACK || key == VK_DELETE;
    if (!erase && key != VK_LEFT && key != VK_RIGHT) return EditResult::Ignored;
    const bool left = key == VK_LEFT || key == VK_BACK;
    if (hasSelection() && erase) {
        eraseSelection();
        return EditResult::Changed;
    }
    if (hasSelection() && !shift) {
        moveTo(left ? selectionStart() : selectionEnd());
    } else {
        size_t next = caret_;
        if (left && next) --next; // moveTo snaps back over a low surrogate.
        if (!left && next < text_.size()) next += IS_HIGH_SURROGATE(text_[next]) ? 2 : 1;
        moveTo(next, shift || erase);
        if (erase && eraseSelection()) return EditResult::Changed;
    }
    return EditResult::Handled;
}

void TextEditor::hit(Canvas& canvas, float size, float xFromFieldLeft, bool extend)
{
    moveTo(canvas.textPosition(text_, size, xFromFieldLeft+layout_.offset), extend);
}

TextLayout TextEditor::layout(Canvas& canvas, float size, float width, bool focused)
{
    if (!focused) {
        layout_.offset = 0;
        return {};
    }
    if (size != measuredSize_) {
        const float x = canvas.caretX(text_, size, caret_);
        const float anchor = hasSelection() ? canvas.caretX(text_, size, anchor_) : x;
        layout_.caret = x;
        layout_.selectionLeft = std::min(x, anchor);
        layout_.selectionRight = std::max(x, anchor);
        measuredSize_ = size;
    }
    layout_.offset = std::max(0.f, layout_.caret-width+3);
    return layout_;
}
}

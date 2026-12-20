// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <windows.h>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace ui {
class Canvas;

enum class EditResult { Ignored, Handled, Changed, ClipboardUnavailable, CopyFailed };
EditResult copyText(HWND window, std::wstring_view text);

// Draw at fieldLeft - offset. All three positions are relative to that origin.
struct TextLayout {
    float offset = 0, caret = 0, selectionLeft = 0, selectionRight = 0;
};

// A single line of UTF-16. Lengths and positions count code units; selections,
// motion, deletion and length limits never split a surrogate pair.
class TextEditor {
public:
    explicit TextEditor(size_t limit = std::wstring::npos) : limit_(limit) {}
    const std::wstring& text() const { return text_; }
    bool empty() const { return text_.empty(); }
    void setText(std::wstring value, bool select = false);
    void clear() { setText({}); }

    size_t caret() const { return caret_; }
    bool hasSelection() const { return anchor_ != caret_; }
    size_t selectionStart() const { return anchor_ < caret_ ? anchor_ : caret_; }
    size_t selectionEnd() const { return anchor_ > caret_ ? anchor_ : caret_; }
    std::wstring_view selectedText() const;
    void moveTo(size_t position, bool extend = false);
    void selectAll();
    void clearSelection() { moveTo(caret_); }

    // Validate typing and paste before changing the selection. The arguments
    // are the unchanged prefix, incoming text, and unchanged suffix.
    using Filter = std::function<bool(std::wstring_view, std::wstring_view, std::wstring_view)>;
    void setFilter(Filter filter) { filter_ = std::move(filter); }
    bool insert(std::wstring_view text);

    // Route WM_KEYDOWN and WM_CHAR respectively. Controls such as Backspace
    // are processed only on key down, not again on the translated character.
    EditResult key(HWND window, WPARAM key, bool ctrl = GetKeyState(VK_CONTROL) < 0,
                   bool shift = GetKeyState(VK_SHIFT) < 0);
    bool character(wchar_t ch);

    void hit(Canvas& canvas, float size, float xFromFieldLeft, bool extend = false);
    TextLayout layout(Canvas& canvas, float size, float width, bool focused = true);

private:
    bool eraseSelection();
    EditResult paste(HWND window);
    std::wstring text_;
    size_t limit_, anchor_ = 0, caret_ = 0;
    wchar_t pendingHigh_ = 0;
    Filter filter_;
    TextLayout layout_;
    float measuredSize_ = -1;
};
}

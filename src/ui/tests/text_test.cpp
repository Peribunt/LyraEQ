// SPDX-License-Identifier: GPL-2.0-or-later
#include <ui/text.h>
#include <cassert>

int main()
{
    using ui::EditResult;
    ui::TextEditor field(4);
    auto key = [&](WPARAM k, bool shift = false) { return field.key(nullptr,k,false,shift); };
    constexpr wchar_t pair[] = {0xd834,0xdd1e,0};
    field.setText(L"ab");
    key(VK_LEFT);
    assert(!field.character(pair[0]) && field.text()==L"ab");
    assert(field.character(pair[1]) && field.caret()==3);
    key(VK_LEFT,true);
    assert(field.selectedText()==pair && field.caret()==1);
    key(VK_RIGHT);
    assert(!field.hasSelection() && field.caret()==3);
    field.moveTo(2); // A hit inside a pair must not permit splitting it.
    assert(field.caret()==1);
    assert(key(VK_DELETE)==EditResult::Changed && field.text()==L"ab");
    field.insert(pair);
    assert(key(VK_BACK)==EditResult::Changed && field.text()==L"ab");
    assert(!field.character(L'\b') && field.text()==L"ab");

    field.setText(L"abcd");
    key(VK_HOME,true);
    key(VK_RIGHT,true);
    assert(field.selectedText()==L"bcd");
    assert(field.insert(L"xy\r\nz") && field.text()==L"axy" && field.caret()==3);
    assert(!field.insert(pair) && field.text()==L"axy");
    key(VK_LEFT,true);
    assert(field.insert(pair) && field.text()==std::wstring(L"ax")+pair);
    field.key(nullptr,'A',true,false);
    assert(key(VK_BACK)==EditResult::Changed && field.empty() && !field.hasSelection());
    assert(key(VK_BACK)==EditResult::Handled && field.caret()==0);

    field.setText(L"123",true);
    assert(!field.character(pair[1]) && field.selectedText()==L"123");
    field.setFilter([](auto, std::wstring_view input, auto) {
        return input.find_first_not_of(L"0123456789")==std::wstring_view::npos;
    });
    assert(!field.insert(L"4x") && field.selectedText()==L"123");
    assert(field.character(L'5') && field.text()==L"5" && !field.hasSelection());
}

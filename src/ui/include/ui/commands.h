// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <ui/input.h>

namespace ui {
struct Chord {
    WPARAM key = 0;
    bool ctrl = false, shift = false, alt = false;
    static Chord current(WPARAM key)
    {
        return {key,GetKeyState(VK_CONTROL)<0,GetKeyState(VK_SHIFT)<0,GetKeyState(VK_MENU)<0};
    }
    constexpr bool operator==(Chord other) const
    {
        return key==other.key && ctrl==other.ctrl && shift==other.shift && alt==other.alt;
    }
};

template<class Id> struct Command {
    Hit<Id> target;
    std::wstring_view label;
    Chord shortcut{};
    bool enabled = true;

    bool matches(std::wstring_view query) const
    {
        if (query.empty()) return true;
        for (size_t i=0;i+query.size()<=label.size();++i)
            if (CompareStringOrdinal(label.data()+i,int(query.size()),query.data(),int(query.size()),TRUE)==CSTR_EQUAL) return true;
        return false;
    }
};

template<class Commands> auto shortcut(const Commands& commands,Chord key)
{
    using Target=decltype(commands[0].target);
    if (key.key) for (const auto& command : commands)
        if (command.enabled && command.shortcut==key) return command.target;
    return Target{};
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cwctype>
#include <string>
#include <string_view>
#include <vector>

namespace model_search {
namespace detail {
inline bool wordChar(wchar_t ch)
{
    if (ch < 128) return (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9');
    // Keep non-Latin model names even in the default C locale.
    return ch > 0xa0 && ch != 0xb7 && ch != 0xae && ch != 0x3000 && !(ch >= 0x2000 && ch <= 0x206f);
}
}

inline std::wstring normalize(std::wstring_view text)
{
    std::wstring result;
    result.reserve(text.size());
    bool space = false;
    for (wchar_t ch : text) {
        if (!detail::wordChar(ch)) {
            space = !result.empty();
            continue;
        }
        if (space) result += L' ';
        space = false;
        result += static_cast<wchar_t>(std::towlower(ch));
    }
    return result;
}

// Keep the device's spelling for display. Windows often wraps the product in
// a form factor, adds an instance number, then appends a Bluetooth profile.
inline std::wstring deviceQuery(std::wstring_view friendlyName)
{
    using View = std::wstring_view;
    auto product = [](View text) -> View {
        const auto first = text.find_first_not_of(L" \t");
        if (first == View::npos) return {};
        text.remove_prefix(first);
        const auto digits = text.find_first_not_of(L"0123456789");
        if (digits && digits != View::npos && text[digits] == L'-') text.remove_prefix(digits + 1);

        constexpr View generic[] = {
            L"headphone", L"headphones", L"headset", L"earphones", L"earbuds", L"speaker", L"speakers",
            L"stereo", L"hands", L"free", L"handsfree", L"ag", L"a2dp", L"hfp", L"bluetooth", L"wireless",
            L"audio", L"device", L"output", L"digital", L"analog", L"line", L"out", L"usb", L"dac", L"codec",
            L"high", L"definition", L"realtek", L"intel", L"nvidia", L"amd", L"display", L"hdmi",
            L"pdif", L"spdif", L"interface", L"generic", L"default", L"virtual", L"surround", L"pnp", L"sound"
        };
        size_t begin = View::npos, end = 0;
        bool identifiable = false, hasNumber = false, hasHD = false;
        for (size_t i = 0; i < text.size();) {
            if (!detail::wordChar(text[i])) { ++i; continue; }
            const auto start = i;
            while (i < text.size() && detail::wordChar(text[i])) ++i;
            const auto word = normalize(text.substr(start, i - start));
            bool skip = false;
            for (auto label : generic) {
                if (word == label) { skip = true; break; }
            }
            if (word == L"r" && start && text[start - 1] == L'(') continue;
            if (word == L"s" && i < text.size() && text[i] == L'/') continue;
            // Preserve hyphenated brand names such as Audio-Technica.
            if (skip && !(word == L"audio" && i < text.size() && text[i] == L'-')) continue;
            if (begin == View::npos) begin = start;
            end = i;
            if (word == L"hd") hasHD = true;
            else if (word.find_first_not_of(L"0123456789") == View::npos) hasNumber = true;
            else identifiable = true;
        }
        // Channel counts and USB versions aren't models. HD by itself also
        // commonly refers to a generic audio driver, unlike e.g. HD 600.
        if (!identifiable && !(hasHD && hasNumber)) return {};
        if (end < text.size() && text[end] == L')' && text.substr(begin, end - begin).find(L'(') != View::npos) ++end;
        return text.substr(begin, end - begin);
    };
    const auto open = friendlyName.find(L'(');
    auto name = product(friendlyName.substr(0, open));
    if (name.empty() && open != View::npos) {
        friendlyName.remove_prefix(open + 1);
        name = product(friendlyName.substr(0, friendlyName.rfind(L')')));
    }
    return std::wstring(name);
}

struct Query {
    explicit Query(std::wstring_view text) : compact(normalize(text))
    {
        // Store offsets, not views into a potentially moved small string.
        size_t length = 0;
        for (const auto ch : compact) {
            if (ch == L' ') ends.push_back(length);
            else compact[length++] = ch;
        }
        compact.resize(length);
        if (length) ends.push_back(length);
    }

    int score(std::wstring_view normalizedName, std::wstring_view normalizedDescription) const
    {
        if (compact.empty()) return 0;
        const int phrase = quality(normalizedName, compact);
        if (phrase) return 20 * static_cast<int>(ends.size()) + phrase;
        int total = 0;
        size_t start = 0;
        for (const size_t end : ends) {
            const auto term = std::wstring_view(compact).substr(start, end - start);
            const int inName = ends.size() == 1 ? 0 : quality(normalizedName, term);
            if (inName) total += 10 + inName;
            else {
                const int inDescription = quality(normalizedDescription, term);
                if (!inDescription) return -1;
                total += inDescription;
            }
            start = end;
        }
        return total;
    }

private:
    std::wstring compact;
    std::vector<size_t> ends;

    // Match a compact term across word boundaries without building another
    // string per row. Prefer whole models, then complete words and prefixes.
    static int quality(std::wstring_view field, std::wstring_view term)
    {
        if (term.size() > field.size()) return 0;
        int best = 0;
        for (auto pos = field.find(term.front()); pos != field.npos; pos = field.find(term.front(), pos + 1)) {
            size_t i = pos + 1, j = 1;
            while (i < field.size() && j < term.size()) {
                if (field[i] == L' ') { ++i; continue; }
                if (field[i] != term[j]) break;
                ++i;
                ++j;
            }
            if (j != term.size()) continue;
            if (pos == 0 && i == field.size()) return 8;
            const bool left = pos == 0 || field[pos - 1] == L' ';
            const bool right = i == field.size() || field[i] == L' ';
            const int rank = left && right ? (i == field.size() ? 7 : 6) : left ? 4 : right ? 2 : 1;
            if (rank > best) best = rank;
        }
        return best;
    }
};
} // namespace model_search

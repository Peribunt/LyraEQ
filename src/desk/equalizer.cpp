// SPDX-License-Identifier: GPL-2.0-or-later
#include "equalizer.h"
#include <windows.h>
#include <charconv>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace fs = std::filesystem;

Equalizer Equalizer::preset(int index)
{
    Equalizer eq;
    eq.name = presets[index];
    switch (index) {
    case 0:
        eq.bands = {{67, 5.2f, 1.21f, 1}, {215, -2.6f, .86f}, {1320, 3.6f, .82f},
                    {3820, -2, 1.58f}, {8600, 2.4f, .76f, 2}};
        eq.output = -6;
        break;
    case 1:
        eq.bands = {{100, 3, .8f, 1}, {340, 1.8f, 1}, {2400, -1.5f, 1}, {8000, -2, .7f, 2}};
        eq.output = -4;
        break;
    case 2:
        eq.bands = {{70, 0, .71f, 3}, {320, -2, 1}, {2800, 3, .8f}, {8500, 2, .7f, 2}};
        eq.output = -4;
        break;
    case 3:
        eq.bands = {{85, 6, .75f, 1}, {190, 1, .8f}, {400, -2, 1.2f}};
        eq.output = -7;
        break;
    case 5:
        eq.bands = {{85, 4.5f, .7f, 1}, {180, 2, 1}};
        break;
    case 6:
        eq.bands = {{300, -1.5f, 1.1f}, {2400, 3, .9f}, {4500, 1.5f, 1.2f}};
        break;
    case 7:
        eq.bands = {{90, 4, .7f, 1}, {8500, 2.5f, .7f, 2}};
        break;
    case 8:
        eq.bands = {{55, -3, 2.5f}, {110, -2.5f, 2}, {240, -2, 1.4f}};
        break;
    }
    eq.selected = static_cast<int>(eq.bands.size() / 2);
    return eq;
}

void Equalizer::limit(float maxHz)
{
    for (auto& b : bands)
        b.hz = std::min(maxHz, b.hz);
}

namespace {
using View = std::string_view;

float gainLimit(float db) { return std::clamp(db, -60.f, 60.f); }
float preampLimit(float db) { return std::clamp(db, -30.f, 30.f); }
float hzLimit(float hz) { return std::clamp(hz, 1.f, 20000.f); }
float qLimit(float q) { return std::clamp(q, .01f, 100.f); }

View trim(View s)
{
    constexpr View space = " \t\r\n";
    const auto start = s.find_first_not_of(space);
    return start == View::npos ? View{} : s.substr(start, s.find_last_not_of(space) - start + 1);
}

View take(View& s, View separators)
{
    const auto end = s.find_first_of(separators);
    const View part = s.substr(0, end);
    s = end == View::npos ? View{} : s.substr(end + 1);
    return part;
}

View word(View& text)
{
    text = trim(text);
    return take(text, " \t");
}

std::string upper(View text)
{
    std::string result(text);
    for (char& c : result)
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return result;
}

std::optional<float> number(View text, bool frequency = false)
{
    text = trim(text);
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    if (text.empty()) return {};
    float value;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || !std::isfinite(value)) return {};
    const View prefix = text.substr(0, result.ptr - text.data());
    // APO interprets exactly three decimal places in Fc as REW's thousands separator.
    if (frequency && prefix.size() >= 5 && prefix[prefix.size() - 4] == '.' &&
        prefix.find_first_of("eE") == View::npos)
        value *= 1000;
    return value;
}

void appendNumber(std::string& out, float value, bool frequency = false)
{
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::fixed).ptr;
    out.append(buf, end);
    if (frequency && end - buf >= 5 && end[-4] == '.') out += '0';
}

bool safeChannel(View channel)
{
    // Never pass through APO expressions, comments, or embedded commands.
    return channel.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_ -") == View::npos;
}

void appendFilters(std::string& out, const Equalizer& eq, bool preset, bool commented)
{
    const char* prefix = commented ? "# Lyra " : "";
    View active;
    int index = 0;
    for (const auto& b : eq.bands) {
        if (!preset && !b.on) continue;
        if (!safeChannel(b.channel)) throw std::runtime_error("Invalid EQ channel");
        if (b.channel != active) {
            active = b.channel;
            out += prefix;
            out += "Channel: ";
            out += active.empty() ? "all" : active;
            out += '\n';
        }
        out += prefix;
        out += "Filter " + std::to_string(++index);
        out += b.on ? ": ON " : ": OFF ";
        out += shapes[b.shape].code;
        out += " Fc ";
        appendNumber(out, b.hz, true);
        out += " Hz";
        if (preset || shapes[b.shape].gain) {
            out += " Gain ";
            appendNumber(out, b.db);
            out += " dB";
        }
        out += " Q ";
        appendNumber(out, preset ? b.q : eq.effectiveQ(b));
        out += '\n';
    }
    if (!active.empty()) {
        out += prefix;
        out += "Channel: all\n";
    }
}

void appendGraphic(std::string& out, const Equalizer& eq)
{
    const auto nodes = eq.graphicNodes();
    if (nodes.empty()) return;
    out += "GraphicEQ: ";
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (i) out += "; ";
        appendNumber(out, nodes[i].hz);
        out += ' ';
        appendNumber(out, nodes[i].db);
    }
    out += '\n';
}

float bandwidthQ(float octaves)
{
    const float ratio = std::exp2(std::clamp(std::abs(octaves), .05f, 10.f));
    return std::sqrt(ratio) / (ratio - 1);
}

void finishGraphic(std::vector<Band>& bands)
{
    // Imported points replace earlier values at the same frequency. In the
    // editor, distinct bands dragged together instead add their gains.
    std::stable_sort(bands.begin(), bands.end(), [](const Band& a, const Band& b) { return a.hz < b.hz; });
    const auto unique = std::unique(bands.rbegin(), bands.rend(),
                                    [](const Band& a, const Band& b) { return a.hz == b.hz; });
    bands.erase(bands.begin(), unique.base());
    const size_t count = bands.size();
    for (size_t i = 0; i < count; ++i) {
        const size_t left = i ? i - 1 : i;
        const size_t right = i + 1 < count ? i + 1 : i;
        if (left == right) bands[i].q = 1.41f;
        else {
            const float octaves = std::log2(bands[right].hz / bands[left].hz) / (right - left);
            bands[i].q = bandwidthQ(std::clamp(octaves, .1f, 4.f));
        }
    }
}

void parseGraphic(View text, std::vector<Band>& points)
{
    std::optional<float> hz;
    while (!text.empty()) {
        const auto start = text.find_first_of("0123456789.+-");
        if (start == View::npos) break;
        text.remove_prefix(start);
        if (text.front() == '+') text.remove_prefix(1);
        if (text.empty()) break;
        float value;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        const size_t used = result.ptr - text.data();
        text.remove_prefix(used ? used : 1);
        if (result.ec != std::errc{} || !std::isfinite(value)) continue;
        if (!hz) hz = value;
        else {
            if (*hz > 0) points.push_back({hzLimit(*hz), gainLimit(value), 1});
            hz.reset();
        }
    }
}

int shapeIndex(View type)
{
    for (size_t i = 0; i < std::size(shapes); ++i)
        if (type == shapes[i].code) return static_cast<int>(i);
    if (type == "PEQ" || type == "MODAL" || type == "PEAKING") return 0;
    if (type == "LS" || type == "LSQ" || type == "LSCQ" || type == "LOWSHELF" || type == "LOW_SHELF") return 1;
    if (type == "HS" || type == "HSQ" || type == "HSCQ" || type == "HIGHSHELF" || type == "HIGH_SHELF") return 2;
    if (type == "HP" || type == "HIGHPASS" || type == "HIGH_PASS" || type == "BWHP" || type == "LRHP") return 3;
    if (type == "LP" || type == "LOWPASS" || type == "LOW_PASS" || type == "BWLP" || type == "LRLP") return 4;
    if (type == "NOTCH") return 5;
    if (type == "BANDPASS" || type == "BAND_PASS") return 6;
    if (type == "ALLPASS" || type == "ALL_PASS") return 7;
    return -1;
}

std::optional<Band> parseFilter(View text)
{
    const View state = word(text), type = word(text);
    const int shape = shapeIndex(type);
    if ((state != "ON" && state != "OFF") || shape < 0) return {};
    std::optional<float> hz, q, bw, slope;
    float db = 0;
    View rest = text;
    const View first = word(rest);
    if (auto value = number(first); value && (first.find("DB") != View::npos || word(rest) == "DB"))
        slope = value;
    while (!text.empty()) {
        const View key = word(text);
        if (key == "FC") hz = number(word(text), true);
        else if (key == "GAIN") db = gainLimit(number(word(text)).value_or(0));
        else if (key == "Q") q = number(word(text));
        else if (key == "BW") {
            View token = word(text);
            bw = number(token == "OCT" ? word(text) : token);
        }
    }
    if (!hz) return {};
    if (q) *q = qLimit(*q);
    if (shape == 1 || shape == 2) {
        // Desk stores center-frequency shelves and Q, not corner frequency and slope.
        const float a = std::pow(10.f, db / 40);
        float s = .9f;
        if (q) {
            const float fromQ = 1 / ((1 / (*q * *q) - 2) / (a + 1 / a) + 1);
            if (std::isfinite(fromQ) && fromQ > .02f) s = fromQ;
        } else {
            if (slope) s = std::clamp(*slope / 12, .05f, 4.f);
            const float term = (a + 1 / a) * (1 / s - 1) + 2;
            q = term > 1e-9f ? 1 / std::sqrt(term) : .7071f;
        }
        if (type.back() != 'C') {
            const float factor = std::pow(10.f, std::min(2.f, std::abs(db) / 80 / std::max(.05f, s)));
            *hz = shape == 1 ? *hz * factor : *hz / factor;
        }
    } else if (!q) {
        if (bw) q = bandwidthQ(*bw);
        else if (shape == 5) q = 30;
        else if (shape == 7) q = .707f;
        else q = shape == 0 ? 1.f : .70710678f;
    }
    return Band{hzLimit(*hz), db, qLimit(*q), shape, state == "ON"};
}

int peaceShape(float id)
{
    constexpr int table[] = {0, 4, 3, 6, 1, 2, 5, 0, 1, 2, 4, 3, 4, 0, 1, 2, 7};
    const float index = std::round(id);
    return index >= 0 && index < std::size(table) ? table[static_cast<int>(index)] : 0;
}

bool flag(View value)
{
    return value == "1" || value == "YES" || value == "TRUE" || value == "ON";
}

Equalizer parsePeace(View text)
{
    Equalizer eq;
    std::map<std::string, std::map<int, Band>> groups;
    std::string section;
    while (!text.empty()) {
        View line = trim(take(text, "\n"));
        line = trim(line.substr(0, line.find_first_of(";#")));
        if (line.empty()) continue;
        if (line.front() == '[' && line.back() == ']') {
            section = upper(trim(line.substr(1, line.size() - 2)));
            continue;
        }
        const std::string key = upper(trim(take(line, "=")));
        std::string value = upper(trim(line));
        std::replace(value.begin(), value.end(), ',', '.');
        if (section == "GENERAL") {
            if (key == "PREAMP") eq.output = preampLimit(number(value).value_or(0));
            if (key == "GRAPHICEQ") eq.clamped = flag(value);
            continue;
        }
        const auto split = key.find_first_of("0123456789");
        if (split == std::string::npos) continue;
        int id;
        const auto result = std::from_chars(key.data() + split, key.data() + key.size(), id);
        if (result.ec != std::errc{} || result.ptr != key.data() + key.size() || id < 1 || id > 256) continue;
        const View field(key.data(), split);
        const auto suffix = section.find_first_of("0123456789");
        const View group = View(section).substr(0, suffix);
        if (suffix != std::string::npos && section.find_first_not_of("0123456789", suffix) != std::string::npos) continue;
        auto& rows = groups[suffix == std::string::npos ? "" : section.substr(suffix)];
        Band& b = rows.try_emplace(id, Band{0, 0, 1.41f}).first->second;
        const auto n = number(value);
        if (group == "FREQUENCIES" && field == "FREQUENCY" && n) b.hz = hzLimit(*n);
        if (group == "GAINS" && field == "GAIN" && n) b.db = gainLimit(*n);
        if (group == "QUALITIES" && field == "QUALITY" && n) b.q = qLimit(*n);
        if (group == "FILTERS" && field == "FILTER" && n) b.shape = peaceShape(*n);
        if (group == "DISABLED" && field == "DISABLED") b.on = !flag(value);
    }
    // Peace may use [Frequencies2], [Gains2], etc. Prefer the unsuffixed set.
    for (const auto& group : groups) {
        bool found = false;
        for (const auto& row : group.second) {
            const auto& band = row.second;
            if (!band.hz) continue;
            found = true;
            if (!eq.clamped) eq.bands.push_back(band);
            else if (band.on) eq.bands.push_back({band.hz, band.db, 1});
        }
        if (found) break;
    }
    if (eq.clamped) finishGraphic(eq.bands);
    if (eq.bands.empty() && eq.output == 0) throw std::runtime_error("No Peace EQ bands found");
    return eq;
}

struct CurveReader {
    Equalizer eq;
    double preamp = 0;
    bool hasPreamp = false;
    std::vector<Band> graphic;
    std::string channel;
    std::set<fs::path> seen;
    size_t remaining = 8 * 1024 * 1024;

    void file(const fs::path& path, int depth)
    {
        // Never follow UNC or device paths supplied by an imported preset.
        if (depth > 8 || (depth && path.native().find_first_not_of(L"\\/") >= 2)) return;
        std::error_code error;
        if (!fs::is_regular_file(path, error)) {
            if (depth) return;
            throw std::runtime_error("Cannot open EQ preset");
        }
        auto key = fs::canonical(path, error);
        if (!seen.insert(error ? path : key).second) return;
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = input.tellg();
        if (size < 0) {
            if (depth) return;
            throw std::runtime_error("Cannot read EQ preset");
        }
        if (size > static_cast<std::streamoff>(remaining)) throw std::runtime_error("EQ preset too large");
        remaining -= static_cast<size_t>(size);
        std::string data(static_cast<size_t>(size), '\0');
        if (!input.seekg(0).read(data.data(), static_cast<std::streamsize>(size)))
            throw std::runtime_error("Cannot read EQ preset");
        read(data, path, depth);
    }

    void read(View text, const fs::path& path, int depth)
    {
        text = trim(text);
        if (text.substr(0, 3) == "\xef\xbb\xbf") text = trim(text.substr(3));
        if (!depth) {
            for (View scan = text; !scan.empty();) {
                const auto line = trim(take(scan, "\n"));
                if (line.empty() || line.front() != '[') continue;
                const auto end = line.find(']');
                if (end == View::npos) continue;
                const auto section = upper(trim(line.substr(1, end - 1)));
                if (section == "GENERAL" || section.find("FREQUENCIES") == 0) {
                    eq = parsePeace(text);
                    preamp = eq.output;
                    hasPreamp = true;
                    return;
                }
            }
        }
        const bool desk = depth == 0 && text.substr(0, 13) == "# Lyra Desk 2";
        bool rawBands = false;
        while (!text.empty()) {
            auto line = trim(take(text, "\n"));
            if (line.empty() || line.front() == ';') continue;
            const bool metadata = desk && line.substr(0, 7) == "# Lyra ";
            if (metadata) line.remove_prefix(7);
            line = trim(line.substr(0, line.find('#')));
            if (line.empty()) continue;
            const auto command = upper(trim(take(line, ":")));
            line = trim(line);
            if (metadata && command == "RANGE") {
                if (line == "24" || line == "48") eq.range = line == "24" ? 24 : 48;
                continue;
            }
            if (metadata && command == "QMODE") {
                if (line=="proportional" || line=="asymmetric") eq.qMode = line;
                continue;
            }
            if (metadata && command == "CLAMPED") {
                eq.clamped = true;
                continue;
            }
            if (metadata && command == "RAWBANDS") {
                rawBands = true;
                continue;
            }
            if (metadata && !eq.clamped && !rawBands) continue;
            if (rawBands && !metadata) continue;
            if (command == "INCLUDE" && !path.empty() && !metadata) {
                if (line.size() >= 2 && line.front() == '"' && line.back() == '"')
                    line = trim(line.substr(1, line.size() - 2));
                if (!line.empty() && line.find('\0') == View::npos)
                    file(path.parent_path() / fs::u8path(line.begin(), line.end()), depth + 1);
                continue;
            }
            auto params = upper(line);
            if (command != "GRAPHICEQ" || params.find('.') == std::string::npos)
                std::replace(params.begin(), params.end(), ',', '.');
            if (command == "PREAMP") {
                if (auto db = number(params)) {
                    preamp += *db;
                    hasPreamp = true;
                }
            } else if (command == "CHANNEL") {
                std::replace(params.begin(), params.end(), '\t', ' ');
                if (!safeChannel(params)) throw std::runtime_error("Invalid EQ channel");
                channel = params == "ALL" ? "" : params;
            } else if (command.find("FILTER") == 0) {
                if (auto band = parseFilter(params)) {
                    band->channel = channel;
                    eq.bands.push_back(std::move(*band));
                }
            } else if (command == "GRAPHICEQ" && !eq.clamped) {
                parseGraphic(params, graphic);
            }
        }
    }

    Equalizer finish()
    {
        if (!graphic.empty()) {
            for (const auto& b : eq.bands)
                if (b.on) graphic.push_back({b.hz, b.db, 1});
            finishGraphic(graphic);
            eq.bands = std::move(graphic);
            eq.clamped = true;
        }
        if (eq.bands.empty() && !hasPreamp) throw std::runtime_error("No EQ curve or preamp found");
        eq.output = static_cast<float>(std::clamp(preamp, -30., 30.));
        return std::move(eq);
    }
};
} // namespace

std::vector<GraphicNode> Equalizer::graphicNodes() const
{
    // The graph and APO must use the same neighbors, including coincident bands.
    std::vector<GraphicNode> nodes;
    nodes.reserve(bands.size()+2);
    nodes.push_back({1,0});
    for (const auto& b : bands)
        if (b.on) nodes.push_back({hzLimit(b.hz),b.db});
    if (nodes.size()==1) return {};
    nodes.push_back({20000,0});
    std::stable_sort(nodes.begin(),nodes.end(),[](auto a,auto b){ return a.hz<b.hz; });
    size_t last = 0;
    for (size_t i=1;i<nodes.size();++i) {
        if (nodes[last].hz==nodes[i].hz) nodes[last].db = gainLimit(nodes[last].db+nodes[i].db);
        else nodes[++last] = nodes[i];
    }
    nodes.resize(last+1);
    return nodes;
}

std::string Equalizer::config() const
{
    std::string out;
    if (clamped) appendGraphic(out, *this);
    else appendFilters(out, *this, false, false);
    return out;
}

std::string Equalizer::presetText() const
{
    std::string out = "# Lyra Desk 2\n# Lyra Range: " + std::to_string(range) + "\nPreamp: ";
    appendNumber(out, output);
    out += " dB\n";
    // GraphicEQ alone loses disabled points, duplicates, original order and
    // PEQ settings. Keep them as APO comments alongside the playable curve.
    if (qMode!="constant") out += "# Lyra QMode: "+qMode+"\n";
    if (clamped) out += "# Lyra Clamped\n";
    const bool scaled = !clamped && qMode!="constant";
    if (scaled) out += "# Lyra RawBands:\n";
    appendFilters(out, *this, true, clamped || scaled);
    if (clamped) appendGraphic(out, *this);
    if (scaled) appendFilters(out, *this, false, false);
    return out;
}

Equalizer Equalizer::parse(const std::string& text)
{
    CurveReader reader;
    reader.read(text, {}, 0);
    auto eq = reader.finish();
    eq.name = L"Pasted curve";
    return eq;
}

Equalizer Equalizer::load(const fs::path& path)
{
    CurveReader reader;
    reader.file(path, 0);
    auto eq = reader.finish();
    eq.name = path.stem().wstring();
    return eq;
}

fs::path Equalizer::save(const fs::path& folder) const
{
    return savePreset(folder, L"Lyra EQ ", L".txt", presetText());
}

fs::path savePreset(const fs::path& folder, const wchar_t* prefix, const wchar_t* extension, const std::string& text)
{
    fs::create_directories(folder);
    for (unsigned n = 1; ; ++n) {
        const auto target = folder / (prefix + std::to_wstring(n) + extension);
        HANDLE file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            throw std::runtime_error("Cannot create preset");
        }
        DWORD written = 0;
        const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        CloseHandle(file);
        if (!ok || written != text.size()) {
            DeleteFileW(target.c_str());
            throw std::runtime_error("Cannot write preset");
        }
        return target;
    }
}

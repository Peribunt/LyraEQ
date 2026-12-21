// SPDX-License-Identifier: GPL-2.0-or-later
#include "correction_probe.h"
#include "live_config.h"
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <windows.h>
#include <fstream>
#include <vector>
#undef GetObject

namespace correction_probe {
namespace {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;
constexpr wchar_t results[] = L"https://api.github.com/repos/jaakkopasanen/AutoEq/git/trees/";

// Fixed HTTPS endpoints only. Ignore user curl configuration, and never put
// the optional Spinorama bearer token on a command line or in a temp file.
winrt::hstring curl(const std::wstring& url, const std::string& key = {})
{
    wchar_t system[MAX_PATH];
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH) return {};
    const auto exe = fs::path(system) / L"curl.exe";
    auto command = L"\"" + exe.native() + L"\" -q -fsS --compressed --connect-timeout 3 --max-time 8 "
                   L"--max-filesize 16777216 -A LyraEQ-Correction/1.0 \"" + url + L"\"";
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    winrt::handle read, output, input, write;
    if (!CreatePipe(read.put(), output.put(), &sa, 0) || !CreatePipe(input.put(), write.put(), &sa, 4096)) return {};
    if (!key.empty()) {
        const auto header = "Authorization: Bearer " + key + "\n";
        DWORD written = 0;
        if (header.size() > 4096 || key.find_first_of("\r\n") != key.npos ||
            !WriteFile(write.get(), header.data(), DWORD(header.size()), &written, nullptr) || written != header.size()) return {};
        command += L" --header @-";
    }
    write.close();
    // Concurrent catalog jobs must not inherit one another's pipe handles.
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input.get();
    startup.StartupInfo.hStdOutput = output.get();
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<unsigned char> storage(bytes);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) return {};
    HANDLE handles[] = {input.get(), output.get()};
    PROCESS_INFORMATION process{};
    const bool started = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                   handles, sizeof handles, nullptr, nullptr) &&
        CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                       nullptr, nullptr, &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!started) return {};
    CloseHandle(process.hThread);
    winrt::handle child{process.hProcess};
    output.close();
    std::string text;
    char buffer[32768];
    DWORD count = 0;
    while (ReadFile(read.get(), buffer, sizeof buffer, &count, nullptr) && count) {
        if (text.size() + count > 16 * 1024 * 1024) return {};
        text.append(buffer, count);
    }
    DWORD exit = 0;
    if (WaitForSingleObject(child.get(), 1000) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(), &exit) || exit) return {};
    return winrt::to_hstring(text);
}

JsonArray tree(std::wstring_view listing)
{
    JsonObject root{nullptr};
    if (!JsonObject::TryParse(listing, root) || root.GetNamedBoolean(L"truncated", true)) return nullptr;
    return root.GetNamedArray(L"tree", nullptr);
}

Paths strings(const JsonArray& array)
{
    Paths paths;
    if (array) for (const auto& value : array) {
        if (value.ValueType() != JsonValueType::String) return {};
        const auto path = value.GetString();
        if (path.empty()) return {};
        paths.emplace(path);
    }
    return paths;
}

void checkHeadphones(Availability& available, const fs::path& data)
{
    // The recursive results tree is truncated by GitHub. List one level,
    // then query only changed measurement sources by immutable Git tree ID.
    const auto sources = headphoneSources(curl(std::wstring(results) + L"master:results"));
    if (sources.empty()) return;
    // Register every source before probing its files: a missing source is
    // gone, while an unverified subtree is still potentially usable.
    for (const auto& source : sources) available.headphones.try_emplace(source.first);
    const auto file = data / L"headphone-curves" / L"available.json";
    JsonObject previous{nullptr}, next;
    std::ifstream in(file, std::ios::binary);
    if (in) JsonObject::TryParse(winrt::to_hstring(std::string(std::istreambuf_iterator<char>{in}, {})), previous);
    in.close();
    const auto deadline = GetTickCount64() + 30000;
    int remaining = 32;
    bool changed = false;
    for (const auto& [source,sha] : sources) {
        auto cached = previous ? previous.GetNamedArray(sha, nullptr) : JsonArray{nullptr};
        auto& paths = available.headphones.at(source);
        if (cached) {
            auto saved = strings(cached);
            if (saved.size() == cached.Size()) paths = std::move(saved);
        }
        if (!paths && remaining && GetTickCount64() < deadline) {
            --remaining;
            const auto listing = curl(results + sha + L"?recursive=1");
            if (listing.empty()) {
                // Don't keep hitting GitHub after a timeout or rate limit.
                // Unchanged sources can still use their verified local lists.
                remaining = 0;
                continue;
            }
            paths = headphoneFolders(listing);
            if (paths) {
                changed = true;
                cached = JsonArray{};
                for (const auto& path : *paths) cached.Append(JsonValue::CreateStringValue(path));
            }
        }
        if (paths) next.SetNamedValue(sha, cached);
    }
    if (changed) {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        if (!ec) live::writeAtomic(file, winrt::to_string(next.Stringify()));
    }
}

std::string spinoramaKey(const fs::path& data)
{
    std::wstring key(GetEnvironmentVariableW(L"SPINORAMA_API_KEY", nullptr, 0), L'\0');
    if (!key.empty()) {
        const auto n = GetEnvironmentVariableW(L"SPINORAMA_API_KEY", key.data(), DWORD(key.size()));
        if (n && n < key.size()) {
            key.resize(n);
            const auto first = key.find_first_not_of(L" \r\n\t");
            if (first != key.npos) return winrt::to_string(key.substr(first, key.find_last_not_of(L" \r\n\t") - first + 1));
        }
    }
    std::ifstream in(data / L"spinorama-api-key.txt");
    std::string token;
    in >> token;
    return token;
}

void checkSpeakers(Availability& available, const fs::path& data)
{
    const auto key = spinoramaKey(data);
    available.demo = key.empty();
    const auto names = curl(available.demo ? L"https://api.spinorama.org/demo/v1/speakers" :
                                             L"https://api.spinorama.org/v1/speakers", key);
    JsonArray api{nullptr};
    if (!JsonArray::TryParse(names, api) || (available.api = strings(api)).empty()) return;
    available.compact = mirrorFiles(curl(L"https://api.github.com/repos/ovska/spin/git/trees/claude/spin-loudspeaker-viewer-10ffhm:public/data"), L".spb");
    if (available.compact.empty()) return;
    available.archives = mirrorFiles(curl(L"https://api.github.com/repos/alankila/spinorama-html/git/trees/main:measurements?recursive=1"), L".zip");
}
} // namespace

Sources headphoneSources(std::wstring_view listing)
{
    Sources sources;
    bool index = false;
    const auto nodes = tree(listing);
    if (!nodes) return {};
    for (const auto& item : nodes) {
        const auto node = item.GetObject();
        const auto path = node.GetNamedString(L"path");
        const auto type = node.GetNamedString(L"type");
        if (type == L"blob") {
            if (path == L"INDEX.md") index = true;
            continue;
        }
        const std::wstring sha{node.GetNamedString(L"sha")};
        if (type != L"tree" || path.empty() || sha.size() != 40 || sha.find_first_not_of(L"0123456789abcdef") != sha.npos)
            return {};
        sources.emplace(path, sha);
    }
    if (!index) return {};
    return sources;
}

namespace {
template<class F> bool eachFile(std::wstring_view listing, F visit)
{
    const auto files = tree(listing);
    if (!files) return false;
    for (const auto& item : files) {
        const auto file = item.GetObject();
        const auto type = file.GetNamedString(L"type");
        if (type == L"tree") continue;
        if (type != L"blob") return false;
        const auto path = file.GetNamedString(L"path");
        if (path.empty()) return false;
        if (file.GetNamedNumber(L"size") > 0) visit(std::wstring_view(path));
    }
    return true;
}
} // namespace

Paths mirrorFiles(std::wstring_view listing, std::wstring_view suffix)
{
    Paths paths;
    if (!eachFile(listing, [&](std::wstring_view path) {
        if (path.ends_with(suffix)) paths.emplace(path);
    })) return {};
    return paths;
}

std::optional<Paths> headphoneFolders(std::wstring_view listing)
{
    Paths csv, filters;
    if (!eachFile(listing, [&](std::wstring_view path) {
        const auto slash = path.rfind(L'/');
        if (slash == path.npos) return;
        const auto folder = path.substr(0, slash);
        const auto model = folder.substr(folder.rfind(L'/') + 1);
        auto file = path.substr(slash + 1);
        if (!file.starts_with(model)) return;
        file.remove_prefix(model.size());
        if (file == L".csv") csv.emplace(folder);
        else if (file == L" ParametricEQ.txt") filters.emplace(folder);
    })) return std::nullopt;
    std::erase_if(csv, [&](const auto& folder) { return !filters.contains(folder); });
    return csv;
}

bool Availability::headphone(const std::wstring& id) const
{
    if (headphones.empty()) return true;
    const auto slash = id.find(L'/');
    if (slash == id.npos) return true;
    const auto source = headphones.find(id.substr(0, slash));
    return source != headphones.end() && (!source->second || source->second->contains(id.substr(slash + 1)));
}

bool Availability::speaker(const std::wstring& name, const std::wstring& measurement, bool measuredByAsr) const
{
    if (api.empty() || compact.empty() || archives.empty()) return true;
    // Spinorama's public demo lists only ASR measurements; personal keys
    // cover the authenticated listing regardless of measurement origin.
    if ((!demo || measuredByAsr) && api.contains(name)) return true;
    if (archives.contains(name + L"/" + measurement + L".zip")) return true;
    // Same ASCII slug as the backend's speaker_curve_ovska_url.
    std::wstring slug;
    bool dash = false;
    for (wchar_t ch : name) {
        if (ch >= L'A' && ch <= L'Z') ch += L'a' - L'A';
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9')) {
            if (dash && !slug.empty()) slug += L'-';
            slug += ch;
            dash = false;
        } else dash = true;
    }
    return compact.contains(slug + L".spb");
}

Availability check(const fs::path& data, bool speaker)
{
    Availability available;
    try {
        if (speaker) checkSpeakers(available, data);
        else checkHeadphones(available, data);
    } catch (const winrt::hresult_error&) {
        // Invalid responses provide no evidence about the remaining sources.
    } catch (const std::runtime_error&) {
        // A read-only cache must not invalidate a completed online check.
    }
    std::error_code ec;
    const auto folder = data / (speaker ? L"speaker-curves" : L"headphone-curves") / L"curves";
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) available.cached.insert(it->path().filename().native());
    }
    return available;
}
} // namespace correction_probe

// SPDX-License-Identifier: GPL-2.0-or-later
#include "routing_setup.h"
#include "app_routing.h"
#include "setup/diagnostics.h"
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace lyra::detail {
namespace {
bool containsIgnoreCase(std::wstring_view text, std::wstring_view needle)
{
    if (needle.empty() || text.size() < needle.size()) return false;
    for (size_t index = 0; index + needle.size() <= text.size(); ++index) {
        if (_wcsnicmp(text.data() + index, needle.data(), needle.size()) == 0) return true;
    }
    return false;
}

bool equalsIgnoreCase(std::wstring_view text, std::wstring_view value)
{
    return text.size() == value.size() && _wcsnicmp(text.data(), value.data(), value.size()) == 0;
}

bool tokenIgnoreCase(std::wstring_view text, std::wstring_view token)
{
    for (size_t start = 0; start <= text.size();) {
        const size_t end = text.find(L'\0', start);
        const size_t length = (end == std::wstring_view::npos ? text.size() : end) - start;
        if (equalsIgnoreCase(text.substr(start, length), token)) return true;
        if (end == std::wstring_view::npos) break;
        start = end + 1;
    }
    return false;
}
}

bool standardCableIdentity(std::wstring_view service, std::wstring_view description,
                           std::wstring_view hardwareIds)
{
    return containsIgnoreCase(description, L"VB-Audio Virtual Cable") ||
           tokenIgnoreCase(hardwareIds, L"VBAudioVACWDM") ||
           equalsIgnoreCase(service, L"VBAudioVACMME");
}
}

namespace lyra::routing {
namespace {
namespace fs = std::filesystem;

constexpr wchar_t host[] = L"download.vb-audio.com";
constexpr wchar_t path[] = L"/Download_CABLE/VBCABLE_Driver_Pack46.zip";
constexpr wchar_t packageName[] = L"VBCABLE_Driver_Pack46.zip";
constexpr char packageHash[] = "bc44e8974191a5a2427d6c979e2dab08dbb09925f3f435dfa2f0ba3e45b6eb90";
constexpr wchar_t uninstallKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}";
constexpr wchar_t cableEnumKey[] = L"SYSTEM\\CurrentControlSet\\Enum\\ROOT\\MEDIA";
constexpr ULONGLONG setupTimeout = 10 * 60 * 1000;

struct Internet {
    HINTERNET value = nullptr;
    ~Internet() { if (value) WinHttpCloseHandle(value); }
};

struct Process {
    HANDLE value = nullptr;
    ~Process() { if (value) CloseHandle(value); }
};

struct TempFolder {
    fs::path path;
    ~TempFolder()
    {
        if (path.empty()) return;
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

struct PartialFile {
    fs::path path;
    bool keep = false;
    ~PartialFile()
    {
        if (keep || path.empty()) return;
        std::error_code ignored;
        fs::remove(path, ignored);
    }
};

std::wstring systemError(const wchar_t* action, DWORD code)
{
    return setup::windowsError(action, code);
}

std::wstring registryString(HKEY key, const wchar_t* name)
{
    DWORD type = 0, size = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ && type != REG_MULTI_SZ) ||
        size < sizeof(wchar_t) || size > 64 * 1024) return {};
    std::wstring value(size / sizeof(wchar_t), L'\0');
    DWORD actual = size;
    if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(value.data()), &actual) != ERROR_SUCCESS)
        return {};
    value.resize(actual / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    return value;
}

bool standardCableDevicePresent()
{
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, cableEnumKey, 0, KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS)
        return false;
    bool found = false;
    for (DWORD index = 0; !found; ++index) {
        wchar_t name[256]{};
        DWORD length = static_cast<DWORD>(std::size(name));
        const auto status = RegEnumKeyExW(root, index, name, &length, nullptr, nullptr, nullptr, nullptr);
        if (status == ERROR_NO_MORE_ITEMS) break;
        if (status != ERROR_SUCCESS) break;
        const std::wstring path = std::wstring(cableEnumKey) + L"\\" + name;
        HKEY device = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &device) != ERROR_SUCCESS)
            continue;
        const auto service = registryString(device, L"Service");
        const auto description = registryString(device, L"DeviceDesc");
        const auto hardware = registryString(device, L"HardwareID");
        RegCloseKey(device);
        if (lyra::detail::standardCableIdentity(service, description, hardware)) found = true;
    }
    RegCloseKey(root);
    return found;
}

fs::path cacheFolder()
{
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) || !raw) return {};
    fs::path folder = fs::path(raw) / L"Lyra EQ" / L"routing";
    CoTaskMemFree(raw);
    return folder;
}

fs::path bundledPackage()
{
    wchar_t exe[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (!length || length >= std::size(exe)) return {};
    const fs::path directory = fs::path(exe).parent_path();
    for (const auto& candidate : {
             directory / packageName,
             directory / L"routing" / packageName,
             directory / L"assets" / L"routing" / packageName}) {
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

bool sha256(const fs::path& file, std::string& hex)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    DWORD objectSize = 0, hashSize = 0, result = 0;
    const bool sized = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize),
                                         sizeof objectSize, &result, 0) >= 0 &&
                       BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashSize),
                                         sizeof hashSize, &result, 0) >= 0;
    BCRYPT_HASH_HANDLE handle = nullptr;
    std::vector<UCHAR> object, digest;
    if (sized) {
        object.resize(objectSize);
        digest.resize(hashSize);
    }
    bool ok = sized && BCryptCreateHash(algorithm, &handle, object.data(), objectSize, nullptr, 0, 0) >= 0;
    std::ifstream input(file, std::ios::binary);
    std::vector<UCHAR> buffer(64 * 1024);
    while (ok && input) {
        input.read(reinterpret_cast<char*>(buffer.data()), buffer.size());
        const auto count = input.gcount();
        if (count > 0) ok = BCryptHashData(handle, buffer.data(), static_cast<ULONG>(count), 0) >= 0;
    }
    if (ok && (input.bad() || (!input.eof() && input.fail()))) ok = false;
    if (ok) ok = BCryptFinishHash(handle, digest.data(), hashSize, 0) >= 0;
    if (handle) BCryptDestroyHash(handle);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return false;
    static constexpr char digits[] = "0123456789abcdef";
    hex.resize(hashSize * 2);
    for (size_t i = 0; i < hashSize; ++i) {
        hex[2 * i] = digits[digest[i] >> 4];
        hex[2 * i + 1] = digits[digest[i] & 0x0f];
    }
    return true;
}

std::wstring download(const fs::path& target)
{
    std::error_code ec;
    fs::create_directories(target.parent_path(), ec);
    if (ec) return L"Could not create the VB-CABLE download folder. Check free disk space and retry.";
    PartialFile part{target.native() + L".part"};
    fs::remove(part.path, ec);
    Internet session{WinHttpOpen(L"Lyra Desk/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value)
        return systemError(L"Could not open a connection to vb-audio.com.", GetLastError());
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(session.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    WinHttpSetTimeouts(session.value, 15000, 15000, 30000, 30000);
    Internet connect{WinHttpConnect(session.value, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connect.value)
        return systemError(L"Could not connect to vb-audio.com.", GetLastError());
    Internet request{WinHttpOpenRequest(connect.value, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request.value)
        return systemError(L"Could not request the VB-CABLE package.", GetLastError());
    if (!WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.value, nullptr))
        return systemError(L"Could not download VB-CABLE from vb-audio.com. Check your connection and retry.",
                           GetLastError());
    DWORD status = 0, statusSize = sizeof status;
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                             WINHTTP_NO_HEADER_INDEX) || status != 200)
        return L"VB-CABLE download failed (HTTP " + std::to_wstring(status) + L").";
    std::ofstream output(part.path, std::ios::binary);
    if (!output)
        return L"Could not save VB-CABLE setup. Check free disk space and retry.";
    std::vector<BYTE> buffer(64 * 1024);
    ULONGLONG total = 0;
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.value, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
            return systemError(L"VB-CABLE download timed out. Check your connection and retry.", GetLastError());
        if (!read) break;
        total += read;
        if (total > 64ULL * 1024 * 1024)
            return L"VB-CABLE download was unexpectedly large. No installer was started.";
        output.write(reinterpret_cast<const char*>(buffer.data()), read);
        if (!output)
            return L"Could not save VB-CABLE setup. Check free disk space and retry.";
    }
    output.close();
    if (!output) return L"Could not save VB-CABLE setup. Check free disk space and retry.";
    fs::rename(part.path, target, ec);
    if (ec) {
        fs::remove(target, ec);
        ec.clear();
        fs::rename(part.path, target, ec);
        if (ec) return L"Could not save VB-CABLE setup. Check free disk space and retry.";
    }
    part.keep = true;
    return {};
}

std::wstring extract(const fs::path& archive, const fs::path& folder)
{
    wchar_t system[MAX_PATH];
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return systemError(L"Could not locate Windows system tools.", GetLastError());
    const fs::path tar = fs::path(system) / L"tar.exe";
    if (!fs::exists(tar))
        return L"Windows tar is unavailable. Cannot extract VB-CABLE setup.";
    std::wstring command = L"\"" + tar.native() + L"\" -xf \"" + archive.native() +
                           L"\" -C \"" + folder.native() + L"\"";
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(tar.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return systemError(L"Could not extract VB-CABLE setup.", GetLastError());
    const DWORD wait = WaitForSingleObject(process.hProcess, 120000);
    DWORD code = 0;
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
        code = ERROR_TIMEOUT;
    } else if (!GetExitCodeProcess(process.hProcess, &code)) {
        code = GetLastError();
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (wait == WAIT_TIMEOUT) return L"Extracting VB-CABLE setup timed out.";
    if (code != 0) return L"Could not extract VB-CABLE setup (exit code " + std::to_wstring(code) + L").";
    return {};
}

InstallResult runSetup(const fs::path& folder)
{
    const fs::path setup = folder / L"VBCABLE_Setup_x64.exe";
    if (!fs::exists(setup))
        return {false, L"VB-CABLE setup program is missing from the downloaded package."};
    SHELLEXECUTEINFOW run{sizeof run};
    run.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    run.lpVerb = L"runas";
    run.lpFile = setup.c_str();
    run.lpParameters = L"-i -h";
    run.lpDirectory = folder.c_str();
    run.nShow = SW_HIDE;
    if (!ShellExecuteExW(&run)) {
        const DWORD code = GetLastError();
        if (code == ERROR_CANCELLED) return {false, L"VB-CABLE installation was cancelled."};
        return {false, systemError(L"Could not start VB-CABLE setup.", code)};
    }
    Process process{run.hProcess};
    if (!process.value) return {false, L"VB-CABLE setup did not start."};
    const DWORD wait = WaitForSingleObject(process.value, setupTimeout);
    if (wait == WAIT_TIMEOUT) {
        TerminateProcess(process.value, 1);
        WaitForSingleObject(process.value, 5000);
        return {false, L"VB-CABLE setup timed out."};
    }
    DWORD code = 0;
    if (!GetExitCodeProcess(process.value, &code))
        return {false, systemError(L"Could not read the VB-CABLE setup result.", GetLastError())};
    if (code == ERROR_SUCCESS_REBOOT_REQUIRED) return {true, {}};
    if (code != 0 && !installed())
        return {false, L"VB-CABLE setup failed (exit code " + std::to_wstring(code) + L")."};
    for (int attempt = 0; attempt < 20 && !installed(); ++attempt) Sleep(250);
    if (!installed())
        return {false, L"VB-CABLE setup finished, but Windows did not register the driver. Restart Windows and retry."};
    return {false, {}};
}
}

bool installed()
{
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (DWORD view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
            HKEY key = nullptr;
            if (RegOpenKeyExW(root, uninstallKey, 0, KEY_READ | view, &key) == ERROR_SUCCESS) {
                RegCloseKey(key);
                return true;
            }
        }
    }
    return standardCableDevicePresent();
}

InstallResult install()
{
    if (installed()) return {};
    std::error_code ec;
    fs::path archive = bundledPackage();
    bool verified = false;
    if (!archive.empty()) {
        std::string hex;
        if (sha256(archive, hex) && hex == packageHash) verified = true;
        else archive.clear();
    }
    if (!verified) {
        const fs::path cache = cacheFolder();
        if (cache.empty()) return {false, L"Could not locate the local application data folder."};
        fs::create_directories(cache, ec);
        if (ec) return {false, L"Could not create the VB-CABLE download folder. Check free disk space and retry."};
        archive = cache / packageName;
        if (fs::exists(archive, ec)) {
            std::string hex;
            if (sha256(archive, hex) && hex == packageHash) verified = true;
            else fs::remove(archive, ec);
        }
        if (!verified) {
            if (auto error = download(archive); !error.empty()) return {false, error};
            std::string hex;
            if (!sha256(archive, hex) || hex != packageHash) {
                fs::remove(archive, ec);
                return {false, L"VB-CABLE setup failed SHA-256 verification. No installer was started."};
            }
        }
    }
    GUID guid{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name, 40))
        return {false, L"Could not create a temporary folder for VB-CABLE setup."};
    wchar_t temp[MAX_PATH];
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    if (!length || length >= MAX_PATH)
        return {false, systemError(L"Could not locate the temporary folder.", GetLastError())};
    TempFolder folder{fs::path(temp) / (std::wstring(L"LyraRouting-") + name)};
    if (!CreateDirectoryW(folder.path.c_str(), nullptr))
        return {false, systemError(L"Could not create a temporary folder for VB-CABLE setup.", GetLastError())};
    if (auto error = extract(archive, folder.path); !error.empty()) return {false, error};
    AudioDefaults defaults;
    if (!defaults.capture())
        return {false,L"Could not read Windows playback and recording defaults. Check Windows Audio before installing VB-CABLE."};
    auto result = runSetup(folder.path);
    if (!result.error.empty() && !installed()) return result;

    // Driver registration can finish before the MMDevice endpoints appear.
    auto active = scanEndpoints();
    for (int attempt=0; attempt<20 && !result.reboot; ++attempt) {
        const Path pair(active.playback,active.inputs,{});
        if (pair.music && pair.capture) break;
        Sleep(250);
        active = scanEndpoints();
    }
    if (!defaults.restoreAfterCableInstall(active))
        result.error = L"VB-CABLE setup changed audio devices. Check your default playback, recording and communications devices in Windows Sound settings before turning on routing.";
    return result;
}
}

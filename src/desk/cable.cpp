// SPDX-License-Identifier: GPL-2.0-or-later
#include "routing_setup.h"
#include "live_config.h"
#include <windows.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <cwchar>
#include <iterator>

namespace lyra {
namespace {
bool equals(std::wstring_view text, std::wstring_view value)
{
    return text.size() == value.size() && !_wcsnicmp(text.data(), value.data(), value.size());
}

bool standardHardware(std::wstring_view ids)
{
    while (!ids.empty()) {
        const auto end = ids.find(L'\0');
        if (equals(ids.substr(0, end), L"VBAudioVACWDM")) return true;
        if (end == ids.npos) break;
        ids.remove_prefix(end + 1);
    }
    return false;
}
}

bool detail::standardCableIdentity(std::wstring_view service, std::wstring_view description,
                                   std::wstring_view hardwareIds)
{
    if (equals(service, L"VBAudioVACMME") || standardHardware(hardwareIds)) return true;
    if (!service.empty() || !hardwareIds.empty()) return false;
    // Windows may prefix the localized device name with an indirect INF string.
    const auto separator = description.rfind(L';');
    if (separator != description.npos) description.remove_prefix(separator + 1);
    return equals(description, L"VB-Audio Virtual Cable");
}

namespace routing {
namespace {
constexpr wchar_t marker[] = L"InstalledVBCable";
constexpr wchar_t vendorKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}";

struct Cable {
    bool present = false, uncertain = false;
    std::wstring instance;

    // ROOT\\MEDIA indices are reusable. Bind provenance to this particular
    // driver installation, never just the service name or device number.
    std::wstring identity()
    {
        if (uncertain || instance.empty()) return {};
        DEVINST node;
        if (CM_Locate_DevNodeW(&node, instance.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return {};
        ULONGLONG installed = 0;
        ULONG size = sizeof installed;
        DEVPROPTYPE type;
        if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_InstallDate, &type,
                reinterpret_cast<PBYTE>(&installed), &size, 0) != CR_SUCCESS ||
            type != DEVPROP_TYPE_FILETIME || size != sizeof installed || !installed) return {};
        return instance + L"@" + std::to_wstring(installed);
    }
};

bool missing(LSTATUS result)
{
    return result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
}

std::wstring_view registryString(HKEY device, const wchar_t* name, wchar_t (&value)[512], bool& uncertain)
{
    DWORD size = sizeof value;
    const auto result = RegGetValueW(device, nullptr, name, RRF_RT_REG_SZ | RRF_RT_REG_MULTI_SZ,
                                     nullptr, value, &size);
    if (missing(result)) return {};
    if (result != ERROR_SUCCESS) { uncertain = true; return {}; }
    size_t length = size / sizeof(wchar_t);
    while (length && !value[length - 1]) --length;
    return {value, length};
}

Cable inspect()
{
    Cable cable;
    HKEY media;
    const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Enum\\ROOT\\MEDIA",
                                      0, KEY_ENUMERATE_SUB_KEYS, &media);
    if (opened == ERROR_SUCCESS) {
        for (DWORD index = 0;; ++index) {
            wchar_t name[256];
            DWORD size = static_cast<DWORD>(std::size(name));
            const auto status = RegEnumKeyExW(media, index, name, &size, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS) break;
            if (status != ERROR_SUCCESS) { cable.uncertain = true; break; }
            HKEY device;
            if (RegOpenKeyExW(media, name, 0, KEY_QUERY_VALUE, &device) != ERROR_SUCCESS) {
                cable.uncertain = true;
                continue;
            }
            wchar_t services[512], ids[512], names[512];
            const auto service = registryString(device, L"Service", services, cable.uncertain);
            const auto hardware = registryString(device, L"HardwareID", ids, cable.uncertain);
            const auto description = service.empty() && hardware.empty() ?
                registryString(device, L"DeviceDesc", names, cable.uncertain) : std::wstring_view{};
            RegCloseKey(device);
            if (!detail::standardCableIdentity(service, description, hardware)) continue;
            if (cable.present) { cable.uncertain = true; break; }
            cable.present = true;
            if (equals(service, L"VBAudioVACMME") && standardHardware(hardware))
                cable.instance = std::wstring(L"ROOT\\MEDIA\\") + name;
        }
        RegCloseKey(media);
    } else if (!missing(opened)) cable.uncertain = true;
    if (cable.present) return cable;

    auto registered = [&](HKEY root, const wchar_t* path, REGSAM view) {
        HKEY key;
        const auto status = RegOpenKeyExW(root, path, 0, KEY_QUERY_VALUE | view, &key);
        if (status == ERROR_SUCCESS) { RegCloseKey(key); return true; }
        if (!missing(status)) cable.uncertain = true;
        return false;
    };
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        for (DWORD view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
            if (registered(root, vendorKey, view)) { cable.present = true; return cable; }
        }
    }
    cable.present = registered(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\VBAudioVACMME", 0);
    return cable;
}
}

bool installed()
{
    return inspect().present;
}

CableStatus cableStatus()
{
    auto cable = inspect();
    if (!cable.present) return cable.uncertain ? CableStatus::Unknown : CableStatus::Missing;
    wchar_t saved[256];
    DWORD size = sizeof saved;
    if (RegGetValueW(HKEY_CURRENT_USER, live::uninstallKey, marker, RRF_RT_REG_SZ,
                     nullptr, saved, &size) == ERROR_SUCCESS && saved[0] && cable.identity() == saved)
        return CableStatus::LyraInstalled;
    return CableStatus::Existing;
}

void recordCableInstall()
{
    const auto id = inspect().identity();
    if (id.empty()) return;
    // A portable Desk must not claim a driver on behalf of an installed copy.
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, live::uninstallKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    wchar_t directory[32768], image[32768];
    DWORD size = sizeof directory;
    const auto length = GetModuleFileNameW(nullptr, image, static_cast<DWORD>(std::size(image)));
    if (length && length < std::size(image) &&
        RegGetValueW(key, nullptr, L"InstallLocation", RRF_RT_REG_SZ, nullptr, directory, &size) == ERROR_SUCCESS &&
        !_wcsicmp((std::filesystem::path(directory) / L"LyraDesk.exe").c_str(), image)) {
        // Failure to save provenance simply defaults to keeping the driver.
        RegSetValueExW(key, marker, 0, REG_SZ, reinterpret_cast<const BYTE*>(id.c_str()),
                       static_cast<DWORD>((id.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(key);
}
}
}

// SPDX-License-Identifier: GPL-2.0-or-later
#include "live_config.h"
#include "managed_impulses.h"
#include <objbase.h>
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <fstream>
#include <algorithm>

namespace live {
namespace {
constexpr char marker[] = "# Lyra Desk live routing v1";
fs::path configPath(const fs::path& dir)
{
    return configOverride.empty() ? dir/L"config.txt" : configOverride;
}

bool managed(const fs::path& target)
{
    if (!fs::exists(target)) return false;
    std::ifstream in(target,std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read Equalizer APO config.txt");
    char prefix[sizeof marker]{};
    return in.read(prefix,sizeof marker-1) && std::string_view(prefix)==marker;
}
}

fs::path configDirectory()
{
    if (!configOverride.empty()) return configOverride.parent_path();
    wchar_t path[32768];
    DWORD bytes = sizeof path;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\EqualizerAPO",L"ConfigPath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,
                      nullptr,path,&bytes)!=ERROR_SUCCESS || !fs::path(path).is_absolute()) return {};
    return path;
}

bool roomCapable(const fs::path& driver)
{
    // Only Desk-owned drivers are checked. Match the exact payload without
    // requiring any Desk-specific resources in the audio processor.
    std::ifstream input(driver,std::ios::binary|std::ios::ate);
    if (input.tellg()!=LYRA_DRIVER_SIZE) return false;
    std::vector<unsigned char> bytes(LYRA_DRIVER_SIZE);
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return false;
    unsigned char hash[32];
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes.data(),LYRA_DRIVER_SIZE,hash,sizeof hash)<0) return false;
    constexpr char hex[] = "0123456789abcdef";
    const char* expected = LYRA_DRIVER_HASH;
    for (auto byte : hash)
        if (*expected++!=hex[byte>>4] || *expected++!=hex[byte&15]) return false;
    return true;
}

bool roomUpdateRequired()
{
    DWORD owns = 0, bytes = sizeof owns;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\LyraDeskAudio",L"OwnsEngine",RRF_RT_REG_DWORD,
                     nullptr,&owns,&bytes)!=ERROR_SUCCESS || owns!=1) return false;
    wchar_t folder[32768];
    bytes = sizeof folder;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\EqualizerAPO",L"InstallPath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,
                     nullptr,folder,&bytes)!=ERROR_SUCCESS || !fs::path(folder).is_absolute()) return false;
    return !roomCapable(fs::path(folder)/L"EqualizerAPO.dll");
}

bool owned(const std::wstring& guid)
{
    std::wstring key = L"SOFTWARE\\LyraDeskAudio";
    if (!guid.empty()) key += L"\\"+guid;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,key.c_str(),0,KEY_READ,&k)!=ERROR_SUCCESS) return false;
    DWORD count = 0;
    RegQueryInfoKeyW(k,nullptr,nullptr,nullptr,&count,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);
    RegCloseKey(k);
    return !guid.empty() || count!=0;
}

void writeAtomic(const fs::path& path,const std::string& text)
{
    auto temp = path;
    temp += L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    const auto handle = CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write to the configuration folder. Check permissions.");
    DWORD written = 0;
    const bool ok = WriteFile(handle,text.data(),DWORD(text.size()),&written,nullptr) && written==text.size();
    CloseHandle(handle);
    if (!ok || !MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Could not publish the configuration. Check disk space and file access.");
    }
}

void configure(const fs::path& dir, const std::vector<std::wstring>& devices, const std::string& processing, bool claim)
{
    if (dir.empty() || devices.empty()) throw std::runtime_error("No active Equalizer APO output.");
    const auto target = configPath(dir), original = fs::path(target.wstring()+L".lyra-desk-original");
    const bool existing = managed(target);
    if (!existing && !claim) throw std::runtime_error("APO configuration changed outside Desk. Select the output again to reconnect.");
    if (existing && !fs::exists(original)) throw std::runtime_error("Original APO configuration is missing. Restore it before editing.");
    std::string config = std::string(marker)+"\r\nEval: LyraDeskSelected = 0\r\nDevice: ";
    for (const auto& guid : devices) {
        GUID parsed;
        if (guid.size()!=38 || FAILED(CLSIDFromString(guid.c_str(),&parsed))) throw std::runtime_error("Invalid output identifier.");
        config.append(guid.begin(),guid.end());
        config += "; ";
    }
    // Device is matched by APO itself, so GUID case and pre/post mix spelling
    // cannot make a selected endpoint run both the old and new signal chains.
    config += "\r\nEval: LyraDeskSelected = 1\r\nDevice: all\r\nIf: LyraDeskSelected == 0\r\n"
              "Include: "+original.filename().u8string()+"\r\nEndIf:\r\n";
    config += processing;
    // Moving the listener updates Studio's shared parameters. Don't restart
    // the filter (or cut off a reverb tail) for an unchanged APO circuit.
    if (existing && fs::file_size(target)==config.size()) {
        std::ifstream current(target,std::ios::binary);
        using Reader = std::istreambuf_iterator<char>;
        if (std::equal(config.begin(),config.end(),Reader(current),Reader())) return;
    }
    if (!existing) {
        if (fs::exists(original)) throw std::runtime_error("An earlier Desk backup exists. Preserve it before reconnecting.");
        if (fs::exists(target)) {
            if (!CopyFileW(target.c_str(),original.c_str(),TRUE)) throw std::runtime_error("Could not back up the existing APO config.");
        } else writeAtomic(original,"");
    }
    try { writeAtomic(target,config); }
    catch (...) { if (!existing) DeleteFileW(original.c_str()); throw; }
}

void restore(const fs::path& dir)
{
    if (dir.empty()) return;
    const auto target = configPath(dir);
    if (!managed(target)) return;
    const auto responses = configOverride.empty() ? managedImpulses(dir) : std::vector<fs::path>{};
    if (!MoveFileExW((target.wstring()+L".lyra-desk-original").c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Could not restore the previous Equalizer APO config.");
    for (const auto& file : responses) DeleteFileW(file.c_str());
}

void removeDriver(const fs::path& folder)
{
    if (!owned()) return;
    const auto exe = folder/L"LyraLive.exe";
    SHELLEXECUTEINFOW request{sizeof request};
    request.fMask = SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC;
    request.lpVerb = L"runas";
    request.lpFile = exe.c_str();
    request.lpParameters = L"--detach-all";
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) {
        const auto code = GetLastError();
        if (code==ERROR_CANCELLED) throw std::runtime_error("Audio removal was cancelled. Desk is still installed.");
        throw std::system_error(code,std::system_category(),"Could not start LyraLive.exe to remove the audio driver");
    }
    WaitForSingleObject(request.hProcess,INFINITE);
    DWORD result = 1;
    GetExitCodeProcess(request.hProcess,&result);
    CloseHandle(request.hProcess);
    if (result==ERROR_CANCELLED) throw std::runtime_error("Audio removal was cancelled. Desk is still installed.");
    if (result && result!=ERROR_SUCCESS_REBOOT_REQUIRED)
        throw std::runtime_error("Audio removal failed (LyraLive.exe exit code "+std::to_string(result)+"). Desk is still installed.");
}
}

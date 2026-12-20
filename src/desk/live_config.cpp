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

// An existing APO or editor may briefly hold the old snapshot without
// FILE_SHARE_DELETE. Never truncate the active config or discard its backup.
DWORD replaceFile(const fs::path& source,const fs::path& target)
{
    for (DWORD delay=5;;delay*=2) {
        if (MoveFileExW(source.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            return ERROR_SUCCESS;
        const auto error = GetLastError();
        if ((error!=ERROR_SHARING_VIOLATION && error!=ERROR_ACCESS_DENIED) || delay>160) return error;
        Sleep(delay);
    }
}

bool managed(const fs::path& target)
{
    if (!fs::exists(target)) return false;
    std::ifstream in(target,std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read Equalizer APO config.txt");
    char prefix[sizeof marker]{};
    return in.read(prefix,sizeof marker-1) && std::string_view(prefix)==marker;
}

bool policyStoreHasCable()
{
    HKEY root{};
    constexpr wchar_t store[] = L"Software\\Microsoft\\Internet Explorer\\LowRegistry\\Audio\\PolicyConfig\\PropertyStore";
    if (RegOpenKeyExW(HKEY_CURRENT_USER,store,0,KEY_READ,&root)!=ERROR_SUCCESS) return false;
    bool found = false;
    for (DWORD index=0; !found; ++index) {
        wchar_t name[256]{};
        DWORD length = 256;
        const auto status = RegEnumKeyExW(root,index,name,&length,nullptr,nullptr,nullptr,nullptr);
        if (status==ERROR_NO_MORE_ITEMS) break;
        if (status!=ERROR_SUCCESS) break;
        HKEY key{};
        if (RegOpenKeyExW(root,name,0,KEY_READ,&key)!=ERROR_SUCCESS) continue;
        for (DWORD valueIndex=0; !found; ++valueIndex) {
            wchar_t valueName[512]{};
            DWORD valueNameLength = 512;
            DWORD type = 0;
            DWORD size = 0;
            const auto valueStatus = RegEnumValueW(key,valueIndex,valueName,&valueNameLength,nullptr,&type,nullptr,&size);
            if (valueStatus==ERROR_NO_MORE_ITEMS) break;
            if (valueStatus!=ERROR_SUCCESS && valueStatus!=ERROR_MORE_DATA) break;
            if (type!=REG_SZ && type!=REG_EXPAND_SZ && type!=REG_MULTI_SZ) continue;
            std::wstring data(size/2,L'\0');
            DWORD actual = size;
            valueNameLength = 512;
            if (RegEnumValueW(key,valueIndex,valueName,&valueNameLength,nullptr,&type,
                reinterpret_cast<BYTE*>(data.data()),&actual)!=ERROR_SUCCESS) continue;
            data.resize(actual/2);
            if (!data.empty()) CharLowerBuffW(data.data(),static_cast<DWORD>(data.size()));
            if (data.find(L"vbaudiovacwdm")!=std::wstring::npos || data.find(L"vb-audio")!=std::wstring::npos) found = true;
        }
        RegCloseKey(key);
    }
    RegCloseKey(root);
    return found;
}

bool routingLeftovers()
{
    if (policyStoreHasCable()) return true;
    constexpr const wchar_t* keys[] = {
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}",
        L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}",
        L"SYSTEM\\CurrentControlSet\\Services\\VBAudioVACMME",
        L"SOFTWARE\\VB-Audio\\Cable",
        L"SOFTWARE\\VB-Audio",
        L"SOFTWARE\\WOW6432Node\\VB-Audio",
        L"SYSTEM\\CurrentControlSet\\Control\\MediaCategories\\{B961F7FC-8C2D-4378-9DA3-5A3A89511B74}",
        L"SYSTEM\\CurrentControlSet\\Control\\MediaCategories\\{B961F7FD-8C2D-4378-9DA3-5A3A89511B74}",
        L"SYSTEM\\CurrentControlSet\\Control\\MediaCategories\\{B961F7FD-8C2D-4378-9DA3-5A3A89511B75}",
    };
    for (const auto* path : keys) {
        HKEY key{};
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,path,0,KEY_READ,&key)==ERROR_SUCCESS) {
            RegCloseKey(key);
            return true;
        }
    }
    for (const auto* variable : {L"ProgramFiles", L"ProgramFiles(x86)"}) {
        wchar_t base[MAX_PATH]{};
        const auto length = GetEnvironmentVariableW(variable,base,MAX_PATH);
        if (length && length<MAX_PATH && fs::is_directory(fs::path(base)/L"VB"/L"CABLE")) return true;
    }
    wchar_t windows[MAX_PATH]{};
    const auto windowsLength = GetEnvironmentVariableW(L"SystemRoot",windows,MAX_PATH);
    if (windowsLength && windowsLength<MAX_PATH) {
        std::error_code error;
        const auto repository = fs::path(windows)/L"System32"/L"DriverStore"/L"FileRepository";
        for (fs::directory_iterator entry(repository,error), end; !error && entry!=end; entry.increment(error)) {
            auto name = entry->path().filename().wstring();
            if (!name.empty()) CharLowerBuffW(name.data(),static_cast<DWORD>(name.size()));
            if (name.rfind(L"vbmmecable64_win10.inf_",0)==0 || name.rfind(L"vbaudio",0)==0) return true;
        }
    }
    return false;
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
    struct Entry { const wchar_t* name; DWORD size; const char* sha256; };
    static constexpr Entry files[] = {
#include "engine_files.inc"
    };
    if (_wcsicmp(driver.filename().c_str(),files[0].name)) return false;
    const auto dir = driver.parent_path();
    constexpr char hex[] = "0123456789abcdef";
    for (const auto& file : files) {
        std::ifstream input(dir/file.name,std::ios::binary|std::ios::ate);
        if (input.tellg()!=file.size) return false;
        BCRYPT_HASH_HANDLE handle = nullptr;
        if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&handle,nullptr,0,nullptr,0,0)<0) return false;
        struct Close { BCRYPT_HASH_HANDLE h; ~Close(){ BCryptDestroyHash(h); } } close{handle};
        unsigned char buffer[65536], hash[32];
        input.seekg(0);
        for (DWORD left=file.size;left;) {
            const DWORD n = std::min(left,DWORD(sizeof buffer));
            if (!input.read(reinterpret_cast<char*>(buffer),n) || BCryptHashData(handle,buffer,n,0)<0) return false;
            left -= n;
        }
        if (BCryptFinishHash(handle,hash,sizeof hash,0)<0) return false;
        const char* expected = file.sha256;
        for (auto byte : hash)
            if (*expected++!=hex[byte>>4] || *expected++!=hex[byte&15]) return false;
    }
    return true;
}

EngineStatus engineStatus()
{
    constexpr wchar_t key[] = L"SOFTWARE\\EqualizerAPO";
    auto path = [](const wchar_t* key, const wchar_t* name) -> fs::path {
        wchar_t text[32768];
        DWORD bytes = sizeof text;
        if (RegGetValueW(HKEY_LOCAL_MACHINE,key,name,RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,
                         nullptr,text,&bytes)!=ERROR_SUCCESS) return {};
        return text;
    };
    const auto folder = path(key,L"InstallPath");
    if (!folder.is_absolute()) return EngineStatus::Missing;
    const auto dll = folder/L"EqualizerAPO.dll";
    for (const auto* guid : {L"{EACD2258-FCAC-4FF4-B36D-419E924A6D79}",L"{EC1CC9CE-FAED-4822-828A-82A81A6F018F}"}) {
        const auto server = path((std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+guid+L"\\InprocServer32").c_str(),nullptr);
        if (_wcsicmp(server.c_str(),dll.c_str())) return EngineStatus::Update;
        const auto apo = std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\")+guid;
        HKEY registration;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,apo.c_str(),0,KEY_READ,&registration)!=ERROR_SUCCESS)
            return EngineStatus::Update;
        RegCloseKey(registration);
    }
    DWORD enabled = 0, bytes = sizeof enabled;
    std::error_code ignored;
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio",
                     L"DisableProtectedAudioDG",RRF_RT_REG_DWORD,nullptr,&enabled,&bytes)!=ERROR_SUCCESS ||
        enabled!=1 || !fs::is_directory(path(key,L"ConfigPath"),ignored)) return EngineStatus::Update;
    return roomCapable(dll) ? EngineStatus::Current : EngineStatus::Update;
}

bool roomUpdateRequired()
{
    return engineStatus()==EngineStatus::Update;
}

bool owned(const std::wstring& guid)
{
    std::wstring key = L"SOFTWARE\\LyraDeskAudio";
    if (!guid.empty()) key += L"\\"+guid;
    HKEY k;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,key.c_str(),0,KEY_READ,&k)!=ERROR_SUCCESS) return false;
    if (!guid.empty()) { RegCloseKey(k); return true; }
    DWORD count = 0;
    RegQueryInfoKeyW(k,nullptr,nullptr,nullptr,&count,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,nullptr);
    DWORD ownsEngine = 0, bytes = sizeof ownsEngine;
    RegGetValueW(k,nullptr,L"OwnsEngine",RRF_RT_REG_DWORD,nullptr,&ownsEngine,&bytes);
    const bool legacy = RegGetValueW(k,nullptr,L"LegacyBackup",RRF_RT_REG_SZ,nullptr,nullptr,nullptr)==ERROR_SUCCESS;
    RegCloseKey(k);
    return count!=0 || ownsEngine==1 || legacy;
}

void writeAtomic(const fs::path& path,const std::string& text)
{
    auto temp = path;
    temp += L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
    const auto handle = CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (handle==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write to the configuration folder. Check permissions.");
    DWORD written = 0;
    DWORD error = WriteFile(handle,text.data(),DWORD(text.size()),&written,nullptr) ? ERROR_SUCCESS : GetLastError();
    if (!error && written!=text.size()) error = ERROR_WRITE_FAULT;
    CloseHandle(handle);
    if (!error) error = replaceFile(temp,path);
    if (error) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("Could not publish the configuration (Windows error "+std::to_string(error)+"). Check disk space and file access.");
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
    if (replaceFile(target.wstring()+L".lyra-desk-original",target))
        throw std::runtime_error("Could not restore the previous Equalizer APO config.");
    for (const auto& file : responses) DeleteFileW(file.c_str());
}

void setupEngine(const fs::path& folder, bool removing)
{
    if (removing ? (!owned() && !routingLeftovers()) : engineStatus()==EngineStatus::Current) return;
    const auto exe = folder/L"LyraLive.exe";
    SHELLEXECUTEINFOW request{sizeof request};
    request.fMask = SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC;
    request.lpVerb = L"runas";
    request.lpFile = exe.c_str();
    request.lpParameters = removing ? L"--detach-all" : L"--ensure-engine";
    request.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&request)) {
        const auto code = GetLastError();
        if (code==ERROR_CANCELLED) throw std::runtime_error("Audio setup was cancelled. No app changes were saved.");
        throw std::system_error(code,std::system_category(),"Could not start LyraLive.exe for audio setup");
    }
    WaitForSingleObject(request.hProcess,INFINITE);
    DWORD result = 1;
    GetExitCodeProcess(request.hProcess,&result);
    CloseHandle(request.hProcess);
    if (result==ERROR_CANCELLED) throw std::runtime_error("Audio setup was cancelled. No app changes were saved.");
    if (result && result!=ERROR_SUCCESS_REBOOT_REQUIRED)
        throw std::runtime_error("Audio setup failed (LyraLive.exe exit code "+std::to_string(result)+"). No app changes were saved.");
}
}

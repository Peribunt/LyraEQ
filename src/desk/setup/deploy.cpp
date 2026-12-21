// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include "routing_setup.h"
#include <shlobj.h>
#include <wrl/client.h>
#include <system_error>
#include <vector>

namespace setup {
std::wstring describe(const wchar_t* operation,const std::exception& error)
{
    std::wstring report = std::wstring(L"Lyra Desk ")+releases::version+L" | "+operation+L"\n\n";
    if (auto failure = dynamic_cast<const Failure*>(&error)) return report+failure->reason;
    if (auto file = dynamic_cast<const fs::filesystem_error*>(&error)) {
        std::wstring action = L"File system operation failed.\n"+file->path1().native();
        if (!file->path2().empty()) action += L"\nTo: "+file->path2().native();
        return report+windowsError(action,file->code().value());
    }
    if (auto system = dynamic_cast<const std::system_error*>(&error))
        return report+fs::path(system->what()).wstring()+L"\nError code: "+std::to_wstring(system->code().value());
    return report+fs::path(error.what()).wstring();
}

namespace {
constexpr auto& keyName = live::uninstallKey;
struct File { int id; const wchar_t* name; };
constexpr File files[] = {
#include "payload.inc"
};

[[noreturn]] void fileFailure(DWORD code,const wchar_t* action,const fs::path& path)
{
    throw Failure(windowsError(std::wstring(action)+L"\n"+path.native(),code));
}

fs::path folder(REFKNOWNFOLDERID id,const wchar_t* action)
{
    PWSTR path = nullptr;
    require(SHGetKnownFolderPath(id,0,nullptr,&path),action);
    fs::path result(path);
    CoTaskMemFree(path);
    return result;
}

bool registered(const fs::path& directory)
{
    wchar_t location[32768];
    DWORD size = sizeof location;
    const auto status = RegGetValueW(HKEY_CURRENT_USER,keyName,L"InstallLocation",RRF_RT_REG_SZ,nullptr,location,&size);
    if (status==ERROR_FILE_NOT_FOUND) return false;
    if (status!=ERROR_SUCCESS) fileFailure(status,L"Could not read InstallLocation from the current user's registry.",keyName);
    if (directory!=location)
        throw Failure(L"The existing Lyra Desk registration points to another location.\nRegistered: "+
                      std::wstring(location)+L"\nExpected: "+directory.native());
    return true;
}

void registerApp(const Package& package, const std::wstring& playback)
{
    HKEY key;
    auto result = RegCreateKeyExW(HKEY_CURRENT_USER,keyName,0,nullptr,0,KEY_WRITE,nullptr,&key,nullptr);
    if (result!=ERROR_SUCCESS) fileFailure(result,L"Could not open the current user's uninstall registration.",keyName);
    struct Close { HKEY h; ~Close(){RegCloseKey(h);} } close{key};
    auto text = [&](const wchar_t* name, const std::wstring& value) {
        if (result==ERROR_SUCCESS) result = RegSetValueExW(key,name,0,REG_SZ,
            reinterpret_cast<const BYTE*>(value.c_str()),DWORD((value.size()+1)*sizeof(wchar_t)));
    };
    auto number = [&](const wchar_t* name, DWORD value) {
        if (result==ERROR_SUCCESS) result = RegSetValueExW(key,name,0,REG_DWORD,
            reinterpret_cast<const BYTE*>(&value),sizeof value);
    };
    text(L"DisplayName",title);
    text(L"Publisher",L"Lyra EQ");
    text(L"InstallLocation",package.directory.native());
    text(L"DisplayIcon",(package.directory/L"LyraDesk.exe").native());
    text(L"UninstallString",L"\""+(package.directory/L"Uninstall.exe").native()+L"\"");
    text(L"DisplayVersion",releases::version);
    number(L"EstimatedSize",(package.bytes+1023)/1024);
    number(L"NoModify",1);
    number(L"NoRepair",1);
    if (!playback.empty()) text(live::firstPlayback,playback);
    if (result!=ERROR_SUCCESS) {
        if (!package.installed) RegDeleteKeyW(HKEY_CURRENT_USER,keyName);
        fileFailure(result,L"Could not save the current user's uninstall registration.",keyName);
    }
}

// Never remove a shortcut the user has repointed to another program.
bool shortcut(const fs::path& path, const fs::path& directory, bool create)
{
    using Microsoft::WRL::ComPtr;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    require(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)),L"Initialize Windows shortcuts");
    require(link.As(&file),L"Open the Windows shortcut interface");
    const auto target = directory/L"LyraDesk.exe";
    if (!create) {
        wchar_t dest[MAX_PATH]{};
        return SUCCEEDED(file->Load(path.c_str(),STGM_READ)) &&
               SUCCEEDED(link->GetPath(dest,MAX_PATH,nullptr,SLGP_RAWPATH)) && !_wcsicmp(dest,target.c_str());
    }
    require(link->SetPath(target.c_str()),L"Set the shortcut target");
    require(link->SetWorkingDirectory(directory.c_str()),L"Set the shortcut working directory");
    require(link->SetDescription(title),L"Set the shortcut description");
    const auto result = file->Save(path.c_str(),TRUE);
    if (FAILED(result)) fileFailure(result,L"Could not save the shortcut.",path);
    return true;
}

HRSRC resource(const File& file)
{
    auto data = FindResourceW(nullptr,MAKEINTRESOURCEW(file.id),RT_RCDATA);
    if (!data || !SizeofResource(nullptr,data))
        throw Failure(std::wstring(L"Missing or empty installer component: ")+file.name+L". Download setup again.");
    return data;
}

void extract(const File& file, const fs::path& path)
{
    const auto data = resource(file);
    const auto loaded = LoadResource(nullptr,data);
    if (!loaded) fileFailure(GetLastError(),L"Could not load the embedded file.",file.name);
    const auto* bytes = LockResource(loaded);
    if (!bytes) throw Failure(std::wstring(L"Could not read the embedded file: ")+file.name);
    const auto size = SizeofResource(nullptr,data);
    HANDLE out = CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (out==INVALID_HANDLE_VALUE) fileFailure(GetLastError(),L"Could not create the staged file.",path);
    DWORD written = 0;
    const auto status = WriteFile(out,bytes,size,&written,nullptr) ? ERROR_SUCCESS : GetLastError();
    const auto closed = CloseHandle(out);
    if (status!=ERROR_SUCCESS) fileFailure(status,L"Could not write the staged file.",path);
    if (!closed) fileFailure(GetLastError(),L"Could not close the staged file.",path);
    if (written!=size) throw Failure(L"Incomplete write: "+path.native()+L"\nWrote "+std::to_wstring(written)+
                                    L" of "+std::to_wstring(size)+L" bytes. Check available disk space.");
}

// Portable and preview instances share the same window class. Only close
// windows owned by the installed executable, and wait for its DLLs to unload.
void closeInstalledDesk(const fs::path& app)
{
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr,window,L"LyraDesk",nullptr))) {
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(window,&pid)) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
        if (!process) continue;
        struct Close { HANDLE h; ~Close(){ CloseHandle(h); } } close{process};
        wchar_t image[32768];
        DWORD size = DWORD(std::size(image));
        if (!QueryFullProcessImageNameW(process,0,image,&size) ||
            CompareStringOrdinal(image,int(size),app.c_str(),-1,TRUE)!=CSTR_EQUAL) continue;

        // Use Desk's normal save/close path. It can refuse during audio setup.
        DWORD owner = 0;
        if (GetWindowThreadProcessId(window,&owner) && owner==pid && !PostMessageW(window,WM_CLOSE,live::quitDesk,0)) {
            const auto code = GetLastError();
            if (code!=ERROR_INVALID_WINDOW_HANDLE)
                throw Failure(windowsError(L"Could not close Lyra Desk. Close it manually and retry.",code));
        }
        const auto wait = WaitForSingleObject(process,15000);
        if (wait==WAIT_TIMEOUT)
            throw Failure(L"Finish audio setup, then choose Quit Lyra EQ from the tray and retry.");
        if (wait==WAIT_FAILED) throw Failure(windowsError(L"Wait for Lyra Desk to close",GetLastError()));
        window = nullptr; // The previous window is gone. Check for other instances.
    }
}

// Windows keeps the running image mapped until the confirmation window exits.
// Let an OS process wait for that exact PID. Only a generated GUID and a number
// enter the command; profile paths are resolved by Windows, never interpolated.
void cleanupAfterExit(const fs::path& stage)
{
    wchar_t system[MAX_PATH];
    const auto length = GetSystemDirectoryW(system,MAX_PATH);
    if (!length || length>=MAX_PATH)
        throw Failure(windowsError(L"Locate Windows PowerShell",length ? ERROR_INSUFFICIENT_BUFFER : GetLastError()));
    const auto shell = fs::path(system)/L"WindowsPowerShell\\v1.0\\powershell.exe";
    std::wstring command = L"powershell.exe -NoLogo -NoProfile -NonInteractive -Command \""
        L"$p=Get-Process -Id " + std::to_wstring(GetCurrentProcessId()) +
        L" -ErrorAction SilentlyContinue; if($p){$p.WaitForExit()}; "
        L"$d=[Environment]::GetFolderPath('LocalApplicationData')+'\\Programs\\" + stage.filename().native() +
        L"'; if([IO.Directory]::Exists($d)){[IO.File]::Delete($d+'\\Uninstall.exe');[IO.Directory]::Delete($d)}\"";
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(shell.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,system,&startup,&process))
        fileFailure(GetLastError(),L"Could not schedule uninstaller cleanup.",shell);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}

// Stage on the same volume. Every published path has an inverse operation;
// rollback never walks or deletes the user's application directory.
struct Changes {
    fs::path stage;
    std::vector<std::pair<fs::path,fs::path>> moves;
    bool committed = false;

    explicit Changes(const fs::path& parent)
    {
        GUID guid;
        wchar_t name[40];
        if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,name,40))
            throw std::runtime_error("Cannot name the staging directory.");
        stage = parent/name;
        if (!CreateDirectoryW(stage.c_str(),nullptr)) fileFailure(GetLastError(),L"Could not create the staging directory.",stage);
    }
    void move(const fs::path& from, const fs::path& to)
    {
        moves.emplace_back(from,to);
        if (!MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_COPY_ALLOWED)) {
            const auto error = GetLastError();
            moves.pop_back();
            throw Failure(windowsError(L"Could not move the file.\nFrom: "+from.native()+L"\nTo: "+to.native(),error));
        }
    }
    ~Changes()
    {
        if (!committed) {
            for (auto i=moves.rbegin();i!=moves.rend();++i)
                if (!MoveFileExW(i->second.c_str(),i->first.c_str(),MOVEFILE_COPY_ALLOWED)) return;
        }
        std::error_code ignored;
        fs::remove_all(stage,ignored);
    }
};
}

Package::Package(bool removing)
    : directory(folder(FOLDERID_LocalAppData,L"Locate the local application data folder")/L"Programs"/title),
      start(folder(FOLDERID_Programs,L"Locate the Start menu folder")/L"Lyra Desk.lnk"),
      desktop(folder(FOLDERID_Desktop,L"Locate the Desktop folder")/L"Lyra Desk.lnk"), installed(registered(directory))
{
    shortcut = installed && fs::exists(desktop) && setup::shortcut(desktop,directory,false);
    if (!removing) for (const auto& file : files) bytes += SizeofResource(nullptr,resource(file));
}

Playback Package::deploy(const InstallOptions& options, const live::UninstallOptions* removal,
                         std::atomic<unsigned>& progress, bool& restartRequired) const
{
    const bool removing = removal!=nullptr;
    PlaybackPlan playback;
    if (registered(directory)!=installed || (removing && !installed))
        throw std::runtime_error("The installation has changed. Reopen setup.");
    const auto attributes = GetFileAttributesW(directory.c_str());
    if (attributes!=INVALID_FILE_ATTRIBUTES && ((attributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(attributes&FILE_ATTRIBUTE_DIRECTORY))) throw Failure(L"The installation path is not a normal folder.\n"+directory.native());
    const auto models = directory/L"Models";
    const auto modelAttributes = GetFileAttributesW(models.c_str());
    if (modelAttributes!=INVALID_FILE_ATTRIBUTES && ((modelAttributes&FILE_ATTRIBUTE_REPARSE_POINT) ||
        !(modelAttributes&FILE_ATTRIBUTE_DIRECTORY))) throw Failure(L"The Models path is not a normal folder.\n"+models.native());
    for (const auto& file : files) {
        const auto path = directory/file.name;
        if (!fs::exists(path)) continue;
        if (!installed || !fs::is_regular_file(path) || (GetFileAttributesW(path.c_str())&FILE_ATTRIBUTE_REPARSE_POINT))
            throw Failure(L"An unrecognized file occupies the installation path. Setup left it unchanged.\n"+path.native());
    }
    if (installed) closeInstalledDesk(directory/L"LyraDesk.exe");
    for (const auto& file : files) {
        const auto path = directory/file.name;
        if (path.filename()==L"Uninstall.exe" || !fs::exists(path)) continue;
        HANDLE h = CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        if (h==INVALID_HANDLE_VALUE) fileFailure(GetLastError(),L"Could not open the installed file for writing.",path);
        CloseHandle(h);
    }
    if (removing) {
        const auto config = live::configDirectory();
        auto uninstall = *removal;
        if (!uninstall.keepCable && !lyra::routing::installed()) uninstall.keepCable = true;
        restartRequired |= live::setupEngine(directory,&uninstall);
        live::restore(config);
    }
    progress = 10;
    fs::create_directories(directory.parent_path());
    Changes changes(directory.parent_path());
    const auto old = changes.stage/L"previous";
    fs::create_directory(old);
    fs::create_directory(old/L"Models");
    if (!removing) {
        fs::create_directory(changes.stage/L"Models");
        unsigned done = 0;
        for (const auto& file : files) {
            extract(file,changes.stage/file.name);
            done += SizeofResource(nullptr,resource(file));
            progress = 10+55*done/bytes;
        }
        fs::create_directories(models);
    }
    for (const auto& file : files) {
        const auto path = directory/file.name;
        if (fs::exists(path)) {
            if (removing && path.filename()==L"Uninstall.exe") {
                changes.move(path,changes.stage/file.name);
                cleanupAfterExit(changes.stage);
            } else changes.move(path,old/file.name);
        }
        if (!removing) changes.move(changes.stage/file.name,path);
    }
    progress = 75;
    auto link = [&](const fs::path& path, const wchar_t* name, bool want) {
        if (fs::exists(path)) {
            if (!setup::shortcut(path,directory,false)) {
                if (want) throw Failure(L"Setup could not verify this shortcut belongs to Lyra Desk. Check its target or rename it, then retry.\n"+path.native());
                return;
            }
            changes.move(path,old/name);
        }
        if (want) {
            fs::create_directories(path.parent_path());
            setup::shortcut(changes.stage/name,directory,true);
            changes.move(changes.stage/name,path);
        }
    };
    link(start,L"start.lnk",!removing);
    link(desktop,L"desktop.lnk",!removing && options.shortcut);
    progress = 90;
    if (removing) {
        // This also forgets the cable provenance, even when the driver stays.
        const auto result = RegDeleteKeyW(HKEY_CURRENT_USER,keyName);
        if (result!=ERROR_SUCCESS && result!=ERROR_FILE_NOT_FOUND) fileFailure(result,L"Could not remove the uninstall registration.",keyName);
    } else {
        // Resolve as the installing user, not the account approving UAC.
        // The helper confirms this exact endpoint and rechecks it at commit.
        playback = options.playback(installed);
        restartRequired |= live::setupEngine(directory,nullptr,playback.status==Playback::Attach ? playback.guid : L"");
        registerApp(*this,playback.guid);
    }
    changes.committed = true;
    if (removing) {
        std::error_code ignored;
        fs::remove_all(old,ignored);
        RemoveDirectoryW(models.c_str());
        RemoveDirectoryW(directory.c_str());
    }
    SHChangeNotify(SHCNE_UPDATEDIR,SHCNF_PATHW,start.parent_path().c_str(),nullptr);
    progress = 100;
    return playback.status;
}

void Package::launch() const
{
    const auto app = directory/L"LyraDesk.exe";
    STARTUPINFOW startup{sizeof startup};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(app.c_str(),nullptr,nullptr,nullptr,FALSE,0,nullptr,directory.c_str(),&startup,&process))
        fileFailure(GetLastError(),L"Could not launch Lyra Desk.",app);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
}
}

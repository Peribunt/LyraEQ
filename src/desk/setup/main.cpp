// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include <objbase.h>

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR arguments,int show)
{
#ifdef LYRA_REMOVE
    constexpr bool removing = true;
#else
    constexpr bool removing = false;
#endif
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wchar_t system[MAX_PATH];
    if (GetSystemDirectoryW(system,MAX_PATH)) SetCurrentDirectoryW(system);
    HANDLE guard = CreateMutexW(nullptr,FALSE,L"Local\\LyraDesk.Setup");
    if (!guard) {
        const auto code = GetLastError();
        setup::showError(nullptr,setup::windowsError(L"Could not acquire the Lyra Desk setup lock.",code));
        return 1;
    }
    if (GetLastError()==ERROR_ALREADY_EXISTS) {
        if (auto window = FindWindowW(L"LyraDeskSetup",nullptr)) {
            ShowWindow(window,SW_RESTORE);
            SetForegroundWindow(window);
        } else setup::showError(nullptr,L"Another Lyra Desk setup is already starting. Wait for it to finish, then retry.");
        CloseHandle(guard);
        return 1;
    }
    const auto hr = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(hr)) {
        setup::showError(nullptr,setup::windowsError(L"Initialize Windows COM for Lyra Desk setup",hr));
        CloseHandle(guard);
        return 1;
    }
    int result = 1;
    try {
        const setup::Package package(removing);
        const bool update = setup::automaticUpdate(package.installed,removing,arguments);
        result = setup::showWizard(instance,show,package,removing,update);
    } catch (const std::exception& e) {
        setup::showError(nullptr,setup::describe(removing?L"Start uninstaller":L"Start setup",e));
    }
    CoUninitialize();
    CloseHandle(guard);
    return result;
}

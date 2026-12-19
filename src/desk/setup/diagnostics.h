// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <string>

namespace setup {
// Keep paths and localized Windows messages in UTF-16, including on systems
// whose active ANSI code page cannot represent the user's profile name.
inline std::wstring windowsError(std::wstring action, DWORD code)
{
    wchar_t number[48];
    swprintf_s(number,L"\n\nWindows error %lu (0x%08lX)",code,code);
    action += number;
    wchar_t* text = nullptr;
    if (FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER|FORMAT_MESSAGE_FROM_SYSTEM|FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr,code,0,reinterpret_cast<wchar_t*>(&text),0,nullptr)) {
        action += L": ";
        action += text;
        LocalFree(text);
        action.erase(action.find_last_not_of(L" \r\n\t")+1);
    }
    switch (HRESULT_FACILITY(code)==FACILITY_WIN32 ? HRESULT_CODE(code) : code) {
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE:
        action += L"\n\nClose Lyra Desk and any other app using this file, then retry."; break;
    case ERROR_ACCESS_DENIED:
        action += L"\n\nCheck that your account has permission and that Windows Security has not blocked this operation."; break;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL:
        action += L"\n\nFree space on the destination drive, then retry."; break;
    }
    return action;
}

inline void showError(HWND owner,const std::wstring& report)
{
    const auto text = report + L"\n\nPress Ctrl+C while this dialog is open to copy the report.";
    MessageBoxW(owner,text.c_str(),L"Lyra Desk setup error",MB_OK|MB_ICONERROR);
}
}

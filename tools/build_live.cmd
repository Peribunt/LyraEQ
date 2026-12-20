@echo off
setlocal
rem Run under the same x64 VS tools environment as tools\build_engine.cmd.
set "ROOT=%~dp0.."
set "DIST=%~1"
if not defined DIST set "DIST=%ROOT%\build\headless\dist"
set "RUSTC=%ROOT%\build\headless\rust\bin\rustc.exe"
where rustc.exe >nul 2>&1 && set "RUSTC=rustc.exe"
if not "%RUSTC%"=="rustc.exe" if not exist "%RUSTC%" (
  echo Install Rust with the x86_64-pc-windows-msvc standard library to build LyraLive.exe. 1>&2
  exit /b 1
)
set "LYRA_CRT="
if defined VCToolsRedistDir for /d %%d in ("%VCToolsRedistDir%\x64\Microsoft.VC*.CRT") do set "LYRA_CRT=%%~fd"
if not defined LYRA_CRT (
  echo Missing VC++ x64 redistributable. Build via tools\build_engine.cmd --desk. 1>&2
  exit /b 1
)
rem Embed the exact release processor and its runtime, never a private Desk build.
set "LYRA_APO=%ROOT%\build\optimized"
if not exist "%DIST%" mkdir "%DIST%" || exit /b 1
rem Link the same modal UI into the standalone elevated helper; no external UI DLL.
set "CRT=/MT"
if /i "%~2"=="--test" set "CRT=/MD"
cl /nologo /std:c++17 /EHsc /O1 %CRT% /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /c "%ROOT%\src\desk\dialog.cpp" /Fo"%DIST%\live_dialog.obj" || exit /b 1
set "LIBS=-l user32 -l gdi32 -l comctl32 -l dwmapi"
if /i "%~2"=="--test" (
  "%RUSTC%" --edition=2021 --target x86_64-pc-windows-msvc --test %LIBS% -C "link-arg=%DIST%\live_dialog.obj" "%ROOT%\installer\src\live.rs" -o "%DIST%\live_test.exe" || exit /b 1
  exit /b 0
)
rc /nologo /i "%ROOT%\assets" /fo "%DIST%\live_icon.res" "%ROOT%\src\desk\desk.rc" || exit /b 1
"%RUSTC%" --edition=2021 --target x86_64-pc-windows-msvc %LIBS% -C "link-arg=%DIST%\live_dialog.obj" -C "link-arg=%DIST%\live_icon.res" -C opt-level=s -C target-feature=+crt-static -C link-arg=/MANIFEST:EMBED -C link-arg=/MANIFESTUAC:level='requireAdministrator' "%ROOT%\installer\src\live.rs" -o "%DIST%\LyraLive.exe"
exit /b %errorlevel%

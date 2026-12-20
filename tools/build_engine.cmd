@echo off
setlocal
set "ROOT=%~dp0.."
set "BUILD=%ROOT%\build\headless"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :missing
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT goto :missing
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
set "PATH=%VSROOT%\VC\Tools\Llvm\x64\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
where clang-cl >nul 2>&1 || goto :missing
set "SETUP=OFF"
if /i "%~1"=="--setup" set "SETUP=ON"
if "%SETUP%"=="ON" call "%~dp0build_x64.cmd" engine-only
if errorlevel 1 exit /b 1
cmake -S "%ROOT%\src\engine" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang-cl -DBUILD_TESTING=ON -DLYRA_SETUP=%SETUP%
if errorlevel 1 exit /b 1
cmake --build "%BUILD%"
if errorlevel 1 exit /b 1
ctest --test-dir "%BUILD%" --output-on-failure
if errorlevel 1 exit /b 1

rem Keep the repository's portable application and installer entry points.
copy /y "%BUILD%\dist\LyraLive.exe" "%ROOT%\LyraLive.exe" >nul || exit /b 1
copy /y "%BUILD%\dist\LyraDesk.exe" "%ROOT%\LyraEQ.exe" >nul || exit /b 1
if "%SETUP%"=="ON" (
  copy /y "%BUILD%\LyraDesk-Setup.exe" "%ROOT%\LyraEQ-Setup.exe" >nul || exit /b 1
)
exit /b 0

:missing
echo Install Visual Studio C++ x64 tools, Windows SDK, CMake tools and LLVM clang-cl. 1>&2
exit /b 1

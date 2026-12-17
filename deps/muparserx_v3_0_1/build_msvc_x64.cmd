@echo off
setlocal
rem Rebuild the preserved muParserX 3.0.1 source with the EqualizerAPO DLL runtime.
call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b %errorlevel%
pushd "%~dp0"
if not exist build\msvc-x64 mkdir build\msvc-x64
if not exist lib64 mkdir lib64
cl /nologo /c /MD /O2 /std:c++17 /W3 /DWIN32 /DUNICODE /D_UNICODE /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /EHsc /fp:fast /Fo"build\msvc-x64\\" parser\*.cpp
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
lib /nologo /out:lib64\muparserx.lib build\msvc-x64\*.obj
set "RC=%errorlevel%"
popd
exit /b %RC%

@echo off
setlocal
rem Build the original EqualizerAPO projects in dependency order for Release x64.
set "ROOT=%~dp0.."
if not defined MSBUILD (
  for /f "usebackq delims=" %%M in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\**\Bin\MSBuild.exe`) do set "MSBUILD=%%M"
)
if not exist "%MSBUILD%" (
  echo MSBuild with the x64 C++ tools is required. 1>&2
  exit /b 1
)
set "SOURCE=%ROOT%\src\EqualizerAPO"
set "OUT=%SOURCE%\x64\Release"
set "SHIP=%ROOT%\build\optimized"
call :build Common.vcxproj || exit /b 1
if /i not "%~1"=="engine-only" call :build Benchmark\Benchmark.vcxproj
if errorlevel 1 exit /b 1
call :build EqualizerAPO\EqualizerAPO.vcxproj || exit /b 1
if not exist "%SHIP%" mkdir "%SHIP%" || exit /b 1
copy /y "%OUT%\EqualizerAPO.dll" "%SHIP%\" >nul || exit /b 1
copy /y "%ROOT%\deps\fftw\bin\fftw3f.dll" "%SHIP%\" >nul || exit /b 1
copy /y "%ROOT%\deps\fftw\bin\fftw3f_threads.dll" "%SHIP%\" >nul || exit /b 1
copy /y "%ROOT%\deps\libsndfile\bin\sndfile.dll" "%SHIP%\" >nul || exit /b 1
exit /b 0

:build
"%MSBUILD%" "%SOURCE%\%~1" /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="%SOURCE%\\" /p:OutDir="%OUT%\\" /nologo /verbosity:minimal
exit /b %errorlevel%

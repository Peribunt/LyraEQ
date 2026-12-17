@echo off
setlocal
rem Build the original EqualizerAPO projects in dependency order for Release x64.
set "ROOT=%~dp0.."
set "MSBUILD=C:\Program Files\Microsoft Visual Studio\2022\Professional\MSBuild\Current\Bin\MSBuild.exe"
if not exist "%MSBUILD%" (
  echo MSBuild not found: "%MSBUILD%" 1>&2
  exit /b 1
)
"%MSBUILD%" "%ROOT%\src\EqualizerAPO\Common.vcxproj" /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="%ROOT%\src\EqualizerAPO\\" /nologo /verbosity:minimal
if errorlevel 1 exit /b %errorlevel%
"%MSBUILD%" "%ROOT%\src\EqualizerAPO\Benchmark\Benchmark.vcxproj" /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="%ROOT%\src\EqualizerAPO\\" /nologo /verbosity:minimal
if errorlevel 1 exit /b %errorlevel%
"%MSBUILD%" "%ROOT%\src\EqualizerAPO\EqualizerAPO\EqualizerAPO.vcxproj" /m /t:Build /p:Configuration=Release /p:Platform=x64 /p:SolutionDir="%ROOT%\src\EqualizerAPO\\" /nologo /verbosity:minimal
exit /b %errorlevel%

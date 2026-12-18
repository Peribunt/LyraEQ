@echo off
setlocal
set "ROOT=%~dp0.."
set "CARGO=C:\Users\ReaP\.cargo\bin\cargo.exe"
if not exist "%CARGO%" set "CARGO=cargo"

pushd "%ROOT%\backend"
"%CARGO%" test
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
"%CARGO%" build --release
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
copy /Y "target\release\lyra_eq_backend.dll" "%ROOT%\LyraEQBackend.dll" >nul
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
copy /Y "target\release\lyra_eq_backend.dll.lib" "%ROOT%\LyraEQBackend.lib" >nul
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
popd

pushd "%ROOT%\studio"
"%CARGO%" test
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
"%CARGO%" build --release
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
copy /Y "target\release\lyra-eq.exe" "%ROOT%\LyraEQ.exe" >nul
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
popd

pushd "%ROOT%\installer"
"%CARGO%" build --release
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
copy /Y "target\release\lyra-eq-setup.exe" "%ROOT%\LyraEQ-Setup.exe" >nul
if errorlevel 1 (
  popd
  exit /b %errorlevel%
)
popd

echo Built "%ROOT%\LyraEQ-Setup.exe"
exit /b 0

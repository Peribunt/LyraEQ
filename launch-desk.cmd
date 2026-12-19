@echo off
setlocal
set "DESK=%~dp0LyraEQ.exe"
if not exist "%DESK%" (
    call "%~dp0tools\build_engine.cmd" --desk
    if errorlevel 1 exit /b 1
)
start "" "%DESK%" %*

@echo off
setlocal
cd /d "%~dp0"
node.exe launcher.js %*
endlocal

@echo off
setlocal
set "SRC=%~dp0..\build\optimized"
set "DST=C:\Program Files\EqualizerAPO"
set "BAK=%DST%\backup-eapo-enhanced"

if not exist "%SRC%\EqualizerAPO.dll" (
  echo Missing "%SRC%\EqualizerAPO.dll". Build first with tools\build_x64.cmd.
  exit /b 1
)
if not exist "%DST%" (
  echo Equalizer APO installation not found at "%DST%".
  exit /b 1
)

if not exist "%BAK%" mkdir "%BAK%"
for %%F in (EqualizerAPO.dll fftw3f.dll fftw3f_threads.dll sndfile.dll) do (
  if exist "%DST%\%%F" (
    if not exist "%BAK%\%%F" copy /Y "%DST%\%%F" "%BAK%\%%F" >nul
  )
)

for %%F in (EqualizerAPO.dll fftw3f.dll fftw3f_threads.dll sndfile.dll) do (
  if exist "%SRC%\%%F" (
    copy /Y "%SRC%\%%F" "%DST%\%%F" >nul
    if errorlevel 1 (
      echo Failed to copy %%F. Stop the Windows Audio service or reboot and retry from an elevated prompt.
      exit /b 1
    )
  )
)

echo Installed optimized Equalizer APO runtime into "%DST%".
echo Originals backed up under "%BAK%".
echo Restart the Windows Audio service or reboot before testing.
exit /b 0

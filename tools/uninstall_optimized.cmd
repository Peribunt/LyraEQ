@echo off
setlocal
set "DST=C:\Program Files\EqualizerAPO"
set "BAK=%DST%\backup-eapo-enhanced"

if not exist "%BAK%" (
  echo No backup found at "%BAK%".
  exit /b 1
)

for %%F in (EqualizerAPO.dll fftw3f.dll fftw3f_threads.dll sndfile.dll) do (
  if exist "%BAK%\%%F" (
    copy /Y "%BAK%\%%F" "%DST%\%%F" >nul
    if errorlevel 1 (
      echo Failed to restore %%F. Stop the Windows Audio service or reboot and retry from an elevated prompt.
      exit /b 1
    )
  ) else if "%%F"=="fftw3f_threads.dll" (
    del /F /Q "%DST%\%%F" >nul 2>nul
  )
)

echo Restored original Equalizer APO runtime files from "%BAK%".
echo Restart the Windows Audio service or reboot before testing.
exit /b 0

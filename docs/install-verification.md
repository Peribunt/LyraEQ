# Optimized DLL installation and live verification

Date: 2026-12-16 (updated install run at 13:50:30 -08:00)

## Result

The optimized EqualizerAPO runtime is installed in `C:\Program Files\EqualizerAPO` and loaded live in `audiodg.exe`.

Verified by `tools\elevated_install_verify.ps1` running elevated:

1. Originals are backed up in `C:\Program Files\EqualizerAPO\backup-eapo-enhanced\`:
   - `EqualizerAPO.dll` — SHA-256 `fb73fc8b94f271464ae4f83918bb3cb3243c4f50a8035c07fa538ad16ad66aa4`
   - `fftw3f.dll` — SHA-256 `6c5df497751d694e9c617f4c931a7f870b64784cb1a0ef09fccc155bc86d1232`
   - `sndfile.dll` — SHA-256 `4e3bd2de8e1485110eaebef8e1239471f73d608773831c323bf528e05645655e`
2. Stopped the Windows Audio service, replaced runtime files, and restarted it (`Audiosrv=Running`, `AudioEndpointBuilder=Running`).
3. Installed SHA-256 values confirmed on disk:
   - `EqualizerAPO.dll` — `be260bb7ff4c679a1434663e313c832653eba78a2aed3f9c60ab0cb96f89c625`
   - `fftw3f.dll` — `90f5067dfb0642d1d1386cb9e8f4d1eead4e5fb586307c160e7f64dc6169d901`
   - `fftw3f_threads.dll` — `010e2d06fc07e86525f5c9b89a0a4e0d11a481d224f9d8514168662f7db8d762`
   - `sndfile.dll` — `4e3bd2de8e1485110eaebef8e1239471f73d608773831c323bf528e05645655e`
4. Started a new `audiodg.exe` after installation (PID 1608, start 2026-12-16T13:50:32.7866469-08:00) while playing a short test tone.
5. Confirmed the live `audiodg.exe` module list includes:
   - `C:\Program Files\EqualizerAPO\EqualizerAPO.dll`
   - `C:\Program Files\EqualizerAPO\fftw3f_threads.dll`
   - `C:\Program Files\EqualizerAPO\sndfile.dll`
   - `C:\Program Files\EqualizerAPO\fftw3f.dll`
6. Elevated verification completed with `RESULT SUCCESS`; no `EqualizerAPO.log` error file was produced.
7. Installed `config.txt` was left untouched (still the stock default with `Preamp: -6 dB`, `Include: example.txt`, flat `GraphicEQ`).

Full elevated log: `test\elevated-install-result.txt`.

## Rollback

Run `tools\uninstall_optimized.cmd` from an elevated prompt, then restart the Windows Audio service or reboot. This restores the original `EqualizerAPO.dll`, `fftw3f.dll`, and `sndfile.dll` from `backup-eapo-enhanced` and removes the added `fftw3f_threads.dll`.

## Notes

- `tools\install_optimized.cmd` and `tools\uninstall_optimized.cmd` require an elevated prompt or UAC approval because Program Files and the Windows Audio service are administrator-writable only.
- The verified elevated helper is `tools\elevated_install_verify.ps1`; it performs backup, service stop/start, copy, hash verification, tone playback, and module inspection in one flow.

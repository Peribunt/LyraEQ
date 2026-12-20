# Lyra EQ shipping and installation

## Desk (Windows x64)

Run `tools\build_installer.cmd` to build and test Desk, then publish the
portable app and `LyraEQ-Setup.exe` at the repository root. For prerequisites
see [Desk controls](../README.md#lyra-desk-controls) and the
[backend build](../backend/README.md).

- Portable: keep `LyraEQ.exe`, `LyraEQBackend.dll`, `LyraLive.exe`,
  `assets/routing/VBCABLE_Driver_Pack46.zip` and the `studio/Models` folder
  together. This build uses the installed Visual C++ x64 runtime.
- Installer: distribute `LyraEQ-Setup.exe`. It installs `LyraDesk.exe`, runtime
  DLLs, the original backend, models, the bundled VB-CABLE package, audio setup
  helper and uninstaller under `%LOCALAPPDATA%\Programs\Lyra Desk`. Setup
  closes the installed copy before an update or removal.
- **X** and **Alt+F4** hide Desk in the Windows notification area. Audio
  processing, app routing and any active head tracking continue. Click the
  tray icon or reopen Desk to show the window. Right-click the icon and
  choose **Quit Lyra EQ** to exit and release app routes.
- App routing names the virtual cable **Lyra Music**. **Lyra Media** is a
  mixer label; the physical playback device keeps its Windows name. If a
  standard VB-CABLE driver is already installed, Desk uses that installation
  and its existing endpoints instead of installing the bundled package.
- Device setup is separate. Select the output in Desk and choose **Set up…**
  to attach Equalizer APO. Device changes and driver removal require elevation
  and restart Windows Audio and its running dependent services. Finish calls
  and recordings first.
- Setup checks the active Equalizer APO, FFTW, FFTW threads and sndfile DLLs
  against the bundled versions. A match needs no audio restart. When missing,
  the engine is installed in `%ProgramFiles%\Lyra Desk Audio`. An existing
  engine is updated in place, with a sibling backup before upgrading a
  non-Lyra installation. The **Update audio…** command uses the same check.
- Uninstall from Windows Settings → Apps → Installed apps → Lyra Desk.
  Saved presets in `Documents\Lyra EQ` and the session in `%LOCALAPPDATA%\Lyra EQ`
  are retained. Desk restores the original engine from its legacy backup
  without overwriting your current configuration. A private Desk engine is
  removed only when no other devices or applications have adopted it.
  Uninstall also removes the bundled VB-CABLE virtual cable driver, its PnP
  device, service, driver package, audio endpoints, policy-store entries and
  install files, including leftovers from an earlier vendor uninstall.

## Updating from Studio

Desk setup is per-user. It does not remove an older system-wide Lyra EQ
installation or change devices during setup. Close Studio before switching to
Desk, and do not let both apps write the same Equalizer APO configuration.
On first launch Desk reads compatible Studio EQ and room settings, then saves
its own `desk.state` file.

## Packaging

`src/desk/setup/` contains the DirectX setup and removal windows and deployment
code. `tools\build_engine.cmd --setup` builds `build\headless\LyraDesk-Setup.exe`
and copies it to `LyraEQ-Setup.exe`. Ship the latter by itself. The embedded
`Uninstall.exe` uses the same interface in removal mode. `installer/src/live.rs`
is the separate elevated device helper, not an installation wizard.

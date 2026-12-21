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
  When you reopen Desk after an update, it reapplies the saved EQ and Room
  settings and reconnects app routing to the selected playback output.
- **X** and **Alt+F4** hide Desk in the Windows notification area. Audio
  processing, app routing and any active head tracking continue. Click the
  tray icon or reopen Desk to show the window. Right-click the icon and
  choose **Quit Lyra EQ** to exit and release app routes.
- App routing names the virtual cable **Lyra Music**. **Lyra Media** is a
  mixer label; the physical playback device keeps its Windows name. If a
  standard VB-CABLE driver is already installed, Desk uses that installation
  and its existing endpoints instead of installing the bundled package.
  Routing setup applies the Lyra icon to Music and disables the unused
  **CABLE In 16ch** playback endpoint on that same adapter. If you already
  set up routing with an older version, switch **App routing** off and on
  once to apply these changes.
- On first install, **Set up APO on the Windows default output** is checked
  (recommended). Setup asks for approval to attach Equalizer APO to your
  Windows default playback device. Check the device name in the prompt.
  Desk selects the newly configured output on first launch. Clear the box to
  set up devices later without skipping the engine check. Updates never
  attach a new device. Setup preserves other devices and existing APO
  assignments, even if audio enhancements are turned off for those assignments.
- If there’s no active default output, or it’s a virtual routing device,
  Setup won’t substitute a different device. Select an output in Desk and
  choose **Set up…** when ready. Audio changes require elevation and restart
  Windows Audio and its running dependent services. Finish calls and
  recordings first.
- Setup checks the active Equalizer APO, FFTW, FFTW threads and sndfile DLLs
  against the bundled versions. A matching, fully registered engine needs
  no audio restart unless a device is being configured. When missing,
  the engine is installed in `%ProgramFiles%\Lyra Desk Audio`. An existing
  engine is updated in place, with a sibling backup before upgrading a
  non-Lyra installation. The **Update audio…** command uses the same check.
- Uninstall from Windows Settings → Apps → Installed apps → Lyra Desk.
  Saved presets in `Documents\Lyra EQ` and the session in `%LOCALAPPDATA%\Lyra EQ`
  are retained. Choose **Keep VB-CABLE** and **Keep Equalizer APO** independently.
  Desk restores the device settings it changed, including the Music icon and
  the 16-channel endpoint if Desk disabled it.
  - Keep VB-CABLE if other apps use it. Removing the standard driver affects
    every user. Restart Windows if prompted to finish unloading it.
  - Keeping Equalizer APO leaves the installed engine in place. Otherwise,
    Desk restores a backed-up installation or removes its private engine if
    no other devices or applications have adopted it.

## Updating from Studio

Desk setup is per-user. It does not remove an older system-wide Lyra EQ
installation. Clear **Set up APO on the Windows default output** if you want to
keep device assignments unchanged. Close Studio before switching to Desk,
and do not let both apps write the same Equalizer APO configuration.
On first launch Desk reads compatible Studio EQ and room settings, then saves
its own `desk.state` file.

## Packaging

`src/desk/setup/` contains the DirectX setup and removal windows and deployment
code. `tools\build_engine.cmd --setup` builds `build\headless\LyraDesk-Setup.exe`
and copies it to `LyraEQ-Setup.exe`. Ship the latter by itself. The embedded
`Uninstall.exe` uses the same interface in removal mode. `installer/src/live.rs`
is the separate elevated device helper, not an installation wizard.

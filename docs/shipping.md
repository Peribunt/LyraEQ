# Lyra EQ shipping and installation

## Deliverables

| File | Purpose |
| --- | --- |
| `LyraEQ-Setup.exe` | Self-contained Windows x64 installation wizard (Lyra EQ + optimized Equalizer APO engine) |
| `LyraEQ.exe` | Lyra EQ desktop application (also embedded inside the installer) |
| `installer/` | Native Rust/egui installer source |
| `studio/` | Lyra EQ native application source |
| `assets/lyra-eq.ico` | Multi-size Windows application icon embedded into `LyraEQ.exe`, `LyraEQ-Setup.exe`/`Uninstall.exe` and shortcuts |

The installer embeds every payload file using `include_bytes!`, so shipping only
`LyraEQ-Setup.exe` is sufficient. No network access, Node.js, or external runtime
is required.

## Existing Equalizer APO detection and legacy upgrade

Before installation, the wizard inspects the selected install folder:

- **Legacy installation** — `EqualizerAPO.dll` is present and the folder has no
  Lyra engine marker, Lyra application files, or `LyraEQRoom` signature in the
  DLL, so it is treated as a stock Equalizer APO installation. Welcome, Install
  Location and Ready pages warn that the legacy installation will be upgraded to
  the refined Equalizer APO engine bundled with Lyra EQ. During installation,
  before any files are replaced and before Windows Audio is stopped, the entire
  old install folder (engine, tools, configs and subfolders) is copied to a
  sibling folder: `<install folder>-legacy-backup-YYYYMMDD-HHMMSS` (for example
  `C:\Program Files\EqualizerAPO-legacy-backup-20261216-210500`). The Finish page
  shows the exact backup path.
- **Outdated Lyra Equalizer APO installation** — the folder is identified as a
  Lyra-installed engine, but at least one bundled engine file
  (`EqualizerAPO.dll`, `fftw3f.dll`, `fftw3f_threads.dll`, or `sndfile.dll`)
  differs byte-for-byte from the copy embedded in the installer. The wizard
  displays **"Outdated Version of Lyra Equalizer APO detected."** and updates the
  Equalizer APO engine files along with Lyra EQ, preserving `config\config.txt`,
  device registrations, and any existing legacy backup. Because every bundled
  engine file is compared, any future Lyra modification to Equalizer APO is
  detected even if the version label was not changed.
- **Refined installation** — all bundled engine files are byte-for-byte identical
  to the refined engine embedded in the installer. The wizard reports that the
  refined engine is already installed and skips creating a legacy backup.
- **No existing installation** — the wizard reports a fresh refined engine
  installation will be created.

Every Lyra install writes `LyraEqualizerAPO.version` into the install folder with
the bundled Lyra version. The marker identifies later installs as
Lyra-installed even when comparing files during an upgrade, survives uninstall
so the refined engine left for other applications is still recognized, and is
removed when the uninstaller restores a legacy backup.

The backup is a crash-safe prerequisite: if copying the legacy installation
fails, installation stops before modifying files or stopping the audio service.
The uninstaller leaves sibling legacy backup folders untouched.

## Installer wizard flow

The wizard follows the Equalizer APO setup flow with Lyra EQ branding:

1. **Welcome** — product overview and existing Equalizer APO engine status
   (legacy upgrade + backup / outdated Lyra engine update / refined already
   installed / fresh install).
2. **License Agreement** — GNU GPL v2 text for the bundled Equalizer APO engine.
3. **Install Location** — defaults to the existing `HKLM\SOFTWARE\EqualizerAPO`
   `InstallPath` when present, otherwise `%ProgramFiles%\Lyra EQ`. Existing
   `config\config.txt` is detected and preserved.
4. **Start Menu Shortcuts** — checkbox to enable/disable Start Menu shortcuts
   (default enabled) and a folder field defaulting to `Lyra EQ`; creates
   `Lyra EQ` and `Uninstall Lyra EQ` shortcuts when enabled.
5. **Select Audio Devices** — enumerates playback and capture endpoints from
   `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\MMDevices\Audio\{Render,Capture}`.
   - Each endpoint has a checkbox and shows `Equalizer APO installed`,
     `Not installed`, `Disabled` or `Unplugged`.
   - Existing Equalizer APO devices start checked; other active devices start
     unchecked. Buttons: Refresh, Select all playback, Select all capture, Clear.
   - At least one device must be selected to continue.
6. **Installation Options** — component summary plus checkboxes for
   **Create a desktop shortcut**, **Create Start Menu shortcuts**, and
   **Launch Lyra EQ after installation**.
7. **Ready to Install** — summary of install folder, Start Menu shortcut choice,
   selected device counts, engine status/backup notice and options.
8. **Installing** — progress bar and live log. The installer:
   - requests UAC elevation through its `requireAdministrator` manifest on
     launch (with a `ShellExecuteW runas` fallback for debug builds),
   - detects an existing Equalizer APO engine and creates a full sibling backup
     (files plus `EqualizerAPO.reg` registry export) when upgrading a legacy
     installation (skipped for refined installs), and preserves the legacy
     `Uninstall.exe` by installing its own `LyraEQ-Uninstall.exe`,
   - stops `Audiosrv` so runtime DLLs can be replaced safely,
   - writes `LyraEQ.exe`, `LyraEQBackend.dll`, `EqualizerAPO.dll`, `fftw3f.dll`,
     `fftw3f_threads.dll`, `sndfile.dll`, `License.txt`, `LyraEqualizerAPO.version`,
     uninstaller copy and config template `.txt` files (engine/runtime files are
     replaced on every install/update; missing config template files are added
     without overwriting existing ones),
   - creates `config\config.txt` with `# Lyra EQ` / `Preamp: 0` if missing,
   - grants Users modify access on `config\` with `icacls` so Lyra EQ can save
     settings and BRIR files without elevation,
   - registers `EqualizerAPO.dll` with `regsvr32 /s` and writes
     `HKLM\SOFTWARE\EqualizerAPO` (`InstallPath`, `ConfigPath`, `EnableTrace`,
     `Start Menu Folder`) and `DisableProtectedAudioDG = 1`,
   - preserves existing Equalizer APO device registrations for endpoints that
     are already enabled and remain selected, avoiding unnecessary
     `FxProperties` writes during an engine upgrade,
   - configures newly selected or deselected endpoints using the same registry
     model as Equalizer APO Device Selector: `FxProperties` APO GUIDs
     (`EACD2258-FCAC-4FF4-B36D-419E924A6D79` pre-mix /
     `EC1CC9CE-FAED-4822-828A-82A81A6F018F` post-mix), `Child APOs\<deviceGuid>`
     backup values (`Version = 2`, `PreMixChild`, `PostMixChild`,
     `AllowSilentBufferModification = false`), choosing LFX/GFX, SFX/MFX or
     SFX/EFX per device and restoring original APOs for unchecked installed
     devices. Endpoint `FxProperties` handles are opened with only
     `KEY_QUERY_VALUE | KEY_SET_VALUE` (matching the limited
     `Administrators: SetValue, ReadKey` ACL used by Windows Audio), with a
     take-ownership/make-writable fallback when creating a missing key or when
     the key ACL is otherwise insufficient,
   - creates shortcuts and the uninstall entry
     `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\LyraEQ`,
   - restarts `Audiosrv` and removes `.old` replaced files when possible.
9. **Finish** — optionally launches Lyra EQ unelevated; reboot may be required
   if the audio service did not restart cleanly.

## Automatic updates

Installed Lyra EQ builds (`LyraEQ-Uninstall.exe` or legacy `Uninstall.exe`
present beside `LyraEQ.exe`) check
`https://api.github.com/repos/Peribunt/LyraEQ/releases/latest` in a background
thread when the app starts. The check is skipped for repository development
launches and can be disabled with `--no-update`;
`LYRA_FORCE_UPDATE_CHECK=1` enables it for testing. If the latest stable release
tag is a newer semantic version than the app's package version, Lyra EQ:

1. downloads the release's `LyraEQ-Setup.exe` asset with the Windows system
   `curl.exe` to `%LOCALAPPDATA%\Lyra EQ\updates\LyraEQ-Setup-<version>.exe`
   (verifying the reported asset size and PE `MZ` header),
2. shows a confirmation popup: "A new version was detected. Would you like
   to update now?" with **Update now** and **Not now** buttons,
3. when **Update now** is chosen, flushes state/config, launches the installer
   elevated via `ShellExecuteW("runas")` with `--silent-update --relaunch`, and
   exits so the installer can replace `LyraEQ.exe` safely. **Not now** dismisses
   the prompt until the next app start.

The top bar **Help** dropdown (next to Import/Export) also provides manual
checks: **Look for release updates** checks the latest stable release via
`/releases/latest`; **Look for beta updates** checks the newest non-draft
release including GitHub prereleases via `/releases?per_page=30` (stable
releases are included when they are newer). Manual checks use the same
download, verification and update prompt, and report an in-app notice when
already up to date or when the check fails.

`LyraEQ-Setup.exe --silent-update [--relaunch]` runs the normal install pipeline
without wizard UI, preserving the existing install directory, Start Menu/desktop
shortcut choices, audio-device registrations, and user configuration, then
restarts Lyra EQ when `--relaunch` is supplied. Download/network failures are
ignored silently; a cancelled UAC prompt leaves the current app running. A newer
release must use a higher package version in `studio/Cargo.toml` and
`installer/Cargo.toml` (`APP_VERSION` in `payload.rs`) so the updated build does
not flag the same release again. For testing, `LYRA_FORCE_UPDATE_CHECK=1` and
`LYRA_UPDATE_CURRENT_VERSION=<older>` can force the prompt without installing.

## Installed layout

```
<install dir>\
  LyraEQ.exe
  LyraEQBackend.dll          (complete backend with C ABI for other UIs)
  LyraEQ-Uninstall.exe       (Lyra EQ uninstaller copy; runs uninstall mode)
  Uninstall.exe              (legacy Equalizer APO uninstaller, preserved if present)
  EqualizerAPO.dll
  fftw3f.dll
  fftw3f_threads.dll
  sndfile.dll
  License.txt
  LyraEqualizerAPO.version   (Lyra Equalizer APO engine marker/version)
  config\
    config.txt               (preserved on upgrade; default created if missing)
    example.txt, demo.txt, multichannel.txt, iir_lowpass.txt, selective_delay.txt
```

Lyra-owned preferences (`InstallPath`, `StartMenuFolder`, `LegacyBackupPath`)
live under `HKLM\SOFTWARE\LyraEQ`. Shared Equalizer APO keys and values under
`HKLM\SOFTWARE\EqualizerAPO` (including `Child APOs` and the existing
`Start Menu Folder`) are left intact so other Equalizer APO applications keep
working. Legacy upgrades export the original `HKLM\SOFTWARE\EqualizerAPO` key
to `<backup>\EqualizerAPO.reg` alongside the directory backup.

When Lyra EQ is installed outside the repository, its writable state directory
falls back to `%LOCALAPPDATA%\Lyra EQ` (`state.json`, `room-state.json`,
`room-applied.json`, `saved-configs.json`, `saved-rooms.json`, `ui-theme.json`).
The active Equalizer APO config path comes from
`HKLM\SOFTWARE\EqualizerAPO\ConfigPath` (`<install dir>\config`). Existing
repository installs continue to use `ui\data` when the repository markers are
present.

## Uninstall

Run **Uninstall Lyra EQ** from the Start Menu or
`<install dir>\LyraEQ-Uninstall.exe`. The uninstaller removes Lyra EQ's app
files, shortcuts, own `HKLM\SOFTWARE\LyraEQ` preferences and `LyraEQ` Apps &
Features entry while keeping shared Equalizer APO support available to other
applications:

- If Lyra EQ upgraded an existing legacy Equalizer APO installation (backup
  path recorded in `HKLM\SOFTWARE\LyraEQ\LegacyBackupPath`), the original
  Equalizer APO files are copied back (current `config\` is preserved), its
  registry export (`EqualizerAPO.reg`) is imported, and its DLL is re-registered
  while device APO integration is left intact.
- On a fresh Lyra EQ install, the refined Equalizer APO engine, registry, COM
  registration, audio-service setting, and device APO integration remain
  installed for other Equalizer APO-compatible applications.

Lyra EQ's own `config\` files, legacy `Uninstall.exe`, and sibling legacy backup
folders are preserved.

## Build

```bat
tools\build_installer.cmd
```

The script runs `cargo test` and `cargo build --release` for `backend/`,
copies `lyra_eq_backend.dll` / `lyra_eq_backend.dll.lib` to
`LyraEQBackend.dll` / `LyraEQBackend.lib` at the repository root, runs
`cargo test` and `cargo build --release` for `studio/`, refreshes `LyraEQ.exe`,
builds `installer/`, and copies the result to `LyraEQ-Setup.exe` at the
repository root. `LyraEQBackend.dll` contains the complete backend and exposes
the C ABI in `backend/include/LyraEQBackend.h`; it is embedded in the installer
payload and installed beside `LyraEQ.exe` so other UIs can connect to it. The
Studio and installer `build.rs` files compile `assets/lyra-eq.ico` with the
Windows SDK `rc.exe` and link it as the executable icon; the same artwork is
applied to the egui window icon at runtime. Release builds of the installer also
embed a `requireAdministrator` application manifest, so Windows shows the
standard UAC prompt immediately when `LyraEQ-Setup.exe` (or the copied
`Uninstall.exe`) starts. Debug builds stay `asInvoker` so the runtime elevation
relaunch and preview flags remain testable.

Preview a debug build without UAC or installing anything:

```bat
cd installer
cargo build
target\debug\lyra-eq-setup.exe --no-elevate
```

Preview against a specific folder (for example to check legacy-upgrade or
refined-engine detection on a test directory):

```bat
target\debug\lyra-eq-setup.exe --no-elevate --install-dir "C:\path\to\EqualizerAPO"
```

Normal launch requests administrator privileges so files, registry entries,
audio devices and the Windows Audio service can be updated.

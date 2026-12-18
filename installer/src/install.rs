//! Installation and uninstallation steps for the Lyra EQ setup wizard.

use crate::payload::{
    APP_VERSION, DEFAULT_CONFIG, ENGINE_FILES, ENGINE_MARKER_FILE, ENGINE_MARKER_PREFIX,
    OUTDATED_ENGINE_NOTICE, PAYLOAD, PUBLISHER,
};
use crate::win::{self, AudioDevice};
use std::fs;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;

#[derive(Clone, Debug)]
pub struct DeviceSelection {
    pub device: AudioDevice,
    pub selected: bool,
}

#[derive(Clone, Debug)]
pub struct InstallPlan {
    pub install_dir: PathBuf,
    pub start_menu_folder: String,
    pub start_menu_shortcut: bool,
    pub desktop_shortcut: bool,
    pub launch_after_install: bool,
    pub devices: Vec<DeviceSelection>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum ExistingEngine {
    None,
    Legacy { path: PathBuf },
    Refined { path: PathBuf },
    Outdated { path: PathBuf },
}

impl ExistingEngine {
    pub fn path(&self) -> Option<&Path> {
        match self {
            ExistingEngine::None => None,
            ExistingEngine::Legacy { path }
            | ExistingEngine::Refined { path }
            | ExistingEngine::Outdated { path } => Some(path),
        }
    }

    pub fn is_legacy(&self) -> bool {
        matches!(self, ExistingEngine::Legacy { .. })
    }

    pub fn is_refined(&self) -> bool {
        matches!(self, ExistingEngine::Refined { .. })
    }

    pub fn is_outdated(&self) -> bool {
        matches!(self, ExistingEngine::Outdated { .. })
    }
}

#[derive(Clone, Debug)]
pub struct InstallOutcome {
    pub previous_engine: ExistingEngine,
    pub legacy_backup: Option<PathBuf>,
}

pub enum InstallEvent {
    Progress(u8, String),
    Log(String),
    Done(Result<InstallOutcome, String>),
}

fn emit_progress(sender: &std::sync::mpsc::Sender<InstallEvent>, percent: u8, text: impl Into<String>) {
    let _ = sender.send(InstallEvent::Progress(percent, text.into()));
}

fn emit_log(sender: &std::sync::mpsc::Sender<InstallEvent>, text: impl Into<String>) {
    let _ = sender.send(InstallEvent::Log(text.into()));
}

fn payload_bytes(relative_path: &str) -> Option<&'static [u8]> {
    PAYLOAD
        .iter()
        .find(|file| file.relative_path.eq_ignore_ascii_case(relative_path))
        .map(|file| file.bytes)
}

fn contains_utf16le(haystack: &[u8], needle: &str) -> bool {
    let encoded: Vec<u8> = needle
        .encode_utf16()
        .flat_map(|unit| unit.to_le_bytes())
        .collect();
    !encoded.is_empty()
        && haystack
            .windows(encoded.len())
            .any(|window| window == encoded.as_slice())
}

fn engine_files_match_embedded(install_dir: &Path) -> bool {
    ENGINE_FILES.iter().all(|relative_path| {
        let Some(expected) = payload_bytes(relative_path) else {
            return false;
        };
        let installed = install_dir.join(relative_path);
        fs::read(installed)
            .map(|bytes| bytes.as_slice() == expected)
            .unwrap_or(false)
    })
}

fn is_lyra_engine_install(install_dir: &Path, dll_bytes: &[u8]) -> bool {
    if let Ok(marker) = fs::read_to_string(install_dir.join(ENGINE_MARKER_FILE)) {
        if marker.starts_with(ENGINE_MARKER_PREFIX) {
            return true;
        }
    }
    if install_dir.join("LyraEQ.exe").is_file()
        || install_dir.join(win::LYRA_UNINSTALLER_FILE).is_file()
    {
        return true;
    }
    contains_utf16le(dll_bytes, "LyraEQRoom")
}

//
// Inspect an installation directory and classify Equalizer APO before any files
// are changed. All bundled engine files must match byte-for-byte to be current;
// any mismatch in a Lyra-installed engine is an outdated version, while a
// foreign Equalizer APO installation without Lyra markers is legacy.
//
pub fn inspect_existing_engine(install_dir: &Path) -> ExistingEngine {
    let dll = install_dir.join("EqualizerAPO.dll");
    if !dll.is_file() {
        return ExistingEngine::None;
    }
    if engine_files_match_embedded(install_dir) {
        return ExistingEngine::Refined {
            path: install_dir.to_path_buf(),
        };
    }
    let dll_bytes = fs::read(&dll).unwrap_or_default();
    if is_lyra_engine_install(install_dir, &dll_bytes) {
        ExistingEngine::Outdated {
            path: install_dir.to_path_buf(),
        }
    } else {
        ExistingEngine::Legacy {
            path: install_dir.to_path_buf(),
        }
    }
}

fn backup_location_parts(install_dir: &Path) -> (PathBuf, String) {
    let stem = install_dir
        .file_name()
        .and_then(|name| name.to_str())
        .filter(|name| !name.is_empty())
        .unwrap_or("EqualizerAPO")
        .to_string();
    let parent = install_dir
        .parent()
        .filter(|path| !path.as_os_str().is_empty())
        .map(Path::to_path_buf)
        .unwrap_or_else(|| PathBuf::from("."));
    (parent, stem)
}

pub fn legacy_backup_preview(install_dir: &Path) -> String {
    let (parent, stem) = backup_location_parts(install_dir);
    parent
        .join(format!("{}-legacy-backup-<timestamp>", stem))
        .to_string_lossy()
        .to_string()
}

fn copy_directory_tree(source: &Path, destination: &Path) -> Result<(u64, u64), String> {
    let entries = fs::read_dir(source)
        .map_err(|error| format!("read backup source {}: {}", source.display(), error))?;
    let mut files = 0u64;
    let mut bytes = 0u64;
    for entry in entries {
        let entry = entry.map_err(|error| {
            format!("read backup source {}: {}", source.display(), error)
        })?;
        let file_type = entry.file_type().map_err(|error| {
            format!("inspect backup source {}: {}", entry.path().display(), error)
        })?;
        let target = destination.join(entry.file_name());
        if file_type.is_dir() {
            fs::create_dir_all(&target)
                .map_err(|error| format!("create backup folder {}: {}", target.display(), error))?;
            let (child_files, child_bytes) = copy_directory_tree(&entry.path(), &target)?;
            files += child_files;
            bytes += child_bytes;
        } else if file_type.is_file() {
            let copied = fs::copy(entry.path(), &target).map_err(|error| {
                format!(
                    "copy {} to backup {}: {}",
                    entry.path().display(),
                    target.display(),
                    error
                )
            })?;
            files += 1;
            bytes += copied;
        }
    }
    Ok((files, bytes))
}

fn create_legacy_backup(install_dir: &Path) -> Result<(PathBuf, u64, u64), String> {
    let (parent, stem) = backup_location_parts(install_dir);
    let timestamp = win::local_timestamp();
    let mut backup = parent.join(format!("{}-legacy-backup-{}", stem, timestamp));
    let mut suffix = 2u32;
    while backup.exists() {
        backup = parent.join(format!(
            "{}-legacy-backup-{}-{}",
            stem, timestamp, suffix
        ));
        suffix += 1;
    }
    fs::create_dir_all(&backup)
        .map_err(|error| format!("create legacy backup folder {}: {}", backup.display(), error))?;
    match copy_directory_tree(install_dir, &backup) {
        Ok((files, bytes)) => Ok((backup, files, bytes)),
        Err(error) => {
            let _ = fs::remove_dir_all(&backup);
            Err(error)
        }
    }
}

fn format_size(bytes: u64) -> String {
    if bytes >= 1024 * 1024 {
        format!("{:.1} MB", bytes as f64 / (1024.0 * 1024.0))
    } else if bytes >= 1024 {
        format!("{:.1} KB", bytes as f64 / 1024.0)
    } else {
        format!("{} bytes", bytes)
    }
}

fn write_file_replacing(path: &Path, bytes: &[u8]) -> Result<Option<PathBuf>, String> {
    if let Some(parent) = path.parent() {
        fs::create_dir_all(parent).map_err(|error| format!("create {}: {}", parent.display(), error))?;
    }
    let file_name = path
        .file_name()
        .and_then(|name| name.to_str())
        .unwrap_or("file");
    let temp = path.with_file_name(format!("{}.lyra-tmp", file_name));
    fs::write(&temp, bytes).map_err(|error| format!("write {}: {}", temp.display(), error))?;
    let mut moved_old: Option<PathBuf> = None;
    if path.exists() {
        let mut backup = path.with_file_name(format!("{}.old", file_name));
        let mut index = 1u32;
        while backup.exists() {
            backup = path.with_file_name(format!("{}.old.{}", file_name, index));
            index += 1;
        }
        if let Err(error) = fs::rename(path, &backup) {
            let _ = fs::remove_file(&temp);
            return Err(format!(
                "replace {}: {} (close Lyra EQ or stop the Windows Audio service and retry)",
                path.display(),
                error
            ));
        }
        moved_old = Some(backup);
    }
    if let Err(error) = fs::rename(&temp, path) {
        if let Some(backup) = &moved_old {
            let _ = fs::rename(backup, path);
        }
        let _ = fs::remove_file(&temp);
        return Err(format!("install {}: {}", path.display(), error));
    }
    Ok(moved_old)
}

fn copy_payload_file(path: &Path, bytes: &[u8], overwrite: bool) -> Result<Option<PathBuf>, String> {
    if !overwrite && path.exists() {
        return Ok(None);
    }
    write_file_replacing(path, bytes)
}

fn write_engine_marker(install_dir: &Path) -> Result<Option<PathBuf>, String> {
    let marker = format!("{}{}\r\n", ENGINE_MARKER_PREFIX, APP_VERSION);
    write_file_replacing(
        &install_dir.join(ENGINE_MARKER_FILE),
        marker.as_bytes(),
    )
}

fn schedule_self_delete(exe: &Path, install_dir: &Path) {
    let script = format!(
        "ping 127.0.0.1 -n 2 >nul & del /f /q \"{}\" >nul 2>&1 & rmdir \"{}\" >nul 2>&1",
        exe.display(),
        install_dir.display()
    );
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    let cmd = format!("{}\\System32\\cmd.exe", root);
    let _ = Command::new(cmd)
        .args(["/C", &script])
        .creation_flags(0x0800_0000)
        .spawn();
}

struct AudioServiceGuard {
    stopped: bool,
}

impl Drop for AudioServiceGuard {
    fn drop(&mut self) {
        if self.stopped {
            let _ = win::start_audio_service();
        }
    }
}

pub fn execute_install(plan: &InstallPlan, sender: &std::sync::mpsc::Sender<InstallEvent>) {
    let result = run_install(plan, sender);
    let _ = sender.send(InstallEvent::Done(result));
}

fn run_install(plan: &InstallPlan, sender: &std::sync::mpsc::Sender<InstallEvent>) -> Result<InstallOutcome, String> {
    let install_dir = &plan.install_dir;
    emit_progress(sender, 4, "Inspecting existing Equalizer APO installation");
    let previous_engine = inspect_existing_engine(install_dir);
    match &previous_engine {
        ExistingEngine::Legacy { path } => emit_log(
            sender,
            format!(
                "Legacy Equalizer APO installation detected at {} — it will be upgraded to the refined engine bundled with Lyra EQ",
                path.display()
            ),
        ),
        ExistingEngine::Refined { path } => emit_log(
            sender,
            format!(
                "Refined Equalizer APO installation detected at {} — already using the current bundled engine, skipping legacy backup",
                path.display()
            ),
        ),
        ExistingEngine::Outdated { path } => emit_log(
            sender,
            format!(
                "{} Location: {} — updating the bundled Equalizer APO engine while preserving configuration and device setup",
                OUTDATED_ENGINE_NOTICE,
                path.display()
            ),
        ),
        ExistingEngine::None => emit_log(
            sender,
            "No existing Equalizer APO installation detected — installing the refined engine",
        ),
    }

    let mut legacy_backup: Option<PathBuf> = None;
    if previous_engine.is_legacy() {
        emit_progress(sender, 8, "Backing up legacy Equalizer APO installation");
        emit_log(
            sender,
            "Backing up the existing Equalizer APO installation before replacing any files",
        );
        let (backup_path, files, bytes) = create_legacy_backup(install_dir)
            .map_err(|error| format!("back up legacy Equalizer APO installation: {}", error))?;
        if let Err(error) = win::export_equalizerapo_registry(&backup_path) {
            emit_log(
                sender,
                format!("Warning: could not export legacy Equalizer APO registry: {}", error),
            );
        }
        emit_log(
            sender,
            format!(
                "Legacy Equalizer APO backup complete: {} files ({}) saved to {}",
                files,
                format_size(bytes),
                backup_path.display()
            ),
        );
        legacy_backup = Some(backup_path);
        emit_progress(sender, 14, "Legacy Equalizer APO backup complete");
    }

    emit_progress(sender, 16, "Preparing installation folders");
    fs::create_dir_all(install_dir)
        .map_err(|error| format!("create {}: {}", install_dir.display(), error))?;
    let config_dir = install_dir.join("config");
    fs::create_dir_all(&config_dir)
        .map_err(|error| format!("create {}: {}", config_dir.display(), error))?;

    emit_progress(sender, 18, "Stopping Windows Audio service");
    let mut audio_guard = AudioServiceGuard { stopped: false };
    match win::stop_audio_service() {
        Ok(()) => {
            audio_guard.stopped = true;
            emit_log(sender, "Windows Audio service stopped");
        }
        Err(error) => emit_log(sender, format!("Warning: could not stop Windows Audio service: {}", error)),
    }

    let mut old_files: Vec<PathBuf> = Vec::new();
    let total_files = PAYLOAD.len() + 2;
    for (index, file) in PAYLOAD.iter().enumerate() {
        emit_progress(
            sender,
            20 + ((index as u32 * 36) / total_files as u32) as u8,
            format!("Installing {}", file.relative_path),
        );
        let target = install_dir.join(file.relative_path);
        match copy_payload_file(&target, file.bytes, file.overwrite) {
            Ok(Some(old)) => old_files.push(old),
            Ok(None) => {}
            Err(error) => return Err(error),
        }
    }
    if let Some(old) = write_engine_marker(install_dir)? {
        old_files.push(old);
    }
    if previous_engine.is_legacy() {
        emit_log(sender, "Legacy Equalizer APO installation upgraded to the refined Lyra EQ engine");
    } else if previous_engine.is_outdated() {
        emit_log(
            sender,
            format!("Lyra Equalizer APO engine updated to version {}", APP_VERSION),
        );
    }

    emit_progress(sender, 56, "Preparing default configuration");
    let config_file = config_dir.join("config.txt");
    if !config_file.exists() {
        if let Some(old) = write_file_replacing(&config_file, DEFAULT_CONFIG)? {
            old_files.push(old);
        }
        emit_log(sender, "Created default Lyra EQ config.txt");
    } else {
        emit_log(sender, "Preserving existing config.txt");
    }

    emit_progress(sender, 60, "Granting config folder write access");
    match win::grant_config_directory_access(&config_dir) {
        Ok(()) => emit_log(sender, "Config folder writable by all users"),
        Err(error) => emit_log(sender, format!("Warning: could not update config folder permissions: {}", error)),
    }

    emit_progress(sender, 65, "Registering Equalizer APO audio engine");
    let dll_path = install_dir.join("EqualizerAPO.dll");
    win::register_apo_dll(&dll_path)?;
    emit_log(sender, "EqualizerAPO.dll registered");

    emit_progress(sender, 72, "Writing Equalizer APO registry configuration");
    let start_menu_folder = if plan.start_menu_shortcut {
        plan.start_menu_folder.trim()
    } else {
        ""
    };
    let legacy_backup_to_store = match &previous_engine {
        ExistingEngine::Legacy { .. } => legacy_backup.clone(),
        ExistingEngine::Refined { .. } | ExistingEngine::Outdated { .. } => {
            legacy_backup.clone().or_else(win::existing_legacy_backup_path)
        }
        ExistingEngine::None => None,
    };
    win::write_install_registry(
        install_dir,
        start_menu_folder,
        legacy_backup_to_store.as_deref(),
    )?;
    win::set_disable_protected_audio_dg()?;
    emit_log(sender, "Equalizer APO registry configuration written");

    emit_progress(sender, 78, "Configuring selected audio devices");
    let device_count = plan.devices.len().max(1);
    for (index, selection) in plan.devices.iter().enumerate() {
        let percent = 78 + ((index as u32 * 14) / device_count as u32) as u8;
        emit_progress(sender, percent, format!("Configuring {}", selection.device.name));
        let installed = win::device_is_installed(&selection.device);
        if selection.selected {
            if installed {
                emit_log(
                    sender,
                    format!(
                        "{}: existing Equalizer APO device configuration preserved",
                        selection.device.name
                    ),
                );
            } else {
                win::install_device(&selection.device)?;
                emit_log(sender, format!("{}: enabled for Lyra EQ", selection.device.name));
            }
        } else if installed {
            win::uninstall_device(&selection.device)?;
            emit_log(sender, format!("{}: removed Equalizer APO support", selection.device.name));
        }
    }

    emit_progress(sender, 92, "Creating shortcuts and uninstaller");
    let program_exe = install_dir.join("LyraEQ.exe");
    let setup_exe = std::env::current_exe().map_err(|error| format!("current exe: {}", error))?;
    let uninstaller = install_dir.join(win::LYRA_UNINSTALLER_FILE);
    if setup_exe != uninstaller {
        let installer_bytes = fs::read(&setup_exe).map_err(|error| format!("read setup exe: {}", error))?;
        if let Some(old) = write_file_replacing(&uninstaller, &installer_bytes)? {
            old_files.push(old);
        }
    }
    let start_menu_root = win::start_menu_programs_dir();
    if !start_menu_folder.is_empty() {
        let folder = start_menu_root.join(start_menu_folder);
        if let Err(error) = win::create_shortcut(
            &folder.join("Lyra EQ.lnk"),
            &program_exe,
            "",
            install_dir,
            "Lyra EQ audio equalizer and room simulator",
        ) {
            emit_log(sender, format!("Warning: could not create Start Menu shortcut: {}", error));
        }
        let _ = win::create_shortcut(
            &folder.join("Uninstall Lyra EQ.lnk"),
            &uninstaller,
            "",
            install_dir,
            "Uninstall Lyra EQ",
        );
    }
    if plan.desktop_shortcut {
        if let Err(error) = win::create_shortcut(
            &win::public_desktop_dir().join("Lyra EQ.lnk"),
            &program_exe,
            "",
            install_dir,
            "Lyra EQ audio equalizer and room simulator",
        ) {
            emit_log(sender, format!("Warning: could not create Desktop shortcut: {}", error));
        }
    }

    emit_progress(sender, 95, "Writing uninstall information");
    win::write_uninstall_registry(install_dir, APP_VERSION, PUBLISHER)?;

    emit_progress(sender, 97, "Starting Windows Audio service");
    audio_guard.stopped = false;
    match win::start_audio_service() {
        Ok(()) => emit_log(sender, "Windows Audio service started"),
        Err(error) => emit_log(
            sender,
            format!("Warning: could not start Windows Audio service (a reboot may be required): {}", error),
        ),
    }

    for old in old_files {
        if fs::remove_file(&old).is_err() {
            emit_log(sender, format!("Old file kept until reboot: {}", old.display()));
        }
    }

    emit_log(sender, "Installation complete");
    emit_progress(sender, 100, "Installation complete");
    Ok(InstallOutcome {
        previous_engine,
        legacy_backup,
    })
}

pub fn execute_uninstall(sender: Option<&std::sync::mpsc::Sender<InstallEvent>>) {
    let result = run_uninstall(sender).map(|()| InstallOutcome {
        previous_engine: ExistingEngine::None,
        legacy_backup: None,
    });
    if let Some(sender) = sender {
        let _ = sender.send(InstallEvent::Done(result));
    }
}

pub fn uninstall_now() -> Result<(), String> {
    run_uninstall(None)
}

fn copy_restore_tree(source: &Path, destination: &Path, root: bool) -> Result<(), String> {
    fs::create_dir_all(destination)
        .map_err(|error| format!("create {}: {}", destination.display(), error))?;
    let entries = fs::read_dir(source)
        .map_err(|error| format!("read backup {}: {}", source.display(), error))?;
    for entry in entries {
        let entry = entry
            .map_err(|error| format!("read backup {}: {}", source.display(), error))?;
        let name = entry.file_name();
        let name_text = name.to_string_lossy().to_ascii_lowercase();
        if root && (name_text == "config" || name_text == "equalizerapo.reg") {
            continue;
        }
        let file_type = entry.file_type().map_err(|error| {
            format!("inspect backup {}: {}", entry.path().display(), error)
        })?;
        let target = destination.join(&name);
        if file_type.is_dir() {
            copy_restore_tree(&entry.path(), &target, false)?;
        } else if file_type.is_file() {
            fs::copy(entry.path(), &target).map_err(|error| {
                format!(
                    "restore {} to {}: {}",
                    entry.path().display(),
                    target.display(),
                    error
                )
            })?;
        }
    }
    Ok(())
}

fn restore_legacy_backup(backup_dir: &Path, install_dir: &Path) -> Result<(), String> {
    let backup_dll = backup_dir.join("EqualizerAPO.dll");
    if !backup_dll.is_file() {
        return Err(format!(
            "legacy backup {} does not contain EqualizerAPO.dll",
            backup_dir.display()
        ));
    }
    copy_restore_tree(backup_dir, install_dir, true)?;
    let _ = fs::remove_file(install_dir.join(ENGINE_MARKER_FILE));
    win::import_equalizerapo_registry(backup_dir)?;
    win::register_apo_dll(&install_dir.join("EqualizerAPO.dll"))?;
    Ok(())
}

fn run_uninstall(sender: Option<&std::sync::mpsc::Sender<InstallEvent>>) -> Result<(), String> {
    let progress = |percent: u8, text: &str| {
        if let Some(sender) = sender {
            emit_progress(sender, percent, text.to_string());
        }
    };
    let log = |text: &str| {
        if let Some(sender) = sender {
            emit_log(sender, text.to_string());
        }
    };
    let current_exe = std::env::current_exe().map_err(|error| format!("current exe: {}", error))?;
    let current_dir = current_exe
        .parent()
        .map(Path::to_path_buf)
        .unwrap_or_else(|| PathBuf::from("."));
    let install_dir = if current_dir.join("EqualizerAPO.dll").exists() || current_dir.join("LyraEQ.exe").exists() {
        current_dir.clone()
    } else {
        win::existing_install_path().unwrap_or(current_dir.clone())
    };
    let start_menu_folder = win::existing_start_menu_folder();
    let mut failures: Vec<String> = Vec::new();
    let legacy_backup = win::existing_legacy_backup_path();
    let restore_backup = legacy_backup
        .as_ref()
        .map(|dir| dir.join("EqualizerAPO.dll").is_file())
        .unwrap_or(false);
    let mut audio_guard = AudioServiceGuard { stopped: false };

    if restore_backup {
        progress(5, "Stopping Windows Audio service");
        if let Err(error) = win::stop_audio_service() {
            log(&format!("Warning: could not stop Windows Audio service: {}", error));
        } else {
            audio_guard.stopped = true;
        }
        progress(20, "Restoring previous Equalizer APO installation");
        if let Some(backup_dir) = &legacy_backup {
            match restore_legacy_backup(backup_dir, &install_dir) {
                Ok(()) => log(
                    "Previous Equalizer APO installation restored; device integration kept for other applications",
                ),
                Err(error) => {
                    let message = format!("restore previous Equalizer APO installation: {}", error);
                    log(&format!("Warning: {}", message));
                    failures.push(message);
                }
            }
        }
    } else {
        if let Some(backup_dir) = &legacy_backup {
            log(&format!(
                "Warning: legacy backup {} is incomplete; keeping refined Equalizer APO engine",
                backup_dir.display()
            ));
        }
        log("Keeping refined Equalizer APO engine installed for other applications");
    }

    progress(65, "Removing Lyra EQ shortcuts and registry entries");
    if !start_menu_folder.trim().is_empty() {
        let folder = win::start_menu_programs_dir().join(start_menu_folder.trim());
        win::remove_shortcut(&folder.join("Lyra EQ.lnk"));
        win::remove_shortcut(&folder.join("Uninstall Lyra EQ.lnk"));
        win::remove_directory_if_empty(&folder);
    }
    win::remove_shortcut(&win::public_desktop_dir().join("Lyra EQ.lnk"));
    win::remove_install_registry();

    progress(80, "Removing Lyra EQ application files");
    let _ = fs::remove_file(install_dir.join("LyraEQ.exe"));
    let _ = fs::remove_file(install_dir.join("LyraEQBackend.dll"));
    let _ = fs::remove_file(install_dir.join(win::LYRA_UNINSTALLER_FILE));

    if audio_guard.stopped {
        progress(92, "Starting Windows Audio service");
        audio_guard.stopped = false;
        if let Err(error) = win::start_audio_service() {
            let message = format!("restart Windows Audio service: {}", error);
            log(&format!("Warning: {}", message));
            failures.push(message);
        }
    }

    progress(100, "Uninstall complete");
    let is_installed_uninstaller = current_exe
        .parent()
        .map(|parent| parent == install_dir.as_path())
        .unwrap_or(false)
        && current_exe
            .file_name()
            .map(|name| {
                let lower = name.to_string_lossy().to_ascii_lowercase();
                lower == "uninstall.exe" || lower == "lyraeq-uninstall.exe"
            })
            .unwrap_or(false);
    if is_installed_uninstaller {
        schedule_self_delete(&current_exe, &install_dir);
    }
    if failures.is_empty() {
        Ok(())
    } else {
        Err(failures.join("\n"))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn write_embedded_engine_files(install_dir: &Path) {
        fs::create_dir_all(install_dir).unwrap();
        for engine_file in ENGINE_FILES {
            let bytes = payload_bytes(engine_file).unwrap();
            fs::write(install_dir.join(engine_file), bytes).unwrap();
        }
    }

    #[test]
    fn detects_legacy_and_refined_engine_and_backs_up_legacy() {
        let base = std::env::temp_dir().join(format!(
            "lyra-installer-engine-test-{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        let install_dir = base.join("EqualizerAPO");
        assert_eq!(inspect_existing_engine(&install_dir), ExistingEngine::None);

        fs::create_dir_all(install_dir.join("config")).unwrap();
        fs::create_dir_all(install_dir.join("qt")).unwrap();
        fs::write(
            install_dir.join("EqualizerAPO.dll"),
            b"legacy-engine-bytes",
        )
        .unwrap();
        fs::write(install_dir.join("Editor.exe"), b"legacy-editor").unwrap();
        fs::write(install_dir.join("config").join("config.txt"), b"Preamp: -1\n").unwrap();
        fs::write(install_dir.join("qt").join("Qt6Core.dll"), b"qt").unwrap();

        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Legacy {
                path: install_dir.clone()
            }
        );
        assert!(legacy_backup_preview(&install_dir).contains("-legacy-backup-<timestamp>"));

        let (backup, files, bytes) = create_legacy_backup(&install_dir).unwrap();
        assert!(backup.starts_with(&base));
        assert!(backup
            .file_name()
            .unwrap()
            .to_string_lossy()
            .contains("-legacy-backup-"));
        assert_eq!(files, 4);
        assert!(bytes > 0);
        assert_eq!(
            fs::read(backup.join("EqualizerAPO.dll")).unwrap(),
            b"legacy-engine-bytes"
        );
        assert_eq!(
            fs::read(backup.join("Editor.exe")).unwrap(),
            b"legacy-editor"
        );
        assert_eq!(
            fs::read(backup.join("config").join("config.txt")).unwrap(),
            b"Preamp: -1\n"
        );
        assert_eq!(
            fs::read(backup.join("qt").join("Qt6Core.dll")).unwrap(),
            b"qt"
        );

        write_embedded_engine_files(&install_dir);
        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Refined {
                path: install_dir.clone()
            }
        );
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn detects_outdated_lyra_engine_when_any_bundled_engine_file_differs() {
        let base = std::env::temp_dir().join(format!(
            "lyra-installer-outdated-test-{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        let install_dir = base.join("LyraEQ");
        write_embedded_engine_files(&install_dir);
        fs::write(
            install_dir.join(ENGINE_MARKER_FILE),
            format!("{}0.0.8\r\n", ENGINE_MARKER_PREFIX),
        )
        .unwrap();
        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Refined {
                path: install_dir.clone()
            }
        );

        fs::write(install_dir.join("fftw3f.dll"), b"older-lyra-fftw").unwrap();
        let outdated = inspect_existing_engine(&install_dir);
        assert_eq!(
            outdated,
            ExistingEngine::Outdated {
                path: install_dir.clone()
            }
        );
        assert!(outdated.is_outdated());
        assert!(!outdated.is_legacy());
        assert!(!outdated.is_refined());
        assert_eq!(outdated.path(), Some(install_dir.as_path()));

        write_embedded_engine_files(&install_dir);
        fs::remove_file(install_dir.join(ENGINE_MARKER_FILE)).unwrap();
        fs::write(install_dir.join("sndfile.dll"), b"older-lyra-sndfile").unwrap();
        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Outdated {
                path: install_dir.clone()
            }
        );

        fs::write(
            install_dir.join(ENGINE_MARKER_FILE),
            format!("{}{}\r\n", ENGINE_MARKER_PREFIX, "0.0.8"),
        )
        .unwrap();
        fs::write(install_dir.join("EqualizerAPO.dll"), b"older-lyra-engine").unwrap();
        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Outdated {
                path: install_dir.clone()
            }
        );

        for engine_file in ENGINE_FILES {
            let entry = PAYLOAD
                .iter()
                .find(|file| file.relative_path.eq_ignore_ascii_case(engine_file))
                .unwrap();
            copy_payload_file(
                &install_dir.join(engine_file),
                entry.bytes,
                entry.overwrite,
            )
            .unwrap();
        }
        write_engine_marker(&install_dir).unwrap();
        assert_eq!(
            inspect_existing_engine(&install_dir),
            ExistingEngine::Refined {
                path: install_dir.clone()
            }
        );
        let marker = fs::read_to_string(install_dir.join(ENGINE_MARKER_FILE)).unwrap();
        assert_eq!(marker, format!("{}{}\r\n", ENGINE_MARKER_PREFIX, APP_VERSION));
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn restoring_legacy_backup_preserves_config_and_skips_registry_export() {
        let base = std::env::temp_dir().join(format!(
            "lyra-installer-restore-test-{}",
            std::process::id()
        ));
        let _ = fs::remove_dir_all(&base);
        let backup = base.join("backup");
        let install = base.join("install");
        fs::create_dir_all(backup.join("config")).unwrap();
        fs::create_dir_all(backup.join("qt")).unwrap();
        fs::create_dir_all(install.join("config")).unwrap();
        fs::write(backup.join("EqualizerAPO.dll"), b"legacy-engine").unwrap();
        fs::write(backup.join("Uninstall.exe"), b"legacy-uninstaller").unwrap();
        fs::write(backup.join("EqualizerAPO.reg"), b"registry export").unwrap();
        fs::write(backup.join("config").join("config.txt"), b"old config").unwrap();
        fs::write(backup.join("qt").join("Qt6Core.dll"), b"qt").unwrap();
        fs::write(install.join("EqualizerAPO.dll"), b"refined-engine").unwrap();
        fs::write(install.join("config").join("config.txt"), b"current config").unwrap();

        copy_restore_tree(&backup, &install, true).unwrap();

        assert_eq!(fs::read(install.join("EqualizerAPO.dll")).unwrap(), b"legacy-engine");
        assert_eq!(fs::read(install.join("Uninstall.exe")).unwrap(), b"legacy-uninstaller");
        assert_eq!(
            fs::read(install.join("config").join("config.txt")).unwrap(),
            b"current config"
        );
        assert_eq!(fs::read(install.join("qt").join("Qt6Core.dll")).unwrap(), b"qt");
        assert!(!install.join("EqualizerAPO.reg").exists());
        let _ = fs::remove_dir_all(&base);
    }
}

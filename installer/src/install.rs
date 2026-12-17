//! Installation and uninstallation steps for the Lyra EQ setup wizard.

use crate::payload::{
    APP_VERSION, DEFAULT_CONFIG, KNOWN_INSTALL_FILES, PAYLOAD, PUBLISHER,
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
    pub desktop_shortcut: bool,
    pub launch_after_install: bool,
    pub devices: Vec<DeviceSelection>,
}

pub enum InstallEvent {
    Progress(u8, String),
    Log(String),
    Done(Result<(), String>),
}

fn emit_progress(sender: &std::sync::mpsc::Sender<InstallEvent>, percent: u8, text: impl Into<String>) {
    let _ = sender.send(InstallEvent::Progress(percent, text.into()));
}

fn emit_log(sender: &std::sync::mpsc::Sender<InstallEvent>, text: impl Into<String>) {
    let _ = sender.send(InstallEvent::Log(text.into()));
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

fn run_install(plan: &InstallPlan, sender: &std::sync::mpsc::Sender<InstallEvent>) -> Result<(), String> {
    let install_dir = &plan.install_dir;
    emit_progress(sender, 4, "Preparing installation folders");
    fs::create_dir_all(install_dir)
        .map_err(|error| format!("create {}: {}", install_dir.display(), error))?;
    let config_dir = install_dir.join("config");
    fs::create_dir_all(&config_dir)
        .map_err(|error| format!("create {}: {}", config_dir.display(), error))?;

    emit_progress(sender, 8, "Stopping Windows Audio service");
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
            15 + ((index as u32 * 40) / total_files as u32) as u8,
            format!("Installing {}", file.relative_path),
        );
        let target = install_dir.join(file.relative_path);
        match copy_payload_file(&target, file.bytes, file.overwrite) {
            Ok(Some(old)) => old_files.push(old),
            Ok(None) => {}
            Err(error) => return Err(error),
        }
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
    win::write_install_registry(install_dir, &plan.start_menu_folder)?;
    win::set_disable_protected_audio_dg()?;
    emit_log(sender, "Equalizer APO registry configuration written");

    emit_progress(sender, 78, "Configuring selected audio devices");
    let device_count = plan.devices.len().max(1);
    for (index, selection) in plan.devices.iter().enumerate() {
        let percent = 78 + ((index as u32 * 14) / device_count as u32) as u8;
        emit_progress(sender, percent, format!("Configuring {}", selection.device.name));
        let installed = win::device_is_installed(&selection.device);
        if selection.selected {
            win::install_device(&selection.device)?;
            emit_log(sender, format!("{}: enabled for Lyra EQ", selection.device.name));
        } else if installed {
            win::uninstall_device(&selection.device)?;
            emit_log(sender, format!("{}: removed Equalizer APO support", selection.device.name));
        }
    }

    emit_progress(sender, 92, "Creating shortcuts and uninstaller");
    let program_exe = install_dir.join("LyraEQ.exe");
    let setup_exe = std::env::current_exe().map_err(|error| format!("current exe: {}", error))?;
    let uninstaller = install_dir.join("Uninstall.exe");
    if setup_exe != uninstaller {
        let installer_bytes = fs::read(&setup_exe).map_err(|error| format!("read setup exe: {}", error))?;
        if let Some(old) = write_file_replacing(&uninstaller, &installer_bytes)? {
            old_files.push(old);
        }
    }
    let start_menu_root = win::start_menu_programs_dir();
    if !plan.start_menu_folder.trim().is_empty() {
        let folder = start_menu_root.join(plan.start_menu_folder.trim());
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
    Ok(())
}

pub fn execute_uninstall(sender: Option<&std::sync::mpsc::Sender<InstallEvent>>) {
    let result = run_uninstall(sender);
    if let Some(sender) = sender {
        let _ = sender.send(InstallEvent::Done(result));
    }
}

pub fn uninstall_now() -> Result<(), String> {
    run_uninstall(None)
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

    progress(5, "Stopping Windows Audio service");
    let mut audio_guard = AudioServiceGuard { stopped: false };
    if let Err(error) = win::stop_audio_service() {
        log(&format!("Warning: could not stop Windows Audio service: {}", error));
    } else {
        audio_guard.stopped = true;
    }

    progress(15, "Removing audio device integration");
    for device in win::enumerate_devices() {
        if win::device_is_installed(&device) {
            if let Err(error) = win::uninstall_device(&device) {
                let message = format!("{}: {}", device.name, error);
                log(&format!("Warning: could not remove {}", message));
                failures.push(message);
            } else {
                log(&format!("{}: Equalizer APO support removed", device.name));
            }
        }
    }

    progress(45, "Unregistering Equalizer APO audio engine");
    let dll = install_dir.join("EqualizerAPO.dll");
    if dll.exists() {
        if let Err(error) = win::unregister_apo_dll(&dll) {
            let message = format!("unregister EqualizerAPO.dll: {}", error);
            log(&format!("Warning: {}", message));
            failures.push(message);
        }
    }
    win::clear_disable_protected_audio_dg();

    progress(60, "Removing shortcuts and registry entries");
    if !start_menu_folder.trim().is_empty() {
        let folder = win::start_menu_programs_dir().join(start_menu_folder.trim());
        win::remove_shortcut(&folder.join("Lyra EQ.lnk"));
        win::remove_shortcut(&folder.join("Uninstall Lyra EQ.lnk"));
        win::remove_directory_if_empty(&folder);
    }
    win::remove_shortcut(&win::public_desktop_dir().join("Lyra EQ.lnk"));
    win::remove_install_registry();

    progress(75, "Removing installed files");
    for relative in KNOWN_INSTALL_FILES {
        let path = install_dir.join(relative);
        let _ = fs::remove_file(path);
    }
    let _ = fs::remove_file(install_dir.join("Uninstall.exe"));

    progress(90, "Starting Windows Audio service");
    audio_guard.stopped = false;
    if let Err(error) = win::start_audio_service() {
        let message = format!("restart Windows Audio service: {}", error);
        log(&format!("Warning: {}", message));
        failures.push(message);
    }

    progress(100, "Uninstall complete");
    let is_installed_uninstaller = current_exe
        .parent()
        .map(|parent| parent == install_dir.as_path())
        .unwrap_or(false)
        && current_exe
            .file_name()
            .map(|name| name.to_string_lossy().eq_ignore_ascii_case("uninstall.exe"))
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

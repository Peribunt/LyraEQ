use super::*;
use std::fs;
use std::io::{ErrorKind, Write};
use std::os::windows::fs::MetadataExt;

const DLL: &str = "EqualizerAPO.dll";
const ROOM_DRIVER: &[u8] = include_bytes!(concat!(env!("LYRA_APO"), "/EqualizerAPO.dll"));
const PROTECTION: &str = "DisableProtectedAudioDG";
const FILES: &[(&str, &[u8])] = &[
    (DLL, ROOM_DRIVER),
    ("fftw3f.dll", include_bytes!(concat!(env!("LYRA_APO"), "/fftw3f.dll"))),
    ("fftw3f_threads.dll", include_bytes!(concat!(env!("LYRA_APO"), "/fftw3f_threads.dll"))),
    ("sndfile.dll", include_bytes!(concat!(env!("LYRA_APO"), "/sndfile.dll"))),
    ("License.txt", include_bytes!("../../../src/EqualizerAPO/License.txt")),
    ("msvcp140.dll", include_bytes!(concat!(env!("LYRA_CRT"), "/msvcp140.dll"))),
    ("msvcp140_2.dll", include_bytes!(concat!(env!("LYRA_CRT"), "/msvcp140_2.dll"))),
    ("vcruntime140.dll", include_bytes!(concat!(env!("LYRA_CRT"), "/vcruntime140.dll"))),
    ("vcruntime140_1.dll", include_bytes!(concat!(env!("LYRA_CRT"), "/vcruntime140_1.dll"))),
];

#[link(name = "shell32")]
extern "system" {
    fn SHGetFolderPathW(hwnd: *mut c_void, folder: i32, token: *mut c_void, flags: u32,
        path: *mut u16) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn MoveFileExW(source: *const u16, destination: *const u16, flags: u32) -> i32;
}

#[derive(Clone, Copy, PartialEq)]
pub(super) enum Change { Install, Remove, Keep, Update }

pub(super) struct Engine {
    root: PathBuf,
    driver: PathBuf,
    config: PathBuf,
    dll: PathBuf,
}

fn checked_dir(path: &Path) -> Result<(), String> {
    let meta = fs::symlink_metadata(path).map_err(|e| format!("{}: {e}", path.display()))?;
    if !meta.is_dir() || meta.file_attributes() & 0x400 != 0 {
        return Err(format!("Expected a regular directory at {}.", path.display()));
    }
    Ok(())
}

// COM registration is performed by regsvr32 outside the registry transaction.
// Never mistake an unreadable or partial installation for a fresh machine.
fn registration_key(path: &str) -> Result<Option<RegKey>, String> {
    let mut handle = 0;
    match unsafe { RegOpenKeyExW(HKEY_LOCAL_MACHINE, wide(path).as_ptr(), 0,
        KEY_READ | KEY_WOW64_64KEY, &mut handle) } {
        0 => Ok(Some(RegKey(handle))),
        2 => Ok(None),
        code => Err(format!("Cannot inspect {path}: error {code}")),
    }
}

pub(super) fn registered_dll() -> Result<Option<PathBuf>, String> {
    let mut servers = Vec::new();
    for guid in [PRE_MIX_GUID, POST_MIX_GUID] {
        let clsid = format!("{CLASSES_KEY}\\CLSID\\{guid}");
        let apo = format!("{CLASSES_KEY}\\AudioEngine\\AudioProcessingObjects\\{guid}");
        if registration_key(&clsid)?.is_none() && registration_key(&apo)?.is_none() { continue; }
        let server = registration_key(&format!("{clsid}\\InprocServer32"))?
            .and_then(|key| key.get_string(""))
            .ok_or("Incomplete Equalizer APO registration. Repair that installation first.")?;
        servers.push(server);
    }
    if servers.is_empty() { return Ok(None); }
    if servers.len() != 2 || !servers[0].eq_ignore_ascii_case(&servers[1]) || !apo_registered() {
        return Err("The existing Equalizer APO registrations are inconsistent. Repair them first.".into());
    }
    Ok(Some(PathBuf::from(&servers[0])))
}

// A same-volume rename atomically replaces the DLL. Dropping an uninstalled
// payload (including a failed service stop) leaves the live driver intact.
struct StagedDriver(PathBuf);

impl StagedDriver {
    fn write(dir: &Path) -> Result<Self, String> {
        let path = dir.join(format!("LyraRoom-{}.tmp", std::process::id()));
        let mut file = fs::File::create_new(&path).map_err(|e| format!("Create {}: {e}",path.display()))?;
        let staged = Self(path);
        let result = file.write_all(ROOM_DRIVER).and_then(|_| file.sync_all());
        drop(file);
        result.map_err(|e| format!("Write {}: {e}",staged.0.display()))?;
        Ok(staged)
    }

    fn install(self, dll: &Path) -> Result<(), String> {
        fs::rename(&self.0, dll).map_err(|e| format!("Replace the Desk driver at {}: {e}",dll.display()))
    }
}

impl Drop for StagedDriver {
    fn drop(&mut self) { let _ = fs::remove_file(&self.0); }
}

#[test]
fn driver_update_preserves_old_audio_until_commit() {
    use std::os::windows::fs::OpenOptionsExt;
    let dir = std::env::temp_dir().join(format!("LyraRoomTest-{}",std::process::id()));
    fs::create_dir(&dir).unwrap();
    let dll = dir.join(DLL);
    fs::write(&dll,b"previous driver").unwrap();
    let locked = fs::File::options().read(true).share_mode(1).open(&dll).unwrap();
    assert!(StagedDriver::write(&dir).unwrap().install(&dll).is_err());
    drop(locked);
    assert_eq!(fs::read(&dll).unwrap(), b"previous driver");
    StagedDriver::write(&dir).unwrap().install(&dll).unwrap();
    assert_eq!(fs::read(&dll).unwrap(), ROOM_DRIVER);
    fs::remove_file(dll).unwrap();
    fs::remove_dir(dir).unwrap();
}

impl Engine {
    pub(super) fn locate() -> Result<Self, String> {
        const CSIDL_PROGRAM_FILES: i32 = 0x26;
        let mut path = [0u16; 260];
        if unsafe { SHGetFolderPathW(null_mut(), CSIDL_PROGRAM_FILES, null_mut(), 0, path.as_mut_ptr()) } != 0 {
            return Err("Could not locate the 64-bit Program Files folder.".into());
        }
        let len = path.iter().position(|&c| c == 0).ok_or("Invalid Program Files path")?;
        let root = PathBuf::from(String::from_utf16_lossy(&path[..len])).join("Lyra Desk Audio");
        let driver = root.join("driver");
        Ok(Self { dll: driver.join(DLL), config: root.join("config"), root, driver })
    }

    pub(super) fn check_owned(&self) -> Result<(), String> {
        let tx = Transaction::begin()?;
        let owner = tx.read(OWNER)?.ok_or("Desk does not own this audio installation.")?;
        let key = tx.read(EQUALIZERAPO_KEY)?.ok_or("Missing Equalizer APO registration.")?;
        if owner.get_dword("OwnsEngine") != Some(1)
            || registered_dll()?.as_ref() != Some(&self.dll)
            || key.get_string("InstallPath").map(PathBuf::from).as_ref() != Some(&self.driver)
            || key.get_string("ConfigPath").map(PathBuf::from).as_ref() != Some(&self.config) {
            return Err("Desk cannot update a separate Equalizer APO installation.".into());
        }
        checked_dir(&self.root)?;
        checked_dir(&self.driver)?;
        let meta = fs::symlink_metadata(&self.dll).map_err(|e| format!("Inspect {}: {e}",self.dll.display()))?;
        if !meta.is_file() || meta.file_attributes() & 0x400 != 0 {
            return Err("Invalid audio driver path.".into());
        }
        Ok(())
    }

    pub(super) fn update_room(&self) -> Result<i32, String> {
        let staged = StagedDriver::write(&self.driver)?;
        audio::with_stopped_audio(|| {
            self.check_owned()?;
            staged.install(&self.dll)
        })
    }

    fn check_new_install(tx: &Transaction) -> Result<(), String> {
        if tx.read(OWNER)?.is_some() || tx.read(EQUALIZERAPO_KEY)?.is_some()
            || existing_install_path().is_some() || endpoints::any_users(tx)? {
            return Err("Existing Equalizer APO settings found without a registered engine. Repair or remove that installation first.".into());
        }
        Ok(())
    }

    fn configure_engine(&self, tx: &Transaction, installing: bool) -> Result<(), String> {
        if !installing {
            let server = registered_dll()?.ok_or("Equalizer APO registration changed. Please retry.")?;
            let config = config_path_from_registry().ok_or("The existing Equalizer APO has no ConfigPath.")?;
            if !server.is_absolute() || !server.is_file() || !config.is_absolute() || !config.is_dir() {
                return Err(format!("The existing Equalizer APO paths are missing or invalid. Repair that installation first.\nDriver: {}\nConfiguration: {}",server.display(),config.display()));
            }
            if tx.read(AUDIO_KEY)?.and_then(|key| key.get_dword(PROTECTION)) != Some(1) {
                return Err("The existing Equalizer APO installation has not enabled audio processing. Repair it in Device Selector first.".into());
            }
            tx.create(OWNER)?;
            return Ok(());
        }
        Self::check_new_install(tx)?;
        let owner = tx.new_key(OWNER)?;
        let engine = tx.new_key(EQUALIZERAPO_KEY)?;
        engine.set_string("InstallPath", &self.driver.to_string_lossy())?;
        engine.set_string("ConfigPath", &self.config.to_string_lossy())?;
        engine.set_string("EnableTrace", "false")?;
        owner.set_dword("OwnsEngine", 1)?;
        let (audio, _) = tx.create(AUDIO_KEY)?;
        owner.replace(PROTECTION, &audio.try_raw_value(PROTECTION)?)?;
        audio.set_dword(PROTECTION, 1)?;
        Ok(())
    }

    pub(super) fn last_detach(&self, tx: &Transaction, owner: &RegKey) -> Result<Change, String> {
        if owner.get_dword("CreatedChildKey") == Some(1) { tx.remove_empty(CHILD_APO_KEY)?; }
        // The driver may since have been adopted by a different installation,
        // including a device that is currently disconnected. Leave it intact.
        if owner.get_dword("OwnsEngine") != Some(1) || tx.read(CHILD_APO_KEY)?.is_some()
            || endpoints::any_users(tx)? || registered_dll()?.as_ref() != Some(&self.dll) {
            return Ok(Change::Keep);
        }
        let Some(key) = tx.read(EQUALIZERAPO_KEY)? else { return Ok(Change::Keep); };
        if key.get_string("InstallPath").map(PathBuf::from).as_ref() != Some(&self.driver)
            || key.get_string("ConfigPath").map(PathBuf::from).as_ref() != Some(&self.config) {
            return Ok(Change::Keep);
        }
        checked_dir(&self.root)?;
        checked_dir(&self.driver)?;
        drop(key);
        let (key, _) = tx.create(EQUALIZERAPO_KEY)?;
        key.replace("InstallPath", &None)?;
        key.replace("ConfigPath", &None)?;
        if key.get_string("EnableTrace").as_deref() == Some("false") { key.replace("EnableTrace", &None)?; }
        drop(key);
        tx.remove_empty(EQUALIZERAPO_KEY)?;
        let (audio, _) = tx.create(AUDIO_KEY)?;
        if audio.get_dword(PROTECTION) == Some(1) {
            audio.replace(PROTECTION, &owner.try_raw_value(PROTECTION)?)?;
        }
        Ok(Change::Remove)
    }

    fn stage(&self) -> Result<(), String> {
        match fs::create_dir(&self.root) {
            Ok(()) => (),
            Err(e) if e.kind() == ErrorKind::AlreadyExists => checked_dir(&self.root)?,
            Err(e) => return Err(format!("{}: {e}", self.root.display())),
        }
        // Only provision a new config directory. Never recursively re-ACL,
        // overwrite, or delete settings left by an earlier Desk installation.
        match fs::create_dir(&self.config) {
            Ok(()) => {
                // Finish all privileged file writes before granting access.
                // Users may edit contents but not replace the config directory.
                let path = self.config.join("config.txt");
                let initialize = fs::File::create_new(&path)
                    .and_then(|mut f| f.write_all(b"# Lyra Desk\r\nPreamp: 0 dB\r\n"))
                    .map_err(|e| format!("{}: {e}", path.display()))
                    .and_then(|()| run_command(&system32("icacls.exe"), &[
                        &self.config.to_string_lossy(), "/grant", "*S-1-5-32-545:(WD,AD)",
                        "*S-1-5-32-545:(OI)(CI)(IO)M", "/Q",
                    ]));
                if let Err(e) = initialize {
                    let _ = fs::remove_file(&path);
                    let _ = fs::remove_dir(&self.config);
                    return Err(e);
                }
            }
            Err(e) if e.kind() == ErrorKind::AlreadyExists => checked_dir(&self.config)?,
            Err(e) => return Err(format!("{}: {e}", self.config.display())),
        }
        fs::create_dir(&self.driver).map_err(|e| format!("{}: {e}", self.driver.display()))?;
        for &(name, bytes) in FILES {
            let file = self.driver.join(name);
            if let Err(e) = fs::File::create_new(&file).and_then(|mut f| f.write_all(bytes)) {
                self.remove_files();
                return Err(format!("{}: {e}", file.display()));
            }
        }
        Ok(())
    }

    fn remove_files(&self) -> bool {
        const DELAY_UNTIL_REBOOT: u32 = 4;
        let mut reboot = false;
        for &(name, _) in FILES {
            let file = self.driver.join(name);
            if let Err(e) = fs::remove_file(&file) {
                if e.kind() == ErrorKind::NotFound { continue; }
                if unsafe { MoveFileExW(wide_os(file.as_os_str()).as_ptr(), null(), DELAY_UNTIL_REBOOT) } == 0 {
                    show_warning(TITLE, &format!("Could not remove {}: {e}", file.display()));
                } else {
                    reboot = true;
                }
            }
        }
        if reboot {
            unsafe { MoveFileExW(wide_os(self.driver.as_os_str()).as_ptr(), null(), DELAY_UNTIL_REBOOT); }
            show_warning(TITLE, "Restart Windows to finish removing locked audio engine files.");
        } else {
            // Non-recursive removal leaves any other files in place.
            let _ = fs::remove_dir(&self.driver);
        }
        reboot
    }

    fn register(&self, install: bool) -> Result<(), String> {
        if install { register_apo_dll(&self.dll)?; } else { unregister_apo_dll(&self.dll)?; }
        if registered_dll()?.as_ref() != install.then_some(&self.dll) {
            return Err("Windows did not update both APO registrations.".into());
        }
        Ok(())
    }

    // regsvr32 cannot enlist in KTM. Restore the original registration before
    // audio restarts if registration, endpoint configuration or commit fails.
    fn change_registration(&self, installing: bool, remove_files: &mut bool,
        commit: impl FnOnce() -> Result<(), String>) -> Result<(), String> {
        let original = (!installing).then_some(&self.dll);
        if registered_dll()?.as_ref() != original {
            return Err("Equalizer APO registration changed. Please retry.".into());
        }
        if let Err(error) = self.register(installing).and_then(|()| commit()) {
            if !matches!(&registered_dll(), Ok(dll) if dll.as_ref() == original) {
                if let Err(rollback) = self.register(!installing) {
                    *remove_files = false;
                    return Err(format!("{error}\nCould not restore APO registration: {rollback}"));
                }
            }
            return Err(error);
        }
        *remove_files = !installing;
        Ok(())
    }

    pub(super) fn enable(&self, device: &AudioDevice, plan: Change) -> Result<i32, String> {
        let installing = plan == Change::Install;
        if installing {
            // Reject conflicting settings before provisioning files. Recheck in
            // the final transaction so a concurrent installation cannot be lost.
            Self::check_new_install(&Transaction::begin()?)?;
            self.stage()?;
        }
        let mut remove_files = installing;
        let result = audio::with_stopped_audio(|| {
            // Audiosrv shutdown and APO registration can write to the same
            // registry tree. Don't enlist endpoints until both have finished.
            let commit = || Transaction::update_output(|tx| {
                self.configure_engine(tx, installing)
                    .map_err(|error| format!("Prepare Equalizer APO for {}:\n{error}",device.name))?;
                endpoints::attach(tx, device)
                    .map_err(|error| format!("Configure {}:\n{error}",device.name))
            });
            if installing { self.change_registration(true, &mut remove_files, commit) }
            else { commit() }
        });
        if remove_files { self.remove_files(); }
        result
    }

    pub(super) fn disable(&self, detach: impl FnOnce(&Transaction) -> Result<Change, String>) -> Result<i32, String> {
        let mut remove_files = false;
        let result = audio::with_stopped_audio(|| {
            let tx = Transaction::begin()?;
            if detach(&tx)? == Change::Remove {
                self.change_registration(false, &mut remove_files, || tx.commit())
            } else {
                tx.commit()
            }
        });
        if remove_files && self.remove_files() { return result.map(|_| 3010); }
        result
    }
}

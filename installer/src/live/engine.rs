use super::*;
use std::fs;
use std::io::{ErrorKind, Write};
use std::os::windows::fs::MetadataExt;

pub(super) const DLL: &str = "EqualizerAPO.dll";
const PROTECTION: &str = "DisableProtectedAudioDG";
pub(super) const RUNTIME: &[(&str, &[u8])] = &[
    (DLL, include_bytes!(concat!(env!("LYRA_APO"), "/EqualizerAPO.dll"))),
    ("fftw3f.dll", include_bytes!(concat!(env!("LYRA_APO"), "/fftw3f.dll"))),
    ("fftw3f_threads.dll", include_bytes!(concat!(env!("LYRA_APO"), "/fftw3f_threads.dll"))),
    ("sndfile.dll", include_bytes!(concat!(env!("LYRA_APO"), "/sndfile.dll"))),
];
const PRIVATE_FILES: &[(&str, &[u8])] = &[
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

#[derive(Clone, Copy, Debug, PartialEq)]
pub(super) enum Change { Install, Remove, Keep, Update, Upgrade, Restore }

#[derive(PartialEq)]
pub(super) struct Engine {
    root: PathBuf,
    driver: PathBuf,
    config: PathBuf,
    dll: PathBuf,
    registered: bool,
}

pub(super) fn checked_dir(path: &Path) -> Result<(), String> {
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
        Ok(Self { dll: driver.join(DLL), config: root.join("config"), root, driver, registered: false })
    }

    // COM is authoritative. The APO and Studio registrations can point to
    // different folders; prefer the actual audio engine, not the app.
    pub(super) fn discover() -> Result<(Self, Change), String> {
        let mut engine = Self::locate()?;
        let server = registered_dll()?;
        engine.registered = server.is_some();
        let key = registration_key(EQUALIZERAPO_KEY)?;
        let installed = key.as_ref().and_then(|k| k.get_string("InstallPath")).map(PathBuf::from);
        let config = key.as_ref().and_then(|k| k.get_string("ConfigPath")).map(PathBuf::from);
        let candidates = [
            installed.clone(),
            Some(engine.root.with_file_name("EqualizerAPO")),
            Some(engine.driver.clone()),
            existing_install_path(),
        ];
        let dll = server.or_else(|| candidates.into_iter().flatten()
            .filter(|dir| dir.is_absolute())
            .map(|dir| dir.join(DLL)).find(|path| path.is_file()))
            .or_else(|| installed.as_ref().filter(|dir| dir.is_absolute() && dir.is_dir()
                && dir.join("fftw3f.dll").is_file()).map(|dir| dir.join(DLL)));
        let Some(dll) = dll else {
            if let Some(path) = config.filter(|dir| dir.is_absolute() && dir.is_dir()) {
                engine.config = path;
            }
            return Ok((engine, Change::Install));
        };
        if !dll.is_absolute() || !dll.file_name().is_some_and(|n| n.eq_ignore_ascii_case(std::ffi::OsStr::new(DLL))) {
            return Err(format!("Unexpected Equalizer APO server: {}", dll.display()));
        }
        let desk = dll.as_os_str().eq_ignore_ascii_case(engine.dll.as_os_str());
        engine.driver = dll.parent().unwrap().to_path_buf();
        engine.dll = dll;
        if desk { checked_dir(&engine.root)?; }
        engine.config = match &config {
            Some(path) if path.is_absolute() => path.clone(),
            Some(path) if !path.as_os_str().is_empty() => return Err("Invalid Equalizer APO configuration path.".into()),
            _ if desk => engine.config,
            _ => engine.driver.join("config"),
        };
        let mut change = files::inspect(&engine.driver, desk)?;
        if change == Change::Keep && (!engine.registered || installed.as_deref() != Some(&engine.driver)
            || config.as_ref() != Some(&engine.config) || !engine.config.is_dir()
            || registration_key(AUDIO_KEY)?.and_then(|key| key.get_dword(PROTECTION)) != Some(1)) {
            change = Change::Update;
        }
        Ok((engine, change))
    }

    pub(super) fn directory(&self) -> &Path { &self.driver }

    fn check_new_install(tx: &Transaction) -> Result<(), String> {
        if tx.read(OWNER)?.is_some() || endpoints::any_users(tx)? {
            return Err("Existing Equalizer APO settings found without a registered engine. Repair or remove that installation first.".into());
        }
        Ok(())
    }

    fn configure_engine(&self, tx: &Transaction, plan: Change, backup: Option<&Path>) -> Result<(), String> {
        if registered_dll()?.as_ref() != Some(&self.dll) {
            return Err("Equalizer APO registration changed. Please retry.".into());
        }
        if plan == Change::Install { Self::check_new_install(tx)?; }
        if plan == Change::Keep {
            tx.create(OWNER)?;
            return Ok(());
        }
        let (engine, created) = tx.create(EQUALIZERAPO_KEY)?;
        engine.set_string("InstallPath", &self.driver.to_string_lossy())?;
        engine.set_string("ConfigPath", &self.config.to_string_lossy())?;
        if created { engine.set_string("EnableTrace", "false")?; }
        let (audio, _) = tx.create(AUDIO_KEY)?;
        if plan == Change::Install {
            let owner = tx.new_key(OWNER)?;
            owner.set_dword("OwnsEngine", 1)?;
            owner.replace(PROTECTION, &audio.try_raw_value(PROTECTION)?)?;
        }
        if let Some(path) = backup {
            let (owner, _) = tx.create(OWNER)?;
            owner.set_string("LegacyBackup", &path.to_string_lossy())?;
            owner.set_string("LegacyEngine", &self.driver.to_string_lossy())?;
        }
        if audio.get_dword(PROTECTION) != Some(1) { audio.set_dword(PROTECTION, 1)?; }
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
        self.prepare_config()?;
        fs::create_dir(&self.driver).map_err(|e| format!("{}: {e}", self.driver.display()))?;
        for &(name, bytes) in RUNTIME.iter().chain(PRIVATE_FILES) {
            let file = self.driver.join(name);
            if let Err(e) = fs::File::create_new(&file).and_then(|mut f| f.write_all(bytes)) {
                self.remove_files();
                return Err(format!("{}: {e}", file.display()));
            }
        }
        if !matches!(files::inspect(&self.driver, true), Ok(Change::Keep)) {
            self.remove_files();
            return Err(format!("Could not verify the new engine at {}.", self.driver.display()));
        }
        Ok(())
    }

    fn prepare_config(&self) -> Result<(), String> {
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
        Ok(())
    }

    fn remove_files(&self) -> bool {
        const DELAY_UNTIL_REBOOT: u32 = 4;
        let mut reboot = false;
        for &(name, _) in RUNTIME.iter().chain(PRIVATE_FILES) {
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

    pub(super) fn enable(&self, setup: Setup<'_>, plan: Change) -> Result<i32, String> {
        if plan == Change::Keep && matches!(setup, Setup::EngineOnly) { return Ok(0); }
        let (current, action) = Self::discover()?;
        if current != *self || action != plan {
            return Err("The Equalizer APO installation changed during confirmation. Please retry.".into());
        }
        let backup = if plan == Change::Upgrade { Some(files::backup(&self.driver)?) } else { None };
        let installing = plan == Change::Install;
        if installing {
            Self::check_new_install(&Transaction::begin()?)?;
            self.stage()?;
        } else if plan != Change::Keep {
            self.prepare_config()?;
        }
        let mut remove_files = installing;
        let result = audio::with_stopped_audio(|| {
            let commit = || Transaction::update_output(|tx| {
                self.configure_engine(tx, plan, backup.as_deref())?;
                match setup {
                    Setup::EngineOnly => Ok(()),
                    Setup::Attach(device) => endpoints::attach(tx, device)
                        .map_err(|error| format!("Configure {}:\n{error}", device.name)),
                    Setup::Route { music, media } => endpoints::route(tx, music, media),
                }
            });
            let mut register = || {
                if self.registered { commit() }
                else { self.change_registration(true, &mut remove_files, commit) }
            };
            if installing || plan == Change::Keep {
                register()
            } else {
                files::publish(&self.driver, None, register)
            }
        });
        if installing && remove_files { self.remove_files(); }
        if let Some(path) = backup {
            if result.is_ok() {
                dialog("Equalizer APO upgraded", &format!("Backup:\n{}", path.display()), None, DialogTone::Info);
            } else {
                return result.map_err(|e| format!("{e}\nOriginal Equalizer APO backup: {}", path.display()));
            }
        }
        result
    }

    pub(super) fn disable(&self, restore: Option<&(PathBuf, PathBuf)>, detach: impl FnOnce(&Transaction) -> Result<Change, String>) -> Result<i32, String> {
        let mut remove_files = false;
        let result = audio::with_stopped_audio(|| {
            let tx = Transaction::begin()?;
            let change = detach(&tx)?;
            if let Some((driver, backup)) = restore {
                if registered_dll()? != Some(driver.join(DLL)) || files::inspect(driver, false)? != Change::Keep {
                    tx.commit()?;
                    show_warning(TITLE, &format!("Another installation changed Equalizer APO. Its files were left in place. Original backup:\n{}", backup.display()));
                    return Ok(());
                }
                files::publish(driver, Some(backup), || tx.commit())
            } else if change == Change::Remove {
                self.change_registration(false, &mut remove_files, || tx.commit())
            } else { tx.commit() }
        });
        if remove_files && self.remove_files() { return result.map(|_| 3010); }
        result
    }
}

#[test]
fn stage_private_engine_without_attaching_a_device() {
    let root = std::env::temp_dir().join(format!("LyraFresh-{}", std::process::id()));
    let driver = root.join("driver");
    let engine = Engine { config: root.join("config"), dll: driver.join(DLL), root, driver, registered: false };
    fs::create_dir(&engine.root).unwrap();
    engine.stage().unwrap();
    assert_eq!(files::inspect(&engine.driver, true).unwrap(), Change::Keep);
    for &(name, bytes) in RUNTIME.iter().chain(PRIVATE_FILES) {
        assert_eq!(fs::read(engine.driver.join(name)).unwrap(), bytes);
    }
    assert!(engine.config.join("config.txt").is_file());
    assert_eq!(engine.enable(Setup::EngineOnly, Change::Keep).unwrap(), 0);
    assert!(!engine.remove_files());
    assert!(!engine.driver.exists());
    assert!(engine.config.join("config.txt").is_file());
    fs::remove_dir_all(engine.root).unwrap();
}

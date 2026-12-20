use super::*;
use engine::{DLL, RUNTIME};
use std::fs;
use std::os::windows::fs::OpenOptionsExt;

#[test]
fn route_requires_two_distinct_playback_guids() {
    let a = "{abcdef01-2345-6789-abcd-ef0123456789}";
    let b = "{abcdef01-2345-6789-abcd-ef012345678a}";
    let pair = [a.to_owned(), b.to_owned()];
    assert!(operation("--route", &pair).is_some());
    assert!(operation("--route", &pair[..1]).is_none());
    assert!(operation("--route", &[a.into(), a.into()]).is_none());
    assert!(operation("--route", &[a.into(), a.to_ascii_uppercase()]).is_none());
    assert!(operation("--route", &["invalid".into(), b.into()]).is_none());
    assert!(operation("--route", &[a.into(), "invalid".into()]).is_none());
    assert!(operation("--route", &[a.into(), b.into(), "{00000000-0000-0000-0000-000000000000}".into()]).is_none());
    assert!(operation("--attach", &pair[..1]).is_some());
    for action in ["--attach", "--attach-input", "--detach", "--detach-all", "--ensure-engine"] {
        assert!(operation(action, &pair).is_none());
    }
}

#[test]
fn uninstall_choices_are_independent_and_scoped_to_detach_all() {
    let private = Ownership { private: true, devices: vec!["music".into(), "speakers".into()], legacy: None };
    let shared = Ownership { legacy: Some(("driver".into(), "backup".into())), ..Default::default() };
    for (flags, cable, apo) in [
        (vec![], false, false),
        (vec!["--keep-apo"], false, true),
        (vec!["--keep-cable"], true, false),
        (vec!["--keep-cable", "--keep-apo"], true, true),
        (vec!["--keep-apo", "--keep-cable"], true, true),
    ] {
        let flags = flags.into_iter().map(String::from).collect::<Vec<_>>();
        assert!(operation("--detach-all", &flags).is_some());
        let keep = Keep::parse(&flags).unwrap();
        assert_eq!(keep.cable, cable);
        assert_eq!(private.detach_plan(true, keep), if apo { Change::Keep } else { Change::Remove });
        assert_eq!(shared.detach_plan(true, keep), if apo { Change::Keep } else { Change::Restore });
        assert_eq!(Ownership::default().detach_plan(true, keep), Change::Keep);
        assert_eq!(private.detach_plan(false, keep), Change::Keep);
    }
    for flag in ["--keep-apo", "--keep-cable"] {
        assert!(operation("--detach-all", &[flag.into(), flag.into()]).is_none());
        assert!(operation("--detach", &[flag.into()]).is_none());
    }
    assert!(operation("--detach-all", &["--keep-ap0".into()]).is_none());
}

struct Temp(PathBuf);
impl Temp {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("Lyra-{name}-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        Self(root)
    }
}
impl Drop for Temp {
    fn drop(&mut self) { let _ = fs::remove_dir_all(&self.0); }
}

#[test]
fn upgrade_and_restore_preserve_shared_install_and_user_edits() {
    let temp = Temp::new("legacy");
    let dir = temp.0.join("EqualizerAPO");
    fs::create_dir_all(dir.join("config")).unwrap();
    fs::write(dir.join(DLL), b"stock APO").unwrap();
    fs::write(dir.join("fftw3f.dll"), b"stock audio runtime").unwrap();
    fs::write(dir.join("Uninstall.exe"), b"original uninstaller").unwrap();
    fs::write(dir.join("config/config.txt"), b"Preamp: -4").unwrap();
    assert_eq!(files::inspect(&dir, false).unwrap(), Change::Upgrade);
    let backup = files::backup(&dir).unwrap();
    files::publish(&dir, None, || Ok(())).unwrap();
    for &(name, bytes) in RUNTIME {
        assert_eq!(fs::read(dir.join(name)).unwrap(), bytes);
    }
    assert_eq!(fs::read(backup.join(DLL)).unwrap(), b"stock APO");
    assert_eq!(fs::read(backup.join("config/config.txt")).unwrap(), b"Preamp: -4");
    assert_eq!(fs::read(dir.join("config/config.txt")).unwrap(), b"Preamp: -4");
    fs::write(dir.join("config/config.txt"), b"Preamp: -2").unwrap();
    files::publish(&dir, Some(&backup), || Ok(())).unwrap();
    assert_eq!(fs::read(dir.join(DLL)).unwrap(), b"stock APO");
    assert_eq!(fs::read(dir.join("fftw3f.dll")).unwrap(), b"stock audio runtime");
    assert!(!dir.join("fftw3f_threads.dll").exists());
    assert_eq!(fs::read(dir.join("config/config.txt")).unwrap(), b"Preamp: -2");
    assert_eq!(fs::read(dir.join("Uninstall.exe")).unwrap(), b"original uninstaller");
}

#[test]
fn same_version_changes_and_missing_dependencies_only_replace_affected_files() {
    let temp = Temp::new("repair");
    let dir = &temp.0;
    files::publish(dir, None, || Ok(())).unwrap();
    assert_eq!(files::inspect(dir, false).unwrap(), Change::Keep);
    for &(name, bytes) in RUNTIME {
        // Matching DLLs must not even be renamed during repair.
        let _held: Vec<_> = RUNTIME.iter().filter(|(other, _)| *other != name)
            .map(|(other, _)| fs::File::options().read(true).share_mode(1).open(dir.join(other)).unwrap()).collect();
        let path = dir.join(name);
        let mut changed = bytes.to_vec();
        changed[0] ^= 1;
        fs::write(&path, changed).unwrap();
        assert_eq!(files::inspect(dir, false).unwrap(), Change::Update);
        files::publish(dir, None, || Ok(())).unwrap();
        assert_eq!(fs::read(&path).unwrap(), bytes);
        fs::remove_file(&path).unwrap();
        assert_eq!(files::inspect(dir, true).unwrap(), Change::Update);
        files::publish(dir, None, || Ok(())).unwrap();
        assert_eq!(files::inspect(dir, false).unwrap(), Change::Keep);
    }
}

#[test]
fn driver_update_preserves_old_audio_until_commit() {
    let temp = Temp::new("locked");
    let dir = &temp.0;
    let dll = dir.join(DLL);
    fs::write(&dll, b"previous driver").unwrap();
    let runtime = dir.join("fftw3f.dll");
    fs::write(&runtime, b"previous runtime").unwrap();
    let locked = fs::File::options().read(true).share_mode(1).open(&runtime).unwrap();
    assert!(files::publish(dir, None, || panic!("locked file must prevent commit")).is_err());
    drop(locked);
    assert_eq!(fs::read(&dll).unwrap(), b"previous driver");
    assert!(files::publish(dir, None, || Err("registry transaction aborted".into())).is_err());
    assert_eq!(fs::read(&dll).unwrap(), b"previous driver");
    assert_eq!(fs::read(&runtime).unwrap(), b"previous runtime");
    assert_eq!(fs::read_dir(dir).unwrap().count(), 2);
    files::publish(dir, None, || Ok(())).unwrap();
    assert_eq!(files::inspect(dir, true).unwrap(), Change::Keep);
}

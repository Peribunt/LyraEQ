//! Endpoint, ownership and engine settings commit together, including detach-all.
//! Transacted backup/restore access leaves the MMDevices ownership and ACLs alone.

use super::*;
use std::io;

const ERROR_TRANSACTION_ALREADY_ABORTED: i32 = 6704;

type Handle = *mut c_void;
pub(super) type Value = Option<(u32, Vec<u8>)>;

#[link(name = "ktmw32")]
extern "system" {
    fn CreateTransaction(attributes: Handle, guid: Handle, options: u32, level: u32,
        flags: u32, timeout: u32, description: *const u16) -> Handle;
    fn CommitTransaction(transaction: Handle) -> i32;
    #[cfg(test)]
    fn RollbackTransaction(transaction: Handle) -> i32;
}

#[link(name = "advapi32")]
extern "system" {
    fn RegOpenKeyTransactedW(root: Hkey, path: *const u16, options: u32, access: u32,
        key: *mut Hkey, transaction: Handle, reserved: Handle) -> i32;
    fn RegCreateKeyTransactedW(root: Hkey, path: *const u16, reserved: u32, class: *mut u16,
        options: u32, access: u32, attributes: Handle, key: *mut Hkey, disposition: *mut u32,
        transaction: Handle, extended: Handle) -> i32;
    fn RegDeleteKeyTransactedW(root: Hkey, path: *const u16, access: u32, reserved: u32,
        transaction: Handle, extended: Handle) -> i32;
    fn RegQueryInfoKeyW(key: Hkey, class: *mut u16, len: *mut u32, reserved: Handle,
        subkeys: *mut u32, max_key: *mut u32, max_class: *mut u32, values: *mut u32,
        max_name: *mut u32, max_value: *mut u32, security: *mut u32, last_write: Handle) -> i32;
}

fn check(status: i32, name: &str) -> Result<(), String> {
    if status == ERROR_SUCCESS {
        Ok(())
    } else {
        Err(format!("{name}: {}", std::io::Error::from_raw_os_error(status)))
    }
}

impl RegKey {
    fn counts(&self) -> Result<(u32, u32), String> {
        let (mut keys, mut values) = (0, 0);
        let status = unsafe {
            RegQueryInfoKeyW(self.0, null_mut(), null_mut(), null_mut(), &mut keys, null_mut(),
                null_mut(), &mut values, null_mut(), null_mut(), null_mut(), null_mut())
        };
        check(status, "Read registry key counts")?;
        Ok((keys, values))
    }

    pub(super) fn children(&self) -> Result<Vec<String>, String> {
        let names = self.subkeys();
        if self.counts()?.0 as usize != names.len() {
            return Err("Could not enumerate all registry entries. Please retry.".into());
        }
        Ok(names)
    }

    pub(super) fn replace(&self, name: &str, value: &Value) -> Result<(), String> {
        let key = wide(name);
        let status = match value {
            Some((kind, data)) => unsafe {
                RegSetValueExW(self.0, key.as_ptr(), 0, *kind, data.as_ptr(), data.len() as u32)
            },
            None => unsafe { RegDeleteValueW(self.0, key.as_ptr()) },
        };
        if status == 2 && value.is_none() { return Ok(()); }
        check(status, name)
    }
}

pub(super) struct Transaction(Handle);

impl Drop for Transaction {
    fn drop(&mut self) {
        // Closing the last handle rolls back an uncommitted transaction.
        unsafe { CloseHandle(self.0); }
    }
}

impl Transaction {
    pub(super) fn begin() -> Result<Self, String> {
        let handle = unsafe { CreateTransaction(null_mut(), null_mut(), 0, 0, 0, 0, null()) };
        if handle as isize == -1 { return Err(last_error("Begin registry transaction")); }
        Ok(Self(handle))
    }

    #[cfg(test)]
    pub(super) fn scratch_key(&self, name: &str) -> RegKey {
        const HKCU: Hkey = 0x80000001u32 as i32 as isize;
        let path = wide(&format!("Software\\Lyra-{name}-{}", std::process::id()));
        let (mut key, mut disposition) = (0, 0);
        assert_eq!(unsafe { RegCreateKeyTransactedW(HKCU, path.as_ptr(), 0, null_mut(), 0,
            KEY_READ | KEY_WRITE, null_mut(), &mut key, &mut disposition, self.0, null_mut()) }, 0);
        let key = RegKey(key);
        assert_eq!(disposition, 1);
        key
    }

    fn try_commit(self) -> io::Result<()> {
        if unsafe { CommitTransaction(self.0) } == 0 { return Err(io::Error::last_os_error()); }
        Ok(())
    }

    pub(super) fn commit(self) -> Result<(), String> {
        self.try_commit().map_err(|error| {
            if error.raw_os_error() == Some(ERROR_TRANSACTION_ALREADY_ABORTED) {
                format!("Windows cancelled the registry transaction before the output settings could be saved. No endpoint changes were committed.\n\nClose Windows Sound settings and other audio configuration tools, then retry.\n\nCommit audio settings: {error}")
            } else {
                format!("Commit audio settings: {error}")
            }
        })
    }

    // Only 6704 guarantees this commit was already rolled back. Re-read the
    // endpoint and its backup once, never retry a service or COM operation.
    pub(super) fn update_output(edit: impl Fn(&Self) -> Result<(), String>) -> Result<(), String> {
        let tx = Self::begin()?;
        edit(&tx)?;
        match tx.try_commit() {
            Ok(()) => Ok(()),
            Err(error) if error.raw_os_error() == Some(ERROR_TRANSACTION_ALREADY_ABORTED) => {
                let fresh = Self::begin()?;
                edit(&fresh)?;
                fresh.commit()
            }
            Err(error) => Err(format!("Commit audio settings: {error}")),
        }
    }

    pub(super) fn read(&self, path: &str) -> Result<Option<RegKey>, String> {
        let mut key = 0;
        let status = unsafe {
            RegOpenKeyTransactedW(HKEY_LOCAL_MACHINE, wide(path).as_ptr(), 0,
                KEY_READ | KEY_WOW64_64KEY, &mut key, self.0, null_mut())
        };
        if status == 2 { return Ok(None); }
        check(status, path)?;
        Ok(Some(RegKey(key)))
    }

    pub(super) fn create(&self, path: &str) -> Result<(RegKey, bool), String> {
        let (mut key, mut disposition) = (0, 0);
        let name = wide(path);
        let mut open = |options| unsafe {
            RegCreateKeyTransactedW(HKEY_LOCAL_MACHINE, name.as_ptr(), 0, null_mut(), options,
                KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, null_mut(), &mut key, &mut disposition,
                self.0, null_mut())
        };
        let mut status = open(0);
        if status == 5 && path.starts_with(MM_DEVICES_KEY) {
            const REG_OPTION_BACKUP_RESTORE: u32 = 4;
            enable_privilege("SeBackupPrivilege");
            enable_privilege("SeRestorePrivilege");
            status = open(REG_OPTION_BACKUP_RESTORE);
        }
        check(status, path)?;
        Ok((RegKey(key), disposition == 1))
    }

    pub(super) fn new_key(&self, path: &str) -> Result<RegKey, String> {
        let (key, created) = self.create(path)?;
        if !created { return Err(format!("Refusing to replace existing settings at {path}.")); }
        Ok(key)
    }

    pub(super) fn delete(&self, path: &str) -> Result<(), String> {
        let status = unsafe {
            RegDeleteKeyTransactedW(HKEY_LOCAL_MACHINE, wide(path).as_ptr(), KEY_WOW64_64KEY,
                0, self.0, null_mut())
        };
        check(status, path)
    }

    pub(super) fn remove_empty(&self, path: &str) -> Result<(), String> {
        if let Some(key) = self.read(path)? {
            if key.counts()? == (0, 0) {
                drop(key);
                self.delete(path)?;
            }
        }
        Ok(())
    }
}

#[test]
fn aborted_commit_preserves_settings_and_fresh_transaction_can_commit() {
    // Use Windows KTM itself, with a private disposable HKCU key instead of
    // a playback endpoint. No administrator rights or audio restart needed.
    const HKCU: Hkey = 0x80000001u32 as i32 as isize;
    #[link(name = "advapi32")]
    extern "system" { fn RegDeleteKeyW(root: Hkey, path: *const u16) -> i32; }
    struct TemporaryKey<'a>(&'a [u16]);
    impl Drop for TemporaryKey<'_> {
        fn drop(&mut self) { unsafe { RegDeleteKeyW(HKCU, self.0.as_ptr()); } }
    }
    let path = wide(&format!("Software\\LyraAudioCommitTest-{}", std::process::id()));
    let open = |tx: &Transaction, expected: u32| {
        let (mut key, mut disposition) = (0, 0);
        assert_eq!(unsafe { RegCreateKeyTransactedW(HKCU, path.as_ptr(), 0, null_mut(), 0,
            KEY_READ | KEY_WRITE, null_mut(), &mut key, &mut disposition, tx.0, null_mut()) }, 0);
        let key = RegKey(key);
        assert_eq!(disposition, expected);
        key
    };
    let first = Transaction::begin().unwrap();
    open(&first, 1).set_dword("Effects", 7).unwrap();
    let _cleanup = TemporaryKey(&path);
    first.commit().unwrap();

    let abort = |tx: &Transaction| {
        open(tx, 2).set_dword("Effects", 9)?;
        assert_ne!(unsafe { RollbackTransaction(tx.0) }, 0);
        Ok(())
    };
    let error = Transaction::update_output(abort).unwrap_err();
    assert!(error.contains("6704") && error.contains("No endpoint changes"), "{error}");

    let first_attempt = std::cell::Cell::new(true);
    Transaction::update_output(|tx| {
        if first_attempt.replace(false) { return abort(tx); }
        let key = open(tx, 2);
        assert_eq!(key.get_dword("Effects"), Some(7));
        key.set_dword("Effects", 11)
    }).unwrap();
    let verify = Transaction::begin().unwrap();
    assert_eq!(open(&verify, 2).get_dword("Effects"), Some(11));
}

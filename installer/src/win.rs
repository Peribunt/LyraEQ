//! Win32 integration for the Lyra EQ installer: elevation, registry,
//! audio-device enumeration, APO registration, shortcuts and audio service.

#![allow(non_snake_case)]

use std::collections::HashMap;
use std::ffi::c_void;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::ptr::{null, null_mut};

type Hkey = isize;

const HKEY_LOCAL_MACHINE: Hkey = 0x80000002u32 as i32 as isize;
const KEY_READ: u32 = 0x20019;
const KEY_WRITE: u32 = 0x20006;
const KEY_QUERY_VALUE: u32 = 0x0001;
const KEY_SET_VALUE: u32 = 0x0002;
const KEY_DELETE: u32 = 0x0001_0000;
const KEY_ALL_ACCESS: u32 = 0x000F_003F;
const KEY_WOW64_64KEY: u32 = 0x0100;
const READ_CONTROL: u32 = 0x0002_0000;
const WRITE_DAC: u32 = 0x0004_0000;
const WRITE_OWNER: u32 = 0x0008_0000;
const DACL_SECURITY_INFORMATION: u32 = 0x0000_0004;
const OWNER_SECURITY_INFORMATION: u32 = 0x0000_0001;
const SE_PRIVILEGE_ENABLED: u32 = 0x0000_0002;
const TOKEN_ADJUST_PRIVILEGES: u32 = 0x0020;
const TOKEN_QUERY: u32 = 0x0008;
const TRUSTEE_IS_SID: u32 = 0;
const TRUSTEE_IS_GROUP: u32 = 2;
const SET_ACCESS: u32 = 2;
const SUB_CONTAINERS_AND_OBJECTS_INHERIT: u32 = 0x3;
const SECURITY_DESCRIPTOR_REVISION: u32 = 1;
const SECURITY_DESCRIPTOR_MIN_LENGTH: usize = 40;
const SECURITY_BUILTIN_DOMAIN_RID: u32 = 0x20;
const DOMAIN_ALIAS_RID_ADMINS: u32 = 0x220;
const REG_SZ: u32 = 1;
const REG_EXPAND_SZ: u32 = 2;
const REG_DWORD: u32 = 4;
const REG_MULTI_SZ: u32 = 7;
const ERROR_SUCCESS: i32 = 0;
const ERROR_INSUFFICIENT_BUFFER: i32 = 122;
const ERROR_MORE_DATA: i32 = 234;
const LMEM_ZEROINIT: u32 = 0x0040;
const CREATE_NO_WINDOW: u32 = 0x0800_0000;
const MB_OK: u32 = 0x0000_0000;
const MB_YESNO: u32 = 0x0000_0004;
const MB_ICONERROR: u32 = 0x0000_0010;
const MB_ICONQUESTION: u32 = 0x0000_0020;
const MB_ICONWARNING: u32 = 0x0000_0030;
const MB_ICONINFORMATION: u32 = 0x0000_0040;
const IDYES: i32 = 6;

const EQUALIZERAPO_KEY: &str = "SOFTWARE\\EqualizerAPO";
const LYRA_KEY: &str = "SOFTWARE\\LyraEQ";
pub const LYRA_UNINSTALLER_FILE: &str = "LyraEQ-Uninstall.exe";
const CHILD_APO_KEY: &str = "SOFTWARE\\EqualizerAPO\\Child APOs";
const MM_DEVICES_KEY: &str = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio";
const AUDIO_KEY: &str = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
const UNINSTALL_KEY: &str = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\LyraEQ";
const CLASSES_KEY: &str = "SOFTWARE\\Classes";

const PRE_MIX_GUID: &str = "{EACD2258-FCAC-4FF4-B36D-419E924A6D79}";
const POST_MIX_GUID: &str = "{EC1CC9CE-FAED-4822-828A-82A81A6F018F}";

const LFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},1";
const GFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},2";
const SFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5";
const MFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6";
const EFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7";
const MULTI_SFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},13";
const MULTI_MFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14";
const MULTI_EFX_NAME: &str = "{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15";
const SFX_MODES_NAME: &str = "{d3993a3f-99c2-4402-b5ec-a92a0367664b},5";
const MFX_MODES_NAME: &str = "{d3993a3f-99c2-4402-b5ec-a92a0367664b},6";
const EFX_MODES_NAME: &str = "{d3993a3f-99c2-4402-b5ec-a92a0367664b},7";
const FX_TITLE_NAME: &str = "{b725f130-47ef-101a-a5f1-02608c9eebac},10";
const DISABLE_ENHANCEMENTS_NAME: &str = "{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";
const CONNECTION_NAME: &str = "{a45c254e-df1c-4efd-8020-67d146a850e0},2";
const DEVICE_NAME: &str = "{b3f8fa53-0004-438e-9003-51a46e139bfc},6";
const COMBINED_DEVICE_NAME: &str = "{b3f8fa53-0004-438e-9003-51a46e139bfc},41";
const DEFAULT_PROCESSING_MODE: &str = "{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}";

const APO_VALUE_NAMES: [&str; 5] = [LFX_NAME, GFX_NAME, SFX_NAME, MFX_NAME, EFX_NAME];
const MULTI_VALUE_NAMES: [&str; 3] = [MULTI_SFX_NAME, MULTI_MFX_NAME, MULTI_EFX_NAME];

#[link(name = "advapi32")]
extern "system" {
    fn RegOpenKeyExW(
        hkey: Hkey,
        lpsubkey: *const u16,
        uloptions: u32,
        samdesired: u32,
        phkresult: *mut Hkey,
    ) -> i32;
    fn RegCreateKeyExW(
        hkey: Hkey,
        lpsubkey: *const u16,
        reserved: u32,
        lpclass: *const u16,
        dwoptions: u32,
        samdesired: u32,
        lpsecurityattributes: *mut c_void,
        phkresult: *mut Hkey,
        lpdwdisposition: *mut u32,
    ) -> i32;
    fn RegQueryValueExW(
        hkey: Hkey,
        lpvaluename: *const u16,
        lpreserved: *mut u32,
        lptype: *mut u32,
        lpdata: *mut u8,
        lpcbdata: *mut u32,
    ) -> i32;
    fn RegSetValueExW(
        hkey: Hkey,
        lpvaluename: *const u16,
        reserved: u32,
        dwtype: u32,
        lpdata: *const u8,
        cbdata: u32,
    ) -> i32;
    fn RegDeleteValueW(hkey: Hkey, lpvaluename: *const u16) -> i32;
    fn RegDeleteKeyExW(hkey: Hkey, lpsubkey: *const u16, samdesired: u32, reserved: u32) -> i32;
    fn RegEnumKeyExW(
        hkey: Hkey,
        dwindex: u32,
        lpname: *mut u16,
        lpcchname: *mut u32,
        lpreserved: *mut u32,
        lpclass: *mut u16,
        lpcchclass: *mut u32,
        lpftlastwritetime: *mut c_void,
    ) -> i32;
    fn RegCloseKey(hkey: Hkey) -> i32;
    fn RegGetKeySecurity(
        hkey: Hkey,
        securityinformation: u32,
        psecuritydescriptor: *mut c_void,
        lpcbsecuritydescriptor: *mut u32,
    ) -> i32;
    fn RegSetKeySecurity(
        hkey: Hkey,
        securityinformation: u32,
        psecuritydescriptor: *mut c_void,
    ) -> i32;
    fn OpenProcessToken(
        processhandle: *mut c_void,
        desiredaccess: u32,
        tokenhandle: *mut *mut c_void,
    ) -> i32;
    fn LookupPrivilegeValueW(
        lpsystemname: *const u16,
        lpname: *const u16,
        lpluid: *mut Luid,
    ) -> i32;
    fn AdjustTokenPrivileges(
        tokenhandle: *mut c_void,
        disableallprivileges: i32,
        newstate: *const TokenPrivileges,
        bufferlength: u32,
        previousstate: *mut c_void,
        returnlength: *mut u32,
    ) -> i32;
    fn AllocateAndInitializeSid(
        pidentifierauthority: *const SidIdentifierAuthority,
        nsubauthority: u8,
        subauthority0: u32,
        subauthority1: u32,
        subauthority2: u32,
        subauthority3: u32,
        subauthority4: u32,
        subauthority5: u32,
        subauthority6: u32,
        subauthority7: u32,
        psid: *mut *mut c_void,
    ) -> i32;
    fn FreeSid(psid: *mut c_void) -> *mut c_void;
    fn GetSecurityDescriptorDacl(
        psecuritydescriptor: *mut c_void,
        lpdaclpresents: *mut i32,
        ppdacl: *mut *mut c_void,
        lpdacldefaulted: *mut i32,
    ) -> i32;
    fn InitializeSecurityDescriptor(
        psecuritydescriptor: *mut c_void,
        dwrevision: u32,
    ) -> i32;
    fn SetSecurityDescriptorOwner(
        psecuritydescriptor: *mut c_void,
        powner: *mut c_void,
        bownerdefaulted: i32,
    ) -> i32;
    fn SetSecurityDescriptorDacl(
        psecuritydescriptor: *mut c_void,
        bdaclpresent: i32,
        pdacl: *mut c_void,
        bdacldefaulted: i32,
    ) -> i32;
    fn SetEntriesInAclW(
        ulc: u32,
        pexplicitentries: *const ExplicitAccessW,
        poldexplicitentries: *mut c_void,
        pnewacl: *mut *mut c_void,
    ) -> u32;
}

#[link(name = "shell32")]
extern "system" {
    fn IsUserAnAdmin() -> i32;
    fn ShellExecuteW(
        hwnd: *mut c_void,
        lpOperation: *const u16,
        lpFile: *const u16,
        lpParameters: *const u16,
        lpDirectory: *const u16,
        nShowCmd: i32,
    ) -> *mut c_void;
}

#[link(name = "user32")]
extern "system" {
    fn MessageBoxW(hwnd: *mut c_void, lptext: *const u16, lpcaption: *const u16, utype: u32) -> i32;
}

#[repr(C)]
struct WinSystemTime {
    year: u16,
    month: u16,
    day_of_week: u16,
    day: u16,
    hour: u16,
    minute: u16,
    second: u16,
    milliseconds: u16,
}

#[link(name = "kernel32")]
extern "system" {
    fn GetLocalTime(lpSystemTime: *mut WinSystemTime);
    fn GetCurrentProcess() -> *mut c_void;
    fn CloseHandle(hObject: *mut c_void) -> i32;
    fn LocalAlloc(uFlags: u32, uBytes: usize) -> *mut c_void;
    fn LocalFree(hMem: *mut c_void) -> *mut c_void;
}

#[repr(C)]
struct SidIdentifierAuthority {
    value: [u8; 6],
}

#[repr(C)]
struct TrusteeW {
    multiple_trustee: *mut c_void,
    multiple_trustee_operation: u32,
    trustee_form: u32,
    trustee_type: u32,
    name: *mut u16,
}

#[repr(C)]
struct ExplicitAccessW {
    access_permissions: u32,
    access_mode: u32,
    inheritance: u32,
    trustee: TrusteeW,
}

#[repr(C)]
struct Luid {
    low: u32,
    high: u32,
}

#[repr(C)]
struct LuidAndAttributes {
    luid: Luid,
    attributes: u32,
}

#[repr(C)]
struct TokenPrivileges {
    privilege_count: u32,
    privileges: [LuidAndAttributes; 1],
}

pub fn local_timestamp() -> String {
    let mut time = WinSystemTime {
        year: 0,
        month: 0,
        day_of_week: 0,
        day: 0,
        hour: 0,
        minute: 0,
        second: 0,
        milliseconds: 0,
    };
    unsafe {
        GetLocalTime(&mut time);
    }
    format!(
        "{:04}{:02}{:02}-{:02}{:02}{:02}",
        time.year, time.month, time.day, time.hour, time.minute, time.second
    )
}

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

fn wide_os(text: &std::ffi::OsStr) -> Vec<u16> {
    text.encode_wide().chain(std::iter::once(0)).collect()
}

pub fn is_elevated() -> bool {
    unsafe { IsUserAnAdmin() != 0 }
}

fn quote_arg(arg: &str) -> String {
    if arg.is_empty() {
        return "\"\"".to_string();
    }
    if arg.chars().any(|c| c.is_whitespace() || c == '"') {
        format!("\"{}\"", arg.replace('"', "\\\""))
    } else {
        arg.to_string()
    }
}

pub fn relaunch_elevated(args: &[String]) -> Result<(), String> {
    let exe = std::env::current_exe().map_err(|e| format!("current exe: {}", e))?;
    let exe_w = wide_os(exe.as_os_str());
    let op_w = wide("runas");
    let params = args.iter().map(|arg| quote_arg(arg)).collect::<Vec<_>>().join(" ");
    let params_w = if params.is_empty() { None } else { Some(wide(&params)) };
    let result = unsafe {
        ShellExecuteW(
            null_mut(),
            op_w.as_ptr(),
            exe_w.as_ptr(),
            params_w.as_ref().map(|v| v.as_ptr()).unwrap_or(null()),
            null(),
            1,
        )
    };
    if result as isize > 32 {
        Ok(())
    } else {
        Err(format!("ShellExecuteW(runas) failed ({})", result as isize))
    }
}

pub fn message_box(title: &str, text: &str, error: bool) {
    let title_w = wide(title);
    let text_w = wide(text);
    let icon = if error { MB_ICONERROR } else { MB_ICONINFORMATION };
    unsafe {
        MessageBoxW(null_mut(), text_w.as_ptr(), title_w.as_ptr(), MB_OK | icon);
    }
}

pub fn confirm_yes_no(title: &str, text: &str) -> bool {
    let title_w = wide(title);
    let text_w = wide(text);
    let result = unsafe {
        MessageBoxW(
            null_mut(),
            text_w.as_ptr(),
            title_w.as_ptr(),
            MB_YESNO | MB_ICONQUESTION,
        )
    };
    result == IDYES
}

struct RegKey(Hkey);

impl Drop for RegKey {
    fn drop(&mut self) {
        unsafe {
            RegCloseKey(self.0);
        }
    }
}

impl RegKey {
    fn open(path: &str) -> Option<RegKey> {
        Self::open_with_access(path, KEY_READ | KEY_WOW64_64KEY)
    }

    fn open_write(path: &str) -> Option<RegKey> {
        Self::open_with_access(
            path,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
        )
    }

    fn open_manage(path: &str) -> Option<RegKey> {
        Self::open_with_access(path, KEY_READ | KEY_SET_VALUE | KEY_WOW64_64KEY)
    }

    fn open_delete(path: &str) -> Option<RegKey> {
        Self::open_with_access(path, KEY_READ | KEY_WRITE | KEY_DELETE | KEY_WOW64_64KEY)
    }

    fn open_with_access(path: &str, access: u32) -> Option<RegKey> {
        let path_w = wide(path);
        let mut handle: Hkey = 0;
        let status = unsafe {
            RegOpenKeyExW(
                HKEY_LOCAL_MACHINE,
                path_w.as_ptr(),
                0,
                access,
                &mut handle,
            )
        };
        if status == ERROR_SUCCESS {
            Some(RegKey(handle))
        } else {
            None
        }
    }

    fn create(path: &str) -> Result<RegKey, String> {
        let path_w = wide(path);
        let mut handle: Hkey = 0;
        let mut disposition: u32 = 0;
        let status = unsafe {
            RegCreateKeyExW(
                HKEY_LOCAL_MACHINE,
                path_w.as_ptr(),
                0,
                null(),
                0,
                KEY_READ | KEY_WRITE | KEY_WOW64_64KEY,
                null_mut(),
                &mut handle,
                &mut disposition,
            )
        };
        if status == ERROR_SUCCESS {
            Ok(RegKey(handle))
        } else {
            Err(format!("RegCreateKeyExW({}) failed: {}", path, status))
        }
    }

    fn raw_value(&self, name: &str) -> Option<(u32, Vec<u8>)> {
        let name_w = wide(name);
        let mut value_type: u32 = 0;
        let mut size: u32 = 0;
        let status = unsafe {
            RegQueryValueExW(
                self.0,
                name_w.as_ptr(),
                null_mut(),
                &mut value_type,
                null_mut(),
                &mut size,
            )
        };
        if status != ERROR_SUCCESS && status != ERROR_MORE_DATA {
            return None;
        }
        let mut data = vec![0u8; size as usize];
        let mut actual = size;
        let status = unsafe {
            RegQueryValueExW(
                self.0,
                name_w.as_ptr(),
                null_mut(),
                &mut value_type,
                if data.is_empty() { null_mut() } else { data.as_mut_ptr() },
                &mut actual,
            )
        };
        if status != ERROR_SUCCESS {
            return None;
        }
        data.truncate(actual as usize);
        Some((value_type, data))
    }

    fn get_string(&self, name: &str) -> Option<String> {
        let (value_type, data) = self.raw_value(name)?;
        if value_type != REG_SZ && value_type != REG_EXPAND_SZ {
            return None;
        }
        let units: Vec<u16> = data
            .chunks_exact(2)
            .map(|chunk| u16::from_le_bytes([chunk[0], chunk[1]]))
            .collect();
        let end = units.iter().position(|&value| value == 0).unwrap_or(units.len());
        Some(String::from_utf16_lossy(&units[..end]))
    }

    fn get_dword(&self, name: &str) -> Option<u32> {
        let (value_type, data) = self.raw_value(name)?;
        if value_type != REG_DWORD || data.len() < 4 {
            return None;
        }
        Some(u32::from_le_bytes([data[0], data[1], data[2], data[3]]))
    }

    fn has_value(&self, name: &str) -> bool {
        self.raw_value(name).is_some()
    }

    fn set_string(&self, name: &str, value: &str) -> Result<(), String> {
        let name_w = wide(name);
        let units: Vec<u16> = value.encode_utf16().chain(std::iter::once(0)).collect();
        let mut bytes = Vec::with_capacity(units.len() * 2);
        for unit in units {
            bytes.extend_from_slice(&unit.to_le_bytes());
        }
        let status = unsafe {
            RegSetValueExW(
                self.0,
                name_w.as_ptr(),
                0,
                REG_SZ,
                bytes.as_ptr(),
                bytes.len() as u32,
            )
        };
        if status == ERROR_SUCCESS {
            Ok(())
        } else {
            Err(format!("RegSetValueExW({}) failed: {}", name, status))
        }
    }

    fn set_dword(&self, name: &str, value: u32) -> Result<(), String> {
        let name_w = wide(name);
        let bytes = value.to_le_bytes();
        let status = unsafe {
            RegSetValueExW(
                self.0,
                name_w.as_ptr(),
                0,
                REG_DWORD,
                bytes.as_ptr(),
                bytes.len() as u32,
            )
        };
        if status == ERROR_SUCCESS {
            Ok(())
        } else {
            Err(format!("RegSetValueExW({}) failed: {}", name, status))
        }
    }

    fn set_multi(&self, name: &str, values: &[&str]) -> Result<(), String> {
        let name_w = wide(name);
        let mut units: Vec<u16> = Vec::new();
        for value in values {
            units.extend(value.encode_utf16());
            units.push(0);
        }
        units.push(0);
        let mut bytes = Vec::with_capacity(units.len() * 2);
        for unit in units {
            bytes.extend_from_slice(&unit.to_le_bytes());
        }
        let status = unsafe {
            RegSetValueExW(
                self.0,
                name_w.as_ptr(),
                0,
                REG_MULTI_SZ,
                bytes.as_ptr(),
                bytes.len() as u32,
            )
        };
        if status == ERROR_SUCCESS {
            Ok(())
        } else {
            Err(format!("RegSetValueExW({}) failed: {}", name, status))
        }
    }

    fn delete_value(&self, name: &str) {
        let name_w = wide(name);
        unsafe {
            RegDeleteValueW(self.0, name_w.as_ptr());
        }
    }

    fn subkeys(&self) -> Vec<String> {
        let mut result = Vec::new();
        let mut index = 0u32;
        loop {
            let mut buffer = [0u16; 256];
            let mut length = buffer.len() as u32;
            let status = unsafe {
                RegEnumKeyExW(
                    self.0,
                    index,
                    buffer.as_mut_ptr(),
                    &mut length,
                    null_mut(),
                    null_mut(),
                    null_mut(),
                    null_mut(),
                )
            };
            if status != ERROR_SUCCESS {
                break;
            }
            result.push(String::from_utf16_lossy(&buffer[..length as usize]));
            index += 1;
        }
        result
    }
}

fn enable_privilege(privilege_name: &str) -> bool {
    let mut token: *mut c_void = null_mut();
    let opened = unsafe {
        OpenProcessToken(
            GetCurrentProcess(),
            TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY,
            &mut token,
        )
    };
    if opened == 0 {
        return false;
    }
    let name_w = wide(privilege_name);
    let mut luid = Luid { low: 0, high: 0 };
    let looked_up = unsafe { LookupPrivilegeValueW(null(), name_w.as_ptr(), &mut luid) } != 0;
    let mut adjusted = false;
    if looked_up {
        let privileges = TokenPrivileges {
            privilege_count: 1,
            privileges: [LuidAndAttributes {
                luid,
                attributes: SE_PRIVILEGE_ENABLED,
            }],
        };
        adjusted = unsafe {
            AdjustTokenPrivileges(token, 0, &privileges, 0, null_mut(), null_mut())
        } != 0;
    }
    unsafe {
        CloseHandle(token);
    }
    adjusted
}

fn allocate_administrators_sid() -> Option<*mut c_void> {
    let authority = SidIdentifierAuthority {
        value: [0, 0, 0, 0, 0, 5],
    };
    let mut sid: *mut c_void = null_mut();
    let status = unsafe {
        AllocateAndInitializeSid(
            &authority,
            2,
            SECURITY_BUILTIN_DOMAIN_RID,
            DOMAIN_ALIAS_RID_ADMINS,
            0,
            0,
            0,
            0,
            0,
            0,
            &mut sid,
        )
    };
    if status == 0 {
        None
    } else {
        Some(sid)
    }
}

fn take_registry_key_ownership(path: &str) -> Result<(), String> {
    enable_privilege("SeTakeOwnershipPrivilege");
    let key = RegKey::open_with_access(path, WRITE_OWNER | KEY_WOW64_64KEY)
        .ok_or_else(|| format!("open {} with WRITE_OWNER failed", path))?;
    let sid = allocate_administrators_sid()
        .ok_or_else(|| "AllocateAndInitializeSid(Administrators) failed".to_string())?;
    let sd = unsafe { LocalAlloc(LMEM_ZEROINIT, SECURITY_DESCRIPTOR_MIN_LENGTH) };
    if sd.is_null() {
        unsafe {
            let _ = FreeSid(sid);
        }
        return Err("LocalAlloc(security descriptor) failed".to_string());
    }
    let initialized =
        unsafe { InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION) } != 0;
    let owner_set = initialized && unsafe { SetSecurityDescriptorOwner(sd, sid, 0) } != 0;
    let status = if owner_set {
        unsafe { RegSetKeySecurity(key.0, OWNER_SECURITY_INFORMATION, sd) }
    } else {
        -1
    };
    unsafe {
        let _ = LocalFree(sd);
        let _ = FreeSid(sid);
    }
    if status == ERROR_SUCCESS {
        Ok(())
    } else {
        Err(format!("taking ownership of {} failed: {}", path, status))
    }
}

fn make_registry_key_writable(path: &str) -> Result<(), String> {
    let key = RegKey::open_with_access(path, READ_CONTROL | WRITE_DAC | KEY_WOW64_64KEY)
        .ok_or_else(|| format!("open {} with WRITE_DAC failed", path))?;
    let mut size: u32 = 0;
    let status = unsafe {
        RegGetKeySecurity(key.0, DACL_SECURITY_INFORMATION, null_mut(), &mut size)
    };
    if status != ERROR_SUCCESS && status != ERROR_INSUFFICIENT_BUFFER {
        return Err(format!("RegGetKeySecurity({}) failed: {}", path, status));
    }
    if size == 0 {
        size = 1;
    }
    let old_sd = unsafe { LocalAlloc(LMEM_ZEROINIT, size as usize) };
    if old_sd.is_null() {
        return Err("LocalAlloc(old security descriptor) failed".to_string());
    }
    let status = unsafe {
        RegGetKeySecurity(key.0, DACL_SECURITY_INFORMATION, old_sd, &mut size)
    };
    if status != ERROR_SUCCESS {
        unsafe {
            let _ = LocalFree(old_sd);
        }
        return Err(format!("RegGetKeySecurity({}) failed: {}", path, status));
    }
    let mut acl_present = 0;
    let mut old_acl: *mut c_void = null_mut();
    let mut acl_defaulted = 0;
    let got_acl = unsafe {
        GetSecurityDescriptorDacl(old_sd, &mut acl_present, &mut old_acl, &mut acl_defaulted)
    } != 0;
    if !got_acl {
        unsafe {
            let _ = LocalFree(old_sd);
        }
        return Err(format!(
            "GetSecurityDescriptorDacl({}) failed",
            path
        ));
    }
    let sid = match allocate_administrators_sid() {
        Some(sid) => sid,
        None => {
            unsafe {
                let _ = LocalFree(old_sd);
            }
            return Err("AllocateAndInitializeSid(Administrators) failed".to_string());
        }
    };
    let entries = ExplicitAccessW {
        access_permissions: KEY_ALL_ACCESS,
        access_mode: SET_ACCESS,
        inheritance: SUB_CONTAINERS_AND_OBJECTS_INHERIT,
        trustee: TrusteeW {
            multiple_trustee: null_mut(),
            multiple_trustee_operation: 0,
            trustee_form: TRUSTEE_IS_SID,
            trustee_type: TRUSTEE_IS_GROUP,
            name: sid as *mut u16,
        },
    };
    let mut new_acl: *mut c_void = null_mut();
    let acl_status =
        unsafe { SetEntriesInAclW(1, &entries, old_acl, &mut new_acl) };
    if acl_status != 0 {
        unsafe {
            let _ = FreeSid(sid);
            let _ = LocalFree(old_sd);
        }
        return Err(format!("SetEntriesInAclW({}) failed: {}", path, acl_status));
    }
    let sd = unsafe { LocalAlloc(LMEM_ZEROINIT, SECURITY_DESCRIPTOR_MIN_LENGTH) };
    if sd.is_null() {
        unsafe {
            let _ = LocalFree(new_acl);
            let _ = FreeSid(sid);
            let _ = LocalFree(old_sd);
        }
        return Err("LocalAlloc(new security descriptor) failed".to_string());
    }
    let initialized =
        unsafe { InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION) } != 0;
    let dacl_set =
        initialized && unsafe { SetSecurityDescriptorDacl(sd, 1, new_acl, 0) } != 0;
    let status = if dacl_set {
        unsafe { RegSetKeySecurity(key.0, DACL_SECURITY_INFORMATION, sd) }
    } else {
        -1
    };
    unsafe {
        let _ = LocalFree(sd);
        let _ = LocalFree(new_acl);
        let _ = FreeSid(sid);
        let _ = LocalFree(old_sd);
    }
    if status == ERROR_SUCCESS {
        Ok(())
    } else {
        Err(format!("making {} writable failed: {}", path, status))
    }
}

fn open_fx_key_for_write(path: &str) -> Option<RegKey> {
    if let Some(key) = RegKey::open_write(path) {
        return Some(key);
    }
    if make_registry_key_writable(path).is_ok() {
        if let Some(key) = RegKey::open_write(path) {
            return Some(key);
        }
    }
    if take_registry_key_ownership(path).is_ok() && make_registry_key_writable(path).is_ok() {
        if let Some(key) = RegKey::open_write(path) {
            return Some(key);
        }
    }
    None
}

fn create_fx_key(fx_path: &str, device_path: &str) -> Result<RegKey, String> {
    match RegKey::create(fx_path) {
        Ok(key) => Ok(key),
        Err(first_error) => {
            take_registry_key_ownership(device_path).map_err(|error| {
                format!(
                    "create {}: {} (ownership fallback failed: {})",
                    fx_path, first_error, error
                )
            })?;
            make_registry_key_writable(device_path).map_err(|error| {
                format!(
                    "create {}: {} (writable fallback failed: {})",
                    fx_path, first_error, error
                )
            })?;
            RegKey::create(fx_path).map_err(|error| {
                format!(
                    "create {}: {} (after permission fallback; initial error: {})",
                    fx_path, error, first_error
                )
            })
        }
    }
}

fn open_key_for_delete(path: &str) -> Option<RegKey> {
    if let Some(key) = RegKey::open_delete(path) {
        return Some(key);
    }
    if take_registry_key_ownership(path).is_ok() && make_registry_key_writable(path).is_ok() {
        return RegKey::open_delete(path);
    }
    None
}

fn delete_reg_tree(path: &str) -> bool {
    if let Some(key) = RegKey::open(path) {
        let children = key.subkeys();
        drop(key);
        for child in children {
            delete_reg_tree(&format!("{}\\{}", path, child));
        }
    }
    if let Some((parent, name)) = path.rsplit_once('\\') {
        if let Some(key) = open_key_for_delete(parent) {
            let name_w = wide(name);
            let status = unsafe {
                RegDeleteKeyExW(key.0, name_w.as_ptr(), KEY_WOW64_64KEY, 0)
            };
            return status == ERROR_SUCCESS;
        }
    }
    false
}

pub fn existing_install_path() -> Option<PathBuf> {
    let path = RegKey::open(LYRA_KEY)
        .and_then(|key| key.get_string("InstallPath"))
        .or_else(|| {
            RegKey::open(EQUALIZERAPO_KEY).and_then(|key| key.get_string("InstallPath"))
        })?;
    let trimmed = path.trim();
    if trimmed.is_empty() {
        None
    } else {
        Some(PathBuf::from(trimmed))
    }
}

pub fn existing_start_menu_folder() -> String {
    RegKey::open(LYRA_KEY)
        .and_then(|key| key.get_string("StartMenuFolder"))
        .or_else(|| {
            RegKey::open(EQUALIZERAPO_KEY).and_then(|key| key.get_string("Start Menu Folder"))
        })
        .filter(|value| !value.trim().is_empty())
        .unwrap_or_else(|| "Lyra EQ".to_string())
}

pub fn existing_start_menu_folder_raw() -> Option<String> {
    if let Some(folder) = RegKey::open(LYRA_KEY).and_then(|key| key.get_string("StartMenuFolder")) {
        return Some(folder);
    }
    RegKey::open(EQUALIZERAPO_KEY).and_then(|key| key.get_string("Start Menu Folder"))
}

pub fn existing_legacy_backup_path() -> Option<PathBuf> {
    RegKey::open(LYRA_KEY)
        .and_then(|key| key.get_string("LegacyBackupPath"))
        .filter(|value| !value.trim().is_empty())
        .map(PathBuf::from)
}

pub fn export_equalizerapo_registry(backup_dir: &Path) -> Result<(), String> {
    if RegKey::open(EQUALIZERAPO_KEY).is_none() {
        return Ok(());
    }
    let target = backup_dir.join("EqualizerAPO.reg");
    let target_text = target.to_string_lossy().to_string();
    run_command(
        &system32("reg.exe"),
        &[
            "export",
            "HKLM\\SOFTWARE\\EqualizerAPO",
            &target_text,
            "/y",
            "/reg:64",
        ],
    )
    .map(|_| ())
}

pub fn import_equalizerapo_registry(backup_dir: &Path) -> Result<(), String> {
    let source = backup_dir.join("EqualizerAPO.reg");
    if !source.is_file() {
        return Ok(());
    }
    let source_text = source.to_string_lossy().to_string();
    run_command(&system32("reg.exe"), &["import", &source_text, "/reg:64"]).map(|_| ())
}

pub fn config_path_from_registry() -> Option<PathBuf> {
    let key = RegKey::open(EQUALIZERAPO_KEY)?;
    key.get_string("ConfigPath").map(PathBuf::from)
}

fn system32(tool: &str) -> String {
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    format!("{}\\System32\\{}", root, tool)
}

fn powershell_exe() -> String {
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    format!("{}\\System32\\WindowsPowerShell\\v1.0\\powershell.exe", root)
}

fn run_command(program: &str, args: &[&str]) -> Result<String, String> {
    let output = Command::new(program)
        .args(args)
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .map_err(|error| format!("{}: {}", program, error))?;
    let mut text = String::from_utf8_lossy(&output.stdout).to_string();
    text.push_str(&String::from_utf8_lossy(&output.stderr));
    if output.status.success() {
        Ok(text)
    } else {
        Err(format!("{} {:?} exited with {}: {}", program, args, output.status, text.trim()))
    }
}

fn run_powershell(script: &str) -> Result<String, String> {
    run_command(
        &powershell_exe(),
        &["-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-Command", script],
    )
}

pub fn stop_audio_service() -> Result<(), String> {
    run_powershell(
        "Stop-Service -Name Audiosrv -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 500",
    )
    .map(|_| ())
}

pub fn start_audio_service() -> Result<(), String> {
    run_powershell(
        "Start-Service -Name Audiosrv -ErrorAction Stop; Start-Sleep -Milliseconds 400",
    )
    .map(|_| ())
}

pub fn grant_config_directory_access(dir: &Path) -> Result<(), String> {
    let dir_text = dir.to_string_lossy().to_string();
    let grant = "*S-1-5-32-545:(OI)(CI)F";
    run_command(
        &system32("icacls.exe"),
        &[&dir_text, "/grant", grant, "/T", "/Q"],
    )
    .map(|_| ())
}

pub fn register_apo_dll(dll: &Path) -> Result<(), String> {
    let dll_text = dll.to_string_lossy().to_string();
    run_command(&system32("regsvr32.exe"), &["/s", &dll_text])?;
    if apo_registered() {
        Ok(())
    } else {
        Err("regsvr32 completed but Equalizer APO registration keys are missing".to_string())
    }
}

pub fn unregister_apo_dll(dll: &Path) -> Result<(), String> {
    let dll_text = dll.to_string_lossy().to_string();
    run_command(&system32("regsvr32.exe"), &["/u", "/s", &dll_text]).map(|_| ())
}

pub fn apo_registered() -> bool {
    let pre_apo = format!("{}\\AudioEngine\\AudioProcessingObjects\\{}", CLASSES_KEY, PRE_MIX_GUID);
    let post_apo = format!("{}\\AudioEngine\\AudioProcessingObjects\\{}", CLASSES_KEY, POST_MIX_GUID);
    let pre_clsid = format!("{}\\CLSID\\{}", CLASSES_KEY, PRE_MIX_GUID);
    let post_clsid = format!("{}\\CLSID\\{}", CLASSES_KEY, POST_MIX_GUID);
    RegKey::open(&pre_apo).is_some()
        && RegKey::open(&post_apo).is_some()
        && RegKey::open(&pre_clsid).is_some()
        && RegKey::open(&post_clsid).is_some()
}

pub fn set_disable_protected_audio_dg() -> Result<(), String> {
    let key = RegKey::create(AUDIO_KEY)?;
    key.set_dword("DisableProtectedAudioDG", 1)
}

#[derive(Clone, Debug)]
pub struct AudioDevice {
    pub id: String,
    pub name: String,
    pub input: bool,
    pub installed: bool,
    pub disabled: bool,
    pub unplugged: bool,
}

impl AudioDevice {
    fn registry_path(&self) -> String {
        format!(
            "{}\\{}\\{}",
            MM_DEVICES_KEY,
            if self.input { "Capture" } else { "Render" },
            self.id
        )
    }

    pub fn kind_label(&self) -> &'static str {
        if self.input { "Capture" } else { "Playback" }
    }

    pub fn state_label(&self) -> String {
        let mut parts = Vec::new();
        if self.disabled {
            parts.push("Disabled");
        }
        if self.unplugged {
            parts.push("Unplugged");
        }
        if self.installed {
            parts.push("Equalizer APO installed");
        } else {
            parts.push("Not installed");
        }
        parts.join(" · ")
    }
}

fn guid_is_ours(value: &str) -> bool {
    value.eq_ignore_ascii_case(PRE_MIX_GUID) || value.eq_ignore_ascii_case(POST_MIX_GUID)
}

fn fx_path_for(device: &AudioDevice) -> String {
    format!("{}\\FxProperties", device.registry_path())
}

pub fn device_is_installed(device: &AudioDevice) -> bool {
    let Some(key) = RegKey::open(&fx_path_for(device)) else {
        return false;
    };
    APO_VALUE_NAMES
        .iter()
        .any(|name| key.get_string(name).map(|value| guid_is_ours(&value)).unwrap_or(false))
}

pub fn enumerate_devices() -> Vec<AudioDevice> {
    let mut devices = Vec::new();
    for (kind, input) in [("Render", false), ("Capture", true)] {
        let root_path = format!("{}\\{}", MM_DEVICES_KEY, kind);
        let Some(root) = RegKey::open(&root_path) else {
            continue;
        };
        for guid in root.subkeys() {
            let device_path = format!("{}\\{}", root_path, guid);
            let Some(device_key) = RegKey::open(&device_path) else {
                continue;
            };
            let state = device_key.get_dword("DeviceState").unwrap_or(0);
            if state & 0x4 != 0 {
                continue;
            }
            let props = RegKey::open(&format!("{}\\Properties", device_path));
            let connection = props
                .as_ref()
                .and_then(|key| key.get_string(CONNECTION_NAME))
                .unwrap_or_default();
            let device_name = props
                .as_ref()
                .and_then(|key| key.get_string(DEVICE_NAME))
                .unwrap_or_default();
            let connection = connection.trim();
            let device_name = device_name.trim();
            let name = match (connection.is_empty(), device_name.is_empty()) {
                (true, true) => guid.clone(),
                (true, false) => device_name.to_string(),
                (false, true) => connection.to_string(),
                (false, false) => format!("{} ({})", connection, device_name),
            };
            let mut device = AudioDevice {
                id: guid,
                name,
                input,
                installed: false,
                disabled: state & 0x2 != 0 || state & 0x1000_0000 != 0,
                unplugged: state & 0x8 != 0,
            };
            device.installed = device_is_installed(&device);
            devices.push(device);
        }
    }
    devices.sort_by(|a, b| {
        (a.input, !a.installed, a.disabled, a.unplugged, a.name.to_lowercase()).cmp(&(
            b.input,
            !b.installed,
            b.disabled,
            b.unplugged,
            b.name.to_lowercase(),
        ))
    });
    devices
}

pub fn uninstall_device(device: &AudioDevice) -> Result<(), String> {
    let fx_path = fx_path_for(device);
    let child_path = format!("{}\\{}", CHILD_APO_KEY, device.id);
    if let Some(child) = RegKey::open(&child_path) {
        let original: Vec<Option<String>> = APO_VALUE_NAMES
            .iter()
            .map(|name| child.get_string(name))
            .collect();
        if original.first().and_then(|value| value.as_deref()) == Some("!KEY") {
            if !delete_reg_tree(&fx_path) && RegKey::open(&fx_path).is_some() {
                return Err(format!("cannot delete registry key {}", fx_path));
            }
        } else {
            let fx = open_fx_key_for_write(&fx_path)
                .ok_or_else(|| format!("cannot open registry key {} for writing", fx_path))?;
            for (name, value) in APO_VALUE_NAMES.iter().zip(original.iter()) {
                match value.as_deref() {
                    Some("!VALUE") | Some("!KEY") | None => fx.delete_value(name),
                    Some(guid) => fx.set_string(name, guid)?,
                }
            }
        }
    } else if RegKey::open(&fx_path).is_some() {
        let fx = open_fx_key_for_write(&fx_path)
            .ok_or_else(|| format!("cannot open registry key {} for writing", fx_path))?;
        for name in APO_VALUE_NAMES {
            if let Some(value) = fx.get_string(name) {
                if guid_is_ours(&value) {
                    fx.delete_value(name);
                }
            }
        }
    }
    delete_reg_tree(&child_path);
    if let Some(parent) = RegKey::open_manage(CHILD_APO_KEY) {
        parent.delete_value(&device.id);
        if parent.subkeys().is_empty() {
            drop(parent);
            delete_reg_tree(CHILD_APO_KEY);
        }
    }
    Ok(())
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum InstallMode {
    LfxGfx,
    SfxMfx,
    SfxEfx,
}

pub fn install_device(device: &AudioDevice) -> Result<(), String> {
    if device_is_installed(device) {
        uninstall_device(device)?;
    }
    let device_path = device.registry_path();
    let fx_path = format!("{}\\FxProperties", device_path);
    let props_path = format!("{}\\Properties", device_path);
    let child_path = format!("{}\\{}", CHILD_APO_KEY, device.id);

    let fx_existed = RegKey::open(&fx_path).is_some();
    let existing_fx = if fx_existed {
        open_fx_key_for_write(&fx_path)
    } else {
        None
    };
    if fx_existed && existing_fx.is_none() {
        return Err(format!("cannot open registry key {} for writing", fx_path));
    }
    let mut original: HashMap<&str, String> = HashMap::new();
    for name in APO_VALUE_NAMES {
        let value = existing_fx
            .as_ref()
            .and_then(|key| key.get_string(name))
            .unwrap_or_else(|| if fx_existed { "!VALUE".to_string() } else { "!KEY".to_string() });
        original.insert(name, value);
    }
    let value_present = |name: &str| -> bool {
        original.get(name).map(|value| value != "!VALUE" && value != "!KEY").unwrap_or(false)
    };
    let mut mode = InstallMode::LfxGfx;
    if fx_existed {
        let has_legacy = value_present(LFX_NAME) || value_present(GFX_NAME);
        let has_other = value_present(SFX_NAME)
            || value_present(MFX_NAME)
            || value_present(EFX_NAME)
            || existing_fx
                .as_ref()
                .map(|key| MULTI_VALUE_NAMES.iter().any(|name| key.has_value(name)))
                .unwrap_or(false);
        if has_legacy && !has_other {
            mode = InstallMode::LfxGfx;
        } else {
            let combined = RegKey::open(&props_path)
                .map(|key| key.has_value(COMBINED_DEVICE_NAME))
                .unwrap_or(false);
            mode = if combined {
                InstallMode::SfxMfx
            } else {
                InstallMode::SfxEfx
            };
        }
    }

    let child = RegKey::create(&child_path)?;
    for name in APO_VALUE_NAMES {
        let value = original.get(name).map(|value| value.as_str()).unwrap_or("!VALUE");
        child.set_string(name, value)?;
    }
    let is_missing = |name: &str| -> bool {
        match original.get(name).map(|value| value.as_str()) {
            Some("!KEY") | Some("!VALUE") | None => true,
            _ => false,
        }
    };
    let original_guid = |name: &str| -> Option<String> {
        let value = original.get(name)?;
        if value == "!KEY" || value == "!VALUE" || guid_is_ours(value) {
            None
        } else {
            Some(value.clone())
        }
    };
    let premix = match mode {
        InstallMode::LfxGfx => {
            if !is_missing(LFX_NAME) {
                original_guid(LFX_NAME)
            } else if is_missing(LFX_NAME) && is_missing(GFX_NAME) {
                original_guid(SFX_NAME)
            } else {
                None
            }
        }
        InstallMode::SfxMfx => {
            if !is_missing(SFX_NAME) {
                original_guid(SFX_NAME)
            } else if is_missing(SFX_NAME) && is_missing(MFX_NAME) {
                original_guid(LFX_NAME)
            } else {
                None
            }
        }
        InstallMode::SfxEfx => {
            if !is_missing(SFX_NAME) {
                original_guid(SFX_NAME)
            } else if is_missing(SFX_NAME) && is_missing(EFX_NAME) {
                original_guid(LFX_NAME)
            } else {
                None
            }
        }
    };
    let postmix = match mode {
        InstallMode::LfxGfx => {
            if !is_missing(GFX_NAME) {
                original_guid(GFX_NAME)
            } else if is_missing(LFX_NAME) && is_missing(GFX_NAME) {
                original_guid(MFX_NAME)
            } else {
                None
            }
        }
        InstallMode::SfxMfx => {
            if !is_missing(MFX_NAME) {
                original_guid(MFX_NAME)
            } else if is_missing(SFX_NAME) && is_missing(MFX_NAME) {
                original_guid(GFX_NAME)
            } else {
                None
            }
        }
        InstallMode::SfxEfx => {
            if !is_missing(EFX_NAME) {
                original_guid(EFX_NAME)
            } else if is_missing(SFX_NAME) && is_missing(EFX_NAME) {
                original_guid(GFX_NAME)
            } else {
                None
            }
        }
    };
    child.set_string("PreMixChild", premix.as_deref().unwrap_or(""))?;
    child.set_string(
        "PostMixChild",
        if device.input { "" } else { postmix.as_deref().unwrap_or("") },
    )?;
    child.set_string("AllowSilentBufferModification", "false")?;
    child.set_string("Version", "2")?;
    child.delete_value("DisableAutomaticAdjustment");

    let fx = if let Some(key) = existing_fx {
        key
    } else {
        let key = create_fx_key(&fx_path, &device_path)?;
        key.set_string(FX_TITLE_NAME, "Equalizer APO")?;
        key
    };
    match mode {
        InstallMode::LfxGfx => {
            fx.set_string(LFX_NAME, PRE_MIX_GUID)?;
            if !device.input {
                fx.set_string(GFX_NAME, POST_MIX_GUID)?;
            }
            fx.delete_value(SFX_NAME);
            fx.delete_value(MFX_NAME);
            fx.delete_value(EFX_NAME);
        }
        InstallMode::SfxMfx => {
            fx.delete_value(LFX_NAME);
            fx.delete_value(GFX_NAME);
            fx.set_string(SFX_NAME, PRE_MIX_GUID)?;
            if !fx.has_value(SFX_MODES_NAME) {
                fx.set_multi(SFX_MODES_NAME, &[DEFAULT_PROCESSING_MODE])?;
            }
            if !device.input {
                fx.set_string(MFX_NAME, POST_MIX_GUID)?;
                if !fx.has_value(MFX_MODES_NAME) {
                    fx.set_multi(MFX_MODES_NAME, &[DEFAULT_PROCESSING_MODE])?;
                }
            }
        }
        InstallMode::SfxEfx => {
            fx.delete_value(LFX_NAME);
            fx.delete_value(GFX_NAME);
            fx.set_string(SFX_NAME, PRE_MIX_GUID)?;
            if !fx.has_value(SFX_MODES_NAME) {
                fx.set_multi(SFX_MODES_NAME, &[DEFAULT_PROCESSING_MODE])?;
            }
            if !device.input {
                fx.set_string(EFX_NAME, POST_MIX_GUID)?;
                if !fx.has_value(EFX_MODES_NAME) {
                    fx.set_multi(EFX_MODES_NAME, &[DEFAULT_PROCESSING_MODE])?;
                }
            }
        }
    }
    fx.delete_value(DISABLE_ENHANCEMENTS_NAME);
    Ok(())
}

pub fn write_install_registry(
    install_dir: &Path,
    start_menu_folder: &str,
    legacy_backup_path: Option<&Path>,
) -> Result<(), String> {
    let key = RegKey::create(EQUALIZERAPO_KEY)?;
    let install_text = install_dir.to_string_lossy().to_string();
    let old_install = key.get_string("InstallPath").unwrap_or_default();
    let config_dir = install_dir.join("config");
    let config_text = config_dir.to_string_lossy().to_string();
    key.set_string("InstallPath", &install_text)?;
    if old_install.is_empty()
        || !old_install.eq_ignore_ascii_case(&install_text)
        || key
            .get_string("ConfigPath")
            .map(|value| value.trim().is_empty())
            .unwrap_or(true)
    {
        key.set_string("ConfigPath", &config_text)?;
    }
    if !key.has_value("EnableTrace") {
        key.set_string("EnableTrace", "false")?;
    }

    //
    // Keep Lyra-owned preferences in SOFTWARE\LyraEQ so legacy Equalizer APO
    // values (notably Start Menu Folder and Child APOs) remain intact for other
    // Equalizer APO applications.
    //
    let lyra = RegKey::create(LYRA_KEY)?;
    lyra.set_string("InstallPath", &install_text)?;
    lyra.set_string("StartMenuFolder", start_menu_folder)?;
    match legacy_backup_path {
        Some(path) => lyra.set_string("LegacyBackupPath", &path.to_string_lossy())?,
        None => lyra.delete_value("LegacyBackupPath"),
    }
    Ok(())
}

pub fn write_uninstall_registry(
    install_dir: &Path,
    version: &str,
    publisher: &str,
) -> Result<(), String> {
    let key = RegKey::create(UNINSTALL_KEY)?;
    let install_text = install_dir.to_string_lossy().to_string();
    let exe = install_dir.join("LyraEQ.exe").to_string_lossy().to_string();
    let uninstaller = install_dir
        .join(LYRA_UNINSTALLER_FILE)
        .to_string_lossy()
        .to_string();
    key.set_string("DisplayName", "Lyra EQ")?;
    key.set_string("DisplayVersion", version)?;
    key.set_string("Publisher", publisher)?;
    key.set_string("InstallLocation", &install_text)?;
    key.set_string("DisplayIcon", &exe)?;
    key.set_string("UninstallString", &format!("\"{}\" --uninstall", uninstaller))?;
    key.set_dword("NoModify", 1)?;
    key.set_dword("NoRepair", 1)?;
    Ok(())
}

pub fn remove_install_registry() {
    delete_reg_tree(LYRA_KEY);
    delete_reg_tree(UNINSTALL_KEY);
}

pub fn create_shortcut(
    shortcut_path: &Path,
    target: &Path,
    arguments: &str,
    working_dir: &Path,
    description: &str,
) -> Result<(), String> {
    if let Some(parent) = shortcut_path.parent() {
        std::fs::create_dir_all(parent).map_err(|e| format!("create shortcut dir: {}", e))?;
    }
    let script = "$w=New-Object -ComObject WScript.Shell; $s=$w.CreateShortcut($env:LYRA_LNK); $s.TargetPath=$env:LYRA_TARGET; $s.WorkingDirectory=$env:LYRA_WORKDIR; if($env:LYRA_ARGS){$s.Arguments=$env:LYRA_ARGS}; $s.IconLocation=$env:LYRA_TARGET; if($env:LYRA_DESC){$s.Description=$env:LYRA_DESC}; $s.Save()";
    let output = Command::new(powershell_exe())
        .args(["-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden", "-Command", script])
        .env("LYRA_LNK", shortcut_path)
        .env("LYRA_TARGET", target)
        .env("LYRA_WORKDIR", working_dir)
        .env("LYRA_ARGS", arguments)
        .env("LYRA_DESC", description)
        .creation_flags(CREATE_NO_WINDOW)
        .output()
        .map_err(|error| format!("create shortcut: {}", error))?;
    if output.status.success() {
        Ok(())
    } else {
        Err(format!(
            "create shortcut failed: {} {}",
            String::from_utf8_lossy(&output.stdout),
            String::from_utf8_lossy(&output.stderr)
        ))
    }
}

pub fn remove_shortcut(path: &Path) {
    let _ = std::fs::remove_file(path);
}

pub fn remove_directory_if_empty(path: &Path) {
    if let Ok(entries) = std::fs::read_dir(path) {
        if entries.count() == 0 {
            let _ = std::fs::remove_dir(path);
        }
    }
}

pub fn start_menu_programs_dir() -> PathBuf {
    let program_data = std::env::var_os("ProgramData")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("C:\\ProgramData"));
    program_data
        .join("Microsoft")
        .join("Windows")
        .join("Start Menu")
        .join("Programs")
}

pub fn public_desktop_dir() -> PathBuf {
    std::env::var_os("PUBLIC")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("C:\\Users\\Public"))
        .join("Desktop")
}

pub fn launch_unelevated(path: &Path) -> Result<(), String> {
    let path_text = path.to_string_lossy().to_string();
    Command::new("explorer.exe")
        .arg(path_text)
        .spawn()
        .map(|_| ())
        .map_err(|error| format!("launch Lyra EQ: {}", error))
}

pub fn show_warning(title: &str, text: &str) {
    let title_w = wide(title);
    let text_w = wide(text);
    unsafe {
        MessageBoxW(
            null_mut(),
            text_w.as_ptr(),
            title_w.as_ptr(),
            MB_OK | MB_ICONWARNING,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn opens_existing_fxproperties_with_minimal_write_access() {
        let Some(device) = enumerate_devices().into_iter().find(|device| !device.input) else {
            return;
        };
        let path = format!("{}\\FxProperties", device.registry_path());
        if RegKey::open(&path).is_some() {
            assert!(
                RegKey::open_write(&path).is_some(),
                "open_write must not request DELETE or CREATE_SUB_KEY on {}",
                path
            );
        }
    }
}

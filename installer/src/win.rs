//! Device enumeration and Equalizer APO integration for Lyra Desk Audio.

#![allow(non_snake_case)]

use std::collections::HashMap;
use std::ffi::c_void;
use std::os::windows::ffi::OsStrExt;
use std::os::windows::process::CommandExt;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::ptr::{null, null_mut};

#[path = "live/mod.rs"]
pub(crate) mod live;

type Hkey = isize;

const HKEY_LOCAL_MACHINE: Hkey = 0x80000002u32 as i32 as isize;
const HKEY_CURRENT_USER: Hkey = 0x80000001u32 as i32 as isize;
const KEY_READ: u32 = 0x20019;
const KEY_WRITE: u32 = 0x20006;
const KEY_WOW64_64KEY: u32 = 0x0100;
const SE_PRIVILEGE_ENABLED: u32 = 0x0000_0002;
const TOKEN_ADJUST_PRIVILEGES: u32 = 0x0020;
const TOKEN_QUERY: u32 = 0x0008;
const REG_SZ: u32 = 1;
const REG_EXPAND_SZ: u32 = 2;
const REG_DWORD: u32 = 4;
const REG_MULTI_SZ: u32 = 7;
const ERROR_SUCCESS: i32 = 0;
const ERROR_MORE_DATA: i32 = 234;
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

const EQUALIZERAPO_KEY: &str = "SOFTWARE\\EqualizerAPO";
const LYRA_KEY: &str = "SOFTWARE\\LyraEQ";
const CHILD_APO_KEY: &str = "SOFTWARE\\EqualizerAPO\\Child APOs";
const MM_DEVICES_KEY: &str = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio";
const AUDIO_KEY: &str = "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio";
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
    fn RegDeleteTreeW(hkey: Hkey, lpsubkey: *const u16) -> i32;
    fn RegEnumValueW(
        hkey: Hkey,
        dwindex: u32,
        lpvaluename: *mut u16,
        lpcchvaluename: *mut u32,
        lpreserved: *mut u32,
        lptype: *mut u32,
        lpdata: *mut u8,
        lpcbdata: *mut u32,
    ) -> i32;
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
}

#[link(name = "shell32")]
extern "system" {
    fn IsUserAnAdmin() -> i32;
}

#[repr(i32)]
pub(crate) enum DialogTone { Info, Warning, Error }

extern "C" {
    fn lyraDialog(owner: *mut c_void, heading: *const u16, text: *const u16,
                  action: *const u16, tone: DialogTone) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn GetCurrentProcess() -> *mut c_void;
    fn CloseHandle(hObject: *mut c_void) -> i32;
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

fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

fn wide_os(text: &std::ffi::OsStr) -> Vec<u16> {
    text.encode_wide().chain(std::iter::once(0)).collect()
}

pub fn is_elevated() -> bool {
    unsafe { IsUserAnAdmin() != 0 }
}

pub(crate) fn dialog(title: &str, text: &str, action: Option<&str>, tone: DialogTone) -> bool {
    let button = action.map(wide);
    unsafe { lyraDialog(null_mut(), wide(title).as_ptr(), wide(text).as_ptr(),
        button.as_ref().map_or(null(), |s| s.as_ptr()), tone) == 1 }
}

fn show_warning(title: &str, text: &str) {
    dialog(title, text, None, DialogTone::Warning);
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

    fn open_user(path: &str) -> Option<RegKey> {
        let path_w = wide(path);
        let mut handle: Hkey = 0;
        let status = unsafe {
            RegOpenKeyExW(HKEY_CURRENT_USER, path_w.as_ptr(), 0, KEY_READ, &mut handle)
        };
        if status == ERROR_SUCCESS {
            Some(RegKey(handle))
        } else {
            None
        }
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

    fn raw_value(&self, name: &str) -> Option<(u32, Vec<u8>)> {
        self.try_raw_value(name).ok().flatten()
    }

    fn try_raw_value(&self, name: &str) -> Result<Option<(u32, Vec<u8>)>, String> {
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
            return if status == 2 {
                Ok(None)
            } else {
                Err(format!("RegQueryValueExW({}) failed: {}", name, status))
            };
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
        if status != ERROR_SUCCESS || actual > size {
            return Err(format!("RegQueryValueExW({}) failed: {}", name, status));
        }
        data.truncate(actual as usize);
        Ok(Some((value_type, data)))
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

    fn values(&self) -> Vec<(String, u32, Vec<u8>)> {
        const ERROR_NO_MORE_ITEMS: i32 = 259;
        let mut result = Vec::new();
        let mut index = 0u32;
        loop {
            let mut name = [0u16; 512];
            let mut name_length = name.len() as u32;
            let mut value_type = 0u32;
            let mut size = 0u32;
            let status = unsafe {
                RegEnumValueW(
                    self.0,
                    index,
                    name.as_mut_ptr(),
                    &mut name_length,
                    null_mut(),
                    &mut value_type,
                    null_mut(),
                    &mut size,
                )
            };
            if status == ERROR_NO_MORE_ITEMS {
                break;
            }
            if status != ERROR_SUCCESS && status != ERROR_MORE_DATA {
                break;
            }
            let mut data = vec![0u8; size as usize];
            let mut actual = size;
            name_length = name.len() as u32;
            let status = unsafe {
                RegEnumValueW(
                    self.0,
                    index,
                    name.as_mut_ptr(),
                    &mut name_length,
                    null_mut(),
                    &mut value_type,
                    if data.is_empty() { null_mut() } else { data.as_mut_ptr() },
                    &mut actual,
                )
            };
            if status != ERROR_SUCCESS {
                break;
            }
            data.truncate(actual as usize);
            result.push((
                String::from_utf16_lossy(&name[..name_length as usize]),
                value_type,
                data,
            ));
            index += 1;
        }
        result
    }
}

fn delete_tree(root: Hkey, path: &str) -> i32 {
    unsafe { RegDeleteTreeW(root, wide(path).as_ptr()) }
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

fn system32(tool: &str) -> String {
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    format!("{}\\System32\\{}", root, tool)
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

#[derive(Clone, Debug)]
pub struct AudioDevice {
    pub id: String,
    pub name: String,
    pub input: bool,
    cable_render: bool,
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

fn standard_cable(adapter: &str) -> bool {
    let name = adapter.split_once("- ")
        .filter(|(prefix, _)| !prefix.is_empty() && prefix.bytes().all(|c| c.is_ascii_digit()))
        .map_or(adapter, |(_, name)| name);
    name.eq_ignore_ascii_case("VB-Audio Virtual Cable")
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
                cable_render: !input && standard_cable(device_name),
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

#[derive(Clone, Copy, PartialEq, Eq)]
enum InstallMode {
    LfxGfx,
    SfxMfx,
    SfxEfx,
}

fn install_effects(
    device: &AudioDevice,
    existing_fx: Option<RegKey>,
    create_child: impl FnOnce() -> Result<RegKey, String>,
    create_fx: impl FnOnce() -> Result<RegKey, String>,
) -> Result<RegKey, String> {
    let props_path = format!("{}\\Properties", device.registry_path());
    let fx_existed = existing_fx.is_some();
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
        // The standard VB-CABLE driver exposes an empty FxProperties key but
        // does not instantiate an endpoint effect in the modern EFX slot.
        if (has_legacy || device.cable_render) && !has_other {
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

    let child = create_child()?;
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
        let key = create_fx()?;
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
    Ok(fx)
}

//! Uninstall only the standard VB-CABLE. Let PnP remove the endpoint children
//! and let Windows own the driver store, including any work deferred to reboot.
use super::*;
use std::io;
use std::os::windows::fs::MetadataExt;

const SERVICE: &str = "VBAudioVACMME";
const SERVICE_KEY: &str = r"SYSTEM\CurrentControlSet\Services\VBAudioVACMME";
const UNINSTALL_KEYS: [&str; 2] = [
    r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\VB:VBCABLE {87459874-1236-4469}",
    r"SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\VB:VBCABLE {87459874-1236-4469}",
];
const RESTART: i32 = 3010;
const NO_SUCH_DEVINST: u32 = 0xe000020b;
const NOT_INSTALLED_OEM_INF: u32 = 0xe000023c;

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Guid(u32, u16, u16, [u8; 8]);
#[repr(C)]
struct Property(Guid, u32);
#[repr(C)]
#[derive(Default)]
struct Device {
    size: u32,
    class: Guid,
    instance: u32,
    reserved: usize,
}

const MEDIA: Guid = Guid(0x4d36e96c, 0xe325, 0x11ce, [0xbf, 0xc1, 8, 0, 0x2b, 0xe1, 3, 0x18]);
const DEVICE: Guid = Guid(0xa45c254e, 0xdf1c, 0x4efd, [0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0]);
const HARDWARE_IDS: Property = Property(DEVICE, 3);
const DRIVER_SERVICE: Property = Property(DEVICE, 6);
const INF_PATH: Property = Property(Guid(0xa8b865dd, 0x2e3d, 0x4094, [0xad, 0x97, 0xe5, 0x93, 0xa7, 0x0c, 0x75, 0xd6]), 5);
const INSTANCE_ID: Property = Property(Guid(0x78c34fc8, 0x104a, 0x4aca, [0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57]), 256);

type DeviceList = *mut c_void;
#[link(name = "setupapi")]
extern "system" {
    fn SetupDiGetClassDevsW(class: *const Guid, enumerator: *const u16, window: *mut c_void, flags: u32) -> DeviceList;
    fn SetupDiDestroyDeviceInfoList(list: DeviceList) -> i32;
    fn SetupDiEnumDeviceInfo(list: DeviceList, index: u32, device: *mut Device) -> i32;
    fn SetupDiGetDevicePropertyW(list: DeviceList, device: *mut Device, key: *const Property,
        kind: *mut u32, data: *mut u8, size: u32, needed: *mut u32, flags: u32) -> i32;
    fn SetupGetInfDriverStoreLocationW(name: *const u16, platform: *const c_void, locale: *const u16,
        path: *mut u16, size: u32, needed: *mut u32) -> i32;
    fn SetupUninstallOEMInfW(name: *const u16, flags: u32, reserved: *mut c_void) -> i32;
}
#[link(name = "newdev")]
extern "system" {
    fn DiUninstallDevice(window: *mut c_void, list: DeviceList, device: *mut Device,
        flags: u32, reboot: *mut i32) -> i32;
}
#[link(name = "shell32")]
extern "system" {
    fn SHGetFolderPathW(hwnd: *mut c_void, folder: i32, token: *mut c_void, flags: u32,
        path: *mut u16) -> i32;
}

fn standard_cable(id: &str, service: &str, hardware: &str) -> bool {
    // A phantom can have lost its service binding. Never accept a conflicting
    // service, a substring of a hardware ID, or a display name as evidence.
    const ROOT_MEDIA: &str = "ROOT\\MEDIA\\";
    id.len() > ROOT_MEDIA.len()
        && id.get(..ROOT_MEDIA.len()).is_some_and(|prefix| prefix.eq_ignore_ascii_case(ROOT_MEDIA))
        && (service.is_empty() || service.eq_ignore_ascii_case(SERVICE))
        && hardware.split('\0').any(|token| token.eq_ignore_ascii_case("VBAudioVACWDM"))
}

fn published_inf(name: &str) -> bool {
    name.strip_prefix("oem").and_then(|s| s.strip_suffix(".inf"))
        .is_some_and(|n| !n.is_empty() && n.bytes().all(|b| b.is_ascii_digit()))
}

struct Devices {
    list: DeviceList,
    cables: Vec<(Device, String)>,
}

impl Drop for Devices {
    fn drop(&mut self) { unsafe { SetupDiDestroyDeviceInfoList(self.list); } }
}

impl Devices {
    fn property(list: DeviceList, device: &mut Device, key: &Property) -> Result<String, String> {
        let mut data = [0u16; 4096];
        let (mut kind, mut size) = (0, 0);
        if unsafe { SetupDiGetDevicePropertyW(list, device, key, &mut kind,
            data.as_mut_ptr().cast(), std::mem::size_of_val(&data) as u32, &mut size, 0) } == 0 {
            let error = io::Error::last_os_error();
            if error.raw_os_error() == Some(1168) { return Ok(String::new()); } // property not set
            return Err(format!("Inspect VB-CABLE device property {}: {error}", key.1));
        }
        // DEVPROP_TYPE_STRING and DEVPROP_TYPE_STRING_LIST, respectively.
        if !matches!(kind, 0x12 | 0x2012) { return Err("Unexpected PnP device property type.".into()); }
        let units = &data[..size as usize / 2];
        let len = units.iter().rposition(|&unit| unit != 0).map_or(0, |i| i + 1);
        Ok(String::from_utf16_lossy(&units[..len]))
    }

    fn discover() -> Result<Self, String> {
        // Deliberately omit DIGCF_PRESENT: disconnected duplicates count too.
        let list = unsafe { SetupDiGetClassDevsW(&MEDIA, wide("ROOT").as_ptr(), null_mut(), 0) };
        if list as isize == -1 { return Err(last_error("List VB-CABLE devices")); }
        let mut result = Self { list, cables: Vec::new() };
        for index in 0.. {
            let mut device = Device { size: std::mem::size_of::<Device>() as u32, ..Device::default() };
            if unsafe { SetupDiEnumDeviceInfo(list, index, &mut device) } == 0 {
                let error = io::Error::last_os_error();
                if error.raw_os_error() == Some(259) { break; } // ERROR_NO_MORE_ITEMS
                return Err(format!("Enumerate VB-CABLE devices: {error}"));
            }
            let service = Self::property(list, &mut device, &DRIVER_SERVICE)?;
            if !service.is_empty() && !service.eq_ignore_ascii_case(SERVICE) { continue; }
            let hardware = Self::property(list, &mut device, &HARDWARE_IDS)?;
            let id = Self::property(list, &mut device, &INSTANCE_ID)?;
            if standard_cable(&id, &service, &hardware) {
                result.cables.push((device, id));
            } else if service.eq_ignore_ascii_case(SERVICE) {
                return Err(format!("Cannot remove {SERVICE}: {id} has an unexpected hardware identity."));
            }
        }
        Ok(result)
    }

    fn remember_packages(&mut self, packages: &mut Vec<Package>) -> Result<(), String> {
        for (device, _) in &mut self.cables {
            let mut name = Self::property(self.list, device, &INF_PATH)?;
            name.make_ascii_lowercase();
            if !published_inf(&name) || packages.iter().any(|p| p.name == name) { continue; }
            if let Some(location) = store_location(&name)? { packages.push(Package { name, location }); }
        }
        Ok(())
    }

    fn uninstall(mut self) -> Result<bool, String> {
        let mut reboot = false;
        for (device, id) in &mut self.cables {
            let mut needed = 0;
            if unsafe { DiUninstallDevice(null_mut(), self.list, device, 0, &mut needed) } == 0 {
                let error = io::Error::last_os_error();
                match error.raw_os_error().unwrap_or_default() as u32 {
                    NO_SUCH_DEVINST | 433 | 1168 => continue,
                    3010 | 1641 => reboot = true,
                    _ => return Err(format!("Remove VB-CABLE {id}: {error}. Close audio apps and retry.")),
                }
            }
            reboot |= needed != 0;
        }
        Ok(reboot)
    }
}

struct Package {
    name: String,
    location: [u16; 260],
}

fn store_location(name: &str) -> Result<Option<[u16; 260]>, String> {
    let mut path = [0; 260];
    if unsafe { SetupGetInfDriverStoreLocationW(wide(name).as_ptr(), null(), null(),
        path.as_mut_ptr(), path.len() as u32, null_mut()) } != 0 { return Ok(Some(path)); }
    let error = io::Error::last_os_error();
    match error.raw_os_error().unwrap_or_default() as u32 {
        2 | 3 | 1168 | NOT_INSTALLED_OEM_INF => Ok(None),
        _ => Err(format!("Locate VB-CABLE package {name}: {error}")),
    }
}

impl Package {
    fn uninstall(self) -> Result<bool, String> {
        // The vendor may already have removed it, and Windows can reuse OEM
        // numbers. No force flag: Windows must refuse a still-shared package.
        if store_location(&self.name)? != Some(self.location) { return Ok(false); }
        if unsafe { SetupUninstallOEMInfW(wide(&self.name).as_ptr(), 0, null_mut()) } != 0 { return Ok(false); }
        let error = io::Error::last_os_error();
        match error.raw_os_error().unwrap_or_default() as u32 {
            2 | 3 | NOT_INSTALLED_OEM_INF => Ok(false),
            3010 | 1641 => Ok(true),
            _ => Err(format!("Remove VB-CABLE package {}: {error}. Restart Windows and retry.", self.name)),
        }
    }
}

fn registered() -> bool { UNINSTALL_KEYS.iter().any(|path| RegKey::open(path).is_some()) }

fn vendor_setup() -> Result<Option<PathBuf>, String> {
    // Never execute an UninstallString, a user-controlled environment path or
    // a junction target with the elevated helper's privileges.
    for folder in [0x26, 0x2a] { // CSIDL_PROGRAM_FILES, CSIDL_PROGRAM_FILESX86
        let mut path = [0u16; 260];
        if unsafe { SHGetFolderPathW(null_mut(), folder, null_mut(), 0, path.as_mut_ptr()) } != 0 {
            return Err("Could not locate Program Files for VB-CABLE removal.".into());
        }
        let len = path.iter().position(|&c| c == 0).ok_or("Invalid Program Files path")?;
        let vb = PathBuf::from(String::from_utf16_lossy(&path[..len])).join("VB");
        let cable = vb.join("CABLE");
        let setup = cable.join("VBCABLE_Setup_x64.exe");
        let metadata = match std::fs::symlink_metadata(&setup) {
            Ok(metadata) => metadata,
            Err(e) if e.kind() == io::ErrorKind::NotFound => continue,
            Err(e) => return Err(format!("Inspect {}: {e}", setup.display())),
        };
        engine::checked_dir(&vb)?;
        engine::checked_dir(&cable)?;
        if !metadata.is_file() || metadata.file_attributes() & 0x400 != 0 {
            return Err(format!("Expected a regular VB-CABLE uninstaller at {}.", setup.display()));
        }
        return Ok(Some(setup));
    }
    Ok(None)
}

fn vendor_result(code: i32) -> Result<bool, String> {
    match code {
        0 | 1605 | 1614 => Ok(false), // success, unknown product, already uninstalled
        RESTART | 1641 => Ok(true),
        _ => Err(format!("VB-CABLE setup exited with {code}. Close its control panel and retry.")),
    }
}

fn service_result(action: &str, code: i32) -> Result<bool, String> {
    match code {
        0 | 1060 => Ok(false), // success or service no longer exists
        1072 | RESTART | 1641 => Ok(true), // marked for deletion or reboot requested
        1062 if action == "stop" => Ok(false), // already stopped
        1052 | 1061 if action == "stop" => Ok(true), // can't accept STOP; SCM deletes on reboot
        _ => Err(format!("{action} {SERVICE}: {}", io::Error::from_raw_os_error(code))),
    }
}

fn remove_service() -> Result<bool, String> {
    let mut reboot = false;
    for action in ["stop", "delete"] {
        let status = Command::new(system32("sc.exe")).args([action, SERVICE])
            .creation_flags(CREATE_NO_WINDOW).status().map_err(|e| format!("{action} {SERVICE}: {e}"))?;
        let code = status.code().ok_or("Service Control Manager command was interrupted.")?;
        reboot |= service_result(action, code)?;
        if matches!(code, 1060 | 1072) { break; }
    }
    Ok(reboot || RegKey::open(SERVICE_KEY).is_some())
}

pub(super) fn present() -> bool {
    registered() || RegKey::open(SERVICE_KEY).is_some()
        || Devices::discover().is_ok_and(|devices| !devices.cables.is_empty())
}

pub(super) fn remove() -> Result<i32, String> {
    let mut devices = Devices::discover()?;
    let mut packages = Vec::new();
    devices.remember_packages(&mut packages)?;
    let mut reboot = false;
    if registered() {
        if let Some(setup) = vendor_setup()? {
            drop(devices);
            let status = Command::new(&setup).args(["-u", "-h"]).current_dir(setup.parent().unwrap())
                .creation_flags(CREATE_NO_WINDOW).status().map_err(|e| format!("Run {}: {e}", setup.display()))?;
            reboot = vendor_result(status.code().ok_or("VB-CABLE setup was interrupted.")?)?;
            devices = Devices::discover()?;
            devices.remember_packages(&mut packages)?;
        }
    }
    if !devices.cables.is_empty() || RegKey::open(SERVICE_KEY).is_some() {
        let audio_status = audio::with_stopped_audio(|| {
            reboot |= devices.uninstall()?;
            reboot |= remove_service()?;
            Ok(())
        })?;
        reboot |= audio_status == RESTART;
    }
    for package in packages { reboot |= package.uninstall()?; }
    if !reboot && registered() {
        return Err("VB-CABLE is still registered. Run the official VB-CABLE x64 setup to finish removal.".into());
    }
    Ok(if reboot { RESTART } else { 0 })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_standard_root_media_instances_match() {
        let id = r"ROOT\MEDIA\0000";
        assert!(standard_cable(id, "vbaudiovacmme", "VBAudioVACWDM"));
        assert!(standard_cable(r"root\media\0009", "", "Other\0vbaudiovacwdm\0\0"));
        assert!(!standard_cable(id, SERVICE, "VBAudioVACWDMA"));
        assert!(!standard_cable(id, "VBAudioVACMMEA", "VBAudioVACWDM"));
        assert!(!standard_cable(id, "", "VB-Audio Virtual Cable\0CABLE Input"));
        assert!(!standard_cable(id, "Voicemeeter", "VBAudioVMVAIO"));
        assert!(!standard_cable(r"HDAUDIO\FUNC_01\0000", SERVICE, "VBAudioVACWDM"));
        assert!(!standard_cable(id, "Realtek", "HDAUDIO\\FUNC_01"));
    }

    #[test]
    fn accepts_only_published_package_names() {
        assert!(published_inf("oem7.inf"));
        for name in ["oem.inf", "vbmmecable64_win10.inf", "audio.inf", "oem7.inf.bak", "oem*.inf", r"..\oem1.inf"] {
            assert!(!published_inf(name));
        }
    }

    #[test]
    fn normalizes_restarts_without_masking_failures() {
        for code in [3010, 1641] {
            assert_eq!(vendor_result(code), Ok(true));
            assert_eq!(service_result("delete", code), Ok(true));
        }
        assert_eq!(service_result("stop", 1062), Ok(false));
        assert_eq!(service_result("delete", 1060), Ok(false));
        assert_eq!(service_result("delete", 1072), Ok(true));
        assert_eq!(vendor_result(1614), Ok(false));
        assert!(vendor_result(1603).is_err());
        assert!(service_result("delete", 5).is_err());
        assert!(service_result("stop", 5).is_err());
    }
}

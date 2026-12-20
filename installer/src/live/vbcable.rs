//! Remove VB-CABLE completely: vendor uninstaller, PnP device, service,
//! driver package, audio endpoints, policy-store entries and install files.

use super::*;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::time::Duration;

const UNINSTALL_KEY: &str =
    "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}";
const UNINSTALL_KEY_WOW: &str =
    "SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}";
const SERVICE_KEY: &str = "SYSTEM\\CurrentControlSet\\Services\\VBAudioVACMME";
const SERVICE_NAME: &str = "VBAudioVACMME";
const MEDIA_CATEGORIES: &str = "SYSTEM\\CurrentControlSet\\Control\\MediaCategories";
const ENUM_MEDIA: &str = "SYSTEM\\CurrentControlSet\\Enum\\ROOT\\MEDIA";
const HKCU_POLICY_STORE: &str =
    "Software\\Microsoft\\Internet Explorer\\LowRegistry\\Audio\\PolicyConfig\\PropertyStore";
const CATEGORY_GUIDS: [&str; 3] = [
    "{B961F7FC-8C2D-4378-9DA3-5A3A89511B74}",
    "{B961F7FD-8C2D-4378-9DA3-5A3A89511B74}",
    "{B961F7FD-8C2D-4378-9DA3-5A3A89511B75}",
];
const VB_REGISTRY_KEYS: [&str; 5] = [
    "SOFTWARE\\VB-Audio\\Cable",
    "SOFTWARE\\VB-Audio",
    "SOFTWARE\\WOW6432Node\\VB-Audio",
    "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}",
    "SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VB:VBCABLE {87459874-1236-4469}",
];

fn decode_string(kind: u32, data: &[u8]) -> String {
    if !matches!(kind, 1 | 2 | 7) {
        return String::new();
    }
    let units: Vec<u16> = data
        .chunks_exact(2)
        .map(|chunk| u16::from_le_bytes([chunk[0], chunk[1]]))
        .collect();
    String::from_utf16_lossy(&units)
}

fn is_vb_text(text: &str) -> bool {
    let lower = text.to_ascii_lowercase();
    [
        "vb-audio",
        "vbaudiovacwdm",
        "root#media",
        "root\\media",
        "cable input",
        "cable output",
        "cable in 16",
    ]
    .iter()
    .any(|needle| lower.contains(needle))
}

fn key_has_vb_trace(key: &RegKey) -> bool {
    key.values()
        .iter()
        .any(|(_, kind, data)| is_vb_text(&decode_string(*kind, data)))
}

fn delete_hklm(path: &str) -> bool {
    let status = delete_tree(HKEY_LOCAL_MACHINE, path);
    status == 0 || status == 2 || status == 3
}

fn delete_hkcu(path: &str) -> bool {
    let status = delete_tree(HKEY_CURRENT_USER, path);
    status == 0 || status == 2 || status == 3
}

fn vendor_setup() -> Option<PathBuf> {
    for path in [UNINSTALL_KEY, UNINSTALL_KEY_WOW] {
        if let Some(key) = RegKey::open(path) {
            if let Some(value) = key.get_string("UninstallString") {
                let trimmed = value.trim();
                let candidate = PathBuf::from(trimmed.trim_matches('"'));
                if candidate.is_file() {
                    return Some(candidate);
                }
                if let Some(rest) = trimmed.strip_prefix('"') {
                    if let Some(end) = rest.find('"') {
                        let candidate = PathBuf::from(&rest[..end]);
                        if candidate.is_file() {
                            return Some(candidate);
                        }
                    }
                }
            }
        }
    }
    for root in ["ProgramFiles", "ProgramFiles(x86)"] {
        if let Ok(base) = std::env::var(root) {
            for name in ["VBCABLE_Setup_x64.exe", "VBCABLE_Setup.exe"] {
                let candidate = Path::new(&base).join("VB").join("CABLE").join(name);
                if candidate.is_file() {
                    return Some(candidate);
                }
            }
        }
    }
    None
}

fn run_vendor_uninstaller() {
    if let Some(setup) = vendor_setup() {
        let _ = Command::new(&setup)
            .args(["-u", "-h"])
            .current_dir(setup.parent().unwrap_or_else(|| Path::new(".")))
            .creation_flags(CREATE_NO_WINDOW)
            .status();
    }
}

fn remove_pnp_devices() -> bool {
    let mut changed = false;
    let Some(root) = RegKey::open(ENUM_MEDIA) else {
        return false;
    };
    for sub in root.subkeys() {
        let path = format!("{}\\{}", ENUM_MEDIA, sub);
        let Some(device) = RegKey::open(&path) else {
            continue;
        };
        let service = device.get_string("Service").unwrap_or_default();
        let desc = device.get_string("DeviceDesc").unwrap_or_default().to_ascii_lowercase();
        let mut matches = service.eq_ignore_ascii_case(SERVICE_NAME) || desc.contains("vb-audio");
        if !matches {
            matches = device.values().iter().any(|(_, kind, data)| {
                matches!(kind, 1 | 2 | 7)
                    && decode_string(*kind, data)
                        .to_ascii_lowercase()
                        .contains("vbaudiovacwdm")
            });
        }
        if matches {
            let instance = format!("ROOT\\MEDIA\\{}", sub);
            let _ = run_command(&system32("pnputil.exe"), &["/remove-device", &instance]);
            let _ = delete_hklm(&path);
            changed = true;
        }
    }
    changed
}

fn remove_service() -> bool {
    let exists = RegKey::open(SERVICE_KEY).is_some();
    if !exists {
        return false;
    }
    let _ = run_command(&system32("sc.exe"), &["stop", SERVICE_NAME]);
    let _ = run_command(&system32("sc.exe"), &["delete", SERVICE_NAME]);
    for _ in 0..50 {
        if RegKey::open(SERVICE_KEY).is_none() {
            break;
        }
        let _ = delete_hklm(SERVICE_KEY);
        std::thread::sleep(Duration::from_millis(100));
    }
    true
}

fn driver_inf_files(root: &str) -> Vec<(PathBuf, String)> {
    let mut result = Vec::new();
    let inf_dir = Path::new(root).join("INF");
    let Ok(entries) = fs::read_dir(inf_dir) else {
        return result;
    };
    for entry in entries.flatten() {
        let path = entry.path();
        let Some(name) = path.file_name().and_then(|name| name.to_str()).map(str::to_string) else {
            continue;
        };
        let lower = name.to_ascii_lowercase();
        if !lower.starts_with("oem") || !lower.ends_with(".inf") {
            continue;
        }
        let Ok(bytes) = fs::read(&path) else {
            continue;
        };
        let text = String::from_utf8_lossy(&bytes).to_ascii_lowercase();
        if text.contains("vbaudiovacwdm")
            || text.contains("vbmmecable64_win10")
            || (text.contains("vb-audio software") && text.contains("cable"))
        {
            result.push((path, name));
        }
    }
    result
}

fn driver_store_entries(root: &str) -> Vec<PathBuf> {
    let mut result = Vec::new();
    let repository = Path::new(root)
        .join("System32")
        .join("DriverStore")
        .join("FileRepository");
    let Ok(entries) = fs::read_dir(repository) else {
        return result;
    };
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().to_ascii_lowercase();
        if name.starts_with("vbmmecable64_win10.inf_") || name.starts_with("vbaudio") {
            result.push(entry.path());
        }
    }
    result
}

fn remove_driver_packages() -> bool {
    let mut changed = false;
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    for (path, name) in driver_inf_files(&root) {
        let _ = run_command(
            &system32("pnputil.exe"),
            &["/delete-driver", &name, "/uninstall", "/force"],
        );
        let _ = fs::remove_file(&path);
        let mut pnf = path.clone();
        pnf.set_extension("PNF");
        let _ = fs::remove_file(pnf);
        changed = true;
    }
    for path in driver_store_entries(&root) {
        if fs::remove_dir_all(&path).is_ok() || fs::remove_file(&path).is_ok() {
            changed = true;
        }
    }
    changed
}

fn remove_endpoints() -> bool {
    let mut changed = false;
    for kind in ["Render", "Capture"] {
        let root_path = format!("{}\\{}", MM_DEVICES_KEY, kind);
        let Some(root) = RegKey::open(&root_path) else {
            continue;
        };
        for id in root.subkeys() {
            let props_path = format!("{}\\{}\\Properties", root_path, id);
            let Some(props) = RegKey::open(&props_path) else {
                continue;
            };
            if key_has_vb_trace(&props) {
                let path = format!("{}\\{}", root_path, id);
                let _ = delete_hklm(&path);
                changed = true;
            }
        }
    }
    changed
}

fn remove_policy_store() -> bool {
    let mut changed = false;
    let Some(root) = RegKey::open_user(HKCU_POLICY_STORE) else {
        return false;
    };
    for sub in root.subkeys() {
        let path = format!("{}\\{}", HKCU_POLICY_STORE, sub);
        let Some(key) = RegKey::open_user(&path) else {
            continue;
        };
        if key_has_vb_trace(&key) {
            let _ = delete_hkcu(&path);
            changed = true;
        }
    }
    changed
}

fn remove_registry_keys() -> bool {
    let mut changed = false;
    for path in VB_REGISTRY_KEYS {
        if RegKey::open(path).is_some() {
            let _ = delete_hklm(path);
            changed = true;
        }
    }
    for guid in CATEGORY_GUIDS {
        let path = format!("{}\\{}", MEDIA_CATEGORIES, guid);
        if RegKey::open(&path).is_some() {
            let _ = delete_hklm(&path);
            changed = true;
        }
    }
    changed
}

fn remove_files() -> bool {
    let mut changed = false;
    for variable in ["ProgramFiles", "ProgramFiles(x86)"] {
        if let Ok(base) = std::env::var(variable) {
            let directory = Path::new(&base).join("VB").join("CABLE");
            if directory.exists() {
                let _ = fs::remove_dir_all(&directory);
                let _ = fs::remove_dir(Path::new(&base).join("VB"));
                changed = true;
            }
        }
    }
    if let Ok(local) = std::env::var("LOCALAPPDATA") {
        let cache = Path::new(&local).join("Lyra EQ").join("routing");
        if cache.exists() {
            let _ = fs::remove_dir_all(&cache);
            changed = true;
        }
    }
    changed
}

fn policy_store_traces() -> Vec<String> {
    let mut left = Vec::new();
    let Some(root) = RegKey::open_user(HKCU_POLICY_STORE) else {
        return left;
    };
    for sub in root.subkeys() {
        let path = format!("{}\\{}", HKCU_POLICY_STORE, sub);
        if let Some(key) = RegKey::open_user(&path) {
            if key_has_vb_trace(&key) {
                left.push(path);
            }
        }
    }
    left
}

fn remaining_traces() -> Vec<String> {
    let mut left = Vec::new();
    for path in VB_REGISTRY_KEYS {
        if RegKey::open(path).is_some() {
            left.push(path.to_string());
        }
    }
    if RegKey::open(SERVICE_KEY).is_some() {
        left.push(SERVICE_KEY.to_string());
    }
    for guid in CATEGORY_GUIDS {
        let path = format!("{}\\{}", MEDIA_CATEGORIES, guid);
        if RegKey::open(&path).is_some() {
            left.push(path);
        }
    }
    if let Some(root) = RegKey::open(ENUM_MEDIA) {
        for sub in root.subkeys() {
            let path = format!("{}\\{}", ENUM_MEDIA, sub);
            if let Some(device) = RegKey::open(&path) {
                let service = device.get_string("Service").unwrap_or_default();
                let desc = device.get_string("DeviceDesc").unwrap_or_default().to_ascii_lowercase();
                if service.eq_ignore_ascii_case(SERVICE_NAME)
                    || desc.contains("vb-audio")
                    || device.values().iter().any(|(_, kind, data)| {
                        matches!(kind, 1 | 2 | 7)
                            && decode_string(*kind, data)
                                .to_ascii_lowercase()
                                .contains("vbaudiovacwdm")
                    })
                {
                    left.push(path);
                }
            }
        }
    }
    for kind in ["Render", "Capture"] {
        let root_path = format!("{}\\{}", MM_DEVICES_KEY, kind);
        if let Some(root) = RegKey::open(&root_path) {
            for id in root.subkeys() {
                let props_path = format!("{}\\{}\\Properties", root_path, id);
                if let Some(props) = RegKey::open(&props_path) {
                    if key_has_vb_trace(&props) {
                        left.push(format!("{}\\{}", root_path, id));
                    }
                }
            }
        }
    }
    left.extend(policy_store_traces());
    let root = std::env::var("SystemRoot").unwrap_or_else(|_| "C:\\Windows".to_string());
    for (path, _) in driver_inf_files(&root) {
        left.push(path.to_string_lossy().to_string());
    }
    for path in driver_store_entries(&root) {
        left.push(path.to_string_lossy().to_string());
    }
    for variable in ["ProgramFiles", "ProgramFiles(x86)"] {
        if let Ok(base) = std::env::var(variable) {
            let directory = Path::new(&base).join("VB").join("CABLE");
            if directory.exists() {
                left.push(directory.to_string_lossy().to_string());
            }
        }
    }
    left
}

pub(super) fn remove() -> Result<(), String> {
    enable_privilege("SeBackupPrivilege");
    enable_privilege("SeRestorePrivilege");
    let _ = run_command(
        &system32("taskkill.exe"),
        &["/F", "/IM", "VBCABLE_ControlPanel.exe"],
    );
    run_vendor_uninstaller();
    let mut changed = false;
    changed |= remove_pnp_devices();
    changed |= remove_driver_packages();
    changed |= remove_service();
    changed |= remove_endpoints();
    changed |= remove_policy_store();
    changed |= remove_registry_keys();
    changed |= remove_files();
    if changed {
        let _ = super::audio::with_stopped_audio(|| Ok(()));
    }
    let left = remaining_traces();
    if left.is_empty() {
        Ok(())
    } else {
        Err(format!(
            "VB-CABLE cleanup left traces behind:\n{}",
            left.join("\n")
        ))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn recognizes_vb_cable_text_in_registry_values() {
        assert!(is_vb_text("VB-Audio Virtual Cable"));
        assert!(is_vb_text("\\\\?\\root#media#...\\vbaudiovacwdm2022_out1_topo"));
        assert!(is_vb_text("CABLE Input"));
        assert!(!is_vb_text("Speakers (Realtek(R) Audio)"));
        assert!(!is_vb_text("hdmi#func_01&ven_15ad"));
        assert_eq!(
            decode_string(1, &"VB-Audio Virtual Cable\0".encode_utf16().flat_map(u16::to_le_bytes).collect::<Vec<_>>()),
            "VB-Audio Virtual Cable\0"
        );
        assert!(decode_string(4, &[1, 2, 3, 4]).is_empty());
    }

    #[test]
    fn enumerates_and_deletes_user_registry_subtrees() {
        let path = format!("Software\\LyraVbcableTest\\{}", std::process::id());
        let full = format!("HKCU\\{path}");
        run_command(
            &system32("reg.exe"),
            &["add", &full, "/ve", "/t", "REG_SZ", "/d", "root#media#vbaudiovacwdm", "/f"],
        )
        .unwrap();
        run_command(
            &system32("reg.exe"),
            &["add", &full, "/v", "Count", "/t", "REG_DWORD", "/d", "7", "/f"],
        )
        .unwrap();
        let key = RegKey::open_user(&path).unwrap();
        let values = key.values();
        assert!(values.iter().any(|(name, kind, data)| {
            name.is_empty() && *kind == 1 && decode_string(*kind, data).contains("vbaudiovacwdm")
        }));
        assert!(key.values().iter().any(|(name, kind, _)| name == "Count" && *kind == 4));
        assert!(key_has_vb_trace(&key));
        drop(key);
        assert!(delete_hkcu(&path));
        assert!(RegKey::open_user(&path).is_none());
        let parent = format!("HKCU\\Software\\LyraVbcableTest");
        let _ = run_command(&system32("reg.exe"), &["delete", &parent, "/f"]);
    }

    #[test]
    fn detects_driver_package_and_driver_store_leftovers() {
        let root = std::env::temp_dir().join(format!("LyraVbcableTest-{}", std::process::id()));
        let inf = root.join("INF");
        let repository = root
            .join("System32")
            .join("DriverStore")
            .join("FileRepository");
        let package = repository.join("vbmmecable64_win10.inf_amd64_test");
        fs::create_dir_all(&inf).unwrap();
        fs::create_dir_all(&package).unwrap();
        fs::write(
            inf.join("oem99.inf"),
            "[Version]\nProvider = VB-Audio Software\nCatalogFile = vbMmeCable64_win10.cat\n",
        )
        .unwrap();
        fs::write(inf.join("oem98.inf"), "[Version]\nProvider = Realtek\n").unwrap();
        let root_text = root.to_string_lossy().to_string();
        let infs = driver_inf_files(&root_text);
        assert_eq!(infs.len(), 1);
        assert_eq!(infs[0].1, "oem99.inf");
        let stores = driver_store_entries(&root_text);
        assert_eq!(stores.len(), 1);
        assert_eq!(stores[0], package);
        fs::remove_dir_all(root).unwrap();
    }
}

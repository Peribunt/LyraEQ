//! Automatic update check and installer download for installed Lyra EQ builds.
//!
//! The updater queries the latest GitHub release, compares semantic versions,
//! downloads `LyraEQ-Setup.exe` with the Windows system `curl.exe`, verifies its
//! size and PE header, then launches the installer elevated with
//! `--silent-update --relaunch`.

use serde_json::Value;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;
use std::sync::mpsc::{self, Receiver};

const RELEASE_API_URL: &str =
    "https://api.github.com/repos/Peribunt/LyraEQ/releases/latest";
const ASSET_NAME: &str = "LyraEQ-Setup.exe";
const CREATE_NO_WINDOW: u32 = 0x0800_0000;

pub enum UpdateEvent {
    Ready { version: String, installer: PathBuf },
}

pub fn should_check_on_start() -> bool {
    if std::env::var("LYRA_FORCE_UPDATE_CHECK")
        .map(|value| value != "0" && !value.is_empty())
        .unwrap_or(false)
    {
        return true;
    }
    installed_layout()
}

fn installed_layout() -> bool {
    std::env::current_exe()
        .ok()
        .and_then(|exe| {
            exe.parent().map(|parent| {
                parent.join("LyraEQ-Uninstall.exe").is_file()
                    || parent.join("Uninstall.exe").is_file()
            })
        })
        .unwrap_or(false)
}

pub fn spawn_check(current_version: &'static str) -> Receiver<UpdateEvent> {
    let (sender, receiver) = mpsc::channel();
    std::thread::spawn(move || {
        let current = std::env::var("LYRA_UPDATE_CURRENT_VERSION")
            .unwrap_or_else(|_| current_version.to_string());
        if let Ok(Some((version, installer))) = check_and_download(&current) {
            let _ = sender.send(UpdateEvent::Ready { version, installer });
        }
    });
    receiver
}

fn parse_version(text: &str) -> Option<(u64, u64, u64)> {
    let cleaned = text.trim().trim_start_matches(['v', 'V']);
    let core = cleaned.split(['-', '+']).next()?;
    let mut parts = core.split('.');
    let major = parts.next()?.parse().ok()?;
    let minor = parts.next()?.parse().ok()?;
    let patch_field = parts.next()?;
    let patch_digits: String = patch_field
        .chars()
        .take_while(|character| character.is_ascii_digit())
        .collect();
    if patch_digits.is_empty() {
        return None;
    }
    let patch = patch_digits.parse().ok()?;
    let suffix = &patch_field[patch_digits.len()..];
    if !suffix.is_empty() && !suffix.chars().all(|character| character.is_ascii_alphabetic()) {
        return None;
    }
    if parts.next().is_some() {
        return None;
    }
    Some((major, minor, patch))
}

fn normalize_version(tag: &str) -> Option<String> {
    let trimmed = tag.trim();
    let normalized = trimmed
        .strip_prefix('v')
        .or_else(|| trimmed.strip_prefix('V'))
        .unwrap_or(trimmed);
    parse_version(normalized)?;
    Some(normalized.to_string())
}

fn is_newer(remote: &str, current: &str) -> bool {
    match (parse_version(remote), parse_version(current)) {
        (Some(remote), Some(current)) => remote > current,
        _ => false,
    }
}

fn parse_release(json: &str) -> Result<Option<(String, String, Option<u64>)>, String> {
    let value: Value = serde_json::from_str(json).map_err(|error| error.to_string())?;
    if value.get("draft").and_then(Value::as_bool).unwrap_or(false)
        || value.get("prerelease").and_then(Value::as_bool).unwrap_or(false)
    {
        return Ok(None);
    }
    let Some(tag) = value.get("tag_name").and_then(Value::as_str) else {
        return Ok(None);
    };
    let Some(version) = normalize_version(tag) else {
        return Ok(None);
    };
    let Some(asset) = value
        .get("assets")
        .and_then(Value::as_array)
        .and_then(|assets| {
            assets.iter().find(|asset| {
                asset
                    .get("name")
                    .and_then(Value::as_str)
                    .map(|name| name.eq_ignore_ascii_case(ASSET_NAME))
                    .unwrap_or(false)
            })
        })
    else {
        return Ok(None);
    };
    let Some(url) = asset.get("browser_download_url").and_then(Value::as_str) else {
        return Ok(None);
    };
    let size = asset.get("size").and_then(Value::as_u64);
    Ok(Some((version, url.to_string(), size)))
}

fn system32_tool(name: &str) -> PathBuf {
    PathBuf::from(
        std::env::var_os("SystemRoot").unwrap_or_else(|| "C:\\Windows".into()),
    )
    .join("System32")
    .join(name)
}

fn curl_command() -> Command {
    let system_curl = system32_tool("curl.exe");
    let program = if system_curl.is_file() {
        system_curl
    } else {
        PathBuf::from("curl.exe")
    };
    let mut command = Command::new(program);
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        command.creation_flags(CREATE_NO_WINDOW);
    }
    command
}

fn http_get_text(url: &str) -> Result<String, String> {
    let output = curl_command()
        .args([
            "-fsSL",
            "--connect-timeout",
            "5",
            "--max-time",
            "20",
            "-H",
            "User-Agent: LyraEQ-Updater",
            "-H",
            "Accept: application/vnd.github+json",
            url,
        ])
        .output()
        .map_err(|error| format!("run curl.exe: {}", error))?;
    if !output.status.success() {
        return Err(format!(
            "curl failed: {}",
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    String::from_utf8(output.stdout).map_err(|error| error.to_string())
}

fn updates_dir() -> PathBuf {
    if let Some(local) = std::env::var_os("LOCALAPPDATA") {
        if !local.is_empty() {
            return PathBuf::from(local).join("Lyra EQ").join("updates");
        }
    }
    std::env::temp_dir().join("Lyra EQ").join("updates")
}

fn valid_installer(path: &Path, expected_size: Option<u64>) -> bool {
    let Ok(metadata) = fs::metadata(path) else {
        return false;
    };
    if !metadata.is_file() || metadata.len() < 1_000_000 {
        return false;
    }
    if let Some(expected) = expected_size {
        if metadata.len() != expected {
            return false;
        }
    }
    let mut header = [0u8; 2];
    use std::io::Read;
    fs::File::open(path)
        .and_then(|mut file| file.read_exact(&mut header))
        .map(|()| header == *b"MZ")
        .unwrap_or(false)
}

fn download_installer(
    version: &str,
    url: &str,
    expected_size: Option<u64>,
) -> Result<PathBuf, String> {
    let directory = updates_dir();
    fs::create_dir_all(&directory)
        .map_err(|error| format!("create {}: {}", directory.display(), error))?;
    let target = directory.join(format!("LyraEQ-Setup-{}.exe", version));
    if valid_installer(&target, expected_size) {
        return Ok(target);
    }
    let partial = directory.join(format!("LyraEQ-Setup-{}.exe.part", version));
    if partial.exists() {
        let _ = fs::remove_file(&partial);
    }
    let output = curl_command()
        .args([
            "-fsSL",
            "--connect-timeout",
            "10",
            "--max-time",
            "300",
            "-H",
            "User-Agent: LyraEQ-Updater",
            "-o",
        ])
        .arg(&partial)
        .arg(url)
        .output()
        .map_err(|error| format!("run curl.exe: {}", error))?;
    if !output.status.success() {
        let _ = fs::remove_file(&partial);
        return Err(format!(
            "download failed: {}",
            String::from_utf8_lossy(&output.stderr).trim()
        ));
    }
    let metadata = match fs::metadata(&partial) {
        Ok(metadata) => metadata,
        Err(error) => {
            let _ = fs::remove_file(&partial);
            return Err(format!("downloaded installer missing: {}", error));
        }
    };
    if let Some(expected) = expected_size {
        if metadata.len() != expected {
            let _ = fs::remove_file(&partial);
            return Err(format!(
                "installer size mismatch: got {} expected {}",
                metadata.len(),
                expected
            ));
        }
    }
    if !valid_installer(&partial, expected_size) {
        let _ = fs::remove_file(&partial);
        return Err("downloaded installer is not a valid Windows executable".to_string());
    }
    if target.exists() {
        let _ = fs::remove_file(&target);
    }
    fs::rename(&partial, &target)
        .map_err(|error| format!("finalize {}: {}", target.display(), error))?;
    Ok(target)
}

pub fn check_and_download(
    current_version: &str,
) -> Result<Option<(String, PathBuf)>, String> {
    let json = http_get_text(RELEASE_API_URL)?;
    let Some((version, url, expected_size)) = parse_release(&json)? else {
        return Ok(None);
    };
    if !is_newer(&version, current_version) {
        return Ok(None);
    }
    let installer = download_installer(&version, &url, expected_size)?;
    Ok(Some((version, installer)))
}

#[cfg(windows)]
pub fn launch_installer(installer: &Path) -> Result<(), String> {
    use std::ffi::c_void;
    use std::os::windows::ffi::OsStrExt;
    use std::ptr::null;
    use std::ptr::null_mut;

    #[link(name = "shell32")]
    extern "system" {
        fn ShellExecuteW(
            hwnd: *mut c_void,
            lpOperation: *const u16,
            lpFile: *const u16,
            lpParameters: *const u16,
            lpDirectory: *const u16,
            nShowCmd: i32,
        ) -> *mut c_void;
    }

    let file: Vec<u16> = installer
        .as_os_str()
        .encode_wide()
        .chain(std::iter::once(0))
        .collect();
    let operation: Vec<u16> = "runas"
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    let parameters: Vec<u16> = "--silent-update --relaunch"
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    let result = unsafe {
        ShellExecuteW(
            null_mut(),
            operation.as_ptr(),
            file.as_ptr(),
            parameters.as_ptr(),
            null(),
            1,
        )
    };
    if result as isize > 32 {
        Ok(())
    } else {
        Err(format!(
            "administrator elevation was cancelled or failed ({})",
            result as isize
        ))
    }
}

#[cfg(not(windows))]
pub fn launch_installer(_installer: &Path) -> Result<(), String> {
    Err("automatic updater is available on Windows only".to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn version_comparison_handles_tags() {
        assert_eq!(parse_version("v0.0.2"), Some((0, 0, 2)));
        assert_eq!(parse_version("1.2.3"), Some((1, 2, 3)));
        assert_eq!(parse_version("0.0.3-beta"), Some((0, 0, 3)));
        assert_eq!(parse_version("0.1.0b"), Some((0, 1, 0)));
        assert_eq!(parse_version("0.1.0-b"), Some((0, 1, 0)));
        assert_eq!(parse_version("0.1.0beta"), Some((0, 1, 0)));
        assert_eq!(parse_version("0.1.0b2"), None);
        assert_eq!(parse_version("bad"), None);
        assert!(is_newer("0.0.3", "0.0.2"));
        assert!(is_newer("v1.0.0", "0.9.9"));
        assert!(!is_newer("0.0.2", "0.0.2"));
        assert!(!is_newer("0.0.1", "0.0.2"));
    }

    #[test]
    fn release_json_selects_windows_installer_asset() {
        let json = r#"{
            "tag_name": "v0.0.3",
            "draft": false,
            "prerelease": false,
            "assets": [
                {"name": "notes.txt", "browser_download_url": "https://example.test/notes.txt", "size": 10},
                {"name": "LyraEQ-Setup.exe", "browser_download_url": "https://example.test/setup.exe", "size": 12345678}
            ]
        }"#;
        let parsed = parse_release(json).unwrap().unwrap();
        assert_eq!(parsed.0, "0.0.3");
        assert_eq!(parsed.1, "https://example.test/setup.exe");
        assert_eq!(parsed.2, Some(12345678));
        assert!(parse_release(r#"{"tag_name":"v0.0.3","prerelease":true}"#).unwrap().is_none());
    }

    #[test]
    #[ignore]
    fn live_release_check_downloads_newer_installer() {
        let result = check_and_download("0.0.1").unwrap();
        let (version, installer) = result.expect("expected a release newer than 0.0.1");
        assert!(parse_version(&version).is_some());
        assert!(valid_installer(&installer, None), "{}", installer.display());
    }
}

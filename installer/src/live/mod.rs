use super::*;
use engine::{Change, Engine};
use registry::Transaction;
use std::os::windows::io::{FromRawHandle, OwnedHandle};

mod audio;
mod endpoints;
mod engine;
mod files;
mod registry;
#[cfg(test)]
mod tests;

const OWNER: &str = "SOFTWARE\\LyraDeskAudio";
const TITLE: &str = "Lyra Desk Audio";

#[link(name = "kernel32")]
extern "system" {
    fn CreateMutexW(attributes: *mut c_void, owned: i32, name: *const u16) -> *mut c_void;
    fn GetSystemWindowsDirectoryW(buffer: *mut u16, size: u32) -> u32;
}

fn last_error(operation: &str) -> String {
    format!("{operation}: {}", std::io::Error::last_os_error())
}

fn prepare() -> Result<OwnedHandle, String> {
    // Trust neither the caller's working directory nor its SystemRoot for
    // elevated invocations of regsvr32 and icacls.
    let mut path = [0u16; 260];
    let size = unsafe { GetSystemWindowsDirectoryW(path.as_mut_ptr(), path.len() as u32) } as usize;
    if size == 0 || size >= path.len() { return Err(last_error("Locate Windows")); }
    let windows = String::from_utf16_lossy(&path[..size]);
    std::env::set_current_dir(Path::new(&windows).join("System32")).map_err(|e| e.to_string())?;
    std::env::set_var("SystemRoot", windows);
    let name = wide("Global\\LyraDeskAudio.Setup");
    let lock = unsafe { CreateMutexW(null_mut(), 0, name.as_ptr()) };
    if lock.is_null() { return Err(last_error("Lock audio setup")); }
    let exists = std::io::Error::last_os_error().raw_os_error() == Some(183);
    let lock = unsafe { OwnedHandle::from_raw_handle(lock) };
    if exists { return Err("Another audio setup is already in progress.".into()); }
    Ok(lock)
}

fn guid(id: &str) -> bool {
    id.len() == 38 && id.bytes().enumerate().all(|(index, byte)| match index {
        0 => byte == b'{',
        9 | 14 | 19 | 24 => byte == b'-',
        37 => byte == b'}',
        _ => byte.is_ascii_hexdigit(),
    })
}

fn confirm(action: &str, change: Change) -> bool {
    const MB_DEFBUTTON2: u32 = 0x100;
    let engine = match change {
        Change::Install => "Install Equalizer APO in Program Files, make its configuration editable by local users and turn off protected audio processing (DisableProtectedAudioDG) system-wide. This can affect protected media playback.",
        Change::Remove => "If no other device or installation uses Desk’s engine, remove it and restore the protected audio setting. Configuration files will be kept.",
        Change::Update => "Update missing or changed Equalizer APO files and repair registration if needed. Keep your configuration and device choices.",
        Change::Upgrade => "Back up the existing Equalizer APO installation, then upgrade it to Lyra’s bundled engine. Keep your configuration and device choices.",
        Change::Restore => "Restore the original Equalizer APO engine from the backup made by Desk. Keep your current configuration.",
        Change::Keep => "Keep the existing Equalizer APO installation and configuration.",
    };
    let message = wide(&format!("{action}\n\n{engine}\n\nWindows Audio and running services that depend on it will restart. Playback, calls and recording on all devices will be interrupted.\n\nContinue?"));
    unsafe { MessageBoxW(null_mut(), message.as_ptr(), wide(TITLE).as_ptr(),
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES }
}

pub(crate) fn run() -> Result<i32, String> {
    let args: Vec<_> = std::env::args_os().skip(1).map(|arg| arg.to_string_lossy().into_owned()).collect();
    let (operation, selected) = match args.as_slice() {
        [action, id] if action == "--attach" && guid(id) => ("Enable playback effects", Some(id)),
        [action, id] if action == "--attach-input" && guid(id) => ("Enable recording effects", Some(id)),
        [action, id] if action == "--detach" && guid(id) => ("Remove audio effects", Some(id)),
        [action] if action == "--detach-all" => ("Restore all audio devices", None),
        [action] if action == "--ensure-engine" => ("Set up Equalizer APO", None),
        _ => return Ok(87),
    };
    if !is_elevated() { return Ok(740); }
    configure(&args[0], selected).map_err(|error| match selected {
        Some(id) => format!("{operation}\nDevice: {id}\n\n{error}"),
        None => format!("{operation}\n\n{error}"),
    })
}

fn configure(action: &str, selected: Option<&String>) -> Result<i32, String> {
    let _lock = prepare()?;
    if action == "--ensure-engine" {
        let (engine, plan) = Engine::discover()?;
        if plan == Change::Keep { return Ok(0); }
        let message = format!("Set up Equalizer APO for Lyra Desk?\n{}", engine.directory().display());
        if !confirm(&message, plan) { return Ok(1223); }
        return engine.enable(None, plan);
    }
    if action == "--attach" || action == "--attach-input" {
        let id = selected.unwrap();
        let input = action == "--attach-input";
        let device = enumerate_devices().into_iter()
            .find(|d| d.input == input && d.id.eq_ignore_ascii_case(id) && !d.disabled && !d.unplugged)
            .ok_or("The selected audio device is no longer available.")?;
        if device.installed {
            return Err("This device already uses Equalizer APO. Nothing was changed.".into());
        }
        let (engine, plan) = Engine::discover()?;
        let kind = if input { "recording" } else { "playback" };
        let message = format!("Enable {kind} effects for {}?\n{}\n{}", device.name, device.id, engine.directory().display());
        if !confirm(&message, plan) { return Ok(1223); }
        return engine.enable(Some(&device), plan);
    }

    // Snapshot the scope of consent, not a live registry transaction. A modal
    // prompt can be left open indefinitely while other audio clients run.
    let engine = Engine::locate()?;
    let ownership = owned_outputs(&Transaction::begin()?)?;
    let owned = &ownership.devices;
    let last = selected.is_none() || owned.len() == 1;
    let restore = ownership.legacy.as_ref().filter(|_| selected.is_none());
    let plan = if restore.is_some() { Change::Restore }
        else if last && ownership.private { Change::Remove }
        else { Change::Keep };
    let targets = if let Some(id) = selected {
        let target = owned.iter().find(|saved| saved.eq_ignore_ascii_case(id))
            .ok_or("Desk does not own this output.")?;
        let name = enumerate_devices().into_iter().find(|d| d.id.eq_ignore_ascii_case(id))
            .map(|d| d.name).unwrap_or_default();
        if !confirm(&format!("Restore original audio effects for {name}?\n{id}"), plan) { return Ok(1223); }
        std::slice::from_ref(target)
    } else {
        if owned.is_empty() && plan == Change::Keep { return Ok(0); }
        let message = if owned.is_empty() { "Remove Lyra Desk audio integration?".to_string() }
            else { format!("Restore original audio effects on all {} devices attached by Lyra Desk?", owned.len()) };
        if !confirm(&message, plan) { return Ok(1223); }
        owned.as_slice()
    };
    engine.disable(restore, |tx| {
        if owned_outputs(tx)? != ownership {
            return Err("Desk output ownership changed during setup. Refresh outputs and retry.".into());
        }
        for id in targets {
            endpoints::detach(tx, id).map_err(|error| format!("Restore output {id}:\n{error}"))?;
        }
        if !last { return Ok(Change::Keep); }
        let owner = tx.read(OWNER)?.ok_or("Desk no longer owns this output.")?;
        let change = engine.last_detach(tx, &owner)?;
        drop(owner);
        if ownership.legacy.is_none() || restore.is_some() { tx.delete(OWNER)?; }
        Ok(change)
    })
}

#[derive(Default, PartialEq)]
struct Ownership {
    devices: Vec<String>,
    private: bool,
    legacy: Option<(PathBuf, PathBuf)>,
}

fn owned_outputs(tx: &Transaction) -> Result<Ownership, String> {
    let Some(owner) = tx.read(OWNER)? else { return Ok(Ownership::default()); };
    let mut devices = owner.children()?;
    if !devices.iter().all(|id| guid(id)) { return Err("Invalid Desk output backup.".into()); }
    devices.sort_unstable();
    let legacy = owner.get_string("LegacyEngine").zip(owner.get_string("LegacyBackup"))
        .map(|(dir, backup)| (PathBuf::from(dir), PathBuf::from(backup)));
    Ok(Ownership { devices, private: owner.get_dword("OwnsEngine") == Some(1), legacy })
}

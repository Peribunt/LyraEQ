use super::*;
use engine::{Change, Engine};
use registry::Transaction;
use std::os::windows::io::{FromRawHandle, OwnedHandle};

mod audio;
mod endpoints;
mod engine;
mod files;
mod registry;
mod vbcable;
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
    let engine = match change {
        Change::Install => "Install Equalizer APO with locally editable settings. Disabling protected audio system-wide may affect protected media.\n\n",
        Change::Remove => "Remove the engine if unused and restore protected audio settings. Keep configuration files.\n\n",
        Change::Update => "Repair Equalizer APO files and registration. Keep existing APO assignments.\n\n",
        Change::Upgrade => "Back up Equalizer APO and upgrade to Lyra’s version. Keep existing APO assignments.\n\n",
        Change::Restore => "Restore the original Equalizer APO engine. Keep current settings.\n\n",
        Change::Keep => "",
    };
    let message = format!("{action}\n\n{engine}Restarting Windows Audio and dependent services interrupts playback, calls and recording on all devices.");
    dialog("Confirm audio changes", &message, Some("Apply changes"), DialogTone::Warning)
}

#[derive(Default, Clone, Copy)]
struct Keep {
    cable: bool,
    apo: bool,
}

impl Keep {
    fn parse(flags: &[String]) -> Option<Self> {
        let mut keep = Self::default();
        for flag in flags {
            match flag.as_str() {
                "--keep-cable" if !keep.cable => keep.cable = true,
                "--keep-apo" if !keep.apo => keep.apo = true,
                _ => return None,
            }
        }
        Some(keep)
    }
}

fn operation(action: &str, ids: &[String]) -> Option<&'static str> {
    match (action, ids) {
        ("--attach", [id]) if guid(id) => Some("Enable playback effects"),
        ("--route", [a, b]) if guid(a) && guid(b) && !a.eq_ignore_ascii_case(b) => Some("Set up Music and Media outputs"),
        ("--attach-input", [id]) if guid(id) => Some("Enable recording effects"),
        ("--detach", [id]) if guid(id) => Some("Remove audio effects"),
        ("--detach-all", flags) if Keep::parse(flags).is_some() => Some("Remove Desk audio integration"),
        ("--ensure-engine", []) => Some("Set up Equalizer APO"),
        _ => None,
    }
}

pub(crate) fn run() -> Result<i32, String> {
    let args: Vec<_> = std::env::args_os().skip(1).map(|arg| arg.to_string_lossy().into_owned()).collect();
    let Some((action, ids)) = args.split_first() else { return Ok(87); };
    let Some(operation) = operation(action, ids) else { return Ok(87); };
    if !is_elevated() { return Ok(740); }
    configure(action, ids).map_err(|error| {
        if ids.is_empty() || action == "--detach-all" { format!("{operation}\n\n{error}") }
        else { format!("{operation}\nDevice: {}\n\n{error}", ids.join("\nDevice: ")) }
    })
}

enum Setup<'a> {
    EngineOnly,
    Attach(&'a AudioDevice),
    Route { music: &'a AudioDevice, media: &'a AudioDevice },
}

fn configure(action: &str, ids: &[String]) -> Result<i32, String> {
    let _lock = prepare()?;
    if action == "--ensure-engine" {
        let (engine, plan) = Engine::discover()?;
        if plan == Change::Keep { return Ok(0); }
        let message = format!("Set up Equalizer APO for Lyra Desk?\n{}", engine.directory().display());
        if !confirm(&message, plan) { return Ok(1223); }
        return engine.enable(Setup::EngineOnly, plan);
    }
    if matches!(action, "--attach" | "--attach-input" | "--route") {
        let input = action == "--attach-input";
        let devices = enumerate_devices();
        let select = |id: &String| -> Result<&AudioDevice, String> {
            let device = devices.iter()
                .find(|d| d.input == input && d.id.eq_ignore_ascii_case(id) && !d.disabled && !d.unplugged)
                .ok_or("The selected audio device is no longer available.")?;
            if action != "--route" && device.installed {
                return Err("This device already uses Equalizer APO. Nothing was changed.".into());
            }
            Ok(device)
        };
        let first = select(&ids[0])?;
        let (setup, message) = if action == "--route" {
            let media = select(&ids[1])?;
            if !first.cable_render || media.cable_render {
                return Err("Select VB-CABLE for Music and a physical playback output for Media.".into());
            }
            (Setup::Route { music: first, media }, format!(
                "{} → Lyra Music\n{}\nPlayback: {}\n{}\n\nSet the Music name and icon, disable the unused 16-channel cable input and enable missing effects. Physical output names are preserved.",
                first.name, first.id, media.name, media.id))
        } else {
            let kind = if input { "recording" } else { "playback" };
            (Setup::Attach(first), format!("Enable Equalizer APO {kind} effects for {}?\n{}", first.name, first.id))
        };
        let (engine, plan) = Engine::discover()?;
        if !confirm(&format!("{message}\n{}", engine.directory().display()), plan) { return Ok(1223); }
        return engine.enable(setup, plan);
    }

    if action == "--detach-all" {
        let keep = Keep::parse(ids).ok_or("Invalid uninstall options.")?;
        detach(None, keep)
    } else {
        detach(Some(&ids[0]), Keep { cable: true, apo: false })
    }
}

fn detach(selected: Option<&str>, keep: Keep) -> Result<i32, String> {
    // Snapshot the scope of consent, not a live registry transaction. A modal
    // prompt can be left open indefinitely while other audio clients run.
    let ownership = owned_outputs(&Transaction::begin()?)?;
    let owned = &ownership.devices;
    let last = selected.is_none() || owned.len() == 1;
    let plan = ownership.detach_plan(selected.is_none(), keep);
    let remove_cable = !keep.cable && vbcable::present();
    let targets = if let Some(id) = selected {
        let target = owned.iter().find(|saved| saved.eq_ignore_ascii_case(id))
            .ok_or("Desk does not own this output.")?;
        let name = enumerate_devices().into_iter().find(|d| d.id.eq_ignore_ascii_case(id))
            .map(|d| d.name).unwrap_or_default();
        if !confirm(&format!("Restore the device settings changed by Desk for {name}?\n{id}"), plan) { return Ok(1223); }
        std::slice::from_ref(target)
    } else {
        if owned.is_empty() && plan == Change::Keep && !remove_cable { return Ok(0); }
        let mut message = String::from("Remove Lyra Desk audio integration?");
        if !owned.is_empty() { message.push_str("\nRestore device settings changed by Desk."); }
        if keep.apo { message.push_str("\nKeep Equalizer APO installed."); }
        if remove_cable { message.push_str("\nRemove standard VB-CABLE for all apps and users. Windows may need a restart."); }
        if !confirm(&message, plan) { return Ok(1223); }
        owned.as_slice()
    };
    // Never remove a driver if its device backups failed to restore.
    let mut status = 0;
    if !targets.is_empty() || plan != Change::Keep {
        let engine = Engine::locate()?;
        let restore = ownership.legacy.as_ref().filter(|_| plan == Change::Restore);
        status = engine.disable(restore, |tx| {
            if owned_outputs(tx)? != ownership {
                return Err("Desk output ownership changed during setup. Refresh outputs and retry.".into());
            }
            for id in targets {
                endpoints::detach(tx, id).map_err(|error| format!("Restore output {id}:\n{error}"))?;
            }
            if !last { return Ok(Change::Keep); }
            let owner = tx.read(OWNER)?.ok_or("Desk no longer owns this output.")?;
            if owner.get_dword("CreatedChildKey") == Some(1) { tx.remove_empty(CHILD_APO_KEY)?; }
            let change = if plan == Change::Remove { engine.last_detach(tx, &owner)? } else { Change::Keep };
            drop(owner);
            // Keep the private install metadata or shared-engine backup for
            // a future uninstall if the user elects to retain the engine.
            if !(keep.apo && ownership.private) && (ownership.legacy.is_none() || restore.is_some()) {
                tx.delete(OWNER)?;
            }
            Ok(change)
        })?;
    }
    if remove_cable && vbcable::remove()? == 3010 { status = 3010; }
    Ok(status)
}

#[derive(Default, PartialEq)]
struct Ownership {
    devices: Vec<String>,
    private: bool,
    legacy: Option<(PathBuf, PathBuf)>,
}

impl Ownership {
    fn detach_plan(&self, all: bool, keep: Keep) -> Change {
        if keep.apo { return Change::Keep; }
        if all && self.legacy.is_some() { return Change::Restore; }
        if self.private && (all || self.devices.len() == 1) { return Change::Remove; }
        Change::Keep
    }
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

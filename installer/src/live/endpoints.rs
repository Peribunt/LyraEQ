use super::*;

// Keep the v2 Child APOs backup compatible with Device Selector. The separate
// Desk record also covers property types, enhancements and processing modes.
const EXTRA: [&str; 5] = [
    FX_TITLE_NAME, SFX_MODES_NAME, MFX_MODES_NAME, EFX_MODES_NAME, DISABLE_ENHANCEMENTS_NAME,
];
const CHILD: [&str; 4] = ["Version", "PreMixChild", "PostMixChild", "AllowSilentBufferModification"];

fn uses_engine(fx: &RegKey) -> Result<bool, String> {
    for name in APO_VALUE_NAMES.into_iter().chain(MULTI_VALUE_NAMES) {
        if let Some((_, data)) = fx.try_raw_value(name)? {
            let units: Vec<_> = data.chunks_exact(2).map(|b| u16::from_le_bytes([b[0], b[1]])).collect();
            if String::from_utf16_lossy(&units).split('\0').any(guid_is_ours) {
                return Ok(true);
            }
        }
    }
    Ok(false)
}

// Include capture, disabled and not-present devices when deciding whether the
// shared COM classes are still in use.
pub(super) fn any_users(tx: &Transaction) -> Result<bool, String> {
    for kind in ["Render", "Capture"] {
        let root = format!("{MM_DEVICES_KEY}\\{kind}");
        if let Some(devices) = tx.read(&root)? {
            for id in devices.children()? {
                if let Some(fx) = tx.read(&format!("{root}\\{id}\\FxProperties"))? {
                    if uses_engine(&fx)? { return Ok(true); }
                }
            }
        }
    }
    Ok(false)
}

pub(super) fn attach(tx: &Transaction, device: &AudioDevice) -> Result<(), String> {
    if tx.read(&device.registry_path())?.is_none() {
        return Err("The selected playback device is no longer present.".into());
    }
    let (parent, new_parent) = tx.create(CHILD_APO_KEY)?;
    if parent.try_raw_value(&device.id)?.is_some() {
        return Err("This device already has a legacy Equalizer APO backup.".into());
    }
    if new_parent { tx.create(OWNER)?.0.set_dword("CreatedChildKey", 1)?; }
    let child_path = format!("{CHILD_APO_KEY}\\{}", device.id);
    let backup = tx.new_key(&format!("{OWNER}\\{}", device.id))?;
    let path = fx_path_for(device);
    let (fx, created) = tx.create(&path)?;
    if uses_engine(&fx)? {
        return Err("This output already uses Equalizer APO. Its installation was not changed.".into());
    }
    backup.set_dword("CreatedFx", created as u32)?;
    backup.set_dword("Capture", device.input as u32)?;
    for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
        let value = fx.try_raw_value(name)?;
        if value.is_some() { backup.replace(&format!("Before:{name}"), &value)?; }
    }
    let fx = install_effects(device, (!created).then_some(fx), || tx.new_key(&child_path),
        || tx.create(&path).map(|(key, _)| key))?;
    if !uses_engine(&fx)? || fx.try_raw_value(DISABLE_ENHANCEMENTS_NAME)?.is_some() {
        return Err("Windows did not enable the audio effects on this output.".into());
    }
    for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
        let value = fx.try_raw_value(name)?;
        if value.is_some() { backup.replace(&format!("After:{name}"), &value)?; }
    }
    let child = tx.read(&child_path)?.ok_or("Missing child APO backup")?;
    for name in APO_VALUE_NAMES.into_iter().chain(CHILD) {
        backup.replace(&format!("Child:{name}"), &child.try_raw_value(name)?)?;
    }
    backup.set_dword("Version", 1)
}

pub(super) fn detach(tx: &Transaction, id: &str) -> Result<(), String> {
    let record = format!("{OWNER}\\{id}");
    let backup = tx.read(&record)?.ok_or("Desk does not own this output.")?;
    if backup.get_dword("Version") != Some(1) {
        return Err(format!("Cannot read the Desk backup for {id}."));
    }
    // Older Desk backups predate input support and always target Render.
    let kind = if backup.get_dword("Capture") == Some(1) { "Capture" } else { "Render" };
    let path = format!("{MM_DEVICES_KEY}\\{kind}\\{id}\\FxProperties");
    // Do not recreate endpoints removed by Windows or revert subsequent edits
    // from the driver or Sound settings. Never delete a populated FxProperties.
    if tx.read(&path)?.is_some() {
        let (fx, _) = tx.create(&path)?;
        for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
            let original = backup.try_raw_value(&format!("Before:{name}"))?;
            let installed = backup.try_raw_value(&format!("After:{name}"))?;
            if original != installed && fx.try_raw_value(name)? == installed {
                fx.replace(name, &original)?;
            }
        }
        if uses_engine(&fx)? {
            return Err(format!("Another application changed the APO chain for {id}. Restore it in Device Selector first."));
        }
        drop(fx);
        if backup.get_dword("CreatedFx") == Some(1) { tx.remove_empty(&path)?; }
    }
    let child_path = format!("{CHILD_APO_KEY}\\{id}");
    if tx.read(&child_path)?.is_some() {
        let (child, _) = tx.create(&child_path)?;
        // A newer Device Selector may have replaced this backup. Keep a
        // modified record intact instead of deleting a subset of its fields.
        let mut unchanged = true;
        for name in APO_VALUE_NAMES.into_iter().chain(CHILD) {
            if child.try_raw_value(name)? != backup.try_raw_value(&format!("Child:{name}"))? {
                unchanged = false;
                break;
            }
        }
        if unchanged {
            for name in APO_VALUE_NAMES.into_iter().chain(CHILD) {
                child.replace(name, &None)?;
            }
        }
        drop(child);
        tx.remove_empty(&child_path)?;
    }
    drop(backup);
    tx.delete(&record)
}

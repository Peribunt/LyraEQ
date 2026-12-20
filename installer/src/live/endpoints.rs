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

const EFFECTS: u32 = 1;
const NAME_ONLY: u32 = 2;
const ORIGINAL: &str = "Before:ConnectionName";
const ASSIGNED: &str = "After:ConnectionName";

fn name_cable(props: &RegKey, backup: &RegKey) -> Result<(), String> {
    const LABEL: &str = "Lyra Music";
    let current = props.try_raw_value(CONNECTION_NAME)?;
    let assigned = backup.try_raw_value(ASSIGNED)?;
    // Preserve the first name across repairs. A later user edit becomes
    // the new baseline when the user explicitly sets up routing again.
    if assigned.is_none() || current != assigned {
        backup.replace(ORIGINAL, &current)?;
    }
    props.set_string(CONNECTION_NAME, LABEL)?;
    backup.set_string(ASSIGNED, LABEL)
}

fn restore_name(props: &RegKey, backup: &RegKey) -> Result<(), String> {
    let assigned = backup.try_raw_value(ASSIGNED)?;
    if assigned.is_some() && props.try_raw_value(CONNECTION_NAME)? == assigned {
        props.replace(CONNECTION_NAME, &backup.try_raw_value(ORIGINAL)?)?;
    }
    Ok(())
}

#[test]
fn route_names_restore_original_but_not_over_user_edits() {
    // Never commit these private HKCU keys.
    let tx = Transaction::begin().unwrap();
    let props = tx.scratch_key("RouteProperties");
    let backup = tx.scratch_key("RouteBackup");
    // Snapshot left by the old Media setup.
    backup.set_string(ORIGINAL, "Speakers").unwrap();
    backup.set_string(ASSIGNED, "Lyra Media").unwrap();
    props.set_string(CONNECTION_NAME, "Lyra Media").unwrap();
    restore_name(&props, &backup).unwrap();
    assert_eq!(props.get_string(CONNECTION_NAME).as_deref(), Some("Speakers"));

    props.set_string(CONNECTION_NAME, "My headphones").unwrap();
    restore_name(&props, &backup).unwrap();
    assert_eq!(props.get_string(CONNECTION_NAME).as_deref(), Some("My headphones"));

    props.set_string(CONNECTION_NAME, "CABLE Input").unwrap();
    name_cable(&props, &backup).unwrap();
    name_cable(&props, &backup).unwrap();
    assert_eq!(props.get_string(CONNECTION_NAME).as_deref(), Some("Lyra Music"));
    restore_name(&props, &backup).unwrap();
    assert_eq!(props.get_string(CONNECTION_NAME).as_deref(), Some("CABLE Input"));

    props.replace(CONNECTION_NAME, &None).unwrap();
    name_cable(&props, &backup).unwrap();
    restore_name(&props, &backup).unwrap();
    assert!(props.try_raw_value(CONNECTION_NAME).unwrap().is_none());
}

fn release_name(tx: &Transaction, id: &str, backup: &RegKey) -> Result<(), String> {
    if backup.try_raw_value(ASSIGNED)?.is_none() { return Ok(()); }
    let path = format!("{MM_DEVICES_KEY}\\Render\\{id}\\Properties");
    if tx.read(&path)?.is_some() {
        restore_name(&tx.create(&path)?.0, backup)?;
    }
    Ok(())
}

fn version(backup: &RegKey, id: &str) -> Result<u32, String> {
    match backup.get_dword("Version") {
        Some(v @ (EFFECTS | NAME_ONLY)) => Ok(v),
        _ => Err(format!("Cannot read the Desk backup for {id}.")),
    }
}

pub(super) fn route(tx: &Transaction, music: &AudioDevice, media: &AudioDevice) -> Result<(), String> {
    // Older versions also named the active physical output. Release that
    // name even when reusing the same pair, without touching its effects.
    for id in owned_outputs(tx)?.devices {
        if id.eq_ignore_ascii_case(&music.id) { continue; }
        let record = format!("{OWNER}\\{id}");
        let backup = tx.read(&record)?.ok_or("Missing Desk backup.")?;
        if backup.try_raw_value(ASSIGNED)?.is_none() { continue; }
        let name_only = version(&backup, &id)? == NAME_ONLY;
        release_name(tx, &id, &backup)?;
        drop(backup);
        if name_only {
            tx.delete(&record)?;
        } else {
            let (backup, _) = tx.create(&record)?;
            backup.replace(ORIGINAL, &None)?;
            backup.replace(ASSIGNED, &None)?;
        }
    }
    for device in [music, media] {
        route_device(tx, device)
            .map_err(|error| format!("Configure {}:\n{error}", device.name))?;
    }
    Ok(())
}

// Older Desk versions put SFX/EFX on otherwise empty cable endpoints. Change
// only that exact installation. Keep the original and Child APO backups intact
// so detach restores the pre-Desk state, including any original mode lists.
fn repair_cable(fx: &RegKey, backup: &RegKey) -> Result<(), String> {
    if backup.get_string(&format!("After:{EFX_NAME}")).as_deref() != Some(POST_MIX_GUID)
        || backup.get_string(&format!("After:{SFX_NAME}")).as_deref() != Some(PRE_MIX_GUID)
        || APO_VALUE_NAMES.iter().any(|name| backup.has_value(&format!("Before:{name}"))) {
        return Ok(());
    }
    for name in APO_VALUE_NAMES.into_iter().chain(MULTI_VALUE_NAMES).chain([SFX_MODES_NAME, EFX_MODES_NAME]) {
        if fx.try_raw_value(name)? != backup.try_raw_value(&format!("After:{name}"))? {
            return Err("The cable effects changed outside Desk. Check the device in Equalizer APO Device Selector before repairing Room.".into());
        }
    }
    for name in [SFX_NAME, EFX_NAME, SFX_MODES_NAME, EFX_MODES_NAME] {
        let original = backup.try_raw_value(&format!("Before:{name}"))?;
        fx.replace(name, &original)?;
        backup.replace(&format!("After:{name}"), &original)?;
    }
    for (name, guid) in [(LFX_NAME, PRE_MIX_GUID), (GFX_NAME, POST_MIX_GUID)] {
        fx.set_string(name, guid)?;
        backup.set_string(&format!("After:{name}"), guid)?;
    }
    Ok(())
}

#[test]
fn cable_render_uses_legacy_effects_and_repair_preserves_driver_edits() {
    assert!(standard_cable("2- VB-Audio Virtual Cable"));
    assert!(!standard_cable("VB-Audio Virtual Cable A"));
    let tx = Transaction::begin().unwrap();
    let device = AudioDevice {
        id: String::new(), name: "Lyra Music".into(), input: false,
        cable_render: standard_cable("VB-Audio Virtual Cable"),
        installed: false, disabled: false, unplugged: false,
    };
    let fresh = install_effects(&device, Some(tx.scratch_key("NewCable")),
        || Ok(tx.scratch_key("NewCableChild")), || unreachable!()).unwrap();
    assert_eq!(fresh.get_string(GFX_NAME).as_deref(), Some(POST_MIX_GUID));
    assert!(!fresh.has_value(EFX_NAME));

    let fx = tx.scratch_key("OldCable");
    let backup = tx.scratch_key("CableBackup");
    fx.set_string(SFX_NAME, PRE_MIX_GUID).unwrap();
    fx.set_string(EFX_NAME, POST_MIX_GUID).unwrap();
    fx.set_multi(EFX_MODES_NAME, &[DEFAULT_PROCESSING_MODE]).unwrap();
    for name in [SFX_NAME, EFX_NAME, EFX_MODES_NAME] {
        backup.replace(&format!("After:{name}"), &fx.try_raw_value(name).unwrap()).unwrap();
    }
    fx.set_string(GFX_NAME, "another effect").unwrap();
    assert!(repair_cable(&fx, &backup).is_err());
    assert_eq!(fx.get_string(GFX_NAME).as_deref(), Some("another effect"));
    fx.replace(GFX_NAME, &None).unwrap();
    repair_cable(&fx, &backup).unwrap();
    assert_eq!(fx.get_string(LFX_NAME).as_deref(), Some(PRE_MIX_GUID));
    assert_eq!(fx.get_string(GFX_NAME).as_deref(), Some(POST_MIX_GUID));
    assert!(!fx.has_value(EFX_MODES_NAME));
    for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
        assert_eq!(fx.try_raw_value(name).unwrap(), backup.try_raw_value(&format!("After:{name}")).unwrap());
    }
}

fn route_device(tx: &Transaction, device: &AudioDevice) -> Result<(), String> {
    require_active(tx, device)?;
    let installed = match tx.read(&fx_path_for(device))? {
        Some(fx) => uses_engine(&fx)?,
        None => false,
    };
    // An existing third-party installation on the physical output needs
    // neither a property change nor a Desk ownership record.
    if installed && !device.cable_render { return Ok(()); }
    let (backup, created) = tx.create(&format!("{OWNER}\\{}", device.id))?;
    let owns_effects = !created && version(&backup, &device.id)? == EFFECTS;
    if owns_effects && backup.get_dword("Capture") == Some(1) {
        return Err("This identifier already belongs to a recording device.".into());
    }
    if !installed {
        // A driver update may have reset the effects but left Desk’s backup.
        // Retire only unchanged Desk settings before taking a fresh snapshot.
        if owns_effects { restore_effects(tx, &device.id, &backup)?; }
        install(tx, device, &backup)?;
    } else if owns_effects && device.cable_render {
        repair_cable(&tx.create(&fx_path_for(device))?.0, &backup)?;
    } else if created {
        backup.set_dword("Version", NAME_ONLY)?;
    }
    if device.cable_render {
        let path = format!("{}\\Properties", device.registry_path());
        name_cable(&tx.create(&path)?.0, &backup)?;
    }
    Ok(())
}

fn require_active(tx: &Transaction, device: &AudioDevice) -> Result<(), String> {
    // Availability may change while the consent prompt is open.
    let state = tx.read(&device.registry_path())?.and_then(|key| key.get_dword("DeviceState"));
    if !matches!(state, Some(flags) if flags & 0x1000_000f == 1) {
        return Err("The selected audio device is no longer active.".into());
    }
    Ok(())
}

pub(super) fn attach(tx: &Transaction, device: &AudioDevice) -> Result<(), String> {
    require_active(tx, device)?;
    let backup = tx.new_key(&format!("{OWNER}\\{}", device.id))?;
    install(tx, device, &backup)
}

fn install(tx: &Transaction, device: &AudioDevice, backup: &RegKey) -> Result<(), String> {
    let (parent, new_parent) = tx.create(CHILD_APO_KEY)?;
    if parent.try_raw_value(&device.id)?.is_some() {
        return Err("This device already has a legacy Equalizer APO backup.".into());
    }
    if new_parent { tx.create(OWNER)?.0.set_dword("CreatedChildKey", 1)?; }
    let child_path = format!("{CHILD_APO_KEY}\\{}", device.id);
    let path = fx_path_for(device);
    let (fx, created) = tx.create(&path)?;
    if uses_engine(&fx)? {
        return Err("This output already uses Equalizer APO. Its installation was not changed.".into());
    }
    backup.set_dword("CreatedFx", created as u32)?;
    backup.set_dword("Capture", device.input as u32)?;
    for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
        let value = fx.try_raw_value(name)?;
        backup.replace(&format!("Before:{name}"), &value)?;
    }
    let fx = install_effects(device, (!created).then_some(fx), || tx.new_key(&child_path),
        || tx.create(&path).map(|(key, _)| key))?;
    if !uses_engine(&fx)? || fx.try_raw_value(DISABLE_ENHANCEMENTS_NAME)?.is_some() {
        return Err("Windows did not enable the audio effects on this output.".into());
    }
    for name in APO_VALUE_NAMES.into_iter().chain(EXTRA) {
        let value = fx.try_raw_value(name)?;
        backup.replace(&format!("After:{name}"), &value)?;
    }
    let child = tx.read(&child_path)?.ok_or("Missing child APO backup")?;
    for name in APO_VALUE_NAMES.into_iter().chain(CHILD) {
        backup.replace(&format!("Child:{name}"), &child.try_raw_value(name)?)?;
    }
    backup.set_dword("Version", EFFECTS)
}

pub(super) fn detach(tx: &Transaction, id: &str) -> Result<(), String> {
    let record = format!("{OWNER}\\{id}");
    let backup = tx.read(&record)?.ok_or("Desk does not own this output.")?;
    let name_only = version(&backup, id)? == NAME_ONLY;
    release_name(tx, id, &backup)?;
    if !name_only { restore_effects(tx, id, &backup)?; }
    drop(backup);
    tx.delete(&record)
}

fn restore_effects(tx: &Transaction, id: &str, backup: &RegKey) -> Result<(), String> {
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
    Ok(())
}

//! Only the processor and its audio dependencies belong to a shared installation.
//! Never replace its editor, CRT, configuration, or original uninstaller.
use super::engine::{checked_dir, Change, DLL, RUNTIME};
use std::fs;
use std::io::{ErrorKind, Read, Write};
use std::os::windows::fs::MetadataExt;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

fn regular(path: &Path) -> Result<bool, String> {
    match fs::symlink_metadata(path) {
        Ok(m) if m.is_file() && m.file_attributes() & 0x400 == 0 => Ok(true),
        Ok(_) => Err(format!("Expected a regular file: {}", path.display())),
        Err(e) if e.kind() == ErrorKind::NotFound => Ok(false),
        Err(e) => Err(format!("Inspect {}: {e}", path.display())),
    }
}

fn matches(path: &Path, bytes: &[u8]) -> Result<bool, String> {
    if !regular(path)? { return Ok(false); }
    let mut file = fs::File::open(path).map_err(|e| format!("Read {}: {e}", path.display()))?;
    if file.metadata().map_err(|e| e.to_string())?.len() != bytes.len() as u64 { return Ok(false); }
    let mut buf = [0; 65536];
    for chunk in bytes.chunks(buf.len()) {
        let block = &mut buf[..chunk.len()];
        file.read_exact(block).map_err(|e| format!("Read {}: {e}", path.display()))?;
        if block != chunk { return Ok(false); }
    }
    Ok(true)
}

pub(super) fn inspect(dir: &Path, desk: bool) -> Result<Change, String> {
    checked_dir(dir)?;
    for &(name, bytes) in RUNTIME {
        let path = dir.join(name);
        if matches(&path, bytes)? { continue; }
        if name == DLL && !desk && regular(&path)? && !dir.join("LyraEqualizerAPO.version").is_file() {
            let dll = fs::read(&path).map_err(|e| format!("Read {}: {e}", path.display()))?;
            let tag = b"L\0y\0r\0a\0E\0Q\0R\0o\0o\0m\0";
            if !dll.windows(tag.len()).any(|s| s == tag) { return Ok(Change::Upgrade); }
        }
        return Ok(Change::Update);
    }
    Ok(Change::Keep)
}

fn copy_tree(source: &Path, dest: &Path) -> std::io::Result<()> {
    for entry in fs::read_dir(source)? {
        let entry = entry?;
        let path = entry.path();
        let meta = fs::symlink_metadata(&path)?;
        if meta.file_attributes() & 0x400 != 0 { continue; }
        let target = dest.join(entry.file_name());
        if meta.is_dir() {
            fs::create_dir(&target)?;
            copy_tree(&path, &target)?;
        } else if meta.is_file() {
            fs::copy(&path, &target)?;
        }
    }
    Ok(())
}

pub(super) fn backup(dir: &Path) -> Result<PathBuf, String> {
    let name = dir.file_name().ok_or("Cannot back up a volume root.")?.to_string_lossy();
    let stamp = SystemTime::now().duration_since(UNIX_EPOCH).map_err(|e| e.to_string())?.as_millis();
    let dest = dir.with_file_name(format!("{name}-legacy-backup-{stamp}"));
    fs::create_dir(&dest).map_err(|e| format!("Create {}: {e}", dest.display()))?;
    if let Err(e) = copy_tree(dir, &dest) {
        let _ = fs::remove_dir_all(&dest);
        return Err(format!("Back up {}: {e}", dir.display()));
    }
    Ok(dest)
}

// Stage beside the destination, then switch files while audio is stopped.
// A failed move, registration or registry commit restores every prior file.
pub(super) fn publish(dir: &Path, restore: Option<&Path>, commit: impl FnOnce() -> Result<(), String>) -> Result<(), String> {
    checked_dir(dir)?;
    if let Some(original) = restore {
        checked_dir(original)?;
        if !regular(&original.join(DLL))? { return Err("The original Equalizer APO backup is incomplete.".into()); }
    }
    let stage = dir.join(format!("LyraAudio-{}.tmp", std::process::id()));
    fs::create_dir(&stage).map_err(|e| format!("Create {}: {e}", stage.display()))?;
    let mut moves = Vec::new();
    let result = (|| {
        let mut pending = Vec::new();
        for &(name, bundled) in RUNTIME {
            let path = dir.join(name);
            let saved;
            let bytes = if let Some(original) = restore {
                let file = original.join(name);
                if regular(&file)? {
                    saved = fs::read(&file).map_err(|e| format!("Read {}: {e}", file.display()))?;
                    Some(saved.as_slice())
                } else { None }
            } else { Some(bundled) };
            let present = regular(&path)?;
            if let Some(data) = bytes {
                if present && matches(&path, data)? { continue; }
                let file = stage.join(name);
                fs::File::create_new(&file).and_then(|mut out| out.write_all(data).and_then(|()| out.sync_all()))
                    .map_err(|e| format!("Stage {}: {e}", file.display()))?;
            } else if !present { continue; }
            pending.push((name, present, bytes.is_some()));
        }
        let mut rename = |from: PathBuf, to: PathBuf| -> Result<(), String> {
            fs::rename(&from, &to).map_err(|e| format!("Move {} to {}: {e}", from.display(), to.display()))?;
            moves.push((from, to));
            Ok(())
        };
        for (name, present, replace) in pending {
            if present { rename(dir.join(name), stage.join(format!("{name}.old")))?; }
            if replace { rename(stage.join(name), dir.join(name))?; }
        }
        if restore.is_none() && inspect(dir, true)? != Change::Keep {
            return Err(format!("Equalizer APO verification failed in {}", dir.display()));
        }
        commit()
    })();
    if let Err(error) = &result {
        for (from, to) in moves.into_iter().rev() {
            if let Err(e) = fs::rename(&to, &from) {
                return Err(format!("{error}\nRestore {} from {}: {e}\nRecovery folder: {}", from.display(), to.display(), stage.display()));
            }
        }
    }
    let _ = fs::remove_dir_all(stage);
    result
}

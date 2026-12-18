use std::env;
use std::path::PathBuf;
use std::process::Command;

fn find_rc(target_arch: &str) -> Option<PathBuf> {
    if let Ok(rc) = env::var("RC") {
        let path = PathBuf::from(rc);
        if path.is_file() {
            return Some(path);
        }
    }
    let arch_dir = match target_arch {
        "x86_64" => "x64",
        "aarch64" => "arm64",
        "x86" => "x86",
        _ => "x64",
    };
    for variable in ["WindowsSdkVerBinPath", "WindowsSdkDir"] {
        if let Ok(root) = env::var(variable) {
            let root_path = PathBuf::from(root);
            for candidate in [
                root_path.join(arch_dir).join("rc.exe"),
                root_path.join("bin").join(arch_dir).join("rc.exe"),
            ] {
                if candidate.is_file() {
                    return Some(candidate);
                }
            }
        }
    }
    let kits_root = PathBuf::from(
        env::var("ProgramFiles(x86)").unwrap_or_else(|_| "C:\\Program Files (x86)".to_string()),
    )
    .join("Windows Kits")
    .join("10")
    .join("bin");
    let mut candidates: Vec<PathBuf> = Vec::new();
    if let Ok(entries) = std::fs::read_dir(&kits_root) {
        for entry in entries.flatten() {
            let candidate = entry.path().join(arch_dir).join("rc.exe");
            if candidate.is_file() {
                candidates.push(candidate);
            }
        }
    }
    candidates.sort();
    candidates.pop()
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=../assets/lyra-eq.ico");
    if env::var("CARGO_CFG_TARGET_OS").as_deref() != Ok("windows") {
        return;
    }
    let manifest = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("manifest dir"));

    let argus_root = env::var_os("ARGUS_ROOT")
        .filter(|value| !value.is_empty())
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from(r"C:\Users\ReaP\source\repos\Argus"));
    let argus_lib_dir = argus_root.join("x64").join("Release");
    let argus_lib = argus_lib_dir.join("Argus.lib");
    if !argus_lib.is_file() {
        panic!(
            "Argus.lib not found at {}; build the Argus project or set ARGUS_ROOT",
            argus_lib.display()
        );
    }
    println!("cargo:rerun-if-env-changed=ARGUS_ROOT");
    println!("cargo:rerun-if-changed={}", argus_lib.display());
    println!("cargo:rustc-link-search=native={}", argus_lib_dir.display());
    println!("cargo:rustc-link-lib=static=Argus");
    for library in ["mfplat", "mfreadwrite", "mfuuid", "mf", "ole32", "windowscodecs"] {
        println!("cargo:rustc-link-lib=dylib={library}");
    }
    let argus_models = argus_root.join("Models");
    println!("cargo:rustc-env=LYRA_ARGUS_DEFAULT_MODELS={}", argus_models.display());

    let bundled_models = manifest.join("Models");
    for name in ["argus_face_detector.agn", "argus_face_mesh.agn"] {
        let model = bundled_models.join(name);
        println!("cargo:rerun-if-changed={}", model.display());
    }
    if let Ok(out_dir) = env::var("OUT_DIR") {
        let out_path = PathBuf::from(out_dir);
        let profile_dir = out_path.ancestors().find(|ancestor| {
            matches!(
                ancestor.file_name().and_then(|name| name.to_str()),
                Some("debug") | Some("release")
            )
        });
        if let Some(profile_dir) = profile_dir {
            let target_models = profile_dir.join("Models");
            if bundled_models.is_dir() {
                if let Err(error) = std::fs::create_dir_all(&target_models) {
                    println!("cargo:warning=could not create {}: {}", target_models.display(), error);
                } else {
                    for name in ["argus_face_detector.agn", "argus_face_mesh.agn"] {
                        let source = bundled_models.join(name);
                        let destination = target_models.join(name);
                        if source.is_file() {
                            if let Err(error) = std::fs::copy(&source, &destination) {
                                println!(
                                    "cargo:warning=could not copy {} to {}: {}",
                                    source.display(),
                                    destination.display(),
                                    error
                                );
                            }
                        }
                    }
                }
            }
        }
    }

    let icon = manifest
        .join("..")
        .join("assets")
        .join("lyra-eq.ico");
    if !icon.is_file() {
        panic!("application icon missing: {}", icon.display());
    }
    let target_arch = env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_default();
    let rc_exe = find_rc(&target_arch).expect("rc.exe not found (install the Windows SDK)");
    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("out dir"));
    let rc_path = out_dir.join("lyra_icon.rc");
    let res_path = out_dir.join("lyra_icon.res");
    let icon_escaped = icon.to_string_lossy().replace('\\', "\\\\");
    std::fs::write(&rc_path, format!("1 ICON \"{}\"\n", icon_escaped))
        .expect("write icon resource script");
    let status = Command::new(&rc_exe)
        .arg("/nologo")
        .arg("/fo")
        .arg(&res_path)
        .arg(&rc_path)
        .status()
        .expect("run rc.exe");
    if !status.success() {
        panic!("rc.exe failed while compiling {}", icon.display());
    }
    println!("cargo:rustc-link-arg={}", res_path.display());
}

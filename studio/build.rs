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
    println!("cargo:rerun-if-env-changed=ARGUS_ROOT");
    println!("cargo:rustc-link-search=native={}", argus_lib_dir.display());
    println!("cargo:rustc-link-lib=static=Argus");
    for library in ["mfplat", "mfreadwrite", "mfuuid", "mf", "ole32", "windowscodecs"] {
        println!("cargo:rustc-link-lib=dylib={library}");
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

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
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").expect("manifest dir"));
    let icon = manifest_dir
        .join("..")
        .join("assets")
        .join("lyra-eq.ico");
    if !icon.is_file() {
        panic!("application icon missing: {}", icon.display());
    }
    let target_arch = env::var("CARGO_CFG_TARGET_ARCH").unwrap_or_default();
    let rc_exe = find_rc(&target_arch).expect("rc.exe not found (install the Windows SDK)");
    let out_dir = PathBuf::from(env::var("OUT_DIR").expect("out dir"));
    let rc_path = out_dir.join("lyra_setup.rc");
    let res_path = out_dir.join("lyra_setup.res");
    let icon_escaped = icon.to_string_lossy().replace('\\', "\\\\");
    let mut rc_script = format!("1 ICON \"{}\"\n", icon_escaped);
    if env::var("PROFILE").as_deref() == Ok("release") {
        let package_version = env::var("CARGO_PKG_VERSION").unwrap_or_else(|_| "0.0.0".to_string());
        let numeric_version = package_version
            .split(['-', '+'])
            .next()
            .unwrap_or("0.0.0");
        let manifest_xml = format!(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n\
             <assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n\
               <assemblyIdentity type=\"win32\" name=\"LyraEQ.Setup\" version=\"{}.0\" processorArchitecture=\"*\"/>\n\
               <description>Lyra EQ Setup</description>\n\
               <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\">\n\
                 <security>\n\
                   <requestedPrivileges>\n\
                     <requestedExecutionLevel level=\"requireAdministrator\" uiAccess=\"false\"/>\n\
                   </requestedPrivileges>\n\
                 </security>\n\
               </trustInfo>\n\
               <compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\">\n\
                 <application>\n\
                   <supportedOS Id=\"{{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}}\"/>\n\
                 </application>\n\
               </compatibility>\n\
             </assembly>\n",
            numeric_version
        );
        let manifest_path = out_dir.join("lyra-eq-setup.manifest");
        std::fs::write(&manifest_path, manifest_xml).expect("write setup manifest");
        let manifest_escaped = manifest_path.to_string_lossy().replace('\\', "\\\\");
        rc_script.push_str(&format!("1 24 \"{}\"\n", manifest_escaped));
    }
    std::fs::write(&rc_path, rc_script).expect("write resource script");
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

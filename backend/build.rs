use std::env;
use std::path::PathBuf;

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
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

    let bundled_models = manifest.join("..").join("studio").join("Models");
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
}

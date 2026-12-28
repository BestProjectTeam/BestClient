use std::collections::HashSet;
use std::env;
use std::ffi::OsStr;
use std::path::Path;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    println!("cargo:rerun-if-env-changed=DDNET_TEST_LIBRARIES");
    println!("cargo:rerun-if-env-changed=DDNET_TEST_NO_LINK");
    println!("cargo:rerun-if-env-changed=RA_RUSTC_WRAPPER");
    if env::var_os("DDNET_TEST_NO_LINK").is_some() || env::var_os("RA_RUSTC_WRAPPER").is_some() {
        return Ok(());
    }
    if env::var_os("CARGO_FEATURE_LINK_TEST_LIBRARIES").is_some() {
        let libraries = env::var("DDNET_TEST_LIBRARIES")
            .map_err(|err| format!("DDNET_TEST_LIBRARIES is required: {err}"))?;
        let mut seen_library_dirs = HashSet::new();
        for library in libraries.split(';') {
            let library = Path::new(library);
            let extension = library.extension().and_then(OsStr::to_str);
            let kind = match extension {
                Some("framework") => "framework=",
                Some("so") => "dylib=",
                Some("a") => "static:-whole-archive=",
                _ => "",
            };
            let dir_kind = match extension {
                Some("framework") => "framework=",
                _ => "",
            };
            if let Some(parent) = library.parent() {
                if parent != Path::new("") {
                    let parent = parent.to_str().ok_or("library directory is not UTF-8")?;
                    if !seen_library_dirs.contains(&(dir_kind, parent)) {
                        println!("cargo:rustc-link-search={dir_kind}{parent}");
                        seen_library_dirs.insert((dir_kind, parent));
                    }
                }
            }
            let mut name = library
                .file_stem()
                .and_then(OsStr::to_str)
                .ok_or("missing or non-UTF-8 library name")?;
            if name.starts_with("lib") {
                name = &name[3..];
            }
            println!("cargo:rustc-link-lib={kind}{name}");
        }
    }
    Ok(())
}

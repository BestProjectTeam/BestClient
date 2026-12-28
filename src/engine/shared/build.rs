use std::env;
use std::fs;
use std::path::PathBuf;
use std::process::Command;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let mut out = PathBuf::from(env::var_os("OUT_DIR").ok_or("OUT_DIR is required")?);
    out.push("rustc-version");
    let rustc = env::var_os("RUSTC").ok_or("RUSTC is required")?;
    let rustc_output = Command::new(rustc).arg("--version").output()?;
    if !rustc_output.status.success() {
        return Err(format!("rustc --version: exit status {}", rustc_output.status).into());
    }
    let rustc_version = rustc_output
        .stdout
        .strip_suffix(b"\n")
        .ok_or("rustc version output must end with newline")?;
    if rustc_version.contains(&b'\n') {
        return Err("rustc version output contains multiple lines".into());
    }
    fs::write(&out, rustc_version)?;
    Ok(())
}

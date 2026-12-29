use std::path::{Path, PathBuf};
use std::process::Command;

fn find_rc_exe() -> Option<PathBuf> {
    if let Ok(output) = Command::new("where.exe").arg("rc.exe").output() {
        if output.status.success() {
            if let Some(line) = String::from_utf8_lossy(&output.stdout).lines().next() {
                let path = PathBuf::from(line.trim());
                if path.exists() {
                    return Some(path);
                }
            }
        }
    }
    let kits_root = Path::new("C:/Program Files (x86)/Windows Kits/10/bin");
    let mut versions: Vec<PathBuf> = std::fs::read_dir(kits_root)
        .ok()?
        .flatten()
        .map(|entry| entry.path().join("x64/rc.exe"))
        .filter(|path| path.exists())
        .collect();
    versions.sort();
    versions.pop()
}

fn main() {
    println!("cargo:rerun-if-changed=build.rs");
    println!("cargo:rerun-if-changed=assets/branding/LumenWall.ico");
    println!("cargo:rerun-if-changed=assets/branding/lumenwall-logo-dark.png");

    let Some(rc_exe) = find_rc_exe() else {
        println!("cargo:warning=rc.exe was not found; LumenWall.exe will be built without embedded icon or version resources.");
        return;
    };

    let manifest_dir = PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap());
    let out_dir = PathBuf::from(std::env::var("OUT_DIR").unwrap());
    let version = std::env::var("CARGO_PKG_VERSION").unwrap();
    let parts: Vec<&str> = version.split('.').collect();
    let major = parts.first().copied().unwrap_or("0");
    let minor = parts.get(1).copied().unwrap_or("0");
    let patch = parts.get(2).copied().unwrap_or("0");

    let rc_path = |relative: &str| -> String {
        manifest_dir
            .join(relative)
            .to_string_lossy()
            .replace('\\', "/")
    };
    let icon = rc_path("assets/branding/LumenWall.ico");
    let logo = rc_path("assets/branding/lumenwall-logo-dark.png");

    let script = format!(
        r#"101 ICON "{icon}"
201 RCDATA "{logo}"

1 VERSIONINFO
FILEVERSION {major},{minor},{patch},0
PRODUCTVERSION {major},{minor},{patch},0
FILEFLAGSMASK 0x3fL
FILEFLAGS 0x0L
FILEOS 0x40004L
FILETYPE 0x1L
FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "Amesguine Abderrahmane"
            VALUE "FileDescription", "LumenWall - Lightweight GPU-Accelerated Desktop Wallpapers"
            VALUE "FileVersion", "{version}.0"
            VALUE "InternalName", "LumenWall.exe"
            VALUE "LegalCopyright", "Copyright (c) 2026 Amesguine Abderrahmane (MIT License)"
            VALUE "OriginalFilename", "LumenWall.exe"
            VALUE "ProductName", "LumenWall"
            VALUE "ProductVersion", "{version}"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x0409, 1200
    END
END
"#
    );

    let rc_file = out_dir.join("LumenWall.res.rc");
    let res_file = out_dir.join("LumenWall.res");
    if std::fs::write(&rc_file, script).is_err() {
        println!("cargo:warning=Could not write generated resource script; continuing without embedded resources.");
        return;
    }
    let status = Command::new(&rc_exe)
        .arg("/nologo")
        .arg("/fo")
        .arg(&res_file)
        .arg(&rc_file)
        .status();
    match status {
        Ok(status) if status.success() && res_file.exists() => {
            println!("cargo:rustc-link-arg-bins={}", res_file.display());
        }
        _ => {
            println!("cargo:warning=rc.exe failed to compile LumenWall resources; continuing without embedded resources.");
        }
    }
}

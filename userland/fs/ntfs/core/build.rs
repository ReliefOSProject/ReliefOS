// SPDX-License-Identifier: MIT
use std::{env, fs, path::Path};

/// Track all Rust inputs in the pinned core and its C ABI module.
fn track_sources(directory: &Path) {
    for entry in fs::read_dir(directory).expect("read SlateNTFS inputs") {
        let path = entry.expect("SlateNTFS directory entry").path();
        if path.is_dir() {
            track_sources(&path);
        } else if path.extension().is_some_and(|extension| extension == "rs") {
            println!("cargo:rerun-if-changed={}", path.display());
        }
    }
}

/// Import the locked upstream adapter through Cargo's generated output directory.
fn main() {
    println!("cargo:rerun-if-env-changed=SLATE_NTFS_SOURCE");
    let root = fs::canonicalize(env::var_os("SLATE_NTFS_SOURCE").expect("SLATE_NTFS_SOURCE is required"))
        .expect("canonical SlateNTFS source directory");
    track_sources(&root.join("src"));
    track_sources(&root.join("kernel"));
    let module = format!("#[path = {:?}]\nmod parser;\n", root.join("kernel/ntfs_parser.rs"));
    let output = env::var_os("OUT_DIR").expect("Cargo output directory");
    fs::write(Path::new(&output).join("parser.rs"), module).expect("write generated module path");
}

// SPDX-License-Identifier: GPL-3.0-only
use std::env;
use std::fmt::Write;
use std::fs;
use std::path::PathBuf;

fn main() {
    for file in ["arm64.hpp", "darwin.hpp", "src/ffi.cpp"] {
        println!("cargo:rerun-if-changed={file}");
    }
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .file("src/ffi.cpp")
        .compile("wsapple_darwin_abi");
    println!("cargo:rerun-if-changed=arm64.def");
    let mut rust = String::new();
    for (index, line) in include_str!("arm64.def").lines().enumerate() {
        let line = line.trim();
        if line.is_empty() || line.starts_with("//") {
            continue;
        }
        let bad_record = || panic!("arm64.def:{}: invalid ABI declaration", index + 1);
        let fields = line
            .strip_prefix("WSAPPLE_ABI(")
            .and_then(|s| s.strip_suffix(')'))
            .unwrap_or_else(bad_record);
        let mut fields = fields.splitn(3, ',').map(str::trim);
        let ty = fields.next().unwrap_or_else(bad_record);
        let name = fields.next().unwrap_or_else(bad_record);
        let value = fields.next().unwrap_or_else(bad_record);
        writeln!(rust, "pub const {name}: {ty} = {value};").unwrap();
    }
    let out = PathBuf::from(env::var_os("OUT_DIR").unwrap());
    fs::write(out.join("arm64.rs"), rust).unwrap();
}

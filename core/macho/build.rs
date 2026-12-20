fn main() {
    println!("cargo:rerun-if-changed=slice.hpp");
    println!("cargo:rerun-if-changed=load.hpp");
    println!("cargo:rerun-if-changed=src/ffi.cpp");
    cc::Build::new()
        .cpp(true)
        .std("c++17")
        .file("src/ffi.cpp")
        .compile("wsapple_macho");
}

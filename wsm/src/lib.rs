//! WSM's execution boundary: Phase 0 Interpreter & Baseline JIT alongside Phase 2
//! unified 16 KiB virtual memory, `x86sim/dynarmic` backend, and real Mach-O / `dyld` runtime.
pub mod commpage;
mod darwin;
#[cfg(all(windows, target_arch = "x86_64"))]
#[path = "../../engines/dynarmic/mod.rs"]
pub mod dynarmic;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod ipc;
pub mod loader;
#[path = "../../engines/reference/mod.rs"]
mod reference;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod runtime;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod session;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod shared;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod surface;
pub mod vfs;
pub mod vm;

pub use darwin::Darwin;
pub use reference::{Cpu, Engine, Machine, Memory};

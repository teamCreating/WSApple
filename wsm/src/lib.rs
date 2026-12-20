//! WSM's execution boundary: Phase 0 Interpreter & Baseline JIT alongside Phase 2
//! unified 16 KiB virtual memory, `x86sim/dynarmic` backend, and real Mach-O / `dyld` runtime.
pub use wsapple_ipc::{commpage, vm};
mod darwin;
#[cfg(all(windows, target_arch = "x86_64"))]
#[path = "../../engines/dynarmic/mod.rs"]
pub mod dynarmic;
#[cfg(all(windows, target_arch = "x86_64"))]
pub use wsapple_ipc::{ipc, session, shared, surface};
pub mod loader;
#[path = "../../engines/reference/mod.rs"]
mod reference;
#[cfg(all(windows, target_arch = "x86_64"))]
pub mod runtime;
pub mod vfs;

pub use darwin::Darwin;
pub use reference::{Cpu, Engine, Machine, Memory};

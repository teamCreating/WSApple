// SPDX-License-Identifier: GPL-3.0-only
//! Darwin transport and its per-worker VM. No CPU backend or firmware dependency.
pub mod commpage;
#[cfg(all(windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
pub mod ipc;
#[cfg(all(windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
pub mod private;
#[cfg(all(windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
pub mod session;
#[cfg(all(windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
pub mod shared;
#[cfg(all(windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
pub mod surface;
pub mod vm;

#[cfg(all(test, windows, any(target_arch = "x86_64", target_arch = "aarch64")))]
mod test_support {
    use crate::vm::{GUEST_PAGE_SIZE, VmSpace};
    pub const BUF: u64 = 0x2_0010_0000;
    pub fn staging() -> Result<VmSpace, String> {
        let mut vm = VmSpace::new();
        vm.map_anon_fixed(BUF, 5 * GUEST_PAGE_SIZE, 3, 3)?;
        Ok(vm)
    }
}

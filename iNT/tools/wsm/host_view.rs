// SPDX-License-Identifier: GPL-3.0-only
// Included in the probe's copy of vm.rs. DevicePage already implements
// raw (non-slice) access, page-table updates and alias-safe shared writes.
impl VmSpace {
    /// # Safety
    /// The iNT Process owns this view and must keep its address, Windows
    /// protections and backing stable until the last alias has been unmapped.
    pub unsafe fn map_host_view(&mut self, base: u64, length: u64, prot: u32, view: *mut u8) -> bool {
        use windows_sys::Win32::System::Memory::{
            MEMORY_BASIC_INFORMATION, MEM_COMMIT, PAGE_READONLY, PAGE_READWRITE, VirtualQuery,
        };
        if view.is_null()
            || length == 0
            || (base | length) & GUEST_PAGE_MASK != 0
            || base < GUEST_VA_MIN
            || base.checked_add(length).is_none_or(|end| end > GUEST_VA_MAX)
        {
            return false;
        }
        let mut info = MEMORY_BASIC_INFORMATION::default();
        let n = unsafe { VirtualQuery(view.cast(), &mut info, std::mem::size_of_val(&info)) };
        let offset = view.addr().wrapping_sub(info.BaseAddress.addr());
        if n == 0 || info.State != MEM_COMMIT || length as usize > info.RegionSize.saturating_sub(offset) {
            return false;
        }
        let max_prot = match info.Protect {
            PAGE_READONLY => PROT_READ,
            PAGE_READWRITE => PROT_READ | PROT_WRITE,
            _ => return false,
        };
        if prot & !max_prot != 0 {
            return false;
        }
        self.remove_guards(base, base + length);
        // This marker has no destructor. The C++ owner unmaps the view.
        let owner = Arc::new(());
        for off in (0..length).step_by(GUEST_PAGE_SIZE as usize) {
            let vpn = (base + off) >> GUEST_PAGE_SHIFT;
            let entry = PageEntry {
                prot,
                max_prot,
                cow: false,
                backing: PageBacking::Device(DevicePage {
                    ptr: unsafe { std::ptr::NonNull::new_unchecked(view.add(off as usize)) },
                    _owner: owner.clone(),
                }),
            };
            let ptr = entry.fast_rw_ptr();
            self.pages.insert(vpn, entry);
            self.update_page_table_entry(vpn, ptr);
        }
        self.pending_icache_invalidations.push((base, length));
        true
    }

    // The loader may fix up a read-only image. It must never force a write
    // through a borrowed, read-only Windows mapping, even across a page edge.
    pub fn host_copyout(&mut self, addr: u64, src: &[u8]) -> bool {
        if src.is_empty() {
            return true;
        }
        let Some(last) = addr.checked_add(src.len() as u64 - 1) else {
            return false;
        };
        for vpn in (addr >> GUEST_PAGE_SHIFT)..=(last >> GUEST_PAGE_SHIFT) {
            let Some(page) = self.pages.get(&vpn) else { return false };
            if matches!(page.backing, PageBacking::Device(_)) && page.prot & PROT_WRITE == 0 {
                return false;
            }
        }
        self.write_bytes_force(addr, src)
    }
}

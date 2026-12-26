use wsapple_abi::*;

#[test]
fn guest_pages_and_address_reservations() {
    assert_eq!(GUEST_PAGE_SHIFT, 14);
    assert_eq!(GUEST_PAGE_SIZE, 16 * 1024);
    assert_eq!(GUEST_VA_MIN, 1 << 32);
    assert_eq!(SHARED_REGION_BASE_ARM64, 0x1_8000_0000);
    assert_eq!(COMMPAGE_WINDOW_START, 0xf_c000_0000);
    assert_eq!(COMMPAGE_WINDOW_END, 0x10_0000_0000);
    assert_eq!(COMMPAGE_RW_BASE + GUEST_PAGE_SIZE, COMMPAGE_WINDOW_END);
    assert_eq!(COMMPAGE_RO_BASE + 2 * GUEST_PAGE_SIZE, COMMPAGE_RW_BASE);
}

#[test]
fn commpage_v3_layout() {
    assert_eq!(COMMPAGE_VERSION, 3);
    assert_eq!(COMMPAGE_VERSION_OFFSET, 0x1e);
    assert_eq!(COMMPAGE_USER_SHIFT_32_OFFSET, 0x24);
    assert_eq!(COMMPAGE_USER_SHIFT_64_OFFSET, 0x25);
    assert_eq!(COMMPAGE_CACHE_LINE_OFFSET, 0x26);
    assert_eq!(COMMPAGE_CACHE_LINE_SIZE, 64);
    assert_eq!(COMMPAGE_KERNEL_SHIFT_OFFSET, 0x37);
    assert_eq!(COMMPAGE_BOOT_TIME_OFFSET, 0xa0);
}

#[test]
fn mach_ticks_convert_to_nanoseconds_without_drift() {
    assert_eq!(APPLE_TIMEBASE_HZ, 24_000_000);
    assert_eq!((MACH_TIMEBASE_NUMER, MACH_TIMEBASE_DENOM), (125, 3));
    assert_eq!(
        APPLE_TIMEBASE_HZ * u64::from(MACH_TIMEBASE_NUMER),
        1_000_000_000 * u64::from(MACH_TIMEBASE_DENOM)
    );
}

#[test]
fn classify_darwin_svc_by_w16() {
    assert_eq!(DARWIN_SVC, 0x80);
    for (number, expected) in [
        (0, TRAP_BSD),
        (4, TRAP_BSD),
        (-28, TRAP_MACH),
        (-3, TRAP_TIME),
        (-4, TRAP_TIME),
        (i32::MIN, TRAP_MACHINE),
    ] {
        assert_eq!(trap_class(number as u32), expected);
    }
}

#[test]
fn page_bounds_and_cache_protections() {
    let page = GUEST_PAGE_SIZE;
    let base = SHARED_REGION_BASE_ARM64;
    let end = base + 2 * page;
    let rw = PROT_READ | PROT_WRITE;
    assert!(valid_pages(base + page, page, end, rw, rw));
    assert!(!valid_pages(base, 0, end, PROT_READ, rw));
    assert!(!valid_pages(base + 1, page, end, PROT_READ, rw));
    assert!(!valid_pages(base, page - 1, end, PROT_READ, rw));
    assert!(!valid_pages(base, page, end, rw, PROT_READ));
    assert!(!valid_pages(base, page, end, PROT_READ, 8));
    assert!(!valid_pages(u64::MAX - page + 1, page, u64::MAX, rw, rw));
    let mapped =
        |off, prot| valid_cache_mapping(base, page, off, 2 * page, base..end, prot, PROT_ALL);
    assert!(mapped(page, PROT_READ | PROT_EXEC));
    assert!(!mapped(page, PROT_WRITE | PROT_EXEC));
    assert!(!mapped(page + 1, PROT_READ));
    assert!(!mapped(u64::MAX - page + 1, PROT_READ));
    assert!(valid_suffix(".01.data"));
    assert!(valid_suffix(".a"));
    assert!(valid_suffix(".123456789012345678901234567890"));
    assert!(!valid_suffix(".1234567890123456789012345678901"));
    for invalid in ["", ".", "..", "../bin", ".01.", ".a\0b", ".a:b"] {
        assert!(!valid_suffix(invalid));
    }
}

use wsapple_macho::{LC_MAIN, Preference::*, parse};

fn word(data: &mut [u8], at: usize, value: u32) {
    data[at..at + 4].copy_from_slice(&value.to_le_bytes());
}

fn quad(data: &mut [u8], at: usize, value: u64) {
    data[at..at + 8].copy_from_slice(&value.to_le_bytes());
}

// Deliberately place LC_MAIN before its segment. Its entry is in a different
// segment whose VM and file offsets differ.
fn image() -> Vec<u8> {
    let mut data = vec![0; 512];
    word(&mut data, 0, 0xfeed_facf);
    word(&mut data, 4, 0x0100_000c);
    word(&mut data, 8, 0x8000_0002);
    word(&mut data, 12, 2);
    word(&mut data, 16, 5);
    word(&mut data, 20, 24 + 72 + 72 + 24 + 32);
    word(&mut data, 32, LC_MAIN);
    word(&mut data, 36, 24);
    quad(&mut data, 40, 260);
    for (offset, name, vm, file, prot) in [
        (56, b"__TEXT", 0x1_0000_0000, 0, 1),
        (128, b"__CODE", 0x1_0000_4000, 256, 5),
    ] {
        let seg = &mut data[offset..offset + 72];
        word(seg, 0, 0x19);
        word(seg, 4, 72);
        seg[8..14].copy_from_slice(name);
        quad(seg, 24, vm);
        quad(seg, 32, 16384);
        quad(seg, 40, file);
        quad(seg, 48, 256);
        word(seg, 56, prot);
        word(seg, 60, prot);
    }
    word(&mut data, 200, 0x1b);
    word(&mut data, 204, 24);
    data[208..224].fill(0xab);
    word(&mut data, 224, 0xe);
    word(&mut data, 228, 32);
    word(&mut data, 232, 12);
    data[236..249].copy_from_slice(b"/usr/lib/dyld");
    data
}

#[test]
fn shared_parser_decodes_commands_and_translates_file_offsets() {
    let data = image();
    let parsed = parse(&data, Arm64).unwrap();
    assert_eq!(parsed.cpusubtype, 0x8000_0002);
    assert_eq!(parsed.filetype, 2);
    assert_eq!(parsed.main_entryoff, Some(260));
    assert_eq!(parsed.entry_vmaddr, Some(0x1_0000_4004));
    assert_eq!(parsed.uuid, Some([0xab; 16]));
    assert_eq!(parsed.dylinker.as_deref(), Some("/usr/lib/dyld"));
    assert_eq!(parsed.segments.len(), 2);
    assert_eq!(parsed.segments[1].name, "__CODE");
    assert_eq!(parsed.segments[1].initprot, 5);
}

#[test]
fn malformed_commands_are_rejected_before_vm_mapping() {
    let mut foreign = image();
    word(&mut foreign, 4, 0x0100_0007);
    assert_eq!(
        parse(&foreign, Arm64e).unwrap_err(),
        "expected ARM64 Mach-O, got CPU type 0x1000007"
    );
    for (at, bad) in [
        (8, 3),          // unsupported ARM64 subtype
        (16, 4),         // ncmds too small
        (20, u32::MAX),  // table exceeds file
        (36, 23),        // misaligned command
        (56 + 64, 1),    // missing section table
        (128 + 48, 257), // segment extends beyond the slice
        (128 + 60, 7),   // protection exceeds maximum
        (200, LC_MAIN),  // conflicting entry commands
        (232, 32),       // path starts outside the command
    ] {
        let mut data = image();
        word(&mut data, at, bad);
        assert!(
            parse(&data, Arm64e).is_err(),
            "accepted malformed field {at}"
        );
    }
    let mut data = image();
    data[249..256].fill(b'x');
    assert!(parse(&data, Arm64e).is_err());
    for at in [128 + 24, 128 + 40] {
        let mut data = image();
        quad(&mut data, at, u64::MAX - 32);
        assert!(parse(&data, Arm64e).is_err());
    }
}

#[test]
fn entry_needs_a_complete_instruction_in_executable_file_bytes() {
    for offset in [0, 252, 257, 510, 512, u64::MAX] {
        let mut data = image();
        quad(&mut data, 40, offset);
        assert!(parse(&data, Arm64).is_err(), "accepted entry {offset}");
    }
}

#[test]
fn segment_bounds_use_the_selected_slice_and_not_the_full_fat_file() {
    let mut data = vec![0u8; 32];
    for (i, word) in [0xcafe_babeu32, 1, 0x0100_000c, 2, 32, 511, 5]
        .into_iter()
        .enumerate()
    {
        data[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
    data.extend(image());
    assert!(parse(&data, Arm64e).is_err());
    data[20..24].copy_from_slice(&512u32.to_be_bytes());
    assert_eq!(parse(&data, Arm64e).unwrap().slice_offset, 32);
}

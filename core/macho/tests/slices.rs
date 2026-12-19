use wsapple_macho::{Preference::*, select_slice};

const ARM64: u32 = 0x0100_000c;
const ARM64E: u32 = 0x8000_0002; // Capability bits are not part of the CPU subtype.
const FIRST: usize = 128;
const SIZE: usize = 32;

fn thin(subtype: u32) -> [u8; SIZE] {
    let mut header = [0; SIZE];
    header[..4].copy_from_slice(&0xfeed_facfu32.to_le_bytes());
    header[4..8].copy_from_slice(&ARM64.to_le_bytes());
    header[8..12].copy_from_slice(&subtype.to_le_bytes());
    header
}

fn universal(fat64: bool, subtypes: &[u32]) -> Vec<u8> {
    let mut file = vec![0; FIRST + SIZE * subtypes.len()];
    let magic: u32 = if fat64 { 0xcafe_babf } else { 0xcafe_babe };
    file[..4].copy_from_slice(&magic.to_be_bytes());
    file[4..8].copy_from_slice(&(subtypes.len() as u32).to_be_bytes());
    for (i, &subtype) in subtypes.iter().enumerate() {
        let row = 8 + i * if fat64 { 32 } else { 20 };
        let offset = FIRST + i * SIZE;
        file[row..row + 4].copy_from_slice(&ARM64.to_be_bytes());
        file[row + 4..row + 8].copy_from_slice(&subtype.to_be_bytes());
        if fat64 {
            file[row + 8..row + 16].copy_from_slice(&(offset as u64).to_be_bytes());
            file[row + 16..row + 24].copy_from_slice(&(SIZE as u64).to_be_bytes());
        } else {
            file[row + 8..row + 12].copy_from_slice(&(offset as u32).to_be_bytes());
            file[row + 12..row + 16].copy_from_slice(&(SIZE as u32).to_be_bytes());
        }
        file[offset..offset + SIZE].copy_from_slice(&thin(subtype));
    }
    file
}

#[test]
fn thin_images_need_a_whole_header() {
    let data = thin(0);
    assert_eq!(select_slice(&data, Arm64e), Ok((0, SIZE)));
    for end in 0..SIZE {
        assert!(select_slice(&data[..end], Arm64).is_err());
    }
}

#[test]
fn both_formats_follow_the_runtime_preference_in_either_order() {
    for fat64 in [false, true] {
        for (subtypes, plain, auth) in [([ARM64E, 1, 0], 2, 0), ([0, 1, ARM64E], 0, 2)] {
            let data = universal(fat64, &subtypes);
            assert_eq!(select_slice(&data, Arm64), Ok((FIRST + plain * SIZE, SIZE)));
            assert_eq!(select_slice(&data, Arm64e), Ok((FIRST + auth * SIZE, SIZE)));
        }
    }
}

#[test]
fn fall_back_to_an_available_arm64_subtype() {
    assert_eq!(
        select_slice(&universal(false, &[ARM64E]), Arm64),
        Ok((FIRST, SIZE))
    );
    assert_eq!(
        select_slice(&universal(true, &[1, 0]), Arm64e),
        Ok((FIRST + SIZE, SIZE))
    );
    assert!(select_slice(&universal(false, &[8]), Arm64).is_err());
}

#[test]
fn reject_truncated_tables_and_invalid_trailing_entries() {
    for fat64 in [false, true] {
        let data = universal(fat64, &[ARM64E, 0]);
        let end = 8 + 2 * if fat64 { 32 } else { 20 };
        assert!(select_slice(&data[..end - 1], Arm64e).is_err());
        // The first, preferred slice fits. The second extends beyond the file.
        assert!(select_slice(&data[..data.len() - 1], Arm64e).is_err());
    }
}

#[test]
fn reject_overflow_and_inconsistent_inner_headers() {
    let mut data = universal(true, &[ARM64E]);
    data[16..24].copy_from_slice(&(u64::MAX - 7).to_be_bytes());
    assert!(select_slice(&data, Arm64e).is_err());
    let mut data = universal(false, &[0]);
    data[FIRST + 8..FIRST + 12].copy_from_slice(&ARM64E.to_le_bytes());
    assert!(select_slice(&data, Arm64).is_err());
}

#[test]
fn reject_overlap_alignment_and_fat64_reserved_fields() {
    for fat64 in [false, true] {
        let second = 8 + if fat64 { 32 } else { 20 };
        let mut data = universal(fat64, &[0, ARM64E]);
        let offset = second + if fat64 { 12 } else { 8 };
        data[offset..offset + 4].copy_from_slice(&((FIRST + 8) as u32).to_be_bytes());
        assert!(select_slice(&data, Arm64).is_err());

        let mut data = universal(fat64, &[0, ARM64E]);
        let align = second + if fat64 { 24 } else { 16 };
        data[align..align + 4].copy_from_slice(&6u32.to_be_bytes());
        assert!(select_slice(&data, Arm64).is_err());
    }
    let mut data = universal(true, &[0]);
    data[39] = 1;
    assert!(select_slice(&data, Arm64).is_err());
}

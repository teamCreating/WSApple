use std::collections::BTreeMap;
use wsm_fwprep::apfs::{
    APFS_MAGIC, APFS_TYPE_DIR_REC, APFS_TYPE_FILE_EXTENT, APFS_TYPE_INODE, BTNODE_FIXED_KV_SIZE,
    BTNODE_LEAF, BTNODE_ROOT, NX_MAGIC, ROOT_DIR_INO_NUM, S_IFDIR, S_IFREG, stamp_fletcher64,
};

const BLK: usize = 4096;

fn key(kind: u8, id: u64) -> Vec<u8> {
    (((kind as u64) << 60) | id).to_le_bytes().to_vec()
}

fn inode(parent: u64, id: u64, kind: u16, size: u64) -> (Vec<u8>, Vec<u8>) {
    let mut value = vec![0; 92];
    value[..8].copy_from_slice(&parent.to_le_bytes());
    value[8..16].copy_from_slice(&id.to_le_bytes());
    value[80..82].copy_from_slice(&(kind | 0o755).to_le_bytes());
    value[84..92].copy_from_slice(&size.to_le_bytes());
    (key(APFS_TYPE_INODE, id), value)
}

/// Build a single-leaf APFS test volume from relative file paths.
pub fn image(files: &[(&str, &[u8])]) -> Vec<u8> {
    let mut img = vec![0u8; BLK * 7];
    // Block 0: NXSB
    img[32..36].copy_from_slice(NX_MAGIC);
    img[36..40].copy_from_slice(&(BLK as u32).to_le_bytes());
    img[160..168].copy_from_slice(&1u64.to_le_bytes());
    img[180..184].copy_from_slice(&1u32.to_le_bytes());
    img[184..192].copy_from_slice(&100u64.to_le_bytes());
    // Block 1: Container OMAP
    img[BLK + 48..BLK + 56].copy_from_slice(&2u64.to_le_bytes());
    stamp_fletcher64(&mut img[BLK..BLK * 2]);
    // Block 2: Container OMAP leaf (100 -> 3)
    write_single_omap(&mut img[BLK * 2..BLK * 3], 100, 3);
    // Block 3: APSB
    img[BLK * 3 + 32..BLK * 3 + 36].copy_from_slice(APFS_MAGIC);
    img[BLK * 3 + 128..BLK * 3 + 136].copy_from_slice(&4u64.to_le_bytes());
    img[BLK * 3 + 136..BLK * 3 + 144].copy_from_slice(&6u64.to_le_bytes());
    stamp_fletcher64(&mut img[BLK * 3..BLK * 4]);
    // Block 4: Vol OMAP
    img[BLK * 4 + 48..BLK * 4 + 56].copy_from_slice(&5u64.to_le_bytes());
    stamp_fletcher64(&mut img[BLK * 4..BLK * 5]);
    // Block 5: Vol OMAP leaf (6 -> 6)
    write_single_omap(&mut img[BLK * 5..BLK * 6], 6, 6);
    // Block 6 contains the filesystem tree. Block 7 onward holds padded file extents.
    let mut recs = vec![inode(ROOT_DIR_INO_NUM, ROOT_DIR_INO_NUM, S_IFDIR, 0)];
    let mut dirs = BTreeMap::new();
    let mut next_id = 10;
    for &(path, data) in files {
        let mut parent = ROOT_DIR_INO_NUM;
        let mut parts = path.split('/').peekable();
        while let Some(name) = parts.next() {
            assert!(!name.is_empty() && name != "." && name != "..");
            let is_dir = parts.peek().is_some();
            if let Some(&id) = dirs.get(&(parent, name)) {
                assert!(is_dir, "file overlaps directory {path}");
                parent = id;
                continue;
            }
            let id = next_id;
            next_id += 1;
            let kind = if is_dir { S_IFDIR } else { S_IFREG };
            let size = if is_dir { 0 } else { data.len() as u64 };
            recs.push(inode(parent, id, kind, size));

            let mut drec = key(APFS_TYPE_DIR_REC, parent);
            drec.extend_from_slice(&((name.len() + 1) as u32).to_le_bytes());
            drec.extend_from_slice(name.as_bytes());
            drec.push(0);
            let mut value = vec![0; 18];
            value[..8].copy_from_slice(&id.to_le_bytes());
            value[16..18].copy_from_slice(&(kind >> 12).to_le_bytes());
            recs.push((drec, value));
            if is_dir {
                dirs.insert((parent, name), id);
                parent = id;
            } else if !data.is_empty() {
                let mut extent = key(APFS_TYPE_FILE_EXTENT, id);
                extent.extend_from_slice(&0u64.to_le_bytes());
                let len = data.len().next_multiple_of(BLK);
                let mut value = vec![0; 24];
                value[..8].copy_from_slice(&(len as u64).to_le_bytes());
                value[8..16].copy_from_slice(&((img.len() / BLK) as u64).to_le_bytes());
                recs.push((extent, value));
                img.extend_from_slice(data);
                img.resize(img.len().next_multiple_of(BLK), 0);
            }
        }
    }
    let blocks = (img.len() / BLK) as u64;
    img[40..48].copy_from_slice(&blocks.to_le_bytes());
    stamp_fletcher64(&mut img[..BLK]);
    let blk = &mut img[BLK * 6..BLK * 7];
    let flags: u16 = BTNODE_ROOT | BTNODE_LEAF;
    blk[32..34].copy_from_slice(&flags.to_le_bytes());
    blk[36..40].copy_from_slice(&(recs.len() as u32).to_le_bytes());
    let toc_len = (recs.len() * 8) as u16;
    blk[42..44].copy_from_slice(&toc_len.to_le_bytes());
    let key_area = 56 + toc_len as usize;
    let val_end = BLK - 40;
    let mut kc = 0usize;
    let mut vc = 0usize;
    for (i, (k, v)) in recs.iter().enumerate() {
        vc += v.len();
        assert!(
            key_area + kc + k.len() + vc <= val_end,
            "test metadata exceeds one leaf"
        );
        let tp = 56 + i * 8;
        blk[tp..tp + 2].copy_from_slice(&(kc as u16).to_le_bytes());
        blk[tp + 2..tp + 4].copy_from_slice(&(k.len() as u16).to_le_bytes());
        blk[tp + 4..tp + 6].copy_from_slice(&(vc as u16).to_le_bytes());
        blk[tp + 6..tp + 8].copy_from_slice(&(v.len() as u16).to_le_bytes());
        blk[key_area + kc..key_area + kc + k.len()].copy_from_slice(k);
        blk[val_end - vc..val_end - vc + v.len()].copy_from_slice(v);
        kc += k.len();
    }
    stamp_fletcher64(blk);
    img
}

fn write_single_omap(blk: &mut [u8], oid: u64, paddr: u64) {
    let flags: u16 = BTNODE_ROOT | BTNODE_LEAF | BTNODE_FIXED_KV_SIZE;
    blk[32..34].copy_from_slice(&flags.to_le_bytes());
    blk[36..40].copy_from_slice(&1u32.to_le_bytes());
    blk[42..44].copy_from_slice(&4u16.to_le_bytes());
    blk[56..58].copy_from_slice(&0u16.to_le_bytes());
    blk[58..60].copy_from_slice(&16u16.to_le_bytes());
    blk[60..68].copy_from_slice(&oid.to_le_bytes());
    let vp = BLK - 40 - 16;
    blk[vp + 8..vp + 16].copy_from_slice(&paddr.to_le_bytes());
    stamp_fletcher64(blk);
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Keep guest block storage intact and decode only on first sample.
pub(super) struct Codec {
    format: u32,
    x: usize,
    y: usize,
}
impl Codec {
    pub(super) fn new(format: u32) -> Option<Self> {
        // The LDR and sRGB ranges both skip the entry after 6x6.
        let (x, y) = match format {
            160..=167 => (if format & 2 == 0 { 8 } else { 4 }, 4),
            186..=200 | 204..=218 => match (format - 186) % 18 {
                0 => (4, 4),
                1 => (5, 4),
                2 => (5, 5),
                3 => (6, 5),
                4 => (6, 6),
                6 => (8, 5),
                7 => (8, 6),
                8 => (8, 8),
                9 => (10, 5),
                10 => (10, 6),
                11 => (10, 8),
                12 => (10, 10),
                13 => (12, 10),
                14 => (12, 12),
                _ => return None,
            },
            _ => return None,
        };
        Some(Self { format, x, y })
    }
    pub(super) fn output(&self) -> u32 {
        // BGRA bytes, with sRGB linearization performed by the sampler.
        if matches!(self.format, 161 | 163 | 165 | 167 | 186..=200) {
            81
        } else {
            80
        }
    }
    pub(super) fn size(&self, w: u32, h: u32) -> Option<usize> {
        let bx = (w as usize).div_ceil(self.x);
        let by = (h as usize).div_ceil(self.y);
        if self.format < 168 {
            (w.is_power_of_two() && h.is_power_of_two()).then_some(bx.max(2) * by.max(2) * 8)
        } else {
            Some(bx * by * 16)
        }
    }
    pub(super) fn decode(&self, w: u32, h: u32, levels: u32, mut data: &[u8]) -> Option<Vec<u8>> {
        let mut out = Vec::new();
        for level in 0..levels {
            let (w, h) = ((w >> level).max(1), (h >> level).max(1));
            let (blocks, rest) = data.split_at_checked(self.size(w, h)?)?;
            data = rest;
            let (w, h) = (w as usize, h as usize);
            if out.len() + w * h * 4 > 64 * 1024 * 1024 {
                return None;
            }
            let pvrtc = self.format < 168;
            let (pitch, rows) = if pvrtc {
                (w.max(self.x * 2), h.max(8))
            } else {
                (w, h)
            };
            let mut image = vec![0; pitch * rows];
            // Keep malformed blocks from poisoning the client mutex.
            let image = std::panic::catch_unwind(move || {
                if pvrtc {
                    texture2ddecoder::decode_pvrtc(blocks, pitch, rows, &mut image, self.x == 8)
                        .ok()?;
                } else {
                    texture2ddecoder::decode_astc(blocks, w, h, self.x, self.y, &mut image).ok()?;
                }
                Some(image)
            })
            .ok()??;
            out.reserve(w * h * 4);
            for row in image.chunks_exact(pitch).take(h) {
                for &pixel in &row[..w] {
                    let alpha = if self.format < 164 { 0xff000000 } else { 0 };
                    out.extend_from_slice(&(pixel | alpha).to_le_bytes());
                }
            }
        }
        data.is_empty().then_some(out)
    }
}

#[cfg(test)]
mod tests {
    use super::Codec;

    #[test]
    fn color_order_edges_and_mips() {
        let red = [
            0xfc, 0xfd, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 255, 255,
        ];
        let codec = Codec::new(208).unwrap();
        assert_eq!(codec.output(), 80);
        assert_eq!(Codec::new(190).unwrap().output(), 81);
        let data = red.repeat(3);
        assert_eq!(
            codec.decode(7, 5, 2, &data).unwrap(),
            [0, 0, 255, 255].repeat(41)
        );
        assert!(codec.decode(7, 5, 2, &data[..47]).is_none());
        assert!(codec.decode(7, 5, 1, &data).is_none());
    }

    #[test]
    fn pvrtc_small_mips_and_alpha() {
        for fmt in 160..=167 {
            let codec = Codec::new(fmt).unwrap();
            assert_eq!(codec.size(1, 1), Some(32));
            assert_eq!(codec.size(7, 4), None);
            assert_eq!(
                codec.decode(1, 1, 1, &[0; 32]).unwrap(),
                [0, 0, 0, if fmt < 164 { 255 } else { 0 }]
            );
        }
    }
}

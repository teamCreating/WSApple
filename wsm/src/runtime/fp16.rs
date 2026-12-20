//! Software fallback for ARMv8.2-A FEAT_FP16 Advanced SIMD instructions not
//! yet decoded by Dynarmic (e.g. RenderBox's `fcmgt v0.4h`, `fadd.4h`, etc.).
use crate::dynarmic::ThreadContext;

fn f16_to_f32(bits: u16) -> f32 {
    let sign = u32::from(bits >> 15) << 31;
    let exp = u32::from((bits >> 10) & 0x1f);
    let frac = u32::from(bits & 0x3ff);
    let out = match exp {
        0 => {
            if frac == 0 {
                sign
            } else {
                let shift = frac.leading_zeros() - 21;
                let norm = (frac << shift) & 0x3ff;
                sign | ((127 - 14 - shift) << 23) | (norm << 13)
            }
        }
        0x1f => sign | (0xff << 23) | (frac << 13),
        _ => sign | ((exp + 112) << 23) | (frac << 13),
    };
    f32::from_bits(out)
}

fn f32_to_f16(val: f32) -> u16 {
    let bits = val.to_bits();
    let sign = ((bits >> 16) & 0x8000) as u16;
    let exp = ((bits >> 23) & 0xff) as i32;
    let frac = bits & 0x7f_ffff;
    if exp == 0xff {
        return if frac == 0 {
            sign | 0x7c00
        } else {
            sign | 0x7e00 | ((frac >> 13) as u16)
        };
    }
    let unbiased = exp - 127;
    if unbiased > 15 {
        return sign | 0x7c00;
    }
    if unbiased < -14 {
        if unbiased < -25 {
            return sign;
        }
        let mant = frac | 0x80_0000;
        let shift = (-14 - unbiased + 13) as u32;
        let half = 1u32 << (shift - 1);
        let rem = mant & ((1u32 << shift) - 1);
        let mut q = mant >> shift;
        if rem > half || (rem == half && (q & 1) != 0) {
            q += 1;
        }
        return sign | (q as u16);
    }
    let round_bits = frac & 0x1fff;
    let mut q = frac >> 13;
    if round_bits > 0x1000 || (round_bits == 0x1000 && (q & 1) != 0) {
        q += 1;
        if q == 0x400 {
            let e = unbiased + 16;
            return if e >= 31 {
                sign | 0x7c00
            } else {
                sign | ((e as u16) << 10)
            };
        }
    }
    sign | (((unbiased + 15) as u16) << 10) | (q as u16)
}

fn lanes(vec: [u64; 2]) -> [u16; 8] {
    let mut out = [0u16; 8];
    for i in 0..4 {
        out[i] = (vec[0] >> (i * 16)) as u16;
        out[i + 4] = (vec[1] >> (i * 16)) as u16;
    }
    out
}

fn pack(vals: [u16; 8], count: usize) -> [u64; 2] {
    let mut lo = 0u64;
    let mut hi = 0u64;
    for (i, &v) in vals.iter().take(count.min(4)).enumerate() {
        lo |= u64::from(v) << (i * 16);
    }
    if count > 4 {
        for (i, &v) in vals[4..count].iter().enumerate() {
            hi |= u64::from(v) << (i * 16);
        }
    }
    [lo, hi]
}

fn fp_max(a: f32, b: f32) -> f32 {
    if a.is_nan() || b.is_nan() {
        f32::NAN
    } else if a == 0.0 && b == 0.0 {
        if a.is_sign_positive() || b.is_sign_positive() {
            0.0
        } else {
            -0.0
        }
    } else if a > b {
        a
    } else {
        b
    }
}

fn fp_min(a: f32, b: f32) -> f32 {
    if a.is_nan() || b.is_nan() {
        f32::NAN
    } else if a == 0.0 && b == 0.0 {
        if a.is_sign_negative() || b.is_sign_negative() {
            -0.0
        } else {
            0.0
        }
    } else if a < b {
        a
    } else {
        b
    }
}

fn fp_maxnm(a: f32, b: f32) -> f32 {
    if a.is_nan() {
        b
    } else if b.is_nan() {
        a
    } else {
        fp_max(a, b)
    }
}

fn fp_minnm(a: f32, b: f32) -> f32 {
    if a.is_nan() {
        b
    } else if b.is_nan() {
        a
    } else {
        fp_min(a, b)
    }
}

fn fmulx(a: f32, b: f32) -> f32 {
    if (a == 0.0 && b.is_infinite()) || (a.is_infinite() && b == 0.0) {
        if a.is_sign_negative() ^ b.is_sign_negative() {
            -2.0
        } else {
            2.0
        }
    } else {
        a * b
    }
}

/// Try to emulate an unimplemented ARMv8.2-A FEAT_FP16 SIMD instruction.
/// Returns `true` if the instruction was handled and `ctx` was updated.
pub(super) fn try_emulate(ctx: &mut ThreadContext, insn: u32) -> bool {
    let rd = (insn & 0x1f) as usize;
    let rn = ((insn >> 5) & 0x1f) as usize;
    let rm = ((insn >> 16) & 0x1f) as usize;
    let q = (insn >> 30) & 1 != 0;
    let u = (insn >> 29) & 1 != 0;

    // Advanced SIMD three same (FP16): 0 Q U 01110 a 10 Rm 0 opcode 1 Rn Rd
    // Scalar three same (FP16):        0 1 U 11110 a 10 Rm 0 opcode 1 Rn Rd
    let is_vec_3same = (insn & 0x9f60_8400) == 0x0e40_0400;
    let is_sca_3same = (insn & 0xdf60_8400) == 0x5e40_0400;
    if is_vec_3same || is_sca_3same {
        let a = (insn >> 23) & 1 != 0;
        let op = (insn >> 11) & 0xf;
        let count = if is_sca_3same {
            1
        } else if q {
            8
        } else {
            4
        };
        let vn = lanes(ctx.v[rn]);
        let vm = lanes(ctx.v[rm]);
        let mut out = [0u16; 8];
        let mut pairwise = false;
        let mut handled = true;
        match (u, a, op) {
            // FMAXNM (0,0,0), FMINNM (0,1,0), FADD (0,0,2), FSUB (0,1,2),
            // FMULX (0,0,3), FCMEQ (0,0,4), FMAX (0,0,6), FMIN (0,1,6),
            // FMUL (1,0,3), FDIV (1,0,7), FABD (1,1,2),
            // FCMGE (1,0,4), FACGE (1,0,5), FCMGT (1,1,4), FACGT (1,1,5)
            (false, false, 0) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(fp_maxnm(f16_to_f32(vn[i]), f16_to_f32(vm[i])));
                }
            }
            (false, true, 0) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(fp_minnm(f16_to_f32(vn[i]), f16_to_f32(vm[i])));
                }
            }
            (false, false, 2) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(f16_to_f32(vn[i]) + f16_to_f32(vm[i]));
                }
            }
            (false, true, 2) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(f16_to_f32(vn[i]) - f16_to_f32(vm[i]));
                }
            }
            (false, false, 3) => {
                for i in 0..count {
                    out[i] = f32_to_f16(fmulx(f16_to_f32(vn[i]), f16_to_f32(vm[i])));
                }
            }
            (false, false, 4) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) == f16_to_f32(vm[i]) {
                        0xffff
                    } else {
                        0
                    };
                }
            }
            (false, false, 6) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(fp_max(f16_to_f32(vn[i]), f16_to_f32(vm[i])));
                }
            }
            (false, true, 6) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(fp_min(f16_to_f32(vn[i]), f16_to_f32(vm[i])));
                }
            }
            (true, false, 3) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(f16_to_f32(vn[i]) * f16_to_f32(vm[i]));
                }
            }
            (true, false, 7) if is_vec_3same => {
                for i in 0..count {
                    out[i] = f32_to_f16(f16_to_f32(vn[i]) / f16_to_f32(vm[i]));
                }
            }
            (true, true, 2) => {
                for i in 0..count {
                    out[i] = f32_to_f16((f16_to_f32(vn[i]) - f16_to_f32(vm[i])).abs());
                }
            }
            (true, false, 4) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) >= f16_to_f32(vm[i]) {
                        0xffff
                    } else {
                        0
                    };
                }
            }
            (true, false, 5) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]).abs() >= f16_to_f32(vm[i]).abs() {
                        0xffff
                    } else {
                        0
                    };
                }
            }
            (true, true, 4) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) > f16_to_f32(vm[i]) {
                        0xffff
                    } else {
                        0
                    };
                }
            }
            (true, true, 5) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]).abs() > f16_to_f32(vm[i]).abs() {
                        0xffff
                    } else {
                        0
                    };
                }
            }
            // Pairwise vector ops: FMAXNMP (1,0,0), FMINNMP (1,1,0), FADDP (1,0,2), FMAXP (1,0,6), FMINP (1,1,6)
            (true, false, 0 | 2 | 6) | (true, true, 0 | 6) if is_vec_3same => {
                pairwise = true;
                let half = count / 2;
                for i in 0..count {
                    let (x, y) = if i < half {
                        (f16_to_f32(vn[2 * i]), f16_to_f32(vn[2 * i + 1]))
                    } else {
                        let j = i - half;
                        (f16_to_f32(vm[2 * j]), f16_to_f32(vm[2 * j + 1]))
                    };
                    let r = match (a, op) {
                        (false, 0) => fp_maxnm(x, y),
                        (true, 0) => fp_minnm(x, y),
                        (false, 2) => x + y,
                        (false, 6) => fp_max(x, y),
                        (true, 6) => fp_min(x, y),
                        _ => unreachable!(),
                    };
                    out[i] = f32_to_f16(r);
                }
            }
            _ => handled = false,
        }
        let _ = pairwise;
        if handled {
            ctx.v[rd] = pack(out, count);
            ctx.pc = ctx.pc.wrapping_add(4);
            return true;
        }
    }

    // Advanced SIMD two-register miscellaneous (FP16):
    // 0 Q U 01110 a 1111000 opcode 10 Rn Rd
    // Scalar two-register miscellaneous (FP16):
    // 0 1 U 11110 a 1111000 opcode 10 Rn Rd
    let is_vec_2misc = (insn & 0x9f7f_8c00) == 0x0e78_0800;
    let is_sca_2misc = (insn & 0xdf7f_8c00) == 0x5e78_0800;
    if is_vec_2misc || is_sca_2misc {
        let a = (insn >> 23) & 1 != 0;
        let op = (insn >> 12) & 0x7;
        let count = if is_sca_2misc {
            1
        } else if q {
            8
        } else {
            4
        };
        let vn = lanes(ctx.v[rn]);
        let mut out = [0u16; 8];
        let mut handled = true;
        match (u, a, op) {
            // FCMGT #0 (0,1,4), FCMEQ #0 (0,1,5), FCMLT #0 (0,1,6), FCMGE #0 (1,1,4), FCMLE #0 (1,1,5)
            (false, true, 4) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) > 0.0 { 0xffff } else { 0 };
                }
            }
            (false, true, 5) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) == 0.0 { 0xffff } else { 0 };
                }
            }
            (false, true, 6) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) < 0.0 { 0xffff } else { 0 };
                }
            }
            (true, true, 4) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) >= 0.0 { 0xffff } else { 0 };
                }
            }
            (true, true, 5) => {
                for i in 0..count {
                    out[i] = if f16_to_f32(vn[i]) <= 0.0 { 0xffff } else { 0 };
                }
            }
            _ => handled = false,
        }
        if handled {
            ctx.v[rd] = pack(out, count);
            ctx.pc = ctx.pc.wrapping_add(4);
            return true;
        }
    }

    false
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fp16_fcmgt_4h_matches_renderbox_instruction() {
        let mut ctx = ThreadContext {
            pc: 0x196e2bf64,
            ..Default::default()
        };
        // v12.4h = [0.0, 1.0, -1.0, NaN], v10.4h = [-1.0, 1.0, -2.0, 0.0]
        ctx.v[12] = pack([f32_to_f16(0.0), f32_to_f16(1.0), f32_to_f16(-1.0), 0x7e00, 0, 0, 0, 0], 4);
        ctx.v[10] = pack([f32_to_f16(-1.0), f32_to_f16(1.0), f32_to_f16(-2.0), f32_to_f16(0.0), 0, 0, 0, 0], 4);
        ctx.v[0] = [0xdead, 0xbeef];
        // fcmgt v0.4h, v12.4h, v10.4h
        assert!(try_emulate(&mut ctx, 0x2eca_2580));
        assert_eq!(ctx.pc, 0x196e2bf68);
        assert_eq!(lanes(ctx.v[0]), [0xffff, 0x0000, 0xffff, 0x0000, 0, 0, 0, 0]);
    }

    #[test]
    fn fp16_arithmetic_and_zero_compare_work() {
        let mut ctx = ThreadContext {
            pc: 0x1000,
            ..Default::default()
        };
        ctx.v[1] = pack([f32_to_f16(1.5), f32_to_f16(-2.0), f32_to_f16(0.25), f32_to_f16(4.0), 0, 0, 0, 0], 4);
        ctx.v[2] = pack([f32_to_f16(0.5), f32_to_f16(3.0), f32_to_f16(-0.25), f32_to_f16(2.0), 0, 0, 0, 0], 4);
        // fadd v0.4h, v1.4h, v2.4h: 0000_1110_010_00010_000101_00001_00000 = 0x0e421420
        assert!(try_emulate(&mut ctx, 0x0e42_1420));
        let got: Vec<f32> = lanes(ctx.v[0])[..4].iter().map(|&h| f16_to_f32(h)).collect();
        assert_eq!(got, vec![2.0, 1.0, 0.0, 6.0]);
        assert_eq!(ctx.pc, 0x1004);

        // fmul v3.4h, v1.4h, v2.4h: 0010_1110_010_00010_000111_00001_00011 = 0x2e421c23
        assert!(try_emulate(&mut ctx, 0x2e42_1c23));
        let got: Vec<f32> = lanes(ctx.v[3])[..4].iter().map(|&h| f16_to_f32(h)).collect();
        assert_eq!(got, vec![0.75, -6.0, -0.0625, 8.0]);
    }
}

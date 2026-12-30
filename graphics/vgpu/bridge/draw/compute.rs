//! Synchronous direct dispatch. Only reflected writable slots leave staging.
use super::*;
use metal2vulkan::metal::BindingAccess;
use reims_vgpu_vulkan::core::platform::compute::{ComputeCmd, ComputeEncoder};

pub(super) fn masks(state: &RtObj<RtComputePipeline>) -> Option<[u32; 4]> {
    let mut result = [0; 4];
    for (base, limit, slots) in [
        (0, 31, state.rt().buffer_accesses()),
        (2, 16, state.rt().texture_accesses()),
    ] {
        for (slot, access) in slots {
            if slot >= limit {
                return None;
            }
            result[base] |= 1 << slot;
            if access != BindingAccess::ReadOnly {
                result[base + 1] |= 1 << slot;
            }
        }
    }
    Some(result)
}

const LIMIT: usize = 64 << 20;

fn words(record: &[u8]) -> [u32; 6] {
    std::array::from_fn(|i| u32::from_le_bytes(record[4 * i..4 * i + 4].try_into().unwrap()))
}

pub(super) fn dispatch(
    state: &RtObj<RtComputePipeline>,
    queue: &mut Option<RtObj<RtQueue>>,
    groups: u32,
    data: &[u8],
    bytes: &mut [u8],
) -> Option<u32> {
    if groups > 1
        || data.len() > 24 * (1 + 31 + 16 + 31)
        || !data.len().is_multiple_of(24)
        || bytes.len() > LIMIT
    {
        return None;
    }
    let mut records = data.chunks_exact(24);
    let dims = words(records.next()?);
    let mut lanes = 1u64;
    let mut count = 1u64;
    for i in 0..3 {
        let (n, t) = (dims[i], dims[i + 3]);
        if n == 0 || t == 0 {
            return None;
        }
        let g = if groups == 1 { n } else { n.div_ceil(t) };
        if g > 65535 {
            return None;
        }
        lanes = lanes.checked_mul(t.into())?;
        count *= u64::from(g);
    }
    if lanes > state.max_total_threads_per_threadgroup() || count.checked_mul(lanes)? > LIMIT as u64
    {
        return None;
    }
    let [buffers, write_buffers, textures, write_textures] = masks(state)?;
    let mut remaining = [buffers, textures, 0x7fff_ffff];
    let mut memory = state.static_threadgroup_memory_length();
    let mut cursor = 0usize;
    let mut padded = 0usize;
    let platform = PLATFORM.get()?;
    let device = platform.system_default_device()?;
    let on = OnFault::Return;
    let mut bound: Vec<(u32, RtObj<RtBuffer>, std::ops::Range<usize>, bool)> = Vec::new();
    let mut bindings = Vec::new();
    let mut images = Vec::new();
    let mut shared = Vec::new();
    for record in records {
        let [kind, slot, length, format, w, h] = words(record);
        let mask = remaining.get_mut(kind.checked_sub(1)? as usize)?;
        let bit = 1u32.checked_shl(slot)?;
        if *mask & bit == 0 || (kind == 3 && (format | w | h) != 0) {
            return None;
        }
        *mask &= !bit;
        // A repeated buffer references the original slot, never a client
        // handle. Keep aliasing and offsets intact for in-place kernels.
        if kind == 1 && format != 0 {
            let pos = bound.iter().position(|b| b.0 == format - 1)?;
            let (_, _, range, write) = &mut bound[pos];
            if length != 0 || h != 0 || w as usize >= range.len() {
                return None;
            }
            *write |= write_buffers & bit != 0;
            bindings.push((u64::from(slot), pos, u64::from(w)));
            continue;
        }
        if length == 0 || (kind == 1 && (w >= length || h != 0)) {
            return None;
        }
        if kind == 3 {
            memory = memory.checked_add(length.into())?;
            if memory > 32768 {
                return None;
            }
            shared.push((u64::from(slot), u64::from(length)));
            continue;
        }
        let range = cursor..cursor + length as usize;
        let src = bytes.get(range.clone())?;
        cursor = range.end;
        if kind == 1 {
            let buf = device.new_buffer_of_length(on, length.into(), 0).ok()??;
            // SAFETY: freshly allocated shared buffer of exactly src.len() bytes.
            unsafe {
                std::ptr::copy_nonoverlapping(
                    src.as_ptr(),
                    buf.contents().as_ptr::<u8>(),
                    src.len(),
                );
            }
            bindings.push((u64::from(slot), bound.len(), u64::from(w)));
            bound.push((slot, buf, range, write_buffers & bit != 0));
        } else {
            layout(w, h, w.checked_mul(4)?)?;
            let row = w as usize * Sample::texel_size(format)?;
            if row * h as usize != src.len() {
                return None;
            }
            let write = write_textures & bit != 0;
            let desc = platform.texture_descriptor(&TextureDesc {
                pixel_format: format.into(),
                width: w.into(),
                height: h.into(),
                usage: if write { 3 } else { 1 },
                resource_options: Some(0),
                ..Default::default()
            });
            let tex = device.new_texture(on, &desc).ok()??;
            let size = MtlSize::new(w.into(), h.into(), 1);
            tex.replace_region(
                MtlRegion::new(MtlOrigin::default(), size),
                0,
                0,
                HostRange::of_slice(src),
                row as u64,
                0,
            )
            .ok()?;
            let dst = if write {
                let len = row.next_multiple_of(256) * h as usize;
                padded += len;
                if padded > LIMIT {
                    return None;
                }
                Some(device.new_buffer_of_length(on, len as u64, 0).ok()??)
            } else {
                None
            };
            images.push((u64::from(slot), tex, size, row, range, dst));
        }
    }
    if remaining[0] | remaining[1] != 0 {
        return None;
    }
    if queue.is_none() {
        *queue = Some(device.new_command_queue()?);
    }
    let cb = queue.as_ref()?.command_buffer(on).ok()??;
    let enc = cb.compute_encoder(on).ok()??;
    let encode =
        |cmd: ComputeCmd<'_, RtPlatform>| enc.encode(on, cmd).ok()?.recorded().then_some(());
    encode(ComputeCmd::SetComputePipelineState { state: Some(state) })?;
    for (index, pos, offset) in bindings {
        encode(ComputeCmd::SetBuffers {
            buffers: &[Some(&bound[pos].1)],
            offsets: &[offset],
            range: NsRange::new(index, 1),
        })?;
    }
    for (index, tex, ..) in &images {
        encode(ComputeCmd::SetTexture {
            texture: Some(tex),
            index: *index,
        })?;
    }
    for (index, length) in shared {
        encode(ComputeCmd::SetThreadgroupMemoryLength { length, index })?;
    }
    let [x, y, z, tx, ty, tz] = dims.map(u64::from);
    let grid = MtlSize::new(x, y, z);
    let threads_per_threadgroup = MtlSize::new(tx, ty, tz);
    encode(if groups == 1 {
        ComputeCmd::DispatchThreadgroups {
            threadgroups_per_grid: grid,
            threads_per_threadgroup,
        }
    } else {
        ComputeCmd::DispatchThreads {
            threads_per_grid: grid,
            threads_per_threadgroup,
        }
    })?;
    encode(ComputeCmd::EndEncoding)?;
    if write_textures != 0 {
        let blit = cb.blit_encoder(on).ok()??;
        for (_, tex, size, row, _, dst) in &images {
            let Some(dst) = dst else {
                continue;
            };
            let copy = BlitCmd::CopyTextureToBuffer {
                source_texture: tex,
                source_slice: 0,
                source_level: 0,
                source_origin: MtlOrigin::default(),
                source_size: *size,
                destination_buffer: dst,
                destination_offset: 0,
                destination_bytes_per_row: row.next_multiple_of(256) as u64,
                destination_bytes_per_image: dst.length(),
            };
            if !blit.encode(on, copy).ok()?.recorded() {
                return None;
            }
        }
        if !blit.encode(on, BlitCmd::EndEncoding).ok()?.recorded() {
            return None;
        }
    }
    profile_gpu(&cb, "compute");
    cb.commit(on).ok()?;
    cb.wait_until_completed(on).ok()?;
    if cb.status() != CommandBufferStatus::COMPLETED {
        *queue = None;
        return None;
    }
    // SAFETY: all allocations are shared, their sizes were checked before
    // encoding, and GPU writes have completed before any host read.
    for (_, buf, range, write) in bound {
        if write {
            unsafe {
                std::ptr::copy_nonoverlapping(
                    buf.contents().as_ptr::<u8>(),
                    bytes[range.clone()].as_mut_ptr(),
                    range.len(),
                );
            }
        }
    }
    for (_, _, _, row, range, dst) in images {
        let Some(dst) = dst else {
            continue;
        };
        let src = unsafe {
            std::slice::from_raw_parts(dst.contents().as_ptr::<u8>(), dst.length() as usize)
        };
        for (d, s) in bytes[range]
            .chunks_exact_mut(row)
            .zip(src.chunks_exact(row.next_multiple_of(256)))
        {
            d.copy_from_slice(&s[..row]);
        }
    }
    Some(1)
}

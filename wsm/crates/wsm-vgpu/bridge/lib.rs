//! Minimal C ABI for WSM. The upstream Metal-shaped API remains private to
//! this DLL, including all allocations owned by the Rust 1.98.1 toolchain.
mod control;
mod draw;
mod shared;

use reims_vgpu_vulkan::{
    RtPlatform,
    core::{
        platform::{
            Platform,
            blit::{BlitCmd, BlitEncoder},
            command::{CommandBuffer, CommandQueue},
            descriptor::RenderPassDescriptor,
            device::GpuDevice,
            render::{RenderCmd, RenderEncoder},
            resource::Buffer,
            types::{ClearColor, CommandBufferStatus, MtlOrigin, MtlSize},
            values::{ColorAttachmentSet, TextureDesc},
        },
        raise::OnFault,
    },
    rt_platform::{RtBuffer, RtObj, RtQueue, RtTexture},
};
use std::sync::{Mutex, OnceLock};

static PLATFORM: OnceLock<RtPlatform> = OnceLock::new();
static CACHE: Mutex<Option<Target>> = Mutex::new(None);

enum Source<'a> {
    Pixels(&'a [u8]),
    Draws(&'a [draw::Draw<'a>]),
    Clear(ClearColor),
}

struct Target {
    format: u64,
    width: u32,
    height: u32,
    pitch: usize,
    queue: RtObj<RtQueue>,
    upload: RtObj<RtBuffer>,
    texture: RtObj<RtTexture>,
    readback: RtObj<RtBuffer>,
}

impl Target {
    fn new(width: u32, height: u32, format: u64) -> Result<Self, i32> {
        let device = PLATFORM
            .get_or_init(RtPlatform::new)
            .system_default_device()
            .ok_or(2)?;
        let pitch = (width as usize * 4).next_multiple_of(256);
        let len = (pitch * height as usize) as u64;
        let shared = || {
            device
                .new_buffer_of_length(OnFault::Return, len, 0)
                .ok()
                .flatten()
                .ok_or(3)
        };
        let texture = device
            .new_texture_for_views(&TextureDesc {
                pixel_format: format,
                width: width.into(),
                height: height.into(),
                usage: 5,
                resource_options: Some(0x20), // MTLStorageModePrivate
                ..Default::default()
            })
            .ok_or(4)?;
        Ok(Self {
            format,
            width,
            height,
            pitch,
            texture,
            queue: device.new_command_queue().ok_or(5)?,
            upload: shared()?,
            readback: shared()?,
        })
    }

    fn submit(&self, stride: usize, source: Source<'_>, output: &mut [u8]) -> Result<(), i32> {
        let len = self.pitch * self.height as usize;
        let row = self.width as usize * 4;
        let on = OnFault::Return;
        let cb = self.queue.command_buffer(on).ok().flatten().ok_or(6)?;
        if let Source::Clear(color) = source {
            let pass = PLATFORM.get().ok_or(2)?.new_render_pass_descriptor();
            pass.set_color_attachment(
                on,
                0,
                &ColorAttachmentSet {
                    texture: Some(Some(&self.texture)),
                    load_action: Some(2),  // MTLLoadActionClear
                    store_action: Some(1), // MTLStoreActionStore
                    clear_color: Some(color),
                    ..Default::default()
                },
            )
            .map_err(|_| 13)?;
            let render = cb.render_encoder(on, &pass).ok().flatten().ok_or(14)?;
            if !render
                .encode(on, RenderCmd::EndEncoding)
                .is_ok_and(|r| r.recorded())
            {
                return Err(15);
            }
        }
        let mut enc = cb.blit_encoder(on).ok().flatten().ok_or(7)?;
        let size = MtlSize::new(self.width.into(), self.height.into(), 1);
        if !matches!(source, Source::Clear(_)) {
            let input = match source {
                Source::Pixels(input) => input,
                _ => &*output,
            };
            // SAFETY: the cache lock and synchronous completion of the preceding
            // submission exclude all other access. Only active pixels are copied.
            let upload = unsafe {
                std::slice::from_raw_parts_mut(self.upload.contents().as_ptr::<u8>(), len)
            };
            for (src, dst) in input
                .chunks_exact(stride)
                .zip(upload.chunks_exact_mut(self.pitch))
            {
                dst[..row].copy_from_slice(&src[..row]);
            }
            let copy = BlitCmd::CopyBufferToTexture {
                source_buffer: &self.upload,
                source_offset: 0,
                source_bytes_per_row: self.pitch as u64,
                source_bytes_per_image: len as u64,
                source_size: size,
                destination_texture: &self.texture,
                destination_slice: 0,
                destination_level: 0,
                destination_origin: MtlOrigin::default(),
            };
            if !enc.encode(on, copy).is_ok_and(|r| r.recorded()) {
                return Err(8);
            }
        }
        if let Source::Draws(draws) = source {
            if !enc
                .encode(on, BlitCmd::EndEncoding)
                .is_ok_and(|r| r.recorded())
            {
                return Err(8);
            }
            // Preserve per-draw binding isolation and load/store ordering,
            // sharing one target upload, queue submission and readback.
            for draw in draws {
                let pass = PLATFORM.get().ok_or(2)?.new_render_pass_descriptor();
                pass.set_color_attachment(
                    on,
                    0,
                    &ColorAttachmentSet {
                        texture: Some(Some(&self.texture)),
                        load_action: Some(1),
                        store_action: Some(1),
                        ..Default::default()
                    },
                )
                .map_err(|_| 13)?;
                draw.attach(&pass);
                let render = cb.render_encoder(on, &pass).ok().flatten().ok_or(14)?;
                let samplers = draw.samplers();
                for command in draw.commands(&samplers) {
                    if !render.encode(on, command).is_ok_and(|r| r.recorded()) {
                        return Err(15);
                    }
                }
            }
            enc = cb.blit_encoder(on).ok().flatten().ok_or(7)?;
        }
        let ops = [
            BlitCmd::CopyTextureToBuffer {
                source_texture: &self.texture,
                source_slice: 0,
                source_level: 0,
                source_origin: MtlOrigin::default(),
                source_size: size,
                destination_buffer: &self.readback,
                destination_offset: 0,
                destination_bytes_per_row: self.pitch as u64,
                destination_bytes_per_image: len as u64,
            },
            BlitCmd::EndEncoding,
        ];
        for op in ops {
            if !enc.encode(on, op).is_ok_and(|r| r.recorded()) {
                return Err(8);
            }
        }
        cb.commit(on).map_err(|_| 9)?;
        cb.wait_until_completed(on).map_err(|_| 10)?;
        if cb.status() != CommandBufferStatus::COMPLETED {
            eprintln!("reims-vgpu command buffer error {:?}", cb.error());
            return Err(11);
        }
        // SAFETY: readback is a shared buffer of len bytes owned by this
        // target. No command is pending and the cache is still locked.
        let readback =
            unsafe { std::slice::from_raw_parts(self.readback.contents().as_ptr::<u8>(), len) };
        for (src, dst) in readback
            .chunks_exact(self.pitch)
            .zip(output.chunks_exact_mut(stride))
        {
            dst[..row].copy_from_slice(&src[..row]);
        }
        Ok(())
    }
}

fn layout(width: u32, height: u32, stride: u32) -> Option<usize> {
    let len = stride as usize * height as usize;
    ((1..=16384).contains(&width)
        && (1..=16384).contains(&height)
        && stride >= width * 4
        && len <= 256 * 1024 * 1024)
        .then_some(len)
}

/// # Safety
/// The two pointers must denote disjoint buffers of at least stride * height
/// bytes, valid for this synchronous call. Output must be writable.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_bgra_v1(
    width: u32,
    height: u32,
    stride: u32,
    input: *const u8,
    output: *mut u8,
) -> i32 {
    let Some(len) = layout(width, height, stride) else {
        return 1;
    };
    if input.is_null() || output.is_null() {
        return 1;
    }
    // SAFETY: guaranteed by the ABI contract above.
    let input = unsafe { std::slice::from_raw_parts(input, len) };
    let output = unsafe { std::slice::from_raw_parts_mut(output, len) };
    submit(width, height, stride, Source::Pixels(input), output)
}

/// Copy the default Vulkan device's UTF-8 name, including its NUL terminator.
/// An undersized buffer is left untouched.
/// # Safety
/// Output must be writable for capacity bytes during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_device_name_v1(output: *mut u8, capacity: u32) -> i32 {
    if output.is_null() || capacity == 0 {
        return 1;
    }
    std::panic::catch_unwind(|| {
        let Some(device) = PLATFORM
            .get_or_init(RtPlatform::new)
            .system_default_device()
        else {
            return 2;
        };
        let name = device.facts().name.as_bytes();
        if name.is_empty() || name.len() >= capacity as usize || name.contains(&0) {
            return 1;
        }
        // SAFETY: the caller owns the destination and its capacity includes the terminator.
        unsafe {
            std::ptr::copy_nonoverlapping(name.as_ptr(), output, name.len());
            output.add(name.len()).write(0);
        }
        0
    })
    .unwrap_or(12)
}

/// Clear a BGRA8 render target with linear RGBA channels and read back its active pixels.
/// # Safety
/// Output must be writable for stride * height bytes during this synchronous call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_clear_bgra_v1(
    width: u32,
    height: u32,
    stride: u32,
    red: f64,
    green: f64,
    blue: f64,
    alpha: f64,
    output: *mut u8,
) -> i32 {
    let Some(len) = layout(width, height, stride) else {
        return 1;
    };
    if output.is_null() || ![red, green, blue, alpha].into_iter().all(f64::is_finite) {
        return 1;
    }
    let color = ClearColor {
        red,
        green,
        blue,
        alpha,
    };
    // SAFETY: guaranteed by the ABI contract above.
    let output = unsafe { std::slice::from_raw_parts_mut(output, len) };
    submit(width, height, stride, Source::Clear(color), output)
}

fn submit(width: u32, height: u32, stride: u32, source: Source<'_>, output: &mut [u8]) -> i32 {
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        let mut cache = CACHE.lock().map_err(|_| 12)?;
        let format = match &source {
            Source::Draws(draws) => draws.first().ok_or(13)?.color_format,
            _ => 80,
        };
        let changed = cache
            .as_ref()
            .is_none_or(|t| (t.width, t.height, t.format) != (width, height, format));
        if changed {
            *cache = None;
            *cache = Some(Target::new(width, height, format)?);
        }
        let result = cache
            .as_ref()
            .unwrap()
            .submit(stride as usize, source, output);
        if result.is_err() {
            *cache = None; // Never reuse a buffer after an incomplete submission.
        } else if changed {
            let name = if format == 70 { "RGBA8" } else { "BGRA8" };
            eprintln!(
                "reims-vgpu Vulkan {name} {width}x{height} submission and readback completed"
            );
        }
        result
    }))
    .unwrap_or(Err(12))
    .err()
    .unwrap_or(0)
}

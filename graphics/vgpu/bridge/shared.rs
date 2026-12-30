//! Direct3D 11 shared-texture import for the resident draw client.
use super::*;
use crate::draw::Client;
use reims_vgpu_vulkan::core::platform::resource::{D3d11PlaneDesc, Texture};
use std::os::windows::io::{BorrowedHandle, RawHandle};

const BGRA8_UNORM: u64 = 80;
const SHADER_READ_RENDER_TARGET: u64 = 5;
const D3D11_BIND_SHADER_RESOURCE: u32 = 0x8;
const D3D11_BIND_RENDER_TARGET: u32 = 0x20;

/// Import a D3D11 BGRA8 render-target texture by its NT shared handle.
///
/// The texture is opened without a keyed mutex. Direct3D must have finished
/// writing before this call, and the caller may close the handle immediately
/// after it returns; the imported Vulkan image keeps its memory binding.
pub(super) fn import_texture(
    handle: BorrowedHandle<'_>,
    width: u32,
    height: u32,
    srgb: bool,
) -> Option<RtObj<RtTexture>> {
    reims_vgpu_vulkan::core::logging::init();
    let device = PLATFORM
        .get_or_init(RtPlatform::new)
        .system_default_device()?;
    let plane = D3d11PlaneDesc {
        handle,
        image_format: BGRA8_UNORM,
        pixel_format: BGRA8_UNORM,
        width: width.into(),
        height: height.into(),
        usage: SHADER_READ_RENDER_TARGET,
        bind_flags: D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
    };
    let imported = match device.import_d3d11_surface(OnFault::Return, &[plane]) {
        Ok(Some(imported)) => imported,
        Ok(None) => {
            eprintln!("reims-vgpu refused D3D11 shared texture import {width}x{height}");
            return None;
        }
        Err(error) => {
            eprintln!("reims-vgpu D3D11 shared texture import failed: {error:?}");
            return None;
        }
    };
    let mut planes = imported.planes;
    if planes.len() != 1 {
        return None;
    }
    let image = planes.pop()?;
    // Keep the D3D image and CPU transfers in the original byte format.
    // The view controls sRGB conversion on sample and render only.
    let format = if srgb { 81 } else { BGRA8_UNORM };
    image.new_texture_view(format).ok()?
}

/// Return the DXGI adapter LUID used by the bridge's Vulkan device.
///
/// The returned value is the little-endian `LUID` value (low part in the low
/// 32 bits), or zero when no Vulkan device or valid LUID is available.
#[unsafe(no_mangle)]
pub extern "C" fn wsm_reims_adapter_luid_v1() -> u64 {
    std::panic::catch_unwind(|| {
        let device = PLATFORM
            .get_or_init(RtPlatform::new)
            .system_default_device()?;
        device
            .host_gpu()
            .luid
            .map(|luid| u64::from_le_bytes(luid))
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

/// Import a D3D11 shared BGRA8 texture into a resident draw client.
///
/// Returns a nonzero object name on success. The handle is borrowed and may
/// be closed after this call; the object name remains valid until released
/// through the normal command interface.
/// # Safety
/// `client` must be a live client pointer from `wsm_reims_client_v1`, and
/// `handle` must be a valid D3D11 NT shared texture handle during this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_import_shared_v1(
    client: *mut Mutex<Client>,
    handle: RawHandle,
    width: u32,
    height: u32,
) -> u32 {
    // SAFETY: the caller supplies a live client and a borrowed NT handle.
    unsafe { import_shared(client, handle, width, height, false) }
}

/// Import a BGRA8 surface using a BGRA8Unorm_sRGB Metal texture view.
/// # Safety
/// The client and borrowed NT handle must satisfy wsm_reims_import_shared_v1.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_import_shared_srgb_v1(
    client: *mut Mutex<Client>,
    handle: RawHandle,
    width: u32,
    height: u32,
) -> u32 {
    // SAFETY: same client and handle contract as the linear entry point.
    unsafe { import_shared(client, handle, width, height, true) }
}

unsafe fn import_shared(
    client: *mut Mutex<Client>,
    handle: RawHandle,
    width: u32,
    height: u32,
    srgb: bool,
) -> u32 {
    if client.is_null()
        || handle.is_null()
        || handle as isize == -1
        || !(1..=16384).contains(&width)
        || !(1..=16384).contains(&height)
        || u64::from(width) * u64::from(height) > 16 * 1024 * 1024
    {
        return 0;
    }
    // SAFETY: validated above and guaranteed by this ABI's caller contract.
    let handle = unsafe { BorrowedHandle::borrow_raw(handle) };
    std::panic::catch_unwind(|| {
        // SAFETY: the caller guarantees the client pointer is live.
        unsafe { client.as_ref() }?
            .lock()
            .ok()?
            .register_shared(handle, width, height, srgb)
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

/// Snapshot a private BGRA drawable into a host-only shared texture. An
/// optional resident draw payload batches the copy with the final render.
/// # Safety
/// Both clients must remain live. The host exclusively owns the destination
/// during submission and must supply len readable bytes for a non-null draw.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_scanout_v1(
    client: *mut Mutex<Client>,
    source: u32,
    pool: *mut Mutex<Client>,
    target: u32,
    width: u32,
    height: u32,
    flags: u32,
    draw: *const u8,
    len: u32,
) -> u32 {
    if client == pool || len > 16 * 1024 * 1024 || draw.is_null() != (len == 0) {
        return 0;
    }
    std::panic::catch_unwind(|| {
        let dst = unsafe { pool.as_ref() }?
            .lock().ok()?.scanout_texture(target, width, height)?;
        let mut renderer = unsafe { client.as_ref() }?.lock().ok()?;
        if draw.is_null() {
            renderer.copy_scanout(source, dst.as_ref(), width, height)?;
            return Some(1);
        }
        renderer.scanout_texture(source, width, height)?;
        let data = unsafe { std::slice::from_raw_parts(draw, len as usize) };
        renderer.command(12, source, flags, data, None, Some(dst.as_ref()))
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

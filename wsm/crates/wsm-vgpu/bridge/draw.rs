//! Synchronous BGRA8 drawing with per-client, typed Metal object names.
use super::*;
use metal2vulkan::library::FunctionStage;
use reims_vgpu_vulkan::{
    core::platform::{
        resource::{Library, RenderPipeline},
        types::{MtlScissorRect, MtlViewport},
        values::RenderPipelineDesc,
    },
    rt_platform::{RtFunction, RtLibrary, RtRenderPipeline},
};
use std::collections::BTreeMap;

enum Object {
    Library(RtObj<RtLibrary>),
    Function(RtObj<RtFunction>),
    Pipeline(RtObj<RtRenderPipeline>),
}

#[derive(Default)]
pub struct Client {
    objects: BTreeMap<u32, Object>,
    serial: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct State {
    viewport: MtlViewport,
    scissor: MtlScissorRect,
    primitive: u32,
    start: u32,
    count: u32,
    vertex_len: u32,
    fragment_len: u32,
    reserved: u32,
}
const _: () = assert!(size_of::<State>() == 104);

pub(super) struct Draw<'a> {
    pipeline: &'a RtObj<RtRenderPipeline>,
    vertex: Option<RtObj<RtBuffer>>,
    fragment: Option<RtObj<RtBuffer>>,
    state: State,
}

impl Draw<'_> {
    pub(super) fn commands(&self) -> impl Iterator<Item = RenderCmd<'_, RtPlatform>> {
        use RenderCmd::*;
        let s = self.state;
        [
            Some(SetRenderPipelineState {
                pipeline_state: Some(self.pipeline),
            }),
            Some(SetViewport {
                viewport: s.viewport,
            }),
            Some(SetScissorRect { rect: s.scissor }),
            self.vertex.as_ref().map(|b| SetVertexBuffer {
                buffer: Some(b),
                offset: 0,
                index: 0,
            }),
            self.fragment.as_ref().map(|b| SetFragmentBuffer {
                buffer: Some(b),
                offset: 0,
                index: 0,
            }),
            Some(DrawPrimitives {
                primitive_type: s.primitive.into(),
                vertex_start: s.start.into(),
                vertex_count: s.count.into(),
            }),
            Some(EndEncoding),
        ]
        .into_iter()
        .flatten()
    }
}

impl Client {
    fn command(
        &mut self,
        op: u32,
        a: u32,
        b: u32,
        data: &[u8],
        output: Option<(u32, u32, &mut [u8])>,
    ) -> Option<u32> {
        if op == 5 {
            self.objects.remove(&a)?;
            return Some(1);
        }
        if op != 4 && self.objects.len() >= 4096 {
            return None;
        }
        let device = PLATFORM
            .get_or_init(RtPlatform::new)
            .system_default_device()?;
        let on = OnFault::Return;
        let object = match op {
            1 if data.starts_with(b"MTLB") => {
                Object::Library(device.new_library(data).ok()?.ok()??)
            }
            2 if (1..=1024).contains(&data.len()) => {
                let Object::Library(lib) = self.objects.get(&a)? else {
                    return None;
                };
                Object::Function(
                    lib.new_function(on, std::str::from_utf8(data).ok()?)
                        .ok()??,
                )
            }
            3 => {
                let Object::Function(vertex) = self.objects.get(&a)? else {
                    return None;
                };
                let Object::Function(fragment) = self.objects.get(&b)? else {
                    return None;
                };
                let p = device
                    .new_render_pipeline_state(&RenderPipelineDesc {
                        label: None,
                        vertex,
                        fragment,
                        color0_pixel_format: 80,
                        resource_index: None,
                    })
                    .ok()??;
                p.finish().ok()?;
                Object::Pipeline(p)
            }
            4 => {
                let Object::Pipeline(pipeline) = self.objects.get(&a)? else {
                    return None;
                };
                let (w, h, pixels) = output?;
                let (header, args) = data.split_at_checked(size_of::<State>())?;
                // SAFETY: State has only integer and floating fields, and header has exactly its size.
                let s = unsafe { header.as_ptr().cast::<State>().read_unaligned() };
                let v = s.viewport;
                let r = s.scissor;
                if s.reserved != 0
                    || s.primitive > 4
                    || !(1..=1_048_576).contains(&s.count)
                    || s.start.checked_add(s.count).is_none()
                    || s.vertex_len > 4096
                    || s.fragment_len > 4096
                    || args.len() != (s.vertex_len + s.fragment_len) as usize
                    || r.width == 0
                    || r.height == 0
                    || r.x.checked_add(r.width)? > w.into()
                    || r.y.checked_add(r.height)? > h.into()
                    || !(0.0..=1.0).contains(&v.znear)
                    || !(0.0..=1.0).contains(&v.zfar)
                    || ![v.origin_x, v.origin_y, v.width, v.height]
                        .into_iter()
                        .all(|x| x.abs() <= 32768.)
                    || v.width <= 0.
                    || v.height <= 0.
                {
                    return None;
                }
                let buffer = |bytes: &[u8]| -> Option<Option<RtObj<RtBuffer>>> {
                    if bytes.is_empty() {
                        return Some(None);
                    }
                    let buf = device
                        .new_buffer_of_length(on, bytes.len() as u64, 0)
                        .ok()??;
                    // SAFETY: a fresh shared allocation owned exclusively until submission.
                    unsafe {
                        std::ptr::copy_nonoverlapping(
                            bytes.as_ptr(),
                            buf.contents().as_ptr::<u8>(),
                            bytes.len(),
                        )
                    };
                    Some(Some(buf))
                };
                let (vs, fs) = args.split_at(s.vertex_len as usize);
                let draw = Draw {
                    pipeline,
                    vertex: buffer(vs)?,
                    fragment: buffer(fs)?,
                    state: s,
                };
                return (submit(w, h, w * 4, Source::Draw(&draw), pixels) == 0).then_some(1);
            }
            _ => return None,
        };
        // The upper nibble of a function name carries MTLFunctionType. Keep
        // the entire value as the key so a changed stage never aliases it.
        let stage = match &object {
            Object::Function(f) => match f.linked().function.info().stage {
                FunctionStage::Vertex => 1,
                FunctionStage::Fragment => 2,
                FunctionStage::Kernel => 3,
                FunctionStage::Extern => 4,
                FunctionStage::Visible => 5,
                FunctionStage::Intersection => 6,
                FunctionStage::Mesh => 7,
                FunctionStage::Object => 8,
                _ => return None,
            },
            _ => 0,
        };
        if self.serial >= (1 << 28) - 1 {
            return None;
        }
        self.serial += 1;
        let name = (stage << 28) | self.serial;
        self.objects.insert(name, object);
        Some(name)
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn wsm_reims_client_v1() -> *mut Mutex<Client> {
    Box::into_raw(Box::default())
}

/// # Safety
/// Pass the client exactly once, after all its commands have returned.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_close_v1(client: *mut Mutex<Client>) {
    if !client.is_null() {
        unsafe { drop(Box::from_raw(client)) }
    }
}

/// # Safety
/// The client must be live. Input and writable, tightly packed BGRA pixels
/// must be disjoint and valid for the duration of the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn wsm_reims_command_v1(
    client: *mut Mutex<Client>,
    op: u32,
    a: u32,
    b: u32,
    input: *const u8,
    len: u32,
    w: u32,
    h: u32,
    pixels: *mut u8,
) -> u32 {
    std::panic::catch_unwind(|| {
        if len > 16 * 1024 * 1024 || len != 0 && input.is_null() {
            return None;
        }
        let data = if len == 0 {
            &[][..]
        } else {
            unsafe { std::slice::from_raw_parts(input, len as usize) }
        };
        let output = if op == 4 {
            if pixels.is_null() {
                return None;
            }
            let size = layout(w, h, w.checked_mul(4)?)?;
            Some((w, h, unsafe {
                std::slice::from_raw_parts_mut(pixels, size)
            }))
        } else {
            None
        };
        unsafe { client.as_ref() }?
            .lock()
            .ok()?
            .command(op, a, b, data, output)
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

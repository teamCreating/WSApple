//! Synchronous BGRA8 drawing with per-client, typed Metal object names.
use super::*;
use metal2vulkan::library::FunctionStage;
use reims_vgpu_vulkan::{
    core::platform::{
        host_range::HostRange,
        resource::{FunctionConstant, Library, RenderPipeline, Texture},
        types::{MtlRegion, MtlScissorRect, MtlViewport, NsRange},
        values::{
            AttributeDesc, BufferLayoutDesc, ColorAttachmentDesc, FullRenderPipelineDesc,
            SamplerDesc, VertexDesc,
        },
    },
    rt_platform::{RtFunction, RtLibrary, RtRenderPipeline, RtSampler},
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
    sample_len: u32,
}
const _: () = assert!(size_of::<State>() == 104);

struct Sample {
    texture: RtObj<RtTexture>,
    sampler: RtObj<RtSampler>,
    index: u64,
}

impl Sample {
    fn decode(data: &[u8]) -> Option<Self> {
        let (header, pixels) = data.split_at_checked(80)?;
        let mut words = header
            .chunks_exact(4)
            .map(|b| u32::from_le_bytes(b.try_into().unwrap()));
        let [
            width,
            height,
            format,
            index,
            min,
            mag,
            mip,
            s,
            t,
            r,
            aniso,
            cmp,
            border,
            reduction,
            normalized,
            argument,
            average,
            lo,
            hi,
            bias,
        ]: [u32; 20] = std::array::from_fn(|_| words.next().unwrap());
        let (lo, hi, bias) = (f32::from_bits(lo), f32::from_bits(hi), f32::from_bits(bias));
        if !matches!(format, 70 | 80)
            || index >= 16
            || min > 1
            || mag > 1
            || mip > 2
            || s > 5
            || t > 5
            || r > 5
            || !(1..=16).contains(&aniso)
            || cmp > 7
            || border > 2
            || reduction > 2
            || normalized > 1
            || argument > 1
            || average > 1
            || !(lo >= 0. && hi >= lo)
            || !bias.is_finite()
            || layout(width, height, width.checked_mul(4)?)? != pixels.len()
        {
            return None;
        }
        let device = PLATFORM.get()?.system_default_device()?;
        let sampler = device
            .new_sampler_state(&SamplerDesc {
                min_filter: Some(min.into()),
                mag_filter: Some(mag.into()),
                mip_filter: Some(mip.into()),
                s_address_mode: Some(s.into()),
                t_address_mode: Some(t.into()),
                r_address_mode: Some(r.into()),
                max_anisotropy: Some(aniso.into()),
                compare_function: Some(cmp.into()),
                border_color: Some(border.into()),
                reduction_mode: Some(reduction.into()),
                normalized_coordinates: Some(normalized != 0),
                support_argument_buffers: Some(argument != 0),
                lod_average: Some(average != 0),
                lod_min_clamp: Some(lo),
                lod_max_clamp: Some(hi),
                lod_bias: Some(bias),
                ..Default::default()
            })
            .ok()??;
        // Sampling requires an indexed texture, unlike the render-only target.
        let desc = PLATFORM.get()?.texture_descriptor(&TextureDesc {
            pixel_format: format.into(),
            width: width.into(),
            height: height.into(),
            usage: 1,
            resource_options: Some(0),
            ..Default::default()
        });
        let texture = device.new_texture(OnFault::Return, &desc).ok()??;
        let region = MtlRegion::new(
            MtlOrigin::default(),
            MtlSize {
                width: width.into(),
                height: height.into(),
                depth: 1,
            },
        );
        texture
            .replace_region(
                region,
                0,
                0,
                HostRange::of_slice(pixels),
                u64::from(width) * 4,
                0,
            )
            .ok()?;
        Some(Self {
            texture,
            sampler,
            index: index.into(),
        })
    }
}

pub(super) struct Draw<'a> {
    pipeline: &'a RtObj<RtRenderPipeline>,
    vertex: Vec<(u64, RtObj<RtBuffer>)>,
    fragment: Vec<(u64, RtObj<RtBuffer>)>,
    sample: Option<&'a Sample>,
    samplers: [Option<&'a RtObj<RtSampler>>; 1],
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
        ]
        .into_iter()
        .flatten()
        .chain(self.vertex.iter().map(|(index, buf)| SetVertexBuffer {
            buffer: Some(buf),
            offset: 0,
            index: *index,
        }))
        .chain(self.fragment.iter().map(|(index, buf)| SetFragmentBuffer {
            buffer: Some(buf),
            offset: 0,
            index: *index,
        }))
        .chain(
            [
                self.sample.map(|s| SetFragmentTexture {
                    texture: Some(&s.texture),
                    index: s.index,
                }),
                self.sample.map(|s| SetFragmentSamplerStates {
                    samplers: &self.samplers,
                    range: NsRange::new(s.index, 1),
                }),
                Some(DrawPrimitives {
                    primitive_type: s.primitive.into(),
                    vertex_start: s.start.into(),
                    vertex_count: s.count.into(),
                }),
                Some(EndEncoding),
            ]
            .into_iter()
            .flatten(),
        )
    }
}

fn decode_constants(data: &[u8]) -> Option<Vec<FunctionConstant>> {
    const RECORD: usize = 8 + FunctionConstant::MAX_BYTES;
    if !data.len().is_multiple_of(RECORD) || data.len() > 65536 * RECORD {
        return None;
    }
    let mut seen = std::collections::BTreeSet::new();
    let mut values = Vec::with_capacity(data.len() / RECORD);
    for bytes in data.chunks_exact(RECORD) {
        let index = u32::from_le_bytes(bytes[..4].try_into().ok()?);
        let data_type = u32::from_le_bytes(bytes[4..8].try_into().ok()?);
        let size = FunctionConstant::size_of(data_type)?;
        if index > u16::MAX.into()
            || !seen.insert(index)
            || bytes[8 + size..].iter().any(|&b| b != 0)
        {
            return None;
        }
        values.push(FunctionConstant {
            index,
            data_type,
            value: bytes[8..].try_into().ok()?,
        });
    }
    Some(values)
}

fn pipeline_state(desc: &mut FullRenderPipelineDesc<'_, RtPlatform>, data: &[u8]) -> Option<()> {
    let mut color = ColorAttachmentDesc {
        pixel_format: 80,
        ..Default::default()
    };
    // Empty input is the original one-color pipeline request.
    if !data.is_empty() {
        let (header, inputs) = data.split_at_checked(44)?;
        let word = |b: &[u8]| u64::from(u32::from_le_bytes(b.try_into().unwrap()));
        let mut fields = header.chunks_exact(4).map(word);
        let [
            mask,
            blend,
            sr,
            dr,
            op,
            sa,
            da,
            alpha,
            depth,
            stencil,
            count,
        ]: [u64; 11] = std::array::from_fn(|_| fields.next().unwrap());
        if mask > 15
            || blend > 1
            || sr > 18
            || dr > 18
            || sa > 18
            || da > 18
            || op > 4
            || alpha > 4
            || !matches!(depth, 0 | 252 | 260)
            || !matches!(stencil, 0 | 260)
            || count > 31
            || inputs.len() != count as usize * 28
        {
            return None;
        }
        color.write_mask = mask;
        color.blending_enabled = blend != 0;
        color.source_rgb_blend_factor = sr;
        color.destination_rgb_blend_factor = dr;
        color.rgb_blend_operation = op;
        color.source_alpha_blend_factor = sa;
        color.destination_alpha_blend_factor = da;
        color.alpha_blend_operation = alpha;
        desc.depth_pixel_format = depth;
        desc.stencil_pixel_format = stencil;
        let mut vertex = VertexDesc::default();
        for input in inputs.chunks_exact(28) {
            let mut fields = input.chunks_exact(4).map(word);
            let [
                attribute_index,
                format,
                offset,
                buffer_index,
                stride,
                step_function,
                step_rate,
            ]: [u64; 7] = std::array::from_fn(|_| fields.next().unwrap());
            if attribute_index >= 31
                || buffer_index >= 31
                || format == 0
                || stride == 0
                || step_function > 2
                || vertex
                    .attributes
                    .iter()
                    .any(|a| a.attribute_index == attribute_index)
            {
                return None;
            }
            let layout = BufferLayoutDesc {
                buffer_index,
                stride,
                step_function,
                step_rate,
            };
            if let Some(prev) = vertex
                .layouts
                .iter()
                .find(|l| l.buffer_index == buffer_index)
            {
                if *prev != layout {
                    return None;
                }
            } else {
                vertex.layouts.push(layout);
            }
            vertex.attributes.push(AttributeDesc {
                attribute_index,
                format,
                offset,
                buffer_index,
            });
        }
        if count != 0 {
            desc.vertex_descriptor = Some(vertex);
        }
    }
    desc.colors.push((0, color));
    Some(())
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
            2 => {
                let Object::Library(lib) = self.objects.get(&a)? else {
                    return None;
                };
                // b == 0 preserves the original name-only request. Otherwise
                // the NUL-terminated name is followed by packed indexed values.
                let name_len = if b == 0 { data.len() } else { b as usize };
                if !(1..=1024).contains(&name_len) {
                    return None;
                }
                let name = std::str::from_utf8(data.get(..name_len)?).ok()?;
                if name.contains('\0') {
                    return None;
                }
                Object::Function(if b == 0 {
                    lib.new_function(on, name).ok()??
                } else {
                    let records = data.get(name_len..)?.strip_prefix(&[0])?;
                    let values = decode_constants(records)?;
                    lib.new_function_with_constants(on, name, &values).ok()??
                })
            }
            3 => {
                let Object::Function(vertex) = self.objects.get(&a)? else {
                    return None;
                };
                let Object::Function(fragment) = self.objects.get(&b)? else {
                    return None;
                };
                let mut desc = FullRenderPipelineDesc::new(vertex, Some(fragment));
                pipeline_state(&mut desc, data)?;
                let p = device.new_render_pipeline_state_full(&desc).ok()??;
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
                if s.primitive > 4
                    || !(1..=1_048_576).contains(&s.count)
                    || s.start.checked_add(s.count).is_none()
                    || b > 1
                    || (b == 0 && (s.vertex_len > 4096 || s.fragment_len > 4096))
                    || args.len()
                        != s.vertex_len as usize + s.fragment_len as usize + s.sample_len as usize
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
                let buffer = |bytes: &[u8]| -> Option<RtObj<RtBuffer>> {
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
                    Some(buf)
                };
                let bindings = |mut data: &[u8]| {
                    let mut buffers = Vec::new();
                    if b == 0 && !data.is_empty() {
                        buffers.push((0, buffer(data)?));
                    } else {
                        let mut next = 0;
                        while !data.is_empty() {
                            let (header, tail) = data.split_at_checked(8)?;
                            let index = u32::from_le_bytes(header[..4].try_into().ok()?);
                            let size = u32::from_le_bytes(header[4..].try_into().ok()?);
                            if index < next || index >= 31 || size == 0 {
                                return None;
                            }
                            let (bytes, rest) = tail.split_at_checked(size as usize)?;
                            buffers.push((u64::from(index), buffer(bytes)?));
                            next = index + 1;
                            data = rest;
                        }
                    }
                    Some(buffers)
                };
                let (vs, rest) = args.split_at(s.vertex_len as usize);
                let (fs, data) = rest.split_at(s.fragment_len as usize);
                let sample = if data.is_empty() {
                    None
                } else {
                    Some(Sample::decode(data)?)
                };
                let draw = Draw {
                    sample: sample.as_ref(),
                    samplers: [sample.as_ref().map(|s| &s.sampler)],
                    pipeline,
                    vertex: bindings(vs)?,
                    fragment: bindings(fs)?,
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

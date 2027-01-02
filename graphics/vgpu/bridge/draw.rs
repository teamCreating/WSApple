//! Ordered drawing with per-client typed Metal objects and bounded pass groups.
use super::*;
use metal2vulkan::library::FunctionStage;
use reims_vgpu_vulkan::{
    core::platform::{
        host_range::HostRange,
        resource::{ComputePipeline, FunctionConstant, Library, RenderPipeline, Texture},
        types::{MtlRegion, MtlScissorRect, MtlViewport, NsRange},
        values::{
            AttributeDesc, BufferLayoutDesc, ColorAttachmentDesc, DepthAttachmentSet,
            DepthStencilDesc, FullRenderPipelineDesc, SamplerDesc, StencilAttachmentSet,
            StencilDesc, VertexDesc,
        },
    },
    rt_platform::{RtComputePipeline, RtFunction, RtLibrary, RtRenderPipeline, RtSampler},
};
use std::collections::BTreeMap;
use std::sync::Arc;
mod compute;

// The runtime resolves Vulkan timestamps before its completion callbacks.
// A queued combined submission can finish after its host frame marker.
// The host tags that worker interval for the frame profiler.
fn profile_gpu(cb: &RtObj<reims_vgpu_vulkan::rt_platform::RtCommandBuffer>, kind: &'static str) {
    static ENABLED: OnceLock<bool> = OnceLock::new();
    if *ENABLED.get_or_init(|| std::env::var("IUWP_PROFILE_FRAMES").as_deref() == Ok("1")) {
        let _ = cb.add_completed_handler(OnFault::Return, Box::new(move |info| {
            if let Some((start, end)) = info.gpu_times_ns {
                eprintln!("\niNTGpuTime {kind} {}", end - start);
            }
        }));
    }
}

const SAMPLE_CHUNK: usize = 16 * 1024 * 1024;
const SAMPLE_CONTINUE: u32 = 1 << 31;

struct PendingSample {
    size: u32,
    descriptor: u32,
    length: usize,
    bytes: Vec<u8>,
}

enum Object {
    Upload(PendingSample),
    StageBuffer(Arc<RtObj<RtBuffer>>, usize),
    Library(RtObj<RtLibrary>),
    Function(RtObj<RtFunction>),
    Compute(RtObj<RtComputePipeline>),
    Pipeline(RtObj<RtRenderPipeline>, u64, u64),
    Attachment(RtObj<RtTexture>),
    ColorTarget(Arc<RtObj<RtTexture>>),
    Sampled(Arc<RtObj<RtTexture>>),
}

type RenderBuffer = RtObj<reims_vgpu_vulkan::rt_platform::RtCommandBuffer>;

// Bit 31 of the resident draw flags. The guest ends a group with an
// ordinary resident pass or an empty, zero-target barrier.
const CONTINUE_PASS: u32 = 1 << 31;

struct PassGroup {
    buffer: RenderBuffer,
    bytes: usize,
    passes: usize,
    // Identity only. Release always drains this group before dropping a handle.
    stage_reads: std::collections::BTreeSet<usize>,
}

#[derive(Default)]
pub struct Client {
    pub(super) fences: BTreeMap<u32, Arc<shared::Fence>>,
    // Keep the private backing for copy-on-write after direct presentation.
    private: BTreeMap<u32, Arc<RtObj<RtTexture>>>,
    group: Option<PassGroup>,
    objects: BTreeMap<u32, Object>,
    serial: u32,
    queue: Option<RtObj<RtQueue>>,
    upload: Option<(RtObj<RtBuffer>, usize)>,
    readback: Option<(RtObj<RtBuffer>, usize)>,
    // One-shot hint for a newly allocated, private BGRA drawable. Missing
    // the hint only costs an ordinary readback. Shared imports never set it.
    next_drawable: Option<u32>,
    // Only the last completed private drawable copy can own the staging bytes.
    staged_color: Option<u32>,
}

const RESIDENT_CLEAR_HEADER: usize = 32;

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
    texture: Arc<RtObj<RtTexture>>,
    sampler: Option<(u64, RtObj<RtSampler>)>,
    index: u64,
}

#[path = "compressed.rs"]
mod compressed;

impl Sample {
    fn decode(data: &[u8], objects: &BTreeMap<u32, Object>) -> Option<Self> {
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
        if index >= 16 {
            return None;
        }
        // Inline images use height. Handle bindings reuse that word for the
        // independent sampler slot, with zero retaining the original ABI.
        let (texture, slot) = if format == 0 && pixels.is_empty() {
            let texture = match objects.get(&width)? {
                Object::Sampled(texture) | Object::ColorTarget(texture) => Arc::clone(texture),
                _ => return None,
            };
            let slot = match height {
                0 => index,
                1..=16 => height - 1,
                17 => return Some(Self { texture, sampler: None, index: index.into() }),
                _ => return None,
            };
            (texture, slot)
        } else {
            (Arc::new(Self::upload(width, height, format, 1, pixels)?), index)
        };
        let (lo, hi, bias) = (f32::from_bits(lo), f32::from_bits(hi), f32::from_bits(bias));
        if min > 1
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
        Some(Self {
            texture,
            sampler: Some((slot.into(), sampler)),
            index: index.into(),
        })
    }

    fn texel_size(format: u32) -> Option<usize> {
        match format {
            1 | 10 => Some(1),       // A8, R8
            20 | 30 => Some(2),      // R16, RG8
            65 | 70 | 80 | 81 => Some(4), // RG16Float, RGBA8, BGRA8, BGRA8 sRGB
            115 => Some(8),          // RGBA16Float
            _ => None,
        }
    }

    fn byte_count(width: u32, height: u32, format: u32, levels: u32) -> Option<usize> {
        layout(width, height, width.checked_mul(4)?)?;
        if !(1..=width.max(height).ilog2() + 1).contains(&levels) {
            return None;
        }
        let dimensions = |l: u32| ((width >> l).max(1), (height >> l).max(1));
        if let Some(codec) = compressed::Codec::new(format) {
            let mut total = 0;
            for (w, h) in (0..levels).map(dimensions) {
                total += codec.size(w, h)?;
            }
            return (total <= 64 * 1024 * 1024).then_some(total);
        }
        let texels: usize = (0..levels)
            .map(|l| {
                let (w, h) = dimensions(l);
                (w * h) as usize
            })
            .sum();
        let bytes = texels.checked_mul(Self::texel_size(format)?)?;
        (bytes <= 64 * 1024 * 1024).then_some(bytes)
    }

    fn upload(
        width: u32,
        height: u32,
        format: u32,
        levels: u32,
        pixels: &[u8],
    ) -> Option<RtObj<RtTexture>> {
        if pixels.len() != Self::byte_count(width, height, format, levels)? {
            return None;
        }
        let dimensions = |l: u32| ((width >> l).max(1), (height >> l).max(1));
        let device = PLATFORM.get()?.system_default_device()?;
        // A8Unorm returns (0, 0, 0, a). Expand only on the host so the guest
        // sends one byte per texel even on adapters without native A8 support.
        let expanded;
        let (format, pixels) = if let Some(codec) = compressed::Codec::new(format) {
            expanded = codec.decode(width, height, levels, pixels)?;
            (codec.output(), expanded.as_slice())
        } else if format == 1 {
            expanded = pixels
                .iter()
                .flat_map(|&a| [0, 0, 0, a])
                .collect::<Vec<u8>>();
            (70, expanded.as_slice())
        } else {
            (format, pixels)
        };
        // Sampling requires an indexed texture, unlike the render-only target.
        let desc = PLATFORM.get()?.texture_descriptor(&TextureDesc {
            pixel_format: format.into(),
            width: width.into(),
            height: height.into(),
            mipmap_level_count: levels.into(),
            usage: 1,
            resource_options: Some(0),
            ..Default::default()
        });
        let texture = device.new_texture(OnFault::Return, &desc).ok()??;
        let stride = if format == 81 { 4 } else { Self::texel_size(format)? };
        let mut remaining = pixels;
        for l in 0..levels {
            let (w, h) = dimensions(l);
            let (level, rest) = remaining.split_at_checked((w * h) as usize * stride)?;
            remaining = rest;
            let region = MtlRegion::new(
                MtlOrigin::default(),
                MtlSize {
                    width: w.into(),
                    height: h.into(),
                    depth: 1,
                },
            );
            texture
                .replace_region(
                    region,
                    l.into(),
                    0,
                    HostRange::of_slice(level),
                    u64::from(w) * stride as u64,
                    0,
                )
                .ok()?;
        }
        Some(texture)
    }
}

#[derive(Clone, Copy, Default)]
#[repr(C)]
struct Face {
    enabled: u32,
    compare: u32,
    fail: u32,
    zfail: u32,
    pass: u32,
    read_mask: u32,
    write_mask: u32,
}
impl Face {
    fn decode(self) -> Option<Option<StencilDesc>> {
        if self.enabled > 1 || self.compare > 7 || self.fail > 7 || self.zfail > 7 || self.pass > 7
        {
            return None;
        }
        Some((self.enabled != 0).then_some(StencilDesc {
            stencil_compare_function: self.compare.into(),
            stencil_failure_operation: self.fail.into(),
            depth_failure_operation: self.zfail.into(),
            depth_stencil_pass_operation: self.pass.into(),
            read_mask: self.read_mask,
            write_mask: self.write_mask,
        }))
    }
}
#[derive(Clone, Copy, Default)]
#[repr(C)]
struct Raster {
    compare: u32,
    write: u32,
    front: Face,
    back: Face,
    cull: u32,
    winding: u32,
    front_ref: u32,
    back_ref: u32,
    handle: u32,
    format: u32,
    aspects: u32,
    clears: u32,
    z: f32,
    reference: u32,
    index_size: u32,
    instances: u32,
    base_vertex: i32,
    base_instance: u32,
    bias: f32,
    slope: f32,
    clamp: f32,
    fill: u32,
}
const _: () = assert!(size_of::<Raster>() == 136);
impl Raster {
    fn decode(version: u32, args: &[u8]) -> Option<(Self, &[u8])> {
        if version < 2 {
            return Some((
                Self {
                    compare: 7,
                    instances: 1,
                    ..Default::default()
                },
                args,
            ));
        }
        let (header, rest) = args.split_at_checked(size_of::<Self>())?;
        // SAFETY: the complete wire record contains only 32-bit numeric fields.
        let r = unsafe { header.as_ptr().cast::<Self>().read_unaligned() };
        if !matches!(version, 2 | 3)
            || r.compare > 7
            || r.write > 1
            || r.cull > 2
            || r.winding > 1
            || r.fill > 1
            || !matches!(r.index_size, 0 | 2 | 4)
            || !(1..=1048576).contains(&r.instances)
            || r.base_instance.checked_add(r.instances).is_none()
            || r.aspects > 3
            || r.clears & !r.aspects != 0
            || ![r.bias, r.slope, r.clamp, r.z]
                .into_iter()
                .all(f32::is_finite)
        {
            return None;
        }
        Some((r, rest))
    }
}

pub(super) struct Draw<'a> {
    pub(super) color_format: u64,
    sample_count: u64,
    raster: Raster,
    indices: Option<RtObj<RtBuffer>>,
    depth: Option<<RtPlatform as Platform>::DepthStencilState>,
    attachment: Option<&'a RtObj<RtTexture>>,
    pipeline: &'a RtObj<RtRenderPipeline>,
    vertex: Vec<(u64, Arc<RtObj<RtBuffer>>, u64)>,
    fragment: Vec<(u64, Arc<RtObj<RtBuffer>>, u64)>,
    samples: Vec<Sample>,
    state: State,
}

impl Draw<'_> {
    // Every draw explicitly sets raster state. Keep a pass open only when
    // all previously bound slots are overwritten and no new clear is needed.
    fn compatible(&self, next: &Self) -> bool {
        self.raster.aspects == next.raster.aspects
            && self.raster.handle == next.raster.handle
            && next.raster.clears == 0
            && self.vertex.iter().map(|v| v.0).eq(next.vertex.iter().map(|v| v.0))
            && self.fragment.iter().map(|v| v.0).eq(next.fragment.iter().map(|v| v.0))
            && self.samples.iter().map(Sample::slots).eq(next.samples.iter().map(Sample::slots))
    }

    fn attach(&self, pass: &<RtPlatform as Platform>::RenderPassDescriptor) {
        let r = self.raster;
        if r.aspects & 1 != 0 {
            pass.set_depth_attachment(&DepthAttachmentSet {
                texture: Some(self.attachment),
                load_action: Some(if r.clears & 1 != 0 { 2 } else { 1 }),
                store_action: Some(1),
                clear_depth: Some(r.z.into()),
                ..Default::default()
            });
        }
        if r.aspects & 2 != 0 {
            pass.set_stencil_attachment(&StencilAttachmentSet {
                texture: Some(self.attachment),
                load_action: Some(if r.clears & 2 != 0 { 2 } else { 1 }),
                store_action: Some(1),
                clear_stencil: Some(r.reference),
                ..Default::default()
            });
        }
    }
    fn samplers(&self) -> [Option<&RtObj<RtSampler>>; 16] {
        let mut slots = [None; 16];
        for s in &self.samples {
            if let Some((slot, sampler)) = &s.sampler {
                slots[*slot as usize] = Some(sampler);
            }
        }
        slots
    }
    fn commands<'a>(
        &'a self,
        samplers: &'a [Option<&'a RtObj<RtSampler>>; 16],
    ) -> impl Iterator<Item = RenderCmd<'a, RtPlatform>> {
        use RenderCmd::*;
        let s = self.state;
        let r = self.raster;
        [
            Some(SetRenderPipelineState {
                pipeline_state: Some(self.pipeline),
            }),
            Some(SetViewport {
                viewport: s.viewport,
            }),
            Some(SetScissorRect { rect: s.scissor }),
            Some(SetCullMode {
                cull_mode: r.cull.into(),
            }),
            Some(SetFrontFacingWinding {
                front_facing_winding: r.winding.into(),
            }),
            Some(SetTriangleFillMode {
                fill_mode: r.fill.into(),
            }),
            Some(SetDepthBias {
                depth_bias: r.bias,
                slope_scale: r.slope,
                clamp: r.clamp,
            }),
            self.depth.as_ref().map(|d| SetDepthStencilState {
                depth_stencil_state: Some(d),
            }),
            (r.aspects & 2 != 0).then_some(SetStencilFrontReferenceValue {
                front_reference_value: r.front_ref,
                back_reference_value: r.back_ref,
            }),
        ]
        .into_iter()
        .flatten()
        .chain(
            self.vertex
                .iter()
                .map(|(index, buf, offset)| SetVertexBuffer {
                    buffer: Some(buf.as_ref()),
                    offset: *offset,
                    index: *index,
                }),
        )
        .chain(
            self.fragment
                .iter()
                .map(|(index, buf, offset)| SetFragmentBuffer {
                    buffer: Some(buf.as_ref()),
                    offset: *offset,
                    index: *index,
                }),
        )
        .chain(self.samples.iter().map(|s| SetFragmentTexture {
            texture: Some(s.texture.as_ref()),
            index: s.index,
        }))
        .chain(samplers.iter().enumerate().filter_map(|(i, sampler)| {
            sampler.map(|_| SetFragmentSamplerStates {
                samplers: std::slice::from_ref(sampler),
                range: NsRange::new(i as u64, 1),
            })
        }))
        .chain(std::iter::once(if let Some(indices) = &self.indices {
            DrawIndexedPrimitivesBase {
                primitive_type: s.primitive.into(),
                index_count: s.count.into(),
                index_type: u64::from(r.index_size == 4),
                index_buffer: indices,
                index_buffer_offset: 0,
                instance_count: r.instances.into(),
                base_vertex: r.base_vertex.into(),
                base_instance: r.base_instance.into(),
            }
        } else {
            DrawPrimitivesBase {
                primitive_type: s.primitive.into(),
                vertex_start: s.start.into(),
                vertex_count: s.count.into(),
                instance_count: r.instances.into(),
                base_instance: r.base_instance.into(),
            }
        }))
    }
}

impl Sample {
    fn slots(&self) -> (u64, Option<u64>) {
        (self.index, self.sampler.as_ref().map(|s| s.0))
    }
}

// Shared by resident and readback targets. Never reorder draws or carry a
// stale binding across a pipeline change with a different binding layout.
pub(super) fn encode_passes(
    cb: &RtObj<reims_vgpu_vulkan::rt_platform::RtCommandBuffer>,
    target: &RtObj<RtTexture>,
    resolve: Option<&RtObj<RtTexture>>,
    draws: &[Draw<'_>],
    load: u64,
    clear: Option<ClearColor>,
) -> Result<(), i32> {
    let on = OnFault::Return;
    let platform = PLATFORM.get().ok_or(2)?;
    let mut groups = draws.chunk_by(Draw::compatible).peekable();
    let mut first = true;
    while let Some(group) = groups.next() {
        // Splitting a pass to drop stale bindings must preserve the original
        // samples. Resolve only once, after its final draw.
        let finish = resolve.is_some() && groups.peek().is_none();
        let pass = platform.new_render_pass_descriptor();
        pass.set_color_attachment(
            on,
            0,
            &ColorAttachmentSet {
                texture: Some(Some(target)),
                load_action: Some(if first { load } else { 1 }),
                store_action: Some(if finish { 2 } else { 1 }),
                resolve_texture: finish.then_some(resolve),
                clear_color: if first { clear } else { None },
                ..Default::default()
            },
        )
        .map_err(|_| 13)?;
        group[0].attach(&pass);
        first = false;
        let render = cb.render_encoder(on, &pass).ok().flatten().ok_or(14)?;
        for draw in group {
            let samplers = draw.samplers();
            for command in draw.commands(&samplers) {
                if !render.encode(on, command).is_ok_and(|r| r.recorded()) {
                    return Err(15);
                }
            }
        }
        if !render.encode(on, RenderCmd::EndEncoding).is_ok_and(|r| r.recorded()) {
            return Err(15);
        }
    }
    Ok(())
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

fn pipeline_state(desc: &mut FullRenderPipelineDesc<'_, RtPlatform>, data: &[u8]) -> Option<u64> {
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
            || !matches!(depth, 0 | 250 | 252 | 260)
            || !matches!(stencil, 0 | 253 | 260)
            || count > 31
        {
            return None;
        }
        // Legacy descriptors have no format word and always used BGRA8.
        let inputs = if inputs.len() == count as usize * 28 {
            inputs
        } else {
            let (format, attrs) = inputs.split_at_checked(4)?;
            color.pixel_format = word(format);
            if !matches!(color.pixel_format, 65 | 70 | 80 | 81 | 115) {
                return None;
            }
            // A multisample descriptor adds one word after the format. Keep
            // both previous layouts byte-compatible for single-sample draws.
            if attrs.len() == count as usize * 28 {
                attrs
            } else {
                let (samples, attrs) = attrs.split_at_checked(4)?;
                desc.raster_sample_count = word(samples);
                if !matches!(desc.raster_sample_count, 2 | 4)
                    || attrs.len() != count as usize * 28
                {
                    return None;
                }
                attrs
            }
        };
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
    let format = color.pixel_format;
    desc.colors.push((0, color));
    Some(format)
}

impl Client {
    pub(super) fn scanout_texture(&self, id: u32, w: u32, h: u32) -> Option<Arc<RtObj<RtTexture>>> {
        let Object::ColorTarget(texture) = self.objects.get(&id)? else {
            return None;
        };
        (texture.pixel_format() == 80
            && texture.width() == u64::from(w)
            && texture.height() == u64::from(h))
        .then(|| Arc::clone(texture))
    }

    pub(super) fn reusable(&self, id: u32) -> bool {
        matches!(self.objects.get(&id), Some(Object::ColorTarget(t)) if Arc::strong_count(t) == 1)
    }

    fn finish_render(&mut self, cb: RenderBuffer, kind: &'static str, signal: Option<&shared::Signal>) -> Option<()> {
        let on = OnFault::Return;
        profile_gpu(&cb, kind);
        cb.commit(on).ok()?;
        cb.wait_until_completed(on).ok()?;
        if cb.status() != CommandBufferStatus::COMPLETED {
            eprintln!("reims-vgpu resident command buffer error {:?}", cb.error());
            self.queue = None;
            return None;
        }
        // Scheduled means the buffer joined a batch, not that vkQueueSubmit
        // has run. A separate signal on the same queue can overtake the batch.
        // Publish only successful draws from the worker's existing completion
        // point. A failed signal still falls back to the worker result.
        if let Some(signal) = signal {
            let _ = signal.submit(kind == "direct");
        }
        Some(())
    }

    fn flush_group(&mut self) -> Option<()> {
        if let Some(group) = self.group.take() {
            self.finish_render(group.buffer, "render", None)?;
        }
        Some(())
    }

    pub(super) fn copy_scanout(
        &mut self,
        id: u32,
        destination: &RtObj<RtTexture>,
        w: u32,
        h: u32,
    ) -> Option<()> {
        self.flush_group()?;
        let source = self.scanout_texture(id, w, h)?;
        let on = OnFault::Return;
        if self.queue.is_none() {
            self.queue = Some(PLATFORM.get()?.system_default_device()?.new_command_queue()?);
        }
        let cb = self.queue.as_ref()?.command_buffer(on).ok()??;
        Self::encode_scanout(&cb, source.as_ref(), destination, w, h)?;
        profile_gpu(&cb, "copy");
        cb.commit(on).ok()?;
        cb.wait_until_completed(on).ok()?;
        (cb.status() == CommandBufferStatus::COMPLETED).then_some(())
    }

    fn encode_scanout(
        cb: &RtObj<reims_vgpu_vulkan::rt_platform::RtCommandBuffer>,
        source: &RtObj<RtTexture>,
        destination: &RtObj<RtTexture>,
        w: u32,
        h: u32,
    ) -> Option<()> {
        let on = OnFault::Return;
        let enc = cb.blit_encoder(on).ok()??;
        let copy = BlitCmd::CopyTextureRegion {
            source_texture: source,
            source_slice: 0,
            source_level: 0,
            source_origin: MtlOrigin::default(),
            source_size: MtlSize::new(w.into(), h.into(), 1),
            destination_texture: destination,
            destination_slice: 0,
            destination_level: 0,
            destination_origin: MtlOrigin::default(),
        };
        for cmd in [copy, BlitCmd::EndEncoding] {
            if !enc.encode(on, cmd).ok()?.recorded() {
                return None;
            }
        }
        Some(())
    }

    pub(super) fn register_shared(
        &mut self,
        handle: std::os::windows::io::BorrowedHandle<'_>,
        width: u32,
        height: u32,
        fence: Option<Arc<shared::Fence>>,
        srgb: bool,
    ) -> Option<u32> {
        if self.objects.len() >= 4096 || self.serial >= (1 << 28) - 1 {
            return None;
        }
        let texture = shared::import_texture(handle, width, height, fence.is_some(), srgb)?;
        self.serial += 1;
        let name = self.serial;
        if let Some(fence) = fence { self.fences.insert(name, fence); }
        self.objects.insert(name, Object::ColorTarget(Arc::new(texture)));
        Some(name)
    }

    pub(super) fn command(
        &mut self,
        op: u32,
        a: u32,
        b: u32,
        data: &[u8],
        output: Option<(u32, u32, &mut [u8])>,
        scanout: Option<&shared::Scanout>,
    ) -> Option<u32> {
        // Encoders in a group share one command buffer. Never let a CPU
        // mutation or readback race recorded work. Allocating a fresh object
        // does not change any previously bound resource.
        if let Some(group) = &self.group {
            let update = op == 10 && a != 0 && matches!(self.objects.get(&a),
                Some(Object::StageBuffer(buf, _)) if group.stage_reads.contains(&(Arc::as_ptr(buf) as usize)));
            if matches!(op, 4 | 5 | 7 | 8 | 17) || update || group.passes >= 32
                || group.bytes + data.len() > SAMPLE_CHUNK
            {
                self.flush_group()?;
            }
        }
        if op == 12 && a == 0 && b == CONTINUE_PASS && data.is_empty() && scanout.is_none() {
            self.flush_group()?;
            return Some(1);
        }
        if matches!(op, 5 | 8 | 12) && self.staged_color == Some(a) {
            self.staged_color = None;
        }
        if op == 5 {
            if self.next_drawable == Some(a) {
                self.next_drawable = None;
            }
            self.fences.remove(&a);
            self.private.remove(&a);
            self.objects.remove(&a)?;
            return Some(1);
        }
        // A previously published target may still be on the D3D12 queue.
        // Rebind its private backing before any mutation. Only LOAD needs
        // the previous pixels. Full uploads and clears overwrite them.
        if matches!(op, 8 | 12) {
            if let Some(private) = self.private.get(&a).cloned() {
                if op == 12 && b & 0xff == 1 {
                    self.copy_scanout(a, &private, private.width() as u32, private.height() as u32)?;
                }
                self.objects.insert(a, Object::ColorTarget(private));
                self.private.remove(&a);
            }
        }
        // Only a completed upload can be sampled. Each client owns its handles,
        // so independent queues can interleave chunks without sharing a cursor.
        if op == 9 && b & SAMPLE_CONTINUE != 0 {
            let slot = self.objects.get_mut(&a)?;
            let Object::Upload(p) = slot else { return None };
            if (b & !SAMPLE_CONTINUE) as usize != p.bytes.len()
                || data.len() != (p.length - p.bytes.len()).min(SAMPLE_CHUNK)
            {
                return None;
            }
            p.bytes.extend_from_slice(data);
            if p.bytes.len() == p.length {
                *slot = Object::Sampled(Arc::new(Sample::upload(
                    p.size & 0xffff,
                    p.size >> 16,
                    p.descriptor & 0xffff,
                    p.descriptor >> 16,
                    &p.bytes,
                )?));
            }
            return Some(a);
        }
        if op == 17 {
            let Object::Compute(state) = self.objects.get(&a)? else { return None; };
            return compute::dispatch(state, &mut self.queue, b, data, output?.2);
        }
        if op == 11 && b != 0 && data.is_empty() {
            let Object::Compute(state) = self.objects.get(&a)? else {
                return None;
            };
            let value = match b {
                1 => state.max_total_threads_per_threadgroup(),
                2 => state.thread_execution_width(),
                3 => state.static_threadgroup_memory_length(),
                4..=7 => u64::from(compute::masks(state)?[(b - 4) as usize]),
                _ => return None,
            };
            // Reserve zero for a rejected query, including stale handles.
            return u32::try_from(value).ok()?.checked_add(1);
        }
        if op == 11 && b == 0 && data.is_empty() {
            let Object::Pipeline(p, ..) = self.objects.get(&a)? else {
                return None;
            };
            // Bit 16 distinguishes an empty interface from a failed query.
            let mut mask = 1 << 16;
            for (slot, _) in p
                .rt()
                .texture_accesses(metal2vulkan::pipeline::Stage::Fragment)
            {
                if slot >= 16 {
                    return None;
                }
                mask |= 1 << slot;
            }
            return Some(mask);
        }
        if !matches!(op, 4 | 7 | 8 | 12) && !(op == 10 && a != 0) && self.objects.len() >= 4096 {
            return None;
        }
        if op == 10 && a != 0 {
            if data.is_empty() {
                return None;
            }
            let Object::StageBuffer(buf, cap) = self.objects.get(&a)? else {
                return None;
            };
            let offset = usize::try_from(b).ok()?;
            if offset.checked_add(data.len())? > *cap {
                return None;
            }
            // SAFETY: the group barrier above completed all reads of this
            // buffer. The client lock serializes updates and submissions.
            unsafe {
                std::ptr::copy_nonoverlapping(
                    data.as_ptr(),
                    buf.contents().as_ptr::<u8>().add(offset),
                    data.len(),
                );
            }
            return Some(a);
        }
        let device = PLATFORM
            .get_or_init(RtPlatform::new)
            .system_default_device()?;
        let on = OnFault::Return;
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
        fn unpack_readback(
            buf: &RtObj<RtBuffer>,
            len: usize,
            pitch: usize,
            row: usize,
            bytes: &mut [u8],
        ) {
            // SAFETY: both callers hold the client lock and checked completion
            // of the copy into this staging allocation of at least len bytes.
            let src = unsafe { std::slice::from_raw_parts(buf.contents().as_ptr::<u8>(), len) };
            let used = len / pitch * row;
            if pitch == row {
                bytes[..used].copy_from_slice(src);
            } else {
                for (s, d) in src.chunks_exact(pitch).zip(bytes.chunks_exact_mut(row)) {
                    d.copy_from_slice(&s[..row]);
                }
            }
            bytes[used..].fill(0);
        }
        fn staging<'a>(
            device: &<RtPlatform as Platform>::Device,
            slot: &'a mut Option<(RtObj<RtBuffer>, usize)>,
            len: usize,
        ) -> Option<&'a RtObj<RtBuffer>> {
            if slot.as_ref().is_none_or(|(_, cap)| *cap < len) {
                let buf = device
                    .new_buffer_of_length(OnFault::Return, len as u64, 0)
                    .ok()??;
                *slot = Some((buf, len));
            }
            slot.as_ref().map(|(buf, _)| buf)
        }
        fn queue_of<'a>(
            device: &<RtPlatform as Platform>::Device,
            slot: &'a mut Option<RtObj<RtQueue>>,
        ) -> Option<&'a RtObj<RtQueue>> {
            if slot.is_none() {
                *slot = Some(device.new_command_queue()?);
            }
            slot.as_ref()
        }
        let decode_draws = |a: u32, b: u32, data: &[u8], w: u32, h: u32| -> Option<Vec<Draw<'_>>> {
            // V4 carries a bounded sequence of length-prefixed V3 draws.
            // Validate every record before submitting the first command.
            let mut records = Vec::new();
            if b == 4 {
                if !(1..=128).contains(&a) {
                    return None;
                }
                let mut tail = data;
                for _ in 0..a {
                    let (header, rest) = tail.split_at_checked(8)?;
                    let id = u32::from_le_bytes(header[..4].try_into().ok()?);
                    let len = u32::from_le_bytes(header[4..].try_into().ok()?);
                    let (body, rest) = rest.split_at_checked(len as usize)?;
                    records.push((id, 3, body));
                    tail = rest;
                }
                if !tail.is_empty() {
                    return None;
                }
            } else {
                records.push((a, b, data));
            }
            let mut draws = Vec::with_capacity(records.len());
            for (a, b, data) in records {
                let Object::Pipeline(pipeline, format, samples_per_pixel) = self.objects.get(&a)?
                else {
                    return None;
                };
                let (header, args) = data.split_at_checked(size_of::<State>())?;
                // SAFETY: State has only integer and floating fields, and header has exactly its size.
                let s = unsafe { header.as_ptr().cast::<State>().read_unaligned() };
                let (raster, args) = Raster::decode(b, args)?;
                let v = s.viewport;
                let r = s.scissor;
                if s.primitive > 4
                    || !(1..=1_048_576).contains(&s.count)
                    || s.start.checked_add(s.count).is_none()
                    || (b == 0 && (s.vertex_len > 4096 || s.fragment_len > 4096))
                    || args.len()
                        != s.vertex_len as usize
                            + s.fragment_len as usize
                            + s.sample_len as usize
                            + (raster.index_size * s.count) as usize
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
                let bindings = |mut data: &[u8]| {
                    let mut buffers = Vec::new();
                    if b == 0 && !data.is_empty() {
                        buffers.push((0, Arc::new(buffer(data)?), 0));
                    } else {
                        let mut next = 0;
                        while !data.is_empty() {
                            let (header, tail) = data.split_at_checked(8)?;
                            let index = u32::from_le_bytes(header[..4].try_into().ok()?);
                            let size = u32::from_le_bytes(header[4..].try_into().ok()?);
                            if index < next || index >= 31 {
                                return None;
                            }
                            next = index + 1;
                            if size == 0 {
                                // Version 3 reserves zero length for a handle and byte offset.
                                if b != 3 {
                                    return None;
                                }
                                let (reference, rest) = tail.split_at_checked(8)?;
                                let handle = u32::from_le_bytes(reference[..4].try_into().ok()?);
                                let offset = u32::from_le_bytes(reference[4..].try_into().ok()?);
                                let Object::StageBuffer(buf, len) = self.objects.get(&handle)?
                                else {
                                    return None;
                                };
                                if offset as usize >= *len {
                                    return None;
                                }
                                buffers.push((
                                    u64::from(index),
                                    Arc::clone(buf),
                                    u64::from(offset),
                                ));
                                data = rest;
                            } else {
                                let (bytes, rest) = tail.split_at_checked(size as usize)?;
                                buffers.push((u64::from(index), Arc::new(buffer(bytes)?), 0));
                                data = rest;
                            }
                        }
                    }
                    Some(buffers)
                };
                let (vs, rest) = args.split_at(s.vertex_len as usize);
                let (fs, rest) = rest.split_at(s.fragment_len as usize);
                let (data, indices) = rest.split_at(s.sample_len as usize);
                let (attachment, depth) = if raster.aspects == 0 {
                    (None, None)
                } else {
                    let Object::Attachment(tex) = self.objects.get(&raster.handle)? else {
                        return None;
                    };
                    if tex.width() != u64::from(w)
                        || tex.sample_count() != *samples_per_pixel
                        || tex.height() != u64::from(h)
                        || tex.pixel_format() != u64::from(raster.format)
                        || (raster.aspects & 2 != 0 && !matches!(raster.format, 253 | 260))
                        || (raster.aspects & 1 != 0 && raster.format == 253)
                    {
                        return None;
                    }
                    let desc = DepthStencilDesc {
                        depth_compare_function: Some(raster.compare.into()),
                        depth_write_enabled: Some(raster.write != 0),
                        front: raster.front.decode()?,
                        back: raster.back.decode()?,
                    };
                    (
                        Some(tex),
                        Some(device.new_depth_stencil_state(&desc).ok()??),
                    )
                };
                let mut samples = Vec::new();
                // Legacy inline images have a nonzero format. Only handle
                // records have a fixed size and can appear in a sequence.
                if !data.is_empty() {
                    if data.get(8..12)? != [0; 4] {
                        samples.push(Sample::decode(data, &self.objects)?);
                    } else {
                        if data.len() > 16 * 80 || !data.len().is_multiple_of(80) {
                            return None;
                        }
                        let mut next = 0;
                        for record in data.chunks_exact(80) {
                            let binding = Sample::decode(record, &self.objects)?;
                            if binding.index < next {
                                return None;
                            }
                            next = binding.index + 1;
                            samples.push(binding);
                        }
                    }
                }
                let draw = Draw {
                    color_format: *format,
                    sample_count: *samples_per_pixel,
                    raster,
                    attachment,
                    depth,
                    indices: if indices.is_empty() {
                        None
                    } else {
                        Some(buffer(indices)?)
                    },
                    samples,
                    pipeline,
                    vertex: bindings(vs)?,
                    fragment: bindings(fs)?,
                    state: s,
                };
                if draws.first().is_some_and(|d: &Draw| {
                    d.color_format != *format || d.sample_count != *samples_per_pixel
                }) {
                    return None;
                }
                draws.push(draw);
            }
            Some(draws)
        };
        let object = match op {
            10 if !data.is_empty() && a == 0 && b == 0 => {
                Object::StageBuffer(Arc::new(buffer(data)?), data.len())
            }
            9 => {
                let (w, h, format, levels) = (a & 0xffff, a >> 16, b & 0xffff, b >> 16);
                let length = Sample::byte_count(w, h, format, levels)?;
                if length <= SAMPLE_CHUNK {
                    Object::Sampled(Arc::new(Sample::upload(w, h, format, levels, data)?))
                } else {
                    if data.len() != SAMPLE_CHUNK {
                        return None;
                    }
                    let pending: usize = self
                        .objects
                        .values()
                        .filter_map(|o| match o {
                            Object::Upload(p) => Some(p.length),
                            _ => None,
                        })
                        .sum();
                    if pending + length > 256 * 1024 * 1024 {
                        return None;
                    }
                    let mut bytes = Vec::new();
                    bytes.try_reserve_exact(length).ok()?;
                    bytes.extend_from_slice(data);
                    Object::Upload(PendingSample {
                        size: a,
                        descriptor: b,
                        length,
                        bytes,
                    })
                }
            }
            6 if matches!(a, 65 | 70 | 80 | 81 | 115) && data.len() == 8 => {
                let w = u32::from_le_bytes(data[..4].try_into().ok()?);
                let h = u32::from_le_bytes(data[4..].try_into().ok()?);
                let len = layout(w, h, w.checked_mul(Sample::texel_size(a)? as u32)?)?;
                if a == 115 && (b != 0 || len > 64 << 20) {
                    return None;
                }
                // Usage 5 (ShaderRead | RenderTarget) allocates an indexed texture
                // that can be rendered into, blitted to/from, and sampled directly.
                let desc = PLATFORM.get()?.texture_descriptor(&TextureDesc {
                    pixel_format: a.into(),
                    width: w.into(),
                    height: h.into(),
                    mipmap_level_count: 1,
                    usage: 5,
                    resource_options: Some(0x20),
                    ..Default::default()
                });
                Object::ColorTarget(Arc::new(device.new_texture(on, &desc).ok()??))
            }
            6 if matches!(a, 250 | 252 | 253 | 260) && matches!(data.len(), 8 | 12) => {
                if a == 253 && data.len() != 8 {
                    return None;
                }
                let w = u32::from_le_bytes(data[..4].try_into().ok()?);
                let h = u32::from_le_bytes(data[4..8].try_into().ok()?);
                let samples = if data.len() == 12 {
                    let n = u32::from_le_bytes(data[8..].try_into().ok()?);
                    if !matches!(n, 2 | 4) {
                        return None;
                    }
                    n
                } else {
                    1
                };
                let bytes = if samples > 1 && a == 260 { 8 } else { 4 };
                layout(w, h, w.checked_mul(samples * bytes)?)?;
                Object::Attachment(device.new_texture_for_views(&TextureDesc {
                    texture_type: if samples == 1 { 2 } else { 4 },
                    sample_count: samples.into(),
                    pixel_format: a.into(),
                    width: w.into(),
                    height: h.into(),
                    usage: 4,
                    resource_options: Some(0x20),
                    ..Default::default()
                })?)
            }
            7 | 8 if data.is_empty() => {
                let (w, h, bytes) = output?;
                let (tex, is_color) = match self.objects.get(&a)? {
                    Object::Attachment(tex) => {
                        if tex.sample_count() != 1
                            || !matches!((tex.pixel_format(), b), (252 | 253, 0) | (260, 1 | 2))
                        {
                            return None;
                        }
                        (tex, false)
                    }
                    Object::ColorTarget(tex) => {
                        if !matches!((tex.pixel_format(), b), (65 | 70 | 80 | 81, 0) | (115, 115)) {
                            return None;
                        }
                        (tex.as_ref(), true)
                    }
                    _ => return None,
                };
                // The channel measures payloads in 32-bit words. A half-float
                // texel needs two. Reconstruct the real extent from the object.
                let (tw, th) = (tex.width() as u32, tex.height() as u32);
                let packed = if b != 115 {
                    (tw, th)
                } else if tw <= 8192 {
                    (tw * 2, th)
                } else {
                    (tw, th * 2)
                };
                if packed != (w, h) {
                    return None;
                }
                let (w, h) = (tw, th);
                let row = w as usize * match (tex.pixel_format(), b) {
                    (253, _) | (_, 2) => 1,
                    (_, 115) => 8,
                    _ => 4,
                };
                let pitch = row.next_multiple_of(256);
                let len = pitch * h as usize;
                if op == 7 && self.staged_color.take() == Some(a) {
                    let (buf, capacity) = self.readback.as_ref()?;
                    if !is_color || *capacity < len {
                        return None;
                    }
                    unpack_readback(buf, len, pitch, row, bytes);
                    return Some(1);
                }
                let buf = staging(
                    &device,
                    if op == 8 {
                        &mut self.upload
                    } else {
                        &mut self.readback
                    },
                    len,
                )?;
                let queue = queue_of(&device, &mut self.queue)?;
                let cb = queue.command_buffer(on).ok()??;
                let enc = cb.blit_encoder(on).ok()??;
                let size = MtlSize::new(w.into(), h.into(), 1);
                let copy = if op == 8 {
                    // SAFETY: the staging buffer is owned exclusively by this locked Client.
                    let dst = unsafe {
                        std::slice::from_raw_parts_mut(buf.contents().as_ptr::<u8>(), len)
                    };
                    for (src, d) in bytes.chunks_exact(row).zip(dst.chunks_exact_mut(pitch)) {
                        d[..row].copy_from_slice(src);
                    }
                    if is_color {
                        BlitCmd::CopyBufferToTexture {
                            source_buffer: buf,
                            source_offset: 0,
                            source_bytes_per_row: pitch as u64,
                            source_bytes_per_image: len as u64,
                            source_size: size,
                            destination_texture: tex,
                            destination_slice: 0,
                            destination_level: 0,
                            destination_origin: MtlOrigin::default(),
                        }
                    } else {
                        BlitCmd::CopyBufferToTextureOptions {
                            source_buffer: Some(buf),
                            source_offset: 0,
                            source_bytes_per_row: pitch as u64,
                            source_bytes_per_image: len as u64,
                            source_size: size,
                            destination_texture: Some(tex),
                            destination_slice: 0,
                            destination_level: 0,
                            destination_origin: MtlOrigin::default(),
                            options: b.into(),
                        }
                    }
                } else if is_color {
                    BlitCmd::CopyTextureToBuffer {
                        source_texture: tex,
                        source_slice: 0,
                        source_level: 0,
                        source_origin: MtlOrigin::default(),
                        source_size: size,
                        destination_buffer: buf,
                        destination_offset: 0,
                        destination_bytes_per_row: pitch as u64,
                        destination_bytes_per_image: len as u64,
                    }
                } else {
                    BlitCmd::CopyTextureToBufferOptions {
                        source_texture: Some(tex),
                        source_slice: 0,
                        source_level: 0,
                        source_origin: MtlOrigin::default(),
                        source_size: size,
                        destination_buffer: Some(buf),
                        destination_offset: 0,
                        destination_bytes_per_row: pitch as u64,
                        destination_bytes_per_image: len as u64,
                        options: b.into(),
                    }
                };
                for cmd in [copy, BlitCmd::EndEncoding] {
                    if !enc.encode(on, cmd).ok()?.recorded() {
                        return None;
                    }
                }
                cb.commit(on).ok()?;
                cb.wait_until_completed(on).ok()?;
                let completed = cb.status() == CommandBufferStatus::COMPLETED;
                drop(enc);
                drop(cb);
                if !completed {
                    self.queue = None;
                    return None;
                }
                if op == 7 {
                    unpack_readback(buf, len, pitch, row, bytes);
                }
                return Some(1);
            }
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
            3 if b == 0 && data.is_empty() => {
                let Object::Function(kernel) = self.objects.get(&a)? else {
                    return None;
                };
                if !matches!(kernel.linked().function.info().stage, FunctionStage::Kernel) {
                    return None;
                }
                let state = device.new_compute_pipeline_state_for_function(Some(kernel)).ok()??;
                state.finish().ok()?;
                Object::Compute(state)
            }
            3 => {
                let Object::Function(vertex) = self.objects.get(&a)? else {
                    return None;
                };
                let Object::Function(fragment) = self.objects.get(&b)? else {
                    return None;
                };
                let mut desc = FullRenderPipelineDesc::new(vertex, Some(fragment));
                let format = pipeline_state(&mut desc, data)?;
                let p = device.new_render_pipeline_state_full(&desc).ok()??;
                p.finish().ok()?;
                Object::Pipeline(p, format, desc.raster_sample_count)
            }
            4 => {
                let (w, h, pixels) = output?;
                let draws = decode_draws(a, b, data, w, h)?;
                if draws.iter().any(|d| !matches!(d.color_format, 70 | 80) || d.sample_count != 1) {
                    return None;
                }
                return (submit(w, h, w * 4, Source::Draws(&draws), pixels) == 0).then_some(1);
            }
            12 => {
                let load_action = b & 0xff;
                let append = b & CONTINUE_PASS != 0;
                let draw_count = (b & !CONTINUE_PASS) >> 8;
                if load_action > 2 || draw_count > 128 {
                    return None;
                }
                let (header, rest) = data.split_at_checked(RESIDENT_CLEAR_HEADER)?;
                let clear = if load_action == 2 {
                    let red = f64::from_le_bytes(header[0..8].try_into().ok()?);
                    let green = f64::from_le_bytes(header[8..16].try_into().ok()?);
                    let blue = f64::from_le_bytes(header[16..24].try_into().ok()?);
                    let alpha = f64::from_le_bytes(header[24..32].try_into().ok()?);
                    if ![red, green, blue, alpha].into_iter().all(f64::is_finite) {
                        return None;
                    }
                    Some(ClearColor {
                        red,
                        green,
                        blue,
                        alpha,
                    })
                } else {
                    None
                };
                let Object::ColorTarget(target) = self.objects.get(&a)? else {
                    return None;
                };
                let target_format = target.pixel_format();
                if scanout.is_some() && target_format != 80 {
                    return None;
                }
                let target_w = u32::try_from(target.width()).ok()?;
                let target_h = u32::try_from(target.height()).ok()?;
                let draws = if draw_count == 0 {
                    if !rest.is_empty() {
                        return None;
                    }
                    Vec::new()
                } else {
                    decode_draws(draw_count, 4, rest, target_w, target_h)?
                };
                if draws.iter().any(|d| {
                    d.color_format != target_format
                        || d.samples
                            .iter()
                            .any(|s| Arc::ptr_eq(&s.texture, target))
                }) {
                    return None;
                }
                if draws.is_empty() && clear.is_none() {
                    if let Some(dst) = scanout {
                        self.copy_scanout(a, &dst.dst, target_w, target_h)?;
                    } else if !append {
                        self.flush_group()?;
                    }
                    return Some(1);
                }
                let direct = scanout.filter(|s| load_action != 1 && s.signal.is_some());
                let target = direct.map_or(target, |s| &s.dst);
                let msaa = if let Some(draw) = draws.first().filter(|d| d.sample_count > 1) {
                    // This command carries a resolve destination, never an
                    // existing multisample image that could be loaded.
                    if load_action == 1 {
                        return None;
                    }
                    let stride = target_w.checked_mul(if target_format == 115 { 8 } else { 4 })?;
                    layout(target_w, target_h, stride.checked_mul(draw.sample_count as u32)?)?;
                    Some(device.new_texture_for_views(&TextureDesc {
                        texture_type: 4,
                        sample_count: draw.sample_count,
                        pixel_format: target_format,
                        width: target.width(),
                        height: target.height(),
                        usage: 4,
                        resource_options: Some(0x20),
                        ..Default::default()
                    })?)
                } else {
                    None
                };
                let mut group = match self.group.take() {
                    Some(group) => group,
                    None => PassGroup {
                        buffer: queue_of(&device, &mut self.queue)?.command_buffer(on).ok()??,
                        passes: 0,
                        stage_reads: Default::default(),
                        bytes: 0,
                    },
                };
                let cb = &group.buffer;
                let platform = PLATFORM.get()?;
                if draws.is_empty() {
                    let pass = platform.new_render_pass_descriptor();
                    pass.set_color_attachment(
                        on,
                        0,
                        &ColorAttachmentSet {
                            texture: Some(Some(target.as_ref())),
                            load_action: Some(2),
                            store_action: Some(1),
                            clear_color: clear,
                            ..Default::default()
                        },
                    )
                    .ok()?;
                    let render = cb.render_encoder(on, &pass).ok()??;
                    if !render
                        .encode(on, RenderCmd::EndEncoding)
                        .is_ok_and(|r| r.recorded())
                    {
                        return None;
                    }
                } else {
                    encode_passes(
                        cb,
                        msaa.as_ref().unwrap_or(target),
                        msaa.as_ref().map(|_| target.as_ref()),
                        &draws,
                        load_action.into(),
                        clear,
                    ).ok()?;
                }
                if let Some(dst) = scanout.filter(|_| direct.is_none()) {
                    Self::encode_scanout(cb, target.as_ref(), &dst.dst, target_w, target_h)?;
                }
                let prefetch = scanout.is_none() && self.next_drawable == Some(a);
                if prefetch {
                    self.next_drawable = None;
                    self.staged_color = None;
                    let pitch = (target_w as usize * 4).next_multiple_of(256);
                    let len = pitch * target_h as usize;
                    let buf = staging(&device, &mut self.readback, len)?;
                    let enc = cb.blit_encoder(on).ok()??;
                    let copy = BlitCmd::CopyTextureToBuffer {
                        source_texture: target.as_ref(),
                        source_slice: 0,
                        source_level: 0,
                        source_origin: MtlOrigin::default(),
                        source_size: MtlSize::new(target_w.into(), target_h.into(), 1),
                        destination_buffer: buf,
                        destination_offset: 0,
                        destination_bytes_per_row: pitch as u64,
                        destination_bytes_per_image: len as u64,
                    };
                    for cmd in [copy, BlitCmd::EndEncoding] {
                        if !enc.encode(on, cmd).ok()?.recorded() {
                            return None;
                        }
                    }
                }
                if append && scanout.is_none() && !prefetch {
                    for draw in &draws {
                        for (_, buf, _) in draw.vertex.iter().chain(&draw.fragment) {
                            group.stage_reads.insert(Arc::as_ptr(buf) as usize);
                        }
                    }
                    group.bytes += data.len();
                    group.passes += 1;
                    self.group = Some(group);
                    return Some(1);
                }
                let kind = match (direct, scanout) {
                    (Some(_), _) => "direct",
                    (_, Some(_)) => "combined",
                    _ => "render",
                };
                self.finish_render(group.buffer, kind, scanout.and_then(|s| s.signal.as_ref()))?;
                if let Some(dst) = direct {
                    let old = self.objects.insert(a, Object::ColorTarget(dst.dst.clone()))?;
                    let Object::ColorTarget(private) = old else { return None; };
                    self.private.insert(a, private);
                }
                if prefetch {
                    self.staged_color = Some(a);
                }
                return Some(1);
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
        // IuwpAttachment.b is an optional hint, ignored by older bridges.
        if op == 6 && a == 80 && b == 1 {
            self.next_drawable = Some(name);
        }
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
/// The client must be live. Input and writable, tightly packed four-byte pixels (stencil uses the first width*height bytes)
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
        let output = if matches!(op, 4 | 7 | 8 | 17) {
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
            .command(op, a, b, data, output, None)
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

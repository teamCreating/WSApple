// SPDX-License-Identifier: GPL-3.0-or-later
// Included by metal.m. Capture bindings at dispatch, resource contents at
// execution, after preceding blits and compute dispatches have completed.
@interface NSObject (ComputeBytes)
- (id)newBufferWithBytes:(const void *)bytes length:(UInt)length options:(UInt)options;
@end

enum { computeImages = 16, computeSlots = stageSlots + computeImages };
typedef struct {
    IUWPGPUComputePipeline *pipeline;
    IUWPGPUBuffer *buffers[stageSlots];
    IUWPGPUTexture *textures[computeImages];
    UInt offsets[stageSlots];
    uint32_t memory[stageSlots], inlineMask;
    uint32_t used, writes, images, imageWrites;
} ComputeState;

typedef struct Dispatch {
    struct Dispatch *next;
    ComputeState state;
    uint32_t groups, dims[6];
} Dispatch;

static void holdCompute(ComputeState *s, _Bool keep, _Bool take) {
    if (keep) {
        if (take) [s->pipeline retain]; else [s->pipeline release];
        for (UInt i = 0; i < computeImages; ++i) {
            if (take) [s->textures[i] retain]; else [s->textures[i] release];
        }
    }
    for (UInt i = 0; i < stageSlots; ++i) {
        if (!keep && !(s->inlineMask & (1u << i))) continue;
        if (take) [s->buffers[i] retain]; else [s->buffers[i] release];
    }
}

typedef struct {
    uint32_t dims[6];
    IuwpComputeBinding slots[computeSlots + stageSlots];
} ComputePacket;

static int runCompute(Dispatch *item) {
    ComputeState *s = &item->state;
    ComputePacket packet;
    memcpy(packet.dims, item->dims, sizeof packet.dims);
    uint32_t *locks[computeSlots];
    uint32_t writes = s->writes;
    UInt count = 0, total = 0, nlocks = 0;
    for (UInt i = 0; i < computeSlots; ++i) {
        uint32_t *lock;
        IuwpComputeBinding slot;
        if (i < stageSlots) {
            if (!(s->used & (1u << i))) continue;
            IUWPGPUBuffer *b = s->buffers[i];
            if (!b || !b->storage || s->offsets[i] >= b.length ||
                b.length - s->offsets[i] > IUWP_GPU_MAX_BYTES ||
                ((s->writes & (1u << i)) && (b->borrowed || (s->inlineMask & (1u << i))))) return 1;
            // QuartzCore suballocates arguments and results from a single
            // buffer. Upload that allocation once, with per-slot offsets.
            UInt first = i;
            _Bool shared = 0;
            for (UInt j = 0; j < stageSlots; ++j) {
                if (j == i || !(s->used & (1u << j)) || s->buffers[j] != b) continue;
                shared = 1;
                if (j < first) first = j;
            }
            if (first != i) {
                packet.slots[count++] = (IuwpComputeBinding){IuwpComputeBuffer, i, 0, first+1, s->offsets[i], 0};
                if (s->writes & (1u << i)) writes |= 1u << first;
                continue;
            }
            lock = &b->lock;
            slot = (IuwpComputeBinding){IuwpComputeBuffer, i, shared ? b.length : b.length - s->offsets[i],
                                       0, shared ? s->offsets[i] : 0, 0};
        } else {
            UInt j = i - stageSlots;
            if (!(s->images & (1u << j))) continue;
            IUWPGPUTexture *t = s->textures[j];
            UInt required = s->imageWrites & (1u << j) ? shaderWrite : shaderRead;
            if (!t || t->framebufferOnly || t->backing || t->layout.blockWidth ||
                t->layout.type != texture2D || t->layout.count != 1 ||
                (t.usage && !(t.usage & required))) return 1;
            lock = t->parent ? &t->parent->lock : &t->lock;
            slot = (IuwpComputeBinding){IuwpComputeTexture, j, t->layout.sliceBytes, t.pixelFormat, t.width, t.height};
        }
        if (!slot.length || slot.length > IUWP_GPU_MAX_BYTES - total) return 1;
        total += slot.length;
        packet.slots[count++] = slot;
        // Match blit lock order. Only read-only textures may be repeated.
        UInt at = 0;
        while (at < nlocks && (uintptr_t)locks[at] > (uintptr_t)lock) ++at;
        if (at < nlocks && lock == locks[at]) {
            if (i < stageSlots) return 1;
            for (UInt k = 0; k < slot.index; ++k) {
                if (s->textures[k] == s->textures[slot.index] &&
                    (s->imageWrites & ((1u << k) | (1u << slot.index)))) return 1;
            }
        } else {
            memmove(locks + at + 1, locks + at, (nlocks++ - at) * sizeof *locks);
            locks[at] = lock;
        }
    }
    UInt resources = count;
    for (UInt i = 0; i < stageSlots; ++i)
        if (s->memory[i]) packet.slots[count++] = (IuwpComputeBinding){IuwpComputeMemory, i, s->memory[i], 0, 0, 0};

    UInt width = total ? (total + 3) / 4 : 1;
    if (width > IUWP_GPU_MAX_DIMENSION) width = IUWP_GPU_MAX_DIMENSION;
    UInt height = total ? (total + width * 4 - 1) / (width * 4) : 1;
    uint8_t *arena = calloc(width * height, 4);
    if (!arena) return 1;
    for (UInt i = 0; i < nlocks; ++i) os_unfair_lock_lock(locks[i]);
    int result = 1;
    uint8_t *p = arena;
    for (UInt k = 0; k < resources; ++k) {
        IuwpComputeBinding slot = packet.slots[k];
        UInt i = slot.index;
        if (slot.kind == IuwpComputeBuffer) {
            if (!slot.length) continue;
            memcpy(p, (uint8_t *)s->buffers[i]->storage + (s->offsets[i] - slot.width), slot.length);
        } else {
            IUWPGPUTexture *t = s->textures[i];
            if (t->surface) {
                if (!readSurfaceColor(t, p)) goto done;
            } else {
                if (!ensurePixels(t) || !syncColor(t, 0)) goto done;
                memcpy(p, t->pixels, slot.length);
            }
        }
        p += slot.length;
    }
    if (!iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDispatch, .a=s->pipeline->handle, .b=item->groups,
        .data=(uintptr_t)&packet, .length=sizeof packet.dims + count * sizeof *packet.slots,
        .pixels=(uintptr_t)arena, .width=width, .height=height})) goto done;
    p = arena;
    for (UInt k = 0; k < resources; ++k) {
        IuwpComputeBinding slot = packet.slots[k];
        UInt i = slot.index;
        if (slot.kind == IuwpComputeBuffer) {
            if (slot.length && (writes & (1u << i))) {
                IUWPGPUBuffer *b = s->buffers[i];
                memcpy((uint8_t *)b->storage + (s->offsets[i] - slot.width), p, slot.length);
                b->stageEpoch = 0;
            }
        } else if (s->imageWrites & (1u << i)) {
            IUWPGPUTexture *t = s->textures[i];
            invalidateSample(t);
            if (t->surface) {
                if (!writeSurfaceColor(t, p)) goto done;
            } else {
                memcpy(t->pixels, p, slot.length);
                t->resident = t->dirty = 0;
            }
        }
        p += slot.length;
    }
    result = 0;
done:
    while (nlocks) os_unfair_lock_unlock(locks[--nlocks]);
    free(arena);
    return result;
}

@interface IUWPGPUCompute : IUWPGPUEncoder {
    ComputeState current;
    Dispatch *head, *tail;
    UInt count;
}
@end

@implementation IUWPGPUCompute
- (UInt)dispatchType { return 0; }
- (void)setComputePipelineState:(IUWPGPUComputePipeline *)pipeline {
    if (ended || ![pipeline isKindOfClass:[IUWPGPUComputePipeline class]] ||
        pipeline.device != device) { invalid = 1; return; }
    if (pipeline == current.pipeline) return;
    uint32_t masks[4];
    for (UInt i = 0; i < 4; ++i) {
        uint32_t result = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpPipelineInfo,
            .a=pipeline->handle, .b=IuwpComputeBuffers+i});
        if (!result) { invalid = 1; return; }
        masks[i] = result - 1;
    }
    current.used = masks[0];
    current.writes = masks[1];
    current.images = masks[2];
    current.imageWrites = masks[3];
    if (keep) { [pipeline retain]; [current.pipeline release]; }
    current.pipeline = pipeline;
}
- (void)setBuffer:(IUWPGPUBuffer *)b offset:(UInt)o atIndex:(UInt)i {
    if (ended || i >= stageSlots || (b && (![b isKindOfClass:[IUWPGPUBuffer class]] ||
        b.device != device || o >= b.length))) { invalid = 1; return; }
    if (keep) [b retain];
    if (keep || (current.inlineMask & (1u << i))) [current.buffers[i] release];
    current.inlineMask &= ~(1u << i);
    current.buffers[i] = b;
    current.offsets[i] = o;
}
- (void)setBufferOffset:(UInt)o atIndex:(UInt)i {
    if (ended || i >= stageSlots || o >= current.buffers[i].length) { invalid = 1; return; }
    current.offsets[i] = o;
}
- (void)setBuffers:(IUWPGPUBuffer *const *)b offsets:(const UInt *)o withRange:(ByteRange)r {
    if (ended || r.location > stageSlots || r.length > stageSlots - r.location ||
        (r.length && (!b || !o))) { invalid = 1; return; }
    for (UInt i = 0; i < r.length; ++i) [self setBuffer:b[i] offset:o[i] atIndex:r.location+i];
}
- (void)setBytes:(const void *)p length:(UInt)n atIndex:(UInt)i {
    if (ended || invalid || i >= stageSlots || !p || !n || n > 4096) { invalid = 1; return; }
    IUWPGPUBuffer *b = [device newBufferWithBytes:p length:n options:0];
    if (!b) { invalid = 1; return; }
    [self setBuffer:b offset:0 atIndex:i];
    current.inlineMask |= 1u << i;
    if (keep) [b release];
}
- (void)setTexture:(IUWPGPUTexture *)t atIndex:(UInt)i {
    if (ended || i >= computeImages || (t && (![t isKindOfClass:[IUWPGPUTexture class]] ||
        t.device != device))) { invalid = 1; return; }
    if (keep) { [t retain]; [current.textures[i] release]; }
    current.textures[i] = t;
}
- (void)setTextures:(IUWPGPUTexture *const *)t withRange:(ByteRange)r {
    if (ended || r.location > computeImages || r.length > computeImages - r.location ||
        (r.length && !t)) { invalid = 1; return; }
    for (UInt i = 0; i < r.length; ++i) [self setTexture:t[i] atIndex:r.location+i];
}
- (void)setThreadgroupMemoryLength:(UInt)n atIndex:(UInt)i {
    if (ended || n > 32768 || i >= stageSlots) { invalid = 1; return; }
    current.memory[i] = n;
}
- (void)recordGrid:(Size)g threads:(Size)t groups:(_Bool)groups {
    if (ended || invalid || !current.pipeline || count >= 128 ||
        (g.width | g.height | g.depth | t.width | t.height | t.depth) > UINT32_MAX ||
        !t.width || !t.height || !t.depth ||
        t.width > current.pipeline.maxTotalThreadsPerThreadgroup / t.height / t.depth) {
        invalid = 1;
        return;
    }
    if (!g.width || !g.height || !g.depth) return;
    Dispatch *item = calloc(1, sizeof *item);
    if (!item) { invalid = 1; return; }
    *item = (Dispatch){0, current, groups, {g.width, g.height, g.depth, t.width, t.height, t.depth}};
    holdCompute(&item->state, keep, 1);
    if (tail) tail->next = item; else head = item;
    tail = item;
    ++count;
}
- (void)dispatchThreads:(Size)g threadsPerThreadgroup:(Size)t {
    [self recordGrid:g threads:t groups:0];
}
- (void)dispatchThreadgroups:(Size)g threadsPerThreadgroup:(Size)t {
    [self recordGrid:g threads:t groups:1];
}
- (int)execute {
    for (Dispatch *item = head; item; item = item->next) {
        if (runCompute(item)) {
            GPU_TRACE(12, "compute failed state=%u buffers=%x textures=%x\n",
                item->state.pipeline->handle, item->state.used, item->state.images);
            return 1;
        }
    }
    return 0;
}
- (void)dealloc {
    holdCompute(&current, keep, 0);
    while (head) {
        Dispatch *item = head;
        head = item->next;
        holdCompute(&item->state, keep, 0);
        free(item);
    }
    [super dealloc];
}
@end

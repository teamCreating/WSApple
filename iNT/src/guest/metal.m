// SPDX-License-Identifier: GPL-3.0-or-later
// Application-local Metal plug-in. Only shared, single-sample BGRA8 render
// targets and color-only clear/store passes have an execution path here.
#include "present.h"
#include <stddef.h>

extern int IORegistryEntryGetRegistryEntryID(unsigned, uint64_t *);
extern id IORegistryEntryCreateCFProperty(unsigned, id, void *, unsigned);
extern void *calloc(size_t, size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern void os_unfair_lock_lock(uint32_t *), os_unfair_lock_unlock(uint32_t *);
extern char *getenv(const char *);
extern int snprintf(char *, size_t, const char *, ...);
extern long write(int, const void *, size_t);
static _Bool tracing;
// Bound each event independently so texture traffic cannot hide presentation.
#define GPU_TRACE(limit, ...) do { \
    static _Atomic unsigned samples; \
    if (tracing && samples < (limit) && samples++ < (limit)) { \
        char line[256]; \
        int n = snprintf(line, sizeof line, "iUWPGPU " __VA_ARGS__); \
        if (n > 0 && (size_t)n < sizeof line) write(2, line, n); \
    } \
} while (0)
typedef unsigned long UInt;
typedef struct { UInt x, y, z; } Origin;
typedef struct { UInt width, height, depth; } Size;
typedef struct { Origin origin; Size size; } Region;
typedef struct { UInt size, align; } SizeAndAlign;
typedef void (^Completion)(id);
typedef struct { UInt location, length; } ByteRange;
enum { texture2D = 2, bgra8 = 80, renderTarget = 4, loadClear = 2, store = 1 };
enum { pending = 0, committed = 2, completed = 4, failed = 5 };

__attribute__((objc_root_class))
@interface NSObject { Class isa; }
+ (Class)class;
+ (instancetype)new;
- (instancetype)init;
- (instancetype)retain;
- (id)copy;
- (instancetype)autorelease;
- (void)release;
- (void)dealloc;
- (_Bool)isKindOfClass:(Class)cls;
@end
@interface NSMutableArray : NSObject
- (void)addObject:(id)value;
- (id)objectAtIndex:(UInt)index;
- (id)lastObject;
- (UInt)count;
@end
@interface _MTLDevice : NSObject
@end
@interface MTLCommandBufferDescriptor : NSObject
@property(readonly) _Bool retainedReferences;
@property(readonly) UInt errorOptions;
@end
@interface MTLHeapDescriptor : NSObject
@property(readonly) UInt size, type, resourceOptions;
@end
@interface MTLTextureDescriptor : NSObject
+ (instancetype)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)m;
@property(readonly) UInt width, height, depth, textureType, pixelFormat;
@property UInt storageMode, usage;
@property(readonly) UInt arrayLength, mipmapLevelCount, sampleCount;
@end
@interface Attachment : NSObject
@property(readonly) UInt level, slice, depthPlane, loadAction, storeAction;
@property(readonly) id texture, resolveTexture;
@property(readonly) IuwpClearColor clearColor;
@end
@interface Attachments : NSObject
- (Attachment *)objectAtIndexedSubscript:(UInt)index;
@end
@interface MTLRenderPassDescriptor : NSObject
@property(readonly) Attachments *colorAttachments;
@property(readonly) Attachment *depthAttachment, *stencilAttachment;
@end
@protocol MTLDevice
- (id)newCommandQueue;
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc;
@end
@protocol MTLDeviceSPI <MTLDevice>
- (id)initWithAcceleratorPort:(unsigned)port;
- (UInt)featureProfile;
@end
@interface IUWPGPUDevice : _MTLDevice <MTLDevice, MTLDeviceSPI> {
    uint64_t registry;
    id adapterName;
}
- (SizeAndAlign)heapBufferSizeAndAlignWithLength:(UInt)length options:(UInt)options;
@end

typedef struct Range { UInt offset, size; struct Range *next; } Range;
@interface IUWPGPUHeap : NSObject {
@public
    uint8_t *storage;
    uint32_t lock;
    Range *head;
    UInt used;
}
@property(nonatomic, retain) IUWPGPUDevice *device;
@property(nonatomic, retain) id label;
@property(nonatomic) UInt size, resourceOptions;
@end

@interface IUWPGPUBuffer : NSObject {
@public
    uint32_t lock;
    void *storage;
    Range allocation;
}
@property(nonatomic, retain) IUWPGPUHeap *heap;
@property(nonatomic, retain) id device, label;
@property(nonatomic) UInt length, resourceOptions;
@end
@implementation IUWPGPUBuffer
- (UInt)storageMode { return (_resourceOptions >> 4) & 15; }
- (UInt)cpuCacheMode { return _resourceOptions & 15; }
- (UInt)hazardTrackingMode { return (_resourceOptions >> 8) & 3; }
- (UInt)allocatedSize { return allocation.size; }
- (UInt)heapOffset { return allocation.offset; }
- (void *)contents { return self.storageMode ? 0 : storage; }
- (void)dealloc {
    if (_heap) {
        os_unfair_lock_lock(&_heap->lock);
        Range **slot = &_heap->head;
        while (*slot && *slot != &allocation) slot = &(*slot)->next;
        if (*slot) {
            *slot = allocation.next;
            _heap->used -= allocation.size;
        }
        os_unfair_lock_unlock(&_heap->lock);
        [_heap release];
    } else free(storage);
    [_label release];
    [_device release];
    [super dealloc];
}
@end

// Automatic heaps own one allocation. Live buffers retain the heap and
// contribute their range to its sorted list until the last release.
@implementation IUWPGPUHeap
- (UInt)storageMode { return (_resourceOptions >> 4) & 15; }
- (UInt)cpuCacheMode { return _resourceOptions & 15; }
- (UInt)hazardTrackingMode { return (_resourceOptions >> 8) & 3; }
- (UInt)type { return 0; }
- (UInt)usedSize {
    os_unfair_lock_lock(&lock);
    UInt result = used;
    os_unfair_lock_unlock(&lock);
    return result;
}
- (UInt)currentAllocatedSize { return self.usedSize; }
- (UInt)maxAvailableSizeWithAlignment:(UInt)alignment {
    if (!alignment || alignment > _size || (alignment & (alignment - 1))) return 0;
    os_unfair_lock_lock(&lock);
    UInt start = 0, best = 0;
    for (Range *p = head;; p = p->next) {
        UInt end = p ? p->offset : _size;
        if (end > start && end - start > best) best = end - start;
        if (!p) break;
        start = (p->offset + p->size + alignment - 1) & ~(alignment - 1);
    }
    os_unfair_lock_unlock(&lock);
    return best;
}
- (id)newBufferWithLength:(UInt)length options:(UInt)options {
    SizeAndAlign a = [_device heapBufferSizeAndAlignWithLength:length options:options];
    if (!a.size || (options & 255) != (_resourceOptions & 255)) return 0;
    IUWPGPUBuffer *buffer = [IUWPGPUBuffer new];
    if (!buffer) return 0;
    os_unfair_lock_lock(&lock);
    UInt offset = 0;
    Range **slot = &head;
    while (*slot && (*slot)->offset - offset < a.size) {
        offset = (*slot)->offset + (*slot)->size;
        slot = &(*slot)->next;
    }
    if (a.size > _size - offset) {
        os_unfair_lock_unlock(&lock);
        [buffer release];
        return 0;
    }
    buffer->allocation = (Range){offset, a.size, *slot};
    *slot = &buffer->allocation;
    used += a.size;
    os_unfair_lock_unlock(&lock);
    buffer.heap = self;
    buffer.device = _device;
    buffer.length = length;
    buffer.resourceOptions = _resourceOptions;
    buffer->storage = storage + offset;
    return buffer;
}
- (void)dealloc {
    free(storage);
    [_device release];
    [_label release];
    [super dealloc];
}
@end

@interface IUWPGPUTexture : NSObject {
@public
    uint8_t *pixels;
    uint32_t lock;
}
@property(nonatomic, retain) id device;
@property(nonatomic) UInt width, height, usage;
@end
@implementation IUWPGPUTexture
- (UInt)pixelFormat { return bgra8; }
- (UInt)textureType { return texture2D; }
- (UInt)depth { return 1; }
- (UInt)mipmapLevelCount { return 1; }
- (UInt)sampleCount { return 1; }
- (UInt)arrayLength { return 1; }
- (UInt)storageMode { return 0; }
- (UInt)allocatedSize { return _width * _height * 4; }
- (void)getBytes:(void *)dst bytesPerRow:(UInt)pitch fromRegion:(Region)region mipmapLevel:(UInt)level {
    Origin o = region.origin;
    Size s = region.size;
    if (!dst || level || o.z || s.depth != 1 || !s.width || !s.height || o.x >= _width || o.y >= _height ||
        s.width > _width - o.x || s.height > _height - o.y || pitch < s.width * 4 ||
        (s.height > 1 && pitch > (SIZE_MAX - s.width * 4) / (s.height - 1))) return;
    os_unfair_lock_lock(&lock);
    for (UInt y = 0; y < s.height; ++y)
        memcpy((uint8_t *)dst + y * pitch, pixels + ((o.y + y) * _width + o.x) * 4, s.width * 4);
    os_unfair_lock_unlock(&lock);
}
- (void)dealloc {
    free(pixels);
    [_device release];
    [super dealloc];
}
@end

@interface IUWPGPUQueue : NSObject {
@public
    uint32_t lock;
}
@property(nonatomic, retain) id device, label;
@end
// Encoders record operations in command order. The command buffer owns the
// encoders, including the resources needed through synchronous submission.
@interface IUWPGPUEncoder : NSObject {
@public
    _Bool ended, invalid, keep;
    id device;
}
@property(nonatomic, retain) id label;
- (int)execute;
@end
@implementation IUWPGPUEncoder
- (void)endEncoding { ended = 1; }
- (int)execute { return -1; }
- (void)dealloc {
    [device release];
    [_label release];
    [super dealloc];
}
@end

@interface IUWPGPUPass : IUWPGPUEncoder {
@public
    IuwpClearColor color;
    IUWPGPUTexture *target;
}
@end
@implementation IUWPGPUPass
- (int)execute {
    os_unfair_lock_lock(&target->lock);
    int status = iuwp_gpu_clear(target->pixels, target.width, target.height, color);
    os_unfair_lock_unlock(&target->lock);
    return status;
}
- (void)dealloc {
    if (keep) [target release];
    [super dealloc];
}
@end

typedef struct Transfer {
    struct Transfer *next;
    id source, destination;
    uint32_t *srcLock, *dstLock;
    uint8_t *src, *dst;
    UInt bytes, rows, srcPitch, dstPitch;
    unsigned char fill;
} Transfer;

static _Bool fits(IUWPGPUTexture *t, id device, Origin o, Size s) {
    return [t isKindOfClass:[IUWPGPUTexture class]] && t.device == device && !o.z && s.depth == 1 &&
           s.width && s.height && o.x < t.width && o.y < t.height &&
           s.width <= t.width - o.x && s.height <= t.height - o.y;
}

static uint8_t *pixel(IUWPGPUTexture *t, Origin o) {
    return t->pixels + (o.y * t.width + o.x) * 4;
}

@interface IUWPGPUBlit : IUWPGPUEncoder {
    Transfer *head, *tail;
}
@end
@implementation IUWPGPUBlit
- (void)record:(Transfer)op {
    if (ended || invalid) return;
    Transfer *item = calloc(1, sizeof *item);
    if (!item) { invalid = 1; return; }
    *item = op;
    if (keep) {
        [op.source retain];
        [op.destination retain];
    }
    if (tail) tail->next = item;
    else head = item;
    tail = item;
}
- (void)synchronizeResource:(id)resource {
    // Shared resources have a single backing store. Commit serializes all writes.
    if ((![resource isKindOfClass:[IUWPGPUTexture class]] && ![resource isKindOfClass:[IUWPGPUBuffer class]]) ||
        [resource device] != device || [resource storageMode]) invalid = 1;
}
- (void)copyFromTexture:(IUWPGPUTexture *)src sourceSlice:(UInt)slice sourceLevel:(UInt)level
           sourceOrigin:(Origin)o sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
       destinationSlice:(UInt)ds destinationLevel:(UInt)dl destinationOrigin:(Origin)d {
    if (slice || level || ds || dl || !fits(src, device, o, s) || !fits(dst, device, d, s)) {
        invalid = 1;
        return;
    }
    [self record:(Transfer){.source=src, .destination=dst, .srcLock=&src->lock, .dstLock=&dst->lock,
        .src=pixel(src, o), .dst=pixel(dst, d), .bytes=s.width * 4, .rows=s.height,
        .srcPitch=src.width * 4, .dstPitch=dst.width * 4}];
}
- (void)copyFromBuffer:(IUWPGPUBuffer *)src sourceOffset:(UInt)offset sourceBytesPerRow:(UInt)row
   sourceBytesPerImage:(UInt)image sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
      destinationSlice:(UInt)slice destinationLevel:(UInt)level destinationOrigin:(Origin)o options:(UInt)options {
    if (slice || level || options || !fits(dst, device, o, s) || ![src isKindOfClass:[IUWPGPUBuffer class]] ||
        src.device != device || offset > src.length) { invalid = 1; return; }
    UInt bytes = s.width * 4, available = src.length - offset;
    if (row < bytes || bytes > available || s.height - 1 > (available - bytes) / row ||
        (image && image < (s.height - 1) * row + bytes)) { invalid = 1; return; }
    [self record:(Transfer){.source=src, .destination=dst, .srcLock=&src->lock, .dstLock=&dst->lock,
        .src=(uint8_t *)src->storage + offset, .dst=pixel(dst, o), .bytes=bytes, .rows=s.height,
        .srcPitch=row, .dstPitch=dst.width * 4}];
}
- (void)copyFromBuffer:(IUWPGPUBuffer *)src sourceOffset:(UInt)offset sourceBytesPerRow:(UInt)row
   sourceBytesPerImage:(UInt)image sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
      destinationSlice:(UInt)slice destinationLevel:(UInt)level destinationOrigin:(Origin)o {
    [self copyFromBuffer:src sourceOffset:offset sourceBytesPerRow:row sourceBytesPerImage:image sourceSize:s
               toTexture:dst destinationSlice:slice destinationLevel:level destinationOrigin:o options:0];
}
- (void)fillBuffer:(IUWPGPUBuffer *)dst range:(ByteRange)range value:(unsigned char)value {
    if (![dst isKindOfClass:[IUWPGPUBuffer class]] || dst.device != device || range.location > dst.length ||
        range.length > dst.length - range.location) { invalid = 1; return; }
    [self record:(Transfer){.destination=dst, .dstLock=&dst->lock, .dst=(uint8_t *)dst->storage + range.location,
        .bytes=range.length, .fill=value}];
}
- (int)execute {
    for (Transfer *t = head; t; t = t->next) {
        // Acquire in address order even for opposite copies on different queues.
        uint32_t *first = t->dstLock, *second = t->srcLock;
        if (first == second) second = 0;
        if ((uintptr_t)second > (uintptr_t)first) { first = t->srcLock; second = t->dstLock; }
        os_unfair_lock_lock(first);
        if (second) os_unfair_lock_lock(second);
        if (!t->src) memset(t->dst, t->fill, t->bytes);
        else {
            _Bool reverse = t->source == t->destination && t->dst > t->src;
            for (UInt i = 0; i < t->rows; ++i) {
                UInt y = reverse ? t->rows - 1 - i : i;
                memmove(t->dst + y * t->dstPitch, t->src + y * t->srcPitch, t->bytes);
            }
        }
        if (second) os_unfair_lock_unlock(second);
        os_unfair_lock_unlock(first);
    }
    return 0;
}
- (void)dealloc {
    while (head) {
        Transfer *t = head;
        head = t->next;
        if (keep) {
            [t->source release];
            [t->destination release];
        }
        free(t);
    }
    [super dealloc];
}
@end

// QuartzCore still owns layer geometry and device configuration. Only redirect
// drawable acquisition for layers configured with the application-local device.
extern void *class_getInstanceMethod(Class, SEL);
extern void *method_setImplementation(void *, void *);
typedef struct { double width, height; } LayerSize;
@interface CAMetalLayer : NSObject
@property(readonly) id device;
@property(readonly) LayerSize drawableSize;
@property(readonly) UInt pixelFormat;
- (id)nextDrawable;
@end
@interface IUWPGPUDrawable : NSObject {
    _Bool presented;
}
@property(nonatomic, retain) CAMetalLayer *layer;
@property(nonatomic, retain) IUWPGPUTexture *texture;
- (int)submit;
@end
@implementation IUWPGPUDrawable
- (int)submit {
    os_unfair_lock_lock(&_texture->lock);
    int status = -1;
    if (!presented) {
        status = iuwp_submit_frame(_texture->pixels, _texture.width, _texture.height, _texture.width * 4);
        GPU_TRACE(4, "present %lux%lu status=%d\n", _texture.width, _texture.height, status);
        presented = !status;
    }
    os_unfair_lock_unlock(&_texture->lock);
    return status;
}
- (void)present { [self submit]; }
- (void)dealloc {
    [_layer release];
    [_texture release];
    [super dealloc];
}
@end

static id (*systemDrawable)(CAMetalLayer *, SEL);
static id acquireDrawable(CAMetalLayer *layer, SEL action) {
    IUWPGPUDevice *device = layer.device;
    if (![device isKindOfClass:[IUWPGPUDevice class]]) return systemDrawable(layer, action);
    LayerSize s = layer.drawableSize;
    GPU_TRACE(4, "nextDrawable %.1fx%.1f format=%lu\n", s.width, s.height, layer.pixelFormat);
    if (layer.pixelFormat != bgra8 || !(s.width >= 1 && s.width <= IUWP_GPU_MAX_DIMENSION &&
        s.height >= 1 && s.height <= IUWP_GPU_MAX_DIMENSION)) return 0;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:bgra8
        width:(UInt)s.width height:(UInt)s.height mipmapped:0];
    desc.storageMode = 0;
    desc.usage = renderTarget;
    IUWPGPUTexture *texture = [device newTextureWithDescriptor:desc];
    if (!texture) return 0;
    IUWPGPUDrawable *drawable = [IUWPGPUDrawable new];
    drawable.layer = layer;
    drawable.texture = texture;
    [texture release];
    return [drawable autorelease];
}

@interface IUWPGPUCommands : NSObject {
    NSMutableArray *encoders, *handlers;
    IUWPGPUDrawable *drawable;
    _Bool invalidPresentation;
    UInt state;
}
@property(nonatomic, retain) IUWPGPUQueue *commandQueue;
@property(nonatomic, retain) id label;
@property(nonatomic) _Bool retainedReferences;
@property(nonatomic) UInt errorOptions;
@end
@implementation IUWPGPUCommands
- (id)device { return _commandQueue.device; }
- (void)addCompletedHandler:(Completion)handler {
    if (!handler) return;
    id block = [handler copy];
    os_unfair_lock_lock(&_commandQueue->lock);
    if (state == pending) {
        if (!handlers) handlers = [NSMutableArray new];
        [handlers addObject:block];
    }
    os_unfair_lock_unlock(&_commandQueue->lock);
    [block release];
}
- (id)beginEncoder:(Class)type {
    IUWPGPUEncoder *last = [encoders lastObject];
    if (state != pending || (last && !last->ended)) return 0;
    if (!encoders) encoders = [NSMutableArray new];
    IUWPGPUEncoder *encoder = [type new];
    if (!encoder) return 0;
    encoder->keep = _retainedReferences;
    encoder->device = [_commandQueue.device retain];
    [encoders addObject:encoder];
    [encoder release];
    return encoder;
}
- (void)pushDebugGroup:(id)name { (void)name; }
- (void)popDebugGroup {}
- (void)insertDebugSignpost:(id)name { (void)name; }
- (id)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)desc {
    if (state != pending || !desc || desc.depthAttachment.texture || desc.stencilAttachment.texture) return 0;
    Attachments *colors = desc.colorAttachments;
    Attachment *first = [colors objectAtIndexedSubscript:0];
    IUWPGPUTexture *target = first.texture;
    if (![target isKindOfClass:[IUWPGPUTexture class]] || target.device != _commandQueue.device ||
        first.loadAction != loadClear || first.storeAction != store || first.resolveTexture ||
        first.level || first.slice || first.depthPlane) return 0;
    for (UInt i = 1; i < 8; ++i) if ([colors objectAtIndexedSubscript:i].texture) return 0;
    // Snapshot attachment state now. The caller may reuse the descriptor immediately.
    IUWPGPUPass *pass = [self beginEncoder:[IUWPGPUPass class]];
    if (!pass) return 0;
    pass->target = _retainedReferences ? [target retain] : target;
    pass->color = first.clearColor;
    return pass;
}
- (id)blitCommandEncoder { return [self beginEncoder:[IUWPGPUBlit class]]; }
- (void)presentDrawable:(IUWPGPUDrawable *)value {
    if (state != pending) return;
    if (drawable || ![value isKindOfClass:[IUWPGPUDrawable class]] || value.texture.device != self.device)
        invalidPresentation = 1;
    else drawable = [value retain];
}
- (void)commit {
    os_unfair_lock_lock(&_commandQueue->lock);
    if (state != pending) {
        os_unfair_lock_unlock(&_commandQueue->lock);
        return;
    }
    state = invalidPresentation ? failed : committed;
    UInt count = [encoders count];
    for (UInt i = 0; i < count; ++i) {
        IUWPGPUEncoder *encoder = [encoders objectAtIndex:i];
        if (!encoder->ended || encoder->invalid) { state = failed; break; }
    }
    for (UInt i = 0; state != failed && i < count; ++i) {
        IUWPGPUEncoder *encoder = [encoders objectAtIndex:i];
        if ([encoder execute]) state = failed;
    }
    if (state != failed) state = [drawable submit] ? failed : completed;
    GPU_TRACE(12, "commit encoders=%lu drawable=%d status=%lu\n", count, !!drawable, state);
    NSMutableArray *callbacks = handlers;
    handlers = 0;
    os_unfair_lock_unlock(&_commandQueue->lock);
    // User blocks may inspect status, release resources or submit to this queue.
    [self retain];
    UInt n = [callbacks count];
    for (UInt i = 0; i < n; ++i) {
        Completion callback = [callbacks objectAtIndex:i];
        callback(self);
    }
    [callbacks release];
    [self release];
}
- (UInt)status {
    os_unfair_lock_lock(&_commandQueue->lock);
    UInt result = state;
    os_unfair_lock_unlock(&_commandQueue->lock);
    return result;
}
- (void)waitUntilCompleted { (void)[self status]; } // Commit holds the queue until readback completes.
- (void)dealloc {
    [encoders release];
    [drawable release];
    [_label release];
    [handlers release];
    [_commandQueue release];
    [super dealloc];
}
@end
@implementation IUWPGPUQueue
- (id)commandsRetainingResources:(_Bool)retain options:(UInt)options {
    IUWPGPUCommands *commands = [IUWPGPUCommands new];
    commands.commandQueue = self;
    commands.retainedReferences = retain;
    commands.errorOptions = options;
    return [commands autorelease];
}
- (id)commandBuffer { return [self commandsRetainingResources:1 options:0]; }
- (id)commandBufferWithUnretainedReferences { return [self commandsRetainingResources:0 options:0]; }
- (id)commandBufferWithDescriptor:(MTLCommandBufferDescriptor *)desc {
    return desc ? [self commandsRetainingResources:desc.retainedReferences options:desc.errorOptions] : 0;
}
- (void)dealloc {
    [_label release];
    [_device release];
    [super dealloc];
}
@end

@implementation IUWPGPUDevice
+ (void)load {
    const char *value = getenv("IUWP_TRACE");
    tracing = value && value[0] == '1' && !value[1];
    void *method = class_getInstanceMethod([CAMetalLayer class], @selector(nextDrawable));
    if (method) systemDrawable = method_setImplementation(method, acquireDrawable);
}
- (id)initWithAcceleratorPort:(unsigned)port {
    self = [super init];
    if (!self) return 0;
    uint32_t pixel = 0;
    if (!port || IORegistryEntryGetRegistryEntryID(port, &registry) || !registry ||
        iuwp_gpu_clear(&pixel, 1, 1, (IuwpClearColor){1, 0, 0, 1}) || pixel != 0xffff0000) {
        [self release];
        return 0;
    }
    adapterName = IORegistryEntryCreateCFProperty(port, @"model", 0, 0);
    return self;
}
- (id)name { return adapterName ?: @"iNT Vulkan"; }
- (void)dealloc {
    [adapterName release];
    [super dealloc];
}
- (uint64_t)registryID { return registry; }
- (UInt)featureProfile { return 0; }
- (id)newHeapWithDescriptor:(MTLHeapDescriptor *)desc {
    UInt size = desc.size, options = desc.resourceOptions;
    if (desc.type || ![self heapBufferSizeAndAlignWithLength:size options:options].size) return 0;
    IUWPGPUHeap *heap = [IUWPGPUHeap new];
    if (!heap) return 0;
    heap->storage = calloc(1, size);
    if (!heap->storage) { [heap release]; return 0; }
    heap.device = self;
    heap.size = size;
    heap.resourceOptions = options;
    return heap;
}
- (UInt)maxBufferLength { return IUWP_GPU_MAX_BYTES; }
- (_Bool)supportsFeatureSet:(UInt)set { (void)set; return 0; }
- (_Bool)supportsFamily:(long)family { (void)family; return 0; }
- (_Bool)supportsTextureSampleCount:(UInt)count { return count == 1; }
- (SizeAndAlign)heapBufferSizeAndAlignWithLength:(UInt)length options:(UInt)options {
    if (!length || length > IUWP_GPU_MAX_BYTES || (options & ~0x321UL) || (options >> 8) == 3)
        return (SizeAndAlign){0, 0};
    return (SizeAndAlign){(length + 15) & ~15UL, 16};
}
- (IUWPGPUBuffer *)newBufferWithLength:(UInt)length options:(UInt)options {
    // Shared and private heap storage. Only shared allocations expose CPU pointers.
    SizeAndAlign allocation = [self heapBufferSizeAndAlignWithLength:length options:options];
    if (!allocation.size) return 0;
    IUWPGPUBuffer *buffer = [IUWPGPUBuffer new];
    if (!buffer) return 0;
    buffer->storage = calloc(1, allocation.size);
    buffer->allocation.size = allocation.size;
    if (!buffer->storage) { [buffer release]; return 0; }
    buffer.device = self;
    buffer.length = length;
    buffer.resourceOptions = options;
    return buffer;
}
- (id)newBufferWithBytes:(const void *)bytes length:(UInt)length options:(UInt)options {
    if (!bytes || (options & 0xf0)) return 0;
    IUWPGPUBuffer *buffer = [self newBufferWithLength:length options:options];
    if (buffer) memcpy(buffer->storage, bytes, length);
    return buffer;
}
- (id)newCommandQueue {
    IUWPGPUQueue *queue = [IUWPGPUQueue new];
    queue.device = self;
    return queue;
}
- (id)newCommandQueueWithMaxCommandBufferCount:(UInt)count {
    if (!count || count > 1024) return 0;
    return [self newCommandQueue];
}
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc {
    UInt w = desc.width, h = desc.height;
    GPU_TRACE(32, "texture %lux%lu type=%lu format=%lu storage=%lu usage=%lu levels=%lu samples=%lu\n",
              w, h, desc.textureType, desc.pixelFormat, desc.storageMode, desc.usage,
              desc.mipmapLevelCount, desc.sampleCount);
    if (!w || !h || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION || w * h * 4 > IUWP_GPU_MAX_BYTES ||
        desc.textureType != texture2D || desc.pixelFormat != bgra8 || desc.storageMode || desc.depth != 1 ||
        desc.arrayLength != 1 || desc.sampleCount != 1 || desc.mipmapLevelCount != 1 ||
        (desc.usage && desc.usage != renderTarget)) return 0;
    IUWPGPUTexture *texture = [IUWPGPUTexture new];
    if (!texture) return 0;
    texture->pixels = calloc(w * h, 4);
    if (!texture->pixels) { [texture release]; return 0; }
    texture.device = self;
    texture.width = w;
    texture.height = h;
    texture.usage = desc.usage;
    return texture;
}
@end

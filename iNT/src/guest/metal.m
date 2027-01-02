// SPDX-License-Identifier: GPL-3.0-or-later
// Application-local Metal plug-in. Uncompressed texture storage and blits
// are independent of the Vulkan BGRA8 clear and presentation paths.
#include "present.h"
#include "metallib.h"
#include "mipmap.h"
#ifdef IUWP_SYSTEM_GPU
#include <ptrauth.h>
#define BLOCK_INVOKE(b) ptrauth_auth_function((b)->invoke, ptrauth_key_asia, (uintptr_t)&(b)->invoke)
#endif
#include <stddef.h>

extern int IORegistryEntryGetRegistryEntryID(unsigned, uint64_t *);
extern id IORegistryEntryCreateCFProperty(unsigned, id, void *, unsigned);
typedef struct __IOSurface *IOSurfaceRef;
extern uint32_t IOSurfaceGetID(IOSurfaceRef);
extern size_t IOSurfaceGetWidth(IOSurfaceRef);
extern size_t IOSurfaceGetHeight(IOSurfaceRef);
extern uint32_t IOSurfaceGetPixelFormat(IOSurfaceRef);
extern const void *CFRetain(const void *);
extern void CFRelease(const void *);
extern void *calloc(size_t, size_t);
extern void free(void *);
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern void *memset(void *, int, size_t);
extern void os_unfair_lock_lock(uint32_t *), os_unfair_lock_unlock(uint32_t *);
extern char *getenv(const char *);
extern int snprintf(char *, size_t, const char *, ...);
extern long write(int, const void *, size_t);
typedef enum { passesSeparate, passesProbe, passesGrouped } PassGrouping;
static PassGrouping defaultGrouping;
static _Bool tracing, compressedTextures;
#ifdef IUWP_SYSTEM_GPU
static _Bool pipelinePrivate;
#else
static _Bool pipelineDrawables;
#endif
// Bound each event independently so texture traffic cannot hide presentation.
#define GPU_TRACE(limit, ...) do { \
    static _Atomic unsigned traceCount; \
    if (tracing && traceCount < (limit) && traceCount++ < (limit)) { \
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
enum { texture1D = 0, texture2D = 2, textureArray = 3, textureMS = 4, textureCube = 5, texture3D = 7 };
enum { a8 = 1, r8 = 10, r16 = 20, r16Uint = 23, r16Float = 25, rg8 = 30,
       r32Float = 55, rg16Float = 65, rgba8 = 70, bgra8 = 80, bgra8SRGB = IUWP_GPU_SURFACE_SRGB,
       rg32Float = 105, rgba16Float = 115,
       depth16 = 250, depth32 = 252, stencil8 = 253, depth32Stencil8 = 260 };
enum { memoryless = 3, resolveSamples = 2 };
enum { shaderRead = 1, shaderWrite = 2, renderTarget = 4, loadClear = 2, store = 1, privateStorage = 2 };
enum { pending = 0, committed = 2, scheduledState = 3, completed = 4, failed = 5 };

__attribute__((objc_root_class))
@interface NSObject { Class isa; }
+ (Class)class;
+ (instancetype)new;
- (instancetype)init;
- (instancetype)retain;
- (id)copy;
- (id)description;
- (instancetype)autorelease;
- (void)release;
- (void)dealloc;
- (_Bool)isKindOfClass:(Class)cls;
- (void)doesNotRecognizeSelector:(SEL)sel;
- (_Bool)respondsToSelector:(SEL)sel;
@end
extern const char *sel_getName(SEL);
extern const char *class_getName(Class);
extern Class object_getClass(id);
#define TRACE_MISSING_SELECTOR \
- (void)doesNotRecognizeSelector:(SEL)sel { \
    GPU_TRACE(4, "unrecognized %s %s\n", class_getName(object_getClass(self)), sel_getName(sel)); \
    [super doesNotRecognizeSelector:sel]; \
}
@interface NSMutableArray : NSObject
- (void)addObject:(id)value;
- (id)objectAtIndex:(UInt)index;
- (id)lastObject;
- (UInt)count;
@end
@interface NSString : NSObject
+ (id)stringWithUTF8String:(const char *)text;
@property(readonly) UInt length;
@property(readonly) const char *UTF8String;
- (UInt)lengthOfBytesUsingEncoding:(UInt)encoding;
@end
@interface NSDictionary : NSObject
+ (id)dictionaryWithObject:(id)value forKey:(id)key;
- (NSMutableArray *)allKeys;
- (id)objectForKey:(id)key;
- (UInt)count;
@end
@interface MTLCompileOptions : NSObject
@property(readonly) UInt languageVersion;
@property(readonly) NSDictionary *preprocessorMacros;
@property(readonly) _Bool fastMathEnabled;
@end
@interface NSError : NSObject
+ (id)errorWithDomain:(id)domain code:(long)code userInfo:(id)info;
@end
@interface _MTLDevice : NSObject
- (id)newLibraryWithSource:(NSString *)source options:(id)options error:(id *)error;
- (id)newLibraryWithData:(id)data error:(id *)error;
- (id)newRenderPipelineStateWithDescriptor:(id)descriptor error:(id *)error;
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
@property(readonly) UInt resolveLevel, resolveSlice, resolveDepthPlane;
@property(readonly) id texture, resolveTexture;
@property(readonly) IuwpClearColor clearColor;
@property(readonly) double clearDepth;
@property(readonly) uint32_t clearStencil;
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
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc iosurface:(IOSurfaceRef)surface plane:(UInt)plane;
@end
@protocol MTLDeviceSPI <MTLDevice>
- (id)initWithAcceleratorPort:(unsigned)port;
- (UInt)featureProfile;
@end
@interface IUWPGPUDevice : _MTLDevice <MTLDevice, MTLDeviceSPI> {
    uint64_t registry;
    id adapterName;
    uint32_t verifiedSampleCounts;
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
    UInt purgeState;
}
@property(nonatomic, retain) IUWPGPUDevice *device;
@property(nonatomic, retain) id label;
@property(nonatomic) UInt size, resourceOptions, responsibleProcess;
@end

typedef void (^BufferDeallocator)(void *, UInt);
extern void *_Block_copy(const void *);
extern void _Block_release(const void *);
#ifdef IUWP_SYSTEM_GPU
// LLVM's freestanding block lowering emits a plain BLR. Firmware blocks
// store an arm64e address-diverse invoke pointer at byte offset 16.
typedef struct {
    void *isa;
    uint32_t flags, reserved;
    void (*invoke)(void *, void *, UInt);
} DisposeBlock;
typedef struct {
    void *isa;
    uint32_t flags, reserved;
    void (*invoke)(void *, id);
} CommandBlock;
#endif
static id bufferTexture(id buffer, MTLTextureDescriptor *desc, UInt offset, UInt row);
@interface IUWPGPUBuffer : NSObject {
@public
    uint32_t lock;
    void *storage;
    Range allocation;
    uint32_t stageHandle;
    UInt stageLength, stageStart;
    uint64_t stageEpoch;
    UInt purgeState;
    _Bool borrowed;
    _Atomic _Bool aliasable;
    BufferDeallocator dispose;
}
@property(nonatomic, retain) IUWPGPUHeap *heap;
@property(nonatomic, retain) id device, label;
@property(nonatomic) UInt length, resourceOptions, responsibleProcess;
@end
@implementation IUWPGPUBuffer
TRACE_MISSING_SELECTOR
- (UInt)setPurgeableState:(UInt)state {
    os_unfair_lock_lock(&lock);
    UInt previous = purgeState ? purgeState : 2;
    // Only discard owned bytes. Never overwrite imported or aliased memory.
    if (!borrowed && !_heap && state >= 2 && state <= 4) {
        if (state == 4 && previous != 4) {
            memset(storage, 0, _length);
            stageEpoch = 0;
        }
        purgeState = state;
    }
    os_unfair_lock_unlock(&lock);
    return previous;
}
- (UInt)storageMode { return (_resourceOptions >> 4) & 15; }
- (UInt)cpuCacheMode { return _resourceOptions & 15; }
- (UInt)hazardTrackingMode { return (_resourceOptions >> 8) & 3; }
- (UInt)allocatedSize { return allocation.size; }
- (UInt)heapOffset { return allocation.offset; }
- (void *)contents { return self.storageMode ? 0 : storage; }
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc offset:(UInt)offset bytesPerRow:(UInt)row {
    return bufferTexture(self, desc, offset, row);
}
- (id)newLinearTextureWithDescriptor:(MTLTextureDescriptor *)desc offset:(UInt)offset
                         bytesPerRow:(UInt)row bytesPerImage:(UInt)image {
    if (!desc || !row || (image && desc.height > image / row)) return 0;
    id result = bufferTexture(self, desc, offset, row);
    GPU_TRACE(24, "linear texture %lux%lu format=%lu usage=%lu off=%lu row=%lu image=%lu length=%lu success=%d\n",
              desc.width, desc.height, desc.pixelFormat, desc.usage, offset, row, image, _length, !!result);
    return result;
}
- (_Bool)isAliasable { return aliasable; }
- (void)makeAliasable {
    // Return just the reservation. Encoded operations keep their addresses
    // and retain the heap until completion, even after this range is reused.
    if (_heap && !aliasable) {
        os_unfair_lock_lock(&_heap->lock);
        Range **slot = &_heap->head;
        while (*slot && *slot != &allocation) slot = &(*slot)->next;
        if (*slot) {
            *slot = allocation.next;
            _heap->used -= allocation.size;
            aliasable = 1;
        }
        os_unfair_lock_unlock(&_heap->lock);
    }
}
- (void)dealloc {
    if (stageHandle) {
        iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=stageHandle});
        stageHandle = 0;
    }
    if (_heap) {
        [self makeAliasable];
        [_heap release];
    } else if (borrowed) {
#ifdef IUWP_SYSTEM_GPU
        if (dispose) BLOCK_INVOKE((DisposeBlock *)dispose)(dispose, storage, _length);
#else
        if (dispose) dispose(storage, _length);
#endif
        if (dispose) _Block_release(dispose);
    } else free(storage);
    [_label release];
    [_device release];
    [super dealloc];
}
@end

// Each slice holds a complete mip chain. For 3D textures the depth shrinks
// with the other axes, whereas array layers and cube faces never shrink.
typedef struct {
    TextureLevel level[15]; // 16384 through 1
    UInt count, slices, sliceBytes, texel, type, format, storage, usage, samples;
    UInt blockWidth, blockHeight;
    _Bool pvrtc;
} TextureLayout;

// Coordinates are texels in the public API and blocks in transfer storage.
static Size storageSize(const TextureLayout *l, Size s) {
    if (l->blockWidth) {
        s.width = (s.width + l->blockWidth - 1) / l->blockWidth;
        s.height = (s.height + l->blockHeight - 1) / l->blockHeight;
        if (l->pvrtc) {
            if (s.width < 2) s.width = 2;
            if (s.height < 2) s.height = 2;
        }
    }
    return s;
}

static _Bool compressedLayout(TextureLayout *l, UInt w, UInt h) {
    if (l->type != texture2D || (l->usage & renderTarget)) return 0;
    UInt f = l->format;
    if (f >= 160 && f <= 167) {
        if ((w & (w-1)) || (h & (h-1))) return 0;
        l->pvrtc = 1;
        l->blockWidth = f & 2 ? 4 : 8;
        l->blockHeight = 4;
        l->texel = 8;
        return 1;
    }
    // MTLPixelFormat ASTC sRGB and LDR. Index 5 is reserved in each range.
    static const uint8_t blocks[][2] = {
        {4,4},{5,4},{5,5},{6,5},{6,6},{0,0},{8,5},{8,6},
        {8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12}
    };
    UInt index = f >= 204 ? f - 204 : f - 186;
    if (index >= sizeof blocks / sizeof blocks[0] || !blocks[index][0]) return 0;
    l->blockWidth = blocks[index][0];
    l->blockHeight = blocks[index][1];
    l->texel = 16;
    return 1;
}
static _Bool makeLayout(TextureLayout *l, MTLTextureDescriptor *desc) {
    UInt w = desc.width, h = desc.height, d = desc.depth, layers = desc.arrayLength;
    l->type = desc.textureType;
    l->format = desc.pixelFormat;
    l->storage = desc.storageMode;
    l->usage = desc.usage;
    l->count = desc.mipmapLevelCount;
    l->samples = desc.sampleCount;
    if (l->type == textureMS) {
        // Only attachment storage is needed. The host owns the samples
        // until the pass resolves, with no guest-accessible linear shadow.
        if (!w || !h || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
            d != 1 || layers != 1 || l->count != 1 || (l->samples != 2 && l->samples != 4) ||
            l->storage != memoryless || l->usage != renderTarget ||
            (l->format != depth16 && l->format != depth32 && l->format != bgra8SRGB &&
             l->format != bgra8 && l->format != rgba8)) return 0;
        l->slices = 1;
        l->texel = l->format == depth16 ? 2 : 4;
        l->sliceBytes = w * h * l->texel * l->samples;
        l->level[0] = (TextureLevel){w,h,1,0,0,0};
        return l->sliceBytes <= IUWP_GPU_MAX_BYTES;
    }
    if (!w || !h || !d || !layers || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
        d > IUWP_GPU_MAX_DIMENSION || !l->count || l->count > sizeof l->level / sizeof l->level[0] ||
        l->samples != 1 || (l->storage && l->storage != privateStorage) ||
        (l->usage & ~(UInt)(shaderRead | shaderWrite | renderTarget | 0x10 | 0x10000))) return 0;
    if ((l->usage & shaderWrite) && (l->type != texture2D || l->count != 1 ||
        l->format == depth32 || l->format == stencil8 || l->format == depth32Stencil8)) return 0;
    if (l->type != texture3D && d != 1) return 0;
    if (l->type != textureArray && layers != 1) return 0;
    switch (l->type) {
        case texture1D:
            if (h != 1 || l->count != 1) return 0;
            l->slices = 1;
            break;
        case texture2D: case texture3D: case textureArray: l->slices = layers; break;
        case textureCube: if (w != h) return 0; l->slices = 6; break;
        default: return 0;
    }
    switch (l->format) {
        case a8: case r8: l->texel = 1; break;
        case r16: case rg8: l->texel = 2; break;
        case r16Uint: case r16Float: case r32Float: case rg32Float:
            // Single-level lookup tables used by the compositor.
            if (l->type != texture1D || (l->usage & renderTarget)) return 0;
            l->texel = l->format == rg32Float ? 8 : l->format == r32Float ? 4 : 2;
            break;
        case rg16Float: case rgba16Float:
            if (l->type != texture2D || l->count != 1) return 0;
            l->texel = l->format == rg16Float ? 4 : 8;
            break;
        case bgra8SRGB:
            if (l->type != texture2D || l->count != 1 || (l->usage & shaderWrite)) return 0;
            l->texel = 4;
            break;
        case rgba8: case bgra8: l->texel = 4; break;
        case stencil8:
            if (l->storage != privateStorage || l->type != texture2D || l->count != 1 ||
                l->usage != renderTarget) return 0;
            l->texel = 1;
            break;
        case depth32: case depth32Stencil8:
            if (l->storage != privateStorage) return 0;
            l->texel = l->format == depth32 ? 4 : 8;
            break;
    default: if ((l->usage & shaderWrite) || !compressedLayout(l, w, h)) return 0;
    }
    UInt decoded = 0;
    UInt budget = IUWP_GPU_MAX_BYTES / l->slices;
    l->sliceBytes = 0;
    for (UInt i = 0; i < l->count; ++i) {
        Size units = storageSize(l, (Size){w,h,d});
        if (l->blockWidth && (decoded += w * h * 4) > budget) return 0;
        UInt pitch = units.width * l->texel, image = pitch * units.height;
        if (d > (budget - l->sliceBytes) / image) return 0;
        l->level[i] = (TextureLevel){w, h, d, l->sliceBytes, pitch, image};
        l->sliceBytes += image * d;
        if (w == 1 && h == 1 && d == 1 && i + 1 < l->count) return 0;
        if (w > 1) w >>= 1;
        if (h > 1) h >>= 1;
        if (d > 1) d >>= 1;
    }
    return 1;
}

@interface IUWPGPUTexture : NSObject {
@public
    uint8_t *pixels;
    IUWPGPUBuffer *backing, *heapStorage, *imported;
    IUWPGPUTexture *parent;
    UInt parentLevel;
    void *surface;
    uint32_t surfaceID;
    uint32_t lock;
    TextureLayout layout;
    uint32_t attachment, resident, dirty, sampleHandle;
    UInt purgeState;
    _Bool framebufferOnly, layerDrawable;
}
@property(nonatomic, retain) id device, label;
@property(nonatomic) UInt responsibleProcess;
@property(readonly) UInt width, height, depth, pixelFormat, storageMode, usage, sampleCount;
@end

// Reserve a buffer range without exposing it as a linear texture view.
// Automatic heaps own one allocation. Live buffers retain the heap and
// contribute their range to its sorted list until the last release.
@implementation IUWPGPUHeap
TRACE_MISSING_SELECTOR
- (UInt)setPurgeableState:(UInt)state {
    // Volatile heaps remain allocated. Never discard live GPU resources.
    os_unfair_lock_lock(&lock);
    UInt previous = purgeState ? purgeState : 2;
    if (state == 2 || state == 3) purgeState = state;
    if (state == 4 && !head) {
        memset(storage, 0, _size);
        purgeState = state;
    }
    os_unfair_lock_unlock(&lock);
    return previous;
}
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

- (UInt)protectionOptions { return 0; }
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc {
    TextureLayout l = {0};
    GPU_TRACE(24, "heap texture %lux%lu format=%lu usage=%lu storage=%lu\n",
              desc.width, desc.height, desc.pixelFormat, desc.usage, desc.storageMode);
    if (!desc || !makeLayout(&l, desc) || l.storage != self.storageMode) return 0;
    IUWPGPUBuffer *range = [self newBufferWithLength:l.sliceBytes * l.slices options:self.resourceOptions];
    if (!range) return 0;
    IUWPGPUTexture *t = [IUWPGPUTexture new];
    if (!t) { [range release]; return 0; }
    t->layout = l;
    t->heapStorage = range;
    t->pixels = range->storage;
    t.device = self.device;
    return t;
}
@end

static id bufferTexture(id buffer, MTLTextureDescriptor *desc, UInt offset, UInt row) {
    IUWPGPUBuffer *b = buffer;
    TextureLayout l = {0};
    if (!desc || !makeLayout(&l, desc) || l.type != texture2D || l.blockWidth || l.count != 1 ||
        l.storage || b.storageMode || (l.usage & renderTarget) || (offset | row) % 16 ||
        offset > b.length || row < l.level[0].pitch ||
        row > (b.length - offset) / l.level[0].height) return 0;
    l.level[0].pitch = row;
    l.sliceBytes = l.level[0].image = row * l.level[0].height;
    IUWPGPUTexture *t = [IUWPGPUTexture new];
    if (!t) return 0;
    t->layout = l;
    t->backing = [b retain];
    t->pixels = (uint8_t *)b->storage + offset;
    t.device = b.device;
    return t;
}

typedef struct { uint8_t *start; UInt row, image; } TextureSpan;
static _Bool textureRegion(const TextureLayout *l, UInt slice, UInt level, Origin o, Size s) {
    if (l->type == textureMS || slice >= l->slices || level >= l->count) return 0;
    const TextureLevel *m = &l->level[level];
    if (!s.width || !s.height || !s.depth || o.x >= m->width || o.y >= m->height || o.z >= m->depth ||
        s.width > m->width - o.x || s.height > m->height - o.y || s.depth > m->depth - o.z) return 0;
    return 1;
}
// A single-level resident color texture needs CPU storage only for a
// transfer or CPU fallback. Once allocated the shadow never moves, since
// recorded blits retain addresses in it. Caller holds the texture lock or
// owns a newly created texture.
static _Bool ensurePixels(IUWPGPUTexture *t) {
    if (t->layout.type == textureMS) return 0;
    if (!t->pixels && !t->surface) t->pixels = calloc(t->layout.slices, t->layout.sliceBytes);
    return t->pixels != 0;
}
static _Bool regionOffset(const TextureLayout *l, UInt slice, UInt level, Origin o, Size s, UInt *offset) {
    if (!textureRegion(l, slice, level, o, s)) return 0;
    const TextureLevel *m = &l->level[level];
    if (l->blockWidth) {
        if (l->pvrtc && (s.width != m->width || s.height != m->height)) return 0;
        if (o.x % l->blockWidth || o.y % l->blockHeight ||
            (s.width % l->blockWidth && o.x + s.width != m->width) ||
            (s.height % l->blockHeight && o.y + s.height != m->height)) return 0;
        o.x /= l->blockWidth;
        o.y /= l->blockHeight;
    }
    *offset = slice * l->sliceBytes + m->offset + o.z * m->image + o.y * m->pitch + o.x * l->texel;
    return 1;
}
static _Bool textureSpan(IUWPGPUTexture *t, UInt slice, UInt level, Origin o, Size s, TextureSpan *span) {
    UInt offset;
    if (!t || t->surface || !regionOffset(&t->layout, slice, level, o, s, &offset)) return 0;
    const TextureLevel *m = &t->layout.level[level];
    os_unfair_lock_lock(&t->lock);
    _Bool ready = ensurePixels(t);
    if (ready) *span = (TextureSpan){t->pixels + offset, m->pitch, m->image};
    os_unfair_lock_unlock(&t->lock);
    if (!ready) return 0;
    return 1;
}

// Validate the last active byte without overflowing caller-supplied strides.
static _Bool linearFits(UInt available, UInt bytes, Size s, UInt row, UInt image) {
    if (row < bytes || bytes > available || s.height - 1 > (available - bytes) / row) return 0;
    UInt active = (s.height - 1) * row + bytes;
    if (!image) return s.depth == 1;
    return image >= active && s.depth - 1 <= (available - active) / image;
}

static void copyRows(TextureSpan from, TextureSpan to, Size s, UInt bytes, _Bool reverse) {
    if (from.row == bytes && to.row == bytes) {
        bytes *= s.height;
        s.height = 1;
    }
    for (UInt i = 0; i < s.depth; ++i) {
        UInt z = reverse ? s.depth - i - 1 : i;
        for (UInt j = 0; j < s.height; ++j) {
            UInt y = reverse ? s.height - j - 1 : j;
            memmove(to.start + z * to.image + y * to.row, from.start + z * from.image + y * from.row, bytes);
        }
    }
}

// ImageIO's pre-twiddled ATX files store these same linear blocks. Freeze
// geometry at query time. The caller owns the memory, including page padding.
typedef struct { uint64_t format, version; } LayoutWatermark;
@interface IUWPGPUTextureLayout : NSObject {
@public
    TextureLayout layout;
    SizeAndAlign allocation;
}
@end

static void layoutTransfer(const TextureLayout *l, void *memory, void *linear, UInt offset,
                           UInt row, UInt image, UInt slice, UInt level, Region r, _Bool read) {
    UInt start;
    if (!memory || !linear || offset > SIZE_MAX - (uintptr_t)linear ||
        l->sliceBytes * l->slices > SIZE_MAX - (uintptr_t)memory ||
        !regionOffset(l, slice, level, r.origin, r.size, &start)) return;
    Size blocks = storageSize(l, r.size);
    UInt bytes = blocks.width * l->texel;
    if (!linearFits(SIZE_MAX - (uintptr_t)linear - offset, bytes, blocks, row, image)) return;
    TextureSpan texture = {(uint8_t *)memory + start, l->level[level].pitch, l->level[level].image};
    TextureSpan external = {(uint8_t *)linear + offset, row, image};
    if (read) copyRows(texture, external, blocks, bytes, 0);
    else copyRows(external, texture, blocks, bytes, 0);
    GPU_TRACE(8, "layout %s level=%lu slice=%lu bytes=%lu rows=%lu\n",
              read ? "read" : "write", level, slice, bytes, blocks.height);
}

@implementation IUWPGPUTextureLayout
TRACE_MISSING_SELECTOR
- (UInt)size { return allocation.size; }
- (UInt)alignment { return allocation.align; }
- (Size)copyGranularity {
    return layout.blockWidth ? (Size){layout.blockWidth, layout.blockHeight, 1} : (Size){1, 1, 1};
}
// A private device identifier for files written with this linear layout.
- (LayoutWatermark)watermark { return (LayoutWatermark){0x454e494c50575549ull, 1}; } // IUWPLINE
- (void)initializeTextureMemory:(void *)memory {
    if (memory && allocation.size <= SIZE_MAX - (uintptr_t)memory) memset(memory, 0, allocation.size);
}
- (void)finalizeTextureMemory:(void *)memory {
    (void)memory; // No deferred swizzle or staging buffer.
}
- (void)copyFromLinearBytes:(const void *)bytes linearOffset:(UInt)offset
          linearBytesPerRow:(UInt)row linearBytesPerImage:(UInt)image
            toTextureMemory:(void *)memory textureSlice:(UInt)slice textureLevel:(UInt)level
              textureRegion:(Region)region {
    layoutTransfer(&layout, memory, (void *)bytes, offset, row, image, slice, level, region, 0);
}
- (void)copyFromTextureMemory:(const void *)memory textureSlice:(UInt)slice textureLevel:(UInt)level
                textureRegion:(Region)region toLinearBytes:(void *)bytes linearOffset:(UInt)offset
            linearBytesPerRow:(UInt)row linearBytesPerImage:(UInt)image {
    layoutTransfer(&layout, (void *)memory, bytes, offset, row, image, slice, level, region, 1);
}
@end

// Call with the texture locked, or during final release. The Vulkan copy is
// immutable until a CPU upload, blit, render or purge changes the source.
static void invalidateSample(IUWPGPUTexture *t) {
    if (!t->sampleHandle) return;
    iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=t->sampleHandle});
    t->sampleHandle = 0;
}

enum { blitDepth = 1, blitStencil = 2, colorAspect = 4 };
static _Bool renderColor(UInt format) {
    return format == bgra8 || format == bgra8SRGB || format == rgba8 ||
           format == rg16Float || format == rgba16Float;
}
static _Bool isResidentColor(IUWPGPUTexture *t) {
    return t && !t->parent && t->layout.type == texture2D && t->layout.count == 1 &&
           (t->surface ? (t.pixelFormat == bgra8 || t.pixelFormat == bgra8SRGB) : renderColor(t.pixelFormat));
}
static _Bool transferColor(IUWPGPUTexture *t, _Bool upload) {
    uint32_t w = t.width, h = t.height, aspect = 0;
    // The mailbox counts 32-bit words. A 64-bit texel occupies two.
    if (t.pixelFormat == rgba16Float) {
        aspect = rgba16Float;
        if (w <= IUWP_GPU_MAX_DIMENSION / 2) w *= 2;
        else h *= 2;
    }
    return iuwp_gpu_command((IuwpGpuRequest){.op=upload ? IuwpWriteAspect : IuwpReadAspect,
        .a=t->attachment, .b=aspect, .width=w, .height=h, .pixels=(uintptr_t)t->pixels}) != 0;
}
// Call with t->lock held. Keeps single-level 2D color targets GPU-resident
// across render passes and samples until CPU access or presentation.
static _Bool syncColor(IUWPGPUTexture *t, _Bool upload) {
    if (!isResidentColor(t)) return 1;
    // An IOSurface attachment already owns the live image. The host keeps its
    // GPU copy coherent with those pages; there is no client-side shadow to upload.
    if (t->surface) return t->attachment != 0;
    if (upload) {
        if (!t->attachment) {
            uint32_t wh[] = {(uint32_t)t.width, (uint32_t)t.height};
            t->attachment = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpAttachment,
                .a=(uint32_t)t.pixelFormat, .data=(uintptr_t)wh, .length=sizeof wh});
            if (!t->attachment) return 0;
        }
        if (t->resident & colorAspect) return 1;
        if (!transferColor(t, 1)) return 0;
        t->resident |= colorAspect;
        t->dirty &= ~colorAspect;
        return 1;
    }
    if (!ensurePixels(t)) return 0;
    if (!(t->dirty & colorAspect)) return 1;
    if (!transferColor(t, 0)) return 0;
    t->dirty &= ~colorAspect;
    return 1;
}

static _Bool readSurfaceColor(IUWPGPUTexture *t, void *pixels) {
    return pixels && t->attachment && iuwp_gpu_command((IuwpGpuRequest){.op=IuwpReadAspect,
        .a=t->attachment, .b=0, .width=(uint32_t)t.width, .height=(uint32_t)t.height,
        .pixels=(uintptr_t)pixels});
}
static _Bool writeSurfaceColor(IUWPGPUTexture *t, const void *pixels) {
    return pixels && t->attachment && iuwp_gpu_command((IuwpGpuRequest){.op=IuwpWriteAspect,
        .a=t->attachment, .b=0, .width=(uint32_t)t.width, .height=(uint32_t)t.height,
        .pixels=(uintptr_t)pixels});
}

// IOSurface-backed textures never keep a persistent CPU mirror. Full tightly
// packed transfers use the caller's buffer; partial or padded transfers use a
// bounded one-shot staging buffer and preserve the untouched pixels.
static void transferSurface(IUWPGPUTexture *t, void *data, UInt row, UInt image, Region region,
                            UInt level, UInt slice, _Bool upload) {
    if (!data || !t->surface || !t->attachment || !textureRegion(&t->layout, slice, level, region.origin, region.size) ||
        slice || level || region.size.depth != 1) return;
    UInt bytes = region.size.width * t->layout.texel;
    if (!linearFits(SIZE_MAX - (uintptr_t)data, bytes, region.size, row, image)) return;
    _Bool full = !region.origin.x && !region.origin.y && !region.origin.z &&
                 region.size.width == t.width && region.size.height == t.height;
    _Bool tight = row == t.width * t->layout.texel;
    if (!upload && full && tight) {
        if (!readSurfaceColor(t, data)) {
            t->dirty |= colorAspect;
            GPU_TRACE(8, "surface read failed %lux%lu\n", t.width, t.height);
        } else t->dirty &= ~colorAspect;
        return;
    }
    if (upload && full && tight) {
        invalidateSample(t);
        if (!writeSurfaceColor(t, data)) {
            t->resident &= ~colorAspect;
            t->dirty |= colorAspect;
            GPU_TRACE(8, "surface write failed %lux%lu\n", t.width, t.height);
        } else {
            t->resident |= colorAspect;
            t->dirty &= ~colorAspect;
        }
        return;
    }
    UInt total = t.width * t.height * t->layout.texel;
    uint8_t *staging = calloc(1, total);
    if (!staging) return;
    if (!readSurfaceColor(t, staging)) {
        t->dirty |= colorAspect;
        GPU_TRACE(8, "surface staging read failed %lux%lu\n", t.width, t.height);
        free(staging);
        return;
    }
    if (upload) {
        for (UInt y = 0; y < region.size.height; ++y) {
            UInt dst = (region.origin.y + y) * t.width * t->layout.texel +
                       region.origin.x * t->layout.texel;
            memcpy(staging + dst, (const uint8_t *)data + y * row, bytes);
        }
        invalidateSample(t);
        if (!writeSurfaceColor(t, staging)) {
            t->resident &= ~colorAspect;
            t->dirty |= colorAspect;
            GPU_TRACE(8, "surface staging write failed %lux%lu\n", t.width, t.height);
        } else {
            t->resident |= colorAspect;
            t->dirty &= ~colorAspect;
        }
    } else {
        for (UInt y = 0; y < region.size.height; ++y) {
            UInt src = (region.origin.y + y) * t.width * t->layout.texel +
                       region.origin.x * t->layout.texel;
            memcpy((uint8_t *)data + y * row, staging + src, bytes);
        }
        t->dirty &= ~colorAspect;
    }
    free(staging);
}

@implementation IUWPGPUTexture
TRACE_MISSING_SELECTOR
- (UInt)pixelFormat { return layout.format; }
- (UInt)textureType { return layout.type; }
- (id)newTextureViewWithPixelFormat:(UInt)format {
    // Only a same-format full-resource view has identical sample semantics.
    return format == layout.format ? [self retain] : 0;
}
- (id)newTextureViewWithPixelFormat:(UInt)format textureType:(UInt)type
                            levels:(ByteRange)levels slices:(ByteRange)slices {
    if (format != layout.format || type != texture2D || type != layout.type ||
        slices.location || slices.length != 1 || levels.location >= layout.count) return 0;
    if (!levels.location && levels.length == layout.count) return [self retain];
    // QuartzCore samples one level of a downsampled image. The mip chain
    // already has stable CPU storage, retained by the view through its parent.
    if (levels.length != 1 || surface || backing || !pixels || layout.blockWidth ||
        (layout.usage && !(layout.usage & shaderRead))) return 0;
    IUWPGPUTexture *view = [IUWPGPUTexture new];
    if (!view) return 0;
    TextureLevel level = layout.level[levels.location];
    view->parent = [self retain];
    view->parentLevel = levels.location;
    view->pixels = pixels + level.offset;
    level.offset = 0;
    view->layout = layout;
    view->layout.usage = shaderRead;
    view->layout.sliceBytes = level.image;
    view->layout.count = 1;
    view->layout.level[0] = level;
    view.device = self.device;
    return view;
}
- (UInt)width { return layout.level[0].width; }
- (UInt)height { return layout.level[0].height; }
- (UInt)depth { return layout.level[0].depth; }
- (UInt)mipmapLevelCount { return layout.count; }
- (UInt)sampleCount { return layout.samples ? layout.samples : 1; }
- (UInt)arrayLength { return layout.type == textureArray ? layout.slices : 1; }
- (UInt)storageMode { return layout.storage; }
- (UInt)usage { return layout.usage; }
- (UInt)allocatedSize { return layout.sliceBytes * layout.slices; }
- (_Bool)isFramebufferOnly { return framebufferOnly; }
- (_Bool)allowGPUOptimizedContents { return 1; }
- (_Bool)isSparse { return 0; }
- (_Bool)isAliasable { return [heapStorage isAliasable]; }
- (void)makeAliasable { [heapStorage makeAliasable]; }
- (id)rootResource { return parent; }
- (id)parentTexture { return parent; }
- (UInt)parentRelativeLevel { return parentLevel; }
- (UInt)parentRelativeSlice { return 0; }
- (id)buffer { return backing; }
- (UInt)bufferOffset { return backing ? pixels - (uint8_t *)backing->storage : 0; }
- (UInt)bufferBytesPerRow { return backing ? layout.level[0].pitch : 0; }
- (UInt)cpuCacheMode { return 0; }
- (UInt)hazardTrackingMode { return 0; }
- (UInt)resourceOptions { return layout.storage << 4; }
- (void *)iosurface { return surface; }
- (UInt)iosurfacePlane { return 0; }
- (id)heap { return heapStorage.heap; }
- (UInt)heapOffset { return heapStorage.heapOffset; }
- (UInt)protectionOptions { return 0; }
- (UInt)setPurgeableState:(UInt)state {
    enum { keepCurrent = 1, nonVolatile = 2, volatileContents = 3, empty = 4 };
    os_unfair_lock_lock(&lock);
    UInt previous = purgeState ? purgeState : nonVolatile;
    if (surface || backing || parent || imported) {
        os_unfair_lock_unlock(&lock);
        return previous;
    }
    // Keep volatile contents resident until explicitly discarded. Encoded blits
    // hold addresses in this allocation, so empty it in place.
    if (state > keepCurrent && state <= empty) {
        if (state == empty && previous != empty) {
            invalidateSample(self);
            if (pixels) memset(pixels, 0, self.allocatedSize);
            resident = dirty = 0;
        }
        purgeState = state;
    }
    os_unfair_lock_unlock(&lock);
    return previous;
}
- (void)transfer:(void *)data row:(UInt)row image:(UInt)image region:(Region)region
           level:(UInt)level slice:(UInt)slice upload:(_Bool)upload {
    if (!data || (upload && imported)) return;
    if (parent) {
        if (!level && !slice) [parent transfer:data row:row image:image region:region
            level:parentLevel slice:0 upload:upload];
        return;
    }
    if (surface) {
        os_unfair_lock_lock(&lock);
        transferSurface(self, data, row, image, region, level, slice, upload);
        os_unfair_lock_unlock(&lock);
        return;
    }
    if (layout.type == texture1D && !row) row = layout.level[0].pitch;
    TextureSpan local, external = {data, row, image};
    // Accept replaceRegion uploads into the internal color staging image. The
    // backend consumes this copy at submission. Private reads still require a blit.
    if (layout.storage && (!upload || layout.format == depth32 || layout.format == stencil8 ||
                           layout.format == depth32Stencil8)) return;
    if (!data || !textureSpan(self, slice, level, region.origin, region.size, &local)) return;
    region.size = storageSize(&layout, region.size);
    UInt bytes = region.size.width * layout.texel;
    if (!row && layout.pvrtc) external.row = row = bytes;
    if (!linearFits(SIZE_MAX - (uintptr_t)data, bytes, region.size, row, image)) return;
    os_unfair_lock_lock(&lock);
    if (upload) {
        _Bool full = layout.count == 1 && layout.slices == 1 && !slice && !level &&
                     !region.origin.x && !region.origin.y && !region.origin.z &&
                     region.size.width == layout.level[0].width &&
                     region.size.height == layout.level[0].height && region.size.depth == 1;
        if (!full && (dirty & colorAspect) && !syncColor(self, 0)) {
            os_unfair_lock_unlock(&lock);
            return;
        }
        invalidateSample(self);
        resident &= ~colorAspect;
        dirty &= ~colorAspect;
        copyRows(external, local, region.size, bytes, 0);
    } else {
        if ((dirty & colorAspect) && !syncColor(self, 0)) {
            os_unfair_lock_unlock(&lock);
            return;
        }
        copyRows(local, external, region.size, bytes, 0);
    }
    os_unfair_lock_unlock(&lock);
}
- (void)getBytes:(void *)dst bytesPerRow:(UInt)row fromRegion:(Region)r mipmapLevel:(UInt)level {
    [self transfer:dst row:row image:0 region:r level:level slice:0 upload:0];
}
- (void)getBytes:(void *)dst bytesPerRow:(UInt)row bytesPerImage:(UInt)image fromRegion:(Region)r
     mipmapLevel:(UInt)level slice:(UInt)slice {
    [self transfer:dst row:row image:image region:r level:level slice:slice upload:0];
}
- (void)replaceRegion:(Region)r mipmapLevel:(UInt)level withBytes:(const void *)src bytesPerRow:(UInt)row {
    [self transfer:(void *)src row:row image:0 region:r level:level slice:0 upload:1];
}
- (void)replaceRegion:(Region)r mipmapLevel:(UInt)level slice:(UInt)slice withBytes:(const void *)src
          bytesPerRow:(UInt)row bytesPerImage:(UInt)image {
    [self transfer:(void *)src row:row image:image region:r level:level slice:slice upload:1];
}
- (void)dealloc {
    invalidateSample(self);
    if (attachment) iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease,.a=attachment});
    if (parent) [parent release];
    else if (heapStorage) [heapStorage release];
    else if (backing) [backing release];
    else if (imported) [imported release];
    else free(pixels);
    if (surface) CFRelease(surface);
    [_label release];
    [_device release];
    [super dealloc];
}
@end

extern void dispatch_async_f(id, void *, void (*)(void *));
#ifndef IUWP_SYSTEM_GPU
extern id dispatch_queue_create(const char *, void *);
extern int usleep(unsigned);
#endif
@interface NSURL : NSObject
- (_Bool)isFileURL;
+ (instancetype)fileURLWithPath:(NSString *)path;
@end
@interface NSBundle : NSObject
+ (instancetype)mainBundle;
- (NSURL *)URLForResource:(NSString *)name withExtension:(NSString *)extension;
@end
@interface NSData : NSObject
+ (instancetype)dataWithContentsOfURL:(NSURL *)url options:(UInt)options error:(id *)error;
@property(readonly) const void *bytes;
@property(readonly) UInt length;
@end
@interface IUWPGPUQueue : NSObject {
@public
    uint32_t lock;
    PassGrouping grouping;
#ifdef IUWP_SYSTEM_GPU
    _Bool checkedQueueing, supportsQueueing;
#endif
}
@property(nonatomic, retain) id device, label;
// QuartzCore configures these before the first commit in both modes.
@property(nonatomic, retain) id submissionQueue;
// Retain QuartzCore's scheduling hints. The worker has one serial GPU queue.
@property(nonatomic, getter=getGPUPriority) UInt GPUPriority;
@property(nonatomic, getter=getBackgroundGPUPriority) UInt backgroundGPUPriority;
@property(nonatomic, retain) id completionQueue;
@end

static uint32_t drainResidentPasses(void) {
    return iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDrawResident, .b=IUWP_GPU_CONTINUE_PASS});
}

// Called before publishing the queue or under its commit lock. Older bridges
// reject an empty drain, so they never see a continuation on a real draw.
static _Bool canGroupPasses(IUWPGPUQueue *queue) {
    if (!queue) return 0;
    if (queue->grouping == passesProbe) {
        queue->grouping = drainResidentPasses() == 1 ? passesGrouped : passesSeparate;
        GPU_TRACE(4, "pass groups=%d\n", queue->grouping == passesGrouped);
    }
    return queue->grouping == passesGrouped;
}

// Encoders record operations in command order. The command buffer owns the
// encoders, including the resources needed through synchronous submission.
@interface IUWPGPUEncoder : NSObject {
@public
    _Bool ended, invalid, keep;
    _Bool queueLast, intermediate;
    IUWPGPUQueue *executingQueue; // Borrowed under the commit lock.
    enum { noResidentDraw, residentAppended, residentSubmitted } lastResidentDraw;
    uint32_t drawToken;
    IUWPGPUTexture *presentTarget; // Borrowed during synchronous execution only.
    id device;
}
@property(nonatomic, retain) id label;
- (int)execute;
- (int)executeWithEpoch:(uint64_t)epoch;
@end
@implementation IUWPGPUEncoder
TRACE_MISSING_SELECTOR
- (void)pushDebugGroup:(id)name { (void)name; }
- (void)popDebugGroup {}
- (void)insertDebugSignpost:(id)name { (void)name; }
- (void)endEncoding { ended = 1; }
- (int)execute { return -1; }
- (int)executeWithEpoch:(uint64_t)epoch { (void)epoch; return [self execute]; }
- (void)dealloc {
    [device release];
    [_label release];
    [super dealloc];
}
@end

// The texture lock serializes changes of ownership between the blitter and GPU.
static _Bool syncAspects(IUWPGPUTexture *t, unsigned mask, _Bool upload) {
    if (t->layout.type == textureMS) return !mask;
    mask &= upload ? ~t->resident : t->dirty;
    if (!mask) return 1;
    UInt count = t.width * t.height;
    if (t.pixelFormat == stencil8) {
        // The bridge transports whole words even for byte-wide stencil rows.
        // Never let it read or write beyond the compact shadow allocation.
        if (mask != blitStencil) return 0;
        uint8_t *plane = calloc(count, 4);
        if (!plane) return 0;
        if (upload) memcpy(plane, t->pixels, count);
        _Bool ok = !!iuwp_gpu_command((IuwpGpuRequest){.op=upload ? IuwpWriteAspect : IuwpReadAspect,
            .a=t->attachment, .width=t.width, .height=t.height, .pixels=(uintptr_t)plane});
        if (ok) {
            if (!upload) memcpy(t->pixels, plane, count);
            t->resident |= mask;
            t->dirty &= ~mask;
        }
        free(plane);
        return ok;
    }
    _Bool combined = t.pixelFormat == depth32Stencil8;
    uint8_t *plane = combined ? calloc(count, 4) : t->pixels;
    if (!plane) return 0;
    _Bool ok = 1;
    for (unsigned bit = 1; bit <= 2; bit <<= 1) {
        if (!(mask & bit)) continue;
        UInt size = bit == blitDepth ? 4 : 1, offset = bit == blitDepth ? 0 : 4;
        if (combined && upload) {
            for (UInt i = 0; i < count; ++i) memcpy(plane + i * size, t->pixels + i * 8 + offset, size);
        }
        ok = !!iuwp_gpu_command((IuwpGpuRequest){.op=upload ? IuwpWriteAspect : IuwpReadAspect,
            .a=t->attachment, .b=combined ? bit : 0, .width=t.width, .height=t.height, .pixels=(uintptr_t)plane});
        if (!ok) break;
        if (combined && !upload) {
            for (UInt i = 0; i < count; ++i) memcpy(t->pixels + i * 8 + offset, plane + i * size, size);
        }
        t->resident |= bit;
        t->dirty &= ~bit;
    }
    if (combined) free(plane);
    return ok;
}

// D32S8 uses one float and one stencil byte padded to eight bytes per texel.
// Updating a single aspect must preserve the other even on a shared attachment.
static void clearAspects(IUWPGPUTexture *t, _Bool depth, float z, _Bool stencil, uint8_t ref) {
    if (t->layout.type == textureMS) return;
    if (t->surface) return;
    UInt count = t.width * t.height, stride = t->layout.texel;
    os_unfair_lock_lock(&t->lock);
    unsigned changed = depth | (stencil << 1);
    t->resident &= ~changed;
    t->dirty &= ~changed;
    if (t.pixelFormat == stencil8) {
        memset(t->pixels, ref, count);
    } else if (depth && (stencil || stride == 4)) {
        uint8_t value[8] = {0};
        memcpy(value, &z, sizeof z);
        if (stencil) value[4] = ref;
        UInt bytes = count * stride;
        if (!ref && z == 0) memset(t->pixels, 0, bytes);
        else {
            // Double the initialized prefix to avoid a translated loop per pixel.
            memcpy(t->pixels, value, stride);
            for (UInt n = stride; n < bytes; n *= 2)
                memcpy(t->pixels + n, t->pixels, n < bytes - n ? n : bytes - n);
        }
    } else {
        for (UInt i = 0; i < count; ++i) {
            if (depth) __builtin_memcpy(t->pixels + i * stride, &z, sizeof z);
            else t->pixels[i * stride + 4] = ref;
        }
    }
    os_unfair_lock_unlock(&t->lock);
}

static _Bool validAspect(Attachment *a, IUWPGPUTexture *color, _Bool stencil) {
    IUWPGPUTexture *t = a.texture;
    if (!t) return 1;
    return [t isKindOfClass:[IUWPGPUTexture class]] && t.device == color.device &&
           t.width == color.width && t.height == color.height && (!t.usage || (t.usage & renderTarget)) &&
           t.sampleCount == color.sampleCount &&
           (t.pixelFormat == depth32Stencil8 ||
            (stencil ? t.pixelFormat == stencil8 : (t.pixelFormat == depth32 || t.pixelFormat == depth16))) &&
           (t.sampleCount == 1 || (a.loadAction != 1 && !a.storeAction)) &&
           !a.level && !a.slice && !a.depthPlane && !a.resolveTexture &&
           a.loadAction <= loadClear && a.storeAction <= store;
}

typedef struct { double x, y, width, height, nearZ, farZ; } Viewport;
typedef struct { UInt x, y, width, height; } Scissor;
extern id dispatch_data_create_map(id, const void **, size_t *);
extern size_t dispatch_data_get_size(id);
extern size_t strlen(const char *);

// Object names are local to the application's presentation endpoint.
@interface IUWPGPUObject : NSObject {
@public
    uint32_t handle;
}
@property(nonatomic, retain) id device, label;
@end
@implementation IUWPGPUObject
TRACE_MISSING_SELECTOR
- (void)dealloc {
    if (handle) iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=handle});
    [_device release];
    [_label release];
    [super dealloc];
}
@end
@interface IUWPGPUFunction : IUWPGPUObject
@property(nonatomic, copy) NSString *name;
@end
@implementation IUWPGPUFunction
- (UInt)functionType { return handle >> 28; }
- (void)dealloc { [_name release]; [super dealloc]; }
@end
@interface ComputeDescriptor : NSObject
@property(readonly) IUWPGPUFunction *computeFunction;
@property(readonly) id label;
@property(readonly) UInt maxTotalThreadsPerThreadgroup;
@property(readonly) _Bool supportIndirectCommandBuffers;
@end
@interface IUWPGPUComputePipeline : IUWPGPUObject
@property(nonatomic) UInt maxTotalThreadsPerThreadgroup, threadExecutionWidth, staticThreadgroupMemoryLength;
@end
@implementation IUWPGPUComputePipeline
- (_Bool)supportIndirectCommandBuffers { return 0; }
@end
@interface ConstantValues : NSObject
- (NSMutableArray *)newIndexedConstantArray;
- (NSMutableArray *)newNamedConstantArray;
@end
@interface IndexedConstant : NSObject
@property(readonly) UInt index, dataType;
@property(readonly) NSString *name;
@property(readonly) const void *data;
@end
typedef struct { uint32_t index, type; uint8_t bytes[32]; } ConstantRecord;
_Static_assert(sizeof(ConstantRecord) == 40, "WSM function constant ABI");
static UInt constantSize(UInt type) {
    // MTLDataType scalar followed by its two-, three- and four-lane vectors.
    static const struct { unsigned first, width; } families[] = {
        {3,4}, {16,2}, {29,4}, {33,4}, {37,2}, {41,2}, {45,1}, {49,1}, {53,1}, {81,8}, {85,8}
    };
    for (UInt i = 0; i < sizeof families / sizeof families[0]; ++i) {
        UInt delta = type - families[i].first;
        if (delta < 4) return (delta + 1) * families[i].width;
    }
    return 0;
}
@interface FunctionDescriptor : NSObject
@property(readonly) NSString *name;
@property(readonly) ConstantValues *constantValues;
@end
@interface IUWPGPULibrary : IUWPGPUObject {
@public
    uint8_t *metadata;
    size_t metadataSize;
}
@end
@implementation IUWPGPULibrary
- (void)dealloc { free(metadata); [super dealloc]; }
- (id)newFunction:(NSString *)name indexed:(NSMutableArray *)values named:(NSMutableArray *)named {
    UInt length = [name lengthOfBytesUsingEncoding:4]; // NSUTF8StringEncoding
    if (!length || length > 1024) return 0;
    const char *bytes = name.UTF8String;
    if (!bytes || strlen(bytes) != length) return 0;
    IUWPGPUFunction *f = [IUWPGPUFunction new];
    if (!f) return 0;
    IuwpGpuRequest request = {.op=IuwpFunction, .a=handle, .data=(uintptr_t)bytes, .length=(uint32_t)length};
    uint8_t *payload = 0;
    if (values || named) {
        UInt indexed = values.count, names = named.count;
        if (indexed > 65536 || names > 65536 - indexed) goto invalid;
        UInt count = indexed + names;
        MetalSpan constants = names ? metalConstants(metadata, metadataSize, bytes, length) : (MetalSpan){0};
        UInt used = 0;
        request.b = (uint32_t)length;
        request.length = (uint32_t)(length + 1 + count * sizeof(ConstantRecord));
        payload = calloc(1, request.length);
        if (!payload) goto invalid;
        memcpy(payload, bytes, length);
        for (UInt i = 0; i < count; ++i) {
            IndexedConstant *item = i < indexed ? [values objectAtIndex:i] : [named objectAtIndex:i - indexed];
            UInt type = item.dataType, size = constantSize(type), index;
            if (i < indexed) index = item.index;
            else {
                NSString *key = item.name;
                int found = metalConstantIndex(constants, key.UTF8String, [key lengthOfBytesUsingEncoding:4], type);
                // Metal allows a constant set to be shared across functions.
                if (found == -1) continue;
                if (found < 0) goto invalid;
                index = (UInt)found;
            }
            if (!size || index > UINT16_MAX || !item.data) goto invalid;
            ConstantRecord record = {.index=(uint32_t)index, .type=(uint32_t)type};
            memcpy(record.bytes, item.data, size);
            memcpy(payload + length + 1 + used++ * sizeof record, &record, sizeof record);
        }
        GPU_TRACE(24, "function %s constants=%lu/%lu\n", bytes, used, count);
        request.length = (uint32_t)(length + 1 + used * sizeof(ConstantRecord));
        request.data = (uintptr_t)payload;
    }
    f->handle = iuwp_gpu_command(request);
    free(payload);
    if (!f->handle) { [f release]; return 0; }
    f.device = self.device;
    f.name = name;
    return f;
invalid:
    free(payload);
    [f release];
    return 0;
}
- (id)newFunctionWithName:(NSString *)name { return [self newFunction:name indexed:0 named:0]; }
- (id)newFunctionWithName:(NSString *)name constantValues:(ConstantValues *)values error:(id *)error {
    id f = 0;
    if (!values) f = [self newFunctionWithName:name];
    else if ([values respondsToSelector:@selector(newIndexedConstantArray)] &&
             [values respondsToSelector:@selector(newNamedConstantArray)]) {
        NSMutableArray *indexed = [values newIndexedConstantArray];
        NSMutableArray *named = [values newNamedConstantArray];
        if (indexed || named) f = [self newFunction:name indexed:indexed named:named];
        GPU_TRACE(12, "specialize indexed=%lu named=%lu success=%d\n", indexed.count, named.count, !!f);
        [indexed release];
        [named release];
    }
    if (!f && error) *error = [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:3 userInfo:0];
    return f;
}
- (id)newFunctionWithDescriptor:(FunctionDescriptor *)desc error:(id *)error {
    return [self newFunctionWithName:desc.name constantValues:desc.constantValues error:error];
}
@end
@interface SamplerDescriptor : NSObject
@property(readonly) UInt minFilter, magFilter, mipFilter, sAddressMode, tAddressMode, rAddressMode;
@property(readonly) UInt maxAnisotropy, compareFunction, borderColor, reductionMode;
@property(readonly) _Bool normalizedCoordinates, supportArgumentBuffers, lodAverage;
@property(readonly) float lodMinClamp, lodMaxClamp, lodBias;
@property(readonly) id label;
@end
typedef struct {
    uint32_t min, mag, mip, s, t, r, anisotropy, compare, border, reduction;
    uint32_t normalized, argumentBuffers, average;
    float minLod, maxLod, bias;
} SamplerState;
_Static_assert(sizeof(SamplerState) == 64, "WSM sampler ABI");
@interface IUWPGPUSampler : IUWPGPUObject {
@public
    SamplerState state;
}
@end
@implementation IUWPGPUSampler
@end
@interface IUWPGPUPipeline : IUWPGPUObject {
@public UInt colorFormat, sampleCount;
    uint32_t fragmentTextures;
}
@end
@implementation IUWPGPUPipeline
@end
@interface PipelineColor : NSObject
@property(readonly) UInt pixelFormat, writeMask;
@property(readonly) UInt sourceRGBBlendFactor, destinationRGBBlendFactor, rgbBlendOperation;
@property(readonly) UInt sourceAlphaBlendFactor, destinationAlphaBlendFactor, alphaBlendOperation;
- (_Bool)isBlendingEnabled;
@end
@interface VertexAttribute : NSObject
@property(readonly) UInt format, offset, bufferIndex;
@end
@interface VertexLayout : NSObject
@property(readonly) UInt stride, stepFunction, stepRate;
@end
@interface VertexDescriptor : NSObject
@property(readonly) Attachments *attributes, *layouts;
@end
@interface PipelineDescriptor : NSObject
@property(readonly) IUWPGPUFunction *vertexFunction, *fragmentFunction;
@property(readonly) Attachments *colorAttachments;
@property(readonly) UInt depthAttachmentPixelFormat, stencilAttachmentPixelFormat, rasterSampleCount;
@property(readonly) VertexDescriptor *vertexDescriptor;
- (_Bool)isAlphaToCoverageEnabled;
- (_Bool)isAlphaToOneEnabled;
- (_Bool)isRasterizationEnabled;
@end
typedef struct {
    uint32_t index, format, offset, buffer, stride, step, rate;
} VertexInput;
typedef struct {
    uint32_t mask, blend, srcRGB, dstRGB, opRGB, srcAlpha, dstAlpha, opAlpha;
    uint32_t depth, stencil, count, colorFormat, samples;
    VertexInput inputs[31];
} PipelineState;
_Static_assert(offsetof(PipelineState, inputs) == 52 && sizeof(VertexInput) == 28, "WSM pipeline ABI");
static _Bool pipelineState(PipelineDescriptor *desc, PipelineState *state) {
    PipelineColor *c = (id)[desc.colorAttachments objectAtIndexedSubscript:0];
    GPU_TRACE(4, "pipeline format=%lu mask=%lu blend=%d samples=%lu depth=%lu stencil=%lu layout=%d coverage=%d alpha=%d raster=%d\n",
              c.pixelFormat, c.writeMask, [c isBlendingEnabled], desc.rasterSampleCount,
              desc.depthAttachmentPixelFormat, desc.stencilAttachmentPixelFormat, !!desc.vertexDescriptor,
              [desc isAlphaToCoverageEnabled], [desc isAlphaToOneEnabled], [desc isRasterizationEnabled]);
    UInt samples = desc.rasterSampleCount;
    if (!renderColor(c.pixelFormat) || c.writeMask > 15 ||
        (samples != 1 && samples != 2 && samples != 4) ||
        (samples == 1 && desc.depthAttachmentPixelFormat == depth16) ||
        (samples > 1 && (c.pixelFormat == rgba16Float || c.pixelFormat == rg16Float || desc.stencilAttachmentPixelFormat ||
                         desc.depthAttachmentPixelFormat == depth32Stencil8)) ||
        (desc.depthAttachmentPixelFormat && desc.depthAttachmentPixelFormat != depth16 &&
         desc.depthAttachmentPixelFormat != depth32 &&
         desc.depthAttachmentPixelFormat != depth32Stencil8) ||
        (desc.stencilAttachmentPixelFormat && desc.stencilAttachmentPixelFormat != depth32Stencil8 &&
         desc.stencilAttachmentPixelFormat != stencil8) ||
        [desc isAlphaToCoverageEnabled] || [desc isAlphaToOneEnabled] ||
        ![desc isRasterizationEnabled]) return 0;
    *state = (PipelineState){c.writeMask, [c isBlendingEnabled], c.sourceRGBBlendFactor,
        c.destinationRGBBlendFactor, c.rgbBlendOperation, c.sourceAlphaBlendFactor,
        c.destinationAlphaBlendFactor, c.alphaBlendOperation, desc.depthAttachmentPixelFormat,
        desc.stencilAttachmentPixelFormat, 0, c.pixelFormat, samples, {{0}}};
    // Metal may materialize an empty vertex descriptor on first access.
    // Only a non-invalid attribute format requests fixed-function fetch.
    Attachments *attributes = desc.vertexDescriptor.attributes;
    for (UInt i = 0; attributes && i < 31; ++i) {
        VertexAttribute *a = (id)[attributes objectAtIndexedSubscript:i];
        if (!a.format) continue;
        if (a.bufferIndex >= 31 || a.offset > UINT32_MAX || a.format > UINT32_MAX) return 0;
        VertexLayout *l = (id)[desc.vertexDescriptor.layouts objectAtIndexedSubscript:a.bufferIndex];
        if (!l.stride || l.stride > UINT32_MAX || l.stepFunction > 2 || l.stepRate > UINT32_MAX) return 0;
        state->inputs[state->count++] = (VertexInput){i, a.format, a.offset, a.bufferIndex,
                                                     l.stride, l.stepFunction, l.stepRate};
        GPU_TRACE(16, "attribute index=%lu format=%lu offset=%lu slot=%lu stride=%lu step=%lu rate=%lu\n",
                  i, a.format, a.offset, a.bufferIndex, l.stride, l.stepFunction, l.stepRate);
    }
    for (UInt i = 1; i < 8; ++i) {
        PipelineColor *other = (id)[desc.colorAttachments objectAtIndexedSubscript:i];
        if (other.pixelFormat) return 0;
    }
    return 1;
}

typedef struct {
    Viewport viewport;
    Scissor scissor;
    uint32_t primitive, start, count, vertexBytes, fragmentBytes, sampleBytes;
} DrawState;
_Static_assert(sizeof(DrawState) == 104, "WSM draw ABI");
typedef struct {
    uint32_t handle, samplerSlot, format, index;
    SamplerState sampler;
} SampleBinding;
_Static_assert(sizeof(SampleBinding) == 80, "WSM sample binding ABI");
enum { stageSlots = 31, stageCount = 2 };
typedef struct {
    IUWPGPUBuffer *buffer;
    UInt offset, length;
    uint8_t *bytes;
} StageBinding;
// Large stage buffers are read at execution, after any earlier blit. A pass
// owns one snapshot per buffer and retains its bindings until teardown.
typedef struct StageUpload {
    struct StageUpload *next;
    IUWPGPUBuffer *buffer;
    UInt offset, uploadOffset, requested;
    uint32_t handle;
    _Bool persistent;
} StageUpload;
static uint64_t stageEpochCounter = 0;
static _Bool sharedStage(StageBinding slot) {
    return slot.buffer && slot.length > 4096 && slot.length <= IUWP_GPU_LIBRARY_LIMIT;
}
@interface StencilDescriptor : NSObject
@property(readonly) UInt stencilCompareFunction, stencilFailureOperation, depthFailureOperation, depthStencilPassOperation;
@property(readonly) uint32_t readMask, writeMask;
@end
@interface DepthDescriptor : NSObject
@property(readonly) UInt depthCompareFunction;
@property(readonly) StencilDescriptor *frontFaceStencil, *backFaceStencil;
@property(readonly) id label;
- (_Bool)isDepthWriteEnabled;
@end
typedef struct { uint32_t enabled, compare, fail, zfail, pass, readMask, writeMask; } Face;
typedef struct { uint32_t compare, write; Face front, back; } DepthState;
static _Bool faceState(StencilDescriptor *d, Face *f) {
    if (!d) return 1;
    if (d.stencilCompareFunction > 7 || d.stencilFailureOperation > 7 || d.depthFailureOperation > 7 ||
        d.depthStencilPassOperation > 7) return 0;
    *f = (Face){1, d.stencilCompareFunction, d.stencilFailureOperation, d.depthFailureOperation,
                d.depthStencilPassOperation, d.readMask, d.writeMask};
    return 1;
}
@interface IUWPGPUDepth : IUWPGPUObject {
@public
    DepthState value;
}
@end
@implementation IUWPGPUDepth
@end
typedef struct {
    DepthState state;
    uint32_t cull, winding, frontRef, backRef;
    uint32_t handle, format, aspects, clears;
    float z;
    uint32_t ref, indexSize, instances;
    int32_t baseVertex;
    uint32_t baseInstance;
    float bias, slope, clamp;
    uint32_t fill;
} Raster;
_Static_assert(sizeof(Raster) == 136, "WSM raster ABI");
typedef struct DrawItem {
    struct DrawItem *next;
    IUWPGPUPipeline *pipeline;
    IUWPGPUTexture *sampled[16];
    StageBinding *deferred;
    unsigned deferredCount;
    DrawState state;
    Raster raster;
    uint8_t arguments[];
} DrawItem;
_Static_assert(offsetof(DrawItem, arguments) - offsetof(DrawItem, state) == sizeof(DrawState) + sizeof(Raster), "WSM draw payload");
@interface IUWPGPUPass : IUWPGPUEncoder {
@public
    Viewport viewport;
    Scissor scissor;
    IuwpClearColor color;
    IUWPGPUTexture *target, *depth, *stencil;
    UInt sampleCount;
    _Bool clearColor, clearDepth, clearStencil;
    _Bool storeColor, samplesSurface, temporaryStages;
    uint32_t loadAction;
    IUWPGPUPipeline *pipeline;
    IUWPGPUTexture *textures[16];
    IUWPGPUSampler *samplers[16];
    uint8_t pairedSampler[16]; // one-based, from the combined CA setter
    StageBinding stages[stageCount][stageSlots];
    uint32_t active[stageCount];
    UInt stageBytes[stageCount];
    unsigned bufferCount;
    DrawItem *firstDraw, *lastDraw;
    StageUpload *uploads;
    Raster raster;
    float z;
    uint8_t ref;
}
@end
@implementation IUWPGPUPass
- (void)setTriangleFillMode:(UInt)mode {
    if (ended || mode > 1) invalid = 1;
    else raster.fill = mode;
}
- (void)setDepthBias:(float)bias slopeScale:(float)slope clamp:(float)clamp {
    if (ended || !__builtin_isfinite(bias) || !__builtin_isfinite(slope) || !__builtin_isfinite(clamp)) {
        invalid = 1;
        return;
    }
    raster.bias = bias;
    raster.slope = slope;
    raster.clamp = clamp;
}
- (void)setDepthStencilState:(IUWPGPUDepth *)d {
    if (ended || (d && (![d isKindOfClass:[IUWPGPUDepth class]] || d.device != device))) invalid = 1;
    else raster.state = d ? d->value : (DepthState){.compare=7};
}
- (void)setStencilFrontReferenceValue:(uint32_t)front backReferenceValue:(uint32_t)back {
    if (ended) invalid = 1;
    raster.frontRef = front;
    raster.backRef = back;
}
- (void)setStencilReferenceValue:(uint32_t)value { [self setStencilFrontReferenceValue:value backReferenceValue:value]; }
- (void)setCullMode:(UInt)mode {
    if (ended || mode > 2) invalid = 1;
    else raster.cull = mode;
}
- (void)setFrontFacingWinding:(UInt)winding {
    if (ended || winding > 1) invalid = 1;
    else raster.winding = winding;
}
- (void)setFragmentTexture:(IUWPGPUTexture *)value atIndex:(UInt)index {
    if (ended || index >= 16 || (value && (![value isKindOfClass:[IUWPGPUTexture class]] ||
        value.device != device || (value.usage && !(value.usage & shaderRead))))) {
        invalid = 1;
        return;
    }
    if (keep) { [value retain]; [textures[index] release]; }
    textures[index] = value;
    pairedSampler[index] = 0;
    GPU_TRACE(8, "fragment texture index=%lu format=%lu size=%lux%lu\n", index, value.pixelFormat, value.width, value.height);
}
- (void)setFragmentSamplerState:(IUWPGPUSampler *)value atIndex:(UInt)index {
    if (ended || index >= 16 || (value && (![value isKindOfClass:[IUWPGPUSampler class]] || value.device != device))) {
        invalid = 1;
        return;
    }
    if (keep) { [value retain]; [samplers[index] release]; }
    samplers[index] = value;
}
- (void)setFragmentTexture:(IUWPGPUTexture *)tex atTextureIndex:(UInt)i
              samplerState:(IUWPGPUSampler *)sampler atSamplerIndex:(UInt)j {
    [self setFragmentTexture:tex atIndex:i];
    [self setFragmentSamplerState:sampler atIndex:j];
    if (!invalid) pairedSampler[i] = j + 1;
}
- (void)setVisibilityResultMode:(UInt)mode offset:(UInt)offset {
    (void)offset;
    if (ended || mode) invalid = 1;
}
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a {
    // The pipeline translator only accepts factors independent of blend constants.
    if (ended || !__builtin_isfinite(r) || !__builtin_isfinite(g) ||
        !__builtin_isfinite(b) || !__builtin_isfinite(a)) invalid = 1;
}
- (void)setRenderPipelineState:(IUWPGPUPipeline *)value {
    if (ended || ![value isKindOfClass:[IUWPGPUPipeline class]] || value.device != device ||
        value->colorFormat != target.pixelFormat || value->sampleCount != sampleCount) {
        invalid = 1;
        return;
    }
    if (keep) { [value retain]; [pipeline release]; }
    pipeline = value;
}
// The layout survives pipeline changes. Track only slots that have data,
// in the same ascending order as the serialized draw ABI.
static UInt bindingSize(StageBinding slot) {
    return slot.length ? 8 + (sharedStage(slot) ? 8 : slot.length) : 0;
}
- (void)bind:(StageBinding)value stage:(unsigned)stage index:(UInt)i {
    StageBinding *slot = &stages[stage][i];
    stageBytes[stage] -= bindingSize(*slot);
    stageBytes[stage] += bindingSize(value);
    if (slot->buffer) --bufferCount;
    if (value.buffer) ++bufferCount;
    if (value.length) active[stage] |= 1u << i;
    else active[stage] &= ~(1u << i);
    if (keep) { [value.buffer retain]; [slot->buffer release]; }
    free(slot->bytes);
    *slot = value;
}
- (void)copyBytes:(const void *)bytes length:(UInt)n index:(UInt)i stage:(unsigned)stage {
    if (ended || i >= stageSlots || !bytes || !n || n > 4096) { invalid = 1; return; }
    uint8_t *copy = calloc(1, n);
    if (!copy) { invalid = 1; return; }
    memcpy(copy, bytes, n);
    [self bind:(StageBinding){0, 0, n, copy} stage:stage index:i];
}
- (void)bindBuffer:(IUWPGPUBuffer *)buf offset:(UInt)o index:(UInt)i stage:(unsigned)stage {
    if (ended || i >= stageSlots || (buf && (![buf isKindOfClass:[IUWPGPUBuffer class]] ||
        buf.device != device || o >= buf.length))) { invalid = 1; return; }
    GPU_TRACE(20, "buffer stage=%u slot=%lu offset=%lu size=%lu\n", stage, i, o, buf.length);
    [self bind:(StageBinding){buf, o, buf ? buf.length - o : 0, 0} stage:stage index:i];
}
- (void)setVertexBuffer:(IUWPGPUBuffer *)b offset:(UInt)o atIndex:(UInt)i {
    [self bindBuffer:b offset:o index:i stage:0];
}
- (void)setFragmentBuffer:(IUWPGPUBuffer *)b offset:(UInt)o atIndex:(UInt)i {
    [self bindBuffer:b offset:o index:i stage:1];
}
- (void)bindBuffers:(IUWPGPUBuffer *const *)buffers offsets:(const UInt *)offsets range:(ByteRange)r stage:(unsigned)stage {
    if (ended || r.location > stageSlots || r.length > stageSlots - r.location ||
        (r.length && (!buffers || !offsets))) { invalid = 1; return; }
    for (UInt i = 0; i < r.length; ++i)
        [self bindBuffer:buffers[i] offset:offsets[i] index:r.location+i stage:stage];
}
- (void)setVertexBuffers:(IUWPGPUBuffer *const *)b offsets:(const UInt *)o withRange:(ByteRange)r {
    [self bindBuffers:b offsets:o range:r stage:0];
}
- (void)setFragmentBuffers:(IUWPGPUBuffer *const *)b offsets:(const UInt *)o withRange:(ByteRange)r {
    [self bindBuffers:b offsets:o range:r stage:1];
}
- (void)setFragmentTextures:(IUWPGPUTexture *const *)t withRange:(ByteRange)r {
    if (ended || r.location > 16 || r.length > 16 - r.location || (r.length && !t)) { invalid = 1; return; }
    for (UInt i = 0; i < r.length; ++i) [self setFragmentTexture:t[i] atIndex:r.location+i];
}
- (void)setFragmentSamplerStates:(IUWPGPUSampler *const *)s withRange:(ByteRange)r {
    if (ended || r.location > 16 || r.length > 16 - r.location || (r.length && !s)) { invalid = 1; return; }
    for (UInt i = 0; i < r.length; ++i) [self setFragmentSamplerState:s[i] atIndex:r.location+i];
}
- (void)setVertexBufferOffset:(UInt)o atIndex:(UInt)i {
    if (i >= stageSlots || !stages[0][i].buffer) { invalid = 1; return; }
    [self setVertexBuffer:stages[0][i].buffer offset:o atIndex:i];
}
- (void)setFragmentBufferOffset:(UInt)o atIndex:(UInt)i {
    if (i >= stageSlots || !stages[1][i].buffer) { invalid = 1; return; }
    [self setFragmentBuffer:stages[1][i].buffer offset:o atIndex:i];
}
- (void)setVertexBytes:(const void *)bytes length:(UInt)n atIndex:(UInt)index {
    [self copyBytes:bytes length:n index:index stage:0];
}
- (void)setFragmentBytes:(const void *)bytes length:(UInt)n atIndex:(UInt)index {
    [self copyBytes:bytes length:n index:index stage:1];
}
- (void)recordDraw:(UInt)type start:(UInt)start count:(UInt)count indices:(IUWPGPUBuffer *)indices
        indexSize:(UInt)size offset:(UInt)offset instances:(UInt)n baseVertex:(long)base baseInstance:(UInt)instance {
    if (ended || !pipeline || type > 4 || count > 1048576 || start > UINT32_MAX-count ||
        n > 1048576 || instance > UINT32_MAX-n || base < INT32_MIN || base > INT32_MAX ||
        (size && ((size != 2 && size != 4) || ![indices isKindOfClass:[IUWPGPUBuffer class]] ||
          indices.device != device || offset % size || offset > indices.length || count > (indices.length-offset)/size)) ||
        (depth && stencil && depth != stencil)) {
        invalid = 1;
        return;
    }
    if (!n || !count || !scissor.width || !scissor.height || !viewport.width || !viewport.height) return;
    UInt indexBytes = size * count;
    UInt overhead = sizeof(DrawState) + sizeof(Raster) + indexBytes;
    const UInt *sizes = stageBytes;
    if (sizes[0] + sizes[1] + overhead > IUWP_GPU_LIBRARY_LIMIT) {
        GPU_TRACE(8, "rejected buffers bytes=%lu/%lu\n", sizes[0], sizes[1]);
        invalid = 1;
        return;
    }
    uint32_t vs = sizes[0], fs = sizes[1];
    SampleBinding bindings[16];
    unsigned samples = 0;
    // Reflection lists possible accesses, not required bindings. A shader
    // may test is_null_texture before sampling. Keep nil slots absent so
    // the runtime sees a null descriptor, not a substitute texture. The
    // bridge splits passes when the set of bound slots changes.
    for (uint32_t mask = pipeline->fragmentTextures & 0xffff; mask; mask &= mask - 1) {
        unsigned i = __builtin_ctz(mask);
        IUWPGPUTexture *t = textures[i];
        if (!t) continue;
        if (t == target || t->layout.type != texture2D ||
            (!t->layout.blockWidth && t->layout.format != a8 && t->layout.format != r8 && t->layout.format != r16 && t->layout.format != rg8 &&
             !renderColor(t->layout.format)) ||
            overhead + vs + fs + (samples + 1) * sizeof(SampleBinding) > IUWP_GPU_LIBRARY_LIMIT) {
            GPU_TRACE(24, "rejected sample slot=%u prior=%d format=%lu levels=%lu type=%lu sampler=%d stageBytes=%u/%u size=%lux%lu\n",
                i, samples, t.pixelFormat, t->layout.count, t->layout.type, !!samplers[i], vs, fs, t.width, t.height);
            invalid = 1;
            return;
        }
        // Texture and sampler slots have independent numbering. A texture
        // read or a constexpr sampler requires no dynamic sampler command.
        unsigned j = pairedSampler[i] ? pairedSampler[i] - 1 : i;
        unsigned slot = samplers[j] ? (j == i ? 0 : j + 1) : 17;
        SamplerState sampler = samplers[j] ? samplers[j]->state : (SamplerState){0};
        bindings[samples++] = (SampleBinding){0, slot, 0, i, sampler};
    }
    uint32_t extra = samples * sizeof(SampleBinding);
    // Keep the wire payload contiguous and store just the deferred references
    // used by this draw in an aligned tail beyond the serialized arguments.
    UInt tail = __builtin_align_up(sizeof(DrawItem) + vs + fs + extra + indexBytes, _Alignof(StageBinding));
    DrawItem *item = calloc(1, tail + (bufferCount + !!indexBytes) * sizeof(StageBinding));
    if (!item) { invalid = 1; return; }
    item->deferred = (StageBinding *)((uint8_t *)item + tail);
    item->pipeline = keep ? [pipeline retain] : pipeline;
    for (unsigned j = 0; j < samples; ++j) {
        IUWPGPUTexture *src = textures[bindings[j].index];
        item->sampled[j] = keep ? [src retain] : src;
    }
    item->raster = raster;
    item->raster.indexSize = size;
    item->raster.instances = n;
    item->raster.baseVertex = base;
    item->raster.baseInstance = instance;
    if (indexBytes) {
        if (keep) [indices retain];
        item->deferred[item->deferredCount++] = (StageBinding){indices, offset, indexBytes,
            item->arguments + vs + fs + extra};
    }
    item->state = (DrawState){viewport, scissor, (uint32_t)type, (uint32_t)start, (uint32_t)count, vs, fs, extra};
    if (extra) memcpy(item->arguments + vs + fs, bindings, extra);
    uint8_t *out = item->arguments;
    for (unsigned stage = 0; stage < stageCount; ++stage) {
        for (uint32_t mask = active[stage]; mask; mask &= mask - 1) {
            unsigned i = __builtin_ctz(mask);
            StageBinding slot = stages[stage][i];
            _Bool shared = sharedStage(slot);
            uint32_t header[] = {i, shared ? 0 : slot.length};
            memcpy(out, header, sizeof header);
            out += sizeof header;
            if (slot.buffer) {
                if (shared) {
                    StageUpload *u = uploads;
                    while (u && u->buffer != slot.buffer) u = u->next;
                    if (!u) {
                        u = calloc(1, sizeof *u);
                        if (u) {
                            u->buffer = slot.buffer;
                            u->offset = slot.offset;
                            u->next = uploads;
                            uploads = u;
                        } else invalid = 1;
                    }
                    if (u) {
                        if (slot.offset < u->offset) u->offset = slot.offset;
                        u->requested += slot.length;
                    }
                }
                if (keep) [slot.buffer retain];
                slot.bytes = out;
                item->deferred[item->deferredCount++] = slot;
            } else memcpy(out, slot.bytes, slot.length);
            out += shared ? 8 : slot.length;
        }
    }
    if (lastDraw) lastDraw->next = item;
    else firstDraw = item;
    lastDraw = item;
}
- (void)drawPrimitives:(UInt)t vertexStart:(UInt)s vertexCount:(UInt)c instanceCount:(UInt)n baseInstance:(UInt)i {
    [self recordDraw:t start:s count:c indices:0 indexSize:0 offset:0 instances:n baseVertex:0 baseInstance:i];
}
- (void)drawPrimitives:(UInt)t vertexStart:(UInt)s vertexCount:(UInt)c instanceCount:(UInt)n {
    [self drawPrimitives:t vertexStart:s vertexCount:c instanceCount:n baseInstance:0];
}
- (void)drawPrimitives:(UInt)t vertexStart:(UInt)s vertexCount:(UInt)c {
    [self drawPrimitives:t vertexStart:s vertexCount:c instanceCount:1];
}
- (void)drawIndexedPrimitives:(UInt)t indexCount:(UInt)c indexType:(UInt)k indexBuffer:(IUWPGPUBuffer *)b
           indexBufferOffset:(UInt)o instanceCount:(UInt)n baseVertex:(long)v baseInstance:(UInt)i {
    if (k > 1) { invalid = 1; return; }
    [self recordDraw:t start:0 count:c indices:b indexSize:(2u << k) offset:o instances:n baseVertex:v baseInstance:i];
}
- (void)drawIndexedPrimitives:(UInt)t indexCount:(UInt)c indexType:(UInt)k indexBuffer:(IUWPGPUBuffer *)b
           indexBufferOffset:(UInt)o instanceCount:(UInt)n {
    [self drawIndexedPrimitives:t indexCount:c indexType:k indexBuffer:b indexBufferOffset:o instanceCount:n
                     baseVertex:0 baseInstance:0];
}
- (void)drawIndexedPrimitives:(UInt)t indexCount:(UInt)c indexType:(UInt)k indexBuffer:(IUWPGPUBuffer *)b
           indexBufferOffset:(UInt)o {
    [self drawIndexedPrimitives:t indexCount:c indexType:k indexBuffer:b indexBufferOffset:o instanceCount:1];
}
// Raster state applies to draws. Attachment load actions cover the whole image.
- (void)setViewport:(Viewport)v {
    if (ended || !__builtin_isfinite(v.x) || !__builtin_isfinite(v.y) ||
        !__builtin_isfinite(v.width) || !__builtin_isfinite(v.height) || v.width < 0 || v.height < 0 ||
        !(v.nearZ >= 0 && v.nearZ <= 1 && v.farZ >= 0 && v.farZ <= 1)) invalid = 1;
    else viewport = v;
}
- (void)setScissorRect:(Scissor)s {
    if (ended || s.x > target.width || s.y > target.height ||
        s.width > target.width - s.x || s.height > target.height - s.y) invalid = 1;
    else scissor = s;
}
- (int)execute {
    return [self executeWithEpoch:0];
}
- (int)executeWithEpoch:(uint64_t)epoch {
    int status = 0;
    UInt requested = 0, uploaded = 0;
    for (StageUpload *u = uploads; u; u = u->next) {
        UInt bufLen = u->buffer.length;
        os_unfair_lock_lock(&u->buffer->lock);
        if (bufLen <= IUWP_GPU_LIBRARY_LIMIT) {
            u->persistent = 1;
            u->uploadOffset = 0;
            IUWPGPUBuffer *buf = u->buffer;
            if (buf->stageHandle && buf->stageLength == bufLen) {
                // Bindings can read to the end of the buffer. Within one
                // commit, extend the valid suffix only towards lower offsets.
                // A new commit must observe even unannounced contents writes.
                UInt end = epoch && buf->stageEpoch == epoch ? buf->stageStart : bufLen;
                if (u->offset >= end) {
                    u->handle = buf->stageHandle;
                } else {
                    UInt size = end - u->offset;
                    u->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpStageBuffer,
                        .a=buf->stageHandle, .b=(uint32_t)u->offset,
                        .data=(uintptr_t)buf->storage + u->offset, .length=(uint32_t)size});
                    if (u->handle) {
                        buf->stageStart = u->offset;
                        uploaded += size;
                    }
                }
            } else {
                if (buf->stageHandle)
                    iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=buf->stageHandle});
                u->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpStageBuffer,
                    .data=(uintptr_t)buf->storage, .length=(uint32_t)bufLen});
                buf->stageHandle = u->handle;
                buf->stageLength = u->handle ? bufLen : 0;
                buf->stageStart = 0;
                if (u->handle) uploaded += bufLen;
            }
            buf->stageEpoch = u->handle ? epoch : 0;
        } else {
            UInt size = bufLen - u->offset;
            temporaryStages = 1;
            u->persistent = 0;
            u->uploadOffset = u->offset;
            u->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpStageBuffer,
                .data=(uintptr_t)u->buffer->storage + u->offset, .length=(uint32_t)size});
            if (u->handle) uploaded += size;
        }
        os_unfair_lock_unlock(&u->buffer->lock);
        if (!u->handle) { status = 1; break; }
        requested += u->requested;
    }
    if (!status) status = [self executeDraws];
    for (StageUpload *u = uploads; u; u = u->next) {
        if (u->handle && !u->persistent) iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=u->handle});
        u->handle = 0;
    }
    if (requested || uploaded) GPU_TRACE(32, "stage requested=%lu uploaded=%lu status=%d\n", requested, uploaded, status);
    return status;
}
static uint32_t drawLength(const DrawItem *item) {
    return sizeof(DrawState) + sizeof(Raster) + item->state.vertexBytes + item->state.fragmentBytes +
        item->state.sampleBytes + item->raster.indexSize * item->state.count;
}
static void writeDrawItems(uint8_t *out, DrawItem *first, DrawItem *stop, const Raster *r) {
    for (DrawItem *item = first; item != stop; item = item->next) {
        if (r && item != first) {
            item->raster.handle = r->handle;
            item->raster.format = r->format;
            item->raster.aspects = r->aspects;
        }
        uint32_t header[] = {item->pipeline->handle, drawLength(item)};
        memcpy(out, header, sizeof header);
        out += sizeof header;
        memcpy(out, &item->state, header[1]);
        out += header[1];
    }
}
- (int)submitDraws:(DrawItem *)first until:(DrawItem *)stop count:(uint32_t)count bytes:(uint32_t)bytes {
    if (target->surface) return 1; // Surface targets always use the resident path.
    IUWPGPUTexture *ds = depth ? depth : stencil;
    Raster *r = &first->raster;
    if (ds) {
        os_unfair_lock_lock(&ds->lock);
        if (!ds->attachment) {
            uint32_t wh[] = {ds.width, ds.height};
            ds->attachment = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpAttachment,
                .a=ds.pixelFormat, .data=(uintptr_t)wh, .length=sizeof wh});
        }
        r->handle = ds->attachment;
        r->format = ds.pixelFormat;
        r->aspects = (depth ? 1u : 0) | (stencil ? 2u : 0);
        if (first == firstDraw) {
            r->clears = clearDepth | (clearStencil << 1);
            r->z = z;
            r->ref = ref;
        }
        if (!r->handle || !syncAspects(ds, r->aspects & ~r->clears, 1)) {
            os_unfair_lock_unlock(&ds->lock);
            return 1;
        }
    }
    uint8_t *batch = 0;
    if (count > 1) {
        batch = calloc(1, bytes);
        if (!batch) {
            if (ds) os_unfair_lock_unlock(&ds->lock);
            return 1;
        }
        writeDrawItems(batch, first, stop, ds ? r : 0);
    } else bytes = drawLength(first);
    os_unfair_lock_lock(&target->lock);
    invalidateSample(target);
    int status = !iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDraw,
        .a=batch ? count : first->pipeline->handle, .b=batch ? 4 : uploads ? 3 : 2,
        .data=(uintptr_t)(batch ? batch : (uint8_t *)&first->state), .pixels=(uintptr_t)target->pixels,
        .width=(uint32_t)target.width, .height=(uint32_t)target.height, .length=bytes});
    free(batch);
    os_unfair_lock_unlock(&target->lock);
    if (ds) {
        if (!status) {
            ds->resident |= r->aspects;
            ds->dirty |= r->aspects;
        }
        os_unfair_lock_unlock(&ds->lock);
    }
    if (count > 1) GPU_TRACE(24, "batch draws=%u bytes=%u status=%d\n", count, bytes, status);
    for (DrawItem *item = first; item != stop; item = item->next) {
        GPU_TRACE(24, "draw vertices=%u status=%d\n", item->state.count, status);
    }
    return status;
}
- (int)submitResident:(DrawItem *)first until:(DrawItem *)stop count:(uint32_t)count
                bytes:(uint32_t)bytes load:(uint32_t)load {
    IUWPGPUTexture *ds = first && (depth || stencil) ? (depth ? depth : stencil) : 0;
    Raster *r = first ? &first->raster : 0;
    uint32_t *firstLock = &target->lock, *secondLock = ds ? &ds->lock : 0;
    if (secondLock == firstLock) secondLock = 0;
    if ((uintptr_t)secondLock > (uintptr_t)firstLock) {
        firstLock = &ds->lock;
        secondLock = &target->lock;
    }
    os_unfair_lock_lock(firstLock);
    if (secondLock) os_unfair_lock_lock(secondLock);
    int status = 1;
    uint8_t *payload = 0;
    if (ds) {
        if (!ds->attachment) {
            uint32_t wh[] = {(uint32_t)ds.width, (uint32_t)ds.height, (uint32_t)sampleCount};
            ds->attachment = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpAttachment,
                .a=(uint32_t)ds.pixelFormat, .data=(uintptr_t)wh, .length=sampleCount == 1 ? 8 : 12});
        }
        r->handle = ds->attachment;
        r->format = (uint32_t)ds.pixelFormat;
        r->aspects = (depth ? 1u : 0) | (stencil ? 2u : 0);
        if (first == firstDraw) {
            r->clears = clearDepth | (clearStencil << 1);
            r->z = z;
            r->ref = ref;
        }
        if (!r->handle || !syncAspects(ds, r->aspects & ~r->clears, 1)) goto done;
    }
    if (!target->attachment) {
        uint32_t wh[] = {(uint32_t)target.width, (uint32_t)target.height};
        target->attachment = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpAttachment,
            // A layer can be presented separately after commit. Hint its
            // first complete pass too. The host discards the prepared copy
            // on any later write, release or draw to this attachment.
            .a=(uint32_t)target.pixelFormat,
            .b=((target == presentTarget || target->layerDrawable) && !stop),
            .data=(uintptr_t)wh, .length=sizeof wh});
    }
    // A first load of an unmaterialized texture must see the same zeroes
    // as calloc. Clear in the render pass instead of uploading a blank image.
    // Existing GPU contents and live IOSurfaces always retain load semantics.
    _Bool zeroLoad = load == 1 && !target->surface && !target->pixels &&
                     !(target->resident & colorAspect);
    if (zeroLoad) load = loadClear;
    if (!target->attachment || (load == 1 && !syncColor(target, 1))) goto done;
    invalidateSample(target);
    payload = calloc(1, bytes);
    if (!payload) goto done;
    if (load == loadClear && !zeroLoad) memcpy(payload, &color, sizeof color);
    writeDrawItems(payload + sizeof color, first, stop, ds ? r : 0);
#ifdef IUWP_SYSTEM_GPU
    _Bool queued = queueLast && !stop && !target->surface && !samplesSurface &&
                   !temporaryStages && !(ds && sampleCount > 1);
    if (queued) {
        // Query the host once under the queue lock. A legacy host rejects
        // status without a ticket, before any real draw is submitted.
        if (!executingQueue->checkedQueueing) {
            executingQueue->supportsQueueing =
                iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDrawStatus}) == 1;
            executingQueue->checkedQueueing = 1;
        }
        queued = executingQueue->supportsQueueing;
    }
#else
    _Bool queued = queueLast && !stop && target->layerDrawable;
#endif
    // Other tasks can change a live IOSurface between commands. Finish its
    // reads as well as its writes before returning from the GPU service.
    // Releasing transient uploads or multisample depth also forces a flush.
    // Submit on the last chunk so an error reaches the draw, not cleanup.
    _Bool canContinue = stop || (intermediate && !temporaryStages && !(ds && sampleCount > 1));
    _Bool append = canContinue && !target->surface && !samplesSurface &&
                   canGroupPasses(executingQueue);
    uint32_t result = iuwp_gpu_command((IuwpGpuRequest){.op=queued ? IuwpDrawQueued : IuwpDrawResident,
        .a=target->attachment, .b=(count << 8) | load | (append ? IUWP_GPU_CONTINUE_PASS : 0),
        .data=(uintptr_t)payload, .length=bytes});
    if (queued && result > 1) drawToken = result;
    status = !result;
    if (!status) {
        lastResidentDraw = append ? residentAppended : residentSubmitted;
        target->resident |= colorAspect;
        target->dirty |= colorAspect;
        if (ds) {
            ds->resident |= r->aspects;
            ds->dirty |= r->aspects;
        }
    }
done:
    free(payload);
    if (ds && sampleCount > 1 && ds->attachment) {
        iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=ds->attachment});
        ds->attachment = ds->resident = ds->dirty = 0;
    }
    if (secondLock) os_unfair_lock_unlock(secondLock);
    os_unfair_lock_unlock(firstLock);
    if (count > 1) GPU_TRACE(24, "batch draws=%u bytes=%u status=%d\n", count, bytes, status);
    for (DrawItem *item = first; item != stop; item = item->next) {
        GPU_TRACE(24, "draw vertices=%u status=%d\n", item->state.count, status);
    }
    return status;
}
- (int)executeDraws {
    if (clearColor || firstDraw) {
        int status = 0;
        _Bool resident = isResidentColor(target);
        // A buffer view can change through contents between submissions.
        // Refresh once before resolving handles for this pass, never halfway
        // through a batch that already references the previous handle.
        for (DrawItem *item = firstDraw; item; item = item->next)
            for (unsigned j = 0; j < item->state.sampleBytes / sizeof(SampleBinding); ++j) {
                IUWPGPUTexture *src = item->sampled[j];
                if (!src->backing && !src->parent) continue;
                os_unfair_lock_lock(&src->lock);
                invalidateSample(src);
                os_unfair_lock_unlock(&src->lock);
            }
        if (!resident && clearColor) {
            IuwpClearColor bgra = target.pixelFormat == rgba8
                ? (IuwpClearColor){color.blue, color.green, color.red, color.alpha} : color;
            os_unfair_lock_lock(&target->lock);
            invalidateSample(target);
            status = iuwp_gpu_clear(target->pixels, target.width, target.height, bgra);
            os_unfair_lock_unlock(&target->lock);
        }
        for (DrawItem *item = firstDraw; !status && item; item = item->next) {
            uint32_t inlineBytes = item->state.vertexBytes + item->state.fragmentBytes;
            for (unsigned i = 0; i < item->deferredCount; ++i) {
                StageBinding slot = item->deferred[i];
                if ((i || !item->raster.indexSize) && sharedStage(slot)) {
                    StageUpload *u = uploads;
                    while (u && u->buffer != slot.buffer) u = u->next;
                    if (!u || !u->handle) return 1;
                    uint32_t reference[] = {u->handle, slot.offset - u->uploadOffset};
                    memcpy(slot.bytes, reference, sizeof reference);
                    continue;
                }
                os_unfair_lock_lock(&slot.buffer->lock);
                memcpy(slot.bytes, (uint8_t *)slot.buffer->storage + slot.offset, slot.length);
                os_unfair_lock_unlock(&slot.buffer->lock);
            }
            for (unsigned j = 0; j < item->state.sampleBytes / sizeof(SampleBinding); ++j) {
                IUWPGPUTexture *src = item->sampled[j];
                uint32_t handle = 0;
                os_unfair_lock_lock(&src->lock);
                if (src->surface) {
                    samplesSurface = 1;
                    if (src->attachment && isResidentColor(src)) handle = src->attachment;
                } else if (resident && src->attachment &&
                    (src->resident & colorAspect) && isResidentColor(src)) {
                    handle = src->attachment;
                } else {
                    if (!syncColor(src, 0)) {
                        os_unfair_lock_unlock(&src->lock);
                        return 1;
                    }
                    if (!src->sampleHandle) {
                        uint32_t bytes = src->layout.sliceBytes;
                        uint8_t *packed = 0;
                        if (src->backing && src->layout.level[0].pitch != src.width * src->layout.texel) {
                            UInt pitch = src.width * src->layout.texel;
                            bytes = pitch * src.height;
                            packed = calloc(1, bytes);
                            if (!packed) {
                                os_unfair_lock_unlock(&src->lock);
                                return 1;
                            }
                            for (UInt y = 0; y < src.height; ++y)
                                memcpy(packed + y * pitch, src->pixels + y * src->layout.level[0].pitch, pitch);
                        }
                        for (uint32_t pos = 0; pos < bytes;) {
                            uint32_t chunk = bytes - pos;
                            if (chunk > IUWP_GPU_LIBRARY_LIMIT) chunk = IUWP_GPU_LIBRARY_LIMIT;
                            uint32_t result = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpSampleTexture,
                                .a=pos ? src->sampleHandle : src.width | (src.height << 16),
                                .b=pos ? (1u << 31) | pos : src.pixelFormat | (src->layout.count << 16),
                                .data=(uintptr_t)((packed ? packed : src->pixels) + pos), .length=chunk});
                            if (!result || (pos && result != src->sampleHandle)) {
                                invalidateSample(src);
                                break;
                            }
                            src->sampleHandle = result;
                            pos += chunk;
                        }
                        free(packed);
                        GPU_TRACE(24, "sample upload %lux%lu levels=%lu bytes=%lu success=%d\n",
                            src.width, src.height, src->layout.count, src->layout.sliceBytes, !!src->sampleHandle);
                    }
                    handle = src->sampleHandle;
                }
                memcpy(item->arguments + inlineBytes + j * sizeof(SampleBinding), &handle, sizeof handle);
                os_unfair_lock_unlock(&src->lock);
                if (!handle) return 1;
            }
        }
        if (resident) {
            if (!status && !firstDraw && clearColor) {
                status = [self submitResident:0 until:0 count:0 bytes:sizeof(IuwpClearColor) load:loadClear];
            }
            for (DrawItem *first = firstDraw; !status && first;) {
                DrawItem *stop = first;
                uint32_t bytes = sizeof(IuwpClearColor), count = 0;
                do {
                    uint32_t length = 8 + drawLength(stop);
                    if (count && bytes + length > IUWP_GPU_LIBRARY_LIMIT) break;
                    bytes += length;
                    ++count;
                    stop = stop->next;
                } while (stop && count < 128);
                // A second request would have to reload unresolved samples.
                if (sampleCount > 1 && stop) return 1;
                uint32_t load = first == firstDraw ? loadAction : 1;
                status = [self submitResident:first until:stop count:count bytes:bytes load:load];
                first = stop;
            }
        } else {
            for (DrawItem *first = firstDraw; !status && first;) {
                DrawItem *stop = first;
                uint32_t bytes = 0, count = 0;
                // A single legacy payload can occupy the entire wire budget.
                do {
                    uint32_t length = 8 + drawLength(stop);
                    if (count && bytes + length > IUWP_GPU_LIBRARY_LIMIT) break;
                    bytes += length;
                    ++count;
                    stop = stop->next;
                } while (stop && count < 128);
                status = [self submitDraws:first until:stop count:count bytes:bytes];
                first = stop;
            }
        }
        if (firstDraw || status) return status;
    }
    if (clearDepth) clearAspects(depth, 1, z, clearStencil && depth == stencil, ref);
    if (clearStencil && (!clearDepth || depth != stencil)) clearAspects(stencil, 0, 0, 1, ref);
    return 0;
}
- (void)dealloc {
    for (unsigned stage = 0; stage < stageCount; ++stage) {
        for (uint32_t mask = active[stage]; mask; mask &= mask - 1) {
            unsigned i = __builtin_ctz(mask);
            if (keep) [stages[stage][i].buffer release];
            free(stages[stage][i].bytes);
        }
    }
    while (uploads) {
        StageUpload *u = uploads;
        uploads = u->next;
        free(u);
    }
    while (firstDraw) {
        DrawItem *item = firstDraw;
        firstDraw = item->next;
        if (keep) [item->pipeline release];
        if (keep) for (unsigned j = 0; j < item->state.sampleBytes / sizeof(SampleBinding); ++j)
            [item->sampled[j] release];
        if (keep) for (unsigned i = 0; i < item->deferredCount; ++i) [item->deferred[i].buffer release];
        free(item);
    }
    if (keep) {
        for (unsigned i = 0; i < 16; ++i) { [textures[i] release]; [samplers[i] release]; }
        [pipeline release];
        [target release];
        [depth release];
        [stencil release];
    }
    [super dealloc];
}
@end


typedef struct Transfer {
    struct Transfer *next;
    id source, destination;
    uint32_t *srcLock, *dstLock;
    TextureSpan src, dst;
    Size size;
    UInt bytes;
    unsigned char fill, aspect;
    _Bool mipmaps;
} Transfer;

static void readAspect(const Transfer *t) {
    for (UInt z = 0; z < t->size.depth; ++z) {
        for (UInt y = 0; y < t->size.height; ++y) {
            const uint8_t *src = t->src.start + z * t->src.image + y * t->src.row;
            uint8_t *dst = t->dst.start + z * t->dst.image + y * t->dst.row;
            for (UInt x = 0; x < t->size.width; ++x) {
                if (t->aspect == blitDepth) __builtin_memcpy(dst + x * 4, src + x * 8, 4);
                else dst[x] = src[x * 8 + 4];
            }
        }
    }
}

#include "compute.h"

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
- (void)generateMipmapsForTexture:(IUWPGPUTexture *)texture {
    if (![texture isKindOfClass:[IUWPGPUTexture class]] || texture.device != device ||
        texture->layout.blockWidth || texture.pixelFormat == depth32 || texture.pixelFormat == stencil8 ||
        texture.pixelFormat == depth32Stencil8) {
        invalid = 1;
        return;
    }
    if (texture->layout.count > 1)
        [self record:(Transfer){.destination=texture, .dstLock=&texture->lock, .mipmaps=1}];
}
- (void)optimizeContentsForGPUAccess:(IUWPGPUTexture *)texture {
    // A placement hint. Blits and the clear backend share the same linear
    // layout, so there is no second representation to populate or invalidate.
    if (![texture isKindOfClass:[IUWPGPUTexture class]] || texture.device != device) invalid = 1;
}
- (void)copyFromTexture:(IUWPGPUTexture *)src sourceSlice:(UInt)slice sourceLevel:(UInt)level
           sourceOrigin:(Origin)o sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
       destinationSlice:(UInt)ds destinationLevel:(UInt)dl destinationOrigin:(Origin)d {
    TextureSpan from, to;
    if (![src isKindOfClass:[IUWPGPUTexture class]] || ![dst isKindOfClass:[IUWPGPUTexture class]] ||
        src.device != device || dst.device != device || src.pixelFormat != dst.pixelFormat ||
        dst->parent || dst->imported || !textureSpan(src, slice, level, o, s, &from) ||
        !textureSpan(dst, ds, dl, d, s, &to)) {
        invalid = 1;
        return;
    }
    s = storageSize(&src->layout, s);
    [self record:(Transfer){.source=src, .destination=dst, .srcLock=&src->lock, .dstLock=&dst->lock,
        .src=from, .dst=to, .bytes=s.width * src->layout.texel, .size=s}];
}
- (void)copyFromBuffer:(IUWPGPUBuffer *)src sourceOffset:(UInt)offset sourceBytesPerRow:(UInt)row
   sourceBytesPerImage:(UInt)image sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
      destinationSlice:(UInt)slice destinationLevel:(UInt)level destinationOrigin:(Origin)o options:(UInt)options {
    TextureSpan to;
    if (options || ![dst isKindOfClass:[IUWPGPUTexture class]] || dst.device != device ||
        dst->parent || dst->imported || !textureSpan(dst, slice, level, o, s, &to) ||
        ![src isKindOfClass:[IUWPGPUBuffer class]] ||
        src.device != device || offset > src.length) { invalid = 1; return; }
    s = storageSize(&dst->layout, s);
    if (!row && dst->layout.pvrtc) row = s.width * dst->layout.texel;
    if (!linearFits(src.length - offset, s.width * dst->layout.texel, s, row, image)) {
        GPU_TRACE(8, "invalid upload %lux%lux%lu slice=%lu level=%lu row=%lu image=%lu options=%lu target=%d\n",
                  s.width, s.height, s.depth, slice, level, row, image, options, !!dst);
        invalid = 1;
        return;
    }
    [self record:(Transfer){.source=src, .destination=dst, .srcLock=&src->lock, .dstLock=&dst->lock,
        .src={(uint8_t *)src->storage + offset, row, image}, .dst=to, .bytes=s.width * dst->layout.texel, .size=s}];
}
- (void)copyFromBuffer:(IUWPGPUBuffer *)src sourceOffset:(UInt)offset sourceBytesPerRow:(UInt)row
   sourceBytesPerImage:(UInt)image sourceSize:(Size)s toTexture:(IUWPGPUTexture *)dst
      destinationSlice:(UInt)slice destinationLevel:(UInt)level destinationOrigin:(Origin)o {
    [self copyFromBuffer:src sourceOffset:offset sourceBytesPerRow:row sourceBytesPerImage:image sourceSize:s
               toTexture:dst destinationSlice:slice destinationLevel:level destinationOrigin:o options:0];
}
- (void)copyFromTexture:(IUWPGPUTexture *)src sourceSlice:(UInt)slice sourceLevel:(UInt)level
           sourceOrigin:(Origin)o sourceSize:(Size)s toBuffer:(IUWPGPUBuffer *)dst destinationOffset:(UInt)offset
 destinationBytesPerRow:(UInt)row destinationBytesPerImage:(UInt)image options:(UInt)options {
    TextureSpan from;
    if (![src isKindOfClass:[IUWPGPUTexture class]] || src.device != device ||
        !textureSpan(src, slice, level, o, s, &from) || ![dst isKindOfClass:[IUWPGPUBuffer class]] ||
        dst.device != device || offset > dst.length) { invalid = 1; return; }
    s = storageSize(&src->layout, s);
    UInt stride = src->layout.texel;
    if (!row && src->layout.pvrtc) row = s.width * stride;
    // A combined depth/stencil texture has no portable packed buffer layout.
    if (src.pixelFormat == depth32Stencil8) {
        if (options == blitDepth) stride = 4;
        else if (options == blitStencil) stride = 1;
        else { invalid = 1; return; }
    } else if (options) { invalid = 1; return; }
    if (!linearFits(dst.length - offset, s.width * stride, s, row, image)) { invalid = 1; return; }
    [self record:(Transfer){.source=src, .destination=dst, .srcLock=&src->lock, .dstLock=&dst->lock,
        .src=from, .dst={(uint8_t *)dst->storage + offset, row, image}, .bytes=s.width * stride,
        .size=s, .aspect=options}];
}
- (void)copyFromTexture:(IUWPGPUTexture *)src sourceSlice:(UInt)slice sourceLevel:(UInt)level
           sourceOrigin:(Origin)o sourceSize:(Size)s toBuffer:(IUWPGPUBuffer *)dst destinationOffset:(UInt)offset
 destinationBytesPerRow:(UInt)row destinationBytesPerImage:(UInt)image {
    [self copyFromTexture:src sourceSlice:slice sourceLevel:level sourceOrigin:o sourceSize:s toBuffer:dst
        destinationOffset:offset destinationBytesPerRow:row destinationBytesPerImage:image options:0];
}
- (void)fillBuffer:(IUWPGPUBuffer *)dst range:(ByteRange)range value:(unsigned char)value {
    if (![dst isKindOfClass:[IUWPGPUBuffer class]] || dst.device != device || range.location > dst.length ||
        range.length > dst.length - range.location) { invalid = 1; return; }
    [self record:(Transfer){.destination=dst, .dstLock=&dst->lock, .dst.start=(uint8_t *)dst->storage + range.location,
        .bytes=range.length, .fill=value}];
}
- (int)execute {
    UInt copied = 0, copies = 0;
    for (Transfer *t = head; t; t = t->next) {
        // Acquire in address order even for opposite copies on different queues.
        uint32_t *first = t->dstLock, *second = t->srcLock;
        if (first == second) second = 0;
        if ((uintptr_t)second > (uintptr_t)first) { first = t->srcLock; second = t->dstLock; }
        os_unfair_lock_lock(first);
        if (second) os_unfair_lock_lock(second);
        IUWPGPUTexture *src = [t->source isKindOfClass:[IUWPGPUTexture class]] ? t->source : 0;
        IUWPGPUTexture *dst = [t->destination isKindOfClass:[IUWPGPUTexture class]] ? t->destination : 0;
        IUWPGPUBuffer *dstBuf = [t->destination isKindOfClass:[IUWPGPUBuffer class]] ? t->destination : 0;
        _Bool fullDst = dst && isResidentColor(dst) && t->src.start && t->dst.start == dst->pixels &&
                        t->size.width == dst.width && t->size.height == dst.height && t->size.depth == 1;
        if ((src && (!syncAspects(src, t->aspect ? t->aspect : 3, 0) || !syncColor(src, 0))) ||
            (dst && (!syncAspects(dst, 3, 0) || (!fullDst && !syncColor(dst, 0))))) {
            if (second) os_unfair_lock_unlock(second);
            os_unfair_lock_unlock(first);
            return 1;
        }
        if (dst) {
            invalidateSample(dst);
            dst->resident = 0;
            dst->dirty = 0;
        }
        if (dstBuf) dstBuf->stageEpoch = 0;
        if (t->mipmaps) {
            const TextureLayout *layout = &dst->layout;
            for (UInt i = 0; i < layout->slices; ++i)
                for (UInt level = 1; level < layout->count; ++level)
                    metalDownsample(dst->pixels + i * layout->sliceBytes,
                                    layout->level[level - 1], layout->level[level],
                                    layout->texel, layout->format == r16 ? 2 : 1);
        } else if (!t->src.start) memset(t->dst.start, t->fill, t->bytes);
        else {
            _Bool reverse = t->source == t->destination && t->dst.start > t->src.start;
            if (t->aspect) readAspect(t);
            else copyRows(t->src, t->dst, t->size, t->bytes, reverse);
            copied += t->bytes * t->size.height * t->size.depth;
            ++copies;
        }
        if (second) os_unfair_lock_unlock(second);
        os_unfair_lock_unlock(first);
    }
    GPU_TRACE(8, "blit copies=%lu bytes=%lu\n", copies, copied);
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

#ifndef IUWP_SYSTEM_GPU
// QuartzCore still owns layer geometry and device configuration. Only redirect
// drawable acquisition for layers configured with the application-local device.
extern void *class_getInstanceMethod(Class, SEL);
extern void *method_setImplementation(void *, void *);
typedef struct { double width, height; } LayerSize;
@interface CAMetalLayer : NSObject
@property(readonly) id device;
@property(readonly) LayerSize drawableSize;
@property(readonly) UInt pixelFormat;
@property(readonly) _Bool framebufferOnly;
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
        _Bool resident = isResidentColor(_texture) && _texture.pixelFormat == bgra8 &&
                         _texture->attachment && (_texture->dirty & colorAspect);
        if (resident) {
            status = iuwp_submit_metal_resident(_texture->attachment,
                                                (uint32_t)_texture.width,
                                                (uint32_t)_texture.height);
        } else if (syncColor(_texture, 0)) {
            status = iuwp_submit_metal(_texture->pixels, _texture.width, _texture.height, _texture.width * 4);
        }
        GPU_TRACE(4, "present %lux%lu resident=%d status=%d\n",
                  _texture.width, _texture.height, (int)resident, status);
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
    _Bool fbOnly = layer.framebufferOnly;
    desc.storageMode = 0;
    desc.usage = fbOnly ? renderTarget : (renderTarget | shaderRead);
    IUWPGPUTexture *texture = [device newTextureWithDescriptor:desc];
    if (!texture) return 0;
    texture->framebufferOnly = fbOnly;
    texture->layerDrawable = 1;
    IUWPGPUDrawable *drawable = [IUWPGPUDrawable new];
    drawable.layer = layer;
    drawable.texture = texture;
    [texture release];
    return [drawable autorelease];
}
#endif

@interface IUWPGPUCommands : NSObject {
    NSMutableArray *encoders, *scheduledHandlers, *handlers;
#ifndef IUWP_SYSTEM_GPU
    IUWPGPUDrawable *drawable;
#endif
    uint32_t completionToken;
    _Bool invalidPresentation;
    _Bool enqueued;
    UInt state;
}
@property(nonatomic, retain) IUWPGPUQueue *commandQueue;
@property(nonatomic, retain) id label;
@property(nonatomic) _Bool retainedReferences;
@property(nonatomic) UInt errorOptions;
@property(nonatomic) UInt protectionOptions;
- (void)deliverHandlers:(NSMutableArray *)callbacks;
- (UInt)status;
- (void)waitUntilCompleted;
@end
typedef struct { IUWPGPUCommands *commands; NSMutableArray *handlers; } Delivery;
static void deliverCompletion(void *context) {
    Delivery *delivery = context;
#ifndef IUWP_SYSTEM_GPU
    // A blocking GPU trap would stall every emulated thread. Yield between
    // polls and keep callbacks ordered on the command queue's serial lane.
    while ([delivery->commands status] == scheduledState) usleep(1000);
#endif
    [delivery->commands deliverHandlers:delivery->handlers];
    [delivery->handlers release];
    [delivery->commands release];
    free(delivery);
}
@implementation IUWPGPUCommands
TRACE_MISSING_SELECTOR
- (id)device { return _commandQueue.device; }
- (void)enqueue {
    os_unfair_lock_lock(&_commandQueue->lock);
    if (state == pending) enqueued = 1;
    os_unfair_lock_unlock(&_commandQueue->lock);
}
- (void)setResponsibleTaskIDs:(const void *)tasks count:(UInt)count {
    // The worker attributes all commands to the submitting guest task.
    if (count && !tasks) invalidPresentation = 1;
}
- (id)error {
    return [self status] == failed ? [NSError errorWithDomain:@"MTLCommandBufferErrorDomain" code:1 userInfo:0] : 0;
}
// The synchronous transport has no hardware timestamp queries.
- (double)GPUStartTime { return 0; }
- (double)GPUEndTime { return 0; }
- (void)storeHandler:(Completion)handler inList:(NSMutableArray **)list {
    if (!handler) return;
    id block = _Block_copy(handler);
    os_unfair_lock_lock(&_commandQueue->lock);
    if (state == pending) {
        if (!*list) *list = [NSMutableArray new];
        [*list addObject:block];
    }
    os_unfair_lock_unlock(&_commandQueue->lock);
    _Block_release(block);
}
- (void)addScheduledHandler:(Completion)handler { [self storeHandler:handler inList:&scheduledHandlers]; }
- (void)addCompletedHandler:(Completion)handler { [self storeHandler:handler inList:&handlers]; }
- (void)deliverHandlers:(NSMutableArray *)callbacks {
    UInt n = [callbacks count];
    for (UInt i = 0; i < n; ++i) {
        Completion callback = [callbacks objectAtIndex:i];
#ifdef IUWP_SYSTEM_GPU
        BLOCK_INVOKE((CommandBlock *)callback)(callback, self);
#else
        callback(self);
#endif
    }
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
    if (state != pending || !desc) return 0;
    Attachments *colors = desc.colorAttachments;
    Attachment *first = [colors objectAtIndexedSubscript:0];
    IUWPGPUTexture *target = first.texture;
    GPU_TRACE(8, "render format=%lu load=%lu store=%lu depth=%d stencil=%d\n",
              target.pixelFormat, first.loadAction, first.storeAction,
              !!desc.depthAttachment.texture, !!desc.stencilAttachment.texture);
    Attachment *depth = desc.depthAttachment, *stencil = desc.stencilAttachment;
    if (target.pixelFormat != bgra8) {
        GPU_TRACE(16, "offscreen format=%lu size=%lux%lu load=%lu store=%lu\n",
                  target.pixelFormat, target.width, target.height, first.loadAction, first.storeAction);
    }
    GPU_TRACE(6, "attachments depth=%lu/%lu stencil=%lu/%lu\n", depth.loadAction, depth.storeAction,
              stencil.loadAction, stencil.storeAction);
    if (![target isKindOfClass:[IUWPGPUTexture class]] || target.device != _commandQueue.device ||
        !renderColor(target.pixelFormat) || (target.usage && !(target.usage & renderTarget)) ||
        !validAspect(depth, target, 0) || !validAspect(stencil, target, 1) ||
        first.loadAction > loadClear ||
        first.level || first.slice || first.depthPlane) return 0;
    UInt samples = target.sampleCount;
    if (samples > 1) {
        IUWPGPUTexture *resolve = first.resolveTexture;
        if (first.storeAction != resolveSamples || first.loadAction == 1 ||
            first.resolveLevel || first.resolveSlice || first.resolveDepthPlane ||
            ![resolve isKindOfClass:[IUWPGPUTexture class]] || resolve.device != target.device ||
            !isResidentColor(resolve) || resolve.width != target.width || resolve.height != target.height ||
            resolve.pixelFormat != target.pixelFormat || (resolve.usage && !(resolve.usage & renderTarget)))
            return 0;
        // Only this destination survives the memoryless pass.
        target = resolve;
    } else if (first.storeAction > store || first.resolveTexture) return 0;
    for (UInt i = 1; i < 8; ++i) if ([colors objectAtIndexedSubscript:i].texture) return 0;
    // Snapshot attachment state now. The caller may reuse the descriptor immediately.
    IUWPGPUPass *pass = [self beginEncoder:[IUWPGPUPass class]];
    if (!pass) return 0;
    pass->target = _retainedReferences ? [target retain] : target;
    pass->sampleCount = samples;
    pass->viewport = (Viewport){0, 0, target.width, target.height, 0, 1};
    pass->scissor = (Scissor){0, 0, target.width, target.height};
    pass->depth = _retainedReferences ? [depth.texture retain] : depth.texture;
    pass->stencil = _retainedReferences ? [stencil.texture retain] : stencil.texture;
    pass->raster.state.compare = 7;
    pass->raster.instances = 1;
    pass->storeColor = first.storeAction == store || samples > 1;
    pass->loadAction = (uint32_t)first.loadAction;
    pass->clearColor = first.loadAction == loadClear && pass->storeColor;
    pass->clearDepth = pass->depth && (depth.loadAction == loadClear || samples > 1);
    pass->clearStencil = pass->stencil && stencil.loadAction == loadClear;
    if (pass->clearColor) pass->color = first.clearColor;
    if (pass->clearDepth && depth.loadAction == loadClear) pass->z = (float)depth.clearDepth;
    if (pass->clearStencil) pass->ref = (uint8_t)stencil.clearStencil;
    return pass;
}
- (id)blitCommandEncoder { return [self beginEncoder:[IUWPGPUBlit class]]; }
- (id)computeCommandEncoder { return [self beginEncoder:[IUWPGPUCompute class]]; }
- (id)computeCommandEncoderWithDispatchType:(UInt)type {
    return type == 0 ? [self computeCommandEncoder] : 0;
}
#ifdef IUWP_SYSTEM_GPU
- (void)presentDrawable:(id)value {
    (void)value;
    if (state == pending) invalidPresentation = 1;
}
#else
- (void)presentDrawable:(IUWPGPUDrawable *)value {
    if (state != pending) return;
    if (drawable || ![value isKindOfClass:[IUWPGPUDrawable class]] || value.texture.device != self.device)
        invalidPresentation = 1;
    else drawable = [value retain];
}
#endif
- (void)commit {
    os_unfair_lock_lock(&_commandQueue->lock);
    if (state != pending) {
        os_unfair_lock_unlock(&_commandQueue->lock);
        return;
    }
    // Protected rendering is unavailable on the shared DXGI transport.
    state = invalidPresentation || _protectionOptions ? failed : committed;
    UInt count = [encoders count];
    for (UInt i = 0; i < count; ++i) {
        IUWPGPUEncoder *encoder = [encoders objectAtIndex:i];
        if (!encoder->ended || encoder->invalid) {
            GPU_TRACE(12, "rejected encoder index=%lu/%lu ended=%d invalid=%d\n", i, count, encoder->ended, encoder->invalid);
            state = failed;
            break;
        }
    }
    _Bool grouped = 0;
    uint64_t epoch = __atomic_add_fetch(&stageEpochCounter, 1, __ATOMIC_RELAXED);
    for (UInt i = 0; state != failed && i < count; ++i) {
        IUWPGPUEncoder *encoder = [encoders objectAtIndex:i];
#ifdef IUWP_SYSTEM_GPU
        // Preserve synchronous handler delivery and resource ownership for
        // unretained commands. Only the final private pass may run ahead.
        encoder->queueLast = pipelinePrivate && i + 1 == count && !handlers && !scheduledHandlers &&
                             _retainedReferences;
#else
        encoder->queueLast = pipelineDrawables && i + 1 == count && (!handlers || _commandQueue.completionQueue);
        if (drawable && i + 1 == count) encoder->presentTarget = drawable.texture;
#endif
        encoder->executingQueue = _commandQueue;
        encoder->intermediate = i + 1 < count;
        int result = [encoder executeWithEpoch:epoch];
        encoder->executingQueue = 0;
        // A successful terminal draw submits the entire preceding group,
        // including earlier chunks of this encoder. A failed draw may not.
        if (encoder->lastResidentDraw != noResidentDraw)
            grouped = encoder->lastResidentDraw == residentAppended;
        encoder->presentTarget = 0;
        completionToken = encoder->drawToken;
        if (result) {
            GPU_TRACE(12, "execution failed index=%lu/%lu\n", i, count);
            state = failed;
        }
    }
    // Empty, failed and blit-only tails may not issue a terminal render.
    // A queued final pass already owns the group until its ticket resolves.
    if (grouped && !completionToken && !drainResidentPasses()) state = failed;
#ifdef IUWP_SYSTEM_GPU
    if (state != failed) state = completionToken ? scheduledState : completed;
    GPU_TRACE(12, "commit encoders=%lu drawable=0 status=%lu\n", count, state);
#else
    if (state != failed) state = [drawable submit] ? failed : (completionToken ? scheduledState : completed);
    GPU_TRACE(12, "commit encoders=%lu drawable=%d status=%lu\n", count, !!drawable, state);
#endif
    NSMutableArray *scheduled = scheduledHandlers, *callbacks = handlers;
    scheduledHandlers = handlers = 0;
    [self retain];
    os_unfair_lock_unlock(&_commandQueue->lock);
    // User blocks must run outside the command queue lock.
    [self deliverHandlers:scheduled];
    [scheduled release];
    id targetQueue = _commandQueue.completionQueue;
#ifndef IUWP_SYSTEM_GPU
    if (!completionToken) targetQueue = 0;
#endif
    Delivery *delivery = callbacks && targetQueue ? calloc(1, sizeof *delivery) : 0;
    if (delivery) {
        *delivery = (Delivery){self, callbacks};
        dispatch_async_f(targetQueue, delivery, deliverCompletion);
        return;
    }
    if (callbacks && completionToken) [self waitUntilCompleted];
    [self deliverHandlers:callbacks];
    [callbacks release];
    [self release];
}
- (UInt)drawStatusWaiting:(_Bool)wait {
    os_unfair_lock_lock(&_commandQueue->lock);
    if (completionToken && (wait || state == scheduledState)) {
        uint32_t ready = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDrawStatus, .a=completionToken, .b=wait});
        if (ready != 2 && state == scheduledState) state = ready ? completed : failed;
    }
    UInt result = state == pending && enqueued ? 1 : state;
    os_unfair_lock_unlock(&_commandQueue->lock);
    return result;
}
- (UInt)status { return [self drawStatusWaiting:0]; }
- (void)waitUntilCompleted { (void)[self drawStatusWaiting:1]; }
- (void)waitUntilScheduled { (void)[self status]; }
- (void)commitAndWaitUntilSubmitted {
    [self commit];
#ifdef IUWP_SYSTEM_GPU
    // A local worker ticket precedes broker submission. The synchronous
    // bridge reports completion as the first confirmed submission boundary.
    if (completionToken) [self waitUntilCompleted];
#endif
}
- (void)dealloc {
    if (completionToken) iuwp_gpu_command((IuwpGpuRequest){.op=IuwpDrawRetire, .a=completionToken});
    [encoders release];
#ifndef IUWP_SYSTEM_GPU
    [drawable release];
#endif
    [_label release];
    [scheduledHandlers release];
    [handlers release];
    [_commandQueue release];
    [super dealloc];
}
@end
@implementation IUWPGPUQueue
TRACE_MISSING_SELECTOR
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
    [_submissionQueue release];
    [_completionQueue release];
    [_label release];
    [_device release];
    [super dealloc];
}
@end

#include "metalcompiler.h"

@implementation IUWPGPUDevice
TRACE_MISSING_SELECTOR
- (id)newDepthStencilStateWithDescriptor:(DepthDescriptor *)d {
    if (!d || d.depthCompareFunction > 7) return 0;
    DepthState value = {.compare=d.depthCompareFunction, .write=[d isDepthWriteEnabled]};
    if (!faceState(d.frontFaceStencil, &value.front) || !faceState(d.backFaceStencil, &value.back)) return 0;
    IUWPGPUDepth *result = [IUWPGPUDepth new];
    if (!result) return 0;
    result.device = self;
    result.label = d.label;
    result->value = value;
    GPU_TRACE(8, "depth compare=%u write=%u faces=%u/%u\n", value.compare, value.write, value.front.enabled, value.back.enabled);
    return result;
}
- (id)newSamplerStateWithDescriptor:(SamplerDescriptor *)d {
    if (!d || d.minFilter > 1 || d.magFilter > 1 || d.mipFilter > 2 ||
        d.sAddressMode > 5 || d.tAddressMode > 5 || d.rAddressMode > 5 ||
        !d.maxAnisotropy || d.maxAnisotropy > 16 || d.compareFunction > 7 ||
        !(d.lodMinClamp >= 0 && d.lodMinClamp <= d.lodMaxClamp)) return 0;
    UInt border = [d respondsToSelector:@selector(borderColor)] ? d.borderColor : 0;
    UInt reduction = [d respondsToSelector:@selector(reductionMode)] ? d.reductionMode : 0;
    float bias = [d respondsToSelector:@selector(lodBias)] ? d.lodBias : 0;
    if (border > 2 || reduction > 2 || !__builtin_isfinite(bias)) return 0;
    IUWPGPUSampler *sampler = [IUWPGPUSampler new];
    if (!sampler) return 0;
    sampler.device = self;
    sampler.label = d.label;
    sampler->state = (SamplerState){d.minFilter, d.magFilter, d.mipFilter,
        d.sAddressMode, d.tAddressMode, d.rAddressMode, d.maxAnisotropy, d.compareFunction,
        border, reduction, d.normalizedCoordinates, d.supportArgumentBuffers, d.lodAverage,
        d.lodMinClamp, d.lodMaxClamp, bias};
    GPU_TRACE(6, "sampler filters=%lu/%lu/%lu address=%lu/%lu\n",
              d.minFilter, d.magFilter, d.mipFilter, d.sAddressMode, d.tAddressMode);
    return sampler;
}
+ (void)load {
    const char *mode = getenv("IUWP_PIPELINED");
#ifdef IUWP_SYSTEM_GPU
    pipelinePrivate = !mode || (mode[0] == '1' && !mode[1]);
    const char *value = getenv("IUWP_GPU_TRACE");
#else
    pipelineDrawables = mode && mode[0] == '1' && !mode[1];
    const char *value = getenv("IUWP_GPU_TRACE");
    if (!value) value = getenv("IUWP_TRACE");
#endif
    const char *batch = getenv("IUWP_BATCH_PASSES");
    _Bool batchPasses = batch && batch[0] == '1' && !batch[1];
#ifdef IUWP_SYSTEM_GPU
    // Keep first-command connection lazy until a private pass can benefit.
    defaultGrouping = (!batch || batchPasses) ? passesProbe : passesSeparate;
#else
    defaultGrouping = batchPasses ? passesGrouped :
                      (pipelineDrawables && !batch ? passesProbe : passesSeparate);
#endif
    const char *textures = getenv("IUWP_COMPRESSED_TEXTURES");
    compressedTextures = textures && textures[0] == '1' && !textures[1];
    tracing = value && value[0] == '1' && !value[1];
#ifndef IUWP_SYSTEM_GPU
    void *method = class_getInstanceMethod([CAMetalLayer class], @selector(nextDrawable));
    if (method) systemDrawable = method_setImplementation(method, acquireDrawable);
#endif
}
- (id)initWithAcceleratorPort:(unsigned)port {
    self = [super init];
    if (!self) return 0;
    uint32_t pixel = 0;
    if (!port || IORegistryEntryGetRegistryEntryID(port, &registry) || !registry || iuwp_gpu_connect(port) ||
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
- (id)newLibraryWithSource:(NSString *)source options:(id)options error:(id *)error {
    id result = hasCompiler() ? compileLibrary(self, source, options, error) :
                               [super newLibraryWithSource:source options:options error:error];
    GPU_TRACE(12, "library source units=%lu options=%d success=%d\n", source.length, !!options, !!result);
    return result;
}
- (id)newLibraryWithBytes:(const void *)bytes length:(size_t)length error:(id *)error {
    IUWPGPULibrary *result = 0;
    bytes = metalLibrarySlice(bytes, &length);
    if (bytes && length && length <= IUWP_GPU_LIBRARY_LIMIT) {
        result = [IUWPGPULibrary new];
        if (result) {
            result->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpLibrary,
                .data=(uintptr_t)bytes, .length=(uint32_t)length});
            if (result->handle) {
                result.device = self;
                size_t n = metalMetadataSize(bytes, length);
                if (n && (result->metadata = calloc(1, n))) {
                    memcpy(result->metadata, bytes, n);
                    result->metadataSize = n;
                }
            }
            else { [result release]; result = 0; }
        }
    }
    if (!result && error) *error = [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:2 userInfo:0];
    GPU_TRACE(12, "library data success=%d\n", !!result);
    return result;
}
- (UInt)minimumLinearTextureAlignmentForPixelFormat:(UInt)format {
    // All supported linear formats fit the same 16-byte buffer allocation unit.
    switch (format) {
        case a8: case r8: case r16: case rg8: case rg16Float: case rgba16Float: case rgba8: case bgra8: return 16;
        default: return 0;
    }
}
- (UInt)minimumTextureBufferAlignmentForPixelFormat:(UInt)format {
    return [self minimumLinearTextureAlignmentForPixelFormat:format];
}
- (id)newBinaryArchiveWithDescriptor:(id)descriptor error:(id *)error {
    // Apple GPU pipeline archives cannot be consumed by the Vulkan worker.
    (void)descriptor;
    if (error) *error = [NSError errorWithDomain:@"MTLBinaryArchiveErrorDomain" code:2 userInfo:0];
    return 0;
}
- (id)newPipelineLibraryWithFilePath:(NSString *)path error:(id *)error {
    // The inherited loader selects a pipelines.<GPU> cache by dereferencing
    // targetDeviceInfo. No Apple GPU cache is compatible with this device.
    // Report the loader's cache-open error so callers can use their AIR library.
    (void)path;
    if (error) *error = [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:6 userInfo:0];
    return 0;
}
// Route file and bundle libraries through the same AIR loader as dispatch data.
// The inherited device implementation creates functions owned by the Apple driver.
- (id)newLibraryWithURL:(NSURL *)url error:(id *)error {
    if (![url isFileURL]) return [self newLibraryWithBytes:0 length:0 error:error];
    NSData *data = [NSData dataWithContentsOfURL:url options:1 error:error]; // mapped if safe
    if (!data) return 0;
    return [self newLibraryWithBytes:data.bytes length:data.length error:error];
}
- (id)newLibraryWithFile:(NSString *)path error:(id *)error {
    return [self newLibraryWithURL:path ? [NSURL fileURLWithPath:path] : 0 error:error];
}
- (id)newDefaultLibraryWithBundle:(NSBundle *)bundle error:(id *)error {
    // _MTLDevice's implementation opens the resource itself and passes
    // specialization to MTLCompilerService, bypassing our library objects.
    NSURL *url = [bundle URLForResource:@"default" withExtension:@"metallib"];
    if (!url) {
        if (error) *error = [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:6 userInfo:0];
        return 0;
    }
    return [self newLibraryWithURL:url error:error];
}
- (id)newDefaultLibrary {
    // The inherited loader returns firmware functions without host handles.
    // For an extension the main bundle is the .appex, not its containing app.
    return [self newDefaultLibraryWithBundle:[NSBundle mainBundle] error:0];
}
- (id)newLibraryWithData:(id)data error:(id *)error {
    const void *bytes = 0;
    size_t length = 0;
    id mapped = data && dispatch_data_get_size(data) <= IUWP_GPU_LIBRARY_LIMIT ?
        dispatch_data_create_map(data, &bytes, &length) : 0;
    id result = [self newLibraryWithBytes:mapped ? bytes : 0 length:length error:error];
    [mapped release];
    return result;
}
- (id)newComputePipelineStateWithFunction:(IUWPGPUFunction *)function options:(UInt)options
                              reflection:(id *)reflection error:(id *)error {
    if (reflection) *reflection = 0;
    if (!options && [function isKindOfClass:[IUWPGPUFunction class]] &&
        function.device == self && [function functionType] == 3) {
        IUWPGPUComputePipeline *state = [IUWPGPUComputePipeline new];
        if (state) {
            state->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpPipeline, .a=function->handle});
            if (state->handle) {
                uint32_t limits[4] = {0};
                for (uint32_t i = IuwpMaxThreads; i <= IuwpStaticThreadgroupBytes; ++i)
                    limits[i] = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpPipelineInfo, .a=state->handle, .b=i});
                if (limits[IuwpMaxThreads] > 1 && limits[IuwpExecutionWidth] > 1 && limits[IuwpStaticThreadgroupBytes]) {
                    state.device = self;
                    state.maxTotalThreadsPerThreadgroup = limits[IuwpMaxThreads] - 1;
                    state.threadExecutionWidth = limits[IuwpExecutionWidth] - 1;
                    state.staticThreadgroupMemoryLength = limits[IuwpStaticThreadgroupBytes] - 1;
                    return state;
                }
            }
            [state release];
        }
    }
    if (error) *error = [NSError errorWithDomain:@"MTLRenderPipelineErrorDomain" code:1 userInfo:0];
    return 0;
}
- (id)newComputePipelineStateWithFunction:(IUWPGPUFunction *)function error:(id *)error {
    return [self newComputePipelineStateWithFunction:function options:0 reflection:0 error:error];
}
- (id)newComputePipelineStateWithDescriptor:(ComputeDescriptor *)descriptor error:(id *)error {
    return [self newComputePipelineStateWithDescriptor:descriptor options:0 reflection:0 error:error];
}
- (id)newComputePipelineStateWithDescriptor:(ComputeDescriptor *)descriptor options:(UInt)options
                                reflection:(id *)reflection error:(id *)error {
    if (reflection) *reflection = 0;
    if (descriptor.supportIndirectCommandBuffers || descriptor.maxTotalThreadsPerThreadgroup) {
        if (error) *error = [NSError errorWithDomain:@"MTLRenderPipelineErrorDomain" code:1 userInfo:0];
        return 0;
    }
    IUWPGPUComputePipeline *state = [self newComputePipelineStateWithFunction:descriptor.computeFunction
        options:options reflection:reflection error:error];
    state.label = descriptor.label;
    return state;
}
- (id)newRenderPipelineStateWithDescriptor:(PipelineDescriptor *)descriptor error:(id *)error {
    IUWPGPUFunction *v = descriptor.vertexFunction, *f = descriptor.fragmentFunction;
    if (![v isKindOfClass:[IUWPGPUFunction class]] && ![f isKindOfClass:[IUWPGPUFunction class]]) {
        id original = [super newRenderPipelineStateWithDescriptor:descriptor error:error];
        GPU_TRACE(8, "render pipeline success=%d\n", !!original);
        return original;
    }
    IUWPGPUPipeline *result = 0;
    PipelineState state;
    if ([v isKindOfClass:[IUWPGPUFunction class]] && [f isKindOfClass:[IUWPGPUFunction class]] &&
        v.device == self && f.device == self && pipelineState(descriptor, &state)) {
        result = [IUWPGPUPipeline new];
        if (result) {
            result->colorFormat = state.colorFormat;
            result->sampleCount = state.samples;
            uint32_t length = offsetof(PipelineState, inputs) + state.count * sizeof(VertexInput);
            if (state.samples == 1) {
                // Older bridges expect attributes immediately after colorFormat.
                memmove((uint8_t *)&state + offsetof(PipelineState, samples), state.inputs,
                        state.count * sizeof(VertexInput));
                length -= sizeof state.samples;
            }
            result->handle = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpPipeline, .a=v->handle, .b=f->handle,
                .data=(uintptr_t)&state, .length=length});
            if (result->handle) result->fragmentTextures = iuwp_gpu_command((IuwpGpuRequest){
                .op=IuwpFragmentTextures, .a=result->handle});
            if (result->fragmentTextures & (1u << 16)) result.device = self;
            else { [result release]; result = 0; }
        }
    }
    if (!result) {
        PipelineColor *color = (id)[descriptor.colorAttachments objectAtIndexedSubscript:0];
        GPU_TRACE(16, "pipeline rejected format=%lu depth=%lu stencil=%lu samples=%lu vertex=%d fragment=%d\n",
                  color.pixelFormat, descriptor.depthAttachmentPixelFormat, descriptor.stencilAttachmentPixelFormat,
                  descriptor.rasterSampleCount, !!v, !!f);
        if (error) *error = [NSError errorWithDomain:@"MTLRenderPipelineErrorDomain" code:1 userInfo:0];
    }
    GPU_TRACE(8, "render pipeline success=%d\n", !!result);
    return result;
}
- (id)newRenderPipelineStateWithDescriptor:(PipelineDescriptor *)descriptor options:(UInt)options
                                reflection:(id *)reflection error:(id *)error {
    if (reflection) *reflection = 0;
    if (options) {
        if (error) *error = [NSError errorWithDomain:@"MTLRenderPipelineErrorDomain" code:1 userInfo:0];
        return 0;
    }
    return [self newRenderPipelineStateWithDescriptor:descriptor error:error];
}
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
// Opt-in compatibility profile for clients selecting texture assets by
// iOS GPU family. Do not derive this from the Windows adapter name.
- (_Bool)supportsFeatureSet:(UInt)set { return compressedTextures && (set == 0 || set == 1); }
- (_Bool)supportsFamily:(long)family { return compressedTextures && (family == 1001 || family == 1002); }
- (_Bool)supportsTextureSampleCount:(UInt)count {
    if (count == 1) return 1;
    if (count != 2 && count != 4) return 0;
    if (__atomic_load_n(&verifiedSampleCounts, __ATOMIC_RELAXED) & count) return 1;
    // Older bridges cannot create a depth attachment with a sample count.
    // Probe this device before letting clients select a multisample pass.
    uint32_t shape[] = {1, 1, (uint32_t)count};
    uint32_t probe = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpAttachment, .a=depth16,
        .data=(uintptr_t)shape, .length=sizeof shape});
    if (!probe) return 0;
    iuwp_gpu_command((IuwpGpuRequest){.op=IuwpRelease, .a=probe});
    __atomic_fetch_or(&verifiedSampleCounts, (uint32_t)count, __ATOMIC_RELAXED);
    return 1;
}
// The renderer emits one view per draw. Metal also checks this when
// specializing a function from a framework's default library.
- (_Bool)supportsVertexAmplificationCount:(UInt)count { return count == 1; }
- (SizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)desc {
    TextureLayout l = {0};
    if (!desc || !makeLayout(&l, desc)) return (SizeAndAlign){0, 0};
    // The heap allocates a single buffer for all slices and mip levels.
    return [self heapBufferSizeAndAlignWithLength:l.sliceBytes * l.slices options:l.storage << 8];
}
- (id)newTextureLayoutWithDescriptor:(MTLTextureDescriptor *)desc isHeapOrBufferBacked:(_Bool)backed {
    TextureLayout l = {0};
    if (!desc || !makeLayout(&l, desc)) {
        GPU_TRACE(8, "unsupported layout %lux%lu format=%lu storage=%lu usage=%lu\n",
                  desc.width, desc.height, desc.pixelFormat, desc.storageMode, desc.usage);
        return 0;
    }
    UInt bytes = l.sliceBytes * l.slices;
    SizeAndAlign allocation = {bytes, 16};
    if (backed) allocation = [self heapBufferSizeAndAlignWithLength:bytes options:l.storage << 8];
    // ATX maps the ASTC payload by page. Ordinary linear textures keep
    // their packed size, and heap reservations use the heap's allocator.
    else if (l.blockWidth && !l.pvrtc) allocation = (SizeAndAlign){(bytes + 16383) & ~16383UL, 16384};
    if (!allocation.size) return 0;
    IUWPGPUTextureLayout *layout = [IUWPGPUTextureLayout new];
    if (!layout) return 0;
    layout->allocation = allocation;
    layout->layout = l;
    GPU_TRACE(8, "texture layout %lux%lu format=%lu bytes=%lu backed=%d\n",
              desc.width, desc.height, l.format, allocation.size, backed);
    return layout;
}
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
- (id)newBufferWithBytesNoCopy:(void *)bytes length:(UInt)length options:(UInt)options
                    deallocator:(BufferDeallocator)dispose {
    if (!bytes || (options & 0xf0) || ![self heapBufferSizeAndAlignWithLength:length options:options].size ||
        length > SIZE_MAX - (uintptr_t)bytes) return 0;
    IUWPGPUBuffer *buffer = [IUWPGPUBuffer new];
    if (!buffer) return 0;
    buffer->storage = bytes;
    buffer->allocation.size = length;
    buffer->borrowed = 1;
    if (dispose) buffer->dispose = _Block_copy(dispose);
    buffer.device = self;
    buffer.length = length;
    buffer.resourceOptions = options;
    return buffer;
}
- (id)newTextureWithBytesNoCopy:(void *)bytes length:(UInt)length descriptor:(MTLTextureDescriptor *)desc
                    deallocator:(BufferDeallocator)dispose {
    // QuartzCore can lend a read-only mapping of an ATX file. Keep the
    // original length for the callback, but sample only the packed image.
    TextureLayout l = {0};
    if (!desc || !bytes || !makeLayout(&l, desc) || l.type != texture2D || l.count != 1 ||
        l.sliceBytes > length || (l.usage & (shaderWrite | renderTarget)) ||
        l.format == depth32 || l.format == stencil8 || l.format == depth32Stencil8) return 0;
    IUWPGPUTexture *texture = [IUWPGPUTexture new];
    if (!texture) return 0;
    texture->imported = [self newBufferWithBytesNoCopy:bytes length:length options:0 deallocator:dispose];
    if (!texture->imported) {
        [texture release];
        return 0;
    }
    l.storage = 0;
    l.usage |= shaderRead;
    texture->layout = l;
    texture->pixels = bytes;
    texture.device = self;
    GPU_TRACE(8, "import texture %lux%lu format=%lu bytes=%lu\n", texture.width, texture.height, l.format, length);
    return texture;
}
- (id)newCommandQueue {
    IUWPGPUQueue *queue = [IUWPGPUQueue new];
    if (!queue) return 0;
    queue.device = self;
    queue->grouping = defaultGrouping;
#ifndef IUWP_SYSTEM_GPU
    if (queue->grouping == passesProbe) canGroupPasses(queue);
    else GPU_TRACE(4, "pass groups=%d\n", queue->grouping == passesGrouped);
    if (pipelineDrawables)
        queue.completionQueue = [dispatch_queue_create("org.iuwp.metal.completion", 0) autorelease];
#endif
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
    TextureLayout layout = {0};
    if (!makeLayout(&layout, desc)) {
        GPU_TRACE(8, "unsupported texture %lux%lu type=%lu format=%lu storage=%lu usage=%lu\n",
                  w, h, desc.textureType, desc.pixelFormat, desc.storageMode, desc.usage);
        return 0;
    }
    IUWPGPUTexture *texture = [IUWPGPUTexture new];
    if (!texture) return 0;
    texture->layout = layout;
    if (layout.type != textureMS && !isResidentColor(texture) && !ensurePixels(texture)) {
        [texture release];
        return 0;
    }
    texture.device = self;
    return texture;
}
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc iosurface:(IOSurfaceRef)surface plane:(UInt)plane {
    if (!desc || !surface || plane) return 0;
    size_t surfaceWidth = IOSurfaceGetWidth(surface);
    size_t surfaceHeight = IOSurfaceGetHeight(surface);
    uint32_t surfaceFormat = IOSurfaceGetPixelFormat(surface);
    uint32_t localID = IOSurfaceGetID(surface);
    GPU_TRACE(16, "surface %lux%lu format=%u id=%u descriptor=%lux%lu type=%lu format=%lu levels=%lu samples=%lu\n",
              surfaceWidth, surfaceHeight, surfaceFormat, localID, desc.width, desc.height,
              desc.textureType, desc.pixelFormat, desc.mipmapLevelCount, desc.sampleCount);
    // IOSurface uses a FourCC, while the Metal descriptor uses MTLPixelFormat.
    if (!surfaceWidth || !surfaceHeight || !localID || surfaceFormat != 0x42475241u ||
        surfaceWidth != desc.width || surfaceHeight != desc.height || desc.textureType != texture2D ||
        (desc.pixelFormat != bgra8 && desc.pixelFormat != bgra8SRGB) ||
        desc.mipmapLevelCount != 1 || desc.sampleCount != 1)
        return 0;
    TextureLayout layout = {0};
    if (!makeLayout(&layout, desc) || layout.type != texture2D ||
        (layout.format != bgra8 && layout.format != bgra8SRGB) ||
        layout.count != 1 || layout.slices != 1) return 0;
    CFRetain(surface);
    IUWPGPUTexture *texture = [IUWPGPUTexture new];
    if (!texture) {
        CFRelease(surface);
        return 0;
    }
    texture->layout = layout;
    texture->surface = (void *)surface;
    texture->surfaceID = localID;
    texture->attachment = iuwp_gpu_command((IuwpGpuRequest){.op=IuwpSurfaceAttachment,
        .a=localID, .b=layout.format == bgra8SRGB ? IUWP_GPU_SURFACE_SRGB : 0,
        .width=(uint32_t)surfaceWidth, .height=(uint32_t)surfaceHeight});
    if (!texture->attachment) {
        GPU_TRACE(8, "surface attachment rejected id=%u\n", localID);
        [texture release];
        return 0;
    }
    // The surface itself is the live CPU-visible image; no shadow is allocated.
    texture->resident = colorAspect;
    texture.device = self;
    return texture;
}
@end

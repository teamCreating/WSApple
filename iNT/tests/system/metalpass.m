// Exercise the system framework with no direct link to the renderer or transport.
#include <stdint.h>
typedef unsigned long UInt;
typedef struct { double r, g, b, a; } Color;
typedef struct { UInt x, y, z, width, height, depth; } Region;
typedef struct { UInt x, y, z; } Origin;
typedef struct { UInt width, height, depth; } Size;
typedef struct { UInt size, align; } SizeAndAlign;
typedef struct { UInt location, length; } ByteRange;
typedef struct { double width, height; } LayerSize;
typedef struct { double x, y, width, height, nearZ, farZ; } Viewport;
typedef struct { UInt x, y, width, height; } Scissor;
@interface CAMetalLayer
+ (instancetype)layer;
@property(retain) id device;
@property LayerSize drawableSize;
@property UInt pixelFormat;
@property _Bool framebufferOnly;
- (id)nextDrawable;
@end
extern id MTLCreateSystemDefaultDevice(void);
extern long write(int, const void *, UInt);
extern void *memset(void *, int, UInt);
extern int open(const char *, int, ...), close(int);
extern long read(int, void *, UInt);
extern id dispatch_data_create(const void *, UInt, void *, void (^)(void));
@interface NSDictionary
+ (id)dictionaryWithObject:(id)value forKey:(id)key;
@end
@interface MTLFunctionConstantValues
+ (instancetype)new;
- (void)setConstantValue:(const void *)value type:(UInt)type atIndex:(UInt)index;
- (void)reset;
@end
@interface MTLSamplerDescriptor
+ (instancetype)new;
@property UInt sAddressMode, mipFilter;
@property float lodMinClamp, lodMaxClamp;
@end
@interface MTLCompileOptions
+ (instancetype)new;
@property(copy) id preprocessorMacros;
@end
@interface MTLStencilDescriptor
+ (instancetype)new;
@property UInt stencilCompareFunction, depthStencilPassOperation;
@end
@interface MTLDepthStencilDescriptor
+ (instancetype)new;
@property UInt depthCompareFunction;
@property(getter=isDepthWriteEnabled) _Bool depthWriteEnabled;
@property(copy) id frontFaceStencil, backFaceStencil;
@end
@interface MTLRenderPipelineDescriptor
@property UInt depthAttachmentPixelFormat, stencilAttachmentPixelFormat, rasterSampleCount;
+ (instancetype)new;
@property(readonly) id vertexDescriptor;
@property(retain) id vertexFunction, fragmentFunction;
- (id)colorAttachments;
@end

@interface MTLCommandBufferDescriptor
+ (id)new;
@property _Bool retainedReferences;
@property UInt errorOptions;
@end
@interface MTLHeapDescriptor
+ (id)new;
@property UInt size, storageMode;
@end
@interface MTLTextureDescriptor
+ (instancetype)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)m;
@property UInt storageMode, usage, pixelFormat, textureType, arrayLength, depth, mipmapLevelCount, sampleCount;
@end
@interface ColorAttachment
@property UInt format, stride, offset, bufferIndex, writeMask, destinationRGBBlendFactor;
@property(getter=isBlendingEnabled) _Bool blendingEnabled;
@property UInt pixelFormat;
@property(retain) id texture, resolveTexture;
@property UInt loadAction, storeAction;
@property Color clearColor;
@property double clearDepth;
@property uint32_t clearStencil;
@end
@interface MTLRenderPassDescriptor
+ (instancetype)renderPassDescriptor;
@property(readonly) ColorAttachment *depthAttachment, *stencilAttachment;
- (id)colorAttachments;
- (ColorAttachment *)objectAtIndexedSubscript:(UInt)index;
@end
@protocol MetalObjects
- (id)attributes;
- (id)layouts;
- (void)setVertexBuffer:(id)b offset:(UInt)o atIndex:(UInt)i;
- (void)setFragmentBuffer:(id)b offset:(UInt)o atIndex:(UInt)i;
- (void)setFragmentBufferOffset:(UInt)o atIndex:(UInt)i;
- (id)newLibraryWithData:(id)data error:(id *)error;
- (id)newLibraryWithSource:(id)source options:(id)options error:(id *)error;
- (id)newFunctionWithName:(id)name;
- (id)newFunctionWithName:(id)name constantValues:(id)values error:(id *)error;
- (UInt)functionType;
- (id)newComputePipelineStateWithFunction:(id)f error:(id *)error;
- (id)computeCommandEncoder;
- (void)setComputePipelineState:(id)state;
- (void)setBuffer:(id)b offset:(UInt)o atIndex:(UInt)i;
- (void)setBytes:(const void *)p length:(UInt)n atIndex:(UInt)i;
- (void)setTexture:(id)t atIndex:(UInt)i;
- (void)dispatchThreads:(Size)grid threadsPerThreadgroup:(Size)threads;
- (void)dispatchThreadgroups:(Size)grid threadsPerThreadgroup:(Size)threads;
- (id)newRenderPipelineStateWithDescriptor:(id)desc error:(id *)error;
- (id)newDepthStencilStateWithDescriptor:(id)d;
- (void)setDepthStencilState:(id)d;
- (void)setStencilReferenceValue:(uint32_t)ref;
- (void)setFragmentBuffers:(const id *)b offsets:(const UInt *)o withRange:(ByteRange)r;
- (void)drawIndexedPrimitives:(UInt)t indexCount:(UInt)n indexType:(UInt)k indexBuffer:(id)b indexBufferOffset:(UInt)o;
- (void)drawIndexedPrimitives:(UInt)t indexCount:(UInt)n indexType:(UInt)k indexBuffer:(id)b indexBufferOffset:(UInt)o
              instanceCount:(UInt)i baseVertex:(long)v baseInstance:(UInt)first;
- (void)setRenderPipelineState:(id)pipeline;
- (void)setVertexBytes:(const void *)bytes length:(UInt)length atIndex:(UInt)index;
- (void)setFragmentBytes:(const void *)bytes length:(UInt)length atIndex:(UInt)index;
- (void)drawPrimitives:(UInt)type vertexStart:(UInt)start vertexCount:(UInt)count;
- (UInt)registryID;
- (_Bool)supportsTextureSampleCount:(UInt)n;
- (id)newCommandQueue;
- (id)newCommandQueueWithMaxCommandBufferCount:(UInt)count;
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc;
- (id)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)desc;
- (void)setFragmentSamplerState:(id)sampler atIndex:(UInt)index;
- (void)setFragmentTexture:(id)texture atIndex:(UInt)index;
- (id)newBufferWithBytes:(const void *)bytes length:(UInt)length options:(UInt)options;
- (id)newBufferWithLength:(UInt)length options:(UInt)options;
- (id)newHeapWithDescriptor:(MTLHeapDescriptor *)desc;
- (id)newTextureLayoutWithDescriptor:(MTLTextureDescriptor *)desc isHeapOrBufferBacked:(_Bool)backed;
- (SizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)desc;
- (UInt)alignment;
- (Size)copyGranularity;
- (UInt)usedSize;
- (UInt)heapOffset;
- (id)heap;
- (void *)contents;
- (id)commandBuffer;
- (id)commandBufferWithDescriptor:(id)descriptor;
- (id)commandBufferWithUnretainedReferences;
- (void)addCompletedHandler:(void (^)(id))handler;
- (void)addScheduledHandler:(void (^)(id))handler;
- (void)waitUntilScheduled;
- (id)blitCommandEncoder;
- (id)texture;
- (id)layer;
- (void)presentDrawable:(id)drawable;
- (_Bool)retainedReferences;
- (UInt)errorOptions;
- (void)fillBuffer:(id)buffer range:(ByteRange)range value:(unsigned char)value;
- (void)copyFromTexture:(id)source sourceSlice:(UInt)slice sourceLevel:(UInt)level sourceOrigin:(Origin)o
             sourceSize:(Size)s toTexture:(id)dst destinationSlice:(UInt)ds destinationLevel:(UInt)dl
      destinationOrigin:(Origin)d;
- (void)copyFromBuffer:(id)source sourceOffset:(UInt)offset sourceBytesPerRow:(UInt)row sourceBytesPerImage:(UInt)image sourceSize:(Size)size toTexture:(id)destination destinationSlice:(UInt)slice destinationLevel:(UInt)level destinationOrigin:(Origin)origin options:(UInt)options;
- (void)synchronizeResource:(id)resource;
- (void)copyFromTexture:(id)src sourceSlice:(UInt)slice sourceLevel:(UInt)level sourceOrigin:(Origin)o
             sourceSize:(Size)s toBuffer:(id)dst destinationOffset:(UInt)offset
 destinationBytesPerRow:(UInt)row destinationBytesPerImage:(UInt)image options:(UInt)options;
- (void)copyFromTexture:(id)src sourceSlice:(UInt)slice sourceLevel:(UInt)level sourceOrigin:(Origin)o
             sourceSize:(Size)s toBuffer:(id)dst destinationOffset:(UInt)offset
 destinationBytesPerRow:(UInt)row destinationBytesPerImage:(UInt)image;
- (void)setViewport:(Viewport)v;
- (void)setScissorRect:(Scissor)s;
- (void)optimizeContentsForGPUAccess:(id)texture;
- (UInt)setPurgeableState:(UInt)state;
- (UInt)allocatedSize;
- (_Bool)isFramebufferOnly;
- (_Bool)allowGPUOptimizedContents;
- (_Bool)isSparse;
- (id)parentTexture;
- (UInt)parentRelativeLevel;
- (id)newTextureViewWithPixelFormat:(UInt)format textureType:(UInt)type
                             levels:(ByteRange)levels slices:(ByteRange)slices;
- (UInt)resourceOptions;
- (void)replaceRegion:(Region)r mipmapLevel:(UInt)level withBytes:(const void *)src bytesPerRow:(UInt)row;
- (void)getBytes:(void *)dst bytesPerRow:(UInt)row bytesPerImage:(UInt)image fromRegion:(Region)r
     mipmapLevel:(UInt)level slice:(UInt)slice;
- (id)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)pass;
- (void)endEncoding;
- (void)commit;
- (void)waitUntilCompleted;
- (UInt)status;
- (void)getBytes:(void *)dst bytesPerRow:(UInt)pitch fromRegion:(Region)region mipmapLevel:(UInt)level;
- (void)release;
@end

static int buffers(id device) {
    uint32_t value = 123;
    id copy = [device newBufferWithBytes:&value length:sizeof value options:0];
    value = 456;
    if (![copy contents] || *(uint32_t *)[copy contents] != 123) return 10;
    [copy release];
    if ([device newBufferWithLength:~0UL options:0]) return 11;
    MTLHeapDescriptor *desc = [MTLHeapDescriptor new];
    desc.size = 64;
    desc.storageMode = 0;
    id heap = [device newHeapWithDescriptor:desc];
    [(id)desc release];
    id a = [heap newBufferWithLength:17 options:0];
    id b = [heap newBufferWithLength:32 options:0];
    if (![a contents] || ![b contents] || [heap usedSize] != 64 || [heap newBufferWithLength:1 options:0]) return 12;
    *(uint32_t *)[b contents] = value;
    UInt offset = [a heapOffset];
    [a release];
    a = [heap newBufferWithLength:32 options:0];
    if (!a || [a heapOffset] != offset || *(uint32_t *)[b contents] != value) return 13;
    [a release];
    [b release];
    if ([heap usedSize]) return 14;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:10
        width:4 height:4 mipmapped:1];
    td.storageMode = 0;
    td.usage = 1;
    id layout = [device newTextureLayoutWithDescriptor:td isHeapOrBufferBacked:1];
    id linear = [device newTextureLayoutWithDescriptor:td isHeapOrBufferBacked:0];
    SizeAndAlign need = [device heapTextureSizeAndAlignWithDescriptor:td];
    id texture = [heap newTextureWithDescriptor:td];
    td.mipmapLevelCount = 1;
    Size unit = [layout copyGranularity];
    if (!texture || need.size != 32 || need.align != 16 || [heap usedSize] != need.size ||
        [layout size] != need.size || [layout alignment] != need.align || [linear size] != 21 ||
        unit.width != 1 || unit.height != 1 || unit.depth != 1) return 15;
    [texture release];
    [layout release];
    [linear release];
    if ([heap usedSize] || [device newTextureLayoutWithDescriptor:0 isHeapOrBufferBacked:1]) return 16;
    [heap release];
    return 0;
}

enum { width = 37, height = 19, pitch = width + 3 };
static int completions;
__attribute__((noinline)) static void observe(id commands, int order, UInt expected) {
    [commands addCompletedHandler:^(id finished) {
        if ([finished status] != expected || completions + 1 != order) completions = -100;
        else ++completions;
    }];
}
static int matches(id texture, uint32_t color) {
    uint32_t pixels[height][pitch];
    memset(pixels, 0xa5, sizeof pixels);
    Region region = {0, 0, 0, width, height, 1};
    [texture getBytes:pixels bytesPerRow:sizeof pixels[0] fromRegion:region mipmapLevel:0];
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < pitch; ++x)
            if (pixels[y][x] != (x < width ? color : 0xa5a5a5a5)) return 0;
    return 1;
}

static int transfers(id device, id queue) {
    // Exercise distinct mip, array, cube face and volume offsets. Preserve
    // padding in both dimensions and never expose private storage to getBytes.
    const struct { UInt format, stride, type, slices, depth; } cases[] = {
        {1, 1, 2, 1, 1}, {20, 2, 3, 3, 1}, {70, 4, 5, 6, 1}, {80, 4, 7, 1, 4}
    };
    uint8_t data[64], out[64];
    for (UInt i = 0; i < sizeof data; ++i) data[i] = i + 1;
    id source = [device newBufferWithBytes:data length:sizeof data options:0];
    for (UInt i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:cases[i].format
            width:4 height:4 mipmapped:1];
        d.textureType = cases[i].type;
        d.depth = cases[i].depth;
        d.arrayLength = d.textureType == 3 ? cases[i].slices : 1;
        d.usage = 1;
        d.storageMode = 2;
        id gpu = [device newTextureWithDescriptor:d];
        d.storageMode = 0;
        id cpu = [device newTextureWithDescriptor:d];
        UInt slice = cases[i].slices - 1, planes = d.depth == 4 ? 2 : 1;
        UInt bytes = (d.depth == 4 ? 73 : 21) * cases[i].stride * cases[i].slices;
        if (!gpu || !cpu || [gpu allocatedSize] != bytes || [cpu allocatedSize] != bytes) return 30;
        id commands = [queue commandBuffer];
        id encoder = [commands blitCommandEncoder];
        Size size = {2, 2, planes};
        [encoder copyFromBuffer:source sourceOffset:4 sourceBytesPerRow:12 sourceBytesPerImage:28
                     sourceSize:size toTexture:gpu destinationSlice:slice destinationLevel:1
              destinationOrigin:(Origin){0} options:0];
        [encoder optimizeContentsForGPUAccess:gpu];
        [encoder copyFromTexture:gpu sourceSlice:slice sourceLevel:1 sourceOrigin:(Origin){0}
                      sourceSize:size toTexture:cpu destinationSlice:slice destinationLevel:1
               destinationOrigin:(Origin){0}];
        [encoder endEncoding];
        [commands commit];
        if ([commands status] != 4) return 31;
        Region region = {0, 0, 0, 2, 2, planes};
        memset(out, 0xee, sizeof out);
        [gpu getBytes:out bytesPerRow:12 bytesPerImage:28 fromRegion:region mipmapLevel:1 slice:slice];
        if (out[0] != 0xee) return 32;
        [cpu getBytes:out bytesPerRow:12 bytesPerImage:28 fromRegion:region mipmapLevel:1 slice:slice];
        for (UInt j = 0; j < sizeof out; ++j) {
            UInt inPlane = j % 28;
            _Bool active = j / 28 < planes && inPlane / 12 < 2 && inPlane % 12 < 2 * cases[i].stride;
            if (out[j] != (active ? data[4+j] : 0xee)) return 33;
        }
        if (slice) {
            [cpu getBytes:out bytesPerRow:12 bytesPerImage:28 fromRegion:region mipmapLevel:1 slice:0];
            if (out[0]) return 34;
        }
        [cpu getBytes:out bytesPerRow:12 bytesPerImage:28 fromRegion:region mipmapLevel:0 slice:slice];
        if (out[0]) return 35;
        if ([cpu setPurgeableState:3] != 2 || [cpu setPurgeableState:1] != 3 ||
            [cpu setPurgeableState:4] != 3 || [cpu setPurgeableState:2] != 4) return 36;
        [cpu getBytes:out bytesPerRow:12 bytesPerImage:28 fromRegion:region mipmapLevel:1 slice:slice];
        if (out[0]) return 37;
        [gpu release];
        [cpu release];
    }
    [source release];
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70
        width:4 height:4 mipmapped:0];
    d.storageMode = 0;
    d.usage = 1;
    id tex = [device newTextureWithDescriptor:d];
    Region r = {1, 2, 0, 2, 1, 1};
    [tex replaceRegion:r mipmapLevel:0 withBytes:data bytesPerRow:8];
    [tex getBytes:out bytesPerRow:8 fromRegion:r mipmapLevel:0];
    for (UInt i = 0; i < 8; ++i) if (out[i] != data[i]) return 38;
    [tex release];
    d.mipmapLevelCount = 4;
    if ([device newTextureWithDescriptor:d]) return 39;
    d.mipmapLevelCount = 1;
    d.textureType = 3;
    d.arrayLength = 1048577;
    if ([device newTextureWithDescriptor:d]) return 40;
    return 0;
}

static int scheduling(id queue) {
    __block int step = 0;
    id commands = [queue commandBuffer];
    [commands addCompletedHandler:^(id done) {
        step = step == 2 && [done status] == 4 ? 3 : -1;
    }];
    [commands addScheduledHandler:^(id scheduled) {
        [scheduled waitUntilScheduled];
        id nested = [queue commandBuffer];
        [nested commit];
        step = !step && [scheduled status] >= 3 && [nested status] == 4 ? 1 : -1;
    }];
    [commands addScheduledHandler:^(id scheduled) {
        step = step == 1 && [scheduled status] >= 3 ? 2 : -1;
    }];
    if (step) return 41;
    [commands commit];
    [commands waitUntilCompleted];
    [commands commit];
    return step == 3 ? 0 : 42;
}

static int aspects(id device, id queue, id color) {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    ColorAttachment *d = pass.depthAttachment, *s = pass.stencilAttachment;
    c.texture = color;
    c.loadAction = c.storeAction = d.storeAction = s.storeAction = 1;
    d.texture = color;
    if ([[queue commandBuffer] renderCommandEncoderWithDescriptor:pass]) return 43;
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:260
        width:width-1 height:height mipmapped:0];
    desc.storageMode = 2;
    desc.usage = 4;
    id small = [device newTextureWithDescriptor:desc];
    d.texture = small;
    if (!small || [[queue commandBuffer] renderCommandEncoderWithDescriptor:pass]) return 44;
    [small release];
    desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:260 width:width height:height mipmapped:0];
    desc.storageMode = 2;
    desc.usage = 4;
    id tex = [device newTextureWithDescriptor:desc];
    d.texture = s.texture = tex;
    enum { plane = pitch * height, bytes = 8 + plane * 5 };
    id out = [device newBufferWithLength:bytes options:0];
    uint8_t *raw = [out contents];
    if (!tex || !raw) return 45;
    Size size = {width, height, 1};
    for (int i = 0; i < 4; ++i) {
        id cmd = [queue commandBuffer];
        d.loadAction = i < 2 ? 2 : 1;
        s.loadAction = i % 2 ? 1 : 2;
        d.clearDepth = i ? 0.75 : 0.25;
        s.clearStencil = i ? 17 : 83;
        id render = [cmd renderCommandEncoderWithDescriptor:pass];
        if (!render) return 46;
        d.clearDepth = 0;
        s.clearStencil = 0;
        [render setViewport:(Viewport){1, 1, 2, 2, 0, 1}];
        [render setScissorRect:(Scissor){1, 1, 1, 1}];
        [render endEncoding];
        memset(raw, 0xa5, bytes);
        id copy = [cmd blitCommandEncoder];
        [copy copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0} sourceSize:size
            toBuffer:out destinationOffset:4 destinationBytesPerRow:pitch*4 destinationBytesPerImage:0 options:1];
        [copy copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0} sourceSize:size
            toBuffer:out destinationOffset:4+plane*4 destinationBytesPerRow:pitch destinationBytesPerImage:0 options:2];
        [copy copyFromTexture:color sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){1,1,0} sourceSize:(Size){1,1,1}
            toBuffer:out destinationOffset:bytes-4 destinationBytesPerRow:4 destinationBytesPerImage:0];
        [copy endEncoding];
        if (raw[4] != 0xa5) return 47;
        [cmd commit];
        if ([cmd status] != 4 || *(uint32_t *)raw != 0xa5a5a5a5 || *(uint32_t *)(raw+bytes-4) != 0xff00ffff) return 48;
        for (int p = 0; p < plane; ++p) {
            _Bool active = p % pitch < width;
            uint32_t depth = i ? 0x3f400000 : 0x3e800000;
            if (((uint32_t *)(raw+4))[p] != (active ? depth : 0xa5a5a5a5) ||
                raw[4+plane*4+p] != (active ? (i < 2 ? 83 : 17) : 0xa5)) return 49;
        }
    }
    const struct { UInt option, row, offset; } bad[] = {{3, 320, 0}, {1, 4, 0}, {2, pitch, bytes-1}, {0, 320, 0}};
    for (UInt i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        id cmd = [queue commandBuffer], copy = [cmd blitCommandEncoder];
        [copy fillBuffer:out range:(ByteRange){0, 4} value:0];
        [copy copyFromTexture:tex sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0} sourceSize:(Size){width,1,1}
            toBuffer:out destinationOffset:bad[i].offset destinationBytesPerRow:bad[i].row
            destinationBytesPerImage:0 options:bad[i].option];
        [copy endEncoding];
        [cmd commit];
        if ([cmd status] != 5 || raw[0] != 0xa5) return 50;
    }
    [out release];
    [tex release];
    return 0;
}

static id shader(id device, const char *path, id name) {
    int fd = open(path, 0);
    if (fd < 0) return 0;
    uint8_t bytes[16384];
    long n = read(fd, bytes, sizeof bytes);
    close(fd);
    if (n <= 0 || n >= (long)sizeof bytes) return 0;
    id data = dispatch_data_create(bytes, n, 0, 0);
    id library = [device newLibraryWithData:data error:0];
    [data release];
    id function = [library newFunctionWithName:name];
    if ([library newFunctionWithName:@"missing_entry"]) return 0;
    [library release];
    return function;
}

static int halfFloatTarget(id device, id queue) {
    // Exercise the compositor's private 494x494 offscreen target, including
    // the unaligned final row. Values outside [0,1] must survive the blit.
    enum { side = 494, pitch = 8 * side, bytes = pitch * side };
    MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
    hd.storageMode = 2;
    hd.size = bytes;
    id heap = [device newHeapWithDescriptor:hd];
    [(id)hd release];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:115
        width:side height:side mipmapped:0];
    td.storageMode = 2;
    td.usage = 5;
    id image = [heap newTextureWithDescriptor:td];
    [heap release];
    id out = [device newBufferWithLength:bytes options:0];
    if (!image || !out) return 113;
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    id v = shader(device, "/App/render_small.metallib", @"render_small");
    id f = shader(device, "/App/render_flat.metallib", @"render_flat");
    desc.vertexFunction = v;
    desc.fragmentFunction = f;
    [v release];
    [f release];
    ColorAttachment *format = [[desc colorAttachments] objectAtIndexedSubscript:0];
    format.pixelFormat = 115;
    id pipeline = [device newRenderPipelineStateWithDescriptor:desc error:0];
    [(id)desc release];
    if (!pipeline) return 114;
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    c.texture = image;
    c.loadAction = 2;
    c.storeAction = 1;
    id cmd = [queue commandBuffer];
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!enc) return 115;
    float pos[] = {-1, -1, 4, 4}, color[] = {1.5f, -0.25f, 0.125f, 0.5f};
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:pos length:sizeof pos atIndex:0];
    [enc setFragmentBytes:color length:sizeof color atIndex:0];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];
    id copy = [cmd blitCommandEncoder];
    [copy copyFromTexture:image sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0}
        sourceSize:(Size){side,side,1} toBuffer:out destinationOffset:0
        destinationBytesPerRow:pitch destinationBytesPerImage:bytes];
    [copy endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if ([cmd status] != 4) return 116;
    uint64_t *data = [out contents];
    for (unsigned i = 0; i < side * side; ++i)
        if (data[i] != 0x38003000b4003e00ULL) return 117;
    [out release];
    [image release];
    [pipeline release];
    return 0;
}

static int resolvePass(id device, id queue, UInt samples) {
    if (![device supportsTextureSampleCount:samples] || [device supportsTextureSampleCount:3]) return 121;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:81
        width:8 height:8 mipmapped:0];
    td.storageMode = 0;
    td.usage = 5;
    id image = [device newTextureWithDescriptor:td];
    td.textureType = 4;
    td.storageMode = 3;
    td.sampleCount = samples;
    td.usage = 4;
    id color = [device newTextureWithDescriptor:td];
    td.pixelFormat = 250;
    id depth = [device newTextureWithDescriptor:td];
    if (!image || !color || !depth || [color sampleCount] != samples) return 122;
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.rasterSampleCount = samples;
    desc.depthAttachmentPixelFormat = 250;
    ColorAttachment *format = [[desc colorAttachments] objectAtIndexedSubscript:0];
    format.pixelFormat = 81;
    id v = shader(device, "/App/render_small.metallib", @"render_small");
    id f = shader(device, "/App/render_flat.metallib", @"render_flat");
    desc.vertexFunction = v;
    desc.fragmentFunction = f;
    [v release];
    [f release];
    id pipeline = [device newRenderPipelineStateWithDescriptor:desc error:0];
    [(id)desc release];
    if (!pipeline) return 123;
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    c.texture = color;
    c.loadAction = c.storeAction = 2;
    c.clearColor = (Color){0,0,0,1};
    pass.depthAttachment.texture = depth;
    pass.depthAttachment.loadAction = 2;
    pass.depthAttachment.storeAction = 0;
    pass.depthAttachment.clearDepth = 1;
    id cmd = [queue commandBuffer];
    if ([cmd renderCommandEncoderWithDescriptor:pass]) return 124;
    c.resolveTexture = image;
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!enc) return 125;
    float pos[] = {-.375f, -1, 4, 4}, red[] = {.5f, 0, 0, 1};
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:pos length:sizeof pos atIndex:0];
    [enc setFragmentBytes:red length:sizeof red atIndex:0];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if ([cmd status] != 4) return 126;
    uint8_t pixels[64][4] = {0};
    [image getBytes:pixels bytesPerRow:32 fromRegion:(Region){0,0,0,8,8,1} mipmapLevel:0];
    for (int i = 0; i < 64; ++i) {
        int expected = i % 8 < 2 ? 0 : i % 8 == 2 ? 137 : 188;
        int delta = pixels[i][2] - expected;
        if (pixels[i][0] || pixels[i][1] || pixels[i][3] != 255 || delta < -2 || delta > 2) return 127;
    }
    [pipeline release];
    [depth release];
    [color release];
    [image release];
    return 0;
}

static int compute(id device, id queue) {
    id add = shader(device, "/App/compute_add.metallib", @"add_one");
    id write = shader(device, "/App/compute_texwrite.metallib", @"tex_write");
    id first = [device newComputePipelineStateWithFunction:add error:0];
    id second = [device newComputePipelineStateWithFunction:write error:0];
    [add release];
    [write release];
    if (!first || !second) return 101;
    id tmp = [device newBufferWithLength:20 options:0];
    id out = [device newBufferWithLength:16 options:0];
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70
        width:3 height:2 mipmapped:0];
    desc.usage = 3;
    desc.storageMode = 0;
    id image = [device newTextureWithDescriptor:desc];
    if (!tmp || !out || !image) return 102;
    id commands = [queue commandBuffer];
    id enc = [commands computeCommandEncoder];
    if (!enc) return 103;
    uint32_t input[] = {7, 8, 9, 10};
    [enc setComputePipelineState:first];
    [enc setBuffer:tmp offset:4 atIndex:0];
    [enc setBytes:input length:sizeof input atIndex:1];
    input[0] = 0;
    [enc dispatchThreads:(Size){4,1,1} threadsPerThreadgroup:(Size){4,1,1}];
    [enc setBuffer:out offset:0 atIndex:0];
    [enc setBuffer:tmp offset:4 atIndex:1];
    [enc dispatchThreadgroups:(Size){1,1,1} threadsPerThreadgroup:(Size){4,1,1}];
    [enc setComputePipelineState:second];
    [enc setTexture:image atIndex:0];
    [enc dispatchThreads:(Size){3,2,1} threadsPerThreadgroup:(Size){2,1,1}];
    [enc endEncoding];
    [second release];
    uint32_t *scratch = [tmp contents];
    scratch[0] = 42;
    [commands commit];
    [commands waitUntilCompleted];
    if ([commands status] != 4 || scratch[0] != 42) return 104;
    for (unsigned i = 0; i < 4; ++i)
        if (scratch[i+1] != 8+i || ((uint32_t *)[out contents])[i] != 9+i) return 105;
    uint32_t pixels[6] = {0};
    [image getBytes:pixels bytesPerRow:12 fromRegion:(Region){0,0,0,3,2,1} mipmapLevel:0];
    for (unsigned i = 0; i < 6; ++i)
        if (pixels[i] != (0xff800000u | (i/3 << 8) | i%3)) return 106;
    // An incomplete binding must fail without touching the destination.
    id bad = [queue commandBufferWithUnretainedReferences];
    id incomplete = [bad computeCommandEncoder];
    [incomplete setComputePipelineState:first];
    [incomplete setBuffer:out offset:0 atIndex:0];
    [incomplete dispatchThreads:(Size){4,1,1} threadsPerThreadgroup:(Size){4,1,1}];
    [incomplete endEncoding];
    [bad commit];
    if ([bad status] != 5 || ((uint32_t *)[out contents])[0] != 9) return 107;
    id suballocated = [queue commandBuffer];
    id next = [suballocated computeCommandEncoder];
    id shared = [device newBufferWithLength:32 options:0];
    [next setComputePipelineState:first];
    [next setBuffer:shared offset:16 atIndex:0];
    [next setBuffer:shared offset:0 atIndex:1];
    [next dispatchThreads:(Size){4,1,1} threadsPerThreadgroup:(Size){4,1,1}];
    [next endEncoding];
    uint32_t *data = [shared contents];
    if (!data) return 108;
    for (unsigned i = 0; i < 4; ++i) data[i] = 40+i;
    [suballocated commit];
    [suballocated waitUntilCompleted];
    if ([suballocated status] != 4) return 109;
    for (unsigned i = 0; i < 4; ++i)
        if (data[i] != 40+i || data[i+4] != 41+i) return 110;
    [shared release];
    desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70 width:2 height:2 mipmapped:1];
    desc.usage = 1;
    desc.storageMode = 0;
    id chain = [device newTextureWithDescriptor:desc];
    id view = [chain newTextureViewWithPixelFormat:70 textureType:2
        levels:(ByteRange){1,1} slices:(ByteRange){0,1}];
    if (!chain || [view parentTexture] != chain || [view parentRelativeLevel] != 1 ||
        [chain newTextureViewWithPixelFormat:70 textureType:2 levels:(ByteRange){2,1} slices:(ByteRange){0,1}])
        return 111;
    uint32_t pixel = 0xff554433, readback = 0;
    [chain replaceRegion:(Region){0,0,0,1,1,1} mipmapLevel:1 withBytes:&pixel bytesPerRow:4];
    [chain release];
    [view getBytes:&readback bytesPerRow:4 fromRegion:(Region){0,0,0,1,1,1} mipmapLevel:0];
    if (pixel != readback) return 112;
    [view release];
    [first release];
    [tmp release];
    [out release];
    [image release];
    return 0;
}

static int indexedDepth(id device, id queue, MTLRenderPipelineDescriptor *desc) {
    desc.depthAttachmentPixelFormat = desc.stencilAttachmentPixelFormat = 260;
    id pipeline = [device newRenderPipelineStateWithDescriptor:desc error:0];
    MTLDepthStencilDescriptor *d = [MTLDepthStencilDescriptor new];
    d.depthCompareFunction = 1; // less
    d.depthWriteEnabled = 1;
    MTLStencilDescriptor *face = [MTLStencilDescriptor new];
    face.stencilCompareFunction = 7;
    face.depthStencilPassOperation = 2; // replace
    d.frontFaceStencil = d.backFaceStencil = face;
    id state = [device newDepthStencilStateWithDescriptor:d];
    [(id)face release];
    [(id)d release];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
        width:width height:height mipmapped:0];
    td.storageMode = 0;
    td.usage = 4;
    id color = [device newTextureWithDescriptor:td];
    td.storageMode = 2;
    td.pixelFormat = 260;
    id ds = [device newTextureWithDescriptor:td];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    c.texture = color;
    pass.depthAttachment.texture = pass.stencilAttachment.texture = ds;
    c.storeAction = pass.depthAttachment.storeAction = pass.stencilAttachment.storeAction = 1;
    c.loadAction = pass.depthAttachment.loadAction = pass.stencilAttachment.loadAction = 2;
    c.clearColor = (Color){0,0,1,1};
    pass.depthAttachment.clearDepth = 1;
    pass.stencilAttachment.clearStencil = 9;
    id readback = [device newBufferWithLength:width*height*5 options:0];
    if (!state || !pipeline || !color || !ds || !readback) return 64;
    id cmd = [queue commandBuffer];
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setDepthStencilState:state];
    float shape[] = {-1,-1,4,4};
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    for (int i = 0; i < 2; ++i) {
        float tint[] = {!i,i,0,1};
        [enc setFragmentBytes:tint length:sizeof tint atIndex:0];
        [enc setViewport:(Viewport){0,0,width,height,i ? 0.75 : 0.25,1}];
        [enc setScissorRect:(Scissor){i ? 8 : 2,3,10,8}];
        [enc setStencilReferenceValue:20+i];
        id indices = [device newBufferWithLength:16 options:0];
        if (!indices) return 65;
        if (!i) {
            [enc drawIndexedPrimitives:3 indexCount:3 indexType:0 indexBuffer:indices indexBufferOffset:2];
            uint16_t *p = [indices contents];
            p[0] = p[1] = 0; p[2] = 1; p[3] = 2;
        } else {
            [enc drawIndexedPrimitives:3 indexCount:3 indexType:1 indexBuffer:indices indexBufferOffset:4
                          instanceCount:1 baseVertex:-1 baseInstance:2];
            uint32_t *p = [indices contents];
            p[0] = p[1] = 1; p[2] = 2; p[3] = 3;
        }
        [indices release];
    }
    [enc endEncoding];
    id copy = [cmd blitCommandEncoder];
    for (int i = 0; i < 2; ++i)
        [copy copyFromTexture:ds sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0} sourceSize:(Size){width,height,1}
            toBuffer:readback destinationOffset:i*width*height*4 destinationBytesPerRow:width*(i ? 1 : 4)
            destinationBytesPerImage:0 options:1+i];
    [copy endEncoding];
    [cmd commit];
    if ([cmd status] != 4) return 66;
    uint32_t pixels[height][width];
    [color getBytes:pixels bytesPerRow:width*4 fromRegion:(Region){0,0,0,width,height,1} mipmapLevel:0];
    float *depth = [readback contents];
    uint8_t *stencil = (uint8_t *)(depth + width*height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        int active = y >= 3 && y < 11 && x >= 2 && x < 18;
        int near = active && x < 12;
        if (pixels[y][x] != (near ? 0xffff0000u : active ? 0xff00ff00u : 0xff0000ffu)) return 67;
        if (depth[y*width+x] != (near ? 0.25f : active ? 0.75f : 1.0f)) return 68;
        if (stencil[y*width+x] != (near ? 20 : active ? 21 : 9)) return 69;
    }
    [readback release];
    [color release];
    [ds release];
    [state release];
    [pipeline release];
    return 0;
}

static int mipSampling(id device, id queue, id pipeline, MTLRenderPassDescriptor *pass, id target) {
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
        width:2 height:2 mipmapped:1];
    td.storageMode = 2;
    td.usage = 1;
    id image = [device newTextureWithDescriptor:td];
    uint32_t base[] = {0xff223344, 0xff223344, 0xff223344, 0xff223344};
    uint32_t mip = 0xffabcdef;
    [image replaceRegion:(Region){0,0,0,2,2,1} mipmapLevel:0 withBytes:base bytesPerRow:8];
    [image replaceRegion:(Region){0,0,0,1,1,1} mipmapLevel:1 withBytes:&mip bytesPerRow:4];
    for (int i = 0; i < 4; ++i) {
        if (i == 3) {
            // Level zero occupies an entire transport message. Clamp-to-edge
            // at (1.25, 0.5) must fetch from the following chunk.
            [image release];
            td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:2048 height:2048 mipmapped:1];
            td.mipmapLevelCount = 2;
            td.storageMode = 2;
            td.usage = 1;
            image = [device newTextureWithDescriptor:td];
            mip = 0xff194894;
            uint32_t patch[] = {mip, mip};
            [image replaceRegion:(Region){1023,511,0,1,2,1} mipmapLevel:1 withBytes:patch bytesPerRow:4];
        }
        MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
        sd.mipFilter = 1;
        sd.lodMinClamp = sd.lodMaxClamp = i ? 1 : 0;
        id sampler = [device newSamplerStateWithDescriptor:sd];
        [(id)sd release];
        if (!image || !sampler) return 71;
        id cmd = [queue commandBuffer];
        id enc = [cmd renderCommandEncoderWithDescriptor:pass];
        [enc setRenderPipelineState:pipeline];
        float shape[] = {-1, -1, 4, 4};
        [enc setVertexBytes:shape length:sizeof shape atIndex:0];
        [enc setFragmentTexture:image atIndex:0];
        [enc setFragmentSamplerState:sampler atIndex:0];
        [sampler release];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
        [enc endEncoding];
        if (i == 2) {
            mip = 0xff576891;
            [image replaceRegion:(Region){0,0,0,1,1,1} mipmapLevel:1 withBytes:&mip bytesPerRow:4];
        }
        [cmd commit];
        if ([cmd status] != 4 || !matches(target, i ? mip : base[0])) return 72 + i;
    }
    [image release];
    return 0;
}

static int compileShaders(id device, id *result) {
        id failure = 0;
        if ([device newLibraryWithSource:@"fragment @" options:0 error:&failure] || !failure) return 59;
        failure = 0;
        if ([device newLibraryWithSource:@"fragment float valid(){return 1.0f;}\0invalid"
                                 options:0 error:&failure] || !failure) return 62;
        MTLCompileOptions *options = [MTLCompileOptions new];
        options.preprocessorMacros = [NSDictionary dictionaryWithObject:@"float4" forKey:@"Pixel"];
        id library = [device newLibraryWithSource:
            @"#include <metal_stdlib>\nusing namespace metal;\n"
             "struct Out { float4 p [[position]]; };\n"
             "vertex Out triangle(uint32_t i [[vertex_id]], constant float4 &d [[buffer(0)]]) {"
             "  float2 uv = float2(i == 1, i == 2); Out o; o.p = float4(d.xy + uv*d.zw,0,1); return o; }\n"
             "struct In {float2 xy [[attribute(3)]];};\n"
             "vertex Out fetch(In v [[stage_in]]) { Out o; o.p = float4(v.xy,0,1); return o; }\n"
             "fragment Pixel readColor(constant float4 &c [[buffer(27)]]) {"
             "float4 v=select(float4(0),float4(1),c>float4(0.5));"
             "v.w=select(0.0f,1.0f,c.w>0.5f); return v;}\n"
             "constant bool swapRG [[function_constant(12)]];\n"
             "fragment Pixel tint(constant float4 &c [[buffer(0)]]) {"
             " if (rint(c.w) == 0.0f) discard_fragment();"
             " float4 v = fma(swapRG ? c.yxzw : c, float4(3), float4(-1));"
             " return clamp(v, float4(0), float4(sqrt(abs(dot(c.xy,c.xy))) * exp2(c.z))); }\n"
             "fragment Pixel mathOps(constant float4 &c [[buffer(0)]]) {"
             " return float4(log2(c.xy), rsqrt(c.z), float(rsqrt(half(c.w)))) + fract(sin(c)); }\n"
             "#include <metal_texture>\n"
             "fragment float4 sampleFloat(texture2d<float> tex [[texture(0)]], sampler s [[sampler(0)]])"
             " { return tex.sample(s, float2(1.25f, 0.5f)); }\n"
             "fragment float4 combine(texture2d<float> a [[texture(0)]], sampler s [[sampler(0)]],"
             " texture2d<float> b [[texture(3)]], sampler t [[sampler(3)]]) {"
             " float2 uv=float2(1.25f,0.5f); float4 v=a.sample(s,uv);"
             " return float4(v.r,v.g,b.sample(t,uv).b,v.a); }\n"
             "fragment float4 sparseSample(texture2d<float> a [[texture(0)]], sampler s [[sampler(0)]],"
             " texture2d<float> b [[texture(11)]]) {"
             " float2 uv=float2(0.5f); float4 v=a.sample(s,uv);"
             " return float4(v.r,v.g,b.sample(s,uv).b,v.a); }\n"
             "fragment half4 sampleHalf(texture2d<half> tex [[texture(0)]], sampler s [[sampler(0)]])"
             " { return tex.sample(s, float2(0.25f)); }\n\0"
            options:options error:0];
        [(id)options release];
        if (!library) return 60;
        id fp32 = [library newFunctionWithName:@"sampleFloat"];
        id fp16 = [library newFunctionWithName:@"sampleHalf"];
        if ([fp32 functionType] != 2 || [fp16 functionType] != 2) return 61;
        [fp32 release];
        [fp16 release];
        *result = library;
        return 0;
}

static int draw(id device, id queue, int variant, id library) {
    id v, f;
    if (variant) {
        v = [library newFunctionWithName:variant == 4 ? @"fetch" : @"triangle"];
        MTLFunctionConstantValues *constants = [MTLFunctionConstantValues new];
        _Bool swap = variant == 2;
        [constants setConstantValue:&swap type:53 atIndex:12];
        f = variant == 6 ? [library newFunctionWithName:@"combine"] :
            variant == 4 ? [library newFunctionWithName:@"readColor"] : (variant == 3 || variant == 5) ? [library newFunctionWithName:@"sampleFloat"] :
            [library newFunctionWithName:@"tint" constantValues:constants error:0];
        [constants reset];
        [(id)constants release];
    } else {
        v = shader(device, "/App/render_small.metallib", @"render_small");
        f = shader(device, "/App/render_flat.metallib", @"render_flat");
    }
    if ([v functionType] != 1 || [f functionType] != 2) return 51;
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = v;
    desc.fragmentFunction = f;
    [v release];
    [f release];
    ColorAttachment *format = [[desc colorAttachments] objectAtIndexedSubscript:0];
    format.pixelFormat = 10;
    id error = 0;
    if ([device newRenderPipelineStateWithDescriptor:desc error:&error] || !error) return 52;
    UInt pixelFormat = variant == 4 ? 70 : 80;
    format.pixelFormat = pixelFormat;
    ColorAttachment *attribute = [[[desc vertexDescriptor] attributes] objectAtIndexedSubscript:30];
    attribute.format = 31; // MTLVertexFormatFloat4
    if (!attribute || [device newRenderPipelineStateWithDescriptor:desc error:0]) return 58;
    attribute.format = 0;
    if (variant == 4) {
        attribute = [[[desc vertexDescriptor] attributes] objectAtIndexedSubscript:3];
        attribute.format = 29;
        attribute.bufferIndex = 2;
        attribute.offset = 4;
        ColorAttachment *layout = [[[desc vertexDescriptor] layouts] objectAtIndexedSubscript:2];
        layout.stride = 12;
        format.blendingEnabled = 1;
        format.destinationRGBBlendFactor = 1;
        format.writeMask = 12; // red and green, preserve blue and alpha
    }
    id pipeline = [device newRenderPipelineStateWithDescriptor:desc error:0];
    if (variant == 1) {
        int result = indexedDepth(device, queue, desc);
        if (result) return result;
    }
    [(id)desc release];
    if (!pipeline) return 53;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat
        width:width height:height mipmapped:0];
    td.usage = variant == 3 ? 5 : 4;
    td.storageMode = 0;
    id texture = [device newTextureWithDescriptor:td];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    c.texture = texture;
    c.loadAction = 2;
    c.storeAction = 1;
    c.clearColor = (Color){0, 0, 1, 1};
    if (variant == 3) {
        int result = mipSampling(device, queue, pipeline, pass, texture);
        if (result) return result;
        // Reading the active target must reject the entire pass, even its clear.
        id conflict = [queue commandBuffer];
        id read = [conflict renderCommandEncoderWithDescriptor:pass];
        MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
        id sampler = [device newSamplerStateWithDescriptor:sd];
        [(id)sd release];
        if (!sampler || !read) return 75;
        [read setRenderPipelineState:pipeline];
        float shape[] = {-1, -1, 4, 4};
        [read setVertexBytes:shape length:sizeof shape atIndex:0];
        [read setFragmentTexture:texture atIndex:0];
        [read setFragmentSamplerState:sampler atIndex:0];
        [sampler release];
        [read drawPrimitives:3 vertexStart:0 vertexCount:3];
        [read endEncoding];
        [conflict commit];
        if ([conflict status] != 5 || !matches(texture, 0xff194894)) return 76;
    }
    id cmd = [queue commandBuffer];
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!enc) return 54;
    [enc setRenderPipelineState:pipeline];
    [pipeline release];
    float shape[] = {-1, -1, 4, 4}, color[] = {1, 0, 0, 1};
    id colors = 0;
    if (variant == 4) {
        float vertices[] = {0,0,0,0, 0,-1,-1, 0,3,-1, 0,-1,3};
        id positions = [device newBufferWithBytes:vertices length:sizeof vertices options:0];
        [enc setVertexBuffer:positions offset:16 atIndex:2];
        [positions release];
        colors = [device newBufferWithLength:8192 options:0];
        [enc setFragmentBuffers:(id[]){0,colors} offsets:(UInt[]){0,16} withRange:(ByteRange){26,2}];
    } else [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    id image = 0, clamp = 0;
    if (variant == 3 || variant == 5 || variant == 6) {
        MTLTextureDescriptor *src = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:(variant == 5 ? 1 : 80)
            width:2 height:1 mipmapped:0];
        src.storageMode = 2;
        src.usage = 1;
        image = [device newTextureWithDescriptor:src];
        MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
        sd.sAddressMode = 2;
        id repeat = [device newSamplerStateWithDescriptor:sd];
        sd.sAddressMode = 0;
        clamp = [device newSamplerStateWithDescriptor:sd];
        [(id)sd release];
        if (!image || !repeat || !clamp) return 63;
        [enc setFragmentTexture:image atIndex:0];
        [enc setFragmentSamplerState:repeat atIndex:0];
        if (variant == 3) {
            // The same binding in an inactive slot has no read hazard.
            [enc setFragmentTexture:texture atIndex:1];
            [enc setFragmentSamplerState:repeat atIndex:1];
        }
        if (variant == 6) {
            id blue = [device newTextureWithDescriptor:src];
            uint32_t pair[] = {0xff000000, 0xff00007f};
            [blue replaceRegion:(Region){0,0,0,2,1,1} mipmapLevel:0 withBytes:pair bytesPerRow:8];
            [enc setFragmentTexture:blue atIndex:3];
            [enc setFragmentSamplerState:clamp atIndex:3];
            [blue release];
        }
        [repeat release];
    } else if (variant != 4) [enc setFragmentBytes:color length:sizeof color atIndex:0];
    [enc setScissorRect:(Scissor){2, 3, 9, 8}];
    // Force a 128-record batch followed by one draw. Both scissor regions
    // must survive the boundary and the second draw must see its new offset.
    for (int i = 0; i < (variant == 4 ? 128 : 1); ++i) {
        // Change a sparse, unused slot across adjacent draws. The payload
        // must shrink when unbound and restore the original binding layout.
        if (variant == 4 && i == 32) [enc setFragmentBuffer:colors offset:0 atIndex:30];
        if (variant == 4 && i == 64) [enc setFragmentBytes:color length:sizeof color atIndex:30];
        if (variant == 4 && i == 96) [enc setFragmentBuffer:0 offset:0 atIndex:30];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    }
    color[0] = 0;
    color[1] = 1;
    if (variant == 3 || variant == 5 || variant == 6) {
        [enc setFragmentSamplerState:clamp atIndex:0];
        [clamp release];
    } else if (variant != 4) [enc setFragmentBytes:color length:sizeof color atIndex:0];
    if (variant == 4) [enc setFragmentBufferOffset:32 atIndex:27];
    [enc setScissorRect:(Scissor){8, 7, 6, 5}];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    if (variant == 3 || variant == 5 || variant == 6) {
        [enc setFragmentTexture:0 atIndex:3];
        [enc setFragmentSamplerState:0 atIndex:3];
        [enc setFragmentTexture:0 atIndex:0];
        [enc setFragmentSamplerState:0 atIndex:0];
        uint32_t texels[] = {0xffff0000, 0xff00ff00};
        if (variant == 5) texels[0] = 0x0000cf42;
        [image replaceRegion:(Region){0,0,0,2,1,1} mipmapLevel:0 withBytes:texels bytesPerRow:8];
        uint32_t hidden[2] = {1,2};
        [image getBytes:hidden bytesPerRow:8 fromRegion:(Region){0,0,0,2,1,1} mipmapLevel:0];
        if (hidden[0] != 1 || hidden[1] != 2) return 70;
        memset(texels, 0, sizeof texels);
        [image release];
    } else if (variant == 4) {
        [enc setFragmentBuffer:0 offset:0 atIndex:27];
        float *data = [colors contents];
        data[4] = data[9] = 1;
        [colors release];
    } else if (variant) {
        color[3] = 0.5f; // ties to even, so all fragments must be discarded
        [enc setFragmentBytes:color length:sizeof color atIndex:0];
        [enc setScissorRect:(Scissor){0, 0, width, height}];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    }
    memset(shape, 0, sizeof shape);
    memset(color, 0, sizeof color);
    [enc endEncoding];
    if (!matches(texture, variant == 3 ? 0xff194894 : 0)) return 55;
    [cmd commit];
    if ([cmd status] != 4) return 56;
    uint32_t out[height][width];
    [texture getBytes:out bytesPerRow:sizeof out[0] fromRegion:(Region){0,0,0,width,height,1} mipmapLevel:0];
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        uint32_t expected = x >= 8 && x < 14 && y >= 7 && y < 12 ? 0xff00ff00 :
                            x >= 2 && x < 11 && y >= 3 && y < 11 ? 0xffff0000 : 0xff0000ff;
        if (variant == 2 && expected != 0xff0000ff) expected ^= 0x00ffff00;
        if (variant == 4) {
            expected = 0xffff0000; // RGBA8 blue clear preserved by the write mask
            if (x >= 2 && x < 11 && y >= 3 && y < 11) expected |= 0x0000ff;
            if (x >= 8 && x < 14 && y >= 7 && y < 12) expected |= 0x00ff00;
        }
        if (variant == 5 && expected != 0xff0000ff)
            expected = expected == 0xff00ff00 ? 0xcf000000 : 0x42000000;
        if (variant == 6 && expected != 0xff0000ff) expected |= 0x7f;
        if (out[y][x] != expected) return 57;
    }
    [texture release];
    return 0;
}

// Keep the sampler and texture 0 live throughout. The middle draw must still
// run, with a zero blue channel from the backend's null texture descriptor.
static int sparseSamples(id device, id queue, id library) {
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    id vertex = [library newFunctionWithName:@"triangle"];
    id fragment = [library newFunctionWithName:@"sparseSample"];
    pd.vertexFunction = vertex;
    pd.fragmentFunction = fragment;
    ColorAttachment *format = [[pd colorAttachments] objectAtIndexedSubscript:0];
    format.pixelFormat = 80;
    id pipeline = [device newRenderPipelineStateWithDescriptor:pd error:0];
    [vertex release];
    [fragment release];
    [(id)pd release];
    MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
    id sampler = [device newSamplerStateWithDescriptor:sd];
    [(id)sd release];
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
        width:1 height:1 mipmapped:0];
    td.storageMode = 0;
    td.usage = 1;
    id sources[3];
    uint32_t colors[] = {0xffff0000, 0xff0000ff, 0xff00007f};
    for (int i = 0; i < 3; ++i) {
        sources[i] = [device newTextureWithDescriptor:td];
        if (!sources[i]) return 130;
        [sources[i] replaceRegion:(Region){0,0,0,1,1,1} mipmapLevel:0 withBytes:&colors[i] bytesPerRow:4];
    }
    td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:3 height:1 mipmapped:0];
    td.storageMode = 0;
    td.usage = 4;
    id target = [device newTextureWithDescriptor:td];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *color = [[pass colorAttachments] objectAtIndexedSubscript:0];
    color.texture = target;
    color.loadAction = 2;
    color.storeAction = 1;
    color.clearColor = (Color){0,1,0,1};
    id cmd = [queue commandBuffer];
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (!pipeline || !sampler || !target || !enc) return 131;
    [enc setRenderPipelineState:pipeline];
    float shape[] = {-1,-1,4,4};
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentTexture:sources[0] atIndex:0];
    [enc setFragmentSamplerState:sampler atIndex:0];
    id sequence[] = {sources[1], 0, sources[2]};
    for (UInt i = 0; i < 3; ++i) {
        [enc setScissorRect:(Scissor){i,0,1,1}];
        [enc setFragmentTexture:sequence[i] atIndex:11];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    }
    [enc endEncoding];
    [cmd commit];
    if ([cmd status] != 4) return 132;
    uint32_t pixels[3] = {};
    [target getBytes:pixels bytesPerRow:sizeof pixels fromRegion:(Region){0,0,0,3,1,1} mipmapLevel:0];
    [target release];
    for (int i = 0; i < 3; ++i) [sources[i] release];
    [sampler release];
    [pipeline release];
    if (pixels[0] != 0xffff00ff || pixels[1] != 0xffff0000 || pixels[2] != 0xffff007f) return 133;
    const char result[] = "Sparse texture bind, nil and rebind passed\n";
    write(1, result, sizeof result - 1);
    return 0;
}

static int residentColor(id device, id queue, id library) {
    id v = [library newFunctionWithName:@"triangle"];
    id fSample = [library newFunctionWithName:@"sampleFloat"];
    if (!v || !fSample) return 80;
    const UInt formats[] = {80, 70}; // BGRA8, RGBA8
    for (int fi = 0; fi < 2; ++fi) {
        UInt fmt = formats[fi];
        MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
        pd.vertexFunction = v;
        pd.fragmentFunction = fSample;
        ColorAttachment *ca = [[pd colorAttachments] objectAtIndexedSubscript:0];
        ca.pixelFormat = fmt;
        id pSample = [device newRenderPipelineStateWithDescriptor:pd error:0];
        [(id)pd release];
        if (!pSample) return 81;

        MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt
            width:4 height:4 mipmapped:0];
        td.storageMode = 2; // private offscreen target
        td.usage = 5;       // renderTarget | shaderRead
        id offscreen = [device newTextureWithDescriptor:td];
        td.storageMode = 0; // shared destination for readback
        id dst = [device newTextureWithDescriptor:td];
        MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
        sd.sAddressMode = 0;
        id sampler = [device newSamplerStateWithDescriptor:sd];
        [(id)sd release];
        if (!offscreen || !dst || !sampler) return 82;

        // 1. Clear-only pass on RGBA8 / BGRA8 resident target (with depth/stencil
        // on the first iteration) verifies logical RGBA order and null-draw handling.
        td.pixelFormat = 260;
        td.storageMode = 2;
        id ds = fi == 0 ? [device newTextureWithDescriptor:td] : 0;
        td.pixelFormat = fmt;
        td.storageMode = 0;
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
        c.texture = offscreen;
        c.loadAction = 2;
        c.storeAction = 1;
        c.clearColor = (Color){1, 0, 0, 1}; // red
        if (ds) {
            pass.depthAttachment.texture = pass.stencilAttachment.texture = ds;
            pass.depthAttachment.loadAction = pass.stencilAttachment.loadAction = 2;
            pass.depthAttachment.storeAction = pass.stencilAttachment.storeAction = 1;
            pass.depthAttachment.clearDepth = 0.5;
            pass.stencilAttachment.clearStencil = 7;
        }
        id cmd = [queue commandBuffer];
        id enc = [cmd renderCommandEncoderWithDescriptor:pass];
        [enc endEncoding];
        pass.depthAttachment.texture = pass.stencilAttachment.texture = 0;
        [ds release];
        // 2. Sample offscreen directly in a second pass with NO CPU readback.
        c.texture = dst;
        c.clearColor = (Color){0, 0, 1, 1};
        enc = [cmd renderCommandEncoderWithDescriptor:pass];
        [enc setRenderPipelineState:pSample];
        float shape[] = {-1, -1, 4, 4};
        [enc setVertexBytes:shape length:sizeof shape atIndex:0];
        [enc setFragmentTexture:offscreen atIndex:0];
        [enc setFragmentSamplerState:sampler atIndex:0];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
        [enc endEncoding];
        [cmd commit];
        if ([cmd status] != 4) return 83;
        uint32_t expectedRed = fmt == 80 ? 0xffff0000u : 0xff0000ffu;
        uint32_t out[16];
        [dst getBytes:out bytesPerRow:16 fromRegion:(Region){0,0,0,4,4,1} mipmapLevel:0];
        for (int i = 0; i < 16; ++i) if (out[i] != expectedRed) return 84;

        // A load on a fresh target preserves transparent zero outside the
        // scissor. A second load must preserve the first rendered column.
        id fresh = [device newTextureWithDescriptor:td];
        if (!fresh) return 101;
        c.texture = fresh;
        c.loadAction = 1;
        for (UInt column = 0; column < 2; ++column) {
            cmd = [queue commandBuffer];
            enc = [cmd renderCommandEncoderWithDescriptor:pass];
            [enc setRenderPipelineState:pSample];
            [enc setVertexBytes:shape length:sizeof shape atIndex:0];
            [enc setFragmentTexture:offscreen atIndex:0];
            [enc setFragmentSamplerState:sampler atIndex:0];
            [enc setScissorRect:(Scissor){column, 0, 1, 4}];
            [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
            [enc endEncoding];
            [cmd commit];
            if ([cmd status] != 4) return 102;
        }
        [fresh getBytes:out bytesPerRow:16 fromRegion:(Region){0,0,0,4,4,1} mipmapLevel:0];
        for (int i = 0; i < 16; ++i)
            if (out[i] != (i % 4 < 2 ? expectedRed : 0)) return 103;
        [fresh release];

        // 3. Feedback hazard on resident target must still be rejected.
        id bad = [queue commandBuffer];
        c.texture = offscreen;
        c.loadAction = 1;
        enc = [bad renderCommandEncoderWithDescriptor:pass];
        [enc setRenderPipelineState:pSample];
        [enc setVertexBytes:shape length:sizeof shape atIndex:0];
        [enc setFragmentTexture:offscreen atIndex:0];
        [enc setFragmentSamplerState:sampler atIndex:0];
        [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
        [enc endEncoding];
        [bad commit];
        if ([bad status] != 5) return 85;

        // 4. Partial replaceRegion on a dirty rendered target preserves untouched pixels.
        td.storageMode = 0;
        id sharedOff = [device newTextureWithDescriptor:td];
        c.texture = sharedOff;
        c.loadAction = 2;
        c.clearColor = (Color){1, 0, 0, 1};
        cmd = [queue commandBuffer];
        enc = [cmd renderCommandEncoderWithDescriptor:pass];
        [enc endEncoding];
        [cmd commit];
        if ([cmd status] != 4) return 86;
        uint32_t green = fmt == 80 ? 0xff00ff00u : 0xff00ff00u;
        // Overwrite only left half (x=0..1); right half (x=2..3) must remain red.
        uint32_t patch[8];
        for (int i = 0; i < 8; ++i) patch[i] = green;
        [sharedOff replaceRegion:(Region){0,0,0,2,4,1} mipmapLevel:0 withBytes:patch bytesPerRow:8];
        [sharedOff getBytes:out bytesPerRow:16 fromRegion:(Region){0,0,0,4,4,1} mipmapLevel:0];
        for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x)
            if (out[y*4+x] != (x < 2 ? green : expectedRed)) return 87;

        // 5. Blit readback from a GPU-resident rendered target matches rendered pixels.
        id buf = [device newBufferWithLength:64 options:0];
        cmd = [queue commandBuffer];
        id blit = [cmd blitCommandEncoder];
        [blit copyFromTexture:offscreen sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0}
                   sourceSize:(Size){4,4,1} toBuffer:buf destinationOffset:0
       destinationBytesPerRow:16 destinationBytesPerImage:0];
        [blit endEncoding];
        [cmd commit];
        if ([cmd status] != 4) return 88;
        uint32_t *bp = [buf contents];
        for (int i = 0; i < 16; ++i) if (bp[i] != expectedRed) return 89;

        [buf release];
        [sharedOff release];
        [sampler release];
        [dst release];
        [offscreen release];
        [pSample release];
    }
    [v release];
    [fSample release];
    return 0;
}

static int stageReuse(id device, id queue, id library) {
    id v = [library newFunctionWithName:@"triangle"];
    id f = [library newFunctionWithName:@"readColor"];
    if (!v || !f) return 90;
    MTLRenderPipelineDescriptor *pd = [MTLRenderPipelineDescriptor new];
    pd.vertexFunction = v;
    pd.fragmentFunction = f;
    ColorAttachment *ca = [[pd colorAttachments] objectAtIndexedSubscript:0];
    ca.pixelFormat = 70; // RGBA8
    id pipeline = [device newRenderPipelineStateWithDescriptor:pd error:0];
    [(id)pd release];
    [v release];
    [f release];
    if (!pipeline) return 91;

    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:70
        width:4 height:4 mipmapped:0];
    td.storageMode = 0;
    td.usage = 4; // renderTarget
    id texA = [device newTextureWithDescriptor:td];
    id texB = [device newTextureWithDescriptor:td];
    id texC = [device newTextureWithDescriptor:td];
    id texD = [device newTextureWithDescriptor:td];
    id buf = [device newBufferWithLength:16384 options:0];
    if (!texA || !texB || !texC || !texD || !buf) return 92;

    float *data = [buf contents];
    memset(data, 0, 16384);
    // Offset 0: magenta {1, 0, 1, 1} -> 0xffff00ff
    data[0] = 1; data[2] = 1; data[3] = 1;
    // Offset 4096 (1024 floats): green {0, 1, 0, 1} -> 0xff00ff00
    data[1024 + 1] = 1; data[1024 + 3] = 1;

    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    ColorAttachment *c = [[pass colorAttachments] objectAtIndexedSubscript:0];
    c.loadAction = 2;
    c.storeAction = 1;
    c.clearColor = (Color){0, 0, 0, 1};
    float shape[] = {-1, -1, 4, 4};

    // Commit 1: pass A uses offset 0, pass B reuses same upload at offset 4096,
    // blit zeroes R at offset 0 (turning magenta into blue), pass C must see blue.
    id cmd = [queue commandBuffer];
    c.texture = texA;
    id enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentBuffer:buf offset:0 atIndex:27];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];

    c.texture = texB;
    enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentBuffer:buf offset:4096 atIndex:27];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];

    id blit = [cmd blitCommandEncoder];
    [blit fillBuffer:buf range:(ByteRange){0, 4} value:0];
    [blit endEncoding];

    c.texture = texC;
    enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentBuffer:buf offset:0 atIndex:27];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];

    [cmd commit];
    if ([cmd status] != 4) return 93;

    // Commit 2: CPU mutates offset 0 to yellow {1, 1, 0, 1} -> 0xff00ffff;
    // in-place stage buffer update must deliver the new color.
    data[0] = 1; data[1] = 1; data[2] = 0; data[3] = 1;
    // Update the suffix first, then extend it back to zero in the same commit.
    data[1024 + 2] = 1;
    id texE = [device newTextureWithDescriptor:td];
    if (!texE) return 104;
    cmd = [queue commandBuffer];
    c.texture = texE;
    enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentBuffer:buf offset:4096 atIndex:27];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];

    c.texture = texD;
    enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:pipeline];
    [enc setVertexBytes:shape length:sizeof shape atIndex:0];
    [enc setFragmentBuffer:buf offset:0 atIndex:27];
    [enc drawPrimitives:3 vertexStart:0 vertexCount:3];
    [enc endEncoding];
    [cmd commit];
    if ([cmd status] != 4) return 94;

    id targets[] = {texA, texB, texC, texD};
    const uint32_t expected[] = {0xffff00ffu, 0xff00ff00u, 0xffff0000u, 0xff00ffffu};
    for (int i = 0; i < 4; ++i) {
        uint32_t out[16] = {0};
        [targets[i] getBytes:out bytesPerRow:16 fromRegion:(Region){0,0,0,4,4,1} mipmapLevel:0];
        for (int p = 0; p < 16; ++p)
            if (out[p] != expected[i]) return 95 + i;
    }

    uint32_t suffix[16] = {0};
    [texE getBytes:suffix bytesPerRow:16 fromRegion:(Region){0,0,0,4,4,1} mipmapLevel:0];
    for (int p = 0; p < 16; ++p)
        if (suffix[p] != 0xffffff00u) return 105;
    [texE release];
    [buf release];
    [texD release];
    [texC release];
    [texB release];
    [texA release];
    [pipeline release];
    return 0;
}

extern const char *getenv(const char *);
extern uint64_t mach_absolute_time(void);
extern int mach_timebase_info(uint32_t *);
extern int snprintf(char *, UInt, const char *, ...);

// Time complete translated Metal frames, excluding launch and pipeline warmup.
static int measureDrawable(id device) {
    id queue = [device newCommandQueueWithMaxCommandBufferCount:3];
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.device = device;
    layer.pixelFormat = 80;
    layer.framebufferOnly = 1;
    layer.drawableSize = (LayerSize){390, 844};
    uint32_t scale[2];
    if (!queue || mach_timebase_info(scale) || !scale[1]) return 30;
    enum { warmup = 20, frames = 600 };
    uint64_t start = 0;
    for (unsigned i = 0; i < warmup + frames; ++i) {
        if (i == warmup) {
            if (write(2, "Metal start\n", 12) != 12) return 33;
            start = mach_absolute_time();
        }
        @autoreleasepool {
            id drawable = [layer nextDrawable];
            MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
            ColorAttachment *attachment = [[pass colorAttachments] objectAtIndexedSubscript:0];
            attachment.texture = [drawable texture];
            attachment.loadAction = 2;
            attachment.storeAction = 1;
            attachment.clearColor = (Color){(i % 256) / 255., .25, .5, 1};
            id commands = [queue commandBuffer];
            id encoder = [commands renderCommandEncoderWithDescriptor:pass];
            if (!drawable || !encoder) return 31;
            [encoder endEncoding];
            [commands presentDrawable:drawable];
            [commands commit];
            [commands waitUntilCompleted];
            if ([commands status] != 4) return 32;
        }
    }
    uint64_t ns = (mach_absolute_time() - start) * scale[0] / scale[1];
    char line[128];
    int n = snprintf(line, sizeof line, "Metal frames=%u elapsed_ns=%llu\n", frames, (unsigned long long)ns);
    if (n <= 0 || (UInt)n >= sizeof line || write(2, line, n) != n) return 33;
    [queue release];
    return 0;
}

int main(void) {
    @autoreleasepool {
        id device = MTLCreateSystemDefaultDevice();
        if (!device || ![device registryID]) return 1;
        if (getenv("IUWP_BENCH_DRAWABLE")) return measureDrawable(device);
        if (getenv("IUWP_TEST_OFFSCREEN")) {
            id queue = [device newCommandQueue];
            int status = compute(device, queue);
            if (!status) status = resolvePass(device, queue, 2);
            if (!status) status = resolvePass(device, queue, 4);
            return status ? status : halfFloatTarget(device, queue);
        }
        int error = buffers(device);
        if (error) return error;
        id queue = [device newCommandQueueWithMaxCommandBufferCount:8];
        error = transfers(device, queue);
        if (error) return error;
        error = scheduling(queue);
        if (error) return error;
        if ([queue commandBufferWithDescriptor:0]) return 9;
        id unretained = [queue commandBufferWithUnretainedReferences];
        if (!unretained || [unretained retainedReferences]) return 16;
        [unretained commit];
        if ([unretained status] != 4) return 15;
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
            width:width height:height mipmapped:0];
        desc.storageMode = 0;
        desc.usage = 5;
        id texture = [device newTextureWithDescriptor:desc];
        if (!texture || !queue || [texture heap] || [texture heapOffset]) return 2;
        if ([texture isFramebufferOnly] || ![texture allowGPUOptimizedContents] ||
            [texture isSparse] || [texture parentTexture] || [texture resourceOptions]) return 2;
        id other = [device newTextureWithDescriptor:desc];
        uint32_t pixels[] = {0, 1, 2, 0, 3, 4};
        id source = [device newBufferWithBytes:pixels length:sizeof pixels options:0];
        MTLCommandBufferDescriptor *cd = [MTLCommandBufferDescriptor new];
        cd.retainedReferences = 1;
        cd.errorOptions = 1;
        id commands = [queue commandBufferWithDescriptor:cd];
        cd.retainedReferences = 0;
        cd.errorOptions = 0;
        [(id)cd release];
        if (![commands retainedReferences] || [commands errorOptions] != 1) return 17;
        observe(commands, 1, 4);
        observe(commands, 2, 4);
        id blit = [commands blitCommandEncoder];
        if (!blit || [commands blitCommandEncoder]) return 18;
        [blit fillBuffer:source range:(ByteRange){4, 4} value:0xaa];
        [blit copyFromBuffer:source sourceOffset:4 sourceBytesPerRow:12 sourceBytesPerImage:0
                  sourceSize:(Size){2, 2, 1} toTexture:other destinationSlice:0 destinationLevel:0
           destinationOrigin:(Origin){3, 4, 0} options:0];
        [blit endEncoding];
        blit = [commands blitCommandEncoder];
        [blit copyFromTexture:other sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){3, 4, 0}
                   sourceSize:(Size){2, 2, 1} toTexture:texture destinationSlice:0 destinationLevel:0
            destinationOrigin:(Origin){1, 1, 0}];
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){1, 1, 0}
                   sourceSize:(Size){2, 2, 1} toTexture:texture destinationSlice:0 destinationLevel:0
            destinationOrigin:(Origin){1, 2, 0}];
        [blit synchronizeResource:texture];
        [blit endEncoding];
        if (completions || !matches(texture, 0) || ((uint32_t *)[source contents])[1] != 1) return 19;
        [other release];
        [source release];
        [commands commit];
        [commands waitUntilCompleted];
        [commands commit];
        if (completions != 2 || [commands status] != 4 || [commands blitCommandEncoder]) return 20;
        uint32_t copied[4] = {0};
        [texture getBytes:copied bytesPerRow:8 fromRegion:(Region){1, 2, 0, 2, 2, 1} mipmapLevel:0];
        if (copied[0] != 0xaaaaaaaa || copied[1] != 2 || copied[2] != 3 || copied[3] != 4) return 21;
        id bad = [queue commandBuffer];
        observe(bad, 3, 5);
        source = [device newBufferWithBytes:pixels length:sizeof pixels options:0];
        blit = [bad blitCommandEncoder];
        [blit fillBuffer:source range:(ByteRange){0, 4} value:5];
        [blit copyFromBuffer:source sourceOffset:4 sourceBytesPerRow:~0UL sourceBytesPerImage:0
                  sourceSize:(Size){2, 2, 1} toTexture:texture destinationSlice:0 destinationLevel:0
           destinationOrigin:(Origin){0, 0, 0} options:0];
        [blit endEncoding];
        [bad commit];
        if (completions != 3 || [bad status] != 5 || *(uint32_t *)[source contents]) return 22;
        [source release];
        desc.pixelFormat = 0;
        if ([device newTextureWithDescriptor:desc]) return 3;
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        ColorAttachment *attachment = [[pass colorAttachments] objectAtIndexedSubscript:0];
        attachment.texture = texture;
        attachment.loadAction = 2;
        attachment.storeAction = 1;
        const Color colors[] = {{1, 0, 0, 1}, {0, 1, 1, 1}};
        const uint32_t expected[] = {0xffff0000, 0xff00ffff};
        for (int i = 0; i < 2; ++i) {
            id commands = [queue commandBuffer];
            attachment.clearColor = colors[i];
            id encoder = [commands renderCommandEncoderWithDescriptor:pass];
            if (!encoder) return 4;
            attachment.clearColor = colors[1-i];
            [encoder endEncoding];
            if ([commands status] || (i && !matches(texture, expected[0]))) return 5;
            [commands commit];
            [commands waitUntilCompleted];
            if ([commands status] != 4 || !matches(texture, expected[i])) return 6;
        }
        id incomplete = [queue commandBuffer];
        if (![incomplete renderCommandEncoderWithDescriptor:pass]) return 7;
        [incomplete commit];
        if ([incomplete status] != 5 || !matches(texture, expected[1])) return 8;
        error = aspects(device, queue, texture);
        if (error) return error;
        id library = 0;
        error = compileShaders(device, &library);
        if (error) return error;
        for (int variant = 0; variant <= 6 && !error; ++variant)
            error = draw(device, queue, variant, library);
        if (!error) error = sparseSamples(device, queue, library);
        if (!error) error = residentColor(device, queue, library);
        if (!error) error = stageReuse(device, queue, library);
        [library release];
        if (error) return error;
        CAMetalLayer *layer = [CAMetalLayer layer];
        layer.device = device;
        layer.pixelFormat = 80;
        layer.framebufferOnly = 0;
        layer.drawableSize = (LayerSize){width, height};
        id drawable = [layer nextDrawable];
        if (!drawable || [drawable layer] != layer || ![drawable texture] ||
            [[drawable texture] isFramebufferOnly]) return 23;
        layer.framebufferOnly = 1;
        id fbDrawable = [layer nextDrawable];
        if (!fbDrawable || ![[fbDrawable texture] isFramebufferOnly]) return 23;
        attachment.texture = [fbDrawable texture];
        attachment.clearColor = colors[1];
        id fbFrame = [queue commandBuffer];
        id fbClear = [fbFrame renderCommandEncoderWithDescriptor:pass];
        if (!fbClear) return 24;
        [fbClear endEncoding];
        [fbFrame presentDrawable:fbDrawable];
        [fbFrame commit];
        if ([fbFrame status] != 4 || !matches([fbDrawable texture], expected[1])) return 25;
        layer.framebufferOnly = 0;
        attachment.texture = [drawable texture];
        attachment.clearColor = colors[0];
        id frame = [queue commandBuffer];
        id clear = [frame renderCommandEncoderWithDescriptor:pass];
        if (!clear) return 24;
        [clear endEncoding];
        blit = [frame blitCommandEncoder];
        [blit copyFromTexture:texture sourceSlice:0 sourceLevel:0 sourceOrigin:(Origin){0, 0, 0}
                   sourceSize:(Size){7, 4, 1} toTexture:[drawable texture] destinationSlice:0 destinationLevel:0
            destinationOrigin:(Origin){3, 5, 0}];
        [blit endEncoding];
        [frame presentDrawable:drawable];
        [frame commit];
        if ([frame status] != 4) return 25;
        [texture release];
        [queue release];
        [device release];
    }
    static const char message[] = "Metal pass readback verified\n";
    write(1, message, sizeof message - 1);
    return 0;
}

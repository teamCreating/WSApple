// SPDX-License-Identifier: GPL-3.0-or-later
// Use Apple's 24C69 ModelIO and the installed Mercury resources, without a
// SpringBoard session or a copy of the model inside the application container.
#include "../../../src/guest/present.h"
#include <stdint.h>

typedef unsigned long UInt;
extern id objc_getClass(const char *);
extern void *dlopen(const char *, int), *dlsym(void *, const char *);
extern int printf(const char *, ...), fflush(void *);
extern const char *getenv(const char *);
extern id MTLCreateSystemDefaultDevice(void);
typedef struct { UInt x, y, z, width, height, depth; } Region;
typedef struct { double r, g, b, a; } Color;
enum { samples = 2, bgraSRGB = 81, depth32 = 250 };
#ifdef IUWP_MERCURY_PHONE_SURFACE
enum { width = 1170, height = 2532, pitch = 4864, surfaceBytes = 12320768 };
extern id kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfacePixelFormat, kIOSurfaceAllocSize;
extern void *IOSurfaceCreate(id);
extern UInt IOSurfaceGetBytesPerRow(void *);
extern void *IOSurfaceGetBaseAddress(void *);
extern int IOSurfaceLock(void *, unsigned, unsigned *), IOSurfaceUnlock(void *, unsigned, unsigned *);
extern void CFRelease(void *);
#else
enum { width = 320, height = 480 };
#endif
enum { meshCount = 6 };
static const UInt strides[] = {12, 12, 8};
typedef struct {
    UInt vertices, indices;
    const float *streams[3];
    const uint32_t *triangles;
} Mesh;

@interface Petals
+ (id)new;
+ (id)alloc;
+ (id)bundleWithPath:(id)path;
+ (id)arrayWithObjects:(id *)values count:(UInt)n;
- (id)URLForResource:(id)name withExtension:(id)ext;
- (id)initWithStride:(UInt)stride;
- (id)initWithName:(id)name format:(UInt)format offset:(UInt)offset bufferIndex:(UInt)index;
- (void)setLayouts:(id)layouts;
- (void)setAttributes:(id)attributes;
- (id)initWithURL:(id)url vertexDescriptor:(id)descriptor bufferAllocator:(id)allocator;
- (id)childObjectsOfClass:(id)type;
- (UInt)count;
- (id)objectAtIndex:(UInt)index;
- (UInt)vertexCount;
- (id)vertexBuffers;
- (id)submeshes;
- (UInt)indexCount;
- (id)indexBufferAsIndexType:(UInt)type;
- (UInt)length;
- (id)map;
- (const void *)bytes;
- (id)name;
- (const char *)UTF8String;
+ (id)dictionaryWithObjects:(id *)values forKeys:(id *)keys count:(UInt)n;
+ (id)numberWithUnsignedInteger:(UInt)value;
+ (id)numberWithBool:(_Bool)value;
- (id)initWithDevice:(id)device;
- (id)newTextureWithContentsOfURL:(id)url options:(id)options error:(id *)error;
- (id)newDefaultLibraryWithBundle:(id)bundle error:(id *)error;
- (void)setConstantValue:(const void *)v type:(UInt)type atIndex:(UInt)index;
- (void)setConstantValues:(id)values;
- (void)setName:(id)name;
- (id)newFunctionWithDescriptor:(id)desc error:(id *)error;
- (id)newRenderPipelineStateWithDescriptor:(id)desc error:(id *)error;
- (void)setVertexFunction:(id)function;
- (void)setFragmentFunction:(id)function;
- (void)setDepthAttachmentPixelFormat:(UInt)format;
- (void)setRasterSampleCount:(UInt)n;
- (id)colorAttachments;
- (id)objectAtIndexedSubscript:(UInt)index;
- (void)setPixelFormat:(UInt)format;
+ (id)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)mip;
- (void)setStorageMode:(UInt)mode;
- (void)setTextureType:(UInt)type;
- (void)setSampleCount:(UInt)n;
- (void)setUsage:(UInt)flags;
- (id)newTextureWithDescriptor:(id)descriptor;
- (id)newTextureWithDescriptor:(id)descriptor iosurface:(void *)surface plane:(UInt)plane;
- (void)getBytes:(void *)data bytesPerRow:(UInt)row fromRegion:(Region)region mipmapLevel:(UInt)level;
- (void)setDepthCompareFunction:(UInt)function;
- (void)setDepthWriteEnabled:(_Bool)enabled;
- (id)newDepthStencilStateWithDescriptor:(id)desc;
+ (id)renderPassDescriptor;
- (id)depthAttachment;
- (void)setTexture:(id)texture;
- (void)setResolveTexture:(id)texture;
- (void)setStoreAction:(UInt)action;
- (void)setLoadAction:(UInt)action;
- (void)setClearColor:(Color)color;
- (void)setClearDepth:(double)depth;
- (id)newBufferWithBytes:(const void *)bytes length:(UInt)size options:(UInt)flags;
- (id)newCommandQueue;
- (id)commandBuffer;
- (id)renderCommandEncoderWithDescriptor:(id)pass;
- (void)setRenderPipelineState:(id)pipeline;
- (void)setDepthStencilState:(id)state;
- (void)setVertexBuffer:(id)buffer offset:(UInt)offset atIndex:(UInt)slot;
- (void)setVertexBytes:(const void *)bytes length:(UInt)size atIndex:(UInt)slot;
- (void)setFragmentBytes:(const void *)bytes length:(UInt)size atIndex:(UInt)slot;
- (void)setFragmentTexture:(id)texture atIndex:(UInt)slot;
- (void)drawIndexedPrimitives:(UInt)type indexCount:(UInt)n indexType:(UInt)indexType
                  indexBuffer:(id)index indexBufferOffset:(UInt)offset;
- (void)endEncoding;
- (void)commit;
- (void)waitUntilCompleted;
- (UInt)status;
@end

// Mercury +0x101d34..0x101ebc uses three separate streams, including the
// nonzero attribute offsets. Do not substitute ModelIO's default descriptor.
static id descriptor(void *framework) {
    const char *keys[] = {"MDLVertexAttributePosition", "MDLVertexAttributeNormal",
                          "MDLVertexAttributeTextureCoordinate"};
    id layouts[3], attributes[3];
    for (unsigned i = 0; i < 3; ++i) {
        id *name = dlsym(framework, keys[i]);
        if (!name || !*name) return 0;
        UInt components = strides[i] / sizeof(float);
        layouts[i] = [[objc_getClass("MDLVertexBufferLayout") alloc] initWithStride:strides[i]];
        attributes[i] = [[objc_getClass("MDLVertexAttribute") alloc]
            initWithName:*name format:0xc0000 | components offset:4 * i bufferIndex:i];
        if (!layouts[i] || !attributes[i]) return 0;
    }
    id desc = [objc_getClass("MDLVertexDescriptor") new];
    [desc setLayouts:[objc_getClass("NSArray") arrayWithObjects:layouts count:3]];
    [desc setAttributes:[objc_getClass("NSArray") arrayWithObjects:attributes count:3]];
    return desc;
}

static id pipeline(id device, id bundle) {
    id library = [device newDefaultLibraryWithBundle:bundle error:0];
    id desc = [objc_getClass("MTLFunctionDescriptor") new];
    [desc setName:@"celosia::vertexShader"];
    id vertex = [library newFunctionWithDescriptor:desc error:0];
    id values = [objc_getClass("MTLFunctionConstantValues") new];
    _Bool off = 0; // iPhone, single set of textures.
    [values setConstantValue:&off type:53 atIndex:0];
    [values setConstantValue:&off type:53 atIndex:1];
    [desc setName:@"celosia::fragmentShader"];
    [desc setConstantValues:values];
    id fragment = [library newFunctionWithDescriptor:desc error:0];
    if (!vertex || !fragment) return 0;
    id state = [objc_getClass("MTLRenderPipelineDescriptor") new];
    [state setVertexFunction:vertex];
    [state setFragmentFunction:fragment];
    [state setRasterSampleCount:samples];
    [state setDepthAttachmentPixelFormat:depth32];
    [[[state colorAttachments] objectAtIndexedSubscript:0] setPixelFormat:bgraSRGB];
    return [device newRenderPipelineStateWithDescriptor:state error:0];
}

static int textures(id device, id bundle, id encoder, id *dark) {
    void *mtk = dlopen("/System/Library/Frameworks/MetalKit.framework/MetalKit", 2);
    if (!mtk) return 11;
    id loader = [[objc_getClass("MTKTextureLoader") alloc] initWithDevice:device];
    const char *keys[] = {"MTKTextureLoaderOptionTextureStorageMode", "MTKTextureLoaderOptionSRGB",
                          "MTKTextureLoaderOptionGenerateMipmaps"};
    id options[3];
    for (unsigned i = 0; i < 3; ++i) {
        id *option = dlsym(mtk, keys[i]);
        if (!option || !*option) return 12;
        options[i] = *option;
    }
    id number = objc_getClass("NSNumber");
    id values[] = {[number numberWithUnsignedInteger:2], [number numberWithBool:0], [number numberWithBool:1]};
    id opts = [objc_getClass("NSDictionary") dictionaryWithObjects:values forKeys:options count:3];
    // 24C69 Mercury loads all seven images, including darkTex on a light
    // poster. Loading the image and binding it for a draw are separate.
    id names[] = {@"petal-main", @"petal-sss", @"petal-lighting", @"petal-colormask-a",
                  @"petal-colormask-b", @"petal-dark", @"petal-noise"};
    id loaded[7];
    for (unsigned i = 0; i < 7; ++i) {
        id url = [bundle URLForResource:names[i] withExtension:@"png"];
        if (!url) return 13;
        loaded[i] = [loader newTextureWithContentsOfURL:url options:opts error:0];
        if (!loaded[i]) return 14;
    }
    [encoder setFragmentTexture:loaded[6] atIndex:5];
    for (unsigned i = 0; i < 5; ++i) [encoder setFragmentTexture:loaded[i] atIndex:i];
    *dark = loaded[5];
    return 0;
}

static id target(id device, UInt format, _Bool multisampled) {
    id desc = [objc_getClass("MTLTextureDescriptor") texture2DDescriptorWithPixelFormat:format
                                      width:width height:height mipmapped:0];
    [desc setUsage:4]; // render target
    [desc setStorageMode:multisampled ? 3 : 0]; // memoryless / shared
    if (multisampled) {
        [desc setTextureType:4];
        [desc setSampleCount:samples];
    }
    return [device newTextureWithDescriptor:desc];
}

// Fixed test view and palette. The layouts and binding slots come from the
// AIR metadata of the installed default.metallib. This exercises the shaders
// directly without asking the Swift coordinator to choose a time of day.
static void uniforms(id encoder, const Mesh *meshes, _Bool darkMode) {
    float lo[] = {1e20f,1e20f,1e20f}, hi[] = {-1e20f,-1e20f,-1e20f};
    for (UInt i = 0; i < meshCount; ++i) {
        const float *p = meshes[i].streams[0];
        for (UInt j = 0; j < meshes[i].vertices; ++j) {
            for (unsigned k = 0; k < 3; ++k) {
                float value = p[3 * j + k];
                if (lo[k] > value) lo[k] = value;
                if (hi[k] < value) hi[k] = value;
            }
        }
    }
    struct {
        float perspective;
        _Float16 distortion, unlock, wake, motionX, motionY, adapt;
    } common = {1000,0,1,1,0,0,0};
    struct {
        float matrix[16], orb[4], scale[4], offset[4], pole[2], falloff, direction;
        _Float16 fade[2], noisePower, multiplier, noiseScale, padding[3];
    } vert = {.matrix={[0]=1,[5]=1,[10]=1,[15]=1}, .noisePower=1, .noiseScale=1};
    for (unsigned k = 0; k < 3; ++k) {
        float size = hi[k] - lo[k];
        vert.scale[k] = size > 0 ? (k == 2 ? .8f : 1.8f) / size : 1;
        vert.offset[k] = (k == 2 ? .5f : 0) - (lo[k] + hi[k]) * .5f * vert.scale[k];
    }
    const float scale[] = {1,1,1,0};
    const _Float16 frag[] = {1,1,0};
    const _Float16 constants[] = {1,1,.5,1,.5,1,.01,.5,1,1,1,0,0,0};
    const _Float16 scene[11][4] = {
        {1,.1,.3}, {.1,.7,1}, {.8,.1,.7}, {1,.6,.1},
        {.1,.2,1}, {.1,.7,1}, {.1,1,.3}, {1,.3,.1}, {1,.7,.2}, {.5,.9,.3}, {darkMode}
    };
    _Static_assert(sizeof common == 16 && sizeof vert == 144 && sizeof scene == 88, "Celosia uniforms");
    [encoder setVertexBytes:&common length:sizeof common atIndex:3];
    [encoder setVertexBytes:&vert length:sizeof vert atIndex:4];
    [encoder setVertexBytes:scale length:sizeof scale atIndex:9];
    [encoder setFragmentBytes:&common length:sizeof common atIndex:3];
    [encoder setFragmentBytes:frag length:sizeof frag atIndex:5];
    [encoder setFragmentBytes:constants length:sizeof constants atIndex:6];
    [encoder setFragmentBytes:scene length:sizeof scene atIndex:7];
}

static int draw(id bundle, const Mesh *meshes) {
    id device = MTLCreateSystemDefaultDevice();
    if (!device) return 8;
    id state = pipeline(device, bundle);
    if (!state) return 9;
    id depthDesc = [objc_getClass("MTLDepthStencilDescriptor") new];
    [depthDesc setDepthCompareFunction:1];
    [depthDesc setDepthWriteEnabled:1];
    id depthState = [device newDepthStencilStateWithDescriptor:depthDesc];
    id ms = target(device, bgraSRGB, 1), depth = target(device, depth32, 1);
#ifdef IUWP_MERCURY_PHONE_SURFACE
    // Match the 24C69 IOSurface, including padding between BGRA rows.
    id number = objc_getClass("NSNumber");
    id keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfacePixelFormat,
                 @"IOSurfaceBytesPerRow", kIOSurfaceAllocSize};
    id values[] = {[number numberWithUnsignedInteger:width], [number numberWithUnsignedInteger:height],
                   [number numberWithUnsignedInteger:4], [number numberWithUnsignedInteger:0x42475241],
                   [number numberWithUnsignedInteger:pitch], [number numberWithUnsignedInteger:surfaceBytes]};
    void *surface = IOSurfaceCreate([objc_getClass("NSDictionary") dictionaryWithObjects:values forKeys:keys count:6]);
    if (!surface || IOSurfaceGetBytesPerRow(surface) != pitch) return 21;
    id desc = [objc_getClass("MTLTextureDescriptor") texture2DDescriptorWithPixelFormat:bgraSRGB
                                      width:width height:height mipmapped:0];
    [desc setUsage:4];
    [desc setStorageMode:0];
    id resolved = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
#else
    id resolved = target(device, bgraSRGB, 0);
#endif
    if (!depthState || !ms || !depth || !resolved) return 10;
    id pass = [objc_getClass("MTLRenderPassDescriptor") renderPassDescriptor];
    id color = [[pass colorAttachments] objectAtIndexedSubscript:0];
    [color setTexture:ms];
    [color setResolveTexture:resolved];
    [color setLoadAction:2];
    [color setStoreAction:2]; // MTLStoreActionMultisampleResolve
    [color setClearColor:(Color){0,0,0,0}];
    [[pass depthAttachment] setTexture:depth];
    [[pass depthAttachment] setLoadAction:2];
    [[pass depthAttachment] setStoreAction:0];
    [[pass depthAttachment] setClearDepth:1];
    id commands = [[device newCommandQueue] commandBuffer];
    id encoder = [commands renderCommandEncoderWithDescriptor:pass];
    if (!encoder) return 15;
    [encoder setRenderPipelineState:state];
    [encoder setDepthStencilState:depthState];
    id dark = 0;
    _Bool darkMode = getenv("IUWP_MERCURY_DARK_TEXTURE") != 0;
    int error = textures(device, bundle, encoder, &dark);
    if (error) return error;
    uniforms(encoder, meshes, darkMode);
    for (UInt i = 0; i < meshCount; ++i) {
        const Mesh *mesh = meshes + i;
        for (unsigned j = 0; j < 3; ++j) {
            id dst = [device newBufferWithBytes:mesh->streams[j] length:mesh->vertices * strides[j] options:0];
            if (!dst) return 16;
            [encoder setVertexBuffer:dst offset:0 atIndex:j];
            // Adaptation is disabled. The shader still reads the second position stream.
            if (!j) [encoder setVertexBuffer:dst offset:0 atIndex:8];
        }
        id index = [device newBufferWithBytes:mesh->triangles length:mesh->indices * 4 options:0];
        if (!index) return 17;
        // Mercury 24C69 (+0xe67e4): sceneData.darkMode at byte 80 controls
        // the fifth mesh only. The sixth explicitly clears the slot.
        if (i == 4 && darkMode) [encoder setFragmentTexture:dark atIndex:11];
        if (i == 5) [encoder setFragmentTexture:0 atIndex:11];
        [encoder drawIndexedPrimitives:3 indexCount:mesh->indices indexType:1 indexBuffer:index indexBufferOffset:0];
    }
    [encoder endEncoding];
    [commands commit];
    [commands waitUntilCompleted];
    if ([commands status] != 4) return 18;
    static uint8_t pixels[height * width][4];
#ifdef IUWP_MERCURY_PHONE_SURFACE
    if (IOSurfaceLock(surface, 1, 0)) return 22;
    const uint8_t *base = IOSurfaceGetBaseAddress(surface);
    if (!base) return 23;
    for (unsigned y = 0; y < height; ++y)
        __builtin_memcpy(pixels + y * width, base + y * pitch, width * 4);
    if (IOSurfaceUnlock(surface, 1, 0)) return 24;
    CFRelease(surface);
#else
    [resolved getBytes:pixels bytesPerRow:4 * width fromRegion:(Region){0,0,0,width,height,1} mipmapLevel:0];
#endif
    unsigned colored = 0;
    for (unsigned i = 0; i < width * height; ++i) {
        unsigned low = 255, high = 0;
        for (unsigned j = 0; j < 3; ++j) {
            if (pixels[i][j] < low) low = pixels[i][j];
            if (pixels[i][j] > high) high = pixels[i][j];
        }
        if (pixels[i][3] && high - low > 12) ++colored;
    }
    printf("Celosia MSAA=%d colored=%u total=%u\n", samples, colored, width * height);
    fflush(0);
    if (colored < width * height / 100) return 19;
    return iuwp_submit_metal(pixels, width, height, 4 * width) ? 20 : 0;
}

int main(void) {
    @autoreleasepool {
        id bundle = [objc_getClass("NSBundle") bundleWithPath:
            @"/System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex"];
        id url = [bundle URLForResource:@"petals" withExtension:@"usdc"];
        if (!url) return 1;
        void *mdl = dlopen("/System/Library/Frameworks/ModelIO.framework/ModelIO", 2);
        if (!mdl) return 2;
        id desc = descriptor(mdl);
        if (!desc) return 3;
        printf("Mercury petals.usdc loading\n");
        fflush(0);
        id asset = [[objc_getClass("MDLAsset") alloc] initWithURL:url vertexDescriptor:desc bufferAllocator:0];
        id meshes = [asset childObjectsOfClass:objc_getClass("MDLMesh")];
        printf("ModelIO asset=%d meshes=%lu\n", asset != 0, [meshes count]);
        fflush(0);
        if ([meshes count] != meshCount) return 4;
        Mesh geometry[meshCount];
        for (UInt i = 0; i < meshCount; ++i) {
            id mesh = [meshes objectAtIndex:i];
            UInt vertices = [mesh vertexCount];
            id buffers = [mesh vertexBuffers], parts = [mesh submeshes];
            if (!vertices || [buffers count] != 3 || [parts count] != 1) return 5;
            id part = [parts objectAtIndex:0];
            UInt indices = [part indexCount];
            id index = [part indexBufferAsIndexType:32];
            printf("mesh=%s vertices=%lu indices=%lu\n", [[mesh name] UTF8String], vertices, indices);
            fflush(0);
            geometry[i].vertices = vertices;
            geometry[i].indices = indices;
            geometry[i].triangles = [[index map] bytes];
            if (!indices || indices % 3 || [index length] != indices * 4 || !geometry[i].triangles) return 6;
            for (UInt j = 0; j < indices; ++j)
                if (geometry[i].triangles[j] >= vertices) return 6;
            for (unsigned j = 0; j < 3; ++j) {
                id buffer = [buffers objectAtIndex:j];
                geometry[i].streams[j] = [[buffer map] bytes];
                if ([buffer length] != vertices * strides[j] || !geometry[i].streams[j]) return 7;
            }
        }
        fflush(0);
        if (!getenv("IUWP_MERCURY_MODEL_ONLY")) return draw(bundle, geometry);
    }
    return 0;
}

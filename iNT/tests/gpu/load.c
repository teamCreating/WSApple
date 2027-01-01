// SPDX-License-Identifier: GPL-3.0-or-later
// Ask the firmware dyld to resolve the same bundle as the system Metal loader.
#include "../../src/guest/metallib.h"
#include "../../src/guest/mipmap.h"
#include <ptrauth.h>
extern void *dlopen(const char *, int);
extern const char *dlerror(void);
extern int printf(const char *, ...);
extern void *objc_getClass(const char *);
extern void *sel_registerName(const char *);
extern void *objc_msgSend(void *, void *);
extern void objc_release(void *);
extern long CFStringGetLength(const void *);
extern char _dispatch_main_q;
extern void setQueue(void *, void *, void *) __asm__("_objc_msgSend");
extern void setPriority(void *, void *, unsigned long) __asm__("_objc_msgSend");
extern unsigned long priority(void *, void *) __asm__("_objc_msgSend");
extern unsigned long alignment(void *, void *, unsigned long) __asm__("_objc_msgSend");
extern _Bool supportsCount(void *, void *, unsigned long) __asm__("_objc_msgSend");
extern void *createArchive(void *, void *, void *, void **) __asm__("_objc_msgSend");
extern void *newTexture(void *, void *, void *) __asm__("_objc_msgSend");
extern void *newLayout(void *, void *, void *, _Bool) __asm__("_objc_msgSend");
extern void *stringWithUTF8(void *, void *, const char *) __asm__("_objc_msgSend");
extern void setConstant(void *, void *, const void *, unsigned long, void *) __asm__("_objc_msgSend");
extern void *objectAt(void *, void *, unsigned long) __asm__("_objc_msgSend");
static int checkNamedConstants(void) {
    void *name = stringWithUTF8(objc_getClass("NSString"), sel_registerName("stringWithUTF8String:"), "testFlag");
    void *values = objc_msgSend(objc_getClass("MTLFunctionConstantValues"), sel_registerName("new"));
    unsigned char flag = 1;
    setConstant(values, sel_registerName("setConstantValue:type:withName:"), &flag, 53, name);
    void *named = objc_msgSend(values, sel_registerName("newNamedConstantArray"));
    if (priority(named, sel_registerName("count")) != 1) return 0;
    void *item = objectAt(named, sel_registerName("objectAtIndex:"), 0);
    const unsigned char *value = objc_msgSend(item, sel_registerName("data"));
    int ok = priority(item, sel_registerName("dataType")) == 53 && value && *value == 1 &&
             CFStringGetLength(objc_msgSend(item, sel_registerName("name"))) == 8;
    objc_release(named);
    objc_release(values);
    return ok;
}
typedef struct { unsigned long x, y, z, width, height, depth; } Region;
extern void replace(void *, void *, Region, unsigned long, const void *, unsigned long) __asm__("_objc_msgSend");
extern void readBytes(void *, void *, void *, unsigned long, Region, unsigned long) __asm__("_objc_msgSend");
extern void sendVoid(void *, void *) __asm__("_objc_msgSend");
extern void addHandler(void *, void *, void *) __asm__("_objc_msgSend");
typedef void (^ReleaseBytes)(void *, unsigned long);
extern void *borrow(void *, void *, void *, unsigned long, unsigned long, ReleaseBytes) __asm__("_objc_msgSend");
extern void *importTexture(void *, void *, void *, unsigned long, void *, ReleaseBytes) __asm__("_objc_msgSend");
extern void layoutWrite(void *, void *, const void *, uint64_t, uint64_t, uint64_t, void *,
                        uint64_t, uint64_t, Region) __asm__("_objc_msgSend");
extern void layoutRead(void *, void *, const void *, uint64_t, uint64_t, Region, void *,
                       uint64_t, uint64_t, uint64_t) __asm__("_objc_msgSend");
extern void *view(void *, void *, void *, unsigned long, unsigned long) __asm__("_objc_msgSend");
extern void *linearView(void *, void *, void *, unsigned long, unsigned long, unsigned long) __asm__("_objc_msgSend");

static unsigned char mapped[64] __attribute__((aligned(16)));
static int releases;
extern char _NSConcreteStackBlock;
static void *completedCommand;
static void completed(void *context, void *command) {
    (void)context;
    completedCommand = command;
}
static void registerCompletion(void *commands) {
    struct CompletionBlock {
        void *isa;
        unsigned flags, reserved;
        void (*invoke)(void *, void *);
        const unsigned long *descriptor;
    };
    static const unsigned long descriptor[] = {0, sizeof(struct CompletionBlock)};
    struct CompletionBlock block = {&_NSConcreteStackBlock, 0, 0, completed, descriptor};
    block.invoke = ptrauth_auth_and_resign(block.invoke, ptrauth_key_function_pointer, 0,
                                           ptrauth_key_asia, (uintptr_t)&block.invoke);
    addHandler(commands, sel_registerName("addCompletedHandler:"), &block);
}
static void releaseMapped(void *context, void *p, unsigned long n) {
    (void)context;
    releases += p == mapped && n == sizeof mapped ? 1 : 10;
}
struct ReleaseBlock {
    void *isa;
    unsigned flags, reserved;
    void (*invoke)(void *, void *, unsigned long);
    const unsigned long *descriptor;
};
static ReleaseBytes releaseBlock(struct ReleaseBlock *block) {
    static const unsigned long descriptor[] = {0, sizeof(struct ReleaseBlock)};
    *block = (struct ReleaseBlock){&_NSConcreteStackBlock, 0, 0, releaseMapped, descriptor};
    block->invoke = ptrauth_auth_and_resign(block->invoke, ptrauth_key_function_pointer, 0,
                                            ptrauth_key_asia, (uintptr_t)&block->invoke);
    return (ReleaseBytes)block;
}

static int checkATX(void *device) {
    static uint8_t page[16385] __attribute__((aligned(16384)));
    void *desc = objc_msgSend(objc_getClass("MTLTextureDescriptor"), sel_registerName("new"));
    setPriority(desc, sel_registerName("setWidth:"), 7);
    setPriority(desc, sel_registerName("setHeight:"), 5);
    setPriority(desc, sel_registerName("setPixelFormat:"), 204);
    setPriority(desc, sel_registerName("setUsage:"), 1);
    void *layout = newLayout(device, sel_registerName("newTextureLayoutWithDescriptor:isHeapOrBufferBacked:"), desc, 0);
    if (!layout || priority(layout, sel_registerName("size")) != 16384 ||
        priority(layout, sel_registerName("alignment")) != 16384) return 0;
    __builtin_memset(page, 0xff, sizeof page);
    setQueue(layout, sel_registerName("initializeTextureMemory:"), page);
    if (page[0] || page[16383] || page[16384] != 0xff) return 0;
    // A cropped ASTC edge, two rows of two blocks, with padding and offsets.
    Region r = {0, 0, 0, 7, 5, 1};
    void *put = sel_registerName("copyFromLinearBytes:linearOffset:linearBytesPerRow:linearBytesPerImage:"
                                 "toTextureMemory:textureSlice:textureLevel:textureRegion:");
    void *get = sel_registerName("copyFromTextureMemory:textureSlice:textureLevel:textureRegion:"
                                 "toLinearBytes:linearOffset:linearBytesPerRow:linearBytesPerImage:");
    uint8_t input[80], out[80] = {};
    for (unsigned i = 0; i < sizeof input; ++i) input[i] = i + 1;
    layoutWrite(layout, put, input, 4, 40, 0, page, 0, 0, r);
    if (page[0] != 5 || page[31] != 36 || page[32] != 45 || page[63] != 76 || page[64]) return 0;
    layoutWrite(layout, put, input, 0, 31, 0, page, 0, 0, r);
    layoutWrite(layout, put, input, UINT64_MAX, 40, 0, page, 0, 0, r);
    layoutWrite(layout, put, input, 0, 40, 0, page, 1, 0, r);
    layoutWrite(layout, put, input, 0, 40, 0, page, 0, 1, r);
    layoutWrite(layout, put, input, 0, 40, 0, page, 0, 0, (Region){1,0,0,6,5,1});
    setQueue(layout, sel_registerName("finalizeTextureMemory:"), page);
    layoutRead(layout, get, page, 0, 0, r, out, 2, 40, 0);
    if (out[1] || out[2] != 5 || out[33] != 36 || out[34] || out[42] != 45 ||
        out[73] != 76 || out[74] || page[64] || page[16384] != 0xff) return 0;
    objc_release(layout);

    // Failure leaves ownership with the caller. A successful import aliases
    // the supplied mapping, survives purge requests and releases exactly once.
    struct ReleaseBlock block;
    ReleaseBytes release = releaseBlock(&block);
    int before = releases;
    void *create = sel_registerName("newTextureWithBytesNoCopy:length:descriptor:deallocator:");
    if (importTexture(device, create, mapped, 63, desc, release)) return 0;
    void *texture = importTexture(device, create, mapped, 64, desc, release);
    objc_release(desc);
    if (!texture || releases != before) return 0;
    mapped[0] = 17;
    mapped[63] = 49;
    alignment(texture, sel_registerName("setPurgeableState:"), 4);
    replace(texture, sel_registerName("replaceRegion:mipmapLevel:withBytes:bytesPerRow:"), r, 0, input, 32);
    readBytes(texture, sel_registerName("getBytes:bytesPerRow:fromRegion:mipmapLevel:"), out, 32, r, 0);
    objc_release(texture);
    return out[0] == 17 && out[63] == 49 && mapped[0] == 17 && releases == before + 1;
}
static int checkHeapTexture(void *device) {
    void *hd = objc_msgSend(objc_getClass("MTLHeapDescriptor"), sel_registerName("new"));
    setPriority(hd, sel_registerName("setStorageMode:"), 0);
    setPriority(hd, sel_registerName("setSize:"), 4096);
    void *heap = newTexture(device, sel_registerName("newHeapWithDescriptor:"), hd);
    objc_release(hd);
    void *purge = sel_registerName("setPurgeableState:");
    if (alignment(heap, purge, 3) != 2 || alignment(heap, purge, 2) != 3) return 0;
    void *desc = objc_msgSend(objc_getClass("MTLTextureDescriptor"), sel_registerName("new"));
    setPriority(desc, sel_registerName("setWidth:"), 256);
    setPriority(desc, sel_registerName("setPixelFormat:"), 115);
    setPriority(desc, sel_registerName("setUsage:"), 1);
    setPriority(desc, sel_registerName("setStorageMode:"), 0);
    void *allocate = sel_registerName("newTextureWithDescriptor:");
    void *layout = newLayout(device, sel_registerName("newTextureLayoutWithDescriptor:isHeapOrBufferBacked:"),
                             desc, 1);
    if (!layout || priority(layout, sel_registerName("size")) != 2048 ||
        priority(layout, sel_registerName("alignment")) != 16) return 0;
    objc_release(layout);
    void *first = newTexture(heap, allocate, desc);
    void *second = newTexture(heap, allocate, desc);
    if (!first || !second || newTexture(heap, allocate, desc) ||
        objc_msgSend(first, sel_registerName("heap")) != heap ||
        objc_msgSend(first, sel_registerName("buffer")) ||
        priority(second, sel_registerName("heapOffset")) != 2048) return 0;
    void *old = first;
    objc_msgSend(old, sel_registerName("makeAliasable"));
    objc_msgSend(old, sel_registerName("makeAliasable"));
    if (!priority(old, sel_registerName("isAliasable")) ||
        priority(heap, sel_registerName("usedSize")) != 2048) return 0;
    setPriority(desc, sel_registerName("setPixelFormat:"), 80);
    setPriority(desc, sel_registerName("setWidth:"), 512);
    setPriority(desc, sel_registerName("setUsage:"), 0x10005);
    first = newTexture(heap, allocate, desc);
    objc_release(old);
    objc_release(desc);
    objc_release(heap);
    int ok = first && !priority(first, sel_registerName("heapOffset")) &&
             priority(objc_msgSend(second, sel_registerName("heap")), sel_registerName("usedSize")) == 4096;
    objc_release(first);
    objc_release(second);
    return ok;
}
extern void *allocateBuffer(void *, void *, unsigned long, unsigned long) __asm__("_objc_msgSend");
static int checkBufferView(void *device) {
    void *owned = allocateBuffer(device, sel_registerName("newBufferWithLength:options:"), 64, 0);
    unsigned char *contents = objc_msgSend(owned, sel_registerName("contents"));
    void *purge = sel_registerName("setPurgeableState:");
    if (!contents) return 0;
    contents[63] = 1;
    if (alignment(owned, purge, 3) != 2 || !contents[63] ||
        alignment(owned, purge, 4) != 3 || contents[63] || alignment(owned, purge, 2) != 4) return 0;
    objc_release(owned);
    // Exercise copying a caller-owned stack block, as in IconServices.
    struct ReleaseBlock block;
    void *buffer = borrow(device, sel_registerName("newBufferWithBytesNoCopy:length:options:deallocator:"),
                          mapped, sizeof mapped, 0, releaseBlock(&block));
    void *desc = objc_msgSend(objc_getClass("MTLTextureDescriptor"), sel_registerName("new"));
    if (!buffer || !desc) return 0;
    setPriority(desc, sel_registerName("setWidth:"), 2);
    setPriority(desc, sel_registerName("setHeight:"), 2);
    setPriority(desc, sel_registerName("setPixelFormat:"), 80);
    setPriority(desc, sel_registerName("setUsage:"), 1);
    setPriority(desc, sel_registerName("setStorageMode:"), 0);
    void *sel = sel_registerName("newTextureWithDescriptor:offset:bytesPerRow:");
    if (view(buffer, sel, desc, 48, 16) || view(buffer, sel, desc, 0, 4)) return 0;
    void *linear = sel_registerName("newLinearTextureWithDescriptor:offset:bytesPerRow:bytesPerImage:");
    if (linearView(buffer, linear, desc, 16, 16, 8)) return 0;
    void *texture = linearView(buffer, linear, desc, 16, 16, 32);
    objc_release(desc);
    objc_release(buffer);
    if (!texture || releases) return 0;
    unsigned char src[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    Region r = {0, 0, 0, 2, 2, 1};
    replace(texture, sel_registerName("replaceRegion:mipmapLevel:withBytes:bytesPerRow:"), r, 0, src, 8);
    int valid = mapped[16] == 1 && mapped[23] == 8 && !mapped[24] && mapped[32] == 9 && mapped[39] == 16;
    objc_release(texture);
    return valid && releases == 1;
}

// QuartzCore checks the device limits before asking for a read-only
// IOSurface texture. Exercise those selectors through the firmware runtime.
static int checkCompositorLimits(void *device) {
    unsigned long w = priority(device, sel_registerName("maxTextureWidth2D"));
    unsigned long h = priority(device, sel_registerName("maxTextureHeight2D"));
    unsigned long a = priority(device, sel_registerName("iosurfaceReadOnlyTextureAlignmentBytes"));
    if (w < 2097 || h < 2097 || !a || 4736 % a ||
        !priority(device, sel_registerName("maxFragmentTextures")) ||
        !priority(device, sel_registerName("maxFragmentSamplers")) ||
        priority(device, sel_registerName("maxColorAttachments")) != 1) return 0;
    void *linear = sel_registerName("minimumLinearTextureAlignmentForPixelFormat:");
    void *desc = objc_msgSend(objc_getClass("MTLTextureDescriptor"), sel_registerName("new"));
    setPriority(desc, sel_registerName("setUsage:"), 1);
    setPriority(desc, sel_registerName("setStorageMode:"), 0);
    void *make = sel_registerName("newTextureWithDescriptor:");
    void *width = sel_registerName("setWidth:"), *height = sel_registerName("setHeight:");
    for (unsigned format = 80; format <= 81; ++format) {
        if (alignment(device, linear, format) != a) return 0;
        setPriority(desc, sel_registerName("setPixelFormat:"), format);
        setPriority(desc, width, 1170);
        setPriority(desc, height, 2097);
        void *tile = newTexture(device, make, desc);
        if (!tile) return 0;
        objc_release(tile);
    }
    // Probe one axis at a time to stay within the allocation byte limit.
    for (unsigned axis = 0; axis < 2; ++axis) {
        setPriority(desc, width, axis ? 1 : w);
        setPriority(desc, height, axis ? h : 1);
        void *edge = newTexture(device, make, desc);
        if (!edge) return 0;
        objc_release(edge);
        setPriority(desc, axis ? height : width, (axis ? h : w) + 1);
        if (newTexture(device, make, desc)) return 0;
    }
    objc_release(desc);
    return 1;
}

static int checkTextures(void *device) {
    void *desc = objc_msgSend(objc_getClass("MTLTextureDescriptor"), sel_registerName("new"));
    if (!desc) return 0;
    setPriority(desc, sel_registerName("setWidth:"), 4);
    setPriority(desc, sel_registerName("setUsage:"), 1);
    setPriority(desc, sel_registerName("setStorageMode:"), 0);
    const unsigned formats[] = {23, 25, 55, 105, 30};
    const unsigned sizes[] = {8, 8, 16, 32, 8};
    unsigned char src[32], dst[32];
    for (unsigned i = 0; i < sizeof src; ++i) src[i] = i + 1;
    int valid = 1;
    for (unsigned i = 0; i < sizeof formats / sizeof formats[0]; ++i) {
        unsigned row = formats[i] == 30 ? 8 : 0;
        setPriority(desc, sel_registerName("setTextureType:"), row ? 2 : 0);
        setPriority(desc, sel_registerName("setPixelFormat:"), formats[i]);
        void *t = newTexture(device, sel_registerName("newTextureWithDescriptor:"), desc);
        if (!t) { valid = 0; break; }
        Region r = {0, 0, 0, 4, 1, 1};
        for (unsigned j = 0; j < sizeof dst; ++j) dst[j] = 0;
        replace(t, sel_registerName("replaceRegion:mipmapLevel:withBytes:bytesPerRow:"), r, 0, src, row);
        readBytes(t, sel_registerName("getBytes:bytesPerRow:fromRegion:mipmapLevel:"), dst, row, r, 0);
        for (unsigned j = 0; j < sizeof dst; ++j)
            if (dst[j] != (j < sizes[i] ? src[j] : 0)) valid = 0;
        objc_release(t);
    }
    objc_release(desc);
    return valid;
}

static int checkConstantTable(void) {
    // Two names deliberately out of index order. Public metadata offsets
    // are relative to the public section, not to the function name table.
    uint8_t data[154] = {
        [24]=88, [32]=28, [40]=120, [48]=34,
        [88]=1, [92]=28, [96]='N','A','M','E', 2,0,'f',0,
        [104]='O','F','F','T',8,0, 2,
        [122]=32, [126]='C','N','S','T',18,0, 2,0,
        'a','b','c',0,53, 9,0,1, 'x','y','z',0,3, 2,0,0,
        'E','N','D','T'
    };
    MetalSpan c = metalConstants(data, sizeof data, "f", 1);
    if (metalConstantIndex(c, "abc", 3, 53) != 9 || metalConstantIndex(c, "xyz", 3, 3) != 2 ||
        metalConstantIndex(c, "abc", 3, 3) != -2 || metalConstantIndex(c, "ab", 2, 53) != -1 ||
        metalConstants(data, sizeof data, "g", 1).data) return 0;
    for (size_t i = 0; i < sizeof data; ++i)
        if (metalConstants(data, i, "f", 1).data) return 0;
    data[110] = 255;
    return !metalConstants(data, sizeof data, "f", 1).data;
}

static int checkLibrarySlices(void) {
    uint8_t fat[56] = {
        0xca, 0xfe, 0xba, 0xbe, 0, 0, 0, 2,
        [8] = 1, [11] = 0x13, [19] = 48, [23] = 4,
        [28] = 1, [31] = 0x17, [39] = 52, [43] = 4,
        [48] = 'M', 'T', 'L', 'B', 'M', 'T', 'L', 'B'
    };
    size_t n = sizeof fat;
    if (metalLibrarySlice(fat, &n) != fat + 52 || n != 4 ||
        metalLibrarySlice(fat + 52, &n) != fat + 52) return 0;
    for (n = 0; n < sizeof fat; ++n)
        if (metalLibrarySlice(fat, &n)) return 0;
    fat[31] = 0x13;
    if (metalLibrarySlice(fat, &n)) return 0;
    fat[31] = 0x17;
    fat[36] = 0xff;
    return !metalLibrarySlice(fat, &n);
}

static int checkMipmaps(void) {
    uint8_t rgba[20] = {0,4,8,12, 4,8,12,16, 8,12,16,20, 12,16,20,24};
    metalDownsample(rgba, (TextureLevel){2,2,1,0,8,16}, (TextureLevel){1,1,1,16,4,4}, 4, 1);
    for (unsigned i = 0; i < 4; ++i)
        if (rgba[16+i] != 6+4*i) return 0;
    uint8_t volume[7] = {0,0,30, 0,0,60};
    metalDownsample(volume, (TextureLevel){3,1,2,0,3,3}, (TextureLevel){1,1,1,6,1,1}, 1, 1);
    uint8_t wide[6] = {255,255,0,0};
    metalDownsample(wide, (TextureLevel){1,2,1,0,2,4}, (TextureLevel){1,1,1,4,2,2}, 2, 2);
    return volume[6] == 15 && wide[4] == 0 && wide[5] == 128;
}

int main(void) {
    if (!checkLibrarySlices()) return 8;
    if (!checkConstantTable()) return 16;
    if (!checkMipmaps()) return 9;
    if (!dlopen("/App/iUWPGPU.bundle/iUWPGPU", 2)) {
        printf("dlopen failed: %s\n", dlerror());
        return 1;
    }
    void *cls = objc_getClass("IUWPGPUDevice");
    if (!cls) return 2;
    // The fallback name is a bundle literal, like the IOKit property keys.
    // Class registration alone does not exercise its authenticated isa.
    void *device = objc_msgSend(cls, sel_registerName("new"));
    if (!device) return 3;
    if (!checkCompositorLimits(device)) return 27;
    if (!checkTextures(device)) return 11;
    if (!checkBufferView(device)) return 12;
    if (!checkATX(device)) return 26;
    if (!checkHeapTexture(device)) return 16;
    if (!checkNamedConstants()) return 15;
    void *name = objc_msgSend(device, sel_registerName("name"));
    int valid = name && CFStringGetLength(name) == sizeof("iNT Vulkan") - 1;
    void *queue = objc_msgSend(device, sel_registerName("newCommandQueue"));
    if (!queue) return 5;
    void *commands = objc_msgSend(queue, sel_registerName("commandBuffer"));
    setPriority(commands, sel_registerName("setProtectionOptions:"), 0);
    sendVoid(commands, sel_registerName("enqueue"));
    if (priority(commands, sel_registerName("status")) != 1) return 13;
    registerCompletion(commands);
    sendVoid(commands, sel_registerName("commitAndWaitUntilSubmitted"));
    if (completedCommand != commands || priority(commands, sel_registerName("status")) != 4 ||
        objc_msgSend(commands, sel_registerName("error"))) return 14;
    setQueue(queue, sel_registerName("setSubmissionQueue:"), &_dispatch_main_q);
    setQueue(queue, sel_registerName("setCompletionQueue:"), &_dispatch_main_q);
    setPriority(queue, sel_registerName("setGPUPriority:"), 1);
    setPriority(queue, sel_registerName("setBackgroundGPUPriority:"), 2);
    int queues = objc_msgSend(queue, sel_registerName("submissionQueue")) == &_dispatch_main_q &&
                 priority(queue, sel_registerName("getGPUPriority")) == 1 &&
                 priority(queue, sel_registerName("getBackgroundGPUPriority")) == 2 &&
                 objc_msgSend(queue, sel_registerName("completionQueue")) == &_dispatch_main_q;
    objc_release(queue);
    void *error = 0;
    void *amplification = sel_registerName("supportsVertexAmplificationCount:");
    if (supportsCount(device, amplification, 0) || !supportsCount(device, amplification, 1) ||
        supportsCount(device, amplification, 2)) return 20;
    void *missing = createArchive(device, sel_registerName("newDefaultLibraryWithBundle:error:"), 0, &error);
    if (missing || !error || priority(error, sel_registerName("code")) != 6) return 21;
    // This probe's main bundle contains no default.metallib.
    if (objc_msgSend(device, sel_registerName("newDefaultLibrary"))) return 23;
    void *pipeline = sel_registerName("newPipelineLibraryWithFilePath:error:");
    error = 0;
    if (createArchive(device, pipeline, 0, &error) || !error ||
        priority(error, sel_registerName("code")) != 6 || createArchive(device, pipeline, 0, 0)) return 22;
    error = 0;
    void *value = createArchive(device, sel_registerName("newBinaryArchiveWithDescriptor:error:"), 0, &error);
    void *linear = sel_registerName("minimumLinearTextureAlignmentForPixelFormat:");
    void *buffer = sel_registerName("minimumTextureBufferAlignmentForPixelFormat:");
    int aligned = alignment(device, linear, 80) == 16 && alignment(device, buffer, 80) == 16 &&
                  !alignment(device, buffer, 0);
    objc_release(device);
    if (!valid) return 4;
    if (!queues) return 6;
    if (value || !error) return 7;
    if (!aligned) return 10;
    printf("arm64e Metal plug-in loaded, textures, buffer views, callbacks and queues verified\n");
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Ask the firmware dyld to resolve the same bundle as the system Metal loader.
#include "../../src/guest/metallib.h"
#include "../../src/guest/mipmap.h"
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
extern void *createArchive(void *, void *, void *, void **) __asm__("_objc_msgSend");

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
    void *name = objc_msgSend(device, sel_registerName("name"));
    int valid = name && CFStringGetLength(name) == sizeof("iNT Vulkan") - 1;
    void *queue = objc_msgSend(device, sel_registerName("newCommandQueue"));
    if (!queue) return 5;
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
    printf("arm64e Metal plug-in loaded, device name, queues and archive fallback verified\n");
    return 0;
}

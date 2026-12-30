// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise real ImageIO and UIKitCore without starting a system session.
#include "../../../src/guest/present.h"
#include <stdint.h>

typedef unsigned long UInt;
typedef struct { double x, y, width, height; } Rect;
typedef struct { UInt x, y, z, width, height, depth; } Region;
extern id MTLCreateSystemDefaultDevice(void);
extern id objc_getClass(const char *);
extern int printf(const char *, ...);
extern int fflush(void *);
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern void CFRelease(const void *);
extern id kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfacePixelFormat;
extern void *IOSurfaceCreate(id);
extern int IOSurfaceLock(void *, unsigned, unsigned *), IOSurfaceUnlock(void *, unsigned, unsigned *);
extern void *IOSurfaceGetBaseAddress(void *);
extern UInt IOSurfaceGetBytesPerRow(void *);
extern id kCVPixelBufferIOSurfacePropertiesKey;
extern int CVPixelBufferCreate(void *, UInt, UInt, unsigned, id, void **);
extern void *CVPixelBufferGetIOSurface(void *);
extern void *CGColorSpaceCreateDeviceRGB(void);
extern void CGColorSpaceRelease(void *);
extern void *CGBitmapContextCreate(void *, UInt, UInt, UInt, UInt, void *, unsigned);
extern void *CGBitmapContextCreateImage(void *);
extern void CGContextRelease(void *), CGContextDrawImage(void *, Rect, void *);
extern UInt CGImageGetWidth(void *), CGImageGetHeight(void *);
extern void CGImageRelease(void *);
extern id kCGImagePropertyASTCPreTwiddle;
extern void *CGImageDestinationCreateWithData(id, id, UInt, id);
extern void CGImageDestinationAddImage(void *, void *, id);
extern _Bool CGImageDestinationFinalize(void *);
extern void *CGImageSourceCreateWithData(id, id), *CGImageSourceCreateImageAtIndex(void *, UInt, id);
@interface Objects
+ (id)data;
+ (id)numberWithUnsignedLong:(UInt)value;
+ (id)numberWithBool:(_Bool)value;
+ (id)dictionaryWithObjects:(const id *)values forKeys:(const id *)keys count:(UInt)count;
+ (id)dictionaryWithObject:(id)value forKey:(id)key;
+ (id)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)m;
- (id)newTextureWithBytesNoCopy:(void *)bytes length:(UInt)length descriptor:(id)descriptor deallocator:(id)dispose;
- (void)getBytes:(void *)bytes bytesPerRow:(UInt)row fromRegion:(Region)region mipmapLevel:(UInt)level;
- (UInt)length;
- (const uint8_t *)bytes;
- (void)release;
@end

enum { width = 320, height = 480, bgra = 0x2002 };
static uint32_t output[height][width];
static void fill(void *base, UInt pitch, UInt w, UInt h) {
    for (UInt y = 0; y < h; ++y) {
        uint32_t *row = (uint32_t *)((uint8_t *)base + y * pitch);
        for (UInt x = 0; x < w; ++x) row[x] = x < w / 2 ? 0xffff0000u : 0xff00ffffu;
    }
}
static void *bitmap(void *pixels, UInt w, UInt h) {
    void *space = CGColorSpaceCreateDeviceRGB();
    void *result = CGBitmapContextCreate(pixels, w, h, 8, w * 4, space, bgra);
    CGColorSpaceRelease(space);
    return result;
}
static int importATX(id device, id data, UInt w, UInt h) {
    const uint8_t *file = [data bytes];
    UInt size = [data length];
    for (UInt i = 8; i + 8 <= size; ++i) {
        if (__builtin_memcmp(file + i, "astc", 4)) continue;
        uint32_t length;
        __builtin_memcpy(&length, file + i + 4, sizeof length);
        if (length > size - i - 8) return 0;
        const uint8_t *blocks = file + i + 8;
        id desc = [objc_getClass("MTLTextureDescriptor") texture2DDescriptorWithPixelFormat:204
            width:w height:h mipmapped:0];
        id texture = [device newTextureWithBytesNoCopy:(void *)blocks length:length descriptor:desc deallocator:0];
        if (!texture) return 0;
        UInt x = (w - 1) & ~3ul, y = (h - 1) & ~3ul;
        UInt last = (y / 4 * ((w + 3) / 4) + x / 4) * 16;
        uint8_t edge[16] = {};
        [texture getBytes:edge bytesPerRow:16 fromRegion:(Region){x,y,0,w-x,h-y,1} mipmapLevel:0];
        [texture release];
        return last + 16 <= length && !__builtin_memcmp(blocks + last, edge, 16);
    }
    return 0;
}
static int roundtrip(void *image, id device) {
    if (!image) return 1;
    UInt w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    id data = [objc_getClass("NSMutableData") data];
    void *dst = CGImageDestinationCreateWithData(data, @"com.apple.atx", 1, 0);
    if (!dst) return 2;
    id yes = [objc_getClass("NSNumber") numberWithBool:1];
    id opts = [objc_getClass("NSDictionary") dictionaryWithObjects:&yes
        forKeys:&kCGImagePropertyASTCPreTwiddle count:1];
    CGImageDestinationAddImage(dst, image, device ? opts : 0);
    int ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    printf("ATX %lux%lu layout=%d finalize=%d size=%lu\n", w, h, !!device, ok, [data length]);
    if (!ok || [data length] < ((w + 3) / 4) * ((h + 3) / 4) * 16) return 3;
    if (device && !importATX(device, data, w, h)) return 8;
    void *source = CGImageSourceCreateWithData(data, 0);
    if (!source) return 4;
    void *decoded = CGImageSourceCreateImageAtIndex(source, 0, 0);
    CFRelease(source);
    if (!decoded || CGImageGetWidth(decoded) != w || CGImageGetHeight(decoded) != h) return 5;
    __builtin_memset(output, 0, sizeof output);
    void *ctx = bitmap(output, width, height);
    if (!ctx) return 6;
    CGContextDrawImage(ctx, (Rect){0, 0, width, height}, decoded);
    CGContextRelease(ctx);
    CGImageRelease(decoded);
    unsigned left = output[8][8], right = output[height - 9][width - 9];
    printf("ATX readback %08x %08x\n", left, right);
    return (left & 0xf0f0f0f0) == 0xf0f00000 && (right & 0xf0f0f0f0) == 0xf000f0f0 ? 0 : 7;
}

int main(void) {
    @autoreleasepool {
        id device = MTLCreateSystemDefaultDevice();
        if (!device) return 1;
        fill(output, width * 4, width, height);
        void *ctx = bitmap(output, width, height);
        if (!ctx) return 2;
        void *image = CGBitmapContextCreateImage(ctx);
        CGContextRelease(ctx);
        int status = roundtrip(image, 0);
        if (status) return 10 + status;
        CGImageRelease(image);

        void *kit = dlopen("/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore", 2);
        void *(*fromSurface)(void *) = kit ? dlsym(kit, "UICreateCGImageFromIOSurface") : 0;
        if (!fromSurface) return 3;
        for (int large = 0; large != 2; ++large) {
            UInt w = large ? 1170 : 293, h = large ? 2532 : 633;
            id dict = objc_getClass("NSDictionary");
            void *surface, *buffer = 0;
            if (large) {
                id number = objc_getClass("NSNumber");
                id keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfacePixelFormat};
                id values[] = {[number numberWithUnsignedLong:w], [number numberWithUnsignedLong:h],
                               [number numberWithUnsignedLong:4], [number numberWithUnsignedLong:0x42475241]};
                surface = IOSurfaceCreate([dict dictionaryWithObjects:values forKeys:keys count:4]);
            } else {
                // Mercury's quarter-size snapshot uses a CoreVideo-backed BGRA surface.
                id properties = [dict dictionaryWithObject:@"PurpleGfxMem" forKey:@"IOSurfaceMemoryRegion"];
                id opts = [dict dictionaryWithObject:properties forKey:kCVPixelBufferIOSurfacePropertiesKey];
                if (CVPixelBufferCreate(0, w, h, 0x42475241, opts, &buffer)) return 7;
                surface = CVPixelBufferGetIOSurface(buffer);
            }
            if (!surface || IOSurfaceLock(surface, 0, 0)) return 4;
            UInt pitch = IOSurfaceGetBytesPerRow(surface);
            if (!IOSurfaceGetBaseAddress(surface) || pitch < w * 4) return 8;
            fill(IOSurfaceGetBaseAddress(surface), pitch, w, h);
            if (IOSurfaceUnlock(surface, 0, 0)) return 5;
            image = fromSurface(surface);
            if (!large && (status = roundtrip(image, 0))) return 20 + status;
            status = roundtrip(image, device);
            if (status) return 30 + status;
            CGImageRelease(image);
            CFRelease(buffer ? buffer : surface);
        }
        [device release];
        fflush(0);
        if (iuwp_submit_metal(output, width, height, width * 4)) return 6;
    }
    return 0;
}

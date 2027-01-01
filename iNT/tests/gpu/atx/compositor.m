// SPDX-License-Identifier: GPL-3.0-or-later
// Run the firmware compositor in process, without SpringBoard or WebKit.
#include "../../../src/guest/present.h"

typedef unsigned long UInt;
typedef struct { double x, y, width, height; } Rect;
typedef struct { UInt x, y, z, width, height, depth; } Region;
extern id MTLCreateSystemDefaultDevice(void), objc_getClass(const char *);
extern id IOSurfaceCreate(id);
extern id CAIOSurfaceCreate(id);
extern void CFRelease(id);
extern int IOSurfaceLock(id, unsigned, unsigned *), IOSurfaceUnlock(id, unsigned, unsigned *);
extern void *IOSurfaceGetBaseAddress(id);
extern UInt IOSurfaceGetBytesPerRow(id);
extern unsigned IOSurfaceGetSeed(id);
extern id kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement, kIOSurfaceBytesPerRow;
extern id kIOSurfacePixelFormat, kIOSurfaceAllocSize;
extern double CACurrentMediaTime(void);

@interface NSNumber
+ (id)numberWithInt:(int)value;
@end
@interface NSDictionary
+ (id)dictionaryWithObjects:(const id *)values forKeys:(const id *)keys count:(UInt)count;
@end
@interface MTLTextureDescriptor
+ (id)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)mip;
- (void)setUsage:(UInt)usage;
- (void)setStorageMode:(UInt)mode;
@end
@interface MetalObjects
- (id)newTextureWithDescriptor:(id)desc;
- (id)newTextureWithDescriptor:(id)desc iosurface:(id)surface plane:(UInt)index;
- (void)replaceRegion:(Region)region mipmapLevel:(UInt)level withBytes:(const void *)data bytesPerRow:(UInt)pitch;
- (void)getBytes:(void *)bytes bytesPerRow:(UInt)pitch fromRegion:(Region)region mipmapLevel:(UInt)level;
- (UInt)maxTextureWidth2D;
- (UInt)maxTextureHeight2D;
- (UInt)maxFragmentTextures;
- (UInt)maxFragmentSamplers;
- (UInt)maxColorAttachments;
- (UInt)iosurfaceReadOnlyTextureAlignmentBytes;
@end
@interface LayerObjects
+ (id)layer;
+ (id)localContext;
- (unsigned)contextId;
- (void)setContextId:(unsigned)contextId;
- (void)addSublayer:(id)layer;
+ (void)flush;
+ (void)begin;
+ (void)commit;
+ (void)setDisableActions:(_Bool)disable;
- (void)setContents:(id)surface;
- (void)setContentsChanged;
- (void)setFrame:(Rect)frame;
- (void)setBounds:(Rect)bounds;
- (void)setLayer:(id)layer;
+ (id)rendererWithMTLTexture:(id)target options:(id)opts;
- (void)beginFrameAtTime:(double)time timeStamp:(void *)stamp;
- (void)addUpdateRect:(Rect)rect;
- (void)render;
- (void)endFrame;
@end

static id descriptor(UInt width, UInt height) {
    id desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80 width:width height:height mipmapped:0];
    [desc setUsage:5]; // shader read and render target
    [desc setStorageMode:0];
    return desc;
}

static id solidSurface(int width, int height, int pitch, unsigned color) {
    id surface = IOSurfaceCreate(@{kIOSurfaceWidth:@(width), kIOSurfaceHeight:@(height),
        kIOSurfaceBytesPerElement:@4, kIOSurfacePixelFormat:@0x42475241,
        kIOSurfaceBytesPerRow:@(pitch), kIOSurfaceAllocSize:@(pitch * height)});
    if (!surface || IOSurfaceGetBytesPerRow(surface) != (UInt)pitch || IOSurfaceLock(surface, 0, 0)) return 0;
    unsigned *base = IOSurfaceGetBaseAddress(surface);
    if (base) {
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) base[y * (pitch / 4) + x] = color;
    }
    return IOSurfaceUnlock(surface, 0, 0) || !base ? 0 : surface;
}

int main(void) {
    @autoreleasepool {
        // Match a 3x WebKit page with a row pitch that is not a multiple of 256.
        enum { width = 1170, height = 2097, pitch = 4736, side = 48 };
        id device = MTLCreateSystemDefaultDevice();
        if (!device) return 1;
        UInt alignment = [device iosurfaceReadOnlyTextureAlignmentBytes];
        if (!alignment || pitch % alignment || [device maxTextureWidth2D] < width ||
            [device maxTextureHeight2D] < height || [device maxFragmentTextures] != 16 ||
            [device maxFragmentSamplers] != 16 || [device maxColorAttachments] != 1) return 2;

        Rect bounds = {0, 0, side, side};
        id target = [device newTextureWithDescriptor:descriptor(side, side)];
        if (!target) return 3;
        id renderer = [objc_getClass("CARenderer") rendererWithMTLTexture:target options:0];
        if (!renderer) return 4;
        [renderer setBounds:bounds];
        // A local context exercises hosting without a render server or Mach transport.
        id context = [objc_getClass("CAContext") localContext];
        id host = [objc_getClass("CALayerHost") layer];
        if (!host || ![context contextId]) return 5;
        const unsigned expected[] = {0xff0000ff, 0xff00ff00, 0xffff0000};
        id preview = solidSurface(side, side, side * 4, expected[0]);
        id surface = solidSurface(width, height, pitch, expected[1]);
        if (!preview || !surface) return 6;
        unsigned seed = IOSurfaceGetSeed(surface);
        id writer = [device newTextureWithDescriptor:descriptor(width, height) iosurface:surface plane:0];
        if (!writer || IOSurfaceGetSeed(surface) != seed) return 7;
        id transaction = objc_getClass("CATransaction");
        id root = [objc_getClass("CALayer") layer], layer = [objc_getClass("CALayer") layer];
        unsigned pixels[side * side] = {};
        for (unsigned pass = 0; pass < sizeof expected / sizeof *expected; ++pass) {
            [transaction begin];
            [transaction setDisableActions:1];
            if (!pass) {
                [root setFrame:bounds];
                [layer setFrame:bounds];
                [layer setContents:preview];
                CFRelease(preview);
                [context setLayer:layer];
                [host setContextId:[context contextId]];
                [host setFrame:bounds];
                [root addSublayer:host];
                [renderer setLayer:root];
            } else if (pass == 1) {
                // Replace the preview with a QuartzCore wrapper that can cache its Metal view.
                id contents = CAIOSurfaceCreate(surface);
                if (!contents) return 8;
                [layer setContents:contents];
                CFRelease(contents);
            } else {
                // Keep the layer and backing. Only the writer changes the generation.
                static unsigned data[width * height];
                for (unsigned i = 0; i < width * height; ++i) data[i] = expected[pass];
                [writer replaceRegion:(Region){0,0,0,width,height,1} mipmapLevel:0
                            withBytes:data bytesPerRow:width * 4];
                ++seed;
                if (IOSurfaceGetSeed(surface) != seed) return 9;
                [layer setContentsChanged];
            }
            [transaction commit];
            [transaction flush];
            [renderer beginFrameAtTime:CACurrentMediaTime() timeStamp:0];
            [renderer addUpdateRect:bounds];
            [renderer render];
            [renderer endFrame];
            [target getBytes:pixels bytesPerRow:side * 4 fromRegion:(Region){0,0,0,side,side,1} mipmapLevel:0];
            if (IOSurfaceGetSeed(surface) != seed) return 10;
            if (pixels[side / 2 * side + side / 2] != expected[pass]) return 11;
        }
        CFRelease(surface);
        return iuwp_submit_frame(pixels, side, side, side * 4);
    }
}

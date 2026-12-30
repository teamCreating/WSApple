// SPDX-License-Identifier: GPL-3.0-or-later
// Real 24C69 PosterBoard, without launchd, SpringBoard or a system session.
#include "../../../src/guest/present.h"
#include <stdint.h>

typedef unsigned long UInt;
typedef struct { double x, y, width, height; } Rect;
typedef struct { double a, b, c, d, tx, ty; } AffineTransform;
extern id MTLCreateSystemDefaultDevice(void);
extern id objc_getClass(const char *);
extern void *dlopen(const char *, int);
extern int printf(const char *, ...), fflush(void *);
extern void CFRelease(const void *);
extern void *CGColorSpaceCreateDeviceRGB(void);
extern void CGColorSpaceRelease(void *);
extern void *CGBitmapContextCreate(void *, UInt, UInt, UInt, UInt, void *, unsigned);
extern void CGContextRelease(void *), CGContextDrawImage(void *, Rect, void *);
extern UInt CGImageGetWidth(void *), CGImageGetHeight(void *);
extern void CGImageRelease(void *);
extern id kCGImagePropertyASTCPreTwiddle;
extern void *CGImageDestinationCreateWithData(id, id, UInt, id);
extern void CGImageDestinationAddImage(void *, void *, id);
extern _Bool CGImageDestinationFinalize(void *);
extern void *CGImageSourceCreateWithData(id, id), *CGImageSourceCreateImageAtIndex(void *, UInt, id);

@interface Preview
+ (id)new;
+ (id)alloc;
+ (id)data;
+ (id)dictionaryWithObject:(id)value forKey:(id)key;
+ (id)numberWithBool:(_Bool)value;
+ (id)defaultFormat;
+ (id)redColor;
+ (id)greenColor;
+ (id)blueColor;
+ (id)yellowColor;
+ (id)magentaColor;
+ (void)flush;
- (id)initWithFrame:(Rect)frame;
- (id)layer;
- (void)setContentsScale:(double)scale;
- (void)setAffineTransform:(AffineTransform)transform;
- (void)setFrame:(Rect)frame;
- (void)setBackgroundColor:(id)color;
- (void)addSubview:(id)view;
- (id)_imageForView:(id)view;
- (double)scale;
- (void *)CGImage;
- (id)typeIdentifier;
- (_Bool)isEqualToString:(id)string;
- (void)release;
@end

enum { width = 48, height = 24, maxScale = 3 };
static uint32_t pixels[width * height * maxScale * maxScale];

static id view(Rect frame, id color) {
    id v = [[objc_getClass("UIView") alloc] initWithFrame:frame];
    [v setBackgroundColor:color];
    return v;
}

// Asymmetric corners expose cropping, flips and a misplaced origin. Cover
// the quadrant junction so the center sample is clear of color boundaries.
static id pattern(void) {
    id colors = objc_getClass("UIColor");
    id root = view((Rect){0, 0, width, height}, [colors redColor]);
    const Rect frames[] = {{24,0,24,12}, {0,12,24,12}, {24,12,24,12}, {16,8,16,8}};
    id fills[] = {[colors greenColor], [colors blueColor], [colors yellowColor], [colors magentaColor]};
    for (unsigned i = 0; i < 4; ++i) {
        id child = view(frames[i], fills[i]);
        [root addSubview:child];
        [child release];
    }
    return root;
}

static int check(void *image, unsigned scale, const char *stage) {
    if (!image) {
        printf("poster %ux %s missing image\n", scale, stage);
        return 0;
    }
    UInt w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    if (w != width * scale || h != height * scale) {
        printf("poster %ux %s wrong size %lux%lu\n", scale, stage, w, h);
        return 0;
    }
    __builtin_memset(pixels, 0, sizeof pixels);
    void *rgb = CGColorSpaceCreateDeviceRGB();
    void *ctx = CGBitmapContextCreate(pixels, w, h, 8, w * 4, rgb, 0x2002);
    CGColorSpaceRelease(rgb);
    if (!ctx) return 0;
    CGContextDrawImage(ctx, (Rect){0, 0, w, h}, image);
    CGContextRelease(ctx);
    const UInt left = 2, right = w - 3, top = 2 * w, bottom = (h - 3) * w;
    const UInt points[] = {top + left, top + right, bottom + left, bottom + right, (h / 2) * w + w / 2};
    const uint32_t expected[] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffff00, 0xffff00ff};
    int valid = 1;
    printf("poster %ux %s %lux%lu", scale, stage, w, h);
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t value = pixels[points[i]];
        printf(" %08x", value);
        if ((value ^ expected[i]) & 0xf0f0f0f0) valid = 0;
    }
    // Every color in the pattern has at least one bright channel. Check
    // the whole image as well, so even a single missing border is visible.
    UInt covered = 0;
    for (UInt i = 0; i < w * h; ++i) {
        uint32_t p = pixels[i];
        if ((p >> 24) >= 240 && (p & 0xc0c0c0)) ++covered;
    }
    printf(" covered=%lu/%lu\n", covered, w * h);
    return valid && covered == w * h;
}

static void *decodePreview(void *image, id type) {
    id data = [objc_getClass("NSMutableData") data];
    void *dst = CGImageDestinationCreateWithData(data, type, 1, 0);
    if (!dst) return 0;
    id yes = [objc_getClass("NSNumber") numberWithBool:1];
    id opts = [objc_getClass("NSDictionary") dictionaryWithObject:yes forKey:kCGImagePropertyASTCPreTwiddle];
    CGImageDestinationAddImage(dst, image, opts);
    int ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    if (!ok) return 0;
    void *source = CGImageSourceCreateWithData(data, 0);
    if (!source) return 0;
    void *decoded = CGImageSourceCreateImageAtIndex(source, 0, 0);
    CFRelease(source);
    return decoded;
}

int main(void) {
    @autoreleasepool {
#ifdef IUWP_CPU_PREVIEW
        const _Bool cpu = 1;
#else
        const _Bool cpu = 0;
#endif
        id device = MTLCreateSystemDefaultDevice();
        if (cpu ? device != 0 : !device) return 1;
        if (cpu) {
            printf("poster CPU device=nil\n");
            fflush(0);
        }
        if (!dlopen("/System/Library/PrivateFrameworks/UIKitCore.framework/UIKitCore", 2) ||
            !dlopen("/System/Library/PrivateFrameworks/PosterBoard.framework/PosterBoard", 1) ||
            !dlopen("/System/Library/PrivateFrameworks/PosterUIFoundation.framework/PosterUIFoundation", 1)) return 2;
        id type = cpu ? 0 : [[objc_getClass("PUIImageOnDiskFormat") defaultFormat] typeIdentifier];
        id builder = [objc_getClass("PBFHomeScreenPreviewImageBuilder") new];
        if ((!cpu && ![type isEqualToString:@"com.apple.atx"]) || !builder) return 3;
        int failures = 0;
        for (unsigned scale = 1; scale <= maxScale; ++scale) {
            id root = pattern();
            // Match the 24C69 caller of _imageForView:. contentsScale sets
            // the output resolution. The layer transform scales its geometry.
            id layer = [root layer];
            [layer setContentsScale:scale];
            [layer setAffineTransform:(AffineTransform){scale, 0, 0, scale, 0, 0}];
            [layer setFrame:(Rect){0, 0, width * scale, height * scale}];
            [objc_getClass("CATransaction") flush];
            id preview = [builder _imageForView:root];
            if ([preview scale] != scale) {
                printf("poster %ux wrong UIImage scale %g\n", scale, [preview scale]);
                failures |= 4;
            }
            void *image = [preview CGImage];
            if (!check(image, scale, "UIKit")) failures |= 1;
            // The standalone CPU case verifies the view itself. The Metal
            // case also exercises ATX and presents the decoded pixels.
            if (!cpu) {
                void *decoded = image ? decodePreview(image, type) : 0;
                if (!check(decoded, scale, "ATX")) failures |= 2;
                if (decoded) CGImageRelease(decoded);
            }
            [root release];
            fflush(0);
        }
        [builder release];
        [device release];
        if (failures) return 10 + failures;
        if (!cpu && iuwp_submit_metal(pixels, width * maxScale, height * maxScale, width * maxScale * 4)) return 4;
    }
    return 0;
}

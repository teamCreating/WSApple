// Exercise the system framework with no direct link to the renderer or transport.
#include <stdint.h>
typedef unsigned long UInt;
typedef struct { double r, g, b, a; } Color;
typedef struct { UInt x, y, z, width, height, depth; } Region;
extern id MTLCreateSystemDefaultDevice(void);
extern long write(int, const void *, UInt);
extern void *memset(void *, int, UInt);

@interface MTLHeapDescriptor
+ (id)new;
@property UInt size, storageMode;
@end
@interface MTLTextureDescriptor
+ (instancetype)texture2DDescriptorWithPixelFormat:(UInt)format width:(UInt)w height:(UInt)h mipmapped:(_Bool)m;
@property UInt storageMode, usage, pixelFormat;
@end
@interface ColorAttachment
@property(retain) id texture;
@property UInt loadAction, storeAction;
@property Color clearColor;
@end
@interface MTLRenderPassDescriptor
+ (instancetype)renderPassDescriptor;
- (id)colorAttachments;
- (ColorAttachment *)objectAtIndexedSubscript:(UInt)index;
@end
@protocol MetalObjects
- (UInt)registryID;
- (id)newCommandQueue;
- (id)newCommandQueueWithMaxCommandBufferCount:(UInt)count;
- (id)newTextureWithDescriptor:(MTLTextureDescriptor *)desc;
- (id)newBufferWithBytes:(const void *)bytes length:(UInt)length options:(UInt)options;
- (id)newBufferWithLength:(UInt)length options:(UInt)options;
- (id)newHeapWithDescriptor:(MTLHeapDescriptor *)desc;
- (UInt)usedSize;
- (UInt)heapOffset;
- (void *)contents;
- (id)commandBuffer;
- (id)commandBufferWithDescriptor:(id)descriptor;
- (id)commandBufferWithUnretainedReferences;
- (id)blitCommandEncoder;
- (void)synchronizeResource:(id)resource;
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
    [heap release];
    return 0;
}

enum { width = 37, height = 19, pitch = width + 3 };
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

int main(void) {
    @autoreleasepool {
        id device = MTLCreateSystemDefaultDevice();
        if (!device || ![device registryID]) return 1;
        int error = buffers(device);
        if (error) return error;
        id queue = [device newCommandQueueWithMaxCommandBufferCount:8];
        id described = [queue commandBufferWithDescriptor:0];
        id unretained = [queue commandBufferWithUnretainedReferences];
        id blit = [described blitCommandEncoder];
        if (described || !unretained) return 9;
        id ordinary = [queue commandBuffer];
        blit = [ordinary blitCommandEncoder];
        if (!ordinary || !blit) return 16;
        [blit synchronizeResource:device];
        [blit endEncoding];
        [ordinary commit];
        [ordinary waitUntilCompleted];
        if ([ordinary status] != 4) return 15;
        MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:80
            width:width height:height mipmapped:0];
        desc.storageMode = 0;
        desc.usage = 4;
        id texture = [device newTextureWithDescriptor:desc];
        if (!texture || !queue) return 2;
        desc.pixelFormat = 70;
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
        [texture release];
        [queue release];
        [device release];
    }
    static const char message[] = "Metal pass readback verified\n";
    write(1, message, sizeof message - 1);
    return 0;
}

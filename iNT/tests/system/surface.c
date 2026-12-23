// Use the original IOSurface client to allocate and access a padded BGRA row.
typedef unsigned long size_t;
typedef const void *Ref;
extern Ref kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceBytesPerElement;
extern const char kCFTypeDictionaryKeyCallBacks[], kCFTypeDictionaryValueCallBacks[];
extern Ref CFNumberCreate(Ref, long, Ref);
extern Ref CFDictionaryCreate(Ref, Ref *, Ref *, long, Ref, Ref);
extern void CFRelease(Ref);
extern Ref IOSurfaceCreate(Ref);
extern size_t IOSurfaceGetWidth(Ref), IOSurfaceGetHeight(Ref), IOSurfaceGetBytesPerRow(Ref);
extern unsigned char *IOSurfaceGetBaseAddress(Ref);
extern int IOSurfaceLock(Ref, unsigned, unsigned *), IOSurfaceUnlock(Ref, unsigned, unsigned *);

int main(void) {
    Ref keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceBytesPerElement};
    int values[] = {17, 3, 0x42475241, 4};
    Ref numbers[4];
    for (int i = 0; i < 4; ++i) numbers[i] = CFNumberCreate(0, 3, &values[i]); // kCFNumberSInt32Type
    Ref dict = CFDictionaryCreate(0, keys, numbers, 4, kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    Ref surface = IOSurfaceCreate(dict);
    CFRelease(dict);
    for (int i = 0; i < 4; ++i) CFRelease(numbers[i]);
    if (!surface) return 1;
    size_t stride = IOSurfaceGetBytesPerRow(surface);
    if (IOSurfaceGetWidth(surface) != 17 || IOSurfaceGetHeight(surface) != 3 || stride < 68) return 2;
    if (IOSurfaceLock(surface, 0, 0)) return 3;
    unsigned char *base = IOSurfaceGetBaseAddress(surface);
    if (!base) return 4;
    base[2 * stride + 67] = 0xa5;
    if (IOSurfaceUnlock(surface, 0, 0) || IOSurfaceLock(surface, 1, 0)) return 5;
    if (IOSurfaceGetBaseAddress(surface)[2 * stride + 67] != 0xa5) return 6;
    if (IOSurfaceUnlock(surface, 1, 0)) return 7;
    CFRelease(surface);
    return 0;
}

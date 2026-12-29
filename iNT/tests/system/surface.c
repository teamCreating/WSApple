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
extern Ref kIOSurfaceAllocSize, kIOSurfacePlaneInfo, kIOSurfacePlaneWidth, kIOSurfacePlaneHeight;
extern Ref kIOSurfacePlaneOffset, kIOSurfacePlaneBytesPerElement, kIOSurfacePlaneSize, kIOSurfacePlaneBytesPerRow;
extern const char kCFTypeArrayCallBacks[];
extern Ref CFArrayCreate(Ref, Ref *, long, Ref);
extern size_t IOSurfaceGetPlaneCount(Ref), IOSurfaceGetBytesPerRowOfPlane(Ref, size_t);
extern size_t IOSurfaceGetWidthOfPlane(Ref, size_t), IOSurfaceGetHeightOfPlane(Ref, size_t);
extern size_t IOSurfaceGetOffsetOfPlane(Ref, size_t), IOSurfaceGetSizeOfPlane(Ref, size_t);
extern size_t IOSurfaceGetBytesPerElementOfPlane(Ref, size_t);
extern unsigned char *IOSurfaceGetBaseAddressOfPlane(Ref, size_t);

static Ref properties(Ref *keys, int *values, int count, Ref planes) {
    Ref numbers[7];
    for (int i = 0; i < count; ++i) numbers[i] = CFNumberCreate(0, 3, &values[i]);
    numbers[count] = planes;
    Ref dict = CFDictionaryCreate(0, keys, numbers, count + !!planes,
                                  kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    for (int i = 0; i < count; ++i) CFRelease(numbers[i]);
    return dict;
}

static int checkPlanes(int bytes) {
    int pitch = 128 * bytes, luma = pitch * 96;
    Ref fields[] = {kIOSurfacePlaneWidth, kIOSurfacePlaneHeight, kIOSurfacePlaneOffset,
                    kIOSurfacePlaneBytesPerElement, kIOSurfacePlaneSize, kIOSurfacePlaneBytesPerRow};
    Ref pair[] = {properties(fields, (int[]){128, 96, 0, bytes, luma, pitch}, 6, 0),
                  properties(fields, (int[]){64, 48, luma, 2 * bytes, luma / 2, pitch}, 6, 0)};
    Ref planes = CFArrayCreate(0, pair, 2, kCFTypeArrayCallBacks);
    CFRelease(pair[0]);
    CFRelease(pair[1]);
    Ref keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceAllocSize, kIOSurfacePlaneInfo};
    int values[] = {128, 96, bytes == 2 ? 'xf20' : '420f', luma + luma / 2};
    Ref dict = properties(keys, values, 4, planes);
    CFRelease(planes);
    Ref surface = IOSurfaceCreate(dict);
    CFRelease(dict);
    if (!surface || IOSurfaceGetPlaneCount(surface) != 2 || IOSurfaceLock(surface, 0, 0)) return 10;
    unsigned char *base = IOSurfaceGetBaseAddress(surface);
    if (!base) return 11;
    for (size_t i = 0; i < 2; ++i) {
        unsigned char *p = IOSurfaceGetBaseAddressOfPlane(surface, i);
        if (p != base + i * luma || IOSurfaceGetOffsetOfPlane(surface, i) != i * luma ||
            IOSurfaceGetWidthOfPlane(surface, i) != (128u >> i) ||
            IOSurfaceGetHeightOfPlane(surface, i) != (96u >> i) ||
            IOSurfaceGetBytesPerElementOfPlane(surface, i) != ((size_t)bytes << i) ||
            IOSurfaceGetBytesPerRowOfPlane(surface, i) != (size_t)pitch ||
            IOSurfaceGetSizeOfPlane(surface, i) != ((size_t)luma >> i)) return 12;
        p[(luma >> i) - 1] = 0x5a + i;
    }
    if (IOSurfaceUnlock(surface, 0, 0) || IOSurfaceLock(surface, 1, 0)) return 13;
    base = IOSurfaceGetBaseAddress(surface);
    if (base[luma - 1] != 0x5a || base[luma + luma / 2 - 1] != 0x5b) return 14;
    if (IOSurfaceUnlock(surface, 1, 0)) return 15;
    CFRelease(surface);
    return 0;
}

int main(void) {
    Ref keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceBytesPerElement};
    int values[] = {17, 3, 0x42475241, 4};
    Ref dict = properties(keys, values, 4, 0);
    Ref surface = IOSurfaceCreate(dict);
    CFRelease(dict);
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
    int status = checkPlanes(1);
    return status ? status : checkPlanes(2);
}

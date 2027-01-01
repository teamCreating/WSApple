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

extern Ref kIOSurfaceColorSpace;
extern void IOSurfaceSetValue(Ref, Ref, Ref), IOSurfaceRemoveValue(Ref, Ref);
extern Ref IOSurfaceCopyValue(Ref, Ref);
extern unsigned char CFEqual(Ref, Ref);
extern void IOSurfaceInitDetachModeCode(Ref), IOSurfaceSetDetachModeCode(Ref, size_t, size_t);
extern size_t IOSurfaceGetDetachModeCode(Ref);
extern int IOSurfaceSetYCbCrMatrix(Ref, unsigned), IOSurfaceGetYCbCrMatrix(Ref, unsigned *);
extern int IOSurfaceSetBulkAttachments2(Ref, const void *, size_t, size_t);
extern int IOSurfaceGetBulkAttachments(Ref, void *, size_t *);
extern Ref IOSurfaceQueryTransactionList(Ref, size_t, size_t, unsigned);

// Exercise 24C69's real IOSurface client without launching Safari or booting
// services. The numeric payload is synthetic, matching the 56-byte SetValue
// request shape observed for WebKit GPU's wide-gamut page backing.
static int checkPageAttachments(void) {
    Ref keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceBytesPerElement};
    int values[] = {1170, 2097, 'w30r', 4};
    Ref dict = properties(keys, values, 4, 0);
    Ref surface = IOSurfaceCreate(dict);
    CFRelease(dict);
    if (!surface) return 31;
    for (int i = 1; i <= 2; ++i) {
        Ref value = CFNumberCreate(0, 3, &i);
        IOSurfaceSetValue(surface, kIOSurfaceColorSpace, value);
        Ref copy = IOSurfaceCopyValue(surface, kIOSurfaceColorSpace);
        if (!copy || !CFEqual(copy, value)) return 31 + i;
        CFRelease(copy);
        CFRelease(value);
    }
    IOSurfaceRemoveValue(surface, kIOSurfaceColorSpace);
    if (IOSurfaceCopyValue(surface, kIOSurfaceColorSpace)) return 34;
    IOSurfaceInitDetachModeCode(surface);
    size_t original = IOSurfaceGetDetachModeCode(surface);
    IOSurfaceSetDetachModeCode(surface, 0xff, 0x1234);
    if (IOSurfaceGetDetachModeCode(surface) != ((original & ~255ul) | 0x34)) return 35;
    unsigned matrix = 0;
    if (IOSurfaceSetYCbCrMatrix(surface, 2) || IOSurfaceGetYCbCrMatrix(surface, &matrix) || matrix != 2) return 36;
    unsigned char fields[132] = {0}, copy[132] = {0};
    size_t length = sizeof copy;
    fields[58] = 3;
    fields[59] = 4;
    if (IOSurfaceSetBulkAttachments2(surface, fields, sizeof fields, 1ul << 6) ||
        IOSurfaceGetBulkAttachments(surface, copy, &length) || copy[58] != 2 || copy[59] != 4) return 37;
    Ref list = IOSurfaceQueryTransactionList(surface, 1, 0, 0);
    if (!list) return 38;
    CFRelease(list);
    CFRelease(surface);
    return 0;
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

extern Ref kCVPixelBufferIOSurfacePropertiesKey, kIOSurfacePurgeWhenNotInUse, kCFBooleanTrue;
extern int CVPixelBufferCreate(Ref, size_t, size_t, unsigned, Ref, Ref *);
extern Ref CVPixelBufferGetIOSurface(Ref);
extern int CVPixelBufferLockBaseAddress(Ref, unsigned long), CVPixelBufferUnlockBaseAddress(Ref, unsigned long);
extern unsigned char *CVPixelBufferGetBaseAddressOfPlane(Ref, size_t);
extern size_t CVPixelBufferGetBytesPerRowOfPlane(Ref, size_t);
extern unsigned IOSurfaceGetSubsampling(Ref);
extern size_t IOSurfaceGetNumberOfComponentsOfPlane(Ref, size_t);
extern unsigned IOSurfaceGetNameOfComponentOfPlane(Ref, size_t, size_t);
extern unsigned IOSurfaceGetBitDepthOfComponentOfPlane(Ref, size_t, size_t);
extern unsigned IOSurfaceGetRangeOfComponentOfPlane(Ref, size_t, size_t);

// Exercise the nested dictionaries and reused Boolean emitted by CoreVideo.
// The 84x84 icon uses 88 rows of storage. Plane one must not start at row 84.
static int checkVideo(unsigned bytes) {
    Ref props = CFDictionaryCreate(0, &kIOSurfacePurgeWhenNotInUse, &kCFBooleanTrue, 1,
                                   kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    Ref attrs = CFDictionaryCreate(0, &kCVPixelBufferIOSurfacePropertiesKey, &props, 1,
                                   kCFTypeDictionaryKeyCallBacks, kCFTypeDictionaryValueCallBacks);
    Ref buffer = 0;
    int result = CVPixelBufferCreate(0, 84, 84, bytes == 2 ? 'xf20' : '420f', attrs, &buffer);
    CFRelease(attrs);
    CFRelease(props);
    if (result || !buffer) return 20;
    Ref surface = CVPixelBufferGetIOSurface(buffer);
    if (!surface || IOSurfaceGetPlaneCount(surface) != 2 || IOSurfaceGetSubsampling(surface) != 3) return 21;
    if (CVPixelBufferLockBaseAddress(buffer, 0)) return 22;
    unsigned char *base = IOSurfaceGetBaseAddress(surface);
    size_t pitch = bytes == 2 ? 192 : 128;
    for (unsigned i = 0; i < 2; ++i) {
        unsigned char *p = CVPixelBufferGetBaseAddressOfPlane(buffer, i);
        if (!base || p != base + 512 + i * 88 * pitch || CVPixelBufferGetBytesPerRowOfPlane(buffer, i) != pitch ||
            IOSurfaceGetSizeOfPlane(surface, i) != pitch * (88 >> i) ||
            IOSurfaceGetHeightOfPlane(surface, i) != (84 >> i) ||
            IOSurfaceGetNumberOfComponentsOfPlane(surface, i) != i + 1) return 23;
        for (unsigned c = 0; c <= i; ++c) {
            if (IOSurfaceGetNameOfComponentOfPlane(surface, i, c) != (i ? 7 - c : 5) ||
                IOSurfaceGetRangeOfComponentOfPlane(surface, i, c) != 1 ||
                IOSurfaceGetBitDepthOfComponentOfPlane(surface, i, c) != (bytes == 2 ? 10 : 8)) return 24;
        }
        p[pitch * (84 >> i) - 1] = 0xa0 + i;
    }
    if (CVPixelBufferUnlockBaseAddress(buffer, 0) || CVPixelBufferLockBaseAddress(buffer, 1)) return 25;
    for (unsigned i = 0; i < 2; ++i)
        if (IOSurfaceGetBaseAddressOfPlane(surface, i)[pitch * (84 >> i) - 1] != 0xa0 + i) return 26;
    if (CVPixelBufferUnlockBaseAddress(buffer, 1)) return 27;
    CFRelease(buffer);
    return 0;
}

typedef struct { double x, y, width, height; } Rect;
extern Ref CGColorSpaceCreateDeviceRGB(void);
extern void CGColorSpaceRelease(Ref);
extern Ref CGIOSurfaceContextCreate(Ref, size_t, size_t, size_t, size_t, Ref, unsigned);
extern void CGContextSetRGBFillColor(Ref, double, double, double, double);
extern void CGContextFillRect(Ref, Rect), CGContextFlush(Ref), CGContextRelease(Ref);

// A successful allocation and lock do not guarantee a usable drawing context.
// Have the stock guest renderer draw into a padded SDR page, then verify the
// two ends of its actual rows through a separate read lock.
static int checkPageDrawing(void) {
    enum { width = 1170, height = 2097, littleEndian32 = 2 << 12, skipFirst = 6 };
    Ref keys[] = {kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfacePixelFormat, kIOSurfaceBytesPerElement};
    int values[] = {width, height, 'BGRA', 4};
    Ref dict = properties(keys, values, 4, 0);
    Ref surface = IOSurfaceCreate(dict);
    CFRelease(dict);
    if (!surface) return 41;
    Ref space = CGColorSpaceCreateDeviceRGB();
    if (!space) return 42;
    Ref context = CGIOSurfaceContextCreate(surface, width, height, 8, 32, space, littleEndian32 | skipFirst);
    CGColorSpaceRelease(space);
    if (!context) return 43;
    CGContextSetRGBFillColor(context, 1, 0, 0, 1);
    CGContextFillRect(context, (Rect){0, 0, width, height});
    CGContextFlush(context);
    CGContextRelease(context);
    if (IOSurfaceLock(surface, 1, 0)) return 44;
    const unsigned char *base = IOSurfaceGetBaseAddress(surface);
    size_t stride = IOSurfaceGetBytesPerRow(surface);
    if (!base || stride < width * 4) return 45;
    for (unsigned y = 0; y < height; ++y) {
        const unsigned *row = (const unsigned *)(base + y * stride);
        if ((row[0] & 0xffffff) != 0xff0000 || (row[width - 1] & 0xffffff) != 0xff0000) return 46;
    }
    if (IOSurfaceUnlock(surface, 1, 0)) return 47;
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
    int attachments = checkPageAttachments();
    if (attachments) return attachments;
    int drawing = checkPageDrawing();
    if (drawing) return drawing;
    for (unsigned bytes = 1; bytes <= 2; ++bytes) {
        int status = checkPlanes(bytes);
        if (!status) status = checkVideo(bytes);
        if (status) return status;
    }
    return 0;
}

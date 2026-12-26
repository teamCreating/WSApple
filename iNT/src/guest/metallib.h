// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

// MTLB sections are little-endian and their tag payloads can be unaligned.
static inline uint16_t metal16(const uint8_t *p) {
    uint16_t n;
    __builtin_memcpy(&n, p, sizeof n);
    return n;
}
static inline uint32_t metal32(const uint8_t *p) {
    uint32_t n;
    __builtin_memcpy(&n, p, sizeof n);
    return n;
}
static inline uint64_t metal64(const uint8_t *p) {
    uint64_t n;
    __builtin_memcpy(&n, p, sizeof n);
    return n;
}
typedef struct { const uint8_t *data; size_t size; } MetalSpan;
static inline size_t metalMetadataSize(const uint8_t *p, size_t size) {
    if (size < 88) return 0;
    uint64_t off = metal64(p + 40), n = metal64(p + 48);
    return off >= 88 && off <= size && n <= size - off ? off + n : 0;
}
static inline MetalSpan metalTag(MetalSpan tags, const char *tag) {
    while (tags.size >= 6) {
        if (!__builtin_memcmp(tags.data, "ENDT", 4)) break;
        size_t n = metal16(tags.data + 4);
        if (n > tags.size - 6) break;
        if (!__builtin_memcmp(tags.data, tag, 4)) return (MetalSpan){tags.data + 6, n};
        tags.data += 6 + n;
        tags.size -= 6 + n;
    }
    return (MetalSpan){0};
}
static inline MetalSpan metalConstants(const uint8_t *p, size_t size, const char *name, size_t length) {
    MetalSpan none = {0};
    if (!p || !metalMetadataSize(p, size)) return none;
    uint64_t pos = metal64(p + 24), end = metal64(p + 40), bytes = metal64(p + 48);
    if (pos < 88 || pos > end - 4) return none;
    uint32_t count = metal32(p + pos);
    pos += 4;
    for (uint32_t i = 0; i < count && end - pos >= 4; ++i) {
        size_t n = metal32(p + pos);
        if (n < 4 || n > end - pos) return none;
        MetalSpan tags = {p + pos + 4, n - 4};
        pos += n;
        MetalSpan label = metalTag(tags, "NAME");
        if (label.size != length + 1 || label.data[length] || __builtin_memcmp(label.data, name, length)) continue;
        MetalSpan offsets = metalTag(tags, "OFFT");
        if (offsets.size < 8) return none;
        uint64_t off = metal64(offsets.data);
        if (off > bytes || bytes - off < 4) return none;
        const uint8_t *group = p + end + off;
        size_t groupSize = metal32(group);
        if (groupSize < 4 || groupSize > bytes - off) return none;
        return metalTag((MetalSpan){group + 4, groupSize - 4}, "CNST");
    }
    return none;
}
static inline int metalConstantIndex(MetalSpan constants, const char *name, size_t length, unsigned type) {
    if (constants.size < 2 || !name || !length) return -1;
    unsigned count = metal16(constants.data);
    const uint8_t *p = constants.data + 2, *end = constants.data + constants.size;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *start = p;
        while (p < end && *p) ++p;
        if (end - p < 5) return -1;
        if ((size_t)(p - start) == length && !__builtin_memcmp(start, name, length))
            return p[1] == type ? (int)metal16(p + 2) : -2;
        p += 5;
    }
    return -1;
}

static inline uint32_t metalBigEndian32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// Universal system libraries contain both AIR64 and device-specific GPU
// binaries. Only send the portable AIR slice to the Vulkan translator.
static inline const void *metalLibrarySlice(const void *bytes, size_t *length) {
    const uint8_t *p = (const uint8_t *)bytes;
    if (!p || *length < 4) return NULL;
    if (metalBigEndian32(p) == 0x4d544c42) return p; // MTLB
    if (*length < 8 || metalBigEndian32(p) != 0xcafebabe) return NULL;
    uint32_t count = metalBigEndian32(p + 4);
    if (count > (*length - 8) / 20) return NULL;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *arch = p + 8 + i * 20;
        if (metalBigEndian32(arch) != 0x01000017) continue; // CPU_TYPE_AIR64
        size_t offset = metalBigEndian32(arch + 8), size = metalBigEndian32(arch + 12);
        if (offset < 8 + (size_t)count * 20 || offset > *length || size < 4 ||
            size > *length - offset || metalBigEndian32(p + offset) != 0x4d544c42) return NULL;
        *length = size;
        return p + offset;
    }
    return NULL;
}

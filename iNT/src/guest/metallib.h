// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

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

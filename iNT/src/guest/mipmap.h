// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

typedef struct { unsigned long width, height, depth, offset, pitch, image; } TextureLevel;

// Box filter one linear UNorm level. Partition odd extents so the final
// row/column contributes, and never mix adjacent array layers or cube faces.
static inline void metalDownsample(uint8_t *base, TextureLevel src, TextureLevel dst,
                                   unsigned texel, unsigned component) {
    for (unsigned z = 0; z < dst.depth; ++z)
    for (unsigned y = 0; y < dst.height; ++y)
    for (unsigned x = 0; x < dst.width; ++x) {
        unsigned x0 = x * src.width / dst.width, x1 = (x + 1) * src.width / dst.width;
        unsigned y0 = y * src.height / dst.height, y1 = (y + 1) * src.height / dst.height;
        unsigned z0 = z * src.depth / dst.depth, z1 = (z + 1) * src.depth / dst.depth;
        unsigned count = (x1 - x0) * (y1 - y0) * (z1 - z0);
        unsigned sum[4] = {0};
        for (unsigned k = z0; k < z1; ++k)
        for (unsigned j = y0; j < y1; ++j)
        for (unsigned i = x0; i < x1; ++i) {
            const uint8_t *p = base + src.offset + k * src.image + j * src.pitch + i * texel;
            if (component == 2) sum[0] += p[0] | (p[1] << 8);
            else for (unsigned c = 0; c < texel; ++c) sum[c] += p[c];
        }
        uint8_t *out = base + dst.offset + z * dst.image + y * dst.pitch + x * texel;
        for (unsigned c = 0; c < texel; c += component) {
            unsigned value = (sum[c] + count / 2) / count;
            out[c] = (uint8_t)value;
            if (component == 2) out[c + 1] = (uint8_t)(value >> 8);
        }
    }
}

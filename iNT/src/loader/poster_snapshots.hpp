#pragma once
#include "cache.hpp"
#include <bcrypt.h>

namespace iuwp {
// 24C69 equivalents of the snapshot compatibility paths in iDroid's
// tools/fwprep/cache.go. Only materialize private RX pages on first use.
// Do not write the file, its shared mapping or a different cache build.
struct PosterSnapshots {
    static constexpr std::array<uint8_t, 16> phone{
        0x99,0x83,0x47,0x70,0xa6,0x2c,0x3b,0x37,0x8a,0xa4,0xe4,0x18,0xcd,0xd0,0xed,0x4b};
    static constexpr uint64_t gamut = 0x1a8d589fc; // _FBSSnapshot, kCASnapshotFormatWideGamut
    static constexpr uint64_t format = 0x1b48a8718; // +[PUIImageOnDiskFormat defaultFormat]
    static constexpr uint64_t png = 0x1b4904548; // +[PUIImageOnDiskFormat png]
    static constexpr uint64_t preview = 0x21f7971a0; // PBFHomeScreenPreviewImageBuilder _imageForView:
    bool enabled = false, software = false, bitmapPreview = false;
    using Page = std::array<uint8_t, kPage>;

    bool needsCopy(uint64_t base) const {
        return (enabled && (base == round_down(gamut) || (software && base == round_down(format)))) ||
               (bitmapPreview && base == round_down(preview));
    }
    // Without a Metal device the original options dictionary would contain
    // a nil command queue. Reuse the method's scale, pixel bounds, retained
    // view and return path. Only replace its Metal rendering block.
    static constexpr auto drawLayer() {
        std::array<uint32_t, 27> code{};
        size_t n = 0;
        auto address = [&](uint32_t reg, uint64_t target) {
            // ARM64 ADRP always uses 4 KiB, irrespective of VM page size.
            auto delta = uint32_t((target >> 12) - ((preview + n * 4) >> 12)) & 0x1fffff;
            code[n++] = 0x90000000 | ((delta & 3) << 29) | ((delta >> 2) << 5) | reg;
            code[n++] = 0x91000000 | (uint32_t(target & 4095) << 10) | (reg << 5) | reg;
        };
        auto uikit = [&](uint64_t target) {
            address(16, target);
            code[n++] = 0xd63f0200; // blr x16
        };
        auto branch = [&](uint64_t target, bool link = true) {
            auto offset = uint32_t((target - (preview + n * 4)) / 4) & 0x03ffffff;
            code[n++] = (link ? 0x94000000 : 0x14000000) | offset;
        };
        code[n++] = 0x1e681920; // fdiv d0, d9, d8
        code[n++] = 0x1e681941; // fdiv d1, d10, d8
        code[n++] = 0x1e604102; // fmov d2, d8
        code[n++] = 0x52800000; // mov w0, #0
        uikit(0x184b2f188); // UIGraphicsBeginImageContextWithOptions
        uikit(0x18483e54c); // UIGraphicsGetCurrentContext
        code[n++] = 0xaa0003f3; // mov x19, x0
        code[n++] = 0xaa1803e0; // mov x0, x24
        branch(0x220001b40); // layer
        code[n++] = 0xaa1303e2; // mov x2, x19
        address(1, 0x1f636f1d0); // renderInContext:
        branch(0x220000800); // objc_msgSend
        uikit(0x184b2f190); // UIGraphicsGetImageFromCurrentImageContext
        branch(0x220101260); // objc_claimAutoreleasedReturnValue
        code[n++] = 0xaa0003fc; // mov x28, x0
        uikit(0x18499836c); // UIGraphicsEndImageContext
        branch(0x2200f6ba0); // objc_release_x24
        branch(0x21f7973e4, false); // shared stack check and return
        return code;
    }
    static bool matches(Page& page, std::string_view sha256) {
        uint8_t digest[32];
        if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, page.data(), ULONG(page.size()),
                       digest, sizeof digest) < 0) return false;
        constexpr char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof digest; ++i)
            if (sha256[i * 2] != hex[digest[i] >> 4] || sha256[i * 2 + 1] != hex[digest[i] & 15]) return false;
        return true;
    }
    bool apply(SharedCache& cache, uint64_t base, Page& page) const {
        if (!needsCopy(base) || cache.mainUuid() != phone) return false;
        if (base == round_down(gamut)) {
            if (!matches(page, "0bc6c13d46d78d758b5bcf662dfda132cfe9ef3a7cba7a7a6d37446ecfb21289")) return false;
            // The panel is 8-bit. Request a standard-gamut snapshot even
            // when the display reports P3, avoiding an empty b3a8 plane.
            constexpr uint32_t narrow = 0x52800002; // mov w2, #0
            std::memcpy(page.data() + (gamut - base), &narrow, sizeof narrow);
        } else if (base == round_down(preview)) {
            if (!matches(page, "a29a3773973c380ea7b9773fafbf0fdd0aad62e89262d2d4b14ec03192a798cf")) return false;
            constexpr auto code = drawLayer();
            std::memcpy(page.data() + (preview - base), code.data(), sizeof code);
        } else {
            Page target;
            if (!matches(page, "cd04bae315012de9c8736c170045553663f15c564a5a7a836a113db007cf7280") ||
                !cache.readPage(round_down(png), target) ||
                !matches(target, "4f1a4b220778a1cc14ff21dc315fc2055f0ca32b8743c64525fa9d2ee12b2c84")) return false;
            // Keep the original framework encoder and decoder. Only the
            // software compositor needs PNG instead of the default ATX.
            constexpr uint32_t usePng = 0x14000000 | ((png - format) / 4);
            std::memcpy(page.data() + (format - base), &usePng, sizeof usePng);
        }
        return true;
    }
};
} // namespace iuwp

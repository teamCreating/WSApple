#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace iuwp {
inline constexpr uint32_t surfaceBGRA = 0x42475241;
// kCVPixelFormatType_30RGBLEPackedWideGamut. QuartzCore uses this as a
// four-byte intermediate. Keep the original bits and format across tasks.
inline constexpr uint32_t surfaceW30R = 0x77333072;
// IconServices renders into linear RGBA half-floats before compositing.
inline constexpr uint32_t surfaceRGhA = 0x52476841;

inline constexpr uint32_t surfaceElementSize(uint32_t format) {
    if (format == surfaceRGhA) return 8;
    return format == surfaceBGRA || format == surfaceW30R ? 4 : 0;
}

struct IOSurfaceLayout {
    uint32_t width, height, stride, offset, format, allocSize, bytesPerElement;
    bool operator==(const IOSurfaceLayout&) const = default;
};

inline bool validSurfaceLayout(const IOSurfaceLayout& p) {
    const auto bytes = surfaceElementSize(p.format);
    return p.width && p.height && p.width <= 16384 && p.height <= 16384 &&
           bytes && p.bytesPerElement == bytes && p.stride >= p.width * bytes &&
           p.stride <= 262144 && !(p.stride % bytes) && !(p.offset % 64) &&
           uint64_t(p.stride) * p.height + p.offset <= p.allocSize && p.allocSize <= (256u << 20);
}

// Private, linear, single-plane only. Unknown keys could request a different layout,
// backing store or visibility. Validate the entire dictionary before allocating.
inline std::optional<IOSurfaceLayout> ioSurfaceLayout(std::span<const uint8_t> data) {
    enum Field { Width, Height, Stride, Offset, Format, Alloc, Bytes, ElemW, ElemH, Global, Name,
                 CacheMode, MapCache, Casting, Region, Superbuffer, Protection, Count };
    constexpr std::array<std::string_view, Count> keys{
        "IOSurfaceWidth", "IOSurfaceHeight", "IOSurfaceBytesPerRow", "IOSurfaceOffset",
        "IOSurfacePixelFormat", "IOSurfaceAllocSize", "IOSurfaceBytesPerElement",
        "IOSurfaceElementWidth", "IOSurfaceElementHeight", "IOSurfaceIsGlobal", "IOSurfaceName",
        "IOSurfaceCacheMode", "IOSurfaceMapCacheAttribute", "IOSurfacePixelSizeCastingAllowed",
        "IOSurfaceMemoryRegion", "IOSurfaceAllocateFromSuperbuffer", "IOSurfaceProtectionOptions"};
    std::array<std::optional<uint32_t>, Count> fields{};
    auto word = [&] {
        uint32_t v;
        std::memcpy(&v, data.data(), 4);
        data = data.subspan(4);
        return v;
    };
    if (data.size() < 8 || data.size() % 4 || word() != 0xd3) return std::nullopt;
    uint32_t root = word(), pairs = root & 0xffffff;
    if ((root >> 24) != 0x81 || pairs > Count) return std::nullopt;
    // Number objects in preorder, excluding references. Only integer values
    // may be reused. A reference to a key would repeat an existing key.
    std::array<std::optional<uint32_t>, 1 + 2 * Count> numbers{};
    unsigned next = 1;
    for (uint32_t i = 0; i < pairs; ++i) {
        if (data.size() < 8) return std::nullopt;
        uint32_t tag = word(), len = tag & 0xffffff, padded = (len + 3) & ~3u;
        if (((tag >> 24) != 8 && (tag >> 24) != 9) || padded > data.size() - 4) return std::nullopt;
        auto key = std::string_view(reinterpret_cast<const char*>(data.data()), len);
        if ((tag >> 24) == 8 && !key.ends_with('\0')) return std::nullopt;
        if (key.ends_with('\0')) key.remove_suffix(1);
        data = data.subspan(padded);
        auto pos = std::find(keys.begin(), keys.end(), key);
        if (pos == keys.end()) return std::nullopt;
        auto field = pos - keys.begin();
        if (fields[field]) return std::nullopt;
        ++next;
        tag = word();
        if (bool(tag >> 31) != (i + 1 == pairs)) return std::nullopt;
        uint32_t kind = (tag >> 24) & 127, n = tag & 0xffffff;
        if (field == Name || field == Region) {
            // IOSurfaceCreate adds the caller's image name on 24C69. It is a
            // label only, never a lookup key or a transferable surface right.
            if ((kind != 8 && kind != 9) || !n || n > 256) return std::nullopt;
            auto bytes = (n + 3) & ~3u;
            if (bytes > data.size()) return std::nullopt;
            auto name = std::string_view(reinterpret_cast<const char*>(data.data()), n);
            if (kind == 8 && !name.ends_with('\0')) return std::nullopt;
            if (name.ends_with('\0')) name.remove_suffix(1);
            if (name.empty() || name.find('\0') != name.npos) return std::nullopt;
            // QuartzCore's graphics pools are placement hints. The backing
            // stays CPU-coherent and private regardless of the cache hints.
            if (field == Region && name != "PurpleGfxMem" && name != "PurpleGfxMem2")
                return std::nullopt;
            data = data.subspan(bytes);
            fields[field] = 0;
            ++next;
        } else if (field == Global || field == Casting) {
            // Permission to cast does not change the requested pixel layout.
            if (kind != 11 || n > 1 || (field == Global && n)) return std::nullopt;
            fields[field] = n;
            ++next;
        } else if (kind == 12) {
            if (n >= next || !numbers[n]) return std::nullopt;
            fields[field] = numbers[n];
        } else {
            if (kind != 4 || (n != 8 && n != 16 && n != 32 && n != 64) || data.size() < 8)
                return std::nullopt;
            uint32_t value = word();
            if (word() || (n < 32 && value >= (1u << n))) return std::nullopt;
            fields[field] = numbers[next++] = value;
        }
    }
    // IconServices spells out the default allocation and protection.
    // Check resolved values too, including references to other numbers.
    if (fields[Superbuffer].value_or(0) || fields[Protection].value_or(0)) return std::nullopt;
    constexpr uint32_t maxBytes = 256u << 20;
    uint32_t w = fields[Width].value_or(0), h = fields[Height].value_or(0);
    if (!data.empty() || !w || !h || w > 16384 || h > 16384 || !fields[Format] ||
        fields[ElemW].value_or(1) != 1 ||
        fields[ElemH].value_or(1) != 1) return std::nullopt;
    const auto bytes = surfaceElementSize(*fields[Format]);
    if (!bytes || fields[Bytes].value_or(bytes) != bytes) return std::nullopt;
    uint32_t stride = fields[Stride].value_or((w * bytes + 63) & ~63u);
    uint32_t offset = fields[Offset].value_or(0);
    uint64_t end = offset + uint64_t(stride) * h;
    if (end > maxBytes) return std::nullopt;
    uint32_t size = fields[Alloc].value_or(uint32_t(end));
    IOSurfaceLayout p{w, h, stride, offset, *fields[Format], size, bytes};
    if (!validSurfaceLayout(p)) return std::nullopt;
    return p;
}
} // namespace iuwp

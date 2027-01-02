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
// QuartzCore text and mask buffers use packed luminance and alpha.
inline constexpr uint32_t surfaceLA08 = 0x4c413038;
// Full-range bi-planar 4:2:0. Only private, contiguous buffers.
inline constexpr uint32_t surface420f = 0x34323066, surfaceXf20 = 0x78663230;
inline constexpr bool biPlanar(uint32_t format) {
    return format == surface420f || format == surfaceXf20;
}

inline constexpr uint32_t surfaceElementSize(uint32_t format) {
    if (format == surfaceLA08) return 2;
    if (format == surfaceRGhA) return 8;
    return format == surfaceBGRA || format == surfaceW30R ? 4 : 0;
}

struct IOSurfaceLayout {
    uint32_t width, height, stride, offset, format, allocSize, bytesPerElement;
    uint32_t cacheMode = 0;
    bool operator==(const IOSurfaceLayout&) const = default;
};

// A CoreVideo allocation has a header and padding. The aggregate pitch
// describes the allocation, not a row of either plane. Keep this information
// private to the entry, outside the shared section header.
struct IOSurfacePlaneStorage {
    uint32_t offset = 0, pitch = 0, lumaSize = 0;
};

inline bool validSurfaceLayout(const IOSurfaceLayout& p, IOSurfacePlaneStorage storage = {}) {
    if (biPlanar(p.format)) {
        const uint32_t bytes = p.format == surfaceXf20 ? 2 : 1;
        if (storage.pitch) {
            return p.width && p.height && p.width <= 16384 && p.height <= 16384 &&
                   !((p.width | p.height) & 1) && !p.offset && p.bytesPerElement == 1 &&
                   p.stride >= p.width && p.stride <= 262144 && uint64_t(p.stride) * p.height <= p.allocSize &&
                   storage.offset == 512 && storage.pitch >= p.width * bytes && storage.pitch <= 262144 &&
                   !(storage.pitch % 64) && uint64_t(storage.pitch) * p.height <= storage.lumaSize &&
                   !(storage.lumaSize % (storage.pitch * 2)) &&
                   storage.offset + uint64_t(storage.lumaSize) * 3 / 2 <= p.allocSize && p.allocSize <= (256u << 20);
        }
        return p.width && p.height && p.width <= 16384 && p.height <= 16384 &&
               !((p.width | p.height) & 1) && !p.offset && p.bytesPerElement == bytes &&
               p.stride >= p.width * bytes && p.stride <= 262144 && !(p.stride % (2 * bytes)) &&
               uint64_t(p.stride) * (p.height + p.height / 2) == p.allocSize && p.allocSize <= (256u << 20);
    }
    const auto bytes = surfaceElementSize(p.format);
    return p.width && p.height && p.width <= 16384 && p.height <= 16384 &&
           bytes && p.bytesPerElement == bytes && p.stride >= p.width * bytes &&
           p.stride <= 262144 && !(p.stride % bytes) && !(p.offset % 64) &&
           uint64_t(p.stride) * p.height + p.offset <= p.allocSize && p.allocSize <= (256u << 20);
}

// Private, linear only. Unknown keys could request a different layout,
// backing store or visibility. Validate the entire dictionary before allocating.
inline std::optional<IOSurfaceLayout> ioSurfaceLayout(std::span<const uint8_t> data,
                                                       IOSurfacePlaneStorage* storage = nullptr) {
    if (storage) *storage = {};
    enum Field { Width, Height, Stride, Offset, Format, Alloc, Bytes, ElemW, ElemH, Global, Name,
                 CacheMode, MapCache, Casting, Region, Superbuffer, Protection, Planes, Prealloc,
                 Subsampling, NonPurgeable, PurgeIdle, ComponentNames, ComponentDepths, ComponentRanges, Count };
    constexpr std::array<std::string_view, Count> keys{
        "IOSurfaceWidth", "IOSurfaceHeight", "IOSurfaceBytesPerRow", "IOSurfaceOffset",
        "IOSurfacePixelFormat", "IOSurfaceAllocSize", "IOSurfaceBytesPerElement",
        "IOSurfaceElementWidth", "IOSurfaceElementHeight", "IOSurfaceIsGlobal", "IOSurfaceName",
        "IOSurfaceCacheMode", "IOSurfaceMapCacheAttribute", "IOSurfacePixelSizeCastingAllowed",
        "IOSurfaceMemoryRegion", "IOSurfaceAllocateFromSuperbuffer", "IOSurfaceProtectionOptions",
        "IOSurfacePlaneInfo", "IOSurfacePreallocPages", "IOSurfaceSubsampling",
        "IOSurfaceNonPurgeable", "IOSurfacePurgeWhenNotInUse", "IOSurfacePlaneComponentNames",
        "IOSurfacePlaneComponentBitDepths", "IOSurfacePlaneComponentRanges"};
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
    // Number objects in preorder, excluding references. Key symbols and
    // integer objects can be reused across the two plane dictionaries.
    enum PlaneField { PW, PH, PO, PB, PS, PR, Base, EW, EH, Names, Depths, Ranges, N };
    constexpr std::array<std::string_view, N> planeKeys{
        "IOSurfacePlaneWidth", "IOSurfacePlaneHeight", "IOSurfacePlaneOffset",
        "IOSurfacePlaneBytesPerElement", "IOSurfacePlaneSize", "IOSurfacePlaneBytesPerRow",
        "IOSurfacePlaneBase", "IOSurfacePlaneElementWidth", "IOSurfacePlaneElementHeight",
        "IOSurfacePlaneComponentNames", "IOSurfacePlaneComponentBitDepths", "IOSurfacePlaneComponentRanges"};
    std::array<std::array<uint32_t, N>, 2> planes{};
    // Bound the object table even for an invalid mixed planar/packed request.
    constexpr unsigned maxObjects = 1 + 2 * Count + 2 * (1 + 2 * N) + 3 * (1 + 2 + 4);
    std::array<std::optional<uint32_t>, maxObjects> numbers{};
    std::array<uint8_t, maxObjects> symbols{};
    std::array<uint8_t, maxObjects> booleans{};
    unsigned next = 1;
    auto number = [&](uint32_t tag) -> std::optional<uint32_t> {
        uint32_t kind = (tag >> 24) & 127, n = tag & 0xffffff;
        if (kind == 12) return n < next ? numbers[n] : std::nullopt;
        if (kind != 4 || (n != 8 && n != 16 && n != 32 && n != 64) || data.size() < 8)
            return std::nullopt;
        uint32_t value = word();
        if (word() || (n < 32 && value >= (1u << n))) return std::nullopt;
        return numbers[next++] = value;
    };
    auto components = [&](uint32_t tag, unsigned count) -> std::optional<uint32_t> {
        if ((tag & 0x7fffffffu) != 0x02000000u + count) return {};
        ++next;
        uint32_t packed = 0;
        for (unsigned component = 0; component < count; ++component) {
            if (data.size() < 4) return {};
            auto item = word();
            if (bool(item >> 31) != (component + 1 == count)) return {};
            auto value = number(item);
            if (!value || *value > 255) return {};
            packed |= *value << (component * 8);
        }
        return packed;
    };
    unsigned planeFields = 0;
    auto readPlanes = [&] {
        ++next; // array
        for (unsigned i = 0; i < 2; ++i) {
            if (data.size() < 4) return false;
            const auto header = word();
            if (!i) planeFields = header & 0xffffff;
            if ((planeFields != Base && planeFields != N) ||
                header != ((i ? 0x81000000u : 0x01000000u) | planeFields)) return false;
            ++next;
            unsigned seen = 0;
            for (unsigned j = 0; j < planeFields; ++j) {
                if (data.size() < 8) return false;
                uint32_t tag = word(), len = tag & 0xffffff, index;
                if ((tag >> 24) == 12) {
                    if (len >= next || !symbols[len]) return false;
                    index = symbols[len] - 1;
                } else {
                    auto padded = (len + 3) & ~3u;
                    if ((tag >> 24) != 8 || !len || padded > data.size() - 4 || data[len - 1]) return false;
                    std::string_view key(reinterpret_cast<const char*>(data.data()), len - 1);
                    auto pos = std::find(planeKeys.begin(), planeKeys.end(), key);
                    if (pos == planeKeys.end()) return false;
                    index = unsigned(pos - planeKeys.begin());
                    symbols[next++] = uint8_t(index + 1);
                    data = data.subspan(padded);
                }
                if (index >= planeFields || (seen & (1u << index))) return false;
                seen |= 1u << index;
                tag = word();
                if (bool(tag >> 31) != (j + 1 == planeFields)) return false;
                auto value = index >= Names ? components(tag, i + 1) : number(tag);
                if (!value) return false;
                planes[i][index] = *value;
            }
        }
        return true;
    };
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
        } else if (field >= ComponentNames) {
            fields[field] = components(tag, 4);
            if (!fields[field]) return std::nullopt;
        } else if (field == Planes) {
            if (kind != 2 || n != 2 || !readPlanes()) return std::nullopt;
            fields[field] = n;
        } else if (field == Global || field == Casting || field == Prealloc ||
                   field == NonPurgeable || field == PurgeIdle) {
            // PurgeWhenNotInUse permits reclamation. Keep the private pages
            // resident until release, including for non-purgeable requests.
            if (kind == 12) {
                if (n >= next || !booleans[n]) return std::nullopt;
                n = booleans[n] - 1;
            } else {
                if (kind != 11 || n > 1) return std::nullopt;
                booleans[next++] = uint8_t(n + 1);
            }
            if ((field == Global || field == Prealloc) && n) return std::nullopt;
            fields[field] = n;
        } else {
            fields[field] = number(tag);
            if (!fields[field]) return std::nullopt;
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
    const bool video = planeFields == N;
    const bool packed = fields[ComponentNames] || fields[ComponentDepths] || fields[ComponentRanges];
    if (packed) {
        // CoreVideo emits the plane keys at the root for a non-planar BGRA
        // surface. The ordered component tuples describe full-range BGRA8.
        if (fields[Planes] || fields[Format] != surfaceBGRA || fields[Subsampling] != 1 ||
            fields[ComponentNames] != 0x01020304u || fields[ComponentDepths] != 0x08080808u ||
            fields[ComponentRanges] != 0x01010101u) return std::nullopt;
    } else if (!video && (fields[Subsampling] || fields[NonPurgeable] || fields[PurgeIdle])) return std::nullopt;
    if (fields[Planes]) {
        if (!biPlanar(*fields[Format]) || fields[Casting].value_or(0) || fields[Region]) return std::nullopt;
        const uint32_t bytes = *fields[Format] == surfaceXf20 ? 2 : 1;
        const auto pitch = planes[0][PR];
        IOSurfacePlaneStorage info{};
        if (video) {
            if (fields[Subsampling] != 3 || fields[Bytes] != 1 || fields[Offset] != 0 ||
                !fields[Stride] || !pitch) return std::nullopt;
            info = {planes[0][PO], pitch, planes[0][PS]};
        } else if (fields[Stride] || fields[Bytes] || fields[Offset]) return std::nullopt;
        IOSurfaceLayout result{w, h, fields[Stride].value_or(pitch), 0, *fields[Format],
                               fields[Alloc].value_or(0), fields[Bytes].value_or(bytes), fields[CacheMode].value_or(0)};
        if (!validSurfaceLayout(result, info)) return std::nullopt;
        const auto luma = video ? info.lumaSize : pitch * h;
        for (unsigned i = 0; i < 2; ++i) {
            auto& p = planes[i];
            if (p[PW] != (w >> i) || p[PH] != (h >> i) || p[PB] != (bytes << i) ||
                p[PR] != pitch || p[PO] != info.offset + i * luma || p[PS] != (luma >> i)) return std::nullopt;
            // Component order, full range and effective depth are part of
            // the format. Do not silently reinterpret a conflicting request.
            if (video && (p[Base] != p[PO] || p[EW] != 1 || p[EH] != 1 ||
                          p[Names] != (i ? 0x0607u : 5u) || p[Ranges] != (i ? 0x0101u : 1u) ||
                          p[Depths] != p[Ranges] * (bytes == 2 ? 10u : 8u))) return std::nullopt;
        }
        if (storage) *storage = info;
        return result;
    }
    if (fields[Prealloc]) return std::nullopt;
    const auto bytes = surfaceElementSize(*fields[Format]);
    if (!bytes || fields[Bytes].value_or(bytes) != bytes) return std::nullopt;
    uint32_t stride = fields[Stride].value_or((w * bytes + 63) & ~63u);
    uint32_t offset = fields[Offset].value_or(0);
    uint64_t end = offset + uint64_t(stride) * h;
    if (end > maxBytes) return std::nullopt;
    uint32_t size = fields[Alloc].value_or(uint32_t(end));
    IOSurfaceLayout p{w, h, stride, offset, *fields[Format], size, bytes, fields[CacheMode].value_or(0)};
    if (!validSurfaceLayout(p)) return std::nullopt;
    return p;
}
} // namespace iuwp

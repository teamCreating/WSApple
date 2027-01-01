#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace iuwp {
// MIG c_string[*:limit] includes the terminal NUL, but not padding.
inline std::optional<std::string_view> ioString(std::span<const uint8_t> request, size_t& pos, size_t limit) {
    uint32_t offset, size;
    if (pos > request.size() || request.size() - pos < 8) return {};
    std::memcpy(&offset, request.data() + pos, 4);
    std::memcpy(&size, request.data() + pos + 4, 4);
    pos += 8;
    auto padded = (size_t(size) + 3) & ~size_t(3);
    if (offset || !size || size > limit || padded > request.size() - pos) return {};
    std::string_view text(reinterpret_cast<const char*>(request.data() + pos), size);
    if (text.find('\0') != size - 1) return {};
    pos += padded;
    return text.substr(0, size - 1);
}

struct IOPropertyRequest {
    std::string_view plane, key;
    uint32_t options = 0;
    uint64_t address = 0, capacity = 0;
    bool buffered = false;
    bool fits(size_t bytes) const { return buffered && address && capacity >= bytes; }
};

// XNU device.defs, LP64. The dispatcher checks Mach rights, bits and send
// size. mach_msg2 supplies these and the ID separately from the body.
inline std::optional<IOPropertyRequest> ioPropertyRequest(std::span<const uint8_t> request, uint32_t id) {
    auto word = [&](size_t offset) {
        uint32_t value;
        std::memcpy(&value, request.data() + offset, 4);
        return value;
    };
    if (id == 2878 && request.size() == 24) return IOPropertyRequest{};
    if (id == 2888 && request.size() == 48 && !word(24) && word(28) == 1) {
        IOPropertyRequest query{};
        query.buffered = true;
        std::memcpy(&query.address, request.data() + 32, 8);
        std::memcpy(&query.capacity, request.data() + 40, 8);
        if (query.address > UINT64_MAX - query.capacity) return std::nullopt;
        return query;
    }
    if ((id != 2879 && id != 2889) || request.size() < 32 || word(24) || word(28) != 1)
        return std::nullopt;
    size_t pos = 32;
    auto plane = ioString(request, pos, 128);
    auto key = ioString(request, pos, 128);
    if (!plane || !key || key->empty() || request.size() - pos != (id == 2889 ? 20u : 4u)) return {};
    IOPropertyRequest query{*plane, *key};
    query.buffered = id == 2889;
    query.options = word(pos);
    if (query.options & ~3u) return std::nullopt; // IterateRecursively | IterateParents
    if (query.buffered) {
        // Only four-byte alignment is guaranteed. Absent or short buffers use OOL.
        std::memcpy(&query.address, request.data() + pos + 4, 8);
        std::memcpy(&query.capacity, request.data() + pos + 12, 8);
        if (query.address > UINT64_MAX - query.capacity) return std::nullopt;
    }
    return query;
}

// The virtual panel starts at full brightness. Keep its normalized range
// separate from the framebuffer's on/off state and the host monitor.
inline std::vector<uint8_t> ioBacklightProperty(std::string_view key) {
    if (key == "backlight-control") return {0xd3, 0, 0, 0, 1, 0, 0, 0x8b};
    std::vector<uint8_t> data;
    auto word = [&](uint32_t value) {
        for (unsigned i = 0; i < 32; i += 8) data.push_back(uint8_t(value >> i));
    };
    auto symbol = [&](std::string_view name) {
        word(0x08000000 | uint32_t(name.size() + 1));
        data.insert(data.end(), name.begin(), name.end());
        data.push_back(0);
        while (data.size() % 4) data.push_back(0);
    };
    auto number = [&](std::string_view name, uint32_t value, bool last) {
        symbol(name);
        word(last ? 0x84000020 : 0x04000020);
        word(value);
        word(0);
    };
    word(0xd3);
    // Virtual SDR panel. Use the same 16.16 luminance anchors for the
    // nominal curve and the panel, so no per-unit correction is needed.
    constexpr uint32_t low = 5u << 16, middle = 140u << 16, high = 400u << 16;
    if (key == "IODisplayParameters") {
        word(0x81000001);
        symbol("brightness");
        word(0x81000003);
        number("min", 0, false);
        number("max", 65535, false);
        number("value", 65535, true);
    } else if (key == "backlight-calibration-parameters") {
        word(0x81000006);
        number("lMaxProduct", high, false);
        number("lMidProduct", middle, false);
        number("lMinProduct", low, false);
        number("lMaxPanel", high, false);
        number("lMidPanel", middle, false);
        number("lMinPanel", low, true);
    } else if (key == "backlight-marketing-table") {
        // CoreBrightness consumes a packed OSData array, not OSNumbers.
        word(0x8a000014);
        for (auto sample : {low, (low + middle) / 2, middle, (middle + high) / 2, high})
            word(sample);
    } else return {};
    return data;
}

// Each value is one complete OSSerializeBinary object. OSData includes
// the terminal NUL in its count, but excludes the alignment padding.
template<size_t N>
constexpr auto ioNodeData(const char (&value)[N]) {
    static_assert(N < 256);
    std::array<uint8_t, 8 + ((N + 3) & ~size_t(3))> out{0xd3, 0, 0, 0, uint8_t(N), 0, 0, 0x8a};
    for (size_t i = 0; i < N; ++i) out[i + 8] = uint8_t(value[i]);
    return out;
}

inline std::span<const uint8_t> ioButtonsProperty(std::string_view key) {
    // DeviceTree.d27ap.im4p uses four bytes of OSData, not an OSNumber.
    static constexpr auto type = ioNodeData("\x02\0\0");
    static constexpr auto name = ioNodeData("buttons");
    if (key == "home-button-type") return type;
    if (key == "name" || key == "compatible" || key == "device_type") return name;
    return {};
}

// Read-only artwork descriptors from the D27AP /product node. MobileGestalt
// expects OSData for both strings and little-endian numbers. The framebuffer
// continues to report the pixel size selected by the boot command.
inline std::span<const uint8_t> ioProductProperty(std::string_view key) {
    static constexpr auto name = ioNodeData("product");
    static constexpr auto idiom = ioNodeData("phone");
    static constexpr auto subtype = ioNodeData("\xe4\x09\0");
    static constexpr auto scale = ioNodeData("\x03\0\0");
    static constexpr auto dynamic = ioNodeData("0");
    // The virtual panel presents SDR through the default sRGB swap chain.
    // Advertising the physical device's P3 gamut also enables extended-color
    // backing stores, which our BGRA8 presentation path cannot bind.
    static constexpr auto gamut = ioNodeData("sRGB");
    static constexpr auto graphics = ioNodeData("APPLE8");
    if (key == "name") return name;
    if (key == "artwork-device-idiom") return idiom;
    if (key == "artwork-device-subtype") return subtype;
    if (key == "artwork-scale-factor") return scale;
    if (key == "artwork-dynamic-displaymode") return dynamic;
    if (key == "artwork-display-gamut") return gamut;
    if (key == "graphics-featureset-class") return graphics;
    return {};
}

// Read-only D27AP /chosen properties. The fuse properties report a
// production-fused demoted host environment where no Apple Secure Boot chain,
// SEP identity, or baseband is present, matching mobileactivationd's demoted
// activation path.
inline std::span<const uint8_t> ioChosenProperty(std::string_view key, bool knownPanel) {
    static constexpr auto name = ioNodeData("chosen");
    static constexpr auto zero = ioNodeData("\0\0\0");
    static constexpr auto one = ioNodeData("\x01\0\0");
    static constexpr auto triple = ioNodeData("\x03\0\0");
    if (key == "name") return name;
    if (key == "display-scale" && knownPanel) return triple;
    if (key == "effective-production-status-ap") return zero;
    if (key == "certificate-production-status" || key == "certificate-security-mode" ||
        key == "effective-production-status-sep" || key == "effective-security-mode-ap" ||
        key == "effective-security-mode-sep")
        return one;
    return {};
}

// Call only for a resolved disp0 tree node or an existing framebuffer.
inline std::span<const uint8_t> ioDisplayProperty(bool framebuffer, std::string_view key) {
    // Single internal panel on D27AP. Expose the device-tree identifiers
    // as data, distinct from the separately matched framebuffer service.
    static constexpr auto name = ioNodeData("disp0");
    static constexpr auto compatible = ioNodeData("disp0,t8110");
    static constexpr auto subsystem = ioNodeData("display-subsystem");
    static constexpr auto display = ioNodeData("display");
    static constexpr uint8_t yes[]{0xd3, 0, 0, 0, 1, 0, 0, 0x8b};
    if (key == "device_type") {
        if (framebuffer) return display;
        return subsystem;
    }
    if (framebuffer && key == "IOMobileFramebuffer") return yes;
    if (!framebuffer && key == "name") return name;
    if (!framebuffer && key == "compatible") return compatible;
    return {};
}
} // namespace iuwp

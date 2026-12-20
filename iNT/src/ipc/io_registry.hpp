#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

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

// Call only for a resolved disp0 tree node or an existing framebuffer.
// Each value is one complete OSSerializeBinary object. OSData includes
// the terminal NUL in its count, but excludes the alignment padding.
inline std::span<const uint8_t> ioDisplayProperty(bool framebuffer, std::string_view key) {
    static constexpr auto data = []<size_t N>(const char (&value)[N]) {
        static_assert(N < 256);
        std::array<uint8_t, 8 + ((N + 3) & ~size_t(3))> out{0xd3, 0, 0, 0, uint8_t(N), 0, 0, 0x8a};
        for (size_t i = 0; i < N; ++i) out[i + 8] = uint8_t(value[i]);
        return out;
    };
    // Single internal panel on D27AP. Expose the device-tree identifiers
    // as data, distinct from the separately matched framebuffer service.
    static constexpr auto name = data("disp0");
    static constexpr auto compatible = data("disp0,t8110");
    static constexpr auto subsystem = data("display-subsystem");
    static constexpr auto display = data("display");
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

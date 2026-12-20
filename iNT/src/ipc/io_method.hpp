#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace iuwp {
struct IOMethodRequest {
    uint32_t selector, scalarCount;
    std::array<uint64_t, 16> scalars;
    std::span<const uint8_t> input;
    uint64_t inputAddress, inputLength;
    uint32_t inlineCapacity, scalarCapacity;
    uint64_t outputAddress, outputLength;
};

// LP64 io_connect_method (2865). The dispatcher checks the method ID,
// rights and Mach bits. MIG aligns variable arguments to four bytes.
inline std::optional<IOMethodRequest> ioMethodRequest(std::span<const uint8_t> request) {
    auto word = [&](size_t offset) {
        uint32_t value;
        std::memcpy(&value, request.data() + offset, 4);
        return value;
    };
    if (request.size() < 84 || word(24) || word(28) != 1) return std::nullopt;
    IOMethodRequest q{};
    q.selector = word(32);
    q.scalarCount = word(36);
    if (q.scalarCount > q.scalars.size()) return std::nullopt;
    size_t scalarBytes = q.scalarCount * 8;
    if (request.size() < 84 + scalarBytes) return std::nullopt;
    std::memcpy(q.scalars.data(), request.data() + 40, scalarBytes);
    auto length = word(40 + scalarBytes);
    if (length > 4096 || request.size() != 84 + scalarBytes + ((length + 3) & ~3u))
        return std::nullopt;
    q.input = request.subspan(44 + scalarBytes, length);
    auto tail = request.size() - 40;
    std::memcpy(&q.inputAddress, request.data() + tail, 8);
    std::memcpy(&q.inputLength, request.data() + tail + 8, 8);
    q.inlineCapacity = word(tail + 16);
    q.scalarCapacity = word(tail + 20);
    std::memcpy(&q.outputAddress, request.data() + tail + 24, 8);
    std::memcpy(&q.outputLength, request.data() + tail + 32, 8);
    // OOL ranges are guest addresses only. A method accepting them must
    // still perform a checked guest copy. No pointer is dereferenced here.
    auto range = [](uint64_t address, uint64_t bytes, uint32_t inband) {
        return !bytes ? !address : !inband && address && bytes <= 262144 && address <= UINT64_MAX - bytes;
    };
    if (q.scalarCapacity > 16 || q.inlineCapacity > 4096 ||
        !range(q.inputAddress, q.inputLength, length) ||
        !range(q.outputAddress, q.outputLength, q.inlineCapacity)) return std::nullopt;
    return q;
}

// Payload after the ordinary MIG return code. No structure or OOL output.
template<size_t N>
constexpr std::array<uint32_t, 4 + 2 * N> ioScalarOutput(const std::array<uint64_t, N>& values) {
    static_assert(N <= 16);
    std::array<uint32_t, 4 + 2 * N> words{0, uint32_t(N)};
    for (size_t i = 0; i < N; ++i) {
        words[2 + 2 * i] = uint32_t(values[i]);
        words[3 + 2 * i] = uint32_t(values[i] >> 32);
    }
    return words;
}

// IOCoreSurfaceRoot selector 13. The two alignments are masks. The three
// 64-bit limits describe individual dimensions, not an allocation guarantee.
inline constexpr uint32_t surfaceAlignment = 64, surfaceMaxRow = 262144, surfaceMaxDimension = 16384;
inline constexpr std::array<uint32_t, 14> surfaceLimits{
    40, surfaceAlignment - 1, surfaceAlignment - 1, surfaceMaxRow, 0,
    surfaceMaxDimension, 0, surfaceMaxDimension, 0, 1u << 16, 0, // ABI version 1 at +34
    0, 0, 0 // no scalar or out-of-line output
};

// IOMobileFramebuffer GetDisplaySize. Use the configured display in pixels.
inline std::optional<std::array<uint32_t, 8>> ioDisplaySize(const IOMethodRequest& q,
                                                            double width, double height, double scale) {
    if (q.selector != 8 || q.scalarCount || q.scalarCapacity != 2 || !q.input.empty() ||
        q.inputLength || q.inlineCapacity || q.outputLength || !(width > 0 && height > 0 && scale > 0))
        return std::nullopt;
    auto x = std::round(width * scale), y = std::round(height * scale);
    if (!(x >= 1 && x <= INT32_MAX && y >= 1 && y <= INT32_MAX)) return std::nullopt;
    return ioScalarOutput(std::array<uint64_t, 2>{uint64_t(x), uint64_t(y)});
}
} // namespace iuwp

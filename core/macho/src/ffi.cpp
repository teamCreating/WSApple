// SPDX-License-Identifier: MIT
#include "../load.hpp"
#include <cstddef>

// Versioned C entry points. The caller owns the file and all output buffers.
extern "C" int wsapple_macho_select_v1(const uint8_t* data, std::size_t length, uint32_t prefer_arm64e,
                                       std::size_t* offset, std::size_t* size) noexcept {
    using namespace wsapple::macho;
    if (!offset || !size || prefer_arm64e > 1) return MACHO_SLICE_BAD_HEADER;
    macho_slice result{};
    const auto preference = prefer_arm64e ? Preference::Arm64e : Preference::Arm64;
    const int status = select_slice(data, length, preference, &result);
    if (status == MACHO_SLICE_OK) {
        *offset = static_cast<std::size_t>(result.offset);
        *size = static_cast<std::size_t>(result.size);
    }
    return status;
}

// First call with no segment buffer to validate and count. A second call
// copies exactly the validated segments, without exporting a C++ allocator.
extern "C" const char* wsapple_macho_parse_v1(const uint8_t* data, std::size_t length,
                                              wsapple::macho::LoadInfo* info,
                                              wsapple::macho::Segment* segments,
                                              std::size_t capacity) noexcept {
    using namespace wsapple::macho;
    if (!info || (!segments && capacity)) return "invalid Mach-O output buffer";
    std::size_t used = 0;
    auto copy = [&](uint32_t type, uint32_t, const uint8_t*, const Segment& seg) {
        if (type == LC_SEGMENT_64 && used < capacity) segments[used++] = seg;
    };
    if (auto error = parse_image(data, length, Source::File, *info, copy)) return error;
    if (segments && used != info->segment_count) return "short Mach-O segment buffer";
    return nullptr;
}

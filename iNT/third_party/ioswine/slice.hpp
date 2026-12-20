// MIT, Copyright (c) 2026 ioswine contributors. See LICENSE.
#pragma once
#include "../../../core/macho/slice.hpp"

namespace ioswine {
using wsapple::macho::CPU_SUBTYPE_ARM64_ALL;
using wsapple::macho::CPU_SUBTYPE_ARM64E;
using wsapple::macho::CPU_SUBTYPE_MASK;
using wsapple::macho::MACHO_SLICE_NOT_MACHO;
using wsapple::macho::MACHO_SLICE_OK;
using wsapple::macho::macho_slice;

// Third-party iOS apps run with PAC keys disabled. Prefer plain arm64,
// including in universal frameworks that also ship an arm64e image.
inline int macho_select_slice(const uint8_t* file, uint64_t length, macho_slice* out) {
    return wsapple::macho::select_slice(file, length, wsapple::macho::Preference::Arm64, out);
}

struct dyld_info_command {
    uint32_t cmd, cmdsize;
    uint32_t rebase_off, rebase_size, bind_off, bind_size, weak_bind_off, weak_bind_size,
             lazy_bind_off, lazy_bind_size, export_off, export_size;
};
} // namespace ioswine

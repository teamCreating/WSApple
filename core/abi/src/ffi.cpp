// SPDX-License-Identifier: GPL-3.0-only
#include "../darwin.hpp"

using namespace wsapple::abi;
extern "C" u32 wsapple_trap_class_v1(u32 number) noexcept {
    return trap_class(number);
}
extern "C" u32 wsapple_valid_pages_v1(u64 start, u64 size, u64 limit, u32 prot, u32 maximum) noexcept {
    return valid_pages(start, size, limit, prot, maximum);
}
extern "C" u32 wsapple_valid_cache_mapping_v1(u64 start, u64 size, u64 offset, u64 file_size,
                                              u64 first, u64 limit, u32 prot, u32 maximum) noexcept {
    return valid_cache_mapping(start, size, offset, file_size, first, limit, prot, maximum);
}
extern "C" u32 wsapple_valid_suffix_v1(const char* data, usize length) noexcept {
    return data && valid_suffix({data, length});
}

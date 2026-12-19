// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "arm64.hpp"
#include <string_view>

namespace wsapple::abi {
// Decode W16, including sign-extended register values. X0 carries the real
// BSD number for an indirect syscall. Platform handlers still own its result.
constexpr u32 trap_class(u32 w16) noexcept {
    if (w16 == 0x80000000u) return TRAP_MACHINE;
    if (w16 == u32(-3) || w16 == u32(-4)) return TRAP_TIME;
    return w16 & 0x80000000u ? TRAP_MACH : TRAP_BSD;
}
constexpr u32 svc_instruction = 0xd4000001u | (u32(DARWIN_SVC) << 5);

// Engines receive whole guest pages after the platform rounds syscall
// requests. No host address, allocation handle or page table crosses the ABI.
constexpr bool valid_pages(u64 start, u64 size, u64 limit, u32 prot, u32 maximum) noexcept {
    return size && !((start | size) & (GUEST_PAGE_SIZE - 1)) &&
           start >= GUEST_VA_MIN && start < limit && size <= limit - start &&
           !(maximum & ~PROT_ALL) && !(prot & ~maximum);
}

constexpr bool valid_cache_mapping(u64 start, u64 size, u64 offset, u64 file_size,
                                   u64 first, u64 limit, u32 prot, u32 maximum) noexcept {
    return valid_pages(start, size, limit, prot, maximum) && start >= first &&
           !(offset & (GUEST_PAGE_SIZE - 1)) && offset <= file_size && size <= file_size - offset &&
           (prot & (PROT_WRITE | PROT_EXEC)) != (PROT_WRITE | PROT_EXEC);
}

constexpr bool valid_suffix(std::string_view suffix) noexcept {
    return suffix.size() >= 2 && suffix.size() < 32 && suffix.front() == '.' &&
           suffix.back() != '.' && suffix.find_first_not_of(
               ".-_0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") == suffix.npos;
}
} // namespace wsapple::abi

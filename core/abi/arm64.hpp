// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstddef>
#include <cstdint>

namespace wsapple::abi {
using usize = std::size_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

#define WSAPPLE_ABI(type, name, value) inline constexpr type name = value;
#include "arm64.def"
#undef WSAPPLE_ABI
} // namespace wsapple::abi

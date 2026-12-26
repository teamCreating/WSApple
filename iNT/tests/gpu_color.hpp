// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

namespace gpu_test {
struct Color {
    double red, green, blue, alpha;
};

inline std::array<uint8_t, 32> clearData(Color color) {
    const std::array<double, 4> values{color.red, color.green, color.blue, color.alpha};
    return std::bit_cast<std::array<uint8_t, 32>>(values);
}

inline std::array<uint8_t, 4> expectedBgra(Color color) {
    const auto channel = [](double value) {
        return static_cast<uint8_t>(std::lround(value * 255.0));
    };
    return {channel(color.blue), channel(color.green), channel(color.red), channel(color.alpha)};
}
} // namespace gpu_test

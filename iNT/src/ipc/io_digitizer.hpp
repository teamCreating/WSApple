// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <iterator>
#include <string_view>
#include <vector>

namespace iuwp {
// For a resolved foreground-window touch service only. The event service
// plugin skips mapMemory when QueueSize is explicitly zero.
inline std::vector<uint8_t> ioDigitizerProperty(std::string_view key, uint32_t queueSize = 0) {
    enum class Kind { flag, text, number, pairs };
    struct Property {
        std::string_view name;
        Kind kind;
        std::string_view text{};
        uint32_t number = 0;
    };
    constexpr uint32_t digitizers = 0x0d, touchScreen = 4;
    const Property properties[]{
        {"HIDServiceSupport", Kind::flag},
        {"Built-In", Kind::flag},
        {"DisplayIntegrated", Kind::flag},
        {"Product", Kind::text, "WSApple"},
        {"Transport", Kind::text, "Virtual"},
        {"PrimaryUsagePage", Kind::number, {}, digitizers},
        {"PrimaryUsage", Kind::number, {}, touchScreen},
        {"DeviceUsagePairs", Kind::pairs},
        {"IOUserClientClass", Kind::text, "IOHIDEventServiceUserClient"},
        {"QueueSize", Kind::number, {}, queueSize},
    };
    bool dictionary = key == "HIDEventServiceProperties";
    std::vector<uint8_t> out;
    auto word = [&](uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8) out.push_back(uint8_t(value >> shift));
    };
    // Each collection sets the end bit on its final value, never on a key.
    constexpr uint32_t end = 0x80000000;
    auto text = [&](std::string_view value, bool symbol, uint32_t last = 0) {
        word(last | (symbol ? 0x08000000u : 0x09000000u) | uint32_t(value.size() + symbol));
        out.insert(out.end(), value.begin(), value.end());
        if (symbol) out.push_back(0);
        while (out.size() % 4) out.push_back(0);
    };
    auto number = [&](uint32_t value, uint32_t last) {
        word(last | 0x04000020); // OSNumber carries eight bytes even for a 32-bit value
        word(value);
        word(0);
    };
    word(0xd3);
    if (dictionary) word(end | 0x01000000 | uint32_t(std::size(properties)));
    for (const auto& property : properties) {
        if (!dictionary && key != property.name) continue;
        if (dictionary) text(property.name, true);
        uint32_t last = !dictionary || &property == std::end(properties) - 1 ? end : 0;
        switch (property.kind) {
        case Kind::flag: word(last | 0x0b000001); break;
        case Kind::text: text(property.text, false, last); break;
        case Kind::number: number(property.number, last); break;
        case Kind::pairs:
            word(last | 0x02000001);
            word(end | 0x01000002);
            text("DeviceUsagePage", true);
            number(digitizers, 0);
            text("DeviceUsage", true);
            number(touchScreen, end);
            break;
        }
        if (!dictionary) return out;
    }
    if (!dictionary) return {};
    return out;
}
} // namespace iuwp

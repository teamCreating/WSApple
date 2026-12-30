#pragma once
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace iuwp {
// A single GetSystemPowerStatus sample. Unknown values are omitted. A
// desktop on AC has a power source but no battery or charge percentage.
struct IOPowerSample {
    uint8_t ac = 255, flags = 255, percent = 255;

    std::vector<uint8_t> serialize(std::string_view key = {}) const {
        struct Field { std::string_view name; uint32_t value; bool number; };
        std::array<Field, 7> fields{};
        unsigned count = 0;
        auto add = [&](std::string_view name, uint32_t value, bool number = false) {
            if (key.empty() || name == key) fields[count++] = {name, value, number};
        };
        if (ac <= 1) add("ExternalConnected", ac);
        if (flags != 255) {
            const bool installed = !(flags & 128);
            add("BatteryInstalled", installed);
            add("IsCharging", installed && (flags & 8));
            if (installed) {
                add("AtWarnLevel", bool(flags & 6));
                add("AtCriticalLevel", bool(flags & 4));
                if (percent <= 100) {
                    add("CurrentCapacity", percent, true);
                    add("MaxCapacity", 100, true);
                }
            }
        }
        if (!count) return {};
        // OSSerializeBinary: full dictionaries carry symbol keys. A
        // single-property read returns the terminal value alone.
        std::vector<uint8_t> data;
        auto word = [&](uint32_t value) {
            for (unsigned i = 0; i < 32; i += 8) data.push_back(uint8_t(value >> i));
        };
        word(0xd3);
        if (key.empty()) word(0x81000000 | count);
        for (unsigned i = 0; i < count; ++i) {
            auto [name, value, number] = fields[i];
            if (key.empty()) {
                word(0x08000000 | uint32_t(name.size() + 1));
                data.insert(data.end(), name.begin(), name.end());
                data.push_back(0);
                while (data.size() % 4) data.push_back(0);
            }
            const uint32_t end = i + 1 == count ? 0x80000000 : 0;
            if (number) {
                word(end | 0x04000020);
                word(value);
                word(0);
            } else word(end | 0x0b000000 | value);
        }
        return data;
    }
};
}

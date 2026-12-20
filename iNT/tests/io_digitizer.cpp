// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/ipc/io_digitizer.hpp"
#include "../src/ipc/io_data_queue.hpp"
#include <array>
#include <cstdio>
#include <span>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "digitizer test line %d\n", __LINE__); return 1; } } while (false)

// Read the wire representation independently, including string padding.
struct Reader {
    std::span<const uint8_t> bytes;
    bool word(uint32_t value) {
        if (bytes.size() < 4) return false;
        for (unsigned i = 0; i < 4; ++i) if (bytes[i] != uint8_t(value >> (8 * i))) return false;
        bytes = bytes.subspan(4);
        return true;
    }
    bool text(std::string_view s, bool symbol, uint32_t end = 0) {
        auto size = s.size() + symbol, padded = (size + 3) & ~size_t(3);
        if (!word(end | (symbol ? 0x08000000u : 0x09000000u) | uint32_t(size)) || bytes.size() < padded)
            return false;
        for (size_t i = 0; i < padded; ++i)
            if (bytes[i] != (i < s.size() ? uint8_t(s[i]) : 0)) return false;
        bytes = bytes.subspan(padded);
        return true;
    }
    bool value(std::string_view key, uint32_t end, uint32_t queue) {
        if (key == "Product") return text("WSApple", false, end);
        if (key == "Transport") return text("Virtual", false, end);
        if (key == "IOUserClientClass") return text("IOHIDEventServiceUserClient", false, end);
        if (key == "PrimaryUsagePage" || key == "PrimaryUsage" || key == "QueueSize")
            return word(end | 0x04000020) && word(key == "QueueSize" ? queue : key == "PrimaryUsage" ? 4 : 13)
                && word(0);
        if (key == "DeviceUsagePairs")
            return word(end | 0x02000001) && word(0x81000002) && text("DeviceUsagePage", true)
                && word(0x04000020) && word(13) && word(0) && text("DeviceUsage", true)
                && word(0x84000020) && word(4) && word(0);
        return word(end | 0x0b000001);
    }
};

int main() {
    using iuwp::ioDigitizerProperty;
    iuwp::IODataQueue q;
    alignas(8) std::array<uint8_t, q.page> mem{};
    auto get = [&](size_t pos) {
        uint32_t value;
        std::memcpy(&value, mem.data() + pos, 4);
        return value;
    };
    auto set = [&](size_t pos, uint32_t n) { std::memcpy(mem.data() + pos, &n, 4); };
    q.reset(mem.data());
    CHECK(get(0) == q.capacity && !get(4) && !get(8));
    std::array<uint8_t, 376> packet{0x39, 0x4a};
    bool wake = false;
    for (unsigned i = 0; i < 43; ++i) {
        CHECK(q.put(mem.data(), packet, wake) && wake == (i == 0));
        CHECK(get(8) == (i + 1) * 380 && get(12 + i * 380) == 376);
    }
    CHECK(!q.put(mem.data(), packet, wake));
    set(4, 380);
    CHECK(!q.put(mem.data(), packet, wake)); // Cannot make a full queue look empty.
    set(4, 760);
    CHECK(q.put(mem.data(), packet, wake) && !wake && get(8) == 380 &&
          get(12 + 43 * 380) == 376 && get(16) == 0x4a39);
    set(4, 380);
    CHECK(q.put(mem.data(), packet, wake) && wake);
    for (uint32_t i : {0, 4, 8}) {
        auto prev = get(i);
        set(i, UINT32_MAX);
        auto snapshot = mem;
        CHECK(!q.put(mem.data(), packet, wake) && mem == snapshot);
        set(i, prev);
    }
    q.reset(mem.data());
    std::vector<uint8_t> large(q.capacity - 4);
    CHECK(q.put(mem.data(), large, wake) && wake && get(8) == q.capacity);
    set(4, q.capacity);
    CHECK(q.put(mem.data(), packet, wake) && wake && get(8) == 380);
    CHECK(!q.reserve(mem.data(), 0) && !q.reserve(mem.data(), 1) && !q.reserve(mem.data(), SIZE_MAX));
    constexpr std::string_view keys[]{"HIDServiceSupport", "Built-In", "DisplayIntegrated", "Product",
        "Transport", "PrimaryUsagePage", "PrimaryUsage", "DeviceUsagePairs", "IOUserClientClass", "QueueSize"};
    for (uint32_t queue : {0u, 0x4000u, 0x12345678u}) {
        auto data = ioDigitizerProperty("HIDEventServiceProperties", queue);
        Reader dict{data};
        CHECK(dict.word(0xd3) && dict.word(0x8100000a));
        for (auto key : keys) {
            auto item = ioDigitizerProperty(key, queue);
            Reader direct{item};
            CHECK(direct.word(0xd3) && direct.value(key, 0x80000000, queue) && direct.bytes.empty());
            CHECK(dict.text(key, true) && dict.value(key, key == "QueueSize" ? 0x80000000 : 0, queue));
        }
        CHECK(dict.bytes.empty());
    }
    CHECK(ioDigitizerProperty("QueueSize") == ioDigitizerProperty("QueueSize", 0));
    for (auto key : {"", "ProductID", "VendorID", "SerialNumber", "Manufacturer", "IOUserClass", "product"})
        CHECK(ioDigitizerProperty(key).empty());
    CHECK(ioDigitizerProperty(std::string_view("Product\0", 8)).empty());
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/ipc/io_digitizer_event.hpp"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

template<class T>
static T readField(const uint8_t* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof value);
    return value;
}

int main() {
    using iuwp::ioDigitizerEvent;
    constexpr uint64_t ns = 250'000'000'000ull, ticks = 6'000'000'000ull, sender = 0x1000000a1ull;
    constexpr IuwpPointer base{IUWP_POINTER_DOWN, 0x10023, 0.25f, 0.75f, ns};
    // Static ABI expectations for the same contact policy as ioswine/touch.m.
    struct Sample {
        uint32_t phase, mask, handOptions, fingerOptions;
        double pressure;
    };
    constexpr Sample cases[]{
        {IUWP_POINTER_DOWN,   0x07, 0xb0003, 0xb0001, 1},
        {IUWP_POINTER_MOVE,   0x04, 0xb0003, 0xb0001, 1},
        {IUWP_POINTER_UP,     0x03, 0x90003, 0x80001, 0},
        {IUWP_POINTER_CANCEL, 0x83, 0x90003, 0x80001, 0},
    };
    for (auto sample : cases) {
        auto p = base;
        p.phase = sample.phase;
        auto bytes = ioDigitizerEvent(p, ticks, sender);
        CHECK(bytes && bytes->size() == 376);
        for (unsigned child = 0; child <= 1; ++child) {
            const auto* header = bytes->data() + child * 188;
            const auto* data = header + 28;
            auto options = child ? sample.fingerOptions : sample.handOptions;
            CHECK(readField<uint64_t>(header) == ticks);
            CHECK(readField<uint64_t>(header + 8) == sender);
            CHECK(readField<uint32_t>(header + 16) == options);
            CHECK(readField<uint32_t>(header + 20) == 0);
            CHECK(readField<uint32_t>(header + 24) == 2 - child);
            CHECK(readField<uint32_t>(data) == 160);
            CHECK(readField<uint32_t>(data + 4) == 11);
            CHECK(readField<uint32_t>(data + 8) == options);
            CHECK(readField<uint32_t>(data + 12) == child);
            CHECK(readField<double>(data + 16) == p.x);
            CHECK(readField<double>(data + 24) == p.y);
            CHECK(readField<double>(data + 32) == 0);
            CHECK(readField<uint32_t>(data + 40) == 0);
            CHECK(readField<uint32_t>(data + 44) == (child ? 2u : 3u));
            CHECK(readField<uint32_t>(data + 48) == child * 2);
            CHECK(readField<uint32_t>(data + 52) == sample.mask);
            CHECK(readField<uint32_t>(data + 56) == (child ? 0 : sample.mask));
            CHECK(readField<uint32_t>(data + 60) == 0);
            CHECK(readField<double>(data + 64) == (child ? sample.pressure : 0));
            CHECK(readField<double>(data + 72) == 0 && readField<double>(data + 80) == 0);
            CHECK(readField<uint64_t>(data + 88) == child * 2);
            for (unsigned i = 96; i < 160; i += 8)
                CHECK(readField<double>(data + i) == (i < 120 ? child : 0));
        }
        p.id = 1;
        CHECK(ioDigitizerEvent(p, ticks, sender) == bytes);
    }
    auto edge = ioDigitizerEvent({IUWP_POINTER_UP, 1, 1.f, 0.f, ns}, ticks, sender);
    CHECK(edge && readField<double>(edge->data() + 44) == 1.0 && readField<double>(edge->data() + 52) == 0);
    CHECK(ioDigitizerEvent({IUWP_POINTER_CANCEL, 0x1ffff, 0.f, 1.f, ns}, ticks, sender));
    constexpr auto inf = std::numeric_limits<float>::infinity();
    for (auto invalid : {-0.001f, 1.001f, inf, -inf, std::numeric_limits<float>::quiet_NaN()}) {
        auto p = base;
        p.x = invalid;
        CHECK(!ioDigitizerEvent(p, ticks, sender));
        p = base;
        p.y = invalid;
        CHECK(!ioDigitizerEvent(p, ticks, sender));
    }
    for (auto phase : {0u, 5u, 0xffffffffu}) {
        auto p = base;
        p.phase = phase;
        CHECK(!ioDigitizerEvent(p, ticks, sender));
    }
    for (auto id : {0u, 2u, 0x20000u, 0xffffffffu}) {
        auto p = base;
        p.id = id;
        CHECK(!ioDigitizerEvent(p, ticks, sender));
    }
    for (uint64_t invalid : {uint64_t(0), uint64_t(UINT64_MAX)}) {
        auto p = base;
        p.time_ns = invalid;
        CHECK(!ioDigitizerEvent(p, ticks, sender));
        CHECK(!ioDigitizerEvent(base, invalid, sender));
        CHECK(!ioDigitizerEvent(base, ticks, invalid));
    }
    std::puts("digitizer wire: four phases, field layout, endpoints and invalid inputs passed");
}

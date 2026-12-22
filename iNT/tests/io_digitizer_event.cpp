// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/ipc/io_digitizer_event.hpp"
#include "../src/ipc/io_data_queue.hpp"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

template<class T>
static T readField(const uint8_t* bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof value);
    return value;
}

static int powerButton() {
    using iuwp::ioPowerButtonEvents;
    constexpr uint64_t down = 0x100000004, up = 0x100000104, sender = 0x100002003;
    auto pair = ioPowerButtonEvents(down, up, sender);
    CHECK(pair && pair->size() == 2);
    for (unsigned i = 0; i < 2; ++i) {
        // 28-byte event header, then the 24C69 keyboard data. Check all
        // padding and the byte at data+0x1c, including on key release.
        const uint32_t expected[]{i ? 0x104u : 4u, 1, 0x2003, 1, 1, 0, 1,
                                  32, 3, 1, 0, 0x0030000c, 1 - i, 0, 1};
        CHECK((*pair)[i].size() == sizeof expected && !std::memcmp((*pair)[i].data(), expected, sizeof expected));
    }
    CHECK(!ioPowerButtonEvents(0, up, sender) && !ioPowerButtonEvents(down, down, sender) &&
          !ioPowerButtonEvents(up, down, sender) && !ioPowerButtonEvents(down, UINT64_MAX, sender) &&
          !ioPowerButtonEvents(down, up, 0) && !ioPowerButtonEvents(down, up, UINT64_MAX));

    iuwp::IODataQueue q;
    alignas(8) std::array<uint8_t, q.page> page{};
    q.reset(page.data());
    auto head = [&](uint32_t pos) { std::memcpy(page.data() + 4, &pos, 4); };
    auto tail = [&] { return readField<uint32_t>(page.data() + 8); };
    auto entry = [&](size_t offset, unsigned key) {
        return readField<uint32_t>(page.data() + 12 + offset) == 60 &&
               !std::memcmp(page.data() + 16 + offset, (*pair)[key].data(), 60);
    };
    bool wake = false;
    for (unsigned i = 0; i < 127; ++i) {
        CHECK(q.canPutPair(page.data(), 60) && q.putPair(page.data(), *pair, wake) && wake == (i == 0));
        CHECK(tail() == (i + 1) * 128 && entry(i * 128, 0) && entry(i * 128 + 64, 1));
    }
    // Room for a down event alone must never change the page. On wrap,
    // the release must not land exactly at the consumer's head.
    for (auto pos : {0u, 64u, 127u, 0xffffffffu}) {
        head(pos);
        auto before = page;
        CHECK(!q.canPutPair(page.data(), 60) && !q.putPair(page.data(), *pair, wake) && page == before);
    }
    head(128);
    CHECK(q.putPair(page.data(), *pair, wake) && !wake && tail() == 64);
    CHECK(entry(16256, 0) && readField<uint32_t>(page.data() + 12 + 16320) == 60 && entry(0, 1));
    head(64);
    CHECK(q.putPair(page.data(), *pair, wake) && wake && tail() == 192 && entry(64, 0) && entry(128, 1));
    return 0;
}

int main() {
    CHECK(!powerButton());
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
    iuwp::DigitizerEdge rim{0.031f, 0.014f};
    for (auto end : {IUWP_POINTER_UP, IUWP_POINTER_CANCEL}) {
        auto p = base;
        p.y = 0.995f;
        for (auto phase : {IUWP_POINTER_DOWN, IUWP_POINTER_MOVE, end}) {
            p.phase = phase;
            auto bytes = ioDigitizerEvent(p, ticks, sender, rim.sample(p));
            CHECK(bytes && !(readField<uint32_t>(bytes->data() + 28 + 52) & 0x800));
            CHECK(readField<uint32_t>(bytes->data() + 28 + 56) & 0x800);
            CHECK(readField<uint32_t>(bytes->data() + 188 + 28 + 52) & 0x800);
            p.y = 0.46f;
        }
        CHECK(!rim.contact);
        CHECK(!rim.sample(base));
        p.phase = IUWP_POINTER_MOVE;
        p.y = 0.995f;
        CHECK(!rim.sample(p));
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
    std::puts("digitizer and power button wire layouts, paired queue and invalid inputs passed");
}

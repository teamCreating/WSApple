// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../guest/present.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>

namespace iuwp {
// A short press is one indivisible input but two normal IODataQueue entries.
// 24C69 IOHIDEventCreateKeyboardEvent uses a 32-byte body with absolute
// options, even on release. Only the consumer-page power usage is exposed.
using IOPowerPress = std::array<std::array<uint8_t, 60>, 2>;
inline std::optional<IOPowerPress> ioPowerButtonEvents(uint64_t down, uint64_t up, uint64_t sender) {
    static_assert(std::endian::native == std::endian::little);
    if (!down || up <= down || up > INT64_MAX || !sender || sender == UINT64_MAX) return {};
    IOPowerPress events{};
    for (size_t i = 0; i < events.size(); ++i) {
        auto* header = events[i].data();
        auto* data = header + 28;
        auto timestamp = i ? up : down;
        std::memcpy(header, &timestamp, 8);
        std::memcpy(header + 8, &sender, 8);
        header[16] = 1; // Absolute, no attributes.
        header[24] = 1; // One node.
        data[0] = 32;
        data[4] = 3; // Keyboard.
        data[8] = 1;
        data[0x10] = 0x0c;
        data[0x12] = 0x30;
        data[0x14] = i == 0;
        data[0x1c] = 1;
    }
    return events;
}

// Pure conversion for the single foreground contact accepted by BootPanel.
// The caller owns contact sequencing, converts time_ns to guest Mach ticks
// and supplies the registry ID of the connected digitizer.
struct DigitizerEdge {
    float rimX = 0, rimY = 0;
    uint32_t contact = 0;

    // iDroid touch_from_host: the 460 ppi sensor reports a 2 mm rim.
    bool sample(const IuwpPointer& p) {
        if (p.phase == IUWP_POINTER_DOWN)
            contact = (p.x < rimX || p.x > 1 - rimX || p.y < rimY || p.y > 1 - rimY) ? p.id : 0;
        const bool edge = contact && contact == p.id;
        if (edge && (p.phase == IUWP_POINTER_UP || p.phase == IUWP_POINTER_CANCEL)) contact = 0;
        return edge;
    }
};

inline std::optional<std::array<uint8_t, 376>> ioDigitizerEvent(
        const IuwpPointer& event, uint64_t machTimestamp, uint64_t sender, bool fromEdge = false) {
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    // mapPointer already removed letterboxing. Captured contacts may reach 1.
    auto coordinate = [](float value) { return std::isfinite(value) && value >= 0 && value <= 1; };
    if (!coordinate(event.x) || !coordinate(event.y) ||
        (event.id != 1 && (event.id >> 16) != 1) ||
        !event.time_ns || event.time_ns > INT64_MAX || !machTimestamp || machTimestamp > INT64_MAX ||
        !sender || sender == UINT64_MAX) return {};

    // Same phase policy as ioswine/touch.m. The hand collection stays in
    // range while a lift or cancellation ends its only finger's proximity.
    constexpr uint32_t range = 1, touch = 2, position = 4, cancel = 0x80;
    uint32_t mask;
    switch (event.phase) {
    case IUWP_POINTER_DOWN:   mask = range | touch | position; break;
    case IUWP_POINTER_MOVE:   mask = position; break;
    case IUWP_POINTER_UP:     mask = range | touch; break;
    case IUWP_POINTER_CANCEL: mask = range | touch | cancel; break;
    default: return {};
    }
    const bool pressed = event.phase == IUWP_POINTER_DOWN || event.phase == IUWP_POINTER_MOVE;
    constexpr uint32_t absolute = 1, collection = 2, inRange = 0x10000, touching = 0x20000;
    constexpr uint32_t displayIntegrated = 0x80000;
    constexpr uint32_t digitizer = 11, hand = 3, finger = 2;
    constexpr size_t headerBytes = 28, dataBytes = 160, nodeBytes = headerBytes + dataBytes;
    static_assert(nodeBytes * 2 == 376);
    std::array<uint8_t, 376> bytes{};
    // 24C69 IOHIDEventReadBytesInternal emits a header for EVERY node.
    // IODataQueueEntry's length word belongs to the queue, outside this array.
    auto node = [&](bool child) {
        auto* header = bytes.data() + (child ? nodeBytes : 0);
        auto* data = header + headerBytes;
        const uint32_t options = absolute | displayIntegrated | (child ? 0 : collection) |
                                 ((!child || pressed) ? inRange : 0) | (pressed ? touching : 0);
        const uint32_t count = child ? 1 : 2;
        std::memcpy(header, &machTimestamp, 8);
        std::memcpy(header + 8, &sender, 8);
        std::memcpy(header + 16, &options, 4);
        // attributeLength at +20 is zero.
        std::memcpy(header + 24, &count, 4);
        auto word = [&](size_t offset, uint32_t value) { std::memcpy(data + offset, &value, 4); };
        auto real = [&](size_t offset, double value) { std::memcpy(data + offset, &value, 8); };
        word(0, dataBytes);
        word(4, digitizer);
        word(8, options);
        data[12] = child ? 1 : 0;
        real(0x10, event.x);
        real(0x18, event.y);
        // Slot index at +0x28 is zero. Keep Windows IDs out of HID identities.
        word(0x2c, child ? finger : hand);
        // FromEdgeTip belongs to the finger and the aggregate, not the hand itself.
        const auto fingerMask = mask | (fromEdge ? 0x800u : 0u);
        word(0x34, child ? fingerMask : mask);
        if (child) {
            word(0x30, 2); // Single finger identity used by ioswine/touch.m.
            real(0x40, pressed ? 1.0 : 0.0);
            // IOHIDEventCreateDigitizerFingerEvent defaults to quality mode.
            // The window source reports no contact radii, so both remain zero.
            word(0x58, 2);
            real(0x60, 1.0);
            real(0x68, 1.0);
            real(0x70, 1.0);
        } else {
            word(0x38, fingerMask);
        }
    };
    node(false);
    node(true);
    return bytes;
}
} // namespace iuwp

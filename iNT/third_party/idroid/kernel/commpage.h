// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from iDroid kernel/commpage.cpp and commpage.h on 2026-12-15.
// Guest capabilities, two read-only mappings and a host monotonic clock.
#pragma once
#include "vm.h"
#include <chrono>
#include <cstring>
#include <vector>

namespace idroid::commpage {
namespace abi = wsapple::abi;
inline constexpr uint32_t kTimebaseNumer = abi::MACH_TIMEBASE_NUMER;
inline constexpr uint32_t kTimebaseDenom = abi::MACH_TIMEBASE_DENOM;
inline constexpr uint64_t kFrequency = abi::APPLE_TIMEBASE_HZ;
using Ticks = std::chrono::duration<int64_t, std::ratio<1, kFrequency>>;

// A translated boot runs one guest process per host process. Anchor the
// calendar once in init and carry that same value through every spawn.
// Dividing time since the host steady epoch keeps absolute deadlines and
// input timestamps comparable across all workers, even after exec.
struct BootClock {
    static constexpr uint32_t maxDivisor = 64;
    uint64_t wallEpochNs = 0;
    uint64_t anchorNs = 0;
    uint32_t divisor = 1;

    bool valid() const {
        return divisor == 1 ? !wallEpochNs && !anchorNs :
               divisor >= 2 && divisor <= maxDivisor && wallEpochNs && wallEpochNs <= anchorNs && anchorNs <= INT64_MAX;
    }
    uint64_t processStartMicros(uint64_t unixMicros) const {
        if (divisor == 1) return unixMicros;
        auto anchor = anchorNs / 1000;
        return unixMicros >= anchor ? anchor + (unixMicros - anchor) / divisor :
                                      anchor - (anchor - unixMicros) / divisor;
    }
};
inline BootClock bootClock{}; // Set before any guest or window thread starts.
inline uint32_t clockDivisor() { return bootClock.divisor; }
inline uint64_t steadyNanos() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}
inline uint64_t calendarNanos() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}
inline bool startBootClock(uint32_t divisor) {
    if (!divisor || divisor > BootClock::maxDivisor) return false;
    BootClock clock{};
    if (divisor > 1) {
        clock.divisor = divisor;
        clock.anchorNs = calendarNanos();
        clock.wallEpochNs = clock.anchorNs - steadyNanos() / divisor;
        if (!clock.valid()) return false;
    }
    bootClock = clock;
    return true;
}
inline uint64_t guestTicks(uint64_t hostNs) {
    auto ns = hostNs / clockDivisor();
    return ns / kTimebaseNumer * kTimebaseDenom + ns % kTimebaseNumer * kTimebaseDenom / kTimebaseNumer;
}
inline uint64_t absolute_time() {
    return guestTicks(steadyNanos());
}
inline uint64_t wallNanos() {
    return clockDivisor() == 1 ? calendarNanos() : bootClock.wallEpochNs + steadyNanos() / clockDivisor();
}
inline uint64_t wallMicros() {
    return wallNanos() / 1000;
}

inline std::vector<uint8_t> page(bool dynamic, uint64_t memory, bool pac, bool fastTLS) {
    std::vector<uint8_t> data(vm::kPage);
    auto put = [&](size_t offset, auto value) {
        std::memcpy(data.data() + offset, &value, sizeof value);
    };
    constexpr uint8_t shift = abi::GUEST_PAGE_SHIFT;
    constexpr uint8_t ncpu = 1;
    // Cache64, AdvSIMD, VFP, normal memory, event instructions, FMA, uniprocessor.
    uint64_t caps = 0x20 | 0x100 | 0x400 | 0x800 | 0x1000 | 0x2000 | 0x8000 |
                    (uint64_t(ncpu) << 16);
    if (fastTLS) caps |= 0x80;
    if (pac) caps |= 0x8000000000000ull;
    std::memcpy(data.data(), "commpage 64-bit", 16);
    put(0x010, caps);
    put(abi::COMMPAGE_VERSION_OFFSET, abi::COMMPAGE_VERSION);
    put(0x020, uint32_t(caps));
    put(abi::COMMPAGE_USER_SHIFT_32_OFFSET, shift);
    put(abi::COMMPAGE_USER_SHIFT_64_OFFSET, shift);
    put(abi::COMMPAGE_CACHE_LINE_OFFSET, abi::COMMPAGE_CACHE_LINE_SIZE);
    put(0x02f, uint8_t(1));
    put(0x034, ncpu);
    put(0x035, ncpu);
    put(0x036, ncpu);
    put(abi::COMMPAGE_KERNEL_SHIFT_OFFSET, shift);
    put(0x038, memory);
    // No direct counter access. Darwin uses traps -3 and -4 for time.
    if (dynamic) put(abi::COMMPAGE_BOOT_TIME_OFFSET, clockDivisor() == 1 ? wallMicros() - absolute_time() / (kFrequency / 1000000)
                                               : bootClock.wallEpochNs / 1000);
    return data;
}
} // namespace idroid::commpage

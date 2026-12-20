#pragma once
#include "kernel/commpage.h"

namespace iuwp {
// A synchronous session call cannot yield to the scheduler. Keep its
// host-side millisecond timeout inside the remaining execution budget.
inline uint32_t boundedSendWait(uint32_t guestMs, std::chrono::steady_clock::time_point now,
                                std::chrono::steady_clock::time_point deadline) {
    if (deadline <= now) return 0;
    uint64_t ms = uint64_t(guestMs) * idroid::commpage::clockDivisor();
    auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    if (ms > uint64_t(remaining)) ms = uint64_t(remaining);
    return ms > UINT32_MAX ? UINT32_MAX : uint32_t(ms);
}

// Only guest waits are dilated. Poll cadence and execution budgets stay
// on the host steady clock. Check room before multiplying a long timeout.
inline std::chrono::steady_clock::duration guestDelay(std::chrono::steady_clock::time_point now, uint64_t guestNs) {
    using namespace std::chrono;
    auto room = steady_clock::time_point::max() - now;
    auto divisor = idroid::commpage::clockDivisor();
    if (guestNs > uint64_t(duration_cast<nanoseconds>(room).count()) / divisor) return room;
    return ceil<steady_clock::duration>(nanoseconds(guestNs * divisor));
}

// Invert the commpage's division at the first host nanosecond that
// reaches the requested tick. Saturate instead of wrapping distant timers.
inline std::chrono::steady_clock::time_point machDeadline(uint64_t ticks) {
    using namespace std::chrono;
    using namespace idroid::commpage;
    using Time = steady_clock::time_point;
    if (ticks / kTimebaseDenom > INT64_MAX / kTimebaseNumer) return Time::max();
    auto ns = ticks / kTimebaseDenom * kTimebaseNumer +
              (ticks % kTimebaseDenom * kTimebaseNumer + kTimebaseDenom - 1) / kTimebaseDenom;
    return Time(guestDelay(Time{}, ns));
}
} // namespace iuwp

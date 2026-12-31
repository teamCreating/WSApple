#pragma once
#include <windows.h>
#include <chrono>

namespace iuwp::system_process {
// The emulation thread owns this object. Give an ordinary service one
// short burst for synchronous work, even if more callers join the queue.
// Never keep the boost across a sleep, suspension, exec or thread exit.
class RequestPriority {
    using Clock = std::chrono::steady_clock;
    static constexpr auto quantum = std::chrono::milliseconds(16);
    Clock::time_point expires{}, eligible{};
    bool raised = false;
public:
    RequestPriority() = default;
    RequestPriority(const RequestPriority&) = delete;
    RequestPriority& operator=(const RequestPriority&) = delete;
    ~RequestPriority() { release(); }

    void release() noexcept {
        if (!raised) return;
        auto thread = GetCurrentThread();
        if (GetThreadPriority(thread) != THREAD_PRIORITY_ABOVE_NORMAL ||
            SetThreadPriority(thread, THREAD_PRIORITY_NORMAL)) raised = false;
    }
    void poll(Clock::time_point now) noexcept {
        if (raised && now >= expires) release();
    }
    void request(Clock::time_point now) noexcept {
        poll(now);
        if (raised || now < eligible) return;
        if (GetPriorityClass(GetCurrentProcess()) != NORMAL_PRIORITY_CLASS ||
            GetThreadPriority(GetCurrentThread()) != THREAD_PRIORITY_NORMAL) return;
        raised = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL) != FALSE;
        if (raised) {
            expires = now + quantum;
            eligible = expires + quantum;
        }
    }
};
}

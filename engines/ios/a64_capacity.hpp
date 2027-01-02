// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <cstdio>

namespace iuwp {

// Count additional runnable CPUs. During a parallel batch the scheduler
// owner waits, so the first lane replaces it. A preview always costs one.
class A64Capacity {
public:
    static constexpr unsigned maxCpus = 8;
    struct Request {
        const A64Capacity* pool;
        unsigned slots;
    };
    class Lease {
        std::array<HANDLE, maxCpus - 1> held;
        unsigned count = 0;
    public:
        Lease(Request request, unsigned wanted) {
            if (!request.pool) return;
            for (unsigned i = 0; i < request.slots && count < wanted; ++i) {
                auto handle = request.pool->permits[i].get();
                DWORD result = WaitForSingleObject(handle, 0);
                if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED) held[count++] = handle;
            }
        }
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        ~Lease() {
            while (count) ReleaseMutex(held[--count]);
        }
        unsigned size() const { return count; }
    };

private:
    std::array<system_process::Handle, maxCpus - 1> permits;
    unsigned ceiling = 0, slots = 0, busy = 0, quiet = 0;
    uint64_t nextSample = 0, lastIdle = 0, lastTotal = 0;

    void observe(uint64_t idle, uint64_t total) {
        if (lastTotal && total > lastTotal && idle >= lastIdle && idle - lastIdle <= total - lastTotal) {
            auto percent = (idle - lastIdle) * 100 / (total - lastTotal);
            busy = percent < 10 ? busy + 1 : 0;
            quiet = percent >= 25 ? quiet + 1 : 0;
            if (busy >= 2) {
                slots /= 2;
                busy = 0;
            } else if (quiet >= 4) {
                slots = std::min(ceiling, slots + 1);
                quiet = 0;
            }
        } else {
            busy = quiet = 0;
        }
        lastIdle = idle;
        lastTotal = total;
    }

public:
    // Only verified display roles enter this pool. Use the same slot names
    // for every process in a boot, including processes with a smaller cap.
    // Windows abandons owned mutexes when a worker dies, even on forced exit.
    void open(const system_process::BootSession& session, unsigned width) {
        for (unsigned i = 0; i + 1 < std::min(width, maxCpus); ++i) {
            char name[80];
            std::snprintf(name, sizeof name, "Local\\iUWP.cpu.%.36s.%u", session.uuid.data(), i);
            permits[i].reset(CreateMutexA(nullptr, FALSE, name));
            if (!permits[i]) break;
            ++ceiling;
        }
        slots = ceiling;
    }
    bool managed() const { return ceiling != 0; }
    Request request() const { return {managed() ? this : nullptr, slots}; }
    unsigned available() const { return slots; }
    void sample(uint64_t now) {
        if (now < nextSample) return;
        nextSample = now + 250;
        FILETIME idle, kernel, user;
        if (GetSystemTimes(&idle, &kernel, &user)) {
            auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
            // Windows includes idle time in the kernel counter.
            observe(ticks(idle), ticks(kernel) + ticks(user));
        }
    }
};
} // namespace iuwp

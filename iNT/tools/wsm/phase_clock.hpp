// SPDX-License-Identifier: GPL-3.0-only
// Included once in the profiling fork's x64 A64 translation unit.
#pragma once
#include <chrono>
#include <cstdint>

namespace {
struct IuwpCompileInterval {
    using Clock = std::chrono::steady_clock;
    static inline thread_local unsigned depth;
    static inline thread_local std::uint64_t elapsed, entries;
    Clock::time_point start{};
    IuwpCompileInterval() {
        ++entries;
        if (!depth++) start = Clock::now();
    }
    ~IuwpCompileInterval() {
        // Emission may request another translation. Count the nested entry
        // but charge only the union of all translation intervals.
        if (!--depth) {
            elapsed += std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        }
    }
};
}

extern "C" void iuwp_compile_clock(std::uint64_t* nanoseconds, std::uint64_t* entries) {
    *nanoseconds = IuwpCompileInterval::elapsed;
    *entries = IuwpCompileInterval::entries;
}

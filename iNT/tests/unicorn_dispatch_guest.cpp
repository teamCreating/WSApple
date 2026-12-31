// SPDX-License-Identifier: GPL-3.0-only
// Test link adapter for a single guest. Keep the counters alive until
// process exit so the same report works with or without UIKit submissions.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <unicorn/unicorn.h>

extern "C" void iuwp_dispatch_stats(uc_engine*, uint64_t[15]);

namespace {
uint64_t dispatch[15];
// Generic, BR, BLR and RET, each with a primary and alternate slot.
uint64_t slots[4][2];
bool hasSlots = false;

void report() {
    if (hasSlots) {
        std::fputs("guest-slots", stderr);
        for (const auto& group : slots)
            for (auto n : group) std::fprintf(stderr, " %llu", (unsigned long long)n);
        std::fputc('\n', stderr);
    }
    std::fputs("guest-dispatch", stderr);
    for (auto n : dispatch) std::fprintf(stderr, " %llu", (unsigned long long)n);
    std::fputc('\n', stderr);
}
}

// Only the diagnostic archive built with dispatch-slots.patch calls this.
extern "C" void record_guest_slot(unsigned kind, unsigned way) {
    if (kind >= 4 || way >= 2) std::abort();
    hasSlots = true;
    ++slots[kind][way];
}

extern "C" void record_guest_dispatch(uc_engine* uc, uint64_t[15]) {
    static bool attached = false;
    if (attached || std::atexit(report) != 0) std::abort();
    attached = true;
    iuwp_dispatch_stats(uc, dispatch);
}

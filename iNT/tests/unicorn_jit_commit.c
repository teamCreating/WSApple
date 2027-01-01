// Define IUWP_BASELINE for stock Unicorn or IUWP_LEGACY_LAYOUT for the
// previous trim-only archive. By default test the bounded daemon layout.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>

#ifndef IUWP_BASELINE
extern size_t iuwp_trim_jit(uc_engine *, unsigned *);
extern void iuwp_translation_stats(uc_engine *, uint64_t *);
#ifndef IUWP_LEGACY_LAYOUT
extern void iuwp_use_daemon_jit(uc_engine *);
extern uint64_t iuwp_recycled_regions(uc_engine *);
#endif
#endif

static size_t executable_commit(void) {
    MEMORY_BASIC_INFORMATION m;
    uintptr_t pos = 0;
    size_t bytes = 0;
    while (VirtualQuery((void*)pos, &m, sizeof m)) {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && m.Protect == PAGE_EXECUTE_READWRITE)
            bytes += m.RegionSize;
        pos = (uintptr_t)m.BaseAddress + m.RegionSize;
    }
    return bytes;
}
static void check(uc_err err) {
    if (err != UC_ERR_OK) {
        fprintf(stderr, "%s\n", uc_strerror(err));
        exit(1);
    }
}
int main(void) {
    const uint64_t base = 0x100000000ull;
    enum { blocks = 144000 };
    static uint32_t code[2*blocks];
    for (unsigned i = 0; i < blocks; ++i) {
        code[i*2] = 0x91000400; // add x0, x0, #1
        code[i*2+1] = 0x14000001; // b .+4
    }
    size_t initial = executable_commit();
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_tcg_buffer_size(uc, 32u << 20));
#if !defined(IUWP_BASELINE) && !defined(IUWP_LEGACY_LAYOUT)
    iuwp_use_daemon_jit(uc);
#endif
    check(uc_mem_map(uc, base, (sizeof code + 4095) & ~4095u, UC_PROT_ALL));
    check(uc_mem_write(uc, base, code, sizeof code));
    uint64_t stats[3] = {0};
#ifndef IUWP_BASELINE
    unsigned seen = 0;
    iuwp_translation_stats(uc, stats);
#endif
    uint64_t expected = 0;
    // Repeat a near-capacity working set, then exceed the reservation to
    // exercise automatic rollover. Every run checks architectural results.
    const unsigned counts[] = {128, 48000, 48000, 128, 48000, 128, 108000, 108000, blocks, 128};
#if !defined(IUWP_BASELINE) && !defined(IUWP_LEGACY_LAYOUT)
    uint64_t lastTranslations = 0;
#endif
    LARGE_INTEGER frequency, start, stop;
    QueryPerformanceFrequency(&frequency);
    for (unsigned i = 0; i < sizeof counts / sizeof counts[0]; ++i) {
        unsigned count = counts[i];
        const int flush = i && count == counts[0];
        if (flush) check(uc_ctl_flush_tb(uc));
        uint64_t old = stats[1];
        QueryPerformanceCounter(&start);
        check(uc_emu_start(uc, base, base + count * 8, 0, 0));
        QueryPerformanceCounter(&stop);
        uint64_t got = 0;
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &got));
        expected += count;
        if (got != expected) return 2;
#if !defined(IUWP_BASELINE) && !defined(IUWP_LEGACY_LAYOUT)
        // Entry/exit blocks can still be regenerated on a warm pass.
        if (i && count == counts[i-1] && stats[1] - old >= lastTranslations) return 6;
        lastTranslations = stats[1] - old;
        if (count == blocks) {
            // Simulate the first idle callback arriving after a full flush
            // and a subsequent wrap. Later slices still hold live code.
            unsigned delayed = 0;
            if (!iuwp_recycled_regions(uc) || !seen) return 8;
            if (iuwp_trim_jit(uc, &delayed) || delayed != seen) return 9;
        }
#endif
        size_t before = executable_commit(), freed = 0;
#ifndef IUWP_BASELINE
        freed = iuwp_trim_jit(uc, &seen);
        if (flush && !freed) return 3;
        if (iuwp_trim_jit(uc, &seen)) return 4;
#endif
        size_t after = executable_commit();
        if (before - after != freed) return 5;
        printf("%u %u %zu %zu %llu %.3f\n", i, count, after - initial, freed,
               (unsigned long long)(stats[1] - old),
               1000.0 * (stop.QuadPart - start.QuadPart) / frequency.QuadPart);
    }
    // Invalidate a cached block after rollover and verify the replacement.
    uint32_t replacement = 0x91000800; // add x0, x0, #2
    check(uc_mem_write(uc, base, &replacement, sizeof replacement));
    check(uc_ctl_remove_cache(uc, base, base + 8));
    check(uc_emu_start(uc, base, base + counts[0] * 8, 0, 0));
    uint64_t got = 0;
    check(uc_reg_read(uc, UC_ARM64_REG_X0, &got));
    if (got != expected + counts[0] + 1) return 7;
    check(uc_close(uc));
    return executable_commit() != initial;
}

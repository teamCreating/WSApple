/* Compare the same A64 instructions with and without a jump-cache collision.
 * Exercise normal and instrumented dispatch, including an indirect fetch of
 * code that was invalidated while occupying the other slot in a pair. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unicorn/unicorn.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);
extern void iuwp_dispatch_stats(uc_engine *, uint64_t stats[15]);
#define A UINT64_C(0x100000000)
#define PAGE_B (A + UINT64_C(0x40000))
#define STOP (A + UINT64_C(0x1400))
#define PAGE 4096u

static void check(uc_err e) {
    if (e != UC_ERR_OK) {
        fprintf(stderr, "Unicorn error %s\n", uc_strerror(e));
        exit(1);
    }
}
static void put(uc_engine *uc, int reg, uint64_t x) {
    check(uc_reg_write(uc, reg, &x));
}
static uint64_t get(uc_engine *uc, int reg) {
    uint64_t v;
    check(uc_reg_read(uc, reg, &v));
    return v;
}
static void write_a(uc_engine *uc, unsigned step) {
    const uint32_t code[] = {
        0x91000000u | (step << 10),   /* add x0, x0, #step */
        0xd61f0020u,                  /* br x1 */
    };
    check(uc_mem_write(uc, A, code, sizeof code));
}
static void run(uc_engine *uc, uint64_t b, uint64_t n, unsigned step,
                int start_b, uc_err expected) {
    put(uc, UC_ARM64_REG_X0, 0);
    put(uc, UC_ARM64_REG_X1, b);
    put(uc, UC_ARM64_REG_X2, A);
    put(uc, UC_ARM64_REG_X3, n);
    put(uc, UC_ARM64_REG_X5, STOP);
    uc_err e = uc_emu_start(uc, start_b ? b : A, STOP, 0, 0);
    uint64_t pc = get(uc, UC_ARM64_REG_PC), x0 = get(uc, UC_ARM64_REG_X0);
    uint64_t want = expected ? 2 : 2*n + step*(n - start_b);
    if (e != expected || pc != (expected ? A : STOP) || x0 != want ||
        get(uc, UC_ARM64_REG_X3) != (expected ? n-1 : 0)) {
        fprintf(stderr, "error %u want %u, pc %llx, x0 %llu want %llu\n",
                (unsigned)e, (unsigned)expected, (unsigned long long)pc,
                (unsigned long long)x0, (unsigned long long)want);
        exit(2);
    }
}
static unsigned index_of(uint64_t pc) {
    return ((pc >> 2) ^ (pc >> 18) ^ (pc >> 34)) & 65535u;
}
static unsigned long long cycles(void) {
    ULONG64 t;
    if (!QueryThreadCycleTime(GetCurrentThread(), &t)) exit(3);
    return (unsigned long long)t;
}

static void scenario(int profile, int collision, int bench) {
    const uint64_t b = PAGE_B + (collision ? 4 : 0x104);
    if ((index_of(A) == index_of(b)) != collision) exit(4);
    const uint32_t code[] = {
        0x91000800u, /* add x0, x0, #2 */
        0xf1000463u, /* subs x3, x3, #1 */
        0x9a8200a4u, /* csel x4, x5, x2, eq */
        0xd61f0080u, /* br x4 */
    };
    uc_engine *uc;
    uint64_t stats[15] = {0};
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    if (profile) iuwp_dispatch_stats(uc, stats);
    check(uc_mem_map(uc, A, PAGE, UC_PROT_ALL));
    check(uc_mem_map(uc, A + PAGE, PAGE, UC_PROT_ALL));
    check(uc_mem_map(uc, PAGE_B, PAGE, UC_PROT_ALL));
    write_a(uc, 1);
    check(uc_mem_write(uc, b, code, sizeof code));
    run(uc, b, 4096, 1, 0, UC_ERR_OK);
    if (profile) {
        uint64_t hits = 0, fallback = 0, exits = 0;
        for (int i = 0; i < 12; i += 3) {
            hits += stats[i];
            fallback += stats[i+1];
            exits += stats[i+2];
        }
        printf("conflict=%d direct=%llu fallback=%llu exits=%llu\n", collision,
               (unsigned long long)hits, (unsigned long long)fallback,
               (unsigned long long)exits);
        /* After the two cold exits both destinations must stay cached,
         * even when their natural indices coincide. */
        if (hits != 8190 || fallback || exits != 2) exit(5);
    }
    if (bench && !profile) {
        const uint64_t n = 1000000;
        for (unsigned i = 0; i < 7; ++i) {
            unsigned long long t0 = cycles();
            run(uc, b, n, 1, 0, UC_ERR_OK);
            unsigned long long elapsed = cycles() - t0;
            printf("conflict=%d trial=%u thread_cycles_per_branch=%.3f\n",
                   collision, i, elapsed / (2.0*n));
        }
    }
    /* A+4 is itself a branch to B and has the neighboring natural hash.
     * Alternate all three destinations, then evict A while B is hot. */
    if (collision) {
        if (index_of(A+4) != (index_of(A) ^ 1u)) exit(11);
        for (unsigned j = 0; j < 8; ++j) {
            put(uc, UC_ARM64_REG_X0, 0);
            put(uc, UC_ARM64_REG_X2, A+4);
            put(uc, UC_ARM64_REG_X3, 31);
            check(uc_emu_start(uc, b, STOP, 0, 0));
            if (get(uc, UC_ARM64_REG_X0) != 62 || get(uc, UC_ARM64_REG_X3)) exit(12);
            run(uc, b, 31, 1, j & 1, UC_ERR_OK);
        }
        /* Three live targets compete for two slots. A previously translated
         * victim must return through the full table, distinct from a cold exit. */
        if (profile && !(stats[1] + stats[4] + stats[7] + stats[10])) exit(14);
    }

    /* Exercise the explicit translation API with both ways populated.
     * A and B have different lengths, so a wrong cache hit is visible. */
    for (unsigned j = 0; j < 4; ++j) {
        uc_tb tb = {0};
        uint64_t pc = j & 1 ? b : A;
        check(uc_ctl_request_cache(uc, pc, &tb));
        if (tb.pc != pc || tb.size != (pc == A ? 8 : sizeof code)) exit(13);
    }
    /* At STOP, B was last used. Start at B to reach A indirectly. */
    check(uc_ctl_remove_cache(uc, A, A + 8));
    write_a(uc, 4);
    run(uc, b, 33, 4, 1, UC_ERR_OK);
    check(uc_mem_protect(uc, A, PAGE, UC_PROT_READ));
    run(uc, b, 33, 4, 1, UC_ERR_FETCH_PROT);
    check(uc_mem_protect(uc, A, PAGE, UC_PROT_ALL));
    run(uc, b, 33, 4, 1, UC_ERR_OK);
    check(uc_mem_unmap(uc, A, PAGE));
    run(uc, b, 33, 4, 1, UC_ERR_FETCH_UNMAPPED);
    check(uc_mem_map(uc, A, PAGE, UC_PROT_ALL));
    write_a(uc, 7);
    run(uc, b, 33, 7, 1, UC_ERR_OK);
    check(uc_ctl_flush_tb(uc));
    run(uc, b, 33, 7, 1, UC_ERR_OK);
    check(uc_close(uc));
}

/* Branch at the very last instruction of one page. Only the destination
 * changes. Revisit the unchanged source on both sides of each operation. */
static void boundary(unsigned page, int contiguous, bool direct) {
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_page_size(uc, page));
    unsigned actual = 0;
    check(uc_ctl_get_page_size(uc, &actual));
    if (actual != page) exit(6);
    const uint64_t dest = A + page, src = dest - 4, stop = A + 0x100;
    /* The direct variant can chain across the page boundary in iOS mode.
     * Keep the synthetic shared cache disjoint from the identity code. */
    if (direct) iuwp_attach_budget(uc, 0, A + 4 * page, A + 8 * page, true);
    const uint32_t jump = direct ? 0x14000001u : 0xd61f0020u; /* b +4 or br x1 */
    uint32_t block[] = {0x91000400u, 0xd61f0040u}; /* add x0,x0,#1; br x2 */
    if (contiguous) {
        check(uc_mem_map(uc, A, 2 * page, UC_PROT_ALL));
    } else {
        check(uc_mem_map(uc, A, page, UC_PROT_ALL));
        check(uc_mem_map(uc, dest, page, UC_PROT_ALL));
    }
    check(uc_mem_write(uc, src, &jump, sizeof jump));
    check(uc_mem_write(uc, dest, block, sizeof block));
    put(uc, UC_ARM64_REG_X0, 0);
    put(uc, UC_ARM64_REG_X1, dest);
    put(uc, UC_ARM64_REG_X2, stop);
    check(uc_emu_start(uc, src, stop, 0, 0));
    check(uc_emu_start(uc, src, stop, 0, 0));
    if (get(uc, UC_ARM64_REG_X0) != 2) exit(7);
    /* Revoke only the destination. The source must still branch, and the
     * cached destination must fault before it can change X0. */
    check(uc_mem_protect(uc, dest, page, UC_PROT_READ));
    if (uc_emu_start(uc, src, stop, 0, 0) != UC_ERR_FETCH_PROT ||
        get(uc, UC_ARM64_REG_PC) != dest || get(uc, UC_ARM64_REG_X0) != 2) exit(13);
    check(uc_mem_protect(uc, dest, page, UC_PROT_ALL));
    check(uc_emu_start(uc, src, stop, 0, 0));
    if (get(uc, UC_ARM64_REG_PC) != stop || get(uc, UC_ARM64_REG_X0) != 3) exit(14);
    check(uc_ctl_remove_cache(uc, dest, dest + sizeof block));
    block[0] = 0x91001000u; /* add x0, x0, #4 */
    check(uc_mem_write(uc, dest, block, sizeof block));
    check(uc_emu_start(uc, src, stop, 0, 0));
    if (get(uc, UC_ARM64_REG_X0) != 7) exit(8);
    check(uc_mem_unmap(uc, dest, page));
    if (uc_emu_start(uc, src, stop, 0, 0) != UC_ERR_FETCH_UNMAPPED ||
        get(uc, UC_ARM64_REG_PC) != dest || get(uc, UC_ARM64_REG_X0) != 7) exit(9);
    check(uc_mem_map(uc, dest, page, UC_PROT_ALL));
    block[0] = 0x91001c00u; /* add x0, x0, #7 */
    check(uc_mem_write(uc, dest, block, sizeof block));
    check(uc_emu_start(uc, src, stop, 0, 0));
    if (get(uc, UC_ARM64_REG_X0) != 14) exit(10);
    check(uc_close(uc));
}

struct charge {
    uint32_t *current;
    uint64_t completed;
};

static void refill(uc_engine *uc, uint64_t pc, uint32_t size, void *data)
{
    (void)uc;
    (void)pc;
    struct charge *charge = data;
    if (size != 16 || *charge->current != 0x20008000u) exit(25);
    charge->completed += *charge->current;
    *charge->current = 0;
}

/* A ring exercises the same branch opcode with independent or aliasing
 * target indices. Every block contributes a different value to X11. */
enum phase_mode { STEADY, CHECK_SWITCH, REPORT_SWITCH };
static void ring(unsigned count, bool alias, bool ret, bool bench, enum phase_mode phase)
{
    uc_engine *uc;
    uint64_t stats[15] = {0};
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    const unsigned page_size = 16384;
    check(uc_ctl_set_page_size(uc, page_size));
    if (!bench) iuwp_dispatch_stats(uc, stats);
    for (unsigned i = 0; i < count; ++i) {
        const uint64_t page = A + (PAGE_B - A) * i;
        const uint64_t pc = page + (alias ? 4u : 68u) * i;
        if (i && (index_of(A) == index_of(pc)) != alias) exit(20);
        const uint32_t code[] = {
            0x9100016bu | ((i + 1) << 10), /* add x11,x11,#i+1 */
            0xf1000400u,                   /* subs x0,x0,#1 */
            0x9a800149u | ((i + 1) << 16), /* csel x9,x10,xNext,eq */
            ret ? 0xd65f0120u : 0xd61f0120u, /* ret x9 or br x9 */
        };
        check(uc_mem_map(uc, page, page_size, UC_PROT_ALL));
        check(uc_mem_write(uc, pc, code, sizeof code));
        put(uc, UC_ARM64_REG_X1 + (i + count - 1) % count, pc);
    }
    struct charge charge = { iuwp_attach_budget(uc, 0, 0, 0, true), 0 };
    iuwp_bind_poll(uc, refill, &charge);
    if (phase != STEADY) {
        /* Prime the pair with a disjoint working set. No mapping
         * changes or flushes between this phase and the measured ring. */
        for (unsigned i = 8; i < 12; ++i) {
            uint64_t page = A + (PAGE_B - A) * i, pc = page + 4 * i;
            const uint32_t branch = 0xd61f0020u;
            if (index_of(pc) != index_of(A)) exit(27);
            check(uc_mem_map(uc, page, page_size, UC_PROT_ALL));
            check(uc_mem_write(uc, pc, &branch, sizeof branch));
        }
        for (unsigned i = 8; i < 12; ++i) {
            uint64_t pc = A + (PAGE_B - A + 4) * i;
            uc_tb tb = {0};
            check(uc_ctl_request_cache(uc, pc, &tb));
            if (tb.pc != pc || tb.size != 4) exit(28);
        }
    }
    put(uc, UC_ARM64_REG_X10, STOP);
    for (unsigned trial = 0; trial < (bench ? 8u : 2u); ++trial) {
        const uint64_t n = trial && bench ? 600000 : 1200;
        put(uc, UC_ARM64_REG_X0, n);
        put(uc, UC_ARM64_REG_X11, 0);
        memset(stats, 0, sizeof stats);
        charge.completed = 0;
        *charge.current = 0;
        unsigned long long start = cycles();
        check(uc_emu_start(uc, A, STOP, 0, 0));
        unsigned long long elapsed = cycles() - start;
        if (get(uc, UC_ARM64_REG_X0) || get(uc, UC_ARM64_REG_PC) != STOP ||
            get(uc, UC_ARM64_REG_X11) != n * (count + 1) / 2) exit(21);
        if (charge.completed + *charge.current != n * 0x10004u) exit(26);
        if (!trial) continue;
        if (bench) {
            printf("op=%s targets=%u conflict=%d trial=%u thread_cycles_per_branch=%.3f\n",
                   ret ? "ret" : "br", count, alias, trial, (double)elapsed / n);
        } else {
            uint64_t *kind = stats + (ret ? 9 : 3);
            if (phase != STEADY) {
                if (kind[0] + kind[1] + kind[2] != n || kind[2] > 1) exit(29);
                if (phase == CHECK_SWITCH) {
                    if ((kind[1] != 0) != (alias && count > 2)) exit(30);
                    continue;
                }
                printf("%s,%u,%llu,%llu,%llu\n", ret ? "ret" : "br", count,
                       (unsigned long long)kind[0], (unsigned long long)kind[1],
                       (unsigned long long)kind[2]);
                continue;
            }
            /* More than two colliding targets require the full table. */
            if (kind[0] + kind[1] + kind[2] != n ||
                (kind[1] != 0) != (alias && count > 2)) {
                fprintf(stderr, "%u targets: hits=%llu fallbacks=%llu exits=%llu\n",
                        count, (unsigned long long)kind[0],
                        (unsigned long long)kind[1], (unsigned long long)kind[2]);
                exit(22);
            }
        }
    }
    if (!bench && phase == STEADY && alias && count == 4) {
        /* Invalidate two translations separately while the other targets
         * are live, then verify each replacement through the same ring. */
        for (unsigned i = 0; i < 2; ++i) {
            uint64_t page = A + (PAGE_B - A) * i, pc = page + 4 * i;
            check(uc_mem_protect(uc, page, page_size, UC_PROT_READ));
            put(uc, UC_ARM64_REG_X0, 4);
            if (uc_emu_start(uc, A, STOP, 0, 0) != UC_ERR_FETCH_PROT ||
                get(uc, UC_ARM64_REG_PC) != pc) exit(23);
            check(uc_mem_unmap(uc, page, page_size));
            check(uc_mem_map(uc, page, page_size, UC_PROT_ALL));
            const uint32_t replacement[] = {
                0x9100296bu, /* add x11,x11,#10 */
                0xd61f0000u | ((i + 1) << 5),
            };
            check(uc_mem_write(uc, pc, replacement, sizeof replacement));
            put(uc, UC_ARM64_REG_X0, 3 - i);
            put(uc, UC_ARM64_REG_X11, 0);
            check(uc_emu_start(uc, A, STOP, 0, 0));
            if (get(uc, UC_ARM64_REG_X11) != (i ? 27 : 19)) exit(24);
        }
    }
    check(uc_close(uc));
}

int main(int argc, char **argv) {
    bool ring_bench = argc == 2 && !strcmp(argv[1], "--ring-bench");
    bool switch_phase = argc == 2 && !strcmp(argv[1], "--phase");
    if (switch_phase) puts("op,targets,hits,fallbacks,exits");
    for (int ret = 0; ret <= 1; ++ret) {
        if (!switch_phase) ring(4, false, ret, ring_bench, STEADY);
        for (unsigned n = 2; n <= 5; ++n)
            ring(n, true, ret, ring_bench, switch_phase ? REPORT_SWITCH : STEADY);
        if (!switch_phase && !ring_bench) {
            ring(2, true, ret, false, CHECK_SWITCH);
            ring(3, true, ret, false, CHECK_SWITCH);
        }
    }
    if (ring_bench || switch_phase) return 0;
    for (int contiguous = 0; contiguous <= 1; ++contiguous) {
        boundary(4096, contiguous, false);
        boundary(16384, contiguous, false);
        boundary(16384, contiguous, true);
    }
    int bench = argc == 2 && !strcmp(argv[1], "--bench");
    for (int profile = 0; profile <= 1; ++profile)
        for (int collision = 0; collision <= 1; ++collision)
            scenario(profile, collision, bench);
    puts("A64 conflict, dispatch, invalidation, fetch permissions and remap passed");
    return 0;
}

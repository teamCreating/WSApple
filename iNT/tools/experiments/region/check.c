// SPDX-License-Identifier: GPL-3.0-only
// Differential X1 tests. Both paths use the same virtual TLB and scheduler.
#include "../../../tests/unicorn_pair_fixture.h"

#include "x1.h"
extern void iuwp_x1_counters(uc_engine *, uint64_t *);
extern int iuwp_loader_pauth(uc_engine *, unsigned, uint64_t, uint64_t, uint64_t *);
extern void iuwp_enable_identity_ram(uc_engine *);
extern void iuwp_region_counters(uc_engine *, uint64_t[3]);

enum { PAGE = 16384, END = 48, STATS = 3 };
typedef struct {
    uint64_t x[18], flags, pc;
    uint32_t budget;
} Snapshot;
typedef struct {
    Snapshot exit, poll;
    unsigned polls, size;
    uc_err error;
} Result;
typedef struct {
    uint32_t *budget;
    Result *result;
} Poll;

static void snapshot(uc_engine *uc, uint32_t budget, Snapshot *s) {
    for (int i = 0; i < 18; ++i) s->x[i] = get(uc, R0 + i);
    s->pc = get(uc, UC_ARM64_REG_PC);
    OK(uc_reg_read(uc, UC_ARM64_REG_NZCV, &s->flags));
    s->budget = budget;
}

static void stop(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    Poll *p = data;
    Result *r = p->result;
    REQUIRE(!r->polls++);
    snapshot(uc, *p->budget, &r->poll);
    REQUIRE(r->poll.pc == pc);
    r->size = size;
    OK(uc_emu_stop(uc));
}

static void sequence(uint32_t *w, unsigned cursor, unsigned key, unsigned bound) {
    // LDP post -16, CMP, B.NE. The three exits leave different values in X2.
    w[0] = 0xa8ff0011 | cursor << 5 | key << 10;
    w[1] = 0xeb01001f | key << 5;
    w[2] = 0x54000081;
    w[3] = 0xd2800022; // hit
    w[4] = 0x14000008;
    w[5] = 0xd503201f;
    w[6] = 0xb40000a0 | key; // CBZ to empty
    w[7] = 0xeb00001f | bound << 16 | cursor << 5;
    w[8] = 0x54ffff02; // B.HS to head
    w[9] = 0xd2800042; // wrap
    w[10] = 0x14000002;
    w[11] = 0xd2800062; // empty
}

static void compare(unsigned variant, unsigned depth, unsigned outcome, unsigned seed) {
    unsigned cursor = variant ? 6 : 13, key = variant ? 4 : 9, bound = variant ? 12 : 10;
    uint32_t code[12];
    sequence(code, cursor, key, bound);
    Result results[2] = {0};
    uint64_t counts[STATS] = {0};
    for (int candidate = 0; candidate < 2; ++candidate) {
        Result *r = &results[candidate];
        uc_engine *uc = open_engine(PAGE, code, sizeof code);
        if (candidate) iuwp_enable_identity_ram(uc);
        uint64_t entries[16][2];
        for (unsigned i = 0; i < depth; ++i) {
            entries[i][0] = i + 101;
            entries[i][1] = i + 1;
        }
        uint64_t search = UINT64_C(0x8000000000000011);
        if (outcome == 1) entries[0][1] = search;
        if (outcome == 3) entries[0][1] = 0;
        OK(uc_mem_write(uc, DATA, entries, depth * 16));
        put(uc, R1, search);
        put(uc, R0 + cursor, DATA + (depth - 1) * 16);
        put(uc, R0 + bound, DATA - (outcome == 4 ? 16 : 0));
        Poll p = { iuwp_attach_budget(uc, seed, CODE, CODE + PAGE, true), r };
        iuwp_bind_poll(uc, stop, &p);
        r->error = uc_emu_start(uc, CODE, CODE + END, 0, 0);
        if (r->polls) {
            REQUIRE(r->error == UC_ERR_OK);
            *p.budget = 0;
            r->error = uc_emu_start(uc, r->poll.pc, CODE + END, 0, 0);
        }
        snapshot(uc, *p.budget, &r->exit);
        REQUIRE(r->error == (outcome == 4 ? UC_ERR_READ_UNMAPPED : UC_ERR_OK));
        if (outcome != 4) REQUIRE(r->exit.x[2] == outcome);
        iuwp_region_counters(uc, counts);
        if (!candidate) REQUIRE(!counts[0] && !counts[2]);
        if (candidate && !seed) {
            REQUIRE(counts[0] && counts[2] == depth - (outcome == 1 || outcome == 3));
        }
        OK(uc_close(uc));
    }
    REQUIRE(!memcmp(results, results + 1, sizeof(Result)));
}

static void invalidate_tail(void) {
    uint32_t code[12];
    sequence(code, 13, 9, 10);
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    const uint64_t entries[] = {11, 5, 22, 9};
    OK(uc_mem_write(uc, DATA, entries, sizeof entries));
    put(uc, R1, 5);
    put(uc, R0 + 10, DATA);
    for (int pass = 0; pass < 2; ++pass) {
        put(uc, R0 + 13, DATA + 16);
        OK(uc_emu_start(uc, CODE, CODE + END, 0, 0));
        REQUIRE(get(uc, R2) == (pass ? 2 : 1));
        if (!pass) {
            uint64_t counts[STATS];
            iuwp_region_counters(uc, counts);
            REQUIRE(counts[2] == 1);
            uint32_t nop = 0xd503201f;
            OK(uc_mem_write(uc, CODE + 32, &nop, 4));
            OK(uc_ctl_remove_cache(uc, CODE + 32, CODE + 36));
        }
    }
    OK(uc_close(uc));
}

static void reject_unavailable_tail(bool same_page) {
    uint32_t code[12];
    uint64_t counts[STATS];
    sequence(code, 13, 9, 10);
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    uint64_t start = same_page ? CODE : CODE + PAGE - 24;
    // The hit must succeed even if the miss path is on an unmapped page.
    // An explicit end address at the tail must stop before its CBZ.
    if (!same_page) OK(uc_mem_write(uc, start, code, 24));
    OK(uc_mem_write(uc, DATA, pair, sizeof pair));
    put(uc, R0 + 13, DATA);
    put(uc, R1, same_page ? 1 : pair[1]);
    uint64_t end = start + (same_page ? 24 : END);
    OK(uc_emu_start(uc, start, end, 0, 0));
    REQUIRE(get(uc, UC_ARM64_REG_PC) == end);
    iuwp_region_counters(uc, counts);
    REQUIRE(!counts[0] && !counts[2]);
    OK(uc_close(uc));
}

static void system_reg(uc_engine *uc, unsigned op1, unsigned n, unsigned m,
                       unsigned op2, uint64_t value, bool preserve) {
    uc_arm64_cp_reg r = { n, m, 3, op1, op2, 0 };
    if (preserve) OK(uc_reg_read(uc, UC_ARM64_REG_CP_REG, &r));
    r.val |= value;
    OK(uc_reg_write(uc, UC_ARM64_REG_CP_REG, &r));
}

/* Match the loader's EL0 configuration, including the two instruction keys. */
static void configure(uc_engine *uc) {
    system_reg(uc, 6, 1, 1, 0, (3ull << 16) | (1 << 10) | 1, true);
    system_reg(uc, 4, 1, 1, 0, (3ull << 40) | (1ull << 31), true);
    system_reg(uc, 0, 1, 0, 0, 3ull << 30, true);
    system_reg(uc, 0, 2, 0, 2, 17 | (17 << 16) | (1ull << 37) | (1ull << 51), false);
    for (unsigned i = 0; i < 4; ++i)
        system_reg(uc, 0, 2, 1, i, UINT64_C(0x21436587abcdefff) - i, false);
    put(uc, UC_ARM64_REG_PSTATE, 0);
}

static void dispatch_code(uint32_t code[12], unsigned kind, unsigned klass) {
    sequence(code, 13, 9, 10);
    code[3] = 0xca01014a; /* EOR X10,X10,X1 */
    code[4] = 0xca00014a | klass << 16;
    code[5] = kind ? (kind == 1 ? 0xd71f0a2a : 0xd71f0e2a) : 0xd61f0220;
}

static void stop_in_modifier(void) {
    uint32_t code[12];
    dispatch_code(code, 0, 16);
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    OK(uc_mem_write(uc, DATA, pair, sizeof pair));
    put(uc, R1, pair[1]);
    put(uc, R0 + 13, DATA);
    put(uc, R0 + 10, DATA);
    put(uc, R0 + 16, 7);
    OK(uc_emu_start(uc, CODE, CODE + 16, 0, 0));
    REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + 16);
    REQUIRE(get(uc, R0 + 10) == (DATA ^ pair[1]));
    uint64_t counts[X1_COUNT];
    iuwp_x1_counters(uc, counts);
    REQUIRE(counts[X1_SITES] && !counts[X1_DISPATCH]);
    OK(uc_close(uc));
}

static void flag_edges(void) {
    /* Stress carry, zero, sign and signed overflow on both comparisons.
     * Only the final guest comparison on each path may publish flags. */
    const uint64_t sign = UINT64_C(1) << 63;
    const uint64_t rows[][4] = {
        /* key, selector, lower bound, expected NZCV nibble */
        {0, sign, DATA, 9}, {0, 1, DATA, 8}, {0, 0, DATA, 6},
        {1, 1, sign, 6}, {1, 2, sign, 9}, {1, 2, UINT64_MAX, 0},
    };
    uint32_t code[12];
    sequence(code, 13, 9, 10);
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    for (unsigned i = 0; i < sizeof rows / sizeof *rows; ++i) {
        uint64_t entry[] = {7, rows[i][0]};
        OK(uc_mem_write(uc, DATA, entry, sizeof entry));
        put(uc, R1, rows[i][1]);
        put(uc, R0 + 13, DATA);
        put(uc, R0 + 10, rows[i][2]);
        OK(uc_emu_start(uc, CODE, CODE + END, 0, 0));
        uint64_t flags = 0;
        OK(uc_reg_read(uc, UC_ARM64_REG_NZCV, &flags));
        REQUIRE((flags >> 28) == rows[i][3]);
    }
    uint64_t counts[X1_COUNT];
    iuwp_x1_counters(uc, counts);
    REQUIRE(counts[X1_FUSED] == 2 && counts[X1_EMPTY] == 2);
    OK(uc_close(uc));
}

typedef struct {
    uint64_t counts[X1_COUNT];
    double microseconds;
} CacheProbe;

static void dispatch(unsigned kind, unsigned seed, unsigned klass, bool invalidate,
                     CacheProbe *probe) {
    uint32_t code[12];
    dispatch_code(code, kind, klass);
    Result results[2] = {0};
    for (unsigned path = 0; path < 2; ++path) {
        Result *r = &results[path];
        uc_engine *uc = open_cpu_fixture(PAGE, code, sizeof code, true, true);
        configure(uc);
        if (path) iuwp_enable_identity_ram(uc);
        uint64_t counts[X1_COUNT];
        const uint64_t sel = UINT64_C(0xfedcba9876543210);
        const uint64_t cls = UINT64_C(0x188008188);
        uint64_t mod = DATA ^ sel ^ cls;
        put(uc, R1, sel);
        put(uc, R0 + klass, cls);
        Poll p = { iuwp_attach_budget(uc, seed, CODE, CODE + PAGE, true), r };
        iuwp_bind_poll(uc, stop, &p);
        for (int pass = 0; pass < (invalidate ? 2 : 1); ++pass) {
            uint64_t addr = CODE + (pass ? 44 : 36);
            uint64_t entry[] = { addr, sel };
            if (pass) {
                /* Only change the second modifier instruction. */
                unsigned other = klass == 16 ? 15 : 16;
                uint32_t word = 0xca00014a | other << 16;
                put(uc, R0 + other, cls + 1);
                mod = DATA ^ sel ^ (cls + 1);
                OK(uc_mem_write(uc, CODE + 16, &word, 4));
                OK(uc_ctl_remove_cache(uc, CODE + 16, CODE + 20));
            }
            if (kind) {
                REQUIRE(iuwp_loader_pauth(uc, kind == 1 ? 0 : 1, addr, mod, entry));
                REQUIRE(entry[0] != addr);
                if (kind == 3) entry[0] ^= UINT64_C(1) << 52;
                if (kind == 4) {
                    /* The same operation must trap at its own PC when EL3
                     * disables authentication after the target was signed. */
                    uc_arm64_cp_reg scr = {1, 1, 3, 6, 0, 0};
                    OK(uc_reg_read(uc, UC_ARM64_REG_CP_REG, &scr));
                    scr.val &= ~(1ull << 17);
                    OK(uc_reg_write(uc, UC_ARM64_REG_CP_REG, &scr));
                }
            }
            OK(uc_mem_write(uc, DATA, entry, sizeof entry));
            put(uc, R0 + 10, DATA);
            put(uc, R0 + 13, DATA);
            LARGE_INTEGER begin, end, frequency;
            if (path && probe) REQUIRE(QueryPerformanceCounter(&begin));
            r->error = uc_emu_start(uc, CODE, CODE + END, 0, 0);
            if (path && probe) {
                REQUIRE(QueryPerformanceCounter(&end));
                REQUIRE(QueryPerformanceFrequency(&frequency));
                probe->microseconds = (end.QuadPart - begin.QuadPart) * 1e6 / frequency.QuadPart;
            }
            if (r->polls) {
                REQUIRE(r->error == UC_ERR_OK);
                *p.budget = 0;
                r->error = uc_emu_start(uc, r->poll.pc, CODE + END, 0, 0);
            }
            snapshot(uc, *p.budget, &r->exit);
            REQUIRE(r->exit.x[10] == mod);
            if (kind == 3) REQUIRE(r->error == UC_ERR_FETCH_UNMAPPED);
            else if (kind == 4) {
                REQUIRE(r->error == UC_ERR_EXCEPTION);
                REQUIRE(r->exit.pc == CODE + 20);
            }
            else {
                REQUIRE(r->error == UC_ERR_OK);
                REQUIRE(r->exit.x[2] == (pass ? 3 : 2));
            }
            iuwp_x1_counters(uc, counts);
            if (!path) REQUIRE(!counts[X1_SITES]);
            if (path && !seed) {
                if (!probe || getenv("IUWP_REGION_STATS")) {
                    REQUIRE(counts[X1_DISPATCH] == 1u + pass);
                    REQUIRE(counts[X1_REFUND] == (kind == 4));
                }
                REQUIRE(counts[X1_GENERATED] + counts[X1_LOADED] == 1u + pass);
                if (probe) memcpy(probe->counts, counts, sizeof counts);
            }
        }
        OK(uc_close(uc));
    }
    REQUIRE(!memcmp(results, results + 1, sizeof(Result)));
}

#include "check-fields.inc"

int main(int argc, char **argv) {
    if (argc == 2) {
        REQUIRE(!strcmp(argv[1], "dispatch") || !strcmp(argv[1], "alternate"));
        CacheProbe probe = {0};
        dispatch(2, 0, !strcmp(argv[1], "dispatch") ? 16 : 15, false, &probe);
        printf("%llu %llu %llu %llu %.3f\n", probe.counts[X1_GENERATED], probe.counts[X1_LOADED],
               probe.counts[X1_SAVED], probe.counts[X1_REJECTED], probe.microseconds);
        return 0;
    }
    const unsigned seeds[] = {0, 0x7ffc, 0x7ffb, 0x7ffa, 0x7ff9, 0x7ffe0000, 0x7ffd0000, 0x7ffc0000};
    unsigned total = check_fields();
    for (unsigned variant = 0; variant < 2; ++variant)
        for (unsigned depth = 1; depth <= 16; depth *= 4)
            for (unsigned outcome = 1; outcome <= 4; ++outcome)
                for (unsigned i = 0; i < sizeof seeds / sizeof *seeds; ++i) {
                    compare(variant, depth, outcome, seeds[i]);
                    ++total;
                }
    for (unsigned kind = 0; kind < 4; ++kind) {
        for (unsigned i = 0; i < sizeof seeds / sizeof *seeds; ++i) {
            dispatch(kind, seeds[i], 16, false, NULL);
            ++total;
        }
    }
    dispatch(2, 0, 16, true, NULL);
    dispatch(4, 0, 16, false, NULL);
    stop_in_modifier();
    flag_edges();
    invalidate_tail();
    reject_unavailable_tail(true);
    reject_unavailable_tail(false);
    printf("%u differential cases plus traps, flags, code changes and stop guards passed\n", total);
    return 0;
}

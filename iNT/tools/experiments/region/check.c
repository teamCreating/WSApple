// SPDX-License-Identifier: GPL-3.0-only
// Differential X1 tests. Both paths use the same virtual TLB and scheduler.
#include "../../../tests/unicorn_pair_fixture.h"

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

int main(void) {
    const unsigned seeds[] = {0, 0x7ffc, 0x7ffb, 0x7ffa, 0x7ff9, 0x7ffe0000, 0x7ffd0000, 0x7ffc0000};
    unsigned total = 0;
    for (unsigned variant = 0; variant < 2; ++variant)
        for (unsigned depth = 1; depth <= 16; depth *= 4)
            for (unsigned outcome = 1; outcome <= 4; ++outcome)
                for (unsigned i = 0; i < sizeof seeds / sizeof *seeds; ++i) {
                    compare(variant, depth, outcome, seeds[i]);
                    ++total;
                }
    invalidate_tail();
    reject_unavailable_tail(true);
    reject_unavailable_tail(false);
    printf("%u differential cases, tail invalidation and two guard cases passed\n", total);
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-only
#include "unicorn_pair_fixture.h"

extern void iuwp_enable_identity_ram(uc_engine *);
extern uint64_t iuwp_indirect_links(void);
extern uint64_t iuwp_conditional_sites(void);
extern void iuwp_dispatch_stats(uc_engine *, uint64_t[15]);

enum { page = 16384 };
static const uint64_t target = CODE + page, other = CODE + 2 * page, stop = CODE + 256;

static void block(uc_engine *uc, uint64_t pc, unsigned step) {
    const uint32_t code[] = {
        0x91000000 | step << 10, // add x0,x0,#step
        0x14000000 | (uint32_t)(((stop - pc - 4) >> 2) & 0x03ffffff), // b stop
    };
    OK(uc_mem_write(uc, pc, code, sizeof code));
}

static void jump(uc_engine *uc, uint64_t dest, unsigned step, uc_err error) {
    put(uc, R0, 0);
    put(uc, R1, dest);
    REQUIRE(uc_emu_start(uc, CODE, stop, 0, 0) == error);
    REQUIRE(get(uc, R0) == step);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == (error ? dest : stop));
}

static void exercise(uint32_t branch, bool in_cache, bool instrument) {
    uc_engine *uc = open_engine(page, &branch, sizeof branch);
    uint64_t base = in_cache ? CODE : DATA;
    uint32_t *budget = iuwp_attach_budget(uc, 0, base, base + 3 * page, true);
    iuwp_bind_poll(uc, reset_budget, budget);
    iuwp_enable_identity_ram(uc);
    uint64_t stats[15] = {0};
    if (instrument) iuwp_dispatch_stats(uc, stats);
    OK(uc_mem_map(uc, target, page, UC_PROT_ALL));
    OK(uc_mem_map(uc, other, page, UC_PROT_ALL));
    block(uc, target, 7);
    block(uc, other, 13);
    uint64_t links = iuwp_indirect_links();
    for (unsigned i = 0; i < 32; ++i) {
        jump(uc, target, 7, UC_ERR_OK);
        jump(uc, other, 13, UC_ERR_OK);
    }
    if (branch == 0xd63f0020) REQUIRE(get(uc, UC_ARM64_REG_X30) == CODE + 4);
    REQUIRE(iuwp_indirect_links() - links == !instrument);
    if (instrument) REQUIRE(stats[3] + stats[6] + stats[9] > 0);
    OK(uc_mem_protect(uc, target, page, UC_PROT_READ));
    jump(uc, target, 0, UC_ERR_FETCH_PROT);
    jump(uc, other, 13, UC_ERR_OK);
    OK(uc_mem_protect(uc, target, page, UC_PROT_ALL));
    jump(uc, target, 7, UC_ERR_OK);
    OK(uc_ctl_remove_cache(uc, target, target + 8));
    block(uc, target, 17);
    jump(uc, target, 17, UC_ERR_OK);
    OK(uc_mem_unmap(uc, target, page));
    jump(uc, target, 0, UC_ERR_FETCH_UNMAPPED);
    OK(uc_mem_map(uc, target, page, UC_PROT_ALL));
    block(uc, target, 11);
    jump(uc, target, 11, UC_ERR_OK);
    OK(uc_ctl_flush_tb(uc));
    jump(uc, other, 13, UC_ERR_OK);
    jump(uc, target, 11, UC_ERR_OK);
    OK(uc_close(uc));
}

static void halt(uc_engine *uc, uint64_t pc, uint32_t size, void *opaque) {
    REQUIRE(pc == target && size == 8);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == pc);
    ++*(unsigned *)opaque;
    OK(uc_emu_stop(uc));
}

static void linked_poll(bool cross_domain) {
    // BLR X30 must read its old target before replacing the link register.
    const uint32_t branch = 0xd63f03c0;
    uc_engine *uc = open_engine(page, &branch, sizeof branch);
    uint32_t *budget = iuwp_attach_budget(uc, 0, CODE,
                                          cross_domain ? target : target + page, true);
    unsigned stops = 0;
    iuwp_bind_poll(uc, halt, &stops);
    iuwp_enable_identity_ram(uc);
    OK(uc_mem_map(uc, target, page, UC_PROT_ALL));
    block(uc, target, 3);
    uint64_t links = iuwp_indirect_links();
    for (unsigned n = 0; n < 3; ++n) {
        *budget = n == 1 ? 0x7ffe0000 : 0;
        put(uc, UC_ARM64_REG_X30, target);
        put(uc, R0, 0);
        OK(uc_emu_start(uc, CODE, stop, 0, 0));
        REQUIRE(get(uc, UC_ARM64_REG_X30) == CODE + 4);
        REQUIRE(get(uc, UC_ARM64_REG_PC) == (n == 1 ? target : stop));
        REQUIRE(get(uc, R0) == (n == 1 ? 0 : 3));
    }
    REQUIRE(stops == 1);
    REQUIRE(iuwp_indirect_links() - links == !cross_domain);
    OK(uc_close(uc));
}

static void conditional(uint32_t branch, bool compare) {
    // The two exits lead to independent pages. Only the taken edge uses
    // the conditional displacement. Leave the other exit hot during resets.
    const uint32_t words[] = {
        0x7100003f, // cmp w1,#0
        branch | ((page / 4 - compare) << 5),
    };
    uc_engine *uc = open_engine(page, words + !compare, sizeof(words) - 4 * !compare);
    uint32_t *budget = iuwp_attach_budget(uc, 0, CODE, target + page, true);
    unsigned stops = 0;
    iuwp_bind_poll(uc, halt, &stops);
    iuwp_enable_identity_ram(uc);
    OK(uc_mem_map(uc, target, page, UC_PROT_ALL));
    block(uc, CODE + (1 + compare) * 4, 5);
    block(uc, target, 9);
    uint64_t sites = iuwp_conditional_sites();
    for (unsigned i = 0; i < 8; ++i) {
        put(uc, R0, 0);
        put(uc, R1, i & 1);
        OK(uc_emu_start(uc, CODE, stop, 0, 0));
        REQUIRE(get(uc, R0) == (i & 1 ? 9 : 5));
    }
    REQUIRE(iuwp_conditional_sites() == sites + 1);
    *budget = 0x7ffe0000;
    put(uc, R0, 0);
    OK(uc_emu_start(uc, CODE, stop, 0, 0));
    REQUIRE(stops == 1 && get(uc, UC_ARM64_REG_PC) == target && !get(uc, R0));
    *budget = 0;
    OK(uc_mem_protect(uc, target, page, UC_PROT_READ));
    REQUIRE(uc_emu_start(uc, CODE, stop, 0, 0) == UC_ERR_FETCH_PROT);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == target && !get(uc, R0));
    jump(uc, 0, 5, UC_ERR_OK);
    OK(uc_mem_protect(uc, target, page, UC_PROT_ALL));
    jump(uc, 1, 9, UC_ERR_OK);
    OK(uc_ctl_remove_cache(uc, target, target + 8));
    block(uc, target, 17);
    jump(uc, 1, 17, UC_ERR_OK);
    jump(uc, 0, 5, UC_ERR_OK);
    OK(uc_close(uc));
}

int main(void) {
    conditional(0xb5000001, false); // CBNZ X1
    conditional(0x37000001, false); // TBNZ W1,#0
    conditional(0x54000001, true);  // B.NE after CMP
    linked_poll(false);
    linked_poll(true);
    const uint32_t branches[] = {0xd61f0020, 0xd63f0020, 0xd65f0020}; // BR, BLR, RET X1
    for (unsigned b = 0; b < 3; ++b) {
        exercise(branches[b], false, false);
        exercise(branches[b], true, false);
        exercise(branches[b], true, true);
    }
    puts("Guarded BR, BLR and RET links, alternate targets, profiling and invalidation passed");
    return 0;
}

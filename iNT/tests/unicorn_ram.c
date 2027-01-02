// SPDX-License-Identifier: GPL-3.0-only
#include "unicorn_pair_fixture.h"

extern void iuwp_enable_identity_ram(uc_engine *);
extern uc_err iuwp_paged_unmap(uc_engine *, uint64_t, uint64_t);
extern uc_err iuwp_paged_protect(uc_engine *, uint64_t, uint64_t, uint32_t);

enum { slots = 97, maxPages = 9 };
static const uint32_t program[] = {
    0xf9000040, // str x0,[x2]
    0xf9400041, // ldr x1,[x2]
};

static void transfer(uc_engine *uc, uint64_t address, uint64_t value, bool write) {
    put(uc, R2, address);
    put(uc, R0, value);
    put(uc, R1, ~value);
    OK(uc_emu_start(uc, CODE + (write ? 0 : 4), CODE + 8, 0, 0));
    REQUIRE(get(uc, R1) == value);
}

static void churn(unsigned page, bool identity) {
    uc_engine *uc = open_engine(page, program, sizeof program);
    if (identity) iuwp_enable_identity_ram(uc);
    const uint64_t base = DATA + page * 2;
    const unsigned rw = UC_PROT_READ | UC_PROT_WRITE;
    struct { unsigned pages; uint64_t value; } live[slots] = {0};
    // Insert into both ends and the middle of the virtual range. Change
    // allocation sizes so RAM offset order differs from host lookup order.
    for (unsigned round = 0; round < 5; ++round) {
        for (unsigned n = 0; n < slots; ++n) {
            unsigned i = (n * 37 + round * 13) % slots;
            uint64_t start = base + i * maxPages * page;
            if (round && (n & 1)) continue;
            if (live[i].pages) {
                OK(iuwp_paged_unmap(uc, start, live[i].pages * page));
                put(uc, R2, start);
                REQUIRE(uc_emu_start(uc, CODE + 4, CODE + 8, 0, 0) == UC_ERR_READ_UNMAPPED);
            }
            live[i].pages = 1 + (i * 5 + round) % maxPages;
            live[i].value = pair[0] + round * slots + i;
            uint64_t bytes = live[i].pages * page;
            OK(uc_mem_map(uc, start, bytes, rw));
            transfer(uc, start, 0, false);
            transfer(uc, start, live[i].value, true);
            transfer(uc, start + bytes - 8, ~live[i].value, true);
        }
        OK(uc_ctl_flush_tlb(uc));
        for (unsigned i = 0; i < slots; ++i) {
            uint64_t start = base + i * maxPages * page;
            transfer(uc, start, live[i].value, false);
            transfer(uc, start + live[i].pages * page - 8, ~live[i].value, false);
        }
    }
    // Split the last allocation into separate host blocks and replace its middle.
    uint64_t split = base + slots * maxPages * page;
    OK(uc_mem_map(uc, split, 3 * page, rw));
    transfer(uc, split, 11, true);
    transfer(uc, split + 2 * page, 33, true);
    OK(iuwp_paged_protect(uc, split + page, page, UC_PROT_READ));
    put(uc, R2, split + page);
    REQUIRE(uc_emu_start(uc, CODE, CODE + 8, 0, 0) == UC_ERR_WRITE_PROT);
    OK(iuwp_paged_unmap(uc, split + page, page));
    OK(uc_mem_map(uc, split + page, page, rw));
    transfer(uc, split + page, 22, true);
    transfer(uc, split, 11, false);
    transfer(uc, split + 2 * page, 33, false);
    OK(uc_close(uc));
}

int main(void) {
    churn(4096, false);
    churn(16384, true);
    puts("RAM allocation order, gap reuse, protection and neighboring blocks passed");
    return 0;
}

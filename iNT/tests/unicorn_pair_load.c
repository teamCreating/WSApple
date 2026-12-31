// SPDX-License-Identifier: GPL-3.0-only
// Windows x64 probe for ordinary A64 integer load pairs in the iOS engine.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unicorn/unicorn.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);
#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define OK(c) REQUIRE((c) == UC_ERR_OK)
#define CODE UINT64_C(0x100000000)
#define DATA UINT64_C(0x200000000)
enum { R0 = UC_ARM64_REG_X0, R1 = UC_ARM64_REG_X1, R2 = UC_ARM64_REG_X2 };
static const uint64_t pair[2] = {UINT64_C(0x8877665544332211), UINT64_C(0x1122334455667788)};

static void put(uc_engine *uc, int reg, uint64_t x) {
    OK(uc_reg_write(uc, reg, &x));
}
static uint64_t get(uc_engine *uc, int reg) {
    uint64_t x;
    OK(uc_reg_read(uc, reg, &x));
    return x;
}
static void reset_budget(uc_engine *uc, uint64_t pc, uint32_t size, void *arg) {
    (void)uc;
    (void)pc;
    (void)size;
    *(uint32_t *)arg = 0;
}
static bool fill(uc_engine *uc, uint64_t address, uc_mem_type type, uc_tlb_entry *entry, void *ctx) {
    (void)uc;
    (void)ctx;
    entry->paddr = address;
    // Keep the virtual entry readable so physical protection is exercised.
    entry->perms = type == UC_MEM_FETCH ? UC_PROT_EXEC : UC_PROT_READ | UC_PROT_WRITE;
    return true;
}
static uc_engine *open_fixture(unsigned page, const uint32_t *code, size_t bytes, bool cache) {
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_ctl_set_page_size(uc, page));
    if (cache) {
        uc_hook hook;
        OK(uc_ctl_tlb_mode(uc, UC_TLB_VIRTUAL));
        OK(uc_hook_add(uc, &hook, UC_HOOK_TLB_FILL, fill, NULL, 1, 0));
    }
    OK(uc_mem_map(uc, CODE, page, UC_PROT_ALL));
    OK(uc_mem_write(uc, CODE, code, bytes));
    OK(uc_mem_map(uc, DATA, page, UC_PROT_READ | UC_PROT_WRITE));
    uint32_t *counter = iuwp_attach_budget(uc, 0, cache ? CODE : 0, cache ? CODE + page : 0, true);
    iuwp_bind_poll(uc, reset_budget, counter);
    return uc;
}
static uc_engine *open_engine(unsigned page, const uint32_t *code, size_t bytes) {
    return open_fixture(page, code, bytes, true);
}
typedef struct { uint64_t address; unsigned reads; } Trace;
static void observe(uc_engine *uc, uc_mem_type type, uint64_t addr, int size, int64_t value, void *arg) {
    (void)uc;
    (void)value;
    Trace *trace = arg;
    REQUIRE(type == UC_MEM_READ && size == 8 && trace->reads < 2);
    REQUIRE(addr == trace->address + 8 * trace->reads);
    trace->reads++;
}
static void run_pair(uc_engine *uc, uint64_t address, uc_err expected) {
    put(uc, R0, 11);
    put(uc, R1, 22);
    put(uc, R2, address);
    uc_err err = uc_emu_start(uc, CODE, CODE + 4, 0, 0);
    if (err != expected) fprintf(stderr, "fault=%u wanted=%u\n", err, expected);
    REQUIRE(err == expected);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == (expected ? CODE : CODE + 4));
    REQUIRE(get(uc, R0) == (expected ? 11 : pair[0]));
    REQUIRE(get(uc, R1) == (expected ? 22 : pair[1]));
    REQUIRE(get(uc, R2) == (expected ? address : address + 16));
}

// Dedicated negative control. This mirrors the runner with no shared
// cache, which uses physical mappings and does not request a TLB flush.
static bool unflushed(unsigned page) {
    uint32_t post = 0xa8c10440;
    uc_engine *uc = open_fixture(page, &post, sizeof post, false);
    uint64_t address = DATA + page - 8;
    OK(uc_mem_write(uc, address, pair, 8));
    run_pair(uc, address, UC_ERR_READ_UNMAPPED);
    OK(uc_mem_map(uc, DATA + page, page, UC_PROT_ALL));
    OK(uc_mem_write(uc, DATA + page, pair + 1, 8));
    run_pair(uc, address, UC_ERR_OK);
    OK(uc_mem_protect(uc, DATA + page, page, UC_PROT_WRITE));
    put(uc, R0, 11);
    put(uc, R1, 22);
    put(uc, R2, address);
    uc_err err = uc_emu_start(uc, CODE, CODE + 4, 0, 0);
    REQUIRE(err == UC_ERR_OK || err == UC_ERR_READ_PROT);
    printf("page=%u no cache, no flush: %s, second=%llx\n", page, uc_strerror(err),
           (unsigned long long)get(uc, R1));
    OK(uc_ctl_flush_tlb(uc));
    run_pair(uc, address, UC_ERR_READ_PROT);
    OK(uc_close(uc));
    return err == UC_ERR_READ_PROT;
}

static uint64_t stop_on_read(uc_engine *uc, uint64_t offset, unsigned size, void *context) {
    // MMIO can split the first access. A stop must still prevent the second.
    REQUIRE(offset + size <= 8);
    ++*(unsigned *)context;
    OK(uc_emu_stop(uc));
    return 0;
}
static void boundaries(unsigned page) {
    uint32_t post = 0xa8c10440; // ldp x0,x1,[x2],#16
    uc_engine *uc = open_engine(page, &post, sizeof post);
    uint64_t next = DATA + page;
    const unsigned off[] = {0, 3, 8, page - 16};
    for (unsigned i = 0; i < sizeof off/sizeof *off; ++i) {
        OK(uc_mem_write(uc, DATA + off[i], pair, sizeof pair));
        for (unsigned repeat = 0; repeat < 2; ++repeat)
            run_pair(uc, DATA + off[i], UC_ERR_OK);
    }
    // Match the iOS cache runner's explicit soft TLB flush on permission changes.
    OK(uc_mem_protect(uc, DATA, page, UC_PROT_WRITE));
    OK(uc_ctl_flush_tlb(uc));
    run_pair(uc, DATA, UC_ERR_READ_PROT);
    OK(uc_mem_protect(uc, DATA, page, UC_PROT_READ | UC_PROT_WRITE));
    OK(uc_ctl_flush_tlb(uc));
    OK(uc_mem_write(uc, next - 8, pair, 8));
    run_pair(uc, next - 8, UC_ERR_READ_UNMAPPED);
    OK(uc_mem_map(uc, next, page, UC_PROT_ALL));
    OK(uc_mem_write(uc, next, pair + 1, 8));
    run_pair(uc, next - 8, UC_ERR_OK);
    OK(uc_mem_protect(uc, next, page, UC_PROT_WRITE));
    OK(uc_ctl_flush_tlb(uc));
    run_pair(uc, next - 8, UC_ERR_READ_PROT);
    OK(uc_mem_protect(uc, next, page, UC_PROT_READ));
    OK(uc_ctl_flush_tlb(uc));
    run_pair(uc, next - 8, UC_ERR_OK);
    OK(uc_mem_write(uc, next - 11, pair, sizeof pair));
    run_pair(uc, next - 11, UC_ERR_OK);
    OK(uc_close(uc));

    uc = open_engine(page, &post, sizeof post);
    uc_hook hook;
    Trace t = {.address = DATA};
    OK(uc_hook_add(uc, &hook, UC_HOOK_MEM_READ, observe, &t, 1, 0));
    OK(uc_mem_write(uc, DATA, pair, sizeof pair));
    run_pair(uc, DATA, UC_ERR_OK);
    REQUIRE(t.reads == 2);
    OK(uc_close(uc));

    uc = open_engine(page, &post, sizeof post);
    unsigned callbacks = 0;
    OK(uc_mmio_map(uc, next, page, stop_on_read, &callbacks, NULL, NULL));
    put(uc, R0, 11);
    put(uc, R1, 22);
    put(uc, R2, next);
    OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
    REQUIRE(callbacks && get(uc, UC_ARM64_REG_PC) == CODE);
    REQUIRE(get(uc, R0) == 11 && get(uc, R1) == 22 && get(uc, R2) == next);
    OK(uc_close(uc));

    uint32_t alias = 0xa9400442; // ldp x2,x1,[x2]
    uc = open_engine(page, &alias, sizeof alias);
    OK(uc_mem_write(uc, DATA, pair, sizeof pair));
    for (int n = 0; n < 2; ++n) {
        put(uc, R2, DATA);
        OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
        REQUIRE(get(uc, R2) == pair[0] && get(uc, R1) == pair[1]);
    }
    OK(uc_close(uc));
}

static uint64_t cycles(void) {
    ULONG64 result;
    REQUIRE(QueryThreadCycleTime(GetCurrentThread(), &result));
    return result;
}
static void bench(uint32_t instruction, unsigned skew, const char *name) {
    enum { Loads = 8, Reps = 100000 };
    uint32_t code[Loads * 3 + 2];
    uint64_t data[Loads * 2], even = 0, odd = 0;
    for (unsigned i = 0; i < Loads; ++i) {
        code[i*3] = instruction | (i << 16); // ldp/ldnp x0,x1,[x2,#16*i]
        code[i*3+1] = 0x8b000063; // add x3,x3,x0
        code[i*3+2] = 0x8b010084; // add x4,x4,x1
        even += data[i*2] = pair[0] + i;
        odd += data[i*2+1] = pair[1] - i;
    }
    code[Loads*3] = 0xf10004a5; // subs x5,x5,#1
    code[Loads*3+1] = 0x54000001 | ((0u - (Loads*3+1)) & 0x7ffff) << 5; // b.ne loop
    uc_engine *uc = open_engine(16384, code, sizeof code);
    OK(uc_mem_write(uc, DATA + skew, data, sizeof data));
    put(uc, R2, DATA + skew);
    for (unsigned i = 0; i <= 5; ++i) {
        put(uc, UC_ARM64_REG_X3, 0);
        put(uc, UC_ARM64_REG_X4, 0);
        put(uc, UC_ARM64_REG_X5, Reps);
        uint64_t before = cycles();
        OK(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
        uint64_t elapsed = cycles() - before;
        REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + sizeof code);
        REQUIRE(get(uc, UC_ARM64_REG_X3) == even * Reps);
        REQUIRE(get(uc, UC_ARM64_REG_X4) == odd * Reps);
        REQUIRE(get(uc, UC_ARM64_REG_X5) == 0 && get(uc, R2) == DATA + skew);
        if (i) printf("%s,%u,%.5f\n", name, i, (double)elapsed / (Loads * Reps));
    }
    OK(uc_close(uc));
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--unflushed")) {
        bool small = unflushed(4096), large = unflushed(16384);
        return small && large ? 0 : 3;
    }
    if (argc == 2 && !strcmp(argv[1], "--bench")) {
        bench(0xa9400440, 0, "ldp");
        bench(0xa8400440, 0, "ldnp");
        bench(0xa9400440, 8, "ldp_plus8");
    } else {
        boundaries(4096);
        boundaries(16384);
        puts("LDP page boundaries, faults, restart, alias and callback order passed");
    }
    return 0;
}

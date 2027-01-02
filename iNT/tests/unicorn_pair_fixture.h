// SPDX-License-Identifier: GPL-3.0-only
#pragma once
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
static uc_engine *open_cpu_fixture(unsigned page, const uint32_t *code, size_t bytes, bool cache,
                                   bool max_cpu) {
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_ctl_set_page_size(uc, page));
    if (max_cpu) OK(uc_ctl_set_cpu_model(uc, UC_CPU_ARM64_MAX));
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
static inline uc_engine *open_fixture(unsigned page, const uint32_t *code, size_t bytes, bool cache) {
    return open_cpu_fixture(page, code, bytes, cache, false);
}
static inline uc_engine *open_engine(unsigned page, const uint32_t *code, size_t bytes) {
    return open_fixture(page, code, bytes, true);
}

static inline uint64_t cycles(void) {
    ULONG64 result;
    REQUIRE(QueryThreadCycleTime(GetCurrentThread(), &result));
    return result;
}

/* Exercise the permanent poll and removable block hooks on the same engine. */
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

#define CODE UINT64_C(0x100001000)

static void check(uc_err err) {
    if (err != UC_ERR_OK) {
        fprintf(stderr, "Unicorn: %s\n", uc_strerror(err));
        exit(1);
    }
}

static void poll_block(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    unsigned *hits = data;
    uint64_t actual = 0, x0 = 0;
    check(uc_reg_read(uc, UC_ARM64_REG_PC, &actual));
    check(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
    if (++*hits != 1 || actual != pc || pc != CODE + 8 || size != 8 || x0 != 1) {
        fprintf(stderr, "unexpected poll at %llx, size %u, x0 %llu\n",
                (unsigned long long)pc, size, (unsigned long long)x0);
        exit(2);
    }
    check(uc_emu_stop(uc));
}

static void observe(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    (void)uc;
    if (pc != CODE || size != 8) exit(3);
    ++*(unsigned *)data;
}

enum { BATCH = 8192 };
struct ring {
    unsigned blocks, remaining;
    uint32_t *counter;
};

static void refill(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    struct ring *r = data;
    if (!r->remaining || pc != CODE + 8 * (r->blocks - 1) ||
        size != 8 || *r->counter != 0x80004000u) exit(5);
    if (--r->remaining == 0) check(uc_emu_stop(uc));
    else *r->counter = 0x60000000u;
}

static ULONG64 cycles(void) {
    ULONG64 t;
    if (!QueryThreadCycleTime(GetCurrentThread(), &t)) exit(6);
    return t;
}

/* Run to a precise block budget, with several returning polls before
 * the last callback stops the engine just before the final ADD. */
static void direct_ring(unsigned blocks, bool bench) {
    uint32_t code[2 * 1024];
    for (unsigned i = 0; i < blocks; ++i) {
        code[2*i] = 0x91000400; /* add x0,x0,#1 */
        int delta = i + 1 == blocks ? -(int)(2*i + 1) : 1;
        code[2*i+1] = 0x14000000u | ((uint32_t)delta & 0x03ffffff);
    }
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_mem_map(uc, CODE, sizeof code, UC_PROT_ALL));
    check(uc_mem_write(uc, CODE, code, blocks * 8));
    struct ring r = {blocks, 0, iuwp_attach_budget(uc, 0, 0, 0, true)};
    iuwp_bind_poll(uc, refill, &r);
    for (unsigned i = 0; i <= (bench ? 7u : 0u); ++i) {
        uint64_t x0 = 0, pc = 0;
        unsigned batches = i ? 256 : 4;
        check(uc_reg_write(uc, UC_ARM64_REG_X0, &x0));
        *r.counter = 0x60000000u;
        r.remaining = batches;
        ULONG64 start = cycles();
        check(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
        ULONG64 elapsed = cycles() - start;
        check(uc_reg_read(uc, UC_ARM64_REG_PC, &pc));
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
        if (r.remaining || pc != CODE + 8 * (blocks - 1) ||
            x0 != BATCH * batches - 1 || *r.counter != 0x80004000u) exit(7);
        if (i) printf("%u,%u,%u,%llu\n", blocks, i, batches * BATCH,
                      (unsigned long long)elapsed);
    }
    if (blocks == 1 && !bench) {
        /* Keep refilling on counter overflow. The timer must break
         * the directly linked loop independently of the allowances. */
        size_t timeout = 0;
        r.remaining = UINT32_MAX;
        *r.counter = 0x60000000u;
        check(uc_emu_start(uc, CODE, CODE + sizeof code, 20000, 0));
        check(uc_query(uc, UC_QUERY_TIMEOUT, &timeout));
        if (!timeout || !r.remaining) exit(9);
    }
    check(uc_close(uc));
}

int main(int argc, char **argv) {
    bool bench = argc == 2 && strcmp(argv[1], "--bench") == 0;
    if (argc != 1 && !bench) return 8;
    const uint32_t code[] = {
        0x91000400, /* add x0, x0, #1 */
        0x14000001, /* b second */
        0x91000800, /* second: add x0, x0, #2 */
        0x14000001, /* b end */
    };
    uc_engine *uc;
    uc_hook hook;
    unsigned polls = 0, observed = 0;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_mem_map(uc, CODE, 4096, UC_PROT_ALL));
    check(uc_mem_write(uc, CODE, code, sizeof code));
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, poll_block, &polls);
    check(uc_hook_add(uc, &hook, UC_HOOK_BLOCK, observe, &observed, CODE, CODE + 4));

    /* Overflow on the second block by block count, instruction count, or both. */
    const uint32_t seeds[] = {0x7ffe0000, 0x7ffc, 0x7ffe7ffc, 0};
    for (unsigned i = 0; i < sizeof seeds / sizeof seeds[0]; ++i) {
        if (i == 1) check(uc_hook_del(uc, hook));
        uint64_t x0 = 0, pc = 0;
        check(uc_reg_write(uc, UC_ARM64_REG_X0, &x0));
        *counter = seeds[i];
        polls = 0;
        check(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
        check(uc_reg_read(uc, UC_ARM64_REG_PC, &pc));
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
        bool stopped = seeds[i] != 0;
        if (polls != stopped || observed != 1 || *counter != seeds[i] + 0x20004 ||
            pc != CODE + (stopped ? 8 : sizeof code) || x0 != (stopped ? 1 : 3)) {
            fprintf(stderr, "case %u: polls %u, hooks %u, count %x, pc %llx, x0 %llu\n",
                    i, polls, observed, *counter, (unsigned long long)pc, (unsigned long long)x0);
            return 4;
        }
    }
    check(uc_close(uc));
    direct_ring(1, bench);
    direct_ring(64, bench);
    direct_ring(1024, bench);
    if (!bench) puts("block and instruction budgets, PC, hook removal and resume passed");
    return 0;
}

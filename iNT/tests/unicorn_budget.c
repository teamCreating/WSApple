/* Exercise the permanent poll and removable block hooks on the same engine. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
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

static void resume_block(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    uint32_t *counter = data;
    uint64_t actual, input;
    check(uc_reg_read(uc, UC_ARM64_REG_PC, &actual));
    check(uc_reg_read(uc, UC_ARM64_REG_X0, &input));
    if (pc != CODE + 8 || actual != pc || size != 8 || input != 1 ||
        *counter != 0x80000004u) exit(5);
    // A chained successor must use the callback's input even when the
    // predecessor forwarded the old value in a host register.
    input = 90;
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &input));
    *counter = 0;
}

int main(void) {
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
    iuwp_bind_poll(uc, resume_block, counter);
    for (unsigned i = 0; i < 8; ++i) {
        uint64_t x0 = 0, pc = 0;
        check(uc_reg_write(uc, UC_ARM64_REG_X0, &x0));
        *counter = 0x7ffe0000;
        check(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
        check(uc_reg_read(uc, UC_ARM64_REG_PC, &pc));
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
        if (pc != CODE + sizeof code || x0 != 92 || *counter) return 6;
    }
    check(uc_close(uc));
    puts("block and instruction budgets, PC, hook removal and resume passed");
    return 0;
}

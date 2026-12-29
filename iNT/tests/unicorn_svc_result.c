/* Compare the active CPU after restore and during actual A64 SVC returns. */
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
extern void iuwp_svc_result(uc_engine *, uint64_t, bool, bool, uint32_t);

enum { CODE = 0x100000, COUNT = 4096, CARRY = 1 << 29 };
static const uint64_t initial = UINT64_C(0x98765432fffffff0);
static const uint32_t loop[] = {
    0xd4001001, /* svc #0x80 */
    0x9a1f014a, /* adc x10, x10, xzr */
    0xd1000529, /* sub x9, x9, #1 */
    0xb5ffffa9  /* cbnz x9, -12 */
};

static void check(uc_err err) {
    if (err) {
        fprintf(stderr, "%s\n", uc_strerror(err));
        exit(1);
    }
}

static uint64_t reg(uc_engine *uc, int id) {
    uint64_t value = 0;
    check(uc_reg_read(uc, id, &value));
    return value;
}

static void write_result(uc_engine *uc, bool fast, uint64_t value, bool error,
                         bool present, uint32_t second) {
    if (fast) {
        iuwp_svc_result(uc, value, error, present, second);
        return;
    }
    static const int bank[] = {UC_ARM64_REG_X0, UC_ARM64_REG_NZCV, UC_ARM64_REG_X1};
    uint64_t flags = (reg(uc, UC_ARM64_REG_NZCV) & ~CARRY) | (error ? CARRY : 0);
    uint64_t x1 = second;
    void *values[] = {&value, &flags, &x1};
    check(uc_reg_write_batch(uc, bank, values, present ? 3 : 2));
}

static void restored(uc_engine *uc) {
    uc_context *ctx;
    check(uc_context_alloc(uc, &ctx));
    uint64_t pc = CODE, zero = 0;
    check(uc_reg_write(uc, UC_ARM64_REG_PC, &pc));
    check(uc_reg_write(uc, UC_ARM64_REG_X2, &initial));
    for (unsigned n = 0; n < 16; ++n) {
        uint64_t flags = (uint64_t)n << 28;
        check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &flags));
        check(uc_reg_write(uc, UC_ARM64_REG_X1, &initial));
        check(uc_context_save(uc, ctx));
        for (int i = 0; i < 12; ++i) {
            bool error = i & 2;
            uint32_t second = i < 8 ? UINT32_MAX : 0;
            check(uc_reg_write(uc, UC_ARM64_REG_X1, &zero));
            check(uc_context_restore(uc, ctx));
            write_result(uc, i & 1, initial + i / 2, error, i >= 4, second);
            if (reg(uc, UC_ARM64_REG_X0) != initial + i / 2 ||
                reg(uc, UC_ARM64_REG_X1) != (i >= 4 ? second : initial) ||
                reg(uc, UC_ARM64_REG_NZCV) != ((flags & ~CARRY) | (error ? CARRY : 0)) ||
                reg(uc, UC_ARM64_REG_X2) != initial || reg(uc, UC_ARM64_REG_PC) != pc)
                exit(2);
        }
    }
    check(uc_context_free(ctx));
}

struct trial { unsigned calls, mode; bool fast; };

static void interrupt(uc_engine *uc, uint32_t code, void *data) {
    struct trial *t = data;
    uint64_t pc = reg(uc, UC_ARM64_REG_PC);
    uint32_t instruction;
    check(uc_mem_read(uc, pc - 4, &instruction, sizeof instruction));
    if (code != 2 || pc != CODE + 4 || instruction != loop[0]) exit(3);
    unsigned i = ++t->calls;
    write_result(uc, t->fast, initial + i, t->mode == 1 || (t->mode == 3 && (i & 1)),
                 t->mode == 2 || (t->mode == 3 && !(i & 1)), i);
}

static void unexpected_poll(uc_engine *uc, uint64_t pc, uint32_t size, void *opaque) {
    (void)uc; (void)pc; (void)size; (void)opaque;
    exit(7);
}

static ULONG64 cycles(void) {
    ULONG64 c;
    if (!QueryThreadCycleTime(GetCurrentThread(), &c)) exit(5);
    return c;
}

int main(int argc, char **argv) {
    bool timing = argc == 2 && !strcmp(argv[1], "--bench");
    uc_engine *uc;
    uc_hook hook;
    struct trial t = {0};
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_mem_map(uc, CODE, 16384, UC_PROT_ALL));
    check(uc_mem_write(uc, CODE, loop, sizeof loop));
    restored(uc);
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, unexpected_poll, NULL);
    check(uc_hook_add(uc, &hook, UC_HOOK_INTR, interrupt, &t, 1, 0));
    const char *names[] = {"success", "error", "double", "mixed"};
    for (unsigned mode = 0; mode < 4; ++mode) {
        t.mode = mode;
        uint32_t budget = 0;
        for (int pair = -1; pair < (timing ? 24 : 1); ++pair) {
            for (int side = 0; side < 2; ++side) {
                t.fast = (pair & 1) ^ side;
                t.calls = 0;
                uint64_t count = COUNT, zero = 0;
                check(uc_reg_write(uc, UC_ARM64_REG_X9, &count));
                check(uc_reg_write(uc, UC_ARM64_REG_X10, &zero));
                check(uc_reg_write(uc, UC_ARM64_REG_X1, &initial));
                check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &zero));
                *counter = 0;
                ULONG64 start = cycles();
                check(uc_emu_start(uc, CODE, CODE + sizeof loop, 0, 0));
                ULONG64 elapsed = cycles() - start;
                if (pair == -1 && !side) budget = *counter;
                if (t.calls != COUNT || *counter != budget || (budget & 0xffff) != COUNT * 4 ||
                    reg(uc, UC_ARM64_REG_X9) || reg(uc, UC_ARM64_REG_X0) != initial + COUNT ||
                    reg(uc, UC_ARM64_REG_X1) != (mode >= 2 ? COUNT : initial) ||
                    reg(uc, UC_ARM64_REG_X10) != (mode == 1 ? COUNT : mode == 3 ? COUNT / 2 : 0))
                    return 6;
                if (timing && pair >= 0)
                    printf("%s,%d,%d,%u,%u,%llu\n", names[mode], pair, t.fast,
                           t.calls, budget, elapsed);
            }
        }
    }
    check(uc_close(uc));
    return 0;
}

/* Same A64 loop, SVC checks and instruction budget for both register paths.
 * Optional timings cover the emulator and callback, not Darwin dispatch. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unicorn/unicorn.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern int32_t iuwp_svc_registers(uc_engine *, uint64_t[8]);

enum { CODE = 0x100000, COUNT = 4096 };
static const uint64_t initial = UINT64_C(0x98765432fffffff0);
static const uint32_t loop[] = {
    0x91000400, /* add x0, x0, #1 */
    0xd4001001, /* svc #0x80 */
    0xd1000529, /* sub x9, x9, #1 */
    0xb5ffffa9, /* cbnz x9, -12 */
};

struct trial {
    uint64_t number;
    unsigned calls;
    bool fast;
};

static void check(uc_err err) {
    if (err) {
        fprintf(stderr, "%s\n", uc_strerror(err));
        exit(1);
    }
}

static int32_t reference(uc_engine *uc, uint64_t args[8]) {
    uint64_t x16 = 0;
    check(uc_reg_read(uc, UC_ARM64_REG_X16, &x16));
    int32_t number = (int32_t)x16;
    if (number != -3 && number != -4) {
        static const int bank[] = {
            UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
            UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7
        };
        void *values[8];
        for (unsigned i = 0; i < 8; ++i) values[i] = &args[i];
        check(uc_reg_read_batch(uc, bank, values, 8));
    }
    return number;
}

static void interrupt(uc_engine *uc, uint32_t code, void *data) {
    struct trial *t = data;
    uint64_t pc = 0, args[8] = {0};
    uint32_t instruction;
    check(uc_reg_read(uc, UC_ARM64_REG_PC, &pc));
    check(uc_mem_read(uc, pc - 4, &instruction, sizeof instruction));
    if (code != 2 || pc != CODE + 8 || instruction != loop[1]) exit(2);
    int32_t n = t->fast ? iuwp_svc_registers(uc, args) : reference(uc, args);
    if (n != (int32_t)t->number) exit(3);
    ++t->calls;
    for (unsigned i = 0; i < 8; ++i) {
        uint64_t expected = initial + (i ? i : t->calls);
        if (args[i] != ((n == -3 || n == -4) ? 0 : expected)) exit(4);
    }
}

extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);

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
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, unexpected_poll, NULL);
    check(uc_hook_add(uc, &hook, UC_HOOK_INTR, interrupt, &t, 1, 0));
    const uint64_t numbers[] = {
        5, 75, 220, UINT64_MAX - 28, UINT64_MAX - 30, 0x12345678fffffffdull, UINT64_MAX - 3
    };
    for (unsigned k = 0; k < sizeof numbers / sizeof *numbers; ++k) {
        t.number = numbers[k];
        check(uc_reg_write(uc, UC_ARM64_REG_X16, &t.number));
        for (unsigned i = 1; i < 8; ++i) {
            uint64_t value = initial + i;
            check(uc_reg_write(uc, UC_ARM64_REG_X0 + i, &value));
        }
        uint32_t budget = 0;
        for (int pair = -1; pair < (timing ? 24 : 1); ++pair) {
            for (int side = 0; side < 2; ++side) {
                t.fast = (pair & 1) ^ side;
                t.calls = 0;
                uint64_t count = COUNT, value = initial;
                check(uc_reg_write(uc, UC_ARM64_REG_X9, &count));
                check(uc_reg_write(uc, UC_ARM64_REG_X0, &value));
                *counter = 0;
                ULONG64 start = cycles();
                check(uc_emu_start(uc, CODE, CODE + sizeof loop, 0, 0));
                ULONG64 elapsed = cycles() - start;
                check(uc_reg_read(uc, UC_ARM64_REG_X0, &value));
                check(uc_reg_read(uc, UC_ARM64_REG_X9, &count));
                if (pair == -1 && !side) budget = *counter;
                if (count || value != initial + COUNT || t.calls != COUNT ||
                    *counter != budget || (budget & 0xffff) != COUNT * 4) {
                    fprintf(stderr, "count=%llu x0=%llx calls=%u budget=%x initial=%x\n",
                            count, value, t.calls, *counter, budget);
                    return 6;
                }
                if (timing && pair >= 0)
                    printf("%d,%d,%d,%u,%u,%llu\n", (int32_t)t.number, pair, t.fast,
                           t.calls, budget, elapsed);
            }
        }
    }
    check(uc_close(uc));
    return 0;
}

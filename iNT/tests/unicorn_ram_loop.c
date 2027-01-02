// SPDX-License-Identifier: GPL-3.0-only
#include "unicorn_pair_fixture.h"

extern void iuwp_enable_identity_ram(uc_engine *);
extern uint64_t iuwp_ram_loop_steps(uc_engine *);

enum { page = 16384, R3 = UC_ARM64_REG_X3 };
static const uint32_t fill64[] = {
    0xad000060, 0xad010060, 0x91010063, 0xf1010042, 0x54ffff88,
};
static const uint32_t pattern[] = {
    0xac000460, 0xac010460, 0x91010063, 0xf1010042, 0x54ffff88,
};
static const uint32_t fill8[] = { 0xf8008461, 0xf1002042, 0x54ffffc2 };
static const uint32_t fill1[] = { 0x38001461, 0xf1000442, 0x54ffffc1 };
static const uint32_t copy32[] = {
    0xad000460, 0x91008063, 0xac400420, 0x91008021, 0xf1008042, 0x54ffff68,
};

typedef struct {
    uint64_t pc, flags, src, dst, count, q[4];
    unsigned charge, polls, writes;
    uc_err error;
    unsigned char ram[page * 2];
} Result;

static void on_poll(uc_engine *uc, uint64_t pc, uint32_t size, void *arg) {
    REQUIRE(pc == CODE && size >= 12);
    ++((Result *)arg)->polls;
    OK(uc_emu_stop(uc));
}
static void on_write(uc_engine *uc, uc_mem_type type, uint64_t addr, int size,
                     int64_t value, void *arg) {
    (void)uc; (void)type; (void)addr; (void)size; (void)value;
    ++((Result *)arg)->writes;
}

/* Compare to the ordinary body, including the first fault, live vector
 * pipeline and scheduler state. No dependence on wall clock speed. */
static void compare(const uint32_t *code, size_t bytes, uint64_t src, unsigned dst,
                    unsigned count, unsigned seed, bool hook, bool accelerated) {
    Result results[2] = {0};
    for (int fast = 0; fast < 2; ++fast) {
        Result *r = &results[fast];
        uc_engine *uc = open_engine(page, code, bytes);
        if (fast) iuwp_enable_identity_ram(uc);
        OK(uc_mem_map(uc, DATA + page, page, UC_PROT_READ | UC_PROT_WRITE));
        for (unsigned i = 0; i < sizeof r->ram; ++i) r->ram[i] = (i * 19) ^ (i >> 6);
        OK(uc_mem_write(uc, DATA, r->ram, sizeof r->ram));
        uint32_t *budget = iuwp_attach_budget(uc, seed, CODE, CODE + page, true);
        iuwp_bind_poll(uc, on_poll, r);
        if (hook) {
            uc_hook h;
            OK(uc_hook_add(uc, &h, UC_HOOK_MEM_WRITE, on_write, r, 1, 0));
        }
        put(uc, R1, src);
        put(uc, R2, count);
        put(uc, R3, DATA + dst);
        if (code != fill64 || dst) OK(uc_reg_write(uc, UC_ARM64_REG_Q0, pair));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q1, r->ram));
        r->error = uc_emu_start(uc, CODE, CODE + bytes, 0, 0);
        r->pc = get(uc, UC_ARM64_REG_PC);
        OK(uc_reg_read(uc, UC_ARM64_REG_NZCV, &r->flags));
        r->src = get(uc, R1);
        r->dst = get(uc, R3);
        r->count = get(uc, R2);
        OK(uc_reg_read(uc, UC_ARM64_REG_Q0, r->q));
        OK(uc_reg_read(uc, UC_ARM64_REG_Q1, r->q + 2));
        OK(uc_mem_read(uc, DATA, r->ram, sizeof r->ram));
        r->charge = *budget;
        uint64_t steps = iuwp_ram_loop_steps(uc);
        if (!!steps != (fast && accelerated)) {
            fprintf(stderr, "opcode %x, dst %x, count %u, steps %llu, err %u\n",
                    code[0], dst, count, (unsigned long long)steps, r->error);
            exit(2);
        }
        OK(uc_close(uc));
    }
    REQUIRE(!memcmp(results, results + 1, sizeof(Result)));
    if (code == fill64 && dst + count > page * 2)
        REQUIRE(results[0].error == UC_ERR_WRITE_UNMAPPED);
    else if (code == copy32 && src + count > DATA + page * 2)
        REQUIRE(results[0].error == UC_ERR_READ_UNMAPPED);
    else
        REQUIRE(results[0].error == UC_ERR_OK);
    REQUIRE(!hook || results[0].writes > 0);
    REQUIRE(!seed || results[0].polls == 1);
}

int main(void) {
    compare(fill1, sizeof fill1, 0xab, 13, 2031, 0, false, true);
    compare(fill1, sizeof fill1, 0xab, 13, 1, 0, false, false);
    compare(fill1, sizeof fill1, 0xab, 13, 210, 0, true, false);
    compare(fill8, sizeof fill8, pair[0], 9, 800, 0, false, true);
    compare(fill8, sizeof fill8, 0, 9, 1447, 0x7ff80000, false, true);
    compare(pattern, sizeof pattern, 0, 3, 4096, 0, false, true);
    compare(fill64, sizeof fill64, 0, 11, page + 137, 0, false, true);
    compare(fill64, sizeof fill64, 0, 0, 4096, 0x7fcb, false, true);
    compare(fill64, sizeof fill64, 0, 2 * page - 345, 1024, 0, false, true);
    compare(copy32, sizeof copy32, DATA + 1, page + 3, 4097, 0, false, true);
    compare(copy32, sizeof copy32, DATA + 8, 16, 2048, 0, false, false);
    compare(copy32, sizeof copy32, DATA + 2 * page - 513, 0, 1024, 0, false, true);
    return 0;
}

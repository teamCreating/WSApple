#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);

static void check(uc_err err) {
    if (err != UC_ERR_OK) {
        fprintf(stderr, "Unicorn: %s\n", uc_strerror(err));
        exit(1);
    }
}

enum { CODE = 0x100000 };
static const uint64_t inputs[] = {
    0, 1, 7, 0x7fffffff, 0x80000000, 0xffffffff, 0x100000000,
    0x7fffffffffffffff, 0x8000000000000000ull, UINT64_MAX
};

static unsigned arithmetic(uc_engine *uc) {
    const uint32_t forms[] = {
        0x2b010000, // adds w0,w0,w1
        0x2b010001, // adds w1,w0,w1
        0x2b000002, // adds w2,w0,w0
        0x31000402, // adds w2,w0,#1
        0x3a410005, // ccmn w0,w1,#5,eq
    };
    unsigned cases = 0;
    uint64_t pc = CODE + 0xa00;
    for (unsigned sf = 0; sf < 2; ++sf) {
        const uint64_t mask = sf ? UINT64_MAX : UINT32_MAX;
        const uint64_t sign = (mask >> 1) + 1;
        for (unsigned sub = 0; sub < 2; ++sub) {
            for (size_t f = 0; f < sizeof forms / sizeof *forms; ++f, pc += 16) {
                const uint32_t code[] = {
                    forms[f] | (sf << 31) | (sub << 30),
                    0x9a1f03e3, // adc x3,xzr,xzr
                    0x1a9f77e4, // cset w4,vs
                };
                check(uc_mem_write(uc, pc, code, sizeof code));
                for (size_t i = 0; i < sizeof inputs / sizeof *inputs; ++i) {
                    for (size_t j = 0; j < sizeof inputs / sizeof *inputs; ++j) {
                        uint64_t x = inputs[i], y = inputs[j];
                        const uint64_t a = x & mask, b = f == 2 ? a : f == 3 ? 1 : y & mask;
                        const uint64_t out = (sub ? a - b : a + b) & mask;
                        const bool carry = sub ? a >= b : out < a;
                        const bool overflow = (sub ? a ^ b : ~(a ^ b)) & (a ^ out) & sign;
                        unsigned flags = (!!(out & sign) << 3) | ((!out) << 2) | (carry << 1) | overflow;
                        uint64_t nzcv = (j & 1) ? 0 : UINT64_C(1) << 30;
                        if (f == 4 && !nzcv) flags = 5;
                        check(uc_reg_write(uc, UC_ARM64_REG_NZCV, &nzcv));
                        check(uc_reg_write(uc, UC_ARM64_REG_X0, &x));
                        check(uc_reg_write(uc, UC_ARM64_REG_X1, &y));
                        check(uc_emu_start(uc, pc, pc + sizeof code, 0, 0));
                        uint64_t result, c, v;
                        check(uc_reg_read(uc, UC_ARM64_REG_X0 + (f < 4 ? (forms[f] & 31) : 0), &result));
                        check(uc_reg_read(uc, UC_ARM64_REG_X3, &c));
                        check(uc_reg_read(uc, UC_ARM64_REG_X4, &v));
                        check(uc_reg_read(uc, UC_ARM64_REG_NZCV, &nzcv));
                        if (result != (f == 4 ? x : out) || (nzcv >> 28) != flags ||
                            c != ((flags >> 1) & 1) || v != (flags & 1)) {
                            fprintf(stderr, "arithmetic sf=%u sub=%u form=%zu i=%zu j=%zu\n", sf, sub, f, i, j);
                            exit(3);
                        }
                        ++cases;
                    }
                }
            }
        }
    }
    return cases;
}

int main(void) {
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_mem_map(uc, CODE, 4096, UC_PROT_ALL));
    iuwp_attach_budget(uc, 0, 0, 0, true);
    unsigned cases = 0;
    for (unsigned sf = 0; sf < 2; ++sf) {
        const uint64_t mask = sf ? UINT64_MAX : UINT32_MAX;
        const uint64_t sign = (mask >> 1) + 1;
        const uint32_t compares[] = {
            0x6b01001f, /* cmp w0, w1 */
            0x6b01041f, /* cmp w0, w1, lsl #1 */
            0x6b0103ff, /* cmp wzr, w1 */
            0x6b1f001f, /* cmp w0, wzr */
            0x71001c1f, /* cmp w0, #7 */
        };
        for (unsigned form = 0; form < sizeof compares / sizeof *compares; ++form) {
            for (unsigned cond = 0; cond < 14; ++cond) {
                const uint64_t pc = CODE + ((sf * 5 + form) * 14 + cond) * 16;
                const uint32_t code[] = {
                    compares[form] | (sf << 31),
                    0x54000040 | cond, /* b.cond +8 */
                    0xd2800002,        /* mov x2, #0 */
                };
                check(uc_mem_write(uc, pc, code, sizeof code));
                for (size_t i = 0; i < sizeof inputs / sizeof *inputs; ++i) {
                    for (size_t j = 0; j < sizeof inputs / sizeof *inputs; ++j) {
                        uint64_t x = inputs[i], y = inputs[j], branch = 1, nzcv = 0;
                        const uint64_t a = form == 2 ? 0 : x & mask;
                        const uint64_t b = form == 3 ? 0 : form == 4 ? 7 : (y << (form == 1)) & mask;
                        const uint64_t diff = (a - b) & mask;
                        const bool n = diff & sign, z = !diff, c = a >= b;
                        const bool v = (a ^ b) & (a ^ diff) & sign;
                        const bool pairs[] = {z, c, n, v, c && !z, n == v, !z && n == v};
                        const unsigned flags = (n << 3) | (z << 2) | (c << 1) | v;
                        check(uc_reg_write(uc, UC_ARM64_REG_X0, &x));
                        check(uc_reg_write(uc, UC_ARM64_REG_X1, &y));
                        check(uc_reg_write(uc, UC_ARM64_REG_X2, &branch));
                        check(uc_emu_start(uc, pc, pc + sizeof code, 0, 0));
                        check(uc_reg_read(uc, UC_ARM64_REG_X2, &branch));
                        check(uc_reg_read(uc, UC_ARM64_REG_NZCV, &nzcv));
                        if (branch != (pairs[cond / 2] ^ (cond & 1)) || (nzcv >> 28) != flags) {
                            fprintf(stderr, "sf=%u form=%u cond=%u i=%zu j=%zu\n", sf, form, cond, i, j);
                            return 2;
                        }
                        ++cases;
                    }
                }
            }
        }
    }
    printf("ADDS, SUBS, CCMN, CCMP and flag consumers: %u cases\n", arithmetic(uc));
    check(uc_close(uc));
    printf("CMP/B.cond and NZCV: %u cases\n", cases);
    return 0;
}

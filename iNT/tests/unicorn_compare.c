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
    check(uc_close(uc));
    printf("CMP/B.cond and NZCV: %u cases\n", cases);
    return 0;
}

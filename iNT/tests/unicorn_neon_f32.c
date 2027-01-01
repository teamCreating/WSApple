/* Compare aliased NEON arithmetic and sticky flags with scalar A64. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unicorn/unicorn.h>

static void check(uc_err error) {
    if (error != UC_ERR_OK) {
        fprintf(stderr, "%s\n", uc_strerror(error));
        exit(1);
    }
}

int main(void) {
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_mem_map(uc, 0x10000, 4096, UC_PROT_ALL));
    /* FADD, FSUB, FMUL: V1 = V1 op V2, S4 = S4 op S5. */
    const uint32_t code[][3] = {
        {0x4e22d421, 0x0e22d421, 0x1e252884},
        {0x4ea2d421, 0x0ea2d421, 0x1e253884},
        {0x6e22dc21, 0x2e22dc21, 0x1e250884},
    };
    check(uc_mem_write(uc, 0x10000, code, sizeof(code)));
    const uint32_t values[][4] = {
        {0x3f800000, 0xbf800000, 0x80000000, 0},
        {0x3f800001, 0x40000002, 0x40400000, 0x80000000},
        {0x26800000, 0x587fffff, 0xd87fffff, 0x26800001},
        /* Inactive lanes must neither raise invalid nor survive a .2S write. */
        {0x3f000000, 0x80000000, 0x7f800001, 0xff800001},
        {0x267fffff, 0x58800000, 0x80000000, 0x7f800000},
        {0x7fc00001, 0xff800000, 0x7f800001, 0x7f800000},
        {1, 0x80000001, 0x00800000, 0x7f7fffff},
    };
    const unsigned count = sizeof(values) / sizeof(values[0]);
    for (unsigned op = 0; op < 3; ++op)
    for (unsigned half = 0; half < 2; ++half)
    for (unsigned mode = 0; mode < 16; ++mode)
    for (unsigned a = 0; a < count; ++a)
    for (unsigned b = 0; b < count; ++b) {
        /* Sweep all rounding modes, flush-to-zero and initial inexact. */
        uint32_t fpcr = (mode >> 1) << 22, initial = (mode & 1) << 4;
        uint32_t result[4], expected[4] = {0}, flags = 0, reference = 0;
        uint64_t pc = 0x10000 + 12 * op;
        check(uc_reg_write(uc, UC_ARM64_REG_FPCR, &fpcr));
        check(uc_reg_write(uc, UC_ARM64_REG_FPSR, &initial));
        check(uc_reg_write(uc, UC_ARM64_REG_Q1, values[a]));
        check(uc_reg_write(uc, UC_ARM64_REG_Q2, values[b]));
        check(uc_emu_start(uc, pc + half * 4, pc + half * 4 + 4, 0, 0));
        check(uc_reg_read(uc, UC_ARM64_REG_Q1, result));
        check(uc_reg_read(uc, UC_ARM64_REG_FPSR, &flags));
        check(uc_reg_write(uc, UC_ARM64_REG_FPSR, &initial));
        for (unsigned lane = 0; lane < (half ? 2u : 4u); ++lane) {
            check(uc_reg_write(uc, UC_ARM64_REG_S4, &values[a][lane]));
            check(uc_reg_write(uc, UC_ARM64_REG_S5, &values[b][lane]));
            check(uc_emu_start(uc, pc + 8, pc + 12, 0, 0));
            check(uc_reg_read(uc, UC_ARM64_REG_S4, &expected[lane]));
        }
        check(uc_reg_read(uc, UC_ARM64_REG_FPSR, &reference));
        if (memcmp(result, expected, sizeof(result)) || flags != reference) {
            fprintf(stderr, "NEON mismatch op=%u half=%u mode=%u a=%u b=%u flags=%x/%x\n",
                    op, half, mode, a, b, flags, reference);
            return 1;
        }
    }
    check(uc_close(uc));
    puts("NEON FP32 scalar equivalence passed");
    return 0;
}

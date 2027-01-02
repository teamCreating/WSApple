// SPDX-License-Identifier: GPL-3.0-only
#include "unicorn_pair_fixture.h"

extern bool iuwp_have_ssse3, iuwp_have_fma;
extern bool have_avx1_aarch64, have_avx2_aarch64;

static void execute(uc_engine *uc, unsigned slot) {
    uint64_t pc = CODE + 4 * slot;
    OK(uc_emu_start(uc, pc, pc + 4, 0, 0));
}

static void arithmetic(bool fallback) {
    // Each row contains .4S, .2S and the scalar reference instruction.
    const uint32_t code[][3] = {
        {0x4e22e420, 0x0e22e420, 0x5e22e420}, // FCMEQ
        {0x6e22e420, 0x2e22e420, 0x7e22e420}, // FCMGE
        {0x6ea2e420, 0x2ea2e420, 0x7ea2e420}, // FCMGT
        {0x4e22cc20, 0x0e22cc20, 0x1f020020}, // FMLA / FMADD
        {0x4ea2cc20, 0x0ea2cc20, 0x1f028020}, // FMLS / FMSUB
    };
    const uint32_t v[][4] = {
        {0x3f800001, 0xbf800001, 0, 0x80000000},
        {0x3f7ffffe, 0x3f7ffffe, 0x80000000, 0},
        {0x26800000, 0x587fffff, 0x3f800000, 0xbf800000},
        {0x7fc00001, 0xff800000, 0x7f800001, 0x7f800000},
        {0x00000001, 0x80800000, 0x80000001, 0x7f7fffff},
        {0x40000000, 0xc0000000, 0x7f800001, 0xff800001},
    };
    // (1 + 2^-23) * (1 - 2^-23) - 1 distinguishes fused rounding.
    const uint32_t acc[] = {0xbf800000, 0xbf800000, 0, 0x80000000};
    uc_engine *uc = open_engine(16384, &code[0][0], sizeof(code));
    if (fallback) iuwp_have_fma = false;
    const unsigned count = sizeof(v) / sizeof(v[0]);
    for (unsigned op = 0; op < 5; ++op)
    for (unsigned half = 0; half < 2; ++half)
    for (unsigned mode = 0; mode < 16; ++mode)
    for (unsigned a = 0; a < count; ++a)
    for (unsigned b = 0; b < count; ++b) {
        uint32_t control = (mode >> 1) << 22, initial = (mode & 1) << 4;
        uint32_t result[4], expected[4] = {0}, flags, reference;
        OK(uc_reg_write(uc, UC_ARM64_REG_FPCR, &control));
        OK(uc_reg_write(uc, UC_ARM64_REG_FPSR, &initial));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q0, acc));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q1, v[a]));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q2, v[b]));
        execute(uc, 3 * op + half);
        OK(uc_reg_read(uc, UC_ARM64_REG_Q0, result));
        OK(uc_reg_read(uc, UC_ARM64_REG_FPSR, &flags));
        OK(uc_reg_write(uc, UC_ARM64_REG_FPSR, &initial));
        for (unsigned i = 0; i < (half ? 2u : 4u); ++i) {
            OK(uc_reg_write(uc, UC_ARM64_REG_S0, &acc[i]));
            OK(uc_reg_write(uc, UC_ARM64_REG_S1, &v[a][i]));
            OK(uc_reg_write(uc, UC_ARM64_REG_S2, &v[b][i]));
            execute(uc, 3 * op + 2);
            OK(uc_reg_read(uc, UC_ARM64_REG_S0, &expected[i]));
        }
        OK(uc_reg_read(uc, UC_ARM64_REG_FPSR, &reference));
        if (flags != reference || memcmp(result, expected, sizeof(result))) {
            fprintf(stderr, "op=%u half=%u mode=%u a=%u b=%u flags=%x/%x\n",
                    op, half, mode, a, b, flags, reference);
            exit(1);
        }
    }
    OK(uc_close(uc));
}

static void tables(bool fallback) {
    uint32_t code[16];
    for (unsigned i = 0; i < 16; ++i) {
        // TBL/TBX V0, {V31 ... V2}, V3. Destination may overlap the table.
        code[i] = 0x0e0303e0 | ((i & 7) << 12) | ((i >> 3) << 30);
    }
    uc_engine *uc = open_engine(4096, code, sizeof(code));
    if (fallback) iuwp_have_ssse3 = false;
    uint8_t table[64], index[16], result[16];
    for (unsigned j = 0; j < sizeof(table); ++j) table[j] = 73 + j;
    for (unsigned i = 0; i < 16; ++i) {
        unsigned len = 16 * (1 + ((i >> 1) & 3)), width = i < 8 ? 8 : 16;
        for (unsigned base = 0; base < 256; base += width) {
            for (unsigned j = 0; j < 16; ++j) index[j] = base + j;
            for (unsigned j = 0; j < 4; ++j)
                OK(uc_reg_write(uc, UC_ARM64_REG_Q0 + ((31 + j) & 31), table + j * 16));
            OK(uc_reg_write(uc, UC_ARM64_REG_Q3, index));
            execute(uc, i);
            OK(uc_reg_read(uc, UC_ARM64_REG_Q0, result));
            for (unsigned j = 0; j < 16; ++j) {
                uint8_t expected = j >= width ? 0 : index[j] < len ? table[index[j]] :
                                   (i & 1) ? table[16 + j] : 0;
                REQUIRE(result[j] == expected);
            }
        }
    }
    OK(uc_close(uc));
}

// LDR/STR Q0 and LDP/STP Q0,Q1, post-indexed on X2.
static void memory(unsigned page) {
    const uint32_t code[] = {0x3cc10440, 0x3c810440, 0xacc10440, 0xac810440};
    const uint64_t v[] = {11, 22, 33, 44}, zero[4] = {0};
    uint64_t got[4];
    for (unsigned op = 0; op < 4; ++op) {
        uc_engine *uc = open_engine(page, code, sizeof(code));
        unsigned size = op < 2 ? 16 : 32;
        bool store = op & 1;
        uint64_t pc = CODE + op * 4, addr = DATA + page - size + 8;
        OK(uc_mem_write(uc, addr, store ? zero : v, size - 8));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q0, store ? v : zero));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q1, store ? v + 2 : zero));
        put(uc, R2, addr);
        REQUIRE(uc_emu_start(uc, pc, pc + 4, 0, 0) ==
                (store ? UC_ERR_WRITE_UNMAPPED : UC_ERR_READ_UNMAPPED));
        REQUIRE(get(uc, R2) == addr && get(uc, UC_ARM64_REG_PC) == pc);
        if (store) {
            OK(uc_mem_read(uc, addr, got, size - 8));
            REQUIRE(!memcmp(got, v, size - 8));
        } else {
            OK(uc_reg_read(uc, UC_ARM64_REG_Q0, got));
            OK(uc_reg_read(uc, UC_ARM64_REG_Q1, got + 2));
            REQUIRE(!memcmp(got, size == 32 ? v : zero, 16));
            REQUIRE(!got[2] && !got[3]);
        }
        OK(uc_mem_map(uc, DATA + page, page, UC_PROT_ALL));
        OK(uc_ctl_flush_tlb(uc));
        for (unsigned pass = 0; pass < 4; ++pass) {
            // Retry across the boundary, then exercise cold and hot unaligned accesses.
            if (pass) addr = DATA + 3;
            OK(uc_mem_write(uc, addr, store ? zero : v, size));
            put(uc, R2, addr);
            execute(uc, op);
            REQUIRE(get(uc, R2) == addr + size);
            if (store) {
                OK(uc_mem_read(uc, addr, got, size));
            } else {
                OK(uc_reg_read(uc, UC_ARM64_REG_Q0, got));
                OK(uc_reg_read(uc, UC_ARM64_REG_Q1, got + 2));
            }
            REQUIRE(!memcmp(got, v, size));
        }
        OK(uc_close(uc));
    }
}

static void change_high(uc_engine *uc, uint64_t offset, unsigned size,
                        uint64_t value, void *ctx) {
    unsigned *seen = ctx;
    REQUIRE(offset == *seen && size && size <= 8 - (offset & 7));
    const uint64_t changed[] = {pair[0], ~pair[1]};
    REQUIRE(!memcmp(&value, (const uint8_t *)changed + offset, size));
    if (!offset) OK(uc_reg_write(uc, UC_ARM64_REG_Q31, changed));
    *seen += size;
}

static void mmio(void) {
    const uint32_t store = 0x3c81045f; // STR Q31, [X2], #16
    uc_engine *uc = open_engine(4096, &store, sizeof(store));
    unsigned seen = 0;
    OK(uc_mmio_map(uc, DATA + 4096, 4096, NULL, NULL, change_high, &seen));
    OK(uc_reg_write(uc, UC_ARM64_REG_Q31, pair));
    put(uc, R2, DATA + 4096);
    execute(uc, 0);
    REQUIRE(seen == 16 && get(uc, R2) == DATA + 4096 + 16);
    OK(uc_close(uc));
}

static void widening(bool fallback) {
    uint32_t code[14] = {0x2f08a400, 0x6f08a400}; // UXTL, UXTL2 V0, V0
    unsigned count = 2;
    for (unsigned op = 8; op <= 12; op += 2)
        for (unsigned u = 0; u < 2; ++u)
            for (unsigned high = 0; high < 2; ++high)
                code[count++] = 0x0e610000 | op << 12 | u << 29 | high << 30;
    uc_engine *uc = open_engine(4096, code, sizeof(code));
    bool avx1 = have_avx1_aarch64, avx2 = have_avx2_aarch64;
    if (fallback) have_avx1_aarch64 = have_avx2_aarch64 = false;
    const uint16_t a[] = {0xffff, 0, 0x8000, 42, 1, 0xfefe, 0x7fff, 0x8080};
    const uint16_t b[] = {0x8001, 5, 0x8000, 0xffff, 0xfffa, 0xffff, 0x7fff, 33};
    for (unsigned i = 0; i < count; ++i) {
        unsigned high = i & 1;
        OK(uc_reg_write(uc, UC_ARM64_REG_Q0, a));
        OK(uc_reg_write(uc, UC_ARM64_REG_Q1, b));
        execute(uc, i);
        if (i < 2) {
            uint16_t got[8];
            OK(uc_reg_read(uc, UC_ARM64_REG_Q0, got));
            for (unsigned j = 0; j < 8; ++j)
                REQUIRE(got[j] == ((const uint8_t *)a)[8 * high + j]);
        } else {
            uint32_t got[4], acc[4];
            memcpy(acc, a, sizeof(acc));
            OK(uc_reg_read(uc, UC_ARM64_REG_Q0, got));
            for (unsigned j = 0; j < 4; ++j) {
                unsigned k = 4 * high + j;
                uint32_t prod = ((i - 2) & 2) ? (uint32_t)a[k] * b[k] :
                    (uint32_t)((int16_t)a[k] * (int16_t)b[k]);
                REQUIRE(got[j] == (i < 6 ? acc[j] + prod : i < 10 ? acc[j] - prod : prod));
            }
        }
    }
    have_avx1_aarch64 = avx1;
    have_avx2_aarch64 = avx2;
    OK(uc_close(uc));
}

static void extraction(bool fallback) {
    // Separate registers, either output alias, equal inputs and in-place rotation.
    const unsigned regs[][3] = {{0, 1, 2}, {1, 1, 2}, {2, 1, 2}, {0, 1, 1}, {1, 1, 1}};
    uint32_t code[sizeof regs / sizeof *regs][16];
    for (unsigned i = 0; i < sizeof regs / sizeof *regs; ++i)
        for (unsigned n = 0; n < 16; ++n)
            code[i][n] = 0x6e000000 | regs[i][2] << 16 | n << 11 | regs[i][1] << 5 | regs[i][0];
    uc_engine *uc = open_engine(4096, &code[0][0], sizeof code);
    bool ssse3 = iuwp_have_ssse3;
    if (fallback) iuwp_have_ssse3 = false;
    for (unsigned i = 0; i < sizeof regs / sizeof *regs; ++i) {
        uint8_t input[32], result[16];
        for (unsigned b = 0; b < 32; ++b)
            input[b] = 13 * (regs[i][1] == regs[i][2] ? b % 16 : b);
        for (unsigned n = 0; n < 16; ++n) {
            OK(uc_reg_write(uc, UC_ARM64_REG_Q1, input));
            OK(uc_reg_write(uc, UC_ARM64_REG_Q2, input + 16));
            execute(uc, 16 * i + n);
            OK(uc_reg_read(uc, UC_ARM64_REG_Q0 + regs[i][0], result));
            REQUIRE(!memcmp(result, input + n, 16));
        }
    }
    iuwp_have_ssse3 = ssse3;
    OK(uc_close(uc));
}

static void vector_chain(void) {
    // Compare one translated block with individual architectural steps.
    // Include a reused accumulator, a partial write and a scalar lane edit.
    const uint32_t code[] = {
        0x2f08a420, // UXTL V0.8H,V1.8B
        0x6e004002, // EXT V2.16B,V0.16B,V0.16B,#8
        0x0e638044, // SMLAL V4.4S,V2.4H,V3.4H
        0x4ea484a4, // ADD V4.4S,V5.4S,V4.4S
        0x0e248480, // ADD V0.8B,V4.8B,V4.8B
        0x4ea08406, // ADD V6.4S,V0.4S,V0.4S
        0x4e011c20, // MOV V0.B[0],W1
        0x4ea08407, // ADD V7.4S,V0.4S,V0.4S
    };
    uc_engine *block = open_engine(16384, code, sizeof(code));
    uc_engine *steps = open_engine(16384, code, sizeof(code));
    for (unsigned seed = 0; seed < 32; ++seed) {
        put(block, R1, seed);
        put(steps, R1, seed);
        for (unsigned r = 0; r < 8; ++r) {
            uint8_t value[16];
            for (unsigned b = 0; b < 16; ++b) value[b] = 97 * seed + 41 * r + 17 * b;
            OK(uc_reg_write(block, UC_ARM64_REG_Q0 + r, value));
            OK(uc_reg_write(steps, UC_ARM64_REG_Q0 + r, value));
        }
        OK(uc_emu_start(block, CODE, CODE + sizeof(code), 0, 0));
        for (unsigned i = 0; i < sizeof(code) / sizeof(*code); ++i) execute(steps, i);
        for (unsigned r = 0; r < 8; ++r) {
            uint8_t got[16], expected[16];
            OK(uc_reg_read(block, UC_ARM64_REG_Q0 + r, got));
            OK(uc_reg_read(steps, UC_ARM64_REG_Q0 + r, expected));
            REQUIRE(!memcmp(got, expected, sizeof(got)));
        }
    }
    OK(uc_close(steps));
    OK(uc_close(block));
}

static void contiguous(unsigned page) {
    // LDP/STP Q31,Q7 and wrapping LD1/ST1 lists, all post-indexed on X2.
    const uint32_t code[] = {
        0xacc11c5f, 0xac811c5f, 0x4cdf705f, 0x4c9f705f, 0x4cdfa05f,
        0x4c9fa05f, 0x4cdf605f, 0x4c9f605f, 0x4cdf205f, 0x4c9f205f,
    };
    uc_engine *uc = open_engine(page, code, sizeof(code));
    const uint64_t words[] = {101, 102, 103, 104, 105, 106, 107, 108};
    const uint64_t end = DATA + page;
    for (unsigned form = 0; form <= 4; ++form) {
        const unsigned count = form ? form : 2;
        const unsigned bytes = 16 * count;
        const uint64_t pc = CODE + form * 8;
        // Exercise the first miss, hits at unaligned addresses and the
        // last legal start address. Guard both sides of the destination.
        for (unsigned i = 0; i <= 16; ++i) {
            uint64_t address = end - bytes - i;
            OK(uc_mem_write(uc, address, words, bytes));
            put(uc, R2, address);
            execute(uc, form * 2);
            REQUIRE(get(uc, R2) == address + bytes);
            for (unsigned j = 0; j < count; ++j) {
                int reg = !form && j ? 7 : (31 + j) % 32;
                uint64_t q[2];
                OK(uc_reg_read(uc, UC_ARM64_REG_Q0 + reg, q));
                REQUIRE(!memcmp(q, words + 2 * j, sizeof(q)));
            }
            unsigned char dst[66] = {0};
            OK(uc_mem_write(uc, DATA + i, dst, bytes + 2));
            put(uc, R2, DATA + i + 1);
            execute(uc, form * 2 + 1);
            REQUIRE(get(uc, R2) == DATA + i + 1 + bytes);
            OK(uc_mem_read(uc, DATA + i, dst, bytes + 2));
            REQUIRE(!dst[0] && !dst[bytes + 1] && !memcmp(dst + 1, words, bytes));
        }
        // Fault on the last lane. LD1 commits each lane, LDP each Q.
        const uint64_t address = end - bytes + 8;
        const int last = form ? (30 + form) % 32 : 7;
        OK(uc_reg_write(uc, UC_ARM64_REG_Q0 + last, pair));
        OK(uc_mem_write(uc, address, words, bytes - 8));
        put(uc, R2, address);
        REQUIRE(uc_emu_start(uc, pc, pc + 4, 0, 0) == UC_ERR_READ_UNMAPPED);
        REQUIRE(get(uc, R2) == address && get(uc, UC_ARM64_REG_PC) == pc);
        uint64_t q[2];
        OK(uc_reg_read(uc, UC_ARM64_REG_Q0 + last, q));
        REQUIRE(q[0] == (form ? words[2 * count - 2] : pair[0]) && q[1] == pair[1]);
        OK(uc_reg_write(uc, UC_ARM64_REG_Q0 + last, pair));
        REQUIRE(uc_emu_start(uc, pc + 4, pc + 8, 0, 0) == UC_ERR_WRITE_UNMAPPED);
        REQUIRE(get(uc, R2) == address && get(uc, UC_ARM64_REG_PC) == pc + 4);
        OK(uc_mem_read(uc, end - 8, q, 8));
        REQUIRE(q[0] == pair[0]);
    }
    OK(uc_close(uc));
}

int main(void) {
    vector_chain();
    contiguous(4096);
    contiguous(16384);
    extraction(false);
    extraction(true);
    widening(false);
    widening(true);
    arithmetic(false);
    tables(false);
    printf("Host SSSE3=%d FMA=%d\n", iuwp_have_ssse3, iuwp_have_fma);
    // Force feature fallbacks in this standalone, single-threaded test.
    arithmetic(true);
    tables(true);
    memory(4096);
    memory(16384);
    mmio();
    puts("NEON widening, comparisons, fused arithmetic, tables and Q transfers passed");
    return 0;
}

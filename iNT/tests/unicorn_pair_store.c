// SPDX-License-Identifier: GPL-3.0-only
// Exercise the opt-in x64 store-pair translation with the iOS virtual TLB.
#include "unicorn_pair_fixture.h"

static const uint32_t post = 0xa8810440; // stp x0,x1,[x2],#16
static uint64_t word(uc_engine *uc, uint64_t addr) {
    uint64_t result;
    OK(uc_mem_read(uc, addr, &result, sizeof result));
    return result;
}

static void store(uc_engine *uc, uint64_t addr, uc_err expected) {
    put(uc, R0, pair[0]);
    put(uc, R1, pair[1]);
    put(uc, R2, addr);
    uc_err err = uc_emu_start(uc, CODE, CODE + 4, 0, 0);
    if (err != expected) fprintf(stderr, "fault=%u expected=%u\n", err, expected);
    REQUIRE(err == expected);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == (expected ? CODE : CODE + 4));
    REQUIRE(get(uc, R2) == (expected ? addr : addr + 16));
    REQUIRE(get(uc, R0) == pair[0] && get(uc, R1) == pair[1]);
    if (!expected) REQUIRE(word(uc, addr) == pair[0] && word(uc, addr + 8) == pair[1]);
}

static void boundaries(unsigned page) {
    uc_engine *uc = open_engine(page, &post, sizeof post);
    uint64_t next = DATA + page;
    const unsigned offsets[] = {0, 3, 8, page - 16};
    const uint64_t clear[2] = {0, 0};
    for (unsigned n = 0; n < 2; ++n) {
        for (unsigned i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
            OK(uc_mem_write(uc, DATA + offsets[i], clear, sizeof clear));
            store(uc, DATA + offsets[i], UC_ERR_OK);
        }
    }
    OK(uc_mem_write(uc, next - 8, clear, 8));
    store(uc, next - 8, UC_ERR_WRITE_UNMAPPED);
    REQUIRE(word(uc, next - 8) == pair[0]);
    OK(uc_mem_map(uc, next, page, UC_PROT_READ | UC_PROT_WRITE));
    store(uc, next - 8, UC_ERR_OK);
    store(uc, next - 11, UC_ERR_OK);
    OK(uc_mem_write(uc, next - 8, clear, sizeof clear));
    OK(uc_mem_protect(uc, next, page, UC_PROT_READ));
    OK(uc_ctl_flush_tlb(uc));
    store(uc, next - 8, UC_ERR_WRITE_PROT);
    REQUIRE(word(uc, next - 8) == pair[0] && word(uc, next) == 0);
    OK(uc_mem_protect(uc, next, page, UC_PROT_READ | UC_PROT_WRITE));
    OK(uc_ctl_flush_tlb(uc));
    store(uc, next - 8, UC_ERR_OK);
    OK(uc_mem_write(uc, DATA, clear, sizeof clear));
    OK(uc_mem_protect(uc, DATA, page, UC_PROT_READ));
    OK(uc_ctl_flush_tlb(uc));
    store(uc, DATA, UC_ERR_WRITE_PROT);
    REQUIRE(word(uc, DATA) == 0 && word(uc, DATA + 8) == 0);
    OK(uc_close(uc));
}

static void stack_restart(unsigned page) {
    // All three target the first byte of an initially missing page.
    const uint64_t next = DATA + page;
    const struct { uint32_t insn; uint64_t before, after; } cases[] = {
        {0xa9bf7bfd, next + 16, next},      // stp x29,x30,[sp,#-16]!
        {0xa8817bfd, next, next + 16},      // stp x29,x30,[sp],#16
        {0xa9017bfd, next - 16, next - 16}, // stp x29,x30,[sp,#16]
    };
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        uc_engine *uc = open_engine(page, &cases[i].insn, sizeof cases[i].insn);
        put(uc, UC_ARM64_REG_X29, pair[0]);
        put(uc, UC_ARM64_REG_X30, pair[1]);
        put(uc, UC_ARM64_REG_SP, cases[i].before);
        REQUIRE(uc_emu_start(uc, CODE, CODE + 4, 0, 0) == UC_ERR_WRITE_UNMAPPED);
        REQUIRE(get(uc, UC_ARM64_REG_SP) == cases[i].before && get(uc, UC_ARM64_REG_PC) == CODE);
        OK(uc_mem_map(uc, next, page, UC_PROT_READ | UC_PROT_WRITE));
        OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
        REQUIRE(get(uc, UC_ARM64_REG_SP) == cases[i].after && get(uc, UC_ARM64_REG_PC) == CODE + 4);
        REQUIRE(word(uc, next) == pair[0] && word(uc, next + 8) == pair[1]);
        OK(uc_close(uc));
    }
}

static void observe(uc_engine *uc, uc_mem_type type, uint64_t addr, int size,
                    int64_t value, void *ctx) {
    (void)uc;
    unsigned *n = ctx;
    REQUIRE(*n < 2 && type == UC_MEM_WRITE && size == 8);
    REQUIRE(addr == DATA + 8 * *n && (uint64_t)value == pair[*n]);
    ++*n;
}

static void stop_first(uc_engine *uc, uint64_t offset, unsigned size,
                       uint64_t value, void *ctx) {
    (void)value;
    REQUIRE(offset + size <= 8);
    ++*(unsigned *)ctx;
    OK(uc_emu_stop(uc));
}

static void stop_narrow(uc_engine *uc, uint64_t offset, unsigned size,
                        uint64_t value, void *ctx) {
    unsigned *width = ctx;
    REQUIRE(!offset && size == *width && !memcmp(&value, pair, size));
    *width = 0;
    OK(uc_emu_stop(uc));
}

static void narrow_stores(unsigned page) {
    // STRB, STRH and STR W0,[X2],#width. A stop must suppress writeback.
    const uint32_t insns[] = {0x38001440, 0x78002440, 0xb8004440};
    const uint64_t next = DATA + page;
    for (unsigned i = 0; i < 3; ++i) {
        uc_engine *uc = open_engine(page, insns + i, sizeof *insns);
        unsigned width = 1u << i;
        put(uc, R0, pair[0]);
        for (unsigned pass = 0; pass < 2; ++pass) {
            uint64_t expected = pair[1];
            OK(uc_mem_write(uc, next - 8, &expected, 8));
            memcpy((uint8_t *)&expected + 8 - width, pair, width);
            put(uc, R2, next - width);
            OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
            REQUIRE(get(uc, R2) == next && word(uc, next - 8) == expected);
        }
        put(uc, R2, next);
        REQUIRE(uc_emu_start(uc, CODE, CODE + 4, 0, 0) == UC_ERR_WRITE_UNMAPPED);
        REQUIRE(get(uc, R2) == next && get(uc, UC_ARM64_REG_PC) == CODE);
        if (width > 1) {
            OK(uc_mem_map(uc, next, page, UC_PROT_READ | UC_PROT_WRITE));
            put(uc, R2, next - 1);
            OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
            REQUIRE(get(uc, R2) == next - 1 + width);
            REQUIRE(word(uc, next - 1) == (pair[0] & ((UINT64_C(1) << (8 * width)) - 1)));
            OK(uc_mem_unmap(uc, next, page));
        }
        OK(uc_mem_protect(uc, DATA, page, UC_PROT_READ));
        OK(uc_ctl_flush_tlb(uc));
        put(uc, R2, DATA);
        REQUIRE(uc_emu_start(uc, CODE, CODE + 4, 0, 0) == UC_ERR_WRITE_PROT);
        REQUIRE(get(uc, R2) == DATA && word(uc, DATA) == 0);
        OK(uc_mmio_map(uc, next, page, NULL, NULL, stop_narrow, &width));
        put(uc, R2, next);
        OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
        REQUIRE(!width && get(uc, R2) == next && get(uc, UC_ARM64_REG_PC) == CODE);
        OK(uc_close(uc));
    }
}

static const uint64_t replacement = UINT64_C(0xdddddddd88888888);
static void replace_second(uc_engine *uc, uint64_t offset, unsigned size,
                           uint64_t value, void *ctx) {
    unsigned *seen = ctx;
    REQUIRE(offset == *seen && size && size <= 8 - (offset & 7));
    const uint64_t source = offset < 8 ? pair[0] : replacement;
    REQUIRE(!memcmp(&value, (const uint8_t *)&source + (offset & 7), size));
    if (!offset) put(uc, R1, replacement);
    *seen += size;
}

static void callbacks(unsigned page) {
    uc_engine *uc = open_engine(page, &post, sizeof post);
    unsigned calls = 0;
    uc_hook hook;
    OK(uc_hook_add(uc, &hook, UC_HOOK_MEM_WRITE, observe, &calls, 1, 0));
    store(uc, DATA, UC_ERR_OK);
    REQUIRE(calls == 2);
    OK(uc_close(uc));

    uc = open_engine(page, &post, sizeof post);
    calls = 0;
    OK(uc_mmio_map(uc, DATA + page, page, NULL, NULL, stop_first, &calls));
    put(uc, R0, pair[0]);
    put(uc, R1, pair[1]);
    put(uc, R2, DATA + page);
    OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
    REQUIRE(calls && get(uc, UC_ARM64_REG_PC) == CODE && get(uc, R2) == DATA + page);
    OK(uc_close(uc));

    // MMIO does not register a UC_HOOK_MEM_WRITE hook. The miss helper
    // must observe the changed high register when it reaches word two.
    uc = open_engine(page, &post, sizeof post);
    unsigned seen = 0;
    OK(uc_mmio_map(uc, DATA + page, page, NULL, NULL, replace_second, &seen));
    put(uc, R0, pair[0]);
    put(uc, R1, pair[1]);
    put(uc, R2, DATA + page);
    OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
    REQUIRE(seen == 16 && get(uc, R1) == replacement);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + 4 && get(uc, R2) == DATA + page + 16);
    OK(uc_close(uc));
}

static void rewrite(unsigned page) {
    uc_engine *uc = open_engine(page, &post, sizeof post);
    OK(uc_mem_protect(uc, DATA, page, UC_PROT_ALL));
    // Warm a write translation, execute the code, then change the second
    // word through STP. Code-page dirty tracking has to unlink the old TB.
    for (unsigned n = 1; n <= 3; ++n) {
        put(uc, R0, UINT64_C(0xd503201fd503201f)); // nop, nop
        put(uc, R1, UINT64_C(0xd503201fd2800003) | (n << 5)); // mov x3,#n, nop
        put(uc, R2, DATA);
        OK(uc_emu_start(uc, CODE, CODE + 4, 0, 0));
        REQUIRE(get(uc, R2) == DATA + 16);
        OK(uc_emu_start(uc, DATA, DATA + 16, 0, 0));
        REQUIRE(get(uc, UC_ARM64_REG_X3) == n);
    }
    OK(uc_close(uc));
}

enum { STORE, NONTEMPORAL, COPY, STACK };
static void measure(unsigned mode, const char *name, bool bench) {
    enum { Pairs = 8 };
    const unsigned reps = bench ? 100000 : 4;
    const uint64_t dst = DATA + 1024;
    uint64_t input[2 * Pairs], output[2 * Pairs];
    uint32_t code[2 * Pairs + 2];
    unsigned n = 0;
    for (unsigned i = 0; i < Pairs; ++i) {
        input[i*2] = pair[0] + i;
        input[i*2+1] = pair[1] - i;
        if (mode == STACK) {
            code[n++] = 0xa9bf7bfd; // stp x29,x30,[sp,#-16]!
            code[n++] = 0xa8c17bfd; // ldp x29,x30,[sp],#16
        } else {
            if (mode == COPY) code[n++] = 0xa9400460 | (i << 16); // ldp x0,x1,[x3,#16*i]
            code[n++] = (mode == NONTEMPORAL ? 0xa8000440u : 0xa9000440u) | (i << 16);
        }
    }
    code[n++] = 0xf10004a5; // subs x5,x5,#1
    code[n] = 0x54000001u | (((0u - n) & 0x7ffff) << 5); // b.ne loop
    ++n;
    uc_engine *uc = open_engine(16384, code, n * 4);
    OK(uc_mem_write(uc, DATA, input, sizeof input));
    put(uc, R0, pair[0]);
    put(uc, R1, pair[1]);
    put(uc, R2, dst);
    put(uc, UC_ARM64_REG_X3, DATA);
    put(uc, UC_ARM64_REG_X29, pair[0]);
    put(uc, UC_ARM64_REG_X30, pair[1]);
    put(uc, UC_ARM64_REG_SP, dst + 16);
    for (unsigned i = 0; i <= (bench ? 5u : 1u); ++i) {
        memset(output, 0, sizeof output);
        OK(uc_mem_write(uc, dst, output, sizeof output));
        put(uc, UC_ARM64_REG_X5, reps);
        uint64_t start = cycles();
        OK(uc_emu_start(uc, CODE, CODE + n * 4, 0, 0));
        uint64_t elapsed = cycles() - start;
        REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + n * 4);
        REQUIRE(get(uc, UC_ARM64_REG_X5) == 0 && get(uc, R2) == dst);
        REQUIRE(get(uc, UC_ARM64_REG_SP) == dst + 16);
        REQUIRE(get(uc, UC_ARM64_REG_X29) == pair[0] && get(uc, UC_ARM64_REG_X30) == pair[1]);
        OK(uc_mem_read(uc, dst, output, sizeof output));
        for (unsigned j = 0; j < 2 * Pairs; ++j) {
            uint64_t want = mode == COPY ? input[j] : mode == STACK && j >= 2 ? 0 : pair[j % 2];
            REQUIRE(output[j] == want);
        }
        if (bench && i) printf("%s,%u,%.5f\n", name, i, (double)elapsed / (Pairs * reps));
    }
    OK(uc_close(uc));
}

int main(int argc, char **argv) {
    bool bench = argc == 2 && !strcmp(argv[1], "--bench");
    if (argc != 1 && !bench) return 2;
    if (!bench) {
        for (unsigned page = 4096; page <= 16384; page *= 4) {
            boundaries(page);
            narrow_stores(page);
            stack_restart(page);
            callbacks(page);
            rewrite(page);
        }
    }
    measure(STORE, "stp", bench);
    measure(NONTEMPORAL, "stnp", bench);
    measure(COPY, "copy", bench);
    measure(STACK, "stack", bench);
    if (!bench) puts("Store pair, partial writes, stops, SMC, copy and stack checks passed");
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-only
#include "unicorn_pair_fixture.h"

static const uint32_t program[] = {
    0xc8a07c41, 0x88a07c41, // CAS X0,X1,[X2] and CAS W0,W1,[X2]
    0xf8200041, 0xb8200041, // LDADD X0,X1,[X2] and LDADD W0,W1,[X2]
    0xc8e0fc41, 0xf8e00041, // CASAL, LDADDAL
    0xc8a27c41, 0xf8210041, // CAS X2,X1,[X2] and LDADD X1,X1,[X2]
    0xc8a07c40, 0xf8200042, // CAS X0,X0,[X2] and LDADD X0,X2,[X2]
    0xc8a07c5f,             // CAS X0,XZR,[X2]
};

static void run(uc_engine *uc, unsigned index, uint64_t address, uint64_t x0,
                uint64_t x1, uc_err expected) {
    uint64_t pc = CODE + index * 4;
    put(uc, R0, x0);
    put(uc, R1, x1);
    put(uc, R2, address);
    uc_err result = uc_emu_start(uc, pc, pc + 4, 0, 0);
    if (result != expected) {
        fprintf(stderr, "op %u: %s, expected %s\n", index, uc_strerror(result), uc_strerror(expected));
        exit(2);
    }
    if (result) {
        REQUIRE(get(uc, UC_ARM64_REG_PC) == pc && get(uc, R2) == address);
        REQUIRE(get(uc, R0) == x0 && get(uc, R1) == x1);
    }
}

static uint64_t word(uc_engine *uc, uint64_t address) {
    uint64_t v;
    OK(uc_mem_read(uc, address, &v, 8));
    return v;
}

static void memory(unsigned page, bool cached) {
    uc_engine *uc = open_cpu_fixture(page, program, sizeof program, cached, true);
    uint64_t addr = DATA + page - 8;
    for (unsigned pass = 0; pass < 3; ++pass) {
        // Cold and warm translations, including ignored high bits of W registers.
        OK(uc_mem_write(uc, addr, pair, 8));
        run(uc, 0, addr, pair[0], pair[1], UC_ERR_OK);
        REQUIRE(get(uc, R0) == pair[0] && word(uc, addr) == pair[1]);
        run(uc, 4, addr, pair[0], 7, UC_ERR_OK);
        REQUIRE(get(uc, R0) == pair[1] && word(uc, addr) == pair[1]);
        run(uc, 1, addr, pair[1], UINT64_MAX, UC_ERR_OK);
        REQUIRE(get(uc, R0) == (uint32_t)pair[1] && word(uc, addr) == (pair[1] | UINT32_MAX));
        run(uc, 3, addr, 2, 0, UC_ERR_OK);
        REQUIRE(get(uc, R1) == UINT32_MAX && word(uc, addr) == ((pair[1] & ~UINT64_C(0xffffffff)) | 1));
        run(uc, 10, addr, word(uc, addr), 0, UC_ERR_OK);
        REQUIRE(!word(uc, addr));
        run(uc, 2, addr, UINT64_MAX, 0, UC_ERR_OK);
        REQUIRE(!get(uc, R1) && word(uc, addr) == UINT64_MAX);
        run(uc, 5, addr, 1, 0, UC_ERR_OK);
        REQUIRE(get(uc, R1) == UINT64_MAX && !word(uc, addr));
        run(uc, 7, addr, 0, 42, UC_ERR_OK);
        REQUIRE(!get(uc, R1) && word(uc, addr) == 42);
        run(uc, 8, addr, 42, 0, UC_ERR_OK);
        REQUIRE(get(uc, R0) == 42 && word(uc, addr) == 42);
        run(uc, 9, addr, addr - 42, 0, UC_ERR_OK);
        REQUIRE(get(uc, R2) == 42 && word(uc, addr) == addr);
        run(uc, 6, addr, 0, 79, UC_ERR_OK);
        REQUIRE(get(uc, R2) == addr && word(uc, addr) == 79);
    }
    OK(uc_mem_protect(uc, DATA, page, UC_PROT_READ));
    OK(uc_ctl_flush_tlb(uc));
    run(uc, 0, addr, 80, 0, UC_ERR_WRITE_PROT);
    run(uc, 0, addr, 79, 0, UC_ERR_WRITE_PROT);
    run(uc, 2, addr, 1, 0, UC_ERR_WRITE_PROT);
    REQUIRE(word(uc, addr) == 79);
    run(uc, 3, DATA + page, 1, 8, UC_ERR_READ_UNMAPPED);
    OK(uc_close(uc));
}

struct device {
    unsigned reads, writes;
    uint32_t data;
    bool stop;
};

static uint64_t read_device(uc_engine *uc, uint64_t off, unsigned size, void *ctx) {
    struct device *dev = ctx;
    REQUIRE(off == 4 && size == 4 && !dev->writes);
    ++dev->reads;
    if (dev->stop) OK(uc_emu_stop(uc));
    return dev->data;
}

static void write_device(uc_engine *uc, uint64_t off, unsigned size, uint64_t value, void *ctx) {
    (void)uc;
    struct device *dev = ctx;
    REQUIRE(off == 4 && size == 4 && dev->reads == 1);
    ++dev->writes;
    dev->data = (uint32_t)value;
}

static void callbacks(bool cached) {
    uc_engine *uc = open_cpu_fixture(4096, program, sizeof program, cached, true);
    struct device dev = {.data = 18, .stop = true};
    uint64_t addr = DATA + 4096;
    OK(uc_mmio_map(uc, addr, 4096, read_device, &dev, write_device, &dev));
    run(uc, 3, addr + 4, 5, 999, UC_ERR_OK);
    REQUIRE(dev.reads == 1 && !dev.writes && get(uc, R1) == 999);
    REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + 12);
    dev.stop = false;
    dev.reads = 0;
    run(uc, 3, addr + 4, 5, 999, UC_ERR_OK);
    REQUIRE(dev.writes == 1 && dev.data == 23 && get(uc, R1) == 18);
    dev.reads = dev.writes = 0;
    run(uc, 1, addr + 4, 22, 999, UC_ERR_OK);
    REQUIRE(dev.writes == 1 && dev.data == 23 && get(uc, R0) == 23);
    OK(uc_close(uc));
}

int main(void) {
    memory(4096, false);
    memory(4096, true);
    memory(16384, true);
    callbacks(false);
    callbacks(true);
    puts("A64 CAS and LDADD widths, aliases, permissions, faults and MMIO passed");
    return 0;
}

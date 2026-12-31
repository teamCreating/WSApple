// Build with -DIUWP_BASELINE when linking an unmodified Unicorn archive.
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>

#ifndef IUWP_BASELINE
extern size_t iuwp_trim_jit(uc_engine *, unsigned *);
#endif

static size_t executable_commit(void) {
    MEMORY_BASIC_INFORMATION m;
    uintptr_t pos = 0;
    size_t bytes = 0;
    while (VirtualQuery((void*)pos, &m, sizeof m)) {
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && m.Protect == PAGE_EXECUTE_READWRITE)
            bytes += m.RegionSize;
        pos = (uintptr_t)m.BaseAddress + m.RegionSize;
    }
    return bytes;
}
static void check(uc_err err) {
    if (err != UC_ERR_OK) {
        fprintf(stderr, "%s\n", uc_strerror(err));
        exit(1);
    }
}
int main(void) {
    const uint64_t base = 0x100000000ull;
    enum { blocks = 48000 };
    static uint32_t code[2*blocks];
    for (unsigned i = 0; i < blocks; ++i) {
        code[i*2] = 0x91000400; // add x0, x0, #1
        code[i*2+1] = 0x14000001; // b .+4
    }
    size_t initial = executable_commit();
    uc_engine *uc;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_tcg_buffer_size(uc, 32u << 20));
    check(uc_mem_map(uc, base, (sizeof code + 4095) & ~4095u, UC_PROT_ALL));
    check(uc_mem_write(uc, base, code, sizeof code));
#ifndef IUWP_BASELINE
    unsigned seen = 0;
#endif
    uint64_t expected = 0;
    for (unsigned i = 0; i < 5; ++i) {
        unsigned count = i % 2 ? blocks : 128;
        if (i && !(i % 2)) check(uc_ctl_flush_tb(uc));
        check(uc_emu_start(uc, base, base + count * 8, 0, 0));
        uint64_t got = 0;
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &got));
        expected += count;
        if (got != expected) return 2;
        size_t before = executable_commit(), freed = 0;
#ifndef IUWP_BASELINE
        freed = iuwp_trim_jit(uc, &seen);
        if (i && !(i % 2) && !freed) return 3;
        if (iuwp_trim_jit(uc, &seen)) return 4;
#endif
        size_t after = executable_commit();
        if (before - after != freed) return 5;
        printf("%u %zu %zu\n", i, after - initial, freed);
    }
    check(uc_close(uc));
    return executable_commit() != initial;
}

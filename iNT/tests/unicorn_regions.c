/* Force several full rotations in a small arena and observe actual cache
 * reuse, direct links across slices, invalidation and fault PC recovery. */
#include <unicorn/unicorn.h>
#include <stdio.h>
#include <stdlib.h>

extern uint64_t iuwp_recycled_regions(uc_engine *);
extern void iuwp_translation_stats(uc_engine *, uint64_t [3]);
#define BASE UINT64_C(0x100000000)
#define STOP (BASE + 0x100000)
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define OK(x) REQUIRE((x) == UC_ERR_OK)

static void run(uc_engine *uc, uint64_t pc, uint64_t expected)
{
    uint64_t value = 0;
    OK(uc_reg_write(uc, UC_ARM64_REG_X0, &value));
    OK(uc_emu_start(uc, pc, STOP, 0, 0));
    OK(uc_reg_read(uc, UC_ARM64_REG_X0, &value));
    REQUIRE(value == expected);
}

int main(void)
{
    uc_engine *uc;
    uc_tb tb;
    uint64_t stats[3] = {0}, stop = STOP, pc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_ctl_set_tcg_buffer_size(uc, 4u << 20));
    OK(uc_mem_map(uc, BASE, 0x101000, UC_PROT_ALL));
    OK(uc_reg_write(uc, UC_ARM64_REG_X1, &stop));
    iuwp_translation_stats(uc, stats);

    /* Two entry points on one page allocated in different regions. */
    uint32_t code[] = {0x91000400, 0xd61f0020, 0x17fffffe}; /* add 1, br x1, b BASE */
    OK(uc_mem_write(uc, BASE, code, sizeof code));
    run(uc, BASE, 1);
    uint32_t stream[2048];
    for (unsigned i = 0; i < 2048; i += 2) {
        stream[i] = 0x91000400;      /* add x0, x0, #1 */
        stream[i + 1] = 0x14000001;  /* b .+4 */
    }
    for (pc = BASE + 8192; pc < STOP; pc += sizeof stream)
        OK(uc_mem_write(uc, pc, stream, sizeof stream));
    /* Fill without running. On exhaustion the request unwinds to its own
     * frame. A retry starts in the newly available region. */
    uint64_t first = 0;
    for (pc = BASE + 8192; pc < STOP; pc += 8) {
        if (pc >= BASE + 0x12000 && (pc & 4095) == 0) run(uc, BASE + 8, 1);
        uc_err err = uc_ctl_request_cache(uc, pc, &tb);
        if (err == UC_ERR_NOMEM) {
            REQUIRE(iuwp_recycled_regions(uc) == 1);
            first = pc;
            break;
        }
        REQUIRE(err == UC_ERR_OK && tb.pc == pc);
    }
    REQUIRE(first);
    uint64_t before = stats[1];
    OK(uc_ctl_request_cache(uc, first - 8, &tb));
    REQUIRE(stats[1] == before);
    OK(uc_ctl_request_cache(uc, BASE, &tb));
    REQUIRE(stats[1] == before + 1);
    run(uc, BASE + 8, 1);
    run(uc, first, (STOP - first) / 8);
    REQUIRE(iuwp_recycled_regions(uc) > 8);

    OK(uc_ctl_flush_tb(uc));
    run(uc, BASE, 1);
    uint32_t fault[] = {0x91000400, 0xf9400043, 0xd61f0020}; /* ldr x3,[x2] */
    OK(uc_mem_write(uc, BASE + 4096, fault, sizeof fault));
    OK(uc_ctl_request_cache(uc, BASE + 4096, &tb));
    run(uc, STOP - (6000 * 8), 6000);
    REQUIRE(uc_emu_start(uc, BASE + 4096, STOP, 0, 0) == UC_ERR_READ_UNMAPPED);
    OK(uc_reg_read(uc, UC_ARM64_REG_PC, &pc));
    REQUIRE(pc == BASE + 4100);
    OK(uc_mem_protect(uc, BASE, 4096, UC_PROT_READ | UC_PROT_WRITE));
    REQUIRE(uc_emu_start(uc, BASE, STOP, 0, 0) == UC_ERR_FETCH_PROT);
    code[0] = 0x91001c00; /* add 7 */
    OK(uc_mem_write(uc, BASE, code, sizeof code));
    OK(uc_mem_protect(uc, BASE, 4096, UC_PROT_ALL));
    run(uc, BASE + 8, 7);
    run(uc, BASE + 8192, (STOP - BASE - 8192) / 8);
    run(uc, BASE + 8, 7);
    printf("first rollover after %llu requests, %llu regions recycled\n",
           (unsigned long long)((first - BASE - 8192) / 8),
           (unsigned long long)iuwp_recycled_regions(uc));
    OK(uc_close(uc));
    return 0;
}

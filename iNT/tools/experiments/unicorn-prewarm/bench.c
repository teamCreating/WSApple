// SPDX-License-Identifier: GPL-3.0-only
#include "prewarm.h"

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);
extern void iuwp_translation_stats(uc_engine *, uint64_t stats[3]);

#define REQUIRE(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
#define OK(c) REQUIRE((c) == UC_ERR_OK)
enum { Hot = 1024, Once = 512, Rounds = 5 };
static uint64_t reg(uc_engine *uc, int r) {
    uint64_t value;
    OK(uc_reg_read(uc, r, &value));
    return value;
}
static void put(uc_engine *uc, int r, uint64_t x) {
    OK(uc_reg_write(uc, r, &x));
}
static LONGLONG ticks(void) {
    LARGE_INTEGER t;
    REQUIRE(QueryPerformanceCounter(&t));
    return t.QuadPart;
}
static void stop_poll(uc_engine *uc, uint64_t pc, uint32_t bytes, void *ctx) {
    (void)pc;
    (void)bytes;
    ++*(unsigned *)ctx;
    OK(uc_emu_stop(uc));
}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    bool train = !strcmp(argv[1], "train"), warm = !strcmp(argv[1], "warm");
    bool verify = !strcmp(argv[1], "verify");
    if (!train && !warm && !verify && strcmp(argv[1], "cold")) return 2;
    // Rebase between recording and use. All direct branches are PC-relative.
    const uint64_t base = train ? UINT64_C(0x100000000) : UINT64_C(0x180000000);
    const uint64_t end = base + (Hot + Once) * 8;
    uint32_t page[Instructions] = {0};
    for (unsigned i = 0; i < Hot + Once; ++i) {
        page[2*i] = 0x91000400; // add x0, x0, #1
        page[2*i+1] = 0x14000001; // b next
    }
    page[2*Hot-2] = 0xf1000421; // subs x1, x1, #1
    page[2*Hot-1] = 0x54000001 | ((1u - 2*Hot) & 0x7ffff) << 5; // b.ne base
    LARGE_INTEGER hz;
    REQUIRE(QueryPerformanceFrequency(&hz));
    LONGLONG start = ticks();
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_ctl_set_page_size(uc, PageBytes));
    OK(uc_mem_map(uc, base, PageBytes, UC_PROT_ALL));
    OK(uc_mem_write(uc, base, page, sizeof page));
    OK(uc_mem_protect(uc, base, PageBytes, UC_PROT_READ | UC_PROT_EXEC));
    uint64_t stats[3] = {0};
    iuwp_translation_stats(uc, stats);
    uint32_t *budget = iuwp_attach_budget(uc, 0, 0, 0, true);
    unsigned polls = 0;
    iuwp_bind_poll(uc, stop_poll, &polls);
    put(uc, UC_ARM64_REG_X1, Rounds);
    Recorder record = {.base = base};
    uc_hook hook;
    if (train) {
        REQUIRE(page_identity(uc, base, record.history.digest));
        OK(uc_hook_add(uc, &hook, UC_HOOK_BLOCK, record_entry, &record, base, end - 1));
    }
    if (verify) {
        OK(uc_mem_protect(uc, base, PageBytes, UC_PROT_READ));
        REQUIRE(!prewarm(uc, base, argv[2], Hot));
        OK(uc_mem_protect(uc, base, PageBytes, UC_PROT_ALL));
        REQUIRE(!prewarm(uc, base, argv[2], Hot));
        uint32_t alternate = 0x91000800;
        OK(uc_mem_write(uc, base, &alternate, 4));
        OK(uc_mem_protect(uc, base, PageBytes, UC_PROT_READ | UC_PROT_EXEC));
        REQUIRE(!prewarm(uc, base, argv[2], Hot));
        OK(uc_mem_write(uc, base, page, 4));
        REQUIRE(prewarm(uc, base, argv[2], 2) == 2 && stats[1] == 2);
        *budget = 0x7ffe0000;
        OK(uc_emu_start(uc, base, end, 0, 0));
        REQUIRE(polls == 1 && reg(uc, UC_ARM64_REG_PC) == base + 8 && reg(uc, UC_ARM64_REG_X0) == 1);
        *budget = 0;
        OK(uc_mem_protect(uc, base, PageBytes, UC_PROT_READ));
        REQUIRE(uc_emu_start(uc, base, end, 0, 0) == UC_ERR_FETCH_PROT);
        OK(uc_mem_unmap(uc, base, PageBytes));
        REQUIRE(!prewarm(uc, base, argv[2], Hot));
        OK(uc_mem_map(uc, base, PageBytes, UC_PROT_READ | UC_PROT_EXEC));
        OK(uc_mem_write(uc, base, page, sizeof page));
        OK(uc_mem_write(uc, base, &alternate, 4));
        REQUIRE(!prewarm(uc, base, argv[2], Hot));
        OK(uc_emu_start(uc, base, end, 0, 0));
        REQUIRE(reg(uc, UC_ARM64_REG_X0) == 1 + Hot * Rounds + Once);
        OK(uc_close(uc));
        puts("identity, permissions, cap, budget, invalidation and remap passed");
        return 0;
    }
    LONGLONG before = ticks();
    if (warm) REQUIRE(prewarm(uc, base, argv[2], Instructions) == Hot);
    LONGLONG ready = ticks();
    uint64_t compiled = stats[1];
    REQUIRE(!*budget && !polls && reg(uc, UC_ARM64_REG_X1) == Rounds);
    OK(uc_emu_start(uc, base, end, 0, 0));
    LONGLONG done = ticks();
    REQUIRE(reg(uc, UC_ARM64_REG_X0) == (Hot-1)*Rounds + Once);
    REQUIRE(!reg(uc, UC_ARM64_REG_X1) && reg(uc, UC_ARM64_REG_PC) == end);
    REQUIRE(!polls && *budget == (Hot*Rounds+Once)*0x10002u);
    REQUIRE(!stats[2] && compiled == (warm ? Hot : 0));
    if (train) {
        for (unsigned i = 0; i < Hot + Once; ++i)
            REQUIRE(record.history.hits[2*i] == (i < Hot ? Rounds : 1));
        FILE *file = fopen(argv[2], "wb");
        REQUIRE(file && fwrite(&record.history, sizeof record.history, 1, file) == 1);
        REQUIRE(!fclose(file));
    }
    double ms = 1000.0 / hz.QuadPart;
    printf("%s,%llu,%llu,%.5f,%.5f,%.5f\n", argv[1], (unsigned long long)compiled,
           (unsigned long long)(stats[1] - compiled), (ready-before)*ms, (done-ready)*ms, (done-start)*ms);
    // The stop address itself generates one additional, nonexecuting TB.
    REQUIRE(stats[1] == Hot + Once + 1);
    OK(uc_close(uc));
    return 0;
}

/* Optional Windows x64 unit probe. Link the same file against each archive.
 * Every consumer gets new read-only views and a fresh translation cache. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <unicorn/unicorn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);
extern void iuwp_native_attach(uc_engine *, const void *, void *, uint64_t [2]);
extern void iuwp_native_peers(uc_engine *, const void *, const void *, uint64_t [2]);
extern size_t iuwp_native_bytes(void);
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define OK(x) REQUIRE((x) == UC_ERR_OK)
#define BASE UINT64_C(0x100001000)
enum { BLOCKS = 8192, SOURCES = 3 };

static void unexpected_poll(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    (void)uc; (void)pc; (void)size; (void)data;
    abort();
}

static unsigned resident(void *view) {
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    size_t count = (iuwp_native_bytes() + info.dwPageSize - 1) / info.dwPageSize;
    PSAPI_WORKING_SET_EX_INFORMATION *pages = calloc(count, sizeof *pages);
    REQUIRE(pages);
    for (size_t i = 0; i < count; ++i)
        pages[i].VirtualAddress = (char *)view + i * info.dwPageSize;
    REQUIRE(QueryWorkingSetEx(GetCurrentProcess(), pages, (DWORD)(count * sizeof *pages)));
    unsigned total = 0;
    for (size_t i = 0; i < count; ++i) total += pages[i].VirtualAttributes.Valid;
    free(pages);
    return total;
}

static void request_blocks(uc_engine *uc, void *views[SOURCES], const char *name,
                           const char *phase, uint64_t stats[2], uint64_t peers[2]) {
    ULONG64 before, after;
    REQUIRE(QueryThreadCycleTime(GetCurrentThread(), &before));
    for (unsigned i = 0; i < BLOCKS; ++i) {
        uc_tb tb;
        OK(uc_ctl_request_cache(uc, BASE + i * 8, &tb));
        REQUIRE(tb.pc == BASE + i * 8 && tb.size == 8);
    }
    REQUIRE(QueryThreadCycleTime(GetCurrentThread(), &after));
    unsigned pages = 0;
    for (unsigned i = 0; i < SOURCES; ++i) if (views[i]) pages += resident(views[i]);
    printf("%s,%s,%u,%llu,%llu,%llu,%llu,%u,%.2f\n", name, phase, BLOCKS, stats[0], stats[1],
           peers[0], peers[1], pages, (double)(after - before) / BLOCKS);
}

static void measure(HANDLE sections[SOURCES], const char *name, unsigned source, unsigned stride,
                    bool publish) {
    uint32_t code[BLOCKS * 2];
    uint64_t stats[2] = {0}, peers[2] = {0};
    void *views[SOURCES] = {0};
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_mem_map(uc, BASE, sizeof code, UC_PROT_ALL));
    for (unsigned i = 0; i < BLOCKS; ++i) {
        unsigned add = stride && i % stride == 0 ? source + 1 : SOURCES + 1;
        code[2*i] = 0x91000000 | (add << 10); /* add x0, x0, #add */
        code[2*i+1] = 0x14000001;              /* b next */
    }
    OK(uc_mem_write(uc, BASE, code, sizeof code));
    *iuwp_attach_budget(uc, 0, 0, 0, true) = 0;
    iuwp_bind_poll(uc, unexpected_poll, NULL);
    for (unsigned i = 0; i < SOURCES; ++i) {
        if (publish && i != source) continue;
        views[i] = MapViewOfFile(sections[i], publish ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, 0);
        REQUIRE(views[i]);
    }
    if (publish) iuwp_native_attach(uc, NULL, views[source], stats);
    else {
        iuwp_native_attach(uc, views[0], NULL, stats);
        iuwp_native_peers(uc, views[1], views[2], peers);
    }
    request_blocks(uc, views, name, "cold", stats, peers);
    if (publish) REQUIRE(stats[0] && !stats[1]);
    else {
        REQUIRE(!stats[0] && (stride ? stats[1] > 0 : stats[1] == 0));
        REQUIRE(peers[0] == (source == 1 ? stats[1] : 0));
        REQUIRE(peers[1] == (source == 2 ? stats[1] : 0));
        /* Keep the native mappings, discard only the engine-local TBs. */
        uint64_t expected = stats[1];
        OK(uc_ctl_flush_tb(uc));
        stats[1] = peers[0] = peers[1] = 0;
        request_blocks(uc, views, name, "warm", stats, peers);
        REQUIRE(stats[1] == expected);
        REQUIRE(peers[0] == (source == 1 ? expected : 0));
        REQUIRE(peers[1] == (source == 2 ? expected : 0));
    }
    OK(uc_close(uc));
    for (unsigned i = 0; i < SOURCES; ++i) if (views[i]) REQUIRE(UnmapViewOfFile(views[i]));
}

int main(int argc, char **argv) {
    if (argc == 2) {
        char *tail;
        unsigned long cpu = strtoul(argv[1], &tail, 10);
        REQUIRE(tail != argv[1] && !*tail && cpu < sizeof(DWORD_PTR) * 8);
        REQUIRE(SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)1 << cpu));
    } else REQUIRE(argc == 1);
    HANDLE sections[SOURCES];
    puts("case,phase,blocks,published,reused,early,proxy,resident_pages,thread_cycles_per_request");
    for (unsigned i = 0; i < SOURCES; ++i) {
        sections[i] = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                         (DWORD)iuwp_native_bytes(), NULL);
        REQUIRE(sections[i]);
        measure(sections, "publish", i, 1, true);
    }
    measure(sections, "miss", 0, 0, false);
    measure(sections, "mixed", 2, 12, false);
    measure(sections, "root", 0, 1, false);
    measure(sections, "proxy", 2, 1, false);
    for (unsigned i = 0; i < SOURCES; ++i) REQUIRE(CloseHandle(sections[i]));
    return 0;
}

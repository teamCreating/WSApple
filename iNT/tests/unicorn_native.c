/* Exercise real Windows processes and a read-only inherited section. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unicorn/unicorn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_bind_poll(uc_engine *, uc_cb_hookcode_t, void *);
extern void iuwp_native_attach(uc_engine *, const void *, void *, uint64_t [2]);
extern void iuwp_native_peers(uc_engine *, const void *, const void *, uint64_t [2]);
extern size_t iuwp_native_bytes(void);
#define PC UINT64_C(0x100001000)
#define REQUIRE(x) do { if (!(x)) { fprintf(stderr,"line %d: %s\n",__LINE__,#x); exit(1); } } while (0)
#define OK(x) REQUIRE((x) == UC_ERR_OK)

static void poll_block(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    (void)size;
    (void)data;
    REQUIRE(pc == PC + 8);
    OK(uc_emu_stop(uc));
}

static void observe(uc_engine *uc, uint64_t pc, uint32_t size, void *data) {
    (void)uc;
    (void)pc;
    (void)size;
    ++*(unsigned *)data;
}

static void exercise(const void *reader, void *writer, unsigned variant, bool hook,
                     const void *early, const void *proxy, unsigned hit) {
    uint32_t code[] = {
        0x91000400, 0x14000001, /* add x0, x0, #1; b next */
        0x91000800, 0x94000002, /* add x0, x0, #2; bl last */
        0xd4200000,             /* unreachable */
        0x8b000000, 0x14000001, /* add x0, x0, x0; b stop */
    };
    unsigned immediate = 1 + 3 * variant;
    code[0] = 0x91000000 | (immediate << 10);
    uc_engine *uc;
    uc_hook h;
    uint64_t stats[2] = {0};
    uint64_t peer_hits[2] = {0};
    unsigned observed = 0;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_mem_map(uc, PC, 4096, UC_PROT_ALL));
    OK(uc_mem_write(uc, PC, code, sizeof code));
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, poll_block, NULL);
    iuwp_native_attach(uc, reader, writer, stats);
    if (early || proxy) iuwp_native_peers(uc, early, proxy, peer_hits);
    if (hook) OK(uc_hook_add(uc, &h, UC_HOOK_CODE, observe, &observed, PC, PC + 4));
    for (unsigned pass = 0; pass < 3; pass++) {
        uint64_t x0 = 0, lr = 0;
        OK(uc_reg_write(uc, UC_ARM64_REG_X0, &x0));
        *counter = pass == 2 ? 0x7ffe0000 : 0;
        OK(uc_emu_start(uc, PC, PC + sizeof code, 0, 0));
        OK(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
        OK(uc_reg_read(uc, UC_ARM64_REG_LR, &lr));
        REQUIRE(x0 == (pass == 2 ? immediate : 2 * (immediate + 2)));
        REQUIRE(lr == PC + 16);
        if (!pass) {
            REQUIRE(stats[1] == (reader && !hook ? (variant && !hit ? 2 : 3) : 0));
            REQUIRE(peer_hits[0] == (hit == 1) && peer_hits[1] == (hit == 2));
        }
    }
    printf("published=%llu reused=%llu variant=%u hook=%d early=%llu proxy=%llu\n",
           stats[0], stats[1], variant, hook, peer_hits[0], peer_hits[1]);
    REQUIRE(stats[0] == (writer ? (reader ? 1 : 3) : 0));
    if (hook) REQUIRE(stats[1] == 0);
    REQUIRE(observed == (hook ? 6 : 0));
    OK(uc_mem_protect(uc, PC, 4096, UC_PROT_READ));
    REQUIRE(uc_emu_start(uc, PC, PC + sizeof code, 0, 0) == UC_ERR_FETCH_PROT);
    OK(uc_close(uc));
}

/* Choose a page where the first ADD cancels the low PC bits in the tag.
 * Zero must still mean unpublished. Varying later words leaves the tag
 * unchanged and exercises the exact-match check in each section. */
static void check_directory(const void *reader, const void *peer, void *writer,
                            unsigned count, unsigned increment, bool indirect,
                            unsigned published, unsigned reused, unsigned peer_hit) {
    const uint64_t base = UINT64_C(0x91000400) << 2;
    uint32_t code[17];
    REQUIRE(count >= 3 && count <= sizeof code / sizeof *code);
    for (unsigned i = 0; i < count - 1; ++i) code[i] = 0x91000400;
    code[count - 2] = 0x91000000 | (increment << 10);
    code[count - 1] = indirect ? 0xd61f0020 : 0x14000001; /* br x1 or b next */
    uint64_t stop = base + 4 * count, result = 0, stats[2] = {0}, peers[2] = {0};
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_mem_map(uc, base, 4096, UC_PROT_ALL));
    OK(uc_mem_write(uc, base, code, 4 * count));
    OK(uc_reg_write(uc, UC_ARM64_REG_X1, &stop));
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, poll_block, NULL);
    *counter = 0;
    iuwp_native_attach(uc, reader, writer, stats);
    if (peer) iuwp_native_peers(uc, NULL, peer, peers);
    OK(uc_emu_start(uc, base, stop, 0, 0));
    OK(uc_reg_read(uc, UC_ARM64_REG_X0, &result));
    REQUIRE(result == count - 2 + increment);
    REQUIRE(stats[0] == published && stats[1] == reused);
    REQUIRE(peers[0] == 0 && peers[1] == peer_hit);
    OK(uc_close(uc));
}

static void directory_tests(size_t bytes) {
    const size_t directory = 64 * 1024;
    void *root = VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    void *peer = VirtualAlloc(NULL, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    REQUIRE(root && peer && bytes > directory);
    DWORD old;
    /* A wrong read faults the fixture. Ineligible TBs must skip even the
     * directory. A cold miss must not touch the payload of either view. */
    REQUIRE(VirtualProtect(root, bytes, PAGE_NOACCESS, &old));
    check_directory(root, peer, NULL, 17, 1, false, 0, 0, 0);
    check_directory(root, peer, NULL, 16, 1, true, 0, 0, 0);
    REQUIRE(VirtualProtect(root, directory, PAGE_READONLY, &old));
    REQUIRE(VirtualProtect((char *)peer + directory, bytes - directory, PAGE_NOACCESS, &old));
    check_directory(root, peer, NULL, 16, 1, false, 0, 0, 0);
    REQUIRE(VirtualProtect(root, bytes, PAGE_READWRITE, &old));
    REQUIRE(VirtualProtect(peer, bytes, PAGE_READWRITE, &old));
    check_directory(NULL, NULL, root, 16, 1, false, 1, 0, 0);
    check_directory(NULL, NULL, root, 16, 2, false, 0, 0, 0);
    check_directory(root, NULL, peer, 16, 2, false, 1, 0, 0);
    REQUIRE(VirtualProtect(root, bytes, PAGE_READONLY, &old));
    REQUIRE(VirtualProtect(peer, bytes, PAGE_READONLY, &old));
    check_directory(root, peer, NULL, 16, 1, false, 0, 1, 0);
    check_directory(root, peer, NULL, 16, 2, false, 0, 1, 1);
    check_directory(root, peer, NULL, 16, 3, false, 0, 0, 0);
    check_directory(root, peer, NULL, 15, 1, false, 0, 0, 0);
    REQUIRE(VirtualFree(root, 0, MEM_RELEASE));
    REQUIRE(VirtualFree(peer, 0, MEM_RELEASE));
    puts("native directory guards and collisions passed");
}

static void worker(HANDLE sections[3], unsigned role) {
    HANDLE handles[3];
    for (unsigned i = 0; i < 3; ++i)
        REQUIRE(DuplicateHandle(GetCurrentProcess(), sections[i], GetCurrentProcess(), &handles[i],
                                role && role == i ? FILE_MAP_WRITE : FILE_MAP_READ, TRUE, 0));
    wchar_t path[32768], cmd[128];
    REQUIRE(GetModuleFileNameW(NULL, path, 32768));
    swprintf(cmd, 128, L"worker %u %llu %llu %llu", role, (unsigned long long)(uintptr_t)handles[0],
             (unsigned long long)(uintptr_t)handles[1], (unsigned long long)(uintptr_t)handles[2]);
    STARTUPINFOW startup = { .cb = sizeof startup };
    PROCESS_INFORMATION child;
    REQUIRE(CreateProcessW(path, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &child));
    REQUIRE(WaitForSingleObject(child.hProcess, 15000) == WAIT_OBJECT_0);
    DWORD status;
    REQUIRE(GetExitCodeProcess(child.hProcess, &status));
    if (status) fprintf(stderr, "reader exited 0x%lx\n", status);
    REQUIRE(status == 0);
    CloseHandle(child.hProcess);
    CloseHandle(child.hThread);
    for (unsigned i = 0; i < 3; ++i) CloseHandle(handles[i]);
}

int main(int argc, char **argv) {
    size_t bytes = iuwp_native_bytes();
    if (argc == 5) {
        unsigned role = (unsigned)strtoul(argv[1], NULL, 10);
        void *views[3];
        for (unsigned i = 0; i < 3; ++i) {
            HANDLE h = (HANDLE)(uintptr_t)strtoull(argv[i + 2], NULL, 10);
            bool own = role && role == i;
            if (!own) REQUIRE(!MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, bytes));
            views[i] = MapViewOfFile(h, own ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, bytes);
            REQUIRE(views[i]);
            CloseHandle(h);
        }
        if (role) {
            REQUIRE(role <= 2);
            // The root already holds two identical blocks. The third shares
            // a PC with a different instruction in each independent section.
            exercise(views[0], views[role], role, false, role == 2 ? views[1] : NULL,
                     role == 1 ? views[2] : NULL, 0);
        } else {
            exercise(views[0], NULL, 0, false, NULL, NULL, 0);
            exercise(views[0], NULL, 1, false, NULL, NULL, 0);
            exercise(views[0], NULL, 0, true, NULL, NULL, 0);
            for (unsigned variant = 0; variant <= 2; ++variant)
                exercise(views[0], NULL, variant, false, views[1], views[2], variant);
            exercise(views[0], NULL, 3, false, views[1], views[2], 0);
            exercise(views[0], NULL, 2, true, views[1], views[2], 0);
        }
        for (unsigned i = 0; i < 3; ++i) UnmapViewOfFile(views[i]);
        return 0;
    }
    directory_tests(bytes);
    HANDLE sections[3];
    for (unsigned i = 0; i < 3; ++i) {
        sections[i] = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)bytes, NULL);
        REQUIRE(sections[i]);
    }
    void *writer = MapViewOfFile(sections[0], FILE_MAP_WRITE, 0, 0, bytes);
    REQUIRE(writer);
    exercise(NULL, writer, 0, false, NULL, NULL, 0);
    UnmapViewOfFile(writer);
    worker(sections, 1);
    worker(sections, 2);
    worker(sections, 0);
    for (unsigned i = 0; i < 3; ++i) CloseHandle(sections[i]);
    return 0;
}

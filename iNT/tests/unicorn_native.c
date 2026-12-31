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

static void exercise(const void *reader, void *writer, bool changed, bool hook) {
    uint32_t code[] = {
        0x91000400, 0x14000001, /* add x0, x0, #1; b next */
        0x91000800, 0x94000002, /* add x0, x0, #2; bl last */
        0xd4200000,             /* unreachable */
        0x8b000000, 0x14000001, /* add x0, x0, x0; b stop */
    };
    if (changed) code[0] = 0x91001000;
    uc_engine *uc;
    uc_hook h;
    uint64_t stats[2] = {0};
    unsigned observed = 0;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_mem_map(uc, PC, 4096, UC_PROT_ALL));
    OK(uc_mem_write(uc, PC, code, sizeof code));
    uint32_t *counter = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, poll_block, NULL);
    iuwp_native_attach(uc, reader, writer, stats);
    if (hook) OK(uc_hook_add(uc, &h, UC_HOOK_CODE, observe, &observed, PC, PC + 4));
    for (unsigned pass = 0; pass < 3; pass++) {
        uint64_t x0 = 0, lr = 0;
        OK(uc_reg_write(uc, UC_ARM64_REG_X0, &x0));
        *counter = pass == 2 ? 0x7ffe0000 : 0;
        OK(uc_emu_start(uc, PC, PC + sizeof code, 0, 0));
        OK(uc_reg_read(uc, UC_ARM64_REG_X0, &x0));
        OK(uc_reg_read(uc, UC_ARM64_REG_LR, &lr));
        REQUIRE(x0 == (pass == 2 ? (changed ? 4 : 1) : (changed ? 12 : 6)));
        REQUIRE(lr == PC + 16);
        if (!pass) REQUIRE(stats[1] == (reader && !hook ? (changed ? 2 : 3) : 0));
    }
    printf("published=%llu reused=%llu changed=%d hook=%d\n", stats[0], stats[1], changed, hook);
    REQUIRE(stats[0] == (writer ? 3 : 0));
    if (hook) REQUIRE(stats[1] == 0);
    REQUIRE(observed == (hook ? 6 : 0));
    OK(uc_mem_protect(uc, PC, 4096, UC_PROT_READ));
    REQUIRE(uc_emu_start(uc, PC, PC + sizeof code, 0, 0) == UC_ERR_FETCH_PROT);
    OK(uc_close(uc));
}

int main(int argc, char **argv) {
    size_t bytes = iuwp_native_bytes();
    if (argc == 2) {
        HANDLE section = (HANDLE)(uintptr_t)strtoull(argv[1], NULL, 10);
        REQUIRE(!MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, bytes));
        const void *reader = MapViewOfFile(section, FILE_MAP_READ, 0, 0, bytes);
        REQUIRE(reader);
        exercise(reader, NULL, false, false);
        exercise(reader, NULL, true, false);
        exercise(reader, NULL, false, true);
        UnmapViewOfFile(reader);
        CloseHandle(section);
        return 0;
    }
    HANDLE section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)bytes, NULL);
    void *writer = MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, bytes);
    REQUIRE(writer);
    exercise(NULL, writer, false, false);
    UnmapViewOfFile(writer);
    HANDLE reader;
    REQUIRE(DuplicateHandle(GetCurrentProcess(), section, GetCurrentProcess(), &reader, FILE_MAP_READ, TRUE, 0));
    CloseHandle(section);
    wchar_t path[32768], cmd[96];
    REQUIRE(GetModuleFileNameW(NULL, path, 32768));
    swprintf(cmd, 96, L"reader %llu", (unsigned long long)(uintptr_t)reader);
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
    CloseHandle(reader);
    return 0;
}

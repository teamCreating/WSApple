// SPDX-License-Identifier: GPL-3.0-only
#include "shared_gate.h"

enum { LOAD64, STORE64, LOAD32, STORE32, STORE, CLEAR, READ, LOOP, PATCH = LOOP + 3 };
static const uint32_t program[] = {
    0xc85ffc60, // LDAXR X0,[X3]
    0xc801fc60, // STLXR W1,X0,[X3]
    0x885ffc60, // LDAXR W0,[X3]
    0x8801fc60, // STLXR W1,W0,[X3]
    0xf9000060, // STR X0,[X3]
    0xd5033f5f, // CLREX
    0xf9400060, // LDR X0,[X3]
    0x91000400, // ADD X0,X0,#1
    0xf1000442, // SUBS X2,X2,#1
    0x54ffffc1, // B.NE loop
    0x91000400, // ADD X0,X0,#1 (replaceable)
    0x14000001, // B next
    0x91000400, // ADD X0,X0,#1
};

typedef struct {
    Lane lane;
    HANDLE start, done, thread, entered, resume;
    DWORD_PTR mask;
    unsigned first, count;
    bool serial, stop;
} Worker;

static DWORD WINAPI worker_main(void *opaque) {
    Worker *w = opaque;
    REQUIRE(SetThreadAffinityMask(GetCurrentThread(), w->mask));
    for (;;) {
        REQUIRE(WaitForSingleObject(w->start, INFINITE) == WAIT_OBJECT_0);
        if (w->stop) return 0;
        uc_err err = run_slice(&w->lane, w->first, w->count, w->serial);
        if (err) fprintf(stderr, "slice %u pc %llx %s\n", w->first,
                         (unsigned long long)get(w->lane.uc, UC_ARM64_REG_PC), uc_strerror(err));
        OK(err);
        REQUIRE(SetEvent(w->done));
    }
}

static void submit(Worker *w, unsigned first, unsigned count, bool serial) {
    w->first = first;
    w->count = count;
    w->serial = serial;
    REQUIRE(SetEvent(w->start));
}

static void join_pair(Worker *w) {
    HANDLE handles[] = {w[0].done, w[1].done};
    REQUIRE(WaitForMultipleObjects(2, handles, TRUE, 30000) == WAIT_OBJECT_0);
}

static void dispatch(Worker *w, unsigned first, unsigned count, bool serial) {
    submit(w, first, count, serial);
    submit(w + 1, first, count, serial);
    join_pair(w);
}

static void check_decoder(void) {
    REQUIRE(register_slice(program + LOOP, 3));
    REQUIRE(register_slice(program + PATCH, 3));
    REQUIRE(!register_slice(program + LOOP + 1, 2)); // backward escape
    REQUIRE(!register_slice(program, 2));
    const uint32_t unsafe[] = {0x14000002, 0xd61f0000, 0xd4000001, 0xf9000060};
    for (unsigned i = 0; i < 4; ++i) REQUIRE(!register_slice(unsafe + i, 1));
}

static void check_exclusive(Worker *w, unsigned load) {
    Lane *a = &w[0].lane, *b = &w[1].lane;
    const uint64_t high = load == LOAD32 ? UINT64_C(0xa55a112200000000) : 0;
    put(a->uc, R0, high);
    OK(run_slice(a, STORE, 1, false));
    // Both CPUs reserve the same value before competing to update it.
    for (unsigned i = 0; i < 256; ++i) {
        dispatch(w, load, 1, false);
        REQUIRE(get(a->uc, R0) == i && get(b->uc, R0) == i);
        put(a->uc, R0, i + 1);
        put(b->uc, R0, i + 1);
        dispatch(w, load + 1, 1, false);
        REQUIRE(get(a->uc, R1) + get(b->uc, R1) == 1);
    }
    OK(run_slice(b, READ, 1, false));
    REQUIRE(get(b->uc, R0) == high + 256);
    // A peer writes and restores the original bytes between LDAXR and STLXR.
    OK(run_slice(a, load, 1, false));
    put(b->uc, R0, high + 77);
    OK(run_slice(b, STORE, 1, false));
    put(b->uc, R0, high + 256);
    OK(run_slice(b, STORE, 1, false));
    put(a->uc, R0, 99);
    OK(run_slice(a, load + 1, 1, false));
    REQUIRE(get(a->uc, R1) == 1);
    OK(run_slice(b, READ, 1, false));
    REQUIRE(get(b->uc, R0) == high + 256);
    OK(run_slice(a, load, 1, false));
    OK(run_slice(a, CLEAR, 1, false));
    OK(run_slice(a, load + 1, 1, false));
    REQUIRE(get(a->uc, R1) == 1);
}

static void check_reader(uc_engine *uc, uint64_t pc, uint32_t size, void *ctx) {
    (void)uc; (void)pc; (void)size;
    Worker *w = ctx;
    REQUIRE(!w->lane.locked);
    REQUIRE(SetEvent(w->entered));
    REQUIRE(WaitForSingleObject(w->resume, 30000) == WAIT_OBJECT_0);
}

static void check_code(Worker *w) {
    Lane *lanes[] = {&w[0].lane, &w[1].lane};
    AddressSpace *space = lanes[0]->space;
    uc_hook hook;
    w->entered = CreateEventW(NULL, FALSE, FALSE, NULL);
    w->resume = CreateEventW(NULL, FALSE, FALSE, NULL);
    REQUIRE(w->entered && w->resume);
    OK(uc_hook_add(lanes[0]->uc, &hook, UC_HOOK_CODE, check_reader, w,
                   CODE + PATCH * 4, CODE + PATCH * 4));
    for (unsigned i = 0; i < 32; ++i) {
        bool read = i & 1;
        if (i) publish_word(space, lanes, 2, PATCH, read ? program[READ] : program[PATCH]);
        for (unsigned j = 0; j < 2; ++j) put(lanes[j]->uc, R0, 40 + j);
        if (!i) {
            submit(w, PATCH, 3, false);
            REQUIRE(WaitForSingleObject(w->entered, 30000) == WAIT_OBJECT_0);
            REQUIRE(!TryAcquireSRWLockExclusive(&space->code_lock));
            submit(w + 1, PATCH, 3, false);
            REQUIRE(WaitForSingleObject(w[1].done, 30000) == WAIT_OBJECT_0);
            REQUIRE(SetEvent(w->resume));
            REQUIRE(WaitForSingleObject(w->done, 30000) == WAIT_OBJECT_0);
            OK(uc_hook_del(lanes[0]->uc, hook));
            CloseHandle(w->entered);
            CloseHandle(w->resume);
        } else {
            dispatch(w, PATCH, 3, false);
        }
        for (unsigned j = 0; j < 2; ++j)
            REQUIRE(get(lanes[j]->uc, R0) == (read ? 257 : 42 + j));
    }
}

static double compute(Worker *w, unsigned loops, bool serial, bool shared) {
    LARGE_INTEGER before, after, frequency;
    REQUIRE(QueryPerformanceFrequency(&frequency));
    for (unsigned i = 0; i < 2; ++i) {
        put(w[i].lane.uc, R0, i);
        put(w[i].lane.uc, R2, loops);
    }
    REQUIRE(QueryPerformanceCounter(&before));
    dispatch(w, LOOP, 3, serial);
    if (shared) dispatch(w, READ, 1, serial);
    REQUIRE(QueryPerformanceCounter(&after));
    for (unsigned i = 0; i < 2; ++i) {
        REQUIRE(get(w[i].lane.uc, R2) == 0);
        REQUIRE(get(w[i].lane.uc, R0) == (shared ? 256 : loops + i));
    }
    return (after.QuadPart - before.QuadPart) * 1000.0 / frequency.QuadPart;
}

int main(int argc, char **argv) {
    check_decoder();
    AddressSpace space = {.length = sizeof(program) / sizeof(*program)};
    memcpy(space.image, program, sizeof(program));
    Worker w[2] = {0};
    void *page = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    REQUIRE(page);
    DWORD_PTR affinity, system;
    REQUIRE(GetProcessAffinityMask(GetCurrentProcess(), &affinity, &system));
    REQUIRE(affinity && (affinity & (affinity - 1)));
    w[0].mask = affinity & -affinity;
    while (affinity & (affinity - 1)) affinity &= affinity - 1;
    w[1].mask = affinity;
    for (int i = 0; i < 2; ++i) {
        attach_lane(&w[i].lane, &space, page);
        w[i].start = CreateEventW(NULL, FALSE, FALSE, NULL);
        w[i].done = CreateEventW(NULL, FALSE, FALSE, NULL);
        REQUIRE(w[i].start && w[i].done);
        w[i].thread = CreateThread(NULL, 0, worker_main, w + i, 0, NULL);
        REQUIRE(w[i].thread);
    }
    REQUIRE(run_slice(&w[0].lane, LOOP, UINT_MAX, false) == UC_ERR_ARG);
    check_exclusive(w, LOAD32);
    check_exclusive(w, LOAD64);
    check_code(w);
    compute(w, 10000, true, false);
    compute(w, 10000, false, false);
    put(w[0].lane.uc, UC_ARM64_REG_X3, DATA + 4096);
    REQUIRE(run_slice(&w[0].lane, READ, 1, false) == UC_ERR_READ_UNMAPPED);
    put(w[0].lane.uc, UC_ARM64_REG_X3, DATA);
    compute(w, 10000, false, true);
    bool control = argc >= 2 && !strcmp(argv[1], "--control");
    if (control || (argc >= 2 && !strcmp(argv[1], "--measure"))) {
        bool frequent = argc == 3 && !strcmp(argv[2], "--frequent");
        for (unsigned i = 0; i < 8; ++i) {
            double ms[2] = {0};
            for (unsigned j = 0; j < 2; ++j) {
                unsigned arm = (i + j) & 1;
                for (unsigned k = 0; k < (frequent ? 64u : 1u); ++k)
                    ms[arm] += compute(w, frequent ? 10000 : 3000000, control || arm, true);
            }
            printf("%u,%.6f,%.6f\n", i, ms[1], ms[0]);
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        w[i].stop = true;
        REQUIRE(SetEvent(w[i].start));
        REQUIRE(WaitForSingleObject(w[i].thread, 30000) == WAIT_OBJECT_0);
        CloseHandle(w[i].thread);
        CloseHandle(w[i].start);
        CloseHandle(w[i].done);
        OK(uc_close(w[i].lane.uc));
    }
    REQUIRE(VirtualFree(page, 0, MEM_RELEASE));
    puts("Shared exclusive races, ABA, CLREX, code replacement and gated slices passed");
    return 0;
}

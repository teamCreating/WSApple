// SPDX-License-Identifier: GPL-3.0-only
// Offline linked-block and independent CPU probe. No system image or application.
#include "../../../tests/unicorn_pair_fixture.h"
extern size_t iuwp_native_bytes(void);
extern void iuwp_native_attach(uc_engine *, const void *, void *, uint64_t [2]);

#ifdef FORWARD_REGISTERS
extern uint64_t iuwp_forwarded_links(void);
#endif

enum { blocks = 16 };
typedef struct {
    uc_engine *uc;
    uint32_t *budget;
    unsigned callbacks;
    int change;
    bool mixed;
} Cpu;

static void poll(uc_engine *uc, uint64_t pc, uint32_t size, void *arg) {
    Cpu *cpu = arg;
    *cpu->budget = 0;
    if (!cpu->change) return;
    REQUIRE(pc == CODE + 8 && size == 8);
    REQUIRE(get(uc, R0) == 11);
    cpu->callbacks++;
    if (cpu->change == 1) put(uc, R0, 100);
    else OK(uc_emu_stop(uc));
}

static const uint64_t end = CODE + 4 * (2 * blocks + 2);
static void init(Cpu *cpu, unsigned reg) {
    uint32_t code[5 * blocks + 2];
    unsigned n = 0;
    for (unsigned i = 0; i < blocks; ++i) {
        if (cpu->mixed) {
            REQUIRE(!reg);
            code[n++] = 0x8b010000; // ADD X0,X0,X1
            code[n++] = 0xca040000; // EOR X0,X0,X4
            code[n++] = 0xcb010000; // SUB X0,X0,X1
            code[n++] = 0xca040000; // EOR X0,X0,X4
        } else {
            code[n++] = 0x91000400 | reg << 5 | reg; // ADD Xn,Xn,#1
        }
        code[n++] = 0x14000001; // B next
    }
    code[n++] = 0xf1000442; // SUBS X2,X2,#1
    code[n] = 0x54000001 | ((0x80000 - n) << 5);
    uc_engine *uc;
    OK(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    OK(uc_mem_map(uc, CODE, 4096, UC_PROT_ALL));
    OK(uc_mem_write(uc, CODE, code, (n + 1) * sizeof(*code)));
    OK(uc_mem_protect(uc, CODE, 4096, UC_PROT_READ | UC_PROT_EXEC));
    cpu->uc = uc;
    cpu->budget = iuwp_attach_budget(uc, 0, 0, 0, true);
    iuwp_bind_poll(uc, poll, cpu);
    if (cpu->mixed) {
        put(uc, R1, 17);
        put(uc, UC_ARM64_REG_X4, UINT64_MAX);
    }
}

static uint64_t expected(Cpu *cpu, uint64_t seed, unsigned loops) {
    // ~(~(x + 17) - 17) = x + 34 modulo 2^64.
    return seed + (uint64_t)blocks * loops * (cpu->mixed ? 34 : 1);
}

static void run(Cpu *cpu, int reg, uint64_t seed, unsigned loops) {
    put(cpu->uc, reg, seed);
    put(cpu->uc, R2, loops);
    *cpu->budget = 0;
    uint64_t limit = end + (cpu->mixed ? 12 * blocks : 0);
    OK(uc_emu_start(cpu->uc, CODE, limit, 0, 0));
    REQUIRE(get(cpu->uc, reg) == expected(cpu, seed, loops));
    REQUIRE(get(cpu->uc, R2) == 0 && get(cpu->uc, UC_ARM64_REG_PC) == limit);
}

static void test_links(const void *reader, void *writer) {
    Cpu cpu = {0};
    init(&cpu, 0);
    uc_engine *uc = cpu.uc;
    uint64_t stats[2] = {0};
    if (reader || writer) iuwp_native_attach(uc, reader, writer, stats);
#ifdef FORWARD_REGISTERS
    uint64_t before = iuwp_forwarded_links();
#endif
    run(&cpu, R0, UINT64_MAX - 1, 32);
    REQUIRE(stats[0] == (writer ? blocks : 0) && stats[1] == (reader ? blocks : 0));
#ifdef FORWARD_REGISTERS
    printf("forwarded_links=%llu published=%llu reused=%llu\n",
           (unsigned long long)(iuwp_forwarded_links() - before), stats[0], stats[1]);
    REQUIRE(iuwp_forwarded_links() - before >= blocks - 1);
#endif
    for (int i = 1; i <= 2; ++i) {
        put(uc, R0, 10);
        put(uc, R2, 1);
        cpu.change = i;
        *cpu.budget = 0x7ffe0000;
        OK(uc_emu_start(uc, CODE, end, 0, 0));
        REQUIRE(cpu.callbacks == (unsigned)i);
        if (i == 1) REQUIRE(get(uc, R0) == 100 + blocks - 1);
        else {
            REQUIRE(get(uc, UC_ARM64_REG_PC) == CODE + 8 && get(uc, R0) == 11);
            put(uc, R0, 60);
            OK(uc_emu_start(uc, CODE + 8, end, 0, 0));
            REQUIRE(get(uc, R0) == 60 + blocks - 1);
        }
    }
    cpu.change = 0;
    // Replace the target with ADD X0,X1,#1. Its input no longer matches.
    uint32_t replacement = 0x91000420;
    OK(uc_mem_protect(uc, CODE, 4096, UC_PROT_ALL));
    OK(uc_mem_write(uc, CODE + 8, &replacement, sizeof(replacement)));
    OK(uc_ctl_remove_cache(uc, CODE, end));
    OK(uc_mem_protect(uc, CODE, 4096, UC_PROT_READ | UC_PROT_EXEC));
    put(uc, R1, 900);
    put(uc, R2, 10);
    OK(uc_emu_start(uc, CODE, end, 0, 0));
    REQUIRE(get(uc, R0) == 900 + blocks - 1);
    OK(uc_close(uc));
}

static void test_mixed(void) {
    // Forward X0 to EOR, then read X1 from a different source. Check
    // truncation and a conditional exit with both outcomes and dirty flags.
    const uint32_t code[] = {
        0x91000400, 0x14000001, // ADD X0,X0,#1; B next
        0xca030000, 0x14000001, // EOR X0,X0,X3; B next
        0x11000421, 0x14000001, // ADD W1,W1,#1; B next
        0xf1000442, 0x54ffff21, // SUBS X2,X2,#1; B.NE start
    };
    uc_engine *uc = open_engine(4096, code, sizeof(code));
    uint64_t x = UINT64_MAX, mask = UINT64_C(0x9321fe71a521cb4d);
    put(uc, R0, x);
    put(uc, R1, UINT64_MAX);
    put(uc, R2, 5000);
    put(uc, UC_ARM64_REG_X3, mask);
    for (unsigned i = 0; i < 5000; ++i) x = (x + 1) ^ mask;
    OK(uc_emu_start(uc, CODE, CODE + sizeof(code), 0, 0));
    REQUIRE(get(uc, R0) == x && get(uc, R1) == 4999 && get(uc, R2) == 0);
    REQUIRE(get(uc, UC_ARM64_REG_NZCV) == 0x60000000);
    OK(uc_close(uc));
}

// Initialize and warm each engine serially. Timed jobs own private memory.
typedef struct {
    Cpu cpu;
    HANDLE start, finished, thread;
    DWORD_PTR affinity;
    unsigned loops;
    uint64_t seed, elapsed;
    uint64_t exchange_pc;
    bool stop;
} Worker;

static DWORD WINAPI entry(void *opaque) {
    Worker *w = opaque;
    REQUIRE(SetThreadAffinityMask(GetCurrentThread(), w->affinity));
    for (;;) {
        REQUIRE(WaitForSingleObject(w->start, INFINITE) == WAIT_OBJECT_0);
        if (w->stop) return 0;
        if (w->exchange_pc) {
            OK(uc_emu_start(w->cpu.uc, w->exchange_pc, w->exchange_pc + 4, 0, 0));
            REQUIRE(SetEvent(w->finished));
            continue;
        }
        uint64_t t = cycles();
        run(&w->cpu, R0, w->seed, w->loops);
        w->elapsed = cycles() - t;
        // Both CPUs address the same guest VA but own distinct backing.
        // Store outside the cycle count, then verify after both finish.
        OK(uc_emu_start(w->cpu.uc, DATA, DATA + 4, 0, 0));
        REQUIRE(SetEvent(w->finished));
    }
}

static void finish(Worker *w) {
    REQUIRE(WaitForSingleObject(w->finished, 30000) == WAIT_OBJECT_0);
}

static void trial(Worker *workers, unsigned loops, bool parallel, unsigned iteration) {
    LARGE_INTEGER start, stop, frequency;
    REQUIRE(QueryPerformanceFrequency(&frequency));
    for (unsigned i = 0; i < 2; ++i) {
        workers[i].loops = loops + i;
        workers[i].seed = ((uint64_t)i << 60) + iteration;
    }
    REQUIRE(QueryPerformanceCounter(&start));
    for (unsigned i = 0; i < 2; ++i) {
        REQUIRE(SetEvent(workers[i].start));
        if (!parallel) finish(&workers[i]);
    }
    if (parallel) {
        finish(&workers[0]);
        finish(&workers[1]);
    }
    REQUIRE(QueryPerformanceCounter(&stop));
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t value;
        OK(uc_mem_read(workers[i].cpu.uc, DATA + 4096, &value, sizeof value));
        REQUIRE(value == expected(&workers[i].cpu, workers[i].seed, workers[i].loops));
    }
    printf("%s,%u,%.6f,%llu,%llu\n", parallel ? "parallel" : "serial", iteration,
           (stop.QuadPart - start.QuadPart) * 1000.0 / frequency.QuadPart,
           (unsigned long long)workers[0].elapsed, (unsigned long long)workers[1].elapsed);
}

// Untimed two-phase mailbox. Both writers finish before either reads.
// This deliberately does not assume coherent exclusive monitors across CPUs.
static void exchange(Worker *w) {
    const uint64_t shared = DATA + 8192;
    void *page = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    REQUIRE(page);
    for (unsigned i = 0; i < 2; ++i) {
        uc_engine *uc = w[i].cpu.uc;
        OK(uc_mem_map_ptr(uc, shared, 4096, UC_PROT_READ | UC_PROT_WRITE, page));
        put(uc, UC_ARM64_REG_X3, shared + i * 64);
        put(uc, UC_ARM64_REG_X4, shared + (1 - i) * 64);
        OK(uc_emu_start(uc, DATA + 4, DATA + 8, 0, 0));
    }
    for (unsigned round = 0; round < 128; ++round) {
        uint64_t value = UINT64_C(0x1357000000000000) + round * 2;
        for (unsigned i = 0; i < 2; ++i) put(w[i].cpu.uc, R0, value + i);
        for (unsigned phase = 0; phase < 2; ++phase) {
            for (unsigned i = 0; i < 2; ++i) {
                w[i].exchange_pc = DATA + 4 * phase;
                REQUIRE(SetEvent(w[i].start));
            }
            finish(&w[0]);
            finish(&w[1]);
        }
        for (unsigned i = 0; i < 2; ++i)
            REQUIRE(get(w[i].cpu.uc, R1) == value + (1 - i));
    }
    for (unsigned i = 0; i < 2; ++i) OK(uc_mem_unmap(w[i].cpu.uc, shared, 4096));
    REQUIRE(VirtualFree(page, 0, MEM_RELEASE));
}

static void workers(unsigned loops, unsigned rounds, bool mixed, bool check_exchange) {
    Worker w[2] = {0};
    DWORD_PTR mask, system;
    REQUIRE(GetProcessAffinityMask(GetCurrentProcess(), &mask, &system));
    REQUIRE(mask && (mask & (mask - 1)));
    w[0].affinity = mask & -mask;
    while (mask & (mask - 1)) mask &= mask - 1;
    w[1].affinity = mask;
    for (int i = 0; i < 2; ++i) {
        w[i].cpu.mixed = mixed;
#ifdef FORWARD_REGISTERS
        uint64_t before = iuwp_forwarded_links();
#endif
        init(&w[i].cpu, 0);
        const uint32_t transfer[] = {0xf9000060, 0xf9400081}; // STR X0,[X3]; LDR X1,[X4]
        uc_engine *uc = w[i].cpu.uc;
        OK(uc_mem_map(uc, DATA, 8192, UC_PROT_ALL));
        OK(uc_mem_write(uc, DATA, transfer, sizeof(transfer)));
        OK(uc_mem_protect(uc, DATA, 4096, UC_PROT_READ | UC_PROT_EXEC));
        OK(uc_mem_protect(uc, DATA + 4096, 4096, UC_PROT_READ | UC_PROT_WRITE));
        put(uc, UC_ARM64_REG_X3, DATA + 4096);
        OK(uc_emu_start(uc, DATA, DATA + 4, 0, 0));
        run(&w[i].cpu, R0, i, 32);
#ifdef FORWARD_REGISTERS
        REQUIRE(iuwp_forwarded_links() - before >= blocks - 1);
#endif
        w[i].start = CreateEventW(NULL, FALSE, FALSE, NULL);
        w[i].finished = CreateEventW(NULL, FALSE, FALSE, NULL);
        REQUIRE(w[i].start && w[i].finished);
        w[i].thread = CreateThread(NULL, 0, entry, &w[i], 0, NULL);
        REQUIRE(w[i].thread);
    }
    for (unsigned i = 0; i < rounds; ++i) {
        trial(w, loops, (i & 1) != 0, i);
        trial(w, loops, (i & 1) == 0, i);
    }
    if (check_exchange) exchange(w);
    for (int i = 0; i < 2; ++i) {
        w[i].stop = true;
        REQUIRE(SetEvent(w[i].start));
        REQUIRE(WaitForSingleObject(w[i].thread, 30000) == WAIT_OBJECT_0);
        CloseHandle(w[i].thread);
        CloseHandle(w[i].start);
        CloseHandle(w[i].finished);
        OK(uc_close(w[i].cpu.uc));
    }
}

int main(int argc, char **argv) {
    test_links(NULL, NULL);
    void *section = calloc(1, iuwp_native_bytes());
    REQUIRE(section);
    test_links(NULL, section);
    test_links(section, NULL);
    free(section);
    test_mixed();
    for (int reg = 1; reg < 29; ++reg) {
        if (reg == 2) continue;
        Cpu cpu = {0};
        init(&cpu, reg);
        run(&cpu, UC_ARM64_REG_X0 + reg, 0xa500000000000001ULL, 513);
        OK(uc_close(cpu.uc));
    }
    bool measure = argc == 2 && !strcmp(argv[1], "--measure");
    bool mixed = argc == 2 && !strcmp(argv[1], "--mixed");
    if (!mixed) workers(measure ? 500000 : 1000, measure ? 5 : 2, false, !measure);
    if (!measure) workers(mixed ? 250000 : 1000, mixed ? 5 : 2, true, !mixed);
    return 0;
}

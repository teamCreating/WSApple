// SPDX-License-Identifier: GPL-3.0-only
// Test-only translation unit. Exercise the real private scheduler without
// changing the runtime ABI or launching a guest process.
#include "engines/ios/unicorn.cpp"
#include <latch>
using namespace iuwp;
#define VERIFY(x) do { if (!(x)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); \
} } while (0)

static constexpr uint64_t base = 0x100000;
static constexpr size_t peer = Process::firstPthread;

static std::unique_ptr<Engine> pair_cpu() {
    auto cpu = std::make_unique<Engine>();
    auto& e = *cpu;
    auto& p = e.process;
    p.threads[0].tsd = base + 0x2000;
    p.threads[peer].tsd = base + 0x3000;
    p.threads[peer].port = p.ports.createThreadPort();
    p.ports.threadSelf();
    e.set(UC_ARM64_REG_PC, base + 64);
    e.contexts[peer].save(e.uc);
    e.ready.push_back(peer);
    e.set(UC_ARM64_REG_PC, base);
    e.threadPointer(p.threads[0].tsd);
    return cpu;
}

static uint64_t rotate(Engine& e) {
    e.action = Engine::Switch::rotate;
    return e.schedule();
}

static Mounts display_paths(bool board) {
    Mounts paths{};
    paths.systemPid = 42;
    paths.systemParent = 1;
    paths.systemService = board;
    paths.foregroundApplication = paths.systemApplication = !board;
    paths.credentials.uid = paths.credentials.gid = 501;
    paths.signing.flags = codesign::bootStatusPlatform;
    if (board) paths.signing.identifier = system_process::PosterDirectory::springId;
    return paths;
}

static void configure_idroid(Engine& e, bool board) {
    using namespace system_process;
    auto root = std::make_shared<Table>(Handle{}, Table::maximumProcessLimit);
    root->markIdroidProfile();
    e.process.children = std::make_shared<Table>(root->duplicateBootMapping());
    auto paths = display_paths(board);
    e.process.idleWorkingSet.role = board ? BootRole::display : applicationBootRole(paths);
    VERIFY(e.process.idroidDisplaySession() && e.process.idroidDisplaySession()->uuid == root->session().uuid);
    e.configureWorkers(paths, false, nullptr);
    VERIFY(e.allowAhead && e.allowParallel && e.capacity.managed());
    // Replay load samples explicitly. Real background load must never
    // change the expected architectural results of these tests.
    e.capacity.nextSample = UINT64_MAX;
}

static void check_preemption() {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    const uint32_t code[] = {0x91000400, 0x14000001, 0x91000800, 0x14000001};
    VERIFY(uc_mem_map(e.uc, base, 4096, UC_PROT_ALL) == UC_ERR_OK);
    VERIFY(uc_mem_write(e.uc, base, code, sizeof code) == UC_ERR_OK);
    e.counter = iuwp_attach_budget(e.uc, 0, 0, 0, true);
    iuwp_bind_poll(e.uc, Engine::countBlock<false>, &e);
    e.blocksUntilClockCheck = 256;
    e.remainingInstructions = 128;
    e.quantumLeft = 4;
    e.startBatch();
    VERIFY(uc_emu_start(e.uc, base, base + sizeof code, 0, 0) == UC_ERR_OK);
    VERIFY(e.action == Engine::Switch::rotate && e.remainingInstructions == 126);
    VERIFY(e.quantumLeft == 2 && e.reg(UC_ARM64_REG_X0) == 1);
    VERIFY(e.schedule() == base + 64 && e.current == peer);
    VERIFY(e.reg(UC_ARM64_REG_TPIDRRO_EL0) == e.process.threads[peer].tsd);
    VERIFY(e.process.ports.currentThread() == e.process.threads[peer].port);
    VERIFY(rotate(e) == base + 8 && e.current == 0);
    e.startBatch();
    VERIFY(uc_emu_start(e.uc, base + 8, base + sizeof code, 0, 0) == UC_ERR_OK);
    e.finishBatch();
    VERIFY(e.reg(UC_ARM64_REG_X0) == 3 && e.remainingInstructions == 124);
    for (unsigned i = 0; i < 128; ++i) {
        size_t next = i & 1 ? 0 : peer;
        VERIFY(rotate(e) == base + (next ? 64 : sizeof code));
        VERIFY(e.current == next && e.ready.size() == 1 && e.ready.front() != next);
    }
}

static void check_wait(bool held) {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    auto& p = e.process;
    auto& ports = p.ports;
    auto sem = ports.copySendRight(ports.newName());
    ports.semaphores.emplace(sem, std::make_shared<Ports::Semaphore>(0, false));
    e.set(UC_ARM64_REG_X0, 123);
    e.set(UC_ARM64_REG_X1, UINT64_C(0xabcdef0112345678));
    e.set(UC_ARM64_REG_NZCV, 0xf0000000);
    e.set(UC_ARM64_REG_PC, base + 8);
    ports.kernel.ranges.push_back({base, 16, 12, 0});
    VERIFY(ports.trap(p, idroid::gen::M_semaphore_wait_trap, {sem}) == 0);
    VERIFY(ports.blocking && ports.semaphoreWaiters.size() == 1);
    e.action = Engine::Switch::wait;
    VERIFY(e.schedule() == base + 64 && e.current == peer && e.ready.empty());
    ++ports.kernel.synchronization;
    p.threads[0].suspendCount = held;
    VERIFY(ports.trap(p, idroid::gen::M_semaphore_signal_trap, {sem}) == 0);
    auto pc = rotate(e);
    VERIFY(ports.semaphoreWaiters.empty());
    if (held) {
        VERIFY(pc == base + 64 && e.current == peer);
        ArmThreadState64 state{};
        VERIFY(e.threadState(0, state) && state.x[0] == 0 && state.cpsr == 0xd0000000);
        VERIFY(rotate(e) == pc && e.ready.size() == 1 && e.contexts[0].resumed);
        p.threads[0].suspendCount = 0;
        pc = rotate(e);
    }
    VERIFY(pc == base + 12 && e.current == 0 && !e.contexts[0].resumed);
    VERIFY(e.reg(UC_ARM64_REG_X0) == 0 && e.reg(UC_ARM64_REG_X1) == UINT64_C(0xabcdef0112345678));
    VERIFY(e.reg(UC_ARM64_REG_NZCV) == 0xd0000000);
    // A completed BSD wait can define both return registers and the carry flag.
    e.set(UC_ARM64_REG_PC, pc);
    e.action = Engine::Switch::wait;
    VERIFY(e.schedule() == base + 64);
    p.locks.completed.push_back({0, Result{35, true, UINT32_MAX}});
    VERIFY(rotate(e) == pc && e.current == 0);
    VERIFY(e.reg(UC_ARM64_REG_X0) == 35 && e.reg(UC_ARM64_REG_X1) == UINT32_MAX);
    VERIFY(e.reg(UC_ARM64_REG_NZCV) == 0xf0000000);
    e.set(UC_ARM64_REG_X0, 77);
    rotate(e);
    VERIFY(rotate(e) == pc && e.reg(UC_ARM64_REG_X0) == 77);
}

// Switch out a real exclusive owner, then perform an ABA write through
// another view. The register value alone cannot distinguish this case.
static void check_monitor(bool switched) {
    std::vector<uint8_t> backing(kPage);
    auto cpu = pair_cpu();
    auto& e = *cpu;
    constexpr uint64_t data = base + kPage, alias = data + kPage;
    const uint32_t code[] = {0xc85ffc60, 0xc801fc60}; // LDAXR, STLXR
    VERIFY(uc_mem_map(e.uc, base, kPage, UC_PROT_ALL) == UC_ERR_OK);
    VERIFY(uc_mem_write(e.uc, base, code, sizeof code) == UC_ERR_OK);
    e.mapShared(data, kPage, UC_PROT_READ | UC_PROT_WRITE, backing.data());
    e.mapShared(alias, kPage, UC_PROT_READ | UC_PROT_WRITE, backing.data());
    e.set(UC_ARM64_REG_X3, data);
    VERIFY(uc_emu_start(e.uc, base, base + 4, 0, 0) == UC_ERR_OK);
    e.set(UC_ARM64_REG_X0, 7);
    if (switched) {
        VERIFY(rotate(e) == base + 64 && e.current == peer);
        for (uint64_t value : {1, 0})
            VERIFY(uc_mem_write(e.uc, alias, &value, sizeof(value)) == UC_ERR_OK);
    } else {
        e.process.threads[peer].suspendCount = 1;
    }
    VERIFY(rotate(e) == base + 4 && e.current == 0);
    VERIFY(uc_emu_start(e.uc, base + 4, base + 8, 0, 0) == UC_ERR_OK);
    VERIFY(e.reg(UC_ARM64_REG_X1) == unsigned(switched));
    uint64_t observed = 0;
    VERIFY(uc_mem_read(e.uc, alias, &observed, sizeof(observed)) == UC_ERR_OK);
    VERIFY(observed == (switched ? 0u : 7u));
}

static void check_inline_timeout(bool bsd) {
    auto cpu = std::make_unique<Engine>();
    auto& e = *cpu;
    auto& p = e.process;
    auto& ports = p.ports;
    auto sem = ports.copySendRight(ports.newName());
    ports.semaphores.emplace(sem, std::make_shared<Ports::Semaphore>(0, false));
    e.set(UC_ARM64_REG_PC, base);
    e.set(UC_ARM64_REG_X1, 42);
    e.set(UC_ARM64_REG_NZCV, 0x80000000);
    p.threads[0].bsdSemaphore = bsd;
    VERIFY(ports.trap(p, idroid::gen::M_semaphore_timedwait_trap, {sem, 1, 0}) == 0);
    VERIFY(ports.semaphoreWaiters.size() == 1);
    // Force expiration before pollWaits, independent of host scheduling.
    ports.semaphoreWaiters.front().deadline = std::chrono::steady_clock::time_point::min();
    e.action = Engine::Switch::wait;
    VERIFY(e.schedule() == base && e.current == 0 && e.ready.empty());
    VERIFY(ports.semaphoreWaiters.empty() && !p.threads[0].bsdSemaphore);
    uint64_t expected = bsd ? uint64_t(idroid::darwin::ETIMEDOUT_) : uint64_t(Ports::timedOut);
    VERIFY(e.reg(UC_ARM64_REG_X0) == expected);
    VERIFY(e.reg(UC_ARM64_REG_X1) == 42);
    VERIFY(e.reg(UC_ARM64_REG_NZCV) == (bsd ? 0xa0000000 : 0x80000000));
    VERIFY(!e.contexts[0].resumed && !e.contexts[0].cpu);
}

enum class Preview { finish, prefix, load, store, changed, revoked, pending, lowBudget, clock, edited, registers, shared, off };

static void check_preview(Preview test, bool system = false) {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    constexpr uint64_t data = kGuestLo + 8 * kPage;
    constexpr unsigned rx = UC_PROT_READ | UC_PROT_EXEC, rw = UC_PROT_READ | UC_PROT_WRITE;
    uint32_t code[] = {0x91000400, 0x91000400, 0xca010004, 0xf1000442, 0x54ffff81};
    bool load = test == Preview::load || test == Preview::changed;
    bool store = test == Preview::store || test == Preview::revoked || test == Preview::shared;
    if (load) code[0] = 0xf9400060;
    if (store) code[0] = 0xf9000060;
    VERIFY(uc_mem_map(e.uc, base, kPage, rx) == UC_ERR_OK);
    VERIFY(uc_mem_write(e.uc, base, code, sizeof code) == UC_ERR_OK);
    VERIFY(uc_mem_map(e.uc, data, kPage, rw) == UC_ERR_OK);
    uint64_t word = 18;
    VERIFY(uc_mem_write(e.uc, data, &word, 8) == UC_ERR_OK);
    e.process.pages.emplace(base, Process::Page{rx, rx, false});
    e.process.pages.emplace(data, Process::Page{rw, rw, false});
    e.set(UC_ARM64_REG_X2, test == Preview::prefix ? 300 : 128);
    e.set(UC_ARM64_REG_X3, data);
    if (system) {
        e.parallel.limit = 8;
        configure_idroid(e, true);
        VERIFY(e.capacity.available() == 3);
    } else e.allowAhead = test != Preview::off;
    e.remainingInstructions = test == Preview::lowBudget ? 639 : 10000;
    e.blocksUntilClockCheck = 256;
    VERIFY(rotate(e) == base + 64);
    if (test == Preview::off) {
        VERIFY(!e.ahead.worker.joinable());
    } else {
        std::unique_lock guard(e.ahead.lock);
        VERIFY(e.ahead.changed.wait_for(guard, std::chrono::seconds(10), [&] {
            return e.ahead.state != A64Ahead::State::queued;
        }));
        VERIFY(e.ahead.state == A64Ahead::State::ready);
    }
    if (test == Preview::changed) {
        word = 99;
        VERIFY(uc_mem_write(e.uc, data, &word, 8) == UC_ERR_OK);
    }
    if (test == Preview::revoked) e.process.pages.at(data).prot = UC_PROT_READ;
    if (test == Preview::pending) e.contexts[0].resumed = Result{42};
    if (test == Preview::clock) e.blocksUntilClockCheck = 127;
    if (test == Preview::shared) e.process.pages.at(data).sharedAnonymous = true;
    if (test == Preview::edited) {
        code[0] = 0x91000800;
        VERIFY(uc_mem_write(e.uc, base, code, sizeof code) == UC_ERR_OK);
    }
    if (test == Preview::registers) {
        uint64_t replacement = 15;
        VERIFY(uc_context_reg_write(e.contexts[0].cpu.get(), UC_ARM64_REG_X1, &replacement) == UC_ERR_OK);
    }
    auto pc = rotate(e);
    uint64_t actual = 0;
    VERIFY(uc_mem_read(e.uc, data, &actual, 8) == UC_ERR_OK);
    VERIFY(actual == (test == Preview::store ? 127 : word));
    if (test >= Preview::changed) {
        VERIFY(pc == base && e.blocksUntilClockCheck == (test == Preview::clock ? 127 : 256));
        VERIFY(!e.accepted && !e.previewInstructions);
        VERIFY(e.reg(UC_ARM64_REG_X0) == (test == Preview::pending ? 42 : 0));
        return;
    }
    VERIFY(pc == base + (test == Preview::prefix ? 0 : sizeof code));
    VERIFY(e.reg(UC_ARM64_REG_X2) == (test == Preview::prefix ? 172 : 0));
    VERIFY(e.reg(UC_ARM64_REG_X0) == (store ? 128 : load ? 19 : 256));
    VERIFY(e.blocksUntilClockCheck == 128 && e.remainingInstructions == 9360);
    VERIFY(e.quantumLeft == 65536 - 640);
    VERIFY(e.previews == 1 && e.accepted == 1 && e.previewInstructions == 640);
    if (system) {
        e.lastPreview = GetTickCount64() - 1001;
        VERIFY(e.workersAvailable() && !e.ahead.worker.joinable() && e.ahead.idle());
    }
    VERIFY(e.reg(UC_ARM64_REG_NZCV) == (test == Preview::prefix ? 0x20000000 : 0x60000000));
}

enum class Wave { independent, conflict, fault, held, external, atomic, pending, exhausted };

static void check_parallel(Wave test, bool system = false, unsigned occupied = 0) {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    constexpr uint64_t data = kGuestLo + 8 * kPage;
    constexpr unsigned rx = UC_PROT_READ | UC_PROT_EXEC, rw = UC_PROT_READ | UC_PROT_WRITE;
    // LDR X0,[X3]; ADD X0,X0,#1; STR X0,[X3]; B next; SVC
    uint32_t code[] = {0xf9400060, 0x91000400, 0xf9000060, 0x14000001, 0xd4001001};
    if (test == Wave::atomic) code[0] = 0xc85ffc60;
    VERIFY(uc_mem_map(e.uc, base, kPage, rx) == UC_ERR_OK);
    VERIFY(uc_mem_write(e.uc, base, code, sizeof code) == UC_ERR_OK);
    VERIFY(uc_mem_map(e.uc, data, kPage, rw) == UC_ERR_OK);
    e.process.pages.emplace(base, Process::Page{rx, rx, false});
    auto& page = e.process.pages.emplace(data, Process::Page{rw, rw, false}).first->second;
    page.sharedAnonymous = true;
    if (test == Wave::external) page.view = std::make_shared<int>(1);
    e.parallel.limit = 4;
    if (system) configure_idroid(e, false);
    else e.allowParallel = true;
    e.remainingInstructions = 10000;
    e.blocksUntilClockCheck = test == Wave::exhausted ? 1 : 256;
    e.deadline = std::chrono::steady_clock::time_point::max();
    for (unsigned i = 1; i < 4; ++i) {
        size_t id = peer + i - 1;
        e.set(UC_ARM64_REG_PC, base);
        e.set(UC_ARM64_REG_X3, test == Wave::conflict ? data : data + 64 * i);
        if (i > 1) {
            e.process.threads[id].port = e.process.ports.createThreadPort();
            e.ready.push_back(id);
        }
        e.contexts[id].save(e.uc);
    }
    e.set(UC_ARM64_REG_X3, test == Wave::fault ? data + kPage : data);
    if (test == Wave::held) e.process.threads[peer + 1].suspendCount = 1;
    if (test == Wave::pending) e.contexts[peer + 1].resumed = Result{53};
    bool skip = test == Wave::held || test == Wave::pending;
    bool success = test == Wave::independent || test == Wave::conflict || skip;
    unsigned count = skip ? 3 : 4;
    std::latch acquired(1), release(1);
    std::thread competitor;
    if (occupied) {
        VERIFY(system && test == Wave::conflict && occupied <= 3);
        count -= occupied;
        success = count > 1;
        competitor = std::thread([&] {
            A64Capacity::Lease lease(e.capacity.request(), occupied);
            VERIFY(lease.size() == occupied);
            acquired.count_down();
            release.wait();
        });
        acquired.wait();
    }
    auto pc = rotate(e);
    if (occupied) {
        release.count_down();
        competitor.join();
        VERIFY(!e.parallelBackoff && !e.parallel.rejected);
    }
    VERIFY(e.current == peer);
    VERIFY(pc == base + (success ? 16 : 0));
    VERIFY(e.parallel.completed == unsigned(success));
    VERIFY(e.remainingInstructions == 10000 - (success ? 4 * count : 0));
    for (unsigned i = 0; i < 4; ++i) {
        uint64_t observed = 0;
        VERIFY(uc_mem_read(e.uc, data + i * 64, &observed, 8) == UC_ERR_OK);
        uint64_t expected = test == Wave::conflict ? (i || !success ? 0 : count) : success && !(skip && i == 2);
        VERIFY(observed == expected);
    }
    if (!success) {
        VERIFY(e.reg(UC_ARM64_REG_X0) == 0 && !e.contexts[0].parallelDebt);
        if (test == Wave::fault) {
            VERIFY(e.parallelBackoff == 8);
            for (unsigned i = 0; i < 12; ++i) e.rejectParallel();
            VERIFY(e.parallelBackoff == 4096);
            uint64_t retry = pc;
            VERIFY(!e.runParallel(retry) && retry == pc && e.parallelBackoff == 4095);
        }
        return;
    }
    VERIFY(e.parallel.size() == count && e.parallel.writes == count);
    VERIFY(e.blocksUntilClockCheck == 256 - count && e.quantumLeft == 65536 - 4);
    if (occupied) {
        VERIFY(!e.contexts[0].parallelDebt && e.contexts[peer + 1].parallelDebt == 4);
        e.lastBatch = GetTickCount64() - 1001;
        VERIFY(e.workersAvailable() && !e.parallel.size());
        return;
    }
    VERIFY(e.contexts[0].parallelDebt == 4);
    if (skip) VERIFY(!e.contexts[peer + 1].parallelDebt);
    if (test == Wave::independent) {
        VERIFY(rotate(e) == base + 16 && e.current == peer + 1);
        VERIFY(e.quantumLeft == 65536 - 4 && !e.contexts[peer + 1].parallelDebt);
        VERIFY(e.reg(UC_ARM64_REG_X0) == 1);
    }
    for (int i = 0; i < 16; ++i) e.parallel.trim(2);
    VERIFY(e.parallel.size() == 2);
    for (int i = 0; i < 16; ++i) e.parallel.trim(0);
    VERIFY(e.parallel.size() == 0);
}

// Hold the first, disjoint STR blocks inside their actual stripe locks.
// Reaching the rendezvous proves overlap without using wall-clock speedups.
struct Rendezvous {
    std::mutex lock;
    std::condition_variable cv;
    unsigned arrived{};
    std::array<A64Parallel::Lane*, 4> lanes{};
    static void enter(uc_engine* cpu, uint64_t, uint32_t, void* opaque) {
        auto& r = *static_cast<Rendezvous*>(opaque);
        std::unique_lock guard(r.lock);
        auto it = std::find_if(r.lanes.begin(), r.lanes.end(), [cpu](auto* l) { return l->cpu == cpu; });
        VERIFY(it != r.lanes.end() && (*it)->stripe && !(*it)->exclusive);
        ++r.arrived;
        r.cv.notify_all();
        VERIFY(r.cv.wait_for(guard, std::chrono::seconds(10), [&] { return r.arrived == 4; }));
    }
};

static void check_pool() {
    constexpr uint64_t data = kGuestLo + 8 * kPage;
    A64Parallel pool;
    pool.limit = 4;
    A64Parallel::Batch batch;
    batch.blockLimit = 8;
    batch.instructionLimit = 100;
    for (unsigned i = 0; i < 3; ++i) {
        auto page = std::make_unique<A64Parallel::Page>();
        page->base = i ? data + (i - 1) * kPage : base;
        page->rights = UC_PROT_READ | (i ? UC_PROT_WRITE : UC_PROT_EXEC);
        batch.pages.push_back(std::move(page));
    }
    auto setCode = [&](uint32_t first) {
        uint32_t code[] = {first, 0x14000001, 0xd4001001};
        std::memcpy(batch.pages[0]->bytes.data(), code, sizeof code);
    };
    auto owner = pair_cpu();
    Engine::Context saved[4];
    std::vector<A64Parallel::Task> tasks;
    for (unsigned i = 0; i < 4; ++i) {
        owner->set(UC_ARM64_REG_X0, 100 + i);
        owner->set(UC_ARM64_REG_X1, 200 + i);
        owner->set(UC_ARM64_REG_X3, data + 64 * i);
        saved[i].save(owner->uc);
        tasks.push_back({i, base, saved[i].cpu.get()});
    }
    setCode(0x91000400); // ADD, warm two workers, then grow
    VERIFY(pool.run(batch, std::span(tasks).first(2)) && pool.size() == 2);
    VERIFY(pool.run(batch, tasks) && pool.size() == 4);
    Rendezvous sync;
    for (unsigned i = 0; i < 4; ++i) sync.lanes[i] = pool.lanes[i].get();
    uc_hook hooks[4];
    for (unsigned i = 0; i < 4; ++i)
        VERIFY(!uc_hook_add(pool.lanes[i]->cpu, hooks + i, UC_HOOK_BLOCK,
            reinterpret_cast<void*>(Rendezvous::enter), &sync, base, base));
    setCode(0xf9000060); // STR X0,[X3] after replacing the cached ADD
    VERIFY(pool.run(batch, tasks) && sync.arrived == 4);
    for (unsigned i = 0; i < 4; ++i) {
        VERIFY(!uc_hook_del(pool.lanes[i]->cpu, hooks[i]));
        uint64_t value;
        std::memcpy(&value, batch.pages[1]->bytes.data() + i * 64, 8);
        VERIFY(value == 100 + i);
    }
    // STP X0,X1,[X3] straddling two guest pages.
    uint64_t end = data + kPage - 8;
    VERIFY(!uc_context_reg_write(tasks[0].context, UC_ARM64_REG_X3, &end));
    setCode(0xa9000460);
    VERIFY(pool.run(batch, tasks));
    uint64_t lo, hi;
    std::memcpy(&lo, batch.pages[1]->bytes.data() + kPage - 8, 8);
    std::memcpy(&hi, batch.pages[2]->bytes.data(), 8);
    VERIFY(lo == 100 && hi == 200);
    // Verify a private NEON operation survives complete context transport.
    setCode(0x4f00e420); // MOVI V0.16B,#1
    VERIFY(pool.run(batch, tasks));
    for (auto& lane : pool.lanes) {
        uint64_t q[2]{};
        VERIFY(!uc_reg_read(lane->cpu, UC_ARM64_REG_Q0, q));
        VERIFY(q[0] == UINT64_C(0x0101010101010101) && q[0] == q[1]);
    }
    setCode(0x14000000); // B . must yield on its block budget
    VERIFY(pool.run(batch, tasks));
    for (auto& lane : pool.lanes) VERIFY(lane->blocks == 8 && lane->instructions == 8);
    for (unsigned i = 0; i < 16; ++i) VERIFY(pool.run(batch, std::span(tasks).first(2)));
    VERIFY(pool.size() == 2);
    VERIFY(pool.run(batch, tasks) && pool.size() == 4);
    pool.park();
    VERIFY(!pool.size());
    pool.limit = 1;
    VERIFY(!pool.run(batch, tasks) && !pool.size());
}

// Exercise the full pool even when the test process has only two CPUs
// available. Each guest has a different trip count and shares one counter.
static void check_full_width() {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    constexpr uint64_t data = kGuestLo + 16 * kPage;
    constexpr unsigned rx = UC_PROT_READ | UC_PROT_EXEC, rw = UC_PROT_READ | UC_PROT_WRITE;
    constexpr unsigned width = A64Parallel::maxCpus;
    const uint32_t code[] = {
        0xf9400060, 0x91000400, 0xf9000060, // LDR, ADD, STR
        0x4f00e420, 0xf1000442, 0x54ffff61, // MOVI V0.16B,#1; SUBS X2; B.NE
        0xd4001001 // stop before SVC
    };
    VERIFY(!uc_mem_map(e.uc, base, kPage, rx));
    VERIFY(!uc_mem_write(e.uc, base, code, sizeof code));
    VERIFY(!uc_mem_map(e.uc, data, kPage, rw));
    e.process.pages.emplace(base, Process::Page{rx, rx, false});
    e.process.pages.emplace(data, Process::Page{rw, rw, false}).first->second.sharedAnonymous = true;
    e.allowParallel = true;
    e.parallel.limit = width;
    e.deadline = std::chrono::steady_clock::time_point::max();
    e.set(UC_ARM64_REG_X3, data);
    for (unsigned round = 0; round < 4; ++round) {
        e.blocksUntilClockCheck = 256;
        e.remainingInstructions = 10000;
        e.ready.clear();
        uint64_t total = 0;
        VERIFY(!uc_mem_write(e.uc, data, &total, sizeof(total)));
        for (unsigned i = 0; i < width; ++i) {
            size_t id = i ? peer + i - 1 : 0;
            auto trips = 8 + i + round;
            total += trips;
            if (id == e.current) continue;
            e.set(UC_ARM64_REG_X2, trips);
            e.set(UC_ARM64_REG_PC, base);
            e.contexts[id].parallelDebt = 0;
            e.contexts[id].save(e.uc);
            e.ready.push_back(id);
        }
        e.set(UC_ARM64_REG_X2, 8 + (e.current ? e.current - peer + 1 : 0) + round);
        e.set(UC_ARM64_REG_PC, base);
        VERIFY(rotate(e) == base + 24 && e.parallel.size() == width);
        VERIFY(e.parallel.completed == round + 1);
        VERIFY(e.blocksUntilClockCheck == 256 - total && e.remainingInstructions == 10000 - total * 6);
        uint64_t observed{};
        VERIFY(!uc_mem_read(e.uc, data, &observed, sizeof(observed)) && observed == total);
        for (auto id : e.ready) {
            ArmThreadState64 state{};
            VERIFY(e.threadState(id, state) && state.pc == base + 24 && !state.x[2]);
            uint64_t q[2]{};
            VERIFY(!uc_context_reg_read(e.contexts[id].cpu.get(), UC_ARM64_REG_Q0, q));
            VERIFY(q[0] == UINT64_C(0x0101010101010101) && q[0] == q[1]);
        }
    }
}

static void check_admission() {
    using namespace system_process;
    namespace fs = std::filesystem;
    auto data = fs::canonical(fs::temp_directory_path()) / BootSession::create().uuid.data();
    VERIFY(fs::create_directory(data));
    VERIFY(fs::create_directory(data / "iUWP"));
    auto file = data / "iUWP" / "ios-service-profile";
    VERIFY(!idroidVolume(data));
    std::ofstream(file) << "idroid\n";
    VERIFY(idroidVolume(data));
    std::ofstream(file) << "idroid-extra";
    VERIFY(!idroidVolume(data));
    std::ofstream(file) << std::string(27, ' ') << "idroid";
    VERIFY(!idroidVolume(data));
    VERIFY(fs::remove(file) && fs::remove(file.parent_path()) && fs::remove(data));
    auto cpu = pair_cpu();
    auto& e = *cpu;
    e.parallel.limit = 8;
    auto paths = display_paths(true);
    e.process.children = std::make_shared<Table>();
    e.process.idleWorkingSet.role = BootRole::display;
    e.configureWorkers(paths, false, nullptr);
    VERIFY(!e.allowParallel && !e.allowAhead);
    e.process.children->markIdroidProfile();
    e.process.idleWorkingSet.role = BootRole::ordinary;
    e.configureWorkers(paths, false, nullptr);
    e.process.idleWorkingSet.role = BootRole::launchd;
    e.configureWorkers(paths, false, nullptr);
    e.process.idleWorkingSet.role = BootRole::display;
    e.configureWorkers(paths, true, nullptr);
    paths.signing.serviceProxy = true;
    e.configureWorkers(paths, false, nullptr);
    VERIFY(!e.allowParallel && !e.allowAhead);
    paths.signing.serviceProxy = false;
    paths.signing.identifier = "com.apple.backboardd";
    VERIFY(e.process.bootRole() == BootRole::ordinary);
    e.configureWorkers(paths, false, nullptr);
    VERIFY(!e.allowAhead && e.allowParallel && e.capacity.available() == 1);
    cpu = pair_cpu();
    cpu->process.children = std::make_shared<Table>();
    cpu->process.children->markIdroidProfile();
    cpu->process.idleWorkingSet.role = BootRole::display;
    cpu->parallel.limit = 1;
    cpu->configureWorkers(display_paths(false), false, nullptr);
    VERIFY(!cpu->allowAhead && !cpu->allowParallel);
    cpu->parallel.limit = 8;
    cpu->configureWorkers(display_paths(false), false, "0");
    VERIFY(!cpu->allowAhead && cpu->allowParallel && cpu->capacity.available() == 7);
}

static void check_pressure() {
    auto cpu = pair_cpu();
    auto& e = *cpu;
    e.parallel.limit = 4;
    configure_idroid(e, false);
    auto& pool = e.capacity;
    pool.observe(50, 100);
    pool.observe(52, 200);
    VERIFY(pool.available() == 3);
    pool.observe(72, 300); // A moderate sample cancels a transient spike.
    pool.observe(74, 400);
    VERIFY(pool.available() == 3);
    pool.observe(76, 500);
    VERIFY(pool.available() == 1);
    pool.observe(78, 600);
    pool.observe(80, 700);
    VERIFY(!e.workersAvailable());
    for (unsigned i = 1; i <= 16; ++i) {
        pool.observe(80 + i * 50, 700 + i * 100);
        VERIFY(pool.available() == std::min(3u, i / 4));
    }
    VERIFY(e.workersAvailable());
}

static int contested_child(const char* uuid) {
    system_process::BootSession session{};
    VERIFY(std::strlen(uuid) == session.uuid.size() - 1);
    std::memcpy(session.uuid.data(), uuid, session.uuid.size());
    A64Capacity pool;
    pool.open(session, 4);
    A64Capacity::Lease remaining(pool.request(), 3);
    VERIFY(remaining.size() == 1);
    ExitProcess(0); // Abandon the last slot without running C++ destructors.
}

static void check_contention() {
    const auto session = system_process::BootSession::create();
    A64Capacity pool;
    pool.open(session, 4);
    {
        A64Capacity::Lease held(pool.request(), 2);
        VERIFY(held.size() == 2);
        wchar_t path[32768];
        auto length = GetModuleFileNameW(nullptr, path, std::size(path));
        VERIFY(length && length < std::size(path));
        std::wstring line = L"\"" + std::wstring(path) + L"\" --contested ";
        line.append(session.uuid.begin(), session.uuid.end() - 1);
        STARTUPINFOW startup{};
        startup.cb = sizeof startup;
        PROCESS_INFORMATION child{};
        VERIFY(CreateProcessW(path, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                              nullptr, nullptr, &startup, &child));
        DWORD code;
        VERIFY(WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0);
        VERIFY(GetExitCodeProcess(child.hProcess, &code) && code == 0);
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        std::thread recover([&] {
            A64Capacity::Lease recovered(pool.request(), 3);
            VERIFY(recovered.size() == 1);
        });
        recover.join();
    }
    A64Ahead preview;
    {
        A64Capacity::Lease held(pool.request(), 3);
        VERIFY(held.size() == 3);
        preview.submit({}, pool.request());
        std::unique_lock guard(preview.lock);
        VERIFY(preview.changed.wait_for(guard, std::chrono::seconds(10), [&] {
            return preview.state != A64Ahead::State::queued;
        }));
        VERIFY(preview.state == A64Ahead::State::idle);
    }
    preview.park();
    VERIFY(!preview.worker.joinable());
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--contested") return contested_child(argv[2]);
    check_admission();
    check_pressure();
    check_contention();
    check_preview(Preview::finish, true);
    check_parallel(Wave::conflict, true, 2);
    check_parallel(Wave::conflict, true, 3);
    for (unsigned i = 0; i <= unsigned(Wave::exhausted); ++i) check_parallel(Wave(i), true);
    std::puts("iDroid display admission, lookahead, parallel RAM, process permits and pressure passed");
    check_full_width();
    check_pool();
    for (unsigned i = 0; i <= unsigned(Wave::exhausted); ++i) check_parallel(Wave(i));
    for (unsigned i = 0; i <= unsigned(Preview::off); ++i) check_preview(Preview(i));
    check_preemption();
    check_wait(false);
    check_wait(true);
    check_monitor(false);
    check_monitor(true);
    check_inline_timeout(false);
    check_inline_timeout(true);
    std::puts("iOS parallel RAM, worker scaling, budget, Mach wakeup and syscall restore passed");
}

// SPDX-License-Identifier: GPL-3.0-only
// Test-only translation unit. Exercise the real private scheduler without
// changing the runtime ABI or launching a guest process.
#include "engines/ios/unicorn.cpp"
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

int main() {
    check_preemption();
    check_wait(false);
    check_wait(true);
    check_monitor(false);
    check_monitor(true);
    check_inline_timeout(false);
    check_inline_timeout(true);
    std::puts("iOS ready queue, instruction preemption, Mach wakeup and syscall restore passed");
}

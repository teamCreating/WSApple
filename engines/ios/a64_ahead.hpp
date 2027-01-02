// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "a64_capacity.hpp"
#include <condition_variable>
#include <mutex>
#include <thread>

namespace iuwp {

// Speculate only on a parked thread's value snapshot. No Process, live CPU,
// guest mapping or host pointer is reachable from the executor thread.
class A64Ahead {
public:
    static constexpr unsigned capacity = 32, maxBlocks = 128;
    static constexpr uint64_t site = 0x10000;
    static int reg(unsigned i) {
        return i < 29 ? UC_ARM64_REG_X0 + int(i) :
            i == 29 ? UC_ARM64_REG_FP : UC_ARM64_REG_LR;
    }
    struct Input {
        size_t thread{};
        uint64_t pc{}, synchronization{};
        std::array<uint32_t, capacity> code{};
        std::array<uint64_t, 31> x{};
        uint32_t flags{};
        uint64_t address{}, value{};
        unsigned words{}, blocks{}, width{};
        bool store{};
        bool operator==(const Input&) const = default;

        // Exactly one TB per trip. The last two instructions must decrement
        // an invariant counter and branch back to the first instruction.
        bool decode(unsigned available) {
            unsigned base = 31;
            uint32_t written = 0;
            for (unsigned i = 0; i < available; ++i) {
                uint32_t op = code[i];
                unsigned rd = op & 31, rn = (op >> 5) & 31;
                if (i && i + 1 < available && (op & 0x7ffffc00) == 0x71000400 &&
                    rd == rn && rd != 31 && !(written & (1u << rd)) && rd != base &&
                    code[i + 1] == (0x54000001u | ((-(i + 1) & 0x7ffffu) << 5))) {
                    uint64_t trips = op >> 31 ? x[rd] : uint32_t(x[rd]);
                    words = i + 2;
                    blocks = unsigned(std::min<uint64_t>(trips, maxBlocks));
                    return blocks && words * blocks >= 512;
                }
                if (!i && (op & 0xbf800000) == 0xb9000000 && rn != 31) {
                    // A single, naturally aligned scalar at a fixed address.
                    base = rn;
                    store = !(op & (1u << 22));
                    width = (op >> 30 & 1) ? 8 : 4;
                    address = x[base] + ((op >> 10) & 4095) * width;
                    if (address < x[base] || address % width || (address & ~4095ull) == site)
                        return false;
                    if (store) continue;
                } else {
                    bool immediate = (op & 0x1f800000) == 0x11000000 && rn != 31;
                    bool shifted = (op & 0x1f200000) == 0x0b000000 && (op >> 22 & 3) != 3;
                    bool logical = (op & 0x1f000000) == 0x0a000000;
                    if (!immediate && !((shifted || logical) && ((op >> 31) || !(op & (1u << 15)))))
                        return false;
                }
                if (rd == 31 || rd == base) return false;
                written |= 1u << rd;
            }
            return false;
        }
    };

    struct Output {
        std::array<uint64_t, 31> x{};
        uint64_t pc{}, value{};
        uint32_t flags{};
    };

private:
    struct Executor {
        uc_engine* uc{};
        uint32_t* budget{};
        uint64_t page{};
        std::array<uint32_t, capacity> code{};
        unsigned words{};

        ~Executor() { if (uc) uc_close(uc); }
        static void stop(uc_engine* cpu, uint64_t, uint32_t, void*) { uc_emu_stop(cpu); }
        bool init() {
            if (uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc) ||
                uc_ctl_set_tcg_buffer_size(uc, 4u << 20) ||
                uc_mem_map(uc, site, 4096, UC_PROT_ALL)) return false;
            budget = iuwp_attach_budget(uc, 0, 0, 0, true);
            iuwp_bind_poll(uc, stop, nullptr);
            return true;
        }
        bool run(const Input& in, Output& out) {
            if (!uc && !init()) return false;
            const auto end = site + 4 * in.words;
            if (words != in.words || !std::equal(code.begin(), code.begin() + words, in.code.begin())) {
                if (uc_mem_write(uc, site, in.code.data(), in.words * 4) ||
                    uc_ctl_remove_cache(uc, site, site + 4 * std::max(words, in.words) + 4)) return false;
                code = in.code;
                words = in.words;
            }
            if (in.width) {
                const auto target = in.address & ~4095ull;
                if (target != page) {
                    if (page && uc_mem_unmap(uc, page, 4096)) return false;
                    if (uc_mem_map(uc, target, 4096, UC_PROT_READ | UC_PROT_WRITE)) return false;
                    page = target;
                }
                if (uc_mem_write(uc, in.address, &in.value, in.width)) return false;
            }
            for (unsigned i = 0; i < 31; ++i)
                if (uc_reg_write(uc, reg(i), &in.x[i])) return false;
            if (uc_reg_write(uc, UC_ARM64_REG_NZCV, &in.flags)) return false;
            const uint32_t seed = (0x7fff - in.blocks) << 16;
            *budget = seed;
            if (uc_emu_start(uc, site, end, 0, 0)) return false;
            uint64_t pc = 0;
            if (uc_reg_read(uc, UC_ARM64_REG_PC, &pc) || (pc != site && pc != end)) return false;
            // The overflow callback stops before the pending block.
            unsigned charged = (*budget - seed) >> 16;
            if (charged != in.blocks + (pc == site)) return false;
            out.pc = in.pc + (pc - site);
            for (unsigned i = 0; i < 31; ++i)
                if (uc_reg_read(uc, reg(i), &out.x[i])) return false;
            if (uc_reg_read(uc, UC_ARM64_REG_NZCV, &out.flags)) return false;
            return !in.store || !uc_mem_read(uc, in.address, &out.value, in.width);
        }
    };

    enum class State { idle, queued, ready, failed, quit };
    std::mutex lock;
    std::condition_variable changed;
    State state = State::idle;
    A64Capacity::Request request{};
    Input input{};
    Output output{};
    std::thread worker;

    void work() {
        Executor executor;
        std::unique_lock guard(lock);
        for (;;) {
            changed.wait(guard, [&] { return state == State::queued || state == State::quit; });
            if (state == State::quit) return;
            guard.unlock();
            bool granted, ok;
            {
                // A Windows mutex must be released by the acquiring thread.
                A64Capacity::Lease lease(request, 1);
                granted = !request.pool || lease.size();
                ok = !granted || executor.run(input, output);
            }
            guard.lock();
            if (state == State::quit) return;
            state = !granted ? State::idle : ok ? State::ready : State::failed;
            changed.notify_all();
            if (!ok) return;
        }
    }

public:
    ~A64Ahead() { park(); }
    void park() {
        if (!worker.joinable()) return;
        {
            std::lock_guard guard(lock);
            state = State::quit;
        }
        changed.notify_all();
        worker.join();
        state = State::idle;
    }

    bool idle() {
        std::lock_guard guard(lock);
        return state == State::idle;
    }

    void submit(const Input& in, A64Capacity::Request permits = {}) {
        std::lock_guard guard(lock);
        if (state != State::idle) return;
        if (!worker.joinable()) {
            try { worker = std::thread([this] { work(); }); }
            catch (const std::system_error&) { state = State::failed; return; }
        }
        request = permits;
        input = in;
        state = State::queued;
        changed.notify_one();
    }

    // Never wait for a late preview on the live scheduling path.
    bool take(size_t id, Input& in, Output& out) {
        std::lock_guard guard(lock);
        if (state != State::ready) return false;
        state = State::idle;
        if (input.thread != id) return false;
        in = input;
        out = output;
        return true;
    }
};
} // namespace iuwp

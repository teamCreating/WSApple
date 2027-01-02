// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <shared_mutex>
#include <bit>
#include <charconv>

namespace iuwp {

// A batch has a fixed address space. All CPUs see the same writable bytes.
// Only the scheduler owner touches Process or publishes a completed batch.
class A64Parallel {
public:
    static constexpr unsigned maxCpus = A64Capacity::maxCpus, stripeSize = 64;
    static unsigned capacity() {
        DWORD_PTR mask = 0, system = 0;
        unsigned limit = GetProcessAffinityMask(GetCurrentProcess(), &mask, &system)
            ? unsigned(std::popcount(mask)) : std::thread::hardware_concurrency();
        if (auto value = std::getenv("IUWP_CPU_EXECUTORS")) {
            unsigned n;
            auto end = value + std::strlen(value);
            auto result = std::from_chars(value, end, n);
            if (result.ec == std::errc{} && result.ptr == end && n) limit = std::min(n, limit);
        }
        return std::clamp(limit, 1u, maxCpus);
    }
    struct Task {
        size_t id;
        uint64_t pc;
        uc_context* context;
    };
    struct Page {
        uint64_t base;
        unsigned rights;
        alignas(64) std::array<uint8_t, kPage> bytes;
        std::unique_ptr<decltype(bytes)> original;

        // Preserve untouched lines and combine adjacent changes. This also
        // covers vector/pair and unaligned stores crossing a page boundary.
        void commit(auto copy) const {
            if (!original) return;
            unsigned start = 0;
            for (unsigned i = 0; i <= kPage; i += stripeSize) {
                if (i != kPage && std::memcmp(original->data() + i, bytes.data() + i, stripeSize))
                    continue;
                if (start < i) copy(base + start, bytes.data() + start, i - start);
                start = i + stripeSize;
            }
        }
    };
    struct Batch {
        std::vector<std::unique_ptr<Page>> pages;
        std::shared_mutex memory;
        // Hash collisions serialize unrelated stripes but never split one.
        std::array<std::mutex, 256> stripes;
        unsigned blockLimit{}, instructionLimit{};
        Page* find(uint64_t address) const {
            for (auto& p : pages) if (address - p->base < kPage) return p.get();
            return nullptr;
        }
    };

private:
    struct Lane {
        uc_engine* cpu = nullptr;
        Batch* batch = nullptr;
        unsigned blocks{}, instructions{}, stores{};
        std::mutex* stripe = nullptr;
        bool exclusive = false, ok = false;
        std::mutex mutex;
        std::condition_variable cv;
        bool pending = false, quit = false;
        uint64_t start{};
        std::thread worker;

        void unlock() {
            if (stripe) {
                stripe->unlock();
                stripe = nullptr;
                batch->memory.unlock_shared();
            } else if (exclusive) {
                batch->memory.unlock();
                exclusive = false;
            }
        }

        // The callback runs before a whole TB. Never hold a lock across a
        // branch into another TB or across the scheduler rendezvous.
        bool enter(uint64_t pc, unsigned bytes) {
            unlock();
            if (!bytes || bytes % 4 || blocks >= batch->blockLimit ||
                bytes / 4 > batch->instructionLimit - instructions) return false;
            auto page = batch->find(pc);
            if (!page || !(page->rights & UC_PROT_EXEC) || bytes > kPage - (pc - page->base))
                return false;
            unsigned memoryOps = 0;
            uint32_t first = 0;
            for (unsigned offset = 0; offset < bytes; offset += 4) {
                uint32_t op;
                std::memcpy(&op, page->bytes.data() + (pc - page->base) + offset, 4);
                unsigned group = op >> 25 & 15;
                // Stop before traps, system register access, barriers,
                // exclusives, atomics, SVE and unsupported extensions.
                if (group < 4 || (op & 0xfe000000) == 0xd4000000) return false;
                if ((op & 0x0a000000) == 0x08000000) {
                    if ((op & 0x3f000000) == 0x08000000 ||
                        (op & 0x3b200c00) == 0x38200000 ||
                        (op & 0x3f000000) == 0x19000000) return false;
                    if (!offset) first = op;
                    ++memoryOps;
                }
            }
            // Narrow only when the first instruction has one fixed scalar
            // address. All other memory TBs hold the batch-wide writer lock.
            if (memoryOps == 1 && (first & 0xbf800000) == 0xb9000000) {
                unsigned rn = first >> 5 & 31;
                int reg = rn == 31 ? int(UC_ARM64_REG_SP) : A64Ahead::reg(rn);
                uint64_t address = 0;
                if (uc_reg_read(cpu, reg, &address)) return false;
                unsigned width = first & (1u << 30) ? 8 : 4;
                address += ((first >> 10) & 4095) * width;
                if (!(address % width) && batch->find(address)) {
                    batch->memory.lock_shared();
                    stripe = &batch->stripes[address / stripeSize % batch->stripes.size()];
                    stripe->lock();
                }
            }
            if (memoryOps && !stripe) {
                batch->memory.lock();
                exclusive = true;
            }
            ++blocks;
            instructions += bytes / 4;
            return true;
        }
        static void block(uc_engine* cpu, uint64_t pc, uint32_t size, void* opaque) {
            auto& lane = *static_cast<Lane*>(opaque);
            if (!lane.enter(pc, size)) uc_emu_stop(cpu);
        }
        static void wrote(uc_engine*, uc_mem_type, uint64_t, int, int64_t, void* opaque) {
            ++static_cast<Lane*>(opaque)->stores;
        }
        bool init() {
            uc_hook hook;
            if (uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &cpu) ||
                uc_ctl_set_page_size(cpu, unsigned(kPage)) ||
                uc_ctl_set_tcg_buffer_size(cpu, 4u << 20) ||
                uc_hook_add(cpu, &hook, UC_HOOK_BLOCK, reinterpret_cast<void*>(block), this, 1, 0) ||
                uc_hook_add(cpu, &hook, UC_HOOK_MEM_WRITE, reinterpret_cast<void*>(wrote), this, 1, 0))
                return false;
            worker = std::thread([this] {
                std::unique_lock guard(mutex);
                for (;;) {
                    cv.wait(guard, [&] { return pending || quit; });
                    if (quit) return;
                    guard.unlock();
                    ok = uc_emu_start(cpu, start, 0, 0, 0) == UC_ERR_OK;
                    unlock();
                    guard.lock();
                    pending = false;
                    cv.notify_one();
                }
            });
            return true;
        }
        ~Lane() {
            if (worker.joinable()) {
                {
                    std::lock_guard guard(mutex);
                    quit = true;
                }
                cv.notify_one();
                worker.join();
            }
            if (cpu) uc_close(cpu);
        }
        void launch() {
            std::lock_guard guard(mutex);
            pending = true;
            cv.notify_one();
        }
        void join() {
            std::unique_lock guard(mutex);
            cv.wait(guard, [&] { return !pending; });
        }
    };
    std::vector<std::unique_ptr<Lane>> lanes;
    unsigned underused{};
public:
    unsigned limit = capacity();
    uint64_t completed{}, rejected{}, executed{}, writes{};
    size_t size() const { return lanes.size(); }
    void park() {
        lanes.clear();
        underused = 0;
    }

    // Grow only for runnable work. Avoid repeated creation when the ready
    // queue fluctuates by retiring surplus workers after sustained idleness.
    void trim(size_t demand) {
        if (demand < 2) demand = 0;
        if (demand >= lanes.size()) underused = 0;
        else if (++underused >= 16) {
            lanes.resize(demand);
            underused = 0;
        }
    }
    bool run(Batch& batch, std::span<const Task> tasks) {
        trim(tasks.size());
        if (tasks.size() < 2 || tasks.size() > limit) return false;
        try {
            while (lanes.size() < tasks.size()) {
                auto lane = std::make_unique<Lane>();
                if (!lane->init()) { limit = 1; return false; }
                lanes.push_back(std::move(lane));
            }
        } catch (const std::system_error&) {
            limit = 1;
            return false;
        }
        // The mapped storage outlives every CPU access, including teardown
        // after a failed setup. A new batch can reuse any guest address.
        for (size_t i = 0; i < tasks.size(); ++i) {
            auto& lane = *lanes[i];
            lane.batch = &batch;
            lane.start = tasks[i].pc;
            lane.instructions = lane.blocks = lane.stores = 0;
            if (uc_context_restore(lane.cpu, tasks[i].context)) {
                lanes.clear();
                return false;
            }
            iuwp_clrex(lane.cpu);
            for (auto& p : batch.pages) {
                if (uc_mem_map_ptr(lane.cpu, p->base, kPage, p->rights, p->bytes.data())) {
                    lanes.clear();
                    return false;
                }
            }
        }
        for (size_t i = 0; i < tasks.size(); ++i) lanes[i]->launch();
        for (size_t i = 0; i < tasks.size(); ++i) lanes[i]->join();
        bool valid = true;
        for (size_t i = 0; i < tasks.size(); ++i) {
            auto& lane = *lanes[i];
            valid &= lane.ok && lane.instructions > 0;
            for (auto& p : batch.pages) {
                if (((p->rights & UC_PROT_EXEC) &&
                    uc_ctl_remove_cache(lane.cpu, p->base, p->base + kPage)) ||
                    uc_mem_unmap(lane.cpu, p->base, kPage)) {
                    lanes.clear();
                    return false;
                }
            }
            lane.batch = nullptr;
        }
        if (!valid) { ++rejected; return false; }
        return true;
    }
    void publish(std::span<const Task> tasks, uint64_t& remaining, uint32_t& clock,
                 auto debit) {
        for (size_t i = 0; i < tasks.size(); ++i) {
            auto& lane = *lanes[i];
            if (uc_context_save(lane.cpu, tasks[i].context))
                throw std::runtime_error("parallel context save failed");
            remaining -= lane.instructions;
            clock -= lane.blocks;
            debit(tasks[i].id, lane.instructions);
            executed += lane.instructions;
            writes += lane.stores;
        }
        ++completed;
    }
};
} // namespace iuwp

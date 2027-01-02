#include "runtime/backend.hpp"
#include "execution/dispatch.hpp"
#include "execution/phase_profile.hpp"
#include "darwin/process.hpp"
#include "execution/unicorn_auth.hpp"
#include "launchd_xpc.hpp"
#include "dyld_startup.hpp"
#include <exception>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <memory>

#if defined(__x86_64__) || defined(_M_X64)
extern "C" void iuwp_use_daemon_jit(uc_engine*);
extern "C" size_t iuwp_trim_jit(uc_engine*, unsigned*);
#endif
extern "C" void iuwp_clrex(uc_engine*);
extern "C" void iuwp_rearm_write(uc_engine*, uint64_t, uint64_t);
#if defined(__x86_64__) || defined(_M_X64)
extern "C" int32_t iuwp_svc_registers(uc_engine*, uint64_t[8]);
extern "C" void iuwp_enable_identity_ram(uc_engine*);
extern "C" uc_err iuwp_paged_unmap(uc_engine*, uint64_t, uint64_t);
extern "C" uc_err iuwp_paged_protect(uc_engine*, uint64_t, uint64_t, uint32_t);
extern "C" size_t iuwp_native_bytes();
extern "C" void iuwp_native_attach(uc_engine*, const void*, void*, uint64_t[2]);
extern "C" void iuwp_native_peers(uc_engine*, const void*, const void*, uint64_t[2]);
extern "C" void iuwp_svc_result(uc_engine*, uint64_t, bool, bool, uint32_t);
#endif
extern "C" uint32_t* iuwp_attach_budget(uc_engine*, uint32_t, uint64_t, uint64_t, bool);
extern "C" void iuwp_bind_poll(uc_engine*, uc_cb_hookcode_t, void*);
extern "C" void iuwp_translation_stats(uc_engine*, uint64_t[3]);
extern "C" void iuwp_dispatch_stats(uc_engine*, uint64_t[15]);

#if defined(__x86_64__) || defined(_M_X64)
#include "a64_ahead.hpp"
#include "a64_parallel.hpp"
#endif

namespace iuwp {
namespace {
class Engine final : public Memory {
    uc_engine* uc;
    Process process{*this};
#if defined(__x86_64__) || defined(_M_X64)
    bool smallDaemonCache = false;
    unsigned trimmedGeneration = 0;
#endif
    std::exception_ptr failure;
    struct AccessFault { uint64_t address, code; };
    std::optional<AccessFault> accessFault;
    static bool invalidAccess(uc_engine*, uc_mem_type kind, uint64_t address, int, int64_t, void* data) {
        auto self = static_cast<Engine*>(data);
        bool protection = kind == UC_MEM_WRITE_PROT || kind == UC_MEM_READ_PROT || kind == UC_MEM_FETCH_PROT;
        if (!self->accessFault) self->accessFault = AccessFault{address, protection ? 2u : 1u};
        return false;
    }
    bool trace = false;
#if defined(__x86_64__) || defined(_M_X64)
    system_process::View bodies;
    uint64_t nativeStats[2]{};
    std::array<system_process::View, 2> peerViews;
    uint64_t peerStats[2]{};
    uint32_t producerSlot = 0;

    static void reservePeer(system_process::Handle& read, system_process::Handle& write, DWORD bytes) {
        system_process::Handle section(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
            PAGE_READWRITE, 0, bytes, nullptr));
        if (!section) return;
        HANDLE copy = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), section.get(), GetCurrentProcess(),
                             &copy, FILE_MAP_READ, FALSE, 0)) return;
        system_process::Handle reader(copy);
        if (!DuplicateHandle(GetCurrentProcess(), section.get(), GetCurrentProcess(),
                             &copy, FILE_MAP_WRITE, FALSE, 0)) return;
        read = std::move(reader);
        write.reset(copy);
    }

    void attachBodies(const Mounts& paths) {
        if (!paths.systemChildren) return;
        auto& table = *paths.systemChildren;
        auto& reader = table.nativeReader;
        const auto bytes = iuwp_native_bytes();
        if (paths.init) {
            auto setting = std::getenv("IUWP_BOOT_NATIVE_BODIES");
            if (setting && std::string_view(setting) != "1") return;
            // Only the root can write this section. No mapping is exposed
            // to a guest. The optional peer sections use distinct handles.
            system_process::Handle section(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                PAGE_READWRITE, 0, DWORD(bytes), nullptr));
            HANDLE copy = nullptr;
            if (!section || !DuplicateHandle(GetCurrentProcess(), section.get(), GetCurrentProcess(),
                                             &copy, FILE_MAP_READ, FALSE, 0)) return;
            system_process::Handle restricted(copy);
            void* writer = MapViewOfFile(section.get(), FILE_MAP_WRITE, 0, 0, bytes);
            if (!writer) return;
            bodies.reset(writer);
            reader = std::move(restricted);
            iuwp_native_attach(uc, nullptr, writer, nativeStats);
            auto peers = std::getenv("IUWP_BOOT_NATIVE_PRODUCERS");
            if (paths.signing.systemServiceLauncher && (!peers || std::string_view(peers) == "1"))
                for (size_t i = 0; i < table.nativePeers.size(); ++i)
                    reservePeer(table.nativePeers[i], table.nativePublishers[i], DWORD(bytes));
        } else if (reader && paths.systemParent == 1) {
            // Recheck on every exec, before mapping anything. A proxy can
            // transition to an application or extension in the same host.
            constexpr auto trusted = codesign::bootStatusPlatform | codesign::bootStatusSigned |
                                     codesign::bootStatusValid;
            if (table.nativeProducer && (!paths.systemService || paths.systemApplication ||
                paths.systemWidget || (paths.signing.flags & trusted) != trusted)) {
                table.nativePeers[table.nativeProducer - 1].reset();
                table.nativeProducer = 0;
            }
            bodies.reset(MapViewOfFile(reader.get(), FILE_MAP_READ, 0, 0, bytes));
            if (!bodies) return;
            void* writer = nullptr;
            const void* inputs[2]{};
            for (size_t i = 0; i < table.nativePeers.size(); ++i) {
                auto& peer = table.nativePeers[i];
                if (!peer) continue;
                if (table.nativeProducer == i + 1) {
                    writer = MapViewOfFile(peer.get(), FILE_MAP_WRITE, 0, 0, bytes);
                    peerViews[i].reset(writer);
                    if (writer) producerSlot = table.nativeProducer;
                } else {
                    peerViews[i].reset(MapViewOfFile(peer.get(), FILE_MAP_READ, 0, 0, bytes));
                    inputs[i] = peerViews[i].get();
                }
            }
            iuwp_native_attach(uc, bodies.get(), writer, nativeStats);
            if (inputs[0] || inputs[1]) iuwp_native_peers(uc, inputs[0], inputs[1], peerStats);
        }
    }
#endif
    struct CpuTiming {
        uint64_t translation[3]{};
        uint64_t start = 0, emuStart = 0, emu = 0;
        uint64_t interruptStart = 0, interrupts = 0;
        uint64_t scheduler = 0, waits = 0, tlbFills = 0;
        uint64_t dispatch[15]{};
        bool profileDispatch = false;
    } cpuTiming;
    std::unique_ptr<PhaseProfile> phases;

    static uint64_t ns() {
        using namespace std::chrono;
        return uint64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    }

    // The emulator thread owns these counters. A Metal submission is inside
    // an interrupt, so include its open interval before taking differences.
    struct FrameProfile {
        struct Cost { uint64_t calls = 0, nanos = 0, longest = 0, bytes = 0; };
        std::array<Cost, IuwpDrawRetire + 2> commands{};
        uint64_t sequence = 0;
        uint64_t sleeps = 0, planned = 0, late = 0, early = 0;
        // Keep file I/O out of block sampling. Flush at frame boundaries,
        // with a bounded fallback during long gaps between presentations.
        std::array<char, 8192> lines{};
        size_t used = 0;
        uint64_t writeTime = 0;
        ~FrameProfile() { flush(); }
        void flush() noexcept {
            if (!used) return;
            auto start = Engine::ns();
            std::fwrite(lines.data(), 1, used, stderr);
            writeTime += Engine::ns() - start;
            used = 0;
        }
        template<class... Args>
        void log(const char* format, Args... args) noexcept {
            int n = std::snprintf(lines.data() + used, lines.size() - used, format, args...);
            if (n < 0) return;
            if (size_t(n) >= lines.size() - used) {
                flush();
                std::fprintf(stderr, format, args...);
            } else used += size_t(n);
        }
        void charge(unsigned op, uint64_t elapsed, size_t bytes) {
            if (op >= commands.size()) return;
            auto& c = commands[op];
            ++c.calls;
            c.nanos += elapsed;
            c.longest = std::max(c.longest, elapsed);
            c.bytes += bytes;
        }
    };
    std::unique_ptr<FrameProfile> frames;
    bool profileAllFrames = false;

    void profileFrame(Frame& frame) {
        auto& p = *frames;
        const auto& t = cpuTiming;
        const auto stamp = ns();
        frame.profileSequence = ++p.sequence;
        if (frame.renderToken) p.log("\niNTQueued %llu %u\n", p.sequence, frame.renderToken);
        ULONG64 cycles = 0;
        if (QueryThreadCycleTime(GetCurrentThread(), &cycles))
            p.log("\niNTWorker %llu %llu %llu %lu\n", p.sequence, cycles, p.writeTime,
                  GetCurrentProcessorNumber());
        p.writeTime = 0;
        p.log("\niNTWake %llu %llu %llu %llu %llu\n",
                     p.sequence, p.sleeps, p.planned, p.late, p.early);
        p.sleeps = p.planned = p.late = p.early = 0;
        const auto emu = t.emu + (t.emuStart ? stamp - t.emuStart : 0);
        const auto traps = t.interrupts + (t.interruptStart ? stamp - t.interruptStart : 0);
        for (size_t op = 0; op < p.commands.size(); ++op) {
            auto& c = p.commands[op];
            if (!c.calls) continue;
            p.log("\niNTMetal %llu %zu %llu %llu %llu %llu\n",
                         p.sequence, op, c.calls, c.nanos, c.longest, c.bytes);
            c = {};
        }
        p.log("\niNTFrame %llu %llu %llu %llu %llu %llu %llu %llu %llu %u %u\n",
                     p.sequence, stamp, emu, t.translation[0], traps, t.scheduler, t.waits,
                     t.translation[1], t.tlbFills, frame.width, frame.height);
        p.flush();
    }

    void loadProfiled(const Image& image, Bytes file, std::span<const std::string> args, Mounts paths,
                      Memory::StartupTranslation* startup) {
        frames = std::make_unique<FrameProfile>();
        if (paths.clearTexture) {
            paths.clearTexture = [this, call = std::move(paths.clearTexture)](uint32_t w, uint32_t h,
                    IuwpClearColor color, std::span<uint8_t> out) {
                const auto start = ns();
                auto result = call(w, h, color, out);
                frames->charge(IuwpDrawRetire + 1, ns() - start, out.size());
                return result;
            };
        }
        if (paths.gpuCommand) {
            paths.gpuCommand = [this, call = std::move(paths.gpuCommand)](uint32_t op, uint32_t a,
                    uint32_t b, std::span<const uint8_t> data, uint32_t w, uint32_t h, std::span<uint8_t> out) {
                const auto start = ns();
                auto result = call(op, a, b, data, w, h, out);
                frames->charge(op, ns() - start, data.size() + out.size());
                return result;
            };
        }
        if (paths.gpuScanout) {
            paths.gpuScanout = [this, call = std::move(paths.gpuScanout)](uint32_t handle, Frame& frame) {
                const auto start = ns();
                bool result = call(handle, frame);
                frames->charge(0, ns() - start, 0);
                return result;
            };
        }
        paths.present = [this, call = std::move(paths.present)](Frame frame) {
            if (frame.metalDrawable || profileAllFrames) profileFrame(frame);
            call(std::move(frame));
        };
        process.load(image, file, args, paths, 0, startup);
    }

    // Sample from the existing child liveness check, without another
    // timer thread. Wall times can include host preemption. Scheduler
    // time includes waits and emulation includes interrupts and translation.
    std::chrono::steady_clock::time_point nextBootSample = std::chrono::steady_clock::time_point::max();
    // The PID 1 samples cover completed invokes only. Do not attribute a
    // later scheduler wait or a reply on another thread to the sending trap.
    struct TrapCost { uint64_t calls = 0, total = 0, peak = 0; };
    bool firstBootClock = false;
    bool profileTraps = false, profileLsd = false, profileProvider = false;
    uint64_t imageBudget = 0;
    std::map<int32_t, TrapCost> bootTraps;
    void recordBootSample() noexcept {
        FILETIME created{}, exited{}, kernel{}, user{};
        if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return;
        auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        auto ms = [](uint64_t nanos) { return (unsigned long long)(nanos / 1'000'000); };
        const auto now = ns();
        const auto& t = cpuTiming;
        // Process-wide counters include soft faults and non-disk I/O.
        // Sample only at the existing liveness interval, never per trap.
        char hostStats[256]{};
        PROCESS_MEMORY_COUNTERS memory{};
        IO_COUNTERS io{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory) &&
            GetProcessIoCounters(GetCurrentProcess(), &io)) {
            std::snprintf(hostStats, sizeof hostStats,
                          " faults=%lu resident_kib=%llu read_bytes=%llu write_bytes=%llu other_ops=%llu",
                          memory.PageFaultCount, (unsigned long long)(memory.WorkingSetSize >> 10),
                          io.ReadTransferCount, io.WriteTransferCount, io.OtherOperationCount);
        }
        std::fprintf(stderr, "\niUWPBootCpu host=%lu elapsed_ms=%llu process_cpu_ms=%llu emu_ms=%llu "
                    "translation_ms=%llu interrupt_ms=%llu scheduler_ms=%llu wait_ms=%llu blocks=%llu pages=%zu tlb_fills=%llu%s\n",
                    GetCurrentProcessId(), ms(now - t.start),
                    (unsigned long long)((ticks(kernel) + ticks(user)) / 10000),
                    ms(t.emu + (t.emuStart ? now - t.emuStart : 0)), ms(t.translation[0]),
                    ms(t.interrupts), ms(t.scheduler), ms(t.waits),
                    (unsigned long long)t.translation[1], slotCount, (unsigned long long)t.tlbFills, hostStats);
        if (profileLsd)
            std::fprintf(stderr, "iUWPLsdBudget end_ms=%llu charged=%llu\n", ms(now - t.start),
                         (unsigned long long)(imageBudget - remainingInstructions));
        for (auto& [number, cost] : bootTraps) {
            if (!cost.calls) continue;
            std::fprintf(stderr, "%s end_ms=%llu trap=%d calls=%llu total_us=%llu peak_us=%llu\n",
                         profileLsd ? "iUWPLsdTrap" : profileProvider ? "iUWPProviderTrap" : "iUWPInitTrap",
                         ms(now - t.start), int(number), (unsigned long long)cost.calls,
                         (unsigned long long)(cost.total / 1000), (unsigned long long)(cost.peak / 1000));
            cost = {};
        }
    }

    // Use just the controlled UIKit marker names. Keep guest text, addresses
    // and other output out of the CPU timing records.
    void recordPhase(int32_t trap, const Args& args) {
        using namespace idroid::gen;
        if ((trap != B_write && trap != B_write_nocancel) || args[0] != 2 ||
            !args[2] || args[2] >= 96) return;
        char line[96];
        const auto address = args[1], length = args[2];
        // The bridge formats these markers on the guest stack. Don't
        // prefetch MMIO, shared cache or inaccessible buffers for timing.
        if (!range_in_guest(address, length) || (cache && cache->overlaps(address, length))) return;
        for (auto page = round_down(address); page < address + length; page += kPage)
            if (!(process.pageProtection(page).value_or(0) & UC_PROT_READ)) return;
        if (uc_mem_read(uc, address, line, length) != UC_ERR_OK) return;
        std::string_view marker(line, args[2]);
        if (phases) {
            const auto tag = PhaseProfile::marker(marker);
            if (!tag.empty()) {
                const auto stamp = ns();
                const auto& t = cpuTiming;
                auto emu = t.emu + (t.emuStart ? stamp - t.emuStart : 0);
                auto intr = t.interrupts + (t.interruptStart ? stamp - t.interruptStart : 0);
                phases->report(tag, stamp - t.start, emu - intr, t.translation[0],
                               t.translation[1], t.tlbFills);
            }
            return;
        }
        constexpr std::string_view prefix = "iUWPFrame ";
        if (!marker.starts_with(prefix) || marker.back() != '\n') return;
        marker.remove_prefix(prefix.size());
        marker.remove_suffix(1);
        auto sep = marker.find(' ');
        if (sep == std::string_view::npos || sep == 0 ||
            marker.substr(0, sep).find_first_not_of("0123456789") != std::string_view::npos) return;
        auto phase = marker.substr(sep + 1);
        if (phase != "submitted" && phase != "input" && phase != "released" &&
            phase != "compose" && phase != "deferred") return;
        const auto now = ns();
        const auto& t = cpuTiming;
        const auto emu = t.emu + (t.emuStart ? now - t.emuStart : 0);
        const auto intr = t.interrupts + (t.interruptStart ? now - t.interruptStart : 0);
        std::string counts;
        if (t.profileDispatch) {
            for (const auto count : t.dispatch)
                counts += " " + std::to_string(count);
        }
        std::fprintf(stderr, "iNTCpuPhase %.*s %llu %llu %llu %llu %llu %llu %llu %llu%s\n",
                     int(phase.size()), phase.data(),
                     (unsigned long long)(now - t.start), (unsigned long long)emu,
                     (unsigned long long)t.translation[0], (unsigned long long)intr,
                     (unsigned long long)t.scheduler, (unsigned long long)t.waits,
                     (unsigned long long)t.translation[1], (unsigned long long)t.translation[2], counts.c_str());
    }
    // The cache's physical pages live in a dense pool inside its reserved
    // address range. Guest accesses go through Unicorn's virtual TLB. The
    // physical slots are never exposed as guest mappings by identity.
    // Index the validated dyld range in 16 MiB chunks. Each populated
    // chunk costs 4 KiB. Zero denotes a hole, not the first physical slot.
    static constexpr size_t chunkPages = 1024;
    using SlotChunk = std::array<uint32_t, chunkPages>;
    std::vector<std::unique_ptr<SlotChunk>> slots;
    size_t slotCount = 0, sharedSlots = 0;
    struct CacheView {
        system_process::Handle reader;
        system_process::View view;
        uint64_t physical = 0;
    };
    std::map<uint64_t, CacheView> cacheViews;
    uint64_t sharedFloor = 0;
    uint64_t slotAddress(uint64_t page) const {
        const auto index = page / kPage - cache->base() / kPage;
        const auto& chunk = slots.at(index / chunkPages);
        const auto slot = chunk ? (*chunk)[index % chunkPages] : 0;
        if (!slot) throw std::runtime_error("unmapped shared cache slot");
        return cache->base() + uint64_t(slot - 1) * kPage;
    }
    SharedCache* cache = nullptr;
    uint64_t physicalEnd = 0;
    uint64_t remainingInstructions = 100'000'000;
    std::chrono::steady_clock::time_point deadline;
    uint32_t blocksUntilClockCheck = 0;
    std::chrono::steady_clock::time_point nextChildCheck{};
    std::function<bool()> cancelled;
    bool closing() const { return cancelled && cancelled(); }
    // A single emulated CPU shares the address space and the process budget.
    // Save and restore contexts only outside Unicorn's execution callbacks.
    struct Context {
        std::unique_ptr<uc_context, decltype(&uc_context_free)> cpu{nullptr, uc_context_free};
        uint64_t synchronization = 0;
        std::optional<Result> resumed;
        unsigned parallelDebt = 0;
        void save(uc_engine* uc) {
            if (!cpu) {
                uc_context* raw = nullptr;
                check(uc_context_alloc(uc, &raw));
                cpu.reset(raw);
            }
            check(uc_context_save(uc, cpu.get()));
        }
    };
    Context initial;
    std::vector<Context> contexts = std::vector<Context>(process.threadLimit());
    std::deque<size_t> ready, idle;
    size_t current = 0;
    uint64_t quantumLeft = 0;
    enum class Switch { none, start, park, rotate, wait, retire };
    Switch action = Switch::none;
    bool stoppedForSuspend = false;

    void setResult(Result result) {
#if defined(__x86_64__) || defined(_M_X64)
        iuwp_svc_result(uc, result.value, result.error, result.second.has_value(), result.second.value_or(0));
#else
        // Commit the optional second result only when the trap defines it.
        static constexpr int bank[] = {UC_ARM64_REG_X0, UC_ARM64_REG_NZCV, UC_ARM64_REG_X1};
        uint64_t flags = (reg(UC_ARM64_REG_NZCV) & ~carry) | (result.error ? carry : 0);
        uint64_t second = result.second.value_or(0);
        void* values[] = {&result.value, &flags, &second};
        check(uc_reg_write_batch(uc, bank, values, result.second ? 3 : 2));
#endif
    }

    // Keep held threads in place, including those with a completed IPC wait.
    auto runnable(std::deque<size_t>& queue) {
        return std::find_if(queue.begin(), queue.end(), [this](size_t i) { return !process.suspended(i); });
    }

    uint64_t schedule() {
        using Clock = std::chrono::steady_clock;
        process.endWorkSlice();
        auto reason = std::exchange(action, Switch::none);
        bool requeue = false;
        // Polling and sleeping leave the stopped CPU in place. A wait can
        // complete before another guest runs, just like a quantum rotation.
        // Keep the synchronization stamp from before polling in both cases.
        const bool live = reason == Switch::rotate || reason == Switch::wait;
        if (reason == Switch::park) {
            if (!current) throw std::runtime_error("cannot park main thread");
            idle.push_front(current);
        } else if (reason != Switch::retire) {
            if (!live) contexts[current].save(uc);
            contexts[current].synchronization = process.synchronization();
            requeue = reason != Switch::wait;
        }
        auto collect = [&] {
            auto due = process.pollWaits([&](size_t thread, Result result) {
                // Record the thread whose IPC wait completed before another
                // ready thread can run and emit an interleaved trace line.
                if (trace) std::fprintf(stderr, "resumed thread=%zu -> %s%llx\n", thread + 1,
                    result.error ? "errno " : "", (unsigned long long)result.value);
                contexts[thread].resumed = result;
                ready.push_back(thread);
            });
            // Polling may discard an undeliverable exception. Check afterwards
            // so the original fault takes precedence. The handler runs on
            // another thread, so only edit the faulting thread's saved CPU.
            process.resumeExceptions([&](size_t thread, const std::optional<ArmThreadState64>& state) {
                if (state) {
                    auto cpu = contexts.at(thread).cpu.get();
                    auto write = [&](int id, uint64_t value) { check(uc_context_reg_write(cpu, id, &value)); };
                    for (int i = 0; i < 29; ++i) write(UC_ARM64_REG_X0 + i, state->x[i]);
                    write(UC_ARM64_REG_FP, state->fp);
                    write(UC_ARM64_REG_LR, state->lr);
                    write(UC_ARM64_REG_SP, state->sp);
                    write(UC_ARM64_REG_PC, state->pc);
                    write(UC_ARM64_REG_NZCV, state->cpsr & 0xf0000000u);
                }
                ready.push_back(thread);
            });
            return due;
        };
        bool service = process.awaitingService();
        auto next = collect();
        // Queue threads woken by current ahead of current so signallers yield
        // to their consumers/producers instead of outrunning small ring buffers.
        if (requeue) ready.push_back(current);
        for (;;) {
            if (process.newPthread()) break;
            auto beforeWorkTimers = next;
            if (runnable(idle) != idle.end()) {
                // A rotation before the next deadline needs only one walk of
                // the workqueue notes. Re-read after a scan that can rearm them.
                const bool probe = service || reason != Switch::rotate;
                auto timer = probe ? Clock::time_point::min() : process.nextTimer();
                if (probe || timer <= Clock::now()) {
                    if (process.workPending()) break;
                    timer = process.nextTimer();
                }
                next = std::min(next, timer);
            }
            auto it = std::find_if(ready.begin(), ready.end(), [&](size_t id) {
                return process.canResume(id, beforeWorkTimers);
            });
            next = std::min(next, beforeWorkTimers);
            if (it != ready.end()) {
                if (live && *it != current) contexts[current].save(uc);
                return resume(next, it, live && *it == current);
            }
            if (closing()) return 0;
#if defined(__x86_64__) || defined(_M_X64)
            if (next == Clock::time_point::max() ||
                (capacity.managed() && next >= Clock::now() + std::chrono::milliseconds(250))) {
                parallel.park();
                if (capacity.managed()) ahead.park();
            }
            if (smallDaemonCache) iuwp_trim_jit(uc, &trimmedGeneration);
#endif
            const auto waitStart = cpuTiming.start ? ns() : 0;
            Clock::time_point requested{};
            if (system_process::bufferedWorkerTrace) std::fflush(stderr);
            process.waitForEvent(next, deadline, bool(cancelled), frames ? &requested : nullptr, beforeWorkTimers);
            if (waitStart) {
                auto end = ns();
                cpuTiming.waits += end - waitStart;
                if (frames && requested != Clock::time_point{}) {
                    auto due = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                        requested.time_since_epoch()).count());
                    due = std::max(due, waitStart);
                    ++frames->sleeps;
                    frames->planned += due - waitStart;
                    if (end >= due) frames->late += end - due;
                    else frames->early += due - end;
                }
            }
            next = collect();
        }
        if (live) contexts[current].save(uc);
        auto pthread = process.newPthread();
        if (pthread) current = pthread;
        else {
            auto it = runnable(idle);
            current = *it;
            idle.erase(it);
        }
        check(uc_context_restore(uc, initial.cpu.get()));
        process.switchThread(current);
        auto call = pthread ? process.startPthread() : process.startWorker();
        for (size_t i = 0; i < call.args.size(); ++i) set(UC_ARM64_REG_X0 + int(i), call.args[i]);
        set(UC_ARM64_REG_SP, call.sp);
        if (trace && pthread) std::fprintf(stderr, "pthread=%zu port=%llx\n", current,
            (unsigned long long)call.args[1]);
        if (trace && !pthread) std::fprintf(stderr, "worker=%zu flags=%llx events=%llu\n", current,
            (unsigned long long)call.args[4], (unsigned long long)call.args[5]);
        quantumLeft = 65536;
        process.beginWorkSlice();
        return call.pc;
    }

#if defined(__x86_64__) || defined(_M_X64)
    A64Capacity capacity; // Outlives every preview using its permit handles.
    A64Ahead ahead;
    A64Parallel parallel;
    bool allowParallel = false;
    unsigned parallelBackoff = 0, parallelRetry = 0;
    void rejectParallel() {
        // A short UI callback often leaves the resident working set before
        // any lane can commit. Amortize repeated mapping and teardown across
        // eligible rotations. A successful batch restores full concurrency.
        parallelRetry = parallelRetry ? std::min(4096u, 2 * parallelRetry) : 8;
        parallelBackoff = parallelRetry;
    }
    Context active;
    bool allowAhead = false;
    uint64_t previews = 0, accepted = 0, previewInstructions = 0;
    uint64_t lastBatch = 0, lastPreview = 0;

    void configureWorkers(const Mounts& paths, bool instrumented, const char* preview) {
        if (parallel.limit < 2 || instrumented) return;
        bool loops = !preview || std::string_view(preview) != "0";
        if (paths.systemMode()) {
            auto session = process.idroidDisplaySession();
            if (!session || paths.signing.serviceProxy) return;
            const bool foreground = paths.systemApplication && paths.foregroundApplication;
            const bool board = paths.systemService &&
                               paths.signing.identifier == system_process::PosterDirectory::springId;
            // Reserve the wider end of the pool for the foreground app.
            unsigned width = foreground ? parallel.limit : board ? 4u : 2u;
            capacity.open(*session, std::min(width, parallel.limit));
            if (!capacity.managed()) return;
            loops = loops && (foreground || board);
        }
        allowParallel = true;
        allowAhead = loops;
    }

    bool workersAvailable() {
        if (!capacity.managed()) return true;
        auto now = GetTickCount64();
        capacity.sample(now);
        if (!capacity.available() || now - lastBatch >= 1000) parallel.park();
        if (!capacity.available() || now - lastPreview >= 1000) ahead.park();
        return capacity.available() != 0;
    }

    bool runParallel(uint64_t& pc) {
        if (parallel.limit < 2 || ready.empty() || blocksUntilClockCheck < 2 ||
            remainingInstructions < 2 || !quantumLeft) {
            parallel.trim(0);
            return false;
        }
        if (parallelBackoff) {
            --parallelBackoff;
            parallel.trim(0);
            return false;
        }
        std::vector<A64Parallel::Task> tasks;
        const auto limit = std::min<uint64_t>({parallel.limit, blocksUntilClockCheck,
                                               remainingInstructions, quantumLeft - 1});
        auto rights = [&](uint64_t page) { return process.parallelProtection(page); };
        if (limit < 2 || !(rights(round_down(pc)) & UC_PROT_EXEC)) {
            parallel.trim(0);
            return false;
        }
        tasks.push_back({current, pc, nullptr});
        for (size_t id : ready) {
            if (tasks.size() == limit) break;
            auto& saved = contexts[id];
            if (!saved.cpu || saved.resumed || saved.parallelDebt || !process.parallelRunnable(id) ||
                saved.synchronization != process.synchronization() ||
                std::any_of(tasks.begin(), tasks.end(), [id](auto t) { return t.id == id; })) continue;
            uint64_t address{};
            check(uc_context_reg_read(saved.cpu.get(), UC_ARM64_REG_PC, &address));
            if (!(address & 3) && (rights(round_down(address)) & UC_PROT_EXEC))
                tasks.push_back({id, address, saved.cpu.get()});
        }
        if (tasks.size() < 2) {
            parallel.trim(0);
            return false;
        }
        A64Capacity::Lease lease(capacity.request(), unsigned(tasks.size() - 1));
        if (capacity.managed()) {
            if (!lease.size()) {
                parallel.trim(0);
                return false;
            }
            tasks.resize(1 + lease.size());
            lastBatch = GetTickCount64();
        }
        A64Parallel::Batch batch;
        active.save(uc);
        tasks.front().context = active.cpu.get();
        batch.blockLimit = std::min<unsigned>(64, blocksUntilClockCheck / tasks.size());
        batch.instructionLimit = unsigned(std::min<uint64_t>({4096, remainingInstructions / tasks.size(),
                                                              quantumLeft - 1}));
        auto stage = [&](uint64_t address) -> A64Parallel::Page* {
            if (auto* existing = batch.find(address)) return existing;
            auto base = round_down(address);
            unsigned prot = rights(base);
            if (!prot) return nullptr;
            auto page = std::make_unique<A64Parallel::Page>();
            page->base = base;
            page->rights = prot;
            uint64_t physical = base;
            if (cache && cache->overlaps(base, kPage)) {
                // Only already-resident, read-only dyld slots. Never fault a
                // page or expose the physical cache arena to a guest lane.
                if (prot & UC_PROT_WRITE || base < cache->base()) return nullptr;
                auto index = (base - cache->base()) / kPage;
                if (index / chunkPages >= slots.size() || !slots[index / chunkPages] ||
                    !(*slots[index / chunkPages])[index % chunkPages]) return nullptr;
                physical = slotAddress(base);
            }
            if (uc_mem_read(uc, physical, page->bytes.data(), kPage)) return nullptr;
            if (prot & UC_PROT_WRITE)
                page->original = std::make_unique<decltype(page->bytes)>(page->bytes);
            batch.pages.push_back(std::move(page));
            return batch.pages.back().get();
        };
        // Stage only resident pages. A pointer chase outside this bounded
        // working set faults on a disposable CPU and invalidates the batch.
        for (auto t : tasks) {
            if (!stage(t.pc)) {
                rejectParallel();
                return false;
            }
            for (unsigned r = 0; r < 32; ++r) {
                uint64_t address = 0;
                int reg = r == 31 ? int(UC_ARM64_REG_SP) : A64Ahead::reg(r);
                check(uc_context_reg_read(t.context, reg, &address));
                if (address) stage(address);
            }
        }
        auto generation = process.synchronization();
        if (!parallel.run(batch, tasks)) {
            rejectParallel();
            return false;
        }
        parallelRetry = 0;
        if (closing() || process.isSuspended() || generation != process.synchronization() ||
            std::chrono::steady_clock::now() >= deadline) return false;
        // All workers have released their mappings. The owner is the only
        // publisher and no guest can observe partially committed CPU state.
        for (auto& page : batch.pages)
            page->commit([this](auto address, auto bytes, auto length) { write(address, bytes, length); });
        parallel.publish(tasks, remainingInstructions, blocksUntilClockCheck,
            [&](size_t id, unsigned count) {
                if (id == current) quantumLeft -= count;
                else contexts[id].parallelDebt = count;
            });
        check(uc_context_restore(uc, active.cpu.get()));
        pc = reg(UC_ARM64_REG_PC);
        return true;
    }

    bool previewInput(size_t id, uc_context* saved, A64Ahead::Input& in) {
        auto readReg = [&](int reg, void* out) {
            return (saved ? uc_context_reg_read(saved, reg, out) : uc_reg_read(uc, reg, out)) == UC_ERR_OK;
        };
        in.thread = id;
        in.synchronization = process.synchronization();
        if (!readReg(UC_ARM64_REG_PC, &in.pc) || (in.pc & 3) || in.pc == returnPC ||
            (cache && cache->overlaps(in.pc, 4)) || !process.canPreview(in.pc, UC_PROT_READ | UC_PROT_EXEC))
            return false;
        unsigned n = unsigned(std::min<uint64_t>(A64Ahead::capacity, (kPage - in.pc % kPage) / 4));
        if (n < 3 || uc_mem_read(uc, in.pc, in.code.data(), n * 4)) return false;
        // Most rotations are not in a local counted loop. Avoid copying
        // registers or starting a worker unless a back edge is present.
        unsigned end = 2;
        while (end < n && in.code[end] != (0x54000001u | ((-end & 0x7ffffu) << 5))) ++end;
        if (end == n) return false;
        for (unsigned i = 0; i < in.x.size(); ++i)
            if (!readReg(A64Ahead::reg(i), &in.x[i])) return false;
        if (!readReg(UC_ARM64_REG_NZCV, &in.flags) || !in.decode(end + 1)) return false;
        if (!in.width) return true;
        unsigned rights = UC_PROT_READ | (in.store ? UC_PROT_WRITE : 0);
        return in.address >= kGuestLo && (!cache || !cache->overlaps(in.address, in.width)) &&
               process.canPreview(in.address, rights) &&
               uc_mem_read(uc, in.address, &in.value, in.width) == UC_ERR_OK;
    }

    uint64_t previewReady(uint64_t pc, bool eligible) {
        A64Ahead::Input prior{};
        A64Ahead::Output out{};
        if (ahead.take(current, prior, out) && eligible && prior.pc == pc &&
            prior.blocks <= blocksUntilClockCheck && prior.words * prior.blocks <= remainingInstructions &&
            (!quantumLeft || prior.words * prior.blocks < quantumLeft)) {
            A64Ahead::Input live{};
            if (previewInput(current, nullptr, live) && live == prior) {
                // Only the owner publishes state. All inputs, including the
                // current access rights and original memory, were rechecked.
                if (live.store) write(live.address, &out.value, live.width);
                for (unsigned i = 0; i < live.x.size(); ++i)
                    if (live.x[i] != out.x[i]) set(A64Ahead::reg(i), out.x[i]);
                set(UC_ARM64_REG_NZCV, out.flags);
                pc = out.pc;
                set(UC_ARM64_REG_PC, pc);
                blocksUntilClockCheck -= live.blocks;
                remainingInstructions -= live.blocks * live.words;
                if (quantumLeft) quantumLeft -= live.blocks * live.words;
                ++accepted;
                previewInstructions += live.blocks * live.words;
            }
        }
        if (!ready.empty() && ahead.idle()) {
            size_t id = ready.front();
            auto& parked = contexts[id];
            if (id != current && parked.cpu && !parked.resumed && !process.suspended(id) &&
                parked.synchronization == process.synchronization()) {
                A64Ahead::Input in{};
                if (previewInput(id, parked.cpu.get(), in)) {
                    ahead.submit(in, capacity.request());
                    if (capacity.managed()) lastPreview = GetTickCount64();
                    ++previews;
                }
            }
        }
        return pc;
    }
#endif

    uint64_t resume(std::chrono::steady_clock::time_point next, std::deque<size_t>::iterator it, bool keepCpu) {
        using Clock = std::chrono::steady_clock;
        bool switched = current != *it;
        current = *it;
        ready.erase(it);
        auto& saved = contexts[current];
        if (!keepCpu) check(uc_context_restore(uc, saved.cpu.get()));
        // A writer can restore the old value while the owner is asleep.
        // Drop its saved exclusive reservation before it can issue STLXR.
        if (switched) iuwp_clrex(uc);
        process.switchThread(current);
#if defined(__x86_64__) || defined(_M_X64)
        const bool eligible = switched && !saved.resumed && saved.synchronization == process.synchronization();
#endif
        if (saved.resumed) {
            setResult(*saved.resumed);
            saved.resumed.reset();
        }
        const bool limited = process.beginWorkSlice();
        quantumLeft = !limited && ready.empty() && next == Clock::time_point::max() ? 0 : 65536;
        auto pc = reg(UC_ARM64_REG_PC);
        if (saved.synchronization != process.synchronization()) pc = process.restartPC(pc);
#if defined(__x86_64__) || defined(_M_X64)
        auto charged = std::exchange(saved.parallelDebt, 0u);
        if (quantumLeft) quantumLeft -= charged;
        if (allowParallel && ready.empty()) parallel.trim(0);
        if (workersAvailable() && !limited && !process.isSuspended()) {
            bool ran = allowParallel && !ready.empty() && eligible && !charged && runParallel(pc);
            if (!ran && allowAhead) pc = previewReady(pc, eligible);
        }
#endif
        return pc;
    }

    // One 15-bit allowance per half, with the high bit as an overflow
    // flag. TCG adds one block and its instruction count before execution.
    // The counter lives on the engine, never in guest memory or a saved CPU.
    static constexpr uint32_t exhausted = 0x7fff7fff;
    uint32_t* counter = nullptr;
    uint32_t seed = exhausted;

    void finishBatch(uint32_t pending = 0) noexcept {
        // Without an inline charge (e.g. a generic multi-hook callback)
        // the caller accounts for the current block in the usual way.
        if (*counter == seed) return;
        // On overflow the last block has not run. Let countBlock decide
        // whether to execute it, rotate threads or stop at the current PC.
        auto used = *counter - seed - pending;
        auto instructions = used & 0xffff;
        remainingInstructions -= instructions;
        if (quantumLeft) quantumLeft -= instructions;
        blocksUntilClockCheck -= used >> 16;
        *counter = seed = exhausted;
    }

    void startBatch() noexcept {
        // Unicorn 2.1.4 limits each TB to 512 instructions. Adding even
        // the largest block to 0x7fff cannot carry into the block count.
        auto available = std::min<uint64_t>(remainingInstructions, 0x7fff);
        // The last instruction in a quantum triggers rotation *before*
        // entering its block, whereas the process budget allows equality.
        if (quantumLeft) available = std::min(available, quantumLeft - 1);
        *counter = seed = exhausted - (blocksUntilClockCheck << 16) - uint32_t(available);
    }

    std::map<uint64_t, std::string_view> imageStarts;
    std::chrono::steady_clock::time_point nextSample{};

    // Attribute block-entry samples to the nearest preceding dyld image.
    // No guest reads or address translation inside the budget callback.
    void samplePC(uint64_t pc) noexcept {
        std::string_view name = "outside-cache";
        if (cache && pc >= cache->base() && pc < cache->end()) {
            auto next = imageStarts.upper_bound(pc);
            name = next == imageStarts.begin() ? "cache" : std::prev(next)->second;
        }
        if (phases) {
            phases->sample(name);
            return;
        }
        if (frames) {
            // Coarsen to a Darwin page. Keep the original PC trace unchanged.
            name.remove_prefix(name.rfind('/') + 1);
            frames->log("\niNTFramePC %llu %llx %.*s\n", frames->sequence + 1,
                         (unsigned long long)round_down(pc), int(name.size()), name.data());
            return;
        }
        std::fprintf(stderr, "iUWPGuestPC %llx %.*s\n", (unsigned long long)pc,
                     int(name.size()), name.data());
    }

    DyldStartup* recorder = nullptr;
    template<bool profile, bool training = false>
    static void countBlock(uc_engine* uc, uint64_t pc, uint32_t bytes, void* data) noexcept {
        auto& engine = *static_cast<Engine*>(data);
        auto instructions = std::max(1u, bytes / 4);
        engine.finishBatch((1u << 16) | instructions);
        auto& left = engine.remainingInstructions;
        // Unicorn creates and joins a timeout thread on every timed start.
        // Reuse the mandatory block hook across all guest thread switches.
        if (!engine.blocksUntilClockCheck) {
            auto now = std::chrono::steady_clock::now();
            if (engine.closing() || now >= engine.deadline) {
                uc_emu_stop(uc);
                return;
            }
            // Only coalesce scans inside long stretches of guest code.
            // Syscalls and returns to the scheduler still check unconditionally.
            if (now >= engine.nextChildCheck) {
                if (engine.process.criticalChildExit()) {
                    uc_emu_stop(uc);
                    return;
                }
                engine.nextChildCheck = now + std::chrono::milliseconds(1);
                if (now >= engine.nextBootSample) {
                    engine.nextBootSample = now + std::chrono::seconds(5);
                    engine.recordBootSample();
                }
            }
            if (engine.process.isSuspended()) {
                // A peer can resume us before uc_emu_start returns.
                engine.stoppedForSuspend = true;
                uc_emu_stop(uc);
                return;
            }
            if constexpr (training) engine.recorder->sample(pc);
            if constexpr (profile) {
                if (now >= engine.nextSample) {
                    engine.nextSample = now + std::chrono::milliseconds(2);
                    engine.samplePC(pc);
                }
            }
            engine.blocksUntilClockCheck = 256;
        }
        --engine.blocksUntilClockCheck;
        // AArch64 instructions are four bytes. Charge a whole translated
        // block before entering it, even if a fault will interrupt it.
        if (instructions > left) {
            left = 0;
            uc_emu_stop(uc);
        } else if (engine.quantumLeft && engine.quantumLeft <= instructions) {
            engine.action = Switch::rotate;
            uc_emu_stop(uc);
        } else {
            left -= instructions;
            if (engine.quantumLeft) engine.quantumLeft -= instructions;
            engine.startBatch();
        }
    }

    void mapCache(uint64_t base, uint64_t length, Bytes data) {
        auto next = cache->base() + (slotCount - sharedSlots) * kPage;
        if (next + length > physicalEnd) {
            // Keep physical regions few even when hundreds of unrelated
            // framework pages are faulted in during the same launch.
            auto end = std::min(sharedFloor ? sharedFloor : cache->end(),
                                next + std::max<uint64_t>(length, 1 << 20));
            if (end < next + length) throw std::runtime_error("shared cache slot overflow");
            check(uc_mem_map(uc, physicalEnd, end - physicalEnd, UC_PROT_ALL));
            physicalEnd = end;
        }
        for (uint64_t off = 0; off < length; off += kPage) {
            auto index = (base + off) / kPage - cache->base() / kPage;
            auto& chunk = slots.at(index / chunkPages);
            if (!chunk) chunk = std::make_unique<SlotChunk>();
            auto& slot = (*chunk)[index % chunkPages];
            if (slot || slotCount >= UINT32_MAX) throw std::runtime_error("invalid shared cache slot");
            slot = uint32_t(++slotCount - sharedSlots);
        }
        if (!data.empty()) check(uc_mem_write(uc, next, data.data(), data.size()));
    }

    template<class F>
    void translate(uint64_t base, size_t length, F transfer) {
        if (!cache || !cache->overlaps(base, length)) return transfer(base, 0, length);
        for (size_t i = 0; i < length;) {
            auto page = round_down(base + i);
            auto offset = base + i - page;
            auto count = std::min<size_t>(kPage - offset, length - i);
            auto address = cache->overlaps(page, kPage) ? slotAddress(page) : page;
            transfer(address + offset, i, count);
            i += count;
        }
    }
    static constexpr uint64_t returnPC = kGuestLo - kPage;
    static constexpr uint64_t carry = 1ull << 29;

    uint64_t reg(int id) {
        uint64_t value = 0;
        check(uc_reg_read(uc, id, &value));
        return value;
    }
    void set(int id, uint64_t value) { check(uc_reg_write(uc, id, &value)); }

    // Read only already-mapped guest stack frames. Unwinding diagnostics
    // must neither fault in pages nor replace the original execution error.
    void traceStop() {
        auto pc = reg(UC_ARM64_REG_PC), lr = reg(UC_ARM64_REG_LR);
        auto sp = reg(UC_ARM64_REG_SP), fp = reg(UC_ARM64_REG_FP);
        for (int i = 0; i < 29; ++i)
            std::fprintf(stderr, "x%d=%llx%c", i, (unsigned long long)reg(UC_ARM64_REG_X0 + i),
                         i % 6 == 5 || i == 28 ? '\n' : ' ');
        std::fprintf(stderr, "stop pc=%llx lr=%llx thread=%zu sp=%llx fp=%llx\n",
            (unsigned long long)pc, (unsigned long long)lr, current + 1,
            (unsigned long long)sp, (unsigned long long)fp);
        constexpr uint64_t addressMask = (1ull << 47) - 1;
        for (unsigned depth = 0; depth < 32 && fp >= sp && fp - sp < (16u << 20); ++depth) {
            uint64_t pair[2];
            if ((fp & 15) || !range_in_guest(fp, sizeof pair) || (cache && cache->overlaps(fp, sizeof pair)) ||
                uc_mem_read(uc, fp, pair, sizeof pair) != UC_ERR_OK || !pair[1]) break;
            std::fprintf(stderr, "frame[%u]=%llx\n", depth, (unsigned long long)(pair[1] & addressMask));
            if (pair[0] <= fp) break;
            fp = pair[0];
        }
    }

    void interrupt(uint32_t code) {
        // A syscall can arm a quantum without returning from uc_emu_start.
        finishBatch();
        uint32_t instruction;
        if (code != 2) {
            auto pc = reg(UC_ARM64_REG_PC);
            read(pc, &instruction, sizeof instruction);
            // The guest's physical and virtual counters share the commpage
            // clock. There is no separate hypervisor counter offset.
            constexpr uint32_t cntfrq = 0xd53be000, cntpct = 0xd53be020, cntvct = 0xd53be040;
            auto mrs = instruction & ~31u;
            if (code == 1 && (mrs == cntfrq || mrs == cntpct || mrs == cntvct)) {
                unsigned rt = instruction & 31;
                if (rt != 31) {
                    int dest = rt == 30 ? UC_ARM64_REG_LR : rt == 29 ? UC_ARM64_REG_FP : UC_ARM64_REG_X0 + rt;
                    set(dest, mrs == cntfrq ? idroid::commpage::kFrequency : idroid::commpage::absolute_time());
                }
                set(UC_ARM64_REG_PC, pc + 4);
                return;
            }
            char message[160];
            std::snprintf(message, sizeof message,
                "unexpected ARM64 exception %u at 0x%llx (instruction 0x%08x, LR 0x%llx)",
                code, (unsigned long long)pc, instruction, (unsigned long long)reg(UC_ARM64_REG_LR));
            std::string context;
            if (cache) {
                try {
                    if (auto location = cache->codeLocation(pc)) {
                        char offset[24];
                        std::snprintf(offset, sizeof offset, "+0x%llx", (unsigned long long)location->offset);
                        context = " in ";
                        context.append(location->name).append(offset);
                    }
                } catch (const std::runtime_error&) {
                    // Invalid or incomplete cache metadata must preserve the original fault.
                }
            }
            // Unicorn reports AArch64 BRK as exception 7 at the instruction.
            if (code == 7 && (instruction & 0xffe0001fU) == 0xd4200000U)
                throw system_process::SignaledExit(system_process::GuestSignal::trap, true, message + context);
            throw std::runtime_error(message + context);
        }
        auto pc = reg(UC_ARM64_REG_PC) - 4;
        read(pc, &instruction, sizeof instruction);
        if (instruction != wsapple::abi::svc_instruction) throw std::runtime_error("expected Darwin svc #0x80");
        Args args{};
#if defined(__x86_64__) || defined(_M_X64)
        static_assert(std::tuple_size_v<Args> == 8);
        auto number = iuwp_svc_registers(uc, args.data());
#else
        auto number = int32_t(reg(UC_ARM64_REG_X16));
        // Both Mach clock traps take no arguments. Still run normal trap bookkeeping.
        if (number != -3 && number != -4) {
            // Read the entire Darwin argument bank in one Unicorn API call.
            // Some multiplexed traps consume more than the trace table lists.
            static constexpr int bank[] = {
                UC_ARM64_REG_X0, UC_ARM64_REG_X1, UC_ARM64_REG_X2, UC_ARM64_REG_X3,
                UC_ARM64_REG_X4, UC_ARM64_REG_X5, UC_ARM64_REG_X6, UC_ARM64_REG_X7
            };
            static_assert(std::size(bank) == std::tuple_size_v<Args>);
            void* values[std::size(bank)];
            for (size_t i = 0; i < args.size(); ++i) values[i] = &args[i];
            check(uc_reg_read_batch(uc, bank, values, int(args.size())));
        }
#endif
        if (cpuTiming.start) recordPhase(number, args);
        const auto sequence = frames ? frames->sequence : 0;
        const auto invokeStart = profileTraps ? ns() : 0;
        auto result = process.invoke(pc, number, args);
        if (firstBootClock && number == -3 && !result.error) {
            firstBootClock = false;
            std::fprintf(stderr, "metric-first-clock tick=%llu\n", (unsigned long long)result.value);
        }
        const auto renameEnd = profileProvider && number == idroid::gen::B_rename && !result.error ? ns() : 0;
        if (system_process::bufferedWorkerTrace) std::fflush(stderr);
        if (profileTraps) {
            const auto elapsed = ns() - invokeStart;
            // Bound counter storage even if the guest varies unknown traps.
            if (renameEnd) {
                const auto& r = process.renameTiming();
                std::fprintf(stderr, "\niUWPProviderRename source_us=%llu target_us=%llu commit_us=%llu "
                                     "cleanup_us=%llu flush_us=%llu\n", r.source, r.target, r.commit, r.cleanup,
                             (unsigned long long)((invokeStart + elapsed - renameEnd) / 1000));
            }
            auto& cost = bootTraps[number >= -256 && number <= 1024 ? number : INT32_MIN];
            ++cost.calls;
            cost.total += elapsed;
            cost.peak = std::max(cost.peak, elapsed);
        }
        if (frames && sequence == frames->sequence) {
            // A presentation straddles the interval boundary. Exclude those
            // calls from this diagnostic rather than charging a capture twice.
            const auto elapsed = ns() - cpuTiming.interruptStart;
            if (elapsed >= 1'000'000) {
                auto entry = Process::trapName(number);
                frames->log("\niNTLongTrap %llu %d %s %llu\n", sequence + 1,
                             number, entry.name ? entry.name : "trap", elapsed);
            }
        }
        setResult(result);
        if (process.waiting()) action = Switch::wait;
        else if (process.pthreadExited()) action = Switch::retire;
        else if (process.newPthread()) action = Switch::start;
        else if (process.workerReturned()) action = Switch::park;
        else if (process.suspended(current)) action = Switch::rotate;
        else if (!idle.empty() && process.workPending() && runnable(idle) != idle.end()) action = Switch::start;
        else if (process.wakePending()) action = Switch::rotate;
        else if (!quantumLeft && !idle.empty() && process.nextTimer() != std::chrono::steady_clock::time_point::max())
            quantumLeft = 65536;
        if (process.exited || action != Switch::none) check(uc_emu_stop(uc));
    }
    template<bool timing>
    static void onInterrupt(uc_engine* uc, uint32_t code, void* data) noexcept {
        auto self = static_cast<Engine*>(data);
        if constexpr (timing) self->cpuTiming.interruptStart = ns();
        try {
            self->interrupt(code);
        } catch (...) {
            self->failure = std::current_exception();
            uc_emu_stop(uc);
        }
        if constexpr (timing) {
            self->cpuTiming.interrupts += ns() - self->cpuTiming.interruptStart;
            self->cpuTiming.interruptStart = 0;
        }
    }
    static bool onFill(uc_engine* uc, uint64_t address, uc_mem_type type, uc_tlb_entry* entry, void* data) noexcept {
        auto self = static_cast<Engine*>(data);
        try {
            if (self->cpuTiming.start) ++self->cpuTiming.tlbFills;
            // UC_TLB_VIRTUAL replaces the ARM stage-1 walker. Reproduce
            // TBI0 for data in the lower address range, never for fetches.
            bool tagged = type != UC_MEM_FETCH && !(address & (1ull << 55)) && (address >> 56);
            if (tagged)
                address &= 0x00ffffffffffffffull;
            auto prot = type == UC_MEM_WRITE ? UC_PROT_WRITE : type == UC_MEM_FETCH ? UC_PROT_EXEC : UC_PROT_READ;
            auto page = round_down(address);
            bool shared = self->cache->overlaps(page, kPage);
            // Unicorn invalidates code via get_page_addr_code even on data
            // being unmapped. Identity fetches (including the end PC) use
            // the physical mapping's own execute protection.
            auto permissions = !shared && type == UC_MEM_FETCH ? std::nullopt :
                self->process.pageProtection(page, type == UC_MEM_READ, type == UC_MEM_WRITE);
            if (!shared && !permissions) {
                entry->paddr = address;
                entry->perms = prot;
                return true;
            }
            if (!permissions && self->process.pageIn(page, 0))
                permissions = self->process.pageProtection(page);
            if (!permissions || !(*permissions & prot))
                self->accessFault = AccessFault{address, permissions ? 2u : 1u};
            if (!permissions)
                check(type == UC_MEM_WRITE ? UC_ERR_WRITE_UNMAPPED :
                      type == UC_MEM_FETCH ? UC_ERR_FETCH_UNMAPPED : UC_ERR_READ_UNMAPPED);
            if (!(*permissions & prot))
                check(type == UC_MEM_WRITE ? UC_ERR_WRITE_PROT :
                      type == UC_MEM_FETCH ? UC_ERR_FETCH_PROT : UC_ERR_READ_PROT);
            entry->paddr = shared ? self->slotAddress(page) + address - page : address;
            // A refill replaces the previous entry. Keep all current rights
            // so a store on the stack does not evict its read translation.
            entry->perms = uc_prot(tagged ? *permissions & ~UC_PROT_EXEC : *permissions);
            return true;
        } catch (...) {
            if (self->trace)
                std::fprintf(stderr, "translation fault address=%llx access=%s\n",
                    (unsigned long long)address, type == UC_MEM_WRITE ? "write" :
                    type == UC_MEM_FETCH ? "fetch" : "read");
            self->failure = std::current_exception();
            uc_emu_stop(uc);
            return false;
        }
    }

public:
    Engine() { check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc)); }
    ~Engine() override {
        uc_close(uc);
#if defined(__x86_64__) || defined(_M_X64)
        if (allowAhead && cpuTiming.start)
            std::fprintf(stderr, "iNTLookahead offered=%llu accepted=%llu instructions=%llu\n",
                         previews, accepted, previewInstructions);
        if (allowParallel && cpuTiming.start)
            std::fprintf(stderr, "iNTParallel completed=%llu rejected=%llu instructions=%llu writes=%llu\n",
                         parallel.completed, parallel.rejected, parallel.executed, parallel.writes);
        if (bodies && (trace || system_process::bootMetrics()))
            std::fprintf(stderr, "native-bodies published=%llu reused=%llu\n", nativeStats[0], nativeStats[1]);
        if ((peerViews[0] || peerViews[1]) && (trace || system_process::bootMetrics()))
            std::fprintf(stderr, "native-producers slot=%u hits0=%llu hits1=%llu\n",
                         producerSlot, peerStats[0], peerStats[1]);
#endif
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    bool hasThreadPointer() const override { return true; }
    bool supportsPthreads() const override { return true; }
    bool threadState(size_t index, ArmThreadState64& state) override {
        auto& saved = contexts.at(index);
        if (index != current && !saved.cpu) return false;
        auto readReg = [&](int id) -> uint64_t {
            if (index == current) return reg(id);
            uint64_t value = 0;
            check(uc_context_reg_read(saved.cpu.get(), id, &value));
            return value;
        };
        for (int i = 0; i < 29; ++i) state.x[i] = readReg(UC_ARM64_REG_X0 + i);
        state.fp = readReg(UC_ARM64_REG_FP);
        state.lr = readReg(UC_ARM64_REG_LR);
        state.sp = readReg(UC_ARM64_REG_SP);
        state.pc = readReg(UC_ARM64_REG_PC);
        state.cpsr = uint32_t(readReg(UC_ARM64_REG_NZCV));
        state.flags = 0;
        // A completed wait has a pending syscall result until resume().
        if (index != current && saved.resumed) {
            state.x[0] = saved.resumed->value;
            if (saved.resumed->second) state.x[1] = *saved.resumed->second;
            state.cpsr = (state.cpsr & ~carry) | (saved.resumed->error ? carry : 0);
        }
        return true;
    }
    bool supportsChildWait() const override { return true; }
    bool canMapGuestCode() const override { return true; }
    bool supportsSharedFiles() const override { return true; }
    void mapShared(uint64_t base, uint64_t length, unsigned prot, void* view) override {
        check(uc_mem_map_ptr(uc, base, length, prot, view));
    }
    bool canPageIn() const override { return cache != nullptr; }
    bool canFaultAnonymous() const override { return cache != nullptr; }
    void rearmWrite(uint64_t page) override { iuwp_rearm_write(uc, page, kPage); }
    bool mapImmutableCachePage(uint64_t page) override {
        if (!sharedFloor) return false;
        auto range = cache->immutableRange(page);
        if (!range) return false;
        auto [it, fresh] = cacheViews.try_emplace(range->address);
        auto& entry = it->second;
        if (fresh) {
            // Keep physical addresses inside the reserved cache interval.
            // Private slots grow upward, file views grow downward. Leave
            // enough space for the entire private resident budget.
            if (range->length > sharedFloor - cache->base() ||
                sharedFloor - range->length < std::max(physicalEnd, cache->base() + (512ull << 20)))
                return false;
            auto reader = ReOpenFile(range->file, GENERIC_READ, FILE_SHARE_READ, 0);
            if (reader == INVALID_HANDLE_VALUE) return false;
            system_process::Handle locked(reader);
            system_process::Handle section(CreateFileMappingW(reader, nullptr, PAGE_READONLY, 0, 0, nullptr));
            if (!section) return false;
            SYSTEM_INFO info{};
            GetSystemInfo(&info);
            auto adjust = range->offset % info.dwAllocationGranularity;
            auto offset = range->offset - adjust;
            auto raw = MapViewOfFile(section.get(), FILE_MAP_READ, DWORD(offset >> 32),
                                     DWORD(offset), range->length + adjust);
            system_process::View view(raw);
            if (!view) return false;
            auto physical = sharedFloor - range->length;
            auto bytes = static_cast<uint8_t*>(raw) + adjust;
            if (uc_mem_map_ptr(uc, physical, range->length, range->protection, bytes) != UC_ERR_OK)
                return false;
            entry = {std::move(locked), std::move(view), physical};
            sharedFloor = physical;
        }
        if (!entry.view) return false;
        // Only faulted virtual pages become accessible. The virtual TLB
        // still checks the current guest protections on every refill.
        auto index = (page - cache->base()) / kPage;
        auto& chunk = slots.at(index / chunkPages);
        if (!chunk) chunk = std::make_unique<SlotChunk>();
        auto& slot = (*chunk)[index % chunkPages];
        if (slot) throw std::runtime_error("duplicate shared cache slot");
        slot = uint32_t((entry.physical + (page - range->address) - cache->base()) / kPage + 1);
        ++slotCount;
        ++sharedSlots;
        if (trace && (sharedSlots == 1 || sharedSlots % 512 == 0))
            std::fprintf(stderr, "\nboot-dyld shared_pages=%zu total_pages=%zu\n", sharedSlots, slotCount);
        return true;
    }
    void threadPointer(uint64_t value) override { set(UC_ARM64_REG_TPIDRRO_EL0, value); }

    void map(uint64_t base, uint64_t length, unsigned prot, Bytes data) override {
        if (!wsapple::abi::valid_pages(base, length, idroid::vm::guest_hi(), prot, wsapple::abi::PROT_ALL)
            || data.size() > length)
            throw std::runtime_error("invalid guest page mapping");
        if (cache && cache->overlaps(base, length)) return mapCache(base, length, data);
        check(uc_mem_map(uc, base, length, prot));
        if (!data.empty()) write(base, data.data(), data.size());
    }
    void unmap(uint64_t base, uint64_t length) override {
#if defined(__x86_64__) || defined(_M_X64)
        if (cache) return check(iuwp_paged_unmap(uc, base, length));
#endif
        check(uc_mem_unmap(uc, base, length));
        if (cache) check(uc_ctl_flush_tlb(uc));
    }
    void protect(uint64_t base, uint64_t length, unsigned prot) override {
        if (cache && cache->overlaps(base, length)) {
            for (auto p = base; p < base + length; p += kPage) {
                if (!cache->overlaps(p, kPage)) {
                    check(uc_mem_protect(uc, p, kPage, prot));
                } else if (!(prot & UC_PROT_EXEC) && (process.pageProtection(p).value_or(0) & UC_PROT_EXEC)) {
                    // Invalidate while the old mapping is still executable.
                    // Consecutive guest pages may occupy unrelated RAM slots.
                    check(uc_ctl_remove_cache(uc, p, p + kPage));
                }
            }
        } else {
#if defined(__x86_64__) || defined(_M_X64)
            if (cache) return check(iuwp_paged_protect(uc, base, length, prot));
#endif
            check(uc_mem_protect(uc, base, length, prot));
        }
        if (cache) check(uc_ctl_flush_tlb(uc));
    }
    void read(uint64_t base, void* data, size_t length) override {
        translate(base, length, [&](uint64_t address, size_t off, size_t count) {
            check(uc_mem_read(uc, address, static_cast<uint8_t*>(data) + off, count));
        });
    }
    void write(uint64_t base, const void* data, size_t length) override {
        translate(base, length, [&](uint64_t address, size_t off, size_t count) {
            if (sharedFloor && address >= sharedFloor && address < cache->end())
                throw std::runtime_error("write to immutable shared cache");
            check(uc_mem_write(uc, address, static_cast<const uint8_t*>(data) + off, count));
        });
    }

    int execute(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths,
                std::vector<uint8_t>* disposable) {
        const auto engineStart = std::chrono::steady_clock::now();
        trace = image.trace;
        // A policy launch can add code hooks after loading. Do not generate
        // blocks before its registration adapter has verified the image.
        auto startup = paths.servicePolicy.empty() ? DyldStartup::open(image, file, uc, returnPC) : nullptr;
        const auto timeSetting = std::getenv("IUWP_PROFILE_TRANSLATION");
        const auto dispatchSetting = std::getenv("IUWP_PROFILE_DISPATCH");
        cpuTiming.profileDispatch = dispatchSetting && std::string_view(dispatchSetting) == "1";
        const auto frameSetting = std::getenv("IUWP_PROFILE_FRAMES");
        profileAllFrames = frameSetting && std::string_view(frameSetting) == "all";
        const bool frameTiming = paths.present && frameSetting &&
                                 (profileAllFrames || std::string_view(frameSetting) == "1");
        if (PhaseProfile::requested()) phases = std::make_unique<PhaseProfile>();
        const bool timed = phases || frameTiming || cpuTiming.profileDispatch || (timeSetting && std::string_view(timeSetting) == "1");
        if (timed) cpuTiming.start = ns();
        const bool metrics = (paths.init || paths.systemPid) && system_process::bootMetrics();
        firstBootClock = metrics;
        profileLsd = timed && (trace || metrics) && paths.systemService && paths.signing.identifier == "com.apple.lsd";
        // Time the RPC providers that block the first application map. Keep
        // the pinned boot profile and uninstrumented launches unchanged.
        const auto& identifier = paths.signing.identifier;
        profileProvider = timed && trace && paths.systemService && paths.systemChildren &&
                          paths.systemChildren->limit() > 64 &&
                          (identifier == "com.apple.cfprefsd" || identifier == "com.apple.installd" ||
                           identifier == "com.apple.iconservicesagent" || identifier == "com.apple.containermanagerd" ||
                           identifier == "com.apple.containermanagerd_system");
        profileTraps = timed && trace && (paths.init || profileLsd || profileProvider);
        if (timed && (trace || metrics) && (paths.init || paths.systemPid))
            nextBootSample = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        // Hundreds of independent daemon CPUs can retain translated code
        // concurrently. Bound the disposable host cache before CPU init.
        // Keep the baseline, launchd, apps and the display path unchanged.
        if (paths.systemChildren && paths.systemChildren->limit() > 64 && paths.systemParent == 1 &&
            paths.systemService && !paths.systemApplication && !paths.foregroundApplication &&
            paths.signing.identifier != "com.apple.springboard" &&
            paths.signing.identifier != "com.apple.backboardd" &&
            paths.signing.identifier != "com.apple.runningboardd") {
            // A cold LaunchServices scan visits all application bundles in
            // one process. Give that translator room for the shared paths
            // through the bundle parsers without growing every daemon.
            const unsigned mib = paths.signing.identifier == "com.apple.lsd" ? 128 : 32;
            check(uc_ctl_set_tcg_buffer_size(uc, mib << 20));
#if defined(__x86_64__) || defined(_M_X64)
            iuwp_use_daemon_jit(uc);
            smallDaemonCache = true;
#endif
            if (trace) std::fprintf(stderr, "boot-daemon-tcg pid=%u limit_mib=%u\n", paths.systemPid, mib);
        }
        // Set the translation granule before Unicorn initializes its CPU.
        // Each mapping, cache slot and protection boundary is a Darwin page.
        if (image.cache) check(uc_ctl_set_page_size(uc, uint32_t(kPage)));
        if (image.auth) static_cast<UnicornAuth&>(*image.auth).configure(uc);
        cache = image.cache.get();
        uc_hook fill;
        if (cache) {
            physicalEnd = cache->base();
            if (paths.systemChildren && paths.systemChildren->limit() > 64 && paths.systemParent == 1 &&
                (cache->end() - cache->base()) / kPage <= UINT32_MAX && !(cache->end() % kPage))
                sharedFloor = cache->end();
            const auto lastPage = (cache->end() - 1) / kPage;
            slots.resize((lastPage - cache->base() / kPage) / chunkPages + 1);
            check(uc_ctl_tlb_mode(uc, UC_TLB_VIRTUAL));
            check(uc_hook_add(uc, &fill, UC_HOOK_TLB_FILL, reinterpret_cast<void*>(onFill),
                              this, 1, 0));
        }
        cancelled = paths.cancelled;
        uc_hook hook;
        auto interrupt = timed ? onInterrupt<true> : onInterrupt<false>;
        uc_hook invalid;
        check(uc_hook_add(uc, &invalid, UC_HOOK_MEM_INVALID, reinterpret_cast<void*>(invalidAccess), this, 1, 0));
        check(uc_hook_add(uc, &hook, UC_HOOK_INTR, reinterpret_cast<void*>(interrupt), this, 1, 0));
        using namespace std::chrono;
        bool system = image.viaDyld && cache;
        // This worker owns the engine and starts it without a Unicorn timeout.
        // External stop requests are polled at block entry.
        counter = iuwp_attach_budget(uc, seed, cache ? cache->base() : 0, cache ? cache->end() : 0, true);
#if defined(__x86_64__) || defined(_M_X64)
        // onFill maps all non-dyld addresses to RAM at the same address,
        // stripping TBI0 tags for data. MMIO engines cannot opt into this.
        if (cache) iuwp_enable_identity_ram(uc);
        attachBodies(paths);
#endif
        if (timed) iuwp_translation_stats(uc, cpuTiming.translation);
        if (cpuTiming.profileDispatch) iuwp_dispatch_stats(uc, cpuTiming.dispatch);
        auto setting = std::getenv("IUWP_PROFILE_GUEST");
        bool profile = phases || frameTiming || (setting && std::string_view(setting) == "1");
        if (startup && startup->training()) recorder = startup.get();
        auto callback = profile ? countBlock<true> : countBlock<false>;
        if (recorder) callback = profile ? countBlock<true, true> : countBlock<false, true>;
        iuwp_bind_poll(uc, callback, this);
        const auto loadStart = std::chrono::steady_clock::now();
        auto prewarm = startup && startup->replaying() ? startup.get() : nullptr;
        if (frameTiming) loadProfiled(image, file, args, paths, prewarm);
        else process.load(image, file, args, paths, 0, prewarm);
        if (timed && (trace || metrics)) system_process::workerLoad.report(paths, engineStart, loadStart);
        process.profileRenames(profileProvider);
        const auto role = process.bootRole();
        system_process::BootThreadPriority bootPriority(role, trace);
        system_process::BootCpuPlacement placement(process.bootCpuHeadroomEnabled(), role,
                                                   paths.signing.serviceProxy, trace);
        // Unicorn copied every segment. Shared cache faults use separate
        // file handles, and a later exec prepares its own replacement.
        if (disposable && disposable->data() == file.data() && disposable->size() == file.size()) {
            if (trace) std::fprintf(stderr, "boot-image-release pid=%u bytes=%zu capacity=%zu\n",
                                    paths.systemPid, file.size(), disposable->capacity());
            file = {};
            std::vector<uint8_t>().swap(*disposable);
        }
        if (profile && cache) imageStarts = cache->imageStarts();
        std::unique_ptr<LaunchdXpc<Process>> registration;
        if (process.prepareRegistration(image.header))
            registration = std::make_unique<LaunchdXpc<Process>>(uc, image.header);
#if defined(__x86_64__) || defined(_M_X64)
        configureWorkers(paths, registration || recorder || profile || trace,
                         std::getenv("IUWP_CPU_LOOKAHEAD"));
#endif
        initial.save(uc);
        for (size_t index = 1; index < process.workerEnd(); ++index) idle.push_back(index);
        // A window or a supervising Job owns the worker lifetime. Explicit
        // limits stay absolute even across waits, input and thread switches.
        const bool managed = paths.interactive || paths.supervised;
        deadline = managed ? steady_clock::time_point::max() : steady_clock::now() + seconds(system ? 15 : 5);
        if (paths.timeoutMs) deadline = steady_clock::now() + milliseconds(paths.timeoutMs);
        if (managed) remainingInstructions = UINT64_MAX;
        if (paths.instructionLimit) remainingInstructions = paths.instructionLimit;
        if (paths.execBudget && paths.execBudget->deadline != steady_clock::time_point{}) {
            deadline = paths.execBudget->deadline;
            remainingInstructions = paths.execBudget->remaining;
            if (!remainingInstructions) throw std::runtime_error("guest exceeded execution budget");
        }
        imageBudget = remainingInstructions;
        process.limitSynchronousWaits(deadline);
        for (size_t i = 0; i <= image.initializers.size(); ++i) {
            set(UC_ARM64_REG_SP, process.sp);
            if (!image.viaDyld) {
                set(UC_ARM64_REG_LR, returnPC);
                set(UC_ARM64_REG_X0, args.size());
                set(UC_ARM64_REG_X1, process.argv);
                set(UC_ARM64_REG_X2, process.envp);
                set(UC_ARM64_REG_X3, process.apple);
            }
            auto pc = i == image.initializers.size() ? image.entry : image.initializers[i];
            if (!managed && !system && !paths.instructionLimit) remainingInstructions = 10'000'000;
            while (true) {
                if (closing()) return 0;
                while (process.isSuspended()) {
                    if (closing()) return 0;
                    process.waitWhileSuspended(deadline, bool(cancelled));
                }
                if (closing()) return 0;
                if (steady_clock::now() >= deadline) throw std::runtime_error("guest reached execution deadline");
                if (timed) cpuTiming.emuStart = ns();
                accessFault.reset();
                auto result = uc_emu_start(uc, pc, returnPC, 0, 0);
                if (timed) {
                    cpuTiming.emu += ns() - cpuTiming.emuStart;
                    cpuTiming.emuStart = 0;
                }
                finishBatch();
                if (closing()) return 0;
                if (trace && (failure || result != UC_ERR_OK)) traceStop();
                if (accessFault && (failure || result != UC_ERR_OK) && action == Switch::none && !process.exited) {
                    auto original = failure ? failure : std::make_exception_ptr(std::runtime_error(uc_strerror(result)));
                    if (process.badAccess(accessFault->code, accessFault->address, original)) {
                        failure = {};
                        result = UC_ERR_OK;
                        action = Switch::wait;
                    }
                }
                if (failure) std::rethrow_exception(failure);
                if (auto fatal = process.criticalChildExit()) throw fatal->failure();
                check(result);
                if (steady_clock::now() >= deadline) throw std::runtime_error("guest reached execution deadline");
                if (std::exchange(stoppedForSuspend, false) && !process.exited && action == Switch::none) {
                    pc = reg(UC_ARM64_REG_PC);
                    continue;
                }
                if (registration && registration->pending() && !process.exited && action == Switch::none) {
                    if (registration->resume(process, current, pc)) registration.reset();
                    continue;
                }
                if (process.exited || action == Switch::none) break;
                const auto begin = timed ? ns() : 0;
                pc = schedule();
                if (timed) cpuTiming.scheduler += ns() - begin;
            }
            if (trace && system) std::fprintf(stderr, "cache_pages=%zu instructions_left=%llu\n",
                slotCount, (unsigned long long)remainingInstructions);
            if (process.exited) {
                if (paths.execBudget) *paths.execBudget = {deadline, remainingInstructions};
                return process.status;
            }
            if (current || reg(UC_ARM64_REG_PC) != returnPC)
                throw std::runtime_error(remainingInstructions ? "guest stopped unexpectedly" :
                                                                "guest exceeded execution budget");
        }
        return int(reg(UC_ARM64_REG_X0) & 255);
    }
};
} // namespace

std::shared_ptr<PointerAuth> makeAuth(bool abi) { return std::make_shared<UnicornAuth>(abi); }

int run(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths,
        std::vector<uint8_t>* disposable) {
#if defined(__aarch64__) && defined(_WIN32)
    const char* reason = translationReason(image, paths);
    if (paths.backend != Backend::translated && !reason)
        return runNative(image, file, args, paths);
#else
    const char* reason = "native execution requires Windows ARM64";
#endif
    if (paths.backend == Backend::native) throw std::runtime_error(reason);
    if (image.trace) std::fprintf(stderr, "backend=translated (%s)\n",
                                  paths.backend == Backend::translated ? "requested" : reason);
    return Engine{}.execute(image, file, args, paths, disposable);
}
} // namespace iuwp

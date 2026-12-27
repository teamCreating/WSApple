#include "runtime/backend.hpp"
#include "darwin/process.hpp"
#include "execution/windows_memory.hpp"
#include "execution/dispatch.hpp"
#include "execution/native_auth.hpp"
#include "execution/pauth.hpp"
#include <exception>
#include <atomic>

namespace iuwp {
namespace {
// Windows and Darwin both reserve x18. Keep all guest fibers on a private NT
// thread and give each one its own Windows-managed stack and exception context.
struct Native {
    WindowsMemory memory;
    Process process;
    const Image& initialImage;
    Bytes initialFile;
    std::span<const std::string> arguments;
    const Mounts& mounts;
    uint64_t entry;
    bool viaDyld;
    NativeAuth* auth;
    bool finished = false;
    std::span<const uint64_t> initializers;
    size_t argc;
    const std::function<bool()>& cancelled;
    std::exception_ptr failure;
    static thread_local Native* current;

    Native(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths)
        : memory(image), process(memory), initialImage(image), initialFile(file), arguments(args), mounts(paths),
          entry(image.entry), viaDyld(image.viaDyld),
          auth(dynamic_cast<NativeAuth*>(image.auth.get())), initializers(image.initializers),
          argc(args.size()), cancelled(paths.cancelled), stackSize(image.stack), trace(image.trace) {
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageMask = ~(uint64_t(info.dwPageSize) - 1);
    }

    // NT faults on tagged data addresses. Replay one base-relative A64
    // memory operation with the tag removed, then preserve its writeback.
    uint32_t* replay = nullptr;
    uint64_t resume = 0, tag = 0;
    unsigned restore = 31;
    ~Native() { if (replay) VirtualFree(replay, 0, MEM_RELEASE); }

    bool taggedAccess(CONTEXT& ctx, uint64_t address, unsigned access) {
        constexpr uint64_t mask = 0x00ffffffffffffffull;
        if (access == 8 || !(address >> 56) || (address & (1ull << 55))) return false;
        uint32_t op = *reinterpret_cast<const uint32_t*>(ctx.Pc);
        bool pair = (op & 0x3a000000) == 0x28000000;
        bool single = (op & 0x3a000000) == 0x38000000;
        unsigned rn = (op >> 5) & 31;
        if ((!pair && !single) || rn == 31 || rn == 18 || (ctx.X[rn] >> 56) != (address >> 56))
            return false;
        auto plain = address & mask;
        if (!(process.pageProtection(plain).value_or(0) & (access == 1 ? 2 : 1)) &&
            !process.pageIn(plain, access == 1 ? 2 : 1)) return false;
        if (!replay) {
            replay = static_cast<uint32_t*>(VirtualAlloc(nullptr, 8, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
            winCheck(replay != nullptr, "allocate tagged access replay");
        }
        DWORD old;
        winCheck(VirtualProtect(replay, 8, PAGE_READWRITE, &old), "prepare tagged access replay");
        replay[0] = op;
        replay[1] = 0;
        winCheck(VirtualProtect(replay, 8, PAGE_EXECUTE_READ, &old), "seal tagged access replay");
        FlushInstructionCache(GetCurrentProcess(), replay, 8);
        bool loads = pair ? (op & (1u << 22)) != 0 : (op & (3u << 22)) != 0;
        bool replaces = loads && !(op & (1u << 26)) &&
            ((op & 31) == rn || (pair && ((op >> 10) & 31) == rn));
        restore = replaces ? 31 : rn;
        tag = address & ~mask;
        ctx.X[rn] &= mask;
        resume = ctx.Pc + 4;
        ctx.Pc = reinterpret_cast<uint64_t>(replay);
        return true;
    }

    static LONG CALLBACK onException(EXCEPTION_POINTERS* info) noexcept {
        auto self = current;
        auto& ctx = *info->ContextRecord;
        if (!self || self->finished) return EXCEPTION_CONTINUE_SEARCH;
        auto& fault = *info->ExceptionRecord;
        if (self->resume && ctx.Pc == reinterpret_cast<uint64_t>(self->replay + 1) &&
            fault.ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION) {
            if (self->restore != 31) ctx.X[self->restore] |= self->tag;
            ctx.Pc = self->resume;
            self->resume = 0;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
        bool guest = idroid::vm::in_guest(ctx.Pc);
        try {
            if (fault.ExceptionCode == EXCEPTION_GUARD_PAGE) {
                // A guard belongs to a host page. ARM64 may resume at a
                // different instruction or read the page as literal data.
                auto page = self->guarded.load();
                auto address = fault.NumberParameters >= 2 ? fault.ExceptionInformation[1] : ctx.Pc;
                if (!page || (address & self->pageMask) != page) return EXCEPTION_CONTINUE_SEARCH;
                self->guarded.store(0);
                if (!guest) return EXCEPTION_CONTINUE_EXECUTION;
                self->memory.stacks[self->active].low = ctx.Sp;
                self->action = Action::resume;
                self->switchOut(ctx);
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            if (!guest) return EXCEPTION_CONTINUE_SEARCH;
            if (fault.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && fault.NumberParameters >= 2) {
                const auto access = fault.ExceptionInformation[0];
                const auto address = fault.ExceptionInformation[1];
                if (self->taggedAccess(ctx, address, unsigned(access)) ||
                    self->process.pageIn(address, access == 8 ? 4 : access == 1 ? 2 : 1))
                    return EXCEPTION_CONTINUE_EXECUTION;
            }
            if (fault.ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION &&
                self->memory.readSystemRegister(ctx.Pc, ctx.X)) {
                ctx.Pc += 4;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            if (fault.ExceptionCode == EXCEPTION_ILLEGAL_INSTRUCTION && self->auth) {
                auto site = self->memory.authSites.find(ctx.Pc);
                if (site != self->memory.authSites.end() &&
                    executeAuth(*self->auth, site->second, ctx.X, ctx.Sp, ctx.Pc, self->process, self->memory))
                    return EXCEPTION_CONTINUE_EXECUTION;
            }
            if (fault.ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION || !self->memory.supervisorCalls.contains(ctx.Pc) ||
                self->memory.supervisorCalls.at(ctx.Pc) != wsapple::abi::svc_instruction) {
                if (fault.ExceptionCode != EXCEPTION_ILLEGAL_INSTRUCTION &&
                    fault.ExceptionCode != EXCEPTION_ACCESS_VIOLATION && fault.ExceptionCode != EXCEPTION_BREAKPOINT)
                    return EXCEPTION_CONTINUE_SEARCH;
                char message[256];
                std::snprintf(message, sizeof message,
                    "native guest exception %08lx pc=%llx lr=%llx sp=%llx address=%llx",
                    fault.ExceptionCode, ctx.Pc, ctx.Lr, ctx.Sp,
                    fault.NumberParameters >= 2 ? fault.ExceptionInformation[1] : 0ull);
                if (self->process.pageProtection(ctx.Pc).value_or(0) & 4)
                    std::fprintf(stderr, "instruction=%08x thread=%zu x0=%llx x1=%llx\n",
                        *reinterpret_cast<uint32_t*>(ctx.Pc), self->active, ctx.X0, ctx.X1);
                throw std::runtime_error(message);
            }
            if (self->cancelled && self->cancelled()) {
                return self->finish(ctx, 0);
            }
            Args args{};
            std::copy_n(ctx.X, args.size(), args.begin());
            self->memory.stacks[self->active].low = ctx.Sp;
            self->memory.stacks[self->active].context = &ctx;
            auto result = self->process.invoke(ctx.Pc, int32_t(ctx.X16), args);
            if (!self->process.exited) {
                setResult(ctx, result);
                ctx.Pc += 4;
                self->yield(ctx);
                self->memory.stacks[self->active].context = nullptr;
                return EXCEPTION_CONTINUE_EXECUTION;
            }
        } catch (...) {
            self->failure = std::current_exception();
        }
        return self->finish(ctx, self->process.status);
    }

    LONG finish(CONTEXT&, DWORD status) {
        finished = true;
        this->status = status;
        SwitchToFiber(scheduler);
        return EXCEPTION_CONTINUE_EXECUTION;
    }

    struct Fiber {
        void* handle = nullptr;
        CONTEXT* context = nullptr;
        uint64_t synchronization = 0;
    };
    std::vector<Fiber> threads;
    std::deque<size_t> ready, idle;
    size_t active = 0;
    void* scheduler = nullptr;
    uint64_t stackSize;
    DWORD status = 0;
    Process::Upcall call{};
    bool trace;
    enum class Action { resume, park, retire, wait } action = Action::resume;

    static void setResult(CONTEXT& ctx, Result result) {
        ctx.X0 = result.value;
        if (result.second) ctx.X1 = *result.second;
        constexpr DWORD carry = 1u << 29;
        ctx.Cpsr = (ctx.Cpsr & ~carry) | (result.error ? carry : 0);
    }

    void yield(CONTEXT& ctx) {
        if (process.waiting()) action = Action::wait;
        else if (process.pthreadExited()) action = Action::retire;
        else if (process.workerReturned()) action = Action::park;
        else {
            if (!process.newPthread() && !process.suspended(active) && !process.wakePending() &&
                ready.empty() && (idle.empty() || !process.workPending()) &&
                process.nextTimer() > std::chrono::steady_clock::now()) return;
            action = Action::resume;
        }
        switchOut(ctx);
    }

    void switchOut(CONTEXT& ctx) {
        auto& fiber = threads.at(active);
        memory.stacks[active].context = &ctx;
        fiber.context = &ctx;
        fiber.synchronization = process.synchronization();
        SwitchToFiber(scheduler);
        fiber.context = nullptr;
        memory.stacks[active].context = nullptr;
    }

    uint64_t pageMask = 0, observed = 0;
    std::atomic<uint64_t> quantum{0};
    std::atomic<uint64_t> guarded{0};

    // The host waiter periodically samples only our own execution thread.
    // A one-shot instruction fetch fault transfers control on its current
    // fiber. The resumed instruction retains its original PC and NZCV.
    void requestSlice(HANDLE thread) noexcept {
        auto currentQuantum = quantum.load(std::memory_order_relaxed);
        bool stalled = currentQuantum && currentQuantum == observed;
        observed = currentQuantum;
        if (!stalled || guarded.load()) return;
        CONTEXT sample{};
        sample.ContextFlags = CONTEXT_CONTROL;
        if (SuspendThread(thread) == DWORD(-1)) return;
        // No allocation or application locks while the execution thread is stopped.
        if (GetThreadContext(thread, &sample) && idroid::vm::in_guest(sample.Pc)) {
            auto pc = reinterpret_cast<void*>(sample.Pc);
            MEMORY_BASIC_INFORMATION region{};
            DWORD prior;
            if (VirtualQuery(pc, &region, sizeof region) && region.Type == MEM_PRIVATE &&
                region.Protect == PAGE_EXECUTE_READ &&
                VirtualProtect(pc, 4, PAGE_EXECUTE_READ | PAGE_GUARD, &prior))
                guarded.store(sample.Pc & pageMask);
        }
        ResumeThread(thread);
    }

    void schedule() {
        using Clock = std::chrono::steady_clock;
        auto runnable = [&](auto& queue) {
            return std::find_if(queue.begin(), queue.end(), [&](size_t i) { return !process.suspended(i); });
        };
        auto& last = threads.at(active);
        if (action == Action::park || action == Action::retire) {
            if (!active) throw std::runtime_error("cannot retire the main guest thread");
            if (action == Action::park) idle.push_front(active);
            DeleteFiber(last.handle);
            last = {};
            memory.stacks[active] = {};
        }
        bool requeue = action == Action::resume;
        for (;;) {
            auto next = process.pollWaits([&](size_t index, Result result) {
                auto& blocked = threads.at(index);
                if (!blocked.context) throw std::runtime_error("completion without guest wait");
                setResult(*blocked.context, result);
                if (trace) std::fprintf(stderr, "resumed thread=%zu -> %s%llx\n", index + 1,
                    result.error ? "errno " : "", result.value);
                ready.push_back(index);
            });
            if (requeue) ready.push_back(active);
            requeue = false;
            auto worker = runnable(idle);
            auto pthread = process.newPthread();
            if (pthread || (worker != idle.end() && process.workPending())) {
                if (pthread) active = pthread;
                else {
                    active = *worker;
                    idle.erase(worker);
                }
                process.switchThread(active);
                call = pthread ? process.startPthread() : process.startWorker();
                if (trace && pthread) std::fprintf(stderr, "pthread=%zu port=%llx\n", active, call.args[1]);
                if (trace && !pthread) std::fprintf(stderr, "worker=%zu flags=%llx events=%llu\n",
                    active, call.args[4], call.args[5]);
                createFiber();
                return;
            }
            auto it = runnable(ready);
            if (it != ready.end()) {
                active = *it;
                ready.erase(it);
                process.switchThread(active);
                auto& saved = threads.at(active);
                if (saved.synchronization != process.synchronization())
                    saved.context->Pc = process.restartPC(saved.context->Pc);
                return;
            }
            if (cancelled && cancelled()) { finished = true; return; }
            process.waitForEvent(std::min(next, process.nextTimer()), Clock::time_point::max(), bool(cancelled));
        }
    }

    void createFiber() {
        auto& fiber = threads.at(active);
        // Darwin does not use the Windows stack probe ABI. A large frame
        // may skip the NT guard page entirely. Commit the guest stack up
        // front and retain extra space for host exception dispatch.
        constexpr size_t handlerSpace = 256 * 1024;
        auto committed = stackSize + handlerSpace;
        fiber.handle = CreateFiberEx(committed, committed + handlerSpace, FIBER_FLAG_FLOAT_SWITCH, enter, this);
        winCheck(fiber.handle != nullptr, "create Darwin thread fiber");
    }

    static DWORD WINAPI start(void* data) {
        current = static_cast<Native*>(data);
        auto& n = *current;
        try {
            n.scheduler = ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH);
            winCheck(n.scheduler != nullptr, "initialize Darwin scheduler");
            n.threads.resize(n.process.threadLimit());
            n.memory.stacks.resize(n.threads.size());
            for (size_t i = 1; i < n.process.workerEnd(); ++i) n.idle.push_back(i);
            n.createFiber();
            uint64_t turn = 0;
            while (!n.finished) {
                auto& fiber = n.threads.at(n.active);
                n.quantum.store(n.ready.empty() ? 0 : ++turn, std::memory_order_relaxed);
                SwitchToFiber(fiber.handle);
                if (!n.finished) n.schedule();
            }
        } catch (...) { n.failure = std::current_exception(); }
        for (auto& fiber : n.threads) if (fiber.handle) DeleteFiber(fiber.handle);
        if (n.scheduler) ConvertFiberToThread();
        current = nullptr;
        return n.status;
    }

    static void WINAPI enter(void* data) {
        auto& n = *static_cast<Native*>(data);
        n.memory.stacks[n.active].high = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
        if (n.active) {
            using Start = void (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
            auto args = n.call.args;
            reinterpret_cast<Start>(n.call.pc)(args[0], args[1], args[2], args[3], args[4], args[5]);
            n.failure = std::make_exception_ptr(std::runtime_error("guest upcall returned"));
            n.finished = true;
            SwitchToFiber(n.scheduler);
            return;
        }
        try {
            n.process.load(n.initialImage, n.initialFile, n.arguments, n.mounts, n.memory.stacks[0].high);
        } catch (...) {
            n.failure = std::current_exception();
            n.finished = true;
            SwitchToFiber(n.scheduler);
            return;
        }
        if (n.viaDyld) {
            // Keep the Windows thread's stack bounds and guard pages intact.
            // dyld consumes the kernel argument vector directly at the initial SP.
            const auto size = idroid::vm::guest_hi() - n.process.sp;
            auto stack = __builtin_alloca(size);
            n.memory.read(n.process.sp, stack, size);
            asm volatile("mov sp, %0\n"
                         "mov x30, xzr\n"
                         "br %1" : : "r"(stack), "r"(n.entry) : "x30", "memory");
            __builtin_unreachable();
        }
        using Init = void (*)(int, uint64_t, uint64_t, uint64_t);
        for (auto addr : n.initializers)
            reinterpret_cast<Init>(addr)(int(n.argc), n.process.argv, n.process.envp, n.process.apple);
        using Main = int (*)(int, uint64_t, uint64_t, uint64_t);
        auto main = reinterpret_cast<Main>(n.entry);
        int status = main(int(n.argc), n.process.argv, n.process.envp, n.process.apple);
        n.status = DWORD(status & 255);
        n.finished = true;
        SwitchToFiber(n.scheduler);
    }
};
thread_local Native* Native::current = nullptr;
} // namespace

#ifdef IUWP_NATIVE_BACKEND
std::shared_ptr<PointerAuth> makeAuth(bool abi) {
    return std::make_shared<NativeAuth>(abi);
}

int run(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths) {
    if (paths.backend == Backend::translated)
        throw std::runtime_error("this host only supports native ARM64");
    return runNative(image, file, args, paths);
}
#endif

int runNative(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths) {
    if (paths.systemMode() || paths.instructionLimit || paths.timeoutMs || paths.execBudget ||
        paths.network != NetworkMode::off || !paths.spawnHelpers.empty() || paths.applicationChild)
        throw std::runtime_error("unsupported native execution service or limit");
    if (image.auth && !dynamic_cast<NativeAuth*>(image.auth.get()))
        throw std::runtime_error("native execution requires a native guest signer");
    if (image.trace) std::fprintf(stderr, "backend=native\n");
    Native native(image, file, args, paths);
    auto handler = AddVectoredExceptionHandler(1, Native::onException);
    winCheck(handler != nullptr, "install Darwin trap handler");
    auto thread = CreateThread(nullptr, image.stack, Native::start, &native,
                               STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (!thread) {
        auto error = GetLastError();
        RemoveVectoredExceptionHandler(handler);
        throw std::system_error(int(error), std::system_category(), "create guest thread");
    }
    DWORD done;
    while ((done = WaitForSingleObject(thread, image.viaDyld ? 10 : INFINITE)) == WAIT_TIMEOUT)
        native.requestSlice(thread);
    DWORD status = 0;
    auto ok = GetExitCodeThread(thread, &status);
    CloseHandle(thread);
    RemoveVectoredExceptionHandler(handler);
    if (done != WAIT_OBJECT_0 || !ok) throw std::runtime_error("native thread failed");
    if (native.failure) std::rethrow_exception(native.failure);
    return int(status);
}
} // namespace iuwp

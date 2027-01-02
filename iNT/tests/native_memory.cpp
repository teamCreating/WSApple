#define IUWP_NATIVE_BACKEND 1
#include "darwin/process.hpp"
#include "execution/windows_memory.hpp"
#include "execution/native_auth.hpp"
#include <bit>
#include <fstream>
#include <iterator>
#include <source_location>
#include <thread>

using namespace iuwp;
static void require(bool value, std::source_location loc = std::source_location::current()) {
    if (!value) throw std::runtime_error("native mapping test failed at line " + std::to_string(loc.line()));
}

// Exercise the same guest addresses for sysctlbyname, CTL_NAME2OID and
// numeric sysctl, without requiring the original firmware in offline tests.
static void checkHardwareSysctls(Process& process, WindowsMemory& memory, uint64_t base) {
    std::array<uint8_t, kPage> page{};
    memory.read(kCommpage, page.data(), page.size());
    Sysctls sys;
    Files files;
    const uint32_t lookup[]{0, 3};
    memory.write(base, lookup, sizeof lookup);
    auto name = base + 16, length = base + 48, oid = base + 64, output = base + 80;
    auto check = [&](std::string_view key, uint32_t leaf, std::string_view value) {
        memory.write(name, key.data(), key.size());
        uint64_t n = 8;
        memory.write(length, &n, sizeof n);
        auto result = sys.query(process, {base, 2, oid, length, name, key.size()}, false);
        if (value.empty()) {
            require(result.error && result.value == idroid::darwin::ENOENT_);
            return;
        }
        require(!result.error);
        uint32_t pair[2]{};
        memory.read(length, &n, sizeof n);
        const uint64_t words = leaf ? 2 : 1;
        require(n == words * sizeof(uint32_t));
        memory.read(oid, pair, n);
        require(leaf ? pair[0] == 6 && pair[1] == leaf : pair[0] >= 0x1000);
        for (bool named : {false, true}) {
            char text[16];
            n = sizeof text;
            memory.write(length, &n, sizeof n);
            require(!sys.query(process, {named ? name : oid, named ? key.size() : words, output, length}, named).error);
            memory.read(length, &n, sizeof n);
            memory.read(output, text, sizeof text);
            require(n == value.size() + 1 && text[n - 1] == 0 && std::string_view(text, n - 1) == value);
        }
        result = sys.query(process, {oid, words, 0, 0, name, key.size()}, false);
        require(result.error && result.value == idroid::darwin::EPERM_);
    };
    for (bool system : {true, false}) {
        for (auto hardware : {Sysctls::Hardware::d27ap, Sysctls::Hardware::generic}) {
            sys.configure(page, true, 1, system ? &files : nullptr, nullptr, hardware);
            // A mounted iPhone OS image can also select this profile in Application Mode.
            const bool identified = hardware == Sysctls::Hardware::d27ap;
            check("hw.machine", 1, identified ? "iPhone14,7" : "arm64");
            check("hw.model", 2, identified ? "D27AP" : "");
            check("hw.target", 26, identified ? "D27AP" : "");
            check("hw.product", 27, identified ? "iPhone14,7" : "");
            check("hw.targettype", 0, identified ? "D27" : "");
        }
    }
}

// Exercise both the reservation budget and the page-in backend's private
// write accounting without running a privileged launchd or a service proxy.
static void checkMemoryLimits(const Image& image, Bytes bytes, bool pageIn, bool dual, bool softActive = false,
                              bool idroid = false) {
    struct ProbeMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool tracking = false;
        std::vector<uint64_t> rearmed;
        std::vector<uint64_t> mapSizes;
        void map(uint64_t base, uint64_t length, unsigned prot, Bytes data) override {
            if (tracking) mapSizes.push_back(length);
            WindowsMemory::map(base, length, prot, data);
        }
        void rearmWrite(uint64_t page) override { rearmed.push_back(page); }
        bool canPageIn() const override { return tracking; }
        bool supportsChildWait() const override { return true; }
    } memory(image);
    memory.tracking = pageIn;
    Mounts paths;
    auto identity = std::make_unique<system_process::IdentityUpdates>();
    paths.systemIdentity = identity.get();
    paths.systemParent = 1;
    paths.systemPid = 2;
    if (idroid) {
        paths.systemService = true;
        paths.systemChildren = std::make_shared<system_process::Table>();
        paths.systemChildren->enableIdleExit({}, false, true);
    }
    auto& limits = paths.membership;
    require(limits.setMemoryLimits(-1, -1) && !limits.memoryLimitMB);
    require(limits.setMemoryLimits(0, 0) && !limits.memoryLimitMB);
    require(!limits.setMemoryLimits(-2, -2) && !limits.setMemoryLimits(8, -1));
    limits.jetsamPriority = 100;
    // The hello fixture reserves a 16 MiB main stack before the first mmap.
    require(limits.setMemoryLimits(softActive ? 3 : 32, dual || softActive ? 3 : 32));
    limits.activeLimitFatal = !softActive;
    limits.inactiveLimitFatal = !softActive || dual;
    if (idroid) require(paths.systemChildren->publishManagedWorker(2, GetCurrentProcessId(), false, limits));
    Process process(memory);
    process.load(image, bytes, {}, paths);
    if (pageIn && !dual && !softActive) {
        using namespace idroid::gen;
        constexpr uint64_t alignment = 16ull << 30, length = alignment * 2;
        auto arena = process.syscall(B_mmap, {0, length, 3, 0x1002, 0x3f000000});
        require(!arena.error);
        auto aligned = (arena.value + alignment - 1) & ~(alignment - 1);
        auto end = aligned + alignment;
        require(!process.pageProtection(aligned) && !process.pageIn(aligned, 4));
        if (aligned != arena.value)
            require(!process.syscall(B_munmap, {arena.value, aligned - arena.value}).error);
        if (end < arena.value + length)
            require(!process.syscall(B_munmap, {end, arena.value + length - end}).error);
        require(!process.pageIn(end, 1) && !process.pageIn(aligned - kPage, 1));
        require(!process.syscall(B_madvise, {aligned, alignment, 7}).error);
        require(process.pageProtection(aligned, false, true) == 3);
        require(process.pageIn(end - kPage, 1));
        require(process.syscall(B_mprotect, {aligned + kPage, kPage, 5}).error);
        require(!process.syscall(B_mprotect, {aligned + kPage, kPage, 1}).error);
        require(process.pageProtection(aligned + kPage) == 1);
        // A resident island must split the two new maps and retain its data.
        auto slice = aligned + 2 * kPage;
        auto island = slice + 64 * kPage;
        memory.mapSizes.clear();
        require(process.pageIn(island, 1));
        require(memory.mapSizes == std::vector<uint64_t>{kPage});
        uint32_t marker = 0x12345678;
        memory.write(island, &marker, sizeof marker);
        memory.mapSizes.clear();
        require(!process.syscall(B_mprotect, {slice, 97 * kPage, 1}).error);
        require((memory.mapSizes == std::vector<uint64_t>{64 * kPage, 32 * kPage}));
        require(process.pageProtection(slice) == 1 && process.pageProtection(island) == 1 &&
                process.pageProtection(slice + 96 * kPage) == 1 && !process.pageProtection(slice + 97 * kPage));
        uint32_t actual = 0;
        memory.read(island, &actual, sizeof actual);
        require(actual == marker && !process.pageIn(island, 2));
        require(!process.syscall(B_munmap, {aligned, alignment}).error);
        require(!process.pageIn(aligned, 1) && !process.pageIn(end - kPage, 1));
    }
    auto check = [&](bool fits) {
        constexpr uint64_t size = 4ull << 20;
        auto allocation = process.syscall(idroid::gen::B_mmap, {0, size, 3, 0x1002, UINT64_MAX});
        if (!pageIn && !fits) {
            require(allocation.error && allocation.value == idroid::darwin::ENOMEM_);
            return;
        }
        require(!allocation.error);
        if (pageIn) {
            bool exceeded = false;
            uint64_t offset = 0;
            try {
                for (; offset < size; offset += kPage)
                    require(process.pageProtection(allocation.value + offset, false, true) == 3);
            } catch (const std::runtime_error& error) {
                if (std::string_view(error.what()) != "guest exceeded private memory footprint limit") throw;
                exceeded = true;
            }
            require(exceeded == !fits);
            if (exceeded) {
                const auto base = allocation.value;
                const auto next = base + offset;
                require(offset >= 2 * kPage);
                const uint32_t marker = 0x10203040;
                memory.write(base, &marker, sizeof marker);
                auto advise = [&](unsigned hint, uint64_t length = kPage) {
                    return process.syscall(idroid::gen::B_madvise, {base, length, hint});
                };
                auto full = [&](uint64_t address) {
                    try {
                        process.pageProtection(address, false, true);
                    } catch (const std::runtime_error& e) {
                        return std::string_view(e.what()) == "guest exceeded private memory footprint limit";
                    }
                    return false;
                };
                memory.rearmed.clear();
                require(advise(7, size + kPage).error);
                require(!advise(5).error && full(next) && memory.rearmed.empty());
                require(!advise(7).error && !advise(7).error);
                require(memory.rearmed == std::vector<uint64_t>{base});
                require(process.pageProtection(base, true) == 1);
                uint32_t kept = 0;
                memory.read(base, &kept, sizeof kept);
                require(kept == marker && !full(next) && full(base));
                require(!advise(7, 2 * kPage).error);
                require(!full(base) && full(base + kPage));
                require(!advise(7).error && !advise(8).error && !advise(8).error);
                require(process.pageProtection(base, true) == 3 && full(base + kPage));
            }
        }
        require(!process.syscall(idroid::gen::B_munmap, {allocation.value, size}).error);
    };
    auto dirtyControl = [&](unsigned operation, unsigned value) {
        require(!process.syscall(idroid::gen::B_proc_info, {8, paths.systemPid, operation, value}).error);
    };
    if (idroid) {
        dirtyControl(1, 7);
        dirtyControl(2, 1);
        // Cross 3 MiB, keep the pages charged, then write a reusable page
        // after the service reports clean, as in linkd's startup trace.
        constexpr uint64_t size = 4ull << 20;
        auto alloc = process.syscall(idroid::gen::B_mmap, {0, size, 3, 0x1002, UINT64_MAX});
        require(!alloc.error);
        if (pageIn) {
            for (uint64_t offset = 0; offset < size; offset += kPage)
                require(process.pageProtection(alloc.value + offset, false, true) == 3);
            require(!process.syscall(idroid::gen::B_madvise, {alloc.value, kPage, 7}).error);
            require(process.pageProtection(alloc.value, true) == 1);
        }
        dirtyControl(2, 0);
        if (pageIn) require(process.pageProtection(alloc.value, false, true) == 3);
        check(true);
        auto invalid = process.syscall(idroid::gen::B_memorystatus_control, {7, 2, 0, alloc.value, 8});
        require(invalid.error && invalid.value == idroid::darwin::EINVAL_);
        auto init = process.syscall(idroid::gen::B_memorystatus_control, {7, 1, 0, alloc.value, 16});
        require(init.error && init.value == idroid::darwin::EPERM_);
        auto snapshot = process.syscall(idroid::gen::B_memorystatus_control, {3});
        require(!snapshot.error && !snapshot.value);
        auto list = process.syscall(idroid::gen::B_memorystatus_control, {1});
        require(!list.error && list.value == 2 * sizeof(MemoryStatusPriority));
        auto control = [&](uint32_t command, uint64_t address = 0) {
            return process.syscall(idroid::gen::B_memorystatus_control,
                                   {command, 2, 0, address ? address : alloc.value, sizeof(MemoryStatusLimits)});
        };
        auto fault = control(7, 1);
        require(fault.error && fault.value == idroid::darwin::EFAULT_);
        require(!control(8).error);
        MemoryStatusLimits properties{};
        memory.read(alloc.value, &properties, sizeof properties);
        require(properties.active == (softActive ? 3 : 32) && properties.inactive == 3 &&
                properties.activeAttr == !softActive && properties.inactiveAttr == 1);
        properties = {14, 0, 10, 1};
        memory.write(alloc.value, &properties, sizeof properties);
        require(!control(7).error && !control(8, alloc.value + 16).error);
        memory.read(alloc.value + 16, &properties, sizeof properties);
        require(properties.active == 14 && properties.inactive == 10 &&
                properties.activeAttr == 0 && properties.inactiveAttr == 1);
        auto single = process.syscall(idroid::gen::B_memorystatus_control,
            {1, 2, 0, alloc.value, sizeof(MemoryStatusPriority)});
        require(!single.error && single.value == sizeof(MemoryStatusPriority));
        MemoryStatusPriority priority{};
        memory.read(alloc.value, &priority, sizeof priority);
        require(priority.pid == 2 && priority.limitMiB == 14 && priority.priority == 0 &&
                priority.state == (2 | 16 | 32));
        return;
    }
    check(true); // Positive priority before tracking starts.
    dirtyControl(1, 1);
    check(!dual);
    dirtyControl(2, 1);
    check(true);
    dirtyControl(2, 0);
    check(!dual);
}

// Synthetic instructions have no fixed load address. Avoid host mappings
// that ASLR may place inside the guest address range.
static uint64_t freeCodeRange() {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    auto granularity = uint64_t(info.dwAllocationGranularity);
    auto needed = std::max(granularity, uint64_t(2 * kPage));
    for (uint64_t base = kGuestLo; base + needed <= idroid::vm::guest_hi();) {
        MEMORY_BASIC_INFORMATION region{};
        require(VirtualQuery(reinterpret_cast<void*>(base), &region, sizeof region) != 0);
        if (region.State == MEM_FREE && region.RegionSize >= needed) return base;
        base = (base + region.RegionSize + granularity - 1) / granularity * granularity;
    }
    throw std::runtime_error("no available synthetic code range");
}

static void checkNativeTransforms(Image image) {
    image.viaDyld = true;
    for (bool abi : {false, true}) {
        image.arm64e = abi;
        auto signer = std::make_shared<NativeAuth>(abi);
        image.auth = signer;
        WindowsMemory memory(image);
        auto base = freeCodeRange();
        std::array<uint32_t, 32> code{};
        for (unsigned i = 0; i < code.size(); ++i)
            code[i] = 0xdac10000 | ((i % 16) << 10) | ((i < 16 ? 17 : 31) << 5) | 16;
        memory.map(base, kPage, 5, {reinterpret_cast<const uint8_t*>(code.data()), sizeof code});
        auto actual = reinterpret_cast<const uint32_t*>(base);
        for (unsigned i = 0; i < code.size(); ++i) {
            bool identity = !abi && i % 4 != 3 && (i < 8 || i >= 16);
            require(actual[i] == (identity ? 0xd503201fu : 0x82u));
        }
        std::array<uint32_t, 32> copy{};
        memory.read(base, copy.data(), sizeof copy);
        require(copy == code);
#if defined(__aarch64__) || defined(_M_ARM64)
        // Execute the emitted LDR and RET on Windows ARM64. The fallback
        // trap is tested through readSystemRegister in checkDynamicMappings.
        const uint32_t readTsd[] = {0xd53bd060, 0xd65f03c0};
        memory.map(base + kPage, kPage, 5, {reinterpret_cast<const uint8_t*>(readTsd), sizeof readTsd});
        if (actual[kPage / 4] != 0x81) {
            auto read = reinterpret_cast<uint64_t(*)()>(base + kPage);
            for (uint64_t tsd : {0x12340ull, 0xabcde000ull, 0ull}) {
                memory.threadPointer(tsd);
                require(read() == tsd);
            }
        }
#endif
        constexpr uint64_t pointer = 0xab00000100004000ull;
        for (auto modifier : {0ull, 8ull, 0x8000ull, 0ull}) {
            auto signedValue = signer->sign(pointer, 3, modifier);
            require(signer->authenticate(signedValue, 3, modifier) == pointer);
            require(signer->authenticate(signedValue ^ (1ull << 48), 3, modifier) != pointer);
        }
    }
}

static void checkDynamicMappings(Image image) {
    image.viaDyld = true;
    image.arm64e = true;
    image.auth = std::make_shared<NativeAuth>(true);
    WindowsMemory memory(image);
    auto base = freeCodeRange();
    const uint32_t code[] = {0xd53bd063, 0xd503237f, 0xd65f0fff, wsapple::abi::svc_instruction};
    std::array<uint8_t, sizeof code> original{}, copy{};
    std::memcpy(original.data(), code, sizeof code);
    memory.map(base, kPage, 5, original);
    uint64_t regs[31]{};
    memory.threadPointer(0x12340);
    require(memory.readSystemRegister(base, regs) && regs[3] == 0x12340);
    memory.read(base, copy.data(), copy.size());
    require(copy == original);
    memory.map(base + kPage, kPage, 5, copy);
    require(memory.authInstruction(base + 4) == code[1]);
    require(memory.authInstruction(base + 4) == code[1]);
    memory.unmap(base, kPage);
    require(memory.authInstruction(base + 4) == 0);
    require(memory.authInstruction(base + kPage + 4) == code[1]);
    require(!memory.readSystemRegister(base, regs));
    require(memory.authSites.size() == 2 && memory.authSites.at(base + kPage + 4) == code[1]);
    require(memory.supervisorCalls.size() == 1 && memory.supervisorCalls.contains(base + kPage + 12));
    memory.unmap(base + kPage, kPage);
    require(memory.authSites.empty() && memory.supervisorCalls.empty());
    memory.stacks = {{100, 150}, {200, 300}};
    require(memory.onStack(110, 40) && memory.onStack(200, 100));
    require(!memory.onStack(120, 100) && !memory.onStack(290, UINT64_MAX));
}

static void checkSystemOverride(const Image& image, Bytes bytes) {
    using namespace idroid::darwin;
    using namespace std::chrono;
    using Clock = steady_clock;
    constexpr uint64_t disable = 1ull << 63;
    struct Probe : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool schedulable = true;
        bool supportsChildWait() const override { return true; }
        bool supportsPthreads() const override { return schedulable; }
        void threadPointer(uint64_t) override {}
    };
    // A minimal, empty trust index. Supply the load-time role independently
    // to exercise the syscall gate without booting or loading any firmware.
    constexpr uint8_t trust[42]{0x30,40,0x16,4,'I','M','4','P',0x16,4,'t','r','s','t',0x16,0,4,24,2};
    system_process::Handle handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,
                                                     PAGE_READWRITE, 0, sizeof trust, nullptr));
    require(bool(handle));
    auto view = MapViewOfFile(handle.get(), FILE_MAP_WRITE, 0, 0, sizeof trust);
    require(view != nullptr);
    std::memcpy(view, trust, sizeof trust);
    UnmapViewOfFile(view);
    Mounts paths;
    paths.bootTrust = codesign::BootTrust::adopt(handle.release(), sizeof trust);
    paths.init = true;
    paths.executableName = "/sbin/launchd";
    paths.signing.flags = codesign::bootStatusPlatform;
    paths.signing.verifiedInitParent = paths.signing.systemServiceLauncher = true;
    auto denied = [&](auto change) {
        Mounts candidate = paths;
        change(candidate);
        Probe memory(image);
        Process process(memory);
        process.load(image, bytes, {}, candidate);
        for (auto flags : {3ull, 8ull, disable | 3ull}) {
            auto result = process.syscall(idroid::gen::B_system_override, {UINT64_MAX, flags});
            require(result.error && result.value == EPERM_ && !process.waiting());
        }
    };
    denied([](Mounts& p) { p.signing.verifiedInitParent = false; });
    denied([](Mounts& p) { p.signing.systemServiceLauncher = false; });
    denied([](Mounts& p) { p.signing.flags = 0; });
    denied([](Mounts& p) { p.bootTrust.reset(); });
    denied([](Mounts& p) { p.executableName = "/usr/libexec/xpcproxy"; });
    denied([](Mounts& p) { p.credentials.uid = 501; });
    denied([](Mounts& p) { p.systemPid = 2; });

    Probe memory(image);
    Process process(memory);
    process.load(image, bytes, {}, paths);
    auto call = [&](uint64_t timeout, uint64_t flags) {
        return process.syscall(idroid::gen::B_system_override, {timeout, flags});
    };
    for (auto flags : {8ull, 1ull << 44, disable | 8ull}) {
        auto invalid = call(0, flags);
        require(invalid.error && invalid.value == EINVAL_ && !process.waiting());
    }
    memory.schedulable = false;
    auto unsupported = call(10, 3);
    require(unsupported.error && unsupported.value == ENOTSUP_ && !process.waiting());
    memory.schedulable = true;
    require(!call(UINT64_MAX, 3).error && process.waiting()); // launchd, round 242
    process.switchThread(1);
    require(!process.waiting() && !call(0, 1).error && process.waiting());
    process.switchThread(2);
    require(!call(0, disable | 3).error && !process.waiting());
    size_t resumed = 0;
    auto poll = [&] {
        return process.pollWaits([&](size_t thread, Result result) {
            require(thread == 2 && !result.error && !result.value);
            ++resumed;
        });
    };
    poll();
    require(!resumed);
    const auto clock = idroid::commpage::bootClock;
    require(idroid::commpage::startBootClock(6));
    const auto before = Clock::now();
    require(!call(2000000, 7).error && process.waiting());
    const auto latest = Clock::now() + milliseconds(12);
    auto next = poll();
    require(resumed ? Clock::now() >= before + milliseconds(12) :
                      next >= before + milliseconds(12) && next <= latest);
    std::this_thread::sleep_until(latest);
    poll();
    poll();
    idroid::commpage::bootClock = clock;
    require(resumed == 1 && !process.waiting());
    for (auto thread : {0u, 1u}) {
        process.switchThread(thread);
        require(process.waiting()); // DISABLE leaves the original callers asleep.
    }
    const auto deadline = Clock::now() + milliseconds(10);
    Clock::time_point requested;
    process.waitForEvent(Clock::time_point::max(), deadline, false, &requested);
    require(requested == deadline && process.waiting());
}

static void checkSuspendedWait(const Image& image, Bytes bytes) {
    using namespace system_process;
    using namespace std::chrono;
    struct Probe : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsChildWait() const override { return true; }
    } memory(image);
    Table parent;
    parent.enableIdleExit({}, false, true);
    auto childMapping = parent.duplicateBootMapping();
    require(bool(childMapping));
    auto identity = std::make_unique<IdentityUpdates>();
    Mounts paths;
    constexpr auto pid = 324u;
    paths.systemPid = pid;
    paths.systemParent = 1;
    paths.systemIdentity = identity.get();
    paths.systemService = true;
    paths.systemChildren = std::make_shared<Table>(std::move(childMapping));
    auto& peer = *paths.systemChildren;
    require(parent.publishManagedWorker(pid, GetCurrentProcessId(), false, paths.membership));
    Process process(memory);
    process.load(image, bytes, {}, paths);
    require(!process.isSuspended() && !peer.peerSuspend(pid).error && process.isSuspended());
    const auto deadline = steady_clock::now() + milliseconds(15);
    bool timedOut = false;
    try {
        process.waitForEvent(steady_clock::time_point::max(), deadline, false);
    } catch (const std::runtime_error& error) {
        if (std::string_view(error.what()) != "guest reached execution deadline") throw;
        timedOut = true;
    }
    require(timedOut && steady_clock::now() >= deadline && process.isSuspended());
    // A grant hint reaches the parked scheduler. The unsigned hello fixture
    // has no approved extension identity, so a hint never authorizes exit.
    auto event = peer.suspensionEvent(pid);
    require(bool(event));
    auto slot = parent.idleSlot(pid);
    require(slot && !slot->isExtension());
    slot->store(slot->request, 1);
    parent.wakeSuspended(pid);
    process.waitWhileSuspended(steady_clock::now() + seconds(2), true);
    require(WaitForSingleObject(event.get(), 0) == WAIT_TIMEOUT && process.isSuspended() &&
            !slot->load(slot->accepted));
    slot->store(slot->request, 0);
    require(!peer.peerSuspend(pid).error && !peer.peerResume(pid).error && process.isSuspended());
    bool resumed = false;
    std::thread resume([&] {
        std::this_thread::sleep_for(milliseconds(10));
        resumed = !peer.peerResume(pid).error;
    });
    try {
        process.waitWhileSuspended(steady_clock::now() + seconds(3), false);
    } catch (...) {
        resume.join();
        throw;
    }
    resume.join();
    require(resumed && !process.isSuspended());
}

static void checkSuspendedExtensions() {
    using namespace system_process;
    using namespace proc_dirty;
    using Slot = IdleExitSlot;
    constexpr std::string_view path = "/System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex/MercuryPosterExtension";
    require(idleExitExtension(path, 0) && idleExitExtension(path, 0x10) && onDemandExtension(path));
    require(!idleExitExtension(path, 0x20) && !idleExitExtension("/Applications/Foo.app/Foo", 0));
    require(!idleExitExtension("/a/com.apple.WebKit.WebContent.appex/Engine", 0));
    require(!idleExitExtension("/a/Helper.appex/SpringBoard", 0));
    require(!onDemandExtension("/a/PhotosPosterProvider.appex/PhotosPosterProvider"));
    constexpr auto ram = 16ull << 30;
    const auto normal = IdleExitPolicy::select(90000, 0, 120, ram);
    const auto pressure = IdleExitPolicy::select(90000, 0, 150, ram, 20, 45, true);
    const auto severe = IdleExitPolicy::select(30000, 0, 150, ram, 5, 0, true);
    require(normal.budget == 2 && normal.minimumMs == 120000);
    require(!normal.extensions(ram, 35, 50, 40).extra && !normal.extensions(ram, 34, 24, 32).extra);
    require(normal.extensions(ram, 34, 25, 17).extra == 1);
    require(pressure.extensions(ram, 20, 45, 24).extra == 8 && pressure.extensions(ram, 20, 45, 24).shared == 4);
    require(pressure.extensions(ram, 20, 45, 9).shared == 1);
    require(severe.extensions(ram, 5, 0, 1).shared == 16 && !severe.extensions(ram, 5, 0, 1).extra);
    require(!normal.extensions(ram, 11, 0, 0).onDemandOnly && normal.extensions(ram, 11, 0, 0).extra == 8);
    require(normal.extensions(4ull << 30, 15, 0, 0).onDemandOnly && normal.extensions(4ull << 30, 15, 0, 0).extra == 8);

    BootWorkers workers{};
    auto memory = std::make_unique<BootMemory>();
    Mounts::Membership spawn;
    spawn.jetsamPriority = 30;
    constexpr uint32_t pid = 324;
    // APP_DEFAULT starts as UI focal. RunningBoard changes the role later.
    require(workers.publish(pid, GetCurrentProcessId(), spawn_abi::uiFocal));
    require(!workers.publishJetsam(*memory, pid, spawn).error);
    auto slot = workers.idleSlot(pid);
    require(slot != nullptr);
    slot->begin(path, 1, true);
    require(workers.role(pid).value == spawn_abi::uiFocal && workers.protectedRole(*slot, pid));
    require(!workers.role(pid, 6).error && !workers.suspend(pid).error);
    require(!slot->candidate(500000, normal, 0));
    require(slot->update(pid, Slot::managed, Slot::managed, 3));
    require(!slot->candidate(500000, normal, 0)); // managed alone cannot imply idle
    require(!workers.setPriority(*memory, pid, 40, 0, true).error && workers.protectedRole(*slot, pid));
    require(!workers.resume(pid).error && !workers.role(pid, spawn_abi::uiFocal).error);
    require(!workers.setPriority(*memory, pid, 0, 0, true).error && !workers.suspend(pid).error);
    for (uint32_t role : {1u, 2u, 7u, 0u}) {
        require(!workers.role(pid, role).error && workers.protectedRole(*slot, pid));
        require(!slot->candidate(GetTickCount64() + 500000, normal, 0));
    }
    for (uint32_t role : {3u, 4u, 5u, 6u})
        require(!workers.role(pid, role).error && !workers.protectedRole(*slot, pid));
    const auto start = std::max(slot->idleSince, slot->heldSince);
    require(start && !slot->candidate(start + 119999, normal, 0));
    require(slot->candidate(start + 120000, normal, 0) == start);
    require(slot->grant(start, start + 120000));
    require(!workers.role(pid, 1).error && !workers.role(pid, 6).error);
    require(!slot->accept(start + 120001, pid, 0, false, true)); // foreground revoked the grant
    const auto renewed = std::max(slot->idleSince, slot->heldSince);
    require(slot->grant(renewed, renewed + 130000));
    require(slot->setHeld(pid, false, renewed + 130001));
    require(!slot->accept(renewed + 130002, pid, 0, false, true)); // resume cancelled the grant
    require(slot->setHeld(pid, true, renewed + 130003));
    const auto again = renewed + 130003;
    require(!slot->candidate(again + 9999, severe, 0));
    require(slot->candidate(again + 10000, severe, 0) == again);
    require(!slot->candidate(again + 10000, severe, tracked));
    slot->transition(tracked, again + 10001);
    const auto deferred = tracked | (defer << policyShift);
    require(!slot->candidate(again + 30000, severe, deferred));
    require(slot->candidate(again + 30001, severe, deferred) == again + 10001);
    require(slot->grant(again + 10001, again + 30001, deferred));
    require(!slot->accept(again + 30002, pid, deferred | dirty, false, true));
    require(slot->update(pid, Slot::elevated, Slot::elevated, again + 30003));
    require(!slot->candidate(again + 50000, severe, tracked));
    require(slot->update(pid, Slot::elevated, 0, again + 50001));
    require(slot->grant(again + 50001, again + 60001, tracked));
    require(!slot->accept(again + 60002, pid, tracked, false)); // only while parked
    require(slot->grant(again + 50001, again + 70001, tracked));
    require(slot->accept(again + 70002, pid, tracked, false, true));
    require(!slot->setHeld(pid, false, again + 70003)); // exit won the CAS
    require(workers.role(pid, spawn_abi::uiFocal).error);
    workers.retire(pid);
    require(!slot->setHeld(pid, true, again + 70004) && !slot->isExtension() && !slot->heldSince);
}

static void checkJetsamMetadata() {
    using namespace system_process;
    constexpr auto large = 16ull << 30;
    require(!IdleExitPolicy::select(30000, 0, 150, large, 5, 0).budget);
    require(IdleExitPolicy::select(30000, 0, 150, large, 5, 0, true).pressure);
    require(!IdleExitPolicy::select(30000, 0, 150, large, 20, 50, true).budget);
    BootWorkers workers{};
    auto memory = std::make_unique<BootMemory>();
    Mounts::Membership spawn;
    require(spawn.setMemoryLimits(14, 10));
    spawn.jetsamPriority = 40;
    spawn.activeLimitFatal = false;
    require(workers.publish(132, GetCurrentProcessId()));
    require(!workers.publishJetsam(*memory, 132, spawn).error);
    MemoryStatusLimits limits{};
    require(!workers.memoryLimits(*memory, 132, limits, false).error);
    require(limits.active == 14 && limits.inactive == 10 && !limits.activeAttr && limits.inactiveAttr == 1);
    limits = {15, 1, 11, 0};
    require(!workers.memoryLimits(*memory, 132, limits, true).error);
    require(!workers.publishJetsam(*memory, 132, spawn).error); // setexec
    limits = {};
    require(!workers.memoryLimits(*memory, 132, limits, false).error);
    require(limits.active == 15 && limits.inactive == 11 && limits.activeAttr == 1 && !limits.inactiveAttr);
    std::vector<MemoryStatusPriority> list;
    require(!workers.priorityList(*memory, 0, list).error && list.size() == 2);
    require(list.back().pid == 132 && list.back().priority == 40 && list.back().limitMiB == 15);
    auto slot = workers.idleSlot(132);
    require(slot && workers.setPriority(*memory, 132, 90, 1, true).error);
    require(slot->update(132, IdleExitSlot::managed, IdleExitSlot::managed, 0));
    require(!workers.setPriority(*memory, 132, 110, 1, false).error);
    require(!workers.setPriority(*memory, 132, 90, 0x123456789ull, true).error);
    auto query = [&]() {
        list.clear();
        require(!workers.priorityList(*memory, 132, list).error && list.size() == 1);
        return list.front();
    };
    slot->publishActivity(132, proc_dirty::visible);
    require(query().priority == 110);
    slot->publishActivity(132, proc_dirty::tracked | proc_dirty::allowsIdleExit);
    auto clean = query();
    require(clean.priority == 90 && clean.state == (1 | 2 | 4 | 16 | 32) && clean.userData == 0x123456789ull);
    require(!workers.setPriority(*memory, 132, 0, 42, true).error);
    require(!workers.publishJetsam(*memory, 132, spawn).error);
    require(query().priority == 0 && query().userData == 42 && !(query().state & 4));
    require(slot->update(132, IdleExitSlot::elevated, IdleExitSlot::elevated, 0));
    require(query().priority == 40 && (query().state & 8));
    workers.retire(132);
    require(workers.publish(161, GetCurrentProcessId()));
    require(workers.memoryLimits(*memory, 132, limits, true).error);
    require(workers.memoryLimits(*memory, 161, limits, false).error);
    require(spawn.setMemoryLimits(6, 6));
    require(!workers.publishJetsam(*memory, 161, spawn).error);
    require(!workers.memoryLimits(*memory, 161, limits, false).error);
    require(limits.active == 6 && limits.inactive == 6 && !limits.activeAttr && limits.inactiveAttr == 1);
}

static void checkAllMemoryLimits(const Image& image, Bytes bytes) {
    checkSuspendedWait(image, bytes);
    checkSuspendedExtensions();
    checkJetsamMetadata();
    for (bool pageIn : {false, true}) {
        for (bool dual : {false, true}) {
            checkMemoryLimits(image, bytes, pageIn, dual);
            // Equal 3 MiB thresholds can still have separate fatal flags.
            checkMemoryLimits(image, bytes, pageIn, dual, true);
        }
        checkMemoryLimits(image, bytes, pageIn, true, false, true);
        checkMemoryLimits(image, bytes, pageIn, true, true, true);
    }
}

static void checkWorkloopBudget() {
    using namespace std::chrono;
    using Time = steady_clock::time_point;
    const Time start = Time{} + seconds(5);
    WorkloopCpuBudget budget(25, 2, start);
    require(budget.interval == seconds(2) && budget.allowance == milliseconds(500));
    auto wake = Time::max();
    budget.charge(milliseconds(300), start + milliseconds(300));
    require(budget.ready(start + seconds(1), wake) && wake == Time::max());
    budget.charge(milliseconds(210), start + milliseconds(1210));
    require(!budget.ready(start + milliseconds(1210), wake) && wake == start + seconds(2));
    auto earlier = start + milliseconds(1500);
    require(!budget.ready(start + milliseconds(1250), earlier) && earlier == start + milliseconds(1500));
    require(budget.ready(wake, wake) && budget.used == milliseconds(0));
    budget.charge(milliseconds(40), start + milliseconds(4010));
    require(budget.used == milliseconds(10) && budget.refill == start + seconds(6));
    require(budget.ready(start + seconds(101), wake) && budget.refill == start + seconds(102));
    require(budget.used == milliseconds(0));
}

static void checkIdlePeerExit(const Image& image, Bytes bytes) {
    using namespace idroid::gen;
    using namespace std::chrono;
    WindowsMemory memory(image);
    struct Peer : Process {
        using Process::Process;
        std::shared_ptr<void> exitEvent{CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle};
        std::shared_ptr<void> peerExitHandle(uint32_t pid) { return pid == 77 ? exitEvent : nullptr; }
    } peer(memory);
    peer.load(image, bytes, {});
    auto allocation = peer.syscall(197, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!allocation.error);
    auto base = allocation.value;
    Workqueue work;
    require(!work.syscall(peer, B_workq_open, {}).error);
    Workqueue::Event e{77, -5, 1, 0, 42, 0x80000000u, 0, 0, {}};
    memory.write(base, &e, sizeof e);
    require(!work.syscall(peer, B_kevent_id, {9, base, 1, 0, 0, 0, 0, 0x402}).error);
    require(!work.pending(peer));
    const auto original = work.nextTimer();
    require(original != steady_clock::time_point::max());
    Workqueue::IdleWait full;
    full.count = MAXIMUM_WAIT_OBJECTS;
    require(work.nextTimer(&full) == original);
    Workqueue::IdleWait wait;
    require(work.nextTimer(&wait) == steady_clock::time_point::max());
    require(wait.count == 1 && wait.handles[0] == peer.exitEvent.get());
    require(wait.include(peer.exitEvent.get()) && wait.count == 1);
    require(SetEvent(peer.exitEvent.get()));
    require(WaitForMultipleObjects(wait.count, wait.handles, FALSE, 0) == WAIT_OBJECT_0);
    work.peerSignalled(wait.handles[0]);
    require(work.pending(peer));
    auto result = work.syscall(peer, B_kevent_id, {9, 0, 0, base, 1, 0, 0, 0x401});
    require(!result.error && result.value == 1);
    memory.read(base, &e, sizeof e);
    require(e.ident == 77 && e.udata == 42 && e.fflags == 0x80000000u && !e.data && (e.flags & 0x8000));
    require(!work.pending(peer));
}

static void checkPressureEvents(Process& process, WindowsMemory& memory, uint64_t base) {
    using namespace idroid::darwin;
    using namespace idroid::gen;
    using Pressure = MemoryPressure;
    require(Pressure::level(32, 128, 1) == 1 && Pressure::level(31, 128, 1) == 2);
    require(Pressure::level(33, 128, 2) == 2 && Pressure::level(36, 128, 2) == 1);
    require(Pressure::level(15, 128, 2) == 4 && Pressure::level(19, 128, 4) == 4);
    require(Pressure::level(20, 128, 4) == 2 && Pressure::level(0, 0, 4) == 4);
    static uint32_t level;
    level = Pressure::normal;
    Workqueue work([](uint32_t) { return level; });
    require(!work.syscall(process, B_workq_open, {}).error);
    auto change = [&](uint16_t flags, uint32_t mask) {
        Workqueue::Event e{17, -14, flags, 0, 42, mask, 0, 998, {123}};
        memory.write(base, &e, sizeof e);
        return work.syscall(process, B_kevent_id, {9, base, 1, 0, 0, 0, 0, 0x402});
    };
    auto checkEvent = [&](uint32_t expected) {
        auto result = work.syscall(process, B_kevent_id, {9, 0, 0, base, 1, 0, 0, 0x401});
        require(!result.error && result.value == (expected ? 1u : 0u));
        if (!expected) return;
        Workqueue::Event e{};
        memory.read(base, &e, sizeof e);
        require(e.ident == 17 && e.filter == -14 && (e.flags & 32) && e.udata == 42);
        require(e.fflags == expected && !e.data && !e.ext[0]);
    };
    require(change(1, 0xf0000000).value == ENOTSUP_);
    require(change(1, 0x18).value == ENOTSUP_);
    require(!change(1, 3).error);
    checkEvent(0);
    require(work.nextTimer() != std::chrono::steady_clock::time_point::max());
    level = Pressure::warning;
    require(!change(4, 0).error);
    checkEvent(2);
    checkEvent(0);
    require(!change(8, 0).error);
    level = Pressure::critical;
    checkEvent(0);
    require(!change(4, 0).error);
    checkEvent(0);
    level = Pressure::normal;
    require(!change(4, 0).error);
    checkEvent(1);
    require(!change(2, 0).error && change(2, 0).value == ENOENT_);
    level = Pressure::critical;
    require(!change(1 | 16, 4).error);
    checkEvent(4);
    checkEvent(0);
}

static void checkDescriptorDuplication() {
    using namespace idroid::darwin;
    Files files;
    std::string path;
    auto queue = std::make_shared<LegacyQueue>();
    auto source = files.addSocket({}, {}, queue);
    require(!source.error && source.value == 3);
    require(!files.setLimits({7, 32}, false).error);
    auto first = files.control(3, 67, 5, path);
    require(!first.error && first.value == 5 && files.queue(5) == queue &&
            files.descriptorFlags(5) == 1 && !files.descriptorFlags(3));
    auto second = files.control(5, 0, 5, path);
    require(!second.error && second.value == 6 && files.queue(6) == queue &&
            !files.descriptorFlags(6) && files.descriptorFlags(5) == 1);
    auto fail = [&](unsigned fd, uint64_t minimum, unsigned error) {
        auto result = files.control(fd, 67, minimum, path);
        require(result.error && result.value == error);
    };
    fail(4, 3, EBADF_);
    fail(3, 7, EINVAL_);
    fail(3, UINT32_MAX, EINVAL_);
    fail(3, 5, EMFILE_);
    files.setGuard(3, 1, 2);
    fail(3, 3, EPERM_);
    files.setGuard(3, 0, 0);
    auto gap = files.control(3, 67, 3, path);
    require(!gap.error && gap.value == 4 && files.descriptorFlags(4) == 1);
    require(!files.close(3).error && !files.queue(3) && files.queue(4) == queue);
}

static void checkDirectorySwap() {
    namespace fs = std::filesystem;
    using namespace idroid::darwin;
    using Acl = BootMemory::GroupAcl;
    auto root = fs::absolute("build") / ("swap-" + std::to_string(GetCurrentProcessId()) +
                                        "-" + std::to_string(GetTickCount64()));
    require(fs::create_directory(root));
    Mounts paths;
    paths.init = true;
    paths.sysroot = root;
    paths.systemData = root / "var";
    auto tmp = paths.systemData / "mobile/tmp";
    fs::create_directories(tmp);
    {
        Files admin, user;
        admin.mount(paths);
        user.mount(paths);
        auto pool = std::make_shared<BootMemory>();
        admin.setDataIdentity(pool, {});
        user.setDataIdentity(pool, {501, 501, 1, {501}});
        auto parent = admin.open("/var/mobile/tmp", O_DIRECTORY_);
        require(!parent.error && !admin.setDataMode(parent.value, 0755).error);
        auto grant = [&](uint32_t rights) {
            require(!admin.setDirectoryAcl(parent.value, {501, rights}).error);
        };
        grant(Acl::addDirectory | Acl::deleteChild);
        constexpr auto a = "/var/mobile/tmp/PFTemporaryDirectory";
        constexpr auto b = "/private/var/mobile/tmp/PFTemporaryDirectory-fresh";
        constexpr auto other = "/var/mobile/tmp/other";
        require(!user.change(Files::Change::mkdir, a, AT_FDCWD_, 0700).error);
        require(!user.change(Files::Change::mkdir, b, AT_FDCWD_, 0750).error);
        require(!admin.change(Files::Change::mkdir, other, AT_FDCWD_, 0700).error);
        require(bool(std::ofstream(tmp / "PFTemporaryDirectory/item") << "payload"));
        auto dir = user.open(a, O_DIRECTORY_);
        require(!dir.error && !user.changeDirectory(dir.value).error);
        auto swap = [&](const char* right) { return user.rename(a, AT_FDCWD_, right, AT_FDCWD_, 2); };
        require(swap("/var/mobile/tmp/missing").value == ENOENT_);
        require(swap(other).value == EACCES_);
        grant(Acl::addFile | Acl::deleteChild);
        require(swap(b).value == EACCES_);
        grant(Acl::addDirectory | Acl::deleteChild);
        auto pin = CreateFileW((tmp / "PFTemporaryDirectory-fresh").c_str(), GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        require(pin != INVALID_HANDLE_VALUE);
        require(swap(b).error);
        CloseHandle(pin);
        require(fs::exists(tmp / "PFTemporaryDirectory/item") && user.currentDirectory() == "/private" + std::string(a));
        require(!swap(b).error);
        require(!fs::exists(tmp / "PFTemporaryDirectory/item") && fs::exists(tmp / "PFTemporaryDirectory-fresh/item"));
        require(user.currentDirectory() == b && user.guestPath(dir.value) == b);
        auto item = user.open("item", O_RDONLY_, false, int32_t(dir.value));
        require(!item.error);
        user.close(item.value);
        auto moved = user.open(b, O_DIRECTORY_);
        stat64_ st{};
        BootMemory::FileOwner key{};
        require(!moved.error && !user.stat(moved.value, st, &key).error);
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner != nullptr);
            auto owner = pool->findOwner(key);
            require(owner && owner->uid == 501 && owner->privateMode == 0700);
        }
        user.close(moved.value);
        require(!swap(b).error && fs::exists(tmp / "PFTemporaryDirectory/item"));
        require(user.currentDirectory() == "/private" + std::string(a));
        require(swap("/var/mobile/tmp/PFTemporaryDirectory/item").error);
        require(bool(std::ofstream(tmp / "left") << "left"));
        require(bool(std::ofstream(tmp / "right") << "right"));
        require(swap("/var/mobile/tmp/left").value == ENOTSUP_);
        auto exchangeFiles = [&] {
            return user.rename("/var/mobile/tmp/left", AT_FDCWD_, "/var/mobile/tmp/right", AT_FDCWD_, 2);
        };
        require(exchangeFiles().value == EACCES_);
        grant(Acl::addFile | Acl::deleteChild);
        require(!exchangeFiles().error);
        std::string content;
        require(bool(std::ifstream(tmp / "left") >> content) && content == "right");
        require(bool(std::ifstream(tmp / "right") >> content) && content == "left");
        for (auto& entry : fs::directory_iterator(tmp))
            require(!entry.path().filename().wstring().starts_with(L".iuwp-swap-"));
    }
    fs::remove_all(root);
}

static void checkTimezoneLinks() {
    namespace fs = std::filesystem;
    using namespace idroid::darwin;
    auto root = fs::absolute("build") / ("tz-fixture-" + std::to_string(GetCurrentProcessId()));
    require(fs::create_directory(root));
    Mounts paths;
    paths.init = true;
    paths.sysroot = root;
    paths.systemData = root / "var";
    fs::create_directories(paths.systemData / "db/timezone");
    fs::create_directories(paths.systemData / "mobile/tmp");
    for (auto name : {"usr/share/zoneinfo.default/+VERSION", "usr/share/icu/icutzformat.txt",
                      "usr/share/zoneinfo.default/America/Los_Angeles"}) {
        fs::create_directories((root / name).parent_path());
        require(bool(std::ofstream(root / name) << "fixture"));
    }
    {
        Files writer, reader;
        writer.mount(paths);
        reader.mount(paths);
        auto shared = std::make_shared<BootMemory>();
        writer.setDataIdentity(shared, {});
        Mounts::Credentials user{};
        user.uid = 501;
        reader.setDataIdentity(shared, user);
        {
            fs::create_directories(paths.systemData / "mobile/Media/PhotoData/Caches");
            fs::create_directories(paths.systemData / "mobile/Library/chronod/icons");
            // 24C69 assetsd uses O_SYNC | O_CREAT | O_EXCL and an open-time
            // flock. Contention must neither truncate the file nor leak an fd.
            {
                constexpr auto job = "/var/mobile/Media/PhotoData/imagewriter";
                constexpr auto alias = "/private/var/mobile/Media/PhotoData/imagewriter";
                require(reader.open(job, 0x24).value == ENOENT_);
                auto marker = reader.open(job, 0xaa1, false, AT_FDCWD_, 0644);
                require(!marker.error);
                std::string unused;
                require(reader.control(marker.value, 3, 0, unused).value == 0x81);
                char payload[] = "job";
                require(reader.transfer(marker.value, true, payload, 3).value == 3);
                require(reader.open(alias, 0xaa1).value == EEXIST_);
                require(reader.open(alias, 0x24).value == EAGAIN_);
                require(reader.open(alias, O_TRUNC_ | O_WRONLY_ | O_NONBLOCK_ | O_SHLOCK_).value == EAGAIN_);
                auto copy = reader.duplicate(int(marker.value));
                require(!copy.error && !reader.close(marker.value, true).error);
                auto plain = reader.open(alias, O_RDONLY_);
                require(!plain.error && plain.value == marker.value);
                char kept[3]{};
                require(reader.transfer(plain.value, false, kept, 3).value == 3 && !std::memcmp(payload, kept, 3));
                require(reader.flock(plain.value, 5).value == EAGAIN_);
                require(!reader.close(copy.value, true).error && !reader.flock(plain.value, 5).error);
                auto second = reader.open(job, O_NONBLOCK_ | O_SHLOCK_);
                require(!second.error && !reader.close(plain.value, true).error);
                require(reader.open(job, 0x24).value == EAGAIN_);
                require(!reader.close(second.value, true).error);
                auto notes = reader.open(job, 0x220);
                require(!notes.error && !reader.close(notes.value, true).error);
                require(reader.open(job, O_SHLOCK_ | O_EXLOCK_).value == EINVAL_);
                require(!reader.change(Files::Change::unlink, job, AT_FDCWD_).error);
                auto transaction = reader.open(job, 0xa91);
                require(!transaction.error && !reader.close(transaction.value, true).error);
                require(!reader.change(Files::Change::unlink, job, AT_FDCWD_).error);
            }
            const std::string icons = "/var/mobile/Library/chronod/icons/";
            const std::string photos = "/var/mobile/Media/PhotoData/Caches/";
            const std::string marker = "CreateDatabase_20261229-130303-08:00";
            const std::string icon = "\u01ac\1\x15::com.apple.Preferences.heic";
            auto listed = [&](const std::string& dir, const std::string& name) {
                auto fd = reader.open(dir, O_DIRECTORY_);
                require(!fd.error);
                std::array<uint8_t, 4096> buf{};
                uint64_t base = 0;
                auto n = reader.entries(fd.value, buf, base);
                reader.close(fd.value);
                require(!n.error && n.value <= buf.size());
                return std::string_view(reinterpret_cast<char*>(buf.data()), n.value).find(name) != std::string_view::npos;
            };
            auto mark = reader.open(photos + marker, O_CREAT_ | O_TRUNC_ | O_WRONLY_);
            require(!mark.error);
            reader.close(mark.value);
            require(listed(photos, marker));
            const auto temporary = icons + "." + icon + "-mJ9EwM";
            auto out = reader.open(temporary, O_WRONLY_ | O_CREAT_ | O_EXCL_);
            require(!out.error);
            reader.close(out.value);
            require(listed(icons, "." + icon + "-mJ9EwM"));
            require(!reader.rename(temporary, AT_FDCWD_, icons + icon, AT_FDCWD_, 0).error);
            require(listed(icons, icon));
            auto in = reader.open(icons + icon, O_RDONLY_);
            require(!in.error);
            reader.close(in.value);
            for (auto bad : {photos + marker + ":stream", photos + "CreateDatabase_20261229-130303-08:xx",
                             icons + marker, photos + icon, icons + icon + ":$DATA",
                             icons + "\u01ac\1\x14::com.apple.Preferences.heic",
                             icons + "SC\uf03aICcom.apple.Preferences.heic",
                             icons + "SC_ICC~1.HEI", photos + "SC_CRE~1"})
                require(reader.open(bad, O_RDONLY_).value == EACCES_);
        }
        {
            constexpr auto keyDir = "/Library/Keychains";
            require(reader.prepareSystemKeychainDirectory().value == EPERM_);
            require(!writer.prepareSystemKeychainDirectory().error);
            require(writer.change(Files::Change::mkdir, keyDir, AT_FDCWD_, 0755).value == EEXIST_);
            require(reader.open(keyDir, O_DIRECTORY_).value == EACCES_);
            Files service;
            service.mount(paths);
            service.setDataIdentity(shared, Mounts::Credentials{64, 64, 1, {64}});
            auto folder = service.open(keyDir, O_DIRECTORY_);
            stat64_ metadata{};
            BootMemory::FileOwner key{};
            require(!folder.error && !service.stat(folder.value, metadata, &key).error);
            auto owned = [&](unsigned mode) {
                BootMemory::Lock lock(*shared);
                auto owner = lock.owner ? shared->findOwner(key) : nullptr;
                return owner && owner->uid == 64 && owner->gid == 64 && owner->hasMode() &&
                       owner->privateMode == mode;
            };
            require(owned(0700));
            // A long metadata publication must not turn an existing directory
            // into EAGAIN, or let a competing open bypass its permissions.
            std::atomic<bool> locked{false};
            std::thread publisher([&] {
                BootMemory::FileLock hold(*shared);
                locked.store(true);
                if (hold.owner) Sleep(1800);
            });
            while (!locked.load()) std::this_thread::yield();
            auto duplicate = writer.change(Files::Change::mkdir, keyDir, AT_FDCWD_, 0755);
            publisher.join();
            require(duplicate.error && duplicate.value == EEXIST_ && owned(0700));
            {
                BootMemory::FileLock exclusive(*shared);
                BootMemory::Lock blocked(*shared, 5);
                require(exclusive.owner && !blocked.owner);
            }
            require(reader.open(keyDir, O_DIRECTORY_).value == EACCES_);
            auto probe = service.open("/var/Keychains/probe", O_CREAT_ | O_RDWR_);
            require(!probe.error);
            service.close(probe.value);
            require(!service.setDataMode(folder.value, 0710).error);
            require(writer.prepareSystemKeychainDirectory().value == EEXIST_);
            require(owned(0710));
            service.close(folder.value);
        }
        constexpr auto path = "/var/db/timezone/zoneinfo", target = "/usr/share/zoneinfo.default";
        require(reader.timezoneLink(target, path).error);
        require(writer.timezoneLink("/tmp", path).error);
        require(writer.timezoneLink(target, "/var/db/other").error);
        require(!writer.timezoneLink(target, path).error);
        require(writer.timezoneLink(target, path).value == EEXIST_);
        std::string_view link;
        require(!reader.readLink(path, AT_FDCWD_, link).error && link == target);
        stat64_ info{};
        require(reader.timezoneLinkStatus(path, info) && info.mode == 0120777);
        auto fd = reader.open("/usr/share/zoneinfo/America/Los_Angeles", 0);
        require(!fd.error);
        reader.close(fd.value);
        require(!fs::exists(paths.systemData / "db/timezone/zoneinfo"));
        require(!writer.change(Files::Change::unlink, path, AT_FDCWD_).error);
        require(!reader.timezoneLinkStatus(path, info));
        // The same file IDs and shared mode table are visible to both
        // processes, including through the /var alias and after rename.
        constexpr auto dir = "/var/db/owned", file = "/var/db/owned/a";
        user.gid = user.groups[0] = 501;
        reader.setDataIdentity(shared, user);
        require(!writer.change(Files::Change::mkdir, dir, AT_FDCWD_).error);
        auto folder = writer.open(dir, O_DIRECTORY_);
        require(!folder.error);
        auto created = writer.open(file, O_CREAT_ | O_RDWR_);
        require(!created.error);
        require(!writer.setDataMode(folder.value, 0700).error);
        DirectoryPort record{};
        require(writer.exportDirectory(created.value, record).error);
        writer.setGuard(folder.value, 123, 8);
        require(writer.exportDirectory(folder.value, record).error);
        writer.setGuard(folder.value, 0, 0);
        require(!writer.exportDirectory(folder.value, record).error);
        require(reader.importDirectory(record).value == EACCES_);
        require(reader.open(file, 0).value == EACCES_);
        require(reader.open("/private/var/db/owned", O_DIRECTORY_).value == EACCES_);
        require(reader.change(Files::Change::unlink, file, AT_FDCWD_).value == EACCES_);
        require(!writer.setDataMode(folder.value, 0755).error);
        // NTFS may tunnel the destination's creation time onto a replacement.
        // The incoming inode must keep its own virtual permissions and xattrs.
        for (bool unlinkFirst : {false, true}) {
            const auto dst = unlinkFirst ? "/var/db/owned/deleted.plist" : "/var/db/owned/current.plist";
            const auto src = unlinkFirst ? "/var/db/owned/tmp2" : "/var/db/owned/tmp1";
            auto old = writer.open(dst, O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0644);
            require(!old.error);
            writer.close(old.value);
            Sleep(25); // Make the old and new file creation times distinct.
            auto fresh = writer.open(src, O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
            BootMemory::FileOwner before{}, after{};
            require(!fresh.error && !writer.stat(fresh.value, info, &before).error);
            writer.close(fresh.value);
            auto owner = shared->findOwner(before);
            require(owner && owner->privateMode == 0600);
            owner->backup[0].present = true;
            if (unlinkFirst) require(!writer.change(Files::Change::unlink, dst, AT_FDCWD_).error);
            require(!writer.rename(src, AT_FDCWD_, dst, AT_FDCWD_, unlinkFirst ? 4 : 0).error);
            auto moved = writer.open(dst, O_RDONLY_);
            require(!moved.error && !writer.stat(moved.value, info, &after).error);
            writer.close(moved.value);
            require(reader.open(dst, O_RDONLY_).value == EACCES_);
            require(shared->findOwner(after) == owner && owner->backup[0].present);
            require(after.created == before.created);
        }
        {
            constexpr auto reservation = "/var/db/owned/reserved.plist";
            auto create = [&] { return writer.open(reservation, O_CREAT_, false, AT_FDCWD_, 0600); };
            auto first = create();
            auto metadata = writer.open(reservation, 0, true);
            require(!first.error && !metadata.error && writer.holdsNewPlaceholder(metadata.value));
            auto reopen = create();
            require(!reopen.error);
            writer.close(first.value, true);
            require(!writer.holdsNewPlaceholder(metadata.value));
            writer.close(metadata.value);
            writer.close(reopen.value, true);
            require(!writer.change(Files::Change::unlink, reservation, AT_FDCWD_).error);
            first = create();
            require(!first.error && !writer.rename(reservation, AT_FDCWD_, "/var/db/owned/moved.plist",
                                                    AT_FDCWD_, 0).error);
            metadata = writer.open("/var/db/owned/moved.plist", 0, true);
            require(!metadata.error && !writer.holdsNewPlaceholder(metadata.value));
            writer.close(metadata.value);
            writer.close(first.value, true);
            require(!writer.change(Files::Change::unlink, "/var/db/owned/moved.plist", AT_FDCWD_).error);
        }
        // Container roots grant the systemusers group addition, but not
        // removal. Full inherited permissions apply only to new children.
        BootMemory::GroupAcl grant{299, 0x624, 0x3ffe};
        require(!writer.setDirectoryAcl(folder.value, grant).error);
        constexpr auto child = "/var/db/owned/Library";
        require(reader.change(Files::Change::mkdir, child, AT_FDCWD_, 0700).value == EACCES_);
        user.groups[1] = 299;
        user.groupCount = 2;
        reader.setDataIdentity(shared, user);
        require(!reader.change(Files::Change::mkdir, child, AT_FDCWD_, 0700).error);
        require(reader.change(Files::Change::unlink, file, AT_FDCWD_).value == EACCES_);
        auto inheritedFile = writer.open("/var/db/owned/Library/item", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
        require(!inheritedFile.error);
        writer.close(inheritedFile.value);
        auto viaGroup = reader.open("/var/db/owned/Library/item", O_RDWR_);
        require(!viaGroup.error);
        reader.close(viaGroup.value);
        auto childFd = reader.open(child, O_DIRECTORY_);
        require(!childFd.error && reader.setDirectoryAcl(childFd.value, {}).value == EPERM_);
        reader.close(childFd.value);
        user.groupCount = 1;
        reader.setDataIdentity(shared, user);
        require(reader.open("/var/db/owned/Library/item", O_RDWR_).value == EACCES_);
        require(!writer.change(Files::Change::unlink, "/var/db/owned/Library/item", AT_FDCWD_).error);
        require(!writer.change(Files::Change::rmdir, child, AT_FDCWD_).error);
        require(!writer.setDirectoryAcl(folder.value, {}).error);
        auto reopenedDir = reader.importDirectory(record);
        require(!reopenedDir.error && (reader.descriptorFlags(reopenedDir.value) & 1));
        auto relativeFile = reader.open("a", 0, false, int32_t(reopenedDir.value));
        require(!relativeFile.error);
        reader.close(relativeFile.value);
        reader.close(reopenedDir.value);
        record.fileId[0] ^= 1;
        require(reader.importDirectory(record).value == ENOENT_);
        {
            auto temp = writer.open(".tmp.test", O_RDWR_ | O_CREAT_ | O_EXCL_ | O_CLOEXEC_,
                                    false, int32_t(folder.value), 0600);
            require(!temp.error && !writer.exportTemp(temp.value));
            require(!writer.change(Files::Change::unlink, ".tmp.test", int32_t(folder.value)).error);
            writer.setGuard(temp.value, 123, 8);
            require(!writer.exportTemp(temp.value));
            writer.setGuard(temp.value, 0, 0);
            auto original = writer.exportTemp(temp.value);
            HANDLE copy = nullptr;
            require(original && DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &copy,
                                                 0, FALSE, DUPLICATE_SAME_ACCESS));
            writer.close(temp.value);
            auto imported = reader.importDataFile(copy);
            require(!imported.error && reader.descriptorFlags(imported.value) == 1);
            require(reader.exportTemp(imported.value) == copy);
            require(!reader.stat(imported.value, info).error);
            reader.close(imported.value);
        }
        require(reader.open("/var/db/owned/b", O_CREAT_ | O_RDWR_).value == EACCES_);
        require(!writer.setDataMode(created.value, 0600).error);
        require(reader.open(file, 0).value == EACCES_);
        auto metadata = reader.open(file, 0, true);
        require(!metadata.error && !reader.exportReader(metadata.value));
        require(!metadata.error && reader.setDataMode(metadata.value, 0777).value == EPERM_);
        reader.close(metadata.value);
        require(!writer.setDataMode(created.value, 0644).error);
        auto read = reader.open(file, O_RDONLY_);
        require(!read.error);
        require(!writer.exportReader(created.value) && !writer.exportReader(folder.value));
        {
            constexpr auto scratch = "/var/mobile/tmp/timeline";
            auto out = writer.open(scratch, O_CREAT_ | O_WRONLY_, false, AT_FDCWD_, 0600);
            require(!out.error && !writer.exportReader(out.value));
            writer.setGuard(out.value, 123, 8);
            require(!writer.exportNamedFile(out.value, true));
            writer.setGuard(out.value, 0, 0);
            HANDLE copy = nullptr;
            auto handle = writer.exportNamedFile(out.value, true);
            require(handle && DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy,
                                              0, FALSE, DUPLICATE_SAME_ACCESS));
            auto guest = std::string(writer.guestPath(out.value));
            writer.close(out.value);
            require(!writer.change(Files::Change::unlink, scratch, AT_FDCWD_).error);
            auto in = reader.importDataFile(copy, guest, true);
            require(!in.error && reader.allowed(in.value, true) && !reader.allowed(in.value, false));
            require(reader.descriptorFlags(in.value) == 1 && !reader.exportReader(in.value));
            require(reader.exportNamedFile(in.value, true) == copy);
            reader.close(in.value);
            auto outside = writer.open(file, O_WRONLY_);
            require(!outside.error && !writer.exportNamedFile(outside.value, true));
            writer.close(outside.value);
        }
        reader.setGuard(read.value, 123, 8);
        require(!reader.exportReader(read.value));
        reader.setGuard(read.value, 0, 0);
        HANDLE borrowed = reader.exportReader(read.value), duplicate = nullptr;
        require(borrowed && DuplicateHandle(GetCurrentProcess(), borrowed, GetCurrentProcess(), &duplicate,
                                            0, FALSE, DUPLICATE_SAME_ACCESS));
        auto received = writer.importDataFile(duplicate, reader.guestPath(read.value));
        require(!received.error && writer.allowed(received.value, false) && !writer.allowed(received.value, true));
        require(writer.descriptorFlags(received.value) == 1 && writer.guestPath(received.value) == reader.guestPath(read.value));
        writer.close(received.value);
        reader.close(read.value);
        require(reader.open(file, O_WRONLY_ | O_TRUNC_).value == EACCES_);
        require(!writer.setDataMode(created.value, 0).error);
        require(writer.setDataMode(created.value, 04755).value == ENOTSUP_);
        writer.close(created.value);
        writer.close(folder.value);
        require(!writer.rename(file, AT_FDCWD_, "/var/db/owned/renamed", AT_FDCWD_, 0).error);
        require(reader.open("/var/db/owned/renamed", 0).value == EACCES_);
        require(!reader.change(Files::Change::mkdir, "/var/db/user", AT_FDCWD_).error);
        auto userDir = reader.open("/var/db/user", O_DIRECTORY_);
        require(!userDir.error && !reader.setDataMode(userDir.value, 0700).error);
        reader.close(userDir.value);
    }
    paths.systemData = root / "idroid";
    paths.servicePolicy = root / "policy.tsv";
    fs::create_directories(paths.systemData / "db/timezone");
    constexpr auto local = "/var/db/timezone/localtime";
    constexpr auto choice = "/var/db/timezone/zoneinfo/America/Los_Angeles";
    {
        Files missing;
        missing.mount(paths);
        missing.setDataIdentity(std::make_shared<BootMemory>(), {});
        stat64_ info{};
        require(!missing.timezoneLinkStatus(local, info));
    }
    require(bool(std::ofstream(root / "usr/share/zoneinfo.default/UTC") << "UTC"));
    {
        Files init, worker;
        init.mount(paths);
        auto shared = std::make_shared<BootMemory>();
        init.setDataIdentity(shared, {});
        auto child = paths;
        child.servicePolicy.clear();
        child.init = false;
        child.systemParent = 1;
        child.systemPid = 2;
        worker.mount(child);
        worker.setDataIdentity(shared, Mounts::Credentials{501, 501, 1, {501}});
        std::string_view link;
        stat64_ info{};
        require(!worker.readLink(local, AT_FDCWD_, link).error && link == "/usr/share/zoneinfo/UTC");
        require(worker.timezoneLinkStatus(local, info) && info.size == int64_t(link.size()));
        auto fd = worker.open("/etc/localtime", 0);
        require(!fd.error);
        worker.close(fd.value);
        require(!fs::exists(paths.systemData / "db/timezone/localtime"));
        require(init.timezoneLink(choice, local).value == EEXIST_);
        require(!init.change(Files::Change::unlink, local, AT_FDCWD_).error);
        require(!worker.timezoneLinkStatus(local, info));
        require(!init.timezoneLink(choice, local).error);
    }
    {
        Files next;
        next.mount(paths);
        next.setDataIdentity(std::make_shared<BootMemory>(), {});
        std::string_view link;
        require(!next.readLink(local, AT_FDCWD_, link).error && link == choice);
    }
    fs::remove_all(root);
}

static void writeRawFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(bool(out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()))));
}

static std::vector<uint8_t> readRawFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    require(bool(in));
    return {std::istreambuf_iterator<char>(in), {}};
}

// 24C69 PosterUIFoundation writes two NSInteger orientations, a CGFloat
// scale and the one-byte snapshot version after saving Composite.atx.
static constexpr struct {
    const char* name;
    uint16_t length;
    uint64_t value;
} snapshotProperties[] = {
    {"kPaperboardIOSurfaceInterfaceOrientationPropertiesKey", 8, 1},
    {"kPaperboardIOSurfaceDeviceOrientationPropertiesKey", 8, 2},
    {"kPaperboardIOSurfaceDeviceScalePropertiesKey", 8, std::bit_cast<uint64_t>(3.0)},
    {"kPaperboardIOSurfaceSnapshotVersionPropertiesKey", 1, 15},
};
static_assert(BootMemory::snapshotBase == BootMemory::birthTime + 1);
static_assert(BootMemory::snapshotBase + std::size(snapshotProperties) == BootMemory::opaqueKeys);
static_assert(BootMemoryPersistence::snapshotVersion == 8);

static void verifyPersistedFixture(const std::filesystem::path& root, const std::filesystem::path& volA,
                                   const std::filesystem::path& volB,
                                   const BootMemory::FileOwner& dirKey,
                                   const BootMemory::FileOwner& zeroModeKey,
                                   const BootMemory::FileOwner& aclChildKey,
                                   const BootMemory::FileOwner& untrackedKey,
                                   const BootMemory::FileOwner& volBKey) {
    using namespace idroid::darwin;
    auto makePaths = [&](const std::filesystem::path& data) {
        Mounts p;
        p.init = true;
        p.sysroot = root;
        p.systemData = data;
        return p;
    };

    // Reload volA into a completely fresh BootMemory and verify exact round-trip.
    auto reloaded = std::make_shared<BootMemory>();
    Files rootFs, userFs;
    auto pathsA = makePaths(volA);
    rootFs.mount(pathsA);
    userFs.mount(pathsA);
    rootFs.setDataIdentity(reloaded, {});
    Mounts::Credentials user{501, 501, 1, {501}};
    userFs.setDataIdentity(reloaded, user);

    // Ephemeral state must start clean after reload.
    require(reloaded->count == 0 && reloaded->used == 0 && reloaded->semCount == 0 && reloaded->busy == 0);

    // timezoneLinks: zoneinfo (1) + localtime (4) persisted; icutz (2) was unlinked before reload.
    require(InterlockedCompareExchange(&reloaded->timezoneLinks, 0, 0) == (1 | 4));
    stat64_ tzInfo{};
    require(userFs.timezoneLinkStatus("/var/db/timezone/zoneinfo", tzInfo) && tzInfo.mode == 0120777);
    require(!userFs.timezoneLinkStatus("/var/db/timezone/icutz", tzInfo));
    require(userFs.timezoneLinkStatus("/var/db/timezone/localtime", tzInfo));
    std::string_view linkTarget;
    require(!userFs.readLink("/var/db/timezone/zoneinfo", AT_FDCWD_, linkTarget).error &&
            linkTarget == "/usr/share/zoneinfo.default");

    // Verify FileOwner entries directly.
    {
        BootMemory::Lock lock(*reloaded);
        require(lock.owner != nullptr);

        auto* d = reloaded->findOwner(dirKey);
        require(d && d->uid == 64 && d->gid == 64 && d->modeSet && d->privateMode == 0750);
        require(d->acl.gid == 299 && d->acl.rights == 0x62c && d->acl.children == 0x3ffe && !d->acl.inherited);
        // backup[0]: zero-length present attribute.
        require(d->backup[0].present && d->backup[0].length == 0);
        // backup[1]: full 64-byte attribute.
        require(d->backup[1].present && d->backup[1].length == 64);
        for (uint8_t i = 0; i < 64; ++i) require(d->backup[1].bytes[i] == uint8_t(0xa0u + i));

        // All MCM, PosterBoard and Chrono keys round-trip (including 0-byte and 512-byte values).
        for (unsigned k = 0; k < BootMemory::cloudDatabaseUUID; ++k) {
            auto* id = reloaded->identityFor(*d, k, false);
            require(id && id->present);
            const uint16_t expectedLen = k == 0 ? 0 : k == 4 ? 512 : uint16_t(17 + k * 5);
            require(id->length == expectedLen);
            for (uint16_t b = 0; b < expectedLen; ++b)
                require(id->bytes[b] == uint8_t((k * 31u + b) & 0xffu));
        }

        // chmod(0000) keeps modeSet == true and privateMode == 0.
        auto* z = reloaded->findOwner(zeroModeKey);
        require(z && z->uid == 0 && z->gid == 0 && z->modeSet && z->privateMode == 0 && z->hasMode());

        // Inherited ACL on child directory preserved.
        auto* c = reloaded->findOwner(aclChildKey);
        require(c && c->uid == 501 && c->gid == 501 && c->acl.inherited &&
                c->acl.gid == 299 && c->acl.rights == 0x3ffe && c->acl.children == 0x3ffe);

        // Untracked mode (modeSet == false, privateMode == 0) preserved distinctly.
        auto* u = reloaded->findOwner(untrackedKey);
        require(u && u->uid == 33 && u->gid == 33 && !u->modeSet && u->privateMode == 0 && !u->hasMode());
        auto* uuid = reloaded->identityFor(*u, BootMemory::cloudDatabaseUUID);
        require(uuid && uuid->present && uuid->length == 16);
        for (unsigned i = 0; i < 16; ++i) require(uuid->bytes[i] == uint8_t(i * 17));
        require(!reloaded->identityFor(*d, BootMemory::cloudDatabaseUUID));

        // volB entry must NOT exist in volA.
        require(!reloaded->findOwner(volBKey));
    }

    // Verify live VFS enforcement after reload (chmod(0), ACL grant, reserved file protection).
    require(userFs.open("/var/db/persist/zero", O_RDONLY_).value == EACCES_);
    require(userFs.open("/var/db/persist/dir", O_DIRECTORY_).value == EACCES_);
    user.groups[1] = 299;
    user.groupCount = 2;
    userFs.setDataIdentity(reloaded, user);
    auto allowedChild = userFs.open("/var/db/persist/dir/child", O_DIRECTORY_);
    require(!allowedChild.error);
    userFs.close(allowedChild.value);

    // Guest (even uid 0) must not access or enumerate the persistence file.
    require(rootFs.open("/private/var/.iuwp-boot-memory.bin", O_RDONLY_).value == EACCES_);
    require(rootFs.open("/var/.IUWP-BOOT-MEMORY.BIN", O_RDONLY_).value == EACCES_);
    require(rootFs.open("/var/.iuwp-boot-memory.bin.tmp.1.1", O_RDONLY_).value == EACCES_);
    require(rootFs.change(Files::Change::unlink, "/var/.iuwp-boot-memory.bin", AT_FDCWD_).value == EACCES_);
    require(rootFs.rename("/var/db/persist/zero", AT_FDCWD_, "/var/.iuwp-boot-memory.bin", AT_FDCWD_, 0).value == EACCES_);
    auto varFd = rootFs.open("/private/var", O_DIRECTORY_);
    require(!varFd.error);
    std::vector<uint8_t> dirBuf(4096);
    uint64_t cookie = 0;
    auto list = rootFs.entries(varFd.value, dirBuf, cookie);
    require(!list.error);
    size_t pos = 0;
    while (pos < list.value) {
        uint16_t recLen = 0, nameLen = 0;
        std::memcpy(&recLen, dirBuf.data() + pos + 16, 2);
        std::memcpy(&nameLen, dirBuf.data() + pos + 18, 2);
        std::string_view entry(reinterpret_cast<const char*>(dirBuf.data() + pos + 21), nameLen);
        require(entry.find(".iuwp-boot-memory") == entry.npos);
        pos += recLen;
    }
    rootFs.close(varFd.value);

    // Verify volB isolation.
    auto reloadedB = std::make_shared<BootMemory>();
    Files rootB;
    rootB.mount(makePaths(volB));
    rootB.setDataIdentity(reloadedB, {});
    require(InterlockedCompareExchange(&reloadedB->timezoneLinks, 0, 0) == 2);
    {
        BootMemory::Lock lock(*reloadedB);
        require(reloadedB->ownerCount == 1);
        auto* b = reloadedB->findOwner(volBKey);
        require(b && b->uid == 501 && b->gid == 501 && b->modeSet && b->privateMode == 0640);
        require(!reloadedB->findOwner(dirKey));
        require(!reloadedB->findOwner(zeroModeKey));
    }
}

static void checkBootMemoryPersistence() {
    namespace fs = std::filesystem;
    using namespace idroid::darwin;
    auto root = fs::absolute("build") / ("persist-fixture-" + std::to_string(GetCurrentProcessId()));
    fs::remove_all(root);
    require(fs::create_directories(root));
    auto volA = root / "volA";
    auto volB = root / "volB";
    auto volBad = root / "volBad";
    auto volBounds = root / "volBounds";
    for (auto& d : {volA, volB, volBad, volBounds}) require(fs::create_directories(d));
    require(fs::create_directories(volA / "db/timezone"));
    require(fs::create_directories(volB / "db/timezone"));
    for (auto name : {"usr/share/zoneinfo.default/+VERSION", "usr/share/icu/icutzformat.txt",
                      "usr/share/zoneinfo.default/America/Los_Angeles"}) {
        fs::create_directories((root / name).parent_path());
        require(bool(std::ofstream(root / name) << "fixture"));
    }

    // 1. No-op when --system-data is not set.
    {
        Files noData;
        Mounts p;
        p.init = true;
        p.sysroot = root;
        noData.mount(p);
        auto pool = std::make_shared<BootMemory>();
        noData.setDataIdentity(pool, {});
        require(noData.persistDataIdentityLocked(true));
        require(!fs::exists(BootMemoryPersistence::filePath(root)));
    }

    BootMemory::FileOwner dirKey{}, zeroModeKey{}, aclChildKey{}, untrackedKey{}, volBKey{};
    {
        Mounts pathsA;
        pathsA.init = true;
        pathsA.sysroot = root;
        pathsA.systemData = volA;
        auto poolA = std::make_shared<BootMemory>();
        Files writer, userWriter;
        writer.mount(pathsA);
        userWriter.mount(pathsA);
        writer.setDataIdentity(poolA, {});
        Mounts::Credentials user{501, 501, 2, {501, 299}};
        userWriter.setDataIdentity(poolA, user);

        // Seed ephemeral state that MUST NOT be persisted.
        {
            BootMemory::Lock lock(*poolA);
            require(lock.owner != nullptr);
            std::memcpy(poolA->objects[0].name, "ephemeral", 10);
            poolA->count = 1;
            poolA->used = 4096;
        }
        {
            BootMemory::Semaphore* sem = nullptr;
            uint32_t g = 0;
            require(BootSemaphores::open(*poolA, "/eph", BootSemaphores::oCreat, 0600, 1, 0, &g, 1, sem) == 0);
        }

        // Timezone links: create all 3, unlink icutz.
        require(!writer.timezoneLink("/usr/share/zoneinfo.default", "/var/db/timezone/zoneinfo").error);
        require(!writer.timezoneLink("/usr/share/icu", "/var/db/timezone/icutz").error);
        require(!writer.timezoneLink("/var/db/timezone/zoneinfo/America/Los_Angeles", "/var/db/timezone/localtime").error);
        require(!writer.change(Files::Change::unlink, "/var/db/timezone/icutz", AT_FDCWD_).error);

        // Create dirs/files with chmod(0), ACLs, inherited ACLs, untracked mode, backup xattrs, and all 5 MCM keys.
        require(!writer.change(Files::Change::mkdir, "/var/db/persist", AT_FDCWD_, 0755).error);
        require(!writer.change(Files::Change::mkdir, "/var/db/persist/dir", AT_FDCWD_, 0750).error);
        auto dirFd = writer.open("/var/db/persist/dir", O_DIRECTORY_);
        require(!dirFd.error);
        stat64_ info{};
        require(!writer.stat(dirFd.value, info, &dirKey).error);
        require(!writer.setDirectoryAcl(dirFd.value, BootMemory::GroupAcl{299, 0x62c, 0x3ffe}).error);
        writer.close(dirFd.value);

        require(!userWriter.change(Files::Change::mkdir, "/var/db/persist/dir/child", AT_FDCWD_, 0700).error);
        auto childFd = userWriter.open("/var/db/persist/dir/child", O_DIRECTORY_);
        require(!childFd.error);
        require(!userWriter.stat(childFd.value, info, &aclChildKey).error);
        userWriter.close(childFd.value);

        auto zeroFd = writer.open("/var/db/persist/zero", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0644);
        require(!zeroFd.error);
        require(!writer.stat(zeroFd.value, info, &zeroModeKey).error);
        require(!writer.setDataMode(zeroFd.value, 0).error);
        writer.close(zeroFd.value);

        auto untrackedFd = writer.open("/var/db/persist/untracked", O_CREAT_ | O_RDWR_);
        require(!untrackedFd.error);
        require(!writer.stat(untrackedFd.value, info, &untrackedKey).error);
        writer.close(untrackedFd.value);

        // Exercise the keys available through the CloudKit format.
        {
            BootMemory::FileLock lock(*poolA);
            require(lock.owner != nullptr);
            auto* d = poolA->findOwner(dirKey);
            require(d != nullptr);
            d->uid = 64;
            d->gid = 64;
            d->backup[0].present = true;
            d->backup[0].length = 0;
            d->backup[1].present = true;
            d->backup[1].length = 64;
            for (uint8_t i = 0; i < 64; ++i) d->backup[1].bytes[i] = uint8_t(0xa0u + i);
            for (unsigned k = 0; k < BootMemory::cloudDatabaseUUID; ++k) {
                auto* id = poolA->identityFor(*d, k, true);
                require(id != nullptr);
                const uint16_t len = k == 0 ? 0 : k == 4 ? 512 : uint16_t(17 + k * 5);
                id->present = true;
                id->length = len;
                for (uint16_t b = 0; b < len; ++b) id->bytes[b] = uint8_t((k * 31u + b) & 0xffu);
            }
            // Exercise free-list reuse by inserting & removing on untrackedKey.
            auto* u = poolA->findOwner(untrackedKey);
            require(u != nullptr);
            u->uid = 33;
            u->gid = 33;
            auto* tmpId = poolA->identityFor(*u, 2, true);
            require(tmpId != nullptr);
            tmpId->present = true;
            tmpId->length = 4;
            poolA->removeIdentity(*u, 2);
            auto* uuid = poolA->identityFor(*u, BootMemory::cloudDatabaseUUID, true);
            require(uuid && uuid == tmpId);
            uuid->present = true;
            uuid->length = 16;
            for (unsigned i = 0; i < 16; ++i) uuid->bytes[i] = uint8_t(i * 17);
            require(writer.persistDataIdentityLocked(true));
        }

        // Persist distinct state into volB.
        Mounts pathsB;
        pathsB.init = true;
        pathsB.sysroot = root;
        pathsB.systemData = volB;
        auto poolB = std::make_shared<BootMemory>();
        Files writerB;
        writerB.mount(pathsB);
        writerB.setDataIdentity(poolB, user);
        auto bFd = writerB.open("/var/onlyB", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0640);
        require(!bFd.error);
        require(!writerB.stat(bFd.value, info, &volBKey).error);
        writerB.close(bFd.value);
        // Set timezone bit 2 on volB via root handle.
        Files rootB;
        rootB.mount(pathsB);
        rootB.setDataIdentity(poolB, {});
        require(!rootB.timezoneLink("/usr/share/icu", "/var/db/timezone/icutz").error);
    }

    // Drop a stale temp file beside volA's committed file to confirm cleanup.
    const auto staleTmp = volA / L".iuwp-boot-memory.bin.tmp.99999.1";
    writeRawFile(staleTmp, {'j', 'u', 'n', 'k'});
    verifyPersistedFixture(root, volA, volB, dirKey, zeroModeKey, aclChildKey, untrackedKey, volBKey);
    require(!fs::exists(staleTmp));

    // Real cross-process round-trip: verify NTFS FILE_ID_INFO + creation time survive process exit.
    {
        wchar_t selfPath[MAX_PATH]{};
        require(GetModuleFileNameW(nullptr, selfPath, MAX_PATH) != 0);
        std::wstring cmd = L"\"" + std::wstring(selfPath) + L"\" --verify-persist \"" +
                           root.native() + L"\" \"" + volA.native() + L"\" \"" + volB.native() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        require(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
        require(WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0);
        DWORD exitCode = 1;
        require(GetExitCodeProcess(pi.hProcess, &exitCode) && exitCode == 0);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    // Deleting volA's persistence file must not affect volB.
    const auto validBytes = readRawFile(BootMemoryPersistence::filePath(volA));
    require(fs::remove(BootMemoryPersistence::filePath(volA)));
    {
        auto checkB = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volB, *checkB) == BootMemoryPersistence::Status::ok);
        require(InterlockedCompareExchange(&checkB->timezoneLinks, 0, 0) == 2 && checkB->ownerCount == 1);
    }

    // 2. Corrupt / truncated / wrong-version / oversized / invalid-record rejection tests.
    auto expectReject = [&](const std::vector<uint8_t>& blob) {
        auto target = BootMemoryPersistence::filePath(volBad);
        fs::remove_all(target);
        writeRawFile(target, blob);
        auto fresh = std::make_shared<BootMemory>();
        const char* reason = nullptr;
        auto status = BootMemoryPersistence::load(volBad, *fresh, &reason);
        require(status == BootMemoryPersistence::Status::corrupt);
        require(reason && *reason);
        require(fresh->ownerCount == 0 && fresh->identityCount == 0 &&
                InterlockedCompareExchange(&fresh->timezoneLinks, 0, 0) == 0);
    };
    auto copyHdr = [&](const std::vector<uint8_t>& src) {
        BootMemoryPersistence::Header h{};
        std::memcpy(&h, src.data(), sizeof h);
        return h;
    };
    auto applyHdr = [&](std::vector<uint8_t>& dst, const BootMemoryPersistence::Header& h) {
        std::memcpy(dst.data(), &h, sizeof h);
    };
    auto recomputeCrc = [&](std::vector<uint8_t>& dst) {
        auto h = copyHdr(dst);
        h.payloadSize = uint32_t(dst.size() - sizeof h);
        h.checksum = BootMemoryPersistence::crc32(dst.data() + sizeof h, h.payloadSize);
        applyHdr(dst, h);
    };

    require(copyHdr(validBytes).version == BootMemoryPersistence::cloudVersion);
    require(copyHdr(readRawFile(BootMemoryPersistence::filePath(volB))).version == BootMemoryPersistence::formatVersion);
    // Copying volA's valid blob into volBad (same volume serial, different rootFileId)
    // must be rejected cleanly with an explicit copied-volume diagnostic.
    {
        auto badPool = std::make_shared<BootMemory>();
        writeRawFile(BootMemoryPersistence::filePath(volBad), validBytes);
        const char* reason = nullptr;
        require(BootMemoryPersistence::load(volBad, *badPool, &reason) == BootMemoryPersistence::Status::corrupt);
        require(reason && std::string_view(reason) == "root directory file ID mismatch (copied volume)");
        require(badPool->ownerCount == 0 && badPool->identityCount == 0 &&
                InterlockedCompareExchange(&badPool->timezoneLinks, 0, 0) == 0);
    }

    // Legacy v1 file must be rejected cleanly (48-byte empty v1 as out-of-bounds;
    // v1 with payload >= 64 bytes as unsupported format version).
    {
        std::vector<uint8_t> v1Empty(48, 0);
        std::memcpy(v1Empty.data(), BootMemoryPersistence::magic, sizeof BootMemoryPersistence::magic);
        uint32_t ver = 1, hdrSize = 48;
        std::memcpy(v1Empty.data() + 8, &ver, 4);
        std::memcpy(v1Empty.data() + 12, &hdrSize, 4);
        auto badPool = std::make_shared<BootMemory>();
        const char* reason = nullptr;
        writeRawFile(BootMemoryPersistence::filePath(volBad), v1Empty);
        require(BootMemoryPersistence::load(volBad, *badPool, &reason) == BootMemoryPersistence::Status::corrupt);
        require(reason && *reason);

        std::vector<uint8_t> v1WithPayload(128, 0);
        std::memcpy(v1WithPayload.data(), BootMemoryPersistence::magic, sizeof BootMemoryPersistence::magic);
        std::memcpy(v1WithPayload.data() + 8, &ver, 4);
        std::memcpy(v1WithPayload.data() + 12, &hdrSize, 4);
        reason = nullptr;
        writeRawFile(BootMemoryPersistence::filePath(volBad), v1WithPayload);
        require(BootMemoryPersistence::load(volBad, *badPool, &reason) == BootMemoryPersistence::Status::corrupt);
        require(reason && std::string_view(reason) == "unsupported format version");
    }

    // Build a valid blob matching volBad's directory identity for single-field header corruption tests.
    FILE_ID_INFO badDirId{};
    require(BootMemoryPersistence::directoryIdentity(volBad, badDirId));
    auto volBadValidBytes = validBytes;
    {
        auto h = copyHdr(volBadValidBytes);
        std::memcpy(h.rootFileId, badDirId.FileId.Identifier, sizeof h.rootFileId);
        applyHdr(volBadValidBytes, h);
    }
    // Sanity check: volBadValidBytes loads cleanly when rootFileId matches.
    {
        auto okPool = std::make_shared<BootMemory>();
        writeRawFile(BootMemoryPersistence::filePath(volBad), volBadValidBytes);
        require(BootMemoryPersistence::load(volBad, *okPool, nullptr, false) == BootMemoryPersistence::Status::ok);
    }

    // Bad magic, version, headerSize, reserved, volumeSerial, rootFileId, timezoneLinks, ownerCount, identityCount.
    { auto b = volBadValidBytes; b[0] ^= 0xff; expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.version = BootMemoryPersistence::protectionVersion + 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.version = 4; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.version = 2; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.version = 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.headerSize = 48; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.reserved = 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.volumeSerial ^= 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.rootFileId[0] ^= 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.timezoneLinks = 8; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.ownerCount = BootMemory::ownerLimit + 1; applyHdr(b, h); expectReject(b); }
    { auto b = volBadValidBytes; auto h = copyHdr(b); h.identityCount = BootMemory::identityLimit + 1; applyHdr(b, h); expectReject(b); }
    // Checksum mismatch (single flipped bit in payload).
    { auto b = volBadValidBytes; b.back() ^= 1; expectReject(b); }
    // Truncated header, truncated payload, trailing byte.
    { std::vector<uint8_t> b(volBadValidBytes.begin(), volBadValidBytes.begin() + 16); expectReject(b); }
    { std::vector<uint8_t> b(volBadValidBytes.begin(), volBadValidBytes.end() - 1); expectReject(b); }
    { auto b = volBadValidBytes; b.push_back(0); expectReject(b); }
    { auto b = volBadValidBytes; b.push_back(0); recomputeCrc(b); auto h = copyHdr(b); h.payloadSize -= 1; applyHdr(b, h); expectReject(b); }
    // Oversized file (> maxPersistedBytes).
    {
        std::vector<uint8_t> big(BootMemoryPersistence::maxPersistedBytes + 1, 0);
        expectReject(big);
    }
    // Invalid trailing payload byte with matching header payloadSize + CRC.
    {
        auto b = volBadValidBytes;
        b.push_back(0x42);
        recomputeCrc(b);
        expectReject(b);
    }
    // Directory at persistence file path must be rejected cleanly.
    {
        auto target = BootMemoryPersistence::filePath(volBad);
        fs::remove_all(target);
        require(fs::create_directory(target));
        auto fresh = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *fresh) == BootMemoryPersistence::Status::corrupt);
        require(fresh->ownerCount == 0);
        fs::remove_all(target);
    }

    // 3. Synthetic payload validation: invalid privateMode, modeSet mismatch, ACL bits, duplicate owner/identity,
    //    out-of-bounds identity index, invalid backup/identity length.
    uint64_t badSerial = 0;
    require(BootMemoryPersistence::directoryVolumeSerial(volBad, badSerial));
    auto makeSynthetic = [&](uint32_t ownerCount, uint32_t idCount, const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> blob(sizeof(BootMemoryPersistence::Header) + payload.size());
        BootMemoryPersistence::Header h{};
        std::memcpy(h.magic, BootMemoryPersistence::magic, sizeof h.magic);
        h.version = BootMemoryPersistence::formatVersion;
        h.headerSize = sizeof h;
        h.payloadSize = uint32_t(payload.size());
        h.checksum = BootMemoryPersistence::crc32(payload.data(), payload.size());
        h.volumeSerial = badSerial;
        std::memcpy(h.rootFileId, badDirId.FileId.Identifier, sizeof h.rootFileId);
        h.ownerCount = ownerCount;
        h.identityCount = idCount;
        std::memcpy(blob.data(), &h, sizeof h);
        if (!payload.empty()) std::memcpy(blob.data() + sizeof h, payload.data(), payload.size());
        return blob;
    };
    auto appendOwner = [&](std::vector<uint8_t>& p, uint8_t idByte, uint32_t uid, uint32_t gid,
                           uint16_t mode, uint8_t flags, uint32_t aclRights = 0) {
        BootMemoryPersistence::appendVal(p, badSerial);
        for (int i = 0; i < 16; ++i) p.push_back(i == 0 ? idByte : 0);
        int64_t created = 123456;
        BootMemoryPersistence::appendVal(p, created);
        BootMemoryPersistence::appendVal(p, uid);
        BootMemoryPersistence::appendVal(p, gid);
        BootMemoryPersistence::appendVal(p, mode);
        BootMemoryPersistence::appendVal(p, flags);
        uint8_t reserved = 0;
        BootMemoryPersistence::appendVal(p, reserved);
        if (flags & BootMemoryPersistence::flagHasAcl) {
            uint32_t aclGid = 299, aclChildren = 0;
            BootMemoryPersistence::appendVal(p, aclGid);
            BootMemoryPersistence::appendVal(p, aclRights);
            BootMemoryPersistence::appendVal(p, aclChildren);
        }
    };
    { std::vector<uint8_t> p; appendOwner(p, 1, 0, 0, 01777, BootMemoryPersistence::flagModeSet); expectReject(makeSynthetic(1, 0, p)); }
    { std::vector<uint8_t> p; appendOwner(p, 1, 0, 0, 0644, 0); expectReject(makeSynthetic(1, 0, p)); }
    { std::vector<uint8_t> p; appendOwner(p, 1, 0, 0, 0, BootMemoryPersistence::flagHasAcl, 1u); expectReject(makeSynthetic(1, 0, p)); }
    { std::vector<uint8_t> p; appendOwner(p, 1, 0, 0, 0, BootMemoryPersistence::flagAclInherited); expectReject(makeSynthetic(1, 0, p)); }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, BootMemoryPersistence::flagBackup0);
        p.push_back(65); // > 64 bytes
        expectReject(makeSynthetic(1, 0, p));
    }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        appendOwner(p, 1, 0, 0, 0, 0); // duplicate owner
        expectReject(makeSynthetic(2, 0, p));
    }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        uint32_t ownerIdx = 1; // out of bounds
        uint16_t keyIdx = 0, len = 0;
        BootMemoryPersistence::appendVal(p, ownerIdx);
        BootMemoryPersistence::appendVal(p, keyIdx);
        BootMemoryPersistence::appendVal(p, len);
        expectReject(makeSynthetic(1, 1, p));
    }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        uint32_t ownerIdx = 0;
        uint16_t keyIdx = 5, len = 0; // keyIndex >= 5
        BootMemoryPersistence::appendVal(p, ownerIdx);
        BootMemoryPersistence::appendVal(p, keyIdx);
        BootMemoryPersistence::appendVal(p, len);
        expectReject(makeSynthetic(1, 1, p));
    }
    for (uint32_t version : {BootMemoryPersistence::posterVersion, BootMemoryPersistence::chronoVersion,
                             BootMemoryPersistence::cloudVersion, BootMemoryPersistence::finderVersion,
                             BootMemoryPersistence::birthVersion, BootMemoryPersistence::snapshotVersion,
                             BootMemoryPersistence::protectionVersion}) {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        BootMemoryPersistence::appendVal(p, uint32_t(0));
        BootMemoryPersistence::appendVal(p, uint16_t(version == BootMemoryPersistence::posterVersion
            ? BootMemory::chronoBase : version == BootMemoryPersistence::chronoVersion
            ? BootMemory::cloudDatabaseUUID : version == BootMemoryPersistence::cloudVersion
            ? BootMemory::finderInfo : version == BootMemoryPersistence::finderVersion
            ? BootMemory::birthTime : version == BootMemoryPersistence::birthVersion
            ? BootMemory::snapshotBase : BootMemory::opaqueKeys));
        BootMemoryPersistence::appendVal(p, uint16_t(0));
        auto b = makeSynthetic(1, 1, p);
        auto h = copyHdr(b);
        h.version = version;
        applyHdr(b, h);
        expectReject(b);
    }
    for (unsigned len : {0u, 15u, 17u}) {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 501, 501, 0, 0);
        BootMemoryPersistence::appendVal(p, uint32_t(0));
        BootMemoryPersistence::appendVal(p, uint16_t(BootMemory::cloudDatabaseUUID));
        BootMemoryPersistence::appendVal(p, uint16_t(len));
        p.resize(p.size() + len);
        auto b = makeSynthetic(1, 1, p);
        auto h = copyHdr(b);
        h.version = BootMemoryPersistence::cloudVersion;
        applyHdr(b, h);
        expectReject(b);
    }
    for (unsigned len : {0u, 31u, 33u}) {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 501, 501, 0, 0);
        BootMemoryPersistence::appendVal(p, uint32_t(0));
        BootMemoryPersistence::appendVal(p, uint16_t(BootMemory::finderInfo));
        BootMemoryPersistence::appendVal(p, uint16_t(len));
        p.resize(p.size() + len);
        auto b = makeSynthetic(1, 1, p);
        auto h = copyHdr(b);
        h.version = BootMemoryPersistence::finderVersion;
        applyHdr(b, h);
        expectReject(b);
    }
    // Isolate version rejection from length validation. A structurally
    // valid snapshot record is still out of bounds for a v7 reader.
    for (unsigned i = 0; i < std::size(snapshotProperties); ++i) {
        const auto& property = snapshotProperties[i];
        auto snapshotBlob = [&](uint32_t version, uint16_t length) {
            std::vector<uint8_t> p;
            appendOwner(p, 1, 501, 501, 0, 0);
            BootMemoryPersistence::appendVal(p, uint32_t(0));
            BootMemoryPersistence::appendVal(p, uint16_t(BootMemory::snapshotBase + i));
            BootMemoryPersistence::appendVal(p, length);
            p.resize(p.size() + length);
            std::memcpy(p.data() + p.size() - length, &property.value, std::min<size_t>(length, sizeof property.value));
            auto b = makeSynthetic(1, 1, p);
            auto h = copyHdr(b);
            h.version = version;
            applyHdr(b, h);
            return b;
        };
        expectReject(snapshotBlob(BootMemoryPersistence::birthVersion, property.length));
        expectReject(snapshotBlob(BootMemoryPersistence::snapshotVersion, property.length - 1));
        expectReject(snapshotBlob(BootMemoryPersistence::snapshotVersion, property.length + 1));
    }
    // A later owner's older keys must not lower the format version.
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 501, 501, 0, 0);
        appendOwner(p, 2, 501, 501, 0, 0);
        BootMemoryPersistence::appendVal(p, uint32_t(1));
        BootMemoryPersistence::appendVal(p, uint16_t(BootMemory::chronoBase - 1));
        BootMemoryPersistence::appendVal(p, uint16_t(0));
        auto b = makeSynthetic(2, 1, p);
        auto h = copyHdr(b);
        h.version = BootMemoryPersistence::posterVersion;
        applyHdr(b, h);
        auto path = BootMemoryPersistence::filePath(volBad);
        writeRawFile(path, b);
        auto pool = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *pool, nullptr, false) == BootMemoryPersistence::Status::ok);
        require(pool->identityFor(pool->owners[1], BootMemory::chronoBase - 1) != nullptr);
        auto* archive = pool->identityFor(pool->owners[0], BootMemory::chronoBase, true);
        require(archive != nullptr);
        archive->present = true;
        archive->length = 63;
        require(BootMemoryPersistence::save(volBad, *pool, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::chronoVersion);
        auto upgraded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *upgraded, nullptr, false) == BootMemoryPersistence::Status::ok);
        auto* uuid = upgraded->identityFor(upgraded->owners[0], BootMemory::cloudDatabaseUUID, true);
        require(uuid != nullptr);
        uuid->present = true;
        uuid->length = 16;
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::cloudVersion);
        auto* finder = upgraded->identityFor(upgraded->owners[0], BootMemory::finderInfo, true);
        require(finder != nullptr);
        finder->present = true;
        finder->length = 32;
        finder->bytes[8] = 0x20;
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::finderVersion);
        upgraded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *upgraded, nullptr, false) == BootMemoryPersistence::Status::ok);
        finder = upgraded->identityFor(upgraded->owners[0], BootMemory::finderInfo);
        require(finder && finder->present && finder->length == 32 && finder->bytes[8] == 0x20);
        auto* birth = upgraded->identityFor(upgraded->owners[0], BootMemory::birthTime, true);
        require(birth != nullptr);
        birth->present = true;
        birth->length = 16;
        int64_t date[] = {123456789, 987654300};
        std::memcpy(birth->bytes, date, sizeof date);
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::birthVersion);
        upgraded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *upgraded, nullptr, false) == BootMemoryPersistence::Status::ok);
        birth = upgraded->identityFor(upgraded->owners[0], BootMemory::birthTime);
        require(birth && birth->present && birth->length == 16 && !std::memcmp(birth->bytes, date, 16));
        for (unsigned i = 0; i < std::size(snapshotProperties); ++i) {
            const auto& property = snapshotProperties[i];
            auto* entry = upgraded->identityFor(upgraded->owners[0], BootMemory::snapshotBase + i, true);
            require(entry != nullptr);
            entry->present = true;
            entry->length = property.length;
            std::memcpy(entry->bytes, &property.value, property.length);
        }
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::snapshotVersion);
        upgraded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *upgraded, nullptr, false) == BootMemoryPersistence::Status::ok);
        require(upgraded->owners[0].protection == BootMemory::classD);
        upgraded->owners[0].protection = BootMemory::classC;
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        auto protectedBlob = readRawFile(path);
        auto header = copyHdr(protectedBlob);
        require(header.version == BootMemoryPersistence::protectionVersion);
        upgraded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volBad, *upgraded, nullptr, false) == BootMemoryPersistence::Status::ok);
        require(upgraded->owners[0].protection == BootMemory::classC);
        header.version = BootMemoryPersistence::snapshotVersion;
        applyHdr(protectedBlob, header);
        expectReject(protectedBlob);
        upgraded->owners[0].protection = BootMemory::classD;
        for (unsigned i = 0; i < std::size(snapshotProperties); ++i) {
            const auto& property = snapshotProperties[i];
            auto* entry = upgraded->identityFor(upgraded->owners[0], BootMemory::snapshotBase + i);
            require(entry && entry->present && entry->length == property.length &&
                    !std::memcmp(entry->bytes, &property.value, property.length));
            upgraded->removeIdentity(upgraded->owners[0], BootMemory::snapshotBase + i);
        }
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::birthVersion);
        upgraded->removeIdentity(upgraded->owners[0], BootMemory::birthTime);
        upgraded->removeIdentity(upgraded->owners[0], BootMemory::finderInfo);
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::cloudVersion);
        upgraded->removeIdentity(upgraded->owners[0], BootMemory::cloudDatabaseUUID);
        require(BootMemoryPersistence::save(volBad, *upgraded, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::chronoVersion);
        pool->removeIdentity(pool->owners[0], BootMemory::chronoBase);
        require(BootMemoryPersistence::save(volBad, *pool, true));
        require(copyHdr(readRawFile(path)).version == BootMemoryPersistence::posterVersion);
    }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        uint32_t ownerIdx = 0;
        uint16_t keyIdx = 0, len = 513; // > 512 bytes
        BootMemoryPersistence::appendVal(p, ownerIdx);
        BootMemoryPersistence::appendVal(p, keyIdx);
        BootMemoryPersistence::appendVal(p, len);
        expectReject(makeSynthetic(1, 1, p));
    }
    {
        std::vector<uint8_t> p;
        appendOwner(p, 1, 0, 0, 0, 0);
        for (int dup = 0; dup < 2; ++dup) {
            uint32_t ownerIdx = 0;
            uint16_t keyIdx = 1, len = 0;
            BootMemoryPersistence::appendVal(p, ownerIdx);
            BootMemoryPersistence::appendVal(p, keyIdx);
            BootMemoryPersistence::appendVal(p, len);
        }
        expectReject(makeSynthetic(1, 2, p));
    }

    // 4. Grow a v7 volume past the old owner ceiling. Opaque identities
    // have a separate budget and may refer to owners above that ceiling.
    {
        constexpr uint32_t oldLimit = 8192;
        static_assert(BootMemory::ownerLimit > oldLimit);
        uint64_t serial = 0;
        require(BootMemoryPersistence::directoryVolumeSerial(volBounds, serial));
        auto full = std::make_shared<BootMemory>();
        auto ownerKey = [serial](uint32_t i) {
            BootMemory::FileOwner key{};
            key.id.VolumeSerialNumber = serial;
            std::memcpy(key.id.FileId.Identifier, &i, sizeof i);
            key.created = 900000 + int64_t(i);
            return key;
        };
        auto addOwner = [&](uint32_t i) {
            auto key = ownerKey(i);
            key.uid = 501;
            key.gid = 501;
            key.modeSet = (i & 1) != 0;
            key.privateMode = key.modeSet ? uint16_t(i & 0777u) : 0;
            key.backup[0].present = true;
            key.backup[0].length = sizeof key.backup[0].bytes;
            std::memcpy(key.backup[0].bytes, &i, sizeof i);
            auto* inserted = full->insertOwner(key);
            require(inserted != nullptr);
            return inserted;
        };
        const int64_t date[]{123456789, 987654300};
        auto roundTrip = [&](uint32_t owners, uint32_t identities) {
            require(BootMemoryPersistence::save(volBounds, *full, true));
            const auto path = BootMemoryPersistence::filePath(volBounds);
            const auto header = copyHdr(readRawFile(path));
            require(header.version == BootMemoryPersistence::birthVersion &&
                    header.ownerCount == owners && header.identityCount == identities);
            full.reset();
            full = std::make_shared<BootMemory>();
            // Synthetic file IDs cannot be probed on the host volume.
            require(BootMemoryPersistence::load(volBounds, *full, nullptr, false) == BootMemoryPersistence::Status::ok);
            require(full->ownerCount == owners && full->identityCount == identities);
            auto* legacy = full->findOwner(ownerKey(oldLimit - 1));
            require(legacy != nullptr);
            auto* birth = full->identityFor(*legacy, BootMemory::birthTime);
            require(birth && birth->present && birth->length == sizeof date &&
                    !std::memcmp(birth->bytes, date, sizeof date));
        };
        for (uint32_t i = 0; i < oldLimit; ++i) addOwner(i);
        {
            auto* birth = full->identityFor(full->owners[oldLimit - 1], BootMemory::birthTime, true);
            require(birth != nullptr);
            birth->present = true;
            birth->length = sizeof date;
            std::memcpy(birth->bytes, date, sizeof date);
        }
        roundTrip(oldLimit, 1);

        constexpr uint32_t firstTagged = BootMemory::ownerLimit - (BootMemory::identityLimit - 1);
        for (uint32_t i = oldLimit; i < BootMemory::ownerLimit; ++i) {
            auto* inserted = addOwner(i);
            if (i < firstTagged) continue;
            auto* id = full->identityFor(*inserted, i % BootMemory::identityKeys, true);
            require(id != nullptr);
            id->present = true;
            id->length = sizeof id->bytes;
            std::memcpy(id->bytes, &i, sizeof i);
        }
        require(!full->insertOwner(ownerKey(BootMemory::ownerLimit)));
        require(!full->identityFor(full->owners[0], 0, true));
        roundTrip(BootMemory::ownerLimit, BootMemory::identityLimit);
        require(fs::file_size(BootMemoryPersistence::filePath(volBounds)) > (6u << 20));
        for (uint32_t i : {0u, 1u, 4095u, oldLimit - 1, oldLimit, firstTagged, BootMemory::ownerLimit - 1}) {
            auto* found = full->findOwner(ownerKey(i));
            require(found && found->uid == 501 && found->modeSet == ((i & 1) != 0));
            require(found->backup[0].present && found->backup[0].length == sizeof found->backup[0].bytes &&
                    !std::memcmp(found->backup[0].bytes, &i, sizeof i));
            auto* id = full->identityFor(*found, i % BootMemory::identityKeys);
            if (i < firstTagged) {
                require(!id);
                continue;
            }
            uint32_t tag = 0;
            require(id && id->present && id->length == sizeof id->bytes);
            std::memcpy(&tag, id->bytes, 4);
            require(tag == i);
        }
    }

    // 5. Strict no-op skip, dirty-flag hygiene, durable promotion, and cross-directory baseline isolation.
    {
        auto volNoop = root / "volNoop";
        auto volNoop2 = root / "volNoop2";
        require(fs::create_directories(volNoop / "db/timezone"));
        require(fs::create_directories(volNoop2));
        Mounts pNoop;
        pNoop.init = true;
        pNoop.sysroot = root;
        pNoop.systemData = volNoop;
        auto pool = std::make_shared<BootMemory>();
        Files fsNoop;
        fsNoop.mount(pNoop);
        fsNoop.setDataIdentity(pool, {});

        // Table-driven CRC-32 matches reference bit-by-bit IEEE 802.3 implementation.
        auto refCrc32 = [](const uint8_t* data, size_t size) {
            uint32_t crc = 0xffffffffu;
            for (size_t i = 0; i < size; ++i) {
                crc ^= data[i];
                for (int bit = 0; bit < 8; ++bit)
                    crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
            }
            return ~crc;
        };
        const uint8_t sample[] = {'I', 'U', 'W', 'P', 0, 1, 2, 0xff, 0x7f, 0x80};
        require(BootMemoryPersistence::crc32(sample, sizeof sample) == refCrc32(sample, sizeof sample));
        require(BootMemoryPersistence::crc32(nullptr, 0) == refCrc32(nullptr, 0));

        // Timezone set/already-set/unlink-absent must skip disk writes when unchanged.
        require(!fsNoop.timezoneLink("/usr/share/zoneinfo.default", "/var/db/timezone/zoneinfo").error);
        const uint64_t afterTzSet = pool->persistedSequence;
        require(pool->persistedDirty == 0);
        require(fsNoop.timezoneLink("/usr/share/zoneinfo.default", "/var/db/timezone/zoneinfo").value == EEXIST_);
        require(fsNoop.change(Files::Change::unlink, "/var/db/timezone/icutz", AT_FDCWD_).error);
        require(pool->persistedSequence == afterTzSet && pool->persistedDirty == 0);

        // setDataMode and setDirectoryAcl with identical values must NOT write or set dirty.
        require(!fsNoop.change(Files::Change::mkdir, "/var/db/noopdir", AT_FDCWD_, 0750).error);
        auto dirFd = fsNoop.open("/var/db/noopdir", O_DIRECTORY_);
        require(!dirFd.error);
        // mkdir did a non-durable write; setting the same mode must NOT promote or write again.
        const uint64_t afterMkdir = pool->persistedSequence;
        require(pool->persistedDirty == 1);
        require(!fsNoop.setDataMode(dirFd.value, 0750).error);
        require(pool->persistedSequence == afterMkdir && pool->persistedDirty == 1);

        // Durable save with dirty=1 MUST flush even though state matches the non-durable baseline.
        {
            BootMemory::FileLock lock(*pool);
            require(fsNoop.persistDataIdentityLocked(true, true));
        }
        require(pool->persistedSequence == afterMkdir + 1 && pool->persistedDirty == 0);

        // Identical mode/ACL/owner/absent-key saves must NOT write or set dirty.
        BootMemory::GroupAcl acl{299, 0x624, 0x3ffe};
        require(!fsNoop.setDirectoryAcl(dirFd.value, acl).error);
        // Inside the coalesce window, setDirectoryAcl marks dirty without rewriting immediately.
        require(pool->persistedSequence == afterMkdir + 1 && pool->persistedDirty == 1);
        {
            BootMemory::FileLock lock(*pool);
            require(fsNoop.persistDataIdentityLocked(true, true));
        }
        const uint64_t afterAcl = pool->persistedSequence;
        require(afterAcl == afterMkdir + 2 && pool->persistedDirty == 0);
        require(!fsNoop.setDataMode(dirFd.value, 0750).error);
        require(!fsNoop.setDirectoryAcl(dirFd.value, acl).error);
        {
            BootMemory::FileLock lock(*pool);
            pool->removeIdentity(pool->owners[0], 3); // absent key
            require(fsNoop.persistDataIdentityLocked(true, true));
            require(fsNoop.persistDataIdentityLocked(true, false));
            require(BootMemoryPersistence::saveLocked(volNoop, *pool, false));
        }
        require(pool->persistedSequence == afterAcl && pool->persistedDirty == 0);

        // Coalesced durable mutation inside window marks dirty without rewriting immediately;
        // forced flush commits it cleanly.
        {
            BootMemory::FileLock lock(*pool);
            pool->owners[0].uid = 77;
            require(fsNoop.persistDataIdentityLocked(true, false));
            require(pool->persistedSequence == afterAcl && pool->persistedDirty == 1);
            require(fsNoop.persistDataIdentityLocked(true, true));
            require(pool->persistedSequence == afterAcl + 1 && pool->persistedDirty == 0);
            pool->owners[0].uid = 501;
            require(fsNoop.persistDataIdentityLocked(true, true));
        }
        const uint64_t afterCoalesce = pool->persistedSequence;
        require(afterCoalesce == afterAcl + 2 && pool->persistedDirty == 0);

        // Saving the same pool to a second directory on the same NTFS volume must NOT false-hit baseline.
        require(BootMemoryPersistence::save(volNoop2, *pool, true));
        require(pool->persistedSequence == afterCoalesce + 1 && pool->persistedDirty == 0);
        require(fs::exists(BootMemoryPersistence::filePath(volNoop2)));

        // Mutating an owner field (even uid) MUST trigger a save.
        {
            BootMemory::FileLock lock(*pool);
            pool->owners[0].uid = 64;
            require(BootMemoryPersistence::saveLocked(volNoop2, *pool, true));
        }
        require(pool->persistedSequence == afterCoalesce + 2 && pool->persistedDirty == 0);

        // Saving an unchanged file back to volNoop (different dirId from volNoop2's baseline) MUST write.
        {
            BootMemory::FileLock lock(*pool);
            require(fsNoop.persistDataIdentityLocked(true, true));
        }
        require(pool->persistedSequence == afterCoalesce + 3 && pool->persistedDirty == 0);

        // Verify reloaded volNoop has the mutated uid.
        auto checkNoop = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volNoop, *checkNoop) == BootMemoryPersistence::Status::ok);
        require(checkNoop->ownerCount == 1 && checkNoop->owners[0].uid == 64);

        // Verify save failure logs without crashing, preserves dirty flag, and backs off cleanly.
        {
            auto missingDir = root / "does-not-exist-dir";
            BootMemory::FileLock lock(*pool);
            const char* err = nullptr;
            DWORD winErr = 0;
            require(!BootMemoryPersistence::saveLocked(missingDir, *pool, true, &err, nullptr, &winErr));
            require(err && *err);
            require(pool->persistedDirty == 1);
            require(pool->persistConsecutiveFailures == 1);
            require(pool->persistRetryAfterMs > 0);
            const LONG errCountBefore = pool->persistErrorCount;
            const uint64_t seqBefore = pool->persistedSequence;
            // Subsequent non-forced flush inside the backoff window returns false without retrying.
            require(!fsNoop.persistDataIdentityLocked(true, false));
            require(pool->persistErrorCount == errCountBefore && pool->persistedSequence == seqBefore);
            require(pool->persistedDirty == 1 && pool->persistConsecutiveFailures == 1);
            // Successful save resets backoff state.
            require(BootMemoryPersistence::saveLocked(volNoop, *pool, true));
            require(pool->persistConsecutiveFailures == 0 && pool->persistRetryAfterMs == 0 && pool->persistedDirty == 0);
        }

        // Regression: Darwin unsigned uid/gid values including _nobody (0xfffffffe = -2)
        // and KAUTH_UID_NONE (0xffffff9b = -101) and GroupAcl::gid = 0xfffffffe must persist
        // and reload identically, while the chown/fchown sentinel UINT32_MAX (0xffffffff) is rejected.
        {
            auto volHighUid = root / "volHighUid";
            require(fs::create_directories(volHighUid));
            uint64_t serial = 0;
            require(BootMemoryPersistence::directoryVolumeSerial(volHighUid, serial));
            auto highPool = std::make_shared<BootMemory>();
            BootMemory::FileOwner nobodyKey{};
            nobodyKey.id.VolumeSerialNumber = serial;
            nobodyKey.id.FileId.Identifier[0] = 0x11;
            nobodyKey.created = 500001;
            nobodyKey.uid = 0xfffffffeu; // _nobody (-2)
            nobodyKey.gid = 0xfffffffeu;
            nobodyKey.modeSet = true;
            nobodyKey.privateMode = 0750;
            nobodyKey.acl = {0xfffffffeu, BootMemory::GroupAcl::read | BootMemory::GroupAcl::search, 0, false};
            require(highPool->insertOwner(nobodyKey) != nullptr);

            BootMemory::FileOwner noIdKey{};
            noIdKey.id.VolumeSerialNumber = serial;
            noIdKey.id.FileId.Identifier[0] = 0x22;
            noIdKey.created = 500002;
            noIdKey.uid = 0xffffff9bu; // KAUTH_UID_NONE (-101)
            noIdKey.gid = 0xffffff9bu;
            noIdKey.modeSet = true;
            noIdKey.privateMode = 0640;
            require(highPool->insertOwner(noIdKey) != nullptr);

            const char* err = nullptr;
            require(BootMemoryPersistence::save(volHighUid, *highPool, true, &err));

            auto reloadedHigh = std::make_shared<BootMemory>();
            require(BootMemoryPersistence::load(volHighUid, *reloadedHigh, &err, false) == BootMemoryPersistence::Status::ok);
            require(reloadedHigh->ownerCount == 2);
            BootMemory::Lock lock(*reloadedHigh);
            auto* n = reloadedHigh->findOwner(nobodyKey);
            require(n && n->uid == 0xfffffffeu && n->gid == 0xfffffffeu && n->modeSet && n->privateMode == 0750);
            require(n->acl.gid == 0xfffffffeu && n->acl.rights == (BootMemory::GroupAcl::read | BootMemory::GroupAcl::search));
            auto* k = reloadedHigh->findOwner(noIdKey);
            require(k && k->uid == 0xffffff9bu && k->gid == 0xffffff9bu && k->modeSet && k->privateMode == 0640);

            // UINT32_MAX (0xffffffff) sentinel must still be rejected by both save() and load().
            BootMemory::FileOwner sentinelKey{};
            sentinelKey.id.VolumeSerialNumber = serial;
            sentinelKey.id.FileId.Identifier[0] = 0x33;
            sentinelKey.created = 500003;
            sentinelKey.uid = UINT32_MAX;
            sentinelKey.gid = 0;
            auto badPool = std::make_shared<BootMemory>();
            require(badPool->insertOwner(sentinelKey) != nullptr);
            require(!BootMemoryPersistence::save(volHighUid, *badPool, true, &err));
            require(badPool->persistConsecutiveFailures == 1 && badPool->persistRetryAfterMs > 0);
            {
                std::vector<uint8_t> p;
                appendOwner(p, 0x33, UINT32_MAX, 0, 0, 0);
                expectReject(makeSynthetic(1, 0, p));
            }
            {
                std::vector<uint8_t> p;
                appendOwner(p, 0x33, 0, UINT32_MAX, 0, 0);
                expectReject(makeSynthetic(1, 0, p));
            }
            {
                std::vector<uint8_t> p;
                BootMemoryPersistence::appendVal(p, badSerial);
                for (int i = 0; i < 16; ++i) p.push_back(i == 0 ? 0x44 : 0);
                int64_t created = 123456;
                uint32_t uid = 0, gid = 0, aclGid = UINT32_MAX, aclRights = BootMemory::GroupAcl::read, aclChildren = 0;
                uint16_t mode = 0;
                uint8_t flags = BootMemoryPersistence::flagHasAcl, reserved = 0;
                BootMemoryPersistence::appendVal(p, created);
                BootMemoryPersistence::appendVal(p, uid);
                BootMemoryPersistence::appendVal(p, gid);
                BootMemoryPersistence::appendVal(p, mode);
                BootMemoryPersistence::appendVal(p, flags);
                BootMemoryPersistence::appendVal(p, reserved);
                BootMemoryPersistence::appendVal(p, aclGid);
                BootMemoryPersistence::appendVal(p, aclRights);
                BootMemoryPersistence::appendVal(p, aclChildren);
                expectReject(makeSynthetic(1, 0, p));
            }
        }

        fsNoop.close(dirFd.value);
    }

    // 6. FileLock must NOT be held during persistence disk I/O, and generation
    //    ordering must prevent a stale snapshot from overwriting a newer commit.
    {
        auto volLock = root / "volLock";
        require(fs::create_directories(volLock));
        uint64_t serial = 0;
        require(BootMemoryPersistence::directoryVolumeSerial(volLock, serial));
        // The mapped view and wake handles must outlive the process table.
        auto pool = system_process::Table().sharedMemory();
        auto events = pool->lockEvents();
        require(events.file && events.persist && events.file != events.persist);
        require(!std::make_shared<BootMemory>()->lockEvents().file);
        for (bool persistence : {false, true}) {
            HANDLE event = persistence ? events.persist : events.file;
            auto waiting = [&] {
                return uint32_t(std::atomic_ref<LONG>(persistence ? pool->persistBusy : pool->busy).load()) >> 1;
            };
            require(pool->acquire(persistence, 100));
            // A stale hint cannot transfer ownership or override a timeout.
            require(SetEvent(event) && !pool->acquire(persistence, 32));
            require(waiting() == 0);
            require(pool->acquire(!persistence, 100));
            pool->release(!persistence);
            std::atomic<int> inside{0}, completed{0};
            std::thread workers[4];
            for (auto& worker : workers) worker = std::thread([&] {
                require(pool->acquire(persistence, 4000));
                require(++inside == 1);
                ++completed;
                require(--inside == 0);
                pool->release(persistence);
            });
            auto start = GetTickCount64();
            while (waiting() != 4 && GetTickCount64() - start < 2000) Sleep(1);
            require(waiting() == 4 && !completed.load());
            pool->release(persistence);
            for (auto& worker : workers) worker.join();
            require(waiting() == 0 && completed.load() == 4);
        }
        BootMemory::FileOwner key1{};
        key1.id.VolumeSerialNumber = serial;
        key1.id.FileId.Identifier[0] = 0x51;
        key1.created = 700001;
        key1.uid = 100;
        key1.gid = 100;
        require(pool->insertOwner(key1) != nullptr);

        // Hold PersistLock on a helper thread to simulate stalled disk I/O.
        std::atomic<bool> persistHeld{false};
        std::atomic<bool> releasePersist{false};
        std::thread ioStall([&] {
            BootMemory::PersistLock pLock(*pool, 5000);
            require(pLock.owner != nullptr);
            persistHeld.store(true);
            while (!releasePersist.load()) Sleep(5);
        });
        while (!persistHeld.load()) std::this_thread::yield();

        // Start save() on another thread; it must release FileLock before waiting on PersistLock.
        std::atomic<bool> saveFinished{false};
        bool saveOk = false;
        std::thread saver([&] {
            saveOk = BootMemoryPersistence::save(volLock, *pool, true);
            saveFinished.store(true);
        });
        Sleep(100);
        require(!saveFinished.load());

        // While save() is stalled inside PersistLock, FileLock MUST be immediately available.
        BootMemory::FileOwner key2{};
        key2.id.VolumeSerialNumber = serial;
        key2.id.FileId.Identifier[0] = 0x52;
        key2.created = 700002;
        key2.uid = 200;
        key2.gid = 200;
        const uint64_t t0 = GetTickCount64();
        {
            BootMemory::Lock lock(*pool, 200);
            require(lock.owner != nullptr);
            require(pool->findOwner(key1) != nullptr);
            require(pool->insertOwner(key2) != nullptr);
        }
        require(GetTickCount64() - t0 < 200);
        require(!saveFinished.load());

        // Release PersistLock and confirm saver completes cleanly.
        releasePersist.store(true);
        saver.join();
        ioStall.join();
        require(saveOk);
        require(pool->persistGeneration == 1 && pool->persistedCommittedGen == 1);

        // Deterministic generation-ordering check: newer snapshot committed first
        // must NOT be overwritten by an older snapshot committed second.
        auto genPool = std::make_shared<BootMemory>();
        BootMemory::FileOwner gKey{};
        gKey.id.VolumeSerialNumber = serial;
        gKey.id.FileId.Identifier[0] = 0x61;
        gKey.created = 710001;
        gKey.uid = 111;
        gKey.gid = 111;
        require(genPool->insertOwner(gKey) != nullptr);

        BootMemoryPersistence::Snapshot snapOld{}, snapNew{};
        {
            BootMemory::FileLock lock(*genPool);
            require(BootMemoryPersistence::captureSnapshotLocked(volLock, *genPool, true, snapOld));
            require(!snapOld.noOp && snapOld.generation == 1);
            genPool->owners[0].uid = 222;
            genPool->owners[0].gid = 222;
            require(BootMemoryPersistence::captureSnapshotLocked(volLock, *genPool, true, snapNew));
            require(!snapNew.noOp && snapNew.generation == 2);
        }
        require(BootMemoryPersistence::commitSnapshot(volLock, *genPool, snapNew) ==
                BootMemoryPersistence::CommitStatus::committed);
        require(BootMemoryPersistence::commitSnapshot(volLock, *genPool, snapOld) ==
                BootMemoryPersistence::CommitStatus::skippedStale);
        auto checkGen = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volLock, *checkGen, nullptr, false) == BootMemoryPersistence::Status::ok);
        require(checkGen->ownerCount == 1 && checkGen->owners[0].uid == 222 && checkGen->owners[0].gid == 222);
    }

    // 7. Tombstone pruning on load(): live file A preserved with exact owner+identity,
    //    deleted file B pruned and compacted, reused/mismatched creation-time entry pruned.
    {
        auto volPrune = root / "volPrune";
        require(fs::create_directories(volPrune));
        Mounts pPrune;
        pPrune.init = true;
        pPrune.sysroot = root;
        pPrune.systemData = volPrune;
        auto pool = std::make_shared<BootMemory>();
        Files fsPrune;
        fsPrune.mount(pPrune);
        fsPrune.setDataIdentity(pool, {});

        auto fdA = fsPrune.open("/var/fileA", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0640);
        auto fdB = fsPrune.open("/var/fileB", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
        auto fdC = fsPrune.open("/var/fileC", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0644);
        require(!fdA.error && !fdB.error && !fdC.error);
        stat64_ info{};
        BootMemory::FileOwner keyA{}, keyB{}, keyC{};
        require(!fsPrune.stat(fdA.value, info, &keyA).error);
        require(!fsPrune.stat(fdB.value, info, &keyB).error);
        require(!fsPrune.stat(fdC.value, info, &keyC).error);
        fsPrune.close(fdA.value);
        fsPrune.close(fdB.value);
        fsPrune.close(fdC.value);

        {
            BootMemory::FileLock lock(*pool);
            auto* a = pool->findOwner(keyA);
            auto* b = pool->findOwner(keyB);
            auto* c = pool->findOwner(keyC);
            require(a && b && c);
            a->uid = 501; a->gid = 501;
            b->uid = 33;  b->gid = 33;
            c->uid = 64;  c->gid = 64;
            c->created ^= 1; // Simulate FileId reused by a newer file (mismatched creation time).

            auto* idA = pool->identityFor(*a, 2, true);
            require(idA != nullptr);
            idA->present = true;
            idA->length = 5;
            std::memcpy(idA->bytes, "LIVEA", 5);

            auto* idB = pool->identityFor(*b, 4, true);
            require(idB != nullptr);
            idB->present = true;
            idB->length = 5;
            std::memcpy(idB->bytes, "DEADB", 5);

            require(BootMemoryPersistence::saveLocked(volPrune, *pool, true));
        }

        // Delete file B on disk; file A stays live; file C has mismatched creation time.
        require(fs::remove(volPrune / "fileB"));

        auto reloaded = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volPrune, *reloaded) == BootMemoryPersistence::Status::ok);
        require(reloaded->ownerCount == 1);
        require(reloaded->identityCount == 1);
        require(reloaded->freeIdentity == 0);
        require(reloaded->persistedDirty == 1);
        {
            BootMemory::Lock lock(*reloaded);
            auto* a = reloaded->findOwner(keyA);
            require(a && a->uid == 501 && a->gid == 501 && a->modeSet && a->privateMode == 0640);
            auto* idA = reloaded->identityFor(*a, 2, false);
            require(idA && idA->present && idA->length == 5 && !std::memcmp(idA->bytes, "LIVEA", 5));
            require(!reloaded->findOwner(keyB));
            require(!reloaded->findOwner(keyC));
        }

        // Saving the compacted table commits cleanly; reloading again needs no further pruning.
        require(BootMemoryPersistence::save(volPrune, *reloaded, true));
        auto reloadedAgain = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(volPrune, *reloadedAgain) == BootMemoryPersistence::Status::ok);
        require(reloadedAgain->ownerCount == 1 && reloadedAgain->identityCount == 1 &&
                reloadedAgain->freeIdentity == 0 && reloadedAgain->persistedDirty == 0);
    }

    // Fill the owner table while a POSIX-unlinked fd is still live. One
    // dead temporary row must release its own xattr but not the moved row's.
    {
        auto dir = root / "volPressure";
        require(fs::create_directories(dir));
        Mounts mounts;
        mounts.init = true;
        mounts.sysroot = root;
        mounts.systemData = dir;
        auto pool = std::make_shared<BootMemory>();
        Files files;
        files.mount(mounts);
        files.setDataIdentity(pool, {});
        auto removed = files.open("/var/dead", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
        auto held = files.open("/var/held", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0640);
        require(!removed.error && !held.error);
        BootMemory::FileOwner deadKey{}, heldKey{}, keptKey{};
        stat64_ info{};
        require(!files.stat(removed.value, info, &deadKey).error);
        require(!files.stat(held.value, info, &heldKey).error);
        files.close(removed.value);
        require(!files.change(Files::Change::unlink, "/var/dead", AT_FDCWD_).error);
        require(!files.change(Files::Change::unlink, "/var/held", AT_FDCWD_).error);
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner != nullptr);
            // Foreign volume IDs cannot be probed using this directory.
            for (uint32_t i = pool->ownerCount; i < BootMemory::ownerLimit - 1; ++i) {
                BootMemory::FileOwner key{};
                key.id.VolumeSerialNumber = deadKey.id.VolumeSerialNumber ^ 1;
                key.created = i;
                require(pool->insertOwner(key) != nullptr);
            }
        }
        auto kept = files.open("/var/kept", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0644);
        require(!kept.error && !files.stat(kept.value, info, &keptKey).error);
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner && pool->ownerCount == BootMemory::ownerLimit);
            auto* dead = pool->findOwner(deadKey);
            auto* live = pool->findOwner(keptKey);
            require(dead && live);
            live->uid = 501;
            live->gid = 501;
            auto* old = pool->identityFor(*dead, 0, true);
            auto* attr = pool->identityFor(*live, BootMemory::chronoBase, true);
            require(old && attr);
            old->present = attr->present = true;
            attr->length = 1;
            attr->bytes[0] = 42;
        }
        require(!files.change(Files::Change::mkdir, "/var/new", AT_FDCWD_, 0700).error);
        // Files::stat returns the backing identity. The Darwin layer
        // overlays the guest mode from the owner row under FileLock.
        require(!files.stat(held.value, info, &heldKey).error);
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner && !pool->findOwner(deadKey));
            auto* openOwner = pool->findOwner(heldKey);
            require(openOwner && openOwner->hasMode() && openOwner->privateMode == 0640);
            auto* live = pool->findOwner(keptKey);
            require(live && live->uid == 501 && live->gid == 501 && live->privateMode == 0644);
            auto* attr = pool->identityFor(*live, BootMemory::chronoBase);
            require(attr && attr->present && attr->length == 1 && attr->bytes[0] == 42);
            require(pool->freeIdentity && pool->ownerCount == BootMemory::ownerLimit);
        }
        // Round 243: mkdir of an existing cache must report EEXIST even
        // when there is no spare owner slot. A reopen consumes no slot.
        auto duplicateDir = files.change(Files::Change::mkdir, "/var/new", AT_FDCWD_, 0755);
        require(duplicateDir.error && duplicateDir.value == EEXIST_ && fs::is_directory(dir / "new"));
        auto reopened = files.open("/var/kept", O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
        require(!reopened.error);
        files.close(reopened.value);
        auto exclusive = files.open("/var/kept", O_CREAT_ | O_EXCL_ | O_RDWR_);
        require(exclusive.error && exclusive.value == EEXIST_);
        auto noFile = files.open("/var/full", O_CREAT_ | O_RDWR_);
        require(noFile.error && noFile.value == ENOSPC_ && !fs::exists(dir / "full"));
        auto noDir = files.change(Files::Change::mkdir, "/var/full-dir", AT_FDCWD_, 0700);
        require(noDir.error && noDir.value == ENOSPC_ && !fs::exists(dir / "full-dir"));
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner && pool->ownerCount == BootMemory::ownerLimit);
            auto* live = pool->findOwner(keptKey);
            require(live && live->uid == 501 && live->gid == 501 && live->privateMode == 0644);
        }
        files.close(held.value);
        auto next = files.open("/var/next", O_CREAT_ | O_RDWR_);
        {
            BootMemory::FileLock lock(*pool);
            require(lock.owner && !next.error && !pool->findOwner(heldKey) && pool->findOwner(keptKey));
        }
        files.close(next.value);
        files.close(kept.value);
    }

    fs::remove_all(root);
}

static void checkKernelEvents(const Image& image, Bytes bytes) {
    {
        using namespace std::chrono_literals;
        BootQueueCadence cadence;
        auto now = BootQueueCadence::Clock::now();
        IpcHandle wake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        require(wake && SetEvent(wake.get()));
        for (int i = 0; i < 4; ++i) require(cadence.interval(now, true) == 3ms);
        for (auto delay : {6ms, 12ms, 24ms, 24ms}) require(cadence.interval(now, true) == delay);
        require(!cadence.signalled(now + 2ms, wake.get()));
        require(cadence.signalled(now + 3ms, wake.get()));
        require(!cadence.signalled(now + 6ms, wake.get()));
        require(cadence.interval(now + 7ms, false) == 3ms);
        require(cadence.finish(now, now + 1ms, true) == now + 3ms);
        require(cadence.finish(now, now + 9ms, true) == now + 12ms);
        require(SetEvent(wake.get()) && cadence.signalled(now + 9ms, wake.get()));
        require(cadence.finish(now, now + 9ms, false) == now + 3ms);
        require(cadence.samples == 3 && cadence.overdue == 1 && cadence.pollUs == 19000);
        for (unsigned i = 0; i < 31; ++i) require(cadence.interval(now, true, true) <= 24ms);
        require(cadence.interval(now, true, true) == 48ms && cadence.extended == 1);
        require(SetEvent(wake.get()) && cadence.signalled(now + 3ms, wake.get()));
        cadence.reset();
        require(cadence.interval(now, true, true) == 3ms);
        for (unsigned i = 0; i < 40; ++i) require(cadence.interval(now, true, false) <= 24ms);
        require(cadence.coveredScans == 0 && cadence.extended == 1);
        for (unsigned i = 1; i < 64; ++i) require(cadence.interval(now, true, true, true) <= 48ms);
        require(cadence.interval(now, true, true, true) == 96ms);
        require(cadence.interval(now, true, true, false) == 48ms);
        require(cadence.interval(now, true, false, true) == 24ms);
        require(cadence.interval(now, false, true, true) == 3ms);
        for (unsigned i = 1; i < 79; ++i) require(cadence.interval(now, true, true, true, true) <= 96ms);
        require(cadence.interval(now, true, true, true, true) == 192ms);
        for (unsigned i = 0; i < 16; ++i) cadence.interval(now, true, true, true, true);
        require(cadence.interval(now, true, true, true, true) == 384ms);
        require(cadence.interval(now, true, true, true, false) == 96ms);
        require(cadence.interval(now, true, false, true, true) == 24ms);
        cadence.reset();
        require(cadence.interval(now, true, true, true, true) == 3ms);
        ActiveQueueCadence init;
        require(init.finish(now, now + 1ms) == now + 3ms);
        require(SetEvent(wake.get()) && !init.signalled(wake.get()));
        require(init.finish(now, now + 3ms) == now + 6ms);
        require(!init.signalled(nullptr) && init.signalled(wake.get()));
        require(!init.signalled(wake.get()));
        require(init.finish(now, now + 14ms) == now + 17ms);
        require(!init.signalled(wake.get()));
        require(init.scans == 3 && init.overdue == 2 && init.wakes == 1 && init.pollUs == 18000);
    }
    using namespace idroid::gen;
    using namespace idroid::darwin;
    GuestSocket queue(32);
    queue.eventFilter = {1, 1, 0};
    uint32_t event[] = {24, 1, 2, 7, 9, 1};
    auto packet = std::span(reinterpret_cast<const char*>(event), sizeof event);
    require(!queue.enqueueEvent(packet) && !queue.ready(5));
    event[2] = 1;
    require(queue.enqueueEvent(packet) && queue.ready(5) == 1 && queue.handle == INVALID_SOCKET);
    std::vector<char> bytesOut(8);
    bool truncated = false;
    require(queue.packet(bytesOut, false, true, truncated, nullptr).value == 8 && truncated && queue.ready(1));
    bytesOut.resize(24);
    require(queue.packet(bytesOut, false, false, truncated, nullptr).value == 24 && !truncated && !queue.ready(1));
    require(!std::memcmp(bytesOut.data(), event, sizeof event));
    WindowsMemory memory(image);
    Process process(memory);
    Mounts paths;
    paths.systemParent = 1;
    paths.systemPid = 34;
    paths.systemFiles.push_back({1, O_WRONLY_, 1});
    process.load(image, bytes, {}, paths);
    require(process.syscall(B_socket, {2, 2, 0}).error && process.syscall(B_socket, {32, 3, 2}).error);
    auto socket = process.syscall(B_socket, {32, 3, 1});
    require(!socket.error);
    auto fd = socket.value;
    auto allocation = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!allocation.error);
    auto addr = allocation.value;
    uint32_t input[] = {1, 1, 0, 262144, 4};
    memory.write(addr, input, sizeof input);
    for (uint64_t command : {0x4004667a, 0x40487413}) {
        auto console = process.syscall(B_ioctl, {1, command, addr});
        auto missing = process.syscall(B_ioctl, {UINT64_MAX, command, addr});
        require(console.error && console.value == ENOTTY_);
        require(missing.error && missing.value == EBADF_);
        uint32_t unchanged = 0;
        memory.read(addr, &unchanged, sizeof unchanged);
        require(unchanged == input[0]);
    }
    require(process.syscall(B_ioctl, {fd, 0x800c6502, 0}).value == EFAULT_);
    require(!process.syscall(B_ioctl, {fd, 0x800c6502, addr}).error);
    require(!process.syscall(B_ioctl, {fd, 0x8004667e, addr}).error);
    require(!process.syscall(B_setsockopt, {fd, 0xffff, 0x1002, addr+12, 4}).error);
    require(!process.syscall(B_getsockopt, {fd, 0xffff, 0x1002, addr, addr+16}).error);
    memory.read(addr, input, sizeof input);
    require(input[0] == 262144);
    require(process.syscall(B_read, {fd, addr, 32}).value == EAGAIN_);
    require(process.syscall(B_write, {fd, addr, 32}).error);
    require(!process.syscall(B_close, {fd}).error);
}

static void checkInitProcessRecord(const Image& image, Bytes bytes, const std::filesystem::path& root) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct GuestMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsChildWait() const override { return true; }
    };
    Mounts paths;
    paths.systemParent = 1;
    paths.systemPid = 55;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemChildren = std::make_shared<system_process::Table>();
    paths.executableName = "/usr/libexec/example";
    GuestMemory memory(image);
    Process child(memory);
    child.load(image, bytes, {}, paths);
    auto buf = child.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!buf.error);
    auto base = buf.value;
    constexpr uint64_t size = sizeof(KinfoProc64);
    auto query = [&](uint32_t pid, bool sizing, uint64_t n = sizeof(KinfoProc64)) {
        const uint32_t oid[]{1, 14, 1, pid};
        memory.write(base, oid, sizeof oid);
        memory.write(base + 16, &n, sizeof n);
        auto r = child.syscall(B_sysctl, {base, 4, sizing ? 0 : base + 32, base + 16});
        if (r.error) return uint64_t(r.value);
        memory.read(base + 16, &n, sizeof n);
        return n;
    };
    require(query(1, false) == 0 && query(1, true) == 5 * size);
    auto& parent = paths.systemChildren->initInfo;
    parent.pid = 1;
    parent.status = 2;
    parent.startSeconds = 12345;
    std::memcpy(parent.command, "launchd", 8);
    require(query(1, true) == 6 * size && query(1, false, size - 1) == ENOMEM_);
    require(query(1, false) == size);
    KinfoProc64 record{};
    memory.read(base + 32, &record, sizeof record);
    require(!std::memcmp(&record, &parent, sizeof record));
    require(query(55, false) == size);
    memory.read(base + 32, &record, sizeof record);
    require(record.pid == 55 && record.parentPid == 1 && std::string_view(record.command) == "example");
    require(query(54, false) == 0);
    parent.status = 5;
    require(query(1, false) == 0);
}

// cloudd creates the database with SQLite and sets the UUID by path.
// Exercise the real syscall dispatcher, including a second guest opening
// the same file and a third guest with a different executable identity.
static void checkCloudDatabaseUUID(const Image& image, Bytes bytes, const std::filesystem::path& root) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct GuestMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsChildWait() const override { return true; }
    };
    Mounts paths;
    paths.systemParent = 1;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemChildren = std::make_shared<system_process::Table>();
    paths.credentials = {501, 501, 1, {501}};
    paths.signing.flags = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
    paths.executableName = "/System/Library/PrivateFrameworks/CloudKitDaemon.framework/Support/cloudd";
    std::filesystem::create_directories(paths.systemData / "mobile/Library/Caches/CloudKit/cloudd_db");
    std::array<uint8_t, 16> uuid{};
    for (unsigned i = 0; i < uuid.size(); ++i) uuid[i] = uint8_t(17 * i);
    for (unsigned n = 0; n < 4; ++n) {
        GuestMemory memory(image);
        Process process(memory);
        paths.systemPid = 50 + n;
        if (n == 1) paths.signing.flags &= ~codesign::bootStatusPlatform;
        if (n == 2) paths.signing.flags |= codesign::bootStatusPlatform;
        if (n == 3) paths.executableName = "/usr/libexec/other";
        process.load(image, bytes, {}, paths);
        auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!buf.error);
        const auto path = buf.value, key = path + 128, value = key + 64;
        constexpr char db[] = "/var/mobile/Library/Caches/CloudKit/cloudd_db/db";
        constexpr char name[] = "CKSQLiteDatabaseUUID";
        memory.write(path, db, sizeof db);
        memory.write(key, name, sizeof name);
        const uint64_t flags = n ? O_RDWR_ : O_RDWR_ | O_CREAT_;
        auto file = process.syscall(B_open, {path, flags, 0644});
        require(!file.error);
        if (!n) {
            memory.write(value, uuid.data(), uuid.size());
            require(process.syscall(B_setxattr, {path, key, value, 15}).value == EINVAL_);
            require(!process.syscall(B_setxattr, {path, key, value, 16}).error);
            require(process.syscall(B_listxattr, {path, 0, 0, 1}).value == sizeof name);
            const auto names = value + 64;
            require(process.syscall(B_flistxattr, {file.value, names, sizeof name - 1}).value == ERANGE_);
            require(process.syscall(B_flistxattr, {file.value, names, sizeof name}).value == sizeof name);
            char listed[sizeof name]{};
            memory.read(names, listed, sizeof listed);
            require(!std::memcmp(name, listed, sizeof listed));
            require(process.syscall(B_fsetxattr, {file.value, key, value, 16, 0, 2}).value == EEXIST_);
        } else if (n == 2) {
            require(process.syscall(B_getxattr, {path, key}).value == 16);
            require(process.syscall(B_fgetxattr, {file.value, key, value, 15}).value == ERANGE_);
            require(process.syscall(B_fgetxattr, {file.value, key, value, 16}).value == 16);
            std::array<uint8_t, 16> restored{};
            memory.read(value, restored.data(), restored.size());
            require(restored == uuid);
            require(!process.syscall(B_fremovexattr, {file.value, key}).error);
            require(process.syscall(B_getxattr, {path, key}).value == ENOATTR_);
        } else {
            require(process.syscall(B_setxattr, {path, key, value, 16}).value == EACCES_);
            require(process.syscall(B_fremovexattr, {file.value, key}).value == EACCES_);
        }
        require(!process.syscall(B_close, {file.value}).error);
    }
}

static void checkKeyboardContainer(const Image& image, Bytes bytes, const std::filesystem::path& root) {
    using namespace system_process;
    using namespace idroid::gen;
    using namespace idroid::darwin;
    namespace fs = std::filesystem;
    struct GuestMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsChildWait() const override { return true; }
    };
    auto entitlements = [](std::initializer_list<std::string_view> keys) {
        std::vector<uint8_t> blob{0xfa,0xde,0x71,0x72,0,0,0,0,0x70,0,2,1,1,0xb0,0};
        for (auto key : keys) {
            blob.insert(blob.end(), {0x30, uint8_t(5 + key.size()), 0x0c, uint8_t(key.size())});
            blob.insert(blob.end(), key.begin(), key.end());
            blob.insert(blob.end(), {1, 1, 0xff});
        }
        require(blob.size() < 138);
        blob[7] = uint8_t(blob.size());
        blob[9] = uint8_t(blob.size() - 10);
        blob[14] = uint8_t(blob.size() - 15);
        return blob;
    };
    Mounts paths;
    paths.systemParent = 1;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemChildren = std::make_shared<Table>();
    paths.credentials = {501, 501, 1, {501}};
    paths.signing.flags = PosterDirectory::required;
    paths.signing.derEntitlementsError = 0;
    paths.signing.identifier = "com.apple.containermanagerd";
    paths.signing.derEntitlements = entitlements({"com.apple.private.security.container-manager"});
    constexpr auto manager = "/usr/libexec/containermanagerd";
    require(KeyboardContainer::issuer(manager, paths.signing, {0, 0}));
    require(!KeyboardContainer::issuer(manager, paths.signing, paths.credentials));
    require(!KeyboardContainer::issuer("/usr/libexec/other", paths.signing, {0, 0}));
    paths.systemPid = 84;
    paths.systemAuditVersion = 145;
    paths.executableName = KeyboardContainer::client;
    paths.signing.identifier = KeyboardContainer::clientId;
    constexpr auto lookup = "com.apple.private.MobileContainerManager.otherIdLookup";
    constexpr auto storage = "com.apple.private.security.storage.Safari";
    KeyboardContainer grant{84, 145}, copy{};
    auto accepts = [&](const auto& signing, uint32_t version, std::string_view path) {
        return grant.acceptsPeer(PeerImage::encode(signing, 84, version, 0, path));
    };
    for (auto key : {lookup, storage}) {
        paths.signing.derEntitlements = entitlements({key});
        require(!accepts(paths.signing, 145, paths.executableName));
    }
    paths.signing.derEntitlements = entitlements({lookup, storage});
    require(accepts(paths.signing, 145, paths.executableName));
    require(!accepts(paths.signing, 146, paths.executableName));
    require(!accepts(paths.signing, 145, manager));
    auto wrong = paths.signing;
    wrong.flags &= ~codesign::bootStatusValid;
    require(!accepts(wrong, 145, paths.executableName));
    const auto path = std::string(mobile::mobileContainers) + "00000000-0000-0000-0000-000000000001";
    const auto directory = root / path.substr(sizeof("/private/") - 1);
    require(fs::create_directories(directory));
    auto metadata = directory / ".com.apple.mobile_container_manager.metadata.plist";
    // Binary plist with MCMMetadataContentClass=2 and the Safari bundle ID.
    constexpr char record[] = "bplist00\xd2\x01\x02\x03\x04_\x10\x17MCMMetadataContentClass"
        "_\x10\x15MCMMetadataIdentifier\x10\x02_\x10\x16" "com.apple.mobilesafari"
        "\x08\r'?A\0\0\0\0\0\0\1\1\0\0\0\0\0\0\0\5\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0Z";
    auto writeRecord = [&] {
        require(bool(std::ofstream(metadata, std::ios::binary).write(record, sizeof record - 1)));
    };
    writeRecord();
    Files files;
    files.mount(paths);
    files.setDataIdentity(paths.systemChildren->sharedMemory(), paths.credentials);
    auto dir = files.open(path, O_DIRECTORY_);
    stat64_ stat{};
    BootMemory::FileOwner key{};
    require(!dir.error && !files.stat(dir.value, stat, &key).error && !files.close(dir.value).error);
    grant.id = key.id;
    grant.created = key.created;
    auto& pending = paths.systemChildren->keyboardTransfers();
    KeyboardTransfers::Token token{};
    require(TccTransfers::generate(token) && !pending.issue(token, grant));
    const auto marked = "/.nofollow" + path;
    require(marked.size() + 1 == grant.path.size() + KeyboardContainer::noFollow.size());
    for (const auto& invalid : {"/.nofollow" + marked, "/.nofollow/" + path, "/.other" + path,
                                marked + "/", marked + "/../other", marked + "/Library", marked + "0",
                                "/.nofollow" + path.substr(8)})
        require(!grant.setSubject(invalid));
    require(grant.setSubject(path) && grant.path.data() == path);
    grant.path.fill(0);
    require(grant.setSubject(marked) && grant.path.data() == path);
    require(pending.issue(token, grant) && !pending.issue(token, grant));
    require(!pending.take(token, 83, 145, copy) && !pending.take(token, 84, 144, copy));
    pending.retire(84);
    require(!pending.take(token, 84, 145, copy));
    GuestMemory memory(image);
    Process process(memory);
    process.load(image, bytes, {}, paths);
    auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!buf.error);
    auto policy = buf.value, addr = policy + 64, arg = addr + 128, out = arg + 128;
    memory.write(policy, "Sandbox", 8);
    auto consume = [&] {
        uint64_t q[] = {addr, token.size(), out};
        memory.write(addr, token.data(), token.size());
        memory.write(arg, q, sizeof q);
        return process.syscall(B___mac_syscall, {policy, 6, arg});
    };
    require(pending.issue(token, grant) && !consume().error);
    require(consume().value == EACCES_);
    uint64_t release[3]{};
    memory.read(out, release, 8);
    memory.write(arg, release, sizeof release);
    require(!process.syscall(B___mac_syscall, {policy, 7, arg}).error);
    require(process.syscall(B___mac_syscall, {policy, 7, arg}).value == EINVAL_);
    require(TccTransfers::generate(token) && pending.issue(token, grant));
    std::ofstream(metadata, std::ios::binary) << "invalid";
    require(consume().error);
    writeRecord();
    const auto moved = directory.parent_path() / "old-safari";
    fs::rename(directory, moved);
    // A link back to the original directory has the expected file ID and
    // metadata. Resolution must reject it before checking either of them.
    std::error_code ec;
    fs::create_directory_symlink(fs::absolute(moved), directory, ec);
    if (!ec) {
        require(TccTransfers::generate(token) && pending.issue(token, grant));
        require(consume().error);
        require(fs::remove(directory));
    } else std::puts("SKIP keyboard container symlink creation unavailable");
    require(fs::create_directory(directory));
    writeRecord();
    require(TccTransfers::generate(token) && pending.issue(token, grant));
    require(consume().value == EACCES_);
}

static void checkPosterDirectory(const Image& image, Bytes bytes, const std::filesystem::path& root) {
    using namespace system_process;
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct GuestMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsChildWait() const override { return true; }
    };
    Mounts paths;
    paths.systemParent = 1;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemChildren = std::make_shared<Table>();
    paths.credentials = {501, 501, 1, {501}};
    paths.signing.flags = PosterDirectory::required;
    paths.systemPid = 158;
    paths.systemAuditVersion = 285;
    paths.executableName = "/System/Library/ExtensionKit/Extensions/CollectionsPoster.appex/CollectionsPoster";
    const auto ext = codesign::systemExtension(paths.executableName);
    require(ext && !PosterDirectory::provider(paths.executableName, paths.signing));
    paths.signing.identifier = ext->identifier;
    paths.signing.cdHash = ext->hash;
    require(PosterDirectory::provider(paths.executableName, paths.signing) == ext);
    auto wrong = paths.signing;
    wrong.cdHash[0] ^= 1;
    require(!PosterDirectory::provider(paths.executableName, wrong));
    wrong = paths.signing;
    wrong.flags &= ~codesign::bootStatusPlatform;
    require(!PosterDirectory::provider(paths.executableName, wrong));
    PosterDirectory grant{158, 285};
    const auto prefix = std::string(PosterDirectory::root);
    const std::string leaf = "com.apple.WallpaperKit.CollectionsPoster_158_A3F9554";
    const auto path = prefix + "temp/" + leaf;
    const auto trash = prefix + "trash/" + leaf;
    path.copy(grant.path.data(), grant.path.size());
    require(grant.matches(*ext, 158, 285));
    for (auto bad : {path + "/..", path + "F", path.substr(8), path.substr(0, path.size() - 1) + ".",
                     prefix + "trash/", prefix + "trashX/" + leaf, prefix + "trash/../temp/" + leaf,
                     trash + "/child", prefix + "trash/com.apple.WallpaperKit.CollectionsPoster_159_A3F9554"}) {
        PosterDirectory other{158, 285};
        bad.copy(other.path.data(), other.path.size());
        require(!other.matches(*ext, 158, 285));
    }
    std::filesystem::create_directories(paths.systemData / "mobile/Library/Application Support/com.apple.PosterKit/temp");
    std::filesystem::create_directories(paths.systemData / "mobile/Library/Application Support/com.apple.PosterKit/trash");
    Files files;
    files.mount(paths);
    files.setDataIdentity(paths.systemChildren->sharedMemory(), paths.credentials);
    require(!files.change(Files::Change::mkdir, path, AT_FDCWD_).error);
    auto dir = files.open(path, O_DIRECTORY_);
    stat64_ data{};
    BootMemory::FileOwner key{};
    require(!dir.error && !files.stat(dir.value, data, &key).error);
    require(!files.close(dir.value).error);
    grant.id = key.id;
    grant.created = key.created;
    auto& pending = paths.systemChildren->posterTransfers();
    PosterTransfers::Token token{};
    require(TccTransfers::generate(token) && pending.issue(token, grant));
    PosterDirectory copy{};
    require(!pending.issue(token, grant) && !pending.take(token, *ext, 157, 285, copy));
    require(!pending.take(token, *ext, 158, 284, copy));
    pending.retire(158);
    require(!pending.take(token, *ext, 158, 285, copy));

    // SpringBoard sends a writable snapshot destination directly to a
    // renderer. Unlike PosterBoard's temp URL, it carries no bundle ID.
    constexpr std::string_view spring = "/System/Library/CoreServices/SpringBoard.app/SpringBoard";
    const auto rootPath = std::string(PosterDirectory::snapshotRoot);
    const auto destination = rootPath + "rIENc1";
    const auto bundle = destination + "/Snapshot.pks";
    const auto composite = bundle + "/Resources/Composite.atx";
    auto client = paths;
    client.executableName =
        "/System/Library/ExtensionKit/Extensions/MercuryPosterExtension.appex/MercuryPosterExtension";
    auto mercury = codesign::systemExtension(client.executableName);
    require(mercury != nullptr);
    client.signing.identifier = mercury->identifier;
    client.signing.cdHash = mercury->hash;
    {
        auto signing = paths.signing;
        signing.identifier = PosterDirectory::springId;
        signing.cdHash = PosterDirectory::springHash;
        require(PosterDirectory::snapshotIssuer(spring, signing));
        require(!PosterDirectory::snapshotIssuer(PosterDirectory::issuer, signing));
        signing.serviceProxy = true;
        require(!PosterDirectory::snapshotIssuer(spring, signing));
        signing.serviceProxy = false;
        signing.cdHash[0] ^= 1;
        require(!PosterDirectory::snapshotIssuer(spring, signing));
        PosterDirectory snap{158, 285};
        snap.boardPid = 26;
        snap.boardVersion = 27;
        snap.snapshotTarget = PosterDirectory::snapshotProvider(*mercury);
        for (auto bad : {rootPath, destination + "/child", destination + "x", rootPath + "../abc",
                         rootPath + "abc-de", destination.substr(8), path}) {
            snap.path.fill(0);
            bad.copy(snap.path.data(), snap.path.size());
            require(!snap.matches(*mercury, 158, 285));
        }
        snap.path.fill(0);
        destination.copy(snap.path.data(), snap.path.size());
        require(snap.matches(*mercury, 158, 285) && !snap.matches(*ext, 158, 285));
        require(!snap.allowsDescriptor(*mercury, 158, 285,
            destination + "/com.apple.posterkit.provider.path.descriptor-123456"));
        std::filesystem::create_directories(paths.systemData / "mobile/tmp/PFTemporaryDirectory");
        require(!files.change(Files::Change::mkdir, destination, AT_FDCWD_).error);
        auto fd = files.open(destination, O_DIRECTORY_ | O_NOFOLLOW_ANY_);
        BootMemory::FileOwner destKey{};
        require(!fd.error && !files.stat(fd.value, data, &destKey).error && destKey.created);
        require(!files.close(fd.value).error);
        snap.id = destKey.id;
        snap.created = destKey.created;
        PosterTransfers::Token one{};
        require(TccTransfers::generate(one) && pending.issue(one, snap));
        require(!pending.take(one, *ext, 158, 285, copy));
        require(!pending.take(one, *mercury, 158, 286, copy));
        require(!pending.takeDescriptor(one, 26, 27, copy));
        pending.retire(26);
        require(!pending.take(one, *mercury, 158, 285, copy));

        GuestMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {}, client);
        auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!buf.error);
        auto policy = buf.value, addr = policy + 64, arg = addr + 128, out = arg + 128;
        memory.write(policy, "Sandbox", 8);
        memory.write(addr, one.data(), one.size());
        uint64_t consume[] = {addr, one.size(), out};
        memory.write(arg, consume, sizeof consume);
        require(pending.issue(one, snap));
        require(!process.syscall(B___mac_syscall, {policy, 6, arg}).error);
        require(process.syscall(B___mac_syscall, {policy, 6, arg}).value == EACCES_);

        // Mercury finishes the ATX under a temporary bundle before the
        // builder moves that entire directory to SpringBoard's destination.
        const std::string temporary = "/var/mobile/tmp/PFTemporaryDirectory/"
            "PUIPosterSnapshotBundleBuilder-6618477F-C195-444E-8331-528280EADD33";
        const auto resources = temporary + "/Resources";
        const auto staging = resources + "/Composite.atx";
        const auto source = out + 128, target = source + 256, name = target + 256, value = name + 96;
        memory.write(source, temporary.c_str(), temporary.size() + 1);
        require(!process.syscall(B_mkdir, {source, 0755}).error);
        memory.write(source, resources.c_str(), resources.size() + 1);
        require(!process.syscall(B_mkdir, {source, 0755}).error);
        const auto& first = snapshotProperties[0];
        memory.write(name, first.name, std::strlen(first.name) + 1);
        memory.write(value, &first.value, first.length);
        require(process.syscall(B_setxattr, {source, name, value, first.length}).value == ENOTSUP_);
        memory.write(source, staging.c_str(), staging.size() + 1);
        auto file = process.syscall(B_open, {source, O_CREAT_ | O_EXCL_ | O_RDWR_, 0644});
        require(!file.error);
        for (const auto& property : snapshotProperties) {
            memory.write(name, property.name, std::strlen(property.name) + 1);
            memory.write(value, &property.value, property.length);
            require(process.syscall(B_setxattr, {source, name, value, property.length + 1u}).value == EINVAL_);
            require(process.syscall(B_getxattr, {source, name}).value == ENOATTR_);
            require(!process.syscall(B_setxattr, {source, name, value, property.length}).error);
            require(process.syscall(B_fsetxattr, {file.value, name, value, property.length, 0, 2}).value == EEXIST_);
            require(process.syscall(B_fgetxattr, {file.value, name}).value == property.length);
        }
        require(!process.syscall(B_close, {file.value}).error);
        memory.write(source, temporary.c_str(), temporary.size() + 1);
        memory.write(target, bundle.c_str(), bundle.size() + 1);
        require(!process.syscall(B_rename, {source, target}).error);
        memory.write(source, staging.c_str(), staging.size() + 1);
        require(process.syscall(B_getxattr, {source, name}).value == ENOENT_);

        ++snap.created;
        require(pending.issue(one, snap));
        require(process.syscall(B___mac_syscall, {policy, 6, arg}).value == EACCES_);
    }
    // A caller with Mercury's path but the wrong signing hash cannot
    // overwrite the file. The recipient reads all four keys after the move.
    for (bool forged : {true, false}) {
        auto reader = client;
        if (forged) {
            reader.signing.cdHash[0] ^= 1;
        } else {
            reader.systemPid = 26;
            reader.systemAuditVersion = 27;
            reader.executableName = spring;
            reader.signing.identifier = PosterDirectory::springId;
            reader.signing.cdHash = PosterDirectory::springHash;
        }
        GuestMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {}, reader);
        auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!buf.error);
        const auto filename = buf.value, name = filename + 256, value = name + 96;
        memory.write(filename, composite.c_str(), composite.size() + 1);
        std::string expected;
        for (const auto& property : snapshotProperties) {
            memory.write(name, property.name, std::strlen(property.name) + 1);
            if (forged) {
                require(process.syscall(B_setxattr, {filename, name, value, property.length}).value == EACCES_);
                require(process.syscall(B_removexattr, {filename, name}).value == EACCES_);
                continue;
            }
            expected.append(property.name).push_back('\0');
            if (property.length > 1)
                require(process.syscall(B_getxattr, {filename, name, value, property.length - 1u}).value == ERANGE_);
            require(process.syscall(B_getxattr, {filename, name, value, property.length}).value == property.length);
            uint64_t restored = 0;
            memory.read(value, &restored, property.length);
            require(restored == property.value);
            // SpringBoard also updates orientation on the received bundle
            // and copies the attributes to its own runtime snapshot by fd.
            require(!process.syscall(B_setxattr, {filename, name, value, property.length, 0, 4}).error);
        }
        if (!forged) {
            require(process.syscall(B_listxattr, {filename, value, expected.size()}).value == expected.size());
            std::string listed(expected.size(), '\0');
            memory.read(value, listed.data(), listed.size());
            require(listed == expected);
            const auto runtime = destination + "/RuntimeSnapshot-home.atx";
            memory.write(filename, runtime.c_str(), runtime.size() + 1);
            auto file = process.syscall(B_open, {filename, O_CREAT_ | O_EXCL_ | O_RDWR_, 0644});
            require(!file.error);
            for (const auto& property : snapshotProperties) {
                memory.write(name, property.name, std::strlen(property.name) + 1);
                memory.write(value, &property.value, property.length);
                require(!process.syscall(B_fsetxattr, {file.value, name, value, property.length}).error);
                require(process.syscall(B_getxattr, {filename, name}).value == property.length);
            }
            require(!process.syscall(B_close, {file.value}).error);
        }
    }

    // A provider can return a single descriptor under its live temp grant.
    // Exercise the original file-issue ABI, then redeem in a separate process.
    grant.boardPid = 140;
    grant.boardVersion = 254;
    const auto suffix = std::string("/com.apple.posterkit.provider.path.descriptor-VCXmUc");
    const auto subject = path + suffix;
    require(grant.allowsDescriptor(*ext, 158, 285, subject));
    require(!grant.allowsDescriptor(*ext, 158, 284, subject));
    for (auto bad : {path, trash + suffix, path + "A" + suffix, subject + "/file",
                     path + "/.." + suffix, subject + "A", subject.substr(0, subject.size() - 1) + "."})
        require(!grant.allowsDescriptor(*ext, 158, 285, bad));
    require(!files.change(Files::Change::mkdir, subject, AT_FDCWD_).error);
    PosterTransfers::Token reply{}, stale{}, orphan{};
    {
        GuestMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {}, paths);
        auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!buf.error);
        auto policy = buf.value, addr = policy + 64, arg = addr + 128, out = arg + 128;
        auto name = out + 128, url = name + 128;
        memory.write(policy, "Sandbox", 8);
        memory.write(addr, token.data(), token.size());
        uint64_t consume[] = {addr, token.size(), out};
        memory.write(arg, consume, sizeof consume);
        require(pending.issue(token, grant));
        require(!process.syscall(B___mac_syscall, {policy, 6, arg}).error);
        uint64_t handle{};
        memory.read(out, &handle, sizeof handle);
        auto issue = [&](uint64_t flags, uint64_t pid, uint64_t version, const char* right) {
            uint64_t q[] = {name, 0, url, flags, out, pid, version};
            memory.write(arg, q, sizeof q);
            memory.write(name, right, std::strlen(right) + 1);
            memory.write(url, subject.c_str(), subject.size() + 1);
            return process.syscall(B___mac_syscall, {policy, 5, arg});
        };
        constexpr auto read = "com.apple.app-sandbox.read";
        require(issue(0x30002, 140, 253, read).value == EACCES_);
        require(issue(0x30002, 141, 254, read).value == EACCES_);
        require(issue(0x30002, 140, 254, "com.apple.app-sandbox.read-write").value == ENOTSUP_);
        require(issue(2, 140, 254, read).value == ENOTSUP_);
        require(!issue(2, 0, 0, read).error);
        memory.read(out, orphan.data(), orphan.size());
        pending.retire(140);
        require(!pending.takeDescriptor(orphan, 140, 254, copy));
        require(!issue(0x30002, 140, 254, read).error);
        memory.read(out, reply.data(), reply.size());
        require(!pending.take(reply, *ext, 158, 285, copy));
        require(!pending.takeDescriptor(reply, 141, 254, copy));
        require(!pending.takeDescriptor(reply, 140, 255, copy));
        require(!issue(2, 0, 0, read).error);
        memory.read(out, stale.data(), stale.size());
        uint64_t release[] = {handle, 0, 0};
        memory.write(arg, release, sizeof release);
        require(!process.syscall(B___mac_syscall, {policy, 7, arg}).error);
        require(issue(2, 0, 0, read).value == EACCES_);
    }
    {
        auto board = paths;
        board.systemPid = grant.boardPid;
        board.systemAuditVersion = grant.boardVersion;
        board.executableName = PosterDirectory::issuer;
        board.signing.identifier = PosterDirectory::boardId;
        GuestMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {}, board);
        auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!buf.error);
        auto policy = buf.value, addr = policy + 64, arg = addr + 128, out = arg + 128;
        memory.write(policy, "Sandbox", 8);
        // A signed poster host is not the process-information broker.
        constexpr char pidInfo[] = "process-info-pidinfo";
        memory.write(addr, pidInfo, sizeof pidInfo);
        uint64_t query[] = {out, board.systemPid, addr, 0, 0};
        memory.write(arg, query, sizeof query);
        require(!process.syscall(B___mac_syscall, {policy, 2, arg}).error);
        uint64_t denied = 0;
        memory.read(out, &denied, sizeof denied);
        require(denied == 1);
        query[1]++;
        memory.write(arg, query, sizeof query);
        require(process.syscall(B___mac_syscall, {policy, 2, arg}).value == ESRCH_);
        auto consume = [&](const auto& credential) {
            uint64_t q[] = {addr, credential.size(), out};
            memory.write(addr, credential.data(), credential.size());
            memory.write(arg, q, sizeof q);
            return process.syscall(B___mac_syscall, {policy, 6, arg});
        };
        require(!consume(reply).error);
        require(consume(reply).value == EACCES_);
        // PosterBoard confirms the non-purgeable policy on both the
        // descriptor directory and the identifiers written inside it.
        const auto filename = out + 128;
        auto checkPin = [&](const std::string& file, uint32_t expected) {
            memory.write(filename, file.c_str(), file.size() + 1);
            auto opened = process.syscall(B_open, {filename, 0, 0});
            require(!opened.error);
            auto fd = opened.value;
            constexpr uint32_t pin = 0xc0084a44;
            uint64_t policyValue = 0;
            memory.write(arg, &policyValue, sizeof policyValue);
            require(process.syscall(B_ffsctl, {fd, pin, 0, 0}).value == EFAULT_);
            require(process.syscall(B_ffsctl, {fd, pin, arg, 1}).value == ENOTSUP_);
            require(process.syscall(B_fsctl, {filename, pin, arg, 0}).value == ENOTSUP_);
            auto pinned = process.syscall(B_ffsctl, {fd, pin, arg, 0});
            require(pinned.error == (expected != 0) && pinned.value == expected);
            memory.read(arg, &policyValue, sizeof policyValue);
            require(policyValue == 0);
            policyValue = 0x18205;
            memory.write(arg, &policyValue, sizeof policyValue);
            require(process.syscall(B_ffsctl, {fd, pin, arg, 0}).value == ENOTSUP_);
            memory.read(arg, &policyValue, sizeof policyValue);
            require(policyValue == 0x18205);
            require(!process.syscall(B_close, {fd}).error);
            policyValue = 0;
            memory.write(arg, &policyValue, sizeof policyValue);
            require(process.syscall(B_ffsctl, {fd, pin, arg, 0}).value == EBADF_);
        };
        checkPin(subject, 0);
        // Foundation probes the root's validattr before setting NSURLIsPackageKey
        // on a data directory. Setter bytes start at zero, getter bytes follow
        // the length, returned masks and object type.
        {
            constexpr uint32_t finder = 0x4000, returned = 0x80000000;
            uint32_t fields[] = {5, 0, 0xc0000000, 0, 0, 0};
            memory.write(addr, fields, sizeof fields);
            memory.write(filename, "/", 2);
            require(!process.syscall(B_getattrlist, {filename, addr, out, 44, 0x20}).error);
            uint32_t valid[11]{};
            memory.read(out, valid, sizeof valid);
            require(valid[0] == 44 && (valid[1] & finder));
            fields[2] = 0;
            auto request = [&](uint32_t bits) {
                fields[1] = bits;
                memory.write(addr, fields, sizeof fields);
            };
            request(finder);
            uint8_t value[36]{};
            value[8] = 0x20;
            value[31] = 0x39;
            value[32] = 0xff;
            memory.write(arg, value, sizeof value);
            require(process.syscall(B_setattrlist, {filename, addr, arg, 36, 1}).value == EROFS_);
            memory.write(filename, subject.c_str(), subject.size() + 1);
            auto readBack = [&](bool present) {
                request(returned | finder | 8 | 0x8000);
                require(!process.syscall(B_getattrlist, {filename, addr, out, 64, 0x25}).error);
                uint32_t words[16]{};
                memory.read(out, words, sizeof words);
                require(words[0] == 64 && words[1] == fields[1] && words[6] == 2 && words[15] == 501);
                uint8_t empty[32]{};
                require(!std::memcmp(words + 7, present ? value : empty, 32));
                request(finder);
            };
            readBack(false);
            require(process.syscall(B_setattrlist, {filename, addr, arg, 31, 1}).value == EINVAL_);
            require(process.syscall(B_setattrlist, {filename, addr, 0, 32, 1}).value == EFAULT_);
            require(!process.syscall(B_setattrlist, {filename, addr, arg, 36, 1}).error);
            readBack(true);
            BootMemory::FinderInfo empty{};
            memory.write(arg, empty.data(), empty.size());
            request(finder | 0x20000);
            require(process.syscall(B_setattrlist, {filename, addr, arg, 36, 1}).value == ENOTSUP_);
            readBack(true);
            auto dir = process.syscall(B_open, {filename, O_DIRECTORY_});
            require(!dir.error && !process.syscall(B_fsetattrlist, {dir.value, addr, arg, 32}).error);
            require(!process.syscall(B_close, {dir.value}).error);
            require(process.syscall(B_fsetattrlist, {dir.value, addr, arg, 32}).value == EBADF_);
            readBack(false);
        }
        const auto identifier = subject + "/com.apple.posterkit.role.identifier";
        memory.write(filename, identifier.c_str(), identifier.size() + 1);
        auto created = process.syscall(B_open, {filename, O_CREAT_ | O_EXCL_ | O_RDWR_, 0600});
        require(!created.error && !process.syscall(B_close, {created.value}).error);
        {
            uint32_t attrs[] = {5, 0x24200, 0, 0, 0, 0};
            memory.write(addr, attrs, sizeof attrs);
            uint32_t values[13] = {1222333444, 0, 500000000, 0, 0x20};
            values[12] = 0640;
            memory.write(arg, values, sizeof values);
            require(process.syscall(B_setattrlist, {filename, addr, arg, 51, 1}).value == EINVAL_);
            require(!process.syscall(B_setattrlist, {filename, addr, arg, 52, 1}).error);
            values[2] = 1000000000;
            values[12] = 0777;
            memory.write(arg, values, sizeof values);
            require(process.syscall(B_setattrlist, {filename, addr, arg, 52, 1}).value == EINVAL_);
            require(!process.syscall(B_getattrlist, {filename, addr, out, 56, 1}).error);
            uint32_t record[14]{};
            memory.read(out, record, sizeof record);
            require(record[0] == 56 && record[1] == values[0] && record[3] == 500000000 &&
                    record[5] == 0x20 && (record[13] & 0777) == 0640);
        }
        checkPin(identifier, 0);
        require(!process.syscall(B_unlink, {filename}).error);
        checkPin("/usr/share/icu/icutzformat.txt", EROFS_);
        checkPin("/private/var/db/timezone", EPERM_);
        require(!files.change(Files::Change::rmdir, subject, AT_FDCWD_).error);
        require(!files.change(Files::Change::mkdir, subject, AT_FDCWD_).error);
        require(consume(stale).value == EACCES_);
    }

    GuestMemory memory(image);
    Process process(memory);
    process.load(image, bytes, {}, paths);
    auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!buf.error);
    auto policy = buf.value, addr = policy + 64, arg = addr + 128, out = arg + 128;
    memory.write(policy, "Sandbox", 8);
    memory.write(addr, token.data(), token.size());
    uint64_t consume[] = {addr, token.size(), out};
    memory.write(arg, consume, sizeof consume);
    grant.created++;
    require(pending.issue(token, grant));
    require(process.syscall(B___mac_syscall, {policy, 6, arg}).value == EACCES_);
    grant.created--;
    require(pending.issue(token, grant));
    require(!process.syscall(B___mac_syscall, {policy, 6, arg}).error);
    require(process.syscall(B___mac_syscall, {policy, 6, arg}).value == EACCES_);
    uint64_t first{}, second{};
    memory.read(out, &first, 8);
    require(!files.change(Files::Change::mkdir, trash, AT_FDCWD_).error);
    dir = files.open(trash, O_DIRECTORY_);
    require(!dir.error && !files.stat(dir.value, data, &key).error);
    require(!files.close(dir.value).error && !grant.sameDirectory(key));
    trash.copy(grant.path.data(), grant.path.size());
    require(grant.matches(*ext, 158, 285));
    grant.id = key.id;
    grant.created = key.created;
    require(TccTransfers::generate(token) && pending.issue(token, grant));
    memory.write(addr, token.data(), token.size());
    require(!process.syscall(B___mac_syscall, {policy, 6, arg}).error);
    memory.read(out, &second, 8);
    require(first && second && first != second);
    for (auto handle : {first, second}) {
        uint64_t release[] = {handle, 0, 0};
        memory.write(arg, release, sizeof release);
        require(!process.syscall(B___mac_syscall, {policy, 7, arg}).error);
        require(process.syscall(B___mac_syscall, {policy, 7, arg}).value == EINVAL_);
    }
}

static void checkReadOnlyFileViews(const Image& image, Bytes bytes, const std::filesystem::path& root) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct Probe : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool supportsSharedFiles() const override { return true; }
        bool supportsChildWait() const override { return true; }
        std::vector<const uint8_t*> views;
        void mapShared(uint64_t base, uint64_t length, unsigned prot, void* view) override {
            require(prot == 1);
            views.push_back(static_cast<const uint8_t*>(view));
            // Mirror into the native test address space, but inspect the
            // actual host backing supplied to the translated backend below.
            map(base, length, prot, {views.back(), size_t(length)});
        }
    } memory(image);
    Mounts paths;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemParent = 1;
    paths.systemPid = 42;
    paths.systemChildren = std::make_shared<system_process::Table>();
    Process process(memory);
    process.load(image, bytes, {}, paths);
    constexpr char path[] = "/usr/share/resource.bin";
    auto file = root / (path + 1);
    std::string contents(3 * kPage, 'a');
    contents[kPage] = 'b';
    contents[2 * kPage] = 'c';
    contents += "tail";
    require(bool(std::ofstream(file, std::ios::binary) << contents));
    auto buffer = process.syscall(B_mmap, {0, kPage, 3, MAP_PRIVATE_ | MAP_ANON_, UINT64_MAX});
    require(!buffer.error);
    memory.write(buffer.value, path, sizeof path);
    auto fd = process.syscall(B_open, {buffer.value, O_RDONLY_});
    require(!fd.error);
    // A guest page offset need not be a Windows allocation boundary.
    auto range = process.syscall(B_mmap, {0, contents.size() - kPage, 1, MAP_SHARED_, fd.value, kPage});
    require(!range.error && memory.views.size() == 2);
    MEMORY_BASIC_INFORMATION region{};
    auto prefix = memory.views[0], tail = memory.views[1];
    require(VirtualQuery(prefix, &region, sizeof region) && region.Type == MEM_MAPPED &&
            region.Protect == PAGE_READONLY);
    require(*prefix == 'b' && !std::memcmp(tail, "tail", 4));
    require(std::all_of(tail + 4, tail + kPage, [](auto b) { return !b; }));
    auto denied = process.syscall(B_mprotect, {range.value, kPage, 3});
    require(denied.error && denied.value == EACCES_);
    auto priv = process.syscall(B_mmap, {0, kPage, 1, MAP_PRIVATE_, fd.value, 0});
    require(!priv.error && !process.syscall(B_mprotect, {priv.value, kPage, 3}).error);
    // The old read path accepts rounding into the final page but rejects
    // a whole missing page, even when replacing an existing mapping.
    auto padded = process.syscall(B_mmap, {0, 2 * kPage, 1, MAP_SHARED_, fd.value, 2 * kPage});
    require(!padded.error && memory.views.size() == 2);
    auto invalid = process.syscall(B_mmap, {range.value, 3 * kPage, 1, MAP_SHARED_ | MAP_FIXED_, fd.value, 2 * kPage});
    require(invalid.error && invalid.value == EINVAL_);
    require(!process.syscall(B_close, {fd.value}).error);
    require(!process.syscall(B_munmap, {range.value, kPage}).error);
    require(prefix[kPage] == 'c' && tail[0] == 't');
    auto writer = [&] {
        return CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    };
    require(writer() == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION);
    require(!process.syscall(B_munmap, {range.value + kPage, 2 * kPage}).error);
    auto handle = writer();
    require(handle != INVALID_HANDLE_VALUE && CloseHandle(handle));
}

// Observe copy-in at the syscall boundary, including unsuccessful lookups.
// A second read of the same guest pointer could see different shared bytes.
static void checkNoFollowStat(const Image& image, Bytes bytes) {
    namespace fs = std::filesystem;
    using namespace idroid::gen;
    using namespace idroid::darwin;
    const auto root = fs::absolute("build") / ("no-follow-" + std::to_string(GetCurrentProcessId()) +
                                               "-" + std::to_string(GetTickCount64()));
    require(fs::create_directory(root));
    require(fs::create_directories(root / "var/db/timezone"));
    require(fs::create_directories(root / "var/Managed Preferences/mobile"));
    for (auto name : {"usr/share/zoneinfo.default/+VERSION", "usr/share/icu/icutzformat.txt",
                      "usr/share/zoneinfo.default/America/Los_Angeles"}) {
        fs::create_directories((root / name).parent_path());
        require(bool(std::ofstream(root / name, std::ios::binary) << "fixture"));
    }
    checkInitProcessRecord(image, bytes, root);
    checkReadOnlyFileViews(image, bytes, root);
    checkCloudDatabaseUUID(image, bytes, root);
    checkPosterDirectory(image, bytes, root);
    checkKeyboardContainer(image, bytes, root);
    {
        struct StatMemory : WindowsMemory {
            using WindowsMemory::WindowsMemory;
            uint64_t watched = 0;
            unsigned starts = 0;
            bool supportsChildWait() const override { return true; }
            void read(uint64_t address, void* data, size_t length) override {
                if (watched && address == watched) ++starts;
                WindowsMemory::read(address, data, length);
            }
        } memory(image);
        Mounts paths;
        paths.systemParent = 1;
        paths.systemPid = 42;
        paths.sysroot = root;
        paths.systemData = root / "var";
        paths.credentials = {501, 501, 1, {501}};
        paths.systemChildren = std::make_shared<system_process::Table>();
        Process process(memory);
        process.load(image, bytes, {}, paths);
        auto allocation = process.syscall(B_mmap, {0, 2 * kPage, 3, 0x1002, UINT64_MAX});
        require(!allocation.error);
        const auto path = allocation.value, out = path + kPage / 2, boundary = path + kPage;
        auto put = [&](uint64_t at, const char* name) { memory.write(at, name, std::strlen(name) + 1); };
        auto one = [&](uint64_t at, auto call, uint64_t expected = 0) {
            memory.watched = at;
            memory.starts = 0;
            auto result = call();
            memory.watched = 0;
            require(memory.starts == 1);
            require(result.error == bool(expected) && result.value == expected);
        };
        auto noFollow = [&](uint64_t at, uint64_t expected = 0) {
            one(at, [&] { return process.syscall(B_lstat64, {at, out}); }, expected);
        };
        auto readStat = [&] {
            stat64_ info{};
            memory.read(out, &info, sizeof info);
            return info;
        };
        // libc realpath uses this exact identity request on every component.
        // A missing target must not hide the alias or leak its metadata.
        {
            const auto attr = out + 512;
            const uint32_t fields[] = {5, 0x2b, 0, 0, 0, 0};
            memory.write(attr, fields, sizeof fields);
            auto checkType = [&](uint32_t option, uint32_t type, const stat64_& expected) {
                one(path, [&] { return process.syscall(B_getattrlist, {path, attr, out, 128, option}); });
                uint32_t words[7]{};
                memory.read(out, words, sizeof words);
                require(words[1] == 24 && words[3] == uint32_t(expected.dev) && words[4] == type);
                require(words[5] == uint32_t(expected.ino) && words[6] == uint32_t(expected.ino >> 32));
            };
            for (auto entry : {"/var", "/etc", "/tmp", "/Library/Preferences",
                               "/Library/Managed Preferences/mobile"}) {
                put(path, entry);
                noFollow(path);
                const auto link = readStat();
                require(link.mode == 0120777 && link.dev == 1 && link.nlink == 1);
                checkType(1, 5, link);
                auto result = process.syscall(B_readlink, {path, out, 128});
                require(!result.error && result.value == uint64_t(link.size));
                if (std::string_view(entry) == "/Library/Managed Preferences/mobile") {
                    constexpr std::string_view target = "../../private/var/Managed Preferences/mobile";
                    std::array<char, target.size()> text{};
                    require(result.value == text.size());
                    memory.read(out, text.data(), text.size());
                    require(std::string_view(text.data(), text.size()) == target);
                }
            }
            for (auto leaf : {"CoreGlyphs.bundle", "CoreGlyphsPrivate.bundle", "CoreGlyphsPriority.bundle"}) {
                const auto entry = std::string("/System/Library/CoreServices/") + leaf;
                const auto target = std::string("../PrivateFrameworks/SFSymbols.framework//") + leaf;
                const auto resolved = std::string("System/Library/PrivateFrameworks/SFSymbols.framework/") + leaf;
                require(fs::create_directories(root / resolved));
                require(bool(std::ofstream(root / resolved / "Assets.car", std::ios::binary) << leaf));
                put(path, entry.c_str());
                noFollow(path);
                const auto link = readStat();
                require(link.mode == 0120777 && uint64_t(link.size) == target.size());
                checkType(1, 5, link);
                auto result = process.syscall(B_readlink, {path, out, 128});
                require(!result.error && result.value == target.size());
                char text[128]{};
                memory.read(out, text, result.value);
                require(target == text);
                require(!process.syscall(B_stat64, {path, out}).error);
                checkType(0, 2, readStat());
                put(path, (entry + "/Assets.car").c_str());
                auto file = process.syscall(B_open, {path, O_RDONLY_});
                require(!file.error && !process.syscall(B_fstat64, {file.value, out}).error);
                const auto viaLink = readStat();
                require(!process.syscall(B_close, {file.value}).error);
                put(path, ("/" + resolved + "/Assets.car").c_str());
                require(!process.syscall(B_stat64, {path, out}).error);
                require(viaLink.ino == readStat().ino && viaLink.dev == 1 && uint64_t(viaLink.size) == std::strlen(leaf));
                put(path, (entry + ".other/Assets.car").c_str());
                require(process.syscall(B_stat64, {path, out}).value == ENOENT_);
            }
            // The isolated guest starts with no standard descriptors. Match
            // launchd's service setup before the O_EVTONLY directory open.
            put(path, "/dev/null");
            for (unsigned i = 0; i < 3; ++i) {
                auto fd = process.syscall(B_open, {path, O_RDWR_});
                require(!fd.error && fd.value == i);
            }
            put(path, "/Library/Managed Preferences/mobile/");
            auto watch = process.syscall(B_open, {path, O_EVTONLY_, 0});
            require(!watch.error && watch.value == 3);
            require(!process.syscall(B_fstat64, {watch.value, out}).error);
            const auto managed = readStat();
            require(!process.syscall(B_close, {watch.value}).error);
            for (unsigned i = 0; i < 3; ++i) require(!process.syscall(B_close, {i}).error);
            put(path, "/var/Managed Preferences/mobile");
            require(!process.syscall(B_stat64, {path, out}).error);
            require(managed.dev == 2 && managed.ino == readStat().ino);
            put(path, "/var");
            require(!process.syscall(B_stat64, {path, out}).error);
            const auto target = readStat();
            require(target.dev == 2 && (target.mode & 0170000) == 0040000);
            checkType(0, 2, target);
            for (auto entry : {"/var/", "/private/var"}) {
                put(path, entry);
                checkType(1, 2, target);
            }
            put(path, "/var");
            const uint32_t full[] = {5, 0x08000000, 0, 0, 0, 0};
            memory.write(attr, full, sizeof full);
            require(!process.syscall(B_getattrlist, {path, attr, out, 128, 1}).error);
            char alias[5]{};
            memory.read(out + 12, alias, sizeof alias);
            require(!std::memcmp(alias, "/var", sizeof alias));
        }
        constexpr auto firmware = "/usr/share/zoneinfo.default/+VERSION";
        put(path, firmware);
        noFollow(path);
        auto item = readStat();
        require(item.mode == 0100444 && item.size == 7);
        // Read a data-volume snapshot with the same flags as eligibility.plist.
        {
            require(bool(std::ofstream(root / "var/db/snapshot", std::ios::binary) << "fixture"));
            put(path, "/var/db/snapshot");
            auto fd = process.syscall(B_open, {path, O_RDONLY_});
            require(!fd.error);
            auto snapshot = process.syscall(B_mmap, {0, 7, 1, 0x40402, fd.value, 0});
            require(!snapshot.error);
            auto fails = [&](uint64_t prot, uint64_t flags, uint64_t offset, uint64_t expected) {
                auto r = process.syscall(B_mmap, {0, 7, prot, flags, fd.value, offset});
                require(r.error && r.value == expected);
            };
            fails(5, 0x40402, 0, EACCES_);
            fails(1, 0x40402, kPage, EINVAL_);
            fails(1, 0x40402, 1, EINVAL_);
            fails(1, 0x40401, 0, EINVAL_);
            fails(1, 0x41402, 0, EINVAL_);
            require(!process.syscall(B_close, {fd.value}).error);
            char contents[8]{};
            memory.read(snapshot.value, contents, sizeof contents);
            require(!std::memcmp(contents, "fixture", sizeof contents));
            require(!process.syscall(B_munmap, {snapshot.value, kPage}).error);
            put(path, firmware);
        }
        one(path, [&] { return process.syscall(B_lstat64, {path, 0}); }, EFAULT_);
        put(path, "/usr/share/zoneinfo.default/missing");
        noFollow(path, ENOENT_);
        put(path, "/usr/share/zoneinfo.default");
        auto dir = process.syscall(B_open, {path, O_DIRECTORY_});
        require(!dir.error);
        put(path, "+VERSION");
        auto atDir = [&] { return process.syscall(B_fstatat64, {dir.value, path, out, AT_SYMLINK_NOFOLLOW_}); };
        one(path, atDir);
        require(readStat().ino == item.ino && readStat().dev == item.dev);
        require(!process.syscall(B_close, {dir.value}).error);
        one(path, atDir, EBADF_);

        // A name can cross a page, end in the last readable byte, or run
        // into an inaccessible next page. Keep the existing copyIn errors.
        const size_t length = std::strlen(firmware);
        put(boundary - length, firmware);
        noFollow(boundary - length);
        require(!process.syscall(B_mprotect, {boundary, kPage, 0}).error);
        noFollow(boundary - length, EFAULT_);
        put(boundary - length - 1, firmware);
        noFollow(boundary - length - 1);
        std::string longName(idroid::path::kMax, 'x');
        memory.write(path, longName.data(), longName.size());
        noFollow(path, ENAMETOOLONG_);

        Files publisher;
        publisher.mount(paths);
        publisher.setDataIdentity(paths.systemChildren->sharedMemory(), {});
        constexpr auto zone = "/var/db/timezone/zoneinfo";
        put(path, zone);
        noFollow(path, ENOENT_);
        require(!publisher.timezoneLink("/usr/share/zoneinfo.default", zone).error);
        noFollow(path);
        require(readStat().mode == 0120777);
        one(path, [&] { return process.syscall(B_stat64, {path, out}); });
        require(readStat().mode == 0040555);
        put(path, "/private/var/db/timezone/zoneinfo");
        one(path, [&] { return process.syscall(B_fstatat64, {UINT32_MAX, path, out, AT_SYMLINK_NOFOLLOW_}); });
        require(readStat().mode == 0120777);

        constexpr auto parent = "/var/db/owned", child = "/var/db/owned/item";
        require(!publisher.change(Files::Change::mkdir, parent, AT_FDCWD_).error);
        auto folder = publisher.open(parent, O_DIRECTORY_);
        auto file = publisher.open(child, O_CREAT_ | O_RDWR_, false, AT_FDCWD_, 0600);
        require(!folder.error && !file.error);
        require(!publisher.close(file.value).error);
        require(!publisher.setDataMode(folder.value, 0700).error);
        put(path, child);
        noFollow(path, EACCES_);
        constexpr uint32_t search = BootMemory::GroupAcl::search;
        require(!publisher.setDirectoryAcl(folder.value, {501, search, 0}).error);
        noFollow(path);
        const auto owned = readStat();
        require(owned.uid == 0 && owned.gid == 0 && (owned.mode & 0777) == 0600);
        put(path, parent);
        uint64_t capacity = 128;
        const auto security = out + 256, size = out + 512;
        memory.write(size, &capacity, sizeof capacity);
        one(path, [&] { return process.syscall(B_lstat64_extended, {path, out, security, size}); });
        uint32_t acl[17]{};
        memory.read(size, &capacity, sizeof capacity);
        memory.read(security, acl, sizeof acl);
        require(capacity == sizeof acl && acl[0] == 0x012cc16d && acl[9] == 1 && acl[16] == search);
        require(!publisher.setDirectoryAcl(folder.value, {}).error);
        put(path, child);
        noFollow(path, EACCES_);
        require(!publisher.close(folder.value).error);

        // Only the virtual link has no descriptor requirement.
        const uint64_t limits[] = {0, paths.fileLimits.hard};
        memory.write(size, limits, sizeof limits);
        require(!process.syscall(B_setrlimit, {8, size}).error);
        put(path, firmware);
        noFollow(path, EMFILE_);
        put(path, zone);
        noFollow(path);
        require(readStat().mode == 0120777);
    }
    fs::remove_all(root);
}

static void checkSystemAttributes(const Image& image, Bytes bytes) {
    namespace fs = std::filesystem;
    using namespace idroid::gen;
    using namespace idroid::darwin;
    const auto root = fs::absolute("build") / ("attributes-" + std::to_string(GetCurrentProcessId()) +
                                               "-" + std::to_string(GetTickCount64()));
    require(fs::create_directory(root));
    require(fs::create_directory(root / "Items"));
    require(fs::copy_file("build/hello", root / "Items/tool"));
    {
        std::ofstream data(root / "Items/data", std::ios::binary);
        data << std::string(64, 'd');
        require(bool(data));
    }
    {
        WindowsMemory memory(image);
        Process process(memory);
        Mounts paths;
        paths.systemParent = 1;
        paths.systemPid = 42;
        paths.sysroot = root;
        process.load(image, bytes, {}, paths);
        auto allocation = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!allocation.error);
        const auto path = allocation.value, attr = path + 128, buffer = attr + 128;
        constexpr uint32_t mode = 0x20000, access = 0x200000, type = 8, name = 1, returned = 0x80000000;
        auto putPath = [&](const char* value) { memory.write(path, value, std::strlen(value) + 1); };
        auto request = [&](uint32_t mask) {
            const uint32_t fields[] = {5, mask, 0, 0, 0, 0};
            memory.write(attr, fields, sizeof fields);
        };
        for (const char* item : {"/Items/tool", "/Items/data", "/Items"}) {
            putPath(item);
            const bool directory = !std::strcmp(item, "/Items");
            const bool executable = std::strcmp(item, "/Items/data") != 0;
            const uint32_t permissions = executable ? 0555 : 0444;
            // LaunchServices bundle traversal requests NAME, DEVID, OBJTYPE
            // and OBJID. Compare the packed identity with an independent stat.
            require(!process.syscall(B_stat64, {path, buffer}).error);
            stat64_ expected{};
            memory.read(buffer, &expected, sizeof expected);
            request(0x2b);
            require(!process.syscall(B_getattrlist, {path, attr, buffer, 128}).error);
            uint32_t identity[7]{};
            memory.read(buffer, identity, sizeof identity);
            const auto leaf = std::strrchr(item, '/') + 1;
            require(identity[1] == 24 && identity[2] == std::strlen(leaf) + 1);
            require(identity[3] == uint32_t(expected.dev) && identity[4] == (directory ? 2u : 1u));
            require((uint64_t(identity[6]) << 32 | identity[5]) == expected.ino);
            char actual[16]{};
            require(identity[2] <= sizeof actual);
            memory.read(buffer + 28, actual, identity[2]);
            require(!std::memcmp(actual, leaf, identity[2]));
            for (uint32_t fields : {type, mode, access, type | mode | access, type}) {
                request(fields);
                require(!process.syscall(B_getattrlist, {path, attr, buffer, 16}).error);
                uint32_t words[4]{};
                memory.read(buffer, words, sizeof words);
                unsigned n = 1;
                if (fields & type) require(words[n++] == (directory ? 2u : 1u));
                if (fields & mode) require(words[n++] == ((directory ? 0040000u : 0100000u) | permissions));
                if (fields & access) require(words[n++] == (permissions & 7));
                require(words[0] == n * 4);
            }
        }
        putPath("/Items/missing");
        require(process.syscall(B_getattrlist, {path, attr, buffer, 16}).value == ENOENT_);
        putPath("/Items");
        for (uint32_t fields : {type, type | mode | access}) {
            const auto fd = process.syscall(B_open, {path, O_DIRECTORY_});
            require(!fd.error);
            request(fields | returned | name);
            auto result = process.syscall(B_getattrlistbulk, {fd.value, attr, buffer, 512});
            require(!result.error && result.value == 2);
            uint64_t pos = buffer;
            unsigned seen = 0;
            for (unsigned i = 0; i < 2; ++i) {
                uint32_t words[11]{};
                memory.read(pos, words, sizeof words);
                require(words[0] >= 40 && words[0] <= 256 && words[1] == (fields | returned | name));
                require(words[7] == 5 && words[8] == 1);
                char leaf[5]{};
                memory.read(pos + 24 + words[6], leaf, sizeof leaf);
                const bool tool = !std::memcmp(leaf, "tool", 5);
                require(tool || !std::memcmp(leaf, "data", 5));
                seen |= tool ? 1u : 2u;
                if (fields & mode) require(words[9] == (tool ? 0100555u : 0100444u));
                if (fields & access) require(words[10] == (tool ? 5u : 4u));
                pos += words[0];
            }
            require(seen == 3 && !process.syscall(B_close, {fd.value}).error);
        }
    }
    fs::remove(root / "Items/data");
    fs::remove(root / "Items/tool");
    fs::remove(root / "Items");
    fs::remove(root);
}

static void checkFileLimits(const Image& image, Bytes bytes) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    WindowsMemory memory(image);
    Process process(memory);
    Mounts paths;
    paths.fileLimits = {4, 512};
    process.load(image, bytes, {}, paths);
    auto allocation = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
    require(!allocation.error);
    auto addr = allocation.value;
    auto set = [&](uint64_t soft, uint64_t hard) {
        uint64_t limits[] = {soft, hard};
        memory.write(addr, limits, sizeof limits);
        return process.syscall(B_setrlimit, {0x1008, addr});
    };
    require(process.syscall(B_setrlimit, {8, 0}).value == EFAULT_);
    require(process.syscall(B_setrlimit, {0x2008, addr}).value == EINVAL_);
    require(set(5, 4).value == EINVAL_);
    require(set(5, 513).value == EPERM_);
    require(process.syscall(B_dup, {0}).value == 3);
    require(process.syscall(B_dup, {0}).value == EMFILE_);
    require(!set(512, 512).error);
    require(process.syscall(B_dup2, {0, 511}).value == 511);
    require(!set(4, 4).error);
    require(set(5, 5).value == EPERM_);
    require(!process.syscall(B_getrlimit, {8, addr}).error);
    uint64_t result[2]{};
    memory.read(addr, result, sizeof result);
    require(result[0] == 4 && result[1] == 4);
    require(!process.syscall(B_close, {3}).error);
    require(process.syscall(B_dup, {511}).value == 3);
    require(process.syscall(B_dup2, {0, 4}).value == EBADF_);
    require(!process.syscall(B_close, {511}).error);
}

static void checkPolicySession(const Image& image, Bytes bytes) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct Caller {
        Ports ports{48};
        bool copyIn(uint64_t, void*, size_t) { return false; }
        bool copyOut(uint64_t, const void*, size_t) { return false; }
    } caller;
    PolicySession storage{std::make_shared<PolicyState>()};
    auto first = Necp::policySession(storage), second = Necp::policySession(storage);
    caller.ports.kernel.auditVersion = 1;
    require(!first->sessionAction(caller, {0, 8}).error);
    require(!second->sessionAction(caller, {0, 8}).error);
    storage.state->pending.count = 1;
    require(!first->sessionAction(caller, {0, 4}).error);
    require(!second->sessionAction(caller, {0, 6}).error);
    require(!storage.state->pending.count && storage.state->applied.count == 1);
    require(!second->sessionAction(caller, {0, 4}).error && !storage.state->applied.count);
    caller.ports.kernel.auditVersion = 2;
    require(second->sessionAction(caller, {0, 8}).value == EPERM_);
    caller.ports.kernel.auditVersion = 1;
    caller.ports.selfPid = 49;
    require(second->sessionAction(caller, {0, 8}).value == EPERM_);
    for (bool entitled : {false, true}) {
        WindowsMemory memory(image);
        Process process(memory);
        Mounts paths;
        paths.systemParent = 1;
        paths.systemPid = 42;
        paths.signing.flags = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        paths.signing.necpPolicies = entitled;
        process.load(image, bytes, {}, paths);
        auto open = process.syscall(B_necp_session_open, {});
        if (!entitled) {
            require(open.error && open.value == EPERM_);
            continue;
        }
        require(!open.error && process.syscall(B_necp_session_open, {1}).error);
        auto fd = open.value;
        auto dup = process.syscall(B_dup, {fd});
        require(!dup.error && dup.value != fd);
        auto allocation = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
        require(!allocation.error);
        auto address = allocation.value;
        uint32_t priority = 1;
        memory.write(address, &priority, sizeof priority);
        require(process.syscall(B_necp_session_action, {fd, 7, address, 3}).error);
        require(process.syscall(B_necp_session_action, {fd, 7, 0, 4}).error);
        require(!process.syscall(B_necp_session_action, {fd, 7, address, 4}).error);
        priority = 0;
        memory.write(address, &priority, sizeof priority);
        require(process.syscall(B_necp_session_action, {fd, 7, address, 4}).error);
        require(!process.syscall(B_necp_session_action, {fd, 8}).error);
        require(process.syscall(B_fileport_makeport, {fd, 0}).value == EFAULT_);
        require(!process.syscall(B_fileport_makeport, {fd, address}).error);
        uint32_t port;
        memory.read(address, &port, sizeof port);
        require(port && process.syscall(B_fileport_makefd, {0}).error);
        require(!process.syscall(B_close, {fd}).error);
        require(process.syscall(B_necp_session_action, {fd, 8}).value == EBADF_);
        require(!process.syscall(B_necp_session_action, {dup.value, 8}).error);
        constexpr uint8_t rule[]{2,4,0,0,0,1,0,0,0, 3,2,0,0,0,0,0, 4,1,0,0,0,1};
        auto id = address + 128, output = address + 256;
        memory.write(address, rule, sizeof rule);
        auto addRule = [&](uint64_t length, uint64_t dest) {
            return process.syscall(B_necp_session_action, {dup.value, 1, address, length, dest, 4});
        };
        require(addRule(sizeof rule - 1, id).value == EINVAL_);
        require(addRule(sizeof rule, 0).value == EFAULT_);
        require(!addRule(sizeof rule, id).error && !addRule(sizeof rule, id + 4).error);
        uint32_t ids[2];
        memory.read(id, ids, 8);
        require(ids[0] && ids[0] != ids[1]);
        require(!process.syscall(B_necp_session_action, {dup.value, 4}).error);
        require(!process.syscall(B_necp_session_action, {dup.value, 3, id, 4}).error);
        require(process.syscall(B_socket, {2, 1, 0}).error);
        require(process.syscall(B_necp_open, {}).error);
        require(!process.syscall(B_close, {dup.value}).error);
        auto reopened = process.syscall(B_fileport_makefd, {port});
        require(!reopened.error);
        require(!process.syscall(-M__kernelrpc_mach_port_deallocate_trap, {idroid::ipc::kTaskName, port}).value);
        require(process.syscall(B_fileport_makefd, {port}).error);
        require(!process.syscall(B_necp_session_action, {reopened.value, 8}).error);
        auto reopenedFd = reopened.value;
        require(process.syscall(B_necp_session_action, {reopenedFd, 5, 0, 0, output, 8}).value == ERANGE_);
        require(!process.syscall(B_necp_session_action, {reopenedFd, 5, 0, 0, output, 9}).error);
        uint8_t result[sizeof rule];
        memory.read(output, result, 9);
        require(result[0] == 5 && result[1] == 4 && !std::memcmp(result + 5, ids + 1, 4));
        require(process.syscall(B_necp_session_action, {reopenedFd, 2, id, 4, output, sizeof rule}).value == ENOENT_);
        require(!process.syscall(B_necp_session_action, {reopenedFd, 2, id + 4, 4, output, sizeof rule}).error);
        memory.read(output, result, sizeof result);
        require(!std::memcmp(result, rule, sizeof rule));
        require(!process.syscall(B_necp_session_action, {reopenedFd, 6}).error);
        require(!process.syscall(B_necp_session_action, {reopenedFd, 4}).error);
        require(!process.syscall(B_necp_session_action, {reopenedFd, 5}).error);
        require(!process.syscall(B_close, {reopened.value}).error);
        require(!process.syscall(B_munmap, {address, kPage}).error);
    }
}

static void checkLargeReservation(const wchar_t* cacheFile, Bytes program) {
    using namespace idroid::darwin;
    using namespace idroid::gen;
    auto image = parse(program);
    image.viaDyld = true; // Use the system image's 1 GiB address budget.
    image.cache = std::make_shared<SharedCache>(cacheFile);
    struct Probe : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        uint64_t mapped = 0, unmapped = 0;
        void map(uint64_t base, uint64_t length, unsigned prot, Bytes data) override {
            require(length <= maxMapped);
            mapped += length;
            WindowsMemory::map(base, length, prot, data);
        }
        void unmap(uint64_t base, uint64_t length) override {
            unmapped += length;
            WindowsMemory::unmap(base, length);
        }
    } memory(image);
    Process process(memory);
    process.load(image, program, {});
    memory.mapped = memory.unmapped = 0;
    constexpr uint64_t arena = 384ull << 20, remaining = (1ull << 30) - arena;
    constexpr unsigned flags = MAP_PRIVATE_ | MAP_ANON_;
    auto expectError = [](Result r, uint64_t error) { require(r.error && r.value == error); };
    expectError(process.syscall(B_mmap, {0, maxMapped + kPage, 1, flags, UINT64_MAX}), EINVAL_);
    auto sparse = process.syscall(B_mmap, {0, maxMapped + kPage, 3, flags, UINT64_MAX});
    require(!sparse.error && !memory.mapped);
    require(!process.syscall(B_munmap, {sparse.value, maxMapped + kPage}).error && !memory.unmapped);
    expectError(process.syscall(B_mmap, {0, kNestingStart - kHeapRangeHi + kPage, 3, flags, UINT64_MAX}), EINVAL_);
    expectError(process.syscall(B_mmap, {0, arena, 0, MAP_SHARED_ | MAP_ANON_, UINT64_MAX}), EINVAL_);
    expectError(process.syscall(B_mmap, {0, arena, 0, flags, UINT64_MAX, kPage}), EINVAL_);
    auto reserve = [&](uint64_t size) { return process.syscall(B_mmap, {0, size, 0, flags, UINT64_MAX}); };
    expectError(reserve((1ull << 30) + kPage), EINVAL_);
    const auto allocation = reserve(arena);
    require(!allocation.error && !memory.mapped);
    const auto base = allocation.value, mid = base + arena / 2, last = base + arena - kPage;
    // The image and its stack already occupy part of the address budget.
    expectError(reserve(remaining), ENOMEM_);
    require(process.pageProtection(mid) == 0 && !process.pageIn(mid, 1));
    expectError(process.syscall(B_mprotect, {mid + 1, kPage, 3}), EINVAL_);
    expectError(process.syscall(B_mprotect, {mid, kPage, 5}), EACCES_);
    require(!process.syscall(B_munmap, {last, kPage}).error && !memory.unmapped);
    expectError(process.syscall(B_mprotect, {last - kPage, 2 * kPage, 3}), ENOMEM_);
    require(!memory.mapped && process.pageProtection(last - kPage) == 0);

    require(!process.syscall(B_mprotect, {mid, kPage, 3}).error && memory.mapped == kPage);
    const uint32_t marker = 0x1234abcd;
    memory.write(mid, &marker, sizeof marker);
    // Only the two uncommitted neighbours should be mapped in this mixed run.
    require(!process.syscall(B_mprotect, {mid - kPage, 3 * kPage, 1}).error);
    for (auto p : {mid - kPage, mid, mid + kPage}) require(process.pageProtection(p) == 1);
    require(!process.syscall(B_mprotect, {mid, kPage, 0}).error);
    require(!process.syscall(B_mprotect, {mid, kPage, 3}).error && memory.mapped == 3 * kPage);
    uint32_t value = 0;
    memory.read(mid, &value, sizeof value);
    require(value == marker);
    memory.read(mid + kPage, &value, sizeof value);
    require(value == 0);
    expectError(process.syscall(B_munmap, {base, arena}), ENOMEM_);
    require(!memory.unmapped && process.pageProtection(mid) == 3);
    require(!process.syscall(B_munmap, {mid, kPage}).error && memory.unmapped == kPage);
    require(!process.syscall(B_munmap, {base, mid - base}).error);
    require(!process.syscall(B_munmap, {mid + kPage, last - mid - kPage}).error);
    require(memory.unmapped == 3 * kPage);
    const auto retry = reserve(remaining);
    require(!retry.error && !process.syscall(B_munmap, {retry.value, remaining}).error);
    require(memory.mapped == 3 * kPage && memory.unmapped == 3 * kPage);
}

static void checkImmutableRanges() {
    using namespace ioswine::dsc;
    constexpr uint64_t base = 0x180000000ull;
    std::vector<uint8_t> bytes(5 * kPage);
    auto put = [&](size_t offset, auto value) { std::memcpy(bytes.data() + offset, &value, sizeof value); };
    std::memcpy(bytes.data(), "dyld_v1   arm64", 16);
    put(mappingOffset, 0x200u);
    put(regionStart, base);
    put(regionSize, uint64_t(bytes.size()));
    put(mapSlideOffset, 0x400u);
    put(mapSlideCount, 5u);
    put(imagesOffset, 0x600u);
    put(imagesCount, 1u);
    put(0x600, ImageInfo{base, 0, 0, 0x700, 0});
    std::memcpy(bytes.data() + 0x700, "/fixture", 9);
    for (unsigned i = 0; i < 5; ++i) {
        unsigned prot = i == 0 ? 5 : i == 2 ? 3 : 1;
        MapSlide m{base + i * kPage, kPage, i * kPage, 0, 0, 0, i == 3 ? 3u : prot, prot};
        if (i == 4) {
            m.slideOffset = 0x800;
            m.slideSize = sizeof(Slide5) + 2;
            put(0x800, Slide5{5, kPage, 1, 0, base});
            put(0x800 + sizeof(Slide5), uint16_t(0xffff));
        }
        put(0x400 + i * sizeof(m), m);
    }
    wchar_t file[MAX_PATH]{};
    require(GetTempFileNameW(L"build", L"dsc", 0, file) != 0);
    {
        std::ofstream output(std::filesystem::path(file), std::ios::binary);
        require(bool(output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
    }
    {
        SharedCache cache(file);
        auto code = cache.immutableRange(base), data = cache.immutableRange(base + kPage);
        require(code && code->protection == 5 && code->length == kPage);
        require(data && data->protection == 1 && data->offset == kPage);
        require(!cache.immutableRange(base + 1));
        for (unsigned i = 2; i <= 5; ++i) require(!cache.immutableRange(base + i * kPage));
    }
    {
        // The middle page is resident. Its neighbours only have dyld rights
        // until a fault, even when one protection change spans all three.
        std::ifstream input("build/hello", std::ios::binary);
        std::vector<uint8_t> program(std::istreambuf_iterator<char>{input}, {});
        auto image = parse(program);
        image.cache = std::make_shared<SharedCache>(file);
        WindowsMemory memory(image);
        Process process(memory);
        process.load(image, program, {});
        const auto middle = base + 2 * kPage;
        require(process.pageIn(middle, 1));
        auto protect = [&](unsigned prot) {
            auto r = process.syscall(-idroid::gen::M__kernelrpc_mach_vm_protect_trap,
                                     {idroid::ipc::kTaskName, middle - kPage, 3 * kPage, 0, prot});
            require(!r.error && r.value == 0);
        };
        protect(0);
        require(process.pageProtection(middle) == 0);
        for (auto p : {middle - kPage, middle + kPage})
            require(!process.pageProtection(p) && !process.pageIn(p, 1));
        protect(1);
        require(process.pageProtection(middle) == 1);
        for (auto p : {middle - kPage, middle + kPage})
            require(process.pageIn(p, 1) && process.pageProtection(p) == 1);
    }
    // Both headless init and panel init should publish only on first lookup.
    // An early worker with no inherited index must still use the private parser.
    std::ifstream input("build/hello", std::ios::binary);
    std::vector<uint8_t> program(std::istreambuf_iterator<char>{input}, {});
    checkLargeReservation(file, program);
    auto table = std::make_shared<system_process::Table>();
    auto load = [&](bool init, bool precreated, bool shared) {
        struct ChildMemory : WindowsMemory {
            using WindowsMemory::WindowsMemory;
            bool supportsChildWait() const override { return true; }
        };
        auto image = parse(program);
        image.cache = std::make_shared<SharedCache>(file);
        Mounts paths;
        paths.cache = fs::absolute(file);
        paths.sysroot = paths.cache.parent_path();
        paths.init = init;
        if (precreated) paths.systemChildren = table;
        if (!init) {
            paths.systemParent = 1;
            paths.systemPid = 42;
        }
        ChildMemory memory(image);
        Process process(memory);
        process.load(image, program, {}, paths);
        if (init && precreated) require(table->firmware && !table->firmware->handle());
        require(image.cache->addressOf("/fixture") == base);
        require(image.cache->usingSharedNames() == shared);
    };
    load(true, false, true);
    load(false, true, false);
    load(true, true, true);
    require(table->firmware->handle() != nullptr);
    load(false, true, true);
    require(DeleteFileW(file));
}

static void checkAdvice(const Image& image, Bytes bytes, bool measure) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    WindowsMemory memory(image);
    Process process(memory);
    process.load(image, bytes, {});
    const uint64_t count = measure ? 4096 : 16;
    auto allocation = process.syscall(B_mmap, {0, count * kPage, 3, 0x1002, UINT64_MAX});
    require(!allocation.error);
    auto base = allocation.value, middle = base + 5 * kPage;
    auto advise = [&](uint64_t address, uint64_t length, unsigned behavior, unsigned error = 0) {
        auto result = process.syscall(B_madvise, {address, length, behavior});
        require(result.error == bool(error) && result.value == error);
    };
    auto checkByte = [&](uint8_t expected) {
        uint8_t byte = 0;
        memory.read(middle - 1, &byte, 1);
        require(byte == expected);
    };
    const uint8_t marker = 0xa5;
    memory.write(middle - 1, &marker, 1);
    require(!process.syscall(B_mprotect, {middle, kPage, 0}).error);
    for (unsigned behavior : {0, 1, 2, 3, 4, 5, 7, 8})
        advise(middle - 1, 2, behavior);
    advise(middle - 1, 2, 6, EINVAL_);
    advise(middle - 1, 2, 11, EPERM_);
    checkByte(marker);
    advise(UINT64_MAX, 0, 7);
    advise(UINT64_MAX, 2, 7, EINVAL_);
    require(!process.syscall(B_munmap, {middle, kPage}).error);
    advise(middle - 1, 1, 7);
    advise(middle - 1, 2, 7, EINVAL_);
    advise(middle, kPage, 7, EINVAL_);
    advise(base, count * kPage, 7, EINVAL_);
    advise(middle + kPage, kPage, 7);
    advise(middle - 1, 2, 11, EINVAL_);
    checkByte(marker);
    auto fixed = process.syscall(B_mmap, {middle, kPage, 3, 0x1002 | MAP_FIXED_, UINT64_MAX});
    require(!fixed.error && fixed.value == middle);
    advise(base, count * kPage, 7);
    checkByte(marker);
    advise(middle - 1, 2, 11);
    checkByte(0);
    if (measure) {
        auto cycles = [] {
            ULONG64 value = 0;
            require(QueryThreadCycleTime(GetCurrentThread(), &value));
            return value;
        };
        auto run = [&](unsigned pages, unsigned calls) {
            auto call = [&](unsigned i) {
                const auto index = (i * 2654435761u) % (count - pages + 1);
                advise(base + index * kPage, pages * kPage, 7);
            };
            for (unsigned i = 0; i < 64; ++i) call(i);
            auto begin = cycles();
            for (unsigned i = 0; i < calls; ++i) call(i);
            auto elapsed = cycles() - begin;
            std::printf("%u,%u,%llu\n", pages, calls, elapsed);
        };
        run(1, 100000);
        run(9, 20000);
        run(2204, 200);
    }
    require(!process.syscall(B_munmap, {base, count * kPage}).error);
    advise(base, kPage, 7, EINVAL_);
}

static void checkShortCopies(const Image& image, Bytes bytes, bool measure) {
    using namespace idroid::darwin;
    using namespace idroid::gen;
    WindowsMemory memory(image);
    Process process(memory);
    process.load(image, bytes, {});
    const uint64_t pages = measure ? 4096 : 16;
    auto mapping = process.syscall(B_mmap, {0, pages * kPage, 3, 0x1002, UINT64_MAX});
    require(!mapping.error);
    auto base = mapping.value, next = base + kPage;
    auto fault = [](Result result) { require(result.error && result.value == EFAULT_); };
    auto clock = [&](uint64_t addr) { return process.syscall(B_gettimeofday, {addr, 0, 0}); };
    require(!clock(base).error);
    require(!clock(next - 16).error);
    require(!clock(next - 8).error);
    require(!process.syscall(B_gettimeofday, {}).error);
    uint64_t ticks = 0;
    memory.write(base, &ticks, sizeof ticks);
    require(!process.syscall(B_gettimeofday, {0, 0, base}).error);
    memory.read(base, &ticks, sizeof ticks);
    require(ticks != 0);
    uint64_t seconds = 0;
    memory.write(base, &seconds, sizeof seconds);
    fault(process.syscall(B_gettimeofday, {base, 0, UINT64_MAX}));
    memory.read(base, &seconds, sizeof seconds);
    require(seconds != 0);
    require(!process.syscall(B_mprotect, {next, kPage, 1}).error);
    fault(clock(next - 8));
    fault(clock(next));
    require(!clock(next - 16).error);
    require(!process.syscall(B_sigprocmask, {3, next, base}).error);
    require(!process.syscall(B_mprotect, {next, kPage, 0}).error);
    fault(process.syscall(B_sigprocmask, {3, next, base}));
    require(!process.syscall(B_munmap, {next, kPage}).error);
    fault(clock(next - 8));
    fault(clock(next));
    auto fixed = process.syscall(B_mmap, {next, kPage, 1, 0x1002 | MAP_FIXED_, UINT64_MAX});
    require(!fixed.error && fixed.value == next);
    fault(clock(next));
    require(!process.syscall(B_mprotect, {next, kPage, 3}).error);
    require(!clock(next).error);
    // A failed two-page write must not modify even the writable half.
    require(!clock(next - 8).error);
    uint64_t sentinel = UINT64_MAX;
    memory.write(next - 8, &sentinel, sizeof sentinel);
    require(!process.syscall(B_mprotect, {next, kPage, 1}).error);
    fault(clock(next - 8));
    memory.read(next - 8, &sentinel, sizeof sentinel);
    require(sentinel == UINT64_MAX);
    require(!process.syscall(B_mprotect, {next, kPage, 3}).error);
    require(!clock(next - 8).error);
    // Preserve the folded slot index while changing both page digits.
    auto page = base / kPage;
    auto other = page + 8192;
    auto alias = (other ^ (((page ^ other) >> 12) & 4095)) * kPage;
    fixed = process.syscall(B_mmap, {alias, kPage, 1, 0x1002 | MAP_FIXED_, UINT64_MAX});
    require(!fixed.error && fixed.value == alias);
    require(!clock(base).error);
    fault(clock(alias));
    require(!clock(base).error);
    require(process.pageProtection(alias) == 1 && process.pageProtection(base) == 3);
    require(!process.syscall(B_mprotect, {alias, kPage, 3}).error);
    require(process.pageProtection(alias) == 3 && !clock(alias).error);
    if (measure) {
        ULONG64 start, end;
        require(QueryThreadCycleTime(GetCurrentThread(), &start));
        for (unsigned i = 0; i < 100000; ++i)
            require(process.pageProtection(i & 1 ? base : alias, true) == 3);
        require(QueryThreadCycleTime(GetCurrentThread(), &end));
        std::printf("conflicting_refills,100000,%llu\n", end - start);
    }
    require(!process.syscall(B_munmap, {alias, kPage}).error);
    require(!process.pageProtection(alias) && process.pageProtection(base) == 3);
    fault(clock(alias));
    if (measure) {
        auto cycles = [] {
            ULONG64 value = 0;
            require(QueryThreadCycleTime(GetCurrentThread(), &value));
            return value;
        };
        auto run = [&](const char* name, auto call) {
            constexpr unsigned calls = 100000;
            for (unsigned i = 0; i < 256; ++i) require(!call(i).error);
            auto start = cycles();
            for (unsigned i = 0; i < calls; ++i) require(!call(i).error);
            auto elapsed = cycles() - start;
            std::printf("%s,%u,%llu\n", name, calls, elapsed);
        };
        run("time", [&](unsigned i) { return clock(base + (i % 32) * 16); });
        run("time_ticks", [&](unsigned i) {
            auto out = base + (i % 8) * kPage;
            return process.syscall(B_gettimeofday, {out, 0, out + 32});
        });
        run("rlimit", [&](unsigned i) {
            return process.syscall(B_getrlimit, {8, base + (i % 8) * kPage});
        });
        uint32_t set = 1;
        memory.write(base, &set, sizeof set);
        run("sigmask", [&](unsigned) { return process.syscall(B_sigprocmask, {3, base, next}); });
        uint32_t old = 0;
        memory.read(next, &old, sizeof old);
        require(old == set);
        run("cross_page", [&](unsigned) { return clock(next - 8); });
    }
    require(!process.syscall(B_munmap, {base, pages * kPage}).error);
}

static void checkProtectionRanges(const Image& image, Bytes bytes, bool measure) {
    using namespace idroid::gen;
    using namespace idroid::darwin;
    WindowsMemory memory(image);
    Process process(memory);
    process.load(image, bytes, {});
    auto allocation = process.syscall(B_mmap, {0, 256 * kPage, 3, 0x1002, UINT64_MAX});
    require(!allocation.error);
    const auto base = allocation.value;
    auto protect = [&](uint64_t addr, uint64_t size, unsigned prot, bool maximum = false) {
        auto result = process.syscall(-M__kernelrpc_mach_vm_protect_trap,
                                      {idroid::ipc::kTaskName, addr, size, maximum, prot});
        require(!result.error);
        return result.value;
    };
    // An unaligned request covers all nine pages, but leaves the next one alone.
    require(!protect(base + 1, 0x200f0, 1));
    for (unsigned i = 0; i < 10; ++i)
        require(process.pageProtection(base + i * kPage) == (i == 9 ? 3u : 1u));
    require(!protect(base, 9 * kPage, 3));
    if (measure) {
        auto cycles = [] {
            ULONG64 value;
            require(QueryThreadCycleTime(GetCurrentThread(), &value));
            return value;
        };
        for (unsigned pages : {1u, 9u, 225u}) {
            auto size = pages == 9 ? 0x200f0 : pages * kPage;
            for (bool change : {false, true}) {
                unsigned calls = (change ? 4000 : 100000) / pages;
                if (calls % 2) ++calls;
                auto run = [&](unsigned i) { require(!protect(base, size, change && !(i & 1) ? 1 : 3)); };
                for (unsigned i = 0; i < 16; ++i) run(i);
                auto start = cycles();
                for (unsigned i = 0; i < calls; ++i) run(i);
                auto elapsed = cycles() - start;
                std::printf("mach,%u,%d,%u,%llu\n", pages, int(change), calls, elapsed);
                auto bsd = [&](unsigned i) {
                    require(!process.syscall(B_mprotect, {base, size, change && !(i & 1) ? 1u : 3u}).error);
                };
                for (unsigned i = 0; i < 16; ++i) bsd(i);
                start = cycles();
                for (unsigned i = 0; i < calls; ++i) bsd(i);
                elapsed = cycles() - start;
                std::printf("bsd,%u,%d,%u,%llu\n", pages, int(change), calls, elapsed);
            }
        }
    }
    auto last = base + 8 * kPage;
    require(!protect(last, kPage, 1, true));
    require(!protect(base, 8 * kPage, 1));
    require(protect(base, 9 * kPage, 3) == 2); // KERN_PROTECTION_FAILURE
    auto denied = process.syscall(B_mprotect, {base, 9 * kPage, 3});
    require(denied.error && denied.value == EACCES_);
    // A later hole takes precedence over the earlier maximum-rights failure.
    require(!process.syscall(B_munmap, {last + 2 * kPage, kPage}).error);
    denied = process.syscall(B_mprotect, {base, 11 * kPage, 3});
    require(denied.error && denied.value == ENOMEM_);
    require(process.pageProtection(base) == 1 && process.pageProtection(last) == 1);
    require(!process.syscall(B_munmap, {last, kPage}).error);
    require(protect(base, 10 * kPage, 3) == 1); // KERN_INVALID_ADDRESS
    require(process.pageProtection(base) == 1 && !process.pageProtection(last));
    require(process.pageProtection(last + kPage) == 3);
    require(!process.syscall(B_munmap, {base, 8 * kPage}).error);
    require(!process.syscall(B_munmap, {last + kPage, kPage}).error);
    require(!process.syscall(B_munmap, {last + 3 * kPage, 245 * kPage}).error);
}

static void checkFileExtensions(const Image& image, Bytes bytes) {
    namespace fs = std::filesystem;
    using namespace idroid::gen;
    using namespace idroid::darwin;
    struct App : WindowsMemory {
        Process process;
        uint64_t page;
        bool supportsChildWait() const override { return true; }
        App(const Image& image, Bytes bytes, const Mounts& paths) : WindowsMemory(image), process(*this) {
            process.load(image, bytes, {}, paths);
            auto buf = process.syscall(B_mmap, {0, kPage, 3, 0x1002, UINT64_MAX});
            require(!buf.error);
            page = buf.value;
            write(page, "Sandbox", 8);
        }
        Result call(uint64_t op, std::initializer_list<uint64_t> args) {
            write(page + 64, args.begin(), args.size() * sizeof(uint64_t));
            return process.syscall(B___mac_syscall, {page, op, page + 64});
        }
        std::string issue(const std::string& path, bool writable, uint64_t error = 0,
                          uint32_t pid = 0, uint32_t version = 0, const char* cls = nullptr) {
            auto name = cls ? cls : writable ? "com.apple.app-sandbox.read-write" : "com.apple.app-sandbox.read";
            write(page + 128, name, std::strlen(name) + 1);
            write(page + 256, path.c_str(), path.size() + 1);
            auto r = call(5, {page + 128, 0, page + 256, pid ? 0x30000u : 0u, page + 2048, pid, version});
            require(r.error == bool(error) && r.value == error);
            if (error) return {};
            std::array<char, 2048> text{};
            read(page + 2048, text.data(), text.size());
            require(text[0] && std::ranges::find(text, '\0') != text.end());
            return text.data();
        }
        uint64_t consume(const std::string& token, uint64_t error = 0) {
            write(page + 2048, token.c_str(), token.size() + 1);
            auto r = call(6, {page + 2048, token.size() + 1, page + 128});
            require(r.error == bool(error) && r.value == error);
            uint64_t handle{};
            if (!error) read(page + 128, &handle, sizeof handle);
            require(bool(handle) != bool(error));
            return handle;
        }
        void expectContainer(std::string_view container) {
            uint64_t expected[2]{2, 2};
            write(page + 128, expected, sizeof expected);
            require(!call(0x43, {page + 128, page + 136}).error);
            read(page + 128, expected, sizeof expected);
            require(expected[0] == !container.empty() && !expected[1]);
            if (!container.empty()) {
                require(!call(4, {process.syscall(B_getpid, {}).value, 0, page + 256, 512}).error);
                char path[512]{};
                read(page + 256, path, sizeof path);
                require(path == container);
            }
        }
        void check(const char* operation, const std::string& path, bool denied, uint64_t error = 0) {
            write(page + 256, path.c_str(), path.size() + 1);
            write(page + 1408, operation, std::strlen(operation) + 1);
            auto r = call(2, {page + 128, 0, page + 1408, 0x10001, page + 256});
            require(r.error == bool(error) && r.value == error);
            if (error) return;
            uint64_t result = 2;
            read(page + 128, &result, sizeof result);
            require(result == denied);
        }
        void probe(const std::string& path, uint32_t flags, uint64_t error = 0) {
            write(page + 256, path.c_str(), path.size() + 1);
            auto fd = process.syscall(B_open, {page + 256, flags, 0600});
            require(fd.error == bool(error));
            if (fd.error) require(fd.value == error);
            else require(!process.syscall(B_close, {fd.value}).error);
        }
    };
    const auto root = fs::absolute("build") / ("file-extension-" + std::to_string(GetCurrentProcessId()) +
                                              "-" + std::to_string(GetTickCount64()));
    require(fs::create_directory(root));
    Mounts paths;
    paths.sysroot = root;
    paths.systemData = root / "var";
    paths.systemChildren = std::make_shared<system_process::Table>();
    paths.systemParent = 1;
    paths.systemPid = 80;
    paths.systemAuditVersion = 96;
    paths.credentials = {501, 501, 1, {501}};
    const auto first = std::string(mobile::mobileContainers) + "00000000-0000-0000-0000-000000000001";
    const auto second = std::string(mobile::mobileContainers) + "00000000-0000-0000-0000-000000000002";
    for (auto& path : {first, second})
        require(fs::create_directories(root / path.substr(sizeof("/private/") - 1)));
    const auto file = first + "/test;data", sibling = file + "-other";
    paths.sandboxContainer = first;
    std::string ro, rw, targeted;
    // Native guest mappings use fixed addresses. Preserve the session Table
    // while each independently loaded Process owns the address space in turn.
    {
        App issuer(image, bytes, paths);
        issuer.probe(file, O_RDWR_ | O_CREAT_ | O_EXCL_);
        issuer.probe(sibling, O_RDWR_ | O_CREAT_ | O_EXCL_);
        issuer.issue("/", true, EACCES_);
        issuer.issue("/var/mobile/Containers/Data/Application", false, EACCES_);
        issuer.issue("/var/mobile/containers/data/application", false, EACCES_);
        issuer.issue(first, true, EPERM_, 0, 0, "com.apple.sandbox.container");
        require(issuer.call(0x42, {0, 0, issuer.page + 256}).value == EPERM_);
        issuer.issue(second, false, EACCES_);
        issuer.issue(first + "/missing", false, ENOENT_);
        issuer.issue(file, false, ESRCH_, 80, 97);
        ro = issuer.issue(file, false);
        rw = issuer.issue(file, true);
        targeted = issuer.issue(file, false, 0, 80, 96);
        auto handle = issuer.consume(targeted);
        require(!issuer.call(7, {handle, 0, 0}).error);
    }
    paths.systemAuditVersion++;
    {
        App replacement(image, bytes, paths);
        replacement.consume(targeted, EINVAL_);
    }
    paths.systemPid++;
    paths.sandboxContainer = second;
    {
        App peer(image, bytes, paths);
        peer.expectContainer(second);
        peer.check("file-test-existence", "/Applications", true, EPERM_);
        peer.check("file-test-existence", "/missing/../Applications/Example.app", true, EPERM_);
        peer.check("file-test-existence", "/Applications-other", false);
        peer.check("file-read-metadata", file, true);
        peer.check("file-read-data", second + "/Documents", false);
        peer.probe(file, O_RDONLY_, EACCES_);
        peer.issue(file, true, EACCES_);
        peer.consume(targeted, EINVAL_);
        peer.consume("not an extension", EINVAL_);
        peer.consume(std::string(2048, 'x'), EINVAL_);
        peer.consume(ro + "-other", EINVAL_);
        auto forged = ro;
        forged.insert(forged.find(".read;") + 5, "-write");
        peer.consume(forged, EINVAL_);
        auto read = peer.consume(ro);
        peer.check("file-read-data", file, false);
        peer.check("file-write-create", file, true);
        peer.probe(file.substr(8), O_RDONLY_); // /var alias
        peer.probe(sibling, O_RDONLY_, EACCES_);
        peer.probe(file, O_RDWR_, EACCES_);
        peer.issue(file, true, EACCES_);
        auto write = peer.consume(rw);
        peer.check("file-write-data", file, false);
        peer.probe(file, O_RDWR_);
        require(!peer.call(7, {write, 0, 0}).error);
        require(peer.call(7, {write, 0, 0}).value == EINVAL_);
        peer.probe(file, O_RDWR_, EACCES_);
        peer.probe(file, O_RDONLY_);
        // The release ABI only reads one word, even at a page boundary.
        peer.write(peer.page + kPage - 8, &read, 8);
        require(!peer.process.syscall(B___mac_syscall, {peer.page, 7, peer.page + kPage - 8}).error);
        peer.probe(file, O_RDONLY_, EACCES_);
        // iDroid file tokens are reusable. Each redemption owns a distinct slot.
        uint64_t last = 0;
        for (int i = 0; i < 256; ++i) {
            auto next = peer.consume(ro);
            require(next > last);
            last = next;
        }
        peer.consume(ro, ENOSPC_);
        require(!peer.call(7, {last, 0, 0}).error && peer.consume(ro) > last);
    }
    paths.systemChildren = std::make_shared<system_process::Table>();
    {
        App otherSession(image, bytes, paths);
        otherSession.consume(rw, EINVAL_);
        otherSession.probe(file, O_RDONLY_, EACCES_);
    }
    {
        Files files;
        files.mount(paths);
        files.addSandboxException("/var/mobile/Containers/Data/Application/", false);
        require(!files.sandboxCheck(file, false, false).value && files.sandboxCheck(file, true, false).value);
        files.addSandboxException("/", true);
        require(!files.sandboxCheck(file, true, false).value);
        require(files.sandboxCheck("/var/keybags", false, false).value);
        require(files.sandboxCheck("/var/Keychains/test", false, false).value);
        files.mount(paths);
        require(files.sandboxCheck(file, false, false).value);
    }
    paths.sandboxContainer.clear();
    std::string own, extra;
    {
        auto manager = paths;
        manager.executableName = "/usr/libexec/containermanagerd";
        manager.signing.flags = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        App issuer(image, bytes, manager);
        issuer.expectContainer({});
        own = issuer.issue("/.nofollow" + first, true, 0, 81, 97, "com.apple.sandbox.container");
        extra = issuer.issue(second, true, 0, 81, 97, "com.apple.sandbox.container");
        issuer.write(issuer.page + 256, first.c_str(), first.size() + 1);
        require(issuer.call(0x42, {81, 98, issuer.page + 256}).value == ESRCH_);
        require(!issuer.call(0x42, {81, 97, issuer.page + 256}).error);
        issuer.expectContainer(first);
    }
    {
        App client(image, bytes, paths);
        client.expectContainer({});
        auto handle = client.consume(own);
        client.expectContainer(first);
        require(!client.call(7, {handle}).error);
        client.expectContainer(first);
        client.probe(second, O_RDONLY_ | O_DIRECTORY_, EACCES_);
        auto extension = client.consume(extra);
        client.probe(second, O_RDONLY_ | O_DIRECTORY_);
        client.expectContainer(first);
        require(!client.call(7, {extension}).error);
        client.probe(second, O_RDONLY_ | O_DIRECTORY_, EACCES_);
    }
    fs::remove_all(root);
}

static void checkTccExtensions() {
    using namespace system_process;
    constexpr auto name = "com.apple.tcc.kTCCServiceAddressBook";
    auto a = std::make_unique<TccTransfers>();
    auto b = std::make_unique<TccTransfers>();
    TccTransfers::Token token{}, other{};
    TccExtension grant;
    require(!a->take(token, grant));
    require(TccTransfers::generate(token) && TccTransfers::generate(other) && token != other);
    require(!a->issue(token, "com.apple.app-sandbox.read-write", 0, "/"));
    require(!a->issue(token, "com.apple.tcc.", 3, ""));
    require(!a->issue(token, "com.apple.tcc.a;foo", 3, ""));
    require(!a->issue(token, name, 0, "/private/var"));
    require(!a->issue(token, name, 3, "/"));
    require(!a->issue(token, name, 2, ""));
    require(a->issue(token, name, 0, "/"));
    require(!b->take(token, grant) && !a->take(other, grant));
    require(a->take(token, grant) && !a->take(token, grant));
    require(!grant.type && std::string_view(grant.name.data()) == name);
    TccHandles client, peer;
    auto first = client.accept(grant);
    require(first && !peer.release(first));
    require(client.release(first) && !client.release(first));
    require(a->issue(other, "com.apple.tcc.X", 3, "") && a->take(other, grant));
    require(grant.type == 3 && std::string_view(grant.name.data()) == "com.apple.tcc.X");
    for (int i = 0; i < 256; ++i) require(client.accept(grant) > first);
    require(client.full() && !client.accept(grant));
    require(client.release(first + 1) && client.accept(grant) > first + 256);
}

static void checkWindowHome() {
    namespace fs = std::filesystem;
    using namespace idroid::darwin;
    const auto root = fs::temp_directory_path() / ("iuwp-window-home-" + std::to_string(GetCurrentProcessId()) +
                                                   "-" + std::to_string(GetTickCount64()));
    require(fs::create_directory(root));
    Mounts paths;
    paths.interactive = true;
    paths.home = root / "home";
    require(fs::create_directories(paths.home / "nested"));
    Files files;
    files.mount(paths);
    auto probe = [&] {
        auto fd = files.open("/Data/nested/file", O_RDONLY_, true);
        if (!fd.error) require(!files.close(fd.value).error);
        return fd;
    };
    require(probe().value == ENOENT_);
    require(bool(std::ofstream(paths.home / "nested/file") << "one"));
    require(!probe().error);
    // Only the mount root remains pinned. Directory moves and new leaves
    // inside it must be visible, including a formerly missing name.
    fs::rename(paths.home / "nested", paths.home / "moved");
    require(probe().value == ENOENT_);
    require(fs::create_directory(paths.home / "nested"));
    require(bool(std::ofstream(paths.home / "nested/file") << "two"));
    require(!probe().error);
    std::error_code ec;
    fs::rename(paths.home, root / "other", ec);
    require(bool(ec));
    files.mount(Mounts{});
    fs::rename(paths.home, root / "other");
    fs::remove_all(root);
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--window-home") {
        checkWindowHome();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--reservations") {
        checkImmutableRanges();
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--file-extensions") {
        std::ifstream input("build/hello", std::ios::binary);
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
        checkFileExtensions(parse(bytes), bytes);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--system-override") {
        std::ifstream input("build/hello", std::ios::binary);
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
        checkSystemOverride(parse(bytes), bytes);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--jetsam") {
        std::ifstream input("build/hello", std::ios::binary);
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
        checkAllMemoryLimits(parse(bytes), bytes);
        return 0;
    }
    checkTccExtensions();
    if (argc == 1) checkWindowHome();
    if (argc == 2 && (std::string_view(argv[1]) == "--bench-advice" ||
                      std::string_view(argv[1]) == "--bench-protect" ||
                      std::string_view(argv[1]) == "--bench-copies")) {
        std::ifstream input("build/hello", std::ios::binary);
        std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
        if (std::string_view(argv[1]) == "--bench-copies") checkShortCopies(parse(bytes), bytes, true);
        else if (std::string_view(argv[1]) == "--bench-protect") checkProtectionRanges(parse(bytes), bytes, true);
        else checkAdvice(parse(bytes), bytes, true);
        return 0;
    }
    if (argc == 5 && std::string_view(argv[1]) == "--verify-persist") {
        namespace fs = std::filesystem;
        using namespace idroid::darwin;
        Mounts p;
        p.init = true;
        p.sysroot = fs::path(argv[2]);
        p.systemData = fs::path(argv[3]);
        auto pool = std::make_shared<BootMemory>();
        Files fsRoot, fsUser;
        fsRoot.mount(p);
        fsUser.mount(p);
        fsRoot.setDataIdentity(pool, {});
        Mounts::Credentials user{501, 501, 1, {501}};
        fsUser.setDataIdentity(pool, user);
        require(InterlockedCompareExchange(&pool->timezoneLinks, 0, 0) == (1 | 4));
        require(fsUser.open("/var/db/persist/zero", O_RDONLY_).value == EACCES_);
        require(fsUser.open("/var/db/persist/dir", O_DIRECTORY_).value == EACCES_);
        auto dirFd = fsRoot.open("/var/db/persist/dir", O_DIRECTORY_);
        require(!dirFd.error);
        BootMemory::FileOwner key{};
        stat64_ info{};
        require(!fsRoot.stat(dirFd.value, info, &key).error);
        fsRoot.close(dirFd.value);
        {
            BootMemory::Lock lock(*pool);
            auto* owner = pool->findOwner(key);
            require(owner && owner->uid == 64 && owner->gid == 64 && owner->modeSet && owner->privateMode == 0750);
            require(owner->backup[1].present && owner->backup[1].length == 64);
            auto* id4 = pool->identityFor(*owner, 4, false);
            require(id4 && id4->present && id4->length == 512 && id4->bytes[511] == uint8_t((4u * 31u + 511u) & 0xffu));
        }
        auto poolB = std::make_shared<BootMemory>();
        require(BootMemoryPersistence::load(fs::path(argv[4]), *poolB) == BootMemoryPersistence::Status::ok);
        require(InterlockedCompareExchange(&poolB->timezoneLinks, 0, 0) == 2 && poolB->ownerCount == 1);
        return 0;
    }
    checkImmutableRanges();
    {
        auto thread = GetCurrentThread();
        auto original = GetThreadPriority(thread);
        if (GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS && original == THREAD_PRIORITY_NORMAL) {
            require(system_process::raiseEntryPriority(GetCurrentProcess(), thread));
            require(GetThreadPriority(thread) == THREAD_PRIORITY_ABOVE_NORMAL);
            require(!system_process::raiseEntryPriority(GetCurrentProcess(), thread));
            require(system_process::restoreEntryPriority());
            require(GetThreadPriority(thread) == original);
        }
        {
            using namespace system_process;
            GROUP_AFFINITY initial{};
            require(GetThreadGroupAffinity(thread, &initial));
            auto mask = [&] {
                GROUP_AFFINITY group{};
                require(GetThreadGroupAffinity(thread, &group));
                return group.Mask;
            };
            const bool supported = BootCpuPlacement::available();
            {
                BootCpuPlacement disabled(false, BootRole::ordinary, false, false);
                BootCpuPlacement proxy(true, BootRole::ordinary, true, false);
                BootCpuPlacement provider(true, BootRole::indexProvider, false, false);
                BootCpuPlacement display(true, BootRole::display, false, false);
                require(mask() == initial.Mask);
            }
            {
                BootCpuPlacement active(true, BootRole::ordinary, false, false);
                require(mask() == (supported ? 0xfe : initial.Mask));
                require(!BootCpuPlacement::available());
                BootCpuPlacement restricted(true, BootRole::ordinary, false, false);
                require(mask() == (supported ? 0xfe : initial.Mask));
            }
            require(mask() == initial.Mask);
            require(GetThreadPriority(thread) == original);
            system_process::BootThreadPriority ordinary(system_process::BootRole::ordinary, false);
            require(!ordinary.isRaised());
            require(GetThreadPriority(thread) == original);
        }
        for (auto role : {system_process::BootRole::display, system_process::BootRole::launchd,
                          system_process::BootRole::launchServices, system_process::BootRole::installer,
                          system_process::BootRole::indexProvider, system_process::BootRole::biome,
                          system_process::BootRole::ipcProvider}) {
            require(GetThreadPriority(thread) == original);
            system_process::BootThreadPriority raised(role, false);
            auto expected = original == THREAD_PRIORITY_NORMAL &&
                GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS ?
                THREAD_PRIORITY_ABOVE_NORMAL : original;
            require(GetThreadPriority(thread) == expected);
            require(raised.isRaised() == (expected != original));
        }
        require(GetThreadPriority(thread) == original);
    }
    {
        system_process::ManifestSamples samples;
        const std::string app = "/Applications/A.app/Info.plist";
        require(!samples.first("/Data/A.app/Info.plist"));
        require(!samples.first("/Applications/A\n.app/Info.plist"));
        require(!samples.first("/Applications/" + std::string(1024, 'A') + ".app/Info.plist"));
        require(samples.first(app));
        for (size_t i = 0; i < samples.limit + 1; ++i) require(!samples.first(app));
        for (size_t i = 1; i < samples.limit; ++i) {
            require(!samples.full());
            require(samples.first("/System/Library/ExtensionKit/Extensions/" +
                                  std::to_string(i) + ".appex/Info.plist"));
        }
        require(samples.full() && !samples.first("/Applications/B.app/Info.plist"));
        require(system_process::ManifestSamples{}.first(app));
    }
    {
        using namespace system_process;
        Mounts::Signing signing{};
        signing.flags = codesign::bootStatusPlatform;
        signing.identifier = "com.apple.installd";
        Mounts::Credentials who{33, 33, 1, {33}};
        auto role = [&] { return expandedServiceRole("/usr/libexec/installd", signing, who); };
        require(role() == BootRole::installer);
        Mounts target{};
        target.systemService = true;
        target.systemPid = 22;
        target.systemParent = 1;
        target.executableName = "/usr/libexec/installd";
        target.signing = signing;
        require(indexExecRole(target, who, 65, true) == BootRole::installer);
        require(indexExecRole(target, who, 64, true) == BootRole::ordinary);
        require(indexExecRole(target, who, 65, false) == BootRole::ordinary);
        require(indexExecRole(target, target.credentials, 65, true) == BootRole::ordinary);
        target.systemService = false;
        require(indexExecRole(target, who, 65, true) == BootRole::ordinary);
        target.systemService = true;
        target.signing.serviceProxy = true;
        require(indexExecRole(target, who, 65, true) == BootRole::ordinary);
        who.gid = 501;
        require(role() == BootRole::ordinary);
        who.gid = 33;
        signing.serviceProxy = true;
        require(role() == BootRole::ordinary);
        signing.serviceProxy = false;
        signing.flags = 0;
        require(role() == BootRole::ordinary);
        signing.flags = codesign::bootStatusPlatform;
        signing.identifier = "com.apple.lsd";
        who = Mounts::Credentials{501, 501, 1, {501}};
        require(role() == BootRole::ordinary);
        require(expandedServiceRole("/usr/libexec/lsd", signing, who) == BootRole::launchServices);
        for (bool systemUser : {false, true}) {
            auto provider = signing;
            auto owner = who;
            if (systemUser) owner.uid = owner.gid = 0;
            const auto path = systemUser ? "/usr/libexec/usermanagerd" : "/usr/libexec/MobileGestaltHelper";
            provider.identifier = systemUser ? "com.apple.usermanagerd" : "com.apple.MobileGestaltHelper";
            auto classify = [&] { return expandedServiceRole(path, provider, owner, true); };
            require(classify() == BootRole::ordinary);
            provider.flags |= codesign::bootStatusSigned | codesign::bootStatusValid;
            require(expandedServiceRole(path, provider, owner) == BootRole::ordinary);
            require(classify() == BootRole::indexProvider);
            require(expandedServiceRole(std::string("/tmp") + path, provider, owner, true) == BootRole::ordinary);
            auto other = owner;
            other.uid = other.gid = systemUser ? 501 : 0;
            require(expandedServiceRole(path, provider, other, true) == BootRole::ordinary);
            other.uid = owner.uid;
            require(expandedServiceRole(path, provider, other, true) == BootRole::ordinary);
            provider.serviceProxy = true;
            require(classify() == BootRole::ordinary);
            provider.serviceProxy = false;
            provider.identifier = "com.apple.other";
            require(classify() == BootRole::ordinary);
        }
        {
            auto provider = signing;
            provider.identifier = "com.apple.biomed";
            constexpr auto path = "/System/Library/PrivateFrameworks/BiomeStreams.framework/Support/biomed";
            require(expandedServiceRole(path, provider, who) == BootRole::ordinary);
            provider.flags |= codesign::bootStatusSigned | codesign::bootStatusValid;
            require(expandedServiceRole(path, provider, who) == BootRole::biome);
            require(expandedServiceRole("/usr/libexec/biomed", provider, who) == BootRole::ordinary);
            auto other = who;
            other.gid = 0;
            require(expandedServiceRole(path, provider, other) == BootRole::ordinary);
            provider.serviceProxy = true;
            require(expandedServiceRole(path, provider, who) == BootRole::ordinary);
        }
        {
            auto provider = signing;
            provider.identifier = "com.apple.iconservicesagent";
            constexpr auto path = "/System/Library/CoreServices/iconservicesagent";
            Mounts::Credentials icons{276, 276, 2, {276, 299}};
            require(expandedServiceRole(path, provider, icons) == BootRole::ordinary);
            provider.flags |= codesign::bootStatusSigned | codesign::bootStatusValid;
            require(expandedServiceRole(path, provider, icons) == BootRole::indexProvider);
            require(expandedServiceRole(path, provider, who) == BootRole::ordinary);
            require(expandedServiceRole("/usr/libexec/iconservicesagent", provider, icons) == BootRole::ordinary);
            provider.serviceProxy = true;
            require(expandedServiceRole(path, provider, icons) == BootRole::ordinary);
        }
        for (auto uid : {0u, 272u}) {
            auto provider = signing;
            provider.identifier = uid ? "com.apple.logd" : "com.apple.notifyd";
            auto path = uid ? "/usr/libexec/logd" : "/usr/sbin/notifyd";
            Mounts::Credentials service{uid, uid, 1, {uid}};
            auto classify = [&] { return expandedServiceRole(path, provider, service); };
            require(classify() == BootRole::ordinary);
            provider.flags |= codesign::bootStatusSigned | codesign::bootStatusValid;
            require(classify() == BootRole::ipcProvider);
            require(expandedServiceRole("/tmp/logd", provider, service) == BootRole::ordinary);
            require(expandedServiceRole(path, provider, who) == BootRole::ordinary);
            service.gid = 501;
            require(classify() == BootRole::ordinary);
            service.gid = uid;
            provider.serviceProxy = true;
            require(classify() == BootRole::ordinary);
            provider.serviceProxy = false;
            provider.identifier = "com.apple.logd_helper";
            require(classify() == BootRole::ordinary);
        }
        for (auto name : {"cfprefsd", "containermanagerd", "containermanagerd_system"}) {
            auto provider = signing;
            provider.identifier = std::string("com.apple.") + name;
            auto path = std::string(std::string_view(name) == "cfprefsd" ? "/usr/sbin/" : "/usr/libexec/") + name;
            Mounts::Credentials root{0, 0, 1, {0}};
            require(expandedServiceRole(path, provider, root) == BootRole::ordinary);
            provider.flags |= codesign::bootStatusSigned | codesign::bootStatusValid;
            require(expandedServiceRole(path, provider, root) == BootRole::indexProvider);
            require(expandedServiceRole(path, provider, who) == BootRole::ordinary);
            require(expandedServiceRole(path + ".other", provider, root) == BootRole::ordinary);
            provider.serviceProxy = true;
            require(expandedServiceRole(path, provider, root) == BootRole::ordinary);
        }
        Mounts app{};
        app.signing = signing;
        app.signing.identifier = "com.apple.purplebuddy";
        app.credentials = who;
        app.systemParent = 1;
        app.foregroundApplication = true;
        require(applicationBootRole(app) == BootRole::ordinary);
        app.systemApplication = true;
        require(applicationBootRole(app) == BootRole::display);
        app.foregroundApplication = false;
        require(applicationBootRole(app) == BootRole::ordinary);
        app.foregroundApplication = true;
        app.systemService = true;
        require(applicationBootRole(app) == BootRole::ordinary);
        app.systemService = false;
        app.signing.flags = 0;
        require(applicationBootRole(app) == BootRole::ordinary);
        app.signing.flags = codesign::bootStatusPlatform;
        app.systemParent = 2;
        require(applicationBootRole(app) == BootRole::ordinary);
    }
    {
        using Trim = system_process::IdleWorkingSet;
        Trim worker;
        auto now = Trim::Clock::now();
        require(!worker.idle(now, 100));
        now = worker.nextSample;
        require(!worker.idle(now, 2'000'100));
        require(worker.idle(worker.nextSample, 2'000'101));
        worker.presented = true;
        require(!worker.idle(worker.nextSample, 2'000'101));
        require(worker.idle(worker.nextSample, 2'000'101));
        worker.nextTrim = now + std::chrono::seconds(30);
        require(!worker.idle(worker.nextSample, 2'000'101));
        require(worker.idle(worker.nextTrim, 2'000'102));
        using Role = system_process::BootRole;
        for (auto role : {Role::launchServices, Role::installer, Role::ordinary}) {
            Trim scan;
            scan.role = role;
            require(!scan.idle(now, 100, 0));
            require(scan.idle(scan.nextSample, 101, 1) == (role == Role::ordinary));
            require(scan.idle(scan.nextSample, 102, 7) == (role == Role::ordinary));
            require(scan.idle(scan.nextSample, 103, 7));
        }
        require(!worker.criticalForSample(10));
        worker.role = Role::indexProvider;
        require(!worker.criticalForSample(10));
        require(worker.criticalForSample(11));
        require(!worker.criticalForSample(11));
        worker.role = Role::ipcProvider;
        require(worker.criticalForSample(12));
        require(!worker.criticalForSample(12));
        worker.role = Role::biome;
        require(!worker.criticalForSample(12));
        worker.role = Role::launchServices;
        require(worker.criticalForSample(12));
        require(Trim::underPressure(5ull << 30, 32ull << 30, 120ull << 20));
        require(!Trim::underPressure(5ull << 30, 32ull << 30, 120ull << 20, true));
        require(Trim::underPressure(3ull << 30, 32ull << 30, 120ull << 20, true));
        require(!Trim::underPressure(3ull << 30, 32ull << 30, 80ull << 20, true));
        require(!Trim::underPressure(5ull << 30, 12ull << 30, 120ull << 20));
        require(!Trim::underPressure(11ull << 30, 64ull << 30, 120ull << 20));
        require(!Trim::underPressure(8ull << 30, 32ull << 30, 64ull << 20, false, true));
        require(Trim::underPressure(7ull << 30, 32ull << 30, 64ull << 20, false, true));
        require(!Trim::underPressure(7ull << 30, 32ull << 30, 40ull << 20, false, true));
        require(!Trim::underPressure(3ull << 30, 32ull << 30, 64ull << 20, true, true));
        require(!Trim::underPressure(1ull << 30, 32ull << 30, 80ull << 20));
    }
    require(swiftFatalLine("Fatal error: test\n") == "Fatal error: test");
    auto fatal = std::string("core/Errors.swift:370: Fatal error: ") + std::string(300, 'x');
    require(swiftFatalLine(fatal + "\n") == fatal);
    require(swiftFatalLine(fatal).empty());
    require(swiftFatalLine(fatal + "\nextra\n").empty());
    require(swiftFatalLine(fatal + "\r\n").empty());
    require(swiftFatalLine(fatal + std::string(1024, 'x') + "\n").empty());
    require(swiftFatalLine("regular stderr\n").empty());
    std::string exception = "*** Terminating app due to uncaught exception 'NSException', reason: 'test'";
    require(objcFatalLine("objc: " + exception + "\nstack\n") == exception);
    require(objcFatalLine(exception + "\r\n").empty());
    require(objcFatalLine(exception + std::string(1024, 'x')).empty());
    require(objcFatalLine("regular stderr\n").empty());
    checkTimezoneLinks();
    checkDescriptorDuplication();
    checkDirectorySwap();
    checkBootMemoryPersistence();
    std::ifstream input("build/hello", std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
    auto image = parse(bytes);
    checkProtectionRanges(image, bytes, false);
    checkShortCopies(image, bytes, false);
    checkAdvice(image, bytes, false);
    checkKernelEvents(image, bytes);
    checkWorkloopBudget();
    checkIdlePeerExit(image, bytes);
    checkNoFollowStat(image, bytes);
    checkSystemAttributes(image, bytes);
    checkFileLimits(image, bytes);
    checkPolicySession(image, bytes);
    checkSystemOverride(image, bytes);
    checkFileExtensions(image, bytes);
    checkAllMemoryLimits(image, bytes);
    checkNativeTransforms(image);
    checkDynamicMappings(image);
    for (int pass = 0; pass < 2; ++pass) {
        WindowsMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {});
        require(!memory.supervisorCalls.empty());
        for (auto [pc, original] : memory.supervisorCalls) {
            uint32_t inst;
            memory.read(pc, &inst, sizeof inst);
            require(inst == original && inst == wsapple::abi::svc_instruction);
            require(*reinterpret_cast<const uint32_t*>(pc) == 0x80);
            MEMORY_BASIC_INFORMATION region;
            require(VirtualQuery(reinterpret_cast<void*>(pc), &region, sizeof region));
            require(region.Protect == PAGE_EXECUTE_READ);
        }
        constexpr uint64_t size = 9 * kPage;
        auto allocation = process.syscall(197, {0, size, 3, 0x1002, UINT64_MAX});
        require(!allocation.error);
        auto base = allocation.value;
        if (!pass) checkHardwareSysctls(process, memory, base);
        checkPressureEvents(process, memory, base);
        // This backend handles traps synchronously. An empty queue can
        // be queried, but a request to sleep must not report success.
        auto queue = process.syscall(idroid::gen::B_kqueue, {});
        require(!queue.error);
        auto query = process.syscall(idroid::gen::B_kevent64, {queue.value, 0, 0, base, 1, 1});
        require(!query.error && !query.value && !process.waiting());
        auto wait = process.syscall(idroid::gen::B_kevent, {queue.value, 0, 0, base, 1});
        require(wait.error && wait.value == idroid::darwin::ENOTSUP_ && !process.waiting());
        require(!process.syscall(idroid::gen::B_close, {queue.value}).error);
        require(!process.syscall(74, {base, size, 1}).error);
        require(!process.syscall(73, {base, size}).error);
        require(process.syscall(4, {1, base, 1}).error);
        auto task = process.syscall(-28, {}).value;
        auto out = process.sp - sizeof(uint64_t);
        uint64_t hint = kGuestLo;
        memory.write(out, &hint, sizeof hint);
        require(!process.syscall(-15, {task, out, size, 65535, 1, 3}).value);
        memory.read(out, &base, sizeof base);
        require(base && !(base % 65536));
        require(!process.syscall(-14, {task, base, size, 1, 1}).value);
        require(process.syscall(-14, {task, base, size, 0, 3}).value == 2);
        require(!process.syscall(-12, {task, base, size}).value);
    }
    std::puts("Windows native mappings, trap sites, synchronous waits and cleanup: ok");
}

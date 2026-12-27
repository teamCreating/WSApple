#define IUWP_NATIVE_BACKEND 1
#include "darwin/process.hpp"
#include "execution/windows_memory.hpp"
#include "execution/native_auth.hpp"
#include <fstream>
#include <iterator>

using namespace iuwp;
static void require(bool value) {
    if (!value) throw std::runtime_error("native mapping test failed");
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
static void checkMemoryLimits(const Image& image, Bytes bytes, bool pageIn, bool dual) {
    struct ProbeMemory : WindowsMemory {
        using WindowsMemory::WindowsMemory;
        bool tracking = false;
        bool canPageIn() const override { return tracking; }
    } memory(image);
    memory.tracking = pageIn;
    Mounts paths;
    auto identity = std::make_unique<system_process::IdentityUpdates>();
    paths.systemIdentity = identity.get();
    paths.systemParent = 1;
    paths.systemPid = 2;
    auto& limits = paths.membership;
    require(limits.setMemoryLimits(-1, -1) && !limits.memoryLimitMB);
    require(limits.setMemoryLimits(0, 0) && !limits.memoryLimitMB);
    require(!limits.setMemoryLimits(-2, -2) && !limits.setMemoryLimits(8, -1));
    limits.jetsamPriority = 100;
    // The hello fixture reserves a 16 MiB main stack before the first mmap.
    require(limits.setMemoryLimits(32, dual ? 3 : 32));
    Process process(memory);
    process.load(image, bytes, {}, paths);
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
            try {
                for (uint64_t offset = 0; offset < size; offset += kPage)
                    require(process.pageProtection(allocation.value + offset, false, true) == 3);
            } catch (const std::runtime_error& error) {
                if (std::string_view(error.what()) != "guest exceeded private memory footprint limit") throw;
                exceeded = true;
            }
            require(exceeded == !fits);
        }
        require(!process.syscall(idroid::gen::B_munmap, {allocation.value, size}).error);
    };
    auto dirtyControl = [&](unsigned operation, unsigned value) {
        require(!process.syscall(idroid::gen::B_proc_info, {8, paths.systemPid, operation, value}).error);
    };
    check(true); // Positive priority before tracking starts.
    dirtyControl(1, 1);
    check(!dual);
    dirtyControl(2, 1);
    check(true);
    dirtyControl(2, 0);
    check(!dual);
}

static void checkDynamicMappings(Image image) {
    image.viaDyld = true;
    image.arm64e = true;
    image.auth = std::make_shared<NativeAuth>(true);
    WindowsMemory memory(image);
    constexpr uint64_t base = kGuestLo + 0x1000000;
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
    memory.unmap(base, kPage);
    require(!memory.readSystemRegister(base, regs));
    require(memory.authSites.size() == 2 && memory.authSites.at(base + kPage + 4) == code[1]);
    require(memory.supervisorCalls.size() == 1 && memory.supervisorCalls.contains(base + kPage + 12));
    memory.unmap(base + kPage, kPage);
    require(memory.authSites.empty() && memory.supervisorCalls.empty());
    memory.stacks = {{100, 150}, {200, 300}};
    require(memory.onStack(110, 40) && memory.onStack(200, 100));
    require(!memory.onStack(120, 100) && !memory.onStack(290, UINT64_MAX));
}

int main() {
    std::ifstream input("build/hello", std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
    auto image = parse(bytes);
    checkDynamicMappings(image);
    for (bool pageIn : {false, true})
        for (bool dual : {false, true})
            checkMemoryLimits(image, bytes, pageIn, dual);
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

#define IUWP_NATIVE_BACKEND 1
#include "darwin/process.hpp"
#include "execution/windows_memory.hpp"
#include <fstream>
#include <iterator>
#include <thread>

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
static void checkMemoryLimits(const Image& image, Bytes bytes, bool pageIn, bool dual, bool softActive = false) {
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
    require(limits.setMemoryLimits(softActive ? 3 : 32, dual || softActive ? 3 : 32));
    limits.activeLimitFatal = !softActive;
    limits.inactiveLimitFatal = !softActive || dual;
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
        require(cadence.emptyScans == 0 && cadence.extended == 1);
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
    require(DeleteFileW(file));
}

int main() {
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
            system_process::BootThreadPriority ordinary(system_process::BootRole::ordinary, false);
            require(GetThreadPriority(thread) == original);
        }
        for (auto role : {system_process::BootRole::display, system_process::BootRole::launchd,
                          system_process::BootRole::launchServices, system_process::BootRole::installer,
                          system_process::BootRole::indexProvider, system_process::BootRole::biome}) {
            require(GetThreadPriority(thread) == original);
            system_process::BootThreadPriority raised(role, false);
            auto expected = original == THREAD_PRIORITY_NORMAL &&
                GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS ?
                THREAD_PRIORITY_ABOVE_NORMAL : original;
            require(GetThreadPriority(thread) == expected);
        }
        require(GetThreadPriority(thread) == original);
    }
    {
        using namespace system_process;
        Mounts::Signing signing{};
        signing.flags = codesign::bootStatusPlatform;
        signing.identifier = "com.apple.installd";
        Mounts::Credentials who{33, 33, 1, {33}};
        auto role = [&] { return expandedServiceRole("/usr/libexec/installd", signing, who); };
        require(role() == BootRole::installer);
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
        worker.nextTrim = now + std::chrono::seconds(30);
        require(!worker.idle(worker.nextSample, 2'000'101));
        require(worker.idle(worker.nextTrim, 2'000'102));
        using Role = system_process::BootRole;
        require(!worker.criticalForSample(10));
        worker.role = Role::indexProvider;
        require(!worker.criticalForSample(10));
        require(worker.criticalForSample(11));
        require(!worker.criticalForSample(11));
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
    std::ifstream input("build/hello", std::ios::binary);
    std::vector<uint8_t> bytes(std::istreambuf_iterator<char>{input}, {});
    auto image = parse(bytes);
    checkKernelEvents(image, bytes);
    checkFileLimits(image, bytes);
    checkPolicySession(image, bytes);
    for (bool pageIn : {false, true})
        for (bool dual : {false, true}) {
            checkMemoryLimits(image, bytes, pageIn, dual);
            // Equal 3 MiB thresholds can still have separate fatal flags.
            checkMemoryLimits(image, bytes, pageIn, dual, true);
        }
    for (int pass = 0; pass < 2; ++pass) {
        WindowsMemory memory(image);
        Process process(memory);
        process.load(image, bytes, {});
        require(!memory.traps.empty());
        for (auto pc : memory.traps) {
            uint32_t inst;
            memory.read(pc, &inst, sizeof inst);
            require(inst == 0x80);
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

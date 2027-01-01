// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "kernel/darwin.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace iuwp {
struct CloseIpcHandle {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using IpcHandle = std::unique_ptr<void, CloseIpcHandle>;

struct SharedEntry {
    IpcHandle section;
    std::shared_ptr<void> view;
    uint32_t length, protection;

    static std::shared_ptr<SharedEntry> map(IpcHandle section, uint32_t length, uint32_t protection) {
        if (!section || !length || length > (64u << 20) || (protection != 1 && protection != 3)) return {};
        auto data = MapViewOfFile(section.get(), protection & 2 ? FILE_MAP_WRITE : FILE_MAP_READ, 0, 0, length);
        if (!data) return {};
        return std::make_shared<SharedEntry>(SharedEntry{
            std::move(section), {data, UnmapViewOfFile}, length, protection});
    }
};

struct BootAudit {
    uint32_t pid = 0, uid = 0, gid = 0, version = 0;

    std::array<uint32_t, 8> token() const {
        // System Mode models equal real/effective IDs and has no BSM login session.
        return {UINT32_MAX, uid, gid, uid, gid, pid, 0, version};
    }
};
static_assert(sizeof(BootAudit) == 4 * sizeof(uint32_t));

struct BootstrapEndpoint {
    IpcHandle input, output;
    uint32_t name = 0;
    // The worker's Mach task outlives an individual guest address space.
    std::shared_ptr<void> attached{};
    uint32_t second = 0;
    std::shared_ptr<void> wake{};
    uint32_t publishedVersion = 0;
};

struct NotificationEndpoint {
    BootstrapEndpoint endpoint;
    BootAudit identity;

    static bool validIdentity(BootAudit audit) {
        return audit.pid > 1 && audit.pid <= INT32_MAX && audit.version && audit.version <= INT32_MAX &&
               audit.uid == 501 && audit.gid == 501;
    }
};

struct NotificationGrant {
    NotificationEndpoint client;
    // The supervisor owns the lease. Only client is inherited by the app.
    std::unique_ptr<void, void (*)(void*)> lease{nullptr, nullptr};
};

// Optional WSM IPC client. Only the private session launcher supplies both
// environment settings. Do not search PATH or an application bundle for code.
class SessionIpc {
    std::shared_ptr<void> module;
    void* task = nullptr;
    std::vector<uint8_t> receiveScratch;
    void (*close)(void*) = nullptr;
    uint32_t (*control)(void*, uint32_t, uint32_t, uint32_t) = nullptr;
    int32_t (*notificationMemory)(void*, bool, bool, HANDLE*) = nullptr;
    uint32_t (*message)(void*, uint32_t, void*, uint32_t, uint32_t, void*, uint32_t*) = nullptr;
    void* (*section)(void*, uint64_t*, uint32_t, const void**) = nullptr;
    HANDLE (*cloneSection)(void*, uint64_t, uint32_t) = nullptr;
    void* (*fileSection)(void*, uint64_t*, uint32_t, const void**, HANDLE) = nullptr;
    void (*releaseSection)(void*, uint64_t, uint32_t, const void*) = nullptr;
    struct SectionRelease {
        decltype(releaseSection) release;
        std::shared_ptr<void> module;
        void* client;
        void* start;
        uint64_t address;
        uint32_t length;
        const void* lease;
        uint32_t dataOffset;
        void operator()(void*) const noexcept { release(client, address, length, lease); }
    };
    uint32_t (*named)(void*, const char*, size_t, uint32_t) = nullptr;
    std::vector<std::string> extraServices;
    static bool applicationService(std::string_view name) {
        return !name.empty() && name.size() < 128 && name != "com.apple" &&
               !name.starts_with("com.apple.") &&
               name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_") ==
                   std::string_view::npos;
    }
    uint32_t (*bootCopy)(void*, uint32_t, HANDLE, HANDLE, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
    uint32_t (*bootCopyPair)(void*, uint32_t, HANDLE, HANDLE, uint32_t, uint32_t,
                             uint32_t, uint32_t, uint32_t, uint32_t*) = nullptr;
    void (*bootAudit)(const void*, BootAudit*) = nullptr;
    std::shared_ptr<void> wake;

    std::shared_ptr<void> createWake(BootAudit identity) const {
        using CreateWake = HANDLE (*)(void*, uint32_t, uint32_t);
        static auto create = std::bit_cast<CreateWake>(GetProcAddress(bootBridge(), "phase3_boot_wake_v1"));
        if (create && task)
            if (auto handle = create(task, identity.pid, identity.version)) return {handle, CloseIpcHandle{}};
        return {};
    }

    static BootstrapEndpoint copyInherited(auto grant) {
        HANDLE input, output;
        if (!CreatePipe(&input, &output, nullptr, 0)) return {};
        IpcHandle parentInput(input), childOutput(output);
        if (!CreatePipe(&input, &output, nullptr, 0)) return {};
        IpcHandle childInput(input), parentOutput(output);
        auto name = grant(parentInput.release(), parentOutput.release());
        if (!name) return {};
        return {std::move(childInput), std::move(childOutput), name};
    }

    static HMODULE loadBridge() {
        return LoadLibraryExW(L"iuwp_phase3.dll", nullptr,
                              LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }
    // A private dispatcher may need to detach after its parent task object
    // closes. Retain one DLL reference until this Windows process exits.
    static HMODULE bootBridge() {
#if defined(__x86_64__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
        static HMODULE bridge = loadBridge();
        return bridge;
#else
        return nullptr;
#endif
    }
    struct Exports {
        FARPROC close, control, message, section, fileSection, releaseSection, bootCopyPair, cloneSection, notificationMemory;
    };
    static Exports resolve(HMODULE dll) {
        return {GetProcAddress(dll, "phase3_close"), GetProcAddress(dll, "phase3_v2_control"),
                GetProcAddress(dll, "phase3_v3_message"), GetProcAddress(dll, "phase3_section"),
                GetProcAddress(dll, "phase3_file_section"), GetProcAddress(dll, "phase3_release_section"),
                GetProcAddress(dll, "phase3_boot_copy_send_v4"), GetProcAddress(dll, "phase3_clone_section"),
                GetProcAddress(dll, "phase3_notification_memory")};
    }
    bool bind(const Exports& api) {
        close = std::bit_cast<decltype(close)>(api.close);
        control = std::bit_cast<decltype(control)>(api.control);
        notificationMemory = std::bit_cast<decltype(notificationMemory)>(api.notificationMemory);
        message = std::bit_cast<decltype(message)>(api.message);
        section = std::bit_cast<decltype(section)>(api.section);
        cloneSection = std::bit_cast<decltype(cloneSection)>(api.cloneSection);
        fileSection = std::bit_cast<decltype(fileSection)>(api.fileSection);
        releaseSection = std::bit_cast<decltype(releaseSection)>(api.releaseSection);
        bootCopyPair = std::bit_cast<decltype(bootCopyPair)>(api.bootCopyPair);
        return close && control && message && section && releaseSection;
    }
public:
    std::string service;
    SessionIpc() {
#if defined(_WIN64) && (defined(__x86_64__) || defined(_M_X64))
        if (!GetEnvironmentVariableW(L"WSM_SESSION", nullptr, 0)) return;
        char key[128];
        auto n = GetEnvironmentVariableA("IUWP_IPC_SERVICE", key, sizeof key);
        if (n && n < sizeof key && applicationService(std::string_view(key, n))) service.assign(key, n);
        char routes[2048];
        n = GetEnvironmentVariableA("IUWP_IPC_SERVICES", routes, sizeof routes);
        if (!n || n >= sizeof routes) return;
        std::string_view selected(routes, n);
        while (!selected.empty()) {
            auto separator = selected.find(',');
            auto name = selected.substr(0, separator);
            if (!applicationService(name) || extraServices.size() == 16) {
                extraServices.clear();
                return;
            }
            extraServices.emplace_back(name);
            if (separator == std::string_view::npos) break;
            selected.remove_prefix(separator + 1);
        }
#endif
    }
    SessionIpc(const SessionIpc&) = delete;
    std::shared_ptr<void> attached;
    ~SessionIpc() {
        if (task && !attached) close(task);
    }
    bool hasServices() const { return !service.empty() || !extraServices.empty(); }
    bool routes(std::string_view name) const {
        return !name.empty() && (name == service ||
               std::find(extraServices.begin(), extraServices.end(), name) != extraServices.end());
    }
    bool connect(bool join = false) {
        if (task || module || (!join && !hasServices())) return task && !lost();
        auto dll = loadBridge();
        if (!dll) return false;
        module = std::shared_ptr<void>(dll, FreeLibrary);
        auto open = std::bit_cast<void*(*)()>(GetProcAddress(dll, "phase3_open"));
        named = std::bit_cast<decltype(named)>(GetProcAddress(dll, "phase3_named_service"));
        if (!extraServices.empty() && !named) return false;
        if (open && bind(resolve(dll))) task = open();
        return task != nullptr;
    }
    int32_t openNotificationMemory(bool create, bool exclusive, HANDLE& handle) {
        if (!connect() || !notificationMemory) return idroid::darwin::ENOSYS_;
        return notificationMemory(task, create, exclusive, &handle);
    }
    bool bootRoot(BootAudit identity, bool expanded = false) {
        if (task) return bootCopy && !lost();
        auto dll = bootBridge();
        if (module || hasServices() || !dll) return false;
        auto root = std::bit_cast<void*(*)(uint32_t, uint32_t, uint32_t, uint32_t)>(GetProcAddress(dll, "phase3_boot_root_v3"));
        auto configured = std::bit_cast<void*(*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t)>(
            GetProcAddress(dll, "phase3_boot_root_v4"));
        bootCopy = std::bit_cast<decltype(bootCopy)>(GetProcAddress(dll, "phase3_boot_copy_send_v3"));
        bootAudit = std::bit_cast<decltype(bootAudit)>(GetProcAddress(dll, "phase3_boot_received_audit_v2"));
        if (!root || !bootCopy || !bootAudit || !bind(resolve(dll))) return false;
        module = std::shared_ptr<void>(std::shared_ptr<void>{}, dll);
        task = configured ? configured(identity.pid, identity.uid, identity.gid, identity.version, expanded)
                          : root(identity.pid, identity.uid, identity.gid, identity.version);
        wake = createWake(identity);
        return task != nullptr;
    }
    HANDLE wakeEvent() const { return wake.get(); }
    bool bootChild(BootstrapEndpoint& endpoint) {
        static const bool profile = [] {
            char flag[4]{};
            auto n = GetEnvironmentVariableA("IUWP_PROFILE_TRANSLATION", flag, sizeof flag);
            return n == 1 && flag[0] == '1';
        }();
        LARGE_INTEGER freq{}, t0{}, t1{}, t2{};
        if (profile) {
            QueryPerformanceFrequency(&freq);
            QueryPerformanceCounter(&t0);
        }
        auto dll = bootBridge();
        if (profile) QueryPerformanceCounter(&t1);
        if (task || module || hasServices() || !dll) return false;
        // Only bootBridge is pinned across exec. An ordinary connection
        // owns a releasable module and must resolve its own exports.
        static const auto api = resolve(dll);
        static const auto attach = std::bit_cast<void*(*)(HANDLE, HANDLE, uint32_t)>(GetProcAddress(dll, "phase3_boot_attach"));
        static const auto audit = std::bit_cast<decltype(bootAudit)>(GetProcAddress(dll, "phase3_boot_received_audit_v2"));
        bootAudit = audit;
        if (!attach || !bootAudit || !bind(api)) return false;
        module = std::shared_ptr<void>(std::shared_ptr<void>{}, dll);
        const bool coldAttach = !endpoint.attached;
        if (coldAttach) {
            auto child = attach(endpoint.input.release(), endpoint.output.release(), endpoint.name);
            if (!child) return false;
            endpoint.attached.reset(child, close);
        }
        if (profile && coldAttach && freq.QuadPart > 0) {
            QueryPerformanceCounter(&t2);
            auto toUs = [&](LARGE_INTEGER a, LARGE_INTEGER b) {
                return (unsigned long long)((b.QuadPart - a.QuadPart) * 1'000'000 / freq.QuadPart);
            };
            std::fprintf(stderr, "boot-attach dll_us=%llu attach_us=%llu\n", toUs(t0, t1), toUs(t1, t2));
        }
        attached = endpoint.attached;
        wake = endpoint.wake;
        task = attached.get();
        return task != nullptr;
    }
    BootstrapEndpoint copyBootstrap(uint32_t name, BootAudit identity, uint32_t second = 0,
                                    bool serviceProxy = false) {
        if (!bootCopy || !task || (second && !bootCopyPair)) return {};
        // Older bridges still carry ordinary rights, but cannot change credentials.
        auto grantProxy = serviceProxy ? std::bit_cast<decltype(bootCopyPair)>(
            GetProcAddress(bootBridge(), "phase3_boot_copy_proxy_v1")) : nullptr;
        uint32_t alias = 0;
        auto child = copyInherited([&](HANDLE input, HANDLE output) {
            if (grantProxy)
                return grantProxy(task, name, input, output, identity.pid, identity.uid, identity.gid,
                                  identity.version, second, &alias);
            if (second)
                return bootCopyPair(task, name, input, output, identity.pid, identity.uid, identity.gid,
                                    identity.version, second, &alias);
            return bootCopy(task, name, input, output, identity.pid, identity.uid, identity.gid, identity.version);
        });
        if (second && !alias) return {};
        child.second = alias;
        if (child.name) child.wake = createWake(identity);
        return child;
    }
    bool dropProxyIds(uint32_t uid, uint32_t gid) {
        if (!bootSession() || !attached) return false;
        auto drop = std::bit_cast<uint32_t(*)(void*, uint32_t, uint32_t)>(
            GetProcAddress(bootBridge(), "phase3_boot_drop_ids_v1"));
        return drop && !drop(task, uid, gid);
    }
    NotificationGrant copyNotificationService(uint32_t sendRight, BootAudit identity) {
        if (!bootCopy || !task || !NotificationEndpoint::validIdentity(identity)) return {};
        using Grant = uint32_t (*)(void*, uint32_t, HANDLE, HANDLE, uint32_t, uint32_t, uint32_t, uint32_t, void**);
        auto dll = bootBridge();
        auto grant = std::bit_cast<Grant>(GetProcAddress(dll, "phase3_boot_grant_service_v1"));
        auto revoke = std::bit_cast<void (*)(void*)>(GetProcAddress(dll, "phase3_boot_revoke_service_v1"));
        if (!grant || !revoke) return {};
        void* lease = nullptr;
        auto endpoint = copyInherited([&](HANDLE input, HANDLE output) {
            return grant(task, sendRight, input, output, identity.pid, identity.uid, identity.gid, identity.version, &lease);
        });
        return {{std::move(endpoint), identity}, {lease, revoke}};
    }
    bool bootSession() const { return task && bootAudit; }
    bool markForeground(BootAudit audit) {
        if (!bootSession() || !bootCopy || !NotificationEndpoint::validIdentity(audit)) return false;
        using Mark = uint32_t(*)(const void*, uint32_t, uint32_t, uint32_t, uint32_t);
        static auto mark = std::bit_cast<Mark>(GetProcAddress(bootBridge(), "phase3_boot_mark_foreground_v1"));
        return mark && !mark(task, audit.pid, audit.uid, audit.gid, audit.version);
    }
    bool enableTaskNameBroker() {
        if (!bootSession() || !attached) return false;
        using Enable = uint32_t(*)(void*);
        static auto enable = std::bit_cast<Enable>(GetProcAddress(bootBridge(), "phase3_boot_enable_task_name_broker_v1"));
        return enable && !enable(task);
    }
    bool enableForegroundReceiver() {
        if (!bootSession() || !attached) return false;
        using Enable = uint32_t(*)(void*);
        static auto enable = std::bit_cast<Enable>(GetProcAddress(bootBridge(), "phase3_boot_enable_foreground_receiver_v1"));
        return enable && !enable(task);
    }
    bool validForegroundReply(uint32_t brokerTask, BootAudit broker, uint32_t targetTask, BootAudit target) {
        if (!bootSession() || !attached || !brokerTask || !targetTask || brokerTask == targetTask ||
            broker.pid <= 1 || broker.pid > INT32_MAX || broker.uid || broker.gid ||
            !broker.version || broker.version > INT32_MAX || broker.pid == target.pid ||
            !NotificationEndpoint::validIdentity(target)) return false;
        using Check = uint32_t(*)(void*, uint32_t, const BootAudit*, uint32_t, const BootAudit*);
        static auto check = std::bit_cast<Check>(GetProcAddress(bootBridge(), "phase3_boot_valid_foreground_reply_v1"));
        return check && !check(task, brokerTask, &broker, targetTask, &target);
    }
    uint32_t foregroundTask(uint32_t pid, BootAudit& out) {
        out = {};
        if (!bootSession() || !attached || pid <= 1 || pid > INT32_MAX) return 0;
        using Query = uint32_t(*)(void*, uint32_t, BootAudit*);
        static auto query = std::bit_cast<Query>(GetProcAddress(bootBridge(), "phase3_boot_foreground_task_v1"));
        BootAudit audit;
        auto id = query ? query(task, pid, &audit) : 0;
        if (!id || audit.pid != pid || !NotificationEndpoint::validIdentity(audit)) return 0;
        out = audit;
        return id;
    }
    static constexpr uint32_t maxPeerImage = 100 * 1024;
    bool seedLaunchImage(BootAudit audit, const std::vector<uint8_t>& bytes) {
        using Seed = uint32_t(*)(const void*, const BootAudit*, const uint8_t*, uint32_t);
        if (!bootSession() || attached || bytes.empty() || bytes.size() > maxPeerImage) return false;
        static auto seed = std::bit_cast<Seed>(GetProcAddress(bootBridge(), "phase3_boot_seed_image_v1"));
        return seed && !seed(task, &audit, bytes.data(), uint32_t(bytes.size()));
    }
    uint32_t launchTask(uint32_t pid, BootAudit& out, uint32_t version = 0,
                        std::vector<uint8_t>* image = nullptr) {
        out = {};
        if (image) image->clear();
        if (!bootSession() || !attached || pid <= 1 || pid > INT32_MAX || bool(version) != bool(image)) return 0;
        using Query = uint32_t(*)(void*, uint32_t, uint32_t, BootAudit*, uint8_t*, uint32_t, uint32_t*);
        static auto query = std::bit_cast<Query>(GetProcAddress(bootBridge(), "phase3_boot_launch_task_v1"));
        if (!query) return 0;
        BootAudit audit{};
        uint32_t n = 0;
        if (image) image->resize(maxPeerImage);
        auto id = query(task, pid, version, &audit, image ? image->data() : nullptr, image ? maxPeerImage : 0, &n);
        if (!id || audit.pid != pid || !audit.version || audit.version > INT32_MAX ||
            (image && (audit.version != version || !n || n > maxPeerImage))) {
            if (image) image->clear();
            return 0;
        }
        if (image) image->resize(n);
        out = audit;
        return id;
    }
    static bool publishExecImage(BootstrapEndpoint& endpoint, uint32_t version, const std::vector<uint8_t>& data) {
        if (!endpoint.attached || !version || data.empty() || data.size() > maxPeerImage) return false;
        using Publish = uint32_t(*)(void*, uint32_t, const uint8_t*, uint32_t);
        static auto publish = std::bit_cast<Publish>(GetProcAddress(bootBridge(), "phase3_boot_publish_image_v1"));
        if (!publish || publish(endpoint.attached.get(), version, data.data(), uint32_t(data.size()))) return false;
        endpoint.publishedVersion = version;
        return true;
    }
    bool publishImage(uint32_t version, const std::vector<uint8_t>& data) {
        if (!bootSession() || !attached || !version || data.empty() || data.size() > maxPeerImage) return false;
        using Publish = uint32_t(*)(void*, uint32_t, const uint8_t*, uint32_t);
        auto publishImage = std::bit_cast<Publish>(GetProcAddress(bootBridge(), "phase3_boot_publish_image_v1"));
        return publishImage && !publishImage(task, version, data.data(), uint32_t(data.size()));
    }
    std::vector<uint8_t> peerImage(uint32_t pid, uint32_t version) {
        if (!bootSession() || !attached || pid <= 1 || !version) return {};
        using Read = uint32_t(*)(void*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t*);
        auto read = std::bit_cast<Read>(GetProcAddress(bootBridge(), "phase3_boot_peer_image_v1"));
        if (!read) return {};
        std::vector<uint8_t> data(maxPeerImage);
        uint32_t length = 0;
        if (read(task, pid, version, data.data(), maxPeerImage, &length) || length > maxPeerImage) return {};
        data.resize(length);
        return data;
    }
    enum class ServicePort : uint32_t { declare = 1, bindConnection, matches };
    bool supportsTempFiles() const {
        return bootSession() && GetProcAddress(bootBridge(), "phase3_boot_file_worker_v1");
    }
    bool supportsReaderFiles() const {
        return bootSession() && GetProcAddress(bootBridge(), "phase3_boot_make_reader_v1");
    }
    bool supportsWriterFiles() const {
        return bootSession() && GetProcAddress(bootBridge(), "phase3_boot_make_writer_v1") &&
               GetProcAddress(bootBridge(), "phase3_boot_open_writer_v1");
    }
    uint32_t makeNamedFile(HANDLE file, std::string_view path, bool writer) {
        using Make = uint32_t(*)(void*, HANDLE, const char*, size_t);
        if (!bootSession() || !attached || !file || path.empty()) return 0;
        static auto readPort = std::bit_cast<Make>(GetProcAddress(bootBridge(), "phase3_boot_make_reader_v1"));
        static auto writePort = std::bit_cast<Make>(GetProcAddress(bootBridge(), "phase3_boot_make_writer_v1"));
        auto make = writer ? writePort : readPort;
        return make ? make(task, file, path.data(), path.size()) : 0;
    }
    IpcHandle openNamedFile(uint32_t name, std::array<char, 1024>& path, bool writer) {
        using Open = HANDLE(*)(void*, uint32_t, char*);
        if (!bootSession() || !attached || !name) return {};
        static auto readPort = std::bit_cast<Open>(GetProcAddress(bootBridge(), "phase3_boot_open_reader_v1"));
        static auto writePort = std::bit_cast<Open>(GetProcAddress(bootBridge(), "phase3_boot_open_writer_v1"));
        auto open = writer ? writePort : readPort;
        return IpcHandle(open ? open(task, name, path.data()) : nullptr);
    }
    bool bindFileWorker(BootAudit audit, HANDLE process) {
        using Bind = uint32_t(*)(void*, uint32_t, uint32_t, HANDLE);
        if (!bootSession() || attached || !process) return false;
        static auto bindWorker = std::bit_cast<Bind>(GetProcAddress(bootBridge(), "phase3_boot_file_worker_v1"));
        if (!bindWorker) return true; // Older boot runtimes have no temporary fileports.
        HANDLE restricted = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &restricted,
                             PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, 0)) return false;
        return bindWorker(task, audit.pid, audit.version, restricted) != 0;
    }
    uint32_t makeTemp(HANDLE file) {
        using Make = uint32_t(*)(void*, HANDLE);
        if (!bootSession() || !attached || !file) return 0;
        static auto make = std::bit_cast<Make>(GetProcAddress(bootBridge(), "phase3_boot_make_temp_v1"));
        return make ? make(task, file) : 0;
    }
    IpcHandle openTemp(uint32_t name) {
        using Open = HANDLE(*)(void*, uint32_t);
        if (!bootSession() || !attached || !name) return {};
        static auto open = std::bit_cast<Open>(GetProcAddress(bootBridge(), "phase3_boot_open_temp_v1"));
        return IpcHandle(open ? open(task, name) : nullptr);
    }
    using SemaphoreView = void*(*)(void*, uint64_t);
    static SemaphoreView semaphoreView() {
        static auto view = std::bit_cast<SemaphoreView>(GetProcAddress(bootBridge(), "phase3_boot_semaphore_v1"));
        return view;
    }
    std::shared_ptr<void> importSemaphore(uint64_t address, uint32_t length) {
        auto view = semaphoreView()(task, address);
        return {view, SectionRelease{releaseSection, module, task, view, address, length, nullptr, 0}};
    }
    bool supportsPolicyTransfer(uint8_t marker) const {
        using Version = uint32_t(*)();
        static auto version = std::bit_cast<Version>(GetProcAddress(bootBridge(), "phase3_boot_necp_policy_v1"));
        return version && version() == marker;
    }
    bool servicePort(ServicePort operation, uint32_t port, uint32_t listener = 0) {
        if (!bootSession() || !port) return false;
        using Access = uint32_t(*)(void*, uint32_t, uint32_t, uint32_t);
        static auto access = std::bit_cast<Access>(GetProcAddress(bootBridge(), "phase3_boot_service_port_v1"));
        return access && !access(task, uint32_t(operation), port, listener);
    }
    // Only the bridge with the paired grant ABI exports the queue-depth
    // operation. Older v3 bridges can continue to poll a single right.
    bool queuedReceives() const { return bootSession() && bootCopyPair; }
    // Optional, task-local readiness snapshot. Each pair holds the queued
    // message count and the presence of send rights. Never receives data.
    static constexpr uint32_t maxStatuses = 256;
    bool bootStatuses(const uint32_t* names, uint32_t* counts, uint32_t count) {
        if (!queuedReceives() || !count || count > maxStatuses) return false;
        using Statuses = uint32_t(*)(void*, const uint32_t*, uint32_t*, uint32_t);
        static auto read = std::bit_cast<Statuses>(GetProcAddress(bootBridge(), "phase3_boot_statuses"));
        return read && !read(task, names, counts, count);
    }
    // Mixed readiness snapshots avoid a pipe round trip per death watch and
    // only need a search for remote senders when NO_SENDERS is armed.
    enum PollField : uint32_t { queueDepth = 0, queueAndSenders = 1, rightType = 2, sendReadiness = 3,
                                watchQueueDepth = 0x100, watchSendReadiness = 0x103 };
    static bool supportsDepthWatch() {
        static const bool supported = GetProcAddress(bootBridge(), "phase3_boot_depth_watch_v1") != nullptr;
        return supported;
    }
    static bool supportsSendWatch() {
        static const bool supported = GetProcAddress(bootBridge(), "phase3_boot_send_watch_v1") != nullptr;
        return supported;
    }
    static constexpr uint32_t maxBootPoll = 2048;
    using BootPollFn = uint32_t(*)(void*, const uint32_t*, const uint32_t*, uint32_t*, uint32_t);
    struct BootPollApi { BootPollFn read; uint32_t capacity; };
    static BootPollApi wideBootPoll() {
        static const auto api = [] {
            auto bridge = bootBridge();
            if (auto read = GetProcAddress(bridge, "phase3_boot_poll_2048_v1"))
                return BootPollApi{std::bit_cast<BootPollFn>(read), maxBootPoll};
            if (auto read = GetProcAddress(bridge, "phase3_boot_poll_1024_v1"))
                return BootPollApi{std::bit_cast<BootPollFn>(read), 1024};
            return BootPollApi{nullptr, maxStatuses};
        }();
        return api;
    }
    bool bootPoll(const uint32_t* names, const uint32_t* fields, uint32_t* results, uint32_t count) {
        if (!queuedReceives() || !count || count > maxBootPoll) return false;
        if (count > maxStatuses) {
            auto wide = wideBootPoll();
            return count <= wide.capacity && wide.read && !wide.read(task, names, fields, results, count);
        }
        static auto read = std::bit_cast<BootPollFn>(GetProcAddress(bootBridge(), "phase3_boot_poll"));
        return read && !read(task, names, fields, results, count);
    }
    static bool bootExec(BootstrapEndpoint& endpoint, uint32_t version) {
        auto dll = bootBridge();
        if (!dll || !endpoint.attached) return false;
        auto change = std::bit_cast<uint32_t(*)(void*, uint32_t)>(GetProcAddress(dll, "phase3_boot_exec"));
        return change && !change(endpoint.attached.get(), version);
    }
    BootAudit lastBootAudit() const {
        BootAudit audit;
        bootAudit(task, &audit);
        return audit;
    }
    enum Action : uint32_t { allocate = 1, publish, lookup, destroy, insert, release, type, limit, pid, senders, sender, checkIn, disconnected, generation, queuedMessages,
                             extractOnce, cancelExtractOnce, supportsOnceHandoff, processAlive = 19 };
    bool lost() { return task && call(disconnected) == 1; }
    uint32_t call(Action op, uint32_t port = 0, uint32_t arg = 0) {
        return control(task, op, port, arg);
    }
    uint32_t servicePort(std::string_view name, bool listener) {
        if (name == service) return call(listener ? checkIn : lookup);
        return named ? named(task, name.data(), name.size(), listener) : 0;
    }
    uint32_t send(std::vector<uint8_t>& bytes, std::vector<uint8_t>& aux, uint32_t timeout) {
        auto size = uint32_t(aux.size());
        return message(task, 0, bytes.data(), uint32_t(bytes.size()), timeout, aux.data(), &size);
    }
    uint32_t poll(uint32_t port, std::vector<uint8_t>& bytes, std::vector<uint8_t>& aux) {
        uint32_t size = 1024;
        aux.resize(size);
        auto kr = message(task, port, bytes.data(), uint32_t(bytes.size()), 0, aux.data(), &size);
        if (!kr) aux.resize(size);
        return kr;
    }
    // The bridge exclusively borrows this task and requires initialized storage
    // for the largest frame. Only the returned prefix belongs to the queue.
    uint32_t pollQueued(uint32_t port, std::vector<uint8_t>& bytes, std::vector<uint8_t>& aux) {
        constexpr uint32_t capacity = 65536;
        receiveScratch.resize(capacity);
        auto kr = poll(port, receiveScratch, aux);
        if (kr) return kr;
        uint32_t size;
        std::memcpy(&size, receiveScratch.data() + 4, sizeof size);
        if (size < 24 || size > capacity) throw std::runtime_error("invalid session message size");
        if (size < capacity / 2) {
            try {
                bytes.assign(receiveScratch.begin(), receiveScratch.begin() + size);
                return 0;
            } catch (const std::bad_alloc&) {
                // The bridge has committed the receive. Deliver its storage below.
            }
        }
        receiveScratch.resize(size);
        bytes.swap(receiveScratch);
        return 0;
    }
    // addr is zero for an outgoing snapshot, or a WSM VM address on receive.
    // An incoming view can outlive both the queued message and this client.
    std::shared_ptr<void> mapping(uint64_t& addr, uint32_t length, uint32_t dataOffset = 0) {
        const void* lease = nullptr;
        void* view = section(task, &addr, length, &lease);
        if (!view) return {};
        return {view, SectionRelease{releaseSection, module, lease ? nullptr : task, view, addr, length, lease, dataOffset}};
    }
    // Guest views can outlive a session. Keep their lease independent
    // and stage an additional VM reference only for the pending send.
    std::shared_ptr<void> stageSurface(const std::shared_ptr<void>& view, uint32_t length, uint64_t& addr) {
        auto origin = std::get_deleter<SectionRelease>(view);
        if (!task || !origin || !origin->lease || origin->start != view.get() ||
            origin->length != length || origin->release != releaseSection) return {};
        using Stage = uint64_t(*)(void*, const void*, uint32_t);
        static auto stage = std::bit_cast<Stage>(GetProcAddress(bootBridge(), "phase3_stage_surface_v1"));
        if (!stage || !(addr = stage(task, origin->lease, length))) return {};
        return {view.get(), SectionRelease{releaseSection, module, task, view.get(), addr, length, nullptr, 0}};
    }
    bool canCloneSection() const { return task && cloneSection; }
    IpcHandle duplicateSection(uint64_t address, uint32_t length) const {
        return IpcHandle(canCloneSection() ? cloneSection(task, address, length) : nullptr);
    }
    // Older bridges cannot transfer file sections. In that case the entry
    // remains local and the normal live-alias check rejects remote sends.
    std::shared_ptr<void> fileMapping(uint64_t& addr, uint32_t length, HANDLE file) {
        if (!fileSection || !task || bool(addr) == bool(file)) return {};
        const void* lease = nullptr;
        auto base = addr;
        void* view = fileSection(task, &base, length, &lease, file);
        if (!view) return {};
        addr = base;
        return {view, SectionRelease{releaseSection, module, lease ? nullptr : task, view, addr, length, lease, 0}};
    }
    // Aliasing page views retain the original section even after the last
    // memory-entry right is released. Imported leases have no sender address.
    uint64_t readerAddress(const std::shared_ptr<void>& first, uint64_t length,
                           uint32_t prefix, uint32_t dataOffset) const {
        auto release = std::get_deleter<SectionRelease>(first);
        if (!task || !release || release->lease || release->client != task ||
            release->dataOffset != dataOffset || release->length != length + prefix ||
            static_cast<uint8_t*>(release->start) + prefix != first.get()) return 0;
        return release->address;
    }
};
} // namespace iuwp

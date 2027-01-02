// A boot session creates only translated ARM64 children from its mounted root.
#pragma once

#include "../vfs/files.hpp"
#include "spawn_abi.hpp"
#include "application_container.hpp"
#include "tcc_extensions.hpp"
#include "persona.hpp"
#include "../loader/link.hpp"
#include "../security/boot_signing.hpp"
#include "../ipc/session_ipc.hpp"
#include "exit_reason.hpp"
#include "proc_info.hpp"
#include "idle_exit.hpp"
#include "boot_panel.hpp"
#include "../services/gpu_channel.hpp"
#include "kernel/commpage.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <new>
#include <optional>
#include <psapi.h>
#include <set>
#include <span>
#include <type_traits>

namespace iuwp::system_process {
// Same Windows worker thread through proxy exec. Use QPC-backed durations
// within the process. Creation age also includes intentional suspension.
struct WorkerLoadTiming {
    using Clock = std::chrono::steady_clock;
    Clock::time_point entered{}, prepared{}, run{};
    uint64_t creationAgeUs = 0;
    bool initial = true;
    void enter() {
        entered = Clock::now();
        FILETIME created{}, exited{}, kernel{}, user{}, now{};
        GetSystemTimePreciseAsFileTime(&now);
        if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return;
        auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        if (ticks(now) >= ticks(created)) creationAgeUs = (ticks(now) - ticks(created)) / 10;
    }
    void report(const Mounts& paths, Clock::time_point engine, Clock::time_point load) {
        if (!paths.systemPid || entered == Clock::time_point{} || prepared < entered ||
            run < prepared || engine < run || load < engine) return;
        auto us = [](Clock::duration d) {
            return (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(d).count();
        };
        std::fprintf(stderr, "\niUWPWorkerLoad pid=%u version=%u initial=%d creation_age_us=%llu "
                     "prepare_us=%llu image_us=%llu engine_us=%llu setup_us=%llu load_us=%llu\n",
                     paths.systemPid, paths.systemAuditVersion, int(initial),
                     (unsigned long long)(initial ? creationAgeUs : 0), initial ? us(prepared - entered) : 0,
                     initial ? us(run - prepared) : 0, us(engine - run), us(load - engine), us(Clock::now() - load));
        initial = false;
    }
};
inline thread_local WorkerLoadTiming workerLoad;

// Read only the Windows helper environment. A guest --system-env entry
// never selects host instrumentation or changes the helper's handles.
inline bool bootMetrics() {
    static const bool enabled = [] {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"IUWP_BOOT_METRICS", value, 2) == 1 && value[0] == L'1';
    }();
    return enabled;
}

// Sample the legacy host override at panel startup. Startup carries the
// decision through xpcproxy and SETEXEC without forwarding an environment key.
inline bool cpuCompositorRequested() {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"IUWP_BOOT_CPU_COMPOSITOR", value, 2) == 1 && value[0] == L'1';
}
inline std::optional<GpuMode> parseGpuMode(std::wstring_view value) {
    if (value == L"full") return GpuMode::full;
    if (value == L"apps") return GpuMode::apps;
    if (value == L"services") return GpuMode::services;
    return {};
}
inline const char* gpuModeName(GpuMode mode) {
    switch (mode) {
        case GpuMode::full: return "full";
        case GpuMode::apps: return "apps";
        case GpuMode::services: return "services";
    }
    return nullptr;
}
inline bool useCpuCompositor(GpuMode mode, bool available) {
    return !available || mode != GpuMode::full || cpuCompositorRequested();
}

// Per lsd image, never a source for guest file or index lookups. Reopening
// one bundle must not consume the space for later first-open timestamps.
class ManifestSamples {
    std::set<std::string> paths;
public:
    static constexpr size_t limit = 2048;
    bool first(const std::string& path) {
        if (full() || path.size() > 1024 ||
            !((path.starts_with("/Applications/") && path.ends_with(".app/Info.plist")) ||
              (path.starts_with("/System/Library/ExtensionKit/") && path.ends_with(".appex/Info.plist"))) ||
            path.find_first_of("\r\n") != std::string::npos) return false;
        return paths.insert(path).second;
    }
    bool full() const { return paths.size() == limit; }
    bool recordAndContinue(const std::string& path) noexcept {
        try {
            if (first(path)) {
                std::fprintf(stderr, "metric-plist tick=%llu path=%s\n",
                             (unsigned long long)idroid::commpage::absolute_time(), path.c_str());
                if (full()) std::fprintf(stderr, "metric-plist limit-reached\n");
            }
            return !full();
        } catch (const std::bad_alloc&) {
            // The open already succeeded. Only stop the optional probe.
            std::fprintf(stderr, "metric-plist allocation-failed\n");
            return false;
        }
    }
};

// Keep the emulation thread responsive while a large boot is translating
// many daemons at once. This scope ends before exec can reuse the thread.
enum class BootRole { ordinary, display, launchd, launchServices, installer, indexProvider, biome, ipcProvider };

// main.cpp has already verified the system application against the firmware
// profile and the pinned image. Never promote a daemon or a standalone app
// just because it requests a foreground role.
inline BootRole applicationBootRole(const Mounts& paths) {
    if (paths.systemApplication && paths.foregroundApplication && !paths.systemService &&
        paths.systemParent == 1 && paths.credentials.uid == 501 && paths.credentials.gid == 501 &&
        !paths.signing.serviceProxy && (paths.signing.flags & codesign::bootStatusPlatform))
        return BootRole::display;
    return BootRole::ordinary;
}

inline bool containerManager(std::string_view path, const Mounts::Signing& signing,
                             const Mounts::Credentials& credentials) {
    constexpr auto trusted = codesign::bootStatusPlatform | codesign::bootStatusSigned | codesign::bootStatusValid;
    return !credentials.uid && !credentials.gid && !signing.serviceProxy && (signing.flags & trusted) == trusted &&
           ((path == "/usr/libexec/containermanagerd" && signing.identifier == "com.apple.containermanagerd") ||
            (path == "/usr/libexec/containermanagerd_system" &&
             signing.identifier == "com.apple.containermanagerd_system"));
}

inline BootRole expandedServiceRole(std::string_view path, const Mounts::Signing& signing,
                                     const Mounts::Credentials& credentials, bool headroom = false) {
    if (signing.serviceProxy || !(signing.flags & codesign::bootStatusPlatform) ||
        credentials.uid != credentials.gid) return BootRole::ordinary;
    if (path == "/usr/libexec/lsd" && signing.identifier == "com.apple.lsd" && credentials.uid == 501)
        return BootRole::launchServices;
    if (path == "/usr/libexec/installd" && signing.identifier == "com.apple.installd" && credentials.uid == 33)
        return BootRole::installer;
    // Both indexers synchronously query these services during initial
    // registration. Match the signed image after xpcproxy has exec'd.
    constexpr auto trusted = codesign::bootStatusSigned | codesign::bootStatusValid;
    // Registration needs device properties and the active user. Container
    // and installation lookups also wait for usermanagerd before replying.
    if (headroom && (signing.flags & trusted) == trusted &&
        ((credentials.uid == 501 && path == "/usr/libexec/MobileGestaltHelper" &&
          signing.identifier == "com.apple.MobileGestaltHelper") ||
         (!credentials.uid && path == "/usr/libexec/usermanagerd" && signing.identifier == "com.apple.usermanagerd")))
        return BootRole::indexProvider;
    // Full notification and logging queues block unrelated services during
    // boot. Give their verified receivers the existing provider time slice.
    if ((signing.flags & trusted) == trusted &&
        ((!credentials.uid && path == "/usr/sbin/notifyd" && signing.identifier == "com.apple.notifyd") ||
         (credentials.uid == 272 && path == "/usr/libexec/logd" && signing.identifier == "com.apple.logd")))
        return BootRole::ipcProvider;
    // BackBoard waits for the mobile Biome endpoint before replying to
    // SpringBoard. Keep normal daemon polling and reclamation for this worker.
    if (credentials.uid == 501 && (signing.flags & trusted) == trusted &&
        path == "/System/Library/PrivateFrameworks/BiomeStreams.framework/Support/biomed" &&
        signing.identifier == "com.apple.biomed") return BootRole::biome;
    // LaunchServices waits for the icon service to initialize before
    // asking installd for the application inventory.
    if (credentials.uid == 276 && (signing.flags & trusted) == trusted &&
        path == "/System/Library/CoreServices/iconservicesagent" &&
        signing.identifier == "com.apple.iconservicesagent") return BootRole::indexProvider;
    if (containerManager(path, signing, credentials) ||
        (!credentials.uid && (signing.flags & trusted) == trusted &&
         path == "/usr/sbin/cfprefsd" && signing.identifier == "com.apple.cfprefsd"))
        return BootRole::indexProvider;
    return BootRole::ordinary;
}

// Called after service launch policy checks, before installing the new
// credentials. Only the two indexers get their normal priority during exec.
inline BootRole indexExecRole(const Mounts& target, const Mounts::Credentials& credentials,
                              size_t slots, bool phoneProfile) {
    if (slots <= 64 || !phoneProfile || !target.systemMode() || !target.systemService ||
        target.systemParent != 1) return BootRole::ordinary;
    auto role = expandedServiceRole(target.executableName, target.signing, credentials);
    return role == BootRole::installer || role == BootRole::launchServices ? role : BootRole::ordinary;
}

// This optional placement was measured on an unrestricted eight-logical-CPU
// x64 host. Respect a caller's process or thread affinity and other topologies.
inline bool bootCpuHeadroom() {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"IUWP_BOOT_CPU_HEADROOM", value, 2) == 1 && value[0] == L'1';
}

class BootCpuPlacement {
    DWORD_PTR saved = 0;
public:
    static bool available() {
#if defined(_M_X64) || defined(__x86_64__)
        DWORD_PTR process = 0, system = 0;
        GROUP_AFFINITY thread{};
        return GetProcessAffinityMask(GetCurrentProcess(), &process, &system) &&
               GetThreadGroupAffinity(GetCurrentThread(), &thread) &&
               process == 0xff && system == process && thread.Mask == process && thread.Group == 0;
#else
        return false;
#endif
    }
    BootCpuPlacement(bool enabled, BootRole role, bool proxy, bool trace) {
        if (!enabled || role != BootRole::ordinary || proxy || !available()) return;
        // Keep one logical CPU available to Windows, IPC and synchronous
        // providers. Leave the process mask and guest priority policy alone.
        saved = SetThreadAffinityMask(GetCurrentThread(), 0xfe);
        if (trace) std::fprintf(stderr, "boot-cpu-headroom applied=%d\n", int(saved != 0));
    }
    BootCpuPlacement(const BootCpuPlacement&) = delete;
    BootCpuPlacement& operator=(const BootCpuPlacement&) = delete;
    ~BootCpuPlacement() {
        if (saved) SetThreadAffinityMask(GetCurrentThread(), saved);
    }
};

class BootThreadPriority {
    bool raised = false;
public:
    BootThreadPriority(BootRole role, bool trace) {
        if (role == BootRole::ordinary || GetPriorityClass(GetCurrentProcess()) != NORMAL_PRIORITY_CLASS ||
            GetThreadPriority(GetCurrentThread()) != THREAD_PRIORITY_NORMAL) return;
        raised = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL) != FALSE;
        if (trace) std::fprintf(stderr, "boot-%s-thread raised=%u\n",
                                role == BootRole::launchd ? "launchd" :
                                role == BootRole::launchServices ? "lsd" :
                                role == BootRole::installer ? "installd" :
                                role == BootRole::biome ? "biomed" :
                                role == BootRole::ipcProvider ? "ipc-provider" :
                                role == BootRole::indexProvider ? "index-provider" : "display", unsigned(raised));
    }
    BootThreadPriority(const BootThreadPriority&) = delete;
    BootThreadPriority& operator=(const BootThreadPriority&) = delete;
    bool isRaised() const { return raised; }
    ~BootThreadPriority() {
        if (raised) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    }
};

// A large boot can have over a hundred separate translators. Let Windows
// reclaim cold pages from an idle daemon without changing its guest mappings,
// memory ledger, priority or lifetime. Never act on another process.
struct IdleWorkingSet {
    using Clock = std::chrono::steady_clock;
    Clock::time_point nextSample{}, nextTrim{};
    uint64_t previousTicks = 0, previousRpcActivity = 0;
    bool sampled = false, presented = false;
    BootRole role = BootRole::ordinary;

    bool idle(Clock::time_point now, uint64_t ticks, uint64_t rpcActivity = 0) {
        // Index construction alternates short CPU bursts with synchronous
        // container calls. Do not empty the translator's working set between
        // calls. A stalled peer still permits reclamation on the next sample.
        const bool progress = std::exchange(previousRpcActivity, rpcActivity) != rpcActivity;
        const bool indexing = role == BootRole::launchServices || role == BootRole::installer;
        // A compositor waiting on the GPU can use little CPU even during
        // continuous interaction. Only an interval without a published
        // frame can be a candidate for an explicit working-set trim.
        const bool quiet = !std::exchange(presented, false) && sampled && !(indexing && progress) &&
                           ticks >= previousTicks && ticks - previousTicks < 2'000'000;
        previousTicks = ticks; // kernel + user CPU in 100 ns units
        sampled = true;
        nextSample = now + std::chrono::seconds(2);
        return quiet && now >= nextTrim;
    }
    static bool underPressure(uint64_t available, uint64_t total, uint64_t resident,
                              bool critical = false, bool expanded = false) {
        // Display and application database RPCs can arrive throughout startup. Short waits between
        // requests do not justify evicting these workers' translation caches
        // while other daemons can yield pages. Retain the low-memory fallback.
        const auto threshold = (critical ? 4ull : 11ull) << 30;
        // A full service cold boot can have hundreds of small idle
        // translators. Reclaim those only under sustained host pressure.
        const auto floor = expanded && !critical && available < (8ull << 30) ? 40ull : 80ull;
        return available < std::min<uint64_t>(total / 3, threshold) && resident > (floor << 20);
    }
    // A provider can be CPU-quiet between synchronous directory operations
    // while still serving the application scan. Use only the previous sample
    // interval, and allow the normal critical-worker low-memory fallback.
    uint64_t previousRequests = 0;
    bool criticalForSample(uint64_t requests) {
        auto last = std::exchange(previousRequests, requests);
        if (role == BootRole::indexProvider || role == BootRole::ipcProvider) return requests > last;
        return role != BootRole::ordinary && role != BootRole::biome;
    }
    void onWait(Clock::time_point now, bool trace, bool expanded, uint64_t requests, uint64_t rpcActivity) {
        if (now < nextSample) return;
        nextSample = now + std::chrono::seconds(2);
        FILETIME birth, exit, kernel, user;
        auto self = GetCurrentProcess();
        if (!GetProcessTimes(self, &birth, &exit, &kernel, &user)) return;
        auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        const bool critical = criticalForSample(requests);
        if (!idle(now, ticks(kernel) + ticks(user), rpcActivity)) return;
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof memory;
        PROCESS_MEMORY_COUNTERS usage{};
        if (!GlobalMemoryStatusEx(&memory) || !GetProcessMemoryInfo(self, &usage, sizeof usage) ||
            !underPressure(memory.ullAvailPhys, memory.ullTotalPhys, usage.WorkingSetSize,
                           critical, expanded)) return;
        nextTrim = now + std::chrono::seconds(30);
        if (SetProcessWorkingSetSize(self, SIZE_T(-1), SIZE_T(-1)) && trace)
            std::fprintf(stderr, "\nboot-idle-trim resident-mib=%llu available-mib=%llu\n",
                         (unsigned long long)(usage.WorkingSetSize >> 20), memory.ullAvailPhys >> 20);
    }
};

struct CloseHandleOnExit {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;
struct UnmapOnExit {
    void operator()(const void* view) const { UnmapViewOfFile(view); }
};
using View = std::unique_ptr<const void, UnmapOnExit>;

// XNU kern_sysctl.c uses 48 bytes and a write-once rule for these strings.
// Each boot has its own mapping. Only the init runtime publishes a value.
struct BootString {
    static constexpr size_t capacity = 48;
    LONG length = 0;
    std::array<uint8_t, capacity> value{};

    Bytes read() {
        static constexpr uint8_t empty{};
        auto used = InterlockedCompareExchange(&length, 0, 0);
        return used ? Bytes(value).first(size_t(used)) : Bytes(&empty, 1);
    }

    void publish(Bytes text) {
        if (text.size() <= 1) return;
        std::copy(text.begin(), text.end(), value.begin());
        InterlockedExchange(&length, LONG(text.size()));
    }
};

struct BootSession {
    std::array<uint8_t, 4> salt{};
    std::array<char, 37> uuid{};

    static BootSession create() {
        BootSession session;
        uint8_t bytes[16];
        if (!randomBytes(session.salt.data(), session.salt.size()) || !randomBytes(bytes, sizeof bytes))
            throw std::runtime_error("cannot initialize boot session");
        bytes[6] = (bytes[6] & 15) | 0x40;
        bytes[8] = (bytes[8] & 63) | 0x80;
        size_t pos = 0;
        constexpr char hex[] = "0123456789ABCDEF";
        for (size_t i = 0; i < sizeof bytes; ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) session.uuid[pos++] = '-';
            session.uuid[pos++] = hex[bytes[i] >> 4];
            session.uuid[pos++] = hex[bytes[i] & 15];
        }
        return session;
    }
};

inline thread_local bool bufferedWorkerTrace = false;

// Path classification only selects the ABI. The image and its container
// are authenticated separately before launch and again in the worker.
inline void classifySystemLaunch(spawn_abi::Policy& policy, std::string_view path) {
    policy.backgroundScene = policy.systemApplication() && path == codesign::spotlightPath;
    auto provider = codesign::systemExtension(path);
    policy.systemExtension = provider && policy.systemService() && !policy.replace &&
        !policy.crashBehavior && !policy.taskSecurity &&
        policy.processType == (provider->nonUi ? spawn_abi::appNonUi : spawn_abi::appDefault);
}

inline bool validSystemLaunchRole(std::string_view path, bool extension, bool foreground, uint32_t role) {
    if (extension) {
        auto provider = codesign::systemExtension(path);
        if (!provider) return false;
        if (provider->nonUi) return !foreground && role == spawn_abi::nonUiRole;
    } else if (path == codesign::spotlightPath) {
        return !foreground && spawn_abi::backgroundSceneRole(role);
    }
    return foreground && role <= spawn_abi::uiFocal;
}

struct Startup {
    Display display{};
    KinfoProc64 initInfo{};
    idroid::commpage::BootClock clock{};
    Mounts::Membership membership{};
    Mounts::Credentials credentials{};
    Mounts::Login login{};
    Mounts::FileLimits fileLimits{};
    uint32_t creationMask = 0022;
    uint32_t posixCredentials = 0, foregroundApplication = 0, portHardLimit = 0;
    uint32_t launchPersona = 0;
    uint32_t registeredBootstrap = 0, nanoAllocator = 0, systemService = 0, systemApplication = 0;
    uint32_t systemApplicationMetadata = 0;
    uint32_t pid, parent, group, session, auditVersion;
    uint32_t parentVersion = 0;
    uint64_t parentUniqueId = 0, processUniqueId = 0;
    uint32_t arguments, environment, systemEnvironment = 0, textBytes, timeout, descriptorCount, signalMask;
    uint32_t bootstrapName = 0, trustBytes = 0;
    uint32_t secondaryBootstrap = 0;
    uint32_t applicationChild = 0, networkMode = 0, interactive = 0, supervised = 0, traceBootIpc = 0;
    uint64_t pidMapping = 0, identityMapping = 0, panelMapping = 0, panelWake = 0;
    uint64_t fileWake = 0, persistWake = 0;
    gpu::Handles graphics{};
    GpuMode gpuMode = GpuMode::full;
    uint32_t cpuCompositor = 0;
    uint64_t entryMapping = 0;
    uint32_t entryLength = 0, entryProtection = 0;
    uint64_t instructions, bootstrapInput = 0, bootstrapOutput = 0, executable = 0, trustMapping = 0;
    uint64_t bootstrapWake = 0, firmwareMapping = 0, nativeMapping = 0;
    std::array<uint64_t, 2> nativePeers{};
    uint32_t nativeProducer = 0; // One-based, zero for ordinary readers.
    uint32_t restoreEntryPriority = 0, privateWorkerTrace = 0;
};

// The caller owns the suspended thread. Only boost a normal worker until
// it has entered the host, before any guest code or image loading runs.
inline bool raiseEntryPriority(HANDLE worker, HANDLE thread) {
    return GetPriorityClass(worker) == NORMAL_PRIORITY_CLASS &&
           GetThreadPriority(thread) == THREAD_PRIORITY_NORMAL &&
           SetThreadPriority(thread, THREAD_PRIORITY_ABOVE_NORMAL);
}
inline bool restoreEntryPriority() {
    return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL) != FALSE;
}
inline constexpr size_t maxText = 128 * 1024, maxStrings = 1024;
inline constexpr auto childIdentity = UINT32_MAX;
inline constexpr auto maxStartup = sizeof(Startup) + maxBootDescriptors * sizeof(BootDescriptor) + maxText;

inline void mergeSystemEnvironment(std::vector<std::string>& env, const std::vector<std::string>& systemEnv) {
    for (const auto& entry : systemEnv) {
        auto pos = entry.find('=');
        if (!pos || pos == std::string::npos) continue;
        std::string_view key(entry.data(), pos);
        bool exists = std::any_of(env.begin(), env.end(), [&](std::string_view item) {
            return item.size() > key.size() && item[key.size()] == '=' && item.compare(0, key.size(), key) == 0;
        });
        if (!exists) env.push_back(entry);
    }
}

// 24C69's two-pass luminance reduction uses serial compute. Keep render
// fallbacks for tile shaders, blur and imageblock kernels. Honor overrides.
inline void applySystemMetalCapabilities(Mounts& paths) {
    if (paths.metalBundle.empty() || paths.systemParent != 1 ||
        paths.signing.serviceProxy || !(paths.signing.flags & codesign::bootStatusPlatform)) return;
    if (paths.systemApplication) {
        // The verified scene hosts also use RenderBox offscreen textures
        // unsupported by this bridge. Only move that drawing to software.
        const auto* app = codesign::systemApplication(paths.executableName);
        if (app && app->widgetRenderer && paths.signing.identifier == app->identifier &&
            paths.signing.cdHash == app->hash)
            mergeSystemEnvironment(paths.environment, {"RB_DISABLE_GPU=1"});
        return;
    }
    if (!paths.systemService) return;
    if (paths.executableName == "/usr/libexec/backboardd") {
        mergeSystemEnvironment(paths.environment, {
            "CA_DISABLE_TILE_SHADERS=1",
            "CA_DISABLE_COMPUTE_DOWNSAMPLE_BLUR=1", "CA_DISABLE_COMPUTE_COPY_BASE_MIP=1",
            "CA_DISABLE_COMPUTE_CLASSIC_VAR_BLUR=1", "CA_DISABLE_COMPUTE_BLUR=1",
            "CA_DISABLE_BACKDROP_COMPUTE=1",
        });
    } else if (paths.executableName == "/System/Library/CoreServices/iconservicesagent" &&
               paths.signing.identifier == "com.apple.iconservicesagent") {
        // RenderBox's half-float IOSurface targets cannot be attached to
        // the BGRA-only GPU bridge. Leave compositing on the GPU.
        mergeSystemEnvironment(paths.environment, {"RB_DISABLE_GPU=1"});
    }
}

inline uint64_t makeProcessUniqueId() {
    uint64_t id;
    if (!randomBytes(&id, sizeof id) || !id) throw std::runtime_error("cannot initialize process identifier");
    return id;
}

inline Result mountedExecutable(const std::filesystem::path& root, std::string_view guest,
                                std::filesystem::path& target) {
    using namespace idroid::darwin;
    if (guest.empty() || guest.front() != '/') return {EINVAL_, true};
    std::wstring extended;
    if (auto error = Mounts::resolve(root, guest.substr(1), extended)) return {error, true};
    auto relative = guest.substr(1);
    auto utf8 = std::u8string_view(reinterpret_cast<const char8_t*>(relative.data()), relative.size());
    target = root / std::filesystem::path(utf8);
    return {0};
}

inline Result executable(const std::filesystem::path& root, std::string_view guest,
                         std::filesystem::path& target) {
    // Only redirect the file lookup. The original guest path and argv travel
    // separately to the new image, including when launchd invokes a link.
    return mountedExecutable(root, Mounts::systemImagePath(guest), target);
}

inline Result applicationExecutable(const std::filesystem::path& bundle, std::string_view guest,
                                    std::filesystem::path& target) {
    if (!guest.starts_with(Mounts::app)) return {idroid::darwin::EACCES_, true};
    return mountedExecutable(bundle, guest.substr(Mounts::app.size() - 1), target);
}

inline Result verifyContainerMetadata(const std::filesystem::path& dataRoot, std::string_view container,
                                      std::string_view identifier, std::string_view bundleUuid,
                                      ContainerKind kind = ContainerKind::application) {
    using namespace idroid::darwin;
    if (dataRoot.empty() || identifier.empty()) return {EINVAL_, true};
    if (!container.starts_with(Mounts::systemDataRoot) ||
        container.size() <= Mounts::systemDataRoot.size() ||
        container[Mounts::systemDataRoot.size()] != '/') return {EINVAL_, true};
    std::string relative(container.substr(Mounts::systemDataRoot.size()));
    relative += "/.com.apple.mobile_container_manager.metadata.plist";
    std::filesystem::path target;
    if (auto resolved = mountedExecutable(dataRoot, relative, target); resolved.error) return resolved;
    inbox::Entry input;
    if (!openMountedImage(target, input)) return {ENOENT_, true};
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(input.handle, &size) || size.QuadPart <= 0 || size.QuadPart > 65536)
        return {EINVAL_, true};
    auto bytes = readMountedImage(input);
    if (bytes.size() != size_t(size.QuadPart) || !matchesApplicationContainer(bytes, identifier, bundleUuid, kind))
        return {EACCES_, true};
    return {0};
}

// A WebKit service in Safari's PID domain can inherit the app environment.
// The inherited directory never becomes the service's container. Validate
// the source and scope the environment to the separately checked MAC target.
inline bool preparePluginHome(std::vector<std::string>& env, std::string_view container, bool trace = false,
                              std::string_view guest = {}, const std::filesystem::path& dataRoot = {}) {
    if (!mobile::pluginContainer(container)) return false;
    std::string* home = nullptr;
    bool scoped = false;
    std::string inherited;
    for (auto& item : env) {
        std::string_view value(item);
        if (!value.starts_with("HOME=")) continue;
        if (home) {
            if (trace) std::fprintf(stderr, " plugin-home-source=duplicate");
            return false;
        }
        home = &item;
        value.remove_prefix(5);
        if (value.ends_with('/')) value.remove_suffix(1);
        scoped = value == container || value == container.substr(sizeof("/private") - 1);
        if (scoped || value == "/var/mobile" || value == "/private/var/mobile") continue;
        const auto* extension = codesign::systemExtension(guest);
        if (!extension || extension->cryptexBundle.empty()) return false;
        inherited = value.starts_with("/var/") ? "/private" + std::string(value) : std::string(value);
        if (!mobile::applicationContainer(inherited)) {
            if (trace) std::fprintf(stderr, " plugin-home-source=%s",
                                    mobile::pluginContainer(inherited) ? "other-plugin" : "other");
            return false;
        }
        if (verifyContainerMetadata(dataRoot, inherited, "com.apple.mobilesafari", {}).error) {
            if (trace) std::fprintf(stderr, " plugin-home-source=other-app");
            return false;
        }
    }
    if (!inherited.empty()) {
        for (auto key : {std::string_view("TMPDIR="), std::string_view("CFFIXED_USER_HOME=")}) {
            bool seen = false;
            const bool tmp = key == "TMPDIR=";
            for (auto& item : env) {
                if (!item.starts_with(key)) continue;
                if (seen) return false;
                seen = true;
                auto value = std::string_view(item).substr(key.size());
                if (value.ends_with('/')) value.remove_suffix(1);
                if (tmp) {
                    if (!value.ends_with("/tmp")) return false;
                    value.remove_suffix(4);
                }
                if (value != inherited && value != std::string_view(inherited).substr(8) &&
                    value != container && value != container.substr(8)) return false;
                item = std::string(key) + std::string(container) + (tmp ? "/tmp/" : "");
            }
        }
    }
    if (trace) std::fprintf(stderr, " plugin-home=%s", !home ? "missing" : scoped ? "plugin" :
                           inherited.empty() ? "mobile" : "safari");
    if (!home) env.push_back("HOME=" + std::string(container));
    else if (!scoped) *home = "HOME=" + std::string(container);
    else if (home->ends_with('/')) home->pop_back();
    return true;
}

inline Result verifyPluginContainer(const std::filesystem::path& dataRoot, std::string_view container,
                                    std::string_view identifier, const std::vector<std::string>& env,
                                    bool trace = false) {
    if (!mobile::pluginContainer(container)) return {idroid::darwin::EINVAL_, true};
    bool home = false;
    for (std::string_view value : env) {
        if (!value.starts_with("HOME=")) continue;
        value.remove_prefix(5);
        if (home || (value != container && value != container.substr(sizeof("/private") - 1)))
            return {idroid::darwin::EACCES_, true};
        home = true;
    }
    if (!home) return {idroid::darwin::EACCES_, true};
    auto result = verifyContainerMetadata(dataRoot, container, identifier, {}, ContainerKind::plugin);
    if (trace) std::fprintf(stderr, " plugin-metadata=%llu", (unsigned long long)result.value);
    return result;
}

inline Result verifyApplicationContainerMetadata(const std::filesystem::path& dataRoot,
                                                 std::string_view container, std::string_view identifier) {
    if (!spawn_abi::applicationContainer(container)) return {idroid::darwin::EINVAL_, true};
    return verifyContainerMetadata(dataRoot, container, identifier, {});
}

// An installed widget shares the owning bundle's MCM record, never its
// private data record. Ordinary spawn and foreground exec cannot select it.
inline Result systemExecutable(const std::filesystem::path& root, const std::filesystem::path& dataRoot,
                               std::string_view guest, bool foregroundApp, std::filesystem::path& target,
                               bool proxyWidget = false) {
    const auto* widget = codesign::widgetExtension(guest);
    if (proxyWidget && (foregroundApp || !widget)) return {idroid::darwin::EACCES_, true};
    if (!guest.starts_with(codesign::bundleRoot)) return executable(root, guest, target);
    const auto* app = codesign::systemApplication(guest);
    if (!proxyWidget && (!foregroundApp || !app || app->category != 16)) return {idroid::darwin::EACCES_, true};
    const auto uuid = codesign::bundleUuid(guest);
    const auto dir = guest.substr(0, codesign::bundleRoot.size() + uuid.size());
    auto checked = verifyContainerMetadata(dataRoot, dir, proxyWidget ? widget->owner : app->identifier, uuid);
    if (checked.error) return checked;
    return mountedExecutable(dataRoot, guest.substr(Mounts::systemDataRoot.size()), target);
}

inline bool matchesInstalledImage(Bytes image, std::string_view sha256) {
    std::array<uint8_t, 32> digest{};
    if (sha256.size() != digest.size() * 2 || BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
        const_cast<PUCHAR>(image.data()), ULONG(image.size()), digest.data(), ULONG(digest.size())) < 0) return false;
    constexpr std::string_view hex = "0123456789abcdef";
    for (size_t i = 0; i < digest.size(); ++i)
        if (sha256[i * 2] != hex[digest[i] >> 4] || sha256[i * 2 + 1] != hex[digest[i] & 15]) return false;
    return true;
}

inline Handle duplicate(HANDLE original) {
    HANDLE copy = nullptr;
    if (!original || original == INVALID_HANDLE_VALUE ||
        !DuplicateHandle(GetCurrentProcess(), original, GetCurrentProcess(), &copy, 0,
                         TRUE, DUPLICATE_SAME_ACCESS)) return {};
    return Handle(copy);
}

enum class SigningQuery : uint32_t { status = 0, cdHash = 5, identifier = 11, teamId = 14, derEntitlements = 16 };

// Use the same ARM64 ABI for the process's own answer and the parent's
// snapshot. The snapshot follows the executable across a successful exec.
inline ProcShortInfo shortInfo(uint32_t pid, uint32_t parent, uint32_t group, uint32_t session,
                               std::string_view path, const Mounts::Credentials& credentials) {
    const auto uid = credentials.uid, gid = credentials.gid;
    ProcShortInfo info{pid, parent, group, 2, {}, 0x10u | (session == pid ? 0x20u : 0u),
                       {uid, gid, uid, gid, uid, gid}};
    if (auto slash = path.find_last_of("/\\"); slash != path.npos) path.remove_prefix(slash + 1);
    path.copy(info.command.data(), info.command.size() - 1);
    return info;
}

struct ProcessImage {
    std::array<uint8_t, 16> uuid{};
    std::array<char, 32> name{};

    static ProcessImage from(const std::array<uint8_t, 16>& uuid, std::string_view path) {
        ProcessImage image{uuid};
        if (auto pos = path.find_last_of("/\\"); pos != path.npos) path.remove_prefix(pos + 1);
        path.copy(image.name.data(), image.name.size() - 1);
        return image;
    }
};

// launchd often starts the same small executable with different arguments.
// Only memoize immutable image facts. Reopen and compare the entire selected
// slice on every spawn. Credential, persona and launch policy checks stay live.
class ServiceImageCache {
public:
    struct Inspection {
        ProcessImage image;
        bool signedImage;
        codesign::BootSigning signing;
    };
private:
    struct Entry {
        std::shared_ptr<const codesign::BootTrust> trust;
        std::string path;
        std::vector<uint8_t> bytes;
        Inspection result;
    };
    std::unique_ptr<Entry> last;
    mutations::MountRoots roots;
public:
    // The firmware mount belongs to this boot table. Keep only its validated
    // host ancestry open. Every guest component and the executable itself
    // are reopened relative to that root, including on an inspection hit.
    Result openSystem(const std::filesystem::path& root, const std::filesystem::path& dataRoot,
                      std::string_view guest, bool foregroundApp, bool service, inbox::Entry& program) {
        using namespace idroid::darwin;
        const auto image = Mounts::systemImagePath(guest);
        if (service && !foregroundApp && !guest.starts_with(codesign::bundleRoot) &&
            image.starts_with('/') && !root.relative_path().empty() && image.size() <= idroid::path::kMax) {
            mutations::Path path;
            int error = path.resolve(root, image.substr(1), &roots);
            if (!error) {
                BY_HANDLE_FILE_INFORMATION info{};
                error = mutations::open(path.parent, path.leaf, GENERIC_READ, FILE_OPEN,
                    FILE_NON_DIRECTORY_FILE, FILE_SHARE_READ, program.handle, info);
            }
            if (!error) return {0};
            // Preserve the loader's distinction between malformed paths,
            // reparse points and an unavailable executable. Never retry an
            // unsuccessful handle open through the absolute path.
            std::wstring unused;
            if (error == ELOOP_) return {ELOOP_, true};
            if (auto invalid = Mounts::resolve(root, image.substr(1), unused)) return {invalid, true};
            return {ENOENT_, true};
        }
        std::filesystem::path target;
        if (auto resolved = systemExecutable(root, dataRoot, guest, foregroundApp, target);
            resolved.error) return resolved;
        if (!openMountedImage(target, program)) return {ENOENT_, true};
        return {0};
    }

    Inspection inspect(const std::vector<uint8_t>& file, LoadMode mode,
                       const std::shared_ptr<const codesign::BootTrust>& trust,
                       std::string_view guest, const std::filesystem::path& root, bool service) {
        // Extension verification can also depend on an external bundle.
        const bool eligible = service && mode == LoadMode::dynamic && trust &&
                              file.size() <= (1u << 20) && !codesign::systemExtension(guest);
        if (eligible && last && last->trust == trust && last->path == guest && last->bytes == file)
            return last->result;
        auto image = parse(file, mode);
        Inspection result{ProcessImage::from(image.uuid, guest), image.hasCodeSignature,
                          codesign::bootSigning(image, file, trust.get(), guest, root)};
        if (eligible && result.signing.allowsSystemService(1)) {
            last = std::make_unique<Entry>(Entry{trust, std::string(guest), file, result});
        }
        return result;
    }
};

struct QueryIdentity {
    uint32_t flags = 0, identifierBytes = 0;
    std::string identifier;
    uint32_t derEntitlementsError = idroid::darwin::EINVAL_;
    std::vector<uint8_t> derEntitlements{};
    uint32_t auditVersion = 0;
    ProcShortInfo info{};
    uint32_t launchPersona = 0;
    codesign::CdHash cdHash{};

    Mounts::Signing::TeamId teamId{};
    ProcessImage image{};

    Result selectTeamId(uint64_t capacity) {
        using namespace idroid::darwin;
        if (capacity < 8) return {ERANGE_, true};
        if (!(flags & codesign::bootStatusValid)) return {EINVAL_, true};
        auto end = std::find(teamId.begin(), teamId.end(), char{});
        if (end == teamId.end()) return {ENOTSUP_, true};
        if (end == teamId.begin()) return {ENOENT_, true};
        identifier.assign(teamId.begin(), end);
        identifierBytes = uint32_t(identifier.size());
        return {0};
    }

    static QueryIdentity from(const Mounts::Signing& signing, SigningQuery query, uint32_t version) {
        return {signing.flags, uint32_t(signing.identifier.size()),
            query == SigningQuery::identifier ? signing.identifier : std::string{},
            signing.derEntitlementsError,
            query == SigningQuery::derEntitlements ? signing.derEntitlements : std::vector<uint8_t>{},
            version, {}, 0, signing.cdHash, signing.teamId};
    }
};

// XNU proc_pidinfo / proc_pidpathinfo: accept one to four MAXPATHLENs,
// and zero-fill the entire caller buffer only after matching the pidversion.
struct PidPath {
    static constexpr size_t capacity = 4096;
    static bool valid(std::string_view path) {
        return path.starts_with('/') && path.size() < capacity &&
               path.find('\0') == path.npos && path.find('\\') == path.npos;
    }
    static Result write(uint64_t length, uint64_t requested, uint32_t version,
                        std::string_view path, auto copy) {
        using namespace idroid::darwin;
        if (length < 1024) return {ENOMEM_, true};
        if (length > capacity) return {EOVERFLOW_, true};
        if (!version || requested != version || !valid(path)) return {ESRCH_, true};
        if (path.size() >= length) return {ENAMETOOLONG_, true};
        std::array<char, capacity> bytes{};
        path.copy(bytes.data(), path.size());
        return copy(bytes.data(), length) ? Result{0} : Result{EFAULT_, true};
    }
};

// Private host-to-host projection of the verified image. Neither a path
// reopened on demand nor a guest-provided blob is a signing authority.
struct PeerImage {
    static constexpr size_t maxIdentifier = 32 * 1024;
    struct Header {
        uint32_t pid, version, flags, identifierSize, derError, derSize, launchPersona, pathSize;
        codesign::CdHash cdHash;
        Mounts::Signing::TeamId teamId;
        ProcBsdInfo bsd;
    };
    static std::vector<uint8_t> encode(const Mounts::Signing& signing, uint32_t pid, uint32_t version,
                                       uint32_t launchPersona = 0, std::string_view path = {},
                                       const ProcBsdInfo& bsd = {}) {
        if (!path.empty() && !PidPath::valid(path)) return {};
        if (pid <= 1 || !version || !(signing.flags & codesign::bootStatusPlatform) ||
            signing.serviceProxy || signing.identifier.size() > maxIdentifier ||
            signing.derEntitlements.size() > Mounts::Signing::maxDerEntitlements) return {};
        // Never displace signing evidence to fit optional path metadata.
        if (sizeof(Header) + signing.identifier.size() + signing.derEntitlements.size() + path.size() >
            SessionIpc::maxPeerImage) path = {};
        Header header{pid, version, signing.flags, uint32_t(signing.identifier.size()),
                      signing.derEntitlementsError, uint32_t(signing.derEntitlements.size()), launchPersona,
                      uint32_t(path.size()), signing.cdHash, signing.teamId, bsd};
        std::vector<uint8_t> data(sizeof header + header.identifierSize + header.pathSize + header.derSize);
        std::memcpy(data.data(), &header, sizeof header);
        auto next = std::ranges::copy(signing.identifier, data.begin() + sizeof header).out;
        next = std::ranges::copy(path, next).out;
        std::ranges::copy(signing.derEntitlements, next);
        return data;
    }
    static bool decode(Bytes data, uint32_t pid, uint32_t version, SigningQuery query, QueryIdentity& identity,
                       std::string* path = nullptr) {
        Header h{};
        if (data.size() < sizeof h) return false;
        std::memcpy(&h, data.data(), sizeof h);
        if (pid <= 1 || !version || h.pid != pid || h.version != version ||
            !(h.flags & codesign::bootStatusPlatform) || h.identifierSize > maxIdentifier ||
            h.derSize > Mounts::Signing::maxDerEntitlements ||
            h.pathSize >= PidPath::capacity || data.size() != sizeof h + h.identifierSize + h.pathSize + h.derSize)
            return false;
        std::string_view executable(reinterpret_cast<const char*>(data.data() + sizeof h + h.identifierSize), h.pathSize);
        if (!executable.empty() && !PidPath::valid(executable)) return false;
        if (path) path->assign(executable);
        identity = {h.flags, h.identifierSize, {}, h.derError, {}, h.version};
        identity.launchPersona = h.launchPersona;
        identity.cdHash = h.cdHash;
        if (query == SigningQuery::teamId) identity.teamId = h.teamId;
        if (query == SigningQuery::identifier)
            identity.identifier.assign(reinterpret_cast<const char*>(data.data() + sizeof h), h.identifierSize);
        if (query == SigningQuery::derEntitlements)
            identity.derEntitlements.assign(data.end() - h.derSize, data.end());
        return true;
    }

    // Plain proc_pidinfo carries no audit version. Bind it to a live
    // sender or the broker's verified launch generation before copyout.
    static Result pidInfo(Bytes data, BootAudit peer, uint32_t uid, uint32_t gid,
                          uint32_t flavor, uint32_t capacity, auto copy) {
        using namespace idroid::darwin;
        if (uid && (uid != peer.uid || gid != peer.gid)) return {ESRCH_, true};
        QueryIdentity identity;
        std::string path;
        if (!decode(data, peer.pid, peer.version, SigningQuery::status, identity, &path))
            return {ESRCH_, true};
        if (flavor == 11) return PidPath::write(capacity, peer.version, identity.auditVersion, path, copy);
        if (flavor != 3 && flavor != 13) return {ENOTSUP_, true};
        Header h{};
        std::memcpy(&h, data.data(), sizeof h);
        const auto& bsd = h.bsd;
        if (bsd.pid != peer.pid || bsd.parentPid != 1 || bsd.status != 2 ||
            bsd.credentials.uid != peer.uid || bsd.credentials.gid != peer.gid)
            return {ESRCH_, true};
        if (flavor == 13) {
            if (capacity < sizeof(ProcShortInfo)) return {ENOMEM_, true};
            ProcShortInfo info{bsd.pid, bsd.parentPid, bsd.group, bsd.status, bsd.command, bsd.flags, bsd.credentials};
            return copy(&info, sizeof info) ? Result{sizeof info} : Result{EFAULT_, true};
        }
        if (capacity < sizeof bsd) return {ENOMEM_, true};
        return copy(&bsd, sizeof bsd) ? Result{sizeof bsd} : Result{EFAULT_, true};
    }
};

// The 24C69 appData policy uses com.apple.sandbox.container. SafariCore
// requests Safari's application data directory on behalf of TextInput.
// Only transfer the proof returned by the guest MCM; never change VFS rights.
struct KeyboardContainer {
    static constexpr std::string_view client = "/System/Library/TextInput/kbd";
    static constexpr std::string_view clientId = "com.apple.kbd";
    static constexpr std::string_view owner = "com.apple.mobilesafari";
    static constexpr std::string_view noFollow = "/.nofollow";
    uint32_t pid{}, version{};
    std::array<char, mobile::mobileContainers.size() + 36 + 1> path{};
    FILE_ID_INFO id{};
    int64_t created{};

    // MCM asks NSURL for _URLByInsertingResolveFlags:1 before handing
    // Swift's filesystem representation to the sandbox. Keep the flag out
    // of the stored path and enforce no-follow at both directory opens.
    bool setSubject(std::string_view subject) {
        if (subject.starts_with(noFollow)) subject.remove_prefix(noFollow.size());
        if (!mobile::applicationContainer(subject)) return false;
        subject.copy(path.data(), subject.size());
        path.back() = 0;
        return true;
    }

    static bool issuer(std::string_view path, const Mounts::Signing& signing, const Mounts::Credentials& user) {
        constexpr std::array<std::string_view, 1> keys{"com.apple.private.security.container-manager"};
        return path == "/usr/libexec/containermanagerd" && containerManager(path, signing, user) &&
               !signing.derEntitlementsError && codesign::booleanEntitlementsFromBlob(Bytes(signing.derEntitlements), keys)[0];
    }
    static bool entitled(std::string_view image, const auto& signing) {
        constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        if (image != client || signing.identifier != clientId || (signing.flags & required) != required ||
            signing.derEntitlementsError) return false;
        constexpr std::array<std::string_view, 2> keys{
            "com.apple.private.MobileContainerManager.otherIdLookup", "com.apple.private.security.storage.Safari"};
        const auto allowed = codesign::booleanEntitlementsFromBlob(Bytes(signing.derEntitlements), keys);
        return allowed[0] && allowed[1];
    }
    bool acceptsPeer(Bytes published) const {
        QueryIdentity identity, der;
        std::string image;
        if (!PeerImage::decode(published, pid, version, SigningQuery::identifier, identity, &image) ||
            !PeerImage::decode(published, pid, version, SigningQuery::derEntitlements, der)) return false;
        identity.derEntitlements = std::move(der.derEntitlements);
        return entitled(image, identity);
    }
};

// Bounded, session-private and covered by the same lock as other extensions.
struct KeyboardTransfers {
    using Token = TccTransfers::Token;
    struct Slot { Token token{}; KeyboardContainer grant{}; };
    Slot slots[16]{};
    bool issue(const Token& token, const KeyboardContainer& grant) {
        if (!token.front() || token.back() || grant.pid <= 1 || !grant.version ||
            grant.path.back() || !mobile::applicationContainer(grant.path.data())) return false;
        Slot* free = nullptr;
        for (auto& slot : slots) {
            if (slot.token == token) return false;
            if (!slot.token.front() && !free) free = &slot;
        }
        if (!free) return false;
        *free = {token, grant};
        return true;
    }
    bool take(const Token& token, uint32_t pid, uint32_t version, KeyboardContainer& grant) {
        if (!token.front() || token.back()) return false;
        for (auto& slot : slots) {
            if (slot.token != token || slot.grant.pid != pid || slot.grant.version != version) continue;
            grant = slot.grant;
            slot = {};
            return true;
        }
        return false;
    }
    void retire(uint32_t pid) {
        for (auto& slot : slots) if (slot.grant.pid == pid) slot = {};
    }
};

// PosterFoundation sends a single-use directory token in the descriptor
// request. The provider already runs as mobile. No token changes VFS access.
struct PosterDirectory {
    static constexpr std::string_view root =
        "/private/var/mobile/Library/Application Support/com.apple.PosterKit/";
    static constexpr std::string_view issuer = "/Applications/PosterBoard.app/PosterBoard";
    static constexpr std::string_view boardId = "com.apple.PosterBoard";
    static constexpr std::string_view springId = "com.apple.springboard";
    static constexpr codesign::CdHash springHash{
        0x2b,0x97,0x36,0xf1,0x92,0x8c,0x1b,0x0b,0x37,0x3a,0xde,0x84,0x28,0x79,0x34,0x99,0xa3,0x67,0x3d,0xce};
    static constexpr std::string_view snapshotRoot =
        "/private/var/mobile/tmp/PFTemporaryDirectory/SandboxExtendedURLRW-";
    static constexpr auto required =
        codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
    uint32_t pid{}, version{};
    std::array<char, 256> path{};
    FILE_ID_INFO id{};
    int64_t created{};
    // Keep both endpoints for the read-only PFPosterPath reply. Only the
    // process that issued the original temporary directory can redeem it.
    uint32_t boardPid{}, boardVersion{};
    bool descriptor = false;
    // Snapshot paths have no provider name. Bind the token to the verified
    // receiver as well as its audit generation, without sharing pointers.
    uint8_t snapshotTarget = 0;

    static bool snapshotIssuer(std::string_view image, const auto& signing) {
        return image == "/System/Library/CoreServices/SpringBoard.app/SpringBoard" &&
               signing.identifier == springId && !signing.serviceProxy && signing.cdHash == springHash &&
               (signing.flags & required) == required;
    }
    static uint8_t snapshotProvider(const codesign::SystemExtension& ext) {
        // 24C69 EXExtensionPointIdentifier == com.apple.posterkit.provider
        // among the pinned system extensions. Zero denotes a non-snapshot.
        constexpr std::string_view providers[] = {
            "AmbientPhotoFramePosterProvider", "CalendarPosterExtension", "ClockPosterExtension",
            "CollectionsPoster", "MercuryPosterExtension", "PhotosClockPoster",
            "PhotosMemoriesPoster", "PhotosPosterProvider"};
        for (size_t i = 0; i < std::size(providers); ++i)
            if (ext.executable == providers[i]) return uint8_t(i + 1);
        return 0;
    }
    const char* label() const {
        return snapshotTarget ? "snapshot" : descriptor ? "descriptor" : "directory";
    }

    static const codesign::SystemExtension* provider(std::string_view image, const auto& signing) {
        auto ext = codesign::systemExtension(image);
        if (!ext || !ext->cryptexBundle.empty() || (signing.flags & required) != required ||
            signing.identifier != ext->identifier || signing.cdHash != ext->hash) return nullptr;
        return ext;
    }
    bool matches(const codesign::SystemExtension& ext, uint32_t target, uint32_t generation) const {
        if (descriptor || !version || pid <= 1 || pid != target || version != generation || path.back()) return false;
        std::string_view value(path.data());
        if (snapshotTarget) {
            if (snapshotProvider(ext) != snapshotTarget || !value.starts_with(snapshotRoot)) return false;
            value.remove_prefix(snapshotRoot.size());
            return value.size() == 6 && value.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == value.npos;
        }
        if (!value.starts_with(root)) return false;
        value.remove_prefix(root.size());
        // PosterBoard prepares two distinct URLs for each reload. Both
        // carry the provider, PID and nonce. Never grant the parent itself.
        if (value.starts_with("temp/")) value.remove_prefix(5);
        else if (value.starts_with("trash/")) value.remove_prefix(6);
        else return false;
        auto base = std::string(ext.identifier) + "_" + std::to_string(pid) + "_";
        if (!value.starts_with(base)) return false;
        value.remove_prefix(base.size());
        return value.size() == 7 && value.find_first_not_of("0123456789ABCDEF") == value.npos;
    }
    bool allowsDescriptor(const codesign::SystemExtension& ext, uint32_t providerPid, uint32_t generation,
                          std::string_view subject) const {
        if (snapshotTarget || !matches(ext, providerPid, generation) || boardPid <= 1 || !boardVersion) return false;
        std::string_view parent(path.data());
        if (!parent.substr(root.size()).starts_with("temp/") || !subject.starts_with(parent)) return false;
        subject.remove_prefix(parent.size());
        constexpr std::string_view prefix = "/com.apple.posterkit.provider.path.descriptor-";
        if (!subject.starts_with(prefix)) return false;
        subject.remove_prefix(prefix.size());
        return subject.size() == 6 && subject.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == subject.npos;
    }
    bool sameDirectory(const BootMemory::FileOwner& key) const {
        return created == key.created && id.VolumeSerialNumber == key.id.VolumeSerialNumber &&
               !std::memcmp(&id.FileId, &key.id.FileId, sizeof id.FileId);
    }
};

// A proxy has no guest device. Re-evaluate the authenticated image after
// exec, including a service launched under a different name by xpcproxy.
enum class GraphicsAccess { none, pixels, metal };
inline GraphicsAccess graphicsAccess(GpuMode mode, bool cpuCompositor, std::string_view path,
                                     const Mounts::Signing& signing) {
    using enum GraphicsAccess;
    if (signing.serviceProxy || !(signing.flags & codesign::bootStatusPlatform)) return none;
    const bool compositor = path == "/usr/libexec/backboardd";
    if (compositor && (cpuCompositor || mode != GpuMode::full))
        return signing.identifier == "com.apple.backboardd" ? pixels : none;
    if (mode == GpuMode::full) return metal;
    // iNT does not ship iDroid's Camera2 ISP provider.
    if (mode == GpuMode::apps) return path == "/usr/libexec/cameracaptured" ? none : metal;
    if (mode != GpuMode::services) return none;
    if (auto ext = PosterDirectory::provider(path, signing);
        ext && (ext->executable == "MercuryPosterExtension" || ext->executable == "CollectionsPoster"))
        return metal;
    if (PosterDirectory::snapshotIssuer(path, signing) ||
        (path == PosterDirectory::issuer && signing.identifier == PosterDirectory::boardId))
        return pixels;
    return none;
}

// Separate from TCC. FileLock protects pending tokens in the session.
struct PosterTransfers {
    using Token = TccTransfers::Token;
    struct Slot { Token token{}; PosterDirectory grant{}; };
    Slot slots[64]{};
    bool issue(const Token& token, const PosterDirectory& grant) {
        if (!token.front() || token.back()) return false;
        Slot* free = nullptr;
        for (auto& slot : slots) {
            if (slot.token == token) return false;
            if (!slot.token.front() && !free) free = &slot;
        }
        if (!free) return false;
        *free = {token, grant};
        return true;
    }
    bool take(const Token& token, const codesign::SystemExtension& ext,
              uint32_t pid, uint32_t version, PosterDirectory& grant) {
        if (!token.front() || token.back()) return false;
        for (auto& slot : slots) {
            if (slot.token != token || !slot.grant.matches(ext, pid, version)) continue;
            grant = slot.grant;
            slot = {};
            return true;
        }
        return false;
    }
    bool takeDescriptor(const Token& token, uint32_t pid, uint32_t version, PosterDirectory& grant) {
        if (!token.front() || token.back() || pid <= 1 || !version) return false;
        for (auto& slot : slots) {
            if (slot.token != token || !slot.grant.descriptor || slot.grant.boardPid != pid ||
                slot.grant.boardVersion != version) continue;
            grant = slot.grant;
            slot = {};
            return true;
        }
        return false;
    }
    void retire(uint32_t pid) {
        for (auto& slot : slots)
            if (slot.grant.pid == pid || slot.grant.boardPid == pid) slot = {};
    }
};

// tccd resolves ATTR_CMN_FULLPATH immediately after a versioned pidpath
// lookup. Return only a canonical, still-live installed image path. This
// does not open the bundle for the daemon or expose its data container.
inline bool tccImagePath(std::string_view requested, Bytes published, uint32_t pid, uint32_t version) {
    constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusValid |
                              codesign::bootStatusPlatform;
    const auto* app = codesign::systemApplication(requested);
    if (!app || app->category != 16 || codesign::bundleUuid(requested).empty()) return false;
    QueryIdentity identity;
    std::string path;
    return PeerImage::decode(published, pid, version, SigningQuery::identifier, identity, &path) &&
           path == requested && (identity.flags & required) == required &&
           identity.identifier == app->identifier && identity.cdHash == app->hash;
}

// Only a live, observed mobile client can be the subject of cfprefsd's
// file-write-data fallback. This does not grant the daemon a task right.
struct PreferenceWrite {
    static constexpr uint32_t required = codesign::bootStatusSigned | codesign::bootStatusValid |
                                         codesign::bootStatusPlatform;
    static bool daemon(std::string_view path, const Mounts::Signing& image, uint32_t uid, uint32_t gid) {
        return !uid && !gid && path == "/usr/sbin/cfprefsd" && image.identifier == "com.apple.cfprefsd" &&
               !image.serviceProxy && (image.flags & required) == required;
    }
    static bool client(BootAudit audit, Bytes liveImage) {
        QueryIdentity image;
        return audit.uid == 501 && audit.gid == 501 &&
               PeerImage::decode(liveImage, audit.pid, audit.version, SigningQuery::status, image) &&
               (image.flags & required) == required;
    }
    static bool plistUnder(std::string_view path, std::string_view root) {
        if (path.starts_with("/private/")) path.remove_prefix(8);
        if (!path.starts_with(root)) return false;
        path.remove_prefix(root.size());
        return path.size() > 6 && path.ends_with(".plist") && path.find_first_of("/\\:") == path.npos &&
               path.find("..") == path.npos;
    }
    static bool plist(std::string_view path) {
        return plistUnder(path, "/var/mobile/Library/Preferences/");
    }
    static bool managedPlist(std::string_view path) {
        return plistUnder(path, "/var/Managed Preferences/mobile/");
    }
    static bool domainPath(std::string_view domain, bool managed, std::string& path) {
        if (domain.empty() || domain.size() > 255 || domain == "." || domain == ".." ||
            domain.find("..") != domain.npos || domain.find_first_of("/\\:") != domain.npos)
            return false;
        const std::string_view mapped =
            (domain == "Apple Global Domain" || domain == "kCFPreferencesAnyApplication")
                ? std::string_view(".GlobalPreferences")
                : domain;
        path = std::string(managed ? "/var/Managed Preferences/mobile/" : "/var/mobile/Library/Preferences/") +
               std::string(mapped) + ".plist";
        return managed ? managedPlist(path) : plist(path);
    }
    static bool writable(BootAudit client, const idroid::darwin::stat64_& info) {
        const auto bit = client.uid == info.uid ? 0200 : client.gid == info.gid ? 0020 : 0002;
        return (info.mode & 0170000) == 0100000 && (info.mode & bit);
    }
    static bool canCreate(BootAudit client, const idroid::darwin::stat64_& parent) {
        const auto bits = client.uid == parent.uid ? 0300 : client.gid == parent.gid ? 0030 : 0003;
        return (parent.mode & 0170000) == 0040000 && (parent.mode & bits) == bits;
    }
    static bool readable(BootAudit client, const idroid::darwin::stat64_& info) {
        const auto bit = client.uid == info.uid ? 0400 : client.gid == info.gid ? 0040 : 0004;
        return (info.mode & 0170000) == 0100000 && (info.mode & bit);
    }
};

// Private host metadata for csops. The parent maps this section read-only.
// The worker builds the next slot before publishing its generation. If the
// worker exits mid-update, the last committed slot remains readable.
struct IdentityUpdates {
    static constexpr size_t maxIdentifier = PeerImage::maxIdentifier;

    struct Slot {
        uint32_t flags, length, derError, derLength, auditVersion;
        codesign::CdHash cdHash;
        Mounts::Signing::TeamId teamId;
        std::array<char, sizeof(ProcShortInfo)> info;
        std::array<char, sizeof(ProcessImage)> image;
        std::array<char, maxIdentifier> identifier;
        std::array<uint8_t, Mounts::Signing::maxDerEntitlements> derEntitlements;
    };
    uint64_t generation;
    uint32_t dirtyStatus; // Process state, independent of its exec image.
    uint32_t lastExecVersion; // Per-child, initially zero. Only a committed replacement advances it.
    std::array<Slot, 2> slots;
    uint32_t exitReasonReady;
    ExitReasonInfo exitReason;
    std::array<uint8_t, ExitReason::descriptionLimit + ExitReason::payloadLimit + 64> exitData;

    static_assert(std::atomic_ref<uint64_t>::is_always_lock_free &&
                  std::atomic_ref<uint32_t>::is_always_lock_free &&
                  std::atomic_ref<char>::is_always_lock_free &&
                  std::atomic_ref<uint8_t>::is_always_lock_free);

    void publishExitReason(const ExitReason& reason) {
        if (reason.data.size() > exitData.size() || reason.info.dataSize != reason.data.size()) return;
        exitReason = reason.info;
        std::ranges::copy(reason.data, exitData.begin());
        std::atomic_ref(exitReasonReady).store(1);
    }

    void publish(const Mounts::Signing& signing, uint32_t version, const ProcShortInfo& info,
                 const ProcessImage& image = {}) {
        auto commit = std::atomic_ref(generation);
        const auto next = commit.load() + 1;
        auto& slot = slots[next % slots.size()];
        const auto size = signing.identifier.size();
        for (size_t i = 0; i < sizeof info; ++i)
            std::atomic_ref(slot.info[i]).store(reinterpret_cast<const char*>(&info)[i]);
        for (size_t i = 0; i < sizeof image; ++i)
            std::atomic_ref(slot.image[i]).store(reinterpret_cast<const char*>(&image)[i]);
        std::atomic_ref(slot.flags).store(signing.flags);
        std::atomic_ref(slot.auditVersion).store(version);
        for (size_t i = 0; i < slot.cdHash.size(); ++i)
            std::atomic_ref(slot.cdHash[i]).store(signing.cdHash[i]);
        for (size_t i = 0; i < slot.teamId.size(); ++i)
            std::atomic_ref(slot.teamId[i]).store(signing.teamId[i]);
        std::atomic_ref(slot.length).store(uint32_t(size));
        if (size <= slot.identifier.size())
            for (size_t i = 0; i < size; ++i)
                std::atomic_ref(slot.identifier[i]).store(signing.identifier[i]);
        const auto derSize = signing.derEntitlements.size();
        std::atomic_ref(slot.derError).store(signing.derEntitlementsError);
        std::atomic_ref(slot.derLength).store(uint32_t(derSize));
        if (derSize <= slot.derEntitlements.size())
            for (size_t i = 0; i < derSize; ++i)
                std::atomic_ref(slot.derEntitlements[i]).store(signing.derEntitlements[i]);
        commit.store(next);
    }

    void publishExec(const Mounts::Signing& signing, uint32_t version, const ProcShortInfo& info,
                     const ProcessImage& image = {}) {
        // Credential changes publish identity too. The commit below, not a
        // change to generation, is the NOTE_EXEC registration boundary.
        publish(signing, version, info, image);
        std::atomic_ref(lastExecVersion).store(version);
    }

    template<class T>
    static T load(const T& value) {
        // The bundled libc++ cannot load through atomic_ref<const T>.
        // This is a lock-free load from the parent's read-only view.
        return std::atomic_ref(const_cast<T&>(value)).load();
    }

    Result read(QueryIdentity& output, SigningQuery query) const {
        for (unsigned attempt = 0; attempt < 4; ++attempt) {
            const auto current = load(generation);
            if (!current) return {0}; // The parent still has the original signing identity.
            const auto& slot = slots[current % slots.size()];
            const auto flags = load(slot.flags);
            const auto version = load(slot.auditVersion);
            codesign::CdHash cdHash{};
            if (query == SigningQuery::cdHash)
                for (size_t i = 0; i < cdHash.size(); ++i) cdHash[i] = load(slot.cdHash[i]);
            Mounts::Signing::TeamId teamId{};
            if (query == SigningQuery::teamId)
                for (size_t i = 0; i < teamId.size(); ++i) teamId[i] = load(slot.teamId[i]);
            const auto size = load(slot.length);
            std::string identifier;
            if (query == SigningQuery::identifier && size <= slot.identifier.size()) {
                identifier.resize(size);
                for (size_t i = 0; i < size; ++i)
                    identifier[i] = load(slot.identifier[i]);
            }
            auto derError = load(slot.derError);
            std::vector<uint8_t> derEntitlements;
            if (query == SigningQuery::derEntitlements && !derError) {
                const auto derSize = load(slot.derLength);
                if (derSize > slot.derEntitlements.size()) {
                    derError = idroid::darwin::ENOTSUP_;
                } else {
                    derEntitlements.resize(derSize);
                    for (size_t i = 0; i < derSize; ++i)
                        derEntitlements[i] = load(slot.derEntitlements[i]);
                }
            }
            ProcShortInfo info;
            for (size_t i = 0; i < sizeof info; ++i)
                reinterpret_cast<char*>(&info)[i] = load(slot.info[i]);
            ProcessImage image{};
            for (size_t i = 0; i < sizeof image; ++i)
                reinterpret_cast<char*>(&image)[i] = load(slot.image[i]);
            if (load(generation) == current) {
                output = {flags, size, std::move(identifier), derError, std::move(derEntitlements), version, info, 0, cdHash, teamId, image};
                return {1};
            }
        }
        return {idroid::darwin::EAGAIN_, true};
    }
};

// The private child status distinguishes a normal guest exit, a known
// guest signal, and a Windows or wrapper failure.
inline constexpr DWORD guestExitTag = 0x200, guestSignalTag = 0x300, guestCrashTag = 0x400;
inline constexpr DWORD exitKind(DWORD code) { return code & ~DWORD(255); }

enum class GuestSignal : uint8_t { trap = 5, abort = 6, kill = 9 }; // Darwin signal.h.
struct SignaledExit : std::runtime_error {
    GuestSignal signal;
    bool crash;
    std::optional<ExitReason> reason;
    SignaledExit(GuestSignal signal, bool crash, const std::string& message,
                 std::optional<ExitReason> reason = std::nullopt)
        : std::runtime_error(message), signal(signal), crash(crash), reason(std::move(reason)) {}
    int status() const { return int(crash ? guestCrashTag : guestSignalTag) | int(signal); }
};

inline bool isCrashingSignal(uint32_t signal) {
    // XNU kern_exit.c _proc_is_crashing_signal, using Darwin signal values.
    switch (signal) {
    case 4: case 5: case 6: case 8: case 10: case 11: case 12:
        return true;
    default:
        return false;
    }
}

struct CriticalExit {
    uint32_t pid, code;
    bool signaled;
    std::runtime_error failure() const {
        return std::runtime_error("guest boot stopped: required child " + std::to_string(pid) +
            (signaled ? " terminated by guest signal " : " exited with status ") + std::to_string(code));
    }
};

inline Result processStart(HANDLE process, uint64_t& unixMicros) {
    using namespace idroid::darwin;
    FILETIME created, exited, kernelTime, userTime;
    if (!GetProcessTimes(process, &created, &exited, &kernelTime, &userTime)) return {EIO_, true};
    constexpr uint64_t windowsEpochMicros = 11'644'473'600'000'000ull;
    const auto micros = ((uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime) / 10;
    if (micros < windowsEpochMicros) return {EIO_, true};
    unixMicros = idroid::commpage::bootClock.processStartMicros(micros - windowsEpochMicros);
    return {0};
}

// Build the same BSD and signed-image projection before reporting a
// successful launch or NOTE_EXEC, without waiting for guest code to run.
inline std::vector<uint8_t> launchImage(HANDLE worker, const Mounts::Signing& signing, BootAudit audit,
                                        uint32_t persona, uint32_t group, uint32_t session,
                                        std::string_view path, const Mounts::Credentials& credentials) {
    const auto brief = shortInfo(audit.pid, 1, group, session, path, credentials);
    ProcBsdInfo bsd{};
    bsd.flags = brief.flags;
    bsd.status = brief.status;
    bsd.pid = brief.pid;
    bsd.parentPid = brief.parentPid;
    bsd.credentials = brief.credentials;
    bsd.command = brief.command;
    bsd.name = ProcessImage::from({}, path).name;
    bsd.fileCapacity = Files::descriptorLimit;
    bsd.group = group;
    bsd.ttyDevice = UINT32_MAX;
    uint64_t micros = 0;
    if (!processStart(worker, micros).error) {
        bsd.startSeconds = micros / 1'000'000;
        bsd.startMicros = micros % 1'000'000;
    }
    return PeerImage::encode(signing, audit.pid, audit.version, persona, path, bsd);
}

// Recheck the supervisor's own committed snapshot before publishing a
// foreground grant. The worker has separately checked the full path,
// category-16 launch policy, entitlements and the application container.
inline bool foregroundReplacement(const QueryIdentity& image, uint32_t pid, uint32_t version) {
    constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusPlatform | codesign::bootStatusValid;
    if (!version || image.auditVersion != version || image.info.pid != pid || image.info.parentPid != 1 ||
        image.info.credentials.uid != 501 || image.info.credentials.gid != 501 ||
        (image.flags & required) != required) return false;
    for (const auto& app : codesign::removableApplications)
        if (app.hash == image.cdHash && ProcessImage::from({}, app.executable).name == image.image.name)
            return true;
    return false;
}

struct Child {
    Mounts::Membership membership;
    uint32_t pid, group, session, auditVersion;
    Handle process, suspendedThread;
    bool needsBootstrap;
    uint32_t crashBehavior;
    bool foregroundApplication;
    Mounts::Signing signing;
    View identityView;
    ProcShortInfo info;
    IdleExitSlot* idle = nullptr; // boot mapping, valid until wait4 retires this binding
    ProcUniqueInfo unique{};
    ProcessImage image{};
    uint32_t reviewedExec = 0;
    // The process ID and parent are stable across exec. The image UUID,
    // command and audit version come from one committed identity generation.
    Result describe(const QueryIdentity& current, bool includeZombie, ProcShortInfo& brief,
                    ProcBsdWithUniqueInfo* detail) const {
        using namespace idroid::darwin;
        const bool exited = exitCode().has_value();
        if (exited && !includeZombie) return {ESRCH_, true};
        brief = current.info;
        if (exited) brief.status = 5; // SZOMB
        if (!detail) return {0};
        uint64_t micros;
        if (auto r = processStart(process.get(), micros); r.error) return r;
        *detail = {};
        auto& bsd = detail->bsd;
        bsd.flags = brief.flags;
        bsd.status = brief.status;
        bsd.pid = brief.pid;
        bsd.parentPid = brief.parentPid;
        bsd.credentials = brief.credentials;
        bsd.command = brief.command;
        bsd.name = current.image.name;
        bsd.fileCapacity = Files::spawnDescriptorLimit();
        bsd.group = brief.group;
        bsd.ttyDevice = UINT32_MAX;
        bsd.startSeconds = micros / 1'000'000;
        bsd.startMicros = micros % 1'000'000;
        detail->unique = unique;
        detail->unique.uuid = current.image.uuid;
        detail->unique.version = int32_t(current.auditVersion);
        return {0};
    }
    uint32_t execVersion() const noexcept {
        const auto updates = static_cast<const IdentityUpdates*>(identityView.get());
        return updates ? IdentityUpdates::load(updates->lastExecVersion) : 0;
    }
    std::optional<DWORD> exitCode() const noexcept {
        DWORD code;
        if (WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(), &code))
            return {};
        return code;
    }
    std::optional<CriticalExit> criticalExit(DWORD code) const noexcept {
        const auto value = uint32_t(code & 255);
        if ((crashBehavior & spawn_abi::panicOnNonzeroExit) && exitKind(code) == guestExitTag && value)
            return CriticalExit{pid, value, false};
        if ((crashBehavior & spawn_abi::panicOnCrash) && exitKind(code) == guestCrashTag)
            return CriticalExit{pid, value, true};
        return {};
    }
    std::optional<int> status() const {
        auto code = exitCode();
        if (!code) return {};
        if (auto fatal = criticalExit(*code)) throw fatal->failure();
        const auto kind = exitKind(*code);
        if (kind == guestExitTag) return int((*code & 255) << 8);
        if (kind == guestSignalTag || kind == guestCrashTag) return int(*code & 255);
        return 9; // Report unexpected host termination to the guest as SIGKILL.
    }
};

// Table appends successful creates in increasing PID order. Other
// parents and failed creates can leave gaps. Reaping preserves order.
// An exited child still matches until its parent reaps that exact PID.
template<class T>
inline T* childByPid(std::span<T> records, uint32_t pid) {
    if (records.size() < 32) {
        const auto it = std::ranges::find(records, pid, &Child::pid);
        return it == records.end() ? nullptr : &*it;
    }
    const auto it = std::ranges::lower_bound(records, pid, {}, &Child::pid);
    return it != records.end() && it->pid == pid ? &*it : nullptr;
}

// Only launchd publishes direct workers. Guest PIDs are monotonic within
// a boot. Keep each binding until wait reaps the process, so its Windows
// process object stays pinned while another worker opens a wait handle.
struct BootWorkers {
    static constexpr uint32_t capacity = 224;
    // Private to the boot mapping. Do not use the guest-visible session UUID
    // or a slot number as a kernel object name. PIDs only increase per boot.
    std::array<char, 37> waitKey{};
    std::array<char, 80> waitName(uint32_t pid, char kind) const {
        std::array<char, 80> name{};
        std::snprintf(name.data(), name.size(), "Local\\iuwp-%.*s-%u-%c", 36, waitKey.data(), pid, kind);
        return name;
    }
    // Serialize the count and the idle-exit hold, including concurrent
    // suspenders, last resume and slot retirement. Never hold it while parked.
    struct Transition {
        Handle mutex;
        explicit Transition(const BootWorkers& workers, uint32_t pid)
            : mutex(CreateMutexA(nullptr, FALSE, workers.waitName(pid, 'm').data())) {
            if (!mutex) return;
            const auto result = WaitForSingleObject(mutex.get(), INFINITE);
            if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED) mutex.reset();
        }
        ~Transition() { if (mutex) ReleaseMutex(mutex.get()); }
    };
    Handle suspensionEvent(uint32_t pid) const {
        // There is one emulation scheduler per worker. Its auto-reset event
        // is created lazily and retained only for the duration of the wait.
        return Handle(CreateEventA(nullptr, FALSE, FALSE, waitName(pid, 'e').data()));
    }
    void wakeSuspended(uint32_t pid) const {
        Handle event(OpenEventA(EVENT_MODIFY_STATE, FALSE, waitName(pid, 'e').data()));
        if (event) SetEvent(event.get());
    }
    alignas(8) uint64_t bindings[capacity]{};
    alignas(4) LONG suspendCount[capacity]{};
    // A peer's sandbox_set_container_path_for_audit_token takes effect on
    // its next kernel entry. Only a change requires the boot memory lock.
    struct ContainerUpdate {
        uint32_t revision, pid, version;
        std::array<char, 128> path;
    };
    ContainerUpdate containers[capacity]{};
    ContainerUpdate* containerSlot(uint32_t pid) {
        auto count = suspendCounter(pid);
        return count ? &containers[count - suspendCount] : nullptr;
    }
    IdleExitSlot idle[capacity]{};
    // Accessed under BootMemory::Lock. The guest PID tags each record so a
    // late set, reap or exec cannot expose the old limits to a reused slot.
    struct JetsamRecord {
        uint32_t pid;
        int32_t priority;
        MemoryStatusLimits limits;
        bool explicitlySet, prioritySet, lastAssertion;
        uint64_t userData;

        static int32_t normalize(int32_t priority) {
            return priority == -1 ? MemoryStatusPriority::defaultPriority : priority <= 20 ? 0 : priority;
        }
        MemoryStatusPriority entry(uint32_t control) const {
            // iDroid exports its MemoryStatus bits, not proc_dirty flags.
            using Slot = IdleExitSlot;
            constexpr uint32_t managed = 1, updated = 2, asserted = 4, elevated = 8, initialized = 16, limitSet = 32;
            const auto activity = (control >> Slot::activityShift) & proc_dirty::visible;
            const bool tracked = activity & proc_dirty::tracked;
            const auto assertion = int32_t(control & Slot::assertion);
            const bool clean = Slot::cleanDaemon(activity);
            auto effective = clean || (!tracked && lastAssertion) ? assertion : std::max(priority, assertion);
            if (!effective && !clean && !(control & Slot::managed)) effective = 30;
            if (control & Slot::elevated) effective = std::max(effective, 40);
            const uint32_t state = (control & Slot::managed ? managed : 0) | (prioritySet ? updated : 0) |
                (assertion ? asserted : 0) | (control & Slot::elevated ? elevated : 0) |
                (prioritySet || tracked ? initialized : 0) | (explicitlySet ? limitSet : 0);
            return {pid, effective, userData, explicitlySet ? limits.active : -1, state};
        }
    };
    std::array<JetsamRecord, capacity> jetsam{};
    static_assert(std::atomic_ref<uint64_t>::is_always_lock_free);
    static_assert(std::atomic_ref<LONG>::is_always_lock_free);

    bool publish(uint32_t pid, DWORD worker, uint32_t initialRole = 0) {
        if (pid <= 1 || !worker || initialRole > spawn_abi::userInitiatedRole) return false;
        for (size_t i = 0; i < capacity; ++i) {
            // Occupied bindings are also read by peers. Avoid taking write
            // ownership of each cache line while searching for a free slot.
            auto binding = std::atomic_ref(bindings[i]);
            if (binding.load() != 0) continue;
            uint64_t empty = 0;
            if (binding.compare_exchange_strong(empty, (uint64_t(pid) << 32) | worker)) {
                idle[i].bind(pid, initialRole);
                std::atomic_ref(suspendCount[i]).store(0);
                return true;
            }
        }
        return false;
    }
    void retire(uint32_t pid) {
        Transition guard(*this, pid);
        for (size_t i = 0; i < capacity; ++i) {
            auto value = std::atomic_ref(bindings[i]);
            if (value.load() >> 32 == pid) {
                idle[i].bind(0);
                std::atomic_ref(suspendCount[i]).store(0);
                value.store(0);
                return;
            }
        }
    }
    Result role(uint32_t pid, std::optional<uint32_t> requested = std::nullopt) {
        using namespace idroid::darwin;
        if (pid <= 1) return {ESRCH_, true};
        if (requested && *requested > spawn_abi::userInitiatedRole) return {EINVAL_, true};
        // Store the live role in the PID-tagged controller. A promotion
        // and a worker accepting a previous idle grant compete on one CAS.
        auto slot = idleSlot(pid);
        if (!slot) return {ESRCH_, true};
        const auto state = IdleExitSlot::load(slot->controller);
        if (state >> 32 != pid) return {ESRCH_, true};
        if (!requested) return {IdleExitSlot::role(state)};
        return slot->update(pid, IdleExitSlot::roleMask, *requested << IdleExitSlot::roleShift,
                            GetTickCount64()) ? Result{0} : Result{ESRCH_, true};
    }
    LONG* suspendCounter(uint32_t pid) {
        if (pid <= 1) return nullptr;
        for (size_t i = 0; i < capacity; ++i) {
            if (std::atomic_ref(bindings[i]).load() >> 32 == pid)
                return &suspendCount[i];
        }
        return nullptr;
    }
    IdleExitSlot* idleSlot(uint32_t pid) {
        auto count = suspendCounter(pid);
        return count ? &idle[count - suspendCount] : nullptr;
    }
    Result publishJetsam(BootMemory& memory, uint32_t pid, const Mounts::Membership& spawn, DWORD waitMs = 100) {
        BootMemory::Lock lock(memory, waitMs);
        if (!lock.owner) return {idroid::darwin::EAGAIN_, true};
        auto count = suspendCounter(pid);
        if (!count) return {idroid::darwin::ESRCH_, true};
        auto& record = jetsam[count - suspendCount];
        // A RunningBoard update can arrive while xpcproxy is still running.
        // Keep it through setexec, but refresh the launch attributes otherwise.
        if (record.pid != pid) {
            record = {};
            record.pid = pid;
        }
        if (!record.prioritySet) {
            record.priority = JetsamRecord::normalize(spawn.jetsamPriority);
            record.prioritySet = spawn.jetsamPriority != -1;
        }
        if (!record.explicitlySet) record.limits = MemoryStatusLimits::fromSpawn(spawn);
        return {0};
    }
    Result setPriority(BootMemory& memory, uint32_t pid, int32_t priority, uint64_t data, bool assertion) {
        using namespace idroid::darwin;
        auto live = lookup(pid);
        if (!live) return {ESRCH_, true};
        BootMemory::Lock lock(memory, 100);
        if (!lock.owner) return {EAGAIN_, true};
        auto& record = jetsam[live->slot];
        auto& slot = idle[live->slot];
        if (record.pid != pid || IdleExitSlot::load(slot.controller) >> 32 != pid ||
            WaitForSingleObject(live->handle.get(), 0) != WAIT_TIMEOUT) return {ESRCH_, true};
        auto normalized = JetsamRecord::normalize(priority);
        const auto now = GetTickCount64();
        if (assertion) {
            if (!slot.update(pid, IdleExitSlot::assertion, uint32_t(normalized), now))
                return {EPERM_, true};
        } else record.priority = normalized;
        record.prioritySet = true;
        record.lastAssertion = assertion;
        record.userData = data;
        // An untracked extension needs an explicit demotion. Neither its
        // initial spawn priority nor a missing assertion starts the clock.
        const auto effective = record.entry(uint32_t(IdleExitSlot::load(slot.controller))).priority;
        if (!slot.setIdleBand(pid, !normalized && !effective, now)) return {ESRCH_, true};
        return {0};
    }
    Result memoryLimits(BootMemory& memory, uint32_t pid, MemoryStatusLimits& limits, bool set) {
        using namespace idroid::darwin;
        auto live = lookup(pid);
        if (!live) return {ESRCH_, true};
        BootMemory::Lock lock(memory, 100);
        if (!lock.owner) return {EAGAIN_, true};
        auto& record = jetsam[live->slot];
        if (record.pid != pid || std::atomic_ref(bindings[live->slot]).load() >> 32 != pid ||
            WaitForSingleObject(live->handle.get(), 0) != WAIT_TIMEOUT) return {ESRCH_, true};
        if (set) {
            record.limits = limits;
            record.explicitlySet = true;
        } else limits = record.limits;
        return {0};
    }
    Result priorityList(BootMemory& memory, uint32_t pid, std::vector<MemoryStatusPriority>& entries) {
        // Do not hold the shared lock while opening host process handles.
        std::array<JetsamRecord, capacity> snapshot;
        {
            BootMemory::Lock lock(memory, 100);
            if (!lock.owner) return {idroid::darwin::EAGAIN_, true};
            snapshot = jetsam;
        }
        if (!pid || pid == 1) entries.push_back({1, MemoryStatusPriority::defaultPriority});
        for (const auto& record : snapshot) {
            if (!record.pid || (pid && pid != record.pid)) continue;
            auto live = lookup(record.pid);
            if (!live) continue;
            const auto control = IdleExitSlot::load(idle[live->slot].controller);
            if (control >> 32 != record.pid) continue;
            entries.push_back(record.entry(uint32_t(control)));
        }
        return {0};
    }
    bool protectedRole(IdleExitSlot& slot, uint32_t pid) {
        const auto i = &slot - idle;
        return slot.protectedNow(pid) ||
               (std::atomic_ref(suspendCount[i]).load() > 0) != slot.isExtension();
    }
    struct LiveWorker {
        Handle handle;
        size_t slot;
    };
    std::optional<LiveWorker> lookup(uint32_t pid, DWORD access = 0) {
        if (pid <= 1) return {};
        for (size_t i = 0; i < capacity; ++i) {
            auto value = std::atomic_ref(bindings[i]);
            auto binding = value.load();
            if (binding >> 32 != pid) continue;
            Handle worker(OpenProcess(access | SYNCHRONIZE, FALSE, DWORD(binding)));
            // A concurrent reap can recycle the Windows PID. Discard a
            // handle opened across a slot change, even if it is signalled.
            if (!worker || value.load() != binding || WaitForSingleObject(worker.get(), 0) != WAIT_TIMEOUT)
                return {};
            return LiveWorker{std::move(worker), i};
        }
        return {};
    }
    std::shared_ptr<void> open(uint32_t pid) {
        auto worker = lookup(pid);
        if (!worker) return {};
        return std::shared_ptr<void>(std::move(worker->handle));
    }
    Result suspend(uint32_t pid) {
        using namespace idroid::darwin;
        Transition guard(*this, pid);
        if (!guard.mutex) return {EAGAIN_, true};
        auto worker = lookup(pid);
        if (!worker) return {ESRCH_, true};
        auto count = std::atomic_ref(suspendCount[worker->slot]);
        const auto cur = count.load();
        if (cur >= INT32_MAX - 1) return {EINVAL_, true};
        if (!cur && !idle[worker->slot].setHeld(pid, true, GetTickCount64())) return {ESRCH_, true};
        count.store(cur + 1);
        return {0};
    }
    Result resume(uint32_t pid) {
        using namespace idroid::darwin;
        Transition guard(*this, pid);
        if (!guard.mutex) return {EAGAIN_, true};
        auto worker = lookup(pid);
        if (!worker) return {ESRCH_, true};
        auto count = std::atomic_ref(suspendCount[worker->slot]);
        const auto cur = count.load();
        if (cur == 1) {
            auto event = suspensionEvent(pid);
            if (!event) return {EAGAIN_, true};
            auto& slot = idle[worker->slot];
            const auto now = GetTickCount64();
            if (!slot.setHeld(pid, false, now)) return {ESRCH_, true};
            slot.restartGrace(pid, now);
            count.store(0);
            SetEvent(event.get());
        } else if (cur > 1) {
            count.store(cur - 1);
        }
        return {0};
    }
    Result terminate(uint32_t pid) {
        using namespace idroid::darwin;
        auto worker = lookup(pid, PROCESS_TERMINATE);
        if (!worker) return {ESRCH_, true};
        // TerminateProcess also stops a parked thread. Do not let it execute
        // guest instructions between clearing a hold and delivering SIGKILL.
        if (!TerminateProcess(worker->handle.get(), guestSignalTag | DWORD(GuestSignal::kill)))
            return {ESRCH_, true};
        return {0};
    }
};

// Borrow process handles only while the corresponding Child owns them.
// Moving a Child during reap preserves the Windows handle value. Process
// waits never consume a signal, so a failed or signalled batch can always
// be checked again in PID order for the actual status and crash policy.
class ChildWatches {
    std::vector<HANDLE> processes, critical;
    static bool allRunning(std::span<const HANDLE> handles) noexcept {
        while (!handles.empty()) {
            const auto count = DWORD(std::min<size_t>(handles.size(), MAXIMUM_WAIT_OBJECTS));
            const auto result = count == 1 ? WaitForSingleObject(handles.front(), 0) :
                WaitForMultipleObjects(count, handles.data(), FALSE, 0);
            if (result != WAIT_TIMEOUT) return false;
            handles = handles.subspan(count);
        }
        return true;
    }
public:
    void reserve(size_t capacity) {
        processes.reserve(capacity);
        critical.reserve(capacity);
    }
    void add(const Child& child) {
        processes.push_back(child.process.get());
        if (child.crashBehavior) critical.push_back(child.process.get());
    }
    void remove(const Child& child) {
        std::erase(processes, child.process.get());
        if (child.crashBehavior) std::erase(critical, child.process.get());
    }
    void clear() {
        processes.clear();
        critical.clear();
    }
    bool allRunning() const noexcept { return allRunning(processes); }
    bool criticalRunning() const noexcept { return allRunning(critical); }
    bool awaitingCriticalExit() const noexcept {
        return std::ranges::any_of(critical, [](HANDLE h) { return WaitForSingleObject(h, 0) == WAIT_TIMEOUT; });
    }
    size_t collectLive(std::span<HANDLE> slots, bool& overflow) const {
        // Look one handle beyond the available slots to prove overflow.
        // Exclude zombies from the blocking wait to avoid a busy loop.
        auto prefix = std::span(processes).first(std::min(processes.size(), slots.size() + 1));
        if (allRunning(prefix)) {
            overflow = prefix.size() > slots.size();
            const auto count = std::min(slots.size(), prefix.size());
            std::copy_n(prefix.begin(), count, slots.begin());
            return count;
        }
        size_t count = 0;
        for (auto process : processes) {
            if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) continue;
            if (count == slots.size()) {
                overflow = true;
                return count;
            }
            slots[count++] = process;
        }
        overflow = false;
        return count;
    }
};

class Table {
    struct IdentityCounters {
        LONG pid, auditVersion;
        uint32_t processLimit;
        BootString productVersion{}, releaseType{};
        uint32_t idleExit = 0, idroidJetsam = 0, idroidProfile = 0;
    };
    // One inherited mapping per boot. File mappings may outlive the table,
    // so sharedMemory() returns an alias owning the complete mapped view.
    struct BootState {
        IdentityCounters counters;
        BootSession session;
        persona::Table personas;
        BootMemory memory;
        BootWorkers workers;
        TccTransfers tcc;
        file_extensions::Key fileExtensionKey;
        PosterTransfers posters;
        KeyboardTransfers keyboards;
        uint32_t lastSurface;
    };
    Handle job;
    Handle pidMapping;
    std::shared_ptr<BootState> boot;
    std::vector<Child> children;
    ServiceImageCache serviceImages;
    ChildWatches watches;
    uint32_t processLimit;
    struct IdleManager {
        uint64_t started = GetTickCount64(), hidden = 0, next = 0;
        std::function<bool()> minimized;
        IdleExitHistory history;
    };
    std::unique_ptr<IdleManager> manager;

    uint32_t allocateIdentity(LONG IdentityCounters::* field) {
        auto last = &(boot->counters.*field);
        LONG current = InterlockedCompareExchange(last, 0, 0);
        while (current > 0 && current < INT32_MAX) {
            auto previous = InterlockedCompareExchange(last, current + 1, current);
            if (previous == current) return uint32_t(current + 1);
            current = previous;
        }
        return 0;
    }

    Child* child(uint32_t pid) {
        return childByPid(std::span(children), pid);
    }

public:
    std::shared_ptr<FirmwareIndex> firmware;
    Handle nativeReader;
    // On init, nativePeers contains restricted read handles only. Each extra
    // section has one write handle to transfer to one verified translator.
    std::array<Handle, 2> nativePeers, nativePublishers;
    uint32_t nativeProducer = 0;
    KinfoProc64 initInfo{};
    std::shared_ptr<BootPanel> panel;
    std::shared_ptr<gpu::Channel> graphics;
    GpuMode gpuMode = GpuMode::full;
    bool cpuCompositor = false;
    static constexpr uint32_t initAuditVersion = 1;
    static constexpr uint32_t defaultProcessLimit = 9; // Init plus all live descendants.
    static constexpr uint32_t maximumProcessLimit = BootWorkers::capacity;
    explicit Table(Handle inherited = {}, uint32_t limit = defaultProcessLimit,
                   Handle fileWake = {}, Handle persistWake = {})
        : pidMapping(std::move(inherited)), processLimit(limit) {
        const bool nested = bool(pidMapping);
        if (!nested)
            pidMapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(BootState), nullptr));
        if (!nested) {
            fileWake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            persistWake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        }
        BootMemory::LockEvents events{fileWake.get(), persistWake.get()};
        auto* view = static_cast<BootState*>(MapViewOfFile(pidMapping.get(), FILE_MAP_WRITE, 0, 0,
                                                          sizeof(BootState)));
        boot = std::shared_ptr<BootState>(view,
                   [file = std::move(fileWake), persist = std::move(persistWake)](BootState* view) {
                       if (!view) return;
                       if (file || persist) view->memory.bindLockEvents({});
                       UnmapViewOfFile(view);
                   });
        if (!boot) throw std::runtime_error("cannot map guest boot state");
        if (events.file || events.persist) boot->memory.bindLockEvents(events);
        if (nested) processLimit = boot->counters.processLimit;
        if (processLimit < 2 || processLimit > maximumProcessLimit)
            throw std::runtime_error("invalid guest process limit");
        children.reserve(processLimit - 1);
        watches.reserve(processLimit - 1);
        if (nested) return;
        boot->counters = {1, initAuditVersion, processLimit};
        boot->session = BootSession::create();
        if (!randomBytes(boot->fileExtensionKey.data(), ULONG(boot->fileExtensionKey.size())))
            throw std::runtime_error("cannot initialize sandbox file extensions");
        boot->workers.waitKey = BootSession::create().uuid;
        job.reset(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION config{};
        config.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        config.BasicLimitInformation.ActiveProcessLimit = processLimit - 1;
        if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                             &config, sizeof config))
            throw std::runtime_error("cannot create system process job");
    }

    ~Table() {
        shutdown();
    }

    // Explicitly terminate the session job and wait for all member processes
    // so child logs, data volume handles and IPC pipes are reclaimed before exit.
    void shutdown() noexcept {
        if (!job) return;
        std::array<Handle, maximumProcessLimit + 1> members{};
        size_t memberCount = 0;
        alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST) uint8_t buffer[
            sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + maximumProcessLimit * sizeof(ULONG_PTR)]{};
        auto* list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(buffer);
        if (QueryInformationJobObject(job.get(), JobObjectBasicProcessIdList,
                                      list, sizeof buffer, nullptr)) {
            const auto listed = std::min<size_t>(list->NumberOfProcessIdsInList, members.size());
            for (size_t i = 0; i < listed; ++i) {
                if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(list->ProcessIdList[i])))
                    members[memberCount++].reset(h);
            }
        }
        TerminateJobObject(job.get(), 1);
        std::array<HANDLE, MAXIMUM_WAIT_OBJECTS> handles{};
        DWORD count = 0;
        for (const auto& record : children) {
            boot->workers.retire(record.pid);
            if (record.process && WaitForSingleObject(record.process.get(), 0) == WAIT_TIMEOUT) {
                handles[count++] = record.process.get();
                if (count == handles.size()) {
                    WaitForMultipleObjects(count, handles.data(), TRUE, 5000);
                    count = 0;
                }
            }
        }
        if (count) WaitForMultipleObjects(count, handles.data(), TRUE, 5000);
        for (size_t i = 0; i < memberCount; ++i)
            WaitForSingleObject(members[i].get(), 5000);
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        for (int attempt = 0; attempt < 50; ++attempt) {
            if (!QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation,
                                           &accounting, sizeof accounting, nullptr) ||
                accounting.ActiveProcesses == 0)
                break;
            Sleep(10);
        }
        watches.clear();
        children.clear();
        job.reset();
    }

    uint32_t allocateAuditVersion() { return allocateIdentity(&IdentityCounters::auditVersion); }
    uint32_t limit() const { return processLimit; }
    std::shared_ptr<uint32_t> surfaceCounter() const { return {boot, &boot->lastSurface}; }
    void enableIdleExit(std::function<bool()> minimized, bool trace, bool idroidJetsam = false) {
        if (!job || manager) return;
        manager = std::make_unique<IdleManager>();
        manager->minimized = std::move(minimized);
        boot->counters.idleExit = 1;
        boot->counters.idroidJetsam = idroidJetsam;
        if (trace || bootMetrics()) std::fprintf(stderr, "\nidle-exit-policy enabled=1\n");
    }
    IdleExitSlot* idleSlot(uint32_t pid) {
        return boot->counters.idleExit ? boot->workers.idleSlot(pid) : nullptr;
    }
    bool idleExitEnabled() const { return boot->counters.idleExit != 0; }
    bool idroidJetsamEnabled() const { return boot->counters.idroidJetsam != 0; }
    bool publishManagedWorker(uint32_t pid, DWORD host, bool foreground, const Mounts::Membership& spawn) {
        if (!job || !boot->workers.publish(pid, host, foreground ? spawn_abi::uiFocal : spawn.role)) return false;
        // Publish before resume for RunningBoard's suspended-process queries.
        // A busy metadata table must not abort the spawn. The worker also
        // publishes on load, including after a service proxy changes image.
        if (idroidJetsamEnabled()) boot->workers.publishJetsam(boot->memory, pid, spawn, 1);
        return true;
    }
    Result publishJetsam(uint32_t pid, const Mounts::Membership& spawn) {
        return boot->workers.publishJetsam(boot->memory, pid, spawn);
    }
    Result memoryLimits(uint32_t pid, MemoryStatusLimits& limits, bool set) {
        return boot->workers.memoryLimits(boot->memory, pid, limits, set);
    }
    Result setPriority(uint32_t pid, int32_t priority, uint64_t data, bool assertion) {
        return boot->workers.setPriority(boot->memory, pid, priority, data, assertion);
    }
    Result priorityList(uint32_t pid, std::vector<MemoryStatusPriority>& entries) {
        return boot->workers.priorityList(boot->memory, pid, entries);
    }
    bool protectedRole(IdleExitSlot& slot, uint32_t pid) {
        return boot->workers.protectedRole(slot, pid);
    }
    void manageIdleChildren(bool trace) {
        if (!manager) return;
        const auto now = GetTickCount64();
        auto& m = *manager;
        if (now < m.next) return;
        m.next = now + 1000;
        if (!m.minimized || !m.minimized()) m.hidden = 0;
        else if (!m.hidden) m.hidden = now;
        MEMORYSTATUSEX mem{};
        mem.dwLength = sizeof mem;
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
        if (!GlobalMemoryStatusEx(&mem) || !QueryInformationJobObject(job.get(),
            JobObjectBasicAccountingInformation, &accounting, sizeof accounting, nullptr)) return;
        const auto live = accounting.ActiveProcesses; // iDroid excludes PID 1.
        if (!mem.ullTotalPhys) return;
        const auto available = mem.ullAvailPhys * 100 / mem.ullTotalPhys;
        uint64_t swapPct = 0;
        if (available < 35 && now - m.started >= 60000) {
            SIZE_T pages = 0;
            if (EnumPageFilesW([](LPVOID context, PENUM_PAGE_FILE_INFORMATION page, LPCWSTR) -> BOOL {
                    *static_cast<SIZE_T*>(context) += page->TotalInUse;
                    return TRUE;
                }, &pages)) {
                SYSTEM_INFO system{};
                GetSystemInfo(&system);
                swapPct = pages * uint64_t(system.dwPageSize) * 100 / mem.ullTotalPhys;
            }
        }
        auto policy = IdleExitPolicy::select(now - m.started, m.hidden ? now - m.hidden : 0,
                                            live, mem.ullTotalPhys, available, swapPct, idroidJetsamEnabled());
        IdleExitPolicy::ExtensionBudget extensions;
        if (idroidJetsamEnabled()) {
            unsigned onDemand = 0;
            if (available < 35) {
                for (auto& record : children) {
                    if (record.idle && (IdleExitSlot::load(record.idle->controller) & IdleExitSlot::onDemand) &&
                        WaitForSingleObject(record.process.get(), 0) == WAIT_TIMEOUT) ++onDemand;
                }
            }
            extensions = policy.extensions(mem.ullTotalPhys, available, swapPct, onDemand);
        }
        if (!policy.budget && !extensions.extra) return;
        struct Pick {
            uint64_t since;
            IdleExitSlot* slot;
            uint32_t pid, flags;
            bool suspended, pressure, ordinary;
        };
        std::array<Pick, maximumProcessLimit> picks;
        size_t count = 0;
        // At critical physical or commit headroom keep the full original
        // victim set. Otherwise give recently used daemons one quiet interval.
        constexpr uint64_t reserve = 600ull << 20;
        const bool protectDemand = idroidJetsamEnabled() && mem.ullAvailPhys > reserve &&
                                   mem.ullAvailPageFile > reserve && available >= 3;
        for (auto& record : children) {
            if (record.suspendedThread || !record.identityView ||
                record.crashBehavior || record.needsBootstrap) continue;
            auto slot = record.idle;
            if (!slot || (record.foregroundApplication && !slot->isExtension()) || protectedRole(*slot, record.pid))
                continue;
            auto updates = static_cast<const IdentityUpdates*>(record.identityView.get());
            const auto flags = IdentityUpdates::load(updates->dirtyStatus);
            const bool suspended = slot->isExtension();
            if (protectDemand && !suspended && slot->recentDemand(now, policy.minimumMs)) continue;
            const bool pressure = suspended && (extensions.extra || extensions.shared) &&
                (!extensions.onDemandOnly || (IdleExitSlot::load(slot->controller) & IdleExitSlot::onDemand));
            const auto ordinary = (!suspended || !policy.pressure) ? slot->candidate(now, policy, flags) : 0;
            const auto since = pressure ? slot->candidate(now, {10000, 1, true}, flags) : ordinary;
            if (!since || WaitForSingleObject(record.process.get(), 0) != WAIT_TIMEOUT ||
                !m.history.eligible(slot->load(slot->image), slot->load(slot->started))) continue;
            picks[count++] = {since, slot, record.pid, flags, suspended, pressure, ordinary != 0};
        }
        std::sort(picks.begin(), picks.begin() + count, [](auto& a, auto& b) {
            return a.pressure != b.pressure ? a.pressure : a.since < b.since;
        });
        for (size_t i = 0; i < count && (policy.budget || extensions.extra); ++i) {
            auto& pick = picks[i];
            const bool extra = pick.pressure && extensions.extra;
            const bool shared = !extra && pick.pressure && extensions.shared && policy.budget;
            if (!extra && !shared && !(pick.ordinary && policy.budget)) continue;
            if (!pick.slot->grant(pick.since, now, pick.flags)) continue;
            if (extra) --extensions.extra;
            else {
                if (shared) --extensions.shared;
                --policy.budget;
            }
            if (pick.suspended) wakeSuspended(pick.pid);
            if (trace || bootMetrics()) std::fprintf(stderr,
                "\nidle-exit-request pid=%u live=%lu clean_ms=%llu pressure=%d avail_pct=%llu swap_pct=%llu suspended_appex=%d\n",
                pick.pid, live, now - pick.since, int(policy.pressure || extra), available, swapPct, int(pick.suspended));
        }
    }
    const BootSession& session() const { return boot->session; }
    // Set by verified launchd before its first spawn. A child does not
    // inherit the policy path, and idle exit can be independently disabled.
    void markIdroidProfile() { boot->counters.idroidProfile = 1; }
    bool idroidProfile() const { return boot->counters.idroidProfile != 0; }
    BootString& bootString(bool productVersion) {
        return productVersion ? boot->counters.productVersion : boot->counters.releaseType;
    }
    std::shared_ptr<BootMemory> sharedMemory() const { return {boot, &boot->memory}; }
    persona::Table& personas() { return boot->personas; } // Writers require BootMemory::Lock.
    TccTransfers& tccTransfers() { return boot->tcc; } // Requires BootMemory::Lock.
    const file_extensions::Key& fileExtensionKey() const { return boot->fileExtensionKey; }
    BootWorkers::ContainerUpdate* containerSlot(uint32_t pid) { return boot->workers.containerSlot(pid); }
    Result assignContainer(uint32_t pid, uint32_t version, std::string_view path) {
        using namespace idroid::darwin;
        BootMemory::Lock lock(boot->memory, 100);
        if (!lock.owner) return {EAGAIN_, true};
        auto slot = containerSlot(pid);
        if (!slot) return {ESRCH_, true};
        if (path.size() >= slot->path.size()) return {ENAMETOOLONG_, true};
        slot->pid = pid;
        slot->version = version;
        path.copy(slot->path.data(), path.size());
        slot->path[path.size()] = 0;
        std::atomic_ref(slot->revision).fetch_add(1);
        return {0};
    }
    PosterTransfers& posterTransfers() { return boot->posters; } // Requires BootMemory::Lock.
    KeyboardTransfers& keyboardTransfers() { return boot->keyboards; } // Requires BootMemory::Lock.
    bool full() const { return children.size() >= processLimit - 1; }
    bool hasChildren() const { return !children.empty(); }
    bool live(uint32_t pid) const {
        const auto* record = childByPid(std::span(children), pid);
        return record && !record->exitCode();
    }
    bool has(uint32_t pid, uint32_t* execVersion = nullptr) {
        auto record = child(pid);
        if (record && execVersion) *execVersion = record->execVersion();
        return record != nullptr;
    }
    std::shared_ptr<void> peerExitHandle(uint32_t pid) {
        return job ? nullptr : boot->workers.open(pid);
    }
    LONG* workerSuspendCounter(uint32_t pid) {
        return job ? nullptr : boot->workers.suspendCounter(pid);
    }
    Handle duplicateBootMapping() const { return duplicate(pidMapping.get()); }
    Handle suspensionEvent(uint32_t pid) const { return boot->workers.suspensionEvent(pid); }
    void wakeSuspended(uint32_t pid) const { boot->workers.wakeSuspended(pid); }
    Result peerSuspend(uint32_t pid) {
        return job ? Result{idroid::darwin::ESRCH_, true} : boot->workers.suspend(pid);
    }
    Result peerResume(uint32_t pid) {
        return job ? Result{idroid::darwin::ESRCH_, true} : boot->workers.resume(pid);
    }
    Result peerTerminate(uint32_t pid) {
        return job ? Result{idroid::darwin::ESRCH_, true} : boot->workers.terminate(pid);
    }
    Result terminateChild(uint32_t pid) {
        using namespace idroid::darwin;
        auto record = child(pid);
        if (!record || record->exitCode()) return {ESRCH_, true};
        if (!TerminateProcess(record->process.get(), guestSignalTag | DWORD(GuestSignal::kill)))
            return {ESRCH_, true};
        return {0};
    }
    Result exitReason(uint32_t pid, ExitReasonInfo& info, Bytes& data) {
        using namespace idroid::darwin;
        auto record = child(pid);
        if (!record) return {ESRCH_, true};
        auto code = record->exitCode();
        if (!code || (*code & 255) != DWORD(GuestSignal::abort) || !record->identityView)
            return {ENOENT_, true};
        const auto kind = exitKind(*code);
        if (kind != guestSignalTag && kind != guestCrashTag) return {ENOENT_, true};
        auto updates = static_cast<const IdentityUpdates*>(record->identityView.get());
        if (!IdentityUpdates::load(updates->exitReasonReady)) return {ENOENT_, true};
        info = updates->exitReason;
        if (info.dataSize > updates->exitData.size()) return {EIO_, true};
        data = Bytes(updates->exitData).first(info.dataSize);
        return {0};
    }
    Result workerRole(uint32_t pid, std::optional<uint32_t> requested = std::nullopt) {
        return boot->workers.role(pid, requested);
    }
    Result darwinRole(uint32_t pid) {
        auto record = child(pid);
        if (!record) return {idroid::darwin::ESRCH_, true};
        if (job) if (auto role = workerRole(pid); !role.error) return role;
        return {record->foregroundApplication ? spawn_abi::uiFocal : 0u};
    }
    const Mounts::Membership* membership(uint32_t pid) {
        auto record = child(pid);
        return record ? &record->membership : nullptr;
    }
    bool liveMember(uint64_t id) const {
        return std::ranges::any_of(children, [=](const Child& record) {
            auto& ids = record.membership.ids;
            return std::ranges::find(ids, id) != ids.end() && !record.exitCode();
        });
    }
    Result signing(uint32_t pid, QueryIdentity& output, SigningQuery query, bool requireLive = false) {
        auto record = child(pid);
        if (!record || (requireLive && record->exitCode())) return {idroid::darwin::ESRCH_, true};
        if (record->identityView) {
            auto updates = static_cast<const IdentityUpdates*>(record->identityView.get());
            auto result = updates->read(output, query);
            if (result.error || result.value) return result;
        }
        output = QueryIdentity::from(record->signing, query, record->auditVersion);
        output.info = record->info;
        output.image = record->image;
        return {0};
    }
    Result childInfo(uint32_t pid, bool includeZombie, ProcShortInfo& brief, ProcBsdWithUniqueInfo* detail) {
        auto record = child(pid);
        if (!record) return {idroid::darwin::ESRCH_, true};
        QueryIdentity current;
        auto result = signing(pid, current, SigningQuery::status);
        if (result.error) return result;
        return record->describe(current, includeZombie, brief, detail);
    }
    Result dirtyStatus(uint32_t pid) {
        // Like proc_find_zombref for PROC_DIRTYCONTROL_GET, keep the last
        // published state accessible until this exact child is reaped.
        auto record = child(pid);
        if (!record || !record->identityView) return {idroid::darwin::ESRCH_, true};
        const auto updates = static_cast<const IdentityUpdates*>(record->identityView.get());
        return {IdentityUpdates::load(updates->dirtyStatus) & proc_dirty::visible};
    }
    std::optional<MemoryStatusPriority> memoryStatusPriority(uint32_t pid) {
        auto record = child(pid);
        if (!record || !record->identityView) return {};
        const auto updates = static_cast<const IdentityUpdates*>(record->identityView.get());
        auto priority = record->membership.jetsamPriority;
        MemoryStatusPriority info{pid, priority < 0 ? MemoryStatusPriority::defaultPriority : priority};
        const bool exited = record->exitCode().has_value();
        // XNU reports the recorded limit field for a zombie, with 0 for the default.
        if (exited) info.limitMiB = 0;
        info.observe(IdentityUpdates::load(updates->dirtyStatus), !exited && bool(record->suspendedThread));
        return info;
    }
    template<class Grant>
    void observeProxyExec(uint32_t pid, uint32_t version, Grant grant) {
        auto record = child(pid);
        if (!record || !record->signing.serviceProxy || !version || record->reviewedExec == version) return;
        QueryIdentity image{};
        if (signing(pid, image, SigningQuery::cdHash, true).error || image.auditVersion != version) return;
        record->reviewedExec = version;
        if (foregroundReplacement(image, pid, version) && grant(BootAudit{pid, 501, 501, version})) {
            record->foregroundApplication = true;
            if (job) workerRole(pid, spawn_abi::uiFocal);
        } else if (record->foregroundApplication) {
            record->foregroundApplication = false;
            if (job) workerRole(pid, 0);
        }
    }
    std::optional<int> status(uint32_t pid, uint32_t* execVersion = nullptr) {
        auto record = child(pid);
        if (!record) return {};
        auto status = record->status();
        // Load after the handle check to include a final exec before exit.
        if (execVersion) *execVersion = record->execVersion();
        return status;
    }
    Result signal(uint32_t pid, int signal) {
        using namespace idroid::darwin;
        auto record = child(pid);
        if (!record) return {ESRCH_, true};
        if (!signal) return {0};
        if (signal != 19) return {ENOTSUP_, true}; // SIGCONT
        if (record->status()) return {ESRCH_, true};
        if (record->needsBootstrap) return {ENOTSUP_, true};
        if (record->suspendedThread) {
            if (ResumeThread(record->suspendedThread.get()) == DWORD(-1)) return {EIO_, true};
            record->suspendedThread.reset();
        }
        return {0};
    }
    std::optional<CriticalExit> criticalExit() const noexcept {
        if (watches.criticalRunning()) return {};
        for (const auto& child : children) {
            if (!child.crashBehavior) continue;
            if (auto code = child.exitCode())
                if (auto fatal = child.criticalExit(*code)) return fatal;
        }
        return {};
    }
    bool awaitingCriticalExit() const noexcept {
        return watches.awaitingCriticalExit();
    }
    bool liveGroup(uint32_t group, uint32_t session) const {
        return std::ranges::any_of(children, [&](const Child& child) {
            return child.group == group && child.session == session &&
                   WaitForSingleObject(child.process.get(), 0) == WAIT_TIMEOUT;
        });
    }
    bool idleUntil(std::chrono::steady_clock::time_point when, HANDLE message, HANDLE timer = nullptr) const {
        using namespace std::chrono;
        std::array<HANDLE, MAXIMUM_WAIT_OBJECTS> handles;
        // Reserve the message slot. For large sessions the caller polls all
        // child states on each wake, including handles beyond the Win32 limit.
        const auto slots = handles.size() - (message ? 1u : 0u);
        bool overflow = false;
        DWORD count = DWORD(watches.collectLive(std::span(handles).first(slots), overflow));
        if (!count) return false;
        const auto messageIndex = count;
        if (message && count < handles.size()) handles[count++] = message;
        // A millisecond timeout can cost a full Windows tick during early
        // boot. Use the scheduler's timer only in a spare slot. Never evict
        // a process or consume a message to make room for the deadline.
        if (timer && count < handles.size() && when != steady_clock::time_point::max()) {
            using Tick = duration<int64_t, std::ratio<1, 10000000>>;
            LARGE_INTEGER due{};
            due.QuadPart = -ceil<Tick>(when - steady_clock::now()).count();
            if (due.QuadPart >= 0) return false;
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                handles[count] = timer;
                const auto result = WaitForMultipleObjects(count + 1, handles.data(), FALSE, INFINITE);
                if (result != WAIT_FAILED) return message && result == WAIT_OBJECT_0 + messageIndex;
            }
        }
        auto remaining = ceil<milliseconds>(when - steady_clock::now()).count();
        if (remaining <= 0) return false;
        auto result = WaitForMultipleObjects(count, handles.data(), FALSE,
                                             DWORD(std::min<int64_t>(remaining, overflow ? 10 : INFINITE - 1)));
        return messageIndex < count && result == WAIT_OBJECT_0 + messageIndex;
    }

    template<class Write>
    std::optional<Result> wait(int32_t selector, uint32_t group, bool noHang, Write write) {
        using namespace idroid::darwin;
        bool found = false;
        auto first = children.begin(), last = children.end();
        if (selector == -1 && children.size() > 1 && watches.allRunning()) {
            if (noHang) return Result{0};
            return std::nullopt;
        }
        if (selector > 0) {
            // Monotonic PIDs are unique even while a zombie awaits reap.
            auto record = child(uint32_t(selector));
            if (!record) return Result{ECHILD_, true};
            first += record - children.data();
            last = first + 1;
        }
        for (auto it = first; it != last; ++it) {
            if (selector <= 0 && selector != -1 &&
                it->group != (selector == 0 ? group : uint32_t(-int64_t(selector)))) continue;
            found = true;
            auto status = it->status();
            if (!status) continue;
            auto pid = it->pid;
            if (!write(pid, *status, it->execVersion())) return Result{EFAULT_, true};
            if (manager && *status == int(GuestSignal::kill)) {
                if (auto slot = it->idle) {
                    if (auto when = slot->load(slot->accepted)) {
                        manager->history.record(slot->load(slot->image), when);
                        std::fprintf(stderr, "\nidle-exit-reaped pid=%u status=%d\n", pid, *status);
                    }
                }
            }
            if (job) boot->workers.retire(pid);
            if (job && it->signing.identifier == KeyboardContainer::clientId) {
                BootMemory::Lock lock(boot->memory, 1);
                if (lock.owner) boot->keyboards.retire(pid);
            }
            if (job && (it->signing.identifier == PosterDirectory::boardId ||
                it->signing.identifier == PosterDirectory::springId ||
                std::ranges::any_of(codesign::systemExtensions, [&](const auto& ext) {
                    return ext.cryptexBundle.empty() && ext.identifier == it->signing.identifier;
                }))) {
                BootMemory::Lock lock(boot->memory, 1);
                if (lock.owner) boot->posters.retire(pid);
            }
            watches.remove(*it);
            children.erase(it);
            return Result{pid};
        }
        if (!found) return Result{ECHILD_, true};
        if (noHang) return Result{0};
        return std::nullopt;
    }

    template<class BootstrapGrant, class ForegroundGrant, class BindWorker>
    Result create(const std::filesystem::path& root, const std::filesystem::path& dataRoot,
                  std::string_view guest, Startup state,
                  const std::vector<std::string>& argv, const std::vector<std::string>& env,
                  std::span<const BootDescriptor> descriptors, BootstrapGrant grantBootstrap, ForegroundGrant grantForeground,
                  BindWorker bindWorker,
                  const std::shared_ptr<const codesign::BootTrust>& trust, const Mounts* application,
                  bool suspended, bool wantsBootstrap, const spawn_abi::Policy& policy, bool trace,
                  const std::shared_ptr<SharedEntry>& entry,
                  const std::vector<std::string>& systemEnv = {}) {
        using namespace idroid::darwin;
        using Clock = std::chrono::steady_clock;
        const bool measure = state.parent == 1 && bootMetrics();
        auto stamp = [measure] { return measure ? Clock::now() : Clock::time_point{}; };
        const auto start = stamp();
        if (full()) {
            if (trace) std::fprintf(stderr, " child-table-full=%zu/%u", children.size(), processLimit - 1);
            return {EAGAIN_, true};
        }
        inbox::Entry program;
        const bool service = !application && state.parent == 1 && policy.systemService() &&
                             !policy.systemApplication() && !policy.systemExtension;
        std::string_view installedHash;
        if (application) {
            std::filesystem::path target;
            auto allowed = application->spawnHelpers.find(std::string(guest));
            if (allowed == application->spawnHelpers.end()) return {EACCES_, true};
            installedHash = allowed->second;
            if (auto resolved = applicationExecutable(application->bundle, guest, target); resolved.error) return resolved;
            if (!openMountedImage(target, program)) return {ENOENT_, true};
        } else if (auto resolved = serviceImages.openSystem(root, dataRoot, guest, policy.systemApplication(), service, program);
                   resolved.error) return resolved;
        const auto opened = stamp();
        Mounts::Signing signing;
        ProcessImage initialImage{};
        try {
            auto file = readMountedImage(program);
            if (application && !matchesInstalledImage(file, installedHash)) {
                if (trace) std::fprintf(stderr, " invalid-installed-helper");
                return {EACCES_, true};
            }
            auto mode = application && root.empty() ? LoadMode::embedded : LoadMode::dynamic;
            auto inspected = serviceImages.inspect(file, mode, trust, guest, root, service);
            initialImage = inspected.image;
            auto& checked = inspected.signing;
            if (policy.systemApplication() &&
                (application || !trust || !trust->matchesSystemLaunchProfile() || !wantsBootstrap ||
                 !validSystemLaunchRole(guest, false, state.foregroundApplication, state.membership.role) ||
                 !state.posixCredentials || !state.launchPersona ||
                 !spawn_abi::mobileGroups(state.credentials) ||
                 (!policy.container.empty() && !spawn_abi::applicationContainer(policy.container)) ||
                 !checked.allowsSystemApplication(guest, state.parent, policy.container, policy.signingIdentifier) ||
                 (!policy.container.empty() &&
                  verifyApplicationContainerMetadata(dataRoot, policy.container, checked.identity.identifier).error))) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=system-application-image");
                return {EACCES_, true};
            }
            if (policy.systemExtension && (application || !trust || !trust->matchesSystemLaunchProfile() ||
                !validSystemLaunchRole(guest, true, state.foregroundApplication, state.membership.role) ||
                !policy.systemService() || policy.replace || !wantsBootstrap || !state.posixCredentials ||
                !state.launchPersona || !spawn_abi::mobileGroups(state.credentials) ||
                !checked.allowsSystemExtension(guest, state.parent, policy.signingIdentifier) ||
                verifyPluginContainer(dataRoot, policy.container, checked.identity.identifier, env, trace).error)) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=system-extension");
                return {EACCES_, true};
            }
            signing = std::move(checked.identity);
            if (inspected.signedImage && !(signing.flags & codesign::bootStatusSigned)) {
                if (trace) std::fprintf(stderr, " invalid-system-image-signature");
                return {8, true}; // Darwin ENOEXEC.
            }
            if ((state.posixCredentials || state.launchPersona) && !(signing.flags & codesign::bootStatusPlatform)) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=credential-image");
                return {EACCES_, true};
            }
            if (state.foregroundApplication && !(signing.flags & codesign::bootStatusPlatform)) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=app-default-image");
                return {EACCES_, true};
            }
            if (state.portHardLimit && !(signing.flags & codesign::bootStatusPlatform)) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=port-limit-image");
                return {EACCES_, true};
            }
            if (policy.systemApplication()) {
                if (trace) std::fprintf(stderr, " system-application-image-category=%u",
                                        unsigned(checked.member->constraintCategory));
            } else if (policy.systemExtension) {
                if (trace) std::fprintf(stderr, " system-extension-category=4");
            } else if (policy.systemService()) {
                // Only a verified System Mode init can request this path.
                // The pinned image was opened below the read-only guest root.
                if (!checked.allowsSystemService(state.parent)) {
                    if (trace) std::fprintf(stderr, " unsupported-spawn-policy=system-service-image");
                    return {ENOTSUP_, true};
                }
                if (trace) std::fprintf(stderr, " system-service-image-category=%u",
                                        unsigned(checked.member->constraintCategory));
            } else if (checked.hasImplicitConstraint() || checked.embedded != codesign::EmbeddedLaunchPolicy::none) {
                if (trace) std::fprintf(stderr, " unsupported-spawn-policy=image-launch-constraint");
                return {ENOTSUP_, true};
            }
        } catch (const std::runtime_error&) {
            return {8, true}; // Darwin ENOEXEC.
        }
        if (policy.daemonScheduling() && wantsBootstrap && !state.registeredBootstrap)
            return {ENOTSUP_, true};
        state.systemService = !application && state.parent == 1 && policy.systemService();
        state.systemApplication = policy.systemApplication();
        const bool proxy = state.systemService && !state.credentials.uid && !state.credentials.gid &&
                           guest == "/usr/libexec/xpcproxy" && signing.serviceProxy;
        if (auto unsupported = policy.unsupportedBehavior(proxy)) {
            if (trace) std::fprintf(stderr, " unsupported-spawn-policy=%s", unsupported);
            return {ENOTSUP_, true};
        }
        std::string strings(guest);
        strings.push_back(0);
        if (application) {
            state.applicationChild = 1;
            state.networkMode = uint32_t(application->network);
            for (const auto& path : {application->home, application->bundle}) {
                auto utf8 = path.u8string();
                strings.append(reinterpret_cast<const char*>(utf8.data()), utf8.size());
                strings.push_back(0);
            }
            strings += application->bundleIdentifier;
            strings.push_back(0);
        } else if (state.networkMode > uint32_t(NetworkMode::client) ||
                   (state.networkMode && state.clock.divisor != 1)) {
            return {EINVAL_, true};
        }
        state.systemApplicationMetadata = policy.systemExtension ? 2u : state.systemApplication;
        if (state.systemApplicationMetadata) {
            strings += policy.container;
            strings.push_back(0);
            strings += policy.signingIdentifier;
            strings.push_back(0);
        }
        std::vector<std::string> mergedEnv;
        const auto& effectiveEnv = (!application && !systemEnv.empty()) ? (mergedEnv = env, mergeSystemEnvironment(mergedEnv, systemEnv), mergedEnv) : env;
        for (const auto* vector : {&argv, &effectiveEnv}) {
            for (const auto& value : *vector) {
                strings += value;
                strings.push_back(0);
            }
        }
        if (!application) {
            for (const auto& value : systemEnv) {
                strings += value;
                strings.push_back(0);
            }
        }
        if (strings.size() > maxText) return {7, true}; // Darwin E2BIG.
        const auto checked = stamp();
        state.pid = allocateIdentity(&IdentityCounters::pid);
        state.auditVersion = application ? 0 : allocateAuditVersion();
        state.processUniqueId = makeProcessUniqueId();
        if (!state.pid || (!application && !state.auditVersion)) return {EAGAIN_, true};
        if (state.group == childIdentity) state.group = state.pid;
        if (state.session == childIdentity) state.session = state.pid;
        state.arguments = uint32_t(argv.size());
        state.environment = uint32_t(effectiveEnv.size());
        state.systemEnvironment = application ? 0u : uint32_t(systemEnv.size());
        state.textBytes = uint32_t(strings.size());
        if (!Files::validBootFiles(descriptors)) return {EINVAL_, true};
        BootAudit audit{state.pid, state.credentials.uid, state.credentials.gid, state.auditVersion};
        Handle panelWriter, panelWake;
        std::array<gpu::Handle, 4> gpuHandles;
        if (!application) {
            state.gpuMode = gpuMode;
            state.cpuCompositor = cpuCompositor;
        }
        if (graphics && !application && state.parent == 1 && (state.systemService || state.systemApplication)) {
            if (proxy || graphicsAccess(gpuMode, cpuCompositor, guest, signing) != GraphicsAccess::none)
                gpuHandles = graphics->inherit(state.graphics);
            if (trace && cpuCompositor && guest == "/usr/libexec/backboardd")
                std::fprintf(stderr, " compositor=software");
        }
        if (panel && panel->handle() && (proxy || (state.systemService && guest == "/usr/libexec/backboardd"))) {
            panelWriter = duplicate(panel->handle());
            if (!panelWriter) return {EAGAIN_, true};
            state.panelMapping = uintptr_t(panelWriter.get());
            if (panel->wakeEvent()) {
                HANDLE copy = nullptr;
                if (DuplicateHandle(GetCurrentProcess(), panel->wakeEvent(), GetCurrentProcess(),
                                    &copy, EVENT_MODIFY_STATE, TRUE, 0)) {
                    panelWake.reset(copy);
                    state.panelWake = uintptr_t(copy);
                }
            }
        }
        auto endpoint = wantsBootstrap ? grantBootstrap(audit, proxy) : BootstrapEndpoint{};
        const bool needsBootstrap = wantsBootstrap && !endpoint.name;
        if (needsBootstrap && (!suspended || state.systemApplication)) return {ENOTSUP_, true};
        auto executableHandle = duplicate(program.handle);
        Handle section;
        if (entry) {
            HANDLE inheritedEntry = nullptr;
            DWORD rights = FILE_MAP_READ | ((entry->protection & 2) ? FILE_MAP_WRITE : 0);
            if (application || !DuplicateHandle(GetCurrentProcess(), entry->section.get(), GetCurrentProcess(),
                                                &inheritedEntry, rights, TRUE, 0)) return {EAGAIN_, true};
            section.reset(inheritedEntry);
            state.entryMapping = uintptr_t(inheritedEntry);
            state.entryLength = entry->length;
            state.entryProtection = entry->protection;
        }
        auto counter = application ? Handle{} : duplicateBootMapping();
        if (!application && !counter) return {EAGAIN_, true};
        state.pidMapping = uintptr_t(counter.get());
        // Optional host-only hints follow the boot mapping, never an app grant.
        const auto events = counter ? boot->memory.lockEvents() : BootMemory::LockEvents{};
        auto fileWake = duplicate(events.file), persistWake = duplicate(events.persist);
        state.fileWake = uintptr_t(fileWake.get());
        state.persistWake = uintptr_t(persistWake.get());
        View identityView;
        Handle identityWriter;
        if (!application) {
            Handle identity(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                               sizeof(IdentityUpdates), nullptr));
            if (!identity) return {ENOMEM_, true};
            identityView.reset(MapViewOfFile(identity.get(), FILE_MAP_READ, 0, 0, sizeof(IdentityUpdates)));
            if (!identityView) return {ENOMEM_, true};
            HANDLE writer = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), identity.get(), GetCurrentProcess(), &writer,
                                 FILE_MAP_WRITE, TRUE, 0)) return {EAGAIN_, true};
            identityWriter.reset(writer);
            state.identityMapping = uintptr_t(writer);
        }
        Handle index;
        if (!application && firmware && firmware->handle()) index = duplicate(firmware->handle());
        state.firmwareMapping = uintptr_t(index.get());
        Handle bodies;
        if (!application && state.parent == 1 && nativeReader)
            bodies = duplicate(nativeReader.get());
        state.nativeMapping = uintptr_t(bodies.get());
        std::array<Handle, 2> peerCopies;
        if (bodies) {
            // The system service branch above verified allowsSystemService
            // against the pinned image. Reserve the second section for the
            // proxy path so early one-shot utilities cannot take both.
            constexpr auto trusted = codesign::bootStatusPlatform | codesign::bootStatusSigned |
                                     codesign::bootStatusValid;
            const bool eligible = state.systemService && !state.systemApplicationMetadata &&
                (signing.flags & trusted) == trusted && (!signing.serviceProxy || proxy);
            for (size_t i = 0; i < nativePeers.size(); ++i) {
                if (!nativePeers[i]) continue;
                bool publish = eligible && i == size_t(proxy) && nativePublishers[i];
                peerCopies[i] = duplicate(publish ? nativePublishers[i].get() : nativePeers[i].get());
                if (!peerCopies[i]) continue;
                if (publish) state.nativeProducer = uint32_t(i + 1);
                state.nativePeers[i] = uintptr_t(peerCopies[i].get());
            }
        }
        auto trustHandle = trust ? duplicate(trust->handle()) : Handle{};
        if (!executableHandle || (trust && !trustHandle)) return {EAGAIN_, true};
        state.executable = uintptr_t(executableHandle.get());
        state.trustMapping = uintptr_t(trustHandle.get());
        state.trustBytes = trust ? uint32_t(trust->size()) : 0;
        auto bootstrapInput = duplicate(endpoint.input.get());
        auto bootstrapOutput = duplicate(endpoint.output.get());
        if (endpoint.name && (!bootstrapInput || !bootstrapOutput)) return {EAGAIN_, true};
        state.bootstrapName = endpoint.name;
        state.secondaryBootstrap = endpoint.second;
        state.bootstrapInput = uintptr_t(bootstrapInput.get());
        state.bootstrapOutput = uintptr_t(bootstrapOutput.get());
        Handle bootstrapWake;
        HANDLE reader = nullptr;
        if (endpoint.wake && DuplicateHandle(GetCurrentProcess(), endpoint.wake.get(), GetCurrentProcess(),
                                             &reader, SYNCHRONIZE, TRUE, 0)) {
            bootstrapWake.reset(reader);
            state.bootstrapWake = uintptr_t(reader);
        }
        state.descriptorCount = uint32_t(descriptors.size());
        auto bytes = DWORD(sizeof state + descriptors.size_bytes() + strings.size());
        Handle memory(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, bytes, nullptr));
        if (!memory) return {ENOMEM_, true};
        View view(MapViewOfFile(memory.get(), FILE_MAP_WRITE, 0, 0, bytes));
        if (!view) return {ENOMEM_, true};
        auto writable = const_cast<uint8_t*>(static_cast<const uint8_t*>(view.get()));
        std::memcpy(writable, &state, sizeof state);
        if (!descriptors.empty()) std::memcpy(writable + sizeof state, descriptors.data(), descriptors.size_bytes());
        std::memcpy(writable + sizeof state + descriptors.size_bytes(), strings.data(), strings.size());
        HANDLE copy = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), memory.get(), GetCurrentProcess(), &copy,
                             FILE_MAP_READ, TRUE, 0)) return {EAGAIN_, true};
        Handle shared(copy);
        const auto prepared = stamp();
        auto out = duplicate(GetStdHandle(STD_OUTPUT_HANDLE)), err = duplicate(GetStdHandle(STD_ERROR_HANDLE));
        if ((trace || bootMetrics()) && !application && state.parent == 1) {
            std::wstring directory(32768, 0);
            auto size = GetEnvironmentVariableW(L"IUWP_BOOT_TRACE_DIR", directory.data(), DWORD(directory.size()));
            if (size && size < directory.size()) {
                directory.resize(size);
                auto log = std::filesystem::path(directory) / (std::to_wstring(state.pid) + L".stderr.log");
                SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
                Handle stream(CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &security,
                                          CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
                if (stream) {
                    err = std::move(stream);
                    state.privateWorkerTrace = 1;
                    std::memcpy(writable, &state, sizeof state);
                }
            }
        }
        const auto redirectedAt = stamp();
        std::vector<HANDLE> inherited{shared.get(), executableHandle.get()};
        if (counter) inherited.push_back(counter.get());
        if (fileWake) inherited.push_back(fileWake.get());
        if (persistWake) inherited.push_back(persistWake.get());
        if (identityWriter) inherited.push_back(identityWriter.get());
        if (panelWriter) inherited.push_back(panelWriter.get());
        if (panelWake) inherited.push_back(panelWake.get());
        for (const auto& h : gpuHandles) if (h) inherited.push_back(h.get());
        if (section) inherited.push_back(section.get());
        if (index) inherited.push_back(index.get());
        if (bodies) inherited.push_back(bodies.get());
        for (const auto& peer : peerCopies) if (peer) inherited.push_back(peer.get());
        if (trustHandle) inherited.push_back(trustHandle.get());
        if (out) inherited.push_back(out.get());
        if (err) inherited.push_back(err.get());
        if (bootstrapInput && bootstrapOutput) {
            inherited.push_back(bootstrapInput.get());
            inherited.push_back(bootstrapOutput.get());
            if (bootstrapWake) inherited.push_back(bootstrapWake.get());
        }
        SIZE_T attrBytes = 0;
        // Descendants automatically join their parent's Windows Job. Only
        // the root owns the Job handle so its exit always tears down the tree.
        DWORD attributeCount = job ? 2 : 1;
        InitializeProcThreadAttributeList(nullptr, attributeCount, 0, &attrBytes);
        std::vector<uint8_t> storage(attrBytes);
        auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attributes, attributeCount, 0, &attrBytes)) return {EAGAIN_, true};
        std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)>
            owned(attributes, DeleteProcThreadAttributeList);
        HANDLE owner = job.get();
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                       inherited.size() * sizeof(HANDLE), nullptr, nullptr) ||
            (owner && !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &owner,
                                       sizeof owner, nullptr, nullptr))) return {EAGAIN_, true};

        std::wstring host(32768, 0);
        auto length = GetModuleFileNameW(nullptr, host.data(), DWORD(host.size()));
        if (!length || length >= host.size()) return {EIO_, true};
        host.resize(length);
        auto rootArgument = root.empty() ? std::wstring{} : (root / L".").wstring();
        auto command = L"iuwp --system-child " + std::to_wstring(uintptr_t(shared.get())) + L" " +
            std::to_wstring(bytes) + L" \"" + rootArgument + (trace ? L"\" 1" : L"\" 0");
        if (!dataRoot.empty()) command += L" \"" + (dataRoot / L".").wstring() + L"\"";
        wchar_t system[MAX_PATH]{};
        length = GetSystemWindowsDirectoryW(system, MAX_PATH);
        if (!length || length >= MAX_PATH) return {EIO_, true};
        std::wstring environment = L"SystemRoot=";
        environment += system;
        environment.push_back(0);

        // These host-only directories never enter the Darwin environment.
        auto forwardDirectory = [&](const wchar_t* name) {
            auto size = GetEnvironmentVariableW(name, nullptr, 0);
            if (size > 1 && size < 32768) {
                std::wstring directory(size, 0);
                if (GetEnvironmentVariableW(name, directory.data(), size) == size - 1) {
                    environment += name;
                    environment += L'=';
                    environment += directory; // includes the terminating NUL
                }
            }
        };
        if (!application && state.parent == 1 && (state.systemService || state.systemApplication))
            forwardDirectory(L"IUWP_BOOT_COREML");
#if defined(__x86_64__) || defined(_M_X64)
        if (!application) {
            forwardDirectory(L"IUWP_DYLD_RECORD");
            forwardDirectory(L"IUWP_DYLD_PREWARM");
        }
#endif

        if (state.systemService && state.parent == 1 && !application && limit() > 64 && bootCpuHeadroom()) {
            environment += L"IUWP_BOOT_CPU_HEADROOM=1";
            environment.push_back(0);
        }

        if (trace) {
            wchar_t value[2]{};
            if (GetEnvironmentVariableW(L"IUWP_TRACE_SURFACE_PIXELS", value, 2) == 1 && value[0] == L'1') {
                environment += L"IUWP_TRACE_SURFACE_PIXELS=1";
                environment.push_back(0);
            }
        }
        // Keep guest PC sampling out of the low-rate mode.
        if ((trace || bootMetrics()) && !application) {
            if (bootMetrics()) {
                environment += L"IUWP_BOOT_METRICS=1";
                environment.push_back(0);
            }
            for (auto name : {L"IUWP_PROFILE_TRANSLATION", L"IUWP_PROFILE_GUEST"}) {
                if (!trace && std::wstring_view(name) == L"IUWP_PROFILE_GUEST") continue;
                wchar_t value[2]{};
                if (GetEnvironmentVariableW(name, value, 2) == 1 && value[0] == L'1') {
                    environment += name;
                    environment += L"=1";
                    environment.push_back(0);
                }
            }
        }

        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof startup;
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = out.get();
        startup.StartupInfo.hStdError = err.get();
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION process{};
        // CREATE_NO_WINDOW still starts a console host for each console worker.
        // A launchd service with redirected streams only needs the inherited
        // handles above. Keep the existing console behavior for interactive I/O.
        auto redirected = [](HANDLE stream) {
            const auto type = GetFileType(stream);
            return type == FILE_TYPE_DISK || type == FILE_TYPE_PIPE;
        };
        const bool detached = state.systemService && state.parent == 1 &&
                              out && err && redirected(out.get()) && redirected(err.get());
        DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT |
                      (detached ? DETACHED_PROCESS : CREATE_NO_WINDOW);
        // Leave CPU priority boosts enabled for adaptive workers. Their
        // scheduling remains local to Windows, independent of Mach importance.
        if (policy.processType == spawn_abi::daemonAdaptive) flags |= NORMAL_PRIORITY_CLASS;
        // xpcproxy changes its guest image in place, so the background
        // scheduling class stays with the daemon after exec.
        if (policy.processType == spawn_abi::daemonBackground) flags |= BELOW_NORMAL_PRIORITY_CLASS;
        // Bind the initial audit generation only after successful creation,
        // before either the child or the caller can act on this launch.
        const bool publishWorker = job && !application && state.parent == 1 &&
                                   (state.systemService || state.systemApplication);
        if (suspended || state.systemApplication || publishWorker) flags |= CREATE_SUSPENDED;
        const auto configured = stamp();
        if (!CreateProcessW(host.c_str(), command.data(), nullptr, nullptr, TRUE, flags,
                            environment.data(), system, &startup.StartupInfo, &process)) return {EAGAIN_, true};
        // Never reassign a section. A producer can die with a partially
        // filled slot, which must remain unpublished for this session.
        if (state.nativeProducer) nativePublishers[state.nativeProducer - 1].reset();
        const auto created = stamp();
        Handle thread(process.hThread);
        Handle worker(process.hProcess);
        if (publishWorker && !suspended && state.systemService && limit() > 64 &&
            raiseEntryPriority(worker.get(), thread.get())) {
            // The child has only a read-only handle and cannot read this
            // field until ResumeThread below publishes the startup data.
            state.restoreEntryPriority = 1;
            std::memcpy(writable, &state, sizeof state);
        }
        if ((publishWorker && endpoint.name && !bindWorker(audit, worker.get(), signing, state)) ||
            (publishWorker && !publishManagedWorker(state.pid, process.dwProcessId,
                                                     state.foregroundApplication != 0, state.membership)) ||
            (state.systemApplication && state.foregroundApplication && !grantForeground(audit)) ||
            (!suspended && (flags & CREATE_SUSPENDED) && ResumeThread(thread.get()) == DWORD(-1))) {
            if (publishWorker) boot->workers.retire(state.pid);
            TerminateProcess(worker.get(), 1);
            if (trace && state.systemApplication) std::fprintf(stderr, " foreground-task-unavailable");
            return {EAGAIN_, true};
        }
        children.push_back({state.membership, state.pid, state.group, state.session, state.auditVersion, std::move(worker),
                            suspended ? std::move(thread) : Handle{}, needsBootstrap, policy.crashBehavior,
                            state.foregroundApplication != 0, std::move(signing), std::move(identityView),
                            shortInfo(state.pid, state.parent, state.group, state.session, guest, state.credentials),
                            manager && publishWorker ? idleSlot(state.pid) : nullptr,
                            {initialImage.uuid, state.processUniqueId, state.parentUniqueId,
                             int32_t(state.auditVersion), int32_t(state.parentVersion), {}}, initialImage});
        watches.add(children.back());
        if (trace) {
            std::fprintf(stderr, " pid=%u host-pid=%lu suspended=%d%s", state.pid, process.dwProcessId,
                         suspended, needsBootstrap ? " bootstrap-pending" : "");
            if (application) std::fprintf(stderr, " app-parent-host-pid=%lu", GetCurrentProcessId());
        }
        if (measure) {
            // Capture the return milestone before emitting any diagnostic I/O.
            // The child may already be running. Do not infer its start from this sample.
            const auto published = stamp();
            const auto tick = idroid::commpage::absolute_time();
            auto us = [](Clock::time_point a, Clock::time_point b) {
                return static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(b - a).count());
            };
            std::fprintf(stderr, "\nmetric-spawn pid=%u suspended=%d tick=%llu "
                         "open_us=%llu check_us=%llu prepare_us=%llu streams_us=%llu "
                         "configure_us=%llu create_us=%llu publish_us=%llu\n",
                         state.pid, int(suspended), (unsigned long long)tick,
                         us(start, opened), us(opened, checked), us(checked, prepared), us(prepared, redirectedAt),
                         us(redirectedAt, configured), us(configured, created), us(created, published));
        }
        return {state.pid};
    }
};
}

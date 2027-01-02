#pragma once
#include "display.hpp"
#include "npu.hpp"
#include "types.hpp"
#include "trust_client.hpp"
#include "kernel/darwin.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace iuwp {
enum class GpuMode : uint32_t { full, apps, services };
struct BootstrapEndpoint;
struct NotificationEndpoint;
struct SharedEntry;
namespace codesign { class BootTrust; }
namespace system_process { class Table; struct IdentityUpdates; }

// Boot children pass only synthetic descriptors. This table never grants a host handle.
struct BootDescriptor {
    uint32_t fd, flags, console;
    static constexpr uint32_t allowedFlags = idroid::darwin::O_ACCMODE_ | idroid::darwin::O_NONBLOCK_ |
                                             idroid::darwin::O_APPEND_ | idroid::darwin::O_CLOFORK_;
};
inline constexpr size_t maxBootDescriptors = 64;

enum class Backend { automatic, native, translated };

struct Mounts {
    Backend backend = Backend::automatic;
    NpuProvider npu;
    struct FileLimits {
        static constexpr uint64_t capacity = 10240;
        uint64_t soft = 256, hard = capacity;
        bool valid() const { return soft <= hard && hard <= capacity; }
    };
    FileLimits fileLimits{};
    uint32_t creationMask = 0022;
    struct Membership {
        std::array<uint64_t, 2> ids{};
        std::array<uint32_t, 2> roles{};
        int32_t jetsamPriority = -1;
        uint32_t memoryLimitMB = 0, inactiveMemoryLimitMB = 0;
        uint32_t threadLimit = 0, role = 0;
        uint32_t crashCount = 0, throttleSeconds = 0;
        uint32_t portSoftLimit = 0, portHardLimit = 0;
        uint16_t jetsamRelaunchHint = 0;
        // The active and inactive limits can be equal in size but differ
        // in enforcement. Explicit host limits default to hard caps.
        bool activeLimitFatal = true, inactiveLimitFatal = true;

        bool setMemoryLimits(int32_t active, int32_t inactive) {
            // Equal defaults keep the existing uncapped behavior. Mixed
            // default and explicit limits need a platform-specific default.
            if (active < -1 || inactive < -1 || (active != inactive && (active <= 0 || inactive <= 0)))
                return false;
            memoryLimitMB = active > 0 ? uint32_t(active) : 0;
            inactiveMemoryLimitMB = active == inactive ? 0 : uint32_t(inactive);
            return true;
        }
    };
    Membership membership{};
    struct Credentials {
        uint32_t uid = 0, gid = 0, groupCount = 1;
        std::array<uint32_t, 16> groups{};

        bool valid() const {
            if (uid > INT32_MAX || gid > INT32_MAX || !groupCount || groupCount > groups.size() ||
                groups.front() != gid) return false;
            if (!uid) return !gid && groupCount == 1;
            return std::ranges::all_of(std::span(groups).first(groupCount), [](uint32_t group) {
                return group && group <= INT32_MAX;
            });
        }
    } credentials{};
    bool registeredBootstrap = false, nanoAllocator = false, foregroundApplication = false;
    bool systemService = false, systemApplication = false, systemWidget = false;
    bool managedImage() const { return systemService || systemApplication || systemWidget; }
    bool init = false;
    uint32_t systemPid = 0, systemParent = 0, systemAuditVersion = 0;
    uint32_t launchPersona = 0;
    uint32_t parentVersion = 0;
    uint64_t processUniqueId = 0, parentUniqueId = 0;
    uint32_t systemGroup = 0, systemSession = 0, systemSignalMask = 0;
    uint32_t systemPortHardLimit = 0;
    // Private worker state. Only the host maps it into the process.
    system_process::IdentityUpdates* systemIdentity = nullptr;
    using Login = std::array<char, 256>;
    Login systemLogin{};
    bool throttleDisk = false;
    std::vector<BootDescriptor> systemFiles;
    std::string systemCwd; // Resolved guest directory for in-process exec only.
    std::string sandboxContainer; // Verified spawn metadata, never a guest HOME string.
    struct Exec {
        std::string path;
        std::vector<std::string> args, env;
        std::vector<BootDescriptor> files;
        uint32_t signalMask, group, session;
        Login login;
        bool keepBootstrap = false, registeredBootstrap = false, keepRegisteredMemory = false;
        Membership membership{};
        Credentials credentials{};
        bool systemService = false;
        uint32_t bootstrap = 0, registered = 0;
        FileLimits fileLimits{};
        uint32_t creationMask = 0022;
        bool throttleDisk = false;
        std::string cwd{};
        bool proxyApplication = false, nanoAllocator = false, proxyWidget = false;
        std::string appContainer{}, appSigningId{};
    };
    std::function<Result(Exec)> replaceImage;
    struct ExecutionBudget {
        std::chrono::steady_clock::time_point deadline{};
        uint64_t remaining = 0;
    };
    std::shared_ptr<ExecutionBudget> execBudget;
    std::shared_ptr<system_process::Table> systemChildren;
    GpuMode gpuMode = GpuMode::full;
    bool cpuCompositor = false;
    uint32_t bootProcessLimit = 0;
    bool idleExit = false;
    std::filesystem::path servicePolicy;
    std::function<bool()> bootMinimized;
    std::shared_ptr<BootstrapEndpoint> systemBootstrap;
    // An explicitly authorized application can inherit one notification service.
    std::shared_ptr<NotificationEndpoint> notificationService;
    std::shared_ptr<SharedEntry> registeredMemory;
    struct Signing {
        static constexpr size_t maxDerEntitlements = 64 * 1024;

        uint32_t flags = 0;
        std::string identifier;
        bool panicCrashEntitled = false;
        bool verifiedInitParent = false;
        bool systemServiceLauncher = false;
        uint32_t derEntitlementsError = idroid::darwin::EINVAL_;
        bool serviceProxy = false;
        bool lowSpaceWritesEntitled = false;
        std::vector<uint8_t> derEntitlements{};
        bool personaManager = false, personaProcInfo = false, personaReadAll = false;
        std::array<uint8_t, 20> cdHash{};
        bool necpPolicies = false;
        // A full buffer without NUL represents an unsupported length. Never
        // expose a truncated identifier or substitute the signing identifier.
        using TeamId = std::array<char, 64>;
        TeamId teamId{};
    };
    Signing signing;
    std::shared_ptr<const codesign::BootTrust> bootTrust;
    trust::Client systemTrust;
    trust::Channel* trustServer = nullptr;
    std::filesystem::path home;
    std::filesystem::path systemData;
    std::filesystem::path bundle;
    std::filesystem::path installation; // The installer lease is independent of the writable home.
    std::filesystem::path sysroot;
    std::filesystem::path runtime;
    std::filesystem::path metalBundle;
    std::vector<std::string_view> runtimeLibraries;
    bool localInfo = false;
    bool localPasteboard = false, isolatedPasteboard = false;
    std::filesystem::path executable, interpreter;
    // SETEXEC reads and verifies a mounted file by handle. Keep its identity
    // for dyld even when the bundle path exceeds the Win32 path limit.
    std::optional<FILE_ID_INFO> executableIdentity;
    std::filesystem::path cache;
    std::string cacheName, executableName, bundleIdentifier;
    std::map<std::string, std::string> spawnHelpers;
    bool applicationChild = false;
    Display display;
    bool autoOrient = false;
    Present present;
    PlayAudio playAudio;
    ClearTexture clearTexture;
    GpuCommand gpuCommand;
    GpuScanout gpuScanout;
    bool metalPlugin = false;
    std::string gpuName;
    SceneVisibility* visibility = nullptr;
    PollPointer pollPointer;
    PollInput pollInput;
    std::function<bool(bool wheelOnly)> inputWaiting;
    InputWake* inputWake = nullptr;
    PickDocument pickDocument;
    std::vector<std::string> environment;
    std::vector<std::string> systemEnvironment;
    std::function<bool()> cancelled;
    bool interactive = false;
    bool supervised = false;
    bool traceBootIpc = false;
    bool traceServices = false;
    NetworkMode network = NetworkMode::off;
    uint64_t instructionLimit = 0;
    uint32_t timeoutMs = 0;

    bool systemMode() const { return !applicationChild && (init || systemPid); }

    static uint32_t resolve(const std::filesystem::path& base, std::string_view path, std::wstring& host) {
        using namespace idroid::darwin;
        if (base.empty() || path.empty()) return ENOENT_;
        host = L"\\\\?\\" + base.native();
        while (true) {
            auto sep = path.find('/');
            auto part = path.substr(0, sep);
            if (part.empty() || part.back() == '.' || part.back() == ' ' ||
                part.find_first_of("\\:*?\"<>|") != std::string_view::npos) return EACCES_;
            wchar_t component[256];
            int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, part.data(), int(part.size()),
                                        component, 255);
            if (!n) return EINVAL_;
            host += L'\\';
            host.append(component, n);
            auto attrs = GetFileAttributesW(host.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
                return ELOOP_;
            if (sep == path.npos) break;
            path.remove_prefix(sep + 1);
        }
        return 0;
    }
    // The extracted system image contains regular files only. Resolve the
    // verified same-directory APFS link without following host links.
    static constexpr std::string_view systemImagePath(std::string_view path) {
        return path == "/usr/libexec/init_data_protection" ? "/usr/libexec/seputil" : path;
    }
    static constexpr std::string_view app = "/App/";
    static constexpr std::string_view data = "/Data/";
    static constexpr std::string_view systemDataRoot = "/private/var";
    static constexpr std::string_view runtimeRoot = "/Runtime/";
    static constexpr std::string_view metalRoot = "/System/Library/Extensions/iUWPGPU.bundle";
    static constexpr std::string_view uiLibrary = "iUWPUIKit.dylib";
    static constexpr std::string_view pasteboardLibrary = "iUWPPasteboard.dylib";
    static constexpr std::string_view localPlist = "Application.plist";
};
}

#include "runtime/backend.hpp"
#include "loader/link.hpp"
#include "loader/cache.hpp"
#include "vfs/files.hpp"
#include "loader/sysroot.hpp"
#include "windows/pointer.hpp"
#include "windows/desktop.hpp"
#include "windows/audio.hpp"
#include "windows/gpu_app.hpp"
#include "windows/npu.hpp"
#include "windows/document.hpp"
#include "security/codesign.hpp"
#include "darwin/system_process.hpp"
#include "darwin/boot_touch_test.hpp"
#include "windows/gpu_process.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <thread>
#include <string>
#include <vector>
#include <utility>
#include <cwchar>
#include <cerrno>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#ifndef IUWP_NATIVE_BACKEND
#include "services/trust_process.hpp"
#endif
#endif

namespace iuwp {

static std::filesystem::path systemMetalBundle() {
    std::wstring host(32768, 0);
    auto n = GetModuleFileNameW(nullptr, host.data(), DWORD(host.size()));
    if (!n || n >= host.size()) return {};
    host.resize(n);
    auto path = std::filesystem::path(host).parent_path() / L"Runtime" / L"System" / L"iUWPGPU.bundle";
    if (!std::filesystem::is_regular_file(path / L"Info.plist") ||
        !std::filesystem::is_regular_file(path / L"iUWPGPU")) return {};
    return path;
}

static void selectMetalBundle(Mounts& paths) {
    paths.metalBundle.clear();
    if (paths.systemChildren && paths.systemChildren->graphics && paths.systemParent == 1 &&
        paths.systemBootstrap && paths.managedImage() &&
        system_process::graphicsAccess(paths.gpuMode, paths.cpuCompositor, paths.executableName, paths.signing)
            == system_process::GraphicsAccess::metal)
        paths.metalBundle = systemMetalBundle();
    system_process::applySystemMetalCapabilities(paths);
}

// Resolve the bridge afresh after every exec, including xpcproxy replacement.
// The launcher keys the model catalog by URL in this boot's read-only firmware.
static void selectSystemCoreML(Mounts& paths, const Image& image) {
    paths.npu = {};
    paths.runtime.clear();
    paths.runtimeLibraries.clear();
    paths.traceServices = false;
    if (!paths.systemMode() || paths.init || paths.systemParent != 1 || !paths.systemBootstrap ||
        !paths.managedImage() || paths.signing.serviceProxy || !paths.bootTrust ||
        !paths.bootTrust->matchesSystemLaunchProfile() || !(paths.signing.flags & codesign::bootStatusPlatform) ||
        !image.viaDyld || !image.cache) return;
    // Vision clients can load Core ML indirectly through the shared cache.
    const bool client = std::any_of(image.dependencies.begin(), image.dependencies.end(), [](std::string_view dep) {
        if (!dep.starts_with("/System/Library/")) return false;
        for (auto framework : {"/CoreML.framework/CoreML", "/Vision.framework/Vision",
                               "/VisionKit.framework/VisionKit", "/VisionKitCore.framework/VisionKitCore",
                               "/VisionCore.framework/VisionCore", "/TextRecognition.framework/TextRecognition"})
            if (dep.ends_with(framework)) return true;
        return false;
    });
    if (!client) return;
    std::wstring directory(32768, 0);
    auto size = GetEnvironmentVariableW(L"IUWP_BOOT_COREML", directory.data(), DWORD(directory.size()));
    if (!size || size >= directory.size()) return;
    directory.resize(size);
    try {
        const std::filesystem::path root(directory);
        const auto runtime = root / (image.arm64e ? L"arm64e" : L"arm64");
        constexpr std::string_view name = "iUWPCoreML.dylib";
        if (!root.is_absolute() || !std::filesystem::is_regular_file(runtime / "CoreML.plist")) return;
        auto library = readMountedImage(runtime / name);
        auto sig = codesign::signature(library);
        if (!sig || !signedRange(library, sig->dataoff, sig->datasize)) return;
        const auto header = idroid::macho::parse_header(library.data());
        if (header.filetype != a64::MH_DYLIB ||
            ((header.cpusubtype & ioswine::CPU_SUBTYPE_MASK) == ioswine::CPU_SUBTYPE_ARM64E) != image.arm64e) return;
        paths.runtime = runtime;
        paths.runtimeLibraries.push_back(name);
        paths.npu = coreMlProvider(root / "models");
        paths.traceServices = image.trace;
        if (image.trace) std::fprintf(stderr, "system-coreml pid=%u path=%s\n", paths.systemPid, paths.executableName.c_str());
    } catch (const std::runtime_error& error) {
        if (image.trace) std::fprintf(stderr, "system-coreml unavailable: %s\n", error.what());
    }
}

static int runSystemProcess(Mounts& paths, bool trace, std::span<const std::string> args,
                            const inbox::Entry* pinned = nullptr,
                            std::string_view appContainer = {}, std::string_view appSigningId = {}) {
    auto resolved = system_process::systemExecutable(paths.sysroot, paths.systemData, paths.executableName,
                                                      paths.systemApplication, paths.executable);
    if (resolved.error) throw std::runtime_error("invalid system executable " + paths.executableName);
    inbox::Entry program;
    if (!pinned && !openMountedImage(paths.executable, program))
        throw std::runtime_error("cannot load system executable " + paths.executableName);
    auto file = readMountedImage(pinned ? *pinned : program);
    auto image = parse(file, LoadMode::dynamic);
    image.trace = trace;
    if (!paths.processUniqueId) paths.processUniqueId = system_process::makeProcessUniqueId();
    if (paths.init) {
        paths.bootTrust = codesign::BootTrust::open(paths.sysroot);
        paths.systemAuditVersion = system_process::Table::initAuditVersion;
    }
    if (paths.init || paths.systemPid) {
        auto checked = codesign::bootSigning(image, file, paths.bootTrust.get(), paths.executableName, paths.sysroot);
        if (codesign::systemExtension(paths.executableName)) {
            if (!paths.systemService || !paths.bootTrust || !paths.bootTrust->matchesSystemLaunchProfile() ||
                !spawn_abi::mobileGroups(paths.credentials) ||
                !checked.allowsSystemExtension(paths.executableName, paths.systemParent, appSigningId) ||
                system_process::verifyPluginContainer(paths.systemData, appContainer,
                    checked.identity.identifier, paths.environment).error)
                throw std::runtime_error("invalid system extension image");
        }
        if (paths.systemApplication) {
            if (!paths.bootTrust || !paths.bootTrust->matchesSystemLaunchProfile() ||
                (!appContainer.empty() && !spawn_abi::applicationContainer(appContainer)) ||
                !checked.allowsSystemApplication(paths.executableName, paths.systemParent, appContainer, appSigningId) ||
                (!appContainer.empty() && system_process::verifyApplicationContainerMetadata(
                    paths.systemData, appContainer, checked.identity.identifier).error))
                throw std::runtime_error("invalid system application image");
            if (!appContainer.empty()) {
                const auto shortPath = appContainer.substr(sizeof("/private") - 1);
                bool seenHome = false;
                for (std::string_view entry : paths.environment) {
                    if (!entry.starts_with("HOME=")) continue;
                    entry.remove_prefix(5);
                    if (seenHome || (entry != appContainer && entry != shortPath))
                        throw std::runtime_error("invalid system application image");
                    seenHome = true;
                }
            }
        }
        paths.sandboxContainer = appContainer;
        paths.signing = std::move(checked.identity);
        if (paths.init) {
            if (image.hasCodeSignature && !(paths.signing.flags & codesign::bootStatusSigned))
                throw std::runtime_error("invalid system init signature");
            if (checked.embedded != codesign::EmbeddedLaunchPolicy::none &&
                checked.embedded != codesign::EmbeddedLaunchPolicy::kernelParent)
                throw std::runtime_error("unsupported system init launch constraint");
            if (checked.embedded == codesign::EmbeddedLaunchPolicy::kernelParent) {
                if (!(paths.signing.flags & codesign::bootStatusPlatform))
                    throw std::runtime_error("system init parent constraint requires a trusted image");
                // Only the host's initial execution of this fixed image models
                // a kernel parent. A guest-provided PID never establishes it.
                paths.signing.verifiedInitParent = true;
                paths.signing.systemServiceLauncher =
                    checked.matchesSystemCategory(2) && paths.bootTrust->matchesSystemLaunchProfile();
                if (trace) std::fprintf(stderr, "system-init=verified kernel-parent\n");
            }
        }
    }
    selectMetalBundle(paths);
    prepareSystem(image, file, paths);
    selectSystemCoreML(paths, image);
    if (!paths.systemPid) return run(image, file, args, paths);
    // Prepare the next address space before stopping the old engine. The
    // Windows worker, job membership and guest process identity survive exec.
    using ExecClock = system_process::WorkerLoadTiming::Clock;
    struct Replacement {
        Mounts::Exec request;
        Image image;
        std::vector<uint8_t> bytes;
        Mounts mounts;
        std::unique_ptr<system_process::BootThreadPriority> priority;
        ExecClock::time_point started{}, accepted{};
    };
    std::optional<Replacement> pending;
    std::unique_ptr<system_process::BootThreadPriority> imagePriority;
    const bool measureExec = trace || system_process::bootMetrics();
    paths.execBudget = std::make_shared<Mounts::ExecutionBudget>();
    auto replace = [&](Mounts::Exec request) -> Result {
        using namespace idroid::darwin;
        if (!request.credentials.valid()) return {EPERM_, true};
        const bool proxyBundle = request.proxyApplication || request.proxyWidget;
        if (proxyBundle && (!codesign::mobileApplicationProxy(paths, request) ||
            !paths.systemBootstrap || !paths.bootTrust || !paths.bootTrust->matchesSystemLaunchProfile()))
            return {EPERM_, true};
        Replacement next{};
        if (measureExec) next.started = ExecClock::now();
        auto& target = next.mounts;
        target = paths;
        target.systemApplication = false;
        target.systemWidget = false;
        target.replaceImage = {};
        target.nanoAllocator = false;
        if (!request.keepBootstrap) target.systemBootstrap.reset();
        target.registeredBootstrap = request.registeredBootstrap;
        if (!request.keepRegisteredMemory) target.registeredMemory.reset();
        target.executableName = request.path;
        auto resolved = system_process::systemExecutable(paths.sysroot, paths.systemData, request.path,
                                                         request.proxyApplication, target.executable, request.proxyWidget);
        if (resolved.error) return resolved;
        inbox::Entry input;
        if (!openMountedImage(target.executable, input)) return {ENOENT_, true};
        if (!GetFileInformationByHandleEx(input.handle, FileIdInfo, &target.executableIdentity.emplace(),
                                          sizeof(FILE_ID_INFO))) return {EIO_, true};
        try {
            next.bytes = readMountedImage(input);
            next.image = parse(next.bytes, LoadMode::dynamic);
            next.image.trace = trace;
            auto checked = codesign::bootSigning(next.image, next.bytes, paths.bootTrust.get());
            if (!codesign::allowsProxyTarget(paths, request, checked)) return {EPERM_, true};
            if (request.proxyWidget) {
                if (system_process::verifyPluginContainer(paths.systemData, request.appContainer,
                        checked.identity.identifier, request.env, trace).error) return {EACCES_, true};
                target.foregroundApplication = false;
                target.systemWidget = true;
                if (trace) std::fprintf(stderr, " setexec-widget=%s", checked.identity.identifier.c_str());
            }
            if (request.proxyApplication) {
                if (!request.appContainer.empty() && system_process::verifyApplicationContainerMetadata(
                        paths.systemData, request.appContainer, checked.identity.identifier).error)
                    return {EACCES_, true};
                target.systemApplication = target.foregroundApplication = true;
                target.nanoAllocator = request.nanoAllocator;
                if (trace) std::fprintf(stderr, " setexec-application-category=%u",
                                        unsigned(checked.member->constraintCategory));
            }
            if (request.systemService) {
                if (trace) std::fprintf(stderr, " setexec-category=%u embedded=%u",
                    checked.member ? unsigned(checked.member->constraintCategory) : 0, unsigned(checked.embedded));
                if (!paths.signing.serviceProxy || paths.systemParent != 1) return {ENOTSUP_, true};
                if (!checked.allowsSystemService(paths.systemParent) &&
                    !(paths.systemBootstrap && paths.bootTrust && paths.bootTrust->matchesSystemLaunchProfile() &&
                      codesign::allowsDataMigratorProxy(paths, request, checked))) return {ENOTSUP_, true};
            }
            target.sandboxContainer = request.appContainer;
            target.signing = std::move(checked.identity);
            target.systemService = paths.systemService && request.systemService;
            if (next.image.hasCodeSignature && !(target.signing.flags & codesign::bootStatusSigned))
                return {8, true};
            // allowsProxyTarget checked the exact signed widget parent fact.
            if (!request.systemService && !request.proxyWidget &&
                checked.embedded != codesign::EmbeddedLaunchPolicy::none) return {ENOTSUP_, true};
            if (paths.signing.flags & codesign::bootStatusPlatform) {
                if (!(target.signing.flags & codesign::bootStatusPlatform)) return {EACCES_, true};
            }
            // Category 2 is qualified by the same firmware policy as launch type 1.
            // A differently sourced cache can identify platform code without
            // establishing what its constraint categories require at exec.
            if (!request.systemService && !request.proxyApplication && checked.hasImplicitConstraint() &&
                (!checked.matchesSystemCategory(2) ||
                !paths.bootTrust || !paths.bootTrust->matchesSystemLaunchProfile()))
                return {ENOTSUP_, true};
            // The proxy itself stays ordinary. From this point a failed
            // replacement destroys next and restores the caller's priority.
            auto role = system_process::indexExecRole(target, request.credentials,
                target.systemChildren ? target.systemChildren->limit() : 0,
                target.bootTrust && target.bootTrust->matchesSystemLaunchProfile());
            // posix_spawn still has an open trace line here. Report the
            // priority with the completed exec after the proxy returns.
            if (role != system_process::BootRole::ordinary)
                next.priority = std::make_unique<system_process::BootThreadPriority>(role, false);
            target.interpreter.clear();
            prepareSystem(next.image, next.bytes, target);
        } catch (const std::runtime_error&) {
            return {8, true};
        }
        target.environment = std::move(request.env);
        target.systemEnvironment = paths.systemEnvironment;
        system_process::mergeSystemEnvironment(target.environment, target.systemEnvironment);
        target.systemFiles = std::move(request.files);
        target.systemCwd = std::move(request.cwd);
        target.fileLimits = request.fileLimits;
        target.creationMask = request.creationMask;
        target.throttleDisk = request.throttleDisk;
        target.systemSignalMask = request.signalMask;
        target.systemGroup = request.group;
        target.systemSession = request.session;
        target.systemLogin = request.login;
        target.credentials = request.credentials;
        target.membership = request.membership;
        if ((request.systemService || proxyBundle) && paths.systemBootstrap) {
            // Keep the WSM task and adopt only the service rights selected
            // by the verified proxy after validating the replacement image.
            auto endpoint = std::make_shared<BootstrapEndpoint>();
            endpoint->attached = paths.systemBootstrap->attached;
            endpoint->wake = paths.systemBootstrap->wake;
            target.registeredBootstrap = request.registered != 0;
            endpoint->name = target.registeredBootstrap ? request.registered : request.bootstrap;
            endpoint->second = target.registeredBootstrap ? request.bootstrap : 0;
            if (trace) std::fprintf(stderr, " setexec-ports=%x/%x", request.registered, request.bootstrap);
            if (!endpoint->name) return {ENOTSUP_, true};
            target.systemBootstrap = std::move(endpoint);
        }
        target.systemAuditVersion = paths.systemChildren->allocateAuditVersion();
        selectMetalBundle(target);
        selectSystemCoreML(target, next.image);
        if (trace && target.systemService && target.cpuCompositor && target.executableName == "/usr/libexec/backboardd")
            std::fprintf(stderr, " setexec-compositor=software");
        if (!target.systemAuditVersion) return {EAGAIN_, true};
        next.request = std::move(request);
        if (measureExec) next.accepted = ExecClock::now();
        pending.emplace(std::move(next));
        return {0};
    };
    std::vector<std::string> replacementArgs;
    for (;;) {
        paths.replaceImage = replace;
        auto* disposable = paths.systemChildren && paths.systemChildren->limit() > 64 ? &file : nullptr;
        system_process::workerLoad.run = system_process::WorkerLoadTiming::Clock::now();
        int result = run(image, file, args, paths, disposable);
        paths.replaceImage = {};
        if (!pending) return result;
        const auto retired = measureExec ? ExecClock::now() : ExecClock::time_point{};
        imagePriority = std::move(pending->priority);
        paths = std::move(pending->mounts);
        file = std::move(pending->bytes);
        image = std::move(pending->image);
        replacementArgs = std::move(pending->request.args);
        args = replacementArgs;
        if (paths.systemBootstrap && !SessionIpc::bootExec(*paths.systemBootstrap, paths.systemAuditVersion))
            throw std::runtime_error("cannot advance inherited bootstrap audit version");
        // RunningBoard can ask for the replacement's identity as soon as
        // launchd observes NOTE_EXEC, before its first emulated instruction.
        if (paths.systemBootstrap && paths.systemParent == 1 && (paths.systemWidget || paths.systemApplication)) {
            BootAudit audit{paths.systemPid, paths.credentials.uid, paths.credentials.gid, paths.systemAuditVersion};
            auto snapshot = system_process::launchImage(GetCurrentProcess(), paths.signing, audit, paths.launchPersona,
                paths.systemGroup, paths.systemSession, paths.executableName, paths.credentials);
            if (!SessionIpc::publishExecImage(*paths.systemBootstrap, audit.version, snapshot) && trace)
                std::fprintf(stderr, "launch-image-deferred=%u\n", audit.pid);
        }
        if (paths.systemIdentity) paths.systemIdentity->publishExec(paths.signing, paths.systemAuditVersion,
            system_process::shortInfo(paths.systemPid, paths.systemParent, paths.systemGroup,
                                      paths.systemSession, paths.executableName, paths.credentials),
            system_process::ProcessImage::from(image.uuid, paths.executableName));
        if (measureExec) {
            auto us = [](ExecClock::duration d) {
                return (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(d).count();
            };
            std::fprintf(stderr, "\niUWPWorkerExec pid=%u version=%u prepare_us=%llu retire_us=%llu "
                                 "publish_us=%llu index_priority=%u\n",
                paths.systemPid, paths.systemAuditVersion, us(pending->accepted - pending->started),
                us(retired - pending->accepted), us(ExecClock::now() - retired),
                unsigned(imagePriority && imagePriority->isRaised()));
        }
        pending.reset();
    }
}

static int runSystemProcess(Mounts& paths, bool trace) {
    return runSystemProcess(paths, trace, {&paths.executableName, 1});
}

static bool overlap(const fs::path& first, const fs::path& second) {
    auto contains = [](const fs::path& root, fs::path item) {
        for (;;) {
            if (fs::equivalent(root, item)) return true;
            if (item == item.root_path()) return false;
            item = item.parent_path();
        }
    };
    return contains(first, second) || contains(second, first);
}

// Apply the same binding to the launcher and every approved app helper.
// iNT keeps data beside the bundle. A separate volume must identify the
// same installed app and cannot give the guest write access to the library.
static bool installedApp(const fs::path& bundle, const fs::path& home, std::string_view identifier) {
    if (identifier.empty() || !home.is_absolute() || !bundle.is_absolute() || home.filename() != L"data")
        return false;
    const auto install = bundle.parent_path();
    if (home.parent_path() == install) return true;
    const auto key = install.filename();
    const auto version = bundle.filename().native();
    if (home.parent_path().filename() != key || key.native().size() != 64 ||
        version.size() != 32 || version.find_first_not_of(L"0123456789abcdef") != version.npos) return false;
    const Bytes id{reinterpret_cast<const uint8_t*>(identifier.data()), identifier.size()};
    std::deque<inbox::Entry> chain;
    return system_process::matchesInstalledImage(id, key.string()) &&
           inbox::directory(chain, home) && !overlap(home, install.parent_path());
}

static void mountSystemData(Mounts& paths, const wchar_t* directory) {
    paths.systemData = fs::canonical(directory);
    if (!fs::is_directory(paths.systemData) || overlap(paths.systemData, paths.sysroot))
        throw std::runtime_error("system data must be a directory that does not overlap the system root");
}

static int runApplicationChild(Mounts& paths, bool trace, std::span<const std::string> args,
                               const inbox::Entry& program) {
    auto resolved = system_process::applicationExecutable(paths.bundle, paths.executableName, paths.executable);
    if (resolved.error) throw std::runtime_error("invalid installed helper path");
    auto file = readMountedImage(program);
    auto mode = paths.sysroot.empty() ? LoadMode::embedded : LoadMode::dynamic;
    auto image = parse(file, mode);
    image.trace = trace;
    paths.signing = codesign::bootSigning(image, file).identity;
    prepareSystem(image, file, paths);
    if (!image.viaDyld) BundleLinker{}.resolve(paths.executable, image, file);
    return run(image, file, args, paths);
}

static int runSystemChild(int argc, wchar_t** argv) {
    using namespace system_process;
    if (argc != 6 && argc != 7) return 125;
    const auto profile = std::getenv("IUWP_PROFILE_TRANSLATION");
    if (profile && std::string_view(profile) == "1") workerLoad.enter();
    View identityView;
    try {
        auto length = std::stoul(argv[3]);
        if (length <= sizeof(Startup) || length > maxStartup) return 125;
        Handle data(reinterpret_cast<HANDLE>(std::stoull(argv[2])));
        View view(MapViewOfFile(data.get(), FILE_MAP_READ, 0, 0, length));
        if (!view) return 125;
        Startup state;
        std::memcpy(&state, view.get(), sizeof state);
        if (state.privateWorkerTrace == 1 && state.parent == 1 && !state.applicationChild &&
            std::wstring_view(argv[5]) == L"1" && GetFileType(GetStdHandle(STD_ERROR_HANDLE)) == FILE_TYPE_DISK) {
            // Coalesce the header, arguments and result of a traced syscall.
            // The engine flushes at the end of the call and before sleeping.
            static char workerTrace[16384];
            bufferedWorkerTrace = std::setvbuf(stderr, workerTrace, _IOFBF, sizeof workerTrace) == 0;
        }
        if (state.restoreEntryPriority) {
            if (state.restoreEntryPriority != 1 || !state.systemService || state.parent != 1 ||
                !restoreEntryPriority()) return 125;
            if (std::wstring_view(argv[5]) == L"1")
                std::fprintf(stderr, "boot-entry-thread pid=%u restored=1\n", state.pid);
        }
        auto fileBytes = size_t(state.descriptorCount) * sizeof(BootDescriptor);
        if (!state.clock.valid() || (state.applicationChild && state.clock.divisor != 1) ||
            !gpuModeName(state.gpuMode) || state.cpuCompositor > 1 ||
            (state.gpuMode != GpuMode::full && !state.cpuCompositor) ||
            (state.applicationChild && (state.cpuCompositor || state.graphics[0])) ||
            state.applicationChild > 1 || state.pid < 2 || state.pid > INT32_MAX ||
            state.arguments > maxStrings || state.environment > maxStrings || state.systemEnvironment > maxStrings ||
            (state.applicationChild && state.systemEnvironment) ||
            !state.fileLimits.valid() || state.creationMask > 0777 || state.descriptorCount > maxBootDescriptors ||
            state.textBytes > maxText || !state.executable ||
            bool(state.trustMapping) != bool(state.trustBytes) || !state.credentials.valid() ||
            state.login.back() || state.posixCredentials > 1 || state.foregroundApplication > 1 ||
            state.systemService > 1 || state.supervised > 1 || state.traceBootIpc > 1 ||
            state.systemService > 1 || state.systemApplication > 1 || state.systemApplicationMetadata > 2 ||
            (state.systemApplicationMetadata == 1) != bool(state.systemApplication) || state.interactive > 1 ||
            (state.systemApplicationMetadata == 2 &&
             (!state.systemService || !state.posixCredentials || !state.launchPersona || !state.bootstrapName ||
              !spawn_abi::mobileGroups(state.credentials))) ||
            (state.systemApplication && (state.systemService ||
                (!state.foregroundApplication && !spawn_abi::backgroundSceneRole(state.membership.role)) ||
                !state.posixCredentials || !state.launchPersona || !state.bootstrapName || argc != 7 ||
                state.registeredBootstrap > 1 || bool(state.registeredBootstrap) != bool(state.secondaryBootstrap) ||
                state.credentials.uid != 501 || state.credentials.gid != 501)) ||
            (state.posixCredentials && !state.credentials.uid) ||
            ((state.posixCredentials || state.foregroundApplication || state.portHardLimit || state.systemService) &&
             (state.applicationChild || state.parent != 1 || !state.trustMapping)) ||
            length != sizeof state + fileBytes + state.textBytes) return 125;
        if ((!state.nativeMapping && (state.nativePeers[0] || state.nativePeers[1])) ||
            state.nativeProducer > state.nativePeers.size() ||
            (state.nativeProducer && (!state.systemService || state.systemApplicationMetadata ||
                !state.nativePeers[state.nativeProducer - 1]))) return 125;
        if (state.applicationChild) {
            if (state.firmwareMapping || state.nativeMapping) return 125;
            if (state.parent <= 1 || state.trustMapping || state.bootstrapName || state.pidMapping ||
                state.fileWake || state.persistWake ||
                state.identityMapping || state.credentials.uid || state.auditVersion ||
                state.networkMode > uint32_t(NetworkMode::client)) return 125;
        } else if (!state.parent || state.parent >= state.pid ||
                   state.networkMode > uint32_t(NetworkMode::client) ||
                   (state.networkMode && state.clock.divisor != 1) ||
                   !state.pidMapping || !state.identityMapping ||
                   state.auditVersion <= Table::initAuditVersion || state.auditVersion > INT32_MAX) return 125;
        idroid::commpage::bootClock = state.clock;
        inbox::Entry program;
        program.handle = reinterpret_cast<HANDLE>(state.executable);
        if (GetFileType(program.handle) != FILE_TYPE_DISK ||
            !SetFilePointerEx(program.handle, LARGE_INTEGER{}, nullptr, FILE_BEGIN)) return 125;
        auto payload = static_cast<const char*>(view.get()) + sizeof state;
        auto input = std::string_view(payload + fileBytes, state.textBytes);
        auto next = [&] {
            auto boundary = input.find(char{});
            if (boundary == input.npos) throw std::runtime_error("invalid system child startup data");
            std::string value(input.substr(0, boundary));
            input.remove_prefix(boundary + 1);
            return value;
        };
        Mounts paths;
        paths.gpuMode = state.gpuMode;
        paths.cpuCompositor = state.cpuCompositor != 0;
        if (state.entryMapping || state.entryLength || state.entryProtection) {
            if (state.applicationChild || !state.entryMapping) return 125;
            paths.registeredMemory = SharedEntry::map(IpcHandle(reinterpret_cast<HANDLE>(state.entryMapping)),
                                                      state.entryLength, state.entryProtection);
            if (!paths.registeredMemory) return 125;
        }
        if (!state.applicationChild) {
            BOOL inJob = FALSE;
            if (!IsProcessInJob(GetCurrentProcess(), nullptr, &inJob) || !inJob) return 125;
            paths.systemChildren = std::make_shared<Table>(Handle(reinterpret_cast<HANDLE>(state.pidMapping)),
                Table::defaultProcessLimit, Handle(reinterpret_cast<HANDLE>(state.fileWake)),
                Handle(reinterpret_cast<HANDLE>(state.persistWake)));
            if (state.parent == 1) paths.systemChildren->initInfo = state.initInfo;
            if (state.graphics[0]) {
                if (state.parent != 1 || !(state.systemService || state.systemApplication)) return 125;
                paths.systemChildren->graphics = std::make_shared<gpu::Channel>(state.graphics);
            }
            if (state.panelWake && !state.panelMapping) return 125;
            if (state.panelMapping) {
                if (!state.systemService || state.parent != 1) return 125;
                Handle mapping(reinterpret_cast<HANDLE>(state.panelMapping));
                paths.systemChildren->panel = std::make_shared<BootPanel>(state.display, mapping.get());
                paths.systemChildren->panel->adoptWake(reinterpret_cast<HANDLE>(state.panelWake));
            }
            if (state.firmwareMapping)
                paths.systemChildren->firmware = std::make_shared<FirmwareIndex>(
                    reinterpret_cast<HANDLE>(state.firmwareMapping));
            if (state.nativeMapping) {
                if (state.parent != 1) return 125;
                paths.systemChildren->nativeReader.reset(reinterpret_cast<HANDLE>(state.nativeMapping));
                paths.systemChildren->nativeProducer = state.nativeProducer;
                for (size_t i = 0; i < state.nativePeers.size(); ++i) {
                    Handle peer(reinterpret_cast<HANDLE>(state.nativePeers[i]));
                    // No peer capability may travel beyond this direct worker.
                    if (peer && SetHandleInformation(peer.get(), HANDLE_FLAG_INHERIT, 0))
                        paths.systemChildren->nativePeers[i] = std::move(peer);
                }
            }
            Handle identity(reinterpret_cast<HANDLE>(state.identityMapping));
            identityView.reset(MapViewOfFile(identity.get(), FILE_MAP_WRITE, 0, 0, sizeof(IdentityUpdates)));
            if (!identityView) return 125;
        }
        if (*argv[4]) paths.sysroot = fs::canonical(argv[4]);
        if (argc == 7) {
            if (state.applicationChild || paths.sysroot.empty()) return 125;
            mountSystemData(paths, argv[6]);
        }
        paths.executableName = next();
        std::string appContainer, appSigningId;
        if (state.applicationChild) {
            auto path = [&] {
                auto value = next();
                return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(value.data()), value.size()));
            };
            paths.applicationChild = true;
            paths.home = path();
            paths.bundle = path();
            paths.bundleIdentifier = next();
            if (!installedApp(paths.bundle, paths.home, paths.bundleIdentifier)) return 125;
            paths.network = NetworkMode(state.networkMode);
        } else {
            if (paths.sysroot.empty()) return 125;
            paths.network = NetworkMode(state.networkMode);
            if (state.systemApplicationMetadata) {
                if (!system_process::validSystemLaunchRole(paths.executableName, state.systemApplicationMetadata == 2,
                                                         state.foregroundApplication, state.membership.role)) return 125;
                appContainer = next();
                appSigningId = next();
                if (state.systemApplicationMetadata == 2) {
                    if (!codesign::systemExtension(paths.executableName) || !mobile::pluginContainer(appContainer))
                        return 125;
                } else if (!appContainer.empty() && !spawn_abi::applicationContainer(appContainer)) return 125;
            }
        }
        paths.systemPid = state.pid;
        paths.systemParent = state.parent;
        paths.systemService = state.systemService != 0;
        paths.systemApplication = state.systemApplication != 0;
        paths.parentVersion = state.parentVersion;
        paths.parentUniqueId = state.parentUniqueId;
        paths.processUniqueId = state.processUniqueId;
        paths.systemAuditVersion = state.auditVersion;
        paths.systemGroup = state.group;
        paths.systemSession = state.session;
        paths.systemSignalMask = state.signalMask;
        if (!state.applicationChild) paths.display = state.display;
        paths.membership = state.membership;
        paths.credentials = state.credentials;
        paths.launchPersona = state.launchPersona;
        paths.systemLogin = state.login;
        paths.registeredBootstrap = state.registeredBootstrap;
        paths.nanoAllocator = state.nanoAllocator;
        paths.foregroundApplication = state.foregroundApplication != 0;
        paths.systemPortHardLimit = state.portHardLimit;
        paths.fileLimits = state.fileLimits;
        paths.creationMask = state.creationMask;
        if (state.trustMapping)
            paths.bootTrust = codesign::BootTrust::adopt(reinterpret_cast<HANDLE>(state.trustMapping), state.trustBytes);
        paths.systemFiles.resize(state.descriptorCount);
        if (fileBytes) std::memcpy(paths.systemFiles.data(), payload, fileBytes);
        if (state.bootstrapName) {
            if (!state.bootstrapInput || !state.bootstrapOutput || state.bootstrapInput == state.bootstrapOutput)
                return 125;
            IpcHandle input(reinterpret_cast<HANDLE>(state.bootstrapInput));
            IpcHandle output(reinterpret_cast<HANDLE>(state.bootstrapOutput));
            if (GetFileType(input.get()) != FILE_TYPE_PIPE || GetFileType(output.get()) != FILE_TYPE_PIPE)
                return 125;
            paths.systemBootstrap = std::make_shared<BootstrapEndpoint>(
                BootstrapEndpoint{std::move(input), std::move(output), state.bootstrapName});
            paths.systemBootstrap->second = state.secondaryBootstrap;
            if (state.bootstrapWake)
                paths.systemBootstrap->wake.reset(reinterpret_cast<HANDLE>(state.bootstrapWake), CloseIpcHandle{});
        } else if (state.bootstrapInput || state.bootstrapOutput || state.secondaryBootstrap || state.bootstrapWake) {
            return 125;
        }
        paths.timeoutMs = state.timeout;
        paths.supervised = state.supervised;
        paths.traceBootIpc = state.traceBootIpc;
        paths.instructionLimit = state.instructions;
        paths.interactive = state.interactive != 0;
        std::vector<std::string> arguments;
        for (uint32_t n = 0; n < state.arguments; ++n) arguments.push_back(next());
        for (uint32_t n = 0; n < state.environment; ++n) paths.environment.push_back(next());
        for (uint32_t n = 0; n < state.systemEnvironment; ++n) paths.systemEnvironment.push_back(next());
        if (!input.empty()) return 125;
        view.reset();
        data.reset();
        bool trace = std::wstring_view(argv[5]) == L"1";
        paths.systemIdentity = static_cast<IdentityUpdates*>(const_cast<void*>(identityView.get()));
        workerLoad.prepared = WorkerLoadTiming::Clock::now();
        int status = paths.applicationChild ? runApplicationChild(paths, trace, arguments, program) :
            runSystemProcess(paths, trace, arguments, &program, appContainer, appSigningId);
        return status >= 0 && status <= 255 ? int(guestExitTag) | status : 0x100;
    } catch (const SignaledExit& error) {
        if (identityView && error.reason)
            static_cast<IdentityUpdates*>(const_cast<void*>(identityView.get()))->publishExitReason(*error.reason);
        std::fprintf(stderr, "system child: %s\n", error.what());
        return error.status();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "system child: %s\n", error.what());
        return 0x100;
    }
}

#ifndef IUWP_NATIVE_BACKEND
static int runTrust(int argc, wchar_t** argv) {
    try {
        bool mach = argc == 8 && std::wstring_view(argv[7]) == L"--mach";
        if (!mach && argc != 7) return 125;
        bool trace = std::wstring_view(argv[6]) == L"1";
        trust::MachRoute route(true, trace);
        trust::Channel txn;
        txn.client = std::stoul(argv[2]);
        auto input = reinterpret_cast<HANDLE>(std::stoull(argv[3]));
        auto output = reinterpret_cast<HANDLE>(std::stoull(argv[4]));
        if (!txn.client || GetFileType(input) != FILE_TYPE_PIPE || GetFileType(output) != FILE_TYPE_PIPE)
            return 125;
        if (mach && (input == output || !route.open(input, output))) return 125;
        txn.exchange = [=, &route](const auto& reply, auto& request) {
            if (mach) return route.call(reply, request);
            return (reply.empty() || trust::sendBody(output, reply)) && trust::readBody(input, request);
        };
        if (!txn.receive()) return 125;
        Mounts daemon;
        daemon.trustServer = &txn;
        daemon.sysroot = std::filesystem::canonical(argv[5]);
        daemon.executableName = "/usr/libexec/trustd";
        daemon.interactive = true;
        daemon.cancelled = [&] { return txn.closed(); };
        return runSystemProcess(daemon, trace);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "trustd stopped: %s\n", e.what());
        return 125;
    }
}

static void configureTrust(Mounts& paths, bool trace) {
    std::wstring program;
    if (paths.sysroot.empty()) return;
    if (Mounts::resolve(paths.sysroot, "usr/libexec/trustd", program))
        throw std::runtime_error("invalid trustd path in system directory");
    if (!std::filesystem::exists(program)) return;
    if (!std::filesystem::is_regular_file(program))
        throw std::runtime_error("expected a regular trustd executable");
    paths.systemTrust = [root=paths.sysroot, trace, helper=std::make_shared<trust::Worker>()]() -> trust::Channel& {
        return helper->start(root, trace);
    };
}
#endif
}

static std::string utf8(std::wstring_view arg) {
    std::string out(arg.size() * 4, 0);
    if (!arg.empty()) {
        auto n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, arg.data(), int(arg.size()),
                                    out.data(), int(out.size()), nullptr, nullptr);
        if (!n) throw std::runtime_error("invalid argument encoding");
        out.resize(n);
    }
    return out;
}

static void saveFrame(const std::filesystem::path& path, const iuwp::Frame& frame, bool createNew = false) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof file + sizeof info;
    file.bfSize = file.bfOffBits + DWORD(frame.bgra.size());
    info.biSize = sizeof info;
    info.biWidth = LONG(frame.width);
    info.biHeight = -LONG(frame.height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biSizeImage = DWORD(frame.bgra.size());
    if (createNew) {
        HANDLE output = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (output == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot create boot frame");
        iuwp::system_process::Handle close(output);
        auto write = [&](const void* data, DWORD length) {
            DWORD done = 0;
            if (!WriteFile(output, data, length, &done, nullptr) || done != length)
                throw std::runtime_error("cannot save boot frame");
        };
        write(&file, sizeof file);
        write(&info, sizeof info);
        write(frame.bgra.data(), info.biSizeImage);
        return;
    }
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof file);
    out.write(reinterpret_cast<const char*>(&info), sizeof info);
    out.write(reinterpret_cast<const char*>(frame.bgra.data()), frame.bgra.size());
    out.close();
    if (!out) throw std::runtime_error("cannot save display frame");
}

static const char* classifyBootError(std::string_view message) {
    if (message == "guest wait exceeds execution budget" ||
        message == "guest reached execution deadline") return "budget-timeout";
    if (message == "guest exceeded execution budget") return "instruction-budget";
    if (message == "no system display frame submitted") return "no-frame";
    if (message.starts_with("guest abort (")) return "guest-abort";
    if (message.starts_with("guest boot stopped: required child ")) return "critical-child";
    return "error";
}

static void traceBootShutdown(bool trace, const char* reason, int exitCode) {
    if (trace || iuwp::system_process::bootMetrics()) std::fprintf(stderr, "\nboot-shutdown reason=%s exit=%d\n", reason, exitCode);
}

// The first nonuniform scanout can still be the first step of a fade
// from black. Keep that original capture and independently sample a later
// frame for visual inspection. Never change or gate desktop presentation.
static bool bootCaptureHasContrast(const iuwp::Frame& frame) {
    if (!frame.variedBootRGB()) return false;
    unsigned dark = 0, bright = 0;
    for (size_t n = 0; n < frame.bgra.size(); n += 4) {
        const auto level = std::max({frame.bgra[n], frame.bgra[n + 1], frame.bgra[n + 2]});
        dark += level <= 64;
        bright += level >= 160;
        if (dark >= 512 && bright >= 512) return true;
    }
    return false;
}

static int runBootPanel(iuwp::Mounts paths, bool trace, const wchar_t* capture, bool window,
                        const wchar_t* touchDirectory) {
    using namespace iuwp::system_process;
    if (capture && (!*capture || std::filesystem::exists(capture)))
        throw std::runtime_error("boot frame requires a new output file");
    const char* contrast = std::getenv("IUWP_BOOT_CAPTURE_CONTRAST");
    std::filesystem::path extra;
    const bool evidence = trace || bootMetrics();
    const auto panelStarted = std::chrono::steady_clock::now();
    if (capture && evidence && window && contrast && std::string_view(contrast) == "1") {
        extra = capture;
        extra += L".contrast.bmp";
        if (std::filesystem::exists(extra)) throw std::runtime_error("boot contrast frame already exists");
        std::fprintf(stderr, "boot-window-start tick=%llu\n", (unsigned long long)GetTickCount64());
    }
    std::optional<BootTouchTest> test;
    std::atomic<bool> cancelled = false;
    if (touchDirectory) {
        test.emplace(touchDirectory, idroid::commpage::clockDivisor());
        paths.cancelled = [&] { return cancelled.load(); };
    }
    auto mode = test ? BootPanel::Input::test : window ? BootPanel::Input::window : BootPanel::Input::none;
    auto panel = std::make_shared<BootPanel>(paths.display, nullptr, mode);
    std::unique_ptr<iuwp::gpu::Worker> graphics;
    const auto bridge = window ? iuwp::gpu::systemBridgePath() : iuwp::gpu::bridgePath();
    paths.cpuCompositor = useCpuCompositor(paths.gpuMode, !bridge.empty());
    if (!bridge.empty()) {
        try {
            if (iuwp::systemMetalBundle().empty()) throw std::runtime_error("missing Runtime/System/iUWPGPU.bundle");
            graphics = std::make_unique<iuwp::gpu::Worker>();
            auto& box = graphics->channel->box();
            box.scanout = window && !test && !paths.cpuCompositor;
            if (window && !test && paths.bootProcessLimit > 64) {
                auto started = GetTickCount64();
                const bool ok = graphics->probeClear();
                if (evidence) std::fprintf(stderr, "boot-gpu-probe clear=%d elapsed_ms=%llu\n", int(ok),
                                        (unsigned long long)(GetTickCount64() - started));
                if (!ok) throw std::runtime_error("GPU clear/readback failed");
            }
            if (evidence) std::fprintf(stderr, "system-gpu adapter=%s luid=%llx scanout=%d\n",
                                    box.name, static_cast<unsigned long long>(box.luid), int(box.scanout));
        } catch (const std::exception& e) {
            graphics.reset();
            paths.cpuCompositor = true;
            std::fprintf(stderr, "system-gpu unavailable: %s; using CPU\n", e.what());
        }
    } else if (window && evidence) {
        std::fprintf(stderr, "system-gpu unavailable: no WSM_REIMS_DLL or bundled wsm_reims.dll; using CPU\n");
    }
    if (evidence) std::fprintf(stderr, "boot-gpu mode=%s compositor=%s metal=%d\n", gpuModeName(paths.gpuMode),
                               paths.cpuCompositor ? "cpu" : "gpu", int(bool(graphics)));
    iuwp::BootPointerGate pointers(idroid::commpage::clockDivisor());
    pointers.inputReady = [panel] { panel->notifyReader(); };
    pointers.buttonRoute = [panel](const iuwp::BootFrameStamp& painted, uint64_t time) {
        return panel->buttonRoute(painted, time);
    };
    pointers.pressButton = [panel](uint32_t route, uint64_t down, uint64_t up) {
        return panel->pressButton(route, down, up);
    };
    auto run = [&](const iuwp::Mounts& desktop) {
        // Keep the desktop's application presentation and input RPCs out of
        // launchd. Only the verified system compositor can publish a swap.
        auto guest = paths;
        guest.interactive = desktop.interactive;
        auto limit = guest.bootProcessLimit ? guest.bootProcessLimit : Table::defaultProcessLimit;
        guest.systemChildren = std::make_shared<Table>(Handle{}, limit);
        guest.systemChildren->panel = panel;
        if (graphics) guest.systemChildren->graphics = graphics->channel;
        guest.cancelled = desktop.cancelled;
        guest.bootMinimized = desktop.bootMinimized;
        bool captured = false;
        // Optional diagnostic capture after the SpringBoard fade-in. The
        // default still captures the first frame with any visible variation.
        const char* threshold = std::getenv("IUWP_GPU_CAPTURE_MIN_RGB");
        const long captureMin = threshold ? std::clamp(std::strtol(threshold, nullptr, 10), 0L, 255L) : 0;
        std::exception_ptr failure;
        std::atomic<bool> stop = false;
        std::thread reader([&] {
            try {
                BootPanel::Stamp stamp{};
                const bool measurePaint = window && bootMetrics();
                bool firstFrame = window && evidence;
                for (;;) {
                    bool last = stop.load();
                    if (test) {
                        panel->take(test->image, stamp);
                        if (last) break;
                        if (!test->poll(*panel, saveFrame)) {
                            cancelled = true;
                            break;
                        }
                        Sleep(8);
                        continue;
                    }
                    iuwp::Frame frame{};
                    if (panel->take(frame, stamp)) {
                        const auto ticket = frame.gpuTicket;
                        iuwp::Frame readback{};
                        if (ticket && (!graphics || !graphics->take(frame,
                                (capture && !captured) || !extra.empty() ? &readback : nullptr,
                                iuwp::gpu::Worker::Consumer::presentation))) {
                            if (trace) std::fprintf(stderr, "system-gpu dropped ticket=%llu\n",
                                                   static_cast<unsigned long long>(frame.gpuTicket));
                            if (last) break;
                            continue;
                        }
                        if (ticket && trace) std::fprintf(stderr,
                            "system-gpu acquired pid=%u sequence=%u ticket=%llu luid=%llx\n",
                            stamp.pid, stamp.sequence, static_cast<unsigned long long>(ticket),
                            static_cast<unsigned long long>(frame.adapterLuid));
                        const auto& pixels = ticket ? readback : frame;
                        if (capture && !captured && (!window || pixels.variedBootRGB()) &&
                            (!ticket || !window || !captureMin || [&] {
                                for (size_t i = 0; i < pixels.bgra.size(); i += 4)
                                    if (std::max({pixels.bgra[i], pixels.bgra[i+1], pixels.bgra[i+2]}) >= captureMin)
                                        return true;
                                return false;
                            }())) {
                            saveFrame(capture, pixels, true);
                            frame.capturedVariedRGB = ticket && window;
                            if (evidence) std::fprintf(stderr, "\nsystem-panel pid=%u version=%u token=%u surface=%u "
                                "size=%ux%u sequence=%u\n", stamp.pid, stamp.version, stamp.token, stamp.surface,
                                frame.width, frame.height, stamp.sequence);
                            captured = true;
                            if (!window) return;
                        }
                        if (!extra.empty() && bootCaptureHasContrast(pixels)) {
                            saveFrame(extra, pixels, true);
                            std::fprintf(stderr, "\nboot-contrast pid=%u version=%u token=%u surface=%u sequence=%u\n",
                                         stamp.pid, stamp.version, stamp.token, stamp.surface, stamp.sequence);
                            extra.clear();
                        }
                        if (desktop.present) {
                            // Correlate window paints with actual panel publications.
                            // Repaints of a retained frame keep the same sequence.
                            if (measurePaint) frame.profileSequence = stamp.sequence;
                            desktop.present(std::move(frame));
                            if (firstFrame) {
                                firstFrame = false;
                                const auto elapsed = std::chrono::steady_clock::now() - panelStarted;
                                std::fprintf(stderr, "\nmetric-panel-submit sequence=%u elapsed_ms=%lld\n",
                                    stamp.sequence, (long long)std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
                            }
                        }
                    }
                    if (last || (window && desktop.cancelled && desktop.cancelled())) break;
                    if (window && stamp.sequence) {
                        auto generation = panel->pointerSubscription(stamp);
                        if (pointers.offer(stamp.epoch, generation, GetTickCount64()))
                            panel->pumpPointers(*generation, desktop.pollPointer);
                    }
                    // Retain the periodic check for subscription changes,
                    // scheduled swipe samples and workers without an event.
                    panel->waitForUpdate(8);
                }
            } catch (...) {
                failure = std::current_exception();
                if (test) cancelled = true;
            }
            if (window || test) panel->closePointers();
        });
        int result = 125;
        std::exception_ptr bootFailure;
        try { result = iuwp::runSystemProcess(guest, trace); }
        catch (...) { bootFailure = std::current_exception(); }
        stop = true;
        panel->notifyReader();
        if (window || test) panel->closePointers();
        reader.join();
        guest.systemChildren->shutdown();
        if (failure) std::rethrow_exception(failure);
        if (bootFailure) std::rethrow_exception(bootFailure);
        if (capture && !captured && !result) throw std::runtime_error("no system display frame submitted");
        if (test && cancelled) {
            traceBootShutdown(trace, "test-stop", result);
        } else if (window && desktop.cancelled && desktop.cancelled() && !result) {
            traceBootShutdown(trace, "window-close", 0);
        } else {
            traceBootShutdown(trace, "guest-exit", result);
        }
        return result;
    };
    return window ? iuwp::runDesktop(L"iNT · iOS", paths, run, trace, iuwp::DesktopLaunch::direct, &pointers)
                  : run(paths);
}

static uint32_t editingKey(std::wstring_view name) {
    if (name == L"select-all") return IUWP_KEY_SELECT_ALL;
    if (name == L"copy") return IUWP_KEY_COPY;
    if (name == L"cut") return IUWP_KEY_CUT;
    if (name == L"paste") return IUWP_KEY_PASTE;
    if (name == L"export-pasteboard") return IUWP_KEY_EXPORT_BOARD;
    if (name == L"import-pasteboard") return IUWP_KEY_IMPORT_BOARD;
    if (name == L"left") return IUWP_KEY_LEFT;
    if (name == L"right") return IUWP_KEY_RIGHT;
    if (name == L"home") return IUWP_KEY_HOME;
    if (name == L"end") return IUWP_KEY_END;
    if (name == L"shift-left") return IUWP_KEY_SELECT_LEFT;
    if (name == L"shift-right") return IUWP_KEY_SELECT_RIGHT;
    if (name == L"shift-home") return IUWP_KEY_SELECT_HOME;
    if (name == L"shift-end") return IUWP_KEY_SELECT_END;
    if (name == L"delete") return IUWP_KEY_FORWARD_DELETE;
    if (name == L"backspace") return IUWP_KEY_DELETE;
    if (name == L"enter") return IUWP_KEY_RETURN;
    if (name == L"escape") return IUWP_KEY_ESCAPE;
    return 0;
}

static int inspectSystem(const wchar_t* directory) {
    try {
        if (!std::filesystem::is_directory(directory))
            throw std::runtime_error("expected an extracted system directory");
        const auto root = std::filesystem::canonical(directory);
        const auto interpreter = iuwp::systemInterpreter(root, "/usr/lib/dyld");
        // Startup registers dyld by Windows file identity for the guest VFS.
        // For example, a mounted CDFS volume can be readable without FileIdInfo.
        iuwp::Files::identity(interpreter);
        const auto image = iuwp::readImage(interpreter);
        iuwp::parse(image, iuwp::LoadMode::linker, idroid::vm::kGuestLo);
        std::string guestPath;
        const auto cachePath = iuwp::systemCache(root, guestPath);
        iuwp::SharedCache cache(cachePath);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 125;
    }
}

int wmain(int argc, wchar_t** argv) {
    LARGE_INTEGER entry{};
    QueryPerformanceCounter(&entry);
    // A guest write(2) to a pipe must be visible before its next blocking
    // read, including when the host is running as a background service.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::wstring_view(argv[1]) == L"--gpu-worker") return iuwp::gpu::runWorker(argc, argv);
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-system") return inspectSystem(argv[2]);
#ifndef IUWP_NATIVE_BACKEND
    if (argc > 1 && std::wstring_view(argv[1]) == L"--trust-worker") return iuwp::runTrust(argc, argv);
#endif
    if (argc > 1 && std::wstring_view(argv[1]) == L"--system-child") {
        _setmode(_fileno(stdout), _O_BINARY);
        _setmode(_fileno(stderr), _O_BINARY);
        return iuwp::runSystemChild(argc, argv);
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"--activate-window") {
        try { return iuwp::activateDesktop(argv[2]) ? 0 : 1; }
        catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 125; }
    }
    iuwp::Backend backend = iuwp::Backend::automatic;
    int first = 1;
    bool boot = false;
    std::optional<iuwp::GpuMode> gpuMode;
    std::map<std::string, std::string> spawnHelpers;
    bool traceServices = false;
    bool trace = false, window = false, localPasteboard = false, closeAfterFrame = false;
    bool metalFramesOnly = false;
    auto desktopLaunch = iuwp::DesktopLaunch::direct;
    auto network = iuwp::NetworkMode::off;
    iuwp::Display display;
    bool autoOrient = false;
    std::string bundleIdentifier;
    const wchar_t* framePath = nullptr;
    const wchar_t* touchDirectory = nullptr;
    std::vector<std::filesystem::path> pickedFiles;
    bool cancelPicker = false;
    std::vector<std::string> environment;
    std::vector<std::string> systemEnvironment;
    const wchar_t* runtime = nullptr;
    const wchar_t* npuModel = nullptr;
    const wchar_t* coreMlRuntime = nullptr;
    struct FrameStep {
        iuwp::PointerPosition point{};
        uint32_t wait = 0;
        std::optional<iuwp::PointerPosition> destination{};
        uint32_t key = 0;
        std::u16string text{};
        size_t picker = 0;
    };
    std::vector<FrameStep> steps;
    size_t pickerSteps = 0;
    bool editing = false, transferBoard = false, isolatedPasteboard = false;
    uint64_t instructions = 0;
    uint32_t timeout = 0;
    uint32_t bootProcessLimit = 0;
    bool idleExit = false;
    const wchar_t* servicePolicy = nullptr;
    uint32_t bootClockDivisor = 0;
    const wchar_t *dyld = nullptr, *home = nullptr, *cache = nullptr, *sysroot = nullptr, *systemData = nullptr;
    while (first < argc) {
        auto arg = std::wstring_view(argv[first]);
        if (arg == L"--coreml-runtime") {
            if (coreMlRuntime || ++first >= argc || !*argv[first]) return 125;
            coreMlRuntime = argv[first++];
            continue;
        }
        if (arg == L"--npu-model") {
            if (npuModel || ++first >= argc || !*argv[first]) {
                std::fprintf(stderr, "expected one --npu-model FILE\n");
                return 125;
            }
            npuModel = argv[first++];
            continue;
        }
        if (arg == L"--backend") {
            auto mode = ++first < argc ? std::wstring_view(argv[first++]) : std::wstring_view{};
            if (mode == L"auto") backend = iuwp::Backend::automatic;
            else if (mode == L"native") backend = iuwp::Backend::native;
            else if (mode == L"translated") backend = iuwp::Backend::translated;
            else {
                std::fprintf(stderr, "expected --backend auto|native|translated\n");
                return 125;
            }
            continue;
        }
        if (arg == L"--boot" && !boot) { boot = true; ++first; continue; }
        if (arg == L"--trace-services") { traceServices = true; ++first; continue; }
        if (arg == L"--gpu-mode") {
            if (gpuMode || first + 1 >= argc || !(gpuMode = iuwp::system_process::parseGpuMode(argv[first + 1]))) {
                std::fprintf(stderr, "expected one --gpu-mode full|apps|services\n");
                return 125;
            }
            first += 2;
            continue;
        }
        if (arg == L"--idle-exit" && !idleExit) { idleExit = true; ++first; continue; }
        if (arg == L"--service-policy" && !servicePolicy && first + 1 < argc && *argv[first + 1]) {
            servicePolicy = argv[first + 1];
            first += 2;
            continue;
        }
        if (arg == L"--trace") { trace = true; ++first; continue; }
        if (arg == L"--isolated-pasteboard") { isolatedPasteboard = true; ++first; continue; }
        if (arg == L"--local-pasteboard") { localPasteboard = true; ++first; continue; }
        if (arg == L"--network") {
            auto mode = ++first < argc ? std::wstring_view(argv[first++]) : std::wstring_view{};
            if (mode == L"off") network = iuwp::NetworkMode::off;
            else if (mode == L"loopback") network = iuwp::NetworkMode::loopback;
            else if (mode == L"client") network = iuwp::NetworkMode::client;
            else {
                std::fprintf(stderr, "expected --network off|loopback|client\n");
                return 125;
            }
#ifdef IUWP_NATIVE_BACKEND
            if (network != iuwp::NetworkMode::off) {
                std::fprintf(stderr, "guest networking requires the translated runtime\n");
                return 125;
            }
#endif
            continue;
        }
        if (arg == L"--reuse-window" || arg == L"--exclusive-window") {
            auto mode = arg == L"--reuse-window" ? iuwp::DesktopLaunch::reuse : iuwp::DesktopLaunch::exclusive;
            if (desktopLaunch != iuwp::DesktopLaunch::direct && desktopLaunch != mode) {
                std::fprintf(stderr, "choose only one window launch mode\n");
                return 125;
            }
            desktopLaunch = mode;
            ++first;
            continue;
        }
        if (arg == L"--window") { window = true; ++first; continue; }
        if (arg == L"--boot-touch-test" && !touchDirectory && first + 1 < argc) {
            touchDirectory = argv[first + 1];
            first += 2;
            continue;
        }
        if (arg == L"--close-after-frame") { closeAfterFrame = true; ++first; continue; }
        if (arg == L"--metal-frames-only") { metalFramesOnly = true; ++first; continue; }
        if (arg == L"--cancel-picker") { cancelPicker = true; ++first; continue; }
        if (arg == L"--pick-file") {
            if (first + 1 >= argc || !*argv[first + 1] || pickedFiles.size() >= IUWP_DOCUMENT_COUNT) {
                std::fprintf(stderr, "expected a nonempty --pick-file argument, up to %u files\n", IUWP_DOCUMENT_COUNT);
                return 2;
            }
            pickedFiles.emplace_back(argv[first + 1]);
            first += 2;
            continue;
        }
        if ((arg == L"--guest-env" || arg == L"--system-env") && first + 1 < argc) {
            bool bootWide = arg == L"--system-env";
            auto& targetEnv = bootWide ? systemEnvironment : environment;
            std::string entry;
            try { entry = utf8(argv[first + 1]); }
            catch (const std::runtime_error& error) {
                std::fprintf(stderr, "iuwp: %s\n", error.what());
                return 2;
            }
            auto pos = entry.find('=');
            auto key = entry.substr(0, pos);
            if (!pos || pos == std::string::npos || key == "HOME" || key == "CFFIXED_USER_HOME" ||
                key == "TMPDIR" || key.starts_with("DYLD_") ||
                (bootWide && (key.starts_with("LD_") || key.starts_with("__XPC"))) ||
                key == "FEATUREFLAGS_ENABLED" || key == "FEATUREFLAGS_DISABLED" || key == "IUWP_TRACE" ||
                key == "IUWP_INTERACTIVE" ||
                std::any_of(targetEnv.begin(), targetEnv.end(), [&](auto& e) { return e.starts_with(key + "="); })) {
                std::fprintf(stderr, "expected %s NAME=VALUE with a unique, non-reserved name\n",
                             bootWide ? "--system-env" : "--guest-env");
                return 2;
            }
            targetEnv.push_back(std::move(entry));
            first += 2;
            continue;
        }
        if (arg == L"--uikit-runtime" && first + 1 < argc) {
            runtime = argv[first + 1];
            first += 2;
            continue;
        }
        if (arg == L"--tap" || arg == L"--swipe") {
            bool swipe = arg == L"--swipe";
            const wchar_t* input = first + 1 < argc ? argv[first + 1] : L"";
            auto coordinate = [&](float& value, wchar_t delimiter) {
                wchar_t* end = nullptr;
                value = std::wcstof(input, &end);
                if (end == input || *end != delimiter || !(value >= 0 && value < 1)) return false;
                input = end + (delimiter != 0);
                return true;
            };
            iuwp::PointerPosition from{}, to{};
            if (!coordinate(from.x, L',') || !coordinate(from.y, swipe ? L',' : 0) ||
                (swipe && (!coordinate(to.x, L',') || !coordinate(to.y, 0) ||
                           (from.x == to.x && from.y == to.y)))) {
                std::fprintf(stderr, "expected %s with image fractions in [0,1)\n",
                             swipe ? "--swipe X1,Y1,X2,Y2" : "--tap X,Y");
                return 125;
            }
            steps.push_back({from, 0, swipe ? std::optional{to} : std::nullopt});
            first += 2;
            continue;
        }
        if (arg == L"--wait-picker") {
            steps.push_back({.picker = ++pickerSteps});
            ++first;
            continue;
        }
        if (arg == L"--wait-frames") {
            auto input = first + 1 < argc ? argv[first + 1] : L"";
            wchar_t* end = nullptr;
            errno = 0;
            auto count = std::wcstoull(input, &end, 10);
            if (!count || errno || count > UINT32_MAX || *input < L'0' || *input > L'9' || *end) {
                std::fprintf(stderr, "expected --wait-frames N with a positive 32-bit frame count\n");
                return 125;
            }
            steps.push_back({{}, uint32_t(count)});
            first += 2;
            continue;
        }
        if (arg == L"--frame" && first + 1 < argc) {
            framePath = argv[first + 1];
            first += 2;
            continue;
        }
        if (arg == L"--type-text" && first + 1 < argc) {
            std::wstring_view value(argv[first + 1]);
            if (value.empty()) {
                std::fprintf(stderr, "expected nonempty --type-text argument\n");
                return 125;
            }
            editing = true;
            steps.push_back({.key = IUWP_KEY_TEXT, .text = std::u16string(value.begin(), value.end())});
            first += 2;
            continue;
        }
        if (arg == L"--key" && first + 1 < argc) {
            auto key = editingKey(argv[first + 1]);
            if (!key) {
                std::fprintf(stderr, "expected --key select-all, copy, cut, paste, export-pasteboard, import-pasteboard, backspace, delete, enter, escape, left, right, home, end, shift-left, shift-right, shift-home or shift-end\n");
                return 125;
            }
            editing = true;
            if (key == IUWP_KEY_EXPORT_BOARD || key == IUWP_KEY_IMPORT_BOARD) transferBoard = true;
            steps.push_back({.key = key});
            first += 2;
            continue;
        }
        if (arg == L"--spawn-helper" && first + 2 < argc) {
            auto path = utf8(argv[first + 1]), digest = utf8(argv[first + 2]);
            if (spawnHelpers.size() >= 16 || path.size() > 517 || !path.starts_with(iuwp::Mounts::app) ||
                digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != digest.npos ||
                !spawnHelpers.emplace(std::move(path), std::move(digest)).second) {
                std::fprintf(stderr, "invalid installed helper approval\n");
                return 125;
            }
            first += 3;
            continue;
        }
        if (arg == L"--bundle-id" && first + 1 < argc) {
            bundleIdentifier = utf8(argv[first + 1]);
            if (bundleIdentifier.empty() ||
                bundleIdentifier.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")
                    != std::string::npos) {
                std::fprintf(stderr, "invalid bundle identifier\n");
                return 125;
            }
            first += 2;
            continue;
        }
        if (arg == L"--timeout-ms" || arg == L"--instruction-limit") {
#if defined(IUWP_NATIVE_BACKEND)
            std::fprintf(stderr, "execution limits require the translated backend\n");
            return 125;
#else
            wchar_t* end = nullptr;
            auto input = first + 1 < argc ? argv[first + 1] : L"";
            errno = 0;
            auto value = std::wcstoull(input, &end, 10);
            if (!value || errno || *input < L'0' || *input > L'9' || *end ||
                (arg == L"--timeout-ms" && value > UINT32_MAX)) {
                std::fprintf(stderr, "invalid execution limit\n");
                return 125;
            }
            if (arg == L"--timeout-ms") timeout = uint32_t(value);
            else instructions = value;
            first += 2;
            continue;
#endif
        }
        if (arg == L"--display" && first + 1 < argc) {
            std::wstring_view size(argv[first + 1]);
            autoOrient = size == L"auto-portrait" || size == L"auto-landscape";
            if (autoOrient) {
                display = {390, 844, 1};
                if (size == L"auto-landscape") std::swap(display.width, display.height);
                first += 2;
                continue;
            }
            wchar_t* end = nullptr;
            display.width = std::wcstof(argv[first + 1], &end);
            display.height = *end == L'x' ? std::wcstof(end + 1, &end) : 0;
            display.scale = *end == L'@' ? std::wcstof(end + 1, &end) : 1;
            if (*end || !display.available()) {
                std::fprintf(stderr, "invalid display, expected WIDTHxHEIGHT[@SCALE]\n");
                return 125;
            }
            first += 2;
            continue;
        }
        if (arg == L"--system-data") {
            if (systemData || ++first == argc || !*argv[first]) return 125;
            systemData = argv[first++];
            continue;
        }
        if (arg == L"--boot-clock-divisor") {
            wchar_t* end = nullptr;
            auto input = first + 1 < argc ? argv[first + 1] : L"";
            auto value = std::wcstoul(input, &end, 10);
            if (bootClockDivisor || *input < L'0' || *input > L'9' || *end ||
                !value || value > idroid::commpage::BootClock::maxDivisor) {
                std::fprintf(stderr, "expected one --boot-clock-divisor between 1 and %u\n",
                             idroid::commpage::BootClock::maxDivisor);
                return 125;
            }
            bootClockDivisor = uint32_t(value);
            first += 2;
            continue;
        }
        if (arg == L"--boot-process-limit" || arg == L"--process-limit") {
            wchar_t* end = nullptr;
            auto input = first + 1 < argc ? argv[first + 1] : L"";
            auto value = std::wcstoul(input, &end, 10);
            if (bootProcessLimit || *input < L'0' || *input > L'9' || *end ||
                value < 2 || value > iuwp::system_process::Table::maximumProcessLimit) {
                std::fprintf(stderr, "expected one --boot-process-limit between 2 and %u\n",
                             iuwp::system_process::Table::maximumProcessLimit);
                return 125;
            }
            bootProcessLimit = uint32_t(value);
            first += 2;
            continue;
        }
        if (arg != L"--dyld" && arg != L"--home" && arg != L"--cache" && arg != L"--sysroot") break;
        if (++first == argc) break;
        if (arg == L"--dyld") dyld = argv[first++];
        else if (arg == L"--home") home = argv[first++];
        else if (arg == L"--sysroot") sysroot = argv[first++];
        else cache = argv[first++];
    }
    if (coreMlRuntime && (boot || npuModel || !sysroot || !home || bundleIdentifier.empty())) {
        std::fprintf(stderr, "Core ML acceleration requires an installed standalone app and a sysroot\n");
        return 125;
    }
    if (npuModel && boot) {
        std::fprintf(stderr, "--npu-model requires a standalone application\n");
        return 125;
    }
    if (gpuMode && !boot) {
        std::fprintf(stderr, "--gpu-mode requires --boot\n");
        return 125;
    }
    if (systemData && !boot) {
        std::fprintf(stderr, "--system-data requires --boot\n");
        return 125;
    }
    if (autoOrient && (!window || boot || framePath)) {
        std::fprintf(stderr, "automatic orientation requires an application window\n");
        return 125;
    }
    if (touchDirectory && (!*touchDirectory || !boot || !display.available() || window || framePath ||
                           network != iuwp::NetworkMode::off)) {
        std::fprintf(stderr, "--boot-touch-test NEW_DIR requires --boot --display and --network off, without --window or --frame\n");
        return 125;
    }
    if (bootClockDivisor && (!boot || (bootClockDivisor > 1 && network != iuwp::NetworkMode::off))) {
        std::fprintf(stderr, "--boot-clock-divisor requires --boot and a scaled clock requires --network off\n");
        return 125;
    }
    if ((idleExit || servicePolicy) && !boot) {
        std::fprintf(stderr, "--idle-exit and --service-policy require --boot\n");
        return 2;
    }
    if (bootProcessLimit && !boot) {
        std::fprintf(stderr, "--boot-process-limit requires --boot\n");
        return 125;
    }
    if (!systemEnvironment.empty() && !boot) {
        std::fprintf(stderr, "--system-env requires --boot\n");
        return 2;
    }
    if (boot && (!sysroot || !*sysroot || first != argc || dyld || cache || home || runtime || !spawnHelpers.empty() ||
                 !bundleIdentifier.empty() || (window && !display.available()) || desktopLaunch != iuwp::DesktopLaunch::direct ||
                 localPasteboard || !steps.empty() || !pickedFiles.empty() || cancelPicker || closeAfterFrame)) {
        std::fprintf(stderr, "usage: iuwp --boot --sysroot <dir> [--display WIDTHxHEIGHT[@SCALE] [--frame NEW.bmp] [--window]] [--gpu-mode full|apps|services] [--boot-process-limit N | --process-limit N] [--idle-exit] [--service-policy FILE] [--boot-clock-divisor N] [--trace] [--timeout-ms N] [--instruction-limit N] [--network off|loopback|client] [--guest-env NAME=VALUE]... [--system-env NAME=VALUE]...\n");
        return 125;
    }
    if (desktopLaunch != iuwp::DesktopLaunch::direct && (!window || !home || bundleIdentifier.empty())) {
        std::fprintf(stderr, "--reuse-window and --exclusive-window require --window, --home and --bundle-id\n");
        return 125;
    }
    if (window && ((!boot && framePath) || !steps.empty())) {
        std::fprintf(stderr, "--window cannot be used with --frame, --tap, --swipe, --wait-frames, --wait-picker, --key or --type-text\n");
        return 125;
    }
    if (metalFramesOnly && (boot || !runtime || !framePath || !display.available())) {
        std::fprintf(stderr, "--metal-frames-only requires an application --uikit-runtime, --display and --frame\n");
        return 1;
    }
    if (closeAfterFrame && (!runtime || !framePath || !display.available())) {
        std::fprintf(stderr, "--close-after-frame requires --uikit-runtime, --display and --frame\n");
        return 125;
    }
    if (editing && (!runtime || !framePath)) {
        std::fprintf(stderr, "--type-text and --key require --uikit-runtime and --frame\n");
        return 125;
    }
    if (localPasteboard && isolatedPasteboard) {
        std::fprintf(stderr, "choose only one pasteboard mode\n");
        return 125;
    }
    if (transferBoard && !localPasteboard && !isolatedPasteboard) {
        std::fprintf(stderr, "pasteboard keys require --local-pasteboard or --isolated-pasteboard\n");
        return 125;
    }
    const bool requirePicker = !pickedFiles.empty() || cancelPicker;
    if (pickerSteps && !requirePicker) {
        std::fprintf(stderr, "--wait-picker requires --pick-file or --cancel-picker\n");
        return 2;
    }
    if (requirePicker && (!runtime || !framePath || (!pickedFiles.empty() && cancelPicker))) {
        std::fprintf(stderr, "use either --pick-file or --cancel-picker with --uikit-runtime and --frame\n");
        return 2;
    }
    if ((!boot && argc <= first) || (framePath && !display.available()) || (!steps.empty() && !framePath)) {
        std::fprintf(stderr, "usage: iuwp [--npu-model FILE] [--backend auto|native|translated] [--trace] [--trace-services] [--local-pasteboard] [--network off|loopback|client] [--timeout-ms N] [--instruction-limit N] [--window [--reuse-window|--exclusive-window]] [--display WIDTHxHEIGHT[@SCALE] [--frame FILE.bmp [--close-after-frame] [--tap X,Y | --swipe X1,Y1,X2,Y2 | --wait-frames N | --wait-picker]... [--type-text TEXT] [--key ACTION]... [--pick-file FILE ... | --cancel-picker]]] [--guest-env NAME=VALUE]... [--bundle-id ID] [--sysroot <dir>] [--uikit-runtime <dir>] [--dyld <MH_DYLINKER>] [--cache <dyld_shared_cache>] [--home <dir>] <ARM64 Mach-O> [args...]\n");
        std::fprintf(stderr, "Use --isolated-pasteboard in place of --local-pasteboard for a private WSM service.\n");
        return 125;
    }
    try {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
        _setmode(_fileno(stderr), _O_BINARY);
#endif
        iuwp::Mounts paths;
        paths.supervised = GetEnvironmentVariableW(L"IUWP_SUPERVISED", nullptr, 0) != 0;
        paths.backend = backend;
        if (boot && backend == iuwp::Backend::native)
            throw std::runtime_error("system boot requires the translated backend");
        paths.traceServices = traceServices && !boot;
        paths.localPasteboard = localPasteboard;
        paths.network = network;
        paths.display = display;
        paths.autoOrient = autoOrient;
        paths.environment = std::move(environment);
        if (sysroot) paths.sysroot = std::filesystem::canonical(sysroot);
        if (boot) {
            paths.systemEnvironment = std::move(systemEnvironment);
            iuwp::system_process::mergeSystemEnvironment(paths.environment, paths.systemEnvironment);
            if (bootClockDivisor && !idroid::commpage::startBootClock(bootClockDivisor)) return 125;
            if (trace || iuwp::system_process::bootMetrics())
                std::fprintf(stderr, "boot-clock divisor=%u\n", bootClockDivisor ? bootClockDivisor : 1u);
            paths.init = true;
            paths.gpuMode = gpuMode.value_or(iuwp::GpuMode::full);
            paths.cpuCompositor = true; // A panel boot updates this after probing the bridge.
            paths.traceBootIpc = trace && (paths.supervised || GetEnvironmentVariableW(L"IUWP_BOOT_IPC_TRACE", nullptr, 0));
            paths.bootProcessLimit = bootProcessLimit;
            paths.idleExit = idleExit;
            if (servicePolicy) paths.servicePolicy = std::filesystem::canonical(servicePolicy);
            if (systemData) iuwp::mountSystemData(paths, systemData);
            paths.executableName = "/sbin/launchd";
            paths.instructionLimit = instructions;
            paths.timeoutMs = timeout;
            if (framePath || window || touchDirectory)
                return runBootPanel(std::move(paths), trace, framePath, window, touchDirectory);
            int status = iuwp::runSystemProcess(paths, trace);
            traceBootShutdown(trace, "guest-exit", status);
            return status;
        }
        for (auto& pickedFile : pickedFiles) {
            pickedFile = std::filesystem::absolute(pickedFile);
            if (!std::filesystem::is_regular_file(pickedFile))
                throw std::runtime_error("--pick-file requires an existing regular file");
            // The first frame is written before UIKit requests its import.
            // Compare file identity, including case variants and hard links.
            if (std::filesystem::exists(framePath) && std::filesystem::equivalent(pickedFile, framePath))
                throw std::runtime_error("--frame and --pick-file must refer to different files");
        }
        std::filesystem::path executable;
        iuwp::system_process::Handle installation;
        if (home) executable = std::filesystem::absolute(argv[first]).lexically_normal();
        if (home && !bundleIdentifier.empty()) {
            auto data = std::filesystem::absolute(home).lexically_normal();
            if (iuwp::installedApp(executable.parent_path(), data, bundleIdentifier)) {
                // Keep the installed tree in place even if its Python launcher exits early.
                paths.installation = executable.parent_path().parent_path();
                auto dir = CreateFileW(paths.installation.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (dir == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open the installed app directory");
                installation.reset(dir);
                FILE_ATTRIBUTE_TAG_INFO info{};
                if (!GetFileInformationByHandleEx(dir, FileAttributeTagInfo, &info, sizeof info) ||
                    !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    throw std::runtime_error("invalid installed app directory");
            }
        }
        if (!spawnHelpers.empty()) {
            if (!installation || dyld || cache)
                throw std::runtime_error("app helper approvals require an installed bundle and its standard loader");
            paths.spawnHelpers = std::move(spawnHelpers);
        }
        if (desktopLaunch == iuwp::DesktopLaunch::reuse && iuwp::activateDesktop(home)) return 0;
        if (npuModel) paths.npu = [session = iuwp::openNpu(npuModel)](uint32_t slot) {
            return slot ? nullptr : session;
        };
        auto bytes = home ? iuwp::readMountedImage(executable) : iuwp::readImage(argv[first]);
        auto mode = (dyld || sysroot) ? iuwp::LoadMode::dynamic :
                    (home || cache) ? iuwp::LoadMode::embedded : iuwp::LoadMode::direct;
        auto image = iuwp::parse(bytes, mode);
        image.trace = trace;
        if (trace && window) {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            std::fprintf(stderr, "iUWP startup-qpc=%lld,%lld\n", entry.QuadPart, frequency.QuadPart);
        }
        if (runtime) {
            if (!sysroot || !home || bundleIdentifier.empty() || (!window && !framePath && !localPasteboard))
                throw std::runtime_error("runtime requires an installed app, a sysroot and a window, frame or local pasteboard");
            paths.runtime = std::filesystem::absolute(runtime).lexically_normal();
            if (window || framePath) paths.runtimeLibraries.push_back(iuwp::Mounts::uiLibrary);
            if (localPasteboard) paths.runtimeLibraries.push_back(iuwp::Mounts::pasteboardLibrary);
        }
        if (coreMlRuntime) {
            auto root = std::filesystem::canonical(coreMlRuntime);
            if (runtime && !std::filesystem::equivalent(paths.runtime, root / "Runtime"))
                throw std::runtime_error("inconsistent application runtime directories");
            paths.runtime = root / "Runtime";
            paths.runtimeLibraries.push_back("iUWPCoreML.dylib");
            paths.npu = iuwp::coreMlProvider(root / "models");
        }
        if (!paths.runtimeLibraries.empty()) {
            for (auto name : paths.runtimeLibraries) {
                auto library = iuwp::readMountedImage(paths.runtime / name);
                auto sig = iuwp::codesign::signature(library);
                if (!sig || !iuwp::signedRange(library, sig->dataoff, sig->datasize))
                    throw std::runtime_error("invalid UIKit runtime signature");
                if (idroid::macho::parse_header(library.data()).filetype != a64::MH_DYLIB)
                    throw std::runtime_error("expected a UIKit runtime dylib");
            }
            if (window || framePath) {
                std::wstring file;
                if (iuwp::Mounts::resolve(paths.runtime, iuwp::Mounts::localPlist, file))
                    throw std::runtime_error("invalid UIKit metadata path");
                paths.localInfo = std::filesystem::is_regular_file(file);
            }
        }
        // The isolated service also supports headless clients without UIKit.
        paths.isolatedPasteboard = isolatedPasteboard;
        bool done = false, closeTimedOut = false;
        iuwp::SceneVisibility scene;
        iuwp::CaptureCloseDeadline closeDeadline;
        size_t pickerReplies = 0;
        // A standalone guest may consume a single tap and exit without redrawing.
        const bool requireFinalFrame = runtime || steps.size() > 1 ||
            (!steps.empty() && (steps.front().wait || steps.front().destination));
        // Use the capture clock throughout. The first audio write after
        // delivery can contain unrelated audio, including queued music.
        auto captureMicros = [] {
            return static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        };
        uint64_t inputSequence = 0, pendingTap = 0, pendingAudio = 0;
        if (framePath) {
            auto queue = std::make_shared<iuwp::PointerQueue>();
            // Captures never touch the Windows clipboard. Preserve the private
            // clipboard across taps and waits within the same launch.
            auto local = std::make_shared<std::optional<std::u16string>>();
            paths.present = [framePath, queue, &steps, next = size_t{0}, local,
                             &done, requirePicker, &pickerReplies, closeAfterFrame,
                             &scene, &closeDeadline, trace, metalFramesOnly, captureMicros,
                             &inputSequence, &pendingTap, submitted = uint64_t{0}](iuwp::Frame frame) mutable {
                if (done && closeAfterFrame) return; // Preserve the requested foreground frame.
                if (metalFramesOnly && !frame.metalDrawable) return;
                ++submitted;
                frame.flatten();
                saveFrame(framePath, frame);
                if (trace && metalFramesOnly)
                    std::fprintf(stderr, "capture Metal drawable=%llu size=%ux%u capture_us=%lld\n", submitted,
                        frame.width, frame.height, captureMicros());
                if (!queue->empty()) return;
                if (next < steps.size()) {
                    // Leave input idle until the guest submits N more frames.
                    auto& step = steps[next];
                    // UIKit can delay presentation across many frames. Count
                    // each pick or cancellation once, including an early
                    // reply between the triggering tap and this frame.
                    if (step.picker) {
                        if (pickerReplies >= step.picker) ++next;
                        return;
                    }
                    if (step.wait) {
                        if (!--step.wait) ++next;
                        return;
                    }
                    if (step.key == IUWP_KEY_TEXT) {
                        ++next;
                        if (!queue->pushKey(step.key, step.text))
                            throw std::runtime_error("invalid or oversized --type-text argument");
                        return;
                    }
                    if (step.key) {
                        // Keep consecutive shortcuts in one queue so UIKit
                        // edits between keys without waiting for a screenshot.
                        do {
                            auto key = steps[next++].key;
                            iuwp::ClipboardAction action;
                            if (iuwp::writesClipboard(key))
                                action.copy = [local](std::u16string_view value) {
                                    local->emplace(value);
                                    return true;
                                };
                            if (iuwp::readsClipboard(key)) action.paste = [local] { return *local; };
                            if (!queue->pushKey(key, {}, std::move(action)))
                                throw std::runtime_error("too many --key events");
                        } while (next < steps.size() && steps[next].key && steps[next].key != IUWP_KEY_TEXT);
                        return;
                    }
                    ++next;
                    if (step.destination) {
                        if (!queue->swipe(step.point, *step.destination))
                            throw std::runtime_error("cannot enqueue swipe");
                        return;
                    }
                    if (trace && metalFramesOnly) {
                        pendingTap = ++inputSequence;
                        std::fprintf(stderr, "capture tap=%llu drawable=%llu enqueue_us=%lld\n",
                                     inputSequence, submitted, captureMicros());
                    }
                    queue->push(IUWP_POINTER_DOWN, 1, step.point);
                    queue->push(IUWP_POINTER_UP, 1, step.point);
                } else if (!requirePicker || pickerReplies) {
                    done = true;
                    if (closeAfterFrame) {
                        scene.close();
                        closeDeadline.start(GetTickCount64());
                    }
                }
            };
            auto delivered = [trace, metalFramesOnly, captureMicros, &pendingTap, &pendingAudio](auto phase) {
                if (trace && metalFramesOnly && pendingTap && phase == IUWP_POINTER_DOWN) {
                    pendingAudio = std::exchange(pendingTap, 0);
                    std::fprintf(stderr, "capture tap=%llu poll_us=%lld\n", pendingAudio, captureMicros());
                }
            };
            paths.pollPointer = [queue, delivered] {
                auto event = queue->poll();
                if (event) delivered(event->phase);
                return event;
            };
            paths.pollInput = [queue, delivered] {
                auto event = queue->pollInput();
                if (event) delivered(event->pointer.phase);
                return event;
            };
            // Opt-in captures use the same FrontBoard transition as WM_CLOSE.
            // A timeout cannot stand in for a successful scripted shutdown.
            if (closeAfterFrame) {
                paths.visibility = &scene;
                paths.cancelled = [&] {
                    if (done && closeDeadline.expired(GetTickCount64(), scene.closePhase())) closeTimedOut = true;
                    return closeTimedOut;
                };
            } else if (runtime) paths.cancelled = [&done] { return done; };
        }
        paths.bundleIdentifier = bundleIdentifier;
        // A UIKit capture covers framework startup and a main loop iteration.
        // Window sessions still run until close unless explicitly limited.
        paths.instructionLimit = !instructions && runtime && framePath ? 600'000'000 : instructions;
        paths.timeoutMs = !timeout && runtime && framePath ? 180'000 : timeout;
        if (dyld) paths.interpreter = dyld;
        if (cache) {
            paths.cache = cache;
            paths.cacheName = "/" + utf8(paths.cache.filename().native());
        }
        iuwp::prepareSystem(image, bytes, paths);
        std::vector<std::string> args;
        for (auto i = first; i < argc; ++i) args.push_back(utf8(argv[i]));
        if (runtime && std::find(args.begin() + 1, args.end(), "-_UIRemoteKeyboardsEnabled") == args.end()) {
            // Standard NSArgumentDomain preference used by ioswine's qrun.
            args.insert(args.begin() + 1, {"-_UIRemoteKeyboardsEnabled", "NO"});
        }
        bool embedded = !image.viaDyld && (home || cache || !image.initSections.empty());
        if (!home && (embedded || image.viaDyld)) executable = std::filesystem::canonical(argv[first]);
        if (embedded)
            iuwp::BundleLinker{}.resolve(executable, image, bytes);
        if (home || image.viaDyld) {
            const auto& exe = executable;
            if (image.viaDyld) paths.executable = exe;
            if (home) {
                paths.home = std::filesystem::canonical(home);
                if (!std::filesystem::is_directory(paths.home))
                    throw std::runtime_error("expected an application data directory");
                paths.bundle = exe.parent_path();
            }
            paths.executableName = std::string(iuwp::Mounts::app) + utf8(exe.filename().native());
            args[0] = paths.executableName;
        }
        if (!paths.home.empty() && !paths.sysroot.empty()) {
            if (iuwp::overlap(paths.home, paths.sysroot))
                throw std::runtime_error("application home and system directory must not overlap");
        }
#ifndef IUWP_NATIVE_BACKEND
        if (image.viaDyld && image.cache) iuwp::configureTrust(paths, trace);
#endif
        if (framePath && runtime) {
            // Repeated --pick-file arguments form one selection. Consume
            // it even on a refused mode, so later requests cannot reuse it.
            paths.pickDocument = [home = paths.home, files = std::move(pickedFiles), &pickerReplies]
                                 (std::optional<iuwp::PickFilter> filter) mutable -> std::vector<std::string> {
                ++pickerReplies;
                auto choice = std::exchange(files, {});
                if (!filter) return {};
                return iuwp::stageDocuments(home, choice, *filter);
            };
        }
        auto run = [&](const iuwp::Mounts& mounts) {
            if (!mounts.present || mounts.systemMode()) return iuwp::run(image, bytes, args, mounts);
            iuwp::AudioOutput audio(trace);
            auto application = mounts;
            std::function<std::string()> gpuName;
            application.clearTexture = iuwp::gpuClear(trace, gpuName, application.gpuCommand,
                                                       window ? &application.gpuScanout : nullptr);
            if (application.clearTexture && !mounts.runtime.empty()) {
                std::wstring plugin, info;
                if (iuwp::Mounts::resolve(mounts.runtime, "iUWPGPU.bundle/iUWPGPU", plugin) ||
                    iuwp::Mounts::resolve(mounts.runtime, "iUWPGPU.bundle/Info.plist", info))
                    throw std::runtime_error("invalid Metal bundle path");
                if (std::filesystem::is_regular_file(plugin) && std::filesystem::is_regular_file(info)) {
                    // The pinned loader walks from a drive root, without the Win32 extended path prefix.
                    auto driver = iuwp::readMountedImage(mounts.runtime / "iUWPGPU.bundle" / "iUWPGPU");
                    auto sig = iuwp::codesign::signature(driver);
                    constexpr uint32_t machBundle = 8; // MH_BUNDLE
                    if (!sig || !iuwp::signedRange(driver, sig->dataoff, sig->datasize) ||
                        idroid::macho::parse_header(driver.data()).filetype != machBundle)
                        throw std::runtime_error("invalid Metal bundle image");
                    application.metalPlugin = true;
                    if (gpuName) application.gpuName = gpuName();
                }
            }
            application.playAudio = [&](uint32_t rate, std::span<const float> samples) {
                const int result = audio.transfer(rate, samples);
                if (pendingAudio && !samples.empty() && result > 0) {
                    std::fprintf(stderr, "capture tap=%llu audio_write_us=%lld rate=%u\n",
                                 pendingAudio, captureMicros(), rate);
                    pendingAudio = 0;
                }
                return result;
            };
            return iuwp::run(image, bytes, args, application);
        };
        if (window) {
            auto name = std::filesystem::path(argv[first]).filename().wstring();
            return iuwp::runDesktop(L"iNT · " + name, std::move(paths), run, trace, desktopLaunch);
        }
        int status = run(paths);
        if (!status && requireFinalFrame && framePath && !done)
            throw std::runtime_error("application exited before the requested frame");
        if (!status && closeAfterFrame && (closeTimedOut || scene.closePhase() != iuwp::SceneVisibility::ClosePhase::exit))
            throw std::runtime_error("UIKit did not finish closing after capture");
        return status;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "iuwp: %s\n", e.what());
        if (boot) traceBootShutdown(trace, classifyBootError(e.what()), 125);
        return 125;
    }
}

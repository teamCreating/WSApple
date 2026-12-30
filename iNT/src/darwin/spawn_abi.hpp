// Darwin 64-bit spawn encodings from XNU spawn_internal.h and spawn.h.
#pragma once
#include "../runtime/mobile_identity.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

namespace iuwp::spawn_abi {
struct Block {
    uint64_t size = 0, pointer = 0;
    bool valid() const { return bool(size) == bool(pointer); }
};
struct Descriptor {
    Block attributes, actions;
    static constexpr size_t extensionCount = 7, macIndex = 1, personaIndex = 3, credentialsIndex = 4;
    std::array<Block, extensionCount> extensions;
};
static_assert(sizeof(Descriptor) == 144);
// LP64 _posix_spawn_mac_policy_extensions. Only the first count slots
// contain initialized entries. Data belongs to the spawning process.
struct MacExtension {
    std::array<char, 128> policy;
    uint64_t data, length;
    bool valid(size_t page) const {
        return policy[0] && std::ranges::find(policy, '\0') != policy.end() &&
               data && length && length <= page && data <= UINT64_MAX - length;
    }
};
struct MacHeader {
    int32_t capacity, count;
    bool valid(uint64_t bytes, size_t page) const {
        return bytes <= page && capacity >= count && count > 0 &&
               bytes == sizeof(MacHeader) + uint64_t(capacity) * sizeof(MacExtension);
    }
};
static_assert(sizeof(MacHeader) == 8 && sizeof(MacExtension) == 144);
// 24C69 libsystem_sandbox stores lengths excluding the terminator.
// Its setters leave the unused tails uninitialized.
struct SandboxAttributes {
    uint32_t version, bytes, profileLength, containerLength;
    std::array<char, 64> profile;
    std::array<char, 1024> container;
    bool valid() const {
        auto terminated = [](const auto& text, uint32_t length) {
            return length < text.size() && std::ranges::find(text, '\0') == text.begin() + length;
        };
        return !version && bytes == sizeof(*this) && terminated(profile, profileLength) &&
               terminated(container, containerLength);
    }
};
static_assert(sizeof(SandboxAttributes) == 0x450);
using mobile::mobileContainers;
using mobile::applicationContainer;
using mobile::mobileGroups;
struct Coalition {
    uint64_t id;
    uint32_t role, reserved;
    uint64_t padding;
};
static_assert(sizeof(Coalition) == 24);
// XNU bsd/sys/spawn_internal.h with NGROUPS=16 and MAXLOGNAME=255.
struct PosixCredentials {
    uint32_t flags, uid, gid, groupCount;
    std::array<uint32_t, 16> groups;
    uint32_t membershipUid;
    std::array<char, 256> login;
};
static_assert(sizeof(PosixCredentials) == 340);
struct Persona {
    uint32_t id, flags, uid, gid, groupCount;
    std::array<uint32_t, 16> groups;
    uint32_t membershipUid;
};
static_assert(sizeof(Persona) == 88);
// KAUTH_UID_NONE from XNU bsd/sys/kauth.h disables external group lookup.
constexpr uint32_t noMembershipUid = UINT32_MAX - 100u;
enum CredentialFlag : uint32_t {
    credentialUid = 0x10000, credentialGid = 0x20000,
    credentialGroups = 0x40000, credentialLogin = 0x80000,
};
// A service in the system persona may spell out launchd's existing root
// identity with no supplementary groups. This shape never grants new IDs.
inline bool inheritedServiceIdentity(const PosixCredentials& c) {
    constexpr auto all = credentialUid | credentialGid | credentialGroups | credentialLogin;
    return c.flags == all && !c.uid && !c.gid && !c.groupCount && c.membershipUid == noMembershipUid &&
           (!c.login[0] || !std::memcmp(c.login.data(), "root", 5));
}
inline bool inheritedServicePersona(const Persona& p) {
    return p.id && p.flags == (credentialUid | credentialGid | credentialGroups) &&
           !p.uid && !p.gid && !p.groupCount && p.membershipUid == noMembershipUid;
}
constexpr uint16_t jetsamSet = 0x8000, useEffectivePriority = 1, activeFatal = 4, inactiveFatal = 8;
// XNU spawn_internal.h: the two relaunch behavior bits are advisory
// buckets, independent of the active and inactive footprint limits.
constexpr uint16_t jetsamRelaunchMask = 0x30;
inline uint16_t serviceRelaunchHint(uint16_t flags, bool service) {
    return service && (flags & jetsamSet) ? flags & jetsamRelaunchMask : 0;
}
inline bool serviceJetsam(uint16_t flags, bool replacing, int32_t active, int32_t inactive) {
    if (flags == jetsamSet || flags == (jetsamSet | useEffectivePriority)) return true;
    // Both states enforce their own footprint cap. Require explicit limits
    // since there is no device default to substitute for a missing one.
    if (flags == (jetsamSet | activeFatal | inactiveFatal))
        return active > 0 && inactive > 0;
    // The caller checks the App and plug-in initial launch cases separately.
    return flags == (jetsamSet | inactiveFatal) && (replacing || (active > 0 && active == inactive));
}

enum Flag : uint16_t {
    resetIds = 0x1, setGroup = 0x2, setSignalDefault = 0x4, setSignalMask = 0x8,
    setExec = 0x40, startSuspended = 0x80, nanoAllocator = 0x200, setSession = 0x400, closeUnlisted = 0x4000,
};
struct Attributes {
    uint16_t flags, padding;
    uint32_t signalDefault, signalMask;
    int32_t group;
};
static_assert(sizeof(Attributes) == 16);
// Public XNU xnu-12377.1.9 has seven pointer fields after 192 bytes.
// The original iOS 27.3 libsystem_kernel allocates 256 bytes, publishes that
// size in posix_spawn, and reads those pointers at offsets 0xc8 through 0xf8.
inline constexpr size_t xnuAttributeBytes = 248, ios27AttributeBytes = 256;
inline constexpr size_t portSpaceHardLimitOffset = 0x88;
// On iOS 27 the last scalar before the extension pointers at 0xc8
// follows the two kqueue workloop limits, just as in XNU spawn_internal.h.
inline uint32_t takeConclaveLimit(std::span<uint8_t> data) {
    if (data.size() != ios27AttributeBytes) return 0;
    uint32_t limit;
    std::memcpy(&limit, data.data() + 0xc4, sizeof limit);
    std::ranges::fill(data.subspan(0xc4, sizeof limit), 0);
    return limit;
}
inline bool supportedAttributeLayout(uint64_t bytes) {
    return bytes == xnuAttributeBytes || bytes == ios27AttributeBytes;
}

// XNU osfmk/kern/cs_blobs.h.
constexpr uint8_t systemServiceLaunch = 1, applicationLaunch = 3;
// XNU bsd/sys/spawn.h and bsd/kern/kern_exit.c.
constexpr uint32_t panicOnCrash = 0x1, panicOnNonzeroExit = 0x2;
constexpr uint32_t appDefault = 0x100, appNonUi = 0x200;
constexpr uint32_t daemonInteractive = 0x400, daemonBackground = 0x500, daemonAdaptive = 0x600;
// XNU bsd/sys/resource_private.h.
// PRIO_DARWIN_ROLE values from bsd/sys/resource_private.h, not Mach task_role_t.
constexpr uint32_t darwinRole = 6, uiFocal = 1, nonUiRole = 3, backgroundRole = 4, userInitiatedRole = 7;
inline bool backgroundSceneRole(uint32_t role) { return role == nonUiRole || role == backgroundRole; }

struct Policy {
    uint32_t processType = 0, crashBehavior = 0, taskSecurity = 0;
    uint8_t launchType = 0;
    bool replace = false;
    std::string signingIdentifier{}, container{};
    bool systemExtension = false, proxyWidget = false, backgroundScene = false;
    bool plugin() const { return systemExtension || proxyWidget; }

    bool systemService() const { return launchType == systemServiceLaunch; }
    bool nonUiExtension() const {
        return systemExtension && systemService() && processType == appNonUi && !replace &&
               !taskSecurity && !crashBehavior;
    }
    bool daemonScheduling() const {
        return processType == daemonInteractive || processType == daemonBackground || processType == daemonAdaptive;
    }
    bool systemApplication() const {
        return launchType == applicationLaunch && processType == appDefault && !replace &&
               !taskSecurity && !crashBehavior;
    }
    bool proxyApplication() const {
        return launchType == applicationLaunch && replace && !processType && !taskSecurity && !crashBehavior;
    }
    bool proxyBundle() const { return proxyApplication() || proxyWidget; }
    bool managedLaunch() const {
        return systemService() || systemApplication() || proxyBundle();
    }

    const char* unsupportedBehavior(bool verifiedProxy = false) const {
        if (crashBehavior & ~(panicOnCrash | panicOnNonzeroExit)) return "crash-policy";
        // Interactive early boot helpers execute synchronously with launchd.
        // Mach importance propagation across services is still unsupported.
        if (processType == appDefault || (systemService() && daemonScheduling())) return nullptr;
        // Direct non-UI ExtensionKit launches are checked against the
        // signed provider and plugin container before this final gate.
        if (nonUiExtension()) return nullptr;
        // xpcproxy may also start as APP_NONUI for widget requests.
        if (processType == appNonUi && verifiedProxy && systemService() && !replace &&
            !taskSecurity && !crashBehavior) return nullptr;
        if (processType) return "process-type";
        return nullptr;
    }
};

inline Policy readPolicy(std::span<const uint8_t> data) {
    const auto load32 = [&](size_t offset) {
        uint32_t value;
        std::memcpy(&value, data.data() + offset, sizeof value);
        return value;
    };
    const auto security = data.size() == ios27AttributeBytes ? load32(0xac) :
        uint32_t(data[0xaa]) | (uint32_t(data[0xab]) << 8);
    // Field offsets confirmed by the matching original libSystem setters.
    return {load32(0x24), load32(0x94), security, data[0xa8]};
}

enum class LimitResult { ok, invalid, unsupported };

// Consume only recognized fields. defaultExtensions rejects any remainder.
inline LimitResult takeManagedLimits(std::span<uint8_t> input, const Policy& policy, auto& limits,
                                     uint32_t hardLimit, bool trace) {
    if (!policy.managedLaunch() || !supportedAttributeLayout(input.size())) return LimitResult::unsupported;
    auto read = [&](size_t offset, auto value) {
        std::memcpy(&value, input.data() + offset, sizeof value);
        return value;
    };
    auto take = [&](size_t offset) {
        auto value = read(offset, uint32_t{});
        std::ranges::fill(input.subspan(offset, 4), 0);
        return value;
    };
    auto flags = read(0x40, uint16_t{});
    auto relaunch = serviceRelaunchHint(flags, policy.systemService());
    // Both PosterBoard providers and launchd services with POSIXSpawnType
    // App (e.g. kbd) can start with an advisory active limit and a distinct
    // fatal inactive limit. This does not confer application identity.
    const bool appService = policy.systemService() && policy.processType == appDefault &&
        !policy.replace && !policy.taskSecurity && !policy.crashBehavior;
    const bool splitLimits = (policy.plugin() || appService) &&
        (flags & ~relaunch) == (jetsamSet | inactiveFatal) &&
        read(0x48, int32_t{}) > 0 && read(0x4c, int32_t{}) > 0;
    if (splitLimits || serviceJetsam(flags & ~relaunch, policy.replace, read(0x48, int32_t{}),
                           read(0x4c, int32_t{}))) {
        std::ranges::fill(input.subspan(0x40, 2), 0);
        limits.jetsamRelaunchHint = relaunch;
        limits.activeLimitFatal = (flags & activeFatal) != 0;
        limits.inactiveLimitFatal = (flags & inactiveFatal) != 0;
        limits.jetsamPriority = int32_t(take(0x44));
        auto active = int32_t(take(0x48)), inactive = int32_t(take(0x4c));
        if (trace) {
            std::fprintf(stderr, " jetsam-priority=%d limit-mb=%d", limits.jetsamPriority, active);
            if (active != inactive) std::fprintf(stderr, " inactive-limit-mb=%d", inactive);
            if (relaunch) std::fprintf(stderr, " jetsam-relaunch=%x", unsigned(relaunch));
            std::fprintf(stderr, " jetsam-flags=%x", unsigned(flags));
        }
        if (!limits.setMemoryLimits(active, inactive)) return LimitResult::unsupported;
    }
    if ((policy.replace || policy.systemApplication() || policy.systemExtension) && read(0x28, uint64_t{}) == 0xfe &&
        !read(0x30, uint64_t{})) {
        // No CPU monitor interval. Retain the worker's execution budget.
        take(0x28);
    }
    if (policy.processType == appDefault || policy.replace || policy.nonUiExtension()) {
        limits.role = take(0x58);
        limits.threadLimit = take(0x5c);
        if (policy.nonUiExtension()) {
            if (limits.role && limits.role != nonUiRole) return LimitResult::unsupported;
            limits.role = nonUiRole;
        } else if (policy.backgroundScene && policy.systemApplication()) {
            if (!backgroundSceneRole(limits.role)) return LimitResult::unsupported;
        } else if (limits.role > uiFocal) return LimitResult::unsupported;
    }
    if (input.size() == ios27AttributeBytes) {
        limits.portSoftLimit = take(0x84);
        limits.portHardLimit = policy.replace ? take(0x88) : hardLimit;
        if (limits.portHardLimit && limits.portSoftLimit > limits.portHardLimit)
            return LimitResult::invalid;
        limits.crashCount = take(0xb4);
        limits.throttleSeconds = take(0xb8);
    }
    return LimitResult::ok;
}

// Validate the unsupported fields separately. XNU's initializer sets the
// legacy coalition ID to one, and uses -1 for the jetsam defaults and
// CPU_SUBTYPE_ANY. Alignment padding is not initialized by libSystem.
inline bool defaultExtensions(std::span<uint8_t> data, const Policy& policy) {
    const auto harmless = [&](size_t offset, size_t length, uint8_t sentinel) {
        auto field = std::span(data).subspan(offset, length);
        if (!std::ranges::all_of(field, [](uint8_t byte) { return byte == 0; }) &&
            (field.front() != sentinel || !std::ranges::all_of(field.subspan(1), [&](uint8_t byte) {
                return byte == (sentinel == 1 ? 0 : sentinel);
            }))) return false;
        std::ranges::fill(field, 0);
        return true;
    };
    // Old coalition selector, jetsam priority/limits and four CPU subtype defaults.
    if (!harmless(56, 8, 1)) return false;
    for (size_t offset : {68u, 72u, 76u, 112u, 116u, 120u, 124u})
        if (!harmless(offset, 4, 0xff)) return false;
    // LibSystem leaves these alignment bytes uninitialized. Require byte
    // 106 to be neutral in both layouts, since newer XNU uses it for TECS.
    for (size_t offset : {107u, 156u, 157u, 158u, 159u, 169u}) data[offset] = 0;
    if (data.size() == ios27AttributeBytes) {
        // Launch type at 0xa8 and use-sanitizers at 0xb0 are one byte;
        // their following 32-bit fields start at 0xac and 0xb4.
        for (size_t offset : {170u, 171u, 177u, 178u, 179u}) data[offset] = 0;
    }
    // These fields are checked separately before the child is created.
    if (policy.managedLaunch()) data[0xa8] = 0;
    std::ranges::fill(data.subspan(0x24, 4), 0);
    std::ranges::fill(data.subspan(0x94, 4), 0);
    // Extension pointers and additional scalar fields must be inactive.
    return std::ranges::all_of(data.subspan(sizeof(Attributes)), [](uint8_t byte) { return byte == 0; });
}

struct ActionHeader { int32_t capacity, count; };
struct PortAction {
    uint32_t type, mask, name, behavior, flavor, which;
};
static_assert(sizeof(PortAction) == 24);
enum Action : int32_t { openFile, closeFile, duplicateFile, inheritFile };
struct FileAction {
    int32_t kind, fd;
    union {
        int32_t destination;
        struct {
            uint32_t flags;
            uint16_t mode;
            char path[1024];
        } open;
    } argument;
};
static_assert(sizeof(FileAction) == 1040);
}

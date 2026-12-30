#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace iuwp {
// Native-width fields in Darwin's ARM64 proc_info ABI.
struct ProcCredentials {
    uint32_t uid, gid, realUid, realGid, savedUid, savedGid;
};

struct ProcShortInfo {
    uint32_t pid, parentPid, group, status;
    std::array<char, 16> command;
    uint32_t flags;
    ProcCredentials credentials;
    uint32_t reserved = 0;
};
static_assert(sizeof(ProcShortInfo) == 64);

struct ProcBsdInfo {
    uint32_t flags, status, waitStatus, pid, parentPid;
    ProcCredentials credentials;
    uint32_t reserved;
    std::array<char, 16> command;
    std::array<char, 32> name;
    uint32_t fileCapacity, group, jobCount, ttyDevice, ttyGroup;
    int32_t nice;
    uint64_t startSeconds, startMicros;
};
static_assert(sizeof(ProcBsdInfo) == 136);

// XNU user64_kinfo_proc. Never expose host pointers in historical slots.
struct KinfoProc64 {
    uint64_t startSeconds;
    uint32_t startMicros, timePadding;
    uint64_t vmspace, sigacts;
    uint32_t flags;
    uint8_t status, statusPadding[3];
    uint32_t pid;
    uint8_t scheduling[196];
    uint8_t priority, userPriority;
    int8_t nice;
    char command[17];
    uint8_t trailingProc[36];
    uint64_t process, session;
    uint8_t credentialLock[72];
    uint64_t credential;
    uint32_t realUid, savedUid, realGid, savedGid, references, padding;
    uint32_t credReferences, uid;
    uint16_t groupCount, groupPadding;
    uint32_t groups[16];
    uint8_t vm[68];
    uint32_t parentPid, group, jobCount, ttyDevice;
    uint8_t trailingEproc[72];
};
static_assert(sizeof(KinfoProc64) == 648 && offsetof(KinfoProc64, pid) == 40 &&
              offsetof(KinfoProc64, command) == 243 && offsetof(KinfoProc64, process) == 296 &&
              offsetof(KinfoProc64, uid) == 420 && offsetof(KinfoProc64, parentPid) == 560);

struct ProcUniqueInfo {
    std::array<uint8_t, 16> uuid{};
    uint64_t unique = 0, parent = 0;
    int32_t version = 1, parentVersion = 0;
    uint64_t reserved[2]{};
};
static_assert(sizeof(ProcUniqueInfo) == 56);

struct ProcBsdWithUniqueInfo {
    ProcBsdInfo bsd;
    ProcUniqueInfo unique;
};
static_assert(sizeof(ProcBsdWithUniqueInfo) == 192);

namespace proc_dirty {
inline constexpr uint32_t tracked = 1, allowsIdleExit = 2, dirty = 4;
inline constexpr uint32_t visible = tracked | allowsIdleExit | dirty;
// DEFER in the TRACK request shares a bit with IS_DIRTY in the GET reply.
// Keep deferral policy out of both the reply and the Jetsam status word.
inline constexpr uint32_t defer = 4, deferAlways = 16, policyShift = 8;
}

// XNU bsd/sys/kern_memorystatus.h, memorystatus_memlimit_properties_t (v1).
struct MemoryStatusLimits {
    static constexpr uint32_t fatal = 1;
    int32_t active;
    uint32_t activeAttr;
    int32_t inactive;
    uint32_t inactiveAttr;

    static MemoryStatusLimits fromSpawn(const auto& limits) {
        const auto active = limits.memoryLimitMB ? int32_t(limits.memoryLimitMB) : -1;
        return {active, limits.activeLimitFatal ? fatal : 0u,
                limits.inactiveMemoryLimitMB ? int32_t(limits.inactiveMemoryLimitMB) : active,
                limits.inactiveLimitFatal ? fatal : 0u};
    }
};
static_assert(sizeof(MemoryStatusLimits) == 16);

// XNU bsd/sys/kern_memorystatus.h, the original priority-list entry.
struct MemoryStatusPriority {
    static constexpr int32_t defaultPriority = 180, internalPriority = 999;
    uint32_t pid;
    int32_t priority;
    uint64_t userData = 0;
    int32_t limitMiB = -1;
    uint32_t state = 0;

    static bool active(int32_t priority, uint32_t activity) {
        return (activity & proc_dirty::tracked) ? bool(activity & proc_dirty::dirty) : priority > 0;
    }

    void observe(uint32_t activity, bool suspended) {
        constexpr uint32_t suspendedFlag = 0x01, trackedFlag = 0x08, idleFlag = 0x10,
                           dirtyFlag = 0x20, activeFlag = 0x80;
        const bool tracked = activity & proc_dirty::tracked, dirty = activity & proc_dirty::dirty;
        state = (suspended ? suspendedFlag : 0) | (tracked ? trackedFlag : 0) | (dirty ? dirtyFlag : 0);
        if (activity & proc_dirty::allowsIdleExit) state |= idleFlag;
        if (active(priority, activity)) state |= activeFlag;
    }
};
static_assert(sizeof(MemoryStatusPriority) == 24);
}

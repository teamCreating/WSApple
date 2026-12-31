// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from tiann/iDroid f8799cc, kernel/proc.{h,cpp}. Times are host
// monotonic milliseconds, independent of the emulated Mach clock.
#pragma once
#include "proc_info.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>

namespace iuwp::system_process {
struct IdleExitPolicy {
    uint64_t minimumMs = 0;
    unsigned budget = 0;
    bool pressure = false;
    static IdleExitPolicy select(uint64_t uptime, uint64_t hidden, unsigned live, uint64_t ram,
                                 uint64_t availablePct = 100, uint64_t swapPct = 0,
                                 bool idroidJetsam = false) {
        const bool small = ram && ram <= (13ull << 29);
        // iDroid's pressure path uses swap in use as a fraction of physical
        // RAM. Retain the Windows port's opt-in and clean-state requirements.
        if (ram && live && (idroidJetsam || uptime >= 60000)) {
            const uint64_t severe = std::clamp<uint64_t>(((600ull << 20) * 100 + ram - 1) / ram, 6, 11);
            if (availablePct < severe) return {10000, 16, true};
            // iDroid samples real memory immediately. Only the swap-based
            // heuristics wait for boot-time allocation churn to settle.
            if (uptime < 60000) return {};
            const bool foreground = small ?
                swapPct >= 30 && (availablePct < 25 || (availablePct < 32 && live > 95)) :
                swapPct >= 45 && (availablePct < 22 || (availablePct < 28 && live > 140));
            const bool background = hidden >= 30000 && availablePct < 35 &&
                (small ? (swapPct >= 20 && live > 75) : (swapPct >= 25 && live > 110));
            if (foreground || background) return {10000, small ? 6u : 4u, true};
        }
        if (uptime < (small ? 60000u : 90000u)) return {};
        if (small) {
            if (hidden >= 15000 && live > 50) return {20000, 4};
            if (live > 60) return {45000, 4};
        } else {
            if (hidden >= 15000 && live > 65) return {30000, 3};
            if (live > 80) return {120000, 2};
        }
        return {};
    }
    struct ExtensionBudget {
        unsigned extra = 0, shared = 0;
        bool onDemandOnly = true;
    };
    ExtensionBudget extensions(uint64_t ram, uint64_t availablePct, uint64_t swapPct,
                               unsigned onDemand) const {
        if (!ram) return {};
        // iDroid shed_budget: severe pressure shares the existing 16-victim
        // budget. Under ordinary pressure only reclaim the excess providers.
        const auto threshold = std::max<uint64_t>(12, ((1200ull << 20) * 100 + ram - 1) / ram);
        const auto severe = std::clamp<uint64_t>(((600ull << 20) * 100 + ram - 1) / ram, 6, 11);
        if (availablePct < severe) return {0, budget, false};
        if (availablePct < threshold) return {8, 0, availablePct >= 12};
        if (availablePct >= 35) return {};
        const unsigned keep = swapPct >= 25 ? 16 : 32;
        const unsigned extra = onDemand > keep ? std::min(8u, onDemand - keep) : 0;
        const unsigned floor = (ram <= (13ull << 29) ? 4u : 8u) + extra;
        return {extra, pressure && onDemand > floor ? std::min(budget, onDemand - floor) : 0, true};
    }
};

inline bool idleExitUnprotected(std::string_view path) {
    static constexpr std::string_view core[] = {
        "launchd", "SpringBoard", "backboardd", "runningboardd", "configd", "logd",
        "tccd", "securityd", "notifyd", "distnoted", "fseventsd", "containermanagerd",
        "cfprefsd", "lsd", "trustd", "timed", "powerd", "powerexceptionsd",
        "UserEventAgent", "mDNSResponder", "audiomxd", "iconservicesagent", "pkd", "fontservicesd",
        "keybagd", "usermanagerd", "MobileFileIntegrity", "apfs_iosd", "syslogd", "bluetoothd",
        "wifid", "WirelessRadioManager", "PerfPowerServices", "seld", "aonsensed", "dhcp6d",
        "sntpd", "ClarityBoard", "checkerboard", "idroid-daemon", "idroid-installd", "idroid-dns",
        "idroid-location", "idroid-cellular", "idroid-anisette", "idroid-nacd", "cameracaptured", "WindowServer",
        "hidd", "opendirectoryd", "diskarbitrationd", "logind", "loginwindow", "coreaudiod",
        "iconservicesd", "launchservicesd", "coreservicesd", "secinitd", "coreauthd", "amfid",
        "pboard", "xpcproxy", "Setup", "budd", "profiled", "installd",
        "containermanagerd_system", "MobileGestaltHelper", "launchd_cache_loader",
    };
    const auto name = path.substr(path.rfind('/') + 1);
    return !name.empty() && std::ranges::find(core, name) == std::end(core);
}

inline bool idleExitDaemon(std::string_view path, uint16_t relaunch) {
    if (relaunch != 0 && relaunch != 0x10) return false;
    if ((!path.starts_with("/usr/libexec/") && !path.starts_with("/System/Library/")) ||
        path.find(".app/") != path.npos || path.find(".appex/") != path.npos) return false;
    return idleExitUnprotected(path);
}

inline bool idleExitExtension(std::string_view path, uint16_t relaunch) {
    return (relaunch == 0 || relaunch == 0x10) && path.find(".appex/") != path.npos &&
        path.find("com.apple.WebKit.WebContent") == path.npos &&
        path.find("com.apple.WebKit.Networking") == path.npos &&
        path.find("com.apple.WebKit.GPU") == path.npos && idleExitUnprotected(path);
}

inline bool onDemandExtension(std::string_view path) {
    const auto end = path.find(".appex/");
    if (end == path.npos) return false;
    const auto bundle = path.substr(0, end);
    const auto name = bundle.substr(bundle.rfind('/') + 1);
    if (name == "Wallpaper" || name == "WallpaperImageExtension" || name == "WallpaperAerialsExtension" ||
        name == "PhotosPosterProvider") return false;
    return name.find("Widget") != name.npos || name.find("Poster") != name.npos ||
           name.find("Wallpaper") != name.npos || name.find("Complication") != name.npos;
}

// One slot per direct child. The worker publishes the clean interval. PID 1
// may request an exit, but only the worker can accept it at a scheduler wait.
// A new dirty transition or exec invalidates all outstanding requests.
struct IdleExitSlot {
    uint64_t image, started, clean, request, granted, accepted;
    uint64_t heldSince, idleSince, lastDemand;
    // PID in the high half prevents a late RunningBoard operation from
    // affecting a new process that reused this slot after wait4.
    uint64_t controller;
    static constexpr uint32_t assertion = 0xff, elevated = 256, managed = 512, exiting = 1024;
    static constexpr uint32_t extension = 1u << 15, onDemand = 1u << 16, held = 1u << 17,
                              idleBand = 1u << 18, roleShift = 19, roleMask = 7u << roleShift,
                              generation = 1u << 22;
    // Share just the visible dirty bits for priority queries. Publishing
    // them must never start an idle-exit interval or make a worker eligible.
    static constexpr uint32_t activityShift = 12;
    void publishActivity(uint32_t pid, uint32_t flags) {
        update(pid, proc_dirty::visible << activityShift, (flags & proc_dirty::visible) << activityShift, 0);
    }
    static uint64_t load(uint64_t& field) { return std::atomic_ref(field).load(); }
    static void store(uint64_t& field, uint64_t value) { std::atomic_ref(field).store(value); }
    void bind(uint32_t pid, uint32_t initialRole = 0) {
        reset();
        store(heldSince, 0);
        store(idleSince, 0);
        store(controller, (uint64_t(pid) << 32) | (initialRole << roleShift));
    }
    static uint32_t role(uint64_t state) { return (state & roleMask) >> roleShift; }
    static bool roleAllowsExit(uint64_t state) {
        // PRIO_DARWIN_ROLE values, not task_role: non-UI, background,
        // throttle and DARWINBG. Protect UI, default and user-initiated
        // extensions, including those that have not reported a role yet.
        const auto current = role(state);
        return state & extension ? current >= 3 && current <= 6 : current == 0;
    }
    bool isExtension() { return load(controller) & extension; }
    // Resume and demotion compete with the worker's final exit CAS. Bump
    // the generation so a resume/suspend pair cannot revive an old grant.
    static uint64_t changed(uint64_t old, uint32_t mask, uint32_t value) {
        return (old & 0xffffffff00000000ull) | uint32_t(((uint32_t(old) & ~mask) | value) + generation);
    }
    bool timedState(uint32_t pid, uint32_t bit, uint64_t& since, bool on, uint64_t now) {
        auto state = std::atomic_ref(controller);
        auto prev = state.load();
        while (prev >> 32 == pid && !(prev & exiting)) {
            if (bool(prev & bit) == on) return true;
            if (on) store(since, now);
            if (state.compare_exchange_strong(prev, changed(prev, bit, on ? bit : 0))) {
                if (prev & extension) store(request, 0);
                return true;
            }
        }
        return false;
    }
    bool setHeld(uint32_t pid, bool on, uint64_t now) {
        return timedState(pid, held, heldSince, on, now);
    }
    bool setIdleBand(uint32_t pid, bool on, uint64_t now) {
        return timedState(pid, idleBand, idleSince, on, now);
    }
    bool protectedNow(uint32_t pid) {
        const auto value = load(controller);
        return (value >> 32) != pid || (value & (assertion | elevated | exiting)) || !roleAllowsExit(value);
    }
    // iDroid measures from the later of clean_at and idle_since. Restart an
    // existing interval before dropping protection, never create a new one
    // on behalf of a daemon that has not reported clean.
    void restartGrace(uint32_t pid, uint64_t now) {
        auto age = std::atomic_ref(isExtension() ? idleSince : clean);
        auto since = age.load();
        while (since && since < now && load(controller) >> 32 == pid) {
            if (age.compare_exchange_weak(since, now)) break;
        }
    }
    bool update(uint32_t pid, uint32_t mask, uint32_t value, uint64_t now) {
        auto state = std::atomic_ref(controller);
        auto prev = state.load();
        while (prev >> 32 == pid && !(prev & exiting)) {
            if (mask == assertion && !(prev & managed)) return false;
            if (!value && (prev & mask & (assertion | elevated))) restartGrace(pid, now);
            if (mask == roleMask && !roleAllowsExit(prev) && roleAllowsExit(changed(prev, mask, value)))
                restartGrace(pid, now);
            auto clear = mask;
            if (mask == managed && !value) clear |= idleBand;
            if (state.compare_exchange_strong(prev, changed(prev, clear, value))) {
                if (mask == roleMask && (prev & roleMask) != value) store(request, 0);
                return true;
            }
        }
        return false;
    }
    void reset() {
        std::atomic_ref(controller).fetch_and(~uint64_t(extension | onDemand));
        store(clean, 0);
        store(lastDemand, 0);
        store(request, 0);
        store(granted, 0);
        store(accepted, 0);
        store(image, 0);
        store(started, 0);
    }
    void begin(std::string_view path, uint64_t now, bool appex = false) {
        reset();
        // Used only to suppress rapid respawns. A collision conservatively
        // protects another process. Never use this key for identity or rights.
        uint64_t hash = 14695981039346656037ull;
        for (unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
        if (appex) std::atomic_ref(controller).fetch_or(extension | (onDemandExtension(path) ? onDemand : 0u));
        store(started, now);
        store(image, hash);
    }
    static bool cleanDaemon(uint32_t flags) {
        using namespace proc_dirty;
        return (flags & visible) == (tracked | allowsIdleExit);
    }
    // Clean describes the guest's outstanding transactions. A service may
    // still be receiving new requests without ever changing its dirty bit.
    void noteDemand(uint64_t now) {
        store(lastDemand, now);
        store(request, 0);
    }
    bool recentDemand(uint64_t now, uint64_t interval) {
        const auto last = load(lastDemand);
        return last && (last > now || now - last < interval);
    }
    void transition(uint32_t flags, uint64_t now) {
        store(request, 0);
        const bool cleanExtension = isExtension() && (flags & proc_dirty::tracked) && !(flags & proc_dirty::dirty);
        store(clean, cleanDaemon(flags) || cleanExtension ? now : 0);
    }
    uint64_t idleStart(uint64_t state, uint32_t flags) {
        if (!(state & extension)) return cleanDaemon(flags) ? load(clean) : 0;
        constexpr auto required = managed | held | idleBand;
        if ((state & required) != required || state & (assertion | elevated | exiting) || !roleAllowsExit(state))
            return 0;
        const auto suspendedAt = load(heldSince), demotedAt = load(idleSince);
        if (!suspendedAt || !demotedAt || flags & proc_dirty::dirty) return 0;
        auto since = std::max({suspendedAt, demotedAt, load(started)});
        if (flags & proc_dirty::tracked) {
            const auto cleanedAt = load(clean);
            if (!cleanedAt) return 0;
            since = std::max(since, cleanedAt);
        }
        return since;
    }
    uint64_t candidate(uint64_t now, IdleExitPolicy policy, uint32_t flags) {
        const auto state = load(controller);
        const auto since = idleStart(state, flags);
        if (!policy.budget || !since || since > now ||
            load(accepted) || !load(image)) return 0;
        const bool deferred = flags & ((proc_dirty::defer | proc_dirty::deferAlways) << proc_dirty::policyShift);
        const bool appex = state & extension;
        const auto minimum = appex ? std::max<uint64_t>(10000, policy.minimumMs) : policy.minimumMs;
        if (now - since < minimum * (deferred && (appex || !policy.pressure) ? 2 : 1)) return 0;
        const auto grant = load(granted);
        if (grant && now - grant < 5000) return 0;
        return since;
    }
    bool grant(uint64_t since, uint64_t now, uint32_t flags = 0) {
        const auto state = load(controller);
        const auto current = state & extension ? idleStart(state, flags) : load(clean);
        if (!since || current != since || load(accepted)) return false;
        store(granted, now);
        store(request, since);
        return true;
    }
    bool accept(uint64_t now, uint32_t pid, uint32_t flags, bool busy, bool suspended = false) {
        auto expected = load(controller);
        auto since = std::atomic_ref(request).exchange(0);
        if (!since || busy || bool(expected & extension) != suspended || bool(expected & held) != suspended ||
            since != idleStart(expected, flags) ||
            now - load(granted) >= 2000 || load(accepted)) return false;
        if (expected >> 32 != pid || !roleAllowsExit(expected) || (expected & (assertion | elevated | exiting)) ||
            !std::atomic_ref(controller).compare_exchange_strong(expected, expected | exiting)) return false;
        store(accepted, now);
        return true;
    }
};

class IdleExitHistory {
    struct Entry { uint64_t image, exited; bool pinned; };
    std::array<Entry, 224> entries{};
public:
    bool eligible(uint64_t image, uint64_t started) {
        for (auto& item : entries) {
            if (item.image != image) continue;
            if (item.pinned) return false;
            if (started > item.exited && started - item.exited < 300000) item.pinned = true;
            return !item.pinned;
        }
        return true;
    }
    void record(uint64_t image, uint64_t now) {
        Entry* oldest = nullptr;
        for (auto& item : entries) {
            if (item.image == image) {
                item.exited = now;
                return;
            }
            if (!item.pinned && (!oldest || item.exited < oldest->exited)) oldest = &item;
        }
        if (oldest) *oldest = {image, now, false};
    }
};
}

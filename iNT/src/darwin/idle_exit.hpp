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
};

inline bool idleExitDaemon(std::string_view path, uint16_t relaunch) {
    if (relaunch != 0 && relaunch != 0x10) return false;
    if ((!path.starts_with("/usr/libexec/") && !path.starts_with("/System/Library/")) ||
        path.find(".app/") != path.npos || path.find(".appex/") != path.npos) return false;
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

// One slot per direct child. The worker publishes the clean interval. PID 1
// may request an exit, but only the worker can accept it at a scheduler wait.
// A new dirty transition or exec invalidates all outstanding requests.
struct IdleExitSlot {
    uint64_t image, started, clean, request, granted, accepted;
    // PID in the high half prevents a late RunningBoard operation from
    // affecting a new process that reused this slot after wait4.
    uint64_t controller;
    static constexpr uint32_t assertion = 0xff, elevated = 256, managed = 512, exiting = 1024;
    // Share just the visible dirty bits for priority queries. Publishing
    // them must never start an idle-exit interval or make a worker eligible.
    static constexpr uint32_t activityShift = 12;
    void publishActivity(uint32_t pid, uint32_t flags) {
        update(pid, proc_dirty::visible << activityShift, (flags & proc_dirty::visible) << activityShift, 0);
    }
    static uint64_t load(uint64_t& field) { return std::atomic_ref(field).load(); }
    static void store(uint64_t& field, uint64_t value) { std::atomic_ref(field).store(value); }
    void bind(uint32_t pid) {
        reset();
        store(controller, uint64_t(pid) << 32);
    }
    bool protectedNow(uint32_t pid) {
        const auto value = load(controller);
        return (value >> 32) != pid || (value & (assertion | elevated | exiting));
    }
    // iDroid measures from the later of clean_at and idle_since. Restart an
    // existing interval before dropping protection, never create a new one
    // on behalf of a daemon that has not reported clean.
    void restartGrace(uint32_t pid, uint64_t now) {
        auto age = std::atomic_ref(clean);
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
            if (state.compare_exchange_strong(prev, (prev & ~uint64_t(mask)) | value)) return true;
        }
        return false;
    }
    void reset() {
        store(clean, 0);
        store(request, 0);
        store(granted, 0);
        store(accepted, 0);
        store(image, 0);
        store(started, 0);
    }
    void begin(std::string_view path, uint64_t now) {
        reset();
        // Used only to suppress rapid respawns. A collision conservatively
        // protects another process. Never use this key for identity or rights.
        uint64_t hash = 14695981039346656037ull;
        for (unsigned char c : path) hash = (hash ^ c) * 1099511628211ull;
        store(started, now);
        store(image, hash);
    }
    static bool cleanDaemon(uint32_t flags) {
        using namespace proc_dirty;
        return (flags & visible) == (tracked | allowsIdleExit);
    }
    void transition(uint32_t flags, uint64_t now) {
        store(request, 0);
        store(clean, cleanDaemon(flags) ? now : 0);
    }
    uint64_t candidate(uint64_t now, IdleExitPolicy policy, uint32_t flags) {
        const auto since = load(clean);
        if (!policy.budget || !cleanDaemon(flags) || !since || since > now ||
            load(accepted) || !load(image)) return 0;
        const bool deferred = flags & ((proc_dirty::defer | proc_dirty::deferAlways) << proc_dirty::policyShift);
        if (now - since < policy.minimumMs * (deferred && !policy.pressure ? 2 : 1)) return 0;
        const auto grant = load(granted);
        if (grant && now - grant < 5000) return 0;
        return since;
    }
    bool grant(uint64_t since, uint64_t now) {
        if (!since || load(clean) != since || load(accepted)) return false;
        store(granted, now);
        store(request, since);
        return true;
    }
    bool accept(uint64_t now, uint32_t pid, uint32_t flags, bool busy) {
        auto since = std::atomic_ref(request).exchange(0);
        if (!since || busy || since != load(clean) || !cleanDaemon(flags) ||
            now - load(granted) >= 2000 || load(accepted)) return false;
        auto expected = load(controller);
        if (expected >> 32 != pid || (expected & (assertion | elevated | exiting)) ||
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

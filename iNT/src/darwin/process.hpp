#pragma once
#include "../runtime/memory.hpp"
#include "../runtime/deadline.hpp"
#include "../runtime/entropy.hpp"
#include "../loader/cache.hpp"
#include "../loader/poster_snapshots.hpp"
#include "../ipc/ports.hpp"
#include "workqueue.hpp"
#include "ulock.hpp"
#include "sysctl.hpp"
#include "../vfs/files.hpp"
#include "../network/network.hpp"
#include "../security/codesign.hpp"
#include "../security/lwcr.hpp"
#include "system_process.hpp"
#include "launchd_registration.hpp"
#include "proc_info.hpp"
#include "../security/detached_signing.hpp"
#include "spawn_abi.hpp"
#include "kernel/commpage.h"
#include <bcrypt.h>
#include <array>
#include <cstdio>
#include <charconv>
#include <map>
#include <set>
#include <string>
#include <thread>

namespace iuwp {
// launchd can redirect fd 2 to /dev/null. Only retain a bounded fatal
// diagnostic in a worker trace, never arbitrary writes or extra lines.
inline std::string_view swiftFatalLine(std::string_view text) {
    if (text.size() > 1024 || !text.ends_with('\n')) return {};
    text.remove_suffix(1);
    if (!text.starts_with("Fatal error: ")) {
        auto marker = text.find(": Fatal error: ");
        if (marker == text.npos || text.find(".swift:") >= marker) return {};
    }
    for (unsigned char c : text) if (c < 32 || c >= 127) return {};
    return text;
}

inline std::string_view objcFatalLine(std::string_view text) {
    constexpr std::string_view marker = "*** Terminating app due to uncaught exception '";
    auto pos = text.find(marker);
    if (pos == text.npos || pos > 160) return {};
    auto line = text.substr(pos, 1024);
    line = line.substr(0, line.find('\n'));
    if (line.size() == 1024 || line.find("', reason: '") == line.npos) return {};
    for (unsigned char c : line) if (c < 32 || c >= 127) return {};
    return line;
}

// XNU kern_exec.c hashes a per-boot salt, the NUL-terminated session UUID
// and the executable's 20-byte CodeDirectory hash. Workers inherit the
// same session as PID 1, even when running in different host processes.
inline std::string executableBootHash(Bytes file, const system_process::Table* boot) {
    auto signature = codesign::signature(file);
    if (!signature) return {};
    auto cd = codesign::directory(file.subspan(signature->dataoff, signature->datasize));
    if (cd.empty()) return {};
    const auto& session = boot ? boot->session() : []() -> const system_process::BootSession& {
        static const auto standalone = system_process::BootSession::create();
        return standalone;
    }();
    std::array<uint8_t, 4 + 37 + 20> input{};
    auto next = std::ranges::copy(session.salt, input.begin()).out;
    std::ranges::copy(session.uuid, next);
    uint8_t digest[32];
    auto sha256 = [&](Bytes bytes) {
        if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(bytes.data()),
                       ULONG(bytes.size()), digest, sizeof digest) < 0)
            throw std::runtime_error("cannot hash guest image");
    };
    sha256(cd);
    std::copy_n(digest, 20, input.end() - 20);
    sha256(input);
    std::string result = "executable_boothash=";
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 20; ++i) {
        result += hex[digest[i] >> 4];
        result += hex[digest[i] & 15];
    }
    return result;
}

class Process {
    friend class Workqueue;
    friend class Ulocks;
    friend class Ports;
    friend class Sysctls;
    friend class Network;
    friend class Necp;
    friend class LegacyQueue;
    Sysctls sysctls;
    Ports ports;
    // Per scheduler, never change the host's system-wide timer resolution.
    system_process::Handle wakeTimer{CreateWaitableTimerExW(nullptr, nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE)};
    uint32_t sessionId = 0, groupId = 0;
    Mounts::Login login{};
    Files files;
    bool tccProfileAvailable = false;
    system_process::TccHandles tccHandles;
    std::optional<file_extensions::Key> localExtensionKey;
    system_process::BootWorkers::ContainerUpdate* containerUpdate = nullptr;
    uint32_t containerRevision = 0;
    std::map<uint64_t, system_process::PosterDirectory> posterHandles;
    std::set<uint64_t> keyboardHandles;
    std::map<std::string, std::pair<uint32_t, uint32_t>> tccImageQueries;
    mutations::RenameTiming lastRename{};
    bool measureRename = false;
    std::optional<system_process::ManifestSamples> manifestSamples;
    VnodeMonitor vnodes;
    Network network;
    enum class Charge : uint8_t { untouched, privatePage, reusable };
    struct Page {
        unsigned prot, maximum;
        bool releasable, media = false;
        std::shared_ptr<Files::Media> source{};
        std::shared_ptr<PurgeState> purgeState{};
        std::shared_ptr<void> view{};
        bool fileBacked = false;
        bool permanent = false;
        Charge charge = Charge::untouched;
        bool sharedAnonymous = false;
        bool reservedOnly = false;
        bool resident() const { return !source && !reservedOnly; }
        // Keep allocation boundaries through partial unmaps and protection
        // changes. Untouched dyld mappings get their bounds from the cache.
        uint32_t regionPages = 0;
        uint64_t regionBase = 0;
        void setRegion(uint64_t base, uint64_t size) {
            regionBase = base;
            regionPages = uint32_t(size / kPage);
        }
    };
    Memory& memory;
    Workqueue work;
    Ulocks locks;
    size_t current = 0;
    std::shared_ptr<system_process::Table> children;
    std::unique_ptr<system_process::ServicePolicy> servicePolicy;
    struct Coalition {
        uint32_t flags;
        bool terminated = false;
        int64_t logicalWriteLimit = -1;
        std::array<char, 32> name{}; // THREAD_GROUP_MAXNAME
    };
    std::map<uint64_t, Coalition> coalitions;
    struct OpenSemaphore {
        std::shared_ptr<BootMemory> pool;
        BootMemory::Semaphore* semaphore;
        OpenSemaphore(std::shared_ptr<BootMemory> owner, BootMemory::Semaphore* sem)
            : pool(std::move(owner)), semaphore(sem) {}
        OpenSemaphore(const OpenSemaphore&) = delete;
        ~OpenSemaphore() { BootSemaphores::close(*semaphore); }
    };
    std::map<uint64_t, OpenSemaphore> openSemaphores;
    uint64_t nextSemaphore = 1;
    Mounts::Membership membership{};
    std::optional<Mounts::Credentials> credentials;
    uint32_t launchPersona = 0;
    system_process::IdentityUpdates* systemIdentity = nullptr;
    uint32_t portHardLimit = 0;
    uint32_t* dirtyStatus = nullptr;
    system_process::IdleExitSlot* jetsamSlot = nullptr;
    system_process::IdleExitSlot* idleExit = nullptr;
    uint64_t lastIdleRequests = 0;
    LONG* suspendCounter = nullptr;
    bool foregroundApplication = false;
    bool cpuHeadroom = false;
    system_process::IdleWorkingSet idleWorkingSet;
    uint64_t nextCoalition = 2; // COALITION_ID_KERNEL is reserved.
    std::filesystem::path processRoot;
    const Mounts* application = nullptr;
    std::shared_ptr<const codesign::BootTrust> processTrust;
    std::optional<Mounts::Signing> processSigning;
    std::vector<uint8_t> applicationDeclarations;
    bool allowLowSpaceWrites = false;
    uint64_t childInstructions = 0;
    uint32_t childTimeout = 0;
      bool supervised = false;
    bool childInteractive = false;
    std::vector<std::string> systemEnvironment;
    std::function<Result(Mounts::Exec)> replaceImage;
    std::filesystem::path systemData;
    struct ThreadState {
        uint64_t tsd = 0, qos = 0, stack = 0;
        uint32_t port = 0;
        uint32_t suspendCount = 0;
        uint64_t workInterval = 0, identifier = 0;
        std::array<char, 64> name{}; // XNU MAXTHREADNAMESIZE, including the terminator
        uint32_t signalMask = 0;
        bool bsdSemaphore = false, signalWait = false;
        // Advisory Mach policy belongs to this guest thread, not to the
        // Windows thread which runs all guest contexts in turn.
        bool timeshare = true;
        int32_t importance = 0;
    };
    // Only blocked wait4 callers need an argument bank. Keep the former
    // ascending slot order when multiple threads can reap the same child.
    std::map<size_t, Args> childWaits;
    // Workqueue slots retain their stack and TLS between upcalls. Ordinary
    // pthreads use a separate range and bring their own libpthread stack.
    static constexpr size_t firstPthread = 33;
    // Engine, audio and SDK pools can occupy 32 pthreads before a managed
    // runtime starts its timer and task workers. Keep the workqueue range
    // fixed and bound ordinary pthreads separately from spawn policy limits.
    static constexpr size_t pthreadCapacity = 128;
    std::array<ThreadState, firstPthread + pthreadCapacity> threads{};
    uint64_t nextThreadId = firstPthread + 1;
    size_t pendingPthread = 0;
    Args pthreadArguments{};
    bool retired = false;
    uint64_t nextInterval = 0x10000;
    uint64_t nextInstance = 1;
    std::set<uint64_t> liveInstances;

    // XNU sys_work_interval.c and work_interval.h. Like ioswine workinterval.c,
    // treat frame timing as advisory. Keep the owner and lifetime in the guest
    // without changing the scheduling policy of the Windows thread.
    Result workInterval(const Args& a) {
        using namespace idroid::darwin;
        constexpr uint32_t destroy = 2, notify = 3, create2 = 4;
        constexpr uint32_t start = 6, update = 7, finish = 8;
        constexpr uint32_t caClient = 0x30000000;
        auto& owned = threads[current].workInterval;
        switch (uint32_t(a[0])) {
        case create2: {
            struct Params { uint64_t id; uint32_t port, flags; } params{};
            static_assert(sizeof(params) == 16);
            if (a[1] || !a[2] || a[3] < sizeof(params)) return {EINVAL_, true};
            if (!copyIn(a[2], &params, sizeof(params))) return {EFAULT_, true};
            // UIKit's CA_CLIENT interval is task-unique and joined by its
            // creator. A joinable interval would need a transferable port.
            if (params.flags != caClient) return {ENOTSUP_, true};
            for (const auto& t : threads)
                if (t.workInterval) return {EALREADY_, true};
            if (!accessible(a[2], sizeof(params), 2)) return {EFAULT_, true};
            params.id = nextInterval++;
            params.port = 0;
            memory.write(a[2], &params, sizeof(params));
            owned = params.id;
            return {0};
        }
        case notify: {
            struct Notification {
                uint64_t start, finish, deadline, nextStart;
                uint32_t flags, createFlags;
            } note{};
            static_assert(sizeof(note) == 40);
            if (!a[1] || !a[2] || a[3] < sizeof(note)) return {EINVAL_, true};
            if (!copyIn(a[2], &note, sizeof(note))) return {EFAULT_, true};
            if (owned != a[1]) return {EINVAL_, true};
            return {0};
        }
        case start: case update: case finish: {
            // iOS 27.3 libsystem_kernel work_interval_instance_* uses a
            // 96-byte block. Only write the new instance ID, retaining the
            // caller's timing, complexity and private telemetry fields.
            struct Instance { uint64_t interval, id, payload[10]; } instance{};
            static_assert(sizeof(instance) == 96);
            if (!a[1] || owned != a[1] || !a[2] || a[3] < sizeof(instance)) return {EINVAL_, true};
            if (!copyIn(a[2], &instance, sizeof(instance))) return {EFAULT_, true};
            if (instance.interval != owned) return {EINVAL_, true};
            if (uint32_t(a[0]) == start) {
                if (instance.id) return {EINVAL_, true};
                if (!accessible(a[2], sizeof(instance), 2)) return {EFAULT_, true};
                if (liveInstances.size() >= 16384) return {ENOMEM_, true};
                instance.id = nextInstance++;
                memory.write(a[2] + sizeof(uint64_t), &instance.id, sizeof(instance.id));
                liveInstances.insert(instance.id);
            } else {
                auto it = liveInstances.find(instance.id);
                if (it == liveInstances.end()) return {EINVAL_, true};
                if (uint32_t(a[0]) == finish) liveInstances.erase(it);
            }
            return {0};
        }
        case destroy:
            if (!a[1] || a[2] || owned != a[1]) return {EINVAL_, true};
            liveInstances.clear();
            owned = 0;
            return {0};
        default: return {ENOTSUP_, true};
        }
    }
    ProcUniqueInfo uniqueInfo;
    std::string executablePath;
    struct ThreadRegistration {
        uint64_t threadStart = 0, workqueueStart = 0, size = 0;
        uint32_t tsdOffset = 0, portOffset = 0;
    } thread;

    // iDroid kernel/threads.cpp bsdthread_create. libpthread supplies the
    // stack, pthread_t and entry trampoline in the custom-start ABI.
    Result createPthread(const Args& a) {
        using namespace idroid::darwin;
        constexpr uint32_t custom = 0x01000000, suspended = 0x20000000, tsdSet = 0x10000000;
        if (!memory.supportsPthreads()) return {ENOSYS_, true};
        auto flags = uint32_t(a[4]);
        if (!thread.size || !(flags & custom) || !a[0] || a[2] < 16 || (a[2] & 15))
            return {EINVAL_, true};
        if (flags & suspended) return {ENOTSUP_, true};
        if (!accessible(a[2] - 16, 16, 3) ||
            !accessible(a[3], uint64_t(thread.tsdOffset) + thread.portOffset + 8, 3)) return {EFAULT_, true};
        if (atThreadLimit()) return {EAGAIN_, true};
        size_t index = firstPthread;
        while (index < threads.size() && threads[index].tsd) ++index;
        if (index == threads.size()) return {EAGAIN_, true};
        uint64_t port = ports.createThreadPort();
        if (!port) return {EAGAIN_, true};
        auto& state = threads[index];
        state.identifier = nextThreadId++;
        state.signalMask = threads[current].signalMask;
        state.port = uint32_t(port);
        state.tsd = a[3] + thread.tsdOffset;
        state.qos = flags & 0x00ffffff;
        memory.write(state.tsd + thread.portOffset, &port, sizeof port);
        pthreadArguments = {a[3], port, a[0], a[1], a[2], flags | tsdSet};
        pendingPthread = index;
        return {a[3]};
    }

    Result terminatePthread(const Args& a) {
        using namespace idroid::darwin;
        // dispatch_main can retire the initial pthread while workers continue.
        // Workqueue threads return through workq_kernreturn instead.
        if (!memory.supportsPthreads() || (current && current < firstPthread)) return {ENOSYS_, true};
        if (a[2] && !ports.isSelfThread(uint32_t(a[2]))) return {EINVAL_, true};
        if (a[0] && a[1]) machChange({idroid::ipc::kTaskName, a[0], a[1]}, true);
        if (a[3]) ports.trap(*this, idroid::gen::M_semaphore_signal_trap, {a[3]});
        ports.retireExceptions(current);
        ports.retireThreadPort();
        childWaits.erase(current);
        threads[current] = {};
        retired = true;
        return {0};
    }

    Result registerThread(const Args& a) {
        using namespace idroid::darwin;
        // Darwin _pthread_registration_data is packed. The stack hint
        // immediately follows three 32-bit offsets.
        std::array<uint8_t, 56> data{};
        if (thread.size || !a[0] || !a[1] || a[2] < 8 || a[2] > maxMapped || a[4] < data.size())
            return {EINVAL_, true};
        if (!copyIn(a[3], data.data(), data.size())) return {EFAULT_, true};
        if (field<uint64_t>(data.data()) != a[4]) return {EINVAL_, true};
        auto tsdOffset = field<uint32_t>(data.data() + 24);
        auto portOffset = field<uint32_t>(data.data() + 32);
        if (uint64_t(tsdOffset) + portOffset + 8 > a[2]) return {EINVAL_, true};
        // XNU task_compute_main_thread_qos starts APP_DEFAULT at
        // THREAD_QOS_USER_INTERACTIVE. Encode it as a libpthread priority.
        uint64_t mainPriority = (1u << (foregroundApplication ? 13 : 11)) | 0xff;
        uint64_t hint = stackBottom;
        std::memcpy(data.data() + 16, &mainPriority, 8);
        std::memcpy(data.data() + 36, &hint, 8);
        constexpr uint32_t firstFit = 0;
        std::memcpy(data.data() + 44, &firstFit, 4);
        if (!copyOut(a[3], data.data(), data.size())) return {EFAULT_, true};
        // ARM64e libpthread registers signed C entry points. The kernel
        // starts the CPU directly at these PCs, without a guest BLRAA.
        auto entry = [&](uint64_t pc) {
            return cache && cache->auth ? cache->auth->authenticate(pc, 0, 0) : pc;
        };
        thread = {entry(a[0]), entry(a[1]), a[2], tsdOffset, portOffset};
        threads[current].qos = mainPriority;
        // Fine priorities, thread control, set-self, maintenance and default QoS.
        constexpr unsigned dispatchFunction = 1, directKevent = 0x40, workloop = 0x80;
        return {0x4000001eu | (memory.hasThreadPointer() ? dispatchFunction | directKevent | workloop : 0u)};
    }
    std::shared_ptr<SharedCache> cache;
    PosterSnapshots snapshots;
    uint64_t stackBottom = 0;
    std::map<uint64_t, Page> pages;
    // TLB refills and syscall copies revisit map nodes. Inserts keep their addresses
    // stable. Invalidate before erasing and never cache permission bits.
    using PageNode = decltype(pages)::value_type;
    std::array<PageNode*, 4096> recentPages{};
    // Retain displaced nodes for alternating TLB refills. Keep ordinary
    // syscall copies on the original single-lookup path.
    // The secondary index uses the original page number, not the primary hash.
    std::array<PageNode*, 64> displacedPages{};
    PageNode*& displacedPage(uint64_t base) {
        return displacedPages[(base / kPage) % displacedPages.size()];
    }
    PageNode*& recentPage(uint64_t base) {
        // Fold the next page-index digits into the slot so that pages
        // colliding in the direct-mapped CPU TLB need not evict each other here.
        const auto page = base / kPage;
        return recentPages[(page ^ (page / recentPages.size())) % recentPages.size()];
    }
    PageNode* cachedPage(uint64_t base) {
        auto* node = recentPage(base);
        if (node && node->first == base) [[likely]] return node;
        node = displacedPage(base);
        return node && node->first == base ? node : nullptr;
    }
    void rememberPage(PageNode* node) {
        auto& slot = recentPage(node->first);
        if (slot == node) return;
        if (slot) displacedPage(slot->first) = slot;
        slot = node;
    }
    // Framework pages faulted in from dyld have their own bounded backing
    // store. Loading a framework must not consume the application's heap
    // allowance. Cache mappings are non-releasable for this process.
    static constexpr size_t dyldCachePages = (512ull << 20) / kPage;
    size_t cachePages = 0, cachePageLimit = maxMapped / kPage;
    // Charge every page in a resilient file mapping, including cold pages.
    // Replacing a resource with writable memory must still fit the heap.
    size_t mediaPages = 0, mediaPageLimit = maxMapped / kPage;
    size_t loadedMediaPages = 0;
    size_t chargedPages = 0;
    struct FootprintLimit { uint64_t bytes; bool fatal; };
    bool advisoryJetsam = false;
    bool reportedSoftLimit = false;
    FootprintLimit privateLimit() const {
        bool active = true;
        if (membership.inactiveMemoryLimitMB || membership.activeLimitFatal != membership.inactiveLimitFatal) {
            // Select the same state reported by memorystatus_control. Keep
            // existing charges across transitions and check each new charge.
            const auto activity = dirtyStatus ? std::atomic_ref(*dirtyStatus).load() : 0u;
            const auto priority = membership.jetsamPriority < 0 ?
                MemoryStatusPriority::defaultPriority : membership.jetsamPriority;
            active = MemoryStatusPriority::active(priority, activity);
        }
        auto limit = !active && membership.inactiveMemoryLimitMB ?
            membership.inactiveMemoryLimitMB : membership.memoryLimitMB;
        // In an iDroid session the spawn limits are guest metadata. A clean
        // transition can lower the threshold while the existing footprint
        // remains charged. Only the session's pressure policy may reclaim it.
        return {uint64_t(limit) << 20,
                !advisoryJetsam && (active ? membership.activeLimitFatal : membership.inactiveLimitFatal)};
    }
    void chargePrivate(uint64_t address, Page& page) {
        if (!membership.memoryLimitMB || page.charge == Charge::privatePage || page.media || page.view ||
            (cache && cache->overlaps(address, kPage))) return;
        const auto limit = privateLimit();
        if (chargedPages >= limit.bytes / kPage) {
            if (limit.fatal) throw std::runtime_error("guest exceeded private memory footprint limit");
            if (ports.trace && !reportedSoftLimit)
                std::fprintf(stderr, " jetsam-soft-limit-mb=%llu pid=%u\n",
                             (unsigned long long)(limit.bytes >> 20), ports.selfPid);
            reportedSoftLimit = true;
        }
        page.charge = Charge::privatePage;
        ++chargedPages;
    }
    uint64_t mediaAvailable(size_t replaced = 0) const {
        return (mediaPageLimit - (mediaPages - replaced)) * kPage;
    }
    uint64_t privateAvailable(size_t replaced = 0) const {
        uint64_t budget = ports.kernel.memorySize;
        // With CPU page tracking, charge private writes separately from
        // virtual reservations. Keep the host mapping cap in both modes.
        if (membership.memoryLimitMB && !memory.canPageIn()) {
            const auto limit = privateLimit();
            if (limit.fatal) budget = std::min(budget, limit.bytes);
        }
        auto used = (pages.size() - cachePages - mediaPages - replaced) * kPage;
        return used >= budget ? 0 : budget - used;
    }
    // dyld changes permissions for entire cache segments during dlopen.
    // Keep overrides private to this process, outside the resident page set.
    std::map<uint64_t, Page> pendingCache;

    bool cachePage(uint64_t base, Page& page) const {
        if (!cache) return false;
        if (auto it = pendingCache.find(base); it != pendingCache.end()) {
            page = it->second;
            return true;
        }
        page.releasable = false;
        return cache->permissions(base, page.prot, page.maximum);
    }

    // Non-cache reservations, including cold media and PROT_NONE. Keep
    // adjacent spans together regardless of permissions. The entire dyld
    // region is excluded separately, so paging it in needs no index update.
    std::map<uint64_t, uint64_t> occupied;
    void occupy(uint64_t base, uint64_t end) {
        if (base == end) return;
        auto next = occupied.lower_bound(base);
        if (next != occupied.end() && next->first == end) {
            end = next->second;
            next = occupied.erase(next);
        }
        if (next != occupied.begin() && std::prev(next)->second == base)
            std::prev(next)->second = end;
        else occupied.emplace_hint(next, base, end);
    }
    // Large private anonymous mappings occupy virtual space immediately.
    // Only untouched RW pages are kept here. Resident pages use the normal
    // permission, accounting and remap paths.
    using Spans = std::map<uint64_t, uint64_t>;
    Spans coldAnonymous;
    static bool covers(const Spans& spans, uint64_t start, uint64_t end) {
        auto it = spans.upper_bound(start);
        return it != spans.begin() && std::prev(it)->second >= end;
    }
    bool coldOverlap(uint64_t start, uint64_t end) const {
        auto it = coldAnonymous.lower_bound(start);
        return (it != coldAnonymous.end() && it->first < end) ||
               (it != coldAnonymous.begin() && std::prev(it)->second > start);
    }
    static void removeSpan(Spans& spans, uint64_t base, uint64_t end) {
        auto it = spans.lower_bound(base);
        if (it != spans.begin()) {
            auto prev = std::prev(it);
            if (prev->second > base) {
                auto tail = std::exchange(prev->second, base);
                if (tail > end) {
                    spans.emplace_hint(it, end, tail);
                    return;
                }
            }
        }
        while (it != spans.end() && it->first < end) {
            auto tail = it->second;
            it = spans.erase(it);
            if (tail > end) spans.emplace_hint(it, end, tail);
        }
    }

    // Keep the regular per-page reservation and quota for small arenas.
    // Group neighbouring pages to bound backend region fragmentation.
    static constexpr uint64_t anonymousBatch = 4 * kPage;
    bool deferAnonymous(uint64_t size) const {
        return size >= 4 * anonymousBatch && memory.canFaultAnonymous();
    }
    void materializeAnonymous(uint64_t base, Page& page) {
        if (!page.reservedOnly || !page.prot) return;
        const auto low = base - base % anonymousBatch;
        auto same = [&](const Page& other) {
            return other.reservedOnly && other.prot == page.prot && other.regionBase == page.regionBase;
        };
        auto begin = pages.find(base);
        auto end = std::next(begin);
        while (begin != pages.begin() && begin->first > low &&
               std::prev(begin)->first + kPage == begin->first && same(std::prev(begin)->second)) --begin;
        auto stop = base + kPage;
        while (stop < low + anonymousBatch && end != pages.end() && end->first == stop && same(end->second)) {
            stop += kPage;
            ++end;
        }
        memory.map(begin->first, stop - begin->first, page.prot, {});
        for (; begin != end; ++begin) begin->second.reservedOnly = false;
    }

    void reserveSparse(uint64_t base, uint64_t size) {
        coldAnonymous.emplace(base, base + size);
        occupy(base, base + size);
    }
    // Ordinary faults commit a single page. A protection change can cover
    // a whole cold run, stopping at the next resident page or reservation end.
    uint64_t faultAnonymous(uint64_t base, uint64_t limit = kPage) {
        auto next = coldAnonymous.upper_bound(base);
        if (next == coldAnonymous.begin()) return 0;
        const auto end = std::prev(next)->second;
        if (end <= base) return 0;
        const auto size = std::min(limit, end - base);
        if (privateAvailable() < size) return 0;
        memory.map(base, size, 3, {});
        auto hint = pages.lower_bound(base);
        for (auto p = base; p < base + size; p += kPage) {
            Page page{3, 3, true};
            page.setRegion(p, kPage);
            pages.emplace_hint(hint, p, std::move(page));
        }
        removeSpan(coldAnonymous, base, base + size);
        return size;
    }
    void reserve(uint64_t base, uint64_t size, unsigned prot, Bytes data, bool releasable,
                 unsigned maximum = 0, std::shared_ptr<Files::Media> media = {},
                 std::shared_ptr<void> view = {}, bool fileBacked = false, bool reservedOnly = false) {
        if (size > (media ? mediaAvailable() : privateAvailable()))
            throw std::runtime_error("process exceeds memory budget");
        auto next = pages.lower_bound(base);
        if (next != pages.end() && next->first < base + size)
            throw std::runtime_error("overlapping guest mapping");
        if (view) memory.mapShared(base, size, prot, view.get());
        else if (!media && !reservedOnly) memory.map(base, size, prot, data);
        for (auto p = base; p < base + size; p += kPage) {
            Page page{prot, maximum ? maximum : prot, releasable, bool(media), media};
            // Eager file snapshots have no view. Anonymous pages can have
            // a view after sharing, so track the mapping's origin separately.
            page.fileBacked = fileBacked;
            page.reservedOnly = reservedOnly;
            page.setRegion(base, size);
            // A subsequent remap can start in the middle of a file view.
            if (view) page.view = {view, static_cast<uint8_t*>(view.get()) + (p - base)};
            pages.emplace_hint(next, p, std::move(page));
        }
        occupy(base, base + size);
        if (media) mediaPages += size / kPage;
    }

    // Both CPU loads and syscall copyin must see the same bytes. Leave cold
    // pages unmapped so partial unmaps never copy a whole file in Unicorn.
    void loadMedia(uint64_t address, Page& page) {
        if (loadedMediaPages >= maxMapped / kPage)
            throw std::runtime_error("media exceeds resident memory budget (" +
                                     std::to_string(maxMapped >> 20) + " MiB)");
        std::array<uint8_t, kPage> data;
        auto count = page.source->readPage(address, data.data());
        memory.map(address, kPage, page.prot, Bytes(data.data(), count));
        page.source.reset();
        ++loadedMediaPages;
        if (ports.trace && (loadedMediaPages == 1 || loadedMediaPages % 64 == 0))
            std::fprintf(stderr, " media_resident=%zu media_reserved=%zu\n", loadedMediaPages, mediaPages);
    }

    // The VM can contain holes and unpopulated resource pages. Only pass
    // contiguous ranges with physical backing to the memory backend.
    template<class F>
    void residentRuns(uint64_t base, uint64_t end, F apply, bool splitByProtection = false) {
        auto it = pages.lower_bound(base), last = pages.lower_bound(end);
        while (it != last) {
            if (!it->second.resident()) {
                ++it;
                continue;
            }
            auto start = it->first, stop = start;
            auto prot = it->second.prot;
            do {
                stop += kPage;
                ++it;
            } while (it != last && it->first == stop && it->second.resident() &&
                     (!splitByProtection || it->second.prot == prot));
            apply(start, stop - start, prot);
        }
    }

    bool accessible(uint64_t addr, uint64_t length, unsigned prot, bool releasable = false,
                    bool allowPermanent = false) {
        if (!releasable && memory.onStack(addr, length)) return true;
        if (addr >= guest_hi() || length > guest_hi() - addr) return false;
        auto validate = [&](uint64_t p, Page& page) {
            if ((page.prot & prot) != prot ||
                (releasable && !page.releasable && !(allowPermanent && page.permanent))) return false;
            if (prot && !releasable && page.reservedOnly) materializeAnonymous(p, page);
            if ((prot & 1) && page.source) loadMedia(p, page);
            if ((prot & 2) && !releasable) chargePrivate(p, page);
            return true;
        };
        // Short ABI copies often reuse the guest stack page. Share only
        // the map node with TLB refills, never a prior access decision.
        const auto base = round_down(addr);
        const bool single = !releasable && length && length <= kPage - (addr - base);
        if (single) {
            auto* node = recentPage(base);
            if (node && node->first == base) return validate(base, node->second);
        }
        // A Mach copy often spans hundreds of contiguous pages. Walk the
        // ordered map once, still checking every protection and every hole.
        auto it = pages.lower_bound(base);
        for (auto p = base; p < addr + length; p += kPage, ++it) {
            if (it == pages.end() || it->first != p) {
                if (releasable || !pageIn(p, prot)) return false;
                it = pages.find(p);
            }
            if (it == pages.end() || !validate(p, it->second)) return false;
            if (single) recentPage(p) = &*it;
        }
        return true;
    }

    bool copyIn(uint64_t addr, void* data, size_t length) {
        if (!accessible(addr, length, 1)) return false;
        memory.read(addr, data, length);
        return true;
    }

    bool copyOut(uint64_t addr, const void* data, size_t length) {
        if (!accessible(addr, length, 2)) return false;
        memory.write(addr, data, length);
        return true;
    }

    // launchd's DynamicRegion v3, adapted from iDroid kernel/loader.cpp.
    void loadDynamicRegion(const Mounts& paths) {
        if (!cache || !cache->dynamicSize) return;
        auto [device, inode] = files.remember(paths.cache, paths.cacheName);
        struct Region {
            char magic[16] = "dyld_data    v3";
            uint32_t device, reserved;
            uint64_t inode;
            uint32_t cryptexOffset, pathOffset;
            uint64_t padding, systemFlags[2], processorFlags[2];
        } header{};
        static_assert(sizeof(Region) == 80);
        header.device = device;
        header.inode = inode;
        std::string cryptex;
        for (std::string_view prefix : {"/System/Cryptexes/OS/", "/System/Volumes/Preboot/Cryptexes/OS/"})
            if (paths.cacheName.starts_with(prefix)) cryptex = prefix.substr(0, prefix.size() - 1);
        header.cryptexOffset = sizeof header;
        header.pathOffset = uint32_t(sizeof header + cryptex.size() + 1);
        std::vector<uint8_t> data(header.pathOffset + paths.cacheName.size() + 1);
        if (data.size() > cache->dynamicSize) throw std::runtime_error("dyld dynamic region too small");
        std::memcpy(data.data(), &header, sizeof header);
        std::memcpy(data.data() + header.cryptexOffset, cryptex.c_str(), cryptex.size() + 1);
        std::memcpy(data.data() + header.pathOffset, paths.cacheName.c_str(), paths.cacheName.size() + 1);
        reserve(cache->dynamicAddress, round_up(cache->dynamicSize), 1, data, false);
    }

    // AMFI 0x66 is used both while constructing an XPC peer requirement
    // and when testing a delivered audit token. Apply the same rules to both.
    Result queryConstraint(uint64_t address) {
        using namespace idroid::darwin;
        using codesign::ConstraintResult;
        using system_process::SigningQuery;
        struct Request {
            std::array<uint32_t, 8> token;
            uint64_t constraint;
            uint32_t length, pad;
            uint64_t output;
            uint32_t capacity, pad2;
        } q{};
        struct Match {
            ConstraintResult code = ConstraintResult::invalid;
            char reason[1024]{};
        } result;
        static_assert(sizeof q == 64 && sizeof result == 0x404);
        if (!copyIn(address, &q, sizeof q)) return {EFAULT_, true};
        if (q.capacity != sizeof result || !q.length || q.length > 0x4000) return {EINVAL_, true};
        std::vector<uint8_t> input(q.length);
        if (!copyIn(q.constraint, input.data(), input.size())) return {EFAULT_, true};
        auto requirement = codesign::entitlementRequirement(input);
        const auto& k = ports.kernel;
        const auto self = BootAudit{ports.selfPid, k.uid, k.gid, k.auditVersion};
        if (requirement && k.auditVersion && processSigning && (processSigning->flags & codesign::bootStatusPlatform)) {
            system_process::QueryIdentity identity;
            bool verified = false;
            if (q.token == self.token()) {
                identity = system_process::QueryIdentity::from(*processSigning, SigningQuery::derEntitlements,
                                                                k.auditVersion);
                verified = true;
            } else if (q.token[5] != ports.selfPid && k.parentPid == 1) {
                // peerImage also checks the full observed token and live image version.
                verified = system_process::PeerImage::decode(ports.peerImage(q.token), q.token[5], q.token[7],
                                                             SigningQuery::derEntitlements, identity);
            }
            if (verified && !identity.derEntitlementsError)
                result.code = codesign::matchEntitlements(identity.derEntitlements, *requirement);
        }
        if (result.code == ConstraintResult::invalid)
            std::strcpy(result.reason, "Unverified identity or unsupported requirement");
        if (ports.trace) std::fprintf(stderr, " constraint-pid=%u version=%u supported=%d result=%u",
            q.token[5], q.token[7], int(requirement.has_value()), uint32_t(result.code));
        return copyOut(q.output, &result, sizeof result) ? Result{0} : Result{EFAULT_, true};
    }

    Result preferenceAccess(uint64_t type, uint64_t pid, uint64_t operation, uint64_t argument, uint64_t output) {
        using namespace idroid::darwin;
        using system_process::PreferenceWrite;
        if (pid <= 1 || pid > INT32_MAX || !files.systemMode() || !files.hasSystemData() ||
            !children || !credentials || !processSigning || !ports.canQueryTaskNames() ||
            !PreferenceWrite::daemon(executablePath, *processSigning, ports.kernel.uid, ports.kernel.gid))
            return {ESRCH_, true};
        auto client = ports.observedIdentity(uint32_t(pid));
        if (!client || !PreferenceWrite::client(*client, ports.peerImage(client->token()))) return {ESRCH_, true};
        std::string op, path;
        auto result = copyPath(operation, op, 80, false);
        if (result.error) return result;
        bool isWrite = false;
        if (type == 1) {
            if (op == "file-write-data") {
                result = copyPath(argument, path, idroid::path::kMax, false);
                if (result.error) return result;
                if (!PreferenceWrite::plist(path)) return {ENOSYS_, true};
                isWrite = true;
            } else if (op == "file-read-data") {
                result = copyPath(argument, path, idroid::path::kMax, false);
                if (result.error) return result;
                if (!PreferenceWrite::plist(path) && !PreferenceWrite::managedPlist(path)) return {ENOSYS_, true};
            } else {
                return {ENOSYS_, true};
            }
        } else if (type == 0x1c) {
            if (op == "managed-preference-read" || op == "user-preference-read") {
                std::string domain;
                result = copyPath(argument, domain, 256, false);
                if (result.error) return result;
                if (!PreferenceWrite::domainPath(domain, op == "managed-preference-read", path)) return {ENOSYS_, true};
            } else {
                return {ENOSYS_, true};
            }
        } else {
            return {ENOSYS_, true};
        }
        auto file = files.open(path, 0, true);
        uint64_t denied = 1;
        if (!file.error) {
            stat64_ info{};
            result = fileStatus(file.value, info, &*client);
            if (!result.error && files.systemDataFile(file.value))
                denied = isWrite ? !PreferenceWrite::writable(*client, info) : !PreferenceWrite::readable(*client, info);
            // cfprefsd probes a new domain with a read-only O_CREAT handle
            // before preparing a mobile-owned replacement. Check creation in
            // the parent for this live reservation only. Existing files keep
            // their recorded owner and mode, including empty root plists.
            if (!result.error && denied && isWrite && !info.uid && !info.gid && info.mode == 0100600 &&
                files.holdsNewPlaceholder(file.value)) {
                auto parent = files.open(path.substr(0, path.rfind('/')), O_DIRECTORY_, true);
                if (!parent.error) {
                    stat64_ directory{};
                    auto status = fileStatus(parent.value, directory, &*client);
                    if (!status.error && files.systemDataFile(parent.value) && PreferenceWrite::canCreate(*client, directory))
                        denied = 0;
                    files.close(parent.value);
                }
            }
            files.close(file.value);
            if (result.error) return result;
        }
        if (ports.trace) std::fprintf(stderr, " pref-version=%u denied=%u", client->version, uint32_t(denied));
        return copyOut(output, &denied, sizeof denied) ? Result{0} : Result{EFAULT_, true};
    }

    Result namedSandbox(uint64_t selector, uint64_t address) {
        using namespace idroid::darwin;
        // 24C69 libsandbox.1: 0x16 probes a pointer to the name. Only
        // selector 1 installs it, with a separate optional parameter buffer.
        struct { uint64_t name, parameters, length; } request{};
        const bool apply = selector == 1;
        if (!copyIn(address, &request, apply ? sizeof request : sizeof request.name)) return {EFAULT_, true};
        std::string name;
        if (auto read = copyPath(request.name, name, 128, false); read.error) return read;
        if (name != codesign::tccProfile) return {ENOENT_, true};
        if (ports.trace) std::fprintf(stderr, " sandbox-profile=com.apple.tccd action=%s", apply ? "apply" : "probe");
        if (!apply) return {0};
        if (request.parameters || request.length) return {ENOTSUP_, true};
        auto result = files.applyTccSandbox();
        if (!result.error) network.mode = NetworkMode::off;
        return result;
    }

    struct IssueExtension { uint64_t name, type, subject, flags, out, pid, version; };

    Result extensionDirectoryKey(const auto& grant, BootMemory::FileOwner& key, uint32_t flags = 0) {
        using namespace idroid::darwin;
        auto fd = files.open(grant.path.data(), O_DIRECTORY_ | flags, false);
        if (fd.error) return fd;
        stat64_ data{};
        auto status = files.systemDataFile(fd.value) && files.guestPath(fd.value) == grant.path.data() ?
            files.stat(fd.value, data, &key) : Result{EACCES_, true};
        files.close(fd.value);
        if (status.error) return status;
        if ((data.mode & 0170000) != 0040000) return {ENOTDIR_, true};
        return {0};
    }

    Result issuePosterDirectory(const IssueExtension& q, bool snapshot) {
        using namespace idroid::darwin;
        using namespace system_process;
        // Canonical path and target PID + audit generation, as submitted by
        // sandbox_extension_issue_file_to_process on 24C69.
        if (q.flags != 0x30002 || q.type || q.pid <= 1 || q.pid > UINT32_MAX || !q.version ||
            q.version > UINT32_MAX || (!snapshot && processSigning->identifier != PosterDirectory::boardId) ||
            credentials->uid != 501 || credentials->gid != 501) return {ENOTSUP_, true};
        std::string name, subject;
        PosterDirectory grant{uint32_t(q.pid), uint32_t(q.version)};
        if (auto r = copyPath(q.name, name, 128, false); r.error) return r;
        if (name != "com.apple.app-sandbox.read-write") return {ENOTSUP_, true};
        if (auto r = copyPath(q.subject, subject, grant.path.size(), false); r.error) return r;
        if (subject.size() >= grant.path.size()) return {ENAMETOOLONG_, true};
        subject.copy(grant.path.data(), subject.size());
        if (snapshot && !subject.starts_with(PosterDirectory::snapshotRoot)) return {EACCES_, true};
        auto peer = ports.observedIdentity(grant.pid);
        QueryIdentity signing;
        std::string image;
        if (!peer || peer->uid != 501 || peer->gid != 501 || peer->version != grant.version ||
            !PeerImage::decode(ports.peerImage(peer->token()), grant.pid, grant.version,
                               SigningQuery::identifier, signing, &image)) return {ESRCH_, true};
        auto ext = PosterDirectory::provider(image, signing);
        if (!ext) return {EACCES_, true};
        if (snapshot) {
            grant.snapshotTarget = PosterDirectory::snapshotProvider(*ext);
            if (!grant.snapshotTarget) return {EACCES_, true};
        }
        if (!grant.matches(*ext, grant.pid, grant.version)) return {EACCES_, true};
        grant.boardPid = ports.selfPid;
        grant.boardVersion = ports.kernel.auditVersion;
        return publishPosterDirectory(q, grant, *ext);
    }

    Result issuePosterDescriptor(const IssueExtension& q, const codesign::SystemExtension& ext) {
        using namespace idroid::darwin;
        using namespace system_process;
        // PFPosterPath can encode a canonical path with or without a receiver
        // audit token. Even the latter is bound to the original PosterBoard.
        const bool targeted = q.flags == 0x30002;
        if (q.type || (!targeted && (q.flags != 2 || q.pid || q.version)) ||
            credentials->uid != 501 || credentials->gid != 501) return {ENOTSUP_, true};
        std::string name, subject;
        if (auto r = copyPath(q.name, name, 128, false); r.error) return r;
        if (name != "com.apple.app-sandbox.read") return {ENOTSUP_, true};
        PosterDirectory reply{};
        if (auto r = copyPath(q.subject, subject, reply.path.size(), false); r.error) return r;
        if (subject.size() >= reply.path.size()) return {ENAMETOOLONG_, true};
        for (const auto& [handle, parent] : posterHandles) {
            if (!parent.allowsDescriptor(ext, ports.selfPid, ports.kernel.auditVersion, subject)) continue;
            if (targeted && (q.pid != parent.boardPid || q.version != parent.boardVersion)) continue;
            BootMemory::FileOwner key{};
            if (auto r = extensionDirectoryKey(parent, key); r.error) return r;
            if (!parent.sameDirectory(key)) return {EACCES_, true};
            reply.pid = parent.pid;
            reply.version = parent.version;
            reply.boardPid = parent.boardPid;
            reply.boardVersion = parent.boardVersion;
            reply.descriptor = true;
            subject.copy(reply.path.data(), subject.size());
            return publishPosterDirectory(q, reply, ext);
        }
        return {EACCES_, true};
    }

    Result publishPosterDirectory(const IssueExtension& q, system_process::PosterDirectory grant,
                                  const codesign::SystemExtension& ext) {
        using namespace idroid::darwin;
        using namespace system_process;
        BootMemory::FileOwner key{};
        if (auto r = extensionDirectoryKey(grant, key, grant.snapshotTarget ? O_NOFOLLOW_ANY_ : 0); r.error) return r;
        if (grant.snapshotTarget && !key.created) return {EACCES_, true};
        grant.id = key.id;
        grant.created = key.created;
        PosterTransfers::Token token{};
        if (!accessible(q.out, token.size(), 2)) return {EFAULT_, true};
        if (!TccTransfers::generate(token)) return {EIO_, true};
        auto pool = children->sharedMemory();
        BootMemory::FileLock lock(*pool);
        if (!lock.owner) return {EAGAIN_, true};
        auto owner = pool->findOwner(key);
        if (!owner || owner->uid != 501) return {EACCES_, true};
        auto& transfers = children->posterTransfers();
        if (!transfers.issue(token, grant)) return {ENOSPC_, true};
        if (!copyOut(q.out, token.data(), token.size())) {
            if (grant.descriptor) transfers.takeDescriptor(token, grant.boardPid, grant.boardVersion, grant);
            else transfers.take(token, ext, grant.pid, grant.version, grant);
            return {EFAULT_, true};
        }
        if (ports.trace) std::fprintf(stderr, " poster-%s=issued target=%u",
            grant.label(), grant.descriptor ? grant.boardPid : grant.pid);
        return {0};
    }

    Result keyboardDirectoryKey(const system_process::KeyboardContainer& grant, BootMemory::FileOwner& key) {
        using namespace system_process;
        if (auto r = extensionDirectoryKey(grant, key, idroid::darwin::O_NOFOLLOW_ANY_); r.error) return r;
        if (!key.created) return {idroid::darwin::EACCES_, true};
        return verifyApplicationContainerMetadata(systemData, grant.path.data(), KeyboardContainer::owner);
    }

    Result issueKeyboardContainer(const IssueExtension& q) {
        using namespace idroid::darwin;
        using namespace system_process;
        // container_sandbox_issue_custom_extension uses DEFAULT, with
        // libsystem_sandbox adding PID and pidversion for a targeted grant.
        if (q.type || q.flags != 0x30000 || q.pid <= 1 || q.pid > UINT32_MAX ||
            !q.version || q.version > UINT32_MAX) return {ENOTSUP_, true};
        KeyboardContainer grant{uint32_t(q.pid), uint32_t(q.version)};
        std::string name, subject;
        if (auto r = copyPath(q.name, name, 128, false); r.error) return r;
        if (name != "com.apple.sandbox.container") return {ENOTSUP_, true};
        auto peer = ports.observedIdentity(grant.pid);
        if (!peer || peer->uid != 501 || peer->gid != 501 || peer->version != grant.version)
            return {ESRCH_, true};
        if (!grant.acceptsPeer(ports.peerImage(peer->token()))) return {EACCES_, true};
        if (auto r = copyPath(q.subject, subject, grant.path.size() + KeyboardContainer::noFollow.size(), false);
            r.error) return r;
        if (!grant.setSubject(subject)) return {EACCES_, true};
        BootMemory::FileOwner key{};
        if (auto r = keyboardDirectoryKey(grant, key); r.error) return r;
        grant.id = key.id;
        grant.created = key.created;
        KeyboardTransfers::Token token{};
        if (!accessible(q.out, token.size(), 2)) return {EFAULT_, true};
        if (!TccTransfers::generate(token)) return {EIO_, true};
        auto pool = children->sharedMemory();
        BootMemory::FileLock lock(*pool);
        if (!lock.owner) return {EAGAIN_, true};
        auto& pending = children->keyboardTransfers();
        if (!pending.issue(token, grant)) return {ENOSPC_, true};
        if (!copyOut(q.out, token.data(), token.size())) {
            pending.take(token, grant.pid, grant.version, grant);
            return {EFAULT_, true};
        }
        if (ports.trace) std::fprintf(stderr, " keyboard-container=issued target=%u", grant.pid);
        return {0};
    }

    const file_extensions::Key* extensionKey() {
        if (children && files.systemMode()) return &children->fileExtensionKey();
        // Standalone apps have private mounts and no boot-session mapping.
        if (!localExtensionKey) {
            file_extensions::Key key;
            if (!randomBytes(key.data(), ULONG(key.size()))) return nullptr;
            localExtensionKey = key;
        }
        return &*localExtensionKey;
    }

    bool mayManageContainers() const {
        constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        if (!children || !credentials || !processSigning || !files.hasSystemData() ||
            (processSigning->flags & required) != required) return false;
        return files.bypassesContainer() || (files.sandboxContainer().empty() &&
            (executablePath == "/usr/libexec/secinitd" || executablePath == "/usr/libexec/containermanagerd" ||
             executablePath == "/usr/libexec/containermanagerd_system" || executablePath == "/sbin/launchd"));
    }
    Result setContainer(uint64_t address) {
        using namespace idroid::darwin;
        struct { uint64_t pid, version, subject; } q{};
        if (!copyIn(address, &q, sizeof q)) return {EFAULT_, true};
        if (!mayManageContainers()) return {EPERM_, true};
        if (!q.subject || q.pid > INT32_MAX || q.version > UINT32_MAX) return {EINVAL_, true};
        std::string subject, path;
        if (auto r = copyPath(q.subject, subject, 512, false); r.error) return r;
        if (!subject.empty()) {
            if (auto r = files.extensionSubject(subject, path, true); r.error) return r;
            if (!mobile::applicationContainer(path) && !mobile::pluginContainer(path)) return {EINVAL_, true};
            if (auto r = checkAccess(files.open(path, O_DIRECTORY_ | O_NOFOLLOW_ANY_, true), 4); r.error) return r;
        }
        if (!q.pid || q.pid == ports.selfPid) {
            if (q.version && q.version != ports.kernel.auditVersion) return {ESRCH_, true};
            files.setSandboxContainer(std::move(path));
            return {0};
        }
        auto peer = ports.observedIdentity(uint32_t(q.pid));
        if (!peer || peer->version != q.version) return {ESRCH_, true};
        return children->assignContainer(peer->pid, peer->version, path);
    }
    Result issueFileExtension(const IssueExtension& q, file_extensions::Grant& grant) {
        using namespace idroid::darwin;
        namespace fx = file_extensions;
        const bool targeted = q.pid != 0;
        if (q.type || q.pid > INT32_MAX || q.version > UINT32_MAX ||
            (!targeted && (q.version || (q.flags & 0x30000))) ||
            ((q.flags & 0x20000) && !q.version))
            return {EINVAL_, true};
        uint32_t version = 0;
        if (targeted) {
            if (q.pid == ports.selfPid) version = ports.kernel.auditVersion;
            else {
                if (!children || !files.systemMode()) return {ESRCH_, true};
                auto peer = ports.observedIdentity(uint32_t(q.pid));
                if (!peer) return {ESRCH_, true};
                version = peer->version;
            }
            if (!version || (q.version && q.version != version)) return {ESRCH_, true};
        }
        grant.pid = uint32_t(q.pid);
        grant.flags = q.flags;
        const bool write = fx::classify(grant.name) == fx::Access::write;
        // Check through the normal pinned VFS walk, never a host path. A
        // grant cannot make the firmware writable or override a guest ACL.
        const bool container = grant.name == fx::container;
        auto fd = files.open(grant.path, container ? O_DIRECTORY_ | O_NOFOLLOW_ANY_ : 0, true);
        if (fd.error && fd.value == ENOENT_ && write && !container) {
            auto slash = grant.path.rfind('/');
            auto leaf = grant.path.substr(slash + 1);
            if (leaf.empty() || leaf == "." || leaf == ".." || leaf.find(':') != leaf.npos)
                return {EINVAL_, true};
            fd = files.open(grant.path.substr(0, std::max<size_t>(slash, 1)), O_DIRECTORY_, true);
        }
        if (auto r = checkAccess(fd, write ? 6 : 4); r.error) return r;
        auto key = extensionKey();
        std::string token;
        if (!key || !fx::issue(*key, grant, version, token)) return {EIO_, true};
        if (!copyOut(q.out, token.c_str(), token.size() + 1)) return {EFAULT_, true};
        if (ports.trace) std::fprintf(stderr, " file-extension=issued write=%u target=%u", unsigned(write), grant.pid);
        return {0};
    }

    Result consumeFileExtension(uint64_t address, uint64_t length, uint64_t out) {
        using namespace idroid::darwin;
        if (!length || length > file_extensions::maxToken) return {EINVAL_, true};
        std::string token(size_t(length), '\0');
        if (!copyIn(address, token.data(), token.size())) return {EFAULT_, true};
        auto key = extensionKey();
        file_extensions::Grant grant;
        if (!key || !file_extensions::verify(*key, token, ports.selfPid, ports.kernel.auditVersion, grant))
            return {EINVAL_, true};
        auto handle = tccHandles.next;
        if (out && !copyOut(out, &handle, sizeof handle)) return {EFAULT_, true};
        // A manager can confirm a worker's own data container. Additional
        // containers are scoped to this handle, never a change of identity.
        if (grant.name == file_extensions::container) {
            if (grant.pid && files.sandboxContainer().empty() && !files.bypassesContainer() &&
                (mobile::applicationContainer(grant.path) || mobile::pluginContainer(grant.path)))
                files.setSandboxContainer(grant.path);
            if (files.sandboxContainer().empty() || files.sandboxContainer() == grant.path)
                grant = {}; // handle only, no extra rights after reassignment
        }
        files.fileGrants.entries.emplace(handle, std::move(grant));
        ++tccHandles.next;
        if (ports.trace) std::fprintf(stderr, " file-extension=consumed");
        return {0};
    }

    Result sandboxExtension(uint64_t op, uint64_t address) {
        using namespace idroid::darwin;
        using namespace system_process;
        constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        const bool platform = children && credentials && processSigning && files.hasSystemData() &&
                              (processSigning->flags & required) == required;
        if (op == 5) {
            IssueExtension q{};
            if (!copyIn(address, &q, sizeof q)) return {EFAULT_, true};
            file_extensions::Grant grant;
            if (!q.name) grant.name = "com.apple.app-sandbox.read-write";
            else if (auto r = copyPath(q.name, grant.name, file_extensions::maxClass, false); r.error) return r;
            const auto access = file_extensions::classify(grant.name);
            if (access != file_extensions::Access::none && !q.type) {
                std::string subject;
                if (auto r = copyPath(q.subject, subject, file_extensions::maxPath, false); r.error) return r;
                if (grant.name == file_extensions::container) {
                    if (!mayManageContainers()) return {EPERM_, true};
                    if (subject.starts_with(KeyboardContainer::noFollow))
                        subject.erase(0, KeyboardContainer::noFollow.size());
                    // Preserve Safari's pinned one-use handoff to kbd.
                    if (q.pid && q.pid <= INT32_MAX && KeyboardContainer::issuer(executablePath, *processSigning, *credentials)) {
                        auto peer = ports.observedIdentity(uint32_t(q.pid));
                        if (peer && KeyboardContainer{peer->pid, peer->version}.acceptsPeer(ports.peerImage(peer->token())))
                            return issueKeyboardContainer(q);
                    }
                }
                if (auto r = files.extensionSubject(subject, grant.path, access == file_extensions::Access::write);
                    r.error) return r;
                // Keep PFPosterPath transfers on their single-use, identity-
                // bound route. Do not fall back after a rejected transfer.
                if (!grant.path.starts_with(PosterDirectory::root) &&
                    !grant.path.starts_with(PosterDirectory::snapshotRoot))
                    return issueFileExtension(q, grant);
            }
            if (!platform) return {ENOSYS_, true};
            const bool poster = executablePath == PosterDirectory::issuer;
            const bool snapshot = PosterDirectory::snapshotIssuer(executablePath, *processSigning);
            auto provider = PosterDirectory::provider(executablePath, *processSigning);
            const bool manager = KeyboardContainer::issuer(executablePath, *processSigning, *credentials);
            if (!poster && !snapshot && !provider && !manager && (!tccProfileAvailable || !files.inTccSandbox()))
                return {ENOSYS_, true};
            if (manager) return issueKeyboardContainer(q);
            if (poster || snapshot) return issuePosterDirectory(q, snapshot);
            if (provider) return issuePosterDescriptor(q, *provider);
            if (q.flags || q.pid || q.version || (q.type == 3 && q.subject)) return {ENOTSUP_, true};
            std::string name, subject;
            if (auto r = copyPath(q.name, name, 128, false); r.error) return r;
            if (q.subject) {
                if (auto r = copyPath(q.subject, subject, 8, false); r.error) return r;
            }
            if (!TccExtension::valid(name, q.type, subject)) return {ENOTSUP_, true};
            TccTransfers::Token token{};
            if (!accessible(q.out, token.size(), 2)) return {EFAULT_, true};
            if (!TccTransfers::generate(token)) return {EIO_, true};
            auto pool = children->sharedMemory();
            BootMemory::FileLock lock(*pool);
            if (!lock.owner) return {EAGAIN_, true};
            auto& transfers = children->tccTransfers();
            if (!transfers.issue(token, name, q.type, subject)) return {ENOSPC_, true};
            if (!copyOut(q.out, token.data(), token.size())) {
                TccExtension discarded;
                transfers.take(token, discarded);
                return {EFAULT_, true};
            }
            if (ports.trace) std::fprintf(stderr, " tcc-extension=issued");
            return {0};
        }
        if (op == 6) {
            struct { uint64_t token, length, out; } q{};
            if (!copyIn(address, &q, sizeof q)) return {EFAULT_, true};
            TccTransfers::Token token{};
            if (tccHandles.full() || tccHandles.active.size() + posterHandles.size() + keyboardHandles.size() +
                files.fileGrants.entries.size() >= file_extensions::maxHandles) return {ENOSPC_, true};
            if (q.length != token.size()) return consumeFileExtension(q.token, q.length, q.out);
            if (!platform) return {ENOSYS_, true};
            if (!copyIn(q.token, token.data(), token.size()) || !accessible(q.out, 8, 2)) return {EFAULT_, true};
            TccExtension grant;
            PosterDirectory directory{};
            KeyboardContainer container{};
            auto pool = children->sharedMemory();
            {
                BootMemory::FileLock lock(*pool);
                if (!lock.owner) return {EAGAIN_, true};
                if (!children->tccTransfers().take(token, grant)) {
                    if (credentials->uid != 501 || credentials->gid != 501) return {EACCES_, true};
                    auto& pending = children->posterTransfers();
                    if (executablePath == KeyboardContainer::client) {
                        if (processSigning->serviceProxy || !KeyboardContainer::entitled(executablePath, *processSigning) ||
                            !children->keyboardTransfers().take(token, ports.selfPid, ports.kernel.auditVersion, container))
                            return {EACCES_, true};
                    } else if (executablePath == PosterDirectory::issuer && processSigning->identifier == PosterDirectory::boardId) {
                        if (!pending.takeDescriptor(token, ports.selfPid, ports.kernel.auditVersion, directory))
                            return {EACCES_, true};
                    } else {
                        auto ext = PosterDirectory::provider(executablePath, *processSigning);
                        if (!ext || !pending.take(token, *ext, ports.selfPid, ports.kernel.auditVersion, directory))
                            return {EACCES_, true};
                    }
                }
            }
            if (container.pid) {
                BootMemory::FileOwner key{};
                if (auto r = keyboardDirectoryKey(container, key); r.error) return r;
                if (container.created != key.created || container.id.VolumeSerialNumber != key.id.VolumeSerialNumber ||
                    std::memcmp(&container.id.FileId, &key.id.FileId, sizeof key.id.FileId)) return {EACCES_, true};
                auto handle = tccHandles.next++;
                if (!copyOut(q.out, &handle, sizeof handle)) return {EFAULT_, true};
                keyboardHandles.insert(handle);
                if (ports.trace) std::fprintf(stderr, " keyboard-container=consumed");
                return {0};
            }
            if (directory.pid) {
                BootMemory::FileOwner key{};
                if (auto r = extensionDirectoryKey(directory, key, directory.snapshotTarget ? O_NOFOLLOW_ANY_ : 0);
                    r.error) return r;
                BootMemory::FileLock lock(*pool);
                if (!lock.owner) return {EAGAIN_, true};
                auto owner = pool->findOwner(key);
                if (!owner || owner->uid != 501 || !directory.sameDirectory(key)) return {EACCES_, true};
                auto handle = tccHandles.next++;
                if (!copyOut(q.out, &handle, sizeof handle)) return {EFAULT_, true};
                posterHandles.emplace(handle, directory);
                if (ports.trace) std::fprintf(stderr, " poster-%s=consumed", directory.label());
                return {0};
            }
            auto handle = tccHandles.accept(grant);
            if (!copyOut(q.out, &handle, sizeof handle)) {
                tccHandles.release(handle);
                return {EFAULT_, true};
            }
            if (ports.trace) std::fprintf(stderr, " tcc-extension=consumed");
            return {0};
        }
        if (op == 7) {
            uint64_t handle{};
            if (!copyIn(address, &handle, sizeof handle)) return {EFAULT_, true};
            if (!files.fileGrants.entries.erase(handle) && !posterHandles.erase(handle) &&
                !keyboardHandles.erase(handle) && !tccHandles.release(handle)) return {EINVAL_, true};
            return {0};
        }
        return {ENOSYS_, true};
    }

    Result queryPolicy(const Args& a) {
        using namespace idroid::darwin;
        if (a[1] == 0x66 && files.systemMode()) {
            char policy[sizeof "AMFI"];
            if (!copyIn(a[0], policy, sizeof policy)) return {EFAULT_, true};
            if (std::memcmp(policy, "AMFI", sizeof policy)) return {ENOSYS_, true};
            return queryConstraint(a[2]);
        }
        if (a[1] == 90 && (files.hasRuntime() || files.hasHome())) {
            // amfi_check_dyld_policy_self layout from iDroid bsd.cpp. dyld
            // resolves bundle-relative install names in the guest namespace.
            char policy[sizeof "AMFI"];
            if (!copyIn(a[0], policy, sizeof policy)) return {EFAULT_, true};
            if (std::memcmp(policy, "AMFI", sizeof policy)) return {ENOSYS_, true};
            struct { uint64_t input, output; } request{};
            if (!copyIn(a[2], &request, sizeof request)) return {EFAULT_, true};
            constexpr uint64_t allowAtPaths = 1u << 0, allowPathVars = 1u << 1;
            uint64_t result = 0;
            if (request.input == 0) {
                if (files.hasHome()) result |= allowAtPaths;
                if (files.hasRuntime()) result |= allowPathVars;
            }
            if (ports.trace) std::fprintf(stderr, " dyld_policy=%llx/%llx",
                (unsigned long long)request.input, (unsigned long long)result);
            return copyOut(request.output, &result, sizeof result) ? Result{0} : Result{EFAULT_, true};
        }
        const bool named = tccProfileAvailable && (a[1] == 0x16 || a[1] == 1);
        const bool extension = a[1] >= 5 && a[1] <= 7;
        if (!named && !extension && a[1] != 0x42 && a[1] != 0x43 && a[1] != 4 && a[1] != 12 && a[1] != 2)
            return {ENOSYS_, true};
        char policy[sizeof "Sandbox"];
        if (!copyIn(a[0], policy, sizeof policy)) return {EFAULT_, true};
        if (std::memcmp(policy, "Sandbox", sizeof policy)) return {ENOSYS_, true};
        if (named) return namedSandbox(a[1], a[2]);
        if (a[1] == 0x42) return setContainer(a[2]);
        if (extension) {
            auto result = sandboxExtension(a[1], a[2]);
            if (system_process::bootMetrics() && (tccProfileAvailable || !result.error))
                std::fprintf(stderr, "tcc-extension pid=%u operation=%u errno=%u\n", ports.selfPid,
                             unsigned(a[1]), result.error ? unsigned(result.value) : 0);
            return result;
        }
        if (a[1] == 2) {
            // iDroid sandbox_check ABI. CFPreferences keeps its descriptor
            // open only when the current process can use dup. GUARD_DUP
            // is still checked separately on each descriptor.
            struct { uint64_t result, pid, operation, type, argument; } check{};
            if (!copyIn(a[2], &check, sizeof check)) return {EFAULT_, true};
            if (ports.trace && files.systemMode()) {
                // Log the query even when the filter or peer is unsupported.
                // Don't print the filter argument (e.g. a preference path).
                std::string op;
                const bool named = !copyPath(check.operation, op, 80, false).error && !op.empty() &&
                    op.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-*") == std::string::npos;
                std::fprintf(stderr, " sandbox-pid=%u filter=%llx op=%s", uint32_t(check.pid),
                    (unsigned long long)check.type, named ? op.c_str() : "?");
            }
            if (!check.pid) check.pid = ports.selfPid;
            if ((check.type & 0xff) == 1) check.type = 1; // SANDBOX_FILTER_PATH plus flags
            if (!check.type && !check.argument && files.systemMode()) {
                if (uint32_t(check.pid) != ports.selfPid) return {ESRCH_, true};
                if (!check.operation) {
                    uint64_t sandboxed = files.inTccSandbox() || !files.sandboxContainer().empty();
                    return copyOut(check.result, &sandboxed, sizeof sandboxed) ? Result{0} : Result{EFAULT_, true};
                }
                std::string op;
                auto result = copyPath(check.operation, op);
                if (result.error) return result;
                // RunningBoardServices caches this self-check before asking
                // proc_pidpath for extension bundle properties. The actual
                // lookup still requires a current, observed peer image.
                uint64_t denied;
                if (op == "mach-task-name") denied = !ports.canQueryTaskNames();
                else if (op == "process-info-pidinfo") denied = !ports.canInspectPeerPaths();
                else return {ENOSYS_, true};
                return copyOut(check.result, &denied, sizeof denied) ? Result{0} : Result{EFAULT_, true};
            }
            if (check.type == 6 && files.systemMode()) { // Mach service name filter
                std::string op, service;
                auto result = copyPath(check.operation, op);
                if (result.error) return result;
                if (op != "mach-lookup") return {ENOSYS_, true};
                result = copyPath(check.argument, service, 128);
                if (result.error) return result;
                if (service.empty()) return {EINVAL_, true};
                // Only the verified guest init may query its own workers.
                // This runtime exposes the session bootstrap namespace to
                // firmware platform processes. launchd resolves the name.
                auto pid = uint32_t(check.pid);
                if (!processSigning) return {ENOSYS_, true};
                auto flags = processSigning->flags;
                if (pid != ports.selfPid) {
                    if (!processSigning->verifiedInitParent || !children) return {EPERM_, true};
                    if (!children->live(pid)) return {ESRCH_, true};
                    system_process::QueryIdentity identity;
                    result = children->signing(pid, identity, system_process::SigningQuery::status, true);
                    if (result.error) return result;
                    flags = identity.flags;
                }
                uint64_t denied = !(flags & codesign::bootStatusPlatform);
                return copyOut(check.result, &denied, sizeof denied) ? Result{0} : Result{EFAULT_, true};
            }
            if (check.type != 0x41 && check.type != 1 && check.type != 0x1c) return {ENOSYS_, true};
            if ((check.type == 1 || check.type == 0x1c) && uint32_t(check.pid) != ports.selfPid)
                return preferenceAccess(check.type, check.pid, check.operation, check.argument, check.result);
            if (check.type == 0x1c) return {ENOSYS_, true};
            if (uint32_t(check.pid) != ports.selfPid) return {ESRCH_, true};
            std::string op;
            auto result = copyPath(check.operation, op);
            if (result.error) return result;
            uint64_t denied = 0;
            if (check.type == 1 && (op.starts_with("file-write") || op.starts_with("file-read") ||
                                    op == "file-test-existence") && !files.sandboxContainer().empty()) {
                std::string subject;
                if (auto r = copyPath(check.argument, subject, file_extensions::maxPath, false); r.error) return r;
                auto r = files.sandboxCheck(subject, op.starts_with("file-write"), op == "file-test-existence");
                if (r.error && r.value == EPERM_) return r;
                denied = r.error || r.value;
            } else if (check.type == 1 && (op == "file-write-data" || op == "file-read-data")) {
                // Use the same guest mounts and ownership rules as access(2).
                auto access = accessFile(check.argument, op == "file-write-data" ? 2 : 4);
                if (access.error && access.value == EFAULT_) return access;
                denied = access.error;
            } else if (check.type != 0x41 || op != "syscall-unix" || check.argument != idroid::gen::B_dup)
                return {ENOSYS_, true};
            return copyOut(check.result, &denied, sizeof denied) ? Result{0} : Result{EFAULT_, true};
        }
        if (a[1] == 12) {
            // sandbox_passthrough_access(fd, rights). CFPreferences opens
            // its target read-only and checks the underlying file before
            // replacing it. This query never changes the open file's mode.
            uint64_t args[2];
            if (!copyIn(a[2], args, sizeof args)) return {EFAULT_, true};
            constexpr uint64_t writeData = 2, writeAttributes = 0x100;
            if (!args[1] || (args[1] & ~(writeData | writeAttributes))) return {ENOTSUP_, true};
            stat64_ info{};
            auto result = files.stat(args[0], info);
            if (result.error) return result;
            if (files.readOnlyMount(args[0])) return {EROFS_, true};
            if (!files.sandboxAllowsWrite(args[0])) return {EACCES_, true};
            if (files.device(args[0]) || !(info.mode & 0200)) return {EACCES_, true};
            return {0};
        }
        if (a[1] == 0x43) {
            uint64_t destinations[2];
            if (!copyIn(a[2], destinations, sizeof destinations)) return {EFAULT_, true};
            for (auto ptr : destinations)
                if (ptr && !accessible(ptr, sizeof(uint64_t), 2)) return {EFAULT_, true};
            uint64_t expected[2]{!files.sandboxContainer().empty(), 0};
            for (unsigned i = 0; i < 2; ++i)
                if (destinations[i]) memory.write(destinations[i], expected + i, sizeof(uint64_t));
            return {0};
        }
        uint64_t args[4];
        if (!copyIn(a[2], args, sizeof args)) return {EFAULT_, true};
        if (uint32_t(args[0]) != ports.selfPid) return {ESRCH_, true};
        if (!files.hasHome() && files.sandboxContainer().empty()) return {ENOTSUP_, true};
        auto path = files.sandboxContainer().empty() ? std::string(Mounts::data.substr(0, Mounts::data.size() - 1))
                                                     : files.sandboxContainer();
        if (args[3] <= path.size()) return {ENOMEM_, true};
        return copyOut(args[2], path.c_str(), path.size() + 1) ? Result{0} : Result{EFAULT_, true};
    }

    Result copyPath(uint64_t addr, std::string& path, size_t limit = idroid::path::kMax, bool log = true) {
        using namespace idroid::darwin;
        // Stop at each page boundary so a terminator in the final readable
        // byte never requires access to the following page.
        char chunk[256];
        while (path.size() < limit) {
            auto count = std::min<size_t>({sizeof chunk, kPage - addr % kPage, limit - path.size()});
            if (!copyIn(addr, chunk, count)) return {EFAULT_, true};
            auto end = std::find(chunk, chunk + count, '\0');
            path.append(chunk, end);
            if (end != chunk + count) {
                if (log && ports.trace) {
                    auto label = path;
                    for (auto& c : label) if (static_cast<unsigned char>(c) < 32 || c == 127) c = '?';
                    std::fprintf(stderr, " path=%s", label.c_str());
                }
                return {0};
            }
            addr += count;
        }
        return {ENAMETOOLONG_, true};
    }

    Result spawnStrings(uint64_t vector, std::vector<std::string>& strings, size_t& remaining) {
        using namespace idroid::darwin;
        if (!vector) return {0};
        for (size_t i = 0; i <= system_process::maxStrings; ++i) {
            uint64_t pointer = 0;
            if (!copyIn(vector + i * sizeof pointer, &pointer, sizeof pointer)) return {EFAULT_, true};
            if (!pointer) return {0};
            if (!remaining || i == system_process::maxStrings) break;
            std::string text;
            auto read = copyPath(pointer, text, remaining, false);
            if (read.error) return read.value == ENAMETOOLONG_ ? Result{7, true} : read;
            remaining -= text.size() + 1;
            strings.push_back(std::move(text));
        }
        return {7, true}; // Darwin E2BIG.
    }

    bool canSetSystemSpawnPolicy() const {
        return credentials && ports.selfPid == 1 && !ports.kernel.uid && processSigning &&
               processSigning->verifiedInitParent && processTrust;
    }

    struct OverrideWait {
        std::chrono::steady_clock::time_point until;
        uint64_t mechanisms;
    };
    std::map<size_t, OverrideWait> overrideWaits;

    Result systemOverride(const Args& a) {
        using namespace idroid::darwin;
        using Clock = std::chrono::steady_clock;
        // XNU bsd/sys/kern_overrides.h and bsd/kern/kern_overrides.c.
        // Only the verified kernel-launched service manager has this
        // privilege here. A root guest or a matching path alone is insufficient.
        if (!canSetSystemSpawnPolicy() || !processSigning->systemServiceLauncher ||
            !(processSigning->flags & codesign::bootStatusPlatform) || executablePath != "/sbin/launchd")
            return {EPERM_, true};
        constexpr uint64_t ioThrottle = 1, cpuThrottle = 2, fastJetsam = 4, disable = 1ull << 63;
        const auto timeout = a[0], flags = a[1];
        if (flags & ~(ioThrottle | cpuThrottle | fastJetsam | disable)) return {EINVAL_, true};
        // Keep the performance hints advisory within this guest. They
        // never change host throttling, priorities or memory protections.
        if (flags & disable) {
            for (auto& entry : overrideWaits) entry.second.mechanisms &= ~flags;
            return {0}; // Aborting a mechanism does not wake its callers.
        }
        if (!memory.supportsPthreads()) return {ENOTSUP_, true};
        const auto now = Clock::now();
        // msleep with a zero timespec has no deadline. guestDelay also
        // saturates launchd's UINT64_MAX instead of wrapping it to "now".
        const auto until = timeout ? now + guestDelay(now, timeout) : Clock::time_point::max();
        overrideWaits.emplace(current, OverrideWait{until, flags});
        return {0};
    }

    Result setServiceCredentials(int number, const Args& a) {
        using namespace idroid::darwin;
        using namespace idroid::gen;
        if (credentials && ports.kernel.uid) return {EPERM_, true};
        if (!credentials || !systemIdentity || !processSigning || !processSigning->serviceProxy ||
            ports.kernel.parentPid != 1 || executablePath != "/usr/libexec/xpcproxy")
            return {ENOSYS_, true};
        // The signed proxy uses setgid -> initgroups -> setuid. Keep the
        // intermediate state local to this image and never retain group zero.
        constexpr uint32_t mobile = 501, logd = 272;
        const auto id = uint32_t(a[0]);
        auto next = *credentials;
        if (number == B_initgroups) {
            if (!next.gid || uint32_t(a[2]) != spawn_abi::noMembershipUid) return {EPERM_, true};
            if (!id || id > next.groups.size()) return {EINVAL_, true};
            next.groups.fill(0);
            if (!copyIn(a[1], next.groups.data(), id * sizeof(uint32_t))) return {EFAULT_, true};
            next.groupCount = id;
            if (next.groups[0] != next.gid) return {EPERM_, true};
            if (const auto* role = codesign::proxyRole(next.gid)) {
                if (!role->allowsGroups(next)) return {EPERM_, true};
                *credentials = next;
                return {0};
            }
            // Supplementary memberships of mobile in the supported system
            // launch profile: analyticsusers, accessory_mobile_share, systemusers.
            for (auto group : std::span(next.groups).first(id).subspan(1)) {
                if (next.gid != mobile || (group != 250 && group != 286 && group != 299))
                    return {EPERM_, true};
            }
            *credentials = next;
            return {0};
        }
        if (id != mobile && id != logd) {
            const auto* role = codesign::proxyRole(id);
            if (!role || !role->enabled || processSigning->identifier != "com.apple.xpc.proxy")
                return {EPERM_, true};
        }
        if (number == B_setuid) {
            if (next.gid != id) return {EPERM_, true};
            next.uid = id;
        } else {
            if (next.gid) return {EPERM_, true};
            next.gid = id;
            next.groups = {id};
            next.groupCount = 1;
        }
        if (!ports.dropProxyIds(next.uid, next.gid)) return {ENOTSUP_, true};
        *credentials = next;
        if (children && files.hasSystemData()) files.setDataIdentity(children->sharedMemory(), next);
        auto& kernel = ports.kernel;
        kernel.uid = next.uid;
        kernel.gid = next.gid;
        systemIdentity->publish(*processSigning, kernel.auditVersion,
            system_process::shortInfo(ports.selfPid, kernel.parentPid, groupId, sessionId, executablePath, next),
            system_process::ProcessImage::from(uniqueInfo.uuid, executablePath));
        return {0};
    }

    Result personaCall(const Args& a) {
        using namespace idroid::darwin;
        if (!children || !credentials || !processSigning || !files.systemMode()) return {ENOSYS_, true};
        const auto op = a[0];
        if (op != 1 && op != 4 && op != 5 && op != 6 && op != 9 && op != 10) return {ENOSYS_, true};
        if (a[1] || a[5]) return {EINVAL_, true};
        bool manager = processSigning->personaManager && !credentials->uid;
        if ((op == 1 || op == 9) && !manager) return {EPERM_, true};
        uint64_t count = 0;
        if (!copyIn(a[4], &count, sizeof count)) return {EFAULT_, true};
        if (op != 9 && count != (op == 10 ? 8u : 1u)) return {EINVAL_, true};
        if (op == 4) {
            if (!launchPersona) return {ESRCH_, true};
            return copyOut(a[3], &launchPersona, 4) ? Result{0} : Result{EFAULT_, true};
        }
        uint32_t version = 0;
        if (!copyIn(a[2], &version, 4)) return {EFAULT_, true};
        if (version != 1 && version != 2) return {EINVAL_, true};
        auto bytes = version == 2 ? sizeof(persona::Info) : offsetof(persona::Info, uid);
        auto& table = children->personas();
        if (op == 1 || op == 9) {
            persona::Info info{};
            if (!copyIn(a[2], &info, bytes)) return {EFAULT_, true};
            if (ports.trace) std::fprintf(stderr, " persona-id=%u type=%u uid=%u", info.id, info.type, info.uid);
            if (op == 1) {
                if (!accessible(a[2], bytes, 2) || !accessible(a[3], 4, 2)) return {EFAULT_, true};
                {
                    auto pool = children->sharedMemory();
                    BootMemory::Lock lock(*pool);
                    if (!lock.owner) return {EAGAIN_, true};
                    if (auto error = table.insert(info)) return {error, true};
                }
                copyOut(a[2], &info, bytes);
                copyOut(a[3], &info.id, 4);
                return {0};
            }
            // launchd filters these IDs by UID using a subsequent v2 info call.
            if (info.id != UINT32_MAX || info.name[0] || !info.type || info.type > 8)
                return {EINVAL_, true};
            std::array<uint32_t, persona::Table::capacity> ids{};
            uint64_t found = 0;
            for (const auto& record : table.published())
                if (record.type == info.type) ids[found++] = record.id;
            if (!copyOut(a[4], &found, sizeof found)) return {EFAULT_, true};
            if (!found) return {ESRCH_, true};
            if (count && !copyOut(a[3], ids.data(), std::min(count, found) * 4)) return {EFAULT_, true};
            return {0};
        }
        auto id = launchPersona;
        if (op == 5) {
            uint32_t requested = 0;
            if (!copyIn(a[3], &requested, 4)) return {EFAULT_, true};
            if (requested) id = requested;
            if (id != launchPersona && !manager && !processSigning->personaReadAll) return {EPERM_, true};
        } else {
            // The audit variant accepts only the complete live identity delivered
            // by WSM. A PID, a stale token or an unassigned task has no fallback.
            auto self = BootAudit{ports.selfPid, credentials->uid, credentials->gid, ports.kernel.auditVersion};
            auto token = self.token();
            if (op == 10) {
                if (!copyIn(a[3], token.data(), sizeof token)) return {EFAULT_, true};
            } else {
                uint32_t pid;
                if (!copyIn(a[3], &pid, 4)) return {EFAULT_, true};
                if (pid != self.pid) {
                    auto observed = ports.observedIdentity(pid);
                    if (!observed) return {ESRCH_, true};
                    token = observed->token();
                }
            }
            if (token != self.token()) {
                if (!manager && !processSigning->personaProcInfo) return {EPERM_, true};
                system_process::QueryIdentity identity;
                if (!token[5] || token[5] == self.pid || !system_process::PeerImage::decode(
                        ports.peerImage(token), token[5], token[7], system_process::SigningQuery::status, identity))
                    return {ESRCH_, true};
                id = identity.launchPersona;
            }
            if (ports.trace) std::fprintf(stderr, " persona-pid=%u version=%u", token[5], token[7]);
        }
        if (ports.trace) std::fprintf(stderr, " persona-id=%u", id);
        auto found = table.find(id);
        if (!found) return {ESRCH_, true};
        auto info = *found;
        info.version = version;
        return copyOut(a[2], &info, bytes) ? Result{0} : Result{EFAULT_, true};
    }

    Result spawnCredentials(spawn_abi::Block block, std::span<uint8_t> attrs, bool newSession, bool servicePersona,
                            system_process::Startup& state) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        constexpr auto offsetFromEnd = (abi::Descriptor::extensionCount - abi::Descriptor::credentialsIndex) * sizeof(uint64_t);
        auto pointer = attrs.subspan(attrs.size() - offsetFromEnd, sizeof(uint64_t));
        if (field<uint64_t>(pointer.data()) != block.pointer) return {EINVAL_, true};
        if (!canSetSystemSpawnPolicy()) return {EPERM_, true};
        abi::PosixCredentials request{};
        if (block.size != sizeof request) return {ERANGE_, true};
        if (!copyIn(block.pointer, &request, sizeof request)) return {EFAULT_, true};
        if (ports.trace) std::fprintf(stderr, " spawn-credentials=%x/%u/%u/%u/%u",
            request.flags, request.uid, request.gid, request.groupCount, request.membershipUid);

        constexpr uint32_t userGroup = abi::credentialUid | abi::credentialGid;
        constexpr uint32_t supported = userGroup | abi::credentialGroups | abi::credentialLogin;
        if ((request.flags & ~supported) || (request.flags & userGroup) != userGroup)
            return {ENOTSUP_, true};
        bool inherit = servicePersona && newSession && !credentials->uid && credentials->valid() &&
                       abi::inheritedServiceIdentity(request);
        if ((!request.uid || !request.gid) && !inherit) return {EPERM_, true};
        Mounts::Credentials child{request.uid, request.gid, 1, {request.gid}};
        if (!inherit && (request.flags & abi::credentialGroups)) {
            if (request.membershipUid != abi::noMembershipUid) return {ENOTSUP_, true};
            child.groupCount = request.groupCount;
            child.groups = request.groups;
        }
        if (!child.valid()) return {EINVAL_, true};
        if (request.flags & abi::credentialLogin) {
            if (!newSession) return {ENOTSUP_, true};
            auto end = std::ranges::find(request.login, char{});
            if (end == request.login.end()) return {EINVAL_, true};
            state.login.fill(0);
            std::copy(request.login.begin(), end, state.login.begin());
        }
        state.credentials = child;
        state.posixCredentials = 1;
        std::ranges::fill(pointer, 0);
        return {0};
    }

    Result spawnPersona(spawn_abi::Block block, std::span<uint8_t> attrs, system_process::Startup& state,
                        bool systemApplication) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        if (!canSetSystemSpawnPolicy() || !processSigning->personaManager) return {EPERM_, true};
        constexpr auto offset = (abi::Descriptor::extensionCount - abi::Descriptor::personaIndex) * sizeof(uint64_t);
        auto pointer = attrs.subspan(attrs.size() - offset, sizeof(uint64_t));
        if (field<uint64_t>(pointer.data()) != block.pointer) return {EINVAL_, true};
        abi::Persona p{};
        if (block.size != sizeof p) return {ERANGE_, true};
        if (!copyIn(block.pointer, &p, sizeof p)) return {EFAULT_, true};
        if (ports.trace) std::fprintf(stderr, " spawn-persona=%u flags=%x ids=%u/%u groups=%u/%u",
            p.id, p.flags, p.uid, p.gid, p.groupCount, p.membershipUid);
        constexpr auto ids = abi::credentialUid | abi::credentialGid;
        if (p.flags != ids && p.flags != (ids | abi::credentialGroups)) return {ENOTSUP_, true};
        Mounts::Credentials child{p.uid, p.gid, 1, {p.gid}};
        // A matching explicit empty list represents no supplementary
        // groups. Preserve the primary gid already checked for launchd.
        bool inherit = state.posixCredentials && !state.credentials.uid && abi::inheritedServicePersona(p);
        if (!inherit && (p.flags & abi::credentialGroups)) {
            if (p.membershipUid != abi::noMembershipUid) return {ENOTSUP_, true};
            child.groupCount = p.groupCount;
            child.groups = p.groups;
        }
        if (!child.valid()) return {EINVAL_, true};
        if (state.posixCredentials &&
            (child.uid != state.credentials.uid || child.gid != state.credentials.gid)) return {EPERM_, true};
        auto persona = children->personas().find(p.id);
        if (!persona) return {ESRCH_, true};
        if (systemApplication && (!state.posixCredentials || !abi::mobileGroups(child) ||
            child.groupCount != state.credentials.groupCount || persona->uid != child.uid ||
            !std::equal(child.groups.begin(), child.groups.begin() + child.groupCount,
                        state.credentials.groups.begin()))) return {EPERM_, true};
        state.launchPersona = p.id;
        state.credentials = child;
        std::ranges::fill(pointer, 0);
        return {0};
    }

    Result applicationPolicy(std::string_view path, spawn_abi::Block block, std::span<uint8_t> input,
                             spawn_abi::Policy& policy) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        constexpr size_t offset = (abi::Descriptor::extensionCount - abi::Descriptor::macIndex) * 8;
        auto pointer = input.subspan(input.size() - offset, 8);
        if (!block.size) {
            if (block.pointer || field<uint64_t>(pointer.data())) return {EINVAL_, true};
            return {0};
        }
        if (!block.valid() || block.size < sizeof(abi::MacHeader) || block.size > kPage ||
            block.pointer > UINT64_MAX - block.size || field<uint64_t>(pointer.data()) != block.pointer)
            return {EINVAL_, true};
        abi::MacHeader header{};
        if (!copyIn(block.pointer, &header, sizeof header)) return {EFAULT_, true};
        if (!header.valid(block.size, kPage)) return {EINVAL_, true};
        if (ports.trace) std::fprintf(stderr, " spawn-mac=%d/%d", header.count, header.capacity);
        if (header.count != 2) return {ENOTSUP_, true};
        for (int32_t i = 0; i < header.count; ++i) {
            abi::MacExtension ext{};
            auto addr = block.pointer + sizeof header + i * sizeof ext;
            if (!copyIn(addr, &ext, sizeof ext)) return {EFAULT_, true};
            if (!ext.valid(kPage)) return {EINVAL_, true};
            std::string_view name(ext.policy.data());
            if (name == "Sandbox" && policy.container.empty()) {
                abi::SandboxAttributes attr{};
                if (ext.length != sizeof attr) return {EINVAL_, true};
                if (!copyIn(ext.data, &attr, sizeof attr)) return {EFAULT_, true};
                if (!attr.valid()) return {ENOTSUP_, true};
                if (ports.trace && policy.plugin())
                    std::fprintf(stderr, " extension-sandbox=%s/%u", attr.profile.data(), attr.containerLength);
                if (policy.plugin() ?
                    (!codesign::extensionProfile(path, attr.profile.data()) || !mobile::pluginContainer(attr.container.data())) :
                    (attr.profileLength || !abi::applicationContainer(attr.container.data())))
                    return {ENOTSUP_, true};
                policy.container = attr.container.data();
                if (ports.trace) std::fprintf(stderr, " sandbox-container=%s/%u",
                                              policy.plugin() ? "plugin" : "private-app", attr.containerLength);
            } else if (name == "AMFI" && policy.signingIdentifier.empty()) {
                std::vector<uint8_t> constraint(size_t(ext.length));
                if (!copyIn(ext.data, constraint.data(), constraint.size())) return {EFAULT_, true};
                auto id = codesign::spawnSigningIdentifier(constraint);
                if (ports.trace) std::fprintf(stderr, " spawn-constraint=%llu identifier=%d",
                                              (unsigned long long)ext.length, int(bool(id)));
                if (!id) return {ENOTSUP_, true};
                policy.signingIdentifier.assign(id->begin(), id->end());
            } else return {ENOTSUP_, true};
        }
        std::ranges::fill(pointer, 0);
        return {0};
    }

    // Resolve the data container through the same guest mount as launchd.
    // Its on-disk UUID is not the UUID field in the metadata dictionary.
    Result checkApplicationContainer(std::string_view path, const spawn_abi::Policy& policy,
                                     const std::vector<std::string>& env) {
        using namespace idroid::darwin;
        if (!files.hasSystemData()) return {EINVAL_, true};
        const auto* app = codesign::systemApplication(path);
        if (!app) {
            if (ports.trace) std::fprintf(stderr, " app-container=unknown-app");
            return {EACCES_, true};
        }
        if (app->requiresContainer &&
            (policy.container.empty() || policy.signingIdentifier != app->identifier)) {
            if (ports.trace) std::fprintf(stderr, " app-container=required-missing");
            return {EACCES_, true};
        }
        if (policy.container.empty()) {
            bool home = false;
            for (std::string_view entry : env) {
                if (!entry.starts_with("HOME=")) continue;
                entry.remove_prefix(5);
                if (home || (entry != "/var/mobile" && entry != "/private/var/mobile")) {
                    if (ports.trace) std::fprintf(stderr, " app-container=home-mismatch");
                    return {EACCES_, true};
                }
                home = true;
            }
            if (ports.trace) std::fprintf(stderr, " app-container=none home=%d", home);
            return {0};
        }
        if (!spawn_abi::applicationContainer(policy.container)) return {EINVAL_, true};
        if (policy.signingIdentifier.empty() || policy.signingIdentifier != app->identifier) {
            if (ports.trace) std::fprintf(stderr, " app-container=identifier-mismatch");
            return {EACCES_, true};
        }
        bool home = false;
        for (std::string_view entry : env) {
            if (!entry.starts_with("HOME=")) continue;
            entry.remove_prefix(5);
            if (home || (entry != policy.container &&
                entry != std::string_view(policy.container).substr(sizeof("/private") - 1))) {
                if (ports.trace) std::fprintf(stderr, " app-container=home-mismatch");
                return {EACCES_, true};
            }
            home = true;
        }
        if (policy.proxyApplication()) {
            // The mobile proxy cannot read MCM's private metadata as a guest.
            // Validate the bounded, canonical container on the kernel side,
            // then recheck it against the signed image at exec. No guest fd.
            auto result = system_process::verifyApplicationContainerMetadata(
                systemData, policy.container, policy.signingIdentifier);
            if (ports.trace) std::fprintf(stderr, " app-container=%s home=%d",
                                           result.error ? "rejected" : "matched", home);
            return result;
        }
        auto file = files.open(policy.container + "/.com.apple.mobile_container_manager.metadata.plist", O_RDONLY_);
        if (file.error) return file;
        stat64_ info{};
        auto result = files.stat(file.value, info);
        if (!result.error) {
            if (info.size <= 0 || info.size > 65536) result = {EINVAL_, true};
            else {
                std::vector<uint8_t> bytes(size_t(info.size));
                result = files.readAt(file.value, 0, bytes.data(), DWORD(bytes.size()));
                if (!result.error && (result.value != bytes.size() ||
                    !system_process::matchesApplicationContainer(bytes, policy.signingIdentifier)))
                    result = {EACCES_, true};
            }
        }
        files.close(file.value);
        if (ports.trace) std::fprintf(stderr, " app-container=%s home=%d", result.error ? "rejected" : "matched", home);
        return result.error ? result : Result{0};
    }

    Result spawnAttributes(std::string_view path, spawn_abi::Block block, spawn_abi::Block actions, spawn_abi::Block groups,
                           spawn_abi::Block mac, spawn_abi::Block personaBlock,
                           spawn_abi::Block posixCred, spawn_abi::Block conclave,
                           system_process::Startup& state,
                           bool& closeUnlisted, bool& suspended, spawn_abi::Policy& policy) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        if (!block.size) return {0};
        if (!abi::supportedAttributeLayout(block.size)) {
            if (ports.trace) std::fprintf(stderr, " unsupported-spawn-policy=layout");
            return {ENOTSUP_, true};
        }
        std::array<uint8_t, abi::ios27AttributeBytes> bytes{};
        auto input = std::span(bytes).first(size_t(block.size));
        if (!copyIn(block.pointer, input.data(), input.size())) return {EFAULT_, true};
        if (actions.size) {
            const size_t offset = input.size() - 7 * sizeof(uint64_t);
            if (field<uint64_t>(input.data() + offset) != actions.pointer) return {EINVAL_, true};
            std::ranges::fill(input.subspan(offset, sizeof(uint64_t)), 0);
        }
        if (groups.size) {
            const size_t offset = input.size() - 5 * sizeof(uint64_t);
            std::array<abi::Coalition, 2> entries{};
            if (groups.size != sizeof entries || field<uint64_t>(input.data() + offset) != groups.pointer)
                return {EINVAL_, true};
            if (application || ports.selfPid != 1 || ports.kernel.uid) return {EPERM_, true};
            if (!copyIn(groups.pointer, &entries, sizeof entries)) return {EFAULT_, true};
            for (size_t type = 0; type < entries.size(); ++type) {
                auto& entry = entries[type];
                if (ports.trace) std::fprintf(stderr, " coalition[%zu]=%llu/%u", type,
                                              (unsigned long long)entry.id, entry.role);
                if (entry.reserved || entry.padding || entry.role > 3 || (!entry.id && entry.role))
                    return {EINVAL_, true};
                if (!entry.id) continue;
                auto it = coalitions.find(entry.id);
                if (it == coalitions.end() || it->second.terminated) return {ESRCH_, true};
                if (((it->second.flags >> 4) & 15) != type) return {EINVAL_, true};
                state.membership.ids[type] = entry.id;
                state.membership.roles[type] = entry.role;
            }
            std::ranges::fill(input.subspan(offset, sizeof(uint64_t)), 0);
        }
        abi::Attributes attr;
        std::memcpy(&attr, input.data(), sizeof attr);
        policy = abi::readPolicy(input);
        policy.replace = (attr.flags & abi::setExec) != 0;
        system_process::classifySystemLaunch(policy, path);
        // chronod's non-UI widgets have no application launch type.
        // Only the mobile proxy with an explicit bootstrap action and MAC
        // constraints may replace itself with a registered widget image.
        policy.proxyWidget = policy.replace && !policy.launchType && !policy.processType &&
            !policy.crashBehavior && !policy.taskSecurity && attr.flags == (abi::setExec | abi::closeUnlisted) &&
            codesign::widgetExtension(path);
        if (ports.trace) std::fprintf(stderr, " spawn-flags=%x spawn-type=%x spawn-crash=%x spawn-launch=%u spawn-security=%x",
            unsigned(attr.flags), policy.processType, policy.crashBehavior, unsigned(policy.launchType), policy.taskSecurity);
        if (ports.trace && policy.launchType == abi::applicationLaunch && ports.selfPid == 1)
            std::fprintf(stderr, " app-jetsam=%x/%d/%d/%d app-role=%u app-threads=%u",
                unsigned(field<uint16_t>(input.data() + 0x40)), field<int32_t>(input.data() + 0x44),
                field<int32_t>(input.data() + 0x48), field<int32_t>(input.data() + 0x4c),
                field<uint32_t>(input.data() + 0x58), field<uint32_t>(input.data() + 0x5c));
        constexpr uint16_t supported = abi::resetIds | abi::setGroup | abi::setSignalDefault |
            abi::setSignalMask | abi::setExec | abi::startSuspended | abi::nanoAllocator | abi::setSession | abi::closeUnlisted;
        state.nanoAllocator = (attr.flags & abi::nanoAllocator) != 0;
        const char* unsupported = nullptr;
        const bool proxyApp = policy.proxyBundle();
        if (policy.launchType && !policy.managedLaunch())
            unsupported = "launch-type";
        else if (policy.taskSecurity) unsupported = "task-security";
        else if (policy.managedLaunch()) {
            if (policy.replace) {
                if (!processSigning || !processSigning->serviceProxy || ports.kernel.parentPid != 1)
                    unsupported = "service-proxy";
            } else if (!processSigning || !processSigning->verifiedInitParent || application)
                unsupported = "launch-type-caller";
            else if (!processSigning->systemServiceLauncher)
                unsupported = "launch-type-firmware";
        }
        if (!unsupported && policy.crashBehavior &&
            (!processSigning || !processSigning->panicCrashEntitled)) unsupported = "crash-entitlement";
        if (!unsupported && policy.replace) {
            const auto allowed = abi::setExec | abi::closeUnlisted | (policy.proxyApplication() ? abi::nanoAllocator : 0) |
                (policy.systemService() ? abi::setSignalMask | abi::setSignalDefault : 0);
            if (!replaceImage || !credentials || application || (attr.flags & ~allowed) ||
                policy.processType || policy.crashBehavior || groups.size || posixCred.size ||
                (!policy.systemService() && !proxyApp && actions.size)) unsupported = "setexec-options";
            if (proxyApp && (input.size() != abi::ios27AttributeBytes || personaBlock.size || conclave.size ||
                             !actions.size || !credentials || !abi::mobileGroups(*credentials)))
                unsupported = "app-proxy-options";
        }
        if (!unsupported && !policy.systemService()) unsupported = policy.unsupportedBehavior();
        if (!unsupported && (policy.systemApplication() || proxyApp || policy.systemExtension)) {
            if (!proxyApp && (input.size() != abi::ios27AttributeBytes || !canSetSystemSpawnPolicy() || !groups.size ||
                !personaBlock.size || !posixCred.size || conclave.size || !(attr.flags & abi::setSession)))
                return {ENOTSUP_, true};
            auto result = applicationPolicy(path, mac, input, policy);
            if (result.error) return result;
            if (policy.plugin() && (policy.container.empty() || policy.signingIdentifier.empty()))
                return {EACCES_, true};
            // 24C69 requests local-file materialization and process telemetry.
            // The private volume has no dataless files or host telemetry sink.
            if (field<uint32_t>(input.data() + 0x80) == 0xc &&
                field<uint32_t>(input.data() + 0x98) == 6) {
                std::ranges::fill(input.subspan(0x80, 4), 0);
                std::ranges::fill(input.subspan(0x98, 4), 0);
            }
        }
        if (!unsupported && (attr.flags & ~supported)) unsupported = "flags";
        auto portLimit = input.subspan(abi::portSpaceHardLimitOffset, sizeof(uint32_t));
        if (!unsupported && !policy.replace) {
            state.portHardLimit = field<uint32_t>(portLimit.data());
            if (state.portHardLimit) {
                if (!canSetSystemSpawnPolicy()) return {EPERM_, true};
                std::ranges::fill(portLimit, 0);
                if (ports.trace) std::fprintf(stderr, " port-hard-limit=%u", state.portHardLimit);
            }
        }
        if (!unsupported && policy.processType == abi::appDefault) {
            if (!canSetSystemSpawnPolicy()) return {EPERM_, true};
            auto role = input.subspan(0x58, sizeof(uint32_t));
            auto requested = field<uint32_t>(role.data());
            if (policy.backgroundScene ? !abi::backgroundSceneRole(requested) :
                requested && requested != abi::uiFocal) return {ENOTSUP_, true};
            state.foregroundApplication = !policy.backgroundScene;
            if (!policy.systemApplication()) std::ranges::fill(role, 0);
        }
        // Type-3 SETEXEC from xpcproxy carries the app's role, thread
        // limit, jetsam and throttle fields even with processType == 0.
        if (!unsupported && policy.managedLaunch()) {
            auto result = abi::takeManagedLimits(input, policy, state.membership, state.portHardLimit, ports.trace);
            if (result == abi::LimitResult::invalid) return {EINVAL_, true};
            if (result == abi::LimitResult::unsupported) return {ENOTSUP_, true};
            // XNU only binds the identifier when ExclaveCore is present.
            // This machine has no exclave hardware. Validate the ABI regardless.
            if (conclave.size) {
                std::array<char, 128> id{};
                auto offset = input.size() - sizeof(uint64_t);
                if (conclave.size != id.size() || field<uint64_t>(input.data() + offset) != conclave.pointer)
                    return {EINVAL_, true};
                if (!copyIn(conclave.pointer, id.data(), id.size())) return {EFAULT_, true};
                if (std::ranges::find(id, '\0') == id.end()) return {ENAMETOOLONG_, true};
                std::ranges::fill(input.subspan(offset), 0);
            }
            // XNU sets the task limit independently of the optional ID.
            // xpcproxy may replace its image with just the scalar limit.
            // No ExclaveCore memory is allocated on this host.
            if (policy.systemService()) {
                auto limit = abi::takeConclaveLimit(input);
                if (limit && ports.trace) std::fprintf(stderr, " conclave-limit-mb=%u", limit);
            }
        } else if (conclave.size) {
            return {ENOTSUP_, true};
        }
        // This model uses matching real/effective IDs. XNU additionally
        // resets the advisory group list before adopting explicit credentials.
        if (attr.flags & abi::resetIds) {
            state.credentials.groupCount = 1;
            state.credentials.groups = {state.credentials.gid};
        }
        if (!unsupported && posixCred.size) {
            auto result = spawnCredentials(posixCred, input, (attr.flags & abi::setSession) != 0,
                                           policy.systemService() && personaBlock.size && !policy.replace, state);
            if (result.error) return result;
        }
        // launchd supplies both extensions for SpringBoard. Apply POSIX
        // credentials first, then the matching persona and its group list.
        if (!unsupported && personaBlock.size) {
            if (policy.replace) return {ENOTSUP_, true};
            if (auto result = spawnPersona(personaBlock, input, state, policy.systemApplication() || policy.systemExtension); result.error)
                return result;
            // spawnPersona already checked the IDs, group list and live persona.
            // Keep the original root identity as inheritance on the worker wire.
            if (state.posixCredentials && !state.credentials.uid) {
                if (!state.launchPersona) return {EPERM_, true};
                state.posixCredentials = 0;
                if (ports.trace) std::fprintf(stderr, " inherited-service-ids");
            }
        }
        if (!unsupported && !abi::defaultExtensions(input, policy)) {
            unsupported = "additional-attributes";
            if (ports.trace)
                for (size_t i = sizeof(abi::Attributes); i < input.size(); ++i)
                    if (input[i]) std::fprintf(stderr, " attr[%zx]=%x", i, unsigned(input[i]));
        }
        if (unsupported) {
            if (ports.trace) std::fprintf(stderr, " unsupported-spawn-policy=%s", unsupported);
            return {ENOTSUP_, true};
        }
        if ((attr.flags & abi::setGroup) && attr.group < 0) return {EINVAL_, true};
        if (attr.flags & abi::setGroup) {
            if (!attr.group) state.group = system_process::childIdentity;
            else if (uint32_t(attr.group) == groupId || children->liveGroup(attr.group, sessionId))
                state.group = uint32_t(attr.group);
            else return {EPERM_, true};
        }
        if (attr.flags & abi::setSession) {
            if (state.group == system_process::childIdentity) return {EPERM_, true};
            state.group = state.session = system_process::childIdentity;
        }
        if (attr.flags & abi::setSignalMask)
            state.signalMask = attr.signalMask & ~((1u << 8) | (1u << 16));
        // The guest has no inherited signal dispositions.
        suspended = (attr.flags & abi::startSuspended) != 0;
        closeUnlisted = (attr.flags & abi::closeUnlisted) != 0;
        return {0};
    }

    Result readSpawnPorts(spawn_abi::Block actions, std::vector<spawn_abi::PortAction>& requests) {
        using namespace idroid::darwin;
        spawn_abi::ActionHeader header{};
        if (actions.size < sizeof header) return {EINVAL_, true};
        if (!copyIn(actions.pointer, &header, sizeof header)) return {EFAULT_, true};
        if (header.count <= 0 || header.capacity < header.count ||
            actions.size != sizeof header + uint64_t(header.count) * sizeof(spawn_abi::PortAction))
            return {EINVAL_, true};
        if (header.count > 128) return {ENOTSUP_, true};
        requests.resize(header.count);
        if (!copyIn(actions.pointer + sizeof header, requests.data(), actions.size - sizeof header))
            return {EFAULT_, true};
        if (ports.trace) for (const auto& r : requests)
            std::fprintf(stderr, " spawn-port=%u/%x/%x/%x/%x/%u", r.type, r.mask, r.name, r.behavior,
                         r.flavor, r.which);
        return {0};
    }

    Result spawnFiles(spawn_abi::Block block, bool closeUnlisted, std::vector<BootDescriptor>& output,
                      Files::Transfer transfer) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        // An in-process system exec keeps the same VFS roots. A new
        // process has no directory in its startup block yet.
        if (!files.spawnAtDefaultDirectory() && (transfer != Files::Transfer::exec || !files.systemMode()))
            return {ENOTSUP_, true};
        auto table = files.spawnFiles(transfer);
        if (block.size) {
            abi::ActionHeader header{};
            if (block.size < sizeof header) return {EINVAL_, true};
            if (!copyIn(block.pointer, &header, sizeof header)) return {EFAULT_, true};
            if (header.count <= 0 || header.capacity < header.count ||
                block.size != sizeof header + uint64_t(header.count) * sizeof(abi::FileAction))
                return {EINVAL_, true};
            if (header.count > 128) return {ENOTSUP_, true};
            for (size_t i = 0; i < size_t(header.count); ++i) {
                abi::FileAction action{};
                const auto pointer = block.pointer + sizeof header + i * sizeof action;
                if (!copyIn(pointer, &action, sizeof action)) return {EFAULT_, true};
                if (ports.trace) std::fprintf(stderr, " spawn-action=%d/%d", action.kind, action.fd);
                if (auto result = applySpawnFileAction(table, action); result.error) return result;
            }
        }
        for (auto& [fd, file] : table) {
            if ((file.flags & O_CLOEXEC_) || (closeUnlisted && !file.explicitInherit)) continue;
            if (!file.synthetic || file.guarded || output.size() == maxBootDescriptors) return {ENOTSUP_, true};
            output.push_back({fd, file.flags & BootDescriptor::allowedFlags, file.console});
        }
        return {0};
    }

    Result applySpawnFileAction(std::map<uint32_t, Files::SpawnFile>& table,
                                       const spawn_abi::FileAction& action) {
        using namespace idroid::darwin;
        namespace abi = spawn_abi;
        const auto fd = uint32_t(action.fd);
        if (fd >= Files::spawnDescriptorLimit()) return {EBADF_, true};
        auto currentFile = table.find(fd);
        if (action.kind == abi::openFile) {
            if (fd >= files.limits().soft) return {EBADF_, true};
            auto& open = action.argument.open;
            auto end = std::find(std::begin(open.path), std::end(open.path), '\0');
            if (end == std::end(open.path)) return {ENAMETOOLONG_, true};
            std::string_view path(open.path, size_t(end - open.path));
            if (path != "/dev/null" && path != "/dev/console") return {ENOTSUP_, true};
            if (open.flags & ~(O_ACCMODE_ | O_NONBLOCK_ | O_NOCTTY_) || (open.flags & O_ACCMODE_) == O_ACCMODE_)
                return {ENOTSUP_, true};
            if (currentFile != table.end() && currentFile->second.guarded) return {EPERM_, true};
            table.insert_or_assign(fd, Files::SpawnFile{open.flags, uint8_t(path == "/dev/console" ? 2 : 0),
                                                       true, false, true});
            return {0};
        }
        if (action.kind != abi::closeFile && action.kind != abi::duplicateFile && action.kind != abi::inheritFile)
            return {ENOTSUP_, true};
        if (currentFile == table.end()) return {EBADF_, true};
        if (currentFile->second.guarded) return {EPERM_, true};
        if (action.kind == abi::closeFile) {
            table.erase(currentFile);
        } else if (action.kind == abi::inheritFile) {
            currentFile->second.flags &= ~O_CLOEXEC_;
            currentFile->second.explicitInherit = true;
        } else {
            const auto to = uint32_t(action.argument.destination);
            if (to != fd && to >= files.limits().soft) return {EBADF_, true};
            auto existing = table.find(to);
            if (existing != table.end() && existing->second.guarded) return {EPERM_, true};
            auto duplicate = currentFile->second;
            if (fd != to) duplicate.flags &= ~O_CLOEXEC_;
            duplicate.explicitInherit = true;
            table.insert_or_assign(to, duplicate);
        }
        return {0};
    }

    Result spawn(const Args& a) {
        using namespace idroid::darwin;
        if (files.inTccSandbox()) return {EPERM_, true};
        if (!children) return {ENOSYS_, true};
        if (credentials && !credentials->valid()) return {EPERM_, true};
        std::string path;
        if (auto result = copyPath(a[1], path); result.error) return result;
        system_process::Startup state{};
        state.parent = ports.selfPid;
        // A missing timestamp leaves the optional record absent without blocking spawn.
        if (!application && state.parent == 1) Sysctls::processRecord(*this, state.initInfo);
        state.parentUniqueId = uniqueInfo.unique;
        state.parentVersion = uint32_t(uniqueInfo.version);
        if (!application) state.display = ports.kernel.display;
        state.login = login;
        state.membership.ids = membership.ids;
        if (credentials) state.credentials = *credentials;
        state.group = groupId;
        state.session = sessionId;
        state.timeout = childTimeout;
        state.supervised = supervised;
        state.traceBootIpc = ports.traceBootIpc;
        state.clock = idroid::commpage::bootClock;
        state.instructions = childInstructions;
        state.interactive = childInteractive ? 1u : 0u;
        state.signalMask = threads[current].signalMask;
        spawn_abi::Descriptor desc{};
        bool closeUnlisted = false, suspended = false;
        spawn_abi::Policy policy;
        std::vector<uint32_t> watchPorts;
        std::optional<uint32_t> special;
        std::shared_ptr<SharedEntry> registered;
        if (a[2]) {
            if (!copyIn(a[2], &desc, sizeof desc)) return {EFAULT_, true};
            if (ports.trace) std::fprintf(stderr, " spawn-attr=%llu spawn-files=%llu",
                                          (unsigned long long)desc.attributes.size, (unsigned long long)desc.actions.size);
            if (!desc.attributes.valid() || !desc.actions.valid()) return {EINVAL_, true};
            auto actions = desc.extensions[0];
            if (!actions.valid() || (actions.size && !desc.attributes.size)) return {EINVAL_, true};
            auto groups = desc.extensions[2];
            auto personaBlock = desc.extensions[spawn_abi::Descriptor::personaIndex];
            auto posixCred = desc.extensions[spawn_abi::Descriptor::credentialsIndex];
            if (!groups.valid() || !posixCred.valid() || !personaBlock.valid() ||
                ((groups.size || posixCred.size || personaBlock.size) && !desc.attributes.size)) return {EINVAL_, true};
            if (ports.trace) std::fprintf(stderr, " spawn-ports=%llu spawn-groups=%llu",
                (unsigned long long)actions.size, (unsigned long long)groups.size);
            if (ports.trace) for (size_t i = 1; i < desc.extensions.size(); ++i)
                if (i != 2 && desc.extensions[i].size)
                    std::fprintf(stderr, " spawn-extension[%zu]=%llu", i, (unsigned long long)desc.extensions[i].size);
            auto conclave = desc.extensions[6];
            if (!conclave.valid() || (conclave.size && !desc.attributes.size)) return {EINVAL_, true};
            auto mac = desc.extensions[spawn_abi::Descriptor::macIndex];
            if (auto result = spawnAttributes(path, desc.attributes, actions, groups, mac, personaBlock, posixCred, conclave, state,
                                              closeUnlisted, suspended, policy); result.error) {
                if (ports.trace && policy.replace && actions.size) {
                    std::vector<spawn_abi::PortAction> requests;
                    readSpawnPorts(actions, requests);
                }
                return result;
            }
            if (actions.size) {
                if (application) return {ENOTSUP_, true};
                std::vector<spawn_abi::PortAction> requests;
                if (auto result = readSpawnPorts(actions, requests); result.error) return result;
                for (auto& action : requests) {
                    if (action.mask || action.behavior || action.flavor)
                        return {ENOTSUP_, true};
                    if (action.type == 0 && action.which == 4 && !special) {
                        if (action.name && !ports.hasBootstrapSend(action.name)) return {EINVAL_, true};
                        special = action.name;
                        continue;
                    }
                    if (action.which) return {ENOTSUP_, true};
                    if (action.type == 3) { // PSPA_IMP_WATCHPORTS, COPY_SEND
                        if (!ports.canWatch(action.name) ||
                            std::ranges::find(watchPorts, action.name) != watchPorts.end())
                            return {EINVAL_, true};
                        watchPorts.push_back(action.name);
                    } else if (action.type == 4 && !registered) { // PSPA_REGISTERED_PORTS, first slot only
                        registered = ports.registeredEntry(action.name);
                        if (!registered) return {ENOTSUP_, true};
                        if (ports.trace) std::fprintf(stderr, " spawn-registered-memory=%x", action.name);
                    } else return {ENOTSUP_, true};
                }
            }
            for (size_t i = 1; i < desc.extensions.size(); ++i) {
                if (i == spawn_abi::Descriptor::macIndex &&
                    (policy.systemApplication() || policy.proxyBundle() || policy.systemExtension))
                    continue;
                if (i == 2 || i == 6 || i == spawn_abi::Descriptor::personaIndex ||
                    i == spawn_abi::Descriptor::credentialsIndex) continue;
                auto extension = desc.extensions[i];
                if (!extension.valid()) return {EINVAL_, true};
                if (extension.size) {
                    if (ports.trace) std::fprintf(stderr, " unsupported-spawn-extension=%zu/%llu",
                                                  i, (unsigned long long)extension.size);
                    return {ENOTSUP_, true};
                }
            }
        }
        if (!policy.replace && a[0] && !accessible(a[0], sizeof(uint32_t), 2)) return {EFAULT_, true};
        std::vector<BootDescriptor> descriptors;
        if (auto result = spawnFiles(desc.actions, closeUnlisted, descriptors,
                                     policy.replace ? Files::Transfer::exec : Files::Transfer::spawn); result.error)
            return result;
        std::vector<std::string> args, env;
        size_t remaining = system_process::maxText - path.size() - 1;
        if (auto result = spawnStrings(a[3], args, remaining); result.error) return result;
        if (auto result = spawnStrings(a[4], env, remaining); result.error) return result;
        if (servicePolicy && !policy.replace && !policy.systemApplication() && canSetSystemSpawnPolicy()) {
            const auto decision = servicePolicy->check(path, args, env,
                [this](uint64_t address, void* data, size_t size) { return copyIn(address, data, size); },
                [&] { return ports.hasServiceDemand(watchPorts); });
            if ((decision.unresolved || decision.demand) && (ports.trace || system_process::bootMetrics()))
                std::fprintf(stderr, "\nservice-policy %s=%.*s\n", decision.demand ? "demand" : "unresolved",
                    int(decision.label.size()), decision.label.data());
            if (decision.removed || decision.deferred) {
                if (ports.trace || system_process::bootMetrics())
                    std::fprintf(stderr, "\nservice-policy label=%.*s removed=%d deferred=%u\n",
                        int(decision.label.size()), decision.label.data(), int(decision.removed), decision.deferred);
                // No PID, job entry, port transfer or worker for this request.
                // Cancellation applies to one activation. A later Mach request
                // can still launch a deferred job using its original rights.
                return {uint64_t(decision.removed ? ENOENT_ : ECANCELED_), true};
            }
        }
        if (policy.proxyBundle()) {
            if (!special || !*special || registered || suspended) return {ENOTSUP_, true};
            if (path.starts_with("/var/containers/Bundle/Application/")) path.insert(0, "/private");
            if (codesign::bundleUuid(path).empty()) return {EACCES_, true};
        }
        if (policy.systemApplication() || policy.proxyApplication()) {
            if (auto result = checkApplicationContainer(path, policy, env); result.error) return result;
        }
        if (policy.plugin()) {
            if (!system_process::preparePluginHome(env, policy.container,
                                                   ports.trace || system_process::bootMetrics(), path, systemData)) {
                if (ports.trace) std::fprintf(stderr, " plugin-home=mismatch");
                if (system_process::bootMetrics()) std::fprintf(stderr, " plugin-home=mismatch\n");
                return {EACCES_, true};
            }
            if (system_process::bootMetrics()) std::fprintf(stderr, " plugin-home=accepted\n");
            if (env.size() > system_process::maxStrings) return {7, true};
            size_t bytes = path.size() + 1;
            for (const auto& arg : args) bytes += arg.size() + 1;
            for (const auto& entry : env) bytes += entry.size() + 1;
            if (bytes > system_process::maxText) return {7, true};
        }
        if (policy.replace && args.empty()) return {EINVAL_, true};
        if (policy.replace && !policy.systemService() && !policy.proxyBundle()) {
            return replaceProcessImage({std::move(path), std::move(args), std::move(env),
                std::move(descriptors), state.signalMask, groupId, sessionId, login});
        }
        if (application) {
            for (std::string_view entry : env) {
                auto name = entry.substr(0, entry.find('='));
                if (name.starts_with("DYLD_") || name.starts_with("LD_") || name.starts_with("IUWP_") ||
                    name.starts_with("__XPC") || name == "HOME" || name == "TMPDIR" || name == "CFFIXED_USER_HOME")
                    return {EACCES_, true};
            }
        }
        // A port action supplying registered memory replaces that slot only.
        auto bootstrap = special.value_or(ports.kernel.bootstrapPort);
        if (policy.systemApplication() && (!bootstrap || registered || suspended)) return {ENOTSUP_, true};
        if (policy.replace) {
            if (registered || !watchPorts.empty() || ports.kernel.registered[1] || ports.kernel.registered[2] ||
                desc.extensions[2].size || desc.extensions[4].size) return {ENOTSUP_, true};
            Mounts::Exec next{};
            next.bootstrap = ports.inheritedSend(bootstrap);
            next.registered = ports.inheritedSend(ports.kernel.registered[0]);
            if ((bootstrap && !next.bootstrap) || (ports.kernel.registered[0] && !next.registered))
                return {ENOTSUP_, true};
            next.systemService = policy.systemService();
            if (policy.proxyBundle()) {
                next.proxyApplication = policy.proxyApplication();
                next.proxyWidget = policy.proxyWidget;
                next.nanoAllocator = state.nanoAllocator;
                next.appContainer = std::move(policy.container);
                next.appSigningId = std::move(policy.signingIdentifier);
            }
            next.path = std::move(path);
            next.args = std::move(args);
            next.env = std::move(env);
            next.files = std::move(descriptors);
            next.signalMask = state.signalMask;
            next.group = groupId;
            next.session = sessionId;
            next.login = login;
            next.credentials = *credentials;
            next.membership = state.membership;
            next.membership.roles = membership.roles;
            next.fileLimits = files.limits();
            next.creationMask = files.creationMask();
            next.throttleDisk = files.diskThrottled();
            next.cwd = files.currentDirectory();
            auto result = replaceImage(std::move(next));
            if (!result.error) exited = true;
            return result;
        }
        if (!application && !registered) {
            if (ports.kernel.registered[1] || ports.kernel.registered[2]) return {ENOTSUP_, true};
            state.registeredBootstrap = ports.kernel.registered[0] != 0;
        }
        state.fileLimits = files.limits();
        state.creationMask = files.creationMask();
        state.networkMode = application ? uint32_t(application->network) : uint32_t(network.mode);
        auto child = children->create(processRoot, systemData, path, state, args, env, descriptors,
                                      [&](BootAudit audit, bool proxy) {
                                          return ports.copyChildBootstrap(state.registeredBootstrap, bootstrap,
                                              special.has_value(), audit, proxy && canSetSystemSpawnPolicy());
                                      },
                                      [&](BootAudit audit) { return ports.markForeground(audit); },
                                      [&](BootAudit audit, HANDLE worker, const Mounts::Signing& signing,
                                          const system_process::Startup& target) {
                                          if (!ports.bindFileWorker(audit, worker)) return false;
                                          if (NotificationEndpoint::validIdentity(audit) && !signing.serviceProxy) {
                                              auto image = system_process::launchImage(worker, signing, audit,
                                                  target.launchPersona, target.group, target.session, path, target.credentials);
                                              if (!ports.seedLaunchImage(audit, image) && ports.trace)
                                                  std::fprintf(stderr, " launch-image-deferred=%u", audit.pid);
                                          }
                                          return true;
                                      },
                                      processTrust, application,
                                      suspended, !application && (state.registeredBootstrap || bootstrap),
                                      policy, ports.trace, registered, systemEnvironment);
        if (child.error) return child;
        const auto pid = uint32_t(child.value);
        for (auto name : watchPorts) ports.watch(name, pid);
        if (a[0]) memory.write(a[0], &pid, sizeof pid);
        return {0};
    }

    Result execve(const Args& a) {
        using namespace idroid::darwin;
        if (files.inTccSandbox()) return {EPERM_, true};
        if (!replaceImage || !credentials) return {ENOTSUP_, true};
        Mounts::Exec next{};
        if (auto read = copyPath(a[0], next.path); read.error) return read;
        size_t remaining = system_process::maxText - next.path.size() - 1;
        if (auto read = spawnStrings(a[1], next.args, remaining); read.error) return read;
        if (next.args.empty()) return {EINVAL_, true};
        if (auto read = spawnStrings(a[2], next.env, remaining); read.error) return read;
        if (auto result = spawnFiles({}, false, next.files, Files::Transfer::exec); result.error) return result;
        next.signalMask = threads[current].signalMask;
        next.group = groupId;
        next.session = sessionId;
        next.login = login;
        return replaceProcessImage(std::move(next));
    }

    Result replaceProcessImage(Mounts::Exec next) {
        auto surviving = ports.execPorts();
        if (!surviving) return {idroid::darwin::ENOTSUP_, true};
        next.keepBootstrap = surviving->bootstrap;
        next.registeredBootstrap = surviving->registeredBootstrap;
        next.keepRegisteredMemory = surviving->registeredMemory;
        next.credentials = *credentials;
        next.membership = membership;
        next.fileLimits = files.limits();
        next.creationMask = files.creationMask();
        next.throttleDisk = files.diskThrottled();
        next.cwd = files.currentDirectory();
        auto result = replaceImage(std::move(next));
        if (!result.error) exited = true;
        return result;
    }

    bool hasChild(uint32_t pid, uint32_t* execVersion) {
        return children && children->has(pid, execVersion);
    }
    std::shared_ptr<void> peerExitHandle(uint32_t pid) {
        if (!children || !ports.canWatchPeerExit(pid)) return {};
        return children->peerExitHandle(pid);
    }
    std::optional<int> childStatus(uint32_t pid, uint32_t* execVersion) {
        auto status = children ? children->status(pid, execVersion) : std::nullopt;
        if (status) ports.unwatch(pid);
        else if (children && execVersion && *execVersion && canSetSystemSpawnPolicy()) {
            // Register the committed identity before launchd receives NOTE_EXEC
            // and reports the PID to RunningBoard.
            children->observeProxyExec(pid, *execVersion, [&](BootAudit audit) {
                const bool granted = ports.markForeground(audit);
                if (ports.trace) std::fprintf(stderr, " foreground-exec=%u/%u granted=%d",
                                              audit.pid, audit.version, int(granted));
                return granted;
            });
        }
        return status;
    }
    Result signalChild(const Args& a, bool resume) {
        using namespace idroid::darwin;
        if (!children) return {ENOSYS_, true};
        return children->signal(uint32_t(a[0]), resume ? 19 : int32_t(a[1]));
    }

    Result procDirtyControl(uint32_t pid, uint32_t operation, uint32_t control) {
        using namespace idroid::darwin;
        using namespace proc_dirty;
        // XNU bsd/sys/proc_info.h and memorystatus_validate_track_flags.
        constexpr uint32_t track = 1, set = 2, get = 3, clear = 4;
        if (!credentials) return {ENOTSUP_, true};
        if (pid != ports.selfPid) {
            if (!children || !children->has(pid)) return {ESRCH_, true};
            return operation == get ? children->dirtyStatus(pid) : Result{ENOTSUP_, true};
        }
        if (operation == get)
            return {dirtyStatus ? std::atomic_ref(*dirtyStatus).load() & visible : 0u};
        if (!dirtyStatus) return {EPERM_, true};
        auto flags = std::atomic_ref(*dirtyStatus);
        constexpr uint32_t deferrals = defer | deferAlways;
        if (operation == track) {
            if (control & ~(tracked | allowsIdleExit | deferrals)) return {ENOTSUP_, true};
            const auto policy = control & deferrals;
            if (((control & allowsIdleExit) && !(control & tracked)) ||
                (policy && !(control & allowsIdleExit)) || policy == deferrals) return {EINVAL_, true};
            // Tracking alone is not an idle interval. Only allow an exit
            // after an explicit dirty-to-clean transition in the current image.
            auto next = flags.load() | (control & (tracked | allowsIdleExit));
            if (policy) next = (next & ~(deferrals << policyShift)) | (policy << policyShift);
            flags.store(next);
            if (jetsamSlot) jetsamSlot->publishActivity(ports.selfPid, next);
            if (idleExit) idleExit->store(idleExit->request, 0);
            return {0};
        }
        if (operation == clear) {
            if (!control || (control & ~deferrals)) return {EINVAL_, true};
            flags.fetch_and(~(deferrals << policyShift));
            if (idleExit) idleExit->store(idleExit->request, 0);
            return {0};
        }
        if (operation != set) return {ENOTSUP_, true};
        const auto prior = flags.load();
        if (!(prior & tracked)) return {EINVAL_, true};
        if (bool(prior & dirty) == bool(control)) return {EALREADY_, true};
        const auto next = control ? prior | dirty : prior & ~dirty;
        flags.store(next);
        if (jetsamSlot) jetsamSlot->publishActivity(ports.selfPid, next);
        if (idleExit) idleExit->transition(next, GetTickCount64());
        return {0};
    }

    Result memoryStatusControl(const Args& a) {
        using namespace idroid::darwin;
        using Slot = system_process::IdleExitSlot;
        constexpr uint32_t getPriorityList = 1;
        constexpr auto entrySize = sizeof(MemoryStatusPriority);
        const auto cmd = uint32_t(a[0]);
        if (children && children->idroidJetsamEnabled()) {
            if (cmd == 3) return {0}; // iDroid has no archived Jetsam snapshot.
            if (cmd == getPriorityList) {
                if (!credentials || ports.kernel.uid) return {EPERM_, true};
                const auto pid = uint32_t(a[1]);
                std::vector<MemoryStatusPriority> entries;
                auto result = children->priorityList(pid, entries);
                if (result.error) return result;
                if (pid && entries.empty()) return {ESRCH_, true};
                if (!a[3] || !a[4]) return {entries.size() * entrySize};
                const auto bytes = std::min<uint64_t>(entries.size(), a[4] / entrySize) * entrySize;
                if (bytes && !copyOut(a[3], entries.data(), bytes)) return {EFAULT_, true};
                return {bytes};
            }
            if (cmd == 7 || cmd == 8) {
                const auto pid = uint32_t(a[1]);
                if (!credentials || ports.kernel.uid || pid == 1) return {EPERM_, true};
                if (!pid || !a[3] || a[4] != sizeof(MemoryStatusLimits)) return {EINVAL_, true};
                if (pid != ports.selfPid && ports.selfPid != 1 && !ports.canManageSibling(pid))
                    return {EPERM_, true};
                MemoryStatusLimits limits{};
                if (cmd == 7 && !copyIn(a[3], &limits, sizeof limits)) return {EFAULT_, true};
                auto result = children->memoryLimits(pid, limits, cmd == 7);
                if (result.error) return result;
                if (cmd == 8 && !copyOut(a[3], &limits, sizeof limits)) return {EFAULT_, true};
                return {0};
            }
        }
        if (children && children->idleExitEnabled() && (cmd == 2 || (cmd >= 14 && cmd <= 17))) {
            const auto pid = uint32_t(a[1]);
            if (!pid) return {EINVAL_, true};
            if (!credentials || !ports.canManageSibling(pid)) return {EPERM_, true};
            auto slot = children->idleSlot(pid);
            if (!slot) return {ESRCH_, true};
            if (cmd == 17) {
                auto value = slot->load(slot->controller);
                if (value >> 32 != pid) return {ESRCH_, true};
                return {uint32_t(bool(value & Slot::managed))};
            }
            if (cmd == 2) {
                // SET_PRIORITY_PROPERTIES, PRIORITY_ASSERTION from RunningBoard.
                if (!a[2] && !children->idroidJetsamEnabled()) return {ENOSYS_, true};
                if (a[2] > 1 || !a[3] || a[4] != 16) return {EINVAL_, true};
                struct Properties { int32_t priority; uint32_t reserved; uint64_t data; } prop;
                if (!copyIn(a[3], &prop, sizeof prop)) return {EFAULT_, true};
                if (prop.priority < -2 || prop.priority > 210) return {EINVAL_, true};
                if (children->idroidJetsamEnabled())
                    return children->setPriority(pid, prop.priority, prop.data, a[2] != 0);
                const auto priority = prop.priority == -1 ? MemoryStatusPriority::defaultPriority :
                                      prop.priority <= 20 ? 0 : prop.priority;
                return slot->update(pid, Slot::assertion, uint32_t(priority), GetTickCount64()) ?
                    Result{0} : Result{EPERM_, true};
            }
            const auto mask = cmd == 16 ? Slot::managed : Slot::elevated;
            const bool enable = cmd == 16 ? a[2] != 0 : cmd == 14;
            return slot->update(pid, mask, enable ? mask : 0, GetTickCount64()) ?
                Result{0} : Result{ESRCH_, true};
        }
        if (uint32_t(a[0]) != getPriorityList) return {ENOSYS_, true};
        if (!credentials || ports.kernel.uid) return {EPERM_, true};
        const uint32_t pid = uint32_t(a[1]);
        if (!pid) return {ENOTSUP_, true}; // Requires a session-wide process table.
        if (a[4] > 65536) return {EINVAL_, true};
        if (!a[3]) return {entrySize};
        if (a[4] != entrySize) return {EINVAL_, true};

        std::optional<MemoryStatusPriority> info;
        if (pid == ports.selfPid) {
            const int32_t priority = pid == 1 ? MemoryStatusPriority::internalPriority :
                membership.jetsamPriority < 0 ? MemoryStatusPriority::defaultPriority : membership.jetsamPriority;
            info.emplace(MemoryStatusPriority{pid, priority});
            info->observe(dirtyStatus ? std::atomic_ref(*dirtyStatus).load() : 0u, false);
        } else if (children) {
            info = children->memoryStatusPriority(pid);
        }
        if (!info) return {ESRCH_, true};
        if (!copyOut(a[3], &*info, entrySize)) return {EFAULT_, true};
        if (ports.trace) std::fprintf(stderr, " memstat-priority=%d memstat-state=%x", info->priority, info->state);
        return {entrySize};
    }

    Result processStart(uint64_t& unixMicros) const {
        return system_process::processStart(GetCurrentProcess(), unixMicros);
    }

    std::string_view commandName() const {
        auto name = std::string_view(executablePath);
        if (auto slash = name.find_last_of("/\\"); slash != name.npos) name.remove_prefix(slash + 1);
        return name;
    }

    ProcShortInfo shortBsdInfo() const {
        constexpr uint32_t running = 2, lp64 = 0x10, sessionLeader = 0x20;
        const auto& state = ports.kernel;
        const uint32_t flags = lp64 | (sessionId == ports.selfPid ? sessionLeader : 0);
        const ProcCredentials uids{state.uid, state.gid, state.uid, state.gid, state.uid, state.gid};
        auto name = commandName();
        ProcShortInfo info{ports.selfPid, state.parentPid, groupId, running, {}, flags, uids};
        std::copy_n(name.begin(), std::min(name.size(), info.command.size() - 1), info.command.begin());
        return info;
    }

    Result describeBsd(ProcBsdInfo& info) const {
        uint64_t unixMicros;
        if (auto r = processStart(unixMicros); r.error) return r;
        const auto brief = shortBsdInfo();
        info.flags = brief.flags;
        info.status = brief.status;
        info.pid = brief.pid;
        info.parentPid = brief.parentPid;
        info.credentials = brief.credentials;
        info.command = brief.command;
        auto name = commandName();
        std::copy_n(name.begin(), std::min(name.size(), info.name.size() - 1), info.name.begin());
        info.fileCapacity = Files::descriptorLimit;
        info.group = groupId;
        info.ttyDevice = UINT32_MAX; // NODEV, since the guest has no controlling terminal.
        info.startSeconds = unixMicros / 1'000'000;
        info.startMicros = unixMicros % 1'000'000;
        return {0};
    }

    Result procBsdInfo(uint32_t flavor, uint64_t out, uint32_t capacity) {
        using namespace idroid::darwin;
        constexpr uint32_t shortFlavor = 13, withUnique = 18;
        const auto store = [&](const auto& info) -> Result {
            if (capacity < sizeof info) return {ENOMEM_, true};
            return copyOut(out, &info, sizeof info) ? Result{sizeof info} : Result{EFAULT_, true};
        };
        if (flavor == shortFlavor) return store(shortBsdInfo());
        if (capacity < (flavor == withUnique ? sizeof(ProcBsdWithUniqueInfo) : sizeof(ProcBsdInfo)))
            return {ENOMEM_, true};
        ProcBsdInfo info{};
        if (auto r = describeBsd(info); r.error) return r;
        if (flavor == withUnique) return store(ProcBsdWithUniqueInfo{info, uniqueInfo});
        return store(info);
    }

    Result procExitReason(uint32_t pid, uint64_t address, uint32_t size, bool basic) {
        using namespace idroid::darwin;
        using namespace system_process;
        const uint32_t length = basic ? sizeof(ExitReasonInfo) : sizeof(ExitReasonQuery);
        if (size < length) return {ENOMEM_, true};
        if (pid == ports.selfPid) return {EACCES_, true};
        if (!children || !children->has(pid)) return {ESRCH_, true};
        ExitReasonQuery query{};
        if (!basic && !copyIn(address, &query, sizeof query)) return {EFAULT_, true};
        const auto capacity = query.info.dataSize;
        Bytes data;
        if (auto result = children->exitReason(pid, query.info, data); result.error) return result;
        if (!basic) {
            if (!query.dataAddress || capacity < data.size()) return {ENOMEM_, true};
            if (!data.empty() && !copyOut(query.dataAddress, data.data(), data.size())) return {EFAULT_, true};
        }
        return copyOut(address, &query, length) ? Result{length} : Result{EFAULT_, true};
    }

    std::optional<Result> waitChild(const Args& a) {
        using namespace idroid::darwin;
        if (a[2] & ~1ull || a[3]) return Result{ENOTSUP_, true};
        if (!children) return Result{ECHILD_, true};
        auto reap = [&](uint32_t pid, int status, uint32_t execVersion) {
            if (a[1] && !copyOut(a[1], &status, sizeof status)) return false;
            work.childExited(pid, status, execVersion);
            ports.unwatch(pid);
            return true;
        };
        return children->wait(int32_t(a[0]), groupId, bool(a[2]), reap);
    }

    Result openFile(uint64_t addr, uint32_t flags, bool metadata = false,
                    int32_t dir = idroid::darwin::AT_FDCWD_, uint32_t mode = 0) {
        std::string path;
        auto read = copyPath(addr, path);
        if (read.error) return read;
        return openCopiedPath(path, flags, metadata, dir, mode);
    }

    Result openCopiedPath(const std::string& path, uint32_t flags, bool metadata,
                          int32_t dir, uint32_t mode) {
        auto result = files.open(path, flags, metadata, dir, files.creationMode(mode));
        if (manifestSamples && !metadata && !result.error && !manifestSamples->recordAndContinue(path))
            manifestSamples.reset();
        if (!result.error && (flags & idroid::darwin::O_TRUNC_))
            vnodes.fileChanged(files, result.value, VnodeWatch::attributed);
        return result;
    }

    Result changePath(Files::Change operation, uint64_t addr, int32_t dir = idroid::darwin::AT_FDCWD_,
                      uint32_t mode = 0) {
        std::string path;
        auto read = copyPath(addr, path);
        return read.error ? read : files.change(operation, path, dir, files.creationMode(mode));
    }

    Result renamePath(int32_t src, uint64_t from, int32_t dst, uint64_t to, uint32_t flags = 0) {
        std::string oldPath, newPath;
        auto first = copyPath(from, oldPath);
        if (first.error) return first;
        auto second = copyPath(to, newPath);
        if (second.error) return second;
        return files.rename(oldPath, src, newPath, dst, flags, measureRename && !flags ? &lastRename : nullptr);
    }

    Result fileStatus(uint64_t fd, idroid::darwin::stat64_& data, const BootAudit* subject = nullptr,
                      BootMemory::GroupAcl* acl = nullptr, Files::ExecuteProbe probe = Files::ExecuteProbe::required,
                      BootMemory::FinderInfo* finder = nullptr, BootMemory::ProtectionClass* protection = nullptr) {
        BootMemory::FileOwner key{};
        auto result = files.stat(fd, data, &key, probe);
        if (result.error || files.readOnlyMount(fd) || files.device(fd)) return result;
        // Untracked data files project the querying user's IDs. Explicit
        // shared ownership below always overrides this default.
        data.uid = subject ? subject->uid : ports.kernel.uid;
        data.gid = subject ? subject->gid : ports.kernel.gid;
        if (children && credentials && files.systemDataFile(fd)) {
            auto pool = children->sharedMemory();
            BootMemory::FileLock lock(*pool);
            if (!lock.owner) return {idroid::darwin::EAGAIN_, true};
            if (auto owner = pool->findOwner(key)) {
                data.uid = owner->uid;
                data.gid = owner->gid;
                auto birth = pool->identityFor(*owner, BootMemory::birthTime);
                if (birth && birth->present && birth->length == sizeof(data.birthtime))
                    std::memcpy(&data.birthtime, birth->bytes, sizeof(data.birthtime));
                if (acl) *acl = owner->acl;
                if (protection) *protection = owner->protection;
                if (finder) {
                    auto value = pool->identityFor(*owner, BootMemory::finderInfo);
                    if (value && value->present && value->length == finder->size())
                        std::memcpy(finder->data(), value->bytes, finder->size());
                }
                if (owner->hasMode()) data.mode = uint16_t((data.mode & ~0777u) | owner->privateMode);
            }
        }
        return result;
    }

    Result changeOwner(uint64_t source, uint32_t uid, uint32_t gid, bool byPath,
                       int32_t dir = idroid::darwin::AT_FDCWD_) {
        using namespace idroid::darwin;
        if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
        auto file = byPath ? openFile(source, 0, true, dir) : Result{source};
        if (file.error) return file;
        auto result = changeFileOwner(file.value, uid, gid);
        if (byPath) files.close(file.value);
        return result;
    }

    Result changeFileOwner(uint64_t fd, uint32_t uid, uint32_t gid) {
        using namespace idroid::darwin;
        BootMemory::FileOwner key{};
        stat64_ data{};
        auto result = files.stat(fd, data, &key);
        if (result.error) return result;
        if (files.readOnlyMount(fd)) return {EROFS_, true};
        if (!files.sandboxAllowsWrite(fd)) return {EACCES_, true};
        if (!files.systemDataFile(fd)) return {ENOTSUP_, true};
        if (uid == UINT32_MAX && gid == UINT32_MAX) return {0};
        auto pool = children->sharedMemory();
        BootMemory::FileLock lock(*pool);
        if (!lock.owner) return {EAGAIN_, true};
        auto owner = pool->findOwner(key);
        // The caller-relative fallback for unregistered files is not proof
        // of ownership. Only root may create the first record.
        if (credentials->uid) {
            auto groups = std::span(credentials->groups).first(credentials->groupCount);
            if (!owner || owner->uid != credentials->uid || (uid != UINT32_MAX && uid != owner->uid) ||
                (gid != UINT32_MAX && gid != owner->gid && std::ranges::find(groups, gid) == groups.end()))
                return {EPERM_, true};
        }
        if (!owner) {
            if (!files.reserveOwnerLocked()) return {ENOSPC_, true};
            owner = pool->insertOwner(key);
            if (!owner) return {ENOSPC_, true};
            owner->uid = credentials->uid;
            owner->gid = credentials->gid;
        }
        if (uid != UINT32_MAX) owner->uid = uid;
        if (gid != UINT32_MAX) owner->gid = gid;
        files.persistDataIdentityLocked(true);
        return {0};
    }

    template<bool pooled>
    Result storedAttribute(uint64_t fd, unsigned index, const Args& a, bool set, bool remove) {
        using namespace idroid::darwin;
        if (files.readOnlyMount(fd)) return {uint32_t(set || remove ? EROFS_ : ENOTSUP_), true};
        if (!files.systemDataFile(fd)) return {ENOTSUP_, true};
        if ((set || remove) && !files.sandboxAllowsWrite(fd)) return {EACCES_, true};
        BootMemory::FileOwner key{};
        stat64_ data{};
        auto result = files.stat(fd, data, &key);
        if (result.error) return result;
        if constexpr (pooled) {
            if (index < BootMemory::identityKeys && (data.mode & 0170000) != 0040000) return {uint32_t(set || remove ? ENOTSUP_ : ENOATTR_), true};
            if (index == BootMemory::cloudDatabaseUUID) {
                if ((data.mode & 0170000) != 0100000) return {uint32_t(set || remove ? ENOTSUP_ : ENOATTR_), true};
                if (set && a[3] != BootMemory::databaseUUIDBytes) return {EINVAL_, true};
            }
            if (index >= BootMemory::snapshotBase) {
                if ((data.mode & 0170000) != 0100000) return {uint32_t(set || remove ? ENOTSUP_ : ENOATTR_), true};
                if (set && !BootMemory::validSnapshotLength(index, a[3])) return {EINVAL_, true};
            }
        }
        using Value = std::conditional_t<pooled, BootMemory::ContainerIdentity, BootMemory::FileOwner::Attribute>;
        Value value{};
        if (set) {
            if (a[3] > sizeof value.bytes) return {ENOTSUP_, true};
            if (a[3] && !copyIn(a[2], value.bytes, a[3])) return {EFAULT_, true};
            value.present = true;
            value.length = decltype(value.length)(a[3]);
        }
        {
            auto pool = children->sharedMemory();
            BootMemory::FileLock lock(*pool);
            if (!lock.owner) return {EAGAIN_, true};
            auto owner = pool->findOwner(key);
            // The default uid reported by stat is caller-relative. Do not
            // infer ownership from it or publish metadata on behalf of it.
            if (credentials->uid && (!owner || owner->uid != credentials->uid)) return {EACCES_, true};
            auto attribute = [&](bool create) -> Value* {
                if constexpr (pooled) return pool->identityFor(*owner, index, create);
                else return &owner->backup[index];
            };
            // Never create an ownership record as a side effect of pooled metadata.
            if (pooled && !owner && set) return {EACCES_, true};
            auto existing = owner ? attribute(false) : nullptr;
            bool present = existing && existing->present;
            if constexpr (pooled) {
                // An empty FinderInfo field clears the metadata, including its pool slot.
                if (set && index == BootMemory::finderInfo &&
                    std::all_of(value.bytes, value.bytes + value.length, [](uint8_t b) { return b == 0; })) {
                    if (!present) return {0};
                    set = false;
                    remove = true;
                }
            }
            if (!present && (!set || (a[5] & 4))) return {ENOATTR_, true};
            if (present && set && (a[5] & 2)) return {EEXIST_, true};
            if (!owner) {
                if (!files.reserveOwnerLocked()) return {ENOSPC_, true};
                owner = pool->insertOwner(key);
                if (!owner) return {ENOSPC_, true};
                owner->uid = credentials->uid;
                owner->gid = credentials->gid;
            }
            if (set) {
                auto destination = attribute(true);
                if (!destination) return {ENOSPC_, true};
                *destination = value;
                files.persistDataIdentityLocked(true);
            } else if (remove) {
                if constexpr (pooled) pool->removeIdentity(*owner, index);
                else *existing = {};
                files.persistDataIdentityLocked(true);
            } else value = *existing;
        }
        if (set || remove) {
            vnodes.fileChanged(files, fd, VnodeWatch::attributed);
            return {0};
        }
        if (a[2] && a[3]) {
            if (a[3] < value.length) return {ERANGE_, true};
            if (value.length && !copyOut(a[2], value.bytes, value.length)) return {EFAULT_, true};
        }
        return {value.length};
    }

    static constexpr std::string_view identityKeys[] = {
        "com.apple.containermanager.identity", "com.apple.containermanager.identifier",
        "com.apple.containermanager.schema-version", "com.apple.containermanager.instance-uuid",
        "com.apple.containermanager.uuid"};
    static_assert(std::size(identityKeys) == BootMemory::identityKeys);
    static constexpr std::string_view posterKeys[] = {
        "com.apple.posterboard.cache.epoch", "com.apple.posterboard.cache.osversion",
        "com.apple.posterboard.cache.schemaversion"};
    // On-disk indices are append-only. ChronoKit attaches these to the
    // archive before moving it out of its temporary directory.
    static constexpr std::string_view chronoKeys[] = {
        "com.apple.chrono.icon-sha256", "com.apple.chrono.icon-version",
        "ArchiveFilePromise_ReloadDate", "ArchiveFilePromise_NeedsFileProtectionUpgrade",
        "WidgetCacheManager_BuildVersion", "WidgetCacheManager_RequiresReload",
        "WidgetCacheManager_RemovedFromStore", "WidgetCacheManager_Version",
        "WidgetCacheManager_DeveloperError", "WidgetCacheManager_SHA256Hash"};
    static_assert(BootMemory::identityKeys + std::size(posterKeys) == BootMemory::chronoBase);
    static_assert(BootMemory::chronoBase + std::size(chronoKeys) == BootMemory::cloudDatabaseUUID);
    static constexpr std::string_view snapshotKeys[] = {
        "kPaperboardIOSurfaceInterfaceOrientationPropertiesKey",
        "kPaperboardIOSurfaceDeviceOrientationPropertiesKey",
        "kPaperboardIOSurfaceDeviceScalePropertiesKey",
        "kPaperboardIOSurfaceSnapshotVersionPropertiesKey"};
    static_assert(std::size(snapshotKeys) == BootMemory::snapshotBytes.size());
    static constexpr std::string_view backupKeys[] = {"com.apple.metadata:com_apple_backup_excludeItem", "com.apple.MobileBackup"};
    static constexpr std::string_view databaseKey = "CKSQLiteDatabaseUUID";

    Result listAttributes(const Args& a, bool byPath) {
        using namespace idroid::darwin;
        constexpr uint32_t noFollow = 1, showCompression = 0x20;
        if (uint32_t(a[3]) & ~(showCompression | (byPath ? noFollow : 0))) return {EINVAL_, true};
        auto file = byPath ? openFile(a[0], a[3] & noFollow ? O_NOFOLLOW_ : 0, true) : Result{a[0]};
        if (file.error) return file;
        std::string names;
        auto result = attributeNames(file.value, names);
        if (byPath) files.close(file.value);
        if (result.error) return result;
        if (a[1] && a[2] && !names.empty()) {
            if (a[2] < names.size()) return {ERANGE_, true};
            if (!copyOut(a[1], names.data(), names.size())) return {EFAULT_, true};
        }
        return {names.size()};
    }

    Result attributeNames(uint64_t fd, std::string& names) {
        using namespace idroid::darwin;
        if (auto valid = files.validateExtendedAttributeFile(fd); valid.error) return valid;
        // Only guest metadata can be enumerated. Never expose NT streams.
        if (!children || !credentials || !files.systemDataFile(fd)) return {0};
        BootMemory::FileOwner key{};
        stat64_ data{};
        if (auto result = files.stat(fd, data, &key); result.error) return result;
        auto pool = children->sharedMemory();
        BootMemory::FileLock lock(*pool);
        if (!lock.owner) return {EAGAIN_, true};
        auto owner = pool->findOwner(key);
        if (!owner || (credentials->uid && credentials->uid != owner->uid)) return {0};
        auto add = [&](std::string_view name) {
            names.append(name);
            names.push_back(0);
        };
        auto append = [&](unsigned first, std::span<const std::string_view> keys) {
            for (auto name : keys) {
                auto value = pool->identityFor(*owner, first++);
                if (value && value->present) add(name);
            }
        };
        if (processSigning && system_process::containerManager(executablePath, *processSigning, *credentials))
            append(0, identityKeys);
        append(BootMemory::identityKeys, posterKeys);
        append(BootMemory::chronoBase, chronoKeys);
        append(BootMemory::cloudDatabaseUUID, {&databaseKey, 1});
        append(BootMemory::snapshotBase, snapshotKeys);
        for (unsigned i = 0; i < std::size(backupKeys); ++i)
            if (owner->backup[i].present) add(backupKeys[i]);
        return {0};
    }

    Result extendedAttribute(const Args& a, bool byPath, bool set, bool remove) {
        using namespace idroid::darwin;
        const bool system = children && credentials && files.systemMode();
        if (!system && (byPath || set || remove)) return {ENOSYS_, true};
        constexpr uint32_t noFollow = 1, create = 2, replace = 4, showCompression = 0x20;
        const bool getting = !set && !remove;
        auto flags = uint32_t(remove ? a[2] : a[5]);
        if ((!remove && uint32_t(a[4])) ||
            (flags & ~((byPath ? noFollow : 0) | (set ? create | replace : 0) | (getting ? showCompression : 0))) ||
            ((flags & create) && (flags & replace))) return {EINVAL_, true};
        std::string name;
        auto read = copyPath(a[1], name, 128, false);
        if (read.error) return read;
        if (name.empty()) return {EINVAL_, true};
        if (ports.trace) {
            auto label = name;
            for (auto& c : label) if (static_cast<unsigned char>(c) < 32 || c == 127) c = '?';
            std::fprintf(stderr, " xattr=%s", label.c_str());
        }
        if (!byPath) {
            if (auto valid = files.validateExtendedAttributeFile(a[0]); valid.error) return valid;
        }
        const auto key = std::find(std::begin(identityKeys), std::end(identityKeys), name);
        const bool identity = key != std::end(identityKeys);
        const bool backup = name == backupKeys[0] || name == backupKeys[1];
        const bool database = name == databaseKey;
        const auto poster = std::find(std::begin(posterKeys), std::end(posterKeys), name);
        const auto chrono = std::find(std::begin(chronoKeys), std::end(chronoKeys), name);
        const auto snapshot = std::find(std::begin(snapshotKeys), std::end(snapshotKeys), name);
        const bool surface = snapshot != std::end(snapshotKeys);
        const bool widget = chrono != std::end(chronoKeys);
        const bool cache = database || widget || poster != std::end(posterKeys);
        if (!getting && !backup && !identity && !cache && !surface) return {ENOTSUP_, true};
        // The renderer tags the source ATX. SpringBoard then copies and
        // retags its own runtime snapshot. Keep PosterBoard cache keys separate.
        if (surface && !getting) {
            using system_process::PosterDirectory;
            if (credentials->uid != 501 || !processSigning || processSigning->serviceProxy)
                return {EACCES_, true};
            if (!PosterDirectory::snapshotIssuer(executablePath, *processSigning)) {
                auto provider = PosterDirectory::provider(executablePath, *processSigning);
                if (!provider || !PosterDirectory::snapshotProvider(*provider)) return {EACCES_, true};
            }
        }
        if (cache && !getting && (!processSigning || !(processSigning->flags & codesign::bootStatusPlatform) ||
            executablePath != (database ? "/System/Library/PrivateFrameworks/CloudKitDaemon.framework/Support/cloudd" :
                               widget ? "/System/Library/PrivateFrameworks/ChronoCore.framework/Support/chronod" :
                                        "/Applications/PosterBoard.app/PosterBoard"))) return {EACCES_, true};
        if (identity && system) {
            if (!processSigning || !system_process::containerManager(executablePath, *processSigning, *credentials))
                return {uint32_t(getting ? ENOATTR_ : EACCES_), true};
        }
        auto fd = byPath ? openFile(a[0], flags & noFollow ? O_NOFOLLOW_ : 0, true) : Result{a[0]};
        if (fd.error) return fd;
        Result result{ENOATTR_, true};
        if (system && identity) result = storedAttribute<true>(fd.value, unsigned(key - identityKeys), a, set, remove);
        if (system && surface)
            result = storedAttribute<true>(fd.value, BootMemory::snapshotBase + unsigned(snapshot - snapshotKeys),
                                           a, set, remove);
        if (system && cache) {
            const unsigned index = database ? BootMemory::cloudDatabaseUUID :
                                   widget ? BootMemory::chronoBase + unsigned(chrono - chronoKeys) :
                                            BootMemory::identityKeys + unsigned(poster - posterKeys);
            result = storedAttribute<true>(fd.value, index, a, set, remove);
        }
        if (system && backup)
            result = storedAttribute<false>(fd.value, name == backupKeys[1], a, set, remove);
        if (byPath) files.close(fd.value);
        return result;
    }

    Result statFile(uint64_t source, uint64_t buffer, bool byPath, int32_t dir = idroid::darwin::AT_FDCWD_,
                    bool noFollow = false, BootMemory::GroupAcl* acl = nullptr) {
        Result file{source};
        if (byPath && noFollow && files.hasSystemData()) {
            std::string path;
            if (auto result = copyPath(source, path); result.error) return result;
            idroid::darwin::stat64_ link{};
            if (!files.aliasStatus(path, dir, link).empty() || files.timezoneLinkStatus(path, link))
                return copyOut(buffer, &link, sizeof link) ? Result{0} : Result{idroid::darwin::EFAULT_, true};
            // Resolve the same guest bytes inspected for a virtual link.
            file = openCopiedPath(path, 0, true, dir, 0);
        } else if (byPath) {
            file = openFile(source, 0, true, dir);
        }
        if (file.error) return file;
        idroid::darwin::stat64_ data{};
        auto result = fileStatus(file.value, data, nullptr, acl);
        if (byPath) files.close(file.value);
        if (result.error) return result;
        if (!copyOut(buffer, &data, sizeof data)) return {idroid::darwin::EFAULT_, true};
        return {0};
    }

    struct Attributes {
        uint16_t count, reserved;
        uint32_t common, volume, directory, file, fork;
    };
    static_assert(sizeof(Attributes) == 24);
    static constexpr uint32_t finderInfoBit = 0x4000; // ATTR_CMN_FNDRINFO

    Result setAttributes(const Args& a, bool byPath) {
        using namespace idroid::darwin;
        Attributes attrs{};
        if (!copyIn(a[1], &attrs, sizeof attrs)) return {EFAULT_, true};
        if (ports.trace) std::fprintf(stderr, " attrs=%x/%x/%x/%x/%x", attrs.common, attrs.volume,
                                      attrs.directory, attrs.file, attrs.fork);
        if (attrs.count != 5 || attrs.reserved) return {EINVAL_, true};
        constexpr uint32_t replacement = 0x200 | 0x20000; // CRTIME and ACCESSMASK
        if ((attrs.common & ~finderInfoBit) == replacement && !attrs.volume && !attrs.directory &&
            !attrs.file && !attrs.fork && !(a[4] & ~(byPath ? uint64_t(1) : uint64_t(0)))) {
            timespec_ birth{};
            BootMemory::FinderInfo finder{};
            bool hasFinder = attrs.common & finderInfoBit;
            uint32_t mode = 0;
            size_t offset = sizeof birth + (hasFinder ? finder.size() : 0);
            if (a[3] < offset + sizeof mode) return {EINVAL_, true};
            if (!copyIn(a[2], &birth, sizeof birth) ||
                (hasFinder && !copyIn(a[2] + sizeof birth, finder.data(), finder.size())) ||
                !copyIn(a[2] + offset, &mode, sizeof mode)) return {EFAULT_, true};
            auto fd = byPath ? openFile(a[0], a[4] ? O_NOFOLLOW_ : 0, true) : Result{a[0]};
            if (fd.error) return fd;
            auto result = children && credentials && files.hasSystemData()
                ? files.setDataMode(fd.value, mode, &birth, hasFinder ? &finder : nullptr)
                : hasFinder ? Result{ENOTSUP_, true} : files.setStandaloneBirthTime(fd.value, mode, birth);
            if (!result.error) vnodes.fileChanged(files, fd.value, VnodeWatch::attributed);
            if (byPath) files.close(fd.value);
            return result;
        }
        if (!children || !credentials || !files.hasSystemData()) return {ENOSYS_, true};
        // Reject mixed updates before changing any field. Foundation passes
        // 36 bytes for the 32-byte field, with no record length prefix.
        if (attrs.common != finderInfoBit || attrs.volume || attrs.directory || attrs.file || attrs.fork ||
            (a[4] & ~(byPath ? uint64_t(1) : uint64_t(0)))) return {ENOTSUP_, true};
        if (a[3] < sizeof(BootMemory::FinderInfo)) return {EINVAL_, true};
        if (!byPath) {
            if (auto valid = files.validateExtendedAttributeFile(a[0]); valid.error) return valid;
        }
        auto fd = byPath ? openFile(a[0], a[4] ? O_NOFOLLOW_ : 0, true) : Result{a[0]};
        if (fd.error) return fd;
        Args field{fd.value, 0, a[2], sizeof(BootMemory::FinderInfo)};
        auto result = storedAttribute<true>(fd.value, BootMemory::finderInfo, field, true, false);
        if (byPath) files.close(fd.value);
        return result;
    }

    // Common path attributes, following iDroid kernel/bsd_fs.cpp do_getattrlist.
    // Darwin packs fields on 4-byte boundaries. Each attrreference_t is
    // relative to itself and points past all requested fixed fields.
    Result pathAttributes(uint64_t path, uint64_t list, uint64_t dest, uint64_t size, uint64_t options,
                          bool bulk = false) {
        using namespace idroid::darwin;
        constexpr uint32_t name = 1, device = 2, fsid = 4, type = 8, object = 0x20;
        constexpr uint32_t created = 0x200, modified = 0x400, changed = 0x800, accessed = 0x1000;
        constexpr uint32_t owner = 0x8000, group = 0x10000, mode = 0x20000, flags = 0x40000;
        constexpr uint32_t userAccess = 0x00200000;
        constexpr uint32_t fileID = 0x02000000;
        constexpr uint32_t fullPath = 0x08000000, dataProtect = 0x40000000, returned = 0x80000000;
        constexpr uint32_t links = 1, mountStatus = 4; // ATTR_DIR_MOUNTSTATUS
        constexpr uint32_t totalSize = 2, allocSize = 4, ioBlockSize = 8, deviceType = 0x20;
        constexpr uint32_t dataLength = 0x200, dataAllocSize = 0x400;
        constexpr uint32_t knownFile = links | totalSize | allocSize | ioBlockSize | deviceType |
                                       dataLength | dataAllocSize;
        constexpr uint32_t known = name | device | fsid | type | object | created | modified | changed |
                                   accessed | owner | group | mode | flags | userAccess | fileID | fullPath | dataProtect | returned;
        constexpr uint64_t noFollow = 1, reportFullSize = 4, packInvalid = 8, extended = 0x20;
        Attributes attrs{};
        if (!copyIn(list, &attrs, sizeof attrs)) return {EFAULT_, true};
        if (attrs.count != 5) return {EINVAL_, true};
        if (ports.trace)
            std::fprintf(stderr, " attrs=%x/%x/%x/%x/%x", attrs.common, attrs.volume,
                         attrs.directory, attrs.file, attrs.fork);
        if (bulk && (attrs.common & (name | returned)) != (name | returned)) return {EINVAL_, true};
        // System mounts have no firmlinks. The opened file already identifies
        // the underlying guest volume requested by FSOPT_RETURN_REALDEV.
        constexpr uint64_t realDevice = 0x200;
        if (options & ~(noFollow | reportFullSize | packInvalid | extended |
                        (attrs.volume ? realDevice : 0))) return {ENOTSUP_, true};
        auto copyRecord = [&](uint32_t* words, size_t count) -> Result {
            auto length = std::min<uint64_t>(size, count * 4);
            if (length < sizeof(uint32_t)) return {0};
            words[0] = uint32_t(options & reportFullSize ? count * 4 : length);
            return copyOut(dest, words, length) ? Result{0} : Result{EFAULT_, true};
        };
        if (attrs.volume) {
            constexpr uint32_t fsType = 1, mountPoint = 0x1000, volName = 0x2000;
            constexpr uint32_t mountFlags = 0x4000, mountedDevice = 0x8000;
            constexpr uint32_t capabilities = 0x20000, uuid = 0x40000, mountExtFlags = 0x80000;
            constexpr uint32_t fsTypeName = 0x100000, fsSubtype = 0x200000, volOwner = 0x400000;
            constexpr uint32_t attributes = 0x40000000, volume = 0x80000000;
            constexpr uint32_t supported = fsType | mountPoint | mountFlags | mountedDevice | capabilities |
                                           mountExtFlags | fsTypeName | fsSubtype | volOwner | attributes;
            if (bulk || !files.hasSystemData() || attrs.directory || attrs.file || attrs.fork ||
                !(attrs.volume & volume) || (attrs.volume & ~(volume | supported | volName | uuid)) ||
                (attrs.common & ~(returned | created | fsid))) return {ENOTSUP_, true};
            if (!(attrs.common & returned) &&
                ((options & packInvalid) || (attrs.common & created) || (attrs.volume & (volName | uuid))))
                return {EINVAL_, true};

            // Use the same opened object and mount checks as statfs64, including
            // for a path below the volume root. Never export host identifiers.
            std::string requested;
            auto read = copyPath(path, requested);
            if (read.error) return read;
            auto fd = files.openVolumePath(requested, options & noFollow);
            if (fd.error) return fd;
            VolumeInfo info{};
            auto status = files.volume(fd.value, ports.kernel.uid, info);
            files.close(fd.value);
            if (status.error) return status;
            std::string_view mount(info.f_mntonname);
            if (mount != "/" && mount != Mounts::systemDataRoot) return {ENOTSUP_, true};

            // XNU getvolattrlist. The projection has no volume creation time,
            // name or UUID. PACK_INVAL reserves those slots with validity clear.
            constexpr size_t fixedWords = 1 + 5 + 2 + 4 + 1 + 2 + 2 + 1 + 2 + 8 + 4 + 1 + 10 + 2 + 1 + 1;
            constexpr size_t stringWords = 2 * ((Mounts::systemDataRoot.size() + 4) / 4) + 1 +
                                           sizeof(info.f_fstypename) / 4;
            std::array<uint32_t, fixedWords + stringWords> words{};
            size_t next = 1;
            if (attrs.common & returned) {
                words[next] = attrs.common & (returned | fsid);
                words[next + 1] = attrs.volume & supported; // ATTR_VOL_INFO only selects the volume
                next += 5;
            }
            bool fixed = options & packInvalid;
            if (attrs.common & fsid) {
                words[next++] = info.f_fsid[0];
                words[next++] = info.f_fsid[1];
            }
            if (fixed && (attrs.common & created)) next += 4;
            if (attrs.volume & fsType) words[next++] = info.f_type;
            size_t mountRef = next;
            if (attrs.volume & mountPoint) next += 2;
            size_t nameRef = next;
            if (fixed && (attrs.volume & volName)) next += 2;
            if (attrs.volume & mountFlags) words[next++] = info.f_flags;
            size_t deviceRef = next;
            if (attrs.volume & mountedDevice) next += 2;
            if (attrs.volume & capabilities) {
                // capabilities[4], valid[4]. Only claim VOL_CAP_INT_ATTRLIST.
                words[next + 1] = words[next + 5] = 2;
                next += 8;
            }
            if (fixed && (attrs.volume & uuid)) next += 4;
            if (attrs.volume & mountExtFlags) words[next++] = info.f_flags_ext;
            if (attrs.volume & attributes) {
                // validattr and nativeattr. These attributes are VFS projections.
                words[next] = known;
                // Foundation probes "/" once for both APFS mounts. Sealed
                // files have an empty FinderInfo field and remain read-only.
                if (children && credentials) words[next] |= finderInfoBit;
                words[next + 1] = supported;
                words[next + 2] = links | mountStatus;
                words[next + 3] = knownFile;
                next += 10;
            }
            size_t typeRef = next;
            if (attrs.volume & fsTypeName) next += 2;
            if (attrs.volume & fsSubtype) words[next++] = info.f_fssubtype;
            if (attrs.volume & volOwner) words[next++] = info.f_owner;

            // attrreference_t offsets are relative to their own slots. Both
            // guest mount strings in statfs64 use the canonical guest path.
            auto putString = [&](size_t ref, std::string_view value) {
                words[ref] = uint32_t((next - ref) * 4);
                words[ref + 1] = uint32_t(value.size() + 1);
                if (!value.empty()) std::memcpy(words.data() + next, value.data(), value.size());
                next += (value.size() + 4) / 4;
            };
            if (attrs.volume & mountPoint) putString(mountRef, mount);
            if (fixed && (attrs.volume & volName)) putString(nameRef, {});
            if (attrs.volume & mountedDevice) putString(deviceRef, mount);
            if (attrs.volume & fsTypeName) putString(typeRef, info.f_fstypename);
            return copyRecord(words.data(), next);
        }
        // With RETURNED_ATTRS, omit unsupported fields unless their fixed
        // slots were explicitly requested. No unsupported bit is reported.
        if ((attrs.common & returned) && !(options & packInvalid)) {
            attrs.common &= known | finderInfoBit;
            attrs.directory &= links | mountStatus;
            attrs.file &= knownFile;
            attrs.fork = 0;
        }
        if ((attrs.common & ~(known | finderInfoBit)) || (attrs.directory & ~(links | mountStatus)) ||
            (attrs.file & ~knownFile) || attrs.fork) return {ENOTSUP_, true};

        // Only mode and userAccess consume execute bits. Identity-only
        // requests on sealed files need neither timestamps nor file sizes.
        // Data files still go through fileStatus for ownership and ACLs.
        const auto probe = (attrs.common & (mode | userAccess)) ?
            Files::ExecuteProbe::required : Files::ExecuteProbe::unusedByAttributes;
        constexpr uint32_t identityFields = name | device | fsid | type | object | fileID | fullPath | returned;
        const bool identityOnly = !(attrs.common & ~identityFields) && !attrs.directory && !attrs.file;
        auto pack = [&](std::string_view requested, int32_t dir, size_t used) -> Result {
            stat64_ info{};
            BootMemory::FinderInfo finder{};
            auto protection = BootMemory::classD;
            const auto alias = !bulk && (options & noFollow) ? files.aliasStatus(requested, dir, info)
                                                            : std::string_view{};
            // All mounts reject reparse points, including in parent components.
            Result fd{};
            if (alias.empty()) {
                fd = files.open(requested, 0, true, dir);
                if (fd.error) return fd;
                if (!identityOnly || !files.readOnlyAttributeIdentity(fd.value, info)) {
                    auto result = fileStatus(fd.value, info, nullptr, nullptr, probe,
                                             attrs.common & finderInfoBit ? &finder : nullptr, &protection);
                    if (result.error) {
                        files.close(fd.value);
                        return result;
                    }
                }
            }
            const bool hasFinder = (attrs.common & finderInfoBit) && alias.empty() && children &&
                                   credentials && files.hasSystemData() && !files.device(fd.value) &&
                                   (files.readOnlyMount(fd.value) || files.systemDataFile(fd.value));
            if ((attrs.common & finderInfoBit) && !hasFinder && !(attrs.common & returned)) {
                if (alias.empty()) files.close(fd.value);
                return {ENOTSUP_, true};
            }
            const bool directory = (info.mode & 0170000) == 0040000;
            const uint32_t dirBits = directory ? attrs.directory : 0;
            const uint32_t fileBits = directory ? 0 : attrs.file;
            constexpr size_t fixedWords = 1 + 5 + 2 + 1 + 2 + 1 + 2 + 4 * 4 + 8 + 4 + 1 + 2 + 2 + 1 + 2 + 11;
            std::array<uint32_t, fixedWords + 2 * ((idroid::path::kMax + 3) / 4) + 1> words{};
            size_t next = 1;
            if (attrs.common & returned) {
                words[next] = hasFinder ? attrs.common : attrs.common & ~finderInfoBit;
                words[next + 2] = dirBits;
                words[next + 3] = fileBits;
                next += 5;
            }
            size_t nameRef = next;
            if (attrs.common & name) next += 2;
            if (attrs.common & device) words[next++] = uint32_t(info.dev);
            if (attrs.common & fsid) {
                words[next++] = uint32_t(info.dev);
                words[next++] = alias.empty() ? files.volumeType(fd.value) : files.aliasVolumeType();
            }
            if (attrs.common & type) {
                // VLNK, VCHR, VDIR, VREG
                words[next++] = !alias.empty() ? 5 : files.device(fd.value) ? 4 : directory ? 2 : 1;
            }
            if (attrs.common & object) {
                words[next++] = uint32_t(info.ino);
                words[next++] = uint32_t(info.ino >> 32);
            }
            auto time = [&](const timespec_& value) {
                std::memcpy(words.data() + next, &value, sizeof value);
                next += sizeof value / sizeof(uint32_t);
            };
            if (attrs.common & created) time(info.birthtime);
            if (attrs.common & modified) time(info.mtime);
            if (attrs.common & changed) time(info.ctime);
            if (attrs.common & accessed) time(info.atime);
            if (hasFinder || ((attrs.common & finderInfoBit) && (options & packInvalid))) {
                std::memcpy(words.data() + next, finder.data(), finder.size());
                next += finder.size() / sizeof(uint32_t);
            }
            if (attrs.common & owner) words[next++] = info.uid;
            if (attrs.common & group) words[next++] = info.gid;
            if (attrs.common & mode) words[next++] = info.mode;
            if (attrs.common & flags) words[next++] = info.flags;
            if (attrs.common & userAccess) {
                // Effective R_OK (4) | W_OK (2) | X_OK (1), matching accessFile().
                const bool sealed = !alias.empty() || files.readOnlyMount(fd.value);
                const bool owned = !sealed && !files.device(fd.value) && (!ports.kernel.uid || info.uid == ports.kernel.uid);
                uint32_t permission = (uint32_t(info.mode) >> (owned ? 6 : !sealed && files.inDataGroup(info.gid) ? 3 : 0)) & 7u;
                if (sealed) permission &= ~2u;
                words[next++] = permission;
            }
            if (attrs.common & fileID) {
                words[next++] = uint32_t(info.ino);
                words[next++] = uint32_t(info.ino >> 32);
            }
            size_t pathRef = next;
            if (attrs.common & fullPath) next += 2;
            // DATA_PROTECT_FLAGS: class D (4), matching F_GETPROTECTIONCLASS.
            if (attrs.common & dataProtect) words[next++] = protection;
            // Mixed requests are common during URL traversal. Only mark the
            // applicable group as returned, even when reserving invalid slots.
            auto dirs = options & packInvalid ? attrs.directory : dirBits;
            auto regular = options & packInvalid ? attrs.file : fileBits;
            if (dirs & links) words[next++] = directory ? info.nlink : 0;
            if (dirs & mountStatus) words[next++] = directory && files.mountPoint(fd.value) ? 1 : 0;
            if (regular & links) words[next++] = directory ? 0 : info.nlink;
            // Our guest files have one data fork. Darwin st_blocks counts
            // 512-byte units independently of the preferred I/O block size.
            auto fileSize = [&](uint64_t value) {
                if (directory) value = 0;
                words[next++] = uint32_t(value);
                words[next++] = uint32_t(value >> 32);
            };
            const uint64_t allocated = uint64_t(info.blocks) * 512;
            if (regular & totalSize) fileSize(info.size);
            if (regular & allocSize) fileSize(allocated);
            if (regular & ioBlockSize) words[next++] = directory ? 0 : info.blksize;
            if (regular & deviceType) words[next++] = directory ? 0 : info.rdev;
            if (regular & dataLength) fileSize(info.size);
            if (regular & dataAllocSize) fileSize(allocated);
            auto reference = [&](size_t index, std::string_view value) {
                words[index] = uint32_t((next - index) * 4);
                words[index + 1] = uint32_t(value.size() + 1);
                std::memcpy(words.data() + next, value.data(), value.size());
                next += (value.size() + 4) / 4;
            };
            if (attrs.common & name)
                reference(nameRef, alias.empty() ? files.leafName(fd.value) : alias.substr(alias.rfind('/') + 1));
            if (attrs.common & fullPath) reference(pathRef, alias.empty() ? files.guestPath(fd.value) : alias);
            if (alias.empty()) files.close(fd.value);
            if (bulk) {
                // iDroid bsd_fs.cpp B_getattrlistbulk. Each record's length
                // includes its 8-byte padding. Never split a record across calls.
                size_t length = (next * 4 + 7) & ~size_t(7);
                if (length > size - used) return {ERANGE_, true};
                words[0] = uint32_t(length);
                memory.write(dest + used, words.data(), length);
                return {length};
            }
            return copyRecord(words.data(), next);
        };
        if (!bulk) {
            std::string requested;
            auto read = copyPath(path, requested);
            if (!read.error && tccProfileAvailable && files.inTccSandbox() && !options &&
                attrs.common == fullPath && !attrs.directory && !attrs.file && !attrs.fork &&
                requested.size() < 1024 && requested.starts_with(codesign::bundleRoot)) {
                auto query = tccImageQueries.find(requested);
                if (query == tccImageQueries.end()) return {EACCES_, true};
                auto [pid, version] = query->second;
                auto peer = ports.observedIdentity(pid);
                if (!peer || peer->version != version ||
                    !system_process::tccImagePath(requested, ports.peerImage(peer->token()), pid, version))
                    return {EACCES_, true};
                std::filesystem::path target;
                auto checked = system_process::systemExecutable(processRoot, systemData, requested, true, target);
                if (checked.error) return checked;
                std::array<uint32_t, 3 + 1024 / 4> words{0, 8, uint32_t(requested.size() + 1)};
                std::memcpy(words.data() + 3, requested.data(), requested.size());
                return copyRecord(words.data(), 3 + (requested.size() + 4) / 4);
            }
            return read.error ? read : pack(requested, AT_FDCWD_, 0);
        }
        if (size > maxMapped) return {EINVAL_, true};
        if (!accessible(dest, size, 2)) return {EFAULT_, true};
        size_t used = 0, count = 0;
        Result stop{};
        auto result = files.bulkEntries(path, used, [&](std::string_view leaf) {
            auto record = pack(leaf, int32_t(path), used);
            if (record.error) {
                if (record.value == ENOENT_) return true; // Removed during enumeration.
                stop = record;
                return false;
            }
            used += record.value;
            ++count;
            return true;
        });
        if (count) return {count};
        return stop.error ? stop : result;
    }

    Result changeTimes(uint64_t address, uint64_t values) {
        using namespace idroid::darwin;
        std::string path;
        auto read = copyPath(address, path);
        if (read.error) return read;
        FILETIME times[2];
        if (values) {
            // Darwin LP64 timeval has a 32-bit microsecond field.
            struct { int64_t sec; int32_t usec, padding; } input[2];
            static_assert(sizeof input == 32);
            if (!copyIn(values, input, sizeof input)) return {EFAULT_, true};
            constexpr int64_t epoch = 11644473600, frequency = 10000000;
            for (size_t i = 0; i < 2; ++i) {
                auto& value = input[i];
                if (value.usec < 0 || value.usec >= 1000000) return {EINVAL_, true};
                auto fraction = int64_t(value.usec) * 10;
                if (value.sec < -epoch || value.sec > (INT64_MAX - fraction) / frequency - epoch)
                    return {EOVERFLOW_, true};
                auto ticks = (value.sec + epoch) * frequency + fraction;
                times[i] = {DWORD(ticks), DWORD(ticks >> 32)};
            }
        } else {
            GetSystemTimeAsFileTime(&times[0]);
            times[1] = times[0];
        }
        return files.setTimes(path, times[0], times[1]);
    }

    struct SecurityHeader {
        uint32_t magic;
        uint8_t owner[16], group[16];
        uint32_t count, flags;
    };
    struct SecurityEntry { uint8_t principal[16]; uint32_t flags, rights; };
    static constexpr uint8_t groupPrefix[12] = {0xab,0xcd,0xef,0xab,0xcd,0xef,0xab,0xcd,0xef,0xab,0xcd,0xef};
    static_assert(sizeof(SecurityHeader) == 44 && sizeof(SecurityEntry) == 24);

    Result writeFileSecurity(const Args& a, BootMemory::GroupAcl acl) {
        using namespace idroid::darwin;
        if (!a[2]) return {0};
        struct { SecurityHeader header; SecurityEntry entries[2]; } output{};
        uint64_t size = 0;
        if (acl.rights || acl.children) {
            output.header.magic = 0x012cc16d;
            auto add = [&](uint32_t flags, uint32_t rights) {
                auto& entry = output.entries[output.header.count++];
                std::memcpy(entry.principal, groupPrefix, sizeof groupPrefix);
                for (int i = 0; i < 4; ++i) entry.principal[15 - i] = uint8_t(acl.gid >> (8 * i));
                entry.flags = flags;
                entry.rights = rights;
            };
            if (acl.inherited) add(acl.children ? 0x71 : 0x11, acl.rights);
            else {
                if (acl.children) add(0x161, acl.children);
                if (acl.rights) add(1, acl.rights);
            }
            size = sizeof(SecurityHeader) + output.header.count * sizeof(SecurityEntry);
            uint64_t capacity;
            if (!copyIn(a[3], &capacity, sizeof capacity)) return {EFAULT_, true};
            if (capacity >= size && !copyOut(a[2], &output, size)) return {EFAULT_, true};
        }
        return copyOut(a[3], &size, sizeof size) ? Result{0} : Result{EFAULT_, true};
    }

    Result changeExtendedMode(const Args& a, bool byPath) {
        using namespace idroid::darwin;
        // XNU kauth_filesec has a fixed header followed by acl_entrycount
        // entries. Never apply a mode or ownership change partially.
        constexpr uint32_t noId = UINT32_MAX - 100;
        if (a[4]) {
            SecurityHeader header{};
            BootMemory::GroupAcl acl{};
            if (!copyIn(a[4], &header, sizeof header)) return {EFAULT_, true};
            if (header.magic != 0x012cc16d || (header.count != UINT32_MAX && header.count > 128))
                return {EINVAL_, true};
            if (ports.trace) std::fprintf(stderr, " filesec=%x/%x", header.count, header.flags);
            if (uint32_t(a[1]) != noId || uint32_t(a[2]) != noId || uint32_t(a[3]) != UINT32_MAX ||
                header.flags || (header.count != UINT32_MAX && header.count > 2)) return {ENOTSUP_, true};
            // Only the DarwinDirectory group UUID form and grant-only entries
            // are representable. Reject an entire list if any entry is unknown.
            if (header.count != UINT32_MAX) {
                for (uint32_t i = 0; i < header.count; ++i) {
                    SecurityEntry entry{};
                    if (!copyIn(a[4] + sizeof header + i * sizeof entry, &entry, sizeof entry))
                        return {EFAULT_, true};
                    if (std::memcmp(entry.principal, groupPrefix, sizeof groupPrefix) ||
                        (entry.flags != 1 && entry.flags != 0x161) || !entry.rights ||
                        (entry.rights & ~0x3ffeu)) return {ENOTSUP_, true};
                    uint32_t gid = 0;
                    for (size_t j = 12; j < 16; ++j) gid = (gid << 8) | entry.principal[j];
                    if (gid > BootMemoryPersistence::maxOwnerUidGid || (i && gid != acl.gid)) return {ENOTSUP_, true};
                    acl.gid = gid;
                    auto& rights = entry.flags == 1 ? acl.rights : acl.children;
                    if (rights) return {ENOTSUP_, true};
                    rights = entry.rights;
                    if (ports.trace) std::fprintf(stderr, " group-ace=%x/%x/%u", entry.flags, rights, gid);
                }
            }
            auto fd = byPath ? openFile(a[0], 0, true) : Result{a[0]};
            if (fd.error) return fd;
            auto result = files.setDirectoryAcl(fd.value, acl);
            if (!result.error) vnodes.fileChanged(files, fd.value, VnodeWatch::attributed);
            if (byPath) files.close(fd.value);
            return result;
        }
        if (uint32_t(a[1]) != noId || uint32_t(a[2]) != noId || uint32_t(a[3]) == UINT32_MAX)
            return {ENOTSUP_, true};
        return changeMode(a[0], uint32_t(a[3]), byPath);
    }

    Result changeMode(uint64_t target, uint32_t mode, bool byPath,
                      int32_t dir = idroid::darwin::AT_FDCWD_) {
        using namespace idroid::darwin;
        auto fd = byPath ? openFile(target, 0, true, dir) : Result{target};
        if (fd.error) return fd;
        stat64_ info{};
        auto result = fileStatus(fd.value, info);
        // A System Mode data volume has boot-shared ownership records.
        // Standalone homes still accept only an unchanged archived mode.
        if (!result.error) {
            if (files.readOnlyMount(fd.value)) result = {EROFS_, true};
            else if (files.device(fd.value) || (ports.kernel.uid && info.uid != ports.kernel.uid))
                result = {EPERM_, true};
            else if (files.systemDataFile(fd.value) && children && credentials) {
                result = files.setDataMode(fd.value, mode);
                if (!result.error) vnodes.fileChanged(files, fd.value, VnodeWatch::attributed);
            } else if ((info.mode & 07777) != (mode & 07777)) result = {ENOTSUP_, true};
        }
        if (byPath) files.close(fd.value);
        return result;
    }

    Result accessFile(uint64_t address, uint32_t mode, int32_t dir = idroid::darwin::AT_FDCWD_) {
        using namespace idroid::darwin;
        if (mode & ~7u) return {EINVAL_, true};
        auto file = openFile(address, 0, true, dir);
        return checkAccess(file, mode);
    }

    Result checkAccess(Result file, uint32_t mode) {
        using namespace idroid::darwin;
        if (file.error) return file;
        stat64_ info{};
        auto result = fileStatus(file.value, info);
        bool sealed = files.readOnlyMount(file.value);
        bool sandboxDenied = (mode & 2) && !files.sandboxAllowsWrite(file.value);
        bool owner = !sealed && !files.device(file.value) && (!ports.kernel.uid || info.uid == ports.kernel.uid);
        files.close(file.value);
        if (result.error) return result;
        if ((mode & 2) && sealed) return {EROFS_, true};
        if (sandboxDenied) return {EACCES_, true};
        // Match statFile's virtual ownership. The guest does not change
        // credentials, so real and effective IDs select the same bits.
        auto permission = uint32_t(info.mode) >> (owner ? 6 : !sealed && files.inDataGroup(info.gid) ? 3 : 0);
        return (mode & ~permission) ? Result{EACCES_, true} : Result{0};
    }

    Result accessExtended(const Args& a) {
        using namespace idroid::darwin;
        // Darwin accessx_np packs 16-byte descriptors and NUL-terminated
        // paths in one input. Snapshot before lookup, even if results alias it.
        constexpr size_t stride = 16, maxEntries = 100;
        if (a[1] > 16384) return {ENOMEM_, true};
        if (a[1] < stride + 2) return {EINVAL_, true};
        std::vector<char> data(a[1]);
        if (!copyIn(a[0], data.data(), data.size())) return {EFAULT_, true};
        data.back() = 0;
        struct Entry { uint32_t offset, flags; };
        std::array<Entry, maxEntries> entries{};
        auto limit = (data.size() - 2) / stride;
        auto count = limit;
        for (size_t i = 0; i < count; ++i) {
            if (i >= maxEntries) return {ENOMEM_, true};
            auto& entry = entries[i];
            std::memcpy(&entry, data.data() + i * stride, sizeof entry);
            if (!entry.offset && i) {
                entry.offset = entries[i - 1].offset;
                continue;
            }
            auto boundary = entry.offset / stride;
            if (boundary <= i || boundary > limit || entry.offset >= data.size()) return {EINVAL_, true};
            count = std::min(count, boundary);
        }
        std::array<uint32_t, maxEntries> results{};
        for (size_t i = 0; i < count; ++i) {
            auto [offset, flags] = entries[i];
            std::string path(data.data() + offset);
            if (path.size() >= idroid::path::kMax) return {ENAMETOOLONG_, true};
            auto file = openCopiedPath(path, 0, true, AT_FDCWD_, 0);
            if (file.error && file.value != ENOENT_ && file.value != ENOTDIR_ &&
                file.value != EPERM_ && file.value != EACCES_) return file;
            // Support the basic vnode data rights, including Foundation's
            // _WRITE_OK. Other extended rights need separate authorization.
            constexpr uint32_t read = 1 << 9, write = 1 << 10, execute = 1 << 11;
            uint32_t mode = flags & 7;
            if (flags & (read | write | execute))
                mode = (flags & read ? 4 : 0) | (flags & write ? 2 : 0) | (flags & execute ? 1 : 0);
            auto result = checkAccess(file, mode);
            if (!result.error && (flags & ~(read | write | execute | 7u))) result = {ENOTSUP_, true};
            results[i] = uint32_t(result.value);
            if (ports.trace) std::fprintf(stderr, " accessx=%x/%x", flags, results[i]);
        }
        return copyOut(a[2], results.data(), count * sizeof(uint32_t)) ? Result{0} : Result{EFAULT_, true};
    }

    Result transfer(uint64_t fd, uint64_t addr, uint64_t length, bool writing,
                    const uint64_t* offset = nullptr, const uint64_t* guard = nullptr) {
        using namespace idroid::darwin;
        if (!files.allowed(fd, writing)) return {EBADF_, true};
        if (files.sharedObject(fd)) return {ENOTSUP_, true};
        if (files.stream(fd)) {
            if (offset) return {ESPIPE_, true};
            return network.transfer(*this, fd, {{addr, length}}, writing, 0, 0, guard);
        }
        if (writing) {
            auto valid = files.checkGuard(fd, true, guard);
            if (valid.error) return valid;
        }
        bool console = writing && files.console(fd);
        if (offset && (*offset > INT64_MAX || length > INT64_MAX - *offset)) return {EINVAL_, true};
        if (!length) return {0};
        if (!accessible(addr, length, writing ? 1 : 2)) return {EFAULT_, true};
        uint8_t chunk[4096];
        uint64_t done = 0;
        while (done < length) {
            size_t count = std::min<uint64_t>(sizeof chunk, length - done);
            if (writing) memory.read(addr + done, chunk, count);
            if (!console && writing && fd == 2 && ports.trace && children && !done &&
                count == length && !offset && files.guestPath(fd) == "/dev/null") {
                auto line = swiftFatalLine({reinterpret_cast<const char*>(chunk), count});
                if (!line.empty()) std::fprintf(stderr, " swift-fatal=%.*s", int(line.size()), line.data());
                auto exception = objcFatalLine({reinterpret_cast<const char*>(chunk), count});
                if (!exception.empty()) std::fprintf(stderr, " objc-fatal=%.*s", int(exception.size()), exception.data());
            }
            // launchd often redirects worker stderr to /dev/null. Preserve the
            // bounded, single-line Metal diagnostics in the per-task trace.
            if (!console && writing && fd == 2 && ports.trace && children && !done &&
                count == length && count >= 9 && count < 256 && !std::memcmp(chunk, "iUWPGPU ", 8) &&
                chunk[count - 1] == '\n' && std::all_of(chunk, chunk + count - 1,
                    [](uint8_t ch) { return ch >= 32 && ch < 127; }))
                std::fprintf(stderr, " %.*s", int(count - 1), reinterpret_cast<const char*>(chunk));
            Result result{};
            if (console) {
                result.value = std::fwrite(chunk, 1, count, files.standardOutput(fd) ? stdout : stderr);
                if (!result.value) result = {EIO_, true};
            } else if (offset) result = files.transferAt(fd, writing, *offset + done, chunk, DWORD(count));
            else result = files.transfer(fd, writing, chunk, DWORD(count));
            if (result.error) {
                if (!done) return result;
                break;
            }
            if (!writing && result.value) memory.write(addr + done, chunk, result.value);
            done += result.value;
            if (result.value < count) break;
        }
        if (writing && done && !console) vnodes.fileChanged(files, fd, VnodeWatch::written);
        return {done};
    }

    Result transferVector(uint64_t fd, uint64_t address, int32_t count, bool writing) {
        using namespace idroid::darwin;
        // XNU sys_generic.c and uio_calculateresid_user. Snapshot the entire
        // ARM64 user_iovec array first: a read may overwrite a later entry.
        using IoVec = Network::IoVec;
        if (count <= 0 || count > 1024) return {EINVAL_, true}; // UIO_MAXIOV
        std::vector<IoVec> vectors(count);
        if (!copyIn(address, vectors.data(), vectors.size() * sizeof(IoVec))) return {EFAULT_, true};
        if (files.stream(fd)) return network.transfer(*this, fd, std::move(vectors), writing);
        uint64_t total = 0;
        for (auto& v : vectors) {
            if (v.length > INT64_MAX - total) return {EINVAL_, true};
            total += v.length;
        }

        uint64_t done = 0;
        for (auto& v : vectors) {
            // Reuse scalar descriptor, guard and memory checks. Do not touch
            // the next buffer after EOF or a short transfer.
            auto result = transfer(fd, v.base, v.length, writing);
            if (result.error) {
                if (done && (result.value == EINTR_ || result.value == EAGAIN_)) break;
                return result;
            }
            done += result.value;
            if (result.value < v.length) break;
        }
        return {done};
    }

    // Adapted from iDroid vm.cpp map_anon. Search the guest address space,
    // including cache ranges whose pages have not been faulted in yet.
    uint64_t freeRange(uint64_t size, uint64_t hint, uint64_t alignment, bool heap, bool large = false) const {
        auto lo = large ? kHeapRangeHi : heap ? kHeapRangeLo : kGuestLo;
        auto hi = large ? kNestingStart : heap ? kHeapRangeHi : kDefaultRangeEnd;
        if (hint < lo || hint >= hi) hint = heap ? lo : kAllocHint;
        auto align = [alignment](uint64_t v) { return (v + alignment - 1) & ~(alignment - 1); };
        auto search = [&](uint64_t start) -> uint64_t {
            if (size > hi - lo) return 0;
            auto base = align(start);
            auto it = occupied.lower_bound(base);
            if (it != occupied.begin()) base = std::max(base, align(std::prev(it)->second));
            while (base <= hi - size) {
                if (cache && cache->overlaps(base, size)) {
                    base = align(cache->end());
                    continue;
                }
                while (it != occupied.end() && it->second <= base) ++it;
                if (it == occupied.end() || it->first >= base + size) return base;
                base = align(it->second);
                ++it;
            }
            return 0;
        };
        if (auto found = search(hint)) return found;
        return hint == lo ? 0 : search(lo);
    }

    enum : uint32_t { krSuccess = 0, krAddress = 1, krProtection = 2, krSpace = 3,
                      krArgument = 4, krUnsupported = 46 };

    void taskMemory(KernelMessages::TaskMemory& info) const {
        info.low = kGuestLo;
        info.high = guest_hi();
        // Count reserved ranges once, including sparse and cold mappings.
        for (auto [start, end] : occupied) {
            info.size += end - start;
            ++info.regions;
        }
        if (cache) {
            auto address = cache->base();
            while (auto mapping = cache->regionAtOrAfter(address)) {
                info.size += mapping->size;
                ++info.regions;
                address = mapping->address + mapping->size;
            }
        }
        for (const auto& [address, page] : pages) {
            if (!page.resident()) continue;
            info.resident += kPage;
            if (!page.media && !page.view && !page.fileBacked && !page.sharedAnonymous &&
                !(cache && cache->overlaps(address, kPage))) info.internal += kPage;
        }
        info.remaining = privateAvailable();
    }
    uint32_t vmRegion(uint64_t address, KernelMessages::RegionInfo& info) const {
        if (address >= guest_hi()) return krAddress;
        auto query = round_down(address);
        auto resident = pages.lower_bound(query);
        auto hit = resident == pages.end() ? guest_hi() : resident->first;
        auto mapping = cache ? cache->regionAtOrAfter(query) : nullptr;
        if (mapping) hit = std::min(hit, std::max(query, mapping->address));
        auto cold = coldAnonymous.upper_bound(query);
        if (cold != coldAnonymous.begin() && std::prev(cold)->second > query) --cold;
        if (cold != coldAnonymous.end() && cold->first < hit) {
            info = {cold->first, cold->second - cold->first, 0, 3, 3, 0};
            return krSuccess;
        }
        if (hit >= guest_hi()) return krAddress;

        // Consult only mapping metadata. Never fault in the cache or lazy media.
        Page original{};
        auto pageAt = [&](uint64_t p) -> const Page& {
            if (auto it = pages.find(p); it != pages.end()) return it->second;
            if (auto it = pendingCache.find(p); it != pendingCache.end()) return it->second;
            return original;
        };
        const auto& page = pageAt(hit);
        uint64_t origin = page.regionBase, limit = origin + uint64_t(page.regionPages) * kPage, offset = 0;
        if (!page.regionPages) {
            if (!mapping || !cache->permissions(hit, original.prot, original.maximum)) return krAddress;
            origin = mapping->address;
            limit = origin + mapping->size;
            offset = mapping->fileOffset;
        }
        auto same = [&](const Page& other) {
            return page.regionBase == other.regionBase && page.regionPages == other.regionPages &&
                   page.prot == other.prot && page.maximum == other.maximum && bool(page.view) == bool(other.view);
        };
        auto start = origin, end = limit;
        if (!page.regionPages && same(original)) {
            // Skip entire cold spans, stopping at the nearest changed page.
            auto trim = [&](const auto& overrides) {
                for (auto it = overrides.lower_bound(start); it != overrides.end() && it->first < end; ++it) {
                    if (same(it->second)) continue;
                    if (it->first < hit) start = it->first + kPage;
                    else { end = it->first; break; }
                }
            };
            trim(pages);
            trim(pendingCache);
        } else {
            start = hit;
            end = start + kPage;
            while (start > origin && same(pageAt(start - kPage))) start -= kPage;
            while (end < limit && same(pageAt(end))) end += kPage;
        }
        info = {start, end - start, offset + (start - origin), page.prot, page.maximum, uint32_t(bool(page.view))};
        return krSuccess;
    }

    uint32_t machAllocate(const Args& a, bool map) {
        if (a[0] != idroid::ipc::kTaskName) return krArgument;
        uint64_t address;
        if (!accessible(a[1], sizeof address, 3) || !copyIn(a[1], &address, sizeof address))
            return krAddress;
        if (map && (a[4] & 0x4000) && a[1] + sizeof address > address &&
            (a[1] < address || a[1] - address < round_up(a[2]))) return krArgument;
        auto result = mapAnonymous(address, a[2], map ? a[3] : 0, uint32_t(a[map ? 4 : 3]),
                                   map ? uint32_t(a[5]) : 3u, 3);
        if (!result) memory.write(a[1], &address, sizeof address);
        return result;
    }

    static constexpr uint32_t purgeable = 2; // XNU VM_FLAGS_PURGABLE

    void makePurgeable(uint64_t address, uint64_t size) {
        auto state = std::make_shared<PurgeState>();
        for (auto p = address; p < address + size; p += kPage) pages.at(p).purgeState = state;
    }

    // Incoming session sections own page-aligned, zero-padded storage. Keep
    // the lease with each mapped page, including after a partial unmap.
    uint32_t mapSessionView(uint64_t& address, uint32_t length, std::shared_ptr<void> view) {
        if (!length || !view || !memory.supportsSharedFiles()) return krUnsupported;
        auto size = round_up(length);
        uint64_t base = 0;
        if (auto error = prepareMapping(base, size, 0, 1)) return error;
        reserve(base, size, 3, {}, true, 3, {}, std::move(view));
        address = base;
        return krSuccess;
    }

    // Clients can unmap and replace any part of a surface before releasing
    // it. Remove only runs still backed by the original lease at that offset.
    void unmapSessionView(uint64_t address, uint32_t length, const std::shared_ptr<void>& owner) {
        if (!owner || !length || address % kPage || !range_in_guest(address, round_up(length))) return;
        const uint64_t end = address + round_up(length);
        auto belongs = [&](uint64_t p) {
            auto it = pages.find(p);
            if (it == pages.end()) return false;
            const auto& view = it->second.view;
            return view.get() == static_cast<uint8_t*>(owner.get()) + (p - address) &&
                   !view.owner_before(owner) && !owner.owner_before(view);
        };
        for (uint64_t p = address; p < end;) {
            if (!belongs(p)) { p += kPage; continue; }
            auto start = p;
            do p += kPage; while (p < end && belongs(p));
            machChange({idroid::ipc::kTaskName, start, p - start}, true);
        }
    }

    uint32_t mapAnonymous(uint64_t& address, uint64_t length, uint64_t mask,
                          uint32_t flags, uint32_t prot, uint32_t maximum, Bytes initial = {}) {
        if (ports.trace) std::fprintf(stderr, " addr=%llx size=%llx mask=%llx flags=%x prot=%u/%u",
            (unsigned long long)address, (unsigned long long)length, (unsigned long long)mask,
            flags, prot, maximum);
        if (prot > 3 || maximum > 7 || (prot & ~maximum)) return krProtection;
        if (!length || length > UINT64_MAX - (kPage - 1)) return krArgument;
        auto size = round_up(length);
        constexpr uint32_t permanent = 0x80; // XNU vm_statistics.h
        if ((flags & permanent) && (flags & purgeable)) return krArgument;
        // Like private anonymous mmap, large anywhere mappings reserve VA
        // first and charge the existing private budget on each page fault.
        if (size > maxMapped && initial.empty() && memory.canPageIn() && prot == 3 &&
            maximum == 3 && (flags & 0x00ffffffu) == 1) {
            if (mask >= guest_hi()) return krSpace;
            auto alignment = std::max(kPage, std::bit_ceil(mask + 1));
            auto base = freeRange(size, address, alignment, true, true);
            if (!base) return krSpace;
            reserveSparse(base, size);
            address = base;
            return krSuccess;
        }
        if ((flags & permanent) && (flags & overwrite) && cache && range_in_guest(address, size) &&
            cache->overlaps(address, size)) {
            if (flags & ~(0xff000000u | permanent | overwrite)) return krArgument;
            if (mask >= guest_hi() || address % kPage || (address & mask)) return krAddress;
            return replaceCacheData(address, size, prot, maximum);
        }
        if (auto error = prepareMapping(address, size, mask, flags & ~(purgeable | permanent))) return error;
        const bool defer = initial.empty() && prot == 3 && (flags & 1) &&
                           !(flags & (permanent | purgeable | overwrite)) && deferAnonymous(size);
        reserve(address, size, prot, initial, !(flags & permanent), maximum & 3, {}, {}, false, defer);
        if (flags & permanent)
            for (auto p = address; p < address + size; p += kPage) pages.at(p).permanent = true;
        if (flags & purgeable) makePurgeable(address, size);
        return krSuccess;
    }

    // ioswine vm.c: WTF replaces writable shared-cache data with private
    // anonymous pages before permanently lowering their maximum protection.
    // Keep Unicorn's virtual-to-physical slots stable and the cache file intact.
    uint32_t replaceCacheData(uint64_t address, uint64_t size, unsigned prot, unsigned maximum) {
        if (size > maxMapped) return krSpace;
        size_t cold = 0;
        for (auto p = address; p < address + size; p += kPage) {
            unsigned initial, limit;
            if (!cache->permissions(p, initial, limit) || initial != 3 || (maximum & ~limit))
                return krProtection;
            Page current{};
            if (auto it = pages.find(p); it != pages.end()) current = it->second;
            else {
                if (!cachePage(p, current)) return krAddress;
                ++cold;
            }
            if (current.permanent || (maximum & ~current.maximum) || !(current.prot & 2))
                return krProtection;
        }
        if (cold > cachePageLimit - cachePages) return krSpace;
        std::array<uint8_t, kPage> zero{};
        for (auto p = address; p < address + size; p += kPage) {
            if (pages.contains(p)) memory.write(p, zero.data(), zero.size());
            else {
                memory.map(p, kPage, prot, zero);
                ++cachePages;
            }
            pendingCache.erase(p);
            auto& page = pages[p];
            page = Page{prot, maximum, false};
            page.setRegion(address, size);
            page.permanent = true;
        }
        memory.protect(address, size, prot);
        return krSuccess;
    }

    uint32_t purgeControl(const Args& a) {
        if (a[0] != idroid::ipc::kTaskName || a[2] > 1) return krArgument;
        auto it = pages.find(round_down(a[1]));
        if (it == pages.end()) return krAddress;
        auto state = it->second.purgeState;
        if (!state) return krArgument;
        auto previous = uint32_t(InterlockedCompareExchange(state->control(), 0, 0));
        if (!accessible(a[3], sizeof previous, 2)) return krAddress;
        if (!a[2]) {
            // XNU vm_purgable.h. A volatile object may retain its contents
            // indefinitely. Explicit EMPTY discards all remaining pages.
            uint32_t requested;
            if (!copyIn(a[3], &requested, sizeof requested)) return krAddress;
            constexpr uint32_t mode = 3, empty = 2, options = 0x13770;
            if ((requested & ~(mode | options)) || (requested & mode) == mode) return krArgument;
            requested &= mode;
            if (state->named) {
                if (!(it->second.prot & 2)) return krProtection;
                if (requested == empty) std::memset(state->named->view.get(), 0, state->named->length);
            } else if (requested == empty) {
                for (const auto& [addr, page] : pages)
                    if (page.purgeState == state && !(page.prot & 2)) return krProtection;
                std::array<uint8_t, kPage> zero{};
                for (const auto& [addr, page] : pages)
                    if (page.purgeState == state) memory.write(addr, zero.data(), zero.size());
            }
            // Preserve EMPTY across aliases until a nonvolatile request
            // observes it, and return the mode replaced by this caller.
            for (;;) {
                auto next = requested && previous == empty ? empty : requested;
                auto actual = uint32_t(InterlockedCompareExchange(state->control(), LONG(next), LONG(previous)));
                if (actual == previous) break;
                previous = actual;
            }
        }
        memory.write(a[3], &previous, sizeof previous);
        return krSuccess;
    }

    static constexpr uint32_t overwrite = 0x4000;
    uint32_t prepareMapping(uint64_t& address, uint64_t size, uint64_t mask, uint32_t flags) {
        if (flags & ~(0xff000001u | overwrite)) return krUnsupported;
        if ((flags & overwrite) && (flags & 1)) return krArgument;
        if (size > maxMapped || (!(flags & overwrite) && size > privateAvailable()))
            return krSpace;
        if (mask >= guest_hi()) return krSpace;
        auto alignment = std::max(kPage, std::bit_ceil(mask + 1));
        if (flags & 1) {
            address = freeRange(size, address, alignment, is_heap_tag(flags >> 24));
            if (!address) return krSpace;
        } else {
            if (address < kGuestLo || address % alignment) return krAddress;
            if (!range_in_guest(address, size) || (cache && cache->overlaps(address, size))) return krSpace;
            auto it = pages.lower_bound(address);
            if (flags & overwrite) {
                size_t replacedPrivate = 0;
                auto first = it;
                for (; it != pages.end() && it->first < address + size; ++it) {
                    if (!it->second.releasable) return krProtection;
                    if (!it->second.media) ++replacedPrivate;
                }
                if (size > privateAvailable(replacedPrivate)) return krSpace;
                if (first != it || coldOverlap(address, address + size)) {
                    auto result = machChange({idroid::ipc::kTaskName, address, size}, true);
                    if (result) return result;
                }
            } else if ((it != pages.end() && it->first < address + size) ||
                       coldOverlap(address, address + size)) return krSpace;
        }
        return krSuccess;
    }

    // mach_vm_remap(copy=false) keeps the memory object alive independently
    // of either virtual address. Promote ordinary data pages to the same
    // pointer-backed mappings used for MAP_SHARED, once per source page.
    using SharedPages = std::vector<std::shared_ptr<void>>;
    static bool sameViewAt(const std::shared_ptr<void>& first, const std::shared_ptr<void>& next,
                           uint64_t offset) {
        // Adjacent allocations with unrelated lifetimes must remain separate mappings.
        return first && next && !first.owner_before(next) && !next.owner_before(first) &&
               reinterpret_cast<uintptr_t>(next.get()) == reinterpret_cast<uintptr_t>(first.get()) + offset;
    }
    uint32_t capturePages(uint64_t source, uint64_t size, SharedPages& backing,
                          uint32_t& access, bool masked, std::shared_ptr<SharedEntry>* section = nullptr,
                          uint64_t* sessionAddress = nullptr, bool dataShare = false, uint32_t dataOffset = 0,
                          std::shared_ptr<void>* fileTransport = nullptr, std::shared_ptr<void>* fileTail = nullptr,
                          std::vector<uint8_t>* filePages = nullptr) {
        if (!memory.supportsSharedFiles()) return krUnsupported;
        if (!range_in_guest(source, size)) return krAddress;
        bool fresh = true;
        bool readOnly = true;
        bool sharedAnonymous = true;
        bool anonymous = true;
        for (auto p = source; p < source + size; p += kPage) {
            if (!pages.contains(p)) return krAddress;
            const auto& page = pages.at(p);
            if (masked) access &= page.prot;
            if (!(access & 1) || (access & ~page.prot)) return krProtection;
            // A data-address entry shares pixels, not purge control. Allow
            // writes only within one anonymous object owned by the source.
            if (dataShare && access == 3 && page.purgeState != pages.at(source).purgeState)
                return krUnsupported;
            if (page.purgeState && (!section || (access != 1 && (!dataShare || page.purgeState->named))))
                return krUnsupported;
            if (!page.releasable || page.permanent || page.media || (page.maximum & 4))
                return krUnsupported;
            if (page.fileBacked || page.purgeState) anonymous = false;
            if (!page.sharedAnonymous) sharedAnonymous = false;
            if (filePages && page.fileBacked) {
                if (filePages->empty()) filePages->resize(size / kPage);
                (*filePages)[(p - source) / kPage] = 1;
            }
            if ((page.prot & 2) || page.purgeState) readOnly = false;
            if (page.view) fresh = false;
        }
        std::shared_ptr<void> transport;
        // libxpc also shares mach_vm_allocate pages with 0x400043. Keep a
        // spawn handle to the very same section for registered memory ports.
        // Older bridges still need the original private spawn mapping.
        const bool maskedWritable = masked && anonymous && access == 3 && !dataShare;
        const bool registerable = maskedWritable && !sharedAnonymous && section &&
                                  sessionAddress && ports.canShareRegisteredEntry(size);
        const bool sessionShare = sessionAddress &&
            (dataShare || (maskedWritable && sharedAnonymous) || registerable ||
             (access == 1 && pages.at(source).purgeState));
        if (fresh && sessionShare) {
            transport = ports.readerMapping(*sessionAddress, uint32_t(size), dataOffset);
            if (!transport) return krSpace;
            if (registerable) {
                *section = ports.registeredMapping(*sessionAddress, uint32_t(size), transport);
                if (!*section) return krSpace;
            }
        } else if (section && fresh) {
            IpcHandle handle(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(size), nullptr));
            *section = SharedEntry::map(std::move(handle), uint32_t(size), 3);
            if (!*section) return krSpace;
            (*section)->protection = access;
        } else if (sessionShare) {
            // A section must cover the same contiguous backing at every
            // address. Only a complete, unchanged session view can be reused.
            const auto& first = pages.at(source);
            uint64_t contiguous = first.view ? kPage : 0;
            for (; contiguous && contiguous < size; contiguous += kPage) {
                const auto& page = pages.at(source + contiguous);
                if (page.purgeState != first.purgeState || !sameViewAt(first.view, page.view, contiguous)) break;
            }
            if (contiguous == size) *sessionAddress = ports.readerAddress(first.view, size, dataOffset);
            // Map complete pages from the file itself. A split final page
            // must be the exact padded EOF page of this same VFS view.
            if (!*sessionAddress && fileTransport && dataShare && !dataOffset && access == 1) {
                auto file = std::get_deleter<Files::FileReader>(first.view);
                if (file && file->base == first.view.get() && contiguous <= file->length) {
                    if (fileTail && contiguous == file->length && size == contiguous + kPage) {
                        const auto& last = pages.at(source + contiguous).view;
                        auto page = file->tail.lock();
                        if (page && last.get() == page->bytes.data() && !last.owner_before(page) &&
                            !page.owner_before(last)) {
                            if (!page->transport) {
                                uint64_t address = 0;
                                page->transport = ports.readerMapping(address, kPage, 0);
                                if (!page->transport) return krSpace;
                                std::memcpy(page->transport.get(), page->bytes.data(), kPage);
                            }
                            *fileTail = page->transport;
                        }
                    }
                    if (contiguous == size || (fileTail && *fileTail))
                        *fileTransport = ports.fileReader(*sessionAddress, uint32_t(contiguous), file->handle.get());
                }
            }
            // QuartzCore also creates read-only data-address entries for non-zero
            // slices of mapped files (e.g. SBIconLocal slots) or imported read-only
            // leases (e.g. iconservicesagent -> SpringBoard -> backboardd). Snapshot
            // immutable read-only pages into a fresh session reader mapping without
            // replacing the source's live views (promotePages skips pages with views).
            if (!*sessionAddress && dataShare && access == 1 && readOnly) {
                transport = ports.readerMapping(*sessionAddress, uint32_t(size), dataOffset);
                if (transport && filePages) filePages->clear();
            }
        }
        struct alignas(64) Storage { uint8_t bytes[kPage]; };
        backing.reserve(size / kPage);
        for (auto p = source; p < source + size; p += kPage) {
            auto& page = pages.at(p);
            if (page.reservedOnly) materializeAnonymous(p, page);
            if (transport) {
                auto data = static_cast<uint8_t*>(transport.get()) + (p - source);
                if (page.view) std::memcpy(data, page.view.get(), kPage);
                else memory.read(p, data, kPage);
                backing.emplace_back(transport, data);
            } else if (page.view) backing.push_back(page.view);
            else if (section && *section) {
                auto data = static_cast<uint8_t*>((*section)->view.get()) + (p - source);
                memory.read(p, data, kPage);
                backing.emplace_back((*section)->view, data);
            } else {
                auto storage = std::make_shared<Storage>();
                memory.read(p, storage->bytes, kPage);
                backing.emplace_back(storage, storage->bytes);
            }
        }
        return krSuccess;
    }
    void promotePages(uint64_t source, uint64_t size, std::span<const std::shared_ptr<void>> backing) {
        auto first = pages.lower_bound(source), last = pages.lower_bound(source + size);
        while (first != last) {
            if (first->second.view) { ++first; continue; }
            // Unmap each run once: splitting a large Unicorn region one
            // page at a time would repeatedly copy its unmodified suffix.
            auto start = first->first, end = start;
            auto it = first;
            do {
                end += kPage;
                ++first;
            } while (first != last && first->first == end && !first->second.view);
            memory.unmap(start, end - start);
            // Each Unicorn map flushes the TLB. Map one run per protection and view.
            while (it != first) {
                auto run = it;
                auto i = (it->first - source) / kPage;
                do {
                    it->second.view = backing[i++];
                    ++it;
                } while (it != first && it->second.prot == run->second.prot &&
                         sameViewAt(run->second.view, backing[i], it->first - run->first));
                memory.mapShared(run->first, source + i * kPage - run->first,
                                 run->second.prot, run->second.view.get());
            }
        }
    }
    uint32_t mapPages(uint64_t& address, uint64_t size, uint64_t mask, uint32_t flags,
                      uint32_t prot, uint32_t maximum, std::span<const std::shared_ptr<void>> backing,
                      std::span<const uint8_t> filePages, uint64_t source = 0,
                      const std::shared_ptr<PurgeState>& purge = {}) {
        if (auto error = prepareMapping(address, size, mask, flags)) return error;
        if (source) promotePages(source, size, backing);
        for (size_t i = 0; i < backing.size();) {
            auto start = i++;
            while (i < backing.size() && sameViewAt(backing[start], backing[i], (i - start) * kPage)) ++i;
            auto p = address + start * kPage;
            reserve(p, (i - start) * kPage, prot, {}, true, maximum, {}, backing[start]);
            auto it = pages.find(p);
            for (auto j = start; j < i; ++j, ++it) {
                auto& page = it->second;
                page.fileBacked = !filePages.empty() && filePages[j];
                page.setRegion(address, size);
                if (purge) page.purgeState = purge;
            }
        }
        return krSuccess;
    }

    uint32_t remap(uint64_t& address, uint64_t length, uint64_t mask, uint32_t flags,
                   uint64_t source, bool copy, bool modern, uint32_t& prot, uint32_t& maximum) {
        if (ports.trace) std::fprintf(stderr, " remap=%llx->%llx size=%llx mask=%llx flags=%x copy=%d prot=%u/%u",
            (unsigned long long)source, (unsigned long long)address, (unsigned long long)length,
            (unsigned long long)mask, flags, int(copy), prot, maximum);
        constexpr uint32_t returnData = 0x100000;
        auto offset = modern || (flags & returnData) ? source % kPage : 0;
        source = round_down(source);
        if (!length || length > maxMapped - offset) return krArgument;
        auto size = round_up(length + offset);
        if (!range_in_guest(source, size)) return krAddress;
        uint32_t current = 7, limit = 7;
        bool mutableSource = false;
        // Capture origins before an overlapping remap replaces the source.
        // Anonymous arenas do not need an extra allocation.
        std::vector<uint8_t> filePages;
        for (auto p = source; p < source + size; p += kPage) {
            if (!pages.contains(p) && !pageIn(p, 0)) return krAddress;
            auto& page = pages.at(p);
            current &= page.prot;
            limit &= page.maximum;
            mutableSource |= (page.maximum & 2) != 0 || bool(page.view);
            if (!copy && page.fileBacked) {
                if (filePages.empty()) filePages.resize(size / kPage);
                filePages[(p - source) / kPage] = 1;
            }
        }
        if (!(current & 1)) return krProtection;
        if (!modern) {
            prot = current;
            maximum = limit;
        }
        if (maximum > 7 || (maximum & 6) == 6 || (prot & ~maximum) ||
            ((maximum & 4) && (!(limit & 4) || !memory.canMapGuestCode())) ||
            (!copy && ((prot & ~current) || (maximum & ~limit)))) return krProtection;
        if (!(flags & overwrite) && size > privateAvailable()) return krSpace;
        if (!copy && mutableSource) {
            SharedPages backing;
            uint32_t access = 1;
            if (auto error = capturePages(source, size, backing, access, false)) return error;
            if (auto error = mapPages(address, size, mask, flags & ~returnData, prot, maximum,
                                      backing, filePages, source))
                return error;
            address += offset;
            return krSuccess;
        }
        std::vector<uint8_t> data(size);
        if (!copyIn(source, data.data(), data.size())) return krProtection;
        if (auto error = prepareMapping(address, size, mask, flags & ~returnData)) return error;
        reserve(address, size, prot, data, true, maximum);
        for (size_t i = 0; i < filePages.size(); ++i)
            pages.at(address + i * kPage).fileBacked = filePages[i];
        address += offset;
        return krSuccess;
    }

    template<bool bsd = false>
    uint32_t protectPages(uint64_t base, uint64_t size, unsigned prot, bool maximum) {
        if (coldOverlap(base, base + size)) {
            if (!covers(occupied, base, base + size)) return krAddress;
            if (prot & ~3u) return krProtection;
            if (prot == 3 && covers(coldAnonymous, base, base + size)) return krSuccess;
            if (size > maxMapped) return krSpace;
            // Only commit the affected slice, never the surrounding arena.
            for (auto p = base; p < base + size;) {
                auto length = pages.contains(p) ? kPage : faultAnonymous(p, base + size - p);
                if (!length) return krSpace;
                p += length;
            }
        }
        // Validate the entire range without faulting in or signing its pages.
        // Unicorn flushes the virtual TLB and jump cache on protection
        // changes. A repeated request needs neither a flush nor a page split.
        // Keep the iterator on the next mapped page across cold dyld gaps.
        // Reading rights by reference avoids copying backing and purge handles.
        const auto first = pages.lower_bound(base);
        auto it = first;
        bool changed = false, denied = false, reserved = false;
        Page cold{};
        for (auto p = base; p < base + size; p += kPage) {
            const Page* page = &cold;
            if (it != pages.end() && it->first == p) {
                page = &it++->second;
                reserved |= page->reservedOnly;
            } else {
                if constexpr (bsd) return krAddress;
                if (!cachePage(p, cold)) return krAddress;
            }
            if constexpr (bsd) {
                // mprotect used to check the whole mapping before rights.
                // A later hole or ineligible page must still win over EACCES.
                if (!page->releasable && !page->permanent) return krAddress;
                denied |= (prot & ~page->maximum) != 0;
            } else if (prot & ~page->maximum) return krProtection;
            changed |= (maximum ? page->maximum : page->prot) != prot;
        }
        if (denied) return krProtection;
        if (!changed) return krSuccess;
        if constexpr (bsd) {
            // The validated single page is the entire run. Cold file pages
            // have no backend mapping yet, just as in residentRuns.
            if (size == kPage && !maximum) {
                auto& page = first->second;
                if (page.reservedOnly) {
                    memory.map(base, size, prot, {});
                    page.reservedOnly = false;
                } else if (page.resident()) memory.protect(base, size, prot);
                page.prot = prot;
                return krSuccess;
            }
        }
        // Downgrading the maximum also clamps current rights. Protect whole
        // runs of like pages: splitting a large bitmap page by page makes
        // Unicorn repeatedly copy its tail and rebuild the address space.
        residentRuns(base, base + size, [&](uint64_t start, uint64_t length, unsigned current) {
            if (!maximum || (current & ~prot))
                memory.protect(start, length, maximum ? current & prot : prot);
        }, maximum);
        // A permission upgrade commits only the requested spans of a large
        // anonymous reservation. Re-protecting committed pages retains data.
        if (reserved && !maximum && prot) {
            for (auto run = first; run != pages.end() && run->first < base + size;) {
                if (!run->second.reservedOnly) { ++run; continue; }
                auto start = run->first, end = start;
                do {
                    run->second.reservedOnly = false;
                    end += kPage;
                    ++run;
                } while (end < base + size && run != pages.end() && run->first == end && run->second.reservedOnly);
                memory.map(start, end - start, prot, {});
            }
        }
        // Backend protection does not change the membership of pages.
        // Publish logical permissions only after all backend calls finish.
        it = first;
        for (auto p = base; p < base + size; p += kPage) {
            const bool resident = it != pages.end() && it->first == p;
            Page original{};
            if (!resident) cache->permissions(p, original.prot, original.maximum);
            auto& page = resident ? it++->second : pendingCache.try_emplace(p, original).first->second;
            if (maximum) {
                page.maximum = prot;
                page.prot &= prot;
            } else page.prot = prot;
            if (!resident && page.maximum == original.maximum && page.prot == original.prot)
                pendingCache.erase(p);
        }
        return krSuccess;
    }

    uint32_t machChange(const Args& a, bool release) {
        if (a[0] != idroid::ipc::kTaskName) return krArgument;
        if (!a[2]) return krSuccess;
        if (!range_in_guest(a[1], a[2])) return krAddress;
        auto base = round_down(a[1]), end = round_up(a[1] + a[2]);
        if (!release) {
            // VM_PROT_COPY requests a private mapping. Guest pages already
            // belong to this process, and the original backing file stays intact.
            constexpr uint64_t copy = 0x10;
            if (a[4] & copy) {
                for (auto it = pages.lower_bound(base); it != pages.end() && it->first < end; ++it)
                    if (it->second.view) return krUnsupported;
            }
            auto prot = a[4] & ~copy;
            if (prot > 7 || (prot & 6) == 6) return krProtection;
            return protectPages(base, end - base, unsigned(prot), a[3] != 0);
        }
        auto first = pages.lower_bound(base), last = pages.lower_bound(end);
        // XNU leaves a no-access reservation when removing permanent pages.
        if (first != last && first->second.permanent) {
            for (auto p = base; p < end; p += kPage) {
                auto it = pages.find(p);
                if (it == pages.end() || !it->second.permanent) return krProtection;
            }
            return protectPages(base, end - base, 0, true);
        }
        if (cache && cache->overlaps(base, end - base)) return krProtection;
        for (auto it = first; it != last; ++it)
            if (!it->second.releasable) return krProtection;
        residentRuns(base, end, [&](uint64_t start, uint64_t length, unsigned) { memory.unmap(start, length); });
        for (auto it = first; it != last; ++it) {
            auto& recent = recentPage(it->first);
            if (recent == &*it) recent = nullptr;
            auto& displaced = displacedPage(it->first);
            if (displaced == &*it) displaced = nullptr;
            if (it->second.charge == Charge::privatePage) --chargedPages;
            if (!it->second.media) continue;
            --mediaPages;
            if (!it->second.source) --loadedMediaPages;
        }
        removeSpan(coldAnonymous, base, end);
        removeSpan(occupied, base, end);
        pages.erase(first, last);
        return krSuccess;
    }

    Result validateLibrary(uint64_t fd, uint32_t command, uint64_t arg) {
        using namespace idroid::darwin;
        if (!files.allowed(fd, false)) return {EBADF_, true};
        if (!files.readOnlyMount(fd)) return {EACCES_, true};
        // F_ADDFILESIGS_RETURN and F_CHECK_LV both begin with the file offset
        // of the selected architecture. Only trusted read-only mounts can load
        // guest libraries. CodeDirectory hashes check integrity, not identity.
        uint64_t fields[3];
        if (!copyIn(arg, fields, sizeof fields)) return {EFAULT_, true};
        auto [start, offset, size] = fields;
        if (command == 59) { // F_ADDSIGS uses a guest pointer to a detached SuperBlob.
            if (!processTrust || application) return {EACCES_, true};
            if (start || !size || size > (64u << 20)) return {EINVAL_, true};
            stat64_ info{};
            auto status = files.stat(fd, info);
            if (status.error) return status;
            if (info.size <= 0 || uint64_t(info.size) > maxMapped) return {EINVAL_, true};
            std::vector<uint8_t> blob(size), data(size_t(info.size));
            if (!copyIn(offset, blob.data(), blob.size())) return {EFAULT_, true};
            if (ports.trace && size >= 8) std::fprintf(stderr, " detached=%zu/%x size=%zu",
                blob.size(), codesign::be32(blob.data()), data.size());
            auto read = files.readAt(fd, 0, data.data(), DWORD(data.size()));
            if (read.error) return read;
            if (read.value != data.size()) return {EIO_, true};
            if (!codesign::verifiedDetachedSignature(data, blob, processTrust.get())) return {EACCES_, true};
            files.registerCode(fd, 0, data.size());
            if (ports.trace) std::fprintf(stderr, " verified-detached=%zu", data.size());
            return {0};
        }
        if (command == 98)
            return files.registeredCode(fd, start) ? Result{0} : Result{EACCES_, true};
        if (!accessible(arg, sizeof start, 2)) return {EFAULT_, true};
        if (offset > maxMapped || !size || size > maxMapped - offset) return {EINVAL_, true};
        stat64_ info{};
        auto status = files.stat(fd, info);
        if (status.error) return status;
        if (info.size < 0 || start > uint64_t(info.size) || offset + size > uint64_t(info.size) - start)
            return {EINVAL_, true};
        std::vector<uint8_t> bytes(offset + size);
        auto read = files.readAt(fd, start, bytes.data(), DWORD(bytes.size()));
        if (read.error) return read;
        if (read.value != bytes.size()) return {EIO_, true};
        auto path = files.guestPath(fd);
        const bool appBundle = files.hasHome() && !files.systemMode() && path.starts_with(Mounts::app);
        auto limit = signedRange(bytes, offset, size, appBundle);
        if (!limit) return {EACCES_, true};
        if (!copyOut(arg, &*limit, sizeof *limit)) return {EFAULT_, true};
        files.registerCode(fd, start, *limit);
        if (ports.trace) std::fprintf(stderr, " verified-library=%.*s bytes=%llu",
            int(path.size()), path.data(), static_cast<unsigned long long>(*limit));
        return {0};
    }

    Result allocate(const Args& a) {
        using namespace idroid::darwin;
        constexpr unsigned mapNoCache = 0x0400, mapResilientCodesign = 0x2000,
                           mapResilientMedia = 0x4000, mapUnix03 = 0x40000;
        bool shared = a[3] & MAP_SHARED_;
        // libusd reserves an arena larger than one eager mapping. Charge
        // the guest address budget now, map the host pages at mprotect.
        bool reservation = a[1] > maxMapped && !shared && (a[3] & MAP_ANON_) && !a[2];
        const bool sparse = a[1] > maxMapped && memory.canPageIn() && !shared &&
                            (a[3] & MAP_ANON_) && !(a[3] & MAP_FIXED_) && a[2] == 3;
        if (!a[1] || a[1] > (sparse ? kNestingStart - kHeapRangeHi :
                              reservation ? ports.kernel.memorySize : maxMapped) ||
            a[2] > 7 || shared == bool(a[3] & MAP_PRIVATE_) ||
            (a[3] & ~uint64_t(MAP_SHARED_ | MAP_PRIVATE_ | MAP_FIXED_ | MAP_ANON_ |
                              MAP_NORESERVE_ | mapNoCache | mapResilientCodesign | mapResilientMedia | mapUnix03)))
            return {EINVAL_, true};
        bool fixed = a[3] & MAP_FIXED_, file = !(a[3] & MAP_ANON_);
        // The eligibility client requests MAP_PRIVATE | MAP_NOCACHE. The
        // eager private mapping owns its bytes without retaining a file view.
        bool noCache = a[3] & mapNoCache;
        if (noCache && (!file || shared)) return {EINVAL_, true};
        // Support logd's private, read-only timesync snapshots. Keep the
        // ordinary file and EOF checks, and never grant write or execute.
        bool readOnlySnapshot = a[3] & mapResilientCodesign;
        if (readOnlySnapshot && (!file || shared)) return {EINVAL_, true};
        if (readOnlySnapshot && (a[2] & 6)) return {EPERM_, true};
        // XNU kern_mman.c ignores MAP_RESILIENT_MEDIA for shared mappings.
        // A private resource can instead supply zeroes for unavailable pages.
        bool resilient = !shared && (a[3] & mapResilientMedia);
        if (resilient && !file) return {EINVAL_, true};
        if (resilient && (a[2] & 6)) return {EACCES_, true};
        if ((fixed && (a[0] % kPage || !range_in_guest(a[0], a[1]))) ||
            (file ? a[5] % kPage : a[5])) return {EINVAL_, true};
        if (file && !files.allowed(a[4], false)) return {EBADF_, true};
        if (file && !files.sharedObject(a[4]) && (files.device(a[4]) || files.stream(a[4]))) return {ENXIO_, true};
        // XNU kern_mman.c accepts VM tags and allocation flags in the
        // 32-bit fd for MAP_ANON. ImageIO requests tagged purgeable pages.
        uint32_t vmFlags = file || uint32_t(a[4]) == UINT32_MAX ? 0 : uint32_t(a[4]);
        constexpr uint32_t allowed = 0xff000000u | 0x70000 | 4 | purgeable;
        if (vmFlags & ~allowed) return {EINVAL_, true};
        if ((reservation || sparse) && (vmFlags & purgeable)) return {EINVAL_, true};
        // All threads in this task already share its anonymous pages.
        bool sharedFile = shared && file;
        if (file && !shared && files.sharedObject(a[4])) return {EINVAL_, true};
        bool live = sharedFile && !files.readOnlyMount(a[4]);
        if (sharedFile && (a[2] & 2) && !files.allowed(a[4], true)) return {EACCES_, true};
        if (live && !memory.supportsSharedFiles()) return {ENOTSUP_, true};
        bool executable = a[2] & 4;
        if (executable && ((a[2] & 2) || !file || !files.readOnlyMount(a[4]) || !memory.canMapGuestCode()))
            return {EACCES_, true};
        if (executable && !files.allowsCodeRange(a[4], a[5], round_up(a[1]))) return {EACCES_, true};
        auto size = round_up(a[1]);
        auto base = fixed ? a[0] : freeRange(size, a[0], kPage, !file, sparse);
        if (!base) return {ENOMEM_, true};
        if (sparse) {
            reserveSparse(base, size);
            return {base};
        }
        const bool lazy = resilient && !noCache && files.readOnlyMount(a[4]) && memory.canPageIn();
        size_t replaced = 0, replacedMedia = 0;
        if (fixed) {
            if (cache && cache->overlaps(base, size)) return {EACCES_, true};
            for (auto it = pages.lower_bound(base); it != pages.end() && it->first < base + size; ++it) {
                if (!it->second.releasable) return {EACCES_, true};
                ++replaced;
                if (it->second.media) ++replacedMedia;
            }
        }
        if (size > (lazy ? mediaAvailable(replacedMedia) : privateAvailable(replaced - replacedMedia)))
            return {ENOMEM_, true};
        // Stage the replacement first. A failed read must leave dyld's
        // reservation and its contents intact. Ordinary mappings allow only
        // the final page to be padded.
        std::vector<uint8_t> bytes;
        std::shared_ptr<Files::Media> media;
        std::shared_ptr<void> view, tail;
        // Share complete, read-only system file pages through the host file
        // cache. Small files with no complete page still need a padded copy.
        // A private or executable mapping keeps its original snapshot rules.
        const bool immutable = sharedFile && !live && a[2] == 1 && a[1] >= kPage &&
                               memory.supportsSharedFiles();
        if (live || immutable) {
            auto mapped = files.sharedView(a[4], a[5], a[1], a[2] & 2, view, tail);
            if (mapped.error) {
                if (live) return mapped;
                // Retain the ordinary read and EOF semantics if a host view
                // is unavailable or the request extends into the padded tail.
                view.reset();
                tail.reset();
            }
        }
        if (lazy) {
            auto opened = files.openMedia(a[4], base, a[5], size, media);
            if (opened.error) return opened;
        } else if (file && !view) {
            bytes.resize(size);
            auto read = files.readAt(a[4], a[5], bytes.data(), DWORD(size));
            if (resilient && read.error && read.value == EIO_) {
                // Limit a media error to the affected guest page. Propagate
                // invalid descriptors, invalid offsets and permission errors.
                for (uint64_t off = 0; off < size; off += kPage) {
                    auto page = files.readAt(a[4], a[5] + off, bytes.data() + off, DWORD(kPage));
                    if (page.error && page.value != EIO_) return page;
                    auto valid = page.error ? 0 : page.value;
                    std::memset(bytes.data() + off + valid, 0, kPage - valid);
                }
            } else {
                if (read.error) return read;
                if (!resilient && read.value <= size - kPage) return {EINVAL_, true};
                bytes.resize(read.value);
            }
        }
        if ((replaced || (fixed && coldOverlap(base, base + size))) && machChange({idroid::ipc::kTaskName, base, size}, true) != krSuccess)
            return {EACCES_, true};
        auto maximum = executable ? 5 : ((sharedFile && !(a[2] & 2)) || resilient || readOnlySnapshot) ? 1 : 3;
        if (tail) {
            auto prefix = size - kPage;
            if (prefix) reserve(base, prefix, unsigned(a[2]), {}, true, maximum, {}, std::move(view), file);
            reserve(base + prefix, kPage, unsigned(a[2]), {}, true, maximum, {}, std::move(tail), file);
            // Both backings belong to the same guest mmap region.
            for (auto p = base; p < base + size; p += kPage) pages.at(p).setRegion(base, size);
        } else {
            if (!file && !fixed && !shared && !(vmFlags & purgeable) && a[2] == 3 && deferAnonymous(size))
                reservation = true;
            reserve(base, size, unsigned(a[2]), bytes, true, maximum, std::move(media), std::move(view), file, reservation);
        }
        if (shared && !file) {
            for (auto p = base; p < base + size; p += kPage) pages.at(p).sharedAnonymous = true;
        }
        if (vmFlags & purgeable) makePurgeable(base, size);
        return {base};
    }

    Result mincore(uint64_t base, uint64_t length, uint64_t vec) {
        using namespace idroid::darwin;
        // XNU bsd/kern/kern_mman.c sets MINCORE_ANONYMOUS whenever
        // VM_PAGE_QUERY_PAGE_EXTERNAL is absent, including the zero
        // disposition returned by vm_map_page_range_info_internal for holes.
        constexpr uint8_t incore = 0x1;
        constexpr uint8_t anonymous = 0x80;
        if (!length) return {0};
        if (length > UINT64_MAX - base) return {EINVAL_, true};
        const auto rawEnd = base + length;
        if (rawEnd > UINT64_MAX - (kPage - 1)) return {EINVAL_, true};
        const auto start = round_down(base), end = round_up(rawEnd);
        const auto count = (end - start) / kPage;
        if (!accessible(vec, count, 2)) return {EFAULT_, true};
        // Walk the resident map once. A query must not fault in cold
        // resources or cache pages. Only the output vector needs access.
        auto it = pages.lower_bound(start);
        std::array<uint8_t, 256> chunk;
        uint64_t written = 0;
        for (auto p = start; p < end;) {
            size_t n = size_t(std::min<uint64_t>(chunk.size(), (end - p) / kPage));
            for (size_t i = 0; i < n; ++i, p += kPage) {
                uint8_t flags = anonymous;
                if (it != pages.end() && it->first == p) {
                    const auto& page = it++->second;
                    flags = page.fileBacked ? 0 : anonymous;
                    if (page.resident()) flags |= incore;
                } else if (memory.onStack(p, kPage)) {
                    flags |= incore;
                } else if (cache && cache->overlaps(p, kPage)) {
                    // The reserved shared region includes unmapped gaps.
                    unsigned prot, maximum;
                    if (cache->permissions(p, prot, maximum)) flags = 0;
                }
                chunk[i] = flags;
            }
            memory.write(vec + written, chunk.data(), n);
            written += n;
        }
        return {0};
    }

    Result advise(uint64_t base, uint64_t length, int behavior) {
        using namespace idroid::darwin;
        // XNU bsd/sys/mman.h. Like iDroid, keep FREE and FREE_REUSABLE
        // contents until there is pressure. ZERO is an immediate guarantee.
        constexpr int reusable = 7, reuse = 8, zero = 11;
        if ((behavior < 0 || behavior > 5) && behavior != reusable && behavior != reuse && behavior != zero)
            return {EINVAL_, true};
        if (!length) return {0};
        if (!range_in_guest(base, length)) return {EINVAL_, true};
        auto start = round_down(base), end = round_up(base + length);
        // Non-destructive hints only require a fully mapped range. The
        // reservation index includes PROT_NONE and lazy media, and removeSpan()
        // splits it on partial unmap. A miss may still be a dyld mapping.
        const bool account = (behavior == reusable || behavior == reuse) &&
                             membership.memoryLimitMB && memory.canPageIn();
        bool covered = false;
        if (behavior != zero) {
            covered = covers(occupied, start, end);
            if (covered && !account) return {0};
        }
        // Validate the entire request before changing even the first page.
        // In particular, never zero a Windows shared file or loader memory.
        for (auto p = start; !covered && p < end; p += kPage) {
            auto it = pages.find(p);
            if (it == pages.end()) {
                if (covers(coldAnonymous, p, p + kPage)) continue;
                Page rights{};
                if (!cache || !cache->permissions(p, rights.prot, rights.maximum)) return {EINVAL_, true};
                if (behavior == zero) return {EPERM_, true};
                continue;
            }
            const auto& page = it->second;
            if (behavior == zero) {
                if (!(page.prot & 2) || !page.releasable) return {EPERM_, true};
                if (page.view || page.media) return {ENOTSUP_, true};
            }
        }
        if (account) {
            // Like vm_map_reusable_pages, retain the bytes but stop billing
            // previously touched private anonymous pages until reuse or a
            // write. A plain MADV_FREE does not make a page reusable.
            for (auto it = pages.lower_bound(start); it != pages.end() && it->first < end; ++it) {
                auto& page = it->second;
                if (behavior == reuse) {
                    if (page.charge == Charge::reusable) chargePrivate(it->first, page);
                } else if (page.charge == Charge::privatePage && page.releasable && (page.prot & 2) &&
                           !page.fileBacked && !page.permanent && !page.sharedAnonymous && !page.purgeState &&
                           !page.view && !page.media) {
                    memory.rearmWrite(it->first);
                    page.charge = Charge::reusable;
                    --chargedPages;
                }
            }
        } else if (behavior == zero) {
            static constexpr std::array<uint8_t, kPage> empty{};
            for (auto it = pages.lower_bound(start); it != pages.end() && it->first < end; ++it)
                if (!it->second.reservedOnly) memory.write(it->first, empty.data(), empty.size());
        }
        return {0};
    }

    Result syncMapping(uint64_t base, uint64_t length, uint32_t flags) {
        using namespace idroid::darwin;
        constexpr uint32_t async = 1, sync = 0x10;
        if (!length || base % kPage || base >= guest_hi() || length > guest_hi() - base ||
            (flags & (async | sync)) == (async | sync)) return {EINVAL_, true};
        if (flags & ~(async | sync)) return {ENOTSUP_, true};
        // Check the whole interval before writing anything. Cold anonymous
        // spans, private copies and IPC objects have no file to write back.
        const auto end = base + round_up(length);
        if (!covers(occupied, base, end)) return {ENOMEM_, true};
        auto it = pages.lower_bound(base);
        while (it != pages.end() && it->first < end) {
            auto start = it->first;
            const auto& view = it->second.view;
            auto writer = std::get_deleter<Files::FileWriter>(view);
            ++it;
            if (!writer) continue;
            uint64_t bytes = kPage;
            while (it != pages.end() && it->first == start + bytes && it->first < end &&
                   sameViewAt(view, it->second.view, bytes)) {
                bytes += kPage;
                ++it;
            }
            // FlushViewOfFile initiates writeback. Synchronous msync also
            // waits for the file buffers, including the volume metadata.
            if (!FlushViewOfFile(view.get(), SIZE_T(bytes)) ||
                (!(flags & async) && !FlushFileBuffers(writer->handle.get()))) return {EIO_, true};
        }
        return {0};
    }

    Result change(uint64_t base, uint64_t length, uint64_t prot, bool release) {
        using namespace idroid::darwin;
        if (base % kPage || !length || length > (release ? guest_hi() : maxMapped) || (!release && prot > 7))
            return {EINVAL_, true};
        auto size = round_up(length);
        if (release) {
            if (!range_in_guest(base, size)) return {ENOMEM_, true};
            if (coldOverlap(base, base + size)) {
                if (!covers(occupied, base, base + size)) return {ENOMEM_, true};
            } else if (!accessible(base, size, 0, true, true)) return {ENOMEM_, true};
            if (machChange({idroid::ipc::kTaskName, base, size}, true) != krSuccess)
                return {EACCES_, true};
        } else {
            if (base >= guest_hi() || size > guest_hi() - base) return {ENOMEM_, true};
            auto status = protectPages<true>(base, size, unsigned(prot), false);
            if (status == krAddress) return {ENOMEM_, true};
            if (status != krSuccess) return {EACCES_, true};
        }
        return {0};
    }

public:
    // One Windows app process hosts one guest. PID 1 is reserved for launchd.
    explicit Process(Memory& mem) : ports(GetCurrentProcessId()), memory(mem) {}
    // Only the verified system launchd can own a policy. This site is the
    // return from xpc_retain, before the first import of these services.
    bool prepareRegistration(uint64_t header) {
        using R = system_process::LaunchdRegistration;
        if (!servicePolicy || servicePolicy->rules().empty()) return false;
        const bool supported = servicePolicy->supportsActivations() &&
            R::matchesImage(header, [this](uint64_t addr, void* out, size_t size) { return copyIn(addr, out, size); });
        if (ports.trace || system_process::bootMetrics())
            std::fprintf(stderr, "\nservice-registration %s\n", supported ? "ready" : "unsupported");
        return supported;
    }

    // The adapter only supplies an ordinary, non-executable string buffer
    // to guest XPC. All object access and ownership stay with libxpc.
    struct Registration {
        std::optional<system_process::LaunchdRegistration> plan;
        uint64_t key = 0;
    };
    std::optional<system_process::LaunchdRegistration::Call> registrationCall(Registration& state, uint64_t value) {
        auto& plan = state.plan;
        bool valid = true;
        if (!plan) {
            plan.emplace(servicePolicy->rules(), value);
            if (mapAnonymous(state.key, kPage, 0, 1, 3, 3))
                throw std::runtime_error("cannot allocate launchd registration key");
        } else {
            valid = plan->complete(value, [this](uint64_t address, const std::string& label) {
                std::array<char, 256> text{};
                return label.size() < text.size() && copyIn(address, text.data(), label.size() + 1) &&
                       !std::memcmp(text.data(), label.c_str(), label.size() + 1);
            });
        }
        if (valid && !plan->done()) {
            auto call = plan->call();
            // Keys are complete std::strings or string literals.
            if (call.key.size() >= kPage || !copyOut(state.key, call.key.data(), call.key.size() + 1))
                throw std::runtime_error("unavailable launchd registration key");
            return call;
        }
        if (machChange({idroid::ipc::kTaskName, state.key, kPage}, true))
            throw std::runtime_error("cannot release launchd registration key");
        if (ports.trace || system_process::bootMetrics()) {
            if (valid)
                std::fprintf(stderr, "\nservice-registration applied definitions=%zu removed=%u deletions=%zu device-tree=%u seymour=%u\n",
                    servicePolicy->rules().size(), plan->removed, plan->deletions(), plan->deviceTree, plan->seymour);
            else {
                const auto key = plan->call().key;
                std::fprintf(stderr, "\nservice-registration mismatch\nservice-registration missing-key=%.*s\n",
                             int(key.size()), key.data());
            }
        }
        plan.reset();
        if (valid) servicePolicy->registrationComplete();
        return std::nullopt;
    }
    void profileRenames(bool enabled) { measureRename = enabled; }
    const mutations::RenameTiming& renameTiming() const { return lastRename; }
    bool bootCpuHeadroomEnabled() const { return cpuHeadroom; }
    system_process::BootRole bootRole() const {
        using Role = system_process::BootRole;
        if (!children || children->limit() <= 64) return Role::ordinary;
        // Both launchd request ports share one workloop. Keep its emulation
        // thread responsive while children contend for host CPU during exec.
        if (canSetSystemSpawnPolicy() && executablePath == "/sbin/launchd") return Role::launchd;
        return idleWorkingSet.role;
    }
    const system_process::BootSession* idroidDisplaySession() const {
        // The small process profile suppresses boot priority changes. Its
        // verified display role is still valid for CPU admission.
        return children && children->idroidProfile() && idleWorkingSet.role == system_process::BootRole::display
            ? &children->session() : nullptr;
    }
    void limitSynchronousWaits(std::chrono::steady_clock::time_point deadline) {
        ports.executionDeadline = files.executionDeadline = deadline;
    }
    bool waiting() const {
        return locks.blocking || ports.blocking || network.blocking ||
            threads[current].signalWait || (!childWaits.empty() && childWaits.contains(current)) ||
            (!overrideWaits.empty() && overrideWaits.contains(current));
    }
    static Result semaphoreResult(uint32_t kr) {
        using namespace idroid::darwin;
        if (!kr) return {0};
        if (kr == 49) return {ETIMEDOUT_, true};
        if (kr == 14) return {EINTR_, true};
        return {EINVAL_, true};
    }
    bool wakePending() const { return !locks.completed.empty() || ports.receiverReady() || ports.exceptionReady(); }
    bool badAccess(uint64_t code, uint64_t address, std::exception_ptr failure) {
        auto tid = threads[current].identifier ? threads[current].identifier : current + 1;
        return ports.raiseException(memory, current, tid, 1, code, address, std::move(failure));
    }
    template<class Resume>
    void resumeExceptions(Resume resume) { ports.resumeExceptions(resume); }
    bool awaitingService() const { return ports.awaitingService(); }
    std::optional<system_process::CriticalExit> criticalChildExit() const noexcept {
        return children ? children->criticalExit() : std::nullopt;
    }
    void checkPortHardLimit(size_t previous) const {
        if (!portHardLimit || previous <= portHardLimit) return;
        const auto count = ports.ipcEntries();
        if (count <= previous) return;
        // XNU reports this via a fatal port after the allocation. There is
        // no resource-report recipient in this system session, so the final
        // reference is released before the worker can return to guest code.
        throw system_process::SignaledExit(system_process::GuestSignal::kill, false,
            "guest IPC port hard limit " + std::to_string(portHardLimit) + " exceeded by PID " +
            std::to_string(ports.selfPid) + " (" + std::to_string(count) + " entries)");
    }
    bool isSuspended() const noexcept {
        return suspendCounter && std::atomic_ref(*suspendCounter).load() > 0;
    }
    // Suspended workers do not enter the normal IPC idle path. Wake only to
    // revalidate the grant here, without resuming any guest instructions.
    void acceptSuspendedIdleExit() {
        if (!idleExit || !idleExit->load(idleExit->request) || !idleExit->isExtension()) return;
        const bool protect = !isSuspended() || children->protectedRole(*idleExit, ports.selfPid) ||
            children->hasChildren() || children->awaitingCriticalExit() || awaitingService();
        if (idleExit->accept(GetTickCount64(), ports.selfPid, std::atomic_ref(*dirtyStatus).load(), protect, true))
            throw system_process::SignaledExit(system_process::GuestSignal::kill, false,
                "idle-exit pid=" + std::to_string(ports.selfPid) + " path=" + executablePath);
    }
    void waitWhileSuspended(std::chrono::steady_clock::time_point deadline, bool cancellable) {
        using namespace std::chrono;
        if (!isSuspended()) return;
        // Register first, then recheck both persistent predicates. A resume
        // or grant before CreateEvent is visible even if no handle existed.
        auto event = children->suspensionEvent(ports.selfPid);
        if (!event) throw std::runtime_error("cannot create worker suspension event");
        while (isSuspended()) {
            const auto now = steady_clock::now();
            if (now >= deadline) throw std::runtime_error("guest reached execution deadline");
            if (auto fatal = criticalChildExit()) throw fatal->failure();
            acceptSuspendedIdleExit();
            // System workers are supervised by their Job and have no cancel
            // callback. Only a callback-only embedder needs a bounded return.
            auto until = cancellable ? std::min(deadline, now + milliseconds(25)) : deadline;
            if (children->awaitingCriticalExit()) {
                children->idleUntil(until, event.get(), wakeTimer.get());
            } else {
                const auto timeout = until == steady_clock::time_point::max() ? INFINITE :
                    DWORD(std::min<int64_t>(ceil<milliseconds>(until - now).count(), INFINITE - 1));
                if (WaitForSingleObject(event.get(), timeout) == WAIT_FAILED)
                    throw std::runtime_error("worker suspension wait failed");
            }
            if (cancellable) return;
        }
    }
    // Only idle CPUs sleep here. A service reply may arrive sooner than
    // either the next guest timer or the process execution deadline.
    void waitForEvent(std::chrono::steady_clock::time_point next,
                      std::chrono::steady_clock::time_point deadline, bool cancellable,
                      std::chrono::steady_clock::time_point* requested = nullptr,
                      std::chrono::steady_clock::time_point beforeWorkTimers = std::chrono::steady_clock::time_point::min()) {
        using namespace std::chrono;
        auto now = steady_clock::now();
        const bool awaitingCritical = children && children->awaitingCriticalExit();
        if (auto fatal = criticalChildExit()) throw fatal->failure();
        if (idleExit && lastIdleRequests != ports.bootRequests() && children->idroidJetsamEnabled()) {
            lastIdleRequests = ports.bootRequests();
            if (!idleExit->isExtension()) idleExit->noteDemand(GetTickCount64());
        }
        if (children && children->limit() > 64 && systemIdentity && ports.selfPid > 1 &&
            !foregroundApplication && now >= idleWorkingSet.nextSample) {
            idleWorkingSet.onWait(now, ports.trace, children->limit() > 176,
                                  ports.bootRequests(), ports.bootRpcActivity());
            now = steady_clock::now();
        }
        if (isSuspended()) return waitWhileSuspended(deadline, cancellable);
        // A parked override can be the last guest thread. Wait for the
        // actual host deadline instead of treating it as a dead scheduler.
        const bool parked = awaitingCritical || !overrideWaits.empty();
        if (!parked && next == steady_clock::time_point::max())
            throw std::runtime_error("no runnable guest threads");
        if (now >= deadline || (!cancellable && !parked && !awaitingService() && next >= deadline))
            throw std::runtime_error("guest wait exceeds execution budget");
        auto wake = std::min(next, deadline);
        if (cancellable) wake = std::min(wake, now + milliseconds(25));
        if (requested) *requested = wake;
        if (wake <= now) return;
        if (awaitingService()) return ports.waitForService(wake);
        // A wake hint only advances the next poll. Queue ownership, guest
        // timeouts and notifications are still resolved by pollWaits().
        auto message = ports.messageEvent();
        if (idleExit && idleExit->load(idleExit->request)) {
            // A wake that raced the last poll must be processed first.
            if (message && WaitForSingleObject(message, 0) == WAIT_OBJECT_0) {
                idleExit->store(idleExit->request, 0);
                ports.messageSignalled();
                return;
            }
            const bool protect = children->protectedRole(*idleExit, ports.selfPid) ||
                children->hasChildren() || awaitingCritical || wake <= steady_clock::now();
            if (idleExit->accept(GetTickCount64(), ports.selfPid, std::atomic_ref(*dirtyStatus).load(), protect))
                throw system_process::SignaledExit(system_process::GuestSignal::kill, false,
                    "idle-exit pid=" + std::to_string(ports.selfPid) + " path=" + executablePath);
        }
        if (children && (awaitingCritical || !childWaits.empty())) {
            if (children->idleUntil(wake, message, wakeTimer.get())) ports.messageSignalled();
            return;
        }
        // Coarse Sleep/Wait timeouts can cost a whole host tick for a short
        // guest delay. Rearming replaces any deadline preempted by a message.
        if (wakeTimer) {
            Workqueue::IdleWait wait;
            wait.include(wakeTimer.get());
            if (message) wait.include(message);
            if (auto input = ports.inputEvent()) wait.include(input);
            const auto firstPeer = wait.count;
            auto dueAt = wake;
            if (beforeWorkTimers > wake && ports.idleBootWorker()) {
                auto limit = std::min({beforeWorkTimers, deadline, ports.nextTimer(),
                                       now + milliseconds(cancellable ? 25 : 1000)});
                if (limit > wake) {
                    auto other = work.nextTimer(&wait);
                    if (wait.count > firstPeer) dueAt = std::min(limit, other);
                }
            }
            using Tick = duration<int64_t, std::ratio<1, 10000000>>;
            auto ticks = ceil<Tick>(dueAt - steady_clock::now()).count();
            if (ticks <= 0) return;
            LARGE_INTEGER due{};
            due.QuadPart = -ticks;
            if (SetWaitableTimer(wakeTimer.get(), &due, 0, nullptr, nullptr, FALSE)) {
                auto result = WaitForMultipleObjects(wait.count, wait.handles, FALSE, INFINITE);
                if (result < WAIT_OBJECT_0 + wait.count) {
                    if (requested) *requested = dueAt;
                    if (result >= WAIT_OBJECT_0 + firstPeer) work.peerSignalled(wait.handles[result - WAIT_OBJECT_0]);
                    else if (message && result == WAIT_OBJECT_0 + 1) ports.messageSignalled();
                    return;
                }
            }
        }
        // Also service window input if high-resolution timers are absent
        // or the current deadline could not be armed.
        auto input = ports.inputEvent();
        if (message || input) {
            auto remaining = ceil<milliseconds>(wake - steady_clock::now()).count();
            if (remaining <= 0) return;
            HANDLE events[] = {message ? message : input, input};
            auto result = WaitForMultipleObjects(message && input ? 2 : 1, events, FALSE,
                                                  DWORD(std::min<int64_t>(remaining, INFINITE - 1)));
            if (message && result == WAIT_OBJECT_0) ports.messageSignalled();
            else if (result == WAIT_FAILED) std::this_thread::sleep_until(wake);
        } else std::this_thread::sleep_until(wake);
    }
    template<class Notify>
    auto pollWaits(Notify notify) {
        if (children && ports.selfPid == 1) children->manageIdleChildren(ports.trace);
        if (auto fatal = criticalChildExit()) throw fatal->failure();
        ports.blocking = locks.blocking = false;
        auto previousEntries = portHardLimit ? ports.ipcEntries(portHardLimit) : 0;
        ports.fireTimers();
        ports.pollInputWake();
        auto watchPointer = ports.pollDigitizer();
        auto next = ports.pollReceivers(*this, [&](size_t thread, uint32_t value) {
            notify(thread, std::exchange(threads[thread].bsdSemaphore, false)
                ? semaphoreResult(value) : Result{value});
            checkPortHardLimit(previousEntries);
            if (portHardLimit) previousEntries = ports.ipcEntries(portHardLimit);
        });
        checkPortHardLimit(previousEntries);
        next = std::min({next, locks.expire(), ports.nextTimer(), network.pollWaits(notify)});
        if (!overrideWaits.empty()) {
            for (auto it = overrideWaits.begin(); it != overrideWaits.end();) {
                if (it->second.until == std::chrono::steady_clock::time_point::max()) {
                    ++it;
                } else if (it->second.until > std::chrono::steady_clock::now()) {
                    next = std::min(next, it->second.until);
                    ++it;
                } else {
                    auto index = it->first;
                    it = overrideWaits.erase(it);
                    notify(index, Result{0});
                }
            }
        }
        if (watchPointer)
            next = std::min(next, std::chrono::steady_clock::now() + std::chrono::milliseconds(8));
        while (!locks.completed.empty()) {
            auto completion = locks.completed.front();
            locks.completed.pop_front();
            notify(completion.thread, completion.result);
        }
        for (auto it = childWaits.begin(); it != childWaits.end();) {
            if (auto result = waitChild(it->second)) {
                auto index = it->first;
                it = childWaits.erase(it);
                notify(index, *result);
            } else {
                next = std::min(next, std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
                ++it;
            }
        }
        return next;
    }
    size_t threadLimit() const { return threads.size(); }
    size_t workerEnd() const { return firstPthread; }
    size_t newPthread() const { return pendingPthread; }
    bool pthreadExited() { return std::exchange(retired, false); }
    uint64_t synchronization() const { return ports.kernel.synchronization; }
    uint64_t restartPC(uint64_t pc) const { return ports.kernel.restartPC(pc); }
    bool atThreadLimit() const {
        return membership.threadLimit &&
            1u + std::count_if(threads.begin() + 1, threads.end(),
                [](const auto& t) { return t.tsd != 0; }) >= membership.threadLimit;
    }
    bool workPending() { return (idleWorkers || !atThreadLimit()) && work.pending(*this); }
    bool beginWorkSlice() { return work.beginSlice(current); }
    bool parallelRunnable(size_t id) const {
        return !suspended(id) && !work.hasCpuBudget(id);
    }
    void endWorkSlice() { work.endSlice(current); }
    bool canResume(size_t index, std::chrono::steady_clock::time_point& wake) {
        return !suspended(index) && work.eligible(index, wake);
    }
    auto nextTimer() const { return std::min(work.nextTimer(), ports.nextTimer()); }
    size_t idleWorkers = 0;
    bool workerReturned() {
        if (!work.takeReturn()) return false;
        ++idleWorkers;
        return true;
    }
    bool suspended(size_t index) const { return threads[index].suspendCount != 0; }
    std::optional<size_t> threadIndex(uint32_t name) const {
        if (!memory.supportsPthreads() || !name) return {};
        for (size_t i = 0; i < threads.size(); ++i)
            if (name == (i == current ? ports.currentThread() : threads[i].port)) return i;
        return {};
    }
    std::vector<uint8_t> threadPolicy(const idroid::ipc::MsgArgs& m, Bytes request) {
        using namespace idroid::gen;
        auto index = threadIndex(m.remote);
        if (!index) return KernelMessages::response(m, -303);
        auto& state = threads[*index];
        auto reply = [&](int32_t kr) { return KernelMessages::response(m, kr); };
        if (request.size() < 40 || (m.bits & 0x80000000u) ||
            field<uint32_t>(request.data() + 24) || field<uint32_t>(request.data() + 28) != 1)
            return reply(-304);
        auto flavor = field<uint32_t>(request.data() + 32);
        auto count = field<uint32_t>(request.data() + 36);
        if (m.id == MIG_thread_policy_get) {
            if (request.size() != 44) return reply(-304);
            auto defaults = field<uint32_t>(request.data() + 40);
            if (!count || (flavor != 1 && flavor != 3)) return reply(4);
            uint32_t value = flavor == 1 ? uint32_t(defaults || state.timeshare) :
                                          uint32_t(defaults ? 0 : state.importance);
            return KernelMessages::response(m, 0, std::array<uint32_t, 3>{1, value, defaults});
        }
        const bool legacy = m.id == MIG_thread_policy;
        if (count > 16 || request.size() != (legacy ? 44u : 40u) + 4 * count) return reply(-304);
        auto value = count ? field<int32_t>(request.data() + 40) : 0;
        if (legacy) {
            // Timeshare, round-robin and FIFO. Darwin limits user priority to 63.
            if (flavor != 1 && flavor != 2 && flavor != 4) return reply(28);
            if (count != (flavor == 2 ? 2u : 1u) || value < 0 || value > 127) return reply(4);
            state.timeshare = flavor == 1;
            state.importance = std::min(value, 63) - 31;
        } else if (flavor == 1 && count <= 1) {
            state.timeshare = !count || value;
            if (state.timeshare) state.importance = 0;
        } else if (flavor == 3 && count == 1) {
            state.importance = std::clamp(value, -127, 127);
        } else return reply(4);
        return reply(0);
    }
    int32_t getThreadState(uint32_t name, ArmThreadState64& state) {
        auto index = threadIndex(name);
        if (!index) return -303;
        return memory.threadState(*index, state) ? 0 : 5;
    }
    int32_t holdThread(uint32_t name, bool suspend) {
        auto index = threadIndex(name);
        if (!index) return -303;
        auto& count = threads[*index].suspendCount;
        if (suspend) {
            if (count == UINT32_MAX) return 6;
            ++count;
        } else {
            if (!count) return 5;
            --count;
        }
        return 0;
    }
    void switchThread(size_t index) {
        threads[current].port = ports.currentThread();
        current = index;
        ports.selectThread(threads.at(current).port);
        memory.threadPointer(threads[current].tsd);
    }

    struct Upcall { uint64_t pc, sp; Args args; };
    Upcall startPthread() {
        pendingPthread = 0;
        return {thread.threadStart, pthreadArguments[4], pthreadArguments};
    }
    Upcall startWorker() {
        // Darwin pthread layout and priority conversion follow iDroid threads.cpp.
        constexpr uint64_t stackSize = 512 * 1024, pthreadOffset = 12 * 1024;
        auto& state = threads[current];
        auto request = work.take(current, *this);
        if (!current || !request) throw std::runtime_error("missing workqueue request");
        bool reuse = state.stack != 0;
        if (reuse) --idleWorkers;
        if (!reuse) {
            auto size = round_up(kPage + stackSize + pthreadOffset + thread.size);
            auto base = freeRange(size, 0, kPage, false);
            if (!base || size > privateAvailable())
                throw std::runtime_error("worker stack exceeds memory budget");
            reserve(base, kPage, 0, {}, false);
            state.stack = base + kPage;
            reserve(state.stack, size - kPage, 3, {}, false);
        }
        auto self = state.stack + stackSize + pthreadOffset;
        state.tsd = self + thread.tsdOffset;
        memory.threadPointer(state.tsd);
        if (!ports.currentThread() && !ports.threadSelf())
            throw std::runtime_error("worker thread port unavailable");
        uint64_t port = ports.currentThread();
        memory.write(state.tsd + thread.portOffset, &port, sizeof port);
        auto pp = request->priority;
        auto bits = (pp >> 8) & 0x3fffu;
        auto qos = bits ? std::countr_zero(bits) + 1u : 4u;
        state.qos = pp;
        unsigned flags = 0x40000 | 0x200000; // NEWSPI, TSD_BASE_SET
        if (reuse) flags |= 0x20000;
        if (request->manager) flags |= 0x100000;
        else {
            flags |= 0x4000 | qos;
            if (pp & 0x80000000) flags |= 0x10000; // overcommit
            if (pp & 0x08000000) flags |= 0x1000000; // cooperative
        }
        auto& events = request->events;
        uint64_t list = 0;
        uint64_t top = self;
        if (!events.empty()) {
            if (events.size() > 16) throw std::runtime_error("oversized kevent batch");
            flags |= 0x80000;
            list = self - 16 * sizeof(Workqueue::Event);
            top = list;
            if (request->loop) {
                flags |= 0x400000; // WQ_FLAG_THREAD_WORKLOOP
                memory.write(list - 8, &request->loop, sizeof request->loop);
                top -= 16;
            }
            auto bottom = top - 32 * 1024;
            for (auto& e : events)
                if (Workqueue::shouldReceive(e)) ports.deliver(*this, e, top, bottom);
            memory.write(list, events.data(), events.size() * sizeof(Workqueue::Event));
        }
        return {thread.workqueueStart, top & ~15ull,
                {self, port, state.stack, list, flags, events.size()}};
    }
    // All guest pthreads can share process RAM. External views and first
    // writes that require resource accounting remain on the owning CPU.
    unsigned parallelProtection(uint64_t base) const {
        auto it = pages.find(base);
        if (it == pages.end()) return 0;
        const auto& p = it->second;
        if (!p.resident() || p.media || p.view || p.purgeState || !(p.prot & 1)) return 0;
        if (p.prot & 4) return (p.prot & 2) ? 0 : p.prot;
        if (p.fileBacked || (membership.memoryLimitMB && p.charge != Charge::privatePage))
            return p.prot & ~2u;
        return p.prot;
    }
    // Lookahead must not fault in memory, bypass first-write accounting or
    // speculate on a view whose backing can change outside this process.
    bool canPreview(uint64_t addr, unsigned rights) const {
        auto it = pages.find(round_down(addr));
        if (it == pages.end()) return false;
        const auto& page = it->second;
        if (!page.resident() || page.media || page.view || page.sharedAnonymous ||
            page.purgeState || (page.prot & rights) != rights) return false;
        if (rights & 4) return !(page.prot & 2);
        return !(page.prot & 4) && (!(rights & 2) ||
            (!page.fileBacked && (!membership.memoryLimitMB || page.charge == Charge::privatePage)));
    }
    std::optional<unsigned> pageProtection(uint64_t addr, bool reading = false, bool writing = false) {
        auto base = round_down(addr);
        auto* it = cachedPage(base);
        if (!it) {
            auto found = pages.find(base);
            if (found == pages.end()) {
                if (!(reading || writing) || !faultAnonymous(base)) return {};
                found = pages.find(base);
            }
            it = &*found;
            rememberPage(it);
        }
        if (it->second.reservedOnly && (reading || writing)) materializeAnonymous(base, it->second);
        if (reading && (it->second.prot & 1) && it->second.source) loadMedia(it->first, it->second);
        if (membership.memoryLimitMB && (it->second.prot & 2)) {
            if (writing) chargePrivate(it->first, it->second);
            if (reading && it->second.charge != Charge::privatePage) return it->second.prot & ~2u;
        }
        return it->second.prot;
    }
    bool pageIn(uint64_t addr, unsigned access) {
        auto base = round_down(addr);
        auto it = pages.lower_bound(base);
        if (it != pages.end() && it->first == base) {
            // A lazy media reservation already has logical permissions but
            // no backing in the CPU page table until its first read.
            if (access != 1 || !it->second.source || !(it->second.prot & 1)) return false;
            loadMedia(base, it->second);
            return true;
        }
        if (!(access & ~3u) && faultAnonymous(base)) return true;
        if (!cache) return false;
        std::array<uint8_t, kPage> page;
        Page rights;
        if (!cachePage(base, rights) || (rights.prot & access) != access) return false;
        if (cachePages >= cachePageLimit)
            throw std::runtime_error("shared cache exceeds resident memory budget (" +
                                     std::to_string(cachePageLimit * kPage / (1u << 20)) + " MiB)");
        const bool snapshot = (rights.maximum & 4) && snapshots.needsCopy(base);
        if ((rights.maximum & 2) || snapshot || !memory.mapImmutableCachePage(base)) {
            if (!cache->readPage(base, page)) return false;
            if (snapshot) {
                bool applied = snapshots.apply(*cache, base, page);
                if (ports.trace) std::fprintf(stderr, " snapshot-format=%s applied=%u\n",
                    base == round_down(PosterSnapshots::gamut) ? "standard" :
                    base == round_down(PosterSnapshots::preview) ? "bitmap" : "png", unsigned(applied));
            }
            memory.map(base, kPage, rights.prot, page);
        }
        rights.fileBacked = true;
        // The TLB fill immediately asks for the live protection. Reuse the
        // insertion position and the same stable node as subsequent refills.
        auto inserted = pages.emplace_hint(it, base, std::move(rights));
        rememberPage(&*inserted);
        ++cachePages;
        if (ports.trace && !(cachePages % 1024))
            std::fprintf(stderr, " resident_pages=%zu cache_pages=%zu\n",
                         pages.size() - mediaPages + loadedMediaPages, cachePages);
        pendingCache.erase(base);
        return true;
    }
    bool exited = false;
    int status = 0;
    uint64_t sp = 0, argv = 0, envp = 0, apple = 0;

    void load(const Image& image, Bytes file, std::span<const std::string> args, const Mounts& paths = {},
              uint64_t mainStackTop = 0, Memory::StartupTranslation* startup = nullptr) {
        files.mount(paths);
        replaceImage = paths.replaceImage;
        network.canDefer = memory.supportsPthreads();
        network.mode = paths.network;
        uniqueInfo.uuid = image.uuid;
        uniqueInfo.unique = paths.processUniqueId ? paths.processUniqueId : system_process::makeProcessUniqueId();
        uniqueInfo.parent = paths.parentUniqueId;
        uniqueInfo.parentVersion = int32_t(paths.parentVersion);
        executablePath = paths.executableName;
        ports.trace = image.trace;
        ports.traceBootIpc = image.trace && paths.traceBootIpc;
        ports.measureSendFailures = paths.systemPid && system_process::bootMetrics();
        if (paths.supervised && !paths.home.empty() && !paths.systemPid && !paths.init)
            ports.joinApplicationSession();
        ports.configurePasteboard(paths.localPasteboard, paths.isolatedPasteboard);
        cache = image.cache;
        snapshots = {paths.systemMode() && cache && cache->mainUuid() == PosterSnapshots::phone,
                     paths.cpuCompositor};
        files.setCacheImageLookup([images = cache](std::string_view path) {
            return images ? images->addressOf(path) : 0;
        });
        loadDynamicRegion(paths);
        if (paths.init) ports.selfPid = 1;
        if (memory.supportsChildWait() && (paths.init || paths.systemChildren || !paths.spawnHelpers.empty())) {
            children = paths.systemChildren;
            if (!children) {
                auto limit = paths.bootProcessLimit ? paths.bootProcessLimit : system_process::Table::defaultProcessLimit;
                children = std::make_shared<system_process::Table>(system_process::Handle{}, limit);
            }
            children->gpuMode = paths.gpuMode;
            children->cpuCompositor = paths.cpuCompositor;
            if (paths.init && paths.idleExit && paths.signing.verifiedInitParent && paths.bootTrust)
                children->enableIdleExit(paths.bootMinimized, ports.trace, !paths.servicePolicy.empty());
            // Headless init creates its child table here. Bind the same lazy
            // index for both launch modes, inherited workers and exec images.
            if (cache && paths.systemMode()) {
                if (paths.init && !children->firmware)
                    children->firmware = std::make_shared<FirmwareIndex>();
                cache->shareNames(children->firmware, paths.sysroot, paths.cache);
            }
            if (!paths.init && !paths.systemChildren) application = &paths;
            processRoot = paths.sysroot;
            systemData = paths.systemData;
            processTrust = paths.bootTrust;
            childInstructions = paths.instructionLimit;
            childTimeout = paths.timeoutMs;
            supervised = paths.supervised;
            childInteractive = paths.interactive;
            systemEnvironment = paths.systemEnvironment;
        }
        if (paths.systemPid) ports.selfPid = paths.systemPid;
        if (paths.notificationService) {
            // The host supervisor may assign an application PID in the
            // Hybrid namespace without taking the System Mode launch path.
            if (paths.init || paths.systemPid || paths.systemParent || paths.isolatedPasteboard || paths.trustServer)
                throw std::runtime_error("cannot combine notification grant with this launch profile");
            ports.selfPid = paths.notificationService->identity.pid;
        }
        sessionId = paths.init ? 0 : paths.systemParent ? paths.systemSession : 1;
        groupId = paths.init ? 0 : paths.systemParent ? paths.systemGroup : 1;
        membership = paths.membership;
        advisoryJetsam = children && children->idroidJetsamEnabled() && paths.systemParent == 1 &&
                         paths.managedImage() && !paths.applicationChild;
        if (advisoryJetsam) children->publishJetsam(ports.selfPid, membership);
        ports.setNameLimits(membership.portSoftLimit, paths.systemPortHardLimit ? 0 : membership.portHardLimit);
        ports.kernel = {image.allImages, bool(image.auth), ports.selfPid};
        ports.kernel.traceServices = paths.traceServices;
        // A system application holds framework resources while allocating
        // its own arenas. Real SwiftUI screens can exceed 256 MiB of mapped
        // firmware alone. Keep the independent per-image and per-request caps.
        if (image.viaDyld && cache) {
            ports.kernel.memorySize = 1ull << 30;
            cachePageLimit = dyldCachePages;
            // Setup reserves ~283 MiB of read-only resources on 24C69.
            // Bound cold mappings separately from the 256 MiB resident cap.
            mediaPageLimit = (320ull << 20) / kPage;
        }
        auto mapSegments = [&] {
            for (size_t index = 0; index < image.segments.size(); ++index) {
                const auto& s = image.segments[index];
                if (cache && cache->overlaps(s.base, round_up(s.size)))
                    throw std::runtime_error("image overlaps dyld shared region");
                auto maximum = (s.protection & 4) ? s.protection : (s.maximum & 3);
                reserve(s.base, round_up(s.size), s.protection, image.segmentData(index, file), false,
                        maximum, {}, {}, s.bytes != 0);
            }
        };
        // Until the first commpage mapping, host setup only queries constant
        // backend capabilities. All guest memory remains with the translator.
        if (startup) {
            mapSegments();
            startup->grant();
        }
        if (paths.notificationService) {
            if (!ports.adoptNotificationService(*paths.notificationService))
                throw std::runtime_error("cannot attach inherited notification service");
            uniqueInfo.version = int32_t(ports.kernel.auditVersion);
        }
        // Pin sysctl and IODeviceTree to the same verified system profile.
        auto hardware = Sysctls::Hardware::generic;
        if (paths.bootTrust && (paths.signing.flags & codesign::bootStatusPlatform)) {
            if (paths.systemMode() && paths.bootTrust->matchesSystemLaunchProfile())
                hardware = Sysctls::Hardware::d27ap;
            ports.enableIOKit(hardware == Sysctls::Hardware::d27ap,
                              children ? children->surfaceCounter() : nullptr);
            ports.kernel.trustedCodeHash = [trust = paths.bootTrust](Bytes bytes) {
                codesign::CdHash hash{};
                if (bytes.size() != hash.size()) return false;
                std::copy(bytes.begin(), bytes.end(), hash.begin());
                return trust->member(hash).has_value();
            };
        }
        if (paths.init || paths.systemParent) {
            if (paths.init && !paths.servicePolicy.empty()) {
                if (!paths.signing.verifiedInitParent || !paths.signing.systemServiceLauncher ||
                    !paths.bootTrust || ports.selfPid != 1 || executablePath != "/sbin/launchd")
                    throw std::runtime_error("service policy requires verified system launchd");
                servicePolicy = std::make_unique<system_process::ServicePolicy>(paths.servicePolicy,
                    system_process::LaunchdActivations(image.uuid, image.header));
                if (children && system_process::idroidVolume(paths.systemData)) children->markIdroidProfile();
                if (ports.trace || system_process::bootMetrics())
                    std::fprintf(stderr, "\nservice-policy enabled=1\nservice-policy activations=%s\n",
                        servicePolicy->supportsActivations() ? "24C69" : "unsupported");
            }
            if (paths.init && paths.signing.verifiedInitParent && paths.signing.systemServiceLauncher) {
                ports.enableServiceLauncher([this](uint32_t pid) -> std::optional<BootAudit> {
                    if (!children || !canSetSystemSpawnPolicy()) return {};
                    system_process::QueryIdentity child;
                    auto result = children->signing(pid, child, system_process::SigningQuery::status, true);
                    if (result.error || child.info.parentPid != ports.selfPid || child.info.pid != pid) return {};
                    return BootAudit{pid, child.info.credentials.uid, child.info.credentials.gid, child.auditVersion};
                });
                if (children && children->limit() > 64) ports.enableActiveBootPolling();
            }
            if (!paths.applicationChild) {
                credentials = paths.credentials;
                if (children && files.hasSystemData()) files.setDataIdentity(children->sharedMemory(), *credentials, image.trace);
                if (paths.init && paths.signing.verifiedInitParent && paths.signing.systemServiceLauncher &&
                    hardware == Sysctls::Hardware::d27ap && children && files.hasSystemData()) {
                    const auto dir = files.prepareSystemKeychainDirectory();
                    if (dir.error && dir.value != idroid::darwin::EEXIST_)
                        std::fprintf(stderr, "system-data mkdir Keychains errno=%u\n", unsigned(dir.value));
                }
                launchPersona = paths.launchPersona;
                foregroundApplication = paths.foregroundApplication;
                ports.kernel.uid = credentials->uid;
                ports.kernel.gid = credentials->gid;
                ports.kernel.auditVersion = paths.systemAuditVersion;
                uniqueInfo.version = int32_t(paths.systemAuditVersion);
                portHardLimit = paths.systemPortHardLimit;
                systemIdentity = paths.systemIdentity;
                dirtyStatus = systemIdentity ? &systemIdentity->dirtyStatus : nullptr;
                if (children && ports.selfPid > 1 && paths.systemParent == 1) {
                    suspendCounter = children->workerSuspendCounter(ports.selfPid);
                    if (auto slot = children->idleSlot(ports.selfPid)) {
                        slot->reset();
                        if (advisoryJetsam) {
                            jetsamSlot = slot;
                            slot->publishActivity(ports.selfPid, dirtyStatus ? std::atomic_ref(*dirtyStatus).load() : 0);
                        }
                        const bool extension = advisoryJetsam && (paths.systemService || paths.systemWidget) &&
                            system_process::idleExitExtension(executablePath, paths.membership.jetsamRelaunchHint);
                        // APP_DEFAULT extensions start foreground. Register
                        // their image now and use the live role at each grant.
                        if (dirtyStatus && !paths.signing.serviceProxy &&
                            (extension || !foregroundApplication) && paths.bootTrust && paths.systemBootstrap &&
                            (paths.signing.flags & codesign::bootStatusPlatform) &&
                            (extension || (paths.systemService &&
                                system_process::idleExitDaemon(executablePath, paths.membership.jetsamRelaunchHint)))) {
                            slot->begin(executablePath, GetTickCount64(), extension);
                            idleExit = slot;
                        }
                    }
                }
            }
            processSigning = paths.signing;
            constexpr auto verified = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
            if ((paths.signing.flags & verified) == verified && !paths.signing.derEntitlementsError &&
                !paths.signing.derEntitlements.empty()) {
                auto policy = codesign::fileSandboxEntitlements(Bytes(paths.signing.derEntitlements));
                files.setContainerBypass(policy.bypass);
                for (auto& path : policy.read) files.addSandboxException(path, false);
                for (auto& path : policy.write) files.addSandboxException(path, true);
            }
            if (children && paths.systemPid) containerUpdate = children->containerSlot(ports.selfPid);
            tccProfileAvailable = hardware == Sysctls::Hardware::d27ap && files.hasSystemData() &&
                codesign::eligibleForTccProfile(paths);
            ports.kernel.parentPid = paths.systemParent;
            threads[0].signalMask = paths.systemSignalMask;
            login = paths.systemLogin;
            if (paths.registeredMemory) ports.adoptRegisteredEntry(paths.registeredMemory);
            if (!paths.applicationChild) {
                ports.kernel.bootstrapPort = 0;
                if (paths.systemBootstrap)
                    ports.adoptChildBootstrap(*paths.systemBootstrap, paths.registeredBootstrap);
                if (paths.managedImage() && paths.systemParent == 1 && paths.systemBootstrap &&
                    !paths.signing.serviceProxy && (paths.signing.flags & codesign::bootStatusPlatform)) {
                    ProcBsdInfo bsd{};
                    describeBsd(bsd); // Missing start time must not prevent signing publication.
                    ports.publishServiceImage(system_process::PeerImage::encode(
                        paths.signing, ports.selfPid, paths.systemAuditVersion, launchPersona, executablePath, bsd),
                        paths.systemBootstrap->publishedVersion);
                    if (!paths.metalBundle.empty() && children) {
                        const bool defer = children->limit() > 64 && (paths.systemService || paths.systemWidget) &&
                            paths.signing.identifier != "com.apple.springboard" &&
                            paths.signing.identifier != "com.apple.backboardd" &&
                            paths.signing.identifier != "com.apple.runningboardd";
                        auto start = defer ? gpu::Client::Start::firstCommand : gpu::Client::Start::immediate;
                        if (ports.enableMetal(children->graphics, start) && ports.trace)
                            std::fprintf(stderr, "%s pid=%u path=%s adapter=%s\n",
                                         defer ? "system-gpu-deferred" : "system-gpu", ports.selfPid,
                                         executablePath.c_str(), ports.kernel.gpuName.c_str());
                    } else if (paths.cpuCompositor && children && paths.systemService &&
                               credentials->uid == 501 && credentials->gid == 501 &&
                               system_process::graphicsAccess(paths.gpuMode, true, executablePath, paths.signing)
                                   == system_process::GraphicsAccess::pixels) {
                        if (ports.enableSurfaceSync(children->graphics) && ports.trace)
                            std::fprintf(stderr, "system-gpu-sync pid=%u path=%s\n", ports.selfPid, executablePath.c_str());
                    }
                    // Use the display thread's host scheduling class during
                    // foreground system app execution. bootRole() still
                    // excludes the pinned small-process baseline.
                    if (paths.systemApplication) {
                        idleWorkingSet.role = system_process::applicationBootRole(paths);
                        if (children && children->limit() > 64 && idleWorkingSet.role == system_process::BootRole::display)
                            ports.enableActiveBootPolling(true);
                    }
                    // Dependencies of the display handshake and application map.
                    if (paths.systemService && children && children->limit() > 64 &&
                        hardware == Sysctls::Hardware::d27ap) {
                        cpuHeadroom = paths.systemParent == 1 && system_process::bootCpuHeadroom() &&
                                      system_process::BootCpuPlacement::available();
                        idleWorkingSet.role = system_process::expandedServiceRole(
                            executablePath, paths.signing, *credentials, cpuHeadroom);
                    }
                    constexpr codesign::CdHash runningBoardHash{
                        0x3c,0xfe,0xe5,0x97,0x33,0x08,0xb4,0xfb,0xc1,0x14,0x71,0x02,0x36,0xfb,0xf4,0x2b,0x00,0x93,0x5e,0x7a};
                    if (paths.systemService && paths.bootTrust && paths.systemMode() &&
                        executablePath == "/usr/libexec/runningboardd" && paths.signing.identifier == "com.apple.runningboardd" &&
                        !credentials->uid && !credentials->gid && paths.signing.cdHash == runningBoardHash &&
                        paths.bootTrust->matchesSystemLaunchProfile()) {
                        idleWorkingSet.role = system_process::BootRole::display;
                        ports.enableTaskNameBroker();
                    }
                    if (paths.systemService && paths.bootTrust && paths.systemMode() &&
                        system_process::PosterDirectory::snapshotIssuer(executablePath, paths.signing) &&
                        credentials->uid == 501 && credentials->gid == 501 &&
                        paths.bootTrust->matchesSystemLaunchProfile()) {
                        idleWorkingSet.role = system_process::BootRole::display;
                        ports.enableForegroundReceiver();
                        if (children && children->limit() > 64) ports.enableActiveBootPolling();
                    }
                    if (paths.systemService && children && children->panel && executablePath == "/usr/libexec/backboardd" &&
                        paths.signing.identifier == "com.apple.backboardd" && credentials->uid == 501 &&
                        credentials->gid == 501) {
                        idleWorkingSet.role = system_process::BootRole::display;
                        ports.kernel.initiallyBlank = [panel = children->panel] { return panel->initiallyBlank(); };
                        ports.kernel.clearScanout = [panel = children->panel, pid = ports.selfPid,
                            version = paths.systemAuditVersion](uint32_t previous, uint32_t token) {
                            return panel->clear(pid, version, previous, token);
                        };
                        ports.kernel.scanout = [this, panel = children->panel, pid = ports.selfPid,
                            version = paths.systemAuditVersion, log = ports.trace]
                            (Frame frame, uint32_t token, uint32_t surface) {
                            system_process::BootPanel::Stamp stamp{pid, version, token, surface, 0};
                            if (!panel->publish(frame, stamp)) return false;
                            idleWorkingSet.presented = true;
                            if (log) std::fprintf(stderr, "\nsystem-scanout pid=%u version=%u token=%u surface=%u "
                                "size=%ux%u sequence=%u\n", pid, version, token, surface,
                                frame.width, frame.height, stamp.sequence);
                            if (log && frame.gpuTicket) std::fprintf(stderr,
                                "system-gpu scanout pid=%u sequence=%u ticket=%llu\n", pid, stamp.sequence,
                                static_cast<unsigned long long>(frame.gpuTicket));
                            return true;
                        };
                    }
                }
                if (children && children->limit() > 64 && paths.systemParent == 1 && !foregroundApplication &&
                    idleWorkingSet.role != system_process::BootRole::display)
                    ports.enableIdleBootPolling();
                if (system_process::bootMetrics() && idleWorkingSet.role == system_process::BootRole::launchServices)
                    manifestSamples.emplace();
                if ((ports.trace || system_process::bootMetrics()) && paths.systemPid)
                    std::fprintf(stderr, "system-image pid=%u parent=%u uid=%u gid=%u version=%u platform=%u path=%s\n",
                        ports.selfPid, paths.systemParent, credentials->uid, credentials->gid, paths.systemAuditVersion,
                        unsigned(bool(paths.signing.flags & codesign::bootStatusPlatform)), executablePath.c_str());
            }
        }
        if (image.viaDyld && cache) {
            if (!paths.init) ports.enableTrust(paths.systemTrust, paths.trustServer);
            if (!paths.init && !paths.systemPid && !paths.home.empty() && !paths.trustServer) {
                ports.enableKeychain();
                auto der = codesign::applicationDeclarations(file);
                if (!der.empty() && der.size() <= Mounts::Signing::maxDerEntitlements)
                    applicationDeclarations.assign(der.begin(), der.end());
            }
        }
        if (paths.npu) ports.enableNpu(paths.npu);
        ports.setDisplay(paths.display, paths.bundleIdentifier, paths.present, paths.pollPointer, paths.pollInput,
                         paths.pickDocument, paths.visibility, paths.inputWaiting,
                         paths.systemMode() ? nullptr : paths.inputWake);
        if (!paths.systemMode() && ports.kernel.presentPort) {
            ports.kernel.playAudio = paths.playAudio;
            ports.kernel.clearTexture = paths.clearTexture;
            ports.kernel.gpuCommand = paths.gpuCommand;
            ports.kernel.gpuScanout = paths.gpuScanout;
            if (paths.metalPlugin && paths.clearTexture) {
                ports.enableMetal();
                ports.kernel.gpuName = paths.gpuName;
            }
        }
        snapshots.bitmapPreview = cache && cache->mainUuid() == PosterSnapshots::phone && !ports.kernel.gpuService;
        // Only the verified compositor acquired scanout above. Device
        // registration also needs the logical display installed by setDisplay.
        if (ports.kernel.scanout && children && children->panel && children->panel->touchEnabled()) {
            auto panel = children->panel;
            auto pid = ports.selfPid;
            auto version = paths.systemAuditVersion;
            auto enabled = ports.enableDigitizer(
                [panel, pid, version](bool enable) { return panel->setPointerSubscription(pid, version, enable); },
                [panel, pid, version] { return panel->popPointer(pid, version); });
            if (ports.trace) std::fprintf(stderr, "%s-hid pid=%u version=%u device=%x enabled=%d\n",
                panel->windowEnabled() ? "window" : "test", pid, version, ports.kernel.digitizer, int(enabled));
            if (enabled && panel->windowEnabled()) {
                ports.kernel.panelPower = [panel, pid, version](uint32_t token) {
                    panel->panelPower(pid, version, token);
                    if (system_process::bootMetrics())
                        std::fprintf(stderr, "\nwindow-power pid=%u version=%u off_token=%u tick=%llu\n",
                                     pid, version, token, (unsigned long long)GetTickCount64());
                };
                auto button = ports.enablePowerButton(
                    [panel, pid, version](bool enable) { return panel->setButtonSubscription(pid, version, enable); },
                    [panel, pid, version] { return panel->popButton(pid, version); });
                if (ports.trace) std::fprintf(stderr, "window-power pid=%u version=%u device=%x enabled=%d\n",
                                              pid, version, ports.kernel.powerButton, int(button));
            }
        }
        for (auto address : {kCommpage, kCommpageRo}) {
            if (cache && cache->overlaps(address, kPage))
                throw std::runtime_error("shared cache overlaps commpage");
            auto data = idroid::commpage::page(address == kCommpage, ports.kernel.memorySize,
                                                bool(image.auth), memory.hasThreadPointer());
            if (address == kCommpage) {
                Sysctls::SystemVersion systemVersion{};
                if (!paths.sysroot.empty()) {
                    systemVersion = Sysctls::readSystemVersion(files);
                    if (!paths.systemMode() && systemVersion.productName == "iPhone OS")
                        hardware = Sysctls::Hardware::d27ap;
                }
                sysctls.configure(data, bool(image.auth), children ? int32_t(children->limit()) : 1,
                                  paths.systemMode() ? &files : nullptr, paths.systemMode() ? children.get() : nullptr,
                                  hardware);
                if (!paths.sysroot.empty()) sysctls.applySystemVersion(systemVersion);
                if (startup) startup->finish();
            }
            reserve(address, kPage, 1, data, false);
        }
        if (!startup) mapSegments();
        const uint64_t bottom = guest_hi() - image.stack;
        stackBottom = bottom;
        if (cache && cache->overlaps(bottom, image.stack)) throw std::runtime_error("stack overlaps cache");
        reserve(bottom, image.stack, 3, {}, false);
        sp = guest_hi();
        auto push = [&](const void* data, uint64_t n) {
            if (n > sp - bottom) throw std::runtime_error("arguments exceed guest stack");
            memory.write(sp -= n, data, n);
            return sp;
        };
        std::vector<uint64_t> pointers{image.header, args.size()};
        for (auto& arg : args) pointers.push_back(push(arg.c_str(), arg.size() + 1));
        pointers.push_back(0);
        if (!paths.home.empty()) {
            // Keep libc and Core Foundation on the same guest-only paths
            // as the container prepared by the launcher (ioswine tools/qrun).
            auto home = std::string(Mounts::data.substr(0, Mounts::data.size() - 1));
            for (const auto& entry : {"HOME=" + home, "CFFIXED_USER_HOME=" + home, "TMPDIR=" + home + "/tmp/"})
                pointers.push_back(push(entry.c_str(), entry.size() + 1));
        }
        if (files.hasRuntime()) {
            // ioswine's local keyboard path. The out-of-process keyboard
            // manager is absent in the per-application bootstrap namespace.
            constexpr char localKeyboard[] = "FEATUREFLAGS_DISABLED=UIKit/keyboard_oop";
            constexpr char uiPreferences[] = "FEATUREFLAGS_ENABLED=UIKit/UIPreferences";
            std::string library = "DYLD_INSERT_LIBRARIES=";
            for (auto name : paths.runtimeLibraries) {
                if (name == Mounts::uiLibrary) {
                    pointers.push_back(push(localKeyboard, sizeof localKeyboard));
                    pointers.push_back(push(uiPreferences, sizeof uiPreferences));
                }
                if (library.back() != '=') library += ':';
                library += Mounts::runtimeRoot;
                library += name;
            }
            pointers.push_back(push(library.c_str(), library.size() + 1));
            if (paths.interactive) {
                constexpr char interactive[] = "IUWP_INTERACTIVE=1";
                pointers.push_back(push(interactive, sizeof interactive));
            }
            if (image.trace) {
                constexpr char diagnostics[] = "IUWP_TRACE=1";
                pointers.push_back(push(diagnostics, sizeof diagnostics));
            }
        }
        for (const auto& entry : paths.environment)
            pointers.push_back(push(entry.c_str(), entry.size() + 1));
        pointers.push_back(0);
        auto appleIndex = pointers.size();
        if (image.viaDyld && !args.empty()) {
            auto path = "executable_path=" + (paths.systemPid ? paths.executableName : args.front());
            pointers.push_back(push(path.c_str(), path.size() + 1));
            if (paths.nanoAllocator) {
                constexpr char engage[] = "MallocNanoZone=1";
                pointers.push_back(push(engage, sizeof engage));
            }
            if (image.auth && !image.arm64e) {
                constexpr char policy[] = "ptrauth_disabled=1";
                pointers.push_back(push(policy, sizeof policy));
            }
            auto add = [&](const char* key, std::initializer_list<uint64_t> values) {
                std::string item(key);
                char separator = '=';
                for (auto value : values) {
                    char hex[24];
                    std::snprintf(hex, sizeof hex, "%c0x%llx", separator, (unsigned long long)value);
                    item += hex;
                    separator = ',';
                }
                pointers.push_back(push(item.c_str(), item.size() + 1));
            };
            auto addFile = [&](const char* key, const std::filesystem::path& filePath, const std::string& guest) {
                if (filePath.empty()) return;
                auto [dev, ino] = files.remember(filePath, guest);
                add(key, {dev, ino});
            };
            uint64_t entropy[4];
            if (!randomBytes(entropy, sizeof entropy)) throw std::runtime_error("cannot initialize guest entropy");
            // Native dyld consumes the argument vector on a Windows fiber.
            // Stack walkers need the bounds of that execution stack.
            auto top = mainStackTop ? mainStackTop : guest_hi();
            add("main_stack", {top, image.stack, top - image.stack, 0});
            add("ptr_munge", {entropy[0]});
            add("stack_guard", {entropy[1] & ~uint64_t(255)});
            add("malloc_entropy", {entropy[2], entropy[3]});
            add("th_port", {ports.threadSelf()});
            if (paths.executableIdentity) {
                auto [dev, ino] = files.remember(*paths.executableIdentity, args.front());
                add("executable_file", {dev, ino});
            } else addFile("executable_file", paths.executable, args.front());
            addFile("dyld_file", paths.interpreter, image.interpreter);
            if (auto hash = executableBootHash(file, paths.systemMode() ? children.get() : nullptr); !hash.empty())
                pointers.push_back(push(hash.c_str(), hash.size() + 1));
        }
        pointers.push_back(0);
        if (pointers.size() % 2) pointers.push_back(0);
        sp &= ~uint64_t(15);
        push(pointers.data(), pointers.size() * sizeof(uint64_t));
        argv = sp + 16;
        envp = argv + (args.size() + 1) * sizeof(uint64_t);
        apple = sp + appleIndex * sizeof(uint64_t);
    }

    static idroid::gen::TrapName trapName(int32_t number) {
        using namespace idroid::gen;
        auto table = number < 0 ? std::span<const TrapName>(kMach) : std::span<const TrapName>(kBsd);
        auto index = number < 0 ? uint64_t(-int64_t(number)) : uint64_t(number);
        return index < table.size() ? table[index] : TrapName{};
    }
    Result invoke(uint64_t pc, int32_t number, const Args& args) {
        if (ports.trace) {
            auto entry = trapName(number);
            // One stderr write for the header and all arguments. Keep the
            // prefix visible before dispatch, including on a blocking call.
            char fields[8 * 17];
            auto end = fields;
            for (size_t i = 0; i < std::min<size_t>(args.size(), entry.nargs); ++i) {
                *end++ = ' ';
                end = std::to_chars(end, fields + sizeof fields, args[i], 16).ptr;
            }
            std::fprintf(stderr, "pc=%llx %s[%d]%.*s", (unsigned long long)pc,
                         entry.name ? entry.name : "trap", number, int(end - fields), fields);
        }
        const auto previousEntries = portHardLimit ? ports.ipcEntries(portHardLimit) : 0;
        auto result = syscall(number, args);
        if (ports.trace) {
            if (waiting()) std::fprintf(stderr, " -> waiting thread=%zu\n", current + 1);
            else std::fprintf(stderr, " -> %s%llx\n", result.error ? "errno " : "",
                              (unsigned long long)result.value);
        }
        checkPortHardLimit(previousEntries);
        return result;
    }

    Result syscall(int32_t number, Args a) {
        if (containerUpdate && containerRevision != std::atomic_ref(containerUpdate->revision).load()) {
            BootMemory::Lock lock(*children->sharedMemory(), 100);
            if (!lock.owner) return {idroid::darwin::EAGAIN_, true};
            if (containerUpdate->pid == ports.selfPid && containerUpdate->version == ports.kernel.auditVersion)
                files.setSandboxContainer(containerUpdate->path.data());
            containerRevision = std::atomic_ref(containerUpdate->revision).load();
        }
        using namespace idroid::darwin;
        using namespace idroid::gen;
        using namespace idroid::commpage;
        if (auto fatal = criticalChildExit()) throw fatal->failure();
        ports.fireTimers();
        const auto trap = wsapple::abi::trap_class(uint32_t(number));
        if (trap == wsapple::abi::TRAP_TIME) return {absolute_time()};
        if (number == -M__kernelrpc_mach_vm_allocate_trap) return {machAllocate(a, false)};
        if (number == -M__kernelrpc_mach_vm_purgable_control_trap) return {purgeControl(a)};
        if (number == -M__kernelrpc_mach_vm_map_trap) return {machAllocate(a, true)};
        if (number == -M__kernelrpc_mach_vm_deallocate_trap) return {machChange(a, true)};
        if (number == -M__kernelrpc_mach_vm_protect_trap) return {machChange(a, false)};
        if (number == -M_mach_timebase_info_trap) {
            uint32_t ratio[] = {kTimebaseNumer, kTimebaseDenom};
            return {copyOut(a[0], ratio, sizeof ratio) ? 0u : 1u};
        }
        if (trap == wsapple::abi::TRAP_MACHINE) {
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            switch (uint32_t(a[3])) {
            case 2:
                memory.threadPointer(a[0]);
                threads[current].tsd = a[0];
                return {a[0]};
            case 3: return {threads[current].tsd};
            default: return {ENOSYS_, true};
            }
        }
        if (trap == wsapple::abi::TRAP_MACH) return {ports.trap(*this, -int64_t(number), a)};
        if (!number) {
            number = int32_t(a.front());
            std::shift_left(a.begin(), a.end(), 1);
            a.back() = 0;
        }
        switch (number) {
        case B_abort_with_payload: {
            using system_process::ExitReason;
            auto flags = (a[5] & ExitReason::userFlags) | ExitReason::fromUser | ExitReason::abort;
            if (!(flags & ExitReason::noCrashReport)) flags |= ExitReason::generateCrashReport;
            std::string reason;
            bool hasDescription = a[4] != 0;
            for (uint64_t i = 0; a[4] && i < ExitReason::descriptionLimit; ++i) {
                char ch;
                if (!copyIn(a[4] + i, &ch, 1)) {
                    flags |= ExitReason::failedCopy;
                    hasDescription = false;
                    reason.clear();
                    break;
                }
                if (!ch) break;
                reason.push_back(ch);
            }
            if (reason.size() == ExitReason::descriptionLimit) reason.resize(ExitReason::descriptionLimit - 1);
            std::string printable = reason;
            for (auto& ch : printable) if (static_cast<unsigned char>(ch) < 32) ch = ' ';
            const auto reasonNamespace = uint32_t(a[0]);
            auto message = "guest abort (namespace " + std::to_string(reasonNamespace) +
                ", code " + std::to_string(a[1]) + ") " + printable;
            constexpr auto signal = system_process::GuestSignal::abort;
            if (!(threads[current].signalMask & (1u << (uint32_t(signal) - 1)))) {
                // An abort reason is fatal even with NO_CRASH_REPORT.
                // OS_REASON_SIGNAL uses the reason code for crash policy.
                constexpr uint32_t osReasonSignal = 2; // XNU bsd/sys/reason.h.
                const auto crash = reasonNamespace != osReasonSignal || system_process::isCrashingSignal(uint32_t(a[1]));
                auto requested = uint32_t(a[3]);
                auto size = a[2] ? std::min(requested, ExitReason::payloadLimit) : 0u;
                std::array<uint8_t, ExitReason::payloadLimit> payload;
                if (a[2] && !requested) flags |= ExitReason::badParameters;
                if (a[2] && requested > ExitReason::payloadLimit) flags |= ExitReason::truncatedPayload;
                if (size && !copyIn(a[2], payload.data(), size)) {
                    flags |= ExitReason::failedCopy;
                    hasDescription = false;
                    size = 0;
                }
                ExitReason report{{reasonNamespace, a[1], flags, 0}, {}};
                std::string_view description(reason.c_str(), hasDescription ? reason.size() + 1 : 0);
                report.encode(description, Bytes(payload).first(size));
                throw system_process::SignaledExit(signal, crash, message, std::move(report));
            }
            throw std::runtime_error(message);
        }
        case B_csops: case B_csops_audittoken: {
            using system_process::SigningQuery;
            const auto query = static_cast<SigningQuery>(uint32_t(a[1]));
            const bool audited = number == B_csops_audittoken;
            const auto requestedPid = uint32_t(a[0]);
            const auto pid = requestedPid ? requestedPid : ports.selfPid;
            // Application Mode has no boot credentials. Only let SecTask read
            // the calling application's own declared entitlement blob.
            const bool selfManifest = !processSigning && !applicationDeclarations.empty() &&
                pid == ports.selfPid && query == SigningQuery::derEntitlements;
            if (!processSigning && !selfManifest) return {ENOSYS_, true};
            const bool traceAudit = audited && ports.trace;
            auto auditFailure = [&](Result result, const char* reason) {
                if (traceAudit) std::fprintf(stderr, " audit-reject=%s", reason);
                return result;
            };
            if (audited && !selfManifest) {
                if (traceAudit) std::fprintf(stderr, " audit-caller=%u caller-version=%u caller-parent=%u target-pid=%u",
                    ports.selfPid, ports.kernel.auditVersion, ports.kernel.parentPid, pid);
                if (!ports.kernel.auditVersion) return auditFailure({ENOSYS_, true}, "outside-system-mode");
                if (!(processSigning->flags & codesign::bootStatusPlatform))
                    return auditFailure({EPERM_, true}, "untrusted-caller");
                if (!a[4]) return auditFailure({EINVAL_, true}, "null-token");
                if (query != SigningQuery::status && query != SigningQuery::identifier && query != SigningQuery::cdHash &&
                    query != SigningQuery::teamId && query != SigningQuery::derEntitlements) return auditFailure({ENOTSUP_, true}, "operation");
            }
            if (query == SigningQuery::derEntitlements && !credentials && !selfManifest) return {ENOTSUP_, true};
            system_process::QueryIdentity signing;
            std::array<uint32_t, 8> token{};
            if (audited && !copyIn(a[4], token.data(), sizeof token))
                return auditFailure({EFAULT_, true}, "unreadable-token");
            if (selfManifest) {
                signing.auditVersion = uint32_t(uniqueInfo.version);
                signing.derEntitlementsError = 0;
            } else if (audited && pid > 1 && pid != ports.selfPid && ports.kernel.parentPid == 1 &&
                children && !children->has(pid)) {
                // A delivered sender or a verified broker lookup must match
                // the full token and the current image generation.
                if (token[5] != pid || !system_process::PeerImage::decode(
                        ports.processImage(token), pid, token[7], query, signing))
                    return auditFailure({ESRCH_, true}, "target-outside-scope");
                if (traceAudit) std::fprintf(stderr, " audit-source=boot-peer");
            } else if (pid != ports.selfPid) {
                if (!children) return auditFailure({ESRCH_, true}, "no-child-table");
                auto result = children->signing(pid, signing, query, audited);
                if (result.error) {
                    if (!traceAudit) return result;
                    return auditFailure(result, result.value != ESRCH_ ? "identity-snapshot" :
                        children->has(pid) ? "child-exited" : "target-outside-scope");
                }
            } else {
                signing = system_process::QueryIdentity::from(*processSigning, query, ports.kernel.auditVersion);
            }
            if (audited) {
                if (traceAudit) std::fprintf(stderr, " token-pid=%u token-version=%u target-version=%u",
                    token[5], token[7], signing.auditVersion);
                // As in XNU, these two fields are a lookup key. The supplied
                // token never determines the caller's rights or the target's metadata.
                if (!signing.auditVersion || token[5] != pid || token[7] != signing.auditVersion)
                    return auditFailure({ESRCH_, true}, "target-identity");
                if (!selfManifest && !(signing.flags & codesign::bootStatusPlatform))
                    return auditFailure({EPERM_, true}, "untrusted-target");
                if (ports.trace) std::fprintf(stderr, " audit-pid=%u audit-version=%u", pid, signing.auditVersion);
            }
            if (query == SigningQuery::status) {
                if (a[3] < sizeof signing.flags) return {EINVAL_, true};
                if (ports.trace) std::fprintf(stderr, " flags=%x", signing.flags);
                return copyOut(a[2], &signing.flags, sizeof signing.flags) ? Result{0} : Result{EFAULT_, true};
            }
            if (query == SigningQuery::cdHash) {
                // CS_OPS_CDHASH is fixed-size and refers to this verified image generation.
                if (!audited) return {ENOTSUP_, true};
                if (a[3] != signing.cdHash.size()) return {EINVAL_, true};
                return copyOut(a[2], signing.cdHash.data(), signing.cdHash.size()) ? Result{0} : Result{EFAULT_, true};
            }
            if (query == SigningQuery::derEntitlements) {
                if (signing.derEntitlementsError) return {signing.derEntitlementsError, true};
                const auto& blob = selfManifest ? applicationDeclarations : signing.derEntitlements;
                // XNU returns without copying if the image has no DER and there are no
                // transmuted AMFI entitlements. A short buffer can request the actual size.
                if (blob.empty()) return {0};
                const uint32_t sizeHeader[] = {0, _byteswap_ulong(uint32_t(blob.size()))};
                if (a[3] < sizeof sizeHeader) return {ERANGE_, true};
                if (a[3] < blob.size())
                    return copyOut(a[2], sizeHeader, sizeof sizeHeader) ? Result{ERANGE_, true} : Result{EFAULT_, true};
                if (!copyOut(a[2], blob.data(), blob.size())) return {EFAULT_, true};
                if (ports.trace) std::fprintf(stderr, " der-entitlements-bytes=%zu", blob.size());
                return {0};
            }
            if (query == SigningQuery::teamId) {
                if (!audited) return {ENOTSUP_, true};
                if (auto result = signing.selectTeamId(a[3]); result.error) return result;
            } else if (query != SigningQuery::identifier) return {ENOTSUP_, true};
            if (!signing.identifierBytes) return {ENOENT_, true};
            const auto length = signing.identifierBytes + 9;
            const uint32_t header[] = {0, _byteswap_ulong(length)};
            if (a[3] < sizeof header) return {ERANGE_, true};
            if (!copyOut(a[2], header, sizeof header)) return {EFAULT_, true};
            if (a[3] < length || signing.identifier.size() != signing.identifierBytes) return {ERANGE_, true};
            return copyOut(a[2] + sizeof header, signing.identifier.c_str(), signing.identifier.size() + 1)
                ? Result{0} : Result{EFAULT_, true};
        }
        case B_execve: return execve(a);
        case B_posix_spawn: return spawn(a);
        case B_kill: return signalChild(a, false);
        case B_pid_suspend: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            auto pid = uint32_t(a[0]);
            if (pid <= 1 || pid == ports.selfPid) return {EPERM_, true};
            if (ports.canManageSibling(pid)) return children->peerSuspend(pid);
            if (ports.kernel.uid) return {EPERM_, true};
            return {ESRCH_, true};
        }
        case B_pid_resume: {
            auto pid = uint32_t(a[0]);
            if (children && ports.selfPid > 1 && ports.canManageSibling(pid))
                return children->peerResume(pid);
            return signalChild(a, true);
        }
        case B_terminate_with_payload: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            auto pid = uint32_t(a[0]);
            if (pid <= 1 || pid == ports.selfPid) return {EPERM_, true};
            if (a[3] && a[4] && !accessible(a[3], std::min<uint64_t>(a[4], 4096), 1))
                return {EFAULT_, true};
            if (a[5]) {
                std::string reason;
                if (auto r = copyPath(a[5], reason, 1024, false); r.error) return r;
                if (a[2] == 0x8badf00d && ports.canManageSibling(pid) &&
                    (ports.trace || system_process::bootMetrics())) {
                    const char* event = "unknown";
                    for (auto kind : {"scene-create", "scene-update", "process-launch", "process-exit",
                                      "suspend", "resume", "background-task"}) {
                        if (reason.find(kind) != reason.npos) { event = kind; break; }
                    }
                    std::fprintf(stderr, "\nwatchdog-request pid=%u event=%s\n", pid, event);
                }
            }
            if (ports.selfPid == 1 && !ports.kernel.uid) return children->terminateChild(pid);
            if (ports.canManageSibling(pid)) return children->peerTerminate(pid);
            if (ports.kernel.uid) return {EPERM_, true};
            return {ESRCH_, true};
        }
        case B_wait4: case B_wait4_nocancel:
            if (auto result = waitChild(a)) return *result;
            childWaits.insert_or_assign(current, a);
            return {0};
        case B_exit:
            exited = true;
            status = int(a[0] & 255);
            return {0};
        case B_fileport_makeport: case B_fileport_makefd:
        case B_necp_session_open: case B_necp_session_action: {
            // Guest-only policy metadata. Never open a socket, even when
            // a trusted service creates a session during an offline boot.
            constexpr auto required = codesign::bootStatusSigned | codesign::bootStatusValid |
                                      codesign::bootStatusPlatform;
            if (!credentials || !processSigning ||
                (processSigning->flags & required) != required) return {EPERM_, true};
            DirectoryPort directory{};
            if (number == B_fileport_makefd) {
                if (ports.directoryFromPort(uint32_t(a[0]), directory)) return files.importDirectory(directory);
                if (auto file = ports.dataFromPort(uint32_t(a[0]))) return files.importDataFile(file.release());
                std::array<char, 1024> filePath{};
                for (bool writer : {false, true}) {
                    if (auto file = ports.dataFromPort(uint32_t(a[0]), &filePath, writer)) {
                        auto result = files.importDataFile(file.release(), filePath.data(), writer);
                        if (writer && system_process::bootMetrics())
                            std::fprintf(stderr, "scratch-writer pid=%u errno=%u\n", ports.selfPid,
                                         result.error ? unsigned(result.value) : 0);
                        return result;
                    }
                }
            }
            HANDLE dataFile = nullptr;
            std::string_view filePath;
            bool writer = false;
            const bool exportFile = number == B_fileport_makeport && !files.necp(a[0]);
            if (exportFile) {
                dataFile = files.exportTemp(a[0]);
                if (!dataFile) {
                    writer = files.allowed(a[0], true);
                    if ((dataFile = files.exportNamedFile(a[0], writer))) filePath = files.guestPath(a[0]);
                }
                if (!dataFile) {
                    auto result = files.exportDirectory(a[0], directory);
                    if (result.error) return result;
                }
            } else if (!processSigning->necpPolicies) return {EPERM_, true};
            if (number == B_necp_session_open || number == B_fileport_makefd) {
                if (number == B_necp_session_open && uint32_t(a[0])) return {EINVAL_, true};
                auto policy = number == B_necp_session_open ?
                    ports.createPolicySession() : ports.policyFromPort(uint32_t(a[0]));
                if (!policy.state) return {uint32_t(number == B_necp_session_open ? ENOMEM_ : EINVAL_), true};
                return files.addSocket({}, Necp::policySession(std::move(policy)));
            }
            auto session = files.necp(a[0]);
            if (!session && !exportFile) return {files.contains(a[0]) ? uint32_t(EINVAL_) : uint32_t(EBADF_), true};
            if (number == B_fileport_makeport) {
                if (session && !session->policyStorage().state) return {ENOTSUP_, true};
                if (!accessible(a[1], sizeof(uint32_t), 2)) return {EFAULT_, true};
                auto name = session ? ports.makePolicyPort(session->policyStorage()) :
                            dataFile ? ports.makeDataPort(dataFile, filePath, writer) : ports.makeDirectoryPort(directory);
                if (dataFile && !name) return {ENOTSUP_, true};
                if (!name) return {ENOMEM_, true};
                if (!copyOut(a[1], &name, sizeof name)) {
                    ports.trap(*this, M__kernelrpc_mach_port_deallocate_trap, {idroid::ipc::kTaskName, name});
                    return {EFAULT_, true};
                }
                return {0};
            }
            return session->sessionAction(*this, a);
        }
        case B_pipe: case B_pipe2: case B_kqueue: case B_kevent: case B_kevent64:
        case B_necp_open: case B_necp_client_action:
        case B_socket: case B_connect: case B_connect_nocancel: case B_connectx:
        case B_socketpair: case B_select: case B_select_nocancel: case B_ioctl:
        case B_getsockname: case B_getpeername: case B_getsockopt: case B_setsockopt:
        case B_poll: case B_poll_nocancel: case B_shutdown:
        case B_recvfrom: case B_recvfrom_nocancel: case B_sendto: case B_sendto_nocancel:
        case B_recvmsg: case B_recvmsg_nocancel: case B_sendmsg: case B_sendmsg_nocancel:
            return network.syscall(*this, number, a);
        case B_symlink: {
            std::string target, path;
            if (auto result = copyPath(a[0], target); result.error) return result;
            if (auto result = copyPath(a[1], path); result.error) return result;
            if (ports.trace) std::fprintf(stderr, " symlink-path=%s", path.c_str());
            return files.timezoneLink(target, path);
        }
        case B_readlink: case B_readlinkat: {
            const unsigned base = number == B_readlinkat;
            if (a[base + 2] > INT32_MAX) return {EINVAL_, true};
            std::string path;
            if (auto result = copyPath(a[base], path); result.error) return result;
            std::string_view target;
            auto result = files.readLink(path, base ? int32_t(a[0]) : AT_FDCWD_, target);
            if (result.error) return result;
            auto size = std::min<uint64_t>(target.size(), a[base + 2]);
            if (size && !copyOut(a[base + 1], target.data(), size)) return {EFAULT_, true};
            return {size};
        }
        case B_umask: return {files.setCreationMask(uint32_t(a[0]))};
        case B_open: case B_open_nocancel: return openFile(a[0], uint32_t(a[1]), false, AT_FDCWD_, uint32_t(a[2]));
        case B_open_dprotected_np: case B_openat_dprotected_np: {
            // In the no-passcode system session both C and D are available.
            // Track guest metadata only. No raw access or device encryption.
            const unsigned base = number == B_openat_dprotected_np;
            // The observed atomic-save path supplies -1 in the last slot.
            // Do not silently ignore an additional descriptor or option.
            if (base && a[6] != UINT32_MAX && a[6] != UINT64_MAX) return {ENOTSUP_, true};
            const int32_t dir = base ? int32_t(a[0]) : AT_FDCWD_;
            auto flags = uint32_t(a[base + 1]);
            // PROTECTION_CLASS_DEFAULT (-1) uses the volume default, D.
            auto protection = a[base + 2];
            bool useDefault = protection == UINT32_MAX || protection == UINT64_MAX;
            // XNU retains only ACCESSPERMS after the creation mask.
            // The initial descriptor follows the requested access mode.
            // Reopening an existing object never reapplies this argument.
            auto access = flags & O_ACCMODE_;
            auto mode = files.creationMode(uint32_t(a[base + 4]));
            if ((!useDefault && protection != BootMemory::classD && protection != BootMemory::classC) ||
                a[base + 3] || !(flags & O_CREAT_) ||
                (access != O_WRONLY_ && access != O_RDWR_)) return {ENOTSUP_, true};
            std::string path;
            auto result = copyPath(a[base], path);
            if (result.error) return result;
            auto fd = files.createProtected(path, flags, mode, dir,
                                            protection == BootMemory::classC ? BootMemory::classC : BootMemory::classD);
            if (!fd.error && (flags & O_TRUNC_)) vnodes.fileChanged(files, fd.value, VnodeWatch::attributed);
            return fd;
        }
        case B_chdir: {
            auto fd = openFile(a[0], O_DIRECTORY_, true);
            if (fd.error) return fd;
            auto result = files.changeDirectory(fd.value);
            files.close(fd.value);
            return result;
        }
        case B_fchdir: return files.changeDirectory(a[0]);
        case B_guarded_open_np: {
            // XNU guarded_open_np requires GUARD_DUP and immutable O_CLOEXEC.
            auto guardFlags = uint32_t(a[2]), flags = uint32_t(a[3]);
            if (!(flags & O_CLOEXEC_) || !(guardFlags & 2) || (guardFlags & ~31u)) return {EINVAL_, true};
            uint64_t guard;
            if (!copyIn(a[1], &guard, sizeof guard)) return {EFAULT_, true};
            if (!guard) return {EINVAL_, true};
            auto fd = openFile(a[0], flags | O_CLOFORK_, false, AT_FDCWD_, uint32_t(a[4]));
            if (!fd.error) files.setGuard(fd.value, guard, guardFlags);
            return fd;
        }
        case B_coalition_info: case B_coalition_ledger: {
            if (ports.selfPid != 1 || ports.kernel.uid) return {EPERM_, true};
            if (number == B_coalition_info ? a[0] != 2 : a[0] != 1) return {ENOTSUP_, true};
            uint64_t id, length;
            if (!copyIn(a[1], &id, sizeof id) || !copyIn(a[3], &length, sizeof length)) return {EFAULT_, true};
            auto it = coalitions.find(id);
            if (it == coalitions.end()) return {ESRCH_, true};
            if (number == B_coalition_info) {
                if (!(it->second.flags & 0xf0)) return {EINVAL_, true};
                decltype(it->second.name) name{};
                if (!copyIn(a[2], name.data(), std::min<uint64_t>(length, name.size() - 1))) return {EFAULT_, true};
                it->second.name = name;
                return {0};
            }
            if (it->second.flags & 0xf0) return {EINVAL_, true};
            int64_t limit = 0;
            if (!copyIn(a[2], &limit, std::min<uint64_t>(length, sizeof limit))) return {EFAULT_, true};
            if (!limit || limit < -1 || limit > (1ll << 24)) return {EINVAL_, true};
            it->second.logicalWriteLimit = limit;
            if (ports.trace) std::fprintf(stderr, " logical-writes-limit=%lld", (long long)limit);
            return {0};
        }
        case B_coalition: {
            // XNU mach/coalition.h, sys_coalition.c. Only init owns the
            // resource and jetsam groups in this boot session.
            if (ports.selfPid != 1 || ports.kernel.uid) return {EPERM_, true};
            const auto op = uint32_t(a[0]), flags = uint32_t(a[2]);
            if (op == 1) {
                if ((flags & ~0xff3u) || ((flags >> 4) & 15) > 1 || (flags >> 8) > 4)
                    return {EINVAL_, true};
                if (coalitions.size() >= 4096) return {ENOMEM_, true};
                if (!copyOut(a[1], &nextCoalition, sizeof nextCoalition)) return {EFAULT_, true};
                coalitions.emplace(nextCoalition++, Coalition{flags});
                return {0};
            }
            if ((op != 2 && op != 3) || flags) return {EINVAL_, true};
            uint64_t id;
            if (!copyIn(a[1], &id, sizeof id)) return {EFAULT_, true};
            auto it = coalitions.find(id);
            if (it == coalitions.end()) return {ESRCH_, true};
            if (op == 2) {
                if (it->second.terminated) return {EALREADY_, true};
                it->second.terminated = true;
            } else {
                if (!it->second.terminated || (children && children->liveMember(id))) return {EBUSY_, true};
                coalitions.erase(it);
            }
            return {0};
        }
        case B_persona: return personaCall(a);
        case B_memorystatus_control: return memoryStatusControl(a);
        case B_access: return accessFile(a[0], uint32_t(a[1]));
        case B_access_extended: return accessExtended(a);
        case B_chown: case B_fchown:
            return changeOwner(a[0], uint32_t(a[1]), uint32_t(a[2]), number == B_chown);
        case B_fchownat:
            if (uint32_t(a[4]) & ~uint32_t(AT_SYMLINK_NOFOLLOW_)) return {EINVAL_, true};
            return changeOwner(a[1], uint32_t(a[2]), uint32_t(a[3]), true, int32_t(a[0]));
        case B_chmod: case B_fchmod: return changeMode(a[0], uint32_t(a[1]), number == B_chmod);
        case B_chmod_extended: case B_fchmod_extended:
            return changeExtendedMode(a, number == B_chmod_extended);
        case B_fchmodat:
            if (a[3] & ~uint64_t(AT_SYMLINK_NOFOLLOW_)) return {EINVAL_, true};
            return changeMode(a[1], uint32_t(a[2]), true, int32_t(a[0]));
        case B_utimes: return changeTimes(a[0], a[1]);
        case B_faccessat:
            if (a[3] & ~uint64_t(AT_EACCESS_ | AT_SYMLINK_NOFOLLOW_)) return {EINVAL_, true};
            return accessFile(a[1], uint32_t(a[2]), int32_t(a[0]));
        case B_openat: case B_openat_nocancel:
            return openFile(a[1], uint32_t(a[2]), false, int32_t(a[0]), uint32_t(a[3]));
        case B_mkdir: return changePath(Files::Change::mkdir, a[0], AT_FDCWD_, uint32_t(a[1]));
        case B_mkdirat: return changePath(Files::Change::mkdir, a[1], int32_t(a[0]), uint32_t(a[2]));
        case B_unlink: return changePath(Files::Change::unlink, a[0]);
        case B_rmdir: return changePath(Files::Change::rmdir, a[0]);
        case B_unlinkat:
            if (uint32_t(a[2]) & ~AT_REMOVEDIR_) return {EINVAL_, true};
            return changePath((a[2] & AT_REMOVEDIR_) ? Files::Change::rmdir : Files::Change::unlink,
                              a[1], int32_t(a[0]));
        case B_rename: return renamePath(AT_FDCWD_, a[0], AT_FDCWD_, a[1]);
        case B_renameat: case B_renameatx_np:
            return renamePath(int32_t(a[0]), a[1], int32_t(a[2]), a[3], number == B_renameatx_np ? uint32_t(a[4]) : 0);
        case B_fstatat64: return statFile(a[1], a[2], true, int32_t(a[0]), a[3] & AT_SYMLINK_NOFOLLOW_);
        case B_fsctl: case B_ffsctl: {
            // 24C69 pbf_setPurgable:error: uses _IOWR('J', 68, uint64_t)
            // on an O_RDONLY file or directory. A nonzero policy requests
            // actual eviction support, which this volume does not offer.
            constexpr uint32_t purgeablePolicy = 0xc0084a44;
            if (number == B_ffsctl && uint32_t(a[1]) == purgeablePolicy && !a[3]) {
                uint64_t policy{};
                if (!copyIn(a[2], &policy, sizeof policy) || !accessible(a[2], sizeof policy, 2))
                    return {EFAULT_, true};
                if (policy) return {ENOTSUP_, true};
                if (auto r = files.clearDataPurgeable(a[0]); r.error) return r;
                return copyOut(a[2], &policy, sizeof policy) ? Result{0} : Result{EFAULT_, true};
            }
            // iOS 27 libSystem queries APFS device status with _IOR('J', 106, uint64_t).
            // A directory-backed system root has no underlying APFS device flags.
            constexpr uint32_t deviceStatus = 0x40084a6a;
            if (uint32_t(a[1]) != deviceStatus || a[3]) return {ENOTSUP_, true};
            auto fd = number == B_fsctl ? openFile(a[0], 0, true) : Result{a[0]};
            if (fd.error) return fd;
            VolumeInfo info{};
            auto status = files.volume(fd.value, ports.kernel.uid, info);
            if (number == B_fsctl) files.close(fd.value);
            if (status.error) return status;
            if (std::string_view(info.f_mntonname) != "/") return {ENOTSUP_, true};
            uint64_t flags = 0;
            return copyOut(a[2], &flags, sizeof flags) ? Result{0} : Result{EFAULT_, true};
        }
        case B_getfsstat64: {
            if (!processSigning) return {ENOSYS_, true};
            if (a[2] > 2) return {EINVAL_, true};
            const std::array<std::string_view, 2> names{"/", Mounts::systemDataRoot};
            size_t count = files.hasSystemData() ? names.size() : 1;
            if (!a[0]) return {count};
            if (int32_t(a[1]) < 0) return {EINVAL_, true};
            count = std::min(count, uint32_t(a[1]) / sizeof(VolumeInfo));
            for (size_t i = 0; i < count; ++i) {
                auto fd = files.open(names[i], O_DIRECTORY_, true);
                if (fd.error) return fd;
                VolumeInfo info{};
                auto status = files.volume(fd.value, ports.kernel.uid, info);
                files.close(fd.value);
                if (status.error) return status;
                if (!copyOut(a[0] + i * sizeof info, &info, sizeof info)) return {EFAULT_, true};
            }
            return {count};
        }
        case B_statfs64: case B_fstatfs64: {
            auto fd = number == B_statfs64 ? openFile(a[0], 0, true) : Result{a[0]};
            if (fd.error) return fd;
            VolumeInfo info{};
            auto status = files.volume(fd.value, ports.kernel.uid, info);
            if (number == B_statfs64) files.close(fd.value);
            if (status.error) return status;
            return copyOut(a[1], &info, sizeof info) ? Result{0} : Result{EFAULT_, true};
        }
        case B_getdirentries64: {
            if (a[2] > maxMapped) return {EINVAL_, true};
            uint64_t base = 0;
            if (!accessible(a[1], a[2], 2) || (a[3] && !accessible(a[3], sizeof base, 2)))
                return {EFAULT_, true};
            std::vector<uint8_t> data(a[2]);
            auto result = files.entries(a[0], data, base);
            if (result.error) return result;
            auto tail = Files::directoryFlagsSize(data.size());
            if (result.value) memory.write(a[1], data.data(), result.value);
            if (tail) memory.write(a[1] + data.size() - tail, data.data() + data.size() - tail, tail);
            if (a[3]) memory.write(a[3], &base, sizeof base);
            return result;
        }
        case B_flock: return files.flock(a[0], uint32_t(a[1]));
        case B_fcntl: case B_fcntl_nocancel: {
            if (a[1] == 59 || a[1] == 97 || a[1] == 98) return validateLibrary(a[0], uint32_t(a[1]), a[2]);
            auto command = uint32_t(a[1]);
            if (auto length = FileLocks::size(command)) {
                if (!files.contains(a[0])) return {EBADF_, true};
                FileLock request{};
                if (!copyIn(a[2], &request, length)) return {EFAULT_, true};
                auto result = files.lock(a[0], command, request);
                if (!result.error && (command == 7 || command == 92) && !copyOut(a[2], &request, length))
                    return {EFAULT_, true};
                return result;
            }
            std::string path;
            auto result = files.control(a[0], uint32_t(a[1]), a[2], path);
            if (!path.empty() && !copyOut(a[2], path.c_str(), path.size() + 1)) return {EFAULT_, true};
            return result;
        }
        case B_read: case B_read_nocancel: return transfer(a[0], a[1], a[2], false);
        case B_readv: case B_readv_nocancel: return transferVector(a[0], a[1], int32_t(a[2]), false);
        case B_pread: case B_pread_nocancel: return transfer(a[0], a[1], a[2], false, &a[3]);
        case B_pwrite: case B_pwrite_nocancel: return transfer(a[0], a[1], a[2], true, &a[3]);
        case B_fsync: case B_fsync_nocancel: return files.sync(a[0]);
        case B_shm_open: case B_shm_unlink: {
            const bool sharedNotification = !files.systemMode() && number == B_shm_open && ports.hasNotificationMemory();
            if (!sharedNotification && (!children || !credentials || !files.systemMode())) return {ENOSYS_, true};
            std::string name;
            auto result = copyPath(a[0], name, sizeof(BootMemory::Object::name));
            if (result.error) return result;
            if (sharedNotification) {
                if (name != "apple.shm.notification_center") return {ENOSYS_, true};
                return files.notificationCounters(uint32_t(a[1]), ports);
            }
            return files.sharedObject(children->sharedMemory(), name, number == B_shm_unlink,
                                      uint32_t(a[1]), uint32_t(a[2]), *credentials);
        }
        case B_sem_open: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            std::string name;
            auto result = copyPath(a[0], name, sizeof(BootMemory::Semaphore::name));
            if (result.error) return result;
            if (openSemaphores.size() >= 128) return {EMFILE_, true};
            auto pool = children->sharedMemory();
            BootMemory::Semaphore* sem = nullptr;
            int error = BootSemaphores::open(*pool, name, uint32_t(a[1]), uint32_t(a[2]), a[3],
                                             credentials->uid, credentials->groups.data(),
                                             credentials->groupCount, sem);
            if (error) return {uint64_t(error), true};
            uint64_t handle = nextSemaphore++;
            while (!handle || openSemaphores.contains(handle)) {
                handle = nextSemaphore++;
                if (nextSemaphore > 0x7fffffff) nextSemaphore = 1;
            }
            if (nextSemaphore > 0x7fffffff) nextSemaphore = 1;
            openSemaphores.try_emplace(handle, std::move(pool), sem);
            return {handle};
        }
        case B_sem_close: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            auto it = openSemaphores.find(a[0]);
            if (it == openSemaphores.end()) return {EINVAL_, true};
            openSemaphores.erase(it);
            return {0};
        }
        case B_sem_unlink: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            std::string name;
            auto result = copyPath(a[0], name, sizeof(BootMemory::Semaphore::name));
            if (result.error) return result;
            int error = BootSemaphores::unlink(*children->sharedMemory(), name, credentials->uid);
            return error ? Result{uint64_t(error), true} : Result{0};
        }
        case B_sem_trywait: case B_sem_post: {
            if (!children || !credentials || !files.systemMode()) return {ENOSYS_, true};
            auto it = openSemaphores.find(a[0]);
            if (it == openSemaphores.end()) return {EINVAL_, true};
            int error = number == B_sem_trywait ? BootSemaphores::tryWait(*it->second.semaphore)
                                                : BootSemaphores::post(*it->second.semaphore);
            return error ? Result{uint64_t(error), true} : Result{0};
        }
        case B_ftruncate: {
            auto result = files.truncate(a[0], a[1]);
            if (!result.error) vnodes.fileChanged(files, a[0], VnodeWatch::attributed);
            return result;
        }
        case B_stat64: case B_lstat64: return statFile(a[0], a[1], true, AT_FDCWD_, number == B_lstat64);
        case B_getattrlist: return pathAttributes(a[0], a[1], a[2], a[3], a[4]);
        case B_setattrlist: return setAttributes(a, true);
        case B_fsetattrlist: return setAttributes(a, false);
        case B_getattrlistbulk: return pathAttributes(a[0], a[1], a[2], a[3], a[4], true);
        case B_fstat64: return statFile(a[0], a[1], false);
        case B_getxattr: case B_setxattr: case B_removexattr:
            return extendedAttribute(a, true, number == B_setxattr, number == B_removexattr);
        case B_fgetxattr: case B_fsetxattr: case B_fremovexattr:
            return extendedAttribute(a, false, number == B_fsetxattr, number == B_fremovexattr);
        case B_listxattr: case B_flistxattr: return listAttributes(a, number == B_listxattr);
        case B_stat64_extended: case B_lstat64_extended: case B_fstat64_extended: {
            BootMemory::GroupAcl acl{};
            auto result = statFile(a[0], a[1], number != B_fstat64_extended, AT_FDCWD_,
                                   number == B_lstat64_extended, &acl);
            return result.error ? result : writeFileSecurity(a, acl);
        }
        case B_write: case B_write_nocancel: return transfer(a[0], a[1], a[2], true);
        case B_writev: case B_writev_nocancel: return transferVector(a[0], a[1], int32_t(a[2]), true);
        case B_guarded_write_np: case B_guarded_pwrite_np: {
            uint64_t guard;
            if (!copyIn(a[1], &guard, sizeof guard)) return {EFAULT_, true};
            return transfer(a[0], a[2], a[3], true, number == B_guarded_pwrite_np ? &a[4] : nullptr, &guard);
        }
        case B_dup: return files.duplicate(int(a[0]));
        case B_dup2: {
            auto target = uint32_t(a[1]);
            auto result = files.duplicate(int(a[0]), target);
            if (!result.error && target != uint32_t(a[0])) work.closeDescriptor(target);
            return result;
        }
        case B_change_fdguard_np: {
            // XNU kern_guarded.c. fdflagsp is an in/out pointer. Return the
            // previous close flags before switching guard ownership.
            uint64_t old, next;
            uint32_t flags = 0;
            if ((a[1] && !copyIn(a[1], &old, sizeof old)) ||
                (a[3] && !copyIn(a[3], &next, sizeof next)) ||
                (a[5] && !copyIn(a[5], &flags, sizeof flags))) return {EFAULT_, true};
            if (!files.contains(a[0])) return {EBADF_, true};
            auto previous = files.descriptorFlags(a[0]);
            if (a[5] && !copyOut(a[5], &previous, sizeof previous)) return {EFAULT_, true};
            return files.changeGuard(a[0], a[1] ? &old : nullptr, a[2], a[3] ? &next : nullptr, a[4], flags);
        }
        case B_close: case B_close_nocancel: case B_guarded_close_np: {
            uint64_t guard;
            bool guarded = number == B_guarded_close_np;
            if (guarded && !copyIn(a[1], &guard, sizeof guard)) return {EFAULT_, true};
            auto valid = files.checkGuard(a[0], false, guarded ? &guard : nullptr);
            if (valid.error) return valid;
            work.closeDescriptor(a[0]);
            return files.close(a[0], true);
        }
        case B_lseek: return files.seek(a[0], int64_t(a[1]), a[2]);
        case B_getpid: return {ports.selfPid};
        case B_getppid: return {ports.kernel.parentPid};
        case B_setsid:
            if (groupId == ports.selfPid) return {EPERM_, true};
            sessionId = groupId = ports.selfPid;
            return {sessionId};
        case B_getpgrp: return {groupId};
        case B_iopolicysys: {
            struct Policy { int32_t scope, type, value; } p{};
            constexpr int get = 1, set = 2, processScope = 0, lowSpaceWrites = 9;
            if (!copyIn(a[1], &p, sizeof p)) return {EFAULT_, true};
            if (ports.trace) std::fprintf(stderr, " io-policy=%d/%d/%d", p.type, p.scope, p.value);
            if (p.type == 0) { // IOPOL_TYPE_DISK
                constexpr int normal = 1, throttle = 3;
                if (p.scope != processScope) return {ENOTSUP_, true};
                if (a[0] == get) {
                    p.value = files.diskThrottled() ? throttle : normal;
                    return copyOut(a[1], &p, sizeof p) ? Result{0} : Result{EFAULT_, true};
                }
                if (a[0] != set || p.value < 0 || p.value > 5) return {EINVAL_, true};
                // XNU maps IOPOL_DEFAULT to IOPOL_IMPORTANT at process scope.
                if (p.value && p.value != normal && p.value != throttle) return {ENOTSUP_, true};
                files.throttleDisk(p.value == throttle);
                return {0};
            }
            if (p.type != lowSpaceWrites) return {ENOTSUP_, true};
            if (p.scope != processScope) return {EINVAL_, true};
            if (a[0] == get) {
                p.value = allowLowSpaceWrites;
                return copyOut(a[1], &p, sizeof p) ? Result{0} : Result{EFAULT_, true};
            }
            if (a[0] != set || (p.value != 0 && p.value != 1)) return {EINVAL_, true};
            if (!processSigning || !processSigning->lowSpaceWritesEntitled) return {EPERM_, true};
            // No guest-reserved blocks on this volume. Windows disk-full
            // errors still propagate to the caller for both policy states.
            allowLowSpaceWrites = p.value != 0;
            return {0};
        }
        case B_setlogin: {
            if (ports.kernel.uid) return {EPERM_, true};
            Mounts::Login next{};
            for (size_t i = 0; i < next.size(); ++i) {
                if (!copyIn(a[0] + i, &next[i], 1)) return {EFAULT_, true};
                if (!next[i]) {
                    login = next;
                    return {0};
                }
            }
            return {EINVAL_, true};
        }
        case B_getlogin:
            return copyOut(a[0], login.data(), std::min<uint64_t>(a[1], login.size()))
                ? Result{0} : Result{EFAULT_, true};
        case B_getsid: case B_getpgid:
            if (uint32_t(a[0]) && uint32_t(a[0]) != ports.selfPid) return {ESRCH_, true};
            return {number == B_getsid ? sessionId : groupId};
        case B_setpriority: {
            if (a[0] != spawn_abi::darwinRole || !credentials || !children || !files.systemMode())
                return {ENOSYS_, true};
            auto pid = uint32_t(a[1]);
            if (!ports.canManageSibling(pid)) return {EPERM_, true};
            return children->workerRole(pid, uint32_t(a[2]));
        }
        case B_getpriority: {
            if (a[0] != spawn_abi::darwinRole || !credentials) return {ENOSYS_, true};
            auto pid = uint32_t(a[1]);
            if (!pid || pid == ports.selfPid) {
                if (suspendCounter) return children->workerRole(ports.selfPid);
                return {foregroundApplication ? spawn_abi::uiFocal : 0u};
            }
            if (ports.kernel.uid) return {EPERM_, true};
            if (children && ports.canManageSibling(pid)) return children->workerRole(pid);
            return children ? children->darwinRole(pid) : Result{ESRCH_, true};
        }
        case B_getuid: case B_geteuid: return {ports.kernel.uid};
        case B_getgid: case B_getegid: return {ports.kernel.gid};
        case B_getgroups: {
            if (!credentials) return {ENOSYS_, true};
            auto capacity = int32_t(a[0]);
            if (!capacity) return {credentials->groupCount};
            if (capacity < int32_t(credentials->groupCount)) return {EINVAL_, true};
            return copyOut(a[1], credentials->groups.data(), credentials->groupCount * sizeof(uint32_t))
                ? Result{credentials->groupCount} : Result{EFAULT_, true};
        }
        case B_setuid: case B_setgid: case B_initgroups: return setServiceCredentials(number, a);
        case B_seteuid: case B_setreuid: case B_setegid:
        case B_setregid: case B_setgroups:
            return credentials && ports.kernel.uid ? Result{EPERM_, true} : Result{ENOSYS_, true};
        case B_proc_rlimit_control:
            if (int32_t(a[0]) != -1 && uint32_t(a[0]) != ports.selfPid) return {ESRCH_, true};
            // XNU kern_resource.c retired RLIMIT_WAKEUPS_MONITOR. No argument is read.
            if (uint32_t(a[1]) == 1) return {0};
            return {ENOTSUP_, true};
        case B_setrlimit: case B_getrlimit: {
            // Darwin libc asks for the POSIX variant before opening a FILE.
            // As in iDroid, use the guest descriptor table's own ceiling.
            constexpr unsigned posix = 0x1000, stack = 3, nofile = 8;
            auto resource = uint32_t(a[0]) & ~posix;
            if (resource > nofile) return {EINVAL_, true};
            if (number == B_setrlimit) {
                if (resource != nofile) return {ENOSYS_, true};
                Mounts::FileLimits next{};
                static_assert(sizeof next == 16);
                if (!copyIn(a[1], &next, sizeof next)) return {EFAULT_, true};
                if (ports.trace) std::fprintf(stderr, " nofile=%llu/%llu",
                    (unsigned long long)next.soft, (unsigned long long)next.hard);
                return files.setLimits(next, credentials && !credentials->uid);
            }
            if (resource != nofile && resource != stack) return {ENOSYS_, true};
            // libpthread and JavaScriptCore need the main stack's actual mapped range.
            auto bounds = files.limits();
            if (resource == stack) bounds.soft = bounds.hard = guest_hi() - stackBottom;
            return copyOut(a[1], &bounds, sizeof bounds) ? Result{0} : Result{EFAULT_, true};
        }
        case B_gettid: return {ESRCH_, true}; // no identity assumed with settid
        case B___mac_syscall: return queryPolicy(a);
        case B_issetugid: return {0}; // no set-ID exec in this namespace
        case B_proc_info_extended_id: {
            // PROC_INFO_CALL_PIDINFO / PROC_PIDPATHINFO / PIF_COMPARE_IDVERSION.
            if (a[0] != 2 || a[2] != 11 || a[3] != 1 || a[5]) return {ENOTSUP_, true};
            const auto pid = uint32_t(a[1]);
            auto output = [&](const char* path, size_t size) { return copyOut(a[6], path, size); };
            if (pid == ports.selfPid)
                return system_process::PidPath::write(a[7], a[4], ports.kernel.auditVersion, executablePath, output);
            // Only answer from a live image published by an observed peer.
            // Never derive a path from a mutable guest argv or a host PID.
            auto peer = ports.observedIdentity(pid);
            system_process::QueryIdentity identity;
            std::string path;
            if (peer && peer->version == a[4])
                system_process::PeerImage::decode(ports.peerImage(peer->token()), pid, peer->version,
                                                  system_process::SigningQuery::status, identity, &path);
            auto result = system_process::PidPath::write(a[7], a[4], identity.auditVersion, path, output);
            if (!result.error && tccProfileAvailable && files.inTccSandbox() &&
                !codesign::bundleUuid(path).empty() && codesign::systemApplication(path)) {
                if (tccImageQueries.size() >= 16) tccImageQueries.erase(tccImageQueries.begin());
                tccImageQueries[path] = {pid, identity.auditVersion};
            }
            return result;
        }
        case B_proc_info: {
            if (a[0] == 15) { // PROC_INFO_CALL_SET_DYLD_IMAGES
                if (uint32_t(a[1]) != ports.selfPid || !ports.kernel.setDyldInfo(a[4], uint32_t(a[5])))
                    return {EINVAL_, true};
                if (ports.trace) std::fprintf(stderr, " dyld-images-registered");
                return {0};
            }
            if (a[0] == 8) // PROC_INFO_CALL_DIRTYCONTROL
                return procDirtyControl(uint32_t(a[1]), uint32_t(a[2]), uint32_t(a[3]));
            if (a[0] == 5 && a[2] == 2) { // PROC_INFO_CALL_SETCONTROL / PROC_SELFSET_THREADNAME
                if (uint32_t(a[1]) != ports.selfPid) return {EINVAL_, true};
                // pthread_setname_np supplies a byte count without the trailing NUL.
                // As in XNU proc_setcontrol, only publish the new name after copyin.
                decltype(ThreadState::name) name{};
                auto size = uint32_t(a[5]);
                if (size >= name.size()) return {ENAMETOOLONG_, true};
                if (size && !copyIn(a[4], name.data(), size)) return {EFAULT_, true};
                threads[current].name = name;
                return {0};
            }
            if (a[0] != 2) return {ENOTSUP_, true}; // PROC_INFO_CALL_PIDINFO
            if (a[2] == 24 || a[2] == 25) // PROC_PIDEXITREASONINFO / PROC_PIDEXITREASONBASICINFO
                return procExitReason(uint32_t(a[1]), a[4], uint32_t(a[5]), a[2] == 25);
            const bool brokerShort = a[2] == 13 && uint32_t(a[1]) != ports.selfPid &&
                ports.canInspectPeerPaths() && children && !children->has(uint32_t(a[1]));
            if ((a[2] == 13 || a[2] == 18) && uint32_t(a[1]) != ports.selfPid && !brokerShort) {
                // PROC_PIDT_SHORTBSDINFO / PROC_PIDT_BSDINFOWITHUNIQID.
                const bool full = a[2] == 18;
                const auto size = full ? sizeof(ProcBsdWithUniqueInfo) : sizeof(ProcShortInfo);
                if (a[5] < size) return {ENOMEM_, true};
                if (!children) return {ESRCH_, true};
                ProcShortInfo brief{};
                ProcBsdWithUniqueInfo detail{};
                auto result = children->childInfo(uint32_t(a[1]), a[3] != 0, brief, full ? &detail : nullptr);
                if (result.error) return result;
                const void* data = full ? static_cast<const void*>(&detail) : &brief;
                return copyOut(a[4], data, size) ? Result{size} : Result{EFAULT_, true};
            }
            if (a[2] == 20) { // PROC_PIDCOALITIONINFO
                auto pid = uint32_t(a[1]);
                auto record = pid == ports.selfPid ? &membership : children ? children->membership(pid) : nullptr;
                if (!record) return {ESRCH_, true};
                std::array<uint64_t, 5> info{record->ids[0], record->ids[1]};
                if (a[5] < sizeof info) return {ENOMEM_, true};
                return copyOut(a[4], &info, sizeof info) ? Result{sizeof info} : Result{EFAULT_, true};
            }
            if (uint32_t(a[1]) != ports.selfPid) {
                if (a[2] != 3 && a[2] != 11 && !brokerShort) return {ESRCH_, true};
                auto peer = ports.processIdentity(uint32_t(a[1]));
                if (!peer) return {ESRCH_, true};
                return system_process::PeerImage::pidInfo(ports.processImage(peer->token()), *peer,
                    ports.kernel.uid, ports.kernel.gid, uint32_t(a[2]), uint32_t(a[5]),
                    [&](const void* p, size_t n) { return copyOut(a[4], p, n); });
            }
            if (a[2] == 3 || a[2] == 13 || a[2] == 18) // PROC_PIDT_*BSDINFO
                return procBsdInfo(uint32_t(a[2]), a[4], uint32_t(a[5]));
            if (a[2] == 17) { // PROC_PIDUNIQIDENTIFIERINFO
                if (a[5] < sizeof uniqueInfo) return {ENOMEM_, true};
                return copyOut(a[4], &uniqueInfo, sizeof uniqueInfo) ?
                    Result{sizeof uniqueInfo} : Result{EFAULT_, true};
            }
            if (a[2] == 11 && !executablePath.empty()) {
                if (a[5] <= executablePath.size()) return {ENOMEM_, true};
                return copyOut(a[4], executablePath.c_str(), executablePath.size() + 1) ?
                    Result{0} : Result{EFAULT_, true};
            }
            return {ENOTSUP_, true};
        }
        case B_bsdthread_register: return registerThread(a);
        case B_bsdthread_create: return createPthread(a);
        case B_bsdthread_terminate: return terminatePthread(a);
        case B___semwait_signal: case B___semwait_signal_nocancel: {
            // Reuse Mach's permit queue. Only the BSD caller sees errno on wake.
            if (!memory.supportsPthreads() || !a[0] || (a[2] && !a[3])) return {ENOTSUP_, true};
            if (a[2] && (a[4] > UINT32_MAX || a[5] >= 1000000000)) return {EINVAL_, true};
            if (a[1] && ports.trap(*this, M_semaphore_signal_trap, {a[1]})) return {EINVAL_, true};
            auto kr = ports.trap(*this, a[2] ? M_semaphore_timedwait_trap : M_semaphore_wait_trap,
                                 {a[0], a[4], a[5]});
            threads[current].bsdSemaphore = ports.blocking;
            return semaphoreResult(kr);
        }
        case B_sigprocmask: case B___pthread_sigmask: {
            auto& mask = threads[current].signalMask;
            uint32_t next = mask;
            if (a[1]) {
                uint32_t set;
                if (!copyIn(a[1], &set, sizeof set)) return {EFAULT_, true};
                if (a[0] == 1) next |= set;
                else if (a[0] == 2) next &= ~set;
                else if (a[0] == 3) next = set;
                else return {EINVAL_, true};
            }
            if (a[2] && !copyOut(a[2], &mask, sizeof mask)) return {EFAULT_, true};
            mask = next & ~((1u << 8) | (1u << 16)); // SIGKILL and SIGSTOP
            return {0};
        }
        case B_system_override: return systemOverride(a);
        case B_sigsuspend: case B_sigsuspend_nocancel:
            // No signal delivery source yet. Suspend only this thread and let
            // runnable workers, timers and the host execution deadline proceed.
            if (!memory.supportsPthreads()) return {ENOTSUP_, true};
            threads[current].signalWait = true;
            return {0};
        case B_psynch_mutexwait: case B_psynch_mutexdrop:
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            return locks.mutex(current, number == B_psynch_mutexdrop, a);
        case B_psynch_cvwait: case B_psynch_cvsignal:
        case B_psynch_cvbroad: case B_psynch_cvclrprepost:
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            return locks.condition(*this, number, a);
        case B_psynch_rw_longrdlock: case B_psynch_rw_yieldwrlock:
        case B_psynch_rw_rdlock: case B_psynch_rw_wrlock: case B_psynch_rw_unlock:
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            return locks.rwlock(current, number, a);
        case B_ulock_wait: case B_ulock_wait2: case B_ulock_wake:
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            return locks.syscall(*this, number, a);
        case B_kqueue_workloop_ctl:
        case B_workq_open: case B_workq_kernreturn: case B_kevent_qos: case B_kevent_id:
            if (!memory.hasThreadPointer()) return {ENOSYS_, true};
            if (!thread.size) return {EINVAL_, true};
            return work.syscall(*this, number, a, current);
        case B_work_interval_ctl: return workInterval(a);
        case B_bsdthread_ctl:
            if (!thread.size) return {EINVAL_, true};
            switch (a[0]) {
            case 0x20: // GET_QOS
                if (!ports.isSelfThread(a[1])) return {EINVAL_, true};
                return {threads[current].qos};
            case 0x100: // SET_SELF, QoS only
                if (a[3] & ~uint64_t(1)) return {ENOTSUP_, true};
                if (a[3] & 1) threads[current].qos = uint32_t(a[1]);
                return {0};
            case 0x800: return {1}; // virtual CPU count for the requested QoS
            default: return {ENOTSUP_, true};
            }
        case B_sysctl: case B_sysctlbyname: return sysctls.query(*this, a, number == B_sysctlbyname);
        case B_getentropy: {
            std::array<uint8_t, 256> bytes;
            if (a[1] > bytes.size()) return {EINVAL_, true};
            if (!a[1]) return {0};
            if (!randomBytes(bytes.data(), ULONG(a[1]))) return {EIO_, true};
            return copyOut(a[0], bytes.data(), a[1]) ? Result{0} : Result{EFAULT_, true};
        }
        case B_thread_selfid: return {threads[current].identifier ? threads[current].identifier : current + 1};
        case B_gettimeofday: {
            // Sample only requested clocks, still before either copyout.
            auto us = a[0] ? wallMicros() : 0;
            auto ticks = a[2] ? absolute_time() : 0;
            uint64_t tv[] = {us / 1000000, us % 1000000};
            if ((a[0] && !copyOut(a[0], tv, sizeof tv)) ||
                (a[2] && !copyOut(a[2], &ticks, sizeof ticks))) return {EFAULT_, true};
            return {0};
        }
        case B_fsgetpath: case B_fsgetpath_ext: {
            uint32_t fsid[2];
            if (!copyIn(a[2], fsid, sizeof fsid)) return {EFAULT_, true};
            auto path = files.pathFor(fsid[0], a[3]);
            if (!path) return {ENOENT_, true};
            auto length = path->size() + 1;
            if (length > a[1]) return {ENOSPC_, true};
            return copyOut(a[0], path->c_str(), length) ? Result{length} : Result{EFAULT_, true};
        }
        case B_shared_region_check_np: {
            if (a[0] == UINT64_MAX) return {0};
            if (!cache) return {ENOMEM_, true};
            uint64_t base = cache->base();
            return copyOut(a[0], &base, sizeof base) ? Result{0} : Result{EFAULT_, true};
        }
        case B_munmap: return change(a[0], a[1], 0, true);
        case B_msync: case B_msync_nocancel: return syncMapping(a[0], a[1], uint32_t(a[2]));
        case B_mprotect: return change(a[0], a[1], a[2], false);
        case B_madvise: return advise(a[0], a[1], int(a[2]));
        case B_mincore: return mincore(a[0], a[1], a[2]);
        case B_mmap: return allocate(a);
        default: return {ENOSYS_, true};
        }
    }
};
} // namespace iuwp

#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace iuwp {
// Private to one boot tree. Names are guest bytes, never host object names.
struct BootMemory {
    // Low three bits are tzinit's fixed links. The iDroid UTC fallback
    // lives only in this session, outside the on-disk validTimezoneMask.
    static constexpr LONG utcDefault = 8;
    LONG timezoneLinks;
    // Persistence coordination (per-boot, never serialized to disk).
    LONG persistedLoaded;
    LONG persistedDirty;
    LONG persistedHasBaseline;
    LONG persistErrorCount;
    LONG persistConsecutiveFailures;
    LONG persistBusy;
    LONGLONG persistGeneration;
    LONGLONG persistedCommittedGen;
    LONGLONG persistedBaselineGen;
    LONGLONG persistMutationSeq;
    uint64_t persistedSequence;
    LONGLONG persistedLastFlushMs;
    LONGLONG persistRetryAfterMs;
    uint64_t persistedVolumeSerial;
    uint64_t persistedDirFileIdLo;
    uint64_t persistedDirFileIdHi;
    uint32_t persistedPayloadSize;
    uint32_t persistedChecksum;
    uint32_t persistedTimezoneLinks;
    uint32_t persistedOwnerCount;
    uint32_t persistedIdentityCount;
    uint64_t persistedHash64;
    uint64_t persistedAltHash64;
    static constexpr size_t capacity = 16u << 20;
    struct Object {
        char name[32];
        uint32_t uid, gid, mode, offset;
        LONG length;
    };
    struct Semaphore {
        char name[32];
        uint32_t uid, gid, mode;
        LONG value, references;
    };
    // A group permit on the directory and an optional inherit-only permit
    // for newly created children. No guest addresses enter shared memory.
    struct GroupAcl {
        uint32_t gid = 0, rights = 0, children = 0;
        bool inherited = false;
        bool operator==(const GroupAcl&) const = default;
        enum : uint32_t { read = 2, addFile = 4, search = 8, addDirectory = 32, deleteChild = 64 };
        GroupAcl child(bool directory) const {
            return children ? GroupAcl{gid, children, directory ? children : 0, true} : GroupAcl{};
        }
    };
    // Boot-local data volume overrides. Keep the full Windows file ID
    // and creation time so renames retain ownership and reused names do not.
    enum ProtectionClass : uint8_t { classC = 3, classD = 4 };
    struct FileOwner {
        FILE_ID_INFO id;
        int64_t created;
        uint32_t uid, gid;
        uint16_t privateMode = 0;
        bool modeSet = false; // chmod(0000) differs from an untracked mode.
        ProtectionClass protection = classD;
        GroupAcl acl{};
        bool hasMode() const { return modeSet || privateMode != 0; }
        // The two backup metadata keys live only in this boot tree.
        struct Attribute {
            bool present = false;
            uint8_t length = 0;
            uint8_t bytes[64]{};
        } backup[2]{};
    };
    // Registration of hundreds of extensions creates several temporary
    // objects per bundle. All workers map this table at different addresses,
    // so chains use one-based indices, with zero for the end of a chain.
    // A reused system volume can already have over 8K live owners at boot.
    // Opaque attributes are sparse and do not need one allocation per owner.
    static constexpr uint32_t ownerLimit = 32768, identityLimit = 8192, bucketCount = 16384;
    static_assert(ownerLimit <= UINT16_MAX && identityLimit <= UINT16_MAX);
    uint32_t ownerCount;
    uint16_t ownerHeads[bucketCount], ownerNext[ownerLimit];
    FileOwner owners[ownerLimit];
    // Owner indices can change under FileLock during reclamation. Keep opaque MCM data out of stat's
    // FileOwner copies and never interpret it as credentials or an ACL.
    struct ContainerIdentity {
        bool present;
        uint16_t length;
        uint8_t bytes[512];
    } identities[identityLimit];
    // MCM, PosterBoard, Chrono, CloudKit and FinderInfo use disjoint indices in one bounded pool. A zero slot denotes
    // absence, including for a directory with other attributes. FileLock
    // protects both owner indexing and the one-based free list.
    static constexpr unsigned identityKeys = 5;
    static constexpr unsigned chronoBase = identityKeys + 3;
    static constexpr unsigned cloudDatabaseUUID = chronoBase + 10;
    static constexpr unsigned finderInfo = cloudDatabaseUUID + 1;
    // Keep the Windows creation time in FileOwner immutable. A guest
    // creation date copied by Foundation is a separate per-file value.
    static constexpr unsigned birthTime = finderInfo + 1;
    // PaperBoard writes orientation, device orientation, scale and version
    // before it publishes a snapshot bundle by renaming the directory.
    static constexpr unsigned snapshotBase = birthTime + 1;
    static constexpr std::array<unsigned, 4> snapshotBytes{8, 8, 8, 1};
    static constexpr unsigned opaqueKeys = snapshotBase + snapshotBytes.size();
    static constexpr bool validSnapshotLength(unsigned index, size_t length) {
        return index >= snapshotBase && index < opaqueKeys && snapshotBytes[index - snapshotBase] == length;
    }
    static bool validBirthTime(const uint8_t* bytes, size_t length) {
        if (length != 16) return false;
        int64_t nanos;
        std::memcpy(&nanos, bytes + 8, sizeof nanos);
        return nanos >= 0 && nanos < 1000000000;
    }
    using FinderInfo = std::array<uint8_t, 32>;
    static constexpr unsigned databaseUUIDBytes = 16;
    uint16_t identitySlots[ownerLimit][opaqueKeys], identityNext[identityLimit];
    uint16_t identityCount, freeIdentity;
    ContainerIdentity* identityFor(const FileOwner& owner, unsigned key, bool create = false) {
        auto& slot = identitySlots[&owner - owners][key];
        if (!slot && create) {
            if (freeIdentity) {
                slot = freeIdentity;
                freeIdentity = identityNext[slot - 1];
            } else if (identityCount < identityLimit) {
                slot = ++identityCount;
            }
        }
        return slot ? &identities[slot - 1] : nullptr;
    }
    void removeIdentity(const FileOwner& owner, unsigned key) {
        auto& slot = identitySlots[&owner - owners][key];
        if (!slot) return;
        identities[slot - 1] = {};
        identityNext[slot - 1] = freeIdentity;
        freeIdentity = slot;
        slot = 0;
    }
    static uint32_t ownerBucket(const FileOwner& key) {
        uint32_t hash = uint32_t(key.created) ^ uint32_t(key.id.VolumeSerialNumber);
        for (auto byte : key.id.FileId.Identifier) hash = (hash ^ byte) * 16777619u;
        return hash % bucketCount;
    }
    FileOwner* findOwner(const FileOwner& key) { // Caller holds Lock.
        for (auto n = ownerHeads[ownerBucket(key)]; n; n = ownerNext[n - 1]) {
            auto& item = owners[n - 1];
            if (item.created == key.created && item.id.VolumeSerialNumber == key.id.VolumeSerialNumber &&
                !std::memcmp(&item.id.FileId, &key.id.FileId, sizeof key.id.FileId)) return &item;
        }
        return nullptr;
    }
    FileOwner* insertOwner(const FileOwner& key) { // Caller holds Lock and checked absence.
        if (ownerCount >= ownerLimit) return nullptr;
        auto& head = ownerHeads[ownerBucket(key)];
        auto i = ownerCount++;
        owners[i] = key;
        ownerNext[i] = head;
        head = uint16_t(i + 1);
        return &owners[i];
    }

    LONG busy;
    uint32_t used, count;
    Object objects[128];
    uint32_t semCount;
    Semaphore semaphores[128];
    alignas(64) uint8_t data[capacity];

    // Handles and mapped addresses are process-local. The boot view owns
    // these two auto-reset events until the last alias releases the view.
    struct LockEvents { HANDLE file, persist; };
    static inline std::mutex eventsMutex;
    static inline std::map<const BootMemory*, LockEvents> eventsByView;
    void bindLockEvents(LockEvents events) {
        std::lock_guard guard(eventsMutex);
        if (events.file || events.persist) eventsByView[this] = events;
        else eventsByView.erase(this);
    }
    LockEvents lockEvents() const {
        std::lock_guard guard(eventsMutex);
        auto it = eventsByView.find(this);
        return it == eventsByView.end() ? LockEvents{} : it->second;
    }

    // Keep the old retry-count path for untimed users. A notification is
    // only a hint: never steal ownership, including after a worker dies.
    // Bit zero owns the lock. Each registered waiter adds two. Release
    // observes both in one atomic operation without a second shared load.
    static_assert(std::atomic_ref<LONG>::is_always_lock_free);
    bool acquire(bool persistence, DWORD waitMs) {
        std::atomic_ref<LONG> word(persistence ? persistBusy : busy);
        if (!(word.fetch_or(1, std::memory_order_acquire) & 1)) return true;
        return waitForLock(word, persistence, waitMs);
    }
    bool waitForLock(std::atomic_ref<LONG> word, bool persistence, DWORD waitMs) {
        auto take = [&] { return !(word.fetch_or(1, std::memory_order_acquire) & 1); };
        if (!waitMs) {
            for (unsigned i = 1; i < 100; ++i) {
                Sleep(1);
                if (take()) return true;
            }
            return false;
        }
        const auto start = GetTickCount64();
        for (unsigned i = 0; i < 4 && GetTickCount64() - start < waitMs; ++i) {
            SwitchToThread();
            if (take()) return true;
        }
        const auto events = lockEvents();
        HANDLE event = persistence ? events.persist : events.file;
        if (waitMs != INFINITE && GetTickCount64() - start >= waitMs) return false;
        if (event) word.fetch_add(2, std::memory_order_relaxed);
        // Register before rechecking the word to close the release/wait race.
        bool held = event && take();
        while (!held) {
            const auto elapsed = GetTickCount64() - start;
            if (waitMs != INFINITE && elapsed >= waitMs) break;
            const DWORD slice = waitMs == INFINITE ? 16 : std::min<DWORD>(16, waitMs - DWORD(elapsed));
            if (!event || WaitForSingleObject(event, slice) == WAIT_FAILED) Sleep(1);
            held = take();
        }
        if (event) word.fetch_sub(2, std::memory_order_relaxed);
        return held;
    }
    void release(bool persistence) {
        std::atomic_ref<LONG> word(persistence ? persistBusy : busy);
        if (word.fetch_sub(1, std::memory_order_release) == 1) return;
        notifyWaiter(persistence);
    }
    void notifyWaiter(bool persistence) {
        const auto events = lockEvents();
        if (HANDLE event = persistence ? events.persist : events.file) SetEvent(event);
    }

    struct Lock {
        BootMemory* owner = nullptr;
        explicit Lock(BootMemory& pool, DWORD waitMs = 0) {
            if (pool.acquire(false, waitMs)) owner = &pool;
        }
        Lock(const Lock&) = delete;
        Lock& operator=(const Lock&) = delete;
        ~Lock() { if (owner) owner->release(false); }
    };
    struct FileLock : Lock {
        // Never steal the lock from a delayed or terminated worker.
        explicit FileLock(BootMemory& pool) : Lock(pool, 4000) {}
    };
    struct PersistLock {
        BootMemory* owner = nullptr;
        explicit PersistLock(BootMemory& pool, DWORD waitMs = 8000) {
            if (pool.acquire(true, waitMs)) owner = &pool;
        }
        PersistLock(const PersistLock&) = delete;
        PersistLock& operator=(const PersistLock&) = delete;
        ~PersistLock() { if (owner) owner->release(true); }
    };
};

// Boot-local POSIX named semaphores matching idroid::darwin flag/errno values.
struct BootSemaphores {
    static constexpr uint32_t oCreat = 0x200;
    static constexpr uint32_t oExcl = 0x800;
    static constexpr uint32_t maxValue = 32767;
    static constexpr int errNoEnt = 2;
    static constexpr int errAccess = 13;
    static constexpr int errExist = 17;
    static constexpr int errInval = 22;
    static constexpr int errNoSpc = 28;
    static constexpr int errAgain = 35;
    static constexpr int errNameTooLong = 63;
    static constexpr int errOverflow = 84;

    static int open(BootMemory& pool, std::string_view name, uint32_t flags, uint32_t mode, uint64_t value,
                    uint32_t uid, const uint32_t* groups, size_t groupCount, BootMemory::Semaphore*& out) {
        if (name.empty()) return errInval;
        if (name.size() >= sizeof(BootMemory::Semaphore::name)) return errNameTooLong;
        if (flags & ~(oCreat | oExcl)) return errInval;
        if ((flags & oCreat) && value > maxValue) return errInval;
        BootMemory::Lock lock(pool);
        if (!lock.owner) return errAgain;
        auto end = pool.semaphores + pool.semCount;
        auto found = std::find_if(pool.semaphores, end, [&](const auto& item) {
            return item.name[0] && name == item.name;
        });
        if (found == end) {
            if (!(flags & oCreat)) return errNoEnt;
            // Unlink removes the name, but existing handles must retain
            // their own counter until the last close, even across processes.
            auto slot = std::find_if(pool.semaphores, end, [](auto& item) {
                return !item.name[0] && !InterlockedCompareExchange(&item.references, 0, 0);
            });
            if (slot == end) {
                if (pool.semCount == std::size(pool.semaphores)) return errNoSpc;
                slot = pool.semaphores + pool.semCount++;
            }
            std::memcpy(slot->name, name.data(), name.size());
            slot->name[name.size()] = 0;
            slot->uid = uid;
            slot->gid = groupCount ? groups[0] : 0;
            slot->mode = mode & 0777;
            slot->value = LONG(value);
            found = slot;
        } else {
            if ((flags & oCreat) && (flags & oExcl)) return errExist;
            unsigned shift = uid == found->uid ? 6 :
                (std::find(groups, groups + groupCount, found->gid) != groups + groupCount ? 3 : 0);
            if (uid && !((found->mode >> shift) & 4u)) return errAccess;
        }
        InterlockedIncrement(&found->references);
        out = found;
        return 0;
    }

    static void close(BootMemory::Semaphore& sem) { InterlockedDecrement(&sem.references); }

    static int unlink(BootMemory& pool, std::string_view name, uint32_t uid) {
        if (name.empty()) return errInval;
        if (name.size() >= sizeof(BootMemory::Semaphore::name)) return errNameTooLong;
        BootMemory::Lock lock(pool);
        if (!lock.owner) return errAgain;
        auto end = pool.semaphores + pool.semCount;
        auto found = std::find_if(pool.semaphores, end, [&](const auto& item) {
            return item.name[0] && name == item.name;
        });
        if (found == end) return errNoEnt;
        if (uid && uid != found->uid) return errAccess;
        found->name[0] = 0;
        return 0;
    }

    static int tryWait(BootMemory::Semaphore& sem) {
        for (;;) {
            LONG cur = InterlockedCompareExchange(&sem.value, 0, 0);
            if (cur <= 0) return errAgain;
            if (InterlockedCompareExchange(&sem.value, cur - 1, cur) == cur) return 0;
        }
    }

    static int post(BootMemory::Semaphore& sem) {
        for (;;) {
            LONG cur = InterlockedCompareExchange(&sem.value, 0, 0);
            if (cur >= LONG(maxValue)) return errOverflow;
            if (InterlockedCompareExchange(&sem.value, cur + 1, cur) == cur) return 0;
        }
    }
};

// Crash-safe, bounded, versioned persistence for BootMemory's volume-scoped
// metadata (timezoneLinks, FileOwner table, GroupAcl, backup xattrs, and all
// five opaque MCM keys plus PosterBoard, Chrono, CloudKit and FinderInfo). Ephemeral IPC state (busy locks,
// shared memory objects, POSIX semaphores) is never persisted.
struct BootMemoryPersistence {
    static constexpr char magic[8] = {'I', 'U', 'W', 'P', 'B', 'M', '0', '1'};
    // Emit the oldest format capable of representing all live keys.
    static constexpr uint32_t formatVersion = 2, posterVersion = 3, chronoVersion = 4, cloudVersion = 5;
    static constexpr uint32_t finderVersion = 6, birthVersion = 7, snapshotVersion = 8, protectionVersion = 9;
    static constexpr unsigned keyCount(uint32_t version) {
        switch (version) {
            case formatVersion: return BootMemory::identityKeys;
            case posterVersion: return BootMemory::chronoBase;
            case chronoVersion: return BootMemory::cloudDatabaseUUID;
            case cloudVersion: return BootMemory::finderInfo;
            case finderVersion: return BootMemory::birthTime;
            case birthVersion: return BootMemory::snapshotBase;
            case snapshotVersion: case protectionVersion: return BootMemory::opaqueKeys;
            default: return 0;
        }
    }
    static constexpr uint32_t validTimezoneMask = 0x7u;
    static constexpr uint32_t validAclRightsMask = 0x3ffeu;
    // Darwin uid_t/gid_t are unsigned 32-bit values; _nobody is -2 (0xfffffffe)
    // and KAUTH_UID_NONE is -101 (0xffffff9b). UINT32_MAX is reserved as the
    // "unchanged" sentinel by chown/fchown.
    static constexpr uint32_t maxOwnerUidGid = UINT32_MAX - 1u;
    // Header, owners (fixed fields, ACL, two backup attributes), opaque records.
    static constexpr size_t maxPersistedBytes = 64u +
        BootMemory::ownerLimit * (44u + 12u + 2u * (1u + sizeof(BootMemory::FileOwner::Attribute::bytes))) +
        BootMemory::identityLimit * (8u + sizeof(BootMemory::ContainerIdentity::bytes));
    static constexpr uint64_t coalesceWindowMs = 1500;
    static constexpr uint64_t errorBackoffBaseMs = 1000;
    static constexpr uint64_t maxErrorBackoffMs = 30000;
    static constexpr DWORD persistLockWaitMs = 8000;
    static constexpr wchar_t fileName[] = L".iuwp-boot-memory.bin";
    static constexpr wchar_t tempPrefix[] = L".iuwp-boot-memory.bin.tmp.";
    static constexpr std::wstring_view fileNameView = L".iuwp-boot-memory.bin";
    static constexpr std::wstring_view tempPrefixView = L".iuwp-boot-memory.bin.tmp.";

    enum OwnerFlags : uint8_t {
        flagModeSet = 1 << 0,
        flagHasAcl = 1 << 1,
        flagAclInherited = 1 << 2,
        flagBackup0 = 1 << 3,
        flagBackup1 = 1 << 4,
        flagClassC = 1 << 5,
        flagAll = flagClassC | flagModeSet | flagHasAcl | flagAclInherited | flagBackup0 | flagBackup1,
    };

    struct Header {
        char magic[8];
        uint32_t version;
        uint32_t headerSize;
        uint32_t payloadSize;
        uint32_t checksum;
        uint64_t volumeSerial;
        uint8_t rootFileId[16];
        uint32_t timezoneLinks;
        uint32_t ownerCount;
        uint32_t identityCount;
        uint32_t reserved;
    };
    static_assert(sizeof(Header) == 64);

    enum class Status {
        ok,
        missing,
        ioError,
        corrupt,
    };

    enum class CommitStatus {
        committed,
        skippedStale,
        failed,
    };

    struct PayloadHashes {
        uint32_t crc;
        uint64_t fnv64;
        uint64_t alt64;
    };

    struct Fingerprint {
        uint64_t volumeSerial;
        uint64_t dirFileIdLo;
        uint64_t dirFileIdHi;
        uint32_t payloadSize;
        uint32_t checksum;
        uint32_t timezoneLinks;
        uint32_t ownerCount;
        uint32_t identityCount;
        uint64_t hash64;
        uint64_t altHash64;
    };

    static constexpr std::array<uint32_t, 256> makeCrc32Table() {
        std::array<uint32_t, 256> table{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            table[i] = c;
        }
        return table;
    }

    static uint32_t crc32(const uint8_t* data, size_t size) {
        static constexpr auto table = makeCrc32Table();
        uint32_t crc = 0xffffffffu;
        for (size_t i = 0; i < size; ++i)
            crc = (crc >> 8) ^ table[(crc ^ data[i]) & 0xffu];
        return ~crc;
    }

    static PayloadHashes computePayloadHashes(const uint8_t* data, size_t size) {
        static constexpr auto table = makeCrc32Table();
        uint32_t crc = 0xffffffffu;
        uint64_t fnv = 14695981039346656037ull;
        uint64_t alt = 0x9e3779b97f4a7c15ull ^ uint64_t(size);
        for (size_t i = 0; i < size; ++i) {
            const uint8_t byte = data[i];
            crc = (crc >> 8) ^ table[(crc ^ byte) & 0xffu];
            fnv ^= byte;
            fnv *= 1099511628211ull;
            alt = (alt ^ byte) * 0xbf58476d1ce4e5b9ull;
            alt ^= alt >> 29;
        }
        return {~crc, fnv, alt};
    }

    static Fingerprint makeFingerprint(const FILE_ID_INFO& dirId, uint32_t payloadSize,
                                       const PayloadHashes& hashes, uint32_t timezoneLinks,
                                       uint32_t ownerCount, uint32_t identityCount) {
        static_assert(sizeof(dirId.FileId.Identifier) == 16);
        uint64_t lo = 0, hi = 0;
        std::memcpy(&lo, dirId.FileId.Identifier, 8);
        std::memcpy(&hi, dirId.FileId.Identifier + 8, 8);
        return {dirId.VolumeSerialNumber, lo, hi, payloadSize, hashes.crc,
                timezoneLinks, ownerCount, identityCount, hashes.fnv64, hashes.alt64};
    }

    static bool matchesBaseline(const BootMemory& pool, const Fingerprint& fp) {
        return InterlockedCompareExchange(const_cast<LONG*>(&pool.persistedHasBaseline), 0, 0) != 0 &&
               pool.persistedVolumeSerial == fp.volumeSerial &&
               pool.persistedDirFileIdLo == fp.dirFileIdLo &&
               pool.persistedDirFileIdHi == fp.dirFileIdHi &&
               pool.persistedPayloadSize == fp.payloadSize &&
               pool.persistedChecksum == fp.checksum &&
               pool.persistedTimezoneLinks == fp.timezoneLinks &&
               pool.persistedOwnerCount == fp.ownerCount &&
               pool.persistedIdentityCount == fp.identityCount &&
               pool.persistedHash64 == fp.hash64 &&
               pool.persistedAltHash64 == fp.altHash64;
    }

    static void recordBaseline(BootMemory& pool, const Fingerprint& fp, bool durable) {
        pool.persistedVolumeSerial = fp.volumeSerial;
        pool.persistedDirFileIdLo = fp.dirFileIdLo;
        pool.persistedDirFileIdHi = fp.dirFileIdHi;
        pool.persistedPayloadSize = fp.payloadSize;
        pool.persistedChecksum = fp.checksum;
        pool.persistedTimezoneLinks = fp.timezoneLinks;
        pool.persistedOwnerCount = fp.ownerCount;
        pool.persistedIdentityCount = fp.identityCount;
        pool.persistedHash64 = fp.hash64;
        pool.persistedAltHash64 = fp.altHash64;
        InterlockedExchange(&pool.persistedHasBaseline, 1);
        InterlockedExchange64(&pool.persistedLastFlushMs, LONGLONG(GetTickCount64()));
        InterlockedExchange64(&pool.persistRetryAfterMs, 0);
        InterlockedExchange(&pool.persistConsecutiveFailures, 0);
        InterlockedExchange(&pool.persistedDirty, durable ? 0 : 1);
    }

    static void clearBaseline(BootMemory& pool) {
        InterlockedExchange(&pool.persistedHasBaseline, 0);
        InterlockedExchange64(&pool.persistedLastFlushMs, 0);
        InterlockedExchange64(&pool.persistRetryAfterMs, 0);
        InterlockedExchange64(&pool.persistedBaselineGen, 0);
        InterlockedExchange(&pool.persistConsecutiveFailures, 0);
        pool.persistedVolumeSerial = 0;
        pool.persistedDirFileIdLo = 0;
        pool.persistedDirFileIdHi = 0;
        pool.persistedPayloadSize = 0;
        pool.persistedChecksum = 0;
        pool.persistedTimezoneLinks = 0;
        pool.persistedOwnerCount = 0;
        pool.persistedIdentityCount = 0;
        pool.persistedHash64 = 0;
        pool.persistedAltHash64 = 0;
        InterlockedExchange(&pool.persistedDirty, 0);
    }

    static bool isReservedWide(std::wstring_view leaf) {
        if (leaf.empty()) return false;
        if (leaf.size() == fileNameView.size() &&
            CompareStringOrdinal(leaf.data(), int(leaf.size()), fileNameView.data(), int(fileNameView.size()), TRUE) == CSTR_EQUAL)
            return true;
        if (leaf.size() > tempPrefixView.size() &&
            CompareStringOrdinal(leaf.data(), int(tempPrefixView.size()), tempPrefixView.data(), int(tempPrefixView.size()), TRUE) == CSTR_EQUAL)
            return true;
        // Guard NTFS 8.3 short aliases for the reserved file (e.g. IUWP-B~1, _IUWP-~1).
        if (leaf.size() <= 8) {
            auto tilde = leaf.find(L'~');
            if (tilde != leaf.npos && tilde >= 5 && tilde + 1 < leaf.size() &&
                leaf.find_first_not_of(L"0123456789", tilde + 1) == leaf.npos) {
                auto prefix = leaf.substr(0, tilde);
                if (CompareStringOrdinal(prefix.data(), int(prefix.size()), L"IUWP-B", std::min<int>(int(prefix.size()), 6), TRUE) == CSTR_EQUAL ||
                    CompareStringOrdinal(prefix.data(), int(prefix.size()), L".IUWP-", std::min<int>(int(prefix.size()), 6), TRUE) == CSTR_EQUAL ||
                    CompareStringOrdinal(prefix.data(), int(prefix.size()), L"IUWPBM", std::min<int>(int(prefix.size()), 6), TRUE) == CSTR_EQUAL)
                    return true;
            }
        }
        return false;
    }

    static bool isReservedHostName(std::string_view first) {
        if (first.empty() || first.size() > 255) return false;
        wchar_t wide[255];
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, first.data(), int(first.size()), wide, int(std::size(wide)));
        if (!n) return false;
        return isReservedWide(std::wstring_view(wide, size_t(n)));
    }

    static std::filesystem::path filePath(const std::filesystem::path& dataDir) {
        return dataDir / fileName;
    }

    static bool directoryIdentity(const std::filesystem::path& dir, FILE_ID_INFO& out) {
        HANDLE h = CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        FILE_BASIC_INFO basic{};
        FILE_ID_INFO id{};
        const bool ok = GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic) &&
                        !(basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                        (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                        GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id);
        CloseHandle(h);
        if (!ok) return false;
        out = id;
        return true;
    }

    static bool directoryVolumeSerial(const std::filesystem::path& dir, uint64_t& serial) {
        FILE_ID_INFO id{};
        if (!directoryIdentity(dir, id)) return false;
        serial = id.VolumeSerialNumber;
        return true;
    }

    static void cleanupTempFiles(const std::filesystem::path& dataDir) noexcept {
        std::wstring pattern = (dataDir / (std::wstring(tempPrefix) + L"*")).native();
        WIN32_FIND_DATAW found{};
        HANDLE search = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
        if (search == INVALID_HANDLE_VALUE) return;
        do {
            if ((found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
                continue;
            std::wstring_view name(found.cFileName);
            if (name.size() <= tempPrefixView.size()) continue;
            if (CompareStringOrdinal(name.data(), int(tempPrefixView.size()), tempPrefixView.data(), int(tempPrefixView.size()), TRUE) != CSTR_EQUAL)
                continue;
            auto candidate = dataDir / name;
            DeleteFileW(candidate.c_str());
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }

    template<class T>
    static void appendVal(std::vector<uint8_t>& out, const T& value) {
        const auto* p = reinterpret_cast<const uint8_t*>(&value);
        out.insert(out.end(), p, p + sizeof(T));
    }

    template<class T>
    static bool readVal(const uint8_t* data, size_t size, size_t& cursor, T& value) {
        if (size - cursor < sizeof(T)) return false;
        std::memcpy(&value, data + cursor, sizeof(T));
        cursor += sizeof(T);
        return true;
    }

    static bool writeAll(HANDLE h, const void* buffer, size_t length) {
        const auto* ptr = static_cast<const uint8_t*>(buffer);
        while (length) {
            DWORD chunk = DWORD(std::min<size_t>(length, 16u << 20));
            DWORD written = 0;
            if (!WriteFile(h, ptr, chunk, &written, nullptr) || !written) return false;
            ptr += written;
            length -= written;
        }
        return true;
    }

    static bool serializeAndFingerprint(const FILE_ID_INFO& dirId, const BootMemory& pool,
                                        std::vector<uint8_t>& payload, uint32_t& liveIdentities,
                                        uint32_t& tzLinks, Fingerprint& fp, const char** errorOut,
                                        uint32_t* version = nullptr) {
        if (version) *version = formatVersion;
        auto fail = [&](const char* reason) {
            if (errorOut) *errorOut = reason;
            return false;
        };
        if (pool.ownerCount > BootMemory::ownerLimit) return fail("owner count exceeds limit");
        if (pool.identityCount > BootMemory::identityLimit) return fail("identity count exceeds limit");

        payload.clear();
        const size_t expected = std::min<size_t>(
            maxPersistedBytes, 64u + size_t(pool.ownerCount) * 48u + size_t(pool.identityCount) * 64u);
        if (payload.capacity() < expected) payload.reserve(expected);

        for (uint32_t i = 0; i < pool.ownerCount; ++i) {
            const auto& owner = pool.owners[i];
            if (owner.privateMode > 0777u) return fail("invalid privateMode");
            if (!owner.modeSet && owner.privateMode != 0) return fail("modeSet/privateMode mismatch");
            if (owner.uid > maxOwnerUidGid || owner.gid > maxOwnerUidGid) return fail("uid/gid out of bounds");
            const bool hasAcl = owner.acl.gid || owner.acl.rights || owner.acl.children || owner.acl.inherited;
            if (hasAcl && (owner.acl.gid > maxOwnerUidGid ||
                           (owner.acl.rights & ~validAclRightsMask) ||
                           (owner.acl.children & ~validAclRightsMask)))
                return fail("invalid GroupAcl");
            uint8_t flags = 0;
            if (owner.modeSet) flags |= flagModeSet;
            if (owner.protection == BootMemory::classC) {
                flags |= flagClassC;
                if (version) *version = std::max(*version, protectionVersion);
            } else if (owner.protection != BootMemory::classD) return fail("invalid protection class");
            if (hasAcl) flags |= flagHasAcl;
            if (owner.acl.inherited) flags |= flagAclInherited;
            if (owner.backup[0].present) flags |= flagBackup0;
            if (owner.backup[1].present) flags |= flagBackup1;

            uint8_t rec[44];
            size_t off = 0;
            std::memcpy(rec + off, &owner.id.VolumeSerialNumber, 8); off += 8;
            std::memcpy(rec + off, owner.id.FileId.Identifier, sizeof(owner.id.FileId.Identifier)); off += sizeof(owner.id.FileId.Identifier);
            std::memcpy(rec + off, &owner.created, 8); off += 8;
            std::memcpy(rec + off, &owner.uid, 4); off += 4;
            std::memcpy(rec + off, &owner.gid, 4); off += 4;
            std::memcpy(rec + off, &owner.privateMode, 2); off += 2;
            rec[off++] = flags;
            rec[off++] = 0;
            payload.insert(payload.end(), rec, rec + off);
            if (hasAcl) {
                uint8_t aclRec[12];
                std::memcpy(aclRec + 0, &owner.acl.gid, 4);
                std::memcpy(aclRec + 4, &owner.acl.rights, 4);
                std::memcpy(aclRec + 8, &owner.acl.children, 4);
                payload.insert(payload.end(), aclRec, aclRec + sizeof aclRec);
            }
            for (unsigned k = 0; k < 2; ++k) {
                if (!owner.backup[k].present) continue;
                const uint8_t len = owner.backup[k].length;
                if (len > sizeof(owner.backup[k].bytes)) return fail("backup xattr exceeds limit");
                uint8_t bRec[1 + sizeof(owner.backup[k].bytes)];
                bRec[0] = len;
                if (len) std::memcpy(bRec + 1, owner.backup[k].bytes, len);
                payload.insert(payload.end(), bRec, bRec + 1 + len);
            }
        }

        liveIdentities = 0;
        if (pool.identityCount) {
            for (uint32_t i = 0; i < pool.ownerCount; ++i) {
                for (unsigned key = 0; key < BootMemory::opaqueKeys; ++key) {
                    const uint16_t slot = pool.identitySlots[i][key];
                    if (!slot) continue;
                    if (slot > BootMemory::identityLimit) return fail("identity slot out of bounds");
                    const auto& entry = pool.identities[slot - 1];
                    if (!entry.present) continue;
                    if (key == BootMemory::cloudDatabaseUUID && entry.length != BootMemory::databaseUUIDBytes)
                        return fail("invalid CloudKit database UUID length");
                    if (key == BootMemory::finderInfo && entry.length != sizeof(BootMemory::FinderInfo))
                        return fail("invalid FinderInfo length");
                    if (key == BootMemory::birthTime && !BootMemory::validBirthTime(entry.bytes, entry.length))
                        return fail("invalid creation time");
                    if (key >= BootMemory::snapshotBase && !BootMemory::validSnapshotLength(key, entry.length))
                        return fail("invalid snapshot attribute length");
                    if (entry.length > sizeof(entry.bytes)) return fail("identity length exceeds limit");
                    if (liveIdentities >= BootMemory::identityLimit) return fail("identity count exceeds limit");
                    if (version && key >= BootMemory::identityKeys)
                        *version = std::max(*version, key >= BootMemory::snapshotBase ? snapshotVersion :
                                                     key == BootMemory::birthTime ? birthVersion :
                                                     key == BootMemory::finderInfo ? finderVersion :
                                                     key == BootMemory::cloudDatabaseUUID ? cloudVersion :
                                                     key >= BootMemory::chronoBase ? chronoVersion : posterVersion);
                    const uint16_t keyIndex = uint16_t(key);
                    uint8_t idRec[8];
                    std::memcpy(idRec + 0, &i, 4);
                    std::memcpy(idRec + 4, &keyIndex, 2);
                    std::memcpy(idRec + 6, &entry.length, 2);
                    payload.insert(payload.end(), idRec, idRec + sizeof idRec);
                    if (entry.length) payload.insert(payload.end(), entry.bytes, entry.bytes + entry.length);
                    ++liveIdentities;
                }
            }
        }

        if (sizeof(Header) + payload.size() > maxPersistedBytes) return fail("serialized state exceeds limit");
        tzLinks = uint32_t(InterlockedCompareExchange(const_cast<LONG*>(&pool.timezoneLinks), 0, 0)) & validTimezoneMask;
        const auto hashes = computePayloadHashes(payload.data(), payload.size());
        fp = makeFingerprint(dirId, uint32_t(payload.size()), hashes, tzLinks, pool.ownerCount, liveIdentities);
        return true;
    }

    // Caller holds BootMemory::FileLock (or owns pool exclusively).
    // Returns true only when serialized state is verified identical to the last saved baseline.
    static bool stateMatchesBaseline(const std::filesystem::path& dataDir, BootMemory& pool,
                                     const FILE_ID_INFO* knownDirId = nullptr) {
        if (!InterlockedCompareExchange(&pool.persistedHasBaseline, 0, 0)) return false;
        if (dataDir.empty()) return false;
        FILE_ID_INFO dirId{};
        if (knownDirId) dirId = *knownDirId;
        else if (!directoryIdentity(dataDir, dirId)) return false;
        thread_local std::vector<uint8_t> payload;
        uint32_t liveIdentities = 0, tzLinks = 0;
        Fingerprint fp{};
        if (!serializeAndFingerprint(dirId, pool, payload, liveIdentities, tzLinks, fp, nullptr)) return false;
        return matchesBaseline(pool, fp);
    }

    struct Snapshot {
        Header header{};
        Fingerprint fp{};
        std::vector<uint8_t> payload;
        LONGLONG generation = 0;
        LONGLONG mutationSeq = 0;
        uint64_t tempSeq = 0;
        bool durable = false;
        bool noOp = false;
    };

    struct ScopedFileLockRelease {
        BootMemory* pool = nullptr;
        explicit ScopedFileLockRelease(BootMemory& p) : pool(&p) {
            pool->release(false);
        }
        ScopedFileLockRelease(const ScopedFileLockRelease&) = delete;
        ScopedFileLockRelease& operator=(const ScopedFileLockRelease&) = delete;
        ~ScopedFileLockRelease() {
            if (!pool) return;
            pool->acquire(false, INFINITE);
        }
    };

    static void recordFailureLocked(BootMemory& pool, const char* reason, DWORD winErr,
                                    const char** errorOut, DWORD* winErrorOut) {
        const LONG failures = InterlockedIncrement(&pool.persistConsecutiveFailures);
        const uint64_t shift = uint64_t(std::min<LONG>(std::max<LONG>(failures - 1, 0), 6));
        const uint64_t backoffMs = std::min<uint64_t>(maxErrorBackoffMs, errorBackoffBaseMs << shift);
        const uint64_t now = GetTickCount64();
        InterlockedExchange64(&pool.persistedLastFlushMs, LONGLONG(now));
        InterlockedExchange64(&pool.persistRetryAfterMs, LONGLONG(now + backoffMs));
        InterlockedExchange(&pool.persistedDirty, 1);
        if (errorOut) *errorOut = reason;
        if (winErrorOut) *winErrorOut = winErr;
    }

    // Caller holds BootMemory::FileLock (or owns pool exclusively).
    // Performs only fast in-memory serialization, fingerprinting, and baseline check.
    static bool captureSnapshotLocked(const std::filesystem::path& dataDir, BootMemory& pool,
                                      bool durable, Snapshot& snap,
                                      const char** errorOut = nullptr,
                                      const FILE_ID_INFO* knownDirId = nullptr,
                                      DWORD* winErrorOut = nullptr) {
        if (dataDir.empty()) {
            recordFailureLocked(pool, "empty data directory", 0, errorOut, winErrorOut);
            return false;
        }
        FILE_ID_INFO dirId{};
        if (knownDirId) dirId = *knownDirId;
        else if (!directoryIdentity(dataDir, dirId)) {
            recordFailureLocked(pool, "cannot read data volume serial", GetLastError(), errorOut, winErrorOut);
            return false;
        }

        uint32_t liveIdentities = 0, tzLinks = 0;
        const char* serErr = nullptr;
        uint32_t version;
        if (!serializeAndFingerprint(dirId, pool, snap.payload, liveIdentities, tzLinks, snap.fp, &serErr, &version)) {
            recordFailureLocked(pool, serErr, 0, errorOut, winErrorOut);
            return false;
        }
        // Strict no-op skip: when serialized state matches the baseline and
        // either this save is non-durable or the baseline is already durable,
        // avoid allocating a temp file, flushing, or renaming.
        if (matchesBaseline(pool, snap.fp) && (!durable || !InterlockedCompareExchange(&pool.persistedDirty, 0, 0))) {
            snap.noOp = true;
            return true;
        }

        snap.noOp = false;
        snap.durable = durable;
        snap.header = {};
        std::memcpy(snap.header.magic, magic, sizeof magic);
        snap.header.version = version;
        snap.header.headerSize = sizeof(Header);
        snap.header.payloadSize = snap.fp.payloadSize;
        snap.header.checksum = snap.fp.checksum;
        snap.header.volumeSerial = dirId.VolumeSerialNumber;
        std::memcpy(snap.header.rootFileId, dirId.FileId.Identifier, sizeof snap.header.rootFileId);
        snap.header.timezoneLinks = tzLinks;
        snap.header.ownerCount = pool.ownerCount;
        snap.header.identityCount = liveIdentities;
        snap.header.reserved = 0;

        snap.tempSeq = ++pool.persistedSequence;
        snap.generation = InterlockedIncrement64(&pool.persistGeneration);
        snap.mutationSeq = InterlockedCompareExchange64(&pool.persistMutationSeq, 0, 0);
        // Advance last-flush timestamp while still under FileLock so concurrent
        // writers coalesce instead of queueing behind persistBusy.
        InterlockedExchange64(&pool.persistedLastFlushMs, LONGLONG(GetTickCount64()));
        return true;
    }

    // Caller must NOT hold BootMemory::FileLock.
    // Serializes all disk I/O under BootMemory::PersistLock and refuses to let
    // an older snapshot generation overwrite a newer committed snapshot.
    static CommitStatus commitSnapshot(const std::filesystem::path& dataDir, BootMemory& pool,
                                       const Snapshot& snap, const char** errorOut = nullptr,
                                       DWORD* winErrorOut = nullptr) {
        auto fail = [&](const char* reason, DWORD winErr = 0) {
            if (errorOut) *errorOut = reason;
            if (winErrorOut) *winErrorOut = winErr;
            return CommitStatus::failed;
        };
        BootMemory::PersistLock persistLock(pool, persistLockWaitMs);
        if (!persistLock.owner)
            return fail("timed out waiting for persistence writer lock", WAIT_TIMEOUT);

        const LONGLONG committed = InterlockedCompareExchange64(&pool.persistedCommittedGen, 0, 0);
        if (snap.generation <= committed)
            return CommitStatus::skippedStale;

        const auto tmp = dataDir / (std::wstring(tempPrefix) + std::to_wstring(GetCurrentProcessId()) +
                                    L"." + std::to_wstring(snap.tempSeq));
        const auto dst = filePath(dataDir);

        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return fail("cannot create temp persistence file", GetLastError());
        bool ok = writeAll(h, &snap.header, sizeof snap.header) &&
                  (snap.payload.empty() || writeAll(h, snap.payload.data(), snap.payload.size())) &&
                  (!snap.durable || FlushFileBuffers(h));
        const DWORD writeErr = ok ? 0 : GetLastError();
        CloseHandle(h);
        if (!ok) {
            DeleteFileW(tmp.c_str());
            return fail("cannot write temp persistence file", writeErr);
        }
        const DWORD moveFlags = MOVEFILE_REPLACE_EXISTING | (snap.durable ? MOVEFILE_WRITE_THROUGH : 0u);
        if (!MoveFileExW(tmp.c_str(), dst.c_str(), moveFlags)) {
            const DWORD moveErr = GetLastError();
            DeleteFileW(tmp.c_str());
            return fail("cannot atomically replace persistence file", moveErr);
        }
        InterlockedExchange64(&pool.persistedCommittedGen, snap.generation);
        return CommitStatus::committed;
    }

    // Caller holds BootMemory::FileLock (or owns pool exclusively).
    static bool finishSaveLocked(BootMemory& pool, const Snapshot& snap, CommitStatus status,
                                 const char* commitErr, DWORD commitWinErr,
                                 const char** errorOut = nullptr, DWORD* winErrorOut = nullptr) {
        if (status == CommitStatus::skippedStale) return true;
        if (status == CommitStatus::failed) {
            recordFailureLocked(pool, commitErr, commitWinErr, errorOut, winErrorOut);
            return false;
        }
        if (snap.generation >= InterlockedCompareExchange64(&pool.persistedBaselineGen, 0, 0)) {
            InterlockedExchange64(&pool.persistedBaselineGen, snap.generation);
            const bool cleanDurable =
                snap.durable &&
                snap.mutationSeq == InterlockedCompareExchange64(&pool.persistMutationSeq, 0, 0) &&
                snap.generation == InterlockedCompareExchange64(&pool.persistGeneration, 0, 0);
            recordBaseline(pool, snap.fp, cleanDurable);
        }
        return true;
    }

    // Caller ALREADY holds BootMemory::FileLock. Snapshots under FileLock,
    // releases FileLock for ALL disk I/O under PersistLock, then re-acquires
    // FileLock before updating the baseline and returning.
    static bool saveLocked(const std::filesystem::path& dataDir, BootMemory& pool, bool durable,
                           const char** errorOut = nullptr, const FILE_ID_INFO* knownDirId = nullptr,
                           DWORD* winErrorOut = nullptr) {
        Snapshot snap{};
        if (!captureSnapshotLocked(dataDir, pool, durable, snap, errorOut, knownDirId, winErrorOut))
            return false;
        if (snap.noOp) return true;

        CommitStatus status = CommitStatus::failed;
        const char* commitErr = nullptr;
        DWORD commitWinErr = 0;
        {
            ScopedFileLockRelease release(pool);
            status = commitSnapshot(dataDir, pool, snap, &commitErr, &commitWinErr);
        }
        return finishSaveLocked(pool, snap, status, commitErr, commitWinErr, errorOut, winErrorOut);
    }

    // Caller does NOT hold BootMemory::FileLock. Acquires FileLock only for
    // fast in-memory snapshot capture and baseline update; ALL disk I/O runs
    // under PersistLock with FileLock released.
    static bool save(const std::filesystem::path& dataDir, BootMemory& pool, bool durable,
                     const char** errorOut = nullptr, const FILE_ID_INFO* knownDirId = nullptr,
                     DWORD* winErrorOut = nullptr) {
        Snapshot snap{};
        {
            BootMemory::FileLock lock(pool);
            if (!lock.owner) {
                recordFailureLocked(pool, "timed out acquiring file metadata lock", WAIT_TIMEOUT, errorOut, winErrorOut);
                return false;
            }
            if (!captureSnapshotLocked(dataDir, pool, durable, snap, errorOut, knownDirId, winErrorOut))
                return false;
            if (snap.noOp) return true;
        }
        const char* commitErr = nullptr;
        DWORD commitWinErr = 0;
        const CommitStatus status = commitSnapshot(dataDir, pool, snap, &commitErr, &commitWinErr);
        BootMemory::FileLock lock(pool);
        if (!lock.owner) {
            if (status == CommitStatus::failed) {
                if (errorOut) *errorOut = commitErr;
                if (winErrorOut) *winErrorOut = commitWinErr;
                return false;
            }
            return true;
        }
        return finishSaveLocked(pool, snap, status, commitErr, commitWinErr, errorOut, winErrorOut);
    }

    static void clearPersistentState(BootMemory& pool) {
        InterlockedExchange(&pool.timezoneLinks, 0);
        pool.ownerCount = 0;
        std::memset(pool.ownerHeads, 0, sizeof pool.ownerHeads);
        std::memset(pool.ownerNext, 0, sizeof pool.ownerNext);
        std::memset(pool.owners, 0, sizeof pool.owners);
        std::memset(pool.identities, 0, sizeof pool.identities);
        std::memset(pool.identitySlots, 0, sizeof pool.identitySlots);
        std::memset(pool.identityNext, 0, sizeof pool.identityNext);
        pool.identityCount = 0;
        pool.freeIdentity = 0;
        clearBaseline(pool);
    }

    static HANDLE openById(HANDLE volumeHint, const FILE_ID_INFO& id) {
        FILE_ID_DESCRIPTOR desc{};
        desc.dwSize = sizeof(desc);
        desc.Type = ExtendedFileIdType;
        desc.ExtendedFileId = id.FileId;
        return OpenFileById(volumeHint, &desc, FILE_READ_ATTRIBUTES,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    }

    static bool isOwnerAlive(HANDLE volumeHint, const BootMemory::FileOwner& owner, bool staleIdIsInvalid = true) {
        HANDLE fh = openById(volumeHint, owner.id);
        if (fh == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ||
                (staleIdIsInvalid && err == ERROR_INVALID_PARAMETER))
                return false;
            // Prune only on confirmed deletion; keep entries on transient errors.
            return true;
        }
        FILE_BASIC_INFO basic{};
        bool alive = true;
        if (GetFileInformationByHandleEx(fh, FileBasicInfo, &basic, sizeof basic)) {
            if (basic.CreationTime.QuadPart != owner.created)
                alive = false;
        }
        CloseHandle(fh);
        return alive;
    }

    // Caller holds FileLock, with no retained pointers into owners[]. Start
    // at recent temporary files. Never infer deletion from a missing path
    // in a directory walk: an unlinked open fd may still own the file ID.
    static bool reserveOwnerLocked(const std::filesystem::path& dataDir, BootMemory& pool) {
        if (pool.ownerCount < BootMemory::ownerLimit) return true;
        HANDLE hint = CreateFileW(dataDir.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (hint == INVALID_HANDLE_VALUE) return false;
        FILE_ID_INFO volume{};
        const auto before = pool.ownerCount;
        if (GetFileInformationByHandleEx(hint, FileIdInfo, &volume, sizeof volume)) {
            // NTFS reports ERROR_INVALID_PARAMETER for a stale file reference.
            // First establish that this volume accepts the exact lookup form.
            HANDLE probe = openById(hint, volume);
            if (probe == INVALID_HANDLE_VALUE) {
                CloseHandle(hint);
                return false;
            }
            CloseHandle(probe);
            wchar_t fsName[32]{};
            const bool ntfs = GetVolumeInformationByHandleW(hint, nullptr, 0, nullptr, nullptr, nullptr,
                fsName, DWORD(std::size(fsName))) && !std::wcscmp(fsName, L"NTFS");
            for (uint32_t i = before; i && before - pool.ownerCount < 128;) {
                auto& owner = pool.owners[--i];
                if (owner.id.VolumeSerialNumber != volume.VolumeSerialNumber ||
                    isOwnerAlive(hint, owner, ntfs)) continue;
                for (unsigned k = 0; k < BootMemory::opaqueKeys; ++k)
                    pool.removeIdentity(owner, k);
                const auto last = --pool.ownerCount;
                if (i != last) {
                    owner = pool.owners[last];
                    std::memcpy(pool.identitySlots[i], pool.identitySlots[last], sizeof pool.identitySlots[i]);
                }
                pool.owners[last] = {};
                std::memset(pool.identitySlots[last], 0, sizeof pool.identitySlots[last]);
            }
        }
        CloseHandle(hint);
        if (pool.ownerCount == before) return false;
        std::memset(pool.ownerHeads, 0, sizeof pool.ownerHeads);
        for (uint32_t i = 0; i < pool.ownerCount; ++i) {
            auto& head = pool.ownerHeads[BootMemory::ownerBucket(pool.owners[i])];
            pool.ownerNext[i] = head;
            head = uint16_t(i + 1);
        }
        InterlockedIncrement64(&pool.persistMutationSeq);
        InterlockedExchange(&pool.persistedDirty, 1);
        return true;
    }

    // Caller holds BootMemory::FileLock (or owns pool exclusively).
    static Status load(const std::filesystem::path& dataDir, BootMemory& pool,
                       const char** errorOut = nullptr, bool pruneDead = true, bool trace = false) {
        auto reject = [&](Status status, const char* reason) {
            if (errorOut) *errorOut = reason;
            if (status != Status::missing)
                std::fprintf(stderr, "system-data persistence ignored: %s\n", reason);
            return status;
        };
        if (dataDir.empty()) return Status::missing;
        cleanupTempFiles(dataDir);

        FILE_ID_INFO dirId{};
        if (!directoryIdentity(dataDir, dirId))
            return reject(Status::ioError, "cannot read data volume serial");
        const uint64_t dirSerial = dirId.VolumeSerialNumber;

        const auto path = filePath(dataDir);
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return Status::missing;
            return reject(Status::ioError, "cannot open persistence file");
        }
        FILE_BASIC_INFO basic{};
        FILE_STANDARD_INFO standard{};
        const bool infoOk = GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic) &&
                            GetFileInformationByHandleEx(h, FileStandardInfo, &standard, sizeof standard);
        if (!infoOk) {
            CloseHandle(h);
            return reject(Status::ioError, "cannot query persistence file metadata");
        }
        if ((basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            (basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            standard.Directory || standard.NumberOfLinks != 1) {
            CloseHandle(h);
            return reject(Status::corrupt, "persistence file must be a unique regular file");
        }
        if (standard.EndOfFile.QuadPart < LONGLONG(sizeof(Header)) ||
            uint64_t(standard.EndOfFile.QuadPart) > maxPersistedBytes) {
            CloseHandle(h);
            return reject(Status::corrupt, "persistence file size out of bounds");
        }

        const size_t fileSize = size_t(standard.EndOfFile.QuadPart);
        std::vector<uint8_t> raw(fileSize);
        size_t totalRead = 0;
        while (totalRead < fileSize) {
            DWORD chunk = DWORD(std::min<size_t>(fileSize - totalRead, 16u << 20));
            DWORD got = 0;
            if (!ReadFile(h, raw.data() + totalRead, chunk, &got, nullptr) || !got) {
                CloseHandle(h);
                return reject(Status::ioError, "cannot read persistence file");
            }
            totalRead += got;
        }
        CloseHandle(h);

        Header header{};
        std::memcpy(&header, raw.data(), sizeof header);
        if (std::memcmp(header.magic, magic, sizeof magic) != 0)
            return reject(Status::corrupt, "invalid magic");
        const auto keys = keyCount(header.version);
        if (!keys)
            return reject(Status::corrupt, "unsupported format version");
        if (header.headerSize != sizeof(Header))
            return reject(Status::corrupt, "invalid header size");
        if (header.reserved != 0)
            return reject(Status::corrupt, "non-zero reserved header field");
        if (sizeof(Header) + size_t(header.payloadSize) != fileSize)
            return reject(Status::corrupt, "payload size mismatch");
        if (header.volumeSerial != dirSerial)
            return reject(Status::corrupt, "volume serial mismatch");
        if (std::memcmp(header.rootFileId, dirId.FileId.Identifier, sizeof header.rootFileId) != 0)
            return reject(Status::corrupt, "root directory file ID mismatch (copied volume)");
        if (header.timezoneLinks & ~validTimezoneMask)
            return reject(Status::corrupt, "invalid timezone link mask");
        if (header.ownerCount > BootMemory::ownerLimit)
            return reject(Status::corrupt, "owner count exceeds limit");
        if (header.identityCount > BootMemory::identityLimit)
            return reject(Status::corrupt, "identity count exceeds limit");

        const uint8_t* payload = raw.data() + sizeof(Header);
        const size_t payloadSize = header.payloadSize;
        const auto hashes = computePayloadHashes(payload, payloadSize);
        if (hashes.crc != header.checksum)
            return reject(Status::corrupt, "checksum mismatch");

        struct Staged {
            uint32_t ownerCount = 0;
            uint16_t ownerHeads[BootMemory::bucketCount]{};
            uint16_t ownerNext[BootMemory::ownerLimit]{};
            BootMemory::FileOwner owners[BootMemory::ownerLimit]{};
            BootMemory::ContainerIdentity identities[BootMemory::identityLimit]{};
            uint16_t identitySlots[BootMemory::ownerLimit][BootMemory::opaqueKeys]{};
            uint16_t identityCount = 0;
        };
        auto staged = std::make_unique<Staged>();
        auto stagedFind = [&](const BootMemory::FileOwner& key) -> bool {
            for (auto n = staged->ownerHeads[BootMemory::ownerBucket(key)]; n; n = staged->ownerNext[n - 1]) {
                const auto& item = staged->owners[n - 1];
                if (item.created == key.created && item.id.VolumeSerialNumber == key.id.VolumeSerialNumber &&
                    !std::memcmp(&item.id.FileId, &key.id.FileId, sizeof key.id.FileId))
                    return true;
            }
            return false;
        };

        size_t cursor = 0;
        for (uint32_t i = 0; i < header.ownerCount; ++i) {
            BootMemory::FileOwner owner{};
            uint8_t flags = 0, reserved = 0;
            if (!readVal(payload, payloadSize, cursor, owner.id.VolumeSerialNumber))
                return reject(Status::corrupt, "truncated owner volume serial");
            if (owner.id.VolumeSerialNumber != dirSerial)
                return reject(Status::corrupt, "owner volume serial mismatch");
            if (payloadSize - cursor < sizeof(owner.id.FileId.Identifier))
                return reject(Status::corrupt, "truncated owner file ID");
            std::memcpy(owner.id.FileId.Identifier, payload + cursor, sizeof(owner.id.FileId.Identifier));
            cursor += sizeof(owner.id.FileId.Identifier);
            if (!readVal(payload, payloadSize, cursor, owner.created) ||
                !readVal(payload, payloadSize, cursor, owner.uid) ||
                !readVal(payload, payloadSize, cursor, owner.gid) ||
                !readVal(payload, payloadSize, cursor, owner.privateMode) ||
                !readVal(payload, payloadSize, cursor, flags) ||
                !readVal(payload, payloadSize, cursor, reserved))
                return reject(Status::corrupt, "truncated owner record");
            if (reserved != 0 || (flags & ~flagAll) || (header.version < protectionVersion && (flags & flagClassC)))
                return reject(Status::corrupt, "invalid owner flags");
            if (owner.uid > maxOwnerUidGid || owner.gid > maxOwnerUidGid)
                return reject(Status::corrupt, "owner uid/gid out of bounds");
            if (owner.privateMode > 0777u)
                return reject(Status::corrupt, "owner privateMode out of bounds");
            owner.modeSet = (flags & flagModeSet) != 0;
            owner.protection = (flags & flagClassC) ? BootMemory::classC : BootMemory::classD;
            if (!owner.modeSet && owner.privateMode != 0)
                return reject(Status::corrupt, "modeSet/privateMode mismatch");
            if (flags & flagHasAcl) {
                if (!readVal(payload, payloadSize, cursor, owner.acl.gid) ||
                    !readVal(payload, payloadSize, cursor, owner.acl.rights) ||
                    !readVal(payload, payloadSize, cursor, owner.acl.children))
                    return reject(Status::corrupt, "truncated owner ACL");
                if (owner.acl.gid > maxOwnerUidGid ||
                    (owner.acl.rights & ~validAclRightsMask) ||
                    (owner.acl.children & ~validAclRightsMask))
                    return reject(Status::corrupt, "invalid owner ACL");
                owner.acl.inherited = (flags & flagAclInherited) != 0;
            } else if (flags & flagAclInherited) {
                return reject(Status::corrupt, "inherited flag without ACL");
            }
            for (unsigned k = 0; k < 2; ++k) {
                if (!(flags & (k == 0 ? flagBackup0 : flagBackup1))) continue;
                uint8_t len = 0;
                if (!readVal(payload, payloadSize, cursor, len))
                    return reject(Status::corrupt, "truncated backup xattr length");
                if (len > sizeof(owner.backup[k].bytes) || payloadSize - cursor < len)
                    return reject(Status::corrupt, "invalid backup xattr length");
                owner.backup[k].present = true;
                owner.backup[k].length = len;
                if (len) {
                    std::memcpy(owner.backup[k].bytes, payload + cursor, len);
                    cursor += len;
                }
            }
            if (stagedFind(owner))
                return reject(Status::corrupt, "duplicate owner record");
            auto& head = staged->ownerHeads[BootMemory::ownerBucket(owner)];
            staged->owners[i] = owner;
            staged->ownerNext[i] = head;
            head = uint16_t(i + 1);
            ++staged->ownerCount;
        }

        for (uint32_t j = 0; j < header.identityCount; ++j) {
            uint32_t ownerIndex = 0;
            uint16_t keyIndex = 0, len = 0;
            if (!readVal(payload, payloadSize, cursor, ownerIndex) ||
                !readVal(payload, payloadSize, cursor, keyIndex) ||
                !readVal(payload, payloadSize, cursor, len))
                return reject(Status::corrupt, "truncated identity record");
            if (ownerIndex >= staged->ownerCount || keyIndex >= keys)
                return reject(Status::corrupt, "identity index out of bounds");
            if (keyIndex == BootMemory::cloudDatabaseUUID && len != BootMemory::databaseUUIDBytes)
                return reject(Status::corrupt, "invalid CloudKit database UUID length");
            if (keyIndex == BootMemory::finderInfo && len != sizeof(BootMemory::FinderInfo))
                return reject(Status::corrupt, "invalid FinderInfo length");
            if (keyIndex >= BootMemory::snapshotBase && !BootMemory::validSnapshotLength(keyIndex, len))
                return reject(Status::corrupt, "invalid snapshot attribute length");
            if (len > sizeof(BootMemory::ContainerIdentity::bytes) || payloadSize - cursor < len)
                return reject(Status::corrupt, "invalid identity length");
            if (keyIndex == BootMemory::birthTime && !BootMemory::validBirthTime(payload + cursor, len))
                return reject(Status::corrupt, "invalid creation time");
            if (staged->identitySlots[ownerIndex][keyIndex] != 0)
                return reject(Status::corrupt, "duplicate identity slot");
            const uint16_t slot = ++staged->identityCount;
            staged->identitySlots[ownerIndex][keyIndex] = slot;
            auto& dst = staged->identities[slot - 1];
            dst.present = true;
            dst.length = len;
            if (len) {
                std::memcpy(dst.bytes, payload + cursor, len);
                cursor += len;
            }
        }

        if (cursor != payloadSize)
            return reject(Status::corrupt, "trailing data in persistence file");

        // Prune confirmed-dead tombstones (deleted or FileId-reused files) and
        // compact owners[], identitySlots[][], identities[], and hash chains.
        uint32_t prunedOwners = 0;
        uint32_t prunedIdentities = 0;
        if (pruneDead && staged->ownerCount > 0) {
            HANDLE volHint = CreateFileW(dataDir.c_str(), FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                         nullptr, OPEN_EXISTING,
                                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                         nullptr);
            if (volHint != INVALID_HANDLE_VALUE) {
                std::vector<uint8_t> alive(staged->ownerCount, 1);
                for (uint32_t i = 0; i < staged->ownerCount; ++i) {
                    if (!isOwnerAlive(volHint, staged->owners[i])) {
                        alive[i] = 0;
                        ++prunedOwners;
                    }
                }
                CloseHandle(volHint);
                if (prunedOwners > 0) {
                    auto compacted = std::make_unique<Staged>();
                    for (uint32_t i = 0; i < staged->ownerCount; ++i) {
                        if (!alive[i]) {
                            for (unsigned key = 0; key < BootMemory::opaqueKeys; ++key) {
                                if (staged->identitySlots[i][key]) ++prunedIdentities;
                            }
                            continue;
                        }
                        const uint32_t ni = compacted->ownerCount++;
                        compacted->owners[ni] = staged->owners[i];
                        auto& head = compacted->ownerHeads[BootMemory::ownerBucket(compacted->owners[ni])];
                        compacted->ownerNext[ni] = head;
                        head = uint16_t(ni + 1);
                        for (unsigned key = 0; key < BootMemory::opaqueKeys; ++key) {
                            const uint16_t oldSlot = staged->identitySlots[i][key];
                            if (!oldSlot) continue;
                            const uint16_t newSlot = ++compacted->identityCount;
                            compacted->identitySlots[ni][key] = newSlot;
                            compacted->identities[newSlot - 1] = staged->identities[oldSlot - 1];
                        }
                    }
                    if (trace)
                        std::fprintf(stderr, "system-data persistence pruned %u dead owner slot(s) "
                                     "and %u identity slot(s) (%u remaining)\n",
                                     prunedOwners, prunedIdentities, compacted->ownerCount);
                    staged = std::move(compacted);
                }
            }
        }

        // Transactional commit into BootMemory (ephemeral IPC fields stay untouched).
        clearPersistentState(pool);
        InterlockedExchange(&pool.timezoneLinks, LONG(header.timezoneLinks));
        pool.ownerCount = staged->ownerCount;
        std::memcpy(pool.ownerHeads, staged->ownerHeads, sizeof pool.ownerHeads);
        std::memcpy(pool.ownerNext, staged->ownerNext, sizeof pool.ownerNext);
        std::memcpy(pool.owners, staged->owners, sizeof pool.owners);
        std::memcpy(pool.identities, staged->identities, sizeof pool.identities);
        std::memcpy(pool.identitySlots, staged->identitySlots, sizeof pool.identitySlots);
        pool.identityCount = staged->identityCount;
        pool.freeIdentity = 0;
        if (prunedOwners > 0) {
            // Mark dirty so the compacted table replaces the bloated file on flush/shutdown.
            InterlockedIncrement64(&pool.persistMutationSeq);
            InterlockedExchange(&pool.persistedDirty, 1);
        } else {
            recordBaseline(pool, makeFingerprint(dirId, uint32_t(payloadSize), hashes,
                                                 header.timezoneLinks, header.ownerCount, header.identityCount),
                           true);
            InterlockedExchange64(&pool.persistedBaselineGen,
                                  InterlockedCompareExchange64(&pool.persistGeneration, 0, 0));
        }
        return Status::ok;
    }
};
}

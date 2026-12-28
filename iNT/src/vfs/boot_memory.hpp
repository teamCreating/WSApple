#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace iuwp {
// Private to one boot tree. Names are guest bytes, never host object names.
struct BootMemory {
    // Only the three fixed tzinit targets are representable. No guest
    // pointers or host links cross process boundaries.
    LONG timezoneLinks;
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
        enum : uint32_t { read = 2, addFile = 4, search = 8, addDirectory = 32, deleteChild = 64 };
        GroupAcl child(bool directory) const {
            return children ? GroupAcl{gid, children, directory ? children : 0, true} : GroupAcl{};
        }
    };
    // Boot-local data volume overrides. Keep the full Windows file ID
    // and creation time so renames retain ownership and reused names do not.
    struct FileOwner {
        FILE_ID_INFO id;
        int64_t created;
        uint32_t uid, gid;
        uint16_t privateMode = 0;
        bool modeSet = false; // chmod(0000) differs from an untracked mode.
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
    static constexpr uint32_t ownerLimit = 8192, bucketCount = 4096;
    static_assert(ownerLimit <= UINT16_MAX);
    uint32_t ownerCount;
    uint16_t ownerHeads[bucketCount], ownerNext[ownerLimit];
    FileOwner owners[ownerLimit];
    // Owner slots are append-only. Keep opaque MCM data out of stat's
    // FileOwner copies and never interpret it as credentials or an ACL.
    struct ContainerIdentity {
        bool present;
        uint16_t length;
        uint8_t bytes[512];
    } identities[ownerLimit];
    // Five independent keys share one bounded pool. A zero slot denotes
    // absence, including for a directory with other attributes. FileLock
    // protects both owner indexing and the one-based free list.
    static constexpr unsigned identityKeys = 5;
    uint16_t identitySlots[ownerLimit][identityKeys], identityNext[ownerLimit];
    uint16_t identityCount, freeIdentity;
    ContainerIdentity* identityFor(const FileOwner& owner, unsigned key, bool create = false) {
        auto& slot = identitySlots[&owner - owners][key];
        if (!slot && create) {
            if (freeIdentity) {
                slot = freeIdentity;
                freeIdentity = identityNext[slot - 1];
            } else if (identityCount < ownerLimit) {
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

    struct Lock {
        BootMemory* owner = nullptr;
        explicit Lock(BootMemory& pool, DWORD waitMs = 0) {
            if (!InterlockedCompareExchange(&pool.busy, 1, 0)) { owner = &pool; return; }
            // Metadata publication may span an NT create or transaction.
            // Use elapsed time for that path, independent of timer resolution.
            const auto start = waitMs ? GetTickCount64() : 0;
            for (unsigned i = 1; waitMs ? GetTickCount64() - start < waitMs : i < 100; ++i) {
                if (waitMs && i <= 4) SwitchToThread();
                else Sleep(1);
                if (!InterlockedCompareExchange(&pool.busy, 1, 0)) { owner = &pool; break; }
            }
        }
        Lock(const Lock&) = delete;
        Lock& operator=(const Lock&) = delete;
        ~Lock() { if (owner) InterlockedExchange(&owner->busy, 0); }
    };
    struct FileLock : Lock {
        // Never steal the lock from a delayed or terminated worker.
        explicit FileLock(BootMemory& pool) : Lock(pool, 4000) {}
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
}

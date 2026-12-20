#pragma once
#include <cstdint>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace iuwp {
// Private to one boot tree. Names are guest bytes, never host object names.
struct BootMemory {
    static constexpr size_t capacity = 16u << 20;
    struct Object {
        char name[32];
        uint32_t uid, gid, mode, offset;
        LONG length;
    };
    // Boot-local data volume overrides. Keep the full Windows file ID
    // and creation time so renames retain ownership and reused names do not.
    struct FileOwner {
        FILE_ID_INFO id;
        int64_t created;
        uint32_t uid, gid;
        uint16_t privateMode = 0;
        // The two backup metadata keys live only in this boot tree.
        struct Attribute {
            bool present = false;
            uint8_t length = 0;
            uint8_t bytes[64]{};
        } backup[2]{};
    };
    uint32_t ownerCount;
    FileOwner owners[1024];
    FileOwner* findOwner(const FileOwner& key) { // Caller holds Lock.
        for (uint32_t i = 0; i < ownerCount; ++i) {
            auto& item = owners[i];
            if (item.created == key.created && item.id.VolumeSerialNumber == key.id.VolumeSerialNumber &&
                !std::memcmp(&item.id.FileId, &key.id.FileId, sizeof key.id.FileId)) return &item;
        }
        return nullptr;
    }

    LONG busy;
    uint32_t used, count;
    Object objects[128];
    alignas(64) uint8_t data[capacity];

    struct Lock {
        BootMemory* owner = nullptr;
        explicit Lock(BootMemory& pool) {
            for (int i = 0; i < 100; ++i) {
                if (!InterlockedCompareExchange(&pool.busy, 1, 0)) { owner = &pool; break; }
                Sleep(1);
            }
        }
        ~Lock() { if (owner) InterlockedExchange(&owner->busy, 0); }
    };
};
}

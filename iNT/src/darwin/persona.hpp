// The shared boot table is value-initialized and locked by its owner.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace iuwp::persona {
// Darwin kpersona_info v2 extends the original record with the POSIX uid.
struct Info {
    uint32_t version, id, type, gid, groupCount;
    std::array<uint32_t, 16> groups;
    uint32_t gmuid;
    std::array<char, 256> name;
    uint32_t uid;
};
static_assert(sizeof(Info) == 348 && offsetof(Info, name) == 88 && offsetof(Info, uid) == 344);

struct Table {
    static constexpr uint32_t capacity = 64;
    std::array<Info, capacity> records;
    uint32_t count;

    const Info* find(uint32_t id) const {
        if (count > capacity) return nullptr;
        for (uint32_t i = 0; i < count; ++i)
            if (records[i].id == id) return &records[i];
        return nullptr;
    }

    uint32_t insert(Info& request) {
        constexpr uint32_t invalid = 22, exists = 17, full = 28; // Darwin EINVAL, EEXIST, ENOSPC
        if (request.version != 2 || request.type < 1 || request.type > 8) return invalid;
        const char* name = request.name.data();
        auto end = static_cast<const char*>(std::memchr(name, 0, request.name.size()));
        if (!end || end == name) return invalid;
        if (count >= capacity) return full;
        auto length = size_t(end - name);
        for (uint32_t i = 0; i < count; ++i)
            if (!std::memcmp(records[i].name.data(), name, length + 1)) return exists;

        auto id = request.id;
        if (!id || id == UINT32_MAX) {
            // XNU assigns IDs in steps of ten. Explicit IDs may occupy a slot.
            for (id = 501; find(id); id += 10) {}
        } else if (find(id)) {
            return exists;
        }

        // Copy only the identity fields. Ignore unused credentials and padding.
        Info info{};
        info.version = request.version;
        info.id = id;
        info.type = request.type;
        std::memcpy(info.name.data(), name, length);
        info.uid = request.uid;
        records[count++] = info;
        request = info;
        return 0;
    }
};
static_assert(std::is_trivial_v<Table> && std::is_standard_layout_v<Table>);
} // namespace iuwp::persona

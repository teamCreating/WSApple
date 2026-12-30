#pragma once
#include <cstdint>
#include <cstring>
#include <memory>

namespace iuwp {
// Packed NECP TLVs have a one-byte type and an unaligned 32-bit length.
// Keep condition and result payloads opaque in the offline guest.
inline bool validPolicyEnvelope(const uint8_t* data, uint32_t size) {
    bool order = false, condition = false, result = false, fallback = false;
    while (size) {
        if (size < 5) return false;
        auto type = *data;
        uint32_t length;
        std::memcpy(&length, data + 1, 4);
        data += 5;
        size -= 5;
        if (!length || length > size) return false;
        switch (type) {
        case 2:
            if (order || length != 4) return false;
            order = true;
            break;
        case 3:
            if (length < 2 || fallback || (condition && !*data)) return false;
            fallback = !*data;
            condition = true;
            break;
        case 4:
            if (result || !*data) return false;
            result = true;
            break;
        case 10: break; // route rule
        default: return false;
        }
        data += length;
        size -= length;
    }
    return order && condition && result;
}

struct PolicyTable {
    static constexpr uint32_t capacity = 64, bytes = 7552;
    struct Entry { uint32_t id, length; };
    uint32_t count = 0, used = 0;
    Entry entries[capacity]{};
    uint8_t payload[bytes]{};
};

// Only this state is shared, never a guest pointer, socket or Windows fd.
struct PolicyState {
    uint32_t busy = 0, priority = 9; // NECP_SESSION_PRIORITY_DEFAULT
    uint32_t ownerPid = 0, ownerVersion = 0;
    uint32_t nextId = 1, appliedPriority = 9;
    PolicyTable pending, applied;
};
static_assert(sizeof(PolicyState) <= 16384);
struct PolicySession {
    std::shared_ptr<PolicyState> state;
    uint64_t transport = 0; // origin task's mapping only
};
}

#pragma once
#include <cstdint>
#include <memory>

namespace iuwp {
// Only this state is shared, never a guest pointer, socket or Windows fd.
struct PolicyState {
    uint32_t busy = 0, priority = 9; // NECP_SESSION_PRIORITY_DEFAULT
    uint32_t ownerPid = 0, ownerVersion = 0;
};
struct PolicySession {
    std::shared_ptr<PolicyState> state;
    uint64_t transport = 0; // origin task's mapping only
};
}

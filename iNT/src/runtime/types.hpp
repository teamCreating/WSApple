#pragma once
#include <cstdint>
#include <optional>
#include <span>

namespace iuwp {
using Bytes = std::span<const uint8_t>;
enum class NetworkMode { off, loopback, client };

// Darwin arm_thread_state64_t, expressed in 32-bit MIG words on the wire.
struct ArmThreadState64 {
    uint64_t x[29], fp, lr, sp, pc;
    uint32_t cpsr, flags;
};
static_assert(sizeof(ArmThreadState64) == 68 * sizeof(uint32_t));

struct Result {
    uint64_t value;
    bool error = false;
    std::optional<uint32_t> second{};
};
}

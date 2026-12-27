#pragma once
#include "mounts.hpp"
#include <vector>

namespace iuwp {
struct Image;

// One implementation is linked into each host (Unicorn, native ARM64 or the WSM probe).
// A system worker may offer its exclusive input buffer for release once
// the backend has finished mapping and hashing the executable and dyld.
int run(const Image&, Bytes, std::span<const std::string>, const Mounts&,
        std::vector<uint8_t>* disposable = nullptr);
}

#pragma once
#include "mounts.hpp"
#include <vector>

namespace iuwp {
struct Image;

// Dispatch once per loaded image. Never replay a guest after execution starts.
int runNative(const Image&, Bytes, std::span<const std::string>, const Mounts&);
// A system worker may offer its exclusive input buffer for release once
// the backend has finished mapping and hashing the executable and dyld.
int run(const Image&, Bytes, std::span<const std::string>, const Mounts&,
        std::vector<uint8_t>* disposable = nullptr);
}

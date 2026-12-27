#pragma once
#include "mounts.hpp"

namespace iuwp {
struct Image;

// Dispatch once per loaded image. Never replay a guest after execution starts.
int runNative(const Image&, Bytes, std::span<const std::string>, const Mounts&);
int run(const Image&, Bytes, std::span<const std::string>, const Mounts&);
}

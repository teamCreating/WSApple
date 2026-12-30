#pragma once
#include <cstdint>

namespace iuwp {
// Host-only boot IPC record. Never store a native path, pointer or handle.
struct DirectoryPort {
    uint64_t volume = 0;
    uint8_t fileId[16]{};
    int64_t created = 0;
    char path[1024]{};
};
}

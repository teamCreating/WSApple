// One private, bounded BGRA scanout between the system compositor and
// the boot supervisor. No host paths, pointers or guest mappings cross it.
#pragma once
#include "../runtime/display.hpp"
#include <stdexcept>
#include <windows.h>

namespace iuwp::system_process {
class BootPanel {
public:
    struct Stamp {
        uint32_t pid, version, token, surface, sequence;
    };

private:
    struct Header {
        LONG busy;
        Stamp stamp;
    };
    struct Lock {
        Header* owner = nullptr;
        explicit Lock(Header* h) {
            for (int i = 0; i < 30; ++i) {
                if (!InterlockedCompareExchange(&h->busy, 1, 0)) { owner = h; break; }
                Sleep(1);
            }
        }
        ~Lock() { if (owner) InterlockedExchange(&owner->busy, 0); }
    };
    HANDLE section = nullptr;
    Header* shared = nullptr;
    uint32_t width, height, bytes;
    uint32_t consumed = 0;

public:
    // The supervisor owns the section. A worker only retains its view.
    explicit BootPanel(Display display, HANDLE inherited = nullptr) {
        auto w = std::round(double(display.width) * display.scale);
        auto h = std::round(double(display.height) * display.scale);
        if (!display.available() || w < 1 || h < 1 || w > 16384 || h > 16384 || w * h > (16u << 20))
            throw std::runtime_error("invalid boot panel dimensions");
        width = uint32_t(w);
        height = uint32_t(h);
        bytes = width * height * 4;
        DWORD length = DWORD(sizeof(Header)) + bytes;
        if (!inherited) {
            section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, length, nullptr);
            if (!section) throw std::runtime_error("cannot create boot panel");
        }
        shared = static_cast<Header*>(MapViewOfFile(inherited ? inherited : section, FILE_MAP_WRITE, 0, 0, length));
        if (!shared) {
            if (section) CloseHandle(section);
            throw std::runtime_error("cannot map boot panel");
        }
    }
    BootPanel(const BootPanel&) = delete;
    BootPanel& operator=(const BootPanel&) = delete;
    ~BootPanel() {
        UnmapViewOfFile(shared);
        if (section) CloseHandle(section);
    }
    HANDLE handle() const { return section; }

    bool publish(const Frame& frame, Stamp& next) {
        if (section || next.pid <= 1 || next.version <= 1 || !next.token || !next.surface ||
            frame.width != width || frame.height != height || frame.layers != 1 ||
            frame.bgra.size() != bytes) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == UINT32_MAX) return false;
        next.sequence = shared->stamp.sequence + 1;
        std::memcpy(shared + 1, frame.bgra.data(), bytes);
        shared->stamp = next;
        return true;
    }

    bool take(Frame& frame, Stamp& stamp) {
        if (!section) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == consumed) return false;
        frame = {};
        frame.width = width;
        frame.height = height;
        frame.bgra.resize(bytes);
        std::memcpy(frame.bgra.data(), shared + 1, bytes);
        stamp = shared->stamp;
        consumed = stamp.sequence;
        return true;
    }
};
} // namespace iuwp::system_process

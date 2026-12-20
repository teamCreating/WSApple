// Private BGRA scanout and optional window contact queue. No host addresses,
// text, callbacks or guest mappings cross the section.
#pragma once
#include "../runtime/display.hpp"
#include <stdexcept>
#include <windows.h>

namespace iuwp::system_process {
class BootPanel {
public:
    using Stamp = BootFrameStamp;

private:
    static constexpr uint32_t capacity = 64;
    struct Contacts {
        uint32_t generation, head, count, active;
        uint64_t time;
        IuwpPointer points[capacity];

        bool push(IuwpPointer p) {
            if (p.phase < IUWP_POINTER_DOWN || p.phase > IUWP_POINTER_CANCEL ||
                (p.id != 1 && (p.id >> 16) != 1) || p.time_ns <= time ||
                !(p.x >= 0 && p.x <= 1 && p.y >= 0 && p.y <= 1)) return false;
            if (p.phase == IUWP_POINTER_DOWN ? active != 0 : active != p.id) return false;
            active = p.phase == IUWP_POINTER_UP || p.phase == IUWP_POINTER_CANCEL ? 0 : p.id;
            time = p.time_ns;
            points[(head + count++) % capacity] = p;
            return true;
        }
    };
    struct Header {
        LONG busy;
        Stamp stamp;
        LONG window;
        uint32_t serial;
        Contacts contacts;
    };
    struct Lock {
        Header* owner = nullptr;
        explicit Lock(Header* h, int attempts = 30) {
            while (attempts-- > 0) {
                if (!InterlockedCompareExchange(&h->busy, 1, 0)) { owner = h; break; }
                if (attempts) Sleep(1);
            }
        }
        ~Lock() { if (owner) InterlockedExchange(&owner->busy, 0); }
    };
    HANDLE section = nullptr;
    Header* shared = nullptr;
    uint32_t width, height, bytes;
    Stamp consumed{};
    // Local to the verified worker view, including a subscription made
    // before its first frame. No other inherited view may drain this queue.
    uint32_t subscriber = 0, version = 0, generation = 0;

    bool owns(uint32_t pid, uint32_t audit) const {
        return shared->stamp.pid == pid && shared->stamp.version == audit;
    }
    void arm() {
        if (shared->serial != UINT32_MAX)
            generation = shared->contacts.generation = ++shared->serial;
    }

public:
    // The supervisor owns the section. A worker only retains its view.
    explicit BootPanel(Display display, HANDLE inherited = nullptr, bool window = false) {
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
        if (section) shared->window = window;
    }
    BootPanel(const BootPanel&) = delete;
    BootPanel& operator=(const BootPanel&) = delete;
    ~BootPanel() {
        if (section) closePointers();
        else if (generation) setPointerSubscription(subscriber, version, false);
        UnmapViewOfFile(shared);
        if (section) CloseHandle(section);
    }
    HANDLE handle() const { return section; }
    bool windowEnabled() const { return InterlockedCompareExchange(&shared->window, 0, 0) == 1; }

    // Closing the supervisor window revokes delivery even if a worker
    // outlives it or the shared lock is temporarily unavailable.
    void closePointers() {
        if (!section || !InterlockedExchange(&shared->window, 0)) return;
        Lock lock(shared);
        if (lock.owner) shared->contacts = {};
    }

    bool setPointerSubscription(uint32_t pid, uint32_t audit, bool enabled) {
        if (section || pid <= 1 || audit <= 1 ||
            (subscriber && (subscriber != pid || version != audit))) return false;
        Lock lock(shared);
        if (!lock.owner || !windowEnabled()) return false;
        auto& contacts = shared->contacts;
        if (!enabled) {
            if (!subscriber) return false;
            if (generation && contacts.generation == generation) contacts = {};
            subscriber = version = generation = 0;
            return true;
        }
        if (!owns(pid, audit) && audit <= shared->stamp.version) return false;
        if (shared->serial == UINT32_MAX && !generation) return false;
        if (owns(pid, audit) && shared->stamp.surface) {
            if (contacts.generation != generation) return false;
            if (generation) return true;
            arm();
        }
        subscriber = pid;
        version = audit;
        return true;
    }

    uint32_t pointerGeneration(const Stamp& shown) const {
        if (!section || !windowEnabled() || !shown.sequence || shown.sequence > consumed.sequence ||
            !shown.epoch || shown.epoch != consumed.epoch ||
            shown.pid != consumed.pid || shown.version != consumed.version) return 0;
        Lock lock(shared);
        return lock.owner && owns(shown.pid, shown.version) && shared->stamp.epoch == shown.epoch
            ? shared->contacts.generation : 0;
    }

    // Only pull from the desktop when space exists. Its own bounded queue
    // reserves room for UP/CANCEL. Do not consume those on contention.
    uint32_t pumpPointers(uint32_t shownGeneration, const PollPointer& poll) {
        if (!section || !shownGeneration || !poll) return 0;
        Lock lock(shared, 1);
        if (!lock.owner || !windowEnabled() || !owns(consumed.pid, consumed.version)) return 0;
        auto& q = shared->contacts;
        if (q.generation != shownGeneration || shared->stamp.epoch != consumed.epoch) return 0;
        uint32_t copied = 0;
        for (unsigned i = 0; i < 16 && q.count < capacity; ++i) {
            auto p = poll();
            if (!p) break;
            if (q.push(*p)) ++copied;
        }
        return copied;
    }

    std::optional<IuwpPointer> popPointer(uint32_t pid, uint32_t audit) {
        if (!generation || subscriber != pid || version != audit) return {};
        Lock lock(shared, 1);
        if (!lock.owner || !windowEnabled()) return {};
        auto& q = shared->contacts;
        if (q.generation != generation || !owns(pid, audit) || !q.count) return {};
        auto point = q.points[q.head];
        q.points[q.head] = {};
        q.head = (q.head + 1) % capacity;
        --q.count;
        return point;
    }

    // A display can be cleared without posting pixels only while the
    // shared panel has never received a frame from any compositor.
    bool initiallyBlank() const {
        if (section) return false;
        Lock lock(shared);
        return lock.owner && !shared->stamp.sequence;
    }

    // Remove the primary plane over its previously committed black backdrop.
    // Surface zero identifies a withdrawal, never a guest-provided image.
    bool clear(uint32_t pid, uint32_t audit, uint32_t previous, uint32_t token) {
        if (section || !previous || !token || token == previous) return false;
        Lock lock(shared);
        if (!lock.owner || !owns(pid, audit) || shared->stamp.token != previous ||
            shared->stamp.sequence == UINT32_MAX) return false;
        shared->contacts = {};
        generation = 0;
        std::fill_n(reinterpret_cast<uint32_t*>(shared + 1), bytes / 4, 0xff000000u);
        shared->stamp = {pid, audit, token, 0, shared->stamp.sequence + 1};
        return true;
    }

    bool publish(const Frame& frame, Stamp& next) {
        if (section || next.pid <= 1 || next.version <= 1 || !next.token || !next.surface ||
            frame.width != width || frame.height != height || frame.layers != 1 ||
            frame.bgra.size() != bytes) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == UINT32_MAX) return false;
        const bool takeover = !owns(next.pid, next.version);
        const bool start = takeover || !shared->stamp.surface;
        if (windowEnabled() && start) {
            // Boot audit versions increase across both spawn and exec. Never
            // let a retired worker reclaim a newer window's input route.
            if (takeover && next.version <= shared->stamp.version) return false;
            shared->contacts = {};
            if (next.pid == subscriber && next.version == version) arm();
        }
        next.sequence = shared->stamp.sequence + 1;
        next.epoch = start ? next.sequence : shared->stamp.epoch;
        std::memcpy(shared + 1, frame.bgra.data(), bytes);
        shared->stamp = next;
        return true;
    }

    bool take(Frame& frame, Stamp& stamp) {
        if (!section) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == consumed.sequence ||
            (!shared->stamp.surface && !windowEnabled())) return false;
        frame = {};
        frame.width = width;
        frame.height = height;
        frame.bgra.resize(bytes);
        std::memcpy(frame.bgra.data(), shared + 1, bytes);
        stamp = shared->stamp;
        frame.boot = stamp;
        consumed = stamp;
        return true;
    }
};
} // namespace iuwp::system_process

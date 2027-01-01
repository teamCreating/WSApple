// Private BGRA scanout and optional contact queue. No host addresses,
// text, callbacks or guest mappings cross the section.
#pragma once
#include "../runtime/display.hpp"
#include <memory>
#include <stdexcept>
#include <utility>
#include <windows.h>

namespace iuwp::system_process {
class BootPanel {
public:
    using Stamp = BootFrameStamp;
    enum class Input : LONG { none, window, test };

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
    struct Button {
        uint32_t generation;
        uint64_t since, down, up;
    };
    struct Header {
        LONG busy;
        Stamp stamp;
        LONG input;
        uint32_t serial;
        Contacts contacts;
        Button button;
        uint32_t offToken;
        uint64_t gpuTicket;
    };
    struct Lock {
        Header* owner = nullptr;
        explicit Lock(Header* h, int attempts = 30) {
            while (attempts-- > 0) {
                if (!InterlockedCompareExchange(&h->busy, 1, 0)) { owner = h; break; }
                if (attempts) Sleep(1);
            }
        }
        void release() {
            if (auto* h = std::exchange(owner, nullptr)) InterlockedExchange(&h->busy, 0);
        }
        ~Lock() { release(); }
    };
    HANDLE section = nullptr;
    std::unique_ptr<void, decltype(&CloseHandle)> wake{nullptr, CloseHandle};
    Header* shared = nullptr;
    uint32_t width, height, bytes;
    Stamp consumed{};
    // Local to the verified worker view, including a subscription made
    // before its first frame. No other inherited view may drain this queue.
    uint32_t subscriber = 0, version = 0, generation = 0;
    uint32_t buttonPid = 0, buttonAudit = 0, buttonGeneration = 0;

    Input inputMode() const { return Input(InterlockedCompareExchange(&shared->input, 0, 0)); }
    bool owns(uint32_t pid, uint32_t audit) const {
        return shared->stamp.pid == pid && shared->stamp.version == audit;
    }
    void arm() {
        if (shared->serial != UINT32_MAX)
            generation = shared->contacts.generation = ++shared->serial;
    }
    void resetButton() {
        shared->button = {};
        buttonGeneration = 0;
        if (buttonPid && owns(buttonPid, buttonAudit) && windowEnabled() &&
            (shared->stamp.surface || shared->offToken) && shared->serial != UINT32_MAX) {
            buttonGeneration = ++shared->serial;
            shared->button = {buttonGeneration, GetTickCount64(), 0, 0};
        }
    }

public:
    explicit BootPanel(Display display, HANDLE inherited = nullptr, bool window = false)
        : BootPanel(display, inherited, window ? Input::window : Input::none) {}

    // The supervisor owns the section. A worker only retains its view.
    BootPanel(Display display, HANDLE inherited, Input input) {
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
        if (section) {
            shared->input = LONG(input);
            if (input == Input::window) wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        }
    }
    BootPanel(const BootPanel&) = delete;
    BootPanel& operator=(const BootPanel&) = delete;
    ~BootPanel() {
        if (section) closePointers();
        else {
            if (generation) setPointerSubscription(subscriber, version, false);
            if (buttonGeneration) setButtonSubscription(buttonPid, buttonAudit, false);
        }
        UnmapViewOfFile(shared);
        if (section) CloseHandle(section);
    }
    HANDLE handle() const { return section; }
    // The auto-reset event is only a hint. The committed sequence and
    // contact generation remain authoritative even when wakes coalesce.
    HANDLE wakeEvent() const { return wake.get(); }
    void adoptWake(HANDLE event) { wake.reset(event); }
    void notifyReader() const { if (wake) SetEvent(wake.get()); }
    void waitForUpdate(DWORD timeout) const {
        if (!wake || WaitForSingleObject(wake.get(), timeout) == WAIT_FAILED) Sleep(timeout);
    }
    bool windowEnabled() const { return inputMode() == Input::window; }
    bool touchEnabled() const {
        auto mode = inputMode();
        return mode == Input::window || mode == Input::test;
    }

    // Closing the supervisor input route revokes delivery even if a worker
    // outlives it or the shared lock is temporarily unavailable.
    void closePointers() {
        if (!section || !InterlockedExchange(&shared->input, LONG(Input::none))) return;
        Lock lock(shared);
        if (lock.owner) {
            shared->contacts = {};
            shared->button = {};
        }
    }

    bool setButtonSubscription(uint32_t pid, uint32_t audit, bool enabled) {
        if (section || pid <= 1 || audit <= 1 ||
            (buttonPid && (buttonPid != pid || buttonAudit != audit))) return false;
        Lock lock(shared);
        if (!lock.owner || !windowEnabled()) return false;
        if (!enabled) {
            if (!buttonPid) return false;
            if (buttonGeneration && shared->button.generation == buttonGeneration) shared->button = {};
            buttonPid = buttonAudit = buttonGeneration = 0;
            return true;
        }
        if (!owns(pid, audit) && audit <= shared->stamp.version) return false;
        if (owns(pid, audit) && shared->button.generation != buttonGeneration) return false;
        if (buttonPid) return true;
        if (shared->serial == UINT32_MAX) return false;
        buttonPid = pid;
        buttonAudit = audit;
        if (owns(pid, audit)) resetButton();
        return true;
    }

    // The compositor can explicitly clear and switch off an unused panel.
    // Record ownership without publishing pixels or advancing the sequence.
    void panelPower(uint32_t pid, uint32_t audit, uint32_t offToken) {
        if (section || pid <= 1 || audit <= 1) return;
        Lock lock(shared);
        if (!lock.owner || !windowEnabled() || shared->stamp.surface) return;
        if (!shared->stamp.sequence && offToken) {
            if (!owns(pid, audit) && audit <= shared->stamp.version) return;
            shared->stamp = {pid, audit, offToken, 0, 0};
        } else if (!owns(pid, audit) || (offToken && shared->stamp.token != offToken)) return;
        shared->offToken = offToken;
        resetButton();
    }

    uint32_t buttonRoute(const Stamp& painted, uint64_t eventTime) const {
        if (!section) return 0;
        Lock lock(shared);
        if (!lock.owner || !windowEnabled() || eventTime < shared->button.since) return 0;
        if (!painted.sequence) {
            if (shared->stamp.sequence || painted.pid || painted.version || painted.token ||
                painted.surface || painted.epoch || !shared->offToken ||
                shared->stamp.token != shared->offToken) return 0;
            return shared->button.generation;
        }
        if (!owns(painted.pid, painted.version) || shared->stamp.epoch != painted.epoch) return 0;
        if (!painted.epoch && (painted.sequence != shared->stamp.sequence ||
            !shared->offToken || painted.token != shared->offToken)) return 0;
        return shared->button.generation;
    }

    bool pressButton(uint32_t route, uint64_t down, uint64_t up) {
        if (!section || !route || !down || up <= down || up - down > 1000000000) return false;
        Lock lock(shared);
        if (!lock.owner || !windowEnabled()) return false;
        auto& button = shared->button;
        if (route != button.generation || button.down || down <= button.up) return false;
        button.down = down;
        button.up = up;
        return true;
    }

    std::optional<std::pair<uint64_t, uint64_t>> popButton(uint32_t pid, uint32_t audit) {
        if (!buttonGeneration || pid != buttonPid || audit != buttonAudit) return {};
        Lock lock(shared, 1);
        if (!lock.owner || !windowEnabled() || !owns(pid, audit)) return {};
        auto& button = shared->button;
        if (button.generation != buttonGeneration || !button.down) return {};
        return std::pair{std::exchange(button.down, 0), button.up};
    }

    bool setPointerSubscription(uint32_t pid, uint32_t audit, bool enabled) {
        if (section || pid <= 1 || audit <= 1 ||
            (subscriber && (subscriber != pid || version != audit))) return false;
        Lock lock(shared);
        if (!lock.owner || !touchEnabled()) return false;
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

    // An unreadable panel can still own an in-flight contact. Zero means
    // that the displayed route has actually gone away.
    std::optional<uint32_t> pointerSubscription(const Stamp& shown) const {
        if (!section || !touchEnabled() || !shown.sequence || shown.sequence > consumed.sequence ||
            !shown.epoch || shown.epoch != consumed.epoch ||
            shown.pid != consumed.pid || shown.version != consumed.version) return 0;
        Lock lock(shared);
        if (!lock.owner) return {};
        return owns(shown.pid, shown.version) && shared->stamp.epoch == shown.epoch
            ? shared->contacts.generation : 0;
    }

    uint32_t pointerGeneration(const Stamp& shown) const {
        return pointerSubscription(shown).value_or(0);
    }

    // Only pull from the source when space exists. The desktop's bounded queue
    // reserves room for UP/CANCEL. Do not consume those on contention.
    uint32_t pumpPointers(uint32_t shownGeneration, const PollPointer& poll, uint32_t firstSequence = 0) {
        if (!section || !shownGeneration || !poll) return 0;
        Lock lock(shared, 1);
        if (!lock.owner || !owns(consumed.pid, consumed.version)) return 0;
        auto& q = shared->contacts;
        if (q.generation != shownGeneration || shared->stamp.epoch != consumed.epoch) return 0;
        // A diagnostic DOWN belongs to the exact snapshot read by the supervisor.
        // Later samples may follow redraws, but never start another gesture.
        const auto mode = inputMode();
        if (mode == Input::test) {
            if (firstSequence) {
                if (q.count || q.active || consumed.sequence != firstSequence ||
                    shared->stamp.sequence != firstSequence) return 0;
            } else if (!q.active) return 0;
        } else if (mode != Input::window || firstSequence) return 0;
        uint32_t copied = 0;
        for (unsigned i = 0; i < 16 && q.count < capacity; ++i) {
            auto p = poll();
            if (!p) break;
            if (q.push(*p)) ++copied;
            if (mode == Input::test && !q.active) break;
        }
        return copied;
    }

    std::optional<IuwpPointer> popPointer(uint32_t pid, uint32_t audit) {
        if (!generation || subscriber != pid || version != audit) return {};
        Lock lock(shared, 1);
        if (!lock.owner || !touchEnabled()) return {};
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
        shared->gpuTicket = 0;
        shared->stamp = {pid, audit, token, 0, shared->stamp.sequence + 1};
        shared->offToken = 0;
        resetButton();
        lock.release();
        notifyReader();
        return true;
    }

    bool publish(const Frame& frame, Stamp& next) {
        if (section || next.pid <= 1 || next.version <= 1 || !next.token || !next.surface ||
            frame.width != width || frame.height != height || frame.layers != 1) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == UINT32_MAX) return false;
        const bool takeover = !owns(next.pid, next.version);
        const bool start = takeover || !shared->stamp.surface;
        if (touchEnabled() && start) {
            // Boot audit versions increase across both spawn and exec. Never
            // let a retired worker reclaim a newer compositor's input route.
            if (takeover && next.version <= shared->stamp.version) return false;
            shared->contacts = {};
            if (next.pid == subscriber && next.version == version) arm();
        }
        next.sequence = shared->stamp.sequence + 1;
        next.epoch = start ? next.sequence : shared->stamp.epoch;
        if (!frame.gpuTicket) {
            if (frame.bgra.size() == bytes) std::memcpy(shared + 1, frame.bgra.data(), bytes);
            else if (!frame.copyScanout || !frame.copyScanout(reinterpret_cast<uint8_t*>(shared + 1), size_t(width) * 4))
                return false;
        }
        shared->gpuTicket = frame.gpuTicket;
        shared->stamp = next;
        if (start) {
            shared->offToken = 0;
            resetButton();
        }
        lock.release();
        notifyReader();
        return true;
    }

    bool take(Frame& frame, Stamp& stamp) {
        if (!section) return false;
        Lock lock(shared);
        if (!lock.owner || shared->stamp.sequence == consumed.sequence ||
            (!shared->stamp.surface && !touchEnabled())) return false;
        frame = {};
        frame.width = width;
        frame.height = height;
        frame.gpuTicket = shared->gpuTicket;
        if (!frame.gpuTicket) {
            frame.bgra.resize(bytes);
            std::memcpy(frame.bgra.data(), shared + 1, bytes);
        }
        stamp = shared->stamp;
        frame.boot = stamp;
        consumed = stamp;
        return true;
    }
};
} // namespace iuwp::system_process

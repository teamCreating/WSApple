#pragma once
#include "guest_commands.hpp"
#include "../runtime/display.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace iuwp {
struct PointerPosition { float x, y; };

// The window thread owns the visuals. The input consumer may trail it by
// several moves or even a whole press with the same pointer ID.
class ComposedPan {
    std::atomic<uint64_t> shown{0};
public:
    void reset() { shown = 0; }
    void painted(uint64_t press, const Frame& frame, int shift, bool composed) {
        shown = composed && shift && frame.retainedFrame && !frame.recoveredRows &&
                frame.edgeBand(shift).rows == std::abs(shift)
            ? (press << 32) | frame.retainedFrame : 0;
    }
    uint32_t frameFor(uint64_t press) const {
        auto value = shown.load();
        return uint32_t(value >> 32) == uint32_t(press) ? uint32_t(value) : 0;
    }
};

// Invert the centered, aspect-preserving fit in the window's client area.
// As in ioswine's touch_input.c, ignore presses in the bars, but an active
// contact can move and lift outside the frame without losing its release.
inline std::optional<PointerPosition> mapPointer(double width, double height,
        uint32_t pixelsWide, uint32_t pixelsHigh, double x, double y, bool captured) {
    if (!(width > 0 && height > 0 && pixelsWide && pixelsHigh) ||
        !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(x) || !std::isfinite(y))
        return {};
    // Keep the limiting dimension exact so a press at coordinate zero
    // cannot land in a rounding-sized bar after a fractional resize.
    double w = (std::min)(width, height * pixelsWide / pixelsHigh);
    double h = (std::min)(height, width * pixelsHigh / pixelsWide);
    if (!(w > 0 && h > 0)) return {};
    x = (x - (width - w) / 2) / w;
    y = (y - (height - h) / 2) / h;
    if (!captured && (x < 0 || x >= 1 || y < 0 || y >= 1)) return {};
    return PointerPosition{float(std::clamp(x, 0., 1.)), float(std::clamp(y, 0., 1.))};
}

// Sequence numbers count coalesced wheel events, not Windows messages.
struct WheelBatch { uint64_t sequence; float delta; };

class PointerQueue {
    friend class BootPointerGate;
    static constexpr size_t capacity = 64;
    static constexpr size_t maxContacts = 10;
    std::mutex mutex;
    std::array<PendingInput, capacity> events{};
    size_t head = 0, count = 0;
    std::function<void()> onReady;
    std::array<std::optional<IuwpPointer>, maxContacts> contacts{};
    std::optional<PointerPosition> lastWheel;
    uint64_t lastPointerTime = 0, wheelSequence = 0;

    size_t activeCount() const {
        size_t n = 0;
        for (const auto& c : contacts) if (c) ++n;
        return n;
    }

    std::optional<IuwpPointer>* findContact(uint32_t id) {
        for (auto& c : contacts) if (c && c->id == id) return &c;
        return nullptr;
    }

    std::optional<IuwpPointer>* freeSlot() {
        for (auto& c : contacts) if (!c) return &c;
        return nullptr;
    }

    void clearContacts() {
        for (auto& c : contacts) c.reset();
    }

    static uint64_t timestamp() {
        using namespace std::chrono;
        return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    }

    PendingInput& append() {
        // The consumer takes the same mutex before reading this slot.
        if (!count && onReady) onReady();
        return events[(head + count++) % capacity];
    }

    PendingInput pop() {
        // Clear consumed text before reusing a slot for a shorter event.
        auto event = std::exchange(events[head], PendingInput{});
        head = (head + 1) % capacity;
        --count;
        if (event.key == IUWP_KEY_WHEEL) lastWheel = PointerPosition{event.pointer.x, event.pointer.y};
        else lastWheel.reset();
        return event;
    }

public:
    void wakeOnInput(std::function<void()> wake) {
        std::lock_guard lock(mutex);
        onReady = std::move(wake);
        if (count && onReady) onReady();
    }

    bool wheelWaiting() {
        std::lock_guard lock(mutex);
        if (!count || !lastWheel) return false;
        const auto& next = events[head];
        return next.key == IUWP_KEY_WHEEL && next.wheel != 0 &&
               next.pointer.x == lastWheel->x && next.pointer.y == lastWheel->y;
    }

    bool empty() {
        std::lock_guard lock(mutex);
        return count == 0;
    }

    std::optional<uint32_t> contact() {
        std::lock_guard lock(mutex);
        for (const auto& c : contacts) if (c) return c->id;
        return {};
    }

    bool hasContact(uint32_t id) {
        std::lock_guard lock(mutex);
        return findContact(id) != nullptr;
    }

    std::vector<uint32_t> activeContacts() {
        std::lock_guard lock(mutex);
        std::vector<uint32_t> ids;
        for (const auto& c : contacts) if (c) ids.push_back(c->id);
        return ids;
    }

private:
    bool pushAt(uint32_t phase, uint32_t id, PointerPosition position, uint64_t time) {
        // Reserve a slot for UP or CANCEL per active contact from the moment
        // DOWN is accepted. Under backpressure skip whole new gestures, never
        // orphan a contact.
        std::optional<IuwpPointer>* slot = nullptr;
        const size_t held = activeCount();
        if (phase == IUWP_POINTER_DOWN) {
            slot = freeSlot();
            if (findContact(id) || !slot || count + held + 2 > events.size()) return false;
        } else {
            slot = findContact(id);
            if (!slot) return false;
            if (phase == IUWP_POINTER_CANCEL) position = {(*slot)->x, (*slot)->y};
            else if (phase != IUWP_POINTER_MOVE && phase != IUWP_POINTER_UP) return false;
        }
        lastPointerTime = std::max(time, lastPointerTime + 1);
        IuwpPointer event{phase, id, position.x, position.y, lastPointerTime};
        if (phase == IUWP_POINTER_UP || phase == IUWP_POINTER_CANCEL) slot->reset();
        else *slot = event;
        if (phase == IUWP_POINTER_MOVE) {
            // ioswine touch.c keeps the first pair for the pan threshold
            // and the last pair for velocity. Never compact across a key.
            auto prior = [&](size_t back) -> IuwpPointer& {
                return events[(head + count - back) % capacity].pointer;
            };
            size_t moves = 0;
            while (moves < count && moves < IUWP_MOVE_HISTORY && prior(moves + 1).phase == phase &&
                   prior(moves + 1).id == id) ++moves;
            if (moves == IUWP_MOVE_HISTORY) {
                prior(2) = prior(1);
                prior(1) = event;
                return true;
            }
            if (count + held + 1 > capacity) {
                if (moves) prior(1) = event;
                return true;
            }
        }
        append().pointer = event;
        return true;
    }

public:
    bool push(uint32_t phase, uint32_t id, PointerPosition position = {}) {
        std::lock_guard lock(mutex);
        return pushAt(phase, id, position, timestamp());
    }

    struct Sample { PointerPosition point; uint64_t ageNs; };

    // GetPointerInfoHistory returns the newest sample first. Publish a
    // whole batch before the guest can poll it, keeping the hardware timing
    // and the same pan/velocity compaction rules as individual mouse moves.
    bool pushHistory(uint32_t phase, uint32_t id, std::span<const Sample> history) {
        std::lock_guard lock(mutex);
        if (history.empty() || (phase != IUWP_POINTER_MOVE && history.size() != 1)) return false;
        auto now = timestamp();
        for (auto it = history.rbegin(); it != history.rend(); ++it) {
            if (!pushAt(phase, id, it->point, now - std::min(it->ageNs, now))) return false;
        }
        return true;
    }

    bool wheel(PointerPosition point, float delta, WheelBatch* batch = nullptr) {
        std::lock_guard lock(mutex);
        if (activeCount() || !std::isfinite(delta) || !delta) return false;
        auto* last = count ? &events[(head + count - 1) % capacity] : nullptr;
        // Trackpads may send many partial detents between two UIKit ticks.
        // Coalesce only consecutive events over the same target.
        if (last && last->key == IUWP_KEY_WHEEL && last->pointer.x == point.x && last->pointer.y == point.y) {
            last->wheel = std::clamp(last->wheel + delta, -1.f, 1.f);
            if (batch) *batch = {wheelSequence, last->wheel};
            return true;
        }
        if (count == capacity) return false;
        auto& entry = append();
        entry.key = IUWP_KEY_WHEEL;
        entry.pointer.x = point.x;
        entry.pointer.y = point.y;
        entry.wheel = std::clamp(delta, -1.f, 1.f);
        ++wheelSequence;
        if (batch) *batch = {wheelSequence, entry.wheel};
        return true;
    }

private:
    static constexpr uint64_t swipeMs = 350;
    static constexpr unsigned steps = IUWP_MOVE_HISTORY + 1;

public:
    // Application-mode replay still publishes the complete swipe at once.
    bool swipe(PointerPosition from, PointerPosition to) {
        std::lock_guard lock(mutex);
        if (activeCount() || count) return false;
        const auto duration = swipeMs * 1'000'000;
        auto now = timestamp();
        auto start = std::max(lastPointerTime + 1, now > duration ? now - duration : uint64_t{1});
        pushAt(IUWP_POINTER_DOWN, 1, from, start);
        // The whole shortcut enters an empty queue at once. Sample at the
        // retained resolution so move coalescing cannot skip its midpoint.
        static_assert(steps + 1 <= capacity);
        for (unsigned i = 1; i < steps; ++i) {
            auto f = float(i) / steps;
            pushAt(IUWP_POINTER_MOVE, 1, {from.x + (to.x - from.x) * f,
                   from.y + (to.y - from.y) * f}, start + i * duration / steps);
        }
        return pushAt(IUWP_POINTER_UP, 1, to, start + duration);
    }

    bool pushKey(uint32_t key, std::u16string_view text = {}, ClipboardAction clipboard = {}) {
        std::lock_guard lock(mutex);
        if (bool(clipboard.copy) != writesClipboard(key) || bool(clipboard.paste) != readsClipboard(key))
            return false;
        const auto held = activeCount();
        const auto available = count + held < capacity ? capacity - count - held : 0;
        if (key != IUWP_KEY_TEXT) {
            if (!available || !text.empty() || key < IUWP_KEY_DELETE || key == IUWP_KEY_WHEEL ||
                key > IUWP_KEY_FORWARD_DELETE) return false;
            auto& entry = append();
            entry.key = key;
            entry.clipboard = std::move(clipboard);
            return true;
        }
        if (text.empty()) return false;
        auto* last = count ? &events[(head + count - 1) % capacity] : nullptr;
        constexpr size_t limit = std::size(IuwpInput{}.text);
        // Plan the whole insertion before changing the queue. Chunk zero
        // extends adjacent text only. Never split a surrogate pair.
        std::array<size_t, capacity + 1> lengths{};
        size_t chunk = 0, room = last && last->key == key ? limit - last->length : 0;
        for (size_t i = 0; i < text.size();) {
            auto c = text[i++];
            size_t units = 1;
            if (c >= 0xd800 && c <= 0xdbff) {
                if (i == text.size() || text[i] < 0xdc00 || text[i] > 0xdfff) return false;
                ++i;
                units = 2;
            } else if (!c || (c >= 0xdc00 && c <= 0xdfff)) return false;
            if (units > room) {
                if (++chunk > available) return false;
                room = limit;
            }
            lengths[chunk] += units;
            room -= units;
        }
        for (size_t i = 0; i <= chunk; ++i) {
            if (!lengths[i]) continue;
            auto& event = i ? append() : *last;
            event.key = key;
            std::copy_n(text.data(), lengths[i], event.text + event.length);
            event.length += uint32_t(lengths[i]);
            text.remove_prefix(lengths[i]);
        }
        return true;
    }

    bool pushDocumentDrop(TakeDocuments take) {
        std::lock_guard lock(mutex);
        if (!take || count + activeCount() >= capacity) return false;
        auto& event = append();
        event.key = IUWP_INPUT_DOCUMENT_DROP;
        event.documents = std::move(take);
        return true;
    }

    std::optional<PendingInput> pollInput() {
        std::lock_guard lock(mutex);
        if (!count) return {};
        return pop();
    }

    std::optional<IuwpPointer> poll() {
        std::lock_guard lock(mutex);
        // Older guests never call pollInput. Discard intervening keys to
        // keep a keyboard event from blocking their next touch indefinitely.
        while (count) {
            auto event = pop();
            if (!event.key) return event.pointer;
        }
        return {};
    }
};

// The supervisor thread offers the current subscription. Only the HWND
// thread knows which compositor image was actually painted. A new route
// cannot drain the old queue, even if its first frame is still pending.
class BootPointerGate {
    std::mutex mutex;
    uint32_t version = 0, generation = 0;
    uint64_t since = 0;
    bool enabled = false, active = false;
    // The desktop thread owns the key latch. Send complete short presses
    // only, so focus loss can never leave a guest key held down.
    uint32_t heldRoute = 0;
    uint64_t heldAt = 0;
    uint32_t swipeGeneration = 0;
    uint64_t swipePressed = 0;
    // Give the guest UI loop time to process each F8 move independently.
    // The route, cooldown and stale sample guards stay at 350 guest ms.
    static constexpr uint64_t swipeDurationMs = 1'200, swipeGuardMs = 350;
    const uint64_t guardHostMs, swipeIntervalNs;
    struct Swipe {
        mirror::Action action = mirror::home;
        unsigned sent = 0;
        bool cancel = false;
        IuwpPointer last{};
    };
    std::optional<Swipe> swipe;

    bool acceptLocked(PointerQueue& queue, uint32_t painted, uint64_t paintedAt, uint64_t eventTime) {
        if (!enabled || painted != version || eventTime < since || eventTime < paintedAt)
            return false;
        if (!active) {
            queue.clearContacts();
            while (queue.count) queue.pop();
            active = true;
        }
        return true;
    }
public:
    uint64_t settleMs() const { return guardHostMs; }
    // Require a stable painted input route before scheduling a swipe.
    // Only the digitizer converts the resulting host timestamps to guest ticks.
    explicit BootPointerGate(uint32_t clockDivisor = 1)
        : guardHostMs(swipeGuardMs * clockDivisor),
          swipeIntervalNs(swipeDurationMs * 1'000'000 * clockDivisor / PointerQueue::steps) {}
    std::function<uint32_t(const BootFrameStamp&, uint64_t)> buttonRoute;
    std::function<bool(uint32_t, uint64_t, uint64_t)> pressButton;
    std::function<void()> inputReady;
    void cancelButton() {
        std::lock_guard lock(mutex);
        heldRoute = 0;
        swipeGeneration = 0;
        if (swipe) {
            if (swipe->sent) swipe->cancel = true;
            else swipe.reset();
        }
    }
    // Called under the panel lock. Never call the display back from here.
    // Late polls shift the remaining samples, rather than posting a burst.
    std::optional<IuwpPointer> poll(PointerQueue& queue, uint64_t now = PointerQueue::timestamp()) {
        std::lock_guard lock(mutex);
        if (!enabled || !active) return {};
        if (!swipe) return queue.poll();
        std::lock_guard input(queue.mutex);
        constexpr auto steps = PointerQueue::steps;
        auto& plan = *swipe;
        const auto end = steps + (plan.action == mirror::switcher ? steps / 2 : 0);
        if (now <= queue.lastPointerTime || now < plan.last.time_ns) return {};
        const auto elapsed = now - plan.last.time_ns;
        if (elapsed > guardHostMs * 1'000'000) {
            if (!plan.sent) {
                swipe.reset();
                return {};
            }
            plan.cancel = true;
        }
        if (plan.sent && !plan.cancel && elapsed < swipeIntervalNs) return {};
        IuwpPointer point = plan.last;
        if (plan.cancel) point.phase = IUWP_POINTER_CANCEL;
        else {
            point.phase = !plan.sent ? IUWP_POINTER_DOWN : plan.sent == end ? IUWP_POINTER_UP : IUWP_POINTER_MOVE;
            point.id = 1;
            // Hold at mid-screen before lifting for the app switcher.
            float fraction = float(std::min<unsigned>(plan.sent, steps)) / steps;
            point.x = plan.action == mirror::controlCenter ? 0.88f : 0.5f;
            if (plan.action == mirror::controlCenter) point.y = 0.005f + 0.6f * fraction;
            else if (plan.action == mirror::spotlight) point.y = 0.38f + 0.4f * fraction;
            else point.y = 0.995f + (0.46f - 0.995f) * fraction;
        }
        point.time_ns = queue.lastPointerTime = now;
        if (plan.cancel || plan.sent == end) swipe.reset();
        else {
            ++plan.sent;
            plan.last = point;
        }
        return point;
    }
    bool swipeKey(PointerQueue& queue, bool down, const BootFrameStamp& painted,
                  uint64_t paintedAt, uint64_t eventTime, uint64_t now = PointerQueue::timestamp(),
                  mirror::Action action = mirror::home) {
        std::lock_guard lock(mutex);
        std::lock_guard input(queue.mutex);
        auto previous = std::exchange(swipeGeneration, 0);
        if (heldRoute || swipe || !painted.surface || !painted.sequence ||
            !acceptLocked(queue, painted.epoch, paintedAt, eventTime) || queue.activeCount() || queue.count) return false;
        if (down) {
            swipePressed = eventTime;
            swipeGeneration = generation;
            return false;
        }
        if (generation != previous || eventTime < swipePressed || eventTime - swipePressed > 1000 ||
            eventTime - since < guardHostMs || eventTime - paintedAt < guardHostMs) return false;
        if (now <= queue.lastPointerTime || now - queue.lastPointerTime <= guardHostMs * 1'000'000) return false;
        swipe.emplace().last.time_ns = now;
        swipe->action = action;
        return true;
    }
    bool gesture(PointerQueue& queue, mirror::Action action, const BootFrameStamp& painted,
                 uint64_t paintedAt, uint64_t eventTime) {
        swipeKey(queue, true, painted, paintedAt, eventTime);
        return swipeKey(queue, false, painted, paintedAt, eventTime, PointerQueue::timestamp(), action);
    }
    bool buttonKey(bool down, const BootFrameStamp& painted, uint64_t paintedAt, uint64_t eventTime) {
        {
            std::lock_guard lock(mutex);
            if (swipe) return false;
        }
        swipeGeneration = 0;
        auto previous = std::exchange(heldRoute, 0);
        // Only the panel knows if an explicit power-off preceded first paint.
        if (!eventTime || eventTime < paintedAt || !buttonRoute || !pressButton) return false;
        auto route = buttonRoute(painted, eventTime);
        if (!route) return false;
        auto time = PointerQueue::timestamp();
        if (down) {
            heldRoute = route;
            heldAt = time;
            return false;
        }
        return route == previous && pressButton(route, heldAt, time);
    }
    bool offer(uint32_t audit, std::optional<uint32_t> subscription, uint64_t now) {
        std::lock_guard lock(mutex);
        // A lock miss suspends polling. A confirmed withdrawal drops
        // contacts in BootPanel and must release the side button here.
        enabled = audit && subscription.value_or(0);
        if (!subscription && audit == version) return false;
        if (!enabled || version != audit || generation != *subscription) {
            version = audit;
            generation = subscription.value_or(0);
            since = now;
            active = false;
            swipe.reset();
        }
        return active;
    }
    bool accept(PointerQueue& queue, uint32_t painted, uint64_t paintedAt, uint64_t eventTime) {
        std::lock_guard lock(mutex);
        std::lock_guard input(queue.mutex);
        return !swipe && acceptLocked(queue, painted, paintedAt, eventTime);
    }
};
} // namespace iuwp

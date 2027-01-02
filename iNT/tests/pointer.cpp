#define WINVER 0x0a00
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/windows/window_pointer.hpp"
#include "../src/windows/list_texture.hpp"
#include <limits>
#include <string>

#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (false)

static bool matches(const std::optional<IuwpInput>& event, uint32_t key, std::u16string_view text = {}) {
    if (!event || event->key != key || event->length != text.size()) return false;
    const auto& p = event->pointer;
    if (key && (p.phase || p.id || p.x || p.y || p.time_ns)) return false;
    return std::equal(text.begin(), text.end(), event->text) &&
        std::all_of(event->text + text.size(), std::end(event->text), [](uint16_t c) { return !c; });
}

int main() {
    using namespace iuwp;
    constexpr uint64_t bootIntervalNs = 240'000'000;
    for (auto action : {mirror::home, mirror::switcher, mirror::spotlight, mirror::controlCenter}) {
        BootPointerGate gate;
        PointerQueue contacts;
        BootFrameStamp frame{13, 23, 1, 42, 1, 1};
        uint64_t clock = 1'000'000'000;
        CHECK(!gate.offer(1, 3, 100));
        CHECK(!gate.swipeKey(contacts, true, frame, 100, 500, clock));
        CHECK(gate.swipeKey(contacts, false, frame, 100, 510, clock, action));
        auto first = gate.poll(contacts, clock += bootIntervalNs);
        CHECK(first && first->phase == IUWP_POINTER_DOWN);
        CHECK((first->x > .8f) == (action == mirror::controlCenter));
        CHECK((first->y < .01f) == (action == mirror::controlCenter));
        auto last = first;
        unsigned held = 0;
        while (auto next = gate.poll(contacts, clock += bootIntervalNs)) {
            if (next->y == last->y) ++held;
            last = next;
        }
        CHECK(last->phase == IUWP_POINTER_UP);
        CHECK((held > 0) == (action == mirror::switcher));
        CHECK((last->y > first->y) == (action == mirror::spotlight || action == mirror::controlCenter));
    }
    {
        BootPointerGate gate;
        PointerQueue contacts;
        CHECK(!gate.offer(23, 0, 1) && !gate.accept(contacts, 23, 1, 2));
        CHECK(!gate.offer(23, 1, 3));
        CHECK(!gate.accept(contacts, 0, 0, 4)); // The frame is still pending.
        CHECK(!gate.accept(contacts, 23, 5, 4)); // Message predates the paint.
        CHECK(gate.accept(contacts, 23, 5, 6) && contacts.push(IUWP_POINTER_DOWN, 1));
        CHECK(gate.offer(23, 1, 7) && contacts.contact() == 1);
        CHECK(!gate.offer(23, std::nullopt, 8) && !gate.accept(contacts, 23, 5, 9));
        CHECK(gate.offer(23, 1, 10) && contacts.contact() == 1);
        // A subscription can reopen while the same image remains visible.
        CHECK(!gate.offer(23, 2, 11) && !gate.accept(contacts, 23, 5, 10));
        CHECK(gate.accept(contacts, 23, 5, 12) && !contacts.contact() && contacts.empty());
        CHECK(!contacts.push(IUWP_POINTER_UP, 1));
        CHECK(contacts.push(IUWP_POINTER_DOWN, 1) && contacts.push(IUWP_POINTER_UP, 1));
        CHECK(!gate.offer(24, 3, 13) && !gate.accept(contacts, 23, 5, 14));
        CHECK(!gate.offer(24, 3, 15) && gate.accept(contacts, 24, 15, 16));
        CHECK(contacts.empty() && gate.offer(24, 3, 17));
        BootFrameStamp painted{13, 23, 1, 42, 1, 1};
        uint32_t route = 1, taps = 0;
        gate.buttonRoute = [&](const BootFrameStamp&, uint64_t) { return route; };
        gate.pressButton = [&](uint32_t id, uint64_t down, uint64_t up) {
            ++taps;
            return id == route && down && up >= down;
        };
        CHECK(!gate.buttonKey(true, {}, 0, 0) && !gate.buttonKey(false, painted, 1, 2));
        CHECK(!gate.buttonKey(true, painted, 2, 1) && !gate.buttonKey(false, painted, 2, 3));
        CHECK(!gate.buttonKey(true, painted, 1, 2));
        gate.cancelButton();
        CHECK(!gate.buttonKey(false, painted, 1, 3) && !gate.buttonKey(true, painted, 1, 4));
        ++route;
        CHECK(!gate.buttonKey(false, painted, 1, 5) && !taps);
        CHECK(!gate.buttonKey(true, painted, 1, 6) && gate.buttonKey(false, painted, 1, 7));
        CHECK(!gate.buttonKey(false, painted, 1, 8) && taps == 1);
        CHECK(!gate.buttonKey(true, {}, 0, 9) && gate.buttonKey(false, {}, 0, 10) && taps == 2);
    }
    {
        BootPointerGate gate;
        PointerQueue contacts;
        BootFrameStamp frame{13, 23, 1, 42, 1, 1};
        uint64_t clock = 1'000'000'000;
        auto swipe = [&](bool down, uint64_t when) {
            return gate.swipeKey(contacts, down, frame, 100, when, clock);
        };
        CHECK(!swipe(true, 500) && !swipe(false, 520));
        CHECK(!gate.offer(1, 3, 101));
        CHECK(!swipe(true, 99) && !swipe(false, 520));
        CHECK(!swipe(true, 200) && !swipe(false, 250)); // Too soon after first paint.
        CHECK(!swipe(true, 500));
        gate.cancelButton();
        CHECK(!swipe(false, 510));
        CHECK(!swipe(true, 600) && !gate.offer(1, 4, 620) && !swipe(false, 1010));
        CHECK(!swipe(true, 1030) && !swipe(false, 2031));
        frame.surface = 0;
        CHECK(!swipe(true, 2100) && !swipe(false, 2130));
        frame.surface = 42;
        CHECK(!swipe(true, 2200) && swipe(false, 2250));
        CHECK(!swipe(false, 2260) && !contacts.contact());
        auto start = gate.poll(contacts, clock);
        CHECK(start && start->phase == IUWP_POINTER_DOWN && start->x == 0.5f && start->y > 0.99f);
        auto previous = *start;
        unsigned moves = 0;
        CHECK(!gate.accept(contacts, frame.epoch, 100, 2260));
        CHECK(!swipe(true, 2300) && !swipe(false, 2310));
        CHECK(!gate.buttonKey(true, frame, 100, 2300) && !gate.buttonKey(false, frame, 100, 2310));
        while (auto event = gate.poll(contacts, clock += bootIntervalNs)) {
            CHECK(event->id == start->id && event->x == start->x && event->y < previous.y);
            CHECK(event->time_ns - previous.time_ns == bootIntervalNs && previous.phase != IUWP_POINTER_UP);
            CHECK(std::abs((previous.y - event->y) - 0.107f) < 0.00001f);
            if (event->phase == IUWP_POINTER_MOVE) ++moves;
            previous = *event;
        }
        CHECK(moves == IUWP_MOVE_HISTORY && previous.phase == IUWP_POINTER_UP && previous.y < 0.5f);
        CHECK(previous.time_ns - start->time_ns == 1'200'000'000);
        CHECK(contacts.push(IUWP_POINTER_DOWN, 1));
        CHECK(!swipe(true, 3000) && !swipe(false, 3010) && contacts.contact() == 1);
        CHECK(contacts.push(IUWP_POINTER_UP, 1));
    }
    for (uint32_t divisor : {1u, 4u, 12u, 64u}) {
        BootPointerGate gate(divisor);
        PointerQueue contacts;
        BootFrameStamp frame{13, 23, 1, 42, 1, 1};
        const uint64_t guardMs = 350 * divisor;
        const auto guardNs = guardMs * 1'000'000;
        const auto intervalNs = bootIntervalNs * divisor;
        uint64_t clock = 30'000'000'000;
        CHECK(!gate.offer(1, 3, 200));
        auto swipe = [&](uint64_t released, uint64_t paint) {
            return !gate.swipeKey(contacts, true, frame, paint, released - 10, clock) &&
                   gate.swipeKey(contacts, false, frame, paint, released, clock);
        };
        CHECK(!swipe(199 + guardMs, 100) && contacts.empty());
        CHECK(!swipe(299 + guardMs, 300) && contacts.empty());
        CHECK(swipe(300 + guardMs, 300));
        auto first = gate.poll(contacts, clock);
        CHECK(first && first->phase == IUWP_POINTER_DOWN);
        for (unsigned i = 0; i <= IUWP_MOVE_HISTORY; ++i) {
            CHECK(!gate.poll(contacts, clock + intervalNs - 1));
            auto sample = gate.poll(contacts, clock += intervalNs);
            CHECK(sample && sample->time_ns == clock && sample->id == first->id);
            CHECK(sample->phase == (i == IUWP_MOVE_HISTORY ? IUWP_POINTER_UP : IUWP_POINTER_MOVE));
        }
        CHECK((clock - first->time_ns) / divisor == 1'200'000'000);

        // Cooldown and stale input still use the shorter guard. A late
        // move starts a full new interval, even at the timeout boundary.
        clock += guardNs;
        CHECK(!swipe(500 + guardMs, 300));
        ++clock;
        CHECK(swipe(520 + guardMs, 300));
        auto down = gate.poll(contacts, clock);
        CHECK(down && down->phase == IUWP_POINTER_DOWN);
        auto late = gate.poll(contacts, clock += guardNs);
        CHECK(late && late->phase == IUWP_POINTER_MOVE && late->time_ns == clock);
        CHECK(!gate.poll(contacts, clock + intervalNs - 1));
        auto next = gate.poll(contacts, clock += intervalNs);
        CHECK(next && next->phase == IUWP_POINTER_MOVE && next->time_ns == clock && next->y < late->y);
        auto cancel = gate.poll(contacts, clock += guardNs + 1);
        CHECK(cancel && cancel->phase == IUWP_POINTER_CANCEL && cancel->time_ns == clock);
        CHECK(cancel->id == next->id && cancel->x == next->x && cancel->y == next->y);
        CHECK(!gate.poll(contacts, clock + intervalNs));
    }
    {
        // Interrupting a paced shortcut cannot leave a held contact or
        // send the old subscriber's remainder to a new presentation.
        for (auto sent : {0u, 1u, 3u}) {
            BootPointerGate gate;
            PointerQueue contacts;
            BootFrameStamp frame{13, 23, 1, 42, 1, 1};
            uint64_t clock = 1'000'000'000;
            CHECK(!gate.offer(1, 3, 100) && !gate.swipeKey(contacts, true, frame, 100, 500, clock));
            CHECK(gate.swipeKey(contacts, false, frame, 100, 510, clock));
            std::optional<IuwpPointer> last;
            for (unsigned i = 0; i < sent; ++i) {
                last = gate.poll(contacts, clock += bootIntervalNs);
                CHECK(last && !gate.poll(contacts, clock));
            }
            CHECK(!gate.offer(1, std::nullopt, 820));
            gate.cancelButton();
            CHECK(!gate.poll(contacts, ++clock) && gate.offer(1, 3, 830));
            auto cancel = gate.poll(contacts, ++clock);
            if (sent) CHECK(cancel && cancel->phase == IUWP_POINTER_CANCEL && cancel->y == last->y);
            else CHECK(!cancel);
            CHECK(!gate.poll(contacts, clock + 1));
            if (sent) {
                CHECK(!gate.swipeKey(contacts, true, frame, 100, 900, clock + 1));
                CHECK(!gate.swipeKey(contacts, false, frame, 100, 910, clock + 350'000'000));
            }
            clock += 350'000'001;
            CHECK(gate.accept(contacts, 1, 100, 1200) && !gate.swipeKey(contacts, true, frame, 100, 1200, clock));
            CHECK(gate.swipeKey(contacts, false, frame, 100, 1220, clock));
            auto down = gate.poll(contacts, ++clock);
            CHECK(down && down->phase == IUWP_POINTER_DOWN);
            CHECK(!gate.offer(1, std::nullopt, 1250) && !gate.poll(contacts, clock + bootIntervalNs));
            CHECK(gate.offer(1, 3, 1300));
            auto move = gate.poll(contacts, clock += 250'000'000);
            CHECK(move && move->phase == IUWP_POINTER_MOVE);
            CHECK(!gate.offer(1, 4, 1310) && gate.accept(contacts, 1, 100, 1310));
            CHECK(!gate.poll(contacts, clock + bootIntervalNs));
        }
    }
    for (bool started : {false, true}) {
        BootPointerGate gate;
        PointerQueue contacts;
        BootFrameStamp frame{13, 23, 1, 42, 1, 1};
        uint64_t clock = 1'000'000'000;
        CHECK(!gate.offer(1, 3, 100) && !gate.swipeKey(contacts, true, frame, 100, 500, clock));
        CHECK(gate.swipeKey(contacts, false, frame, 100, 510, clock));
        if (started) {
            CHECK(gate.poll(contacts, clock));
            CHECK(gate.poll(contacts, clock += bootIntervalNs));
        }
        auto expired = gate.poll(contacts, clock += 350'000'001);
        if (started) CHECK(expired && expired->phase == IUWP_POINTER_CANCEL && expired->y < 0.9f);
        else CHECK(!expired);
        CHECK(!gate.poll(contacts, ++clock) && gate.accept(contacts, 1, 100, 1000));
        clock += 360'000'000;
        CHECK(!gate.swipeKey(contacts, true, frame, 100, 1400, clock));
        CHECK(gate.swipeKey(contacts, false, frame, 100, 1410, clock));
        CHECK(gate.poll(contacts, clock));
        CHECK(!gate.offer(1, 0, 1420));
        gate.buttonRoute = [](const auto&, uint64_t) { return 1u; };
        gate.pressButton = [](uint32_t id, uint64_t, uint64_t) { return id == 1; };
        CHECK(!gate.buttonKey(true, frame, 100, 1430) && gate.buttonKey(false, frame, 100, 1440));
        CHECK(!gate.offer(1, 4, 1450) && gate.accept(contacts, 1, 100, 1450));
        CHECK(!gate.poll(contacts, clock + bootIntervalNs));
    }
    {
        // Clearing the plane resets the contact route. The old plan
        // cannot keep the power button busy until the next visible frame.
        BootPointerGate gate;
        PointerQueue contacts;
        BootFrameStamp frame{13, 23, 1, 42, 1, 1}, clear{13, 23, 2, 0, 2, 0};
        gate.buttonRoute = [](const auto& stamp, uint64_t) { return stamp.surface ? 0u : 3u; };
        gate.pressButton = [](uint32_t route, uint64_t, uint64_t) { return route == 3; };
        CHECK(!gate.offer(1, 3, 100) && !gate.swipeKey(contacts, true, frame, 100, 500));
        CHECK(gate.swipeKey(contacts, false, frame, 100, 510));
        CHECK(gate.poll(contacts));
        CHECK(!gate.buttonKey(true, clear, 520, 530) && !gate.buttonKey(false, clear, 520, 550));
        CHECK(!gate.offer(0, 0, 560));
        gate.cancelButton();
        CHECK(!gate.buttonKey(true, clear, 520, 570) && gate.buttonKey(false, clear, 520, 590));
        CHECK(!gate.offer(3, 4, 600) && gate.accept(contacts, 3, 600, 620));
        CHECK(!gate.poll(contacts));
    }
    {
        // Four rows above the list, eight below. Composite the translucent
        // subtree over the gutter before accepting the independent visual.
        Frame frame{1, 120, std::vector<uint8_t>(480, 255), 1, {12, 108, 10, 4}};
        frame.listTexture.resize(108 * 4);
        frame.listTexture[3] = 255;
        frame.listTexture[100 * 4 + 3] = 128;
        auto good = frame;
        prepareListTexture(good, true, false);
        CHECK(good.listTexture.size() == 432 && good.listTexture[16] == 255);
        CHECK(good.edges.size() == 48 && !good.edges[0] && good.edges[16] == 127);
        CHECK(good.edgeBand(4).rows == 4 && good.edgeBand(-8).rows == 8);
        auto legacy = frame;
        prepareListTexture(legacy, false, false);
        CHECK(legacy.listTexture.empty() && legacy.edges == good.edges);
        auto sibling = frame;
        sibling.bgra[107 * 4] = 253;
        prepareListTexture(sibling, true, false);
        CHECK(sibling.listTexture.empty() && sibling.edges == good.edges);
        auto panel = frame;
        panel.layers = 2;
        panel.bgra.resize(960);
        panel.bgra[480 + 12 * 4 + 3] = 1;
        prepareListTexture(panel, true, false);
        CHECK(!panel.list.bottom && panel.listTexture.empty() && panel.edges.empty());
        frame.listTexture.pop_back();
        try {
            prepareListTexture(frame, true, false);
            CHECK(false);
        } catch (const std::runtime_error&) {}
    }
    {
        // A separator is fixed at y=107. The unoccluded subtree beneath
        // it must become the first offscreen row, not get discarded.
        Frame list{2, 120, std::vector<uint8_t>(960, 255), 1, {12, 108, 10, 10}};
        list.listTexture.resize(112 * 8, 255);
        list.bgra[12 * 8] = 254;
        list.bgra[107 * 8] = list.bgra[107 * 8 + 4] = 100;
        list.listTexture[103 * 8] = 73;
        list.listTexture[8] = 11;
        prepareListTexture(list, true, false);
        CHECK(list.list.bottom == 107 && list.listTexture.size() == 109 * 8);
        CHECK(list.edges.size() == 14 * 8 && list.edges.front() == 11 && list.edges[7 * 8] == 73);
        CHECK(!std::memcmp(list.listTexture.data() + 7 * 8, list.bgra.data() + 12 * 8, 95 * 8));
    }
    {
        ComposedPan pan;
        Frame list{1, 120, std::vector<uint8_t>(480), 1, {12, 108, 20, 16}};
        list.retainedFrame = 7;
        pan.painted(1, list, -5, true);
        CHECK(!pan.frameFor(1)); // no edge texture
        list.edges.resize(16 * 4);
        pan.painted(1, list, -5, true);
        CHECK(pan.frameFor(1) == 7 && !pan.frameFor(2));
        pan.painted(1, list, 9, true);
        CHECK(!pan.frameFor(1)); // outside the eight cached rows
        pan.painted(1, list, 5, false);
        CHECK(!pan.frameFor(1)); // bitmap fallback
        list.recoveredRows = 8;
        pan.painted(1, list, 5, true);
        CHECK(!pan.frameFor(1)); // borrowed from a different generation
        list.recoveredRows = 0;
        pan.painted(2, list, 5, true);
        CHECK(pan.frameFor(2) == 7);
        pan.reset();
        CHECK(!pan.frameFor(2));
    }
    // Reversing a downward translation uncovers rows below the list.
    // Only four of the eight possible rows were visible in the old frame.
    {
        Frame old{1, 120, std::vector<uint8_t>(120 * 4), 1, {12, 108, 20, 16}};
        for (unsigned y = 12; y < 108; ++y) old.bgra[y * 4] = uint8_t(y);
        Frame next = old;
        next.list.down -= 4;
        std::copy_n(old.bgra.begin() + 12 * 4, 92 * 4, next.bgra.begin() + 16 * 4);
        auto changed = next;
        ++changed.bgra[48 * 4];
        changed.recoverListRows(old);
        CHECK(changed.edges.empty());
        next.recoverListRows(old);
        CHECK(next.edges.size() == 16 && next.edges.front() == 104 && next.edges[12] == 107);
        auto band = next.edgeBand(-7);
        CHECK(band.destination == 101 && band.source == 0 && band.rows == 4);
        CHECK(next.edgeBand(-2).rows == 2 && !next.edgeBand(3).rows);
        auto flat = old;
        std::fill(flat.bgra.begin(), flat.bgra.end(), 255);
        auto blank = flat;
        blank.list.down += 4;
        blank.recoverListRows(flat);
        CHECK(blank.edges.empty());
    }

    // A portrait frame in a wide client has 150 logical units on each side.
    auto point = mapPointer(400, 200, 300, 600, 175, 100, false);
    CHECK(point && point->x == .25f && point->y == .5f);
    CHECK(!mapPointer(400, 200, 300, 600, 149, 0, false));
    CHECK(!mapPointer(400, 200, 300, 600, 250, 100, false));
    CHECK(!mapPointer(200, 400, 600, 300, 100, 149, false));
    CHECK(!mapPointer(200, 400, 600, 300, 100, 250, false));
    CHECK(mapPointer(233, 600, 1170, 2532, 0, 300, false));
    CHECK(!mapPointer(233, 600, 1170, 2532, 233, 300, false));
    auto origin = mapPointer(200, 400, 600, 300, 0, 150, false);
    CHECK(origin && origin->x == 0 && origin->y == 0);
    auto edge = mapPointer(400, 200, 300, 600, -12, 250, true);
    CHECK(edge && edge->x == 0 && edge->y == 1);
    CHECK(!mapPointer(0, 100, 100, 100, 1, 2, true));
    CHECK(!mapPointer(200, 100, 100, 0, 1, 2, true));
    CHECK(!mapPointer(200, 100, 100, 100, 0, std::numeric_limits<double>::quiet_NaN(), true));

    // Window on a monitor to the left of the primary display.
    PointerQueue native;
    RECT rect{-300, 20, -100, 420};
    constexpr WORD primary = POINTER_MESSAGE_FLAG_PRIMARY | POINTER_MESSAGE_FLAG_INCONTACT |
                             POINTER_MESSAGE_FLAG_FIRSTBUTTON;
    auto message = [&](UINT msg, WORD id, WORD flags, int x, int y) {
        return windowPointer(native, rect, msg, MAKEWPARAM(id, flags), MAKELPARAM(x, y),
                             [](UINT32, UINT32*, POINTER_INFO*) { return false; });
    };
    CHECK(!message(WM_POINTERDOWN, 7, primary, -310, 220));
    CHECK(!message(WM_POINTERDOWN, 8, POINTER_MESSAGE_FLAG_FIRSTBUTTON, -200, 220));
    auto begin = message(WM_POINTERDOWN, 7, primary, -200, 220);
    CHECK(begin && begin->point.x == .5f && begin->point.y == .5f);
    CHECK(!message(WM_POINTERUP, 8, 0, -200, 220));
    CHECK(!message(WM_POINTERCAPTURECHANGED, 8, 0, 0, 0));
    CHECK(!native.push(IUWP_POINTER_UP, 1, *edge));
    auto readHistory = [](UINT32 id, UINT32* count, POINTER_INFO* data) {
        for (UINT32 i = 0; i < *count; ++i) {
            data[i] = {};
            data[i].pointerId = id;
            data[i].ptPixelLocation = {-200, LONG(120 + i)};
        }
        *count = 90; // Windows reports more samples than the buffer holds.
        return true;
    };
    auto moved = windowPointer(native, rect, WM_POINTERUPDATE, MAKEWPARAM(7, primary), 0, readHistory);
    CHECK(moved && moved->point.y == .25f);
    CHECK(native.poll()->phase == IUWP_POINTER_DOWN);
    for (int i : {63, 62, 1, 0}) {
        auto sample = native.poll();
        CHECK(sample && sample->phase == IUWP_POINTER_MOVE && sample->y == (100 + i) / 400.f);
    }
    CHECK(message(WM_POINTERCAPTURECHANGED, 7, 0, 0, 0));
    CHECK(native.poll()->phase == IUWP_POINTER_CANCEL && !native.contact());
    CHECK(!message(WM_POINTERUP, 7, 0, -200, 220));
    CHECK(message(WM_POINTERDOWN, 7, primary, -200, 220));
    CHECK(message(WM_POINTERUP, 7, POINTER_MESSAGE_FLAG_CANCELED, -200, 220));
    CHECK(native.poll()->phase == IUWP_POINTER_DOWN && native.poll()->phase == IUWP_POINTER_CANCEL);
    CHECK(message(WM_POINTERDOWN, 7, primary, -200, 220));
    auto end = message(WM_POINTERUP, 7, 0, -400, 500);
    CHECK(end && end->phase == IUWP_POINTER_UP && end->point.x == 0 && end->point.y == 1);

    PointerQueue touch;
    constexpr uint32_t finger = 0x10001;
    const PointerQueue::Sample press[] = {{*origin, 80'000'000}};
    const PointerQueue::Sample history[] = {
        {{.6f, .5f}, 0}, {{.5f, .5f}, 10'000'000}, {{.4f, .5f}, 20'000'000},
        {{.3f, .5f}, 30'000'000}, {{.2f, .5f}, 40'000'000}, {{.1f, .5f}, 50'000'000}};
    CHECK(!touch.pushHistory(IUWP_POINTER_DOWN, finger, history));
    CHECK(touch.pushHistory(IUWP_POINTER_DOWN, finger, press));
    CHECK(!touch.pushHistory(IUWP_POINTER_MOVE, finger + 1, history));
    CHECK(touch.pushHistory(IUWP_POINTER_MOVE, finger, history));
    CHECK(touch.push(IUWP_POINTER_CANCEL, finger));
    CHECK(touch.poll()->phase == IUWP_POINTER_DOWN);
    uint64_t start = 0;
    for (unsigned i : {1, 2, 5, 6}) {
        auto move = touch.poll();
        CHECK(move && move->id == finger && move->phase == IUWP_POINTER_MOVE);
        if (!start) start = move->time_ns;
        CHECK(move->x == i / 10.f && move->time_ns - start == (i - 1) * 10'000'000ull);
    }
    auto lost = touch.poll();
    CHECK(lost && lost->phase == IUWP_POINTER_CANCEL && lost->x == .6f && touch.empty());

    PointerQueue q;
    CHECK(!q.poll() && !q.contact());
    CHECK(!q.pushKey(IUWP_KEY_WHEEL) && !q.pushKey(IUWP_KEY_FORWARD_DELETE + 1));
    CHECK(q.pushKey(IUWP_KEY_SELECT_LEFT) && q.pushKey(IUWP_KEY_FORWARD_DELETE));
    CHECK(matches(q.pollInput(), IUWP_KEY_SELECT_LEFT));
    CHECK(matches(q.pollInput(), IUWP_KEY_FORWARD_DELETE));
    CHECK(!q.wheel(*point, 0) && !q.wheel(*point, std::numeric_limits<float>::infinity()));
    WheelBatch batch{};
    CHECK(q.wheel(*point, .125f, &batch));
    auto sequence = batch.sequence;
    CHECK(sequence && batch.delta == .125f);
    CHECK(q.wheel(*point, .25f, &batch) && batch.sequence == sequence && batch.delta == .375f);
    CHECK(q.pushKey(IUWP_KEY_DELETE));
    CHECK(q.wheel(*point, -2, &batch) && batch.sequence == sequence + 1 && batch.delta == -1);
    CHECK(q.wheel(*origin, 2, &batch) && batch.sequence == sequence + 2 && batch.delta == 1);
    auto wheel = q.pollInput();
    CHECK(wheel && wheel->key == IUWP_KEY_WHEEL && !wheel->pointer.phase && !wheel->length);
    CHECK(wheel->pointer.x == point->x && wheel->pointer.y == point->y && wheel->wheel == .375f);
    CHECK(matches(q.pollInput(), IUWP_KEY_DELETE));
    CHECK(q.pollInput()->wheel == -1 && q.pollInput()->wheel == 1 && q.empty());
    CHECK(q.wheel(*point, .25f, &batch) && batch.sequence == sequence + 3);
    CHECK(q.wheel(*point, -.25f, &batch) && batch.sequence == sequence + 3 && batch.delta == 0);
    CHECK(q.pollInput()->wheel == 0 && q.empty());
    CHECK(!q.push(IUWP_POINTER_MOVE, 1, *point));
    CHECK(q.push(IUWP_POINTER_DOWN, 1, *origin));
    CHECK(!q.wheel(*point, .25f));
    CHECK(!q.push(IUWP_POINTER_DOWN, 1, *origin));
    CHECK(!q.push(IUWP_POINTER_CANCEL, 2) && q.contact() == 1);
    for (unsigned i = 1; i <= 1000; ++i)
        CHECK(q.push(IUWP_POINTER_MOVE, 1, {i / 1000.f, .5f}));
    CHECK(q.push(IUWP_POINTER_UP, 1, *edge));
    CHECK(!q.contact() && !q.push(IUWP_POINTER_CANCEL, 1));
    auto down = q.poll();
    CHECK(down && down->phase == IUWP_POINTER_DOWN && down->id == 1);
    auto previous = down->time_ns;
    for (unsigned i : {1, 2, 999, 1000}) {
        auto move = q.poll();
        CHECK(move && move->phase == IUWP_POINTER_MOVE && move->id == 1);
        CHECK(move->x == i / 1000.f && move->y == .5f && move->time_ns > previous);
        previous = move->time_ns;
    }
    auto up = q.poll();
    CHECK(up && up->phase == IUWP_POINTER_UP && up->x == 0 && up->y == 1);
    CHECK(previous < up->time_ns && !q.poll());

    // Scripted gestures use the same history and never interleave with
    // an existing contact. Check timestamps even with no rendering delay.
    CHECK(q.swipe({0, 1}, {1, 0}) && !q.swipe(*origin, *point));
    down = q.poll();
    CHECK(down && down->time_ns > up->time_ns && down->phase == IUWP_POINTER_DOWN);
    previous = down->time_ns;
    float x = 0;
    for (int i = 0; i < 4; ++i) {
        auto move = q.poll();
        CHECK(move && move->phase == IUWP_POINTER_MOVE && move->id == down->id);
        CHECK(move->x > x && move->x < 1 && move->y == 1 - move->x && move->time_ns > previous);
        previous = move->time_ns;
        x = move->x;
    }
    up = q.poll();
    CHECK(up && up->phase == IUWP_POINTER_UP && up->x == 1 && up->y == 0);
    CHECK(up->time_ns - down->time_ns == 350000000 && previous < up->time_ns && !q.poll());
    CHECK(q.push(IUWP_POINTER_DOWN, 2, *point) && q.poll()->time_ns > up->time_ns);
    CHECK(!q.swipe(*origin, *point));
    CHECK(q.push(IUWP_POINTER_CANCEL, 2) && q.poll()->phase == IUWP_POINTER_CANCEL);

    // Fill the queue with complete taps. Free just enough space for another
    // press and its cancellation, then move before the consumer catches up.
    unsigned taps = 0;
    while (q.push(IUWP_POINTER_DOWN, taps, *origin)) {
        CHECK(q.push(IUWP_POINTER_UP, taps, *origin));
        CHECK(++taps < 1024);
    }
    CHECK(taps && !q.contact() && !q.wheel(*point, .25f));
    CHECK(q.poll() && q.poll());
    CHECK(q.push(IUWP_POINTER_DOWN, taps, *origin));
    CHECK(q.push(IUWP_POINTER_MOVE, taps, *point));
    CHECK(q.push(IUWP_POINTER_CANCEL, taps));
    CHECK(!q.push(IUWP_POINTER_UP, taps, *edge));
    for (unsigned id = 1; id < taps; ++id) {
        down = q.poll();
        up = q.poll();
        CHECK(down && down->phase == IUWP_POINTER_DOWN && down->id == id);
        CHECK(up && up->phase == IUWP_POINTER_UP && up->id == id);
    }
    down = q.poll();
    auto cancel = q.poll();
    CHECK(down && down->phase == IUWP_POINTER_DOWN && down->id == taps);
    CHECK(cancel && cancel->phase == IUWP_POINTER_CANCEL && cancel->id == taps);
    CHECK(cancel->x == point->x && cancel->y == point->y && !q.poll());

    // Adjacent input of one type may coalesce, never across a different type.
    CHECK(q.pushKey(IUWP_KEY_TEXT, u"中文"));
    CHECK(q.pushKey(IUWP_KEY_TEXT, u"\U0001f600"));
    CHECK(q.push(IUWP_POINTER_DOWN, 7, *origin));
    CHECK(q.push(IUWP_POINTER_MOVE, 7, *point));
    CHECK(q.pushKey(IUWP_KEY_DELETE));
    CHECK(q.push(IUWP_POINTER_MOVE, 7, *edge));
    CHECK(q.pushKey(IUWP_KEY_RETURN));
    CHECK(q.push(IUWP_POINTER_UP, 7, *edge));
    CHECK(q.pushKey(IUWP_KEY_ESCAPE));
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, u"中文\U0001f600"));
    auto event = q.pollInput();
    CHECK(matches(event, 0) && event->pointer.phase == IUWP_POINTER_DOWN);
    event = q.pollInput();
    CHECK(matches(event, 0) && event->pointer.phase == IUWP_POINTER_MOVE && event->pointer.x == point->x);
    CHECK(matches(q.pollInput(), IUWP_KEY_DELETE));
    event = q.pollInput();
    CHECK(matches(event, 0) && event->pointer.phase == IUWP_POINTER_MOVE && event->pointer.x == edge->x);
    CHECK(matches(q.pollInput(), IUWP_KEY_RETURN));
    event = q.pollInput();
    CHECK(matches(event, 0) && event->pointer.phase == IUWP_POINTER_UP);
    CHECK(matches(q.pollInput(), IUWP_KEY_ESCAPE) && !q.pollInput());

    constexpr size_t limit = std::size(IuwpInput{}.text);
    std::u16string prefix(limit - 1, u'a'), block(limit, u'b');
    CHECK(q.pushKey(IUWP_KEY_TEXT, prefix));
    CHECK(!q.pushKey(0) && !q.pushKey(IUWP_KEY_TEXT) && !q.pushKey(IUWP_KEY_RETURN, u"x"));
    CHECK(!q.pushKey(IUWP_KEY_TEXT, u"x\xd800") && !q.pushKey(IUWP_KEY_TEXT, u"\xdc00"));
    CHECK(q.pushKey(IUWP_KEY_TEXT, u"\U0001f642" + block));
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, prefix));
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, u"\U0001f642" + block.substr(2)));
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, u"bb") && !q.pollInput());

    // A failed multi-event insert cannot write a partial prefix or steal UP.
    CHECK(q.push(IUWP_POINTER_DOWN, 8, *origin));
    CHECK(q.pushKey(IUWP_KEY_TEXT, u"1"));
    CHECK(!q.pushKey(IUWP_KEY_TEXT, std::u16string(limit * taps * 2, u'z')));
    for (unsigned i = 0; i < taps * 2 - 3; ++i) CHECK(q.pushKey(IUWP_KEY_TEXT, block));
    CHECK(q.pushKey(IUWP_KEY_TEXT, prefix));
    CHECK(!q.pushKey(IUWP_KEY_DELETE) && !q.pushKey(IUWP_KEY_TEXT, u"z"));
    CHECK(q.push(IUWP_POINTER_UP, 8, *point));
    CHECK(!q.pushKey(IUWP_KEY_RETURN));
    down = q.poll();
    CHECK(down && down->phase == IUWP_POINTER_DOWN);
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, u"1" + block.substr(1)));
    // Legacy polling discards keyboard events and still delivers the release.
    up = q.poll();
    CHECK(up && up->phase == IUWP_POINTER_UP && up->id == 8);
    CHECK(!q.pollInput() && !q.contact());
    CHECK(q.pushKey(IUWP_KEY_ESCAPE) && q.pushKey(IUWP_KEY_TEXT, u"x"));
    CHECK(matches(q.pollInput(), IUWP_KEY_ESCAPE));
    CHECK(matches(q.pollInput(), IUWP_KEY_TEXT, u"x"));
    CHECK(q.pushKey(IUWP_KEY_DELETE) && !q.poll() && !q.pollInput());

    // Multi-touch: 4 simultaneous contacts with interleaved moves and non-LIFO release.
    {
        PointerQueue mt;
        for (uint32_t id : {10u, 11u, 12u, 13u})
            CHECK(mt.push(IUWP_POINTER_DOWN, id, {id / 20.f, .25f}));
        CHECK(mt.activeContacts().size() == 4 && mt.hasContact(12u) && !mt.hasContact(99u));
        CHECK(!mt.wheel(*point, .25f) && !mt.swipe(*origin, *point));
        for (unsigned step = 1; step <= 6; ++step)
            CHECK(mt.push(IUWP_POINTER_MOVE, 11u, {.1f * step, .5f}));
        CHECK(mt.push(IUWP_POINTER_MOVE, 13u, {.9f, .5f}));
        CHECK(mt.push(IUWP_POINTER_UP, 11u, {.7f, .5f}));
        CHECK(mt.push(IUWP_POINTER_UP, 13u, {.95f, .5f}));
        CHECK(mt.activeContacts().size() == 2 && mt.hasContact(10u) && mt.hasContact(12u));
        CHECK(mt.push(IUWP_POINTER_CANCEL, 10u));
        CHECK(mt.push(IUWP_POINTER_UP, 12u, {.6f, .75f}));
        CHECK(!mt.contact() && mt.activeContacts().empty());
        uint64_t prev = 0;
        unsigned moves11 = 0;
        while (auto ev = mt.poll()) {
            CHECK(ev->time_ns > prev);
            prev = ev->time_ns;
            if (ev->id == 11u && ev->phase == IUWP_POINTER_MOVE) ++moves11;
        }
        CHECK(moves11 == IUWP_MOVE_HISTORY);
    }

    // Multi-touch: enforce 10-contact limit and reuse freed slots.
    {
        PointerQueue mt;
        for (uint32_t id = 20; id < 30; ++id)
            CHECK(mt.push(IUWP_POINTER_DOWN, id, *point));
        CHECK(mt.activeContacts().size() == 10);
        CHECK(!mt.push(IUWP_POINTER_DOWN, 30u, *point));
        CHECK(mt.push(IUWP_POINTER_UP, 24u, *edge));
        CHECK(mt.push(IUWP_POINTER_DOWN, 30u, *origin));
        CHECK(mt.activeContacts().size() == 10 && mt.hasContact(30u) && !mt.hasContact(24u));
        for (auto id : mt.activeContacts()) CHECK(mt.push(IUWP_POINTER_CANCEL, id));
        CHECK(mt.activeContacts().empty());
    }

    // Multi-touch via windowPointer: non-primary secondary finger alongside primary.
    {
        PointerQueue mtNative;
        constexpr WORD secondary = POINTER_MESSAGE_FLAG_INCONTACT | POINTER_MESSAGE_FLAG_FIRSTBUTTON;
        auto msg = [&](UINT m, WORD id, WORD flags, int x, int y) {
            return windowPointer(mtNative, rect, m, MAKEWPARAM(id, flags), MAKELPARAM(x, y),
                                 [](UINT32, UINT32*, POINTER_INFO*) { return false; });
        };
        CHECK(msg(WM_POINTERDOWN, 7, primary, -200, 220));
        // Duplicate active native ID rejected; non-primary secondary finger accepted.
        CHECK(!msg(WM_POINTERDOWN, 7, primary, -200, 220));
        auto sec = msg(WM_POINTERDOWN, 8, secondary, -150, 220);
        CHECK(sec && sec->phase == IUWP_POINTER_DOWN && sec->point.x == .75f);
        CHECK(mtNative.activeContacts().size() == 2);
        // Moving and lifting secondary independently preserves primary.
        CHECK(msg(WM_POINTERUPDATE, 8, secondary, -150, 120));
        CHECK(msg(WM_POINTERUP, 8, 0, -150, 120));
        CHECK(mtNative.hasContact(0x10007u) && !mtNative.hasContact(0x10008u));
        CHECK(msg(WM_POINTERUP, 7, 0, -200, 220) && mtNative.activeContacts().empty());
        // If mouse (id 1) is held, windowPointer rejects a new touch contact.
        CHECK(mtNative.push(IUWP_POINTER_DOWN, 1, *point));
        CHECK(!msg(WM_POINTERDOWN, 9, primary, -200, 220));
        CHECK(mtNative.push(IUWP_POINTER_UP, 1, *point));
    }

    // Backpressure: reserve 1 release slot per active contact.
    {
        PointerQueue bp;
        CHECK(bp.push(IUWP_POINTER_DOWN, 1u, *origin));
        CHECK(bp.push(IUWP_POINTER_DOWN, 2u, *point));
        CHECK(bp.push(IUWP_POINTER_DOWN, 3u, *edge));
        // 3 DOWNs queued, 3 held => 58 key events leave 3 reserved release slots.
        unsigned keys = 0;
        while (bp.pushKey(IUWP_KEY_DELETE)) ++keys;
        CHECK(keys == 58); // 3 DOWN + 58 KEY + 3 reserved release slots == 64.
        CHECK(!bp.push(IUWP_POINTER_DOWN, 4u, *origin));
        CHECK(!bp.pushKey(IUWP_KEY_DELETE));
        // All 3 held contacts can still release cleanly.
        CHECK(bp.push(IUWP_POINTER_UP, 2u, *point));
        CHECK(bp.push(IUWP_POINTER_CANCEL, 1u));
        CHECK(bp.push(IUWP_POINTER_UP, 3u, *edge));
        CHECK(bp.activeContacts().empty());
    }
    return 0;
}

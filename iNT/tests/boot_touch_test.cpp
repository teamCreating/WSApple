// SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/darwin/boot_touch_test.hpp"
#include <fstream>

namespace fs = std::filesystem;
using namespace iuwp;
using namespace iuwp::system_process;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #expr); return __LINE__; } } while (false)

struct Requests {
    fs::path directory;
    std::vector<fs::path> files;

    bool add(const char* name, const char* data = "") {
        auto path = directory / name;
        if (fs::exists(path)) return false;
        files.push_back(path);
        return bool(std::ofstream(path, std::ios::binary) << data);
    }
    ~Requests() {
        std::error_code ec;
        for (const auto& file : files) fs::remove(file, ec);
        fs::remove(directory, ec);
    }
};

static int exercise(uint32_t divisor) {
    const auto path = fs::temp_directory_path() / (L"iUWP-BootTouch-" + std::to_wstring(GetCurrentProcessId()) +
                       L"-" + std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(divisor));
    BootTouchTest test(path.c_str(), divisor);
    Requests requests{path, {}};
    try {
        BootTouchTest duplicate(path.c_str(), divisor);
        CHECK(false);
    } catch (const std::runtime_error&) {}

    Display display{4, 2, 1};
    BootPanel panel(display, nullptr, BootPanel::Input::test), worker(display, panel.handle());
    BootPanel::Stamp stamp{13, 23, 1, 42, 0}, shown{};
    Frame frame{};
    frame.width = 4;
    frame.height = 2;
    frame.bgra.resize(32, 255);
    frame.bgra[0] = 0;
    CHECK(worker.setPointerSubscription(13, 23, true));
    CHECK(worker.publish(frame, stamp) && panel.take(test.image, shown));

    constexpr uint64_t check = 100'000'000;
    const uint64_t ms = 1'000'000ull * divisor, guard = 350 * ms;
    uint64_t now = 100'000'000'000;
    std::vector<fs::path> saved;
    auto save = [&](const fs::path& target, const Frame& image, bool exclusive) {
        if (!exclusive || fs::exists(target) || image.bgra != frame.bgra) return;
        requests.files.push_back(target);
        if (std::ofstream(target, std::ios::binary) << image.width << 'x' << image.height)
            saved.push_back(target);
    };
    auto poll = [&](uint64_t delta) { return test.poll(panel, save, now += delta); };
    auto pop = [&] { return worker.popPointer(13, 23); };
    auto sample = [&](uint32_t phase, float x, float y) {
        auto p = pop();
        return p && p->id == 1 && p->phase == phase && p->time_ns == now &&
               p->x == x && std::abs(p->y - y) < .00001f && !pop();
    };

    // Future commands must wait their turn; a snapshot names exactly one request.
    CHECK(requests.add("2.tap.1.2.0.req") && poll(0) && !pop());
    CHECK(requests.add("1.snap.req") && poll(check - 1) && saved.empty());
    CHECK(poll(1) && saved.size() == 1 && saved.back() == path / "1.bmp");
    CHECK(poll(check) && !pop()); // Subscription is still settling.
    CHECK(requests.add("3.snap.req") && poll(guard) && saved.size() == 2 && saved.back() == path / "3.bmp");
    CHECK(requests.add("4.tap.1.2.0.req") && poll(check) && !pop());
    CHECK(requests.add("5.tap.3.4.0.req") && poll(check) && !pop());
    CHECK(requests.add("6.tap.3.2.2.req") && poll(check) && !pop());
    CHECK(requests.add("7.tap.3.2.0.req") && poll(check) && sample(IUWP_POINTER_DOWN, .625f, .25f));
    CHECK(poll(80 * ms - 1) && !pop() && poll(1) && sample(IUWP_POINTER_UP, .625f, .25f));
    CHECK(requests.add("8.tap.3.2.0.req") && poll(guard + 1) && !pop());

    // Redrawn pixels invalidate coordinates, but not a bottom-edge gesture.
    CHECK(requests.add("9.snap.req") && poll(check) && saved.back() == path / "9.bmp");
    frame.bgra[0] = 1;
    CHECK(worker.publish(frame, stamp) && panel.take(test.image, shown));
    CHECK(requests.add("10.tap.9.2.0.req") && poll(check) && !pop());
    CHECK(requests.add("11.up.9.req") && poll(check) && sample(IUWP_POINTER_DOWN, .5f, .995f));
    CHECK(requests.add("12.snap.req"));
    for (unsigned step = 1; step <= 5; ++step) {
        CHECK(poll(240 * ms - 1) && !pop() && saved.size() == 3);
        CHECK(poll(1) && sample(step == 5 ? IUWP_POINTER_UP : IUWP_POINTER_MOVE, .5f, .995f - .107f * step));
    }
    CHECK(requests.add("13.snap.req") && poll(guard + 1) && saved.back() == path / "13.bmp");
    CHECK(requests.add("14.up.13.req") && poll(check) && sample(IUWP_POINTER_DOWN, .5f, .995f));
    CHECK(poll(guard) && sample(IUWP_POINTER_MOVE, .5f, .888f));
    CHECK(poll(guard + 1) && sample(IUWP_POINTER_CANCEL, .5f, .888f));
    CHECK(poll(guard + 1) && !pop());

    // A replacement subscriber inherits neither a saved frame nor a held contact.
    auto reopen = [&] { return worker.setPointerSubscription(13, 23, false) &&
                               worker.setPointerSubscription(13, 23, true) && poll(check); };
    CHECK(requests.add("15.snap.req") && poll(check) && saved.back() == path / "15.bmp");
    CHECK(reopen() && requests.add("16.up.15.req") && poll(guard + 1) && !pop());
    CHECK(requests.add("17.snap.req") && poll(check) && saved.back() == path / "17.bmp");
    CHECK(requests.add("18.up.17.req") && poll(check) && sample(IUWP_POINTER_DOWN, .5f, .995f));
    CHECK(reopen() && poll(guard + 1) && !pop());

    // A new, as yet unread submission races the diagnostic DOWN, even with identical pixels.
    CHECK(requests.add("19.snap.req") && poll(check) && saved.back() == path / "19.bmp");
    CHECK(worker.publish(frame, stamp) && requests.add("20.up.19.req") && poll(check) && !pop());
    CHECK(panel.take(test.image, shown) && poll(guard + 1) && !pop());
    CHECK(requests.add("21.snap.req") && poll(check) && saved.back() == path / "21.bmp");
    CHECK(requests.add("22.up.21.req") && poll(60'000'000'001) && !pop());
    CHECK(requests.add("23.stop.req", "unexpected") && poll(check));
    CHECK(requests.add("24.stop.req") && requests.add("24.snap.req") && poll(check) && saved.back() == path / "21.bmp");
    CHECK(requests.add("25.snap.req") && poll(check) && saved.back() == path / "25.bmp");
    CHECK(requests.add("26.tap.25.0.1.req") && poll(check) && sample(IUWP_POINTER_DOWN, .125f, .75f));
    CHECK(poll(guard + 1) && sample(IUWP_POINTER_CANCEL, .125f, .75f));
    CHECK(requests.add("27.stop.req") && !poll(check));
    return 0;
}

int main() {
    for (auto divisor : {1u, 4u, 64u})
        if (auto result = exercise(divisor)) return result;
    return 0;
}

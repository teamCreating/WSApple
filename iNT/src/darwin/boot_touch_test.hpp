#pragma once
#include "boot_panel.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string_view>

namespace iuwp::system_process {
// Offline virtual digitizer test. No HWND, key events, or application RPCs.
// Requests are empty files in a fresh host-only directory. Only their names
// are read; output names are generated from the supervisor's own counter.
class BootTouchTest {
    std::filesystem::path directory;
    uint32_t next = 1, snapshot = 0, generation = 0;
    uint64_t nextCheck = 0, stableAt = 0, snappedAt = 0, last = 0;
    const uint64_t ms, guard;
    Frame reference;
    struct Contact {
        uint32_t request, step, steps;
        float x, y;
    } contact{};

    static bool number(std::wstring_view& fields, uint32_t& value) {
        auto pos = fields.find(L'.');
        if (!pos || pos > 9) return false;
        value = 0;
        for (auto c : fields.substr(0, pos)) {
            if (c < L'0' || c > L'9') return false;
            value = value * 10 + (c - L'0');
        }
        fields.remove_prefix(pos + 1);
        return true;
    }

    bool start(uint32_t id, std::wstring_view fields, uint64_t now) {
        if (contact.request || !generation || !snapshot || now - snappedAt > 60'000'000'000 ||
            now - stableAt < guard || now - last <= guard || !image.variedBootRGB()) return false;
        const bool up = fields.starts_with(L"up.");
        if (!up && !fields.starts_with(L"tap.")) return false;
        fields.remove_prefix(up ? 3 : 4);
        uint32_t source, x, y;
        if (!number(fields, source) || source != snapshot) return false;
        // The welcome animation can change during an edge swipe. A coordinate
        // tap is stricter: the saved image must still be on the panel.
        if (up && fields == L"req") contact = {id, 0, 5, .5f, .995f};
        else if (!up && number(fields, x) && number(fields, y) && fields == L"req" &&
                 x < image.width && y < image.height && image.bgra == reference.bgra)
            contact = {id, 0, 1, (x + .5f) / image.width, (y + .5f) / image.height};
        else return false;
        snapshot = 0;
        return true;
    }

    void deliver(BootPanel& panel, uint64_t now) {
        auto& c = contact;
        const auto elapsed = now - last;
        if (c.step && elapsed < (c.steps == 1 ? 80 : 240) * ms) return;
        const bool cancel = c.step && elapsed > guard;
        const uint32_t phase = cancel ? IUWP_POINTER_CANCEL : !c.step ? IUWP_POINTER_DOWN :
            c.step == c.steps ? IUWP_POINTER_UP : IUWP_POINTER_MOVE;
        float y = c.y;
        if (c.steps > 1) y += (.46f - .995f) * (float(cancel ? c.step - 1 : c.step) / c.steps);
        bool offered = false;
        const auto count = panel.pumpPointers(generation, [&]() -> std::optional<IuwpPointer> {
            if (std::exchange(offered, true)) return {};
            return IuwpPointer{phase, 1, c.x, y, now};
        }, c.step ? 0 : image.boot.sequence);
        if (!count) {
            if (!c.step) {
                std::fprintf(stderr, "\ntest-hid request=%u rejected=busy-or-stale\n", c.request);
                c = {};
            }
            return;
        }
        std::fprintf(stderr, "\ntest-hid request=%u generation=%u sequence=%u phase=%u\n",
                     c.request, generation, image.boot.sequence, phase);
        last = now;
        if (cancel || ++c.step > c.steps) c = {};
    }

public:
    Frame image;
    BootTouchTest(const wchar_t* path, uint32_t divisor)
        : directory(path), ms(1'000'000ull * divisor), guard(350 * ms) {
        if (!std::filesystem::create_directory(directory))
            throw std::runtime_error("boot touch test requires a new directory");
    }

    template<class Save>
    bool poll(BootPanel& panel, Save save, uint64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now().time_since_epoch()).count()) {
        const auto& stamp = image.boot;
        auto route = panel.pointerSubscription(stamp);
        if (!route) return true; // transient contention, not a withdrawal
        if (*route != generation) {
            generation = *route;
            stableAt = now;
            snapshot = 0;
            contact = {};
        }
        if (contact.request) deliver(panel, now);
        if (now < nextCheck) return true;
        nextCheck = now + 100'000'000;
        auto prefix = std::to_wstring(next) + L".";
        WIN32_FIND_DATAW file{};
        auto search = FindFirstFileW((directory / (prefix + L"*.req")).c_str(), &file);
        if (search == INVALID_HANDLE_VALUE) return true;
        WIN32_FIND_DATAW extra{};
        bool multiple = FindNextFileW(search, &extra);
        FindClose(search);
        auto id = next++;
        std::wstring_view fields(file.cFileName);
        if (!multiple && fields.starts_with(prefix) && !file.nFileSizeHigh && !file.nFileSizeLow &&
            !(file.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) {
            fields.remove_prefix(prefix.size());
            if (fields == L"stop.req") return false;
            if (fields == L"snap.req" && stamp.sequence && !contact.request) {
                save(directory / (prefix + L"bmp"), image, true);
                reference = image;
                snapshot = generation && stamp.epoch ? id : 0;
                snappedAt = now;
                std::fprintf(stderr, "\ntest-panel request=%u pid=%u version=%u token=%u surface=%u "
                    "size=%ux%u sequence=%u epoch=%u generation=%u\n", id, stamp.pid, stamp.version,
                    stamp.token, stamp.surface, image.width, image.height, stamp.sequence, stamp.epoch, generation);
                return true;
            }
            if (start(id, fields, now)) {
                deliver(panel, now);
                return true;
            }
        }
        std::fprintf(stderr, "\ntest-hid request=%u rejected=invalid-or-not-ready\n", id);
        return true;
    }
};
} // namespace iuwp::system_process

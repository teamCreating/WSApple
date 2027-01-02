// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string_view>

namespace iuwp {
// One emulation worker owns the counters. A sample belongs to the interval
// ending at the next marker. Never log raw guest PC values or input data.
struct PhaseProfile {
    std::map<std::string_view, uint64_t> samples;
    static bool requested() {
        const char* value = std::getenv("IUWP_PROFILE_PHASES");
        return value && std::string_view(value) == "1";
    }
    static uint64_t now() {
        using namespace std::chrono;
        return uint64_t(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count());
    }
    static std::string_view marker(std::string_view text) {
        constexpr std::string_view prefix = "iUWPFrame ";
        if (!text.starts_with(prefix) || text.back() != '\n') return {};
        text.remove_prefix(prefix.size());
        text.remove_suffix(1);
        const auto end = text.find(' ');
        if (!end || end == text.npos || text.substr(0, end).find_first_not_of("0123456789") != text.npos)
            return {};
        auto phase = text.substr(end + 1);
        for (std::string_view name : {"loaded", "input", "released", "compose", "layout",
                                      "sample", "paint", "painted", "submit", "submitted", "deferred"})
            if (phase == name) return name;
        return {};
    }
    void sample(std::string_view image) {
        image.remove_prefix(image.rfind('/') + 1);
        if (image.empty() || image.size() > 128 || image.find_first_of(" \t\r\n") != image.npos)
            image = "other";
        ++samples[image];
    }
    void report(std::string_view phase, uint64_t elapsed, uint64_t engine,
                uint64_t translation, uint64_t blocks, uint64_t events) {
        if (phase.empty()) return;
        for (auto& [image, count] : samples) {
            if (!count) continue;
            std::fprintf(stderr, "iNTPhaseSample %.*s %llu\n", int(image.size()), image.data(),
                         (unsigned long long)count);
            count = 0;
        }
        std::fprintf(stderr, "iNTPhase %.*s %llu %llu %llu %llu %llu\n", int(phase.size()), phase.data(),
                     (unsigned long long)elapsed, (unsigned long long)engine,
                     (unsigned long long)translation, (unsigned long long)blocks,
                     (unsigned long long)events);
    }
};
} // namespace iuwp

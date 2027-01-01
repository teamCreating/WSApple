#pragma once
#include <windows.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace iuwp {
// One canonical OSSerializeBinary dictionary in the host-only page. No
// process-local pointers or guest-controlled addresses survive a transfer.
struct IOSurfaceValues {
    struct Unlock {
        LONG& lock;
        ~Unlock() { InterlockedExchange(&lock, 0); }
    };
    LONG lock = 0;
    uint32_t seed = 0, size = 0;
    // An inline get_value reply also carries a 12-byte seed header.
    std::array<uint32_t, (4096 - 12) / 4> words{};
    using Words = std::span<const uint32_t>;
    using Dictionary = std::map<std::string_view, Words>;

    // Single-property arrays contain [value, key]. Bulk updates and the
    // stored representation are dictionaries. Only self-contained leaves
    // can be moved between streams without renumbering object references.
    static bool decode(Words in, Dictionary& dict) {
        if (in.size() < 2 || in[0] != 0xd3) return false;
        const bool pair = in[1] == 0x82000002;
        if (!pair && (in[1] >> 24) != 0x81) return false;
        const auto count = pair ? 1u : in[1] & 0xffffff;
        in = in.subspan(2);
        auto key = [&](std::string_view& name) {
            if (in.empty() || bool(in.front() >> 31) != pair) return false;
            const auto kind = (in.front() >> 24) & 127, n = in.front() & 0xffffff;
            if ((kind != 8 && kind != 9) || n > in.size_bytes() - 4) return false;
            name = {reinterpret_cast<const char*>(in.data() + 1), n};
            if (name.ends_with('\0')) name.remove_suffix(1);
            in = in.subspan(1 + (n + 3) / 4);
            return !name.empty() && name.find('\0') == name.npos;
        };
        for (uint32_t i = 0; i < count; ++i) {
            std::string_view name;
            if (!pair && !key(name)) return false;
            if (in.empty() || bool(in.front() >> 31) != (!pair && i + 1 == count)) return false;
            const auto kind = (in.front() >> 24) & 127, n = in.front() & 0xffffff;
            uint32_t length = 1;
            if (kind == 4 && n && n <= 64) length += 2;
            else if (kind >= 8 && kind <= 10) length += (n + 3) / 4;
            else if (kind != 11 || n > 1) return false;
            if (length > in.size()) return false;
            auto value = in.first(length);
            in = in.subspan(length);
            if (pair && !key(name)) return false;
            dict[name] = value;
        }
        return in.empty();
    }

    bool save(const Dictionary& dict) {
        decltype(words) next{0xd3, 0x81000000u | uint32_t(dict.size())};
        size_t pos = 2;
        size_t remaining = dict.size();
        for (const auto& [name, value] : dict) {
            const auto padded = (name.size() + 4) / 4;
            if (pos + 1 + padded + value.size() > next.size()) return false;
            next[pos++] = 0x08000000u | uint32_t(name.size() + 1);
            std::memcpy(next.data() + pos, name.data(), name.size());
            pos += padded;
            std::memcpy(next.data() + pos, value.data(), value.size_bytes());
            next[pos] &= 0x7fffffffu;
            if (!--remaining) next[pos] |= 0x80000000u;
            pos += value.size();
        }
        words = next;
        size = uint32_t(pos);
        seed = (seed | 1u) + 2;
        return true;
    }
};
} // namespace iuwp

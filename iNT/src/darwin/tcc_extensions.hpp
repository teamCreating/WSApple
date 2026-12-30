#pragma once
#include "../runtime/entropy.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string_view>

namespace iuwp::system_process {
// 24C69 tccd issues a generic extension or a TCC class with "/" as its
// subject. The latter identifies the class, never a filesystem grant.
// No guest or host paths are opened here. Only the guest daemon makes
// consent decisions. Tokens cannot name an app container or a Mach port.
struct TccExtension {
    std::array<char, 128> name{};
    uint32_t type = 0;
    static bool valid(std::string_view name, uint64_t type, std::string_view subject) {
        constexpr std::string_view prefix = "com.apple.tcc.";
        if (!name.starts_with(prefix) || name.size() == prefix.size() || name.size() >= 128 ||
            name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != name.npos)
            return false;
        return (type == 3 && subject.empty()) || (!type && subject == "/");
    }
};

// Protected by the boot memory lock. Never persisted. The opaque token
// crosses processes through the original XPC reply, exactly once.
struct TccTransfers {
    using Token = std::array<char, 65>;
    struct Slot {
        Token token;
        TccExtension grant;
    };
    Slot slots[1024]{};
    static bool generate(Token& token) {
        std::array<uint8_t, 32> bytes{};
        if (!randomBytes(bytes.data(), ULONG(bytes.size()))) return false;
        constexpr char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < bytes.size(); ++i) {
            token[2*i] = hex[bytes[i] >> 4];
            token[2*i+1] = hex[bytes[i] & 15];
        }
        token.back() = 0;
        return true;
    }
    bool issue(const Token& token, std::string_view name, uint64_t type, std::string_view subject) {
        if (!token[0] || !TccExtension::valid(name, type, subject)) return false;
        for (auto& slot : slots) {
            if (slot.token[0]) continue;
            slot.token = token;
            slot.grant.type = uint32_t(type);
            std::copy(name.begin(), name.end(), slot.grant.name.begin());
            return true;
        }
        return false;
    }
    bool take(const Token& token, TccExtension& out) {
        if (!token[0] || token.back()) return false;
        for (auto& slot : slots) {
            if (!slot.token[0] || slot.token != token) continue;
            out = slot.grant;
            slot = {};
            return true;
        }
        return false;
    }
};

// A Process owns the consumed handles. Exit and exec destroy the table.
struct TccHandles {
    uint64_t next = 1;
    std::map<uint64_t, TccExtension> active;
    bool full() const { return active.size() >= 256 || next > INT64_MAX; }
    uint64_t accept(const TccExtension& grant) {
        if (full()) return 0;
        active.emplace(next, grant);
        return next++;
    }
    bool release(uint64_t handle) { return active.erase(handle) != 0; }
};
} // namespace iuwp::system_process

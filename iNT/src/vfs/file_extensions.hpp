#pragma once
#include "../runtime/entropy.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>

namespace iuwp::file_extensions {
// File grants use the Darwin text envelope used by iDroid. Issuing a grant
// does not allocate a shared slot: local ModelIO readers may never redeem it.
inline constexpr size_t maxToken = 2048, maxClass = 128, maxPath = 1024, maxHandles = 256;
using Key = std::array<unsigned char, 32>;
enum class Access { none, read, write };
inline constexpr std::string_view container = "com.apple.sandbox.container";

inline Access classify(std::string_view name) {
    if (name.empty() || name.size() >= maxClass || name.starts_with("com.apple.tcc.") ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != name.npos)
        return Access::none;
    if (name == container || name.ends_with(".read-write") || name.ends_with(".read-write-delete") ||
        name.find(".read-write.") != name.npos) return Access::write;
    if (name.ends_with(".read") || name.ends_with(".read-only") ||
        name.ends_with(".read-metadata") || name.ends_with(".execute")) return Access::read;
    // File-class variants used by individual frameworks.
    if (name.find("write") != name.npos) return Access::write;
    if (name.find("read") != name.npos || name.find("exec") != name.npos) return Access::read;
    return Access::none;
}

struct Grant {
    std::string name, path;
    uint32_t pid = 0;
    uint64_t flags = 0;
};

inline bool valid(const Grant& g) {
    return classify(g.name) != Access::none && g.path.starts_with('/') && g.path.size() < maxPath &&
           g.path.find('\0') == g.path.npos && g.pid <= INT32_MAX;
}

inline bool authenticate(const Key& key, const Grant& g, uint32_t generation, Key& digest) {
    if (!valid(g) || bool(g.pid) != bool(generation)) return false;
    // Length-delimit the authenticated fields independently of the text
    // envelope. Bind targeted grants to the pidversion as well as the PID.
    static constexpr char domain[] = "idroid-sbx-ext-v1";
    std::string bytes(domain, sizeof domain);
    auto put = [&](uint64_t value, unsigned n = 4) {
        for (unsigned i = 0; i < n; ++i) bytes.push_back(char((value >> (8 * i)) & 0xff));
    };
    put(g.pid);
    put(0); // SANDBOX_EXTENSION_TYPE_FILE
    put(g.flags, 8);
    put(g.name.size());
    bytes += g.name;
    put(g.path.size());
    bytes += g.path;
    if (g.pid) put(generation);
    return BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, const_cast<PUCHAR>(key.data()), ULONG(key.size()),
                      reinterpret_cast<PUCHAR>(bytes.data()), ULONG(bytes.size()),
                      digest.data(), ULONG(digest.size())) >= 0;
}

inline bool issue(const Key& key, const Grant& grant, uint32_t generation, std::string& token) {
    Key digest;
    if (!authenticate(key, grant, generation, digest)) return false;
    static constexpr char hex[] = "0123456789abcdef";
    token.clear();
    for (auto c : digest) {
        token += hex[c >> 4];
        token += hex[c & 15];
    }
    char header[80];
    int n = std::snprintf(header, sizeof header, ";00;00000000;00000000;%08x;%016llx;",
                          unsigned(grant.pid), (unsigned long long)grant.flags);
    if (n <= 0 || size_t(n) >= sizeof header) return false;
    token += header;
    token += grant.name;
    token += ";01;0;";
    token += grant.path;
    return token.size() < maxToken;
}

inline bool verify(const Key& key, std::string_view token, uint32_t pid, uint32_t generation, Grant& out) {
    if (token.empty() || token.size() > maxToken) return false;
    if (token.back() == '\0') token.remove_suffix(1);
    if (token.size() >= maxToken || token.find('\0') != token.npos) return false;
    auto field = [&](std::string_view& s) {
        auto end = s.find(';');
        if (end == s.npos) return std::string_view{};
        auto part = s.substr(0, end);
        s.remove_prefix(end + 1);
        return part;
    };
    auto number = [](std::string_view text, auto& value, size_t width) {
        if (text.size() != width) return false;
        const auto end = text.data() + text.size();
        auto r = std::from_chars(text.data(), end, value, 16);
        return r.ec == std::errc{} && r.ptr == end;
    };
    auto mac = field(token);
    Grant g;
    if (mac.size() != 64 || field(token) != "00" || field(token) != "00000000" ||
        field(token) != "00000000" || !number(field(token), g.pid, 8) ||
        !number(field(token), g.flags, 16) || (g.pid && g.pid != pid)) return false;
    g.name = field(token);
    if (field(token) != "01" || field(token) != "0") return false;
    g.path = token; // A semicolon is legal in the last field.
    Key expected;
    if (!authenticate(key, g, g.pid ? generation : 0, expected)) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
        unsigned byte;
        if (!number(mac.substr(i * 2, 2), byte, 2)) return false;
        diff |= byte ^ expected[i];
    }
    if (diff) return false;
    out = std::move(g);
    return true;
}

struct Active {
    std::map<uint64_t, Grant> entries;
    bool allows(std::string_view path, bool write) const {
        for (const auto& [handle, g] : entries) {
            if (g.path.empty()) continue;
            if (write && classify(g.name) != Access::write) continue;
            if (path == g.path || g.path == "/" ||
                (path.starts_with(g.path) && path[g.path.size()] == '/')) return true;
        }
        return false;
    }
};
} // namespace iuwp::file_extensions

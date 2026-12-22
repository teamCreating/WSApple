#pragma once
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace iuwp {
// Decode one little-endian OSSerializeBinary matching dictionary. All text
// views borrow the request. An unsupported valid predicate has no match.
struct IOServiceMatch {
    std::string_view provider, name;
    bool hidServiceSupport = false; // Exact IOService + IOPropertyMatch query.
    bool hidPropertyTable = false;  // Direct io_service_match_property_table_bin.
    bool backlightControl = false;  // IOPropertyMatch with only backlight-control=true.
    bool backlightPropertyTable = false;
};
struct IOPropertyInfo {
    std::string_view key;
    uint32_t kind = 0;
    uint64_t scalar = 0;
};
// Metadata is borrowed and valid only on a successful return. If the caller's
// span cannot hold all the root properties, no partial list is returned.
inline std::optional<IOServiceMatch> ioServiceMatch(std::span<const uint8_t> data,
                                                    std::span<IOPropertyInfo> properties = {}) {
    for (auto& item : properties) item = {};
    auto word = [&] {
        uint32_t value;
        std::memcpy(&value, data.data(), sizeof value);
        data = data.subspan(4);
        return value;
    };
    if (data.size() < 8 || data.size() % 4 || word() != 0xd3) return std::nullopt;
    struct Value {
        uint32_t kind = 0;
        bool isTrue = false, hidProperty = false, backlightProperty = false;
        std::string_view text{};
        uint64_t scalar = 0;
        bool string() const { return kind == 8 || kind == 9; }
    };
    std::vector<Value> objects;
    std::optional<std::string_view> provider, name;
    bool hid = false, backlight = false;
    unsigned count = 0;
    auto parse = [&](auto& self, unsigned depth, bool last, Value& out) -> bool {
        if (depth > 16 || ++count > 2048 || data.size() < 4) return false;
        auto tag = word(), kind = (tag >> 24) & 127, n = tag & 0xffffff;
        if (bool(tag >> 31) != last || (!depth && kind != 1)) return false;
        if (kind == 12) {
            if (n >= objects.size() || !objects[n].kind) return false;
            out = objects[n];
            return true;
        }
        // Number objects in preorder. Publish only completed objects, so a
        // reference cannot point into its own ancestor or trigger expansion.
        auto index = objects.size();
        objects.emplace_back();
        out = {kind, kind == 11 && n == 1};
        if (kind >= 1 && kind <= 3) {
            // The end bit belongs to the last child in its parent, including
            // when that child is itself an empty dictionary, array or set.
            for (uint32_t i = 0; i < n; ++i) {
                Value key, value;
                if (kind == 1 && (!self(self, depth + 1, false, key) || !key.string())) return false;
                if (!self(self, depth + 1, i + 1 == n, value)) return false;
                if (!depth && n <= properties.size())
                    properties[i] = {key.text, value.kind, value.kind == 11 ? uint64_t(value.isTrue) : value.scalar};
                // Both dictionaries must be exact. Never discard additional
                // constraints such as device usage pairs or an IONameMatch.
                if (kind == 1 && n == 1 && key.text == "HIDServiceSupport")
                    out.hidProperty = value.isTrue;
                if (kind == 1 && n == 1 && key.text == "backlight-control")
                    out.backlightProperty = value.isTrue;
                if (!depth && n == 1 && key.text == "IOPropertyMatch")
                    backlight = value.backlightProperty;
                if (!depth && n == 2 && key.text == "IOPropertyMatch")
                    hid = value.hidProperty;
                if (!depth && key.text == "IOProviderClass") {
                    if (provider || !value.string()) return false;
                    provider = value.text;
                }
                if (!depth && key.text == "IONameMatch" && value.string()) {
                    if (name) return false;
                    name = value.text;
                }
            }
        } else if (kind == 4) {
            if (!n || n > 64 || data.size() < 8) return false;
            std::memcpy(&out.scalar, data.data(), sizeof out.scalar);
            data = data.subspan(8);
        } else if (kind >= 8 && kind <= 10) {
            auto padded = (n + 3) & ~3u;
            if (data.size() < padded) return false;
            if (kind != 10) {
                auto s = std::string_view(reinterpret_cast<const char*>(data.data()), n);
                if (kind == 8 && !s.ends_with('\0')) return false;
                if (s.ends_with('\0')) s.remove_suffix(1);
                if (s.find('\0') != s.npos) return false;
                out.text = s;
            }
            data = data.subspan(padded);
        } else if (kind != 11 || n > 1) return false;
        objects[index] = out;
        return true;
    };
    Value root;
    if (!parse(parse, 0, true, root) || !data.empty()) return std::nullopt;
    return IOServiceMatch{provider.value_or(std::string_view{}), name.value_or(std::string_view{}),
                          hid && provider == "IOService", root.hidProperty, backlight, root.backlightProperty};
}
} // namespace iuwp

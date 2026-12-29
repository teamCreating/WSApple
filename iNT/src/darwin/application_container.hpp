#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace iuwp::system_process {

// 24C69 MCM application data metadata uses ASCII, integers and dictionaries
// with consecutive objects in offset-table order. Reject other encodings.
enum class ContainerKind : uint8_t { application = 2, plugin = 4 };
inline bool matchesApplicationContainer(std::span<const uint8_t> plist, std::string_view identifier,
                                        std::string_view bundleUuid = {},
                                        ContainerKind kind = ContainerKind::application) {
    if (kind == ContainerKind::plugin && !bundleUuid.empty()) return false;
    using Bytes = std::span<const uint8_t>;
    using std::size_t;
    auto text = [](Bytes bytes) {
        return std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    };
    auto number = [](Bytes bytes) {
        uint64_t value = 0;
        for (auto byte : bytes) value = (value << 8) | byte;
        return value;
    };
    auto width = [](uint8_t n) { return n == 1 || n == 2 || n == 4 || n == 8; };
    if (identifier.empty() || plist.size() < 42 || plist.size() > 65536 ||
        text(plist.first(8)) != "bplist00") return false;
    const auto trailer = plist.last(32);
    const auto offsets = trailer[6], refs = trailer[7];
    const auto count = number(trailer.subspan(8, 8));
    const auto root = number(trailer.subspan(16, 8));
    const auto table = number(trailer.subspan(24, 8));
    struct Object {
        Bytes payload;
        uint8_t kind;
        bool reached;
    };
    std::array<Object, 256> objects{};
    if (number(trailer.first(6)) || !width(offsets) || !width(refs) ||
        count > objects.size() || root >= count || table <= 8 || table > plist.size() - 32 ||
        plist.size() - 32 - table != count * offsets) return false;

    // Check the entire extent of each object before following any references.
    auto offset = [&](size_t i) { return number(plist.subspan(table + i * offsets, offsets)); };
    if (offset(0) != 8) return false;
    size_t begin = 8;
    for (size_t i = 0; i < count; ++i) {
        auto end = i + 1 == count ? table : offset(i + 1);
        if (end <= begin || end > table) return false;
        uint8_t tag = plist[begin];
        auto body = plist.subspan(begin + 1, end - begin - 1);
        begin = end;
        auto& object = objects[i];
        object.kind = tag & 0xf0;
        uint64_t length = tag & 15;
        if (kind == ContainerKind::plugin && (tag == 0x08 || tag == 0x09)) {
            // MobileNotes carries a boolean SystemOrAnyPersonaExtensionMarker
            // inside MCMMetadataInfo. It is neither a class nor an identity.
            if (!body.empty()) return false;
        } else if (object.kind == 0x10) {
            if (length > 3 || body.size() != (1u << length)) return false;
        } else {
            if (object.kind != 0x50 && object.kind != 0xd0) return false;
            if (length == 15) {
                if (body.empty() || body[0] < 0x10 || body[0] > 0x13) return false;
                size_t n = 1u << (body[0] & 15);
                if (body.size() <= n) return false;
                length = number(body.subspan(1, n));
                body = body.subspan(1 + n);
            }
            if (object.kind == 0x50) {
                if (length != body.size()) return false;
                for (auto byte : body) if (!byte || byte > 127) return false;
            } else if (length > 64 || length * 2 * refs != body.size()) return false;
        }
        object.payload = body;
    }

    // MCM emits a tree of dictionaries. Scalars may be shared, even between
    // levels. Reject cycles, repeated dictionaries and unreferenced objects.
    bool foundIdentifier = false, foundClass = false, foundUuid = false;
    auto visit = [&](auto&& self, size_t index, unsigned depth) -> bool {
        auto& dict = objects[index];
        if (dict.kind != 0xd0 || dict.reached || depth > 8) return false;
        dict.reached = true;
        const size_t pairs = dict.payload.size() / (2 * refs);
        std::array<std::string_view, 64> keys;
        for (size_t i = 0; i < pairs; ++i) {
            auto k = number(dict.payload.subspan(i * refs, refs));
            auto v = number(dict.payload.subspan((pairs + i) * refs, refs));
            if (k >= count || v >= count || objects[k].kind != 0x50) return false;
            objects[k].reached = true;
            auto key = text(objects[k].payload);
            if (key.empty()) return false;
            for (size_t j = 0; j < i; ++j) if (keys[j] == key) return false;
            keys[i] = key;
            auto& value = objects[v];
            if (value.kind == 0xd0) {
                if (!self(self, v, depth + 1)) return false;
            } else value.reached = true;
            if (index != root) continue;
            if (key == "MCMMetadataIdentifier") {
                if (value.kind != 0x50 || text(value.payload) != identifier) return false;
                foundIdentifier = true;
            } else if (key == "MCMMetadataContentClass") {
                if (value.kind != 0x10 || number(value.payload) != (bundleUuid.empty() ? uint8_t(kind) : 1u))
                    return false;
                foundClass = true;
            } else if (!bundleUuid.empty() && key == "MCMMetadataUUID") {
                if (value.kind != 0x50 || text(value.payload) != bundleUuid) return false;
                foundUuid = true;
            }
        }
        return true;
    };
    if (!visit(visit, root, 0) || !foundIdentifier || !foundClass || (!bundleUuid.empty() && !foundUuid))
        return false;
    for (size_t i = 0; i < count; ++i) if (!objects[i].reached) return false;
    return true;
}

} // namespace iuwp::system_process

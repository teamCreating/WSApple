// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "static_trust.hpp"

namespace iuwp::codesign {
// Type and magic are defined in XNU osfmk/kern/cs_blobs.h. A special slot
// hash covers the complete child blob, including magic and length.
enum class SpecialSlot : uint32_t {
    requirements = 2, derEntitlements = 7, launchSelf = 8, launchParent = 9,
    launchResponsible = 10, libraryConstraint = 11
};

// Validate one declaration against its directory, independently of whether
// the executable pages or the signer have been authenticated.
inline std::optional<Bytes> specialBlob(Bytes blob, Bytes directory, SpecialSlot slot) {
    constexpr size_t digestBytes = 32;
    const auto type = uint32_t(slot);
    // directory() checked the child ranges. Check the hash table separately
    // for callers inspecting only the current application's own declarations.
    if (directory.size() < 44 || directory[36] != digestBytes || directory[37] != 2) return {};
    auto count = be32(blob.data() + 8);
    const auto hashes = be32(directory.data() + 16);
    const auto special = be32(directory.data() + 24);
    auto magic = slot == SpecialSlot::requirements ? 0xfade0c01u :
        slot == SpecialSlot::derEntitlements ? 0xfade7172u : 0xfade8181u;

    if (hashes < 44 || hashes > directory.size() || special > (hashes - 44) / digestBytes) return {};

    // A duplicate requested slot is ambiguous even if one digest matches.
    Bytes child;
    for (uint32_t i = 0; i < count; ++i) {
        auto entry = blob.data() + 12 + i * 8;
        if (be32(entry) != type) continue;
        auto start = be32(entry + 4);
        if (!child.empty() || be32(blob.data() + start) != magic) return {};
        child = blob.subspan(start, be32(blob.data() + start + 4));
    }

    if (type > special)
        return child.empty() ? std::optional<Bytes>(Bytes{}) : std::nullopt;
    auto expected = directory.subspan(hashes - size_t(type) * digestBytes, digestBytes);
    if (child.empty())
        return std::ranges::all_of(expected, [](uint8_t b) { return b == 0; }) ?
            std::optional<Bytes>(Bytes{}) : std::nullopt;
    std::array<uint8_t, digestBytes> actual{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(child.data()),
                   ULONG(child.size()), actual.data(), ULONG(actual.size())) < 0 ||
        std::memcmp(actual.data(), expected.data(), digestBytes)) return {};
    if (child.size() <= 8) return {};
    return child;
}

inline std::optional<Bytes> verifiedSpecialBlob(const VerifiedCodeDirectory& code, SpecialSlot slot) {
    return specialBlob(code.superblob, code.directory, slot);
}

// An application can inspect its own manifest. These bytes are not a
// verified identity and must never participate in a trust or access decision.
inline Bytes applicationDeclarations(Bytes image) {
    auto sig = signature(image);
    if (!sig) return {};
    auto blob = image.subspan(sig->dataoff, sig->datasize);
    return specialBlob(blob, directory(blob), SpecialSlot::derEntitlements).value_or(Bytes{});
}

inline std::optional<Bytes> verifiedSpecialSlot(const VerifiedCodeDirectory& code, SpecialSlot slot) {
    auto blob = verifiedSpecialBlob(code, slot);
    if (!blob || blob->empty()) return blob;
    return blob->subspan(8);
}

inline std::optional<Bytes> coreEntitlementsDictionary(Bytes input) {
    auto wrapper = derField(input, 0x70);
    if (!wrapper || !input.empty()) return {};
    auto version = derField(*wrapper, 0x02);
    if (!version || version->size() != 1 || (*version)[0] != 1) return {};
    auto dictionary = derField(*wrapper, 0xb0);
    if (!dictionary || !wrapper->empty()) return {};
    return dictionary;
}

inline bool derKeyIs(Bytes key, std::string_view name) {
    return key.size() == name.size() && std::memcmp(key.data(), name.data(), name.size()) == 0;
}

template<size_t N>
inline std::array<bool, N> booleanEntitlementsFromBlob(std::optional<Bytes> blob,
                                                       const std::array<std::string_view, N>& names) {
    std::array<bool, N> result{};
    if (!blob || blob->size() <= 8) return result;
    auto dictionary = coreEntitlementsDictionary(blob->subspan(8));
    if (!dictionary) return result;
    // 0 = unset, 1 = false, 2 = true, 3 = duplicate/invalid (per key).
    std::array<uint8_t, N> states{};
    while (!dictionary->empty()) {
        auto pair = derField(*dictionary, 0x30);
        if (!pair) return {};
        auto key = derField(*pair, 0x0c);
        auto entry = derValue(*pair);
        if (!key || !entry || !pair->empty()) return {};
        for (size_t i = 0; i < N; ++i) {
            if (!derKeyIs(*key, names[i])) continue;
            if (states[i] || entry->tag != 1 || entry->bytes.size() != 1 ||
                (entry->bytes[0] != 0 && entry->bytes[0] != 0xff)) {
                states[i] = 3;
            } else {
                states[i] = entry->bytes[0] ? 2 : 1;
            }
            break;
        }
    }
    for (size_t i = 0; i < N; ++i) result[i] = states[i] == 2;
    return result;
}

inline bool verifiedBooleanEntitlement(const VerifiedCodeDirectory& code, std::string_view name) {
    auto blob = verifiedSpecialBlob(code, SpecialSlot::derEntitlements);
    const std::array<std::string_view, 1> names{name};
    return booleanEntitlementsFromBlob(blob, names)[0];
}

struct FileSandboxEntitlements {
    bool manager = false, bypass = false;
    std::vector<std::string> read, write;
};

// The caller supplies the running image's verified slot 7 with its blob
// header. Reject ambiguous rights without retaining earlier grants.
inline FileSandboxEntitlements fileSandboxEntitlements(Bytes blob) {
    if (blob.size() <= 8 || be32(blob.data()) != 0xfade7172u || be32(blob.data() + 4) != blob.size())
        return {};
    auto dictionary = coreEntitlementsDictionary(blob.subspan(8));
    if (!dictionary) return {};
    constexpr std::array<std::string_view, 6> names{
        "com.apple.private.security.container-manager",
        "com.apple.private.sandbox.container-manager",
        "com.apple.private.security.no-sandbox",
        "com.apple.private.security.storage.AppDataContainers",
        "com.apple.security.temporary-exception.files.absolute-path.read-only",
        "com.apple.security.temporary-exception.files.absolute-path.read-write",
    };
    std::array<bool, names.size()> seen{};
    FileSandboxEntitlements result;
    while (!dictionary->empty()) {
        auto pair = derField(*dictionary, 0x30);
        if (!pair) return {};
        auto key = derField(*pair, 0x0c);
        auto value = derValue(*pair);
        if (!key || key->empty() || !value || !pair->empty()) return {};
        auto match = std::ranges::find_if(names, [&](auto name) { return derKeyIs(*key, name); });
        if (match == names.end()) continue;
        auto index = size_t(match - names.begin());
        if (seen[index]) return {};
        seen[index] = true;
        if (index < 4) {
            if (value->tag != 1 || value->bytes.size() != 1) return {};
            if (!value->bytes[0]) continue;
            if (value->bytes[0] != 0xff) return {};
            if (index < 2) result.manager = true;
            result.bypass = true;
            continue;
        }
        if (value->tag != 0x30) return {};
        auto& paths = index == 4 ? result.read : result.write;
        while (!value->bytes.empty()) {
            auto item = derField(value->bytes, 0x0c);
            if (!item || item->empty() || item->front() != '/' || item->size() > INT_MAX) return {};
            std::string_view path(reinterpret_cast<const char*>(item->data()), item->size());
            if (path.find('\0') != path.npos ||
                !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(), int(path.size()), nullptr, 0))
                return {};
            paths.emplace_back(path);
        }
    }
    return result;
}

inline std::optional<Bytes> constraintField(Bytes& entries, std::string_view name, uint8_t tag) {
    auto pair = derField(entries, 0x30);
    if (!pair) return {};
    auto key = derField(*pair, 0x0c);
    if (!key || !derKeyIs(*key, name)) return {};
    auto value = derField(*pair, tag);
    if (!value || !pair->empty()) return {};
    return value;
}

inline bool constraintByte(Bytes& entries, std::string_view name, uint8_t tag, uint8_t expected) {
    auto value = constraintField(entries, name, tag);
    return value && value->size() == 1 && value->front() == expected;
}

// LWCR v1. Consume the entire dictionary so extra facts, duplicate keys,
// or a different constraint language version remain unsupported.
inline bool requiresParentFact(Bytes input, std::string_view fact) {
    auto dictionary = coreEntitlementsDictionary(input);
    if (!dictionary || !constraintByte(*dictionary, "ccat", 0x02, 0) ||
        !constraintByte(*dictionary, "comp", 0x02, 1)) return false;
    auto requirements = constraintField(*dictionary, "reqs", 0xb0);
    return requirements && constraintByte(*requirements, fact, 0x01, 0xff) &&
        requirements->empty() && constraintByte(*dictionary, "vers", 0x02, 1) && dictionary->empty();
}
inline bool requiresKernelParent(Bytes input) { return requiresParentFact(input, "is-kernel-proc"); }
inline bool requiresInitParent(Bytes input) { return requiresParentFact(input, "is-init-proc"); }

// The launchd spawn constraint is an assertion about the selected file.
// Only a single signing identifier is supported. Reject extra predicates,
// noncanonical encodings and partially consumed dictionaries.
inline std::optional<Bytes> spawnSigningIdentifier(Bytes input) {
    auto dictionary = coreEntitlementsDictionary(input);
    if (!dictionary || !constraintByte(*dictionary, "ccat", 0x02, 0) ||
        !constraintByte(*dictionary, "comp", 0x02, 1)) return {};
    auto requirements = constraintField(*dictionary, "reqs", 0xb0);
    if (!requirements || !constraintByte(*dictionary, "vers", 0x02, 1) || !dictionary->empty()) return {};
    auto id = constraintField(*requirements, "signing-identifier", 0x0c);
    if (!id || id->empty() || id->size() > 255 || !requirements->empty()) return {};
    for (auto c : *id)
        if (!(c >= 'A' && c <= 'Z') && !(c >= 'a' && c <= 'z') &&
            !(c >= '0' && c <= '9') && c != '.' && c != '-') return {};
    return id;
}

inline bool requiresSystemServiceFromInit(Bytes input) {
    auto dictionary = coreEntitlementsDictionary(input);
    return dictionary && constraintByte(*dictionary, "ccat", 0x02, 1) &&
        constraintByte(*dictionary, "comp", 0x02, 1) &&
        constraintByte(*dictionary, "vers", 0x02, 1) && dictionary->empty();
}

inline constexpr std::string_view panicCrashEntitlement = "com.apple.private.spawn-panic-crash-behavior";
}

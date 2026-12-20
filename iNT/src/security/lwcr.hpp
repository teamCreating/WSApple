// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "boot_policy.hpp"

namespace iuwp::codesign {
// Parse only the CE DER emitted by xpc_peer_requirement_create_entitlement_exists.
// The returned key borrows input. It carries no evidence of a process's rights.
inline std::optional<Bytes> lwcrEntitlementExistsKey(Bytes input) {
    if (input.empty() || input.size() > 0x4000) return {};
    auto fields = coreEntitlementsDictionary(input);
    if (!fields || !constraintByte(*fields, "ccat", 0x02, 0) ||
        !constraintByte(*fields, "comp", 0x02, 1)) return {};
    auto reqs = constraintField(*fields, "reqs", 0xb0);
    if (!reqs || !constraintByte(*fields, "vers", 0x02, 1) || !fields->empty()) return {};
    auto entitlements = constraintField(*reqs, "entitlements", 0xb0);
    if (!entitlements || !reqs->empty()) return {};
    auto query = constraintField(*entitlements, "$query", 0x30);
    if (!query || !entitlements->empty()) return {};
    auto item = derField(*query, 0x30);
    if (!item || !query->empty()) return {};
    auto opcode = derField(*item, 0x02);
    if (!opcode || opcode->size() != 1 || opcode->front() != 1) return {};
    auto key = derField(*item, 0x0c);
    if (!key || key->empty() || !item->empty()) return {};
    // Only ordinary ASCII key names are supported. Never truncate or normalize.
    for (uint8_t c : *key) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') continue;
        return {};
    }
    return key;
}

// Consume only the boot verifier's complete, authenticated DER special
// slot. No entitlement values from a caller's request establish identity.
enum class ConstraintResult : uint32_t { match = 0, noMatch = 1, invalid = 5 };
inline ConstraintResult matchEntitlementExists(Bytes blob, Bytes key) {
    using enum ConstraintResult;
    if (key.empty()) return invalid;
    if (blob.empty()) return noMatch;
    if (blob.size() <= 8 || be32(blob.data()) != 0xfade7172 || be32(blob.data() + 4) != blob.size())
        return invalid;
    auto dictionary = coreEntitlementsDictionary(blob.subspan(8));
    if (!dictionary) return invalid;
    bool found = false;
    while (!dictionary->empty()) {
        auto pair = derField(*dictionary, 0x30);
        if (!pair) return invalid;
        auto name = derField(*pair, 0x0c);
        auto value = derValue(*pair);
        if (!name || name->empty() || !value || !pair->empty()) return invalid;
        if (!std::ranges::equal(*name, key)) continue;
        // Restrict positive results to canonical true boolean grants.
        // Other value types have no evaluator in this boot profile.
        if (found || value->tag != 1 || value->bytes.size() != 1 || value->bytes[0] != 0xff) return invalid;
        found = true;
    }
    return found ? match : noMatch;
}
}

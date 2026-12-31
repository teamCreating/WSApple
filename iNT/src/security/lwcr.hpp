// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "boot_policy.hpp"

namespace iuwp::codesign {
// All keys borrow the request. The caller still has to supply a verified
// entitlement blob for the exact audit token being tested.
struct EntitlementRequirement {
    std::vector<Bytes> keys;
    bool compareTrue = false;
};

inline std::optional<Bytes> entitlementQueryKey(Bytes requirements, bool compareTrue) {
    auto entitlements = constraintField(requirements, "entitlements", 0xb0);
    if (!entitlements || !requirements.empty()) return {};
    auto query = constraintField(*entitlements, "$query", 0x30);
    if (!query || !entitlements->empty()) return {};
    auto item = derField(*query, 0x30);
    if (!item) return {};
    if (compareTrue) {
        // CE dictionary lookup followed by the canonical boolean-true test.
        auto test = derField(*query, 0x30);
        if (!test) return {};
        auto operation = derField(*test, 0x02);
        auto expected = derField(*test, 0x01);
        if (!operation || operation->size() != 1 || operation->front() != 5 ||
            !expected || expected->size() != 1 || expected->front() != 0xff || !test->empty()) return {};
    }
    if (!query->empty()) return {};
    auto opcode = derField(*item, 0x02);
    if (!opcode || opcode->size() != 1 || opcode->front() != 1) return {};
    auto key = derField(*item, 0x0c);
    if (!key || key->empty() || !item->empty()) return {};
    for (uint8_t c : *key) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') continue;
        return {};
    }
    return key;
}

inline std::optional<EntitlementRequirement> entitlementRequirement(Bytes input) {
    if (input.empty() || input.size() > 0x4000) return {};
    auto fields = coreEntitlementsDictionary(input);
    if (!fields || !constraintByte(*fields, "ccat", 0x02, 0) ||
        !constraintByte(*fields, "comp", 0x02, 1)) return {};
    auto reqs = constraintField(*fields, "reqs", 0xb0);
    if (!reqs || !constraintByte(*fields, "vers", 0x02, 1) || !fields->empty()) return {};
    if (auto key = entitlementQueryKey(*reqs, false)) return EntitlementRequirement{{*key}, false};
    // Accept a single $or or a flat $or-array of complete boolean queries.
    // Reject unknown clauses even when another branch could match.
    auto single = *reqs;
    auto array = constraintField(*reqs, "$or-array", 0x30);
    if (array && !reqs->empty()) return {};
    auto entries = array.value_or(single);
    EntitlementRequirement result{{}, true};
    if (entries.empty()) return {};
    while (!entries.empty()) {
        auto branch = constraintField(entries, "$or", 0xb0);
        if (!branch || (!array && !entries.empty())) return {};
        auto key = entitlementQueryKey(*branch, true);
        if (!key || std::ranges::any_of(result.keys, [&](Bytes other) { return std::ranges::equal(other, *key); }))
            return {};
        result.keys.push_back(*key);
    }
    return result;
}

// Consume only the boot verifier's complete, authenticated DER special
// slot. No entitlement values from a caller's request establish identity.
enum class ConstraintResult : uint32_t { match = 0, noMatch = 1, invalid = 5 };
inline ConstraintResult matchEntitlements(Bytes blob, const EntitlementRequirement& requirement) {
    using enum ConstraintResult;
    if (requirement.keys.empty()) return invalid;
    if (blob.empty()) return noMatch;
    if (blob.size() <= 8 || be32(blob.data()) != 0xfade7172 || be32(blob.data() + 4) != blob.size())
        return invalid;
    auto dictionary = coreEntitlementsDictionary(blob.subspan(8));
    if (!dictionary) return invalid;
    bool found = false;
    std::vector<bool> seen(requirement.keys.size());
    while (!dictionary->empty()) {
        auto pair = derField(*dictionary, 0x30);
        if (!pair) return invalid;
        auto name = derField(*pair, 0x0c);
        auto value = derValue(*pair);
        if (!name || name->empty() || !value || !pair->empty()) return invalid;
        for (size_t i = 0; i < requirement.keys.size(); ++i) {
            if (!std::ranges::equal(*name, requirement.keys[i])) continue;
            if (seen[i] || value->tag != 1 || value->bytes.size() != 1) return invalid;
            seen[i] = true;
            if (value->bytes[0] == 0xff) found = true;
            else if (!requirement.compareTrue || value->bytes[0] != 0) return invalid;
        }
    }
    return found ? match : noMatch;
}
}

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "service_policy.hpp"

namespace iuwp::system_process {
// 24C69 has already decoded the original cache and retained its private
// LaunchDaemons dictionary here. It has not yet published it to the domains.
// Use launchd's existing libxpc imports. Never edit a cache page, instruction,
// XPC object layout, or a guest-supplied executable address.
class LaunchdRegistration {
    using Rule = RegistrationRule;
    enum class Stage { job, label, services, preflight, erase, verify, done };
    Stage stage = Stage::job;
    struct Key { uint64_t dictionary; std::string_view name; };
    std::vector<Key> edits;
    std::span<const Rule> rules;
    uint64_t jobs, job = 0;
    size_t cursor = 0;
    void nextJob() {
        if (++cursor == rules.size()) {
            cursor = 0;
            stage = Stage::preflight;
        } else stage = Stage::job;
    }
public:
    static constexpr uint64_t site = 0x1c154;
    // xpc_dictionary_get_value("LaunchDaemons"), type check, xpc_retain.
    static constexpr std::array<uint32_t, 12> sequence{
        0x94010b1c, 0xaa0003f4, 0xb4000140, 0xaa1403e0, 0x94010b58, 0xeb18001f,
        0x54000060, 0xd2800014, 0x14000004, 0xaa1403e0, 0x94010b86, 0xaa0003f4};
    enum Function : uint32_t {
        getDictionary = 0x5ed38, getString = 0x5ed68, getValue = 0x5ed98, setValue = 0x5ee48
    };
    template<class Read>
    static bool matchesImage(uint64_t base, Read read) {
        if (!base || base > UINT64_MAX - 0x87000) return false;
        std::array<uint32_t, sequence.size()> actual{};
        if (!read(base + site + 4 - sizeof actual, actual.data(), sizeof actual) || actual != sequence)
            return false;
        // Match the four 24C69 import stubs as well as their call site.
        auto stub = [&](Function function, uint32_t slot) {
            const std::array<uint32_t, 4> expected{0x90000131, slot, 0xf9400230, 0xd71f0a11};
            std::array<uint32_t, 4> code{};
            return read(base + function, code.data(), sizeof code) && code == expected;
        };
        return stub(getDictionary, 0x912f0231) && stub(getString, 0x912f6231) &&
               stub(getValue, 0x912fc231) && stub(setValue, 0x91312231);
    }
    struct Call { Function function; uint64_t dictionary; std::string_view key; };
    unsigned removed = 0, deviceTree = 0, seymour = 0;
    LaunchdRegistration(std::span<const Rule> plan, uint64_t dictionary) : rules(plan), jobs(dictionary) {
        if (rules.empty() || !jobs) throw std::runtime_error("missing launchd registration input");
        edits.reserve(plan.size());
    }
    bool done() const { return stage == Stage::done; }
    size_t deletions() const { return edits.size(); }
    Call call() const {
        switch (stage) {
        case Stage::job: return {getDictionary, jobs, rules[cursor].key};
        case Stage::label: return {getString, job, "Label"};
        case Stage::services: return {getDictionary, job, "MachServices"};
        case Stage::preflight: case Stage::erase: case Stage::verify:
            return {stage == Stage::erase ? setValue : getValue, edits[cursor].dictionary, edits[cursor].name};
        default: throw std::runtime_error("registration already complete");
        }
    }

    // Resolve all paths, labels and keys before the first deletion. A mismatch
    // here can safely keep the original dictionary and use the spawn policy.
    template<class Match>
    bool complete(uint64_t value, Match matches) {
        switch (stage) {
        case Stage::job:
            if (!value) return false;
            job = value;
            stage = Stage::label;
            break;
        case Stage::label: {
            const auto& rule = rules[cursor];
            if (!value || !matches(value, rule.label)) return false;
            if (rule.mask & Rule::drop) {
                edits.push_back({jobs, rule.key});
                ++removed;
            }
            if (rule.mask & Rule::run) edits.push_back({job, "RunAtLoad"});
            if (rule.mask & Rule::keep) edits.push_back({job, "KeepAlive"});
            if (rule.mask & Rule::events) edits.push_back({job, "LaunchEvents"});
            if (rule.mask & Rule::deviceTree) {
                edits.push_back({job, "_LimitLoadToDeviceTree"});
                ++deviceTree;
            }
            if (rule.mask & Rule::seymour) stage = Stage::services;
            else nextJob();
            break;
        }
        case Stage::services:
            if (!value) return false;
            edits.push_back({value, "com.apple.aps.seymour"});
            ++seymour;
            nextJob();
            break;
        case Stage::preflight:
            if (!value) return false;
            if (++cursor == edits.size()) {
                stage = Stage::erase;
                cursor = 0;
            }
            break;
        case Stage::erase:
            stage = Stage::verify;
            break;
        case Stage::verify:
            // Do not publish a partially applied registry.
            if (value) throw std::runtime_error("launchd registration deletion failed");
            stage = ++cursor == edits.size() ? Stage::done : Stage::erase;
            break;
        default: throw std::runtime_error("unexpected registration reply");
        }
        return true;
    }
};
}

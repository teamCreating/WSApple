// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace iuwp::system_process {
// Match the bounded volume marker checked by phase5a.configure_services.
// A custom service policy alone does not identify an iDroid volume.
inline bool idroidVolume(const std::filesystem::path& data) {
    if (data.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code error;
    auto marker = fs::canonical(data / "iUWP" / "ios-service-profile", error);
    if (error || !fs::is_regular_file(marker, error)) return false;
    auto relative = marker.lexically_relative(data);
    if (relative.empty() || *relative.begin() == "..") return false;
    std::ifstream file(marker, std::ios::binary);
    char bytes[33];
    file.read(bytes, sizeof bytes);
    if (!file.eof() || file.bad()) return false;
    std::string_view value(bytes, size_t(file.gcount()));
    constexpr auto whitespace = " \r\n\t\v\f";
    auto first = value.find_first_not_of(whitespace);
    return first != value.npos &&
           value.substr(first, value.find_last_not_of(whitespace) - first + 1) == "idroid";
}

// launchd queues its console notices asynchronously. Read the pending job
// while PID 1 is in posix_spawn, before the guest receives a child PID.
// These private offsets apply only to this exact 24C69 executable.
class LaunchdActivations {
    static constexpr std::array<uint8_t, 16> uuid24C69{
        0xed, 0x03, 0xd2, 0x31, 0xc4, 0x7d, 0x3f, 0x71,
        0xbe, 0xc8, 0xd9, 0xa7, 0xd8, 0xa6, 0xe2, 0xbc};
    static constexpr uint64_t pending = 0x86130, links = 0x18, status = 0x4a8, name = 0x5a0;
    uint64_t head = 0;
public:
    // Indices in the 24C69 launch reason table at __TEXT + 0x7ee90.
    enum class Reason : uint32_t { unknown = 0, speculative = 4, semaphore = 6, xpcEvent = 8 };

    LaunchdActivations(const std::array<uint8_t, 16>& uuid, uint64_t header) {
        if (uuid == uuid24C69 && header && header <= UINT64_MAX - pending - 8)
            head = header + pending;
    }
    bool supported() const { return head != 0; }

    template<class Read>
    Reason lookup(std::string_view label, Read read) const {
        // LIST_INSERT_HEAD at +0x25a20, LIST_REMOVE at +0x23658. Several
        // dispatch queues can have requests in flight. Never assume head
        // belongs to the current syscall, or reuse a previous observation.
        uint64_t slot = head, job = 0;
        if (!slot || label.empty() || label.size() > 255 || !read(slot, &job, sizeof job))
            return Reason::unknown;
        Reason result = Reason::unknown;
        for (unsigned count = 0; job; ++count) {
            struct { uint64_t next, previous; } link;
            struct { uint32_t pid, reason; } state;
            char text[256];
            if (count >= 1024 || (job & 7) || job > UINT64_MAX - name - sizeof text ||
                !read(job + links, &link, sizeof link) || link.previous != slot ||
                !read(job + status, &state, sizeof state)) return Reason::unknown;
            if (!state.pid) {
                if (!read(job + name, text, label.size() + 1)) return Reason::unknown;
                if (!text[label.size()] && !std::memcmp(text, label.data(), label.size())) {
                    if (result != Reason::unknown || !state.reason || state.reason >= 17)
                        return Reason::unknown;
                    result = Reason(state.reason);
                }
            }
            slot = job + links;
            job = link.next;
        }
        return result;
    }
};

// Dictionary keys are lookups, never file paths to open. Only the named
// deletions are representable. There is no replacement job or payload.
struct RegistrationRule {
    enum : unsigned { drop = 1, run = 2, keep = 4, events = 8, deviceTree = 16, seymour = 32 };
    unsigned mask;
    std::string label, key;
};

class ServicePolicy {
    static constexpr unsigned remove = 1, speculative = 2, semaphore = 4, event = 8;
    using Jobs = std::map<std::string, unsigned, std::less<>>;
    LaunchdActivations activations;
    Jobs jobs;
    std::map<std::string, Jobs::iterator, std::less<>> direct;
    std::vector<RegistrationRule> registration;
    bool registered = false;

    void addRule(unsigned mask, const std::string& label, const std::string& key) {
        using R = RegistrationRule;
        const auto job = jobs.find(label);
        constexpr std::string_view prefix = "/System/Library/";
        const auto split = key.rfind('/');
        if (!mask || mask > 62 || ((mask & R::drop) && mask != R::drop) ||
            job == jobs.end() || ((mask & 15) & ~job->second) ||
            !key.starts_with(prefix) || key.size() > 511 || !key.ends_with(".plist") ||
            split <= prefix.size() || split + 7 >= key.size() ||
            key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", prefix.size()) != split ||
            key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+._-", split + 1) != key.npos ||
            (!registration.empty() && registration.back().key >= key) ||
            ((mask & R::deviceTree) && (label != "com.apple.spaceattributiond" ||
                key != "/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist")) ||
            ((mask & R::seymour) && (label != "com.apple.fitcore" ||
                key != "/System/Library/LaunchDaemons/com.apple.fitcore.plist")))
            throw std::runtime_error("invalid iPhone registration rule");
        registration.push_back({mask, label, key});
    }

    void parse(std::istream& in) {
        std::string line;
        if (!std::getline(in, line) || (line != "iNT-iPhone-1" && line != "iNT-iPhone-2"))
            throw std::runtime_error("invalid iPhone service policy header");
        const bool v2 = line == "iNT-iPhone-2";
        unsigned count = 0;
        while (std::getline(in, line)) {
            constexpr std::string_view marker = "@registration\t";
            if (v2 && !count && line.starts_with(marker)) {
                auto [end, error] = std::from_chars(line.data() + marker.size(), line.data() + line.size(), count);
                if (error != std::errc{} || end != line.data() + line.size() || !count || count > 8192)
                    throw std::runtime_error("invalid iPhone registration count");
                continue;
            }
            const auto first = line.find('\t');
            const auto last = line.rfind('\t');
            if (first == last || line.size() > 4355 || (count ? registration.size() >= count : jobs.size() >= 8192) ||
                line.find('\t', first + 1) != last || line.find_first_of("\r\0", 0, 2) != line.npos)
                throw std::runtime_error("invalid iPhone service record");
            unsigned flags = 0;
            auto [end, error] = std::from_chars(line.data(), line.data() + first, flags);
            const auto label = line.substr(first + 1, last - first - 1);
            const auto path = line.substr(last + 1);
            if (error != std::errc{} || end != line.data() + first || label.empty() || label.size() > 255 ||
                label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+._-") != label.npos ||
                (!path.empty() && !path.starts_with('/')))
                throw std::runtime_error("invalid iPhone service flags or identity");
            if (count) {
                addRule(flags, label, path);
                continue;
            }
            if (flags > 14 || ((flags & remove) && flags != remove))
                throw std::runtime_error("invalid iPhone activation flags");
            auto [job, added] = jobs.emplace(label, flags);
            if (!added) throw std::runtime_error("duplicate iPhone service label");
            if (path.empty() || path == "/usr/libexec/xpcproxy") continue;
            // Multiple distinct labels may share a binary. Require a label
            // for those jobs, even when only one of them has restrictions.
            auto [entry, unique] = direct.emplace(path, job);
            if (!unique) entry->second = jobs.end();
        }
        if (!in.eof() || jobs.empty() || (v2 && (!count || registration.size() != count)))
            throw std::runtime_error("incomplete iPhone service policy");
    }
public:
    ServicePolicy(std::istream& in, LaunchdActivations source) : activations(source) { parse(in); }
    ServicePolicy(const std::filesystem::path& file, LaunchdActivations source) : activations(source) {
        if (!std::filesystem::is_regular_file(file) || std::filesystem::file_size(file) > (4u << 20))
            throw std::runtime_error("invalid iPhone service policy file");
        std::ifstream in(file, std::ios::binary);
        parse(in);
    }
    ServicePolicy(const ServicePolicy&) = delete;
    ServicePolicy& operator=(const ServicePolicy&) = delete;
    bool supportsActivations() const { return activations.supported(); }
    std::span<const RegistrationRule> rules() const { return registration; }
    void registrationComplete() {
        registered = true;
        std::vector<RegistrationRule>().swap(registration);
    }

    struct Decision {
        std::string_view label{};
        bool removed = false;
        unsigned deferred = 0;
        bool unresolved = false;
        bool demand = false;
    };
    template<class Read, class Pending>
    Decision check(std::string_view file, std::span<const std::string> args,
                   std::span<const std::string> env, Read read, Pending pending) const {
        auto it = jobs.end();
        if (file == "/usr/libexec/xpcproxy" && args.size() > 1) it = jobs.find(args[1]);
        if (it == jobs.end()) {
            constexpr std::string_view key = "XPC_SERVICE_NAME=";
            for (std::string_view pair : env) {
                if (pair.starts_with(key)) {
                    it = jobs.find(pair.substr(key.size()));
                    break;
                }
            }
        }
        if (it == jobs.end()) {
            auto found = direct.find(file);
            if (found != direct.end()) it = found->second;
        }
        if (it == jobs.end()) return {};
        const auto flags = it->second;
        if (!flags || (flags & remove) || registered) return {it->first, bool(flags & remove)};
        using Reason = LaunchdActivations::Reason;
        const auto reason = activations.lookup(it->first, read);
        const auto trigger = reason == Reason::speculative ? speculative :
                             reason == Reason::semaphore ? semaphore : reason == Reason::xpcEvent ? event : 0;
        // Legacy policy or unmatched registration. A retry may retain the
        // original reason even after a Mach client is blocked.
        const bool demand = (flags & trigger) && pending();
        return {it->first, false, demand ? 0u : flags & trigger, reason == Reason::unknown, demand};
    }
};
}

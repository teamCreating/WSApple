// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace iuwp::system_process {
// This policy can only decline a launchd spawn. It is not a source of guest
// executable paths, credentials, Mach rights or signing information.
class ServicePolicy {
    static constexpr unsigned remove = 1, speculative = 2, semaphore = 4, event = 8;
    struct Job {
        unsigned flags, reason = 0;
        uint64_t observed = 0;
    };
    using Jobs = std::map<std::string, Job, std::less<>>;
    Jobs jobs;
    std::map<std::string, Jobs::iterator, std::less<>> direct;

    void parse(std::istream& in) {
        std::string line;
        if (!std::getline(in, line) || line != "iNT-iPhone-1")
            throw std::runtime_error("invalid iPhone service policy header");
        while (std::getline(in, line)) {
            const auto first = line.find('\t');
            const auto last = line.rfind('\t');
            if (first == last || line.size() > 4355 || jobs.size() >= 8192 ||
                line.find('\t', first + 1) != last || line.find_first_of("\r\0", 0, 2) != line.npos)
                throw std::runtime_error("invalid iPhone service record");
            unsigned flags = 0;
            auto [end, error] = std::from_chars(line.data(), line.data() + first, flags);
            const auto label = line.substr(first + 1, last - first - 1);
            const auto path = line.substr(last + 1);
            if (error != std::errc{} || end != line.data() + first || flags > 14 ||
                ((flags & remove) && flags != remove) || label.empty() || label.size() > 255 ||
                label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+._-") != label.npos ||
                (!path.empty() && !path.starts_with('/')))
                throw std::runtime_error("invalid iPhone service flags or identity");
            auto [job, added] = jobs.emplace(label, Job{flags});
            if (!added) throw std::runtime_error("duplicate iPhone service label");
            if (path.empty() || path == "/usr/libexec/xpcproxy") continue;
            // Multiple distinct labels may share a binary. Require a label
            // for those jobs, even when only one of them has restrictions.
            auto [entry, unique] = direct.emplace(path, job);
            if (!unique) entry->second = jobs.end();
        }
        if (!in.eof() || jobs.empty()) throw std::runtime_error("incomplete iPhone service policy");
    }
public:
    explicit ServicePolicy(std::istream& in) { parse(in); }
    explicit ServicePolicy(const std::filesystem::path& file) {
        if (!std::filesystem::is_regular_file(file) || std::filesystem::file_size(file) > (4u << 20))
            throw std::runtime_error("invalid iPhone service policy file");
        std::ifstream in(file, std::ios::binary);
        parse(in);
    }
    ServicePolicy(const ServicePolicy&) = delete;
    ServicePolicy& operator=(const ServicePolicy&) = delete;

    // 24C69 announces the activation reason on the launchd console before
    // posix_spawn. The Darwin spawn attributes alone do not carry this
    // distinction. Observe PID 1 directly, independent of host tracing.
    // A missing or unknown reason must never suppress an on-demand call.
    void observe(std::string_view line, uint64_t now) {
        if (!line.starts_with("com.apple.xpc.launchd|")) return;
        constexpr std::string_view marker = ") <Notice>: launching: ";
        auto at = line.find(marker);
        if (at == line.npos) return;
        auto start = line.rfind(" (", at);
        if (start == line.npos) return;
        auto domain = line.substr(start + 2, at - start - 2);
        if (!domain.starts_with("system/") && !domain.starts_with("user/501/")) return;
        auto it = jobs.find(domain.substr(domain.rfind('/') + 1));
        if (it == jobs.end()) return;
        auto reason = line.substr(at + marker.size());
        if (reason.ends_with('\n')) reason.remove_suffix(1);
        it->second.observed = now;
        it->second.reason = reason == "speculative" ? speculative : reason == "semaphore" ? semaphore :
                            reason == "xpc event" ? event : 0;
    }
    struct Decision {
        std::string_view label{};
        bool removed = false;
        unsigned deferred = 0;
    };
    Decision check(std::string_view file, std::span<const std::string> args,
                   std::span<const std::string> env, uint64_t now) {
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
        auto& job = it->second;
        const auto trigger = now - job.observed < 2000 ? job.reason : 0;
        job.reason = 0;
        return {it->first, bool(job.flags & remove), job.flags & trigger};
    }
};
}

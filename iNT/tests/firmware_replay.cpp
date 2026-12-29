// SPDX-License-Identifier: GPL-3.0-or-later
// Native read-only replay of Files operations. See firmware_replay.py.
#include "loader/sysroot.hpp"
#include "vfs/files.hpp"
#include <iostream>
#include <sstream>

using namespace iuwp;
using Clock = std::chrono::steady_clock;

static ULONG64 cycles() {
    ULONG64 value;
    if (!QueryThreadCycleTime(GetCurrentThread(), &value)) throw std::runtime_error("thread cycles");
    return value;
}

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    Mounts mounts;
    mounts.init = true;
    mounts.sysroot = fs::canonical(argv[1]);
    mounts.systemData = fs::canonical(argv[2]);
    auto path = systemCache(mounts.sysroot, mounts.cacheName);
    std::unique_ptr<Files> files;
    std::shared_ptr<SharedCache> cache;
    std::ios::sync_with_stdio(false);
    auto measure = [](auto&& work, std::string_view volume, std::string_view op, std::string_view name) {
        auto start = Clock::now();
        auto before = cycles();
        auto result = work();
        auto cost = cycles() - before;
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        std::cout << volume << '\t' << op << '\t' << name << '\t' << cost << '\t' << ns << '\t'
                  << result << '\n';
    };
    std::string line, op, name;
    while (std::getline(std::cin, line)) {
        if (line == "worker") {
            files = std::make_unique<Files>();
            files->mount(mounts);
            cache.reset();
            measure([&] {
                cache = std::make_shared<SharedCache>(path);
                return cache->base();
            }, "dyld", "layout", mounts.cacheName);
            measure([&] { return cache->addressOf("/usr/lib/libSystem.B.dylib"); },
                    "dyld", "index", mounts.cacheName);
            files->setCacheImageLookup([&](auto key) { return cache->addressOf(key); });
            continue;
        }
        std::istringstream input(line);
        unsigned flags, probe;
        if (!files || !(input >> op >> flags >> probe) || !std::getline(input >> std::ws, name) ||
            !name.starts_with('/') || flags & ~idroid::darwin::O_DIRECTORY_) return 3;
        bool metadata = !op.starts_with("open");
        std::string_view volume = "/";
        for (std::string_view alias : {"/var", "/private/var", "/tmp", "/Library/Keychains", "/Library/Preferences"})
            if (name == alias || (name.starts_with(alias) && name[alias.size()] == '/')) volume = "/private/var";
        if (metadata && cache->addressOf(name)) volume = "dyld";
        measure([&]() -> uint64_t {
            auto fd = files->open(name, flags, metadata);
            if (fd.error) return fd.value;
            idroid::darwin::stat64_ info{};
            auto rc = metadata ? files->stat(fd.value, info, nullptr, probe ?
                Files::ExecuteProbe::required : Files::ExecuteProbe::unusedByAttributes) : Result{0};
            files->close(fd.value);
            return rc.error ? rc.value : (info.ino ^ uint64_t(info.size) ^ uint64_t(info.mode) << 48);
        }, volume, op, name);
    }
}

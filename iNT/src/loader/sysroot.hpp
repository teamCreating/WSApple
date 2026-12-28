// SPDX-License-Identifier: GPL-3.0-or-later
// Cache directory search adapted from iDroid kernel/loader.cpp
// shared_cache_dir() and tools/fwprep/cache.go on 2026-12-15.
#pragma once
#include "../runtime/mounts.hpp"
#include "link.hpp"
#include <stdexcept>

namespace iuwp {
inline std::filesystem::path systemInterpreter(const std::filesystem::path& root, std::string_view name) {
    std::wstring host;
    if (!name.starts_with('/') || Mounts::resolve(root, name.substr(1), host))
        throw std::runtime_error("invalid interpreter path in system directory");
    if (!std::filesystem::is_regular_file(host))
        throw std::runtime_error("missing system interpreter: " + std::string(name));
    return host;
}

inline std::filesystem::path systemCache(const std::filesystem::path& root, std::string& guest) {
    constexpr std::string_view directories[] = {
        "System/Cryptexes/OS/System/Library/Caches/com.apple.dyld",
        "System/Cryptexes/OS/System/Library/dyld",
        "System/Volumes/Preboot/Cryptexes/OS/System/Library/dyld",
        "System/Library/Caches/com.apple.dyld",
        "System/Library/dyld"
    };
    for (auto dir : directories) {
        for (auto arch : {"arm64e", "arm64"}) {
            auto name = std::string(dir) + "/dyld_shared_cache_" + arch;
            std::wstring host;
            if (Mounts::resolve(root, name, host))
                throw std::runtime_error("invalid system cache path");
            if (std::filesystem::is_regular_file(host)) {
                guest = "/" + name;
                return host;
            }
        }
    }
    throw std::runtime_error("no ARM64 dyld shared cache in system directory");
}
inline std::shared_ptr<const std::vector<uint8_t>> readSystemInterpreterCached(const std::filesystem::path& path) {
    struct CachedInterpreter {
        std::filesystem::path path;
        SharedCache::FileIdentity identity{};
        std::shared_ptr<const std::vector<uint8_t>> bytes;
    };
    thread_local std::optional<CachedInterpreter> cached;
    auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::make_shared<std::vector<uint8_t>>(readImage(path));
    std::unique_ptr<void, decltype(&CloseHandle)> guard(handle, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info))
        return std::make_shared<std::vector<uint8_t>>(readImage(path));
    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        guard.reset();
        return std::make_shared<std::vector<uint8_t>>(readImage(path));
    }
    SharedCache::FileIdentity actual{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                                     info.nFileSizeHigh, info.nFileSizeLow, info.ftLastWriteTime};
    if (cached && cached->path == path && cached->identity == actual) return cached->bytes;
    uint64_t size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    if (size > maxMapped) throw std::runtime_error("cannot open image or file exceeds memory budget");
    auto bytes = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(size));
    DWORD read = 0;
    if (size && (!ReadFile(handle, bytes->data(), DWORD(bytes->size()), &read, nullptr) || read != bytes->size()))
        throw std::runtime_error("cannot read image");
    *bytes = selectImage(std::move(*bytes));
    cached = CachedInterpreter{path, actual, bytes};
    return bytes;
}

inline std::vector<uint8_t> readSystemInterpreter(const std::filesystem::path& path) {
    return *readSystemInterpreterCached(path);
}

inline std::shared_ptr<SharedCache> openSystemCache(const std::filesystem::path& path, bool reuse) {
    if (!reuse) return std::make_shared<SharedCache>(path);
    struct CachedSharedCache {
        std::filesystem::path path;
        std::shared_ptr<SharedCache> cache;
    };
    thread_local std::optional<CachedSharedCache> cached;
    if (cached && cached->path == path && cached->cache->matchesMainFile(path))
        return cached->cache->clone();
    auto created = std::make_shared<SharedCache>(path);
    cached = CachedSharedCache{path, created};
    return created->clone();
}

// Windowed and headless launches share the same read-only system directory.
inline void prepareSystem(Image& image, std::vector<uint8_t>& bytes, Mounts& paths) {
    if (!paths.sysroot.empty()) {
        if (!fs::is_directory(paths.sysroot))
            throw std::runtime_error("expected an extracted system directory");
        if (paths.interpreter.empty())
            paths.interpreter = systemInterpreter(paths.sysroot, image.interpreter);
        if (paths.cache.empty()) paths.cache = systemCache(paths.sysroot, paths.cacheName);
    }
    const bool reuse = paths.systemMode();
    if (!paths.cache.empty()) image.cache = openSystemCache(paths.cache, reuse);
    if (!paths.interpreter.empty()) {
        if (reuse) {
            auto interp = readSystemInterpreterCached(paths.interpreter);
            loadInterpreter(image, bytes, *interp);
        } else {
            loadInterpreter(image, bytes, readImage(paths.interpreter));
        }
    }
    if (image.arm64e || image.interpreterArm64e || image.cache)
        image.auth = makeAuth(!image.viaDyld || image.arm64e);
    if (image.cache) image.cache->auth = image.auth;
}
} // namespace iuwp

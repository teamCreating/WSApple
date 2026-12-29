// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../third_party/ioswine/dsc.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace iuwp {
// One unnamed section per boot. Only a read handle survives publication.
// The shared data is an accelerator, never evidence of a successful open.
class FirmwareIndex {
    using ImageInfo = ioswine::dsc::ImageInfo;
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    using Mapping = std::unique_ptr<const void, decltype(&UnmapViewOfFile)>;
    struct Identity {
        FILE_ID_INFO id;
        int64_t created, written, size;
    };
    struct Header {
        uint32_t version, count, poolOffset, poolBytes;
        Identity root, file;
        uint32_t rootChars, pathChars;
    };
    static_assert(sizeof(Header) == 120); // No padding in the identity comparison.
    struct Row {
        uint64_t address;
        uint32_t ordinal;
        uint32_t offset, length;
    };

    static bool identify(HANDLE handle, bool directory, Identity& key) {
        FILE_BASIC_INFO basic{};
        FILE_STANDARD_INFO standard{};
        if (GetFileType(handle) != FILE_TYPE_DISK ||
            !GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof basic) ||
            !GetFileInformationByHandleEx(handle, FileStandardInfo, &standard, sizeof standard) ||
            !GetFileInformationByHandleEx(handle, FileIdInfo, &key.id, sizeof key.id) ||
            (basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(standard.Directory) != directory || (!directory && standard.NumberOfLinks != 1)) return false;
        key.created = basic.CreationTime.QuadPart;
        key.written = directory ? 0 : basic.LastWriteTime.QuadPart;
        key.size = directory ? 0 : standard.EndOfFile.QuadPart;
        return true;
    }

    static std::string_view name(const char* pool, const Row& row) {
        return {pool + row.offset, row.length};
    }

    std::atomic<HANDLE> section;
public:
    explicit FirmwareIndex(HANDLE inherited = nullptr) : section(inherited) {}
    ~FirmwareIndex() { if (auto h = section.load()) CloseHandle(h); }
    HANDLE handle() const { return section.load(std::memory_order_acquire); }

    class View {
        friend class FirmwareIndex;
        Mapping memory{nullptr, UnmapViewOfFile};
        std::span<const Row> rows;
        const char* pool = nullptr;
    public:
        std::optional<uint64_t> lookup(std::string_view path) const {
            // Validation guarantees equal names always have the same address.
            auto remaining = rows;
            while (!remaining.empty()) {
                auto mid = remaining.size() / 2;
                const auto& row = remaining[mid];
                int order = name(pool, row).compare(path);
                if (!order) return row.address;
                remaining = order < 0 ? remaining.subspan(mid + 1) : remaining.first(mid);
            }
            return {};
        }
        void append(std::map<uint64_t, std::string_view>& starts) const {
            for (const auto& row : rows) {
                auto path = name(pool, row);
                starts.emplace(row.address, path.substr(path.rfind('/') + 1));
            }
        }
    };

    // All lengths come from live, bounded inputs. Validate the complete
    // permutation and each byte range, including on a cache hit. This also
    // handles an in-place edit with restored timestamps and unchanged UUID.
    template<class File, class Mapped>
    std::unique_ptr<View> open(const std::filesystem::path& root, const std::filesystem::path& path,
                               File& file, std::span<const ImageInfo> images, Mapped mapped) {
        if (images.empty() || images.size() > 65536 || root.empty() || path.empty() ||
            root.native().size() > 32767 || path.native().size() > 32767 || file.reparsePoint) return {};
        auto [lo, hi] = std::minmax_element(images.begin(), images.end(),
            [](auto& a, auto& b) { return a.pathOffset < b.pathOffset; });
        if (hi->pathOffset >= file.length) return {};
        auto size = std::min(file.length, uint64_t(hi->pathOffset) + 1024) - lo->pathOffset;
        if (size > 4 * 1024 * 1024) return {};
        Header key{};
        key.version = 1;
        key.count = uint32_t(images.size());
        key.poolOffset = lo->pathOffset;
        key.poolBytes = uint32_t(size);
        key.rootChars = uint32_t(root.native().size());
        key.pathChars = uint32_t(path.native().size());
        Handle dir(CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE |
            FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr), CloseHandle);
        if (dir.get() == INVALID_HANDLE_VALUE) { dir.release(); return {}; }
        if (!identify(dir.get(), true, key.root) || !identify(file.input.get(), false, key.file)) return {};
        const size_t rootBytes = key.rootChars * sizeof(wchar_t), pathBytes = key.pathChars * sizeof(wchar_t);
        const size_t bytes = sizeof key + sizeof(Row) * key.count + rootBytes + pathBytes + size;
        std::vector<char> live(size);
        file.read(key.poolOffset, live.data(), live.size());
        auto reader = handle();
        Handle pending(nullptr, CloseHandle);
        if (!reader) {
            Handle writer(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                              DWORD(bytes), nullptr), CloseHandle);
            if (!writer) return {};
            auto header = static_cast<Header*>(MapViewOfFile(writer.get(), FILE_MAP_WRITE, 0, 0, bytes));
            if (!header) return {};
            Mapping writable(header, UnmapViewOfFile);
            *header = key;
            auto rows = reinterpret_cast<Row*>(header + 1);
            auto text = reinterpret_cast<char*>(rows + key.count);
            std::memcpy(text, root.c_str(), rootBytes);
            std::memcpy(text + rootBytes, path.c_str(), pathBytes);
            std::memcpy(text + rootBytes + pathBytes, live.data(), size);
            for (uint32_t i = 0; i < key.count; ++i) {
                auto offset = images[i].pathOffset - key.poolOffset;
                auto start = live.data() + offset;
                auto end = static_cast<const char*>(std::memchr(start, 0, std::min<size_t>(1024, size - offset)));
                if (!end) return {};
                rows[i] = {images[i].address, i, offset, uint32_t(end - start)};
            }
            std::sort(rows, rows + key.count, [&](auto& a, auto& b) {
                return name(live.data(), a) < name(live.data(), b);
            });
            if (!DuplicateHandle(GetCurrentProcess(), writer.get(), GetCurrentProcess(), &reader,
                                 FILE_MAP_READ, FALSE, 0)) return {};
            pending.reset(reader);
        }
        auto view = std::make_unique<View>();
        auto header = static_cast<const Header*>(MapViewOfFile(reader, FILE_MAP_READ, 0, 0, bytes));
        if (!header) return {};
        view->memory.reset(header);
        if (std::memcmp(header, &key, sizeof key)) return {};
        auto rows = reinterpret_cast<const Row*>(header + 1);
        auto text = reinterpret_cast<const char*>(rows + key.count);
        auto pool = text + rootBytes + pathBytes;
        if (std::memcmp(text, root.c_str(), rootBytes) ||
            std::memcmp(text + rootBytes, path.c_str(), pathBytes) ||
            std::memcmp(pool, live.data(), size)) return {};
        std::vector<uint8_t> seen(key.count);
        std::string_view previous;
        uint64_t priorAddress = 0;
        for (uint32_t i = 0; i < key.count; ++i) {
            // Check every live address in file order for mapping locality.
            // The ordinal permutation below independently binds each sorted row.
            if (!mapped(images[i].address)) return {};
            const auto& row = rows[i];
            if (row.ordinal >= key.count || seen[row.ordinal] || row.offset >= size ||
                row.offset != images[row.ordinal].pathOffset - key.poolOffset ||
                row.address != images[row.ordinal].address ||
                !row.length || row.length >= 1024 || row.length >= size - row.offset) return {};
            seen[row.ordinal] = 1;
            auto pathName = name(pool, row);
            if (pathName.front() != '/' || pool[row.offset + row.length] ||
                pathName.find('\0') != pathName.npos || pathName < previous ||
                (pathName == previous && row.address != priorAddress)) return {};
            previous = pathName;
            priorAddress = row.address;
        }
        view->rows = {rows, key.count};
        view->pool = pool;
        if (pending) {
            HANDLE empty = nullptr;
            if (section.compare_exchange_strong(empty, reader)) pending.release();
        }
        return view;
    }
};
} // namespace iuwp

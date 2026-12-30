// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "inbox.hpp"
#include "boot_memory.hpp"
#include <optional>
#include "kernel/darwin.h"
#include "kernel/path.h"
#include <bcrypt.h>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <winioctl.h>

namespace iuwp {
namespace mutations {
using namespace idroid::darwin;

// MinGW's FILE_INFORMATION_CLASS predates FileRenameInformationEx (65).
// Use the native 32-bit ABI so the value is not outside that C++ enum.
extern "C" NTSTATUS NTAPI setFileInformation(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, ULONG)
        __asm__("NtSetInformationFile");
inline constexpr ULONG renameInformationEx = 65;

inline int error(DWORD code = GetLastError()) {
    switch (code) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ENOENT_;
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return EEXIST_;
    case ERROR_DIRECTORY: return ENOTDIR_;
    case ERROR_DIR_NOT_EMPTY: return ENOTEMPTY_;
    case ERROR_NOT_SAME_DEVICE: return EXDEV_;
    case ERROR_SHARING_VIOLATION: case ERROR_ACCESS_DENIED: case ERROR_LOCK_VIOLATION: return EACCES_;
    case ERROR_REPARSE_POINT_ENCOUNTERED: case ERROR_CANT_RESOLVE_FILENAME: return ELOOP_;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC_;
    case ERROR_FILENAME_EXCED_RANGE: return ENAMETOOLONG_;
    case ERROR_WRITE_PROTECT: return EROFS_;
    case ERROR_INVALID_NAME: case ERROR_INVALID_PARAMETER: return EINVAL_;
    case ERROR_NOT_SUPPORTED: return ENOTSUP_;
    default: return EIO_;
    }
}

// DOS devices are reserved even before an extension. Also reject the
// superscript digits that Windows recognizes as serial/parallel ports.
inline bool device(std::wstring_view name) {
    std::wstring stem(name.substr(0, name.find(L'.')));
    while (stem.ends_with(L' ')) stem.pop_back();
    for (auto& c : stem) if (c >= L'a' && c <= L'z') c -= L'a' - L'A';
    if (stem == L"CON" || stem == L"NUL" || stem == L"PRN" || stem == L"AUX" ||
        stem == L"CONIN$" || stem == L"CONOUT$" || stem == L"CLOCK$") return true;
    return stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) &&
        std::wstring_view(L"0123456789¹²³").find(stem[3]) != name.npos;
}

inline int inspect(HANDLE handle, BY_HANDLE_FILE_INFORMATION& info, bool requireUnique = false) {
    if (GetFileType(handle) != FILE_TYPE_DISK) return EACCES_;
    if (!GetFileInformationByHandle(handle, &info)) return error();
    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return ELOOP_;
    if (!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && info.nNumberOfLinks != 1) {
        // The sandbox always rejects aliased files. O_UNIQUE gives this
        // specific failure its own Darwin error before any truncation.
        constexpr int notCapable = 107; // ENOTCAPABLE
        return requireUnique && info.nNumberOfLinks > 1 ? notCapable : EACCES_;
    }
    return 0;
}

// Only non-destructive opens are allowed before inspecting the chosen
// object. Callers can truncate or rename the validated handle afterwards.
inline int open(HANDLE parent, std::wstring_view name, DWORD access, ULONG disposition,
                ULONG options, DWORD share, HANDLE& result, BY_HANDLE_FILE_INFORMATION& info,
                bool* created = nullptr, bool requireUnique = false, bool writeThrough = false) {
    if (!parent || !inbox::component(name) || device(name)) return EACCES_;
    if (disposition != FILE_OPEN && disposition != FILE_OPEN_IF && disposition != FILE_CREATE) return EINVAL_;
    if (options && options != FILE_DIRECTORY_FILE && options != FILE_NON_DIRECTORY_FILE) return EINVAL_;
    USHORT bytes = USHORT(name.size() * sizeof(wchar_t));
    UNICODE_STRING part{bytes, bytes, const_cast<PWSTR>(name.data())};
    OBJECT_ATTRIBUTES attrs{};
    InitializeObjectAttributes(&attrs, &part, OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, parent, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE handle = nullptr;
    auto rc = NtCreateFile(&handle, access | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &attrs, &status, nullptr,
        FILE_ATTRIBUTE_NORMAL, share, disposition, options | FILE_OPEN_REPARSE_POINT |
        FILE_SYNCHRONOUS_IO_NONALERT | (writeThrough ? FILE_WRITE_THROUGH : 0), nullptr, 0);
    // RtlNtStatusToDosError collapses STATUS_FILE_IS_A_DIRECTORY into
    // ERROR_ACCESS_DENIED, losing Darwin's distinction between the two.
    if (rc == NTSTATUS(0xC00000BA)) return EISDIR_;
    if (!NT_SUCCESS(rc)) return error(RtlNtStatusToDosError(rc));
    if (int e = inspect(handle, info, requireUnique)) {
        CloseHandle(handle);
        return e;
    }
    if (created) *created = status.Information == FILE_CREATED;
    result = handle;
    return 0;
}

// A fixed mount can keep its validated host ancestry pinned until remount.
// Only mount paths are keys, never names
// supplied by guest code. Failed root opens release their partial chains.
class MountRoots {
    struct Root {
        std::deque<inbox::Entry> chain;
        // Only these fixed firmware directories can become submounts.
        // Do not pin individual frameworks, app resources or failed lookups.
        inbox::Entry system, library, frameworks, privateFrameworks, featureFlags, cryptexes;
        inbox::Entry os, osSystem, osLibrary;
        inbox::Entry applications, coreServices, extensionKit, extensions;
    };
    std::map<std::filesystem::path, Root> roots;
public:
    int acquire(const std::filesystem::path& base, bool firmware, std::string_view& path, HANDLE& parent) {
        auto [it, inserted] = roots.try_emplace(base);
        auto& root = it->second;
        parent = inserted ? inbox::directory(root.chain, base) : root.chain.back().handle;
        if (!parent) {
            roots.erase(it);
            return EACCES_;
        }
        if (!firmware) return 0;
        auto descend = [&](inbox::Entry& entry, std::wstring_view name) {
            if (!entry.handle) {
                BY_HANDLE_FILE_INFORMATION info{};
                if (int e = open(parent, name, FILE_TRAVERSE, FILE_OPEN, FILE_DIRECTORY_FILE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, entry.handle, info)) return e;
            }
            parent = entry.handle;
            path.remove_prefix(name.size() + 1);
            return 0;
        };
        if (path.starts_with("Applications/")) return descend(root.applications, L"Applications");
        if (!path.starts_with("System/")) return 0;
        if (int e = descend(root.system, L"System")) return e;
        if (path.starts_with("Cryptexes/")) {
            if (int e = descend(root.cryptexes, L"Cryptexes")) return e;
            // Framework logging probes repeatedly walk this alternate system
            // tree. Keep its handles distinct from the primary System/Library.
            if (!path.starts_with("OS/System/Library/")) return 0;
            if (int e = descend(root.os, L"OS")) return e;
            if (int e = descend(root.osSystem, L"System")) return e;
            return descend(root.osLibrary, L"Library");
        }
        if (!path.starts_with("Library/")) return 0;
        if (int e = descend(root.library, L"Library")) return e;
        if (path.starts_with("PrivateFrameworks/")) return descend(root.privateFrameworks, L"PrivateFrameworks");
        if (path.starts_with("Frameworks/")) return descend(root.frameworks, L"Frameworks");
        if (path.starts_with("FeatureFlags/")) return descend(root.featureFlags, L"FeatureFlags");
        // LaunchServices repeatedly probes each bundle during a cold scan.
        // Stop at the collection so bundle changes and misses remain visible.
        if (path.starts_with("CoreServices/")) return descend(root.coreServices, L"CoreServices");
        if (path.starts_with("ExtensionKit/Extensions/")) {
            if (int e = descend(root.extensionKit, L"ExtensionKit")) return e;
            return descend(root.extensions, L"Extensions");
        }
        return 0;
    }
    void clear() { roots.clear(); }
};

// SplashBoard uses this component for a scene's snapshot directory. Keep the
// mapping independent of the parent so a directory rename stays reversible.
inline constexpr wchar_t sceneSeparator = L'\uf03a';
inline bool sceneName(std::wstring_view name, wchar_t separator) {
    if (!name.starts_with(L"sceneID") || name.size() <= 8 || name[7] != separator) return false;
    auto id = name.substr(8);
    return id.ends_with(L"-default") && id.front() != L'.' && id.find(L'.') != id.npos &&
           id.find(L"..") == id.npos &&
           id.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == id.npos;
}

// These are guest leaf names, never NT streams. Keep the host spelling
// inaccessible to direct guest lookup, just like SplashBoard snapshots.
inline constexpr std::string_view photoCaches = "mobile/Media/PhotoData/Caches";
inline constexpr std::string_view chronoIcons = "mobile/Library/chronod/icons";
inline bool databaseMarker(std::wstring_view leaf, wchar_t separator) {
    constexpr std::wstring_view prefix = L"CreateDatabase_";
    if (!leaf.starts_with(prefix)) return false;
    auto stamp = leaf.substr(prefix.size());
    // yyyyMMdd-HHmmss±HH:mm
    if (stamp.size() != 21 || stamp[8] != L'-' || (stamp[15] != L'+' && stamp[15] != L'-') ||
        stamp[18] != separator) return false;
    for (size_t i = 0; i < stamp.size(); ++i)
        if (i != 8 && i != 15 && i != 18 && (stamp[i] < L'0' || stamp[i] > L'9')) return false;
    return true;
}

// The Chrono identifier is a tagged, length-prefixed bundle ID, also
// used in the hidden sibling written by the atomic-save path.
inline size_t chronoIconLength(std::wstring_view leaf, bool host) {
    const bool temporary = leaf.starts_with(L'.');
    if (temporary) leaf.remove_prefix(1);
    if (leaf.size() < 10) return 0;
    if (host) {
        if (!leaf.starts_with(L"SC\uf03aIC")) return 0;
    } else if (!leaf.starts_with(L"\u01ac\1") || leaf.substr(3, 2) != L"::") return 0;
    if (temporary) {
        auto suffix = leaf.substr(leaf.size() - 7);
        if (suffix.front() != L'-' ||
            suffix.find_first_not_of(L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", 1) != suffix.npos)
            return 0;
        leaf.remove_suffix(7);
    }
    if (leaf.size() <= 10 || !leaf.ends_with(L".heic")) return 0;
    auto id = leaf.substr(5, leaf.size() - 10);
    return id.size() < 32 && (host || leaf[2] == id.size()) && id.starts_with(L"com.apple.") &&
           id.back() != L'.' && id.find(L"..") == id.npos &&
           id.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") == id.npos ? id.size() : 0;
}

inline bool decodeCacheName(std::string_view directory, std::wstring_view leaf, std::wstring& out) {
    if (directory == photoCaches && leaf.starts_with(L"SC\uf03a") && databaseMarker(leaf.substr(3), sceneSeparator)) {
        out = leaf.substr(3);
        out[out.size() - 3] = L':';
        return true;
    }
    if (directory != chronoIcons) return false;
    auto length = chronoIconLength(leaf, true);
    if (!length) return false;
    out = leaf;
    size_t i = leaf.front() == L'.';
    out.replace(i, 5, L"\u01ac\1?::");
    out[i + 2] = wchar_t(length);
    return true;
}

inline bool mappedAlias(std::wstring_view name) {
    // Every mapped name uses the same SC prefix (after any leading dot).
    // Block both SCENEI~1.APP and shorter hashed 8.3 aliases.
    auto stem = name.substr(0, name.find(L'.'));
    auto tilde = stem.find(L'~');
    return stem.size() <= 8 && tilde != stem.npos && tilde >= 2 && tilde + 1 < stem.size() &&
           CompareStringOrdinal(stem.data(), 2, L"SC", 2, TRUE) == CSTR_EQUAL &&
           stem.find_first_not_of(L"0123456789", tilde + 1) == stem.npos;
}

using DirectoryCheck = std::function<int(HANDLE, const BY_HANDLE_FILE_INFORMATION&, bool)>;

// One synchronous file operation on the guest execution thread. The
// caller owns the record and emits it after the syscall trace is complete.
struct RenameTiming {
    using Clock = std::chrono::steady_clock;
    Clock::time_point last{};
    unsigned long long source = 0, target = 0, commit = 0, cleanup = 0;
    void mark(unsigned long long& stage) {
        auto now = Clock::now();
        stage = std::chrono::duration_cast<std::chrono::microseconds>(now - last).count();
        last = now;
    }
};

struct Path {
    std::deque<inbox::Entry> chain;
    HANDLE parent = nullptr;
    std::wstring leaf;
    bool systemData;

    explicit Path(bool systemData = false) : systemData(systemData) {}

    int resolve(const std::filesystem::path& home, std::string_view relative,
                MountRoots* pinned = nullptr, bool firmware = false, const DirectoryCheck& check = {}) {
        if (home.empty() || home.relative_path().empty() || relative.empty()) return EACCES_;
        if (relative.size() >= idroid::path::kMax) return ENAMETOOLONG_;
        const auto directory = relative.substr(0, relative.rfind('/'));
        if (pinned) {
            if (int e = pinned->acquire(home, firmware, relative, parent)) return e;
        } else {
            parent = inbox::directory(chain, home);
            if (!parent) return EACCES_;
        }
        for (;;) {
            auto sep = relative.find('/');
            auto part = relative.substr(0, sep);
            if (part.empty()) return EACCES_;
            wchar_t wide[255];
            int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, part.data(), int(part.size()), wide, 255);
            if (!n) return GetLastError() == ERROR_INSUFFICIENT_BUFFER ? ENAMETOOLONG_ : EINVAL_;
            leaf.assign(wide, n);
            if (systemData) {
                if (leaf.find(sceneSeparator) != leaf.npos || mappedAlias(leaf)) return EACCES_;
                if (sceneName(leaf, L':')) leaf[7] = sceneSeparator;
                else if (sep == relative.npos && directory == photoCaches && databaseMarker(leaf, L':')) {
                    leaf[leaf.size() - 3] = sceneSeparator;
                    leaf.insert(0, L"SC\uf03a");
                } else if (sep == relative.npos && directory == chronoIcons && chronoIconLength(leaf, false))
                    leaf.replace(leaf.front() == L'.' ? 1 : 0, 5, L"SC\uf03aIC");
            }
            if (!inbox::component(leaf) || device(leaf)) return EACCES_;
            if (sep == relative.npos) return 0;
            // Keep every ancestor open without FILE_SHARE_DELETE, including
            // home. A concurrent rename cannot redirect the next lookup.
            auto& child = chain.emplace_back();
            BY_HANDLE_FILE_INFORMATION info{};
            if (int e = open(parent, leaf, FILE_TRAVERSE, FILE_OPEN, FILE_DIRECTORY_FILE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, child.handle, info)) return e;
            if (check) {
                const bool last = relative.find('/', sep + 1) == relative.npos;
                if (int e = check(child.handle, info, last)) return e;
            }
            parent = child.handle;
            relative.remove_prefix(sep + 1);
        }
    }
};

struct Item : inbox::Entry {
    BY_HANDLE_FILE_INFORMATION info{};
    int lookup(const Path& path, bool probe = false, bool preserveBirth = false) {
        DWORD access = probe ? 0 : DELETE | (preserveBirth ? FILE_WRITE_ATTRIBUTES : 0);
        return mutations::open(path.parent, path.leaf, access, FILE_OPEN, 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | (probe ? FILE_SHARE_DELETE : 0), handle, info);
    }
    bool directory() const { return info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY; }
};

inline int remove(const std::filesystem::path& home, std::string_view path, bool directory, bool systemData,
                  const DirectoryCheck& check = {}, MountRoots* roots = nullptr) {
    Path p(systemData);
    if (int e = p.resolve(home, path, roots, false, check)) return e;
    Item item;
    if (int e = item.lookup(p)) return e;
    if (item.directory() != directory) return directory ? ENOTDIR_ : EISDIR_;
    FILE_DISPOSITION_INFO_EX disposition{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS};
    return SetFileInformationByHandle(item.handle, FileDispositionInfoEx, &disposition, sizeof disposition)
        ? 0 : error();
}
} // namespace mutations

#include "transaction_swap.hpp"

inline int dataMkdir(const std::filesystem::path& home, std::string_view path, bool systemData = false) {
    mutations::Path p(systemData);
    if (int e = p.resolve(home, path)) return e;
    mutations::Item dir;
    return mutations::open(p.parent, p.leaf, FILE_TRAVERSE, FILE_CREATE, FILE_DIRECTORY_FILE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, dir.handle, dir.info);
}

inline int dataUnlink(const std::filesystem::path& home, std::string_view path, bool systemData = false) {
    return mutations::remove(home, path, false, systemData);
}

inline int dataRmdir(const std::filesystem::path& home, std::string_view path, bool systemData = false) {
    return mutations::remove(home, path, true, systemData);
}

inline int dataRename(const std::filesystem::path& home, std::string_view from,
                      std::string_view to, bool exclusive = false, bool swap = false, bool systemData = false,
                      const mutations::DirectoryCheck& check = {},
                      const mutations::DirectoryCheck& addFile = {},
                      const mutations::DirectoryCheck& addDirectory = {}, mutations::MountRoots* roots = nullptr,
                      mutations::RenameTiming* timing = nullptr,
                      BootMemory* metadata = nullptr) {
    using namespace idroid::darwin;
    if (timing) timing->last = mutations::RenameTiming::Clock::now();
    mutations::Path oldPath(systemData), newPath(systemData);
    if (int e = oldPath.resolve(home, from, roots, false, check)) return e;
    mutations::Item source, target;
    if (int e = source.lookup(oldPath, false, metadata != nullptr)) return e;
    if (from == to) return 0;
    if (source.directory() && to.starts_with(from) && to.size() > from.size() && to[from.size()] == '/')
        return EINVAL_;
    if (timing) timing->mark(timing->source);
    const auto& add = source.directory() ? addDirectory : addFile;
    if (int e = newPath.resolve(home, to, roots, false, add ? add : check)) return e;
    int probe = target.lookup(newPath, true);
    if (probe && probe != ENOENT_) return probe;
    // Darwin checks for a missing swap target before exchanging names.
    // Callers can then create the first version with RENAME_EXCL. Never
    // approximate an atomic exchange with two independent host renames.
    if (swap) return probe ? probe : ENOTSUP_;
    if (!probe) {
        bool same = source.info.dwVolumeSerialNumber == target.info.dwVolumeSerialNumber &&
                    source.info.nFileIndexHigh == target.info.nFileIndexHigh &&
                    source.info.nFileIndexLow == target.info.nFileIndexLow;
        if (exclusive && !same) return EEXIST_;
        if (source.directory() != target.directory()) return source.directory() ? ENOTDIR_ : EISDIR_;
        if (check && add && !same) {
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(newPath.parent, &info)) return mutations::error();
            if (int e = check(newPath.parent, info, true)) return e;
        }
    }
    // The destination is a single leaf relative to a pinned handle. Replace
    // atomically, preserving open descriptors on the old destination.
    alignas(FILE_RENAME_INFO) unsigned char bytes[sizeof(FILE_RENAME_INFO) + 255 * sizeof(wchar_t)]{};
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(bytes);
    if (!exclusive && !probe)
        rename->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
    rename->RootDirectory = newPath.parent;
    rename->FileNameLength = DWORD(newPath.leaf.size() * sizeof(wchar_t));
    std::memcpy(bytes + offsetof(FILE_RENAME_INFO, FileName), newPath.leaf.data(), rename->FileNameLength);
    // The Win32 wrapper rejects a non-null RootDirectory. Pass the
    // directory handle to the NT API and keep the entire lookup relative.
    IO_STATUS_BLOCK status{};
    if (timing) timing->mark(timing->target);
    // All directory checks above may acquire the metadata lock themselves.
    // Serialize just the rename and birth-time correction with guest opens.
    std::optional<BootMemory::FileLock> lock;
    if (metadata && !source.directory()) {
        lock.emplace(*metadata);
        if (!lock->owner) return EAGAIN_;
    }
    auto rc = mutations::setFileInformation(source.handle, &status, rename,
        sizeof(FILE_RENAME_INFO) + rename->FileNameLength, mutations::renameInformationEx);
    if (NT_SUCCESS(rc) && lock) {
        // Even a currently absent target may still be in NTFS's tunnel cache.
        // Never reopen by name or transfer the old destination's permissions.
        BY_HANDLE_FILE_INFORMATION actual{};
        if (!GetFileInformationByHandle(source.handle, &actual)) return EIO_;
        if (CompareFileTime(&source.info.ftCreationTime, &actual.ftCreationTime) &&
            !mutations::txswap::preserveOwnerKey(source.handle, source.info)) return EIO_;
    }
    if (timing) timing->mark(timing->commit);
    return NT_SUCCESS(rc) ? 0 : mutations::error(RtlNtStatusToDosError(rc));
}
} // namespace iuwp

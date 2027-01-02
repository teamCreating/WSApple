#pragma once
#include "directory_port.hpp"
#include "../runtime/mounts.hpp"
#include "boot_memory.hpp"
#include "file_extensions.hpp"
#include "../runtime/entropy.hpp"
#include "kernel/darwin.h"
#include "kernel/macho.h"
#include "../../third_party/x86sim/macho.h"
#include "kernel/path.h"
#include "kernel/vm.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include "mutations.hpp"
#include "volume.hpp"
#include "flock.hpp"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace iuwp {
class GuestSocket;
class Necp;
class LegacyQueue;

enum class PipeEnd { none, read, write };

class Files {
    struct Directory {
        static constexpr DWORD batchBytes = 16 * 1024;
        // Windows advances a whole batch in one call. Keep the unconsumed
        // part until the guest supplies space for each complete dirent.
        std::vector<uint64_t> batch;
        size_t offset = 0;
        uint64_t position = 0, skip = 0;
        bool eof = false;
    };
    // dup shares the Windows handle (and its file position), directory
    // iteration state, virtual-file cursor and signed ranges. The close
    // flags are properties of each individual Darwin descriptor.
    struct Description {
        std::shared_ptr<BootMemory> pool;
        BootMemory::Object* object = nullptr;
        uint64_t signedStart = 0, signedLength = 0, cursor = 0;
        Directory directory{};
        std::shared_ptr<GuestSocket> socket;
        std::shared_ptr<Necp> necp;
        std::shared_ptr<LegacyQueue> queue;
        PipeEnd pipeEnd = PipeEnd::none;
        bool nonblocking = false;
        bool usedOfdLocks = false;
        bool anonymousTemp = false;
        bool metadataOnly = false;
        bool createdPlaceholder = false;
    };
    struct File {
        HANDLE handle;
        bool readable, writable, readOnlyMount;
        uint8_t console = 0;
        std::string name{};
        uint32_t flags = 0;
        std::shared_ptr<Description> description = std::make_shared<Description>();
        uint64_t guard = 0;
        uint32_t guardFlags = 0;
        std::string_view contents{}; // Immutable guest data with static lifetime.
        uint64_t cacheInode = 0;
        bool virtualDirectory() const { return !handle && (flags & idroid::darwin::O_DIRECTORY_); }
    };
    std::map<uint64_t, File> files{
        {0, {nullptr, true, false, false, false, "/dev/null"}},
        {1, {nullptr, false, true, false, 1, "/dev/console", idroid::darwin::O_WRONLY_}},
        {2, {nullptr, false, true, false, 2, "/dev/console", idroid::darwin::O_WRONLY_}}
    };
    Mounts mounts;
    bool containerBypass = false;
    file_extensions::Active exceptionGrants;
    bool tccSandbox = false;
    bool systemTimezone = false;
    struct ZoneLink { std::string_view path, target, resolved; LONG bit; };
    static constexpr ZoneLink zones[] = {
        {"/private/var/db/timezone/zoneinfo", "/usr/share/zoneinfo.default", "/usr/share/zoneinfo.default", 1},
        {"/private/var/db/timezone/icutz", "/usr/share/icu", "/usr/share/icu", 2},
        {"/private/var/db/timezone/localtime", "/var/db/timezone/zoneinfo/America/Los_Angeles",
         "/usr/share/zoneinfo.default/America/Los_Angeles", 4}
    };
    static constexpr LONG localtimeMask = zones[2].bit | BootMemory::utcDefault;
    static constexpr ZoneLink activeZone(ZoneLink zone, LONG active) {
        if (zone.bit == zones[2].bit && (active & BootMemory::utcDefault))
            return {zone.path, "/usr/share/zoneinfo/UTC", "/usr/share/zoneinfo.default/UTC",
                    BootMemory::utcDefault};
        return zone;
    }
    std::shared_ptr<BootMemory> bootData;
    FILE_ID_INFO systemDataDirId{};
    bool hasSystemDataDirId = false;
    void logPersistFailure(const char* reason, DWORD winErr) const {
        if (!bootData) return;
        const LONG count = InterlockedIncrement(&bootData->persistErrorCount);
        if (count <= 5 || (count % 50) == 0) {
            std::fprintf(stderr, "system-data persistence save failed (#%ld, winerr=%lu): %s\n",
                         count, static_cast<unsigned long>(winErr), reason ? reason : "unknown");
            std::fflush(stderr);
        }
    }
    const FILE_ID_INFO* ensureSystemDataDirId() {
        if (!hasSystemData()) return nullptr;
        if (!hasSystemDataDirId && BootMemoryPersistence::directoryIdentity(mounts.systemData, systemDataDirId))
            hasSystemDataDirId = true;
        return hasSystemDataDirId ? &systemDataDirId : nullptr;
    }
    // A boot can place both guest volumes on the same Windows drive.
    // Use the mount order for st_dev and fsid, reserving zero for devices.
    uint32_t guestDevice(uint32_t serial, std::string_view path) const {
        if (!hasSystemData()) return serial;
        return within(path, Mounts::systemDataRoot) ? 2 : 1;
    }
    std::string cwd = "/";
    mutations::MountRoots mountRoots;
    FileLocks fileLocks;
    using FileId = std::pair<uint32_t, uint64_t>;
    std::map<FileId, std::string> known;
    std::function<uint64_t(std::string_view)> cacheImageAddress;
    // Windows may back less than a full 16 KiB guest page at EOF. Keep
    // the real view pinned, but expose only a padded, read-only last page.
    struct ReadTail {
        FILE_ID_INFO id{};
        std::shared_ptr<void> source;
        size_t valid = 0;
        alignas(64) std::array<uint8_t, idroid::vm::kPage> bytes{};
        // Allocate a session page only when the file is exported. Keep the
        // zero padding private to the page, even after a later file write.
        std::shared_ptr<void> transport;
        void refresh() {
            std::memcpy(bytes.data(), source.get(), valid);
            if (transport) std::memcpy(transport.get(), bytes.data(), valid);
        }
    };
    std::vector<std::weak_ptr<ReadTail>> readTails;

    // VFS writes through another descriptor must also reach the padded
    // bytes backed by the file, even after close, rename or descriptor reuse.
    void refreshTails(HANDLE handle) {
        if (readTails.empty()) return;
        FILE_ID_INFO id{};
        if (!GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof id)) return;
        std::erase_if(readTails, [&](const auto& weak) {
            auto page = weak.lock();
            if (!page) return true;
            if (page->id.VolumeSerialNumber == id.VolumeSerialNumber &&
                !std::memcmp(&page->id.FileId, &id.FileId, sizeof id.FileId)) page->refresh();
            return false;
        });
    }

    static constexpr FileId appDirectory{0, 3}; // device 0 also holds null and console
    static constexpr FileId passwdId{0, 4};
    static constexpr FileId hostsId{0, 5};
    static constexpr FileId randomId{0, 6};
    static constexpr FileId urandomId{0, 7};
    static constexpr std::string_view randomPath = "/dev/random", urandomPath = "/dev/urandom";

    static uint64_t randomInode(std::string_view name) {
        return name == randomPath ? randomId.second : name == urandomPath ? urandomId.second : 0;
    }
    static constexpr std::string_view hosts = "127.0.0.1 localhost\n::1 localhost\n";
    // Darwin's file-based account lookup needs a home for the mobile UID.
    // The records live entirely in the guest and never name Windows users.
    static constexpr std::string_view passwd =
        "root:*:0:0:System Administrator:/var/root:/bin/sh\n"
        "mobile:*:501:501:Mobile User:/Data:/bin/sh\n";
    uint64_t executableInode = 0;

    static DWORD readContents(std::string_view bytes, uint64_t offset, void* dest, DWORD length) {
        if (offset >= bytes.size() || !length) return 0;
        auto count = std::min<size_t>(length, bytes.size() - offset);
        std::memcpy(dest, bytes.data() + offset, count);
        return DWORD(count);
    }

    static Result failure() {
        using namespace idroid::darwin;
        switch (GetLastError()) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return {ENOENT_, true};
        case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return {EEXIST_, true};
        case ERROR_SHARING_VIOLATION: case ERROR_ACCESS_DENIED: return {EACCES_, true};
        case ERROR_DISK_FULL: return {ENOSPC_, true};
        default: return {EIO_, true};
        }
    }

public:
    std::chrono::steady_clock::time_point executionDeadline = std::chrono::steady_clock::time_point::max();
    static FILE_ID_INFO identity(const std::filesystem::path& path) {
        auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open loader file for metadata");
        FILE_ID_INFO info{};
        auto ok = GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof info);
        CloseHandle(handle);
        if (!ok) throw std::runtime_error("cannot determine loader file identity");
        return info;
    }
    Files() = default;
    Files(const Files&) = delete;
    Files& operator=(const Files&) = delete;
    ~Files() {
        while (!files.empty()) close(files.begin()->first);
        if (bootData && hasSystemData() && mounts.init && !mounts.systemParent &&
            InterlockedCompareExchange(&bootData->persistedDirty, 0, 0)) {
            BootMemory::FileLock lock(*bootData);
            if (lock.owner && InterlockedCompareExchange(&bootData->persistedDirty, 0, 0)) {
                const char* err = nullptr;
                DWORD winErr = 0;
                if (!BootMemoryPersistence::saveLocked(mounts.systemData, *bootData, true, &err,
                                                       ensureSystemDataDirId(), &winErr))
                    logPersistFailure(err, winErr);
            }
        }
    }
    void mount(const Mounts& paths) {
        if (!paths.fileLimits.valid()) throw std::runtime_error("invalid guest file limits");
        mountRoots.clear();
        mounts = paths;
        containerBypass = false;
        fileGrants.entries.clear();
        exceptionGrants.entries.clear();
        systemDataDirId = {};
        hasSystemDataDirId = false;
        // Fresh data volumes use tzinit's system dataset until there is
        // an updated timezone asset. Never create host symbolic links.
        auto regular = [&](std::string_view path) {
            std::wstring host;
            if (Mounts::resolve(paths.sysroot, path, host)) return false;
            auto attrs = GetFileAttributesW(host.c_str());
            return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
        };
        auto absent = [&](std::string_view path) {
            std::wstring host;
            if (Mounts::resolve(paths.systemData, path, host)) return false;
            if (GetFileAttributesW(host.c_str()) != INVALID_FILE_ATTRIBUTES) return false;
            const auto error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        };
        systemTimezone = hasSystemData() && absent("db/timezone/tz_latest") &&
                         absent("db/timezone/zoneinfo") && absent("db/timezone/icutz") &&
                         absent("db/timezone/localtime") && regular("usr/share/zoneinfo.default/+VERSION") &&
                         regular("usr/share/zoneinfo.default/America/Los_Angeles") &&
                         regular("usr/share/icu/icutzformat.txt");
        cwd = hasHome() ? "/Data" : "/";
        if (paths.systemMode() && !paths.systemCwd.empty()) cwd = paths.systemCwd;
        if (paths.systemParent) {
            using namespace idroid::darwin;
            if (!validBootFiles(paths.systemFiles)) throw std::runtime_error("invalid inherited guest descriptors");
            files.clear();
            for (auto file : paths.systemFiles) {
                auto mode = file.flags & O_ACCMODE_;
                File entry{nullptr, mode != O_WRONLY_, mode != O_RDONLY_, false, uint8_t(file.console),
                           file.console ? "/dev/console" : "/dev/null", file.flags};
                entry.description->nonblocking = (file.flags & O_NONBLOCK_) != 0;
                files.emplace(file.fd, std::move(entry));
            }
        }
        if (hasHome() && !mounts.sysroot.empty()) known[passwdId] = "/etc/passwd";
        if (paths.network != NetworkMode::off) known[hostsId] = "/etc/hosts";
        known[randomId] = randomPath;
        known[urandomId] = urandomPath;
        for (auto name : mounts.runtimeLibraries)
            remember(mounts.runtime / name, std::string(Mounts::runtimeRoot) + std::string(name));
        if (standaloneApp()) {
            known[appDirectory] = "/App";
            executableInode = remember(mounts.executable, mounts.executableName).second;
        }
    }
    struct SpawnFile {
        uint32_t flags;
        uint8_t console;
        bool synthetic, guarded, explicitInherit = false;
    };
    enum class Transfer { spawn, exec };
    std::map<uint32_t, SpawnFile> spawnFiles(Transfer transfer) const {
        std::map<uint32_t, SpawnFile> snapshot;
        for (auto& [fd, file] : files) {
            if (transfer == Transfer::spawn && (file.flags & idroid::darwin::O_CLOFORK_)) continue;
            bool synthetic = !file.handle && !file.guardFlags &&
                (file.name == "/dev/null" || file.name == "/dev/console");
            uint32_t flags = file.flags & ~idroid::darwin::O_NONBLOCK_;
            if (file.description->nonblocking) flags |= idroid::darwin::O_NONBLOCK_;
            snapshot.emplace(uint32_t(fd), SpawnFile{flags, file.console, synthetic, file.guardFlags != 0});
        }
        return snapshot;
    }
    const std::string& currentDirectory() const { return cwd; }
    bool spawnAtDefaultDirectory() const { return cwd == (hasHome() ? "/Data" : "/"); }
    static bool validBootFiles(std::span<const BootDescriptor> descriptors) {
        using namespace idroid::darwin;
        if (descriptors.size() > maxBootDescriptors) return false;
        uint32_t last = 0;
        bool first = true;
        for (auto file : descriptors) {
            if ((!first && file.fd <= last) || file.fd >= descriptorLimit || file.console > 2 ||
                (file.flags & ~BootDescriptor::allowedFlags) ||
                (file.flags & O_ACCMODE_) == O_ACCMODE_) return false;
            first = false;
            last = file.fd;
        }
        return true;
    }
    static constexpr uint32_t spawnDescriptorLimit() { return descriptorLimit; }
    bool hasHome() const { return !mounts.home.empty(); }
    bool systemMode() const { return mounts.systemMode(); }
    bool hasSystemData() const { return systemMode() && !mounts.systemData.empty(); }
    bool inTccSandbox() const { return tccSandbox; }
    Result applyTccSandbox() {
        using namespace idroid::darwin;
        if (!hasSystemData() || tccSandbox) return {EPERM_, true};
        // Do not carry an open data volume handle into the restricted state.
        for (const auto& [fd, file] : files)
            if (file.handle && !file.readOnlyMount) return {EBUSY_, true};
        tccSandbox = true;
        return {0};
    }
    file_extensions::Active fileGrants;
    bool sandboxAllowsWrite(uint64_t fd) const {
        auto it = files.find(fd);
        return it != files.end() && (!tccSandbox || tccStorage(it->second.name)) &&
               containerAllows(it->second.name, true);
    }
    bool inDataGroup(uint32_t gid) const {
        const auto& c = mounts.credentials;
        auto groups = std::span(c.groups).first(c.groupCount);
        return std::ranges::find(groups, gid) != groups.end();
    }
    bool standaloneApp() const {
        return mounts.bundle.empty() && !mounts.executable.empty() && mounts.executableName.starts_with(Mounts::app);
    }
    bool hasRuntime() const { return !mounts.runtime.empty(); }

    FileId remember(const std::filesystem::path& file, const std::string& guest) {
        return remember(identity(file), guest);
    }
    FileId remember(const FILE_ID_INFO& info, const std::string& guest) {
        FileId id{guestDevice(uint32_t(info.VolumeSerialNumber), guest), 0};
        std::memcpy(&id.second, info.FileId.Identifier, sizeof id.second);
        if (guest.starts_with('/')) known[id] = guest;
        return id;
    }
    const std::string* pathFor(uint32_t device, uint64_t inode) const {
        auto it = known.find({device, inode});
        return it == known.end() ? nullptr : &it->second;
    }

private:
    static constexpr uint32_t uniqueOpen = 0x2000; // XNU O_UNIQUE
    static constexpr uint32_t syncOpen = 0x80; // XNU O_SYNC
    static constexpr uint32_t executeOnly = 0x40000000; // XNU O_EXEC, part of O_SEARCH

    static bool within(std::string_view path, std::string_view root) {
        return path.starts_with(root) && (path.size() == root.size() || path[root.size()] == '/');
    }
    static constexpr std::string_view guarded[] = {
        "/private/var/mobile/Containers/Data/Application", "/private/var/containers/Data/Application",
        "/private/var/mobile/Containers/Data/PluginKitPlugin", "/private/var/keybags", "/private/var/Keychains"
    };
    static bool withinNt(std::string_view path, std::string_view root) {
        return path.size() >= root.size() && (path.size() == root.size() || path[root.size()] == '/') &&
               !_strnicmp(path.data(), root.data(), root.size());
    }
    bool restricted() const {
        return mounts.credentials.uid && !containerBypass && !mounts.sandboxContainer.empty();
    }
    // File extensions never replace the mount, traversal, ACL or TCC checks.
    bool containerAllows(std::string_view name, bool write) const {
        if (!restricted() || !within(name, Mounts::systemDataRoot) ||
            within(name, mounts.sandboxContainer)) return true;
        // A DOS short name must not select a protected tree. Allow unrelated
        // filenames with a tilde inside an application's own documents.
        if (auto pos = name.find('~'); pos != name.npos && pos + 1 < name.size() &&
            name[pos + 1] >= '0' && name[pos + 1] <= '9') {
            auto parent = name.substr(0, name.rfind('/', pos));
            for (auto root : guarded)
                if (withinNt(root, parent) || withinNt(parent, root)) return false;
        }
        for (auto root : guarded) {
            if (!withinNt(name, root)) continue;
            const bool vault = root.ends_with("/keybags") || root.ends_with("/Keychains");
            if (!vault && name.size() <= root.size() + 1) return !write;
            return fileGrants.allows(name, write) || (!vault && exceptionGrants.allows(name, write));
        }
        return true;
    }
    // A conservative subset of the 24C69 profile. Match guest paths after
    // alias and dirfd resolution, before any host lookup. The usual traversal,
    // reparse, ownership and ACL checks still apply inside these directories.
    static bool tccStorage(std::string_view name) {
        return within(name, "/private/var/mobile/Library/TCC") ||
               within(name, "/private/var/mobile/tmp/com.apple.tccd") ||
               within(name, "/private/var/tmp/com.apple.tccd");
    }
    std::string_view dataRoot() const {
        return hasSystemData() ? Mounts::systemDataRoot : Mounts::data.substr(0, Mounts::data.size() - 1);
    }
    const std::filesystem::path& dataDirectory() const {
        return hasSystemData() ? mounts.systemData : mounts.home;
    }
    std::string_view dataRelative(std::string_view path) const {
        return path.substr(std::min(path.size(), dataRoot().size() + 1));
    }

    static constexpr uint32_t apfsVolumeType = 0x1a;
    std::string_view volumeRoot(std::string_view path) const {
        for (auto name : {std::string_view("/App"), dataRoot(), std::string_view("/Runtime")})
            if (within(path, name)) return name;
        return "/";
    }

    uint32_t volumeType(std::string_view root) const {
        return mounts.systemMode() && (root == "/" || root == Mounts::systemDataRoot) ? apfsVolumeType : 1;
    }

    struct Alias { std::string_view path, target; bool data; };
    static constexpr Alias aliases[] = {
        {"/var", "private/var", false}, {"/etc", "private/etc", false},
        {"/tmp", "private/var/tmp", false},
        {"/Library/Keychains", "../private/var/Keychains", true},
        {"/Library/Preferences", "../private/var/preferences", true},
        {"/Library/Managed Preferences/mobile", "../../private/var/Managed Preferences/mobile", true},
        // D27AP 24C69. Preserve the literal double slash for readlink.
        {"/System/Library/CoreServices/CoreGlyphs.bundle",
         "../PrivateFrameworks/SFSymbols.framework//CoreGlyphs.bundle", false},
        {"/System/Library/CoreServices/CoreGlyphsPrivate.bundle",
         "../PrivateFrameworks/SFSymbols.framework//CoreGlyphsPrivate.bundle", false},
        {"/System/Library/CoreServices/CoreGlyphsPriority.bundle",
         "../PrivateFrameworks/SFSymbols.framework//CoreGlyphsPriority.bundle", false}
    };
    Result normalize(std::string_view path, int32_t dir, std::string& name,
                     std::string_view* link = nullptr, const Alias** leaf = nullptr) const {
        using namespace idroid::darwin;
        if (path.empty()) return {ENOENT_, true};
        if (!path.starts_with('/')) {
            if (dir != AT_FDCWD_) {
                if (dir < 0 || !files.contains(dir)) return {EBADF_, true};
                auto& file = files.at(dir);
                if (!(file.flags & O_DIRECTORY_)) return {ENOTDIR_, true};
                name = file.name;
            } else name = cwd;
            if (path != ".") {
                if (!name.ends_with('/')) name += '/';
                name += path;
            }
        } else name = path;
        if (name.size() >= idroid::path::kMax) return {ENAMETOOLONG_, true};
        // Darwin treats repeated separators as one. Normalize before mount
        // selection so //App and //Data cannot fall through to the sysroot.
        size_t used = 0;
        for (auto ch : name)
            if (ch != '/' || !used || name[used - 1] != '/') name[used++] = ch;
        name.resize(used);
        // Preserve Darwin's root aliases without following host symlinks.
        if (mounts.systemMode()) {
            for (const auto& alias : aliases) {
                if ((alias.data && !hasSystemData()) || !within(name, alias.path)) continue;
                auto dest = alias.target;
                if (!hasSystemData() && alias.path == "/tmp") dest = "private/tmp";
                if (name == alias.path) {
                    if (link) *link = dest;
                    if (leaf) *leaf = &alias;
                }
                // Resolve only the fixed link text relative to its directory.
                // Never accept ".." from a guest component or follow an NT link.
                auto parent = alias.path.rfind('/');
                while (dest.starts_with("../")) {
                    if (!parent) return {EINVAL_, true};
                    parent = alias.path.rfind('/', parent - 1);
                    dest.remove_prefix(3);
                }
                name.replace(parent + 1, alias.path.size() - parent - 1, dest);
                if (auto doubled = dest.find("//"); doubled != dest.npos)
                    name.erase(parent + 1 + doubled, 1);
                break;
            }
            if (systemTimezone && bootData) {
                // The timezone service reads the literal guest targets as
                // well as opening their children. Only follow fixed aliases
                // towards read-only firmware, never a guest-supplied path.
                if (within(name, "/usr/share/zoneinfo")) {
                    if (link && name == "/usr/share/zoneinfo") *link = "/var/db/timezone/zoneinfo";
                    name.replace(0, std::string_view("/usr/share/zoneinfo").size(), zones[0].path);
                } else if (name == "/private/etc/localtime") {
                    if (link) *link = "/var/db/timezone/localtime";
                    name = zones[2].path;
                }
                if (within(name, "/private/var/db/timezone")) {
                    const auto active = InterlockedCompareExchange(&bootData->timezoneLinks, 0, 0);
                    for (auto zone : zones) {
                        zone = activeZone(zone, active);
                        if (!(active & zone.bit) || !within(name, zone.path)) continue;
                        if (link && link->empty() && name == zone.path) *link = zone.target;
                        name.replace(0, zone.path.size(), zone.resolved);
                        break;
                    }
                }
            }
            if (auto image = Mounts::systemImagePath(name); image != name) {
                if (link) *link = image.substr(image.rfind('/') + 1);
                name = image;
            }
        }
        if (name.size() >= idroid::path::kMax) return {ENAMETOOLONG_, true};
        if (hasSystemData() && within(name, Mounts::systemDataRoot)) {
            auto relative = dataRelative(name);
            auto first = relative.substr(0, relative.find('/'));
            if (BootMemoryPersistence::isReservedHostName(first)) return {EACCES_, true};
        }
        if (hasSystemData() && within(name, Mounts::systemDataRoot) && mounts.credentials.uid &&
            mounts.credentials.uid != 64) {
            // Keep the private system daemon's directory out of unrelated
            // guest accounts. Reject alternate NT case and short names too.
            auto relative = dataRelative(name);
            auto first = relative.substr(0, relative.find('/'));
            auto tail = first.find('~');
            if (first.size() <= 8 && tail != first.npos && tail && tail + 1 < first.size() &&
                first.find_first_not_of("0123456789", tail + 1) == first.npos) return {EACCES_, true};
            if (!first.empty()) {
                wchar_t component[255];
                auto n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, first.data(), int(first.size()),
                                             component, int(std::size(component)));
                if (!n || CompareStringOrdinal(component, n, L"Keychains", 9, TRUE) == CSTR_EQUAL)
                    return {EACCES_, true};
            }
        }
        return {0};
    }

    Result dataPath(std::string_view path, int32_t dir, std::string& name, bool directory) const {
        using namespace idroid::darwin;
        auto result = normalize(path, dir, name);
        if (result.error) return result;
        if (!within(name, dataRoot())) return {EROFS_, true};
        if (!containerAllows(name, true)) return {EACCES_, true};
        if (tccSandbox && !tccStorage(name)) return {EACCES_, true};
        if (dataRelative(name).empty()) return {EBUSY_, true};
        if (dataDirectory().empty()) return {ENOENT_, true};
        if (name.back() == '/') {
            if (!directory) return {ENOTDIR_, true};
            name.pop_back();
        }
        return {0};
    }

public:
    const auto& sandboxContainer() const { return mounts.sandboxContainer; }
    void setSandboxContainer(std::string path) { mounts.sandboxContainer = std::move(path); }
    void setContainerBypass(bool value) { containerBypass = value; }
    bool bypassesContainer() const { return containerBypass || !mounts.credentials.uid; }
    void addSandboxException(std::string_view subject, bool write) {
        if (exceptionGrants.entries.size() >= file_extensions::maxHandles) return;
        std::string path;
        if (!subject.starts_with('/') || subject.find('\\') != subject.npos ||
            normalize(subject, idroid::darwin::AT_FDCWD_, path).error) return;
        if (path.size() > 1 && path.ends_with('/')) path.pop_back();
        if (path.find("/../") != path.npos || path.ends_with("/..") || path.find(':') != path.npos) return;
        file_extensions::Grant g{write ? "files.read-write" : "files.read", std::move(path)};
        exceptionGrants.entries.emplace(exceptionGrants.entries.size(), std::move(g));
    }
    Result sandboxCheck(std::string_view subject, bool write, bool existence) const {
        using namespace idroid::darwin;
        // A failed lookup still needs a policy answer. Resolve dot segments
        // lexically for probes only, without ever walking an NT parent.
        std::string canonical;
        if (subject.starts_with('/')) {
            while (!subject.empty()) {
                subject.remove_prefix(1);
                auto part = subject.substr(0, subject.find('/'));
                subject.remove_prefix(part.size());
                if (part.empty() || part == ".") continue;
                if (part == "..") {
                    if (!canonical.empty()) canonical.resize(canonical.rfind('/'));
                } else {
                    canonical += '/';
                    canonical += part;
                }
            }
            if (canonical.empty()) canonical = "/";
            subject = canonical;
        }
        std::string path;
        if (auto r = normalize(subject, AT_FDCWD_, path); r.error) return r;
        if (existence && restricted() && within(path, "/Applications") &&
            !fileGrants.allows(path, false) && !exceptionGrants.allows(path, false))
            return {EPERM_, true};
        return {uint64_t(!containerAllows(path, write))};
    }
    Result extensionSubject(std::string_view subject, std::string& path, bool write) const {
        using namespace idroid::darwin;
        if (!subject.starts_with('/') || subject.find('\\') != subject.npos) return {EINVAL_, true};
        // Keep the mount's strict traversal rules. Canonicalize only fixed
        // Darwin aliases and harmless separators before signing the path.
        auto r = normalize(subject, AT_FDCWD_, path);
        if (r.error) return r;
        if (path.size() > 1 && path.back() == '/') path.pop_back();
        if (path == "/" || within(path, "/dev") || !containerAllows(path, write)) return {EACCES_, true};
        if (restricted()) {
            for (auto root : guarded)
                if (withinNt(root, path)) return {EACCES_, true};
        }
        return {0};
    }
    // realpath walks each component with FSOPT_NOFOLLOW before readlink.
    // Only the fixed guest aliases have this identity, never a host link.
    std::string_view aliasStatus(std::string_view path, int32_t dir, idroid::darwin::stat64_& out) const {
        if (!hasSystemData()) return {};
        const auto leafName = path.substr(path.rfind('/') + 1);
        if (leafName != "." && std::ranges::none_of(aliases, [&](const Alias& a) {
                return a.path.substr(a.path.rfind('/') + 1) == leafName;
            })) return {};
        const Alias* alias = nullptr;
        std::string name;
        if (normalize(path, dir, name, nullptr, &alias).error || !alias) return {};
        out.dev = int32_t(guestDevice(0, alias->path));
        out.ino = 0x616c0000u + (alias - aliases);
        out.mode = 0120777;
        out.nlink = 1;
        out.size = alias->target.size();
        return alias->path;
    }
    uint32_t aliasVolumeType() const { return volumeType("/"); }
    Result readLink(std::string_view path, int32_t dir, std::string_view& target) {
        using namespace idroid::darwin;
        target = {};
        std::string name;
        auto result = normalize(path, dir, name, &target);
        if (result.error || !target.empty()) return result;
        // Resolve through the normal VFS, including all mount and reparse
        // point checks. A missing leaf and a non-link have distinct errors.
        auto fd = open(name, 0, true);
        if (fd.error) return fd;
        close(fd.value);
        return {EINVAL_, true};
    }
    static constexpr uint64_t descriptorLimit = Mounts::FileLimits::capacity;
    Mounts::FileLimits limits() const { return mounts.fileLimits; }
    bool diskThrottled() const { return mounts.throttleDisk; }
    void throttleDisk(bool enabled) { mounts.throttleDisk = enabled; }
    uint32_t creationMask() const { return mounts.creationMask; }
    uint32_t setCreationMask(uint32_t value) {
        return std::exchange(mounts.creationMask, value & 0777u);
    }
    uint16_t creationMode(uint32_t requested) const {
        return uint16_t(requested & 0777u & ~mounts.creationMask);
    }
    Result setLimits(Mounts::FileLimits next, bool privileged) {
        using namespace idroid::darwin;
        if (!next.valid()) return {EINVAL_, true};
        if (next.hard > limits().hard && !privileged) return {EPERM_, true};
        mounts.fileLimits = next;
        return {0};
    }
private:
    std::vector<uint64_t> generations = std::vector<uint64_t>(descriptorLimit);
    // Lowering the soft limit leaves high-numbered descriptors open.
    uint64_t freeDescriptor(uint64_t fd = 0) const {
        for (auto it = fd ? files.lower_bound(fd) : files.begin();
             it != files.end() && it->first == fd; ++it) ++fd;
        return fd;
    }
public:
    uint64_t generation(uint64_t fd) const { return fd < descriptorLimit ? generations[fd] : 0; }
    enum class Change { mkdir, unlink, rmdir };
    Result setTimes(std::string_view path, const FILETIME& accessed, const FILETIME& modified) {
        using namespace idroid::darwin;
        std::string name;
        auto result = dataPath(path, AT_FDCWD_, name, false);
        if (result.error) return result;
        // Keep the verified parent chain open until the timestamp update
        // completes. The leaf must also pass the link and device checks.
        mutations::Path item(hasSystemData());
        if (int e = item.resolve(dataDirectory(), dataRelative(name), nullptr, false, directoryCheck(false)))
            return {uint32_t(e), true};
        mutations::Item leaf;
        if (int e = mutations::open(item.parent, item.leaf, FILE_WRITE_ATTRIBUTES, FILE_OPEN, 0,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, leaf.handle, leaf.info))
            return {uint32_t(e), true};
        return SetFileTime(leaf.handle, nullptr, &accessed, &modified) ? Result{0} : failure();
    }

    bool timezoneLinkStatus(std::string_view path, idroid::darwin::stat64_& out) const {
        if (!systemTimezone || !bootData) return false;
        for (auto zone : zones) {
            if (path != zone.path && path != zone.path.substr(8)) continue;
            const auto active = InterlockedCompareExchange(&bootData->timezoneLinks, 0, 0);
            zone = activeZone(zone, active);
            if (!(active & zone.bit)) return false;
            out.mode = 0120777;
            out.ino = 0x747a0000u + zone.bit;
            out.nlink = 1;
            out.size = zone.target.size();
            return true;
        }
        return false;
    }
    Result timezoneLink(std::string_view target, std::string_view path) {
        using namespace idroid::darwin;
        if (!systemTimezone || !bootData || mounts.credentials.uid) return {ENOTSUP_, true};
        for (auto zone : zones) {
            if (path != zone.path && path != zone.path.substr(8)) continue;
            if (target != zone.target) return {ENOTSUP_, true};
            std::wstring host;
            if (Mounts::resolve(mounts.systemData, "db/timezone", host)) return {EACCES_, true};
            auto attrs = GetFileAttributesW(host.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) return {ENOENT_, true};
            if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return {ENOTDIR_, true};
            BootMemory::FileLock lock(*bootData);
            if (!lock.owner) return {EAGAIN_, true};
            if (zone.bit == zones[2].bit && (bootData->timezoneLinks & localtimeMask)) return {EEXIST_, true};
            if (InterlockedOr(&bootData->timezoneLinks, zone.bit) & zone.bit) return {EEXIST_, true};
            persistDataIdentityLocked(true, true);
            return {0};
        }
        return {ENOTSUP_, true};
    }
    bool reserveOwnerLocked() {
        return bootData && hasSystemData() &&
            BootMemoryPersistence::reserveOwnerLocked(mounts.systemData, *bootData);
    }
    // With a full table, check the pinned name before the expensive dead-owner
    // sweep. An existing leaf needs no new owner. Reopen it with FILE_OPEN so
    // even a concurrent removal cannot create an object without metadata.
    int prepareCreateLocked(const mutations::Path& item, ULONG& disposition) {
        using namespace idroid::darwin;
        if (bootData->ownerCount < BootMemory::ownerLimit) return 0;
        mutations::Item existing;
        const int e = existing.lookup(item, true);
        if (e == ENOENT_) return reserveOwnerLocked() ? 0 : ENOSPC_;
        if (e) return e;
        if (disposition == FILE_CREATE) return EEXIST_;
        disposition = FILE_OPEN;
        return 0;
    }
    // The host-backed data volume never reclaims guest files as cache.
    // Only an owner (or root) may confirm that an existing item is pinned.
    Result clearDataPurgeable(uint64_t fd) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        if (readOnlyMount(fd)) return {EROFS_, true};
        if (!sandboxAllowsWrite(fd)) return {EACCES_, true};
        if (!bootData || !systemDataFile(fd) || files.at(fd).description->anonymousTemp)
            return {ENOTSUP_, true};
        BootMemory::FileOwner key{};
        stat64_ info{};
        if (auto r = stat(fd, info, &key); r.error) return r;
        BootMemory::FileLock lock(*bootData);
        if (!lock.owner) return {EAGAIN_, true};
        const auto owner = bootData->findOwner(key);
        const auto uid = mounts.credentials.uid;
        if (uid && (!owner || owner->uid != uid)) return {EPERM_, true};
        return {0};
    }
    Result setStandaloneBirthTime(uint64_t fd, uint32_t mode, idroid::darwin::timespec_ time) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        if (readOnlyMount(fd)) return {EROFS_, true};
        if (systemMode() || device(fd) || !files.at(fd).handle || !within(guestPath(fd), dataRoot()))
            return {ENOTSUP_, true};
        stat64_ info{};
        if (auto r = stat(fd, info); r.error) return r;
        if ((info.mode & 0170000) != 0100000 || (info.mode & 07777) != (mode & 07777))
            return {ENOTSUP_, true};
        constexpr int64_t epoch = 11644473600, frequency = 10000000;
        if (time.nsec < 0 || time.nsec >= 1000000000) return {EINVAL_, true};
        if (time.sec < -epoch || time.sec > (INT64_MAX - time.nsec / 100) / frequency - epoch)
            return {EOVERFLOW_, true};
        // Foundation converts NSDate back to nanoseconds. Truncate the
        // fractional Windows tick just as the file system does.
        auto ticks = (time.sec + epoch) * frequency + time.nsec / 100;
        if (!ticks) return {EINVAL_, true};
        FILETIME created{};
        std::memcpy(&created, &ticks, sizeof created);
        auto h = ReOpenFile(files.at(fd).handle, FILE_WRITE_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
        if (h == INVALID_HANDLE_VALUE) return failure();
        auto result = SetFileTime(h, &created, nullptr, nullptr) ? Result{0} : failure();
        CloseHandle(h);
        return result;
    }

    Result setDataMode(uint64_t fd, uint32_t mode, const idroid::darwin::timespec_* birth = nullptr,
                       const BootMemory::FinderInfo* finder = nullptr) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        if (readOnlyMount(fd)) return {EROFS_, true};
        if (!sandboxAllowsWrite(fd)) return {EACCES_, true};
        if (!bootData || !systemDataFile(fd) || (mode & 07000)) return {ENOTSUP_, true};
        if (birth && (birth->nsec < 0 || birth->nsec >= 1000000000)) return {EINVAL_, true};
        BootMemory::FileOwner key{};
        stat64_ info{};
        if (auto result = stat(fd, info, &key); result.error) return result;
        BootMemory::FileLock lock(*bootData);
        if (!lock.owner) return {EAGAIN_, true};
        auto owner = bootData->findOwner(key);
        auto uid = mounts.credentials.uid;
        // Caller-relative stat defaults never confer permission to chmod.
        if (uid && (!owner || uid != owner->uid)) return {EPERM_, true};
        if (birth && !owner) return {EPERM_, true};
        if (!owner) {
            if (!reserveOwnerLocked()) return {ENOSPC_, true};
            key.uid = uid;
            key.gid = mounts.credentials.gid;
            owner = bootData->insertOwner(key);
            if (!owner) return {ENOSPC_, true};
        }
        const uint16_t nextMode = uint16_t(mode & 0777);
        if (birth) {
            static_assert(sizeof(*birth) == 16);
            // Allocate all needed slots before publishing any change.
            auto old = bootData->identityFor(*owner, BootMemory::birthTime);
            auto date = bootData->identityFor(*owner, BootMemory::birthTime, true);
            if (!date) return {ENOSPC_, true};
            if (finder && std::ranges::any_of(*finder, [](uint8_t b) { return b != 0; })) {
                auto field = bootData->identityFor(*owner, BootMemory::finderInfo, true);
                if (!field) {
                    if (!old) bootData->removeIdentity(*owner, BootMemory::birthTime);
                    return {ENOSPC_, true};
                }
                field->present = true;
                field->length = sizeof(*finder);
                std::memcpy(field->bytes, finder->data(), sizeof(*finder));
            } else if (finder) bootData->removeIdentity(*owner, BootMemory::finderInfo);
            date->present = true;
            date->length = sizeof(*birth);
            std::memcpy(date->bytes, birth, sizeof(*birth));
        } else if (owner->modeSet && owner->privateMode == nextMode) return {0};
        owner->privateMode = nextMode;
        owner->modeSet = true;
        persistDataIdentityLocked(true);
        return {0};
    }
    using GroupAcl = BootMemory::GroupAcl;
    Result setDirectoryAcl(uint64_t fd, GroupAcl acl) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        if (readOnlyMount(fd)) return {EROFS_, true};
        if (!bootData || !systemDataFile(fd)) return {ENOTSUP_, true};
        if (mounts.credentials.uid) return {EPERM_, true};
        BootMemory::FileOwner key{};
        stat64_ info{};
        if (auto result = stat(fd, info, &key); result.error) return result;
        if ((info.mode & 0170000) != 0040000) return {ENOTSUP_, true};
        BootMemory::FileLock lock(*bootData);
        if (!lock.owner) return {EAGAIN_, true};
        auto owner = bootData->findOwner(key);
        const bool inserted = !owner;
        if (!owner) {
            if (!reserveOwnerLocked()) return {ENOSPC_, true};
            owner = bootData->insertOwner(key);
            if (!owner) return {ENOSPC_, true};
        }
        if (!inserted && owner->acl == acl) return {0};
        owner->acl = acl;
        persistDataIdentityLocked(true);
        return {0};
    }
    int directoryAccess(const BootMemory::FileOwner& owner, uint32_t mutation) const {
        using namespace idroid::darwin;
        if (!mounts.credentials.uid || !owner.hasMode()) return 0;
        const auto shift = mounts.credentials.uid == owner.uid ? 6 : inDataGroup(owner.gid) ? 3 : 0;
        auto allowed = owner.privateMode >> shift;
        auto grants = owner.acl.rights && inDataGroup(owner.acl.gid) ? owner.acl.rights : 0;
        if (!(allowed & 1) && !(grants & GroupAcl::search)) return EACCES_;
        if (mutation && !(allowed & 2) && (grants & mutation) != mutation) return EACCES_;
        return 0;
    }
    mutations::DirectoryCheck directoryCheck(uint32_t mutation, GroupAcl* inherited = nullptr) const {
        if (!bootData || !hasSystemData() || (!mounts.credentials.uid && !inherited)) return {};
        return [this, mutation, inherited](HANDLE handle, const BY_HANDLE_FILE_INFORMATION& info, bool parent) -> int {
            using namespace idroid::darwin;
            // Root needs only the immediate parent's inheritable ACL. Path
            // resolution still opens and validates every mutable ancestor.
            if (!parent && !mounts.credentials.uid) return 0;
            BootMemory::FileOwner key{};
            if (!GetFileInformationByHandleEx(handle, FileIdInfo, &key.id, sizeof key.id)) return mutations::error();
            std::memcpy(&key.created, &info.ftCreationTime, sizeof key.created);
            BootMemory::FileLock lock(*bootData);
            if (!lock.owner) return EAGAIN_;
            auto owner = bootData->findOwner(key);
            if (!owner) return 0;
            if (parent && inherited) *inherited = owner->acl.child(mutation == GroupAcl::addDirectory);
            return directoryAccess(*owner, parent ? mutation : 0);
        };
    }
    Result change(Change operation, std::string_view path, int32_t dir,
                  std::optional<uint16_t> mode = {}) {
        using namespace idroid::darwin;
        if (systemTimezone && bootData && operation == Change::unlink && !mounts.credentials.uid) {
            for (auto zone : zones) {
                if (path != zone.path && path != zone.path.substr(8)) continue;
                BootMemory::FileLock lock(*bootData);
                if (!lock.owner) return {EAGAIN_, true};
                const auto bits = zone.bit == zones[2].bit ? localtimeMask : zone.bit;
                if (InterlockedAnd(&bootData->timezoneLinks, ~bits) & bits) {
                    persistDataIdentityLocked(true, true);
                    return {0};
                }
            }
        }
        std::string name;
        auto result = dataPath(path, dir, name, operation != Change::unlink);
        if (result.error) return result;
        if (bootData && hasSystemData()) {
            if (operation != Change::mkdir) {
                auto e = mutations::remove(dataDirectory(), dataRelative(name), operation == Change::rmdir,
                                           true, directoryCheck(GroupAcl::deleteChild), &mountRoots);
                return {uint32_t(e), e != 0};
            }
            mutations::Path item(true);
            GroupAcl inherited;
            if (int e = item.resolve(dataDirectory(), dataRelative(name), &mountRoots, false,
                                     directoryCheck(GroupAcl::addDirectory, &inherited)))
                return {uint32_t(e), true};
            mutations::Item created;
            BootMemory::FileLock lock(*bootData);
            if (!lock.owner) return {EAGAIN_, true};
            ULONG disposition = FILE_CREATE;
            if (int e = prepareCreateLocked(item, disposition)) return {uint32_t(e), true};
            if (int e = mutations::open(item.parent, item.leaf, FILE_TRAVERSE, disposition, FILE_DIRECTORY_FILE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE, created.handle, created.info))
                return {uint32_t(e), true};
            BootMemory::FileOwner key{};
            if (!GetFileInformationByHandleEx(created.handle, FileIdInfo, &key.id, sizeof key.id)) return failure();
            std::memcpy(&key.created, &created.info.ftCreationTime, sizeof key.created);
            key.uid = mounts.credentials.uid;
            key.gid = mounts.credentials.gid;
            key.modeSet = mode.has_value();
            key.acl = inherited;
            key.privateMode = mode.value_or(0);
            bootData->insertOwner(key);
            persistDataIdentityLocked(false);
            return {0};
        }
        auto action = operation == Change::mkdir ? dataMkdir : operation == Change::rmdir ? dataRmdir : dataUnlink;
        auto error = action(dataDirectory(), dataRelative(name), hasSystemData());
        return {uint32_t(error), error != 0};
    }

private:
    Result swapBootFiles(std::string& oldName, std::string& newName) {
        using namespace idroid::darwin;
        namespace tx = mutations::txswap;
        mutations::Path paths[2]{mutations::Path(true), mutations::Path(true)};
        mutations::Item probes[2];
        // Check traversal first. The create right depends on the two pinned
        // objects, and must be checked on their common parent under FileLock.
        auto check = directoryCheck(GroupAcl::deleteChild);
        if (int e = paths[0].resolve(dataDirectory(), dataRelative(oldName), &mountRoots, false, check))
            return {uint32_t(e), true};
        if (int e = paths[1].resolve(dataDirectory(), dataRelative(newName), &mountRoots, false, check))
            return {uint32_t(e), true};
        BootMemory::FileLock lock(*bootData);
        if (!lock.owner) return {EAGAIN_, true};
        for (int i = 0; i < 2; ++i) {
            // No DELETE on a probe. TxF acquires that access inside the transaction.
            auto& probe = probes[i];
            if (int e = probe.lookup(paths[i], true)) return {uint32_t(e), true};
            BootMemory::FileOwner key{};
            if (!GetFileInformationByHandleEx(probe.handle, FileIdInfo, &key.id, sizeof key.id)) return failure();
            std::memcpy(&key.created, &probe.info.ftCreationTime, sizeof key.created);
            auto uid = mounts.credentials.uid;
            auto owner = bootData->findOwner(key);
            if (owner && owner->hasMode() && uid && uid != owner->uid) return {EACCES_, true};
        }
        if (int e = tx::checkParents(paths[0], paths[1])) return {uint32_t(e), true};
        const bool directories = probes[0].directory();
        if (directories != probes[1].directory()) return {ENOTSUP_, true};
        if (mounts.credentials.uid) {
            BootMemory::FileOwner key{};
            BY_HANDLE_FILE_INFORMATION info{};
            auto parent = paths[0].parent;
            if (!GetFileInformationByHandle(parent, &info) ||
                !GetFileInformationByHandleEx(parent, FileIdInfo, &key.id, sizeof key.id)) return failure();
            std::memcpy(&key.created, &info.ftCreationTime, sizeof key.created);
            if (auto owner = bootData->findOwner(key)) {
                auto rights = GroupAcl::deleteChild | (directories ? GroupAcl::addDirectory : GroupAcl::addFile);
                if (int e = directoryAccess(*owner, rights)) return {uint32_t(e), true};
            }
        }
        if (tx::same(probes[0].info, probes[1].info)) return {0};
        if (directories) {
            // Prepare every path update before commit. Relative opens on a
            // descriptor must still address the same directory after a swap.
            std::vector<std::pair<std::string*, std::string>> updates;
            auto track = [&](std::string& name) {
                if (within(name, oldName)) updates.emplace_back(&name, newName + name.substr(oldName.size()));
                else if (within(name, newName)) updates.emplace_back(&name, oldName + name.substr(newName.size()));
            };
            track(cwd);
            for (auto& [fd, file] : files) if (systemDataFile(fd)) track(file.name);
            for (auto& [id, path] : known) track(path);
            if (int e = mutations::transactionSwap(paths[0], paths[1], probes[0].info, probes[1].info))
                return {uint32_t(e), true};
            for (auto& [name, replacement] : updates) name->swap(replacement);
            return {0};
        }

        // Match the live file IDs, including descriptors opened via another alias.
        // Only an unshared, unguarded writer can temporarily release write access.
        File* attached[2]{};
        File* writer = nullptr;
        for (auto& [fd, file] : files) {
            if (!systemDataFile(fd) || (file.flags & O_DIRECTORY_)) continue;
            BY_HANDLE_FILE_INFORMATION info{};
            if (!GetFileInformationByHandle(file.handle, &info)) return failure();
            int index = tx::same(info, probes[0].info) ? 0 : tx::same(info, probes[1].info) ? 1 : -1;
            if (index < 0) continue;
            if (attached[index] || file.description.use_count() != 1 || file.guard || file.guardFlags)
                return {EBUSY_, true};
            attached[index] = &file;
            if (!file.writable) continue;
            if (writer || (file.flags & O_APPEND_) || file.description->usedOfdLocks) return {EBUSY_, true};
            writer = &file;
        }

        tx::WriterLease lease;
        if (writer) {
            int e = lease.suspend(writer->handle, writer->readable);
            if (e) return {uint32_t(e), true};
        }
        int error = mutations::transactionSwap(paths[0], paths[1], probes[0].info, probes[1].info);
        if (!error) {
            if (attached[0]) attached[0]->name.swap(newName);
            if (attached[1]) attached[1]->name.swap(oldName);
        }
        if (!lease.restore()) {
            // The original handle was closed. Retain only the metadata anchor.
            writer->writable = writer->readable = false;
            return {EIO_, true};
        }
        return {uint32_t(error), error != 0};
    }

public:
    Result rename(std::string_view from, int32_t source, std::string_view to, int32_t target, uint32_t flags,
                  mutations::RenameTiming* timing = nullptr) {
        using namespace idroid::darwin;
        constexpr uint32_t swap = 2, exclusive = 4, noFollowAny = 0x10;
        if (flags & ~(swap | exclusive | noFollowAny)) return {ENOTSUP_, true};
        if ((flags & swap) && (flags & exclusive)) return {EINVAL_, true};
        std::string oldName, newName;
        auto first = dataPath(from, source, oldName, false);
        if (first.error) return first;
        auto second = dataPath(to, target, newName, false);
        if (second.error) return second;
        if ((flags & swap) && bootData && hasSystemData()) return swapBootFiles(oldName, newName);
        auto error = dataRename(dataDirectory(), dataRelative(oldName), dataRelative(newName),
                                flags & exclusive, flags & swap, hasSystemData(), directoryCheck(GroupAcl::deleteChild),
                                directoryCheck(GroupAcl::addFile), directoryCheck(GroupAcl::addDirectory),
                                hasSystemData() ? &mountRoots : nullptr, timing,
                                hasSystemData() ? bootData.get() : nullptr);
        if (error) return {uint32_t(error), true};
        if (timing) timing->mark(timing->cleanup);
        // Relative operations on a directory descriptor follow that directory
        // after it (or one of its parents) has been renamed.
        auto prefix = oldName + "/";
        if (cwd == oldName || cwd.starts_with(prefix))
            cwd.replace(0, oldName.size(), newName);
        for (auto& [fd, file] : files)
            if (file.name == oldName || file.name.starts_with(prefix)) {
                file.description->createdPlaceholder = false;
                file.name.replace(0, oldName.size(), newName);
            }
        return {0};
    }

    // WSM duplicates a session-owned anonymous file into the host. Expose
    // only the requested access mode and reuse the shared mmap path.
    Result notificationCounters(uint32_t flags, auto& ports) {
        using namespace idroid::darwin;
        if (files.size() >= descriptorLimit) return {EMFILE_, true};
        if (flags & ~(O_RDWR_ | O_CREAT_ | O_EXCL_ | O_CLOEXEC_)) return {EINVAL_, true};
        bool write = (flags & O_ACCMODE_) == O_RDWR_;
        HANDLE handle = nullptr;
        auto error = ports.openNotificationMemory(write, flags & O_CREAT_, flags & O_EXCL_, handle);
        if (error) return {uint32_t(error), true};
        uint64_t fd = 0;
        while (files.contains(fd)) ++fd;
        files.emplace(fd, File{handle, true, write, false, 0, {}, (flags & O_ACCMODE_) | O_CLOEXEC_});
        return {fd};
    }
    Result sharedObject(std::shared_ptr<BootMemory> pool, const std::string& name, bool unlink,
                        uint32_t flags, uint32_t mode, const Mounts::Credentials& creds) {
        using namespace idroid::darwin;
        if (name.empty() || name.size() >= sizeof(BootMemory::Object::name)) return {EINVAL_, true};
        bool write = (flags & O_ACCMODE_) == O_RDWR_;
        if (!unlink && ((flags & ~(O_RDWR_ | O_CREAT_ | O_EXCL_ | O_CLOEXEC_)) ||
            ((flags & O_ACCMODE_) != O_RDONLY_ && !write))) return {EINVAL_, true};
        auto fd = freeDescriptor();
        if (!unlink && fd >= limits().soft) return {EMFILE_, true};
        BootMemory::Lock lock(*pool);
        if (!lock.owner) return {EAGAIN_, true};
        auto end = pool->objects + pool->count;
        auto object = std::find_if(pool->objects, end, [&](auto& item) { return name == item.name; });
        if (object == end) {
            if (unlink || !(flags & O_CREAT_)) return {ENOENT_, true};
            if (pool->count == std::size(pool->objects)) return {ENOSPC_, true};
            ++pool->count;
            std::memcpy(object->name, name.c_str(), name.size() + 1);
            object->uid = creds.uid;
            object->gid = creds.groups[0];
            object->mode = mode & 0777;
        } else if (unlink) {
            if (creds.uid && creds.uid != object->uid) return {EACCES_, true};
            // Keep storage alive for descriptors and mappings until boot teardown.
            object->name[0] = 0;
            return {0};
        } else {
            if ((flags & O_CREAT_) && (flags & O_EXCL_)) return {EEXIST_, true};
            auto last = creds.groups.begin() + creds.groupCount;
            unsigned shift = creds.uid == object->uid ? 6 :
                std::find(creds.groups.begin(), last, object->gid) != last ? 3 : 0;
            auto required = write ? 6u : 4u;
            if (creds.uid && ((object->mode >> shift) & required) != required) return {EACCES_, true};
        }
        File file{nullptr, true, write, false, 0, {}, (flags & O_ACCMODE_) | O_CLOEXEC_};
        file.description->pool = std::move(pool);
        file.description->object = object;
        files.emplace(fd, std::move(file));
        return {fd};
    }
    bool sharedObject(uint64_t fd) const {
        return files.contains(fd) && files.at(fd).description->object;
    }
    void setDataIdentity(std::shared_ptr<BootMemory> pool, const Mounts::Credentials& credentials, bool trace = false) {
        bootData = std::move(pool);
        mounts.credentials = credentials;
        if (bootData && hasSystemData() && mounts.init && !mounts.systemParent &&
            !InterlockedCompareExchange(&bootData->persistedLoaded, 0, 0)) {
            BootMemory::FileLock lock(*bootData);
            if (lock.owner && !bootData->persistedLoaded) {
                BootMemoryPersistence::load(mounts.systemData, *bootData, nullptr, true, trace);
                // fwprep seeds /var/db/timezone/localtime before tzinit runs.
                // Keep a saved guest choice and never create a Windows symlink.
                if (systemTimezone && !mounts.servicePolicy.empty() && !(bootData->timezoneLinks & localtimeMask)) {
                    std::wstring utc;
                    if (!Mounts::resolve(mounts.sysroot, "usr/share/zoneinfo.default/UTC", utc)) {
                        const auto attrs = GetFileAttributesW(utc.c_str());
                        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                            InterlockedOr(&bootData->timezoneLinks, zones[0].bit | BootMemory::utcDefault);
                    }
                }
                InterlockedExchange(&bootData->persistedLoaded, 1);
            }
        }
    }
    // Caller holds BootMemory::FileLock. Coalesces hot-path disk flushes
    // across all processes in the boot tree while preserving strict no-op
    // skipping, lock-free disk I/O under PersistLock, atomic temp-file
    // replacement, and durable shutdown flushing.
    bool persistDataIdentityLocked(bool durable, bool force = false) {
        if (!bootData || !hasSystemData()) return true;
        if (!durable && !force) {
            InterlockedIncrement64(&bootData->persistMutationSeq);
            InterlockedExchange(&bootData->persistedDirty, 1);
            return true;
        }
        const uint64_t now = GetTickCount64();
        const LONGLONG retryAfter = InterlockedCompareExchange64(&bootData->persistRetryAfterMs, 0, 0);
        if (!force && retryAfter != 0 && now < uint64_t(retryAfter)) {
            InterlockedIncrement64(&bootData->persistMutationSeq);
            InterlockedExchange(&bootData->persistedDirty, 1);
            return false;
        }
        const LONGLONG lastFlush = InterlockedCompareExchange64(&bootData->persistedLastFlushMs, 0, 0);
        if (!force && lastFlush != 0 && now - uint64_t(lastFlush) < BootMemoryPersistence::coalesceWindowMs) {
            if (InterlockedCompareExchange(&bootData->persistedDirty, 0, 0) != 0) {
                InterlockedIncrement64(&bootData->persistMutationSeq);
                return true;
            }
            if (BootMemoryPersistence::stateMatchesBaseline(mounts.systemData, *bootData, ensureSystemDataDirId()))
                return true;
            InterlockedIncrement64(&bootData->persistMutationSeq);
            InterlockedExchange(&bootData->persistedDirty, 1);
            return true;
        }
        const char* err = nullptr;
        DWORD winErr = 0;
        if (!BootMemoryPersistence::saveLocked(mounts.systemData, *bootData, true, &err,
                                               ensureSystemDataDirId(), &winErr)) {
            logPersistFailure(err, winErr);
            return false;
        }
        return true;
    }
    Result prepareSystemKeychainDirectory() {
        using namespace idroid::darwin;
        if (!mounts.init || !hasSystemData() || !bootData || mounts.credentials.uid)
            return {EPERM_, true};
        // The 24C69 data volume starts empty. Reproduce securityd's mkdir
        // before concurrent clients can create a root-owned directory.
        // Use a separate VFS context with no inherited descriptors. FILE_CREATE
        // leaves any existing directory, contents and owner untouched.
        Mounts volume;
        volume.init = true;
        volume.sysroot = mounts.sysroot;
        volume.systemData = mounts.systemData;
        Files creator;
        creator.mount(volume);
        creator.setDataIdentity(bootData, Mounts::Credentials{64, 64, 1, {64}});
        return creator.change(Change::mkdir, "/private/var/Keychains", AT_FDCWD_, 0700);
    }
    void setCacheImageLookup(std::function<uint64_t(std::string_view)> lookup) {
        cacheImageAddress = std::move(lookup);
    }
    Result createProtected(std::string_view path, uint32_t flags, uint16_t privateMode, int32_t dir,
                           BootMemory::ProtectionClass protection) {
        using namespace idroid::darwin;
        // A private app home can also service class D (no passcode
        // protection). Keep dataPath confinement and the host-backed
        // volume's mode/class restrictions below.
        if (systemMode() ? !hasSystemData() : !hasHome()) return {ENOTSUP_, true};
        std::string name;
        auto result = dataPath(path, dir, name, false);
        if (result.error) return result;
        if (!bootData && (privateMode != 0644 || protection != BootMemory::classD)) return {ENOTSUP_, true};
        return open(name, flags, false, AT_FDCWD_, privateMode, protection);
    }
    Result open(std::string_view path, uint32_t flags, bool metadata = false,
                int32_t dir = idroid::darwin::AT_FDCWD_, std::optional<uint16_t> privateMode = {},
                BootMemory::ProtectionClass protection = BootMemory::classD) {
        using namespace idroid::darwin;
        std::string name;
        std::string_view link;
        auto result = normalize(path, dir, name, flags & O_SYMLINK_ ? &link : nullptr);
        if (result.error) return result;
        // O_SYMLINK opens an ordinary file normally. A projected link would
        // require its own descriptor, never substitute the resolved target.
        // Host reparse points still go through the usual checked path walk.
        if (flags & O_SYMLINK_) {
            if (flags & (O_ACCMODE_ | O_CREAT_ | O_TRUNC_ | O_EXCL_ | O_APPEND_)) return {EINVAL_, true};
            if (!link.empty()) return {ENOTSUP_, true};
            flags &= ~O_SYMLINK_;
        }
        if (name.size() > 1 && name.back() == '/') {
            flags |= O_DIRECTORY_;
            name.pop_back();
        }
        path = name;
        auto fd = freeDescriptor();
        if (fd >= limits().soft) return {EMFILE_, true};
        const bool requireUnique = flags & uniqueOpen;
        flags &= ~uniqueOpen; // O_UNIQUE applies only to the initial lookup.
        auto mode = flags & O_ACCMODE_;
        const auto openLock = flags & (O_SHLOCK_ | O_EXLOCK_);
        if (openLock == (O_SHLOCK_ | O_EXLOCK_) ||
            (openLock && (metadata || (flags & (O_EVTONLY_ | executeOnly))))) return {EINVAL_, true};
        flags &= ~(O_SHLOCK_ | O_EXLOCK_); // acquisition, not persistent status flags
        if (mode == O_ACCMODE_ || (flags & ~(O_ACCMODE_ | O_CREAT_ | O_EXCL_ | O_TRUNC_ |
            O_APPEND_ | O_NONBLOCK_ | syncOpen | O_CLOEXEC_ | O_NOCTTY_ | O_NOFOLLOW_ | O_NOFOLLOW_ANY_ |
            O_DIRECTORY_ | O_CLOFORK_ | O_EVTONLY_ | executeOnly))) return {EINVAL_, true};
        // Directory observers open the target without O_DIRECTORY. Keep
        // only metadata access, even if the existing target is a file.
        bool events = flags & O_EVTONLY_;
        if (events && (mode || (flags & (O_CREAT_ | O_TRUNC_ | O_APPEND_ | O_EXCL_ | executeOnly))))
            return {EINVAL_, true};
        metadata |= events;
        bool search = flags & executeOnly;
        if (search && (!(flags & O_DIRECTORY_) || mode || (flags & (O_CREAT_ | O_TRUNC_ | O_APPEND_))))
            return {EINVAL_, true};
        bool writable = mode != O_RDONLY_, readable = !events && !search && mode != O_WRONLY_;
        if (!writable && (flags & O_TRUNC_)) return {EINVAL_, true};
        if (!containerAllows(name, writable || (flags & O_CREAT_))) return {EACCES_, true};
        if (tccSandbox && within(name, dataRoot()) && !tccStorage(name)) {
            // Only allow metadata probes on the way to the service's own storage.
            if (!metadata || writable || (flags & O_CREAT_) ||
                (name != dataRoot() && name != "/private/var/mobile" && name != "/private/var/mobile/Library" &&
                 name != "/private/var/mobile/tmp" && name != "/private/var/tmp")) return {EACCES_, true};
        }
        bool localHosts = mounts.network != NetworkMode::off && (path == "/etc/hosts" || path == "/private/etc/hosts");
        if (localHosts || (hasHome() && !mounts.sysroot.empty() && (path == "/etc/passwd" || path == "/private/etc/passwd"))) {
            if (openLock) return {ENOTSUP_, true};
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            if (flags & O_DIRECTORY_) return {ENOTDIR_, true};
            File file{nullptr, readable, false, true, false, name, flags};
            file.contents = localHosts ? hosts : passwd;
            files.emplace(fd, std::move(file));
            return {fd};
        }
        if (randomInode(path)) {
            if (openLock) return {ENOTSUP_, true};
            if (flags & O_DIRECTORY_) return {ENOTDIR_, true};
            if ((flags & O_CREAT_) && (flags & O_EXCL_)) return {EEXIST_, true};
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            // Both Darwin devices read from the same system random source.
            // The guest receives neither a Windows handle nor reseed access.
            File file{nullptr, readable, false, true, 0, name, flags};
            file.description->nonblocking = (flags & O_NONBLOCK_) != 0;
            files.emplace(fd, std::move(file));
            return {fd};
        }
        if (path == "/dev/null" || path == "/dev/console") {
            if (openLock) return {ENOTSUP_, true};
            if (flags & O_DIRECTORY_) return {ENOTDIR_, true};
            if ((flags & O_CREAT_) && (flags & O_EXCL_)) return {EEXIST_, true};
            // A reopened guest console writes to the diagnostic stream.
            // It never acquires a handle to the host's interactive input.
            uint8_t stream = path == "/dev/console" ? 2 : 0;
            files.emplace(fd, File{nullptr, readable, writable, false, stream, name, flags});
            return {fd};
        }
        // System Mode exposes only the devices registered above. A probe
        // for an absent node (e.g. logd opening /dev/oslog O_RDWR) must
        // fail at lookup, before the firmware mount's write check.
        if (systemMode() && path.starts_with("/dev/"))
            return {uint64_t((flags & O_CREAT_) ? EROFS_ : ENOENT_), true};
        if (auto inode = metadata && cacheImageAddress ? cacheImageAddress(path) : 0) {
            if (flags & O_DIRECTORY_) return {ENOTDIR_, true};
            File file{nullptr, false, false, true, false, name, flags};
            file.cacheInode = inode;
            files.emplace(fd, std::move(file));
            return {fd};
        }
        std::filesystem::path base;
        bool readOnlyMount = false, firmware = false;
        if (path == "/App" || path.starts_with(Mounts::app)) {
            readOnlyMount = true;
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            base = mounts.bundle;
            if (standaloneApp()) {
                // A standalone image has a guest bundle directory, but the
                // host directory containing the image is never mounted.
                if (path == "/App") {
                    if (openLock) return {ENOTSUP_, true};
                    files.emplace(fd, File{nullptr, readable, false, true, false, name, flags | O_DIRECTORY_});
                    return {fd};
                }
                if (path != mounts.executableName) return {ENOENT_, true};
                base = mounts.executable.parent_path();
            }
            path.remove_prefix(std::min(path.size(), Mounts::app.size()));
            if (mounts.localInfo && path == "Info.plist") {
                base = mounts.runtime;
                path = Mounts::localPlist;
            }
        } else if (!mounts.metalBundle.empty() && within(path, Mounts::metalRoot)) {
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            readOnlyMount = true;
            base = mounts.metalBundle;
            path.remove_prefix(std::min(path.size(), Mounts::metalRoot.size() + 1));
            if (!path.empty() && path != "Info.plist" && path != "iUWPGPU") return {ENOENT_, true};
        } else if (mounts.metalPlugin && within(path, Mounts::metalRoot)) {
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            readOnlyMount = true;
            base = mounts.runtime;
            path.remove_prefix(Mounts::metalRoot.rfind('/') + 1);
        } else if (path == "/Runtime" || path.starts_with(Mounts::runtimeRoot)) {
            if (!hasRuntime()) return {ENOENT_, true};
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            readOnlyMount = true;
            base = mounts.runtime;
            path.remove_prefix(std::min(path.size(), Mounts::runtimeRoot.size()));
        } else if (within(path, dataRoot())) {
            base = dataDirectory();
            path = dataRelative(path);
        } else if (within(path, "/Data")) {
            return {ENOENT_, true};
        } else if (path.starts_with('/')) {
            readOnlyMount = true;
            if (mounts.sysroot.empty()) return {EACCES_, true};
            if (writable || (flags & O_CREAT_)) return {EROFS_, true};
            base = mounts.sysroot;
            firmware = true;
            path.remove_prefix(1);
        }
        std::string snapshot;
        if (base.empty()) return {ENOENT_, true};
        if (path.empty()) {
            if (writable || (flags & O_CREAT_)) return {EISDIR_, true};
            if (openLock) return {ENOTSUP_, true};
            flags |= O_DIRECTORY_;
        } else if (readOnlyMount) {
            // Preserve the daemon's guest paths for fcntl and openat. The
            // firmware snapshot is read-only, including its SQLite directory.
            if (mounts.trustServer) {
                constexpr std::string_view db = "private/var/protected/trustd";
                constexpr std::string_view source = "System/Library/Security/Certificates.bundle/ValidProduction";
                if (path == db) path = source;
                else if (path.starts_with(db)) {
                    auto suffix = path.substr(db.size());
                    if (suffix == "/valid.sqlite3") suffix = "/valid.sqlite";
                    else if (suffix != "/ValidCacheFiles" && !suffix.starts_with("/ValidCacheFiles/")) suffix = {};
                    if (!suffix.empty()) {
                        snapshot = std::string(source) + std::string(suffix);
                        path = snapshot;
                    }
                }
            }
        }
        DWORD access = readable ? GENERIC_READ : 0;
        if (search) access = FILE_TRAVERSE | FILE_READ_ATTRIBUTES;
        if (writable) access |= flags & O_APPEND_ ? FILE_APPEND_DATA : GENERIC_WRITE;
        if (metadata) access = FILE_READ_ATTRIBUTES;
        if ((flags & O_DIRECTORY_) && (writable || (flags & O_CREAT_))) return {EISDIR_, true};
        // Resolve read-only files with the same pinned ancestor chain as
        // /Data. Keep validated image contents stable until the fd closes.
        DWORD sharing = FILE_SHARE_READ | FILE_SHARE_DELETE | (readOnlyMount && !metadata ? 0 : FILE_SHARE_WRITE);
        if (!path.empty()) {
            mutations::Path item(hasSystemData() && !readOnlyMount && within(name, dataRoot()));
            // Only the host prefix and fixed firmware roots are pinned.
            // Reopen and inspect the final handle on every stat/open.
            // A window owns its application container for the session. Reuse
            // the checked chain up to /Data, never any mutable path inside it.
            const bool fixedRoot = readOnlyMount ? base == mounts.bundle || base == mounts.runtime ||
                                                   base == mounts.sysroot :
                (item.systemData && base == mounts.systemData) ||
                (!systemMode() && mounts.interactive && base == mounts.home);
            auto roots = fixedRoot ? &mountRoots : nullptr;
            GroupAcl inherited;
            auto check = item.systemData ? directoryCheck(flags & O_CREAT_ ? GroupAcl::addFile : 0u,
                                                          flags & O_CREAT_ ? &inherited : nullptr)
                                         : mutations::DirectoryCheck{};
            if (int e = item.resolve(base, path, roots, firmware, check)) return {uint32_t(e), true};
            ULONG disposition = !(flags & O_CREAT_) ? FILE_OPEN : flags & O_EXCL_ ? FILE_CREATE : FILE_OPEN_IF;
            // Darwin permits an existing directory to be opened O_RDONLY
            // without O_DIRECTORY. Inspect the pinned handle for its type.
            ULONG options = (flags & O_DIRECTORY_) ? FILE_DIRECTORY_FILE :
                (writable || (flags & O_CREAT_)) ? FILE_NON_DIRECTORY_FILE : 0;
            HANDLE h = nullptr;
            BY_HANDLE_FILE_INFORMATION info{};
            // Serialize guest data opens with permission publication. Keep the
            // actual NT create result: O_CREAT on an existing file retains its mode.
            const bool checkOwner = bootData && !readOnlyMount && !metadata && hasSystemData();
            std::optional<BootMemory::FileLock> lock;
            if (checkOwner && (flags & O_CREAT_)) {
                lock.emplace(*bootData);
                if (!lock->owner) return {EAGAIN_, true};
                if (int e = prepareCreateLocked(item, disposition)) return {uint32_t(e), true};
            }
            bool created = false;
            if (int e = mutations::open(item.parent, item.leaf, access, disposition, options,
                                       sharing, h, info, &created, requireUnique, writable && (flags & syncOpen)))
                return {uint32_t(e), true};
            if (checkOwner) {
                BootMemory::FileOwner key{};
                if (!GetFileInformationByHandleEx(h, FileIdInfo, &key.id, sizeof key.id)) {
                    auto failed = failure();
                    CloseHandle(h);
                    return failed;
                }
                // FILE_OPEN pins an existing object without changing it.
                // Join the creator's publication lock before consulting its
                // ACL, truncating it or making the handle guest-visible.
                if (!lock) {
                    lock.emplace(*bootData);
                    if (!lock->owner) { CloseHandle(h); return {EAGAIN_, true}; }
                    // FILE_OPEN may have observed a tunneled creation time
                    // before the renamer restored it under this same lock.
                    if (!GetFileTime(h, &info.ftCreationTime, nullptr, nullptr)) {
                        auto failed = failure();
                        CloseHandle(h);
                        return failed;
                    }
                }
                std::memcpy(&key.created, &info.ftCreationTime, sizeof key.created);
                auto existing = bootData->findOwner(key);
                auto uid = mounts.credentials.uid;
                if (existing && existing->hasMode() && uid) {
                    auto shift = uid == existing->uid ? 6 : inDataGroup(existing->gid) ? 3 : 0;
                    auto allowed = existing->privateMode >> shift;
                    if (existing->acl.rights && inDataGroup(existing->acl.gid)) {
                        if (existing->acl.rights & GroupAcl::read) allowed |= 4;
                        if (existing->acl.rights & GroupAcl::addFile) allowed |= 2;
                        if (existing->acl.rights & GroupAcl::search) allowed |= 1;
                    }
                    if ((readable && !(allowed & 4)) || (writable && !(allowed & 2)) || (search && !(allowed & 1))) {
                        CloseHandle(h);
                        return {EACCES_, true};
                    }
                }
                if (created && !existing) {
                    key.uid = uid;
                    key.gid = mounts.credentials.gid;
                    key.modeSet = privateMode.has_value();
                    key.acl = inherited;
                    key.privateMode = privateMode.value_or(0);
                    key.protection = protection;
                    // Capacity was reserved above while holding the same lock.
                    bootData->insertOwner(key);
                    persistDataIdentityLocked(false);
                }
            }
            if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) flags |= O_DIRECTORY_;
            if (openLock) {
                // Never wait for another open description while holding the
                // volume metadata lock. Acquire before truncation or fd publication.
                lock.reset();
                uint32_t operation = openLock == O_EXLOCK_ ? 2 : 1;
                if (flags & O_NONBLOCK_) operation |= 4;
                if (int e = fileLocks.whole(h, operation, [this] { return lockCancelled(); })) {
                    CloseHandle(h);
                    return {uint32_t(e), true};
                }
            }
            // Defer destructive operations until the final handle has been
            // checked for links, including a hard link to a file outside home.
            if ((flags & O_TRUNC_) && !SetEndOfFile(h)) {
                auto failed = failure();
                if (openLock) fileLocks.whole(h, 8);
                CloseHandle(h);
                return failed;
            }
            auto& opened = files.emplace(fd, File{h, readable, writable, readOnlyMount, false, name, flags}).first->second;
            opened.description->metadataOnly = metadata;
            opened.description->usedOfdLocks = openLock != 0;
            // Only the successful NT create proves this description made
            // the placeholder. O_CREAT alone can reopen a preexisting file.
            opened.description->createdPlaceholder = created && lock && !mounts.credentials.uid &&
                !mounts.credentials.gid && flags == O_CREAT_ && privateMode == 0600;
            return {fd};
        }
        auto h = CreateFileW(base.c_str(), access, sharing, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE) return failure();
        BY_HANDLE_FILE_INFORMATION info{};
        if (int e = mutations::inspect(h, info, requireUnique); e || !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            CloseHandle(h);
            return {e ? uint32_t(e) : uint32_t(ENOTDIR_), true};
        }
        files.emplace(fd, File{h, readable, writable, readOnlyMount, false, name, flags});
        return {fd};
    }

    Result addSocket(std::shared_ptr<GuestSocket> socket, std::shared_ptr<Necp> necp = {},
                     std::shared_ptr<LegacyQueue> queue = {}, PipeEnd pipeEnd = PipeEnd::none,
                     uint32_t pipeFlags = 0) {
        using namespace idroid::darwin;
        auto fd = freeDescriptor();
        if (fd >= limits().soft) return {EMFILE_, true};
        File file{nullptr, bool(socket), bool(socket), false, 0, {}, O_RDWR_};
        if (pipeEnd != PipeEnd::none) {
            file.readable = pipeEnd == PipeEnd::read;
            file.writable = pipeEnd == PipeEnd::write;
            file.flags = (file.readable ? O_RDONLY_ : O_WRONLY_) | pipeFlags;
            file.description->pipeEnd = pipeEnd;
            file.description->nonblocking = (pipeFlags & O_NONBLOCK_) != 0;
        }
        if (necp) {
            file.flags |= O_CLOFORK_ | O_CLOEXEC_;
            file.description->necp = std::move(necp);
        }
        file.description->socket = std::move(socket);
        file.description->queue = std::move(queue);
        files.emplace(fd, std::move(file));
        return {fd};
    }
    std::shared_ptr<GuestSocket> stream(uint64_t fd) const {
        auto it = files.find(fd);
        return it == files.end() ? nullptr : it->second.description->socket;
    }
    PipeEnd pipeEnd(uint64_t fd) const {
        auto it = files.find(fd);
        return it == files.end() ? PipeEnd::none : it->second.description->pipeEnd;
    }
    std::shared_ptr<GuestSocket> socket(uint64_t fd) const {
        return pipeEnd(fd) == PipeEnd::none ? stream(fd) : nullptr;
    }
    std::shared_ptr<Necp> necp(uint64_t fd) const {
        auto it = files.find(fd);
        return it == files.end() ? nullptr : it->second.description->necp;
    }
    std::shared_ptr<LegacyQueue> queue(uint64_t fd) const {
        auto it = files.find(fd);
        return it == files.end() ? nullptr : it->second.description->queue;
    }
    bool nonblocking(uint64_t fd) const { return files.at(fd).description->nonblocking; }

    Result changeDirectory(uint64_t fd) {
        if (!files.contains(fd)) return {idroid::darwin::EBADF_, true};
        const auto& file = files.at(fd);
        if (!(file.flags & idroid::darwin::O_DIRECTORY_)) return {idroid::darwin::ENOTDIR_, true};
        cwd = file.name;
        return {0};
    }

    Result duplicate(int fd, std::optional<unsigned> target = {}, unsigned minimum = 0,
                     bool closeOnExec = false) {
        using namespace idroid::darwin;
        if (fd < 0 || !files.contains(fd)) return {EBADF_, true};
        auto& original = files.at(fd);
        if (target && *target == unsigned(fd)) return {*target};
        if (target && *target >= limits().soft) return {EBADF_, true};
        if (original.guardFlags & 2) return {EPERM_, true}; // GUARD_DUP
        uint64_t next = 0;
        if (target) {
            next = *target;
            if (files.contains(next)) {
                auto status = checkGuard(next, false, nullptr);
                if (status.error) return status;
                close(next, true);
            }
        } else {
            next = freeDescriptor(minimum);
            if (next >= limits().soft) return {EMFILE_, true};
        }
        auto& copy = files.emplace(next, original).first->second;
        copy.flags &= ~(O_CLOEXEC_ | O_CLOFORK_);
        if (closeOnExec) copy.flags |= O_CLOEXEC_;
        return {next};
    }

    void setGuard(uint64_t fd, uint64_t guard, uint32_t flags) {
        auto& file = files.at(fd);
        file.guard = guard;
        file.guardFlags = flags;
    }
    uint32_t descriptorFlags(uint64_t fd) const {
        auto flags = files.at(fd).flags;
        return (flags & idroid::darwin::O_CLOEXEC_ ? 1 : 0) | (flags & idroid::darwin::O_CLOFORK_ ? 2 : 0);
    }
    Result changeGuard(uint64_t fd, const uint64_t* old, uint32_t oldFlags,
                       const uint64_t* next, uint32_t newFlags, uint32_t requested) {
        using namespace idroid::darwin;
        auto& file = files.at(fd);
        if (file.guard) {
            if (!old || !oldFlags) return {EINVAL_, true};
            if (*old != file.guard || oldFlags != file.guardFlags) return {EPERM_, true};
        } else if (old || oldFlags || !next) return {EINVAL_, true};
        if (next) {
            if (!*next || !(newFlags & 2) || (newFlags & ~31u)) return {EINVAL_, true};
            if (file.guardFlags & 1) file.flags &= ~O_CLOFORK_;
            if ((newFlags & 1) || (old && (requested & 2))) file.flags |= O_CLOFORK_;
            file.flags |= O_CLOEXEC_;
            setGuard(fd, *next, newFlags);
        } else {
            if (newFlags) return {EINVAL_, true};
            file.flags &= ~(O_CLOEXEC_ | O_CLOFORK_);
            if (requested & 1) file.flags |= O_CLOEXEC_;
            if (requested & 2) file.flags |= O_CLOFORK_;
            setGuard(fd, 0, 0);
        }
        return {0};
    }
    Result checkGuard(uint64_t fd, bool writing, const uint64_t* guard) const {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        const auto& file = files.at(fd);
        // XNU GUARD_CLOSE and GUARD_WRITE. Reject a mismatch before
        // touching the handle, even if the requested write has length zero.
        if (guard ? (!file.guard || file.guard != *guard) : (file.guardFlags & (writing ? 16u : 1u)))
            return {EPERM_, true};
        return {0};
    }
    bool canSendFd(uint64_t fd) const {
        return files.contains(fd) && !(files.at(fd).guardFlags & 4); // GUARD_SOCKET_IPC
    }
    bool contains(uint64_t fd) const { return files.contains(fd); }
    bool holdsNewPlaceholder(uint64_t probe) const {
        auto found = files.find(probe);
        if (found == files.end() || !found->second.description->metadataOnly ||
            !found->second.handle || !systemDataFile(probe)) return false;
        const auto& current = found->second;
        for (const auto& [fd, file] : files) {
            if (!file.description->createdPlaceholder || file.name != current.name || !file.handle) continue;
            FILE_ID_INFO a{}, b{};
            FILE_BASIC_INFO first{}, second{};
            FILE_STANDARD_INFO state{};
            if (GetFileInformationByHandleEx(file.handle, FileIdInfo, &a, sizeof a) &&
                GetFileInformationByHandleEx(current.handle, FileIdInfo, &b, sizeof b) &&
                !std::memcmp(&a, &b, sizeof a) &&
                GetFileInformationByHandleEx(file.handle, FileBasicInfo, &first, sizeof first) &&
                GetFileInformationByHandleEx(current.handle, FileBasicInfo, &second, sizeof second) &&
                first.CreationTime.QuadPart == second.CreationTime.QuadPart &&
                GetFileInformationByHandleEx(current.handle, FileStandardInfo, &state, sizeof state) &&
                !state.EndOfFile.QuadPart && !state.Directory && !state.DeletePending && state.NumberOfLinks == 1)
                return true;
        }
        return false;
    }
    // Event queues borrow this handle only for the current fd generation.
    HANDLE vnodeHandle(uint64_t fd) const {
        auto it = files.find(fd);
        return it == files.end() ? nullptr : it->second.handle;
    }
    bool lockCancelled() const {
        return std::chrono::steady_clock::now() >= executionDeadline || (mounts.cancelled && mounts.cancelled());
    }
    Result flock(uint64_t fd, uint32_t operation) {
        if (!files.contains(fd)) return {idroid::darwin::EBADF_, true};
        auto& file = files.at(fd);
        int error = fileLocks.whole(file.handle, operation, [this] { return lockCancelled(); });
        if (!error && !(operation & 8)) file.description->usedOfdLocks = true;
        return {uint32_t(error), error != 0};
    }
    Result lock(uint64_t fd, uint32_t command, FileLock& request) {
        auto& file = files.at(fd);
        int error = fileLocks.control(file.handle, file.readable, file.writable, command, request,
                                      [this] { return lockCancelled(); });
        // OFD lock ownership is keyed by the Windows handle, which must stay stable.
        if (!error && command >= 90 && command != 92) file.description->usedOfdLocks = true;
        return {uint32_t(error), error != 0};
    }

    Result control(uint64_t fd, uint32_t cmd, uint64_t arg, std::string& path) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        auto& f = files.at(fd);
        switch (cmd) {
        case 0: case 67: { // F_DUPFD, F_DUPFD_CLOEXEC
            // The argument is a lower bound, never a dup2 replacement.
            const auto minimum = uint32_t(arg);
            if (minimum >= limits().soft) return {EINVAL_, true};
            return duplicate(int(fd), {}, minimum, cmd == 67);
        }
        case 1: return {f.description->necp || f.description->pipeEnd != PipeEnd::none ?
                            descriptorFlags(fd) : uint32_t(bool(f.flags & O_CLOEXEC_))}; // F_GETFD
        case 2: // F_SETFD
            if (f.guard && !(arg & 1)) return {EPERM_, true};
            f.flags = (f.flags & ~O_CLOEXEC_) | (arg & 1 ? O_CLOEXEC_ : 0);
            if (f.description->pipeEnd != PipeEnd::none)
                f.flags = (f.flags & ~O_CLOFORK_) | (arg & 2 ? O_CLOFORK_ : 0);
            return {0};
        case 3: // F_GETFL
            if (f.description->socket)
                return {(f.flags & O_ACCMODE_) | (nonblocking(fd) ? O_NONBLOCK_ : 0u)};
            return {f.flags & (O_ACCMODE_ | O_APPEND_ | O_NONBLOCK_ | syncOpen | O_EVTONLY_ | executeOnly | O_DIRECTORY_)};
        case 4: // F_SETFL
            if (!f.description->socket || (arg & ~(O_ACCMODE_ | O_NONBLOCK_))) return {EINVAL_, true};
            f.description->nonblocking = (arg & O_NONBLOCK_) != 0;
            return {0};
        case 51: case 85: return sync(fd); // F_FULLFSYNC, F_BARRIERFSYNC
        case 63: case 64: { // F_GETPROTECTIONCLASS, F_SETPROTECTIONCLASS
            if (!hasSystemData()) return {EINVAL_, true};
            if (cmd == 64 && f.readOnlyMount) return {EROFS_, true};
            if (!systemDataFile(fd)) return {ENOTSUP_, true};
            // Only confirmation of the existing class is supported.
            auto protection = BootMemory::classD;
            if (bootData) {
                BootMemory::FileOwner key{};
                stat64_ info{};
                if (auto result = stat(fd, info, &key); result.error) return result;
                BootMemory::FileLock lock(*bootData);
                if (!lock.owner) return {EAGAIN_, true};
                if (auto owner = bootData->findOwner(key)) protection = owner->protection;
            }
            if (cmd == 63) return {protection};
            if (arg != protection) return {ENOTSUP_, true};
            return {0};
        }
        case 50: case 102: // F_GETPATH / F_GETPATH_NOFIRMLINK
            if (f.description->anonymousTemp) return {ENOENT_, true};
            if (f.description->socket || f.description->necp || f.description->queue) return {EBADF_, true};
            if (f.name.size() >= 1024) return {ENAMETOOLONG_, true};
            path = f.name;
            return {0};
        default: return {EINVAL_, true};
        }
    }

    bool allowed(uint64_t fd, bool writing) const {
        auto it = files.find(fd);
        return it != files.end() && (writing ? it->second.writable : it->second.readable);
    }

    bool readOnlyMount(uint64_t fd) const {
        return files.contains(fd) && files.at(fd).readOnlyMount;
    }

    // A read-only view can outlive close, rename and descriptor reuse. The
    // file object never leaves this worker or gets reopened by guest path.
    struct FileReader {
        std::shared_ptr<void> handle;
        void* base;
        uint64_t length;
        std::weak_ptr<ReadTail> tail{};
        void operator()(void* view) const noexcept { UnmapViewOfFile(view); }
    };
    // The guest can close or reuse its descriptor before msync. Keep the
    // original file object and unmap at the host allocation boundary.
    struct FileWriter {
        std::shared_ptr<void> handle;
        void operator()(void* view) const noexcept { UnmapViewOfFile(view); }
    };

    // Views are shared by file identity in the Windows cache manager. Map
    // from a host allocation boundary and expose just the guest subrange.
    Result sharedView(uint64_t fd, uint64_t offset, uint64_t requested, bool writable,
                      std::shared_ptr<void>& out, std::shared_ptr<void>& tail) {
        using namespace idroid::darwin;
        auto size = idroid::vm::round_up(requested);
        const auto& file = files.at(fd);
        if (auto object = file.description->object) {
            auto pool = file.description->pool;
            BootMemory::Lock lock(*pool);
            if (!lock.owner) return {EAGAIN_, true};
            if (writable && !file.writable) return {EACCES_, true};
            if (offset > uint64_t(object->length) || size > object->length - offset) return {EINVAL_, true};
            out = {pool, pool->data + object->offset + offset};
            return {0};
        }
        if (!file.handle || (file.flags & O_DIRECTORY_)) return {ENXIO_, true};
        if (writable && (!file.writable || file.readOnlyMount || (file.guardFlags & 16)))
            return {EACCES_, true};
        // Keep the validated object write-denied for the entire view lifetime,
        // including after close, rename or a partial unmap. Never reopen by path.
        std::shared_ptr<void> pin;
        if (file.readOnlyMount) {
            if (!file.readable || file.description->metadataOnly || !file.contents.empty())
                return {EBADF_, true};
            HANDLE reader = ReOpenFile(file.handle, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0);
            if (reader == INVALID_HANDLE_VALUE) return failure();
            pin = {reader, CloseHandle};
        }
        LARGE_INTEGER length{};
        if (!GetFileSizeEx(file.handle, &length)) return failure();
        // Only rounding a read-only request may run past EOF. Never grow
        // the file on mmap or give a writable mapping a detached tail.
        if (offset > uint64_t(length.QuadPart) || (writable ? size : requested) > uint64_t(length.QuadPart) - offset)
            return {EINVAL_, true};
        auto mapped = std::min(size, uint64_t(length.QuadPart) - offset);
        auto prefix = idroid::vm::round_down(mapped);
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        uint64_t skip = offset % system.dwAllocationGranularity;
        auto aligned = offset - skip;
        auto section = CreateFileMappingW(file.handle, nullptr, writable ? PAGE_READWRITE : PAGE_READONLY,
                                          0, 0, nullptr);
        if (!section) return failure();
        auto view = MapViewOfFile(section, writable ? FILE_MAP_WRITE : FILE_MAP_READ,
                                  DWORD(aligned >> 32), DWORD(aligned), size_t(skip + mapped));
        auto status = view ? Result{0} : failure();
        CloseHandle(section);
        if (!view) return status;
        if (writable) {
            HANDLE writer = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), file.handle, GetCurrentProcess(), &writer,
                                 0, FALSE, DUPLICATE_SAME_ACCESS)) {
                auto failed = failure();
                UnmapViewOfFile(view);
                return failed;
            }
            std::shared_ptr<void> owner(view, FileWriter{{writer, CloseHandle}});
            out = {owner, static_cast<uint8_t*>(view) + skip};
        } else if (pin) {
            std::shared_ptr<void> owner(view, [pin = std::move(pin)](void* p) { UnmapViewOfFile(p); });
            out = {owner, static_cast<uint8_t*>(view) + skip};
        }
        // Only complete host-backed guest pages qualify for file transport.
        if (prefix && !offset && !writable && file.readable && !file.readOnlyMount &&
            hasSystemData() && within(file.name, Mounts::systemDataRoot)) {
            HANDLE reader = nullptr;
            if (DuplicateHandle(GetCurrentProcess(), file.handle, GetCurrentProcess(), &reader,
                                FILE_GENERIC_READ, FALSE, 0))
                out = {view, FileReader{{reader, CloseHandle}, view, prefix}};
        }
        if (!out) out = std::shared_ptr<void>(std::shared_ptr<void>(view, UnmapViewOfFile),
                                             static_cast<uint8_t*>(view) + skip);
        if (mapped != prefix) {
            auto page = std::make_shared<ReadTail>();
            if (!file.readOnlyMount) {
                if (!GetFileInformationByHandleEx(file.handle, FileIdInfo, &page->id, sizeof page->id)) return failure();
                std::erase_if(readTails, [](const auto& weak) { return weak.expired(); });
                readTails.push_back(page);
            }
            page->source = {out, static_cast<uint8_t*>(out.get()) + prefix};
            page->valid = size_t(mapped - prefix);
            page->refresh();
            tail = {page, page->bytes.data()};
            if (auto reader = std::get_deleter<FileReader>(out)) reader->tail = page;
        }
        return status;
    }

    // Keep the original file object after close(), rename or descriptor
    // reuse. A reopened handle has a cursor independent of guest reads.
    struct Media {
        HANDLE handle = INVALID_HANDLE_VALUE;
        std::string_view contents{};
        uint64_t base, offset;
        Media(uint64_t base, uint64_t offset) : base(base), offset(offset) {}
        Media(const Media&) = delete;
        Media& operator=(const Media&) = delete;
        ~Media() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }

        DWORD readPage(uint64_t address, void* page) const {
            if (!contents.empty()) return readContents(contents, offset + (address - base), page, DWORD(idroid::vm::kPage));
            LARGE_INTEGER position{};
            position.QuadPart = offset + (address - base);
            DWORD count = 0;
            // MAP_RESILIENT_MEDIA supplies zeroes for a failed page or EOF.
            if (!SetFilePointerEx(handle, position, nullptr, FILE_BEGIN) ||
                !ReadFile(handle, page, DWORD(idroid::vm::kPage), &count, nullptr)) return 0;
            return count;
        }
    };

    Result openMedia(uint64_t fd, uint64_t base, uint64_t offset, uint64_t size,
                     std::shared_ptr<Media>& out) const {
        using namespace idroid::darwin;
        if (!allowed(fd, false) || !readOnlyMount(fd)) return {EBADF_, true};
        if (files.at(fd).flags & O_DIRECTORY_) return {EISDIR_, true};
        if (offset > INT64_MAX || size > INT64_MAX - offset) return {EINVAL_, true};
        auto media = std::make_shared<Media>(base, offset);
        if (!files.at(fd).contents.empty()) {
            media->contents = files.at(fd).contents;
            out = std::move(media);
            return {0};
        }
        media->handle = ReOpenFile(files.at(fd).handle, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                   FILE_FLAG_RANDOM_ACCESS);
        if (media->handle == INVALID_HANDLE_VALUE) return failure();
        out = std::move(media);
        return {0};
    }

    void registerCode(uint64_t fd, uint64_t start, uint64_t length) {
        auto& f = *files.at(fd).description;
        f.signedStart = start;
        f.signedLength = length;
    }
    bool registeredCode(uint64_t fd, uint64_t start) const {
        auto& f = *files.at(fd).description;
        return f.signedLength && start == f.signedStart;
    }
    bool allowsCodeRange(uint64_t fd, uint64_t offset, uint64_t length) const {
        if (!files.at(fd).contents.empty()) return false;
        auto& f = *files.at(fd).description;
        if (!f.signedLength) return true; // also used for unsigned development images
        return offset >= f.signedStart && length <= f.signedLength &&
               offset - f.signedStart <= f.signedLength - length;
    }

    bool console(uint64_t fd) const { return files.at(fd).console; }
    bool standardOutput(uint64_t fd) const { return files.at(fd).console == 1; }
    std::string_view guestPath(uint64_t fd) const { return files.at(fd).name; }
    std::string_view leafName(uint64_t fd) const {
        auto name = guestPath(fd);
        if (name == "/") return name;
        return name.substr(name.find_last_of('/') + 1);
    }
    bool device(uint64_t fd) const {
        const auto& file = files.at(fd);
        return !file.handle && !file.virtualDirectory() && file.contents.empty() && !file.description->socket;
    }

    uint32_t volumeType(uint64_t fd) const { return volumeType(volumeRoot(guestPath(fd))); }
    bool mountPoint(uint64_t fd) const {
        auto path = guestPath(fd);
        return path == volumeRoot(path);
    }

    Result openVolumePath(std::string_view path, bool noFollow) {
        if (!noFollow) return open(path, 0, true);
        std::string name;
        std::string_view link;
        auto result = normalize(path, idroid::darwin::AT_FDCWD_, name, &link);
        if (result.error) return result;
        // All virtual links live on the system volume. A link in a parent
        // component (or before a trailing slash) still selects its target.
        return open(link.empty() ? std::string_view{name} : "/", 0, true);
    }
    Result volume(uint64_t fd, uint32_t uid, VolumeInfo& out) const {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        const auto& file = files.at(fd);
        if (device(fd) || file.description->socket || !file.contents.empty()) return {ENOTSUP_, true};
        auto root = volumeRoot(file.name);
        HANDLE h = file.handle;
        if (file.virtualDirectory()) {
            // A standalone executable represents the virtual /App directory.
            h = CreateFileW(mounts.executable.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) return failure();
        }
        auto error = volumeInfo(h, root, file.readOnlyMount, file.readOnlyMount ? 0 : uid, out);
        // System Mode projects the APFS system and data volumes. Libinfo uses
        // this type to select the device-tree fstab provider. Keep the
        // backing volume's capacity and the mount's actual access flags.
        if (!error && volumeType(root) == apfsVolumeType) {
            out.f_fsid[0] = int32_t(guestDevice(uint32_t(out.f_fsid[0]), file.name));
            out.f_type = out.f_fsid[1] = apfsVolumeType;
            std::memset(out.f_fstypename, 0, sizeof out.f_fstypename);
            std::memcpy(out.f_fstypename, "apfs", 4);
        }
        if (file.virtualDirectory()) CloseHandle(h);
        return {uint32_t(error), error != 0};
    }

    Result validateExtendedAttributeFile(uint64_t fd) const {
        using namespace idroid::darwin;
        auto it = files.find(fd);
        if (it == files.end()) return {EBADF_, true};
        const auto& description = *it->second.description;
        if (description.socket || description.necp || description.queue || description.pipeEnd != PipeEnd::none)
            return {EINVAL_, true};
        return {0};
    }

    bool systemDataFile(uint64_t fd) const {
        const auto& file = files.at(fd);
        return hasSystemData() && file.handle && !file.readOnlyMount &&
               (file.description->anonymousTemp || within(file.name, Mounts::systemDataRoot));
    }

    static bool unlinkedRegular(HANDLE h) {
        FILE_STANDARD_INFO info{};
        return h && GetFileType(h) == FILE_TYPE_DISK &&
               GetFileInformationByHandleEx(h, FileStandardInfo, &info, sizeof info) &&
               !info.Directory && (info.DeletePending || !info.NumberOfLinks);
    }
    HANDLE exportTemp(uint64_t fd) const {
        using namespace idroid::darwin;
        if (!files.contains(fd) || !systemDataFile(fd)) return nullptr;
        const auto& f = files.at(fd);
        if (f.guardFlags || !f.readable || !f.writable || (f.flags & (O_APPEND_ | O_NONBLOCK_)) ||
            !unlinkedRegular(f.handle)) return nullptr;
        return f.handle;
    }
    HANDLE exportNamedFile(uint64_t fd, bool writer) const {
        using namespace idroid::darwin;
        if (!files.contains(fd) || !systemDataFile(fd)) return nullptr;
        const auto& f = files.at(fd);
        if (f.guardFlags || f.readable == writer || f.writable != writer || f.description->metadataOnly ||
            (f.flags & (O_DIRECTORY_ | O_NONBLOCK_ | O_APPEND_)) || f.name.empty() || f.name.size() >= 1024)
            return nullptr;
        if (writer && !f.name.starts_with("/private/var/mobile/tmp/")) return nullptr;
        return f.handle;
    }
    HANDLE exportReader(uint64_t fd) const { return exportNamedFile(fd, false); }
    // The broker duplicates the original handle with unchanged access.
    // A recorded guest name is metadata, never used to reopen the file.
    Result importDataFile(HANDLE h, std::string_view path = {}, bool writer = false) {
        using namespace idroid::darwin;
        std::unique_ptr<void, decltype(&CloseHandle)> owned(h, CloseHandle);
        if (tccSandbox) return {EACCES_, true};
        const bool temp = path.empty();
        if (writer && !path.starts_with("/private/var/mobile/tmp/")) return {EINVAL_, true};
        if (!hasSystemData()) return {EINVAL_, true};
        if (temp) {
            if (!unlinkedRegular(h)) return {EINVAL_, true};
        } else {
            FILE_BASIC_INFO info{};
            if (!within(path, Mounts::systemDataRoot) || path.size() >= 1024 ||
                GetFileType(h) != FILE_TYPE_DISK ||
                !GetFileInformationByHandleEx(h, FileBasicInfo, &info, sizeof info) ||
                (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                return {EINVAL_, true};
        }
        auto fd = freeDescriptor();
        if (fd >= limits().soft) return {EMFILE_, true};
        auto mode = temp ? O_RDWR_ : writer ? O_WRONLY_ : O_RDONLY_;
        File f{h, !writer, temp || writer, false, 0, std::string(path), uint32_t(mode | O_CLOEXEC_)};
        f.description->anonymousTemp = temp;
        files.emplace(fd, std::move(f));
        owned.release();
        return {fd};
    }

    Result exportDirectory(uint64_t fd, DirectoryPort& out) const {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        const auto& file = files.at(fd);
        if (file.guardFlags) return {EPERM_, true};
        if (!systemDataFile(fd) || !(file.flags & O_DIRECTORY_) || !file.readable || file.writable ||
            file.name.size() >= sizeof out.path) return {ENOTSUP_, true};
        FILE_ID_INFO id{};
        FILE_BASIC_INFO info{};
        if (!GetFileInformationByHandleEx(file.handle, FileIdInfo, &id, sizeof id) ||
            !GetFileInformationByHandleEx(file.handle, FileBasicInfo, &info, sizeof info)) return failure();
        if (!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {ENOTSUP_, true};
        out = {};
        out.volume = id.VolumeSerialNumber;
        std::memcpy(out.fileId, id.FileId.Identifier, sizeof out.fileId);
        out.created = info.CreationTime.QuadPart;
        std::memcpy(out.path, file.name.data(), file.name.size());
        return {0};
    }

    Result importDirectory(const DirectoryPort& record) {
        using namespace idroid::darwin;
        if (!hasSystemData() || record.path[sizeof record.path - 1] ||
            !within(record.path, Mounts::systemDataRoot)) return {EINVAL_, true};
        // Replay the receiver's path traversal and permission checks. Reject
        // stale names and replacements, even if the new path is readable.
        auto fd = open(record.path, O_DIRECTORY_ | O_NOFOLLOW_ANY_ | O_CLOEXEC_);
        if (fd.error) return fd;
        DirectoryPort current{};
        auto result = exportDirectory(fd.value, current);
        if (!result.error && !std::memcmp(&record, &current, sizeof current)) return fd;
        close(fd.value);
        return result.error ? result : Result{ENOENT_, true};
    }

    enum class ExecuteProbe { required, unusedByAttributes };
    // Only for identity fields of a freshly opened metadata descriptor.
    // open() already inspected the pinned object and recorded its type.
    // Use the same 128-bit Windows identity source as stat, even on ReFS.
    bool readOnlyAttributeIdentity(uint64_t fd, idroid::darwin::stat64_& out) const {
        const auto it = files.find(fd);
        if (it == files.end()) return false;
        const auto& file = it->second;
        if (!file.handle || !file.readOnlyMount || !file.description->metadataOnly) return false;
        FILE_ID_INFO id{};
        if (!GetFileInformationByHandleEx(file.handle, FileIdInfo, &id, sizeof id)) return false;
        out = {};
        out.dev = int32_t(guestDevice(uint32_t(id.VolumeSerialNumber), file.name));
        std::memcpy(&out.ino, id.FileId.Identifier, sizeof out.ino);
        out.mode = (file.flags & idroid::darwin::O_DIRECTORY_) ? 0040000 : 0100000;
        return true;
    }

    Result stat(uint64_t fd, idroid::darwin::stat64_& out, BootMemory::FileOwner* key = nullptr,
                ExecuteProbe probe = ExecuteProbe::required) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        auto h = files.at(fd).handle;
        if (!h) {
            out = {};
            if (auto object = files.at(fd).description->object) {
                out.mode = uint16_t(object->mode);
                out.uid = object->uid;
                out.gid = object->gid;
                out.size = InterlockedCompareExchange(&object->length, 0, 0);
            } else if (pipeEnd(fd) != PipeEnd::none) {
                out.mode = 0010660; // S_IFIFO
            } else if (auto inode = files.at(fd).cacheInode) {
                out.mode = 0100444;
                out.ino = inode;
                out.nlink = 1;
                // fstatat closes the metadata descriptor before fsgetpath can
                // resolve the synthetic identity. Preserve the first alias.
                known.try_emplace(FileId{uint32_t(out.dev), inode}, files.at(fd).name);
            } else if (files.at(fd).description->socket) {
                out.mode = 0140666;
                out.nlink = 1;
            } else if (!files.at(fd).contents.empty()) {
                out.mode = 0100444;
                out.ino = files.at(fd).contents == hosts ? hostsId.second : passwdId.second;
                out.nlink = 1;
                out.size = int64_t(files.at(fd).contents.size());
                out.blocks = (out.size + 511) / 512;
            } else if (files.at(fd).virtualDirectory()) {
                out.mode = 0040555;
                out.ino = appDirectory.second;
                out.nlink = 2;
            } else if (auto inode = randomInode(files.at(fd).name)) {
                out.mode = 0020444;
                out.ino = inode;
                out.rdev = int32_t(inode);
                out.nlink = 1;
            } else {
                out.mode = 0020666;
                out.ino = console(fd) ? 2 : 1;
                out.nlink = 1;
            }
            out.blksize = int32_t(idroid::vm::kPage);
            return {0};
        }
        FILE_BASIC_INFO basic{};
        FILE_STANDARD_INFO standard{};
        FILE_ID_INFO id{};
        if (!GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof basic) ||
            !GetFileInformationByHandleEx(h, FileStandardInfo, &standard, sizeof standard) ||
            !GetFileInformationByHandleEx(h, FileIdInfo, &id, sizeof id)) return failure();
        auto convert = [](LARGE_INTEGER time) -> timespec_ {
            constexpr int64_t epoch = 11644473600, perSecond = 10000000;
            return {time.QuadPart / perSecond - epoch, time.QuadPart % perSecond * 100};
        };
        out = {};
        if (key) *key = {id, basic.CreationTime.QuadPart, 0, 0};
        out.dev = int32_t(guestDevice(uint32_t(id.VolumeSerialNumber), files.at(fd).name));
        std::memcpy(&out.ino, id.FileId.Identifier, sizeof out.ino);
        out.mode = standard.Directory ? 0040555 : 0100444;
        // Windows extraction loses POSIX execute bits. Identify runnable
        // thin binaries on the immutable system mount. The launch path
        // still validates the full image, signature and launch constraints.
        if (!standard.Directory && probe == ExecuteProbe::required && readOnlyMount(fd) &&
            mounts.systemMode() && standard.EndOfFile.QuadPart >= 32) {
            using namespace idroid::macho;
            auto input = ReOpenFile(h, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, 0);
            if (input != INVALID_HANDLE_VALUE) {
                uint8_t bytes[kHeaderSize];
                DWORD read = 0;
                if (ReadFile(input, bytes, sizeof bytes, &read, nullptr) && read == sizeof bytes) {
                    auto header = parse_header(bytes);
                    if (header.magic == kMagic64 && header.cputype == kCpuTypeArm64 &&
                        header.filetype == a64::MH_EXECUTE &&
                        commands_in_file(header.sizeofcmds, uint64_t(standard.EndOfFile.QuadPart)))
                        out.mode |= 0111;
                }
                CloseHandle(input);
            }
        }
        if (!readOnlyMount(fd) && !(basic.FileAttributes & FILE_ATTRIBUTE_READONLY)) out.mode |= 0200;
        out.nlink = uint16_t(standard.NumberOfLinks);
        out.size = standard.EndOfFile.QuadPart;
        out.blocks = standard.AllocationSize.QuadPart / 512;
        out.blksize = int32_t(idroid::vm::kPage);
        out.atime = convert(basic.LastAccessTime);
        out.mtime = convert(basic.LastWriteTime);
        out.ctime = convert(basic.ChangeTime);
        out.birthtime = convert(basic.CreationTime);
        return {0};
    }

    Result transfer(uint64_t fd, bool writing, void* data, DWORD length) {
        auto& file = files.at(fd);
        if (file.flags & idroid::darwin::O_DIRECTORY_) return {idroid::darwin::EISDIR_, true};
        if (!file.contents.empty()) {
            if (writing) return {idroid::darwin::EBADF_, true};
            auto& cursor = file.description->cursor;
            auto count = readContents(file.contents, cursor, data, length);
            cursor += count;
            return {count};
        }
        auto h = file.handle;
        if (!h) {
            if (randomInode(file.name)) {
                using namespace idroid::darwin;
                if (!file.readable || writing) return {EBADF_, true};
                if (length && !randomBytes(data, length)) return {EIO_, true};
                return {length};
            }
            return {writing ? length : 0};
        }
        // Use a thread-local hint for synchronous disk I/O. A per-handle
        // hint could change another process's inherited file description.
        struct BackgroundIo {
            bool entered;
            ~BackgroundIo() {
                if (entered) SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
            }
        } background{mounts.throttleDisk && SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN)};
        if (mounts.throttleDisk && !background.entered) SwitchToThread();
        DWORD count = 0;
        bool ok = writing ? WriteFile(h, data, length, &count, nullptr) :
                            ReadFile(h, data, length, &count, nullptr);
        if (ok && writing && count) refreshTails(h);
        return ok ? Result{count} : failure();
    }

    // XNU bsd/sys/dirent_private.h reserves the last word of large buffers.
    static constexpr size_t directoryFlagsSize(size_t capacity) {
        return capacity >= 1024 ? sizeof(uint32_t) : 0;
    }

    Result entries(uint64_t fd, std::span<uint8_t> data, uint64_t& base) {
        using namespace idroid::darwin;
        if (!allowed(fd, false)) return {EBADF_, true};
        auto& file = files.at(fd);
        if (!(file.flags & O_DIRECTORY_)) return {ENOTDIR_, true};
        auto& dir = file.description->directory;
        base = dir.position;
        auto tail = directoryFlagsSize(data.size());
        auto capacity = data.size() - tail;
        size_t used = 0;
        // Darwin dirent64, following iDroid kernel/bsd_fd.cpp. The offset
        // is an opaque cookie for the next visible entry, not a byte count.
        auto emit = [&](uint64_t ino, std::string_view name, bool directory) {
            auto length = name.size();
            size_t size = (21 + length + 1 + 7) & ~size_t(7);
            if (size > capacity - used || size > UINT16_MAX) return false;
            auto out = data.data() + used;
            uint16_t recordSize = uint16_t(size), nameSize = uint16_t(length);
            ++dir.position;
            std::memcpy(out, &ino, 8);
            std::memcpy(out + 8, &dir.position, 8);
            std::memcpy(out + 16, &recordSize, 2);
            std::memcpy(out + 18, &nameSize, 2);
            out[20] = directory ? 4 : 8;
            std::memcpy(out + 21, name.data(), length);
            std::memset(out + 21 + length, 0, size - 21 - length);
            used += size;
            return true;
        };
        auto result = enumerate(fd, used, emit);
        if (tail && !result.error) {
            uint32_t flags = dir.eof ? 1 : 0;
            std::memcpy(data.data() + capacity, &flags, tail);
        }
        return result;
    }

    // Both directory syscalls share the open description's cursor. The
    // emitter advances position only after consuming the current entry.
    template<class Emit>
    Result enumerate(uint64_t fd, size_t& used, Emit emit) {
        using namespace idroid::darwin;
        auto& file = files.at(fd);
        auto& dir = file.description->directory;
        while (!dir.eof) {
            if (file.virtualDirectory()) {
                std::string_view names[] = {".", "..", std::string_view(mounts.executableName).substr(Mounts::app.size())};
                if (dir.position >= std::size(names)) {
                    dir.eof = true;
                    break;
                }
                bool dot = dir.position < 2;
                if (!emit(dot ? appDirectory.second : executableInode, names[dir.position], dot)) {
                    if (!used) return {EINVAL_, true};
                    break;
                }
                continue;
            }
            if (dir.offset == dir.batch.size() * sizeof(uint64_t)) {
                auto query = dir.batch.empty() ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo;
                constexpr DWORD batchBytes = Directory::batchBytes;
                dir.batch.resize(batchBytes / sizeof(uint64_t));
                if (!GetFileInformationByHandleEx(file.handle, query, dir.batch.data(), batchBytes)) {
                    if (GetLastError() != ERROR_NO_MORE_FILES) {
                        auto error = failure();
                        if (query == FileIdBothDirectoryRestartInfo) dir.batch.clear();
                        if (!used) return error;
                        break;
                    }
                    dir.eof = true;
                    break;
                }
                dir.offset = 0;
            }
            const auto bytes = std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(dir.batch.data()), dir.batch.size() * sizeof(uint64_t));
            const auto record = bytes.subspan(dir.offset);
            constexpr size_t header = offsetof(FILE_ID_BOTH_DIR_INFO, FileName);
            if (record.size() < header) return {EIO_, true};
            FILE_ID_BOTH_DIR_INFO entry{};
            std::memcpy(&entry, record.data(), header);
            size_t step = entry.NextEntryOffset ? entry.NextEntryOffset : record.size();
            if (step < header || step > record.size() || entry.FileNameLength > step - header ||
                entry.FileNameLength % sizeof(wchar_t)) return {EIO_, true};
            if ((entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || dir.skip) {
                if (!(entry.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) --dir.skip;
                dir.offset += step;
                continue;
            }
            auto leaf = std::wstring_view(reinterpret_cast<const wchar_t*>(record.data() + header),
                                          entry.FileNameLength / sizeof(wchar_t));
            if (hasSystemData() && file.name == Mounts::systemDataRoot &&
                BootMemoryPersistence::isReservedWide(leaf)) {
                dir.offset += step;
                continue;
            }
            std::wstring decoded;
            if (systemDataFile(fd) && mutations::sceneName(leaf, mutations::sceneSeparator)) {
                decoded = leaf;
                decoded[7] = L':';
                leaf = decoded;
            } else if (systemDataFile(fd) && mutations::decodeCacheName(dataRelative(file.name), leaf, decoded)) {
                leaf = decoded;
            }
            char name[1024]; // Darwin __DARWIN_MAXPATHLEN
            int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, leaf.data(),
                int(leaf.size()), name, sizeof name - 1, nullptr, nullptr);
            if (!length) {
                if (!used) return {EIO_, true};
                break;
            }
            uint64_t ino = uint64_t(entry.FileId.QuadPart);
            if (std::string_view(name, length) == ".." &&
                (file.name == "/" || file.name == "/App" || file.name == dataRoot() || file.name == "/Runtime")) {
                // Never report the inode of the host directory above a mount.
                FILE_ID_INFO self{};
                if (!GetFileInformationByHandleEx(file.handle, FileIdInfo, &self, sizeof self)) return failure();
                std::memcpy(&ino, self.FileId.Identifier, sizeof ino);
            }
            if (!emit(ino, std::string_view(name, length), entry.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                if (!used) return {EINVAL_, true};
                break;
            }
            dir.offset += step;
        }
        return {used};
    }

private:
    // A private scan of a freshly opened firmware directory may seed the
    // same cursor with a native search expression. Keep the regular record
    // validation and name checks even if the filesystem ignores the filter.
    void startFirmwareScan(File& file, std::wstring_view pattern) {
        auto& dir = file.description->directory;
        if (!file.readOnlyMount || !file.handle || !dir.batch.empty() || dir.position || dir.eof ||
            pattern.empty() || pattern.size() > 255) return;
        using Query = NTSTATUS (NTAPI *)(HANDLE, HANDLE, PIO_APC_ROUTINE, void*, IO_STATUS_BLOCK*,
                                         void*, ULONG, FILE_INFORMATION_CLASS, BOOLEAN, UNICODE_STRING*, BOOLEAN);
        static const auto query = std::bit_cast<Query>(
            GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryDirectoryFile"));
        if (!query) return;
        USHORT size = USHORT(pattern.size() * sizeof(wchar_t));
        UNICODE_STRING name{size, size, const_cast<PWSTR>(pattern.data())};
        IO_STATUS_BLOCK io{};
        constexpr DWORD bytes = Directory::batchBytes;
        dir.batch.resize(bytes / sizeof(uint64_t));
        auto status = query(file.handle, nullptr, nullptr, nullptr, &io, dir.batch.data(), bytes,
                            FileIdBothDirectoryInformation, FALSE, &name, TRUE);
        if (status != 0 || !io.Information) dir.batch.clear();
    }

public:
    template<class Emit>
    Result bulkEntries(uint64_t fd, size_t& used, Emit emit, std::wstring_view pattern = {}) {
        using namespace idroid::darwin;
        if (!allowed(fd, false)) return {EBADF_, true};
        auto& file = files.at(fd);
        if (!(file.flags & O_DIRECTORY_)) return {ENOTDIR_, true};
        if (!pattern.empty()) startFirmwareScan(file, pattern);
        return enumerate(fd, used, [&](uint64_t, std::string_view leaf, bool) {
            if (leaf != "." && leaf != ".." && !emit(leaf)) return false;
            ++file.description->directory.position;
            return true;
        });
    }

    Result seek(uint64_t fd, int64_t offset, uint64_t origin) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        if (origin > 2) return {EINVAL_, true};
        if (stream(fd) || necp(fd) || queue(fd)) return {ESPIPE_, true};
        if (device(fd)) return {0};
        auto& file = files.at(fd);
        if (!file.contents.empty()) {
            auto& cursor = file.description->cursor;
            int64_t base = origin == FILE_CURRENT ? int64_t(cursor) :
                           origin == FILE_END ? int64_t(file.contents.size()) : 0;
            if (offset < -base) return {EINVAL_, true};
            if (offset > INT64_MAX - base) return {EOVERFLOW_, true};
            cursor = uint64_t(base + offset);
            return {cursor};
        }
        if (file.flags & O_DIRECTORY_) {
            auto& dir = file.description->directory;
            if (origin == FILE_CURRENT && !offset) return {dir.position};
            if (origin != FILE_BEGIN || offset < 0) return {EINVAL_, true};
            // Directory handles have no SetFilePointerEx cursor. Restart the
            // next query and skip to the requested visible-entry cookie.
            dir = {};
            dir.position = dir.skip = uint64_t(offset);
            return {dir.position};
        }
        LARGE_INTEGER distance{}, pos{};
        distance.QuadPart = offset;
        if (!SetFilePointerEx(files.at(fd).handle, distance, &pos, DWORD(origin))) return failure();
        return {uint64_t(pos.QuadPart)};
    }

    Result sync(uint64_t fd) {
        using namespace idroid::darwin;
        if (!files.contains(fd)) return {EBADF_, true};
        auto& file = files.at(fd);
        if (!file.handle) return {EINVAL_, true};
        if (file.flags & O_DIRECTORY_) {
            // SQLite syncs a read-only parent descriptor after journal changes.
            // Reopen the pinned directory only for this flush. Never resolve a
            // possibly renamed path or grant the guest a writable descriptor.
            if (file.readOnlyMount || !file.readable) return {EINVAL_, true};
            // An empty relative NT name reopens the same object. Win32
            // ReOpenFile requests a non-directory handle on this path.
            UNICODE_STRING empty{};
            OBJECT_ATTRIBUTES attrs{};
            InitializeObjectAttributes(&attrs, &empty, OBJ_DONT_REPARSE, file.handle, nullptr);
            IO_STATUS_BLOCK status{};
            HANDLE directory = nullptr;
            auto rc = NtCreateFile(&directory, FILE_ADD_FILE | SYNCHRONIZE, &attrs, &status, nullptr,
                0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_OPEN,
                FILE_DIRECTORY_FILE | FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT, nullptr, 0);
            if (!NT_SUCCESS(rc)) return {uint32_t(mutations::error(RtlNtStatusToDosError(rc))), true};
            Result result = FlushFileBuffers(directory) ? Result{0} : failure();
            CloseHandle(directory);
            return result;
        }
        if (!file.writable) return {EBADF_, true};
        return FlushFileBuffers(file.handle) ? Result{0} : failure();
    }

    Result truncate(uint64_t fd, uint64_t length) {
        using namespace idroid::darwin;
        if (!allowed(fd, true)) return {EBADF_, true};
        auto& file = files.at(fd);
        if (auto object = file.description->object) {
            auto& pool = *file.description->pool;
            BootMemory::Lock lock(pool);
            if (!lock.owner) return {EAGAIN_, true};
            if (object->length || !length) return {EINVAL_, true};
            if (length > BootMemory::capacity - pool.used) return {ENOSPC_, true};
            auto rounded = (length + idroid::vm::kPage - 1) & ~(idroid::vm::kPage - 1);
            object->offset = pool.used;
            pool.used += uint32_t(rounded);
            InterlockedExchange(&object->length, LONG(rounded));
            return {0};
        }
        if (!file.handle || length > INT64_MAX) return {EINVAL_, true};
        FILE_END_OF_FILE_INFO end{};
        end.EndOfFile.QuadPart = int64_t(length);
        return SetFileInformationByHandle(file.handle, FileEndOfFileInfo, &end, sizeof end)
            ? Result{0} : failure();
    }

    // Guest syscalls run serially. Preserve the cursor across positional
    // reads and writes, even after a short transfer or a Windows error.
    Result transferAt(uint64_t fd, bool writing, uint64_t offset, void* data, DWORD count) {
        using namespace idroid::darwin;
        if (!allowed(fd, writing)) return {EBADF_, true};
        if (offset > INT64_MAX || count > INT64_MAX - offset) return {EINVAL_, true};
        auto saved = seek(fd, 0, FILE_CURRENT);
        if (saved.error) return saved;
        auto start = seek(fd, int64_t(offset), FILE_BEGIN);
        if (start.error) return start;
        auto result = transfer(fd, writing, data, count);
        auto restore = seek(fd, int64_t(saved.value), FILE_BEGIN);
        return restore.error ? restore : result;
    }

    Result readAt(uint64_t fd, uint64_t offset, void* dest, DWORD count) {
        return transferAt(fd, false, offset, dest, count);
    }

    Result close(uint64_t fd, bool guest = false) {
        if (!files.contains(fd)) return {idroid::darwin::EBADF_, true};
        auto file = files.extract(fd);
        ++generations.at(fd);
        // Internal metadata probes never count as a guest close(2).
        bool last = file.mapped().description.use_count() == 1;
        if (guest) fileLocks.close(file.mapped().handle, last);
        return !last || !file.mapped().handle || CloseHandle(file.mapped().handle) ? Result{0} : failure();
    }
};
} // namespace iuwp

#pragma once
#include "image.hpp"
#include "trie.hpp"
#include "firmware_index.hpp"
#include "../../third_party/ioswine/dsc.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <array>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>

namespace iuwp {
class SharedCache {
public:
    struct FileIdentity {
        DWORD volume = 0, indexHigh = 0, indexLow = 0, sizeHigh = 0, sizeLow = 0;
        FILETIME lastWrite{};
        bool operator==(const FileIdentity& other) const {
            return volume == other.volume && indexHigh == other.indexHigh &&
                   indexLow == other.indexLow && sizeHigh == other.sizeHigh &&
                   sizeLow == other.sizeLow && !CompareFileTime(&lastWrite, &other.lastWrite);
        }
    };
private:
    struct File {
        std::unique_ptr<void, decltype(&CloseHandle)> input{nullptr, CloseHandle};
        uint64_t length;
        FileIdentity identity{};
        bool reparsePoint = false;
        explicit File(const std::filesystem::path& path, bool rejectReparse = false) {
            DWORD flags = FILE_ATTRIBUTE_NORMAL | (rejectReparse ? FILE_FLAG_OPEN_REPARSE_POINT : 0);
            auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, flags, nullptr);
            if (handle == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open dyld shared cache file");
            input.reset(handle);
            BY_HANDLE_FILE_INFORMATION info{};
            if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info))
                throw std::runtime_error("cannot open dyld shared cache file");
            reparsePoint = (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (rejectReparse && reparsePoint)
                throw std::runtime_error("unexpected dyld subcache symlink");
            length = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
            identity = {info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                        info.nFileSizeHigh, info.nFileSizeLow, info.ftLastWriteTime};
        }
        void bounds(uint64_t pos, uint64_t lengthNeeded) const {
            if (pos > length || lengthNeeded > length - pos)
                throw std::runtime_error("dyld shared cache range outside file");
        }
        void read(uint64_t pos, void* dest, size_t count) const {
            bounds(pos, count);
            if (!count) return;
            // ReadFile is synchronous on this handle and consumes the explicit
            // byte offset without a separate seek.
            OVERLAPPED offset{};
            offset.Offset = DWORD(pos);
            offset.OffsetHigh = DWORD(pos >> 32);
            DWORD read = 0;
            if (count > MAXDWORD || !ReadFile(input.get(), dest, DWORD(count), &read, &offset) || read != count)
                throw std::runtime_error("cannot read dyld shared cache file");
        }
        template<class T> T get(uint64_t pos) {
            T value;
            read(pos, &value, sizeof value);
            return value;
        }
    };

    // Most per-file header and mapping fields share the first host page.
    // Snapshot just that page during discovery, never a guest data page.
    struct Header {
        File& file;
        std::array<uint8_t, 4096> bytes;
        explicit Header(File& source) : file(source) {
            file.read(0, bytes.data(), std::min<uint64_t>(bytes.size(), file.length));
        }
        template<class T> T get(uint64_t pos) const {
            if (pos > bytes.size() - sizeof(T)) return file.get<T>(pos);
            file.bounds(pos, sizeof(T));
            T value;
            std::memcpy(&value, bytes.data() + pos, sizeof value);
            return value;
        }
    };

    struct Mapping {
        ioswine::dsc::MapSlide table;
        File* file;
        ioswine::dsc::Slide5 slide{};
        mutable std::vector<uint16_t> starts{};
        mutable uint64_t firstStart = 0;

        uint16_t slideStart(uint64_t index) const {
            // Keep the read bounded even for a large sparse mapping. The
            // chain itself is still interpreted only on first page access.
            constexpr uint64_t entries = 2048;
            if (index < firstStart || index - firstStart >= starts.size()) {
                auto begin = index / entries * entries;
                std::vector<uint16_t> block(std::min(entries, slide.count - begin));
                file->read(table.slideOffset + sizeof(slide) + begin * 2, block.data(), block.size() * 2);
                starts = std::move(block);
                firstStart = begin;
            }
            return starts[index - firstStart];
        }
    };
    struct State {
        std::array<uint8_t, 16> mainUuid{};
        std::deque<File> files;
        std::map<uint64_t, Mapping> mappings;
        std::map<std::string, uint64_t, std::less<>> names;
        std::vector<uint64_t> headers;
        std::vector<uint8_t> aliases;
        std::shared_ptr<FirmwareIndex> session;
        std::filesystem::path root, path;
        std::unique_ptr<FirmwareIndex::View> sharedNames;
        bool indexed = false;
        uint64_t first = 0, limit = 0;
    };
    std::shared_ptr<State> state = std::make_shared<State>();

    SharedCache(std::shared_ptr<State> shared, uint64_t dynAddr, uint64_t dynSize)
        : state(std::move(shared)), dynamicAddress(dynAddr), dynamicSize(dynSize) {}

    const Mapping* find(uint64_t address) const {
        auto it = state->mappings.upper_bound(address);
        if (it == state->mappings.begin()) return nullptr;
        auto& mapping = std::prev(it)->second;
        return address - mapping.table.address < mapping.table.size ? &mapping : nullptr;
    }

    void mapFile(const Header& header, const ioswine::dsc::Subcache* expected) {
        auto& file = header.file;
        using namespace ioswine::dsc;
        auto magic = header.get<std::array<char, 16>>(0);
        if (std::memcmp(magic.data(), "dyld_v1", 7) ||
            std::string_view(magic.data(), magic.size()).find("arm64") == std::string_view::npos ||
            header.get<uint32_t>(mappingOffset) < imagesCount + 4)
            throw std::runtime_error("expected modern ARM64 dyld shared cache");
        auto id = header.get<std::array<uint8_t, 16>>(uuid);
        if (!expected) state->mainUuid = id;
        if (expected && std::memcmp(id.data(), expected->uuid, id.size()))
            throw std::runtime_error("dyld subcache UUID mismatch");
        auto offset = header.get<uint32_t>(mapSlideOffset);
        auto count = header.get<uint32_t>(mapSlideCount);
        if (!count || count > 512 || state->mappings.size() + count > 4096)
            throw std::runtime_error("invalid cache mapping count");
        for (size_t i = 0; i < count; ++i) {
            auto m = header.get<MapSlide>(offset + i * sizeof(MapSlide));
            file.bounds(m.fileOffset, m.size);
            if (!wsapple::abi::valid_cache_mapping(m.address, m.size, m.fileOffset, file.length,
                                                    state->first, state->limit, m.protection, m.maxProtection))
                throw std::runtime_error("invalid dyld cache mapping");
            if (i == 0 && m.address - state->first != (expected ? expected->offset : 0))
                throw std::runtime_error("dyld subcache address mismatch");
            Mapping entry{m, &file};
            if (m.slideSize) {
                file.bounds(m.slideOffset, m.slideSize);
                auto& slide = entry.slide;
                slide = header.get<Slide5>(m.slideOffset);
                if (slide.version != 5 || slide.pageSize != kPage ||
                    slide.count > m.size / kPage || sizeof slide + 2ull * slide.count > m.slideSize)
                    throw std::runtime_error("unsupported or truncated dyld slide table");
            }
            auto next = state->mappings.lower_bound(m.address);
            if ((next != state->mappings.end() && next->first < m.address + m.size) || find(m.address))
                throw std::runtime_error("overlapping cache mappings");
            state->mappings.emplace(m.address, std::move(entry));
        }
    }

    void read(uint64_t address, std::span<uint8_t> dest, bool rebase = false) {
        while (!dest.empty()) {
            auto mapping = find(address);
            if (!mapping || !(mapping->table.protection & 1))
                throw std::runtime_error("unmapped shared cache metadata");
            auto& m = mapping->table;
            auto off = address - m.address;
            size_t count = std::min<uint64_t>(dest.size(), m.size - off);
            if (rebase && m.slideSize) {
                std::array<uint8_t, kPage> page;
                if (!readPage(round_down(address), page, true))
                    throw std::runtime_error("cannot load cached initializer");
                count = std::min(count, page.size() - off % kPage);
                std::memcpy(dest.data(), page.data() + off % kPage, count);
            } else {
                mapping->file->read(m.fileOffset + off, dest.data(), count);
            }
            dest = dest.subspan(count);
            address += count;
        }
    }

    void indexNames() {
        using namespace ioswine::dsc;
        auto& main = state->files.front();
        auto offset = main.get<uint32_t>(imagesOffset);
        auto count = main.get<uint32_t>(imagesCount);
        if (count > 65536) throw std::runtime_error("excessive cache image count");
        std::vector<ImageInfo> entries(count);
        main.read(offset, entries.data(), entries.size() * sizeof(ImageInfo));
        state->headers.reserve(count);
        if (state->session) {
            try {
                const Mapping* last = nullptr;
                state->sharedNames = state->session->open(state->root, state->path, main, entries,
                    [&](uint64_t address) {
                        // Unsigned subtraction also rejects addresses below the mapping.
                        if (!last || address - last->table.address >= last->table.size)
                            last = find(address);
                        return last != nullptr;
                    });
            } catch (const std::runtime_error&) {
                // A contiguous read can span a gap not needed by the original parser.
            } catch (const std::bad_alloc&) {
                // The index is optional, including under memory pressure.
            }
        }
        if (state->sharedNames) {
            for (const auto& entry : entries) state->headers.push_back(entry.address);
        } else {
            privateNames(main, entries);
        }
        auto size = main.get<uint64_t>(trieSize);
        if (size > 16ull << 20) throw std::runtime_error("excessive cache path trie");
        state->aliases.resize(size);
        if (size) read(main.get<uint64_t>(trieAddress), state->aliases);
        state->indexed = true;
    }

    void privateNames(File& main, std::span<const ioswine::dsc::ImageInfo> entries) {
        // Install names normally occupy a contiguous string pool, but their
        // offsets need not be sorted and a name can straddle a read window.
        std::vector<char> paths(64 * 1024);
        uint64_t begin = 0, limit = 0;
        for (const auto& entry : entries) {
            main.bounds(entry.pathOffset, 1);
            size_t n = std::min<uint64_t>(1024, main.length - entry.pathOffset);
            if (entry.pathOffset < begin || uint64_t(entry.pathOffset) + n > limit) {
                begin = entry.pathOffset;
                limit = begin + std::min<uint64_t>(paths.size(), main.length - begin);
                main.read(begin, paths.data(), limit - begin);
            }
            auto name = paths.data() + (entry.pathOffset - begin);
            auto end = std::find(name, name + n, char{});
            if (end == name + n || *name != '/' || !find(entry.address))
                throw std::runtime_error("invalid shared cache image entry");
            auto [it, inserted] = state->names.emplace(std::string(name, end), entry.address);
            if (!inserted && it->second != entry.address)
                throw std::runtime_error("ambiguous cache install name");
            state->headers.push_back(entry.address);
        }
    }

    Image imageCommands(uint64_t address, uint64_t& budget) {
        using namespace idroid::macho;
        std::array<uint8_t, kHeaderSize> header;
        read(address, header);
        auto size = kHeaderSize + uint64_t(parse_header(header.data()).sizeofcmds);
        if (size > budget || size > (4ull << 20)) throw std::runtime_error("excessive cached commands");
        budget -= size;
        std::vector<uint8_t> commands(size);
        read(address, commands);
        return parse(commands, LoadMode::cached, 0, address);
    }

public:
    std::shared_ptr<PointerAuth> auth;
    uint64_t dynamicAddress = 0, dynamicSize = 0;
    explicit SharedCache(const std::filesystem::path& path) {
        using namespace ioswine::dsc;
        Header main(state->files.emplace_back(path));
        state->first = main.get<uint64_t>(regionStart);
        auto size = main.get<uint64_t>(regionSize);
        if (!size || !range_in_guest(state->first, size)) throw std::runtime_error("invalid dyld shared region");
        state->limit = state->first + size;
        mapFile(main, nullptr);
        auto start = main.get<uint32_t>(subcacheOffset);
        auto count = main.get<uint32_t>(subcacheCount);
        if (count > 256) throw std::runtime_error("excessive dyld subcache count");
        std::vector<Subcache> members(count);
        if (count) main.file.read(start, members.data(), count * sizeof(Subcache));
        for (const auto& sub : members) {
            auto end = std::find(std::begin(sub.suffix), std::end(sub.suffix), char{});
            std::string suffix(sub.suffix, end);
            if (end == std::end(sub.suffix) || !wsapple::abi::valid_suffix(suffix))
                throw std::runtime_error("invalid dyld subcache suffix");
            auto subpath = path;
            subpath += suffix;
            // Open with FILE_FLAG_OPEN_REPARSE_POINT and reject reparse points
            // on the handle itself to avoid a separate symlink_status open.
            mapFile(Header(state->files.emplace_back(subpath, true)), &sub);
        }
        // dyld_cache_header.dynamicDataOffset / dynamicDataMaxSize
        if (main.get<uint32_t>(mappingOffset) >= 0x200) {
            auto offset = main.get<uint64_t>(0x1f0);
            auto length = main.get<uint64_t>(0x1f8);
            if (!offset && !length) return;
            if (!length || offset % kPage || offset >= size || length > size - offset ||
                round_up(length) > size - offset)
                throw std::runtime_error("invalid dyld dynamic region");
            dynamicAddress = state->first + offset;
            dynamicSize = length;
            auto next = state->mappings.lower_bound(dynamicAddress);
            if (find(dynamicAddress) || (next != state->mappings.end() && next->first < dynamicAddress + round_up(length)))
                throw std::runtime_error("overlapping dyld dynamic region");
        }
    }

    // Called before the first VFS probe. Sequential exec clones keep the same view.
    void shareNames(std::shared_ptr<FirmwareIndex> session, const std::filesystem::path& root,
                    const std::filesystem::path& path) {
        if (!session || state->indexed) return;
        state->root = root;
        state->path = path;
        state->session = std::move(session);
    }
    bool usingSharedNames() const { return bool(state->sharedNames); }

    // Clone shares the validated file handles and mapping table with an
    // independent PointerAuth slot for sequential exec transitions.
    std::shared_ptr<SharedCache> clone() const {
        return std::shared_ptr<SharedCache>(new SharedCache(state, dynamicAddress, dynamicSize));
    }

    // Check whether path still resolves to the exact non-reparse main file
    // that backs this cache instance.
    bool matchesMainFile(const std::filesystem::path& path) const {
        const auto& main = state->files.front();
        if (main.reparsePoint) return false;
        auto handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        const bool ok = GetFileType(handle) == FILE_TYPE_DISK &&
                        GetFileInformationByHandle(handle, &info) &&
                        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
        CloseHandle(handle);
        if (!ok) return false;
        FileIdentity actual{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                            info.nFileSizeHigh, info.nFileSizeLow, info.ftLastWriteTime};
        return actual == main.identity;
    }

    uint64_t base() const { return state->first; }
    const auto& mainUuid() const { return state->mainUuid; }
    uint64_t end() const { return state->limit; }
    struct ImmutableRange {
        HANDLE file;
        uint64_t address, length, offset;
        unsigned protection;
    };
    std::optional<ImmutableRange> immutableRange(uint64_t page) const {
        auto mapping = find(page);
        if (!mapping || page % kPage) return {};
        const auto& m = mapping->table;
        // Never expose a shared view of a rebased or potentially writable
        // page, including constant data temporarily made writable by dyld.
        if (m.slideSize || m.protection != m.maxProtection ||
            (m.protection != 1 && m.protection != 5)) return {};
        return ImmutableRange{mapping->file->input.get(), m.address, m.size, m.fileOffset, m.protection};
    }
    // Paths remain owned by the cache's stable name index.
    std::map<uint64_t, std::string_view> imageStarts() {
        if (!state->indexed) indexNames();
        std::map<uint64_t, std::string_view> result;
        if (state->sharedNames) state->sharedNames->append(result);
        for (const auto& [path, address] : state->names)
            result.emplace(address, std::string_view(path).substr(path.rfind('/') + 1));
        return result;
    }

    std::vector<Image::Code> instructionRanges(uint64_t imageBase) {
        // Includes the cached dyld, which is not an MH_DYLIB.
        using namespace idroid::macho;
        std::array<uint8_t, kHeaderSize> header;
        read(imageBase, header);
        auto h = parse_header(header.data());
        if (h.sizeofcmds > (4ull << 20)) throw std::runtime_error("excessive cached commands");
        std::vector<uint8_t> commands(h.sizeofcmds);
        read(imageBase + kHeaderSize, commands);
        Bytes bytes(commands);
        std::vector<Image::Code> result;
        for (uint32_t i = 0; i < h.ncmds; ++i) {
            if (bytes.size() < 8) throw std::runtime_error("missing cache command");
            auto size = field<uint32_t>(bytes.data() + 4);
            if (size < 8 || size > bytes.size()) throw std::runtime_error("bad cache command length");
            if (field<uint32_t>(bytes.data()) == a64::LC_SEGMENT_64) {
                using Section = a64::section_64;
                using Segment = a64::segment_command_64;
                if (size < sizeof(Segment)) throw std::runtime_error("short cache segment");
                auto seg = field<Segment>(bytes.data());
                if (seg.nsects > (size - sizeof seg) / sizeof(Section))
                    throw std::runtime_error("invalid cache section count");
                for (uint32_t j = 0; j < seg.nsects; ++j) {
                    auto sec = field<Section>(bytes.data() + sizeof seg + j * sizeof(Section));
                    if (sec.flags & (a64::S_ATTR_PURE_INSTRUCTIONS | a64::S_ATTR_SOME_INSTRUCTIONS))
                        result.push_back({sec.addr, sec.size});
                }
            }
            bytes = bytes.subspan(size);
        }
        return result;
    }

    struct CodeLocation { std::string_view name; uint64_t offset; };
    std::optional<CodeLocation> codeLocation(uint64_t address) {
        auto mapping = find(address);
        if (!mapping || !(mapping->table.protection & 4)) return {};
        const auto starts = imageStarts();
        auto it = starts.upper_bound(address);
        if (it == starts.begin()) return {};
        auto [base, name] = *std::prev(it);
        uint64_t budget = 4ull << 20;
        const auto image = imageCommands(base, budget);
        for (const auto& segment : image.segments)
            if ((segment.protection & 4) && address >= segment.base && address - segment.base < segment.size)
                return CodeLocation{name, address - base};
        return {};
    }

    uint64_t addressOf(std::string_view path) {
        if (!state->indexed) indexNames();
        if (state->sharedNames) {
            if (auto address = state->sharedNames->lookup(path)) return *address;
        } else if (auto it = state->names.find(path); it != state->names.end()) return it->second;
        auto terminal = trieEntry(state->aliases, path);
        if (terminal.empty()) return 0;
        auto index = ioswine::leb(terminal);
        if (index >= state->headers.size()) throw std::runtime_error("invalid shared cache path alias");
        return state->headers[index];
    }

    // Cache segments refer to different files. Materialize only the command table,
    // exports and initializer lists for the linker. Executable pages stay lazy.
    Image library(uint64_t address, std::vector<uint8_t>& data, uint64_t& budget) {
        auto image = imageCommands(address, budget);
        auto append = [&](uint64_t start, uint64_t length, bool slide) {
            if (length > budget) throw std::runtime_error("cache metadata exceeds budget");
            budget -= length;
            auto offset = data.size();
            data.resize(offset + length);
            read(start, std::span(data).subspan(offset), slide);
            return offset;
        };
        auto& info = image.info;
        if (info.export_size) {
            auto& seg = image.linkedit;
            auto delta = info.export_off - seg.offset;
            if (info.export_off < seg.offset || delta > seg.bytes || info.export_size > seg.bytes - delta)
                throw std::runtime_error("cache exports outside __LINKEDIT");
            info.export_off = uint32_t(append(seg.base + delta, info.export_size, false));
        } else info.export_off = 0;
        for (auto& init : image.initSections)
            init.offset = append(init.offset, init.length, !init.relative);
        return image;
    }
    bool overlaps(uint64_t address, uint64_t length) const {
        return address < state->limit && address + length > state->first;
    }
    // A VM query can start in a hole between cache mappings.
    const ioswine::dsc::MapSlide* regionAtOrAfter(uint64_t address) const {
        if (auto mapping = find(address)) return &mapping->table;
        auto next = state->mappings.lower_bound(address);
        return next == state->mappings.end() ? nullptr : &next->second.table;
    }
    bool permissions(uint64_t address, unsigned& protection, unsigned& maximum) const {
        auto mapping = find(address);
        if (!mapping || address % kPage) return false;
        auto& m = mapping->table;
        protection = m.protection;
        // A private copy may toggle write access to constant data. Never
        // promote a cache data page to executable or let code become writable.
        maximum = protection & 4 ? protection : m.maxProtection & 3;
        return true;
    }
    bool readPage(uint64_t address, std::span<uint8_t, kPage> page, bool initializerCopy = false) {
        auto mapping = find(address);
        if (!mapping || address % kPage) return false;
        auto& m = mapping->table;
        auto relative = address - m.address;
        mapping->file->read(m.fileOffset + relative, page.data(), page.size());
        auto index = relative / kPage;
        if (index < mapping->slide.count) {
            auto start = mapping->slideStart(index);
            ioswine::dsc::rebase(page, start, mapping->slide.valueAdd, address,
                [&](uint64_t target, unsigned key, uint64_t disc) {
                    if (!auth) throw std::runtime_error("cache requires ARM64e PAC");
                    auto signedValue = auth->sign(target, key, disc);
                    return initializerCopy ? auth->authenticate(signedValue, key, disc) : signedValue;
                });
        }
        return true;
    }
};
} // namespace iuwp

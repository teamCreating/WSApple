#pragma once
#include "../runtime/types.hpp"
#include "kernel/macho.h"
#include "kernel/vm.h"
#include "../../third_party/ioswine/slice.hpp"
#include "../../third_party/x86sim/macho.h"
#include "../../../core/macho/load.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace iuwp {
using namespace idroid::vm;
constexpr uint64_t maxMapped = 256ull << 20;

struct Segment {
    uint64_t base, size, offset, bytes;
    uint32_t protection, maximum;
};

class SharedCache;
struct PointerAuth {
    virtual ~PointerAuth() = default;
    virtual uint64_t sign(uint64_t value, unsigned key, uint64_t modifier) = 0;
    virtual uint64_t authenticate(uint64_t value, unsigned key, uint64_t modifier) = 0;
};
std::shared_ptr<PointerAuth> makeAuth(bool arm64eABI = true);

struct Image {
    std::shared_ptr<SharedCache> cache;
    std::shared_ptr<PointerAuth> auth;
    bool arm64e = false;
    bool hasCodeSignature = false;
    bool interpreterArm64e = false;
    struct Code { uint64_t base, size; };
    Code allImages{};
    struct InitSection { uint64_t offset, length; bool relative; uint64_t address; };
    std::vector<Code> instructions;
    std::vector<InitSection> initSections;
    std::vector<uint64_t> initializers;
    std::vector<std::string> rpaths;
    std::vector<Segment> segments;
    // Boot images retain the exact validated dyld snapshot across an exec
    // preparation that may replace the loader's thread-local cache entry.
    std::shared_ptr<const std::vector<uint8_t>> interpreterFile;
    size_t firstInterpreterSegment = 0;
    Bytes segmentData(size_t index, Bytes executable) const {
        const auto& segment = segments[index];
        const Bytes source = interpreterFile && index >= firstInterpreterSegment ?
                             Bytes(*interpreterFile) : executable;
        if (segment.offset > source.size() || segment.bytes > source.size() - segment.offset)
            throw std::runtime_error("invalid segment file range");
        return source.subspan(segment.offset, segment.bytes);
    }
    std::vector<Segment> byOrdinal;
    std::vector<std::string> dependencies;
    std::vector<size_t> reexports;
    Segment linkedit{};
    ioswine::dyld_info_command info{};
    a64::linkedit_data_command chains{};
    std::string interpreter;
    std::array<uint8_t, 16> uuid{};
    uint64_t header = 0;
    bool viaDyld = false;
    bool trace = false;
    uint64_t entry = 0;
    uint64_t stack = 1 << 20;
};

template<class T>
T field(const uint8_t* p) {
    T value;
    std::memcpy(&value, p, sizeof value);
    return value;
}

enum class LoadMode { direct, dynamic, linker, embedded, library, cached };

inline Image parse(Bytes file, LoadMode mode = LoadMode::direct, uint64_t slide = 0,
                   uint64_t cacheHeader = 0) {
    using namespace idroid::macho;
    const bool linker = mode == LoadMode::linker;
    const bool cached = mode == LoadMode::cached;
    const bool library = mode == LoadMode::library || cached;
    const auto filetype = linker ? a64::MH_DYLINKER : library ? a64::MH_DYLIB : a64::MH_EXECUTE;
    constexpr uint32_t dyldInfo = 0x22, chainedFixups = 0x80000034;

    Image result;
    uint64_t mapped = 0;
    bool hasSections = false;
    wsapple::macho::LoadInfo parsed{};
    using wsapple::macho::Source;
    const auto source = cached ? Source::CacheCommands : Source::File;
    auto visit = [&](uint32_t type, uint32_t size, const uint8_t* p, const wsapple::macho::Segment& seg) {
        if (type == a64::LC_SEGMENT_64) {
            Segment s{seg.vmaddr, seg.vmsize, seg.fileoff, seg.filesize, seg.initprot, seg.maxprot};
            hasSections |= seg.nsects != 0;
            result.byOrdinal.emplace_back();
            if (!linker && !library && !s.base && !s.bytes && !s.protection && s.size <= kGuestLo) return;
            if (s.base > UINT64_MAX - slide) throw std::runtime_error("segment slide overflow");
            s.base += slide;
            if (s.base < kGuestLo || (!cached && s.base % kPage) || s.base >= guest_hi() ||
                s.size > guest_hi() - s.base || (s.protection & 6) == 6)
                throw std::runtime_error("invalid segment range or protection");
            if (!s.size) {
                // The system dyld reads this policy marker from the original
                // load commands. Keep its ordinal but map no pages over the
                // next segment, which can start at exactly the same address.
                // 24C69 watchdogd also carries __INFO_FILTER,__disable.
                const a64::section_64 restrictMarker{"__restrict", "__RESTRICT", seg.vmaddr, 0,
                                                     uint32_t(seg.fileoff), 0, 0, 0, 0, 0, 0, 0};
                const a64::section_64 filterMarker{"__disable", "__INFO_FILTER", seg.vmaddr, 0,
                                                   uint32_t(seg.fileoff), 0, 0, 0, 0, 0, 0, 0};
                auto matches = [&](const a64::section_64& marker) {
                    return !std::memcmp(seg.segname, marker.segname, sizeof seg.segname) &&
                           !std::memcmp(p + sizeof seg, &marker, sizeof marker);
                };
                if (mode != LoadMode::dynamic || seg.nsects != 1 || seg.flags != 4 ||
                    seg.initprot != 3 || seg.maxprot != 3 || seg.fileoff > UINT32_MAX ||
                    (!matches(restrictMarker) && !matches(filterMarker)))
                    throw std::runtime_error("invalid empty segment");
                return;
            }
            mapped += round_up(s.size);
            if (!cached && mapped > maxMapped) throw std::runtime_error("image exceeds memory budget");
            if (cached && !std::memcmp(seg.segname, "__LINKEDIT", 11)) result.linkedit = s;
            for (uint32_t off = sizeof seg; off < size; off += sizeof(a64::section_64)) {
                const auto section = field<a64::section_64>(p + off);
                auto kind = section.flags & 255;
                if (kind == 0x16 || kind == 9) {
                    const uint64_t start = cached ? section.addr : section.offset;
                    const auto origin = cached ? s.base : s.offset;
                    if (start < origin || start - origin > s.bytes ||
                        section.size > s.bytes - (start - origin) ||
                        section.size % (kind == 9 ? 8 : 4))
                        throw std::runtime_error("invalid initializer section");
                    result.initSections.push_back({start, section.size, kind == 0x16,
                                                   s.base + (start - origin)});
                }
                if (!(section.flags & (a64::S_ATTR_PURE_INSTRUCTIONS | a64::S_ATTR_SOME_INSTRUCTIONS))) continue;
                auto base = section.addr + slide;
                auto length = section.size;
                if (!(s.protection & 4) || base % 4 || base < s.base ||
                    base - s.base > s.bytes || length > s.bytes - (base - s.base))
                    throw std::runtime_error("invalid instruction section");
                result.instructions.push_back({base, length});
            }
            result.byOrdinal.back() = s;
            result.segments.push_back(s);
        } else if (type == 0xc || type == 0x80000018 || type == 0x8000001f ||
                   type == 0x20 || type == 0x80000023) {
            if (size < sizeof(a64::dylib_command)) throw std::runtime_error("short dylib command");
            auto start = field<a64::dylib_command>(p).dylib.name_offset;
            if (start < sizeof(a64::dylib_command) || start >= size || !p[start] ||
                !std::memchr(p + start, 0, size - start))
                throw std::runtime_error("invalid dependency name");
            result.dependencies.emplace_back(reinterpret_cast<const char*>(p + start));
            if (type == 0x8000001f) result.reexports.push_back(result.dependencies.size());
        } else if (type == 0x8000001c) {
            if (size < 16) throw std::runtime_error("invalid LC_RPATH");
            auto start = field<uint32_t>(p + 8);
            if (start < 12 || start >= size || !p[start] || !std::memchr(p + start, 0, size - start))
                throw std::runtime_error("invalid LC_RPATH name");
            result.rpaths.emplace_back(reinterpret_cast<const char*>(p + start));
        } else if (type == 0x1d) { // LC_CODE_SIGNATURE
            result.hasCodeSignature = true;
        } else if ((type & 0x7fffffff) == dyldInfo) {
            if (size < sizeof result.info) throw std::runtime_error("truncated dyld info");
            result.info = field<ioswine::dyld_info_command>(p);
            if (mode == LoadMode::direct)
                for (int offset : {12, 20, 28, 36})
                    if (field<uint32_t>(p + offset)) throw std::runtime_error("dyld required");
        } else if (type == chainedFixups) {
            if (size < 16) throw std::runtime_error("truncated chained fixups");
            result.chains = field<a64::linkedit_data_command>(p);
            if (mode == LoadMode::direct && result.chains.datasize)
                throw std::runtime_error("dyld chained fixups required");
        } else if (type == a64::LC_DYLD_EXPORTS_TRIE) {
            if (size < sizeof(a64::linkedit_data_command)) throw std::runtime_error("truncated exports");
            auto data = field<a64::linkedit_data_command>(p);
            result.info.export_off = data.dataoff;
            result.info.export_size = data.datasize;
        }
    };
    if (auto error = wsapple::macho::parse_image(file.data(), file.size(), source, parsed, visit, filetype))
        throw std::runtime_error(error);
    const auto& h = parsed.header;
    result.arm64e = (h.cpusubtype & ioswine::CPU_SUBTYPE_MASK) == ioswine::CPU_SUBTYPE_ARM64E;
    std::memcpy(result.uuid.data(), parsed.uuid, result.uuid.size());
    if (parsed.interpreter_size) {
        if (linker) throw std::runtime_error("invalid interpreter");
        result.interpreter.assign(reinterpret_cast<const char*>(file.data() + parsed.interpreter_offset),
                                  parsed.interpreter_size);
    }
    if (!library) {
        if (parsed.entry_kind != (linker ? a64::LC_UNIXTHREAD : a64::LC_MAIN))
            throw std::runtime_error("missing Mach-O entry");
        result.entry = parsed.entry_vmaddr + slide;
    }
    if (linker && parsed.all_image_size)
        result.allImages = {parsed.all_image_info + slide, parsed.all_image_size};
    if (!library && parsed.stack_size) {
        if (parsed.stack_size > 64ull << 20) throw std::runtime_error("stack exceeds memory budget");
        result.stack = round_up(parsed.stack_size);
    }
    std::sort(result.segments.begin(), result.segments.end(),
              [](auto a, auto b) { return a.base < b.base; });
    uint64_t end = 0;
    for (auto s : result.segments) {
        if (s.base < end) throw std::runtime_error("overlapping segments");
        end = s.base + (cached ? s.size : round_up(s.size));
        if ((cached ? s.base == cacheHeader : !s.offset) &&
            s.bytes >= kHeaderSize + uint64_t(h.sizeofcmds) && (s.protection & 1)) {
            if (result.header) throw std::runtime_error("ambiguous Mach-O header");
            result.header = s.base;
        }
    }
    if (!result.header || (linker && result.entry < result.header + kHeaderSize + h.sizeofcmds))
        throw std::runtime_error("missing Mach-O header or invalid linker entry");
    // A freestanding, sectionless MH_EXECUTE can describe code solely by
    // LC_MAIN and one RX segment. Never treat the load commands as code.
    if (!hasSections && !library && !linker && result.segments.size() == 1 &&
        result.interpreter.empty() && result.dependencies.empty()) {
        const auto& text = result.segments.front();
        const auto begin = result.header + kHeaderSize + h.sizeofcmds;
        if (text.protection == 5 && result.entry >= begin && result.entry % 4 == 0 &&
            result.entry + 4 <= text.base + text.bytes)
            result.instructions.push_back({begin, text.base + text.bytes - begin});
    }
    return result;
}

inline void appendInterpreterSegments(Image& exe, Bytes interpreter, size_t fileOffset) {
    if (exe.interpreter.empty()) throw std::runtime_error("no LC_LOAD_DYLINKER");
    auto last = exe.segments.back();
    auto slide = last.base + round_up(last.size) + kPage;
    auto dyld = parse(interpreter, LoadMode::linker, slide);
    exe.interpreterArm64e = dyld.arm64e;
    exe.instructions.insert(exe.instructions.end(), dyld.instructions.begin(), dyld.instructions.end());
    exe.allImages = dyld.allImages;
    uint64_t total = exe.stack;
    for (auto& s : exe.segments) total += round_up(s.size);
    for (auto s : dyld.segments) {
        total += round_up(s.size);
        if (total > maxMapped || s.base + round_up(s.size) > guest_hi() - exe.stack)
            throw std::runtime_error("interpreter exceeds address space");
        s.offset += fileOffset;
        exe.segments.push_back(s);
    }
    exe.entry = dyld.entry;
    exe.viaDyld = true;
}

inline void loadInterpreter(Image& exe, std::vector<uint8_t>& file, Bytes interpreter) {
    appendInterpreterSegments(exe, interpreter, file.size());
    file.insert(file.end(), interpreter.begin(), interpreter.end());
}

inline void loadSystemInterpreter(Image& exe, std::shared_ptr<const std::vector<uint8_t>> interpreter) {
    const auto first = exe.segments.size();
    appendInterpreterSegments(exe, *interpreter, 0);
    exe.firstInterpreterSegment = first;
    exe.interpreterFile = std::move(interpreter);
}
} // namespace iuwp

// SPDX-License-Identifier: MIT
#pragma once
#include "slice.hpp"

namespace wsapple::macho {

constexpr uint32_t MH_EXECUTE = 2, MH_DYLIB = 6, MH_DYLINKER = 7;
constexpr uint32_t LC_UNIXTHREAD = 0x5, LC_LOAD_DYLINKER = 0xe, LC_SEGMENT_64 = 0x19,
                   LC_UUID = 0x1b, LC_MAIN = 0x80000028;

// Fixed-width values only. Both the C ABI and iNT receive offsets relative to
// the selected thin image. The caller owns the bytes and applies the VM slide.
struct Segment {
    uint32_t cmd, cmdsize;
    char segname[16];
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t maxprot, initprot, nsects, flags;
};
struct LoadInfo {
    mach_header_64 header;
    uint64_t entry, entry_vmaddr, stack_size, interpreter_offset, all_image_info, all_image_size;
    uint32_t entry_kind, interpreter_size, segment_count, has_uuid;
    uint8_t uuid[16];
};
static_assert(sizeof(Segment) == 72 && sizeof(LoadInfo) == 112);

template<typename T>
inline T load_field(const uint8_t* data) noexcept {
    T value;
    std::memcpy(&value, data, sizeof value);
    return value;
}

// A cached library provides just its header and command table. Its segment
// contents belong to the cache mappings, not to the supplied command buffer.
enum class Source { File, CacheCommands };

// Walk exactly ncmds complete commands. The visitor can process platform-
// specific data such as import tables, but must discard its results on error.
// Error messages are static strings. No allocation crosses the C ABI.
template<class Visitor>
inline const char* parse_image(const uint8_t* file, uint64_t length, Source source,
                               LoadInfo& info, Visitor visit, uint32_t expected_type = 0) {
    info = {};
    if (!file || length < sizeof(mach_header_64)) return "truncated Mach-O";
    auto& h = info.header;
    h = load_field<mach_header_64>(file);
    if (h.magic != MH_MAGIC_64 || h.cputype != CPU_TYPE_ARM64 ||
        (h.cpusubtype & CPU_SUBTYPE_MASK) > CPU_SUBTYPE_ARM64E) {
        if (expected_type == MH_EXECUTE) return "expected a thin ARM64 MH_EXECUTE";
        if (expected_type == MH_DYLINKER) return "expected ARM64 MH_DYLINKER";
        if (expected_type == MH_DYLIB) return "expected ARM64 MH_DYLIB";
        return "expected a thin ARM64 Mach-O";
    }
    if (expected_type && h.filetype != expected_type)
        return expected_type == MH_DYLINKER ? "expected ARM64 MH_DYLINKER" :
               expected_type == MH_DYLIB ? "expected ARM64 MH_DYLIB" : "expected a thin ARM64 MH_EXECUTE";
    if (!slice_contains(length, sizeof h, h.sizeofcmds)) return "truncated command table";

    const auto* p = file + sizeof h;
    uint32_t remaining = h.sizeofcmds;
    for (uint32_t i = 0; i < h.ncmds; ++i) {
        if (remaining < 8) return "truncated load command";
        const auto type = load_field<uint32_t>(p);
        const auto size = load_field<uint32_t>(p + 4);
        if (size < 8 || size % 8 || size > remaining) return "invalid load command";
        Segment seg{};
        switch (type) {
        case LC_SEGMENT_64: {
            if (size < sizeof seg) return "short segment";
            seg = load_field<Segment>(p);
            if (size != sizeof seg + uint64_t(seg.nsects) * 80)
                return "invalid segment command";
            if (!slice_contains(UINT64_MAX, seg.vmaddr, seg.vmsize) ||
                seg.filesize > seg.vmsize ||
                (source == Source::File && !slice_contains(length, seg.fileoff, seg.filesize)) ||
                seg.maxprot > 7 || (seg.initprot & ~seg.maxprot))
                return "invalid segment range or protection";
            ++info.segment_count;
            if (h.filetype != MH_DYLINKER || (std::memcmp(seg.segname, "__DATA", 7) &&
                                              std::memcmp(seg.segname, "__DATA_DIRTY", 13))) break;
            for (uint32_t off = sizeof seg; off < size; off += 80) {
                const uint8_t* section = p + off;
                if (std::memcmp(section, "__all_image_info", 16) ||
                    std::memcmp(section + 16, seg.segname, 16)) continue;
                const auto address = load_field<uint64_t>(section + 32);
                const auto bytes = load_field<uint64_t>(section + 40);
                if (info.all_image_size || !bytes || address < seg.vmaddr ||
                    !slice_contains(seg.vmsize, address - seg.vmaddr, bytes))
                    return "invalid dyld image info section";
                info.all_image_info = address;
                info.all_image_size = bytes;
            }
            break;
        }
        case LC_LOAD_DYLINKER: {
            if (info.interpreter_size || size < 16) return "invalid LC_LOAD_DYLINKER";
            const auto start = load_field<uint32_t>(p + 8);
            if (start < 12 || start >= size || !p[start]) return "invalid interpreter name";
            const auto* end = static_cast<const uint8_t*>(std::memchr(p + start, 0, size - start));
            if (!end) return "unterminated interpreter name";
            info.interpreter_offset = uint64_t(p - file) + start;
            info.interpreter_size = static_cast<uint32_t>(end - (p + start));
            break;
        }
        case LC_UUID:
            if (size != 24 || info.has_uuid) return "invalid LC_UUID";
            std::memcpy(info.uuid, p + 8, sizeof info.uuid);
            info.has_uuid = 1;
            break;
        case LC_UNIXTHREAD:
            if (size < 288 || info.entry_kind || load_field<uint32_t>(p + 8) != 6 ||
                load_field<uint32_t>(p + 12) != 68) return "invalid ARM_THREAD_STATE64";
            info.entry_kind = type;
            info.entry = load_field<uint64_t>(p + 16 + 32 * 8);
            break;
        case LC_MAIN:
            if (size != 24 || info.entry_kind) return "invalid LC_MAIN";
            info.entry_kind = type;
            info.entry = load_field<uint64_t>(p + 8);
            info.stack_size = load_field<uint64_t>(p + 16);
            break;
        case 0x2c: // LC_ENCRYPTION_INFO_64
        case 0x21: // LC_ENCRYPTION_INFO
            if (size < 24 || load_field<uint32_t>(p + 16)) return "invalid or encrypted image";
            break;
        }
        visit(type, size, p, seg);
        remaining -= size;
        p += size;
    }
    if (remaining) return "invalid command count";

    // Command order is arbitrary. Resolve the entry only after validating all
    // segments, using file coordinates for LC_MAIN and VM coordinates for the
    // ARM thread PC. An executable zero-fill page is not an entry point.
    if (source == Source::File && (h.filetype == MH_EXECUTE || h.filetype == MH_DYLINKER)) {
        const auto table_end = sizeof h + uint64_t(h.sizeofcmds);
        bool header = false, entry = false;
        p = file + sizeof h;
        for (uint32_t i = 0; i < h.ncmds; ++i) {
            const auto* command = p;
            p += load_field<uint32_t>(p + 4);
            if (load_field<uint32_t>(command) != LC_SEGMENT_64) continue;
            const auto seg = load_field<Segment>(command);
            if (!seg.fileoff && seg.filesize >= table_end && (seg.initprot & 1)) {
                if (header) return "ambiguous Mach-O header";
                header = true;
            }
            const auto origin = info.entry_kind == LC_MAIN ? seg.fileoff : seg.vmaddr;
            if (!info.entry_kind || !(seg.initprot & 4) || info.entry < origin) continue;
            const auto offset = info.entry - origin;
            if (!slice_contains(seg.filesize, offset, 4)) continue;
            if (entry) return "ambiguous entry";
            if (seg.fileoff + offset < table_end) return "entry inside load commands";
            info.entry_vmaddr = seg.vmaddr + offset;
            if (info.entry_vmaddr % 4) return "misaligned ARM64 entry";
            entry = true;
        }
        if (!header) return "missing readable Mach-O header";
        if (info.entry_kind && !entry) return "entry outside executable segment";
    }
    return nullptr;
}
} // namespace wsapple::macho

// MIT, Copyright (c) 2026 ioswine contributors. See LICENSE.
// Adapted from dipa-studio/ioswine loader/macho.{c,h} at 6abc931e.
// Both runtimes use the same validation. Only the preferred CPU subtype varies.
#pragma once
#include <cstdint>
#include <cstring>
namespace wsapple::macho {
enum class Preference { Arm64, Arm64e };

constexpr uint32_t MH_MAGIC_64 = 0xfeedfacfu;
constexpr uint32_t FAT_MAGIC = 0xcafebabeu;
constexpr uint32_t FAT_CIGAM = 0xbebafecau;
constexpr uint32_t FAT_MAGIC_64 = 0xcafebabfu;
constexpr uint32_t FAT_CIGAM_64 = 0xbfbafecau;
constexpr uint32_t FAT_MAX_ARCHS = 64u;
constexpr uint32_t CPU_TYPE_ARM64 = 0x0100000c;
constexpr uint32_t CPU_SUBTYPE_MASK = 0x00ffffff;
constexpr uint32_t CPU_SUBTYPE_ARM64_ALL = 0u;
constexpr uint32_t CPU_SUBTYPE_ARM64_V8 = 1u;
constexpr uint32_t CPU_SUBTYPE_ARM64E = 2;
struct fat_header {
    uint32_t magic, nfat_arch;
};
struct fat_arch {
    uint32_t cputype, cpusubtype, offset, size, align;
};
struct fat_arch_64 {
    uint32_t cputype, cpusubtype;
    uint64_t offset, size;
    uint32_t align, reserved;
};

struct mach_header_64 {
    uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags, reserved;
};
static_assert(sizeof(fat_header) == 8 && sizeof(fat_arch) == 20 && sizeof(fat_arch_64) == 32);
static_assert(sizeof(mach_header_64) == 32);

enum macho_slice_status {
    MACHO_SLICE_OK = 0,
    MACHO_SLICE_NOT_MACHO,
    MACHO_SLICE_TRUNCATED,
    MACHO_SLICE_BAD_FAT,
    MACHO_SLICE_NO_ARM64,
    MACHO_SLICE_BAD_HEADER,
};

struct macho_slice {
    uint64_t offset;
    uint64_t size;
    uint32_t cputype;
    uint32_t cpusubtype;
    int      is_fat;
};
inline uint32_t read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

inline uint64_t read_be64(const uint8_t *p) {
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4);
}

inline bool slice_contains(uint64_t size, uint64_t off, uint64_t len) {
    return off <= size && len <= size - off;
}

inline int arm64_subtype_priority(uint32_t cpusubtype, Preference preference) {
    switch (cpusubtype & CPU_SUBTYPE_MASK) {
    case CPU_SUBTYPE_ARM64_ALL: return preference == Preference::Arm64e ? 2 : 3;
    case CPU_SUBTYPE_ARM64_V8:  return preference == Preference::Arm64e ? 1 : 2;
    case CPU_SUBTYPE_ARM64E:    return preference == Preference::Arm64e ? 3 : 1;
    default:                    return 0;
    }
}

// Thin images pass through for the loader's own CPU and file-type checks.
// A universal file must have a complete table, including entries after the
// preferred slice. Validate the selected inner header against that table.
inline int select_slice(const uint8_t *file, uint64_t file_size, Preference preference,
                        macho_slice *out) noexcept {
    if (out) memset(out, 0, sizeof *out);
    if (!file || !out || file_size < 4) return MACHO_SLICE_TRUNCATED;

    uint32_t le_magic;
    memcpy(&le_magic, file, sizeof le_magic);
    if (le_magic == MH_MAGIC_64) {
        if (file_size < sizeof(struct mach_header_64)) return MACHO_SLICE_TRUNCATED;
        struct mach_header_64 mh;
        memcpy(&mh, file, sizeof mh);
        out->offset = 0;
        out->size = file_size;
        out->cputype = mh.cputype;
        out->cpusubtype = mh.cpusubtype;
        out->is_fat = 0;
        return MACHO_SLICE_OK;
    }

    /* Mach-O fat headers are always big-endian on disk: 0xcafebabe (FAT_MAGIC,
       read as FAT_CIGAM on little-endian) or 0xcafebabf (FAT_MAGIC_64 / FAT_CIGAM_64). */
    uint32_t be_magic = read_be32(file);
    if (be_magic != FAT_MAGIC && be_magic != FAT_MAGIC_64) return MACHO_SLICE_NOT_MACHO;
    if (file_size < sizeof(struct fat_header)) return MACHO_SLICE_TRUNCATED;

    int is_fat64 = (be_magic == FAT_MAGIC_64);
    uint32_t nfat = read_be32(file + 4);
    if (!nfat || nfat > FAT_MAX_ARCHS) return MACHO_SLICE_BAD_FAT;

    uint64_t entry_size = is_fat64 ? sizeof(struct fat_arch_64) : sizeof(struct fat_arch);
    uint64_t header_end = sizeof(struct fat_header) + (uint64_t)nfat * entry_size;
    if (header_end > file_size) return MACHO_SLICE_TRUNCATED;

    int best_prio = 0;
    uint64_t best_offset = 0, best_size = 0;
    uint32_t best_cpusubtype = 0;
    struct Range { uint64_t begin, end; } ranges[FAT_MAX_ARCHS];

    for (uint32_t i = 0; i < nfat; i++) {
        const uint8_t *e = file + sizeof(struct fat_header) + (uint64_t)i * entry_size;
        uint32_t cputype = read_be32(e);
        uint32_t cpusubtype = read_be32(e + 4);
        uint64_t offset, size;
        uint32_t align;
        if (is_fat64) {
            offset = read_be64(e + 8);
            size = read_be64(e + 16);
            align = read_be32(e + 24);
            if (read_be32(e + 28)) return MACHO_SLICE_BAD_FAT; // reserved
        } else {
            offset = read_be32(e + 8);
            size = read_be32(e + 12);
            align = read_be32(e + 16);
        }
        if (offset < header_end || !size || !slice_contains(file_size, offset, size) ||
            align > 30 || (offset & ((uint64_t{1} << align) - 1)))
            return MACHO_SLICE_BAD_FAT;
        // The bounded table is small. Reject overlapping slices, even if one is
        // for another architecture, before a preferred slice can be returned.
        for (uint32_t j = 0; j < i; ++j)
            if (offset < ranges[j].end && ranges[j].begin < offset + size)
                return MACHO_SLICE_BAD_FAT;
        ranges[i] = {offset, offset + size};

        if (cputype == CPU_TYPE_ARM64) {
            int prio = arm64_subtype_priority(cpusubtype, preference);
            if (prio > best_prio) {
                best_prio = prio;
                best_offset = offset;
                best_size = size;
                best_cpusubtype = cpusubtype;
            }
        }
    }

    if (!best_prio) return MACHO_SLICE_NO_ARM64;
    if (best_offset & 7) return MACHO_SLICE_BAD_FAT;
    if (best_size < sizeof(struct mach_header_64)) return MACHO_SLICE_BAD_HEADER;

    struct mach_header_64 mh;
    memcpy(&mh, file + best_offset, sizeof mh);
    if (mh.magic != MH_MAGIC_64 || mh.cputype != CPU_TYPE_ARM64 ||
        (mh.cpusubtype & CPU_SUBTYPE_MASK) != (best_cpusubtype & CPU_SUBTYPE_MASK))
        return MACHO_SLICE_BAD_HEADER;

    out->offset = best_offset;
    out->size = best_size;
    out->cputype = mh.cputype;
    out->cpusubtype = mh.cpusubtype;
    out->is_fat = 1;
    return MACHO_SLICE_OK;
}
} // namespace wsapple::macho

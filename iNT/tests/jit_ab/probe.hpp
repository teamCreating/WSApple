// Test host only. Keep one record per engine, even for force-terminated workers.
// No handle is inherited and no guest data or host code is stored.
#include <filesystem>
#include <cstdint>
#include <cstring>
#if JIT_HEAT
extern "C" void iuwp_hot_region_stats(uc_engine*, uint64_t[2]);
#endif
struct BootProbe {
    struct Site {
        uint64_t pc;
        uint32_t flags, cflags;
        uint16_t size, bytes;
        uint32_t cpu;
        uint64_t tick;
    };
    static_assert(sizeof(Site) == 32);
    struct Totals {
        uint64_t pid, guest, start, tick, bytes, blocks, nanos, unwind, rotations, flushes,
                 published, reused, samples, closed, extra[12];
    };
    static_assert(sizeof(Totals) == 208);
    struct Record {
        Totals t;
        Site sites[4096];
    };
    Record *mapped = nullptr;
    uint64_t *native = nullptr, *extra = nullptr;
    uc_engine *engine = nullptr;
    void attach(uc_engine *uc, uint64_t *stats, uint64_t *bodies, uint64_t *details,
                unsigned guest) {
        wchar_t exe[32768];
        auto n = GetModuleFileNameW(nullptr, exe, 32768);
        if (!n || n >= 32768) throw std::runtime_error("Missing benchmark executable path");
        auto folder = std::filesystem::path(exe).parent_path() / "counters";
        LARGE_INTEGER stamp;
        QueryPerformanceCounter(&stamp);
        auto file = folder / (std::to_wstring(GetCurrentProcessId()) + L"-" +
                              std::to_wstring(stamp.QuadPart) + L".bin");
        HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) throw std::runtime_error("Missing benchmark counter directory");
        HANDLE section = CreateFileMappingW(h, nullptr, PAGE_READWRITE, 0, sizeof(Record), nullptr);
        CloseHandle(h);
        if (!section) throw std::runtime_error("Cannot allocate benchmark counters");
        mapped = static_cast<Record *>(MapViewOfFile(section, FILE_MAP_WRITE, 0, 0, sizeof(Record)));
        CloseHandle(section);
        if (!mapped) throw std::runtime_error("Cannot map benchmark counters");
        engine = uc;
        native = bodies;
        extra = details;
        mapped->t.pid = GetCurrentProcessId();
        mapped->t.guest = guest;
        mapped->t.start = GetTickCount64();
        stats[3] = reinterpret_cast<uintptr_t>(this);
    }
    void snapshot() {
        auto& t = mapped->t;
        t.tick = GetTickCount64();
        t.published = native[0];
        t.reused = native[1];
#if JIT_HEAT
        iuwp_hot_region_stats(engine, t.extra);
#elif JIT_PEERS
        std::memcpy(t.extra, extra, 2 * sizeof(uint64_t));
#elif JIT_RANGES
        iuwp_invalidation_sample(engine);
        std::memcpy(t.extra, extra, 12 * sizeof(uint64_t));
#endif
    }
    void finish() {
        if (!mapped) return;
        snapshot();
        mapped->t.closed = 1;
    }
    ~BootProbe() { if (mapped) UnmapViewOfFile(mapped); }
};

extern "C" void jit_ab_record(uint64_t *stats, uint64_t pc, uint32_t flags, uint32_t cflags,
                             uint32_t size, uint32_t bytes, uint64_t rotations, uint64_t flushes) {
    auto *p = reinterpret_cast<BootProbe *>(stats[3]);
    if (!p) return;
    auto& t = p->mapped->t;
    t.bytes += bytes;
    ++t.blocks;
    t.nanos = stats[0];
    t.unwind = stats[2];
    t.rotations = rotations;
    t.flushes = flushes;
    // Deterministic 1/512 PC sample, retain every occurrence of selected sites.
    if ((((pc >> 2) * UINT64_C(0x9e3779b97f4a7c15)) >> 55) == 0) {
        auto i = t.samples++;
        if (i < 4096) {
            p->mapped->sites[i] = {pc, flags, cflags, uint16_t(size), uint16_t(bytes),
                                   GetCurrentProcessorNumber(), GetTickCount64()};
        }
    }
    if ((t.blocks & 1023) == 1) p->snapshot();
}

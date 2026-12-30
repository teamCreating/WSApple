// Optional offline check against the phone's unmodified 24C69 dyld cache.
#include "../src/loader/poster_snapshots.hpp"
#include <cstdio>
#include <source_location>

using namespace iuwp;
using Page = PosterSnapshots::Page;

static void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok) throw std::runtime_error("snapshot check failed at line " + std::to_string(loc.line()));
}

static uint32_t word(const Page& page, uint64_t pc) {
    uint32_t value;
    std::memcpy(&value, page.data() + pc % kPage, sizeof value);
    return value;
}

static void verify(const std::filesystem::path& path) {
    SharedCache cache(path);
    check(cache.mainUuid() == PosterSnapshots::phone);
    struct Site { uint64_t pc; uint32_t original; };
    constexpr Site sites[] = {
        {0x1a8d589fc, 0x1a9f17e2}, // _FBSSnapshot
        {0x1b48a8718, 0x14dffac2}, // +[PUIImageOnDiskFormat defaultFormat]
        {0x1b4904548, 0xd503237f}, // +[PUIImageOnDiskFormat png]
        {0x21f7971a0, 0x94269c04}, // PBFHomeScreenPreviewImageBuilder
    };
    for (auto [pc, original] : sites) {
        const auto base = round_down(pc);
        auto rx = cache.immutableRange(base);
        check(rx && rx->protection == 5);
        Page source;
        check(cache.readPage(base, source) && word(source, pc) == original);
        for (unsigned mask = 0; mask < 8; ++mask) {
            const PosterSnapshots policy{bool(mask & 1), bool(mask & 2), bool(mask & 4)};
            const bool apply = (policy.enabled && (pc == sites[0].pc || (policy.software && pc == sites[1].pc))) ||
                               (policy.bitmapPreview && pc == sites[3].pc);
            check(policy.needsCopy(base) == apply);
            auto copy = source;
            check(policy.apply(cache, base, copy) == apply);
            if (!apply) {
                check(copy == source);
                continue;
            }
            const auto instruction = word(copy, pc);
            if (pc == sites[0].pc) {
                check(instruction == 0x52800002); // mov w2, #0
            } else if (pc == sites[3].pc) {
                constexpr auto code = PosterSnapshots::drawLayer();
                check(instruction == 0x1e681920 && (code.back() >> 26) == 5);
                check(pc + sizeof code - 4 + (code.back() & 0x03ffffff) * 4 == 0x21f7973e4);
                std::memcpy(copy.data() + pc % kPage, source.data() + pc % kPage, sizeof code);
            } else {
                check((instruction >> 26) == 5); // B, never BL
                int64_t offset = instruction & 0x03ffffff;
                if (offset & 0x02000000) offset -= 1ll << 26;
                check(int64_t(pc) + offset * 4 == int64_t(sites[2].pc));
            }
            // The rest of the method and the surrounding page stay intact.
            std::memcpy(copy.data() + pc % kPage, &original, sizeof original);
            check(copy == source);
            for (auto offset : {pc % kPage, uint64_t(0)}) {
                auto changed = source;
                changed[offset] ^= 1;
                auto rejected = changed;
                check(!policy.apply(cache, base, rejected) && rejected == changed);
            }
        }
        Page again;
        check(cache.readPage(base, again) && again == source);
        SharedCache reopened(path);
        check(reopened.readPage(base, again) && again == source);
    }
}

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc > 2) throw std::runtime_error("usage: poster_snapshots [dyld_shared_cache_arm64e]");
        if (argc == 1) {
            std::puts("poster_snapshots: skipped (supply the 24C69 dyld_shared_cache_arm64e path)");
            return 0;
        }
        verify(argv[1]);
        std::puts("poster_snapshots: 24C69 standard gamut, PNG, CPU preview, page guards and cache rereads passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "poster_snapshots: %s\n", e.what());
        return 1;
    }
}

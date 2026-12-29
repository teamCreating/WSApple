// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/loader/sysroot.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>

namespace fs = std::filesystem;
using namespace iuwp;
#define CHECK(cond) do { if (!(cond)) { std::printf("loader_cache check failed at line %d\n", __LINE__); return __LINE__; } } while (false)

namespace iuwp {
struct StubAuth : PointerAuth {
    unsigned id;
    explicit StubAuth(unsigned id) : id(id) {}
    uint64_t sign(uint64_t v, unsigned, uint64_t) override { return v ^ id; }
    uint64_t authenticate(uint64_t v, unsigned, uint64_t) override { return v ^ id; }
};
std::shared_ptr<PointerAuth> makeAuth(bool arm64eABI) {
    return std::make_shared<StubAuth>(arm64eABI ? 1u : 2u);
}
} // namespace iuwp

namespace {
constexpr uint64_t kBase = 0x180000000ull;

template<class T>
void put(std::vector<uint8_t>& buf, size_t off, T value) {
    std::memcpy(buf.data() + off, &value, sizeof value);
}

std::vector<uint8_t> makeCacheFile(uint64_t regionStart, uint64_t regionSize,
                                   uint64_t mapAddr, uint64_t mapSize,
                                   uint32_t prot, const std::array<uint8_t, 16>& id,
                                   std::string_view subSuffix = {}) {
    std::vector<uint8_t> buf(kPage, 0);
    std::memcpy(buf.data(), "dyld_v1   arm64", 15);
    std::memcpy(buf.data() + 0x58, id.data(), id.size());
    put<uint32_t>(buf, 0x10, 0x200);
    put<uint32_t>(buf, 0x14, 1);
    put<uint64_t>(buf, 0xe0, regionStart);
    put<uint64_t>(buf, 0xe8, regionSize);
    put<uint32_t>(buf, 0x138, 0x400);
    put<uint32_t>(buf, 0x13c, 1);
    // MapSlide at 0x400: address, size, fileOffset, slideOffset, slideSize, flags, maxProt, initProt
    put<uint64_t>(buf, 0x400, mapAddr);
    put<uint64_t>(buf, 0x408, mapSize);
    put<uint64_t>(buf, 0x410, 0);
    put<uint32_t>(buf, 0x428, prot);
    put<uint32_t>(buf, 0x42c, prot);
    if (!subSuffix.empty()) {
        put<uint32_t>(buf, 0x188, 0x600);
        put<uint32_t>(buf, 0x18c, 1);
        std::memcpy(buf.data() + 0x600, id.data(), id.size());
        put<uint64_t>(buf, 0x610, kPage);
        std::memcpy(buf.data() + 0x618, subSuffix.data(), subSuffix.size());
    }
    return buf;
}

void writeFile(const fs::path& path, const std::vector<uint8_t>& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    out.close();
}

struct TempDir {
    fs::path path;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
} // namespace

int main(int argc, char** argv) {
    auto dir = fs::temp_directory_path() / (L"iUWP-LoaderCache-" + std::to_wstring(GetCurrentProcessId()) +
                                            L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(dir));
    TempDir cleanup{dir};

    std::array<uint8_t, 16> id{};
    for (size_t i = 0; i < id.size(); ++i) id[i] = uint8_t(i + 1);

    auto mainPath = dir / "dyld_shared_cache_arm64";
    auto subPath = dir / "dyld_shared_cache_arm64.01";
    auto mainData = makeCacheFile(kBase, kPage * 4, kBase, kPage, 1, id, ".01");
    auto subData = makeCacheFile(kBase, kPage * 4, kBase + kPage, kPage, 5, id);
    subData[0x100] = 0x5a;
    writeFile(mainPath, mainData);
    writeFile(subPath, subData);

    // 1. Basic SharedCache + clone() independent auth + matchesMainFile()
    auto sc1 = std::make_shared<SharedCache>(mainPath);
    sc1->auth = makeAuth(true);
    CHECK(sc1->base() == kBase);
    CHECK(sc1->end() == kBase + kPage * 4);
    CHECK(sc1->overlaps(kBase + kPage, kPage));
    CHECK(sc1->matchesMainFile(mainPath));

    auto sc2 = sc1->clone();
    CHECK(sc2.get() != sc1.get());
    CHECK(sc2->auth == nullptr);
    sc2->auth = makeAuth(false);
    CHECK(sc1->auth->sign(0, 0, 0) == 1);
    CHECK(sc2->auth->sign(0, 0, 0) == 2);
    std::array<uint8_t, kPage> page{};
    CHECK(sc2->readPage(kBase + kPage, page));
    CHECK(page[0x100] == 0x5a);

    // 2. openSystemCache reuse vs non-reuse
    auto reused1 = openSystemCache(mainPath, true);
    auto reused2 = openSystemCache(mainPath, true);
    CHECK(reused1.get() != reused2.get());
    CHECK(reused1->base() == reused2->base());
    reused1->auth = makeAuth(true);
    CHECK(reused2->auth == nullptr);
    auto fresh = openSystemCache(mainPath, false);
    CHECK(fresh->base() == kBase);

    // 3. Invalidating main cache file (replaced with new file / different regionSize)
    auto mainPath2 = dir / "dyld_shared_cache_arm64_v2";
    auto subPath2 = dir / "dyld_shared_cache_arm64_v2.01";
    auto mainData2 = makeCacheFile(kBase, kPage * 8, kBase, kPage, 1, id, ".01");
    auto subData2 = makeCacheFile(kBase, kPage * 8, kBase + kPage, kPage, 5, id);
    writeFile(mainPath2, mainData2);
    writeFile(subPath2, subData2);
    CHECK(!reused1->matchesMainFile(mainPath2));
    auto swapped = openSystemCache(mainPath2, true);
    CHECK(swapped->end() == kBase + kPage * 8);

    // Replacing original path with a different file must invalidate the cached entry
    CHECK(reused1->matchesMainFile(mainPath));
    // Re-prime thread_local cache on mainPath, then test replacement with new file
    reused1.reset();
    reused2.reset();
    fresh.reset();
    sc1.reset();
    sc2.reset();
    swapped.reset();
    // Replace mainPath via move from a new file (new file ID)
    auto mainPathTmp = dir / "replacement";
    writeFile(mainPathTmp, mainData2);
    CHECK(MoveFileExW(mainPathTmp.c_str(), mainPath.c_str(), MOVEFILE_REPLACE_EXISTING));
    writeFile(subPath, subData2);
    auto afterReplace = openSystemCache(mainPath, true);
    CHECK(afterReplace->end() == kBase + kPage * 8);
    afterReplace.reset();

    // 4. Subcache symlink rejection via FILE_FLAG_OPEN_REPARSE_POINT
    auto realSub = dir / "real_sub";
    writeFile(realSub, subData);
    auto symMain = dir / "sym_cache";
    auto symSub = dir / "sym_cache.01";
    writeFile(symMain, mainData);
    std::error_code ec;
    fs::create_symlink(realSub, symSub, ec);
    if (!ec) {
        bool rejected = false;
        try {
            SharedCache bad(symMain);
        } catch (const std::runtime_error& err) {
            rejected = std::string_view(err.what()).find("symlink") != std::string_view::npos;
        }
        CHECK(rejected);
        fs::remove(symSub);
    } else {
        std::puts("SKIP subcache symlink creation unavailable");
    }

    // 5. readSystemInterpreter caching, pointer reuse, and invalidation on replacement
    auto interp = dir / "dyld_stub";
    std::vector<uint8_t> v1{1, 2, 3, 4, 5, 6, 7, 8};
    writeFile(interp, v1);
    auto c1 = readSystemInterpreterCached(interp);
    auto c2 = readSystemInterpreterCached(interp);
    CHECK(c1 && c2 && c1.get() == c2.get() && *c1 == v1);
    CHECK(readSystemInterpreter(interp) == v1);
    auto interpTmp = dir / "dyld_stub_v2";
    std::vector<uint8_t> v2{9, 8, 7, 6, 5, 4, 3, 2, 1};
    writeFile(interpTmp, v2);
    CHECK(MoveFileExW(interpTmp.c_str(), interp.c_str(), MOVEFILE_REPLACE_EXISTING));
    auto c3 = readSystemInterpreterCached(interp);
    CHECK(c3 && c3.get() != c1.get() && *c3 == v2);
    CHECK(readSystemInterpreter(interp) == v2);

    // Equal offsets can name different files. An already prepared image
    // must keep its original bytes even after replacement and cache eviction.
    Image split{};
    split.segments = {{0x10000, kPage, 0, v2.size(), 5, 5}, {0x20000, kPage, 0, v1.size(), 5, 5}};
    split.firstInterpreterSegment = 1;
    split.interpreterFile = c1;
    c1.reset();
    c2.reset();
    CHECK(std::ranges::equal(split.segmentData(0, v2), v2));
    CHECK(std::ranges::equal(split.segmentData(1, v2), v1));
    split.segments[1].bytes++;
    bool rejected = false;
    try { (void)split.segmentData(1, v2); } catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);

    // Optional executable and dyld fixture pair. Compare every mapped byte
    // and protection with the contiguous loader still used outside boot.
    if (argc == 3) {
        auto file = readImage(argv[1]);
        auto contiguous = file;
        auto oldImage = parse(file, LoadMode::dynamic);
        auto newImage = oldImage;
        auto linker = readSystemInterpreterCached(argv[2]);
        loadInterpreter(oldImage, contiguous, *linker);
        loadSystemInterpreter(newImage, linker);
        CHECK(newImage.interpreterFile == linker && file.size() + linker->size() == contiguous.size());
        CHECK(newImage.entry == oldImage.entry && newImage.viaDyld == oldImage.viaDyld);
        CHECK(newImage.allImages.base == oldImage.allImages.base && newImage.allImages.size == oldImage.allImages.size);
        CHECK(newImage.segments.size() == oldImage.segments.size());
        for (size_t i = 0; i < newImage.segments.size(); ++i) {
            const auto& a = oldImage.segments[i];
            const auto& b = newImage.segments[i];
            CHECK(a.base == b.base && a.size == b.size && a.protection == b.protection && a.maximum == b.maximum);
            CHECK(std::ranges::equal(oldImage.segmentData(i, contiguous), newImage.segmentData(i, file)));
        }
    }

    // 6. readSystemInterpreter does not cache a reparse point
    auto interpLink = dir / "dyld_link";
    fs::create_symlink(interp, interpLink, ec);
    if (!ec) {
        CHECK(readSystemInterpreter(interpLink) == v2);
        fs::remove(interpLink);
    }

    std::puts("Loader cache tests passed");
    return 0;
}

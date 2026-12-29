// SPDX-License-Identifier: GPL-3.0-or-later
#include "loader/sysroot.hpp"
#include <fstream>
#include <source_location>
#include <thread>

using namespace iuwp;
using namespace ioswine::dsc;
constexpr uint64_t base = 0x180000000ull;
static void check(bool ok, std::source_location loc = std::source_location::current()) {
    if (!ok) throw std::runtime_error("firmware index failure at " + std::to_string(loc.line()));
}

static void verify(const fs::path& path, std::shared_ptr<FirmwareIndex> session, bool shared = true) {
    SharedCache cache(path);
    cache.shareNames(session, path.parent_path(), path);
    check(cache.addressOf("/a") == base + 32 && cache.usingSharedNames() == shared);
    check(cache.addressOf("/b") == base && cache.addressOf("/alias") == base);
    check(!cache.addressOf("/absent") && cache.clone()->addressOf("/a") == base + 32);
    SharedCache reference(path);
    check(reference.imageStarts() == cache.imageStarts());
    if (shared) check(!MapViewOfFile(session->handle(), FILE_MAP_WRITE, 0, 0, 1));
}

static void worker(const fs::path& path, HANDLE section) {
    HANDLE inherited = nullptr;
    check(DuplicateHandle(GetCurrentProcess(), section, GetCurrentProcess(), &inherited,
                          FILE_MAP_READ, TRUE, 0));
    std::wstring host(32768, 0);
    auto length = GetModuleFileNameW(nullptr, host.data(), DWORD(host.size()));
    check(length && length < host.size());
    host.resize(length);
    auto args = L"index --child " + std::to_wstring(uintptr_t(inherited)) + L" \"" + path.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION child{};
    check(CreateProcessW(host.c_str(), args.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &startup, &child));
    CloseHandle(inherited);
    CloseHandle(child.hThread);
    check(WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0);
    DWORD code = 1;
    check(GetExitCodeProcess(child.hProcess, &code) && !code);
    CloseHandle(child.hProcess);
}

static void fixture() {
    auto folder = fs::temp_directory_path() / ("iUWP-names-" + std::to_string(GetCurrentProcessId()) +
                                               "-" + std::to_string(GetTickCount64()));
    check(fs::create_directory(folder));
    auto path = folder / "cache";
    std::vector<uint8_t> bytes(kPage);
    auto put = [&](size_t at, auto item) { std::memcpy(bytes.data() + at, &item, sizeof item); };
    std::memcpy(bytes.data(), "dyld_v1   arm64", 16);
    put(mappingOffset, 0x200u);
    put(regionStart, base);
    put(regionSize, uint64_t(kPage));
    put(mapSlideOffset, 0x400u);
    put(mapSlideCount, 1u);
    put(0x400, MapSlide{base, kPage, 0, 0, 0, 0, 5, 5});
    put(imagesOffset, 0x500u);
    put(imagesCount, 3u);
    put(0x500, ImageInfo{base, 0, 0, 0x620, 0});
    put(0x520, ImageInfo{base + 32, 0, 0, 0x600, 0});
    put(0x540, ImageInfo{base, 0, 0, 0x620, 0});
    std::memcpy(bytes.data() + 0x620, "/b", 3);
    std::memcpy(bytes.data() + 0x600, "/a", 3);
    const uint8_t alias[]{0, 1, '/', 'a', 'l', 'i', 'a', 's', 0, 10, 1, 0, 0};
    put(trieAddress, base + 0x800);
    put(trieSize, uint64_t(sizeof alias));
    std::memcpy(bytes.data() + 0x800, alias, sizeof alias);
    auto write = [&] {
        std::ofstream out(path, std::ios::binary);
        check(bool(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size())));
    };
    write();
    // A previous valid mapping must not cover its exclusive end or a lower gap.
    for (uint64_t address : {base + kPage, base - 1}) {
        put(0x520, ImageInfo{address, 0, 0, 0x600, 0});
        write();
        auto invalid = std::make_shared<FirmwareIndex>();
        bool rejected = false;
        try {
            SharedCache cache(path);
            cache.shareNames(invalid, folder, path);
            cache.addressOf("/a");
        } catch (const std::runtime_error&) { rejected = true; }
        check(rejected && !invalid->handle());
    }
    put(0x520, ImageInfo{base + 32, 0, 0, 0x600, 0});
    write();
    auto session = std::make_shared<FirmwareIndex>();
    verify(path, session);
    worker(path, session->handle());
    auto race = std::make_shared<FirmwareIndex>();
    {
        std::vector<std::thread> threads;
        for (int i = 0; i != 8; ++i) threads.emplace_back([&] { verify(path, race); });
        for (auto& thread : threads) thread.join();
    }
    verify(path, race);
    {
        SharedCache other(path);
        other.shareNames(session, folder.parent_path(), path);
        check(other.addressOf("/b") == base && !other.usingSharedNames());
    }
    auto damaged = [&](bool truncate) {
        auto handle = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                         truncate ? 1 : 8192, nullptr);
        check(handle != nullptr);
        if (!truncate) {
            auto src = MapViewOfFile(session->handle(), FILE_MAP_READ, 0, 0, 0);
            auto dst = MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, 0);
            check(src && dst);
            std::memcpy(dst, src, 1024);
            static_cast<uint8_t*>(dst)[0] ^= 1;
            UnmapViewOfFile(src);
            UnmapViewOfFile(dst);
        }
        verify(path, std::make_shared<FirmwareIndex>(handle), false);
    };
    damaged(true);
    damaged(false);
    const auto timestamp = fs::last_write_time(path);
    bytes[0x601] = 'z';
    write();
    fs::last_write_time(path, timestamp);
    {
        SharedCache changed(path);
        changed.shareNames(session, folder, path);
        check(changed.addressOf("/z") == base + 32 && !changed.addressOf("/a") &&
              !changed.usingSharedNames());
    }
    bytes[0x601] = 'a';
    fs::rename(path, folder / "old");
    write();
    fs::last_write_time(path, timestamp);
    verify(path, session, false);
    auto invalid = std::make_shared<FirmwareIndex>();
    bytes[0x601] = 'b';
    write();
    bool failed = false;
    try {
        SharedCache bad(path);
        bad.shareNames(invalid, folder, path);
        bad.addressOf("/b");
    } catch (const std::runtime_error&) { failed = true; }
    check(failed && !invalid->handle());
    bytes[0x601] = 'a';
    write();
    verify(path, invalid);
    check(fs::remove(path) && fs::remove(folder / "old") && fs::remove(folder));
}

static ULONG64 cycles() {
    ULONG64 value = 0;
    check(QueryThreadCycleTime(GetCurrentThread(), &value));
    return value;
}

static void bench(const fs::path& root) {
    std::string guest;
    auto file = systemCache(root, guest);
    auto session = std::make_shared<FirmwareIndex>();
    using Clock = std::chrono::steady_clock;
    auto measure = [&](int pair, bool shared) {
        auto start = Clock::now();
        auto t0 = cycles();
        SharedCache cache(file);
        auto t1 = cycles();
        auto layout = Clock::now();
        if (shared) cache.shareNames(session, root, file);
        auto address = cache.addressOf("/usr/lib/libSystem.B.dylib");
        auto t2 = cycles();
        auto index = Clock::now();
        check(address && cache.usingSharedNames() == shared);
        for (int i = 0; i < 10000; ++i) {
            check(cache.addressOf("/usr/lib/libSystem.B.dylib") == address);
            check(!cache.addressOf("/not-a-real-install-name"));
        }
        auto t3 = cycles();
        auto us = [](auto d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); };
        std::printf("%d %d %llu %llu %llu %lld %lld\n", pair, int(shared), t1 - t0, t2 - t1,
                    t3 - t2, us(layout - start), us(index - layout));
    };
    measure(-1, true);
    for (int pair = 0; pair < 16; ++pair) {
        measure(pair, pair % 2);
        measure(pair, !(pair % 2));
    }
    SharedCache a(file), b(file);
    b.shareNames(session, root, file);
    check(a.imageStarts() == b.imageStarts() && b.usingSharedNames());

    // Compare every live install name, not just the benchmark's hot key.
    std::ifstream input(file, std::ios::binary);
    auto read = [&](uint32_t offset, auto& value) {
        input.seekg(offset);
        check(bool(input.read(reinterpret_cast<char*>(&value), sizeof value)));
    };
    uint32_t offset, count;
    read(imagesOffset, offset);
    read(imagesCount, count);
    check(count <= 65536);
    for (uint32_t i = 0; i < count; ++i) {
        ImageInfo entry;
        read(offset + i * sizeof entry, entry);
        input.seekg(entry.pathOffset);
        char path[1025];
        check(bool(input.getline(path, sizeof path, '\0')) && !input.eof());
        check(a.addressOf(path) == entry.address && b.addressOf(path) == entry.address);
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && std::wstring_view(argv[1]) == L"--child") {
        verify(argv[3], std::make_shared<FirmwareIndex>(reinterpret_cast<HANDLE>(std::stoull(argv[2]))));
        return 0;
    }
    fixture();
    if (argc == 2) bench(fs::canonical(argv[1]));
    return 0;
}

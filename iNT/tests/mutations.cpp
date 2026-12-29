// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/vfs/mutations.hpp"
#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;
using namespace iuwp;
using namespace idroid::darwin;
using namespace std::literals;
#define CHECK(condition) do { if (!(condition)) { std::printf("Mutation check failed at %d\n", __LINE__); return __LINE__; } } while (false)

struct Fixture {
    fs::path root, original = fs::current_path();
    ~Fixture() {
        std::error_code ec;
        fs::current_path(original, ec);
        fs::remove_all(root, ec);
    }
};

static std::string bytes(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, {}};
}

int main() {
    // Test the DOS stem independently of inbox::component. The first
    // dot terminates the stem and only trailing ASCII spaces are removed.
    for (auto name : {L"CoN"sv, L"Nul .txt"sv, L"pRn..x"sv, L"Aux  .dir"sv,
                      L"cOnIn$"sv, L"cOnOuT$ .a.b"sv, L"Clock$"sv, L"COM0"sv,
                      L"LPT9"sv, L"cOm¹.ext"sv, L"lPt² .log"sv, L"COM³"sv})
        CHECK(mutations::device(name));
    for (auto name : {L""sv, L"."sv, L"   .txt"sv, L".con"sv, L" NUL"sv, L"NUL\t"sv,
                      L"con\0.x"sv, L"con\u00a0.txt"sv, L"CONIN"sv, L"CONOUT$x"sv,
                      L"clock"sv, L"COM10"sv, L"LPT"sv, L"COM⁴"sv, L"LPT１"sv,
                      L"ＣON"sv, L"cön"sv, L"Info.plist"sv})
        CHECK(!mutations::device(name));
    CHECK(mutations::device(L"nUL" + std::wstring(252, L' ')));
    CHECK(!mutations::device(std::wstring(255, L'a')));

    auto root = fs::temp_directory_path() / (L"iUWP-Mutations-" + std::to_wstring(GetCurrentProcessId()) +
                                             L"-" + std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(root));
    Fixture cleanup{root};
    fs::current_path(root);
    auto home = root / L"应用 数据";
    CHECK(fs::create_directory(home));
    CHECK(dataMkdir(home, "目录") == 0);
    CHECK(dataMkdir(home, "目录") == EEXIST_);
    CHECK(dataMkdir(home, "目录/sub") == 0);
    CHECK(dataMkdir(home, "missing/sub") == ENOENT_);
    {
        mutations::MountRoots roots;
        int visits = 0;
        auto check = [&](HANDLE, const BY_HANDLE_FILE_INFORMATION&, bool parent) {
            ++visits;
            return parent ? EACCES_ : 0;
        };
        CHECK(dataRename(home, "目录/sub", "denied", false, false, true, check, {}, {}, &roots) == EACCES_);
        CHECK(mutations::remove(home, "目录/sub", true, true, check, &roots) == EACCES_);
        CHECK(visits == 2);
        mutations::RenameTiming timing{};
        CHECK(dataRename(home, "目录", "moved", false, false, true, {}, {}, {}, &roots, &timing) == 0);
        CHECK(timing.last != mutations::RenameTiming::Clock::time_point{});
        CHECK(mutations::remove(home, "目录/sub", true, true, {}, &roots) == ENOENT_);
        CHECK(dataRename(home, "moved", "目录", false, false, true, {}, {}, {}, &roots) == 0);
    }
    CHECK(dataMkdir(home, "other") == 0);
    CHECK(dataRename(home, "other", "目录") == ENOTEMPTY_);
    CHECK(dataRename(home, "目录", "other") == 0);
    CHECK(dataRename(home, "other", "目录") == 0);
    CHECK(fs::is_directory(home / L"目录" / "sub"));
    CHECK(dataUnlink(home, "目录") == EISDIR_);
    CHECK(dataRmdir(home, "目录") == ENOTEMPTY_);
    CHECK(dataRmdir(home, "目录/sub") == 0);
    CHECK(dataRmdir(home, "目录/sub") == ENOENT_);
    CHECK(dataRename(home, "目录", "目录/sub") == EINVAL_);
    CHECK(dataRename(home, "目录", "folder") == 0);
    CHECK(fs::is_directory(home / "folder"));
    {
        // The pinned parent cannot be moved outside home between
        // resolving it and creating or replacing a child.
        mutations::Path pinned;
        CHECK(pinned.resolve(home, "folder/child") == 0);
        CHECK(pinned.leaf == L"child");
        for (auto invalid : {"NUL.dat/missing", "clock$ /missing", "LPT².log/missing",
                             "folder/../missing", "folder/COM0/sub", "folder/name /sub"}) {
            mutations::Path bad;
            CHECK(bad.resolve(home, invalid) == EACCES_);
        }
        mutations::Path unicode;
        CHECK(unicode.resolve(home, "folder/长文件名称-文档.txt") == 0);
        CHECK(unicode.leaf == L"长文件名称-文档.txt");
        CHECK(!MoveFileW((home / "folder").c_str(), (root / "away").c_str()));
        CHECK(!fs::exists(root / "away"));
    }
    CHECK(dataRename(home, "folder", "moved") == 0);
    CHECK(dataRename(home, "moved", "folder") == 0);
    {
        mutations::Path path;
        CHECK(path.resolve(home, "folder") == 0);
        mutations::Item handle;
        CHECK(mutations::open(path.parent, path.leaf, GENERIC_WRITE, FILE_OPEN, FILE_NON_DIRECTORY_FILE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, handle.handle, handle.info) == EISDIR_);
        CHECK(!handle.handle);
    }

    auto file = home / "file", dest = home / "folder" / L"文档.txt";
    CHECK(std::ofstream(file) << "new");
    CHECK(std::ofstream(dest) << "old");
    CHECK(dataRmdir(home, "file") == ENOTDIR_);
    CHECK(dataMkdir(home, "file/sub") == ENOTDIR_);
    CHECK(dataRename(home, "file", "file") == 0);
    CHECK(dataRename(home, "file", "folder") == EISDIR_);
    CHECK(dataRename(home, "folder", "file") == ENOTDIR_);
    CHECK(dataRename(home, "file", "folder/文档.txt", true) == EEXIST_);
    CHECK(bytes(file) == "new" && bytes(dest) == "old");
    {
        inbox::Entry reader;
        reader.handle = CreateFileW(dest.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE |
                                    FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(reader.handle != INVALID_HANDLE_VALUE);
        CHECK(dataRename(home, "file", "folder/文档.txt") == 0);
        CHECK(!fs::exists(file) && bytes(dest) == "new");
        char previous[4]{};
        DWORD n = 0;
        CHECK(ReadFile(reader.handle, previous, 3, &n, nullptr) && n == 3 && previous == "old"sv);
    }
    CHECK(dataRename(home, "folder/文档.txt", "Case", true) == 0);
    CHECK(dataRename(home, "Case", "case", true) == 0);
    CHECK(dataUnlink(home, "case") == 0);
    CHECK(dataUnlink(home, "case") == ENOENT_);
    CHECK(dataRmdir(home, "folder") == 0);

    for (auto path : {""sv, "."sv, ".."sv, "//a"sv, "/a"sv, "a/"sv, "a//b"sv, "../x"sv, "a\\b"sv,
                      "C:x"sv, "x:$DATA"sv, "a."sv, "name "sv, "com¹.log"sv, "lPt3"sv, "NUL.dat"sv,
                      "Con .txt"sv, "CONOUT$"sv, "a\0b"sv, "\xf0\x80\x80\x80"sv}) {
        CHECK(dataMkdir(home, path) != 0);
    }
    CHECK(dataMkdir(home, std::string(256, 'a')) == ENAMETOOLONG_);
    constexpr auto scene = "sceneID:com.apple.Preferences-default"sv;
    CHECK(dataMkdir(home, scene) == EACCES_);
    for (auto path : {"x:$DATA"sv, "C:x"sv, "sceneID:com.apple.Preferences-default:$DATA"sv,
                      "sceneID:com.apple.Preferences-default."sv, "sceneID:a..b-default"sv,
                      "sceneID:com.apple.App\\file-default"sv}) {
        CHECK(dataMkdir(home, path, true) == EACCES_);
    }
    CHECK(!dataMkdir(home, scene, true));
    CHECK(dataMkdir(home, "sceneID:com.apple.Preferences-default/child", true) == 0);
    CHECK(dataRmdir(home, "sceneID:com.apple.Preferences-default/child", true) == 0);
    CHECK(dataMkdir(home, "sceneID:com.apple.Preferences-default/child:stream", true) == EACCES_);
    CHECK(!dataRmdir(home, scene, true));
    CHECK(fs::is_empty(home));

    auto outside = root / "outside";
    CHECK(fs::create_directory(outside));
    CHECK(std::ofstream(outside / "original") << "untouched");
    CHECK(std::ofstream(file) << "kept");
    fs::create_hard_link(outside / "original", home / "alias");
    CHECK(dataUnlink(home, "alias") == EACCES_);
    CHECK(dataRename(home, "alias", "moved") == EACCES_);
    CHECK(dataRename(home, "file", "alias") == EACCES_);
    CHECK(fs::equivalent(home / "alias", outside / "original"));
    {
        mutations::Path path;
        CHECK(path.resolve(home, "alias") == 0);
        mutations::Item handle;
        CHECK(mutations::open(path.parent, path.leaf, GENERIC_WRITE, FILE_OPEN_IF, FILE_NON_DIRECTORY_FILE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, handle.handle, handle.info) == EACCES_);
        CHECK(!handle.handle);
        CHECK(mutations::open(path.parent, path.leaf, GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, handle.handle, handle.info) == EINVAL_);
        CHECK(!handle.handle);
    }
    CHECK(dataRename(home, "../outside/original", "stolen") == EACCES_);
    CHECK(dataRename(home, "file", "../outside/original") == EACCES_);
    CHECK(dataUnlink(home, "../outside/original") == EACCES_);

    std::error_code ec;
    fs::create_directory_symlink(outside, home / "jump", ec);
    if (!ec) {
        fs::create_symlink(outside / "original", home / "link");
        CHECK(dataMkdir(home, "jump/sub") == ELOOP_);
        CHECK(dataUnlink(home, "jump/original") == ELOOP_);
        CHECK(dataRename(home, "jump/original", "stolen") == ELOOP_);
        CHECK(dataRename(home, "file", "jump/original") == ELOOP_);
        CHECK(dataRename(home, "file", "link") == ELOOP_);
        CHECK(dataUnlink(home, "link") == ELOOP_ && dataRmdir(home, "jump") == ELOOP_);
        CHECK(dataMkdir(home / "jump", "sub") != 0);
        CHECK(fs::is_symlink(home / "jump") && fs::is_symlink(home / "link"));
        CHECK(fs::remove(home / "link") && fs::remove(home / "jump"));
    } else {
        std::puts("SKIP symlink creation unavailable");
    }
    CHECK(bytes(file) == "kept" && bytes(outside / "original") == "untouched");
    CHECK(!fs::exists(outside / "sub"));
    std::puts("Directory mutations passed");
    return 0;
}

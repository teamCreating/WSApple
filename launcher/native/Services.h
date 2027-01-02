#pragma once
#include <windows.h>
#include <nlohmann.hpp>
#include <filesystem>
#include <functional>
#include <atomic>
#include <set>
#include <map>
#include <vector>
#include <string>
namespace svc {
using J = nlohmann::json;
using S = std::string;
using W = std::wstring;
using Path = std::filesystem::path;
using Args = std::vector<W>;
using Report = std::function<void(S, uint64_t, uint64_t)>;
namespace fs = std::filesystem;
S utf(W const &);
W wide(S const &);
W env(W const &);
W guid();
W stamp();
W error();
S read(Path const &);
void save(Path const &, S const &);
S hash(Path const &);
W version(Path const &);
struct Paths {
    Path bin, root, state, profile, python, host, library, storage, system;
    bool packaged{};
    Paths();
    void load();
    Path shell() const;
    Path destination() const { return storage / L"24C69"; }
};
struct Plan {
    Args args;
    std::map<W, W> vars;
    W log, capture;
};
J defaults();
J loadSettings(J const &);
void validate(J const &);
Plan systemPlan(J const &, Path, Path, bool);
Plan appPlan(J const &, Path, W);
struct Choice {
    S control, key, prefix;
    std::vector<S> values;
};
extern std::vector<Choice> const choices;
S run(Paths const &, Path, Args, Plan = {}, Report = {}, bool = false, unsigned = 0,
      std::atomic_bool * = nullptr);
struct File {
    Path path;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    uint64_t bytes() const { return (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow; }
};
struct Area {
    W key;
    Path path;
    uint64_t size{};
    std::vector<File> files;
    std::vector<std::pair<uint64_t, Path>> details;
};
struct Inventory {
    std::vector<Area> areas;
    std::map<Path, std::pair<uint64_t, uint64_t>> disks;
    int skipped{};
};
Inventory scan(Paths const &, std::atomic_bool &);
bool plain(Path);
bool erase(File const &);
Path firmware(Path, Report, std::atomic_bool &);
struct Release {
    W tag, url;
    S digest;
    uint64_t size{};
    bool launcher{}, newer{};
};
Release parseRelease(J const &, W const &);
Release latest(W const &);
void exportLogs(Path, Path, S);
void stage(Path const &, Release const &, Report, std::atomic_bool &);
void update(Paths const &, Release const &, bool, Report, std::atomic_bool &);
inline constexpr wchar_t site[] = L"https://github.com/teamCreating/WSUAP";
inline constexpr wchar_t ipsw[] = L"iPhone14,7_27.3_24C69_Restore.ipsw";
} // namespace svc

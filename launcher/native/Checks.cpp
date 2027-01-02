#include "Services.h"
#include <iostream>
#include <algorithm>
using namespace svc;
static void check(bool ok, S message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class F> void reject(F f) {
    try {
        f();
    } catch (...) {
        return;
    }
    throw std::runtime_error("invalid input accepted");
}
static bool has(Plan const &plan, W arg) {
    return std::find(plan.args.begin(), plan.args.end(), arg) != plan.args.end();
}
static void developer(Path root) {
    auto j = defaults();
    auto plan = systemPlan(j, root, root / L"data", false);
    check(has(plan, L"idroid") && has(plan, L"--idle-exit") && !has(plan, L"full") && has(plan, L"3"),
          "Lite defaults");
    check(has(systemPlan(j, root, root, true), L"6"), "compatibility");
    auto old = loadSettings(
        {{"FullServices", true}, {"Notifications", false}, {"Pasteboard", false}, {"GuestEnv", "SECRET=1"}});
    check(old["ServiceProfile"] == "full" && old["PasteboardMode"] == "off" &&
              old["NotificationMode"] == "off" && old["GuestEnv"] == "",
          "migration");
    check(has(systemPlan(old, root, root, false), L"idroid"), "disabled profile");
    j.update({{"Enabled", true},
              {"SystemNetwork", "client"},
              {"IpcTrace", true},
              {"IpcReserve", false},
              {"GuestEnv", "K=中文\nB=X"},
              {"SystemNpu", false},
              {"AppNpu", false},
              {"AppNetwork", "loopback"},
              {"PasteboardMode", "isolated"},
              {"Metal", false},
              {"NativeBodies", false},
              {"NativeProducers", true}});
    plan = systemPlan(j, root, root, false);
    check(has(plan, L"1") && has(plan, L"--trace-boot-ipc") && has(plan, L"K=中文") &&
              plan.vars.at(L"IUWP_COREML_NPU") == L"0" &&
              !plan.vars.contains(L"IUWP_BOOT_NATIVE_PRODUCERS") &&
              plan.vars.at(L"IUWP_BOOT_IPC_RESERVE") == L"0",
          "developer overrides");
    auto app = appPlan(j, root, L"test");
    check(has(app, L"--isolated-pasteboard") && has(app, L"--uikit") && has(app, L"loopback") &&
              app.vars.contains(L"IUWP_METAL"),
          "app settings");
    j["ServiceProfile"] = "custom";
    j["PolicyFile"] = utf(root / L"custom.txt");
    check(has(systemPlan(j, root, root, false), L"--service-policy"), "policy");
    for (auto bad : {J{{"ProcessLimit", 225}}, J{{"ClockDivisor", 0}}, J{{"Output", "headless"}},
                     J{{"SystemDisplay", "0x3"}}, J{{"GuestEnv", "HOME=x"}}, J{{"SystemEnv", "LD_LIB=x"}},
                     J{{"GuestEnv", "a=x\na=y"}}, J{{"GpuMode", "other"}}}) {
        auto invalid = j;
        invalid.update(bad);
        reject([&] { validate(invalid); });
    }
    std::cout << "Developer defaults, launch plans, legacy migration and validation OK\n";
}
static void storage(Paths &paths) {
    std::atomic_bool cancel{};
    auto log = paths.state / L"app-20260101-120000000Z.log", other = paths.state / L"other.log";
    auto file = paths.state / ipsw;
    auto data = paths.state / L"SystemData" / L"protected";
    save(data, "DATA");
    save(log, "LOG");
    save(other, "KEEP");
    save(file, "IPSW");
    auto inv = scan(paths, cancel);
    check(inv.skipped > 0, "link skipped");
    size_t files = 0;
    bool foundData = false;
    for (auto &area : inv.areas) {
        if (area.key == L"SpaceData")
            foundData = area.size == 4;
        for (auto &f : area.files) {
            ++files;
            if (f.path == log) {
                save(log, "changed");
                check(!erase(f), "stale preview");
            } else if (f.path == file) {
                HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                check(!erase(f), "locked file");
                CloseHandle(h);
                check(erase(f), "IPSW cleanup");
            } else
                check(false, "unexpected cleanup candidate");
        }
    }
    check(files == 2 && foundData && fs::exists(other) && fs::exists(data) && fs::exists(log), "inventory");
    cancel = true;
    reject([&] { scan(paths, cancel); });
    exportLogs(paths.profile / L"logs.zip", paths.state, "launcher events");
    std::cout << "Storage sizes, link, locked file, stale preview, cleanup and ZIP export OK\n";
}
static void support() {
    auto asset =
        J{{"name", "WSUAP-Launcher-windows-x64.zip"}, {"size", 100}, {"digest", "sha256:" + S(64, 'a')}};
    J release = {{"tag_name", "snapshot-1.2.3.4"}, {"assets", J::array({asset})}};
    auto r = parseRelease(release, L"1.2.3");
    check(r.newer && r.launcher && r.size == 100, "snapshot");
    asset["name"] = "WSUAP-windows-x64.zip";
    release["assets"].push_back(asset);
    check(!parseRelease(release, L"1.2.3").launcher, "full archive priority");
    release["tag_name"] = "v1.2.3";
    check(!parseRelease(release, L"1.2.3.1").newer, "stable comparison");
    for (auto value : {"snapshot-1.2.3.0", "v1.2.3-preview", "1.2", "v1.2.3/extra"}) {
        release["tag_name"] = value;
        reject([&] { parseRelease(release, L"1.2.3"); });
    }
    std::cout << "Release tags, package priority and version comparison OK\n";
}
int wmain(int argc, wchar_t **argv) {
    try {
        if (argc == 4 && W(argv[1]) == L"stage") {
            auto release = parseRelease(J::parse(read(argv[2])), L"0.0.0");
            check(release.size > 0, "Missing release");
            std::atomic_bool cancel{};
            stage(argv[3], release, [](auto, auto, auto) {}, cancel);
            return 0;
        }
        Paths paths;
        paths.load();
        if (!argc || argc != 2 || paths.profile != Path(argv[1]) ||
            !paths.profile.filename().wstring().starts_with(L"wsuap-check-"))
            return 2;
        developer(paths.profile);
        support();
        storage(paths);
        return 0;
    } catch (...) {
        std::wcerr << svc::error() << L"\n";
        return 1;
    }
}

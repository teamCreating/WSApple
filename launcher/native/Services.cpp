#include "Services.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <appmodel.h>
#include <miniz.h>
#include <io.h>
#include <fstream>
#include <thread>
#include <format>
#include <regex>
#include <algorithm>
#include <sstream>

namespace svc {
using namespace std::string_literals;
void require(bool ok, S const &message) {
    if (!ok)
        throw std::runtime_error(message);
}
S utf(W const &w) {
    S s(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}
W wide(S const &s) {
    W w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
W env(W const &key) {
    W value(GetEnvironmentVariableW(key.c_str(), nullptr, 0), 0);
    value.resize(GetEnvironmentVariableW(key.c_str(), value.data(), DWORD(value.size())));
    return value;
}
W guid() {
    GUID id{};
    require(SUCCEEDED(CoCreateGuid(&id)), "GUID");
    wchar_t buf[40];
    StringFromGUID2(id, buf, 40);
    W s(buf + 1, 36);
    std::erase(s, L'-');
    std::transform(s.begin(), s.end(), s.begin(), towlower);
    return s;
}
W stamp() {
    SYSTEMTIME t;
    GetSystemTime(&t);
    return std::format(L"{:04}{:02}{:02}-{:02}{:02}{:02}{:03}Z", t.wYear, t.wMonth, t.wDay, t.wHour,
                       t.wMinute, t.wSecond, t.wMilliseconds);
}
W error() {
    try {
        throw;
    } catch (std::exception const &e) {
        return wide(e.what());
    } catch (...) {
        return L"Operation failed";
    }
}
S read(Path const &p) {
    std::ifstream in(p, std::ios::binary);
    require(bool(in), utf(p));
    S data((std::istreambuf_iterator<char>(in)), {});
    if (data.starts_with("\xef\xbb\xbf"))
        data.erase(0, 3);
    return data;
}
void save(Path const &p, S const &data) {
    fs::create_directories(p.parent_path());
    auto tmp = p.parent_path() / guid();
    try {
        std::ofstream out(tmp, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << data;
        out.close();
        require(MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH),
                utf(p));
    } catch (...) {
        DeleteFileW(tmp.c_str());
        throw;
    }
}
Paths::Paths() {
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    bin = Path(exe).parent_path();
    root = bin;
    while (root != root.root_path() && !fs::exists(root / L"wsapple.ps1"))
        root = root.parent_path();
    require(fs::exists(root / L"wsapple.ps1"), "Missing wsapple.ps1");
    UINT32 length{};
    packaged = GetCurrentPackageFullName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
    profile = env(L"INT_MANAGER_PROFILE");
    if (profile.empty()) {
        PWSTR value{};
        require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &value)), "LocalAppData");
        profile = Path(value) / L"iUWP";
        CoTaskMemFree(value);
    }
    require(profile.is_absolute(), "INT_MANAGER_PROFILE");
    state = profile / L"Launcher";
    python = root / L"iNT/.venv/Scripts/python.exe";
    host = root / L"iNT/build/iuwp.exe";
    library = profile / L"Apps";
    storage = state;
}
Path Paths::shell() const {
    return packaged ? root / L"PowerShell/pwsh.exe" : Path(L"pwsh.exe");
}
void Paths::load() {
    fs::create_directories(state);
    if (fs::exists(profile / L"library.json")) {
        auto config = J::parse(read(profile / L"library.json"));
        library = wide(config.at("Library"));
        system = wide(config.value("Sysroot", ""));
    }
    if (fs::exists(state / L"storage.txt"))
        storage = wide(read(state / L"storage.txt"));
    require(storage.is_absolute() && library.is_absolute(), "Invalid storage or library path");
    if (fs::exists(state / L"system.txt"))
        system = wide(read(state / L"system.txt"));
    else if (fs::is_directory(destination()))
        system = destination();
}
struct Handle {
    HANDLE h{};
    ~Handle() {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    void close() {
        if (h)
            CloseHandle(h);
        h = nullptr;
    }
};
struct Pipe {
    Handle input, output;
    Pipe() {
        SECURITY_ATTRIBUTES attr{sizeof(attr), nullptr, TRUE};
        require(CreatePipe(&input.h, &output.h, &attr, 0) &&
                    SetHandleInformation(input.h, HANDLE_FLAG_INHERIT, 0),
                "CreatePipe");
    }
};
W quote(W const &arg) {
    W s = L"\"";
    size_t slashes = 0;
    for (auto c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        s.append(c == '"' ? 2 * slashes + 1 : slashes, L'\\');
        s += c;
        slashes = 0;
    }
    return s.append(2 * slashes, L'\\') + L"\"";
}
struct Less {
    bool operator()(W const &a, W const &b) const { return _wcsicmp(a.c_str(), b.c_str()) < 0; }
};
W environment(Plan const &plan, bool progress) {
    std::map<W, W, Less> vars;
    auto block = GetEnvironmentStringsW();
    for (auto p = block; *p; p += wcslen(p) + 1) {
        W s = p;
        auto i = s.find(L'=', 1);
        if (i != W::npos)
            vars[s.substr(0, i)] = s.substr(i + 1);
    }
    FreeEnvironmentStringsW(block);
    for (auto &[k, v] : plan.vars)
        vars[k] = v;
    if (progress)
        vars[L"WSUAP_INSTALL_PROGRESS"] = L"1";
    W result;
    for (auto &[k, v] : vars) {
        result += k + L"=" + v;
        result += wchar_t{};
    }
    return result;
}
S run(Paths const &paths, Path file, Args args, Plan plan, Report report, bool duplicate, unsigned timeout,
      std::atomic_bool *cancel) {
    W cmd = quote(file);
    for (auto &a : args)
        cmd += L" " + quote(a);
    for (auto &a : plan.args)
        cmd += L" " + quote(a);
    auto vars = environment(plan, bool(report));
    Pipe out, err;
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = out.output.h;
    si.hStdError = err.output.h;
    PROCESS_INFORMATION pi{};
    // Restrict inheritance so parallel GPU, NPU and app processes cannot keep one another's pipes open.
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<char> buf(bytes);
    STARTUPINFOEXW sx{};
    sx.StartupInfo = si;
    sx.StartupInfo.cb = sizeof(sx);
    sx.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buf.data());
    require(InitializeProcThreadAttributeList(sx.lpAttributeList, 1, 0, &bytes), "Process attributes");
    HANDLE handles[]{si.hStdOutput, si.hStdError};
    bool ok = UpdateProcThreadAttribute(sx.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                        sizeof(handles), nullptr, nullptr) &&
              CreateProcessW(file.is_absolute() ? file.c_str() : nullptr, cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                             vars.data(), paths.root.c_str(), &sx.StartupInfo, &pi);
    DeleteProcThreadAttributeList(sx.lpAttributeList);
    require(ok, "Cannot start " + utf(file));
    Handle process{pi.hProcess};
    CloseHandle(pi.hThread);
    out.output.close();
    err.output.close();
    // Keep complete JSON for catalog queries, but bound long-running guest output.
    const bool capture = std::find(args.begin(), args.end(), L"list") != args.end();
    S result, errors;
    auto pump = [&](HANDLE stream, S &dest, bool log) {
        std::ofstream writer;
        if (log && !plan.log.empty())
            writer.open(paths.state / (plan.log + L"-" + stamp() + L".log"), std::ios::binary);
        char block[16384];
        DWORD n{};
        S pending;
        size_t written = 0;
        while (ReadFile(stream, block, sizeof(block), &n, nullptr) && n) {
            if (writer.is_open() && (written += n) <= 256ull * 1024 * 1024)
                writer.write(block, n);
            dest.append(block, n);
            if ((log || !capture) && dest.size() > 4096)
                dest.erase(0, dest.size() - 4096);
            if (report) {
                pending.append(block, n);
                for (auto end = pending.find('\n'); end != S::npos; end = pending.find('\n')) {
                    std::istringstream line(pending.substr(0, end));
                    pending.erase(0, end + 1);
                    S marker, stage;
                    uint64_t a, b;
                    if (line >> marker >> stage >> a >> b && marker == "WSUAP_PROGRESS")
                        report(stage, a, b);
                }
                if (pending.size() > 65536)
                    pending.clear();
            }
        }
    };
    std::jthread a(pump, out.input.h, std::ref(result), false), b(pump, err.input.h, std::ref(errors), true);
    auto start = GetTickCount64();
    while (WaitForSingleObject(process.h, 100) == WAIT_TIMEOUT) {
        if ((cancel && *cancel) || (timeout && GetTickCount64() - start > timeout)) {
            TerminateProcess(process.h, 1);
            break;
        }
    }
    a.join();
    b.join();
    DWORD code{};
    GetExitCodeProcess(process.h, &code);
    while (!result.empty() && isspace((unsigned char)result.back()))
        result.pop_back();
    if (duplicate && code == 80)
        return result;
    require(code == 0, errors.empty() ? "Exit " + std::to_string(code) + " " + result : errors);
    return duplicate ? "" : result;
}
#include "Plans.inl"
#include "Storage.inl"
#include "Downloads.inl"
} // namespace svc

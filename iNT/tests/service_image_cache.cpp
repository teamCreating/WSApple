// Optionally pass a prepared firmware root and a signed service path to
// compare repeated opens with and without a pinned mount.
#include "darwin/system_process.hpp"
#include <fstream>
#include <iostream>

using namespace iuwp;

static int checkOpens() {
    namespace fs = std::filesystem;
    const auto base = fs::temp_directory_path() /
        ("iuwp-service-" + std::to_string(system_process::makeProcessUniqueId()));
    if (!fs::create_directory(base)) return 10;
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{base};
    system_process::ServiceImageCache cache;
    auto open = [&](const fs::path& root, std::string_view guest, char expected) {
        inbox::Entry file;
        auto result = cache.openSystem(root, {}, guest, false, true, file);
        if (result.error) return !expected && !file.handle;
        char value = 0;
        DWORD n = 0;
        return expected && ReadFile(file.handle, &value, 1, &n, nullptr) && n == 1 && value == expected;
    };
    auto root = base / "root", other = base / "other";
    if (!open(root, "/bin/service", 0)) return 11;
    fs::create_directories(root / "bin");
    fs::create_directories(other / "bin");
    std::ofstream(root / "bin/service") << 'a';
    std::ofstream(other / "bin/service") << 'b';
    if (!open(root, "/bin/service", 'a') || !open(other, "/bin/service", 'b')) return 12;
    // A cached mount must not pin a guest directory or a stale leaf.
    fs::rename(root / "bin", root / "old");
    fs::create_directory(root / "bin");
    if (!open(root, "/bin/service", 0)) return 13;
    std::ofstream(root / "bin/service") << 'c';
    if (!open(root, "/bin/service", 'c') || !open(root, "/../other/bin/service", 0) ||
        !open(root, "/bin//service", 0) || !open(root, "/bin/service:stream", 0)) return 14;
    fs::create_hard_link(root / "bin/service", root / "bin/alias");
    if (!open(root, "/bin/service", 0) || !open(root, "/bin/alias", 0)) return 15;
    fs::remove(root / "bin/alias");
    if (!open(root, "/bin/service", 'c')) return 16;
    return 0;
}

int main(int argc, char** argv) {
    if (int error = checkOpens()) return error;
    if (argc == 1) return 0;
    if (argc != 3) return 2;
    auto root = std::filesystem::absolute(argv[1]);
    const std::string guest = argv[2];
    std::filesystem::path path;
    if (system_process::systemExecutable(root, {}, guest, false, path).error) return 2;
    auto trust = codesign::BootTrust::open(root);
    if (!trust) return 3;
    auto original = readMountedImage(path);
    auto expected = codesign::bootSigning(parse(original, LoadMode::dynamic), original, trust.get(), guest, root);
    if (!expected.allowsSystemService(1)) return 4;

    system_process::ServiceImageCache cache;
    auto inspect = [&](const auto& file, auto owner) {
        return cache.inspect(file, LoadMode::dynamic, owner, guest, root, true).signing;
    };
    if (inspect(original, trust).identity.cdHash != expected.identity.cdHash ||
        inspect(original, nullptr).allowsSystemService(1)) return 5;
    // Same path, size and code directory with a changed signed page.
    auto changed = original;
    if (changed.size() < 4096) return 6;
    changed[4095] ^= 1;
    if (inspect(changed, trust).allowsSystemService(1)) return 7;

    // Both arms reuse the same verified inspection. A uses the previous
    // resolve + openMountedImage path, B the root-relative service path.
    for (int round = 0; round < 12; ++round) {
        const bool pinned = (round ^ (round >> 1)) & 1;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 128; ++i) {
            inbox::Entry program;
            if (cache.openSystem(root, {}, guest, false, pinned, program).error) return 9;
            auto result = inspect(readMountedImage(program), trust);
            if (!result.allowsSystemService(1) || result.identity.cdHash != expected.identity.cdHash ||
                result.identity.identifier != expected.identity.identifier) return 8;
        }
        auto duration = std::chrono::steady_clock::now() - start;
        std::cout << (pinned ? "B " : "A ") << std::chrono::duration<double, std::milli>(duration).count() << '\n';
    }
}

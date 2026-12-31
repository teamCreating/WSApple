// Pass a prepared firmware root and the guest path of a signed service.
// The reference loop repeats the original parse and verification on every open.
#include "darwin/system_process.hpp"
#include <iostream>

using namespace iuwp;

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    auto root = std::filesystem::absolute(argv[1]);
    const std::string guest = argv[2];
    auto path = root / std::filesystem::path(guest).relative_path();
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

    for (int round = 0; round < 10; ++round) {
        const bool reuse = (round ^ (round >> 1)) & 1;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 128; ++i) {
            auto file = readMountedImage(path);
            auto result = reuse ? inspect(file, trust) :
                codesign::bootSigning(parse(file, LoadMode::dynamic), file, trust.get(), guest, root);
            if (!result.allowsSystemService(1) || result.identity.cdHash != expected.identity.cdHash ||
                result.identity.identifier != expected.identity.identifier) return 8;
        }
        auto duration = std::chrono::steady_clock::now() - start;
        std::cout << (reuse ? "B " : "A ") << std::chrono::duration<double, std::milli>(duration).count() << '\n';
    }
}

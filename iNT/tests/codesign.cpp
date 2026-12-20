#include "../src/boot_signing.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>

static bool checkPlaintextLibrary() {
    // Three pages, one special slot and a partial last page. The signed
    // plaintext table precedes the special and ordinary code hashes.
    constexpr uint32_t page = 4096, limit = page * 2 + 17, slots = 3, digest = 32;
    constexpr uint32_t pre = 100, hashes = pre + (slots + 1) * digest;
    constexpr uint32_t cdSize = hashes + slots * digest, blobSize = 20 + cdSize;
    std::vector<uint8_t> image(limit + blobSize);
    uint32_t commands[] = {
        idroid::macho::kMagic64, idroid::macho::kCpuTypeArm64, 0, a64::MH_DYLIB, 2, 40, 0, 0,
        0x2c, 24, page, page, 0, 0, // LC_ENCRYPTION_INFO_64, cryptid == 0
        0x1d, 16, limit, blobSize
    };
    auto put = [](uint8_t* p, uint32_t n) {
        for (unsigned i = 0; i < 4; ++i) p[i] = uint8_t(n >> (24 - 8 * i));
    };
    auto blob = image.data() + limit;
    put(blob, 0xfade0cc0);
    put(blob + 4, blobSize);
    put(blob + 8, 1);
    put(blob + 16, 20);
    auto cd = blob + 20;
    put(cd, 0xfade0c02);
    put(cd + 4, cdSize);
    put(cd + 8, 0x20500);
    put(cd + 16, hashes);
    put(cd + 20, 96);
    put(cd + 24, 1);
    put(cd + 28, slots);
    put(cd + 32, limit);
    cd[36] = digest;
    cd[37] = 2;
    cd[39] = 12;
    put(cd + 48, 98);
    put(cd + 92, pre);
    cd[96] = 'i';
    cd[98] = 't';
    auto seal = [&] {
        std::memcpy(image.data(), commands, sizeof commands);
        for (uint32_t i = 0; i < slots; ++i)
            if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, image.data() + i * page,
                           std::min(page, limit - i * page), cd + pre + i * digest, digest) < 0) return false;
        std::memcpy(cd + hashes, cd + pre, slots * digest);
        cd[hashes + digest] ^= 1; // The ordinary table differs on the middle page.
        return true;
    };
    auto valid = [&] { return iuwp::signedRange(image, limit, blobSize, true) == limit; };
    if (!seal() || !valid() || iuwp::signedRange(image, limit, blobSize) ||
        iuwp::codesign::verifiedCodeDirectory(image)) return false;
    for (auto index : {0u, 1u, 2u}) {
        auto& byte = image[std::min(limit, (index + 1) * page) - 1];
        byte ^= 1;
        if (valid()) return false;
        byte ^= 1;
        // Even where the ordinary digest still matches, mixing is invalid.
        cd[pre + index * digest] ^= 1;
        if (valid()) return false;
        cd[pre + index * digest] ^= 1;
    }
    for (auto offset : {0u, 95u, pre + 1, hashes, UINT32_MAX}) {
        put(cd + 92, offset);
        if (valid()) return false;
    }
    put(cd + 92, pre);
    cd[99] = 'x'; // No team string terminator before the page hashes.
    if (valid()) return false;
    cd[99] = 0;
    // Recompute the digests so a malformed or encrypted command cannot
    // pass this test merely because its bytes have changed.
    for (auto [index, value] : {std::pair{3u, a64::MH_EXECUTE}, {10u, 1u}, {11u, 0u},
                               {11u, UINT32_MAX}, {12u, 1u}}) {
        auto saved = commands[index];
        commands[index] = value;
        if (!seal() || valid()) return false;
        commands[index] = saved;
    }
    return seal() && valid();
}

static bool checkSelfConstraint() {
    using namespace iuwp::codesign;
    // LWCR v1, category 1, with no additional requirements.
    std::array<uint8_t, 40> der{
        0x70, 38, 2, 1, 1, 0xb0, 33,
        0x30, 9, 12, 4, 'c','c','a','t', 2, 1, 1,
        0x30, 9, 12, 4, 'c','o','m','p', 2, 1, 1,
        0x30, 9, 12, 4, 'v','e','r','s', 2, 1, 1
    };
    if (!requiresSystemServiceFromInit(der) || requiresKernelParent(der)) return false;
    for (auto& byte : der) {
        byte ^= 1;
        if (requiresSystemServiceFromInit(der)) return false;
        byte ^= 1;
    }
    BootSigning signedService{};
    signedService.identity.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
    signedService.embedded = EmbeddedLaunchPolicy::systemServiceFromInit;
    signedService.member = StaticTrustEntry{2, 0, 3};
    if (!signedService.allowsSystemService(1) || signedService.allowsSystemService(2)) return false;
    signedService.member->flags = 1;
    if (signedService.allowsSystemService(1)) return false;
    signedService.member->flags = 0;
    signedService.member->constraintCategory = 2;
    if (signedService.allowsSystemService(1)) return false;
    signedService.member->constraintCategory = 3;
    signedService.identity.flags &= ~bootStatusPlatform;
    return !signedService.allowsSystemService(1);
}

static int verifyTrustCache(const std::filesystem::path& cachePath, const std::filesystem::path& imagePath) {
    constexpr auto maxCacheBytes = 16 << 20;
    std::ifstream input(cachePath, std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (size <= 0 || size > maxCacheBytes) {
        std::cerr << "Cannot read StaticTrustCache IM4P or it exceeds the size limit\n";
        return 2;
    }
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if (!input.seekg(0).read(reinterpret_cast<char*>(data.data()), size)) return 2;
    auto cache = iuwp::codesign::StaticTrustIndex::parse(data);
    if (!cache) {
        std::cerr << "Invalid or unsupported StaticTrustCache IM4P\n";
        return 3;
    }
    auto bytes = iuwp::readImage(imagePath);
    auto code = iuwp::codesign::verifiedCodeDirectory(bytes);
    if (!code) {
        std::cerr << "Mach-O SHA-256 CodeDirectory or signed pages failed verification\n";
        return 4;
    }
    auto entry = cache->find(code->hash);
    if (!entry || entry->hashType != 2) {
        std::cerr << "Verified CodeDirectory is absent from the supplied SHA-256 trust cache entries\n";
        return 5;
    }
    for (auto slot : {iuwp::codesign::SpecialSlot::derEntitlements, iuwp::codesign::SpecialSlot::launchSelf,
                      iuwp::codesign::SpecialSlot::launchParent, iuwp::codesign::SpecialSlot::launchResponsible,
                      iuwp::codesign::SpecialSlot::libraryConstraint}) {
        auto policy = iuwp::codesign::verifiedSpecialSlot(*code, slot);
        if (!policy) {
            std::cerr << "Missing or invalid signature special slot " << uint32_t(slot) << '\n';
            return 6;
        }
        if (!policy->empty()) std::cout << "Verified signature special slot " << uint32_t(slot) << '\n';
        if (slot == iuwp::codesign::SpecialSlot::launchParent && iuwp::codesign::requiresKernelParent(*policy))
            std::cout << "Verified signed kernel-parent requirement\n";
        if (slot == iuwp::codesign::SpecialSlot::launchSelf && iuwp::codesign::requiresSystemServiceFromInit(*policy))
            std::cout << "Verified signed category-1 self constraint\n";
    }
    if (iuwp::codesign::verifiedBooleanEntitlement(*code, iuwp::codesign::panicCrashEntitlement))
        std::cout << "Verified signed panic-on-crash entitlement\n";
    std::cout << "CDHash ";
    for (auto byte : code->hash) std::cout << std::hex << std::setfill('0') << std::setw(2) << unsigned(byte);
    std::cout << std::dec << " matches the supplied trust cache (" << cache->size()
              << " entries, constraint category " << unsigned(entry->constraintCategory)
              << ", flags " << unsigned(entry->flags) << ")\n"
              << "Verified " << code->bytes << " signed bytes\n";
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (!checkSelfConstraint()) return 11;
    if (!checkPlaintextLibrary()) {
        std::cerr << "Plaintext framework signature checks failed\n";
        return 12;
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--static-trust") {
        try { return verifyTrustCache(argv[2], argv[3]); }
        catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            return 2;
        }
    }
    if (argc != 2) {
        std::cerr << "usage: codesign signed-image | --static-trust StaticTrustCache.im4p Mach-O\n";
        return 1;
    }
    std::ifstream in(std::filesystem::path(argv[1]), std::ios::binary | std::ios::ate);
    auto size = in.tellg();
    if (size <= 0 || size > std::streamoff(iuwp::maxMapped)) return 2;
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (!in.seekg(0).read(reinterpret_cast<char*>(bytes.data()), size)) return 3;
    iuwp::Bytes image(bytes);
    auto sig = iuwp::codesign::signature(image);
    if (!sig) return 4;
    auto start = sig->dataoff, length = sig->datasize;
    auto check = [&] { return iuwp::signedRange(image, start, length); };
    if (check() != start) return 5;
    if (iuwp::signedRange(image, uint64_t(start) + (1ull << 32), length) ||
        iuwp::signedRange(image, start, length - 1) ||
        iuwp::signedRange(image.first(start + length - 1), start, length)) return 6;
    auto cd = iuwp::codesign::directory(image.subspan(start, length));
    auto base = static_cast<size_t>(cd.data() - bytes.data());
    auto hashes = base + iuwp::codesign::be32(cd.data() + 16);
    auto flip = [&](size_t pos) {
        bytes.at(pos) ^= 1;
        auto rejected = !check();
        bytes.at(pos) ^= 1;
        if (!rejected) std::cerr << "Accepted change at byte " << pos << '\n';
        return rejected;
    };
    // Data from every page, including the unpadded last one, and each digest.
    auto page = 1u << cd[39];
    for (size_t offset = 0; offset < start; offset += page)
        if (!flip(std::min<size_t>(start, offset + page) - 1) ||
            !flip(hashes + offset / page * 32)) return 7;
    if (!flip(0) || !flip(4) || !flip(16) || !flip(start) || !flip(start + 8) ||
        !flip(start + 16) || !flip(base) || !flip(base + 16) || !flip(base + 24) ||
        !flip(base + 28) || !flip(base + 32) || !flip(base + 36) || !flip(base + 37) ||
        !flip(base + 39)) return 8;
    if (iuwp::codesign::be32(cd.data() + 8) >= 0x20100 && !flip(base + 44)) return 9;
    if (check() != start) return 10;
    std::cout << "Verified " << start << " bytes in " << iuwp::codesign::be32(cd.data() + 28)
              << " SHA-256 slots and rejected corrupt copies\n";
    return 0;
}

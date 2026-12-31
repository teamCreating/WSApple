#include "../src/security/boot_signing.hpp"
#include "../src/security/lwcr.hpp"
#include "../src/darwin/system_process.hpp"
#include "../src/darwin/service_policy.hpp"
#include "../src/darwin/spawn_abi.hpp"
#include "../src/vfs/boot_memory.hpp"
#include "../src/vfs/files.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <thread>

static bool checkApplicationContainer() {
    using iuwp::system_process::matchesApplicationContainer;
    constexpr std::string_view identifier = "org.example.fixture";
    // A synthetic bplist with two-byte offsets, one-byte references, a
    // nested identifier and the same integer used in two top-level fields.
    std::vector<uint8_t> data{'b','p','l','i','s','t','0','0'};
    std::vector<uint8_t> offsets;
    auto object = [&](std::initializer_list<uint8_t> bytes) {
        const auto pos = data.size();
        offsets.push_back(uint8_t(pos >> 8));
        offsets.push_back(uint8_t(pos));
        data.insert(data.end(), bytes);
        return pos;
    };
    auto string = [&](std::string_view value) {
        const auto pos = object({0x5f, 0x10, uint8_t(value.size())});
        data.insert(data.end(), value.begin(), value.end());
        return pos;
    };
    const auto root = object({0xd4, 1, 2, 3, 4, 5, 6, 7, 6});
    const auto key = string("MCMMetadataIdentifier");
    string("MCMMetadataContentClass");
    string("MCMMetadataInfo");
    const auto extra = string("MCMMetadataInfX");
    string(identifier);
    const auto content = object({0x10, 2});
    const auto nested = object({0xd1, 1, 8});
    string("org.example.nested");
    const auto table = data.size();
    data.insert(data.end(), offsets.begin(), offsets.end());
    const auto trailer = data.size();
    data.resize(trailer + 32);
    data[trailer + 6] = 2;
    data[trailer + 7] = 1;
    data[trailer + 15] = 9;
    data[trailer + 31] = uint8_t(table);
    if (!matchesApplicationContainer(data, identifier) ||
        matchesApplicationContainer(data, "org.example.nested") ||
        matchesApplicationContainer(data, "")) return false;
    // Verify a real built-in container-required app identifier (com.apple.mobilephone).
    {
        constexpr std::string_view phoneId = "com.apple.mobilephone";
        std::vector<uint8_t> phone{'b','p','l','i','s','t','0','0'};
        std::vector<uint8_t> phoneOffsets;
        auto pushObj = [&](std::initializer_list<uint8_t> bytes) {
            const auto pos = phone.size();
            phoneOffsets.push_back(uint8_t(pos >> 8));
            phoneOffsets.push_back(uint8_t(pos));
            phone.insert(phone.end(), bytes);
            return pos;
        };
        auto pushStr = [&](std::string_view value) {
            const auto pos = pushObj({0x5f, 0x10, uint8_t(value.size())});
            phone.insert(phone.end(), value.begin(), value.end());
            return pos;
        };
        pushObj({0xd2, 1, 2, 3, 4});
        pushStr("MCMMetadataIdentifier");
        pushStr("MCMMetadataContentClass");
        pushStr(phoneId);
        const auto contentClass = pushObj({0x10, 2});
        const auto phoneTable = phone.size();
        phone.insert(phone.end(), phoneOffsets.begin(), phoneOffsets.end());
        const auto phoneTrailer = phone.size();
        phone.resize(phoneTrailer + 32);
        phone[phoneTrailer + 6] = 2;
        phone[phoneTrailer + 7] = 1;
        phone[phoneTrailer + 15] = 5;
        phone[phoneTrailer + 31] = uint8_t(phoneTable);
        if (!matchesApplicationContainer(phone, phoneId) ||
            matchesApplicationContainer(phone, "com.apple.Preferences")) return false;
        phone[contentClass + 1] = 3; // Wrong content class must be rejected.
        if (matchesApplicationContainer(phone, phoneId)) return false;
    }
    for (size_t n = 0; n < data.size(); ++n)
        if (matchesApplicationContainer(std::span<const uint8_t>(data).first(n), identifier)) return false;
    auto rejects = [&](size_t pos, uint8_t replacement) {
        auto altered = data;
        altered[pos] = replacement;
        return !matchesApplicationContainer(altered, identifier);
    };
    return rejects(7, '1') && rejects(content + 1, 12) && rejects(content, 0x51) &&
           rejects(extra + 3 + 14, 'o') && rejects(root + 1, 8) && rejects(root + 8, 9) &&
           rejects(nested + 2, 0) && rejects(key + 1, 0x13) && rejects(key + 2, 255) &&
           rejects(table + 3, 8) && rejects(table + 4, 255) && rejects(trailer + 6, 3) &&
           rejects(trailer + 7, 0) && rejects(trailer + 8, 255) && rejects(trailer + 23, 9) &&
           rejects(trailer + 24, 255) && rejects(trailer + 31, uint8_t(table - 1));
}

static bool checkApplicationConstraint() {
    using namespace iuwp::codesign;
    std::array<uint8_t, 77> request{
        0x70,75, 2,1,1, 0xb0,70,
        0x30,9, 12,4,'c','c','a','t', 2,1,0,
        0x30,9, 12,4,'c','o','m','p', 2,1,1,
        0x30,35, 12,4,'r','e','q','s', 0xb0,27,
        0x30,25, 12,18,'s','i','g','n','i','n','g','-','i','d','e','n','t','i','f','i','e','r', 12,3,'a','b','c',
        0x30,9, 12,4,'v','e','r','s', 2,1,1
    };
    auto id = spawnSigningIdentifier(request);
    if (!id || !derKeyIs(*id, "abc")) return false;
    for (size_t i = 0; i < request.size(); ++i) {
        if (spawnSigningIdentifier(iuwp::Bytes(request).first(i))) return false;
        auto bad = request;
        bad[i] ^= 0xff;
        if (spawnSigningIdentifier(bad)) return false;
    }
    using namespace iuwp::spawn_abi;
    auto path = std::string(mobileContainers) + "A0123456-1234-ABCD-9876-123456789ABC";
    if (!applicationContainer(path) || applicationContainer(path + "/..") ||
        applicationContainer(path.substr(1))) return false;
    path.back() = '/';
    if (applicationContainer(path)) return false;
    iuwp::Mounts::Credentials user{501, 501, 4, {501, 250, 299, 286}};
    if (!mobileGroups(user)) return false;
    user.groups[2] = 250;
    if (mobileGroups(user)) return false;
    user.groups[2] = 99;
    return !mobileGroups(user);
}

static std::vector<uint8_t> makeDerBooleanBlob(std::string_view key, bool value) {
    const uint8_t flag = value ? 0xff : 0x00;
    std::vector<uint8_t> pair{0x30, uint8_t(2 + key.size() + 3), 0x0c, uint8_t(key.size())};
    pair.insert(pair.end(), key.begin(), key.end());
    pair.insert(pair.end(), {0x01, 0x01, flag});
    std::vector<uint8_t> der{0x70, uint8_t(3 + 2 + pair.size()), 0x02, 0x01, 0x01, 0xb0, uint8_t(pair.size())};
    der.insert(der.end(), pair.begin(), pair.end());
    const uint32_t total = uint32_t(8 + der.size());
    std::vector<uint8_t> blob{
        0xfa, 0xde, 0x71, 0x72,
        uint8_t(total >> 24), uint8_t(total >> 16), uint8_t(total >> 8), uint8_t(total)
    };
    blob.insert(blob.end(), der.begin(), der.end());
    return blob;
}

static bool checkTccSandbox() {
    using namespace iuwp;
    using namespace iuwp::codesign;
    using namespace idroid::darwin;
    namespace fs = std::filesystem;
    Mounts paths;
    paths.systemPid = 36;
    paths.systemParent = 1;
    paths.systemService = true;
    paths.executableName = tccExecutable;
    paths.credentials.uid = paths.credentials.gid = paths.credentials.groups[0] = 501;
    paths.signing.flags = bootStatusSigned | bootStatusValid | bootStatusPlatform;
    paths.signing.identifier = tccProfile;
    paths.signing.cdHash = tccHash;
    paths.signing.derEntitlementsError = 0;
    constexpr std::string_view storage = "com.apple.private.security.storage.TCC";
    paths.signing.derEntitlements = makeDerBooleanBlob(storage, true);
    if (!eligibleForTccProfile(paths)) return false;
    auto rejects = [&](auto change) {
        auto other = paths;
        change(other);
        return !eligibleForTccProfile(other);
    };
    if (!rejects([](auto& p) { p.systemService = false; }) ||
        !rejects([](auto& p) { p.systemParent = 2; }) ||
        !rejects([](auto& p) { p.credentials.uid = 0; }) ||
        !rejects([](auto& p) { p.executableName += ".copy"; }) ||
        !rejects([](auto& p) { p.signing.identifier += ".other"; }) ||
        !rejects([](auto& p) { p.signing.flags &= ~bootStatusPlatform; }) ||
        !rejects([](auto& p) { p.signing.cdHash[0] ^= 1; }) ||
        !rejects([](auto& p) { p.signing.serviceProxy = true; }) ||
        !rejects([](auto& p) { p.signing.derEntitlementsError = EINVAL_; }) ||
        !rejects([](auto& p) { p.signing.derEntitlements.clear(); }) ||
        !rejects([&](auto& p) { p.signing.derEntitlements = makeDerBooleanBlob(storage, false); })) return false;

    const auto root = fs::temp_directory_path() / (L"iuwp-tcc-" + std::to_wstring(GetCurrentProcessId()));
    if (!fs::create_directory(root)) return false;
    paths.systemData = root;
    fs::create_directories(root / "mobile/Library/TCC");
    fs::create_directories(root / "mobile/Library/TCC-other");
    fs::create_directories(root / "mobile/tmp/com.apple.tccd");
    std::ofstream(root / "mobile/Library/TCC-other/private") << "data";
    bool ok = [&] {
        Files files;
        files.mount(paths);
        auto outside = files.open("/var/mobile/Library/TCC-other/private", O_RDONLY_);
        if (outside.error || !files.applyTccSandbox().error || files.inTccSandbox()) return false;
        files.close(outside.value);
        if (files.applyTccSandbox().error || !files.inTccSandbox() || !files.applyTccSandbox().error) return false;
        constexpr auto create = O_RDWR_ | O_CREAT_;
        auto db = files.open("/var/mobile/Library/TCC/TCC.db", create);
        auto temp = files.open("/private/var/mobile/tmp/com.apple.tccd/temp", create);
        if (db.error || temp.error || !files.sandboxAllowsWrite(db.value)) return false;
        files.close(db.value);
        files.close(temp.value);
        auto denied = [](Result r) { return r.error && r.value == EACCES_; };
        return denied(files.open("//var/mobile/Library/TCC-other/private", O_RDONLY_)) &&
            denied(files.open("/var/mobile/Library/TCC-other/new", O_RDONLY_ | O_CREAT_)) &&
            denied(files.open("/var/mobile/tmp/com.apple.tccd2/data", create)) &&
            files.open("/var/mobile/Library/TCC/../TCC-other/private", O_RDONLY_).error &&
            denied(files.change(Files::Change::mkdir, "/var/mobile/Library/new", AT_FDCWD_)) &&
            denied(files.change(Files::Change::unlink, "/var/mobile/Library/TCC-other/private", AT_FDCWD_)) &&
            denied(files.rename("/var/mobile/Library/TCC/TCC.db", AT_FDCWD_, "/var/mobile/other", AT_FDCWD_, 0)) &&
            denied(files.rename("/var/mobile/other", AT_FDCWD_, "/var/mobile/Library/TCC/TCC.db", AT_FDCWD_, 0));
    }();
    fs::remove_all(root);
    return ok;
}

static bool checkSystemApplications() {
    using namespace iuwp::codesign;
    constexpr std::string_view validContainer =
        "/private/var/mobile/Containers/Data/Application/A0123456-1234-ABCD-9876-123456789ABC";
    constexpr std::string_view phonePath = "/Applications/MobilePhone.app/MobilePhone";
    for (const auto& widget : widgets) {
        auto prefix = std::string(bundleRoot) + "A0123456-1234-ABCD-9876-123456789ABC/";
        auto path = prefix + std::string(widget.executable);
        auto owner = std::ranges::find(removableApplications, widget.owner, &SystemApplication::identifier);
        if (owner == std::end(removableApplications) ||
            !widget.executable.starts_with(owner->executable.substr(0, owner->executable.find('/') + 1)) ||
            widgetExtension(path) != &widget || systemApplication(path) || widgetExtension(path + ".copy") ||
            widgetExtension(prefix + "../" + std::string(widget.executable)) ||
            widgetExtension(std::string(bundleRoot) + "invalid/" + std::string(widget.executable))) return false;
    }
    for (auto& app : removableApplications) {
        auto prefix = std::string(bundleRoot) + "A0123456-1234-ABCD-9876-123456789ABC/";
        auto suffix = std::string(app.executable);
        if (systemApplication(prefix + suffix) != &app || systemApplication("/Applications/" + suffix) ||
            systemApplication(prefix + "../" + suffix) || systemApplication(prefix + suffix + ".copy") ||
            systemApplication(std::string(bundleRoot) + "invalid/" + suffix)) return false;
    }
    constexpr std::string_view phoneId = "com.apple.mobilephone";
    constexpr CdHash phoneHash{0x98,0x6b,0x05,0x1b,0x1a,0x98,0x3c,0x4e,0x56,0x99,
                               0xe8,0x0e,0x82,0xc1,0x28,0x08,0x35,0xba,0x01,0x6a};
    for (const auto& app : systemApplications) {
        BootSigning signedApp{};
        signedApp.identity.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
        signedApp.identity.identifier = app.identifier;
        signedApp.identity.cdHash = app.hash;
        signedApp.identity.derEntitlementsError = 0;
        signedApp.identity.derEntitlements = app.requiresContainer
            ? makeDerBooleanBlob(containerRequiredEntitlement, true)
            : app.executable == spotlightPath ? makeDerBooleanBlob(noContainerEntitlement, true)
            : app.widgetRenderer ? makeDerBooleanBlob(widgetRendererEntitlement, true)
            : std::vector<uint8_t>{1};
        signedApp.member = StaticTrustEntry{2, 0, 14};
        auto allowed = [&] {
            return app.requiresContainer
                ? signedApp.allowsSystemApplication(app.executable, 1, validContainer, app.identifier)
                : signedApp.allowsSystemApplication(app.executable, 1);
        };
        if (!allowed() || signedApp.allowsSystemService(1) ||
            signedApp.allowsSystemApplication(app.executable, 2) ||
            signedApp.allowsSystemApplication(app.executable, 2, validContainer, app.identifier) ||
            (app.executable != spotlightPath && signedApp.allowsSystemApplication(spotlightPath, 1)) ||
            signedApp.allowsSystemApplication("/Applications/Spotlight.app/Spotlight", 1,
                                              validContainer, "com.apple.Spotlight")) return false;
        if (app.executable == spotlightPath) {
            if (!signedApp.allowsSystemApplication(app.executable, 1, "", "") ||
                signedApp.allowsSystemApplication(app.executable, 1, "", "com.apple.other") ||
                signedApp.allowsSystemApplication(app.executable, 1, validContainer, app.identifier)) return false;
        } else if (!app.requiresContainer) {
            // A supplied data container still needs a matching identifier.
            if (!signedApp.allowsSystemApplication(app.executable, 1, "", "") ||
                !signedApp.allowsSystemApplication(app.executable, 1, validContainer, app.identifier) ||
                signedApp.allowsSystemApplication(app.executable, 1, validContainer, "") ||
                signedApp.allowsSystemApplication(app.executable, 1, validContainer, "com.apple.other") ||
                signedApp.allowsSystemApplication(app.executable, 1, "", "com.apple.other")) return false;
        } else {
            // Container-required apps fail closed without both a non-empty container and matching signing id.
            if (signedApp.allowsSystemApplication(app.executable, 1) ||
                signedApp.allowsSystemApplication(app.executable, 1, "", app.identifier) ||
                signedApp.allowsSystemApplication(app.executable, 1, validContainer, "") ||
                signedApp.allowsSystemApplication(app.executable, 1, validContainer, "com.apple.Preferences") ||
                signedApp.allowsSystemApplication(app.executable, 1, "", "")) return false;
        }
        auto reject = [&](auto change) {
            auto other = signedApp;
            change(other);
            return app.requiresContainer
                ? !other.allowsSystemApplication(app.executable, 1, validContainer, app.identifier)
                : !other.allowsSystemApplication(app.executable, 1);
        };
        if (app.widgetRenderer && !reject([](auto& a) {
                a.identity.derEntitlements = makeDerBooleanBlob(widgetRendererEntitlement, false);
            })) return false;
        if (!reject([](auto& a) { a.identity.cdHash[0] ^= 1; }) ||
            !reject([](auto& a) { a.identity.identifier += ".other"; }) ||
            !reject([](auto& a) { a.identity.flags &= ~bootStatusPlatform; }) ||
            !reject([](auto& a) { a.identity.derEntitlements.clear(); }) ||
            !reject([](auto& a) { a.identity.derEntitlementsError = 1; }) ||
            !reject([](auto& a) { a.identity.serviceProxy = true; }) ||
            !reject([](auto& a) { a.member.reset(); }) ||
            !reject([](auto& a) { a.member->constraintCategory = 1; }) ||
            !reject([](auto& a) { a.member->flags = 1; }) ||
            !reject([](auto& a) { a.embedded = EmbeddedLaunchPolicy::unsupported; })) return false;
    }
    // Verify explicit requiresContainer flags and DER enforcement for MobilePhone vs Setup/Preferences/Spotlight.
    const auto* setup = systemApplication("/Applications/Setup.app/Setup");
    const auto* prefs = systemApplication("/Applications/Preferences.app/Preferences");
    const auto* phoneEntry = systemApplication(phonePath);
    if (!setup || setup->requiresContainer || !prefs || prefs->requiresContainer ||
        !phoneEntry || !phoneEntry->requiresContainer ||
        !systemApplication(spotlightPath) || systemApplication(spotlightPath)->requiresContainer) return false;
    {
        BootSigning phone{};
        phone.identity.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
        phone.identity.identifier = phoneId;
        phone.identity.cdHash = phoneHash;
        phone.identity.derEntitlementsError = 0;
        phone.member = StaticTrustEntry{2, 0, 14};
        auto withDer = [&](std::vector<uint8_t> der) {
            phone.identity.derEntitlements = std::move(der);
            return phone.allowsSystemApplication(phonePath, 1, validContainer, phoneId);
        };
        // Valid 0xfade7172-framed DER with container-required=true succeeds only with container + signing id.
        if (!withDer(makeDerBooleanBlob(containerRequiredEntitlement, true))) return false;
        // Dummy bytes, unframed DER, wrong header length, false value, or missing entitlement key must fail.
        auto unframed = makeDerBooleanBlob(containerRequiredEntitlement, true);
        unframed.erase(unframed.begin(), unframed.begin() + 8);
        auto badLen = makeDerBooleanBlob(containerRequiredEntitlement, true);
        badLen[7] ^= 1;
        if (withDer({1}) || withDer(std::move(unframed)) || withDer(std::move(badLen)) ||
            withDer(makeDerBooleanBlob(containerRequiredEntitlement, false)) ||
            withDer(makeDerBooleanBlob("com.apple.private.security.no-sandbox", true))) return false;
    }
    // Spotlight's pinned identity still needs no-container in its signed DER.
    {
        BootSigning spotlight{};
        spotlight.identity.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
        spotlight.identity.identifier = "com.apple.Spotlight";
        spotlight.identity.cdHash = {0x9a,0xfd,0x6a,0xc1,0xce,0x9d,0xfd,0x46,0x03,0xb1,
                                     0x27,0x35,0xa6,0x07,0x3e,0xa4,0xc3,0xa1,0x87,0x85};
        spotlight.identity.derEntitlementsError = 0;
        spotlight.identity.derEntitlements = makeDerBooleanBlob(containerRequiredEntitlement, true);
        spotlight.member = StaticTrustEntry{2, 0, 14};
        if (spotlight.allowsSystemApplication("/Applications/Spotlight.app/Spotlight", 1) ||
            spotlight.allowsSystemApplication("/Applications/Spotlight.app/Spotlight", 1,
                                              validContainer, "com.apple.Spotlight") ||
            spotlight.allowsSystemService(1)) return false;
    }
    return true;
}

static bool checkBackgroundLaunches() {
    using namespace iuwp;
    using namespace iuwp::spawn_abi;
    using namespace iuwp::system_process;
    // 24C69 launchd: Spotlight uses APP_DEFAULT with an explicit Darwin
    // role. Control Center launches signed ExtensionKit providers directly.
    auto accepts = [](std::string_view path, bool extension, uint8_t role) {
        std::array<uint8_t, ios27AttributeBytes> bytes{};
        bytes[0x25] = extension ? 2 : 1;
        bytes[0x28] = 0xfe;
        bytes[0x40] = extension ? 0x0c : 0;
        bytes[0x41] = 0x80;
        bytes[0x44] = 30;
        bytes[0x48] = extension ? 30 : 44;
        bytes[0x49] = extension ? 0 : 1;
        bytes[0x4c] = extension ? 30 : 60;
        bytes[0x58] = role;
        bytes[0x5c] = 32;
        bytes[0xa8] = extension ? systemServiceLaunch : applicationLaunch;
        auto policy = readPolicy(bytes);
        classifySystemLaunch(policy, path);
        if (policy.unsupportedBehavior() || policy.plugin() != extension) return false;
        Mounts::Membership limits{};
        if (takeManagedLimits(bytes, policy, limits, 0, false) != LimitResult::ok ||
            !defaultExtensions(bytes, policy) || limits.jetsamPriority != 30 ||
            limits.memoryLimitMB != (extension ? 30 : 300) || limits.inactiveMemoryLimitMB != (extension ? 0 : 60) ||
            limits.activeLimitFatal != extension || limits.inactiveLimitFatal != extension ||
            limits.threadLimit != 32 || limits.role != (extension ? nonUiRole : role) ||
            !validSystemLaunchRole(path, extension, false, limits.role) ||
            validSystemLaunchRole(path, extension, true, limits.role)) return false;
        BootWorkers workers{};
        if (!workers.publish(10, GetCurrentProcessId(), limits.role)) return false;
        auto observed = workers.role(10);
        return !observed.error && observed.value == limits.role;
    };
    for (uint8_t role = 0; role <= userInitiatedRole; ++role) {
        if (accepts(codesign::spotlightPath, false, role) != (role == 3 || role == 4)) return false;
        if (validSystemLaunchRole("/Applications/Setup.app/Setup", false, false, role)) return false;
    }
    unsigned controls = 0;
    for (const auto& provider : codesign::systemExtensions) {
        auto path = std::string(codesign::extensionRoot) +
            std::string(provider.cryptexBundle.empty() ? provider.executable : provider.cryptexBundle) +
            ".appex/" + std::string(provider.executable);
        if (accepts(path, true, 0) != provider.nonUi) return false;
        if (!provider.nonUi) continue;
        ++controls;
        if (accepts(path, true, uiFocal) || accepts(path, true, backgroundRole) ||
            accepts(path + ".old", true, 0) || validSystemLaunchRole(path, true, true, uiFocal)) return false;
        Policy asUi{appDefault, 0, 0, systemServiceLaunch};
        classifySystemLaunch(asUi, path);
        if (asUi.plugin()) return false;
    }
    return controls == 4;
}

static bool checkApplicationContainerMetadataVerification() {
    using namespace iuwp::system_process;
    namespace fs = std::filesystem;
    constexpr std::string_view uuid = "A0123456-1234-ABCD-9876-123456789ABC";
    const std::string container = std::string(iuwp::spawn_abi::mobileContainers) + std::string(uuid);
    constexpr std::string_view phoneId = "com.apple.mobilephone";
    auto makeMetadata = [](std::string_view identifier, uint8_t contentClass) {
        std::vector<uint8_t> data{'b','p','l','i','s','t','0','0'};
        std::vector<uint8_t> offsets;
        auto pushObj = [&](std::initializer_list<uint8_t> bytes) {
            const auto pos = data.size();
            offsets.push_back(uint8_t(pos >> 8));
            offsets.push_back(uint8_t(pos));
            data.insert(data.end(), bytes);
            return pos;
        };
        auto pushStr = [&](std::string_view value) {
            const auto pos = pushObj({0x5f, 0x10, uint8_t(value.size())});
            data.insert(data.end(), value.begin(), value.end());
            return pos;
        };
        pushObj({0xd2, 1, 2, 3, 4});
        pushStr("MCMMetadataIdentifier");
        pushStr("MCMMetadataContentClass");
        pushStr(identifier);
        pushObj({0x10, contentClass});
        const auto table = data.size();
        data.insert(data.end(), offsets.begin(), offsets.end());
        const auto trailer = data.size();
        data.resize(trailer + 32);
        data[trailer + 6] = 2;
        data[trailer + 7] = 1;
        data[trailer + 15] = 5;
        data[trailer + 31] = uint8_t(table);
        return data;
    };
    const auto tempRoot = fs::temp_directory_path() /
        (L"iuwp-mobilephone-e2-" + std::to_wstring(GetCurrentProcessId()));
    fs::remove_all(tempRoot);
    const auto containerDir = tempRoot / "mobile" / "Containers" / "Data" / "Application" / uuid;
    const auto plistPath = containerDir / ".com.apple.mobile_container_manager.metadata.plist";
    auto writePlist = [&](const std::vector<uint8_t>& bytes) {
        fs::create_directories(containerDir);
        std::ofstream out(plistPath, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    };
    bool ok = true;
    // Missing plist -> rejected.
    ok &= verifyApplicationContainerMetadata(tempRoot, container, phoneId).error;
    // Matching identifier + content class 2 -> accepted.
    writePlist(makeMetadata(phoneId, 2));
    ok &= !verifyApplicationContainerMetadata(tempRoot, container, phoneId).error;
    // Empty container, non-UUID container, empty id, mismatched id -> rejected.
    ok &= verifyApplicationContainerMetadata(tempRoot, "", phoneId).error;
    ok &= verifyApplicationContainerMetadata(tempRoot, "/private/var/mobile", phoneId).error;
    ok &= verifyApplicationContainerMetadata(tempRoot, container, "").error;
    ok &= verifyApplicationContainerMetadata(tempRoot, container, "com.apple.Preferences").error;
    // Wrong content class (3) -> rejected.
    writePlist(makeMetadata(phoneId, 3));
    ok &= verifyApplicationContainerMetadata(tempRoot, container, phoneId).error;
    fs::remove_all(tempRoot);
    return ok;
}

static bool checkSpawnPolicyLayout() {
    using namespace iuwp::spawn_abi;
    constexpr size_t page = 16384;
    if (!MacHeader{2, 1}.valid(296, page) || !MacHeader{2, 2}.valid(296, page) ||
        MacHeader{2, 0}.valid(296, page) || MacHeader{2, 3}.valid(296, page) ||
        MacHeader{-1, -1}.valid(296, page) || MacHeader{2, 1}.valid(295, page) ||
        MacHeader{128, 1}.valid(8 + 128 * 144, page)) return false;
    MacExtension ext{{"Sandbox"}, 0x4000, 1104};
    if (!ext.valid(page)) return false;
    for (auto invalid : std::array<uint64_t, 3>{0, 16385, UINT64_MAX}) {
        ext.length = invalid;
        if (ext.valid(page)) return false;
    }
    ext.length = 1104;
    ext.data = UINT64_MAX - 1000;
    if (ext.valid(page)) return false;
    ext.data = 0x4000;
    ext.policy.fill('a');
    if (ext.valid(page)) return false;
    SandboxAttributes sb{0, 0x450, 3, 0, {"app"}, {}};
    sb.profile.back() = 'x';
    if (!sb.valid()) return false;
    sb.profileLength = 4;
    if (sb.valid()) return false;
    sb.profileLength = 3;
    sb.containerLength = 1024;
    if (sb.valid()) return false;
    std::array<uint8_t, ios27AttributeBytes> bytes{};
    bytes[0xa8] = 3;
    bytes[0x25] = 1;
    auto policy = readPolicy(bytes);
    if (policy.systemService() || !policy.systemApplication() || !defaultExtensions(bytes, policy)) return false;
    policy.replace = true;
    if (policy.systemApplication()) return false;
    policy.replace = false;
    policy.taskSecurity = 1;
    if (policy.systemApplication()) return false;
    policy.taskSecurity = 0;
    bytes[0x25] = 5;
    policy = readPolicy(bytes);
    if (policy.systemApplication() || !policy.unsupportedBehavior()) return false;
    bytes[0xa8] = systemServiceLaunch;
    policy = readPolicy(bytes);
    if (policy.processType != daemonBackground || !policy.daemonScheduling() ||
        policy.unsupportedBehavior() || !defaultExtensions(bytes, policy)) return false;
    policy.crashBehavior = 0x80;
    if (!policy.unsupportedBehavior()) return false;
    policy.crashBehavior = 0;
    policy.processType = 0x700;
    if (!policy.unsupportedBehavior()) return false;
    policy.processType = appNonUi;
    if (!policy.unsupportedBehavior() || policy.unsupportedBehavior(true) || policy.systemApplication()) return false;
    policy.replace = true;
    if (!policy.unsupportedBehavior(true)) return false;
    policy.replace = false;
    policy.launchType = applicationLaunch;
    if (!policy.unsupportedBehavior(true) || policy.systemApplication()) return false;
    policy.processType = daemonAdaptive;
    if (policy.systemApplication() || policy.proxyApplication()) return false;
    policy.processType = 0;
    if (policy.proxyApplication()) return false;
    policy.replace = true;
    if (!policy.proxyApplication() || policy.systemApplication() || !policy.managedLaunch()) return false;
    // MobileNotes SETEXEC on 24C69. Unknown launch fields must still fail.
    bytes = {};
    bytes[0xa8] = applicationLaunch;
    bytes[0x28] = 0xfe;
    bytes[0x41] = 0x80;
    bytes[0x44] = 30;
    std::fill_n(bytes.begin() + 0x48, 8, 0xff);
    bytes[0x58] = 1;
    bytes[0x5c] = 32;
    std::fill_n(bytes.begin() + 0x70, 16, 0xff);
    std::fill_n(bytes.begin() + 0xb8, 3, 0xff);
    bytes[0xbb] = 0x7f;
    iuwp::Mounts::Membership limits{};
    auto bad = bytes;
    bad[0x58] = 2;
    if (takeManagedLimits(bad, policy, limits, 0, false) != LimitResult::unsupported) return false;
    bad = bytes;
    bad[0xc0] = 1;
    if (takeManagedLimits(bad, policy, limits, 0, false) != LimitResult::ok || defaultExtensions(bad, policy))
        return false;
    if (takeManagedLimits(bytes, policy, limits, 0, false) != LimitResult::ok ||
        limits.jetsamPriority != 30 || limits.threadLimit != 32 || limits.role != 1 ||
        limits.throttleSeconds != 0x7fffffff || !defaultExtensions(bytes, policy)) return false;
    policy.taskSecurity = 1;
    return !policy.proxyApplication() && !policy.managedLaunch();
}

static bool checkSystemMetalCapabilities() {
    using namespace iuwp;
    using system_process::GraphicsAccess;
    using system_process::graphicsAccess;
    using system_process::parseGpuMode;
    using system_process::useCpuCompositor;
    if (parseGpuMode(L"full") != GpuMode::full || parseGpuMode(L"apps") != GpuMode::apps ||
        parseGpuMode(L"services") != GpuMode::services || parseGpuMode(L"") || parseGpuMode(L"Apps") ||
        parseGpuMode(L"gpu") || system_process::gpuModeName(GpuMode(99))) return false;
    // This test runs in a private child environment.
    if (!SetEnvironmentVariableW(L"IUWP_BOOT_CPU_COMPOSITOR", L"1")) return false;
    if (!useCpuCompositor(GpuMode::full, true) ||
        !SetEnvironmentVariableW(L"IUWP_BOOT_CPU_COMPOSITOR", L"10") ||
        useCpuCompositor(GpuMode::full, true) ||
        !SetEnvironmentVariableW(L"IUWP_BOOT_CPU_COMPOSITOR", nullptr)) return false;
    Mounts paths{};
    if (paths.gpuMode != GpuMode::full || paths.cpuCompositor || useCpuCompositor(paths.gpuMode, true) ||
        !useCpuCompositor(paths.gpuMode, false) || !useCpuCompositor(GpuMode::apps, true) ||
        !useCpuCompositor(GpuMode::services, true)) return false;
    Mounts::Signing image;
    image.flags = system_process::PosterDirectory::required;
    image.identifier = "com.apple.backboardd";
    constexpr auto compositor = "/usr/libexec/backboardd";
    if (graphicsAccess(GpuMode::full, false, compositor, image) != GraphicsAccess::metal ||
        graphicsAccess(GpuMode::full, true, compositor, image) != GraphicsAccess::pixels ||
        graphicsAccess(GpuMode::apps, true, compositor, image) != GraphicsAccess::pixels ||
        graphicsAccess(GpuMode::services, true, compositor, image) != GraphicsAccess::pixels) return false;
    image.identifier = "com.apple.Preferences";
    constexpr auto app = "/Applications/Preferences.app/Preferences";
    if (graphicsAccess(GpuMode::apps, true, app, image) != GraphicsAccess::metal ||
        graphicsAccess(GpuMode::services, true, app, image) != GraphicsAccess::none ||
        graphicsAccess(GpuMode::apps, true, compositor, image) != GraphicsAccess::none) return false;
    image.identifier = "com.apple.cameracaptured";
    constexpr auto camera = "/usr/libexec/cameracaptured";
    if (graphicsAccess(GpuMode::apps, true, camera, image) != GraphicsAccess::none ||
        graphicsAccess(GpuMode::services, true, camera, image) != GraphicsAccess::none) return false;
    using Posters = system_process::PosterDirectory;
    image.identifier = Posters::boardId;
    if (graphicsAccess(GpuMode::full, true, Posters::issuer, image) != GraphicsAccess::metal ||
        graphicsAccess(GpuMode::services, true, Posters::issuer, image) != GraphicsAccess::pixels) return false;
    image.identifier = Posters::springId;
    image.cdHash = Posters::springHash;
    constexpr auto spring = "/System/Library/CoreServices/SpringBoard.app/SpringBoard";
    if (graphicsAccess(GpuMode::services, true, spring, image) != GraphicsAccess::pixels) return false;
    image.cdHash[0] ^= 1;
    if (graphicsAccess(GpuMode::services, true, spring, image) != GraphicsAccess::none) return false;
    for (const auto& ext : codesign::systemExtensions) {
        auto path = std::string(codesign::extensionRoot) + std::string(ext.executable) + ".appex/" +
                    std::string(ext.executable);
        image.identifier = ext.identifier;
        image.cdHash = ext.hash;
        const bool selected = ext.executable == "MercuryPosterExtension" || ext.executable == "CollectionsPoster";
        if (graphicsAccess(GpuMode::services, true, path, image) !=
            (selected ? GraphicsAccess::metal : GraphicsAccess::none)) return false;
        image.cdHash[0] ^= 1;
        if (graphicsAccess(GpuMode::services, true, path, image) != GraphicsAccess::none) return false;
        image.serviceProxy = true;
        if (graphicsAccess(GpuMode::full, false, path, image) != GraphicsAccess::none) return false;
        image.serviceProxy = false;
    }
    paths.systemWidget = true;
    if (!paths.managedImage() || paths.systemService || paths.systemApplication || paths.foregroundApplication)
        return false;
    paths.systemWidget = false;
    paths.systemService = true;
    paths.systemParent = 1;
    paths.signing.flags = codesign::bootStatusPlatform;
    paths.executableName = "/usr/libexec/backboardd";
    system_process::applySystemMetalCapabilities(paths);
    if (!paths.environment.empty()) return false;
    paths.metalBundle = "iUWPGPU.bundle";
    paths.signing.serviceProxy = true;
    system_process::applySystemMetalCapabilities(paths);
    if (!paths.environment.empty()) return false;
    paths.signing.serviceProxy = false;
    paths.environment = {"CA_DISABLE_TILE_SHADERS=0"};
    system_process::applySystemMetalCapabilities(paths);
    system_process::applySystemMetalCapabilities(paths);
    if (paths.environment.size() != 6 || paths.environment.front() != "CA_DISABLE_TILE_SHADERS=0" ||
        std::ranges::count(paths.environment, "CA_DISABLE_LUMA_COMPUTE=1")) return false;
    paths.environment.push_back("CA_DISABLE_LUMA_COMPUTE=1");
    system_process::applySystemMetalCapabilities(paths);
    if (paths.environment.size() != 7 || paths.environment.back() != "CA_DISABLE_LUMA_COMPUTE=1") return false;
    paths.environment.clear();
    paths.executableName = "/System/Library/CoreServices/iconservicesagent";
    system_process::applySystemMetalCapabilities(paths);
    if (!paths.environment.empty()) return false;
    paths.signing.identifier = "com.apple.iconservicesagent";
    system_process::applySystemMetalCapabilities(paths);
    const std::vector<std::string> softwareDrawing{"RB_DISABLE_GPU=1"};
    if (paths.environment != softwareDrawing) return false;
    paths.systemService = false;
    paths.systemApplication = true;
    unsigned renderers = 0;
    for (const auto& app : codesign::systemApplications) {
        paths.environment.clear();
        paths.executableName = app.executable;
        paths.signing.identifier = app.identifier;
        paths.signing.cdHash = app.hash;
        system_process::applySystemMetalCapabilities(paths);
        if (!app.widgetRenderer) {
            if (!paths.environment.empty()) return false;
            continue;
        }
        ++renderers;
        system_process::applySystemMetalCapabilities(paths);
        if (paths.environment != softwareDrawing || paths.cpuCompositor ||
            graphicsAccess(paths.gpuMode, false, paths.executableName, paths.signing) != GraphicsAccess::metal)
            return false;
        paths.environment = {"RB_DISABLE_GPU=0"};
        system_process::applySystemMetalCapabilities(paths);
        if (paths.environment != std::vector<std::string>{"RB_DISABLE_GPU=0"}) return false;
        paths.environment.clear();
        paths.signing.cdHash[0] ^= 1;
        system_process::applySystemMetalCapabilities(paths);
        if (!paths.environment.empty()) return false;
    }
    return renderers != 0;
}

static bool checkServiceJetsam() {
    using namespace iuwp::spawn_abi;
    {
        // launchd -> kbd on 24C69, a mobile system service, not an extension.
        std::array<uint8_t, ios27AttributeBytes> bytes{};
        bytes[0x25] = 1;
        bytes[0x40] = 8;
        bytes[0x41] = 0x80;
        bytes[0x44] = 90;
        bytes[0x48] = 96;
        bytes[0x4c] = 50;
        bytes[0xa8] = systemServiceLaunch;
        auto accepts = [](auto input) {
            auto policy = readPolicy(input);
            iuwp::Mounts::Membership limits{};
            return takeManagedLimits(input, policy, limits, 0, false) == LimitResult::ok &&
                   defaultExtensions(input, policy);
        };
        for (auto offset : {0x25, 0x48, 0x4c}) {
            auto invalid = bytes;
            invalid[offset] = 0;
            if (accepts(invalid)) return false;
        }
        auto unknown = bytes;
        unknown[0x40] |= 0x40;
        if (accepts(unknown)) return false;
        auto policy = readPolicy(bytes);
        iuwp::Mounts::Membership limits{};
        if (policy.systemApplication() || policy.plugin() || !policy.systemService() ||
            takeManagedLimits(bytes, policy, limits, 0, false) != LimitResult::ok ||
            !defaultExtensions(bytes, policy) || limits.jetsamPriority != 90 ||
            limits.memoryLimitMB != 96 || limits.inactiveMemoryLimitMB != 50 ||
            limits.activeLimitFatal || !limits.inactiveLimitFatal) return false;
    }
    {
        std::array<uint8_t, ios27AttributeBytes> bytes{};
        bytes[0x25] = 1;
        bytes[0x28] = 0xfe;
        bytes[0x40] = 8;
        bytes[0x41] = 0x80;
        bytes[0x44] = 30;
        bytes[0x48] = 50;
        bytes[0x4c] = 30;
        bytes[0xa8] = systemServiceLaunch;
        auto request = readPolicy(bytes);
        auto ordinary = bytes;
        iuwp::Mounts::Membership limits{};
        if (takeManagedLimits(ordinary, request, limits, 0, false) != LimitResult::ok ||
            defaultExtensions(ordinary, request)) return false;
        request.systemExtension = true;
        if (takeManagedLimits(bytes, request, limits, 0, false) != LimitResult::ok ||
            !defaultExtensions(bytes, request) || limits.jetsamPriority != 30 ||
            limits.activeLimitFatal || !limits.inactiveLimitFatal) return false;
    }
    for (uint16_t hint : {0x10, 0x20, 0x30}) {
        uint16_t flags = 0x8008 | hint;
        auto parsed = serviceRelaunchHint(flags, true);
        if (parsed != hint || serviceRelaunchHint(flags, false) || serviceRelaunchHint(hint, true) ||
            !serviceJetsam(flags & ~parsed, true, 200, 65) ||
            serviceJetsam(flags & ~parsed, false, 200, 65) ||
            serviceJetsam((flags & ~parsed) | 0x40, true, 200, 65)) return false;
    }
    std::array<uint8_t, ios27AttributeBytes> attributes{};
    attributes[0xc4] = 40;
    attributes[0xc0] = 1;
    if (takeConclaveLimit(std::span(attributes).first(xnuAttributeBytes)) ||
        takeConclaveLimit(attributes) != 40 || attributes[0xc4] || attributes[0xc0] != 1)
        return false;
    attributes.fill(0);
    attributes[0xa8] = systemServiceLaunch;
    attributes[0xc4] = 5; // Service exec without a new conclave identifier.
    auto policy = readPolicy(attributes);
    if (!policy.systemService() || takeConclaveLimit(attributes) != 5 ||
        !defaultExtensions(attributes, policy)) return false;
    iuwp::Mounts::Membership limits{};
    return serviceJetsam(0x800c, true, 40, 32) && limits.setMemoryLimits(40, 32) &&
           limits.memoryLimitMB == 40 && limits.inactiveMemoryLimitMB == 32 &&
           serviceJetsam(0x800c, true, 4, 4) && !serviceJetsam(0x800c, true, -1, 32) &&
           !serviceJetsam(0x800c, true, 40, 0) && !serviceJetsam(0x800d, true, 40, 32) &&
           serviceJetsam(0x8008, false, 5, 5) && limits.setMemoryLimits(5, 5) &&
           limits.memoryLimitMB == 5 && !limits.inactiveMemoryLimitMB && // one limit for both states
           !serviceJetsam(0x8008, false, 5, 4) && !serviceJetsam(0x8008, false, -1, -1) &&
           !serviceJetsam(0x8009, false, 5, 5) && !serviceJetsam(8, false, 5, 5) &&
           serviceJetsam(0x8008, true, 32, 3) && serviceJetsam(0x8001, false, -1, -1);
}

static bool checkInheritedServiceIdentity() {
    using namespace iuwp::spawn_abi;
    PosixCredentials c{0xf0000, 0, 0, 0, {}, noMembershipUid, {}};
    if (!inheritedServiceIdentity(c)) return false;
    std::memcpy(c.login.data(), "root", 5);
    if (!inheritedServiceIdentity(c)) return false;
    for (auto field : {&c.flags, &c.uid, &c.gid, &c.groupCount, &c.membershipUid}) {
        auto saved = *field;
        *field ^= 1;
        if (inheritedServiceIdentity(c)) return false;
        *field = saved;
    }
    c.login[4] = 'x';
    if (inheritedServiceIdentity(c)) return false;
    Persona p{200, 0x70000, 0, 0, 0, {}, noMembershipUid};
    if (!inheritedServicePersona(p)) return false;
    for (auto field : {&p.id, &p.flags, &p.uid, &p.gid, &p.groupCount, &p.membershipUid}) {
        auto saved = *field;
        *field = saved ? 0 : 1;
        if (inheritedServicePersona(p)) return false;
        *field = saved;
    }
    return true;
}

static bool checkBootPanel() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Display display{2, 1, 2};
    BootPanel supervisor(display);
    auto mapping = duplicate(supervisor.handle());
    if (!mapping) return false;
    BootPanel worker(display, mapping.get());
    mapping.reset();
    if (supervisor.windowEnabled() || worker.windowEnabled() || supervisor.touchEnabled() ||
        worker.touchEnabled() || worker.setPointerSubscription(13, 23, true))
        return false;
    BootPanel::Stamp stamp{13, 23, 1, 42, 0}, received{};
    Frame source{}, copy{};
    source.width = 4;
    source.height = 2;
    source.bgra.resize(32, 0x23);
    if (supervisor.take(copy, received) || worker.take(copy, received) || supervisor.publish(source, stamp))
        return false;
    source.layers = 2;
    if (worker.publish(source, stamp)) return false;
    source.layers = 1;
    source.bgra.pop_back();
    if (worker.publish(source, stamp)) return false;
    source.bgra.push_back(0xff);
    if (!worker.publish(source, stamp) || stamp.sequence != 1) return false;
    source.bgra[0] = 0x42;
    if (!supervisor.take(copy, received) || copy.width != 4 || copy.height != 2 || copy.bgra.size() != 32 ||
        copy.bgra.front() != 0x23 || copy.bgra.back() != 0xff || received.pid != 13 || received.version != 23 ||
        received.token != 1 || received.surface != 42 || received.sequence != 1 || supervisor.take(copy, received) ||
        copy.boot.version != 23 || copy.boot.sequence != 1 || copy.variedBootRGB() || source.variedBootRGB())
        return false;
    ++stamp.token;
    return worker.publish(source, stamp) && supervisor.take(copy, received) &&
           copy.bgra == source.bgra && received.sequence == 2 && received.token == 2 &&
           copy.boot.pid == 13 && copy.boot.token == 2 && copy.boot.surface == 42 &&
           copy.boot.sequence == 2 && copy.variedBootRGB();
}

static bool checkPanelWake() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Display display{2, 1, 2};
    BootPanel panel(display, nullptr, true);
    BootPanel writer(display, panel.handle());
    auto event = duplicate(panel.wakeEvent());
    if (!event) return false;
    writer.adoptWake(event.release());
    auto ready = [&] { return WaitForSingleObject(panel.wakeEvent(), 0) == WAIT_OBJECT_0; };
    BootPanel::Stamp stamp{13, 23, 1, 42, 0}, shown{};
    Frame frame{}, copy{};
    frame.width = 4;
    frame.height = 2;
    if (ready() || writer.publish(frame, stamp) || ready()) return false;
    frame.bgra.resize(32);
    if (!writer.publish(frame, stamp)) return false;
    ++stamp.token;
    frame.bgra[0] = 23;
    if (!writer.publish(frame, stamp) || !ready() || ready() || !panel.take(copy, shown) ||
        shown.sequence != 2 || copy.bgra != frame.bgra || panel.take(copy, shown)) return false;
    if (writer.clear(13, 23, 1, 3) || ready() || !writer.clear(13, 23, 2, 3) ||
        !ready() || !panel.take(copy, shown) || shown.surface || shown.sequence != 3) return false;
    panel.notifyReader();
    return ready() && !panel.take(copy, shown) && !ready();
}

static bool checkPanelPointers() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Display display{2, 1, 2};
    BootPanel panel(display, nullptr, true);
    auto mapping = duplicate(panel.handle());
    if (!mapping) return false;
    BootPanel worker(display, mapping.get()), other(display, mapping.get());
    BootPanel::Stamp owner{13, 23, 1, 42, 0}, shown{};
    Frame frame{}, copy{};
    frame.width = 4;
    frame.height = 2;
    frame.bgra.resize(32);
    if (!panel.windowEnabled() || !worker.windowEnabled() || !panel.touchEnabled() || !worker.touchEnabled() ||
        panel.initiallyBlank() ||
        !worker.initiallyBlank() || !other.initiallyBlank() ||
        panel.setPointerSubscription(13, 23, true) || worker.setPointerSubscription(1, 23, true) ||
        !worker.setPointerSubscription(13, 23, true) || panel.pointerGeneration(owner) ||
        !worker.publish(frame, owner) || worker.initiallyBlank() || other.initiallyBlank() ||
        panel.pointerGeneration(owner) ||
        !panel.take(copy, shown) || worker.pointerGeneration(shown)) return false;
    const auto id = panel.pointerGeneration(shown);
    if (!id || !worker.setPointerSubscription(13, 23, true) || id != panel.pointerGeneration(shown) ||
        other.setPointerSubscription(13, 23, true) || worker.setPointerSubscription(14, 23, false))
        return false;

    // A concurrent publisher can own the lock without retiring the route.
    bool busy = false;
    if (panel.pumpPointers(id, [&]() -> std::optional<IuwpPointer> {
            busy = !panel.pointerSubscription(shown).has_value();
            return {};
        }) || !busy || panel.pointerSubscription(shown) != id) return false;

    // Fill all slots and leave UP at the source until space is available.
    unsigned tick = 0;
    PollPointer trail = [&]() -> std::optional<IuwpPointer> {
        if (tick == 65) return {};
        ++tick;
        auto phase = tick == 1 ? IUWP_POINTER_DOWN : tick == 65 ? IUWP_POINTER_UP : IUWP_POINTER_MOVE;
        return IuwpPointer{phase, 1, 0.25f, 1, tick};
    };
    if (worker.pumpPointers(id, trail) || panel.pumpPointers(id + 1, trail) || tick) return false;
    for (unsigned i = 0; i < 4; ++i) if (panel.pumpPointers(id, trail) != 16) return false;
    if (panel.pumpPointers(id, trail) || tick != 64 || other.popPointer(13, 23) ||
        panel.popPointer(13, 23) || worker.popPointer(13, 24) || worker.popPointer(14, 23))
        return false;
    ++owner.token;
    if (!worker.publish(frame, owner) || panel.pointerGeneration(shown) != id) return false;
    for (unsigned i = 1; i <= 65; ++i) {
        auto p = worker.popPointer(13, 23);
        if (!p || p->time_ns != i || p->id != 1 || p->x != 0.25f || p->y != 1 ||
            p->phase != (i == 1 ? IUWP_POINTER_DOWN : i == 65 ? IUWP_POINTER_UP : IUWP_POINTER_MOVE))
            return false;
        if (i == 1 && panel.pumpPointers(id, trail) != 1) return false;
    }
    if (worker.popPointer(13, 23)) return false;
    constexpr uint32_t touch = 0x10007;
    auto send = [&](uint32_t route, IuwpPointer p) {
        return panel.pumpPointers(route, [&, sent = false]() mutable -> std::optional<IuwpPointer> {
            if (sent) return {};
            sent = true;
            return p;
        });
    };
    if (send(id, {IUWP_POINTER_MOVE, touch, 0, 0, 66}) ||
        send(id, {IUWP_POINTER_DOWN, touch, std::numeric_limits<float>::quiet_NaN(), 0, 66}) ||
        send(id, {IUWP_POINTER_DOWN, touch, 0, 0, 65}) ||
        !send(id, {IUWP_POINTER_DOWN, touch, 0, 0, 66}) ||
        send(id, {IUWP_POINTER_UP, 1, 0, 0, 67}) ||
        !send(id, {IUWP_POINTER_CANCEL, touch, 0, 0, 67})) return false;
    if (!worker.setPointerSubscription(13, 23, false) || panel.pointerSubscription(shown) != 0 ||
        !worker.setPointerSubscription(13, 23, true) || worker.popPointer(13, 23)) return false;
    auto second = panel.pointerGeneration(shown);
    if (!second || second == id || send(id, {IUWP_POINTER_DOWN, 1, 0, 0, 68}) ||
        !send(second, {IUWP_POINTER_DOWN, 1, 0, 0, 68})) return false;
    BootPanel::Stamp replacement{13, 24, 1, 42, 0};
    if (!other.setPointerSubscription(13, 24, true) || !other.publish(frame, replacement) ||
        worker.popPointer(13, 23) || other.popPointer(13, 24) || panel.pointerGeneration(shown) ||
        worker.publish(frame, owner) || !panel.take(copy, shown)) return false;
    auto third = panel.pointerGeneration(shown);
    if (!third || third == second || send(second, {IUWP_POINTER_UP, 1, 0, 0, 69}) ||
        !send(third, {IUWP_POINTER_DOWN, touch, 0, 0, 70}) ||
        !worker.setPointerSubscription(13, 23, false) || !other.popPointer(13, 24)) return false;
    {
        BootPanel fresh(display, mapping.get());
        BootPanel::Stamp next{14, 25, 1, 42, 0};
        if (!fresh.publish(frame, next) || !panel.take(copy, shown) || panel.pointerGeneration(shown) ||
            !fresh.setPointerSubscription(14, 25, true) ||
            !send(panel.pointerGeneration(shown), {IUWP_POINTER_DOWN, 1, 0, 0, 71})) return false;
    }
    if (panel.pointerGeneration(shown) || !worker.setPointerSubscription(14, 25, true) ||
        worker.popPointer(14, 25) || !send(panel.pointerGeneration(shown), {IUWP_POINTER_DOWN, 1, 0, 0, 72}))
        return false;
    panel.closePointers();
    return !worker.windowEnabled() && !worker.popPointer(14, 25) && !panel.pointerGeneration(shown) &&
           !worker.setPointerSubscription(14, 25, true);
}

static bool checkPanelTestInput() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Display display{2, 1, 1};
    BootPanel panel(display, nullptr, BootPanel::Input::test);
    BootPanel worker(display, panel.handle()), other(display, panel.handle(), true);
    BootPanel::Stamp stamp{13, 23, 1, 42, 0}, shown{};
    Frame frame{}, copy{};
    frame.width = 2;
    frame.height = 1;
    frame.bgra.resize(8);
    frame.bgra[0] = 0xff;
    if (panel.windowEnabled() || worker.windowEnabled() || other.windowEnabled() ||
        !panel.touchEnabled() || !worker.touchEnabled() || worker.setButtonSubscription(13, 23, true) ||
        !worker.setPointerSubscription(13, 23, true) || !worker.publish(frame, stamp) ||
        panel.pointerGeneration(stamp) || !panel.take(copy, shown) || panel.buttonRoute(shown, GetTickCount64()))
        return false;
    const auto route = panel.pointerGeneration(shown);
    uint64_t polled = 0;
    auto send = [&](uint32_t id, uint32_t phase, uint32_t sequence = 0) {
        return panel.pumpPointers(id, [&, sent = false]() mutable -> std::optional<IuwpPointer> {
            if (sent) return {};
            sent = true;
            return IuwpPointer{phase, 1, 0.5f, 0.5f, ++polled};
        }, sequence);
    };
    auto receive = [&](uint32_t phase) {
        auto p = worker.popPointer(13, 23);
        return p && p->phase == phase;
    };
    // Neither an old snapshot nor a newer, as yet unread frame authorizes DOWN.
    ++stamp.token;
    if (!route || !worker.publish(frame, stamp) || send(route, IUWP_POINTER_DOWN, shown.sequence) ||
        send(route, IUWP_POINTER_DOWN, stamp.sequence) || !panel.take(copy, shown) ||
        send(route, IUWP_POINTER_DOWN) || send(route, IUWP_POINTER_DOWN, shown.sequence - 1) || polled ||
        !send(route, IUWP_POINTER_DOWN, shown.sequence) || other.popPointer(13, 23) ||
        !receive(IUWP_POINTER_DOWN) || send(route, IUWP_POINTER_DOWN, shown.sequence) || polled != 1)
        return false;

    // Redraw while held. A terminal sample cannot authorize another DOWN,
    // even in the same poll batch or while the terminal sample is unread.
    ++stamp.token;
    if (!worker.publish(frame, stamp) || !send(route, IUWP_POINTER_MOVE) ||
        panel.pumpPointers(route, [&] {
            auto phase = polled == 2 ? IUWP_POINTER_UP : IUWP_POINTER_DOWN;
            return IuwpPointer{phase, 1, 0.5f, 0.5f, ++polled};
        }) != 1 || !panel.take(copy, shown) || send(route, IUWP_POINTER_DOWN, shown.sequence) || polled != 3 ||
        !receive(IUWP_POINTER_MOVE) || !receive(IUWP_POINTER_UP) || !send(route, IUWP_POINTER_DOWN, shown.sequence))
        return false;

    if (!worker.clear(13, 23, stamp.token, 4) || worker.popPointer(13, 23) || panel.pointerGeneration(shown) ||
        send(route, IUWP_POINTER_UP) || !panel.take(copy, shown) || shown.surface || shown.epoch) return false;
    stamp.token = 5;
    if (!worker.publish(frame, stamp) || !panel.take(copy, shown)) return false;
    const auto fresh = panel.pointerGeneration(shown);
    if (!fresh || fresh == route || send(route, IUWP_POINTER_DOWN, shown.sequence) ||
        !send(fresh, IUWP_POINTER_DOWN, shown.sequence) || !worker.setPointerSubscription(13, 23, false) ||
        !worker.setPointerSubscription(13, 23, true) || worker.popPointer(13, 23) ||
        send(fresh, IUWP_POINTER_UP) || !send(panel.pointerGeneration(shown), IUWP_POINTER_DOWN, shown.sequence))
        return false;
    panel.closePointers();
    return !worker.touchEnabled() && !panel.touchEnabled() && !worker.popPointer(13, 23) &&
           !worker.setPointerSubscription(13, 23, true);
}

static bool checkPanelButton() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Display display{2, 1, 1};
    BootPanel panel(display, nullptr, true);
    BootPanel worker(display, panel.handle()), other(display, panel.handle());
    BootPanel::Stamp stamp{13, 23, 1, 42, 0}, shown{};
    Frame frame{}, copy{};
    frame.width = 2;
    frame.height = 1;
    frame.bgra.resize(8);
    auto route = [&] { return panel.buttonRoute(shown, GetTickCount64()); };
    if (panel.setButtonSubscription(13, 23, true) || worker.setButtonSubscription(1, 23, true) ||
        !worker.setButtonSubscription(13, 23, true) || route()) return false;
    // A completed power-off on a never-painted panel allows only the
    // subscribed side button. It must not manufacture a frame or contact.
    worker.panelPower(13, 23, 7);
    auto initial = route();
    other.panelPower(14, 22, 8);
    if (!initial || route() != initial || panel.buttonRoute({}, 0) || !worker.initiallyBlank() ||
        panel.take(copy, shown) || panel.pointerGeneration(shown) || !panel.pressButton(initial, 1, 2) ||
        other.popButton(13, 23) || !worker.popButton(13, 23)) return false;
    worker.panelPower(13, 23, 0);
    if (route() || panel.pressButton(initial, 3, 4)) return false;
    worker.panelPower(13, 23, 8);
    initial = route();
    if (!initial || !worker.publish(frame, stamp) || route() || panel.pressButton(initial, 5, 6) ||
        !panel.take(copy, shown) || shown.sequence != 1 ||
        other.setButtonSubscription(13, 23, true) || panel.pointerGeneration(shown)) return false;
    auto first = route();
    if (!first || panel.pressButton(first, 0, 1) || panel.pressButton(first, 2, 1) ||
        panel.pressButton(first, 1, 1000000002) || !panel.pressButton(first, 1, 2) ||
        panel.pressButton(first, 3, 4) || other.popButton(13, 23) || worker.popButton(13, 24) ||
        worker.popButton(13, 23) != std::pair<uint64_t, uint64_t>{1, 2} ||
        worker.popButton(13, 23) || panel.pressButton(first, 2, 3) ||
        !panel.pressButton(first, 3, 4)) return false;
    // Neither a withdrawal nor a different client's stale power transition
    // can arm a blank screen. The last contact stream remains revoked.
    if (!worker.clear(13, 23, 1, 2) || route() || worker.popButton(13, 23) ||
        !panel.take(copy, shown) || route() || !worker.clear(13, 23, 2, 3)) return false;
    worker.panelPower(13, 23, 2);
    worker.panelPower(13, 24, 3);
    if (!panel.take(copy, shown) || route()) return false;
    worker.panelPower(13, 23, 3);
    auto wake = route();
    if (!wake || wake == first || panel.pointerGeneration(shown) || panel.pressButton(first, 5, 6) ||
        !panel.pressButton(wake, 5, 6) || !worker.popButton(13, 23) ||
        !panel.pressButton(wake, 7, 8) || !worker.setButtonSubscription(13, 23, false) ||
        !worker.setButtonSubscription(13, 23, true) || worker.popButton(13, 23) ||
        !route() || route() == wake) return false;
    worker.panelPower(13, 23, 0);
    if (route() || panel.pressButton(wake, 9, 10)) return false;
    stamp.token = 4;
    if (!worker.publish(frame, stamp) || !panel.take(copy, shown) ||
        !panel.pressButton(route(), 11, 12) || !other.setButtonSubscription(14, 24, true)) return false;
    stamp = {14, 24, 1, 43, 0};
    if (!other.publish(frame, stamp) || route() || worker.popButton(13, 23) ||
        !panel.take(copy, shown) || other.popButton(14, 24) || !panel.pressButton(route(), 13, 14)) return false;
    panel.closePointers();
    return !route() && !other.popButton(14, 24);
}

static bool checkEmptyMarkers() {
    using namespace a64;
    constexpr uint64_t base = 0x100000000, next = base + 0x4000;
    using Seg = segment_command_64;
    struct Commands {
        Seg text, marker;
        section_64 section;
        Seg linkedit;
        entry_point_command entry;
    } commands{
        {LC_SEGMENT_64, sizeof(Seg), "__TEXT", base, 0x4000, 0, 0x4000, 5, 5, 0, 0},
        {LC_SEGMENT_64, sizeof(Seg) + sizeof(section_64), "__RESTRICT", next, 0, 0x4000, 0, 3, 3, 1, 4},
        {"__restrict", "__RESTRICT", next, 0, 0x4000, 0, 0, 0, 0, 0, 0, 0},
        {LC_SEGMENT_64, sizeof(Seg), "__LINKEDIT", next, 0x4000, 0x4000, 4, 1, 1, 0, 0},
        {LC_MAIN, sizeof(entry_point_command), 0x1000, 0}
    };
    mach_header_64 header{MH_MAGIC_64, CPU_TYPE_ARM64, 0, MH_EXECUTE, 4, sizeof commands, MH_DYLDLINK, 0};
    std::vector<uint8_t> bytes(0x4004);
    std::memcpy(bytes.data(), &header, sizeof header);
    auto accepts = [&](Commands input, iuwp::LoadMode mode = iuwp::LoadMode::dynamic) {
        auto p = bytes.data() + sizeof header;
        std::memcpy(p, &input, sizeof input);
        try {
            auto image = iuwp::parse(bytes, mode);
            return image.segments.size() == 2 && image.byOrdinal.size() == 3 &&
                !image.byOrdinal[1].size && image.byOrdinal[2].base == next &&
                !std::memcmp(p, &input, sizeof input);
        } catch (const std::runtime_error&) { return false; }
    };
    if (!accepts(commands) || accepts(commands, iuwp::LoadMode::direct)) return false;
    auto bad = commands;
    bad.section.size = 1;
    if (accepts(bad)) return false;
    bad = commands;
    bad.marker.filesize = 1;
    if (accepts(bad)) return false;
    bad = commands;
    bad.section.sectname[2] = 'X';
    if (accepts(bad)) return false;
    auto filter = commands;
    std::memcpy(filter.marker.segname, "__INFO_FILTER", sizeof "__INFO_FILTER");
    if (accepts(filter)) return false;
    filter.section = {"__disable", "__INFO_FILTER", next, 0, 0x4000, 0, 0, 0, 0, 0, 0, 0};
    if (!accepts(filter) || accepts(filter, iuwp::LoadMode::direct)) return false;
    bad = filter;
    bad.marker = commands.marker;
    if (accepts(bad)) return false;
    bad = filter;
    ++bad.section.offset;
    if (accepts(bad)) return false;
    bad = filter;
    bad.section.size = 1;
    if (accepts(bad)) return false;
    filter.marker.flags = 0;
    return !accepts(filter);
}

static bool checkDataMigratorProxy() {
    using namespace iuwp;
    using namespace iuwp::codesign;
    Mounts source{};
    source.systemService = true;
    source.systemParent = 1;
    source.executableName = "/usr/libexec/xpcproxy";
    source.signing.serviceProxy = true;
    source.signing.identifier = "com.apple.xpc.proxy";
    source.signing.cdHash = xpcProxyHash;
    source.signing.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
    Mounts::Exec request{};
    request.path = dataMigratorPath;
    request.systemService = true;
    request.bootstrap = 0x2303;
    request.credentials = {501, 501, 4, {501, 250, 299, 286}};
    BootSigning target{};
    target.member = StaticTrustEntry{2, 0, 5};
    target.identity.identifier = "com.apple.datamigrator";
    target.identity.cdHash = dataMigratorHash;
    target.identity.flags = source.signing.flags;
    target.identity.derEntitlementsError = 0;
    target.identity.derEntitlements = {1};
    if (target.allowsSystemService(1) || !allowsProxyTarget(source, request, target) ||
        !allowsDataMigratorProxy(source, request, target)) return false;
    auto rejects = [&](auto& field, auto value) {
        auto saved = std::exchange(field, value);
        bool denied = !allowsDataMigratorProxy(source, request, target);
        field = std::move(saved);
        return denied;
    };
    return rejects(source.systemParent, 2) && rejects(source.systemService, false) &&
        rejects(source.signing.serviceProxy, false) && rejects(source.signing.flags, bootStatusSigned) &&
        rejects(source.signing.identifier, "other") && rejects(source.signing.cdHash, CdHash{}) &&
        rejects(request.systemService, false) && rejects(request.bootstrap, 0) &&
        rejects(request.proxyWidget, true) && rejects(request.appContainer, "/tmp") &&
        rejects(request.credentials, Mounts::Credentials{}) && rejects(request.credentials.groups[1], 0) &&
        rejects(request.path, "/usr/libexec/datamigrator") && rejects(target.identity.cdHash, CdHash{}) &&
        rejects(target.identity.identifier, "other") && rejects(target.identity.serviceProxy, true) &&
        rejects(target.identity.derEntitlementsError, 1) && rejects(target.identity.flags, bootStatusValid) &&
        rejects(target.member->constraintCategory, 4) && rejects(target.member->flags, 1) &&
        rejects(target.member->hashType, 1) && rejects(target.embedded, EmbeddedLaunchPolicy::systemServiceFromInit);
}

static bool checkFixedProxyRoles() {
    using namespace iuwp;
    using namespace iuwp::codesign;
    Mounts source{};
    source.systemService = true;
    source.systemParent = 1;
    source.executableName = "/usr/libexec/xpcproxy";
    source.signing.serviceProxy = true;
    source.signing.identifier = "com.apple.xpc.proxy";
    Mounts::Exec request{};
    request.systemService = true;
    auto& c = request.credentials;
    BootSigning target{};
    target.identity.flags = bootStatusPlatform | bootStatusValid | bootStatusSigned;
    target.member = StaticTrustEntry{2, 0, 1};
    auto ok = [&] { return allowsProxyTarget(source, request, target); };
    auto role = [&](uint32_t id, std::string_view path, std::string_view identifier) {
        request.path = path;
        target.identity.identifier = identifier;
        c = {id, id, 1, {id}};
    };
    role(24, "/usr/libexec/symptomsd", "com.apple.symptomsd");
    c = {24, 24, 3, {24, 250, 299}};
    if (!ok()) return false;
    c.groups[1] = 286;
    if (ok()) return false;
    c.groups[1] = 250;
    request.path = "/usr/libexec/symptomsd-diag";
    if (ok()) return false;
    request.path = "/usr/libexec/symptomsd";
    target.identity.identifier = "com.apple.other";
    if (ok()) return false;
    role(278, "/usr/libexec/uarpassetmanagerd", "com.apple.uarpassetmanagerd");
    c = {278, 278, 3, {278, 286, 299}};
    if (!ok()) return false;
    request.path = "/usr/libexec/uarpd";
    if (ok()) return false;
    target.identity.identifier = "com.apple.uarpd";
    if (!ok()) return false;
    c.groups[1] = 250;
    if (ok()) return false;
    role(300, "/usr/libexec/aonsensed", "com.apple.aonsensed");
    if (!ok()) return false;
    role(65, "/usr/sbin/mDNSResponder", "com.apple.mDNSResponder");
    if (!ok()) return false;
    c = {65, 65, 2, {65, 299}};
    if (ok()) return false;
    role(25, "/System/Library/Frameworks/CoreTelephony.framework/Support/CommCenter",
         "com.apple.coretelephony");
    if (!ok()) return false;
    target.identity.identifier = "com.apple.CommCenter";
    if (ok()) return false;
    role(241, "/usr/sbin/distnoted", "com.apple.distnoted");
    if (!ok()) return false;
    c.gid = 501;
    if (ok()) return false;
    c = {241, 241, 2, {241, 299}};
    if (ok()) return false;
    c.groupCount = 1;
    request.path = "/usr/sbin/other";
    if (ok()) return false;
    request.path = "/usr/sbin/distnoted";
    target.identity.identifier = "com.apple.distnoted.xpc.daemon"; // job label
    if (ok()) return false;
    role(266, "/usr/libexec/timed", "com.apple.timed");
    c = {266, 266, 4, {266, 250, 281, 299}};
    if (!ok()) return false;
    c.groups[2] = 299;
    if (ok()) return false;
    c.groups[2] = 286;
    if (ok()) return false;
    c.groups[2] = 0;
    if (ok()) return false;
    c.groups[2] = 281;
    request.path = "/usr/libexec/securityd";
    if (ok()) return false;
    role(64, "/usr/libexec/securityd", "com.apple.securityd");
    c = {64, 64, 3, {64, 250, 299}};
    if (!ok()) return false;
    c.groups[1] = 281;
    if (ok()) return false;
    c.groups[1] = 250;
    c.uid = 266;
    if (ok()) return false;
    c.uid = 64;
    target.identity.identifier = "com.apple.timed";
    if (ok()) return false;
    constexpr auto iconAgent = "/System/Library/CoreServices/iconservicesagent";
    constexpr auto analytics = "/System/Library/PrivateFrameworks/CoreAnalytics.framework/Support/analyticsd";
    role(276, iconAgent, "com.apple.iconservicesagent");
    c = {276, 276, 2, {276, 299}};
    if (!ok()) return false;
    c.groups[1] = 250;
    if (ok()) return false;
    c.groups[1] = 299;
    target.identity.identifier = "com.apple.iconservices.iconservicesagent"; // job label
    if (ok()) return false;
    role(263, analytics, "com.apple.analyticsd");
    c = {263, 263, 3, {263, 250, 299}};
    if (!ok()) return false;
    request.path = iconAgent;
    if (ok()) return false;
    request.path = analytics;
    c.gid = 276;
    if (ok()) return false;
    c.gid = 263;
    c.groups[2] = 281;
    if (ok()) return false;
    role(282, "/usr/libexec/trustd", "com.apple.trustd");
    c = {282, 282, 2, {282, 299}};
    if (ok()) return false;
    role(33, "/usr/libexec/installd", "com.apple.installd");
    c = {33, 33, 2, {33, 299}};
    if (!ok()) return false;
    c.groupCount = 1;
    if (!ok()) return false;
    c.groupCount = 2;
    for (auto group : {0u, 33u, 250u, 286u, 501u}) {
        c.groups[1] = group;
        if (ok()) return false;
    }
    c = {33, 33, 3, {33, 299, 299}};
    if (ok()) return false;
    c = {33, 33, 1, {501}};
    if (ok()) return false;
    for (auto uid : {0u, 263u, 272u, 501u}) {
        c = {uid, 33, 1, {33}};
        if (ok()) return false;
        c = {33, uid, 1, {uid}};
        if (ok()) return false;
    }
    c = {33, 33, 2, {33, 299}};
    request.systemService = false;
    if (ok()) return false;
    request.systemService = true;
    request.path = "/usr/libexec/logd";
    if (ok()) return false;
    request.path = "/usr/libexec/installd";
    target.identity.identifier = "com.apple.mobile.installd";
    if (ok()) return false;
    target.identity.identifier = "com.apple.installd";
    target.identity.flags &= ~bootStatusPlatform;
    if (ok()) return false;
    target.identity.flags |= bootStatusPlatform;
    target.member->constraintCategory = 2;
    if (ok()) return false;
    target.member->constraintCategory = 1;
    source.systemParent = 2;
    if (ok()) return false;
    source.systemParent = 1;
    source.signing.identifier = "org.example.proxy";
    return !ok();
}

static bool checkBootOwners() {
    using namespace iuwp;
    auto pool = std::make_unique<BootMemory>();
    BootMemory::Lock lock(*pool);
    if (!lock.owner) return false;
    BootMemory::FileOwner key{};
    for (uint32_t i = 0; i < BootMemory::ownerLimit; ++i) {
        key.created = i;
        key.uid = i + 100;
        if (pool->findOwner(key) || !pool->insertOwner(key)) return false;
    }
    key.created = BootMemory::ownerLimit;
    if (pool->insertOwner(key)) return false;
    for (uint32_t i = 0; i < BootMemory::ownerLimit; ++i) {
        key.created = i;
        auto owner = pool->findOwner(key);
        if (!owner || owner->uid != i + 100) return false;
    }
    auto& directory = pool->owners[0];
    for (unsigned i = 0; i < BootMemory::identityKeys; ++i) {
        auto entry = pool->identityFor(directory, i, true);
        if (!entry || entry->present) return false;
        entry->present = true;
        entry->bytes[0] = uint8_t(i + 1);
    }
    for (unsigned i = 1; i < BootMemory::identityKeys; ++i) {
        if (pool->identityFor(directory, i)->bytes[0] != i + 1) return false;
        pool->removeIdentity(directory, i);
        pool->removeIdentity(directory, i);
        if (pool->identityFor(directory, i)) return false;
    }
    for (unsigned i = 1; i < BootMemory::identityLimit; ++i) {
        auto entry = pool->identityFor(pool->owners[i], 0, true);
        if (!entry || entry->present || entry->bytes[0]) return false;
        entry->present = true;
    }
    if (pool->identityFor(directory, 1, true) || pool->identityFor(directory, 0)->bytes[0] != 1) return false;
    key.id.VolumeSerialNumber = 1ull << 32;
    if (pool->findOwner(key)) return false;
    key.id.VolumeSerialNumber = 0;
    key.id.FileId.Identifier[15] = 1;
    return !pool->findOwner(key);
}

static bool checkBootSemaphores() {
    using namespace iuwp;
    auto pool = std::make_unique<BootMemory>();
    BootMemory::Semaphore* sem = nullptr;
    BootMemory::Semaphore* reopened = nullptr;
    const uint32_t g501[] = {501}, g502[] = {502}, g0[] = {0};
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", 0, 0, 0, 501, g501, 1, sem) != BootSemaphores::errNoEnt)
        return false;
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", BootSemaphores::oCreat, 0444,
                             BootSemaphores::maxValue + 1, 501, g501, 1, sem) != BootSemaphores::errInval)
        return false;
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", BootSemaphores::oCreat, 0444, 1,
                             501, g501, 1, sem) != 0 || !sem)
        return false;
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", 0, 0, 0, 501, g501, 1, reopened) != 0 || reopened != sem)
        return false;
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", 0, 0, 0, 502, g502, 1, reopened) != 0 || reopened != sem)
        return false;
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", BootSemaphores::oCreat | BootSemaphores::oExcl, 0444, 1,
                             501, g501, 1, reopened) != BootSemaphores::errExist)
        return false;
    if (BootSemaphores::tryWait(*sem) != 0 || BootSemaphores::tryWait(*sem) != BootSemaphores::errAgain ||
        BootSemaphores::post(*sem) != 0 || BootSemaphores::tryWait(*sem) != 0)
        return false;
    auto old = sem;
    BootSemaphores::close(*old);
    BootSemaphores::close(*old);
    if (BootSemaphores::open(*pool, "priv.sentinel", BootSemaphores::oCreat, 0400, 0, 501, g501, 1, sem) != 0 ||
        BootSemaphores::open(*pool, "priv.sentinel", 0, 0, 0, 502, g502, 1, reopened) != BootSemaphores::errAccess ||
        BootSemaphores::open(*pool, "priv.sentinel", 0, 0, 0, 0, g0, 1, reopened) != 0 || reopened != sem)
        return false;
    if (BootSemaphores::unlink(*pool, "purplebuddy.sentinel", 502) != BootSemaphores::errAccess ||
        BootSemaphores::unlink(*pool, "purplebuddy.sentinel", 501) != 0 ||
        BootSemaphores::open(*pool, "purplebuddy.sentinel", 0, 0, 0, 501, g501, 1, reopened) != BootSemaphores::errNoEnt)
        return false;
    if (BootSemaphores::open(*pool, "reused.sentinel", BootSemaphores::oCreat, 0444, 1, 501, g501, 1, reopened) != 0 ||
        reopened == old || BootSemaphores::tryWait(*old) != BootSemaphores::errAgain ||
        BootSemaphores::tryWait(*reopened) != 0)
        return false;
    BootSemaphores::close(*old);
    if (BootSemaphores::open(*pool, "purplebuddy.sentinel", BootSemaphores::oCreat, 0444, 1, 501, g501, 1, reopened) != 0 ||
        reopened != old || pool->semCount != 3)
        return false;
    return true;
}

static bool checkPreferenceWrite() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Mounts::Signing image{};
    image.flags = PreferenceWrite::required;
    image.identifier = "com.apple.cfprefsd";
    constexpr auto daemon = "/usr/sbin/cfprefsd";
    if (!PreferenceWrite::daemon(daemon, image, 0, 0) || PreferenceWrite::daemon(daemon, image, 501, 501) ||
        PreferenceWrite::daemon("/tmp/cfprefsd", image, 0, 0)) return false;
    image.identifier = "org.example.client";
    if (PreferenceWrite::daemon(daemon, image, 0, 0)) return false;
    BootAudit mobile{18, 501, 501, 19};
    auto bytes = PeerImage::encode(image, mobile.pid, mobile.version);
    if (!PreferenceWrite::client(mobile, bytes) || PreferenceWrite::client(mobile, {}) ||
        PreferenceWrite::client({18, 501, 501, 20}, bytes) || PreferenceWrite::client({18, 0, 0, 19}, bytes) ||
        PreferenceWrite::client({19, 501, 501, 19}, bytes)) return false;
    image.flags &= ~codesign::bootStatusValid;
    if (PreferenceWrite::client(mobile, PeerImage::encode(image, 18, 19))) return false;
    if (!PreferenceWrite::plist("/var/mobile/Library/Preferences/.GlobalPreferences.plist") ||
        !PreferenceWrite::plist("/private/var/mobile/Library/Preferences/example.plist")) return false;
    for (auto path : {"/var/mobile/Library/Preferences/../example.plist", "/var/root/Library/Preferences/a.plist",
                      "/var/mobile/Library/Preferences/a:stream.plist", "/var/mobile/Library/Preferences/a.plist.tmp",
                      "/var/mobile/Library/Preferences/sub\\file.plist", "/var/mobile/Library/PreferencesX/a.plist",
                      "/var/mobile/Library/Preferences/a..b.plist"})
        if (PreferenceWrite::plist(path)) return false;
    if (!PreferenceWrite::managedPlist("/var/Managed Preferences/mobile/com.apple.springboard.plist") ||
        !PreferenceWrite::managedPlist("/private/var/Managed Preferences/mobile/.GlobalPreferences.plist"))
        return false;
    for (auto path : {"/var/Managed Preferences/mobile/../a.plist", "/var/Managed Preferences/mobile/a..b.plist",
                      "/var/Managed Preferences/mobile/a:b.plist", "/var/Managed Preferences/mobile/sub\\a.plist",
                      "/var/Managed Preferences/mobile/a.plist.tmp", "/var/Managed Preferences/root/a.plist",
                      "/var/mobile/Library/Preferences/a.plist"})
        if (PreferenceWrite::managedPlist(path)) return false;
    std::string resolved;
    if (!PreferenceWrite::domainPath("com.apple.purplebuddy", false, resolved) ||
        resolved != "/var/mobile/Library/Preferences/com.apple.purplebuddy.plist" ||
        !PreferenceWrite::domainPath("com.apple.purplebuddy", true, resolved) ||
        resolved != "/var/Managed Preferences/mobile/com.apple.purplebuddy.plist" ||
        !PreferenceWrite::domainPath("Apple Global Domain", false, resolved) ||
        resolved != "/var/mobile/Library/Preferences/.GlobalPreferences.plist" ||
        !PreferenceWrite::domainPath("kCFPreferencesAnyApplication", true, resolved) ||
        resolved != "/var/Managed Preferences/mobile/.GlobalPreferences.plist")
        return false;
    for (auto domain : {"", ".", "..", "a..b", "a/b", "a\\b", "a:b"})
        if (PreferenceWrite::domainPath(domain, false, resolved) ||
            PreferenceWrite::domainPath(domain, true, resolved)) return false;
    idroid::darwin::stat64_ info{};
    info.mode = 0100600;
    if (PreferenceWrite::writable(mobile, info) || PreferenceWrite::readable(mobile, info)) return false;
    info.uid = 501;
    if (!PreferenceWrite::writable(mobile, info) || !PreferenceWrite::readable(mobile, info)) return false;
    info.mode = 0100400;
    if (PreferenceWrite::writable(mobile, info) || !PreferenceWrite::readable(mobile, info)) return false;
    info.mode = 0100200;
    if (!PreferenceWrite::writable(mobile, info) || PreferenceWrite::readable(mobile, info)) return false;
    info.mode = 0100444;
    if (PreferenceWrite::writable(mobile, info) || !PreferenceWrite::readable(mobile, info)) return false;
    info.uid = 0;
    if (!PreferenceWrite::readable(mobile, info)) return false;
    info.mode = 0040755;
    if (PreferenceWrite::canCreate(mobile, info)) return false;
    info.uid = mobile.uid;
    if (!PreferenceWrite::canCreate(mobile, info)) return false;
    info.mode = 0040600;
    if (PreferenceWrite::canCreate(mobile, info)) return false;
    return !PreferenceWrite::writable(mobile, info) && !PreferenceWrite::readable(mobile, info);
}

static bool checkPeerImage() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    Mounts::Signing image{};
    image.identifier = "org.example.test";
    image.derEntitlementsError = 0;
    image.derEntitlements = {9, 0, 7};
    if (!PeerImage::encode(image, 2, 3).empty()) return false;
    image.flags = codesign::bootStatusPlatform | codesign::bootStatusSigned | codesign::bootStatusValid;
    image.serviceProxy = true;
    if (!PeerImage::encode(image, 2, 3).empty()) return false;
    image.serviceProxy = false;
    image.cdHash.front() = 0x41;
    image.cdHash.back() = 0x12;
    using namespace idroid::darwin;
    auto absent = QueryIdentity::from(image, SigningQuery::teamId, 3);
    if (absent.selectTeamId(7).value != ERANGE_ || absent.selectTeamId(8).value != ENOENT_) return false;
    absent.teamId.fill('X');
    if (absent.selectTeamId(128).value != ENOTSUP_) return false;
    absent.flags &= ~codesign::bootStatusValid;
    if (absent.selectTeamId(128).value != EINVAL_) return false;
    std::memcpy(image.teamId.data(), "EXAMPLE123", 10);
    constexpr std::string_view executable = "/usr/libexec/example";
    auto bytes = PeerImage::encode(image, 2, 3, 200, executable);
    {
        ProcBsdInfo bsd{};
        bsd.pid = 222;
        bsd.parentPid = 1;
        bsd.status = 2;
        bsd.credentials = {501, 501, 501, 501, 501, 501};
        bsd.startSeconds = 31337;
        bsd.group = 222;
        const BootAudit peer{222, 501, 501, 405};
        auto published = PeerImage::encode(image, 222, 405, 200, executable, bsd);
        const auto shortInfo = PeerImage::pidInfo(published, peer, 0, 0, 13, 64,
            [&](const void* data, size_t length) {
                auto& value = *static_cast<const ProcShortInfo*>(data);
                return length == 64 && value.pid == peer.pid && value.group == bsd.group &&
                    value.parentPid == 1 && value.status == 2 && value.credentials.uid == peer.uid &&
                    value.credentials.gid == peer.gid && value.command == bsd.command && value.flags == bsd.flags;
            });
        if (shortInfo.error || shortInfo.value != 64 ||
            PeerImage::pidInfo(published, peer, 0, 0, 13, 63,
                [](const void*, size_t) { return false; }).value != ENOMEM_) return false;
        unsigned writes = 0;
        auto query = [&](BootAudit sender, uint32_t uid, uint32_t gid, uint32_t flavor, uint32_t size) {
            return PeerImage::pidInfo(published, sender, uid, gid, flavor, size,
                [&](const void* data, size_t length) {
                    ++writes;
                    if (flavor == 3) return length == sizeof bsd && !std::memcmp(data, &bsd, length);
                    auto p = static_cast<const char*>(data);
                    return length == 1024 && std::string_view(p, executable.size()) == executable &&
                           std::all_of(p + executable.size(), p + length, [](char c) { return !c; });
                });
        };
        auto info = query(peer, 501, 501, 3, 136);
        if (info.error || info.value != 136 || query(peer, 501, 501, 11, 1024).error ||
            query(peer, 501, 501, 3, 135).value != ENOMEM_ ||
            query(peer, 501, 501, 11, 1023).value != ENOMEM_ ||
            query(peer, 502, 501, 11, 1024).value != ESRCH_ ||
            query(peer, 501, 502, 3, 136).value != ESRCH_ ||
            query({222, 501, 501, 404}, 501, 501, 11, 1024).value != ESRCH_ ||
            query({221, 501, 501, 405}, 501, 501, 3, 136).value != ESRCH_ ||
            query({222, 502, 501, 405}, 0, 0, 3, 136).value != ESRCH_ ||
            PeerImage::pidInfo(published, peer, 501, 501, 3, 136,
                [](const void*, size_t) { return false; }).value != EFAULT_) return false;
        published.clear();
        if (query(peer, 501, 501, 3, 136).value != ESRCH_ || writes != 2) return false;
    }
    for (const auto& app : codesign::removableApplications) {
        const auto installed = std::string(codesign::bundleRoot) + "AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE/" +
                               std::string(app.executable);
        auto mobileImage = image;
        mobileImage.flags = codesign::bootStatusSigned | codesign::bootStatusValid | codesign::bootStatusPlatform;
        mobileImage.identifier = app.identifier;
        mobileImage.cdHash = app.hash;
        auto published = PeerImage::encode(mobileImage, 8, 29, 200, installed);
        if (!tccImagePath(installed, published, 8, 29) || tccImagePath(installed, published, 8, 30) ||
            tccImagePath(installed, published, 7, 29) || tccImagePath(installed + "/..", published, 8, 29) ||
            tccImagePath(installed, bytes, 2, 3)) return false;
        mobileImage.cdHash[0] ^= 1;
        if (tccImagePath(installed, PeerImage::encode(mobileImage, 8, 29, 200, installed), 8, 29)) return false;
    }
    QueryIdentity result{};
    std::string path;
    auto large = image;
    large.identifier.resize(PeerImage::maxIdentifier, 'a');
    large.derEntitlements.resize(Mounts::Signing::maxDerEntitlements);
    auto full = PeerImage::encode(large, 2, 3, 200, "/" + std::string(4094, 'b'));
    if (full.size() > SessionIpc::maxPeerImage ||
        !PeerImage::decode(full, 2, 3, SigningQuery::derEntitlements, result, &path) ||
        !path.empty() || result.derEntitlements != large.derEntitlements) return false;
    if (!PeerImage::decode(bytes, 2, 3, SigningQuery::status, result, &path) || path != executable ||
        !PeerImage::encode(image, 2, 3, 200, "C:\\host").empty() ||
        !PeerImage::encode(image, 2, 3, 200, std::string_view("/a\0b", 4)).empty()) return false;
    unsigned copies = 0;
    auto copy = [&](const char* data, size_t n) {
        ++copies;
        return n == 4096 && std::string_view(data, path.size()) == path &&
               std::all_of(data + path.size(), data + n, [](char c) { return !c; });
    };
    if (PidPath::write(4096, 3, 3, path, copy).error ||
        PidPath::write(4096, 0x100000003ull, 3, path, copy).value != ESRCH_ ||
        PidPath::write(4096, 3, 4, path, copy).value != ESRCH_ ||
        PidPath::write(1023, 3, 3, path, copy).value != ENOMEM_ ||
        PidPath::write(4097, 3, 3, path, copy).value != EOVERFLOW_ ||
        PidPath::write(4096, 0, 0, path, copy).value != ESRCH_ || copies != 1 ||
        PidPath::write(1024, 3, 3, path, [](auto, auto) { return false; }).value != EFAULT_) return false;
    if (!PeerImage::decode(bytes, 2, 3, SigningQuery::cdHash, result) ||
        result.launchPersona != 200 || result.cdHash != image.cdHash) return false;
    auto updates = std::make_unique<IdentityUpdates>();
    auto lastExec = [&] { return IdentityUpdates::load(updates->lastExecVersion); };
    if (lastExec()) return false;
    updates->publish(image, 3, {});
    ProcShortInfo proxy{};
    proxy.credentials.gid = 501;
    updates->publish(image, 3, proxy);
    proxy.credentials.uid = 501;
    updates->publish(image, 3, proxy);
    if (lastExec()) return false;
    if (!PeerImage::decode(bytes, 2, 3, SigningQuery::teamId, result) ||
        result.selectTeamId(128).error || result.identifier != "EXAMPLE123" ||
        result.identifierBytes != 10 || !result.derEntitlements.empty() ||
        PeerImage::decode(bytes, 2, 4, SigningQuery::teamId, result)) return false;
    if (updates->read(result, SigningQuery::teamId).value != 1 ||
        result.selectTeamId(128).error || result.identifier != "EXAMPLE123") return false;
    image.teamId.fill(0);
    image.cdHash.back() = 0x34;
    if (updates->read(result, SigningQuery::cdHash).value != 1 ||
        result.cdHash.back() != 0x12 || result.auditVersion != 3) return false;
    updates->publishExec(image, 4, {});
    if (lastExec() != 4) return false;
    updates->publish(image, 4, proxy);
    if (lastExec() != 4) return false;
    if (updates->read(result, SigningQuery::teamId).value != 1 ||
        result.auditVersion != 4 || result.selectTeamId(128).value != ENOENT_) return false;
    if (updates->read(result, SigningQuery::cdHash).value != 1 ||
        result.cdHash != image.cdHash || result.auditVersion != 4) return false;
    if (!PeerImage::decode(bytes, 2, 3, SigningQuery::derEntitlements, result) ||
        result.derEntitlements != image.derEntitlements || result.derEntitlementsError ||
        !result.identifier.empty() || result.auditVersion != 3 || result.flags != image.flags) return false;
    if (!PeerImage::decode(bytes, 2, 3, SigningQuery::identifier, result) ||
        result.identifier != image.identifier || !result.derEntitlements.empty()) return false;
    if (PeerImage::decode(bytes, 3, 3, SigningQuery::status, result) ||
        PeerImage::decode(bytes, 2, 4, SigningQuery::status, result)) return false;
    bytes.pop_back();
    return !PeerImage::decode(bytes, 2, 3, SigningQuery::status, result);
}

static bool checkPersonaPublication() {
    using namespace iuwp::persona;
    Table table{};
    std::atomic<bool> done{false};
    bool inserted = true;
    std::thread writer([&] {
        for (uint32_t i = 1; i <= Table::capacity; ++i) {
            Info info{};
            info.version = 2;
            info.id = i;
            info.uid = 1000 + i;
            info.type = 6;
            info.name[0] = char(i);
            if (table.insert(info)) { inserted = false; break; }
            std::this_thread::yield();
        }
        done.store(true);
    });
    bool valid = true;
    size_t seen = 0;
    do {
        auto snapshot = table.published();
        if (snapshot.size() < seen) valid = false;
        seen = snapshot.size();
        for (size_t i = 0; i < seen; ++i) {
            const auto& entry = snapshot[i];
            if (entry.id != i + 1 || entry.uid != 1001 + i || entry.name[0] != char(i + 1) ||
                table.find(entry.id) != &entry) valid = false;
        }
    } while (!done.load());
    writer.join();
    return inserted && valid && table.published().size() == Table::capacity;
}

static bool checkPersonas() {
    using namespace iuwp::persona;
    Table table{};
    // An insertion in progress must be invisible to both read paths.
    table.records[0].id = 123;
    if (!table.published().empty() || table.find(123)) return false;
    Info first{};
    first.version = 2;
    first.type = 6;
    first.id = 511;
    first.uid = 501;
    first.name[0] = 'a';
    first.gid = 42;
    if (table.insert(first) || first.gid || !table.find(511) || table.find(511)->uid != 501) return false;
    auto snapshot = table.published();
    auto second = first;
    second.id = UINT32_MAX;
    if (table.insert(second) != 17) return false;
    second.name[0] = 'b';
    if (table.insert(second) || second.id != 501) return false;
    second.name[0] = 'c';
    if (table.insert(second) != 17) return false;
    second.id = 0;
    if (table.insert(second) || second.id != 521) return false;
    second.name.fill('d');
    if (table.insert(second) != 22 || table.count != 3) return false;
    for (uint32_t i = 3; i < Table::capacity; ++i) {
        second.name = {char(i)};
        second.id = 0;
        if (table.insert(second) || second.id != 501 + 10 * i) return false;
    }
    if (table.insert(second) != 28 || table.find(1141) ||
        table.published().size() != Table::capacity ||
        snapshot.size() != 1 || snapshot.front().id != 511 || snapshot.front().uid != 501) return false;
    table.count = Table::capacity + 1;
    return table.published().empty() && !table.find(511);
}

static bool checkPeerRequirement() {
    using namespace iuwp::codesign;
    using enum ConstraintResult;
    std::array<uint8_t, 90> query{
        0x70,88, 2,1,1, 0xb0,83,
        0x30,9, 12,4,'c','c','a','t', 2,1,0,
        0x30,9, 12,4,'c','o','m','p', 2,1,1,
        0x30,48, 12,4,'r','e','q','s', 0xb0,40,
        0x30,38, 12,12,'e','n','t','i','t','l','e','m','e','n','t','s', 0xb0,22,
        0x30,20, 12,6,'$','q','u','e','r','y', 0x30,10, 0x30,8, 2,1,1, 12,3,'a','b','c',
        0x30,9, 12,4,'v','e','r','s', 2,1,1
    };
    auto key = entitlementRequirement(query);
    if (!key || key->compareTrue || key->keys.size() != 1 || !derKeyIs(key->keys[0], "abc")) return false;
    // The Swift XPC overlay emits a single boolean check or a flat OR
    // of checks. Build both shapes independently of the production reader.
    using Buffer = std::vector<uint8_t>;
    auto field = [](uint8_t tag, Buffer contents) {
        Buffer result{tag};
        if (contents.size() >= 128) result.push_back(0x81);
        result.push_back(uint8_t(contents.size()));
        result.insert(result.end(), contents.begin(), contents.end());
        return result;
    };
    auto concat = [](Buffer a, const Buffer& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    };
    auto pair = [&](std::string_view name, Buffer value) {
        return field(0x30, concat(field(12, Buffer(name.begin(), name.end())), value));
    };
    auto branch = [&](std::string_view name, uint8_t opcode = 5, uint8_t expected = 0xff) {
        auto lookup = field(0x30, concat({2,1,1}, field(12, Buffer(name.begin(), name.end()))));
        auto compare = field(0x30, {2,1,opcode,1,1,expected});
        auto predicate = pair("$query", field(0x30, concat(lookup, compare)));
        return pair("$or", field(0xb0, pair("entitlements", field(0xb0, predicate))));
    };
    auto wrap = [&](Buffer clauses) {
        auto values = concat(pair("ccat", {2,1,0}), pair("comp", {2,1,1}));
        values = concat(values, pair("reqs", field(0xb0, clauses)));
        return field(0x70, concat({2,1,1}, field(0xb0, concat(values, pair("vers", {2,1,1})))));
    };
    auto one = wrap(branch("abc"));
    auto both = wrap(pair("$or-array", field(0x30, concat(branch("abc"), branch("def")))));
    for (const auto& data : {one, both}) {
        auto parsed = entitlementRequirement(data);
        if (!parsed || !parsed->compareTrue ||
            matchEntitlements(makeDerBooleanBlob("abc", true), *parsed) != match ||
            matchEntitlements(makeDerBooleanBlob("abc", false), *parsed) != noMatch ||
            matchEntitlements(makeDerBooleanBlob("xyz", true), *parsed) != noMatch ||
            matchEntitlements(makeDerBooleanBlob("def", true), *parsed) != (data == both ? match : noMatch))
            return false;
        for (size_t i = 0; i < data.size(); ++i)
            if (entitlementRequirement(iuwp::Bytes(data).first(i))) return false;
    }
    auto either = entitlementRequirement(both);
    auto twoGrants = makeDerBooleanBlob("abc", false);
    auto other = makeDerBooleanBlob("def", true);
    twoGrants.insert(twoGrants.end(), other.begin() + 15, other.end());
    for (auto i : {7, 9, 14}) twoGrants[i] += 10;
    if (!either || matchEntitlements(twoGrants, *either) != match) return false;
    twoGrants.back() = 1;
    if (matchEntitlements(twoGrants, *either) != invalid) return false;
    if (entitlementRequirement(wrap(branch("abc", 5, 0))) ||
        entitlementRequirement(wrap(concat(branch("abc"), branch("def")))) ||
        entitlementRequirement(wrap(pair("$or-array", field(0x30, {})))) ||
        entitlementRequirement(wrap(pair("$or-array", field(0x30, concat(branch("abc"), branch("abc")))))) ||
        entitlementRequirement(wrap(pair("$or-array", field(0x30, concat(branch("abc"), branch("def", 9)))))))
        return false;
    for (size_t i = 0; i < query.size(); ++i)
        if (entitlementRequirement(iuwp::Bytes(query).first(i))) return false;
    for (auto i : {17, 28, 73, 76, 89}) {
        auto bad = query;
        bad[i] = 0xff;
        if (entitlementRequirement(bad)) return false;
    }
    std::vector<uint8_t> blob{
        0xfa,0xde,0x71,0x72, 0,0,0,25, 0x70,15, 2,1,1, 0xb0,10,
        0x30,8, 12,3,'a','b','c', 1,1,0xff
    };
    if (matchEntitlements(blob, *key) != match || matchEntitlements({}, *key) != noMatch) return false;
    blob[19] = 'x';
    if (matchEntitlements(blob, *key) != noMatch) return false;
    blob[19] = 'a';
    blob.back() = 0;
    if (matchEntitlements(blob, *key) != invalid) return false;
    blob.back() = 0xff;
    auto duplicate = blob;
    duplicate.insert(duplicate.end(), blob.begin() + 15, blob.end());
    for (auto i : {7, 9, 14}) duplicate[i] += 10;
    if (matchEntitlements(duplicate, *key) != invalid) return false;
    blob.pop_back();
    return matchEntitlements(blob, *key) == invalid;
}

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

static bool checkServicePolicy() {
    using iuwp::system_process::LaunchdActivations;
    using iuwp::system_process::ServicePolicy;
    std::istringstream input("iNT-iPhone-1\n"
        "1\tcom.apple.disabled\t/usr/libexec/removed\n"
        "14\tcom.apple.client\t/usr/libexec/shared\n"
        "1\tcom.apple.disabled2\t/usr/libexec/shared\n"
        "0\tcom.apple.lsd\t/usr/libexec/lsd\n"
        "12\tcom.apple.mobiletimerd\t/usr/libexec/mobiletimerd\n");
    // Synthetic 24C69 pending list at a slid guest address. Spawn can run
    // on another dispatch queue long before launchd flushes its console.
    constexpr std::array<uint8_t, 16> uuid{0xed, 0x03, 0xd2, 0x31, 0xc4, 0x7d, 0x3f, 0x71,
                                            0xbe, 0xc8, 0xd9, 0xa7, 0xd8, 0xa6, 0xe2, 0xbc};
    constexpr uint64_t base = 0x123450000, head = base + 0x86130;
    constexpr uint64_t first = head + 0x100, second = head + 0x800;
    std::array<uint8_t, 4096> data{};
    auto put = [&](uint64_t address, auto value) {
        std::memcpy(data.data() + (address - head), &value, sizeof value);
    };
    auto name = [&](uint64_t job, const char* label) {
        std::memcpy(data.data() + (job - head) + 0x5a0, label, std::strlen(label) + 1);
    };
    unsigned reads = 0;
    auto read = [&](uint64_t address, void* out, size_t n) {
        ++reads;
        if (address < head || n > data.size() || address - head > data.size() - n) return false;
        std::memcpy(out, data.data() + (address - head), n);
        return true;
    };
    put(head, first);
    put(first + 0x18, second);
    put(first + 0x20, head);
    put(first + 0x4ac, 4u);
    name(first, "com.apple.mobiletimerd");
    put(second + 0x20, first + 0x18);
    name(second, "com.apple.client");
    LaunchdActivations source(uuid, base);
    ServicePolicy policy(input, source);
    using Args = std::vector<std::string>;
    const auto proxy = "/usr/libexec/xpcproxy";
    const Args a{proxy, "com.apple.client"};
    unsigned polls = 0;
    bool queued = true;
    auto pending = [&] { ++polls; return queued; };
    if (!policy.supportsActivations() ||
        !policy.check(proxy, Args{proxy, "com.apple.disabled"}, {}, read, pending).removed ||
        !policy.check("/usr/libexec/removed", {}, {}, read, pending).removed ||
        !policy.check(proxy, {}, Args{"XPC_SERVICE_NAME=com.apple.disabled2"}, read, pending).removed ||
        !policy.check("/usr/libexec/shared", {}, {}, read, pending).label.empty() ||
        policy.check("/usr/libexec/lsd", {}, {}, read, pending).deferred || reads || polls) return false;
    auto client = [&](unsigned flags, bool unresolved = false, bool demand = false) {
        auto decision = policy.check(proxy, a, {}, read, pending);
        return decision.label == a[1] && !decision.removed && decision.deferred == flags &&
               decision.unresolved == unresolved && decision.demand == demand;
    };
    queued = false;
    for (uint32_t reason = 0; reason <= 17; ++reason) {
        put(second + 0x4ac, reason);
        if (!client(reason == 4 ? 2 : reason == 6 ? 4 : reason == 8 ? 8 : 0,
                    !reason || reason == 17)) return false;
    }
    if (polls != 3) return false;
    // An event retry after a synchronous XPC request must let the service
    // check in. No exception is cached for the next undemanded activation.
    for (uint32_t reason : {4u, 6u, 8u}) {
        put(second + 0x4ac, reason);
        queued = true;
        if (!client(0, false, true)) return false;
        queued = false;
    }
    put(second + 0x4ac, 8u);
    if (!client(8) || policy.check("/usr/libexec/mobiletimerd", {}, {}, read, pending).deferred) return false;
    put(second + 0x4ac, 1u); // New Mach request for the same service.
    if (!client(0)) return false;
    name(first, "com.apple.client");
    if (!client(0, true)) return false; // Ambiguous domain.
    put(first + 0x4a8, 41u);
    if (!client(0)) return false; // Completed dispatch awaiting removal.
    name(second, "com.apple.client2");
    put(second + 0x4ac, 8u);
    if (!client(0, true)) return false;
    name(second, "com.apple.client");
    if (!client(8)) return false;
    for (uint64_t next : std::array<uint64_t, 3>{first, head + data.size(), UINT64_MAX - 7}) {
        put(second + 0x18, next);
        if (!client(0, true)) return false;
    }
    put(second + 0x18, uint64_t(0));
    put(second + 0x20, head);
    if (!client(0, true)) return false;
    reads = 0;
    auto different = uuid;
    different.back() ^= 1;
    std::istringstream original(input.str());
    ServicePolicy other(original, {different, base});
    if (other.supportsActivations() || !other.check(proxy, a, {}, read, pending).unresolved ||
        !other.check("/usr/libexec/removed", {}, {}, read, pending).removed || reads) return false;
    // Once the dictionary has been projected, do not cancel a legitimate
    // request on a stale activation reason. Disabled jobs remain guarded.
    std::istringstream projected("iNT-iPhone-2\n8\tcom.apple.client\t\n1\tcom.apple.disabled\t\n"
                                 "@registration\t1\n8\tcom.apple.client\t/System/Library/LaunchDaemons/client.plist\n");
    ServicePolicy applied(projected, source);
    if (applied.rules().size() != 1) return false;
    applied.registrationComplete();
    if (!applied.rules().empty() || applied.check(proxy, a, {}, read, pending).deferred ||
        !applied.check(proxy, Args{proxy, "com.apple.disabled"}, {}, read, pending).removed || reads) return false;
    for (auto bad : {"", "iNT-iPhone-1\n", "iNT-iPhone-1\n1\tfoo\t\n0\tfoo\t\n",
                     "iNT-iPhone-1\n3\tbad\t\n", "iNT-iPhone-1\n0\tbad path\t\n"}) {
        std::istringstream invalid(bad);
        try { ServicePolicy unexpected(invalid, source); return false; }
        catch (const std::runtime_error&) {}
    }
    return true;
}

static bool checkIdleExit() {
    using namespace iuwp;
    using namespace iuwp::system_process;
    using namespace proc_dirty;
    constexpr auto small = 13ull << 29, large = small + 1;
    const auto normal = IdleExitPolicy::select(90000, 14999, 81, large);
    const auto hidden = IdleExitPolicy::select(90000, 15000, 66, large);
    const auto low = IdleExitPolicy::select(60000, 0, 61, small);
    const auto lowHidden = IdleExitPolicy::select(60000, 15000, 51, small);
    if (IdleExitPolicy::select(59999, 0, 170, large, 1, 60).budget ||
        IdleExitPolicy::select(60000, 0, 170, large, 5).budget != 16 ||
        IdleExitPolicy::select(60000, 0, 141, large, 27, 45).budget != 4 ||
        IdleExitPolicy::select(60000, 0, 140, large, 27, 45).pressure ||
        IdleExitPolicy::select(60000, 30000, 76, small, 34, 20).budget != 6 ||
        IdleExitPolicy::select(60000, 29999, 76, small, 34, 20).pressure) return false;
    if (normal.minimumMs != 120000 || normal.budget != 2 || hidden.minimumMs != 30000 ||
        hidden.budget != 3 || low.minimumMs != 45000 || low.budget != 4 ||
        lowHidden.minimumMs != 20000 || lowHidden.budget != 4 ||
        IdleExitPolicy::select(89999, 15000, 200, large).budget ||
        IdleExitPolicy::select(59999, 15000, 200, small).budget ||
        IdleExitPolicy::select(90000, 0, 80, large).budget ||
        IdleExitPolicy::select(90000, 15000, 65, large).budget ||
        IdleExitPolicy::select(60000, 15000, 50, small).budget) return false;
    constexpr auto path = "/usr/libexec/example";
    if (!idleExitDaemon(path, 0) || !idleExitDaemon(path, 0x10) ||
        idleExitDaemon(path, 0x20) || idleExitDaemon(path, 0x30)) return false;
    for (auto core : {"/usr/libexec/lsd", "/usr/libexec/profiled", "/System/Library/Foo/budd",
                      "/System/Library/Foo.app/Foo", "/System/Library/Foo.appex/Foo",
                      "/Applications/Setup.app/Setup", "/usr/libexec/xpcproxy", "/tmp/example"})
        if (idleExitDaemon(core, 0)) return false;
    BootWorkers workers;
    if (!workers.publish(8, GetCurrentProcessId())) return false;
    auto* slot = workers.idleSlot(8);
    if (!slot) return false;
    constexpr uint32_t flags = tracked | allowsIdleExit;
    slot->begin(path, 1000);
    slot->noteDemand(1500);
    if (slot->clean || !slot->recentDemand(1499, 10000) || !slot->recentDemand(11499, 10000) ||
        slot->recentDemand(11500, 10000)) return false;
    slot->transition(flags, 1600);
    if (!slot->grant(1600, 12000)) return false;
    slot->noteDemand(12001);
    if (slot->accept(12002, 8, flags, false) || slot->clean != 1600) return false;
    slot->begin(path, 1000);
    if (slot->recentDemand(12003, 10000)) return false;
    slot->restartGrace(8, 2000);
    if (slot->candidate(300000, normal, flags)) return false;
    slot->transition(flags, 10000);
    if (slot->candidate(129999, normal, flags) || slot->candidate(130000, normal, flags) != 10000 ||
        slot->candidate(130000, normal, tracked) || slot->candidate(130000, normal, flags | dirty))
        return false;
    for (auto policy : {defer, deferAlways}) {
        auto deferred = flags | (policy << policyShift);
        if (slot->candidate(249999, normal, deferred) ||
            slot->candidate(250000, normal, deferred) != 10000) return false;
    }
    if (!slot->grant(10000, 130000)) return false;
    slot->transition(flags | dirty, 130001);
    if (slot->accept(130002, 8, flags, false) || slot->grant(10000, 130002)) return false;
    slot->transition(flags, 130010);
    if (!slot->grant(130010, 260000) || slot->accept(262000, 8, flags, false) ||
        !slot->grant(130010, 270000) || slot->accept(270001, 8, flags, true)) return false;
    if (slot->update(8, IdleExitSlot::assertion, 60, 275000) ||
        !slot->update(8, IdleExitSlot::managed, IdleExitSlot::managed, 276000) ||
        !slot->grant(130010, 280000) || !slot->update(8, IdleExitSlot::assertion, 60, 280001) ||
        !slot->update(8, IdleExitSlot::assertion, 0, 280002) ||
        slot->accept(280003, 8, flags, false) || slot->candidate(400001, normal, flags) ||
        slot->candidate(400002, normal, flags) != 280002) return false;
    if (!slot->update(8, IdleExitSlot::elevated, IdleExitSlot::elevated, 400003) ||
        !workers.protectedRole(*slot, 8) || !slot->update(8, IdleExitSlot::elevated, 0, 400004) ||
        slot->candidate(520003, normal, flags) || slot->candidate(520004, normal, flags) != 400004 ||
        workers.role(8, 1).error || !workers.protectedRole(*slot, 8) || workers.role(8, 0).error ||
        workers.protectedRole(*slot, 8)) return false;
    slot->transition(flags, 130010);
    if (!slot->grant(130010, 290000) || !slot->accept(290001, 8, flags, false) ||
        slot->accept(290002, 8, flags, false) || slot->update(8, IdleExitSlot::assertion, 40, 290002)) return false;
    IdleExitHistory history;
    history.record(slot->image, slot->accepted);
    if (!history.eligible(slot->image, 1000) || !history.eligible(slot->image, 590001) ||
        history.eligible(slot->image, 590000) || history.eligible(slot->image, 900000)) return false;
    workers.retire(8);
    if (!workers.publish(9, GetCurrentProcessId()) || slot != workers.idleSlot(9) ||
        slot->update(8, IdleExitSlot::managed, IdleExitSlot::managed, 300000) || slot->accepted || slot->clean ||
        slot->image || slot->granted || slot->request || workers.protectedRole(*slot, 9)) return false;
    return true;
}

static bool checkChildLookup() {
    using namespace iuwp::system_process;
    for (const auto& app : iuwp::codesign::removableApplications) {
        QueryIdentity current{};
        current.auditVersion = 343;
        current.info.pid = 186;
        current.info.parentPid = 1;
        current.info.credentials.uid = current.info.credentials.gid = 501;
        current.flags = iuwp::codesign::bootStatusSigned | iuwp::codesign::bootStatusPlatform |
                        iuwp::codesign::bootStatusValid;
        current.cdHash = app.hash;
        current.image = ProcessImage::from({}, app.executable);
        if (!foregroundReplacement(current, 186, 343) || foregroundReplacement(current, 186, 342) ||
            foregroundReplacement(current, 187, 343)) return false;
        current.cdHash[0] ^= 1;
        if (foregroundReplacement(current, 186, 343)) return false;
        current.cdHash = app.hash;
        current.info.credentials.uid = 0;
        if (foregroundReplacement(current, 186, 343)) return false;
        current.info.credentials.uid = 501;
        current.image.name[0] = 0;
        if (foregroundReplacement(current, 186, 343)) return false;
    }
    std::vector<Child> records;
    records.reserve(BootWorkers::capacity);
    auto matches = [&](uint32_t pid) {
        auto it = std::ranges::find(records, pid, &Child::pid);
        auto* expected = it == records.end() ? nullptr : &*it;
        const auto& view = records;
        static_assert(std::is_same_v<decltype(childByPid(std::span(view), pid)), const Child*>);
        static_assert(std::is_same_v<decltype(childByPid(std::span(records), pid)), Child*>);
        return childByPid(std::span(records), pid) == expected && childByPid(std::span(view), pid) == expected;
    };
    auto check = [&] {
        for (uint32_t pid = 0; pid <= 3u * BootWorkers::capacity; ++pid)
            if (!matches(pid)) return false;
        constexpr uint32_t last = INT32_MAX;
        return matches(last - 2) && matches(last - 1) && matches(last) &&
               matches(last + 1u) && matches(UINT32_MAX);
    };
    if (!check()) return false;
    // Interleaved parents and failed creations leave holes in the sequence.
    for (uint32_t i = 0; i < BootWorkers::capacity - 1; ++i)
        records.emplace_back().pid = 2 + 3 * i;
    if (!check()) return false;
    records.erase(records.begin() + records.size() / 2);
    if (!check()) return false;
    records.erase(records.begin());
    if (!check()) return false;
    records.pop_back();
    records.emplace_back().pid = INT32_MAX - 1;
    records.emplace_back().pid = INT32_MAX;
    // Exec updates the audit generation without changing the table key.
    auto& edge = records.back();
    edge.auditVersion = 7;
    if (!check() || childByPid(std::span(records), edge.pid) != &edge || edge.auditVersion != 7) return false;
    records.clear();
    return check();
}

static bool checkChildWatches(HANDLE exited) {
    using namespace iuwp::system_process;
    std::vector<Child> records(MAXIMUM_WAIT_OBJECTS + 1);
    ChildWatches watches;
    watches.reserve(records.size());
    std::array<HANDLE, MAXIMUM_WAIT_OBJECTS> slots{};
    bool overflow = true;
    if (!watches.allRunning() || !watches.criticalRunning() || watches.awaitingCriticalExit() ||
        watches.collectLive(slots, overflow) || overflow) return false;
    for (auto& child : records) {
        child.process.reset(OpenProcess(SYNCHRONIZE, FALSE, GetCurrentProcessId()));
        if (!child.process) return false;
        child.crashBehavior = 0;
    }
    auto& tail = records.back();
    tail.process = duplicate(exited);
    if (!tail.process) return false;
    tail.crashBehavior = iuwp::spawn_abi::panicOnCrash;
    for (auto& child : records) watches.add(child);
    // A zombie just beyond a full wait set must be seen by wait4, but
    // must not count as an extra live process for the idle timer.
    if (watches.allRunning() || watches.criticalRunning() || watches.awaitingCriticalExit() ||
        watches.collectLive(slots, overflow) != slots.size() || overflow) return false;
    auto withMessage = std::span(slots).first(slots.size() - 1);
    if (watches.collectLive(withMessage, overflow) != withMessage.size() || !overflow) return false;
    watches.remove(tail);
    records.pop_back();
    if (!watches.allRunning() || !watches.criticalRunning() || watches.awaitingCriticalExit()) return false;

    // Reaping moves Child objects. Their process handles and the relative
    // order of all surviving watches must remain stable.
    watches.clear();
    records.front().process = duplicate(exited);
    if (!records.front().process) return false;
    records[1].crashBehavior = iuwp::spawn_abi::panicOnCrash;
    records.back().crashBehavior = iuwp::spawn_abi::panicOnNonzeroExit;
    for (const auto& child : records) watches.add(child);
    if (watches.allRunning() || !watches.criticalRunning() || !watches.awaitingCriticalExit() ||
        watches.collectLive(withMessage, overflow) != withMessage.size() || overflow) return false;
    watches.remove(records.front());
    records.erase(records.begin());
    if (!watches.allRunning() || !watches.awaitingCriticalExit()) return false;
    for (size_t i = 0; i < records.size(); ++i)
        if (slots[i] != records[i].process.get()) return false;
    watches.remove(records.front());
    if (!watches.awaitingCriticalExit()) return false;
    watches.remove(records.back());
    return !watches.awaitingCriticalExit() && watches.criticalRunning();
}

// Two lookups for one guest process must remain bound to the same
// Windows process object even when launchd reaps and reuses the slot.
static bool checkBootWorkers() {
    if (!checkChildLookup()) return false;
    using namespace iuwp::system_process;
    static_assert(BootWorkers::capacity > MAXIMUM_WAIT_OBJECTS);
    BootWorkers full;
    for (uint32_t i = 0; i < BootWorkers::capacity; ++i)
        if (!full.publish(i + 2, GetCurrentProcessId())) return false;
    if (full.publish(999, GetCurrentProcessId())) return false;
    full.retire(BootWorkers::capacity + 1);
    if (!full.publish(999, GetCurrentProcessId()) || !full.open(999)) return false;
    // Reuse holes in publication order without disturbing adjacent workers
    // or inheriting the previous occupant's suspension count or role.
    for (uint32_t pid : {2u, 97u, 192u}) {
        auto count = full.suspendCounter(pid);
        if (!count || full.role(pid, iuwp::spawn_abi::uiFocal).error) return false;
        std::atomic_ref(*count).store(3);
        full.retire(pid);
        if (!full.publish(pid + 1000, GetCurrentProcessId())) return false;
        full.retire(pid);
        auto role = full.role(pid + 1000);
        if (full.suspendCounter(pid) || full.suspendCounter(pid + 1000) != count ||
            std::atomic_ref(*count).load() || role.error || role.value ||
            !full.open(pid + 1) || full.publish(2000, GetCurrentProcessId())) return false;
    }
    BootWorkers workers;
    if (workers.open(1) || workers.open(16) || workers.publish(1, GetCurrentProcessId())) return false;

    std::wstring path(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size >= path.size()) return false;
    path.resize(size);
    std::wstring command = L"\"" + path + L"\" --exit-watch-worker";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &info))
        return false;
    Child record{};
    record.process.reset(info.hProcess);
    auto& child = record.process;
    Handle thread(info.hThread);
    record.unique = {{1}, 123, 99, 4, 1, {}};
    QueryIdentity identity{};
    identity.auditVersion = 4;
    identity.info = shortInfo(16, 1, 16, 16, "/usr/libexec/xpcproxy", {});
    identity.image = ProcessImage::from({1}, "/usr/libexec/xpcproxy");
    iuwp::ProcShortInfo brief{};
    iuwp::ProcBsdWithUniqueInfo before{}, after{};
    auto checkExec = [&] {
        if (record.describe(identity, false, brief, &before).error ||
            before.bsd.pid != 16 || before.bsd.parentPid != 1 || before.bsd.status != 2 ||
            before.unique.version != 4 || before.unique.uuid[0] != 1 || !before.bsd.startSeconds) return false;
        auto updates = std::make_unique<IdentityUpdates>();
        updates->publishExec({}, 5, shortInfo(16, 1, 16, 16, "/bin/chronod", {501, 501}),
                             ProcessImage::from({2}, "/bin/chronod"));
        return updates->read(identity, SigningQuery::status).value == 1 &&
               !record.describe(identity, true, brief, &after).error &&
               after.bsd.credentials.uid == 501 && std::string_view(after.bsd.name.data()) == "chronod" &&
               after.unique.version == 5 && after.unique.uuid[0] == 2 && after.unique.parent == 99 &&
               after.unique.unique == before.unique.unique && after.bsd.startMicros == before.bsd.startMicros &&
               after.bsd.startSeconds == before.bsd.startSeconds;
    };
    const bool registered = workers.publish(16, info.dwProcessId);
    auto first = workers.open(16), second = workers.open(16);
    DWORD code = 0;
    if (!checkExec() || !registered || !first || !second || GetExitCodeProcess(first.get(), &code) ||
        WaitForSingleObject(second.get(), 0) != WAIT_TIMEOUT || ResumeThread(thread.get()) == DWORD(-1)) {
        TerminateProcess(child.get(), 1);
        return false;
    }
    if (WaitForSingleObject(first.get(), 10000) != WAIT_OBJECT_0 || workers.open(16) ||
        !GetExitCodeProcess(child.get(), &code) || code != 41) return false;
    if (!checkChildWatches(child.get())) return false;
    if (record.describe(identity, false, brief, &after).value != idroid::darwin::ESRCH_ ||
        record.describe(identity, true, brief, &after).error || after.bsd.status != 5 ||
        after.unique.version != 5 || after.unique.unique != before.unique.unique) return false;
    workers.retire(16);
    child.reset();
    if (!workers.publish(17, GetCurrentProcessId()) || workers.open(16)) return false;
    auto replacement = workers.open(17);
    return replacement && WaitForSingleObject(replacement.get(), 0) == WAIT_TIMEOUT &&
           WaitForSingleObject(second.get(), 0) == WAIT_OBJECT_0;
}

static bool checkFileSandboxEntitlements(const auto& makePair, const auto& makeBlob) {
    using namespace iuwp::codesign;
    constexpr std::string_view manager = "com.apple.private.security.container-manager";
    constexpr std::string_view alternate = "com.apple.private.sandbox.container-manager";
    constexpr std::string_view noSandbox = "com.apple.private.security.no-sandbox";
    constexpr std::string_view appData = "com.apple.private.security.storage.AppDataContainers";
    constexpr auto ro = "com.apple.security.temporary-exception.files.absolute-path.read-only";
    constexpr auto rw = "com.apple.security.temporary-exception.files.absolute-path.read-write";
    auto rejected = [](const auto& blob) {
        auto grants = fileSandboxEntitlements(blob);
        return !grants.manager && !grants.bypass && grants.read.empty() && grants.write.empty();
    };
    for (auto key : {manager, alternate, noSandbox, appData}) {
        auto grants = fileSandboxEntitlements(makeDerBooleanBlob(key, true));
        if (!grants.bypass || grants.manager != (key == manager || key == alternate) ||
            !rejected(makeDerBooleanBlob(key, false))) return false;
    }
    auto read = makePair(ro, 0x30, {12, 1, '/', 12, 4, '/', 'v', 'a', 'r'});
    auto write = makePair(rw, 0x30, {12, 3, '/', 0xc3, 0xa9});
    auto yes = makePair(manager, 1, {0xff});
    auto blob = makeBlob({read, write, makePair("other", 1, {0xff})});
    auto grants = fileSandboxEntitlements(blob);
    if (grants.manager || grants.bypass || grants.read != std::vector<std::string>{"/", "/var"} ||
        grants.write != std::vector<std::string>{"/\xc3\xa9"}) return false;
    for (size_t i = 0; i < blob.size(); ++i)
        if (!rejected(iuwp::Bytes(blob).first(i))) return false;
    blob[0] ^= 1;
    if (!rejected(blob)) return false;
    // An invalid second field must also discard an earlier privilege.
    for (auto& bad : {yes, makePair(appData, 1, {1}), makePair(noSandbox, 2, {0xff}),
                      makePair(ro, 0x0c, {'/'}), makePair(ro, 0x30, {2, 1, 1}),
                      makePair(ro, 0x30, {12, 2, '/'}), makePair(rw, 0x30, {12, 1, 'x'}),
                      makePair(rw, 0x30, {12, 2, '/', 0}), makePair(rw, 0x30, {12, 2, '/', 0xff})})
        if (!rejected(makeBlob({yes, bad}))) return false;
    return rejected(makeBlob({read, read}));
}

static bool checkBooleanEntitlementsSinglePass() {
    using namespace iuwp::codesign;
    auto pushDer = [](std::vector<uint8_t>& out, uint8_t tag, const std::vector<uint8_t>& payload) {
        out.push_back(tag);
        if (payload.size() < 128) {
            out.push_back(uint8_t(payload.size()));
        } else {
            out.push_back(0x81);
            out.push_back(uint8_t(payload.size()));
        }
        out.insert(out.end(), payload.begin(), payload.end());
    };
    auto makePair = [&](std::string_view key, uint8_t tag, std::initializer_list<uint8_t> val) {
        std::vector<uint8_t> inner, pair;
        pushDer(inner, 0x0c, std::vector<uint8_t>(key.begin(), key.end()));
        pushDer(inner, tag, std::vector<uint8_t>(val));
        pushDer(pair, 0x30, inner);
        return pair;
    };
    auto makeBlob = [&](std::initializer_list<std::vector<uint8_t>> pairs) {
        std::vector<uint8_t> dict, body, wrapped, blob{0xfa, 0xde, 0x71, 0x72, 0, 0, 0, 0};
        for (const auto& p : pairs) dict.insert(dict.end(), p.begin(), p.end());
        pushDer(body, 0x02, {1});
        pushDer(body, 0xb0, dict);
        pushDer(wrapped, 0x70, body);
        blob.insert(blob.end(), wrapped.begin(), wrapped.end());
        const uint32_t total = uint32_t(blob.size());
        blob[4] = uint8_t(total >> 24);
        blob[5] = uint8_t(total >> 16);
        blob[6] = uint8_t(total >> 8);
        blob[7] = uint8_t(total);
        return blob;
    };
    constexpr std::array<std::string_view, 3> names{"a", "b", "c"};
    auto good = makeBlob({makePair("a", 1, {0xff}), makePair("b", 1, {0x00}), makePair("x", 1, {0xff})});
    auto r1 = booleanEntitlementsFromBlob(iuwp::Bytes(good), names);
    if (!r1[0] || r1[1] || r1[2]) return false;
    auto dup = makeBlob({makePair("a", 1, {0xff}), makePair("a", 1, {0xff}), makePair("c", 1, {0xff})});
    auto r2 = booleanEntitlementsFromBlob(iuwp::Bytes(dup), names);
    if (r2[0] || r2[1] || !r2[2]) return false;
    auto nonCanon = makeBlob({makePair("a", 1, {0x01}), makePair("c", 1, {0xff})});
    auto r3 = booleanEntitlementsFromBlob(iuwp::Bytes(nonCanon), names);
    if (r3[0] || r3[1] || !r3[2]) return false;
    auto trunc = good;
    trunc.pop_back();
    auto r4 = booleanEntitlementsFromBlob(iuwp::Bytes(trunc), names);
    if (r4[0] || r4[1] || r4[2]) return false;
    return checkFileSandboxEntitlements(makePair, makeBlob);
}

// Opt-in offline check of real, unmodified 24C69 app images on a prepared volume.
static int verifyWidgetRenderers(std::filesystem::path root) {
    using namespace iuwp;
    root = std::filesystem::canonical(root);
    auto cache = codesign::BootTrust::open(root);
    if (!cache->matchesSystemLaunchProfile()) return 43;
    unsigned verified = 0;
    for (const auto& app : codesign::systemApplications) {
        if (!app.widgetRenderer) continue;
        auto bytes = readImage(root / app.executable.substr(1));
        auto image = parse(bytes, LoadMode::dynamic);
        auto checked = codesign::bootSigning(image, bytes, cache.get(), app.executable, root);
        if (!checked.allowsSystemApplication(app.executable, 1, "", app.identifier) ||
            checked.allowsSystemApplication(app.executable, 2) ||
            checked.allowsSystemApplication(app.executable, 1, "", "com.apple.Preferences") ||
            checked.allowsSystemApplication(std::string(app.executable) + ".old", 1) ||
            checked.allowsSystemService(1)) return 57;
        ++verified;
    }
    return verified == 2 ? 0 : 58;
}

static int verifySystemExtensions(std::filesystem::path root, std::filesystem::path data, bool postersOnly) {
    using namespace iuwp;
    root = std::filesystem::canonical(root);
    data = std::filesystem::canonical(data);
    auto cache = codesign::BootTrust::open(root);
    if (!cache->matchesSystemLaunchProfile()) return 43;
    for (const auto& provider : codesign::systemExtensions) {
        if (postersOnly && (!provider.cryptexBundle.empty() || provider.nonUi)) continue;
        std::string name(provider.executable);
        std::string bundle = provider.cryptexBundle.empty() ? name : std::string(provider.cryptexBundle);
        std::string guest = std::string(codesign::extensionRoot) + bundle + ".appex/" + name;
        if (!codesign::extensionProfile(guest, provider.cryptexBundle.empty() ? "plugin" : provider.identifier) ||
            codesign::extensionProfile(guest, "default") || codesign::extensionProfile(guest, "")) return 56;
        auto bytes = readImage(root / guest.substr(1));
        auto image = parse(bytes, LoadMode::dynamic);
        auto checked = codesign::bootSigning(image, bytes, cache.get(), guest, root);
        if (!provider.cryptexBundle.empty() &&
            (codesign::bootSigning(image, bytes, cache.get()).member ||
             codesign::bootSigning(image, bytes, cache.get(), guest).member ||
             codesign::bootSigning(image, bytes, cache.get(), guest + ".old", root).member)) return 55;
        if (!checked.allowsSystemExtension(guest, 1, provider.identifier) ||
            checked.allowsSystemExtension(guest, 2, provider.identifier) ||
            checked.allowsSystemExtension(guest, 1, "com.apple.Preferences") ||
            checked.allowsSystemExtension(guest + ".old", 1, provider.identifier) ||
            checked.allowsSystemApplication(guest, 1) || checked.allowsSystemService(1)) return 51;
        checked.identity.cdHash[0] ^= 1;
        if (checked.allowsSystemExtension(guest, 1, provider.identifier)) return 52;
        unsigned found = 0;
        for (const auto& entry : std::filesystem::directory_iterator(data / "mobile/Containers/Data/PluginKitPlugin")) {
            if (!entry.is_directory()) continue;
            auto path = std::string(mobile::pluginContainers) + entry.path().filename().string();
            std::vector<std::string> env{"HOME=" + path.substr(8)};
            if (system_process::verifyPluginContainer(data, path, provider.identifier, env).error) continue;
            for (auto inherited : {std::vector<std::string>{}, std::vector<std::string>{"HOME=/var/mobile"},
                                   std::vector<std::string>{"HOME=" + path.substr(8) + "/"}}) {
                if (!system_process::preparePluginHome(inherited, path) ||
                    !system_process::preparePluginHome(inherited, path) || inherited.size() != 1 ||
                    system_process::verifyPluginContainer(data, path, provider.identifier, inherited).error) return 64;
            }
            auto duplicate = env;
            duplicate.push_back("HOME=/private/var/mobile");
            std::vector<std::string> wrong{"HOME=" + path + "/../other"};
            if (system_process::preparePluginHome(duplicate, path) ||
                system_process::preparePluginHome(wrong, path) ||
                system_process::preparePluginHome(env, "/var/mobile")) return 65;
            bool testedSafari = false, testedOther = false;
            for (const auto& app : std::filesystem::directory_iterator(data / "mobile/Containers/Data/Application")) {
                if (!app.is_directory()) continue;
                auto source = std::string(mobile::mobileContainers) + app.path().filename().string();
                if (!mobile::applicationContainer(source)) continue;
                bool safari = !system_process::verifyApplicationContainerMetadata(data, source, "com.apple.mobilesafari").error;
                if (safari ? testedSafari : testedOther) continue;
                (safari ? testedSafari : testedOther) = true;
                std::vector<std::string> inherited{"HOME=" + source.substr(8) + "/", "TMPDIR=" + source + "/tmp/",
                                                   "CFFIXED_USER_HOME=" + source};
                auto hostile = inherited;
                hostile[1] = "TMPDIR=" + source + "/../tmp/";
                if (system_process::preparePluginHome(hostile, path, false, guest, data)) return 66;
                bool allow = safari && !provider.cryptexBundle.empty();
                if (system_process::preparePluginHome(inherited, path, false, guest, data) != allow) return 67;
                if (allow && (inherited != std::vector<std::string>{"HOME=" + path, "TMPDIR=" + path + "/tmp/",
                                                                     "CFFIXED_USER_HOME=" + path} ||
                    system_process::verifyPluginContainer(data, path, provider.identifier, inherited).error)) return 68;
            }
            if (!postersOnly && (!testedSafari || !testedOther)) return 69;
            if (!system_process::verifyPluginContainer(data, path, "com.apple.Preferences", env).error ||
                !system_process::verifyPluginContainer(data, path, provider.identifier, {"HOME=/var/mobile"}).error ||
                !system_process::verifyApplicationContainerMetadata(data, path, provider.identifier).error ||
                !system_process::verifyContainerMetadata(data, path, provider.identifier, {}).error) return 53;
            ++found;
        }
        std::cerr << "Matched " << found << " data containers for " << name << '\n';
        if (found != 1) return 54;
    }
    return 0;
}

static int verifyStagedApps(std::filesystem::path root, std::filesystem::path data, bool registered = false) {
    using namespace iuwp;
    root = std::filesystem::canonical(root);
    data = std::filesystem::canonical(data);
    auto cache = codesign::BootTrust::open(root);
    if (!cache->matchesSystemLaunchProfile()) return 43;
    for (const auto& app : codesign::removableApplications) {
        unsigned found = 0;
        for (const auto& dir : std::filesystem::directory_iterator(data / "containers/Bundle/Application")) {
            if (!std::filesystem::exists(dir.path() / app.executable)) continue;
            std::string guest = std::string(codesign::bundleRoot) + dir.path().filename().string() +
                                "/" + std::string(app.executable);
            std::filesystem::path target;
            if (!system_process::systemExecutable(root, data, guest, false, target).error ||
                system_process::systemExecutable(root, data, guest, true, target).error) return 44;
            // Use the worker's handle-relative lookup for installed images.
            // Deeply nested widgets can exceed Win32 MAX_PATH.
            inbox::Entry program;
            if (!openMountedImage(target, program)) return 44;
            auto bytes = readMountedImage(program);
            auto image = parse(bytes, LoadMode::dynamic);
            auto checked = codesign::bootSigning(image, bytes, cache.get());
            constexpr std::string_view container =
                "/private/var/mobile/Containers/Data/Application/A0123456-1234-ABCD-9876-123456789ABC";
            std::string home(app.requiresContainer ? container : std::string_view{});
            if (registered && app.requiresContainer) {
                unsigned matches = 0;
                for (auto& entry : std::filesystem::directory_iterator(data / "mobile/Containers/Data/Application")) {
                    auto candidate = std::string(mobile::mobileContainers) + entry.path().filename().string();
                    if (!mobile::applicationContainer(candidate) ||
                        system_process::verifyApplicationContainerMetadata(data, candidate, app.identifier).error)
                        continue;
                    if (!system_process::verifyApplicationContainerMetadata(data, candidate, "other").error) return 52;
                    home = candidate;
                    ++matches;
                }
                if (matches != 1) {
                    std::cerr << "Expected one MCM data container for " << app.identifier << ", got " << matches << '\n';
                    return 53;
                }
            }
            Mounts source{};
            source.systemService = true;
            source.systemParent = 1;
            source.signing.serviceProxy = true;
            source.signing.identifier = "com.apple.xpc.proxy";
            source.executableName = "/usr/libexec/xpcproxy";
            Mounts::Exec request{};
            request.proxyApplication = true;
            request.path = guest;
            request.appContainer = home;
            request.appSigningId = app.identifier;
            request.credentials = {501, 501, 4, {501, 250, 286, 299}};
            request.bootstrap = 1;
            if (registered) {
                for (const auto& widget : codesign::widgets) {
                    if (app.identifier != widget.owner) continue;
                    auto id = std::string(codesign::bundleRoot) + dir.path().filename().string() +
                        "/" + std::string(widget.executable);
                    if (!system_process::systemExecutable(root, data, id, false, target).error ||
                        !system_process::systemExecutable(root, data, id, true, target).error ||
                        !system_process::systemExecutable(root, data, id + ".copy", false, target, true).error ||
                        system_process::systemExecutable(root, data, id, false, target, true).error) return 57;
                    inbox::Entry extension;
                    if (!openMountedImage(target, extension)) return 57;
                    FILE_ID_INFO info{};
                    if (!GetFileInformationByHandleEx(extension.handle, FileIdInfo, &info, sizeof info)) return 57;
                    Files loader;
                    auto [device, inode] = loader.remember(info, id);
                    if (!inode || !loader.pathFor(device, inode) || *loader.pathFor(device, inode) != id) return 57;
                    auto file = readMountedImage(extension);
                    auto signedWidget = codesign::bootSigning(parse(file, LoadMode::dynamic), file, cache.get());
                    auto plugin = request;
                    plugin.proxyApplication = false;
                    plugin.proxyWidget = true;
                    plugin.path = id;
                    plugin.appSigningId = widget.identifier;
                    auto permit = [&] { return codesign::allowsProxyTarget(source, plugin, signedWidget); };
                    if (permit() || !codesign::extensionProfile(id, "plugin") ||
                        codesign::extensionProfile(id, "com.apple.WebKit.WebContent")) return 58;
                    unsigned count = 0;
                    for (const auto& entry : std::filesystem::directory_iterator(data / "mobile/Containers/Data/PluginKitPlugin")) {
                        auto path = std::string(mobile::pluginContainers) + entry.path().filename().string();
                        if (system_process::verifyPluginContainer(data, path, widget.identifier, {"HOME=" + path}).error)
                            continue;
                        plugin.appContainer = path;
                        ++count;
                    }
                    if (count != 1 || !permit() || signedWidget.allowsSystemService(1) ||
                        signedWidget.allowsWidget(id, 2, widget.identifier) ||
                        signedWidget.allowsWidget(id, 1, app.identifier)) {
                        std::cerr << "widget " << widget.identifier << " containers=" << count <<
                            " embedded=" << unsigned(signedWidget.embedded) << " id=" << signedWidget.identity.identifier << '\n';
                        return 59;
                    }
                    plugin.proxyApplication = true;
                    if (permit()) return 60;
                    plugin.proxyApplication = false;
                    plugin.credentials.uid = 0;
                    if (permit()) return 61;
                    plugin.credentials.uid = 501;
                    signedWidget.identity.cdHash[0] ^= 1;
                    if (permit()) return 62;
                    signedWidget.identity.cdHash[0] ^= 1;
                    signedWidget.embedded = codesign::EmbeddedLaunchPolicy::unsupported;
                    if (permit()) return 63;
                    std::cout << "Verified installed widget " << widget.identifier << '\n';
                }
            }
            auto allowed = [&] { return codesign::allowsProxyTarget(source, request, checked); };
            if (!allowed()) return 48;
            request.credentials.uid = 0;
            if (allowed()) return 49;
            request.credentials.uid = 501;
            source.signing.serviceProxy = false;
            if (allowed()) return 50;
            source.signing.serviceProxy = true;
            request.bootstrap = 0;
            if (allowed()) return 51;
            if (!checked.allowsSystemApplication(guest, 1, home, app.identifier) ||
                checked.allowsSystemApplication(guest, 2, home, app.identifier) ||
                checked.allowsSystemApplication(guest, 1, home, "other") ||
                checked.allowsSystemApplication(guest, 1, home.empty() ? container : std::string_view{}, app.identifier))
                return 45;
            checked.member->constraintCategory = 14;
            if (checked.allowsSystemApplication(guest, 1, home, app.identifier)) return 46;
            std::cout << "Verified staged app " << app.identifier << '\n';
            ++found;
        }
        if (found != 1) return 47;
    }
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    if (!checkSystemMetalCapabilities()) return 52;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--exit-watch-worker") return 41;
    if (!checkIdleExit()) return 69;
    if (!checkServicePolicy()) return 70;
    if (!checkBootWorkers()) return 26;
    if (!checkSelfConstraint()) return 11;
    if (!checkPeerImage()) return 12;
    if (!checkPreferenceWrite()) return 40;
    if (!checkBootOwners() || !checkBootSemaphores()) return 41;
    if (!checkPersonas() || !checkPersonaPublication()) return 13;
    if (!checkPeerRequirement()) return 14;
    if (!checkFixedProxyRoles() || !checkDataMigratorProxy()) return 15;
    if (!checkEmptyMarkers()) return 16;
    if (!checkBootPanel() || !checkPanelWake()) return 17;
    if (!checkPanelPointers()) return 18;
    if (!checkPanelTestInput()) return 27;
    if (!checkInheritedServiceIdentity()) return 19;
    if (!checkServiceJetsam()) return 20;
    if (!checkPanelButton()) return 21;
    if (!checkSpawnPolicyLayout()) return 22;
    if (!checkSystemApplications()) return 23;
    if (!checkBackgroundLaunches()) return 71;
    if (!checkTccSandbox()) return 42;
    if (!checkApplicationContainer()) return 24;
    if (!checkApplicationContainerMetadataVerification()) return 28;
    if (!checkApplicationConstraint()) return 25;
    if (!checkBooleanEntitlementsSinglePass()) return 29;
    if (iuwp::system_process::BootSession::create().uuid ==
        iuwp::system_process::BootSession::create().uuid) return 13;
    if (!checkPlaintextLibrary()) {
        std::cerr << "Plaintext framework signature checks failed\n";
        return 21;
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"--widget-renderers")
        return verifyWidgetRenderers(argv[2]);
    if (argc == 3 && std::wstring_view(argv[1]) == L"--spotlight") {
        using namespace iuwp;
        auto root = std::filesystem::canonical(argv[2]);
        auto cache = codesign::BootTrust::open(root);
        auto path = codesign::spotlightPath;
        auto bytes = readImage(root / path.substr(1));
        auto checked = codesign::bootSigning(parse(bytes, LoadMode::dynamic), bytes, cache.get(), path, root);
        return cache->matchesSystemLaunchProfile() && checked.allowsSystemApplication(path, 1, "", "") &&
               !checked.allowsSystemService(1) ? 0 : 72;
    }
    if (argc == 4 && (std::wstring_view(argv[1]) == L"--poster-providers" ||
                      std::wstring_view(argv[1]) == L"--system-extensions"))
        return verifySystemExtensions(argv[2], argv[3], std::wstring_view(argv[1]) == L"--poster-providers");
    if (argc == 4 && std::wstring_view(argv[1]) == L"--staged-apps")
        return verifyStagedApps(argv[2], argv[3]);
    if (argc == 4 && std::wstring_view(argv[1]) == L"--registered-apps")
        return verifyStagedApps(argv[2], argv[3], true);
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

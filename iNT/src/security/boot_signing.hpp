// SPDX-License-Identifier: GPL-3.0-or-later
// System Mode identity policy based on the checked firmware path in 87d310d.
#pragma once

#include "../runtime/mounts.hpp"
#include "../runtime/mobile_identity.hpp"
#include "../loader/link.hpp"
#include "boot_policy.hpp"
#include <algorithm>
#include <array>
#include <string_view>

namespace iuwp::codesign {
class BootTrust {
    const std::shared_ptr<void> mapping, view;
    const size_t length;
    const StaticTrustIndex index;
    const bool systemLaunchProfile;
    static constexpr size_t maxBytes = 16 << 20;

    static bool checkSystemLaunchProfile(const void* data, size_t size) {
        // SHA-384 of StaticTrustCache in the iPhone14,7 d27ap 24C69 Erase
        // Install build manifest. AMFI from that build supplies these rules.
        constexpr std::array<uint8_t, 48> expected = {
            0xec, 0xcc, 0x7c, 0x0c, 0xc6, 0x27, 0x81, 0x50, 0x38, 0xc1, 0x0c, 0x09,
            0x5e, 0x14, 0x1e, 0xfc, 0x63, 0x8e, 0x53, 0xa2, 0xf7, 0xd4, 0x7c, 0xb7,
            0x9a, 0x7b, 0xd7, 0x65, 0x7b, 0x47, 0x6d, 0xb0, 0x04, 0xae, 0x6f, 0xcb,
            0x0a, 0xd4, 0xef, 0x95, 0xc9, 0x13, 0x67, 0xf1, 0xcd, 0x55, 0xcd, 0xc1,
        };
        std::array<uint8_t, expected.size()> digest{};
        return BCryptHash(BCRYPT_SHA384_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)),
                          ULONG(size), digest.data(), ULONG(digest.size())) >= 0 && digest == expected;
    }

    BootTrust(std::shared_ptr<void> handle, std::shared_ptr<void> mapped, size_t size, StaticTrustIndex parsed)
        : mapping(std::move(handle)), view(std::move(mapped)), length(size), index(parsed),
          systemLaunchProfile(checkSystemLaunchProfile(view.get(), length)) {}

public:
    static std::shared_ptr<const BootTrust> adopt(HANDLE handle, size_t length) {
        if (!handle || handle == INVALID_HANDLE_VALUE) throw std::runtime_error("invalid static trust cache mapping");
        std::shared_ptr<void> mapping(handle, CloseHandle);
        if (length < 24 || length > maxBytes) throw std::runtime_error("invalid static trust cache size");
        auto raw = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, length);
        if (!raw) throw std::runtime_error("cannot map static trust cache");
        std::shared_ptr<void> view(raw, UnmapViewOfFile);
        auto cache = StaticTrustIndex::parse({static_cast<const uint8_t*>(view.get()), length});
        if (!cache) throw std::runtime_error("invalid static trust cache");
        return std::shared_ptr<const BootTrust>(new BootTrust(std::move(mapping), std::move(view), length, *cache));
    }

    static std::shared_ptr<const BootTrust> open(const fs::path& root) {
        auto path = root / "StaticTrustCache";
        if (!fs::exists(path)) return {};
        inbox::Entry input;
        LARGE_INTEGER length{};
        if (!openMountedImage(path, input) || !GetFileSizeEx(input.handle, &length) ||
            length.QuadPart < 24 || uint64_t(length.QuadPart) > maxBytes)
            throw std::runtime_error("invalid static trust cache");
        return adopt(CreateFileMappingW(input.handle, nullptr, PAGE_READONLY, 0, 0, nullptr), size_t(length.QuadPart));
    }

    bool matchesSystemLaunchProfile() const { return systemLaunchProfile; }

    HANDLE handle() const { return mapping.get(); }
    size_t size() const { return length; }

    std::optional<StaticTrustEntry> member(const CdHash& cdhash) const {
        auto entry = index.find(cdhash);
        return entry && entry->hashType == 2 ? entry : std::nullopt;
    }
};

inline constexpr uint32_t bootStatusValid = 0x1, bootStatusAdHoc = 0x2,
    bootStatusPlatform = 0x04000000, bootStatusSigned = 0x20000000;

enum class EmbeddedLaunchPolicy { none, kernelParent, systemServiceFromInit, unsupported, initParent };

// Setup and Preferences (24C69) have a signed application-identifier matching
// the CodeDirectory and declare no-sandbox (plus system-container / no-container).
// MobilePhone (24C69) declares container-required=true and system-application=true
// without no-sandbox or system-container; it requires a non-empty UUID data
// container matching MCMMetadataIdentifier and MCMMetadataContentClass=2 plus a
// matching non-empty AMFI signing-identifier. App groups and private storage
// grants (CallHistory, MessagesMetaData, Photos, Voicemail) remain tracked as
// follow-up in docs/phase5a-apps-inventory.md.
// Spotlight instead declares no-container and runs as a hidden scene.
struct SystemApplication {
    std::string_view executable, identifier;
    CdHash hash;
    bool requiresContainer = false;
    uint8_t category = 14;
    bool widgetRenderer = false;
};
inline constexpr std::string_view widgetRendererEntitlement = "com.apple.chrono.widgetRenderer";
inline constexpr std::string_view containerRequiredEntitlement = "com.apple.private.security.container-required";
inline constexpr std::string_view noContainerEntitlement = "com.apple.private.security.no-container";
inline constexpr std::string_view spotlightPath = "/Applications/Spotlight.app/Spotlight";
inline constexpr SystemApplication systemApplications[] = {
    {spotlightPath, "com.apple.Spotlight",
     {0x9a,0xfd,0x6a,0xc1,0xce,0x9d,0xfd,0x46,0x03,0xb1,0x27,0x35,0xa6,0x07,0x3e,0xa4,0xc3,0xa1,0x87,0x85}},
    {"/Applications/Setup.app/Setup", "com.apple.purplebuddy",
     {0x02,0xfc,0xcc,0xa0,0x7c,0x14,0x2a,0x27,0x58,0x4d,0xf3,0x21,0x12,0x55,0x8b,0x05,0x29,0x0b,0x25,0x51}, false},
    {"/Applications/Preferences.app/Preferences", "com.apple.Preferences",
     {0xe5,0xb6,0xdf,0x2b,0x04,0xac,0x25,0xec,0xcf,0x87,0x40,0xbf,0x0f,0xea,0xe6,0x16,0x37,0x7d,0x3e,0xb8}, false},
    {"/Applications/MobilePhone.app/MobilePhone", "com.apple.mobilephone",
     {0x98,0x6b,0x05,0x1b,0x1a,0x98,0x3c,0x4e,0x56,0x99,0xe8,0x0e,0x82,0xc1,0x28,0x08,0x35,0xba,0x01,0x6a}, true},
    // D27AP 24C69 hidden scene hosts have no explicit container-required entitlement.
    {"/Applications/WidgetRenderer_Default.app/WidgetRenderer_Default", "com.apple.chrono.WidgetRenderer-Default",
     {0xa5,0x7f,0x37,0x4d,0x16,0x7e,0x25,0x00,0x3c,0x0c,0xaa,0x61,0xc0,0x46,0x71,0xae,0x4b,0x35,0x18,0x00}, false, 14, true},
    {"/Applications/WidgetRenderer_Snapshots.app/WidgetRenderer_Snapshots", "com.apple.chrono.WidgetRenderer-Snapshots",
     {0x84,0xeb,0x6d,0xb9,0x28,0xea,0x0f,0x8a,0xb6,0x2a,0x4a,0x3c,0xf2,0x80,0xff,0xfb,0x00,0x4a,0xff,0xd1}, false, 14, true},
};

// Category 16 applications live in a class-1 bundle container. Their class-2
// private data container, if required, is a separate identity.
inline constexpr std::string_view bundleRoot = "/private/var/containers/Bundle/Application/";
inline constexpr SystemApplication removableApplications[] = {
    {"MobileSafari.app/MobileSafari", "com.apple.mobilesafari",
     {0x94,0x48,0xb1,0x5e,0x1b,0xdf,0x9f,0x15,0x8f,0x82,0x12,0x8d,0xaa,0x88,0x0a,0x3e,0x20,0xa2,0xa1,0xcd}, true, 16},
    {"Photos.app/Photos", "com.apple.mobileslideshow",
     {0x58,0x49,0x8b,0xc5,0x29,0x47,0x12,0xae,0x39,0x0b,0x3f,0x60,0x07,0xde,0xaa,0x4b,0x3e,0x83,0x6a,0xaf}, false, 16},
    {"MobileNotes.app/MobileNotes", "com.apple.mobilenotes",
     {0x5a,0xfb,0xcc,0x5f,0xa9,0x36,0xe7,0x6e,0xc8,0x7d,0x71,0xf7,0x95,0x14,0xb5,0xfd,0xf3,0x2f,0x42,0x5c}, true, 16},
    {"AppleTV.app/AppleTV", "com.apple.tv",
     {0x1b,0x82,0x3d,0x23,0xed,0x4b,0x91,0x4b,0xd1,0x14,0x74,0x53,0xa0,0x4d,0xc8,0x75,0x4d,0x4b,0x20,0x52}, true, 16},
    {"Books.app/Books", "com.apple.iBooks",
     {0x9f,0xaf,0x3d,0xce,0xed,0x5e,0x65,0x66,0xae,0xb2,0xd9,0x69,0x00,0xde,0xe7,0xde,0x11,0x69,0x75,0x5f}, true, 16},
    {"Calculator.app/Calculator", "com.apple.calculator",
     {0x2b,0x1c,0xc6,0x00,0xec,0x20,0xd6,0x21,0x98,0xfc,0xe6,0x92,0x9e,0xfe,0x9a,0xca,0xa3,0xfa,0xe0,0xe8}, true, 16},
    {"Camera.app/Camera", "com.apple.camera",
     {0xa2,0x98,0x88,0x05,0xaa,0x93,0x5b,0xb4,0xff,0x97,0x28,0xaa,0xdf,0xd8,0x5e,0x43,0x41,0xcc,0xf3,0x75}, false, 16},
    {"Compass.app/Compass", "com.apple.compass",
     {0xcf,0x9b,0xa8,0x70,0x1c,0x0c,0x16,0x2c,0x8a,0x3b,0x42,0xb8,0x55,0x06,0xad,0x79,0x06,0xec,0x5d,0x3a}, true, 16},
    {"Contacts.app/Contacts", "com.apple.MobileAddressBook",
     {0x87,0xf4,0x4e,0x2e,0xb0,0x6d,0xdd,0xf0,0x75,0x61,0xcc,0x37,0x3a,0x65,0x0d,0x26,0x91,0xe4,0xd2,0xd5}, true, 16},
    {"FaceTime.app/FaceTime", "com.apple.facetime",
     {0x98,0x00,0xcb,0x7d,0xf9,0x35,0xca,0xa2,0xd9,0xb5,0xda,0xc4,0xe7,0x97,0x59,0x03,0xd8,0x84,0xc8,0x39}, true, 16},
    {"Fitness.app/Fitness", "com.apple.Fitness",
     {0x84,0x5e,0x24,0xe2,0x92,0x9b,0xf6,0x4f,0xdc,0x17,0xae,0x69,0x05,0xe5,0xd7,0xa9,0xaa,0xb5,0x21,0xca}, true, 16},
    {"Games.app/Games", "com.apple.games",
     {0x1e,0xf3,0x1d,0x42,0xdb,0xec,0x10,0x09,0x9b,0xdd,0xfe,0x83,0x99,0x21,0xb8,0x94,0x68,0x81,0x00,0xbc}, true, 16},
    {"Health.app/Health", "com.apple.Health",
     {0x7d,0x6f,0x48,0xf8,0xfe,0x84,0xa9,0x41,0x3f,0x2f,0xe3,0xaa,0xb4,0xa4,0xd0,0x26,0x17,0xf8,0x85,0xb8}, true, 16},
    {"Home.app/Home", "com.apple.Home",
     {0x37,0xfa,0x5b,0xba,0x51,0xc5,0x62,0xb0,0x08,0x3e,0x72,0x26,0xcd,0x83,0x20,0xd5,0x32,0x94,0x9c,0x92}, true, 16},
    {"Journal.app/Journal", "com.apple.journal",
     {0x15,0xfb,0x86,0x3d,0x1a,0x56,0x97,0xc5,0x8a,0xce,0x8e,0x8a,0xc0,0x08,0x34,0xfa,0xb1,0xde,0xbc,0x54}, true, 16},
    {"Magnifier.app/Magnifier", "com.apple.Magnifier",
     {0x38,0x9b,0xcf,0x72,0x28,0xe3,0x8a,0x11,0x38,0x58,0x5d,0x16,0x2d,0xe4,0x37,0x21,0x93,0x12,0x91,0xe1}, true, 16},
    {"Maps.app/Maps", "com.apple.Maps",
     {0x1e,0x62,0x2f,0x3d,0x5d,0x26,0xe7,0xba,0xee,0x41,0x9d,0xd1,0x3e,0x38,0x88,0xee,0x73,0x77,0x7b,0x25}, true, 16},
    {"MobileCal.app/MobileCal", "com.apple.mobilecal",
     {0xab,0xe2,0x78,0xc8,0xc0,0x91,0xe4,0xb8,0x48,0x7f,0x65,0xae,0xef,0x81,0xf3,0x32,0x68,0xc6,0x3e,0xec}, true, 16},
    {"MobileMail.app/MobileMail", "com.apple.mobilemail",
     {0xe9,0x0e,0x7d,0x63,0x63,0x1b,0x80,0xa1,0x0a,0x48,0xda,0x82,0x28,0xb1,0xbd,0xf5,0x48,0xb3,0x27,0xfa}, true, 16},
    {"MobileSMS.app/MobileSMS", "com.apple.MobileSMS",
     {0x55,0x13,0x00,0x83,0xc9,0xc7,0x8f,0xcb,0x31,0xad,0xcd,0xff,0xf0,0x29,0x6c,0x72,0x4d,0xec,0xc8,0xc2}, true, 16},
    {"MobileStore.app/MobileStore", "com.apple.MobileStore",
     {0xec,0x53,0x48,0xed,0x1b,0xc7,0xcb,0xef,0xb6,0xa3,0x10,0x22,0x6c,0xeb,0x66,0x4c,0xe0,0x98,0xce,0xb0}, true, 16},
    {"MobileTimer.app/MobileTimer", "com.apple.mobiletimer",
     {0x44,0x57,0x5c,0x91,0x51,0x64,0x3d,0xa9,0x1f,0x5c,0xb4,0x20,0xc3,0xe4,0x6a,0x2c,0x6a,0x34,0x41,0x45}, true, 16},
    {"Music.app/Music", "com.apple.Music",
     {0x95,0x7f,0x67,0x0e,0xd3,0x59,0xcd,0x6b,0xd8,0xa1,0xf1,0xbf,0x23,0x50,0x29,0x43,0xcc,0x38,0xde,0xb7}, true, 16},
    {"News.app/News", "com.apple.news",
     {0x4b,0x94,0x06,0x65,0x76,0x1a,0x21,0x8d,0xac,0x1f,0x34,0x80,0x57,0x99,0x42,0xe7,0x7b,0xa9,0x1b,0x34}, true, 16},
    {"Passbook.app/Passbook", "com.apple.Passbook",
     {0x26,0x69,0x04,0x7a,0xd3,0xa7,0x92,0xc6,0x2c,0x06,0x13,0xd5,0xda,0x69,0x37,0x55,0xf4,0x72,0x8c,0xca}, true, 16},
    {"Passwords.app/Passwords", "com.apple.Passwords",
     {0x48,0x80,0xa3,0x9b,0x54,0xc4,0xf7,0xb0,0x69,0x12,0xb2,0xea,0x7c,0x06,0x09,0x8d,0x1c,0x7a,0xe6,0x23}, true, 16},
    {"Podcasts.app/Podcasts", "com.apple.podcasts",
     {0x9c,0x5e,0xb2,0xef,0x56,0x1d,0x4b,0x74,0x2a,0x71,0xcd,0x1b,0x90,0x83,0x3e,0x6a,0x7d,0x48,0x15,0x52}, true, 16},
    {"Preview.app/Preview", "com.apple.Preview",
     {0xbe,0x17,0x5a,0xe1,0xb0,0x93,0xde,0x22,0xf1,0xb8,0x72,0x43,0x44,0x42,0x72,0x3e,0xb1,0x0e,0xc4,0x8a}, true, 16},
    {"Reminders.app/Reminders", "com.apple.reminders",
     {0xb7,0x15,0x3b,0x36,0xa7,0x88,0xf1,0x11,0x50,0x77,0x97,0xa5,0x73,0x69,0x59,0xa9,0x72,0xf4,0xf8,0x34}, true, 16},
    {"Stocks.app/Stocks", "com.apple.stocks",
     {0xa8,0x4a,0x45,0x2c,0xc8,0xa5,0xfc,0x4a,0xb3,0x57,0x64,0xc0,0x18,0xe2,0x38,0xbd,0x44,0xad,0x3d,0xbb}, true, 16},
    {"Tips.app/Tips", "com.apple.tips",
     {0xed,0xbe,0x46,0x83,0x57,0xaa,0x2f,0xed,0x16,0xf2,0x50,0x79,0xec,0x5c,0xc6,0x9b,0x4f,0xd6,0xff,0x2a}, true, 16},
    {"VoiceMemos.app/VoiceMemos", "com.apple.VoiceMemos",
     {0x9b,0x31,0x26,0xaa,0x57,0x25,0x03,0x61,0x51,0x8d,0x01,0x02,0xa5,0x3d,0x83,0xe1,0xa9,0x57,0x68,0xda}, true, 16},
    {"Weather.app/Weather", "com.apple.weather",
     {0x6b,0xf9,0xcd,0x2c,0x99,0xe3,0x07,0x6d,0xde,0x6d,0xc3,0xa9,0x80,0x6d,0x14,0x38,0xbf,0xed,0x49,0xc1}, true, 16},
};
inline constexpr std::string_view bundleUuid(std::string_view path) {
    if (!path.starts_with(bundleRoot)) return {};
    path.remove_prefix(bundleRoot.size());
    if (path.size() <= 37 || path[36] != '/' || !mobile::containerUuid(path.substr(0, 36))) return {};
    return path.substr(0, 36);
}

inline constexpr const SystemApplication* systemApplication(std::string_view path) {
    for (const auto& app : systemApplications)
        if (path == app.executable) return &app;
    if (!bundleUuid(path).empty()) {
        path.remove_prefix(bundleRoot.size() + 37);
        for (const auto& app : removableApplications)
            if (path == app.executable) return &app;
    }
    return nullptr;
}

// Removable apps have separate identities for the installed bundle, the
// widget's signed image and the widget's private PluginKit data directory.
struct WidgetExtension {
    std::string_view executable, owner, identifier;
    CdHash hash;
    EmbeddedLaunchPolicy parent = EmbeddedLaunchPolicy::none;
};
inline constexpr WidgetExtension widgets[] = {
    {"MobileNotes.app/PlugIns/com.apple.mobilenotes.WidgetExtension.appex/com.apple.mobilenotes.WidgetExtension",
     "com.apple.mobilenotes", "com.apple.mobilenotes.WidgetExtension",
     {0x6e,0x4c,0xf6,0x1c,0xfb,0x7b,0xd3,0xb0,0x0a,0x54,0x08,0x7d,0x0b,0xe8,0x89,0x95,0x34,0x4b,0x1c,0xad}},
    {"Photos.app/PlugIns/PhotosReliveWidget.appex/PhotosReliveWidget",
     "com.apple.mobileslideshow", "com.apple.mobileslideshow.PhotosReliveWidget",
     {0x85,0xee,0xcc,0xc5,0x97,0xce,0x2a,0xfb,0x7c,0x7d,0x30,0x2d,0x90,0x9d,0xa4,0xfc,0x7e,0xab,0x6a,0xe9}},
    {"MobileSafari.app/PlugIns/SafariWidgetExtension.appex/SafariWidgetExtension",
     "com.apple.mobilesafari", "com.apple.mobilesafari.SafariWidgetExtension",
     {0x8f,0xf4,0x19,0xef,0xf6,0xe2,0x94,0xb6,0xc9,0x2d,0x3b,0xa1,0xf6,0xce,0x11,0xc9,0x8f,0x77,0x14,0x40},
     EmbeddedLaunchPolicy::initParent},
    {"AppleTV.app/PlugIns/TVWidgetExtension.appex/TVWidgetExtension",
     "com.apple.tv", "com.apple.tv.TVWidgetExtension",
     {0x8e,0x74,0x92,0x14,0x5c,0x89,0x71,0x83,0xc8,0xae,0xee,0x1c,0x29,0xca,0x86,0xc5,0xdb,0x4c,0x15,0xd7}},
    {"Books.app/PlugIns/BooksWidgetExtension.appex/BooksWidgetExtension",
     "com.apple.iBooks", "com.apple.iBooks.BooksWidget",
     {0x08,0xfe,0xa8,0x8d,0x41,0xa0,0x29,0x0d,0x84,0x79,0x58,0x19,0x28,0x7f,0xfb,0xd7,0xcf,0x23,0x56,0x70}},
    {"Calculator.app/PlugIns/CalculatorWidget.appex/CalculatorWidget",
     "com.apple.calculator", "com.apple.calculator.CalculatorWidget",
     {0x94,0x2e,0x5f,0x27,0x9d,0x1b,0xc4,0xe4,0xb2,0x74,0x72,0x14,0x70,0xf9,0x0e,0xe7,0x13,0xaa,0xb1,0x30}},
    {"Camera.app/PlugIns/LauncherControlExtension.appex/LauncherControlExtension",
     "com.apple.camera", "com.apple.camera.LauncherControlExtension",
     {0x95,0x90,0x94,0xca,0x1f,0x19,0xc0,0x9c,0xcd,0xee,0x0f,0x4b,0x52,0x34,0x40,0x6c,0xdc,0x51,0xe0,0x01}},
    {"Fitness.app/PlugIns/FitnessWidget.appex/FitnessWidget",
     "com.apple.Fitness", "com.apple.Fitness.FitnessWidget",
     {0x24,0x7f,0x43,0x01,0x4d,0x2e,0x4b,0x43,0x78,0x29,0x28,0xf2,0x24,0x6f,0xe7,0xbb,0x3f,0x73,0xe8,0xc9}},
    {"Fitness.app/PlugIns/MirroredWidgetExtension.appex/MirroredWidgetExtension",
     "com.apple.Fitness", "com.apple.Fitness.MirroredWidget",
     {0x8e,0x24,0x84,0x23,0x04,0x35,0x7f,0x85,0xb2,0x79,0xb1,0x99,0x2a,0xc9,0x42,0x29,0x71,0xa2,0x5e,0xd9}},
    {"Health.app/PlugIns/HealthBalanceWidgetExtension.appex/HealthBalanceWidgetExtension",
     "com.apple.Health", "com.apple.Health.HealthBalanceWidgetExtension",
     {0x73,0x20,0x4e,0xca,0xc3,0x79,0xee,0x51,0x4f,0xee,0xf7,0xa4,0xf7,0x58,0x74,0x21,0xcc,0xb9,0x41,0xce}},
    {"Health.app/PlugIns/HealthCycleTrackingWidgetExtension.appex/HealthCycleTrackingWidgetExtension",
     "com.apple.Health", "com.apple.Health.HealthCycleTrackingWidgetExtension",
     {0xee,0x02,0x4c,0xeb,0x9d,0xb4,0x6c,0x5e,0x98,0x66,0x3c,0x06,0x3b,0x2b,0x57,0xbe,0x65,0x51,0x14,0xca}},
    {"Health.app/PlugIns/HealthMedicationsWidgetExtension.appex/HealthMedicationsWidgetExtension",
     "com.apple.Health", "com.apple.Health.HealthMedicationsWidgetExtension",
     {0xeb,0xff,0x60,0x2e,0x11,0x27,0x51,0xaf,0xf1,0x79,0xb2,0xf5,0xb1,0xcf,0x63,0x7c,0xcc,0x52,0x4e,0x83}},
    {"Health.app/PlugIns/HealthMentalHealthWidgetExtension.appex/HealthMentalHealthWidgetExtension",
     "com.apple.Health", "com.apple.Health.HealthMentalHealthWidgetExtension",
     {0x94,0x0d,0x6d,0x08,0x66,0x38,0xcf,0x3d,0x1f,0x9c,0xac,0xc9,0xad,0xfd,0xfa,0xe5,0x25,0x12,0xf1,0xdc}},
    {"Home.app/PlugIns/HomeEnergyWidgetsExtension.appex/HomeEnergyWidgetsExtension",
     "com.apple.Home", "com.apple.Home.HomeEnergyWidgets",
     {0x0a,0xca,0xf7,0x73,0x8a,0x14,0xa9,0xb9,0x5e,0xe3,0xa0,0x06,0x5c,0xe1,0x2f,0x4e,0x40,0x79,0xb0,0xdc}},
    {"Home.app/PlugIns/HomeWidget.appex/HomeWidget",
     "com.apple.Home", "com.apple.Home.HomeWidget.Interactive",
     {0x98,0x47,0xe5,0xb2,0x29,0x4f,0x37,0xd7,0x89,0x16,0x41,0x5a,0x16,0x2f,0xfc,0x07,0xb6,0xaa,0xf5,0xe8}},
    {"Home.app/PlugIns/HomeWidgetLockScreen.appex/HomeWidgetLockScreen",
     "com.apple.Home", "com.apple.Home.HomeWidget",
     {0x50,0xfc,0x83,0x82,0xba,0x07,0xf0,0x30,0xf0,0x43,0x66,0x5f,0xb2,0xe2,0x7e,0xbd,0x90,0xcd,0x12,0x1c}},
    {"Journal.app/PlugIns/JournalWidgets.appex/JournalWidgets",
     "com.apple.journal", "com.apple.journal.widgets",
     {0x7f,0x3b,0x2e,0xf2,0x60,0x1f,0x04,0xf2,0xb0,0xd9,0x78,0x5d,0xf4,0xe5,0x14,0xb7,0x0f,0x6a,0x0e,0x7b}},
    {"Journal.app/PlugIns/JournalWidgetsSecure.appex/JournalWidgetsSecure",
     "com.apple.journal", "com.apple.journal.widgets.secure",
     {0xba,0x7b,0x0b,0xf3,0x5b,0xff,0xf6,0x05,0xcf,0xb7,0x79,0x54,0xb2,0xb0,0x18,0x22,0x22,0xa7,0xbe,0x22}},
    {"Magnifier.app/PlugIns/MagnifierWidgetExtension.appex/MagnifierWidgetExtension",
     "com.apple.Magnifier", "com.apple.Magnifier.MagnifierWidgetExtension",
     {0xd3,0x0f,0x26,0xf3,0xb8,0xbc,0x34,0x34,0xd2,0x0b,0x28,0xe1,0xd7,0xe4,0x5a,0x25,0xce,0x58,0x90,0x17}},
    {"Maps.app/PlugIns/GeneralMapsWidget.appex/GeneralMapsWidget",
     "com.apple.Maps", "com.apple.Maps.GeneralMapsWidget",
     {0xe7,0x5a,0xef,0xbd,0xa9,0xb7,0xf7,0x56,0x8a,0x81,0x0b,0x4f,0xf1,0xad,0x11,0xe6,0xdf,0x4f,0x7a,0x46}},
    {"MobileCal.app/PlugIns/CalendarWidgetExtension.appex/CalendarWidgetExtension",
     "com.apple.mobilecal", "com.apple.mobilecal.CalendarWidgetExtension",
     {0x23,0xf1,0x23,0x76,0x0f,0x72,0x83,0xb3,0x30,0x0d,0x07,0xc4,0x78,0x55,0xcb,0x11,0x33,0x76,0x3b,0x21}},
    {"MobileMail.app/PlugIns/MailWidgetExtension.appex/MailWidgetExtension",
     "com.apple.mobilemail", "com.apple.mobilemail.MailWidgetExtension",
     {0xaa,0xd2,0xf7,0xc5,0xd3,0x9c,0xff,0xa4,0x8a,0x70,0x6e,0x5c,0xf0,0x7b,0xb5,0x7b,0x77,0x3c,0xe2,0x7a}},
    {"MobileTimer.app/PlugIns/WorldClockWidget.appex/WorldClockWidget",
     "com.apple.mobiletimer", "com.apple.mobiletimer.WorldClockWidget",
     {0x6a,0x92,0x23,0x1f,0x4d,0x61,0x6b,0xce,0x0f,0x0d,0xe6,0x02,0x4f,0x5f,0x68,0xbe,0xdf,0x83,0x1a,0x3d}},
    {"Music.app/PlugIns/MusicWidgets.appex/MusicWidgets",
     "com.apple.Music", "com.apple.Music.MusicWidgets",
     {0xa7,0x42,0x65,0x2e,0x35,0x0b,0x9a,0xa2,0xbe,0x0b,0x46,0x24,0xd7,0xe5,0x2d,0x70,0xda,0x0d,0xe5,0xe6}},
    {"News.app/PlugIns/NewsTag.appex/NewsTag",
     "com.apple.news", "com.apple.news.tag",
     {0xb1,0xe7,0x00,0x24,0x20,0x69,0x0f,0x2e,0x40,0xea,0xc2,0xc2,0x87,0x2f,0x22,0xaf,0x66,0xb7,0xb6,0x80}},
    {"News.app/PlugIns/NewsToday2.appex/NewsToday2",
     "com.apple.news", "com.apple.news.widget",
     {0x2d,0x72,0x55,0xfa,0x28,0x8b,0x64,0x41,0x22,0x11,0x96,0x93,0xff,0x7a,0x7a,0x29,0x60,0xa7,0xf1,0x52}},
    {"Passbook.app/PlugIns/PassbookLockedWidgetsExtension.appex/PassbookLockedWidgetsExtension",
     "com.apple.Passbook", "com.apple.Passbook.PassbookLockedWidgets",
     {0x36,0xed,0x91,0x33,0xad,0x2f,0x5f,0x20,0x40,0xcc,0x50,0x3e,0x44,0x7a,0xe3,0xb9,0x62,0xa3,0x05,0x45}},
    {"Passbook.app/PlugIns/PassbookWidgetsExtension-iPhone.appex/PassbookWidgetsExtension-iPhone",
     "com.apple.Passbook", "com.apple.Passbook.PassbookWidgets",
     {0xee,0x57,0x26,0xf0,0x2d,0xce,0x70,0xe6,0xa2,0x48,0x94,0x1d,0x7c,0x86,0x7c,0xee,0xef,0xac,0x27,0x08}},
    {"Podcasts.app/PlugIns/PodcastsWidget.appex/PodcastsWidget",
     "com.apple.podcasts", "com.apple.podcasts.widget",
     {0x9f,0x67,0x36,0x9f,0x3c,0x27,0x84,0x14,0x1d,0x5f,0xa4,0x8e,0xab,0x73,0x34,0x61,0x60,0xcd,0x07,0x41}},
    {"Reminders.app/PlugIns/RemindersWidgetExtension.appex/RemindersWidgetExtension",
     "com.apple.reminders", "com.apple.reminders.WidgetExtension",
     {0x83,0x21,0x6a,0x81,0xab,0xd6,0xbd,0xff,0xa8,0xc1,0x6d,0x4b,0x66,0x65,0x6d,0xfa,0x18,0x91,0x43,0xa8}},
    {"Stocks.app/PlugIns/StocksWidget.appex/StocksWidget",
     "com.apple.stocks", "com.apple.stocks.widget",
     {0x36,0x57,0x79,0x5c,0x45,0x6e,0x44,0x13,0xc0,0xdb,0xc8,0x2d,0xac,0x56,0x33,0xf8,0xe4,0xb9,0x02,0x00}},
    {"Tips.app/PlugIns/TipsWidget.appex/TipsWidget",
     "com.apple.tips", "com.apple.tips.TipsSwift",
     {0x3c,0xeb,0xaa,0x06,0x7a,0x41,0xe8,0x96,0x55,0x43,0xb3,0x5f,0x5e,0x68,0x52,0x4c,0xea,0xf1,0x24,0x26}},
    {"VoiceMemos.app/PlugIns/RecordWidgetExtension.appex/RecordWidgetExtension",
     "com.apple.VoiceMemos", "com.apple.VoiceMemos.RecordWidget",
     {0x00,0x14,0xfd,0x46,0x69,0x0e,0x08,0x2f,0x1a,0xa1,0x15,0x49,0xf1,0x53,0x1d,0x7f,0xa6,0xdb,0x4f,0xe4}},
    {"VoiceMemos.app/PlugIns/VoiceMemosSettingsWidgetExtension.appex/VoiceMemosSettingsWidgetExtension",
     "com.apple.VoiceMemos", "com.apple.VoiceMemos.VoiceMemosSettingsWidget",
     {0xee,0x37,0x8c,0xa3,0x31,0x2c,0xe0,0x78,0x63,0x01,0x08,0x51,0x0e,0xeb,0xbf,0xdf,0xf4,0x48,0x98,0x70}},
    {"Weather.app/PlugIns/WeatherWidget.appex/WeatherWidget",
     "com.apple.weather", "com.apple.weather.widget",
     {0x98,0xac,0x11,0x44,0x57,0x90,0x90,0x2a,0x96,0x79,0x73,0x83,0x2a,0xbd,0xa6,0x53,0xd3,0x6e,0x2c,0xb6}},
};
inline constexpr const WidgetExtension* widgetExtension(std::string_view path) {
    if (bundleUuid(path).empty()) return nullptr;
    path.remove_prefix(bundleRoot.size() + 37);
    for (const auto& widget : widgets)
        if (path == widget.executable) return &widget;
    return nullptr;
}

inline bool derBooleanEntitlement(Bytes blob, std::string_view name) {
    if (blob.size() <= 8 || be32(blob.data()) != 0xfade7172u || be32(blob.data() + 4) != blob.size())
        return false;
    auto dictionary = coreEntitlementsDictionary(blob.subspan(8));
    if (!dictionary) return false;
    std::optional<bool> value;
    while (!dictionary->empty()) {
        auto pair = derField(*dictionary, 0x30);
        if (!pair) return false;
        auto key = derField(*pair, 0x0c);
        auto entry = derValue(*pair);
        if (!key || !entry || !pair->empty()) return false;
        if (!derKeyIs(*key, name)) continue;
        if (value || entry->tag != 1 || entry->bytes.size() != 1 ||
            (entry->bytes[0] != 0 && entry->bytes[0] != 0xff)) return false;
        value = entry->bytes[0] != 0;
    }
    return value.value_or(false);
}

// D27AP 24C69 has a built-in profile for the mobile TCC service. Only
// expose the subset implemented by the host to this exact signed image.
inline constexpr std::string_view tccProfile = "com.apple.tccd";
inline constexpr std::string_view tccExecutable =
    "/System/Library/PrivateFrameworks/TCC.framework/Support/tccd";
inline constexpr CdHash tccHash = {
    0x45,0xc1,0xc3,0xa5,0xf4,0x2c,0xec,0x0c,0x1b,0x0c,0x53,0xba,0x21,0x39,0x9f,0x35,0xa3,0x5e,0x9b,0x7c
};
inline bool eligibleForTccProfile(const Mounts& paths) {
    constexpr auto required = bootStatusSigned | bootStatusValid | bootStatusPlatform;
    const auto& identity = paths.signing;
    return paths.systemMode() && paths.systemService && !paths.systemApplication && paths.systemParent == 1 &&
        paths.executableName == tccExecutable && paths.credentials.uid == 501 && paths.credentials.gid == 501 &&
        !identity.serviceProxy && (identity.flags & required) == required &&
        identity.identifier == tccProfile && identity.cdHash == tccHash && !identity.derEntitlementsError &&
        derBooleanEntitlement(identity.derEntitlements, "com.apple.private.security.storage.TCC");
}

// D27AP 24C69 providers on the immutable OS and SystemOS volumes. Match
// the complete path, signed identifier and CDHash, never a job label.
struct SystemExtension {
    std::string_view executable, identifier;
    CdHash hash;
    std::string_view cryptexBundle{};
    bool nonUi = false;
};
inline constexpr std::string_view extensionRoot = "/System/Library/ExtensionKit/Extensions/";
inline constexpr SystemExtension systemExtensions[] = {
    {"ControlCenterControlsExtension", "com.apple.ControlCenter.ControlCenterControlsExtension",
     {0x5e,0xa3,0xce,0x8d,0xf9,0xe2,0xf1,0x05,0xd3,0x3b,0x16,0xe9,0x8c,0x5f,0x3b,0xb6,0xdd,0x1f,0x79,0x31}, {}, true},
    {"ToggleCellularDataModeExtension", "com.apple.coretelephony.ToggleCellularData",
     {0x58,0xc0,0x1d,0x6b,0xa4,0xf6,0x95,0xdd,0x33,0x1c,0x18,0xff,0xbd,0xa3,0x97,0xd8,0x26,0xeb,0x66,0xf9}, {}, true},
    {"ToggleAirplaneModeExtension", "com.apple.coretelephony.ToggleAirplaneMode",
     {0xaa,0x8b,0xe6,0x4b,0xd7,0x30,0xa0,0x44,0xc9,0x6b,0x5b,0xdf,0x78,0xac,0xc0,0x35,0xfa,0xcc,0x5b,0xbe}, {}, true},
    {"PersonalHotspotControlExtension", "com.apple.WiFiKit.PersonalHotspotControl",
     {0xab,0x3d,0xff,0xf5,0x5e,0x52,0xb6,0xcf,0x08,0xa5,0x8a,0x52,0xd0,0xcb,0xed,0xfc,0x9e,0x4e,0xb7,0xdf}, {}, true},
    {"com.apple.WebKit.GPU", "com.apple.WebKit.GPU",
     {0x79,0x2b,0xf6,0x48,0xb3,0x6b,0x26,0x51,0xe6,0x38,0x5d,0x7e,0x55,0x8e,0xa2,0x62,0x94,0xe2,0xbd,0xc1}, "GPUExtension"},
    {"com.apple.WebKit.Networking", "com.apple.WebKit.Networking",
     {0x4d,0xdf,0x1d,0x07,0xcf,0x0a,0xaa,0x10,0xd6,0x56,0xd7,0x2f,0x0d,0x9e,0xbf,0xbe,0xb7,0x84,0x18,0xbd}, "NetworkingExtension"},
    {"com.apple.WebKit.WebContent", "com.apple.WebKit.WebContent",
     {0xe8,0x98,0x1d,0xe4,0x3e,0xd6,0xae,0xac,0xed,0x5e,0xd1,0xc9,0x60,0x9a,0xd1,0x5c,0xc3,0xe3,0x4d,0x19}, "WebContentExtension"},
    {"AmbientPhotoFramePosterProvider", "com.apple.PhotosUIPrivate.PhotosAmbientPosterProvider",
     {0x5f,0xd2,0xd3,0xc3,0xdb,0xf2,0x0f,0x9d,0x90,0x32,0xc7,0x53,0xb0,0x56,0x11,0xe0,0x71,0x56,0x91,0x1f}},
    {"CalendarPosterExtension", "com.apple.mobilecal.CalendarPosterExtension",
     {0x90,0x90,0x88,0x98,0x6d,0xe5,0xa0,0xc2,0x07,0x53,0x67,0x8a,0xa7,0x6b,0x7d,0x57,0x68,0xae,0x88,0x4e}},
    {"ClockPosterExtension", "com.apple.ClockPoster.ClockPosterExtension",
     {0x4b,0x6b,0x63,0x67,0xf5,0x7f,0xad,0x85,0x6f,0x43,0x74,0x9c,0xda,0x97,0xb1,0x5f,0xb7,0x47,0xd8,0x5f}},
    {"CollectionsPoster", "com.apple.WallpaperKit.CollectionsPoster",
     {0xdc,0x07,0xa9,0x7e,0x31,0x86,0x92,0x90,0x0c,0x97,0xb7,0x13,0x23,0x23,0x69,0x81,0xc0,0x8d,0x6c,0x50}},
    {"MercuryPosterExtension", "com.apple.MercuryPoster",
     {0x05,0x78,0x98,0xa9,0x60,0x5f,0xde,0x92,0xc1,0x56,0x9b,0xeb,0x21,0xf6,0x20,0xf1,0xcb,0xb5,0xc3,0xb9}},
    {"PhotosClockPoster", "com.apple.PhotosUIPrivate.PhotosClockPoster",
     {0xa2,0x56,0x2f,0x98,0x5a,0x2d,0xde,0xfe,0x4b,0x3d,0x12,0xd6,0xc8,0xa5,0x6b,0x4f,0x41,0xb9,0xf0,0xa1}},
    {"PhotosMemoriesPoster", "com.apple.PhotosUIPrivate.PhotosMemoriesPoster",
     {0x98,0xe9,0x62,0x6d,0x50,0xf3,0x4a,0x22,0x11,0xe9,0x97,0x1f,0xc5,0x33,0xac,0x45,0x89,0x52,0xf8,0x61}},
    {"PhotosPosterProvider", "com.apple.PhotosUIPrivate.PhotosPosterProvider",
     {0x5e,0x9b,0x37,0xb9,0x06,0xc4,0xbb,0x99,0x9f,0x94,0xd5,0xce,0xef,0xaf,0xd2,0x8c,0x99,0x14,0x6a,0x66}},
    {"WidgetFaceExtension", "com.apple.WidgetFace.WidgetFaceExtension",
     {0x14,0xbf,0x6b,0xdd,0x07,0x0e,0x74,0x68,0x5b,0xf5,0xf7,0xe4,0x1b,0x1b,0x5c,0x82,0x37,0xca,0x4a,0x83}},
};
inline const SystemExtension* systemExtension(std::string_view path) {
    if (!path.starts_with(extensionRoot)) return nullptr;
    path.remove_prefix(extensionRoot.size());
    const auto split = path.find(".appex/");
    if (split == path.npos) return nullptr;
    for (const auto& provider : systemExtensions) {
        auto bundle = provider.cryptexBundle.empty() ? provider.executable : provider.cryptexBundle;
        if (path.substr(0, split) == bundle && path.substr(split + 7) == provider.executable) return &provider;
    }
    return nullptr;
}

// SystemOS is separately signed. Only its three pinned WebKit entry
// points consult this cache, and only under the matching OS profile.
inline std::optional<StaticTrustEntry> webKitMember(const fs::path& root, const CdHash& hash) {
    constexpr std::array<uint8_t, 48> expected = {
        0x57,0x69,0x10,0x3a,0x72,0x80,0x70,0xba,0xaf,0xdc,0x23,0x70,0x50,0xa0,0xf8,0x3e,
        0x61,0xf9,0xf0,0x94,0x73,0xe0,0x6e,0xc1,0x13,0xff,0x73,0x16,0xd1,0x8b,0x75,0x8e,
        0xc0,0xf4,0x4c,0x27,0xf7,0x69,0x39,0x80,0x4c,0xdf,0xe2,0x4a,0xe8,0x97,0x0a,0x2b,
    };
    inbox::Entry input;
    LARGE_INTEGER length{};
    if (!openMountedImage(root / "SystemTrustCache", input) ||
        !GetFileSizeEx(input.handle, &length) || length.QuadPart != 3287) return {};
    std::array<uint8_t, 3287> data{};
    DWORD size = 0;
    std::array<uint8_t, expected.size()> digest{};
    if (!ReadFile(input.handle, data.data(), DWORD(data.size()), &size, nullptr) || size != data.size() ||
        BCryptHash(BCRYPT_SHA384_ALG_HANDLE, nullptr, 0, data.data(), size,
                   digest.data(), ULONG(digest.size())) < 0 || digest != expected) return {};
    auto cache = StaticTrustIndex::parse(data, StaticTrustIndex::Volume::systemCryptex);
    auto entry = cache ? cache->find(hash) : std::nullopt;
    if (!entry || entry->hashType != 2 || entry->constraintCategory != 4 || entry->flags) return {};
    return entry;
}

inline bool extensionProfile(std::string_view path, std::string_view profile) {
    if (const auto* provider = systemExtension(path))
        return profile == (provider->cryptexBundle.empty() ? "plugin" : provider->identifier);
    return widgetExtension(path) && profile == "plugin";
}

struct BootSigning {
    Mounts::Signing identity;
    EmbeddedLaunchPolicy embedded = EmbeddedLaunchPolicy::none;
    std::optional<StaticTrustEntry> member;

    bool hasImplicitConstraint() const { return member && member->constraintCategory; }
    bool matchesSystemCategory(uint8_t category) const {
        return member && !member->flags && member->constraintCategory == category;
    }
    const SystemApplication* matchedSystemApplication(std::string_view path, uint32_t parent) const {
        constexpr auto required = bootStatusSigned | bootStatusValid | bootStatusPlatform;
        auto app = systemApplication(path);
        if (!app || parent != 1 || embedded != EmbeddedLaunchPolicy::none || !matchesSystemCategory(app->category) ||
            member->hashType != 2 || (identity.flags & required) != required || identity.serviceProxy ||
            identity.derEntitlementsError || identity.derEntitlements.empty()) return nullptr;
        if (identity.identifier != app->identifier || identity.cdHash != app->hash) return nullptr;
        if (path == spotlightPath && !derBooleanEntitlement(identity.derEntitlements, noContainerEntitlement))
            return nullptr;
        if (app->widgetRenderer && !derBooleanEntitlement(identity.derEntitlements, widgetRendererEntitlement))
            return nullptr;
        if (app->requiresContainer && !derBooleanEntitlement(identity.derEntitlements, containerRequiredEntitlement))
            return nullptr;
        if (app->category == 16 &&
            (!derBooleanEntitlement(identity.derEntitlements, "com.apple.private.security.system-application") ||
             (!app->requiresContainer &&
              !derBooleanEntitlement(identity.derEntitlements, "com.apple.private.security.no-container"))))
            return nullptr;
        return app;
    }
    bool allowsSystemApplication(std::string_view path, uint32_t parent) const {
        const auto* app = matchedSystemApplication(path, parent);
        return app && !app->requiresContainer;
    }
    bool allowsSystemApplication(std::string_view path, uint32_t parent,
                                 std::string_view container, std::string_view signingIdentifier) const {
        const auto* app = matchedSystemApplication(path, parent);
        if (!app) return false;
        if ((path == spotlightPath || (app->category == 16 && !app->requiresContainer)) && !container.empty())
            return false;
        if (!signingIdentifier.empty() && signingIdentifier != app->identifier) return false;
        if (app->requiresContainer)
            return !container.empty() && signingIdentifier == app->identifier;
        return container.empty() || signingIdentifier == app->identifier;
    }
    bool allowsSystemExtension(std::string_view path, uint32_t parent, std::string_view signingId) const {
        const auto* provider = systemExtension(path);
        constexpr auto required = bootStatusSigned | bootStatusValid | bootStatusPlatform;
        return provider && parent == 1 && matchesSystemCategory(4) && member->hashType == 2 &&
            embedded == EmbeddedLaunchPolicy::none &&
            (identity.flags & required) == required && !identity.serviceProxy &&
            identity.cdHash == provider->hash && identity.identifier == provider->identifier &&
            signingId == provider->identifier;
    }
    bool allowsWidget(std::string_view path, uint32_t parent, std::string_view signingId) const {
        const auto* widget = widgetExtension(path);
        constexpr auto required = bootStatusSigned | bootStatusValid | bootStatusPlatform;
        return widget && parent == 1 && matchesSystemCategory(0) && member->hashType == 2 &&
            embedded == widget->parent && (identity.flags & required) == required && !identity.serviceProxy &&
            !identity.derEntitlementsError && !identity.derEntitlements.empty() &&
            identity.cdHash == widget->hash && identity.identifier == widget->identifier &&
            signingId == widget->identifier;
    }
    bool allowsSystemService(uint32_t parent) const {
        // Code verification and the on-system-volume predicate use the
        // pinned executable on the configured read-only guest root.
        // The caller checks launch type 1, verified init and the firmware
        // profile. Category 1 additionally requires an init parent, unlike
        // categories 3 and 12. All three require platform validation.
        if (!(identity.flags & bootStatusPlatform)) return false;
        // The signed category-1 self constraint narrows the trust-cache
        // category. Both policies must permit this same service launch.
        if (embedded != EmbeddedLaunchPolicy::none &&
            !(embedded == EmbeddedLaunchPolicy::systemServiceFromInit && parent == 1)) return false;
        return (parent == 1 && matchesSystemCategory(1)) ||
            matchesSystemCategory(3) || matchesSystemCategory(12);
    }
};

// Non-transferable System Mode proxy profiles. The active account is
// selected by the verified proxy, never synthesized from a requested path.
struct ProxyRole {
    uint32_t id;
    bool enabled;
    std::string_view executable, identifier;
    std::array<uint32_t, 3> supplementary;

    bool allowsGroups(const Mounts::Credentials& c) const {
        if (!enabled || !id || c.gid != id || c.groups[0] != id ||
            !c.groupCount || c.groupCount > 1 + supplementary.size()) return false;
        for (uint32_t i = 1; i < c.groupCount; ++i) {
            auto group = c.groups[i];
            if (!group || std::ranges::find(supplementary, group) == supplementary.end()) return false;
            for (uint32_t j = 0; j < i; ++j)
                if (c.groups[j] == group) return false;
        }
        return true;
    }
};

// 24C69 launchd jobs, CodeDirectory identifiers and public group membership.
// Only validate groups actually requested by initgroups. Never add a group.
inline constexpr ProxyRole proxyRoles[] = {
    {24,  true,  "/usr/libexec/symptomsd", "com.apple.symptomsd", {250, 299}},
    {25,  true,  "/System/Library/Frameworks/CoreTelephony.framework/Support/CommCenter",
                 "com.apple.coretelephony", {250, 299}},
    {25,  true,  "/System/Library/Frameworks/WirelessInsights.framework/Support/wirelessinsightsd",
                 "com.apple.wirelessinsightsd", {250, 299}},
    {25,  true,  "/System/Library/PrivateFrameworks/ABMHelper.framework/Support/abm-helper",
                 "com.apple.abm-helper", {250, 299}},
    {65,  true,  "/usr/sbin/mDNSResponder", "com.apple.mDNSResponder", {}},
    {65,  true,  "/usr/libexec/srp-mdns-proxy", "com.apple.srp-mdns-proxy", {}},
    {278, true,  "/usr/libexec/uarpd", "com.apple.uarpd", {286, 299}},
    {278, true,  "/usr/libexec/uarphidd", "com.apple.uarphidd", {286, 299}},
    {278, true,  "/usr/libexec/uarpassetmanagerd", "com.apple.uarpassetmanagerd", {286, 299}},
    {278, true,  "/System/Library/PrivateFrameworks/MobileAccessoryUpdater.framework/Support/accessoryupdaterd",
                 "com.apple.accessoryupdaterd", {286, 299}},
    {300, true,  "/usr/libexec/aonsensed", "com.apple.aonsensed", {250, 299}},
    {33,  true,  "/usr/libexec/installd",  "com.apple.installd",  {299}},
    {241, true,  "/usr/sbin/distnoted",    "com.apple.distnoted", {}},
    {266, true,  "/usr/libexec/timed",     "com.apple.timed",     {250, 281, 299}},
    {64,  true,  "/usr/libexec/securityd", "com.apple.securityd", {250, 299}},
    {276, true,  "/System/Library/CoreServices/iconservicesagent",
                 "com.apple.iconservicesagent", {299}},
    {263, true,  "/System/Library/PrivateFrameworks/CoreAnalytics.framework/Support/analyticsd",
                 "com.apple.analyticsd", {250, 299}},
    {282, false, "/usr/libexec/trustd",    "com.apple.trustd",    {299}},
};

// Before exec, services sharing an account must have identical group policy.
static_assert([] {
    for (const auto& a : proxyRoles)
        for (const auto& b : proxyRoles)
            if (a.id == b.id && (a.enabled != b.enabled || a.supplementary != b.supplementary))
                return false;
    return true;
}());

inline constexpr const ProxyRole* proxyRole(uint32_t id, std::string_view path = {}) {
    for (const auto& role : proxyRoles)
        if (role.id == id && (path.empty() || path == role.executable)) return &role;
    return nullptr;
}

// Apply the extra restriction only to the original proxy's first exec.
// Check the pinned binary's identifier, not the launchd job label or argv.
inline bool mobileApplicationProxy(const Mounts& source, const Mounts::Exec& request) {
    return (request.proxyApplication != request.proxyWidget) && !request.systemService && request.bootstrap &&
        source.systemService && !source.systemApplication && source.systemParent == 1 &&
        source.signing.serviceProxy && source.executableName == "/usr/libexec/xpcproxy" &&
        source.signing.identifier == "com.apple.xpc.proxy" && mobile::mobileGroups(request.credentials) &&
        !bundleUuid(request.path).empty() && (request.proxyWidget ?
            widgetExtension(request.path) != nullptr : systemApplication(request.path) != nullptr);
}

// D27AP 24C69 category 5 requires platform validation and a qualified
// parent. Model only the init-parent case for this mobile XPC service.
// Do not extend the generic service or direct-spawn policy.
inline constexpr CdHash xpcProxyHash = {
    0x3d,0xca,0x8e,0xa5,0x5d,0xd3,0x18,0x2f,0x2c,0xe9,0xe1,0x1e,0x84,0x88,0xc7,0x47,0xc2,0xef,0x31,0xb3};
inline constexpr CdHash dataMigratorHash = {
    0xf8,0x4b,0x68,0xb6,0xca,0x9f,0x85,0x04,0x17,0x9e,0xa5,0x85,0x48,0x94,0xb3,0x82,0xd4,0x10,0x8a,0x75};
inline constexpr std::string_view dataMigratorPath =
    "/System/Library/PrivateFrameworks/DataMigration.framework/XPCServices/"
    "com.apple.datamigrator.xpc/com.apple.datamigrator";

inline bool allowsDataMigratorProxy(const Mounts& source, const Mounts::Exec& request, const BootSigning& target) {
    constexpr auto required = bootStatusSigned | bootStatusValid | bootStatusPlatform;
    return source.systemService && !source.systemApplication && !source.systemWidget && source.systemParent == 1 &&
        source.signing.serviceProxy && source.executableName == "/usr/libexec/xpcproxy" &&
        source.signing.identifier == "com.apple.xpc.proxy" && source.signing.cdHash == xpcProxyHash &&
        (source.signing.flags & required) == required && request.systemService && request.bootstrap &&
        !request.proxyApplication && !request.proxyWidget && request.appContainer.empty() &&
        request.appSigningId.empty() && mobile::mobileGroups(request.credentials) &&
        request.path == dataMigratorPath && target.matchesSystemCategory(5) && target.member->hashType == 2 &&
        target.embedded == EmbeddedLaunchPolicy::none && (target.identity.flags & required) == required &&
        !target.identity.serviceProxy && target.identity.identifier == "com.apple.datamigrator" &&
        target.identity.cdHash == dataMigratorHash && !target.identity.derEntitlementsError &&
        !target.identity.derEntitlements.empty();
}

inline bool allowsProxyTarget(const Mounts& source, const Mounts::Exec& request, const BootSigning& target) {
    if (request.proxyWidget)
        return mobileApplicationProxy(source, request) && mobile::pluginContainer(request.appContainer) &&
            target.allowsWidget(request.path, source.systemParent, request.appSigningId);
    if (request.proxyApplication)
        return mobileApplicationProxy(source, request) &&
            target.allowsSystemApplication(request.path, source.systemParent, request.appContainer, request.appSigningId);
    if (!source.signing.serviceProxy) return true;
    const auto& c = request.credentials;
    if (!proxyRole(c.uid) && !proxyRole(c.gid)) return true;
    const auto* role = proxyRole(c.uid, request.path);
    return role && role->allowsGroups(c) && source.systemService && source.systemParent == 1 &&
        source.executableName == "/usr/libexec/xpcproxy" && source.signing.identifier == "com.apple.xpc.proxy" &&
        request.systemService && request.path == role->executable && target.identity.identifier == role->identifier &&
        target.allowsSystemService(source.systemParent);
}

inline BootSigning bootSigning(const Image& image, Bytes file, const BootTrust* cache = nullptr,
                               std::string_view guest = {}, const fs::path& root = {}) {
    auto code = verifiedCodeDirectory(file);
    if (!code) return {};
    for (const auto& segment : image.segments)
        if ((segment.protection & 4) && (segment.offset > code->bytes ||
            segment.bytes > code->bytes - segment.offset)) return {};
    auto flags = bootStatusSigned | (code->flags & bootStatusAdHoc);
    auto entry = cache ? cache->member(code->hash) : std::nullopt;
    if (const auto* provider = systemExtension(guest); provider && !provider->cryptexBundle.empty()) {
        if (!cache || !cache->matchesSystemLaunchProfile() || root.empty() || provider->hash != code->hash)
            return {};
        entry = webKitMember(root, code->hash);
        if (!entry) return {};
    }
    if (entry) flags |= bootStatusPlatform | bootStatusValid;
    constexpr std::array<std::string_view, 7> checkedEntitlements = {
        panicCrashEntitlement,
        "com.apple.private.xpc.is.xpcproxy",
        "com.apple.private.vfs.allow-low-space-writes",
        "com.apple.private.persona-mgmt",
        "com.apple.private.persona-proc-info",
        "com.apple.private.persona-read-all",
        "com.apple.private.necp.policies",
    };
    const auto der = entry ? verifiedSpecialBlob(*code, SpecialSlot::derEntitlements) : std::nullopt;
    const auto ents = entry ? booleanEntitlementsFromBlob(der, checkedEntitlements) : std::array<bool, 7>{};
    Mounts::Signing identity{flags, std::move(code->identifier), ents[0]};
    identity.serviceProxy = entry && cache->matchesSystemLaunchProfile() && ents[1];
    identity.lowSpaceWritesEntitled = ents[2];
    identity.personaManager = ents[3];
    identity.personaProcInfo = ents[4];
    identity.personaReadAll = ents[5];
    identity.necpPolicies = ents[6];
    identity.cdHash = code->hash;
    // verifiedPages checked the versioned header, string bounds and terminator.
    const auto* directory = code->directory.data();
    if (entry && be32(directory + 8) >= 0x20200) {
        if (auto offset = be32(directory + 48)) {
            const auto* team = reinterpret_cast<const char*>(directory + offset);
            std::copy_n(team, std::min(std::strlen(team), identity.teamId.size()), identity.teamId.begin());
        }
    }
    if (entry) {
        if (!der) {
            identity.derEntitlementsError = idroid::darwin::EBADEXEC_;
        } else if (der->size() > Mounts::Signing::maxDerEntitlements) {
            identity.derEntitlementsError = idroid::darwin::ENOTSUP_;
        } else {
            identity.derEntitlementsError = 0;
            if (!der->empty()) identity.derEntitlements.assign(der->begin(), der->end());
        }
    }
    for (auto slot : {SpecialSlot::launchResponsible, SpecialSlot::libraryConstraint}) {
        auto policy = verifiedSpecialSlot(*code, slot);
        if (!policy || !policy->empty()) return {std::move(identity), EmbeddedLaunchPolicy::unsupported, entry};
    }
    auto parent = verifiedSpecialSlot(*code, SpecialSlot::launchParent);
    auto self = verifiedSpecialSlot(*code, SpecialSlot::launchSelf);
    if (parent && self && self->empty() && requiresInitParent(*parent))
        return {std::move(identity), EmbeddedLaunchPolicy::initParent, entry};
    if (!parent || !self || (!parent->empty() && !requiresKernelParent(*parent)))
        return {std::move(identity), EmbeddedLaunchPolicy::unsupported, entry};
    if (!self->empty()) {
        const bool understood = parent->empty() && requiresSystemServiceFromInit(*self);
        return {std::move(identity), understood ? EmbeddedLaunchPolicy::systemServiceFromInit :
            EmbeddedLaunchPolicy::unsupported, entry};
    }
    return {std::move(identity), parent->empty() ? EmbeddedLaunchPolicy::none : EmbeddedLaunchPolicy::kernelParent,
            entry};
}
}

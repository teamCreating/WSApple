#pragma once
#include "loader/image.hpp"
#include "runtime/entropy.hpp"
#include "runtime/memory.hpp"
#include <unicorn/unicorn.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

namespace iuwp {
// The boot loader is an eagerly mapped RX snapshot. Shared-cache, anonymous
// and writable pages are intentionally outside this profile. Store only
// aligned offsets into the entry segment, never process addresses or host code.
class DyldStartup final : public Memory::StartupTranslation {
    using Digest = std::array<uint8_t, 32>;
    struct Profile {
        Digest segment{};
        std::array<uint8_t, 16> executable{};
        uint32_t count = 0;
        std::array<uint32_t, 128> offsets{};
        Digest checksum{};
    } profile;
    static_assert(sizeof(Profile) == 596);

    std::filesystem::path path;
    uint64_t base = 0, length = 0;
    const Image& image;
    bool recording = false;
    unsigned polls = 0, prepared = 0;
    std::thread worker;
    std::unique_ptr<void, decltype(&CloseHandle)> ready{nullptr, CloseHandle};
    std::atomic<bool> cancelled{false};

    static bool digest(const void* data, size_t size, Digest& out) {
        return size <= ULONG_MAX && !BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
            static_cast<PUCHAR>(const_cast<void*>(data)), ULONG(size), out.data(), ULONG(out.size()));
    }
    bool eligible(uint64_t pc) const noexcept {
        if ((pc & 3) || pc - base >= length) return false;
        return std::ranges::any_of(image.instructions, [pc](const auto& range) {
            return pc - range.base < range.size;
        });
    }

    // A fixed size bounds both disk reads and work. Publish a complete file
    // atomically, so concurrent starts of the same executable cannot interleave.
    void publish() noexcept {
        if (!recording) return;
        recording = false;
        if (!profile.count || !digest(&profile, offsetof(Profile, checksum), profile.checksum)) return;
        try {
            auto temp = path;
            temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                    std::to_wstring(GetCurrentThreadId()) + L".tmp";
            auto file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return;
            DWORD written = 0;
            bool ok = WriteFile(file, &profile, sizeof profile, &written, nullptr) && written == sizeof profile;
            CloseHandle(file);
            if (!ok || !MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(temp.c_str());
                return;
            }
            std::fprintf(stderr, "dyld-startup recorded=%u\n", profile.count);
        } catch (...) {} // Optional diagnostics never change guest completion.
    }

    bool read() noexcept {
        auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        Profile input{};
        DWORD bytes = 0;
        LARGE_INTEGER size{};
        bool ok = GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) &&
                  size.QuadPart == sizeof input && ReadFile(file, &input, sizeof input, &bytes, nullptr);
        CloseHandle(file);
        Digest check{};
        if (!ok || bytes != sizeof input || input.segment != profile.segment ||
            input.executable != profile.executable || !input.count || input.count > input.offsets.size() ||
            !digest(&input, offsetof(Profile, checksum), check) || check != input.checksum) return false;
        for (unsigned i = 0; i < input.count; ++i) {
            auto it = input.offsets.begin() + i;
            if (!eligible(base + *it) || std::find(input.offsets.begin(), it, *it) != it) return false;
        }
        profile = input;
        return true;
    }

    void prepare(uc_engine* uc, uint64_t stop) noexcept {
        if (!read()) return;
        if (WaitForSingleObject(ready.get(), INFINITE) != WAIT_OBJECT_0 || cancelled.load()) return;
        // uc_emu_start has not installed its stop PC yet. Use the public
        // explicit exit list for these requests, then restore normal mode.
        if (uc_ctl_exits_enable(uc)) return;
        if (!uc_ctl_set_exits(uc, &stop, size_t(1))) {
            while (prepared < profile.count && !cancelled.load()) {
                uint64_t pc = base + profile.offsets[prepared];
                uc_tb tb{};
                if (uc_ctl_request_cache(uc, pc, &tb) || tb.pc != pc || !tb.size ||
                    tb.size > kPage - pc % kPage) break;
                ++prepared;
            }
        }
        uc_ctl_exits_disable(uc);
    }

public:
    explicit DyldStartup(const Image& source) : image(source) {}
    ~DyldStartup() override { finish(); publish(); }

    // Prepare the profile during process.load. Only grant() transfers the
    // configured, quiescent engine. No worker accesses the executable buffer.
    static std::unique_ptr<DyldStartup> open(const Image& image, Bytes file, uc_engine* uc, uint64_t stop) noexcept {
#if defined(__x86_64__) || defined(_M_X64)
        if (!image.viaDyld || !image.cache) return {};
        auto record = _wgetenv(L"IUWP_DYLD_RECORD");
        auto replay = _wgetenv(L"IUWP_DYLD_PREWARM");
        if (bool(record) == bool(replay)) return {};
        try {
            auto job = std::make_unique<DyldStartup>(image);
            job->path = record ? record : replay;
            if (!job->path.is_absolute() || !std::filesystem::is_directory(job->path)) return {};
            for (size_t i = 0; i < image.segments.size(); ++i) {
                const auto& s = image.segments[i];
                if (s.protection != (UC_PROT_READ | UC_PROT_EXEC) || image.entry - s.base >= s.bytes) continue;
                job->base = s.base;
                job->length = s.bytes;
                auto data = image.segmentData(i, file);
                if (!job->eligible(image.entry) || !digest(data.data(), data.size(), job->profile.segment)) return {};
                job->profile.executable = image.uuid;
                std::string name = "dyld-v1-";
                for (auto byte : image.uuid) {
                    constexpr char hex[] = "0123456789abcdef";
                    name += hex[byte >> 4];
                    name += hex[byte & 15];
                }
                job->path /= name + ".bin";
                job->recording = record != nullptr;
                if (replay) {
                    // Zig libc++ on Windows polls atomic::wait with timed
                    // backoff, which can miss a short initialization window.
                    job->ready.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                    if (!job->ready) return {};
                    job->worker = std::thread(&DyldStartup::prepare, job.get(), uc, stop);
                }
                return job;
            }
        } catch (...) {}
#else
        (void)image; (void)file; (void)uc; (void)stop;
#endif
        return {};
    }

    bool training() const { return recording; }
    bool replaying() const { return worker.joinable(); }
    // Sample the existing budget polls during the first ~64K blocks.
    void sample(uint64_t pc) noexcept {
        if (!recording) return;
        if (eligible(pc)) {
            auto end = profile.offsets.begin() + profile.count;
            auto offset = uint32_t(pc - base);
            if (std::find(profile.offsets.begin(), end, offset) == end)
                profile.offsets[profile.count++] = offset;
        }
        if (++polls == 256 || profile.count == profile.offsets.size()) publish();
    }
    void grant() override {
        SetEvent(ready.get());
    }
    void finish() override {
        if (!worker.joinable()) return;
        cancelled.store(true);
        SetEvent(ready.get());
        worker.join();
        std::fprintf(stderr, "dyld-startup candidates=%u prepared=%u\n", profile.count, prepared);
    }
};
} // namespace iuwp

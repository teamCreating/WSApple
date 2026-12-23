// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/display.hpp"
#include <windows.h>
#include <array>
#include <bit>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace iuwp {
// The DLL path is host configuration. The application can only submit
// bounded commands with copied arguments through its presentation port.
inline ClearTexture gpuClear(bool trace, std::function<std::string()>& deviceName, GpuCommand& command) {
    const DWORD count = GetEnvironmentVariableW(L"WSM_REIMS_DLL", nullptr, 0);
    if (!count) return {};
    std::wstring path(count, L'\0');
    if (GetEnvironmentVariableW(L"WSM_REIMS_DLL", path.data(), count) != count - 1) return {};
    path.resize(count - 1);
    if (!std::filesystem::path(path).is_absolute()) throw std::runtime_error("WSM_REIMS_DLL requires an absolute path");
    // Keep the process-wide reference alive for the Vulkan runtime's callbacks.
    auto module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) throw std::runtime_error("cannot load WSM_REIMS_DLL");
    using Clear = int (*)(uint32_t, uint32_t, uint32_t, double, double, double, double, uint8_t*);
    auto fn = std::bit_cast<Clear>(GetProcAddress(module, "wsm_reims_clear_bgra_v1"));
    if (!fn) {
        FreeLibrary(module);
        throw std::runtime_error("WSM_REIMS_DLL lacks wsm_reims_clear_bgra_v1");
    }
    using Name = int (*)(char*, uint32_t);
    if (auto name = std::bit_cast<Name>(GetProcAddress(module, "wsm_reims_device_name_v1"))) {
        deviceName = [name]() -> std::string {
            std::array<char, 256> value{};
            if (name(value.data(), uint32_t(value.size())) || value.back()) return {};
            return value.data();
        };
    }
    using Open = void* (*)();
    using Close = void (*)(void*);
    using Submit = uint32_t (*)(void*, uint32_t, uint32_t, uint32_t, const uint8_t*, uint32_t,
                               uint32_t, uint32_t, uint8_t*);
    auto open = std::bit_cast<Open>(GetProcAddress(module, "wsm_reims_client_v1"));
    auto close = std::bit_cast<Close>(GetProcAddress(module, "wsm_reims_close_v1"));
    auto submit = std::bit_cast<Submit>(GetProcAddress(module, "wsm_reims_command_v1"));
    if (open && close && submit) {
        std::shared_ptr<void> client(open(), close);
        command = [client, submit](uint32_t op, uint32_t a, uint32_t b, std::span<const uint8_t> data,
                                   uint32_t w, uint32_t h, std::span<uint8_t> out) -> uint32_t {
            if (data.size() > IUWP_GPU_LIBRARY_LIMIT || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
                size_t(w) * h * 4 != out.size()) return 0;
            return submit(client.get(), op, a, b, data.data(), uint32_t(data.size()), w, h, out.data());
        };
    }
    return [fn, trace, calls = 0u](uint32_t w, uint32_t h, IuwpClearColor c, std::span<uint8_t> out) mutable {
        if (!w || !h || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
            size_t(w) * h * 4 != out.size() || out.size() > IUWP_GPU_MAX_BYTES) return false;
        int rc = fn(w, h, w * 4, c.red, c.green, c.blue, c.alpha, out.data());
        if (trace && (rc || ++calls <= 2 || calls % 120 == 0))
            std::fprintf(stderr, "GPU Vulkan clear %ux%u status=%d\n", w, h, rc);
        return rc == 0;
    };
}
}

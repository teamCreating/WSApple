// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

namespace iuwp::gpu {
inline constexpr wchar_t bridgeVariable[] = L"WSM_REIMS_DLL";

inline std::filesystem::path bridgePath() {
    DWORD count = GetEnvironmentVariableW(bridgeVariable, nullptr, 0);
    if (!count) return {};
    std::wstring value(count, L'\0');
    DWORD length = GetEnvironmentVariableW(bridgeVariable, value.data(), count);
    if (!length || length >= count) return {};
    value.resize(length);
    return value;
}

// System windows and their GPU worker share the same executable directory.
// Never resolve a DLL from the working directory, guest root or PATH.
inline std::filesystem::path systemBridgePath() {
    if (auto configured = bridgePath(); !configured.empty()) return configured;
    std::wstring executable(32768, 0);
    const auto length = GetModuleFileNameW(nullptr, executable.data(), DWORD(executable.size()));
    if (!length || length >= executable.size()) return {};
    executable.resize(length);
    auto path = std::filesystem::path(executable).parent_path() / L"wsm_reims.dll";
    std::error_code error;
    if (!path.is_absolute() || !std::filesystem::is_regular_file(path, error)) return {};
    return path;
}

// Vulkan may keep callbacks after a client closes. Keep a reference to the
// validated DLL for the lifetime of this process, including the GPU worker.
class Bridge {
    HMODULE dll;
protected:
    template<class F> F lookup(const char* symbol) const {
        return std::bit_cast<F>(GetProcAddress(dll, symbol));
    }
    template<class F> F required(const char* symbol) const {
        auto fn = lookup<F>(symbol);
        if (!fn) throw std::runtime_error(std::string("WSM_REIMS_DLL lacks ") + symbol);
        return fn;
    }
public:
    explicit Bridge(const std::filesystem::path& path) {
        if (!path.is_absolute()) throw std::runtime_error("WSM_REIMS_DLL requires an absolute path");
        dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) throw std::runtime_error("cannot load WSM_REIMS_DLL");
        fill = lookup<Clear>("wsm_reims_clear_bgra_v1");
        if (!fill) {
            FreeLibrary(dll);
            throw std::runtime_error("WSM_REIMS_DLL lacks wsm_reims_clear_bgra_v1");
        }
        name = lookup<Name>("wsm_reims_device_name_v1");
        create = lookup<Open>("wsm_reims_client_v1");
        destroy = lookup<Close>("wsm_reims_close_v1");
        submit = lookup<Submit>("wsm_reims_command_v1");
    }
    using CopyShared = uint32_t (*)(void*, uint32_t, void*, uint32_t, uint32_t, uint32_t,
                                    uint32_t, const uint8_t*, uint32_t);
    using Bind12 = uint32_t (*)(void*, HANDLE, uint32_t, uint32_t, HANDLE);
    using Available = uint32_t (*)(void*, uint32_t);
    using Submit12 = uint32_t (*)(void*, uint32_t, void*, uint32_t, uint32_t, uint32_t,
        uint32_t, const uint8_t*, uint32_t, void (*)(void*, uint32_t), void*, uint64_t);
    Bind12 bind12() const { return lookup<Bind12>("wsm_reims_import_d3d12_v1"); }
    Available available() const { return lookup<Available>("wsm_reims_reusable_v1"); }
    Submit12 submit12() const { return lookup<Submit12>("wsm_reims_scanout_v2"); }
    CopyShared copyShared() const { return lookup<CopyShared>("wsm_reims_scanout_v1"); }
    using Submit = uint32_t (*)(void*, uint32_t, uint32_t, uint32_t, const uint8_t*, uint32_t,
                                uint32_t, uint32_t, uint8_t*);
    using Clear = int (*)(uint32_t, uint32_t, uint32_t, double, double, double, double, uint8_t*);
    using Name = int (*)(char*, uint32_t);
    using Open = void* (*)();
    using Close = void (*)(void*);
    Clear fill;
    Name name;
    Submit submit;
    bool hasClient() const { return create && destroy && submit; }
    std::shared_ptr<void> client() const {
        if (!hasClient()) return {};
        if (void* handle = create()) return {handle, destroy};
        return {};
    }
private:
    Open create;
    Close destroy;
};
} // namespace iuwp::gpu

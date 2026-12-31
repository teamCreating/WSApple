// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/npu.hpp"
#include <bit>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <windows.h>

namespace iuwp {
inline std::shared_ptr<NpuSession> openNpu(const std::filesystem::path& model) {
    if (!std::filesystem::is_regular_file(model))
        throw std::runtime_error("--npu-model requires an existing model file");
    std::wstring host(32768, 0);
    auto length = GetModuleFileNameW(nullptr, host.data(), DWORD(host.size()));
    if (!length || length >= host.size()) throw std::runtime_error("cannot locate iNT host");
    host.resize(length);
    auto path = std::filesystem::path(host).parent_path() / L"npu" / L"iuwp_npu.dll";
    auto dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) throw std::runtime_error("cannot load npu/iuwp_npu.dll or its dependencies (Windows error " +
        std::to_string(GetLastError()) + "). Build with -Npu on Windows x64.");
    std::shared_ptr<void> module(dll, [](void* h) { FreeLibrary(static_cast<HMODULE>(h)); });
    auto open = std::bit_cast<OpenNpu>(GetProcAddress(dll, "iuwp_npu_open_v1"));
    if (!open) throw std::runtime_error("incompatible NPU plug-in");
    auto session = open(std::filesystem::absolute(model).c_str());
    if (!session) throw std::runtime_error("cannot initialize NPU inference");
    return {session, [module](NpuSession* s) { s->release(s); }};
}
}

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../guest/npu.h"
#include <functional>
#include <memory>

namespace iuwp {
// The plug-in owns the request and its fixed host tensors. The Mach handler
// copies data synchronously while the guest is stopped on its calling thread.
struct NpuSession {
    static constexpr uint32_t maxBytes = 64u << 20;
    IuwpNpuInfo sizes{};
    void* input = nullptr;
    const void* output = nullptr;
    bool (*infer)(NpuSession*) = nullptr;
    void (*release)(NpuSession*) = nullptr;
};
using OpenNpu = NpuSession* (*)(const wchar_t*);
using NpuProvider = std::function<std::shared_ptr<NpuSession>(uint32_t)>;
}

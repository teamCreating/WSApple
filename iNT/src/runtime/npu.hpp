// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../guest/npu.h"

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
}

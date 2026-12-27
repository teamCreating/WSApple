// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/display.hpp"
#include "drawable_pool.hpp"
#include <array>
#include <cstdio>

namespace iuwp {
// The DLL path is host configuration. The application can only submit
// bounded commands with copied arguments through its presentation port.
inline ClearTexture gpuClear(bool trace, std::function<std::string()>& deviceName, GpuCommand& command,
                             GpuScanout* scanout = nullptr) {
    const auto path = gpu::bridgePath();
    if (path.empty()) return {};
    gpu::Bridge bridge(path);
    if (auto name = bridge.name) {
        deviceName = [name]() -> std::string {
            std::array<char, 256> value{};
            if (name(value.data(), uint32_t(value.size())) || value.back()) return {};
            return value.data();
        };
    }
    if (auto client = bridge.client()) {
        std::shared_ptr<gpu::DrawablePool> pool;
        if (scanout && bridge.copyShared()) {
            try {
                pool = std::make_shared<gpu::DrawablePool>(path, trace);
                *scanout = [client, pool](uint32_t handle, Frame& frame) {
                    return pool->snapshot(client.get(), handle, frame);
                };
            } catch (const std::runtime_error& e) {
                if (trace) std::fprintf(stderr, "Metal shared scanout unavailable: %s\n", e.what());
            }
        }
        command = [client, pool, submit = bridge.submit](uint32_t op, uint32_t a, uint32_t b, std::span<const uint8_t> data,
                                   uint32_t w, uint32_t h, std::span<uint8_t> out) -> uint32_t {
            if (data.size() > IUWP_GPU_LIBRARY_LIMIT || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
                size_t(w) * h * 4 != out.size()) return 0;
            if (pool) return pool->command(client, op, a, b, data, w, h, out);
            if (op == IuwpDrawQueued) op = IuwpDrawResident;
            return submit(client.get(), op, a, b, data.data(), uint32_t(data.size()), w, h, out.data());
        };
    }
    return [fn = bridge.fill, trace, calls = 0u](uint32_t w, uint32_t h, IuwpClearColor c, std::span<uint8_t> out) mutable {
        if (!w || !h || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
            size_t(w) * h * 4 != out.size() || out.size() > IUWP_GPU_MAX_BYTES) return false;
        int rc = fn(w, h, w * 4, c.red, c.green, c.blue, c.alpha, out.data());
        if (trace && (rc || ++calls <= 2 || calls % 120 == 0))
            std::fprintf(stderr, "GPU Vulkan clear %ux%u status=%d\n", w, h, rc);
        return rc == 0;
    };
}
}

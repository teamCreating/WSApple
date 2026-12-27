// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "gpu_broker.hpp"
#include <array>
#include <mutex>
#include <set>
#include <utility>

namespace iuwp::gpu {
// The Vulkan platform imports D3D11 NT handles. D3D12 opens the very same
// allocation on the matching adapter. No staging texture is mapped here.
class DrawablePool {
    struct Slot {
        ComPtr<ID3D11Texture2D> texture;
        Handle handle;
        uint32_t target = 0, width = 0, height = 0;
    };
    ScanoutBridge bridge;
    std::shared_ptr<void> owner = bridge.client();
    ComPtr<ID3D11Device> device;
    std::shared_ptr<std::atomic_bool> reusable = std::make_shared<std::atomic_bool>(true);
    // Two flight leases, the displayed and pending images, and the producer.
    std::array<std::shared_ptr<Slot>, 5> slots;
    std::mutex mutex;
    bool trace;
    uint32_t drawable = 0;
    Frame prepared{};
    Bridge::CopyShared copy = bridge.copyShared();

    std::shared_future<bool> flight;
    std::map<uint32_t, std::shared_future<bool>> results;
    uint32_t token = 1;

    // Handles for successfully created resources, never guest-provided
    // guesses. A release can retire one immediately from this namespace.
    std::set<uint32_t> resources;
    // A layer can have several writes before its final pass. Retain the
    // validated allocation dimensions independently of the last snapshot.
    std::map<uint32_t, std::array<uint32_t, 2>> colorSizes;
    std::vector<uint32_t> deferred;
    void drain(void* client) {
        if (!flight.valid()) return;
        flight.wait();
        flight = {};
        for (auto id : deferred)
            bridge.submit(client, IuwpRelease, id, 0, nullptr, 0, 0, 0, nullptr);
        deferred.clear();
    }

public:
    ~DrawablePool() { if (flight.valid()) flight.wait(); }
    DrawablePool(const std::filesystem::path& path, bool log) : bridge(path), trace(log) {
        ComPtr<ID3D11DeviceContext> context;
        if (!owner || !copy ||
            FAILED(createAdapterDevice(bridge.luid, device.GetAddressOf(), context.GetAddressOf())))
            throw std::runtime_error("cannot open the Vulkan adapter");
    }
    bool enabled() const { return reusable->load(); }

    uint32_t command(const std::shared_ptr<void>& source, uint32_t op, uint32_t a, uint32_t b, std::span<const uint8_t> data,
                     uint32_t w, uint32_t h, std::span<uint8_t> out) {
        std::lock_guard lock(mutex);
        void* client = source.get();
        if (op == IuwpDrawRetire) return results.erase(a);
        if (op == IuwpDrawStatus) {
            auto it = results.find(a);
            if (it == results.end()) return 0;
            if (!b && it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return 2;
            return it->second.get();
        }
        // Defer physical destruction until the next bridge access. The client
        // owns any remaining resources at shutdown. Limit idle retention.
        if (op == IuwpRelease) colorSizes.erase(a);
        if (op == IuwpRelease && resources.erase(a) && flight.valid() && deferred.size() < 32) {
            if (a == drawable) {
                prepared = {};
                drawable = 0;
            }
            deferred.push_back(a);
            return 1;
        }
        // Bridge state and staging buffers are mutable. Serialize every
        // subsequent access, while allowing guest CPU work during scanout.
        drain(client);
        const bool queue = op == IuwpDrawQueued;
        if (queue) {
            op = IuwpDrawResident;
            if (auto it = colorSizes.find(a); enabled() && it != colorSizes.end()) {
                prepared = {};
                drawable = a;
                prepared.width = it->second[0];
                prepared.height = it->second[1];
            }
        }
        if (drawable && a == drawable && (op == IuwpRelease || op == IuwpWriteAspect || op == IuwpDrawResident)) {
            if (op == IuwpDrawResident && !(b & IUWP_GPU_CONTINUE_PASS) &&
                !prepared.sharedTexture && !data.empty()) {
                if (auto slot = reserve(prepared.width, prepared.height)) {
                    // The final render and shared copy use one Vulkan submission.
                    // Never replay the draw if it failed after submission.
                    if (queue && results.size() < 256 && token < UINT32_MAX) {
                        const auto id = ++token;
                        const char* setting = std::getenv("IUWP_PROFILE_FRAMES");
                        const bool profile = setting && std::string_view(setting) == "1";
                        auto work = [fn = copy, source, dst = owner, slot, a, b, id, profile,
                                     bytes = std::vector<uint8_t>(data.begin(), data.end())]() {
                            if (profile) std::fprintf(stderr, "\niNTGpuBegin %u\n", id);
                            bool ok = fn(source.get(), a, dst.get(), slot->target, slot->width, slot->height,
                                         b, bytes.data(), uint32_t(bytes.size()));
                            if (profile) std::fprintf(stderr, "\niNTGpuEnd %u\n", id);
                            return ok;
                        };
                        try {
                            flight = std::async(std::launch::async, std::move(work)).share();
                        } catch (const std::system_error&) {
                            // No worker was started. Use the synchronous path.
                        }
                        if (flight.valid()) {
                            results.emplace(id, flight);
                            prepared.renderReady = flight;
                            prepared.renderToken = id;
                            publish(prepared, slot);
                            return id;
                        }
                    }
                    if (!copy(client, a, owner.get(), slot->target, prepared.width, prepared.height,
                              b, data.data(), uint32_t(data.size()))) return 0;
                    publish(prepared, slot);
                    return 1;
                }
            }
            prepared = {};
            drawable = 0;
        }
        const bool hint = enabled() && op == IuwpAttachment && a == 80 && b == 1 && data.size() == 8;
        auto result = bridge.submit(client, op, a, hint ? 0 : b, data.data(), uint32_t(data.size()), w, h, out.data());
        if (result && (op == IuwpAttachment || op == IuwpStageBuffer || op == IuwpSampleTexture))
            resources.insert(result);
        if (result && op == IuwpAttachment && a == 80 && data.size() == 8) {
            auto& size = colorSizes[result];
            std::memcpy(size.data(), data.data(), 8);
            if (hint) {
                drawable = result;
                prepared = {};
                prepared.width = size[0];
                prepared.height = size[1];
            }
        }
        return result;
    }

    bool snapshot(void* client, uint32_t source, Frame& frame) {
        std::lock_guard lock(mutex);
        if (drawable && source == drawable && prepared.sharedTexture) {
            if (prepared.width != frame.width || prepared.height != frame.height) return false;
            frame = std::exchange(prepared, Frame{});
            drawable = 0;
            return true;
        }
        drain(client);
        // A drawable rendered in an earlier command buffer has no final-pass hint.
        auto slot = reserve(frame.width, frame.height);
        if (!slot || !copy(client, source, owner.get(), slot->target,
                           frame.width, frame.height, 0, nullptr, 0)) return false;
        publish(frame, slot);
        return true;
    }

private:
    void publish(Frame& frame, const std::shared_ptr<Slot>& slot) {
        frame.sharedTexture = std::shared_ptr<void>(slot, slot->handle.get());
        frame.adapterLuid = bridge.luid;
        frame.allowSharedReuse = reusable;
    }

    std::shared_ptr<Slot> reserve(uint32_t w, uint32_t h) {
        if (!enabled() || !w || !h) return {};
        for (auto& slot : slots) {
            // Only the producer can issue a lease. The window and queue keep
            // aliases alive until replacement and D3D12 fence retirement.
            if (slot && slot.use_count() != 1) continue;
            if (slot && (slot->width != w || slot->height != h)) {
                bridge.submit(owner.get(), IuwpRelease, slot->target, 0, nullptr, 0, 0, 0, nullptr);
                slot.reset();
            }
            if (!slot) {
                auto next = std::make_shared<Slot>();
                if (!makeSharedTexture(device.Get(), next->texture, next->handle, w, h) ||
                    !(next->target = bridge.bind(owner.get(), next->handle.get(), w, h))) {
                    reusable->store(false);
                    if (trace) std::fputs("Metal shared import failed, using readback\n", stderr);
                    return {};
                }
                next->width = w;
                next->height = h;
                slot = std::move(next);
            }
            return slot;
        }
        return {};
    }
};
} // namespace iuwp::gpu

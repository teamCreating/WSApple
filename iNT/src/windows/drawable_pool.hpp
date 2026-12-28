// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "gpu_broker.hpp"
#include <d3d12.h>
#include <array>
#include <mutex>
#include <set>
#include <utility>

namespace iuwp::gpu {
// A slot owns an immutable frame until both APIs and the guest release it.
// Prefer committed D3D12 resources. Older bridges retain D3D11 NT sharing.
class DrawablePool {
    struct Slot {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D12Resource> resource;
        ComPtr<ID3D12Fence> fence;
        Handle handle;
        uint32_t target = 0, width = 0, height = 0;
    };
    ScanoutBridge bridge;
    std::shared_ptr<void> owner = bridge.client();
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D12Device> d12;
    Bridge::Submit12 submit12 = bridge.submit12();
    Bridge::Available available = bridge.available();

    struct Submission {
        std::promise<bool> ready;
        bool sent = false, profile = false;
        uint32_t id = 0;
        static void signal(void* context, uint32_t direct) {
            auto& s = *static_cast<Submission*>(context);
            if (s.profile) std::fprintf(stderr, "\niNTGpuSignal %u %s\n", s.id, direct ? "direct" : "copy");
            s.sent = true;
            s.ready.set_value(true);
        }
    };
    std::shared_ptr<std::atomic_bool> reusable = std::make_shared<std::atomic_bool>(true);
    // Three flight leases, the displayed and pending images, and the producer.
    std::array<std::shared_ptr<Slot>, 6> slots;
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
        if (!submit12 || !available || !bridge.bind12()) return;
        static auto dll = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return;
        auto create = std::bit_cast<decltype(&D3D12CreateDevice)>(GetProcAddress(dll, "D3D12CreateDevice"));
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        if (create && SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(adapter.GetAddressOf())))
            create(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(d12.GetAddressOf()));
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
                        auto signal = std::make_shared<Submission>();
                        signal->profile = profile;
                        signal->id = id;
                        auto scheduled = signal->ready.get_future().share();
                        auto work = [submit = submit12, signal, fn = copy, source, dst = owner, slot, a, b, id, profile,
                                     bytes = std::vector<uint8_t>(data.begin(), data.end())]() {
                            if (profile) std::fprintf(stderr, "\niNTGpuBegin %u\n", id);
                            bool ok = slot->fence ?
                                submit(source.get(), a, dst.get(), slot->target, slot->width, slot->height,
                                       b, bytes.data(), uint32_t(bytes.size()), Submission::signal, signal.get(), id) :
                                fn(source.get(), a, dst.get(), slot->target, slot->width, slot->height,
                                   b, bytes.data(), uint32_t(bytes.size()));
                            if (!signal->sent) signal->ready.set_value(false);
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
                            if (slot->fence) {
                                prepared.signalQueued = scheduled;
                                prepared.producerFence = std::shared_ptr<void>(slot, slot->fence.Get());
                                prepared.producerValue = id;
                            }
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

    bool allocate12(Slot& slot, uint32_t w, uint32_t h) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(d12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc,
                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(slot.resource.GetAddressOf()))) ||
            FAILED(d12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(slot.fence.GetAddressOf()))))
            return false;
        HANDLE image{}, timeline{};
        if (FAILED(d12->CreateSharedHandle(slot.resource.Get(), nullptr, GENERIC_ALL, nullptr, &image))) return false;
        slot.handle.reset(image);
        if (FAILED(d12->CreateSharedHandle(slot.fence.Get(), nullptr, GENERIC_ALL, nullptr, &timeline))) return false;
        Handle sharedFence{timeline};
        slot.target = bridge.bind12()(owner.get(), image, w, h, timeline);
        return slot.target != 0;
    }

    std::shared_ptr<Slot> reserve(uint32_t w, uint32_t h) {
        if (!enabled() || !w || !h) return {};
        for (auto& slot : slots) {
            // Only the producer can issue a lease. The window and queue keep
            // aliases alive until replacement and D3D12 fence retirement.
            if (slot && slot.use_count() != 1) continue;
            if (slot && slot->fence && !available(owner.get(), slot->target)) continue;
            if (slot && (slot->width != w || slot->height != h)) {
                bridge.submit(owner.get(), IuwpRelease, slot->target, 0, nullptr, 0, 0, 0, nullptr);
                slot.reset();
            }
            if (!slot) {
                auto next = std::make_shared<Slot>();
                if (d12 && !allocate12(*next, w, h)) {
                    if (trace) std::fputs("Metal D3D12 import unavailable, using D3D11 sharing\n", stderr);
                    d12.Reset();
                    next = std::make_shared<Slot>();
                }
                if (!next->target && (!makeSharedTexture(device.Get(), next->texture, next->handle, w, h) ||
                    !(next->target = bridge.bind(owner.get(), next->handle.get(), w, h)))) {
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

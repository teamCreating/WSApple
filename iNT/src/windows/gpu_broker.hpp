// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../services/gpu_channel.hpp"
#include "gpu.hpp"
#include "gpu_adapter.hpp"
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <map>

namespace iuwp::gpu {
template<class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

// Shared scanout requires a complete command client and a matching DXGI adapter.
struct ScanoutBridge : Bridge {
    explicit ScanoutBridge(const std::filesystem::path& path) : Bridge(path) {
        if (!name || !hasClient()) throw std::runtime_error("incomplete WSM_REIMS_DLL command interface");
    }
    using Import = uint32_t (*)(void*, HANDLE, uint32_t, uint32_t);
    Import bind = required<Import>("wsm_reims_import_shared_v1");
    Import bindSrgb = lookup<Import>("wsm_reims_import_shared_srgb_v1");
    uint64_t luid = required<uint64_t(*)()>("wsm_reims_adapter_luid_v1")();
};

inline bool makeSharedTexture(ID3D11Device* device, ComPtr<ID3D11Texture2D>& image,
                              Handle& handle, uint32_t w, uint32_t h) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
    ComPtr<IDXGIResource1> resource;
    HANDLE hnd = nullptr;
    if (FAILED(device->CreateTexture2D(&d, nullptr, image.GetAddressOf())) || FAILED(image.As(&resource)) ||
        FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                            nullptr, &hnd))) return false;
    handle.reset(hnd);
    return true;
}

class Broker {
    struct Texture {
        ComPtr<ID3D11Texture2D> image;
        Handle handle;
        uint32_t width, height, transfer = 0;
        uint64_t pending = 0;
    };
    ScanoutBridge bridge;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Fence> fence;
    Handle sharedFence;
    Handle event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    struct Snapshot : Texture {
        uint32_t slot = 0;
        uint64_t generation = 0;
    };
    std::map<uint64_t, Texture> surfaces;
    std::map<uint64_t, std::shared_ptr<Snapshot>> frames;
    std::array<std::shared_ptr<Snapshot>, scanoutSlots> pool;
    uint32_t freeSlots = 0;
    Handle claimed;
    struct Session {
        std::shared_ptr<void> owner;
        // Surface addresses are stable for the lifetime of the broker.
        std::map<uint32_t, const Texture*> views;

        uint64_t dependency(const Request& q) const {
            if (q.op == IuwpReadAspect || q.op == IuwpWriteAspect ||
                (q.op == IuwpDrawResident && !(q.b & ~(IUWP_GPU_CONTINUE_PASS | 0xffu)))) {
                // A clear/load with no draws has no sampled inputs.
                auto view = views.find(q.a);
                return view == views.end() ? 0 : view->second->pending;
            }
            // The bridge decodes shader bindings. Conservatively cover every
            // imported view in this client, including aliases from other tasks.
            uint64_t latest = 0;
            for (const auto& view : views) latest = std::max(latest, view.second->pending);
            return latest;
        }
    };
    std::map<uint64_t, Session> clients;
    std::shared_ptr<void> transfer = bridge.client();
    uint64_t serial = 0, sequence = 0, allocated = 0;

    bool make(Texture& t, uint32_t w, uint32_t h) {
        t.width = w;
        t.height = h;
        return makeSharedTexture(device.Get(), t.image, t.handle, w, h);
    }
    std::shared_ptr<Snapshot> reserveSnapshot(uint32_t w, uint32_t h) {
        // An acquired slot needs explicit release by the window process.
        // A pending ticket retains the second reference until acquired or
        // evicted. All copies use this broker's ordered D3D11 context.
        unsigned available = pool.size();
        for (unsigned i = 0; i < pool.size(); ++i) {
            if (!(freeSlots & (1u << i))) continue;
            auto& slot = pool[i];
            if (!slot) {
                available = i;
                continue;
            }
            if (slot.use_count() != 1) continue;
            if (slot->width == w && slot->height == h) return slot;
            if (available == pool.size()) available = i;
        }
        // Resize only an unleased slot. A new generation forces re-import
        // even when the NT handle value has been recycled.
        auto image = std::make_shared<Snapshot>();
        if (!make(*image, w, h)) return {};
        if (available < pool.size()) {
            image->generation = sequence + 1;
            image->slot = available + 1;
            pool[available] = image;
        }
        return image;
    }
    bool ready(uint64_t ticket) {
        if (!ticket) return true;
        auto done = fence->GetCompletedValue();
        if (done == UINT64_MAX) return false;
        if (done >= ticket) return true;
        if (FAILED(fence->SetEventOnCompletion(ticket, event.get())) ||
            WaitForSingleObject(event.get(), 5000) != WAIT_OBJECT_0) return false;
        done = fence->GetCompletedValue();
        return done != UINT64_MAX && done >= ticket;
    }
public:
    Broker(const std::filesystem::path& dll, Mailbox& box) : bridge(dll) {
        ComPtr<ID3D11DeviceContext> base;
        ComPtr<ID3D11Device5> d5;
        if (!event || !transfer || !bridge.luid || bridge.name(box.name, sizeof box.name) || !box.name[0] ||
            box.name[sizeof box.name - 1] || FAILED(createAdapterDevice(bridge.luid, device.GetAddressOf(), base.GetAddressOf())) ||
            FAILED(base.As(&context)) || FAILED(device.As(&d5)))
            throw std::runtime_error("GPU adapter/fence unavailable");
        HANDLE timeline = nullptr;
        if (SUCCEEDED(d5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(fence.GetAddressOf()))) &&
            SUCCEEDED(fence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &timeline)))
            sharedFence.reset(timeline);
        if (!fence && FAILED(d5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()))))
            throw std::runtime_error("GPU fence unavailable");
        box.sharedFence = uintptr_t(sharedFence.get());
        Texture probe{};
        if (!make(probe, 8, 8)) throw std::runtime_error("DXGI sharing unavailable");
        auto id = bridge.bind(transfer.get(), probe.handle.get(), 8, 8);
        if (!id) throw std::runtime_error("Vulkan external memory unavailable");
        bridge.submit(transfer.get(), IuwpRelease, id, 0, nullptr, 0, 0, 0, nullptr);
        box.luid = bridge.luid;
    }

    Reply dispatch(Mailbox& box) {
        Request q = box.request;
        if (!q.valid() || box.releaseCount > PrivateResources::limit ||
            (box.releaseCount && (!q.client || q.op == open))) return {};
        if (q.op == open || q.connect) {
            if (clients.size() >= 256) return {};
            auto client = bridge.client();
            if (!client) return {};
            clients.emplace(++serial, Session{std::move(client), {}});
            if (q.op == open) return {1, serial};
            q.client = serial;
            auto reply = execute(box, q);
            reply.connected = q.client;
            return reply;
        }
        return execute(box, q);
    }
private:
    Reply execute(Mailbox& box, const Request& q) {
        if (q.op == acquire) {
            auto it = frames.find(q.key);
            if (it == frames.end()) return {};
            if (q.queueWait) {
                // Signal and Flush precede publication. Let the consumer GPU
                // wait without holding the mailbox mutex across the copy.
                if (!sharedFence || fence->GetCompletedValue() == UINT64_MAX) return {};
            } else if (!ready(q.key)) return {};
            // Optional diagnostic snapshot of this exact immutable ticket.
            // Normal presentation never stages pixels on the CPU.
            if (q.width) {
                const auto& frame = *it->second;
                if (frame.width != q.width || frame.height != q.height) return {};
                D3D11_TEXTURE2D_DESC desc{};
                frame.image->GetDesc(&desc);
                desc.Usage = D3D11_USAGE_STAGING;
                desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                desc.BindFlags = desc.MiscFlags = 0;
                ComPtr<ID3D11Texture2D> staging;
                if (FAILED(device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return {};
                context->CopyResource(staging.Get(), frame.image.Get());
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
                const auto* src = static_cast<const uint8_t*>(mapped.pData);
                const size_t row = size_t(q.width) * 4;
                for (size_t y = 0; y < q.height; ++y)
                    std::memcpy(box.pixels + y * row, src + y * mapped.RowPitch, row);
                context->Unmap(staging.Get(), 0);
            }
            // Only the supervisor redeems tickets, in order on its reader thread.
            auto& frame = *it->second;
            Reply reply{1, uintptr_t(frame.handle.get()), frame.slot};
            reply.generation = frame.generation;
            freeSlots = q.freeSlots;
            if (frame.slot) freeSlots &= ~(1u << (frame.slot - 1));
            else claimed = std::move(frame.handle);
            frames.erase(it);
            return reply;
        }
        auto it = clients.find(q.client);
        if (it == clients.end()) return {};
        auto& session = it->second;
        void* client = session.owner.get();
        if (q.op == close) { clients.erase(it); return {1}; }
        // Retire before decoding the next command so even nested bindings
        // cannot resolve a logically released handle. Close drops the client.
        bool released = true;
        for (uint32_t i = 0; i < box.releaseCount; ++i) {
            auto id = box.releases[i];
            if (session.views.contains(id) ||
                !bridge.submit(client, IuwpRelease, id, 0, nullptr, 0, 0, 0, nullptr)) released = false;
        }
        if (!released) return {};
        if (q.op == clear) {
            IuwpClearColor c;
            std::memcpy(&c, box.data, sizeof c);
            return {uint32_t(!bridge.fill(q.width, q.height, q.width * 4, c.red, c.green, c.blue, c.alpha, box.pixels))};
        }
        auto bindView = q.b == IUWP_GPU_SURFACE_SRGB ? bridge.bindSrgb : bridge.bind;
        const bool binding = q.op == IuwpSurfaceAttachment || q.op == createSurface;
        if (binding && !bindView) return {};
        if (binding && !q.key) {
            if (surfaces.size() >= 1024 || allocated + q.bytes() > (512u << 20)) return {};
            Texture t{};
            if (!make(t, q.width, q.height)) return {};
            t.transfer = bridge.bind(transfer.get(), t.handle.get(), q.width, q.height);
            if (!t.transfer) return {};
            const bool initialized = q.op != createSurface || bridge.submit(transfer.get(), IuwpWriteAspect,
                t.transfer, 0, nullptr, 0, t.width, t.height, box.pixels);
            auto name = initialized ? bindView(client, t.handle.get(), q.width, q.height) : 0;
            if (!name) {
                bridge.submit(transfer.get(), IuwpRelease, t.transfer, 0, nullptr, 0, 0, 0, nullptr);
                return {};
            }
            auto surface = surfaces.emplace(++serial, std::move(t)).first;
            session.views.emplace(name, &surface->second);
            allocated += q.bytes();
            return {name, serial};
        }
        if (q.op == IuwpSurfaceAttachment || q.op == snapshot || q.op == upload || q.op == download) {
            auto src = surfaces.find(q.key);
            if (src == surfaces.end()) return {};
            auto& t = src->second;
            if (t.width != q.width || t.height != q.height) return {};
            // Successive copies use the same ordered context. A subsequent
            // external access must wait for the newest copy of this surface.
            if (q.op != snapshot && !ready(t.pending)) return {};
            if (q.op == IuwpSurfaceAttachment) {
                auto name = bindView(client, t.handle.get(), q.width, q.height);
                if (name) session.views.emplace(name, &t);
                return {name, q.key};
            }
            if (q.op == snapshot) {
                // Immutable snapshots let a compositor reuse its render target as soon
                // as this copy completes. Old unclaimed tickets are dropped, never reused.
                auto frame = reserveSnapshot(q.width, q.height);
                if (!frame) return {};
                context->CopyResource(frame->image.Get(), t.image.Get());
                if (FAILED(context->Signal(fence.Get(), ++sequence))) return {};
                context->Flush();
                t.pending = sequence;
                if (frames.size() >= 3) frames.erase(frames.begin());
                frames.emplace(sequence, std::move(frame));
                return {1, sequence};
            }
            return {bridge.submit(transfer.get(), q.op == upload ? IuwpWriteAspect : IuwpReadAspect,
                                  t.transfer, 0, nullptr, 0, t.width, t.height, box.pixels)};
        }
        if (sequence && !session.views.empty() &&
            (q.op == IuwpDrawResident || q.op == IuwpWriteAspect || q.op == IuwpDraw ||
             q.op == IuwpReadAspect || q.op == IuwpDispatch)) {
            // In the common completed case avoid walking a client's views.
            const auto done = fence->GetCompletedValue();
            if (done == UINT64_MAX || (done < sequence && !ready(session.dependency(q)))) return {};
        }
        if (q.op == IuwpReadAspect) std::memset(box.pixels, 0, q.bytes());
        auto result = bridge.submit(client, q.op, q.a, q.b, box.data, q.length, q.width, q.height, box.pixels);
        if (result && q.op == IuwpRelease) session.views.erase(q.a);
        return {result};
    }
};
} // namespace iuwp::gpu

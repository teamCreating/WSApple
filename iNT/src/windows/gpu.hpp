// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../services/gpu_channel.hpp"
#include "gpu_adapter.hpp"
#include <d3d11_4.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <bit>
#include <cstdio>
#include <filesystem>
#include <map>

namespace iuwp::gpu {
template<class T> using ComPtr = Microsoft::WRL::ComPtr<T>;
struct Bridge {
    HMODULE dll;
    template<class F> F load(const char* name) {
        auto p = GetProcAddress(dll, name);
        if (!p) throw std::runtime_error(name);
        return std::bit_cast<F>(p);
    }
    explicit Bridge(const std::filesystem::path& path)
        : dll(path.is_absolute() ? LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr) {
        if (!dll) throw std::runtime_error("cannot load WSM_REIMS_DLL");
    }
    using Submit = uint32_t (*)(void*, uint32_t, uint32_t, uint32_t, const uint8_t*, uint32_t,
                                uint32_t, uint32_t, uint8_t*);
    using Clear = int (*)(uint32_t, uint32_t, uint32_t, double, double, double, double, uint8_t*);
    Submit submit = load<Submit>("wsm_reims_command_v1");
    Clear fill = load<Clear>("wsm_reims_clear_bgra_v1");
    int (*name)(char*, uint32_t) = load<decltype(name)>("wsm_reims_device_name_v1");
    void* (*create)() = load<decltype(create)>("wsm_reims_client_v1");
    void (*destroy)(void*) = load<decltype(destroy)>("wsm_reims_close_v1");
    uint32_t (*bind)(void*, HANDLE, uint32_t, uint32_t) = load<decltype(bind)>("wsm_reims_import_shared_v1");
    uint64_t luid = load<uint64_t(*)()>("wsm_reims_adapter_luid_v1")();
};

class Broker {
    struct Texture {
        ComPtr<ID3D11Texture2D> image;
        Handle handle;
        uint32_t width, height, transfer = 0;
        uint64_t pending = 0;
    };
    Bridge bridge;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Fence> fence;
    Handle event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::map<uint64_t, Texture> surfaces, frames;
    Handle claimed;
    std::map<uint64_t, std::shared_ptr<void>> clients;
    std::shared_ptr<void> transfer{bridge.create(), bridge.destroy};
    uint64_t serial = 0, sequence = 0, allocated = 0;

    bool make(Texture& t, uint32_t w, uint32_t h) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width = t.width = w;
        d.Height = t.height = h;
        d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED;
        ComPtr<IDXGIResource1> resource;
        HANDLE hnd = nullptr;
        if (FAILED(device->CreateTexture2D(&d, nullptr, t.image.GetAddressOf())) || FAILED(t.image.As(&resource)) ||
            FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                                nullptr, &hnd))) return false;
        t.handle.reset(hnd);
        return true;
    }
    bool ready(uint64_t ticket) {
        if (!ticket) return true;
        auto done = fence->GetCompletedValue();
        if (done == UINT64_MAX) return false;
        if (done >= ticket) return true;
        return SUCCEEDED(fence->SetEventOnCompletion(ticket, event.get())) &&
               WaitForSingleObject(event.get(), 5000) == WAIT_OBJECT_0 && fence->GetCompletedValue() >= ticket &&
               fence->GetCompletedValue() != UINT64_MAX;
    }
public:
    Broker(const std::filesystem::path& dll, Mailbox& box) : bridge(dll) {
        ComPtr<ID3D11DeviceContext> base;
        ComPtr<ID3D11Device5> d5;
        if (!event || !transfer || !bridge.luid || bridge.name(box.name, sizeof box.name) || !box.name[0] ||
            box.name[sizeof box.name - 1] || FAILED(createAdapterDevice(bridge.luid, device.GetAddressOf(), base.GetAddressOf())) ||
            FAILED(base.As(&context)) || FAILED(device.As(&d5)) ||
            FAILED(d5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()))))
            throw std::runtime_error("GPU adapter/fence unavailable");
        Texture probe{};
        if (!make(probe, 8, 8)) throw std::runtime_error("DXGI sharing unavailable");
        auto id = bridge.bind(transfer.get(), probe.handle.get(), 8, 8);
        if (!id) throw std::runtime_error("Vulkan external memory unavailable");
        bridge.submit(transfer.get(), IuwpRelease, id, 0, nullptr, 0, 0, 0, nullptr);
        box.luid = bridge.luid;
    }

    Reply dispatch(Mailbox& box) {
        const Request q = box.request;
        if (!q.valid()) return {};
        if (q.op == open) {
            if (clients.size() >= 256) return {};
            std::shared_ptr<void> client(bridge.create(), bridge.destroy);
            if (!client) return {};
            clients.emplace(++serial, std::move(client));
            return {1, serial};
        }
        if (q.op == acquire) {
            auto it = frames.find(q.key);
            if (it == frames.end() || !ready(q.key)) return {};
            // Optional diagnostic snapshot of this exact immutable ticket.
            // Normal presentation never stages pixels on the CPU.
            if (q.width) {
                const auto& frame = it->second;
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
            claimed = std::move(it->second.handle);
            frames.erase(it);
            return {1, uintptr_t(claimed.get())};
        }
        auto it = clients.find(q.client);
        if (it == clients.end()) return {};
        void* client = it->second.get();
        if (q.op == close) { clients.erase(it); return {1}; }
        if (q.op == clear) {
            IuwpClearColor c;
            std::memcpy(&c, box.data, sizeof c);
            return {uint32_t(!bridge.fill(q.width, q.height, q.width * 4, c.red, c.green, c.blue, c.alpha, box.pixels))};
        }
        if (q.op == IuwpSurfaceAttachment && !q.key) {
            if (surfaces.size() >= 1024 || allocated + q.bytes() > (512u << 20)) return {};
            Texture t{};
            if (!make(t, q.width, q.height)) return {};
            t.transfer = bridge.bind(transfer.get(), t.handle.get(), q.width, q.height);
            if (!t.transfer) return {};
            auto name = bridge.bind(client, t.handle.get(), q.width, q.height);
            if (!name) {
                bridge.submit(transfer.get(), IuwpRelease, t.transfer, 0, nullptr, 0, 0, 0, nullptr);
                return {};
            }
            surfaces.emplace(++serial, std::move(t));
            allocated += q.bytes();
            return {name, serial};
        }
        if (q.op == IuwpSurfaceAttachment || q.op == snapshot || q.op == upload || q.op == download) {
            auto src = surfaces.find(q.key);
            if (src == surfaces.end()) return {};
            auto& t = src->second;
            if (t.width != q.width || t.height != q.height || !ready(t.pending)) return {};
            if (q.op == IuwpSurfaceAttachment)
                return {bridge.bind(client, t.handle.get(), q.width, q.height), q.key};
            if (q.op == snapshot) {
                // Immutable snapshots let a compositor reuse its render target as soon
                // as this copy completes. Old unclaimed tickets are dropped, never reused.
                Texture frame{};
                if (!make(frame, q.width, q.height)) return {};
                context->CopyResource(frame.image.Get(), t.image.Get());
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
        if (q.op == IuwpDrawResident || q.op == IuwpWriteAspect || q.op == IuwpDraw || q.op == IuwpReadAspect)
            if (!ready(sequence)) return {};
        if (q.op == IuwpReadAspect) std::memset(box.pixels, 0, q.bytes());
        return {bridge.submit(client, q.op, q.a, q.b, box.data, q.length, q.width, q.height, box.pixels)};
    }
};
} // namespace iuwp::gpu

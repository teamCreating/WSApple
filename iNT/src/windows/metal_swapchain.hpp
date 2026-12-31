// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/display.hpp"
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <bit>

namespace iuwp {
// A flip chain inside a DirectComposition visual preserves the existing
// viewport, letterboxing and switches between UIKit and Metal content.
class MetalSwapChain {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    struct Flight {
        Ptr<ID3D12CommandAllocator> allocator;
        Ptr<ID3D12Resource> source;
        Ptr<ID3D12Fence> producer;
        std::shared_ptr<void> lease;
        UINT64 value = 0;
    };
    Ptr<ID3D12Device> device;
    Ptr<ID3D12CommandQueue> queue;
    Ptr<IDXGISwapChain3> chain;
    Ptr<ID3D12GraphicsCommandList> list;
    Ptr<ID3D12Fence> fence;
    std::shared_ptr<void> timelineHandle;
    Ptr<ID3D12Fence> timeline;
    std::array<Flight, 3> flights;
    UINT64 serial = 0;
    // Cache only pooled imports. A weak owner distinguishes a recycled NT
    // handle value from the same slot and does not prevent producer reuse.
    struct Import {
        std::weak_ptr<void> owner;
        Ptr<ID3D12Resource> resource;
    };
    std::vector<Import> imports;

    bool waitProducer(const Frame& image, Flight& flight) {
        if (image.sharedFenceHandle) {
            if (timelineHandle != image.sharedFenceHandle) {
                Ptr<ID3D12Fence> imported;
                if (FAILED(device->OpenSharedHandle(image.sharedFenceHandle.get(),
                                                     IID_PPV_ARGS(imported.GetAddressOf())))) return false;
                timelineHandle = image.sharedFenceHandle;
                timeline = std::move(imported);
            }
            flight.producer = timeline;
        } else if (image.signalQueued.valid() && image.signalQueued.get()) {
            flight.producer = static_cast<ID3D12Fence*>(image.producerFence.get());
        } else return true;
        if (!flight.producer || !image.producerValue) return false;
        const auto done = flight.producer->GetCompletedValue();
        if (done == UINT64_MAX) return false;
        return done >= image.producerValue ||
               SUCCEEDED(queue->Wait(flight.producer.Get(), image.producerValue));
    }

    bool open(const Frame& frame, Ptr<ID3D12Resource>& resource) {
        if (frame.allowSharedReuse) {
            std::erase_if(imports, [](const auto& item) { return item.owner.expired(); });
            for (auto& item : imports) {
                if (!item.owner.owner_before(frame.sharedTexture) &&
                    !frame.sharedTexture.owner_before(item.owner)) {
                    resource = item.resource;
                    return true;
                }
            }
        }
        if (FAILED(device->OpenSharedHandle(frame.sharedTexture.get(), IID_PPV_ARGS(resource.GetAddressOf()))))
            return false;
        if (frame.allowSharedReuse) imports.push_back({frame.sharedTexture, resource});
        return true;
    }

    bool retire(Flight& f) {
        if (!f.value) return true;
        if (fence->GetCompletedValue() < f.value &&
            FAILED(fence->SetEventOnCompletion(f.value, nullptr))) return false;
        if (FAILED(device->GetDeviceRemovedReason())) return false;
        f.source.Reset();
        f.producer.Reset();
        f.lease.reset();
        f.value = 0;
        return true;
    }

    static D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource,
        D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        return b;
    }
public:
    ~MetalSwapChain() {
        for (auto& f : flights) retire(f);
    }
    IDXGISwapChain3* content() const { return chain.Get(); }
    bool create(ID3D11Device* gpu, UINT width, UINT height, bool opaque) {
        static auto dll = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) return false;
        auto createDevice = std::bit_cast<decltype(&D3D12CreateDevice)>(GetProcAddress(dll, "D3D12CreateDevice"));
        Ptr<IDXGIDevice> dxgi;
        Ptr<IDXGIAdapter> adapter;
        Ptr<IDXGIFactory2> factory;
        if (!createDevice || FAILED(gpu->QueryInterface(IID_PPV_ARGS(dxgi.GetAddressOf()))) ||
            FAILED(dxgi->GetAdapter(adapter.GetAddressOf())) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf()))) ||
            FAILED(createDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(device.GetAddressOf()))))
            return false;
        D3D12_COMMAND_QUEUE_DESC q{};
        q.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&q, IID_PPV_ARGS(queue.GetAddressOf()))) ||
            FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())))) return false;
        for (auto& f : flights)
            if (FAILED(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(f.allocator.GetAddressOf())))) return false;
        if (FAILED(device->CreateCommandList(0, q.Type, flights[0].allocator.Get(), nullptr,
                                             IID_PPV_ARGS(list.GetAddressOf()))) || FAILED(list->Close())) return false;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = UINT(flights.size());
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = opaque ? DXGI_ALPHA_MODE_IGNORE : DXGI_ALPHA_MODE_PREMULTIPLIED;
        Ptr<IDXGISwapChain1> swap;
        return SUCCEEDED(factory->CreateSwapChainForComposition(queue.Get(), &desc, nullptr, swap.GetAddressOf())) &&
               SUCCEEDED(swap.As(&chain));
    }
    bool present(const Frame& image) {
        const UINT index = chain->GetCurrentBackBufferIndex();
        if (index >= flights.size()) return false;
        auto& f = flights[index];
        Ptr<ID3D12Resource> dest;
        if (!retire(f) || !open(image, f.source) ||
            FAILED(chain->GetBuffer(index, IID_PPV_ARGS(dest.GetAddressOf())))) return false;
        auto desc = f.source->GetDesc();
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            desc.Width != image.width || desc.Height != image.height ||
            desc.MipLevels != 1 || desc.DepthOrArraySize != 1 || desc.SampleDesc.Count != 1 ||
            desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || FAILED(f.allocator->Reset()) ||
            FAILED(list->Reset(f.allocator.Get(), nullptr))) return false;
        D3D12_RESOURCE_BARRIER barriers[]{
            transition(f.source.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition(dest.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST)
        };
        list->ResourceBarrier(2, barriers);
        list->CopyResource(dest.Get(), f.source.Get());
        for (auto& b : barriers) std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(2, barriers);
        if (FAILED(list->Close())) return false;
        f.lease = image.sharedTexture;
        ID3D12CommandList* commands[]{list.Get()};
        if (!waitProducer(image, f)) return false;
        queue->ExecuteCommandLists(1, commands);
        if (FAILED(queue->Signal(fence.Get(), ++serial))) return false;
        f.value = serial;
        return SUCCEEDED(chain->Present(0, 0));
    }
};
} // namespace iuwp

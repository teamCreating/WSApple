// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <bit>
#include <cstdint>
#include <iterator>

namespace iuwp {

// Create a BGRA-capable D3D11 device on one exact DXGI adapter. The returned
// context is the device's immediate context and is owned by the caller.
inline HRESULT createAdapterDevice(uint64_t luid, ID3D11Device** gpu, ID3D11DeviceContext** context) {
    if (!gpu || !context || !luid) return E_INVALIDARG;
    *gpu = nullptr;
    *context = nullptr;

    static const HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!d3d11 || !dxgi) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);

    using CreateDevice = decltype(&D3D11CreateDevice);
    using CreateFactory = decltype(&CreateDXGIFactory1);
    auto createDevice = std::bit_cast<CreateDevice>(GetProcAddress(d3d11, "D3D11CreateDevice"));
    auto createFactory = std::bit_cast<CreateFactory>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!createDevice || !createFactory) return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (HRESULT hr = createFactory(IID_PPV_ARGS(factory.GetAddressOf())); FAILED(hr)) return hr;

    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
        const HRESULT next = factory->EnumAdapters1(index, candidate.GetAddressOf());
        if (next == DXGI_ERROR_NOT_FOUND) return DXGI_ERROR_NOT_FOUND;
        if (FAILED(next)) return next;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        const uint64_t candidateLuid =
            uint64_t(desc.AdapterLuid.LowPart) | (uint64_t(uint32_t(desc.AdapterLuid.HighPart)) << 32);
        if (candidateLuid == luid) {
            adapter = std::move(candidate);
            break;
        }
    }

    constexpr D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    ID3D11Device* created = nullptr;
    ID3D11DeviceContext* createdContext = nullptr;
    HRESULT hr = createDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels,
                              UINT(std::size(levels)), D3D11_SDK_VERSION, &created, nullptr, &createdContext);
    if (hr == E_INVALIDARG || hr == DXGI_ERROR_SDK_COMPONENT_MISSING) {
        // Older runtimes reject an unknown 11.1 level even when they support 11.0.
        hr = createDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, levels + 1,
                          1, D3D11_SDK_VERSION, &created, nullptr, &createdContext);
    }
    if (FAILED(hr)) {
        if (created) created->Release();
        if (createdContext) createdContext->Release();
        return hr;
    }
    *gpu = created;
    *context = createdContext;
    return hr;
}

} // namespace iuwp

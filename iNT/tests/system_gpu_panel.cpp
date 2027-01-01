// SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/ipc/io_surface_store.hpp"
#include "../src/darwin/boot_panel.hpp"
#include "../src/windows/gpu_process.hpp"
#include "../src/windows/gpu_app.hpp"
#include "../src/windows/composition_layers.hpp"
#include <array>
#include "gpu_color.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace {

namespace gpu = iuwp::gpu;

constexpr uint32_t width = 8;
constexpr uint32_t height = 4;
constexpr uint32_t stride = width * 4;
constexpr uint32_t allocation = stride * height;
constexpr size_t pixelBytes = allocation;
constexpr uint64_t seedOutA = 0x100;
constexpr uint64_t seedOutB = 0x108;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "system_gpu_panel: check failed at line %d: %s\n", __LINE__, #expr); \
        return false; \
    } \
} while (false)

using gpu_test::Color;

constexpr Color redColor{0.25, 0.50, 0.75, 1.00};
constexpr Color greenColor{0.75, 0.25, 0.50, 1.00};
constexpr Color magentaColor{0.50, 0.75, 0.25, 1.00};

using Pattern = std::array<uint8_t, pixelBytes>;

Pattern initialPattern() {
    Pattern result{};
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4;
            result[i] = uint8_t(0x10 + x * 0x20);
            result[i + 1] = uint8_t(0x20 + y * 0x40);
            result[i + 2] = uint8_t(0x30 + (x ^ y) * 0x10);
            result[i + 3] = 0xff;
        }
    }
    return result;
}

Pattern cpuPattern() {
    Pattern result{};
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const size_t i = (size_t(y) * width + x) * 4;
            result[i] = uint8_t(0x08 + y * 0x20);
            result[i + 1] = uint8_t(0x18 + x * 0x10);
            result[i + 2] = uint8_t(0x88 + (x + y) * 0x04);
            result[i + 3] = 0xff;
        }
    }
    return result;
}

bool bytesMatch(std::span<const uint8_t> pixels, std::span<const uint8_t> expected) {
    if (pixels.size() != expected.size()) return false;
    for (size_t i = 0; i < pixels.size(); ++i) {
        if (pixels[i] != expected[i]) {
            std::fprintf(stderr,
                         "system_gpu_panel: pixel byte %zu is 0x%02x, expected 0x%02x\n",
                         i, pixels[i], expected[i]);
            return false;
        }
    }
    return true;
}

bool pixelsMatch(std::span<const uint8_t> pixels, Color color) {
    if (pixels.size() != pixelBytes) return false;
    const auto expected = expectedBgra(color);
    for (size_t offset = 0; offset < pixels.size(); offset += 4) {
        for (size_t component = 0; component < expected.size(); ++component) {
            if (std::abs(int(pixels[offset + component]) - int(expected[component])) > 2) {
                std::fprintf(stderr,
                             "system_gpu_panel: pixel %zu BGRA=(%u,%u,%u,%u), expected=(%u,%u,%u,%u)\n",
                             offset / 4, pixels[offset], pixels[offset + 1], pixels[offset + 2],
                             pixels[offset + 3], expected[0], expected[1], expected[2], expected[3]);
                return false;
            }
        }
    }
    return true;
}

bool backingMatches(const uint8_t* pixels, Color color) {
    const auto expected = expectedBgra(color);
    for (size_t offset = 0; offset < pixelBytes; offset += 4) {
        for (size_t component = 0; component < expected.size(); ++component) {
            if (std::abs(int(pixels[offset + component]) - int(expected[component])) > 1) {
                std::fprintf(stderr,
                             "system_gpu_panel: backing pixel %zu BGRA=(%u,%u,%u,%u), expected=(%u,%u,%u,%u)\n",
                             offset / 4, pixels[offset], pixels[offset + 1], pixels[offset + 2],
                             pixels[offset + 3], expected[0], expected[1], expected[2], expected[3]);
                return false;
            }
        }
    }
    return true;
}

std::vector<uint8_t> surfaceDictionary(uint32_t w = width, uint32_t h = height, uint32_t pitch = stride) {
    std::vector<uint32_t> words{0xd3, 0x81000006};
    const auto key = [&](std::string_view name) {
        const uint32_t length = uint32_t(name.size() + 1);
        words.push_back(0x08000000u | length);
        const size_t start = words.size();
        words.resize(start + (length + 3) / 4, 0);
        std::memcpy(words.data() + start, name.data(), name.size());
    };
    const auto value = [&](uint32_t number, bool last = false) {
        words.push_back((last ? 0x84000000u : 0x04000000u) | 32);
        words.push_back(number);
        words.push_back(0);
    };
    key("IOSurfaceWidth"); value(w);
    key("IOSurfaceHeight"); value(h);
    key("IOSurfaceBytesPerRow"); value(pitch);
    key("IOSurfacePixelFormat"); value(iuwp::surfaceBGRA);
    key("IOSurfaceAllocSize"); value(pitch * h);
    key("IOSurfaceBytesPerElement"); value(4, true);
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    return bytes;
}

// Supplies the mapping and copyout surface used by IOSurfaceStore. Shared
// storage itself is allocated by the real store; this only records guest views.
struct Guest {
    struct Mapping {
        uint32_t length;
        std::shared_ptr<void> owner;
    };
    std::map<uint64_t, Mapping> mappings;
    std::vector<std::shared_ptr<void>> backings;
    std::array<uint8_t, 0x1000> memory{};
    uint64_t nextAddress = 0x100000000ull;

    static void release(void* p) { VirtualFree(p, 0, MEM_RELEASE); }

    std::shared_ptr<void> sharedSurface(uint64_t& address, uint32_t length) {
        void* p = VirtualAlloc(nullptr, length, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) return {};
        auto view = std::shared_ptr<void>(p, release);
        backings.push_back(view);
        address = uintptr_t(p);
        return view;
    }

    uint32_t mapSessionView(uint64_t& address, uint32_t length, std::shared_ptr<void> owner) {
        if (!length || !owner || mappings.size() >= 32) return 3;
        if (!address) {
            address = nextAddress;
            nextAddress += (uint64_t(length) + 0x3fff) & ~0x3fffull;
        }
        auto [_, inserted] = mappings.emplace(address, Mapping{length, std::move(owner)});
        return inserted ? 0 : 3;
    }

    void unmapSessionView(uint64_t address, uint32_t length, const std::shared_ptr<void>& owner) {
        auto it = mappings.find(address);
        if (it == mappings.end() || it->second.length != length ||
            it->second.owner.get() != owner.get() || it->second.owner.owner_before(owner) ||
            owner.owner_before(it->second.owner)) std::abort();
        mappings.erase(it);
    }

    bool copyOut(uint64_t at, const void* data, size_t length) {
        if (at > memory.size() || length > memory.size() - at) return false;
        std::memcpy(memory.data() + at, data, length);
        return true;
    }

    uint8_t* mappedPixels(uint64_t address) {
        auto it = mappings.find(address);
        return it == mappings.end() ? nullptr : static_cast<uint8_t*>(it->second.owner.get());
    }

    uint32_t seed(uint64_t address) const {
        uint32_t value = 0;
        if (address + sizeof value > memory.size()) return 0;
        std::memcpy(&value, memory.data() + address, sizeof value);
        return value;
    }
};

uint64_t descriptorAddress(const iuwp::IOSurfaceStore::Output& output) {
    uint64_t value = 0;
    std::memcpy(&value, output.data(), sizeof value);
    return value;
}

bool readResident(iuwp::IOSurfaceStore& store, uint32_t object, std::vector<uint8_t>& pixels) {
    pixels.assign(pixelBytes, 0xa5);
    const auto result = store.gpuCommand(IuwpReadAspect, object, 0, {}, width, height, pixels);
    if (result != 1) {
        std::fprintf(stderr, "system_gpu_panel: resident readback returned %u\n", result);
        return false;
    }
    return true;
}

bool clearResident(iuwp::IOSurfaceStore& store, uint32_t object, Color color) {
    const auto data = clearData(color);
    const auto result = store.gpuCommand(IuwpDrawResident, object, 2, data, 0, 0, {});
    if (result != 1) {
        std::fprintf(stderr, "system_gpu_panel: resident clear returned %u\n", result);
        return false;
    }
    return true;
}

bool readSharedD3D11(const iuwp::Frame& frame, std::vector<uint8_t>& pixels) {
    CHECK(frame.sharedTexture != nullptr);
    CHECK(frame.adapterLuid != 0);

    gpu::ComPtr<ID3D11Device> device;
    gpu::ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = iuwp::createAdapterDevice(frame.adapterLuid, device.GetAddressOf(), context.GetAddressOf());
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu_panel: createAdapterDevice failed: 0x%08lx\n", hr);
        return false;
    }
    gpu::ComPtr<ID3D11Device1> device1;
    hr = device.As(&device1);
    if (FAILED(hr)) return false;
    gpu::ComPtr<ID3D11Texture2D> shared;
    hr = device1->OpenSharedResource1(reinterpret_cast<HANDLE>(frame.sharedTexture.get()),
                                      IID_PPV_ARGS(shared.GetAddressOf()));
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu_panel: OpenSharedResource1 failed: 0x%08lx\n", hr);
        return false;
    }

    D3D11_TEXTURE2D_DESC source{};
    shared->GetDesc(&source);
    CHECK(source.Width == frame.width);
    CHECK(source.Height == frame.height);
    CHECK(source.Format == DXGI_FORMAT_B8G8R8A8_UNORM);
    D3D11_TEXTURE2D_DESC staging = source;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    gpu::ComPtr<ID3D11Texture2D> copy;
    hr = device->CreateTexture2D(&staging, nullptr, copy.GetAddressOf());
    if (FAILED(hr)) return false;
    CHECK(iuwp::waitSharedProducer(device.Get(), context.Get(), frame.sharedFenceHandle.get(), frame.producerValue));
    context->CopyResource(copy.Get(), shared.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return false;
    const bool valid = mapped.pData && mapped.RowPitch >= stride;
    if (valid) {
        pixels.resize(pixelBytes);
        for (uint32_t y = 0; y < height; ++y)
            std::memcpy(pixels.data() + size_t(y) * stride,
                        static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch,
                        stride);
    }
    context->Unmap(copy.Get(), 0);
    CHECK(valid);
    return true;
}

struct HiddenWindow {
    static constexpr wchar_t className[] = L"iUWP.SystemGpuPanel.DCompTest";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    ATOM registration = 0;
    HWND handle = nullptr;

    HiddenWindow() {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = instance;
        type.lpszClassName = className;
        registration = RegisterClassW(&type);
        if (!registration) return;
        handle = CreateWindowExW(0, className, L"iUWP GPU panel test", WS_POPUP,
                                 0, 0, width, height, nullptr, nullptr, instance, nullptr);
    }

    ~HiddenWindow() {
        if (handle) DestroyWindow(handle);
        if (registration) UnregisterClassW(className, instance);
    }
};

bool paintComposition(iuwp::CompositionLayers& layers, HWND window, const iuwp::Frame& frame) {
    const RECT bounds{0, 0, width, height};
    return layers.paint(window, bounds, frame, 0, false);
}

// Read only in this diagnostic. Production window frames carry an NT handle.
bool testDrawable() {
    std::function<std::string()> name;
    iuwp::GpuCommand command;
    iuwp::GpuScanout snapshot;
    CHECK(iuwp::gpuClear(true, name, command, &snapshot));
    CHECK(command && snapshot);
    std::array<uint32_t, 2> dimensions{width, height};
    auto target = command(IuwpAttachment, 80, 1,
        {reinterpret_cast<const uint8_t*>(dimensions.data()), sizeof dimensions}, 0, 0, {});
    CHECK(target);
    auto pattern = initialPattern();
    CHECK(command(IuwpWriteAspect, target, 0, {}, width, height, pattern));
    iuwp::Frame first{};
    first.width = width;
    first.height = height;
    CHECK(!snapshot(0, first));
    ++first.width;
    CHECK(!snapshot(target, first));
    --first.width;
    CHECK(snapshot(target, first));
    CHECK(first.bgra.empty() && first.sharedTexture);
    auto changed = pattern;
    for (auto& value : changed) value ^= 0x33;
    CHECK(command(IuwpWriteAspect, target, 0, {}, width, height, changed));
    iuwp::Frame second{};
    second.width = width;
    second.height = height;
    CHECK(snapshot(target, second));
    CHECK(first.sharedTexture.get() != second.sharedTexture.get());
    std::vector<uint8_t> pixels;
    CHECK(readSharedD3D11(first, pixels));
    CHECK(bytesMatch(pixels, pattern));
    CHECK(readSharedD3D11(second, pixels));
    CHECK(bytesMatch(pixels, changed));
    HiddenWindow window;
    iuwp::CompositionLayers layers;
    CHECK(paintComposition(layers, window.handle, first));
    CHECK(layers.uploadBytes() == 0);
    CHECK(paintComposition(layers, window.handle, second));
    CHECK(layers.uploadBytes() == 0);
    std::fprintf(stderr, "system_gpu_panel: application drawable backend=%s\n",
                 layers.usingD3D12() ? "d3d12" : "d3d11");
    CHECK(command(IuwpRelease, target, 0, {}, 0, 0, {}));
    CHECK(!snapshot(target, first));

    // Exercise fused render/copy, immutable leases and slot reuse across
    // more frames than the pool and the three DXGI back buffers combined.
    if (layers.usingD3D12()) {
        first = {};
        second = {};
        for (unsigned i = 0; i < 12; ++i) {
            auto color = (i & 1) ? greenColor : redColor;
            auto draw = gpu_test::clearData(color);
            target = command(IuwpAttachment, 80, i == 7 ? 0 : 1,
                {reinterpret_cast<const uint8_t*>(dimensions.data()), sizeof dimensions}, 0, 0, {});
            if (i == 6) {
                auto initial = gpu_test::clearData(greenColor);
                CHECK(command(IuwpDrawResident, target, IUWP_GPU_CONTINUE_PASS | 2, initial, 0, 0, {}));
            }
            bool queued = i >= 2;
            auto token = command(queued ? IuwpDrawQueued : IuwpDrawResident, target, 2, draw, 0, 0, {});
            CHECK(target && (queued ? token > 1 : token == 1));
            if (queued) {
                auto status = command(IuwpDrawStatus, token, 0, {}, 0, 0, {});
                CHECK(status == 1 || status == 2);
                std::fill(draw.begin(), draw.end(), 0);
            }
            // A layer drawable may have been hinted before its final write.
            // Neither a second pass nor an upload may present the first copy.
            if (i == 2) {
                color = greenColor;
                auto revised = gpu_test::clearData(color);
                CHECK(command(IuwpDrawResident, target, 2, revised, 0, 0, {}));
            }
            if (i == 3)
                CHECK(command(IuwpWriteAspect, target, 0, {}, width, height, changed));
            iuwp::Frame frame{};
            frame.width = width;
            frame.height = height;
            CHECK(snapshot(target, frame) && frame.sharedTexture && frame.bgra.empty());
            if (queued) {
                if (i > 3) CHECK(frame.renderToken == token && frame.renderReady.valid());
                else CHECK(!frame.renderReady.valid());
                if (frame.signalQueued.valid()) {
                    CHECK(frame.signalQueued.get() && frame.producerFence && frame.producerValue == token);
                    // GPU wait can be enqueued before the worker reports completion.
                    CHECK(paintComposition(layers, window.handle, frame));
                    CHECK(layers.usingD3D12());
                    // A consumer relies only on the exported fence, not the
                    // worker future. Verify the pixels before polling status,
                    // releasing the target or otherwise draining the worker.
                    auto* fence = static_cast<ID3D12Fence*>(frame.producerFence.get());
                    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    CHECK(ready);
                    const bool signaled = SUCCEEDED(fence->SetEventOnCompletion(token, ready)) &&
                                          WaitForSingleObject(ready, 5000) == WAIT_OBJECT_0;
                    CloseHandle(ready);
                    CHECK(signaled);
                    CHECK(readSharedD3D11(frame, pixels));
                    CHECK(pixelsMatch(pixels, color));
                }
                if (i % 2) CHECK(command(IuwpDrawStatus, token, 1, {}, 0, 0, {}) == 1);
                CHECK(command(IuwpDrawRetire, token, 0, {}, 0, 0, {}));
                CHECK(!command(IuwpDrawStatus, token, 0, {}, 0, 0, {}));
                if (i > 3) CHECK(frame.renderReady.get());
            }
            if (i == 9) {
                // LOAD must preserve the last published pixels. Subsequent
                // writes to the same guest handle must leave the lease intact.
                auto load = gpu_test::clearData(redColor);
                CHECK(command(IuwpDrawResident, target, 1, load, 0, 0, {}));
                std::vector<uint8_t> restored(pattern.size());
                CHECK(command(IuwpReadAspect, target, 0, {}, width, height, restored));
                CHECK(pixelsMatch(restored, color));
                CHECK(command(IuwpWriteAspect, target, 0, {}, width, height, changed));
            }
            CHECK(command(IuwpRelease, target, 0, {}, 0, 0, {}));
            CHECK(!command(IuwpRelease, target, 0, {}, 0, 0, {}));
            CHECK(readSharedD3D11(frame, pixels));
            CHECK(i == 3 ? bytesMatch(pixels, changed) : pixelsMatch(pixels, color));
            CHECK(paintComposition(layers, window.handle, frame));
            CHECK(layers.usingD3D12() && layers.uploadBytes() == 0);
        }

        // A malformed pass can fail after the guest received its ticket.
        // Do not expose a previous frame left in a recycled slot.
        target = command(IuwpAttachment, 80, 1,
            {reinterpret_cast<const uint8_t*>(dimensions.data()), sizeof dimensions}, 0, 0, {});
        std::array<uint8_t, 1> truncated{};
        auto token = command(IuwpDrawQueued, target, 2, truncated, 0, 0, {});
        CHECK(token > 1);
        iuwp::Frame rejected{};
        rejected.width = width;
        rejected.height = height;
        CHECK(snapshot(target, rejected) && rejected.renderReady.valid());
        CHECK(command(IuwpRelease, target, 0, {}, 0, 0, {}));
        CHECK(!command(IuwpDrawStatus, token, 1, {}, 0, 0, {}));
        CHECK(command(IuwpDrawRetire, token, 0, {}, 0, 0, {}));
        CHECK(!rejected.renderReady.get());
        CHECK(!rejected.signalQueued.valid() || !rejected.signalQueued.get());
    }
    return true;
}

// WebKit reuses a padded tile across commits. A reader can keep both the
// mapped IOSurfaceGetSeed word and a GPU view without opening a new port.
bool testPaddedTile(gpu::Worker& worker) {
    using Store = iuwp::IOSurfaceStore;
    constexpr uint32_t w = 1170, h = 2097, pitch = 4736, row = 4 * w;
    Guest producer, relay, consumer;
    Store src, via, dst;
    auto ids = std::make_shared<uint32_t>(0);
    for (auto store : {&src, &via, &dst}) store->setSessionCounter(ids);
    src.enableMetal(std::make_shared<gpu::Client>(worker.channel));
    dst.enableMetal(std::make_shared<gpu::Client>(worker.channel));
    Store::Output desc{};
    CHECK(!src.create(producer, surfaceDictionary(w, h, pitch), desc));
    auto id = Store::id(desc);
    auto pixels = producer.mappedPixels(descriptorAddress(desc));
    CHECK(pixels);
    std::memset(pixels, 0xa5, pitch * h);
    const auto writer = src.gpuCommand(IuwpSurfaceAttachment, id, 0, {}, w, h, {});
    CHECK(writer);
    std::shared_ptr<Store::Shared> port;
    CHECK(!src.publish(id, port));
    CHECK(!via.fromPort(relay, port, desc) && Store::id(desc) == id);
    CHECK(!via.publish(id, port));
    CHECK(!dst.fromPort(consumer, port, desc) && Store::id(desc) == id);
    CHECK(!via.release(relay, id));
    uint64_t status;
    std::memcpy(&status, desc.data() + 8, sizeof status);
    auto state = consumer.mappedPixels(status);
    CHECK(state);
    auto seed = [&] {
        uint32_t value;
        std::memcpy(&value, state + 12, sizeof value);
        return value;
    };
    auto reader = dst.gpuCommand(IuwpSurfaceAttachment, id, IUWP_GPU_SURFACE_SRGB, {}, w, h, {});
    CHECK(reader && seed() == 1);
    std::vector<uint8_t> data(row * h), result(row * h);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i + i / row);
    CHECK(src.gpuCommand(IuwpWriteAspect, writer, 0, {}, w, h, data));
    CHECK(dst.gpuCommand(IuwpReadAspect, reader, 0, {}, w, h, result));
    CHECK(bytesMatch(result, data));
    CHECK(!src.publish(id, port));
    for (uint32_t y = 0; y < h; ++y) {
        CHECK(!std::memcmp(pixels + y * pitch, data.data() + y * row, row));
        for (uint32_t x = row; x < pitch; ++x) CHECK(pixels[y * pitch + x] == 0xa5);
    }
    CHECK(seed() == 2);
    CHECK(clearResident(src, writer, {1, 1, 1, 1}));
    CHECK(seed() == 3);
    CHECK(dst.gpuCommand(IuwpReadAspect, reader, 0, {}, w, h, result));
    CHECK(std::ranges::all_of(result, [](uint8_t v) { return v == 255; }));
    CHECK(!src.gpuCommand(IuwpDrawResident, writer, 2, {}, 0, 0, {}));
    CHECK(seed() == 3);
    CHECK(src.gpuCommand(IuwpRelease, writer, 0, {}, 0, 0, {}));
    CHECK(dst.gpuCommand(IuwpRelease, reader, 0, {}, 0, 0, {}));
    return true;
}

bool runTest() {
    CHECK(testDrawable());
    gpu::Worker worker;
    CHECK(worker.channel->box().luid != 0);
    worker.channel->box().scanout = true;
    CHECK(testPaddedTile(worker));

    auto firstClient = std::make_shared<gpu::Client>(worker.channel);
    auto secondClient = std::make_shared<gpu::Client>(worker.channel);
    CHECK(firstClient->id != 0);
    CHECK(secondClient->id != 0);
    CHECK(firstClient->id != secondClient->id);

    Guest firstGuest, secondGuest;
    iuwp::IOSurfaceStore firstStore, secondStore;
    firstStore.enableMetal(firstClient);
    secondStore.enableMetal(secondClient);

    const auto dictionary = surfaceDictionary();
    iuwp::IOSurfaceStore::Output firstDescriptor{}, secondDescriptor{}, dummyDescriptor{};
    CHECK(firstStore.create(firstGuest, dictionary, firstDescriptor) == 0);
    const uint32_t firstId = iuwp::IOSurfaceStore::id(firstDescriptor);
    CHECK(firstId != 0);

    // Give the second task a different local ID for the same shared backing.
    CHECK(secondStore.create(secondGuest, dictionary, dummyDescriptor) == 0);
    const uint32_t dummyId = iuwp::IOSurfaceStore::id(dummyDescriptor);
    CHECK(dummyId != 0);
    CHECK(secondStore.fromPort(secondGuest, firstStore.share(firstId), secondDescriptor) == 0);
    const uint32_t secondId = iuwp::IOSurfaceStore::id(secondDescriptor);
    CHECK(secondId != 0);
    CHECK(secondId != firstId);
    CHECK(secondStore.trap(secondGuest, 5, dummyId, 0, 0) == 0);
    CHECK(!secondStore.view(dummyId));

    auto firstBacking = firstStore.share(firstId);
    auto secondBacking = secondStore.share(secondId);
    CHECK(firstBacking && secondBacking);
    CHECK(firstBacking->view.get() == secondBacking->view.get());
    CHECK(firstBacking->length == secondBacking->length);
    CHECK(descriptorAddress(firstDescriptor) != descriptorAddress(secondDescriptor));

    auto* firstPixels = firstGuest.mappedPixels(descriptorAddress(firstDescriptor));
    CHECK(firstPixels != nullptr);
    const auto initial = initialPattern();
    std::memcpy(firstPixels, initial.data(), initial.size());
    const auto initialView = firstStore.view(firstId);
    CHECK(initialView && initialView->displayable);
    CHECK(bytesMatch({initialView->backing.get() + initialView->layout.offset, pixelBytes}, initial));

    // Each task attaches its own local ID; both names target one broker surface.
    const uint32_t firstObject = firstStore.gpuCommand(
        IuwpSurfaceAttachment, firstId, 0, {}, width, height, {});
    const uint32_t secondObject = secondStore.gpuCommand(
        IuwpSurfaceAttachment, secondId, 0, {}, width, height, {});
    CHECK(firstObject != 0);
    CHECK(secondObject != 0);
    // A shared target must never be published as an unfinished pass.
    const auto green = gpu_test::clearData(greenColor);
    CHECK(!firstStore.gpuCommand(IuwpDrawResident, firstObject, IUWP_GPU_CONTINUE_PASS | 2,
                                 green, 0, 0, {}));
    CHECK(!firstStore.gpuCommand(IuwpDrawQueued, firstObject, 2, green, 0, 0, {}));
    std::vector<uint8_t> gpuPixels;
    CHECK(readResident(secondStore, secondObject, gpuPixels));
    CHECK(bytesMatch(gpuPixels, initial));

    // Use the same capability probe and private pass sequence as Metal.
    auto drain = [&] {
        return firstStore.gpuCommand(IuwpDrawResident, 0, IUWP_GPU_CONTINUE_PASS, {}, 0, 0, {});
    };
    CHECK(drain() == 1);
    const uint32_t dims[] = {width, height};
    const auto scratch = firstStore.gpuCommand(IuwpAttachment, 80, 0,
        {reinterpret_cast<const uint8_t*>(dims), sizeof dims}, 0, 0, {});
    CHECK(scratch);
    CHECK(firstStore.gpuCommand(IuwpDrawStatus, 0, 0, {}, 0, 0, {}) == 1);
    const auto token = firstStore.gpuCommand(IuwpDrawQueued, scratch, 2, green, 0, 0, {});
    CHECK(token > 1);
    CHECK(!secondStore.gpuCommand(IuwpDrawStatus, token, 0, {}, 0, 0, {}));
    auto status = firstStore.gpuCommand(IuwpDrawStatus, token, 0, {}, 0, 0, {});
    CHECK(status == 1 || status == 2);
    // Readback is a client barrier even without an explicit ticket wait.
    CHECK(readResident(firstStore, scratch, gpuPixels) && pixelsMatch(gpuPixels, greenColor));
    CHECK(firstStore.gpuCommand(IuwpDrawStatus, token, 1, {}, 0, 0, {}) == 1);
    CHECK(firstStore.gpuCommand(IuwpDrawRetire, token, 0, {}, 0, 0, {}));
    CHECK(!firstStore.gpuCommand(IuwpDrawStatus, token, 0, {}, 0, 0, {}));
    const auto rejected = firstStore.gpuCommand(IuwpDrawQueued, scratch, 2,
                                                std::span(green).first(1), 0, 0, {});
    CHECK(rejected > 1);
    CHECK(!firstStore.gpuCommand(IuwpDrawStatus, rejected, 1, {}, 0, 0, {}));
    CHECK(firstStore.gpuCommand(IuwpDrawRetire, rejected, 0, {}, 0, 0, {}));
    auto append = [&](Color color) {
        return firstStore.gpuCommand(IuwpDrawResident, scratch, IUWP_GPU_CONTINUE_PASS | 2,
                                     gpu_test::clearData(color), 0, 0, {});
    };
    CHECK(append(redColor) && append(greenColor));
    CHECK(drain() == 1);
    CHECK(readResident(firstStore, scratch, gpuPixels) && pixelsMatch(gpuPixels, greenColor));
    CHECK(append(magentaColor));
    CHECK(readResident(firstStore, scratch, gpuPixels) && pixelsMatch(gpuPixels, magentaColor));

    // A resident clear dirties the shared backing without immediately changing
    // the CPU mapping. Explicit Lock downloads through the real store trap.
    CHECK(append(greenColor));
    CHECK(clearResident(firstStore, firstObject, redColor));
    CHECK(readResident(secondStore, secondObject, gpuPixels) && pixelsMatch(gpuPixels, redColor));
    CHECK(readResident(firstStore, scratch, gpuPixels) && pixelsMatch(gpuPixels, greenColor));
    const auto finalDraw = firstStore.gpuCommand(IuwpDrawQueued, scratch, 2, green, 0, 0, {});
    CHECK(finalDraw > 1);
    CHECK(firstStore.gpuCommand(IuwpRelease, scratch, 0, {}, 0, 0, {}));
    CHECK(!firstStore.gpuCommand(IuwpDrawQueued, scratch, 2, green, 0, 0, {}));
    CHECK(firstStore.gpuCommand(IuwpDrawStatus, finalDraw, 1, {}, 0, 0, {}) == 1);
    CHECK(firstStore.gpuCommand(IuwpDrawRetire, finalDraw, 0, {}, 0, 0, {}));
    CHECK(!firstStore.gpuCommand(IuwpRelease, scratch, 0, {}, 0, 0, {}));
    CHECK(bytesMatch({firstStore.view(firstId)->backing.get(), pixelBytes}, initial));
    CHECK(firstStore.trap(firstGuest, 2, firstId, 0, seedOutA) == 0);
    uint32_t generation = 2; // Initial contents followed by the first resident clear.
    CHECK(firstGuest.seed(seedOutA) == generation);
    CHECK(backingMatches(firstPixels, redColor));
    CHECK(!firstStore.view(firstId)->displayable);
    CHECK(!secondStore.view(secondId)->displayable);
    CHECK(secondStore.trap(secondGuest, 2, secondId, 0, seedOutB) == iuwp::IOSurfaceStore::busy);
    CHECK(secondStore.trap(secondGuest, 3, secondId, 0, seedOutB) == iuwp::IOSurfaceStore::bad);
    uint64_t lockedTicket = 0x55aa;
    CHECK(!firstStore.scanoutTicket(firstId, lockedTicket) && lockedTicket == 0x55aa);
    CHECK(secondStore.gpuCommand(IuwpReadAspect, secondObject, 0, {}, width, height, gpuPixels) == 0);

    // Publish CPU edits without dropping the writer lock. Readers may bind
    // the backing once the producer releases the lock.
    const auto cpu = cpuPattern();
    std::memcpy(firstPixels, cpu.data(), cpu.size());
    std::shared_ptr<iuwp::IOSurfaceStore::Shared> published;
    CHECK(!firstStore.publish(firstId, published) && published == firstBacking);
    CHECK(!firstStore.view(firstId)->displayable);
    CHECK(firstStore.trap(firstGuest, 3, firstId, 0, seedOutB) == 0);
    ++generation; // CPU write unlock.
    CHECK(firstGuest.seed(seedOutB) == generation);
    CHECK(firstStore.view(firstId)->displayable);
    CHECK(readResident(secondStore, secondObject, gpuPixels));
    CHECK(bytesMatch(gpuPixels, cpu));
    CHECK(readResident(firstStore, firstObject, gpuPixels));
    CHECK(bytesMatch(gpuPixels, cpu));

    // A write through the second client dirties the same backing. The first
    // task explicitly locks it, downloads the GPU result, and leaves it intact.
    CHECK(clearResident(secondStore, secondObject, greenColor));
    CHECK(bytesMatch({firstStore.view(firstId)->backing.get(), pixelBytes}, cpu));
    CHECK(firstStore.trap(firstGuest, 2, firstId, 0, seedOutA) == 0);
    ++generation; // Second client's clear.
    CHECK(firstGuest.seed(seedOutA) == generation);
    CHECK(backingMatches(firstPixels, greenColor));
    CHECK(firstStore.trap(firstGuest, 3, firstId, 1, seedOutB) == 0);
    CHECK(firstGuest.seed(seedOutB) == generation); // Read-only unlock.

    // scanoutTicket is an immutable GPU snapshot. The live backing is changed
    // after ticket creation, while BootPanel carries and Worker.take redeems it.
    uint64_t ticket = 0;
    CHECK(firstStore.scanoutTicket(firstId, ticket));
    CHECK(ticket != 0);
    CHECK(clearResident(firstStore, firstObject, magentaColor));
    CHECK(backingMatches(firstPixels, greenColor));

    const iuwp::Display display{width, height, 1};
    iuwp::system_process::BootPanel panel(display, nullptr, iuwp::system_process::BootPanel::Input::test);
    iuwp::system_process::BootPanel producer(display, panel.handle(), iuwp::system_process::BootPanel::Input::test);
    iuwp::system_process::BootPanel::Stamp stamp{13, 23, 1, firstId, 0}, shown{};
    iuwp::Frame submitted{};
    submitted.width = width;
    submitted.height = height;
    submitted.gpuTicket = ticket;
    CHECK(producer.publish(submitted, stamp));
    CHECK(stamp.sequence == 1);
    CHECK(stamp.epoch == 1);

    iuwp::Frame taken{};
    CHECK(panel.take(taken, shown));
    CHECK(taken.width == width);
    CHECK(taken.height == height);
    CHECK(taken.bgra.empty());
    CHECK(taken.gpuTicket == ticket);
    CHECK(taken.boot.pid == 13 && taken.boot.version == 23);
    CHECK(taken.boot.token == 1 && taken.boot.surface == firstId);
    CHECK(taken.boot.sequence == 1 && taken.boot.epoch == 1);
    CHECK(shown.sequence == 1 && shown.epoch == 1);
    CHECK(!panel.take(taken, shown));

    iuwp::Frame evidence{};
    CHECK(worker.take(taken, &evidence, gpu::Worker::Consumer::presentation));
    CHECK(!taken.sharedFenceHandle && !taken.producerValue);
    CHECK(taken.bgra.empty() && evidence.boot.sequence == shown.sequence);
    CHECK(pixelsMatch(evidence.bgra, greenColor));
    CHECK(!evidence.variedBootRGB());
    CHECK(taken.gpuTicket == 0);
    CHECK(taken.adapterLuid == worker.channel->box().luid);
    std::vector<uint8_t> staged;
    CHECK(readSharedD3D11(taken, staged));
    CHECK(pixelsMatch(staged, greenColor));

    // Exercise the real DirectComposition consumer on a hidden HWND. The GPU
    // ticket is copied on the selected adapter without touching CPU pixels.
    iuwp::Frame gpuFrame = taken;
    HiddenWindow testWindow;
    CHECK(testWindow.handle != nullptr);
    CHECK(!IsWindowVisible(testWindow.handle));
    RECT client{};
    CHECK(GetClientRect(testWindow.handle, &client));
    CHECK(client.right == width && client.bottom == height);
    iuwp::CompositionLayers layers;
    layers.enabled = true;
    CHECK(paintComposition(layers, testWindow.handle, gpuFrame));
    CHECK(layers.committedFrame());
    CHECK(layers.uploadBytes() == 0);
    std::fprintf(stderr, "system_gpu_panel: DComp GPU commit upload=%zu backend=%s\n", layers.uploadBytes(), layers.usingD3D12() ? "d3d12" : "d3d11");

    // A CPU fallback frame reuses the window's composition target and uploads
    // through the normal BGRA path before a new ticket switches it back.
    iuwp::Frame cpuFrame{};
    cpuFrame.width = width;
    cpuFrame.height = height;
    cpuFrame.bgra.assign(cpu.begin(), cpu.end());
    layers.replace(gpuFrame, cpuFrame);
    CHECK(paintComposition(layers, testWindow.handle, cpuFrame));
    CHECK(layers.committedFrame());
    CHECK(layers.uploadBytes() == pixelBytes);
    std::fprintf(stderr, "system_gpu_panel: DComp CPU fallback commit upload=%zu\n", layers.uploadBytes());

    uint64_t returnTicket = 0;
    CHECK(clearResident(firstStore, firstObject, redColor));
    CHECK(firstStore.scanoutTicket(firstId, returnTicket));
    CHECK(returnTicket != 0);
    iuwp::Frame returned{};
    returned.width = width;
    returned.height = height;
    returned.gpuTicket = returnTicket;
    CHECK(worker.take(returned, nullptr, gpu::Worker::Consumer::presentation));
    CHECK(returned.producerValue == (returned.sharedFenceHandle ? returnTicket : 0));
    CHECK(returned.gpuTicket == 0);
    CHECK(returned.adapterLuid == worker.channel->box().luid);
    iuwp::Frame returnedFrame = returned;
    layers.replace(cpuFrame, returnedFrame);
    CHECK(paintComposition(layers, testWindow.handle, returnedFrame));
    CHECK(layers.committedFrame());
    CHECK(layers.uploadBytes() == 0);
    std::fprintf(stderr, "system_gpu_panel: DComp return-to-GPU commit upload=%zu\n", layers.uploadBytes());
    std::vector<uint8_t> returnedPixels;
    CHECK(readSharedD3D11(returned, returnedPixels));
    CHECK(pixelsMatch(returnedPixels, redColor));

    // The backing advanced through the return ticket without altering the
    // first redeemed snapshot. A final explicit CPU lock/upload reconciles the
    // live backing and seed.
    CHECK(firstStore.trap(firstGuest, 2, firstId, 0, seedOutA) == 0);
    generation += 2; // Magenta and red draws, independent of ticket redemption.
    CHECK(firstGuest.seed(seedOutA) == generation);
    CHECK(backingMatches(firstPixels, redColor));
    CHECK(firstStore.trap(firstGuest, 3, firstId, 0, seedOutB) == 0);
    ++generation;
    CHECK(firstGuest.seed(seedOutB) == generation);
    CHECK(readResident(secondStore, secondObject, gpuPixels));
    CHECK(pixelsMatch(gpuPixels, redColor));
    CHECK(!secondStore.gpuCommand(IuwpSurfaceAttachment, secondId, 82, {}, width, height, {}));
    const auto srgb = secondStore.gpuCommand(
        IuwpSurfaceAttachment, secondId, IUWP_GPU_SURFACE_SRGB, {}, width, height, {});
    CHECK(srgb != 0);
    CHECK(clearResident(secondStore, srgb, {0.5, 0.25, 0, 0.5}));
    CHECK(firstStore.trap(firstGuest, 2, firstId, 0, seedOutA) == 0);
    CHECK(backingMatches(firstPixels, {188./255, 137./255, 0, 0.5}));
    CHECK(firstStore.trap(firstGuest, 3, firstId, 0, seedOutB) == 0);
    CHECK(secondStore.gpuCommand(IuwpRelease, srgb, 0, {}, 0, 0, {}));

    // A CPU compositor only synchronizes imported pixels. Importing a surface
    // grants neither a guest Metal object nor a direct scanout ticket.
    Guest cpuGuest;
    iuwp::IOSurfaceStore cpuStore;
    auto sync = std::make_shared<gpu::Client>(worker.channel, gpu::Client::Start::firstCommand);
    cpuStore.enableSurfaceSync(sync);
    iuwp::IOSurfaceStore::Output descriptor{};
    CHECK(cpuStore.fromPort(cpuGuest, firstBacking, descriptor) == 0);
    const auto cpuId = iuwp::IOSurfaceStore::id(descriptor);
    uint64_t noTicket = 0;
    CHECK(!cpuStore.gpuCommand(IuwpSurfaceAttachment, cpuId, 0, {}, width, height, {}));
    CHECK(cpuStore.scanoutTicket(cpuId, noTicket) && !noTicket && !sync->id);
    CHECK(clearResident(secondStore, secondObject, redColor));
    // A Mach recipient can read the shared mapping before its first CPU lock.
    CHECK(!secondStore.publish(secondId, published) && published == secondBacking);
    CHECK(backingMatches(firstPixels, redColor));
    CHECK(!sync->id);
    CHECK(clearResident(secondStore, secondObject, redColor));
    std::vector<uint8_t> readback;
    CHECK(cpuStore.snapshot(cpuId, width, height, readback) == 0);
    CHECK(sync->id && pixelsMatch(readback, redColor));
    CHECK(cpuStore.trap(cpuGuest, 2, cpuId, 0, 0) == 0);
    auto* cpuPixels = cpuGuest.mappedPixels(descriptorAddress(descriptor));
    CHECK(cpuPixels != nullptr);
    std::memcpy(cpuPixels, cpu.data(), cpu.size());
    CHECK(cpuStore.trap(cpuGuest, 3, cpuId, 0, 0) == 0);
    CHECK(readResident(secondStore, secondObject, gpuPixels) && bytesMatch(gpuPixels, cpu));
    CHECK(cpuStore.trap(cpuGuest, 5, cpuId, 0, 0) == 0);
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wstring_view(argv[1]) == L"--gpu-worker")
        return iuwp::gpu::runWorker(argc, argv);
    try {
        if (!runTest()) return 1;
        std::puts("system_gpu_panel: GPU IOSurface/BootPanel/DirectComposition integration passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "system_gpu_panel: %s\n", error.what());
        return 125;
    }
}

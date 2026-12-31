// SPDX-License-Identifier: GPL-3.0-or-later
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/windows/gpu_process.hpp"
#include <array>
#include "gpu_color.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace {

namespace gpu = iuwp::gpu;

constexpr uint32_t width = 8;
constexpr uint32_t height = 4;
constexpr size_t rowBytes = size_t(width) * 4;
constexpr size_t pixelBytes = rowBytes * height;

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::fprintf(stderr, "system_gpu: check failed at line %d: %s\n", __LINE__, #expr); \
        return false; \
    } \
} while (false)

using gpu_test::Color;

constexpr Color firstColor{0.25, 0.50, 0.75, 1.00};
constexpr Color secondColor{0.75, 0.25, 0.50, 1.00};
constexpr Color thirdColor{0.50, 0.75, 0.25, 1.00};
constexpr Color fourthColor{0.75, 0.50, 0.25, 1.00};
constexpr Color fifthColor{0.25, 0.75, 0.50, 1.00};

bool pixelsMatch(std::span<const uint8_t> pixels, Color color) {
    if (pixels.size() != pixelBytes) return false;
    const auto expected = expectedBgra(color);
    for (size_t offset = 0; offset < pixels.size(); offset += 4) {
        for (size_t component = 0; component < expected.size(); ++component) {
            if (std::abs(int(pixels[offset + component]) - int(expected[component])) > 2) {
                std::fprintf(stderr,
                             "system_gpu: pixel %zu BGRA=(%u,%u,%u,%u), expected=(%u,%u,%u,%u)\n",
                             offset / 4, pixels[offset], pixels[offset + 1], pixels[offset + 2],
                             pixels[offset + 3], expected[0], expected[1], expected[2], expected[3]);
                return false;
            }
        }
    }
    return true;
}

bool clear(gpu::Client& client, uint32_t object, Color color) {
    gpu::Request request{};
    request.op = IuwpDrawResident;
    request.a = object;
    request.b = 2; // MTL::LoadAction::Clear, followed by the 32-byte double[4] value.
    const auto data = clearData(color);
    const auto reply = client.command(request, data);
    if (reply.result != 1) {
        std::fprintf(stderr, "system_gpu: resident clear returned %u\n", reply.result);
        return false;
    }
    return true;
}

bool readResident(gpu::Client& client, uint32_t object, std::vector<uint8_t>& pixels,
                  size_t pitch = 0) {
    gpu::Request request{};
    request.op = IuwpReadAspect;
    request.a = object;
    request.b = 0; // Color aspect, four bytes per pixel.
    request.width = width;
    request.height = height;
    if (!pitch) pitch = rowBytes;
    pixels.assign(pitch * height, 0xa5);
    const auto reply = client.command(request, {}, pixels, pitch);
    if (reply.result != 1) {
        std::fprintf(stderr, "system_gpu: resident readback returned %u\n", reply.result);
        return false;
    }
    if (pitch != rowBytes) {
        for (uint32_t y = 0; y < height; ++y)
            for (size_t x = rowBytes; x < pitch; ++x)
                if (pixels[size_t(y) * pitch + x] != 0xa5) return false;
        std::vector<uint8_t> tight(pixelBytes);
        for (uint32_t y = 0; y < height; ++y)
            std::memcpy(tight.data() + size_t(y) * rowBytes,
                        pixels.data() + size_t(y) * pitch, rowBytes);
        pixels = std::move(tight);
    }
    return true;
}

bool checkResident(gpu::Client& client, uint32_t object, Color color, size_t pitch = 0) {
    std::vector<uint8_t> pixels;
    CHECK(readResident(client, object, pixels, pitch));
    CHECK(pixelsMatch(pixels, color));
    return true;
}

uint64_t snapshot(gpu::Client& client, uint64_t key) {
    gpu::Request request{};
    request.op = gpu::snapshot;
    request.key = key;
    request.width = width;
    request.height = height;
    const auto reply = client.command(request);
    if (reply.result != 1 || !reply.value) {
        std::fprintf(stderr, "system_gpu: snapshot returned result=%u value=%llu\n", reply.result,
                     static_cast<unsigned long long>(reply.value));
        return 0;
    }
    return reply.value;
}

bool readSharedD3D11(const iuwp::Frame& frame, std::vector<uint8_t>& pixels) {
    CHECK(frame.sharedTexture != nullptr);
    CHECK(frame.adapterLuid != 0);

    gpu::ComPtr<ID3D11Device> device;
    gpu::ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = iuwp::createAdapterDevice(frame.adapterLuid, device.GetAddressOf(), context.GetAddressOf());
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu: createAdapterDevice failed: 0x%08lx\n", hr);
        return false;
    }

    gpu::ComPtr<ID3D11Device1> device1;
    hr = device.As(&device1);
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu: ID3D11Device1 unavailable: 0x%08lx\n", hr);
        return false;
    }
    gpu::ComPtr<ID3D11Texture2D> shared;
    hr = device1->OpenSharedResource1(reinterpret_cast<HANDLE>(frame.sharedTexture.get()),
                                      IID_PPV_ARGS(shared.GetAddressOf()));
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu: OpenSharedResource1 failed: 0x%08lx\n", hr);
        return false;
    }

    D3D11_TEXTURE2D_DESC source{};
    shared->GetDesc(&source);
    CHECK(source.Width == frame.width);
    CHECK(source.Height == frame.height);
    CHECK(source.MipLevels == 1);
    CHECK(source.ArraySize == 1);
    CHECK(source.SampleDesc.Count == 1);
    CHECK(source.Format == DXGI_FORMAT_B8G8R8A8_UNORM);

    D3D11_TEXTURE2D_DESC staging = source;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    gpu::ComPtr<ID3D11Texture2D> copy;
    hr = device->CreateTexture2D(&staging, nullptr, copy.GetAddressOf());
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu: staging texture creation failed: 0x%08lx\n", hr);
        return false;
    }
    CHECK(iuwp::waitSharedProducer(device.Get(), context.Get(), frame.sharedFenceHandle.get(), frame.producerValue));
    context->CopyResource(copy.Get(), shared.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        std::fprintf(stderr, "system_gpu: staging map failed: 0x%08lx\n", hr);
        return false;
    }
    const auto row = size_t(frame.width) * 4;
    const bool pitchOk = mapped.RowPitch >= row && mapped.pData != nullptr;
    if (pitchOk) {
        pixels.resize(row * frame.height);
        for (uint32_t y = 0; y < frame.height; ++y)
            std::memcpy(pixels.data() + y * row,
                        static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, row);
    }
    context->Unmap(copy.Get(), 0);
    CHECK(pitchOk);
    return true;
}

bool takeAndCheck(gpu::Worker& worker, uint64_t ticket, Color color) {
    iuwp::Frame frame{};
    frame.width = width;
    frame.height = height;
    frame.gpuTicket = ticket;
    CHECK(worker.take(frame));
    CHECK(frame.adapterLuid == worker.channel->box().luid);
    std::vector<uint8_t> pixels;
    CHECK(readSharedD3D11(frame, pixels));
    CHECK(pixelsMatch(pixels, color));
    return true;
}

bool testMalformed(gpu::Worker& worker, gpu::Client& firstClient, uint32_t object, uint64_t key) {
    gpu::Request capture{gpu::acquire, 0, 0, width, height};
    capture.key = key;
    capture.queueWait = true;
    CHECK(!capture.valid());
    gpu::Request newSurface{gpu::createSurface, 0, 0, width, height};
    newSurface.key = key;
    CHECK(!newSurface.valid());
    // Requests rejected by local validation never enter the worker mailbox.
    CHECK(worker.channel->call(gpu::Request{}).result == 0);

    gpu::Request zeroWidth{};
    zeroWidth.op = IuwpSurfaceAttachment;
    zeroWidth.width = 0;
    zeroWidth.height = height;
    zeroWidth.client = firstClient.id;
    CHECK(worker.channel->call(zeroWidth).result == 0);

    gpu::Request oversized{};
    oversized.op = IuwpReadAspect;
    oversized.a = object;
    oversized.width = IUWP_GPU_MAX_DIMENSION + 1;
    oversized.height = 1;
    oversized.client = firstClient.id;
    CHECK(worker.channel->call(oversized).result == 0);

    // A resident clear requires exactly one clear header and a finite value.
    gpu::Request resident{};
    resident.op = IuwpDrawResident;
    resident.a = object;
    resident.b = 2;
    const auto valid = clearData(firstColor);
    CHECK(firstClient.command(resident, std::span<const uint8_t>(valid.data(), 31)).result == 0);
    const std::array<double, 4> nonfinite{
        std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0, 1.0};
    const auto invalid = std::bit_cast<std::array<uint8_t, 32>>(nonfinite);
    CHECK(firstClient.command(resident, invalid).result == 0);
    resident.a = object + 1000;
    CHECK(firstClient.command(resident, valid).result == 0);

    // Wrong dimensions on an existing surface, bad readback stride and a bad key.
    gpu::Request rebound{};
    rebound.op = IuwpSurfaceAttachment;
    rebound.key = key;
    rebound.width = width + 1;
    rebound.height = height;
    CHECK(firstClient.command(rebound).result == 0);

    gpu::Request read{};
    read.op = IuwpReadAspect;
    read.a = object;
    read.b = 0;
    read.width = width;
    read.height = height;
    std::vector<uint8_t> pixels(pixelBytes);
    CHECK(firstClient.command(read, {}, pixels, rowBytes - 1).result == 0);

    gpu::Request missing{};
    missing.op = gpu::snapshot;
    missing.key = key + 1000;
    missing.width = width;
    missing.height = height;
    CHECK(firstClient.command(missing).result == 0);
    return true;
}

bool testWrongClient(gpu::Worker& worker, gpu::Client& firstClient, uint32_t object, uint64_t key) {
    const uint64_t unknown = firstClient.id + 0x10000;
    const auto data = clearData(firstColor);

    gpu::Request draw{};
    draw.op = IuwpDrawResident;
    draw.a = object;
    draw.b = 2;
    draw.client = unknown;
    CHECK(worker.channel->call(draw, data).result == 0);

    gpu::Request bind{};
    bind.op = IuwpSurfaceAttachment;
    bind.key = key;
    bind.width = width;
    bind.height = height;
    bind.client = unknown;
    CHECK(worker.channel->call(bind).result == 0);

    gpu::Request close{};
    close.op = gpu::close;
    close.client = unknown;
    CHECK(worker.channel->call(close).result == 0);
    return true;
}

bool runTest() {
    const auto configured = gpu::bridgePath();
    const auto resolved = gpu::systemBridgePath();
    CHECK(resolved.is_absolute() && std::filesystem::is_regular_file(resolved));
    if (configured.empty()) {
        CHECK(resolved.filename() == L"wsm_reims.dll");
        CHECK(gpu::bridgePath().empty()); // The standalone application setting is unchanged.
    } else {
        CHECK(resolved == configured);
    }
    gpu::Worker worker;
    CHECK(worker.channel->box().luid != 0);
    CHECK(worker.probeClear());
    CHECK(worker.channel->box().name[0] != '\0');

    gpu::Client firstClient(worker.channel);
    gpu::Client secondClient(worker.channel);
    CHECK(firstClient.id != 0);
    CHECK(secondClient.id != 0);
    CHECK(firstClient.id != secondClient.id);
    {
        gpu::Client unused(worker.channel, gpu::Client::Start::firstCommand);
        gpu::Client demand(worker.channel, gpu::Client::Start::firstCommand);
        CHECK(!unused.id && !demand.id);
        gpu::Request request{IuwpSurfaceAttachment, 0, 0, width, height};
        const auto object = demand.command(request).result;
        CHECK(object && demand.id && demand.id != firstClient.id && demand.id != secondClient.id);
        auto id = demand.id;
        demand.command({IuwpRelease, object});
        CHECK(id == demand.id && !unused.id);
    }
    {
        gpu::Client demand(worker.channel, gpu::Client::Start::firstCommand);
        CHECK(!demand.command({IuwpRelease, 123}).result && demand.id);
        auto id = demand.id;
        const uint32_t dims[] = {width, height};
        std::array<uint32_t, gpu::PrivateResources::limit + 1> targets{};
        for (auto& target : targets) {
            target = demand.command({IuwpAttachment, 80},
                {reinterpret_cast<const uint8_t*>(dims), sizeof dims}).result;
            CHECK(target && demand.id == id);
        }
        // Filling the retirement batch must make progress on the next release.
        for (auto target : targets) CHECK(demand.command({IuwpRelease, target}).result);
        CHECK(worker.channel->box().releaseCount == gpu::PrivateResources::limit);
        CHECK(!demand.command({IuwpRelease, targets.front()}).result);
        CHECK(!demand.command({IuwpRelease, targets.back()}).result);
    }
    // A view changes shader colour conversion, never the backing bytes.
    for (bool srgbFirst : {false, true}) {
        gpu::Request request{IuwpSurfaceAttachment, 0, 82, width, height};
        CHECK(!request.valid());
        request.b = srgbFirst ? IUWP_GPU_SURFACE_SRGB : 0;
        const auto initial = firstClient.command(request);
        CHECK(initial.result && initial.value);
        request.key = initial.value;
        request.b = srgbFirst ? 0 : IUWP_GPU_SURFACE_SRGB;
        const auto other = secondClient.command(request);
        CHECK(other.result && other.value == initial.value);
        auto& writer = srgbFirst ? firstClient : secondClient;
        auto& reader = srgbFirst ? secondClient : firstClient;
        const auto srgb = srgbFirst ? initial.result : other.result;
        const auto linear = srgbFirst ? other.result : initial.result;
        CHECK(clear(writer, srgb, {0.5, 0.25, 0, 0.5}));
        CHECK(checkResident(reader, linear, {188./255, 137./255, 0, 0.5}));
        CHECK(clear(reader, linear, firstColor));
        CHECK(checkResident(writer, srgb, firstColor));
        CHECK(writer.command({IuwpRelease, srgb}).result);
        CHECK(reader.command({IuwpRelease, linear}).result);
    }
    // Two tightly packed mip levels. Reject a short final row for every format.
    for (uint32_t format : {1u, 10u, 20u, 30u, 70u, 80u, 81u, 115u}) {
        const size_t stride = format <= 10 ? 1 : format <= 30 ? 2 : format == 115 ? 8 : 4;
        std::vector<uint8_t> data((width * height + width * height / 4) * stride);
        gpu::Request sample{};
        sample.op = IuwpSampleTexture;
        sample.a = width | (height << 16);
        sample.b = format | (2u << 16);
        CHECK(!firstClient.command(sample, std::span(data).first(data.size() - 1)).result);
        const auto handle = firstClient.command(sample, data).result;
        CHECK(handle);
        gpu::Request drop{};
        drop.op = IuwpRelease;
        drop.a = handle;
        firstClient.command(drop);
    }

    gpu::Request attach{};
    attach.op = IuwpSurfaceAttachment;
    attach.width = width;
    attach.height = height;
    const auto firstBind = firstClient.command(attach);
    CHECK(firstBind.result != 0);
    CHECK(firstBind.value != 0);
    const uint32_t firstObject = firstBind.result;
    const uint64_t key = firstBind.value;

    CHECK(testMalformed(worker, firstClient, firstObject, key));
    CHECK(clear(firstClient, firstObject, firstColor));
    CHECK(checkResident(firstClient, firstObject, firstColor));
    // A padded read must copy rows tightly and leave the caller's extra bytes alone.
    CHECK(checkResident(firstClient, firstObject, firstColor, rowBytes + 16));

    // Rebind the broker surface to an independent client and its local name.
    gpu::Request rebind{};
    rebind.op = IuwpSurfaceAttachment;
    rebind.key = key;
    rebind.width = width;
    rebind.height = height;
    const auto secondBind = secondClient.command(rebind);
    CHECK(secondBind.result != 0);
    CHECK(secondBind.value == key);
    const uint32_t secondObject = secondBind.result;

    CHECK(testWrongClient(worker, firstClient, firstObject, key));
    CHECK(checkResident(firstClient, firstObject, firstColor));
    CHECK(checkResident(secondClient, secondObject, firstColor));

    // Both clients render into the same imported image and read the other's result.
    CHECK(clear(secondClient, secondObject, secondColor));
    CHECK(checkResident(firstClient, firstObject, secondColor));
    CHECK(checkResident(secondClient, secondObject, secondColor));
    CHECK(clear(firstClient, firstObject, thirdColor));
    CHECK(checkResident(secondClient, secondObject, thirdColor));
    CHECK(clear(secondClient, secondObject, fourthColor));
    CHECK(checkResident(firstClient, firstObject, fourthColor));
    CHECK(clear(firstClient, firstObject, fifthColor));
    CHECK(checkResident(secondClient, secondObject, fifthColor));

    // Four unclaimed snapshots exceed the broker's three-frame window. The
    // oldest ticket is skipped, while the remaining immutable copies survive
    // later rendering and are opened through D3D11 for actual pixel checks.
    const uint64_t firstTicket = snapshot(firstClient, key);
    CHECK(firstTicket != 0);
    CHECK(clear(secondClient, secondObject, thirdColor));
    const uint64_t secondTicket = snapshot(secondClient, key);
    CHECK(secondTicket > firstTicket);
    CHECK(clear(firstClient, firstObject, fourthColor));
    const uint64_t thirdTicket = snapshot(firstClient, key);
    CHECK(thirdTicket > secondTicket);
    CHECK(clear(secondClient, secondObject, fifthColor));
    const uint64_t fourthTicket = snapshot(secondClient, key);
    CHECK(fourthTicket > thirdTicket);

    CHECK(clear(firstClient, firstObject, firstColor));
    CHECK(checkResident(secondClient, secondObject, firstColor));

    iuwp::Frame stale{};
    stale.width = width;
    stale.height = height;
    stale.gpuTicket = firstTicket;
    CHECK(!worker.take(stale));
    CHECK(stale.sharedTexture == nullptr);
    CHECK(stale.adapterLuid == 0);

    CHECK(takeAndCheck(worker, secondTicket, thirdColor));
    CHECK(takeAndCheck(worker, thirdTicket, fourthColor));
    CHECK(takeAndCheck(worker, fourthTicket, fifthColor));

    iuwp::Frame redeemed{};
    redeemed.width = width;
    redeemed.height = height;
    redeemed.gpuTicket = secondTicket;
    CHECK(!worker.take(redeemed));

    // Keep all display leases alive, as if the flip chain had not yet
    // retired. Exhaustion must produce an independent one-shot frame.
    worker.channel->box().scanout = true;
    CHECK(takeAndCheck(worker, snapshot(firstClient, key), firstColor));
    auto take = [&](iuwp::Frame& frame) {
        frame.width = width;
        frame.height = height;
        frame.gpuTicket = snapshot(firstClient, key);
        return worker.take(frame);
    };
    std::array<iuwp::Frame, gpu::scanoutSlots> held{};
    for (auto& frame : held) {
        CHECK(take(frame));
        CHECK(frame.allowSharedReuse && frame.allowSharedReuse->load());
    }
    CHECK(clear(firstClient, firstObject, thirdColor));
    iuwp::Frame overflow{};
    CHECK(take(overflow) && !overflow.allowSharedReuse);
    std::vector<uint8_t> pixels;
    CHECK(readSharedD3D11(overflow, pixels) && pixelsMatch(pixels, thirdColor));
    auto retired = held.front().sharedTexture.get();
    held.front() = {};
    // The next successful acquire advertises newly available slots.
    CHECK(takeAndCheck(worker, snapshot(firstClient, key), thirdColor));
    iuwp::Frame recycled{};
    CHECK(take(recycled) && recycled.sharedTexture.get() == retired);
    CHECK(readSharedD3D11(recycled, pixels) && pixelsMatch(pixels, thirdColor));
    for (size_t i = 1; i < held.size(); ++i)
        CHECK(readSharedD3D11(held[i], pixels) && pixelsMatch(pixels, firstColor));
    // Rotate with only one available slot. Its old import must be replaced
    // while every other lease remains usable at the original dimensions.
    recycled.sharedTexture.reset();
    CHECK(takeAndCheck(worker, snapshot(firstClient, key), thirdColor));
    const auto rotated = firstClient.command({IuwpSurfaceAttachment, 0, 0, height, width});
    CHECK(rotated.result && rotated.value && clear(firstClient, rotated.result, secondColor));
    gpu::Request rotatedCopy{gpu::snapshot, 0, 0, height, width};
    rotatedCopy.key = rotated.value;
    iuwp::Frame portrait{};
    portrait.width = height;
    portrait.height = width;
    portrait.gpuTicket = firstClient.command(rotatedCopy).value;
    const auto timelineValue = portrait.gpuTicket;
    CHECK(worker.take(portrait, nullptr, gpu::Worker::Consumer::presentation));
    CHECK(portrait.allowSharedReuse);
    CHECK(portrait.producerValue == (portrait.sharedFenceHandle ? timelineValue : 0));
    CHECK(readSharedD3D11(portrait, pixels) && pixelsMatch(pixels, secondColor));
    CHECK(readSharedD3D11(held.back(), pixels) && pixelsMatch(pixels, firstColor));
    CHECK(firstClient.command({IuwpRelease, rotated.result}).result);
    // A compositor without a retirement fence permanently vetoes reuse.
    CHECK(recycled.allowSharedReuse);
    recycled.allowSharedReuse->store(false);
    held = {};
    CHECK(takeAndCheck(worker, snapshot(firstClient, key), thirdColor));
    iuwp::Frame fallback{};
    CHECK(take(fallback) && !fallback.allowSharedReuse);
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wstring_view(argv[1]) == L"--gpu-worker")
        return iuwp::gpu::runWorker(argc, argv);
    try {
        if (!runTest()) return 1;
        std::puts("system_gpu: GPU process integration passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "system_gpu: %s\n", error.what());
        return 125;
    }
}

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <span>

namespace iuwp {
// Application-local output. All COM calls, including release, run on the
// guest execution thread. The shared engine handles endpoint conversion.
class AudioOutput {
    template<class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    Ptr<IAudioClient> client;
    Ptr<IAudioRenderClient> render;
    Ptr<IAudioClock> clock;
    UINT32 rate = 0, capacity = 0;
    UINT64 frequency = 0, submitted = 0;
    bool initialized = false, playing = false, trace;

    HRESULT open(UINT32 hz) {
        if (!initialized) {
            auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return hr;
            initialized = SUCCEEDED(hr);
        }
        Ptr<IMMDeviceEnumerator> devices;
        Ptr<IMMDevice> endpoint;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&devices));
        if (FAILED(hr)) return hr;
        if (FAILED(hr = devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &endpoint))) return hr;
        if (FAILED(hr = endpoint->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                            reinterpret_cast<void**>(client.GetAddressOf())))) return hr;
        WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, hz, hz * 8, 8, 32, 0};
        constexpr DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        // Request the shared engine's minimum buffer. Query its actual size.
        if (FAILED(hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format, nullptr))) return hr;
        if (FAILED(hr = client->GetBufferSize(&capacity))) return hr;
        if (FAILED(hr = client->GetService(IID_PPV_ARGS(&render)))) return hr;
        if (FAILED(hr = client->GetService(IID_PPV_ARGS(&clock)))) return hr;
        if (FAILED(hr = clock->GetFrequency(&frequency))) return hr;
        if (!capacity || !frequency) return E_FAIL;
        rate = hz;
        if (trace) std::fprintf(stderr, "audio WASAPI rate=%u capacity=%u clock_hz=%llu\n", hz, capacity, frequency);
        return S_OK;
    }
    void close() {
        if (playing) {
            if (trace) {
                UINT64 pos = 0;
                const auto hr = clock->GetPosition(&pos, nullptr);
                std::fprintf(stderr, "audio WASAPI submitted=%llu position=%llu clock_status=%lx\n",
                             submitted, pos, static_cast<unsigned long>(hr));
            }
            client->Stop();
        }
        clock.Reset();
        render.Reset();
        client.Reset();
        submitted = 0;
        playing = false;
        rate = capacity = 0;
    }
    int fail(HRESULT hr) {
        if (trace) std::fprintf(stderr, "audio WASAPI error=%lx\n", static_cast<unsigned long>(hr));
        close();
        return -1;
    }
public:
    explicit AudioOutput(bool tracing) : trace(tracing) {}
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;
    ~AudioOutput() {
        close();
        if (initialized) CoUninitialize();
    }
    // Empty input queries available frames. A zero rate releases the stream.
    // A short write leaves the suffix with the caller, never waits on the device.
    int transfer(UINT32 hz, std::span<const float> stereo) {
        if (!hz && stereo.empty()) { close(); return 0; }
        if (hz < 8000 || hz > 192000 || stereo.size() % 2 || (rate && rate != hz)) return -1;
        HRESULT hr;
        if (!client && FAILED(hr = open(hz))) return fail(hr);
        UINT32 queued = 0;
        if (FAILED(hr = client->GetCurrentPadding(&queued))) return fail(hr);
        if (queued > capacity) return fail(E_UNEXPECTED);
        UINT32 room = capacity - queued;
        if (stereo.empty() || !room) return int(room);
        const auto frames = UINT32(std::min<size_t>(stereo.size() / 2, room));
        BYTE* dest = nullptr;
        if (FAILED(hr = render->GetBuffer(frames, &dest))) return fail(hr);
        auto samples = reinterpret_cast<float*>(dest);
        for (size_t i = 0; i < size_t(frames) * 2; ++i) {
            const auto v = stereo[i];
            samples[i] = std::isfinite(v) ? std::clamp(v, -1.f, 1.f) : 0.f;
        }
        if (FAILED(hr = render->ReleaseBuffer(frames, 0))) return fail(hr);
        submitted += frames;
        if (!playing && FAILED(hr = client->Start())) return fail(hr);
        playing = true;
        return int(frames);
    }
};
} // namespace iuwp

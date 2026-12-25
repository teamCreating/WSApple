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
    UINT32 rate = 0, capacity = 0, target = 0, initialTarget = 0, period = 0, stableFrames = 0;
    UINT64 frequency = 0, submitted = 0, writes = 0, emptyWrites = 0, paddingSum = 0;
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
        // Short shared periods affect the whole endpoint and require a matching
        // mix format. Keep the converting stream for other rates and drivers.
        wchar_t request[2]{};
        bool lowLatency = false;
        const bool requested = GetEnvironmentVariableW(L"IUWP_AUDIO_LOW_LATENCY", request, 2) == 1 && request[0] == L'1';
        if (requested) {
            Ptr<IAudioClient3> engine;
            UINT32 normal = 0, step = 0, minimum = 0, maximum = 0;
            hr = client.As(&engine);
            if (SUCCEEDED(hr)) hr = engine->GetSharedModeEnginePeriod(&format, &normal, &step, &minimum, &maximum);
            if (SUCCEEDED(hr)) period = normal;
            if (SUCCEEDED(hr) && minimum && minimum < normal) {
                hr = engine->InitializeSharedAudioStream(0, minimum, &format, nullptr);
                lowLatency = SUCCEEDED(hr);
                if (!lowLatency) {
                    // Initialize may only be attempted once on some clients.
                    engine.Reset();
                    client.Reset();
                    if (FAILED(hr = endpoint->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr,
                                                        reinterpret_cast<void**>(client.GetAddressOf())))) return hr;
                }
            }
            if (lowLatency) period = minimum;
            if (trace) std::fprintf(stderr, "audio WASAPI period default=%u minimum=%u active_low=%d\n",
                                    normal, minimum, int(lowLatency));
        }
        constexpr REFERENCE_TIME sharedBuffer = 1'500'000; // 150 ms adaptive headroom
        if (!lowLatency && FAILED(hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, sharedBuffer, 0, &format, nullptr)))
            return hr;
        if (FAILED(hr = client->GetBufferSize(&capacity))) return hr;
        if (FAILED(hr = client->GetService(IID_PPV_ARGS(&render)))) return hr;
        if (FAILED(hr = client->GetService(IID_PPV_ARGS(&clock)))) return hr;
        if (FAILED(hr = clock->GetFrequency(&frequency))) return hr;
        if (!capacity || !frequency) return E_FAIL;
        // Leave scheduling headroom beyond one engine read (at least 40 ms
        // under translated scheduling when capacity permits). Unsupported
        // formats retain the endpoint's full conversion buffer.
        initialTarget = target = period && period < capacity
            ? std::min(capacity, std::max(period + std::min(capacity - period, period / 2), hz / 25))
            : capacity;
        rate = hz;
        if (trace) std::fprintf(stderr, "audio WASAPI rate=%u capacity=%u clock_hz=%llu target=%u\n",
                                hz, capacity, frequency, target);
        return S_OK;
    }
    void close() {
        if (playing) {
            if (trace) {
                UINT64 pos = 0;
                const auto hr = clock->GetPosition(&pos, nullptr);
                std::fprintf(stderr, "audio WASAPI writes=%llu empty_before_refill=%llu mean_padding_frames=%.2f target=%u\n",
                             writes, emptyWrites, writes ? double(paddingSum) / writes : 0.0, target);
                std::fprintf(stderr, "audio WASAPI submitted=%llu position=%llu clock_status=%lx\n",
                             submitted, pos, static_cast<unsigned long>(hr));
            }
            client->Stop();
        }
        clock.Reset();
        render.Reset();
        client.Reset();
        submitted = writes = emptyWrites = paddingSum = 0;
        playing = false;
        rate = capacity = target = initialTarget = period = stableFrames = 0;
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
        // An empty endpoint reports the same capacity at open and drain.
        // Actual writes may be short to respect the current scheduling budget.
        if (stereo.empty() && !queued) return int(capacity);
        const UINT32 room = target > queued ? target - queued : 0;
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
        if (playing && !queued) {
            stableFrames = 0;
            target += std::min(capacity - target, std::max(1u, period * 2));
        } else if (target > initialTarget && (stableFrames += frames) >= uint64_t(rate) * 10) {
            // Recover one step only after ten clean seconds without an empty refill.
            stableFrames = 0;
            target -= std::min(target - initialTarget, std::max(1u, period / 4));
        }
        if (trace) {
            ++writes;
            if (playing && !queued) ++emptyWrites;
            paddingSum += queued;
        }
        submitted += frames;
        if (!playing && FAILED(hr = client->Start())) return fail(hr);
        playing = true;
        return int(frames);
    }
};
} // namespace iuwp

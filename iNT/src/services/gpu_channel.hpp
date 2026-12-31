// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/display.hpp"
#include <windows.h>
#include <array>
#include <stdexcept>
#include <utility>

namespace iuwp::gpu {
struct Close { void operator()(HANDLE h) const { CloseHandle(h); } };
using Handle = std::unique_ptr<void, Close>;
using Handles = std::array<uintptr_t, 4>;
enum : uint32_t { open = 100, close, clear, snapshot, acquire, upload, download, stop };
// Three flip-chain flights, a queued frame and one producer slot.
inline constexpr unsigned scanoutSlots = 5;
struct Request {
    uint32_t op, a = 0, b = 0, width = 0, height = 0, length = 0;
    uint64_t key = 0, client = 0;
    uint32_t freeSlots = 0;
    size_t bytes() const { return size_t(width) * height * 4; }
    bool valid() const {
        if (length > IUWP_GPU_LIBRARY_LIMIT || width > IUWP_GPU_MAX_DIMENSION ||
            height > IUWP_GPU_MAX_DIMENSION || bytes() > IUWP_GPU_MAX_BYTES) return false;
        switch (op) {
        case acquire:
            return key && !client && !length && ((!width && !height) || bytes());
        case clear: return bytes() && length == sizeof(IuwpClearColor);
        case upload: case download: case snapshot: return key && bytes() && !length;
        case IuwpSurfaceAttachment: return bytes() && !length && !a && (!b || b == IUWP_GPU_SURFACE_SRGB);
        case IuwpDraw: case IuwpReadAspect: case IuwpWriteAspect: case IuwpDispatch: return bytes() != 0;
        default: return !width && !height && ((op && op <= IuwpDrawResident) ||
            op == open || op == close || op == stop);
        }
    }
};
struct Reply { uint32_t result = 0; uint64_t value = 0; uint32_t slot = 0; };
struct Mailbox {
    LONG dead;
    char name[256];
    uint64_t luid;
    bool scanout;
    Request request;
    Reply reply;
    uint8_t data[IUWP_GPU_LIBRARY_LIMIT], pixels[IUWP_GPU_MAX_BYTES];
};

// Only host workers receive these four capabilities. The mutex spans a whole
// request/reply so a timeout or an abandoned writer must retire the channel.
class Channel {
    std::array<Handle, 4> handles;
    std::unique_ptr<Mailbox, decltype(&UnmapViewOfFile)> view{nullptr, UnmapViewOfFile};
public:
    // Per-call diagnostics, independent of the shared mailbox ABI.
    struct Timing {
        uint64_t lockMs = 0, replyMs = 0;
        DWORD status = 0;
    };
    explicit Channel(Handles inherited = {}) {
        if (inherited[0]) {
            for (size_t i = 0; i < handles.size(); ++i) handles[i].reset(reinterpret_cast<HANDLE>(inherited[i]));
        } else {
            handles[0].reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Mailbox), nullptr));
            handles[1].reset(CreateMutexW(nullptr, FALSE, nullptr));
            handles[2].reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
            handles[3].reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        }
        for (auto& h : handles) if (!h) throw std::runtime_error("invalid GPU channel");
        view.reset(static_cast<Mailbox*>(MapViewOfFile(handles[0].get(), FILE_MAP_WRITE, 0, 0, sizeof(Mailbox))));
        if (!view) throw std::runtime_error("cannot map GPU channel");
    }
    std::array<Handle, 4> inherit(Handles& out) const {
        std::array<Handle, 4> copies;
        for (size_t i = 0; i < handles.size(); ++i) {
            HANDLE h = nullptr;
            if (!DuplicateHandle(GetCurrentProcess(), handles[i].get(), GetCurrentProcess(), &h,
                                 0, TRUE, DUPLICATE_SAME_ACCESS)) throw std::runtime_error("cannot inherit GPU channel");
            copies[i].reset(h);
            out[i] = uintptr_t(h);
        }
        return copies;
    }
    Mailbox& box() { return *view; }
    HANDLE requestEvent() const { return handles[2].get(); }
    HANDLE replyEvent() const { return handles[3].get(); }
    Reply call(Request q, std::span<const uint8_t> data = {}, std::span<uint8_t> pixels = {}, size_t stride = 0,
               Timing* timing = nullptr) {
        if (timing) *timing = {};
        if (data.size() > IUWP_GPU_LIBRARY_LIMIT) return {};
        q.length = uint32_t(data.size());
        const bool input = q.op == IuwpWriteAspect || q.op == IuwpDraw || q.op == IuwpDispatch || q.op == upload;
        const bool output = q.op == IuwpReadAspect || q.op == IuwpDraw || q.op == IuwpDispatch || q.op == clear || q.op == download ||
                            (q.op == acquire && q.width);
        const size_t row = size_t(q.width) * 4;
        if (!stride) stride = row;
        if (!q.valid() || ((input || output) && (stride < row || stride > pixels.size() / q.height))) return {};
        HANDLE mutex = handles[1].get();
        const auto started = timing ? GetTickCount64() : 0;
        auto status = WaitForSingleObject(mutex, 10000);
        const auto acquired = timing ? GetTickCount64() : 0;
        if (timing) *timing = {acquired - started, 0, status};
        if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED) return {};
        struct Unlock { HANDLE h; ~Unlock() { ReleaseMutex(h); } } unlock{mutex};
        if (status == WAIT_ABANDONED) InterlockedExchange(&view->dead, 1);
        if (InterlockedCompareExchange(&view->dead, 0, 0)) return {};
        view->request = q;
        if (q.length) std::memcpy(view->data, data.data(), q.length);
        if (input) for (size_t y = 0; y < q.height; ++y)
            std::memcpy(view->pixels + y * row, pixels.data() + y * stride, row);
        // One outstanding call under the mailbox mutex. Hand off to the
        // worker and enter the reply wait in a single kernel transition.
        status = SignalObjectAndWait(requestEvent(), replyEvent(), 30000, FALSE);
        if (timing) *timing = {acquired - started, GetTickCount64() - acquired, status};
        if (status != WAIT_OBJECT_0) {
            InterlockedExchange(&view->dead, 1);
            return {};
        }
        if (output && view->reply.result) for (size_t y = 0; y < q.height; ++y)
            std::memcpy(pixels.data() + y * stride, view->pixels + y * row, row);
        return view->reply;
    }
};

struct Client {
    std::shared_ptr<Channel> channel;
    enum class Start { immediate, firstCommand };
    uint64_t id = 0;
    bool deferred;
    explicit Client(std::shared_ptr<Channel> c, Start start = Start::immediate)
        : channel(std::move(c)), deferred(start == Start::firstCommand) {
        if (!deferred) id = channel->call({open}).value;
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { if (id) command({close}); }
    Reply command(Request q, std::span<const uint8_t> data = {}, std::span<uint8_t> pixels = {}, size_t pitch = 0,
                  Channel::Timing* timing = nullptr) {
        // Each guest owns one emulation thread. An unused Metal service
        // never takes the broker mutex or allocates a bridge client.
        if (deferred) {
            auto opened = channel->call({open}, {}, {}, 0, timing);
            if (!opened.result || !opened.value) return {};
            id = opened.value;
            deferred = false;
        }
        q.client = id;
        return id ? channel->call(q, data, pixels, pitch, timing) : Reply{};
    }
};
} // namespace iuwp::gpu

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../runtime/display.hpp"
#include <windows.h>
#include <array>
#include <map>
#include <stdexcept>
#include <utility>

namespace iuwp::gpu {
struct Close { void operator()(HANDLE h) const { CloseHandle(h); } };
using Handle = std::unique_ptr<void, Close>;
using Handles = std::array<uintptr_t, 4>;
enum : uint32_t { open = 100, close, clear, snapshot, acquire, upload, download, stop, createSurface };
// Three flip-chain flights, a queued frame and one producer slot.
inline constexpr unsigned scanoutSlots = 5;

// Only private allocations issued by this client can retire locally. Remove
// their names immediately and destroy the backing before the next bridge use.
class PrivateResources {
    std::map<uint32_t, uint32_t> live;
public:
    static constexpr size_t limit = 32;
private:
    std::array<uint32_t, limit> retired{};
    size_t count = 0;
public:
    void remember(uint32_t op, uint32_t result) {
        if (result && (op == IuwpAttachment || op == IuwpStageBuffer || op == IuwpSampleTexture))
            live.emplace(result, op);
    }
    bool attachment(uint32_t id) const {
        auto it = live.find(id);
        return it != live.end() && it->second == IuwpAttachment;
    }
    bool release(uint32_t id, bool defer) {
        if (!live.erase(id) || !defer || count == limit) return false;
        retired[count++] = id;
        return true;
    }
    std::span<const uint32_t> pending() const { return {retired.data(), count}; }
    void drained() { count = 0; }
};

// One outstanding submission per mutable bridge client. A completed ticket
// stays queryable until retired, even after the next draw has started.
class DrawFlights {
    std::shared_future<bool> flight;
    std::map<uint32_t, std::shared_future<bool>> results;
    uint32_t token = 1; // 0 is failure, 1 is synchronous completion.
public:
    bool active() const { return flight.valid(); }
    uint32_t next() const {
        return !active() && results.size() < 256 && token != UINT32_MAX ? token + 1 : 0;
    }
    template<class Work>
    bool start(Work&& work) {
        const auto id = next();
        if (!id) return false;
        auto entry = results.try_emplace(id).first;
        try {
            // Some future implementations retain their callable until the
            // ticket is retired. Drop payloads and slot leases on completion.
            flight = std::async(std::launch::async, [job = std::forward<Work>(work)]() mutable {
                auto run = std::move(job);
                return run();
            }).share();
        } catch (const std::system_error&) {
            results.erase(entry);
            return false; // No worker was started. Synchronous fallback is safe.
        }
        token = id;
        entry->second = flight;
        return true;
    }
    const std::shared_future<bool>& current() const { return flight; }
    uint32_t status(uint32_t id, bool wait) const {
        auto it = results.find(id);
        if (it == results.end()) return 0;
        if (!wait && it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return 2;
        return it->second.get();
    }
    uint32_t retire(uint32_t id) { return uint32_t(results.erase(id)); }
    void drain() {
        if (active()) flight.wait();
        flight = {};
    }
};

struct Request {
    uint32_t op, a = 0, b = 0, width = 0, height = 0, length = 0;
    uint64_t key = 0, client = 0;
    uint32_t freeSlots = 0;
    bool connect = false, queueWait = false;
    size_t bytes() const { return size_t(width) * height * 4; }
    bool valid() const {
        if (length > IUWP_GPU_LIBRARY_LIMIT || width > IUWP_GPU_MAX_DIMENSION ||
            height > IUWP_GPU_MAX_DIMENSION || bytes() > IUWP_GPU_MAX_BYTES) return false;
        if (connect && (client || op == open || op == close || op == acquire || op == stop)) return false;
        if (queueWait && (op != acquire || width || height)) return false;
        switch (op) {
        case acquire:
            return key && !client && !length && ((!width && !height) || bytes());
        case clear: return bytes() && length == sizeof(IuwpClearColor);
        case upload: case download: case snapshot: return key && bytes() && !length;
        case createSurface: if (key) return false; [[fallthrough]];
        case IuwpSurfaceAttachment: return bytes() && !length && !a && (!b || b == IUWP_GPU_SURFACE_SRGB);
        case IuwpDraw: case IuwpReadAspect: case IuwpWriteAspect: case IuwpDispatch: return bytes() != 0;
        default: return !width && !height && ((op && op <= IuwpDrawResident) ||
            op == open || op == close || op == stop);
        }
    }
};
struct Reply {
    uint32_t result = 0;
    uint64_t value = 0;
    uint32_t slot = 0;
    uint64_t connected = 0, generation = 0;
};
struct Mailbox {
    LONG dead;
    char name[256];
    uint64_t luid;
    uintptr_t sharedFence;
    bool scanout;
    Request request;
    Reply reply;
    uint32_t releaseCount;
    uint32_t releases[PrivateResources::limit];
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
               Timing* timing = nullptr, PrivateResources* resources = nullptr) {
        if (timing) *timing = {};
        if (data.size() > IUWP_GPU_LIBRARY_LIMIT) return {};
        q.length = uint32_t(data.size());
        const bool input = q.op == IuwpWriteAspect || q.op == IuwpDraw || q.op == IuwpDispatch ||
                           q.op == upload || q.op == createSurface;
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
        const auto pending = resources ? resources->pending() : std::span<const uint32_t>{};
        view->releaseCount = uint32_t(pending.size());
        if (!pending.empty()) std::memcpy(view->releases, pending.data(), pending.size_bytes());
        if (q.length) std::memcpy(view->data, data.data(), q.length);
        auto copyRows = [&](uint8_t* dst, size_t to, const uint8_t* src, size_t from) {
            if (to == row && from == row) std::memcpy(dst, src, q.bytes());
            else for (size_t y = 0; y < q.height; ++y)
                std::memcpy(dst + y * to, src + y * from, row);
        };
        if (input) copyRows(view->pixels, row, pixels.data(), stride);
        // One outstanding call under the mailbox mutex. Hand off to the
        // worker and enter the reply wait in a single kernel transition.
        status = SignalObjectAndWait(requestEvent(), replyEvent(), 30000, FALSE);
        if (timing) *timing = {acquired - started, GetTickCount64() - acquired, status};
        if (status != WAIT_OBJECT_0) {
            InterlockedExchange(&view->dead, 1);
            return {};
        }
        if (resources) resources->drained();
        if (output && view->reply.result) copyRows(pixels.data(), stride, view->pixels, row);
        return view->reply;
    }
};

struct Client {
    std::shared_ptr<Channel> channel;
    enum class Start { immediate, firstCommand };
    uint64_t id = 0;
    bool deferred;
private:
    PrivateResources resources;
    DrawFlights draws;
    bool grouping = false;
public:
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
        if (!deferred && !id) return {};
        if (q.op == IuwpDrawStatus || q.op == IuwpDrawRetire) {
            if (q.width || q.height || !data.empty() || !pixels.empty() || q.b > 1) return {};
            if (q.op == IuwpDrawRetire) return {q.b ? 0u : draws.retire(q.a)};
            if (!q.a && !q.b) return {1}; // Capability query, no broker connection.
            return {draws.status(q.a, q.b != 0)};
        }
        // A release during pass recording is a visibility barrier and can
        // report a render error. Never delay it or a shared surface release.
        if (q.op == IuwpRelease && !q.b && !q.width && !q.height && data.empty() && pixels.empty() &&
            resources.release(q.a, !grouping && !timing && !InterlockedCompareExchange(&channel->box().dead, 0, 0)))
            return {1};
        if (draws.active()) draws.drain();
        q.connect = deferred;
        q.client = id;
        if (q.op == IuwpDrawQueued) {
            if (!resources.attachment(q.a) || q.width || q.height || !pixels.empty() ||
                (q.b & IUWP_GPU_CONTINUE_PASS) || data.empty() || data.size() > IUWP_GPU_LIBRARY_LIMIT)
                return {};
            q.op = IuwpDrawResident;
            // Keep grouped error handling and pending releases synchronous.
            // The worker owns immutable bytes, never guest or mailbox storage.
            if (auto token = draws.next(); token && !grouping && !timing && resources.pending().empty()) {
                auto work = [channel = channel, q, bytes = std::vector<uint8_t>(data.begin(), data.end())] {
                    return channel->call(q, bytes).result != 0;
                };
                if (draws.start(std::move(work))) return {token};
            }
        }
        auto reply = channel->call(q, data, pixels, pitch, timing, &resources);
        if (deferred) {
            // A rejected first command can still have opened a valid client.
            id = reply.connected;
            deferred = !id;
        }
        if (reply.result && q.op == IuwpDrawResident)
            grouping = q.a && (q.b & IUWP_GPU_CONTINUE_PASS);
        if (reply.result && q.op == IuwpRelease) {
            resources.release(q.a, false);
            grouping = false;
        }
        resources.remember(q.op, reply.result);
        return reply;
    }
};
} // namespace iuwp::gpu

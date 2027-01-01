#pragma once
#include "io_surface.hpp"
#include "io_surface_values.hpp"
#include "../services/gpu_channel.hpp"
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace iuwp {
// One store per guest task. A private ID is never a transferable Mach right.
// All store operations run on the guest scheduler. Only backing leases outlive it.
class IOSurfaceStore {
public:
    static constexpr uint32_t singleSize = 0x120;
    using Output = std::array<uint8_t, singleSize + 0x98>;
    static uint32_t wireSize(const Output& out) {
        return out[0x58] == 2 ? uint32_t(out.size()) : singleSize;
    }
    struct Shared {
        std::shared_ptr<void> view;
        uint64_t address;
        uint32_t length;
    };
    struct View {
        IOSurfaceLayout layout;
        std::shared_ptr<const uint8_t> backing;
        bool displayable;
    };
    static constexpr uint32_t bad = 0xe00002c2, missing = 0xe00002c0, noMemory = 0xe00002bd,
                              unsupported = 0xe00002c7, busy = 0xe00002d5;
    static uint32_t id(const Output& out) {
        uint32_t result;
        std::memcpy(&result, out.data() + 0x18, sizeof result);
        return result;
    }

private:
    static constexpr uint32_t page = 0x4000, maxBytes = 256u << 20;
    // [host-only header][guest status][guest pixels]. The first page must
    // never be mapped in the guest. The lock protects pixels and the broker
    // identity across aliases, including concurrent first imports by two tasks.
    static constexpr uint32_t maxShared = 16u << 20, magic = 0x31505549;
    inline static std::atomic_uint64_t serial{0x100001000ull};
    // A receiver can map the same section at several different host addresses.
    // Include creation time so PID reuse cannot alias a surviving old section.
    static FILETIME creatorTime() {
        FILETIME created{}, exit{}, kernel{}, user{};
        GetProcessTimes(GetCurrentProcess(), &created, &exit, &kernel, &user);
        return created;
    }
    struct Header {
        uint32_t tag, creator;
        uint64_t serial;
        IOSurfaceLayout layout;
        LONG lock;
        FILETIME created;
        uint64_t gpuKey = 0;
        bool gpuDirty = false;
        LONG purgeability = 0;
        IOSurfaceValues values{};
    };
    static_assert(sizeof(Header) <= page);
    // IOSurfaceGetSeed reads this aligned word directly, even in a task
    // that never locks the surface again. Publish a completed GPU write
    // before releasing the backing lock. Transfers just mirror that write.
    static constexpr size_t seedOffset = 12;
    static void gpuWrite(void* state) {
        InterlockedIncrement(reinterpret_cast<LONG*>(static_cast<uint8_t*>(state) + seedOffset));
    }
    static const Header* checked(const std::shared_ptr<void>& view, uint32_t length) {
        if (!view || uintptr_t(view.get()) % alignof(Header) || length < 3 * page ||
            length > maxShared || length % page) return nullptr;
        auto h = static_cast<const Header*>(view.get());
        if (h->tag != magic || !h->creator || !h->serial || biPlanar(h->layout.format) || !validSurfaceLayout(h->layout) ||
            ((h->layout.allocSize + page - 1) & ~(page - 1)) != length - 2 * page) return nullptr;
        return h;
    }
    struct Entry {
        IOSurfaceLayout layout{};
        IOSurfacePlaneStorage storage{};
        std::shared_ptr<void> pixels, state;
        uint64_t base = 0, status = 0;
        uint32_t refs = 1, pending = 0;
        uint32_t localTarget = 0;
        uint32_t localUses[2]{};
        bool locked = false, writer = false;
        LONG privatePurgeability = 0;
        std::unique_ptr<IOSurfaceValues> privateValues;
        std::shared_ptr<Shared> shared;
        Header* header() const { return static_cast<Header*>(shared->view.get()); }
        IOSurfaceValues& attachments() {
            if (shared) return header()->values;
            if (!privateValues) privateValues = std::make_unique<IOSurfaceValues>();
            return *privateValues;
        }
        void publishValues(const IOSurfaceValues& values) {
            auto status = static_cast<uint8_t*>(state.get());
            InterlockedExchange(reinterpret_cast<LONG*>(status + 0x28), LONG(values.size * 4));
            InterlockedExchange(reinterpret_cast<LONG*>(status + 0x20), LONG(values.seed));
        }
        bool held() const { return refs > pending; }
        bool busy() const {
            return locked || (shared && InterlockedCompareExchange(&header()->lock, 0, 0));
        }
        bool acquire() {
            if (locked || (shared && InterlockedCompareExchange(&header()->lock, 1, 0))) return false;
            locked = true;
            return true;
        }
        void unlock() {
            if (locked && shared) InterlockedExchange(&header()->lock, 0);
            locked = false;
            writer = false;
        }
        // The state page is shared across tasks, but a task can only drop
        // uses it acquired. Keep both categories coherent for 64-bit readers.
        uint32_t changeUses(unsigned category, bool add, uint32_t amount = 1) {
            auto& mine = localUses[category];
            if (!add && !mine) return 0;
            auto count = reinterpret_cast<LONG64*>(static_cast<uint8_t*>(state.get()) + 0x18);
            const unsigned shift = 32 * category;
            auto old = InterlockedCompareExchange64(count, 0, 0);
            for (;;) {
                const auto current = uint32_t(uint64_t(old) >> shift);
                if (add && (current == UINT32_MAX || mine == UINT32_MAX)) return bad;
                const auto delta = uint64_t(add ? 1u : std::min(current, amount)) << shift;
                const auto next = add ? uint64_t(old) + delta : uint64_t(old) - delta;
                const auto prior = InterlockedCompareExchange64(count, LONG64(next), old);
                if (prior == old) break;
                old = prior;
            }
            if (add) ++mine;
            else mine -= amount;
            return 0;
        }
        ~Entry() {
            unlock();
            for (unsigned i = 0; i < 2; ++i) changeUses(i, false, localUses[i]);
        }
    };
    std::map<uint32_t, Entry> entries;
    std::vector<std::string> bridgedKeys;
    std::shared_ptr<gpu::Client> graphics;
    // A CPU compositor may lock an imported, GPU-dirty backing. This client
    // can only synchronize those pixels, never bind a texture or take a ticket.
    std::shared_ptr<gpu::Client> surfaceSync;
    std::map<uint32_t, std::shared_ptr<Shared>> attachments;
    // Standalone apps have a task-local command client, no broker keys or
    // shared sections. Keep a single resident target per private IOSurface.
    struct LocalTarget {
        GpuCommand submit;
        uint32_t surface, format, refs = 1;
        mutable bool dirty = false;
    };
    std::map<uint32_t, LocalTarget> localTargets;
    struct SurfaceLock {
        Header* h;
        explicit SurfaceLock(const Shared& s) : h(static_cast<Header*>(s.view.get())) {
            if (InterlockedCompareExchange(&h->lock, 1, 0)) h = nullptr;
        }
        ~SurfaceLock() { if (h) InterlockedExchange(&h->lock, 0); }
    };
    static gpu::Reply transferPixels(gpu::Client& client, gpu::Request q, Header& h) {
        const auto& p = h.layout;
        auto pixels = reinterpret_cast<uint8_t*>(&h) + 2 * page + p.offset;
        return client.command(q, {}, {pixels, p.allocSize - p.offset}, p.stride);
    }
    // Called with the host-only section lock. Only explicit CPU accesses and
    // the initial CPU contents need a transfer; resident draws stay on the GPU.
    bool transfer(Header& h, bool upload) const {
        if (!h.gpuKey || (!upload && !h.gpuDirty)) return true;
        const auto& client = graphics ? graphics : surfaceSync;
        if (!client) return false;
        const auto& p = h.layout;
        gpu::Request q{upload ? gpu::upload : gpu::download, 0, 0, p.width, p.height};
        q.key = h.gpuKey;
        if (!transferPixels(*client, q, h).result) return false;
        h.gpuDirty = false;
        return true;
    }
    bool transfer(const Entry& e, bool upload) const {
        if (e.shared) return transfer(*e.header(), upload);
        if (!e.localTarget) return true;
        const auto& target = localTargets.at(e.localTarget);
        if (!upload && !target.dirty) return true;
        const auto& p = e.layout; // validated by validateScanout at bind time
        const size_t row = size_t(p.width) * 4;
        auto base = static_cast<uint8_t*>(e.pixels.get()) + p.offset;
        std::vector<uint8_t> staging;
        if (p.stride != row) {
            staging.resize(row * p.height);
            if (upload) {
                for (size_t y = 0; y < p.height; ++y)
                    std::memcpy(staging.data() + y * row, base + y * p.stride, row);
            }
        }
        auto pixels = staging.empty() ? std::span(base, row * p.height) : std::span(staging);
        if (!target.submit(upload ? IuwpWriteAspect : IuwpReadAspect, e.localTarget, 0, {},
                           p.width, p.height, pixels)) return false;
        if (!upload && !staging.empty()) {
            for (size_t y = 0; y < p.height; ++y)
                std::memcpy(base + y * p.stride, staging.data() + y * row, row);
        }
        target.dirty = false;
        return true;
    }
    uint32_t last = 0;
    // iDroid assigns a single ID per backing. The shared counter only
    // allocates names. Each task still requires its own imported lease.
    std::shared_ptr<uint32_t> sessionCounter;
    static constexpr uint64_t traceBase = 0x100001000ull;
    uint32_t allocateId() {
        if (!sessionCounter) return last == UINT32_MAX ? 0 : ++last;
        static_assert(std::atomic_ref<uint32_t>::is_always_lock_free);
        std::atomic_ref counter(*sessionCounter);
        auto current = counter.load();
        while (current != UINT32_MAX) {
            if (counter.compare_exchange_weak(current, current + 1)) return current + 1;
        }
        return 0;
    }
    bool retired = false;
    // Include page padding and state. A remap or a display lease can keep
    // storage charged after the last client reference is gone.
    std::shared_ptr<std::atomic_uint32_t> charged = std::make_shared<std::atomic_uint32_t>(0);
    std::shared_ptr<void> allocate(uint32_t bytes) {
        void* p = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) return {};
        *charged += bytes;
        return {p, [budget = charged, bytes](void* data) {
            VirtualFree(data, 0, MEM_RELEASE);
            *budget -= bytes;
        }};
    }
    void attach(Entry& e, const std::shared_ptr<Shared>& shared) {
        e.shared = shared;
        e.layout = e.header()->layout;
        auto ptr = static_cast<uint8_t*>(shared->view.get());
        const auto length = shared->length;
        *charged += length;
        e.state = {ptr + page, [budget = charged, length, shared](void*) { *budget -= length; }};
        e.pixels = {e.state, ptr + 2 * page};
    }
    static void put(void* data, uint32_t offset, auto value) {
        std::memcpy(static_cast<uint8_t*>(data) + offset, &value, sizeof value);
    }
    static void describe(const Entry& e, uint32_t n, Output& out) {
        // 24C69 IOSurfaceClient copies 0x88 + one 0x98-byte plane slot
        // even for a non-planar surface. Only guest virtual addresses go here.
        out.fill(0);
        const auto& p = e.layout;
        put(out.data(), 0, e.base);
        put(out.data(), 8, e.status);
        put(out.data(), 16, e.status + 0x2000);
        put(out.data(), 0x18, n);
        put(out.data(), 0x20, uint64_t(p.allocSize));
        put(out.data(), 0x28, uint64_t(p.width));
        put(out.data(), 0x30, uint64_t(p.height));
        put(out.data(), 0x38, uint64_t(p.stride));
        put(out.data(), 0x40, uint64_t(p.offset));
        put(out.data(), 0x48, p.format);
        put(out.data(), 0x60, 0x01010000u | p.bytesPerElement);
        put(out.data(), 0x64, p.cacheMode);
        put(out.data(), 0x78, e.shared ? e.header()->serial : traceBase + n);
        if (biPlanar(p.format)) {
            put(out.data(), 0x58, 2u);
            const auto& s = e.storage;
            const auto pitch = s.pitch ? s.pitch : p.stride;
            const auto luma = s.pitch ? s.lumaSize : pitch * p.height;
            const auto bytes = p.format == surfaceXf20 ? 2u : 1u;
            if (s.pitch) out[0x6c] = 3; // kIOSurfaceSubsampling
            for (unsigned i = 0; i < 2; ++i) {
                auto plane = out.data() + 0x88 + 0x98 * i;
                put(plane, 0, uint64_t(p.width >> i));
                put(plane, 8, uint64_t(p.height >> i));
                put(plane, 0x18, uint64_t(s.offset) + i * luma);
                put(plane, 0x20, uint64_t(pitch));
                put(plane, 0x28, uint64_t(luma >> i));
                put(plane, 0x30, 0x01010000u | (bytes << i));
                if (s.pitch) {
                    plane[0x34] = uint8_t(i + 1);
                    for (unsigned c = 0; c <= i; ++c) {
                        plane[0x38 + c] = bytes == 2 ? 10 : 8;
                        plane[0x3c + c] = uint8_t(c * bytes * 8 + (bytes == 2 ? 6 : 0));
                        plane[0x40 + c] = uint8_t(i ? 7 - c : 5);
                        plane[0x48 + c] = 1;
                    }
                }
            }
        }
    }
    template<class Guest>
    static constexpr bool maps = requires(Guest& g, uint64_t& base, uint32_t len, const std::shared_ptr<void>& owner) {
        g.mapSessionView(base, len, owner);
        g.unmapSessionView(base, len, owner);
    };
    static void unmap(auto& guest, const Entry& e) {
        if constexpr (maps<decltype(guest)>) {
            guest.unmapSessionView(e.status, page, e.state);
            guest.unmapSessionView(e.base, e.layout.allocSize, e.pixels);
        }
    }

    uint32_t mapEntry(auto& guest, uint32_t n, Entry& e, Output& out) {
        if (!guest.mapSessionView(e.base, e.layout.allocSize, e.pixels)) {
            if (!guest.mapSessionView(e.status, page, e.state)) {
                describe(e, n, out);
                return 0;
            }
            guest.unmapSessionView(e.base, e.layout.allocSize, e.pixels);
        }
        entries.erase(n);
        return noMemory;
    }
public:
    IOSurfaceStore() = default;
    void setSessionCounter(std::shared_ptr<uint32_t> counter) { sessionCounter = std::move(counter); }
    IOSurfaceStore(const IOSurfaceStore&) = delete;
    IOSurfaceStore& operator=(const IOSurfaceStore&) = delete;

    void enableMetal(std::shared_ptr<gpu::Client> client) { graphics = std::move(client); }
    void enableSurfaceSync(std::shared_ptr<gpu::Client> client) { surfaceSync = std::move(client); }
    uint32_t localGpuCommand(const GpuCommand& submit, uint32_t op, uint32_t a, uint32_t b,
                             std::span<const uint8_t> data, uint32_t w, uint32_t h, std::span<uint8_t> pixels) {
        if (!submit || graphics || surfaceSync) return 0;
        if (op == IuwpSurfaceAttachment) {
            if ((b && b != IUWP_GPU_SURFACE_SRGB) || !data.empty() || !pixels.empty() ||
                validateScanout(a, w, h, size_t(w) * 4)) return 0;
            auto& e = entries.at(a);
            if (e.shared) return 0;
            if (e.localTarget) {
                auto& t = localTargets.at(e.localTarget);
                // A second format would need an alias of the same GPU storage.
                if (t.format != b || t.refs == UINT32_MAX) return 0;
                ++t.refs;
                return e.localTarget;
            }
            const uint32_t size[] = {w, h};
            const auto handle = submit(IuwpAttachment, b ? b : 80, 0,
                {reinterpret_cast<const uint8_t*>(size), sizeof size}, 0, 0, {});
            if (!handle) return 0;
            localTargets.emplace(handle, LocalTarget{submit, a, b});
            e.localTarget = handle;
            if (transfer(e, true)) return handle;
            e.localTarget = 0;
            localTargets.erase(handle);
            submit(IuwpRelease, handle, 0, {}, 0, 0, {});
            return 0;
        }
        auto it = localTargets.find(a);
        if (it == localTargets.end()) return submit(op, a, b, data, w, h, pixels);
        auto& t = it->second;
        auto entry = entries.find(t.surface);
        if (op == IuwpRelease) {
            if (b || !data.empty() || w || h || !pixels.empty()) return 0;
            if (t.refs > 1) { --t.refs; return 1; }
            // A texture can be released before the CPU locks its IOSurface.
            // Deallocation cannot retry, so always retire the target, even
            // when the final readback fails.
            const bool synced = entry == entries.end() || transfer(entry->second, false);
            const auto released = submit(op, a, b, data, w, h, pixels);
            if (entry != entries.end()) entry->second.localTarget = 0;
            localTargets.erase(it);
            return synced && released;
        }
        if (op == IuwpDrawQueued) return 0;
        if (op == IuwpDrawResident || op == IuwpWriteAspect || op == IuwpReadAspect) {
            if (entry == entries.end() || !entry->second.held() || entry->second.busy()) return 0;
            const auto& p = entry->second.layout;
            if (op == IuwpDrawResident) {
                if (b & IUWP_GPU_CONTINUE_PASS) return 0;
            } else if (b || w != p.width || h != p.height) return 0;
            auto result = submit(op, a, b, data, w, h, pixels);
            if (result && op != IuwpReadAspect) {
                t.dirty = true;
                gpuWrite(entry->second.state.get());
            }
            return result;
        }
        return submit(op, a, b, data, w, h, pixels);
    }
    uint32_t gpuCommand(uint32_t op, uint32_t a, uint32_t b, std::span<const uint8_t> data,
                        uint32_t w, uint32_t h, std::span<uint8_t> pixels) {
        if (!graphics || !op || op > IuwpDispatch) return 0;
        gpu::Request q{op, a, b, w, h};
        if (op == IuwpSurfaceAttachment) {
            if ((b && b != IUWP_GPU_SURFACE_SRGB) || !data.empty() || !pixels.empty() ||
                validateScanout(a, w, h, size_t(w) * 4)) return 0;
            auto backing = share(a);
            if (!backing) return 0;
            SurfaceLock lock(*backing);
            if (!lock.h) return 0;
            // Never forward a task-local ID as a broker key or NT handle.
            q.a = 0;
            q.key = lock.h->gpuKey;
            // Publish a new key only after the broker has uploaded the initial
            // pixels. Another task binding that key must never re-upload them.
            if (!q.key) q.op = gpu::createSurface;
            auto r = q.key ? graphics->command(q) : transferPixels(*graphics, q, *lock.h);
            if (!r.result || !r.value) return 0;
            if (!q.key) {
                lock.h->gpuKey = r.value;
                lock.h->gpuDirty = false;
            }
            attachments.emplace(r.result, std::move(backing));
            return r.result;
        }
        auto it = attachments.find(a);
        if (it != attachments.end() && op == IuwpDrawQueued) return 0;
        if (it != attachments.end() && (op == IuwpDrawResident || op == IuwpWriteAspect || op == IuwpReadAspect)) {
            // As with local targets, releasing the surface lock publishes the
            // write. A continuation can still be pending in the client's group.
            if (op == IuwpDrawResident && (b & IUWP_GPU_CONTINUE_PASS)) return 0;
            SurfaceLock lock(*it->second);
            if (!lock.h) return 0;
            auto result = graphics->command(q, data, pixels).result;
            if (result && op != IuwpReadAspect) {
                lock.h->gpuDirty = true;
                gpuWrite(reinterpret_cast<uint8_t*>(lock.h) + page);
            }
            return result;
        }
        auto result = graphics->command(q, data, pixels).result;
        if (result && op == IuwpRelease) attachments.erase(a);
        return result;
    }

    bool scanoutTicket(uint32_t id, uint64_t& ticket) const {
        auto backing = share(id);
        if (!backing || !graphics || !graphics->channel->box().scanout) return true;
        SurfaceLock lock(*backing);
        if (!lock.h) return false;
        if (!lock.h->gpuKey) return true;
        const auto& p = lock.h->layout;
        gpu::Request q{gpu::snapshot, 0, 0, p.width, p.height};
        q.key = lock.h->gpuKey;
        ticket = graphics->command(q).value;
        return ticket != 0;
    }

    // Selector 0. The dispatcher checks the parent scalar and reply capacity.
    uint32_t create(auto& guest, std::span<const uint8_t> serialized, Output& out, uint32_t capacity = sizeof(Output)) {
        if constexpr (!maps<decltype(guest)>) return unsupported;
        else {
            IOSurfacePlaneStorage storage;
            auto p = ioSurfaceLayout(serialized, &storage);
            if (!p || capacity < (biPlanar(p->format) ? sizeof(Output) : singleSize)) return bad;
            const auto size = (p->allocSize + page - 1) & ~(page - 1);
            if (entries.size() >= 256 ||
                size + page > maxBytes - charged->load()) return noMemory;
            const auto n = allocateId();
            if (!n || entries.contains(n)) return noMemory;
            auto& e = entries[n];
            e.storage = storage;
            if constexpr (requires(uint64_t& a) { guest.sharedSurface(a, size); }) {
                const auto length = size + 2 * page;
                if (!biPlanar(p->format) && length <= maxShared && length <= maxBytes - charged->load()) {
                    uint64_t address = 0;
                    auto view = guest.sharedSurface(address, length);
                    if (view && address && !(uintptr_t(view.get()) % alignof(Header))) {
                        std::memset(view.get(), 0, length);
                        auto identity = sessionCounter ? traceBase + n : ++serial;
                        new (view.get()) Header{magic, GetCurrentProcessId(), identity, *p, 0, creatorTime()};
                        attach(e, std::make_shared<Shared>(Shared{std::move(view), address, length}));
                    }
                }
            }
            if (!e.shared) {
                e.layout = *p;
                e.pixels = allocate(size);
                e.state = allocate(page);
                if (!e.pixels || !e.state) {
                    entries.erase(n);
                    return noMemory;
                }
            }
            put(e.state.get(), 0, e.shared ? e.header()->serial : traceBase + n);
            put(e.state.get(), seedOffset, 1u);
            put(e.state.get(), 45, uint8_t(1));
            return mapEntry(guest, n, e, out);
        }
    }
    std::shared_ptr<Shared> share(uint32_t n) const {
        auto it = entries.find(n);
        return it != entries.end() && it->second.held() ? it->second.shared : nullptr;
    }
    // Selector 35 publishes the backing to a different task. Unlike a Metal
    // binding, that task may consume the mapped bytes directly. Keep the GPU
    // resource live and synchronize only at the producer's handoff.
    uint32_t publish(uint32_t n, std::shared_ptr<Shared>& out) const {
        auto backing = share(n);
        if (!backing) return missing;
        if (graphics || surfaceSync) {
            const auto& e = entries.at(n);
            if (e.locked) {
                // A producer may publish while retaining its CPU write lock.
                if (e.writer && !transfer(*e.header(), true)) return busy;
            } else {
                SurfaceLock lock(*backing);
                if (!lock.h || !transfer(*lock.h, false)) return busy;
            }
        }
        out = std::move(backing);
        return 0;
    }
    static std::shared_ptr<Shared> imported(std::shared_ptr<void> view, uint32_t length) {
        if (!checked(view, length)) return {};
        return std::make_shared<Shared>(Shared{std::move(view), 0, length});
    }
    // Diagnostic only. Never take the guest's surface lock or trigger a GPU
    // download. Unlocked writers may still change pixels during this sample.
    static std::optional<uint32_t> differingPixels(const Shared& s) {
        if (!checked(s.view, s.length)) return {};
        auto h = static_cast<Header*>(s.view.get());
        auto unavailable = [&] { return InterlockedCompareExchange(&h->lock, 0, 0) || h->gpuDirty; };
        if (unavailable()) return {};
        const auto& p = h->layout;
        const auto first = static_cast<const uint8_t*>(s.view.get()) + 2 * page + p.offset;
        uint32_t different = 0;
        for (uint32_t y = 0; y < p.height; ++y) {
            const auto row = first + y * p.stride;
            for (uint32_t x = 0; x < p.width; ++x)
                different += std::memcmp(first, row + x * p.bytesPerElement, p.bytesPerElement) != 0;
        }
        if (unavailable()) return {};
        return different;
    }
    static void tracePixels(const Shared& s) {
        static const bool enabled = [] {
            char value[2]{};
            return GetEnvironmentVariableA("IUWP_TRACE_SURFACE_PIXELS", value, 2) == 1 && value[0] == '1';
        }();
        if (!enabled) return;
        const auto h = checked(s.view, s.length);
        if (!h) return;
        const auto& p = h->layout;
        const auto count = differingPixels(s);
        std::fprintf(stderr, " surface-owner=%u/%llu layout=%ux%u/%u format=%08x ",
                     h->creator, static_cast<unsigned long long>(h->serial), p.width, p.height, p.stride, p.format);
        if (count) std::fprintf(stderr, "pixel-diff=%u ", *count);
        else std::fprintf(stderr, "pixel-diff=unavailable ");
    }
    uint32_t fromPort(auto& guest, const std::shared_ptr<Shared>& shared, Output& out) {
        if constexpr (!maps<decltype(guest)>) return unsupported;
        else {
            if (!shared) return bad;
            auto h = checked(shared->view, shared->length);
            if (!h) return bad;
            for (auto& [n, e] : entries) {
                if (e.shared && e.header()->creator == h->creator && e.header()->serial == h->serial &&
                    !CompareFileTime(&e.header()->created, &h->created)) {
                    if (e.layout != h->layout) return bad;
                    return lookup(n, out);
                }
            }
            if (entries.size() >= 256 || shared->length > maxBytes - charged->load())
                return noMemory;
            uint32_t n;
            if (sessionCounter) {
                auto id = h->serial - traceBase;
                if (!id || id > std::atomic_ref(*sessionCounter).load() || entries.contains(uint32_t(id)))
                    return bad;
                n = uint32_t(id);
            } else if (!(n = allocateId())) return noMemory;
            auto& e = entries[n];
            attach(e, shared);
            return mapEntry(guest, n, e, out);
        }
    }
    uint32_t retain(uint32_t n) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        if (it->second.refs == UINT32_MAX) return noMemory;
        ++it->second.refs;
        return 0;
    }
    // CoreVideo registers the array once per client, without a surface ID.
    uint32_t registerBridgedKeys(std::span<const uint8_t> input) {
        if (input.size() < 20 || input.size() % 4) return bad;
        input = input.subspan(12);
        auto pop = [&] {
            uint32_t word;
            std::memcpy(&word, input.data(), 4);
            input = input.subspan(4);
            return word;
        };
        if (pop() != 0xd3) return bad;
        auto array = pop();
        if ((array >> 24) != 0x82) return bad;
        std::vector<std::string> keys;
        for (auto n = array & 0xffffff; n; --n) {
            if (input.size() < 4) return bad;
            auto tag = pop(), kind = (tag >> 24) & 127, length = tag & 0xffffff;
            if (bool(tag >> 31) != (n == 1) || (kind != 8 && kind != 9) || length > input.size()) return bad;
            std::string_view key(reinterpret_cast<const char*>(input.data()), length);
            if (key.ends_with('\0')) key.remove_suffix(1);
            if (key.empty() || key.find('\0') != key.npos) return bad;
            keys.emplace_back(key);
            input = input.subspan((length + 3) & ~3u);
        }
        if (!input.empty()) return bad;
        bridgedKeys = std::move(keys);
        return 0;
    }
    static constexpr uint64_t bulkSize = 0x84;
    uint32_t bulkAttachments(uint32_t id, const uint8_t* bytes, uint64_t length, uint64_t mask,
                             bool removeBridged = false) {
        if (length > bulkSize) return bad;
        auto it = entries.find(id);
        if (it == entries.end() || !it->second.held()) return missing;
        auto& e = it->second;
        auto& values = e.attachments();
        if (InterlockedCompareExchange(&values.lock, 1, 0)) return busy;
        IOSurfaceValues::Unlock unlock{values.lock};
        if (removeBridged && values.size && !bridgedKeys.empty()) {
            IOSurfaceValues::Dictionary dict;
            if (values.size > values.words.size() ||
                !IOSurfaceValues::decode(std::span(values.words).first(values.size), dict)) return bad;
            auto before = dict.size();
            for (const auto& key : bridgedKeys) dict.erase(key);
            if (dict.size() != before) {
                if (!values.save(dict)) return noMemory;
                e.publishValues(values);
            }
        }
        // IOSurfaceClient compares individual fields. Mask order differs
        // from storage order for the fields at bytes 101 and 102.
        static constexpr struct { uint8_t offset, size; } fields[] = {
            {0,32}, {32,16}, {48,8}, {56,1}, {57,1}, {58,1}, {59,1}, {60,1},
            {61,1}, {62,1}, {63,1}, {64,24}, {88,4}, {92,8}, {100,1}, {104,8},
            {112,4}, {101,1}, {102,1}, {116,12}, {128,2}, {130,2}
        };
        auto dst = static_cast<uint8_t*>(e.state.get()) + 0x34;
        // QuartzCore expects CopyAllValues to return an empty dictionary
        // when only the fixed-size attachments exist.
        if (bytes && mask && length == bulkSize && !values.size) {
            values.save({});
            e.publishValues(values);
        }
        for (auto [offset, size] : fields) {
            if ((mask & 1) && uint64_t(offset + size) <= length) {
                if (bytes) std::memcpy(dst + offset, bytes + offset, size);
                else std::memset(dst + offset, 0, size);
            }
            mask >>= 1;
        }
        return 0;
    }
    uint32_t setDetachMode(uint32_t id, uint64_t mask, uint64_t code, uint64_t stamp) {
        auto it = entries.find(id);
        if (it == entries.end() || !it->second.held()) return missing;
        auto state2 = static_cast<uint8_t*>(it->second.state.get()) + 0x2000;
        auto mode = reinterpret_cast<LONG64*>(state2 + 0x28);
        auto old = InterlockedCompareExchange64(mode, 0, 0);
        for (;;) {
            auto next = (uint64_t(old) & ~mask) | (code & mask);
            auto previous = InterlockedCompareExchange64(mode, LONG64(next), old);
            if (previous == old) break;
            old = previous;
        }
        if (stamp) InterlockedExchange64(reinterpret_cast<LONG64*>(state2 + 0x10), LONG64(stamp));
        return 0;
    }
    uint32_t valueMethod(uint32_t selector, std::span<const uint8_t> input, uint32_t capacity,
                         std::vector<uint32_t>& output) {
        if (input.size() <= 12 || (selector != 10 && capacity != 4)) return bad;
        uint32_t id;
        std::memcpy(&id, input.data(), 4);
        auto it = entries.find(id);
        if (it == entries.end() || !it->second.held()) return missing;
        auto& e = it->second;
        auto& values = e.attachments();
        if (InterlockedCompareExchange(&values.lock, 1, 0)) return busy;
        IOSurfaceValues::Unlock unlock{values.lock};
        IOSurfaceValues::Dictionary dict;
        if (values.size > values.words.size()) return bad;
        auto stored = std::span(values.words).first(values.size);
        if (values.size && !IOSurfaceValues::decode(stored, dict)) return bad;
        input = input.subspan(12);
        if (selector == 9) {
            if (input.size() % 4) return bad;
            std::vector<uint32_t> update(input.size() / 4);
            std::memcpy(update.data(), input.data(), input.size());
            if (!IOSurfaceValues::decode(update, dict)) return bad;
            if (!values.save(dict)) return noMemory;
        } else {
            std::string_view key(reinterpret_cast<const char*>(input.data()), input.size());
            key = key.substr(0, key.find('\0'));
            if (selector == 10) {
                auto found = dict.find(key);
                if (!key.empty() && found == dict.end()) return 0;
                auto seed = values.seed ? values.seed : 3u;
                output = {seed, seed, 0, 0xd3};
                if (key.empty()) {
                    if (stored.empty()) output.push_back(0x81000000);
                    else output.insert(output.end(), stored.begin() + 1, stored.end());
                } else {
                    auto value = found->second;
                    output.insert(output.end(), value.begin(), value.end());
                    output[4] |= 0x80000000u;
                }
                return output.size() * 4 <= capacity ? 0 : noMemory;
            }
            if (key.empty()) return bad;
            dict.erase(key);
            if (!values.save(dict)) return noMemory;
        }
        // Publish the dictionary byte count before invalidating client caches.
        e.publishValues(values);
        output = {values.seed};
        return 0;
    }
    // Selector 20: volatile is a hint. Preserve pixels, seed and GPU ownership
    // across state changes. Empty would require discarding every resident copy.
    uint32_t setPurgeable(uint32_t n, uint32_t requested, uint32_t& previous) {
        constexpr uint32_t empty = 2, keepCurrent = 3;
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        if (requested > keepCurrent) return bad;
        if (requested == empty) return unsupported;
        auto& e = it->second;
        auto& state = e.shared ? e.header()->purgeability : e.privatePurgeability;
        previous = uint32_t(requested == keepCurrent ? InterlockedCompareExchange(&state, 0, 0)
                                                     : InterlockedExchange(&state, LONG(requested)));
        return 0;
    }
    // Selector 4 returns the same task's mapping, with another reference.
    uint32_t lookup(uint32_t n, Output& out, uint32_t capacity = sizeof(Output)) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        if (capacity < (biPlanar(it->second.layout.format) ? sizeof(Output) : singleSize)) return bad;
        if (auto rc = retain(n)) return rc;
        describe(it->second, n, out);
        return 0;
    }
    uint32_t release(auto& guest, uint32_t n) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        if (!--it->second.refs) {
            unmap(guest, it->second);
            entries.erase(it);
        }
        return 0;
    }
    // Move the newly acquired reference into a queued MIG reply. A guessed
    // ID cannot access it before copyout. Queue disposal may lack a Guest.
    bool holdReply(uint32_t n) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return false;
        ++it->second.pending;
        return true;
    }
    bool hasPending(uint32_t n) const {
        auto it = entries.find(n);
        return it != entries.end() && it->second.pending;
    }
    bool finishReply(uint32_t n, bool delivered) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.pending) return false;
        --it->second.pending;
        if (!delivered && !--it->second.refs) retired = true;
        return true;
    }
    void retireAll() {
        for (auto& [n, e] : entries) { e.unlock(); e.refs = e.pending = 0; }
        retired = true;
    }
    void collect(auto& guest) {
        if (!retired) return;
        for (auto it = entries.begin(); it != entries.end();) {
            if (it->second.refs) { ++it; continue; }
            unmap(guest, it->second);
            it = entries.erase(it);
        }
        retired = false;
    }
    void clear(auto& guest) { retireAll(); collect(guest); }

    // Snapshot of eligibility, for use within one scheduler turn. Keep the
    // lease while reading the pixels, starting at layout.offset.
    std::optional<View> view(uint32_t n) const {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return {};
        auto& e = it->second;
        return View{e.layout, {e.pixels, static_cast<const uint8_t*>(e.pixels.get())}, !e.busy()};
    }

    uint32_t validateScanout(uint32_t id, uint32_t width, uint32_t height, size_t destinationStride) const {
        auto source = view(id);
        if (!source) return missing;
        if (!source->displayable) return busy;
        const auto& p = source->layout;
        // The display sink only accepts BGRA. Packed 10-bit intermediates
        // must be rendered by the guest before they can be presented.
        if (p.format != surfaceBGRA || p.bytesPerElement != 4 || p.width != width || p.height != height)
            return unsupported;
        const uint64_t pitch = uint64_t(width) * 4;
        if (destinationStride < pitch || !pitch || !height || pitch > p.stride ||
            uint64_t(p.stride) * height + p.offset > p.allocSize) return bad;
        if (pitch * height > (64u << 20)) return noMemory;
        return 0;
    }

    // Copy into the destination while the IOSurface lease is locked, avoiding
    // an intermediate frame allocation and a second full-frame copy.
    uint32_t copyTo(uint32_t id, uint32_t width, uint32_t height, uint8_t* pixels,
                    size_t destinationStride) const {
        if (!pixels) return bad;
        if (auto error = validateScanout(id, width, height, destinationStride)) return error;
        auto source = view(id);
        if (!source || !source->displayable) return busy;
        const auto& p = source->layout;
        const uint64_t pitch = uint64_t(width) * 4;
        auto& e = entries.at(id);
        if (e.shared && InterlockedCompareExchange(&e.header()->lock, 1, 0)) return busy;
        if (!transfer(e, false)) {
            if (e.shared) InterlockedExchange(&e.header()->lock, 0);
            return busy;
        }
        auto src = source->backing.get() + p.offset;
        for (size_t y = 0; y < height; ++y)
            std::memcpy(pixels + y * destinationStride, src + y * p.stride, size_t(pitch));
        if (e.shared) InterlockedExchange(&e.header()->lock, 0);
        return 0;
    }

    // Standalone display clients still receive an owned, tightly packed frame.
    uint32_t snapshot(uint32_t id, uint32_t width, uint32_t height, std::vector<uint8_t>& pixels) const {
        uint64_t size = uint64_t(width) * height * 4;
        if (!size || size > (64u << 20)) return noMemory;
        try { pixels.resize(size_t(size)); }
        catch (const std::bad_alloc&) { return noMemory; }
        return copyTo(id, width, height, pixels.data(), size_t(width) * 4);
    }

    // iokit_user_client_trap on an open IOCoreSurfaceRoot connection.
    uint32_t trap(auto& guest, uint32_t index, uint32_t n, uint64_t options, uint64_t seedOut) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        auto& e = it->second;
        auto state = static_cast<uint8_t*>(e.state.get());
        if (index < 2) {
            if (options > 1 || seedOut) return bad;
            return e.changeUses(unsigned(options), index == 0);
        }
        if (index == 2 || index == 3) {
            if (options & ~3ull) return unsupported;
            if (index == 2 && !e.acquire()) return busy;
            if (index == 3 && !e.locked) return bad;
            if (index == 2 && !transfer(e, false)) {
                e.unlock();
                return busy;
            }
            uint32_t seed;
            std::memcpy(&seed, state + seedOffset, sizeof seed);
            if (index == 3 && !(options & 1)) ++seed;
            if (seedOut) {
                uint32_t error = unsupported;
                if constexpr (requires { guest.copyOut(seedOut, &seed, sizeof seed); })
                    error = guest.copyOut(seedOut, &seed, sizeof seed) ? 0 : bad;
                if (error) {
                    if (index == 2) e.unlock();
                    return error;
                }
            }
            if (index == 3 && !(options & 1) && !transfer(e, true)) return busy;
            if (index == 3 && !(options & 1)) put(state, seedOffset, seed);
            if (index == 2) e.writer = !(options & 1);
            if (index == 3) e.unlock();
            return 0;
        }
        if (index == 8 || index == 9)
            return bulkAttachments(n, nullptr, bulkSize, index == 8 ? 0xe0 : options, index == 8);
        if (index != 4 && index != 5) return unsupported;
        if (options || seedOut) return bad;
        // 4 precedes the final release. Only 5 drops a reference.
        return index == 4 ? 0 : release(guest, n);
    }
};
} // namespace iuwp

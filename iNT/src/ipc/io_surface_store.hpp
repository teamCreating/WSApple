#pragma once
#include "io_surface.hpp"
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace iuwp {
// One store per guest task. A private ID is never a transferable Mach right.
// All store operations run on the guest scheduler. Only backing leases outlive it.
class IOSurfaceStore {
public:
    using Output = std::array<uint8_t, 0x120>;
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
    struct Entry {
        IOSurfaceLayout layout{};
        std::shared_ptr<void> pixels, state;
        uint64_t base = 0, status = 0;
        uint32_t refs = 1, pending = 0;
        bool locked = false;
        bool held() const { return refs > pending; }
    };
    std::map<uint32_t, Entry> entries;
    uint32_t last = 0;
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
        put(out.data(), 0x78, 0x100001000ull + n);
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

public:
    IOSurfaceStore() = default;
    IOSurfaceStore(const IOSurfaceStore&) = delete;
    IOSurfaceStore& operator=(const IOSurfaceStore&) = delete;

    // Selector 0. The dispatcher checks the parent scalar and reply capacity.
    uint32_t create(auto& guest, std::span<const uint8_t> serialized, Output& out) {
        if constexpr (!maps<decltype(guest)>) return unsupported;
        else {
            auto p = ioSurfaceLayout(serialized);
            if (!p) return bad;
            const auto size = (p->allocSize + page - 1) & ~(page - 1);
            if (last == UINT32_MAX || entries.size() >= 256 ||
                size + page > maxBytes - charged->load()) return noMemory;
            const auto n = ++last;
            auto& e = entries[n];
            e.layout = *p;
            e.pixels = allocate(size);
            e.state = allocate(page);
            if (!e.pixels || !e.state || guest.mapSessionView(e.base, p->allocSize, e.pixels)) {
                entries.erase(n);
                return noMemory;
            }
            put(e.state.get(), 0, 0x100001000ull + n);
            put(e.state.get(), 12, 1u);
            put(e.state.get(), 45, uint8_t(1));
            if (guest.mapSessionView(e.status, page, e.state)) {
                guest.unmapSessionView(e.base, p->allocSize, e.pixels);
                entries.erase(n);
                return noMemory;
            }
            describe(e, n, out);
            return 0;
        }
    }
    uint32_t retain(uint32_t n) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        if (it->second.refs == UINT32_MAX) return noMemory;
        ++it->second.refs;
        return 0;
    }
    // Selector 4 returns the same task's mapping, with another reference.
    uint32_t lookup(uint32_t n, Output& out) {
        if (auto rc = retain(n)) return rc;
        describe(entries.at(n), n, out);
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
        for (auto& [n, e] : entries) e.refs = e.pending = 0;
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
        return View{e.layout, {e.pixels, static_cast<const uint8_t*>(e.pixels.get())}, !e.locked};
    }

    // Only the current task's delivered, unlocked mappings can be scanned out.
    // Neither guest pointers nor writable aliases escape the scheduler turn.
    uint32_t snapshot(uint32_t id, uint32_t width, uint32_t height, std::vector<uint8_t>& pixels) const {
        auto source = view(id);
        if (!source) return missing;
        if (!source->displayable) return busy;
        const auto& p = source->layout;
        if (p.format != 0x42475241 || p.bytesPerElement != 4 || p.width != width || p.height != height)
            return unsupported;
        const uint64_t pitch = uint64_t(width) * 4;
        if (!pitch || !height || pitch > p.stride || uint64_t(p.stride) * height + p.offset > p.allocSize)
            return bad;
        if (pitch * height > (64u << 20)) return noMemory;
        try {
            pixels.resize(size_t(pitch * height));
        } catch (const std::bad_alloc&) { return noMemory; }
        auto src = source->backing.get() + p.offset;
        for (size_t y = 0; y < height; ++y)
            std::memcpy(pixels.data() + y * pitch, src + y * p.stride, size_t(pitch));
        return 0;
    }

    // iokit_user_client_trap on an open IOCoreSurfaceRoot connection.
    uint32_t trap(auto& guest, uint32_t index, uint32_t n, uint64_t options, uint64_t seedOut) {
        auto it = entries.find(n);
        if (it == entries.end() || !it->second.held()) return missing;
        auto& e = it->second;
        auto state = static_cast<uint8_t*>(e.state.get());
        if (index < 2) {
            if (options > 1 || seedOut) return bad;
            uint64_t count;
            std::memcpy(&count, state + 24, sizeof count);
            if (index ? !count : count == UINT64_MAX) return bad;
            put(state, 24, index ? count - 1 : count + 1);
            return 0;
        }
        if (index == 2 || index == 3) {
            if (options & ~3ull) return unsupported;
            if (index == 2 && e.locked) return busy;
            if (index == 3 && !e.locked) return bad;
            uint32_t seed;
            std::memcpy(&seed, state + 12, sizeof seed);
            if (index == 3 && !(options & 1)) ++seed;
            if (seedOut) {
                if constexpr (requires { guest.copyOut(seedOut, &seed, sizeof seed); }) {
                    if (!guest.copyOut(seedOut, &seed, sizeof seed)) return bad;
                } else return unsupported;
            }
            put(state, 12, seed);
            e.locked = index == 2;
            return 0;
        }
        if (index != 4 && index != 5) return unsupported;
        if (options || seedOut) return bad;
        // 4 precedes the final release. Only 5 drops a reference.
        return index == 4 ? 0 : release(guest, n);
    }
};
} // namespace iuwp

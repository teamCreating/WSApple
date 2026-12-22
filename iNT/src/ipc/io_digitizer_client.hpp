// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "io_digitizer_event.hpp"
#include "mig.hpp"
#include <cstdio>

namespace iuwp {
using PollPowerButton = std::function<std::optional<std::pair<uint64_t, uint64_t>>()>;

// The event service plugin is the sole consumer. Neither a client nor a
// notification port can outlive its subscription and acquire a new stream.
class IODigitizerClient {
    static constexpr uint32_t unsupported = 0xe00002c7, busy = 0xe00002d5;
    static constexpr int32_t bad = -304;
    std::shared_ptr<void> view;
    std::weak_ptr<void> outstanding;
    uint64_t base = 0;
    IODataQueue queue;
    uint32_t owner = 0;
    bool closing = false, revokePending = false, retired = false, unread = false;
    unsigned tracedContacts = 0;
    uint64_t previousTicks = 0;
    std::function<bool(bool)> subscribe;
    PollPointer poll;
    DigitizerEdge edge;
    PollPowerButton press;

    static uint64_t machTicks(uint64_t ns) {
        if (ns > INT64_MAX) return 0;
        return idroid::commpage::guestTicks(ns);
    }
    static constexpr size_t keyBytes = IOPowerPress::value_type{}.size();

    void detach(auto& guest) {
        if constexpr (requires { guest.unmapSessionView(base, queue.page, view); }) {
            if (view) guest.unmapSessionView(base, queue.page, view);
        }
        view.reset();
        base = 0;
    }
    uint32_t map(auto& guest) {
        if constexpr (requires { guest.mapSessionView(base, queue.page, view);
                                 guest.unmapSessionView(base, queue.page, view); }) {
            // Aliases retained by the guest stay charged until the last page
            // is gone. Never reuse storage with a previous read cursor.
            if (!outstanding.expired()) return busy;
            auto* p = VirtualAlloc(nullptr, queue.page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!p) return 3;
            view = std::shared_ptr<void>(p, [](void* data) { VirtualFree(data, 0, MEM_RELEASE); });
            outstanding = view;
            retired = false;
            queue.reset(p);
            if (auto kr = guest.mapSessionView(base, queue.page, view)) {
                view.reset();
                base = 0;
                return kr;
            }
            return 0;
        } else return unsupported;
    }

public:
    static constexpr uint32_t notify64 = 2867;
    uint32_t wake = 0;
    void bind(std::function<bool(bool)> control, PollPointer source, const auto& display) {
        const float rim = 2.f * 460 / 25.4f / display.scale;
        edge = {rim / display.width, rim / display.height};
        subscribe = std::move(control);
        poll = std::move(source);
    }
    void bindPowerButton(std::function<bool(bool)> control, PollPowerButton source) {
        subscribe = std::move(control);
        press = std::move(source);
    }
    void unsubscribe(auto drop) {
        if (wake) {
            // The old queue can contain unread input. A new subscriber must
            // map a fresh page to get a clean empty-to-nonempty transition.
            retired = true;
            unread = false;
            tracedContacts = 0;
            previousTicks = 0;
            edge.contact = 0;
            revokePending = !subscribe(false);
            drop(std::exchange(wake, 0));
        }
    }
    void unmapOwner(uint32_t name, auto& guest) {
        if (owner && owner == name) detach(guest);
    }
    void release(uint32_t name, auto drop) {
        if (!owner || owner != name) return;
        unsubscribe(drop);
        owner = 0;
        closing = false;
        view.reset();
        base = 0;
    }
    bool complex(uint32_t id) const {
        using namespace idroid::gen;
        return id == MIG_io_connect_map_memory_into_task || id == MIG_io_connect_unmap_memory_from_task ||
               id == MIG_io_connect_set_properties || id == notify64;
    }
    std::vector<uint8_t> request(const idroid::ipc::MsgArgs& m, Bytes input, auto& guest,
                                  KernelMessages::IOObject& object, auto retain, auto drop, bool trace) {
        using namespace idroid::gen;
        auto reply = [&](int32_t kr) { return KernelMessages::response(m, kr); };
        auto word = [&](size_t pos) { return field<uint32_t>(input.data() + pos); };
        auto wide = [&](size_t pos) { return field<uint64_t>(input.data() + pos); };
        if (object.consumed) return reply(4);
        if (m.id == MIG_io_service_close) {
            if (input.size() != 24) return reply(bad);
            if (owner == m.remote) {
                detach(guest);
                release(m.remote, drop);
            }
            object.consumed = true;
            return reply(0);
        }
        if (m.id == MIG_io_connect_method) {
            auto method = ioMethodRequest(input);
            if (!method) return reply(bad);
            auto& q = *method;
            if (q.selector > 1 || q.scalarCount != 1 || q.scalars[0] || !q.input.empty() ||
                q.inputLength || q.outputLength || q.inlineCapacity || q.scalarCapacity) return reply(unsupported);
            if (!q.selector) {
                if (owner) return reply(busy);
                owner = m.remote;
            } else {
                // The stock plugin stops delivery before it unregisters
                // notifications and explicitly unmaps its original address.
                if (owner != m.remote || closing) return reply(4);
                closing = true;
                unsubscribe(drop);
            }
            return KernelMessages::response(m, 0, ioScalarOutput(std::array<uint64_t, 0>{}));
        }
        if (!complex(m.id)) return reply(-303);
        if (owner != m.remote) return reply(4);
        if (m.id == MIG_io_connect_set_properties) {
            // IOConnectSetCFProperties uses one physical-copy OOL descriptor.
            // IOKit reports the driver's status separately from the MIG status.
            if (input.size() != 56 || word(24) != 1 || word(36) != 0x01000000 ||
                word(44) || word(48) != 1 || word(40) != word(52) || !word(40) ||
                word(40) > 16384 || !wide(28)) return reply(bad);
            if (wide(28) > UINT64_MAX - word(40)) return reply(1);
            std::vector<uint8_t> data(word(40));
            if (!guest.copyIn(wide(28), data.data(), data.size())) return reply(1);
            IOPropertyInfo info{};
            auto parsed = ioServiceMatch(data, std::span(&info, 1));
            if (trace && parsed) {
                // Only identify property names seen on the stock event service.
                std::fprintf(stderr, " hid-properties bytes=%zu", data.size());
                if (info.key == "DeviceOpenedByEventSystem" || info.key == "LogLevel" ||
                    info.key == "QuantizationDPI" || info.key == "TouchDetectionMode")
                    std::fprintf(stderr, " key=%.*s kind=%u", int(info.key.size()), info.key.data(), info.kind);
                else std::fprintf(stderr, " key=other kind=%u", info.kind);
            }
            return KernelMessages::response(m, 0, std::array<uint32_t, 1>{parsed ? unsupported : 0xe00002c2u});
        }
        bool mapping = m.id == MIG_io_connect_map_memory_into_task;
        if (input.size() != (mapping ? 72u : 60u) || word(24) != 1 || word(32) ||
            word(40) || word(44) != 1 || word(48)) return reply(bad);
        if (m.id == notify64) {
            auto port = word(28);
            if (word(36) != (20u << 16) || wide(52)) return reply(bad);
            if (!port) {
                unsubscribe(drop);
                return reply(0);
            }
            if (closing || retired || !view || wake) return reply(busy);
            if (revokePending && !subscribe(false)) return reply(busy);
            revokePending = false;
            if (!retain(port)) return reply(17);
            if (!subscribe(true)) {
                drop(port);
                return reply(busy);
            }
            wake = port;
            return reply(0);
        }
        if (word(28) != idroid::ipc::kTaskName || word(36) != (19u << 16)) return reply(bad);
        if (!mapping) {
            if (!view || wide(52) != base || wake) return reply(4);
            detach(guest);
            return reply(0);
        }
        if (closing) return reply(4);
        if (wide(52) || wide(60) || word(68) != 1) return reply(bad);
        if (auto kr = map(guest)) return reply(int32_t(kr));
        return KernelMessages::response(m, 0, std::array<uint32_t, 4>{
            uint32_t(base), uint32_t(base >> 32), queue.page, 0});
    }
    // Only the plugin advances head. Reuse reserve's header and tail
    // checks, including its wrap handling. No event payload is inspected.
    bool takeDrained() {
        if (!unread || !view || !wake || retired) return false;
        auto slot = queue.reserve(view.get(), press ? keyBytes : 376);
        if (!slot || !slot->empty) return false;
        unread = false;
        return true;
    }
    // Space is checked before taking input, including room for a wakeup.
    // The guest can't run between reserve and put on this worker.
    void drain(auto notify, bool trace) {
        if (!wake || !view) return;
        for (int i = 0; i < 16; ++i) {
            bool signal = false;
            if (press) {
                if (!queue.canPutPair(view.get(), keyBytes)) break;
                auto times = press();
                if (!times) break;
                auto data = ioPowerButtonEvents(machTicks(times->first), machTicks(times->second),
                                                KernelMessages::powerButtonID);
                if (!data) continue;
                if (!queue.putPair(view.get(), *data, signal)) break;
            } else {
                if (!queue.reserve(view.get(), 376)) break;
                auto p = poll();
                if (!p) break;
                const auto ticks = machTicks(p->time_ns);
                auto next = edge;
                auto data = ioDigitizerEvent(*p, ticks, KernelMessages::digitizerID, next.sample(*p));
                if (!data) continue;
                if (!queue.put(view.get(), *data, signal)) break;
                edge = next;
                // A wake can cover several samples. Log only accepted phases
                // and relative guest time, never contact IDs or positions.
                if (trace && tracedContacts < 64) {
                    constexpr auto perMs = idroid::commpage::kFrequency / 1000;
                    const auto now = idroid::commpage::absolute_time();
                    const auto interval = previousTicks && ticks >= previousTicks ? ticks - previousTicks : 0;
                    std::fprintf(stderr, "\nwindow-hid contact phase=%u interval-ms=%llu lag-ms=%llu\n",
                                 unsigned(p->phase), static_cast<unsigned long long>(interval / perMs),
                                 static_cast<unsigned long long>(now >= ticks ? (now - ticks) / perMs : 0));
                    ++tracedContacts;
                    previousTicks = ticks;
                }
            }
            unread = true;
            if (signal) notify();
        }
    }
};
} // namespace iuwp

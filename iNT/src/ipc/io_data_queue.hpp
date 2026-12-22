// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace iuwp {
// One 16 KiB guest page. IODataQueueMemory counts only its data area.
// The producer and emulated CPU run serially in the worker. Only head is
// supplied by the consumer, and offsets are checked against the real page.
class IODataQueue {
    uint32_t tail = 0;

    struct Header { uint32_t size, head, end; };
    static_assert(sizeof(Header) == 12);

public:
    static constexpr uint32_t page = 0x4000, capacity = page - sizeof(Header);
    void reset(void* view) {
        Header initial{capacity, 0, 0};
        std::memcpy(view, &initial, sizeof initial);
        tail = 0;
    }
    struct Slot {
        uint32_t offset;
        bool empty;
    };
private:
    // Match IODataQueuePeek. The end offset may equal capacity. On wrap
    // the old tail needs a length marker unless fewer than four bytes fit.
    template<size_t N>
    std::optional<std::array<Slot, N>> reserveEntries(const void* view, size_t bytes) const {
        if (!view || !bytes || bytes > capacity - 4 || (bytes & 3)) return {};
        Header h{};
        std::memcpy(&h, view, sizeof h);
        if (h.size != capacity || h.end != tail || h.head > capacity || (h.head & 3)) return {};
        const auto length = uint32_t(bytes) + 4;
        std::array<Slot, N> slots{};
        for (auto& slot : slots) {
            slot = {h.end, h.head == h.end};
            if (h.head > h.end) {
                if (length >= h.head - h.end) return {};
            } else if (length > capacity - h.end) {
                if (length >= h.head) return {};
                slot.offset = 0;
            }
            h.end = slot.offset + length;
        }
        return slots;
    }
    void writeEntry(void* view, Slot slot, std::span<const uint8_t> data) {
        auto* base = static_cast<uint8_t*>(view) + sizeof(Header);
        auto bytes = uint32_t(data.size());
        if (slot.offset != tail && tail <= capacity - 4)
            std::memcpy(base + tail, &bytes, 4);
        std::memcpy(base + slot.offset, &bytes, 4);
        std::memcpy(base + slot.offset + 4, data.data(), data.size());
        tail = slot.offset + bytes + 4;
    }
public:
    std::optional<Slot> reserve(const void* view, size_t bytes) const {
        auto slots = reserveEntries<1>(view, bytes);
        if (!slots) return {};
        return slots->front();
    }
    bool canPutPair(const void* view, size_t bytes) const {
        return reserveEntries<2>(view, bytes).has_value();
    }
    bool put(void* view, std::span<const uint8_t> data, bool& wake) {
        auto slot = reserve(view, data.size());
        if (!slot) return false;
        writeEntry(view, *slot, data);
        std::atomic_ref(static_cast<Header*>(view)->end).store(tail, std::memory_order_release);
        wake = slot->empty;
        return true;
    }
    // Reserve both entries against one validated cursor snapshot, including
    // wrap between entries. A consumer must never see an isolated key down.
    template<size_t N>
    bool putPair(void* view, const std::array<std::array<uint8_t, N>, 2>& data, bool& wake) {
        auto slots = reserveEntries<2>(view, N);
        if (!slots) return false;
        writeEntry(view, (*slots)[0], data[0]);
        writeEntry(view, (*slots)[1], data[1]);
        std::atomic_ref(static_cast<Header*>(view)->end).store(tail, std::memory_order_release);
        wake = slots->front().empty;
        return true;
    }
};
} // namespace iuwp

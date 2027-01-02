// SPDX-License-Identifier: GPL-3.0-or-later
// Simple inline MIG replies adapted from iDroid kernel/mig.cpp, 2026-12-16.
#pragma once
#include "session_ipc.hpp"
#include "io_matching.hpp"
#include "io_registry.hpp"
#include "io_power_source.hpp"
#include "io_digitizer.hpp"
#include "io_data_queue.hpp"
#include "io_method.hpp"
#include "io_surface_store.hpp"
#include "../loader/image.hpp"
#include "../runtime/display.hpp"
#include "../runtime/npu.hpp"
#include "../guest/present.h"
#include <bit>
#include "../../third_party/ioswine/xpcwire.hpp"
#include "../../third_party/ioswine/scene.hpp"
#include "kernel/gen/mig_names.inc"
#include "kernel/ipc_types.h"
#include "kernel/commpage.h"
#include <array>
#include <utility>
#include <set>

namespace iuwp {
class KernelMessages {
    static constexpr int32_t badId = -303, badArguments = -304, invalidArgument = 4;
    // XNU osfmk/mach/restartable.defs, outside the generated MIG table.
    static constexpr uint32_t registerRanges = 8000, synchronizeRanges = 8001;
    struct Range { uint64_t start; uint16_t length, recovery; uint32_t flags; };
    static_assert(sizeof(Range) == 16);
    std::vector<Range> ranges;
    ClipboardAction clipboard;
    TakeDocuments documentDrop;
    uint32_t clipboardListener = 0;
    std::optional<IuwpImeCaret> stagedCaret;
    Frame retained{};
    uint64_t retainedSerial = 0;
    Image::Code allImages{};
    bool finalDyldInfo = false;

    mutable std::set<std::string> observedServices;
    // Inline lookup replies follow ioswine libsystem_kernel/src/launchd.c.
    std::vector<uint8_t> lookup(const idroid::ipc::MsgArgs& m, Bytes request, bool trace) const {
        auto name = ioswine::xpc::lookupName(request.subspan(24));
        uint32_t port = name ? displayService(*name) : 0;
        if (name && *name == "com.apple.frontboard.systemappservices") port = frontBoardPort;
        if (name && *name == "com.apple.backboard.hid-services.xpc") port = hidPort;
        if (name && *name == "com.apple.trustd") port = trustPort;
        if (name && *name == "com.apple.securityd") port = keychainPort;
        if (name && *name == IUWP_DISPLAY_SERVICE) port = presentPort;
        if (name && *name == IUWP_NPU_SERVICE) port = npuPort;
        const int error = port ? 0 : name ? 124 : 22;
        if (name) serviceLookup(*name, port ? "builtin" : "unresolved");
        if (trace && name) {
            std::fprintf(stderr, " lookup=");
            for (unsigned char c : *name) std::fputc(c > 32 && c < 127 ? c : '?', stderr);
            std::fprintf(stderr, " lookup-port=%x lookup-error=%d", port, error);
        }
        auto body = port ? ioswine::xpc::reply(error, true, pid, 1) : ioswine::xpc::reply(error);
        uint32_t size = uint32_t(body.size()) + (port ? 40u : 24u);
        uint32_t header[] = {(18u << 8) | (port ? 0x80000000u : 0u), size, 0, m.local, 0, 0x20000000,
                             1, port, 0, 17u << 16};
        std::vector<uint8_t> bytes(size);
        auto offset = size - body.size();
        std::memcpy(bytes.data(), header, offset);
        std::memcpy(bytes.data() + offset, body.data(), body.size());
        return bytes;
    }

    int32_t registerRestartable(Bytes request) {
        if (request.size() < 36 || request[28] != 1) return badArguments;
        auto count = field<uint32_t>(request.data() + 32);
        if (count > 64 || request.size() != 36 + count * sizeof(Range)) return badArguments;
        if (!count) return invalidArgument;
        std::vector<Range> input(count);
        std::memcpy(input.data(), request.data() + 36, count * sizeof(Range));
        std::sort(input.begin(), input.end(), [](const Range& a, const Range& b) {
            return a.start < b.start || (a.start == b.start && a.length < b.length);
        });
        uint64_t end = 0;
        for (auto r : input) {
            if (r.flags || r.length > 4096 || r.recovery > 4096 || r.start < end ||
                r.start > UINT64_MAX - std::max(r.length, r.recovery)) return invalidArgument;
            end = r.start + r.length;
        }
        if (!ranges.empty()) return 46;
        ranges = std::move(input);
        return 0;
    }

public:
    static std::vector<uint8_t> emptyExceptionPorts(const idroid::ipc::MsgArgs& m) {
        // As in iDroid, MIG uses a fixed array of null descriptors followed
        // by NDR and a shared count of zero for the variable-length arrays.
        constexpr uint32_t count = 32, ndr = 7 + 3 * count;
        std::array<uint32_t, ndr + 3> words{0x80001200, 0, 0, m.local, 0, m.id + 100, count};
        words[1] = sizeof words;
        for (size_t i = 0; i < count; ++i) words[9 + 3 * i] = 17u << 16;
        words[ndr + 1] = 1;
        std::vector<uint8_t> bytes(sizeof words);
        std::memcpy(bytes.data(), words.data(), sizeof words);
        return bytes;
    }
    static std::vector<uint8_t> response(const idroid::ipc::MsgArgs& m, int32_t kr,
                                         std::span<const uint32_t> payload = {}) {
        // Delivered send-once reply, NDR for little-endian ARM64, return code.
        uint32_t size = 36 + uint32_t(payload.size_bytes());
        uint32_t header[] = {18u << 8, size, 0, m.local, 0, m.id + 100, 0, 1, uint32_t(kr)};
        std::vector<uint8_t> bytes(size);
        std::memcpy(bytes.data(), header, sizeof header);
        if (!payload.empty()) std::memcpy(bytes.data() + sizeof header, payload.data(), payload.size_bytes());
        return bytes;
    }

private:
    template<class Read>
    uint32_t windowScene(Frame& frame, uint64_t pixels, uint64_t commands, Read& read) {
        IuwpRetainedScene input{};
        const auto size = offsetof(IuwpRetainedScene, draws) + sizeof(IWLayerDraw) * frame.layers;
        if (!commands || commands > UINT64_MAX - size || !read(commands, &input, size)) return 1;
        uint64_t all = UINT64_MAX >> (64 - frame.layers);
        if (input.scene.width != frame.width || input.scene.height != frame.height ||
            frame.width > IW_SCENE_MAX_DIM || frame.height > IW_SCENE_MAX_DIM ||
            input.scene.count != frame.layers || input.scene.output != IW_SCENE_READBACK ||
            !input.scene.frame || input.scene.frame == input.base || (input.changed & ~all))
            return invalidArgument;
        if (input.base) {
            if (input.base != retained.retainedFrame || retained.width != frame.width ||
                retained.height != frame.height || retained.layers != frame.layers)
                return invalidArgument;
        } else if (input.changed != all) {
            return invalidArgument;
        }
        // This version accepts exactly the full viewport texture subset of
        // ioswine op20. Unrecognized geometry or effects must use snapshots.
        for (uint32_t i = 0; i < frame.layers; ++i) {
            const auto& draw = input.draws[i];
            const float rect[] = {0, 0, float(frame.width), float(frame.height)};
            const float uv[] = {0, 0, 1, 1};
            const float zero[4]{};
            const auto same = [](const float* a, const float (&b)[4]) { return std::equal(b, b + 4, a); };
            if (draw.kind != IW_SCENE_TEXTURE || draw.texture != i + 1 || draw.opacity != 1 ||
                draw.corner || draw.sigma || !same(draw.dst, rect) || !same(draw.clip, rect) ||
                !same(draw.uv, uv) || !same(draw.mask, zero) || !same(draw.rgba, zero))
                return invalidArgument;
        }
        const auto bytes = frame.bgra.size() / frame.layers;
        for (uint32_t i = 0; i < frame.layers; ++i) {
            const auto offset = i * bytes;
            auto dst = frame.bgra.data() + offset;
            if (input.changed & (1ull << i)) {
                if (!read(pixels + offset, dst, bytes)) return 1;
            } else {
                std::memcpy(dst, retained.bgra.data() + offset, bytes);
            }
        }
        frame.retainedFrame = input.scene.frame;
        frame.retainedBase = input.base;
        frame.retainedBaseStamp = input.base ? retained.retainedStamp : 0;
        // The window may have skipped a full replacement that reused a
        // guest generation number. Compare host stamps on the UI thread.
        frame.retainedStamp = ++retainedSerial;
        frame.changedLayers = input.changed;
        return 0;
    }

public:
    uint64_t synchronization = 0;
    uint64_t restartPC(uint64_t pc) const {
        for (auto r : ranges)
            if (pc > r.start && pc - r.start < r.length) return r.start + r.recovery;
        return pc;
    }
    static std::vector<uint8_t> portReply(const idroid::ipc::MsgArgs& m, uint32_t name) {
        uint32_t reply[] = {0x80000000u | (18u << 8), 40, 0, m.local, 0, m.id + 100,
                            1, name, 0, 17u << 16};
        std::vector<uint8_t> bytes(sizeof reply);
        std::memcpy(bytes.data(), reply, sizeof reply);
        return bytes;
    }
    static constexpr uint32_t systemClock = 0x403, calendarClock = 0x303;
    static constexpr uint32_t bootstrap = 0x503;
    static constexpr uint32_t taskVoucher = 0x603;
    uint32_t ioMain = 0, amfiService = 0, amfiClient = 0, powerRoot = 0, aksService = 0;
    uint32_t powerSource = 0;
    std::function<IOPowerSample()> readPower;
    uint32_t armIO = 0, displayNode = 0, framebuffer = 0, surfaceRoot = 0;
    uint32_t gpuService = 0;
    std::string gpuName;
    uint32_t digitizer = 0, backlight = 0, powerButton = 0;
    uint32_t buttons = 0, product = 0, chosen = 0, registryRoot = 0;
    // 24C69 MobileGestalt recognizes these portrait mode tuples at 460 ppi.
    // The dimensions selected by the caller still drive the actual panel.
    bool knownPhonePanel() const {
        return chosen && display.scale == 3 &&
               ((display.width == 390 && display.height == 844) ||
                (display.width == 393 && display.height == 852));
    }
    static constexpr uint64_t digitizerID = 0x100002001ull;
    static constexpr uint64_t backlightID = 0x100002002ull;
    static constexpr uint64_t powerButtonID = 0x100002003ull;
    bool panelPowered = true;
    // Separate from the application's IUWP_PRESENT_* service. Success means
    // that the host has committed this exact frame, not just queued a repaint.
    std::function<bool(Frame, uint32_t token, uint32_t surface)> scanout;
    std::function<bool()> initiallyBlank;
    std::function<bool(uint32_t previous, uint32_t token)> clearScanout;
    std::function<void(uint32_t offToken)> panelPower;
    // A primary-only update retains the backdrop of the same connection.
    uint32_t blackSwap = 0, clearedSwap = 0;
    bool primaryVisible = false;
    uint32_t nextSwap = 0;
    // 2884 is FUNC_NAME in the generated table. Its references are 64-bit.
    static constexpr uint32_t ioNotify64 = 2884, ioInterest64 = 2869;
    bool ioNotification(const idroid::ipc::MsgArgs& m) const {
        return ioMain && m.remote == ioMain &&
               (m.id == ioNotify64 || m.id == idroid::gen::MIG_io_service_add_notification_bin);
    }
    struct IOObject {
        uint32_t wake, service;
        bool consumed = false;
        enum Kind { iterator, interest, connection } kind = iterator;
        // The first iterator result is service. Subsequent results belong
        // to the same device-tree walk or window HID service list.
        std::array<uint32_t, 4> following{};
        uint8_t cursor = 0;
        // Only live framebuffer connections use these. Tokens are unique
        // across the task, and become usable when SwapBegin is copied out.
        uint32_t offered = 0, pending = 0, slot = 0;
        std::array<uint32_t, 32> completed{};
    };
    struct SwapReply { uint32_t client = 0, token = 0; };
    static std::vector<uint8_t> surfaceMethod(const idroid::ipc::MsgArgs& m, const IOMethodRequest& q,
                                              auto& guest, IOSurfaceStore& surfaces, uint32_t& pending) {
        if (q.selector == 13) {
            if (q.scalarCount || !q.input.empty() || q.inputLength || q.scalarCapacity ||
                q.inlineCapacity != 40 || q.outputLength) return response(m, int32_t(IOSurfaceStore::bad));
            return response(m, 0, surfaceLimits);
        }
        if (q.selector == 54) {
            if (q.scalarCount || q.scalarCapacity || q.inputLength || q.outputLength || q.inlineCapacity)
                return response(m, int32_t(IOSurfaceStore::bad));
            if (auto kr = surfaces.registerBridgedKeys(q.input)) return response(m, int32_t(kr));
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 0>{}));
        }
        if (q.selector == 5 || q.selector == 27 || q.selector == 43 || q.selector == 58) {
            const auto& s = q.scalars;
            const unsigned inputs = q.selector == 5 ? 2 : q.selector == 27 ? 0 : q.selector == 43 ? 4 : 5;
            if (q.scalarCount != inputs || q.inputLength || q.outputLength || q.inlineCapacity ||
                q.scalarCapacity != (q.selector == 58 ? 3u : 0u) || s[0] > UINT32_MAX ||
                q.input.size() != (q.selector == 27 ? 0xa0u : 0u))
                return response(m, int32_t(IOSurfaceStore::bad));
            const auto id = uint32_t(s[0]);
            uint32_t kr;
            if (q.selector == 58) {
                // No transaction producer is registered. Leave the caller's
                // record array untouched and return an empty transaction list.
                if (!surfaces.view(id)) return response(m, int32_t(IOSurfaceStore::missing));
                return response(m, 0, ioScalarOutput(std::array<uint64_t, 3>{}));
            } else if (q.selector == 43) {
                kr = surfaces.setDetachMode(id, s[1], s[2], s[3]);
            } else if (q.selector == 5) {
                if (s[1] > UINT8_MAX) return response(m, int32_t(IOSurfaceStore::bad));
                std::array<uint8_t, 59> matrix{};
                matrix[58] = uint8_t(s[1]);
                kr = surfaces.bulkAttachments(id, matrix.data(), matrix.size(), 1u << 5);
            } else {
                const auto data = q.input.data();
                kr = surfaces.bulkAttachments(field<uint32_t>(data + 0x98), data,
                                             field<uint64_t>(data + 0x88), field<uint64_t>(data + 0x90));
            }
            if (kr) return response(m, int32_t(kr));
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 0>{}));
        }
        if (q.selector >= 9 && q.selector <= 11) {
            if (q.scalarCount || q.scalarCapacity || q.inputLength || (q.outputLength && q.selector != 10))
                return response(m, int32_t(IOSurfaceStore::bad));
            std::vector<uint32_t> out;
            auto capacity = q.outputLength ? uint32_t(q.outputLength) : q.inlineCapacity;
            if (auto kr = surfaces.valueMethod(q.selector, q.input, capacity, out))
                return response(m, int32_t(kr));
            if (q.outputLength) {
                auto bytes = uint32_t(out.size() * 4);
                if (bytes && !guest.copyOut(q.outputAddress, out.data(), bytes))
                    return response(m, int32_t(IOSurfaceStore::bad));
                return response(m, 0, std::array<uint32_t, 4>{0, 0, bytes, 0});
            }
            std::vector<uint32_t> words(4 + out.size());
            words[0] = uint32_t(out.size() * 4);
            std::copy(out.begin(), out.end(), words.begin() + 1);
            return response(m, 0, words);
        }
        if (q.selector == 20 || q.selector == 35) {
            if (q.scalarCount != 2 || q.scalarCapacity != 1 || !q.input.empty() || q.inputLength ||
                q.outputLength || q.inlineCapacity || q.scalars[0] > UINT32_MAX)
                return response(m, int32_t(IOSurfaceStore::bad));
            if (q.selector == 20) { // 24C69 IOSurfaceClientSetPurgeable
                if (q.scalars[1] > UINT32_MAX) return response(m, int32_t(IOSurfaceStore::bad));
                uint32_t previous = 0;
                if (auto code = surfaces.setPurgeable(uint32_t(q.scalars[0]), uint32_t(q.scalars[1]), previous))
                    return response(m, int32_t(code));
                return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{previous}));
            }
            // IOSurfaceClientCreateMachPortWithOptions
            if (q.scalars[1]) return response(m, int32_t(IOSurfaceStore::unsupported));
            std::shared_ptr<IOSurfaceStore::Shared> surface;
            if (auto code = surfaces.publish(uint32_t(q.scalars[0]), surface))
                return response(m, int32_t(code));
            auto name = guest.createSurfacePort(surface);
            if (!name) return response(m, int32_t(IOSurfaceStore::noMemory));
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{name}));
        }
        if (q.selector != 0 && q.selector != 4 && q.selector != 34)
            return response(m, int32_t(IOSurfaceStore::unsupported));
        IOSurfaceStore::Output descriptor{};
        if (q.scalarCount != 1 || q.scalarCapacity || q.inputLength || q.outputLength ||
            q.inlineCapacity < IOSurfaceStore::singleSize || q.scalars[0] > UINT32_MAX ||
            (q.selector == 0 ? q.scalars[0] != 0 : !q.input.empty())) return response(m, int32_t(IOSurfaceStore::bad));
        auto value = uint32_t(q.scalars[0]);
        auto kr = q.selector == 0 ? surfaces.create(guest, q.input, descriptor, q.inlineCapacity) :
                  q.selector == 34 ? surfaces.fromPort(guest, guest.surfacePort(value), descriptor) :
                                     surfaces.lookup(value, descriptor, q.inlineCapacity);
        if (kr) return response(m, int32_t(kr));
        const auto size = IOSurfaceStore::wireSize(descriptor);
        pending = IOSurfaceStore::id(descriptor);
        if (!surfaces.holdReply(pending)) throw std::logic_error("missing IOSurface reply reference");
        std::array<uint32_t, 4 + sizeof descriptor / 4> words{size};
        std::memcpy(words.data() + 1, descriptor.data(), size);
        return response(m, 0, std::span(words).first(4 + size / 4));
    }
    uint32_t swapEnd(IOObject& client, const IOMethodRequest& q, const IOSurfaceStore& surfaces) {
        using Store = IOSurfaceStore;
        // 24C69 IOMobileFramebufferSwapEnd sends the 0x830 bytes at client+0x18.
        if (q.scalarCount || q.scalarCapacity || q.input.size() != 0x830 ||
            q.inlineCapacity || q.inputLength || q.outputLength) return Store::bad;
        auto word = [&](size_t offset) { return field<uint32_t>(q.input.data() + offset); };
        const uint32_t token = word(0xd8), id = word(0xdc);
        if (!token || token != client.pending) return Store::bad;
        const bool black = blackSwap &&
            std::ranges::find(client.completed, blackSwap) != client.completed.end();
        if (!id) {
            if (!panelPowered || !scanout || token != nextSwap) return Store::bad;
            // A NULL SwapSetLayer sets both bits. With bit 31 absent the
            // background is unchanged. Do not infer one from black pixels.
            const bool primary = word(0x18c) == 1 && word(0x190) == 1;
            if (primary && !black) return Store::bad;
            if (primary && primaryVisible) {
                auto nonzero = [](uint8_t b) { return b != 0; };
                if (word(0x194) ||
                    std::ranges::any_of(q.input.subspan(0xdc, 0x18c - 0xdc), nonzero) ||
                    std::ranges::any_of(q.input.subspan(0x2e8, 0x28), nonzero)) return Store::bad;
            } else {
                // QuartzCore can repeat the primary withdrawal before the
                // power-off clear. Both still advance the panel token.
                std::array<uint32_t, 0x830 / 4> clear{};
                clear[0xd8 / 4] = token;
                clear[0x18c / 4] = clear[0x190 / 4] = primary ? 1 : 0x80000007;
                if (primary) {
                    // SwapSetTimestamps can fill seven independent uint64_t
                    // slots. They are informational, never pointers or fences.
                    std::memcpy(clear.data(), q.input.data(), 7 * sizeof(uint64_t));
                    // QuartzCore's second SwapDebugInfo word can mark a
                    // NULL layer. Leave all other debug fields zero.
                    auto flags = field<uint64_t>(q.input.data() + 0x48);
                    if (flags & ~uint64_t{0x2e}) return Store::bad;
                    clear[0x48 / 4] = uint32_t(flags);
                    // Even with a NULL surface, 24C69 SwapSetLayer maps
                    // the low nibble through an eight-value mode table
                    // and expands flag bits 5, 31, 6..10 into bytes.
                    if (word(0x19c) > 7) return Store::bad;
                    clear[0x19c / 4] = word(0x19c);
                    auto bytes = reinterpret_cast<uint8_t*>(clear.data());
                    for (size_t offset : {0x396, 0x398, 0x3af, 0x3b1, 0x3b3, 0x58e, 0x808}) {
                        if (q.input[offset] > 1) return Store::bad;
                        bytes[offset] = q.input[offset];
                    }
                } else clear[0x194 / 4] = 0xff000000;
                if (std::memcmp(clear.data(), q.input.data(), sizeof clear)) return Store::bad;
            }
            if (black) {
                if (!clearScanout || !clearScanout(blackSwap, token)) return Store::bad;
                blackSwap = token;
            } else if (blackSwap || !initiallyBlank || !initiallyBlank()) return Store::bad;
            primaryVisible = false;
            clearedSwap = std::exchange(client.pending, 0);
            client.completed[client.slot++ % client.completed.size()] = token;
            return 0;
        }
        // A primary plane may be accompanied by explicit clears of the
        // two unused layers and an opaque black background.
        const bool primary = word(0x18c) == 1 && !word(0x190);
        const bool replace = word(0x18c) == 0x80000007 && word(0x190) == 0x80000006 &&
                             word(0x194) == 0xff000000;
        if (!scanout || (!primary && !replace) || word(0xe0) || word(0xe4) || word(0xe8) ||
            std::ranges::any_of(q.input.subspan(0x2e8, 0x28), [](uint8_t b) { return b != 0; }))
            return Store::unsupported; // No overlays, cursor or Metal events.
        if (!panelPowered) return Store::busy;
        uint32_t width = word(0xf4), height = word(0xf8);
        if (!width || !height || width != std::round(double(display.width) * display.scale) ||
            height != std::round(double(display.height) * display.scale) ||
            word(0xec) || word(0xf0) || word(0x14c) || word(0x150) ||
            word(0x154) != width || word(0x158) != height) return Store::unsupported;
        if (auto error = surfaces.validateScanout(id, width, height, size_t(width) * 4)) return error;
        Frame frame{};
        frame.width = width;
        frame.height = height;
        frame.boot.surface = id;
        if (!surfaces.scanoutTicket(id, frame.gpuTicket)) return Store::busy;
        frame.copyScanout = [&surfaces, id, width, height](uint8_t* pixels, size_t stride) {
            return surfaces.copyTo(id, width, height, pixels, stride) == 0;
        };
        if (!scanout(std::move(frame), token, id)) return 0xe00002bc; // kIOReturnError
        blackSwap = replace || black ? token : 0;
        primaryVisible = true;
        clearedSwap = 0;
        client.pending = 0;
        client.completed[client.slot++ % client.completed.size()] = token;
        return 0;
    }
    std::vector<uint8_t> framebufferMethod(const idroid::ipc::MsgArgs& m, const IOMethodRequest& q,
                                           IOObject& client, const IOSurfaceStore& surfaces, SwapReply& offer) {
        constexpr auto bad = int32_t(0xe00002c2), unsupported = int32_t(0xe00002c7);
        auto scalarOnly = [&](unsigned in, unsigned out) {
            return q.scalarCount == in && q.scalarCapacity == out && q.input.empty() &&
                   !q.inputLength && !q.inlineCapacity && !q.outputLength;
        };
        switch (q.selector) {
        case 4: // SwapBegin
            if (!scalarOnly(0, 1)) return response(m, bad);
            if (!scanout) return response(m, unsupported);
            if (client.pending || client.offered) return response(m, int32_t(IOSurfaceStore::busy));
            if (nextSwap == UINT32_MAX) return response(m, int32_t(IOSurfaceStore::noMemory));
            clearedSwap = 0;
            client.offered = ++nextSwap;
            offer = {m.remote, client.offered};
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{client.offered}));
        case 5:
            if (auto kr = swapEnd(client, q, surfaces)) return response(m, int32_t(kr));
            break;
        case 0x34: // SwapCancel
            if (!scalarOnly(1, 0) || !client.pending || q.scalars[0] != client.pending) return response(m, bad);
            client.pending = 0;
            break;
        case 8: {
            auto words = ioDisplaySize(q, display.width, display.height, display.scale);
            return words ? response(m, 0, *words) : response(m, bad);
        }
        case 28: // IOMobileFramebufferGetDotPitch
            if (!scalarOnly(0, 1)) return response(m, bad);
            if (!knownPhonePanel()) return response(m, unsupported);
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{460}));
        case 18: // IsMainDisplay
        case 25: // GetDigitalOutState: the internal panel stays attached when powered down.
            if (!scalarOnly(0, 1)) return response(m, bad);
            return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{1}));
        case 12: // RequestPowerChange on the guest's virtual panel
            if (!scalarOnly(1, 0) || q.scalars[0] > 1) return response(m, bad);
            if (panelPower && panelPowered != bool(q.scalars[0])) {
                bool cleared = !q.scalars[0] && clearedSwap &&
                    (blackSwap == clearedSwap || (!blackSwap && initiallyBlank && initiallyBlank())) &&
                    !client.pending && !client.offered &&
                    std::ranges::find(client.completed, clearedSwap) != client.completed.end();
                panelPower(cleared ? clearedSwap : 0);
            }
            clearedSwap = 0;
            if (!q.scalars[0]) {
                blackSwap = 0;
                primaryVisible = false;
            }
            panelPowered = q.scalars[0] != 0;
            break;
        case 6: {
            // QuartzCore uses a zero token for power events. A swap fence
            // cannot be completed by a power transition.
            if (!scalarOnly(3, 0)) return response(m, bad);
            if (q.scalars[0]) {
                if (std::ranges::find(client.completed, q.scalars[0]) == client.completed.end())
                    return response(m, unsupported);
                break;
            }
            if (q.scalars[1] == 2 && !q.scalars[2] && clearedSwap && !client.pending && !client.offered &&
                std::ranges::find(client.completed, clearedSwap) != client.completed.end() &&
                (blackSwap == clearedSwap || (initiallyBlank && initiallyBlank()))) break;
            auto mode = q.scalars[1] & ~uint64_t(0x80000000);
            if (q.scalars[2] || (mode != 3 && mode != 4)) return response(m, unsupported);
            if (panelPowered != (mode == 3)) return response(m, int32_t(0xe00002d5)); // kIOReturnBusy
            break;
        }
        default: return response(m, unsupported);
        }
        return response(m, 0, ioScalarOutput(std::array<uint64_t, 0>{}));
    }
    std::vector<uint8_t> ioObjectReply(const idroid::ipc::MsgArgs& m, Bytes request, IOObject& it,
                                       uint32_t refs, auto& guest, IOSurfaceStore& surfaces, uint32_t& pending,
                                       SwapReply& offer) {
        using namespace idroid::gen;
        if (m.id == MIG_io_connect_method && it.kind == IOObject::connection &&
            !it.consumed && it.service && (it.service == framebuffer || it.service == surfaceRoot) &&
            display.available()) {
            auto q = ioMethodRequest(request);
            if (!q) return response(m, badArguments);
            if (it.service == surfaceRoot) return surfaceMethod(m, *q, guest, surfaces, pending);
            return framebufferMethod(m, *q, it, surfaces, offer);
        }
        if (m.id == MIG_io_connect_method && it.kind == IOObject::connection &&
            !it.consumed && aksService && it.service == aksService) {
            auto q = ioMethodRequest(request);
            if (!q) return response(m, badArguments);
            // AppleKeyStore is an accepting user client. Its open/no-op selector must
            // succeed before keybagd asks for the device state.
            if (q->selector == 0 && q->scalarCount == 0 && q->input.empty() &&
                !q->inputLength && !q->inlineCapacity && !q->scalarCapacity && !q->outputLength)
                return response(m, 0, ioScalarOutput(std::array<uint64_t, 0>{}));
            // Match the no-passcode software device used by this guest. Selector 7
            // reports open keybag flags; selectors 17 and 35 return the DER state
            // consumed by MobileKeyBag.
            constexpr uint64_t systemHandle = 0;
            if (q->selector == 14 || q->selector == 7) {
                const bool getSystem = q->selector == 14;
                if (q->scalarCount != (getSystem ? 0u : 1u) || (!getSystem && q->scalars[0] != systemHandle) ||
                    q->scalarCapacity != 1 || !q->input.empty() || q->inputLength || q->inlineCapacity || q->outputLength)
                    return response(m, int32_t(0xe00002c2));
                return response(m, 0, ioScalarOutput(std::array<uint64_t, 1>{getSystem ? systemHandle : 6}));
            }
            if (q->selector == 17 || q->selector == 35) {
                if (q->scalarCount != 1 || q->scalars[0] != systemHandle || q->scalarCapacity ||
                    !q->input.empty() || q->inputLength || q->outputLength)
                    return response(m, int32_t(0xe00002c2));
                if (q->inlineCapacity < 12) return response(m, int32_t(0xe00002bf));
                // MIG counts the inline bytes before the DER and appends the scalar count and OOL size.
                constexpr std::array<uint32_t, 7> state{12, 0x08300a31, 0x6c73030c, 0x03010273, 0, 0, 0};
                return response(m, 0, state);
            }
            // Reference-key and wrapping operations require SEP-backed material.
            return response(m, int32_t(0xe00002c7));
        }
        if (request.size() != 24) return response(m, badArguments);
        if (m.id == MIG_io_object_get_retain_count)
            return response(m, 0, std::span(&refs, 1));
        if (it.kind == IOObject::connection && m.id == MIG_io_service_close)
            return response(m, std::exchange(it.consumed, true) ? invalidArgument : 0);
        if (it.kind != IOObject::iterator) return response(m, badId);
        switch (m.id) {
        case MIG_io_iterator_next: {
            if (it.cursor > it.following.size()) return portReply(m, 0);
            auto index = it.cursor++;
            return portReply(m, index ? it.following[index - 1] : it.service);
        }
        case MIG_io_iterator_reset: it.cursor = 0; return response(m, 0);
        case MIG_io_iterator_is_valid: {
            uint32_t valid[] = {1};
            return response(m, 0, valid);
        }
        default: return response(m, badId);
        }
    }
    bool isHidService(uint32_t service) const {
        return service && digitizer && (service == digitizer || service == powerButton);
    }
    bool registryInterest(const idroid::ipc::MsgArgs& m) const {
        return m.remote && m.id == ioInterest64 &&
               (m.remote == powerRoot || m.remote == aksService || isHidService(m.remote) || m.remote == backlight);
    }
    bool registryRequest(const idroid::ipc::MsgArgs& m) const {
        using namespace idroid::gen;
        if (!ioMain || !m.remote) return false;
        if (m.remote == gpuService)
            return m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf ||
                   m.id == MIG_io_object_get_class || m.id == MIG_io_object_conforms_to ||
                   m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_registry_entry_get_registry_entry_id;
        if (m.remote == ioMain)
            return m.id == MIG_io_registry_entry_from_path || m.id == MIG_io_registry_create_iterator ||
                   (registryRoot && m.id == MIG_io_registry_get_root_entry);
        if (m.remote == powerSource)
            return registryInterest(m) || m.id == MIG_io_object_get_class || m.id == MIG_io_object_conforms_to ||
                   m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_registry_entry_get_registry_entry_id ||
                   m.id == MIG_io_registry_entry_get_properties_bin || m.id == MIG_io_registry_entry_get_properties_bin_buf ||
                   m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf;
        if (m.remote == aksService || m.remote == powerRoot)
            return registryInterest(m) || m.id == MIG_io_service_open_extended ||
                   m.id == MIG_io_object_get_class || m.id == MIG_io_object_conforms_to ||
                   m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_registry_entry_get_registry_entry_id;
        if (m.remote == buttons || m.remote == product || m.remote == chosen || m.remote == registryRoot)
            return m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_object_get_class ||
                   m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf;
        if (!display.available()) return false;
        if (isHidService(m.remote) || (m.remote == backlight && scanout)) {
            switch (m.id) {
            case MIG_io_service_open_extended: return isHidService(m.remote);
            case MIG_io_object_get_class:
            case MIG_io_object_conforms_to:
            case MIG_io_registry_entry_get_name:
            case MIG_io_registry_entry_get_registry_entry_id:
            case MIG_io_service_match_property_table_bin:
            case MIG_io_registry_entry_get_property_bin:
            case MIG_io_registry_entry_get_property_bin_buf:
            case ioInterest64: return true;
            default: return false;
            }
        }
        if ((m.remote == armIO || m.remote == displayNode) &&
            (m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_object_get_class)) return true;
        if (m.remote == armIO) return m.id == MIG_io_registry_entry_get_child_iterator ||
            m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf;
        if ((m.remote == framebuffer || m.remote == surfaceRoot) && m.id == MIG_io_service_open_extended)
            return true;
        return (m.remote == displayNode || m.remote == framebuffer) &&
               (m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf);
    }
    template<class Create, class Write>
    std::vector<uint8_t> registryReply(const idroid::ipc::MsgArgs& m, Bytes request, Create create,
                                       std::vector<uint8_t>& outOfLine, Write write) const {
        using namespace idroid::gen;
        constexpr auto notFound = int32_t(0xe00002f0);
        const bool hid = isHidService(m.remote);
        const bool button = hid && m.remote == powerButton;
        const bool light = backlight && m.remote == backlight;
        const bool aks = aksService && m.remote == aksService;
        const bool power = powerRoot && m.remote == powerRoot;
        const bool source = powerSource && m.remote == powerSource;
        const bool gpu = gpuService && m.remote == gpuService;
        if (m.id == MIG_io_registry_get_root_entry)
            return request.size() == 24 ? portReply(m, registryRoot) : response(m, badArguments);
        if ((hid || light) && m.id == MIG_io_registry_entry_get_registry_entry_id) {
            if (request.size() != 24) return response(m, badArguments);
            auto id = light ? backlightID : button ? powerButtonID : digitizerID;
            return response(m, 0, std::array<uint32_t, 2>{uint32_t(id), uint32_t(id >> 32)});
        }
        if (m.id == MIG_io_registry_entry_get_name || m.id == MIG_io_object_get_class) {
            if (request.size() != 24) return response(m, badArguments);
            auto label = [&]<size_t N>(const char (&text)[N]) {
                std::array<uint32_t, 2 + (N + 3) / 4> words{0, N};
                std::memcpy(words.data() + 2, text, N);
                return response(m, 0, words);
            };
            if (hid && m.id == MIG_io_object_get_class) return label("IOHIDEventService");
            if (button) return label("WSApplePowerButton");
            if (hid) return label("WSAppleTouchScreen");
            if (light) return label("AppleARMBacklight");
            if (aks) return label("AppleKeyStore");
            if (power) return label("IOPMrootDomain");
            if (source) return label("IOPMPowerSource");
            if (gpu) return m.id == MIG_io_object_get_class ? label("IOAcceleratorES") : label("iUWPGPU");
            if (m.id == MIG_io_object_get_class) return label("IORegistryEntry");
            if (m.remote == registryRoot) return label("Root");
            if (m.remote == buttons) return label("buttons");
            if (m.remote == product) return label("product");
            if (m.remote == chosen) return label("chosen");
            return m.remote == armIO ? label("arm-io") : label("disp0");
        }
        if ((aks || gpu || power || source) && m.id == MIG_io_registry_entry_get_registry_entry_id) {
            if (request.size() != 24) return response(m, badArguments);
            const uint64_t id = gpu ? 0x100000000ull + gpuService :
                                source ? 0x100002006ull : power ? 0x100002005ull : 0x100002004ull;
            return response(m, 0, std::array<uint32_t, 2>{uint32_t(id), uint32_t(id >> 32)});
        }
        if ((aks || gpu || power || source) && m.id == MIG_io_object_conforms_to) {
            if (request.size() < 36 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            size_t pos = 32;
            auto name = ioString(request, pos, 128);
            if (!name || pos != request.size()) return response(m, badArguments);
            const auto serviceClass = gpu ? "IOAcceleratorES" : source ? "IOPMPowerSource" :
                                      power ? "IOPMrootDomain" : "AppleKeyStore";
            uint32_t matches = *name == serviceClass || *name == "IOService" ||
                               *name == "IORegistryEntry" || *name == "OSObject";
            return response(m, 0, std::span(&matches, 1));
        }
        if ((hid || light) && (m.id == MIG_io_object_conforms_to || m.id == MIG_io_service_match_property_table_bin)) {
            if (request.size() < 36 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            uint32_t matches = 0;
            if (m.id == MIG_io_object_conforms_to) {
                size_t pos = 32;
                auto name = ioString(request, pos, 128);
                if (!name || pos != request.size()) return response(m, badArguments);
                matches = *name == (hid ? "IOHIDEventService" : "AppleARMBacklight") || *name == "IOService" ||
                          *name == "IORegistryEntry" || *name == "OSObject";
            } else {
                auto size = field<uint32_t>(request.data() + 32);
                if (size > 4096 || size != request.size() - 36) return response(m, badArguments);
                auto match = ioServiceMatch(request.subspan(36));
                if (!match) return response(m, badArguments);
                matches = hid ? match->hidPropertyTable : match->backlightPropertyTable;
            }
            return response(m, 0, std::span(&matches, 1));
        }
        if (m.id == MIG_io_registry_create_iterator) {
            // XNU device.defs: io_name_t followed by a four-byte options word.
            size_t pos = 32;
            auto plane = ioString(request, pos, 128);
            if (!plane || request.size() - pos != 4 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            if (*plane != "IODeviceTree") return response(m, notFound);
            constexpr uint32_t recursive = 1; // kIORegistryIterateRecursively
            auto options = field<uint32_t>(request.data() + pos);
            if (options & ~recursive) return response(m, int32_t(0xe00002c7));
            IOObject it{0, display.available() ? armIO : buttons};
            if (!display.available()) it.following = {product, chosen};
            else if (options & recursive) it.following = {displayNode, buttons, product, chosen};
            else it.following = {buttons, product, chosen};
            auto [kr, name] = create(it);
            return kr ? response(m, kr) : portReply(m, name);
        }
        if (m.id == MIG_io_registry_entry_from_path || m.id == MIG_io_registry_entry_get_child_iterator) {
            size_t pos = 32;
            bool children = m.id == MIG_io_registry_entry_get_child_iterator;
            auto path = ioString(request, pos, children ? 128 : 512);
            if (!path || pos != request.size() || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            if (children) {
                if (*path != "IODeviceTree") return response(m, notFound);
                auto [kr, name] = create(IOObject{0, displayNode});
                return kr ? response(m, kr) : portReply(m, name);
            }
            if (*path == "IOPower:/IOPowerConnection/IOPMrootDomain") return portReply(m, powerRoot);
            if (aksService && (*path == "IOService:/IOResources/AppleKeyStore" || *path == "IOService:/AppleKeyStore"))
                return portReply(m, aksService);
            if (buttons && *path == "IODeviceTree:/buttons") return portReply(m, buttons);
            if (product && *path == "IODeviceTree:/product") return portReply(m, product);
            if (chosen && *path == "IODeviceTree:/chosen") return portReply(m, chosen);
            if (display.available() && *path == "IODeviceTree:/arm-io") return portReply(m, armIO);
            if (display.available() && *path == "IODeviceTree:/arm-io/disp0") return portReply(m, displayNode);
            return response(m, notFound);
        }
        if (m.id == MIG_io_registry_entry_get_property_bin || m.id == MIG_io_registry_entry_get_property_bin_buf ||
            (source && (m.id == MIG_io_registry_entry_get_properties_bin || m.id == MIG_io_registry_entry_get_properties_bin_buf))) {
            auto q = ioPropertyRequest(request, m.id);
            if (!q) return response(m, badArguments);
            std::vector<uint8_t> property;
            std::span<const uint8_t> data;
            if (source) {
                if (!readPower || (!q->plane.empty() && q->plane != "IOService")) return response(m, notFound);
                property = readPower().serialize(q->key);
                data = property;
            } else if (gpu) {
                if (!q->plane.empty() && q->plane != "IOService") return response(m, notFound);
                std::string_view value;
                if (q->key == "MetalPluginName") value = "iUWPGPU";
                if (q->key == "MetalPluginClassName") value = "IUWPGPUDevice";
                if (q->key == "model") value = gpuName;
                if (value.empty()) return response(m, notFound);
                // OSSerializeBinary, single terminal string with word padding.
                const uint32_t header[] = {0xd3, 0x89000000u | uint32_t(value.size())};
                property.resize(sizeof header + ((value.size() + 3) & ~size_t(3)));
                std::memcpy(property.data(), header, sizeof header);
                std::memcpy(property.data() + sizeof header, value.data(), value.size());
                data = property;
            } else if (registryRoot && m.remote == registryRoot) {
                // KernelManagement reads CFNumbers from the registry root.
                // Match HOST_BASIC_INFO, including the virtual CPU subtype.
                if (!q->plane.empty() && q->plane != "IOService" && q->plane != "IODeviceTree")
                    return response(m, notFound);
                uint32_t value;
                if (q->key == "OSKernelCPUType") value = idroid::macho::kCpuTypeArm64;
                else if (q->key == "OSKernelCPUSubtype")
                    value = arm64e ? ioswine::CPU_SUBTYPE_ARM64E : ioswine::CPU_SUBTYPE_ARM64_ALL;
                else return response(m, notFound);
                const uint32_t number[]{0xd3, 0x84000020, value, 0};
                property.resize(sizeof number);
                std::memcpy(property.data(), number, sizeof number);
                data = property;
            } else if (chosen && m.remote == chosen) {
                if (!q->plane.empty() && q->plane != "IODeviceTree") return response(m, notFound);
                data = ioChosenProperty(q->key, knownPhonePanel());
            } else if (m.remote && (m.remote == buttons || m.remote == product)) {
                if (!q->plane.empty() && q->plane != "IODeviceTree") return response(m, notFound);
                data = m.remote == product ? ioProductProperty(q->key) : ioButtonsProperty(q->key);
            } else if (light || hid) {
                if (!q->plane.empty() && q->plane != "IOService") return response(m, notFound);
                property = light ? ioBacklightProperty(q->key) :
                                   ioDigitizerProperty(q->key, IODataQueue::capacity, button);
                data = property;
            } else if (m.remote == armIO) {
                if (!q->plane.empty() && q->plane != "IODeviceTree") return response(m, notFound);
                static constexpr auto name = ioNodeData("arm-io");
                if (q->key == "name") data = name;
            } else data = ioDisplayProperty(m.remote == framebuffer, q->key);
            if (data.empty()) return response(m, notFound);
            uint32_t written = 0;
            if (q->fits(data.size())) {
                if (!write(q->address, data.data(), data.size())) return response(m, 1);
                written = uint32_t(data.size());
            } else outOfLine.assign(data.begin(), data.end());
            // Both variants carry one OOL descriptor, even after a direct copy.
            auto n = uint32_t(outOfLine.size()), size = q->buffered ? 64u : 56u;
            uint32_t words[]{0x80001200, size, 0, m.local, 0, m.id + 100, 1, 0, 0, 0x01000101, n,
                             0, 1, q->buffered ? written : n, 0, n};
            std::vector<uint8_t> bytes(size);
            std::memcpy(bytes.data(), words, size);
            return bytes;
        }
        if (registryInterest(m)) {
            if (request.size() < 60 || field<uint32_t>(request.data() + 24) != 1 ||
                field<uint32_t>(request.data() + 36) != 20u << 16 || request[44] != 1)
                return response(m, badArguments);
            auto wake = field<uint32_t>(request.data() + 28);
            size_t pos = 48;
            auto kind = ioString(request, pos, 128);
            if (!wake || !kind || (*kind != "IOGeneralInterest" && !(power && *kind == "IOAppPowerStateInterest")) ||
                pos + 4 > request.size())
                return response(m, badArguments);
            auto count = field<uint32_t>(request.data() + pos);
            if (count > 8 || request.size() != pos + 4 + count * 8) return response(m, badArguments);
            // Keep the wake right until release. Registration itself is
            // neither a power transition nor a change in keybag state.
            auto [kr, name] = create(IOObject{wake, m.remote, false, IOObject::interest});
            return kr ? response(m, kr) : portReply(m, name);
        }
        const uint32_t open[] = {2, idroid::ipc::kTaskName, 0, 19u << 16, 0, 0, 1u << 24, 0, 0, 1,
                                 hid ? 0x65737563u : 0u, 0, 1, 0}; // 'esuc'
        if (request.size() != 24 + sizeof open || std::memcmp(request.data() + 24, open, sizeof open))
            return response(m, badArguments);
        auto [kr, name] = create(IOObject{0, m.remote, false, IOObject::connection});
        if (kr) return response(m, kr);
        auto bytes = portReply(m, name);
        bytes.resize(52);
        bytes[4] = 52;
        bytes[44] = 1;
        return bytes;
    }
    template<class Create>
    std::vector<uint8_t> matchingReply(const idroid::ipc::MsgArgs& m, Bytes request, Create create,
                                       bool trace = false) const {
        auto word = [&](size_t pos) { return field<uint32_t>(request.data() + pos); };
        uint32_t wake = 0;
        std::string_view event;
        size_t pos = 32;
        if (ioNotification(m)) {
            // One MAKE_SEND wake descriptor, NDR, then a variable MIG string.
            if (request.size() < 64 || word(24) != 1 || !word(28) || word(36) != (20u << 16) ||
                request[44] != 1 || word(48)) return response(m, badArguments);
            wake = word(28);
            auto n = word(52);
            if (!n || n > 128 || 64 + ((n + 3) & ~3u) > request.size() || request[55 + n])
                return response(m, badArguments);
            event = {reinterpret_cast<const char*>(request.data() + 56), n - 1};
            if (event != "IOServiceFirstPublish" && event != "IOServicePublish" &&
                event != "IOServiceFirstMatch" && event != "IOServiceMatched" &&
                event != "IOServiceTerminate") return response(m, badArguments);
            pos = 56 + ((n + 3) & ~3u);
        } else if (request.size() < 36 || request[28] != 1) return response(m, badArguments);
        auto length = word(pos);
        pos += 4;
        if (length > 4096 || length % 4 || length > request.size() - pos) return response(m, badArguments);
        auto query = request.subspan(pos, length);
        pos += length;
        if (wake) {
            if (request.size() - pos < 4 || word(pos) > 8) return response(m, badArguments);
            pos += 4 + word(pos) * (m.id == ioNotify64 ? 8 : 4);
        }
        if (pos != request.size()) return response(m, badArguments);
        auto match = ioServiceMatch(query);
        if (!match) return response(m, badArguments);
        if (trace) {
            std::fprintf(stderr, " io-match");
            for (auto value : {match->provider, match->name}) {
                if (value.empty()) continue;
                std::fputc('=', stderr);
                for (unsigned char c : value) std::fputc(c >= 32 && c <= 126 ? c : '?', stderr);
            }
        }
        // Never skip extra predicates. Termination notifications never
        // enumerate live devices. Registry names and classes are distinct.
        uint32_t service = 0;
        bool unsupported = false;
        if (field<uint32_t>(query.data() + 4) == 0x81000001 && event != "IOServiceTerminate") {
            // D27AP has no diagnostic data provider. Accepting this registration
            // makes MobileGestalt wait five guest seconds for an impossible match.
            unsupported = chosen && m.id == ioNotify64 && event == "IOServiceMatched" &&
                          match->provider == "AppleDiagnosticDataAccessReadOnly";
            // A display without a GPU service cannot hot-plug one. Returning
            // an empty iterator makes QuartzCore retry for 30 guest seconds
            // even for an offline IOSurface context with no scanout sink.
            if (!gpuService && display.available() && match->provider == "IOAcceleratorES" &&
                m.id == idroid::gen::MIG_io_service_get_matching_services_bin)
                return response(m, int32_t(0xe00002c7)); // kIOReturnUnsupported
            if (match->provider == "AppleMobileFileIntegrity") service = amfiService;
            if (match->provider == "AppleKeyStore" || match->name == "AppleKeyStore") service = aksService;
            if (match->provider == "IOPMrootDomain" || match->name == "IOPMrootDomain") service = powerRoot;
            if (match->provider == "IOPMPowerSource" || match->name == "IOPMPowerSource") service = powerSource;
            if (match->provider == "IOMobileFramebuffer" && display.available()) service = framebuffer;
            if (match->provider == "IOAcceleratorES") service = gpuService;
            // 24C69 CoreBrightness enumerates the built-in backlight by
            // property before checking AppleARMBacklight conformance.
            if (match->backlightControl && display.available() && scanout) service = backlight;
            if (match->name == "IOCoreSurfaceRoot" && display.available()) service = surfaceRoot;
        }
        if (match->hidServiceSupport && event != "IOServiceTerminate" && display.available())
            service = digitizer;
        if (m.id == idroid::gen::MIG_io_service_get_matching_service_bin) return portReply(m, service);
        IOObject it{wake, service};
        if (match->hidServiceSupport && service) it.following[0] = powerButton;
        auto [kr, name] = create(it, unsupported);
        return kr ? response(m, kr) : portReply(m, name);
    }
    std::function<bool(Bytes)> trustedCodeHash;
    uint32_t displayPort = 0, renderPort = 0, frontBoardPort = 0, hidPort = 0, presentPort = 0;
    uint32_t trustPort = 0, keychainPort = 0;
    uint32_t npuPort = 0;
    NpuProvider npuProvider;

    template<class Read, class Write, class Writable>
    std::vector<uint8_t> npuSubmit(const idroid::ipc::MsgArgs& m, Bytes request,
                                   Read read, Write write, Writable writable) {
        // High bits identify a host-staged model. Legacy clients use slot zero.
        const auto op = m.id & 0xffff;
        if (!npuProvider || (op != IUWP_NPU_INFO && op != IUWP_NPU_INFER)) return response(m, badId);
        static_assert(sizeof(IuwpNpuRequest) == 24);
        const bool info = op == IUWP_NPU_INFO;
        if (request.size() != 32 + (info ? 0 : sizeof(IuwpNpuRequest)) ||
            field<uint32_t>(request.data() + 24) || field<uint32_t>(request.data() + 28) != 1)
            return response(m, badArguments);
        auto npu = npuProvider(m.id >> 16);
        if (!npu) return response(m, 5);
        const uint32_t sizes[] = {npu->sizes.inputBytes, npu->sizes.outputBytes};
        if (info) return response(m, 0, sizes);
        const auto q = field<IuwpNpuRequest>(request.data() + 32);
        if (q.sizes.inputBytes != sizes[0] || q.sizes.outputBytes != sizes[1])
            return response(m, invalidArgument);
        // Validate the entire destination before starting a hardware request.
        // Input is snapshotted first, even when the two guest buffers alias.
        if (!q.input || !q.output || q.input > UINT64_MAX - sizes[0] || q.output > UINT64_MAX - sizes[1] ||
            !writable(q.output, sizes[1]) || !read(q.input, npu->input, sizes[0]))
            return response(m, 1);
        if (!npu->infer(npu.get())) return response(m, 5);
        if (m.id >> 16 && traceServices)
            std::fprintf(stderr, "coreml-npu prediction slot=%u\n", m.id >> 16);
        return response(m, write(q.output, npu->output, sizes[1]) ? 0 : 1);
    }
    bool serviceEndpoint(uint32_t name) const {
        return name && (name == frontBoardPort || name == hidPort || name == trustPort || name == keychainPort);
    }
    Present present;
    PlayAudio playAudio;
    ClearTexture clearTexture;
    GpuCommand gpuCommand;
    GpuScanout gpuScanout;
    std::vector<uint8_t> gpuData;
    std::vector<uint8_t> gpuPixels;
    std::vector<float> audioSamples;
    PollPointer pollPointer;
    PollInput pollInput;
    std::function<bool(bool wheelOnly)> inputWaiting;
    std::function<bool(uint32_t)> watchInput;
    SceneVisibility* visibility = nullptr;
    PickDocument pickDocument;
    // The display bridge is local to this task. Never expose a guest
    // pointer to the UI thread, or copy the unused end of a padded row.
    template<class Read, class Write>
    std::vector<uint8_t> gpuSubmit(const idroid::ipc::MsgArgs& m, Bytes request, Read read, Write write) {
        if (m.id == IUWP_GPU_COMMAND) {
            if (!gpuCommand) return response(m, badId);
            static_assert(sizeof(IuwpGpuRequest) == 40);
            if (request.size() != 72 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            const auto q = field<IuwpGpuRequest>(request.data() + 32);
            const bool inputPixels = q.op == IuwpDraw || q.op == IuwpWriteAspect || q.op == IuwpDispatch;
            const bool outputPixels = q.op == IuwpDraw || q.op == IuwpReadAspect || q.op == IuwpDispatch;
            const bool usesPixels = inputPixels || outputPixels;
            const bool surface = q.op == IuwpSurfaceAttachment;
            const size_t size = size_t(q.width) * q.height * 4;
            if (q.op < IuwpLibrary || q.op > IuwpDispatch || q.length > IUWP_GPU_LIBRARY_LIMIT ||
                bool(q.length) != bool(q.data) || q.data > UINT64_MAX - q.length ||
                q.width > IUWP_GPU_MAX_DIMENSION || q.height > IUWP_GPU_MAX_DIMENSION ||
                size > IUWP_GPU_MAX_BYTES ||
                (surface ? (!q.a || (q.b && q.b != IUWP_GPU_SURFACE_SRGB) ||
                            !q.width || !q.height || q.data || q.length || q.pixels)
                         : (usesPixels != bool(size) || usesPixels != bool(q.pixels) ||
                            q.pixels > UINT64_MAX - size)))
                return response(m, invalidArgument);
            // Reuse bounded storage across differently sized Mach messages.
            // Only pass the initialized prefix to the synchronous bridge.
            if (gpuData.size() < q.length) gpuData.resize(q.length);
            if (q.length && !read(q.data, gpuData.data(), q.length)) return response(m, 1);
            if (usesPixels && gpuPixels.size() < size) gpuPixels.resize(size);
            if (inputPixels && !read(q.pixels, gpuPixels.data(), size)) return response(m, 1);
            if (outputPixels && !inputPixels) std::fill_n(gpuPixels.begin(), size, 0);
            const uint32_t result[] = {gpuCommand(q.op, q.a, q.b, std::span(gpuData).first(q.length),
                q.width, q.height, std::span(gpuPixels).first(usesPixels ? size : 0))};
            if (outputPixels && result[0] && !write(q.pixels, gpuPixels.data(), size)) return response(m, 1);
            return response(m, 0, result);
        }
        if (m.id == IUWP_GPU_CLEAR) {
            if (!clearTexture) return response(m, badId);
            if (request.size() != 80 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            const auto address = field<uint64_t>(request.data() + 32);
            const auto w = field<uint32_t>(request.data() + 40);
            const auto h = field<uint32_t>(request.data() + 44);
            const auto color = field<IuwpClearColor>(request.data() + 48);
            if (!w || !h || w > IUWP_GPU_MAX_DIMENSION || h > IUWP_GPU_MAX_DIMENSION ||
                uint64_t(w) * h * 4 > IUWP_GPU_MAX_BYTES || !std::isfinite(color.red) ||
                !std::isfinite(color.green) || !std::isfinite(color.blue) || !std::isfinite(color.alpha))
                return response(m, invalidArgument);
            const size_t size = size_t(w) * h * 4;
            if (!address || address > UINT64_MAX - size) return response(m, 1);
            gpuPixels.resize(size);
            if (!clearTexture(w, h, color, gpuPixels)) return response(m, 5);
            return response(m, write(address, gpuPixels.data(), size) ? 0 : 1);
        }
        return response(m, badId);
    }

    template<class Read, class Write>
    std::vector<uint8_t> submit(const idroid::ipc::MsgArgs& m, Bytes request, Read read, Write write,
                                const std::function<uint32_t(bool)>& boardInstance = {}) {
        // GPU and audio may run between a user input event and its one-shot UI reply.
        // Consume no clipboard, document or caret state on this path.
        if (m.id == IUWP_GPU_COMMAND || m.id == IUWP_GPU_CLEAR)
            return gpuSubmit(m, request, read, write);
        if (m.id == IUWP_AUDIO_OUTPUT) {
            if (!playAudio) return response(m, badId);
            if (request.size() != 48 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            const auto address = field<uint64_t>(request.data() + 32);
            const auto frames = field<uint32_t>(request.data() + 40);
            const auto rate = field<uint32_t>(request.data() + 44);
            if (bool(address) != bool(frames) || frames > IUWP_AUDIO_MAX_FRAMES ||
                ((frames || rate) && (rate < 8000 || rate > 192000))) return response(m, invalidArgument);
            audioSamples.resize(size_t(frames) * 2);
            const auto bytes = audioSamples.size() * sizeof(float);
            if (bytes && (address > UINT64_MAX - bytes || !read(address, audioSamples.data(), bytes)))
                return response(m, 1);
            const int result = playAudio(rate, audioSamples);
            if (result < 0) return response(m, 5);
            const uint32_t accepted[] = {uint32_t(result)};
            return response(m, 0, accepted);
        }
        // The action is single use and expires on the next display request,
        // including a failed transfer, a new poll or a frame submission.
        auto action = std::exchange(clipboard, {});
        if (documentDrop && m.id != IUWP_TAKE_DOCUMENT_DROP) documentDrop = {};
        auto listener = std::exchange(clipboardListener, 0u);
        auto caret = std::exchange(stagedCaret, {});
        if (m.id == IUWP_STAGE_IME_CARET) {
            if (request.size() != 48 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            auto bounds = field<IuwpImeCaret>(request.data() + 32);
            if (!(0 <= bounds.left && bounds.left < bounds.right && bounds.right <= 1 &&
                  0 <= bounds.top && bounds.top < bounds.bottom && bounds.bottom <= 1))
                return response(m, invalidArgument);
            stagedCaret = bounds;
            return response(m, 0);
        }
        if (m.id == IUWP_DECLINE_DOCUMENT) {
            if (request.size() != 24) return response(m, badArguments);
            if (!pickDocument) return response(m, invalidArgument);
            pickDocument(std::nullopt);
            return response(m, 0);
        }
        bool drop = m.id == IUWP_TAKE_DOCUMENT_DROP;
        if (drop || m.id == IUWP_PICK_DOCUMENT || m.id == IUWP_PICK_DOCUMENTS || m.id == IUWP_PICK_PHOTO) {
            auto takeDrop = drop ? std::exchange(documentDrop, {}) : TakeDocuments{};
            if (request.size() != 56 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            auto types = field<uint64_t>(request.data() + 32);
            auto path = field<uint64_t>(request.data() + 40);
            auto length = field<uint32_t>(request.data() + 48);
            auto capacity = field<uint32_t>(request.data() + 52);
            bool multiple = drop || m.id == IUWP_PICK_DOCUMENTS;
            if ((drop ? !takeDrop || types || length : !pickDocument) || !path ||
                capacity != (multiple ? sizeof(IuwpDocuments) : IUWP_DOCUMENT_PATH) ||
                path > UINT64_MAX - capacity || length >= IUWP_DOCUMENT_TYPES ||
                (length && (!types || types > UINT64_MAX - length))) return response(m, invalidArgument);
            std::string extensions(length, '\0');
            if (length && !read(types, extensions.data(), length)) return response(m, 1);
            bool photo = m.id == IUWP_PICK_PHOTO;
            if (photo ? extensions != IUWP_PHOTO_TYPES : !validDocumentTypes(extensions))
                return response(m, invalidArgument);
            // Check the complete destination before prompting the user.
            std::vector<char> buffer(capacity);
            if (!write(path, buffer.data(), capacity)) return response(m, 1);
            auto result = drop ? takeDrop() : pickDocument(PickFilter{extensions, photo, multiple});
            if (result.size() > (multiple ? IUWP_DOCUMENT_COUNT : 1u)) return response(m, invalidArgument);
            for (size_t i = 0; i < result.size(); ++i) {
                const auto& name = result[i];
                if (name.empty() || name.size() >= IUWP_DOCUMENT_PATH || name.find('\0') != name.npos)
                    return response(m, invalidArgument);
                std::memcpy(buffer.data() + i * IUWP_DOCUMENT_PATH, name.data(), name.size());
            }
            if (!result.empty() && !write(path, buffer.data(), result.size() * IUWP_DOCUMENT_PATH))
                return response(m, 1);
            uint32_t value = multiple || result.empty() ? uint32_t(result.size()) : uint32_t(result.front().size());
            const uint32_t count[] = {value};
            return response(m, 0, count);
        }
        if (m.id == IUWP_COPY_TEXT || m.id == IUWP_PASTE_TEXT) {
            if (listener && (!boardInstance || listener != boardInstance(true))) return response(m, invalidArgument);
            if (request.size() != 44 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            auto address = field<uint64_t>(request.data() + 32);
            auto units = field<uint32_t>(request.data() + 40);
            if (!address || !units || units > IUWP_CLIPBOARD_UNITS ||
                address > UINT64_MAX - units * sizeof(char16_t)) return response(m, invalidArgument);
            if (m.id == IUWP_COPY_TEXT) {
                if (!action.copy) return response(m, invalidArgument);
                std::u16string text(units, u'\0');
                if (!read(address, text.data(), units * sizeof(char16_t))) return response(m, 1);
                return response(m, action.copy(text) ? 0 : 5);
            }
            if (!action.paste) return response(m, invalidArgument);
            auto text = action.paste();
            if (!text || text->empty() || text->size() > units) return response(m, 5);
            if (!write(address, text->data(), text->size() * sizeof(char16_t))) return response(m, 1);
            const uint32_t count[] = {uint32_t(text->size())};
            return response(m, 0, count);
        }
        if (m.id == IUWP_POLL_POINTER) {
            if (request.size() != 24) return response(m, badArguments);
            static_assert(sizeof(IuwpPointer) == 24 && offsetof(IuwpPointer, time_ns) == 16);
            auto event = pollPointer ? pollPointer() : std::nullopt;
            auto words = std::bit_cast<std::array<uint32_t, 6>>(event.value_or(IuwpPointer{}));
            return response(m, 0, words);
        }
        if (m.id == IUWP_WATCH_INPUT) {
            if (!watchInput) return response(m, badId);
            if (request.size() != 36 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            return response(m, watchInput(field<uint32_t>(request.data() + 32)) ? 0 : invalidArgument);
        }
        if (m.id == IUWP_INPUT_WAITING || m.id == IUWP_WHEEL_WAITING) {
            if (request.size() != 24) return response(m, badArguments);
            const uint32_t waiting[] = {inputWaiting && inputWaiting(m.id == IUWP_WHEEL_WAITING)};
            return response(m, 0, waiting);
        }
        if (m.id == IUWP_POLL_BACKGROUND) {
            if (request.size() != 24) return response(m, badArguments);
            const uint32_t terminate[] = {visibility && visibility->acknowledgeCloseBackground()};
            return response(m, 0, terminate);
        }
        if (m.id == IUWP_POLL_INPUT) {
            if (request.size() != 24) return response(m, badArguments);
            static_assert(sizeof(IuwpInput) == 160 && offsetof(IuwpInput, text) == 32);
            auto event = pollInput ? pollInput() : std::nullopt;
            IuwpInput input{};
            if (event) {
                input = *event;
                if (event->documents) documentDrop = std::move(event->documents);
                // Bind only explicit board transfers. A lazy service may
                // start after this poll, but must be live at transfer time.
                bool boardKey = input.key == IUWP_KEY_EXPORT_BOARD || input.key == IUWP_KEY_IMPORT_BOARD;
                auto pasteboard = boardKey && boardInstance ? boardInstance(false) : 0u;
                if (!boardKey || pasteboard) {
                    clipboard = std::move(event->clipboard);
                    if (boardKey) clipboardListener = pasteboard;
                }
            }
            return response(m, 0, std::bit_cast<std::array<uint32_t, 40>>(input));
        }
        if (m.id == IUWP_PRESENT_METAL_RESIDENT) {
            if (request.size() != 56 || field<uint32_t>(request.data() + 24) != 0 ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            if (!gpuCommand) return response(m, badId);
            uint64_t address = field<uint64_t>(request.data() + 32);
            auto width = field<uint32_t>(request.data() + 40);
            auto height = field<uint32_t>(request.data() + 44);
            auto handle = field<uint32_t>(request.data() + 48);
            auto format = field<uint32_t>(request.data() + 52);
            constexpr uint32_t maxSide = IUWP_GPU_MAX_DIMENSION, maxBytes = IUWP_GPU_MAX_BYTES;
            if (address || !handle || format != IUWP_BGRA_PREMULTIPLIED || !width || !height ||
                width > maxSide || height > maxSide || uint64_t(width) * height > maxBytes / 4)
                return response(m, invalidArgument);
            Frame frame{};
            frame.width = width;
            frame.height = height;
            if (!gpuScanout || !gpuScanout(handle, frame)) {
                frame.bgra.resize(size_t(width) * height * 4);
                if (!gpuCommand(IuwpReadAspect, handle, 0, {}, width, height, frame.bgra))
                    return response(m, 5);
            }
            retained = {};
            frame.imeCaret = caret;
            frame.metalDrawable = true;
            present(std::move(frame));
            return response(m, 0);
        }
        bool subtree = m.id == IUWP_PRESENT_SUBTREE;
        bool sceneRequest = subtree || m.id == IUWP_PRESENT_RETAINED;
        bool edges = m.id == IUWP_PRESENT_LIST_EDGES;
        bool list = edges || m.id == IUWP_PRESENT_LIST;
        bool layers = list || sceneRequest || m.id == IUWP_PRESENT_LAYERS;
        if (!layers && m.id != IUWP_PRESENT_FRAME && m.id != IUWP_PRESENT_METAL) return response(m, badId);
        if (request.size() != (sceneRequest ? 88u : edges ? 80u : list ? 72u : 56u) || request[28] != 1) return response(m, badArguments);
        if (subtree && (field<uint32_t>(request.data() + 24) != 0 ||
                        field<uint32_t>(request.data() + 28) != 1)) return response(m, badArguments);
        uint64_t address = field<uint64_t>(request.data() + 32);
        auto width = field<uint32_t>(request.data() + 40);
        auto height = field<uint32_t>(request.data() + 44);
        auto stride = field<uint32_t>(request.data() + 48);
        auto format = field<uint32_t>(request.data() + 52);
        constexpr uint32_t maxSide = 16384, maxBytes = 64u << 20;
        // The layer request uses the stride field for the number of tight
        // textures. Validate the whole stack before copying any guest data.
        uint32_t count = layers ? stride : 1;
        if (!count || count > IUWP_MAX_LAYERS) return response(m, invalidArgument);
        if (layers) stride = width * 4;
        if (format != IUWP_BGRA_PREMULTIPLIED || !width || !height ||
            width > maxSide || height > maxSide || width > stride / 4 ||
            width * height > maxBytes / 4 / count) return response(m, invalidArgument);
        auto row = size_t(width) * 4;
        auto span = (uint64_t(height) * count - 1) * stride + row;
        if (!address || address > UINT64_MAX - span) return response(m, 1);
        Frame frame{width, height, std::vector<uint8_t>(row * height * count), count};
        if (list || sceneRequest) {
            auto hint = field<IuwpList>(request.data() + 56);
            list = list || hint.top || hint.bottom || hint.up || hint.down;
            if (list) {
                if (hint.top >= hint.bottom || hint.bottom > height ||
                    hint.up > height || hint.down > height) return response(m, invalidArgument);
                frame.list = hint;
            }
            auto ptr = edges || sceneRequest ? field<uint64_t>(request.data() + 72) : 0;
            if (edges || ptr || subtree) {
                if (!list) return response(m, invalidArgument);
                auto rows = iuwp_edge_rows(hint, height, 1) + iuwp_edge_rows(hint, height, 0);
                if (!rows) return response(m, invalidArgument);
                if (subtree) rows += hint.bottom - hint.top;
                auto bytes = row * rows;
                if (bytes > maxBytes - frame.bgra.size()) return response(m, invalidArgument);
                if (!ptr || ptr > UINT64_MAX - bytes) return response(m, 1);
                auto& pixels = subtree ? frame.listTexture : frame.edges;
                pixels.resize(bytes);
                if (!read(ptr, pixels.data(), bytes)) return response(m, 1);
            }
        }
        if (sceneRequest) {
            if (auto error = windowScene(frame, address, field<uint64_t>(request.data() + 80), read))
                return response(m, error);
        } else if (stride == row) {
            if (!read(address, frame.bgra.data(), frame.bgra.size())) return response(m, 1);
        } else {
            for (size_t y = 0; y < height; ++y)
                if (!read(address + y * stride, frame.bgra.data() + y * row, row)) return response(m, 1);
        }
        if (sceneRequest) {
            // Retain only the last accepted texture generation. Edge rows
            // are transient and are always supplied with the associated frame.
            retained = Frame{width, height, frame.bgra, count};
            retained.retainedFrame = frame.retainedFrame;
            retained.retainedStamp = frame.retainedStamp;
        } else {
            retained = {};
        }
        frame.imeCaret = caret;
        frame.metalDrawable = m.id == IUWP_PRESENT_METAL;
        present(std::move(frame));
        return response(m, 0);
    }
    Display display;
    uint32_t displayService(std::string_view name) const {
        if (name == "com.apple.backboard.display.services") return displayPort;
        if (name == "com.apple.CARenderServer") return renderPort;
        return 0;
    }
    bool arm64e = false;
    // The iOS mobile account inside the guest. No Windows privileges are
    // inferred from these virtual credentials.
    uint32_t uid = 501, gid = 501, pid = 0, parentPid = 1, auditVersion = 0;
    uint32_t bootstrapPort = bootstrap;
    uint32_t debugControlPort = 0;
    // XNU host_special_ports.h reserves 0..7 for the kernel.
    static constexpr uint32_t lastKernelPort = 7;
    std::array<uint32_t, 36> hostPorts{};
    std::array<uint32_t, 3> registered{};
    uint64_t memorySize = maxMapped;
    bool traceServices = false;
    void serviceLookup(std::string_view name, const char* route) const {
        // Guest-controlled input. Bound both the number and size of diagnostics.
        if (!traceServices || observedServices.size() >= 256) return;
        std::string line = std::string("service-lookup route=") + route + " name=";
        for (unsigned char c : name.substr(0, 255)) line += c > 32 && c < 127 ? char(c) : '?';
        if (observedServices.insert(line).second) std::fprintf(stderr, "%s\n", line.c_str());
    }
    KernelMessages() = default;
    KernelMessages(Image::Code images, bool pac, uint32_t process)
        : allImages(images), arm64e(pac), pid(process) {}

    static std::vector<uint8_t> bankVoucherQuery(const idroid::ipc::MsgArgs& m, Bytes request) {
        if (m.id != idroid::gen::MIG_mach_voucher_attr_command) return response(m, badId);
        if (request.size() != 48 || request[28] != 1) return response(m, badArguments);
        auto key = field<uint32_t>(request.data() + 32);
        auto command = field<uint32_t>(request.data() + 36);
        if (key != 3 || (command != 3 && command != 4) ||
            field<uint32_t>(request.data() + 40) || field<uint32_t>(request.data() + 44) < 4)
            return response(m, invalidArgument);
        // No assigned persona and no permission to adopt one.
        uint32_t payload[] = {4, command == 3 ? UINT32_MAX : 0};
        return response(m, 0, payload);
    }
    // A task name is not a task control right. Only expose the audit
    // identity, and never route other flavors through the caller's task.
    static std::vector<uint8_t> taskNameReply(const idroid::ipc::MsgArgs& m, Bytes request,
                                               std::optional<BootAudit> identity) {
        if (m.id != idroid::gen::MIG_task_info_from_user) return response(m, badId);
        if (request.size() != 40 || request[28] != 1) return response(m, badArguments);
        if (!identity || field<uint32_t>(request.data() + 32) != 15 ||
            field<uint32_t>(request.data() + 36) < 8) return response(m, invalidArgument);
        auto [target, user, group, version] = *identity;
        std::array<uint32_t, 9> info{8, user, user, group, user, group, target, target, 1};
        if (version) std::ranges::copy(identity->token(), info.begin() + 1);
        return response(m, 0, info);
    }

    bool setDyldInfo(uint64_t address, uint32_t size) {
        // XNU task_set_dyld_info: dyld may move the loader's initial
        // image info once. The kernel only stores the guest range.
        if (!address || address > UINT64_MAX - size || finalDyldInfo) return false;
        finalDyldInfo = allImages.base || allImages.size;
        allImages = {address, size};
        return true;
    }

    // XNU mach_types.defs: mach_port_info_t is a variable length array of
    // at most 17 natural_t values, including mach_port_info_ext_t's padding.
    using PortInfo = std::array<uint32_t, 17>;
    static bool makesMemoryEntry(uint32_t id) {
        return id == idroid::gen::MIG__mach_make_memory_entry ||
               id == idroid::gen::MIG_mach_make_memory_entry_64;
    }
    struct RegionInfo {
        uint64_t address, length, offset;
        uint32_t protection, maximum, shared;
    };
    struct TaskMemory {
        uint64_t size = 0, resident = 0, internal = 0, low = 0, high = 0, remaining = 0;
        uint32_t regions = 0;
    };
    uint64_t observedResidentPeak = 0, observedInternalPeak = 0;
    template<class Create, class Destroy, class Entry, class Map, class Remap, class Region, class MemoryInfo, class Copy,
             class Attributes, class Context, class References, class Connection, class Replace>
    std::vector<uint8_t> reply(const idroid::ipc::MsgArgs& m, Bytes request, std::vector<uint8_t>& outOfLine,
                               Create createSemaphore, Destroy destroySemaphore, Entry makeEntry, Map map, Remap remap,
                               Region region, MemoryInfo memoryInfo, Copy copyVM, Attributes attributes, Context context, References references,
                               Connection connection, Replace replace, bool trace = false) {
        using namespace idroid::ipc;
        using namespace idroid::gen;
        if (ioMain && m.remote == kHostName && m.id == MIG_host_get_io_main && request.size() == 24)
            return portReply(m, ioMain);
        if (ioMain && m.remote == ioMain && m.id == MIG_io_server_version && request.size() == 24) {
            // IOKit compatibility version from iDroid kernel/iokit.cpp.
            uint32_t version[] = {0x13480000, 0};
            return response(m, 0, version);
        }
        if (amfiClient && m.remote == amfiClient && m.id == MIG_io_connect_method) {
            // AMFI selector 6, static trust lookup. One scalar, one SHA-256
            // CDHash and no output buffers or out-of-line arguments.
            const uint32_t lookup[] = {0, 1, 6, 1, 1, 0, 20};
            if (request.size() != 112 || std::memcmp(request.data() + 24, lookup, sizeof lookup) ||
                !std::ranges::all_of(request.subspan(72), [](uint8_t b) { return !b; }))
                return response(m, badArguments);
            if (!trustedCodeHash || !trustedCodeHash(request.subspan(52, 20)))
                return response(m, int32_t(0xe00002f0)); // kIOReturnNotFound
            const uint32_t counts[] = {0, 0, 0, 0};
            return response(m, 0, counts);
        }
        if (amfiClient && m.remote == amfiClient && m.id == MIG_io_service_close && request.size() == 24) {
            amfiClient = 0;
            return response(m, 0);
        }
        if (amfiService && m.remote == amfiService && amfiClient && m.id == MIG_io_service_open_extended) {
            // Own task, empty OOL properties and a type-zero connection.
            const uint32_t open[] = {2, kTaskName, 0, 19u << 16, 0, 0, 1u << 24, 0, 0, 1, 0, 0, 1, 0};
            if (request.size() != 24 + sizeof open || std::memcmp(request.data() + 24, open, sizeof open))
                return response(m, badArguments);
            auto bytes = portReply(m, amfiClient);
            bytes.resize(52);
            bytes[4] = 52;
            bytes[44] = 1;
            return bytes;
        }
        if (m.remote == kTaskName && m.id == MIG_mach_port_get_refs) {
            if (request.size() != 40 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            uint32_t count = 0;
            auto kr = references(field<uint32_t>(request.data() + 32),
                                 field<uint32_t>(request.data() + 36), count);
            return kr ? response(m, kr) : response(m, 0, std::span(&count, 1));
        }
        if (m.remote == kTaskName && m.id == MIG_mach_port_is_connection_for_service) {
            if (request.size() != 40 || request[28] != 1) return response(m, badArguments);
            if (!connection(field<uint32_t>(request.data() + 32), field<uint32_t>(request.data() + 36)))
                return response(m, 5); // KERN_FAILURE, as in ioswine ipc_port_is_connection_for_service
            uint32_t filterPolicy[] = {0, 0};
            return response(m, 0, filterPolicy);
        }
        if (m.remote == kTaskName && (m.id == MIG_mach_port_get_context_from_user ||
                                     m.id == MIG_mach_port_set_context)) {
            bool set = m.id == MIG_mach_port_set_context;
            if (request.size() != (set ? 44u : 36u) || request[28] != 1) return response(m, badArguments);
            uint64_t value = set ? field<uint64_t>(request.data() + 36) : 0;
            auto kr = context(field<uint32_t>(request.data() + 32), value, set);
            if (kr || set) return response(m, kr);
            uint32_t words[] = {uint32_t(value), uint32_t(value >> 32)};
            return response(m, 0, words);
        }
        if (m.remote == kTaskName && m.id == MIG_mach_port_assert_attributes) {
            if (request.size() < 44 || request[28] != 1) return response(m, badArguments);
            auto count = field<uint32_t>(request.data() + 40);
            if (count > std::tuple_size_v<PortInfo> || request.size() != 44 + count * 4)
                return response(m, badArguments);
            if (field<uint32_t>(request.data() + 36) != 8) return response(m, invalidArgument);
            if (count < 2) return response(m, 5);
            return response(m, attributes(field<uint32_t>(request.data() + 32),
                                          field<uint64_t>(request.data() + 44)));
        }
        if (m.remote == kTaskName && (m.id == MIG_mach_port_get_attributes_from_user ||
                                     m.id == MIG_mach_port_set_attributes)) {
            if (request.size() < 44 || request[28] != 1) return response(m, badArguments);
            bool set = m.id == MIG_mach_port_set_attributes;
            auto count = field<uint32_t>(request.data() + 40);
            PortInfo info{};
            if (set && count > info.size()) return response(m, badArguments);
            auto bytes = set ? count * sizeof(uint32_t) : 0;
            if (request.size() != 44 + bytes) return response(m, badArguments);
            if (bytes) std::memcpy(info.data(), request.data() + 44, bytes);
            auto kr = attributes(field<uint32_t>(request.data() + 32),
                                 field<uint32_t>(request.data() + 36), info, count, set);
            if (kr || set) return response(m, kr);
            std::array<uint32_t, 1 + std::tuple_size_v<PortInfo>> result{count};
            std::copy_n(info.begin(), count, result.begin() + 1);
            return response(m, 0, std::span(result).first(1 + count));
        }
        if (m.remote == taskVoucher && m.id == MIG_mach_voucher_attr_command)
            return bankVoucherQuery(m, request);
        if (renderPort && m.remote == renderPort) {
            if (m.id == 40233) {
                using namespace ioswine::scene;
                if (request.size() != 36 || (m.bits & 0x80000000u)) return response(m, badArguments);
                if (field<uint32_t>(request.data() + 32) != mainDisplayID) return response(m, invalidArgument);
                double width = std::round(double(display.width) * display.scale);
                double height = std::round(double(display.height) * display.scale);
                if (width < 1 || height < 1 || width > INT32_MAX || height > INT32_MAX)
                    return response(m, invalidArgument);
                // QuartzCore 24C69 display info. Five empty OOL regions and
                // a null port precede the inline NDR, dimensions and strings.
                constexpr size_t padded = (sizeof(mainDisplayName) + 3) & ~size_t(3);
                std::vector<uint8_t> bytes(0x208 + 3 * padded);
                auto put = [&](size_t offset, uint32_t v) { std::memcpy(bytes.data() + offset, &v, 4); };
                put(0, 0x80001200);
                put(4, uint32_t(bytes.size()));
                put(12, m.local);
                put(20, m.id + 100);
                put(24, 6);
                for (auto offset : {28, 44, 60, 76, 104}) bytes[offset + 11] = 1;
                bytes[102] = 17;
                put(124, 1);
                put(128, uint32_t(width));
                put(132, uint32_t(height));
                size_t cursor = 136;
                for (unsigned i = 0; i < 3; ++i) {
                    put(cursor + 4, sizeof(mainDisplayName));
                    std::memcpy(bytes.data() + cursor + 8, mainDisplayName, sizeof(mainDisplayName));
                    cursor += 8 + padded;
                }
                // CADisplay.bounds and its native rectangle have separate
                // integer origins and extents following the variable strings.
                for (size_t rect : {cursor + 0x30, cursor + 0x40}) {
                    put(rect + 8, uint32_t(width));
                    put(rect + 12, uint32_t(height));
                }
                return bytes;
            }
            // CASGetDisplays. QuartzCore needs the same display identity as
            // FrontBoard when it creates a display link for the active scene.
            if (m.id != 40232) return response(m, badId);
            if (request.size() != 36 || (m.bits & 0x80000000u)) return response(m, badArguments);
            if (field<uint32_t>(request.data() + 32)) return response(m, 5);
            using namespace ioswine::scene;
            const std::string plist = std::string("<plist version=\"1.0\"><array><dict>")
                + "<key>kCADisplayName</key><string>" + mainDisplayName + "</string>"
                  "<key>kCADisplayDeviceName</key><string>" + mainDisplayName + "</string>"
                  "<key>kCADisplayId</key><integer>" + std::to_string(mainDisplayID) + "</integer>"
                  "</dict></array></plist>";
            outOfLine.assign(plist.begin(), plist.end());
            auto count = uint32_t(outOfLine.size());
            // The receiver acquires the mapping only at successful copyout.
            uint32_t words[] = {0x80001200, 56, 0, m.local, 0, m.id + 100, 1,
                                0, 0, 0x01000101, count, 0, 1, count};
            std::vector<uint8_t> bytes(sizeof words);
            std::memcpy(bytes.data(), words, sizeof words);
            return bytes;
        }
        if (displayPort && m.remote == displayPort) {
            // iOS 27.3 BackBoardServices BKSDisplayServicesStart, main screen info.
            if (m.id != 0x5b9175) return response(m, badId);
            if (request.size() != 24) return response(m, badArguments);
            uint32_t values[] = {std::bit_cast<uint32_t>(display.width),
                                 std::bit_cast<uint32_t>(display.height),
                                 std::bit_cast<uint32_t>(display.scale), 0, 0, 0};
            return response(m, 0, values);
        }
        if (m.remote == bootstrap) {
            if ((m.id == 0x400000cf || m.id == 0x40000324) && request.size() >= 24)
                return lookup(m, request, trace);
            // launchd protocol_jobmgr.defs. This isolated namespace has no
            // registered external services and is its own root.
            if (m.id == 406 && request.size() == 24) return portReply(m, bootstrap);
            if (m.id == 404 && request.size() > 32 && request[28] == 1)
                return response(m, 1102); // BOOTSTRAP_UNKNOWN_SERVICE
            return response(m, badId);
        }
        if (m.remote == kTaskName && m.id == registerRanges)
            return response(m, registerRestartable(request));
        if (m.remote == kTaskName && m.id == synchronizeRanges) {
            if (request.size() != 24) return response(m, badArguments);
            ++synchronization;
            return response(m, 0);
        }
        if (m.id == MIG_mach_vm_copy && m.remote == kTaskName) {
            if (request.size() != 56 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            return response(m, copyVM(field<uint64_t>(request.data() + 32),
                                      field<uint64_t>(request.data() + 40),
                                      field<uint64_t>(request.data() + 48)));
        }
        if (m.id == MIG_mach_vm_region && m.remote == kTaskName) {
            if (request.size() != 48 || field<uint32_t>(request.data() + 24) ||
                field<uint32_t>(request.data() + 28) != 1) return response(m, badArguments);
            // XNU vm_region.h: VM_REGION_BASIC_INFO_64 is nine natural_t values.
            auto flavor = field<uint32_t>(request.data() + 40);
            auto capacity = field<uint32_t>(request.data() + 44);
            if (flavor != 9 || capacity < 9 || capacity > 10) return response(m, invalidArgument);
            RegionInfo info{};
            auto kr = region(field<uint64_t>(request.data() + 32), info);
            if (kr) return response(m, kr);
            // The complex success reply has a null object_name descriptor, no RetCode.
            uint32_t out[] = {0x80000000u | (18u << 8), 104, 0, m.local, 0, m.id + 100,
                              1, 0, 0, 17u << 16, 0, 1, uint32_t(info.address), uint32_t(info.address >> 32),
                              uint32_t(info.length), uint32_t(info.length >> 32), 9,
                              info.protection, info.maximum, 1, info.shared, 0,
                              uint32_t(info.offset), uint32_t(info.offset >> 32), 0, 0};
            static_assert(sizeof out == 104);
            std::vector<uint8_t> bytes(sizeof out);
            std::memcpy(bytes.data(), out, sizeof out);
            return bytes;
        }
        if (makesMemoryEntry(m.id) && m.remote == kTaskName) {
            // mach_vm.defs / iDroid: a null parent descriptor precedes NDR.
            // Success carries a send right and a 64-bit size, no RetCode.
            if (request.size() != 68 || field<uint32_t>(request.data() + 24) != 1 ||
                request[38] != 19 || request[39] != 0 || request[44] != 1) return response(m, badArguments);
            if (field<uint32_t>(request.data() + 28)) return response(m, invalidArgument);
            auto length = field<uint64_t>(request.data() + 48);
            uint32_t name = 0;
            auto kr = makeEntry(length, field<uint64_t>(request.data() + 56),
                                field<uint32_t>(request.data() + 64), name);
            if (kr) return response(m, kr);
            uint32_t out[] = {0x80000000u | (18u << 8), 56, 0, m.local, 0, m.id + 100,
                              1, name, 0, 17u << 16, 0, 1, uint32_t(length), uint32_t(length >> 32)};
            std::vector<uint8_t> bytes(sizeof out);
            std::memcpy(bytes.data(), out, sizeof out);
            return bytes;
        }
        if (m.id == MIG_mach_vm_map && m.remote == kTaskName) {
            if (request.size() != 100 || field<uint32_t>(request.data() + 24) != 1 ||
                request[39] != 0 || request[44] != 1) return response(m, badArguments);
            auto object = field<uint32_t>(request.data() + 28);
            if (object && request[38] != 19) return response(m, badArguments);
            const auto* args = request.data() + 48;
            auto address = field<uint64_t>(args);
            auto kr = map(address, field<uint64_t>(args + 8), field<uint64_t>(args + 16),
                          field<uint32_t>(args + 24), field<uint32_t>(args + 40), field<uint32_t>(args + 44),
                          object, field<uint64_t>(args + 28), field<uint32_t>(args + 36), field<uint32_t>(args + 48));
            if (kr) return response(m, kr);
            uint32_t out[] = {uint32_t(address), uint32_t(address >> 32)};
            return response(m, 0, out);
        }
        if ((m.id == MIG_mach_vm_remap || m.id == MIG_mach_vm_remap_new) && m.remote == kTaskName) {
            bool modern = m.id == MIG_mach_vm_remap_new;
            if (request.size() != (modern ? 100u : 92u) || field<uint32_t>(request.data() + 24) != 1 ||
                request[38] != 19 || request[39] != 0 || request[44] != 1) return response(m, badArguments);
            if (field<uint32_t>(request.data() + 28) != kTaskName ||
                field<uint32_t>(request.data() + request.size() - 4) > 2) return response(m, invalidArgument);
            auto args = request.data() + 48;
            auto address = field<uint64_t>(args), length = field<uint64_t>(args + 8);
            auto mask = field<uint64_t>(args + 16), source = field<uint64_t>(args + 28);
            auto flags = field<uint32_t>(args + 24);
            bool copy = field<uint32_t>(args + 36) != 0;
            uint32_t prot = modern ? field<uint32_t>(args + 40) : 0;
            uint32_t maximum = modern ? field<uint32_t>(args + 44) : 0;
            auto kr = remap(address, length, mask, flags, source, copy, modern, prot, maximum);
            if (kr) return response(m, kr);
            uint32_t out[] = {uint32_t(address), uint32_t(address >> 32), prot, maximum};
            return response(m, 0, out);
        }
        if (m.id == MIG_semaphore_create && m.remote == kTaskName) {
            if (request.size() != 40 || request[28] != 1) return response(m, badArguments);
            auto policy = field<uint32_t>(request.data() + 32);
            auto value = field<int32_t>(request.data() + 36);
            if ((policy & ~6u) || value < 0) return response(m, invalidArgument);
            auto name = createSemaphore(value, policy);
            return name ? portReply(m, name) : response(m, 6);
        }
        if (m.id == MIG_semaphore_destroy && m.remote == kTaskName) {
            if (request.size() != 40 || !(m.bits & 0x80000000u) ||
                field<uint32_t>(request.data() + 24) != 1 || request[39] != 0 ||
                (request[38] != 17 && request[38] != 19)) return response(m, badArguments);
            return response(m, destroySemaphore(field<uint32_t>(request.data() + 28)));
        }
        if ((m.remote == kHostName && m.id == MIG_host_get_exception_ports) ||
            (m.remote == kTaskName && m.id == MIG_task_get_exception_ports_from_user)) {
            if (request.size() != 36 || request[28] != 1) return response(m, badArguments);
            return emptyExceptionPorts(m);
        }
        if (m.remote == kTaskName && m.id == MIG_mach_ports_lookup) {
            if (request.size() != 24) return response(m, badArguments);
            // _kernelrpc_mach_ports_lookup3 returns three inline rights, including null slots.
            uint32_t words[] = {0x80001200, 64, 0, m.local, 0, m.id + 100, 3,
                                registered[0], 0, 17u << 16, registered[1], 0, 17u << 16,
                                registered[2], 0, 17u << 16};
            std::vector<uint8_t> bytes(sizeof words);
            std::memcpy(bytes.data(), words, sizeof words);
            return bytes;
        }
        if (m.remote == kTaskName && m.id == MIG_mach_ports_register) {
            if (request.size() != 64 || field<uint32_t>(request.data() + 24) != registered.size())
                return response(m, badArguments);
            std::array<uint32_t, 3> names{};
            for (size_t i = 0; i < names.size(); ++i) {
                auto d = request.data() + 28 + 12 * i;
                if (d[10] != 19 || d[11]) return response(m, badArguments);
                names[i] = field<uint32_t>(d);
                if (auto error = replace(registered[i], names[i], true)) return response(m, error);
            }
            for (size_t i = 0; i < names.size(); ++i) replace(registered[i], names[i], false);
            return response(m, 0);
        }
        if ((m.id == MIG_task_set_special_port_from_user && m.remote == kTaskName) ||
            (m.id == MIG_host_set_special_port_from_user && m.remote == kHostName)) {
            if (request.size() != 52 || field<uint32_t>(request.data() + 24) != 1 ||
                request[38] != 19 || request[39] || request[44] != 1) return response(m, badArguments);
            auto which = field<uint32_t>(request.data() + 48);
            auto name = field<uint32_t>(request.data() + 28);
            if (m.remote == kTaskName) {
                if (which == 10) return response(m, replace(debugControlPort, name));
                if (which != 4) return response(m, invalidArgument);
                return response(m, replace(bootstrapPort, name));
            }
            if (uid || which <= lastKernelPort || which >= hostPorts.size()) return response(m, invalidArgument);
            return response(m, replace(hostPorts[which], name));
        }
        if (m.id == MIG_host_get_special_port_from_user && m.remote == kHostName) {
            if (request.size() != 40 || request[28] != 1) return response(m, badArguments);
            auto node = field<int32_t>(request.data() + 32);
            auto which = field<uint32_t>(request.data() + 36);
            // HOST_PORT is the ordinary host_self right, not HOST_PRIV_PORT.
            if (node == -1 && which == 1) return portReply(m, kHostName);
            if (uid || node != -1 || which <= lastKernelPort || which >= hostPorts.size())
                return response(m, invalidArgument);
            return portReply(m, hostPorts[which]);
        }
        if (m.id == MIG_task_get_special_port_from_user && m.remote == kTaskName) {
            if (request.size() != 36 || request[28] != 1) return response(m, badArguments);
            switch (field<uint32_t>(request.data() + 32)) {
            case 1: return portReply(m, kTaskName);
            case 2: return portReply(m, kHostName);
            case 4: return portReply(m, bootstrapPort);
            case 10: return portReply(m, debugControlPort);
            default: return response(m, invalidArgument);
            }
        }
        if (m.id == MIG_host_get_clock_service && m.remote == kHostName) {
            if (request.size() != 36 || request[28] != 1) return response(m, badArguments);
            auto id = field<uint32_t>(request.data() + 32);
            if (id > 1) return response(m, invalidArgument);
            return portReply(m, id ? calendarClock : systemClock);
        }
        if (m.id == MIG_clock_get_time && (m.remote == systemClock || m.remote == calendarClock)) {
            using namespace idroid::commpage;
            uint64_t ticks = m.remote == systemClock ? absolute_time() : wallMicros();
            uint64_t hz = m.remote == systemClock ? kFrequency : 1000000;
            uint32_t ts[] = {uint32_t(ticks / hz), uint32_t((ticks % hz) * 1000000000 / hz)};
            return response(m, 0, ts);
        }
        if (m.id == MIG_host_page_size && m.remote == kHostName) {
            uint32_t size[] = {uint32_t(kPage), 0};
            return response(m, 0, size);
        }
        if (m.id != MIG_task_info_from_user && m.id != MIG_host_info) return response(m, badId);
        if (request.size() != 40 || request[28] != 1) return response(m, badArguments);
        auto flavor = field<uint32_t>(request.data() + 32);
        auto capacity = field<uint32_t>(request.data() + 36);
        if (m.id == MIG_task_info_from_user && m.remote == kTaskName && flavor == 15) {
            return taskNameReply(m, request, BootAudit{pid, uid, gid, auditVersion});
        }
        if (m.id == MIG_task_info_from_user && m.remote == kTaskName && flavor == 13) {
            if (capacity < 2) return response(m, invalidArgument);
            uint32_t info[] = {2, uid, gid};
            return response(m, 0, info);
        }
        if (m.id == MIG_task_info_from_user && m.remote == kTaskName && flavor == 17) {
            // TASK_DYLD_INFO predates the 64-bit format field. The capacity
            // determines which of the two layouts the caller expects.
            if (capacity < 4) return response(m, invalidArgument);
            uint32_t count = std::min(capacity, 5u);
            uint32_t info[] = {count, uint32_t(allImages.base), uint32_t(allImages.base >> 32),
                               uint32_t(allImages.size), uint32_t(allImages.size >> 32), 1};
            return response(m, 0, std::span(info).first(1 + count));
        }
        if (m.id == MIG_task_info_from_user && m.remote == kTaskName && (flavor == 22 || flavor == 23)) {
            // TASK_VM_INFO and TASK_VM_INFO_PURGEABLE, 24C69 pack(4).
            // Cap the reply at the caller's revision. Never expose host RSS.
            if (!capacity) return response(m, invalidArgument);
            TaskMemory vm;
            if (!memoryInfo(vm)) return response(m, invalidArgument);
            observedResidentPeak = std::max(observedResidentPeak, vm.resident);
            observedInternalPeak = std::max(observedInternalPeak, vm.internal);
            uint32_t info[94]{std::min(capacity, 93u)};
            auto put = [&](size_t offset, uint64_t value) {
                std::memcpy(info + 1 + offset / 4, &value, sizeof value);
            };
            put(0, vm.size);
            info[3] = vm.regions;
            info[4] = kPage;
            put(16, vm.resident);
            put(24, observedResidentPeak);
            put(48, vm.internal);
            put(56, observedInternalPeak);
            put(144, vm.internal);
            put(152, vm.low);
            put(160, vm.high);
            put(168, observedInternalPeak);
            put(336, vm.remaining);
            return response(m, 0, std::span(info).first(1 + info[0]));
        }
        if (m.id == MIG_host_info && m.remote == kHostName && flavor == 1) {
            // HOST_BASIC_INFO reflects the same virtual CPU and budget as commpage.
            auto count = std::min(capacity, 12u);
            uint32_t info[] = {count, 1, 1, uint32_t(memorySize), idroid::macho::kCpuTypeArm64,
                               arm64e ? ioswine::CPU_SUBTYPE_ARM64E : ioswine::CPU_SUBTYPE_ARM64_ALL,
                               0, 1, 1, 1, 1, uint32_t(memorySize), uint32_t(memorySize >> 32)};
            return response(m, 0, std::span(info).first(1 + count));
        }
        if (m.id == MIG_host_info && m.remote == kHostName && flavor == 5) {
            // HOST_PRIORITY_INFO: Darwin priority classes used by libpthread.
            auto count = std::min(capacity, 8u);
            uint32_t info[] = {count, 31, 47, 31, 0, 4, 63, 80, 127};
            return response(m, 0, std::span(info).first(1 + count));
        }
        return response(m, invalidArgument);
    }
};
} // namespace iuwp

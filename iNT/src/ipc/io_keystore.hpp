#pragma once
#include "io_method.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace iuwp {
// Virtual AppleKeyStoreUserClient for isolated unconfigured boot volumes.
// Reports authentic no-passcode state (lock_state = 3 / disabled, keybag_state
// = 0x4 unlocked-since-boot, 0 failed attempts, 0 backoff) without fabricating
// keybag files, hardware keys, SEP state, or file encryption.
struct IOKeyStore {
    static constexpr uint32_t badArgument = 0xe00002c2u;
    static constexpr uint32_t unsupported = 0xe00002c7u;
    static constexpr uint32_t notPrivileged = 0xe00002c1u;
    static constexpr uint32_t noSpace = 0xe00002bfu;
    static constexpr uint32_t notReady = 0xe00002d8u;

    // MobileKeyBag lock_state = 3 (kMobileLockStateDisabled: no passcode set).
    static constexpr uint32_t lockStateDisabled = 3;
    // MKBDeviceUnlockedSinceBoot tests bit 2 (0x4) of aks_get_lock_state().
    static constexpr uint32_t keybagStateUnlockedSinceBoot = 0x4;
    static constexpr uint32_t systemKeybagHandle = 0;

    static void appendDerUint(std::vector<uint8_t>& out, uint64_t value) {
        out.push_back(0x02); // ASN.1 INTEGER
        uint8_t buf[9]{};
        size_t n = 0;
        if (value == 0) {
            buf[0] = 0;
            n = 1;
        } else {
            uint8_t tmp[8]{};
            size_t len = 0;
            uint64_t v = value;
            while (v) {
                tmp[len++] = uint8_t(v & 0xff);
                v >>= 8;
            }
            if (tmp[len - 1] & 0x80) buf[n++] = 0;
            for (size_t i = 0; i < len; ++i) buf[n++] = tmp[len - 1 - i];
        }
        out.push_back(uint8_t(n));
        out.insert(out.end(), buf, buf + n);
    }

    static void appendDerKeyUint(std::vector<uint8_t>& out, std::string_view key, uint64_t value) {
        out.push_back(0x0c); // UTF8String
        out.push_back(uint8_t(key.size()));
        out.insert(out.end(), key.begin(), key.end());
        appendDerUint(out, value);
    }

    // AppleKeyStore.framework DER dictionary (outer tag 0x31 = SET) decoded by
    // _get_device_state (selector 0x11 / 0x23) and aks_get_configuration (0x1f).
    static std::vector<uint8_t> deviceStateDer() {
        std::vector<uint8_t> body;
        appendDerKeyUint(body, "ss", keybagStateUnlockedSinceBoot); // keybag_state
        appendDerKeyUint(body, "sls", lockStateDisabled);           // lock_state (3 = no passcode)
        appendDerKeyUint(body, "sb", 0);                            // back_off
        appendDerKeyUint(body, "sfa", 0);                           // failed_attempts
        std::vector<uint8_t> out;
        out.push_back(0x31);
        out.push_back(uint8_t(body.size()));
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }

    static std::vector<uint8_t> emptyDictDer() {
        return {0x31, 0x00};
    }

    // Pack an IOConnectCallMethod reply with inline or OOL structure output.
    template<class Guest>
    static std::optional<std::vector<uint32_t>> structOutput(const IOMethodRequest& q,
                                                             std::span<const uint8_t> data,
                                                             Guest& guest, uint32_t& error) {
        if (q.scalarCapacity) {
            error = badArgument;
            return std::nullopt;
        }
        if (q.inlineCapacity) {
            if (q.outputLength || data.size() > q.inlineCapacity) {
                error = data.size() > q.inlineCapacity ? noSpace : badArgument;
                return std::nullopt;
            }
            size_t padded = (data.size() + 3) & ~size_t(3);
            std::vector<uint32_t> words(4 + padded / 4, 0);
            words[0] = uint32_t(data.size());
            if (!data.empty()) std::memcpy(words.data() + 1, data.data(), data.size());
            return words;
        }
        if (q.outputLength) {
            if (data.size() > q.outputLength) {
                error = noSpace;
                return std::nullopt;
            }
            if (!data.empty() && !guest.copyOut(q.outputAddress, data.data(), data.size())) {
                error = badArgument;
                return std::nullopt;
            }
            // No inline bytes, no scalar outputs, 64-bit outputLength in last 2 words.
            return std::vector<uint32_t>{0, 0, uint32_t(data.size()), uint32_t(uint64_t(data.size()) >> 32)};
        }
        error = badArgument;
        return std::nullopt;
    }

    template<class Guest>
    static uint32_t call(const IOMethodRequest& q, Guest& guest, std::vector<uint32_t>& payload) {
        payload.clear();
        switch (q.selector) {
        case 0: // AppleKeyStoreUserClient connect/init ping (aks_open_connection)
            if (q.scalarCount || !q.input.empty() || q.inputLength ||
                q.scalarCapacity || q.inlineCapacity || q.outputLength)
                return badArgument;
            payload.assign({0, 0, 0, 0});
            return 0;

        case 7: { // aks_get_lock_state(handle, &state)
            if (q.scalarCount != 1 || q.scalarCapacity != 1 ||
                !q.input.empty() || q.inputLength || q.inlineCapacity || q.outputLength)
                return badArgument;
            if (q.scalars[0] != systemKeybagHandle) return badArgument;
            auto out = ioScalarOutput(std::array<uint64_t, 1>{keybagStateUnlockedSinceBoot});
            payload.assign(out.begin(), out.end());
            return 0;
        }

        case 0x08: // aks_lock_device (default)
        case 0x20: // aks_lock_device (extended)
            if (q.scalarCount > 2 || q.scalarCapacity || !q.input.empty() ||
                q.inputLength || q.inlineCapacity || q.outputLength)
                return badArgument;
            if (q.scalarCount >= 1 && q.scalars[0] != systemKeybagHandle) return badArgument;
            // Locking a device with no passcode keeps lock_state = disabled (3).
            payload.assign({0, 0, 0, 0});
            return 0;

        case 0x09: // aks_unlock_device
            if (q.scalarCount > 2 || q.scalarCapacity || q.inlineCapacity || q.outputLength)
                return badArgument;
            if (q.scalarCount >= 1 && q.scalars[0] != systemKeybagHandle) return badArgument;
            payload.assign({0, 0, 0, 0});
            return 0;

        case 0x0e: { // aks_get_system(&handle)
            if (q.scalarCount > 1 || q.scalarCapacity != 1 ||
                !q.input.empty() || q.inputLength || q.inlineCapacity || q.outputLength)
                return badArgument;
            auto out = ioScalarOutput(std::array<uint64_t, 1>{systemKeybagHandle});
            payload.assign(out.begin(), out.end());
            return 0;
        }

        case 0x11: // aks_get_device_state
        case 0x23: { // aks_get_extended_device_state
            if (q.scalarCount > 1 || !q.input.empty() || q.inputLength) return badArgument;
            if (q.scalarCount >= 1 && q.scalars[0] != systemKeybagHandle) return badArgument;
            auto der = deviceStateDer();
            uint32_t err = 0;
            auto out = structOutput(q, der, guest, err);
            if (!out) return err;
            payload = std::move(*out);
            return 0;
        }

        case 0x1a: // aks_assert_hold
        case 0x1b: // aks_assert_drop
            if (q.scalarCount < 1 || q.scalarCount > 3 || q.scalarCapacity ||
                !q.input.empty() || q.inputLength || q.inlineCapacity || q.outputLength)
                return badArgument;
            if (q.scalars[0] != systemKeybagHandle) return badArgument;
            payload.assign({0, 0, 0, 0});
            return 0;

        case 0x1f: { // aks_get_configuration
            if (q.scalarCount > 2 || !q.input.empty() || q.inputLength) return badArgument;
            if (q.scalarCount >= 1 && q.scalars[0] != systemKeybagHandle) return badArgument;
            auto der = emptyDictDer();
            uint32_t err = 0;
            auto out = structOutput(q, der, guest, err);
            if (!out) return err;
            payload = std::move(*out);
            return 0;
        }

        default:
            return unsupported;
        }
    }
};
} // namespace iuwp

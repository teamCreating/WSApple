// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../loader/image.hpp"
#include "../runtime/entropy.hpp"

namespace iuwp {
// Guest-private authentication model. No host PAC keys or persisted signatures
// cross this boundary. The loader and the instruction handler share one signer.
class NativeAuth final : public PointerAuth {
    std::array<std::array<UCHAR, 32>, 5> keys{};
    bool arm64e;
    static constexpr uint64_t address = (1ull << 47) - 1;
    static constexpr uint64_t tag = 0xff00000000000000ull;
    static constexpr uint64_t extension = 1ull << 55;

    // One signer per guest, shared sequentially by the loader and fibers.
    // Cache only the signature bits used by data key B. Authentication
    // still compares the complete signed pointer on every invocation.
    struct DataSignature {
        uint64_t plain, modifier, bits;
        bool valid;
    };
    std::array<DataSignature, 4096> dataSignatures{};

    uint64_t dataSignature(uint64_t plain, uint64_t modifier) {
        auto hash = (plain >> 3) ^ (modifier >> 3) ^ (modifier >> 48) ^ (plain >> 19);
        auto& entry = dataSignatures[hash % dataSignatures.size()];
        if (!entry.valid || entry.plain != plain || entry.modifier != modifier)
            entry = {plain, modifier, mac(3, plain, modifier) & ~(address | tag | extension), true};
        return entry.bits;
    }

    uint64_t mac(unsigned key, uint64_t value, uint64_t modifier) {
        std::array<uint64_t, 2> input{value, modifier};
        std::array<uint64_t, 4> output{};
        auto& secret = keys.at(key);
        if (BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, secret.data(), ULONG(secret.size()),
                       reinterpret_cast<PUCHAR>(input.data()), sizeof input,
                       reinterpret_cast<PUCHAR>(output.data()), sizeof output) < 0)
            throw std::runtime_error("cannot authenticate guest pointer");
        return output.front();
    }
    static uint64_t canonical(uint64_t value, unsigned key) {
        auto keep = address | (key >= 2 ? tag : 0);
        return (value & keep) | (value & extension ? ~keep : 0);
    }
public:
    explicit NativeAuth(bool abi) : arm64e(abi) {
        if (!randomBytes(keys.data(), sizeof keys)) throw std::runtime_error("cannot initialize guest PAC keys");
    }
    ~NativeAuth() override {
        SecureZeroMemory(dataSignatures.data(), sizeof dataSignatures);
        SecureZeroMemory(keys.data(), sizeof keys);
    }
    bool enabled(unsigned key) const {
        if (key > 3) throw std::runtime_error("invalid PAC key");
        // Match the Darwin process ABI selected by prepareSystem.
        return arm64e || key == 3;
    }
    uint64_t sign(uint64_t value, unsigned key, uint64_t modifier) override {
        if (!enabled(key)) return value;
        auto plain = canonical(value, key);
        auto keep = address | extension | (key >= 2 ? tag : 0);
        auto signature = key == 3 ? dataSignature(plain, modifier) : mac(key, plain, modifier);
        if (plain != value) signature ^= 1ull << 54;
        return (plain & keep) | (signature & ~keep);
    }
    uint64_t authenticate(uint64_t value, unsigned key, uint64_t modifier) override {
        if (!enabled(key)) return value;
        auto plain = canonical(value, key);
        if (sign(plain, key, modifier) == value) return plain;
        const auto shift = key >= 2 ? 53 : 61;
        return (plain & ~(3ull << shift)) | (uint64_t(1 + (key & 1)) << shift);
    }
    uint64_t generic(uint64_t value, uint64_t modifier) {
        return mac(4, value, modifier) & 0xffffffff00000000ull;
    }
};
}

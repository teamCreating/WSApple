// SPDX-License-Identifier: GPL-3.0-only
// Thread-local Mach exception actions for the translated ARM64 scheduler.
// The implementation only delivers protected identity messages. No task
// or thread control port is placed in the exception notification.
static constexpr uint32_t protectedCodes = 0x80000004u, noState = 7;
static constexpr uint32_t badAccess = 1, software = 5;
static constexpr uint32_t exceptionMessage = idroid::gen::MIG_mach_exception_raise_identity_protected;
using ExceptionActions = std::array<uint32_t, software + 1>;
std::map<size_t, ExceptionActions> exceptionActions;
uint32_t identityToken = 0;

struct ExceptionWait {
    size_t thread;
    std::exception_ptr original;
    std::optional<bool> accepted{};
};
std::map<uint32_t, ExceptionWait> exceptionWaits;

int32_t setExceptions(size_t index, Bytes request, std::optional<uint32_t> count) {
    if (request.size() != 60 || count.value_or(1) != 1 ||
        field<uint32_t>(request.data() + 24) != 1 ||
        field<uint32_t>(request.data() + 36) != copySend << 16 || request[44] != 1)
        return -304;
    auto port = field<uint32_t>(request.data() + 28);
    auto mask = field<uint32_t>(request.data() + 48);
    if (mask & ~0x3ffeu) return invalidArgument;
    if (port) {
        if (mask & ~((1u << badAccess) | (1u << software)) ||
            field<uint32_t>(request.data() + 52) != protectedCodes ||
            field<uint32_t>(request.data() + 56) != noState) return unsupported;
        auto it = ports.find(port);
        if (it == ports.end() || !it->second.sends || it->second.transit) return invalidRight;
        if (it->second.shared || it->second.specialReply) return unsupported;
    }
    auto& slots = exceptionActions[index];
    for (uint32_t type : {badAccess, software})
        if (mask & (1u << type)) replaceSpecial(slots[type], port, false);
    if (slots == ExceptionActions{}) exceptionActions.erase(index);
    return success;
}

std::vector<uint8_t> getExceptions(const idroid::ipc::MsgArgs& m, size_t index, Bytes request, unsigned& count) {
    if (request.size() != 36 || request[28] != 1) return KernelMessages::response(m, -304);
    auto mask = field<uint32_t>(request.data() + 32);
    if (mask & ~0x3ffeu) return KernelMessages::response(m, invalidArgument);
    auto bytes = KernelMessages::emptyExceptionPorts(m);
    auto it = exceptionActions.find(index);
    if (it == exceptionActions.end()) return bytes;
    // MIG reserves 32 descriptors, then packs the three scalar arrays
    // contiguously using a single count. Merge masks for identical actions.
    std::array<uint32_t, 2> names{}, masks{};
    for (uint32_t type : {badAccess, software}) {
        auto port = it->second[type];
        if (!(mask & (1u << type)) || !port || !ports.contains(port)) continue;
        if (!count || names[0] != port) names[count++] = port;
        masks[count - 1] |= 1u << type;
    }
    auto base = bytes.size();
    bytes.resize(base + 12 * count);
    auto write = [&](size_t off, uint32_t value) { std::memcpy(bytes.data() + off, &value, 4); };
    write(4, uint32_t(bytes.size()));
    write(base - 4, count);
    for (unsigned i = 0; i < count; ++i) {
        write(28 + i * 12, names[i]);
        write(base + i * 4, masks[i]);
        write(base + (count + i) * 4, protectedCodes);
        write(base + (2 * count + i) * 4, noState);
    }
    return bytes;
}

std::vector<uint8_t> identityReply(const idroid::ipc::MsgArgs& m, Bytes request) {
    if (m.id != idroid::gen::MIG_task_identity_token_get_task_port)
        return KernelMessages::response(m, -303);
    if (request.size() != 36 || request[28] != 1) return KernelMessages::response(m, -304);
    // Only the originating task receives this token. Do not upgrade a
    // request for a different flavor to a control right.
    if (field<uint32_t>(request.data() + 32)) return KernelMessages::response(m, unsupported);
    return KernelMessages::portReply(m, idroid::ipc::kTaskName);
}

public:
void retireExceptions(size_t index) {
    if (auto node = exceptionActions.extract(index))
        for (auto& name : node.mapped()) if (name) replaceSpecial(name, 0, false);
}

bool raiseException(size_t index, uint64_t tid, uint32_t type, uint64_t code, uint64_t address,
                    std::exception_ptr original) {
    auto it = exceptionActions.find(index);
    if (it == exceptionActions.end() || type >= it->second.size()) return false;
    auto target = it->second[type];
    auto port = ports.find(target);
    if (port == ports.end() || port->second.transit || port->second.shared ||
        port->second.full(false) || queued + 80 > maxQueuedBytes) return false;
    if (!identityToken) identityToken = newName();
    auto reply = newName(kernelSends.contains(identityToken) ? 0 : 1);
    if (!identityToken || !reply) return false;
    // XNU mach_exc.defs. A send-once reply, one token descriptor, NDR,
    // thread identifier, exception type and two 64-bit exception codes.
    uint32_t words[] = {complexMessage | (moveSend << 8) | 18, 80, reply, target, 0, exceptionMessage,
                        1, identityToken, 0, moveSend << 16, 0, 1, uint32_t(tid), uint32_t(tid >> 32),
                        type, 2, uint32_t(code), uint32_t(code >> 32), uint32_t(address), uint32_t(address >> 32)};
    std::vector<uint8_t> bytes(sizeof words);
    std::memcpy(bytes.data(), words, sizeof words);
    exceptionWaits.emplace(reply, ExceptionWait{index, std::move(original)});
    auto& envelope = port->second.queue.emplace_back(Envelope{std::move(bytes), {}});
    envelope.exceptionReply = reply;
    queued += sizeof words;
    return true;
}

bool exceptionReady() const {
    return !exceptionWaits.empty() && std::ranges::any_of(exceptionWaits, [](const auto& w) { return w.second.accepted.has_value(); });
}

template<class Resume>
void resumeExceptions(Resume resume) {
    for (auto it = exceptionWaits.begin(); it != exceptionWaits.end();) {
        auto& wait = it->second;
        if (!wait.accepted) { ++it; continue; }
        if (!*wait.accepted) std::rethrow_exception(wait.original);
        resume(wait.thread);
        it = exceptionWaits.erase(it);
    }
}
private:

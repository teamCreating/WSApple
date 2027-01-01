// SPDX-License-Identifier: GPL-3.0-only
// Thread-local Mach exception actions for the translated ARM64 scheduler.
// Neither protected identity nor state-only deliveries grant control ports.
static constexpr uint32_t stateCodes = 0x80000002u, unifiedState = 1, arm64State = 6;
static constexpr uint32_t stateWords = sizeof(ArmThreadState64) / sizeof(uint32_t);
static constexpr uint32_t stateMessage = idroid::gen::MIG_mach_exception_raise_state;
static constexpr uint32_t protectedCodes = 0x80000004u, noState = 7;
static constexpr uint32_t badAccess = 1, software = 5;
static constexpr uint32_t exceptionMessage = idroid::gen::MIG_mach_exception_raise_identity_protected;
struct ExceptionAction {
    uint32_t port = 0, behavior = 0, flavor = 0;
    bool operator==(const ExceptionAction&) const = default;
};
using ExceptionActions = std::array<ExceptionAction, software + 1>;
std::map<size_t, ExceptionActions> exceptionActions;
uint32_t identityToken = 0;

struct ExceptionWait {
    size_t thread;
    std::exception_ptr original;
    uint32_t message;
    std::optional<bool> accepted{};
    std::optional<ArmThreadState64> state{};
};
std::map<uint32_t, ExceptionWait> exceptionWaits;

int32_t setExceptions(size_t index, Bytes request, std::optional<uint32_t> count) {
    if (request.size() != 60 || count.value_or(1) != 1 ||
        field<uint32_t>(request.data() + 24) != 1 ||
        field<uint32_t>(request.data() + 36) != copySend << 16 || request[44] != 1)
        return -304;
    auto port = field<uint32_t>(request.data() + 28);
    auto mask = field<uint32_t>(request.data() + 48);
    auto behavior = field<uint32_t>(request.data() + 52);
    auto flavor = field<uint32_t>(request.data() + 56);
    if (trace) std::fprintf(stderr, " exception-port=%x mask=%x behavior=%x flavor=%u",
                            port, mask, behavior, flavor);
    if (mask & ~0x3ffeu) return invalidArgument;
    if (port) {
        const bool identity = behavior == protectedCodes && flavor == noState;
        const bool state = behavior == stateCodes && (flavor == unifiedState || flavor == arm64State);
        if ((!identity && !state) || (mask & ~((1u << badAccess) | (1u << software)))) return unsupported;
        auto it = ports.find(port);
        if (it == ports.end() || !it->second.sends || it->second.transit) return invalidRight;
        if (mask && (it->second.shared || it->second.specialReply)) return unsupported;
    }
    // Validate the right even when no exception bits have been selected.
    if (!mask) return success;
    auto& slots = exceptionActions[index];
    for (uint32_t type : {badAccess, software}) {
        if (!(mask & (1u << type))) continue;
        auto& action = slots[type];
        replaceSpecial(action.port, port, false);
        action.behavior = port ? behavior : 0;
        action.flavor = port ? flavor : 0;
    }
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
    std::array<ExceptionAction, 2> actions{};
    std::array<uint32_t, 2> masks{};
    for (uint32_t type : {badAccess, software}) {
        auto action = it->second[type];
        if (!(mask & (1u << type)) || !action.port || !ports.contains(action.port)) continue;
        if (!count || actions[0] != action) actions[count++] = action;
        masks[count - 1] |= 1u << type;
    }
    auto base = bytes.size();
    bytes.resize(base + 12 * count);
    auto write = [&](size_t off, uint32_t value) { std::memcpy(bytes.data() + off, &value, 4); };
    write(4, uint32_t(bytes.size()));
    write(base - 4, count);
    for (unsigned i = 0; i < count; ++i) {
        write(28 + i * 12, actions[i].port);
        write(base + i * 4, masks[i]);
        write(base + (count + i) * 4, actions[i].behavior);
        write(base + (2 * count + i) * 4, actions[i].flavor);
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

// A failed or malformed handler response leaves the original fault intact.
static bool decodeExceptionReply(ExceptionWait& wait, std::span<const uint32_t> words) {
    if (words.size() < 3 || words[0] || words[1] != 1 || words[2]) return false;
    if (wait.message == exceptionMessage) return words.size() == 3;
    if (words.size() < 5 || words[4] != words.size() - 5) return false;
    auto state = words.subspan(5);
    if (words[3] == unifiedState) {
        if (state.size() != stateWords + 2 || state[0] != arm64State || state[1] != stateWords) return false;
        state = state.subspan(2);
    } else if (words[3] != arm64State || state.size() != stateWords) return false;
    std::memcpy(&wait.state.emplace(), state.data(), sizeof(ArmThreadState64));
    return true;
}

public:
void retireExceptions(size_t index) {
    if (auto node = exceptionActions.extract(index))
        for (auto& action : node.mapped()) if (action.port) replaceSpecial(action.port, 0, false);
}

template<class Memory>
bool raiseException(Memory& memory, size_t index, uint64_t tid, uint32_t type, uint64_t code, uint64_t address,
                    std::exception_ptr original) {
    auto it = exceptionActions.find(index);
    if (it == exceptionActions.end() || type >= it->second.size()) return false;
    const auto& action = it->second[type];
    auto target = action.port;
    auto port = ports.find(target);
    const bool stateOnly = action.behavior == stateCodes;
    const bool unified = action.flavor == unifiedState;
    const auto count = stateWords + (unified ? 2 : 0);
    const uint32_t size = stateOnly ? (16 + count) * 4 : 80;
    if (port == ports.end() || port->second.transit || port->second.shared ||
        port->second.full(false) || queued + size > maxQueuedBytes) return false;
    if (!stateOnly && !identityToken && !(identityToken = newName())) return false;
    auto reply = newName(!stateOnly && !kernelSends.contains(identityToken) ? 1 : 0);
    if (!reply) return false;
    std::vector<uint8_t> bytes(size);
    if (stateOnly) {
        ArmThreadState64 state{};
        if (!memory.threadState(index, state)) return false;
        // mach_exception_raise_state has no descriptors. ARM_THREAD_STATE
        // wraps the 64-bit register bank in a second flavor/count pair.
        uint32_t words[] = {(moveSend << 8) | 18, size, reply, target, 0, stateMessage,
                            0, 1, type, 2, uint32_t(code), uint32_t(code >> 32),
                            uint32_t(address), uint32_t(address >> 32), action.flavor, count,
                            arm64State, stateWords};
        std::memcpy(bytes.data(), words, size - sizeof state);
        std::memcpy(bytes.data() + size - sizeof state, &state, sizeof state);
    } else {
        uint32_t words[] = {complexMessage | (moveSend << 8) | 18, size, reply, target, 0, exceptionMessage,
                            1, identityToken, 0, moveSend << 16, 0, 1, uint32_t(tid), uint32_t(tid >> 32),
                            type, 2, uint32_t(code), uint32_t(code >> 32), uint32_t(address), uint32_t(address >> 32)};
        std::memcpy(bytes.data(), words, sizeof words);
    }
    exceptionWaits.emplace(reply, ExceptionWait{index, std::move(original), stateOnly ? stateMessage : exceptionMessage});
    auto& envelope = port->second.queue.emplace_back(Envelope{std::move(bytes), {}});
    envelope.exceptionReply = reply;
    queued += size;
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
        resume(wait.thread, wait.state);
        it = exceptionWaits.erase(it);
    }
}
private:

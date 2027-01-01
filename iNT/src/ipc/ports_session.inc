// SPDX-License-Identifier: GPL-3.0-only
// Private Ports operations. WSM names belong to one session task. Only the
// corresponding local Port name is ever put in a guest header or descriptor.
uint32_t inheritedNotificationService = 0;
Clock::time_point inheritedNotificationPoll = Clock::time_point::min();
static constexpr size_t maxSessionPayload = 16u << 20;
// Live surfaces are already backed by sections. A double-buffered frame
// can exceed the snapshot quota even when each surface fits on its own.
static constexpr size_t maxSurfaceBatch = 2 * maxSessionPayload;
// A single Core Animation transaction can carry more than 64 small
// backing stores. Bound both per-message and pending section references
// independently of the existing 16 MiB payload limit.
static constexpr size_t maxSessionSections = 128;
// In the private WSM transport only, the OOL pad byte distinguishes
// snapshots and live entries. Regular guest OOL padding is cleared on send.
static constexpr uint8_t entrySnapshot = 0x80;
static constexpr uint8_t entryReader = 0x41;
// Private zero-length descriptor. Its only identity is the audit record
// supplied by the transport. Guest OOL pad bytes are always cleared.
static constexpr uint8_t senderTaskName = 0x42;
static constexpr uint8_t entryNamed = 0x43; // live read/write + private purge state
static constexpr uint8_t entrySurface = 0x45; // protected layout, status page, then linear pixels
static constexpr uint8_t brokerTaskName = 0x46; // host-only PeerIdentity snapshot
static constexpr uint8_t foregroundTaskReply = 0x47; // authenticated one-shot header reply
static constexpr uint8_t launchTaskReply = 0x48; // SpringBoard must already know this mobile task
static constexpr uint8_t entryDisplacedReader = 0x49; // private offset page then read-only data
static constexpr uint8_t entryReadWrite = 0x4b; // live data pages without the named purge header
static constexpr uint8_t entryFileReader = 0x4d; // live read-only file prefix
static constexpr uint8_t entryFileTail = 0x51; // padded EOF page following entryFileReader
static constexpr uint8_t entryPolicy = 0x53; // private NECP state, never guest-mappable
static constexpr uint8_t entryDirectory = 0x55; // immutable directory identity, never guest-mappable
static constexpr uint8_t entrySemaphore = 0x57;
size_t pendingSessionBytes = 0;

bool exportSemaphore(Semaphore& sem) {
    if (sem.page) return true;
    auto waiting = std::count_if(semaphoreWaiters.begin(), semaphoreWaiters.end(),
        [&](const auto& w) { return w.object.get() == &sem && !w.signalled; });
    if (size_t(waiting) > std::extent_v<decltype(SemaphorePage::slots)>) return false;
    uint64_t base = 0;
    auto mapping = session.mapping(base, kPage);
    if (!mapping) return false;
    auto page = new(mapping.get()) SemaphorePage{};
    if (!randomBytes(page->key, sizeof page->key) || !sem.attach(mapping, base)) return false;
    page->count = sem.count;
    page->lifo = sem.lifo;
    page->destroyed = sem.destroyed;
    for (auto& wait : semaphoreWaiters)
        if (wait.object.get() == &sem && !wait.signalled) wait.slot = sem.reserve(wait.deadline);
    return true;
}

struct SessionReply {
    uint32_t raw;
    PeerIdentity requester{}; // Only a successfully received header reply right.
};
std::map<uint32_t, SessionReply> sessionOnce;
Clock::time_point sessionPoll = Clock::time_point::max();
BootQueueCadence queueCadence;
ActiveQueueCadence activeCadence;
bool idleBootPolling = false;
uint64_t bootRequestCount = 0;
uint64_t bootReplyCount = 0;
bool sessionDisconnected = false;
bool serviceLauncher = false;
bool taskNameBroker = false;
bool processInfoBroker = false;
bool foregroundReceiver = false;
bool publishedImage = false;
std::deque<PeerIdentity> observedPeers;
struct PeerTaskName {
    PeerIdentity target;
    bool delivered;
    PeerIdentity issuer{};
};
std::map<uint32_t, PeerTaskName> peerTaskNames;

// launchd's PID domain follows its child across xpcproxy exec. This local
// name cannot be exported as a peer grant. unwatch retires it before reap.
std::map<uint32_t, uint32_t> childTaskNames;
std::function<std::optional<BootAudit>(uint32_t)> childTaskAudit;
std::optional<BootAudit> liveChild(uint32_t pid) {
    if (!serviceLauncher || selfPid != 1 || kernel.uid || kernel.gid || pid <= 1 || !childTaskAudit) return {};
    auto audit = childTaskAudit(pid);
    if (!audit || audit->pid != pid || !audit->version) return {};
    return audit;
}

// The private transport binds read-only bank queries to the sending image.
// A receiver cannot adopt or forward this name as its own voucher.
static constexpr uint8_t senderBankQuery = 0x44;
// A zero-byte private marker followed by ordinary port descriptors. WSM
// translates every right individually. No guest pointer crosses tasks.
static constexpr uint8_t portArray = 0xc0; // low six bits hold the count
struct BankView {
    BootAudit audit;
    uint32_t senderTask, receiverVersion;
};
std::map<uint32_t, BankView> bankViews;
std::map<uint32_t, uint32_t> newestSenderTask;
uint64_t bankGeneration = 0;

bool liveSender(BootAudit audit, uint32_t senderTask) {
    auto it = newestSenderTask.find(audit.pid);
    return systemTransport() && publishedImage && !sessionDisconnected &&
           senderTask && it != newestSenderTask.end() && it->second == senderTask &&
           !session.peerImage(audit.pid, audit.version).empty();
}

bool liveBankView(const BankView& v) {
    return v.receiverVersion == kernel.auditVersion && liveSender(v.audit, v.senderTask);
}

// Reserve only a name. Do not grant any reference until copyout succeeds.
uint32_t prepareBankView(Envelope& e) {
    if (e.bankOffsets.empty() || e.sender != Sender::session || !kernel.auditVersion ||
        selfPid <= 1 || e.bootAudit.pid <= 1 || e.bootAudit.pid == selfPid ||
        !liveBankView({e.bootAudit, e.senderTask, kernel.auditVersion})) return 0;
    uint32_t name = 0;
    for (const auto& [port, v] : bankViews) {
        if (v.senderTask != e.senderTask || v.receiverVersion != kernel.auditVersion ||
            v.audit.token() != e.bootAudit.token()) continue;
        if (e.bankOffsets.size() > 65535u - kernelSends.at(port)) return 0;
        name = port;
        break;
    }
    if (!name && (bankViews.size() >= 64 || !(name = newName()))) return 0;
    for (auto offset : e.bankOffsets) std::memcpy(e.bytes.data() + offset, &name, 4);
    return name;
}

std::vector<uint8_t> bankViewReply(const idroid::ipc::MsgArgs& m, Bytes request) {
    if (!liveBankView(bankViews.at(m.remote))) return KernelMessages::response(m, invalidArgument);
    if (m.id == idroid::gen::MIG_mach_voucher_attr_command &&
        (request.size() != 48 || field<uint32_t>(request.data() + 24) ||
         field<uint32_t>(request.data() + 28) != 1)) return KernelMessages::response(m, -304);
    return KernelMessages::bankVoucherQuery(m, request);
}

uint32_t nameForPeer(PeerIdentity peer, bool delivered, size_t pending = 0) {
    for (auto& [port, entry] : peerTaskNames) {
        if (entry.target != peer) continue;
        entry.delivered |= delivered;
        return port;
    }
    if (peerTaskNames.size() >= 64) return 0;
    auto name = newName(pending);
    if (name) peerTaskNames.emplace(name, PeerTaskName{peer, delivered});
    return name;
}

// A forwarded snapshot is never a source of peer observations or memory.
std::optional<PeerIdentity> observedPeer(uint32_t pid) const {
    auto task = newestSenderTask.find(pid);
    if (task == newestSenderTask.end()) return {};
    for (const auto& peer : observedPeers)
        if (peer.identity.pid == pid && peer.senderTask == task->second) return peer;
    return {};
}

bool knownTarget(const PeerIdentity& target) {
    return observedPeer(target.identity.pid) == target && liveSender(target.identity, target.senderTask);
}

uint8_t taskNameMarker(uint32_t name, const PeerIdentity& target, const SessionReply* reply = nullptr) {
    auto peer = peerTaskNames.find(name);
    if (!taskNameBroker || !canQueryTaskNames() || selfPid <= 1 || !kernelSends.contains(name) ||
        peer == peerTaskNames.end() || peer->second.target != target) return 0;
    // A launch grant can answer a live sibling's own one-shot request.
    // It never authorizes ordinary sends, a descriptor or a parked retry.
    if (!reply || !reply->requester.senderTask || !knownTarget(reply->requester))
        return knownTarget(target) ? brokerTaskName : 0;
    if (foregroundPeer(target.identity.pid) == target) return foregroundTaskReply;
    if (knownTarget(target)) return brokerTaskName;
    // SpringBoard can hear from a background service before RunningBoard
    // does. Recheck the exact live launch, not just its PID. This reply
    // cannot create a new observation or grant foreground privileges.
    const auto& requester = reply->requester;
    if (requester.senderTask != target.senderTask && NotificationEndpoint::validIdentity(requester.identity) &&
        NotificationEndpoint::validIdentity(target.identity) && launchPeer(target.identity.pid) == target)
        return launchTaskReply;
    return 0;
}

bool liveForegroundReply(const PeerIdentity& issuer, const PeerIdentity& target) {
    // Validate the two exact task generations and the request/reply relationship
    // in WSM. This is never an observation of a message from the application.
    return foregroundReceiver && kernel.uid == 501 && kernel.gid == 501 && issuer.senderTask &&
           liveSender(issuer.identity, issuer.senderTask) &&
           session.validForegroundReply(issuer.senderTask, issuer.identity, target.senderTask, target.identity);
}

// Leave dead placeholders on incomplete delivery. As with bank queries,
// reserve names now and grant urefs only once the trailer and body are out.
struct BrokerGrant {
    uint32_t count = 0;
    PeerIdentity issuer{};
};
std::map<uint32_t, BrokerGrant> prepareBrokerNames(Envelope& e, uint32_t error, uint32_t bank) {
    std::map<uint32_t, BrokerGrant> grants;
    if (e.brokerNames.empty() || error || e.sender != Sender::session || selfPid <= 1 ||
        e.bootAudit.uid || e.bootAudit.pid <= 1 || e.bootAudit.pid == selfPid ||
        !liveSender(e.bootAudit, e.senderTask)) return grants;
    size_t pending = bank && !kernelSends.contains(bank);
    const PeerIdentity issuer{e.bootAudit, e.senderTask};
    for (const auto& [offset, target, reply] : e.brokerNames) {
        const bool direct = knownTarget(target);
        const bool granted = !direct && reply && liveForegroundReply(issuer, target);
        auto name = direct || granted ? nameForPeer(target, false, pending) : 0u;
        if (trace) std::fprintf(stderr, " ipc=broker-task-received pid=%u version=%u live=%d",
                                target.identity.pid, target.identity.version, int(bool(name)));
        if (!name) continue;
        auto refs = kernelSends.find(name);
        auto count = refs == kernelSends.end() ? 0u : refs->second;
        if (count == 65535 || grants[name].count >= 65535 - count) continue;
        auto& grant = grants[name];
        if (!grant.count && !count) ++pending;
        if (granted) grant.issuer = issuer;
        ++grant.count;
        std::memcpy(e.bytes.data() + offset, &name, 4);
    }
    return grants;
}

// RunningBoard starts monitoring a launch as soon as launchd returns its PID.
// A grant can answer local name/audit queries before the app's first send.
// Never populate the receive history or authorize a descriptor from it.
std::optional<PeerIdentity> foregroundPeer(uint32_t pid) {
    if (!taskNameBroker || !canQueryTaskNames() || selfPid <= 1 || pid <= 1 || pid == selfPid ||
        kernel.gid || !systemTransport() || sessionDisconnected) return {};
    BootAudit audit{};
    auto task = session.foregroundTask(pid, audit);
    if (!task || audit.pid != pid || !audit.version || audit.uid != 501 || audit.gid != 501) return {};
    auto newest = newestSenderTask.find(pid);
    if (newest != newestSenderTask.end() && newest->second > task) return {};
    return PeerIdentity{audit, task};
}

std::optional<PeerIdentity> livePeer(uint32_t pid) {
    if (!canQueryTaskNames()) return {};
    auto peer = observedPeer(pid);
    // The private bridge checks the sender is a live signed sibling at
    // the delivered audit version. Guest-supplied PIDs alone never suffice.
    if (peer && liveSender(peer->identity, peer->senderTask)) return peer;
    auto granted = foregroundPeer(pid);
    if (trace && granted) std::fprintf(stderr, " ipc=foreground-task pid=%u version=%u", pid, granted->identity.version);
    return granted;
}

// A launch identity may precede the first incoming message. Keep this
// read-only path separate from livePeer (management) and knownTarget (IPC).
std::optional<PeerIdentity> launchPeer(uint32_t pid, uint32_t version = 0,
                                       std::vector<uint8_t>* image = nullptr) {
    if (!canInspectPeerPaths() || pid <= 1 || pid == selfPid) return {};
    BootAudit audit{};
    auto task = session.launchTask(pid, audit, version, image);
    auto newest = newestSenderTask.find(pid);
    if (!task || (newest != newestSenderTask.end() && newest->second > task)) return {};
    return PeerIdentity{audit, task};
}

std::optional<BootAudit> taskNameIdentity(uint32_t name) {
    if (name && name == restrictedName) return BootAudit{selfPid, kernel.uid, kernel.gid, kernel.auditVersion};
    if (auto it = childTaskNames.find(name); it != childTaskNames.end()) return liveChild(it->second);
    auto it = peerTaskNames.find(name);
    if (it == peerTaskNames.end()) return {};
    const auto& entry = it->second;
    // An explicit send right grants this one audit query even to a mobile
    // receiver. It never grants a general task_name_for_pid lookup.
    if (!entry.delivered && !canQueryTaskNames()) return {};
    // A sender-name descriptor can precede a failed OOL mapping. Its
    // delivery must neither create nor cancel the independent launch grant.
    if (!knownTarget(entry.target) && foregroundPeer(entry.target.identity.pid) != entry.target &&
        launchPeer(entry.target.identity.pid) != entry.target &&
        !liveForegroundReply(entry.issuer, entry.target)) return {};
    return entry.target.identity;
}

void observePeer(BootAudit audit, uint32_t senderTask) {
    if (!publishedImage || audit.pid <= 1 || audit.pid == selfPid || !audit.version || !senderTask) return;
    auto task = newestSenderTask.find(audit.pid);
    if (task == newestSenderTask.end() || task->second != senderTask) return;
    // Bounded by the largest boot session. A stale queued message must
    // never replace an observation of the sender's newer image.
    auto it = std::ranges::find_if(observedPeers, [&](const auto& peer) { return peer.identity.pid == audit.pid; });
    if (it != observedPeers.end()) {
        if (it->senderTask == senderTask && it->identity.version > audit.version) return;
        observedPeers.erase(it);
    }
    if (observedPeers.size() == 64) observedPeers.pop_front();
    observedPeers.push_back({audit, senderTask});
}

bool systemTransport() const {
    // Hybrid notification grants use the same audit protocol, but do not
    // transfer receive queues or live System Mode memory entries.
    return session.bootSession() && !inheritedNotificationService;
}

bool sharedSendTarget(uint32_t name) const {
    auto port = ports.find(name);
    return sessionOnce.contains(name) ||
           (port != ports.end() && port->second.shared && port->second.transit == UINT32_MAX);
}

uint32_t lookupInheritedNotification(const idroid::ipc::MsgArgs& m) {
    const auto name = inheritedNotificationService;
    auto it = ports.find(name);
    if (it == ports.end() || session.lost() ||
        session.call(SessionIpc::type, it->second.shared) != idroid::ipc::TYPE_SEND) {
        destroy(name);
        return deliverService(m.local, ioswine::xpc::reply(113), true);
    }
    if (trace) std::fprintf(stderr, " ipc=hybrid-notify-lookup port=%x task=%u", name, session.call(SessionIpc::pid));
    return serviceRight(m, name, false);
}

void dropReply(const Envelope& e) {
    if (!e.local || e.bytes[0] != 18) return;
    auto name = field<uint32_t>(e.bytes.data() + 8);
    if (e.sender == Sender::session) session.call(SessionIpc::release, name);
    else notify(name, 71, 0);
}

uint32_t sharedService(const idroid::ipc::MsgArgs& m, bool checkIn, std::string_view service) {
    auto failed = [&](uint32_t code) {
        if (!checkIn) kernel.serviceLookup(service, "session-failed");
        if (trace) std::fprintf(stderr, " ipc=%s name=%.*s port=0 kr=%x", checkIn ? "checkin" : "lookup",
                                int(service.size()), service.data(), code);
        return deliverService(m.local, ioswine::xpc::reply(code), true);
    };
    if (!session.connect()) return failed(3);
    // Atomic check-in can claim an existing receive right. Old bridges
    // return KERN_INVALID_ARGUMENT (4) for an unknown control operation.
    auto raw = session.servicePort(service, checkIn);
    if (!raw || raw == 4) return failed(checkIn ? 16 : 113);
    uint32_t name = 0;
    if (!checkIn) for (auto& [n, p] : ports) if (p.shared == raw) {
        name = n;
        session.call(SessionIpc::release, raw);
        break;
    }
    bool fresh = !name;
    if (fresh) {
        name = create();
        if (!name) {
            session.call(checkIn ? SessionIpc::destroy : SessionIpc::release, raw);
            return failed(3);
        }
        auto& p = ports.at(name);
        p.shared = raw;
        if (!checkIn) p.transit = UINT32_MAX; // send-only alias
        else session.call(SessionIpc::limit, raw, 16);
    }
    auto kr = serviceRight(m, name, checkIn);
    if (!checkIn) kernel.serviceLookup(service, kr ? "session-failed" : "session");
    if (kr && fresh) destroy(name);
    if (trace) std::fprintf(stderr, " ipc=%s name=%.*s port=%x kr=%x task=%u ", checkIn ? "checkin" : "lookup",
                            int(service.size()), service.data(), name, kr, session.call(SessionIpc::pid));
    sessionPoll = Clock::now();
    return kr;
}

// All names and mappings prepared for a send stay private until WSM accepts
// the packet. This object is destroyed before SessionIpc, including on exit
// while the guest is blocked. No guest pointers are read by a retry.
struct SendWait {
    SessionIpc& ipc;
    ReceivePlan plan;
    std::vector<uint8_t> bytes, aux;
    std::vector<std::shared_ptr<void>> snapshots;
    struct BorrowedCopy {
        uint64_t descriptor;
        size_t snapshot;
        std::array<uint8_t, 16> original;
    };
    std::vector<BorrowedCopy> borrowed;
    std::map<uint32_t, uint32_t> exports, used;
    std::map<uint32_t, uint32_t> localOnce; // name -> local receiver until enqueue
    std::vector<uint32_t> moved;
    size_t total = 0, surfaceBytes = 0;
    Clock::time_point deadline = Clock::time_point::max();
    uint64_t bankGeneration = 0;
    // An acknowledged private send watch can replace retries until the
    // next wake. Never move this bound during an intervening queue scan.
    Clock::time_point retryBy{};
    uint32_t bankVersion = 0;
    struct Source { uint32_t shared, transit, sends; };
    std::map<uint32_t, Source> sources;
    std::set<uint32_t> localSends;
    std::map<uint32_t, PeerIdentity> brokerCopies;

    // An exported receiver can acquire its first local send right later,
    // through either insert_right or a local message. Mirror one uref for
    // the enqueue only. Never promote a send-only alias or a retired name.
    uint32_t enqueue(std::vector<uint8_t>& auxiliary, uint32_t timeout, bool trace) {
        using namespace idroid::ipc;
        struct Mirrors {
            SessionIpc& ipc;
            std::vector<uint32_t> names;
            ~Mirrors() {
                for (auto raw : names) if (raw) ipc.call(SessionIpc::release, raw);
            }
        } mirrors{ipc, {}};
        mirrors.names.reserve(localSends.size());
        for (auto name : localSends) {
            auto raw = sources.at(name).shared;
            if (ipc.call(SessionIpc::type, raw) != TYPE_RECEIVE) continue;
            if (ipc.call(SessionIpc::insert, raw)) return MACH_SEND_INVALID_RIGHT;
            mirrors.names.push_back(raw);
        }
        auto kr = ipc.send(bytes, auxiliary, timeout);
        if (mirrors.names.empty()) return kr;
        if (trace) std::fprintf(stderr, " ipc=local-send-mirrors count=%zu kr=%x", mirrors.names.size(), kr);
        // After a receive-right move retain backing only for a surviving
        // send-only alias. All failures, including queue waits, unwind now.
        if (!kr) for (auto name : moved) {
            if (!localSends.contains(name)) continue;
            const auto& source = sources.at(name);
            auto consumed = used.find(name);
            if (consumed != used.end() && source.sends <= consumed->second) continue;
            auto mirror = std::ranges::find(mirrors.names, source.shared);
            if (mirror != mirrors.names.end()) *mirror = 0;
        }
        return kr;
    }

    SendWait(SessionIpc& session, const ReceivePlan& receive) : ipc(session), plan(receive) {}
    ~SendWait() {
        for (auto [_, raw] : exports) ipc.call(SessionIpc::destroy, raw);
    }
};
std::deque<std::unique_ptr<SendWait>> senders;
Clock::time_point sendPoll = Clock::time_point::max();

bool canHoldSend(const SendWait& packet) const {
    // Bound every retained resource independently of guest thread count.
    if (senders.size() >= 64) return false;
    size_t surfaceBytes = packet.surfaceBytes;
    size_t payload = packet.total, sections = packet.snapshots.size(), aliases = packet.exports.size();
    for (auto& pending : senders) {
        payload += pending->total;
        surfaceBytes += pending->surfaceBytes;
        sections += pending->snapshots.size();
        aliases += pending->exports.size();
    }
    return payload <= maxSessionPayload && surfaceBytes <= maxSurfaceBatch &&
           sections <= maxSessionSections && aliases <= 256;
}

uint32_t anonymousHandoff(const idroid::ipc::MsgArgs& m, Bytes bytes) const {
    using namespace idroid::ipc;
    // libxpc can construct both ends with MPO_ANONYMOUS_SERVICE. Only
    // bind the freshly exported receive right, never a claimed listener
    // from the message body. WSM verifies the destination send right and
    // the service object declared by PID 1. A failed send drops the export.
    uint32_t anonymousPeer = 0;
    // w00t ends after the two descriptors. wINt appends connection properties.
    const bool handshake = (m.id == 0x77303074 && bytes.size() == 52) ||
                           (m.id == 0x77494e74 && bytes.size() == 104);
    if (systemTransport() && (m.bits & 0xffff) == copySend && (m.bits & complexMessage) &&
        handshake && field<uint32_t>(bytes.data() + 24) == 2 &&
        bytes[38] == moveReceive && !bytes[39] &&
        (bytes[50] == makeSend || bytes[50] == copySend) && !bytes[51]) {
        auto peerName = field<uint32_t>(bytes.data() + 28);
        auto callback = field<uint32_t>(bytes.data() + 40);
        if (peerName != callback && peerName != m.remote && callback != m.remote &&
            canReceive(peerName) && canReceive(callback)) {
            const auto& server = ports.at(peerName);
            const auto& client = ports.at(callback);
            if (server.anonymousConnection && client.anonymousConnection && !server.shared && !client.shared &&
                server.movable && !client.movable && server.guarded && client.guarded &&
                server.strict && client.strict && server.context == client.context) anonymousPeer = peerName;
        }
    }

    return anonymousPeer;
}

// For a process calling its own listener, MAKE_SEND may only exist in
// the local port table. Mirror one reference for the WSM identity check.
bool bindServiceConnection(uint32_t raw, const Port& listener) {
    using namespace idroid::ipc;
    const auto service = listener.shared;
    if (!service || !listener.sends) return false;
    if (session.servicePort(SessionIpc::ServicePort::bindConnection, raw, service)) return true;
    if (listener.transit || session.call(SessionIpc::type, service) != TYPE_RECEIVE ||
        session.call(SessionIpc::insert, service)) return false;
    const bool bound = session.servicePort(SessionIpc::ServicePort::bindConnection, raw, service);
    session.call(SessionIpc::release, service);
    return bound;
}

void bindLocalHandoff(uint32_t name, uint32_t destination) {
    auto& listener = ports.at(destination);
    auto& peer = ports.at(name);
    if (!listener.shared || !listener.sends || listener.transit || peer.shared) return;
    auto raw = session.call(SessionIpc::allocate);
    if (raw) {
        if (bindServiceConnection(raw, listener) &&
            (!peer.sends || !session.call(SessionIpc::insert, raw)) &&
            !session.call(SessionIpc::limit, raw, peer.limit))
            peer.shared = raw;
        else session.call(SessionIpc::destroy, raw);
    }
    if (trace) std::fprintf(stderr, " ipc=local-connection name=%x listener=%x bound=%d",
                            name, destination, bool(peer.shared));
}

bool canTransferReceiver(const Port& port, uint32_t consumed) const {
    if (!port.movable || !port.queue.empty()) return false;
    if (port.inFlight == unsigned(port.watchPid != 0)) return true;
    // A launch watch and outstanding send copies can coexist. Keep a
    // backed local alias for those copies after handing off the receiver.
    return systemTransport() && port.watchPid && port.inFlight > 1 &&
           port.sends > consumed && !port.reservedReplies && !port.queuedOnce;
}

// A task can keep send-once names after giving away a receive right.
// Back each alias with a distinct WSM right while we still own the
// receiver. Recompute on retry: another thread may have used or made an
// alias while this send was blocked. No temporary right survives a wait.
uint32_t enqueueShared(SendWait& packet, std::vector<uint8_t>& aux, uint32_t timeout) {
    if (packet.moved.empty() || sendOnce.empty() || !systemTransport())
        return packet.enqueue(aux, timeout, trace);
    struct Mirror { uint32_t name, receiver, raw; };
    struct Pending {
        SessionIpc& ipc;
        std::vector<Mirror> aliases;
        ~Pending() {
            // An ordinary release would deliver a spurious notification 71.
            for (auto m : aliases) ipc.call(SessionIpc::cancelExtractOnce, m.receiver, m.raw);
        }
    } pending{session, {}};
    for (auto [name, target] : sendOnce) {
        if (std::ranges::find(packet.moved, target) == packet.moved.end()) continue;
        if (pending.aliases.empty() && session.call(SessionIpc::supportsOnceHandoff) != 1)
            return idroid::ipc::MACH_SEND_INVALID_RIGHT;
        auto receiver = packet.exports.contains(target) ? packet.exports.at(target) : ports.at(target).shared;
        auto raw = session.call(SessionIpc::extractOnce, receiver);
        if (!raw) return idroid::ipc::MACH_SEND_INVALID_RIGHT;
        pending.aliases.push_back({name, receiver, raw});
    }
    auto kr = packet.enqueue(aux, timeout, trace);
    if (kr) return kr;
    // commitShared may retire the original receive name entirely. The
    // aliases keep their guest names but now address the remote queue.
    for (auto m : pending.aliases) {
        sendOnce.erase(m.name);
        sessionOnce.emplace(m.name, SessionReply{m.raw});
    }
    pending.aliases.clear();
    return success;
}

// XNU's ipc_kmsg_copyout_pseudo returns a virtual copy to the sender on
// timeout. The sender can release its encoder storage before retrying.
// A retry that already owns the mapping keeps it until enqueue succeeds.
template<class Guest>
static uint32_t returnBorrowedCopies(Guest& guest, const SendWait& packet) {
    constexpr uint32_t vmSpace = 0x1000; // MACH_MSG_VM_SPACE
    uint32_t result = idroid::ipc::MACH_SEND_TIMED_OUT;
    for (const auto& copy : packet.borrowed) {
        std::array<uint8_t, 16> desc;
        // A different thread may have repurposed a parked send buffer.
        if (!guest.copyIn(copy.descriptor, desc.data(), desc.size()) || desc != copy.original ||
            !guest.accessible(copy.descriptor, desc.size(), 2)) {
            result |= vmSpace;
            continue;
        }
        const auto size = field<uint32_t>(desc.data() + 12);
        auto data = static_cast<const uint8_t*>(packet.snapshots[copy.snapshot].get());
        if (mapPayload(guest, desc.data(), {data, size})) {
            result |= vmSpace;
            continue;
        }
        if (!guest.copyOut(copy.descriptor, desc.data(), desc.size())) {
            guest.machChange({idroid::ipc::kTaskName, field<uint64_t>(desc.data()), size}, true);
            result |= vmSpace;
        }
    }
    return result;
}

template<class Guest>
std::optional<uint32_t> sendShared(Guest& guest, idroid::ipc::MsgArgs m, std::optional<uint32_t> count,
                                   std::vector<uint8_t>& aux, const ReceivePlan& plan) {
    using namespace idroid::ipc;
    auto dest = m.bits & 255;
    auto local = (m.bits >> 8) & 255;
    auto once = sessionOnce.find(m.remote);
    uint32_t target;
    if (once != sessionOnce.end()) {
        if (dest != 18) return MACH_SEND_INVALID_RIGHT;
        target = once->second.raw;
    } else {
        auto& p = ports.at(m.remote);
        if (!p.sends || (dest != copySend && dest != moveSend)) return MACH_SEND_INVALID_RIGHT;
        target = p.shared;
    }
    // QuartzCore replies on a send-once right with MOVE_SEND on a
    // MACH_PORT_NULL reply field. Preserve its type, but export no right.
    const bool typedNull = once != sessionOnce.end() && !m.local &&
                           m.bits == ((moveSend << 8) | 18u) && systemTransport();
    if (!typedNull && local != (m.local ? 21u : 0u)) return MACH_SEND_INVALID_HEADER;
    auto packet = std::make_unique<SendWait>(session, plan);
    auto& bytes = packet->bytes;
    bytes.resize(m.send_size);
    if (!guest.copyIn(m.buf, bytes.data(), bytes.size())) return MACH_SEND_INVALID_DATA;

    auto anonymousPeer = anonymousHandoff(m, bytes);
    // Allocate counterparts only for explicitly transferred receive rights
    // and callbacks. Keep changes private until WSM accepts the message.
    auto& exports = packet->exports;
    auto exportPort = [&](uint32_t name, bool copyExisting = false) -> uint32_t {
        if (name == m.remote || !ports.contains(name)) return 0;
        auto& port = ports.at(name);
        if (!canReceive(name)) {
            // A local port-destroyed notification holds the receive right
            // until copyout. Existing sends survive that interval. Do not
            // expose the receiver or manufacture rights from its name.
            if (!copyExisting || !systemTransport() || !port.sends ||
                !port.transit || port.transit == UINT32_MAX) return 0;
            const auto carrier = ports.find(port.transit);
            if (carrier == ports.end() || !std::ranges::any_of(carrier->second.queue,
                [name](const Envelope& e) {
                    return e.backupNotification && e.bytes.size() == 40 &&
                           field<uint32_t>(e.bytes.data() + 28) == name;
                })) return 0;
        }
        packet->sources[name] = {port.shared, port.transit, port.sends};
        if (port.shared) return port.shared;
        if (timers.contains(name) || port.published || port.connectionFor ||
            connections.contains(name) || (trustServer && (name == peer || name == answer))) return 0;
        if (exports.contains(name)) return exports.at(name);
        auto raw = session.call(SessionIpc::allocate);
        if (!raw) return 0;
        exports[name] = raw;
        if (name == anonymousPeer) {
            bool bound = session.servicePort(SessionIpc::ServicePort::bindConnection, raw, target);
            if (trace) std::fprintf(stderr, " ipc=anonymous-connection name=%x listener=%x bound=%d",
                                    name, m.remote, bound);
        }
        // Only the authenticated launchd can create a service. Record this on
        // the underlying right before *either* kind of right leaves PID 1.
        if (serviceLauncher && selfPid == 1 && port.launchGuard && systemTransport()) {
            bool declared = session.servicePort(SessionIpc::ServicePort::declare, raw);
            if (trace) std::fprintf(stderr, " ipc=service-port name=%x declared=%d", name, declared);
        }
        if (port.sends && session.call(SessionIpc::insert, raw)) return 0;
        if (port.limit) session.call(SessionIpc::limit, raw, port.limit);
        return raw;
    };
    uint32_t reply = m.local ? exportPort(m.local) : 0;
    if (m.local && !reply) return MACH_SEND_INVALID_RIGHT;
    Header h{(m.bits & complexMessage) | (local << 8) | (dest == moveSend ? copySend : dest),
             m.send_size, target, reply, 0, m.id};
    std::memcpy(bytes.data(), &h, sizeof h);
    auto& moved = packet->moved;
    auto& used = packet->used;
    auto& snapshots = packet->snapshots;
    std::vector<std::pair<uint64_t, uint32_t>> deallocate;
    auto& total = packet->total;
    if (dest == moveSend) ++used[m.remote];
    if (m.bits & complexMessage) {
        if (bytes.size() < 28) return sendTooSmall;
        auto n = field<uint32_t>(bytes.data() + 24);
        if (count && n != *count) return MACH_SEND_INVALID_DATA;
        auto rest = std::span(bytes).subspan(28);
        for (uint32_t i = 0; i < n; ++i) {
            auto d = takeDescriptor(rest);
            if (!d) return sendTooSmall;
            // Only describe the failed transfer. Neither OOL contents nor
            // private transport names belong in the guest trace.
            const auto disposition = unsigned(d[10]);
            auto rejected = [&](const char* reason) {
                if (measureSendFailures && failedTransfers < 64) {
                    ++failedTransfers;
                    std::fprintf(stderr, "mach-transfer-failure pid=%u id=%x index=%u disposition=%u reason=%s\n",
                                 selfPid, unsigned(m.id), i, disposition, reason);
                }
                if (trace) std::fprintf(stderr, " ipc=right-rejected index=%u disposition=%u reason=%s",
                                        i, disposition, reason);
                return MACH_SEND_INVALID_RIGHT;
            };
            if (d[11]) {
                if (trace && d[11] == 2)
                    std::fprintf(stderr, " ipc=ool-ports count=%u disposition=%u copy=%u deallocate=%u",
                                 field<uint32_t>(d + 12), unsigned(d[10]), unsigned(d[9]), unsigned(d[8]));
                if (d[11] == 2 && systemTransport() && !d[8] && !d[9] && d[10] == copySend) {
                    auto items = field<uint32_t>(d + 12);
                    if (items > 63 || bytes.size() + items * 12 > 65536) return sendTooLarge;
                    uint32_t array[63];
                    if (items && !guest.copyIn(field<uint64_t>(d), array, items * 4)) return sendInvalidMemory;
                    auto offset = size_t(d - bytes.data());
                    std::memset(d, 0, 16);
                    d[9] = 1;
                    d[10] = uint8_t(portArray | items);
                    d[11] = 1;
                    bytes.insert(bytes.begin() + offset + 16, items * 12, 0);
                    rest = std::span(bytes).subspan(offset + 16);
                    for (uint32_t j = 0; j < items; ++j) {
                        auto name = array[j];
                        // Arrays carry only ordinary send rights, not special
                        // kernel descriptors with their own translation.
                        if (name && name != UINT32_MAX && !ports.contains(name) && !deadNames.contains(name))
                            return rejected("array-name");
                        std::memcpy(rest.data() + j * 12, &name, 4);
                        rest[j * 12 + 10] = copySend;
                    }
                    n += items;
                    auto size = uint32_t(bytes.size());
                    std::memcpy(bytes.data() + 24, &n, 4);
                    std::memcpy(bytes.data() + 4, &size, 4);
                    continue;
                }
                if ((d[11] != 1 && d[11] != 3) || d[8] > 1 || d[9] > 1) return sendInvalidType;
                auto length = field<uint32_t>(d + 12);
                if (length > maxSessionPayload - total || snapshots.size() >= maxSessionSections)
                    return sendTooLarge;
                auto source = field<uint64_t>(d);
                uint64_t temporary = 0;
                if (length) {
                    if (!guest.accessible(source, length, 1, d[8] != 0)) return sendInvalidMemory;
                    auto view = session.mapping(temporary, length);
                    if (!view || !guest.copyIn(source, view.get(), length)) return sendInvalidMemory;
                    if (!d[8] && d[9] == 1) {
                        // Prior descriptors may have expanded on the wire.
                        // The trailing bytes still match the original message.
                        auto& copy = packet->borrowed.emplace_back();
                        copy.descriptor = m.buf + m.send_size - rest.size() - copy.original.size();
                        copy.snapshot = snapshots.size();
                        std::memcpy(copy.original.data(), d, copy.original.size());
                    }
                    snapshots.push_back(std::move(view));
                    total += length;
                    if (d[8]) deallocate.emplace_back(source, length);
                }
                // Never publish a guest pointer. The private snapshot is
                // already safe to share, even for a physical copy request.
                std::memcpy(d, &temporary, 8);
                d[8] = 0;
                d[9] = 1;
                d[10] = 0;
                continue;
            }
            auto name = field<uint32_t>(d);
            if (!name || name == UINT32_MAX) {
                if (!emptyPortDisposition(d[10])) return rejected("empty-disposition");
                continue;
            }
            // If the guest has already observed the death, there is no
            // longer a WSM alias. COPY_SEND preserves the dead-name urefs.
            // Death of a still-exported alias is handled at WSM enqueue.
            if (systemTransport() && d[10] == copySend && deadNames.contains(name)) {
                std::memset(d, 0xff, 4);
                d[10] = moveSend;
                continue;
            }
            if (d[10] == 18 && systemTransport()) {
                // A local send-once name is not a WSM name. Export the
                // receiver and let WSM make exactly one right on enqueue.
                auto alias = sendOnce.find(name);
                if (alias == sendOnce.end()) return rejected("missing-once");
                if (!packet->localOnce.emplace(name, alias->second).second) return rejected("duplicate-once");
                auto raw = exportPort(alias->second);
                if (!raw) return rejected("once-receiver");
                std::memcpy(d, &raw, 4);
                d[10] = 21;
                continue;
            }
            const bool bank = name == KernelMessages::taskVoucher;
            auto peer = peerTaskNames.find(name);
            uint8_t marker = 0;
            if (auto it = memoryEntries.find(name); bank || name == restrictedName ||
                semaphores.contains(name) || it != memoryEntries.end() || peer != peerTaskNames.end()) {
                if (peer != peerTaskNames.end()) {
                    if (d[10] != copySend) return rejected("task-name-disposition");
                    auto reply = once == sessionOnce.end() ? nullptr : &once->second;
                    marker = taskNameMarker(name, peer->second.target, reply);
                    if (!marker) return rejected("task-name-broker");
                } else {
                    auto send = kernelSends.find(name);
                    if (send == kernelSends.end() || send->second <= used[name] ||
                        (d[10] != moveSend && d[10] != copySend)) return rejected("kernel-right");
                    if (d[10] == moveSend) ++used[name];
                }
                if (bytes.size() > 65536 - 4) return sendTooLarge;
                auto offset = size_t(d - bytes.data());
                bytes.insert(bytes.begin() + offset + 12, 4, 0);
                d = bytes.data() + offset;
                rest = std::span(bytes).subspan(offset + 16);
                if (peer != peerTaskNames.end()) {
                    const auto& target = peer->second.target;
                    constexpr uint32_t length = sizeof target;
                    if (length > maxSessionPayload - total || snapshots.size() >= maxSessionSections)
                        return sendTooLarge;
                    uint64_t temporary = 0;
                    auto view = session.mapping(temporary, length);
                    if (!view) return sendInvalidMemory;
                    std::memcpy(view.get(), &target, length);
                    snapshots.push_back(std::move(view));
                    packet->brokerCopies.emplace(name, target);
                    total += length;
                    std::memcpy(d, &temporary, 8);
                    d[8] = 0;
                    d[9] = 1;
                    d[10] = marker;
                    d[11] = 1;
                    std::memcpy(d + 12, &length, 4);
                    if (trace) std::fprintf(stderr, " ipc=broker-task-copy pid=%u version=%u",
                                            target.identity.pid, target.identity.version);
                    continue;
                }
                if (name == restrictedName || bank) {
                    if (!systemTransport() || !publishedImage) return rejected("unpublished");
                    if (bank) {
                        if (selfPid <= 1 || !kernel.auditVersion) return rejected("bank-identity");
                        packet->bankGeneration = bankGeneration;
                        packet->bankVersion = kernel.auditVersion;
                    }
                    std::memset(d, 0, 12);
                    d[9] = 1;
                    d[10] = bank ? senderBankQuery : senderTaskName;
                    d[11] = 1;
                    continue;
                }
                if (auto found = semaphores.find(name); found != semaphores.end()) {
                    if (!systemTransport() || !publishedImage || !session.semaphoreView())
                        return rejected("semaphore-bridge");
                    if (kPage > maxSessionPayload - total || snapshots.size() >= maxSessionSections)
                        return sendTooLarge;
                    auto& sem = *found->second;
                    if (!exportSemaphore(sem)) return sendInvalidMemory;
                    snapshots.push_back(sem.page);
                    total += kPage;
                    constexpr uint32_t length = kPage;
                    std::memcpy(d, &sem.address, 8);
                    d[8] = 0;
                    d[9] = 1;
                    d[10] = entrySemaphore;
                    d[11] = 1;
                    std::memcpy(d + 12, &length, 4);
                    continue;
                }
                const auto& entry = it->second;
                if (entry.directory && (!systemTransport() || !publishedImage)) return rejected("directory-fileport");
                if (entry.policy.state && (!systemTransport() || !publishedImage || !entry.policy.transport))
                    return rejected("policy-fileport");
                // Transporting a live alias requires a shared section at
                // both endpoints. A copied payload would lose coherence.
                if (!entry.shared.empty() && !entry.sessionAddress) return sendInvalidMemory;
                if (entry.surface && (!systemTransport() || !publishedImage))
                    return rejected("surface");
                const bool named = entry.purge && entry.purge->prefix;
                auto length = uint32_t(entry.size() + (named || entry.dataOffset ? kPage : 0));
                auto& charged = entry.surface ? packet->surfaceBytes : total;
                auto limit = entry.surface ? maxSurfaceBatch : maxSessionPayload;
                if (length > maxSessionPayload || length > limit - charged ||
                    snapshots.size() + (entry.fileTail ? 2 : 1) > maxSessionSections) return sendTooLarge;
                uint64_t temporary = entry.sessionAddress;
                if (entry.policy.state) {
                    temporary = entry.policy.transport;
                    snapshots.push_back(entry.policy.state);
                } else if (entry.surface) {
                    temporary = entry.surface->address;
                    auto backing = temporary ? entry.surface->view :
                        session.stageSurface(entry.surface->view, length, temporary);
                    if (!backing) return rejected("surface-lease");
                    snapshots.push_back(std::move(backing));
                } else if (temporary) {
                    snapshots.push_back(entry.fileTransport ? entry.fileTransport : entry.shared.front());
                } else {
                    auto view = session.mapping(temporary, length);
                    if (!view) return sendInvalidMemory;
                    std::memcpy(view.get(), entry.bytes.data(), length);
                    snapshots.push_back(std::move(view));
                }
                charged += length;
                if (entry.fileTail) {
                    if (bytes.size() > 65536 - 16) return sendTooLarge;
                    auto tailAddress = readerAddress(entry.fileTail, kPage, 0);
                    if (!tailAddress || !entry.fileTransport || length <= kPage) return sendInvalidMemory;
                    length -= kPage;
                    snapshots.push_back(entry.fileTail);
                    bytes.insert(bytes.begin() + offset + 16, 16, 0);
                    d = bytes.data() + offset;
                    auto extra = d + 16;
                    const uint32_t page = kPage;
                    std::memcpy(extra, &tailAddress, 8);
                    extra[9] = 1;
                    extra[10] = entryFileTail;
                    extra[11] = 1;
                    std::memcpy(extra + 12, &page, 4);
                    rest = std::span(bytes).subspan(offset + 32);
                    ++i;
                    ++n;
                    auto size = uint32_t(bytes.size());
                    std::memcpy(bytes.data() + 24, &n, 4);
                    std::memcpy(bytes.data() + 4, &size, 4);
                }
                std::memcpy(d, &temporary, 8);
                d[8] = 0;
                d[9] = 1;
                d[10] = entry.directory ? entryDirectory : entry.policy.state ? entryPolicy :
                        entry.surface ? entrySurface : named ? entryNamed :
                        !entry.sessionAddress ? uint8_t(entrySnapshot | entry.protection) :
                        entry.fileTransport ? entryFileReader : entry.dataOffset ? entryDisplacedReader :
                        entry.protection == 3 ? entryReadWrite : entryReader;
                d[11] = 1;
                std::memcpy(d + 12, &length, 4);
                continue;
            }
            if (!ports.contains(name)) {
                // Classify rejected rights without exposing local port names.
                auto kind = !kernelSends.contains(name) ? "unknown" :
                    bankViews.contains(name) ? "bank-view" :
                    ioObjects.contains(name) ? "io-object" :
                    name == idroid::ipc::kTaskName ? "task-self" :
                    name == idroid::ipc::kHostName ? "host" :
                    isSelfThread(name) ? "thread-self" :
                    kernel.serviceEndpoint(name) ? "service" : "kernel";
                if (trace) std::fprintf(stderr, " ipc=unsupported-descriptor kind=%s disposition=%u", kind, unsigned(d[10]));
                return rejected(kind);
            }
            auto& port = ports.at(name);
            uint32_t raw = port.shared;
            // A direct MAKE_SEND_ONCE descriptor carries the receive name.
            // As for header replies, WSM creates the right at enqueue. No
            // existing local send-once alias is consumed in commitShared.
            if (d[10] == moveReceive || d[10] == makeSend || (d[10] == 21 && systemTransport())) {
                if (d[10] == moveReceive) {
                    if (!canTransferReceiver(port, 0)) {
                        if (trace) std::fprintf(stderr, " receive-right=%x movable=%d queued=%zu refs=%u watch=%u",
                            name, port.movable, port.queue.size(), port.inFlight, port.watchPid);
                        return rejected("immovable-receive");
                    }
                    moved.push_back(name);
                }
                raw = exportPort(name);
            } else if (d[10] == copySend || d[10] == moveSend) {
                if (port.sends <= used[name]) return rejected("send-refs");
                if (d[10] == moveSend) ++used[name];
                d[10] = copySend;
                if (!raw) raw = exportPort(name, disposition == copySend);
            } else return rejected("disposition");
            if (!raw) return rejected("export");
            // While a local queue holds the receiver, its existing send
            // urefs are still usable. UINT32_MAX denotes a remote owner.
            if (port.shared && port.sends && systemTransport() && port.transit != UINT32_MAX &&
                (!port.transit || ports.contains(port.transit)) &&
                (d[10] == copySend || d[10] == moveReceive)) {
                packet->sources[name] = {port.shared, port.transit, port.sends};
                packet->localSends.insert(name);
            }
            std::memcpy(d, &raw, 4);
        }
    }
    for (auto [_, targetName] : packet->localOnce)
        if (std::ranges::find(moved, targetName) != moved.end()) return MACH_SEND_INVALID_RIGHT;
    // Later descriptors can consume the last visible send reference.
    for (auto name : moved)
        if (used.contains(name) && !canTransferReceiver(ports.at(name), used.at(name)))
            return MACH_SEND_INVALID_RIGHT;
    // The private WSM kernel snapshots the authenticated task at enqueue.
    // Do not put identity data in the guest-controlled auxiliary vector.
    // A full queue can belong to a service on another thread of this
    // same task. A blocking host call would prevent that thread running.
    // Never park a range that the guest could unmap and reuse meanwhile.
    const bool timed = m.options & 0x10;
    const auto timeoutMs = uint32_t(m.timeout_ms);
    const bool park = (!timed || timeoutMs) && systemTransport() &&
                      once == sessionOnce.end() && deallocate.empty() &&
                      guest.memory.hasThreadPointer() && canHoldSend(*packet);
    if (park && timed) packet->deadline = messageDeadline(timeoutMs);
    // A parked send only probes WSM. A synchronous send passes its guest
    // timeout to a host API whose millisecond count is limited to 32 bits.
    uint32_t timeout = 0;
    if (!park && timed && timeoutMs)
        timeout = boundedSendWait(timeoutMs, Clock::now(), executionDeadline);
    auto kr = enqueueShared(*packet, aux, timeout);
    if (trace && kr == MACH_SEND_INVALID_RIGHT) std::fprintf(stderr, " ipc=right-rejected reason=transport");
    if (kr == MACH_SEND_TIMED_OUT && park && Clock::now() < packet->deadline) {
        for (auto [name, _] : used) {
            if (name == restrictedName || name == KernelMessages::taskVoucher || semaphores.contains(name) || memoryEntries.contains(name))
                continue;
            const auto& port = ports.at(name);
            packet->sources[name] = {port.shared, port.transit, port.sends};
        }
        packet->aux = std::move(aux);
        sendPoll = std::min(sendPoll, packet->deadline);
        packet->retryBy = Clock::now() + std::chrono::milliseconds(24);
        senders.push_back(std::move(packet));
        sendPoll = std::min(sendPoll, Clock::now() + std::chrono::milliseconds(3));
        return std::nullopt;
    }
    if (kr == MACH_SEND_TIMED_OUT) return returnBorrowedCopies(guest, *packet);
    if (kr) return kr;
    for (auto [source, length] : deallocate)
        guest.machChange({kTaskName, source, length}, true);
    commitShared(*packet);
    return success;
}

void commitShared(SendWait& packet) {
    for (auto [name, _] : packet.localOnce) {
        sendOnce.erase(name);
        nameGone(name, false);
    }
    for (auto [name, raw] : packet.exports) ports.at(name).shared = raw;
    packet.exports.clear();
    for (auto name : packet.moved) {
        leaveSets(name);
        auto& p = ports.at(name);
        if (p.watchPid) {
            p.watchPid = 0;
            --p.inFlight;
        }
        p.transit = UINT32_MAX;
        p.pendingMessages = 0;
        p.context = 0;
        p.guarded = p.strict = false;
        if (!p.sends) {
            // WSM already transferred the last right. It may now be in
            // another task, so do not destroy that underlying port.
            p.shared = 0;
            destroy(name);
        }
    }
    for (auto [name, n] : packet.used) {
        if (name == restrictedName || name == KernelMessages::taskVoucher || semaphores.contains(name) || memoryEntries.contains(name)) {
            auto& refs = kernelSends.at(name);
            refs -= n;
            if (!refs) {
                nameGone(name, false);
                kernelSends.erase(name);
                if (name == restrictedName && !queuedTaskNames) restrictedName = 0;
                else if (memoryEntries.contains(name)) collectEntry(name);
                else collectSemaphore(name);
            }
            continue;
        }
        auto& port = ports.at(name);
        port.sends -= n;
        if (!port.sends && !port.inFlight && port.transit == UINT32_MAX) destroy(name);
    }
    auto remote = packet.plan.wait.message.remote;
    if (sessionOnce.erase(remote)) nameGone(remote, false);
    sessionPoll = Clock::now();
}

uint32_t retryShared(SendWait& packet) {
    using namespace idroid::ipc;
    auto remote = packet.plan.wait.message.remote;
    if (sessionDisconnected || !sharedSendTarget(remote) || !ports.contains(remote) ||
        !ports.at(remote).sends || ports.at(remote).shared != field<uint32_t>(packet.bytes.data() + 8))
        return MACH_SEND_INVALID_DEST;
    if (packet.bankVersion && (!publishedImage || !systemTransport() ||
        kernel.auditVersion != packet.bankVersion || bankGeneration != packet.bankGeneration))
        return MACH_SEND_INVALID_RIGHT;
    for (auto& [name, target] : packet.brokerCopies)
        if (!taskNameMarker(name, target)) return MACH_SEND_INVALID_RIGHT;
    // Another guest thread may have destroyed, transferred or exported a
    // right while this thread slept. Never apply stale changes after enqueue.
    for (auto [name, target] : packet.localOnce) {
        auto once = sendOnce.find(name);
        if (once == sendOnce.end() || once->second != target) return MACH_SEND_INVALID_RIGHT;
    }
    for (auto [name, source] : packet.sources) {
        auto it = ports.find(name);
        if (it == ports.end() || it->second.shared != source.shared ||
            it->second.transit != source.transit || it->second.sends != source.sends)
            return MACH_SEND_INVALID_RIGHT;
    }
    for (auto [name, n] : packet.used) {
        if (packet.sources.contains(name)) continue;
        auto send = kernelSends.find(name);
        if ((name != restrictedName && name != KernelMessages::taskVoucher &&
             !semaphores.contains(name) && !memoryEntries.contains(name)) || send == kernelSends.end() ||
            !send->second || send->second < n) return MACH_SEND_INVALID_RIGHT;
    }
    for (auto name : packet.moved) {
        auto& port = ports.at(name);
        if (!canTransferReceiver(port, packet.used.contains(name) ? packet.used.at(name) : 0))
            return MACH_SEND_INVALID_RIGHT;
    }
    return enqueueShared(packet, packet.aux, 0);
}

template<class Guest, class Notify>
void pollSenders(Guest& guest, Notify& notify) {
    if (senders.empty() || (!sessionDisconnected && Clock::now() < sendPoll)) return;
    sendPoll = Clock::time_point::max();
    for (auto it = senders.begin(); it != senders.end();) {
        auto& packet = **it;
        // Never enqueue an expired packet, even if space became available
        // while this task was descheduled. Receive time starts at enqueue.
        bool expired = Clock::now() >= packet.deadline;
        auto kr = expired ? returnBorrowedCopies(guest, packet) : retryShared(packet);
        if (!expired && kr == idroid::ipc::MACH_SEND_TIMED_OUT) {
            packet.retryBy = Clock::now() + std::chrono::milliseconds(24);
            sendPoll = std::min(sendPoll, packet.deadline);
            ++it;
            continue;
        }
        auto plan = packet.plan;
        if (trace) std::fprintf(stderr, " ipc=send port=%x id=%x size=%u kr=%x",
                               plan.wait.message.remote, plan.wait.message.id, plan.wait.message.send_size, kr);
        if (!kr) commitShared(packet);
        else armOnTimeout(plan.wait.message, kr);
        it = senders.erase(it);
        if (kr) notify(plan.wait.thread, kr);
        else if (auto result = finishMessage(guest, plan)) notify(plan.wait.thread, *result);
    }
    if (!senders.empty()) sendPoll = std::min(sendPoll, Clock::now() + std::chrono::milliseconds(3));
}

// A subscription controls notification delivery, not whether a port dies.
// Resolve unmonitored rights on use instead of polling every name on a timer.
void refreshSharedName(uint32_t name) {
    if (auto once = sessionOnce.find(name); once != sessionOnce.end()) {
        if (session.call(SessionIpc::type, once->second.raw) == idroid::ipc::TYPE_DEAD_NAME) {
            session.call(SessionIpc::release, once->second.raw);
            sessionOnce.erase(once);
            deadNames[name] = 1;
            nameGone(name, true);
        }
        return;
    }
    auto p = ports.find(name);
    if (p != ports.end() && p->second.shared && p->second.transit == UINT32_MAX &&
        session.call(SessionIpc::type, p->second.shared) == idroid::ipc::TYPE_DEAD_NAME)
        destroy(name);
}

// Collect only subscribed send-once names. Keep this phase before the
// receive snapshot: posting a dead-name notice can fill a local queue.
bool pollWatchedReplies(Clock::time_point next, bool batchTypes) {
    if (sessionOnce.empty() || deathNotices.empty()) return false;
    constexpr auto limit = SessionIpc::maxStatuses;
    uint32_t names[limit], raw[limit], fields[limit], rows[2 * limit];
    uint32_t count = 0;
    bool watched = false;
    auto flush = [&] {
        // A directed receive or an older bridge keeps scalar resolution.
        // Recheck dead candidates on use before releasing the raw right.
        const bool snapshot = batchTypes && count > 1 && session.bootPoll(raw, fields, rows, count);
        if (batchTypes && count > 1 && !snapshot) batchTypes = false;
        for (uint32_t i = 0; i < count; ++i) {
            if (!snapshot || rows[2*i] == idroid::ipc::TYPE_DEAD_NAME)
                refreshSharedName(names[i]);
        }
        count = 0;
    };
    for (auto it = sessionOnce.begin(); it != sessionOnce.end();) {
        auto current = it++;
        if (!deathNotices.contains(current->first)) continue;
        if (!watched) {
            watched = true;
            sessionPoll = next;
        }
        if (activeCadence.enabled) ++activeCadence.onceQueries;
        if (!batchTypes) {
            refreshSharedName(current->first);
            continue;
        }
        names[count] = current->first;
        raw[count] = current->second.raw;
        fields[count++] = SessionIpc::rightType;
        if (count == limit) flush();
    }
    if (count) flush();
    return watched;
}

bool canPollQueue(const Port& port) const {
    return !port.transit && port.queue.empty() && queued + 65536 + 1024 <= maxQueuedBytes &&
           pendingSessionBytes <= maxSessionPayload;
}

struct BootWatch { uint32_t name; bool armed; Port* port; };
struct ParkedWatch {
    uint32_t name = 0;
    bool registered = false, retryNow = false;
};

bool checkBootQueues(std::span<BootWatch> batch, std::vector<uint32_t>& dead, bool& stable,
                     bool first, bool& wakeOnly, ParkedWatch& parked) {
    bool idle = true;
    if (activeCadence.enabled) {
        ++activeCadence.batches;
        activeCadence.watched += batch.size();
    }
    uint32_t names[SessionIpc::maxBootPoll], fields[SessionIpc::maxBootPoll], counts[2 * SessionIpc::maxBootPoll];
    const bool armDepth = idleBootPolling && !activeCadence.enabled && queueCadence.quiet == 7 &&
                          session.wakeEvent() && session.supportsDepthWatch();
    for (size_t i = 0; i < batch.size(); ++i) {
        const auto& port = *batch[i].port;
        names[i] = port.shared;
        fields[i] = port.transit == UINT32_MAX ? (batch[i].armed ?
            (idleBootPolling && session.wakeEvent() && session.supportsSendWatch() ?
                SessionIpc::watchSendReadiness : SessionIpc::sendReadiness) : SessionIpc::rightType) :
            !port.sends && !port.inFlight && port.noSenders ? SessionIpc::queueAndSenders : SessionIpc::queueDepth;
        if (armDepth && fields[i] == SessionIpc::queueDepth) fields[i] = SessionIpc::watchQueueDepth;
    }
    const bool timed = trace && activeCadence.enabled;
    const auto start = timed ? Clock::now() : Clock::time_point{};
    bool mixed = session.bootPoll(names, fields, counts, uint32_t(batch.size()));
    if (!mixed && armDepth && std::count(fields, fields + batch.size(), SessionIpc::watchQueueDepth)) {
        // A newer bridge may be talking to an older session server.
        std::replace(fields, fields + batch.size(), SessionIpc::watchQueueDepth, SessionIpc::queueDepth);
        mixed = session.bootPoll(names, fields, counts, uint32_t(batch.size()));
        wakeOnly = false;
    }
    if (timed) {
        auto& cost = first ? activeCadence.first : activeCadence.extra;
        ++cost.calls;
        cost.elapsedUs += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
        cost.failed += !mixed;
        activeCadence.senderQueries += std::count(fields, fields + batch.size(), SessionIpc::queueAndSenders);
    }
    // Older bridges report zero for send-only names. Query their type separately.
    const bool snapshot = mixed || (batch.size() > 1 && session.bootStatuses(names, counts, uint32_t(batch.size())));
    for (size_t i = 0; i < batch.size(); ++i) {
        auto& port = *batch[i].port;
        const bool checkSend = fields[i] == SessionIpc::sendReadiness || fields[i] == SessionIpc::watchSendReadiness;
        const bool depthArmed = mixed && fields[i] == SessionIpc::watchQueueDepth && counts[2*i + 1] == 2;
        if (!depthArmed && fields[i] != SessionIpc::queueDepth && fields[i] != SessionIpc::watchSendReadiness)
            wakeOnly = false;
        if (checkSend && parked.name && batch[i].name == parked.name && mixed) {
            parked.registered = fields[i] == SessionIpc::watchSendReadiness && counts[2*i + 1] == 2;
            // Destruction wakes the same event as a dequeue. Resolve a
            // revoked destination on this pass, before another timer sleep.
            parked.retryNow = counts[2*i + 1] == 1 || !(counts[2*i] & idroid::ipc::TYPE_SEND);
            if (!deathNotices.contains(parked.name) && !port.backup) {
                // The watch is private. It cannot post a guest SEND_POSSIBLE
                // notification or consume the send right.
                idle &= parked.registered;
                continue;
            }
        }
        if (checkSend) {
            // Only an acknowledged watch permits backoff. A wake merely triggers another snapshot.
            if (mixed && fields[i] == SessionIpc::watchSendReadiness && counts[2*i + 1] == 2)
                ++queueCadence.registered;
            else idle = false;
        }
        if (fields[i] == SessionIpc::rightType || checkSend) {
            auto type = mixed ? counts[2*i] : session.call(SessionIpc::type, port.shared);
            if (type == idroid::ipc::TYPE_DEAD_NAME) dead.push_back(batch[i].name);
            else if (mixed && checkSend && counts[2*i + 1] == 1)
                writable(batch[i].name);
            continue;
        }
        // An earlier NO_SENDERS in this batch can have filled a local queue.
        if (!canPollQueue(port)) {
            wakeOnly = false;
            continue;
        }
        const auto previousDepth = port.pendingMessages;
        port.pendingMessages = snapshot ? counts[2*i] : session.call(SessionIpc::queuedMessages, port.shared);
        // A queued head stays visible to readyQueue even if no guest thread
        // has elected to receive it yet. fetchSharedHead polls it directly.
        if (port.pendingMessages != previousDepth) idle = false;
        else if (port.pendingMessages) stable = true;
        if (port.pendingMessages && !depthArmed) wakeOnly = false;
        if (!port.pendingMessages && fields[i] == SessionIpc::queueAndSenders &&
            !port.sends && !port.inFlight && port.noSenders &&
            !(snapshot ? counts[2*i + 1] : session.call(SessionIpc::senders, port.shared))) {
            idle = false;
            notify(std::exchange(port.noSenders, 0u), 70, port.makeCount);
        }
    }
    return idle && mixed;
}

void pollShared(uint32_t requested = 0) {
    const auto now = Clock::now();
    if (!requested && now < sessionPoll) {
        // A runnable worker may never enter the scheduler's event wait.
        if (activeCadence.enabled) {
            if (!activeCadence.signalled(session.wakeEvent())) return;
        } else {
            if (!idleBootPolling || !queueCadence.signalled(now, session.wakeEvent())) return;
            ++queueCadence.wakes;
            queueCadence.reset();
        }
    }
    if (requested) queueCadence.reset();
    if (!requested) {
        activeCadence.cooling = false;
        sessionPoll = Clock::time_point::max();
    }
    auto next = now + std::chrono::milliseconds(3);
    std::vector<uint8_t> bytes, aux;
    std::vector<uint32_t> dead;
    const bool readiness = !requested && systemTransport() && session.queuedReceives();
    const bool watchedOnce = pollWatchedReplies(next, readiness);
    bool stable = false;
    // Active boot tasks can have large watch lists. Negotiate the
    // larger mixed snapshot without changing legacy status calls.
    std::array<BootWatch, SessionIpc::maxBootPoll> batch;
    const auto capacity = activeCadence.enabled ? SessionIpc::wideBootPoll().capacity : SessionIpc::maxStatuses;
    // Unwatched reply rights are resolved on use, never by this sweep.
    // Piggyback on the next normal mixed snapshot. Multiple parked sends
    // still use the original short cadence and preserve their retry order.
    ParkedWatch parked;
    if (!requested && idleBootPolling && !activeCadence.enabled && senders.size() == 1 && session.wakeEvent() &&
        session.queuedReceives() && session.supportsSendWatch()) {
        const auto& packet = *senders.front();
        auto remote = packet.plan.wait.message.remote;
        auto dest = ports.find(remote);
        if (dest != ports.end() && dest->second.sends && dest->second.transit == UINT32_MAX &&
            dest->second.shared && dest->second.shared == field<uint32_t>(packet.bytes.data() + 8))
            parked.name = remote;
    }
    bool idle = !watchedOnce && (senders.empty() || parked.name);
    bool firstBatch = true, wakeOnly = true;
    const auto registeredBefore = queueCadence.registered;
    size_t count = 0;
    // Both maps are ordered by the local name. Merge only while collecting
    // a batch: delivering SEND_POSSIBLE can erase a notice during a flush.
    auto notice = deathNotices.begin();
    auto watch = [&](uint32_t name, Port& port, bool armed = false) {
        batch[count++] = {name, armed, &port};
        if (count == capacity) {
            idle &= checkBootQueues(std::span(batch).first(count), dead, stable, firstBatch, wakeOnly, parked);
            notice = deathNotices.upper_bound(name);
            firstBatch = false;
            count = 0;
        }
    };
    for (auto it = requested ? ports.find(requested) : ports.begin(); it != ports.end();
         it = requested ? ports.end() : std::next(it)) {
        auto& [name, port] = *it;
        if (!port.shared) continue;
        if (name == inheritedNotificationService) {
            // A send-only grant may have no pending reply or dead-name request.
            // Check its pipe at the idle cadence so revocation is still observed.
            if (now >= inheritedNotificationPoll) {
                inheritedNotificationPoll = now + std::chrono::milliseconds(50);
                if (session.call(SessionIpc::type, port.shared) == idroid::ipc::TYPE_DEAD_NAME)
                    dead.push_back(name);
            }
            sessionPoll = std::min(sessionPoll, inheritedNotificationPoll);
        } else {
            sessionPoll = std::min(sessionPoll, next);
        }
        if (port.transit == UINT32_MAX) {
            if (!port.sends && !port.inFlight) dead.push_back(name);
            else if (readiness) {
                while (notice != deathNotices.end() && notice->first < name) ++notice;
                const bool subscribed = notice != deathNotices.end() && notice->first == name;
                if (port.backup || subscribed || name == parked.name)
                    watch(name, port, (subscribed && notice->second.armed) || (parked.name && name == parked.name));
            } else if ((port.backup || deathNotices.contains(name) || name == parked.name) &&
                       session.call(SessionIpc::type, port.shared) == idroid::ipc::TYPE_DEAD_NAME) {
                dead.push_back(name);
            }
            continue;
        }
        if (!canPollQueue(port)) {
            wakeOnly = false;
            continue;
        }
        // Readiness must not consume a boot service's first message.
        // The dispatcher transfers its queue together with the receive right.
        if (readiness) {
            watch(name, port);
            continue;
        }
        const auto pending = std::exchange(port.pendingMessages, 0u);
        auto kr = session.pollQueued(port.shared, bytes, aux);
        if (kr == idroid::ipc::MACH_RCV_TIMED_OUT) {
            if (!port.sends && !port.inFlight && port.noSenders &&
                !session.call(SessionIpc::senders, port.shared)) {
                if (trace) std::fprintf(stderr, " ipc=no-senders port=%x ", name);
                notify(std::exchange(port.noSenders, 0u), 70, port.makeCount);
            }
            continue;
        }
        if (kr) {
            if (trace) std::fprintf(stderr, " ipc=recv port=%x id=0 size=0 kr=%x", name, kr);
            continue;
        }
        auto size = uint32_t(bytes.size());
        auto id = field<uint32_t>(bytes.data() + 20);
        auto sender = session.call(SessionIpc::sender);
        BootAudit audit;
        if (session.bootSession() && sender) {
            audit = session.lastBootAudit();
            if (!audit.pid || !audit.version) throw std::runtime_error("missing audit identity on private boot message");
            if (id == 0x40000000) ++bootRequestCount;
            if (id == 0x20000000) ++bootReplyCount;
        }
        if (trace)
            std::fprintf(stderr, " ipc=recv port=%x id=%x size=%u kr=0 sender=%u ", name, id, size, sender);
        if (trace && audit.pid)
            std::fprintf(stderr, " audit-pid=%u audit-uid=%u audit-gid=%u audit-version=%u ",
                         audit.pid, audit.uid, audit.gid, audit.version);
        // Only decode the fixed, simple MIG error form of the display-list
        // reply. A successful receive does not imply that the RPC succeeded.
        if (trace && audit.pid && id == 0x9d8c && size == 36 &&
            !(field<uint32_t>(bytes.data()) & complexMessage) &&
            field<uint32_t>(bytes.data() + 24) == 0 && field<uint32_t>(bytes.data() + 28) == 1)
            std::fprintf(stderr, " display-list-kr=%d ", field<int32_t>(bytes.data() + 32));
        std::memcpy(bytes.data() + 12, &name, 4);
        if (trace && !aux.empty()) std::fprintf(stderr, " ipc=aux size=%zu ", aux.size());
        Envelope e{std::move(bytes), std::move(aux), 0, true};
        e.sender = Sender::session;
        e.senderTask = sender;
        e.bootAudit = audit;
        // WSM assigns monotonically increasing task IDs. A reused PID (even
        // with the same audit version) cannot revive a queued or old name.
        if (systemTransport() && sender && audit.pid > 1 &&
            (newestSenderTask.contains(audit.pid) || newestSenderTask.size() < 1024)) {
            auto& newest = newestSenderTask[audit.pid];
            newest = std::max(newest, sender);
        }
        const bool typedNull = systemTransport() &&
                               field<uint32_t>(e.bytes.data()) == ((18u << 8) | moveSend) &&
                               !field<uint32_t>(e.bytes.data() + 8);
        if (e.bytes[0] && e.bytes[0] != 18 && !typedNull)
            throw std::runtime_error("unsupported session reply disposition");
        auto n = descriptors(e);
        if (n) {
            size_t total = 0, surfaceBytes = 0, sections = 0;
            auto rest = std::span(e.bytes).subspan(28);
            auto importPort = [&](uint32_t raw, uint8_t disposition) {
                if (!raw || raw == UINT32_MAX) return raw;
                uint32_t alias = 0;
                for (auto& [a,p] : ports) if (p.shared == raw) { alias = a; break; }
                bool fresh = !alias;
                if (fresh) alias = create();
                if (!alias) throw std::runtime_error("shared Mach port quota exceeded");
                auto& p = ports.at(alias);
                p.shared = raw;
                if (disposition == moveReceive) {
                    p.transit = name;
                    if (!systemTransport() && port.published && (id == 0x77303074 || id == 0x77494e74))
                        p.connectionFor = name;
                } else {
                    if (fresh) p.transit = UINT32_MAX;
                    else if (p.sends || p.inFlight) session.call(SessionIpc::release, raw);
                    ++p.inFlight;
                }
                return alias;
            };
            for (uint32_t i = 0; i < n; ++i) {
                auto d = takeDescriptor(rest);
                if (d && (d[11] == 1 || d[11] == 3)) {
                    auto addr = field<uint64_t>(d);
                    auto length = field<uint32_t>(d + 12);
                    auto restorePort = [&](uint32_t alias) {
                        auto offset = size_t(d - e.bytes.data());
                        std::memset(d, 0, 12);
                        std::memcpy(d, &alias, 4);
                        d[10] = moveSend;
                        e.bytes.erase(e.bytes.begin() + offset + 12, e.bytes.begin() + offset + 16);
                        rest = std::span(e.bytes).subspan(offset + 12);
                        size -= 4;
                        std::memcpy(e.bytes.data() + 4, &size, 4);
                    };
                    if (d[10] >= portArray && d[11] == 1 && !d[8] && d[9] == 1 && !addr && !length && systemTransport()) {
                        uint32_t items = d[10] - portArray;
                        if (items >= n - i || rest.size() < items * 12)
                            throw std::runtime_error("invalid shared port array length");
                        for (uint32_t j = 0; j < items; ++j) {
                            auto item = rest.data() + j * 12;
                            if (item[11] || item[10] != moveSend)
                                throw std::runtime_error("invalid shared port array disposition");
                            e.portNames.push_back(importPort(field<uint32_t>(item), moveSend));
                        }
                        d[10] = moveSend;
                        d[11] = 2;
                        std::memcpy(d + 12, &items, 4);
                        auto end = size_t(d - e.bytes.data()) + 16;
                        e.bytes.erase(e.bytes.begin() + end, e.bytes.begin() + end + items * 12);
                        rest = std::span(e.bytes).subspan(end);
                        size -= items * 12;
                        n -= items;
                        std::memcpy(e.bytes.data() + 4, &size, 4);
                        std::memcpy(e.bytes.data() + 24, &n, 4);
                        if (trace) std::fprintf(stderr, " ipc=ool-ports received=%u ", items);
                        continue;
                    }
                    if (d[10] == senderBankQuery && d[11] == 1 && !d[8] && d[9] == 1 && !addr && !length) {
                        // Keep the descriptor dead until a signed sibling receives it.
                        if (systemTransport()) e.bankOffsets.push_back(uint32_t(d - e.bytes.data()));
                        restorePort(UINT32_MAX);
                        continue;
                    }
                    if (d[10] == senderTaskName && d[11] == 1 && !addr && !length && systemTransport()) {
                        // Leave a null placeholder while queued. Short receives
                        // and disposal must not allocate rights in this task.
                        e.senderNames.push_back(i);
                        restorePort(0);
                        continue;
                    }
                    const bool named = d[10] == entryNamed && length > kPage && systemTransport();
                    // WSM copy_out marks every nonempty mapping for deallocation.
                    const bool displaced = d[10] == entryDisplacedReader && length > kPage;
                    const bool fileReader = d[10] == entryFileReader;
                    const bool live = (d[10] == entryReader || d[10] == entryReadWrite || displaced || fileReader) &&
                                      d[8] == 1 && d[9] == 1 && systemTransport();
                    const bool surface = d[10] == entrySurface && d[8] == 1 && d[9] == 1 && systemTransport();
                    const bool policy = d[10] == entryPolicy && length == kPage && d[8] == 1 && d[9] == 1 &&
                                        systemTransport() && session.supportsPolicyTransfer(entryPolicy);
                    const bool semaphore = d[10] == entrySemaphore && length == kPage && d[8] == 1 &&
                                           d[9] == 1 && systemTransport() && session.semaphoreView();
                    const bool directory = d[10] == entryDirectory && length == kPage && d[8] == 1 && d[9] == 1 &&
                                           systemTransport();
                    const bool broker = (d[10] == brokerTaskName || d[10] == foregroundTaskReply ||
                                         d[10] == launchTaskReply) &&
                                        d[11] == 1 && d[8] == 1 && d[9] == 1 &&
                                        length == sizeof(PeerIdentity) && systemTransport();
                    if (d[10] && !broker && (d[11] != 1 || (!named && !surface && !policy && !semaphore && !directory && d[10] != (entrySnapshot | 1) &&
                        d[10] != (entrySnapshot | 3) && !live) || !length || length % kPage))
                        throw std::runtime_error("invalid shared memory entry");
                    if (length) {
                        auto& charged = surface ? surfaceBytes : total;
                        auto limit = surface ? maxSurfaceBatch : maxSessionPayload;
                        if (!addr || length > maxSessionPayload || length > limit - charged ||
                            ++sections > maxSessionSections)
                            throw std::runtime_error("invalid shared Mach payload");
                        if (semaphore) {
                            auto view = session.importSemaphore(addr, length);
                            auto object = std::make_shared<Semaphore>(0, false);
                            auto alias = view && publishedImage && sender && audit.pid > 1 &&
                                semaphores.size() < 4096 && object->attach(view, addr) ? newName() : 0;
                            if (alias) {
                                object->inFlight = 1;
                                semaphores.emplace(alias, std::move(object));
                            } else e.entryShortage = true;
                            total += length;
                            restorePort(alias);
                            if (trace) std::fprintf(stderr, " ipc=semaphore accepted=%d ", int(bool(alias)));
                            continue;
                        }
                        auto view = fileReader ? session.fileMapping(addr, length, nullptr) : session.mapping(addr, length);
                        if (!view) throw std::runtime_error("failed to import shared Mach payload");
                        charged += length;
                        if (broker) {
                            PeerIdentity target;
                            std::memcpy(&target, view.get(), sizeof target);
                            // A background reply has no early foreground grant.
                            // Only the authenticated receiver can present it
                            // to prepareBrokerNames for independent live validation.
                            if (d[10] != launchTaskReply || foregroundReceiver)
                                e.brokerNames.push_back({uint32_t(d - e.bytes.data()), target, d[10] == foregroundTaskReply});
                            restorePort(UINT32_MAX);
                            continue;
                        }
                        if (surface) {
                            auto shared = IOSurfaceStore::imported(std::move(view), length);
                            auto alias = publishedImage && sender && audit.pid > 1 ? queueSurface(shared) : 0;
                            restorePort(alias ? alias : UINT32_MAX);
                            if (trace) std::fprintf(stderr, " ipc=surface size=%u accepted=%d ", length, int(bool(alias)));
                            if (trace && alias && shared) IOSurfaceStore::tracePixels(*shared);
                            continue;
                        }
                        if ((policy || directory) && (!publishedImage || !sender || audit.pid <= 1)) {
                            restorePort(UINT32_MAX);
                            continue;
                        }
                        if (d[10]) {
                            if (named || displaced) length -= kPage;
                            const auto prefixLength = length;
                            std::shared_ptr<void> tail;
                            if (fileReader && i + 1 < n && rest.size() >= 16 && rest[10] == entryFileTail) {
                                auto tailAddress = field<uint64_t>(rest.data());
                                if (!tailAddress || rest[8] != 1 || rest[9] != 1 || rest[11] != 1 ||
                                    field<uint32_t>(rest.data() + 12) != kPage ||
                                    kPage > maxSessionPayload - total || ++sections > maxSessionSections)
                                    throw std::runtime_error("invalid shared file tail");
                                tail = session.mapping(tailAddress, kPage);
                                if (!tail) throw std::runtime_error("failed to import shared file tail");
                                total += kPage;
                                length += kPage;
                                // restorePort will shrink the prefix descriptor and reset rest.
                                auto end = size_t(d - e.bytes.data()) + 16;
                                e.bytes.erase(e.bytes.begin() + end, e.bytes.begin() + end + 16);
                                size -= 16;
                                --n;
                                std::memcpy(e.bytes.data() + 24, &n, 4);
                            }
                            // The bridge has already committed this receive. As
                            // for failed OOL copyout, deliver the other rights
                            // and report the missing descriptor to the guest.
                            auto alias = fitsEntry(length) ? newName() : 0;
                            if (!alias) {
                                if (trace) std::fprintf(stderr, " ipc=entry-shortage count=%zu bytes=%zu request=%u ",
                                                        memoryEntries.size(), entryBytes, length);
                                e.entryShortage = true;
                                restorePort(0);
                                continue;
                            }
                            MemoryEntry imported{{}, d[10] & 3u, 1};
                            if (policy) {
                                imported.protection = 0;
                                imported.policy.state = {view, static_cast<PolicyState*>(view.get())};
                            } else if (named) {
                                if (makeNamed(imported, length, std::move(view)))
                                    throw std::runtime_error("shared named entry quota exceeded");
                            } else if (live) {
                                if (fileReader) imported.filePages.assign(length / kPage, 1);
                                auto data = static_cast<uint8_t*>(view.get());
                                if (displaced) {
                                    std::memcpy(&imported.dataOffset, data, sizeof imported.dataOffset);
                                    if (!imported.dataOffset || imported.dataOffset >= kPage)
                                        throw std::runtime_error("invalid shared entry data offset");
                                    data += kPage;
                                }
                                for (size_t p = 0; p < prefixLength; p += kPage)
                                    imported.shared.emplace_back(view, data + p);
                                if (tail) imported.shared.push_back(std::move(tail));
                            } else {
                                if (directory) {
                                    imported.directory = true;
                                    imported.protection = 0;
                                }
                                imported.bytes.resize(length);
                                std::memcpy(imported.bytes.data(), view.get(), length);
                            }
                            memoryEntries.emplace(alias, std::move(imported));
                            entryBytes += length;
                            restorePort(alias);
                            if (trace) std::fprintf(stderr, " ipc=entry size=%u ", length);
                            continue;
                        }
                        e.sections.push_back(std::move(view));
                        e.sectionBytes += length;
                    }
                    std::memset(d, 0, 8);
                    continue;
                }
                if (!d || d[11])
                    throw std::runtime_error("unsupported shared Mach descriptor");
                auto raw = field<uint32_t>(d);
                if (!raw || raw == UINT32_MAX) {
                    if (!emptyPortDisposition(d[10])) throw std::runtime_error("invalid empty port disposition");
                    continue;
                }
                // Keep a WSM send-once right private until actual copyout.
                // Unlike ordinary sends these must not merge by destination.
                if (d[10] == 18 && systemTransport()) continue;
                if (d[10] != moveReceive && d[10] != moveSend)
                    throw std::runtime_error("unsupported shared Mach right");
                auto alias = importPort(raw, d[10]);
                std::memcpy(d, &alias, 4);
            }
        }
        if (trace && e.sectionBytes) std::fprintf(stderr, " ipc=ool size=%zu ", e.sectionBytes);
        pendingSessionBytes += e.sectionBytes;
        queued += size + e.aux.size() + e.portNames.size() * 4;
        port.queue.push_back(std::move(e));
        // Only an empty-to-nonempty transition signals the receiver. Keep
        // the rest of a known burst ready without pulling it out of WSM.
        if (pending > 1) port.pendingMessages = pending - 1;
    }
    if (count) idle &= checkBootQueues(std::span(batch).first(count), dead, stable, firstBatch, wakeOnly, parked);
    if (parked.name) {
        const auto& packet = *senders.front();
        if (parked.registered) {
            // A hint only schedules another readiness check. retryShared()
            // still validates every source and the absolute timeout.
            sendPoll = std::min(packet.deadline, packet.retryBy);
        } else {
            idle = false;
            sendPoll = std::min(sendPoll, parked.retryNow ? Clock::now() : next);
        }
    }
    if (activeCadence.enabled && readiness && session.wakeEvent() && sessionPoll == next) {
        auto& c = activeCadence;
        sessionPoll = c.finish(now, Clock::now());
        if (inheritedNotificationPoll > now)
            sessionPoll = std::min(sessionPoll, inheritedNotificationPoll);
        if (trace && c.scans % 128 == 0)
            std::fprintf(stderr, "\niUWP%sPoll scans=%llu overdue=%llu poll_us=%llu wakes=%llu "
                         "watched=%llu batches=%llu first=%llu first_us=%llu first_failed=%llu "
                         "extra=%llu extra_us=%llu extra_failed=%llu senders=%llu once=%llu\n",
                         selfPid == 1 ? "Init" : c.foreground ? "Foreground" : "SpringBoard",
                         c.scans, c.overdue, c.pollUs, c.wakes, c.watched, c.batches,
                         c.first.calls, c.first.elapsedUs, c.first.failed,
                         c.extra.calls, c.extra.elapsedUs, c.extra.failed, c.senderQueries, c.onceQueries);
    } else if (idleBootPolling && readiness && session.wakeEvent() && sessionPoll == next) {
        auto& cadence = queueCadence;
        const bool emptyReceivers = !stable && senders.empty() && !inheritedNotificationService &&
                                    cadence.registered == registeredBefore;
        sessionPoll = cadence.finish(now, Clock::now(), idle && dead.empty(),
                                     wakeOnly && (count || !firstBatch), session.supportsDepthWatch(), emptyReceivers);
        cadence.stable += stable;
        cadence.unobserved += !watchedOnce && !sessionOnce.empty();
        cadence.backedOff += cadence.quiet == 7;
        if (inheritedNotificationPoll > now)
            sessionPoll = std::min(sessionPoll, inheritedNotificationPoll);
        if (trace && cadence.samples % 512 == 0)
            std::fprintf(stderr, "\niUWPBootPoll samples=%llu overdue_idle=%llu poll_us=%llu wakes=%llu "
                         "stable=%llu unwatched=%llu backed_off=%llu registered=%llu extended=%llu\n",
                         cadence.samples, cadence.overdue, cadence.pollUs, cadence.wakes,
                         cadence.stable, cadence.unobserved, cadence.backedOff, cadence.registered, cadence.extended);
    }
    if (session.lost()) {
        // The task namespace disappeared. Keep locally owned receive
        // rights and queued data, but retire remote aliases exactly once.
        if (trace) std::fprintf(stderr, " ipc=session-lost ");
        sessionDisconnected = true;
        sessionPoll = Clock::time_point::max();
        for (auto [name, _] : sessionOnce) {
            deadNames[name] = 1;
            nameGone(name, true);
        }
        sessionOnce.clear();
        dead.clear();
        for (auto& [name, port] : ports) {
            if (!port.shared) continue;
            if (port.transit == UINT32_MAX) dead.push_back(name);
            else {
                port.shared = 0;
                port.pendingMessages = 0;
                checkSenders(port);
            }
        }
    }
    for (auto name : dead) destroy(name);
}

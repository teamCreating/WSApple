// Exercise the actual Mach and XPC entry points without a system directory.
#include "trust_fixture.hpp"
#include "../src/ipc/ports.hpp"
#include "../src/darwin/boot_panel.hpp"
#include "../src/darwin/system_process.hpp"
#include <algorithm>
#include <cstdlib>
#include <thread>

using namespace trust_fixture;
using namespace idroid::gen;

// Only the guest memory and the daemon's responses are synthetic.
struct Guest {
    // Shared mappings use a separate, opt-in guest address range. A removal
    // must match the original backing, address and unrounded length.
    struct SessionView { uint32_t length; std::shared_ptr<void> owner; };
    std::map<uint64_t, SessionView> sessionViews;
    size_t sessionLimit = 0;
    uint64_t nextSessionView = 0x100000000ull;
private:
    // Match Process: only Ports can map and retire guest session views.
    friend class iuwp::Ports;
    uint32_t mapSessionView(uint64_t& address, uint32_t length, std::shared_ptr<void> owner) {
        if (!length || !owner || sessionViews.size() >= sessionLimit) return 3;
        address = nextSessionView;
        nextSessionView += (uint64_t(length) + 0x3fff) & ~0x3fffull;
        sessionViews.emplace(address, SessionView{length, std::move(owner)});
        return 0;
    }
    void unmapSessionView(uint64_t address, uint32_t length, std::shared_ptr<void> owner) {
        auto entry = sessionViews.find(address);
        if (entry == sessionViews.end() || entry->second.length != length ||
            entry->second.owner.get() != owner.get() || entry->second.owner.owner_before(owner) ||
            owner.owner_before(entry->second.owner)) std::abort();
        sessionViews.erase(entry);
    }
public:
    uint32_t words[4096]{};
    size_t current = 0;
    struct {
        bool hasThreadPointer() const { return true; }
        bool supportsSharedFiles() const { return false; }
    } memory;
    size_t ownedStart = sizeof words;
    bool accessible(uint64_t at, size_t n, int, bool releasable = false) const {
        if (at > sizeof words || n > sizeof words - at) return false;
        return !releasable || (at >= ownedStart && at + n <= nextMapping);
    }
    bool copyIn(uint64_t at, void* out, size_t n) {
        if (!accessible(at, n, 1)) return false;
        std::memcpy(out, reinterpret_cast<uint8_t*>(words) + at, n);
        return true;
    }
    bool copyOut(uint64_t at, const void* in, size_t n) {
        if (!accessible(at, n, 2)) return false;
        std::memcpy(reinterpret_cast<uint8_t*>(words) + at, in, n);
        return true;
    }
    size_t nextMapping = sizeof words;
    uint32_t mapAnonymous(uint64_t& address, size_t n, auto&&...) {
        if (!accessible(nextMapping, n, 2)) return 3; // KERN_NO_SPACE
        address = nextMapping;
        nextMapping += n;
        return 0;
    }
    uint32_t machChange(const iuwp::Args& args, bool release) {
        if (!release || args[0] != idroid::ipc::kTaskName || args[1] != ownedStart ||
            ownedStart == sizeof words || args[2] != nextMapping - ownedStart) return 4;
        ownedStart = nextMapping;
        return 0;
    }
    uint32_t remap(auto&&...) { return 4; }
    uint32_t capturePages(auto&&...) { return 4; }
    void promotePages(auto&&...) { std::abort(); }
    uint32_t mapPages(auto&&...) { return 4; }
};

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

static std::array<uint32_t, 45> hidFirstMatch(uint32_t wake) {
    // IOServiceFirstMatch for IOService with IOPropertyMatch.HIDServiceSupport.
    std::array<uint32_t, 45> data{1, wake, 0, 20 << 16, 0, 1, 0, 20};
    std::memcpy(data.data() + 8, "IOServiceFirstMatch", 20);
    data[13] = 96;
    auto q = data.data() + 14;
    q[0] = 0xd3; q[1] = 0x81000002;
    q[2] = 0x08000010; std::memcpy(q + 3, "IOProviderClass", 16);
    q[7] = 0x09000009; std::memcpy(q + 8, "IOService", 9);
    q[11] = 0x08000010; std::memcpy(q + 12, "IOPropertyMatch", 16);
    q[16] = 0x81000001;
    q[17] = 0x08000012; std::memcpy(q + 18, "HIDServiceSupport", 18);
    q[23] = 0x8b000001;
    data[38] = 3;
    return data;
}

static int ioNotifications(bool d27ap) {
    Guest guest;
    iuwp::Ports app(123);
    app.enableIOKit(d27ap);
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap);
    auto reply = trap(M_mach_reply_port), wake = trap(M_mach_reply_port), notify = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, uint32_t size = 24, bool wait = true) {
        uint32_t head[]{id == 2884 ? 0x80001513u : 0x1513u, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        return trap(M_mach_msg_trap, {0, wait ? 3u : 1u, size, sizeof msg, reply});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    auto diagnostic = [&](uint32_t port, const char* event, bool exact = true) {
        std::array<uint32_t, 38> body{1, port, 0, 20 << 16, 0, 1, 0, 17};
        std::memcpy(body.data() + 8, event, 17);
        body[13] = 68;
        auto q = body.data() + 14;
        q[0] = 0xd3; q[1] = 0x81000001;
        q[2] = 0x08000010; std::memcpy(q + 3, "IOProviderClass", 16);
        q[7] = 0x89000021; std::memcpy(q + 8, "AppleDiagnosticDataAccessReadOnly", 33);
        if (!exact) q[8] ^= 1;
        body[31] = 3;
        std::ranges::copy(body, msg + 6);
        return rpc(main, 2884, 176);
    };
    CHECK(!diagnostic(task, "IOServiceMatched") && msg[1] == 36 && msg[8] == 17);
    auto other = trap(M_mach_reply_port);
    CHECK(!diagnostic(other, "IOServicePublish") && msg[1] == 40 && msg[7]);
    CHECK(!diagnostic(other, "IOServiceMatched", false) && msg[1] == 40 && msg[7]);
    // The NO_SENDERS count below must exclude the rejected registration.
    CHECK(!diagnostic(d27ap ? wake : other, "IOServiceMatched"));
    if (d27ap) CHECK(msg[1] == 36 && msg[8] == 0xe00002c7);
    else CHECK(msg[1] == 40 && msg[7]);
    auto build = [&] { std::ranges::copy(hidFirstMatch(wake), msg + 6); };
    {
        build();
        std::vector<uint32_t> q(msg + 20, msg + 44);
        auto decode = [&] {
            return iuwp::ioServiceMatch({reinterpret_cast<const uint8_t*>(q.data()), q.size() * 4});
        };
        auto matches = [&](bool expected) {
            auto result = decode();
            return result && result->hidServiceSupport == expected && !result->hidPropertyTable;
        };
        CHECK(matches(true));
        q[8] ^= 1; CHECK(matches(false)); q[8] ^= 1;
        q[18] ^= 1; CHECK(matches(false)); q[18] ^= 1;
        q[23] = 0x8b000000; CHECK(matches(false));
        q[23] = 0x89000000; CHECK(matches(false)); // Empty string, not a boolean.
        q[23] = 0x8b000002; CHECK(!decode());
        q[23] = 0x0b000001; CHECK(!decode());
        q[16] = 0x81000002;
        q.insert(q.end(), {0x0c000001, 0x8c000002}); // Extra nested predicate by reference.
        CHECK(matches(false));
        q[1] = 0x81000003; q[16] = 0x01000001; q[23] = 0x8b000001;
        q[24] = 0x0c000005; q[25] = 0x8c000006; // Extra top-level predicate.
        CHECK(matches(false));
        q.assign(msg + 20, msg + 44);
        std::rotate(q.begin() + 2, q.begin() + 11, q.end());
        q[7] = 0x01000001; q[20] = 0x89000009;
        CHECK(matches(true)); // IOPropertyMatch first.
        q.assign(msg + 36, msg + 44);
        q.insert(q.begin(), 0xd3);
        auto table = decode();
        CHECK(table && table->hidPropertyTable && !table->hidServiceSupport);
        q.back() = 0x8b000000;
        CHECK(matches(false));
        q[1] = 0x81000002;
        q.back() = 0x0b000001;
        q.insert(q.end(), {0x0c000001, 0x8c000002});
        CHECK(matches(false)); // Repeated key via a shared symbol.
    }
    for (auto index : {6, 9, 13, 19, 20, 36, 43, 44}) {
        build();
        msg[index] = UINT32_MAX;
        CHECK(!rpc(main, 2884, 204) && msg[1] == 36 && int32_t(msg[8]) == -304);
    }
    build();
    msg[7] = task;
    CHECK(!rpc(main, 2884, 204) && msg[1] == 36 && msg[8] == 17);
    build();
    CHECK(rpc(task, 2884, 204) == idroid::ipc::MACH_SEND_INVALID_HEADER);
    CHECK(!rpc(main, 2884, 204) && msg[1] == 40 && msg[5] == 2984 && msg[7]);
    auto it = msg[7];
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    CHECK(!rpc(it, MIG_io_iterator_reset) && msg[1] == 36 && !msg[8]);
    CHECK(!rpc(it, MIG_io_iterator_is_valid) && !msg[8] && msg[9] == 1);
    // A queued reply also holds a wake right. Abandoning it and dropping
    // the visible iterator must release exactly two MAKE_SEND references.
    build();
    CHECK(!rpc(main, 2884, 204, false));
    CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap, {task, wake, 70, 0, notify, 21, 0}));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, it}) && !app.messageSize(notify));
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, reply, 1, UINT32_MAX}));
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, notify}) && msg[5] == 70 && msg[8] == 2);
    return 0;
}

static int digitizerRPC() {
    Guest guest;
    guest.nextMapping = 8192;
    std::optional<IuwpPointer> point;
    std::optional<std::pair<uint64_t, uint64_t>> press;
    bool buttonSubscribed = false;
    bool foreground = false, subscribed = false;
    unsigned starts = 0, stops = 0;
    auto control = [&](bool enable) {
        if (enable && !foreground) return false;
        subscribed = enable;
        if (enable) ++starts; else ++stops;
        return true;
    };
    auto source = [&] { return std::exchange(point, std::nullopt); };
    iuwp::Ports app(123);
    app.kernel.display = {393, 852, 3};
    CHECK(!app.enableDigitizer(control, source) && !app.kernel.digitizer);
    app.kernel.display = {};
    app.enableIOKit();
    CHECK(!app.enableDigitizer(control, source) && !app.kernel.digitizer);
    app.setDisplay({393, 852, 3});
    CHECK(!app.enableDigitizer({}, source) && !app.enableDigitizer(control, {}));
    CHECK(app.enableDigitizer(control, source) && app.kernel.digitizer);
    CHECK(!app.enableDigitizer(control, source) && !app.pollDigitizer());

    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap), reply = trap(M_mach_reply_port);
    auto discovery = trap(M_mach_reply_port), wake = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}, bool complex = false) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{complex ? 0x80001513u : 0x1513u, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 3, size, sizeof msg, reply});
    };
    auto status = [&](uint32_t code) { return msg[1] == 36 && msg[8] == code; };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    auto match = hidFirstMatch(discovery);
    auto terminate = match;
    terminate[7] = 19;
    std::memcpy(terminate.data() + 8, "IOServiceTerminate", 19);
    CHECK(!rpc(main, 2884, terminate, true) && msg[1] == 40 && msg[7]);
    CHECK(!rpc(msg[7], MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    CHECK(!rpc(main, 2884, match, true) && msg[1] == 40 && msg[7]);
    auto iterator = msg[7];
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == app.kernel.digitizer);
    auto device = msg[7];
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    // Enabling the side button must not change the touch-only snapshot
    // already handed out. New notification and lookup cursors see both.
    auto buttonControl = [&](bool enable) { buttonSubscribed = enable; return true; };
    auto buttonSource = [&] { return std::exchange(press, std::nullopt); };
    CHECK(!app.enablePowerButton({}, buttonSource) && !app.enablePowerButton(buttonControl, {}));
    CHECK(app.enablePowerButton(buttonControl, buttonSource) && !app.enablePowerButton(buttonControl, buttonSource));
    auto button = app.kernel.powerButton;
    CHECK(button && button != device);
    CHECK(!rpc(iterator, MIG_io_iterator_reset) && status(0));
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[7] == device);
    CHECK(!rpc(iterator, MIG_io_iterator_next) && !msg[7]);
    uint32_t query[27]{0, 1, 96};
    std::copy_n(match.data() + 14, 24, query + 3);
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, query) && msg[1] == 40 && msg[7] == device);
    CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, query) && msg[1] == 40 && msg[7]);
    auto services = msg[7];
    CHECK(!rpc(main, 2884, match, true) && msg[1] == 40 && msg[7] && msg[7] != services);
    auto published = msg[7];
    for (auto expected : {device, button, 0u}) {
        for (auto cursor : {services, published})
            CHECK(!rpc(cursor, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == expected);
    }
    CHECK(!rpc(main, 2884, terminate, true) && msg[1] == 40 && msg[7]);
    CHECK(!rpc(msg[7], MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    uint32_t conforms[9]{0, 1, 0, 18};
    std::memcpy(conforms + 4, "IOHIDEventService", 18);
    CHECK(!rpc(button, MIG_io_object_get_class) && msg[10] == 18 && !std::memcmp(msg + 11, conforms + 4, 18));
    CHECK(!rpc(button, MIG_io_object_conforms_to, conforms) && msg[1] == 40 && !msg[8] && msg[9] == 1);
    CHECK(!rpc(button, MIG_io_registry_entry_get_name) && msg[10] == 19 &&
          !std::memcmp(msg + 11, "WSApplePowerButton", 19));
    CHECK(!rpc(device, MIG_io_object_conforms_to, conforms) && msg[1] == 40 && !msg[8] && msg[9] == 1);
    conforms[4] ^= 1;
    CHECK(!rpc(device, MIG_io_object_conforms_to, conforms) && msg[1] == 40 && !msg[8] && !msg[9]);
    constexpr auto sender = iuwp::KernelMessages::digitizerID;
    constexpr auto buttonID = iuwp::KernelMessages::powerButtonID;
    CHECK(buttonID != sender && !rpc(button, MIG_io_registry_entry_get_registry_entry_id) && msg[1] == 44 &&
          !msg[8] && (msg[9] | (uint64_t(msg[10]) << 32)) == buttonID);
    CHECK(!rpc(device, MIG_io_registry_entry_get_registry_entry_id) && msg[1] == 44 && !msg[8] &&
          (msg[9] | (uint64_t(msg[10]) << 32)) == sender);
    uint32_t table[12]{0, 1, 36, 0xd3};
    std::copy_n(match.data() + 30, 8, table + 4); // IOPropertyMatch subdictionary
    CHECK(!rpc(device, MIG_io_service_match_property_table_bin, table) && msg[1] == 40 && !msg[8] && msg[9] == 1);
    table[11] = 0x8b000000;
    CHECK(!rpc(device, MIG_io_service_match_property_table_bin, table) && msg[1] == 40 && !msg[8] && !msg[9]);
    table[2] -= 4;
    CHECK(!rpc(device, MIG_io_service_match_property_table_bin, table) && status(uint32_t(-304)));
    CHECK(!rpc(device, MIG_io_registry_entry_get_name) && msg[1] == 64 && !msg[8] && !msg[9] &&
          msg[10] == 19 && !std::memcmp(msg + 11, "WSAppleTouchScreen", 19));

    constexpr uint32_t buffer = 4096;
    auto property = [&]<size_t N>(uint32_t service, const char (&key)[N], bool buffered) {
        constexpr size_t n = 7 + (N + 3) / 4;
        uint32_t body[n + 5]{0, 1, 0, 1, 0, 0, N};
        std::memcpy(body + 7, key, N);
        body[n + 1] = buffer;
        body[n + 3] = 1024;
        return rpc(service, buffered ? MIG_io_registry_entry_get_property_bin_buf : MIG_io_registry_entry_get_property_bin,
                   std::span<const uint32_t>(body, n + (buffered ? 5 : 1)));
    };
    auto value = msg + buffer / 4;
    CHECK(!property(device, "QueueSize", true) && msg[1] == 64 && !msg[10] && msg[13] == 16 &&
          value[0] == 0xd3 && value[1] == 0x84000020 && value[2] == 16372 && !value[3]);
    CHECK(!property(device, "HIDEventServiceProperties", false) && msg[1] == 56 && msg[7] == 8192 && !msg[8] &&
          msg[10] == msg[13] && msg[10] > 8 && msg[2048] == 0xd3 && msg[2049] == 0x8100000a);
    CHECK(!property(device, "VendorID", true) && status(0xe00002f0));
    CHECK(!property(button, "HIDEventServiceProperties", true) && msg[1] == 64 && !msg[10] && msg[13] <= 1024);
    std::array<iuwp::IOPropertyInfo, 10> info{};
    CHECK(iuwp::ioServiceMatch({reinterpret_cast<const uint8_t*>(value), msg[13]}, info));
    CHECK(info[1].key == "Built-In" && info[1].kind == 11 && info[1].scalar == 1 &&
          info[2].key == "DisplayIntegrated" && info[2].kind == 11 && !info[2].scalar &&
          info[5].key == "PrimaryUsagePage" && info[5].scalar == 0x0c &&
          info[6].key == "PrimaryUsage" && info[6].scalar == 0x30 &&
          info[9].key == "QueueSize" && info[9].scalar == 16372);
    CHECK(!property(button, "DeviceUsagePairs", true) && msg[13] == 72 && value[1] == 0x82000001 &&
          value[2] == 0x81000002 && !std::memcmp(value + 4, "DeviceUsagePage", 16) && value[9] == 0x0c &&
          !std::memcmp(value + 12, "DeviceUsage", 12) && value[16] == 0x30);

    uint32_t open[]{2, task, 0, 19 << 16, 0, 0, 1 << 24, 0, 0, 1, 0, 0, 1, 0};
    CHECK(!rpc(device, MIG_io_service_open_extended, open, true) && status(uint32_t(-304)));
    open[10] = 0x65737563; // 'esuc'
    CHECK(!rpc(device, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    auto client = msg[7];
    uint32_t method[17]{0, 1, 0, 1, 1};
    CHECK(!rpc(client, MIG_io_connect_method, method) && status(0xe00002c7));
    method[4] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, method) && msg[1] == 52 && !msg[8] && !msg[9] && !msg[10]);
    CHECK(!rpc(client, MIG_io_connect_method, method) && status(0xe00002d5));
    // No property is writable yet. A valid RPC must still return the driver's
    // IOReturn, without consuming a right or starting a subscription.
    uint32_t serialized[]{0xd3, 0x81000001, 0x09000004, 0x74736554, 0x8b000001};
    std::memcpy(msg + 1024, serialized, sizeof serialized);
    uint32_t props[]{1, 4096, 0, 0x01000000, sizeof serialized, 0, 1, sizeof serialized};
    auto set = [&] { return rpc(client, MIG_io_connect_set_properties, props, true); };
    app.trace = true;
    CHECK(!set() && msg[1] == 40 && msg[5] == 2921 && !msg[8] && msg[9] == 0xe00002c7);
    msg[1028] = 0x8b000002;
    CHECK(!set() && msg[1] == 40 && !msg[8] && msg[9] == 0xe00002c2);
    props[7] -= 4;
    CHECK(!set() && status(uint32_t(-304)));
    props[7] += 4;
    props[3] |= 1;
    CHECK(!set() && status(uint32_t(-304)));
    props[3] = 0x01000000;
    props[1] = sizeof msg - 4;
    CHECK(!set() && status(1) && !subscribed && !starts);
    app.trace = false;
    uint32_t map[]{1, task, 0, 19 << 16, 0, 1, 0, 0, 0, 0, 0, 1};
    uint32_t notify[]{1, wake, 0, 20 << 16, 0, 1, 0, 0, 0};
    auto& views = guest.sessionViews;
    CHECK(!rpc(client, 2867, notify, true) && status(0xe00002d5) && !subscribed);
    CHECK(!rpc(client, 2863, map, true) && status(3) && views.empty());
    guest.sessionLimit = 1;
    map[1] = wake;
    CHECK(!rpc(client, 2863, map, true) && status(uint32_t(-304)) && views.empty());
    map[1] = task;
    map[11] = 0;
    CHECK(!rpc(client, 2863, map, true) && status(uint32_t(-304)) && views.empty());
    map[11] = 1;
    CHECK(!rpc(client, 2863, map, true) && msg[1] == 52 && !msg[8] && msg[11] == 16384 && !msg[12]);
    auto address = msg[9] | (uint64_t(msg[10]) << 32);
    CHECK(address > UINT32_MAX && views.size() == 1 && views.contains(address) && views.at(address).length == 16384);
    CHECK(!rpc(client, 2863, map, true) && status(0xe00002d5) && views.size() == 1 && views.contains(address));
    CHECK(!subscribed && !app.pollDigitizer());
    uint32_t unmap[]{1, task, 0, 19 << 16, 0, 1, 0, uint32_t(address), uint32_t(address >> 32)};
    auto* page = static_cast<uint8_t*>(views.at(address).owner.get());
    auto word = [&](size_t offset) {
        uint32_t v;
        std::memcpy(&v, page + offset, sizeof v);
        return v;
    };
    CHECK(word(0) == 16372 && !word(4) && !word(8));
    notify[1] = task;
    CHECK(!rpc(client, 2867, notify, true) && status(17) && !subscribed);
    notify[1] = wake;
    CHECK(!rpc(client, 2867, notify, true) && status(0xe00002d5) && !app.pollDigitizer());
    foreground = true;
    CHECK(!rpc(client, 2867, notify, true) && status(0) && subscribed && starts == 1);
    CHECK(!rpc(client, 2867, notify, true) && status(0xe00002d5) && starts == 1);
    CHECK(!rpc(client, 2864, unmap, true) && status(4) && views.contains(address));

    // The two plugins own separate mappings, notification rights and
    // subscription lifetimes, even when both sources become ready together.
    auto buttonWake = trap(M_mach_reply_port);
    CHECK(!rpc(button, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && msg[7] != client);
    auto buttonClient = msg[7];
    CHECK(!rpc(buttonClient, MIG_io_connect_method, method) && msg[1] == 52 && !msg[8]);
    CHECK(!rpc(buttonClient, 2863, map, true) && status(3) && views.size() == 1 && subscribed);
    guest.sessionLimit = 2;
    CHECK(!rpc(buttonClient, 2863, map, true) && msg[1] == 52 && !msg[8] && msg[11] == 16384 && !msg[12]);
    auto buttonAddress = msg[9] | (uint64_t(msg[10]) << 32);
    CHECK(buttonAddress != address && views.size() == 2 && views.contains(buttonAddress));
    auto* buttonPage = static_cast<uint8_t*>(views.at(buttonAddress).owner.get());
    CHECK(buttonPage != page && !buttonSubscribed);
    notify[1] = buttonWake;
    CHECK(!rpc(buttonClient, 2867, notify, true) && status(0) && buttonSubscribed && subscribed);
    app.trace = true;
    CHECK(app.pollDigitizer() && !app.messageSize(wake) && !app.messageSize(buttonWake));
    press.emplace(900000000, 980000000);
    point = IuwpPointer{IUWP_POINTER_DOWN, 1, 0.25f, 0.75f, 1000000000};
    CHECK(app.pollDigitizer() && !point && !press && app.messageSize(wake) == 24 &&
          app.messageSize(buttonWake) == 24 && !app.messageSize(discovery));
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, buttonWake}) && msg[1] == 24 &&
          msg[3] == buttonWake && !msg[5] && !app.messageSize(buttonWake) && app.messageSize(wake) == 24);
    const uint32_t header[]{16372, 0, 128};
    CHECK(!std::memcmp(buttonPage, header, sizeof header));
    auto keyboard = [&](size_t offset, uint32_t ticks, uint32_t down) {
        const uint32_t record[]{60, ticks, 0, uint32_t(buttonID), uint32_t(buttonID >> 32), 1, 0, 1,
                                32, 3, 1, 0, 0x0030000c, down, 0, 1};
        return !std::memcmp(buttonPage + sizeof header + offset, record, sizeof record);
    };
    CHECK(keyboard(0, 21600000, 1) && keyboard(64, 23520000, 0));
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, wake}) && msg[1] == 24 && msg[3] == wake && !msg[5]);
    CHECK(word(0) == 16372 && !word(4) && word(8) == 380 && word(12) == 376);
    CHECK(word(16) == 24000000 && !word(20)); // One second at the guest 125/3 timebase.
    CHECK((word(24) | (uint64_t(word(28)) << 32)) == sender && word(40) == 2 &&
          word(44) == 160 && word(48) == 11 && word(96) == 7 && word(228) == 1 && word(236) == 11);
    std::memcpy(buttonPage + 4, buttonPage + 8, 4);
    CHECK(app.pollDigitizer() && !word(4) && word(8) == 380 && !app.messageSize(buttonWake));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, buttonClient}) &&
          !buttonSubscribed && subscribed && views.size() == 1 && views.contains(address));
    guest.sessionLimit = 1;
    // Wake only on the empty-to-nonempty transition. Advance the consumer's
    // head in the actual mapped page before the final lift.
    point = IuwpPointer{IUWP_POINTER_MOVE, 1, 0.5f, 0.5f, 1010000000};
    CHECK(app.pollDigitizer() && !point && word(8) == 760 && !app.messageSize(wake));
    uint32_t malformed = 4;
    std::memcpy(page + 4, &malformed, 4);
    std::memcpy(page + 8, &malformed, 4);
    CHECK(app.pollDigitizer() && !app.messageSize(wake)); // Forged tail cannot acknowledge an event.
    uint32_t tail = 760;
    std::memcpy(page + 8, &tail, 4);
    std::memcpy(page + 4, page + 8, 4);
    CHECK(app.pollDigitizer() && app.pollDigitizer() && !app.messageSize(wake));
    point = IuwpPointer{IUWP_POINTER_UP, 1, 0.5f, 0.5f, 1020000000};
    CHECK(app.pollDigitizer() && !point && word(8) == 1140 && word(760 + 96) == 3);
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, wake}) && msg[1] == 24 && !msg[5]);
    notify[1] = 0;
    CHECK(!rpc(client, 2867, notify, true) && status(0) && !subscribed && stops == 1 && !app.pollDigitizer());
    app.trace = false;
    notify[1] = wake;
    CHECK(!rpc(client, 2867, notify, true) && status(0xe00002d5) && starts == 1);
    unmap[8] ^= 1;
    CHECK(!rpc(client, 2864, unmap, true) && status(4) && views.contains(address));
    unmap[8] ^= 1;
    CHECK(!rpc(client, 2864, unmap, true) && status(0) && views.empty());
    method[2] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, method) && msg[1] == 52 && !msg[8]);
    CHECK(!rpc(client, MIG_io_service_close) && status(0));
    CHECK(!rpc(client, MIG_io_connect_method, method) && status(4) && stops == 1);

    // IOHIDEventServicePlugin cancels the stream before it clears the wake
    // port and passes the original 64-bit address to IOConnectUnmapMemory.
    CHECK(!rpc(device, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    client = msg[7];
    method[2] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, method) && msg[1] == 52 && !msg[8]);
    CHECK(!rpc(client, 2863, map, true) && msg[1] == 52 && !msg[8] && msg[11] == 16384 && !msg[12]);
    unmap[7] = msg[9];
    unmap[8] = msg[10];
    notify[1] = wake;
    CHECK(!rpc(client, 2867, notify, true) && status(0) && subscribed && starts == 2);
    app.trace = true;
    point = IuwpPointer{IUWP_POINTER_CANCEL, 1, 0.5f, 0.5f, 1030000000};
    CHECK(app.pollDigitizer() && !point && app.messageSize(wake) == 24);
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, wake}) && msg[1] == 24 && !msg[5]);
    app.trace = false;
    method[2] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, method) && msg[1] == 52 && !msg[8]);
    notify[1] = 0;
    CHECK(!rpc(client, 2867, notify, true) && status(0) && !subscribed && stops == 2 && !app.pollDigitizer());
    CHECK(!rpc(client, 2864, unmap, true) && status(0) && views.empty());
    CHECK(!rpc(client, MIG_io_service_close) && status(0) && stops == 2);
    // A client may drop its final send right without unmapping or closing.
    CHECK(!rpc(device, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7]);
    client = msg[7];
    method[2] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, method) && !msg[8]);
    CHECK(!rpc(client, 2863, map, true) && !msg[8] && views.size() == 1);
    notify[1] = wake;
    CHECK(!rpc(client, 2867, notify, true) && status(0) && subscribed);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, client}) &&
          views.empty() && !app.pollDigitizer() && !subscribed && stops == 3);
    return 0;
}

static int metalRPC() {
    Guest guest;
    iuwp::Ports app(123);
    app.enableIOKit();
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap), reply = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{0x1513, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 0x103, size, 208, reply, 1000});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    uint32_t match[15]{0, 1, 48, 0xd3, 0x81000001, 0x08000010};
    std::memcpy(match + 6, "IOProviderClass", 16);
    match[10] = 0x8900000f;
    std::memcpy(match + 11, "IOAcceleratorES", 15);
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, match) && msg[1] == 40 && !msg[7]);
    // Only the device and worker are synthetic. Acquire the actual send right
    // through IOKit and keep one reference after Metal releases its own.
    // The compositor has both scanout and an accelerator on a GPU boot.
    app.setDisplay({393, 852, 3});
    app.kernel.scanout = [](iuwp::Frame, uint32_t, uint32_t) { return false; };
    app.kernel.gpuService = 0x800003;
    CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, match) && msg[1] == 40 && msg[7]);
    auto iterator = msg[7];
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == app.kernel.gpuService);
    auto gpu = msg[7];
    CHECK(!rpc(gpu, MIG_io_registry_entry_get_registry_entry_id) && !msg[8] && msg[9] == gpu && msg[10] == 1);
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, gpu, 0, 1}));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, gpu}));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, iterator}));
    unsigned calls = 0;
    app.kernel.clearTexture = [&](uint32_t w, uint32_t h, IuwpClearColor c, std::span<uint8_t> pixels) {
        ++calls;
        if (w != 1 || h != 1 || c.red != 1 || c.green || c.blue || c.alpha != 1 || pixels.size() != 4) return false;
        pixels[2] = pixels[3] = 255;
        return true;
    };
    uint32_t clear[14]{0, 1, 256, 0, 1, 1};
    IuwpClearColor red{1, 0, 0, 1};
    std::memcpy(clear + 6, &red, sizeof red);
    CHECK(!rpc(main, IUWP_GPU_CLEAR, clear) && int32_t(msg[8]) == -303 && !calls);
    CHECK(!rpc(gpu, IUWP_GPU_CLEAR, clear) && msg[1] == 36 && msg[5] == IUWP_GPU_CLEAR + 100 &&
          !msg[8] && msg[64] == 0xffff0000 && calls == 1);
    app.kernel.gpuCommand = [&](uint32_t op, uint32_t a, uint32_t b, auto data, uint32_t w, uint32_t h, auto pixels) {
        ++calls;
        return op == IuwpSurfaceAttachment && a == 42 && data.empty() && w == 8 && h == 4 && pixels.empty()
            ? 123u + b : 0u;
    };
    uint32_t command[12]{0, 1, 0, 0, 0, 0, IuwpSurfaceAttachment, 42, 0, 0, 8, 4};
    CHECK(!rpc(gpu, IUWP_GPU_COMMAND, command) && msg[1] == 40 && msg[5] == IUWP_GPU_COMMAND + 100 &&
          !msg[8] && msg[9] == 123 && calls == 2);
    command[8] = 82;
    CHECK(!rpc(gpu, IUWP_GPU_COMMAND, command) && msg[8] == 4 && calls == 2);
    command[8] = IUWP_GPU_SURFACE_SRGB;
    CHECK(!rpc(gpu, IUWP_GPU_COMMAND, command) && !msg[8] && msg[9] == 204 && calls == 3);
    command[4] = 256; // IOSurface attachment must not carry a guest pixel pointer.
    CHECK(!rpc(gpu, IUWP_GPU_COMMAND, command) && msg[8] == 4 && calls == 3);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, gpu}));
    CHECK(rpc(gpu, IUWP_GPU_CLEAR, clear) == idroid::ipc::MACH_SEND_INVALID_DEST && calls == 3);
    return 0;
}

static int systemServiceMessages() {
    iuwp::FrontBoard board{123};
    board.active = true;
    ioswine::xpc::Message connect{};
    connect.command = "connect";
    connect.service = "com.apple.frontboard.system-service";
    connect.cid = 4;
    auto opened = board.dispatch(connect, 0, {}, {});
    CHECK(opened && !opened->target && board.system == 4);
    auto message = [](int64_t code) {
        return dictionary([&](Writer& w) {
            w.integer("message", code);
            w.unsignedInteger("bsxpc_CID", 4);
            w.boolean("bsxpc_CIDr", false);
            w.container("fbs_message", ioswine::xpc::detail::dictionary, [](Writer&) {});
        });
    };
    auto body = message(0x636f6e6e656374);
    auto hello = ioswine::xpc::decode(body);
    CHECK(hello && hello->hasSystemBody);
    auto reply = board.dispatch(*hello, 42, {}, {});
    CHECK(reply && reply->target == 42 && reply->body == ioswine::xpc::channelReply(4));
    body = message(2);
    auto call = ioswine::xpc::decode(body);
    CHECK(call && call->systemMessage == 2);
    auto sent = board.dispatch(*call, 0, {}, {});
    CHECK(sent && !sent->target);
    reply = board.dispatch(*call, 42, {}, {});
    CHECK(reply && reply->body == ioswine::xpc::channelReply(4, idroid::darwin::ENOTSUP_));
    call->hasSystemBody = false;
    CHECK(!board.dispatch(*call, 0, {}, {}));
    connect.command = "invalidate";
    CHECK(board.dispatch(connect, 0, {}, {}) && !board.system);
    return 0;
}

static int applicationNotifications() {
    namespace launchd = iuwp::launchd;
    auto checkIn = dictionary([](Writer& w) { w.text("stream", "com.apple.notifyd.matching"); });
    CHECK(launchd::notificationPublisher(checkIn));
    checkIn.pop_back();
    CHECK(!launchd::notificationPublisher(checkIn));
    CHECK(!launchd::notificationPublisher(dictionary([](Writer& w) { w.text("stream", "another"); })));
    CHECK(!launchd::notificationPublisher(dictionary([](Writer& w) {
        w.text("stream", "com.apple.notifyd.matching");
        w.boolean("extra", true);
    })));
    iuwp::Ports app(123);
    CHECK(!app.hasNotificationMemory() && !app.sessionPeerAlive(123));
    app.enableKeychain();
    CHECK(app.kernel.keychainPort && app.kernel.aksService && !app.kernel.framebuffer);
    return 0;
}

static int keyStoreQueries() {
    Guest guest;
    iuwp::Ports app(123);
    app.enableIOKit();
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap), reply = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}, bool complex = false) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{complex ? 0x80001513u : 0x1513u, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 3, size, sizeof msg, reply});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    auto lookup = [&]<size_t N>(const char (&path)[N]) {
        std::array<uint32_t, 4 + (N + 3) / 4> body{0, 1, 0, N};
        std::memcpy(body.data() + 4, path, N);
        return rpc(main, MIG_io_registry_entry_from_path, body);
    };
    CHECK(!lookup("IOService:/IOResources/AppleKeyStore") && msg[1] == 40 && msg[7]);
    auto service = msg[7];
    CHECK(!lookup("IOService:/AppleKeyStore") && msg[1] == 40 && msg[7] == service);
    CHECK(!lookup("IOService:/IOResources/AppleKeyStorX") && msg[1] == 36 && msg[8] == 0xe00002f0);
    uint32_t open[]{2, task, 0, 19 << 16, 0, 0, 1 << 24, 0, 0, 1, 0, 0, 1, 0};
    CHECK(!rpc(service, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    auto client = msg[7];
    uint32_t getSystem[15]{0, 1, 14};
    getSystem[10] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, getSystem) && msg[1] == 60 && !msg[8] && !msg[9] &&
          msg[10] == 1 && !msg[11] && !msg[12] && !msg[13] && !msg[14]);
    getSystem[10] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, getSystem) && msg[1] == 36 && msg[8] == 0xe00002c2);
    uint32_t query[17]{0, 1, 7, 1};
    query[12] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, query) && msg[1] == 60 && !msg[8] && msg[10] == 1 && msg[11] == 6);
    query[12] = 0;
    constexpr uint8_t der[]{0x31, 10, 0x30, 8, 0x0c, 3, 's', 'l', 's', 2, 1, 3};
    for (auto selector : {17u, 35u}) {
        query[2] = selector;
        query[11] = selector == 17 ? 4096 : sizeof der;
        CHECK(!rpc(client, MIG_io_connect_method, query) && msg[1] == 64 && !msg[8] && msg[9] == sizeof der &&
              !std::memcmp(msg + 10, der, sizeof der) && !msg[13] && !msg[14] && !msg[15]);
        query[5] = 1;
        CHECK(!rpc(client, MIG_io_connect_method, query) && msg[1] == 36 && msg[8] == 0xe00002c2);
        query[5] = 0;
        query[11] = sizeof der - 1;
        CHECK(!rpc(client, MIG_io_connect_method, query) && msg[1] == 36 && msg[8] == 0xe00002bf);
    }
    CHECK(!rpc(client, MIG_io_service_close) && !msg[8]);
    return 0;
}

static int systemPower() {
    Guest guest;
    iuwp::Ports app(123);
    app.enableIOKit(true);
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap);
    auto reply = trap(M_mach_reply_port), wake = trap(M_mach_reply_port), notify = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}, bool complex = false) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{complex ? 0x80001513u : 0x1513u, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 3, size, sizeof msg, reply});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[7]);
    auto main = msg[7];
    uint32_t path[15]{0, 1, 0, 42};
    CHECK(!rpc(main, MIG_io_registry_get_root_entry, path) && int32_t(msg[8]) == -304);
    CHECK(!rpc(main, MIG_io_registry_get_root_entry) && msg[1] == 40 && msg[7] && msg[7] != main);
    const auto registry = msg[7];
    CHECK(!rpc(main, MIG_io_registry_get_root_entry) && msg[7] == registry);
    auto kernelNumber = [&](std::string_view key, uint32_t expected) {
        uint32_t query[20]{0, 1, 0, 1, 0, 0, uint32_t(key.size() + 1)};
        auto end = 7 + (key.size() + 4) / 4;
        CHECK(end + 5 <= std::size(query));
        std::memcpy(query + 7, key.data(), key.size());
        query[end + 1] = 4096;
        query[end + 3] = 16;
        auto body = std::span(query, end + 5);
        CHECK(!rpc(registry, MIG_io_registry_entry_get_property_bin_buf, body));
        if (expected == UINT32_MAX) {
            CHECK(msg[1] == 36 && msg[8] == 0xe00002f0);
            return 0;
        }
        const uint32_t number[]{0xd3, 0x84000020, expected, 0};
        CHECK(msg[1] == 64 && msg[13] == 16 && !msg[15] && !std::memcmp(msg + 1024, number, 16));
        guest.nextMapping = 8192;
        CHECK(!rpc(registry, MIG_io_registry_entry_get_property_bin, body.first(end + 1)) &&
              msg[1] == 56 && msg[7] == 8192 && msg[10] == 16 && !std::memcmp(msg + 2048, number, 16));
        return 0;
    };
    CHECK(!kernelNumber("OSKernelCPUType", 0x0100000c));
    CHECK(!kernelNumber("OSKernelCPUSubtype", 0));
    app.kernel.arm64e = true;
    CHECK(!kernelNumber("OSKernelCPUSubtype", 2));
    CHECK(!kernelNumber("UnknownCPUProperty", UINT32_MAX));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, registry}));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, registry}));
    std::memcpy(path + 4, "IOPower:/IOPowerConnection/IOPMrootDomain", 42);
    path[3] = 41;
    CHECK(!rpc(main, MIG_io_registry_entry_from_path, path) && int32_t(msg[8]) == -304);
    path[3] = 42;
    CHECK(!rpc(main, MIG_io_registry_entry_from_path, path) && msg[1] == 40 && msg[7]);
    auto root = msg[7];
    uint32_t match[15]{0, 1, 48, 0xd3, 0x81000001, 0x08000010};
    std::memcpy(match + 6, "IOProviderClass", 16);
    match[10] = 0x8900000e;
    std::memcpy(match + 11, "IOPMrootDomain", 14);
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, match) && msg[1] == 40 && msg[7] == root);
    match[10] = 0x8900000f;
    std::memcpy(match + 11, "IOPMPowerSource", 15);
    CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, match) && msg[1] == 40 && msg[7]);
    auto iterator = msg[7];
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && msg[7] && msg[7] != root);
    auto source = msg[7];
    CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    iuwp::IOPowerSample sample{1, 128, 100};
    app.kernel.readPower = [&] { return sample; };
    uint32_t all[]{0, 1, 4096, 0, 512, 0};
    auto data = msg + 1024;
    CHECK(!rpc(source, MIG_io_registry_entry_get_properties_bin_buf, all) && msg[1] == 64 && !msg[15]);
    CHECK(data[0] == 0xd3 && data[1] == 0x81000003 && !std::memcmp(data + 3, "ExternalConnected", 18));
    CHECK(data[8] == 0x0b000001 && data[msg[13] / 4 - 1] == 0x8b000000);
    CHECK(sample.serialize("CurrentCapacity").empty());
    uint32_t single[16]{0, 1, 0, 1, 0, 0, 16};
    std::memcpy(single + 7, "CurrentCapacity", 16);
    single[12] = 4096;
    single[14] = 128;
    CHECK(!rpc(source, MIG_io_registry_entry_get_property_bin_buf, single) && msg[8] == 0xe00002f0);
    sample = {1, 8, 57};
    CHECK(!rpc(source, MIG_io_registry_entry_get_property_bin_buf, single) && msg[13] == 16 && !msg[15]);
    CHECK(data[0] == 0xd3 && data[1] == 0x84000020 && data[2] == 57 && !data[3]);
    CHECK(!rpc(source, MIG_io_registry_entry_get_properties_bin_buf, all) && data[1] == 0x81000007);
    guest.nextMapping = 8192;
    CHECK(!rpc(source, MIG_io_registry_entry_get_properties_bin) && msg[1] == 56 && msg[10] && msg[10] == msg[13]);
    CHECK(msg[7] == 8192 && !std::memcmp(data, msg + 2048, msg[10]));
    all[3] = 0xffffffff;
    all[2] = 0xffffffff;
    CHECK(!rpc(source, MIG_io_registry_entry_get_properties_bin_buf, all) && int32_t(msg[8]) == -304);
    sample = {};
    CHECK(sample.serialize().empty());
    for (auto id : {MIG_io_object_get_class, MIG_io_registry_entry_get_name})
        CHECK(!rpc(root, id) && !msg[8] && msg[10] == 15 && !std::memcmp(msg + 11, "IOPMrootDomain", 15));
    CHECK(!rpc(root, MIG_io_registry_entry_get_registry_entry_id) && !msg[8] && msg[9] == 0x2005 && msg[10] == 1);
    uint32_t conforms[8]{0, 1, 0, 15};
    std::memcpy(conforms + 4, "IOPMrootDomain", 15);
    CHECK(!rpc(root, MIG_io_object_conforms_to, conforms) && !msg[8] && msg[9]);
    conforms[4] ^= 1;
    CHECK(!rpc(root, MIG_io_object_conforms_to, conforms) && !msg[8] && !msg[9]);
    uint32_t general[14]{1, wake, 0, 20 << 16, 0, 1, 0, 18};
    std::memcpy(general + 8, "IOGeneralInterest", 18);
    CHECK(!rpc(root, 2869, general, true) && msg[1] == 40 && msg[7]);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, msg[7]}));
    match[10] = 0x8900000d;
    std::memset(match + 11, 0, 16);
    std::memcpy(match + 11, "AppleKeyStore", 13);
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, match) && msg[1] == 40 && msg[7]);
    auto aks = msg[7];
    CHECK(aks == app.kernel.aksService);
    uint32_t events[22]{};
    std::memcpy(events, general, sizeof general);
    events[13] = 4;
    CHECK(!rpc(aks, 2869, events, true) && msg[1] == 40 && msg[7] && msg[7] != aks);
    auto registration = msg[7];
    CHECK(!rpc(registration, MIG_io_object_get_retain_count) && msg[9] == 1);
    CHECK(!app.messageSize(wake));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, registration}));
    events[13] = 5;
    CHECK(!rpc(aks, 2869, events, true) && int32_t(msg[8]) == -304);
    uint32_t open[]{2, task, 0, 19 << 16, 0, 0, 1 << 24, 0, 0, 1, 1, 0, 1, 0};
    CHECK(!rpc(root, MIG_io_service_open_extended, open, true) && int32_t(msg[8]) == -304);
    open[10] = 0;
    CHECK(!rpc(root, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    auto client = msg[7];
    uint32_t interest[23]{1, wake, 0, 20 << 16, 0, 1, 0, 24};
    std::memcpy(interest + 8, "IOAppPowerStateInterest", 24);
    interest[14] = 5;
    CHECK(!rpc(root, 2869, interest, true) && int32_t(msg[8]) == -304);
    interest[14] = 4;
    CHECK(!rpc(aks, 2869, interest, true) && int32_t(msg[8]) == -304);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, aks}));
    CHECK(!rpc(root, 2869, interest, true) && msg[1] == 40 && msg[7]);
    auto token = msg[7];
    CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap, {task, wake, 70, 0, notify, 21, 0}));
    CHECK(!rpc(token, MIG_io_iterator_next) && int32_t(msg[8]) == -303);
    CHECK(!rpc(token, MIG_io_object_get_retain_count) && msg[9] == 1);
    CHECK(!rpc(client, MIG_io_service_close) && !msg[8] && !app.messageSize(notify));
    CHECK(!rpc(client, MIG_io_service_close) && msg[8] == 4);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, token}) && app.messageSize(notify) == 36);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, client}));
    return 0;
}

static std::array<uint32_t, 45> linearSurface(uint32_t format) {
    // IOSurfaceCreate, parent 0, private 17 x 3 with implicit row padding.
    std::array<uint32_t, 45> create{0, 1, 0, 1, 0, 0, 112};
    auto dict = create.data() + 7;
    dict[0] = 0xd3; dict[1] = 0x81000003;
    dict[2] = 0x0800000f; std::memcpy(dict + 3, "IOSurfaceWidth", 15);
    dict[7] = 0x04000020; dict[8] = 17;
    dict[10] = 0x08000010; std::memcpy(dict + 11, "IOSurfaceHeight", 16);
    dict[15] = 0x04000020; dict[16] = 3;
    dict[18] = 0x08000015; std::memcpy(dict + 19, "IOSurfacePixelFormat", 21);
    dict[25] = 0x84000020; dict[26] = format;
    create[39] = 0xc68;
    return create;
}

static int deviceTreeButtons(bool d27ap) {
    Guest guest;
    guest.nextMapping = 8192;
    iuwp::Ports app(123);
    if (d27ap) app.enableIOKit(true);
    else app.enableIOKit();
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto host = trap(M_host_self_trap), reply = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{0x1513, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 3, size, sizeof msg, reply});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    uint32_t tree[9]{0, 1, 0, 13};
    std::memcpy(tree + 4, "IODeviceTree", 13);
    // Profile nodes exist even without an attached display.
    auto buttons = app.kernel.buttons, product = app.kernel.product, chosen = app.kernel.chosen;
    CHECK(bool(chosen) == d27ap && (!d27ap || (chosen != product && chosen != buttons)));
    CHECK(bool(buttons) == d27ap && bool(product) == d27ap && (!d27ap || buttons != product));
    auto profileNodes = [&](uint32_t it) {
        if (d27ap) {
            CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == buttons);
            CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == product);
            CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == chosen);
        }
        CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
        return 0;
    };
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[1] == 40 && msg[7]);
    CHECK(!profileNodes(msg[7]));
    app.setDisplay({390, 844, 3});
    for (auto [node, fullName] : {std::pair{buttons, "IODeviceTree:/buttons"},
                                  std::pair{product, "IODeviceTree:/product"},
                                  std::pair{chosen, "IODeviceTree:/chosen"}}) {
        const auto length = uint32_t(std::strlen(fullName) + 1);
        uint32_t path[10]{0, 1, 0, length};
        std::memcpy(path + 4, fullName, length);
        CHECK(!rpc(main, MIG_io_registry_entry_from_path, path));
        if (!d27ap) {
            CHECK(msg[1] == 36 && msg[8] == 0xe00002f0);
            continue;
        }
        CHECK(msg[1] == 40 && msg[7] == node && node != app.kernel.armIO && node != app.kernel.displayNode);
        CHECK(!rpc(node, MIG_io_registry_entry_get_name) && msg[1] == 52 && !msg[8] && !msg[9] &&
              msg[10] == length - 14 && !std::memcmp(msg + 11, fullName + 14, length - 14));
        CHECK(!rpc(node, MIG_io_object_get_class) && msg[1] == 60 && !msg[8] && !msg[9] &&
              msg[10] == 16 && !std::memcmp(msg + 11, "IORegistryEntry", 16));
    }
    for (auto options : {0u, 1u}) {
        tree[8] = options;
        CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[1] == 40 && msg[7]);
        auto it = msg[7];
        for (int pass = 0; pass < 2; ++pass) {
            if (pass) CHECK(!rpc(it, MIG_io_iterator_reset) && msg[1] == 36 && !msg[8]);
            CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == app.kernel.armIO);
            if (options) CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == app.kernel.displayNode);
            CHECK(!profileNodes(it));
        }
    }
    // D27AP stores little-endian words and NUL-terminated strings as OSData.
    auto property = [&](uint32_t node, std::string_view key, const auto& value) {
        uint32_t expected[]{0xd3, 0x8a000000u | uint32_t(sizeof value), 0, 0};
        static_assert(sizeof value <= 8);
        std::memcpy(expected + 2, &value, sizeof value);
        constexpr auto size = 8 + (sizeof value + 3) / 4 * 4;
        uint32_t query[20]{0, 1, 0, 1, 0, 0, uint32_t(key.size() + 1)};
        auto end = 7 + (key.size() + 4) / 4;
        CHECK(end + 5 <= std::size(query));
        std::memcpy(query + 7, key.data(), key.size());
        query[end + 1] = 4096;
        query[end + 3] = size;
        auto body = std::span(query, end + 5);
        constexpr auto buffered = MIG_io_registry_entry_get_property_bin_buf;
        CHECK(!rpc(app.kernel.displayNode, buffered, body) && msg[1] == 36 && msg[8] == 0xe00002f0);
        if (!d27ap) return 0;
        CHECK(!rpc(node == buttons ? product : buttons, buffered, body) && msg[1] == 36 && msg[8] == 0xe00002f0);
        CHECK(!rpc(node, buffered, body) && msg[1] == 64 && !msg[7] && !msg[10] && msg[13] == size && !msg[15] &&
              !std::memcmp(msg + 1024, expected, size));
        auto mapping = guest.nextMapping;
        CHECK(!rpc(node, MIG_io_registry_entry_get_property_bin, body.first(end + 1)) && msg[1] == 56 &&
              msg[7] == mapping && msg[10] == size && msg[13] == size &&
              !std::memcmp(msg + mapping / 4, expected, size));
        uint32_t scoped[23]{};
        std::memcpy(scoped, tree, 8 * sizeof(uint32_t));
        std::ranges::copy(body.subspan(5), scoped + 8);
        auto plane = std::span(scoped, body.size() + 3);
        CHECK(!rpc(node, buffered, plane) && msg[1] == 64 &&
              msg[13] == size && !std::memcmp(msg + 1024, expected, size));
        scoped[4] ^= 1;
        CHECK(!rpc(node, buffered, plane) && msg[1] == 36 && msg[8] == 0xe00002f0);
        query[7] ^= 1;
        CHECK(!rpc(node, buffered, body) && msg[1] == 36 && msg[8] == 0xe00002f0);
        return 0;
    };
    CHECK(!property(buttons, "home-button-type", 2u));
    CHECK(!property(product, "artwork-scale-factor", 3u));
    CHECK(!property(product, "artwork-device-subtype", 2532u));
    CHECK(!property(product, "artwork-device-idiom", "phone"));
    CHECK(!property(product, "artwork-dynamic-displaymode", "0"));
    CHECK(!property(product, "artwork-display-gamut", "sRGB"));
    CHECK(!property(product, "graphics-featureset-class", "APPLE8"));
    CHECK(!property(chosen, "display-scale", 3u));
    CHECK(!property(chosen, "certificate-production-status", 1u));
    CHECK(!property(chosen, "certificate-security-mode", 1u));
    CHECK(!property(chosen, "effective-production-status-ap", 0u));
    CHECK(!property(chosen, "effective-production-status-sep", 1u));
    CHECK(!property(chosen, "effective-security-mode-ap", 1u));
    CHECK(!property(chosen, "effective-security-mode-sep", 1u));
    iuwp::KernelMessages::IOObject client{0, app.kernel.framebuffer};
    iuwp::KernelMessages::SwapReply offer{};
    iuwp::IOSurfaceStore surfaces;
    iuwp::IOMethodRequest pitch{};
    pitch.selector = 28;
    pitch.scalarCapacity = 1;
    auto dotPitch = [&](uint32_t status) {
        auto reply = app.kernel.framebufferMethod({}, pitch, client, surfaces, offer);
        return reply.size() == (status ? 36 : 60) && iuwp::field<uint32_t>(reply.data() + 32) == status &&
               (status || (iuwp::field<uint32_t>(reply.data() + 40) == 1 &&
                           iuwp::field<uint64_t>(reply.data() + 44) == 460));
    };
    CHECK(dotPitch(d27ap ? 0 : 0xe00002c7));
    app.setDisplay({393, 852, 3});
    CHECK(dotPitch(d27ap ? 0 : 0xe00002c7));
    pitch.scalarCapacity = 2;
    CHECK(dotPitch(0xe00002c2));
    pitch.scalarCapacity = 1;
    app.setDisplay({393, 852, 2});
    CHECK(dotPitch(0xe00002c7));
    app.setDisplay({392, 852, 3});
    CHECK(dotPitch(0xe00002c7));
    if (chosen) {
        uint32_t query[16]{0, 1, 0, 1, 0, 0, 14};
        std::memcpy(query + 7, "display-scale", 14);
        CHECK(!rpc(chosen, MIG_io_registry_entry_get_property_bin_buf, query) &&
              msg[1] == 36 && msg[8] == 0xe00002f0);
    }
    return 0;
}

static int mobileFramebuffer() {
    Guest guest;
    guest.nextMapping = 8192;
    iuwp::Ports app(123);
    app.enableIOKit();
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), host = trap(M_host_self_trap), reply = trap(M_mach_reply_port);
    auto& msg = guest.words;
    auto rpc = [&](uint32_t dest, uint32_t id, std::span<const uint32_t> body = {}, bool complex = false) {
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t head[]{complex ? 0x80001513u : 0x1513u, size, dest, reply, 0, id};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 3, size, sizeof msg, reply});
    };
    CHECK(!rpc(host, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
    auto main = msg[7];
    uint32_t match[16]{0, 1, 52, 0xd3, 0x81000001, 0x08000010};
    std::memcpy(match + 6, "IOProviderClass", 16);
    match[10] = 0x89000013;
    std::memcpy(match + 11, "IOMobileFramebuffer", 19);
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, match) && msg[1] == 40 && !msg[7]);

    // MobileGestalt uses IORegistryCreateIterator with the recursive bit.
    uint32_t tree[9]{0, 1, 0, 13};
    std::memcpy(tree + 4, "IODeviceTree", 13);
    tree[8] = 1;
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[1] == 40 && msg[7]);
    CHECK(!rpc(msg[7], MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);

    app.setDisplay({393, 852, 3});
    {
        uint32_t gpu[15]{0, 1, 48, 0xd3, 0x81000001, 0x08000010};
        std::memcpy(gpu + 6, "IOProviderClass", 16);
        gpu[10] = 0x8900000f;
        std::memcpy(gpu + 11, "IOAcceleratorES", 15);
        auto enumerateEmpty = [&] {
            return !rpc(main, MIG_io_service_get_matching_services_bin, gpu) && msg[1] == 40 && msg[7] &&
                   !rpc(msg[7], MIG_io_iterator_next) && msg[1] == 40 && !msg[7];
        };
        CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, gpu) && msg[1] == 36 && msg[8] == 0xe00002c7);
        app.kernel.scanout = [](iuwp::Frame, uint32_t, uint32_t) { return false; };
        CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, gpu) && msg[1] == 36 && msg[8] == 0xe00002c7);
        CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, gpu) && msg[1] == 40 && !msg[7]);
        gpu[11] ^= 1;
        CHECK(enumerateEmpty());
        app.kernel.scanout = {};
    }
    {
        // CoreBrightness looks up one property, then checks the service class.
        uint32_t query[18]{0, 1, 60, 0xd3, 0x81000001, 0x08000010};
        std::memcpy(query + 6, "IOPropertyMatch", 16);
        query[10] = 0x81000001;
        query[11] = 0x08000012;
        std::memcpy(query + 12, "backlight-control", 18);
        query[17] = 0x8b000001;
        CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, query) && msg[1] == 40 && !msg[7]);
        app.kernel.scanout = [](iuwp::Frame, uint32_t, uint32_t) { return false; };
        CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, query) && msg[1] == 40 && msg[7]);
        auto iterator = msg[7];
        CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && msg[7]);
        auto light = msg[7];
        CHECK(light == app.kernel.backlight && light != app.kernel.framebuffer);
        CHECK(!rpc(iterator, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
        query[17] = 0x8b000000;
        CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, query) && msg[1] == 40 && !msg[7]);
        query[17] = 0x8b000001;
        query[11] ^= 1;
        CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, query) && int32_t(msg[8]) == -304);
        uint32_t conforms[9]{0, 1, 0, 18};
        std::memcpy(conforms + 4, "AppleARMBacklight", 18);
        CHECK(!rpc(light, MIG_io_object_conforms_to, conforms) && msg[1] == 40 && !msg[8] && msg[9] == 1);
        conforms[4] ^= 1;
        CHECK(!rpc(light, MIG_io_object_conforms_to, conforms) && !msg[8] && !msg[9]);
        uint32_t params[17]{0, 1, 0, 1, 0, 0, 20};
        std::memcpy(params + 7, "IODisplayParameters", 20);
        params[13] = 4096;
        params[15] = 128;
        CHECK(!rpc(light, MIG_io_registry_entry_get_property_bin_buf, params) && msg[1] == 64 &&
              !msg[7] && !msg[10] && msg[13] == 92 && !msg[15]);
        const auto data = msg + 1024;
        CHECK(data[0] == 0xd3 && data[1] == 0x81000001 && data[2] == 0x0800000b &&
              !std::memcmp(data + 3, "brightness", 11) && data[6] == 0x81000003);
        CHECK(!std::memcmp(data + 8, "min", 4) && data[9] == 0x04000020 && !data[10] && !data[11]);
        CHECK(!std::memcmp(data + 13, "max", 4) && data[14] == 0x04000020 && data[15] == 65535 && !data[16]);
        CHECK(!std::memcmp(data + 18, "value", 6) && data[20] == 0x84000020 && data[21] == 65535 && !data[22]);
        params[7] ^= 1;
        CHECK(!rpc(light, MIG_io_registry_entry_get_property_bin_buf, params) && msg[8] == 0xe00002f0);
        // Read the two calibration properties on the IOService plane
        // with kIORegistryIterateRecursively | kIORegistryIterateParents.
        auto readLight = [&](std::string_view key) {
            uint32_t body[24]{0, 1, 0, 10};
            std::memcpy(body + 4, "IOService", 10);
            body[8] = uint32_t(key.size() + 1);
            auto end = 9 + (key.size() + 4) / 4;
            if (end + 5 > std::size(body)) return 0u;
            std::memcpy(body + 9, key.data(), key.size());
            body[end] = 3;
            body[end + 1] = 4096;
            body[end + 3] = 512;
            if (rpc(light, MIG_io_registry_entry_get_property_bin_buf, std::span(body, end + 5)) ||
                msg[1] != 64 || msg[7] || msg[10] || msg[15]) return 0u;
            return msg[13];
        };
        CHECK(readLight("backlight-control") == 8 && data[0] == 0xd3 && data[1] == 0x8b000001);
        auto bytes = readLight("backlight-calibration-parameters");
        iuwp::IOPropertyInfo fields[6]{};
        CHECK(bytes && bytes <= 512 && iuwp::ioServiceMatch({reinterpret_cast<const uint8_t*>(data), bytes}, fields));
        const char* names[]{"lMaxProduct", "lMidProduct", "lMinProduct", "lMaxPanel", "lMidPanel", "lMinPanel"};
        for (size_t i = 0; i < 6; ++i)
            CHECK(fields[i].key == names[i] && fields[i].kind == 4 && fields[i].scalar == fields[i % 3].scalar);
        CHECK(readLight("backlight-marketing-table") == 28 && data[0] == 0xd3 && data[1] == 0x8a000014);
        CHECK(data[2] == fields[2].scalar && data[4] == fields[1].scalar && data[6] == fields[0].scalar);
        for (size_t i = 2; i < 6; ++i) CHECK(data[i] && data[i] < data[i + 1]);
        CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, light}));
        CHECK(rpc(light, MIG_io_object_conforms_to, conforms) == idroid::ipc::MACH_SEND_INVALID_DEST);
        app.kernel.scanout = {};
    }
    uint32_t path[10]{0, 1, 0, 21}, plane[8]{0, 1, 0, 13};
    std::memcpy(path + 4, "IODeviceTree:/arm-io", 21);
    std::memcpy(plane + 4, "IODeviceTree", 13);
    CHECK(!rpc(main, MIG_io_registry_entry_from_path, path) && msg[1] == 40 && msg[7]);
    auto arm = msg[7];
    CHECK(!rpc(arm, MIG_io_registry_entry_get_child_iterator, plane) && msg[1] == 40 && msg[7]);
    auto it = msg[7];
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7]);
    auto node = msg[7];
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);

    // The same nodes as the direct path and child iterator, in depth-first
    // order. Flat and recursive cursors must be independent and resettable.
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[1] == 40 && msg[5] == 2906 && msg[7]);
    auto recursive = msg[7];
    tree[8] = 0;
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[1] == 40 && msg[7] && msg[7] != recursive);
    auto flat = msg[7];
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[7] == arm);
    CHECK(!rpc(flat, MIG_io_iterator_next) && msg[7] == arm);
    CHECK(!rpc(flat, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[7] == node);
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    CHECK(!rpc(recursive, MIG_io_iterator_reset) && msg[1] == 36 && !msg[8]);
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[7] == arm);
    CHECK(!rpc(recursive, MIG_io_iterator_next) && msg[7] == node);
    CHECK(!rpc(arm, MIG_io_registry_entry_get_name) && msg[1] == 52 && !msg[8] && !msg[9] &&
          msg[10] == 7 && !std::memcmp(msg + 11, "arm-io", 7));
    CHECK(!rpc(node, MIG_io_registry_entry_get_name) && msg[1] == 52 && !msg[8] && !msg[9] &&
          msg[10] == 6 && !std::memcmp(msg + 11, "disp0", 6));
    for (auto entry : {arm, node}) {
        CHECK(!rpc(entry, MIG_io_object_get_class) && msg[1] == 60 && !msg[8] && !msg[9] &&
              msg[10] == 16 && !std::memcmp(msg + 11, "IORegistryEntry", 16));
    }
    CHECK(!rpc(main, MIG_io_registry_create_iterator, plane) && int32_t(msg[8]) == -304); // missing options
    tree[8] = 2;
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[8] == 0xe00002c7);
    tree[8] = 1;
    tree[4] ^= 1;
    CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && msg[8] == 0xe00002f0);
    tree[4] ^= 1;
    for (auto i : {0, 1, 2, 3, 7}) {
        tree[i] ^= 1;
        CHECK(!rpc(main, MIG_io_registry_create_iterator, tree) && int32_t(msg[8]) == -304);
        tree[i] ^= 1;
    }

    auto property = [&](bool buffered, uint32_t address = 0, uint32_t length = 0, bool missing = false) {
        // Empty plane, "device_type" and zero options. Both keys include the final NUL.
        uint32_t body[15]{0, 1, 0, 1, 0, 0, 12};
        std::memcpy(body + 7, missing ? "missing_key" : "device_type", 12);
        body[11] = address;
        body[13] = length;
        return rpc(node, buffered ? MIG_io_registry_entry_get_property_bin_buf : MIG_io_registry_entry_get_property_bin,
                   std::span<const uint32_t>(body, buffered ? 15 : 11));
    };
    auto checkType = [&](size_t address) {
        auto p = msg + address / 4;
        return p[0] == 0xd3 && p[1] == 0x8a000012 && !std::memcmp(p + 2, "display-subsystem", 18);
    };
    constexpr uint32_t buffer = 4096;
    uint32_t armProperty[14]{0, 1, 0, 1, 0, 0, 5, 0, 0, 0, buffer, 0, 32, 0};
    std::memcpy(armProperty + 7, "name", 5);
    CHECK(!rpc(arm, MIG_io_registry_entry_get_property_bin_buf, armProperty) &&
          msg[1] == 64 && msg[13] == 16 && !std::memcmp(msg + buffer / 4 + 2, "arm-io", 7));
    armProperty[7] ^= 1;
    CHECK(!rpc(arm, MIG_io_registry_entry_get_property_bin_buf, armProperty) && msg[8] == 0xe00002f0);
    msg[buffer / 4] = 0xabcdef;
    CHECK(!property(true, buffer, 27) && msg[0] == 0x80001200 && msg[1] == 64 && msg[6] == 1 &&
          msg[7] == 8192 && !msg[8] && msg[9] == 0x01000101 && msg[10] == 28 && !msg[11] && msg[12] == 1 &&
          !msg[13] && !msg[14] && msg[15] == 28 && checkType(8192) && msg[buffer / 4] == 0xabcdef);
    CHECK(!property(true, buffer, 28) && msg[1] == 64 && !msg[7] && !msg[8] && !msg[10] &&
          msg[13] == 28 && !msg[14] && !msg[15] && checkType(buffer));
    CHECK(!property(false) && msg[1] == 56 && msg[7] == 8220 && !msg[8] && msg[10] == 28 &&
          msg[13] == 28 && checkType(8220));
    CHECK(!property(true, sizeof msg - 4, 28) && msg[1] == 36 && msg[8]);
    CHECK(!property(true, buffer, 28, true) && msg[1] == 36 && msg[8]);

    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, match) && msg[1] == 40 && msg[7]);
    auto service = msg[7];
    CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, match) && msg[1] == 40 && msg[7]);
    it = msg[7];
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] == service);
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && !msg[7]);
    uint32_t open[]{2, task, 0, 19 << 16, 0, 0, 1 << 24, 0, 0, 1, 0, 0, 1, 0};
    CHECK(!rpc(service, MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    auto client = msg[7];
    uint32_t size[15]{0, 1, 8};
    size[10] = 2;
    CHECK(!rpc(client, MIG_io_connect_method, size) && msg[1] == 68 && msg[5] == 2965 &&
          !msg[8] && !msg[9] && msg[10] == 2 && msg[11] == 1179 && !msg[12] &&
          msg[13] == 2556 && !msg[14] && !msg[15] && !msg[16]);
    uint32_t panelState[15]{0, 1, 18}, power[17]{0, 1, 12, 1}, waitPower[21]{0, 1, 6, 3, 0, 0, 0x80000003};
    panelState[10] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, panelState) && msg[1] == 60 && msg[10] == 1 && msg[11] == 1);
    CHECK(!rpc(client, MIG_io_connect_method, power) && msg[1] == 52 && !msg[8]);
    CHECK(!rpc(client, MIG_io_connect_method, waitPower) && msg[8] == 0xe00002d5);
    panelState[2] = 25;
    CHECK(!rpc(client, MIG_io_connect_method, panelState) && msg[1] == 60 && msg[11] == 1);
    waitPower[6] = 4;
    CHECK(!rpc(client, MIG_io_connect_method, waitPower) && msg[1] == 52 && !msg[8]);
    power[4] = 2;
    CHECK(!rpc(client, MIG_io_connect_method, power) && msg[8] == 0xe00002c2);
    power[4] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, power) && !msg[8]);
    waitPower[6] = 0x80000003;
    CHECK(!rpc(client, MIG_io_connect_method, waitPower) && !msg[8]);
    waitPower[4] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, waitPower) && msg[8] == 0xe00002c7);
    CHECK(!rpc(client, MIG_io_service_close) && msg[1] == 36 && !msg[8]);
    CHECK(!rpc(client, MIG_io_connect_method, size) && msg[1] == 36 && msg[8]);

    // IOSurface.framework locates the root by registry name, not class.
    uint32_t root[15]{0, 1, 48, 0xd3, 0x81000001, 0x0800000c};
    std::memcpy(root + 6, "IONameMatch", 12);
    root[9] = 0x89000011;
    std::memcpy(root + 10, "IOCoreSurfaceRoot", 17);
    root[10] ^= 1;
    CHECK(!rpc(main, MIG_io_service_get_matching_service_bin, root) && msg[1] == 40 && !msg[7]);
    root[10] ^= 1;
    CHECK(!rpc(main, MIG_io_service_get_matching_services_bin, root) && msg[1] == 40 && msg[7]);
    it = msg[7];
    CHECK(!rpc(it, MIG_io_iterator_next) && msg[1] == 40 && msg[7] && msg[7] != service);
    CHECK(!rpc(msg[7], MIG_io_service_open_extended, open, true) && msg[1] == 52 && msg[7] && !msg[12]);
    client = msg[7];
    CHECK(!rpc(client, MIG_io_connect_method, size) && msg[1] == 36 && msg[8] == 0xe00002c7);
    uint32_t limits[15]{0, 1, 13};
    limits[9] = 39;
    CHECK(!rpc(client, MIG_io_connect_method, limits) && msg[1] == 36 && msg[8] == 0xe00002c2);
    limits[9] = 40;
    CHECK(!rpc(client, MIG_io_connect_method, limits) && msg[1] == 92 && !msg[8] && msg[9] == 40 &&
          msg[10] == 63 && msg[11] == 63 && msg[12] == 262144 && !msg[13] && msg[14] == 16384 && !msg[15] &&
          msg[16] == 16384 && !msg[17] && msg[18] == 0x10000 && !msg[19] && !msg[20] && !msg[21] && !msg[22]);
    auto create = linearSurface(0x42475241);
    auto dict = create.data() + 7;
    iuwp::IOPropertyInfo fields[3]{};
    auto properties = std::span(reinterpret_cast<const uint8_t*>(dict), 112);
    CHECK(iuwp::ioServiceMatch(properties, fields) && fields[0].key == "IOSurfaceWidth" &&
          fields[0].kind == 4 && fields[0].scalar == 17 && fields[1].scalar == 3 &&
          fields[2].key == "IOSurfacePixelFormat" && fields[2].scalar == 0x42475241);
    CHECK(iuwp::ioServiceMatch(properties, std::span(fields).first(1)) && !fields[0].kind);
    auto& views = guest.sessionViews;
    auto surfaceTrap = [&](uint32_t index, uint32_t id, uint64_t options = 0, uint64_t seed = 0) {
        return trap(M_iokit_user_client_trap, {client, index, id, options, seed});
    };
    auto created = [&] {
        return msg[1] == 340 && msg[5] == 2965 && !msg[8] && msg[9] == 0x120 && msg[16] &&
               !msg[82] && !msg[83] && !msg[84];
    };
    auto sendOnly = [&](uint32_t port, std::span<const uint32_t> body, uint32_t dest = 0) {
        uint32_t bytes = uint32_t(24 + body.size_bytes());
        uint32_t head[]{0x1513, bytes, dest ? dest : client, port, 0, MIG_io_connect_method};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return trap(M_mach_msg_trap, {0, 1, bytes});
    };
    guest.sessionLimit = 1; // A failed state mapping must unwind the pixel mapping.
    CHECK(!rpc(client, MIG_io_connect_method, create) && msg[1] == 36 && msg[8] == 0xe00002bd && views.empty());
    guest.sessionLimit = 4;
    // IOSurfaceCreate supplies a descriptive name even if the caller does not.
    uint32_t named[54]{};
    std::ranges::copy(create, named);
    named[6] += 36; ++named[8]; named[32] &= 0x7fffffff;
    named[35] = 0x0800000e;
    std::memcpy(named + 36, "IOSurfaceName", 14);
    named[40] = 0x8900000b;
    std::memcpy(named + 41, "RenderProbe", 12);
    named[48] = 0xc68;
    app.trace = true;
    CHECK(!rpc(client, MIG_io_connect_method, named) && created() && views.size() == 2);
    app.trace = false;
    CHECK(!surfaceTrap(5, msg[16]) && views.empty());
    named[40] = 0x8800000c;
    CHECK(!rpc(client, MIG_io_connect_method, named) && created());
    CHECK(!surfaceTrap(5, msg[16]) && views.empty());
    for (auto invalid : {0x8800000bu, 0x8900000du, 0x89000101u, 0x8a00000cu, 0x8c000002u}) {
        named[40] = invalid;
        CHECK(!rpc(client, MIG_io_connect_method, named) && msg[1] == 36 && msg[8] == 0xe00002c2 && views.empty());
    }
    named[40] = 0x8900000c;
    named[42] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, named) && msg[1] == 36 && msg[8] == 0xe00002c2 && views.empty());
    // The display renderer allocates a padded 1179 x 2556 BGRA buffer.
    std::vector<uint32_t> panel{0xd3, 0x8100000b};
    auto textField = [&](uint32_t type, std::string_view value) {
        panel.push_back(type | uint32_t(value.size()));
        auto i = panel.size();
        panel.resize(i + (value.size() + 3) / 4);
        std::memcpy(panel.data() + i, value.data(), value.size());
        return i;
    };
    auto keyField = [&](const char* value) { textField(0x08000000, {value, std::strlen(value) + 1}); };
    auto intField = [&](const char* key, uint32_t value) {
        keyField(key);
        panel.insert(panel.end(), {0x04000020, value, 0});
    };
    intField("IOSurfaceWidth", 1179); intField("IOSurfaceBytesPerElement", 4);
    intField("IOSurfacePixelFormat", 0x42475241); intField("IOSurfaceBytesPerRow", 4864);
    intField("IOSurfaceHeight", 2556); intField("IOSurfaceCacheMode", 0);
    intField("IOSurfaceAllocSize", 12435456); intField("IOSurfaceMapCacheAttribute", 1);
    keyField("IOSurfacePixelSizeCastingAllowed");
    auto flag = panel.size();
    panel.push_back(0x0b000001);
    keyField("IOSurfaceMemoryRegion");
    auto pool = textField(0x09000000, "PurpleGfxMem");
    keyField("IOSurfaceName");
    textField(0x89000000, "RenderProbe");
    auto layout = [&] { return iuwp::ioSurfaceLayout({reinterpret_cast<const uint8_t*>(panel.data()), panel.size() * 4}); };
    CHECK(panel.size() * 4 == 436 && layout() && layout()->stride == 4864 && layout()->allocSize == 12435456);
    panel[pool] ^= 1;
    CHECK(!layout());
    panel[pool] ^= 1;
    panel[flag] = 0x0b000002;
    CHECK(!layout());
    // 24C69 CoreVideo, including the memory-region hint seen on the
    // 293 x 633 Mercury snapshot. References count keys and arrays too.
    panel = {0xd3, 0x81000010};
    intField("IOSurfaceElementWidth", 1);
    intField("IOSurfaceOffset", 0);
    keyField("IOSurfacePlaneComponentNames");
    auto namesAt = panel.size();
    panel.insert(panel.end(), {0x02000004, 0x04000020, 4, 0, 0x04000020, 3, 0,
                               0x04000020, 2, 0, 0x8c000002});
    intField("IOSurfaceAllocSize", 778304);
    auto allocAt = panel.size() - 2;
    keyField("IOSurfaceBytesPerElement");
    panel.push_back(0x0c000007);
    keyField("IOSurfacePlaneComponentBitDepths");
    auto depthsAt = panel.size();
    panel.insert(panel.end(), {0x02000004, 0x04000020, 8, 0, 0x0c00000f, 0x0c00000f, 0x8c00000f});
    intField("IOSurfaceBytesPerRow", 1216);
    intField("IOSurfaceWidth", 293);
    intField("IOSurfacePixelFormat", iuwp::surfaceBGRA);
    auto formatAt = panel.size() - 2;
    keyField("IOSurfaceMemoryRegion");
    textField(0x09000000, "PurpleGfxMem");
    keyField("IOSurfacePlaneComponentRanges");
    auto rangesAt = panel.size();
    panel.insert(panel.end(), {0x02000004, 0x0c000002, 0x0c000002, 0x0c000002, 0x8c000002});
    keyField("IOSurfaceName");
    textField(0x09000000, "CoreVideo");
    intField("IOSurfaceHeight", 633);
    keyField("IOSurfaceSubsampling");
    panel.push_back(0x0c000002);
    auto subAt = panel.size() - 1;
    keyField("IOSurfaceNonPurgeable");
    panel.push_back(0x0b000001);
    keyField("IOSurfaceElementHeight");
    panel.push_back(0x8c000002);
    const iuwp::IOSurfaceLayout thumbnail{293, 633, 1216, 0, iuwp::surfaceBGRA, 778304, 4};
    CHECK(panel.size() * 4 == 676 && layout() == thumbnail);
    auto reject = [&](size_t i, uint32_t value) {
        auto original = std::exchange(panel[i], value);
        bool rejected = !layout();
        panel[i] = original;
        return rejected;
    };
    CHECK(reject(namesAt, 0x02000003) && reject(namesAt + 2, 1) && reject(namesAt + 10, 0x0c000002));
    CHECK(reject(depthsAt + 2, 10) && reject(depthsAt + 4, 0x0c000010) &&
          reject(rangesAt + 1, 0x0c000004) && reject(subAt, 0x0c000007));
    CHECK(reject(allocAt, 1216 * 633 - 1) && reject(formatAt, iuwp::surfaceW30R));
    panel = {0xd3, 0x81000006};
    intField("IOSurfaceBytesPerElement", 2);
    auto elementAt = panel.size() - 2;
    intField("IOSurfaceWidth", 288); intField("IOSurfaceHeight", 288);
    intField("IOSurfaceBytesPerRow", 576);
    auto pitchAt = panel.size() - 2;
    intField("IOSurfacePixelFormat", iuwp::surfaceLA08);
    keyField("IOSurfaceName");
    textField(0x89000000, "mask");
    const iuwp::IOSurfaceLayout maskLayout{288, 288, 576, 0, iuwp::surfaceLA08, 165888, 2};
    CHECK(layout() == maskLayout && reject(elementAt, 4) && reject(pitchAt, 574));
    // IconServices requests ordinary, unprotected BGRA icon storage.
    panel = {0xd3, 0x81000009};
    intField("IOSurfaceCacheMode", 0); intField("IOSurfaceWidth", 192);
    intField("IOSurfacePixelFormat", 0x42475241); intField("IOSurfaceBytesPerRow", 768);
    intField("IOSurfaceHeight", 192);
    intField("IOSurfaceAllocateFromSuperbuffer", 0);
    auto superbuffer = panel.size() - 2;
    intField("IOSurfaceProtectionOptions", 0);
    auto protection = panel.size() - 2;
    intField("IOSurfaceBytesPerElement", 4);
    keyField("IOSurfaceName");
    textField(0x89000000, "iconservicesagent");
    const iuwp::IOSurfaceLayout icon{192, 192, 768, 0, 0x42475241, 147456, 4};
    CHECK(layout() == icon);
    for (auto index : {superbuffer, protection}) {
        panel[index] = 1;
        CHECK(!layout());
        panel[index] = 0;
    }
    // An integer reference to width must not bypass the zero-only rule.
    panel[protection - 1] = 0x0c000004;
    panel.erase(panel.begin() + protection, panel.begin() + protection + 2);
    CHECK(!layout());
    panel[protection - 1] = 0x0c000002;
    CHECK(layout() == icon);
    // 24C69 iconservicesagent supplies no pitch or allocation size for RGhA.
    for (uint32_t edge : {42u, 68u, 84u, 124u}) {
        panel = {0xd3, 0x81000005};
        intField("IOSurfaceHeight", edge);
        intField("IOSurfaceWidth", edge);
        intField("IOSurfacePixelFormat", 0x52476841);
        intField("IOSurfaceBytesPerElement", 8);
        auto element = panel.size() - 2;
        keyField("IOSurfaceName");
        textField(0x89000000, "iconservicesagent");
        const auto pitch = (edge * 8 + 63) & ~63u;
        iuwp::IOSurfaceLayout half{edge, edge, pitch, 0, 0x52476841, pitch * edge, 8};
        CHECK(layout() == half);
        panel[element] = 4;
        CHECK(!layout());
        half.stride = edge * 4;
        CHECK(!iuwp::validSurfaceLayout(half));
        half.stride = edge * 8 + 4;
        CHECK(!iuwp::validSurfaceLayout(half));
        half.stride = pitch;
        --half.allocSize;
        CHECK(!iuwp::validSurfaceLayout(half));
    }
    // SpringBoard 24C69 on D27. The full-screen intermediate has padding
    // and a different format from the final BGRA framebuffer.
    panel = {0xd3, 0x8100000a};
    intField("IOSurfaceWidth", 1170); intField("IOSurfaceBytesPerElement", 4);
    intField("IOSurfacePixelFormat", 0x77333072); intField("IOSurfaceBytesPerRow", 4864);
    intField("IOSurfaceHeight", 2532); intField("IOSurfaceCacheMode", 1024);
    intField("IOSurfaceAllocSize", 12320768); intField("IOSurfaceMapCacheAttribute", 2);
    keyField("IOSurfacePixelSizeCastingAllowed");
    panel.push_back(0x0b000001);
    keyField("IOSurfaceName");
    textField(0x89000000, "SpringBoard");
    const iuwp::IOSurfaceLayout wide{1170, 2532, 4864, 0, 0x77333072, 12320768, 4, 1024};
    CHECK(panel.size() * 4 == 392 && layout() == wide);
    auto invalidWide = wide;
    invalidWide.allocSize = wide.stride * wide.height - 1;
    CHECK(!iuwp::validSurfaceLayout(invalidWide));
    invalidWide = wide;
    invalidWide.bytesPerElement = 3;
    CHECK(!iuwp::validSurfaceLayout(invalidWide));
    // CMPhoto uses symbols from plane zero as the keys of plane one.
    for (uint32_t bytes : {1u, 2u}) {
        const auto format = bytes == 1 ? iuwp::surface420f : iuwp::surfaceXf20;
        const uint32_t row = bytes == 1 ? 128 : 192;
        const iuwp::IOSurfaceLayout video{84, 84, bytes == 1 ? 208u : 308u, 0, format,
                                           bytes == 1 ? 17536u : 25936u, 1};
        const iuwp::IOSurfacePlaneStorage padded{512, row, row * 88};
        CHECK(iuwp::validSurfaceLayout(video, padded));
        CHECK(!iuwp::validSurfaceLayout(video) &&
              !iuwp::validSurfaceLayout(video, {0, row, row * 88}) &&
              !iuwp::validSurfaceLayout(video, {512, row - 64, row * 88}) &&
              !iuwp::validSurfaceLayout(video, {512, row, row * 82}) &&
              !iuwp::validSurfaceLayout(video, {512, row, row * 89}) &&
              !iuwp::validSurfaceLayout(video, {512, row, row * 90}) &&
              !iuwp::validSurfaceLayout(video, {512, row, 0xffffff00}));
        auto truncated = video;
        truncated.allocSize = 512 + row * 132 - 1;
        CHECK(!iuwp::validSurfaceLayout(truncated, padded));
        const uint32_t pitch = 128 * bytes, luma = pitch * 96;
        panel = {0xd3, 0x81000006};
        intField("IOSurfaceWidth", 128);
        intField("IOSurfaceHeight", 96);
        intField("IOSurfacePixelFormat", format);
        intField("IOSurfaceAllocSize", luma + luma / 2);
        auto allocation = panel.size() - 2;
        keyField("IOSurfacePlaneInfo");
        auto array = panel.size();
        panel.insert(panel.end(), {0x02000002, 0x01000006});
        keyField("IOSurfacePlaneWidth"); panel.push_back(0x0c000002);
        keyField("IOSurfacePlaneHeight"); panel.push_back(0x0c000004);
        intField("IOSurfacePlaneOffset", 0);
        intField("IOSurfacePlaneBytesPerElement", bytes);
        intField("IOSurfacePlaneSize", luma);
        intField("IOSurfacePlaneBytesPerRow", pitch);
        panel[panel.size() - 3] |= 0x80000000;
        panel.push_back(0x81000006);
        auto chroma = panel.size();
        uint32_t symbol = 12;
        for (uint32_t value : {64u, 48u, luma, 2 * bytes, luma / 2, pitch}) {
            panel.insert(panel.end(), {0x0c000000u | symbol, 0x04000040, value, 0});
            symbol += symbol < 14 ? 1 : 2;
        }
        panel[panel.size() - 3] |= 0x80000000;
        keyField("IOSurfacePreallocPages");
        panel.push_back(0x8b000000);
        CHECK(layout() && layout()->format == format && layout()->stride == pitch);
        for (auto index : {allocation, array, chroma, chroma + 2, chroma + 6, chroma + 10,
                           chroma + 14, chroma + 18, chroma + 22, panel.size() - 1}) {
            panel[index] ^= 1;
            CHECK(!layout());
            panel[index] ^= 1;
        }
        std::vector<uint32_t> request{0, 1, 0, 1, 0, 0, uint32_t(panel.size() * 4)};
        request.insert(request.end(), panel.begin(), panel.end());
        request.insert(request.end(), {0, 0, 0, 0, 0x120, 0, 0, 0, 0, 0});
        CHECK(!rpc(client, MIG_io_connect_method, request) && msg[8] == iuwp::IOSurfaceStore::bad && views.empty());
        request[request.size() - 6] = 0xc68;
        CHECK(!rpc(client, MIG_io_connect_method, request) && !msg[8] && msg[9] == 0x1b8 &&
              msg[1] == 492 && msg[10 + 0x58 / 4] == 2 && views.size() == 2);
        auto second = msg + 10 + 0x120 / 4;
        CHECK(second[0] == 64 && second[2] == 48 && second[6] == luma &&
              second[8] == pitch && second[10] == luma / 2 && second[12] == 0x01010000u + bytes * 2);
        auto planarID = msg[16];
        uint32_t findPlane[17]{0, 1, 4, 1, planarID};
        findPlane[11] = 0x1b7;
        CHECK(!rpc(client, MIG_io_connect_method, findPlane) && msg[8] == iuwp::IOSurfaceStore::bad);
        findPlane[11] = 0x1b8;
        CHECK(!rpc(client, MIG_io_connect_method, findPlane) && !msg[8] && msg[9] == 0x1b8 &&
              msg[16] == planarID && msg[10 + 0x58 / 4] == 2);
        CHECK(!surfaceTrap(5, planarID) && views.size() == 2);
        CHECK(!surfaceTrap(5, planarID) && views.empty());
    }
    for (auto index : {4, 5, 33, 39}) {
        auto saved = create[index];
        create[index] = index == 39 ? 0x11f : 1; // Parent, unknown format or insufficient capacity.
        CHECK(!rpc(client, MIG_io_connect_method, create) && msg[1] == 36 && msg[8] && views.empty());
        create[index] = saved;
    }
    // MACH_RCV_LARGE retains a pending create. A destructive short receive drops it.
    auto pending = trap(M_mach_reply_port);
    CHECK(!sendOnly(pending, create) && app.messageSize(pending) == 340 && views.size() == 2);
    CHECK(trap(M_mach_msg_trap, {0, 6, 0, 24, pending}) == idroid::ipc::MACH_RCV_TOO_LARGE);
    CHECK(app.messageSize(pending) == 340 && views.size() == 2);
    CHECK(trap(M_mach_msg_trap, {0, 2, 0, 24, pending}) == idroid::ipc::MACH_RCV_TOO_LARGE);
    CHECK(!rpc(client, MIG_io_connect_method, limits) && !msg[8] && views.empty());

    CHECK(!rpc(client, MIG_io_connect_method, create) && created() && views.size() == 2);
    uint32_t descriptor[72];
    std::memcpy(descriptor, msg + 10, sizeof descriptor);
    auto id = descriptor[6];
    auto field64 = [&](unsigned i) { return descriptor[i] | uint64_t(descriptor[i + 1]) << 32; };
    auto pixels = field64(0), state = field64(2);
    CHECK(pixels && state && pixels != state && field64(4) == state + 0x2000 &&
          views.contains(pixels) && views.at(pixels).length == 384 &&
          views.contains(state) && views.at(state).length == 0x4000);
    CHECK(field64(8) == 384 && field64(10) == 17 && field64(12) == 3 && field64(14) == 128 &&
          !field64(16) && descriptor[18] == 0x42475241 && descriptor[24] == 0x01010004);
    auto data = static_cast<uint8_t*>(views.at(pixels).owner.get());
    CHECK(!data[0] && !data[383]);
    CHECK(surfaceTrap(3, id) && surfaceTrap(2, id, 4) && surfaceTrap(2, id, 0, sizeof msg));
    CHECK(!surfaceTrap(2, id, 0, buffer) && msg[buffer / 4] == 1);
    CHECK(surfaceTrap(2, id) == 0xe00002d5 && surfaceTrap(3, id, 0, sizeof msg));
    data[383] = 0x5a;
    CHECK(!surfaceTrap(3, id, 0, buffer) && msg[buffer / 4] == 2 && surfaceTrap(3, id));
    CHECK(!surfaceTrap(2, id, 1) && !surfaceTrap(3, id, 1, buffer) && msg[buffer / 4] == 2);

    // 24C69 IOSurfaceClientSetPurgeable takes an ID and a state, returning
    // the previous state. Queries and rejected requests must not alter it.
    uint32_t purge[19]{0, 1, 20, 2, id, 0, 1};
    purge[14] = 1;
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 60 && msg[5] == 2965 && !msg[8] &&
          !msg[9] && msg[10] == 1 && !msg[11] && !msg[12] && !msg[13] && !msg[14]);
    purge[6] = 3;
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 60 && !msg[8] && msg[11] == 1);
    purge[6] = 2;
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 36 && msg[8] == iuwp::IOSurfaceStore::unsupported);
    purge[6] = 4;
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 36 && msg[8] == iuwp::IOSurfaceStore::bad);
    purge[6] = 0;
    for (auto i : {5, 7, 13, 14}) {
        purge[i] ^= 1;
        CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 36 && msg[8]);
        purge[i] ^= 1;
    }
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 60 && !msg[8] && msg[11] == 1);
    purge[6] = 3;
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 60 && !msg[8] && !msg[11]);
    CHECK(data[383] == 0x5a && !surfaceTrap(2, id, 1) && !surfaceTrap(3, id, 1, buffer) && msg[buffer / 4] == 2);

    uint32_t lookup[17]{0, 1, 4, 1, id, 1};
    lookup[11] = 0xc68;
    CHECK(!rpc(client, MIG_io_connect_method, lookup) && msg[1] == 36 && msg[8]);
    lookup[5] = 0;
    CHECK(!rpc(client, MIG_io_connect_method, lookup) && created() && views.size() == 2 &&
          !std::memcmp(descriptor, msg + 10, sizeof descriptor));
    CHECK(!surfaceTrap(5, id) && views.size() == 2 &&
          static_cast<uint8_t*>(views.at(pixels).owner.get())[383] == 0x5a);
    // A queued lookup holds a reference, inaccessible until copyout. Losing
    // the receive right after the last visible release must remove both maps.
    CHECK(!sendOnly(pending, lookup) && app.messageSize(pending) == 340);
    CHECK(!surfaceTrap(5, id) && views.size() == 2 && surfaceTrap(2, id) && surfaceTrap(5, id));
    CHECK(!rpc(client, MIG_io_connect_method, purge) && msg[1] == 36 && msg[8] == iuwp::IOSurfaceStore::missing);
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, pending, 1, UINT32_MAX}));
    CHECK(!rpc(client, MIG_io_connect_method, lookup) && msg[1] == 36 && msg[8] && views.empty());

    // A second surface includes both a nonzero starting offset and row padding.
    // Exercise the real 2865 path with an independent, synchronous host sink.
    uint32_t padded[53]{};
    std::ranges::copy(create, padded);
    padded[6] += 32; ++padded[8]; padded[32] &= 0x7fffffff;
    padded[35] = 0x08000010;
    std::memcpy(padded + 36, "IOSurfaceOffset", 16);
    padded[40] = 0x84000020; padded[41] = 64; padded[47] = 0xc68;
    CHECK(!rpc(client, MIG_io_connect_method, padded) && created() && views.size() == 2);
    auto source = msg[16];
    auto base = msg[10] | (uint64_t(msg[11]) << 32);
    CHECK(views.contains(base) && views.at(base).length == 448);
    auto pixelsIn = static_cast<uint8_t*>(views.at(base).owner.get());
    CHECK(!surfaceTrap(2, source));
    std::memset(pixelsIn, 0xab, 448);
    std::vector<uint8_t> expected(17 * 3 * 4);
    for (size_t i = 0; i < expected.size(); ++i)
        pixelsIn[64 + i / 68 * 128 + i % 68] = expected[i] = uint8_t(i);
    CHECK(!rpc(service, MIG_io_service_open_extended, open, true) && msg[7] && !msg[12]);
    auto fb = msg[7];
    CHECK(!rpc(service, MIG_io_service_open_extended, open, true) && msg[7] && !msg[12]);
    auto other = msg[7];
    uint32_t begin[15]{0, 1, 4}, end[15 + 0x830 / 4]{0, 1, 5, 0, 0x830};
    uint32_t wait[21]{0, 1, 6, 3}, cancel[17]{0, 1, 0x34, 1};
    auto swap = end + 5;
    begin[10] = 1;
    swap[0xdc / 4] = source;
    swap[0x18c / 4] = 1;
    swap[0xf4 / 4] = swap[0x154 / 4] = 17;
    swap[0xf8 / 4] = swap[0x158 / 4] = 3;
    auto method = [&](uint32_t dest, std::span<const uint32_t> body) {
        return !rpc(dest, MIG_io_connect_method, body) && msg[5] == 2965 && !msg[8] &&
               msg[1] == (body[2] == 4 ? 60u : 52u);
    };
    using BootPanel = iuwp::system_process::BootPanel;
    BootPanel screen({17, 3, 1}, nullptr, true), producer({17, 3, 1}, screen.handle());
    BootPanel::Stamp shown{};
    iuwp::Frame panelCopy{};
    CHECK(producer.setPointerSubscription(13, 23, true));
    unsigned attempts = 0, presented = 0;
    iuwp::Frame captured{};
    app.kernel.present = [&](iuwp::Frame) { ++presented; };
    CHECK(!method(fb, begin)); // An application presenter cannot satisfy SwapBegin.
    app.kernel.scanout = [&](iuwp::Frame frame, uint32_t token, uint32_t surface) {
        if (++attempts == 1 || surface != source || token != wait[4]) return false;
        BootPanel::Stamp stamp{13, 23, token, surface, 0};
        if (!producer.publish(frame, stamp)) return false;
        captured.width = frame.width;
        captured.height = frame.height;
        captured.bgra.resize(size_t(frame.width) * frame.height * 4);
        if (!frame.copyScanout || !frame.copyScanout(captured.bgra.data(), size_t(frame.width) * 4)) return false;
        return true;
    };
    // A compositor's initial power-off clears three empty layers. No
    // synthetic frame, application presentation or ordinary swap is posted.
    uint32_t clear[15 + 0x830 / 4]{0, 1, 5, 0, 0x830}, drain[21]{0, 1, 6, 3, 0, 0, 2};
    auto clearBody = clear + 5;
    CHECK(!method(fb, drain) && method(fb, begin));
    clearBody[0xd8 / 4] = msg[11];
    clearBody[0x18c / 4] = clearBody[0x190 / 4] = 0x80000007;
    clearBody[0x194 / 4] = 0xff000000;
    CHECK(!method(fb, clear) && !method(fb, drain));
    bool blank = false;
    app.kernel.initiallyBlank = [&] { return blank; };
    CHECK(!method(fb, clear));
    blank = true;
    clearBody[0x18c / 4] = clearBody[0x190 / 4] = 1;
    clearBody[0x194 / 4] = 0;
    CHECK(!method(fb, clear) && !method(fb, drain));
    clearBody[0x18c / 4] = clearBody[0x190 / 4] = 0x80000007;
    clearBody[0x194 / 4] = 0xff000000;
    for (auto offset : {0x48, 0xd8, 0xe0, 0x18c, 0x190, 0x194, 0x19c, 0x2e8, 0x808, 0x82c}) {
        clearBody[offset / 4] ^= 1;
        CHECK(!method(fb, clear) && !method(fb, drain));
        clearBody[offset / 4] ^= 1;
    }
    CHECK(!method(other, clear) && method(fb, clear) && !method(fb, clear));
    CHECK(method(fb, drain) && !method(other, drain) && !attempts && !presented);
    uint32_t offToken = 0;
    app.kernel.panelPower = [&](uint32_t token) { offToken = token; };
    power[4] = 0;
    CHECK(method(fb, power) && offToken && offToken == clearBody[0xd8 / 4] && !attempts && !presented);
    power[4] = 1;
    CHECK(method(fb, power) && !offToken && !method(fb, drain));
    CHECK(method(fb, begin));
    clearBody[0xd8 / 4] = msg[11];
    CHECK(method(fb, clear) && method(fb, drain));
    power[4] = 0;
    CHECK(method(other, power) && !offToken);
    power[4] = 1;
    CHECK(method(fb, power) && !offToken);
    CHECK(method(fb, begin));
    clearBody[0xd8 / 4] = msg[11];
    CHECK(method(fb, clear) && method(fb, drain));
    drain[6] |= 0x80000000;
    CHECK(!method(fb, drain));
    drain[6] = 2;
    CHECK(method(fb, begin) && msg[11]);
    cancel[4] = msg[11];
    CHECK(!method(fb, drain) && method(fb, cancel) && !method(fb, drain));
    blank = false;
    pending = trap(M_mach_reply_port);
    CHECK(!sendOnly(pending, begin, fb) && app.messageSize(pending) == 60 && !method(fb, begin));
    CHECK(trap(M_mach_msg_trap, {0, 2, 0, 24, pending}) == idroid::ipc::MACH_RCV_TOO_LARGE);
    CHECK(method(fb, begin) && msg[10] == 1 && msg[11] && !msg[12]);
    wait[4] = cancel[4] = swap[0xd8 / 4] = msg[11];
    CHECK(!method(fb, begin) && !method(other, end) && !method(other, cancel) && !method(fb, wait));
    CHECK(!method(fb, end)); // The configured panel is larger than this surface.
    app.kernel.display = {17, 3, 1};
    CHECK(!method(fb, end) && msg[8] == 0xe00002d5 && !surfaceTrap(3, source));
    // Same dimensions and bytes per element, but never a BGRA scanout.
    CHECK(!rpc(client, MIG_io_connect_method, linearSurface(0x77333072)) &&
          created() && msg[28] == 0x77333072);
    swap[0xdc / 4] = msg[16];
    CHECK(!method(fb, end) && msg[8] == iuwp::IOSurfaceStore::unsupported && !attempts);
    CHECK(!surfaceTrap(5, swap[0xdc / 4]) && views.size() == 2);
    swap[0xdc / 4] = source;
    for (auto offset : {0xd8, 0xdc, 0xe0, 0xec, 0xf4, 0x14c, 0x158, 0x18c, 0x190, 0x2e8, 0x30c}) {
        swap[offset / 4] ^= 0x80000000;
        CHECK(!method(fb, end));
        swap[offset / 4] ^= 0x80000000;
    }
    power[4] = 0;
    CHECK(method(fb, power) && !method(fb, end) && !attempts);
    power[4] = 1;
    CHECK(method(fb, power) && !method(fb, end) && attempts == 1 && !method(fb, wait));
    swap[0x18c / 4] = 0x80000007;
    swap[0x190 / 4] = 0x80000007;
    swap[0x194 / 4] = 0xff000000;
    CHECK(!method(fb, end));
    swap[0x190 / 4] = 0x80000006;
    CHECK(method(fb, end) && attempts == 2 && !presented);
    std::memset(pixelsIn, 0, 448);
    CHECK(captured.width == 17 && captured.height == 3 && captured.layers == 1 && captured.bgra == expected);
    CHECK(!method(fb, end) && !method(fb, cancel) && method(fb, wait) && !method(other, wait));
    // A primary-only update keeps the explicitly set black backdrop. Clearing
    // it must retire the previous scanout, never post a fake surface.
    swap[0x18c / 4] = 1;
    swap[0x190 / 4] = swap[0x194 / 4] = 0;
    CHECK(method(fb, begin));
    wait[4] = swap[0xd8 / 4] = msg[11];
    CHECK(method(fb, end) && attempts == 3);
    CHECK(screen.take(panelCopy, shown) && shown.surface == source && shown.epoch);
    auto routed = screen.pointerGeneration(shown);
    auto preClear = shown;
    CHECK(routed && !producer.clear(13, 22, shown.token, shown.token + 1) &&
          !producer.clear(13, 23, shown.token + 1, shown.token + 2));
    CHECK(screen.pumpPointers(routed, [] { return IuwpPointer{IUWP_POINTER_DOWN, 1, 0, 0, 1}; }) == 1);
    uint32_t previous = wait[4], removed = 0;
    bool allowClear = false;
    app.kernel.clearScanout = [&](uint32_t prior, uint32_t token) {
        if (prior != previous || token != clearBody[0xd8 / 4] || !allowClear) return false;
        if (!producer.clear(13, 23, previous, token)) return false;
        removed = token;
        return true;
    };
    clearBody[0x18c / 4] = clearBody[0x190 / 4] = 1;
    clearBody[0x194 / 4] = 0;
    CHECK(method(other, begin));
    cancel[4] = clearBody[0xd8 / 4] = msg[11];
    allowClear = true;
    CHECK(!method(other, clear) && !removed && method(other, cancel));
    CHECK(method(fb, begin));
    wait[4] = clearBody[0xd8 / 4] = msg[11];
    for (auto offset : {0xd8, 0xe0, 0xec, 0x158, 0x18c, 0x190, 0x194, 0x2e8, 0x30c}) {
        clearBody[offset / 4] ^= 1;
        CHECK(!method(fb, clear) && !removed);
        clearBody[offset / 4] ^= 1;
    }
    allowClear = false;
    CHECK(!method(fb, clear) && !method(fb, wait) && !method(fb, drain) && !removed);
    allowClear = true;
    CHECK(method(fb, clear) && removed == wait[4] && method(fb, wait) && method(fb, drain) &&
          !method(other, drain) && !method(fb, clear) && attempts == 3 && !presented);
    CHECK(!screen.pointerGeneration(shown) && !producer.popPointer(13, 23) &&
          screen.take(panelCopy, shown) && !shown.surface && !shown.epoch && shown.token == removed &&
          !screen.pointerGeneration(shown) && !panelCopy.variedBootRGB() && panelCopy.bgra.size() == expected.size());
    for (size_t i = 0; i < panelCopy.bgra.size(); ++i) CHECK(panelCopy.bgra[i] == (i % 4 == 3 ? 255 : 0));
    // A second primary withdrawal retains the same backdrop and ownership.
    previous = removed;
    CHECK(method(other, begin));
    cancel[4] = clearBody[0xd8 / 4] = msg[11];
    CHECK(!method(other, clear) && removed == previous && method(other, cancel));
    CHECK(method(fb, begin));
    wait[4] = clearBody[0xd8 / 4] = msg[11];
    for (auto offset : {0x38, 0x40, 0x48, 0x4c, 0x50, 0xd8, 0xe0, 0x194, 0x1a0, 0x2e8, 0x394, 0x58c, 0x82c}) {
        clearBody[offset / 4] ^= 1;
        CHECK(!method(fb, clear) && !method(fb, wait) && !method(fb, drain) && removed == previous);
        clearBody[offset / 4] ^= 1;
    }
    // The NULL primary still carries mode and single-byte flags. Check
    // each range without consuming the token on malformed requests.
    for (unsigned i = 0; i < 14; ++i) clearBody[i] = i + 1;
    for (auto flag : {0x10, 0x100}) {
        clearBody[0x48 / 4] = flag;
        CHECK(!method(fb, clear) && !method(fb, wait) && removed == previous);
    }
    clearBody[0x48 / 4] = 0x2e;
    clearBody[0x19c / 4] = 8;
    CHECK(!method(fb, clear) && removed == previous);
    clearBody[0x19c / 4] = 7;
    auto clearBytes = reinterpret_cast<uint8_t*>(clearBody);
    for (auto offset : {0x396, 0x398, 0x3af, 0x3b1, 0x3b3, 0x58e, 0x808}) {
        clearBytes[offset] = 2;
        CHECK(!method(fb, clear) && !method(fb, wait) && removed == previous);
        clearBytes[offset] = 1;
    }
    CHECK(method(fb, clear) && removed == wait[4] && method(fb, wait) && method(fb, drain) &&
          !method(fb, clear) && attempts == 3 && !presented);
    clearBody[0x19c / 4] = 0;
    std::fill_n(clearBody, 14, 0u);
    clearBody[0x48 / 4] = 0;
    for (auto offset : {0x396, 0x398, 0x3af, 0x3b1, 0x3b3, 0x58e, 0x808}) clearBytes[offset] = 0;
    CHECK(screen.take(panelCopy, shown) && !shown.surface && !shown.epoch &&
          shown.token == removed && !screen.pointerGeneration(shown) && !panelCopy.variedBootRGB());
    previous = removed;
    CHECK(method(fb, begin));
    wait[4] = clearBody[0xd8 / 4] = msg[11];
    clearBody[0x18c / 4] = clearBody[0x190 / 4] = 0x80000007;
    clearBody[0x194 / 4] = 0xff000000;
    CHECK(method(fb, clear) && removed == wait[4] && method(fb, drain) && method(fb, wait));
    app.kernel.clearScanout = {};
    // The window may coalesce a clear and a subsequent frame from the same PID.
    CHECK(method(fb, begin));
    wait[4] = swap[0xd8 / 4] = msg[11];
    CHECK(method(fb, end) && !screen.pointerGeneration(preClear) && screen.take(panelCopy, shown));
    CHECK(shown.surface == source && shown.epoch && shown.epoch != preClear.epoch &&
          !screen.pointerGeneration(preClear) && screen.pointerGeneration(shown) &&
          screen.pointerGeneration(shown) != routed);
    CHECK(method(fb, begin) && msg[11] != wait[4]);
    cancel[4] = swap[0xd8 / 4] = msg[11];
    CHECK(method(fb, cancel) && !method(fb, end) && !method(fb, cancel));
    CHECK(method(fb, begin));
    wait[4] = swap[0xd8 / 4] = msg[11];
    CHECK(!surfaceTrap(5, source) && views.empty() && !method(fb, end) && !method(fb, wait));
    CHECK(!rpc(fb, MIG_io_service_close) && !msg[8] && !method(fb, end) && attempts == 4);
    CHECK(!sendOnly(pending, begin, other) && !rpc(other, MIG_io_service_close) && !msg[8]);
    CHECK(!trap(M_mach_msg_trap, {0, 2, 0, sizeof msg, pending}) && msg[1] == 36 && msg[8]);
    app.kernel.scanout = {};
    app.kernel.present = {};

    // Standalone Metal uses the same private IOSurface and real lock traps.
    // Only the tightly packed texture on the other side of GpuCommand is fake.
    std::vector<uint8_t> resident(expected.size());
    uint32_t format = 0, binds = 0, uploads = 0, reads = 0, releases = 0, draws = 0;
    bool failRead = false;
    app.kernel.gpuCommand = [&](uint32_t op, uint32_t a, uint32_t b, auto data,
                                uint32_t w, uint32_t h, auto pixels) -> uint32_t {
        if (op == IuwpAttachment) {
            const uint32_t dimensions[]{17, 3};
            if (a != (format ? format : 80u) || b || data.size() != sizeof dimensions ||
                std::memcmp(data.data(), dimensions, sizeof dimensions) || w || h || !pixels.empty()) return 0;
            ++binds;
            return 42;
        }
        if (a != 42) return 0;
        if (op == IuwpRelease) { ++releases; return 1; }
        if (op == IuwpDrawResident) {
            ++draws;
            for (auto& byte : resident) byte ^= 0xff;
            return 1;
        }
        if (b || w != 17 || h != 3 || !data.empty() || pixels.size() != resident.size()) return 0;
        if (op == IuwpWriteAspect) { ++uploads; std::ranges::copy(pixels, resident.begin()); }
        else if (op == IuwpReadAspect) {
            ++reads;
            if (failRead) return 0;
            std::ranges::copy(resident, pixels.begin());
        }
        else return 0;
        return 1;
    };
    app.enableMetal();
    auto& gpu = app.kernel.gpuCommand;
    auto bind = [&](uint32_t n, uint32_t w = 17) { return gpu(IuwpSurfaceAttachment, n, format, {}, w, 3, {}); };
    auto draw = [&] {
        const IuwpClearColor color{};
        return gpu(IuwpDrawResident, 42, 2, {reinterpret_cast<const uint8_t*>(&color), sizeof color}, 0, 0, {});
    };
    auto drop = [&] { return gpu(IuwpRelease, 42, 0, {}, 0, 0, {}); };
    CHECK(!bind(source)); // Released above.
    CHECK(!rpc(client, MIG_io_connect_method, padded) && created());
    source = msg[16];
    base = msg[10] | (uint64_t(msg[11]) << 32);
    CHECK(views.contains(base) && views.at(base).length == 448);
    pixelsIn = static_cast<uint8_t*>(views.at(base).owner.get());
    std::array<uint8_t, 448> guarded;
    guarded.fill(0xab);
    auto guardedPixel = [&](size_t i) -> uint8_t& { return guarded[64 + i / 68 * 128 + i % 68]; };
    for (size_t i = 0; i < expected.size(); ++i) guardedPixel(i) = expected[i];
    auto checkDraw = [&] {
        for (size_t i = 0; i < expected.size(); ++i) guardedPixel(i) ^= 0xff;
        return !std::memcmp(pixelsIn, guarded.data(), guarded.size());
    };
    CHECK(!surfaceTrap(2, source) && !bind(source));
    std::memcpy(pixelsIn, guarded.data(), guarded.size());
    CHECK(!surfaceTrap(3, source) && !bind(source, 16) && !binds);
    CHECK(bind(source) == 42 && bind(source) == 42 && binds == 1 && uploads == 1 && resident == expected);
    CHECK(drop() && !releases && draw() && draws == 1 && !reads);
    CHECK(!surfaceTrap(2, source, 1) && reads == 1 && !draw() && draws == 1);
    CHECK(checkDraw());
    CHECK(!surfaceTrap(3, source, 1) && uploads == 1 && !surfaceTrap(2, source) && reads == 1);
    pixelsIn[64] ^= 1;
    guarded[64] ^= 1;
    CHECK(!surfaceTrap(3, source) && uploads == 2 && resident.front() == guarded[64]);
    CHECK(drop() && releases == 1);
    format = IUWP_GPU_SURFACE_SRGB;
    CHECK(bind(source) == 42 && binds == 2 && uploads == 3 && draw() && drop() && releases == 2 && reads == 2);
    CHECK(checkDraw());
    // A failed final download must not pin a dead target or publish stale staging bytes.
    CHECK(bind(source) == 42 && draw());
    failRead = true;
    CHECK(!drop() && reads == 3 && releases == 3 && !std::memcmp(pixelsIn, guarded.data(), guarded.size()));
    failRead = false;
    CHECK(bind(source) == 42 && binds == 4 && uploads == 5 && resident.front() == guarded[64]);
    CHECK(drop() && releases == 4 && reads == 3);
    CHECK(!surfaceTrap(5, source) && views.empty() && !bind(source));

    CHECK(!rpc(client, MIG_io_connect_method, create) && created() && msg[16] != id);
    id = msg[16];
    CHECK(!surfaceTrap(5, id) && views.empty() && surfaceTrap(5, id));
    CHECK(!rpc(client, MIG_io_connect_method, create) && created() && views.size() == 2);
    id = msg[16];
    pending = trap(M_mach_reply_port);
    lookup[4] = id;
    CHECK(!sendOnly(pending, lookup) && app.messageSize(pending) == 340);
    CHECK(!rpc(client, MIG_io_service_close) && msg[1] == 36 && !msg[8]);
    CHECK(!trap(M_mach_msg_trap, {0, 2, 0, sizeof msg, pending}) && msg[1] == 36 && msg[8] && views.empty());
    CHECK(!rpc(client, MIG_io_connect_method, limits) && msg[1] == 36 && msg[8]);
    CHECK(surfaceTrap(2, id) && views.empty());
    return 0;
}

static int launcherChildName() {
    using namespace idroid::ipc;
    Guest guest;
    iuwp::Ports app(1);
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), notify = trap(M_mach_reply_port);
    CHECK(trap(M_task_name_for_pid, {task, 46, 0}) == 5);
    iuwp::BootAudit child{46, 501, 501, 7};
    app.enableServiceLauncher([&](uint32_t) { return child; });
    CHECK(trap(M_task_name_for_pid, {task, 46, 0}) == 5);
    app.kernel.uid = app.kernel.gid = 0;
    CHECK(trap(M_task_name_for_pid, {task, 47, 0}) == 5 && !guest.words[0]);
    CHECK(!trap(M_task_name_for_pid, {task, 46, 0}));
    auto name = guest.words[0];
    CHECK(name && name != task);
    ++child.version;
    CHECK(!trap(M_task_name_for_pid, {task, 46, 0}) && guest.words[0] == name);
    CHECK(!trap(M_pid_for_task, {name, 0}) && guest.words[0] == 46);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, name}));
    CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap, {task, name, 72, 1, notify, 21, 0}));
    app.unwatch(47);
    CHECK(!trap(M__kernelrpc_mach_port_type_trap, {task, name, 0}) && guest.words[0] == 0x10000);
    app.unwatch(46);
    CHECK(trap(M_pid_for_task, {name, 0}) == 4);
    CHECK(!trap(M__kernelrpc_mach_port_type_trap, {task, name, 0}) && guest.words[0] == 0x100000);
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, notify}));
    CHECK(guest.words[5] == 72 && guest.words[8] == name);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, name}));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, name}));
    CHECK(!trap(M_task_name_for_pid, {task, 46, 0}) && guest.words[0] != name);
    return 0;
}

static int localTaskName() {
    using namespace idroid::ipc;
    Guest guest;
    iuwp::Ports app(123);
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), queue = trap(M_mach_reply_port);
    CHECK(!trap(M_task_name_for_pid, {task, 123, 0}));
    auto name = guest.words[0];
    CHECK(name && name != task);
    auto send = [&](uint32_t right, uint32_t disposition) {
        uint32_t packet[]{0x80000014u, 40, queue, 0, 0, 70000, 1, right, 0, disposition << 16};
        std::memcpy(guest.words, packet, sizeof packet);
        return trap(M_mach_msg_trap, {0, 1, sizeof packet});
    };
    CHECK(send(task, 19) == MACH_SEND_INVALID_RIGHT);
    CHECK(send(name, 20) == MACH_SEND_INVALID_RIGHT);
    CHECK(!send(name, 19) && !send(name, 17));
    CHECK(send(name, 19) == MACH_SEND_INVALID_RIGHT);
    CHECK(trap(M_pid_for_task, {name, 0}) == 4);
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, queue}));
    CHECK(guest.words[7] == name && guest.words[9] == (17u << 16));
    CHECK(!trap(M_pid_for_task, {name, 0}) && guest.words[0] == 123);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, name}));
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, queue, 1, UINT32_MAX}));
    CHECK(!trap(M_task_name_for_pid, {task, 123, 0}) && guest.words[0] != name);
    return 0;
}

static bool portRefs(iuwp::Ports& app, Guest& guest, uint32_t task, uint32_t reply,
                     uint32_t name, uint32_t right, uint32_t refs, int32_t kr = 0,
                     uint32_t size = 40, uint32_t ndr = 1) {
    uint32_t msg[]{0x1513, size, task, reply, 0, MIG_mach_port_get_refs, 0, ndr, name, right, 0};
    std::memcpy(guest.words, msg, sizeof msg);
    auto& out = guest.words;
    return !app.trap(guest, M_mach_msg_trap, {0, 3, size, sizeof out, reply}) && !app.blocking &&
           out[3] == reply && out[5] == 3307 && !out[6] && out[7] == 1 && int32_t(out[8]) == kr &&
           (kr ? out[1] == 36 : out[1] == 40 && out[9] == refs);
}

static int serviceThrottleAttributes() {
    Guest guest;
    iuwp::Ports app(1);
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), reply = trap(M_mach_reply_port);
    const uint32_t options[]{0x421, 0, 0, 0};
    std::memcpy(guest.words, options, sizeof options);
    CHECK(!trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 42, 16}));
    const auto service = guest.words[4];
    auto set = [&](uint32_t port, uint32_t value, uint32_t count = 1) {
        uint32_t request[]{0x1513, 44 + count * 4, task, reply, 0, MIG_mach_port_set_attributes,
                           0, 1, port, 9, count, value};
        std::memcpy(guest.words, request, sizeof request);
        return trap(M_mach_msg_trap, {0, 3, request[1], sizeof guest.words, reply}) ?
            UINT32_MAX : guest.words[8];
    };
    CHECK(set(trap(M_mach_reply_port), 1) == 20);
    CHECK(set(service, 1, 0) == 5);
    CHECK(!set(service, 1) && !set(service, 0));
    CHECK(portRefs(app, guest, task, reply, service, 1, 1));
    return 0;
}

static int timerAndReceive(bool measure) {
    using Clock = std::chrono::steady_clock;
    Guest guest;
    iuwp::Ports app(123);
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto a = trap(M_mk_timer_create_trap), b = trap(M_mk_timer_create_trap);
    CHECK(a && b && a != b && app.nextTimer() == Clock::time_point::max());
    const auto first = idroid::commpage::absolute_time() + 6000000000ull;
    const auto later = first + 1000000000ull;
    CHECK(!trap(M_mk_timer_arm_trap, {a, first}));
    CHECK(!trap(M_mk_timer_arm_leeway_trap, {b, 0, first, 0}));
    CHECK(app.nextTimer() == iuwp::machDeadline(first));
    CHECK(!trap(M_mk_timer_arm_trap, {a, later}));
    CHECK(app.nextTimer() == iuwp::machDeadline(first));
    CHECK(!trap(M_mk_timer_cancel_trap, {b, 0}));
    CHECK(app.nextTimer() == iuwp::machDeadline(later));
    CHECK(!trap(M_mk_timer_arm_trap, {b, first}));
    CHECK(app.nextTimer() == iuwp::machDeadline(first));
    CHECK(!trap(M_mk_timer_destroy_trap, {b}));
    CHECK(app.nextTimer() == iuwp::machDeadline(later));
    CHECK(!trap(M_mk_timer_arm_trap, {a, 0}));
    CHECK(app.messageReady(a) && app.nextTimer() == Clock::time_point::max());
    CHECK(!trap(M_mach_msg_trap, {0, 2, 0, sizeof guest.words, a}));
    app.fireTimers();
    CHECK(!app.messageReady(a));
    if (!measure) return 0;
    for (unsigned i = 0; i < 64; ++i) {
        auto timer = trap(M_mk_timer_create_trap);
        CHECK(timer && !trap(M_mk_timer_arm_trap, {timer, first + i}));
    }
    ULONG64 start, end;
    CHECK(QueryThreadCycleTime(GetCurrentThread(), &start));
    for (unsigned i = 0; i < 100000; ++i) {
        app.fireTimers();
        CHECK(app.nextTimer() == iuwp::machDeadline(first));
    }
    CHECK(QueryThreadCycleTime(GetCurrentThread(), &end));
    std::printf("timer_poll,100000,%llu\n", end - start);
    CHECK(QueryThreadCycleTime(GetCurrentThread(), &start));
    for (unsigned i = 0; i < 100000; ++i)
        CHECK(trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, a, 0}) ==
              idroid::ipc::MACH_RCV_TIMED_OUT);
    CHECK(QueryThreadCycleTime(GetCurrentThread(), &end));
    std::printf("empty_receive,100000,%llu\n", end - start);
    return 0;
}

static int localReceiveWakeups() {
    using namespace idroid::ipc;
    using Clock = std::chrono::steady_clock;
    Guest guest;
    iuwp::Ports app(123);
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap);
    auto first = trap(M_mach_reply_port), second = trap(M_mach_reply_port);
    guest.current = 1;
    CHECK(!trap(M_mach_msg_trap, {0, 2, 0, sizeof guest.words, first}) && app.blocking);
    app.blocking = false;
    CHECK(!app.receiverReady());
    guest.current = 2;
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, second, 60000}) && app.blocking);
    app.blocking = false;
    guest.current = 0;
    std::vector<std::pair<size_t, uint32_t>> woke;
    auto poll = [&] {
        return app.pollReceivers(guest, [&](size_t thread, uint32_t code) { woke.emplace_back(thread, code); });
    };
    CHECK(!app.receiverReady() && poll() != Clock::time_point::max() && woke.empty());
    // A later waiter can wake without consuming the indefinite first wait.
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, second, 1, UINT32_MAX}));
    CHECK(app.receiverReady() && poll() == Clock::time_point::max());
    CHECK(woke.size() == 1 && woke[0].first == 2 && woke[0].second == MACH_RCV_PORT_DIED);
    CHECK(!app.receiverReady());
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, first, 1, UINT32_MAX}));
    CHECK(app.receiverReady() && poll() == Clock::time_point::max());
    CHECK(woke.size() == 2 && woke[1].first == 1 && woke[1].second == MACH_RCV_PORT_DIED);
    CHECK(!app.receiverReady());
    return 0;
}

static int localPortReferences() {
    Guest guest;
    iuwp::Ports app(123);
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), reply = trap(M_mach_reply_port), port = trap(M_mach_reply_port);
    auto refs = [&](uint32_t name, uint32_t right, uint32_t n, int32_t kr = 0) {
        return portRefs(app, guest, task, reply, name, right, n, kr);
    };
    CHECK(refs(task, 0, 1) && refs(task, 1, 0));
    CHECK(refs(port, 1, 1) && refs(port, 0, 0) && refs(port, 4, 0));
    CHECK(refs(port, 6, 0, 18) && refs(port, UINT32_MAX, 0, 18));
    CHECK(refs(0xf00103, 4, 0, 15));
    for (uint32_t name : {0u, UINT32_MAX}) {
        CHECK(refs(name, 0, 1) && refs(name, 2, 1) && refs(name, 4, 0, 15));
    }
    for (auto size : {36u, 44u}) CHECK(portRefs(app, guest, task, reply, port, 1, 0, -304, size));
    CHECK(portRefs(app, guest, task, reply, port, 1, 0, -304, 40, 0));
    CHECK(!trap(M__kernelrpc_mach_port_allocate_trap, {task, 3, 0}));
    const auto set = guest.words[0];
    CHECK(refs(set, 3, 1) && refs(set, 1, 0));
    CHECK(!app.messageReady(set, true));
    CHECK(!trap(M__kernelrpc_mach_port_insert_member_trap, {task, port, set}));
    CHECK(!app.messageReady(port, true) && !app.messageReady(set, true));
    CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, port, port, 20}));
    CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, port, port, 19}));
    CHECK(refs(port, 0, 2) && refs(port, 1, 1) && refs(port, 4, 0));
    // A queued destination send and a pending reply are not new user references.
    const uint32_t packet[]{0x1513, 24, port, reply, 0, 42};
    std::memcpy(guest.words, packet, sizeof packet);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof packet}));
    CHECK(refs(port, 0, 2) && refs(reply, 2, 0));
    CHECK(app.messageReady(port) && app.messageReady(set));
    CHECK(!trap(M__kernelrpc_mach_port_allocate_trap, {task, 3, 0}));
    const auto otherSet = guest.words[0];
    CHECK(!trap(M__kernelrpc_mach_port_insert_member_trap, {task, port, otherSet}));
    CHECK(app.messageReady(set) && app.messageReady(otherSet));
    CHECK(!trap(M__kernelrpc_mach_port_move_member_trap, {task, port, set}));
    CHECK(app.messageReady(set) && !app.messageReady(otherSet, true));
    CHECK(!trap(M__kernelrpc_mach_port_insert_member_trap, {task, port, otherSet}));
    CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, port}) && !app.blocking);
    const auto once = guest.words[2];
    CHECK(once && refs(once, 2, 1) && refs(once, 0, 0));
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, port, 1, UINT32_MAX}));
    CHECK(refs(port, 4, 2) && refs(port, 0, 0) && refs(port, 1, 0));
    CHECK(!app.messageReady(port) && app.messageReady(port, true) && !app.messageReady(set, true));
    CHECK(!app.messageReady(otherSet, true));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, port}) && refs(port, 4, 1));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, port}) && refs(port, 4, 0, 15));
    return 0;
}

static int localSendOnceDescriptors() {
    using namespace idroid::ipc;
    Guest guest;
    iuwp::Ports app(123);
    auto trap = [&](int n, iuwp::Args args = {}) { return app.trap(guest, n, args); };
    auto task = trap(M_task_self_trap), reply = trap(M_mach_reply_port);
    auto target = trap(M_mach_reply_port), queue = trap(M_mach_reply_port);
    auto& w = guest.words;
    auto send = [&](const auto& msg) {
        std::memcpy(w, msg, sizeof msg);
        return trap(M_mach_msg_trap, {0, 1, sizeof msg});
    };
    auto receive = [&](uint32_t name, uint32_t bytes = sizeof(Guest::words), uint32_t flags = 0) {
        return trap(M_mach_msg_trap, {0, 0x102 | flags, 0, bytes, name});
    };
    uint32_t extract[]{0x1513, 40, task, reply, 0, MIG_mach_port_extract_right, 0, 0, target, 21};
    CHECK(!send(extract) && !receive(reply) && w[1] == 36 && int32_t(w[8]) == -304);
    extract[7] = 1; extract[9] = 19;
    CHECK(!send(extract) && !receive(reply) && w[1] == 36 && w[8] == 18);
    extract[9] = 21; extract[8] = task;
    CHECK(!send(extract) && !receive(reply) && w[1] == 36 && w[8] == 17);
    extract[8] = target;
    CHECK(!send(extract) && receive(reply, 24, 4) == MACH_RCV_TOO_LARGE);
    CHECK(!receive(reply) && w[1] == 40 && w[5] == 3315 && w[6] == 1 && w[9] == (18u << 16));
    auto once = w[7];
    CHECK(once && once != target && portRefs(app, guest, task, reply, once, 2, 1));
    const uint32_t systemReply[]{0x80001112, 28, once, 0, 0, 0x9c42, 0};
    CHECK(send(systemReply) == MACH_SEND_INVALID_HEADER);
    const uint32_t twice[]{0x80000014, 52, queue, 0, 0, 1, 2, once, 0, 18u << 16, once, 0, 18u << 16};
    CHECK(send(twice) == MACH_SEND_INVALID_RIGHT);
    uint32_t packet[]{0x80000012, 40, once, 0, 0, 0x9c42, 1, once, 0, 18u << 16};
    CHECK(send(packet) == MACH_SEND_INVALID_RIGHT);
    packet[0] = 0x80000014; packet[2] = queue;
    CHECK(!send(packet) && send(packet) == MACH_SEND_INVALID_RIGHT);
    CHECK(!receive(queue) && w[5] == 0x9c42 && w[7] && w[7] != once && w[9] == (18u << 16));
    const uint32_t completion[]{18, 24, w[7], 0, 0, 42};
    CHECK(!send(completion) && send(completion) == MACH_SEND_INVALID_RIGHT);
    CHECK(!receive(target) && w[5] == 42);
    CHECK(!send(extract) && receive(reply, 24) == MACH_RCV_TOO_LARGE);
    CHECK(!receive(target) && w[5] == 71);
    CHECK(!send(extract) && !receive(reply));
    packet[7] = w[7];
    CHECK(!send(packet) && !trap(M__kernelrpc_mach_port_mod_refs_trap, {task, queue, 1, UINT32_MAX}));
    CHECK(!receive(target) && w[5] == 71);
    CHECK(!send(extract) && !receive(reply));
    once = w[7];
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, target, 1, UINT32_MAX}));
    CHECK(portRefs(app, guest, task, reply, once, 4, 1));
    const uint32_t late[]{18, 24, once, 0, 0, 42};
    CHECK(send(late) == MACH_SEND_INVALID_DEST && portRefs(app, guest, task, reply, once, 4, 1));
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, once}));
    CHECK(send(late) == MACH_SEND_INVALID_RIGHT);
    return 0;
}

static int sameNameCopySend() {
    using namespace idroid::ipc;
    Guest guest;
    iuwp::Ports app(123);
    const auto task = app.trap(guest, M_task_self_trap, {});
    const auto port = app.trap(guest, M_mach_reply_port, {});
    constexpr auto insert = M__kernelrpc_mach_port_insert_right_trap;
    constexpr auto drop = M__kernelrpc_mach_port_deallocate_trap;
    constexpr auto type = M__kernelrpc_mach_port_type_trap;
    CHECK(app.trap(guest, insert, {task, port, port, 19}) == 17);
    CHECK(!app.trap(guest, insert, {task, port, port, 20}));
    CHECK(!app.trap(guest, insert, {task, port, port, 19}));
    CHECK(!app.trap(guest, drop, {task, port}));
    CHECK(!app.trap(guest, type, {task, port, 0}) && guest.words[0] == (TYPE_SEND | TYPE_RECEIVE));
    CHECK(!app.trap(guest, drop, {task, port}));
    CHECK(!app.trap(guest, type, {task, port, 0}) && guest.words[0] == TYPE_RECEIVE);
    CHECK(app.trap(guest, insert, {task, port, port, 19}) == 17);
    return 0;
}

// A failed OOL mapping consumes the message but still delivers later descriptors.
static int partialDelivery() {
    constexpr uint32_t vmError = 0x1000400c | 0x1000; // MACH_RCV_BODY_ERROR | MACH_MSG_VM_SPACE
    enum { direct, upward, downward };
    for (auto mode : {direct, upward, downward}) {
        iuwp::Ports app(123);
        Guest guest;
        auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
        auto carrier = trap(M_mach_reply_port);
        auto right = trap(M_mach_reply_port);
        // Only the last word is available for mappings. The first request needs two.
        constexpr uint64_t slot = sizeof guest.words - 4;
        guest.nextMapping = slot;
        uint32_t packet[]{0x80000014, 72, carrier, 0, 0, 42, 3,
                          256, 0, 0x01000100, 8,
                          right, 0, 16 << 16,
                          264, 0, 0x01000100, 4};
        uint32_t payload[]{1, 2, 0xc0ffee};
        CHECK(guest.copyOut(0, packet, sizeof packet) && guest.copyOut(256, payload, sizeof payload));
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof packet}));
        CHECK(!app.canReceive(right) && app.messageSize(carrier) == sizeof packet);
        guest.words[264 / 4] = 0;

        constexpr uint64_t total = sizeof packet + 8; // default trailer
        uint64_t bottom = 1024, top = 4096;
        auto buffer = mode == downward ? top - total : bottom;
        if (mode == direct) {
            CHECK(trap(M_mach_msg_trap, {buffer, 0x102, 0, total, carrier}) == vmError);
        } else {
            struct { uint64_t ident; uint32_t fflags; int64_t data; uint64_t ext[4]; } e{carrier, 2, 0, {}};
            app.deliver(guest, e, top, bottom, mode == downward);
            CHECK(e.fflags == vmError && e.ext[0] == buffer && e.ext[1] == total);
            CHECK(top == (mode == downward ? buffer : 4096));
            CHECK(bottom == (mode == upward ? buffer + total : 1024));
        }
        auto* msg = guest.words + buffer / 4;
        CHECK(msg[1] == sizeof packet && msg[3] == carrier && msg[5] == 42 && msg[6] == 3);
        CHECK(!msg[7] && !msg[8] && !msg[10]);
        CHECK(msg[11] == right && msg[13] == (16 << 16) && app.canReceive(right));
        CHECK(msg[14] == slot && !msg[15] && msg[17] == 4 && guest.words[slot / 4] == payload[2]);
        CHECK(!app.messageSize(carrier));
    }
    std::puts("Partial OOL delivery and automatic kevent buffers passed");
    return 0;
}

// Follow ioswine's tests/host/launchd_listener_test.c with a private name.
// Exercise the same bootstrap port used by the trustd client below.
static int namedListeners(auto& msg, auto trap, auto send, uint32_t task, uint32_t bootstrap) {
    constexpr unsigned checkIn = 0x40000325, lookup = 0x40000324;
    constexpr unsigned tooLarge = idroid::ipc::MACH_RCV_TOO_LARGE;
    auto reply = trap(M_mach_reply_port);
    auto pending = trap(M_mach_reply_port);
    auto receive = [&](uint32_t port) { return trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, port}); };
    auto destroy = [&](uint32_t port) {
        return trap(M__kernelrpc_mach_port_mod_refs_trap, {task, port, 1, UINT32_MAX});
    };
    auto registration = [](std::string_view name, uint64_t type = 6, uint64_t flags = 0) {
        return dictionary([&](Writer& w) {
            w.text("name", name);
            w.unsignedInteger("type", type);
            w.unsignedInteger("handle", 0);
            w.unsignedInteger("flags", flags);
        });
    };
    auto error = [&](int64_t code) {
        auto body = ioswine::xpc::reply(code);
        return msg[1] == 24 + body.size() && msg[5] == 0x20000000 &&
               !std::memcmp(msg + 6, body.data(), body.size());
    };
    auto check = [&](const Bytes& body) { return send(bootstrap, reply, checkIn, body, true); };
    auto name = dictionary([](Writer& w) { w.text("name", "org.iuwp.echo"); });
    auto request = registration("org.iuwp.echo");
    using iuwp::launchd::CheckIn;
    using iuwp::launchd::checkInName;
    const auto legacy = registration("org.iuwp.echo", 7);
    CHECK(checkInName(legacy, CheckIn::bootstrap) == "org.iuwp.echo");
    CHECK(!checkInName(legacy) && !checkInName(request, CheckIn::bootstrap));
    CHECK(!checkInName(registration("org.iuwp.echo", 7, 1), CheckIn::bootstrap));
    // The older bootstrap ABI is only enabled for a provisioned WSM route.
    CHECK(!send(bootstrap, reply, iuwp::launchd::bootstrapCheckIn, legacy, true) &&
          !(msg[0] & 0x80000000u));
    CHECK(!check({1, 2, 3, 4}) && error(22));
    CHECK(!check(registration("org.iuwp.echo", 7)) && error(124));
    CHECK(!check(registration("com.apple.trustd")) && error(124));
    CHECK(!check(registration("com.apple.system.notification_center")) && error(124));
    CHECK(!check(registration(IUWP_DISPLAY_SERVICE)) && error(124));
    // Reserve the name until the holder of MOVE_RECEIVE picks it up or drops it.
    CHECK(!send(bootstrap, pending, checkIn, request, false));
    CHECK(trap(M_mach_msg_trap, {0, 6, 0, 24, pending}) == tooLarge);
    CHECK(!check(request) && error(16));
    CHECK(!send(bootstrap, reply, lookup, name, true) && error(124));
    CHECK(trap(M_mach_msg_trap, {0, 2, 0, 24, pending}) == tooLarge);
    CHECK(!send(bootstrap, pending, checkIn, request, false));
    CHECK(!destroy(pending));
    CHECK(!check(request) && msg[6] == 1 && msg[9] == (16u << 16));
    auto listener = msg[7];
    CHECK(!check(request) && error(16));
    CHECK(!send(bootstrap, reply, lookup, name, true));
    CHECK(msg[6] == 1 && msg[7] == listener && msg[9] == (17u << 16));
    auto body = ioswine::xpc::reply(0, true, 123, 1);
    CHECK(msg[1] == 40 + body.size() && !std::memcmp(msg + 10, body.data(), body.size()));

    msg[0] = 0x810; // MPO_CONNECTION_PORT | MPO_INSERT_SEND_RIGHT
    msg[1] = msg[3] = 0;
    msg[2] = listener;
    CHECK(!trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 0, 16}));
    auto connection = msg[4];
    auto match = [&](uint32_t service, uint32_t kr) {
        uint32_t words[]{0, 1, connection, service};
        Bytes args(sizeof words);
        std::memcpy(args.data(), words, sizeof words);
        return !send(task, reply, MIG_mach_port_is_connection_for_service, args, true) &&
               msg[8] == kr && (kr || (msg[1] == 44 && !msg[9] && !msg[10]));
    };
    CHECK(match(listener, 0));
    CHECK(!check(registration("org.iuwp.another")));
    auto other = msg[7];
    CHECK(match(other, 5));

    // Publishing survives a second MOVE_RECEIVE, even while in flight.
    auto carrier = trap(M_mach_reply_port);
    uint32_t move[]{0x80000014, 40, carrier, 0, 0, 42, 1, listener, 0, 16 << 16};
    std::memcpy(msg, move, sizeof move);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof move}));
    CHECK(!send(bootstrap, reply, 0x400000cf, name, true) && msg[7] == listener);
    CHECK(!send(listener, reply, 43, name, false));
    CHECK(match(listener, 5));
    CHECK(!receive(carrier) && msg[7] == listener && match(listener, 0));
    CHECK(!receive(listener) && msg[5] == 43);
    auto once = msg[2];
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, once}));
    CHECK(!receive(reply) && msg[5] == 71);
    // Destroy the service before a delayed lookup is copied out. Reusing
    // its spelling must neither revive the stale right nor match the old peer.
    CHECK(!send(bootstrap, carrier, lookup, name, false));
    CHECK(!destroy(listener) && !check(request));
    auto replacement = msg[7];
    CHECK(replacement && replacement != listener && match(replacement, 5));
    CHECK(!receive(carrier) && msg[6] == 1 && !msg[7]);
    CHECK(!destroy(carrier) && !destroy(replacement) && !destroy(other) && !destroy(reply));
    std::puts("Named service registration, rights transfer and connection lifetime passed");
    return 0;
}

static int trustAuditSnapshot() {
    iuwp::trust::Channel channel;
    constexpr uint32_t caller = 403, replaced = 704;
    channel.client = caller;
    channel.request = request(Sample::tls);
    iuwp::Ports server(2);
    server.enableTrust({}, &channel);
    Guest guest;
    auto trap = [&](int number, const iuwp::Args& args = {}) { return server.trap(guest, number, args); };
    auto& msg = guest.words;
    auto reply = trap(M_mach_reply_port);
    auto task = trap(M_task_self_trap);
    const uint32_t getBootstrap[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
    std::memcpy(msg, getBootstrap, sizeof getBootstrap);
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof msg, reply}));
    const auto bootstrap = msg[7];
    CHECK(bootstrap == server.kernel.bootstrap);

    const auto checkIn = dictionary([](Writer& w) {
        w.text("name", "com.apple.trustd");
        w.unsignedInteger("type", 6);
        w.unsignedInteger("handle", 0);
        w.unsignedInteger("flags", 0);
    });
    uint32_t header[]{0x1513, uint32_t(24 + checkIn.size()), bootstrap, reply, 0, 0x40000325};
    std::memcpy(msg, header, sizeof header);
    std::memcpy(msg + 6, checkIn.data(), checkIn.size());
    CHECK(!trap(M_mach_msg_trap, {0, 3, header[1], sizeof msg, reply}));
    const auto listener = msg[7];
    CHECK(listener && server.canReceive(listener));

    // A later transport owner must never change a queued handshake or request.
    channel.client = replaced;
    auto receive = [&](uint32_t port, uint32_t expectedId) {
        if (trap(M_mach_msg_trap, {0, 0x03000102, 0, sizeof msg, port}) || msg[5] != expectedId)
            return false;
        const auto* trailer = msg + msg[1] / 4;
        return trailer[1] == 52 && trailer[6] == 501 && trailer[7] == 501 &&
               trailer[10] == caller && trailer[12] == 1;
    };
    CHECK(receive(listener, 0x77303074));
    auto peer = msg[7];
    CHECK(peer && server.canReceive(peer));
    CHECK(receive(peer, 0x40000000));
    return 0;
}

// Neither the local launchd path nor the private pipe may dequeue a message
// when polling readiness, including repeated names in the same batch.
static int bootStatuses() {
    using iuwp::SessionIpc;
    SessionIpc root, worker;
    CHECK(root.bootRoot({1, 0, 0, 1}));
    const auto service = root.call(SessionIpc::allocate);
    CHECK(service && !root.call(SessionIpc::insert, service));
    auto grant = root.copyBootstrap(service, {42, 501, 501, 2});
    CHECK(grant.name && worker.bootChild(grant));
    for (auto task : {&root, &worker}) {
        auto empty = task->call(SessionIpc::allocate);
        auto active = task->call(SessionIpc::allocate);
        CHECK(empty && active && !task->call(SessionIpc::insert, active));
        const uint32_t message[]{19, 24, active, 0, 0, 123};
        std::vector<uint8_t> bytes(sizeof message), aux;
        std::memcpy(bytes.data(), message, sizeof message);
        CHECK(!task->send(bytes, aux, 0));
        CHECK(task->wakeEvent() && WaitForSingleObject(task->wakeEvent(), 0) == WAIT_OBJECT_0);
        CHECK(WaitForSingleObject(task->wakeEvent(), 0) == WAIT_TIMEOUT);
        const uint32_t ports[]{empty, active, 0, active};
        uint32_t counts[8]{};
        CHECK(!task->bootStatuses(ports, counts, 0) &&
              !task->bootStatuses(ports, counts, SessionIpc::maxStatuses + 1));
        CHECK(task->bootStatuses(ports, counts, 4));
        const uint32_t expected[]{0, 0, 1, 1, 0, 0, 1, 1};
        CHECK(std::ranges::equal(counts, expected));
        const uint32_t fields[]{SessionIpc::rightType, SessionIpc::queueDepth,
                                SessionIpc::queueDepth, SessionIpc::queueAndSenders};
        const uint32_t mixed[]{task->call(SessionIpc::type, empty), 0, 1, 0, 0, 0, 1, 1};
        CHECK(task->bootPoll(ports, fields, counts, 4) && std::ranges::equal(counts, mixed));
        const auto limit = SessionIpc::wideBootPoll().capacity;
        CHECK(limit == 256 || limit == 1024 || limit == 2048);
        std::vector<uint32_t> names(limit, active), flags(limit, SessionIpc::queueDepth), rows(2 * limit, 99);
        CHECK(!task->bootPoll(names.data(), flags.data(), rows.data(), limit + 1));
        if (limit > SessionIpc::maxStatuses) {
            names[256] = empty;
            if (limit > 1024) names[1024] = empty;
            flags.back() = SessionIpc::queueAndSenders;
            CHECK(task->bootPoll(names.data(), flags.data(), rows.data(), limit));
            for (size_t i = 0; i < limit; ++i)
                CHECK(rows[2*i] == (i != 256 && i != 1024) && rows[2*i+1] == (i == limit - 1));
        } else {
            CHECK(rows.front() == 99 && rows.back() == 99);
        }
        bytes.resize(256);
        CHECK(!task->poll(active, bytes, aux) && !std::memcmp(bytes.data() + 20, message + 5, 4));
        CHECK(task->bootStatuses(ports, counts, 4) && !counts[2] && counts[3] && !counts[6] && counts[7]);
        // Hold the first frame across a timeout, scratch reuse and a full-size
        // transfer. Exercise both the local root and the private worker pipe.
        std::vector<uint8_t> held, heldAux;
        for (uint32_t length : {128u, 24u, 1024u, 32764u, 32768u, 65536u, 28u}) {
            const uint32_t header[]{19, length, active, 0, 0, 123 + length};
            std::vector<uint8_t> wire(length, uint8_t(length / 4 + 7));
            std::memcpy(wire.data(), header, sizeof header);
            std::vector<uint8_t> sentAux(length == 128 ? 1024 : 0, 0x5a);
            if (!sentAux.empty()) {
                const uint32_t auxHeader[]{uint32_t(sentAux.size()), 0};
                std::memcpy(sentAux.data(), auxHeader, sizeof auxHeader);
            }
            CHECK(!task->send(wire, sentAux, 0));
            std::vector<uint8_t> frame, receivedAux;
            CHECK(!task->pollQueued(active, frame, receivedAux));
            CHECK(frame.size() == length && receivedAux == sentAux);
            CHECK(!std::memcmp(frame.data() + 4, &length, 4));
            CHECK(task->lastBootAudit().pid == (task == &root ? 1u : 42u));
            CHECK(!std::memcmp(frame.data() + 20, wire.data() + 20, length - 20));
            if (length == 128) {
                held = std::move(frame);
                heldAux = std::move(receivedAux);
            }
            CHECK(task->pollQueued(active, frame, receivedAux) == idroid::ipc::MACH_RCV_TIMED_OUT);
            CHECK(held.size() == 128 && held[24] == 39 && held.back() == 39);
            CHECK(heldAux.size() == 1024 && heldAux[8] == 0x5a && heldAux.back() == 0x5a);
        }
        CHECK(!task->call(SessionIpc::release, active));
        CHECK(task->bootStatuses(ports, counts, 4) && !counts[3] && !counts[7]);
    }
    std::puts("Boot status batches preserve queue order and send-right state");
    return 0;
}

static int serviceBootstrapAlias() {
    using iuwp::SessionIpc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    auto service = supervisor.call(SessionIpc::allocate);
    CHECK(service && !supervisor.call(SessionIpc::insert, service));
    auto grant = supervisor.copyBootstrap(service, {42, 0, 0, 2});
    CHECK(grant.name);
    {
        iuwp::Ports proxy(42);
        proxy.adoptChildBootstrap(grant, true);
        CHECK(proxy.inheritedSend(proxy.kernel.registered[0]) == grant.name);
        CHECK(!proxy.dropProxyIds(0, 501)); // Ordinary boot grants cannot change IDs.
    }
    CHECK(SessionIpc::bootExec(grant, 3));
    grant.second = grant.name;
    iuwp::Ports daemon(42);
    daemon.adoptChildBootstrap(grant, true);
    const auto name = daemon.kernel.bootstrapPort;
    CHECK(name && daemon.kernel.registered[0] == name && daemon.inheritedSend(name) == grant.name);
    Guest guest;
    auto task = daemon.trap(guest, M_task_self_trap, {});
    auto reply = daemon.trap(guest, M_mach_reply_port, {});
    const uint32_t clearBootstrap[]{0x80001513, 52, task, reply, 0, MIG_task_set_special_port_from_user,
                                    1, 0, 0, 19u << 16, 0, 1, 4};
    const uint32_t clearRegistered[]{0x80001513, 64, task, reply, 0, MIG_mach_ports_register,
                                     3, 0, 0, 19u << 16, 0, 0, 19u << 16, 0, 0, 19u << 16};
    auto clear = [&](const auto& msg) {
        std::memcpy(guest.words, msg, sizeof msg);
        return !daemon.trap(guest, M_mach_msg_trap, {0, 3, sizeof msg, sizeof guest.words, reply}) &&
               guest.words[5] == msg[5] + 100 && !guest.words[8];
    };
    CHECK(clear(clearBootstrap) && !daemon.kernel.bootstrapPort);
    CHECK(daemon.inheritedSend(name) == grant.name);
    CHECK(clear(clearRegistered) && !daemon.kernel.registered[0]);
    CHECK(!daemon.inheritedSend(name));
    std::puts("Service exec shared bootstrap and registered right passed");
    return 0;
}

// Exercise backpressure with the real private kernel and one queue slot.
static int bootSendWait(bool replyWatches = false) {
    using iuwp::SessionIpc;
    using namespace idroid::ipc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    CHECK(service && !supervisor.call(SessionIpc::insert, service));
    CHECK(!supervisor.call(SessionIpc::limit, service, 1));
    auto grant = supervisor.copyBootstrap(service, {12, 501, 501, 2});
    CHECK(grant.name);
    iuwp::Ports app(12);
    app.adoptChildBootstrap(grant, false);
    Guest guest;
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap);
    auto reply = trap(M_mach_reply_port);
    const uint32_t getBootstrap[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
    std::memcpy(guest.words, getBootstrap, sizeof getBootstrap);
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof guest.words, reply}));
    const uint32_t port = guest.words[7];
    CHECK(port == app.kernel.bootstrapPort);
    auto fill = [&] {
        const uint32_t msg[]{19, 24, port, 0, 0, 0x1111};
        std::memcpy(guest.words, msg, sizeof msg);
        return !trap(M_mach_msg_trap, {0, 1, sizeof msg}) && !app.blocking;
    };
    std::vector<uint8_t> wire(512), aux;
    auto word = [&](size_t i) {
        uint32_t value;
        std::memcpy(&value, wire.data() + 4 * i, 4);
        return value;
    };
    auto take = [&](uint32_t id) {
        wire.resize(512);
        return !supervisor.poll(service, wire, aux) && word(5) == id;
    };
    // Exercise a full type snapshot and a short tail over a private pipe.
    // Live replies must survive repeated scans. Death is reported once, in
    // local name order, even when the destinations die in reverse order.
    if (replyWatches) {
        const auto inbox = trap(M_mach_reply_port);
        const auto notify = trap(M_mach_reply_port);
        const uint32_t offer[]{0x80000013, 40, port, 0, 0, 97, 1, inbox, 0, 20 << 16};
        std::memcpy(guest.words, offer, sizeof offer);
        CHECK(inbox && notify && !trap(M_mach_msg_trap, {0, 1, sizeof offer}) && take(97));
        const auto remote = word(7);
        // Hold a real message without receiving it. Quiet snapshots may
        // back off, but the next arrival must preempt the fallback timer.
        if (SessionIpc::supportsDepthWatch() && grant.wake) {
            using namespace std::chrono;
            app.enableIdleBootPolling();
            auto enqueue = [&](uint32_t id) {
                const uint32_t msg[]{19, 24, remote, 0, 0, id};
                wire.resize(sizeof msg);
                std::memcpy(wire.data(), msg, sizeof msg);
                aux.clear();
                return !supervisor.send(wire, aux, 0);
            };
            CHECK(enqueue(98));
            CHECK(WaitForSingleObject(grant.wake.get(), 1000) == WAIT_OBJECT_0);
            app.messageSignalled();
            bool extended = false;
            for (unsigned i = 0; i < 80 && !extended; ++i) {
                auto due = app.nextTimer();
                CHECK(due <= steady_clock::now() + milliseconds(100));
                std::this_thread::sleep_until(due);
                app.fireTimers();
                extended = app.nextTimer() > steady_clock::now() + milliseconds(48);
            }
            CHECK(extended && WaitForSingleObject(grant.wake.get(), 0) == WAIT_TIMEOUT);
            CHECK(enqueue(99) && WaitForSingleObject(grant.wake.get(), 1000) == WAIT_OBJECT_0);
            app.messageSignalled();
            app.fireTimers();
            CHECK(app.nextTimer() <= steady_clock::now() + milliseconds(3));
            for (auto id : {98u, 99u}) {
                CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, inbox}));
                CHECK(guest.words[5] == id);
            }
        }
        constexpr auto count = SessionIpc::maxStatuses + 2;
        std::array<uint32_t, count> dest{}, once{};
        for (uint32_t i = 0; i < count; ++i) {
            dest[i] = supervisor.call(SessionIpc::allocate);
            const uint32_t msg[]{0x1513, 24, remote, dest[i], 0, 1000 + i};
            wire.resize(sizeof msg);
            std::memcpy(wire.data(), msg, sizeof msg);
            aux.clear();
            CHECK(dest[i] && !supervisor.send(wire, aux, 0));
            app.messageSignalled();
            app.fireTimers();
            CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, inbox}));
            once[i] = guest.words[2];
            CHECK(once[i] && guest.words[5] == 1000 + i);
        }
        for (uint32_t i = 0; i < count; ++i) {
            CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap,
                        {task, once[i], 72, 1, notify, 21, 256}));
        }
        auto scan = [&] { app.messageSignalled(); app.fireTimers(); };
        scan();
        scan();
        CHECK(!app.messageReady(notify));
        for (auto i : {count - 1, count - 2, 0u})
            CHECK(!supervisor.call(SessionIpc::destroy, dest[i]));
        scan();
        scan();
        for (auto i : {0u, count - 2, count - 1}) {
            CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, notify}));
            CHECK(guest.words[5] == 72 && guest.words[8] == once[i]);
        }
        CHECK(!app.messageReady(notify));
        const uint32_t response[]{18, 24, once[1], 0, 0, 98};
        std::memcpy(guest.words, response, sizeof response);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof response}));
        wire.resize(512);
        CHECK(!supervisor.poll(dest[1], wire, aux) && word(5) == 98);
        return 0;
    }
    // A watched service can check in while a local queue holds a send copy.
    {
        guest.words[0] = 0x18; // MPO_IMPORTANCE_RECEIVER | MPO_INSERT_SEND_RIGHT
        guest.words[1] = guest.words[2] = guest.words[3] = 0;
        CHECK(!trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 0, 16}));
        const auto listener = guest.words[4];
        const auto carrier = trap(M_mach_reply_port);
        CHECK(app.canWatch(listener));
        const uint32_t watches[]{listener};
        CHECK(!app.hasServiceDemand(watches));
        const uint32_t demand[]{19, 24, listener, 0, 0, 89};
        std::memcpy(guest.words, demand, sizeof demand);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof demand}));
        CHECK(app.hasServiceDemand(watches) && app.hasServiceDemand(watches));
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, listener}) && guest.words[5] == 89);
        CHECK(!app.hasServiceDemand(watches));
        app.watch(listener, 81);
        const uint32_t copy[]{0x80000014, 40, carrier, 0, 0, 90, 1, listener, 0, 19 << 16};
        std::memcpy(guest.words, copy, sizeof copy);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof copy}));
        const uint32_t both[]{0x80000013, 52, port, 0, 0, 91, 2, listener, 0, 16 << 16,
                              listener, 0, 17 << 16};
        std::memcpy(guest.words, both, sizeof both);
        CHECK(trap(M_mach_msg_trap, {0, 1, sizeof both}) == MACH_SEND_INVALID_RIGHT);
        CHECK(app.canReceive(listener));
        const uint32_t move[]{0x80000013, 40, port, 0, 0, 92, 1, listener, 0, 16 << 16};
        std::memcpy(guest.words, move, sizeof move);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof move}) && take(92));
        const auto raw = word(7);
        CHECK(raw && !app.canReceive(listener));
        app.unwatch(81);
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, carrier}));
        CHECK(guest.words[7] == listener && portRefs(app, guest, task, reply, listener, 0, 2));
        const uint32_t ping[]{19, 24, listener, 0, 0, 93};
        std::memcpy(guest.words, ping, sizeof ping);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof ping}));
        wire.resize(512);
        CHECK(!supervisor.poll(raw, wire, aux) && word(5) == 93);
        CHECK(!supervisor.call(SessionIpc::destroy, raw));
    }
    // The first export makes a send right only for the peer. A later local
    // MAKE_SEND must be transferable through that same WSM endpoint.
    for (bool localMessage : {false, true}) {
        const auto callback = trap(M_mach_reply_port);
        auto forward = [&](uint32_t disposition) {
            const uint32_t packet[]{0x80000013, 40, port, 0, 0, 0x40000000, 1, callback, 0, disposition << 16};
            std::memcpy(guest.words, packet, sizeof packet);
            return trap(M_mach_msg_trap, {0, 0x11, sizeof packet});
        };
        CHECK(callback && !forward(20) && take(0x40000000) && word(9) == (17u << 16));
        const auto remote = word(7);
        CHECK(remote && supervisor.call(SessionIpc::type, remote) == TYPE_SEND);
        CHECK(forward(19) == MACH_SEND_INVALID_RIGHT && forward(17) == MACH_SEND_INVALID_RIGHT);
        if (localMessage) {
            const auto carrier = trap(M_mach_reply_port);
            const uint32_t local[]{0x80000014, 40, carrier, 0, 0, 42, 1, callback, 0, 20 << 16};
            std::memcpy(guest.words, local, sizeof local);
            CHECK(carrier && !trap(M_mach_msg_trap, {0, 0x103, sizeof local, sizeof guest.words, carrier}));
            CHECK(guest.words[5] == 42 && guest.words[7] == callback && guest.words[9] == (17u << 16));
        } else {
            CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, callback, callback, 20}));
        }
        CHECK(fill() && forward(17) == MACH_SEND_TIMED_OUT && take(0x1111));
        CHECK(app.canReceive(callback) && portRefs(app, guest, task, reply, callback, 0, 1));
        // The local queue holds the receive right, but this task still has
        // its own send reference. Forwarding must not dequeue the receiver.
        const auto waiting = trap(M_mach_reply_port);
        const uint32_t pending[]{0x80000014, 40, waiting, 0, 0, 44, 1, callback, 0, 16 << 16};
        std::memcpy(guest.words, pending, sizeof pending);
        CHECK(waiting && !trap(M_mach_msg_trap, {0, 1, sizeof pending}) && !app.canReceive(callback));
        CHECK(!forward(19) && take(0x40000000) && word(7) == remote && !app.canReceive(callback));
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, waiting}));
        CHECK(guest.words[5] == 44 && guest.words[7] == callback && app.canReceive(callback));
        CHECK(!forward(19) && take(0x40000000) && word(7) == remote && word(9) == (17u << 16));
        CHECK(portRefs(app, guest, task, reply, callback, 0, 1));
        CHECK(!forward(17) && take(0x40000000) && word(7) == remote && word(9) == (17u << 16));
        CHECK(app.canReceive(callback) && portRefs(app, guest, task, reply, callback, 0, 0));
        CHECK(forward(19) == MACH_SEND_INVALID_RIGHT && forward(17) == MACH_SEND_INVALID_RIGHT);
        // Transfer the receiver after acquiring another local reference.
        // One branch keeps an alias, the other moves both rights at once.
        CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, callback, callback, 20}));
        if (localMessage) {
            const uint32_t both[]{0x80000013, 52, port, 0, 0, 43, 2, callback, 0, 16 << 16,
                                  callback, 0, 17 << 16};
            std::memcpy(guest.words, both, sizeof both);
            CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof both}) && take(43) &&
                  word(7) == remote && word(10) == remote && word(12) == (17u << 16));
        } else {
            CHECK(!forward(16) && take(0x40000000) && word(7) == remote);
            CHECK(!forward(17) && take(0x40000000) && word(7) == remote);
        }
        CHECK(!app.canReceive(callback));
        CHECK(!supervisor.call(SessionIpc::destroy, remote));
    }
    for (uint32_t name : {0u, UINT32_MAX}) {
        for (uint32_t disposition : {19u, 20u, 21u, 22u}) {
            const uint32_t msg[]{0x80000013, 56, port, 0, 0, 0x2db7, 1, name, 0, disposition << 16, 0, 1, 0, 0};
            std::memcpy(guest.words, msg, sizeof msg);
            auto kr = trap(M_mach_msg_trap, {0, 1, sizeof msg});
            if (disposition == 22) {
                CHECK(kr == MACH_SEND_INVALID_RIGHT);
            } else {
                CHECK(!kr && take(0x2db7) && word(7) == name);
                CHECK(word(9) == ((disposition == 21 ? 18u : 17u) << 16));
            }
        }
    }
    app.setDisplay({393, 852, 3});
    CHECK(app.kernel.ioMain && app.kernel.surfaceRoot);
    CHECK(!app.kernel.aksService && !app.kernel.amfiService && !app.kernel.amfiClient &&
          !app.kernel.powerRoot && !app.kernel.framebuffer && !app.kernel.backlight && !app.kernel.digitizer);
    for (auto name : {"com.apple.backboard.display.services", "com.apple.CARenderServer"}) {
        auto body = dictionary([&](Writer& w) { w.text("name", name); });
        CHECK(ioswine::xpc::lookupName(body) == name);
        for (uint32_t id : {0x400000cfu, 0x40000324u}) {
            const uint32_t header[]{19, uint32_t(24 + body.size()), port, 0, 0, id};
            std::memcpy(guest.words, header, sizeof header);
            std::memcpy(guest.words + 6, body.data(), body.size());
            CHECK(!trap(M_mach_msg_trap, {0, 1, header[1]}) && take(id));
            CHECK(!std::memcmp(wire.data() + 24, body.data(), body.size()));
        }
    }
    std::vector<std::pair<size_t, uint32_t>> completed;
    auto poll = [&] {
        app.blocking = false;
        guest.current = 9;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        app.fireTimers();
        app.pollReceivers(guest, [&](size_t thread, uint32_t kr) { completed.emplace_back(thread, kr); });
    };
    // A lookup can race the creator's copyout of MACH_NOTIFY_PORT_DESTROYED.
    // Only an existing send can cross the session during that interval.
    for (bool keepSend : {false, true}) {
        const auto listener = trap(M_mach_reply_port);
        const auto backup = trap(M_mach_reply_port);
        if (keepSend)
            CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, listener, listener, 20}));
        CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap, {task, listener, 69, 0, backup, 21, 256}));
        CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, listener, 1, UINT32_MAX}));
        CHECK(!app.canReceive(listener));
        auto transfer = [&](uint32_t disposition) {
            const uint32_t packet[]{0x80000013, 40, port, 0, 0, 94, 1, listener, 0, disposition << 16};
            std::memcpy(guest.words, packet, sizeof packet);
            return trap(M_mach_msg_trap, {0, 1, sizeof packet});
        };
        CHECK(transfer(20) == MACH_SEND_INVALID_RIGHT);
        CHECK(transfer(16) == MACH_SEND_INVALID_RIGHT);
        if (keepSend) {
            CHECK(!transfer(19) && take(94) && word(7));
            const uint32_t ping[]{19, 24, word(7), 0, 0, 95};
            wire.resize(sizeof ping);
            std::memcpy(wire.data(), ping, sizeof ping);
            aux.clear();
            CHECK(!supervisor.send(wire, aux, 0));
            poll();
            CHECK(!app.canReceive(listener) && !app.messageReady(listener));
        } else CHECK(transfer(19) == MACH_SEND_INVALID_RIGHT);
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, backup}));
        CHECK(guest.words[5] == 69 && guest.words[7] == listener && app.canReceive(listener));
        if (keepSend) {
            poll();
            CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, listener}));
            CHECK(guest.words[5] == 95 && portRefs(app, guest, task, reply, listener, 0, 1));
        }
    }
    // libdispatch retries a full listener with MACH_SEND_NOTIFY after
    // requesting a delayed notification on its own task-local send name.
    uint32_t field = SessionIpc::sendReadiness, readiness[2]{};
    if (supervisor.bootPoll(&service, &field, readiness, 1)) {
        auto target = trap(M_mach_reply_port);
        CHECK(target && fill());
        CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap, {task, port, 66, 0, target, 21, 256}));
        CHECK(trap(M_mach_msg_trap, {0, 0x11, 24}) == MACH_SEND_TIMED_OUT);
        CHECK(take(0x1111));
        poll();
        CHECK(!app.messageSize(target) && fill());
        CHECK(trap(M_mach_msg_trap, {0, 0x91, 24}) == MACH_SEND_TIMED_OUT);
        poll();
        CHECK(!app.messageSize(target) && take(0x1111));
        poll();
        CHECK(app.messageSize(target) == 36);
        CHECK(!trap(M_mach_msg_trap, {0, 2, 0, sizeof guest.words, target}));
        CHECK(guest.words[5] == 66 && guest.words[8] == port);
        poll();
        CHECK(!app.messageSize(target) && completed.empty());
        CHECK(fill() && take(0x1111));
        std::puts("Delayed send-possible notification after remote listener drain passed");
    }
    // A nonblocking virtual copy borrows the encoder's storage for the
    // first send only. After a timeout a retry must own its own snapshot.
    {
        CHECK(fill());
        const uint32_t original[]{0x01234567, 0x89abcdef, 0xfedcba98};
        const uint32_t body[]{0x80000013, 44, port, 0, 0, 0x2d59, 1, 2048, 0, 0x01000100, sizeof original};
        std::memcpy(guest.words, body, sizeof body);
        std::memcpy(guest.words + 512, original, sizeof original);
        guest.ownedStart = guest.nextMapping = 8192;
        CHECK(trap(M_mach_msg_trap, {0, 0x91, sizeof body}) == MACH_SEND_TIMED_OUT);
        CHECK(guest.words[7] == 8192 && !guest.words[8] && guest.words[9] == 0x01000101);
        CHECK(!std::memcmp(guest.words + 512, original, sizeof original));
        std::memset(guest.words + 512, 0, sizeof original);
        CHECK(trap(M_mach_msg_trap, {0, 0x91, sizeof body}) == MACH_SEND_TIMED_OUT);
        CHECK(guest.nextMapping == 8192 + sizeof original && take(0x1111));
        CHECK(!trap(M_mach_msg_trap, {0, 0x91, sizeof body}) && take(0x2d59));
        CHECK(guest.ownedStart == guest.nextMapping && word(10) == sizeof original);
        uint64_t address = word(7) | uint64_t(word(8)) << 32;
        auto snapshot = supervisor.mapping(address, word(10));
        CHECK(snapshot && !std::memcmp(snapshot.get(), original, sizeof original));
        guest.ownedStart = guest.nextMapping = sizeof guest.words;

        // A parked send uses the snapshot taken before the thread blocked.
        // Never publish it into a descriptor another thread has replaced.
        for (bool replace : {false, true}) {
            CHECK(fill());
            std::memcpy(guest.words, body, sizeof body);
            std::memcpy(guest.words + 512, original, sizeof original);
            guest.nextMapping = 8192;
            guest.current = 5;
            CHECK(!trap(M_mach_msg_trap, {0, 0x11, sizeof body, 0, 0, 40}) && app.blocking);
            std::memset(guest.words + 512, 0, sizeof original);
            if (replace) guest.words[7] = 4096;
            std::this_thread::sleep_for(std::chrono::milliseconds(55));
            poll();
            CHECK(completed.size() == 1 && completed[0].first == 5 && take(0x1111));
            if (replace) {
                CHECK(completed[0].second == (MACH_SEND_TIMED_OUT | 0x1000));
                CHECK(guest.words[7] == 4096 && guest.nextMapping == 8192);
            } else {
                CHECK(completed[0].second == MACH_SEND_TIMED_OUT && guest.words[7] == 8192);
                CHECK(!std::memcmp(guest.words + 2048, original, sizeof original));
            }
            completed.clear();
            guest.nextMapping = sizeof guest.words;
        }
    }
    CHECK(fill());
    const auto moved = trap(M_mach_reply_port);
    const uint32_t msg[]{0x80000013, 60, port, 0, 0, 0x2d50, 2, moved, 0, 16 << 16,
                         2048, 0, 1 << 24, 12, 0xaabbccdd};
    const uint32_t data[]{0x1234, 0xabcd, 0x4567};
    std::memcpy(guest.words, msg, sizeof msg);
    std::memcpy(guest.words + 512, data, sizeof data);
    CHECK(trap(M_mach_msg_trap, {0, 0x11, sizeof msg}) == MACH_SEND_TIMED_OUT);
    CHECK(!app.blocking && app.canReceive(moved));
    // Timeout expiry leaves the receive right intact and never causes a
    // late enqueue, even if the reader frees a slot before the next poll.
    guest.current = 5;
    CHECK(!trap(M_mach_msg_trap, {0, 0x11, sizeof msg, 0, 0, 40}) && app.blocking);
    std::this_thread::sleep_for(std::chrono::milliseconds(55));
    CHECK(take(0x1111));
    poll();
    CHECK(completed.size() == 1 && completed[0].first == 5 && completed[0].second == MACH_SEND_TIMED_OUT);
    CHECK(app.canReceive(moved) && supervisor.poll(service, wire, aux) == MACH_RCV_TIMED_OUT);
    completed.clear();
    CHECK(fill());
    std::memcpy(guest.words, msg, sizeof msg);
    guest.current = 6;
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof msg}) && app.blocking);
    std::memset(guest.words, 0, sizeof guest.words);
    poll();
    CHECK(completed.empty() && app.canReceive(moved));
    CHECK(take(0x1111));
    poll();
    CHECK(completed.size() == 1 && completed[0].first == 6 && !completed[0].second);
    CHECK(!app.canReceive(moved) && take(0x2d50) && word(14) == 0xaabbccdd);
    CHECK(supervisor.call(SessionIpc::type, word(7)) == TYPE_RECEIVE);
    uint64_t address = word(10) | uint64_t(word(11)) << 32;
    CHECK(address && word(13) == sizeof data);
    auto snapshot = supervisor.mapping(address, word(13));
    CHECK(snapshot && !std::memcmp(snapshot.get(), data, sizeof data));
    CHECK(supervisor.poll(service, wire, aux) == MACH_RCV_TIMED_OUT);

    // Once a combined request is enqueued, polling waits only for its reply.
    CHECK(fill());
    const uint32_t request[]{0x1513, 24, port, reply, 0, 0x2d53};
    std::memcpy(guest.words, request, sizeof request);
    guest.current = 7;
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof request, sizeof guest.words, reply}) && app.blocking);
    CHECK(take(0x1111));
    poll();
    CHECK(completed.size() == 1 && take(0x2d53) && word(2));
    const uint32_t response[]{0x80000012, 56, word(2), 0, 0, 0x2db7, 1, 0, 0, 19u << 16, 0, 1, 0, 0};
    poll();
    CHECK(completed.size() == 1 && supervisor.poll(service, wire, aux) == MACH_RCV_TIMED_OUT);
    wire.resize(sizeof response);
    std::memcpy(wire.data(), response, sizeof response);
    aux.clear();
    CHECK(!supervisor.send(wire, aux, 0));
    poll();
    CHECK(completed.size() == 2 && completed[1].first == 7 && !completed[1].second && guest.words[5] == 0x2db7);
    CHECK(guest.words[1] == 56 && guest.words[6] == 1 && !guest.words[7] && guest.words[9] == (17u << 16));

    // A server dropping its send-once right must wake exactly the waiting RPC.
    std::memcpy(guest.words, request, sizeof request);
    guest.current = 8;
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof request, sizeof guest.words, reply}) && app.blocking);
    CHECK(take(0x2d53) && word(2) && !supervisor.call(SessionIpc::release, word(2)));
    poll();
    CHECK(completed.size() == 3 && completed.back().first == 8 && !completed.back().second);
    CHECK(guest.words[5] == 71 && guest.words[1] == 24 && guest.words[3] == reply);

    // A sibling can drain the queue before the guest's positive timeout.
    // Earlier cases exercise the legacy fast poll, including a moved right.
    app.enableIdleBootPolling();
    CHECK(fill());
    const uint32_t timed[]{19, 24, port, 0, 0, 0x1234};
    std::memcpy(guest.words, timed, sizeof timed);
    guest.current = 10;
    CHECK(!trap(M_mach_msg_trap, {0, 0x11, sizeof timed, 0, 0, 5000}) && app.blocking);
    auto watch = SessionIpc::supportsSendWatch() && grant.wake;
    auto arm = [&] {
        if (!watch) return;
        WaitForSingleObject(grant.wake.get(), 0); // drain any earlier hint
        app.messageSignalled();
        app.fireTimers();
    };
    auto wake = [&] {
        if (!watch) return true;
        if (!app.messageEvent() || WaitForSingleObject(app.messageEvent(), 1000) != WAIT_OBJECT_0) return false;
        app.messageSignalled();
        return true;
    };
    arm();
    CHECK(take(0x1111) && wake());
    poll();
    CHECK(completed.size() == 4 && completed.back().first == 10 && !completed.back().second && take(0x1234));

    // A full snapshot delivers SEND_POSSIBLE and erases subscriptions while
    // the next batch still needs its own notices. Mix in a dead-name request
    // and verify that the second sweep cannot redeliver earlier results.
    if (supervisor.bootPoll(&service, &field, readiness, 1)) {
        struct Notice { uint32_t local, target; };
        std::vector<Notice> notices;
        uint32_t destroyAfter = 0;
        for (unsigned i = 0; i < SessionIpc::maxStatuses + 2; ++i) {
            const auto local = trap(M_mach_reply_port);
            const auto target = trap(M_mach_reply_port);
            CHECK(local && target && !trap(M__kernelrpc_mach_port_insert_right_trap, {task, local, local, 20}));
            const uint32_t packet[]{0x80000013, 40, port, 0, 0, 96, 1, local, 0, 16 << 16};
            std::memcpy(guest.words, packet, sizeof packet);
            CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof packet}) && take(96) && word(7));
            if (!i) destroyAfter = word(7);
            CHECK(!trap(M__kernelrpc_mach_port_request_notification_trap,
                        {task, local, i ? 66u : 72u, 1, target, 21, 256}));
            CHECK(!app.messageSize(target));
            notices.push_back({local, target});
        }
        app.messageSignalled();
        app.fireTimers();
        CHECK(!app.messageSize(notices.front().target));
        for (size_t i = 1; i < notices.size(); ++i) {
            auto [local, target] = notices[i];
            CHECK(app.messageSize(target) == 36);
            CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, target}));
            CHECK(guest.words[5] == 66 && guest.words[8] == local);
        }
        CHECK(!supervisor.call(SessionIpc::destroy, destroyAfter));
        app.messageSignalled();
        app.fireTimers();
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, notices.front().target}));
        CHECK(guest.words[5] == 72 && guest.words[8] == notices.front().local);
        for (auto [local, target] : notices) CHECK(!app.messageSize(target));
    }

    // Destination death must cancel the pending transfer without consuming it.
    CHECK(fill());
    auto kept = trap(M_mach_reply_port);
    const uint32_t transfer[]{0x80000013, 40, port, 0, 0, 0x3333, 1, kept, 0, 16 << 16};
    std::memcpy(guest.words, transfer, sizeof transfer);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof transfer}) && app.blocking);
    arm();
    CHECK(!supervisor.call(SessionIpc::destroy, service) && wake());
    poll();
    CHECK(completed.size() == 5 && completed.back().second == MACH_SEND_INVALID_DEST && app.canReceive(kept));
    std::puts("Boot queue backpressure, OOL snapshots, reply and cancellation passed");
    return 0;
}

static int bootTaskNames() {
    using iuwp::SessionIpc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    const auto mailbox = supervisor.call(SessionIpc::allocate);
    CHECK(service && mailbox && !supervisor.call(SessionIpc::insert, service));
    CHECK(!supervisor.call(SessionIpc::insert, mailbox));
    auto grant = supervisor.copyBootstrap(service, {12, 0, 0, 2});
    CHECK(grant.name);
    iuwp::Ports app(12);
    app.adoptChildBootstrap(grant, false);
    app.kernel.uid = app.kernel.gid = 0;
    app.kernel.auditVersion = 2;
    CHECK(!app.canQueryTaskNames());
    app.publishServiceImage({1, 2, 3});
    CHECK(app.canQueryTaskNames());
    Guest guest;
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap), reply = trap(M_mach_reply_port);
    const uint32_t getBootstrap[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
    std::memcpy(guest.words, getBootstrap, sizeof getBootstrap);
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof guest.words, reply}));
    auto port = guest.words[7];
    const uint32_t getMailbox[]{0x1513, 24, port, reply, 0, 42};
    std::memcpy(guest.words, getMailbox, sizeof getMailbox);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof getMailbox}));
    std::vector<uint8_t> wire(512), aux;
    CHECK(!supervisor.poll(service, wire, aux));
    uint32_t destination;
    std::memcpy(&destination, wire.data() + 8, 4);
    auto send = [&](SessionIpc& sender, const auto& message) {
        wire.resize(sizeof message);
        std::memcpy(wire.data(), message, sizeof message);
        aux.clear();
        return sender.send(wire, aux, 0);
    };
    auto receive = [&](uint32_t name) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        app.fireTimers();
        return trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, name, 0});
    };
    uint32_t peerName;
    auto query = [&](uint32_t flavor) {
        const uint32_t info[]{0x1513, 40, peerName, reply, 0, MIG_task_info_from_user, 0, 1, flavor, 8};
        std::memcpy(guest.words, info, sizeof info);
        return trap(M_mach_msg_trap, {0, 3, sizeof info, sizeof guest.words, reply});
    };
    {
        auto child = supervisor.copyBootstrap(mailbox, {21, 501, 501, 3});
        SessionIpc sender;
        CHECK(child.name && sender.bootChild(child) && sender.publishImage(3, {4, 5, 6}));
        // Queue both messages before transferring the receiver. Neither
        // delivery can rely on another wake event or a periodic poll.
        const uint32_t first[]{19, 24, child.name, 0, 0, 44};
        const uint32_t second[]{19, 24, child.name, 0, 0, 45};
        CHECK(!send(sender, first) && !send(sender, second));
        const uint32_t transfer[]{0x80000012, 40, destination, 0, 0, 43, 1, mailbox, 0, 16 << 16};
        CHECK(!send(supervisor, transfer) && !receive(reply));
        auto inbox = guest.words[7];
        CHECK(inbox && app.canReceive(inbox));
        const uint32_t watches[]{reply, inbox};
        // The pending client must be visible before the next regular poll.
        CHECK(app.hasServiceDemand(watches));
        CHECK(app.nextTimer() <= std::chrono::steady_clock::now());
        app.fireTimers();
        CHECK(app.messageReady(inbox) && !app.messageSize(inbox));
        CHECK(trap(M_mach_msg_trap, {0, 0x106, 0, 8, inbox}) == idroid::ipc::MACH_RCV_TOO_LARGE);
        CHECK(guest.words[1] == 24 && app.messageSize(inbox) == 24);
        // Being queued does not constitute delivery of the sender's identity.
        CHECK(trap(M_task_name_for_pid, {task, 21, 512}) == 5 && !guest.words[128]);
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, inbox}) && guest.words[5] == 44);
        CHECK(app.messageReady(inbox) && !app.messageSize(inbox));
        CHECK(!trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, inbox}) && guest.words[5] == 45);
        CHECK(!app.messageReady(inbox));
        CHECK(!app.hasServiceDemand(watches));
        CHECK(!trap(M_task_name_for_pid, {task, 21, 512}));
        peerName = guest.words[128];
        CHECK(peerName && peerName != task);
        CHECK(!trap(M_pid_for_task, {peerName, 516}) && guest.words[129] == 21);
        CHECK(!query(15) && !guest.words[8] && guest.words[9] == 8);
        auto token = iuwp::BootAudit{21, 501, 501, 3}.token();
        CHECK(!std::memcmp(guest.words + 10, token.data(), sizeof token));
        CHECK(!query(17) && guest.words[8] == 4);
        // A live peer task name grants no access to its Mach namespace.
        CHECK(portRefs(app, guest, peerName, reply, inbox, 1, 0, -303));
        CHECK(trap(M_task_name_for_pid, {peerName, 12, 512}) == 5);
        app.kernel.uid = 501;
        CHECK(trap(M_task_name_for_pid, {task, 21, 512}) == 5);
        app.kernel.uid = 0;
    }
    CHECK(!query(15) && guest.words[8] == 4);
    CHECK(trap(M_pid_for_task, {peerName, 516}) == 4);
    CHECK(!trap(M__kernelrpc_mach_port_deallocate_trap, {task, peerName}));
    std::puts("Task names require delivered, live boot identities and permit only audit queries");
    return 0;
}

// Exercise the stock IOSurfaceCreateMachPort / IOSurfaceLookupFromMachPort ABI
// through the two published boot services below, including the private WSM hop.
static int bootSurfacePorts(auto& tx, auto& rx, uint32_t inbox, auto receive, uint32_t format,
                            iuwp::SessionIpc& supervisor, uint32_t service) {
    using namespace idroid::ipc;
    auto rpc = [](auto& endpoint, uint32_t dest, std::span<const uint32_t> body,
                  uint32_t method = MIG_io_connect_method, uint32_t capacity = sizeof(Guest::words)) {
        auto& msg = endpoint.guest.words;
        uint32_t size = uint32_t(24 + body.size_bytes());
        uint32_t bits = method == MIG_io_service_open_extended ? 0x80001513u : 0x1513u;
        uint32_t head[]{bits, size, dest, endpoint.reply, 0, method};
        std::memcpy(msg, head, sizeof head);
        std::ranges::copy(body, msg + 6);
        return endpoint.trap(M_mach_msg_trap, {0, 3, size, capacity, endpoint.reply});
    };
    auto counter = std::make_shared<uint32_t>();
    auto connect = [&](auto& endpoint, uint32_t& client) {
        endpoint.ports.enableIOKit(false, counter);
        endpoint.ports.setDisplay({393, 852, 3});
        endpoint.guest.sessionLimit = 2;
        auto& msg = endpoint.guest.words;
        CHECK(!rpc(endpoint, endpoint.trap(M_host_self_trap), {}, MIG_host_get_io_main) && msg[1] == 40 && msg[7]);
        uint32_t root[15]{0, 1, 48, 0xd3, 0x81000001, 0x0800000c};
        std::memcpy(root + 6, "IONameMatch", 12);
        root[9] = 0x89000011;
        std::memcpy(root + 10, "IOCoreSurfaceRoot", 17);
        CHECK(!rpc(endpoint, msg[7], root, MIG_io_service_get_matching_service_bin) && msg[1] == 40 && msg[7]);
        uint32_t open[]{2, endpoint.task, 0, 19 << 16, 0, 0, 1 << 24, 0, 0, 1, 0, 0, 1, 0};
        CHECK(!rpc(endpoint, msg[7], open, MIG_io_service_open_extended) && msg[1] == 52 && msg[7] && !msg[12]);
        client = msg[7];
        return 0;
    };
    auto descriptor = [format](const auto& msg) {
        return msg[1] == 340 && msg[5] == 2965 && !msg[8] && msg[9] == 0x120 && msg[16] &&
               msg[18] == 384 && msg[20] == 17 && msg[22] == 3 && msg[24] == 128 && !msg[26] &&
               msg[28] == format && msg[34] == 0x01010004 && !msg[82] && !msg[83] && !msg[84];
    };
    auto pixels = [](auto& endpoint) -> uint32_t* {
        auto& msg = endpoint.guest.words;
        auto& views = endpoint.guest.sessionViews;
        auto base = msg[10] | (uint64_t(msg[11]) << 32);
        if (views.size() != 2 || !views.contains(base) || views.at(base).length != 384) return nullptr;
        return static_cast<uint32_t*>(views.at(base).owner.get());
    };
    uint32_t source, target;
    CHECK(!connect(tx, source) && !connect(rx, target));
    auto& sent = tx.guest.words;
    auto& msg = rx.guest.words;
    auto& views = rx.guest.sessionViews;
    CHECK(!rpc(tx, source, linearSurface(format)) && descriptor(sent));
    const auto id = sent[16];
    // The receiver has its own allocation history. An import must preserve
    // the producer's identity without exposing any unimported surface.
    CHECK(!rpc(rx, target, linearSurface(format)) && descriptor(msg) && msg[16] != id);
    const auto other = msg[16];
    CHECK(rx.trap(M_iokit_user_client_trap, {target, 2, id}) == iuwp::IOSurfaceStore::missing);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 5, other}) && views.empty());
    auto* from = pixels(tx);
    CHECK(from);
    from[0] = 0xff345678;
    uint32_t make[19]{0, 1, 35, 2, id};
    make[14] = 1;
    for (auto i : {4, 5, 6, 7, 13, 14}) {
        auto saved = make[i];
        make[i] = i == 4 || i == 14 ? 0 : 1;
        CHECK(!rpc(tx, source, make) && sent[1] == 36 && sent[8]);
        make[i] = saved;
    }
    CHECK(rpc(tx, source, make, MIG_io_connect_method, 24) == MACH_RCV_TOO_LARGE);
    CHECK(!rpc(tx, source, make) && sent[1] == 60 && sent[5] == 2965 && !sent[8] && !sent[9] &&
          sent[10] == 1 && sent[11] && sent[11] != UINT32_MAX && !sent[12] && !sent[13] && !sent[14]);
    const auto port = sent[11];
    uint32_t lookup[17]{0, 1, 4, 1, id};
    lookup[11] = 0xc68;
    CHECK(!rpc(rx, target, lookup) && msg[1] == 36 && msg[8] && views.empty());
    CHECK(!tx.sendName(port, 19) && receive(inbox, 24) == MACH_RCV_TOO_LARGE && views.empty());
    // QuartzCore sends the surface and waits on a separate receive, without
    // a timeout. Replay the two mach_msg2 calls, including the task voucher.
    constexpr auto voucher = iuwp::KernelMessages::taskVoucher;
    CHECK(!tx.createBank() && sent[197] == voucher && !rx.createBank() && msg[197] == voucher);
    auto completion = tx.trap(M_mach_reply_port);
    CHECK(completion);
    uint32_t request[30]{0x80131513, 120, tx.dest, completion, voucher, 0x9c42, 1, port, 0, 19u << 16};
    std::memcpy(sent, request, sizeof request);
    CHECK(!tx.trap(M_mach_msg2_trap, {0, 0x400000001, 0x7880131513, (uint64_t(completion) << 32) | tx.dest,
                                      (0x9c42ull << 32) | voucher, 1, 0, 0}));
    tx.guest.current = 1;
    CHECK(!tx.trap(M_mach_msg2_trap, {0, 0x400000002, 0, 0, 0, uint64_t(completion) << 32, 0x5c, 0}) &&
          tx.ports.blocking);
    tx.ports.blocking = false;
    tx.guest.current = 0;
    CHECK(!receive(inbox) && msg[0] == 0x80001112 && msg[1] == sizeof request &&
          msg[2] && msg[3] == inbox && msg[5] == 0x9c42 && msg[6] == 1 &&
          msg[7] && msg[7] != UINT32_MAX && msg[9] == (17u << 16));
    const auto once = msg[2];
    const auto name = msg[7];
    CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, port, 0, 1));
    CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, name, 0, 1));
    uint32_t take[17]{0, 1, 34, 1, name};
    take[11] = 0xc68;
    for (auto i : {4, 5, 11, 12}) {
        auto saved = take[i];
        take[i] = i == 4 ? rx.dest : i == 11 ? 0x11f : 1;
        CHECK(!rpc(rx, target, take) && msg[1] == 36 && msg[8] && views.empty());
        take[i] = saved;
    }
    CHECK(rpc(rx, target, take, MIG_io_connect_method, 24) == MACH_RCV_TOO_LARGE);
    CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, name, 0, 1) && views.empty());
    CHECK(!rpc(rx, target, take) && descriptor(msg) && msg[16] == id);
    lookup[4] = msg[16];
    auto* to = pixels(rx);
    CHECK(to && to[0] == from[0]);
    // IOSurfaceIsInUse reads two adjacent counters in the shared state page.
    const auto status = msg[12] | (uint64_t(msg[13]) << 32);
    const auto uses = static_cast<const uint32_t*>(views.at(status).owner.get()) + 6;
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 0, id, 1}));
    CHECK(uses[0] == 0 && uses[1] == 1);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 1, lookup[4], 1}));
    CHECK(uses[0] == 0 && uses[1] == 1);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 0, lookup[4], 0}));
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 0, lookup[4], 1}));
    CHECK(uses[0] == 1 && uses[1] == 2);
    uint32_t saved[72];
    std::memcpy(saved, msg + 10, sizeof saved);
    // A WebKit-sized SetValue request. The receiver must see the sender's
    // attachment via its own ID, including changes made after import.
    uint32_t setValue[29]{0, 1, 9, 0, 56, id, 0, 0, 0xd3, 0x82000002,
                          0x04000020, 42, 0, 0x88000011};
    std::memcpy(setValue + 14, "test-attachment1", 17);
    setValue[23] = 4;
    CHECK(!rpc(tx, source, setValue) && !sent[8] && sent[9] == 4 && sent[10] == 3);
    uint32_t getValue[23]{0, 1, 10, 0, 29, lookup[4]};
    std::memcpy(getValue + 8, "test-attachment1", 17);
    getValue[17] = 128;
    CHECK(!rpc(rx, target, getValue) && !msg[8] && msg[9] == 28 && msg[10] == 3 &&
          msg[11] == 3 && msg[13] == 0xd3 && msg[14] == 0x84000020 && msg[15] == 42);
    setValue[11] = 71;
    setValue[13] = 0x88000020; // truncated key
    CHECK(!rpc(tx, source, setValue) && sent[8] == iuwp::IOSurfaceStore::bad);
    CHECK(!rpc(rx, target, getValue) && !msg[8] && msg[10] == 3 && msg[15] == 42);
    setValue[13] = 0x88000011;
    CHECK(!rpc(tx, source, setValue) && !sent[8] && sent[10] == 5);
    CHECK(!rpc(rx, target, getValue) && !msg[8] && msg[10] == 5 && msg[15] == 71);
    getValue[2] = 11;
    getValue[17] = 4;
    CHECK(!rpc(rx, target, getValue) && !msg[8] && msg[10] == 7);
    getValue[2] = 10;
    getValue[5] = id;
    getValue[17] = 128;
    CHECK(!rpc(tx, source, getValue) && !sent[8] && !sent[9]);
    // Bulk color metadata and detach code are read directly by the other
    // task from the two shared status blocks, not via a fresh lookup.
    uint32_t bulk[55]{0, 1, 27, 0, 160};
    auto bytes = reinterpret_cast<uint8_t*>(bulk + 5);
    bytes[58] = 2;
    bytes[59] = 3;
    bytes[100] = 1;
    bulk[39] = 132;
    bulk[41] = 0x4060;
    bulk[43] = id;
    CHECK(!rpc(tx, source, bulk) && !sent[8]);
    auto state = static_cast<const uint8_t*>(views.at(status).owner.get());
    auto tags = state + 0x34;
    CHECK(tags[58] == 2 && tags[59] == 3 && tags[100] == 1);
    bulk[39] = 133;
    bytes[58] = 7;
    CHECK(!rpc(tx, source, bulk) && sent[8] == iuwp::IOSurfaceStore::bad && tags[58] == 2);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 9, lookup[4], 0x40}));
    CHECK(tags[58] == 2 && !tags[59] && tags[100] == 1);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 8, lookup[4]}));
    CHECK(!tags[58] && tags[100] == 1);
    uint32_t mode[23]{0, 1, 43, 4, id, 0, 0xff, 0, 0x134, 0, 77};
    CHECK(!rpc(tx, source, mode) && !sent[8] && state[0x2028] == 0x34 && state[0x2010] == 77);
    uint32_t transactions[25]{0, 1, 58, 5, id};
    transactions[20] = 3;
    CHECK(!rpc(tx, source, transactions) && !sent[8] && sent[10] == 3 &&
          !sent[11] && !sent[12] && !sent[13] && !sent[14] && !sent[15] && !sent[16]);
    transactions[4] = 0;
    CHECK(!rpc(tx, source, transactions) && sent[8] == iuwp::IOSurfaceStore::missing);
    // Both tasks observe the same purgeability even with task-local IDs.
    uint32_t purge[19]{0, 1, 20, 2, id, 0, 1};
    purge[14] = 1;
    CHECK(!rpc(tx, source, purge) && sent[1] == 60 && !sent[8] && sent[10] == 1 && !sent[11]);
    purge[4] = lookup[4];
    purge[6] = 3;
    CHECK(!rpc(rx, target, purge) && msg[1] == 60 && !msg[8] && msg[10] == 1 && msg[11] == 1);
    purge[6] = 0;
    CHECK(!rpc(rx, target, purge) && msg[1] == 60 && !msg[8] && msg[11] == 1);
    purge[4] = id;
    purge[6] = 3;
    CHECK(!rpc(tx, source, purge) && sent[1] == 60 && !sent[8] && sent[10] == 1 && !sent[11]);
    CHECK(to[0] == 0xff345678 && from[0] == to[0]);
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 2, id}));
    CHECK(rx.trap(M_iokit_user_client_trap, {target, 2, lookup[4]}) == iuwp::IOSurfaceStore::busy);
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 3, id}));
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 2, lookup[4]}));
    // Last pixel of row 2, skipping the alignment padding.
    to[2 * 32 + 16] = 0xffabcdef;
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 3, lookup[4]}));
    CHECK(from[2 * 32 + 16] == 0xffabcdef);
    from[0] = 0xff998877;
    CHECK(to[0] == 0xff998877);
    CHECK(!rpc(rx, target, take) && descriptor(msg) && !std::memcmp(saved, msg + 10, sizeof saved));
    CHECK(!rpc(rx, target, lookup) && descriptor(msg) && !std::memcmp(saved, msg + 10, sizeof saved));

    // GPU -> content -> compositor. The third task must observe later
    // pixel changes, even after the relay has retired its staging address.
    const uint32_t relay[]{0x80000013, 40, rx.ports.kernel.bootstrapPort, 0, 0, 101, 1, name, 0, 19 << 16};
    CHECK(!rx.send(relay));
    std::vector<uint8_t> forwarded(128), attributes;
    CHECK(!supervisor.pollQueued(service, forwarded, attributes) && forwarded.size() == 44);
    uint64_t base;
    uint32_t length;
    std::memcpy(&base, forwarded.data() + 28, sizeof base);
    std::memcpy(&length, forwarded.data() + 40, sizeof length);
    CHECK(base && length == 3 * 0x4000);
    auto third = supervisor.mapping(base, length);
    CHECK(third);
    auto visible = static_cast<uint32_t*>(third.get()) + 2 * 0x4000 / sizeof(uint32_t);
    CHECK(visible[0] == from[0]);
    to[0] = 0xff018293;
    CHECK(visible[0] == to[0] && from[0] == to[0]);
    to[0] = 0xff998877;
    CHECK(!tx.trap(M__kernelrpc_mach_port_deallocate_trap, {tx.task, port}));
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 5, id}) && tx.guest.sessionViews.empty());
    CHECK(uses[0] == 1 && uses[1] == 1);
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, name}));
    // A malformed reply must leave the send-once right alive. The valid
    // complex reply carries zero descriptors and no further reply right.
    auto ack = [&](uint32_t count, uint32_t body, uint32_t local, uint32_t bank) {
        msg[6] = body;
        return rx.trap(M_mach_msg2_trap, {0, 0x400000001, 0x1c80131112, (uint64_t(local) << 32) | once,
                                         (0x9c42ull << 32) | bank, count, 0, 0});
    };
    CHECK(ack(0, 0, 0, rx.task) == 0x10000005);
    CHECK(ack(0, 0, rx.reply, voucher) == MACH_SEND_INVALID_HEADER);
    CHECK(ack(1, 0, 0, voucher) == MACH_SEND_INVALID_DATA);
    CHECK(ack(1, 1, 0, voucher) == 0x10000008);
    CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, once, 2, 1));
    CHECK(!ack(0, 0, 0, voucher));
    CHECK(ack(0, 0, 0, voucher) != 0);
    std::vector<std::pair<size_t, uint32_t>> resumed;
    tx.ports.messageSignalled();
    tx.ports.fireTimers();
    tx.ports.pollReceivers(tx.guest, [&](size_t thread, uint32_t kr) {
        resumed.emplace_back(thread, kr);
    });
    CHECK(resumed.size() == 1 && resumed[0].first == 1 && !resumed[0].second);
    CHECK(sent[0] == 0x80001200 && sent[1] == 28 && !sent[2] &&
          sent[3] == completion && !sent[4] && sent[5] == 0x9c42 && !sent[6]);
    CHECK(!tx.trap(M__kernelrpc_mach_port_deallocate_trap, {tx.task, voucher}));
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, voucher}));
    CHECK(!tx.trap(M__kernelrpc_mach_port_mod_refs_trap, {tx.task, completion, 1, uint32_t(-1)}));
    CHECK(!rpc(rx, target, take) && msg[1] == 36 && msg[8]);
    for (int i = 0; i < 2; ++i) {
        CHECK(!rx.trap(M_iokit_user_client_trap, {target, 5, lookup[4]}));
        CHECK(views.size() == 2 && to[0] == 0xff998877);
        CHECK(uses[0] == 1 && uses[1] == 1);
    }
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 5, lookup[4]}) && views.empty());
    const auto remaining = static_cast<const uint32_t*>(third.get()) + 0x4000 / sizeof(uint32_t) + 6;
    CHECK(!remaining[0] && !remaining[1] && visible[2 * 32 + 16] == 0xffabcdef);
    CHECK(!rpc(rx, target, lookup) && msg[1] == 36 && msg[8]);

    // Two 9 MiB pixel buffers plus headers must fit together. A fourth
    // such descriptor exceeds the live batch quota without consuming refs.
    auto large = linearSurface(format);
    // Match the WebKit page backing, including 56 padding bytes per row.
    constexpr uint32_t width = 1170, height = 2097, stride = 4736;
    large[15] = width;
    large[23] = height;
    CHECK(!rpc(tx, source, large) && sent[1] == 340 && sent[16] &&
          sent[18] == stride * height && sent[24] == stride && sent[28] == format);
    auto page = static_cast<uint32_t*>(tx.guest.sessionViews.at(sent[10] | (uint64_t(sent[11]) << 32)).owner.get());
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 2, sent[16]}));
    for (uint32_t y = 0; y < height; ++y) {
        auto row = page + y * (stride / 4);
        std::fill_n(row, width, 0xff000000u | y);
        row[width - 1] ^= 0x00ffffffu;
    }
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 3, sent[16]}));
    make[4] = sent[16];
    CHECK(!rpc(tx, source, make) && sent[1] == 60 && sent[11]);
    auto big = sent[11];
    const uint32_t excess[]{0x80000013, 76, tx.dest, 0, 0, 101, 4, big, 0, 19 << 16,
                            big, 0, 19 << 16, big, 0, 19 << 16, big, 0, 17 << 16};
    CHECK(tx.send(excess) == 0x1000000e);
    const uint32_t pair[]{0x80000013, 52, tx.dest, 0, 0, 101, 2, big, 0, 19 << 16, big, 0, 17 << 16};
    const bool previousTrace = rx.ports.trace;
    rx.ports.trace = true;
    CHECK(!tx.send(pair) && !receive(inbox) && msg[1] == 52 && msg[7] && msg[10]);
    rx.ports.trace = previousTrace;
    auto first = msg[7], second = msg[10];
    take[4] = first;
    CHECK(!rpc(rx, target, take) && msg[1] == 340 && msg[16] && msg[24] == stride);
    const auto imported = msg[16];
    const uint32_t forwardPage[]{0x80000013, 40, rx.ports.kernel.bootstrapPort, 0, 0, 101, 1, second, 0, 19 << 16};
    CHECK(!rx.send(forwardPage));
    forwarded.resize(128);
    CHECK(!supervisor.pollQueued(service, forwarded, attributes) && forwarded.size() == 44);
    std::memcpy(&base, forwarded.data() + 28, sizeof base);
    std::memcpy(&length, forwarded.data() + 40, sizeof length);
    CHECK(length == 9977856);
    auto finalView = supervisor.mapping(base, length);
    CHECK(finalView);
    const auto backing = iuwp::IOSurfaceStore::imported(finalView, length);
    CHECK(backing && iuwp::IOSurfaceStore::differingPixels(*backing) == width * (height - 1) + 1);
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 2, imported}));
    CHECK(!iuwp::IOSurfaceStore::differingPixels(*backing));
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 3, imported}));
    CHECK(!rx.trap(M_iokit_user_client_trap, {target, 5, imported}));
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, first}));
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, second}));
    CHECK(!tx.trap(M_iokit_user_client_trap, {source, 5, make[4]}));
    auto displayed = static_cast<const uint32_t*>(finalView.get()) + 2 * 0x4000 / sizeof(uint32_t);
    for (uint32_t y = 0; y < height; ++y) {
        auto row = displayed + y * (stride / 4);
        CHECK(row[0] == (0xff000000u | y) && row[width - 1] == (row[0] ^ 0x00ffffffu));
        CHECK(!row[width]);
    }
    auto uniform = static_cast<uint32_t*>(finalView.get()) + 2 * 0x4000 / sizeof(uint32_t);
    for (uint32_t y = 0; y < height; ++y) std::fill_n(uniform + y * (stride / 4), width, 0xffffffffu);
    CHECK(iuwp::IOSurfaceStore::differingPixels(*backing) == 0);
    uniform[(height - 1) * (stride / 4) + width - 1] = 0;
    CHECK(iuwp::IOSurfaceStore::differingPixels(*backing) == 1);
    return 0;
}

static int bootReusedTaskNames(iuwp::SessionIpc& supervisor, uint32_t first, uint32_t second,
                               auto& broker, uint32_t brokerInbox, auto& rx, uint32_t inbox, auto receive) {
    using namespace idroid::ipc;
    using iuwp::SessionIpc;
    // Recreate a sibling with identical audit fields and image bytes. Only
    // its WSM task ID distinguishes the two lifetimes.
    const iuwp::BootAudit same{32, 501, 501, 55};
    auto hello = [](SessionIpc& task, uint32_t dest) {
        const uint32_t message[]{19, 24, dest, 0, 0, 45};
        std::vector<uint8_t> wire(sizeof message), aux;
        std::memcpy(wire.data(), message, sizeof message);
        return task.send(wire, aux, 0);
    };
    uint32_t oldTask, oldName, oldPeer;
    {
        auto grant = supervisor.copyBootstrap(first, same, second);
        SessionIpc target;
        CHECK(grant.name && grant.second && target.bootChild(grant) && target.publishImage(same.version, {9}));
        oldTask = target.call(SessionIpc::pid);
        CHECK(oldTask && !hello(target, grant.name) && !receive(broker, brokerInbox));
        CHECK(!hello(target, grant.second) && !receive(rx, inbox));
        CHECK(!broker.trap(M_task_name_for_pid, {broker.task, same.pid, 512}));
        oldName = broker.guest.words[128];
        CHECK(!broker.sendName(oldName, 19) && !receive(rx, inbox));
        oldPeer = rx.guest.words[7];
        CHECK(!rx.trap(M_pid_for_task, {oldPeer, 516}) && rx.guest.words[129] == same.pid);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!broker.ports.peerImage(same.token()).empty()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(broker.trap(M_pid_for_task, {oldName, 516}) == 4 && rx.trap(M_pid_for_task, {oldPeer, 516}) == 4);
    auto grant = supervisor.copyBootstrap(first, same, second);
    SessionIpc replacement;
    CHECK(grant.name && grant.second && replacement.bootChild(grant) && replacement.publishImage(same.version, {9}));
    CHECK(replacement.call(SessionIpc::pid) != oldTask);
    // WSM has dequeued both messages, but neither guest accepted the audit.
    CHECK(!hello(replacement, grant.name) && receive(broker, brokerInbox, 24) == MACH_RCV_TOO_LARGE);
    CHECK(!hello(replacement, grant.second) && receive(rx, inbox, 24) == MACH_RCV_TOO_LARGE);
    CHECK(broker.trap(M_task_name_for_pid, {broker.task, same.pid, 512}) == 5 && !broker.guest.words[128]);
    CHECK(broker.sendName(oldName, 19) == MACH_SEND_INVALID_RIGHT && rx.trap(M_pid_for_task, {oldPeer, 516}) == 4);
    CHECK(!hello(replacement, grant.name) && !receive(broker, brokerInbox));
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, same.pid, 512}));
    const auto name = broker.guest.words[128];
    CHECK(name && name != oldName && !broker.sendName(name, 19) && !receive(rx, inbox));
    CHECK(rx.guest.words[7] == UINT32_MAX);
    CHECK(!hello(replacement, grant.second) && !receive(rx, inbox));
    CHECK(!broker.sendName(name, 19) && !receive(rx, inbox));
    const auto peer = rx.guest.words[7];
    CHECK(peer != oldPeer && !rx.trap(M_pid_for_task, {peer, 516}) && rx.guest.words[129] == same.pid);
    CHECK(broker.trap(M_pid_for_task, {oldName, 516}) == 4 && broker.sendName(oldName, 19) == MACH_SEND_INVALID_RIGHT);
    CHECK(rx.trap(M_pid_for_task, {oldPeer, 516}) == 4);
    return 0;
}

template<class Service>
static int bootBrokeredTaskNames() {
    using namespace idroid::ipc;
    using iuwp::SessionIpc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    const auto first = supervisor.call(SessionIpc::allocate), second = supervisor.call(SessionIpc::allocate);
    for (auto name : {service, first, second}) CHECK(name && !supervisor.call(SessionIpc::insert, name));
    const iuwp::BootAudit root{10, 0, 0, 22}, mobile{16, 501, 501, 17}, subject{31, 501, 501, 51};
    auto targetGrant = supervisor.copyBootstrap(first, subject, second);
    SessionIpc target;
    CHECK(targetGrant.name && targetGrant.second && target.bootChild(targetGrant));
    CHECK(target.publishImage(subject.version, {7, 8, 9}));
    auto receive = [](Service& s, uint32_t name, uint32_t capacity = sizeof(Guest::words)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        s.ports.fireTimers();
        return s.trap(M_mach_msg_trap, {0, 0x03000102, 0, capacity, name});
    };
    // Each service gets its own receive right and a send right to the other.
    // The subject independently holds a send right to both services.
    auto start = [&](Service& s, iuwp::BootAudit audit, uint32_t incoming, uint32_t outgoing, uint32_t& inbox) {
        auto grant = supervisor.copyBootstrap(service, audit);
        CHECK(!s.start(grant, audit));
        const uint32_t request[]{0x1513, 24, s.dest, s.reply, 0, 42};
        std::vector<uint8_t> wire(512), aux;
        CHECK(!s.send(request) && !supervisor.poll(service, wire, aux));
        uint32_t once;
        std::memcpy(&once, wire.data() + 8, 4);
        const uint32_t reply[]{0x80000012, 52, once, 0, 0, 43, 2, incoming, 0, 16 << 16, outgoing, 0, 19 << 16};
        wire.resize(sizeof reply);
        std::memcpy(wire.data(), reply, sizeof reply);
        aux.clear();
        CHECK(once && !supervisor.send(wire, aux, 0) && !receive(s, s.reply));
        inbox = s.guest.words[7];
        s.dest = s.guest.words[10];
        CHECK(s.ports.canReceive(inbox) && s.dest && !s.ports.canReceive(s.dest));
        return 0;
    };
    auto observe = [&](Service& s, uint32_t inbox, uint32_t dest) {
        const uint32_t hello[]{19, 24, dest, 0, 0, 44};
        std::vector<uint8_t> wire(sizeof hello), aux;
        std::memcpy(wire.data(), hello, sizeof hello);
        return !target.send(wire, aux, 0) && !receive(s, inbox) && s.guest.words[5] == 44 &&
               !s.ports.peerImage(subject.token()).empty();
    };
    Service broker(root.pid), rx(mobile.pid);
    uint32_t brokerInbox, inbox;
    CHECK(!start(broker, root, first, second, brokerInbox) && !start(rx, mobile, second, first, inbox));
    CHECK(observe(broker, brokerInbox, targetGrant.name));
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, subject.pid, 512}));
    auto name = broker.guest.words[128];
    CHECK(name && broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT);
    broker.ports.enableTaskNameBroker();
    CHECK(broker.sendName(name, 17) == MACH_SEND_INVALID_RIGHT);
    CHECK(portRefs(broker.ports, broker.guest, broker.task, broker.reply, name, 0, 1));
    auto& msg = rx.guest.words;
    // A broker's message cannot establish the recipient's observation.
    CHECK(!broker.sendName(name, 19) && !receive(rx, inbox) && msg[7] == UINT32_MAX);
    CHECK(!rx.ports.observedIdentity(subject.pid) && rx.ports.peerImage(subject.token()).empty());
    CHECK(!rx.ports.canWatchPeerExit(subject.pid));
    CHECK(observe(rx, inbox, targetGrant.second));
    CHECK(rx.ports.canWatchPeerExit(subject.pid));
    CHECK(!broker.sendName(name, 19) && receive(rx, inbox, 24) == MACH_RCV_TOO_LARGE);
    const uint32_t failure[]{0x80000013, 56, broker.dest, 0, 0, 107, 2,
                             name, 0, 19 << 16, 2048, 0, 0x01000100, 4};
    CHECK(!broker.send(failure) && receive(rx, inbox) && msg[5] == 107 && msg[7] == UINT32_MAX);
    // The XPC reply carries the broker's audit trailer and the subject's
    // read-only task name. The right is installed only after full copyout.
    const uint32_t lookup[]{0x1513, 24, rx.dest, rx.reply, 0, 0x40000000};
    CHECK(!rx.send(lookup) && !receive(broker, brokerInbox));
    const auto once = broker.guest.words[2];
    const uint32_t response[]{0x80000012, 44, once, 0, 0, 0x20000000, 1, name, 0, 19 << 16, 0xfeedbeef};
    CHECK(once && !broker.send(response) && !receive(rx, rx.reply));
    const auto peer = msg[7];
    CHECK(peer && peer != UINT32_MAX && msg[1] == sizeof response && msg[5] == 0x20000000 &&
          msg[9] == (17u << 16) && msg[10] == 0xfeedbeef && msg[12] == 52 &&
          !std::memcmp(msg + 16, root.token().data(), sizeof root.token()));
    CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, peer, 0, 1));
    CHECK(!rx.trap(M_pid_for_task, {peer, 516}) && msg[129] == subject.pid);
    const uint32_t info[]{0x1513, 40, peer, rx.reply, 0, MIG_task_info_from_user, 0, 1, 15, 8};
    std::memcpy(msg, info, sizeof info);
    CHECK(!rx.trap(M_mach_msg_trap, {0, 3, sizeof info, sizeof msg, rx.reply}) && !msg[8] && msg[9] == 8 &&
          !std::memcmp(msg + 10, subject.token().data(), sizeof subject.token()));
    CHECK(portRefs(rx.ports, rx.guest, peer, rx.reply, inbox, 1, 0, -303));
    rx.ports.enableTaskNameBroker();
    CHECK(!rx.ports.canQueryTaskNames());
    CHECK(rx.trap(M_task_name_for_pid, {rx.task, subject.pid, 512}) == 5 && !msg[128]);
    CHECK(rx.sendName(peer, 19) == MACH_SEND_INVALID_RIGHT && rx.sendName(peer, 17) == MACH_SEND_INVALID_RIGHT);
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, peer}));
    CHECK(rx.trap(M_pid_for_task, {peer, 516}) == 4);
    CHECK(!broker.sendName(name, 19) && !receive(rx, inbox));
    const auto current = msg[7];
    CHECK(!rx.trap(M_pid_for_task, {current, 516}) && msg[129] == subject.pid);
    CHECK(!broker.sendName(name, 19) && SessionIpc::bootExec(targetGrant, subject.version + 1));
    CHECK(!receive(rx, inbox) && msg[7] == UINT32_MAX);
    CHECK(rx.trap(M_pid_for_task, {current, 516}) == 4 && broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT);
    CHECK(!bootReusedTaskNames(supervisor, first, second, broker, brokerInbox, rx, inbox, receive));
    std::puts("Brokered task names require independent live peer audits");
    return 0;
}

template<class Service>
static int bootForegroundTaskNames() {
    using namespace idroid::ipc;
    using iuwp::SessionIpc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    const auto mailbox = supervisor.call(SessionIpc::allocate);
    for (auto name : {service, mailbox}) CHECK(name && !supervisor.call(SessionIpc::insert, name));

    // Only the first service image after launchd's root proxy can be a
    // foreground broker. An ordinary root sibling can still observe senders.
    const iuwp::BootAudit proxy{10, 0, 0, 21}, root{10, 0, 0, 22}, sibling{12, 0, 0, 23};
    auto brokerGrant = supervisor.copyBootstrap(service, proxy, 0, true);
    {
        SessionIpc initial;
        CHECK(brokerGrant.name && initial.bootChild(brokerGrant));
        CHECK(!initial.enableTaskNameBroker());
    }
    CHECK(SessionIpc::bootExec(brokerGrant, root.version));
    auto ordinaryGrant = supervisor.copyBootstrap(service, sibling);
    Service broker(root.pid), ordinary(sibling.pid);
    CHECK(!broker.start(brokerGrant, root) && !ordinary.start(ordinaryGrant, sibling));
    CHECK(!broker.ports.canInspectPeerPaths() && !ordinary.ports.canInspectPeerPaths());
    broker.ports.enableTaskNameBroker();
    ordinary.ports.enableTaskNameBroker();
    CHECK(broker.ports.canInspectPeerPaths() && !ordinary.ports.canInspectPeerPaths());
    broker.ports.kernel.gid = 501;
    CHECK(!broker.ports.canInspectPeerPaths());
    broker.ports.kernel.gid = 0;
    auto lookup = [](Service& caller, uint32_t pid) {
        return caller.trap(M_task_name_for_pid, {caller.task, pid, 512});
    };
    auto& msg = broker.guest.words;
    auto info = [&](uint32_t name, uint32_t flavor, uint32_t error) {
        const uint32_t request[]{0x1513, 40, name, broker.reply, 0, MIG_task_info_from_user, 0, 1, flavor, 8};
        std::memcpy(msg, request, sizeof request);
        return !broker.trap(M_mach_msg_trap, {0, 3, sizeof request, sizeof msg, broker.reply}) && msg[8] == error;
    };
    // launchd has started a mobile extension, but it has never sent an IPC.
    // Reproduce the RBS lookup before the worker publishes its own image.
    {
        const iuwp::BootAudit ext{324, 501, 501, 598};
        auto grant = supervisor.copyBootstrap(service, ext);
        CHECK(grant.name && supervisor.bindFileWorker(ext, GetCurrentProcess()));
        CHECK(lookup(broker, ext.pid) == 5 && !msg[128]);
        const std::vector<uint8_t> seed{9, 7}, published{5, 3};
        CHECK(supervisor.seedLaunchImage(ext, seed));
        CHECK(!lookup(broker, ext.pid));
        const auto handle = msg[128];
        const auto token = ext.token();
        CHECK(handle && info(handle, 15, 0) && !std::memcmp(msg + 10, token.data(), sizeof token));
        CHECK(info(handle, 17, 4) && broker.ports.processImage(token) == seed);
        CHECK(!broker.ports.observedIdentity(ext.pid) && broker.ports.peerImage(token).empty());
        CHECK(!broker.ports.canManageSibling(ext.pid) && !broker.ports.canWatchPeerExit(ext.pid));
        CHECK(broker.sendName(handle, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(lookup(ordinary, ext.pid) == 5 && ordinary.ports.processImage(token).empty());
        SessionIpc child;
        CHECK(child.bootChild(grant) && child.publishImage(ext.version, published));
        CHECK(broker.ports.processImage(token) == published && !lookup(broker, ext.pid) && msg[128] == handle);
        auto wrong = token;
        ++wrong[2];
        CHECK(broker.ports.processImage(wrong).empty());
        CHECK(SessionIpc::bootExec(grant, ext.version + 1) && child.publishImage(ext.version + 1, published));
        CHECK(info(handle, 15, 4) && lookup(broker, ext.pid) == 5 && broker.ports.processImage(token).empty());
    }
    {
        // A widget uses a root xpcproxy, drops both IDs and commits NOTE_EXEC.
        const iuwp::BootAudit proxyAudit{136, 0, 0, 247}, widget{136, 501, 501, 248};
        auto grant = supervisor.copyBootstrap(service, proxyAudit, 0, true);
        CHECK(grant.name && supervisor.bindFileWorker(proxyAudit, GetCurrentProcess()));
        SessionIpc child;
        CHECK(child.bootChild(grant) && child.dropProxyIds(0, 501) && child.dropProxyIds(501, 501));
        CHECK(lookup(broker, widget.pid) == 5 && SessionIpc::bootExec(grant, widget.version));
        CHECK(SessionIpc::publishExecImage(grant, widget.version, {4, 5, 6}));
        CHECK(!lookup(broker, widget.pid));
        const auto name = msg[128];
        CHECK(name && info(name, 15, 0) && !std::memcmp(msg + 10, widget.token().data(), sizeof widget.token()));
        CHECK(!broker.ports.canManageSibling(widget.pid) && !broker.ports.observedIdentity(widget.pid));
        CHECK(SessionIpc::bootExec(grant, widget.version + 1) && info(name, 15, 4));
    }
    const iuwp::BootAudit subject{38, 501, 501, 61};
    const auto token = subject.token();
    auto targetGrant = supervisor.copyBootstrap(mailbox, subject);
    SessionIpc target;
    CHECK(targetGrant.name && target.bootChild(targetGrant));
    CHECK(lookup(broker, subject.pid) == 5 && !msg[128]);
    CHECK(supervisor.markForeground(subject));
    CHECK(lookup(ordinary, subject.pid) == 5 && !ordinary.guest.words[128]);
    CHECK(!lookup(broker, subject.pid));
    const auto name = msg[128];
    CHECK(name && name != broker.task && !broker.trap(M_pid_for_task, {name, 516}) && msg[129] == subject.pid);
    CHECK(info(name, 15, 0) && msg[9] == 8 && !std::memcmp(msg + 10, token.data(), sizeof token));
    CHECK(info(name, 17, 4));

    const std::vector<uint8_t> image{1, 2, 3};
    // Before image publication, the task audit alone cannot supply peerImage.
    // Once published, the verified TaskNameBroker may read peerImage for a live
    // foreground sibling pre-IPC (for csops_audittoken), while ordinary siblings
    // still cannot and direct observation / task-name forwarding still require IPC.
    auto unobserved = [&](bool published) {
        auto wrongVersion = subject;
        wrongVersion.version += 1;
        bool brokerImageOk = published ? (broker.ports.peerImage(token) == image) : broker.ports.peerImage(token).empty();
        return !broker.ports.observedIdentity(subject.pid) && brokerImageOk &&
               broker.ports.peerImage(wrongVersion.token()).empty() && ordinary.ports.peerImage(token).empty() &&
               broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT;
    };
    Service app(subject.pid);
    CHECK(unobserved(false) && !app.start(targetGrant, subject) && unobserved(true));
    CHECK(lookup(ordinary, subject.pid) == 5 && !ordinary.guest.words[128]);

    // Give the broker the receive right to the application's mailbox.
    const uint32_t request[]{0x1513, 24, broker.dest, broker.reply, 0, 42};
    std::vector<uint8_t> wire(512), aux;
    CHECK(!broker.send(request) && !supervisor.poll(service, wire, aux));
    uint32_t once;
    std::memcpy(&once, wire.data() + 8, 4);
    auto send = [&](SessionIpc& from, const auto& packet) {
        wire.resize(sizeof packet);
        std::memcpy(wire.data(), packet, sizeof packet);
        aux.clear();
        return from.send(wire, aux, 0);
    };
    auto receive = [&](uint32_t port) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        broker.ports.fireTimers();
        return broker.trap(M_mach_msg_trap, {0, 0x03000102, 0, sizeof msg, port});
    };
    const uint32_t transfer[]{0x80000012, 40, once, 0, 0, 43, 1, mailbox, 0, 16 << 16};
    CHECK(once && !send(supervisor, transfer) && !receive(broker.reply));
    const auto inbox = msg[7];
    CHECK(inbox && broker.ports.canReceive(inbox));

    // The explicit sender name is copied out before the following OOL
    // mapping fails. The separate launch grant must still answer queries.
    CHECK(!app.trap(M_task_name_for_pid, {app.task, subject.pid, 512}));
    const auto self = app.guest.words[128];
    const uint32_t partial[]{0x80000013, 56, app.dest, 0, 0, 107, 2,
                             self, 0, 19 << 16, 2048, 0, 0x01000100, 4};
    constexpr uint32_t vmError = 0x1000400c | 0x1000; // MACH_RCV_BODY_ERROR | MACH_MSG_VM_SPACE
    CHECK(self && !broker.guest.sessionLimit && !app.send(partial) && receive(inbox) == vmError);
    CHECK(msg[5] == 107 && msg[7] == name && msg[9] == (17u << 16) && !msg[10] && !msg[11] && !msg[13]);
    CHECK(!broker.trap(M_pid_for_task, {name, 516}) && msg[129] == subject.pid);
    CHECK(info(name, 15, 0) && msg[9] == 8 && !std::memcmp(msg + 10, token.data(), sizeof token));
    CHECK(unobserved(true));

    const uint32_t hello[]{19, 24, targetGrant.name, 0, 0, 44};
    CHECK(!send(target, hello) && unobserved(true));
    CHECK(!receive(inbox) && msg[5] == 44);
    auto observed = broker.ports.observedIdentity(subject.pid);
    CHECK(observed && observed->token() == token && broker.ports.peerImage(token) == image);
    CHECK(!lookup(broker, subject.pid) && msg[128] == name && !broker.sendName(name, 19));
    CHECK(SessionIpc::bootExec(targetGrant, subject.version + 1));
    CHECK(target.publishImage(subject.version + 1, image));
    CHECK(lookup(broker, subject.pid) == 5 && !msg[128] && broker.ports.peerImage(token).empty());
    CHECK(info(name, 15, 4) && broker.trap(M_pid_for_task, {name, 516}) == 4);
    CHECK(broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT);

    // A separate app exits without ever sending a direct message.
    const iuwp::BootAudit exiting{40, 501, 501, 64};
    uint32_t old;
    {
        auto grant = supervisor.copyBootstrap(service, exiting);
        SessionIpc child;
        CHECK(grant.name && child.bootChild(grant) && supervisor.markForeground(exiting));
        CHECK(child.publishImage(exiting.version, image) && !lookup(broker, exiting.pid));
        old = msg[128];
        CHECK(old && !broker.trap(M_pid_for_task, {old, 516}) && msg[129] == exiting.pid);
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!broker.trap(M_pid_for_task, {old, 516})) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(info(old, 15, 4) && broker.trap(M_pid_for_task, {old, 516}) == 4);
    CHECK(lookup(broker, exiting.pid) == 5 && !msg[128]);
    std::puts("Foreground task names allow audit queries before the first direct message");
    return 0;
}

template<class Service>
static int bootForegroundTaskReplies() {
    using namespace idroid::ipc;
    using iuwp::SessionIpc;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    const auto first = supervisor.call(SessionIpc::allocate), second = supervisor.call(SessionIpc::allocate);
    for (auto name : {service, first, second}) CHECK(name && !supervisor.call(SessionIpc::insert, name));
    const iuwp::BootAudit proxy{10, 0, 0, 21}, root{10, 0, 0, 22};
    const iuwp::BootAudit requester{16, 501, 501, 17}, subject{38, 501, 501, 61};
    auto brokerGrant = supervisor.copyBootstrap(service, proxy, 0, true);
    {
        SessionIpc initial;
        CHECK(brokerGrant.name && initial.bootChild(brokerGrant) && SessionIpc::bootExec(brokerGrant, root.version));
    }
    auto rxGrant = supervisor.copyBootstrap(service, requester);
    auto grant = supervisor.copyBootstrap(second, subject);
    SessionIpc target;
    CHECK(grant.name && target.bootChild(grant) && supervisor.markForeground(subject));
    CHECK(target.publishImage(subject.version, {7, 8, 9}));
    Service broker(root.pid), rx(requester.pid);
    CHECK(!broker.start(brokerGrant, root) && !rx.start(rxGrant, requester));
    broker.ports.enableTaskNameBroker();
    auto receive = [](Service& s, uint32_t port) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        s.ports.fireTimers();
        return s.trap(M_mach_msg_trap, {0, 0x03000102, 0, sizeof(Guest::words), port});
    };
    // The target has a direct route to the requester only. The broker's
    // authority for this task comes solely from launchd's foreground grant.
    auto connect = [&](Service& s, uint32_t incoming, uint32_t outgoing, uint32_t& inbox) {
        const uint32_t request[]{0x1513, 24, s.dest, s.reply, 0, 42};
        std::vector<uint8_t> wire(512), aux;
        CHECK(!s.send(request) && !supervisor.poll(service, wire, aux));
        uint32_t once;
        std::memcpy(&once, wire.data() + 8, 4);
        const uint32_t reply[]{0x80000012, 52, once, 0, 0, 43, 2, incoming, 0, 16 << 16, outgoing, 0, 19 << 16};
        wire.resize(sizeof reply);
        std::memcpy(wire.data(), reply, sizeof reply);
        aux.clear();
        CHECK(once && !supervisor.send(wire, aux, 0) && !receive(s, s.reply));
        inbox = s.guest.words[7];
        s.dest = s.guest.words[10];
        CHECK(s.ports.canReceive(inbox) && s.dest && !s.ports.canReceive(s.dest));
        return 0;
    };
    uint32_t brokerInbox, inbox;
    CHECK(!connect(broker, first, second, brokerInbox) && !connect(rx, second, first, inbox));
    auto& request = broker.guest.words;
    auto& reply = rx.guest.words;
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, subject.pid, 512}));
    const auto name = request[128];
    CHECK(name && broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT);
    auto ask = [&] {
        const uint32_t lookup[]{0x1513, 24, rx.dest, rx.reply, 0, 0x40000000};
        return !rx.send(lookup) && !receive(broker, brokerInbox) && request[2] && request[5] == 0x40000000;
    };
    auto sendAnswer = [&](uint32_t once, uint32_t targetName, uint32_t disposition) {
        const uint32_t response[]{0x80000012, 44, once, 0, 0, 0x20000000, 1,
                                  targetName, 0, disposition << 16, 0xfeedbeef};
        return broker.send(response);
    };
    auto answer = [&](uint32_t once, uint32_t disposition = 19) { return sendAnswer(once, name, disposition); };
    // An ordinary requester gets a dead name without its own observation.
    CHECK(ask() && !answer(request[2]) && !receive(rx, rx.reply) && reply[7] == UINT32_MAX);
    CHECK(!rx.ports.observedIdentity(subject.pid) && rx.ports.peerImage(subject.token()).empty());

    // Round 242: SpringBoard has heard directly from a background launch,
    // but RunningBoard has only its launch identity. Match the 192-byte
    // request and 332-byte reply carrying one task-name COPY_SEND.
    const iuwp::BootAudit background{130, 501, 501, 235};
    auto bgGrant = supervisor.copyBootstrap(second, background);
    SessionIpc bg;
    CHECK(bgGrant.name && supervisor.bindFileWorker(background, GetCurrentProcess()) &&
          bg.bootChild(bgGrant) && bg.publishImage(background.version, {4, 5}));
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, background.pid, 512}));
    const auto bgName = request[128];
    CHECK(bgName && !broker.ports.observedIdentity(background.pid) && !broker.ports.canManageSibling(background.pid));
    CHECK(broker.sendName(bgName, 19) == MACH_SEND_INVALID_RIGHT);
    auto askBackground = [&] {
        const uint32_t lookup[48]{0x1513, 192, rx.dest, rx.reply, 0, 0x40000000};
        return !rx.send(lookup) && !receive(broker, brokerInbox) && request[2] && request[1] == 192;
    };
    auto replyBackground = [&](uint32_t once) {
        const uint32_t response[83]{0x80000012, 332, once, 0, 0, 0x20000000, 1, bgName, 0, 19u << 16};
        return broker.send(response);
    };
    const uint32_t direct[]{19, 24, bgGrant.name, 0, 0, 45};
    std::vector<uint8_t> greeting(sizeof direct), empty;
    std::memcpy(greeting.data(), direct, sizeof direct);
    CHECK(!bg.send(greeting, empty, 0) && !receive(rx, inbox) && reply[5] == 45);
    CHECK(rx.ports.observedIdentity(background.pid) && !broker.ports.observedIdentity(background.pid));
    // Even an independent observation does not designate the receiver.
    CHECK(askBackground());
    CHECK(!replyBackground(request[2]));
    CHECK(!receive(rx, rx.reply) && reply[7] == UINT32_MAX);

    // The designated receiver may inspect a broker's reply before the
    // app sends anything. This does not authorize another lookup or send.
    rx.ports.enableForegroundReceiver();
    auto query = [&](uint32_t local, uint32_t flavor, uint32_t error) {
        const uint32_t info[]{0x1513, 40, local, rx.reply, 0, MIG_task_info_from_user, 0, 1, flavor, 8};
        return !rx.send(info) && !receive(rx, rx.reply) && reply[8] == error;
    };
    // Designation alone is insufficient without a direct message from
    // this task generation. Launch metadata must not create a peer.
    const iuwp::BootAudit unseen{131, 501, 501, 236};
    auto unseenGrant = supervisor.copyBootstrap(service, unseen);
    SessionIpc silent;
    CHECK(unseenGrant.name && supervisor.bindFileWorker(unseen, GetCurrentProcess()) &&
          silent.bootChild(unseenGrant) && silent.publishImage(unseen.version, {6, 7}));
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, unseen.pid, 512}));
    const auto unseenName = request[128];
    CHECK(ask() && !sendAnswer(request[2], unseenName, 19) && !receive(rx, rx.reply));
    CHECK(reply[7] == UINT32_MAX && !rx.ports.observedIdentity(unseen.pid) && rx.ports.peerImage(unseen.token()).empty());
    CHECK(askBackground());
    const auto bgOnce = request[2];
    CHECK(sendAnswer(bgOnce, bgName, 17) == MACH_SEND_INVALID_RIGHT);
    CHECK(!replyBackground(bgOnce) && !receive(rx, rx.reply) && reply[1] == 332 && reply[9] == (17u << 16));
    const auto bgLocal = reply[7];
    CHECK(bgLocal && bgLocal != UINT32_MAX && replyBackground(bgOnce));
    CHECK(!rx.trap(M_pid_for_task, {bgLocal, 516}) && reply[129] == background.pid);
    CHECK(query(bgLocal, 15, 0) && !std::memcmp(reply + 10, background.token().data(), sizeof background.token()));
    CHECK(query(bgLocal, 17, 4) && rx.sendName(bgLocal, 19) == MACH_SEND_INVALID_RIGHT);
    CHECK(!broker.ports.canManageSibling(background.pid) && !broker.ports.observedIdentity(background.pid));
    CHECK(askBackground());
    CHECK(SessionIpc::bootExec(bgGrant, 237));
    CHECK(replyBackground(request[2]) == MACH_SEND_INVALID_RIGHT);
    CHECK(query(bgLocal, 15, 4));
    auto earlyReply = [&](uint32_t remote, iuwp::BootAudit app, uint32_t& local) {
        CHECK(ask() && !sendAnswer(request[2], remote, 19) && !receive(rx, rx.reply));
        local = reply[7];
        CHECK(local && local != UINT32_MAX && reply[9] == (17u << 16) &&
              !std::memcmp(reply + 16, root.token().data(), sizeof root.token()));
        CHECK(!rx.trap(M_pid_for_task, {local, 516}) && reply[129] == app.pid);
        CHECK(query(local, 15, 0) && reply[9] == 8 && !std::memcmp(reply + 10, app.token().data(), sizeof app.token()));
        CHECK(query(local, 17, 4));
        CHECK(!rx.ports.observedIdentity(app.pid) && rx.ports.peerImage(app.token()).empty());
        CHECK(!rx.ports.canQueryTaskNames() && rx.trap(M_task_name_for_pid, {rx.task, app.pid, 512}) == 5 &&
              !reply[128]);
        CHECK(rx.sendName(local, 19) == MACH_SEND_INVALID_RIGHT && rx.sendName(local, 17) == MACH_SEND_INVALID_RIGHT);
        return 0;
    };
    uint32_t early, stale;
    CHECK(!earlyReply(name, subject, early));
    const iuwp::BootAudit other{40, 501, 501, 64};
    auto otherGrant = supervisor.copyBootstrap(service, other);
    SessionIpc otherApp;
    CHECK(otherGrant.name && otherApp.bootChild(otherGrant) && supervisor.markForeground(other));
    CHECK(otherApp.publishImage(other.version, {7, 8, 9}));
    CHECK(!broker.trap(M_task_name_for_pid, {broker.task, other.pid, 512}));
    CHECK(!earlyReply(request[128], other, stale) && stale != early);
    CHECK(SessionIpc::bootExec(otherGrant, other.version + 1) && otherApp.publishImage(other.version + 1, {7, 8, 9}));
    CHECK(rx.trap(M_pid_for_task, {stale, 516}) == 4 && query(stale, 15, 4));
    CHECK(!rx.trap(M_pid_for_task, {early, 516}) && reply[129] == subject.pid);

    const uint32_t hello[]{19, 24, grant.name, 0, 0, 44};
    std::vector<uint8_t> wire(sizeof hello), aux;
    std::memcpy(wire.data(), hello, sizeof hello);
    CHECK(!target.send(wire, aux, 0) && !receive(rx, inbox) && reply[5] == 44);
    CHECK(!rx.ports.peerImage(subject.token()).empty() && ask());
    const auto once = request[2];
    CHECK(answer(once, 17) == MACH_SEND_INVALID_RIGHT && !answer(once) && !receive(rx, rx.reply));
    const auto peer = reply[7];
    CHECK(peer && peer != UINT32_MAX && reply[5] == 0x20000000 && reply[9] == (17u << 16) &&
          reply[10] == 0xfeedbeef && !std::memcmp(reply + 16, root.token().data(), sizeof root.token()));
    CHECK(answer(once) && !rx.trap(M_pid_for_task, {peer, 516}) && reply[129] == subject.pid);
    const uint32_t info[]{0x1513, 40, peer, rx.reply, 0, MIG_task_info_from_user, 0, 1, 15, 8};
    CHECK(!rx.send(info) && !receive(rx, rx.reply) && !reply[8] && reply[9] == 8 &&
          !std::memcmp(reply + 10, subject.token().data(), sizeof subject.token()));
    const std::vector<uint8_t> targetImage{7, 8, 9};
    CHECK(!broker.ports.observedIdentity(subject.pid) && broker.ports.peerImage(subject.token()) == targetImage);
    CHECK(broker.sendName(name, 19) == MACH_SEND_INVALID_RIGHT);

    // A SEND_ONCE descriptor is not the request header's own reply right.
    const auto callback = rx.trap(M_mach_reply_port);
    const uint32_t extract[]{0x1513, 40, rx.task, rx.reply, 0, MIG_mach_port_extract_right, 0, 1, callback, 21};
    CHECK(callback && !rx.send(extract) && !receive(rx, rx.reply) && reply[7] && reply[9] == (18u << 16));
    const uint32_t descriptor[]{0x80000013, 40, rx.dest, 0, 0, 101, 1, reply[7], 0, 18u << 16};
    CHECK(!rx.send(descriptor) && !receive(broker, brokerInbox) && request[7] && request[9] == (18u << 16));
    CHECK(answer(request[7]) == MACH_SEND_INVALID_RIGHT);

    // Even a known requester cannot authorize a reply via a partial copyout.
    const uint32_t partial[]{0x80001513, 44, rx.dest, rx.reply, 0, 102, 1, 2048, 0, 0x01000100, 4};
    constexpr uint32_t vmError = 0x1000400c | 0x1000;
    CHECK(!rx.send(partial) && receive(broker, brokerInbox) == vmError && request[2]);
    CHECK(answer(request[2]) == MACH_SEND_INVALID_RIGHT);
    CHECK(ask() && SessionIpc::bootExec(rxGrant, requester.version + 1));
    CHECK(answer(request[2]) == MACH_SEND_INVALID_RIGHT);
    std::puts("Foreground names travel only on live requesters' one-shot replies");
    return 0;
}

static int bootExplicitTaskNames() {
    using namespace idroid::ipc;
    using iuwp::SessionIpc;
    struct Service {
        iuwp::Ports ports;
        Guest guest;
        uint32_t task, reply, dest;

        explicit Service(uint32_t pid) : ports(pid) {}
        uint32_t trap(int number, iuwp::Args args = {}) { return ports.trap(guest, number, args); }
        int start(iuwp::BootstrapEndpoint& grant, iuwp::BootAudit audit) {
            CHECK(grant.name);
            ports.adoptChildBootstrap(grant, false);
            ports.kernel.uid = audit.uid;
            ports.kernel.gid = audit.gid;
            ports.kernel.auditVersion = audit.version;
            ports.publishServiceImage({1, 2, 3});
            CHECK(ports.canQueryTaskNames() == (audit.uid == 0));
            task = trap(M_task_self_trap);
            reply = trap(M_mach_reply_port);
            const uint32_t get[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
            std::memcpy(guest.words, get, sizeof get);
            CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof get, sizeof guest.words, reply}));
            dest = guest.words[7];
            CHECK(dest && dest == ports.kernel.bootstrapPort);
            return 0;
        }
        uint32_t send(std::span<const uint32_t> packet) {
            std::memcpy(guest.words, packet.data(), packet.size_bytes());
            return trap(M_mach_msg_trap, {0, 0x11, packet.size_bytes()});
        }
        uint32_t createBank(uint32_t previous = 0) {
            const uint32_t recipe[]{3, 610, previous, 0};
            std::memcpy(guest.words + 192, recipe, sizeof recipe);
            return trap(M_host_create_mach_voucher_trap, {trap(M_host_self_trap), 768, sizeof recipe, 788});
        }
        uint32_t sendName(uint32_t name, uint32_t disposition) {
            const uint32_t packet[]{0x80000013, 40, dest, 0, 0, 101, 1, name, 0, disposition << 16};
            return send(packet);
        }
    };
    CHECK(!bootBrokeredTaskNames<Service>());
    CHECK(!bootForegroundTaskNames<Service>());
    CHECK(!bootForegroundTaskReplies<Service>());
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    const auto service = supervisor.call(SessionIpc::allocate);
    const auto mailbox = supervisor.call(SessionIpc::allocate);
    CHECK(service && mailbox && !supervisor.call(SessionIpc::insert, service));
    CHECK(!supervisor.call(SessionIpc::insert, mailbox));
    const iuwp::BootAudit receiver{12, 501, 501, 2}, sender{21, 501, 501, 3};
    auto grant = supervisor.copyBootstrap(service, receiver);
    if (supervisor.supportsTempFiles()) {
        auto stale = receiver;
        ++stale.version;
        CHECK(!supervisor.bindFileWorker(stale, GetCurrentProcess()));
        CHECK(supervisor.bindFileWorker(receiver, GetCurrentProcess()));
        CHECK(!supervisor.bindFileWorker(receiver, GetCurrentProcess()));
    }
    Service rx(receiver.pid);
    CHECK(!rx.start(grant, receiver));
    rx.ports.enableIdleBootPolling();
    auto& msg = rx.guest.words;
    auto receive = [&](uint32_t name, uint32_t capacity = sizeof(Guest::words), uint32_t options = 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        rx.ports.fireTimers();
        return rx.trap(M_mach_msg_trap, {0, 0x03000102 | options, 0, capacity, name});
    };
    const auto token = sender.token();
    uint32_t peer, bank = 0;
    auto queryBank = [&](uint32_t command, uint32_t key = 3, uint32_t id = MIG_mach_voucher_attr_command) {
        const uint32_t request[]{0x1513, 48, bank, rx.reply, 0, id, 0, 1, key, command, 0, 4};
        std::memcpy(msg, request, sizeof request);
        return rx.trap(M_mach_msg_trap, {0, 3, sizeof request, sizeof msg, rx.reply});
    };
    auto query = [&](uint32_t flavor) {
        const uint32_t info[]{0x1513, 40, peer, rx.reply, 0, MIG_task_info_from_user, 0, 1, flavor, 8};
        std::memcpy(msg, info, sizeof info);
        return rx.trap(M_mach_msg_trap, {0, 3, sizeof info, sizeof msg, rx.reply});
    };
    {
        auto child = supervisor.copyBootstrap(mailbox, sender);
        if (supervisor.supportsTempFiles()) CHECK(supervisor.bindFileWorker(sender, GetCurrentProcess()));
        Service tx(sender.pid);
        CHECK(!tx.start(child, sender));
        // Grant send rights before handing the receive right to the observer.
        const iuwp::BootAudit denied[]{{22, 502, 501, 5}, {23, 501, 20, 6}, {24, 501, 501, 7}};
        iuwp::BootstrapEndpoint grants[std::size(denied)];
        for (size_t i = 0; i < std::size(denied); ++i) grants[i] = supervisor.copyBootstrap(mailbox, denied[i]);
        // PID 1 hands the receive right to rx. The sibling tx already holds a send right.
        const uint32_t request[]{0x1513, 24, rx.dest, rx.reply, 0, 42};
        CHECK(!rx.send(request));
        std::vector<uint8_t> wire(512), aux;
        CHECK(!supervisor.poll(service, wire, aux));
        uint32_t once;
        std::memcpy(&once, wire.data() + 8, 4);
        const uint32_t transfer[]{0x80000012, 40, once, 0, 0, 43, 1, mailbox, 0, 16 << 16};
        wire.resize(sizeof transfer);
        std::memcpy(wire.data(), transfer, sizeof transfer);
        aux.clear();
        CHECK(once && !supervisor.send(wire, aux, 0) && !receive(rx.reply) && msg[5] == 43);
        const auto inbox = msg[7];
        CHECK(inbox && rx.ports.canReceive(inbox));

        // A real delivery still requires both matching credentials and a published image.
        // The PID in the body must not establish an observation of the other live sibling.
        for (size_t i = 0; i < std::size(denied); ++i) {
            const auto& audit = denied[i];
            SessionIpc other;
            CHECK(grants[i].name && other.bootChild(grants[i]));
            const bool publish = audit.uid != receiver.uid || audit.gid != receiver.gid;
            if (publish) CHECK(other.publishImage(audit.version, {7, 8, 9}));
            const uint32_t hello[]{19, 28, grants[i].name, 0, 0, 44, sender.pid};
            wire.resize(sizeof hello);
            std::memcpy(wire.data(), hello, sizeof hello);
            CHECK(!other.send(wire, aux, 0));
            if (!i) {
                // Leave a real head in WSM through repeated identical snapshots.
                // A guest receive must still fetch it during the long interval.
                using namespace std::chrono;
                rx.ports.messageSignalled();
                for (unsigned sample = 0; sample < 8; ++sample) {
                    const auto due = rx.ports.nextTimer();
                    CHECK(due < steady_clock::now() + seconds(1));
                    std::this_thread::sleep_until(due);
                    rx.ports.fireTimers();
                }
                CHECK(!rx.trap(M_mach_msg_trap, {0, 0x03000102, 0, sizeof msg, inbox}));
            } else {
                CHECK(!receive(inbox));
            }
            CHECK(msg[5] == 44 && msg[6] == sender.pid);
            auto seen = rx.ports.observedIdentity(audit.pid);
            CHECK(seen && seen->token() == audit.token());
            CHECK(rx.ports.peerImage(audit.token()).empty() != publish);
            CHECK(!rx.ports.canWatchPeerExit(audit.pid) && !rx.ports.canWatchPeerExit(sender.pid));
        }

        CHECK(!tx.trap(M_task_name_for_pid, {tx.task, sender.pid, 512}));
        const auto self = tx.guest.words[128];
        CHECK(self && self != tx.task);
        CHECK(tx.sendName(tx.task, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(tx.sendName(self, 20) == MACH_SEND_INVALID_RIGHT);
        const uint32_t twice[]{0x80000013, 52, tx.dest, 0, 0, 100, 2, self, 0, 17 << 16, self, 0, 17 << 16};
        CHECK(tx.send(twice) == MACH_SEND_INVALID_RIGHT);
        CHECK(!tx.sendName(self, 19) && !rx.ports.canWatchPeerExit(sender.pid));
        CHECK(receive(inbox, 24) == MACH_RCV_TOO_LARGE);
        CHECK(!rx.ports.observedIdentity(sender.pid));
        CHECK(!rx.ports.canWatchPeerExit(sender.pid));

        // The private marker in guest padding must remain a zero-length OOL, never a right.
        const uint32_t fake[]{0x80000013, 44, tx.dest, 0, 0, 102, 1, 0, 0, 0x01420100, 0};
        CHECK(!tx.send(fake) && !receive(inbox) && msg[1] == 44 && msg[5] == 102 && msg[6] == 1);
        CHECK(!msg[7] && !msg[8] && (msg[9] >> 16) == 0x100 && !msg[10] && rx.guest.sessionViews.empty());
        CHECK(rx.ports.peerImage(token) == std::vector<uint8_t>({1, 2, 3}));
        CHECK(rx.ports.canWatchPeerExit(sender.pid) && !rx.ports.canWatchPeerExit(receiver.pid) &&
              !rx.ports.canWatchPeerExit(1) && !rx.ports.canWatchPeerExit(sender.pid + 100));
        CHECK(rx.trap(M_task_name_for_pid, {rx.task, sender.pid, 512}) == 5 && !msg[128]);

        {
            const uint32_t create[]{0x1513, 40, tx.task, tx.reply, 0, MIG_semaphore_create, 0, 1, 0, 0};
            std::memcpy(tx.guest.words, create, sizeof create);
            CHECK(!tx.trap(M_mach_msg_trap, {0, 3, sizeof create, sizeof tx.guest.words, tx.reply}));
            auto sem = tx.guest.words[7];
            CHECK(sem && !tx.trap(M_semaphore_wait_trap, {sem}) && tx.ports.blocking);
            tx.ports.blocking = false;
            const uint32_t overdraw[]{0x80000013, 52, tx.dest, 0, 0, 100, 2,
                                      sem, 0, 17 << 16, sem, 0, 17 << 16};
            CHECK(tx.send(overdraw) == MACH_SEND_INVALID_RIGHT);
            CHECK(!tx.sendName(sem, 19) && !receive(inbox));
            auto alias = msg[7];
            CHECK(alias && msg[1] == 40 && msg[9] == (17 << 16));
            CHECK(!rx.trap(M_semaphore_signal_trap, {alias}));
            CHECK(tx.trap(M_semaphore_timedwait_trap, {sem, 0, 0}) == 49);
            std::vector<uint32_t> wakes;
            auto wake = [&](size_t, uint32_t kr) { wakes.push_back(kr); };
            tx.ports.pollReceivers(tx.guest, wake);
            CHECK(wakes == std::vector<uint32_t>{0});
            CHECK(!tx.trap(M_semaphore_signal_trap, {sem}));
            CHECK(!rx.trap(M_semaphore_timedwait_trap, {alias, 0, 0}));
            CHECK(!tx.sendName(sem, 17));
            CHECK(tx.trap(M_semaphore_signal_trap, {sem}) == 4);
            CHECK(!receive(inbox));
            auto moved = msg[7];
            CHECK(!rx.trap(M_semaphore_wait_trap, {moved}) && rx.ports.blocking);
            rx.ports.blocking = false;
            CHECK(!rx.trap(M_semaphore_signal_all_trap, {alias}));
            rx.ports.pollReceivers(rx.guest, wake);
            CHECK(wakes.size() == 2 && !wakes.back());
            CHECK(rx.trap(M_semaphore_timedwait_trap, {moved, 0, 0}) == 49);
            CHECK(!rx.trap(M_semaphore_wait_trap, {moved}) && rx.ports.blocking);
            rx.ports.blocking = false;
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, moved}));
            const uint32_t destroy[]{0x80001513, 40, rx.task, rx.reply, 0, MIG_semaphore_destroy,
                                     1, alias, 0, 17 << 16};
            std::memcpy(msg, destroy, sizeof destroy);
            CHECK(!rx.trap(M_mach_msg_trap, {0, 3, sizeof destroy, sizeof msg, rx.reply}));
            rx.ports.pollReceivers(rx.guest, wake);
            CHECK(wakes.size() == 3 && wakes.back() == 37);
            std::puts("Mach semaphore migration, reserved grants and MOVE_SEND passed");
        }
        {
            iuwp::DirectoryPort dir{}, imported{};
            std::memcpy(dir.path, "/private/var/db", 16);
            dir.fileId[0] = 42;
            auto port = tx.ports.makeDirectoryPort(dir);
            CHECK(port && !tx.sendName(port, 17) && !receive(inbox));
            const auto received = msg[7];
            CHECK(!tx.ports.directoryFromPort(port, imported));
            CHECK(rx.ports.directoryFromPort(received, imported) && !std::memcmp(&dir, &imported, sizeof dir));
            CHECK(!rx.ports.policyFromPort(received).state && !rx.ports.registeredEntry(received));
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, received}));
            CHECK(!rx.ports.directoryFromPort(received, imported));
            std::puts("directory fileport transfer passed");
        }
        {
            // Reproduce a multi-entry layer transaction at the ordinary
            // receiver's count limit using one-page fileports as fixtures.
            std::vector<uint32_t> held;
            auto release = [&](uint32_t name) {
                return rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, name});
            };
            for (unsigned i = 0; i < 255; ++i) {
                auto name = rx.ports.makeDirectoryPort({});
                CHECK(name);
                held.push_back(name);
            }
            iuwp::DirectoryPort dir{}, imported{};
            dir.fileId[0] = 42;
            auto port = tx.ports.makeDirectoryPort(dir);
            const uint32_t pair[]{0x80000013, 52, tx.dest, 0, 0, 0x9c43, 2,
                                  port, 0, 19u << 16, port, 0, 19u << 16};
            CHECK(port && !tx.send(pair));
            CHECK(receive(inbox, 24, 4) == idroid::ipc::MACH_RCV_TOO_LARGE);
            CHECK(receive(inbox) == (0x1000400c | 0x1000));
            CHECK(msg[5] == 0x9c43 && !msg[10]);
            CHECK(rx.ports.directoryFromPort(msg[7], imported) && imported.fileId[0] == 42);
            CHECK(!rx.ports.makeDirectoryPort({}) && !release(msg[7]));
            rx.ports.kernel.scanout = [](iuwp::Frame, uint32_t, uint32_t) { return true; };
            CHECK(!tx.send(pair) && !receive(inbox));
            CHECK(msg[7] != msg[10] && rx.ports.directoryFromPort(msg[7], imported) &&
                  rx.ports.directoryFromPort(msg[10], imported));
            CHECK(!release(msg[7]) && !release(msg[10]));
            rx.ports.kernel.scanout = {};
            for (auto name : held) CHECK(!release(name));
            // The dialer submits 66 descriptors in a single layer tree.
            // Exercise the section budget without relying on asset files.
            auto layers = [&](uint32_t count) {
                std::vector<uint32_t> words{0x80000013, 28 + count * 12, tx.dest, 0, 0, 0x9c43, count};
                for (uint32_t i = 0; i < count; ++i)
                    words.insert(words.end(), {port, 0, 19u << 16});
                return tx.send(words);
            };
            CHECK(layers(129) == 0x1000000e);
            for (uint32_t count : {66u, 128u}) {
                CHECK(!layers(count) && !receive(inbox));
                CHECK(msg[5] == 0x9c43 && msg[6] == count);
                for (uint32_t i = 0; i < count; ++i) {
                    auto name = msg[7 + i * 3];
                    CHECK(rx.ports.directoryFromPort(name, imported) && imported.fileId[0] == 42);
                    CHECK(!release(name));
                }
            }
            CHECK(!tx.sendName(port, 17) && !receive(inbox) && !release(msg[7]));
            std::puts("display entry quota and partial receive passed");
        }
        if (supervisor.supportsTempFiles()) {
            wchar_t path[MAX_PATH]{}, tmp[MAX_PATH]{};
            CHECK(GetTempPathW(MAX_PATH, path) && GetTempFileNameW(path, L"iuw", 0, tmp));
            iuwp::IpcHandle file(CreateFileW(tmp, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_DELETE, nullptr,
                                             OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
            CHECK(file.get() != INVALID_HANDLE_VALUE);
            DWORD bytes = 0;
            CHECK(WriteFile(file.get(), "ab", 2, &bytes, nullptr) && bytes == 2);
            auto port = tx.ports.makeDataPort(file.get());
            CHECK(port && !tx.sendName(port, 17));
            file.reset();
            CHECK(!tx.ports.dataFromPort(port) && !receive(inbox));
            auto received = msg[7];
            auto first = rx.ports.dataFromPort(received);
            auto second = rx.ports.dataFromPort(received);
            CHECK(first && second && !rx.ports.registeredEntry(received));
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, received}));
            CHECK(!rx.ports.dataFromPort(received));
            CHECK(WriteFile(first.get(), "c", 1, &bytes, nullptr) && bytes == 1);
            CHECK(SetFilePointerEx(second.get(), {}, nullptr, FILE_BEGIN));
            char data[3]{};
            CHECK(ReadFile(first.get(), data, 3, &bytes, nullptr) && bytes == 3 && !std::memcmp(data, "abc", 3));
            first.reset();
            second.reset();
            CHECK(GetFileAttributesW(tmp) == INVALID_FILE_ATTRIBUTES);
            std::puts("Live temporary fileport retained the queued handle and shared offset");
        }
        if (supervisor.supportsReaderFiles()) {
            wchar_t path[MAX_PATH]{}, tmp[MAX_PATH]{};
            CHECK(GetTempPathW(MAX_PATH, path) && GetTempFileNameW(path, L"iuw", 0, tmp));
            iuwp::IpcHandle file(CreateFileW(tmp, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                             OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
            CHECK(file.get() != INVALID_HANDLE_VALUE);
            CHECK(!tx.ports.makeDataPort(file.get(), "/System/Library/file"));
            auto port = tx.ports.makeDataPort(file.get(), "/private/var/db/lock");
            CHECK(port && !tx.sendName(port, 17));
            file.reset();
            CHECK(!receive(inbox));
            auto received = msg[7];
            CHECK(!rx.ports.dataFromPort(received));
            std::array<char, 1024> name{};
            auto reader = rx.ports.dataFromPort(received, &name);
            CHECK(reader && !std::strcmp(name.data(), "/private/var/db/lock"));
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, received}));
            CHECK(!rx.ports.dataFromPort(received, &name));
            DWORD bytes = 0;
            CHECK(!WriteFile(reader.get(), "x", 1, &bytes, nullptr) && GetLastError() == ERROR_ACCESS_DENIED);
            reader.reset();
            CHECK(GetFileAttributesW(tmp) == INVALID_FILE_ATTRIBUTES);
            std::puts("Live data reader fileport preserves read-only access");
        }
        if (supervisor.supportsWriterFiles()) {
            wchar_t path[MAX_PATH]{}, tmp[MAX_PATH]{};
            CHECK(GetTempPathW(MAX_PATH, path) && GetTempFileNameW(path, L"iuw", 0, tmp));
            iuwp::IpcHandle file(CreateFileW(tmp, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                             OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
            CHECK(file.get() != INVALID_HANDLE_VALUE);
            CHECK(!tx.ports.makeDataPort(file.get(), "/private/var/db/lock", true));
            CHECK(!tx.ports.makeDataPort(file.get(), "/private/var/mobile/tmp/../file", true));
            constexpr auto scratch = "/private/var/mobile/tmp/test";
            auto port = tx.ports.makeDataPort(file.get(), scratch, true);
            CHECK(port && !tx.sendName(port, 17));
            file.reset();
            CHECK(!receive(inbox));
            auto received = msg[7];
            std::array<char, 1024> name{};
            CHECK(!rx.ports.dataFromPort(received) && !rx.ports.dataFromPort(received, &name));
            auto writer = rx.ports.dataFromPort(received, &name, true);
            CHECK(writer && !std::strcmp(name.data(), scratch));
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, received}));
            CHECK(!rx.ports.dataFromPort(received, &name, true));
            DWORD bytes = 0;
            char data = 0;
            CHECK(WriteFile(writer.get(), "x", 1, &bytes, nullptr) && bytes == 1);
            CHECK(!ReadFile(writer.get(), &data, 1, &bytes, nullptr) && GetLastError() == ERROR_ACCESS_DENIED);
            writer.reset();
            CHECK(GetFileAttributesW(tmp) == INVALID_FILE_ATTRIBUTES);
            std::puts("Live scratch fileport preserves write-only access");
        }
        // A policy fileport is a capability, not a mappable memory entry.
        // Both endpoints must observe updates after the message is delivered.
        auto policy = tx.ports.createPolicySession();
        CHECK(policy.state);
        if (policy.transport) {
            auto port = tx.ports.makePolicyPort(policy);
            CHECK(port && !tx.sendName(port, 17) && !receive(inbox));
            CHECK(!tx.ports.policyFromPort(port).state);
            const auto received = msg[7];
            auto imported = rx.ports.policyFromPort(received);
            CHECK(imported.state && !imported.transport && !rx.ports.registeredEntry(received));
            CHECK(!rx.ports.policyFromPort(rx.task).state);
            policy.state->priority = 3;
            CHECK(imported.state->priority == 3);
            imported.state->ownerPid = receiver.pid;
            CHECK(policy.state->ownerPid == receiver.pid);
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, received}));
            CHECK(!rx.ports.policyFromPort(received).state && imported.state->priority == 3);
            std::puts("Live policy fileport survives transfer and send-right release");
        }

        // COPY_SEND beside a real snapshot and a callback must preserve the inline bytes and trailer.
        const auto callback = tx.trap(M_mach_reply_port);
        constexpr uint32_t payload = 0x12345678;
        tx.guest.words[512] = payload;
        rx.guest.sessionLimit = 1;
        const uint32_t mixed[]{0x80000013, 72, tx.dest, 0, 0, 103, 3,
                               self, 0, 19 << 16, 2048, 0, 0x01000100, 4,
                               callback, 0, 20 << 16, 0xfeedbeef};
        CHECK(callback && !tx.send(mixed));
        tx.guest.words[512] = 0;
        CHECK(!tx.trap(M_pid_for_task, {self, 516}) && tx.guest.words[129] == sender.pid);
        CHECK(!receive(inbox) && msg[1] == sizeof mixed && msg[5] == 103 && msg[6] == 3);
        peer = msg[7];
        CHECK(peer && peer != UINT32_MAX && peer != rx.task && msg[9] == (17u << 16));
        const auto address = msg[10] | (uint64_t(msg[11]) << 32);
        CHECK((msg[12] >> 16) == 0x100 && msg[13] == 4 && rx.guest.sessionViews.contains(address));
        const auto& view = rx.guest.sessionViews.at(address);
        CHECK(view.length == sizeof payload && !std::memcmp(view.owner.get(), &payload, sizeof payload));
        rx.guest.sessionViews.clear();
        CHECK(msg[14] && msg[16] == (17u << 16) && msg[17] == 0xfeedbeef);
        CHECK(msg[19] == 52 && !std::memcmp(msg + 23, token.data(), sizeof token));
        rx.dest = msg[14];
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, rx.dest, 0, 1));
        CHECK(!rx.trap(M_pid_for_task, {peer, 516}) && msg[129] == sender.pid);
        CHECK(!query(15) && !msg[8] && msg[9] == 8 && !std::memcmp(msg + 10, token.data(), sizeof token));
        CHECK(!query(17) && msg[8] == 4);
        CHECK(portRefs(rx.ports, rx.guest, peer, rx.reply, inbox, 1, 0, -303));
        CHECK(rx.trap(M_task_name_for_pid, {rx.task, sender.pid, 512}) == 5 && !msg[128]);
        CHECK(rx.sendName(peer, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(rx.sendName(peer, 17) == MACH_SEND_INVALID_RIGHT);
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, peer}));
        CHECK(rx.trap(M_pid_for_task, {peer, 516}) == 4);

        CHECK(!tx.sendName(self, 17) && tx.trap(M_pid_for_task, {self, 516}) == 4);
        CHECK(!receive(inbox) && msg[1] == 40 && msg[5] == 101 && msg[9] == (17u << 16));
        peer = msg[7];
        CHECK(!rx.trap(M_pid_for_task, {peer, 516}) && msg[129] == sender.pid);
        CHECK(!query(15) && !msg[8] && msg[9] == 8 && !std::memcmp(msg + 10, token.data(), sizeof token));

        // Private wire markers cannot be injected by a regular OOL descriptor.
        const uint32_t forged[]{0x80000013, 44, tx.dest, 0, 0, 105, 1, 0, 0, 0x01440100, 0};
        CHECK(!tx.send(forged) && !receive(inbox) && msg[1] == 44 && (msg[9] >> 16) == 0x100);
        for (auto format : {0x42475241u, 0x77333072u})
            CHECK(!bootSurfacePorts(tx, rx, inbox, receive, format, supervisor, service));
        std::puts("QuartzCore IOSurface commits resumed the waiting thread once per 28-byte reply");
        // A 24C69 fence transaction carries a physical COPY_SEND array, then
        // a separate virtual-copy buffer. Both offsets are sender addresses.
        auto fence = tx.trap(M_mach_reply_port);
        CHECK(fence && !tx.trap(M__kernelrpc_mach_port_insert_right_trap, {tx.task, fence, fence, 20}));
        uint32_t transaction[]{0x80000013, 84, tx.dest, 0, 0, 0x9d11, 2,
                               1024, 0, 0x02130000, 4, 2048, 0, 0x01000100, 4, 0, 1, 2, 4, 1, 1};
        auto array = tx.guest.words + 256;
        array[0] = array[3] = fence;
        array[1] = 0;
        array[2] = UINT32_MAX;
        tx.guest.words[512] = 0x76543210;
        transaction[10] = 64;
        CHECK(tx.send(transaction) == 0x1000000e);
        transaction[10] = 4;
        transaction[9] = 0x02110000;
        CHECK(tx.send(transaction) == 0x1000000f);
        transaction[9] = 0x02130000;
        array[3] = tx.task;
        CHECK(tx.send(transaction) == MACH_SEND_INVALID_RIGHT);
        array[3] = fence;
        CHECK(!tx.send(transaction) && receive(inbox, 24) == MACH_RCV_TOO_LARGE);
        rx.guest.sessionLimit = 4;
        rx.guest.nextMapping = 4096;
        CHECK(!tx.send(transaction));
        array[3] = 0;
        tx.guest.words[512] = 0;
        CHECK(!receive(inbox) && msg[1] == 84 && msg[5] == 0x9d11 && msg[6] == 2);
        CHECK(msg[7] == 4096 && !msg[8] && msg[9] == 0x02110101 && msg[10] == 4);
        CHECK(msg[14] == 4 && msg[17] == 2 && msg[18] == 4 && msg[19] == 1 && msg[20] == 1);
        auto fenceData = uint64_t(msg[11]) | (uint64_t(msg[12]) << 32);
        CHECK(rx.guest.sessionViews.contains(fenceData) &&
              *static_cast<uint32_t*>(rx.guest.sessionViews.at(fenceData).owner.get()) == 0x76543210);
        const auto receivedFence = msg[1024];
        CHECK(receivedFence && !msg[1025] && msg[1026] == UINT32_MAX && msg[1027] == receivedFence);
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, receivedFence, 0, 2));
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, fence, 0, 1));
        rx.guest.nextMapping = sizeof msg;
        CHECK(!tx.send(transaction) && receive(inbox) != 0);
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, receivedFence, 0, 2));
        for (int i = 0; i < 2; ++i)
            CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, receivedFence}));
        transaction[10] = transaction[14] = transaction[18] = transaction[19] = 0;
        CHECK(!tx.send(transaction) && !receive(inbox) && msg[1] == 84 && !msg[7] && !msg[8] &&
              msg[9] == 0x02110101 && !msg[10] && !msg[14]);
        // The original client schedules layer updates with send-once
        // completion descriptors. A failed send must leave ownership local.
        auto completion = tx.trap(M_mach_reply_port);
        auto extract = [&]() -> uint32_t {
            const uint32_t request[]{0x1513, 40, tx.task, tx.reply, 0, MIG_mach_port_extract_right, 0, 1, completion, 21};
            if (tx.send(request) || tx.trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, tx.reply})) return 0;
            return tx.guest.words[9] == (18u << 16) ? tx.guest.words[7] : 0;
        };
        for (bool exported : {false, true}) {
            // A receive-only name disappears at handoff. Both previously
            // extracted aliases still refer to the same port object.
            auto monitor = completion;
            auto once = extract(), unused = extract();
            CHECK(once && unused && once != unused);
            const uint32_t handoff[]{0x80000013, 40, tx.dest, 0, 0, 0x20000000, 1,
                                     monitor, 0, 16u << 16};
            if (exported) {
                // Roll back on a full queue with a pre-existing receiver.
                // Destroying a fresh export could mask a stray notify 71.
                CHECK(!tx.sendName(monitor, 20) && !receive(inbox));
                const uint32_t fill[]{19, 24, tx.dest, 0, 0, 0x77};
                unsigned queued = 0;
                while (queued < 1024 && !tx.send(fill)) ++queued;
                CHECK(queued && tx.send(handoff) == MACH_SEND_TIMED_OUT);
                CHECK(tx.ports.canReceive(monitor));
                CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, once, 2, 1));
                CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, unused, 2, 1));
                for (unsigned i = 0; i < queued; ++i) CHECK(!receive(inbox) && msg[5] == 0x77);
                tx.ports.messageSignalled();
                tx.ports.fireTimers();
                CHECK(tx.trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, monitor}) == MACH_RCV_TIMED_OUT);
            }
            CHECK(!tx.send(handoff) && !receive(inbox) && msg[9] == (16u << 16));
            auto watched = msg[7];
            CHECK(!tx.ports.canReceive(monitor));
            CHECK(watched && portRefs(tx.ports, tx.guest, tx.task, tx.reply, once, 2, 1));
            uint32_t event[]{18, 28, once, 0, 0, 0x20000000, 0x2182bad2};
            CHECK(!tx.send(event) && tx.send(event) != 0);
            CHECK(!receive(watched) && msg[3] == watched && msg[5] == event[5] && msg[6] == event[6]);
            CHECK(!tx.trap(M__kernelrpc_mach_port_deallocate_trap, {tx.task, unused}));
            CHECK(!receive(watched) && msg[5] == 71);
            CHECK(receive(watched) == MACH_RCV_TIMED_OUT);
            completion = tx.trap(M_mach_reply_port);
        }
        {
            // launchd creates a qlimit=1 monitor with MPO_INSERT_SEND_RIGHT,
            // extracts one send-once alias and hands the receiver to
            // RunningBoard in its reply. A successful local enqueue to the
            // surviving send name would strand the exit message.
            const uint32_t watch[]{0x1513, 24, rx.dest, rx.reply, 0, 0x400003e9};
            CHECK(!rx.send(watch));
            tx.ports.messageSignalled();
            tx.ports.fireTimers();
            CHECK(!tx.trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, callback}));
            auto replyOnce = tx.guest.words[2];
            tx.guest.words[128] = 0x12;
            tx.guest.words[129] = 1;
            tx.guest.words[130] = tx.guest.words[131] = 0;
            CHECK(!tx.trap(M__kernelrpc_mach_port_construct_trap, {tx.task, 512, 0, 528}));
            auto saved = completion;
            completion = tx.guest.words[132];
            auto alias = extract();
            auto notice = tx.trap(M_mach_reply_port);
            CHECK(replyOnce && alias && notice);
            CHECK(!tx.trap(M__kernelrpc_mach_port_request_notification_trap,
                           {tx.task, completion, 66, 0, notice, 21, 512}));
            const uint32_t handoff[129]{0x80000012, 516, replyOnce, 0, 0, 0x20000000, 1,
                                        completion, 0, 16u << 16};
            CHECK(!tx.send(handoff) && !receive(rx.reply) && msg[9] == (16u << 16));
            auto watched = msg[7];
            CHECK(watched && !tx.ports.canReceive(completion) && rx.ports.canReceive(watched));
            CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, completion, 0, 1));
            CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, alias, 2, 1));
            const uint32_t event[146]{18, 584, alias, 0, 0, 0x20000000, 0x2182bad2};
            CHECK(!tx.send(event) && tx.send(event) == MACH_SEND_INVALID_RIGHT);
            CHECK(!receive(watched) && msg[3] == watched && msg[5] == event[5] && msg[6] == event[6]);
            CHECK(receive(watched) == MACH_RCV_TIMED_OUT);
            completion = saved;
        }
        std::puts("Monitor send-once aliases survive receive handoff and queue rollback");
        auto completed = [&](uint32_t id) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            tx.ports.fireTimers();
            return !tx.trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, completion}) && tx.guest.words[5] == id;
        };
        // An in-task send-once destination gets the same copyout, even
        // when the complex message contains an actual descriptor.
        const uint32_t localAck[]{0x80001112, 40, extract(), 0, 0, 55, 1, 0, 0, 19u << 16};
        CHECK(localAck[2] && !tx.send(localAck) && tx.send(localAck) != 0 && completed(55));
        CHECK(tx.guest.words[0] == 0x80001200 && !tx.guest.words[2] &&
              tx.guest.words[3] == completion && tx.guest.words[6] == 1 && !tx.guest.words[7] &&
              tx.guest.words[9] == (17u << 16));
        // SpringBoard's synchronous commit passes MAKE_SEND_ONCE in the
        // header. The 28-byte reply has a typed null, not another right.
        uint32_t requestCommit[23]{0x1513, 92, tx.dest, completion, 0, 0x9c42};
        CHECK(!tx.send(requestCommit) && !receive(inbox) && msg[0] == 0x1112 &&
              msg[1] == 92 && msg[2] && msg[3] == inbox && msg[5] == 0x9c42);
        const auto commitReply = msg[2];
        uint32_t ack[]{0x1112, 28, commitReply, rx.reply, 0, 0x9c42, 0x12345678};
        CHECK(rx.send(ack) == MACH_SEND_INVALID_HEADER);
        ack[3] = 0;
        ack[0] = 0x1012;
        CHECK(rx.send(ack) == MACH_SEND_INVALID_HEADER);
        ack[0] = 0x1112;
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, commitReply, 2, 1));
        CHECK(!rx.send(ack) && rx.send(ack) != 0 && completed(0x9c42));
        CHECK(tx.guest.words[0] == 0x1211 && tx.guest.words[1] == 28 && !tx.guest.words[2] &&
              tx.guest.words[3] == completion && tx.guest.words[6] == ack[6]);
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, completion, 1, 1));
        // Setup's 24C69 QuartzCore request makes a completion right directly
        // from a receive name, without extracting an intermediate alias.
        uint32_t synchronize[17]{0x80000013, 68, tx.dest, 0, 0, 0x9d09, 1, tx.dest, 0, 21u << 16};
        CHECK(tx.send(synchronize) == MACH_SEND_INVALID_RIGHT);
        // A later invalid descriptor must leave no outstanding notification.
        // Unlike moving a single alias twice, making two rights is valid.
        uint32_t pair[]{0x80000013, 52, tx.dest, 0, 0, 54, 2,
                        completion, 0, 21u << 16, tx.dest, 0, 21u << 16};
        CHECK(tx.send(pair) == MACH_SEND_INVALID_RIGHT);
        pair[10] = completion;
        CHECK(!tx.send(pair) && !receive(inbox) && msg[5] == 54 && msg[6] == 2 &&
              msg[7] != msg[10] && msg[9] == (18u << 16) && msg[12] == (18u << 16));
        for (auto right : {msg[7], msg[10]}) {
            const uint32_t answer[]{18, 24, right, 0, 0, 54};
            CHECK(right && right != UINT32_MAX && !rx.send(answer) && completed(54));
        }
        synchronize[7] = completion;
        CHECK(!tx.send(synchronize) && !receive(inbox) && msg[1] == 68 && msg[5] == 0x9d09 &&
              msg[6] == 1 && msg[7] && msg[7] != UINT32_MAX && msg[9] == (18u << 16));
        const auto direct = msg[7];
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, direct, 2, 1));
        CHECK(!tx.send(synchronize) && !receive(inbox) && msg[7] && msg[7] != direct &&
              msg[7] != UINT32_MAX && msg[9] == (18u << 16));
        const auto nextDirect = msg[7];
        const uint32_t synced[]{18, 24, direct, 0, 0, 53};
        CHECK(!rx.send(synced) && rx.send(synced) != 0 && completed(53));
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, nextDirect}) && completed(71));
        CHECK(!tx.send(synchronize) && receive(inbox, 24) == MACH_RCV_TOO_LARGE && completed(71));
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, completion, 1, 1));
        auto first = extract(), second = extract();
        CHECK(first && second && first != second);
        uint32_t commit[]{0x80000013, 52, tx.dest, 0, 0, 0x9c42, 2,
                          first, 0, 18u << 16, first, 0, 18u << 16};
        CHECK(tx.send(commit) == MACH_SEND_INVALID_RIGHT);
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, first, 2, 1));
        commit[10] = second;
        CHECK(!tx.send(commit) && tx.send(commit) == MACH_SEND_INVALID_RIGHT);
        CHECK(!receive(inbox) && msg[5] == 0x9c42 && msg[9] == (18u << 16) && msg[12] == (18u << 16));
        auto a = msg[7], b = msg[10];
        CHECK(a && b && a != b && portRefs(rx.ports, rx.guest, rx.task, rx.reply, a, 2, 1));
        const uint32_t done[]{18, 24, a, 0, 0, 55};
        CHECK(!rx.send(done) && rx.send(done) != 0 && completed(55));
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, b}) && completed(71));
        first = extract();
        CHECK(first && !tx.sendName(first, 18) && receive(inbox, 24) == MACH_RCV_TOO_LARGE && completed(71));
        // A reply descriptor can outlive its receiver. Observing the death
        // before sending must preserve the invalid-destination result.
        first = extract();
        CHECK(first && !tx.sendName(first, 18) && !receive(inbox) && msg[9] == (18u << 16));
        const auto lateName = msg[7];
        CHECK(lateName && lateName != UINT32_MAX && portRefs(rx.ports, rx.guest, rx.task, rx.reply, lateName, 2, 1));
        CHECK(!tx.trap(M__kernelrpc_mach_port_mod_refs_trap, {tx.task, completion, 1, UINT32_MAX}));
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, lateName, 4, 1));
        const uint32_t late[]{18, 24, lateName, 0, 0, 0x20000000};
        CHECK(rx.send(late) == MACH_SEND_INVALID_DEST);
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, lateName, 4, 1));
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, lateName}));
        // The render server may retire a fence after returning its send
        // right, but before the client commits the layers using that fence.
        auto retired = rx.trap(M_mach_reply_port);
        CHECK(retired && !rx.sendName(retired, 20));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        tx.ports.fireTimers();
        CHECK(!tx.trap(M_mach_msg_trap, {0, 0x102, 0, sizeof msg, callback}) && tx.guest.words[5] == 101);
        auto expired = tx.guest.words[7];
        CHECK(expired && expired != UINT32_MAX && portRefs(tx.ports, tx.guest, tx.task, tx.reply, expired, 0, 1));
        CHECK(!rx.trap(M__kernelrpc_mach_port_mod_refs_trap, {rx.task, retired, 1, UINT32_MAX}));
        CHECK(!tx.trap(M__kernelrpc_mach_port_allocate_trap, {tx.task, 1, 512}));
        completion = tx.guest.words[128];
        // Exercise both the remote death race and the already observed dead name.
        for (int i = 0; i < 2; ++i) {
            auto ack = extract();
            uint32_t layers[]{0x80000013, 56, tx.dest, 0, 0, 0x9c44, 2, expired, 0, 19 << 16,
                              ack, 0, 18 << 16, 0xdeadbeef};
            CHECK(ack && !tx.send(layers) && !receive(inbox));
            CHECK(msg[1] == sizeof layers && msg[5] == 0x9c44 && msg[6] == 2 && msg[7] == UINT32_MAX &&
                  msg[9] == (17u << 16) && msg[10] && msg[10] != UINT32_MAX && msg[12] == (18u << 16) &&
                  msg[13] == 0xdeadbeef);
            const uint32_t finish[]{18, 24, msg[10], 0, 0, 56};
            CHECK(!rx.send(finish) && completed(56) && rx.send(finish) != 0);
            CHECK(!tx.trap(M__kernelrpc_mach_port_type_trap, {tx.task, expired, 512}) &&
                  tx.guest.words[128] == TYPE_DEAD_NAME);
            CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, expired, 4, 1));
        }
        // A dead element must not invalidate other entries in an OOL fence array.
        transaction[10] = 2;
        array[0] = expired;
        array[1] = fence;
        rx.guest.nextMapping = 4096;
        CHECK(!tx.send(transaction) && !receive(inbox));
        CHECK(msg[5] == 0x9d11 && msg[7] == 4096 && msg[9] == 0x02110101 && msg[10] == 2 &&
              msg[1024] == UINT32_MAX && msg[1025] && msg[1025] != UINT32_MAX);
        const auto live = msg[1025];
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, live, 0, 1));
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, live}));
        rx.guest.nextMapping = sizeof msg;
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, expired, 4, 1));
        CHECK(tx.sendName(expired, 20) == MACH_SEND_INVALID_RIGHT);
        CHECK(!tx.trap(M__kernelrpc_mach_port_deallocate_trap, {tx.task, expired}));
        CHECK(tx.sendName(expired, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(tx.send(transaction) == MACH_SEND_INVALID_RIGHT);
        constexpr auto own = iuwp::KernelMessages::taskVoucher;
        CHECK(tx.sendName(own, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(!tx.createBank() && tx.guest.words[197] == own);
        CHECK(!rx.createBank() && msg[197] == own);
        CHECK(tx.sendName(own, 20) == MACH_SEND_INVALID_RIGHT);
        const uint32_t duplicate[]{0x80000013, 52, tx.dest, 0, 0, 106, 2, own, 0, 17 << 16, own, 0, 17 << 16};
        CHECK(tx.send(duplicate) == MACH_SEND_INVALID_RIGHT);
        CHECK(!tx.sendName(own, 19) && receive(inbox, 24) == MACH_RCV_TOO_LARGE);
        CHECK(!tx.sendName(own, 19) && !receive(inbox) && msg[1] == 40 && msg[9] == (17u << 16));
        bank = msg[7];
        CHECK(bank && bank != UINT32_MAX && bank != own && bank != peer && bank != rx.task);
        CHECK(portRefs(tx.ports, tx.guest, tx.task, tx.reply, own, 0, 1));
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, bank, 0, 1));
        CHECK(!queryBank(3) && msg[1] == 44 && !msg[8] && msg[9] == 4 && msg[10] == UINT32_MAX);
        CHECK(!queryBank(4) && !msg[8] && msg[9] == 4 && !msg[10]);
        CHECK(!queryBank(5) && msg[8] == 4);
        CHECK(!queryBank(3, 1) && msg[8] == 4);
        CHECK(!queryBank(3, 3, MIG_task_info_from_user) && int32_t(msg[8]) == -303);
        CHECK(rx.trap(M_pid_for_task, {bank, 516}) == 4 && rx.createBank(bank) == 4);
        const uint32_t header[]{0x130013, 24, rx.dest, 0, bank, 222};
        CHECK(rx.send(header) == 0x10000005);
        CHECK(rx.sendName(bank, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(rx.sendName(bank, 17) == MACH_SEND_INVALID_RIGHT);

        // Failed mapping must not install the view or increment its refs.
        rx.guest.sessionLimit = 0;
        const uint32_t failure[]{0x80000013, 56, tx.dest, 0, 0, 107, 2,
                                 own, 0, 19 << 16, 2048, 0, 0x01000100, 4};
        CHECK(!tx.send(failure) && receive(inbox) && msg[5] == 107 && msg[7] == UINT32_MAX);
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, bank, 0, 1));
        CHECK(!tx.sendName(own, 17) && !receive(inbox) && msg[7] == bank);
        CHECK(tx.sendName(own, 19) == MACH_SEND_INVALID_RIGHT);
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, bank, 0, 2));
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, bank}));

        // An exec invalidates both a delivered name and a queued descriptor.
        CHECK(!tx.createBank() && !tx.sendName(own, 17));
        rx.ports.fireTimers();
        CHECK(SessionIpc::bootExec(child, 4));
        CHECK(!queryBank(3) && msg[8] == 4);
        CHECK(!receive(inbox) && msg[7] == UINT32_MAX);
        CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, bank}));
        CHECK(portRefs(rx.ports, rx.guest, rx.task, rx.reply, bank, 0, 0, 15));
        tx.ports.kernel.auditVersion = 4;
        tx.ports.publishServiceImage({4, 5, 6});
        CHECK(!rx.ports.canWatchPeerExit(sender.pid));
        CHECK(!tx.createBank() && !tx.sendName(own, 19) && !receive(inbox) && msg[7] != bank);
        bank = msg[7];
        CHECK(!queryBank(4) && !msg[8] && !msg[10]);
        CHECK(rx.ports.canWatchPeerExit(sender.pid));
    }
    // Wait for the post-exec image. The original token was already stale before pipe closure.
    auto latest = sender;
    latest.version = 4;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!rx.ports.peerImage(latest.token()).empty()) {
        CHECK(std::chrono::steady_clock::now() < deadline);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!rx.ports.canWatchPeerExit(sender.pid));
    CHECK(rx.trap(M_pid_for_task, {peer, 516}) == 4);
    CHECK(!query(15) && msg[8] == 4);
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, peer}));
    // Pipe closure and removal of the final peer image are asynchronous.
    const auto closedBy = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (;;) {
        CHECK(!queryBank(4));
        if (msg[8] == 4) break;
        CHECK(!msg[8] && std::chrono::steady_clock::now() < closedBy);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!rx.trap(M__kernelrpc_mach_port_deallocate_trap, {rx.task, bank}));
    std::puts("Signed boot siblings can query only live task names and read-only bank views");
    return 0;
}

static int bootConnectionBinding() {
    using iuwp::SessionIpc;
    using Role = SessionIpc::ServicePort;
    SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    auto service = supervisor.call(SessionIpc::allocate);
    auto other = supervisor.call(SessionIpc::allocate);
    CHECK(service && other && supervisor.servicePort(Role::declare, service));
    CHECK(supervisor.servicePort(Role::declare, other));
    CHECK(!supervisor.call(SessionIpc::insert, service));
    auto grant = supervisor.copyBootstrap(service, {12, 501, 501, 2});
    CHECK(grant.name);
    iuwp::Ports app(12);
    app.adoptChildBootstrap(grant, false);
    Guest guest;
    auto trap = [&](int number, iuwp::Args args = {}) { return app.trap(guest, number, args); };
    const auto task = trap(M_task_self_trap);
    const auto reply = trap(M_mach_reply_port);
    const uint32_t getBootstrap[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
    std::memcpy(guest.words, getBootstrap, sizeof getBootstrap);
    CHECK(!trap(M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof guest.words, reply}));
    const auto port = guest.words[7];
    CHECK(port && port == app.kernel.bootstrapPort);
    for (bool bound : {false, true}) {
        // Identical XPC handshake IDs cannot confer the connection role.
        const uint32_t options[]{bound ? 0x810u : 0x10u, 0, port, 0};
        std::memcpy(guest.words, options, sizeof options);
        CHECK(!trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 0, 16}));
        const auto connection = guest.words[4];
        const uint32_t msg[]{0x80000013, 40, port, 0, 0, 0x77303074, 1, connection, 0, 16 << 16};
        std::memcpy(guest.words, msg, sizeof msg);
        CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof msg}) && !app.blocking);
        std::vector<uint8_t> bytes(512), aux;
        CHECK(!supervisor.poll(service, bytes, aux));
        uint32_t imported;
        std::memcpy(&imported, bytes.data() + 28, sizeof imported);
        CHECK(imported && !supervisor.servicePort(Role::matches, imported, other));
        CHECK(supervisor.servicePort(Role::matches, imported, service) == bound);
        CHECK(!supervisor.call(SessionIpc::destroy, imported));
    }
    // 24C69 wINt and w00t. libxpc constructs the two strict, guarded endpoints
    // before it knows the service, then moves only the first receive right.
    constexpr uint32_t wint = 0x77494e74, w00t = 0x77303074, magic = 0x42133742, anonymous = 0xfffffffe;
    auto properties = dictionary([](Writer& w) { w.text("lp", "fixture"); w.boolean("mx", false); });
    std::memcpy(properties.data(), &magic, sizeof magic);
    CHECK(properties.size() == 52 && ioswine::xpc::decode(properties, magic));
    const auto ordinary = supervisor.call(SessionIpc::allocate);
    CHECK(ordinary && !supervisor.call(SessionIpc::insert, ordinary));
    auto plainGrant = supervisor.copyBootstrap(ordinary, {13, 501, 501, 3});
    CHECK(plainGrant.name);
    iuwp::Ports plain(13);
    plain.adoptChildBootstrap(plainGrant, false);
    auto plainTask = plain.trap(guest, M_task_self_trap, {});
    auto plainReply = plain.trap(guest, M_mach_reply_port, {});
    std::memcpy(guest.words, getBootstrap, sizeof getBootstrap);
    guest.words[2] = plainTask;
    guest.words[3] = plainReply;
    CHECK(!plain.trap(guest, M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof guest.words, plainReply}));
    auto plainPort = guest.words[7];
    CHECK(plainPort && plainPort == plain.kernel.bootstrapPort);

    enum SampleKind { make, copy, ordinaryFirst, ordinarySecond, movableCallback, differentContext, wrongID, notService };
    for (auto messageId : {wint, w00t})
    for (auto sample : {make, copy, ordinaryFirst, ordinarySecond, movableCallback, differentContext, wrongID, notService}) {
        auto& sender = sample == notService ? plain : app;
        auto senderTask = sample == notService ? plainTask : task;
        auto dest = sample == notService ? plainPort : port;
        auto listener = sample == notService ? ordinary : service;
        auto invoke = [&](int number, iuwp::Args args) { return sender.trap(guest, number, args); };
        auto construct = [&](uint32_t flags, uint64_t context) {
            const uint32_t options[]{flags, 6, anonymous, 0};
            std::memcpy(guest.words, options, sizeof options);
            return invoke(M__kernelrpc_mach_port_construct_trap, {senderTask, 0, context, 16}) ? 0u : guest.words[4];
        };
        constexpr uint64_t guard = 0x5004b9a40ull;
        auto callback = construct(sample == ordinarySecond ? 0x20ab : sample == movableCallback ? 0x282b : 0x28ab, guard);
        auto connection = construct(sample == ordinaryFirst ? 0x203f : 0x283f, guard + (sample == differentContext));
        CHECK(callback && connection && callback != connection);
        if (sample == copy)
            CHECK(!invoke(M__kernelrpc_mach_port_insert_right_trap, {senderTask, callback, callback, 20}));
        const auto id = sample == wrongID ? (messageId == wint ? w00t : wint) : messageId;
        const uint32_t size = messageId == wint ? 104 : 52;
        uint32_t packet[26]{0x80000013, size, dest, 0, 0, id, 2, connection, 0, 16u << 16,
                            callback, 0, (sample == copy ? 19u : 20u) << 16};
        std::memcpy(packet + 13, properties.data(), properties.size());
        std::memcpy(guest.words, packet, size);
        CHECK(!invoke(M_mach_msg_trap, {0, 1, size}) && !sender.blocking);
        CHECK(!sender.canReceive(connection) && sender.canReceive(callback));
        std::vector<uint8_t> bytes(512), aux;
        CHECK(!supervisor.poll(listener, bytes, aux));
        uint32_t received[13];
        std::memcpy(received, bytes.data(), sizeof received);
        CHECK(received[1] == size && received[5] == id && received[6] == 2 &&
              received[9] == (16u << 16) && received[12] == (17u << 16) &&
              (messageId != wint || !std::memcmp(bytes.data() + 52, properties.data(), properties.size())));
        auto moved = received[7], sent = received[10];
        CHECK(moved && sent && moved != sent && supervisor.call(SessionIpc::type, moved) == idroid::ipc::TYPE_RECEIVE &&
              supervisor.call(SessionIpc::type, sent) == idroid::ipc::TYPE_SEND);
        CHECK(supervisor.servicePort(Role::matches, moved, service) == (sample == make || sample == copy));
        CHECK(!supervisor.servicePort(Role::matches, moved, other));
        CHECK(!supervisor.servicePort(Role::matches, moved, ordinary));
        CHECK(!supervisor.servicePort(Role::matches, sent, service));
        CHECK(!supervisor.servicePort(Role::bindConnection, moved, service));
        CHECK(!supervisor.call(SessionIpc::release, sent) && !supervisor.call(SessionIpc::destroy, moved));
    }
    // Return the registered listeners to the child on a real send-once
    // reply. Its existing service send name must now also own the receive.
    auto inbox = trap(M_mach_reply_port);
    const uint32_t acquire[]{0x1513, 24, port, inbox, 0, 42};
    std::memcpy(guest.words, acquire, sizeof acquire);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof acquire}) && !app.blocking);
    std::vector<uint8_t> message(512), extra;
    CHECK(!supervisor.poll(service, message, extra));
    uint32_t once;
    std::memcpy(&once, message.data() + 8, sizeof once);
    CHECK(once);
    const uint32_t handoff[]{0x80000012, 76, once, 0, 0, 43, 4,
                             service, 0, 16u << 16, other, 0, 16u << 16,
                             ordinary, 0, 19u << 16, ordinary, 0, 16u << 16};
    message.resize(sizeof handoff);
    std::memcpy(message.data(), handoff, sizeof handoff);
    extra.clear();
    CHECK(!supervisor.send(message, extra, 0));
    auto receive = [&](uint32_t name) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        app.fireTimers();
        return !trap(M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, name}) && !app.blocking;
    };
    CHECK(receive(inbox) && guest.words[1] == 76 && guest.words[5] == 43 && guest.words[6] == 4);
    const auto secondListener = guest.words[10], unregistered = guest.words[13];
    CHECK(guest.words[7] == port && guest.words[16] == unregistered && secondListener != port &&
          unregistered != secondListener && unregistered != port && app.canReceive(port) &&
          app.canReceive(secondListener) && app.canReceive(unregistered));
    auto match = [&](uint32_t connection, uint32_t listener, uint32_t expected) {
        uint32_t query[]{0x1513, 40, task, reply, 0, MIG_mach_port_is_connection_for_service,
                         0, 1, connection, listener};
        std::memcpy(guest.words, query, sizeof query);
        return !trap(M_mach_msg_trap, {0, 3, sizeof query, sizeof guest.words, reply}) && !app.blocking &&
               guest.words[5] == 3340 && guest.words[8] == expected &&
               (expected ? guest.words[1] == 36 : guest.words[1] == 44 && !guest.words[9] && !guest.words[10]);
    };
    // The second declared listener has no WSM send right yet. A local
    // MAKE_SEND must support the same handoff as an inherited send.
    CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, secondListener, secondListener, 20}));
    // A daemon may look up its own listener and specify it at construct
    // time, before sending any handshake. The local send must stay local.
    for (auto dest : {secondListener, unregistered}) {
        const uint32_t options[]{0x283f, 6, dest, 0};
        std::memcpy(guest.words, options, sizeof options);
        CHECK(!trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 0x5004b9a40ull, 16}));
        const auto connection = guest.words[4];
        CHECK(match(connection, dest, dest == secondListener ? 0 : 5));
        CHECK(match(connection, port, 5));
        CHECK(portRefs(app, guest, task, reply, dest, 0, 1));
    }
    for (auto messageId : {wint, w00t}) for (auto dest : {port, secondListener, unregistered}) {
        auto endpoint = [&](uint32_t flags) {
            const uint32_t options[]{flags, 6, anonymous, 0};
            std::memcpy(guest.words, options, sizeof options);
            return trap(M__kernelrpc_mach_port_construct_trap, {task, 0, 0x5004b9a40ull, 16}) ? 0u : guest.words[4];
        };
        auto callback = endpoint(0x28ab), connection = endpoint(0x283f);
        CHECK(callback && connection && callback != connection && match(connection, dest, 5));
        const uint32_t size = messageId == wint ? 104 : 52;
        uint32_t packet[26]{0x80000013, size, dest, 0, 0, messageId, 2, connection, 0, 16u << 16,
                            callback, 0, 20u << 16};
        std::memcpy(packet + 13, properties.data(), properties.size());
        std::memcpy(guest.words, packet, size);
        CHECK(!trap(M_mach_msg_trap, {0, 1, size}) && !app.blocking);
        CHECK(!app.canReceive(connection) && app.canReceive(callback) && match(connection, dest, 5));
        CHECK(portRefs(app, guest, task, reply, connection, 1, 0));
        CHECK(portRefs(app, guest, task, reply, connection, 0, 1));
        CHECK(receive(dest) && guest.words[1] == size && guest.words[3] == dest && guest.words[5] == messageId &&
              guest.words[6] == 2 && guest.words[7] == connection && guest.words[9] == (16u << 16) &&
              guest.words[10] == callback && guest.words[12] == (17u << 16));
        CHECK(app.canReceive(connection) && app.canReceive(callback));
        CHECK(portRefs(app, guest, task, reply, connection, 1, 1));
        CHECK(portRefs(app, guest, task, reply, dest, 4, 0));
        CHECK(match(connection, port, dest == port ? 0 : 5));
        CHECK(match(connection, secondListener, dest == secondListener ? 0 : 5));
        CHECK(match(connection, unregistered, 5) && match(callback, dest, 5));
    }
    std::puts("System service connection binding survives receive-right transfer");
    return 0;
}

static int hybridNotificationRight() {
    using iuwp::SessionIpc;
    using idroid::ipc::TYPE_SEND;
    constexpr std::string_view serviceName = "com.apple.system.notification_center";
    iuwp::SessionIpc supervisor;
    CHECK(supervisor.bootRoot({1, 0, 0, 1}));
    auto service = supervisor.call(SessionIpc::allocate);
    auto privateBootstrap = supervisor.call(SessionIpc::allocate);
    CHECK(service && privateBootstrap);
    CHECK(!supervisor.call(SessionIpc::insert, service) && !supervisor.call(SessionIpc::insert, privateBootstrap));

    auto bootstrapRequest = [](iuwp::Ports& app, Guest& guest, std::string_view name, uint32_t id) {
        const auto task = app.trap(guest, M_task_self_trap, {});
        auto reply = app.trap(guest, M_mach_reply_port, {});
        const uint32_t getBootstrap[]{0x1513, 36, task, reply, 0, MIG_task_get_special_port_from_user, 0, 1, 4};
        std::memcpy(guest.words, getBootstrap, sizeof getBootstrap);
        auto kr = app.trap(guest, M_mach_msg_trap, {0, 3, sizeof getBootstrap, sizeof guest.words, reply});
        if (kr) return kr;
        const auto bootstrap = guest.words[7];
        const auto dictionaryBytes = dictionary([&](Writer& w) {
            w.text("name", name);
            if (id == 0x40000325) {
                w.unsignedInteger("type", 6);
                w.unsignedInteger("handle", 0);
                w.unsignedInteger("flags", 0);
            }
        });
        uint32_t header[] = {0x1513, uint32_t(24 + dictionaryBytes.size()), bootstrap, reply, 0, id};
        std::memcpy(guest.words, header, sizeof header);
        std::memcpy(guest.words + 6, dictionaryBytes.data(), dictionaryBytes.size());
        return app.trap(guest, M_mach_msg_trap, {0, 3, header[1], sizeof guest.words, reply});
    };
    auto denied = [](const Guest& guest, int error) {
        auto expected = ioswine::xpc::reply(error);
        return guest.words[1] == 24 + expected.size() &&
               !std::memcmp(guest.words + 6, expected.data(), expected.size());
    };
    Guest guest;
    iuwp::Ports outside(42);
    CHECK(!bootstrapRequest(outside, guest, serviceName, 0x400000cf) && denied(guest, 124));

    auto adopt = [&](iuwp::Ports& app, iuwp::NotificationGrant& grant) -> int {
        const auto originalBootstrap = app.kernel.bootstrapPort;
        auto& client = grant.client;
        CHECK(client.endpoint.name && grant.lease);
        CHECK(!outside.adoptNotificationService(client));
        CHECK(app.adoptNotificationService(client));
        CHECK(!client.endpoint.name && !client.endpoint.attached && !client.endpoint.input && !client.endpoint.output);
        CHECK(!app.adoptNotificationService(client));
        CHECK(app.kernel.bootstrapPort == originalBootstrap &&
              std::ranges::all_of(app.kernel.registered, [](auto name) { return !name; }));
        return 0;
    };

    auto roundtrip = [&](iuwp::Ports& app, const iuwp::BootAudit& audit, uint32_t lookup) -> int {
        CHECK(!bootstrapRequest(app, guest, "com.apple.xpc.launchd", lookup) && denied(guest, 124));
        CHECK(!bootstrapRequest(app, guest, serviceName, 0x40000325) && denied(guest, 124));

        CHECK(!bootstrapRequest(app, guest, serviceName, lookup));
        const uint32_t target = guest.words[7];
        CHECK(target && guest.words[9] == 17u << 16 && !app.canReceive(target));
        auto expected = ioswine::xpc::reply(0, true, audit.pid, audit.version);
        CHECK(guest.words[1] == 40 + expected.size() && !std::memcmp(guest.words + 10, expected.data(), expected.size()));
        auto task = app.trap(guest, M_task_self_trap, {});
        CHECK(!app.trap(guest, M__kernelrpc_mach_port_type_trap, {task, target, 256}) && guest.words[64] == TYPE_SEND);
        CHECK(!app.trap(guest, M__kernelrpc_mach_port_deallocate_trap, {task, target}));
        CHECK(!bootstrapRequest(app, guest, serviceName, lookup) && guest.words[7] == target);
        const auto request = dictionary([](Writer& w) { w.unsignedInteger("nonce", 2837); });
        auto reply = app.trap(guest, M_mach_reply_port, {});
        uint32_t header[] = {0x1513, uint32_t(24 + request.size()), target, reply, 0, 0x40000000};
        std::memcpy(guest.words, header, sizeof header);
        std::memcpy(guest.words + 6, request.data(), request.size());
        CHECK(!app.trap(guest, M_mach_msg_trap, {0, 1, header[1]}));
        std::vector<uint8_t> wire(512), aux;
        CHECK(!supervisor.poll(service, wire, aux));
        CHECK(supervisor.lastBootAudit().token() == audit.token());
        CHECK(!std::memcmp(wire.data() + 24, request.data(), request.size()));
        uint32_t once = 0;
        std::memcpy(&once, wire.data() + 8, 4);
        uint32_t response[] = {18, uint32_t(24 + request.size()), once, 0, 0, 0x20000000};
        wire.resize(response[1]);
        std::memcpy(wire.data(), response, sizeof response);
        CHECK(!supervisor.send(wire, aux, 0));
        app.fireTimers();
        CHECK(!app.trap(guest, M_mach_msg_trap, {0, 0x102, 0, sizeof guest.words, reply}));
        CHECK(guest.words[5] == response[5] && !std::memcmp(guest.words + 6, request.data(), request.size()));
        return 0;
    };
    iuwp::BootAudit firstAudit{30, 501, 501, 4}, secondAudit{31, 501, 501, 5};
    iuwp::Ports first(30), second(31);
    auto firstGrant = supervisor.copyNotificationService(service, firstAudit);
    auto secondGrant = supervisor.copyNotificationService(service, secondAudit);
    CHECK(!adopt(first, firstGrant) && !adopt(second, secondGrant));
    CHECK(!roundtrip(first, firstAudit, 0x400000cf));

    CHECK(!bootstrapRequest(first, guest, serviceName, 0x400000cf));
    const auto firstReply = first.trap(guest, M_mach_reply_port, {});
    const uint32_t request[] = {0x1513, 24, guest.words[7], firstReply, 0, 0xab12};
    std::memcpy(guest.words, request, sizeof request);
    CHECK(!first.trap(guest, M_mach_msg_trap, {0, 3, sizeof request, sizeof guest.words, firstReply}));
    CHECK(first.blocking);
    firstGrant.lease.reset();
    std::vector<uint8_t> wire(512), aux;
    CHECK(supervisor.poll(service, wire, aux) == idroid::ipc::MACH_RCV_TIMED_OUT);
    first.fireTimers();
    bool resumed = false;
    first.pollReceivers(guest, [&](size_t thread, uint32_t result) { resumed = thread == guest.current && !result; });
    CHECK(resumed && first.canReceive(firstReply) && guest.words[5] == 71);
    CHECK(!bootstrapRequest(first, guest, serviceName, 0x400000cf) && denied(guest, 113));
    CHECK(!roundtrip(second, secondAudit, 0x40000324));

    auto idleGrant = supervisor.copyNotificationService(service, {32, 501, 501, 6});
    iuwp::Ports idle(32);
    CHECK(!adopt(idle, idleGrant));
    idleGrant.lease.reset();
    idle.fireTimers();
    CHECK(idle.nextTimer() == std::chrono::steady_clock::time_point::max());

    auto revokedBeforeAttach = supervisor.copyNotificationService(service, {33, 501, 501, 7});
    CHECK(revokedBeforeAttach.client.endpoint.name && revokedBeforeAttach.lease);
    revokedBeforeAttach.lease.reset();
    iuwp::Ports unlaunched(33);
    CHECK(!unlaunched.adoptNotificationService(revokedBeforeAttach.client));
    CHECK(!supervisor.copyNotificationService(service, {32, 0, 0, 6}).client.endpoint.name);
    CHECK(!supervisor.copyNotificationService(service, {32, 501, 501, 0}).client.endpoint.name);
    CHECK(!supervisor.copyNotificationService(service, {UINT32_MAX, 501, 501, 6}).client.endpoint.name);
    CHECK(!supervisor.copyNotificationService(service, {32, 501, 501, UINT32_MAX}).client.endpoint.name);
    CHECK(!supervisor.call(SessionIpc::destroy, service));
    CHECK(!bootstrapRequest(second, guest, serviceName, 0x400000cf) && denied(guest, 113));
    CHECK(!supervisor.copyNotificationService(service, {32, 501, 501, 6}).client.endpoint.name);
    CHECK(!supervisor.call(SessionIpc::destroy, privateBootstrap));
    std::puts("Hybrid service grant, audit snapshot, isolated revocation and service retirement passed");
    return 0;
}

static int bootClockTests() {
    using namespace std::chrono;
    using namespace idroid::commpage;
    using Time = steady_clock::time_point;
    CHECK(bootClock.valid() && clockDivisor() == 1);
    CHECK(!startBootClock(0) && !startBootClock(65));
    CHECK(!BootClock{1}.valid());
    CHECK(guestTicks(125) == 3 && iuwp::machDeadline(1) == Time(nanoseconds(42)));
    for (auto divisor : {2u, 4u, 7u, 64u}) {
        CHECK(startBootClock(divisor));
        auto anchor = bootClock.anchorNs / 1000;
        CHECK(bootClock.processStartMicros(anchor + 13 * divisor) == anchor + 13);
        CHECK(bootClock.processStartMicros(anchor - 7 * divisor) == anchor - 7);
        CHECK(wallMicros() >= anchor);
        auto pageData = page(true, 0, false, false);
        uint64_t epoch;
        std::memcpy(&epoch, pageData.data() + 0xa0, sizeof epoch);
        CHECK(epoch == bootClock.wallEpochNs / 1000);
        for (uint64_t tick : {1ull, 2ull, 3ull, 24'000'000ull, 9'000'000'000'001ull}) {
            auto hostNs = duration_cast<nanoseconds>(iuwp::machDeadline(tick).time_since_epoch()).count();
            CHECK(guestTicks(hostNs) == tick && guestTicks(hostNs - 1) < tick);
        }
        CHECK(iuwp::guestDelay(Time{}, 1'000'000) == milliseconds(divisor));
        CHECK(iuwp::boundedSendWait(1000, Time{}, Time::max()) == 1000 * divisor);
        CHECK(iuwp::boundedSendWait(1000, Time{}, Time(microseconds(12'999))) == 12);
        CHECK(iuwp::boundedSendWait(UINT32_MAX, Time{}, Time::max()) == UINT32_MAX);
        CHECK(iuwp::boundedSendWait(1, Time(seconds(1)), Time{}) == 0);
        CHECK(iuwp::guestDelay(Time::max() - nanoseconds(3), 2) == nanoseconds(3));
        CHECK(iuwp::machDeadline(UINT64_MAX) == Time::max());
        CHECK(iuwp::guestDelay(Time{}, UINT64_MAX) == Time::max().time_since_epoch());
    }
    CHECK(startBootClock(1) && !bootClock.anchorNs && !bootClock.wallEpochNs);
    return 0;
}

// This helper is another Windows process, not another thread in the test.
// Only the boot key is passed. The child must open its own kernel handles.
static int suspensionReceiver(std::string_view key) {
    iuwp::system_process::BootWorkers workers{};
    CHECK(key.size() == workers.waitKey.size() - 1);
    std::copy(key.begin(), key.end(), workers.waitKey.begin());
    auto event = workers.suspensionEvent(7);
    auto ready = workers.suspensionEvent(8);
    CHECK(event && ready && SetEvent(ready.get()));
    CHECK(WaitForSingleObject(event.get(), 10000) == WAIT_OBJECT_0);
    return 0;
}

static int suspensionEvents() {
    using namespace iuwp::system_process;
    BootWorkers workers{};
    workers.waitKey = BootSession::create().uuid;
    auto ready = workers.suspensionEvent(8);
    wchar_t path[32768];
    auto n = GetModuleFileNameW(nullptr, path, std::size(path));
    CHECK(ready && n && n < std::size(path));
    auto command = std::wstring(L"\"") + path + L"\" --suspension-receiver " +
                   std::wstring(workers.waitKey.begin(), workers.waitKey.end() - 1);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(path, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &si, &pi));
    Handle process(pi.hProcess), thread(pi.hThread);
    CHECK(workers.publish(7, pi.dwProcessId));
    CHECK(!workers.suspend(7).error && !workers.suspend(7).error);
    CHECK(WaitForSingleObject(ready.get(), 10000) == WAIT_OBJECT_0);
    CHECK(!workers.resume(7).error && *workers.suspendCounter(7) == 1);
    BootWorkers unrelated{};
    unrelated.waitKey = BootSession::create().uuid;
    unrelated.wakeSuspended(7);
    CHECK(WaitForSingleObject(process.get(), 60) == WAIT_TIMEOUT);
    CHECK(!workers.resume(7).error && *workers.suspendCounter(7) == 0);
    CHECK(WaitForSingleObject(process.get(), 5000) == WAIT_OBJECT_0);
    DWORD status = 0;
    CHECK(GetExitCodeProcess(process.get(), &status) && !status);
    workers.retire(7);
    auto wait = workers.suspensionEvent(9);
    CHECK(wait && workers.publish(9, GetCurrentProcessId()) && !workers.suspend(9).error);
    workers.wakeSuspended(9); // grant just before entering the kernel wait
    CHECK(WaitForSingleObject(wait.get(), 0) == WAIT_OBJECT_0 && *workers.suspendCounter(9) == 1);
    CHECK(WaitForSingleObject(wait.get(), 0) == WAIT_TIMEOUT);
    CHECK(!workers.resume(9).error && WaitForSingleObject(wait.get(), 0) == WAIT_OBJECT_0);
    CHECK(!workers.resume(9).error && WaitForSingleObject(wait.get(), 0) == WAIT_TIMEOUT);
    workers.retire(9);
    return 0;
}

static int bootWorkerLifecycle() {
    iuwp::system_process::BootWorkers workers{};
    const DWORD selfWinPid = GetCurrentProcessId();
    // Publishing a worker resets its suspend count and binds it to the guest PID.
    workers.publish(7, selfWinPid);
    auto* counter = workers.suspendCounter(7);
    CHECK(counter && *counter == 0);
    auto isErr = [](iuwp::Result r, uint64_t code) { return r.error && r.value == code; };
    CHECK(!workers.role(7).error && workers.role(7).value == 0);
    for (uint32_t role : {4u, 1u, 3u, 6u, 2u, 5u, 7u, 0u, 6u}) {
        CHECK(!workers.role(7, role).error);
        auto observed = workers.role(7);
        CHECK(!observed.error && observed.value == role);
    }
    CHECK(isErr(workers.role(7, 8), 22) && workers.role(7).value == 6);
    CHECK(isErr(workers.role(7, UINT32_MAX), 22) && workers.role(7).value == 6);
    // Suspend -> verify suspended -> nested suspend -> resume -> still suspended -> resume -> resumed.
    CHECK(!workers.suspend(7).error && *counter == 1);
    CHECK(!workers.suspend(7).error && *counter == 2);
    CHECK(!workers.resume(7).error && *counter == 1);
    CHECK(!workers.resume(7).error && *counter == 0);
    // Resuming an already-running worker is idempotent and does not underflow.
    CHECK(!workers.resume(7).error && *counter == 0);
    // Unknown or invalid PIDs fail with ESRCH (3).
    CHECK(isErr(workers.suspend(0), 3) && isErr(workers.suspend(1), 3) && isErr(workers.suspend(99), 3));
    CHECK(isErr(workers.resume(0), 3) && isErr(workers.resume(1), 3) && isErr(workers.resume(99), 3));
    CHECK(isErr(workers.terminate(0), 3) && isErr(workers.terminate(1), 3) && isErr(workers.terminate(99), 3));
    // Retiring clears the slot so subsequent suspend/resume/terminate return ESRCH (3).
    workers.retire(7);
    CHECK(!workers.suspendCounter(7));
    CHECK(isErr(workers.role(7), 3));
    CHECK(workers.publish(8, selfWinPid, true));
    CHECK(isErr(workers.role(7, 6), 3) && workers.role(8).value == 1);
    workers.retire(8);
    CHECK(isErr(workers.suspend(7), 3) && isErr(workers.resume(7), 3) && isErr(workers.terminate(7), 3));
    return 0;
}

static int passwordContext() {
    namespace sec = iuwp::secitem;
    namespace wire = ioswine::xpc::detail;
    sec::Store store;
    sec::Fields query{{"class", {sec::string, sec::bytes("genp")}},
                      {"acct", {sec::string, sec::bytes("user")}},
                      {"svce", {sec::string, sec::bytes("service")}},
                      {"u_CredRef", {sec::data, sec::bytes("opaque")}}};
    auto request = [&](unsigned op) {
        auto der = sec::encodeAttributes(query);
        sec::Buffer body;
        ioswine::scene::detail::Writer writer{body};
        writer.word(wire::magic);
        writer.word(wire::version);
        writer.container({}, wire::dictionary, [&](auto& root) {
            root.unsignedInteger("operation", op);
            root.entry("query", wire::data);
            root.word(uint32_t(der.size()));
            body.insert(body.end(), der.begin(), der.end());
            while (body.size() % 4) body.push_back(0);
        });
        return store.dispatch(body, false);
    };
    CHECK(request(1) == sec::response(sec::notFound));
    query["pdmn"] = {sec::string, sec::bytes("cku")};
    query["v_Data"] = {sec::data, sec::bytes("fixture")};
    CHECK(request(0) == sec::response(0));
    query.erase("v_Data");
    query.erase("u_CredRef");
    query["r_Attributes"] = {sec::boolean, sec::bytes("\1")};
    CHECK(request(1) == sec::response(0, sec::attributes("user", "service", nullptr, "cku")));
    query["pdmn"] = {sec::string, sec::bytes("ak")};
    CHECK(request(1) == sec::response(sec::notFound));
    query["pdmn"] = {sec::string, sec::bytes("akpu")};
    CHECK(request(1) == sec::response(sec::unimplemented));
    query.erase("pdmn");
    query["agrp"] = {sec::string, sec::bytes("other")};
    CHECK(request(1) == sec::response(sec::parameter));
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--bench-receive") return timerAndReceive(true);
    if (argc == 3 && std::string_view(argv[1]) == "--suspension-receiver") return suspensionReceiver(argv[2]);
    if (argc == 2 && std::string_view(argv[1]) == "--suspension") return bootWorkerLifecycle() || suspensionEvents();
    if (argc == 2 && std::string_view(argv[1]) == "--boot-statuses") return bootStatuses();
    if (argc == 2 && std::string_view(argv[1]) == "--service-bootstrap")
        return serviceBootstrapAlias() || bootSendWait(true) || bootSendWait() || bootConnectionBinding() || bootTaskNames() ||
               bootExplicitTaskNames();
    if (argc == 2 && std::string_view(argv[1]) == "--hybrid-notify") return hybridNotificationRight();
    CHECK(!passwordContext());
    CHECK(!bootClockTests());
    CHECK(!bootWorkerLifecycle());
    CHECK(!suspensionEvents());
    CHECK(!serviceThrottleAttributes());
    CHECK(!timerAndReceive(false));
    CHECK(!localReceiveWakeups());
    CHECK(!localPortReferences());
    CHECK(!localSendOnceDescriptors());
    CHECK(!sameNameCopySend());
    CHECK(!ioNotifications(false));
    CHECK(!ioNotifications(true));
    CHECK(!digitizerRPC());
    CHECK(!metalRPC());
    CHECK(!systemServiceMessages());
    CHECK(!applicationNotifications());
    CHECK(!keyStoreQueries());
    CHECK(!systemPower());
    CHECK(!deviceTreeButtons(false));
    CHECK(!deviceTreeButtons(true));
    CHECK(!mobileFramebuffer());
    CHECK(!localTaskName());
    CHECK(!launcherChildName());
    CHECK(!partialDelivery());
    CHECK(!trustAuditSnapshot());
    iuwp::trust::Channel channel;
    iuwp::Ports app(123);
    app.enableTrust([&]() -> auto& { return channel; }, nullptr);
    Guest guest;
    auto& msg = guest.words;
    auto trap = [&](int number, const iuwp::Args& args = {}) { return app.trap(guest, number, args); };
    auto task = trap(M_task_self_trap);
    auto first = trap(M_mach_reply_port);
    auto second = trap(M_mach_reply_port);
    auto connection = trap(M_mach_reply_port);
    auto callback = trap(M_mach_reply_port);
    auto send = [&](uint32_t remote, uint32_t local, uint32_t id, const Bytes& body, bool sync) {
        uint32_t header[] = {0x1513, uint32_t(body.size() + 24), remote, local, 0, id};
        std::memcpy(msg, header, sizeof header);
        std::memcpy(msg + 6, body.data(), body.size());
        return trap(M_mach_msg_trap, {0, sync ? 3u : 1u, msg[1], sizeof msg, local});
    };
    CHECK(!send(task, first, MIG_task_get_special_port_from_user, {0,0,0,0,1,0,0,0,4,0,0,0}, true));
    auto bootstrap = msg[7];
    CHECK(!namedListeners(msg, trap, send, task, bootstrap));
    auto lookup = dictionary([](Writer& w) { w.text("name", "com.apple.trustd"); });
    CHECK(!send(bootstrap, first, 0x400000cf, lookup, true));
    auto service = msg[7];
    CHECK(service && service == app.kernel.trustPort);
    CHECK(!trap(M__kernelrpc_mach_port_insert_right_trap, {task, connection, connection, 20}));
    uint32_t connect[]{0x80000013, 52, service, 0, 0, 0x77303074, 2,
                       connection, 0, 16 << 16, callback, 0, 20 << 16};
    std::memcpy(msg, connect, sizeof connect);
    CHECK(!trap(M_mach_msg_trap, {0, 1, sizeof connect}));
    auto requestBody = request(Sample::tls);
    CHECK(!send(connection, first, 0x10000000, requestBody, false));
    CHECK(!send(connection, second, 0x40000000, requestBody, true));
    CHECK(app.blocking && app.awaitingService() && !app.messageSize(first) && !app.messageSize(second));
    // The pending send-once right must appear in mach_port_status.
    auto pending = [&](uint32_t port, uint32_t expected) {
        msg[0] = 10;
        return !trap(M__kernelrpc_mach_port_get_attributes_trap, {task, port, 2, 4, 0}) &&
               msg[1 + 5] == expected;
    };
    CHECK(pending(first, 1) && pending(second, 1));
    CHECK(!trap(M__kernelrpc_mach_port_mod_refs_trap, {task, first, 1, UINT32_MAX}));
    CHECK(!app.canReceive(first));
    auto discarded = dictionary([](Writer& w) { w.integer("result", 4); });
    auto kept = dictionary([](Writer& w) { w.integer("result", 5); });
    CHECK(channel.receive() && channel.request == requestBody);
    CHECK(channel.receive(discarded) && channel.request == requestBody);
    app.fireTimers();
    CHECK(app.awaitingService() && !app.messageSize(second) && pending(second, 1));
    std::thread daemon([&] { channel.receive(kept); });
    app.waitForService(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    // The daemon can exit between notifying the application scheduler and
    // the scheduler collecting this already validated send-once reply.
    channel.close();
    daemon.join();
    app.fireTimers();
    CHECK(!app.awaitingService() && pending(second, 0));
    unsigned woke = 0;
    app.pollReceivers(guest, [&](size_t thread, uint32_t code) {
        if (thread == guest.current && !code) ++woke;
    });
    CHECK(woke == 1 && msg[3] == second && msg[5] == 0x20000000);
    CHECK(msg[1] == 24 + kept.size() && !std::memcmp(msg + 6, kept.data(), kept.size()));
    CHECK(!app.messageSize(second));
    // A dead daemon produces a failure rather than forwarding a stale reply.
    CHECK(!send(connection, second, 0x40000000, requestBody, true));
    auto failure = iuwp::trust::reply(iuwp::trust::Verdict::unsupported, {});
    CHECK(msg[1] == 24 + failure.size() && !std::memcmp(msg + 6, failure.data(), failure.size()));
    std::puts("Asynchronous trustd port rights, reply routing and daemon shutdown passed");
}

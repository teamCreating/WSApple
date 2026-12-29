#include "../../engines/ios/launchd_xpc.hpp"
#include <iostream>
#include <sstream>
#include <set>

extern "C" uint32_t* iuwp_attach_budget(uc_engine*, uint32_t, uint64_t, uint64_t, bool);
using namespace iuwp::system_process;
using Plan = LaunchdRegistration;
static constexpr uint64_t base = 0x123450000, site = base + Plan::site, jobs = 0x1234;
static void expect(bool ok) { if (!ok) throw std::runtime_error("launchd registration fixture failed"); }
static void check(uc_err result) { expect(result == UC_ERR_OK); }

// Isolated ABI fixture. The four XPC imports return through real emulated
// ARM64 calls. No launchd, services or other guest processes run.
struct Fixture {
    struct Registration { uint64_t key = base + 0x60000; };
    uc_engine* cpu;
    ServicePolicy& policy;
    Plan plan;
    std::map<uint64_t, std::string> labels, paths;
    std::map<std::string, uint64_t> definitions;
    std::set<std::pair<uint64_t, std::string>> erased;
    bool mismatch, print, applied = false;
    Fixture(uc_engine* uc, ServicePolicy& p, bool wrong, bool dump)
        : cpu(uc), policy(p), plan(p.rules(), jobs), mismatch(wrong), print(dump) {
        uint64_t n = 0x10000;
        for (auto& rule : p.rules()) {
            definitions.emplace(rule.key, n);
            labels.emplace(n, rule.label);
            paths.emplace(n, rule.key);
            paths.emplace(n + 1, rule.key);
            n += 2;
        }
        if (wrong) labels.rbegin()->second = "wrong.label";
    }
    std::optional<Plan::Call> registrationCall(Registration& state, uint64_t result) {
        if (!called) expect(result == jobs);
        else if (!plan.complete(result, [&](uint64_t id, const auto& name) { return labels.at(id) == name; })) {
            expect(mismatch && erased.empty());
            return {};
        }
        called = true;
        if (plan.done()) {
            expect(!mismatch && erased.size() == plan.deletions());
            policy.registrationComplete();
            applied = true;
            return {};
        }
        auto call = plan.call();
        check(uc_mem_write(cpu, state.key, call.key.data(), call.key.size() + 1));
        return call;
    }
    bool called = false;
    uint64_t reg(int id) {
        uint64_t result;
        check(uc_reg_read(cpu, id, &result));
        return result;
    }
    void reply(uint64_t pc) {
        expect(reg(UC_ARM64_REG_LR) == site && reg(UC_ARM64_REG_X2) == 0);
        auto dict = reg(UC_ARM64_REG_X0);
        char key[512]{};
        check(uc_mem_read(cpu, reg(UC_ARM64_REG_X1), key, sizeof key));
        std::string name(key);
        uint64_t result = 0;
        switch (pc - base) {
        case Plan::getDictionary:
            if (dict == jobs) result = definitions.at(name);
            else {
                expect(name == "MachServices" && labels.at(dict) == "com.apple.fitcore");
                result = dict + 1;
            }
            break;
        case Plan::getString: expect(name == "Label"); result = dict; break;
        case Plan::getValue: result = !erased.contains({dict, name}); break;
        case Plan::setValue:
            expect(erased.emplace(dict, name).second);
            if (print) std::cout << (dict == jobs ? name : paths.at(dict)) << '\t'
                                 << (dict == jobs ? "remove" : name) << '\n';
            break;
        default: expect(false);
        }
        check(uc_reg_write(cpu, UC_ARM64_REG_X0, &result));
    }
};

static void exercise(const std::string& input, bool mismatch, bool dump) {
    constexpr std::array<uint8_t, 16> uuid{0xed,3,0xd2,0x31,0xc4,0x7d,0x3f,0x71,
        0xbe,0xc8,0xd9,0xa7,0xd8,0xa6,0xe2,0xbc};
    std::istringstream stream(input);
    ServicePolicy policy(stream, {uuid, base});
    uc_engine* cpu;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &cpu));
    check(uc_mem_map(cpu, base, 0x64000, UC_PROT_ALL));
    iuwp_attach_budget(cpu, 0, 0, 0, true);
    Fixture guest(cpu, policy, mismatch, dump);
    auto visit = std::make_unique<iuwp::LaunchdXpc<Fixture>>(cpu, base);
    constexpr uint32_t ret = 0xd65f03c0;
    for (auto op : {Plan::getDictionary, Plan::getString, Plan::getValue, Plan::setValue})
        check(uc_mem_write(cpu, base + op, &ret, sizeof ret));
    // mov x20, x0; b end. Confirm the original instruction runs once.
    const uint32_t code[]{0xaa0003f4, 0x14000001};
    check(uc_mem_write(cpu, site, code, sizeof code));
    for (int reg : {UC_ARM64_REG_X0, UC_ARM64_REG_X20, UC_ARM64_REG_X2})
        check(uc_reg_write(cpu, reg, &jobs));
    uint64_t pc = site;
    for (unsigned n = 0; ; ++n) {
        expect(n < 200000);
        check(uc_emu_start(cpu, pc, site + 8, 0, 0));
        if (!visit) break;
        expect(visit->pending());
        if (visit->resume(guest, 3, pc)) visit.reset();
        else guest.reply(pc);
    }
    expect(guest.reg(UC_ARM64_REG_PC) == site + 8 && guest.reg(UC_ARM64_REG_X0) == jobs &&
           guest.reg(UC_ARM64_REG_X2) == jobs && guest.applied != mismatch);
    check(uc_close(cpu));
}

static void rejectionChecks() {
    const std::string prefix = "iNT-iPhone-2\n8\tcom.apple.fitcore\t\n";
    const std::string record = "40\tcom.apple.fitcore\t/System/Library/LaunchDaemons/com.apple.fitcore.plist\n";
    auto rejects = [&](const std::string& suffix) {
        std::istringstream input(prefix + suffix);
        try { ServicePolicy policy(input, {{}, 0}); }
        catch (const std::runtime_error&) { return true; }
        return false;
    };
    expect(rejects("") && rejects("@registration\t2\n" + record) &&
           rejects("@registration\t2\n" + record + record) &&
           rejects("@registration\t1\n40\tcom.apple.fitcore\t/System/Library/LaunchDaemons/other.plist\n") &&
           rejects("@registration\t1\n16\tcom.apple.fitcore\t/System/Library/LaunchDaemons/com.apple.fitcore.plist\n") &&
           rejects("@registration\t1\n1\tcom.apple.fitcore\t/System/Library/LaunchDaemons/com.apple.fitcore.plist\n"));
    std::istringstream input(prefix + "@registration\t1\n" + record);
    ServicePolicy policy(input, {{}, 0});
    expect(!policy.supportsActivations());
    auto match = [](uint64_t, const auto&) { return true; };
    for (bool missing : {true, false}) {
        Plan plan(policy.rules(), jobs);
        for (unsigned i = 0; i < 4; ++i) expect(plan.complete(1, match));
        expect(plan.call().function == Plan::getValue);
        if (missing) {
            expect(!plan.complete(0, match)); // Missing final key. No delete was issued.
            continue;
        }
        expect(plan.complete(1, match) && plan.call().function == Plan::setValue);
        expect(plan.complete(0, match) && plan.call().function == Plan::getValue);
        bool failed = false;
        try { plan.complete(1, match); } // Deletion did not take effect.
        catch (const std::runtime_error&) { failed = true; }
        expect(failed && !plan.done());
    }
}

int main(int argc, char** argv) {
    rejectionChecks();
    std::string input = "iNT-iPhone-2\n8\tcom.apple.fitcore\t\n1\tcom.apple.pfd\t\n"
        "14\tcom.apple.spaceattributiond\t\n@registration\t3\n"
        "40\tcom.apple.fitcore\t/System/Library/LaunchDaemons/com.apple.fitcore.plist\n"
        "1\tcom.apple.pfd\t/System/Library/LaunchDaemons/com.apple.pfd.plist\n"
        "30\tcom.apple.spaceattributiond\t/System/Library/LaunchDaemons/com.apple.spaceattributiond.plist\n";
    if (argc == 3) {
        std::ifstream image(argv[2], std::ios::binary);
        auto matches = [&](bool changed) {
            return Plan::matchesImage(base, [&](uint64_t addr, void* bytes, size_t size) {
                image.seekg(addr - base);
                if (!image.read(static_cast<char*>(bytes), size)) return false;
                if (changed && addr == base + Plan::setValue) static_cast<char*>(bytes)[0] ^= 1;
                return true;
            });
        };
        expect(matches(false) && !matches(true));
    }
    if (argc >= 2) {
        std::ifstream source(argv[1], std::ios::binary);
        input.assign(std::istreambuf_iterator<char>(source), {});
    }
    exercise(input, true, false);
    exercise(input, false, argc >= 2);
}

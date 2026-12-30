#pragma once
#include "darwin/launchd_registration.hpp"
#include <unicorn/unicorn.h>
#include <memory>

namespace iuwp {
// One completion point for the retained dictionary and for each libxpc
// call. Keep the regular execution loop, including its thread switches,
// deadlines and instruction accounting. No nested uc_emu_start calls.
template<class Guest>
class LaunchdXpc {
    using Plan = system_process::LaunchdRegistration;
    uc_engine* uc;
    uc_hook hook{};
    uint64_t base;
    std::unique_ptr<uc_context, decltype(&uc_context_free)> saved{nullptr, uc_context_free};
    typename Guest::Registration state;
    size_t owner = 0;
    bool hit = false;
    static void stop(uc_engine* cpu, uint64_t, uint32_t, void* opaque) noexcept {
        static_cast<LaunchdXpc*>(opaque)->hit = true;
        uc_emu_stop(cpu);
    }
    static void require(uc_err status) {
        if (status != UC_ERR_OK) throw std::runtime_error(uc_strerror(status));
    }
    uint64_t read(int reg) const {
        uint64_t value;
        require(uc_reg_read(uc, reg, &value));
        return value;
    }
    void write(int reg, uint64_t value) { require(uc_reg_write(uc, reg, &value)); }
public:
    LaunchdXpc(uc_engine* cpu, uint64_t header) : uc(cpu), base(header) {
        require(uc_hook_add(uc, &hook, UC_HOOK_CODE, reinterpret_cast<void*>(stop), this,
                            base + Plan::site, base + Plan::site));
    }
    LaunchdXpc(const LaunchdXpc&) = delete;
    ~LaunchdXpc() { uc_hook_del(uc, hook); }
    bool pending() const { return hit; }
    // The original thread resumes at the unmodified instruction after retain.
    // No function address, return address, or XPC value comes from the TSV.
    bool resume(Guest& guest, size_t thread, uint64_t& pc) {
        hit = false;
        const auto site = base + Plan::site;
        if (read(UC_ARM64_REG_PC) != site || (saved && owner != thread))
            throw std::runtime_error("unexpected launchd registration context");
        const auto value = read(UC_ARM64_REG_X0);
        if (!saved) {
            if (!value || value != read(UC_ARM64_REG_X20))
                throw std::runtime_error("unexpected launchd dictionary");
            uc_context* context = nullptr;
            require(uc_context_alloc(uc, &context));
            saved.reset(context);
            require(uc_context_save(uc, saved.get()));
            owner = thread;
        }
        if (auto call = guest.registrationCall(state, value)) {
            write(UC_ARM64_REG_X0, call->dictionary);
            write(UC_ARM64_REG_X1, state.key);
            write(UC_ARM64_REG_X2, 0); // xpc_dictionary_set_value(dict, key, NULL) deletes the key.
            write(UC_ARM64_REG_LR, site);
            pc = base + call->function;
            return false;
        }
        require(uc_context_restore(uc, saved.get()));
        pc = site;
        return true;
    }
};
}

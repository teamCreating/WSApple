#pragma once
#include "../runtime/memory.hpp"
#include "kernel/commpage.h"
#include "../loader/cache.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <set>
#include <map>
#include <system_error>

namespace iuwp {
inline void winCheck(bool ok, const char* operation) {
    if (!ok) throw std::system_error(int(GetLastError()), std::system_category(), operation);
}

// The native backend is for trusted ARM64 programs only. The
// address space belongs to this process. There is no guest/host isolation here.
class WindowsMemory : public Memory {
    uint64_t granularity;
    std::set<uint64_t> reservations;
    std::map<uint64_t, uint64_t> cacheRegions;
    std::vector<Image::Code> instructions;
    std::shared_ptr<SharedCache> cache;
    std::map<uint64_t, std::string_view> images;
    std::map<uint64_t, std::vector<Image::Code>> ranges;

    // __TEXT also holds Swift reflection records and relative pointers.
    // Only decoded Mach-O instruction sections permit instruction rewriting.
    bool cacheCode(uint64_t pc) {
        if (!cache || pc < cache->base() || pc >= cache->end()) return true;
        if (images.empty()) images = cache->imageStarts();
        auto it = images.upper_bound(pc);
        if (it == images.begin()) return false;
        auto start = std::prev(it)->first;
        auto [entry, added] = ranges.try_emplace(start);
        if (added) entry->second = cache->instructionRanges(start);
        for (auto section : entry->second)
            if (pc >= section.base && pc + 4 <= section.base + section.size) return true;
        return false;
    }
    bool dynamic;
    bool authenticated;
    bool plainCodePointers;
    uint64_t tsd = 0;
    DWORD tsdSlot = TLS_OUT_OF_INDEXES;
    std::map<uint64_t, uint32_t> systemReads;
    // Most authentication traps revisit a small subset of the shared
    // cache's instruction sites. Keep owned copies, never map iterators.
    struct AuthSite { uint64_t pc; uint32_t instruction; };
    std::array<AuthSite, 1024> recentAuth{};

    template<class Operation>
    void forEachReservation(uint64_t base, uint64_t length, Operation op) {
        for (uint64_t p = base; p < base + length; ) {
            auto n = std::min(base + length - p, granularity - p % granularity);
            op(reinterpret_cast<void*>(p), n);
            p += n;
        }
    }

    static DWORD protection(unsigned prot) {
        switch (prot) {
        case 0: return PAGE_NOACCESS;
        case 1: return PAGE_READONLY;
        case 2: case 3: return PAGE_READWRITE;
        case 4: return PAGE_EXECUTE;
        case 5: return PAGE_EXECUTE_READ;
        default: throw std::runtime_error("unsupported native memory protection");
        }
    }

    bool codeAt(uint64_t pc) const {
        for (auto section : instructions)
            if (pc >= section.base && pc + 4 <= section.base + section.size) return true;
        return false;
    }

    void prepare(uint64_t base, uint64_t length) {
        // As in Megler's trap path, replace only recorded supervisor calls with
        // an undefined instruction. No Darwin SVC may enter the NT kernel.
        for (uint64_t pc = base; pc < base + length; pc += 4) {
            uint32_t inst;
            std::memcpy(&inst, reinterpret_cast<const void*>(pc), sizeof inst);
            if (authenticated && isAuthInstruction(inst) && cacheCode(pc)) {
                authSites.emplace(pc, inst);
                uint32_t replacement = 0x82;
                // The plain dyld ABI uses identity transforms for IA, IB
                // and DA. Preserve invalid encodings and active DB traps.
                if (plainCodePointers) {
                    if ((inst & 0xfffffbff) == 0xd65f0bff) replacement = 0xd65f03c0; // RET
                    else if ((inst & 0xfedff800) == 0xd61f0800 &&
                             ((inst & (1u << 24)) || (inst & 31) == 31))
                        replacement = 0xd61f0000 | (inst & 0x2003e0); // BR / BLR
                    else if ((inst & 0xfffff01f) == 0xd503201f && ((inst >> 5) & 127) != 7)
                        replacement = 0xd503201f; // architectural HINT
                    else if ((inst & 0xffffc000) == 0xdac10000 &&
                             ((inst >> 10) & 3) != 3 &&
                             (!(inst & (1u << 13)) || ((inst >> 5) & 31) == 31))
                        replacement = 0xd503201f; // identity PAC/AUT
                }
                write(pc, &replacement, sizeof replacement);
                continue;
            }
            const auto op = inst & ~31u;
            if (op == 0xd53bd060 || op == 0xd53be000 || op == 0xd53be020 || op == 0xd53be040) {
                if ((!dynamic && !codeAt(pc)) || !cacheCode(pc)) continue;
                if ((inst & 31) == 18) throw std::runtime_error("guest MRS targets reserved Windows x18");
                systemReads.emplace(pc, inst);
                uint32_t replacement = 0x81;
                if (op == 0xd53bd060 && tsdSlot != TLS_OUT_OF_INDEXES) {
                    // Windows reserves x18 for the TEB. Load the current
                    // fiber's Darwin thread pointer without entering VEH.
                    auto slot = offsetof(TEB, TlsSlots) / sizeof(void*) + tsdSlot;
                    replacement = 0xf9400000 | (uint32_t(slot) << 10) | (18 << 5) | (inst & 31);
                }
                write(pc, &replacement, sizeof replacement);
                continue;
            }
            if ((inst & 0xffe0001fu) != 0xd4000001u) continue;
            if (!dynamic && (inst != wsapple::abi::svc_instruction || !codeAt(pc)))
                throw std::runtime_error("unsupported native SVC or ambiguous instruction data");
            // Cache mappings may contain other SVC immediates. Reject these
            // on execution, without ever passing them through to NT.
            supervisorCalls.emplace(pc, inst);
            constexpr uint32_t udf = 0x80; // UDF #0x80
            write(pc, &udf, sizeof udf);
        }
    }

public:
    static bool isAuthInstruction(uint32_t inst) {
        if ((inst & 0xfffff01f) == 0xd503201f) {
            auto hint = (inst >> 5) & 127;
            return hint == 7 || (hint >= 8 && hint <= 14 && !(hint & 1)) ||
                   (hint >= 24 && hint <= 31);
        }
        return (inst & 0xffe0fc00) == 0x9ac03000 || (inst & 0xffffc000) == 0xdac10000 ||
               (inst & 0xfffffbe0) == 0xdac143e0 || (inst & 0xfffffbff) == 0xd65f0bff ||
               (inst & 0xfedff800) == 0xd61f0800 || (inst & 0xff200400) == 0xf8200400;
    }
    std::map<uint64_t, uint32_t> authSites;
    uint32_t authInstruction(uint64_t pc) {
        auto& site = recentAuth[(pc >> 2) % recentAuth.size()];
        if (site.pc == pc) return site.instruction;
        auto it = authSites.find(pc);
        if (it == authSites.end()) return 0;
        site = {pc, it->second};
        return site.instruction;
    }
    std::map<uint64_t, uint32_t> supervisorCalls;
    struct Stack {
        uint64_t low = 0, high = 0;
        const CONTEXT* context = nullptr;
    };
    std::vector<Stack> stacks;

    bool threadState(size_t index, ArmThreadState64& state) override {
#if defined(__aarch64__) || defined(_M_ARM64)
        auto ctx = stacks.at(index).context;
        if (!ctx) return false;
        std::copy_n(ctx->X, 29, state.x);
        state.x[18] = 0; // The host TEB is not part of the Darwin thread state.
        state.fp = ctx->Fp;
        state.lr = ctx->Lr;
        state.sp = ctx->Sp;
        state.pc = ctx->Pc;
        state.cpsr = ctx->Cpsr & 0xf0000000u;
        state.flags = 0;
        return true;
#else
        (void)index;
        (void)state;
        return false;
#endif
    }
    bool hasThreadPointer() const override { return true; }
    void threadPointer(uint64_t value) override {
        tsd = value;
        if (tsdSlot != TLS_OUT_OF_INDEXES)
            winCheck(TlsSetValue(tsdSlot, reinterpret_cast<void*>(value)), "set Darwin thread pointer");
    }
    bool supportsPthreads() const override { return dynamic; }
    bool canMapGuestCode() const override { return dynamic; }
    bool canPageIn() const override { return dynamic; }

    bool readSystemRegister(uint64_t pc, uint64_t* regs) const {
        auto it = systemReads.find(pc);
        if (it == systemReads.end()) return false;
        const auto reg = it->second & 31;
        const auto op = it->second & ~31u;
        if (reg != 31) regs[reg] = op == 0xd53bd060 ? tsd :
            op == 0xd53be000 ? idroid::commpage::kFrequency : idroid::commpage::absolute_time();
        return true;
    }

    explicit WindowsMemory(const Image& image) : instructions(image.instructions), cache(image.cache), dynamic(image.viaDyld), authenticated(bool(image.auth)),
        plainCodePointers(image.viaDyld && !image.arm64e) {
        SYSTEM_INFO info;
        GetSystemInfo(&info);
        granularity = info.dwAllocationGranularity;
        if (kPage % info.dwPageSize || !codeAt(image.entry))
            throw std::runtime_error("unsupported page size or missing native code section");
        // Reserve free cache extents before creating fiber stacks. NT may
        // already occupy a hole in the shared region. Never commit over it.
        if (cache) {
            auto start = cache->base() - cache->base() % granularity;
            auto end = (cache->end() + granularity - 1) / granularity * granularity;
            while (start < end) {
                MEMORY_BASIC_INFORMATION region{};
                winCheck(VirtualQuery(reinterpret_cast<void*>(start), &region, sizeof region) != 0,
                         "query dyld shared region");
                auto next = reinterpret_cast<uint64_t>(region.BaseAddress) + region.RegionSize;
                auto limit = std::min(end, next - next % granularity);
                if (region.State == MEM_FREE && limit > start) cacheRegions.emplace(start, limit);
                start = (next + granularity - 1) / granularity * granularity;
            }
            for (auto it = cacheRegions.begin(); it != cacheRegions.end(); ++it) {
                auto ptr = reinterpret_cast<void*>(it->first);
                if (VirtualAlloc(ptr, it->second - it->first, MEM_RESERVE, PAGE_NOACCESS) == ptr) continue;
                auto error = GetLastError();
                for (auto prev = cacheRegions.begin(); prev != it; ++prev)
                    VirtualFree(reinterpret_cast<void*>(prev->first), 0, MEM_RELEASE);
                throw std::system_error(int(error), std::system_category(), "reserve dyld shared region");
            }
        }
#if defined(__aarch64__) || defined(_M_ARM64)
        // Expansion slots require indirection. Verify the SDK layout against
        // the running OS before emitting an immediate-offset LDR.
        if (dynamic) {
            auto index = TlsAlloc();
            if (index != TLS_OUT_OF_INDEXES) {
                if (index < std::size(NtCurrentTeb()->TlsSlots) &&
                    TlsSetValue(index, this) && NtCurrentTeb()->TlsSlots[index] == this &&
                    TlsSetValue(index, nullptr))
                    tsdSlot = index;
                else TlsFree(index);
            }
        }
#endif
    }
    WindowsMemory(const WindowsMemory&) = delete;
    WindowsMemory& operator=(const WindowsMemory&) = delete;
    ~WindowsMemory() override {
        if (tsdSlot != TLS_OUT_OF_INDEXES) TlsFree(tsdSlot);
        for (auto region : cacheRegions) VirtualFree(reinterpret_cast<void*>(region.first), 0, MEM_RELEASE);
        for (auto base : reservations) VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE);
    }

    bool onStack(uint64_t address, uint64_t size) const override {
        for (auto stack : stacks)
            if (stack.low && address >= stack.low && address <= stack.high && size <= stack.high - address)
                return true;
        return false;
    }

    void map(uint64_t base, uint64_t length, unsigned prot, Bytes data) override {
        if (!wsapple::abi::valid_pages(base, length, idroid::vm::guest_hi(), prot, wsapple::abi::PROT_ALL)
            || data.size() > length)
            throw std::runtime_error("invalid guest page mapping");
        // NT reserves address space in larger units than it commits. Multiple
        // adjacent Mach-O segments can occupy one reservation.
        for (auto block = base - base % granularity; block < base + length; block += granularity) {
            auto next = cacheRegions.upper_bound(block);
            if (next != cacheRegions.begin() && block < std::prev(next)->second) continue;
            if (reservations.contains(block)) continue;
            auto ptr = reinterpret_cast<void*>(block);
            if (VirtualAlloc(ptr, granularity, MEM_RESERVE, PAGE_NOACCESS) != ptr) {
                auto error = GetLastError();
                char where[96];
                std::snprintf(where, sizeof where, "reserve guest address 0x%llx (Win32 %lu)", block, error);
                throw std::system_error(int(error), std::system_category(), where);
            }
            reservations.insert(block);
        }
        auto ptr = reinterpret_cast<void*>(base);
        forEachReservation(base, length, [](void* address, uint64_t size) {
            winCheck(VirtualAlloc(address, size, MEM_COMMIT, PAGE_READWRITE) == address, "commit");
        });
        if (!data.empty()) write(base, data.data(), data.size());
        if (prot & 4) prepare(base, length);
        protect(base, length, prot);
        if (prot & 4) winCheck(FlushInstructionCache(GetCurrentProcess(), ptr, length), "flush code");
    }

    void unmap(uint64_t base, uint64_t length) override {
        auto first = authSites.lower_bound(base);
        auto end = authSites.lower_bound(base + length);
        for (auto it = first; it != end; ++it)
            recentAuth[(it->first >> 2) % recentAuth.size()] = {};
        authSites.erase(first, end);
        supervisorCalls.erase(supervisorCalls.lower_bound(base), supervisorCalls.lower_bound(base + length));
        systemReads.erase(systemReads.lower_bound(base), systemReads.lower_bound(base + length));
        forEachReservation(base, length, [](void* address, uint64_t size) {
            winCheck(VirtualFree(address, size, MEM_DECOMMIT), "decommit");
        });
    }
    void protect(uint64_t base, uint64_t length, unsigned prot) override {
        forEachReservation(base, length, [prot](void* address, uint64_t size) {
            DWORD old;
            winCheck(VirtualProtect(address, size, protection(prot), &old), "protect");
        });
    }
    void read(uint64_t base, void* data, size_t length) override {
        std::memcpy(data, reinterpret_cast<const void*>(base), length);
        // mach_vm_remap and guest copyin must see the original instructions.
        // Rebuild trap metadata at the destination when it becomes executable.
        auto overlay = [&](const auto& sites) {
            for (auto it = sites.lower_bound(base & ~3ull); it != sites.end() && it->first < base + length; ++it) {
                auto lo = std::max(base, it->first);
                auto hi = std::min(base + length, it->first + 4);
                std::memcpy(static_cast<uint8_t*>(data) + (lo - base),
                            reinterpret_cast<const uint8_t*>(&it->second) + (lo - it->first), hi - lo);
            }
        };
        overlay(authSites);
        overlay(systemReads);
        overlay(supervisorCalls);
    }
    void write(uint64_t base, const void* data, size_t length) override {
        std::memcpy(reinterpret_cast<void*>(base), data, length);
    }
};
} // namespace iuwp

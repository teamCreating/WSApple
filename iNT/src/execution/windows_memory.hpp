#pragma once
#include "../runtime/memory.hpp"
#include "kernel/commpage.h"
#include "../loader/cache.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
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
    uint64_t cacheLow = 0, cacheHigh = 0;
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
    std::map<uint64_t, uint32_t> systemReads;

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
                // In the plain arm64 dyld ABI the architectural IA/IB keys
                // are inactive. Emit the equivalent native branch semantics
                // directly, keeping all active keys on the checked path.
                if (plainCodePointers) {
                    if ((inst & 0xfffffbff) == 0xd65f0bff) replacement = 0xd65f03c0; // RET
                    else if ((inst & 0xfedff800) == 0xd61f0800 &&
                             ((inst & (1u << 24)) || (inst & 31) == 31))
                        replacement = 0xd61f0000 | (inst & 0x2003e0); // BR / BLR
                    else if ((inst & 0xfffff01f) == 0xd503201f && ((inst >> 5) & 127) != 7)
                        replacement = 0xd503201f; // architectural HINT
                }
                write(pc, &replacement, sizeof replacement);
                continue;
            }
            const auto op = inst & ~31u;
            if (op == 0xd53bd060 || op == 0xd53be000 || op == 0xd53be020 || op == 0xd53be040) {
                if ((!dynamic && !codeAt(pc)) || !cacheCode(pc)) continue;
                if ((inst & 31) == 18) throw std::runtime_error("guest MRS targets reserved Windows x18");
                systemReads.emplace(pc, inst);
                constexpr uint32_t readTrap = 0x81;
                write(pc, &readTrap, sizeof readTrap);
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
    std::map<uint64_t, uint32_t> supervisorCalls;
    struct Stack { uint64_t low = 0, high = 0; };
    std::vector<Stack> stacks;

    bool hasThreadPointer() const override { return true; }
    void threadPointer(uint64_t value) override { tsd = value; }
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
        // Cache pages are faulted in lazily. Reserve the entire address range
        // before NT allocates the guest thread and fiber stacks in its holes.
        if (cache) {
            cacheLow = cache->base() - cache->base() % granularity;
            cacheHigh = (cache->end() + granularity - 1) / granularity * granularity;
            auto ptr = reinterpret_cast<void*>(cacheLow);
            winCheck(VirtualAlloc(ptr, cacheHigh - cacheLow, MEM_RESERVE, PAGE_NOACCESS) == ptr,
                     "reserve dyld shared region");
        }
    }
    WindowsMemory(const WindowsMemory&) = delete;
    WindowsMemory& operator=(const WindowsMemory&) = delete;
    ~WindowsMemory() override {
        if (cacheLow) VirtualFree(reinterpret_cast<void*>(cacheLow), 0, MEM_RELEASE);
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
            if ((block >= cacheLow && block < cacheHigh) || reservations.contains(block)) continue;
            auto ptr = reinterpret_cast<void*>(block);
            winCheck(VirtualAlloc(ptr, granularity, MEM_RESERVE, PAGE_NOACCESS) == ptr, "reserve");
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
        authSites.erase(authSites.lower_bound(base), authSites.lower_bound(base + length));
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

// SPDX-License-Identifier: GPL-3.0-only
// Bounded A64 execution experiment. Each CPU has a single host owner.
// The fixture maps one RX code page and one shared, non-executable page.
#pragma once
#include "../../../tests/unicorn_pair_fixture.h"

extern void iuwp_clrex(uc_engine *);

enum { PAGE_BYTES = 4096, STRIPE = 64, ALL = PAGE_BYTES / STRIPE, NONE = ALL + 1 };
typedef struct {
    _Alignas(64) SRWLOCK lock;
    uint64_t writes;
} Stripe;

// The fixture has one backing object. Aliases share its stripe generations.
typedef struct Lane Lane;
typedef struct {
    SRWLOCK mapping_lock, memory_lock;
    Lane *lanes[2];
    unsigned lane_count;
    unsigned char *backing;
    uint64_t alias, generation;
    unsigned alias_prot;
    Stripe stripes[ALL];
    bool coarse, wide; // A/B switches, changed only with both workers idle

    uint32_t image[1024];
    size_t length;
} AddressSpace;

struct Lane {
    uc_engine *uc;
    AddressSpace *space;
    uint64_t seen, snapshot[ALL];
    unsigned held, reserved;
    uint32_t *budget;
    bool writer, bounded, yielded;
    unsigned stop;
};

static unsigned page_offset(const AddressSpace *space, uint64_t address) {
    if (address - DATA < PAGE_BYTES) return (unsigned)(address - DATA);
    if (space->alias_prot && address - space->alias < PAGE_BYTES)
        return (unsigned)(address - space->alias);
    return PAGE_BYTES;
}

// A branch may land at the stop PC, but cannot escape the checked interval.
// Unknown operations, indirect branches, exceptions and memory use the gate.
static bool local_ops(const uint32_t *words, unsigned count, unsigned start, unsigned base) {
    for (unsigned i = start; i < count; ++i) {
        uint32_t op = words[i];
        if ((op & 0x1f800000) == 0x11000000 || // ADD/SUB immediate
            (op & 0x1f200000) == 0x0b000000 || // ADD/SUB shifted register
            (op & 0x1f000000) == 0x0a000000) { // logical shifted register
            if ((op & 31) == base) return false;
            continue;
        }
        int32_t delta;
        if ((op & 0xfc000000) == 0x14000000) { // B
            delta = (int32_t)(op << 6) >> 6;
        } else if ((op & 0xff000010) == 0x54000000) { // B.cond
            delta = (int32_t)(op << 8) >> 13;
        } else {
            return false;
        }
        if (delta < -(int32_t)i || delta > (int32_t)(count - i)) return false;
    }
    return true;
}

static bool register_slice(const uint32_t *words, unsigned count) {
    return local_ops(words, count, 0, 32);
}

typedef enum { OTHER, LOAD, STORE_OP, RESERVE, CONDITIONAL } Access;
typedef struct {
    unsigned stripe;
    Access access;
} Plan;

// Only the first instruction can touch memory. Back edges may repeat it
// provided no instruction in the interval can change its base register.
static Plan plan_slice(Lane *lane, const uint32_t *words, unsigned count) {
    const Plan fallback = {ALL, OTHER};
    uint32_t op = words[0];
    unsigned base = (op >> 5) & 31;
    unsigned bytes = op & (1u << 30) ? 8 : 4;
    uint64_t offset = 0;
    Access access;
    if ((op & 0xbf800000) == 0xb9000000) { // STR/LDR Wt or Xt, unsigned offset
        access = op & (1u << 22) ? LOAD : STORE_OP;
        offset = ((op >> 10) & 4095) * bytes;
    } else if (count == 1 && (op & 0x3f800000) == 0x08000000) {
        // A64 exclusive class. The small-width pair encodings are CASP.
        bool pair_op = op & (1u << 21);
        if (pair_op && !(op & (1u << 31))) return fallback;
        bytes = (1u << (op >> 30)) * (pair_op ? 2 : 1);
        access = op & (1u << 22) ? RESERVE : CONDITIONAL;
    } else {
        return (Plan){register_slice(words, count) ? NONE : ALL, OTHER};
    }
    if (count > 1 && ((access == LOAD && (op & 31) == base) ||
        !local_ops(words, count, 1, base))) return fallback;
    int reg = base == 31 ? UC_ARM64_REG_SP : base == 30 ? UC_ARM64_REG_X30 :
              base == 29 ? UC_ARM64_REG_X29 : R0 + base;
    uint64_t address = get(lane->uc, reg) + offset;
    unsigned pos = page_offset(lane->space, address);
    if (pos > PAGE_BYTES - bytes || pos % STRIPE > STRIPE - bytes ||
        (access >= RESERVE && pos % bytes)) return fallback;
    return (Plan){(unsigned)(pos / STRIPE), access};
}

static void record_store(AddressSpace *space, unsigned pos, unsigned size) {
    for (unsigned i = pos / STRIPE; i <= (pos + size - 1) / STRIPE; ++i)
        ++space->stripes[i].writes;
}

// A faulting write may cause a conservative retry. Never touch a peer's CPU.
static void shared_write(uc_engine *uc, uc_mem_type type, uint64_t address,
                         int size, int64_t value, void *opaque) {
    (void)uc; (void)type; (void)value;
    Lane *lane = opaque;
    unsigned pos = page_offset(lane->space, address);
    if (pos == PAGE_BYTES) {
        REQUIRE(lane->held == ALL); // unmapped or protected access
        return;
    }
    REQUIRE(size > 0 && lane->writer);
    unsigned n = (unsigned)size < PAGE_BYTES - pos ? (unsigned)size : PAGE_BYTES - pos;
    REQUIRE(lane->held == ALL || (lane->held == pos / STRIPE &&
                                  lane->held == (pos + n - 1) / STRIPE));
    record_store(lane->space, pos, n);
}

// A fallback can branch back into a guest retry loop. Stop at a TB
// boundary on budget overflow so a spinning CPU releases the page gate.
static void poll_slice(uc_engine *uc, uint64_t pc, uint32_t size, void *opaque) {
    (void)pc; (void)size;
    Lane *lane = opaque;
    *lane->budget = 0;
    if (lane->bounded) {
        lane->yielded = true;
        OK(uc_emu_stop(uc));
    }
}

static void attach_lane(Lane *lane, AddressSpace *space, void *backing) {
    REQUIRE(space->lane_count < sizeof(space->lanes) / sizeof(*space->lanes));
    REQUIRE(!space->lane_count || space->backing == backing);
    space->backing = backing;
    space->lanes[space->lane_count++] = lane;
    lane->space = space;
    lane->reserved = lane->held = NONE;
    uc_engine *uc = lane->uc = open_engine(4096, space->image, space->length * 4);
    lane->budget = iuwp_attach_budget(uc, 0, CODE, CODE + PAGE_BYTES, true);
    iuwp_bind_poll(uc, poll_slice, lane);
    OK(uc_mem_protect(uc, CODE, 4096, UC_PROT_READ | UC_PROT_EXEC));
    OK(uc_mem_unmap(uc, DATA, 4096));
    OK(uc_mem_map_ptr(uc, DATA, 4096, UC_PROT_READ | UC_PROT_WRITE, backing));
    uc_hook hook;
    OK(uc_hook_add(uc, &hook, UC_HOOK_MEM_WRITE, shared_write, lane, 1, 0));
    put(uc, UC_ARM64_REG_X3, DATA);
}

static void drop_reservation(Lane *lane) {
    iuwp_clrex(lane->uc);
    lane->reserved = NONE;
}

// Acquire the writer side only between CPU calls. A mapping update drains
// all slices and host copies before changing either CPU's TLB or backing.
static void set_alias(AddressSpace *space, uint64_t address, unsigned prot) {
    REQUIRE(!(address % PAGE_BYTES) && address != DATA && address != CODE);
    REQUIRE(!(prot & ~(UC_PROT_READ | UC_PROT_WRITE)));
    AcquireSRWLockExclusive(&space->mapping_lock);
    REQUIRE(!space->alias_prot || address == space->alias);
    for (unsigned i = 0; i < space->lane_count; ++i) {
        Lane *lane = space->lanes[i];
        drop_reservation(lane);
        if (!prot) {
            OK(uc_mem_unmap(lane->uc, address, PAGE_BYTES));
        } else if (!space->alias_prot) {
            OK(uc_mem_map_ptr(lane->uc, address, PAGE_BYTES, prot, space->backing));
        } else {
            OK(uc_mem_protect(lane->uc, address, PAGE_BYTES, prot));
        }
        OK(uc_ctl_flush_tlb(lane->uc));
    }
    space->alias = address;
    space->alias_prot = prot;
    ++space->generation;
    ReleaseSRWLockExclusive(&space->mapping_lock);
}

static bool host_store(AddressSpace *space, uint64_t generation, uint64_t address,
                       const void *bytes, size_t size) {
    AcquireSRWLockShared(&space->mapping_lock);
    unsigned pos = page_offset(space, address);
    bool valid = generation == space->generation && size && size <= PAGE_BYTES - pos &&
                 (address - DATA < PAGE_BYTES || (space->alias_prot & UC_PROT_WRITE));
    if (valid) {
        AcquireSRWLockExclusive(&space->memory_lock);
        memmove(space->backing + pos, bytes, size);
        record_store(space, pos, (unsigned)size);
        ReleaseSRWLockExclusive(&space->memory_lock);
    }
    ReleaseSRWLockShared(&space->mapping_lock);
    return valid;
}

static void enter_memory(Lane *lane, Plan plan, bool serialize) {
    AddressSpace *space = lane->space;
    unsigned s = plan.stripe;
    bool check_snapshot = lane->reserved == ALL && plan.access == CONDITIONAL;
    lane->held = serialize || check_snapshot || (space->coarse && s != NONE) ? ALL : s;
    lane->writer = lane->held == ALL || plan.access == STORE_OP || plan.access == CONDITIONAL;
    if (lane->held == ALL) {
        AcquireSRWLockExclusive(&space->memory_lock);
    } else if (s < ALL) {
        AcquireSRWLockShared(&space->memory_lock);
        if (lane->writer) AcquireSRWLockExclusive(&space->stripes[s].lock);
        else AcquireSRWLockShared(&space->stripes[s].lock);
    }
    if (s != ALL && plan.access != CONDITIONAL) return;
    // A complex fragment may start or finish a reservation. Check every
    // generation only when its exact stripe is unknown, under the page lock.
    if (lane->reserved == ALL) {
        for (unsigned i = 0; i < ALL; ++i) {
            if (lane->snapshot[i] != space->stripes[i].writes) {
                drop_reservation(lane);
                break;
            }
        }
    } else if (lane->reserved == NONE || (s != ALL && lane->reserved != s) ||
               lane->seen != space->stripes[lane->reserved].writes) {
        drop_reservation(lane);
    }
    if (s == ALL) {
        // Capture before execution so even a same-value store in this
        // fragment forces revalidation before a subsequent conditional.
        for (unsigned i = 0; i < ALL; ++i)
            lane->snapshot[i] = space->stripes[i].writes;
    }
}

static void leave_memory(Lane *lane, Plan plan, uc_err status) {
    AddressSpace *space = lane->space;
    if (status != UC_ERR_OK) {
        drop_reservation(lane);
    } else if (plan.stripe == ALL) {
        // Unicorn still owns the actual monitor, including CLREX.
        lane->reserved = ALL;
    } else if (plan.access == RESERVE) {
        lane->reserved = plan.stripe;
        lane->seen = space->stripes[plan.stripe].writes;
    } else if (plan.access == CONDITIONAL) {
        lane->reserved = NONE;
    }
    if (lane->held == ALL) {
        ReleaseSRWLockExclusive(&space->memory_lock);
    } else if (lane->held < ALL) {
        SRWLOCK *lock = &space->stripes[lane->held].lock;
        if (lane->writer) ReleaseSRWLockExclusive(lock);
        else ReleaseSRWLockShared(lock);
        ReleaseSRWLockShared(&space->memory_lock);
    }
    lane->held = NONE;
    lane->writer = false;
}

static uc_err run_slice(Lane *lane, unsigned first, unsigned count, bool serialize) {
    AddressSpace *space = lane->space;
    if (!count || first >= space->length || count > space->length - first)
        return UC_ERR_ARG;
    AcquireSRWLockShared(&space->mapping_lock);
    Plan plan = plan_slice(lane, space->image + first, count);
    enter_memory(lane, plan, serialize);
    unsigned stop = first + count;
    if (lane->stop != stop) {
        // Unicorn retires the previous exit on return (softmmu/cpus.c).
        // Invalidate any TB spanning the new stop or starting exactly there.
        uint64_t end = CODE + stop * 4;
        if (space->wide)
            OK(uc_ctl_remove_cache(lane->uc, CODE, CODE + sizeof(space->image)));
        else if (stop < sizeof(space->image) / sizeof(uint32_t))
            OK(uc_ctl_remove_cache(lane->uc, end, end + 4));
        lane->stop = stop;
    }
    lane->yielded = false;
    lane->bounded = plan.stripe == ALL;
    if (lane->bounded) *lane->budget = 0;
    uc_err status = uc_emu_start(lane->uc, CODE + first * 4, CODE + stop * 4, 0, 0);
    leave_memory(lane, plan, status);
    ReleaseSRWLockShared(&space->mapping_lock);
    return status;
}

// Quiesce all readers before changing instruction bytes and retiring links.
// The fixture fails closed if one CPU cannot accept the new image.
static void publish_word(AddressSpace *space, Lane **lanes, unsigned lane_count,
                         unsigned index, uint32_t instruction) {
    REQUIRE(index < space->length);
    AcquireSRWLockExclusive(&space->mapping_lock);
    for (unsigned i = 0; i < lane_count; ++i) {
        REQUIRE(lanes[i]->space == space);
        uc_engine *uc = lanes[i]->uc;
        OK(uc_mem_write(uc, CODE + index * 4, &instruction, 4));
        OK(uc_ctl_remove_cache(uc, CODE + index * 4, CODE + index * 4 + 4));
    }
    space->image[index] = instruction;
    ReleaseSRWLockExclusive(&space->mapping_lock);
}

// SPDX-License-Identifier: GPL-3.0-only
// Bounded A64 execution experiment. Each CPU has a single host owner.
// The fixture maps one immutable code page and one shared, non-executable page.
#pragma once
#include "../../../tests/unicorn_pair_fixture.h"

extern void iuwp_clrex(uc_engine *);

typedef struct {
    SRWLOCK code_lock, memory_lock;
    uint64_t writes;
    uint32_t image[1024];
    size_t length;
} AddressSpace;

typedef struct {
    uc_engine *uc;
    AddressSpace *space;
    uint64_t seen;
    bool locked;
    unsigned stop;
} Lane;

// A branch may land at the stop PC, but cannot escape the checked interval.
// Unknown operations, indirect branches, exceptions and memory use the gate.
static bool register_slice(const uint32_t *words, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        uint32_t op = words[i];
        if ((op & 0x1f800000) == 0x11000000 || // ADD/SUB immediate
            (op & 0x1f200000) == 0x0b000000 || // ADD/SUB shifted register
            (op & 0x1f000000) == 0x0a000000)   // logical shifted register
            continue;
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

// Track writes, including stores that restore the old value. A failed write
// may cause a conservative retry. Never access a peer's running CPU here.
static void shared_write(uc_engine *uc, uc_mem_type type, uint64_t address,
                         int size, int64_t value, void *opaque) {
    (void)uc; (void)type; (void)address; (void)size; (void)value;
    Lane *lane = opaque;
    REQUIRE(lane->locked);
    ++lane->space->writes;
}

static void attach_lane(Lane *lane, AddressSpace *space, void *backing) {
    lane->space = space;
    uc_engine *uc = lane->uc = open_engine(4096, space->image, space->length * 4);
    OK(uc_mem_protect(uc, CODE, 4096, UC_PROT_READ | UC_PROT_EXEC));
    OK(uc_mem_unmap(uc, DATA, 4096));
    OK(uc_mem_map_ptr(uc, DATA, 4096, UC_PROT_READ | UC_PROT_WRITE, backing));
    uc_hook hook;
    OK(uc_hook_add(uc, &hook, UC_HOOK_MEM_WRITE, shared_write, lane, DATA, DATA + 4095));
    put(uc, UC_ARM64_REG_X3, DATA);
}

static uc_err run_slice(Lane *lane, unsigned first, unsigned count, bool serialize) {
    AddressSpace *space = lane->space;
    if (!count || first >= space->length || count > space->length - first)
        return UC_ERR_ARG;
    AcquireSRWLockShared(&space->code_lock);
    lane->locked = serialize || !register_slice(space->image + first, count);
    if (lane->locked) {
        AcquireSRWLockExclusive(&space->memory_lock);
        if (lane->seen != space->writes) {
            iuwp_clrex(lane->uc);
            lane->seen = space->writes;
        }
    }
    // Cached blocks can cross a new stop PC or retain the old exit.
    // Reuse translations only while the execution boundary stays fixed.
    if (lane->stop != first + count) {
        OK(uc_ctl_remove_cache(lane->uc, CODE, CODE + sizeof(space->image)));
        lane->stop = first + count;
    }
    uc_err status = uc_emu_start(lane->uc, CODE + first * 4, CODE + (first + count) * 4, 0, 0);
    if (lane->locked) ReleaseSRWLockExclusive(&space->memory_lock);
    lane->locked = false;
    ReleaseSRWLockShared(&space->code_lock);
    return status;
}

// Quiesce all readers before changing instruction bytes and retiring links.
// The fixture fails closed if one CPU cannot accept the new image.
static void publish_word(AddressSpace *space, Lane **lanes, unsigned lane_count,
                         unsigned index, uint32_t instruction) {
    REQUIRE(index < space->length);
    AcquireSRWLockExclusive(&space->code_lock);
    for (unsigned i = 0; i < lane_count; ++i) {
        REQUIRE(lanes[i]->space == space);
        uc_engine *uc = lanes[i]->uc;
        OK(uc_mem_write(uc, CODE + index * 4, &instruction, 4));
        OK(uc_ctl_remove_cache(uc, CODE, CODE + sizeof(space->image)));
    }
    space->image[index] = instruction;
    ReleaseSRWLockExclusive(&space->code_lock);
}

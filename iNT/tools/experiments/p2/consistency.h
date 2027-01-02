// SPDX-License-Identifier: GPL-3.0-only
#pragma once

static void check_ranges(Worker *w) {
    Lane *a = &w[0].lane, *b = &w[1].lane;
    uint32_t base_change[] = {program[READ], 0x91000463, program[LOOP + 2]};
    uint32_t self_load[] = {0xf9400063, program[LOOP + 1], program[LOOP + 2]};
    uint32_t pair_access[] = {program[READ], program[STORE]};
    uint32_t offset[] = {0xf9402060}; // LDR X0,[X3,#64]
    REQUIRE(plan_slice(a->uc, base_change, 3).stripe == ALL);
    REQUIRE(plan_slice(a->uc, self_load, 3).stripe == ALL);
    REQUIRE(plan_slice(a->uc, pair_access, 2).stripe == ALL);
    REQUIRE(plan_slice(a->uc, offset, 1).stripe == 1);
    uint32_t from_sp = 0xf94003e0;
    put(a->uc, UC_ARM64_REG_SP, DATA + PAGE_BYTES - 8);
    REQUIRE(plan_slice(a->uc, &from_sp, 1).stripe == ALL - 1);
    put(a->uc, UC_ARM64_REG_SP, DATA + PAGE_BYTES - 4);
    REQUIRE(plan_slice(a->uc, &from_sp, 1).stripe == ALL);
    REQUIRE(plan_slice(a->uc, program + READ_LOOP, 3).stripe == 0);
    REQUIRE(plan_slice(a->uc, program + WRITE_LOOP, 3).stripe == 0);

    // Each engine must keep its own reservation across a peer's disjoint write.
    put(b->uc, UC_ARM64_REG_X3, DATA + STRIPE);
    for (unsigned i = 0; i < 128; ++i) {
        dispatch(w, LOAD64, 1, false);
        put(a->uc, R0, i);
        put(b->uc, R0, ~((uint64_t)i));
        dispatch(w, STORE64, 1, false);
        REQUIRE(!get(a->uc, R1) && !get(b->uc, R1));
        dispatch(w, READ, 1, false);
        REQUIRE(get(a->uc, R0) == i && get(b->uc, R0) == ~((uint64_t)i));
    }

    // The last four bytes of one stripe and first four of the next are
    // written back unchanged. Both reservations must still become stale.
    put(a->uc, UC_ARM64_REG_X3, DATA + STRIPE - 8);
    dispatch(w, LOAD64, 1, false);
    put(a->uc, UC_ARM64_REG_X3, DATA + STRIPE - 4);
    REQUIRE(plan_slice(a->uc, program + STORE, 1).stripe == ALL);
    OK(run_slice(a, READ, 1, false));
    uint64_t left = a->space->stripes[0].writes, right = a->space->stripes[1].writes;
    OK(run_slice(a, STORE, 1, false));
    REQUIRE(a->space->stripes[0].writes > left && a->space->stripes[1].writes > right);
    put(a->uc, UC_ARM64_REG_X3, DATA + STRIPE - 8);
    dispatch(w, STORE64, 1, false);
    REQUIRE(get(a->uc, R1) && get(b->uc, R1));
    put(a->uc, UC_ARM64_REG_X3, DATA);
    put(b->uc, UC_ARM64_REG_X3, DATA);
}

static void park_access(uc_engine *uc, uint64_t pc, uint32_t size, void *ctx) {
    (void)uc; (void)pc; (void)size;
    Worker *w = ctx;
    REQUIRE(w->lane.held == (w->first == PATCH ? NONE : 0));
    REQUIRE(SetEvent(w->entered));
    REQUIRE(WaitForSingleObject(w->resume, 30000) == WAIT_OBJECT_0);
}

// Use lock probes and events, never elapsed time, to prove exclusion and progress.
static void check_overlap(Worker *w, unsigned first) {
    AddressSpace *space = w->lane.space;
    bool write = first == STORE;
    unsigned count = first == PATCH ? 3 : 1;
    uc_hook hook;
    uint64_t pc = CODE + first * 4;
    w->entered = CreateEventW(NULL, FALSE, FALSE, NULL);
    w->resume = CreateEventW(NULL, FALSE, FALSE, NULL);
    REQUIRE(w->entered && w->resume);
    OK(uc_hook_add(w->lane.uc, &hook, UC_HOOK_CODE, park_access, w, pc, pc));
    OK(uc_ctl_remove_cache(w->lane.uc, pc, pc + 4));
    put(w[1].lane.uc, UC_ARM64_REG_X3, DATA + (write ? STRIPE : 0));
    submit(w, first, count, false);
    REQUIRE(WaitForSingleObject(w->entered, 30000) == WAIT_OBJECT_0);
    REQUIRE(!TryAcquireSRWLockExclusive(&space->code_lock));
    if (first != PATCH) {
        REQUIRE(!TryAcquireSRWLockExclusive(&space->memory_lock));
        REQUIRE(!TryAcquireSRWLockExclusive(&space->stripes[0].lock));
        if (write) REQUIRE(!TryAcquireSRWLockShared(&space->stripes[0].lock));
    }
    submit(w + 1, first, count, false);
    REQUIRE(WaitForSingleObject(w[1].done, 30000) == WAIT_OBJECT_0);
    REQUIRE(SetEvent(w->resume));
    REQUIRE(WaitForSingleObject(w->done, 30000) == WAIT_OBJECT_0);
    OK(uc_hook_del(w->lane.uc, hook));
    OK(uc_ctl_remove_cache(w->lane.uc, pc, pc + 4));
    CloseHandle(w->entered);
    CloseHandle(w->resume);
    put(w[1].lane.uc, UC_ARM64_REG_X3, DATA);
}

static void check_boundaries(Worker *w) {
    Lane *lanes[] = {&w[0].lane, &w[1].lane};
    AddressSpace *space = w->lane.space;
    for (unsigned i = 0; i < 64; ++i) {
        unsigned count = 1 + ((i * 3 + 3) % 4);
        if (i % 4 == 0)
            publish_word(space, lanes, 2, LINEAR + 1, i & 4 ? 0x91000800 : program[LINEAR]);
        for (unsigned j = 0; j < 2; ++j) put(lanes[j]->uc, R0, i);
        dispatch(w, LINEAR, count, false);
        for (unsigned j = 0; j < 2; ++j) {
            REQUIRE(get(lanes[j]->uc, R0) == i + count + (count >= 2 && (i & 4)));
            REQUIRE(get(lanes[j]->uc, UC_ARM64_REG_PC) == CODE + (LINEAR + count) * 4);
        }
    }
}

// The dispatch queue supplies an idle lane. A saved guest context can be
// claimed by only one lane, even if two wakeups race for the same thread.
typedef struct {
    uc_context *cpu;
    PVOID volatile owner;
    uint64_t synchronization;
} Ticket;

static void suspend_guest(Ticket *t, Lane *lane, uint64_t synchronization) {
    REQUIRE(t->owner == lane);
    OK(uc_context_save(lane->uc, t->cpu));
    t->synchronization = synchronization;
    drop_reservation(lane);
    REQUIRE(InterlockedExchangePointer(&t->owner, NULL) == lane);
}

static bool restore_guest(Ticket *t, Lane *lane, uint64_t synchronization,
                          uint64_t (*restart_pc)(uint64_t)) {
    if (InterlockedCompareExchangePointer(&t->owner, lane, NULL)) return false;
    OK(uc_context_restore(lane->uc, t->cpu));
    drop_reservation(lane);
    if (synchronization != t->synchronization) {
        uint64_t saved = get(lane->uc, UC_ARM64_REG_PC);
        put(lane->uc, UC_ARM64_REG_PC, restart_pc(saved));
    }
    return true;
}

// Stand-in for Process::restartPC with one registered recovery point.
static uint64_t recover(uint64_t pc) {
    REQUIRE(pc == CODE + STORE64 * 4);
    return CODE + LOAD64 * 4;
}

static void check_host_write(Worker *w, void *page) {
    Lane *lane = &w->lane;
    AddressSpace *space = lane->space;
    OK(run_slice(lane, LOAD64, 1, false));
    uint64_t value = get(lane->uc, R0);
    // A host-side copy bypasses the guest hook. Publish even identical bytes.
    AcquireSRWLockExclusive(&space->memory_lock);
    memcpy(page, &value, sizeof(value));
    record_store(space, 0, sizeof(value));
    ReleaseSRWLockExclusive(&space->memory_lock);
    OK(run_slice(lane, STORE64, 1, false));
    REQUIRE(get(lane->uc, R1) == 1);
    // No handoff or intervening write on the keep-CPU path.
    OK(run_slice(lane, LOAD64, 1, false));
    OK(run_slice(lane, STORE64, 1, false));
    REQUIRE(get(lane->uc, R1) == 0);
}

// Exercise the save/restore order used by Engine::resume. A restored or
// migrated thread must never inherit another owner's exclusive reservation.
static void check_handoff(Worker *w) {
    Lane *src = &w[0].lane, *dest = &w[1].lane;
    Ticket t = {.owner = src};
    OK(uc_context_alloc(src->uc, &t.cpu));
    for (unsigned i = 0; i < 32; ++i) {
        put(src->uc, UC_ARM64_REG_TPIDRRO_EL0, DATA + i * 16);
        put(src->uc, UC_ARM64_REG_SP, DATA + PAGE_BYTES - i * 16);
        put(src->uc, UC_ARM64_REG_NZCV, (uint64_t)(i & 15) << 28);
        uint64_t vec[] = {i, ~((uint64_t)i)};
        OK(uc_reg_write(src->uc, UC_ARM64_REG_Q5, vec));
        OK(run_slice(src, LOAD64, 1, false));
        suspend_guest(&t, src, i);
        OK(run_slice(dest, LOAD64, 1, false));
        Lane *next = i & 1 ? dest : src;
        Lane *other = next == src ? dest : src;
        bool restart = i & 2;
        REQUIRE(restore_guest(&t, next, i + restart, recover));
        REQUIRE(!restore_guest(&t, other, i, recover));
        unsigned resume = restart ? LOAD64 : STORE64;
        REQUIRE(get(next->uc, UC_ARM64_REG_PC) == CODE + resume * 4);
        REQUIRE(get(next->uc, UC_ARM64_REG_TPIDRRO_EL0) == DATA + i * 16);
        REQUIRE(get(next->uc, UC_ARM64_REG_SP) == DATA + PAGE_BYTES - i * 16);
        uint32_t flags;
        OK(uc_reg_read(next->uc, UC_ARM64_REG_NZCV, &flags));
        REQUIRE(flags == (i & 15) << 28);
        uint64_t actual[2];
        OK(uc_reg_read(next->uc, UC_ARM64_REG_Q5, actual));
        REQUIRE(!memcmp(vec, actual, sizeof(vec)));
        if (restart) OK(run_slice(next, LOAD64, 1, false));
        OK(run_slice(next, STORE64, 1, false));
        REQUIRE(get(next->uc, R1) == !restart);
        src = next;
        dest = other;
    }
    suspend_guest(&t, src, 32);
    OK(uc_context_free(t.cpu));
}

// Count generated interior edges only. Unicorn's exit cleanup retires the
// final block, so it cannot be used as evidence for cache retention.
static void generated(uc_engine *uc, uc_tb *current, uc_tb *previous, void *opaque) {
    (void)uc; (void)current; (void)previous;
    ++*(unsigned *)opaque;
}

static void check_retention(Worker *w) {
    Lane *lane = &w->lane;
    unsigned edges = 0;
    uc_hook hook;
    OK(uc_hook_add(lane->uc, &hook, UC_HOOK_EDGE_GENERATED, generated, &edges,
                   CODE + (CHAIN + 2) * 4, CODE + (CHAIN + CHAIN_LENGTH - 4) * 4));
    for (unsigned pass = 0; pass < 3; ++pass) {
        lane->space->wide = pass == 2;
        OK(run_slice(lane, READ, 1, false));
        put(lane->uc, R0, 0);
        put(lane->uc, R2, 3);
        edges = 0;
        OK(run_slice(lane, CHAIN, CHAIN_LENGTH, false));
        REQUIRE(get(lane->uc, R0) == CHAIN_BLOCKS * 3);
        REQUIRE(edges == (pass == 1 ? 0 : CHAIN_BLOCKS - 1));
    }
    lane->space->wide = false;
    OK(uc_hook_del(lane->uc, hook));
}

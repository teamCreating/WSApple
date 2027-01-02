// SPDX-License-Identifier: GPL-3.0-only
// Included by check.c. The reference path has identity specialization off.
typedef struct {
    Result cpu;
    uint64_t words[8];
} FieldResult;

static void field_case(bool cas, unsigned mode, unsigned ordering, uint32_t seed) {
    // These use different offsets, registers, addend and exits from the IPAs.
    uint32_t update[] = {
        mode == 4 ? 0xd503201f : 0xf90000a9, // warm a writable page via STR X9,[X5]
        0xf94000a2, // LDR X2,[X5]
        0xab110043, // ADDS X3,X2,X17
        0x540000c4, // B.MI end
        0xaa0203e6, // MOV X6,X2
        0xc8a67d03 | ((ordering & 1) << 15) | ((ordering & 2) << 21), // CAS X6,X3,[X8]
        0xeb0200df, // CMP X6,X2
        0x54000040, // B.EQ end
        0xd2800024, // MOV X4,#1
    };
    uint32_t walk[] = {
        0xf94004a6, // LDR X6,[X5,#8]
        0xea26005f, // BICS XZR,X2,X6
        0x54000080, // B.EQ end
        0xf94000a5, // LDR X5,[X5]
        0xb5ffff85, // CBNZ X5,head
        0xd2800024, // MOV X4,#1
    };
    uint32_t *code = cas ? update : walk;
    unsigned bytes = cas ? sizeof(update) : sizeof(walk);
    FieldResult results[2] = {0};
    if (mode == 6) code[cas ? 4 : 3] = cas ? 0xaa0503e6 : 0xf94008a5;
    for (int active = 0; active <= 1; ++active) {
        FieldResult *res = &results[active];
        Result *r = &res->cpu;
        uc_engine *uc = open_cpu_fixture(PAGE, code, bytes, true, true);
        if (active) iuwp_enable_identity_ram(uc);
        uint64_t data[] = {9, 0, 0, 0, 0, 0, 0, 0};
        put(uc, R0 + 5, DATA);
        if (cas) {
            uint64_t target = DATA;
            if (mode == 1) {
                data[1] = UINT64_C(0x8000000000000001);
                target += 8;
            }
            if (mode == 2) target += PAGE; // write to absent page
            if (mode == 3) data[0] = INT64_MAX;
            if (mode == 7) data[0] = UINT64_MAX - 1;
            put(uc, R0 + 8, target);
            put(uc, R0 + 9, data[0]);
            put(uc, R0 + 17, ordering & 1 ? (mode == 3 ? 1 : -2) : 3);
        } else {
            data[0] = mode == 1 ? 0 : mode == 2 ? DATA + PAGE : DATA + 16;
            data[1] = mode == 3 ? 3 : 1;
            data[3] = 3;
            if (mode == 7) {
                data[0] = DATA + 17;
                data[3] = 3 << 8; // field at the unaligned second node
            }
            put(uc, R2, 3);
        }
        OK(uc_mem_write(uc, DATA, data, sizeof(data)));
        if (mode == 4) OK(uc_mem_protect(uc, DATA, PAGE, UC_PROT_READ));
        Poll p = { iuwp_attach_budget(uc, seed, CODE, CODE + PAGE, true), r };
        iuwp_bind_poll(uc, stop, &p);
        uint64_t end = CODE + (mode == 5 ? (cas ? 20 : 16) : bytes);
        r->error = uc_emu_start(uc, CODE, end, 0, 0);
        if (r->polls) {
            REQUIRE(r->error == UC_ERR_OK);
            *p.budget = 0;
            r->error = uc_emu_start(uc, r->poll.pc, end, 0, 0);
        }
        snapshot(uc, *p.budget, &r->exit);
        OK(uc_mem_read(uc, DATA, res->words, sizeof(res->words)));
        if (mode == 2 || (cas && mode == 4)) REQUIRE(r->error != UC_ERR_OK);
        else REQUIRE(r->error == UC_ERR_OK && r->exit.pc == end);
        uint64_t c[X1_COUNT];
        iuwp_x1_counters(uc, c);
        if (!active || mode == 5 || (cas && mode == 6)) REQUIRE(!c[X1_SITES]);
        if (active && !seed && !mode) {
            REQUIRE(c[X1_SITES] && c[cas ? X1_CAS : X1_FIELD_READ] == 1);
            if (cas) REQUIRE(res->words[0] == ((ordering & 1) ? 7 : 12));
            else REQUIRE(r->exit.x[5] == DATA + 16);
        }
        if (active && !seed && cas && mode == 1) REQUIRE(c[X1_COLLISION] == 1);
        if (active && !seed && cas && (mode == 2 || mode == 4)) REQUIRE(c[X1_MEMORY_EXIT] == 1);
        OK(uc_close(uc));
    }
    REQUIRE(!memcmp(results, results + 1, sizeof(FieldResult)));
}

static void replace_field_tail(void) {
    // Only the displacement in the look-ahead LDR changes. The entry block
    // must stop using its old native body even when its own bytes are intact.
    const uint32_t code[] = {0xf94004a6, 0xea26005f, 0x54000080,
                             0xf94000a5, 0xb5ffff85, 0xd2800024};
    const uint64_t data[] = {DATA + 16, 1, 0, 3};
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    OK(uc_mem_write(uc, DATA, data, sizeof data));
    put(uc, R2, 3);
    for (unsigned i = 0; i < 2; ++i) {
        if (i) {
            const uint32_t ldr = 0xf94008a5; // LDR X5,[X5,#16]
            OK(uc_mem_write(uc, CODE + 12, &ldr, sizeof ldr));
            OK(uc_ctl_remove_cache(uc, CODE + 12, CODE + 16));
        }
        put(uc, R0 + 5, DATA);
        OK(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
        REQUIRE(get(uc, R0 + 5) == (i ? 0 : DATA + 16));
        uint64_t c[X1_COUNT];
        iuwp_x1_counters(uc, c);
        REQUIRE(c[X1_FIELD_READ] == i + 1);
    }
    OK(uc_close(uc));
}

static void second_destination(void) {
    uint32_t code[] = {0xd61f0020, 0xd2800020, 0x14000005, 0xd2800040,
                       0x14000003, 0xd2800060, 0x14000001}; // BR X1, three return values
    uc_engine *uc = open_engine(PAGE, code, sizeof code);
    iuwp_enable_identity_ram(uc);
    for (int pass = 0; pass < 4; ++pass) {
        if (pass == 2) {
            uint32_t change = 0xd2800100; // MOV X0,#8
            OK(uc_mem_write(uc, CODE + 12, &change, sizeof change));
            OK(uc_ctl_remove_cache(uc, CODE + 12, CODE + 16));
        }
        for (unsigned i = 0; i < 3; ++i) {
            put(uc, R1, CODE + 4 + 8 * i);
            OK(uc_emu_start(uc, CODE, CODE + sizeof code, 0, 0));
            REQUIRE(get(uc, R0) == (i == 1 && pass >= 2 ? 8 : 1 + i));
        }
    }
    uint64_t c[X1_COUNT];
    iuwp_x1_counters(uc, c);
    REQUIRE(c[X1_SECOND_LINK] >= 2);
    OK(uc_close(uc));
}

extern uc_err iuwp_paged_unmap(uc_engine *, uint64_t, uint64_t);
extern uc_err iuwp_paged_protect(uc_engine *, uint64_t, uint64_t, uint32_t);
extern void iuwp_rearm_write(uc_engine *, uint64_t, uint64_t);

static bool bad_access(uc_engine *uc, uc_mem_type type, uint64_t address,
                       int size, int64_t value, void *opaque) {
    (void)uc; (void)value;
    REQUIRE(address == DATA && size == 8);
    REQUIRE(type == UC_MEM_WRITE_PROT || type == UC_MEM_WRITE_UNMAPPED);
    ++*(unsigned *)opaque;
    return false;
}

static void observe_write(uc_engine *uc, uc_mem_type type, uint64_t address,
                          int size, int64_t value, void *opaque) {
    (void)uc; (void)value;
    REQUIRE(address == DATA && size == 8 && type == UC_MEM_WRITE);
    ++*(unsigned *)opaque;
}

static void write_guards(bool observe, bool executable) {
    const uint32_t store[] = {0xf9000040, 0xf9000041}; // STR X0,[X2] then STR X1,[X2]
    uc_engine *uc = open_engine(PAGE, store, sizeof store);
    iuwp_enable_identity_ram(uc);
    if (executable) OK(iuwp_paged_protect(uc, DATA, PAGE, UC_PROT_ALL));
    unsigned faults = 0, writes = 0;
    uc_hook bad, good;
    OK(uc_hook_add(uc, &bad, UC_HOOK_MEM_INVALID, bad_access, &faults, 1, 0));
    if (observe) OK(uc_hook_add(uc, &good, UC_HOOK_MEM_WRITE, observe_write, &writes, 1, 0));
    put(uc, R2, DATA);
    put(uc, R0, 71);
    put(uc, R1, 72);
    for (unsigned i = 0; i < 2; ++i) {
        if (i) iuwp_rearm_write(uc, DATA, PAGE);
        OK(uc_emu_start(uc, CODE, CODE + sizeof store, 0, 0));
        uint64_t data, c[X1_COUNT];
        OK(uc_mem_read(uc, DATA, &data, sizeof data));
        REQUIRE(data == 72 && !faults && writes == (observe ? 2 * (i + 1) : 0));
        iuwp_x1_counters(uc, c);
        if (observe || executable) REQUIRE(!c[X1_WRITABLE]);
        else REQUIRE(c[X1_WRITABLE] >= i + 1);
    }
    OK(iuwp_paged_protect(uc, DATA, PAGE, UC_PROT_READ));
    REQUIRE(uc_emu_start(uc, CODE, CODE + sizeof store, 0, 0) == UC_ERR_WRITE_PROT);
    REQUIRE(faults == 1);
    OK(iuwp_paged_unmap(uc, DATA, PAGE));
    REQUIRE(uc_emu_start(uc, CODE, CODE + sizeof store, 0, 0) == UC_ERR_WRITE_UNMAPPED);
    REQUIRE(faults == 2);
    OK(uc_close(uc));
}

static unsigned check_fields(void) {
    const uint32_t seeds[] = {0, 0x7ffc, 0x7ff9, 0x7ffe0000, 0x7ffd0000};
    unsigned n = 0;
    for (unsigned mode = 0; mode < 8; ++mode)
        for (unsigned j = 0; j < sizeof seeds / sizeof *seeds; ++j)
            for (unsigned kind = 0; kind < 5; ++kind) {
                field_case(kind != 4, mode, kind, seeds[j]);
                ++n;
            }
    replace_field_tail();
    second_destination();
    write_guards(false, false);
    write_guards(true, false);
    write_guards(false, true);
    return n;
}

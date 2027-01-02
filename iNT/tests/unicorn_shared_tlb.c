#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);
extern void iuwp_rearm_write(uc_engine *, uint64_t, uint64_t);
extern void iuwp_enable_identity_ram(uc_engine *);
extern uc_err iuwp_paged_unmap(uc_engine *, uint64_t, uint64_t);
extern uc_err iuwp_paged_protect(uc_engine *, uint64_t, uint64_t, uint32_t);

enum { CODE = 0x100000, DATA = 0x200000, PAGE = 16384, PAGES = 1024 };

static void check(uc_err status) {
    if (status != UC_ERR_OK) {
        fprintf(stderr, "%s\n", uc_strerror(status));
        exit(1);
    }
}

static bool fill(uc_engine *uc, uint64_t address, uc_mem_type access,
                 uc_tlb_entry *entry, void *context) {
    (void)uc;
    if (access == UC_MEM_READ) ++*(unsigned *)context;
    entry->paddr = address;
    entry->perms = UC_PROT_ALL;
    return true;
}

/* Follow a chain of pointers across 16 KiB pages without guest syscalls. */
static void traverse(uc_engine *uc, uint64_t steps) {
    uint64_t start = DATA, result;
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &start));
    check(uc_reg_write(uc, UC_ARM64_REG_X1, &steps));
    check(uc_emu_start(uc, CODE, CODE + 12, 0, 0));
    check(uc_reg_read(uc, UC_ARM64_REG_X0, &result));
    if (result != DATA + (steps % PAGES) * PAGE) exit(2);
}

/* Use the virtual TLB's full data permissions. A writable non-executable
 * page can enter the direct store path after the first checked write. */
static bool fill_data(uc_engine *uc, uint64_t address, uc_mem_type access,
                      uc_tlb_entry *entry, void *context) {
    (void)uc;
    if (access == UC_MEM_WRITE) ++*(unsigned *)context;
    entry->paddr = address & UINT64_C(0x00ffffffffffffff);
    entry->perms = address < DATA ? UC_PROT_EXEC : UC_PROT_READ | UC_PROT_WRITE;
    return true;
}

static uc_err store(uc_engine *uc, uint64_t address, uint64_t value) {
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &address));
    check(uc_reg_write(uc, UC_ARM64_REG_X1, &value));
    return uc_emu_start(uc, CODE, CODE + 4, 0, 0);
}

static void verify_writes(void) {
    uc_engine *uc;
    uc_hook hook;
    unsigned writes = 0;
    const uint32_t code = 0xf9000001; /* str x1, [x0] */
    const uint64_t other = DATA + 4096ull * PAGE;
    const unsigned rw = UC_PROT_READ | UC_PROT_WRITE;
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_page_size(uc, PAGE));
    check(uc_ctl_tlb_mode(uc, UC_TLB_VIRTUAL));
    check(uc_hook_add(uc, &hook, UC_HOOK_TLB_FILL, fill_data, &writes, 1, 0));
    check(uc_mem_map(uc, CODE, PAGE, rw));
    check(uc_mem_write(uc, CODE, &code, sizeof code));
    check(uc_mem_protect(uc, CODE, PAGE, UC_PROT_READ | UC_PROT_EXEC));
    check(uc_mem_map(uc, DATA, PAGE, rw));
    check(uc_mem_map(uc, other, PAGE, rw));
    iuwp_attach_budget(uc, 0, DATA, other + PAGE, true);
    for (unsigned i = 0; i < 2; ++i) {
        check(uc_ctl_flush_tlb(uc));
        writes = 0;
        check(store(uc, DATA, 10));
        check(store(uc, other, 20));
        check(store(uc, DATA, 30));
        if (writes != 2) exit(5);
    }
    /* One page may have both a tagged and a plain writable translation.
     * Rearm both without evicting an unrelated page in the same slot. */
    const uint64_t tagged = DATA | UINT64_C(0xab00000000000000);
    check(store(uc, tagged, 30));
    if (writes != 3) exit(11);
    iuwp_rearm_write(uc, DATA, PAGE);
    check(store(uc, other, 20));
    if (writes != 3) exit(12);
    check(store(uc, DATA, 30));
    check(store(uc, tagged, 30));
    if (writes != 5) exit(13);
    /* Keep the virtual entry writable. Physical protection must still win. */
    check(uc_mem_protect(uc, DATA, PAGE, UC_PROT_READ));
    check(uc_ctl_flush_tlb(uc));
    if (store(uc, DATA, 40) != UC_ERR_WRITE_PROT) exit(6);
    uint64_t value;
    check(uc_mem_read(uc, DATA, &value, sizeof value));
    if (value != 30) exit(7);
    check(uc_mem_unmap(uc, DATA, PAGE));
    check(uc_ctl_flush_tlb(uc));
    if (store(uc, DATA, 50) != UC_ERR_WRITE_UNMAPPED) exit(8);
    check(uc_mem_map(uc, DATA, PAGE, rw));
    check(uc_ctl_flush_tlb(uc));
    check(store(uc, DATA, 60));
    check(uc_mem_read(uc, DATA, &value, sizeof value));
    if (value != 60) exit(9);
    check(uc_mem_read(uc, other, &value, sizeof value));
    if (value != 20) exit(10);
    check(uc_close(uc));
    puts("virtual TLB stores, conflicting slots, flush, write protection and remap passed");
}

static unsigned fills;
enum { SCRATCH = DATA + PAGE, CACHE = 0x10000000 };
static bool identity_fill(uc_engine *uc, uint64_t address, uc_mem_type access,
                          uc_tlb_entry *entry, void *context) {
    (void)uc;
    (void)context;
    if (access == UC_MEM_READ) ++fills;
    address &= UINT64_C(0x00ffffffffffffff);
    entry->paddr = address == CACHE ? CACHE + PAGE : address;
    entry->perms = address == CODE ? UC_PROT_EXEC : UC_PROT_READ | UC_PROT_WRITE;
    return true;
}

static uc_err load(uc_engine *uc, uint64_t address, uint64_t expected) {
    uint64_t got;
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &address));
    uc_err result = uc_emu_start(uc, CODE + 4, CODE + 8, 0, 0);
    if (!result) {
        check(uc_reg_read(uc, UC_ARM64_REG_X1, &got));
        if (got != expected) exit(15);
    }
    return result;
}

/* Grow the active MMU before compiling the actual load/store blocks.
 * Reuse the same guest loop across two table reallocations. */
static void warm_data(uc_engine *uc) {
    const uint64_t base = UINT64_C(0x200000000);
    const uint32_t loop[] = {
        0xf9400002, // ldr x2,[x0]
        0x91401000, // add x0,x0,#4,lsl #12
        0xf1000421, // subs x1,x1,#1
        0x54ffffa1, // b.ne .-12
    };
    check(uc_mem_write(uc, CODE + 64, loop, sizeof loop));
    check(uc_mem_map(uc, base, 2 * PAGES * PAGE, UC_PROT_READ | UC_PROT_WRITE));
    for (uint64_t pages = 256; pages <= 2 * PAGES; pages *= 8) {
        uint64_t end;
        check(uc_reg_write(uc, UC_ARM64_REG_X0, &base));
        check(uc_reg_write(uc, UC_ARM64_REG_X1, &pages));
        check(uc_emu_start(uc, CODE + 64, CODE + 64 + sizeof loop, 0, 0));
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &end));
        if (end != base + pages * PAGE) exit(29);
        check(uc_ctl_flush_tlb(uc));
    }
    check(uc_mem_unmap(uc, base, 2 * PAGES * PAGE));
}

static void verify_identity_data(bool warm) {
    uc_engine *uc;
    uc_hook hook;
    const uint32_t code[] = {
        0xf9000001, 0xf9400001, /* str, ldr x1, [x0] */
        0xc8a07c41,             /* cas x0,x1,[x2] */
    };
    const unsigned rw = UC_PROT_READ | UC_PROT_WRITE;
    const uint64_t tagged = SCRATCH | UINT64_C(0xab00000000000000);
    uint64_t *backing = calloc(2, PAGE);
    if (!backing) exit(16);
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_page_size(uc, PAGE));
    check(uc_ctl_set_cpu_model(uc, UC_CPU_ARM64_MAX));
    check(uc_ctl_tlb_mode(uc, UC_TLB_VIRTUAL));
    check(uc_hook_add(uc, &hook, UC_HOOK_TLB_FILL, identity_fill, NULL, 1, 0));
    check(uc_mem_map(uc, CODE, PAGE, UC_PROT_ALL));
    check(uc_mem_write(uc, CODE, code, sizeof code));
    check(uc_mem_map(uc, DATA, PAGE, rw));
    iuwp_attach_budget(uc, 0, CACHE, CACHE + 2 * PAGE, true);
    iuwp_enable_identity_ram(uc);
    if (warm) warm_data(uc);
    fills = 0;
    check(load(uc, DATA, 0));
    check(uc_mem_map_ptr(uc, SCRATCH, 2 * PAGE, rw, backing));
    check(load(uc, DATA, 0));
    if (fills != 1) exit(17);
    check(store(uc, tagged, 1));
    check(store(uc, SCRATCH, 2));
    check(store(uc, tagged + PAGE, 3));
    check(load(uc, SCRATCH + PAGE, 3));
    check(iuwp_paged_unmap(uc, SCRATCH, 2 * PAGE));
    unsigned before = fills;
    check(load(uc, DATA, 0));
    if (fills != before) exit(18);
    if (load(uc, tagged, 2) != UC_ERR_READ_UNMAPPED) exit(19);
    if (store(uc, tagged + PAGE, 4) != UC_ERR_WRITE_UNMAPPED) exit(20);
    check(uc_mem_map(uc, SCRATCH, 2 * PAGE, UC_PROT_READ));
    check(load(uc, tagged, 0));
    if (store(uc, SCRATCH, 5) != UC_ERR_WRITE_PROT) exit(21);
    if (backing[0] != 2 || backing[PAGE / sizeof *backing] != 3) exit(22);
    free(backing);
    /* A split can relocate the untouched half. Recheck tagged aliases. */
    check(load(uc, tagged + PAGE, 0));
    check(iuwp_paged_unmap(uc, SCRATCH, PAGE));
    check(load(uc, tagged + PAGE, 0));
    check(iuwp_paged_unmap(uc, SCRATCH + PAGE, PAGE));
    /* A 128 KiB allocation must not evict adjacent data. Both the
     * ordinary and tagged translations must lose write permission. */
    check(load(uc, DATA, 0)); /* Refill after the split above. */
    before = fills;
    check(uc_mem_map(uc, SCRATCH, 8 * PAGE, rw));
    check(load(uc, DATA, 0));
    if (fills != before) exit(24);
    check(store(uc, tagged, 11));
    check(store(uc, SCRATCH, 12));
    check(store(uc, tagged + 7 * PAGE, 13));
    check(iuwp_paged_protect(uc, SCRATCH, 8 * PAGE, UC_PROT_READ));
    before = fills;
    check(load(uc, DATA, 0));
    if (fills != before) exit(25);
    if (store(uc, tagged, 14) != UC_ERR_WRITE_PROT ||
        store(uc, SCRATCH, 15) != UC_ERR_WRITE_PROT ||
        store(uc, tagged + 7 * PAGE, 16) != UC_ERR_WRITE_PROT) exit(26);
    check(load(uc, SCRATCH, 12));
    check(load(uc, tagged + 7 * PAGE, 13));
    check(iuwp_paged_protect(uc, SCRATCH, 8 * PAGE, rw));
    check(store(uc, tagged + 7 * PAGE, 17));
    check(load(uc, SCRATCH + 7 * PAGE, 17));
    before = fills;
    check(iuwp_paged_unmap(uc, SCRATCH, 8 * PAGE));
    check(load(uc, DATA, 0));
    if (fills != before) exit(27);
    if (load(uc, tagged + 7 * PAGE, 17) != UC_ERR_READ_UNMAPPED) exit(28);
    /* Non-identity data lives in the dyld interval. Its virtual index is
     * different from the physical page being retired. */
    check(uc_mem_map(uc, CACHE + PAGE, PAGE, rw));
    check(store(uc, CACHE, 7));
    check(load(uc, CACHE, 7));
    check(iuwp_paged_unmap(uc, CACHE + PAGE, PAGE));
    if (load(uc, CACHE, 7) != UC_ERR_READ_UNMAPPED) exit(23);
    const uint64_t collision = DATA + UINT64_C(16384) * PAGE;
    check(uc_mem_map(uc, collision, PAGE, rw));
    check(store(uc, DATA, 100));
    check(store(uc, collision, 200));
    check(load(uc, DATA, 100));
    check(load(uc, collision, 200));
    check(uc_ctl_flush_tlb(uc));
    check(load(uc, collision, 200));
    check(load(uc, DATA, 100));
    for (unsigned i = 0; i < 2; ++i) {
        uint64_t expected = 100, desired = 101, at = DATA;
        check(uc_reg_write(uc, UC_ARM64_REG_X0, &expected));
        check(uc_reg_write(uc, UC_ARM64_REG_X1, &desired));
        check(uc_reg_write(uc, UC_ARM64_REG_X2, &at));
        check(uc_emu_start(uc, CODE + 8, CODE + 12, 0, 0));
        check(uc_reg_read(uc, UC_ARM64_REG_X0, &expected));
        if (expected != 100 + i) exit(30);
        check(load(uc, DATA, 101));
    }
    check(load(uc, collision, 200));
    check(uc_close(uc));
    puts("identity data TLB retention, alias invalidation, split and dyld fallback passed");
}

int main(void) {
    verify_identity_data(false);
    verify_identity_data(true);
    verify_writes();
    uc_engine *uc;
    uc_hook hook;
    unsigned reads = 0;
    const uint32_t code[] = {
        0xf9400000, /* ldr x0, [x0] */
        0xf1000421, /* subs x1, x1, #1 */
        0x54ffffc1, /* b.ne CODE */
    };
    check(uc_open(UC_ARCH_ARM64, UC_MODE_ARM, &uc));
    check(uc_ctl_set_page_size(uc, PAGE));
    check(uc_ctl_tlb_mode(uc, UC_TLB_VIRTUAL));
    check(uc_hook_add(uc, &hook, UC_HOOK_TLB_FILL, fill, &reads, 1, 0));
    check(uc_mem_map(uc, CODE, PAGE, UC_PROT_ALL));
    check(uc_mem_write(uc, CODE, code, sizeof(code)));
    check(uc_mem_map(uc, DATA, PAGE * PAGES, UC_PROT_READ | UC_PROT_WRITE));
    for (unsigned i = 0; i < PAGES; ++i) {
        uint64_t next = DATA + ((i + 1) % PAGES) * PAGE;
        check(uc_mem_write(uc, DATA + i * PAGE, &next, sizeof(next)));
    }
    iuwp_attach_budget(uc, 0, DATA, DATA + PAGES * PAGE, true);
    traverse(uc, 192);
    check(uc_ctl_flush_tlb(uc));
    reads = 0;
    traverse(uc, 128 * PAGES);
    printf("data refills for 128 passes: %u\n", reads);
    /* One compulsory refill per data page, then the whole chain fits. */
    if (reads != PAGES) return 4;
    /* A second chain segment 64 MiB away collides at every slot in a
     * 4096-entry table. The preceding traversal established a busy MMU
     * mode. A flush can grow it without invalidating a live translation. */
    const uint64_t second = DATA + UINT64_C(4096) * PAGE;
    check(uc_mem_map(uc, second, PAGE * PAGES, UC_PROT_READ | UC_PROT_WRITE));
    for (unsigned i = 0; i < PAGES; ++i) {
        uint64_t peer = second + i * PAGE;
        uint64_t next = DATA + ((i + 1) % PAGES) * PAGE;
        check(uc_mem_write(uc, DATA + i * PAGE, &peer, sizeof(peer)));
        check(uc_mem_write(uc, peer, &next, sizeof(next)));
    }
    check(uc_ctl_flush_tlb(uc));
    reads = 0;
    traverse(uc, 16 * PAGES);
    printf("data refills for 8 paired passes: %u\n", reads);
    if (reads != 2 * PAGES) return 14;
    /* An unmapped address must no longer use the old backing. */
    check(uc_mem_unmap(uc, DATA, PAGE));
    check(uc_ctl_flush_tlb(uc));
    uint64_t start = DATA;
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &start));
    if (uc_emu_start(uc, CODE, CODE + 4, 0, 0) != UC_ERR_READ_UNMAPPED) return 3;
    check(uc_close(uc));
    return 0;
}

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unicorn/unicorn.h>

extern uint32_t *iuwp_attach_budget(uc_engine *, uint32_t, uint64_t, uint64_t, bool);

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

int main(void) {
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
    /* An unmapped address must no longer use the old backing. */
    check(uc_mem_unmap(uc, DATA, PAGE));
    check(uc_ctl_flush_tlb(uc));
    uint64_t start = DATA;
    check(uc_reg_write(uc, UC_ARM64_REG_X0, &start));
    if (uc_emu_start(uc, CODE, CODE + 4, 0, 0) != UC_ERR_READ_UNMAPPED) return 3;
    check(uc_close(uc));
    return 0;
}

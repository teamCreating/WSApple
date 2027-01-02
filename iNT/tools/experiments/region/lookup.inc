/* SPDX-License-Identifier: GPL-2.0-or-later
 * X1 lookup region. The entry LDP and CMP have already been lowered by
 * the normal A64 frontend. Specialize the taken B.NE edge when it leads
 * to a CBZ and a bounded compare/back-edge on the same executable page.
 * No guest address, register assignment or image identity is baked in.
 */
typedef struct {
    uint64_t head, tail;
    unsigned key, cursor, bound;
} LookupRegion;

static bool lookup_region_decode(DisasContext *s, uint64_t tail, LookupRegion *r)
{
    uc_engine *uc = s->uc; /* TARGET_PAGE_MASK is a per-engine property. */
    TCGContext *tcg = uc->tcg_ctx;
    TranslationBlock *tb = s->base.tb;
    CPUState *cpu = s->uc->cpu;
    uint64_t branch = s->pc_curr;
    if (s->base.num_insns < 3 || s->iuwp_cmp_next != s->base.num_insns ||
        !s->iuwp_cmp_sf || s->iuwp_cmp_rm < 0 || tail <= branch ||
        ((tb->pc ^ (tail + 11)) & TARGET_PAGE_MASK) ||
        !tcg->iuwp_entry_poll || !s->uc->iuwp_identity_ram || !iuwp_pair_q(s) ||
        s->base.singlestep_enabled || s->ss_active || s->btype || s->sctlr_b ||
        tcg->native_in || tcg->native_out || s->uc->iuwp_dispatch_stats ||
        (tb->cflags & (CF_NOCACHE | CF_LAST_IO | CF_USE_ICOUNT | CF_PARALLEL)) ||
        HOOK_EXISTS(s->uc, UC_HOOK_CODE) || HOOK_EXISTS(s->uc, UC_HOOK_BLOCK) ||
        HOOK_EXISTS(s->uc, UC_HOOK_TCG_OPCODE) || HOOK_EXISTS(s->uc, UC_HOOK_MEM_FETCH))
        return false;

    /* Read only the already resident plain instruction page. The extra
     * bytes become invalidation dependencies, never extra entry charges. */
    CPUARMState *env = cpu->env_ptr;
    const uint8_t *p = tlb_vaddr_to_host(env, branch, MMU_INST_FETCH,
                                         cpu_mmu_index(env, true));
    if (!p) return false;
    uint32_t load = ldl_le_p(p - 8);
    if ((load & 0xffc00000u) != 0xa8c00000u) return false; /* LDP X post */
    unsigned cursor = (load >> 5) & 31, key = s->iuwp_cmp_rn;
    if (cursor == 31 || (key != (load & 31) && key != ((load >> 10) & 31)))
        return false;
    p += tail - branch;
    uint32_t test = ldl_le_p(p), cmp = ldl_le_p(p + 4), back = ldl_le_p(p + 8);
    if ((test & 0xff00001fu) != (0xb4000000u | key) ||
        (cmp & 0xffe0ffffu) != (0xeb00001fu | (cursor << 5)) ||
        ((cmp >> 16) & 31) == 31 ||
        (back & 0xff00001fu) != 0x54000002u ||
        tail + 8 + sextract32(back, 5, 19) * 4 != branch - 8)
        return false;
    for (unsigned i = 0; i < 3; ++i) {
        if (uc_addr_is_exit(s->uc, tail + 4 * i) ||
            cpu_breakpoint_test(cpu, tail + 4 * i, ~0)) return false;
    }
    *r = (LookupRegion){branch - 8, tail, key, cursor, (cmp >> 16) & 31};
    return true;
}

static void lookup_region_count(TCGContext *tcg, unsigned slot)
{
    if (!tcg->lookup_profile) return;
    TCGv_ptr p = tcg_const_ptr(tcg, &tcg->lookup_counts[slot]);
    TCGv_i64 v = tcg_temp_new_i64(tcg);
    tcg_gen_ld_i64(tcg, v, p, 0);
    tcg_gen_addi_i64(tcg, v, v, 1);
    tcg_gen_st_i64(tcg, v, p, 0);
    tcg_temp_free_i64(tcg, v);
    tcg_temp_free_ptr(tcg, p);
}

/* Two extra block entries consume one and two instructions. Neither may
 * cross a poll boundary. On a failed guard, leave the counters and flags
 * untouched and execute the original CBZ at its own PC. */
static bool lookup_region_emit(DisasContext *s, uint64_t tail)
{
    LookupRegion r;
    if (!lookup_region_decode(s, tail, &r)) return false;
    TCGContext *tcg = s->uc->tcg_ctx;
    s->base.tb->lookup_span = r.tail + 12 - s->base.tb->pc;
    tcg->lookup_profile = getenv("IUWP_REGION_STATS") != NULL;
    if (tcg->lookup_profile) tcg->lookup_counts[0]++;
    lookup_region_count(tcg, 1);

    TCGLabel *slow = gen_new_label(tcg), *wrap = gen_new_label(tcg);
    tcg_gen_brcondi_i64(tcg, TCG_COND_EQ, cpu_reg(s, r.key), 0, slow);
    const intptr_t budget = (intptr_t)offsetof(ArchCPU, neg.iuwp_budget) -
                            (intptr_t)offsetof(ArchCPU, env);
    const intptr_t stop = (intptr_t)offsetof(ArchCPU, neg.icount_decr.u16.high) -
                          (intptr_t)offsetof(ArchCPU, env);
    TCGv_i32 next = tcg_temp_local_new_i32(tcg);
    TCGv_i32 guard = tcg_temp_new_i32(tcg);
    tcg_gen_ld_i32(tcg, next, tcg->cpu_env, budget);
    tcg_gen_addi_i32(tcg, next, next, (2u << 16) | 3);
    tcg_gen_ld16u_i32(tcg, guard, tcg->cpu_env, stop);
    tcg_gen_or_i32(tcg, guard, guard, next);
    tcg_gen_andi_i32(tcg, guard, guard, 0x80008000u);
    tcg_gen_brcondi_i32(tcg, TCG_COND_NE, guard, 0, slow);
    tcg_temp_free_i32(tcg, guard);
    tcg_gen_st_i32(tcg, next, tcg->cpu_env, budget);
    tcg_temp_free_i32(tcg, next);
    lookup_region_count(tcg, 2);

    /* The compare replaces NZCV even on the wrap exit. No load, store,
     * helper or other potentially faulting guest operation is duplicated. */
    TCGv_i64 lhs = cpu_reg(s, r.cursor), rhs = cpu_reg(s, r.bound);
    TCGv_i64 diff = tcg_temp_new_i64(tcg);
    gen_sub_CC(tcg, 1, diff, lhs, rhs);
    tcg_temp_free_i64(tcg, diff);
    tcg_gen_brcond_i64(tcg, TCG_COND_LTU, lhs, rhs, wrap);
    gen_goto_tb(s, 1, r.head);
    gen_set_label(tcg, wrap);
    gen_a64_set_pc_im(tcg, r.tail + 12);
    tcg_gen_lookup_and_goto_ptr(tcg);
    gen_set_label(tcg, slow);
    gen_a64_set_pc_im(tcg, r.tail);
    tcg_gen_lookup_and_goto_ptr(tcg);
    return true;
}

void iuwp_region_counters(uc_engine *uc, uint64_t counts[3])
{
    TCGContext *tcg = uc->tcg_ctx;
    memcpy(counts, tcg->lookup_counts, sizeof(tcg->lookup_counts));
}

void iuwp_region_report(uc_engine *uc)
{
    TCGContext *tcg = uc->tcg_ctx;
    if (tcg && tcg->lookup_profile) {
        fprintf(stderr, "iNTRegion compiled=%" PRIu64 " taken=%" PRIu64 " fused=%" PRIu64 "\n",
                tcg->lookup_counts[0], tcg->lookup_counts[1], tcg->lookup_counts[2]);
    }
}

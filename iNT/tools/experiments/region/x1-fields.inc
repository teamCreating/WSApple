/* SPDX-License-Identifier: GPL-2.0-or-later
 * Compile the nonnegative reference-update arm and the next node of a
 * field-mask walk. No image, object layout or reference count ABI is
 * assumed. Leave the initial load and all exceptional cases to the CPU.
 */
static bool x1_field_region(DisasContext *s, unsigned cond, uint64_t taken)
{
    uc_engine *uc = s->uc;
    TCGContext *tcg = uc->tcg_ctx;
    TranslationBlock *tb = s->base.tb;
    X1Context *ctx = &tcg->lookup;
    bool cas = cond == 4; /* B.MI after ADDS */
    unsigned n = cas ? 4 : 2;
    uint64_t next = s->base.pc_next, end = next + n * 4;
    if ((cond != 0 && !cas) || s->base.num_insns < (cas ? 2 : 3) ||
        !tcg->iuwp_entry_poll || !uc->iuwp_identity_ram || !iuwp_pair_q(s) ||
        TARGET_PAGE_BITS != 14 || end < next || ((tb->pc ^ (end - 1)) & TARGET_PAGE_MASK) ||
        s->base.singlestep_enabled || s->ss_active || s->btype || s->sctlr_b ||
        tcg->native_in || tcg->native_out || uc->iuwp_dispatch_stats ||
        (tb->cflags & (CF_NOCACHE | CF_LAST_IO | CF_USE_ICOUNT | CF_PARALLEL | CF_COUNT_MASK)) ||
        HOOK_EXISTS(uc, UC_HOOK_EDGE_GENERATED) || HOOK_EXISTS(uc, UC_HOOK_CODE) ||
        HOOK_EXISTS(uc, UC_HOOK_BLOCK) || HOOK_EXISTS(uc, UC_HOOK_TCG_OPCODE) ||
        HOOK_EXISTS(uc, UC_HOOK_MEM_FETCH)) return false;

    CPUARMState *env = uc->cpu->env_ptr;
    const uint8_t *p = tlb_vaddr_to_host(env, s->pc_curr, MMU_INST_FETCH,
                                         cpu_mmu_index(env, true));
    if (!p) return false;
    uint32_t prev = ldl_le_p(p - 4);
    if (cas ? (prev & 0xffe0fc00u) != 0xab000000u : /* ADDS Xd,Xn,Xm */
              (prev & 0xffe0fc1fu) != 0xea20001fu)  /* BICS XZR,Xn,Xm */
        return false;
    uint32_t a = ldl_le_p(p + 4), b = ldl_le_p(p + 8);
    uint64_t hit;
    if (cas) {
        /* MOV scratch,saved / CAS{A,L,AL} scratch,desired,[addr] /
         * CMP scratch,saved / B.EQ. Never alias the scratch with a source. */
        unsigned tmp = a & 31, saved = (a >> 16) & 31, addr = (b >> 5) & 31;
        uint32_t j = ldl_le_p(p + 16);
        if (!dc_isar_feature(aa64_atomics, s) ||
            (a & 0xffe0ffe0u) != 0xaa0003e0u ||
            (b & 0xffa07c00u) != 0xc8a07c00u ||
            ((b >> 16) & 31) != tmp || (prev & 31) != (b & 31) ||
            ((prev >> 5) & 31) != saved || addr == 31 || saved == 31 ||
            tmp == 31 || tmp == addr || tmp == saved || tmp == (b & 31) ||
            (b & 31) == 31 || (b & 31) == saved ||
            ldl_le_p(p + 12) != (0xeb00001fu | (saved << 16) | (tmp << 5)) ||
            (j & 0xff00001fu) != 0x54000000u) return false;
        hit = next + 12 + sextract32(j, 5, 19) * 4;
    } else {
        /* LDR value,[node,#field] / BICS XZR,mask,value / B.EQ /
         * LDR node,[node,#next] / CBNZ node,head. Both offsets are decoded. */
        uint32_t load = ldl_le_p(p - 8);
        unsigned node = a & 31;
        hit = next + 4 + sextract32(b, 5, 19) * 4;
        if ((load & 0xffc00000u) != 0xf9400000u ||
            (load & 31) != ((prev >> 16) & 31) || ((load >> 5) & 31) != node ||
            node == 31 || (a & 0xffc003ffu) != (0xf9400000u | (node << 5) | node) ||
            (b & 0xff00001fu) != (0xb5000000u | node) ||
            hit != s->pc_curr - 8) return false;
    }

    X1Key k = x1_key(s);
    k.kind = cas ? X1_COMPARE_EXCHANGE : X1_FIELD;
    k.tlb = TLB_MASK_TABLE_OFS(get_mem_index(s));
    for (unsigned i = 0; i < n; ++i) {
        if (x1_visible(uc, next + i * 4)) return false;
        k.words[i] = ldl_le_p(p + 4 + i * 4);
    }
    ctx->current = x1_compile(ctx, &k, NULL);
    if (!ctx->current) return false;
    ctx->counts[X1_SITES]++;
    tb->lookup_span = end - tb->pc;

    TCGLabel *outer = gen_new_label(tcg), *slow = gen_new_label(tcg);
    TCGLabel *miss = gen_new_label(tcg);
    arm_gen_test_cc(tcg, cond, outer);
    TCGv_i32 result = x1_issue(tcg, ctx);
    tcg_gen_brcondi_i32(tcg, TCG_COND_EQ, result, X1_RETRY, slow);
    tcg_gen_brcondi_i32(tcg, TCG_COND_EQ, result, X1_MISS, miss);
    tcg_temp_free_i32(tcg, result);
    gen_goto_tb(s, 0, hit);
    gen_set_label(tcg, miss);
    x1_leave(tcg, end);
    gen_set_label(tcg, slow);
    x1_leave(tcg, next);
    gen_set_label(tcg, outer);
    gen_goto_tb(s, 1, taken);
    return true;
}

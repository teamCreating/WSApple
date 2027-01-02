/* SPDX-License-Identifier: GPL-2.0-or-later
 * One system session, one producer per section. Copy only straight-line integer bodies.
 * The engine still fetches and decodes each word and emits its own entry
 * poll, direct jumps, PC updates, fault metadata and exit pointers. */
enum { IUWP_NATIVE_BITS = 14 };
typedef struct IuwpNativeSlot {
    uint64_t pc;
    uint32_t flags, cflags;
    uint16_t count, length;
    uint32_t words[16];
    uint16_t ends[16];
    uint8_t body[256];
    uint8_t input, output; /* One-based guest GPRs, in the old tail padding. */
} IuwpNativeSlot;

/* A cold reader only needs the 64 KiB directory for negative probes.
 * The nonzero tag publishes a single immutable record. It is a filter,
 * never a substitute for checking the PC, mode and every guest word. */
typedef struct IuwpNativeSection {
    uint32_t tags[1u << IUWP_NATIVE_BITS];
    IuwpNativeSlot slots[1u << IUWP_NATIVE_BITS];
} IuwpNativeSection;

size_t iuwp_native_bytes(void)
{
    return sizeof(IuwpNativeSection);
}

void iuwp_native_attach(uc_engine *uc, const void *reader, void *writer, uint64_t stats[2])
{
    TCGContext *s = uc->tcg_ctx;
    s->native_in = reader;
    s->native_out = writer;
    s->native_stats = stats;
    s->native_peer_stats = NULL;
}

/* Each input is a read-only mapping of a different host's section. No
 * reader ever takes a lock, writes a counter into a slot, or waits for a producer. */
void iuwp_native_peers(uc_engine *uc, const void *early, const void *proxy, uint64_t hits[2])
{
    TCGContext *s = uc->tcg_ctx;
    s->native_peers[0] = early;
    s->native_peers[1] = proxy;
    s->native_peer_stats = hits;
}

static unsigned iuwp_native_index(uint64_t pc)
{
    return ((pc >> 2) * UINT64_C(0x9e3779b97f4a7c15)) >> (64 - IUWP_NATIVE_BITS);
}

static uint32_t iuwp_native_tag(TCGContext *s, TranslationBlock *tb)
{
    uint32_t tag = (uint32_t)(tb->pc >> 2) ^ s->native_words[0];
#ifdef IUWP_FORWARD_REGISTERS
    tag ^= 0x80000000u; /* Keep legacy readers away from RBX-dependent bodies. */
#endif
    return tag ? tag : 1;
}

static bool iuwp_native_eligible(TCGContext *s, TranslationBlock *tb)
{
    unsigned count = tb->icount;
    if (!s->iuwp_entry_poll || !s->uc->iuwp_budget || !s->uc->iuwp_local_stop ||
        !count || count > ARRAY_SIZE(s->native_words) || tb->size != count * 4 ||
        count != s->native_count || (tb->cflags & (CF_NOCACHE | CF_LAST_IO | CF_USE_ICOUNT)) ||
        (s->native_words[count - 1] & 0x7c000000u) != 0x14000000u ||
        HOOK_EXISTS(s->uc, UC_HOOK_CODE) || HOOK_EXISTS(s->uc, UC_HOOK_BLOCK) ||
        HOOK_EXISTS(s->uc, UC_HOOK_TCG_OPCODE) || HOOK_EXISTS(s->uc, UC_HOOK_MEM_FETCH))
        return false;
    return true;
}

/* Check the instructions and local IR only for an available publication
 * slot or an exact match. Both callers already checked the block shape. */
static bool iuwp_native_candidate(TCGContext *s, TranslationBlock *tb)
{
    for (unsigned i = 0; i + 1 < tb->icount; i++) {
        uint32_t w = s->native_words[i];
        if ((w & 0x1f000000u) != 0x10000000u && /* ADR, ADRP */
            (w & 0x3f800000u) != 0x11000000u && /* ADD, SUB immediate */
            (w & 0x1f800000u) != 0x12800000u && /* MOVN, MOVZ, MOVK */
            (w & 0x3f200000u) != 0x0b000000u && /* ADD, SUB shifted */
            !((w & 0x1f000000u) == 0x0a000000u && ((w >> 29) & 3) != 3))
            return false;
    }
    TCGOp *op;
    QTAILQ_FOREACH(op, &s->ops, link) {
        if (op->opc == INDEX_op_goto_tb) return op->args[0] == 0;
        if (op->opc == INDEX_op_call || op->opc == INDEX_op_exit_tb) return false;
    }
    return false;
}

static void iuwp_native_publish(TCGContext *s, TranslationBlock *tb, size_t start)
{
    if (s->native_end <= start || s->native_relative || !iuwp_native_eligible(s, tb)) return;
    unsigned index = iuwp_native_index(tb->pc);
    uint32_t *tag = &s->native_out->tags[index];
    IuwpNativeSlot *slot = &s->native_out->slots[index];
    size_t length = s->native_end - start;
    if (length > sizeof(slot->body) || __atomic_load_n(tag, __ATOMIC_RELAXED) ||
        !iuwp_native_candidate(s, tb)) return;
    for (unsigned i = 0; i < tb->icount; i++) {
        if (s->gen_insn_data[i][0] != tb->pc + 4 * i) return;
        for (unsigned j = 1; j < TARGET_INSN_START_WORDS; j++)
            if (s->gen_insn_data[i][j]) return;
        if (i + 1 < tb->icount) {
            size_t end = s->gen_insn_end_off[i];
            if (end < start || end > s->native_end) return;
            slot->ends[i] = end - start;
        }
    }
    slot->flags = tb->flags;
    slot->cflags = tb->cflags;
    slot->pc = tb->pc;
    slot->count = tb->icount;
    slot->length = length;
#ifdef IUWP_FORWARD_REGISTERS
    slot->input = tb->iuwp_input;
    slot->output = tb->iuwp_output[0];
#else
    slot->input = slot->output = 0;
#endif
    memcpy(slot->words, s->native_words, tb->size);
    memcpy(slot->body, s->code_buf + start, length);
    __atomic_store_n(tag, iuwp_native_tag(s, tb), __ATOMIC_RELEASE);
    s->native_stats[0]++;
}

static const IuwpNativeSlot *iuwp_native_match(TCGContext *s, TranslationBlock *tb,
                                              const IuwpNativeSection *section,
                                              unsigned index, uint32_t tag)
{
    if (__atomic_load_n(&section->tags[index], __ATOMIC_ACQUIRE) != tag) return NULL;
    const IuwpNativeSlot *slot = &section->slots[index];
    if (slot->pc != tb->pc || slot->flags != tb->flags || slot->cflags != tb->cflags ||
        slot->count != tb->icount || !slot->length || slot->length > sizeof(slot->body) ||
        tb->size > sizeof(slot->words) || memcmp(slot->words, s->native_words, tb->size)) return NULL;
    return slot;
}

static int iuwp_native_replay(TCGContext *s, TranslationBlock *tb)
{
    if (!iuwp_native_eligible(s, tb)) return 0;
    unsigned index = iuwp_native_index(tb->pc);
    uint32_t tag = iuwp_native_tag(s, tb);
    const IuwpNativeSlot *slot = iuwp_native_match(s, tb, s->native_in, index, tag);
    uint64_t *peer_hit = NULL;
    if (!slot) {
        if (!s->native_peer_stats) return 0;
        for (unsigned i = 0; i < ARRAY_SIZE(s->native_peers); ++i) {
            if (!s->native_peers[i]) continue;
            slot = iuwp_native_match(s, tb, s->native_peers[i], index, tag);
            if (slot) {
                peer_hit = &s->native_peer_stats[i];
                break;
            }
        }
        if (!peer_hit) return 0;
    }
    if (!iuwp_native_candidate(s, tb)) return 0;

#ifdef IUWP_FORWARD_REGISTERS
    if (slot->input > 31 || slot->output > 31 ||
        tcg_regset_test_reg(s->reserved_regs, TCG_REG_RBX)) return 0;
#else
    if (slot->input || slot->output) return 0;
#endif
    s->code_buf = s->code_ptr = tb->tc.ptr;
    s->pool_labels = NULL;
#ifdef IUWP_FORWARD_REGISTERS
    tb->iuwp_output[0] = slot->output;
    if (slot->input) {
        tb->iuwp_input = slot->input;
        tcg_out_ld(s, TCG_TYPE_I64, TCG_REG_RBX, TCG_AREG0,
                   offsetof(CPUARMState, xregs) + (slot->input - 1) * 8);
        tb->iuwp_skip = tcg_current_code_size(s);
    }
#endif
    iuwp_emit_entry_poll(s, tb);
    unsigned start = tcg_current_code_size(s);
    memcpy(s->code_ptr, slot->body, slot->length);
    s->code_ptr += slot->length;
    /* The producer spilled all live guest state before goto_tb. Use the
     * ordinary backend for local jump alignment and exit relocation. */
    TCGArg args[3] = {0};
    const int constants[3] = {0};
    tcg_out_op(s, INDEX_op_goto_tb, args, constants);
    int64_t offset = sextract32(slot->words[tb->icount - 1], 0, 26) * 4;
    uint64_t dest = tb->pc + tb->size - 4 + offset;
    tcg_out_movi(s, TCG_TYPE_I64, TCG_REG_EAX, dest);
    tcg_out_st(s, TCG_TYPE_I64, TCG_REG_EAX, TCG_AREG0, offsetof(CPUARMState, pc));
    args[0] = (uintptr_t)tb;
    tcg_out_op(s, INDEX_op_exit_tb, args, constants);
    if ((void *)s->code_ptr > s->code_gen_highwater) return -1;
    for (unsigned i = 0; i < tb->icount; i++) {
        memset(s->gen_insn_data[i], 0, sizeof(s->gen_insn_data[i]));
        s->gen_insn_data[i][0] = tb->pc + 4 * i;
        s->gen_insn_end_off[i] = start + slot->ends[i];
    }
    s->gen_insn_end_off[tb->icount - 1] = tcg_current_code_size(s);
    /* Far poll callbacks use a local RIP-relative constant pool. */
    int result = tcg_out_pool_finalize(s);
    if (result < 0) return result;
    flush_icache_range((uintptr_t)s->code_buf, (uintptr_t)s->code_ptr);
    s->native_stats[1]++;
    if (peer_hit) (*peer_hit)++;
    return tcg_current_code_size(s);
}

/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Integer-only execution keeps its own switch and register allocation. The
 * PPC32 loop also uses constant register and address widths. */
#if PPC_FAST_INCLUDE_FP
static uint64_t ppc_fast_run_mixed(xxemul *e, uint64_t limit)
#elif defined(PPC_FAST_32)
static uint64_t ppc_fast_run_integer32(xxemul *e, uint64_t limit)
#else
static uint64_t ppc_fast_run_integer(xxemul *e, uint64_t limit)
#endif
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    xxemul_ppc_state *const r = &e->ppc;
    uint64_t *const gpr = r->gpr;
    const int little = ppc_little(e);
#ifdef PPC_FAST_32
    const int wide = 0, wide_registers = 0;
#else
    const int wide = e->decode_mode == 64;
    const int wide_registers = e->cpu_id == CDISASM_PPC_CPU_PPC64;
#endif
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    const uint64_t register_mask = wide_registers ? UINT64_MAX : UINT32_MAX;
    const unsigned mode = (unsigned)(wide | (little << 1) | (wide_registers << 2));
    uint64_t pc = r->pc, done = 0;
    ppc_fast_cache *cache;
#if PPC_FAST_INCLUDE_FP
    int default_fp = 0;
#endif

    if ((!wide_registers && e->cpu_id != CDISASM_PPC_CPU_PPC32) ||
        (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) ||
        !limit || !xxemul_linux_integer_begin(e, &view))
        return 0;
    cache = xxemul_risc_blocks(e, sizeof(*cache));
    if (!cache) return 0;
    if (cache->mode != mode) {
        memset(cache->block, 0, sizeof(cache->block));
        cache->mode = mode;
    }

    while (done < limit) {
        const uint8_t *start;
        ppc_fast_block *block;
        const ppc_fast_op *insn, *last;
        unsigned count;
        int full_page;
        if (pc & 3u) break;
        start = xxemul_linux_integer_fetch(e, &view, &code, pc, 4u);
        if (!start) break;
        full_page = (pc & ~UINT64_C(4095)) == code.tag && pc <= address_mask;
        block = &cache->block[((pc >> 2u) ^ (pc >> 11u) ^ (pc >> 17u)) & (PPC_FAST_BLOCK_SLOTS - 1u)];
        if (block->pc != pc || !block->count || (block->count > 1u && !full_page) || !ppc_fast_same_block(block, start)) {
            unsigned capacity = full_page ? (4096u - ((unsigned)pc & 4095u)) / 4u : 1u;
            if (capacity > PPC_FAST_BLOCK_LENGTH) capacity = PPC_FAST_BLOCK_LENGTH;
            ppc_fast_build(block, pc, start, capacity, little, wide && wide_registers);
        }
    execute_block:
        count = block->count;
        if (!count) break;

        insn = block->op;
        last = insn + (count < limit - done ? count : (unsigned)(limit - done));
        for (; insn != last; ++insn) {
            const unsigned d = insn->d, a = insn->a, b = insn->b;
            uint64_t value, address;
            switch (insn->kind) {
                case PPC_FAST_LI: value = insn->immediate; break;
                case PPC_FAST_ADDI: value = gpr[a] + insn->immediate; break;
                case PPC_FAST_MULLI: value = gpr[a] * insn->immediate; break;
                case PPC_FAST_SUBFIC: value = ppc_sum(e, ~gpr[a], insn->immediate, 1, 1, 0); break;
                case PPC_FAST_ADDIC: value = ppc_sum(e, gpr[a], insn->immediate, 0, 1, 0); break;
                case PPC_FAST_CMPI:
                case PPC_FAST_CMP:
                    compare(r, d, gpr[a], insn->kind == PPC_FAST_CMPI ? insn->immediate : gpr[b],
                            insn->flags & PPC_FAST_WIDE, insn->flags & PPC_FAST_SIGN);
                    /* Retire the compare by itself when the budget ends here. */
                    if ((insn->flags & PPC_FAST_COMPARE_BRANCH) && insn + 1 != last) {
                        ++insn;
                        goto branch_cr;
                    }
                    continue;
                case PPC_FAST_B:
                    value = insn->immediate;
                    goto branch;
                case PPC_FAST_BC_CR:
                branch_cr:
                    value = ((r->cr >> insn->a) & 1u) == insn->d ? insn->immediate : pc + 4u * count;
                    goto branch;
                case PPC_FAST_BC:
                case PPC_FAST_BCLR:
                case PPC_FAST_BCCTR: {
                    int take = 1;
                    if (!(d & 4u)) {
                        r->ctr = (r->ctr - 1u) & register_mask;
                        take = ((r->ctr & address_mask) != 0) != ((d & 2u) != 0);
                    }
                    take = take && ((d & 16u) || ((r->cr >> a) & 1u) == ((d >> 3) & 1u));
                    if (!take) value = pc + 4u * count;
                    else if (insn->kind == PPC_FAST_BCLR) value = r->lr & ~UINT64_C(3);
                    else if (insn->kind == PPC_FAST_BCCTR) value = r->ctr & ~UINT64_C(3);
                    else value = insn->immediate;
                    goto branch;
                }
                case PPC_FAST_RLW: value = ppc_turn_word(gpr[a], b) & insn->immediate; break;
                case PPC_FAST_RLW_INSERT:
                    value = (ppc_turn_word(gpr[a], b) & insn->immediate) | (gpr[d] & ~insn->immediate);
                    break;
                case PPC_FAST_RLW_VAR: value = ppc_turn_word(gpr[a], (unsigned)gpr[b] & 31u) & insn->immediate; break;
                case PPC_FAST_RLD: value = ppc_turn(gpr[a], b) & insn->immediate; break;
                case PPC_FAST_RLD_INSERT:
                    value = (ppc_turn(gpr[a], b) & insn->immediate) | (gpr[d] & ~insn->immediate);
                    break;
                case PPC_FAST_RLD_VAR: value = ppc_turn(gpr[a], (unsigned)gpr[b] & 63u) & insn->immediate; break;
                case PPC_FAST_ORI: value = gpr[a] | insn->immediate; break;
                case PPC_FAST_XORI: value = gpr[a] ^ insn->immediate; break;
                case PPC_FAST_ANDI: value = gpr[a] & insn->immediate; break;
                case PPC_FAST_ISEL:
                    value = (r->cr >> (unsigned)insn->immediate) & 1u ? (a ? gpr[a] : 0) : gpr[b];
                    break;
                case PPC_FAST_ADD: value = gpr[a] + gpr[b]; break;
                case PPC_FAST_SUBF: value = gpr[b] - gpr[a]; break;
                case PPC_FAST_NEG: value = 0u - gpr[a]; break;
                case PPC_FAST_ADDC: value = ppc_sum(e, gpr[a], gpr[b], 0, 1, 0); break;
                case PPC_FAST_ADDE: value = ppc_sum(e, gpr[a], gpr[b], (r->xer >> 29) & 1u, 1, 0); break;
                case PPC_FAST_SUBFC: value = ppc_sum(e, ~gpr[a], gpr[b], 1, 1, 0); break;
                case PPC_FAST_SUBFE: value = ppc_sum(e, ~gpr[a], gpr[b], (r->xer >> 29) & 1u, 1, 0); break;
                case PPC_FAST_MULLW: value = (uint64_t)((int64_t)(int32_t)gpr[a] * (int64_t)(int32_t)gpr[b]); break;
                case PPC_FAST_MULLD: value = gpr[a] * gpr[b]; break;
                case PPC_FAST_AND: value = gpr[a] & gpr[b]; break;
                case PPC_FAST_ANDC: value = gpr[a] & ~gpr[b]; break;
                case PPC_FAST_OR: value = gpr[a] | gpr[b]; break;
                case PPC_FAST_ORC: value = gpr[a] | ~gpr[b]; break;
                case PPC_FAST_XOR: value = gpr[a] ^ gpr[b]; break;
                case PPC_FAST_NAND: value = ~(gpr[a] & gpr[b]); break;
                case PPC_FAST_NOR: value = ~(gpr[a] | gpr[b]); break;
                case PPC_FAST_EQV: value = ~(gpr[a] ^ gpr[b]); break;
                case PPC_FAST_SLW: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 32u ? 0u : (uint32_t)gpr[a] << (shift & 31u);
                    break;
                }
                case PPC_FAST_SRW: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 32u ? 0u : (uint32_t)gpr[a] >> (shift & 31u);
                    break;
                }
                case PPC_FAST_SLD: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 64u ? 0u : gpr[a] << (shift & 63u);
                    break;
                }
                case PPC_FAST_SRD: {
                    const unsigned shift = (unsigned)gpr[b];
                    value = shift & 64u ? 0u : gpr[a] >> (shift & 63u);
                    break;
                }
                case PPC_FAST_SRAW:
                case PPC_FAST_SRAWI: {
                    const unsigned n = insn->kind == PPC_FAST_SRAWI ? b : (unsigned)gpr[b] & 63u;
                    const int32_t v = (int32_t)gpr[a];
                    value = (uint64_t)(int64_t)(n > 31 ? v >> 31 : v >> n);
                    ppc_carry(e, v < 0 && n && (n > 31 || ((uint32_t)v & (UINT32_MAX >> (32u - n)))));
                    break;
                }
                case PPC_FAST_EXTSB: value = ppc_fast_sext(gpr[a], 8u); break;
                case PPC_FAST_EXTSH: value = ppc_fast_sext(gpr[a], 16u); break;
                case PPC_FAST_EXTSW: value = ppc_fast_sext(gpr[a], 32u); break;
                case PPC_FAST_MFXER: value = r->xer; break;
                case PPC_FAST_MFLR: value = r->lr; break;
                case PPC_FAST_MFCTR: value = r->ctr; break;
                case PPC_FAST_MTXER: r->xer = (uint32_t)gpr[d]; continue;
                case PPC_FAST_MTLR: r->lr = gpr[d] & register_mask; continue;
                case PPC_FAST_MTCTR: r->ctr = gpr[d] & register_mask; continue;
                case PPC_FAST_LOAD_IMMEDIATE: address = gpr[a] + insn->immediate; goto plain_load;
                case PPC_FAST_LOAD_INDEXED: address = gpr[a] + gpr[b]; goto plain_load;
                case PPC_FAST_LOAD:
                case PPC_FAST_STORE: {
                    const unsigned size = insn->size, flags = insn->flags;
                    const unsigned store = insn->kind == PPC_FAST_STORE;
                    const uint64_t offset = flags & PPC_FAST_INDEXED ? gpr[b] : insn->immediate;
                    const uint64_t effective = ((a ? gpr[a] : 0) + offset) & address_mask;
                    uint8_t *data = ppc_fast_data(&view, effective, size, store != 0);
                    const int order = little ^ ((flags & PPC_FAST_REVERSE) != 0);
                    if (!data) goto stop_before_op;
                    if (!store) {
                        value = xxemul_integer_load(data, size, order);
                        if (flags & PPC_FAST_SIGN) value = ppc_fast_sext(value, 8u * size);
                        gpr[d] = value & register_mask;
                    } else {
                        xxemul_integer_store(data, size, gpr[d], order);
                        if (xxemul_risc_block_written(start, 4u * count, data, size)) {
                            if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                            ++insn;
                            goto next_op;
                        }
                    }
                    if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                    continue;
                }
#if PPC_FAST_INCLUDE_FP
                case PPC_FAST_FP:
                case PPC_FAST_VSX:
                case PPC_FAST_VSX_MOVE:
                case PPC_FAST_FP_LOAD:
                case PPC_FAST_FP_STORE: {
                    const unsigned kind = insn->kind;
                    /* Classic PPC inherits the host rounding mode. The run
                     * cannot call guest services or hooks between operations. */
                    if (!default_fp) {
                        if (fegetround() != FE_TONEAREST) goto stop_before_op;
                        default_fp = 1;
                    }
                    if (kind < PPC_FAST_FP_LOAD) {
                        const uint32_t word = (uint32_t)insn->immediate;
                        const xxemul_status status = kind == PPC_FAST_FP ? ppc_fp_execute(e, word) :
                                                     kind == PPC_FAST_VSX ? ppc_vsx_execute(e, word) : ppc_vsx_indexed(e, word);
                        if (status != XXEMUL_STATUS_OK) goto stop_before_op;
                    } else {
                        const unsigned flags = insn->flags, size = insn->size;
                        const int store = kind == PPC_FAST_FP_STORE, single = (flags & PPC_FAST_SINGLE) != 0;
                        const uint64_t offset = flags & PPC_FAST_INDEXED ? gpr[b] : insn->immediate;
                        const uint64_t effective = ((a ? gpr[a] : 0) + offset) & address_mask;
                        uint64_t *vsr = e->ppc_vsr[d];
                        uint8_t *data;
                        if (size == 16u) {
                            /* Both halves must stay in the same page. Step
                             * handles partial effects of a faulting transfer. */
                            if (effective & 7u) goto stop_before_op;
                            data = xxemul_linux_integer_data(&view, effective, size, store);
                        } else data = ppc_fast_data(&view, effective, size, store);
                        if (!data) goto stop_before_op;
                        if (store) {
                            xxemul_integer_store(data, size == 16u ? 8u : size, ppc_fp_store_vsr(vsr, single), little);
                            if (size == 16u) xxemul_integer_store(data + 8, 8, vsr[1], little);
                            if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                            if (xxemul_risc_block_written(start, 4u * count, data, size)) {
                                ++insn;
                                goto next_op;
                            }
                        } else {
                            value = xxemul_integer_load(data, size == 16u ? 8u : size, little);
                            if (size == 16u) {
                                vsr[0] = value;
                                vsr[1] = xxemul_integer_load(data + 8, 8, little);
                            } else {
                                if (flags & PPC_FAST_SIGN) value = ppc_fast_sext(value, 32u);
                                ppc_fp_load_vsr(vsr, value, single);
                            }
                            if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                        }
                    }
                    continue;
                }
                default: goto stop_before_op;
#else
                default: {
                    const uint64_t retired = (uint64_t)(insn - block->op);
                    done += retired;
                    if (done) {
                        r->pc = retired ? (pc + 4u * retired) & address_mask : pc;
                        xxemul_linux_integer_end(e);
                    }
                    return done + ppc_fast_run_mixed(e, limit - done);
                }
#endif
            }
            gpr[d] = value & register_mask;
            if (insn->flags & PPC_FAST_RECORD) compare(r, 0, gpr[d], 0, wide, 1);
            continue;
plain_load: {
            const unsigned size = insn->size;
            const uint8_t *data = ppc_fast_data(&view, address & address_mask, size, 0);
            if (!data) goto stop_before_op;
            gpr[d] = xxemul_integer_load(data, size, little);
            continue;
        }
branch:
            if (insn->flags & PPC_FAST_LINK) r->lr = (pc + 4u * count) & address_mask;
            done += count;
            value &= address_mask;
            /* A store to the block takes next_op and revalidates the bytes.
             * A back edge here can use the current decoding again. */
            if (value == pc && done < limit) goto execute_block;
            pc = value;
            goto enter_block;
        }
next_op:
        done += (uint64_t)(insn - block->op);
        pc = (pc + 4u * (uint64_t)(insn - block->op)) & address_mask;
enter_block:
        continue;
stop_before_op:
        done += (uint64_t)(insn - block->op);
        if (insn != block->op) pc = (pc + 4u * (uint64_t)(insn - block->op)) & address_mask;
        break;
    }
    if (done) {
        r->pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}

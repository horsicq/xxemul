/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Integer-only execution keeps its own switch and register allocation. The
 * Common Linux modes also use constant byte order and register widths. */
#if PPC_FAST_INCLUDE_FP
static uint64_t ppc_fast_run_mixed(xxemul *e, uint64_t limit)
#elif defined(PPC_FAST_32BE)
static uint64_t ppc_fast_run_integer32(xxemul *e, uint64_t limit)
#else
static uint64_t ppc_fast_run_integer64(xxemul *e, uint64_t limit)
#endif
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    xxemul_ppc_state *const r = &e->ppc;
    uint64_t *const gpr = r->gpr;
#if defined(PPC_FAST_32BE)
    const int little = 0, wide = 0, wide_registers = 0;
#elif defined(PPC_FAST_64LE)
    const int little = 1, wide = 1, wide_registers = 1;
#else
    const int little = ppc_little(e);
    const int wide = e->decode_mode == 64;
    const int wide_registers = e->cpu_id == CDISASM_PPC_CPU_PPC64;
#endif
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    const uint64_t register_mask = wide_registers ? UINT64_MAX : UINT32_MAX;
    const unsigned mode = (unsigned)(wide | (little << 1) | (wide_registers << 2));
    const unsigned carry_bit = wide ? 63u : 31u;
    uint64_t pc = r->pc, done = 0;
    uint64_t lr = r->lr, ctr = r->ctr;
    uint32_t xer = r->xer;
    uint8_t cr[8];
    ppc_fast_cache *cache;
    uint64_t generation;
    uint64_t code_pages = 0;
    ppc_fast_code_ranges ranges;
    ppc_fast_code_range *code_range = NULL;
#if PPC_FAST_INCLUDE_FP
    fenv_t saved_fp;
    int fp_active = 0;
#endif

    if ((!wide_registers && e->cpu_id != CDISASM_PPC_CPU_PPC32) ||
        (e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) ||
        (pc & 3u) || pc > address_mask || !limit || !xxemul_linux_integer_begin(e, &view))
        return 0;
    cache = xxemul_risc_blocks(e, sizeof(*cache));
    if (!cache) return 0;
    if (cache->mode != mode) {
        memset(cache->block, 0, sizeof(cache->block));
        cache->mode = mode;
    }
    ppc_fast_cr_unpack(cr, r->cr);
    generation = ppc_fast_generation(cache);
    ranges.count = 0;

    while (done < limit) {
        ppc_fast_block *block = &cache->block[((pc >> 2u) ^ (pc >> 11u) ^ (pc >> 17u)) & (PPC_FAST_BLOCK_SLOTS - 1u)];
        const ppc_fast_op *insn, *last;
        unsigned count;
        /* Within this run, direct guest stores are the only way to change
         * previously checked code. Recheck bytes on entry from the caller. */
        if (block->pc != pc || block->generation != generation) {
            const uint8_t *start = xxemul_linux_integer_fetch(e, &view, &code, pc, 4u);
            uintptr_t end;
            int full_page;
            if (!start) break;
            full_page = (pc & ~UINT64_C(4095)) == code.tag;
            if (block->pc != pc || !block->count || (block->count > 1u && !full_page) || !ppc_fast_same_block(block, start)) {
                unsigned capacity = full_page ? (4096u - ((unsigned)pc & 4095u)) / 4u : 1u;
                if (capacity > PPC_FAST_BLOCK_LENGTH) capacity = PPC_FAST_BLOCK_LENGTH;
                ppc_fast_build(block, pc, start, capacity, little, wide && wide_registers);
            }
            if (!code_range || (uintptr_t)start - code_range->backing >= code_range->backing_size) {
                code_range = ppc_fast_find_code_range(&ranges, e, pc, start);
                if (!code_range) {
                    /* Recheck blocks as they are entered after the table fills. */
                    generation = ppc_fast_generation(cache);
                    ranges.count = 0;
                    code_pages = 0;
                    continue;
                }
            }
            if ((uintptr_t)start < code_range->low) code_range->low = (uintptr_t)start;
            end = (uintptr_t)(start + 4u * block->count);
            if (end > code_range->high) code_range->high = end;
            if (code_range != ranges.range) {
                /* Include preceding bytes where a 16-byte store could start. */
                code_pages |= ppc_fast_code_page((uintptr_t)start - 15u) | ppc_fast_code_page(end - 1u);
            }
            block->generation = generation;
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
                case PPC_FAST_LI: gpr[d] = insn->immediate & register_mask; continue;
                case PPC_FAST_ADDI: gpr[d] = (gpr[a] + insn->immediate) & register_mask; continue;
                case PPC_FAST_ADDI_CTR:
                    gpr[d] = (gpr[a] + insn->immediate) & register_mask;
                    if (insn + 1 == last) continue;
                    ++insn;
                    goto branch_ctr;
                case PPC_FAST_MULLI: gpr[d] = (gpr[a] * insn->immediate) & register_mask; continue;
                case PPC_FAST_SUBFIC: value = ppc_fast_sum(~gpr[a], insn->immediate, 1, carry_bit, &xer); break;
                case PPC_FAST_ADDIC: value = ppc_fast_sum(gpr[a], insn->immediate, 0, carry_bit, &xer); break;
                case PPC_FAST_CMPI:
                case PPC_FAST_CMP: {
                    const uint8_t relation = ppc_fast_relation(gpr[a], insn->kind == PPC_FAST_CMPI ? insn->immediate : gpr[b],
                                                                xer, insn->flags & PPC_FAST_WIDE, insn->flags & PPC_FAST_SIGN);
                    cr[d] = relation;
                    /* Retire the compare by itself when the budget ends here. */
                    if ((insn->flags & PPC_FAST_COMPARE_BRANCH) && insn + 1 != last) {
                        ++insn;
                        value = ((relation & insn->b) != 0) == insn->d ? insn->immediate : pc + 4u * count;
                        goto branch;
                    }
                    continue;
                }
                case PPC_FAST_B:
                    value = insn->immediate;
                    goto branch;
                case PPC_FAST_BC_CR:
                    value = ((cr[a] & b) != 0) == (int)d ? insn->immediate : pc + 4u * count;
                    goto branch;
                case PPC_FAST_BC_CTR:
                branch_ctr:
                    ctr = (ctr - 1u) & register_mask;
                    value = ((ctr & address_mask) != 0) != ((insn->d & 2u) != 0) ? insn->immediate : pc + 4u * count;
                    goto branch;
                case PPC_FAST_BLR:
                    value = lr & ~UINT64_C(3);
                    goto branch;
                case PPC_FAST_BCTR:
                    value = ctr & ~UINT64_C(3);
                    goto branch;
                case PPC_FAST_BC:
                case PPC_FAST_BCLR:
                case PPC_FAST_BCCTR: {
                    int take = 1;
                    if (!(d & 4u)) {
                        ctr = (ctr - 1u) & register_mask;
                        take = ((ctr & address_mask) != 0) != ((d & 2u) != 0);
                    }
                    take = take && ((d & 16u) || ((cr[a] & b) != 0) == (int)((d >> 3) & 1u));
                    if (!take) value = pc + 4u * count;
                    else if (insn->kind == PPC_FAST_BCLR) value = lr & ~UINT64_C(3);
                    else if (insn->kind == PPC_FAST_BCCTR) value = ctr & ~UINT64_C(3);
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
                case PPC_FAST_ORI: gpr[d] = (gpr[a] | insn->immediate) & register_mask; continue;
                case PPC_FAST_ORI_PAIR:
                    gpr[d] = (gpr[a] | insn->immediate) & register_mask;
                    if (insn + 1 != last) {
                        ++insn;
                        gpr[insn->d] = (gpr[insn->a] | insn->immediate) & register_mask;
                    }
                    continue;
                case PPC_FAST_XORI: gpr[d] = (gpr[a] ^ insn->immediate) & register_mask; continue;
                case PPC_FAST_ANDI: value = gpr[a] & insn->immediate; break;
                case PPC_FAST_ISEL:
                    gpr[d] = (cr[insn->immediate] & insn->size ? (a ? gpr[a] : 0) : gpr[b]) & register_mask;
                    continue;
                case PPC_FAST_ADD: value = gpr[a] + gpr[b]; break;
                case PPC_FAST_SUBF: value = gpr[b] - gpr[a]; break;
                case PPC_FAST_NEG: value = 0u - gpr[a]; break;
                case PPC_FAST_ADDC: value = ppc_fast_sum(gpr[a], gpr[b], 0, carry_bit, &xer); break;
                case PPC_FAST_ADDE: value = ppc_fast_sum(gpr[a], gpr[b], (xer >> 29) & 1u, carry_bit, &xer); break;
                case PPC_FAST_SUBFC: value = ppc_fast_sum(~gpr[a], gpr[b], 1, carry_bit, &xer); break;
                case PPC_FAST_SUBFE: value = ppc_fast_sum(~gpr[a], gpr[b], (xer >> 29) & 1u, carry_bit, &xer); break;
                case PPC_FAST_MULLW: value = (uint64_t)((int64_t)(int32_t)gpr[a] * (int64_t)(int32_t)gpr[b]); break;
                case PPC_FAST_MULLD: value = gpr[a] * gpr[b]; break;
                case PPC_FAST_AND: value = gpr[a] & gpr[b]; break;
                case PPC_FAST_ANDC: value = gpr[a] & ~gpr[b]; break;
                case PPC_FAST_MOVE: gpr[d] = gpr[a] & register_mask; continue;
                case PPC_FAST_MOVE_PAIR:
                    gpr[d] = gpr[a] & register_mask;
                    if (insn + 1 != last) {
                        ++insn;
                        gpr[insn->d] = gpr[insn->a] & register_mask;
                    }
                    continue;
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
                    xer = (xer & ~UINT32_C(0x20000000)) |
                          (v < 0 && n && (n > 31 || ((uint32_t)v & (UINT32_MAX >> (32u - n)))) ? UINT32_C(0x20000000) : 0u);
                    break;
                }
                case PPC_FAST_EXTSB: value = ppc_fast_sext(gpr[a], 8u); break;
                case PPC_FAST_EXTSH: value = ppc_fast_sext(gpr[a], 16u); break;
                case PPC_FAST_EXTSW: value = ppc_fast_sext(gpr[a], 32u); break;
                case PPC_FAST_MFXER: gpr[d] = xer; continue;
                case PPC_FAST_MFLR: gpr[d] = lr & register_mask; continue;
                case PPC_FAST_MFCTR: gpr[d] = ctr & register_mask; continue;
                case PPC_FAST_MTXER: xer = (uint32_t)gpr[d]; continue;
                case PPC_FAST_MTLR: lr = gpr[d] & register_mask; continue;
                case PPC_FAST_MTCTR: ctr = gpr[d] & register_mask; continue;
                case PPC_FAST_LW: address = gpr[a] + insn->immediate; goto load_word;
                case PPC_FAST_LWX: address = gpr[a] + gpr[b]; goto load_word;
                case PPC_FAST_STW: {
                    uint8_t *data = ppc_fast_data(&view, (gpr[a] + insn->immediate) & address_mask, 4u, 1);
                    if (!data) goto stop_before_op;
                    xxemul_integer_store(data, 4u, gpr[d], little);
                    if (ppc_fast_code_written(code_pages, &ranges, data, 4u)) goto code_written;
                    continue;
                }
                case PPC_FAST_LBZX: {
                    const uint8_t *data = ppc_fast_data(&view, (gpr[a] + gpr[b]) & address_mask, 1u, 0);
                    if (!data) goto stop_before_op;
                    gpr[d] = *data;
                    continue;
                }
                case PPC_FAST_STBX: {
                    uint8_t *data = ppc_fast_data(&view, (gpr[a] + gpr[b]) & address_mask, 1u, 1);
                    if (!data) goto stop_before_op;
                    *data = (uint8_t)gpr[d];
                    if (ppc_fast_code_written(code_pages, &ranges, data, 1u)) goto code_written;
                    continue;
                }
                case PPC_FAST_LD: {
                    const uint8_t *data = ppc_fast_data(&view, (gpr[a] + insn->immediate) & address_mask, 8u, 0);
                    if (!data) goto stop_before_op;
                    gpr[d] = xxemul_integer_load(data, 8u, little);
                    continue;
                }
                case PPC_FAST_STD: {
                    uint8_t *data = ppc_fast_data(&view, (gpr[a] + insn->immediate) & address_mask, 8u, 1);
                    if (!data) goto stop_before_op;
                    xxemul_integer_store(data, 8u, gpr[d], little);
                    if (ppc_fast_code_written(code_pages, &ranges, data, 8u)) goto code_written;
                    continue;
                }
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
                        if (ppc_fast_code_written(code_pages, &ranges, data, size)) {
                            if (flags & PPC_FAST_UPDATE) gpr[a] = effective;
                            goto code_written;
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
                    /* FPSCR instructions end a block, so rounding stays
                     * constant and flags can accrue until the run ends. */
                    if (!fp_active) {
                        ppc_fp_begin(e, &saved_fp);
                        fp_active = 1;
                    }
                    if (kind < PPC_FAST_FP_LOAD) {
                        const uint32_t word = (uint32_t)insn->immediate;
                        xxemul_status status;
                        /* Only FP comparisons can transfer a result to CR. */
                        if (insn->flags & PPC_FAST_RECORD) r->cr = ppc_fast_cr_pack(cr);
                        status = kind == PPC_FAST_FP ? ppc_fp_execute(e, word) :
                                 kind == PPC_FAST_VSX ? ppc_vsx_execute(e, word) : ppc_vsx_indexed(e, word);
                        if (status != XXEMUL_STATUS_OK) goto stop_before_op;
                        if (insn->flags & PPC_FAST_RECORD) ppc_fast_cr_unpack(cr, r->cr);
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
                            if (ppc_fast_code_written(code_pages, &ranges, data, size)) goto code_written;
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
                        r->cr = ppc_fast_cr_pack(cr);
                        r->xer = xer;
                        r->lr = lr;
                        r->ctr = ctr;
                        xxemul_linux_integer_end(e);
                    }
                    return done + ppc_fast_run_mixed(e, limit - done);
                }
#endif
            }
            gpr[d] = value & register_mask;
            if (insn->flags & PPC_FAST_RECORD) {
                const uint64_t result = gpr[d] & address_mask;
                cr[0] = (uint8_t)(2u + 2u * (unsigned)(result != 0) + 4u * (unsigned)(result >> carry_bit) + (xer >> 31u));
            }
            continue;
load_word: {
            const uint8_t *data = ppc_fast_data(&view, address & address_mask, 4u, 0);
            if (!data) goto stop_before_op;
            gpr[d] = xxemul_integer_word(data, little);
            continue;
        }
plain_load: {
            const unsigned size = insn->size;
            const uint8_t *data = ppc_fast_data(&view, address & address_mask, size, 0);
            if (!data) goto stop_before_op;
            gpr[d] = xxemul_integer_load(data, size, little);
            continue;
        }
branch:
            if (insn->flags & PPC_FAST_LINK) lr = (pc + 4u * count) & address_mask;
            done += count;
            value &= address_mask;
            /* A store to checked code leaves the block at code_written. */
            if (value == pc && done < limit) goto execute_block;
            pc = value;
            goto enter_block;
        }
        goto next_op;
code_written:
        ++insn;
        generation = ppc_fast_generation(cache);
        ranges.count = 0;
        code_range = NULL;
        code_pages = 0;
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
#if PPC_FAST_INCLUDE_FP
    if (fp_active) ppc_fp_end(e, &saved_fp);
#endif
    if (done) {
        r->pc = pc;
        r->cr = ppc_fast_cr_pack(cr);
        r->xer = xer;
        r->lr = lr;
        r->ctr = ctr;
        xxemul_linux_integer_end(e);
    }
    return done;
}

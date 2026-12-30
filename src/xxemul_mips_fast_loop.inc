/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The integer loop keeps FP operations out of its dispatch. Both loops use
 * the same decoded blocks and retire through the same delay-slot logic. */
static MIPS_FAST_ATTRIBUTES uint64_t MIPS_FAST_LOOP(xxemul *e, uint64_t limit
#if !MIPS_FAST_FLOAT
                               , int *needs_mixed_loop
#endif
)
{
    const int big =
#ifdef MIPS_FAST_BIG
        MIPS_FAST_BIG;
#else
        e->mode == MIPS_FAST_BE;
#endif
    const cdisasm_mips_decode_flags flags =
        CDISASM_MIPS_DECODE_FLAGS_INITIALIZER(MIPS_FAST_ISA | (big ? CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN : UINT64_C(0)));
    MIPS_FAST_STATE_TYPE *const r = &e->MIPS_FAST_STATE;
    mips_fast_reg *const gpr = r->gpr;
    xxemul_linux_process *const process = e->linux_process;
    xxemul_linux_fast_memory *memory;
    mips_fast_cache *cache;
    const uint8_t *code_page = NULL;
    mips_fast_reg code_tag = 1u;
    mips_fast_reg pc = r->pc, target = e->MIPS_FAST_TARGET;
    int delayed = e->MIPS_FAST_PENDING;
    int stored_any = 0;
    uint64_t done = 0u, generation;
    uint64_t code_pages = 0;
    uintptr_t code_low = UINTPTR_MAX, code_high = 0;

    if (!limit || e->arch != XXEMUL_ARCH_MIPS || e->mode != (big ? MIPS_FAST_BE : MIPS_FAST_LE) || !process || e->halted || e->in_step ||
        e->memory_hook || e->step_trace >= 0 || e->debug_traps || e->windows || e->darwin || e->os2 || e->dos_mode ||
        !xxemul_elf_primary_quiet(e) || r->gpr[0] != 0u) return 0u;
    /* Named profiles and nondefault features can change the meaning or
     * validity of the same word. These field checks are for classic R2. */
    if (e->cpu_id != CDISASM_MIPS_CPU_ANY || e->decode_mode != sizeof(pc) * CHAR_BIT ||
        memcmp(e->decode_flags.bitmap, flags.bitmap, sizeof(flags.bitmap)) != 0) return 0u;
    memory = xxemul_linux_fast_memory_get(process);
    if (!memory) return 0u;

    cache = xxemul_risc_blocks(e, sizeof(*cache));
    if (!cache) return 0u;
    generation = mips_fast_generation(cache);
#if MIPS_FAST_FLOAT
    /* CFC1 and CTC1 end the fast run. No guest can observe the pending
     * arithmetic flags before control returns to the stepper. */
    fenv_t saved;
    mips_fp_begin(e, &saved);
#endif

    while (done < limit) {
        const mips_fast_reg block_pc = pc;
        const uint64_t key = (uint64_t)pc | (unsigned)big | (sizeof(pc) == 8u ? 2u : 0u);
        const uint64_t word_address = (uint64_t)pc >> 2u;
        mips_fast_block *const block = &cache->block[(word_address ^ (word_address >> 8u)) & (MIPS_BLOCK_SLOTS - 1u)];
        const mips_fast_op *insn, *last, *slot;
        unsigned count, retired, annul;
        int fault, code_changed;

        if (pc & 3u) break;
        if (block->key != key || block->generation != generation) {
            const unsigned offset = (unsigned)pc & 4095u;
            const mips_fast_reg page = pc - offset;
            const uint8_t *code;
            unsigned available = (4096u - offset) / 4u;
            if (page != code_tag) {
                code_page = mips_fast_data(process, memory, page, 4096u, 0);
                code_tag = page;
            }
            if (code_page) {
                code = code_page + offset;
                if (available > MIPS_BLOCK_LENGTH) available = MIPS_BLOCK_LENGTH;
            } else {
                code = mips_fast_data(process, memory, pc, 4u, 0);
                if (!code) break;
                available = 1u;
            }
            if (block->key != key || !block->count || block->count > available || !mips_fast_same_block(block, code))
                mips_fast_build(e, block, code, available, key, big);
            block->code = code;
            block->generation = generation;
            /* A store of up to eight bytes may start before the code. */
            if (block->count) code_pages |= mips_fast_code_page((uintptr_t)code - 7u) |
                                            mips_fast_code_page((uintptr_t)(code + block->count * 4u - 1u));
            if ((uintptr_t)code < code_low) code_low = (uintptr_t)code;
            if ((uintptr_t)(code + block->count * 4u) > code_high) code_high = (uintptr_t)(code + block->count * 4u);
        }
    execute_block:
        annul = 0u;
        slot = block->op + (delayed ? 0u : MIPS_BLOCK_LENGTH);
        fault = code_changed = 0;
        count = block->count;
        if (!count) break;
        if (delayed) {
            if (block->op[0].branch) break;
            count = 1u;
        }
        if (count > limit - done) count = (unsigned)(limit - done);
        insn = block->op;
        last = insn + count;

        for (; insn != last; ++insn) {
            const mips_fast_op *const decoded = insn;
            const unsigned op = decoded->kind, fn = op - MIPS_SPECIAL;
            const unsigned rs = decoded->rs, rt = decoded->rt, dest = decoded->dest;
            const uint32_t imm = decoded->imm;
            const int32_t simm = (int32_t)imm;
            unsigned sa = decoded->shift;
            unsigned write_size;
            uint8_t *written;
            mips_fast_reg value;
            int taken, likely;
            switch (op) {
                case MIPS_NOP: goto retire;
                case MIPS_SPECIAL + 0u: /* SLL, including NOP */
                    value = mips_fast_word((uint32_t)gpr[rt] << sa);
                    break;
                case MIPS_SPECIAL + 2u: /* SRL, ROTR */
                    value = mips_fast_word(rs ? MIPS_FAST_ROR_WORD((uint32_t)gpr[rt], sa) : (uint32_t)gpr[rt] >> sa);
                    break;
                case MIPS_SPECIAL + 3u: /* SRA */
                    value = mips_fast_sar_word((uint32_t)gpr[rt], sa);
                    break;
                case MIPS_SPECIAL + 4u: /* SLLV */
                    value = mips_fast_word((uint32_t)gpr[rt] << (gpr[rs] & 31u));
                    break;
                case MIPS_SPECIAL + 6u: /* SRLV, ROTRV */
                    value = mips_fast_word(sa ? MIPS_FAST_ROR_WORD((uint32_t)gpr[rt], (unsigned)gpr[rs]) : (uint32_t)gpr[rt] >> (gpr[rs] & 31u));
                    break;
                case MIPS_SPECIAL + 7u: /* SRAV */
                    value = mips_fast_sar_word((uint32_t)gpr[rt], (unsigned)gpr[rs]);
                    break;
                case MIPS_SPECIAL + 8u: /* JR */
                case MIPS_SPECIAL + 9u: /* JALR */
                    target = gpr[rs]; /* Before the link: both may be one register. */
                    if (dest) gpr[dest] = pc + sa + 8u;
                    goto delay_slot;
                case MIPS_SPECIAL + 10u: /* MOVZ */
                case MIPS_SPECIAL + 11u: /* MOVN */
                    if ((gpr[rt] != 0u) != (fn == 11u)) goto retire;
                    value = gpr[rs];
                    break;
#if MIPS_FAST_FLOAT
                case MIPS_FP_MOVE: /* MOVF, MOVT */
                    if ((e->mips_fcc >> (rt >> 2u) & 1u) != (rt & 1u)) goto retire;
                    value = gpr[rs];
                    break;
#endif
                case MIPS_SPECIAL + 16u: /* MFHI */
                case MIPS_SPECIAL + 18u: /* MFLO */
                    value = fn == 16u ? r->hi : r->lo;
                    break;
                case MIPS_SPECIAL + 17u: /* MTHI */
                case MIPS_SPECIAL + 19u: /* MTLO */
                    if (fn == 17u) r->hi = gpr[rs];
                    else r->lo = gpr[rs];
                    goto retire;
                case MIPS_SPECIAL + 24u: /* MULT */
                case MIPS_SPECIAL + 25u: { /* MULTU */
                    uint64_t product;
                    product = fn == 24u ? (uint64_t)((int64_t)(int32_t)gpr[rs] * (int32_t)gpr[rt]) : (uint64_t)(uint32_t)gpr[rs] * (uint32_t)gpr[rt];
                    r->hi = mips_fast_word((uint32_t)(product >> 32u));
                    r->lo = mips_fast_word((uint32_t)product);
                    goto retire;
                }
#ifdef XXEMUL_MIPS_FAST_64
                case MIPS_SPECIAL + 28u: /* DMULT */
                case MIPS_SPECIAL + 29u: /* DMULTU */
                    r->lo = gpr[rs] * gpr[rt];
                    r->hi = m64_multiply_high(gpr[rs], gpr[rt]);
                    if (fn == 28u) {
                        if (gpr[rs] >> 63u) r->hi -= gpr[rt];
                        if (gpr[rt] >> 63u) r->hi -= gpr[rs];
                    }
                    goto retire;
                case MIPS_SPECIAL + 20u: /* DSLLV */
                    value = gpr[rt] << (gpr[rs] & 63u);
                    break;
                case MIPS_SPECIAL + 22u: /* DSRLV, DROTRV */
                    value = sa ? m64_ror(gpr[rt], (unsigned)gpr[rs]) : gpr[rt] >> (gpr[rs] & 63u);
                    break;
                case MIPS_SPECIAL + 23u: /* DSRAV */
                    value = m64_sar(gpr[rt], (unsigned)gpr[rs]);
                    break;
                case MIPS_SPECIAL + 56u: /* DSLL */
                case MIPS_SPECIAL + 60u: /* DSLL32 */
                    value = gpr[rt] << (sa + (fn == 60u ? 32u : 0u));
                    break;
                case MIPS_SPECIAL + 58u: /* DSRL, DROTR */
                case MIPS_SPECIAL + 62u: /* DSRL32, DROTR32 */
                    sa += fn == 62u ? 32u : 0u;
                    value = rs ? m64_ror(gpr[rt], sa) : gpr[rt] >> sa;
                    break;
                case MIPS_SPECIAL + 59u: /* DSRA */
                case MIPS_SPECIAL + 63u: /* DSRA32 */
                    value = m64_sar(gpr[rt], sa + (fn == 63u ? 32u : 0u));
                    break;
                case MIPS_SPECIAL + 45u: value = gpr[rs] + gpr[rt]; break; /* DADDU */
                case MIPS_SPECIAL + 47u: value = gpr[rs] - gpr[rt]; break; /* DSUBU */
#endif
                case MIPS_SPECIAL + 33u: value = mips_fast_word((uint32_t)gpr[rs] + (uint32_t)gpr[rt]); break; /* ADDU */
                case MIPS_SPECIAL + 35u: value = mips_fast_word((uint32_t)gpr[rs] - (uint32_t)gpr[rt]); break; /* SUBU */
                case MIPS_SPECIAL + 36u: value = gpr[rs] & gpr[rt]; break; /* AND */
                case MIPS_AND_AND:
                case MIPS_AND_SB:
                    if (dest) gpr[dest] = gpr[rs] & gpr[rt];
                    if (insn + 1 != last) {
                        ++insn;
                        if (op == MIPS_AND_AND) {
                            if (insn->dest) gpr[insn->dest] = gpr[insn->rs] & gpr[insn->rt];
                        } else {
                            written = mips_fast_data(process, memory, gpr[insn->rs] + (mips_fast_reg)(int32_t)insn->imm, 1u, 1);
                            if (!written) goto stop;
                            *written = (uint8_t)gpr[insn->rt];
                            write_size = 1u;
                            goto stored;
                        }
                    }
                    goto retire;
                case MIPS_SPECIAL + 37u: value = gpr[rs] | gpr[rt]; break; /* OR */
                case MIPS_SPECIAL + 38u: value = gpr[rs] ^ gpr[rt]; break; /* XOR */
                case MIPS_SPECIAL + 39u: value = ~(gpr[rs] | gpr[rt]); break; /* NOR */
                case MIPS_SPECIAL + 42u: value = (mips_fast_signed)gpr[rs] < (mips_fast_signed)gpr[rt]; goto compared; /* SLT */
                case MIPS_SPECIAL + 43u: value = gpr[rs] < gpr[rt]; goto compared; /* SLTU */
                case 1u: /* BLTZ, BGEZ and their likely and link forms */
                    taken = ((mips_fast_signed)gpr[rs] >= 0) == ((rt & 1u) != 0u);
                    likely = (rt & 2u) != 0u;
                    if (rt & 16u) gpr[31] = pc + sa + 8u;
                    goto relative_branch;
                case 2u: /* J */
                case 3u: /* JAL */
                    if (op == 3u) gpr[31] = pc + sa + 8u;
                    target = ((pc + sa + 4u) & ~(mips_fast_reg)0x0fffffffu) | imm;
                    goto delay_slot;
                case 4u: case 20u: taken = gpr[rs] == gpr[rt]; likely = op == 20u; goto relative_branch; /* BEQ(L) */
                case 5u: case 21u: taken = gpr[rs] != gpr[rt]; likely = op == 21u; goto relative_branch; /* BNE(L) */
                case 6u: case 22u: /* BLEZ(L) */
                    taken = (mips_fast_signed)gpr[rs] <= 0;
                    likely = op == 22u;
                    goto relative_branch;
                case 7u: case 23u: /* BGTZ(L) */
                    taken = (mips_fast_signed)gpr[rs] > 0;
                    likely = op == 23u;
                    goto relative_branch;
#if MIPS_FAST_FLOAT
                case MIPS_FP_BRANCH: /* BC1F, BC1T and their likely forms */
                    taken = (e->mips_fcc >> (rt >> 2u) & 1u) == (rt & 1u);
                    likely = (rt & 2u) != 0u;
                    goto relative_branch;
#endif
                case 9u: value = mips_fast_word((uint32_t)gpr[rs] + (uint32_t)simm); goto compared; /* ADDIU */
                case 10u: value = (mips_fast_signed)gpr[rs] < simm; goto compared; /* SLTI */
                case 11u: value = gpr[rs] < (mips_fast_reg)simm; goto compared; /* SLTIU */
                case 12u: value = gpr[rs] & imm; break; /* ANDI */
                case 13u: value = gpr[rs] | imm; break; /* ORI */
                case 14u: value = gpr[rs] ^ imm; break; /* XORI */
                case 15u: value = mips_fast_word(imm); break; /* LUI */
#ifdef XXEMUL_MIPS_FAST_64
                case 25u: value = gpr[rs] + (mips_fast_reg)simm; goto compared; /* DADDIU */
#endif
                case 28u: /* MUL */
                    value = mips_fast_word((uint32_t)gpr[rs] * (uint32_t)gpr[rt]);
                    break;
#if MIPS_FAST_FLOAT
                case 31u: /* EXT / DEXT: DEXT extracts at most 32 bits. */
                    value = (gpr[rs] >> (sa & 31u)) & imm;
#ifdef XXEMUL_MIPS_FAST_64
                    if (sa < 32u) value = mips_fast_word((uint32_t)value);
#endif
                    break;
                case MIPS_FP_ARITHMETIC:
                    if (!MIPS_FAST_COP1(e, imm, r->gpr)) goto stop;
                    gpr[0] = 0;
                    goto retire;
                case MIPS_FP_MADD:
                    if (!MIPS_FAST_MADD(e, imm)) goto stop;
                    goto retire;
#endif
                case 36u: { /* LBU */
                    const mips_fast_reg address = gpr[rs] + (mips_fast_reg)simm;
                    const uint8_t *data = mips_fast_data(process, memory, address, 1u, 0);
                    if (!data) goto stop;
                    value = *data;
                    break;
                }
                case 35u: /* LW */
#ifdef XXEMUL_MIPS_FAST_64
                case 55u: /* LD */
#endif
                {
                    const mips_fast_reg address = gpr[rs] + (mips_fast_reg)simm;
#ifdef XXEMUL_MIPS_FAST_64
                    const unsigned size = op == 55u ? 8u : 4u;
#else
                    const unsigned size = 4u;
#endif
                    const uint8_t *data;
                    if (address & (size - 1u)) goto stop;
                    data = mips_fast_data(process, memory, address, size, 0);
                    if (!data) goto stop;
                    if (dest) gpr[dest] = mips_fast_load_gpr(data, size, big);
                    if (decoded->paired && insn + 1 < last) {
                        const mips_fast_op *const second = ++insn;
                        const mips_fast_reg next = gpr[second->rs] + (mips_fast_reg)(int32_t)second->imm;
                        if (next & (size - 1u)) goto stop;
                        data = mips_fast_data(process, memory, next, size, 0);
                        if (!data) goto stop;
                        if (second->dest) gpr[second->dest] = mips_fast_load_gpr(data, size, big);
                    }
                    goto retire;
                }
                case 40u: /* SB */
                case MIPS_SB_ADD:
                    written = mips_fast_data(process, memory, gpr[rs] + (mips_fast_reg)simm, 1u, 1);
                    if (!written) goto stop;
                    *written = (uint8_t)gpr[rt];
                    write_size = 1u;
                    goto stored;
                case 43u: /* SW */
#ifdef XXEMUL_MIPS_FAST_64
                case 63u: /* SD */
#endif
                {
                    const mips_fast_reg address = gpr[rs] + (mips_fast_reg)simm;
#ifdef XXEMUL_MIPS_FAST_64
                    write_size = op == 63u ? 8u : 4u;
#else
                    write_size = 4u;
#endif
                    if (address & (write_size - 1u)) goto stop;
                    written = mips_fast_data(process, memory, address, write_size, 1);
                    if (!written) goto stop;
                    mips_fast_store_data(written, write_size, gpr[rt], big);
                    goto stored;
                }
                case 32u: /* LB */
                case 33u: case 37u: /* LH, LHU */
                case 41u: /* SH */
#ifdef XXEMUL_MIPS_FAST_64
                case 39u: /* LWU */
#endif
                {
                    const mips_fast_reg address = gpr[rs] + (mips_fast_reg)simm;
                    const unsigned size = sa;
                    const int store = (op & 8u) != 0u;
                    uint8_t *data;
                    if (address & (size - 1u)) goto stop;
                    data = mips_fast_data(process, memory, address, size, store);
                    if (!data) goto stop;
                    if (store) {
                        mips_fast_store_data(data, size, gpr[rt], big);
                        written = data;
                        write_size = size;
                        goto stored;
                    }
                    value = mips_fast_load_data(data, size, big);
                    if (op == 32u) value = (mips_fast_reg)(mips_fast_signed)(int8_t)value;
                    else if (op == 33u) value = (mips_fast_reg)(mips_fast_signed)(int16_t)value;
                    break;
                }
#if MIPS_FAST_FLOAT
                case 49u: case 53u: case 57u: case 61u:
                case MIPS_FP_LOAD_INDEXED: case MIPS_FP_STORE_INDEXED: {
                    const int indexed = op >= MIPS_FP_LOAD_INDEXED;
                    const int store = indexed ? op == MIPS_FP_STORE_INDEXED : op >= 57u;
                    const unsigned size = sa;
                    const mips_fast_reg address = gpr[rs] + (indexed ? gpr[rt] : (mips_fast_reg)simm);
                    uint8_t *data;
#ifndef XXEMUL_MIPS_FAST_64
                    if (size == 8u && (dest & 1u)) goto stop;
#endif
                    if (address & (size - 1u)) goto stop;
                    data = mips_fast_data(process, memory, address, size, store);
                    if (!data) goto stop;
                    if (store) {
#ifdef XXEMUL_MIPS_FAST_64
                        const uint64_t bits = e->mips64_fpr[dest];
#else
                        const uint64_t bits = size == 8u ? mips_fp_pair(e, dest) : e->mips_fpr[dest];
#endif
                        mips_fast_store_data(data, size, bits, big);
                        written = data;
                        write_size = size;
                        goto stored;
                    }
#ifdef XXEMUL_MIPS_FAST_64
                    e->mips64_fpr[dest] = size == 8u ? mips_fast_load_doubleword(data, big) : mips_fast_load_word(data, big);
#else
                    if (size == 8u) mips_fp_set_pair(e, dest, mips_fast_load_doubleword(data, big));
                    else e->mips_fpr[dest] = mips_fast_load_word(data, big);
#endif
                    goto retire;
                }
#endif
                default:
#if !MIPS_FAST_FLOAT
                    if (op >= MIPS_FP_MOVE || op == 31u || (op >= 49u && (op & 3u) == 1u)) *needs_mixed_loop = 1;
#endif
                    goto stop;
            }
            if (dest) gpr[dest] = value;
        retire:
            continue;
        stored:
            stored_any = 1;
            if ((uintptr_t)written < code_high && (uintptr_t)(written + write_size) > code_low &&
                (code_pages & mips_fast_code_page((uintptr_t)written))) {
                code_changed = 1;
                if (xxemul_risc_block_written(block->code, block->count * 4u, written, write_size)) {
                    ++insn;
                    goto finish_block;
                }
            }
            if (op == MIPS_SB_ADD && insn + 1 != last) {
                ++insn;
                value = gpr[insn->rs] + (mips_fast_reg)(int32_t)insn->imm;
                if (insn->kind == 9u) value = mips_fast_word((uint32_t)value);
                if (insn->dest) gpr[insn->dest] = value;
                if (insn->paired && insn + 1 != last) goto fused_branch;
            }
            continue;
        compared:
            if (dest) gpr[dest] = value;
            /* The ALU instruction still retires on its own at a budget
             * boundary. Read the updated operands for the branch. */
            if (!decoded->paired || insn + 1 == last) continue;
        fused_branch: {
            const mips_fast_op *const branch = ++insn;
            taken = (gpr[branch->rs] == gpr[branch->rt]) == (branch->kind == 4u);
            target = pc + branch->shift + (taken ? 4u + (mips_fast_reg)(int32_t)branch->imm : 8u);
            goto delay_slot;
        }
        relative_branch:
            if (likely && !taken) {
                annul = 4u;
                ++insn;
                goto finish_block;
            }
            target = pc + sa + (taken ? 4u + (mips_fast_reg)simm : 8u);
        delay_slot:
            /* A page end, fault or instruction limit can leave this slot for
             * the next block or for single stepping. */
            slot = insn + 1;
            delayed = 1;
            if (slot < last) {
                const mips_fast_op *const next = slot;
                if (next->kind == MIPS_NOP) {
                    insn = slot + 1;
                    goto finish_block;
                }
                if (next->kind == 9u || next->kind == 25u ||
                    next->kind == MIPS_SPECIAL + 33u || next->kind == MIPS_SPECIAL + 45u) {
                    const mips_fast_reg right = next->kind < MIPS_SPECIAL ? (mips_fast_reg)(int32_t)next->imm : gpr[next->rt];
                    value = gpr[next->rs] + right;
                    if (next->kind == 9u || next->kind == MIPS_SPECIAL + 33u) value = mips_fast_word((uint32_t)value);
                    if (next->dest) gpr[next->dest] = value;
                    insn = slot + 1;
                    goto finish_block;
                }
            }
        }
        goto finish_block;
    stop:
        fault = 1;
    finish_block:
        retired = (unsigned)(insn - block->op);
        done += retired;
        if (delayed && insn > slot) {
            pc = target;
            delayed = 0;
        } else {
            pc += retired * 4u + annul;
        }
        if (fault) break;
        /* A back edge can reuse the decoded block within this call. Stores
         * to the cached bytes, including aliases, always force revalidation. */
        if (code_changed) {
            generation = mips_fast_generation(cache);
            code_pages = 0;
            code_low = UINTPTR_MAX;
            code_high = 0;
        } else if (!delayed && pc == block_pc && done < limit) {
            goto execute_block;
        }
    }
#if MIPS_FAST_FLOAT
    mips_fp_end(e, &saved);
#endif
    if (done) {
        if (stored_any) {
            e->mips_reservation_valid = 0;
            e->mips64_reservation_valid = 0;
        }
        r->pc = pc;
        e->MIPS_FAST_PENDING = delayed;
        e->MIPS_FAST_TARGET = target;
        e->windows_native_policy_locked = 1u;
        e->x86_rep_partial = 0;
        e->x86_fetching = 0;
    }
    return done;
}


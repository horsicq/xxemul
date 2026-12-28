/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The integer loop keeps FP operations out of its dispatch. Both loops use
 * the same decoded blocks and retire through the same delay-slot logic. */
static uint64_t MIPS_FAST_LOOP(xxemul *e, uint64_t limit
#if !MIPS_FAST_FLOAT
                               , int *needs_mixed_loop
#endif
)
{
    const int big = e->mode == MIPS_FAST_BE;
    const cdisasm_mips_decode_flags flags =
        CDISASM_MIPS_DECODE_FLAGS_INITIALIZER(MIPS_FAST_ISA | (big ? CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN : UINT64_C(0)));
    MIPS_FAST_STATE_TYPE *const r = &e->MIPS_FAST_STATE;
    xxemul_linux_process *const process = e->linux_process;
    xxemul_linux_fast_memory *memory;
    mips_fast_block *blocks;
    const uint8_t *code_page = NULL;
    mips_fast_reg code_tag = 1u;
    mips_fast_reg pc = r->pc, target = e->MIPS_FAST_TARGET;
    int delayed = e->MIPS_FAST_PENDING;
    uint64_t done = 0u;

    if (!limit || e->arch != XXEMUL_ARCH_MIPS || (!big && e->mode != MIPS_FAST_LE) || !process || e->halted ||
        e->memory_hook || e->step_trace >= 0 || e->debug_traps || e->windows || e->darwin || e->os2 || e->dos_mode ||
        !xxemul_elf_primary_quiet(e) || r->gpr[0] != 0u) return 0u;
    /* Named profiles and nondefault features can change the meaning or
     * validity of the same word. These field checks are for classic R2. */
    if (e->cpu_id != CDISASM_MIPS_CPU_ANY || e->decode_mode != sizeof(pc) * CHAR_BIT ||
        memcmp(e->decode_flags.bitmap, flags.bitmap, sizeof(flags.bitmap)) != 0) return 0u;
    memory = xxemul_linux_fast_memory_get(process);
    if (!memory) return 0u;

    blocks = xxemul_risc_blocks(e, MIPS_BLOCK_SLOTS * sizeof(*blocks));
    if (!blocks) return 0u;

    while (done < limit) {
        const mips_fast_reg block_pc = pc;
        const unsigned offset = (unsigned)pc & 4095u;
        const mips_fast_reg page = pc - offset;
        const uint64_t key = (uint64_t)pc | (unsigned)big | (sizeof(pc) == 8u ? 2u : 0u);
        const uint64_t word_address = (uint64_t)pc >> 2u;
        mips_fast_block *const block = &blocks[(word_address ^ (word_address >> 8u)) & (MIPS_BLOCK_SLOTS - 1u)];
        const uint8_t *code;
        unsigned available = (4096u - offset) / 4u, count, i, slot, annul;
        int fault, code_changed;

        if (pc & 3u) break;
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
    execute_block:
        i = annul = 0u;
        slot = delayed ? 0u : MIPS_BLOCK_LENGTH;
        fault = code_changed = 0;
        count = block->count;
        if (!count) break;
        if (delayed) {
            if (block->op[0].branch) break;
            count = 1u;
        }
        if (count > limit - done) count = (unsigned)(limit - done);

        for (; i < count; ++i) {
            const mips_fast_op *const decoded = &block->op[i];
            const unsigned op = decoded->kind, fn = op - MIPS_SPECIAL;
            const unsigned rs = decoded->rs, rt = decoded->rt, dest = decoded->dest;
            const uint32_t imm = decoded->imm;
            const int32_t simm = (int32_t)imm;
            const mips_fast_reg a = r->gpr[rs], b = r->gpr[rt];
            const mips_fast_reg branch_pc = pc + i * 4u;
            unsigned sa = decoded->shift;
            unsigned write_size;
            uint8_t *written;
            mips_fast_reg value;
            int taken, likely;
            switch (op) {
                case MIPS_SPECIAL + 0u: /* SLL, including NOP */
                    value = mips_fast_word((uint32_t)b << sa);
                    break;
                case MIPS_SPECIAL + 2u: /* SRL, ROTR */
                    value = mips_fast_word(rs ? MIPS_FAST_ROR_WORD((uint32_t)b, sa) : (uint32_t)b >> sa);
                    break;
                case MIPS_SPECIAL + 3u: /* SRA */
                    value = mips_fast_sar_word((uint32_t)b, sa);
                    break;
                case MIPS_SPECIAL + 4u: /* SLLV */
                    value = mips_fast_word((uint32_t)b << (a & 31u));
                    break;
                case MIPS_SPECIAL + 6u: /* SRLV, ROTRV */
                    value = mips_fast_word(sa ? MIPS_FAST_ROR_WORD((uint32_t)b, (unsigned)a) : (uint32_t)b >> (a & 31u));
                    break;
                case MIPS_SPECIAL + 7u: /* SRAV */
                    value = mips_fast_sar_word((uint32_t)b, (unsigned)a);
                    break;
                case MIPS_SPECIAL + 8u: /* JR */
                case MIPS_SPECIAL + 9u: /* JALR */
                    if (dest) r->gpr[dest] = branch_pc + 8u;
                    target = a;
                    goto delay_slot;
                case MIPS_SPECIAL + 10u: /* MOVZ */
                case MIPS_SPECIAL + 11u: /* MOVN */
                    if ((b != 0u) != (fn == 11u)) goto retire;
                    value = a;
                    break;
#if MIPS_FAST_FLOAT
                case MIPS_FP_MOVE: /* MOVF, MOVT */
                    if ((e->mips_fcc >> (rt >> 2u) & 1u) != (rt & 1u)) goto retire;
                    value = a;
                    break;
#endif
                case MIPS_SPECIAL + 16u: /* MFHI */
                case MIPS_SPECIAL + 18u: /* MFLO */
                    value = fn == 16u ? r->hi : r->lo;
                    break;
                case MIPS_SPECIAL + 17u: /* MTHI */
                case MIPS_SPECIAL + 19u: /* MTLO */
                    if (fn == 17u) r->hi = a;
                    else r->lo = a;
                    goto retire;
                case MIPS_SPECIAL + 24u: /* MULT */
                case MIPS_SPECIAL + 25u: { /* MULTU */
                    uint64_t product;
                    product = fn == 24u ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : (uint64_t)(uint32_t)a * (uint32_t)b;
                    r->hi = mips_fast_word((uint32_t)(product >> 32u));
                    r->lo = mips_fast_word((uint32_t)product);
                    goto retire;
                }
#ifdef XXEMUL_MIPS_FAST_64
                case MIPS_SPECIAL + 28u: /* DMULT */
                case MIPS_SPECIAL + 29u: /* DMULTU */
                    r->lo = a * b;
                    r->hi = m64_multiply_high(a, b);
                    if (fn == 28u) {
                        if (a >> 63u) r->hi -= b;
                        if (b >> 63u) r->hi -= a;
                    }
                    goto retire;
                case MIPS_SPECIAL + 20u: /* DSLLV */
                    value = b << (a & 63u);
                    break;
                case MIPS_SPECIAL + 22u: /* DSRLV, DROTRV */
                    value = sa ? m64_ror(b, (unsigned)a) : b >> (a & 63u);
                    break;
                case MIPS_SPECIAL + 23u: /* DSRAV */
                    value = m64_sar(b, (unsigned)a);
                    break;
                case MIPS_SPECIAL + 56u: /* DSLL */
                case MIPS_SPECIAL + 60u: /* DSLL32 */
                    value = b << (sa + (fn == 60u ? 32u : 0u));
                    break;
                case MIPS_SPECIAL + 58u: /* DSRL, DROTR */
                case MIPS_SPECIAL + 62u: /* DSRL32, DROTR32 */
                    sa += fn == 62u ? 32u : 0u;
                    value = rs ? m64_ror(b, sa) : b >> sa;
                    break;
                case MIPS_SPECIAL + 59u: /* DSRA */
                case MIPS_SPECIAL + 63u: /* DSRA32 */
                    value = m64_sar(b, sa + (fn == 63u ? 32u : 0u));
                    break;
                case MIPS_SPECIAL + 45u: value = a + b; break; /* DADDU */
                case MIPS_SPECIAL + 47u: value = a - b; break; /* DSUBU */
#endif
                case MIPS_SPECIAL + 33u: value = mips_fast_word((uint32_t)a + (uint32_t)b); break; /* ADDU */
                case MIPS_SPECIAL + 35u: value = mips_fast_word((uint32_t)a - (uint32_t)b); break; /* SUBU */
                case MIPS_SPECIAL + 36u: value = a & b; break; /* AND */
                case MIPS_SPECIAL + 37u: value = a | b; break; /* OR */
                case MIPS_SPECIAL + 38u: value = a ^ b; break; /* XOR */
                case MIPS_SPECIAL + 39u: value = ~(a | b); break; /* NOR */
                case MIPS_SPECIAL + 42u: value = (mips_fast_signed)a < (mips_fast_signed)b; goto compared; /* SLT */
                case MIPS_SPECIAL + 43u: value = a < b; goto compared; /* SLTU */
                case 1u: /* BLTZ, BGEZ and their likely and link forms */
                    taken = ((mips_fast_signed)a >= 0) == ((rt & 1u) != 0u);
                    likely = (rt & 2u) != 0u;
                    if (rt & 16u) r->gpr[31] = branch_pc + 8u;
                    goto relative_branch;
                case 2u: /* J */
                case 3u: /* JAL */
                    if (op == 3u) r->gpr[31] = branch_pc + 8u;
                    target = ((branch_pc + 4u) & ~(mips_fast_reg)0x0fffffffu) | imm;
                    goto delay_slot;
                case 4u: case 20u: taken = a == b; likely = op == 20u; goto relative_branch; /* BEQ(L) */
                case 5u: case 21u: taken = a != b; likely = op == 21u; goto relative_branch; /* BNE(L) */
                case 6u: case 22u: /* BLEZ(L) */
                    taken = (mips_fast_signed)a <= 0;
                    likely = op == 22u;
                    goto relative_branch;
                case 7u: case 23u: /* BGTZ(L) */
                    taken = (mips_fast_signed)a > 0;
                    likely = op == 23u;
                    goto relative_branch;
#if MIPS_FAST_FLOAT
                case MIPS_FP_BRANCH: /* BC1F, BC1T and their likely forms */
                    taken = (e->mips_fcc >> (rt >> 2u) & 1u) == (rt & 1u);
                    likely = (rt & 2u) != 0u;
                    goto relative_branch;
#endif
                case 9u: value = mips_fast_word((uint32_t)a + (uint32_t)simm); break; /* ADDIU */
                case 10u: value = (mips_fast_signed)a < simm; goto compared; /* SLTI */
                case 11u: value = a < (mips_fast_reg)simm; goto compared; /* SLTIU */
                case 12u: value = a & imm; break; /* ANDI */
                case 13u: value = a | imm; break; /* ORI */
                case 14u: value = a ^ imm; break; /* XORI */
                case 15u: value = mips_fast_word(imm); break; /* LUI */
#ifdef XXEMUL_MIPS_FAST_64
                case 25u: value = a + (mips_fast_reg)simm; break; /* DADDIU */
#endif
                case 28u: /* MUL */
                    value = mips_fast_word((uint32_t)a * (uint32_t)b);
                    break;
#if MIPS_FAST_FLOAT
                case 31u: /* EXT / DEXT: DEXT extracts at most 32 bits. */
                    value = (a >> (sa & 31u)) & imm;
#ifdef XXEMUL_MIPS_FAST_64
                    if (sa < 32u) value = mips_fast_word((uint32_t)value);
#endif
                    break;
                case MIPS_FP_ARITHMETIC:
                    if (!MIPS_FAST_COP1(e, imm, r->gpr)) goto stop;
                    r->gpr[0] = 0;
                    goto retire;
                case MIPS_FP_MADD:
                    if (!MIPS_FAST_MADD(e, imm)) goto stop;
                    goto retire;
#endif
                case 36u: { /* LBU */
                    const mips_fast_reg address = a + (mips_fast_reg)simm;
                    const uint8_t *data = mips_fast_data(process, memory, address, 1u, 0);
                    if (!data) goto stop;
                    value = *data;
                    break;
                }
                case 35u: { /* LW */
                    const mips_fast_reg address = a + (mips_fast_reg)simm;
                    const uint8_t *data;
                    if (address & 3u) goto stop;
                    data = mips_fast_data(process, memory, address, 4u, 0);
                    if (!data) goto stop;
                    value = mips_fast_word(mips_fast_load_word(data, big));
                    break;
                }
                case 40u: /* SB */
                    written = mips_fast_data(process, memory, a + (mips_fast_reg)simm, 1u, 1);
                    if (!written) goto stop;
                    *written = (uint8_t)b;
                    write_size = 1u;
                    goto stored;
                case 32u: /* LB */
                case 33u: case 37u: /* LH, LHU */
                case 41u: case 43u: /* SH, SW */
#ifdef XXEMUL_MIPS_FAST_64
                case 39u: case 55u: case 63u: /* LWU, LD, SD */
#endif
                {
                    const mips_fast_reg address = a + (mips_fast_reg)simm;
                    const unsigned size = sa;
                    const int store = (op & 8u) != 0u;
                    uint8_t *data;
                    if (address & (size - 1u)) goto stop;
                    data = mips_fast_data(process, memory, address, size, store);
                    if (!data) goto stop;
                    if (store) {
                        mips_fast_store_data(data, size, b, big);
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
                    const mips_fast_reg address = a + (indexed ? b : (mips_fast_reg)simm);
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
            if (dest) r->gpr[dest] = value;
        retire:
            continue;
        stored:
            e->mips_reservation_valid = 0;
            e->mips64_reservation_valid = 0;
            if (xxemul_risc_block_written(code, block->count * 4u, written, write_size)) {
                code_changed = 1;
                ++i;
                goto finish_block;
            }
            continue;
        compared:
            if (dest) r->gpr[dest] = value;
            /* The comparison still retires on its own when the budget ends
             * here. The branch and its delay slot follow the usual path. */
            if (decoded->compare_branch && i + 1u < count) {
                const mips_fast_op *const branch = decoded + 1;
                taken = (r->gpr[branch->rs] == r->gpr[branch->rt]) == (branch->kind == 4u);
                target = taken ? branch_pc + 8u + (mips_fast_reg)(int32_t)branch->imm : branch_pc + 12u;
                ++i;
                goto delay_slot;
            }
            continue;
        relative_branch:
            if (likely && !taken) {
                annul = 4u;
                ++i;
                goto finish_block;
            }
            target = taken ? branch_pc + 4u + (mips_fast_reg)simm : branch_pc + 8u;
        delay_slot:
            /* A page end, fault or instruction limit can leave this slot for
             * the next block or for single stepping. */
            slot = i + 1u;
            delayed = 1;
        }
        goto finish_block;
    stop:
        fault = 1;
    finish_block:
        done += i;
        if (delayed && i > slot) {
            pc = target;
            delayed = 0;
        } else {
            pc += i * 4u + annul;
        }
        if (fault) break;
        /* A back edge can reuse the decoded block within this call. Stores
         * to the cached bytes, including aliases, always force revalidation. */
        if (!code_changed && !delayed && pc == block_pc && done < limit) goto execute_block;
    }
    if (done) {
        r->pc = pc;
        e->MIPS_FAST_PENDING = delayed;
        e->MIPS_FAST_TARGET = target;
        e->windows_native_policy_locked = 1u;
        e->x86_rep_partial = 0;
    }
    return done;
}


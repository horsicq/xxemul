/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Included once for each XLEN so address wrapping and register width are
 * constants in the dispatch loop. The decoder and cached blocks are shared. */

static RV_NOINLINE RV_BLOCK_ALIGN uint64_t RV_BLOCK_RUN(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    xxemul_riscv_state *const r = &e->riscv;
    uint64_t *const x = r->x;
    const unsigned frm = r->fcsr >> 5 & 7u;
    fenv_t saved;
    int fp_active = 0;
    const int wide = RV_BLOCK_WIDE;
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    rv_block_cache *cache;
    uint64_t pc = e->riscv.pc, done = 0;
    uint64_t generation;
    uintptr_t code_low = UINTPTR_MAX, code_high = 0;

    if (!xxemul_linux_integer_begin(e, &view)) return 0;
    cache = xxemul_risc_blocks(e, sizeof(*cache));
    if (cache == NULL) return 0;
    generation = rv_block_generation(cache);

    while (done < limit) {
        rv_block *const block = &cache->block[((pc >> 1) ^ (pc >> 12)) & (RV_BLOCK_SLOTS - 1u)];
        const rv_block_op *op, *last;
        unsigned count;

        /* A direct store is the only way to change checked bytes while this
         * run owns the Linux memory view. Compare again on the next run. */
        if (block->pc != pc || block->generation != generation) {
            unsigned available;
            const uint8_t *start = rv_block_code(e, &view, &code, pc, &available);
            uintptr_t end;

            if (start == NULL) break;
            if (block->pc != pc || block->wide != wide || block->frm != frm || !block->length || block->length > available ||
                memcmp(block->bytes, start, block->length) != 0)
                rv_build_block(block, start, available, pc, wide, frm);
            end = (uintptr_t)(start + block->length);
            if ((uintptr_t)start < code_low) code_low = (uintptr_t)start;
            if (end > code_high) code_high = end;
            block->generation = generation;
        }
        /* Writes to frm and reads of fflags end the run. The cached
         * instructions are valid only for the frm they were decoded with. */
        if (block->uses_fp && !fp_active) {
            xxemul_fp_begin(&saved, FE_TONEAREST);
            fp_active = 1;
        }
    execute_block:
        count = block->count;
        if (!count) break;
        if (limit - done < count) count = (unsigned)(limit - done);
        last = block->op + count;

        for (op = block->op; op != last; ++op) {
            uint64_t value, address, target;
            unsigned width;
            uint8_t *data;

            switch (op->kind) {
                case RV_NOP: break;
                case RV_VALUE: x[op->d] = op->imm; break;
                case RV_VALUE_PAIR:
                    x[op->d] = op->imm;
                    if (op + 1 != last) {
                        ++op;
                        x[op->d] = op->imm;
                    }
                    break;
                case RV_MOVE: x[op->d] = x[op->b]; break;
                case RV_MOVEW: x[op->d] = rv_fast_width(x[op->b], 0); break;
                case RV_MOVE_PAIR:
                    x[op->d] = rv_fast_width(x[op->b], wide && op->bits == 64u);
                    if (op + 1 != last) {
                        ++op;
                        x[op->d] = rv_fast_width(x[op->b], wide && op->bits == 64u);
                    }
                    break;
                case RV_ADDI: x[op->d] = x[op->a] + op->imm; break;
                case RV_ADDIW: x[op->d] = rv_fast_width(x[op->a] + op->imm, 0); break;
                case RV_ADDI_PAIR:
                    x[op->d] = rv_fast_width(x[op->a] + op->imm, wide && op->bits == 64u);
                    if (op + 1 != last) {
                        ++op;
                        x[op->d] = rv_fast_width(x[op->a] + op->imm, wide && op->bits == 64u);
                    }
                    break;
                case RV_ADDI_BRANCH:
                    x[op->d] = rv_fast_width(x[op->a] + op->imm, wide && op->bits == 64u);
                    goto paired_branch;
                case RV_ADD: x[op->d] = x[op->a] + x[op->b]; break;
                case RV_ADDW: x[op->d] = rv_fast_width(x[op->a] + x[op->b], 0); break;
                case RV_ADD_PAIR:
                    x[op->d] = rv_fast_width(x[op->a] + x[op->b], wide && op->bits == 64u);
                    if (op + 1 != last) {
                        ++op;
                        x[op->d] = rv_fast_width(x[op->a] + x[op->b], wide && op->bits == 64u);
                    }
                    break;
                case RV_ADD_BRANCH:
                    x[op->d] = rv_fast_width(x[op->a] + x[op->b], wide && op->bits == 64u);
                    goto paired_branch;
                case RV_SUB: value = x[op->a] - x[op->b]; goto write;
                case RV_XOR: value = x[op->a] ^ x[op->b]; goto write;
                case RV_XOR_BRANCH:
                    x[op->d] = rv_fast_width(x[op->a] ^ x[op->b], wide);
                paired_branch:
                    if (op + 1 != last) {
                        ++op;
                        if (rv_branch_taken(op, x, wide)) goto taken;
                    }
                    break;
                case RV_OR: value = x[op->a] | x[op->b]; goto write;
                case RV_AND: value = x[op->a] & x[op->b]; goto write;
                case RV_XORI: value = x[op->a] ^ op->imm; goto write;
                case RV_ORI: value = x[op->a] | op->imm; goto write;
                case RV_ANDI: value = x[op->a] & op->imm; goto write;
                case RV_SLLI:
                    value = x[op->a] << op->imm;
                    x[op->d] = rv_fast_width(value, op->bits == 64u);
                    break;
                case RV_SRLI:
                    value = op->bits == 64u ? x[op->a] >> op->imm : (uint32_t)x[op->a] >> op->imm;
                    x[op->d] = rv_fast_width(value, op->bits == 64u);
                    break;
                case RV_SLT:
                    x[op->d] = (int64_t)rv_fast_width(x[op->a], wide) < (int64_t)rv_fast_width(x[op->b], wide);
                    break;
                case RV_SLTU:
                    x[op->d] = (x[op->a] & address_mask) < (x[op->b] & address_mask);
                    break;
                case RV_ALUI:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), op->imm, op->bits);
                    break;
                case RV_ALU:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), rv_fast_width(x[op->b], wide), op->bits);
                    break;
                case RV_MUL:
                    x[op->d] = rv_multiply(op->funct, x[op->a], x[op->b], op->bits);
                    break;
                case RV_LOAD_BYTE_STORE:
                    if (!rv_fast_load(&view, op, x, address_mask, 1u)) goto stopped;
                    if (op + 1 == last) break;
                    ++op;
                    goto store_byte;
                case RV_LOAD_BYTE_PAIR:
                    if (!rv_fast_load(&view, op, x, address_mask, 1u)) goto stopped;
                    if (op + 1 == last) break;
                    ++op;
                    /* fall through */
                case RV_LOAD_BYTE:
                    if (!rv_fast_load(&view, op, x, address_mask, 1u)) goto stopped;
                    break;
                case RV_LOAD_WORD_PAIR:
                    if (!rv_fast_load(&view, op, x, address_mask, 4u)) goto stopped;
                    if (op + 1 == last) break;
                    ++op;
                    /* fall through */
                case RV_LOAD_WORD:
                    if (!rv_fast_load(&view, op, x, address_mask, 4u)) goto stopped;
                    break;
                case RV_LOAD_DOUBLE_PAIR:
                    if (!rv_fast_load(&view, op, x, address_mask, 8u)) goto stopped;
                    if (op + 1 == last) break;
                    ++op;
                    /* fall through */
                case RV_LOAD_DOUBLE:
                    if (!rv_fast_load(&view, op, x, address_mask, 8u)) goto stopped;
                    break;
                case RV_LOAD:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    data = rv_fast_data(&view, address, width, 0);
                    if (data == NULL) goto stopped;
                    value = xxemul_integer_load(data, width, 1);
                    if (op->d) x[op->d] = op->funct & 4u ? value : rv_sext(value, 8u * width);
                    break;
                case RV_STORE_BYTE_BRANCH:
                    data = rv_fast_store_byte(&view, op, x, address_mask);
                    if (data == NULL) goto stopped;
                    if (rv_fast_code_written(code_low, code_high, data, 1u)) goto code_written;
                    goto paired_branch;
                case RV_STORE_BYTE_PAIR:
                    data = rv_fast_store_byte(&view, op, x, address_mask);
                    if (data == NULL) goto stopped;
                    if (rv_fast_code_written(code_low, code_high, data, 1u)) goto code_written;
                    if (op + 1 == last) break;
                    ++op;
                    /* fall through */
                case RV_STORE_BYTE:
                store_byte:
                    data = rv_fast_store_byte(&view, op, x, address_mask);
                    if (data == NULL) goto stopped;
                    if (rv_fast_code_written(code_low, code_high, data, 1u)) goto code_written;
                    break;
                case RV_STORE_WORD:
                    address = (x[op->a] + op->imm) & address_mask;
                    data = rv_fast_data(&view, address, 4u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 4u, x[op->b], 1);
                    width = 4u;
                    goto stored;
                case RV_STORE_DOUBLE:
                    address = x[op->a] + op->imm;
                    data = rv_fast_data(&view, address, 8u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 8u, x[op->b], 1);
                    width = 8u;
                    goto stored;
                case RV_STORE:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    data = rv_fast_data(&view, address, width, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, width, x[op->b], 1);
                    goto stored;
                case RV_FSTORE:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    data = rv_fast_data(&view, address, width, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, width, r->f[op->b], 1);
                stored:
                    if (rv_fast_code_written(code_low, code_high, data, width)) goto code_written;
                    break;
                case RV_FLOAD:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    data = rv_fast_data(&view, address, width, 0);
                    if (data == NULL) goto stopped;
                    value = xxemul_integer_load(data, width, 1);
                    r->f[op->d] = width == 8u ? value : rv_box((uint32_t)value);
                    break;
                case RV_FP:
                    r->f[op->d] = rv_fp_value(r, op->a, op->b, op->bits, op->alternate, op->funct);
                    break;
                case RV_FP_INT:
                    value = rv_fp_value(r, op->a, op->b, op->bits, op->alternate, op->funct);
                    if (op->d) x[op->d] = value;
                    break;
                /* For the ordinary FMADD path, precision, signs, and
                 * rounding have already been resolved by the decoder. */
                case RV_FP_FMADD_S:
                    r->f[op->d] = rv_put32(fmaf(rv_f32(r->f[op->a]), rv_f32(r->f[op->b]), rv_f32(r->f[op->imm])));
                    break;
                case RV_FP_FMADD_D:
                    r->f[op->d] = rv_put64(fma(rv_f64(r->f[op->a]), rv_f64(r->f[op->b]), rv_f64(r->f[op->imm])));
                    break;
                case RV_FP_FUSED: {
                    const rv_rounding rm = {op->funct, &r->fcsr};
                    r->f[op->d] = rv_fp_fused(r->f[op->a], r->f[op->b], r->f[op->imm], op->alternate, op->bits, rm);
                    break;
                }
                case RV_JALR:
                    target = (x[op->a] + op->imm) & ~UINT64_C(1);
                    goto link;
                case RV_JAL:
                    target = op->imm;
                link:
                    if (op->d) x[op->d] = rv_fast_width(pc + op->end, wide);
                    goto jumped;
                case RV_BEQ:
                    if (!((x[op->a] ^ x[op->b]) & address_mask)) goto taken;
                    break;
                case RV_BNE:
                    if ((x[op->a] ^ x[op->b]) & address_mask) goto taken;
                    break;
                case RV_BLT:
                    if ((int64_t)rv_fast_width(x[op->a], wide) < (int64_t)rv_fast_width(x[op->b], wide)) goto taken;
                    break;
                case RV_BGE:
                    if ((int64_t)rv_fast_width(x[op->a], wide) >= (int64_t)rv_fast_width(x[op->b], wide)) goto taken;
                    break;
                case RV_BLTU:
                    if ((x[op->a] & address_mask) < (x[op->b] & address_mask)) goto taken;
                    break;
                case RV_BGEU:
                    if ((x[op->a] & address_mask) >= (x[op->b] & address_mask)) goto taken;
                    break;
            }
            continue;
        write:
            x[op->d] = rv_fast_width(value, wide);
            continue;
        taken:
            target = op->imm;
        jumped:
            done += (uint64_t)(op + 1 - block->op);
            target &= address_mask;
            if (target == pc && done < limit) goto execute_block;
            pc = target;
            goto enter_block;
        }
        pc = (pc + op[-1].end) & address_mask;
        done += (uint64_t)(op - block->op);
    enter_block:
        continue;
    code_written:
        /* Restart after this store so even the rest of the current block
         * is checked again. The host range also catches writable aliases. */
        pc = (pc + op->end) & address_mask;
        done += (uint64_t)(op + 1 - block->op);
        generation = rv_block_generation(cache);
        code_low = UINTPTR_MAX;
        code_high = 0;
        continue;
    stopped:
        /* A failing operation has made no changes. Its offset is the end
         * of the last instruction completed in this block. */
        if (op != block->op) pc = (pc + op[-1].end) & address_mask;
        done += (uint64_t)(op - block->op);
        break;
    }
    if (fp_active) rv_fp_end(r, &saved);
    if (done) {
        e->riscv.pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}

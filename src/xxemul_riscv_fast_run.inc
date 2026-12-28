/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Included once for each XLEN so address wrapping and register width are
 * constants in the dispatch loop. The decoder and cached blocks are shared. */

static RV_NOINLINE uint64_t RV_BLOCK_RUN(xxemul *e, uint64_t limit)
{
    xxemul_linux_integer_view view;
    xxemul_linux_integer_code code = {1u, NULL};
    xxemul_riscv_state *const r = &e->riscv;
    uint64_t *const x = r->x;
    const int fp_ready = (r->fcsr & ~UINT32_C(31)) == 0;
    const int wide = RV_BLOCK_WIDE;
    const uint64_t address_mask = wide ? UINT64_MAX : UINT32_MAX;
    rv_block *blocks, *block;
    uint64_t pc = e->riscv.pc, done = 0;
    unsigned i = 0u;

    if (!xxemul_linux_integer_begin(e, &view)) return 0;
    blocks = xxemul_risc_blocks(e, RV_BLOCK_SLOTS * sizeof(*blocks));
    if (blocks == NULL) return 0;

    while (done < limit) {
        block = &blocks[((pc >> 1) ^ (pc >> 12)) & (RV_BLOCK_SLOTS - 1u)];
        unsigned available, count;
        const uint8_t *start = rv_block_code(e, &view, &code, pc, &available);

        if (start == NULL) break;
        if (block->pc != pc || block->wide != wide || !block->length || block->length > available ||
            memcmp(block->bytes, start, block->length) != 0)
            rv_build_block(block, start, available, pc, wide);
    execute_block:
        count = block->count;
        if (!count) break;
        if (limit - done < count) count = (unsigned)(limit - done);

        for (i = 0u; i < count; ++i) {
            const rv_block_op *op = &block->op[i];
            uint64_t value, address, target;
            unsigned width;
            uint8_t *data;

            switch (op->kind) {
                case RV_NOP: break;
                case RV_VALUE: x[op->d] = op->imm; break;
                case RV_MOVE: x[op->d] = x[op->b]; break;
                case RV_MOVEW: x[op->d] = rv_fast_width(x[op->b], 0); break;
                case RV_ADDI: x[op->d] = x[op->a] + op->imm; break;
                case RV_ADDIW: x[op->d] = rv_fast_width(x[op->a] + op->imm, 0); break;
                case RV_ADD: x[op->d] = x[op->a] + x[op->b]; break;
                case RV_ADDW: x[op->d] = rv_fast_width(x[op->a] + x[op->b], 0); break;
                case RV_SUB: value = x[op->a] - x[op->b]; goto write;
                case RV_XOR: value = x[op->a] ^ x[op->b]; goto write;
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
                case RV_ALUI:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), op->imm, op->bits);
                    break;
                case RV_ALU:
                    x[op->d] = rv_alu(op->funct, op->alternate, rv_fast_width(x[op->a], wide), rv_fast_width(x[op->b], wide), op->bits);
                    break;
                case RV_MUL:
                    x[op->d] = rv_multiply(op->funct, x[op->a], x[op->b], op->bits);
                    break;
                case RV_LOAD_BYTE:
                    address = (x[op->a] + op->imm) & address_mask;
                    data = xxemul_linux_integer_data(&view, address, 1u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = *data;
                    break;
                case RV_LOAD_WORD:
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & 3u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 4u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = rv_fast_width(xxemul_integer_word(data, 1), 0);
                    break;
                case RV_LOAD_DOUBLE:
                    address = x[op->a] + op->imm;
                    if (address & 7u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 8u, 0);
                    if (data == NULL) goto stopped;
                    if (op->d) x[op->d] = xxemul_integer_load(data, 8u, 1);
                    break;
                case RV_LOAD:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 0);
                    if (data == NULL) goto stopped;
                    value = xxemul_integer_load(data, width, 1);
                    if (op->d) x[op->d] = op->funct & 4u ? value : rv_sext(value, 8u * width);
                    break;
                case RV_STORE_BYTE:
                    address = (x[op->a] + op->imm) & address_mask;
                    data = xxemul_linux_integer_data(&view, address, 1u, 1);
                    if (data == NULL) goto stopped;
                    *data = (uint8_t)x[op->b];
                    width = 1u;
                    goto stored;
                case RV_STORE_WORD:
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & 3u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 4u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 4u, x[op->b], 1);
                    width = 4u;
                    goto stored;
                case RV_STORE_DOUBLE:
                    address = x[op->a] + op->imm;
                    if (address & 7u) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, 8u, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, 8u, x[op->b], 1);
                    width = 8u;
                    goto stored;
                case RV_STORE:
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, width, x[op->b], 1);
                    goto stored;
                case RV_FSTORE:
                    if (!fp_ready) goto stopped;
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 1);
                    if (data == NULL) goto stopped;
                    xxemul_integer_store(data, width, r->f[op->b], 1);
                stored:
                    if (xxemul_risc_block_written(start, block->length, data, width)) {
                        target = pc + op->end;
                        goto jumped;
                    }
                    break;
                case RV_FLOAD:
                    if (!fp_ready) goto stopped;
                    width = op->bits;
                    address = (x[op->a] + op->imm) & address_mask;
                    if (address & (width - 1u)) goto stopped;
                    data = xxemul_linux_integer_data(&view, address, width, 0);
                    if (data == NULL) goto stopped;
                    value = xxemul_integer_load(data, width, 1);
                    r->f[op->d] = width == 8u ? value : rv_box((uint32_t)value);
                    break;
                case RV_FP:
                    if (!fp_ready) goto stopped;
                    r->f[op->d] = rv_fp_value(r, op->a, op->b, op->bits, op->alternate, op->funct);
                    break;
                case RV_FP_INT:
                    if (!fp_ready) goto stopped;
                    value = rv_fp_value(r, op->a, op->b, op->bits, op->alternate, op->funct);
                    if (op->d) x[op->d] = value;
                    break;
                case RV_FP_FUSED:
                    if (!fp_ready) goto stopped;
                    r->f[op->d] = rv_fp_fused(r->f[op->a], r->f[op->b], r->f[op->imm], op->alternate, op->bits, op->funct);
                    break;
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
            ++i;
            target &= address_mask;
            /* A store to this block jumps to the following instruction.
             * Only a guest branch can return to the start without validation. */
            if (target == pc && i < limit - done) {
                done += i;
                goto execute_block;
            }
            pc = target;
            goto next_block;
        }
        pc = (pc + block->op[i - 1u].end) & address_mask;
    next_block:
        done += i;
        i = 0u;
    }
    goto complete;
stopped:
    /* The failing operation has made no changes. Its offset is the end
     * of the last instruction completed in this block. */
    if (i) pc = (pc + block->op[i - 1u].end) & address_mask;
    done += i;
complete:
    if (done) {
        e->riscv.pc = pc;
        xxemul_linux_integer_end(e);
    }
    return done;
}

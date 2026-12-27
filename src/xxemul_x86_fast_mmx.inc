/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * MMX translation and execution for flat guests. condition and stack_size
 * hold the destination and source MMX registers, address_size the operation.
 */

/* Both widths read the old lanes even when the registers alias. */
static inline void xxemul_x86_fast_shuffle_words(uint8_t *dest, const uint8_t *src, unsigned order)
{
    uint8_t shuffled[8];
    for (unsigned i = 0u; i < 4u; ++i)
        memcpy(shuffled + i * 2u, src + (order >> (i * 2u) & 3u) * 2u, 2u);
    memcpy(dest, shuffled, sizeof(shuffled));
}

static inline void xxemul_x86_fast_shuffle_bytes(uint8_t *dest, const uint8_t *mask, unsigned width)
{
    uint8_t shuffled[16];
    for (unsigned i = 0u; i < width; ++i)
        shuffled[i] = mask[i] & 0x80u ? 0u : dest[mask[i] & (width - 1u)];
    memcpy(dest, shuffled, width);
}

static inline void xxemul_x86_fast_align_right(uint8_t *dest, const uint8_t *src, unsigned width, unsigned count)
{
    uint8_t joined[32];
    if (count >= width * 2u) {
        memset(dest, 0, width);
        return;
    }
    memcpy(joined, src, width);
    memcpy(joined + width, dest, width);
    /* A 16-byte result can extend past the two inputs. */
    if (count > width) {
        memcpy(dest, joined + count, width * 2u - count);
        memset(dest + width * 2u - count, 0, count - width);
    } else memcpy(dest, joined + count, width);
}

static int xxemul_x86_fast_uses_mmx(const cdisasm_x86_instruction *instruction)
{
    return instruction->name_id == CDISASM_X86_NAME_EMMS ||
           (instruction->operand_count >= 2u &&
            (xxemul_mmx_register(&instruction->opcode[0]) || xxemul_mmx_register(&instruction->opcode[1])));
}

static int xxemul_x86_fast_mmx_source(const xxemul *emulator, const cdisasm_x86_operand *operand, uint8_t size, xxemul_x86_fast_operation *fast)
{
    if (xxemul_mmx_register(operand)) {
        fast->stack_size = (uint8_t)(operand->reg - CDISASM_X86_REG_MM0);
        fast->source_size = 8u;
        return 1;
    }
    return operand->type == CDISASM_OPERAND_MEMORY && operand->size == size && xxemul_x86_fast_source(emulator, operand, fast);
}

static int xxemul_x86_fast_translate_mmx(const xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_x86_fast_operation *fast)
{
    const cdisasm_x86_operand *dest = &instruction->opcode[0], *src = &instruction->opcode[1];
    const int into = xxemul_mmx_register(dest);
    const int from = xxemul_mmx_register(src);
    const unsigned name = instruction->name_id;
    int operation;
    uint8_t width;

    if (name == CDISASM_X86_NAME_EMMS) {
        fast->kind = XXEMUL_FAST_EMMS;
        return instruction->operand_count == 0u;
    }
#if !XXEMUL_LITTLE_ENDIAN_HOST
    /* Some of the step interpreter's packed operations use native lane
     * layout. Keep their results independent of fast-path eligibility. */
    if (name != CDISASM_X86_NAME_MOVD && name != CDISASM_X86_NAME_MOVQ && name != CDISASM_X86_NAME_PMOVMSKB) return 0;
#endif
    if (instruction->operand_count != 2u && instruction->operand_count != 3u) return 0;
    if (into) {
        if (dest->size != 8u) return 0;
        fast->condition = (uint8_t)(dest->reg - CDISASM_X86_REG_MM0);
    }
    if (instruction->operand_count == 3u) {
        if (!into || instruction->opcode[2].type != CDISASM_OPERAND_IMMEDIATE) return 0;
        if (name == CDISASM_X86_NAME_PSHUFW) fast->kind = XXEMUL_FAST_MMX_SHUFFLE_WORDS;
        else if (name == CDISASM_X86_NAME_PALIGNR) fast->kind = XXEMUL_FAST_MMX_ALIGN_RIGHT;
        else return 0;
        fast->immediate = (uint8_t)instruction->opcode[2].imm;
        return xxemul_x86_fast_mmx_source(emulator, src, 8u, fast);
    }
    if (name == CDISASM_X86_NAME_PSHUFB) {
        fast->kind = XXEMUL_FAST_MMX_SHUFFLE_BYTES;
        return into && xxemul_x86_fast_mmx_source(emulator, src, 8u, fast);
    }
    if (name == CDISASM_X86_NAME_MOVD || name == CDISASM_X86_NAME_MOVQ) {
        width = name == CDISASM_X86_NAME_MOVD ? 4u : 8u;
        if (into) {
            if (from) {
                fast->kind = XXEMUL_FAST_MMX_MOVE;
                fast->stack_size = (uint8_t)(src->reg - CDISASM_X86_REG_MM0);
                return width == 8u && src->size == 8u;
            }
            fast->kind = XXEMUL_FAST_MMX_LOAD;
            return xxemul_mmx_scalar(src, width) &&
                   (width == 4u || src->type == CDISASM_OPERAND_MEMORY || emulator->mode == XXEMUL_MODE_X86_64) &&
                   xxemul_x86_fast_source(emulator, src, fast);
        }
        fast->kind = XXEMUL_FAST_MMX_STORE;
        if (!from || src->size != 8u || !xxemul_mmx_scalar(dest, width) ||
            (width == 8u && dest->type == CDISASM_OPERAND_REGISTER && emulator->mode != XXEMUL_MODE_X86_64)) return 0;
        fast->stack_size = (uint8_t)(src->reg - CDISASM_X86_REG_MM0);
        return xxemul_x86_fast_destination(emulator, dest, fast);
    }
    if (name == CDISASM_X86_NAME_PMOVMSKB) {
        if (!from || dest->type != CDISASM_OPERAND_REGISTER || !xxemul_mmx_scalar(dest, 4u)) return 0;
        fast->kind = XXEMUL_FAST_MMX_SIGNS;
        fast->stack_size = (uint8_t)(src->reg - CDISASM_X86_REG_MM0);
        return xxemul_x86_fast_destination(emulator, dest, fast);
    }
    if (!into) return 0;
    operation = xxemul_x86_packed_operation(instruction->name_id);
    /* The step interpreter does not implement MMX PSRLD. */
    if (operation < 0 || operation >= XXEMUL_PACKED128_ADDPS || operation == XXEMUL_PACKED128_PSRLD ||
        operation == XXEMUL_PACKED128_PUNPCKLQDQ || operation == XXEMUL_PACKED128_PUNPCKHQDQ) return 0;
    fast->address_size = (uint8_t)operation;
    if (src->type == CDISASM_OPERAND_IMMEDIATE) {
        if (operation < XXEMUL_PACKED128_PSLLW || operation > XXEMUL_PACKED128_PSRAD || src->size != 1u || src->imm > 255u) return 0;
        fast->kind = XXEMUL_FAST_MMX_SHIFT;
        fast->immediate = src->imm;
        return 1;
    }
    width = operation >= XXEMUL_PACKED128_PUNPCKLBW && operation <= XXEMUL_PACKED128_PUNPCKLDQ ? 4u : 8u;
    /* The step path checks these decoded sizes, even for registers. */
    if ((operation == XXEMUL_PACKED128_PUNPCKLWD && src->size != 4u) ||
        (operation == XXEMUL_PACKED128_PUNPCKHDQ && src->size != 8u)) return 0;
    fast->kind = XXEMUL_FAST_MMX_PACKED;
    return xxemul_x86_fast_mmx_source(emulator, src, width, fast);
}

/* Returns 1 with a result for the ordinary register or memory operand. */
static inline int xxemul_x86_fast_execute_mmx(xxemul *emulator, const xxemul_x86_fast_operation *fast, const uint8_t *data, uint64_t right, uint64_t *result)
{
    uint8_t *const dest = emulator->x87_raw[fast->condition];
    const uint8_t *const other = emulator->x87_raw[fast->stack_size];
    const uint8_t *const src = fast->memory == XXEMUL_FAST_MEMORY_SOURCE ? data : other;

    switch (fast->kind) {
        case XXEMUL_FAST_MMX_MOVE:
            xxemul_mmx_write(emulator, fast->condition, xxemul_mmx_bits(emulator, fast->stack_size));
            return 0;
        case XXEMUL_FAST_MMX_LOAD:
            xxemul_mmx_write(emulator, fast->condition, right);
            return 0;
        case XXEMUL_FAST_MMX_STORE:
            *result = xxemul_mmx_bits(emulator, fast->stack_size);
            xxemul_mmx_enter(emulator);
            return 1;
        case XXEMUL_FAST_MMX_SIGNS:
            *result = xxemul_packed64_byte_signs(other);
            xxemul_mmx_enter(emulator);
            return 1;
        case XXEMUL_FAST_MMX_PACKED:
            xxemul_packed64_binary(fast->address_size, dest, src, fast->source_size);
            break;
        case XXEMUL_FAST_MMX_SHIFT: {
            const uint8_t count[8] = {(uint8_t)fast->immediate};
            xxemul_packed64_binary(fast->address_size, dest, count, 8u);
            break;
        }
        case XXEMUL_FAST_MMX_SHUFFLE_WORDS:
            xxemul_x86_fast_shuffle_words(dest, src, (unsigned)fast->immediate);
            break;
        case XXEMUL_FAST_MMX_SHUFFLE_BYTES:
            xxemul_x86_fast_shuffle_bytes(dest, src, 8u);
            break;
        case XXEMUL_FAST_MMX_ALIGN_RIGHT:
            xxemul_x86_fast_align_right(dest, src, 8u, (unsigned)fast->immediate);
            break;
        default: /* EMMS */
            xxemul_mmx_empty(emulator);
            return 0;
    }
    xxemul_mmx_written(emulator, fast->condition);
    return 0;
}

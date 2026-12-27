/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 */

/* The selected base-MMX slice uses the low64 of physical x87 registers.
 * Numeric x87 caches are deliberately not consulted for packed bit operations. */
static int xxemul_mmx_register(const cdisasm_x86_operand *op)
{
    return op->type == CDISASM_OPERAND_REGISTER && op->reg >= CDISASM_X86_REG_MM0 && op->reg <= CDISASM_X86_REG_MM7;
}

static int xxemul_mmx_instruction(const cdisasm_x86_instruction *insn)
{
    unsigned i;
    if (insn->name_id == CDISASM_X86_NAME_EMMS) return 1;
    for (i = 0; i < insn->operand_count; ++i)
        if (xxemul_mmx_register(&insn->opcode[i])) return 1;
    return 0;
}

static inline uint64_t xxemul_mmx_bits(const xxemul *e, unsigned reg)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    uint64_t value;
    memcpy(&value, e->x87_raw[reg], sizeof(value));
#else
    uint64_t value = 0u;
    for (unsigned i = 0u; i < 8u; ++i) value |= (uint64_t)e->x87_raw[reg][i] << (i * 8u);
#endif
    return value;
}

static inline void xxemul_mmx_enter(xxemul *e)
{
    e->x87_top = 0u;
    e->x87_tags = 0u;
    e->x87_status &= UINT16_C(0xc7ff);
}

static inline void xxemul_mmx_written(xxemul *e, unsigned reg)
{
    e->x87_raw[reg][8] = e->x87_raw[reg][9] = 0xffu;
    xxemul_mmx_enter(e);
}

static inline void xxemul_mmx_write(xxemul *e, unsigned reg, uint64_t value)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    memcpy(e->x87_raw[reg], &value, sizeof(value));
#else
    for (unsigned i = 0u; i < 8u; ++i) e->x87_raw[reg][i] = (uint8_t)(value >> (i * 8u));
#endif
    xxemul_mmx_written(e, reg);
}

static inline int xxemul_mmx_available(const xxemul *e)
{
    return !(e->dos_mode && (e->dos_cr0 & 0x0cu)) && !(e->x87_status & (uint16_t)~e->x87_control & 0x003fu);
}

static int xxemul_mmx_scalar(const cdisasm_x86_operand *op, unsigned width)
{
    if (op->size != width) return 0;
    if (op->type == CDISASM_OPERAND_MEMORY) return 1;
    if (op->type != CDISASM_OPERAND_REGISTER) return 0;
    return width == 4u ? op->reg >= CDISASM_X86_REG_EAX && op->reg <= CDISASM_X86_REG_R15D : op->reg >= CDISASM_X86_REG_RAX && op->reg <= CDISASM_X86_REG_R15;
}

static inline void xxemul_mmx_empty(xxemul *e)
{
    e->x87_top = 0u;
    e->x87_tags = UINT16_C(0xffff);
    e->x87_status &= UINT16_C(0xc7ff);
    /* The physical register file is now empty; drop any stale numeric
     * cache so a later x87 instruction bridges from the empty file
     * instead of resurrecting pre-EMMS values. */
    memset(e->x87_stack, 0, sizeof(e->x87_stack));
    memset(e->x87_int_val, 0, sizeof(e->x87_int_val));
    memset(e->x87_is_int, 0, sizeof(e->x87_is_int));
    e->x87_depth = 0u;
}

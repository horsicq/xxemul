/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static uint64_t avx_get(const uint8_t *p, unsigned n)
{
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= (uint64_t)p[i] << (8u * i);
    return v;
}

static void avx_put(uint8_t *p, unsigned n, uint64_t v)
{
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

static int avx_reg(const cdisasm_x86_operand *o)
{
    if (o->type != CDISASM_OPERAND_REGISTER) return -1;
    if (o->reg >= CDISASM_X86_REG_XMM0 && o->reg <= CDISASM_X86_REG_XMM15) return o->reg - CDISASM_X86_REG_XMM0;
    if (o->reg >= CDISASM_X86_REG_YMM0 && o->reg <= CDISASM_X86_REG_YMM15) return o->reg - CDISASM_X86_REG_YMM0;
    return -1;
}

static xxemul_status avx_fault(xxemul *e, uint64_t address, int writing)
{
    e->fault_address = address;
    e->fault_address_valid = 1;
    e->fault_access = writing ? 1u : 0u;
    if (e->windows) e->windows_exception_code = UINT32_C(0xc0000005);
    return XXEMUL_STATUS_ADDRESS_FAULT;
}

static xxemul_status avx_address(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o,
                                 uint64_t ip, unsigned n, unsigned alignment, int writing, uint64_t *address)
{
    cdisasm_x86_operand mem = *o;
    mem.size = (uint8_t)n;
    xxemul_status s = xxemul_x86_effective_address(e, in, &mem, ip, address);
    if (s == XXEMUL_STATUS_OK && alignment && (*address & (alignment - 1u))) return avx_fault(e, *address, writing);
    if (s == XXEMUL_STATUS_OK && e->mode == XXEMUL_MODE_X86_64) {
        uint64_t last = *address + n - 1u;
        if (last < *address || ((*address >> 47u) != 0u && (*address >> 47u) != UINT64_C(0x1ffff)) ||
            ((last >> 47u) != 0u && (last >> 47u) != UINT64_C(0x1ffff))) return avx_fault(e, *address, writing);
    }
    return s;
}

static xxemul_status avx_preflight_memory(xxemul *e, uint64_t address, unsigned n)
{
    uint8_t probe[32];
#if XXEMUL_ENABLE_WINDOWS
    if (e->windows)
        return xxemul_windows_memory_access(e->windows, address, n, 1u, 1) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_ADDRESS_FAULT;
#endif
#if XXEMUL_ENABLE_MSDOS
    if (e->dos_mode) {
        if (xxemul_x86_win16_memory(e, address, n)) return XXEMUL_STATUS_OK;
        return xxemul_x86_dos_preflight_write(e, (uint32_t)address, n);
    }
#endif
    /* Flat mappings use the same accessible ranges for reads and writes. */
    if (n > sizeof(probe)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_status s = xxemul_read_memory(e, address, probe, n);
    return s == XXEMUL_STATUS_OK ? s : avx_fault(e, address, 1);
}

static xxemul_status avx_preflight_write(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o,
                                         uint64_t ip, unsigned n)
{
    uint64_t address;
    xxemul_status s = avx_address(e, in, o, ip, n, 0u, 1, &address);
    return s == XXEMUL_STATUS_OK ? avx_preflight_memory(e, address, n) : s;
}

static xxemul_status avx_read(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o,
                              uint64_t ip, uint8_t *p, unsigned n, unsigned alignment)
{
    int reg = avx_reg(o);
    uint64_t address;
    if (reg >= 0) {
        unsigned available = o->reg >= CDISASM_X86_REG_YMM0 && o->reg <= CDISASM_X86_REG_YMM15 ? 32u : 16u;
        if (reg >= (e->mode == XXEMUL_MODE_X86_64 ? 16 : 8) || n > available)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memcpy(p, e->x86.xmm[reg], n < 16u ? n : 16u);
        if (n > 16u) memcpy(p + 16u, e->x86.ymm_hi[reg], n - 16u);
        return XXEMUL_STATUS_OK;
    }
    if (o->type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_address(e, in, o, ip, n, alignment, 0, &address);
    return s == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(e, address, p, n, 0) : s;
}

static xxemul_status avx_write(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o,
                               uint64_t ip, const uint8_t *p, unsigned n, unsigned alignment)
{
    int reg = avx_reg(o);
    uint64_t address;
    if (reg >= 0) {
        if (reg >= (e->mode == XXEMUL_MODE_X86_64 ? 16 : 8) || n > 32u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memcpy(e->x86.xmm[reg], p, n < 16u ? n : 16u);
        if (n < 16u) memset(e->x86.xmm[reg] + n, 0, 16u - n);
        if (n > 16u) memcpy(e->x86.ymm_hi[reg], p + 16u, n - 16u);
        else if (in->opcode_flags & CDISASM_PREFIX_VEX) memset(e->x86.ymm_hi[reg], 0, 16u);
        return XXEMUL_STATUS_OK;
    }
    if (o->type != CDISASM_OPERAND_MEMORY) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_address(e, in, o, ip, n, alignment, 1, &address);
    return s == XXEMUL_STATUS_OK ? xxemul_x86_guest_memory(e, address, (void *)p, n, 1) : s;
}

static xxemul_status avx_scalar_read(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o, uint64_t ip, uint64_t *value)
{
    uint8_t bytes[8];
    if (o->type != CDISASM_OPERAND_MEMORY) return xxemul_x86_read_operand(e, in, o, ip, value);
    if (!o->size || o->size > 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    xxemul_status s = avx_read(e, in, o, ip, bytes, o->size, 0u);
    if (s == XXEMUL_STATUS_OK) *value = avx_get(bytes, o->size);
    return s;
}

static xxemul_status avx_scalar_write(xxemul *e, const cdisasm_x86_instruction *in, const cdisasm_x86_operand *o, uint64_t ip, uint64_t value)
{
    uint8_t bytes[8];
    if (o->type != CDISASM_OPERAND_MEMORY) return xxemul_x86_write_operand(e, in, o, ip, value);
    if (!o->size || o->size > 8u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    avx_put(bytes, o->size, value);
    return avx_write(e, in, o, ip, bytes, o->size, 0u);
}

#include "xxemul_x86_avx_integer.inc"
#include "xxemul_x86_features.h"
#include "xxemul_x86_avx_packed.inc"
#include "xxemul_x86_avx_float.inc"
#include "xxemul_x86_avx_moves.inc"
#include "xxemul_x86_avx_state.inc"

static xxemul_status avx_execute(xxemul *e, const cdisasm_x86_instruction *in, uint64_t ip, int *handled, cdisasm_x86_reg_id segment)
{
    if (handled) *handled = 1;
    if (e->mode == XXEMUL_MODE_X86_16 || (in->opcode_flags & (CDISASM_PREFIX_EVEX | CDISASM_PREFIX_REX2)))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    switch (in->name_id) {
#include "xxemul_x86_avx_cases.inc"
        case CDISASM_X86_NAME_VZEROUPPER:
        case CDISASM_X86_NAME_VZEROALL:
            for (unsigned i = 0; i < (e->mode == XXEMUL_MODE_X86_64 ? 16u : 8u); ++i) {
                memset(e->x86.ymm_hi[i], 0, 16u);
                if (in->name_id == CDISASM_X86_NAME_VZEROALL) memset(e->x86.xmm[i], 0, 16u);
            }
            return XXEMUL_STATUS_OK;
        case CDISASM_X86_NAME_XGETBV:
            if ((uint32_t)e->x86.gpr[XXEMUL_X86_RCX] != 0u) return avx_fault(e, 0u, 0);
            e->x86.gpr[XXEMUL_X86_RAX] = 7u;
            e->x86.gpr[XXEMUL_X86_RDX] = 0u;
            return XXEMUL_STATUS_OK;
        default:
            if (handled) *handled = 0;
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
}

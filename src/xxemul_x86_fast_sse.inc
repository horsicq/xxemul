/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * SSE and SSE2 instructions for the fast path of flat guests: how they are
 * translated and executed. Included by xxemul_x86_fast.inc. The results are
 * those of xxemul_x86_step(), bit for bit.
 *
 * Fields: condition is the first XMM register, stack_size the second, and
 * address_size the operation (of XXEMUL_FAST_XMM_PACKED and _SCALAR_*). */

static uint64_t xxemul_x86_sse_convert_to_integer(xxemul *emulator, double value, size_t width, int truncate);
static void xxemul_x86_sse_sqrt(uint8_t *xmm, uint64_t bits, size_t width);

static int xxemul_x86_fast_is_xmm(const cdisasm_x86_operand *operand)
{
    return operand->type == CDISASM_OPERAND_REGISTER && operand->reg >= CDISASM_X86_REG_XMM0 && operand->reg <= CDISASM_X86_REG_XMM15;
}

static int xxemul_x86_fast_uses_xmm(const cdisasm_x86_instruction *instruction)
{
    return (instruction->operand_count == 2u || instruction->operand_count == 3u) &&
           (xxemul_x86_fast_is_xmm(&instruction->opcode[0]) || xxemul_x86_fast_is_xmm(&instruction->opcode[1]));
}

/* The second operand: an XMM register or size bytes of memory. */
static int xxemul_x86_fast_xmm_source(const xxemul *emulator, const cdisasm_x86_operand *operand, uint8_t size, xxemul_x86_fast_operation *fast)
{
    fast->source_size = size;
    if (xxemul_x86_fast_is_xmm(operand)) {
        fast->stack_size = (uint8_t)(operand->reg - CDISASM_X86_REG_XMM0);
        return 1;
    }
    if (operand->type != CDISASM_OPERAND_MEMORY || operand->size != size) return 0;
    fast->memory = XXEMUL_FAST_MEMORY_SOURCE;
    return xxemul_x86_fast_memory_operand(emulator, operand, fast);
}

static int xxemul_x86_fast_translate_xmm(const xxemul *emulator, const cdisasm_x86_instruction *instruction, xxemul_x86_fast_operation *fast)
{
    const cdisasm_x86_operand *first = &instruction->opcode[0], *second = &instruction->opcode[1];
    const int into = xxemul_x86_fast_is_xmm(first);
    uint8_t size;
    int operation;

    if ((instruction->opcode_flags & (CDISASM_PREFIX_LOCK | CDISASM_PREFIX_EFFECTIVE_LOCK | CDISASM_PREFIX_ADDRESS_SIZE | CDISASM_PREFIX_VEX | CDISASM_PREFIX_XOP |
                                      CDISASM_PREFIX_EVEX | CDISASM_PREFIX_REX2 | CDISASM_PREFIX_APX_NDD | CDISASM_PREFIX_APX_NF | CDISASM_PREFIX_APX_ZU)) != 0u) return 0;
    if (into) fast->condition = (uint8_t)(first->reg - CDISASM_X86_REG_XMM0);
    if (instruction->operand_count == 3u) {
        if (!into || instruction->opcode[2].type != CDISASM_OPERAND_IMMEDIATE) return 0;
        fast->immediate = (uint8_t)instruction->opcode[2].imm;
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_PSHUFLW:
            case CDISASM_X86_NAME_PSHUFHW:
                fast->kind = XXEMUL_FAST_XMM_SHUFFLE_WORDS;
                fast->address_size = instruction->name_id == CDISASM_X86_NAME_PSHUFHW ? 8u : 0u;
                break;
            case CDISASM_X86_NAME_PALIGNR: fast->kind = XXEMUL_FAST_XMM_ALIGN_RIGHT; break;
            case CDISASM_X86_NAME_PSHUFD: fast->kind = XXEMUL_FAST_XMM_SHUFFLE_DWORDS; break;
            case CDISASM_X86_NAME_SHUFPS: fast->kind = XXEMUL_FAST_XMM_SHUFFLE_SINGLES; break;
            case CDISASM_X86_NAME_SHUFPD: fast->kind = XXEMUL_FAST_XMM_SHUFFLE_DOUBLES; break;
            case CDISASM_X86_NAME_CMPSS: fast->kind = XXEMUL_FAST_XMM_COMPARE_SINGLE; return xxemul_x86_fast_xmm_source(emulator, second, 4u, fast);
            case CDISASM_X86_NAME_CMPSD: fast->kind = XXEMUL_FAST_XMM_COMPARE_DOUBLE; return xxemul_x86_fast_xmm_source(emulator, second, 8u, fast);
            default: return 0;
        }
        return xxemul_x86_fast_xmm_source(emulator, second, 16u, fast);
    }

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_PSHUFB:
            fast->kind = XXEMUL_FAST_XMM_SHUFFLE_BYTES;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 16u, fast);
        case CDISASM_X86_NAME_MOVUPS: case CDISASM_X86_NAME_MOVAPS: case CDISASM_X86_NAME_MOVUPD: case CDISASM_X86_NAME_MOVAPD:
        case CDISASM_X86_NAME_MOVDQU: case CDISASM_X86_NAME_MOVDQA:
            fast->address_size = instruction->name_id == CDISASM_X86_NAME_MOVAPS ||
                                 instruction->name_id == CDISASM_X86_NAME_MOVAPD ||
                                 instruction->name_id == CDISASM_X86_NAME_MOVDQA;
            if (into) {
                fast->kind = XXEMUL_FAST_XMM_LOAD_ALL;
                return xxemul_x86_fast_xmm_source(emulator, second, 16u, fast);
            }
            if (first->type != CDISASM_OPERAND_MEMORY || first->size != 16u) return 0;
            fast->kind = XXEMUL_FAST_XMM_STORE_ALL;
            size = 16u;
            goto store;
        case CDISASM_X86_NAME_MOVD:
        case CDISASM_X86_NAME_MOVQ:
            if (into && !xxemul_x86_fast_is_xmm(second)) {
                if (second->size != 4u && second->size != 8u) return 0;
                fast->kind = XXEMUL_FAST_XMM_LOAD;
                return second->type != CDISASM_OPERAND_IMMEDIATE && xxemul_x86_fast_source(emulator, second, fast);
            }
            if (into) {
                fast->kind = XXEMUL_FAST_XMM_LOAD_LOW;
                return xxemul_x86_fast_xmm_source(emulator, second, instruction->name_id == CDISASM_X86_NAME_MOVD ? 4u : 8u, fast);
            }
            if (first->size != 4u && first->size != 8u) return 0;
            fast->stack_size = (uint8_t)(second->reg - CDISASM_X86_REG_XMM0);
            fast->kind = XXEMUL_FAST_XMM_TO_INTEGER;
            return xxemul_x86_fast_destination(emulator, first, fast);
        case CDISASM_X86_NAME_MOVSS:
        case CDISASM_X86_NAME_MOVSD:
            size = instruction->name_id == CDISASM_X86_NAME_MOVSS ? 4u : 8u;
            if (into) {
                fast->kind = xxemul_x86_fast_is_xmm(second) ? XXEMUL_FAST_XMM_MERGE_LOW : XXEMUL_FAST_XMM_LOAD_LOW;
                return xxemul_x86_fast_xmm_source(emulator, second, size, fast);
            }
            if (first->type != CDISASM_OPERAND_MEMORY || first->size != size) return 0;
            fast->kind = XXEMUL_FAST_XMM_STORE_LOW;
            goto store;
        case CDISASM_X86_NAME_MOVLPS: case CDISASM_X86_NAME_MOVLPD: case CDISASM_X86_NAME_MOVHPS: case CDISASM_X86_NAME_MOVHPD:
            operation = instruction->name_id == CDISASM_X86_NAME_MOVHPS || instruction->name_id == CDISASM_X86_NAME_MOVHPD;
            size = 8u;
            if (into) {
                if (second->type != CDISASM_OPERAND_MEMORY) return 0;
                fast->kind = operation ? XXEMUL_FAST_XMM_MERGE_HIGH : XXEMUL_FAST_XMM_MERGE_LOW;
                return xxemul_x86_fast_xmm_source(emulator, second, size, fast);
            }
            if (first->type != CDISASM_OPERAND_MEMORY || first->size != size) return 0;
            fast->kind = operation ? XXEMUL_FAST_XMM_STORE_HIGH : XXEMUL_FAST_XMM_STORE_LOW;
        store:
            fast->stack_size = (uint8_t)(second->reg - CDISASM_X86_REG_XMM0);
            fast->size = size;
            fast->memory = XXEMUL_FAST_MEMORY_DESTINATION;
            return xxemul_x86_fast_memory_operand(emulator, first, fast);
        case CDISASM_X86_NAME_MOVLHPS:
            fast->kind = XXEMUL_FAST_XMM_MERGE_HIGH;
            return into && xxemul_x86_fast_is_xmm(second) && xxemul_x86_fast_xmm_source(emulator, second, 8u, fast);
        case CDISASM_X86_NAME_PMOVMSKB:
            if (into || first->type != CDISASM_OPERAND_REGISTER || (first->size != 4u && first->size != 8u)) return 0;
            fast->kind = XXEMUL_FAST_XMM_BYTE_SIGNS;
            fast->stack_size = (uint8_t)(second->reg - CDISASM_X86_REG_XMM0);
            return xxemul_x86_fast_destination(emulator, first, fast);
        case CDISASM_X86_NAME_PSLLDQ:
        case CDISASM_X86_NAME_PSRLDQ:
            fast->kind = instruction->name_id == CDISASM_X86_NAME_PSLLDQ ? XXEMUL_FAST_XMM_BYTES_LEFT : XXEMUL_FAST_XMM_BYTES_RIGHT;
            fast->immediate = (uint8_t)second->imm;
            return into && second->type == CDISASM_OPERAND_IMMEDIATE;
        case CDISASM_X86_NAME_UCOMISS: case CDISASM_X86_NAME_COMISS:
            fast->kind = XXEMUL_FAST_XMM_FLAGS_SINGLE;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 4u, fast);
        case CDISASM_X86_NAME_UCOMISD: case CDISASM_X86_NAME_COMISD:
            fast->kind = XXEMUL_FAST_XMM_FLAGS_DOUBLE;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 8u, fast);
        case CDISASM_X86_NAME_CVTSI2SS:
        case CDISASM_X86_NAME_CVTSI2SD:
            fast->kind = instruction->name_id == CDISASM_X86_NAME_CVTSI2SS ? XXEMUL_FAST_XMM_INTEGER_TO_SINGLE : XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE;
            return into && (second->size == 4u || second->size == 8u) && second->type != CDISASM_OPERAND_IMMEDIATE && !xxemul_x86_fast_is_xmm(second) &&
                   xxemul_x86_fast_source(emulator, second, fast);
        case CDISASM_X86_NAME_CVTTSS2SI: case CDISASM_X86_NAME_CVTTSD2SI: case CDISASM_X86_NAME_CVTSS2SI: case CDISASM_X86_NAME_CVTSD2SI:
            size = instruction->name_id == CDISASM_X86_NAME_CVTTSS2SI || instruction->name_id == CDISASM_X86_NAME_CVTSS2SI ? 4u : 8u;
            if (into || first->type != CDISASM_OPERAND_REGISTER || (first->size != 4u && first->size != 8u)) return 0;
            fast->kind = XXEMUL_FAST_XMM_TO_ROUNDED;
            fast->address_size = instruction->name_id == CDISASM_X86_NAME_CVTTSS2SI || instruction->name_id == CDISASM_X86_NAME_CVTTSD2SI;
            return xxemul_x86_fast_destination(emulator, first, fast) && xxemul_x86_fast_xmm_source(emulator, second, size, fast);
        case CDISASM_X86_NAME_CVTSS2SD:
            fast->kind = XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 4u, fast);
        case CDISASM_X86_NAME_CVTSD2SS:
            fast->kind = XXEMUL_FAST_XMM_DOUBLE_TO_SINGLE;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 8u, fast);
        case CDISASM_X86_NAME_SQRTSS:
        case CDISASM_X86_NAME_SQRTSD:
            fast->kind = XXEMUL_FAST_XMM_SQRT;
            return into && xxemul_x86_fast_xmm_source(emulator, second, instruction->name_id == CDISASM_X86_NAME_SQRTSS ? 4u : 8u, fast);
        case CDISASM_X86_NAME_ADDSS: case CDISASM_X86_NAME_ADDSD: operation = XXEMUL_PACKED128_SCALAR_ADD; goto scalar;
        case CDISASM_X86_NAME_SUBSS: case CDISASM_X86_NAME_SUBSD: operation = XXEMUL_PACKED128_SCALAR_SUB; goto scalar;
        case CDISASM_X86_NAME_MULSS: case CDISASM_X86_NAME_MULSD: operation = XXEMUL_PACKED128_SCALAR_MUL; goto scalar;
        case CDISASM_X86_NAME_DIVSS: case CDISASM_X86_NAME_DIVSD: operation = XXEMUL_PACKED128_SCALAR_DIV; goto scalar;
        case CDISASM_X86_NAME_MAXSS: case CDISASM_X86_NAME_MAXSD: operation = XXEMUL_PACKED128_SCALAR_MAX; goto scalar;
        case CDISASM_X86_NAME_MINSS: case CDISASM_X86_NAME_MINSD: operation = XXEMUL_PACKED128_SCALAR_MIN;
        scalar:
            fast->address_size = (uint8_t)operation;
            switch (instruction->name_id) {
                case CDISASM_X86_NAME_ADDSS: case CDISASM_X86_NAME_SUBSS: case CDISASM_X86_NAME_MULSS:
                case CDISASM_X86_NAME_DIVSS: case CDISASM_X86_NAME_MAXSS: case CDISASM_X86_NAME_MINSS:
                    fast->kind = XXEMUL_FAST_XMM_SCALAR_SINGLE;
                    return into && xxemul_x86_fast_xmm_source(emulator, second, 4u, fast);
                default:
                    fast->kind = XXEMUL_FAST_XMM_SCALAR_DOUBLE;
                    return into && xxemul_x86_fast_xmm_source(emulator, second, 8u, fast);
            }
        default:
            operation = xxemul_x86_packed_operation(instruction->name_id);
            if (operation < 0 || !into || (!xxemul_packed128_available() &&
                (!XXEMUL_LITTLE_ENDIAN_HOST || operation >= XXEMUL_PACKED128_ADDPS))) return 0;
            fast->address_size = (uint8_t)operation;
            if (second->type == CDISASM_OPERAND_IMMEDIATE) {
                if (operation < XXEMUL_PACKED128_PSLLW || operation > XXEMUL_PACKED128_PSRAD) return 0;
                fast->kind = XXEMUL_FAST_XMM_SHIFT;
                fast->immediate = (uint8_t)second->imm;
                return 1;
            }
            fast->kind = XXEMUL_FAST_XMM_PACKED;
            return xxemul_x86_fast_xmm_source(emulator, second, 16u, fast);
    }
}

/* The unaligned move encodings can run whenever all bytes are accessible. */
static inline int xxemul_x86_fast_xmm_needs_alignment(const xxemul_x86_fast_operation *fast)
{
    switch (fast->kind) {
        case XXEMUL_FAST_XMM_LOAD_ALL:
        case XXEMUL_FAST_XMM_STORE_ALL: return fast->address_size != 0u;
        case XXEMUL_FAST_XMM_PACKED: return fast->address_size < XXEMUL_PACKED128_ADDPS;
        case XXEMUL_FAST_XMM_SHUFFLE_DWORDS:
        case XXEMUL_FAST_XMM_SHUFFLE_WORDS:
        case XXEMUL_FAST_XMM_SHUFFLE_BYTES:
        case XXEMUL_FAST_XMM_ALIGN_RIGHT: return 1;
        default: return 0;
    }
}

static inline float xxemul_x86_fast_single(uint64_t bits)
{
    const uint32_t low = (uint32_t)bits;
    float value;
    memcpy(&value, &low, sizeof(value));
    return value;
}

static inline double xxemul_x86_fast_double(uint64_t bits)
{
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static inline void xxemul_x86_fast_store_single(uint8_t *xmm, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    xxemul_x86_fast_store(xmm, bits, 4u);
}

static inline void xxemul_x86_fast_store_double(uint8_t *xmm, double value)
{
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    xxemul_x86_fast_store(xmm, bits, 8u);
}

/* Predicates 0 to 7 of CMPSS and CMPSD. */
static inline uint64_t xxemul_x86_fast_predicate(unsigned predicate, int unordered, int less, int equal)
{
    int result;
    switch (predicate & 3u) {
        case 0u: result = equal; break;
        case 1u: result = less; break;
        case 2u: result = less || equal; break;
        default: result = unordered; break;
    }
    return (predicate & 4u) != 0u ? (result ? UINT64_C(0) : UINT64_MAX) : (result ? UINT64_MAX : UINT64_C(0));
}

/* data is the operand in memory or NULL, and right its low bytes. Returns 1
 * with a result for the general register or memory operand, 0 without one. */
static int xxemul_x86_fast_execute_xmm(xxemul *emulator, const xxemul_x86_fast_operation *fast, uint8_t *data, uint64_t right, uint64_t *result)
{
    uint8_t *const xmm = emulator->x86.xmm[fast->condition];
    const uint8_t *const other = emulator->x86.xmm[fast->stack_size];
    const uint8_t *const source = fast->memory == XXEMUL_FAST_MEMORY_SOURCE ? data : other;
    uint8_t copy[16];

    switch (fast->kind) {
        case XXEMUL_FAST_XMM_LOAD_ALL:
            memcpy(copy, source, 16u);
            memcpy(xmm, copy, 16u);
            return 0;
        case XXEMUL_FAST_XMM_STORE_ALL: memcpy(data, other, 16u); return 0;
        case XXEMUL_FAST_XMM_PACKED: xxemul_packed128_binary(fast->address_size, xmm, source); return 0;
        case XXEMUL_FAST_XMM_SHIFT:
            memset(copy, 0, sizeof(copy));
            copy[0] = (uint8_t)fast->immediate;
            xxemul_packed128_binary(fast->address_size, xmm, copy);
            return 0;
        case XXEMUL_FAST_XMM_LOAD: /* from a general register or memory */
            memset(xmm + 8u, 0, 8u);
            xxemul_x86_fast_store(xmm, right, 8u);
            return 0;
        case XXEMUL_FAST_XMM_STORE_LOW: xxemul_x86_fast_store(data, xxemul_x86_fast_load(other, fast->size), fast->size); return 0;
        case XXEMUL_FAST_XMM_STORE_HIGH: memcpy(data, other + 8u, 8u); return 0;
        case XXEMUL_FAST_XMM_TO_INTEGER: *result = xxemul_x86_fast_load(other, fast->size); return 1;
        case XXEMUL_FAST_XMM_BYTE_SIGNS: *result = xxemul_packed128_byte_signs(other); return 1;
        case XXEMUL_FAST_XMM_SHUFFLE_WORDS: {
            const unsigned start = fast->address_size;
            xxemul_x86_fast_shuffle_words(xmm + start, source + start, (unsigned)fast->immediate);
            if (xmm != source) memcpy(xmm + (start ^ 8u), source + (start ^ 8u), 8u);
            return 0;
        }
        case XXEMUL_FAST_XMM_SHUFFLE_BYTES: xxemul_x86_fast_shuffle_bytes(xmm, source, 16u); return 0;
        case XXEMUL_FAST_XMM_ALIGN_RIGHT: xxemul_x86_fast_align_right(xmm, source, 16u, (unsigned)fast->immediate); return 0;
        case XXEMUL_FAST_XMM_SHUFFLE_DWORDS:
        case XXEMUL_FAST_XMM_SHUFFLE_SINGLES: {
            const uint8_t *const low = fast->kind == XXEMUL_FAST_XMM_SHUFFLE_DWORDS ? source : xmm;
            const unsigned order = (unsigned)fast->immediate;
            memcpy(copy, low + (order & 3u) * 4u, 4u);
            memcpy(copy + 4u, low + (order >> 2u & 3u) * 4u, 4u);
            memcpy(copy + 8u, source + (order >> 4u & 3u) * 4u, 4u);
            memcpy(copy + 12u, source + (order >> 6u & 3u) * 4u, 4u);
            memcpy(xmm, copy, 16u);
            return 0;
        }
        case XXEMUL_FAST_XMM_SHUFFLE_DOUBLES:
            memcpy(copy, xmm + (fast->immediate & 1u) * 8u, 8u);
            memcpy(copy + 8u, source + (fast->immediate >> 1u & 1u) * 8u, 8u);
            memcpy(xmm, copy, 16u);
            return 0;
        case XXEMUL_FAST_XMM_BYTES_LEFT:
        case XXEMUL_FAST_XMM_BYTES_RIGHT: {
            const size_t count = fast->immediate < 16u ? (size_t)fast->immediate : 16u;
            memset(copy, 0, sizeof(copy));
            if (fast->kind == XXEMUL_FAST_XMM_BYTES_LEFT) memcpy(copy + count, xmm, 16u - count);
            else memcpy(copy, xmm + count, 16u - count);
            memcpy(xmm, copy, 16u);
            return 0;
        }
        case XXEMUL_FAST_XMM_SQRT:
            if (fast->memory != XXEMUL_FAST_MEMORY_SOURCE) {
                right = 0u;
                memcpy(&right, other, fast->source_size);
            }
            xxemul_x86_sse_sqrt(xmm, right, fast->source_size);
            return 0;
        default: break;
    }

    /* The others take one value from memory or the low part of a register. */
    if (fast->memory != XXEMUL_FAST_MEMORY_SOURCE && fast->kind != XXEMUL_FAST_XMM_INTEGER_TO_SINGLE && fast->kind != XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE)
        right = xxemul_x86_fast_load(other, fast->source_size);
    switch (fast->kind) {
        case XXEMUL_FAST_XMM_LOAD_LOW:
            memset(xmm + 8u, 0, 8u);
            xxemul_x86_fast_store(xmm, right, 8u);
            return 0;
        case XXEMUL_FAST_XMM_MERGE_LOW: xxemul_x86_fast_store(xmm, right, fast->source_size); return 0;
        case XXEMUL_FAST_XMM_MERGE_HIGH: xxemul_x86_fast_store(xmm + 8u, right, 8u); return 0;
        case XXEMUL_FAST_XMM_SCALAR_SINGLE: xxemul_packed128_scalar(fast->address_size, 1, xmm, right); return 0;
        case XXEMUL_FAST_XMM_SCALAR_DOUBLE: xxemul_packed128_scalar(fast->address_size, 0, xmm, right); return 0;
        case XXEMUL_FAST_XMM_FLAGS_SINGLE:
        case XXEMUL_FAST_XMM_COMPARE_SINGLE:
        case XXEMUL_FAST_XMM_FLAGS_DOUBLE:
        case XXEMUL_FAST_XMM_COMPARE_DOUBLE: {
            const int single = fast->kind == XXEMUL_FAST_XMM_FLAGS_SINGLE || fast->kind == XXEMUL_FAST_XMM_COMPARE_SINGLE;
            /* Every single is exact as a double. */
            const double left = single ? (double)xxemul_x86_fast_single(xxemul_x86_fast_load(xmm, 4u)) : xxemul_x86_fast_double(xxemul_x86_fast_load(xmm, 8u));
            const double value = single ? (double)xxemul_x86_fast_single(right) : xxemul_x86_fast_double(right);
            const int unordered = left != left || value != value, less = left < value, equal = left == value;
            if (fast->kind == XXEMUL_FAST_XMM_COMPARE_SINGLE || fast->kind == XXEMUL_FAST_XMM_COMPARE_DOUBLE) {
                xxemul_x86_fast_store(xmm, xxemul_x86_fast_predicate((unsigned)fast->immediate, unordered, less, equal), fast->source_size);
                return 0;
            }
            emulator->x86.flags &= ~(XXEMUL_X86_FLAG_OF | XXEMUL_X86_FLAG_SF | XXEMUL_X86_FLAG_AF | XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF);
            emulator->x86.flags |= unordered ? XXEMUL_X86_FLAG_CF | XXEMUL_X86_FLAG_PF | XXEMUL_X86_FLAG_ZF : less ? XXEMUL_X86_FLAG_CF : equal ? XXEMUL_X86_FLAG_ZF : 0u;
            return 0;
        }
        case XXEMUL_FAST_XMM_INTEGER_TO_SINGLE: xxemul_x86_fast_store_single(xmm, (float)(int64_t)xxemul_sign_extend(right, fast->source_size)); return 0;
        case XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE: xxemul_x86_fast_store_double(xmm, (double)(int64_t)xxemul_sign_extend(right, fast->source_size)); return 0;
        case XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE: xxemul_x86_fast_store_double(xmm, (double)xxemul_x86_fast_single(right)); return 0;
        case XXEMUL_FAST_XMM_DOUBLE_TO_SINGLE: xxemul_x86_fast_store_single(xmm, (float)xxemul_x86_fast_double(right)); return 0;
        default: /* XXEMUL_FAST_XMM_TO_ROUNDED */
            *result = xxemul_x86_sse_convert_to_integer(emulator, fast->source_size == 4u ? (double)xxemul_x86_fast_single(right) : xxemul_x86_fast_double(right),
                                                        fast->size, fast->address_size);
            return 1;
    }
}

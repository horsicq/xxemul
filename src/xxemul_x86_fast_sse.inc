/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * SSE and SSE2 instructions for the fast path of flat guests: how they are
 * translated and executed. Included by xxemul_x86_fast.inc. The results are
 * those of xxemul_x86_step(), bit for bit.
 *
 * Fields: condition is the first XMM register, stack_size the second, and
 * address_size the operation (of XXEMUL_FAST_XMM_PACKED and _SCALAR_*). */

static int sse_packed(unsigned name, const uint8_t *a, const uint8_t *b, unsigned n, uint8_t *r);
static int xxemul_x86_fast_xmm_needs_alignment(const xxemul_x86_fast_operation *fast);

static inline int xxemul_x86_xmm_packed_float(unsigned operation)
{
    return operation >= XXEMUL_PACKED128_ADDPS && operation <= XXEMUL_PACKED128_MINPD;
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_xmm_shift(unsigned operation, uint8_t *destination, unsigned count)
{
#if defined(XXEMUL_PACKED128_SSE2)
    __m128i value = _mm_loadu_si128((const __m128i *)(const void *)destination);
    value = xxemul_packed_binary_sse2(operation, value, _mm_cvtsi32_si128((int)count));
    _mm_storeu_si128((__m128i *)(void *)destination, value);
#else
    xxemul_packed_shift(operation, destination, 16u, count);
#endif
}

static XXEMUL_FAST_OUT_OF_LINE void xxemul_x86_xmm_shift_general(uint8_t *destination, const xxemul_x86_fast_operation *fast)
{
    xxemul_x86_xmm_shift(fast->address_size, destination, (unsigned)fast->immediate);
}

static XXEMUL_ALWAYS_INLINE float xxemul_x86_maxss(float left, float right)
{
#if defined(XXEMUL_PACKED128_SSE2)
    return _mm_cvtss_f32(_mm_max_ss(_mm_set_ss(left), _mm_set_ss(right)));
#else
    return left > right ? left : right;
#endif
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_xmm_maxss(uint8_t *destination, const uint8_t *source)
{
    float left, right;
    memcpy(&left, destination, 4u);
    memcpy(&right, source, 4u);
    left = xxemul_x86_maxss(left, right);
    memcpy(destination, &left, 4u);
}

/* Once a contiguous chain's entire input is accessible, each load and max
 * leaves only its low element live. Keep the preceding maximum in a host
 * register and also commit every guest destination. */
static XXEMUL_ALWAYS_INLINE float xxemul_x86_xmm_maxss_loaded(uint8_t *destination, const uint8_t *source, float previous)
{
    float value;
    memcpy(&value, source, 4u);
    value = xxemul_x86_maxss(value, previous);
    memcpy(destination, &value, 4u);
    memset(destination + 4u, 0, 12u);
    return value;
}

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

    /* Some legacy step operations use native-order lane storage. */
#if !XXEMUL_LITTLE_ENDIAN_HOST
    return 0;
#endif
    if ((instruction->opcode_flags & (CDISASM_PREFIX_LOCK | CDISASM_PREFIX_EFFECTIVE_LOCK | CDISASM_PREFIX_ADDRESS_SIZE | CDISASM_PREFIX_VEX | CDISASM_PREFIX_XOP |
                                      CDISASM_PREFIX_EVEX | CDISASM_PREFIX_REX2 | CDISASM_PREFIX_APX_NDD | CDISASM_PREFIX_APX_NF | CDISASM_PREFIX_APX_ZU)) != 0u) return 0;
    if (into) fast->condition = (uint8_t)(first->reg - CDISASM_X86_REG_XMM0);
    /* The decoder supplies XMM0 as a third, implicit operand for variable
     * blends. The immediate forms still have a real third operand. */
    if (instruction->operand_count == 3u && instruction->name_id != CDISASM_X86_NAME_PBLENDVB &&
        instruction->name_id != CDISASM_X86_NAME_BLENDVPS && instruction->name_id != CDISASM_X86_NAME_BLENDVPD) {
        if (instruction->opcode[2].type != CDISASM_OPERAND_IMMEDIATE) return 0;
        fast->immediate = (uint8_t)instruction->opcode[2].imm;
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_PEXTRB: size = 1u; goto extract;
            case CDISASM_X86_NAME_PEXTRW: size = 2u; goto extract;
            case CDISASM_X86_NAME_PEXTRD:
            case CDISASM_X86_NAME_EXTRACTPS: size = 4u; goto extract;
            case CDISASM_X86_NAME_PEXTRQ: size = 8u;
            extract:
                if (!xxemul_x86_fast_is_xmm(second) || !xxemul_x86_fast_destination(emulator, first, fast)) return 0;
                if (fast->size != (fast->memory == XXEMUL_FAST_MEMORY_DESTINATION || size == 8u ? size : 4u)) return 0;
                fast->stack_size = (uint8_t)(second->reg - CDISASM_X86_REG_XMM0);
                fast->source_size = size;
                fast->kind = XXEMUL_FAST_XMM_EXTRACT;
                fast->immediate = (fast->immediate & (16u / size - 1u)) * size;
                return fast->segment == XXEMUL_X86_DS;
            default: break;
        }
        if (!into) return 0;
        switch (instruction->name_id) {
            case CDISASM_X86_NAME_PINSRB: size = 1u; goto insert;
            case CDISASM_X86_NAME_PINSRW: size = 2u; goto insert;
            case CDISASM_X86_NAME_PINSRD: size = 4u; goto insert;
            case CDISASM_X86_NAME_PINSRQ: size = 8u;
            insert:
                if (!xxemul_x86_fast_source(emulator, second, fast) || second->type == CDISASM_OPERAND_IMMEDIATE) return 0;
                if (second->size != (fast->memory == XXEMUL_FAST_MEMORY_SOURCE || size == 8u ? size : 4u)) return 0;
                fast->size = size;
                fast->kind = XXEMUL_FAST_XMM_INSERT;
                fast->immediate = (fast->immediate & (16u / size - 1u)) * size;
                return fast->segment == XXEMUL_X86_DS;
            case CDISASM_X86_NAME_CMPPS:
            case CDISASM_X86_NAME_CMPPD:
                fast->kind = XXEMUL_FAST_XMM_COMPARE;
                fast->address_size = instruction->name_id == CDISASM_X86_NAME_CMPPS ? 4u : 8u;
                break;
            case CDISASM_X86_NAME_PBLENDW:
            case CDISASM_X86_NAME_BLENDPS:
            case CDISASM_X86_NAME_BLENDPD:
                fast->kind = XXEMUL_FAST_XMM_EXTENDED;
                fast->address_size = (uint8_t)fast->immediate;
                fast->immediate = instruction->name_id;
                break;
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
        return xxemul_x86_fast_xmm_source(emulator, second, 16u, fast) &&
               (fast->kind < XXEMUL_FAST_XMM_EXTENDED || fast->segment == XXEMUL_X86_DS);
    }

    switch (instruction->name_id) {
        case CDISASM_X86_NAME_PMOVZXBW: case CDISASM_X86_NAME_PMOVZXBD: case CDISASM_X86_NAME_PMOVZXBQ:
        case CDISASM_X86_NAME_PMOVZXWD: case CDISASM_X86_NAME_PMOVZXWQ: case CDISASM_X86_NAME_PMOVZXDQ:
        case CDISASM_X86_NAME_PMOVSXBW: case CDISASM_X86_NAME_PMOVSXBD: case CDISASM_X86_NAME_PMOVSXBQ:
        case CDISASM_X86_NAME_PMOVSXWD: case CDISASM_X86_NAME_PMOVSXWQ: case CDISASM_X86_NAME_PMOVSXDQ:
            operation = xxemul_x86_xmm_widen_operation(instruction->name_id);
            fast->address_size = (uint8_t)operation;
            fast->kind = XXEMUL_FAST_XMM_WIDEN;
            size = xxemul_x86_xmm_widen_bytes[operation];
            if (!into) return 0;
            if (second->type == CDISASM_OPERAND_MEMORY) {
                /* The number of input lanes determines the memory span. */
                fast->memory = XXEMUL_FAST_MEMORY_SOURCE;
                fast->source_size = size;
                return xxemul_x86_fast_memory_operand(emulator, second, fast) && fast->segment == XXEMUL_X86_DS;
            }
            return xxemul_x86_fast_xmm_source(emulator, second, size, fast);
        case CDISASM_X86_NAME_PTEST:
            fast->kind = XXEMUL_FAST_XMM_TEST;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 16u, fast) && fast->segment == XXEMUL_X86_DS;
        case CDISASM_X86_NAME_CVTPS2PD: case CDISASM_X86_NAME_CVTDQ2PD:
            size = 8u;
            goto convert;
        case CDISASM_X86_NAME_CVTDQ2PS: case CDISASM_X86_NAME_CVTPD2PS:
        case CDISASM_X86_NAME_CVTPS2DQ: case CDISASM_X86_NAME_CVTTPS2DQ:
        case CDISASM_X86_NAME_CVTPD2DQ: case CDISASM_X86_NAME_CVTTPD2DQ:
            size = 16u;
        convert:
            fast->kind = XXEMUL_FAST_XMM_CONVERT;
            fast->immediate = instruction->name_id;
            return into && xxemul_x86_fast_xmm_source(emulator, second, size, fast) && fast->segment == XXEMUL_X86_DS;
        case CDISASM_X86_NAME_PBLENDVB: case CDISASM_X86_NAME_BLENDVPS: case CDISASM_X86_NAME_BLENDVPD:
        case CDISASM_X86_NAME_PABSB: case CDISASM_X86_NAME_PABSW: case CDISASM_X86_NAME_PABSD:
        case CDISASM_X86_NAME_PMINSB: case CDISASM_X86_NAME_PMAXSB:
        case CDISASM_X86_NAME_PMINUW: case CDISASM_X86_NAME_PMAXUW:
        case CDISASM_X86_NAME_PMINSD: case CDISASM_X86_NAME_PMAXSD:
        case CDISASM_X86_NAME_PMINUD: case CDISASM_X86_NAME_PMAXUD:
        case CDISASM_X86_NAME_PMULLD: case CDISASM_X86_NAME_PMULDQ:
        case CDISASM_X86_NAME_PACKUSDW: case CDISASM_X86_NAME_PMULHRSW: case CDISASM_X86_NAME_PMADDUBSW:
        case CDISASM_X86_NAME_PSIGNB: case CDISASM_X86_NAME_PSIGNW: case CDISASM_X86_NAME_PSIGND:
        case CDISASM_X86_NAME_PHADDW: case CDISASM_X86_NAME_PHADDSW: case CDISASM_X86_NAME_PHADDD:
        case CDISASM_X86_NAME_PHSUBW: case CDISASM_X86_NAME_PHSUBSW: case CDISASM_X86_NAME_PHSUBD:
            fast->kind = XXEMUL_FAST_XMM_EXTENDED;
            fast->immediate = instruction->name_id;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 16u, fast) && fast->segment == XXEMUL_X86_DS;
        case CDISASM_X86_NAME_PSHUFB:
            fast->kind = XXEMUL_FAST_XMM_SHUFFLE_BYTES;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 16u, fast);
        case CDISASM_X86_NAME_MOVUPS: case CDISASM_X86_NAME_MOVAPS: case CDISASM_X86_NAME_MOVUPD: case CDISASM_X86_NAME_MOVAPD:
        case CDISASM_X86_NAME_LDDQU: case CDISASM_X86_NAME_MOVNTDQA:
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
        case CDISASM_X86_NAME_MOVNTPS: case CDISASM_X86_NAME_MOVNTPD: case CDISASM_X86_NAME_MOVNTDQ:
            if (first->type != CDISASM_OPERAND_MEMORY || first->size != 16u || !xxemul_x86_fast_is_xmm(second)) return 0;
            fast->address_size = 1u;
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
            fast->address_size = instruction->name_id == CDISASM_X86_NAME_COMISS;
            return into && xxemul_x86_fast_xmm_source(emulator, second, 4u, fast);
        case CDISASM_X86_NAME_UCOMISD: case CDISASM_X86_NAME_COMISD:
            fast->kind = XXEMUL_FAST_XMM_FLAGS_DOUBLE;
            fast->address_size = instruction->name_id == CDISASM_X86_NAME_COMISD;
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
            if (operation < 0 || !into) return 0;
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

/* Only the block copies are specialized. The decode entries retain the
 * operation used by the general executor. */
static void xxemul_x86_quicken_xmm(xxemul_x86_fast_operation *fast)
{
    const unsigned memory = fast->memory == XXEMUL_FAST_MEMORY_SOURCE;
    unsigned quick;
    switch (fast->kind) {
        case XXEMUL_FAST_XMM_LOAD_ALL:
            fast->kind = !memory ? XXEMUL_FAST_QUICK_XMM_MOVE_16 :
                         fast->address_size ? XXEMUL_FAST_QUICK_XMM_ALIGNED_LOAD : XXEMUL_FAST_QUICK_XMM_LOAD_16;
            return;
        case XXEMUL_FAST_XMM_STORE_ALL:
            fast->kind = fast->address_size ? XXEMUL_FAST_QUICK_XMM_ALIGNED_STORE : XXEMUL_FAST_QUICK_XMM_STORE_16;
            return;
        case XXEMUL_FAST_XMM_LOAD_LOW:
            if (memory) fast->kind = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_LOAD_4 : XXEMUL_FAST_QUICK_XMM_LOAD_8;
            return;
        case XXEMUL_FAST_XMM_STORE_LOW:
            fast->kind = fast->size == 4u ? XXEMUL_FAST_QUICK_XMM_STORE_4 : XXEMUL_FAST_QUICK_XMM_STORE_8;
            return;
        case XXEMUL_FAST_XMM_MERGE_LOW:
            if (!memory) fast->kind = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_MOVE_4 : XXEMUL_FAST_QUICK_XMM_MOVE_8;
            return;
        case XXEMUL_FAST_XMM_LOAD:
            quick = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_MOVD_IN : XXEMUL_FAST_QUICK_XMM_MOVQ_IN;
            break;
        case XXEMUL_FAST_XMM_TO_INTEGER:
            fast->kind = fast->memory == XXEMUL_FAST_MEMORY_DESTINATION ? XXEMUL_FAST_QUICK_XMM_TO_MEMORY : XXEMUL_FAST_QUICK_XMM_TO_GPR;
            return;
        case XXEMUL_FAST_XMM_BYTE_SIGNS: fast->kind = XXEMUL_FAST_QUICK_XMM_SIGNS; return;
        case XXEMUL_FAST_XMM_WIDEN:
            if (fast->address_size == XXEMUL_X86_WIDEN_ZXBD) {
                quick = XXEMUL_FAST_QUICK_XMM_PMOVZXBD;
                break;
            }
            goto other;
        case XXEMUL_FAST_XMM_EXTENDED:
            if (fast->immediate == CDISASM_X86_NAME_PBLENDVB) {
                quick = XXEMUL_FAST_QUICK_XMM_PBLENDVB;
                break;
            }
            goto other;
        case XXEMUL_FAST_XMM_SHIFT:
            fast->kind = fast->address_size == XXEMUL_PACKED128_PSRAD ? XXEMUL_FAST_QUICK_XMM_PSRAD_IMM : XXEMUL_FAST_QUICK_XMM_SHIFT_IMM;
            return;
        case XXEMUL_FAST_XMM_SHUFFLE_DWORDS:
            quick = XXEMUL_FAST_QUICK_XMM_PSHUFD;
            goto shuffle_dwords;
        case XXEMUL_FAST_XMM_SCALAR_SINGLE:
        case XXEMUL_FAST_XMM_SCALAR_DOUBLE:
            if (fast->address_size > XXEMUL_PACKED128_SCALAR_DIV) {
                if (fast->kind == XXEMUL_FAST_XMM_SCALAR_SINGLE)
                    quick = fast->address_size == XXEMUL_PACKED128_SCALAR_MAX ? XXEMUL_FAST_QUICK_XMM_MAXSS : XXEMUL_FAST_QUICK_XMM_MINSS;
                else quick = fast->address_size == XXEMUL_PACKED128_SCALAR_MAX ? XXEMUL_FAST_QUICK_XMM_MAXSD : XXEMUL_FAST_QUICK_XMM_MINSD;
            } else {
                quick = fast->kind == XXEMUL_FAST_XMM_SCALAR_SINGLE ? XXEMUL_FAST_QUICK_XMM_ADDSS : XXEMUL_FAST_QUICK_XMM_ADDSD;
                quick = (uint16_t)(quick + 2u * fast->address_size);
            }
            break;
        case XXEMUL_FAST_XMM_SQRT:
            quick = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_SQRTSS : XXEMUL_FAST_QUICK_XMM_SQRTSD;
            break;
        case XXEMUL_FAST_XMM_FLAGS_SINGLE: quick = XXEMUL_FAST_QUICK_XMM_UCOMISS; break;
        case XXEMUL_FAST_XMM_FLAGS_DOUBLE: quick = XXEMUL_FAST_QUICK_XMM_UCOMISD; break;
        case XXEMUL_FAST_XMM_INTEGER_TO_SINGLE:
            quick = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_CVTI32SS : XXEMUL_FAST_QUICK_XMM_CVTI64SS;
            break;
        case XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE:
            quick = fast->source_size == 4u ? XXEMUL_FAST_QUICK_XMM_CVTI32SD : XXEMUL_FAST_QUICK_XMM_CVTI64SD;
            break;
        case XXEMUL_FAST_XMM_TO_ROUNDED:
            if (!fast->address_size) return;
            if (fast->source_size == 4u) quick = fast->size == 4u ? XXEMUL_FAST_QUICK_XMM_CVTTSS32 : XXEMUL_FAST_QUICK_XMM_CVTTSS64;
            else quick = fast->size == 4u ? XXEMUL_FAST_QUICK_XMM_CVTTSD32 : XXEMUL_FAST_QUICK_XMM_CVTTSD64;
            break;
        case XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE: quick = XXEMUL_FAST_QUICK_XMM_CVTSS2SD; break;
        case XXEMUL_FAST_XMM_DOUBLE_TO_SINGLE: quick = XXEMUL_FAST_QUICK_XMM_CVTSD2SS; break;
        case XXEMUL_FAST_XMM_SHUFFLE_SINGLES:
            quick = XXEMUL_FAST_QUICK_XMM_SHUFPS;
        shuffle_dwords:
            fast->immediate = ((fast->immediate & 3u) << 2u) |
                              ((fast->immediate & 12u) << 8u) |
                              ((fast->immediate & 48u) << 14u) |
                              ((fast->immediate & 192u) << 20u);
            break;
        case XXEMUL_FAST_XMM_PACKED:
            switch (fast->address_size) {
                case XXEMUL_PACKED128_XOR: quick = XXEMUL_FAST_QUICK_XMM_XOR; break;
                case XXEMUL_PACKED128_UNPCKLPD: quick = XXEMUL_FAST_QUICK_XMM_UNPCKLPD; break;
                case XXEMUL_PACKED128_ADDPS: quick = XXEMUL_FAST_QUICK_XMM_ADDPS; break;
                case XXEMUL_PACKED128_ADDPD: quick = XXEMUL_FAST_QUICK_XMM_ADDPD; break;
                case XXEMUL_PACKED128_MULPS: quick = XXEMUL_FAST_QUICK_XMM_MULPS; break;
                case XXEMUL_PACKED128_MULPD: quick = XXEMUL_FAST_QUICK_XMM_MULPD; break;
                case XXEMUL_PACKED128_OR: quick = XXEMUL_FAST_QUICK_XMM_OR; break;
                case XXEMUL_PACKED128_AND: quick = XXEMUL_FAST_QUICK_XMM_AND; break;
                case XXEMUL_PACKED128_ANDN: quick = XXEMUL_FAST_QUICK_XMM_ANDN; break;
                case XXEMUL_PACKED128_PADDB: quick = XXEMUL_FAST_QUICK_XMM_PADDB; break;
                case XXEMUL_PACKED128_PADDW: quick = XXEMUL_FAST_QUICK_XMM_PADDW; break;
                case XXEMUL_PACKED128_PADDD: quick = XXEMUL_FAST_QUICK_XMM_PADDD; break;
                case XXEMUL_PACKED128_PSUBW: quick = XXEMUL_FAST_QUICK_XMM_PSUBW; break;
                case XXEMUL_PACKED128_PSUBD: quick = XXEMUL_FAST_QUICK_XMM_PSUBD; break;
                case XXEMUL_PACKED128_PCMPEQB: quick = XXEMUL_FAST_QUICK_XMM_PCMPEQB; break;
                case XXEMUL_PACKED128_PCMPGTW: quick = XXEMUL_FAST_QUICK_XMM_PCMPGTW; break;
                case XXEMUL_PACKED128_PUNPCKLBW: quick = XXEMUL_FAST_QUICK_XMM_PUNPCKLBW; break;
                case XXEMUL_PACKED128_PUNPCKLWD: quick = XXEMUL_FAST_QUICK_XMM_PUNPCKLWD; break;
                case XXEMUL_PACKED128_PUNPCKLDQ: quick = XXEMUL_FAST_QUICK_XMM_PUNPCKLDQ; break;
                case XXEMUL_PACKED128_PUNPCKHBW: quick = XXEMUL_FAST_QUICK_XMM_PUNPCKHBW; break;
                case XXEMUL_PACKED128_PUNPCKHWD: quick = XXEMUL_FAST_QUICK_XMM_PUNPCKHWD; break;
                case XXEMUL_PACKED128_PAVGB: quick = XXEMUL_FAST_QUICK_XMM_PAVGB; break;
                case XXEMUL_PACKED128_SUBPS: quick = XXEMUL_FAST_QUICK_XMM_SUBPS; break;
                case XXEMUL_PACKED128_SUBPD: quick = XXEMUL_FAST_QUICK_XMM_SUBPD; break;
                case XXEMUL_PACKED128_DIVPS: quick = XXEMUL_FAST_QUICK_XMM_DIVPS; break;
                case XXEMUL_PACKED128_DIVPD: quick = XXEMUL_FAST_QUICK_XMM_DIVPD; break;
                case XXEMUL_PACKED128_MINPS: quick = XXEMUL_FAST_QUICK_XMM_MINPS; break;
                case XXEMUL_PACKED128_MINPD: quick = XXEMUL_FAST_QUICK_XMM_MINPD; break;
                case XXEMUL_PACKED128_MAXPS: quick = XXEMUL_FAST_QUICK_XMM_MAXPS; break;
                case XXEMUL_PACKED128_MAXPD: quick = XXEMUL_FAST_QUICK_XMM_MAXPD; break;
                default:
                    fast->kind = !memory ? XXEMUL_FAST_QUICK_XMM_PACKED_REG :
                                 xxemul_x86_fast_xmm_needs_alignment(fast) ? XXEMUL_FAST_QUICK_XMM_PACKED_ALIGNED :
                                 XXEMUL_FAST_QUICK_XMM_PACKED_UNALIGNED;
                    return;
            }
            break;
        case XXEMUL_FAST_XMM_INSERT: fast->kind = XXEMUL_FAST_QUICK_XMM_PINSR; return;
        case XXEMUL_FAST_XMM_EXTRACT: fast->kind = XXEMUL_FAST_QUICK_XMM_PEXTR; return;
        case XXEMUL_FAST_XMM_COMPARE:
        case XXEMUL_FAST_XMM_CONVERT:
        case XXEMUL_FAST_XMM_TEST:
        other:
            quick = XXEMUL_FAST_QUICK_XMM_OTHER;
            break;
        default: return;
    }
    /* The GPR destinations here are full registers. Keep the original kind
     * in their unused shift field for the general numeric path. */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
    _Static_assert(XXEMUL_FAST_XMM_TEST <= 0xff, "the original kind must fit into destination_shift");
#endif
    fast->destination_shift = (uint8_t)fast->kind;
    fast->kind = (uint16_t)(quick == XXEMUL_FAST_QUICK_XMM_OTHER ? quick : quick + memory);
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

/* The quick loop only uses these primitives with all traps masked. */
static XXEMUL_FAST_OUT_OF_LINE uint64_t xxemul_x86_quick_comi_exact(xxemul *e, uint64_t left, uint64_t right, unsigned width, int signaling)
{
    unsigned flags = 0u;
    const uint64_t result = sse_comi(e->x86_mxcsr, left, right, width, signaling, &flags);
    e->x86_mxcsr |= flags;
    return result;
}

/* Zeros, normal numbers and infinities order like sign-magnitude integers and raise nothing.
 * Denormals and NaNs, which can set flags, take the exact path. */
static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_quick_comi(xxemul *e, uint64_t left, uint64_t right, unsigned width, int signaling)
{
    const unsigned top = width * 8u - 1u;
    const uint64_t magnitude = (UINT64_C(1) << top) - 1u;
    const uint64_t infinity = width == 4u ? UINT64_C(0x7f800000) : UINT64_C(0x7ff0000000000000);
    const uint64_t denormals = width == 4u ? UINT64_C(0x7fffff) : UINT64_C(0xfffffffffffff);
    const uint64_t a = left & magnitude, b = right & magnitude;
    const uint64_t a_sign = 0u - (left >> top), b_sign = 0u - (right >> top);
    /* Biased so that an unsigned comparison orders the signed values. */
    const uint64_t a_key = ((a ^ a_sign) - a_sign) ^ (UINT64_C(1) << 63), b_key = ((b ^ b_sign) - b_sign) ^ (UINT64_C(1) << 63);
    if ((a - 1u < denormals) | (b - 1u < denormals) | (a > infinity) | (b > infinity))
        return xxemul_x86_quick_comi_exact(e, left, right, width, signaling);
    return (a_key < b_key ? XXEMUL_X86_FLAG_CF : 0u) | (a_key == b_key ? XXEMUL_X86_FLAG_ZF : 0u);
}

/* data is the operand in memory or NULL, and right its low bytes. Returns 1
 * with a result for the general register or memory operand, 0 without one. */
static XXEMUL_FAST_OUT_OF_LINE int xxemul_x86_fast_execute_xmm(xxemul *emulator, const xxemul_x86_fast_operation *fast, uint8_t *data, uint64_t right, uint64_t *result)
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
#if defined(XXEMUL_PACKED128_SSE2)
        case XXEMUL_FAST_XMM_SCALAR_SINGLE:
        case XXEMUL_FAST_XMM_SCALAR_DOUBLE: {
            const unsigned width = fast->kind == XXEMUL_FAST_XMM_SCALAR_SINGLE ? 4u : 8u;
            const uint64_t left = sse_read(xmm, width);
            const unsigned op = fast->address_size;
            xxemul_packed128_scalar(op, width == 4u, xmm, right);
            if ((op == XXEMUL_PACKED128_SCALAR_ADD || op == XXEMUL_PACKED128_SCALAR_MUL) &&
                (left & ~sse_sign(width)) > sse_infinity(width))
                sse_write(xmm, width, left | (UINT64_C(1) << (sse_fraction_bits(width) - 1u)));
            return 0;
        }
        case XXEMUL_FAST_XMM_SQRT:
            sse_native_sqrt(xmm, right, fast->source_size);
            return 0;
#endif
        case XXEMUL_FAST_XMM_COMPARE_SINGLE:
        case XXEMUL_FAST_XMM_COMPARE_DOUBLE:
#if defined(XXEMUL_PACKED128_SSE2)
            sse_native_compare(xmm, source, fast->source_size, 1, (unsigned)fast->immediate & 7u);
#else
            (void)xxemul_x86_xmm_compare(emulator, xmm, source, fast->source_size, 1u, (unsigned)fast->immediate & 7u);
#endif
            return 0;
        case XXEMUL_FAST_XMM_FLAGS_SINGLE:
        case XXEMUL_FAST_XMM_FLAGS_DOUBLE: {
            const unsigned width = fast->source_size;
            const uint64_t comparison = xxemul_x86_quick_comi(emulator, xxemul_x86_fast_load(xmm, (uint8_t)width), right, width, fast->address_size);
            emulator->x86.flags = (emulator->x86.flags & ~UINT64_C(0x8d5)) | comparison;
            return 0;
        }
        case XXEMUL_FAST_XMM_INTEGER_TO_SINGLE:
        case XXEMUL_FAST_XMM_INTEGER_TO_DOUBLE: {
            const unsigned width = fast->kind == XXEMUL_FAST_XMM_INTEGER_TO_SINGLE ? 4u : 8u;
            unsigned flags = 0u;
            const uint64_t bits = sse_from_integer(emulator->x86_mxcsr, (int64_t)xxemul_sign_extend(right, fast->source_size),
                                                  width, &flags);
            emulator->x86_mxcsr |= flags;
            sse_write(xmm, width, bits);
            return 0;
        }
        case XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE:
        case XXEMUL_FAST_XMM_DOUBLE_TO_SINGLE: {
            const unsigned width = fast->kind == XXEMUL_FAST_XMM_SINGLE_TO_DOUBLE ? 8u : 4u;
            unsigned flags = 0u;
            const uint64_t bits = sse_convert(emulator->x86_mxcsr, right, fast->source_size, width, &flags);
            emulator->x86_mxcsr |= flags;
            sse_write(xmm, width, bits);
            return 0;
        }
        case XXEMUL_FAST_XMM_TO_ROUNDED: {
            unsigned flags = 0u;
            *result = sse_to_integer(emulator->x86_mxcsr, right, fast->source_size, fast->size, fast->address_size, &flags);
            emulator->x86_mxcsr |= flags;
            return 1;
        }
        default: return 0;
    }
}


/* Less frequent operations share a call so their preparation does not
 * add live values to the common integer cases of the flat loop. */
static XXEMUL_FAST_OUT_OF_LINE void xxemul_x86_xmm_execute_extended(xxemul *emulator, const xxemul_x86_fast_operation *fast,
                                                                 const uint8_t *source, unsigned kind)
{
    uint8_t *const destination = emulator->x86.xmm[fast->condition];
    const unsigned name = (unsigned)fast->immediate;
    uint8_t result[16];
    switch (kind) {
        case XXEMUL_FAST_XMM_WIDEN:
            xxemul_x86_xmm_widen(destination, source, fast->address_size);
            return;
        case XXEMUL_FAST_XMM_TEST:
            emulator->x86.flags = (emulator->x86.flags & ~UINT64_C(0x8d5)) | xxemul_x86_xmm_test_flags(destination, source);
            return;
        case XXEMUL_FAST_XMM_COMPARE:
#if defined(XXEMUL_PACKED128_SSE2)
            sse_native_compare(destination, source, fast->address_size, 0, name & 7u);
#else
            (void)xxemul_x86_xmm_compare(emulator, destination, source, fast->address_size, 16u / fast->address_size, name & 7u);
#endif
            return;
        case XXEMUL_FAST_XMM_CONVERT:
#if defined(XXEMUL_PACKED128_SSE2)
            sse_native_convert(name, destination, source);
#else
            (void)xxemul_x86_xmm_convert_packed(emulator, name, destination, source);
#endif
            return;
        default: break;
    }
    if (source == destination && (name == CDISASM_X86_NAME_PBLENDW || name == CDISASM_X86_NAME_BLENDPS || name == CDISASM_X86_NAME_BLENDPD)) return;
    switch (name) {
        case CDISASM_X86_NAME_PBLENDW:
        case CDISASM_X86_NAME_BLENDPS:
        case CDISASM_X86_NAME_BLENDPD: {
            const unsigned width = name == CDISASM_X86_NAME_PBLENDW ? 2u : name == CDISASM_X86_NAME_BLENDPS ? 4u : 8u;
            for (unsigned lane = 0u; lane < 16u / width; ++lane)
                if (((fast->address_size >> lane) & 1u) != 0u) memcpy(destination + lane * width, source + lane * width, width);
            return;
        }
        case CDISASM_X86_NAME_BLENDVPS:
        case CDISASM_X86_NAME_BLENDVPD: {
            const unsigned high = name == CDISASM_X86_NAME_BLENDVPS ? 3u : 7u;
            const uint8_t *const mask = emulator->x86.xmm[0];
            for (unsigned i = 0u; i < 16u; ++i)
                result[i] = (mask[i | high] & 0x80u) != 0u ? source[i] : destination[i];
            break;
        }
        default:
            if (!sse_packed(name, destination, source, 16u, result)) return;
            break;
    }
    memcpy(destination, result, sizeof(result));
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_quick_cvti(xxemul *e, uint8_t *xmm, int64_t integer, unsigned from, unsigned to)
{
#if defined(XXEMUL_PACKED128_SSE2)
    if (from == 4u) {
        if (to == 4u) _mm_store_ss((float *)(void *)xmm, _mm_cvtsi32_ss(_mm_setzero_ps(), (int32_t)integer));
        else _mm_store_sd((double *)(void *)xmm, _mm_cvtsi32_sd(_mm_setzero_pd(), (int32_t)integer));
        return;
    }
#if defined(_M_X64) || defined(__x86_64__)
    if (to == 4u) _mm_store_ss((float *)(void *)xmm, _mm_cvtsi64_ss(_mm_setzero_ps(), integer));
    else _mm_store_sd((double *)(void *)xmm, _mm_cvtsi64_sd(_mm_setzero_pd(), integer));
    return;
#endif
#else
    (void)from;
#endif
#if !defined(XXEMUL_PACKED128_SSE2) || !(defined(_M_X64) || defined(__x86_64__))
    unsigned flags = 0u;
    sse_write(xmm, to, sse_from_integer(e->x86_mxcsr, integer, to, &flags));
    e->x86_mxcsr |= flags;
#else
    (void)e;
#endif
}

static XXEMUL_ALWAYS_INLINE uint64_t xxemul_x86_quick_cvtt(xxemul *e, uint64_t bits, unsigned from, unsigned to)
{
#if defined(XXEMUL_PACKED128_SSE2)
    const __m128i input = _mm_loadl_epi64((const __m128i *)(const void *)&bits);
    if (to == 4u) return from == 4u ? (uint32_t)_mm_cvttss_si32(_mm_castsi128_ps(input)) :
                                     (uint32_t)_mm_cvttsd_si32(_mm_castsi128_pd(input));
#if defined(_M_X64) || defined(__x86_64__)
    (void)e;
    return from == 4u ? (uint64_t)_mm_cvttss_si64(_mm_castsi128_ps(input)) :
                        (uint64_t)_mm_cvttsd_si64(_mm_castsi128_pd(input));
#endif
#endif
#if !defined(XXEMUL_PACKED128_SSE2) || !(defined(_M_X64) || defined(__x86_64__))
    unsigned flags = 0u;
    const uint64_t result = sse_to_integer(e->x86_mxcsr, bits, from, to, 1, &flags);
    e->x86_mxcsr |= flags;
    return result;
#endif
}

static XXEMUL_ALWAYS_INLINE void xxemul_x86_quick_cvtfp(xxemul *e, uint8_t *xmm, uint64_t bits, unsigned from)
{
#if defined(XXEMUL_PACKED128_SSE2)
    const __m128i input = _mm_loadl_epi64((const __m128i *)(const void *)&bits);
    (void)e;
    if (from == 4u) _mm_store_sd((double *)(void *)xmm, _mm_cvtss_sd(_mm_setzero_pd(), _mm_castsi128_ps(input)));
    else _mm_store_ss((float *)(void *)xmm, _mm_cvtsd_ss(_mm_setzero_ps(), _mm_castsi128_pd(input)));
#else
    const unsigned to = from == 4u ? 8u : 4u;
    unsigned flags = 0u;
    sse_write(xmm, to, sse_convert(e->x86_mxcsr, bits, from, to, &flags));
    e->x86_mxcsr |= flags;
#endif
}

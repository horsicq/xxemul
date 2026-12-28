/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The classic MIPS32 and MIPS64 loops differ in register width, sign
 * extension of word results, and the extra doubleword operations. */
#if XXEMUL_ENABLE_ELF
#include "xxemul_risc_block.h"
#ifdef XXEMUL_MIPS_FAST_64
typedef uint64_t mips_fast_reg;
typedef int64_t mips_fast_signed;
#define MIPS_FAST_RUN xxemul_mips64_run_fast
#define MIPS_FAST_STATE mips64
#define MIPS_FAST_STATE_TYPE xxemul_mips64_state
#define MIPS_FAST_PENDING mips64_delay_pending
#define MIPS_FAST_TARGET mips64_branch_target
#define MIPS_FAST_LE XXEMUL_MODE_MIPS64
#define MIPS_FAST_BE XXEMUL_MODE_MIPS64_BE
#define MIPS_FAST_ISA CDISASM_MIPS_DECODE_FLAG_ISA_64R2
#define MIPS_FAST_ROR_WORD m64_ror_word
#define MIPS_FAST_COP1 m64_fp_cop1
#define MIPS_FAST_MADD m64_fp_multiply_add
#else
typedef uint32_t mips_fast_reg;
typedef int32_t mips_fast_signed;
#define MIPS_FAST_RUN xxemul_mips_run_fast
#define MIPS_FAST_STATE mips
#define MIPS_FAST_STATE_TYPE xxemul_mips_state
#define MIPS_FAST_PENDING mips_delay_pending
#define MIPS_FAST_TARGET mips_branch_target
#define MIPS_FAST_LE XXEMUL_MODE_MIPS32_LE
#define MIPS_FAST_BE XXEMUL_MODE_MIPS32_BE
#define MIPS_FAST_ISA CDISASM_MIPS_DECODE_FLAG_ISA_32R2
#define MIPS_FAST_ROR_WORD mips_ror
#define MIPS_FAST_COP1 mips_fp_cop1
#define MIPS_FAST_MADD mips_fp_multiply_add
#endif

static inline mips_fast_reg mips_fast_word(uint32_t value)
{
#ifdef XXEMUL_MIPS_FAST_64
    return m64_word(value);
#else
    return value;
#endif
}

static inline mips_fast_reg mips_fast_sar_word(uint32_t value, unsigned shift)
{
#ifdef XXEMUL_MIPS_FAST_64
    return m64_sar(m64_word(value), shift & 31u);
#else
    return mips_sar(value, shift);
#endif
}

static uint8_t *mips_fast_lookup(xxemul_linux_process *process, xxemul_linux_fast_memory *memory,
                                 uint64_t address, unsigned size, int writing)
{
    const uint64_t page = address & ~UINT64_C(4095);
    xxemul_linux_fast_mapping *range = memory->mapping;
    unsigned i;

    for (i = 0u; i < XXEMUL_LINUX_FAST_MAPPINGS; ++i, ++range) {
        if (range->low <= address && address < range->high) break;
    }
    if (i == XXEMUL_LINUX_FAST_MAPPINGS) {
        range = &memory->mapping[memory->next++ % XXEMUL_LINUX_FAST_MAPPINGS];
        if (!xxemul_linux_fast_range(process, address, &range->low, &range->high, &range->data, &range->writable)) {
            range->low = range->high = 0u;
            return NULL;
        }
    }
    if (size > range->high - address || (writing && !range->writable)) return NULL;
    if (page >= range->low && range->high - page >= 4096u) {
        xxemul_linux_fast_page *entry = &memory->page[(page >> 12u) % XXEMUL_LINUX_FAST_PAGES];
        entry->tag = page;
        entry->data = range->data + (size_t)(page - range->low);
        entry->writable = range->writable;
    }
    return range->data + (size_t)(address - range->low);
}

static inline uint8_t *mips_fast_data(xxemul_linux_process *process, xxemul_linux_fast_memory *memory,
                                     uint64_t address, unsigned size, int writing)
{
    const unsigned offset = (unsigned)address & 4095u;
    const xxemul_linux_fast_page *entry = &memory->page[(address >> 12u) % XXEMUL_LINUX_FAST_PAGES];

    /* All callers check natural alignment, so the access fits in the page
     * and in the guest address width. Only full pages enter the table. */
    if (entry->tag == address - offset && (!writing || entry->writable)) return entry->data + offset;
    return mips_fast_lookup(process, memory, address, size, writing);
}

static inline uint32_t mips_fast_load_word(const uint8_t *data, int big)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (!big) {
        uint32_t value;
        memcpy(&value, data, sizeof(value));
        return value;
    }
#else
    if (!big) return (uint32_t)data[3] << 24u | (uint32_t)data[2] << 16u | (uint32_t)data[1] << 8u | data[0];
#endif
    return (uint32_t)data[0] << 24u | (uint32_t)data[1] << 16u | (uint32_t)data[2] << 8u | data[3];
}

static inline uint64_t mips_fast_load_doubleword(const uint8_t *data, int big)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (!big) {
        uint64_t value;
        memcpy(&value, data, sizeof(value));
        return value;
    }
#endif
    return (uint64_t)mips_fast_load_word(data + (big ? 0u : 4u), big) << 32u |
           mips_fast_load_word(data + (big ? 4u : 0u), big);
}

static inline mips_fast_reg mips_fast_load_data(const uint8_t *data, unsigned size, int big)
{
    switch (size) {
        case 1u: return data[0];
        case 2u: return (uint32_t)data[big ? 0u : 1u] << 8u | data[big ? 1u : 0u];
#ifdef XXEMUL_MIPS_FAST_64
        case 8u: return mips_fast_load_doubleword(data, big);
#endif
        default: return mips_fast_load_word(data, big);
    }
}

static inline void mips_fast_store_data(uint8_t *data, unsigned size, uint64_t value, int big)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (!big) {
        xxemul_copy_small(data, &value, size);
        return;
    }
#endif
    for (unsigned i = 0u; i < size; ++i) data[i] = (uint8_t)(value >> (8u * (big ? size - 1u - i : i)));
}

enum {
    MIPS_BLOCK_LENGTH = 16, MIPS_BLOCK_SLOTS = 2048, MIPS_SPECIAL = 64,
    MIPS_FP_MOVE = 128, MIPS_FP_BRANCH, MIPS_FP_ARITHMETIC, MIPS_FP_MADD,
    MIPS_FP_LOAD_INDEXED, MIPS_FP_STORE_INDEXED
};

typedef struct {
    uint32_t imm;
    uint8_t kind, rs, rt, dest, shift, branch, compare_branch;
} mips_fast_op;

typedef struct {
    uint64_t key;
    mips_fast_op op[MIPS_BLOCK_LENGTH];
    uint8_t bytes[4u * MIPS_BLOCK_LENGTH];
    unsigned count;
} mips_fast_block;

/* The decoded kind is the primary opcode, or the SPECIAL function plus 64.
 * Zero marks an instruction that must be left to single stepping. */
static mips_fast_op mips_fast_decode(uint32_t word)
{
    const unsigned op = word >> 26u;
    const unsigned rs = (word >> 21u) & 31u, rt = (word >> 16u) & 31u;
    const unsigned rd = (word >> 11u) & 31u, sa = (word >> 6u) & 31u, fn = word & 63u;
    const unsigned imm = word & 65535u;
    mips_fast_op result = {(uint32_t)(int32_t)(int16_t)imm, (uint8_t)op,
                           (uint8_t)rs, (uint8_t)rt, (uint8_t)rt, (uint8_t)sa, 0u, 0u};
    int valid;

    switch (op) {
        case 0:
            result.kind = (uint8_t)(MIPS_SPECIAL + fn);
            result.dest = (uint8_t)rd;
            switch (fn) {
                case 0: valid = !rs && word != 0x40u && word != 0xc0u && word != 0x140u; break;
                case 1:
                    result.kind = MIPS_FP_MOVE;
                    valid = !sa && !(rt & 2u);
                    break;
                case 2: valid = rs <= 1u; break;
                case 3: valid = !rs; break;
                case 6: valid = sa <= 1u; break;
                case 8: case 9:
                    result.branch = 1u;
                    valid = !rt && !sa && (fn == 9u || !rd);
                    break;
                case 16: case 18: valid = !rs && !rt && !sa; break;
                case 17: case 19: valid = !rt && !rd && !sa; break;
                case 24: case 25:
#ifdef XXEMUL_MIPS_FAST_64
                case 28: case 29:
#endif
                    valid = !rd && !sa;
                    break;
                case 4: case 7: case 10: case 11:
                case 33: case 35: case 36: case 37: case 38: case 39: case 42: case 43:
#ifdef XXEMUL_MIPS_FAST_64
                case 20: case 23: case 45: case 47:
#endif
                    valid = !sa;
                    break;
#ifdef XXEMUL_MIPS_FAST_64
                case 22: valid = sa <= 1u; break;
                case 56: case 59: case 60: case 63: valid = !rs; break;
                case 58: case 62: valid = rs <= 1u; break;
#endif
                default: valid = 0; break;
            }
            if (!valid) result.kind = 0u;
            break;
        case 1:
            if (rt & ~19u) result.kind = 0u;
            result.branch = 1u;
            result.imm *= 4u;
            break;
        case 2: case 3:
            result.branch = 1u;
            result.dest = op == 3u ? 31u : 0u;
            result.imm = (word & 0x03ffffffu) << 2u;
            break;
        case 6: case 7: case 22: case 23:
            if (rt) result.kind = 0u;
            /* fall through */
        case 4: case 5: case 20: case 21:
            result.branch = 1u;
            result.imm *= 4u;
            break;
        case 9: case 10: case 11: break;
        case 12: case 13: case 14: result.imm = imm; break;
        case 15: if (rs) result.kind = 0u; result.imm = imm << 16u; break;
        case 17: /* COP1 */
            if (rs == 8u) {
                result.kind = MIPS_FP_BRANCH;
                result.branch = 1u;
                result.imm *= 4u;
            } else if (rs == 0u || rs == 3u || rs == 4u || rs == 7u || rs == 16u || rs == 17u || rs == 20u
#ifdef XXEMUL_MIPS_FAST_64
                       || rs == 1u || rs == 5u || rs == 21u
#endif
            ) {
                /* Control registers stay in the step path. COP1 arithmetic
                 * uses the same helper as step, including its operand checks. */
                result.kind = MIPS_FP_ARITHMETIC;
                result.imm = word;
            } else result.kind = 0u;
            break;
        case 19: /* COP1X */
            if (fn >= 32u && (fn & 7u) <= 1u) {
                result.kind = MIPS_FP_MADD;
                result.imm = word;
            } else if (fn == 0u || fn == 1u || fn == 8u || fn == 9u) {
                const int store = (fn & 8u) != 0u;
                result.kind = (uint8_t)(store ? MIPS_FP_STORE_INDEXED : MIPS_FP_LOAD_INDEXED);
                result.dest = (uint8_t)(store ? rd : sa);
                result.shift = (uint8_t)((fn & 1u) ? 8u : 4u);
            } else result.kind = 0u;
            break;
        case 28:
            if ((word & 2047u) != 2u) result.kind = 0u;
            result.dest = (uint8_t)rd;
            break;
        case 31: /* EXT, DEXT */
            if (fn == 0u && sa + rd < 32u) result.imm = UINT32_MAX >> (31u - rd);
#ifdef XXEMUL_MIPS_FAST_64
            else if (fn == 3u) {
                result.imm = UINT32_MAX >> (31u - rd);
                result.shift |= 32u; /* DEXT leaves a zero-extended result. */
            }
#endif
            else result.kind = 0u;
            break;
        case 32: case 36: case 40: result.shift = 1u; break;
        case 33: case 37: case 41: result.shift = 2u; break;
        case 35: case 43: result.shift = 4u; break;
        case 49: case 57: result.shift = 4u; break; /* LWC1, SWC1 */
        case 53: case 61: result.shift = 8u; break; /* LDC1, SDC1 */
#ifdef XXEMUL_MIPS_FAST_64
        case 25: break;
        case 39: result.shift = 4u; break;
        case 55: case 63: result.shift = 8u; break;
#endif
        default: result.kind = 0u; break;
    }
    return result;
}

static void mips_fast_build(const xxemul *e, mips_fast_block *block, const uint8_t *code,
                            unsigned available, uint64_t key, int big)
{
    unsigned count = 0u;
    int delay_slot = 0;
    while (count < available) {
        const mips_fast_op op = mips_fast_decode(mips_fast_load_word(code + count * 4u, big));
        if (!op.kind || (delay_slot && op.branch)) break;
        if (op.kind >= MIPS_FP_MOVE || op.kind == 31u) {
            cdisasm_mips_instruction decoded;
            /* Check the operand encoding once when building the block. The
             * same FP word can be reserved on another CPU profile. */
            if (cdisasm_mips_decode(e->cpu_id, e->decode_mode, code + count * 4u, 4u,
                                  (key & ~UINT64_C(3)) + count * 4u, &e->decode_flags, &decoded) != 4u)
                break;
        }
        if (count && (op.kind == 4u || op.kind == 5u)) {
            mips_fast_op *const previous = &block->op[count - 1u];
            const unsigned kind = previous->kind;
            if ((kind == MIPS_SPECIAL + 42u || kind == MIPS_SPECIAL + 43u || kind == 10u || kind == 11u) &&
                previous->dest && (op.rs == previous->dest || op.rt == previous->dest))
                previous->compare_branch = 1u;
        }
        block->op[count++] = op;
        if (delay_slot) break;
        delay_slot = op.branch;
    }
    memcpy(block->bytes, code, count * 4u);
    block->key = key;
    block->count = count;
}

static inline int mips_fast_same_block(const mips_fast_block *block, const uint8_t *code)
{
    const unsigned size = block->count * 4u;
    unsigned offset = 0u;
    /* Check exactly the cached bytes. A block at a page end cannot safely
     * read farther, and most loop blocks fit in a few words. */
    for (; offset + 8u <= size; offset += 8u) {
        uint64_t saved, actual;
        memcpy(&saved, block->bytes + offset, sizeof(saved));
        memcpy(&actual, code + offset, sizeof(actual));
        if (saved != actual) return 0;
    }
    if (offset != size) {
        uint32_t saved, actual;
        memcpy(&saved, block->bytes + offset, sizeof(saved));
        memcpy(&actual, code + offset, sizeof(actual));
        return saved == actual;
    }
    return 1;
}

#define MIPS_FAST_LOOP mips_run_integer
#define MIPS_FAST_FLOAT 0
#include "xxemul_mips_fast_loop.inc"
#undef MIPS_FAST_FLOAT
#undef MIPS_FAST_LOOP

#define MIPS_FAST_LOOP mips_run_mixed
#define MIPS_FAST_FLOAT 1
#include "xxemul_mips_fast_loop.inc"
#undef MIPS_FAST_FLOAT
#undef MIPS_FAST_LOOP

uint64_t MIPS_FAST_RUN(xxemul *e, uint64_t limit)
{
    int needs_mixed_loop = 0;
    const uint64_t done = mips_run_integer(e, limit, &needs_mixed_loop);
    return needs_mixed_loop ? done + mips_run_mixed(e, limit - done) : done;
}

#undef MIPS_FAST_RUN
#undef MIPS_FAST_STATE
#undef MIPS_FAST_STATE_TYPE
#undef MIPS_FAST_PENDING
#undef MIPS_FAST_TARGET
#undef MIPS_FAST_LE
#undef MIPS_FAST_BE
#undef MIPS_FAST_ISA
#undef MIPS_FAST_ROR_WORD
#undef MIPS_FAST_COP1
#undef MIPS_FAST_MADD
#endif

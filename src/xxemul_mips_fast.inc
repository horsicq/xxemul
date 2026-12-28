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

static inline mips_fast_reg mips_fast_load_data(const uint8_t *data, unsigned size, int big)
{
    switch (size) {
        case 1u: return data[0];
        case 2u: return (uint32_t)data[big ? 0u : 1u] << 8u | data[big ? 1u : 0u];
#ifdef XXEMUL_MIPS_FAST_64
        case 8u:
#if XXEMUL_LITTLE_ENDIAN_HOST
            if (!big) {
                uint64_t value;
                memcpy(&value, data, sizeof(value));
                return value;
            }
#endif
            return (uint64_t)mips_fast_load_word(data + (big ? 0u : 4u), big) << 32u |
                   mips_fast_load_word(data + (big ? 4u : 0u), big);
#endif
        default: return mips_fast_load_word(data, big);
    }
}

static inline void mips_fast_store_data(uint8_t *data, unsigned size, mips_fast_reg value, int big)
{
#if XXEMUL_LITTLE_ENDIAN_HOST
    if (!big) {
        xxemul_copy_small(data, &value, size);
        return;
    }
#endif
    for (unsigned i = 0u; i < size; ++i) data[i] = (uint8_t)(value >> (8u * (big ? size - 1u - i : i)));
}

enum { MIPS_BLOCK_LENGTH = 16, MIPS_BLOCK_SLOTS = 2048, MIPS_SPECIAL = 64 };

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
        case 28:
            if ((word & 2047u) != 2u) result.kind = 0u;
            result.dest = (uint8_t)rd;
            break;
        case 32: case 36: case 40: result.shift = 1u; break;
        case 33: case 37: case 41: result.shift = 2u; break;
        case 35: case 43: result.shift = 4u; break;
#ifdef XXEMUL_MIPS_FAST_64
        case 25: break;
        case 39: result.shift = 4u; break;
        case 55: case 63: result.shift = 8u; break;
#endif
        default: result.kind = 0u; break;
    }
    return result;
}

static void mips_fast_build(mips_fast_block *block, const uint8_t *code,
                            unsigned available, uint64_t key, int big)
{
    unsigned count = 0u;
    int delay_slot = 0;
    while (count < available) {
        const mips_fast_op op = mips_fast_decode(mips_fast_load_word(code + count * 4u, big));
        if (!op.kind || (delay_slot && op.branch)) break;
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

uint64_t MIPS_FAST_RUN(xxemul *e, uint64_t limit)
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
        const unsigned offset = (unsigned)pc & 4095u;
        const mips_fast_reg page = pc - offset;
        const uint64_t key = (uint64_t)pc | (unsigned)big | (sizeof(pc) == 8u ? 2u : 0u);
        const uint64_t word_address = (uint64_t)pc >> 2u;
        mips_fast_block *const block = &blocks[(word_address ^ (word_address >> 8u)) & (MIPS_BLOCK_SLOTS - 1u)];
        const uint8_t *code;
        unsigned available = (4096u - offset) / 4u, count, i = 0u;
        unsigned slot = delayed ? 0u : MIPS_BLOCK_LENGTH;
        unsigned annul = 0u;
        int fault = 0;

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
        if (block->key != key || !block->count || block->count > available ||
            memcmp(block->bytes, code, block->count * 4u) != 0)
            mips_fast_build(block, code, available, key, big);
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
                default: goto stop;
            }
            if (dest) r->gpr[dest] = value;
        retire:
            continue;
        stored:
            e->mips_reservation_valid = 0;
            e->mips64_reservation_valid = 0;
            if (xxemul_risc_block_written(code, block->count * 4u, written, write_size)) {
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

#undef MIPS_FAST_RUN
#undef MIPS_FAST_STATE
#undef MIPS_FAST_STATE_TYPE
#undef MIPS_FAST_PENDING
#undef MIPS_FAST_TARGET
#undef MIPS_FAST_LE
#undef MIPS_FAST_BE
#undef MIPS_FAST_ISA
#undef MIPS_FAST_ROR_WORD
#endif

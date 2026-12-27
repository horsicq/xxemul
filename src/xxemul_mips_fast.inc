/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* The classic MIPS32 and MIPS64 loops differ in register width, sign
 * extension of word results, and the extra doubleword operations. */
#if XXEMUL_ENABLE_ELF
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

uint64_t MIPS_FAST_RUN(xxemul *e, uint64_t limit)
{
    const int big = e->mode == MIPS_FAST_BE;
    const cdisasm_mips_decode_flags flags =
        CDISASM_MIPS_DECODE_FLAGS_INITIALIZER(MIPS_FAST_ISA | (big ? CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN : UINT64_C(0)));
    MIPS_FAST_STATE_TYPE *const r = &e->MIPS_FAST_STATE;
    xxemul_linux_process *const process = e->linux_process;
    xxemul_linux_fast_memory *memory;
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

    for (; done < limit; ++done) {
        uint32_t insn;
        unsigned op, rs, rt, rd, sa, fn, imm, dest;
        int32_t simm;
        mips_fast_reg a, b, value;
        int taken, likely;
        const uint8_t *code;

        if (pc & 3u) break;
        code = mips_fast_data(process, memory, pc, 4u, 0);
        if (!code) break;
        /* A store can have rewritten this word, including in a delay slot. */
        insn = mips_fast_load_word(code, big);
        op = insn >> 26u;
        rs = (insn >> 21u) & 31u;
        rt = (insn >> 16u) & 31u;
        imm = insn & 65535u;
        simm = (int16_t)imm;
        a = r->gpr[rs];
        b = r->gpr[rt];
        dest = rt;
        switch (op) {
            case 0u: /* SPECIAL */
                rd = (insn >> 11u) & 31u;
                sa = (insn >> 6u) & 31u;
                fn = insn & 63u;
                dest = rd;
                switch (fn) {
                    case 0u: /* SLL, including NOP */
                        if (rs || insn == 0x40u || insn == 0xc0u || insn == 0x140u) goto stop; /* SSNOP, EHB, PAUSE */
                        value = mips_fast_word((uint32_t)b << sa);
                        break;
                    case 2u: /* SRL, ROTR */
                        if (rs > 1u) goto stop;
                        value = mips_fast_word(rs ? MIPS_FAST_ROR_WORD((uint32_t)b, sa) : (uint32_t)b >> sa);
                        break;
                    case 3u: /* SRA */
                        if (rs) goto stop;
                        value = mips_fast_sar_word((uint32_t)b, sa);
                        break;
                    case 4u: /* SLLV */
                        if (sa) goto stop;
                        value = mips_fast_word((uint32_t)b << (a & 31u));
                        break;
                    case 6u: /* SRLV, ROTRV */
                        if (sa > 1u) goto stop;
                        value = mips_fast_word(sa ? MIPS_FAST_ROR_WORD((uint32_t)b, (unsigned)a) : (uint32_t)b >> (a & 31u));
                        break;
                    case 7u: /* SRAV */
                        if (sa) goto stop;
                        value = mips_fast_sar_word((uint32_t)b, (unsigned)a);
                        break;
                    case 8u: /* JR */
                    case 9u: /* JALR */
                        if (delayed || rt || sa || (fn == 8u && rd)) goto stop;
                        if (rd) r->gpr[rd] = pc + 8u;
                        target = a;
                        goto delay_slot;
                    case 10u: /* MOVZ */
                    case 11u: /* MOVN */
                        if (sa) goto stop;
                        if ((b != 0u) != (fn == 11u)) goto retire;
                        value = a;
                        break;
                    case 16u: /* MFHI */
                    case 18u: /* MFLO */
                        if (rs || rt || sa) goto stop;
                        value = fn == 16u ? r->hi : r->lo;
                        break;
                    case 17u: /* MTHI */
                    case 19u: /* MTLO */
                        if (rt || rd || sa) goto stop;
                        if (fn == 17u) r->hi = a;
                        else r->lo = a;
                        goto retire;
                    case 24u: /* MULT */
                    case 25u: { /* MULTU */
                        uint64_t product;
                        if (rd || sa) goto stop;
                        product = fn == 24u ? (uint64_t)((int64_t)(int32_t)a * (int32_t)b) : (uint64_t)(uint32_t)a * (uint32_t)b;
                        r->hi = mips_fast_word((uint32_t)(product >> 32u));
                        r->lo = mips_fast_word((uint32_t)product);
                        goto retire;
                    }
#ifdef XXEMUL_MIPS_FAST_64
                    case 20u: /* DSLLV */
                        if (sa) goto stop;
                        value = b << (a & 63u);
                        break;
                    case 22u: /* DSRLV, DROTRV */
                        if (sa > 1u) goto stop;
                        value = sa ? m64_ror(b, (unsigned)a) : b >> (a & 63u);
                        break;
                    case 23u: /* DSRAV */
                        if (sa) goto stop;
                        value = m64_sar(b, (unsigned)a);
                        break;
                    case 56u: /* DSLL */
                    case 60u: /* DSLL32 */
                        if (rs) goto stop;
                        value = b << (sa + (fn == 60u ? 32u : 0u));
                        break;
                    case 58u: /* DSRL, DROTR */
                    case 62u: /* DSRL32, DROTR32 */
                        if (rs > 1u) goto stop;
                        sa += fn == 62u ? 32u : 0u;
                        value = rs ? m64_ror(b, sa) : b >> sa;
                        break;
                    case 59u: /* DSRA */
                    case 63u: /* DSRA32 */
                        if (rs) goto stop;
                        value = m64_sar(b, sa + (fn == 63u ? 32u : 0u));
                        break;
                    case 45u: if (sa) goto stop; value = a + b; break; /* DADDU */
                    case 47u: if (sa) goto stop; value = a - b; break; /* DSUBU */
#endif
                    case 33u: if (sa) goto stop; value = mips_fast_word((uint32_t)a + (uint32_t)b); break; /* ADDU */
                    case 35u: if (sa) goto stop; value = mips_fast_word((uint32_t)a - (uint32_t)b); break; /* SUBU */
                    case 36u: if (sa) goto stop; value = a & b; break; /* AND */
                    case 37u: if (sa) goto stop; value = a | b; break; /* OR */
                    case 38u: if (sa) goto stop; value = a ^ b; break; /* XOR */
                    case 39u: if (sa) goto stop; value = ~(a | b); break; /* NOR */
                    case 42u: if (sa) goto stop; value = (mips_fast_signed)a < (mips_fast_signed)b; break; /* SLT */
                    case 43u: if (sa) goto stop; value = a < b; break; /* SLTU */
                    default: goto stop;
                }
                break;
            case 1u: /* BLTZ, BGEZ and their likely and link forms */
                if (delayed || (rt & ~19u)) goto stop;
                taken = ((mips_fast_signed)a >= 0) == ((rt & 1u) != 0u);
                likely = (rt & 2u) != 0u;
                if (rt & 16u) r->gpr[31] = pc + 8u;
                goto relative_branch;
            case 2u: /* J */
            case 3u: /* JAL */
                if (delayed) goto stop;
                if (op == 3u) r->gpr[31] = pc + 8u;
                target = ((pc + 4u) & ~(mips_fast_reg)0x0fffffffu) | ((insn & 0x03ffffffu) << 2u);
                goto delay_slot;
            case 4u: case 20u: taken = a == b; likely = op == 20u; goto conditional_branch; /* BEQ(L) */
            case 5u: case 21u: taken = a != b; likely = op == 21u; goto conditional_branch; /* BNE(L) */
            case 6u: case 22u: /* BLEZ(L) */
                if (rt) goto stop;
                taken = (mips_fast_signed)a <= 0;
                likely = op == 22u;
                goto conditional_branch;
            case 7u: case 23u: /* BGTZ(L) */
                if (rt) goto stop;
                taken = (mips_fast_signed)a > 0;
                likely = op == 23u;
                goto conditional_branch;
            case 9u: value = mips_fast_word((uint32_t)a + (uint32_t)simm); break; /* ADDIU */
            case 10u: value = (mips_fast_signed)a < simm; break; /* SLTI */
            case 11u: value = a < (mips_fast_reg)simm; break; /* SLTIU */
            case 12u: value = a & imm; break; /* ANDI */
            case 13u: value = a | imm; break; /* ORI */
            case 14u: value = a ^ imm; break; /* XORI */
            case 15u: if (rs) goto stop; value = mips_fast_word(imm << 16u); break; /* LUI */
#ifdef XXEMUL_MIPS_FAST_64
            case 25u: value = a + (mips_fast_reg)simm; break; /* DADDIU */
#endif
            case 28u: /* MUL */
                if ((insn & 2047u) != 2u) goto stop;
                dest = (insn >> 11u) & 31u;
                value = mips_fast_word((uint32_t)a * (uint32_t)b);
                break;
            case 32u: case 36u: /* LB, LBU */
            case 33u: case 37u: /* LH, LHU */
            case 35u: /* LW */
            case 40u: case 41u: case 43u: /* SB, SH, SW */
#ifdef XXEMUL_MIPS_FAST_64
            case 39u: case 55u: case 63u: /* LWU, LD, SD */
#endif
            {
                const mips_fast_reg address = a + (mips_fast_reg)simm;
                const unsigned size = (op & 3u) == 0u ? 1u : (op & 3u) == 1u ? 2u : op >= 55u ? 8u : 4u;
                const int store = (op & 8u) != 0u;
                uint8_t *data;
                if (address & (size - 1u)) goto stop;
                data = mips_fast_data(process, memory, address, size, store);
                if (!data) goto stop;
                if (store) {
                    mips_fast_store_data(data, size, b, big);
                    e->mips_reservation_valid = 0;
                    e->mips64_reservation_valid = 0;
                    goto retire;
                }
                value = mips_fast_load_data(data, size, big);
                if (op == 32u) value = (mips_fast_reg)(mips_fast_signed)(int8_t)value;
                else if (op == 33u) value = (mips_fast_reg)(mips_fast_signed)(int16_t)value;
                else if (op == 35u) value = mips_fast_word((uint32_t)value);
                break;
            }
            default: goto stop;
        }
        if (dest) r->gpr[dest] = value;
    retire:
        pc = delayed ? target : pc + 4u;
        delayed = 0;
        continue;
    conditional_branch:
        if (delayed) goto stop;
    relative_branch:
        if (likely && !taken) {
            pc += 8u;
            continue;
        }
        target = taken ? pc + 4u + (mips_fast_reg)(simm * 4) : pc + 8u;
    delay_slot:
        pc += 4u;
        delayed = 1;
    }
stop:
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

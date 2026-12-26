/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_internal.h"
#if XXEMUL_ENABLE_IA64
#include <cdisasm/cdisasm_ia64.h>
#endif
#if XXEMUL_ENABLE_RISCV
#include <cdisasm/cdisasm_riscv.h>
#endif
#if XXEMUL_ENABLE_SPARC
#include <cdisasm/cdisasm_sparc.h>
#endif

/* In order of preference for a profile without an explicit mode. */
static const struct {
    xxemul_arch arch;
    xxemul_mode mode;
    uint32_t decode_mode;
} cpu_modes[] = {
#if XXEMUL_ENABLE_IA64
    {XXEMUL_ARCH_IA64, XXEMUL_MODE_IA64, CDISASM_IA64_MODE_64},
#endif
#if XXEMUL_ENABLE_X86
    {XXEMUL_ARCH_X86, XXEMUL_MODE_X86_64, 64}, {XXEMUL_ARCH_X86, XXEMUL_MODE_X86_32, 32}, {XXEMUL_ARCH_X86, XXEMUL_MODE_X86_16, 16},
#endif
#if XXEMUL_ENABLE_ARM
    {XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_A64, CDISASM_ARM_MODE_A64}, {XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_A32, CDISASM_ARM_MODE_A32},
    {XXEMUL_ARCH_ARM, XXEMUL_MODE_ARM_T32, CDISASM_ARM_MODE_T32},
#endif
#if XXEMUL_ENABLE_MIPS
    {XXEMUL_ARCH_MIPS, XXEMUL_MODE_MIPS64, 64}, {XXEMUL_ARCH_MIPS, XXEMUL_MODE_MIPS32, 32},
    {XXEMUL_ARCH_MIPS, XXEMUL_MODE_MIPS64_BE, 64}, {XXEMUL_ARCH_MIPS, XXEMUL_MODE_MIPS32_BE, 32},
#endif
#if XXEMUL_ENABLE_M68K
    {XXEMUL_ARCH_M68K, XXEMUL_MODE_M68K, 0},
#endif
#if XXEMUL_ENABLE_PPC
    {XXEMUL_ARCH_PPC, XXEMUL_MODE_PPC64_BE, 64}, {XXEMUL_ARCH_PPC, XXEMUL_MODE_PPC32_BE, 32},
    {XXEMUL_ARCH_PPC, XXEMUL_MODE_PPC64_LE, 64}, {XXEMUL_ARCH_PPC, XXEMUL_MODE_PPC32_LE, 32},
    {XXEMUL_ARCH_PPC, XXEMUL_MODE_PPC32_VLE, 32},
#endif
#if XXEMUL_ENABLE_SPU
    {XXEMUL_ARCH_SPU, XXEMUL_MODE_SPU_32, 32},
#endif
#if XXEMUL_ENABLE_MOS65XX
    {XXEMUL_ARCH_MOS65XX, XXEMUL_MODE_MOS65XX_16, 16}, {XXEMUL_ARCH_MOS65XX, XXEMUL_MODE_MOS65XX_24, 24},
#endif
#if XXEMUL_ENABLE_Z80
    {XXEMUL_ARCH_Z80, XXEMUL_MODE_Z80_16, 16}, {XXEMUL_ARCH_Z80, XXEMUL_MODE_Z80_24, 24},
#endif
#if XXEMUL_ENABLE_M680X
    {XXEMUL_ARCH_M680X, XXEMUL_MODE_M680X_16, 16},
#endif
#if XXEMUL_ENABLE_RISCV
    {XXEMUL_ARCH_RISCV, XXEMUL_MODE_RISCV64, 64}, {XXEMUL_ARCH_RISCV, XXEMUL_MODE_RISCV32, 32},
#endif
#if XXEMUL_ENABLE_SPARC
    {XXEMUL_ARCH_SPARC, XXEMUL_MODE_SPARC64, 64}, {XXEMUL_ARCH_SPARC, XXEMUL_MODE_SPARC32, 32},
#endif
};

static const cdisasm_cpu_id default_cpus[] = {
    [0] = CDISASM_CPU_UNKNOWN,
#if XXEMUL_ENABLE_IA64
    [XXEMUL_ARCH_IA64] = CDISASM_IA64_CPU_ITANIUM,
#endif
#if XXEMUL_ENABLE_X86
    [XXEMUL_ARCH_X86] = CDISASM_CPU_X86,
#endif
#if XXEMUL_ENABLE_ARM
    [XXEMUL_ARCH_ARM] = CDISASM_ARM_CPU_ANY,
#endif
#if XXEMUL_ENABLE_MIPS
    [XXEMUL_ARCH_MIPS] = CDISASM_MIPS_CPU_ANY,
#endif
#if XXEMUL_ENABLE_M68K
    [XXEMUL_ARCH_M68K] = CDISASM_M68K_CPU_68000,
#endif
#if XXEMUL_ENABLE_PPC
    [XXEMUL_ARCH_PPC] = CDISASM_PPC_CPU_PPC32,
#endif
#if XXEMUL_ENABLE_SPU
    [XXEMUL_ARCH_SPU] = CDISASM_SPU_CPU_SPU,
#endif
#if XXEMUL_ENABLE_MOS65XX
    [XXEMUL_ARCH_MOS65XX] = CDISASM_MOS65XX_CPU_6502,
#endif
#if XXEMUL_ENABLE_Z80
    [XXEMUL_ARCH_Z80] = CDISASM_Z80_CPU_Z80,
#endif
#if XXEMUL_ENABLE_M680X
    [XXEMUL_ARCH_M680X] = CDISASM_M680X_CPU_6800,
#endif
#if XXEMUL_ENABLE_RISCV
    [XXEMUL_ARCH_RISCV] = CDISASM_RISCV_CPU_RISCV64,
#endif
#if XXEMUL_ENABLE_SPARC
    [XXEMUL_ARCH_SPARC] = CDISASM_SPARC_CPU_V9,
#endif
};

cdisasm_cpu_id xxemul_default_cpu(xxemul_arch arch)
{
    return arch < sizeof(default_cpus) / sizeof(default_cpus[0]) ? default_cpus[arch] : CDISASM_CPU_UNKNOWN;
}

xxemul_arch xxemul_cpu_arch(cdisasm_cpu_id cpu)
{
    xxemul_arch arch;
    for (arch = 1; arch < sizeof(default_cpus) / sizeof(default_cpus[0]); ++arch) {
        if (default_cpus[arch] && CDISASM_CPU_GROUP_OF(cpu) == CDISASM_CPU_GROUP_OF(default_cpus[arch])) return arch;
    }
    return 0;
}

#if XXEMUL_ENABLE_PPC
static int ppc_vle_default(cdisasm_cpu_id cpu)
{
    return cpu == CDISASM_PPC_CPU_VLE || cpu == CDISASM_PPC_CPU_E200Z0 || cpu == CDISASM_PPC_CPU_E200Z0H ||
           cpu == CDISASM_PPC_CPU_E200Z425BN3 || cpu == CDISASM_PPC_CPU_E200Z710N3;
}
#endif

xxemul_mode xxemul_default_cpu_mode(cdisasm_cpu_id cpu)
{
    const xxemul_arch arch = xxemul_cpu_arch(cpu);
    cdisasm_decode_flags available;
    size_t i;
#if XXEMUL_ENABLE_PPC
    if (ppc_vle_default(cpu)) return XXEMUL_MODE_PPC32_VLE;
#endif
#if XXEMUL_ENABLE_Z80
    if (cpu == CDISASM_Z80_CPU_EZ80_ADL) return XXEMUL_MODE_Z80_24;
#endif
    for (i = 0; i < sizeof(cpu_modes) / sizeof(cpu_modes[0]); ++i) {
        if (arch == cpu_modes[i].arch &&
            cdisasm_cpu_decode_flag_mask(cpu, cpu_modes[i].decode_mode, &available) == CDISASM_STATUS_OK) return cpu_modes[i].mode;
    }
    return 0;
}

static uint64_t retro_undocumented_mask(xxemul_arch arch)
{
    switch (arch) {
#if XXEMUL_ENABLE_MOS65XX
        case XXEMUL_ARCH_MOS65XX: return CDISASM_MOS65XX_DECODE_UNDOCUMENTED;
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80: return CDISASM_Z80_DECODE_UNDOCUMENTED;
#endif
        default: return 0;
    }
}

int xxemul_cpu_configure(xxemul *e, cdisasm_cpu_id cpu)
{
    cdisasm_decode_flags available;
    size_t i;
    if (!cpu || !e->arch || xxemul_cpu_arch(cpu) != e->arch) return 0;
    for (i = 0; i < sizeof(cpu_modes) / sizeof(cpu_modes[0]); ++i) {
        if (e->mode == cpu_modes[i].mode && e->arch == cpu_modes[i].arch) break;
    }
    if (i == sizeof(cpu_modes) / sizeof(cpu_modes[0])) return 0;
#if XXEMUL_ENABLE_PPC
    if (ppc_vle_default(cpu) && e->mode == XXEMUL_MODE_PPC32_BE) e->mode = XXEMUL_MODE_PPC32_VLE;
#endif
    e->cpu_id = cpu;
    e->decode_mode = cpu_modes[i].decode_mode;
    if (cdisasm_cpu_decode_flag_mask(cpu, e->decode_mode, &available) != CDISASM_STATUS_OK) return 0;
    switch (e->arch) {
#if XXEMUL_ENABLE_X86
        case XXEMUL_ARCH_X86:
            e->decode_flags = available;
            break;
#endif
#if XXEMUL_ENABLE_MIPS
        case XXEMUL_ARCH_MIPS:
            if (cpu == CDISASM_MIPS_CPU_ANY)
                e->decode_flags.bitmap[0] = e->decode_mode == 64 ? CDISASM_MIPS_DECODE_FLAG_ISA_64R2 : CDISASM_MIPS_DECODE_FLAG_ISA_32R2;
            if (e->mode == XXEMUL_MODE_MIPS32_BE || e->mode == XXEMUL_MODE_MIPS64_BE)
                e->decode_flags.bitmap[0] |= CDISASM_MIPS_DECODE_FLAG_BIG_ENDIAN;
            break;
#endif
#if XXEMUL_ENABLE_PPC
        case XXEMUL_ARCH_PPC:
            if (e->mode == XXEMUL_MODE_PPC32_LE || e->mode == XXEMUL_MODE_PPC64_LE) {
                if (ppc_vle_default(cpu)) return 0;
                e->decode_flags.bitmap[0] = CDISASM_PPC_DECODE_LITTLE_ENDIAN;
            } else if (ppc_vle_default(cpu) || e->mode == XXEMUL_MODE_PPC32_VLE) {
                if (!(available.bitmap[0] & CDISASM_PPC_DECODE_VLE)) return 0;
                e->decode_flags.bitmap[0] = CDISASM_PPC_DECODE_VLE;
            }
            break;
#endif
    }
    e->decode_flags.bitmap[0] |= available.bitmap[0] & retro_undocumented_mask(e->arch);
    return 1;
}

uint32_t xxemul_get_cpu(const xxemul *e)
{
    return e ? e->cpu_id : CDISASM_CPU_UNKNOWN;
}

/* Selectable CPU models per family, most historically relevant first. The ids
 * are cdisasm CPU ids (CDISASM_CPU_*); names are curated for display. Only the
 * families the emulator frontends expose need an entry here; others fall back
 * to the single default CPU so every emulator still gets a CPU choice. */
#if XXEMUL_ENABLE_X86
static const xxemul_cpu_info xxemul_cpu_catalog_x86[] = {
    {CDISASM_CPU_8086, "Intel 8086/8088"},
    {CDISASM_CPU_80186, "Intel 80186"},
    {CDISASM_CPU_80286, "Intel 80286"},
    {CDISASM_CPU_80386, "Intel 80386"},
    {CDISASM_CPU_80486, "Intel 80486"},
    {CDISASM_CPU_PENTIUM, "Intel Pentium"},
    {CDISASM_CPU_PENTIUM_MMX, "Intel Pentium MMX"},
    {CDISASM_CPU_PENTIUM_PRO, "Intel Pentium Pro"},
    {CDISASM_CPU_PENTIUM_II, "Intel Pentium II"},
    {CDISASM_CPU_PENTIUM_III, "Intel Pentium III"},
    {CDISASM_CPU_PENTIUM_4, "Intel Pentium 4"},
    {CDISASM_CPU_X86, "Generic x86 (all opcodes)"},
};
#endif
#if XXEMUL_ENABLE_Z80
static const xxemul_cpu_info xxemul_cpu_catalog_z80[] = {
    {CDISASM_Z80_CPU_Z80, "Zilog Z80"},
    {CDISASM_Z80_CPU_8080, "Intel 8080"},
    {CDISASM_Z80_CPU_8085, "Intel 8085"},
};
#endif

/* Curated table for a family, or NULL if the family is uncurated (no recursion). */
static const xxemul_cpu_info *xxemul_cpu_table(xxemul_arch arch, size_t *count)
{
    *count = 0u;
    switch (arch) {
#if XXEMUL_ENABLE_X86
        case XXEMUL_ARCH_X86:
            *count = sizeof(xxemul_cpu_catalog_x86) / sizeof(xxemul_cpu_catalog_x86[0]);
            return xxemul_cpu_catalog_x86;
#endif
#if XXEMUL_ENABLE_Z80
        case XXEMUL_ARCH_Z80:
            *count = sizeof(xxemul_cpu_catalog_z80) / sizeof(xxemul_cpu_catalog_z80[0]);
            return xxemul_cpu_catalog_z80;
#endif
        default:
            (void)arch;
            return NULL;
    }
}

size_t xxemul_cpu_catalog(xxemul_arch arch, const xxemul_cpu_info **list)
{
    size_t count = 0u;
    const xxemul_cpu_info *table = xxemul_cpu_table(arch, &count);
    static xxemul_cpu_info fallback; /* one-entry default for uncurated families */
    if (table == NULL) {
        cdisasm_cpu_id def = xxemul_default_cpu(arch);
        if (!def) {
            if (list) *list = NULL;
            return 0u;
        }
        fallback.cpu_id = def;
        fallback.name = "Default CPU";
        table = &fallback;
        count = 1u;
    }
    if (list) *list = table;
    return count;
}

const char *xxemul_cpu_name(uint32_t cpu_id)
{
    size_t i, count;
    const xxemul_cpu_info *table = xxemul_cpu_table(xxemul_cpu_arch(cpu_id), &count);
    for (i = 0; i < count; ++i)
        if (table[i].cpu_id == cpu_id) return table[i].name;
    return NULL;
}

xxemul_status xxemul_set_cpu(xxemul *e, uint32_t cpu_id)
{
    cdisasm_cpu_id old_cpu;
    xxemul_mode old_mode;
    uint32_t old_decode_mode;
    cdisasm_decode_flags old_flags;
    if (!e || !cpu_id) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if ((cdisasm_cpu_id)cpu_id == e->cpu_id) return XXEMUL_STATUS_OK;
    old_cpu = e->cpu_id;
    old_mode = e->mode;
    old_decode_mode = e->decode_mode;
    old_flags = e->decode_flags;
    if (!xxemul_cpu_configure(e, (cdisasm_cpu_id)cpu_id)) {
        e->cpu_id = old_cpu;
        e->mode = old_mode;
        e->decode_mode = old_decode_mode;
        e->decode_flags = old_flags;
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    }
    /* Decoded instructions are cached per model; it is rebuilt on demand. */
    xx_mem_free(e->x86_decode_cache);
    e->x86_decode_cache = NULL;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_ia64_state(const xxemul *e, xxemul_ia64_state *state)
{
#if XXEMUL_ENABLE_IA64
    if (!e || !state || e->arch != XXEMUL_ARCH_IA64) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->ia64;
    return XXEMUL_STATUS_OK;
#else
    (void)e; (void)state; return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_set_ia64_state(xxemul *e, const xxemul_ia64_state *state)
{
#if XXEMUL_ENABLE_IA64
    if (!e || !state || e->arch != XXEMUL_ARCH_IA64 || (state->ip & 15u) > 2u || state->gr[0] || !(state->predicates & 1u) ||
        state->rse_sof > 96u || state->rse_sol > state->rse_sof || state->rse_base > 96u - state->rse_sof)
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->ia64 = *state; e->halted = 0;
    return XXEMUL_STATUS_OK;
#else
    (void)e; (void)state; return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_set_undocumented_opcodes(xxemul *e, int enabled)
{
    uint64_t mask;
    if (!e) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (e->arch == XXEMUL_ARCH_X86) {
        xxemul_status status = xxemul_set_x86_undocumented_opcodes(e, enabled);
        return status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION ? XXEMUL_STATUS_OK : status;
    }
    mask = retro_undocumented_mask(e->arch);
    if (!mask) return XXEMUL_STATUS_OK;
    if (enabled) {
        cdisasm_decode_flags available;
        if (cdisasm_cpu_decode_flag_mask(e->cpu_id, e->decode_mode, &available) != CDISASM_STATUS_OK)
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        e->decode_flags.bitmap[0] |= available.bitmap[0] & mask;
    } else {
        e->decode_flags.bitmap[0] &= ~mask;
    }
    return XXEMUL_STATUS_OK;
}

size_t xxemul_fetch_bytes(xxemul *e, uint64_t pc, uint8_t *buffer, size_t limit)
{
    size_t available;
    if (pc < e->region_address || pc - e->region_address >= e->region_size) return 0;
    available = e->region_size - (size_t)(pc - e->region_address);
    if (limit > available) limit = available;
    return xxemul_read_memory(e, pc, buffer, limit) == XXEMUL_STATUS_OK ? limit : 0;
}

xxemul_status xxemul_get_ppc_state(const xxemul *e, xxemul_ppc_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_PPC) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->ppc;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_ppc_state(xxemul *e, const xxemul_ppc_state *state)
{
#if XXEMUL_ENABLE_PPC
    if (!e || !state || e->arch != XXEMUL_ARCH_PPC) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if ((state->pc & ((e->decode_flags.bitmap[0] & CDISASM_PPC_DECODE_VLE) ? 1u : 3u)) || (e->decode_mode == 32 && state->pc > UINT32_MAX))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->ppc = *state;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
#else
    (void)e;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_get_spu_state(const xxemul *e, xxemul_spu_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_SPU) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->spu;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_spu_state(xxemul *e, const xxemul_spu_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_SPU) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (state->pc > UINT32_C(0x3fffc) || (state->pc & 3u))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->spu = *state;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_get_mos65xx_state(const xxemul *e, xxemul_mos65xx_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_MOS65XX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->mos65xx;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_mos65xx_state(xxemul *e, const xxemul_mos65xx_state *state)
{
#if XXEMUL_ENABLE_MOS65XX
    if (!e || !state || e->arch != XXEMUL_ARCH_MOS65XX) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (state->pc > (e->decode_mode == 24 ? UINT32_C(0xffffff) : UINT16_MAX))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->mos65xx = *state;
    xxemul_mos65xx_normalize_state(e, &e->mos65xx);
    e->halted = 0;
    return XXEMUL_STATUS_OK;
#else
    (void)e;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_get_z80_state(const xxemul *e, xxemul_z80_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_Z80) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->z80;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_z80_state(xxemul *e, const xxemul_z80_state *state)
{
#if XXEMUL_ENABLE_Z80
    if (!e || !state || e->arch != XXEMUL_ARCH_Z80) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (state->pc > UINT32_C(0xffffff) || (e->decode_mode == 16 && (state->pc >> 16) != ((e->cpu_id == CDISASM_Z80_CPU_EZ80 || e->cpu_id == CDISASM_Z80_CPU_EZ80_ADL) ? state->mbase : 0u)))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->z80 = *state;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
#else
    (void)e;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
#endif
}

xxemul_status xxemul_get_m680x_state(const xxemul *e, xxemul_m680x_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_M680X) return XXEMUL_STATUS_INVALID_ARGUMENT;
    *state = e->m680x;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_set_m680x_state(xxemul *e, const xxemul_m680x_state *state)
{
    if (!e || !state || e->arch != XXEMUL_ARCH_M680X) return XXEMUL_STATUS_INVALID_ARGUMENT;
    e->m680x = *state;
    e->halted = 0;
    return XXEMUL_STATUS_OK;
}

#if !XXEMUL_ENABLE_M68K
xxemul_status xxemul_get_m68k_state(const xxemul *e, xxemul_m68k_state *state)
{
    (void)e;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_set_m68k_state(xxemul *e, const xxemul_m68k_state *state)
{
    (void)e;
    (void)state;
    return XXEMUL_STATUS_INVALID_ARGUMENT;
}
#endif

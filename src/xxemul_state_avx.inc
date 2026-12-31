/* Copyright (c) 2026 hors<horsicq@gmail.com> */

static void xxemul_state_avx_core(xxemul *target, const void *source, size_t stored)
{
    size_t offsets[1u + XXEMUL_DPMI_TRANSITIONS];
    offsets[0] = offsetof(xxemul, x86) + offsetof(xxemul_x86_state, ymm_hi);
    for (size_t i = 0; i < XXEMUL_DPMI_TRANSITIONS; ++i)
        offsets[1u + i] = offsetof(xxemul, dos_dpmi_transitions) + i * sizeof(xxemul_dpmi_transition) +
                           offsetof(xxemul_dpmi_transition, state) + offsetof(xxemul_x86_state, ymm_hi);
    xxemul_state_avx_expand(target, XXEMUL_STATE_CORE_SIZE, source, stored, offsets, 1u + XXEMUL_DPMI_TRANSITIONS);
}

/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 *
 * DOS x87 instructions share the stack and flags helpers used by the step
 * path. Leave memory faults and unmasked exceptions to that path. */

case XXEMUL_FAST_WAIT:
    if (emulator->dos_no_8087 || xxemul_x87_pending_exception(emulator)) goto stopped;
    goto finished;
case XXEMUL_FAST_SAHF:
    XXEMUL_FAST_FLAGS_NOW();
    xxemul_x86_sahf(emulator);
    goto finished;
case XXEMUL_FAST_FSTSW:
    if (emulator->dos_no_8087 || (fast->immediate && xxemul_x87_pending_exception(emulator))) goto stopped;
    result = xxemul_x87_status_word(emulator);
    break;
case XXEMUL_FAST_FXCH:
    if (emulator->dos_no_8087 || (emulator->x87_control & 0x003fu) != 0x003fu ||
        xxemul_x87_tag(emulator, emulator->x87_top) >= 2u ||
        xxemul_x87_tag(emulator, (emulator->x87_top + (unsigned)fast->immediate) & 7u) >= 2u) goto stopped;
    xxemul_x87_exchange(emulator, (unsigned)fast->immediate);
    goto finished;
case XXEMUL_FAST_FCOMPP:
    if (emulator->dos_no_8087 || (emulator->x87_control & 0x003fu) != 0x003fu) goto stopped;
    (void)xxemul_x87_compare_registers(emulator, 1u, 1, 2u, NULL);
    goto finished;
case XXEMUL_FAST_FLD_QWORD:
case XXEMUL_FAST_FILD_DWORD: {
    const uint64_t offset = xxemul_x86_quick_address(gpr, fast) & xxemul_mask_for_size(fast->address_size);
    uint8_t *source;

    if (emulator->dos_no_8087 || emulator->x86_segmented) goto stopped;
    source = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, offset, fast->size, 0);
    if (source == NULL) goto stopped;
    if (!xxemul_x87_load_finite(emulator, xxemul_x86_fast_load(source, fast->size), fast->size,
                                fast->kind == XXEMUL_FAST_FILD_DWORD)) goto stopped;
    goto finished;
}

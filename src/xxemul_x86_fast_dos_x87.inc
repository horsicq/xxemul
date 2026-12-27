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
    if (emulator->dos_no_8087) goto stopped;
    result = xxemul_x87_status_word(emulator);
    break;
case XXEMUL_FAST_FXCH:
    if (emulator->dos_no_8087) goto stopped;
    xxemul_x87_exchange(emulator, (unsigned)fast->immediate);
    goto finished;
case XXEMUL_FAST_FCOMPP:
    if (emulator->dos_no_8087 || (emulator->x87_control & 0x003fu) != 0x003fu) goto stopped;
    (void)xxemul_x87_compare_registers(emulator, 1u, 1, 2u);
    goto finished;
case XXEMUL_FAST_FLD_QWORD:
case XXEMUL_FAST_FILD_DWORD: {
    const unsigned slot = (emulator->x87_top + 7u) & 7u;
    const uint64_t offset = xxemul_x86_quick_address(gpr, fast) & xxemul_mask_for_size(fast->address_size);
    uint8_t *source;
    uint64_t bits;

    /* Check both stack representations before preparing the numeric cache.
     * The old cache can still be live when all the raw tags are empty. */
    if (emulator->dos_no_8087 || emulator->x86_segmented || emulator->x87_depth >= 8u ||
        ((emulator->x87_tags >> (slot * 2u)) & 3u) != 3u) goto stopped;
    source = xxemul_x86_fast_dos_data(emulator, &view, fast->segment, offset, fast->size, 0);
    if (source == NULL) goto stopped;
    bits = xxemul_x86_fast_load(source, fast->size);
    if (xxemul_x87_prepare_numeric(emulator) != XXEMUL_STATUS_OK) goto stopped;
    if (fast->kind == XXEMUL_FAST_FILD_DWORD) {
        (void)xxemul_x87_push_int(emulator, bits, 4u);
    } else {
        double value;
        memcpy(&value, &bits, sizeof(value));
        (void)xxemul_x87_push(emulator, value);
    }
    xxemul_x87_commit_numeric(emulator);
    goto finished;
}

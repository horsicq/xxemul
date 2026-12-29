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
case XXEMUL_FAST_FCOMPP:
case XXEMUL_FAST_FLD_QWORD:
case XXEMUL_FAST_FILD_DWORD:
case XXEMUL_FAST_DOS_FISTP:
    if (!xxemul_x86_fast_dos_x87(emulator, &view, fast, ip, &data)) goto stopped;
    if (data != NULL && xxemul_x86_block_holds(block, block_code, data)) {
        queued = last;
        block_code = NULL;
    }
    goto finished;

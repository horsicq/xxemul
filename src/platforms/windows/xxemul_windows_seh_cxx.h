/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_WINDOWS_SEH_CXX_H
#define XXEMUL_WINDOWS_SEH_CXX_H

#include <stdint.h>

/* Internal asynchronous x86 MSVC C++ frame-handler state (the personality a
 * dynamic CRT exports as __CxxFrameHandler / __CxxFrameHandler3). */
typedef struct win_seh_cxx_state {
    uint64_t registration, frame_pointer, unwind_map;
    uint64_t object, throw_info, catch_handler, continuation, saved_sp;
    int32_t max_state, target_state, try_high;
    unsigned visited;
    uint8_t active, transferring, catching, is_cxx;
} win_seh_cxx_state;

#define WIN_SEH_CALL_CXX_COPY 19u
#define WIN_SEH_CALL_CXX_ACTION 20u
#define WIN_SEH_CALL_CXX_CATCH 21u
#define WIN_SEH_CALL_CXX_DESTROY 22u

#endif

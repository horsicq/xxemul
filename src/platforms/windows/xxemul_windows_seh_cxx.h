/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#ifndef XXEMUL_WINDOWS_SEH_CXX_H
#define XXEMUL_WINDOWS_SEH_CXX_H

#include <stdint.h>

/* Internal asynchronous MSVC C++ frame-handler state (the personality a
 * dynamic CRT exports as __CxxFrameHandler / __CxxFrameHandler3). */
typedef struct win_seh_cxx_state {
    uint64_t registration, frame_pointer, unwind_map;
    uint64_t object, throw_info, catch_handler, continuation, saved_sp;
    uint64_t pointer_block, pointer_output;
    int32_t max_state, target_state, try_high, catch_high;
    /* x64 only: image bases of the function and of the throw information, and
     * the state reached so far. */
    uint64_t image_base, throw_base;
    int32_t level;
    unsigned visited;
    uint8_t active, transferring, catching, is_cxx, wide;
    uint8_t compressed, continuation_count;
    uint64_t continuations[2];
} win_seh_cxx_state;

#define WIN_SEH_CALL_CXX_COPY 19u
#define WIN_SEH_CALL_CXX_ACTION 20u
#define WIN_SEH_CALL_CXX_CATCH 21u
#define WIN_SEH_CALL_CXX_DESTROY 22u
#define WIN_SEH_CALL_CXX_DROP 23u /* destroy the object of a catch block that another exception left */
#define WIN_SEH_CALL_CXX_PTR_COPY 24u
#define WIN_SEH_CALL_CXX_PTR_DESTROY 25u
#define WIN_SEH_CALL_CXX_PTR_RAISE 26u
#define WIN_SEH_CALL_CXX_TRANSLATE 27u
#define WIN_SEH_CALL_CXX_TRANSLATE_DROP 28u

enum {
    WIN_CXX_OUT_OF_RANGE, WIN_CXX_BAD_ALLOC, WIN_CXX_BAD_EXCEPTION, WIN_CXX_BAD_CAST, WIN_CXX_BAD_FUNCTION_CALL,
    WIN_CXX_INVALID_ARGUMENT, WIN_CXX_LENGTH_ERROR, WIN_CXX_RUNTIME_ERROR, WIN_CXX_OVERFLOW_ERROR,
    WIN_CXX_REGEX_ERROR, WIN_CXX_BAD_TYPEID, WIN_CXX_IO_FAILURE, WIN_CXX_STANDARD_TYPES
};

#endif

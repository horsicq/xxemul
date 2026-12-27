/* Copyright (c) 2026 hors<horsicq@gmail.com> */
/* qsort() with a guest comparison function, resumed after each comparison.
 *
 * A quicksort that takes the median of the first, middle and last element and
 * sorts ranges of up to eight by moving the largest to the end. A program can
 * see the order of the calls and of equal elements, so both are those of the
 * Windows C library (compared with ucrtbase.dll on random arrays). */
enum {
    WIN_QSORT_RANGE,      /* begin the range low..high */
    WIN_QSORT_LARGEST,    /* up was compared with the largest so far (middle) */
    WIN_QSORT_MEDIAN1,    /* first with middle */
    WIN_QSORT_MEDIAN2,    /* first with last */
    WIN_QSORT_MEDIAN3,    /* middle with last */
    WIN_QSORT_UP_LEFT,    /* up with middle, up is left of it */
    WIN_QSORT_UP_RIGHT,   /* up with middle, up is right of it */
    WIN_QSORT_DOWN,       /* down with middle */
    WIN_QSORT_EQUAL_LEFT, /* skipping elements equal to middle, right of it */
    WIN_QSORT_EQUAL_RIGHT /* the same, left of it */
};

/* The two elements to compare next, in *left and *right; 0: sorted; -1: fault. */
static int win_qsort_next(xxemul_windows *process, win_qsort_frame *f, int32_t order, int64_t *left, int64_t *right)
{
#define WIN_QSORT_COMPARE(next_phase, a, b) \
    do {                                    \
        f->phase = (next_phase);            \
        *left = (a);                        \
        *right = (b);                       \
        return 1;                           \
    } while (0)
#define WIN_QSORT_SWAP(a, b)                                                                                      \
    do {                                                                                                          \
        if (win_qsort_swap(process, f, (uint64_t)(a), (uint64_t)(b)) != XXEMUL_STATUS_OK) return -1;              \
    } while (0)
    switch (f->phase) {
        case WIN_QSORT_LARGEST:
            if (order > 0) f->middle = f->up;
            if (++f->up <= f->high) WIN_QSORT_COMPARE(WIN_QSORT_LARGEST, f->up, f->middle);
            WIN_QSORT_SWAP(f->middle, f->high);
            --f->high;
            goto range;
        case WIN_QSORT_MEDIAN1:
            if (order > 0) WIN_QSORT_SWAP(f->low, f->middle);
            WIN_QSORT_COMPARE(WIN_QSORT_MEDIAN2, f->low, f->high);
        case WIN_QSORT_MEDIAN2:
            if (order > 0) WIN_QSORT_SWAP(f->low, f->high);
            WIN_QSORT_COMPARE(WIN_QSORT_MEDIAN3, f->middle, f->high);
        case WIN_QSORT_MEDIAN3:
            if (order > 0) WIN_QSORT_SWAP(f->middle, f->high);
            f->up = f->low;
            f->down = f->high;
            goto partition;
        case WIN_QSORT_UP_LEFT:
            if (order <= 0 && ++f->up < f->middle) WIN_QSORT_COMPARE(WIN_QSORT_UP_LEFT, f->up, f->middle);
            goto up_right;
        case WIN_QSORT_UP_RIGHT:
            if (order <= 0 && ++f->up <= f->high) WIN_QSORT_COMPARE(WIN_QSORT_UP_RIGHT, f->up, f->middle);
            goto down;
        case WIN_QSORT_DOWN:
            if (order > 0) goto down;
            goto exchange;
        case WIN_QSORT_EQUAL_LEFT:
            if (order == 0 && --f->down > f->middle) WIN_QSORT_COMPARE(WIN_QSORT_EQUAL_LEFT, f->down, f->middle);
            goto equal_right;
        case WIN_QSORT_EQUAL_RIGHT:
            if (order == 0 && --f->down > f->low) WIN_QSORT_COMPARE(WIN_QSORT_EQUAL_RIGHT, f->down, f->middle);
            goto split;
        default: goto range;
    }
partition:
    if (f->middle > f->up && ++f->up < f->middle) WIN_QSORT_COMPARE(WIN_QSORT_UP_LEFT, f->up, f->middle);
up_right:
    if (f->middle <= f->up && ++f->up <= f->high) WIN_QSORT_COMPARE(WIN_QSORT_UP_RIGHT, f->up, f->middle);
down:
    if (--f->down > f->middle) WIN_QSORT_COMPARE(WIN_QSORT_DOWN, f->down, f->middle);
exchange:
    if (f->down >= f->up) {
        WIN_QSORT_SWAP(f->up, f->down);
        if (f->middle == f->down) f->middle = f->up;
        goto partition;
    }
    ++f->down;
    if (f->middle < f->down && --f->down > f->middle) WIN_QSORT_COMPARE(WIN_QSORT_EQUAL_LEFT, f->down, f->middle);
equal_right:
    if (f->middle >= f->down && --f->down > f->low) WIN_QSORT_COMPARE(WIN_QSORT_EQUAL_RIGHT, f->down, f->middle);
split:
    {
        int left_part = f->low < f->down, right_part = f->up < f->high;
        int right_first = f->down - f->low >= f->high - f->up;
        if (left_part && right_part) {
            if (f->pending >= WIN_QSORT_PENDING) return -1;
            f->pending_low[f->pending] = (uint32_t)(right_first ? f->low : f->up);
            f->pending_high[f->pending++] = (uint32_t)(right_first ? f->down : f->high);
        } else if (left_part) {
            right_first = 0;
        } else if (right_part) {
            right_first = 1;
        } else {
            f->high = f->low; /* nothing left here */
            goto range;
        }
        if (right_first) f->low = f->up;
        else f->high = f->down;
    }
range:
    while (f->high <= f->low) {
        if (f->pending == 0u) return 0;
        f->low = f->pending_low[--f->pending];
        f->high = f->pending_high[f->pending];
    }
    if (f->high - f->low < 8) {
        f->middle = f->low;
        f->up = f->low + 1;
        WIN_QSORT_COMPARE(WIN_QSORT_LARGEST, f->up, f->middle);
    }
    f->middle = f->low + (f->high - f->low + 1) / 2;
    WIN_QSORT_COMPARE(WIN_QSORT_MEDIAN1, f->low, f->middle);
#undef WIN_QSORT_COMPARE
#undef WIN_QSORT_SWAP
}

static xxemul_status win_qsort_continue(xxemul_windows *process, uint64_t current_ip, xxemul_step_info *info)
{
    win_qsort_frame *frame;
    int64_t left = 0, right = 0;
    uint64_t next_ip;
    int more;
    if (process->qsort_depth == 0u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    frame = &process->qsort_frames[process->qsort_depth - 1u];
    more = win_qsort_next(process, frame, (int32_t)process->emulator->x86.gpr[XXEMUL_X86_RAX], &left, &right);
    if (more < 0) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (more) {
        xxemul_status status = win_qsort_compare(process, frame, (uint64_t)left, (uint64_t)right);
        if (status != XXEMUL_STATUS_OK) return status;
        next_ip = frame->comparator;
    } else {
        next_ip = frame->return_address;
        process->emulator->x86.ip = next_ip;
        process->emulator->x86.gpr[XXEMUL_X86_RSP] = frame->call_sp + win_word_size(process->emulator);
        process->emulator->x86.gpr[XXEMUL_X86_RAX] = 0u;
        --process->qsort_depth;
    }
    if (info != NULL) {
        info->address = current_ip;
        info->next_address = next_ip;
        info->size = 1u;
        info->instruction_id = 0u;
    }
    return XXEMUL_STATUS_OK;
}

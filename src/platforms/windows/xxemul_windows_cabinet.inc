/* SPDX-License-Identifier: MIT */
#include "xxfclib/formats/archive/cab/xx_cab.h"

enum {
    WIN_FDI_CONTEXTS = 64, WIN_FDI_CHUNK = 32768, WIN_FDI_BUFFER_LIMIT = 128 * 1024 * 1024,
    WIN_FDI_HEADER = 36, WIN_FDI_NAME = 2048, WIN_FDI_WORK = WIN_FDI_CHUNK + 2 * WIN_FDI_NAME + 72
};

enum {
    WIN_FDI_ALLOC, WIN_FDI_FREE, WIN_FDI_OPEN, WIN_FDI_READ, WIN_FDI_WRITE, WIN_FDI_CLOSE,
    WIN_FDI_SEEK, WIN_FDI_CALLBACKS
};

enum {
    WIN_FDI_OK = 0, WIN_FDI_NOT_FOUND = 1, WIN_FDI_NOT_CABINET = 2, WIN_FDI_BAD_VERSION = 3,
    WIN_FDI_CORRUPT = 4, WIN_FDI_ALLOC_FAIL = 5,
    WIN_FDI_TARGET_FILE = 8, WIN_FDI_WRONG_CABINET = 9, WIN_FDI_ABORT = 11
};

enum win_fdi_phase {
    WIN_FDI_CREATE, WIN_FDI_DESTROY, WIN_FDI_INSPECT, WIN_FDI_COPY_OPEN, WIN_FDI_COPY_HEADER,
    WIN_FDI_COPY_READ, WIN_FDI_COPY_CLOSE, WIN_FDI_CABINET_INFO, WIN_FDI_COPY_NOTIFY,
    WIN_FDI_FILE_WRITE, WIN_FDI_FILE_CLOSE, WIN_FDI_ERROR_CLOSE
};

typedef struct win_fdi_context {
    uint64_t handle, erf, callback[WIN_FDI_CALLBACKS];
    uint8_t busy;
} win_fdi_context;

typedef struct win_fdi_frame {
    struct win_fdi_frame *next;
    win_fdi_context *context;
    xxemul_x86_state caller;
    uint64_t caller_ip, callback_sp, work, argument, input, output, notify, user;
    uint32_t thread, mxcsr;
    uint16_t control;
    enum win_fdi_phase phase;
    uint8_t *cabinet, *file;
    size_t cabinet_size, cabinet_read, file_size, file_written, record, record_offset, next_offset, pending;
    uint16_t file_count, set_id, cabinet_index, folder, date, time, attributes;
    uint8_t input_owned, output_owned, error;
} win_fdi_frame;

struct win_fdi_state {
    win_fdi_context contexts[WIN_FDI_CONTEXTS];
    win_fdi_frame *frames;
};

_Static_assert(WIN_APARTMENT_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_FDI_RETURN_OFFSET &&
                   WIN_FDI_RETURN_OFFSET + WIN_THUNK_STRIDE <= WIN_CBT_RETURN_OFFSET &&
                   WIN_FDI_RETURN_OFFSET != WIN_SETUP_QUEUE_RETURN_OFFSET &&
                   (WIN_FDI_RETURN_OFFSET & (WIN_THUNK_STRIDE - 1u)) == 0u,
               "Cabinet callbacks need a dedicated runtime return slot");

static void win_fdi_release_frame(xxemul_windows *process, win_fdi_frame **link)
{
    win_fdi_frame *frame = *link;
    win_allocation *work = frame->work ? win_find_allocation(process, frame->work) : NULL;
    if (work) win_allocation_release(process, work);
    if (frame->context) frame->context->busy = 0u;
    free(frame->file);
    free(frame->cabinet);
    *link = frame->next;
    free(frame);
}

static void win_fdi_destroy(xxemul_windows *process)
{
    if (!process->fdi) return;
    while (process->fdi->frames) win_fdi_release_frame(process, &process->fdi->frames);
    free(process->fdi);
    process->fdi = NULL;
}

static int win_fdi_error(xxemul_windows *process, uint64_t erf, unsigned error)
{
    uint8_t bytes[12] = {0};
    win_put32(bytes, error);
    win_put32(bytes + 8u, error != WIN_FDI_OK);
    return !erf || win_write(process, erf, bytes, sizeof(bytes));
}

static void win_fdi_return(xxemul_windows *process, uint64_t ip, uint64_t result, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = ip;
        info->size = 1u;
    }
    cpu->gpr[XXEMUL_X86_RAX] = result;
    cpu->gpr[XXEMUL_X86_RSP] += win_word_size(process->emulator);
    cpu->ip = ip;
}

static xxemul_status win_fdi_finish(xxemul_windows *process, win_fdi_frame **link, uint64_t result,
                                   unsigned error, xxemul_step_info *info)
{
    win_fdi_frame *frame = *link;
    uint64_t ip = frame->caller_ip;
    if (frame->context && !win_fdi_error(process, frame->context->erf, error)) {
        win_fdi_release_frame(process, link);
        return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (frame->phase == WIN_FDI_DESTROY) memset(frame->context, 0, sizeof(*frame->context));
    process->emulator->x86 = frame->caller;
    process->emulator->x86_mxcsr = frame->mxcsr;
    process->emulator->x87_control = frame->control;
    win_fdi_release_frame(process, link);
    win_fdi_return(process, ip, result, info);
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_fdi_invoke(xxemul_windows *process, win_fdi_frame *frame, enum win_fdi_phase phase,
                                   uint64_t target, const uint64_t *args, unsigned count, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    uint8_t width = win_word_size(process->emulator);
    uint64_t top = frame->caller.gpr[XXEMUL_X86_RSP];
    if (top < 80u || !target || !xxemul_windows_memory_access(process, target, 1u, 8u, 1))
        return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t sp = (top & ~UINT64_C(15)) - (width == 8u ? 56u : 36u);
    if (!win_store(process, sp, width, process->runtime_base + WIN_FDI_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8};
        for (unsigned i = 0u; i < count; ++i) cpu->gpr[registers[i]] = args[i];
    } else {
        for (unsigned i = 0u; i < count; ++i)
            if (!win_store(process, sp + 4u + 4u * i, width, args[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (info) {
        memset(info, 0, sizeof(*info));
        info->address = cpu->ip;
        info->next_address = target;
        info->size = 1u;
    }
    frame->phase = phase;
    frame->callback_sp = sp;
    cpu->gpr[XXEMUL_X86_RSP] = sp;
    cpu->ip = target;
    return XXEMUL_STATUS_OK;
}

static unsigned win_fdi_header(const uint8_t *header)
{
    if (memcmp(header, "MSCF", 4u) || win_le32(header + 8u) < WIN_FDI_HEADER) return WIN_FDI_NOT_CABINET;
    return header[25] == 1u && header[24] == 3u ? WIN_FDI_OK : WIN_FDI_BAD_VERSION;
}

/* Bound the existing decoder's folder allocations before handing it guest data. */
static int win_fdi_preflight(const uint8_t *cabinet, size_t size)
{
    size_t table = WIN_FDI_HEADER, folder_reserve = 0u, data_reserve = 0u;
    if (win_le16(cabinet + 30u) & 4u) {
        if (size - table < 4u) return 0;
        folder_reserve = cabinet[table + 2u];
        data_reserve = cabinet[table + 3u];
        table += 4u + win_le16(cabinet + table);
    }
    for (unsigned folder = 0u; folder < win_le16(cabinet + 26u); ++folder) {
        if (table > size || size - table < 8u + folder_reserve) return 0;
        size_t block = win_le32(cabinet + table), plain = 0u;
        for (unsigned n = 0u; n < win_le16(cabinet + table + 4u); ++n) {
            if (block > size || size - block < 8u + data_reserve) return 0;
            plain += win_le16(cabinet + block + 6u);
            block += 8u + data_reserve + win_le16(cabinet + block + 4u);
            if (plain > WIN_FDI_BUFFER_LIMIT || block > size) return 0;
        }
        table += 8u + folder_reserve;
    }
    return 1;
}

static xxemul_status win_fdi_fail(xxemul_windows *process, win_fdi_frame **link,
                                 unsigned error, xxemul_step_info *info)
{
    win_fdi_frame *frame = *link;
    frame->error = (uint8_t)error;
    if (frame->input_owned || frame->output_owned) {
        uint64_t handle;
        if (frame->output_owned) {
            handle = frame->output;
            frame->output_owned = 0u;
        } else {
            handle = frame->input;
            frame->input_owned = 0u;
        }
        return win_fdi_invoke(process, frame, WIN_FDI_ERROR_CLOSE, frame->context->callback[WIN_FDI_CLOSE], &handle, 1u, info);
    }
    return win_fdi_finish(process, link, 0u, error, info);
}

static xxemul_status win_fdi_notify(xxemul_windows *process, win_fdi_frame *frame,
                                    enum win_fdi_phase phase, xxemul_step_info *info)
{
    uint8_t width = win_word_size(process->emulator);
    unsigned field = width == 8u ? 8u : 4u, metadata = width == 8u ? 48u : 24u;
    uint64_t data = frame->work + WIN_FDI_CHUNK + 2u * WIN_FDI_NAME;
    uint64_t text = frame->work + WIN_FDI_CHUNK;
    uint64_t path = text + WIN_FDI_NAME;
    uint8_t bytes[64] = {0};
    int cab = phase == WIN_FDI_CABINET_INFO;
    int closing = phase == WIN_FDI_FILE_CLOSE;
    uint64_t args[] = {cab ? 0u : closing ? 3u : 2u, data};
    win_put32(bytes, closing ? !!(frame->attributes & 0x40u) : (uint32_t)frame->file_size);
    if (!win_write(process, data, bytes, width == 8u ? 64u : 40u) ||
        !win_store(process, data + field, width, text) ||
        !win_store(process, data + field * 4u, width, frame->user)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (cab) {
        if (!win_store(process, text, 1u, 0u) || !win_store(process, data + field * 2u, width, text) ||
            !win_store(process, data + field * 3u, width, path)) return XXEMUL_STATUS_ADDRESS_FAULT;
    } else {
        size_t name_length = frame->next_offset - frame->record_offset - 16u;
        if (!win_write(process, text, frame->cabinet + frame->record_offset + 16u, name_length) ||
            !win_store(process, data + metadata, 2u, frame->date) ||
            !win_store(process, data + metadata + 2u, 2u, frame->time) ||
            !win_store(process, data + metadata + 4u, 2u, frame->attributes) ||
            !win_store(process, data + metadata + 10u, 2u, frame->folder)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (!win_store(process, data + field * 5u, width, closing ? frame->output : 0u) ||
        !win_store(process, data + metadata + 6u, 2u, frame->set_id) ||
        !win_store(process, data + metadata + 8u, 2u, frame->cabinet_index)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_fdi_invoke(process, frame, phase, frame->notify, args, 2u, info);
}

static xxemul_status win_fdi_next_file(xxemul_windows *process, win_fdi_frame **link, xxemul_step_info *info)
{
    win_fdi_frame *frame = *link;
    if (frame->record == frame->file_count)
        return win_fdi_invoke(process, frame, WIN_FDI_COPY_CLOSE, frame->context->callback[WIN_FDI_CLOSE], &frame->input, 1u, info);
    frame->record_offset = frame->next_offset;
    if (frame->record_offset > frame->cabinet_size || frame->cabinet_size - frame->record_offset < 17u)
        return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
    const uint8_t *record = frame->cabinet + frame->record_offset;
    size_t available = frame->cabinet_size - frame->record_offset - 16u;
    const uint8_t *end = memchr(record + 16u, 0, available < WIN_FDI_NAME ? available : WIN_FDI_NAME);
    if (!end || end == record + 16u) return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
    frame->file_size = win_le32(record);
    frame->file_written = 0u;
    frame->folder = win_le16(record + 8u);
    frame->date = win_le16(record + 10u);
    frame->time = win_le16(record + 12u);
    frame->attributes = win_le16(record + 14u);
    frame->next_offset = (size_t)(end - frame->cabinet) + 1u;
    if (frame->folder >= win_le16(frame->cabinet + 26u) || frame->file_size > WIN_FDI_BUFFER_LIMIT)
        return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
    return win_fdi_notify(process, frame, WIN_FDI_COPY_NOTIFY, info);
}

static xxemul_status win_fdi_send_data(xxemul_windows *process, win_fdi_frame *frame, xxemul_step_info *info)
{
    size_t remaining = frame->file_size - frame->file_written;
    if (!remaining) {
        frame->output_owned = 0u;
        return win_fdi_notify(process, frame, WIN_FDI_FILE_CLOSE, info);
    }
    frame->pending = remaining < WIN_FDI_CHUNK ? remaining : WIN_FDI_CHUNK;
    uint64_t args[] = {frame->output, frame->work, frame->pending};
    if (!win_write(process, frame->work, frame->file + frame->file_written, frame->pending)) return XXEMUL_STATUS_ADDRESS_FAULT;
    return win_fdi_invoke(process, frame, WIN_FDI_FILE_WRITE, frame->context->callback[WIN_FDI_WRITE], args, 3u, info);
}

static xxemul_status win_fdi_continue(xxemul_windows *process, win_fdi_frame **link, xxemul_step_info *info)
{
    win_fdi_frame *frame = *link;
    uint8_t width = win_word_size(process->emulator);
    uint64_t result = process->emulator->x86.gpr[XXEMUL_X86_RAX];
    uint64_t failure = width == 8u ? UINT64_MAX : UINT32_MAX;
    if (width == 4u) result = (uint32_t)result;
    if (process->emulator->x86.gpr[XXEMUL_X86_RSP] != frame->callback_sp + width) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint64_t args[3];

    switch (frame->phase) {
        case WIN_FDI_CREATE:
            if (result) frame->context->handle = result;
            return win_fdi_finish(process, link, result, result ? WIN_FDI_OK : WIN_FDI_ALLOC_FAIL, info);
        case WIN_FDI_DESTROY:
            return win_fdi_finish(process, link, 1u, WIN_FDI_OK, info);
        case WIN_FDI_INSPECT: case WIN_FDI_COPY_HEADER: {
            uint8_t header[WIN_FDI_HEADER];
            if (result != sizeof(header)) return win_fdi_fail(process, link, WIN_FDI_NOT_CABINET, info);
            if (!win_read(process, frame->work, header, sizeof(header))) return XXEMUL_STATUS_ADDRESS_FAULT;
            unsigned error = win_fdi_header(header);
            if (error) return win_fdi_fail(process, link, error, info);
            uint16_t flags = win_le16(header + 30u);
            if (frame->phase == WIN_FDI_INSPECT) {
                uint8_t output[24] = {0};
                memcpy(output, header + 8u, 4u);
                memcpy(output + 4u, header + 26u, 4u);
                memcpy(output + 8u, header + 32u, 4u);
                win_put32(output + 12u, !!(flags & 4u));
                win_put32(output + 16u, !!(flags & 1u));
                win_put32(output + 20u, !!(flags & 2u));
                if (!win_write(process, frame->argument, output, sizeof(output))) return XXEMUL_STATUS_ADDRESS_FAULT;
                return win_fdi_finish(process, link, 1u, WIN_FDI_OK, info);
            }
            if (flags & 3u) return win_fdi_fail(process, link, WIN_FDI_WRONG_CABINET, info);
            frame->cabinet_size = win_le32(header + 8u);
            frame->next_offset = win_le32(header + 16u);
            frame->file_count = win_le16(header + 28u);
            frame->set_id = win_le16(header + 32u);
            frame->cabinet_index = win_le16(header + 34u);
            if (frame->cabinet_size > WIN_FDI_BUFFER_LIMIT || frame->next_offset < WIN_FDI_HEADER ||
                frame->next_offset > frame->cabinet_size) return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
            frame->cabinet = malloc(frame->cabinet_size);
            if (!frame->cabinet) return win_fdi_fail(process, link, WIN_FDI_ALLOC_FAIL, info);
            memcpy(frame->cabinet, header, sizeof(header));
            frame->cabinet_read = sizeof(header);
            break;
        }
        case WIN_FDI_COPY_OPEN:
            if (result == failure) return win_fdi_fail(process, link, WIN_FDI_NOT_FOUND, info);
            frame->input = result;
            frame->input_owned = 1u;
            args[0] = result;
            args[1] = frame->work;
            args[2] = WIN_FDI_HEADER;
            return win_fdi_invoke(process, frame, WIN_FDI_COPY_HEADER, frame->context->callback[WIN_FDI_READ], args, 3u, info);
        case WIN_FDI_COPY_READ:
            if (!result || result > frame->pending) return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
            if (!win_read(process, frame->work, frame->cabinet + frame->cabinet_read, (size_t)result)) return XXEMUL_STATUS_ADDRESS_FAULT;
            frame->cabinet_read += (size_t)result;
            break;
        case WIN_FDI_COPY_CLOSE:
            frame->input_owned = 0u;
            return win_fdi_finish(process, link, 1u, WIN_FDI_OK, info);
        case WIN_FDI_CABINET_INFO:
            if (result == failure) return win_fdi_fail(process, link, WIN_FDI_ABORT, info);
            return win_fdi_next_file(process, link, info);
        case WIN_FDI_COPY_NOTIFY: {
            if (result == failure) return win_fdi_fail(process, link, WIN_FDI_ABORT, info);
            if (!result) {
                ++frame->record;
                return win_fdi_next_file(process, link, info);
            }
            frame->output = result;
            frame->output_owned = 1u;
            size_t length = frame->file_size ? frame->file_size : 1u;
            frame->file = malloc(length);
            if (!frame->file) return win_fdi_fail(process, link, WIN_FDI_ALLOC_FAIL, info);
            xx_io_device *cabinet = xx_io_mem_open_ro(frame->cabinet, frame->cabinet_size);
            xx_io_device *file = xx_io_mem_open(frame->file, length);
            bool decoded = cabinet && file && xx_cab_unpack_file_to_device(cabinet, 0, frame->record, file, NULL, 0u);
            if (cabinet) xx_io_close(cabinet);
            if (file) xx_io_close(file);
            if (!decoded) return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
            return win_fdi_send_data(process, frame, info);
        }
        case WIN_FDI_FILE_WRITE:
            if (result != frame->pending) return win_fdi_fail(process, link, WIN_FDI_TARGET_FILE, info);
            frame->file_written += (size_t)result;
            return win_fdi_send_data(process, frame, info);
        case WIN_FDI_FILE_CLOSE:
            if (!result || result == failure) return win_fdi_fail(process, link, WIN_FDI_ABORT, info);
            free(frame->file);
            frame->file = NULL;
            ++frame->record;
            return win_fdi_next_file(process, link, info);
        case WIN_FDI_ERROR_CLOSE:
            return win_fdi_fail(process, link, frame->error, info);
    }
    if (frame->cabinet_read == frame->cabinet_size) {
        if (!win_fdi_preflight(frame->cabinet, frame->cabinet_size)) return win_fdi_fail(process, link, WIN_FDI_CORRUPT, info);
        /* Keep the input handle live while callbacks open outputs. Some
           clients allocate integer handles and use zero for the first input. */
        return win_fdi_notify(process, frame, WIN_FDI_CABINET_INFO, info);
    }
    const size_t remaining = frame->cabinet_size - frame->cabinet_read;
    frame->pending = remaining < WIN_FDI_CHUNK ? remaining : WIN_FDI_CHUNK;
    args[0] = frame->input;
    args[1] = frame->work;
    args[2] = frame->pending;
    return win_fdi_invoke(process, frame, WIN_FDI_COPY_READ, frame->context->callback[WIN_FDI_READ], args, 3u, info);
}

static int win_fdi_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    int returning = ip == process->runtime_base + WIN_FDI_RETURN_OFFSET;
    if (!process->fdi) {
        if (!returning) return 0;
        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        return 1;
    }
    win_fdi_frame **link = &process->fdi->frames;
    uint32_t thread = process->threads[process->thread_current].id;
    while (*link && (*link)->thread != thread) link = &(*link)->next;
    if (!returning) {
        /* An exception can unwind a guest callback past the enclosing API. */
        while (*link && (*link)->thread == thread &&
               process->emulator->x86.gpr[XXEMUL_X86_RSP] >= (*link)->caller.gpr[XXEMUL_X86_RSP])
            win_fdi_release_frame(process, link);
        return 0;
    }
    if (!*link) *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    else {
        win_fdi_frame *active = *link;
        *status = win_fdi_continue(process, link, info);
        if (*status != XXEMUL_STATUS_OK && *link == active) win_fdi_release_frame(process, link);
    }
    return 1;
}

static int win_fdi_api(xxemul_windows *process, const win_api *api, const uint64_t *arguments, uint64_t ip,
                       xxemul_step_info *info, xxemul_status *status)
{
    if (!win_equal(api->module, "cabinet.dll")) return 0;
    int create = win_equal(api->name, "FDICreate"), destroy = win_equal(api->name, "FDIDestroy"), inspect = win_equal(api->name, "FDIIsCabinet");
    if (!create && !destroy && !inspect && !win_equal(api->name, "FDICopy")) return 0;
    win_fdi_context *context = NULL;
    if (create && !process->fdi) process->fdi = calloc(1u, sizeof(*process->fdi));
    if (process->fdi) for (unsigned i = 0u; i < WIN_FDI_CONTEXTS; ++i) {
        win_fdi_context *candidate = &process->fdi->contexts[i];
        if (!candidate->busy && (create ? !candidate->handle : candidate->handle && candidate->handle == arguments[0])) {
            context = candidate;
            break;
        }
    }
    if (create) {
        for (unsigned i = 0u; i < WIN_FDI_CALLBACKS; ++i) if (!arguments[i]) context = NULL;
        if (!win_fdi_error(process, arguments[8], context ? WIN_FDI_OK : WIN_FDI_ALLOC_FAIL)) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (context) {
            memcpy(context->callback, arguments, sizeof(context->callback));
            context->erf = arguments[8];
        }
    }
    if (!context) {
        win_fdi_return(process, ip, 0u, info);
        *status = XXEMUL_STATUS_OK;
        return 1;
    }
    win_fdi_frame *frame = calloc(1u, sizeof(*frame));
    if (!frame) {
        *status = XXEMUL_STATUS_OUT_OF_MEMORY;
        return 1;
    }
    frame->next = process->fdi->frames;
    process->fdi->frames = frame;
    frame->context = context;
    context->busy = 1u;
    frame->caller = process->emulator->x86;
    frame->caller_ip = ip;
    frame->thread = process->threads[process->thread_current].id;
    frame->mxcsr = process->emulator->x86_mxcsr;
    frame->control = process->emulator->x87_control;
    uint64_t args[3];
    if (create || destroy) {
        args[0] = create ? 16u : context->handle;
        *status = win_fdi_invoke(process, frame, create ? WIN_FDI_CREATE : WIN_FDI_DESTROY,
                                 context->callback[create ? WIN_FDI_ALLOC : WIN_FDI_FREE], args, 1u, info);
    } else if (!(frame->work = win_heap_alloc(process, WIN_FDI_WORK))) {
        *status = win_fdi_finish(process, &process->fdi->frames, 0u, WIN_FDI_ALLOC_FAIL, info);
    } else if (inspect) {
        frame->argument = arguments[2];
        args[0] = arguments[1];
        args[1] = frame->work;
        args[2] = WIN_FDI_HEADER;
        *status = win_fdi_invoke(process, frame, WIN_FDI_INSPECT, context->callback[WIN_FDI_READ], args, 3u, info);
    } else {
        char path[WIN_FDI_NAME * 3u] = {0}, name[WIN_FDI_NAME * 3u], full[WIN_FDI_NAME * 3u];
        frame->notify = arguments[4];
        frame->user = arguments[6];
        if (!frame->notify || arguments[3] || arguments[5] ||
            (arguments[2] && win_guest_path_text(process, arguments[2], path, sizeof(path), 0) != WIN_PATH_OK) ||
            win_guest_path_text(process, arguments[1], name, sizeof(name), 0) != WIN_PATH_OK) {
            *status = win_fdi_finish(process, &process->fdi->frames, 0u, WIN_FDI_NOT_FOUND, info);
            return 1;
        }
        const size_t length = strlen(path);
        const char *separator = length && path[length - 1u] != '\\' && path[length - 1u] != '/' && name[0] != '\\' && name[0] != '/' ? "\\" : "";
        int written = snprintf(full, sizeof(full), "%s%s%s", path, separator, name);
        if (written < 0 || (size_t)written >= sizeof(full) ||
            !win_write_path(process, frame->work + WIN_FDI_CHUNK, full, WIN_FDI_NAME, 0) ||
            !win_write_path(process, frame->work + WIN_FDI_CHUNK + WIN_FDI_NAME, path, WIN_FDI_NAME, 0)) {
            *status = win_fdi_finish(process, &process->fdi->frames, 0u, WIN_FDI_NOT_FOUND, info);
            return 1;
        }
        args[0] = frame->work + WIN_FDI_CHUNK;
        args[1] = 0x8000u; /* _O_BINARY | _O_RDONLY */
        args[2] = 0x180u; /* _S_IREAD | _S_IWRITE */
        *status = win_fdi_invoke(process, frame, WIN_FDI_COPY_OPEN, context->callback[WIN_FDI_OPEN], args, 3u, info);
    }
    if (*status != XXEMUL_STATUS_OK && process->fdi->frames == frame) win_fdi_release_frame(process, &process->fdi->frames);
    return 1;
}

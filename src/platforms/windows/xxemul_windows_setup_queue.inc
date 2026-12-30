/* SPDX-License-Identifier: MIT */

enum {
    WIN_SETUP_QUEUE_LIMIT = 16384, WIN_SETUP_QUEUE_RECURSION = 8,
    WIN_SP_COPY_DELETESOURCE = 0x1, WIN_SP_COPY_REPLACEONLY = 0x2,
    WIN_SP_COPY_NEWER = 0x4, WIN_SP_COPY_NOOVERWRITE = 0x8,
    WIN_SP_COPY_SOURCE_ABSOLUTE = 0x40, WIN_SP_COPY_SOURCEPATH_ABSOLUTE = 0x80,
    WIN_SP_COPY_NOSKIP = 0x400, WIN_SP_COPY_FORCE_NOOVERWRITE = 0x1000,
    WIN_SP_COPY_FORCE_NEWER = 0x2000, WIN_SP_COPY_NEWER_ONLY = 0x10000,
    WIN_SETUP_STARTQUEUE = 1, WIN_SETUP_ENDQUEUE = 2,
    WIN_SETUP_STARTSUBQUEUE = 3, WIN_SETUP_ENDSUBQUEUE = 4,
    WIN_SETUP_STARTCOPY = 11, WIN_SETUP_ENDCOPY = 12, WIN_SETUP_COPYERROR = 13,
    WIN_SETUP_COPY_CONFLICT = 0x20000 | 0x40000, WIN_SETUP_TARGETEXISTS = 0x20000, WIN_SETUP_TARGETNEWER = 0x40000,
    WIN_SETUP_ABORT = 0, WIN_SETUP_DOIT = 1, WIN_SETUP_SKIP = 2, WIN_SETUP_NEWPATH = 4,
    WIN_SPINST_FILES = 0x10
};

typedef struct win_setup_queue_copy {
    char *source, *target;
    uint32_t style;
} win_setup_queue_copy;

struct win_setup_file_queue {
    win_setup_queue_copy *copies;
    size_t count, capacity;
    uint32_t handle;
    int committing;
};

struct win_setup_queue_frame {
    win_setup_queue_frame *outer;
    win_setup_file_queue *queue;
    xxemul_x86_state caller;
    uint64_t callback, context, owner, return_ip, call_sp, new_path;
    uint32_t notification, error, copy_error, mxcsr, conflict;
    uint16_t x87_control;
    uint8_t argument_count, private_queue, retries;
    size_t index;
    char source_override[2048];
};

static void win_setup_queue_truncate(win_setup_file_queue *queue, size_t count)
{
    while (queue->count > count) {
        win_setup_queue_copy *copy = &queue->copies[--queue->count];
        free(copy->source);
        free(copy->target);
    }
}

static void win_setup_queue_release(win_setup_file_queue *queue)
{
    if (!queue) return;
    win_setup_queue_truncate(queue, 0u);
    free(queue->copies);
    free(queue);
}

static void win_setup_queue_pop_frame(win_setup_queue_frame **top)
{
    win_setup_queue_frame *frame = *top;
    *top = frame->outer;
    frame->queue->committing = 0;
    if (frame->private_queue) win_setup_queue_release(frame->queue);
    free(frame);
}

static void win_setup_queue_destroy(xxemul_windows *process)
{
    for (size_t i = 0u; i < WIN_MAX_THREADS; ++i)
        while (process->setup_queue_frames[i]) win_setup_queue_pop_frame(&process->setup_queue_frames[i]);
    for (size_t i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i) win_setup_queue_release(process->setup_queues[i]);
}

static win_setup_file_queue **win_setup_queue_find(xxemul_windows *process, uint64_t handle)
{
    for (size_t i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i)
        if (process->setup_queues[i] && process->setup_queues[i]->handle == handle) return &process->setup_queues[i];
    return NULL;
}

static uint32_t *win_setup_callback_find(xxemul_windows *process, uint64_t handle)
{
    if (handle)
        for (size_t i = 0u; i < WIN_SETUP_QUEUE_HANDLES; ++i)
            if (process->setup_callback_contexts[i] == handle) return &process->setup_callback_contexts[i];
    return NULL;
}

static int win_setup_join_path(char *out, size_t size, const char *parent, const char *child)
{
    size_t length = strlen(parent);
    if (!*child) return win_copy(out, size, parent);
    if (!length) return win_copy(out, size, child);
    const char *separator = parent[length - 1u] == '\\' || parent[length - 1u] == '/' ? "" : "\\";
    int written = snprintf(out, size, "%s%s%s", parent, separator, child);
    return written >= 0 && (size_t)written < size;
}

static int win_setup_absolute_path(const char *path)
{
    return path[0] == '\\' || path[0] == '/' || (path[0] && path[1] == ':');
}

static const char *win_setup_basename(const char *path)
{
    const char *name = path;
    for (const char *at = path; *at; ++at)
        if (*at == '\\' || *at == '/' || *at == ':') name = at + 1u;
    return name;
}

static uint32_t win_setup_queue_add(win_setup_file_queue *queue, const char *root, const char *subdirectory,
                                    const char *filename, const char *target_directory, const char *target_name, uint32_t style)
{
    char directory[2048], source[2048], target[2048];
    if (queue->committing) return 170u;
    if (!*filename || !*target_directory) return 87u;
    if (style & WIN_SP_COPY_SOURCE_ABSOLUTE) {
        if (!win_copy(source, sizeof(source), filename)) return 206u;
    } else {
        if (win_setup_absolute_path(subdirectory)) root = "";
        if (!win_setup_join_path(directory, sizeof(directory), root, subdirectory) ||
            !win_setup_join_path(source, sizeof(source), directory, filename)) return 206u;
    }
    if (!*target_name) target_name = win_setup_basename(filename);
    if (!*target_name || !win_setup_join_path(target, sizeof(target), target_directory, target_name)) return 206u;
    if (queue->count == queue->capacity) {
        if (queue->count >= WIN_SETUP_QUEUE_LIMIT) return 8u;
        size_t capacity = queue->capacity ? queue->capacity * 2u : 8u;
        win_setup_queue_copy *resized = realloc(queue->copies, capacity * sizeof(*resized));
        if (!resized) return 8u;
        queue->copies = resized;
        queue->capacity = capacity;
    }
    char *stored_source = malloc(strlen(source) + 1u), *stored_target = malloc(strlen(target) + 1u);
    if (!stored_source || !stored_target) {
        free(stored_source);
        free(stored_target);
        return 8u;
    }
    strcpy(stored_source, source);
    strcpy(stored_target, target);
    queue->copies[queue->count++] = (win_setup_queue_copy){stored_source, stored_target, style};
    return 0u;
}

static const win_setup_inf_line *win_setup_inf_lookup(const win_setup_inf *inf, const char *section, const char *key)
{
    for (uint32_t i = 0u; i < inf->count; ++i) {
        const win_setup_inf_line *line = &inf->lines[i];
        if (win_equal(line->section, section) && (!key || (line->key && win_equal(line->key, key)))) return line;
    }
    return NULL;
}

#include "xxemul_windows_setup_inf_apply.inc"

static int win_setup_inf_get_field(const win_setup_inf *inf, const win_setup_inf_line *line, uint32_t field, char *out, size_t size)
{
    char raw[4096];
    out[0] = 0;
    return win_setup_inf_field(line, field, raw, sizeof(raw)) && win_setup_inf_expand(inf, raw, out, size);
}

static uint32_t win_setup_destination(const win_setup_inf *inf, const char *section, char *target, size_t size)
{
    const win_setup_inf_line *line = section ? win_setup_inf_lookup(inf, "DestinationDirs", section) : NULL;
    if (!line) line = win_setup_inf_lookup(inf, "DestinationDirs", "DefaultDestDir");
    if (!line) return win_copy(target, size, inf->system_directory) ? 0u : 206u;
    char id[32], subdirectory[2048];
    if (!win_setup_inf_get_field(inf, line, 1u, id, sizeof(id))) return 13u;
    (void)win_setup_inf_get_field(inf, line, 2u, subdirectory, sizeof(subdirectory));
    if (win_equal(id, "-1") || win_equal(id, "65535"))
        return win_setup_absolute_path(subdirectory) && win_copy(target, size, subdirectory) ? 0u : 3u;
    const char *base = win_setup_inf_dirid(inf, id);
    if (!base) return 3u;
    return win_setup_join_path(target, size, base, subdirectory) ? 0u : 206u;
}

static uint32_t win_setup_source(const win_setup_inf *layout, const char *root, const char *name, char *directory, size_t size)
{
    const win_setup_inf_line *line = win_setup_inf_lookup(layout, "SourceDisksFiles", name);
    char disk_id[128] = {0}, disk_dir[2048] = {0}, subdirectory[2048] = {0}, media[2048];
    if (line) {
        (void)win_setup_inf_get_field(layout, line, 1u, disk_id, sizeof(disk_id));
        (void)win_setup_inf_get_field(layout, line, 2u, subdirectory, sizeof(subdirectory));
        line = win_setup_inf_lookup(layout, "SourceDisksNames", disk_id);
        if (line) (void)win_setup_inf_get_field(layout, line, 4u, disk_dir, sizeof(disk_dir));
    }
    if (!win_setup_join_path(media, sizeof(media), root, disk_dir) ||
        !win_setup_join_path(directory, size, media, subdirectory)) return 206u;
    return 0u;
}

static uint32_t win_setup_inf_copy_file(win_setup_file_queue *queue, const win_setup_inf *layout, const char *root,
                                        const char *source, const char *target_dir, const char *target, uint32_t style)
{
    if (style & (WIN_SP_COPY_SOURCE_ABSOLUTE | WIN_SP_COPY_SOURCEPATH_ABSOLUTE))
        return win_setup_queue_add(queue, root, "", source, target_dir, target, style);
    char source_dir[2048];
    uint32_t error = win_setup_source(layout, root, source, source_dir, sizeof(source_dir));
    return error ? error : win_setup_queue_add(queue, source_dir, "", source, target_dir, target, style);
}

static uint32_t win_setup_inf_copy_group(win_setup_file_queue *queue, const win_setup_inf *inf, const win_setup_inf *layout,
                                         const char *root, const char *group, uint32_t style)
{
    char target_dir[2048];
    uint32_t error = win_setup_destination(inf, group[0] == '@' ? NULL : group, target_dir, sizeof(target_dir));
    if (error) return error;
    if (group[0] == '@') return win_setup_inf_copy_file(queue, layout, root, group + 1u, target_dir, group + 1u, style);
    if (!win_setup_inf_lookup(inf, group, NULL)) return 0xe0000101u;
    for (uint32_t i = 0u; i < inf->count; ++i) {
        const win_setup_inf_line *line = &inf->lines[i];
        if (!win_equal(line->section, group)) continue;
        char target[1024], source[1024], raw_flags[32];
        if (!win_setup_inf_get_field(inf, line, 1u, target, sizeof(target)) || !*target) return 13u;
        (void)win_setup_inf_get_field(inf, line, 2u, source, sizeof(source));
        (void)win_setup_inf_get_field(inf, line, 4u, raw_flags, sizeof(raw_flags));
        uint32_t copy_style = style;
        unsigned long flags = strtoul(raw_flags, NULL, 0);
        if (flags & 0x2u) copy_style |= WIN_SP_COPY_NOSKIP;
        if (flags & 0x4u) copy_style &= ~(uint32_t)(WIN_SP_COPY_NEWER | WIN_SP_COPY_NEWER_ONLY | WIN_SP_COPY_FORCE_NEWER);
        else if (flags & 0x40u) copy_style |= WIN_SP_COPY_NEWER_ONLY;
        else if (flags & 0x20u) copy_style |= WIN_SP_COPY_FORCE_NEWER;
        if (flags & 0x10u) copy_style |= WIN_SP_COPY_FORCE_NOOVERWRITE;
        if (flags & 0x400u) copy_style |= WIN_SP_COPY_REPLACEONLY;
        error = win_setup_inf_copy_file(queue, layout, root, *source ? source : target, target_dir, target, copy_style);
        if (error) return error;
    }
    return 0u;
}

static uint32_t win_setup_queue_inf(win_setup_file_queue *queue, const win_setup_inf *inf, const win_setup_inf *layout,
                                    const char *section, const char *root, uint32_t style)
{
    if (!win_setup_inf_lookup(inf, section, NULL)) return 0xe0000101u;
    size_t initial = queue->count;
    for (uint32_t i = 0u; i < inf->count; ++i) {
        const win_setup_inf_line *line = &inf->lines[i];
        if (!line->key || !win_equal(line->section, section)) continue;
        uint32_t error = 0u;
        if (win_equal(line->key, "CopyFiles")) {
            const char *cursor = line->fields;
            while (cursor && !error) {
                char raw[1024], group[1024];
                if (!win_setup_inf_next_field(&cursor, raw, sizeof(raw), 1) ||
                    !win_setup_inf_expand(inf, raw, group, sizeof(group))) error = 13u;
                else if (*group) error = win_setup_inf_copy_group(queue, inf, layout, root, group, style);
            }
        } else if (win_equal(line->key, "DelFiles") || win_equal(line->key, "RenFiles")) error = 120u;
        if (error) {
            win_setup_queue_truncate(queue, initial);
            return error;
        }
    }
    return 0u;
}

static uint32_t win_setup_queue_copy_one(xxemul_windows *process, const win_setup_queue_copy *copy)
{
    uint32_t error = win_copy_file(process, copy->source, copy->target, 0);
    if (!error && (copy->style & WIN_SP_COPY_DELETESOURCE)) {
        char source[WIN_HOST_PATH_CAPACITY];
        if (win_guest_path(process, copy->source, source, sizeof(source)) && !win_equal(source, process->program_path)) {
            if (!win_scratch_prepare(process)) return 112u;
            uint64_t before = win_scratch_footprint(process, source);
            if (win_host_file_delete(source)) {
                win_forget_file_attributes(process, source);
                if (!win_scratch_record_change(process, source, XXEMUL_WINDOWS_SCRATCH_DELETE, NULL, before)) return 112u;
            }
        }
    }
    return error;
}

static int win_setup_queue_version(xxemul_windows *process, const char *path, uint64_t *version)
{
    uint32_t saved_error = process->last_error;
    size_t size;
    uint8_t *bytes = win_version_resource(process, path, &size);
    process->last_error = saved_error;
    if (!bytes) return 0;
    win_version_node root;
    int found = win_version_root(bytes, size, &root) && root.length != 0u;
    if (found) *version = (uint64_t)win_le32(bytes + root.value + 8u) << 32u | win_le32(bytes + root.value + 12u);
    free(bytes);
    return found;
}

static int win_setup_queue_should_copy(xxemul_windows *process, const win_setup_queue_copy *copy, uint32_t *conflict)
{
    char target[WIN_HOST_PATH_CAPACITY];
    *conflict = 0u;
    if (!win_guest_path(process, copy->target, target, sizeof(target)) || !win_host_file_exists(target))
        return !(copy->style & WIN_SP_COPY_REPLACEONLY);
    if (copy->style & WIN_SP_COPY_FORCE_NOOVERWRITE) return 0;
    if (copy->style & WIN_SP_COPY_NOOVERWRITE) *conflict = WIN_SETUP_TARGETEXISTS;
    if (copy->style & (WIN_SP_COPY_NEWER | WIN_SP_COPY_FORCE_NEWER | WIN_SP_COPY_NEWER_ONLY)) {
        uint64_t source_version, target_version;
        if (win_setup_queue_version(process, copy->source, &source_version) && win_setup_queue_version(process, copy->target, &target_version)) {
            if (source_version < target_version || ((copy->style & WIN_SP_COPY_NEWER_ONLY) && source_version == target_version)) {
                if (copy->style & WIN_SP_COPY_FORCE_NEWER) return 0;
                *conflict |= WIN_SETUP_TARGETNEWER;
            }
        } else if (copy->style & WIN_SP_COPY_FORCE_NEWER) {
            win_host_stat_info source_info, target_info;
            char source[WIN_HOST_PATH_CAPACITY];
            if (win_guest_path(process, copy->source, source, sizeof(source)) && !win_host_stat(source, &source_info) &&
                !win_host_stat(target, &target_info) && source_info.st_mtime < target_info.st_mtime) return 0;
        }
    }
    return 1;
}

static int win_setup_queue_default(uint32_t notification)
{
    if (notification & WIN_SETUP_COPY_CONFLICT) return 0;
    return notification == WIN_SETUP_COPYERROR ? WIN_SETUP_ABORT : WIN_SETUP_DOIT;
}

static xxemul_status win_setup_queue_call(xxemul_windows *process, const char *name, const uint64_t *args, uint64_t *result)
{
    uint32_t error = 0u;
    if (win_equal(name, "SetupInitDefaultQueueCallback") || win_equal(name, "SetupInitDefaultQueueCallbackEx")) {
        if (win_equal(name, "SetupInitDefaultQueueCallbackEx") && (args[3] || args[4])) error = 87u;
        else {
            uint32_t *slot = NULL;
            for (size_t i = 0u; i < WIN_SETUP_QUEUE_HANDLES && !slot; ++i)
                if (!process->setup_callback_contexts[i]) slot = &process->setup_callback_contexts[i];
            if (!slot || process->setup_callback_sequence == 0x00ffffffu) error = 8u;
            else *result = *slot = 0x6a000000u + ++process->setup_callback_sequence;
        }
    } else if (win_equal(name, "SetupTermDefaultQueueCallback") || win_equal(name, "SetupDefaultQueueCallbackA")) {
        uint32_t *context = win_setup_callback_find(process, args[0]);
        if (!context) error = 87u;
        else if (win_equal(name, "SetupTermDefaultQueueCallback")) *context = 0u;
        else *result = win_setup_queue_default((uint32_t)args[1]);
    } else if (win_equal(name, "SetupOpenFileQueue")) {
        *result = win_word_size(process->emulator) == 8u ? UINT64_MAX : UINT32_MAX;
        size_t i = 0u;
        while (i < WIN_SETUP_QUEUE_HANDLES && process->setup_queues[i]) ++i;
        if (i == WIN_SETUP_QUEUE_HANDLES || process->setup_queue_sequence == 0x00ffffffu) error = 8u;
        else {
            win_setup_file_queue *queue = calloc(1u, sizeof(*queue));
            if (!queue) error = 8u;
            else {
                process->setup_queues[i] = queue;
                *result = queue->handle = 0x69000000u + ++process->setup_queue_sequence;
            }
        }
    } else if (win_equal(name, "SetupCloseFileQueue") || win_equal(name, "SetupQueueCopyA")) {
        win_setup_file_queue **slot = win_setup_queue_find(process, args[0]);
        if (!slot) error = 6u;
        else if ((*slot)->committing) error = 170u;
        else if (win_equal(name, "SetupCloseFileQueue")) {
            win_setup_queue_release(*slot);
            *slot = NULL;
            *result = 1u;
        } else {
            char paths[5][2048] = {{0}};
            static const unsigned index[] = {1u, 2u, 3u, 6u, 7u};
            for (size_t i = 0u; i < sizeof(index) / sizeof(*index); ++i) {
                if (!args[index[i]]) continue;
                win_path_read read = win_guest_path_text(process, args[index[i]], paths[i], sizeof(paths[i]), 0);
                if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
            }
            error = win_setup_queue_add(*slot, paths[0], paths[1], paths[2], paths[3], paths[4], (uint32_t)args[8]);
            *result = !error;
        }
    } else if (win_equal(name, "SetupInstallFilesFromInfSectionA")) {
        win_setup_file_queue **slot = win_setup_queue_find(process, args[2]);
        win_setup_inf *inf = win_setup_inf_at(process, args[0], NULL);
        win_setup_inf *layout = args[1] ? win_setup_inf_at(process, args[1], NULL) : inf;
        char section[256], root[2048];
        if (!slot || !inf || !layout) error = 6u;
        else if (!args[3]) error = 87u;
        else {
            win_path_read read = win_guest_path_text(process, args[3], section, sizeof(section), 0);
            if (read == WIN_PATH_OK && args[4]) read = win_guest_path_text(process, args[4], root, sizeof(root), 0);
            if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
            error = win_setup_queue_inf(*slot, inf, layout, section, args[4] ? root : inf->source_directory, (uint32_t)args[5]);
        }
        *result = !error;
    } else if (win_equal(name, "SetupInstallFromInfSectionA")) {
        win_setup_inf *inf = win_setup_inf_at(process, args[1], NULL);
        uint32_t flags = (uint32_t)args[3];
        char section[256];
        if (!inf) error = 6u;
        else if (!args[2]) error = 87u;
        else if (flags & ~(uint32_t)(WIN_SETUP_PROFILE | WIN_SETUP_REGISTRY)) error = 120u;
        else {
            win_path_read read = win_guest_path_text(process, args[2], section, sizeof(section), 0);
            if (read != WIN_PATH_OK) return win_path_fault_or_error(process, read, 206u);
            if (flags) error = win_setup_inf_apply_settings(process, inf, section, flags, args[4]);
        }
        *result = !error;
    } else error = 120u;
    if (error) process->last_error = error;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_queue_return(xxemul_windows *process, uint64_t return_ip, unsigned argument_count,
                                            uint32_t error, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    uint8_t width = win_word_size(process->emulator);
    if (error) {
        process->last_error = error;
        if (!win_store(process, win_current_teb(process) + (width == 8u ? 0x68u : 0x34u), 4u, error)) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (info) *info = (xxemul_step_info){.address = cpu->ip, .next_address = return_ip, .size = 1u};
    cpu->gpr[XXEMUL_X86_RAX] = error == 0u;
    cpu->gpr[XXEMUL_X86_RSP] += width == 8u ? 8u : 4u + argument_count * 4u;
    cpu->ip = return_ip;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_queue_notify(xxemul_windows *process, win_setup_queue_frame *frame,
                                            uint32_t notification, xxemul_step_info *info)
{
    xxemul_x86_state *cpu = &process->emulator->x86;
    uint8_t width = win_word_size(process->emulator);
    uint64_t top = frame->caller.gpr[XXEMUL_X86_RSP], params[4] = {frame->context, notification, 0u, 0u};
    if (top < 4650u) return XXEMUL_STATUS_ADDRESS_FAULT;
    frame->notification = notification;
    frame->call_sp = (top & ~UINT64_C(15)) - 4608u - (width == 8u ? 8u : 0u);
    if (notification == WIN_SETUP_STARTQUEUE) params[2] = frame->owner;
    else if (notification == WIN_SETUP_ENDQUEUE) params[2] = !frame->error;
    else if (notification == WIN_SETUP_STARTSUBQUEUE) params[3] = frame->queue->count;
    else if (notification == WIN_SETUP_STARTCOPY || notification == WIN_SETUP_ENDCOPY || notification == WIN_SETUP_COPYERROR ||
             (notification & WIN_SETUP_COPY_CONFLICT)) {
        const win_setup_queue_copy *copy = &frame->queue->copies[frame->index];
        const char *source_name = frame->source_override[0] ? frame->source_override : copy->source;
        size_t target_size = win_path_to_ansi(copy->target, NULL, 0u) + 1u;
        size_t source_size = win_path_to_ansi(source_name, NULL, 0u) + 1u;
        uint64_t paths = frame->call_sp + 48u, target = paths + 24u, source = target + target_size;
        if (!win_write_path(process, target, copy->target, target_size, 0) ||
            !win_write_path(process, source, source_name, source_size, 0) ||
            !win_store(process, paths, width, target) || !win_store(process, paths + width, width, source) ||
            !win_store(process, paths + 2u * width, 4u, frame->copy_error) ||
            !win_store(process, paths + 2u * width + 4u, 4u, copy->style)) return XXEMUL_STATUS_ADDRESS_FAULT;
        params[2] = paths;
        if (notification == WIN_SETUP_COPYERROR) {
            char empty_path[260] = {0};
            frame->new_path = source + source_size;
            if (!win_write(process, frame->new_path, empty_path, sizeof(empty_path))) return XXEMUL_STATUS_ADDRESS_FAULT;
            params[3] = frame->new_path;
        }
    }
    if (!win_store(process, frame->call_sp, width, process->runtime_base + WIN_SETUP_QUEUE_RETURN_OFFSET)) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (width == 8u) {
        static const unsigned registers[] = {XXEMUL_X86_RCX, XXEMUL_X86_RDX, XXEMUL_X86_R8, XXEMUL_X86_R9};
        for (size_t i = 0u; i < 4u; ++i) cpu->gpr[registers[i]] = params[i];
    } else {
        for (size_t i = 0u; i < 4u; ++i)
            if (!win_store(process, frame->call_sp + (i + 1u) * width, width, params[i])) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    if (info) *info = (xxemul_step_info){.address = cpu->ip, .next_address = frame->callback, .size = 1u};
    cpu->gpr[XXEMUL_X86_RSP] = frame->call_sp;
    cpu->ip = frame->callback;
    return XXEMUL_STATUS_OK;
}

static xxemul_status win_setup_queue_next_file(xxemul_windows *process, win_setup_queue_frame *frame, xxemul_step_info *info)
{
    while (frame->index < frame->queue->count) {
        if (win_setup_queue_should_copy(process, &frame->queue->copies[frame->index], &frame->conflict)) {
            frame->copy_error = frame->retries = 0u;
            frame->source_override[0] = 0;
            return win_setup_queue_notify(process, frame, frame->conflict ? frame->conflict : WIN_SETUP_STARTCOPY, info);
        }
        ++frame->index;
    }
    return win_setup_queue_notify(process, frame, WIN_SETUP_ENDSUBQUEUE, info);
}

static xxemul_status win_setup_queue_run_copy(xxemul_windows *process, win_setup_queue_frame *frame, xxemul_step_info *info)
{
    win_setup_queue_copy copy = frame->queue->copies[frame->index];
    if (frame->source_override[0]) copy.source = frame->source_override;
    frame->copy_error = win_setup_queue_copy_one(process, &copy);
    return win_setup_queue_notify(process, frame, frame->copy_error ? WIN_SETUP_COPYERROR : WIN_SETUP_ENDCOPY, info);
}

static int win_setup_queue_try_step(xxemul_windows *process, uint64_t ip, xxemul_step_info *info, xxemul_status *status)
{
    win_setup_queue_frame **top = &process->setup_queue_frames[process->thread_current];
    xxemul_x86_state *cpu = &process->emulator->x86;
    if (ip != process->runtime_base + WIN_SETUP_QUEUE_RETURN_OFFSET) {
        while (*top && cpu->gpr[XXEMUL_X86_RSP] >= (*top)->caller.gpr[XXEMUL_X86_RSP]) win_setup_queue_pop_frame(top);
        return 0;
    }
    *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!*top) return 1;
    win_setup_queue_frame *frame = *top;
    uint8_t width = win_word_size(process->emulator);
    if (cpu->gpr[XXEMUL_X86_RSP] != frame->call_sp + (width == 8u ? 8u : 20u)) return 1;
    uint32_t decision = (uint32_t)cpu->gpr[XXEMUL_X86_RAX];
    *cpu = frame->caller;
    process->emulator->x87_control = frame->x87_control;
    process->emulator->x86_mxcsr = frame->mxcsr;
    if (frame->notification & WIN_SETUP_COPY_CONFLICT) {
        if (decision) *status = win_setup_queue_notify(process, frame, WIN_SETUP_STARTCOPY, info);
        else { ++frame->index; *status = win_setup_queue_next_file(process, frame, info); }
        return 1;
    }
    switch (frame->notification) {
    case WIN_SETUP_STARTQUEUE:
        if (decision && frame->queue->count) {
            *status = win_setup_queue_notify(process, frame, WIN_SETUP_STARTSUBQUEUE, info);
            return 1;
        }
        if (!decision) frame->error = 1223u;
        break;
    case WIN_SETUP_STARTSUBQUEUE:
        if (decision) { *status = win_setup_queue_next_file(process, frame, info); return 1; }
        frame->error = 1223u;
        break;
    case WIN_SETUP_STARTCOPY:
        if (decision == WIN_SETUP_DOIT) { *status = win_setup_queue_run_copy(process, frame, info); return 1; }
        if (decision == WIN_SETUP_SKIP && !(frame->queue->copies[frame->index].style & WIN_SP_COPY_NOSKIP)) {
            ++frame->index;
            *status = win_setup_queue_next_file(process, frame, info);
            return 1;
        }
        frame->error = 1223u;
        break;
    case WIN_SETUP_COPYERROR:
        if (decision == WIN_SETUP_NEWPATH && frame->retries++ < 3u) {
            char directory[260];
            win_path_read read = win_guest_path_text(process, frame->new_path, directory, sizeof(directory), 0);
            if (read == WIN_PATH_BAD_POINTER) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 1; }
            if (read != WIN_PATH_OK) { frame->error = win_path_error(read, 206u); break; }
            const char *name = win_setup_basename(frame->queue->copies[frame->index].source);
            if (*directory && win_setup_join_path(frame->source_override, sizeof(frame->source_override), directory, name)) {
                *status = win_setup_queue_run_copy(process, frame, info);
                return 1;
            }
        }
        if (decision == WIN_SETUP_DOIT && frame->retries++ < 3u) { *status = win_setup_queue_run_copy(process, frame, info); return 1; }
        if (decision == WIN_SETUP_SKIP && !(frame->queue->copies[frame->index].style & WIN_SP_COPY_NOSKIP)) {
            ++frame->index;
            *status = win_setup_queue_next_file(process, frame, info);
            return 1;
        }
        frame->error = frame->copy_error;
        break;
    case WIN_SETUP_ENDCOPY:
        ++frame->index;
        *status = win_setup_queue_next_file(process, frame, info);
        return 1;
    case WIN_SETUP_ENDQUEUE:
        *status = win_setup_queue_return(process, frame->return_ip, frame->argument_count, frame->error, info);
        win_setup_queue_pop_frame(top);
        return 1;
    default:
        break;
    }
    *status = win_setup_queue_notify(process, frame, WIN_SETUP_ENDQUEUE, info);
    return 1;
}

static int win_setup_queue_api(xxemul_windows *process, const win_api *api, const uint64_t *args, uint64_t return_ip,
                               xxemul_step_info *info, xxemul_status *status)
{
    if (!win_equal(api->module, "setupapi.dll")) return 0;
    int install = win_equal(api->name, "SetupInstallFromInfSectionA");
    if (install ? (uint32_t)args[3] != WIN_SPINST_FILES : !win_equal(api->name, "SetupCommitFileQueueA")) return 0;
    if (process->emulator->arch != XXEMUL_ARCH_X86) return 0;
    win_setup_file_queue *queue = NULL;
    uint32_t error = 0u;
    uint64_t callback = args[install ? 7u : 2u], context = args[install ? 8u : 3u];
    if (install) {
        win_setup_inf *inf = win_setup_inf_at(process, args[1], NULL);
        char section[256], root[2048];
        if (!inf) error = 6u;
        else if (!args[2] || args[9] || args[10]) error = 87u;
        else {
            win_path_read read = win_guest_path_text(process, args[2], section, sizeof(section), 0);
            if (read == WIN_PATH_OK && args[5]) read = win_guest_path_text(process, args[5], root, sizeof(root), 0);
            if (read == WIN_PATH_BAD_POINTER) { *status = XXEMUL_STATUS_ADDRESS_FAULT; return 1; }
            if (read != WIN_PATH_OK) error = win_path_error(read, 206u);
            else {
                queue = calloc(1u, sizeof(*queue));
                error = queue ? win_setup_queue_inf(queue, inf, inf, section, args[5] ? root : inf->source_directory, (uint32_t)args[6]) : 8u;
            }
        }
    } else {
        win_setup_file_queue **slot = win_setup_queue_find(process, args[1]);
        if (!slot) error = 6u;
        else if ((*slot)->committing) error = 170u;
        else queue = *slot;
    }
    if (!error && callback && !xxemul_windows_memory_access(process, callback, 1u, 8u, 1)) error = 998u;
    if (!error && callback) {
        win_setup_queue_frame **top = &process->setup_queue_frames[process->thread_current];
        unsigned depth = 0u;
        for (const win_setup_queue_frame *scan = *top; scan; scan = scan->outer) ++depth;
        win_setup_queue_frame *frame = depth < WIN_SETUP_QUEUE_RECURSION ? calloc(1u, sizeof(*frame)) : NULL;
        if (frame) {
            *frame = (win_setup_queue_frame){.outer = *top, .queue = queue, .caller = process->emulator->x86,
                .callback = callback, .context = context, .owner = args[0], .return_ip = return_ip,
                .mxcsr = process->emulator->x86_mxcsr, .x87_control = process->emulator->x87_control,
                .argument_count = api->argument_count, .private_queue = (uint8_t)install};
            queue->committing = 1;
            *top = frame;
            *status = win_setup_queue_notify(process, frame, WIN_SETUP_STARTQUEUE, info);
            if (*status != XXEMUL_STATUS_OK) win_setup_queue_pop_frame(top);
            return 1;
        }
        error = 8u;
    }
    if (!error && install)
        for (size_t i = 0u; i < queue->count && !error; ++i) {
            const win_setup_queue_copy *copy = &queue->copies[i];
            uint32_t conflict;
            if (win_setup_queue_should_copy(process, copy, &conflict) && !conflict)
                error = win_setup_queue_copy_one(process, copy);
        }
    if (install) win_setup_queue_release(queue);
    *status = win_setup_queue_return(process, return_ip, api->argument_count, error, info);
    return 1;
}

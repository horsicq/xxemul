/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "platforms/xxemul_host_path.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    WIN16_EXEC_FILE_NOT_FOUND = 2, WIN16_EXEC_NO_MEMORY = 8, WIN16_EXEC_BAD_FORMAT = 11,
    WIN16_EXEC_IMAGE_LIMIT = 64 * 1024 * 1024,
    WIN16_EXEC_COMMAND_LIMIT = 126
};

static int command_space(char c)
{
    return c == ' ' || c == '\t';
}

static int path_separator(char c)
{
    return c == '\\' || c == '/';
}

static int split_command(const char *command, char *path, size_t capacity, const char **tail)
{
    while (command_space(*command)) ++command;
    int quoted = *command == '"';
    if (quoted) ++command;
    const char *start = command;
    while (*command && (quoted ? *command != '"' : !command_space(*command))) ++command;
    size_t length = (size_t)(command - start);
    if (!length || length >= capacity || (quoted && *command != '"')) return 0;
    if (quoted && *++command && !command_space(*command)) return 0;
    while (command_space(*command)) ++command;
    memcpy(path, start, length);
    path[length] = '\0';
    *tail = command;
    return 1;
}

static uint16_t start_error(xxemul_status status)
{
    return status == XXEMUL_STATUS_OUT_OF_MEMORY ? WIN16_EXEC_NO_MEMORY : WIN16_EXEC_BAD_FORMAT;
}

static xxemul *open_child_image(const char *path, uint16_t *error)
{
    xx_io_device *file = xxemul_host_file_open(path, "rb");
    if (!file) {
        *error = WIN16_EXEC_FILE_NOT_FOUND;
        return NULL;
    }
    int64_t length = xx_io_size(file);
    if (length <= 0 || length > WIN16_EXEC_IMAGE_LIMIT) {
        xx_io_close(file);
        *error = WIN16_EXEC_BAD_FORMAT;
        return NULL;
    }
    uint8_t *image = malloc((size_t)length);
    if (!image) {
        xx_io_close(file);
        *error = WIN16_EXEC_NO_MEMORY;
        return NULL;
    }
    xxemul_status status = XXEMUL_STATUS_INVALID_IMAGE;
    xxemul *child = NULL;
    if (xx_io_read(file, image, (size_t)length) == length)
        child = xxemul_create_image(XXEMUL_IMAGE_WINDOWS_NE, image, (size_t)length, &status);
    xx_io_close(file);
    free(image);
    if (!child) *error = start_error(status);
    return child;
}

static void set_command_tail(xxemul_win16 *task, const char *tail)
{
    size_t length = strlen(tail);
    uint8_t *psp = win16_slot_memory(task, WIN16_PSP_SLOT);
    psp[0x80u] = (uint8_t)length;
    memcpy(psp + 0x81u, tail, length + 1);
    task->command_offset = length ? 0x81u : 0x80u;
}

static uint16_t start_child(xxemul_win16 *parent, const char *file, const char *tail,
                            const char *directory, uint16_t show)
{
    if (parent->child || parent->task_depth >= WIN16_MAX_TASK_DEPTH) return WIN16_EXEC_NO_MEMORY;
    if (strlen(tail) > WIN16_EXEC_COMMAND_LIMIT || strpbrk(tail, "\r\n")) return WIN16_EXEC_BAD_FORMAT;
    xxemul_win16 *root = parent;
    while (root->parent_task) root = root->parent_task;
    if (root->next_task_module > WIN16_LAST_TASK_MODULE) return WIN16_EXEC_NO_MEMORY;

    const char *base = file;
    for (const char *p = file; *p; ++p) if (path_separator(*p) || *p == ':') base = p + 1;
    if (!*base) return WIN16_EXEC_BAD_FORMAT;
    char program[WIN16_PATH_SIZE], guest_path[WIN16_PATH_SIZE], resolved[sizeof(parent->workdir)];
    int program_length = snprintf(program, sizeof(program), "%s%s", file, strchr(base, '.') ? "" : ".EXE");
    if (program_length < 0 || (size_t)program_length >= sizeof(program)) return WIN16_EXEC_BAD_FORMAT;

    uint16_t error = win16_absolute_path_from(parent, program, directory, guest_path, sizeof(guest_path));
    if (!error) error = win16_resolve_path(parent, guest_path, resolved, sizeof(resolved), 0);
    if (error) return error;
    xxemul *child = open_child_image(resolved, &error);
    if (!child) return error;

    child->win16->parent_task = parent;
    child->win16->profile = parent->profile;
    const char *argv[] = {guest_path};
    xxemul_status status = xxemul_start_process(child, XXEMUL_IMAGE_WINDOWS_NE, guest_path, parent->workdir, 1, argv);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_destroy(child);
        return start_error(status);
    }
    xxemul_set_output_callback(child, parent->cpu->stream_output, parent->cpu->stream_output_context);
    child->win16->task_depth = (uint16_t)(parent->task_depth + 1);
    child->win16->show_command = show;
    if (directory) {
        unsigned drive = (unsigned)(directory[0] - 'A');
        child->win16->current_drive = (uint8_t)drive;
        memcpy(child->win16->cwd[drive], directory + 3u, strlen(directory + 3u) + 1u);
    }
    set_command_tail(child->win16, tail);
    /* Each child has its own selector table. The returned module handle identifies the task to its caller. */
    child->win16->task_module = root->next_task_module++;
    parent->child = child;
    parent->child_schedule = WIN16_CHILD_RUNNING;
    return child->win16->task_module;
}

uint16_t xxemul_win16_exec_child(xxemul_win16 *parent, const char *command, uint16_t show)
{
    if (!command) return WIN16_EXEC_BAD_FORMAT;
    if (parent->child || parent->task_depth >= WIN16_MAX_TASK_DEPTH) return WIN16_EXEC_NO_MEMORY;
    char file[WIN16_PATH_SIZE];
    const char *tail;
    if (!split_command(command, file, sizeof(file), &tail)) return WIN16_EXEC_BAD_FORMAT;
    uint16_t result = start_child(parent, file, tail, NULL, show);
    if (parent->child) parent->child_schedule = WIN16_CHILD_STARTING;
    return result;
}

uint16_t win16_shell_execute(xxemul_win16 *parent, const char *file, const char *parameters, const char *directory,
                            uint16_t show)
{
    if (!*file) return WIN16_EXEC_FILE_NOT_FOUND;
    char guest_directory[WIN16_PATH_SIZE], resolved[sizeof(parent->workdir)];
    if (!*directory) return start_child(parent, file, parameters, NULL, show);

    uint16_t error = win16_absolute_path(parent, directory, guest_directory, sizeof(guest_directory));
    if (!error) error = win16_resolve_path(parent, guest_directory, resolved, sizeof(resolved), 2);
    if (error) return error;
    return start_child(parent, file, parameters, guest_directory, show);
}

xxemul_win16 *xxemul_win16_focused_task(const xxemul *emulator)
{
    if (!emulator || !emulator->win16) return NULL;
    xxemul_win16 *task = emulator->win16;
    while (task->child && task->child_schedule != WIN16_PARENT_RUNNING) task = task->child->win16;
    return task;
}

int xxemul_win16_step_child(xxemul_win16 *parent, xxemul_status *status)
{
    if (!parent->child || parent->child_schedule == WIN16_PARENT_RUNNING) return 0;
    xxemul *child = parent->child;
    *status = xxemul_step(child, NULL);
    if (*status == XXEMUL_STATUS_HALTED) {
        parent->child = NULL;
        parent->child_schedule = WIN16_CHILD_RUNNING;
        xxemul_destroy(child);
        *status = XXEMUL_STATUS_OK;
    } else if (*status == XXEMUL_STATUS_INPUT_REQUIRED && parent->child_schedule == WIN16_CHILD_STARTING) {
        /* WinExec's caller can use the instance handle while the new task is waiting for input. */
        parent->child_schedule = WIN16_PARENT_RUNNING;
        return 0;
    } else if (*status != XXEMUL_STATUS_OK && *status != XXEMUL_STATUS_INPUT_REQUIRED) {
        uint64_t address = 0;
        xxemul_get_current_address(child, &address);
        const char *detail = xxemul_process_error(child);
        snprintf(parent->error, sizeof(parent->error), "Win16 child %.160s at 0x%" PRIx64 ": %.260s",
                 child->win16->image_path, address, detail && *detail ? detail : xxemul_status_string(*status));
    }
    return 1;
}

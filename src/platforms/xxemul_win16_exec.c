/* SPDX-License-Identifier: MIT */
#include "xxemul_win16.h"
#include "xxemul_host_path.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    WIN16_EXEC_FILE_NOT_FOUND = 2, WIN16_EXEC_NO_MEMORY = 8, WIN16_EXEC_BAD_FORMAT = 11,
    WIN16_EXEC_CHILD_LIMIT = 4, WIN16_EXEC_IMAGE_LIMIT = 64 * 1024 * 1024,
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
    if (strlen(command) > WIN16_EXEC_COMMAND_LIMIT || strpbrk(command, "\r\n")) return 0;
    memcpy(path, start, length);
    path[length] = '\0';
    const char *base = path;
    for (const char *p = path; *p; ++p) if (path_separator(*p) || *p == ':') base = p + 1;
    if (!*base) return 0;
    if (!strchr(base, '.')) {
        if (length + sizeof(".EXE") > capacity) return 0;
        memcpy(path + length, ".EXE", sizeof(".EXE"));
    }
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

static void set_image_path(xxemul_win16 *task, const char *path)
{
    memcpy(task->image_path, path, strlen(path) + 1);
    uint8_t *environment = win16_slot_memory(task, WIN16_ENV_SLOT);
    size_t end = 0;
    while (end + 4 + sizeof(task->image_path) <= WIN16_SEGMENT_SIZE) {
        if (!environment[end] && !environment[end + 1]) {
            memcpy(environment + end + 4, path, strlen(path) + 1);
            break;
        }
        ++end;
    }
}

uint16_t xxemul_win16_exec_child(xxemul_win16 *parent, const char *command, uint16_t show)
{
    if (!command) return WIN16_EXEC_BAD_FORMAT;
    if (parent->child || parent->task_depth >= WIN16_EXEC_CHILD_LIMIT) return WIN16_EXEC_NO_MEMORY;
    char program[sizeof(parent->image_path)], resolved[sizeof(parent->workdir)];
    const char *tail;
    if (!split_command(command, program, sizeof(program), &tail)) return WIN16_EXEC_BAD_FORMAT;
    uint16_t error = win16_resolve_path(parent, program, resolved, sizeof(resolved), 0);
    if (error) return error;
    const char *relative = resolved + strlen(parent->workdir);
    while (path_separator(*relative)) ++relative;
    size_t length = strlen(relative);
    if (!length || length + 4 > sizeof(program)) return WIN16_EXEC_BAD_FORMAT;
    memcpy(program, "C:\\", 3);
    for (size_t i = 0; i <= length; ++i) program[3 + i] = relative[i] == '/' ? '\\' : relative[i];
    xxemul *child = open_child_image(resolved, &error);
    if (!child) return error;

    const char *argv[] = {program};
    xxemul_status status = xxemul_start_process(child, XXEMUL_IMAGE_WINDOWS_NE, program, parent->workdir, 1, argv);
    if (status != XXEMUL_STATUS_OK) {
        xxemul_destroy(child);
        return start_error(status);
    }
    xxemul_set_output_callback(child, parent->cpu->stream_output, parent->cpu->stream_output_context);
    memcpy(child->win16->cwd, parent->cwd, strlen(parent->cwd) + 1);
    child->win16->task_depth = (uint16_t)(parent->task_depth + 1);
    child->win16->show_command = show;
    set_command_tail(child->win16, tail);
    set_image_path(child->win16, program);
    parent->child = child;
    return win16_selector(child->win16->instance_slot);
}

xxemul_win16 *xxemul_win16_focused_task(const xxemul *emulator)
{
    if (!emulator || !emulator->win16) return NULL;
    xxemul_win16 *task = emulator->win16;
    while (task->child) task = task->child->win16;
    return task;
}

int xxemul_win16_step_child(xxemul_win16 *parent, xxemul_status *status)
{
    if (!parent->child) return 0;
    xxemul *child = parent->child;
    *status = xxemul_step(child, NULL);
    if (*status == XXEMUL_STATUS_HALTED) {
        parent->child = NULL;
        xxemul_destroy(child);
        *status = XXEMUL_STATUS_OK;
    } else if (*status != XXEMUL_STATUS_OK && *status != XXEMUL_STATUS_INPUT_REQUIRED) {
        uint64_t address = 0;
        xxemul_get_current_address(child, &address);
        const char *detail = xxemul_process_error(child);
        snprintf(parent->error, sizeof(parent->error), "Win16 child %.160s at 0x%" PRIx64 ": %.260s",
                 child->win16->image_path, address, detail && *detail ? detail : xxemul_status_string(*status));
    }
    return 1;
}

/* SPDX-License-Identifier: MIT */
#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif
#include "windows_script.h"
#include "windows_manifest.h"

#include <xxdebugscript/xxdebugscript.h>
#include <xxfclib/js/xx_js.h>

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

enum {
    SCRIPT_ACTIONS_MAX = 256,
    SCRIPT_SNAPSHOT_MAX = 4096,
    SCRIPT_GUEST_ARGS_MAX = 64,
    SCRIPT_GUEST_ARG_BYTES = 2048,
    SCRIPT_TIMEOUT_DEFAULT = 30000,
    SCRIPT_TIMEOUT_MAX = 3600000
};

typedef enum action_kind {
    ACTION_WAIT,
    ACTION_CLICK,
    ACTION_WAIT_EXIT,
    ACTION_CLICK_UUID,
    ACTION_CLICK_AT,
    ACTION_RUN
} action_kind;

typedef struct script_action {
    action_kind kind;
    char title[XXEMUL_WINDOWS_GUI_TITLE_SIZE];
    char control[XXEMUL_WINDOWS_GUI_TITLE_SIZE];
    int x, y, exit_code, timeout, total_timeout;
} script_action;

typedef struct action_method {
    const char *name;
    const char *syntax;
    int required, maximum;
    action_kind kind;
} action_method;

static const action_method methods[] = {
    {"wait", "title[, timeoutMs]", 1, 2, ACTION_WAIT},
    {"click", "windowTitle, buttonText[, timeoutMs]", 2, 3, ACTION_CLICK},
    {"waitExit", "[expectedCode[, timeoutMs]]", 0, 2, ACTION_WAIT_EXIT},
    {"clickUuid", "uuid[, timeoutMs]", 1, 2, ACTION_CLICK_UUID},
    {"clickAt", "x, y[, timeoutMs]", 2, 3, ACTION_CLICK_AT},
    {"run", "callback[, inactivityTimeoutMs[, totalTimeoutMs]]", 1, 3, ACTION_RUN}
};

typedef struct action_binding {
    cxe_windows_script *script;
    const action_method *method;
} action_binding;

struct cxe_windows_script {
    script_action actions[SCRIPT_ACTIONS_MAX];
    action_binding bindings[sizeof(methods) / sizeof(methods[0])];
    size_t count, next;
    int recording, action_started;
    int in_adaptive_callback;
    int registry_in_memory;
    uint64_t started_ms, total_started_ms;
    xxdebug_script *definition;
    JSVal adaptive_callback;
    xxemul_windows_gui_object *objects, *previous_objects;
    size_t capacity, previous_capacity, previous_count;
    int has_snapshot;
    int allow_registry_export;
    int allow_manifest_selection;
    cxe_windows_manifest *manifest;
    char script_name[256], script_version[128];
    char registry_directory[1024];
    int arguments_set, guest_argc;
    const char *guest_argv[SCRIPT_GUEST_ARGS_MAX + 1];
    char argument_storage[SCRIPT_GUEST_ARG_BYTES];
};

static void put_error(char *error, size_t size, const char *format, ...)
{
    if (!error || !size) return;
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(error, size, format, arguments);
    va_end(arguments);
}

static int current_time(uint64_t *milliseconds)
{
#ifdef _WIN32
    *milliseconds = GetTickCount64();
#else
    struct timespec timestamp;
    if (clock_gettime(CLOCK_MONOTONIC, &timestamp)) return 0;
    *milliseconds = (uint64_t)timestamp.tv_sec * 1000u + (uint64_t)timestamp.tv_nsec / 1000000u;
#endif
    return 1;
}

static int read_string(JSVal argument, char *out, size_t capacity)
{
    if (argument.tag != JT_STR) return 0;
    size_t length = js_str_len(argument);
    const char *text = js_str_data(argument);
    if (!length || length >= capacity || !text || memchr(text, 0, length)) return 0;
    memcpy(out, text, length);
    out[length] = 0;
    return 1;
}

static int read_integer(JSCtx *ctx, JSVal argument, int minimum, int maximum, int *out)
{
    if (argument.tag != JT_NUM) return 0;
    double value = js_to_number(ctx, argument);
    if (!(value >= minimum && value <= maximum) || (int)value != value) return 0;
    *out = (int)value;
    return 1;
}

static int normalize_uuid(char *uuid)
{
    if (strlen(uuid) != XXEMUL_WINDOWS_GUI_UUID_SIZE - 1u) return 0;
    for (size_t i = 0; uuid[i]; ++i) {
        char c = uuid[i];
        if (i == 8u || i == 13u || i == 18u || i == 23u) {
            if (c != '-') return 0;
        } else if (c >= 'A' && c <= 'F') {
            uuid[i] = (char)(c + 'a' - 'A');
        } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return 0;
        }
    }
    return 1;
}

static JSVal record_action(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    const action_binding *binding = user;
    const action_method *method = binding->method;
    cxe_windows_script *script = binding->script;
    script_action action = {.kind = method->kind, .timeout = SCRIPT_TIMEOUT_DEFAULT, .total_timeout = SCRIPT_TIMEOUT_DEFAULT};
    if (script->in_adaptive_callback && action.kind == ACTION_CLICK_AT) {
        char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE];
        if (argc < 2 || argc > 3 || !read_integer(ctx, argv[0], 0, INT_MAX, &action.x) ||
            !read_integer(ctx, argv[1], 0, INT_MAX, &action.y) ||
            (argc == 3 && (!read_string(argv[2], uuid, sizeof(uuid)) || !normalize_uuid(uuid))))
            return js_throw(ctx, "WINDOWS.clickAt expects x, y[, uuid] inside a WINDOWS.run callback");
        JSVal value = js_new_object(ctx);
        js_set(ctx, value, "clickAtX", js_num(action.x));
        js_set(ctx, value, "clickAtY", js_num(action.y));
        if (argc == 3) js_set(ctx, value, "clickAtUuid", js_str(ctx, uuid));
        return value;
    }
    if (!script->recording) return js_throw(ctx, "WINDOWS.%s can only queue actions during script initialization", method->name);
    if (argc < method->required || argc > method->maximum)
        return js_throw(ctx, "WINDOWS.%s expects %s", method->name, method->syntax);

    int valid;
    switch (action.kind) {
    case ACTION_WAIT:
        valid = read_string(argv[0], action.title, sizeof(action.title));
        break;
    case ACTION_CLICK:
        valid = read_string(argv[0], action.title, sizeof(action.title)) &&
                read_string(argv[1], action.control, sizeof(action.control));
        break;
    case ACTION_WAIT_EXIT:
        valid = argc == 0 || js_is_undefined(argv[0]) || read_integer(ctx, argv[0], INT_MIN, INT_MAX, &action.exit_code);
        break;
    case ACTION_CLICK_UUID:
        valid = read_string(argv[0], action.control, XXEMUL_WINDOWS_GUI_UUID_SIZE) && normalize_uuid(action.control);
        break;
    case ACTION_CLICK_AT:
        valid = read_integer(ctx, argv[0], 0, INT_MAX, &action.x) &&
                read_integer(ctx, argv[1], 0, INT_MAX, &action.y);
        break;
    case ACTION_RUN:
        valid = js_is_callable(argv[0]);
        break;
    default:
        return js_throw(ctx, "Unknown WINDOWS action");
    }
    if (!valid) return js_throw(ctx, "WINDOWS.%s expects %s", method->name, method->syntax);
    int timeout_arg = action.kind == ACTION_RUN ? 1 : method->maximum - 1;
    int minimum_timeout = action.kind == ACTION_RUN ? 0 : 1;
    if (argc > timeout_arg && !js_is_undefined(argv[timeout_arg]) &&
        !read_integer(ctx, argv[timeout_arg], minimum_timeout, SCRIPT_TIMEOUT_MAX, &action.timeout))
        return action.kind == ACTION_RUN ?
            js_throw(ctx, "WINDOWS.run inactivity timeout must be 0 (disabled) or between 1 and %u milliseconds",
                     (unsigned)SCRIPT_TIMEOUT_MAX) :
            js_throw(ctx, "WINDOWS.%s timeout must be between 1 and %u milliseconds", method->name,
                     (unsigned)SCRIPT_TIMEOUT_MAX);
    if (action.kind == ACTION_RUN) {
        /* A single legacy timeout remains both limits. Supplying the third
         * argument makes the total deadline independent of UI changes. */
        action.total_timeout = action.timeout;
        if (argc > 2 && !js_is_undefined(argv[2]) &&
            !read_integer(ctx, argv[2], 1, SCRIPT_TIMEOUT_MAX, &action.total_timeout))
            return js_throw(ctx, "WINDOWS.run total timeout must be between 1 and %u milliseconds",
                            (unsigned)SCRIPT_TIMEOUT_MAX);
        if (!action.total_timeout) action.total_timeout = SCRIPT_TIMEOUT_DEFAULT;
    }
    if (script->count == SCRIPT_ACTIONS_MAX) return js_throw(ctx, "Too many WINDOWS actions");
    if (script->count) {
        action_kind previous = script->actions[script->count - 1u].kind;
        if (previous == ACTION_WAIT_EXIT || previous == ACTION_RUN)
            return js_throw(ctx, "WINDOWS.%s must be the final action", methods[previous].name);
    }
    if (action.kind == ACTION_RUN) script->adaptive_callback = js_dup(argv[0]);
    script->actions[script->count++] = action;
    return js_undefined();
}

static JSVal use_memory_registry(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    (void)argv;
    cxe_windows_script *script = user;
    if (argc || !script->recording)
        return js_throw(ctx, "WINDOWS.useMemoryRegistry takes no arguments and must be called during initialization");
    script->registry_in_memory = 1;
    return js_undefined();
}

static JSVal record_arguments(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    cxe_windows_script *script = user;
    if (!script->recording || script->arguments_set)
        return js_throw(ctx, "WINDOWS.arguments can be called once during initialization");
    if (argc != 1 || !js_is_array(argv[0]))
        return js_throw(ctx, "WINDOWS.arguments expects an array of guest argument strings");
    int64_t count = js_array_length(ctx, argv[0]);
    if (count < 0 || count > SCRIPT_GUEST_ARGS_MAX)
        return js_throw(ctx, "Too many Windows guest arguments");

    size_t used = 0;
    for (int64_t i = 0; i < count; ++i) {
        JSVal value = js_get_index(ctx, argv[0], i);
        char *argument = script->argument_storage + used;
        int valid = read_string(value, argument, sizeof(script->argument_storage) - used);
        js_release(ctx, value);
        if (!valid)
            return js_throw(ctx, "Invalid or oversized Windows guest argument at index %lld", (long long)i);
        script->guest_argv[i + 1] = argument;
        used += strlen(argument) + 1;
    }
    script->guest_argc = (int)count + 1;
    script->arguments_set = 1;
    return js_undefined();
}

static JSVal record_registry_export(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    cxe_windows_script *script = user;
    char directory[sizeof(script->registry_directory)];
    if (!script->allow_registry_export)
        return js_throw(ctx, "WINDOWS.exportRegistry requires a WINDOWS.run callback with guest exit code 0");
    if (script->registry_directory[0])
        return js_throw(ctx, "WINDOWS.exportRegistry can only be called once");
    if (argc != 1 || !read_string(argv[0], directory, sizeof(directory)) ||
        (directory[0] != 'C' && directory[0] != 'c') || directory[1] != ':' ||
        (directory[2] != '/' && directory[2] != '\\'))
        return js_throw(ctx, "WINDOWS.exportRegistry expects an absolute guest C: directory");
    memcpy(script->registry_directory, directory, strlen(directory) + 1u);
    return js_undefined();
}

static int manifest_js_strings(JSCtx *ctx, JSVal value, char ***items, size_t *count)
{
    *items = NULL;
    *count = 0u;
    if (!js_is_array(value)) return 0;
    int64_t length = js_array_length(ctx, value);
    if (length < 0 || length > 4096) return 0;
    char **strings = length ? (char **)calloc((size_t)length, sizeof(*strings)) : NULL;
    if (length && !strings) return 0;
    for (int64_t i = 0; i < length; ++i) {
        JSVal item = js_get_index(ctx, value, i);
        if (item.tag == JT_STR && js_str_len(item) && js_str_len(item) < CXE_MANIFEST_GUEST_PATH_SIZE &&
            js_str_len(item) == strlen(js_str_data(item))) {
            size_t size = js_str_len(item) + 1u;
            strings[i] = (char *)malloc(size);
            if (strings[i]) memcpy(strings[i], js_str_data(item), size);
        }
        js_release(ctx, item);
        if (!strings[i]) {
            for (int64_t j = 0; j < i; ++j) free(strings[j]);
            free(strings);
            return 0;
        }
    }
    *items = strings;
    *count = (size_t)length;
    return 1;
}

static void manifest_js_strings_free(char **items, size_t count)
{
    for (size_t i = 0; i < count; ++i) free(items[i]);
    free(items);
}

static JSVal configure_manifest(JSCtx *ctx, JSVal *argv, cxe_windows_manifest **target, guest_machine *machine,
                                const char *name, const char *version)
{
    if (*target) return js_throw(ctx, "An extraction manifest can only be configured once");
    char report[CXE_MANIFEST_PATH_SIZE], output[CXE_MANIFEST_PATH_SIZE], guest[CXE_MANIFEST_GUEST_PATH_SIZE];
    char **required = NULL;
    size_t required_count = 0u;
    char detail[512] = {0};
    if (!read_string(argv[0], report, sizeof(report)) ||
        !read_string(argv[1], output, sizeof(output)) || !read_string(argv[2], guest, sizeof(guest)) ||
        !manifest_js_strings(ctx, argv[3], &required, &required_count))
        return js_throw(ctx, "extractionManifest expects host report, fresh host output, fresh guest directory and required path array");
    if (machine && !required_count)
        return js_throw(ctx, "DEBUGGER.extractionManifest requires at least one expected payload");
    cxe_windows_manifest *manifest = (cxe_windows_manifest *)calloc(1u, sizeof(*manifest));
    int ok = manifest && cxe_windows_manifest_configure(manifest, report, output, guest, (const char *const *)required, required_count,
                                                        name, version, detail, sizeof(detail));
    manifest_js_strings_free(required, required_count);
    if (ok && machine) {
        /* Direct scripts have no UI component selection. A required journal
         * entry must prove that the configured destination was used. */
        manifest->debugger = 1;
        ok = cxe_windows_manifest_prepare(manifest, machine, detail, sizeof(detail)) &&
             cxe_windows_manifest_select(manifest, guest, NULL, 0u, detail, sizeof(detail));
    }
    if (!ok) {
        cxe_windows_manifest_clear(manifest);
        return js_throw(ctx, "%s", detail[0] ? detail : "Cannot configure extraction manifest");
    }
    *target = manifest;
    return js_undefined();
}

static JSVal record_extraction_manifest(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    cxe_windows_script *script = user;
    if (!script->recording || argc != 4)
        return js_throw(ctx, "WINDOWS.extractionManifest expects four arguments during initialization");
    return configure_manifest(ctx, argv, &script->manifest, NULL, script->script_name, script->script_version);
}

static JSVal debug_extraction_manifest(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    cxe_windows_debug_manifest *binding = user;
    if (argc != 5 || argv[4].tag != JT_OBJ)
        return js_throw(ctx, "DEBUGGER.extractionManifest expects report, output, directory, required paths and script info");
    JSVal name = js_get(ctx, argv[4], "name"), version = js_get(ctx, argv[4], "version");
    char script_name[256], script_version[128];
    int ok = read_string(name, script_name, sizeof(script_name)) && read_string(version, script_version, sizeof(script_version));
    js_release(ctx, name);
    js_release(ctx, version);
    if (!ok) return js_throw(ctx, "Expected script name and version for the extraction manifest");
    return configure_manifest(ctx, argv, &binding->manifest, binding->guest, script_name, script_version);
}

static JSVal debug_extraction_checkpoint(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    (void)argv;
    cxe_windows_debug_manifest *binding = user;
    if (argc || !binding->manifest || binding->manifest->checkpoint)
        return js_throw(ctx, "Expected a single checkpoint for the configured extraction manifest");
    binding->manifest->checkpoint = 1;
    return js_undefined();
}

void cxe_windows_debug_manifest_install(cxe_windows_debug_manifest *binding, xxdebug_script *script)
{
    JSCtx *ctx = xxdebug_script_context(script);
    JSVal global = js_global(ctx), debugger = js_get(ctx, global, "DEBUGGER");
    js_def_method(ctx, debugger, "extractionManifest", debug_extraction_manifest, 5, binding);
    js_def_method(ctx, debugger, "extractionCheckpoint", debug_extraction_checkpoint, 0, binding);
    js_release(ctx, debugger);
    js_release(ctx, global);
}

int cxe_windows_debug_manifest_finish(cxe_windows_debug_manifest *binding, xxdebug_script *script,
                                      char *error, size_t error_size)
{
    if (!binding->manifest) return 1;
    /* DEBUGGER.stop() produces a synthetic termination status. Never
     * interpret an ordinary stop (e.g. declined license) as success. */
    if (binding->manifest->checkpoint != xxdebug_script_stopped(script)) {
        put_error(error, error_size, "Extraction checkpoint and guest stop do not match");
        return 0;
    }
    return cxe_windows_manifest_finish(binding->manifest, binding->guest, xxdebug_script_exit_code(script), error, error_size);
}

static JSVal record_extraction_selection(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    cxe_windows_script *script = user;
    if (!script->manifest) return js_undefined();
    char directory[CXE_MANIFEST_GUEST_PATH_SIZE], detail[512] = {0};
    char **components = NULL;
    size_t component_count = 0u;
    if (!script->allow_manifest_selection || argc != 2 || !read_string(argv[0], directory, sizeof(directory)) ||
        !manifest_js_strings(ctx, argv[1], &components, &component_count))
        return js_throw(ctx, "WINDOWS.extractionSelection expects the observed directory and component array at guest exit code 0");
    int ok = cxe_windows_manifest_select(script->manifest, directory, (const char *const *)components, component_count, detail, sizeof(detail));
    manifest_js_strings_free(components, component_count);
    if (!ok) return js_throw(ctx, "%s", detail);
    return js_undefined();
}

static int finish_extraction_manifest(cxe_windows_script *script, guest_machine *guest, guest_result state,
                                      char *error, size_t error_size)
{
    if (!script->manifest) return 1;
    if (state != GUEST_EXITED) {
        put_error(error, error_size, "Extraction manifest requires the guest to exit before completion");
        return 0;
    }
    if (!script->manifest->selected && script->actions[script->count - 1u].kind != ACTION_RUN &&
        !cxe_windows_manifest_select(script->manifest, script->manifest->guest_directory, NULL, 0u, error, error_size)) return 0;
    return cxe_windows_manifest_finish(script->manifest, guest, guest_exit_code(guest), error, error_size);
}

static JSVal make_close_action(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    (void)user;
    char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE];
    if (argc != 1 || !read_string(argv[0], uuid, sizeof(uuid)) || !normalize_uuid(uuid))
        return js_throw(ctx, "WINDOWS.requestClose expects a guest window UUID");
    JSVal action = js_new_object(ctx);
    js_set(ctx, action, "closeUuid", js_str(ctx, uuid));
    return action;
}

enum { WINDOWS_SCRIPT_TEXT_CAPACITY = 1024 };

static JSVal make_text_action(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    (void)user;
    char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE], text[WINDOWS_SCRIPT_TEXT_CAPACITY];
    if (argc != 2 || !read_string(argv[0], uuid, sizeof(uuid)) || !normalize_uuid(uuid) ||
        !read_string(argv[1], text, sizeof(text)) || !text[0])
        return js_throw(ctx, "WINDOWS.typeText expects a guest object UUID and nonempty text up to 1023 UTF-8 bytes");
    JSVal action = js_new_object(ctx);
    js_set(ctx, action, "textUuid", js_str(ctx, uuid));
    js_set(ctx, action, "textValue", js_str(ctx, text));
    return action;
}

static JSVal make_check_state_action(JSCtx *ctx, JSVal self, int argc, JSVal *argv, void *user)
{
    (void)self;
    (void)user;
    char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE];
    int state;
    if (argc != 2 || !read_string(argv[0], uuid, sizeof(uuid)) || !normalize_uuid(uuid) ||
        !read_integer(ctx, argv[1], 0, 2, &state))
        return js_throw(ctx, "WINDOWS.setCheckState expects a button UUID and an integer from 0 through 2");
    JSVal action = js_new_object(ctx);
    js_set(ctx, action, "checkStateUuid", js_str(ctx, uuid));
    js_set(ctx, action, "checkState", js_num(state));
    return action;
}

cxe_windows_script *cxe_windows_script_open(const char *script_path, const char *script_options, char *error, size_t error_size)
{
    if (error && error_size) error[0] = 0;
    if (!script_path || !*script_path) {
        put_error(error, error_size, "No guest UI script path was supplied");
        return NULL;
    }
    cxe_windows_script *script = calloc(1, sizeof(*script));
    xxdebug_script *definition = script ? xxdebug_script_new_automation(NULL) : NULL;
    if (!definition) {
        put_error(error, error_size, "Cannot create a guest UI script");
        free(script);
        return NULL;
    }
    script->definition = definition;
    script->adaptive_callback = js_undefined();
    snprintf(script->script_name, sizeof(script->script_name), "unknown");
    snprintf(script->script_version, sizeof(script->script_version), "unknown");
    xxdebug_script_info info;
    if (xxdebug_script_describe(script_path, &info, NULL, 0u)) {
        snprintf(script->script_name, sizeof(script->script_name), "%s", info.name);
        snprintf(script->script_version, sizeof(script->script_version), "%s", info.version);
        xxdebug_script_info_free(&info);
    }
    script->recording = 1;
    JSCtx *ctx = xxdebug_script_context(definition);
    JSVal global = js_global(ctx);
    JSVal windows = js_new_object(ctx);
    for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); ++i) {
        script->bindings[i] = (action_binding){script, &methods[i]};
        js_def_method(ctx, windows, methods[i].name, record_action, methods[i].required, &script->bindings[i]);
    }
    js_def_method(ctx, windows, "useMemoryRegistry", use_memory_registry, 0, script);
    js_def_method(ctx, windows, "exportRegistry", record_registry_export, 1, script);
    js_def_method(ctx, windows, "extractionManifest", record_extraction_manifest, 4, script);
    js_def_method(ctx, windows, "extractionSelection", record_extraction_selection, 2, script);
    js_def_method(ctx, windows, "arguments", record_arguments, 1, script);
    js_def_method(ctx, windows, "setCheckState", make_check_state_action, 2, script);
    js_def_method(ctx, windows, "requestClose", make_close_action, 1, script);
    js_def_method(ctx, windows, "typeText", make_text_action, 2, script);
    js_set(ctx, global, "WINDOWS", windows);
    js_release(ctx, global);

    const char *detail = NULL;
    int ok = (!script_options || xxdebug_script_set_options(definition, script_options, &detail)) &&
             xxdebug_script_run_file(definition, script_path, &detail);
    if (!ok) put_error(error, error_size, "%s", detail ? detail : "Cannot evaluate the guest UI script");
    else if (!script->count) put_error(error, error_size, "The script did not queue any WINDOWS actions");
    script->recording = 0;
    if (ok && script->count) {
        if (script->actions[script->count - 1u].kind != ACTION_RUN) {
            xxdebug_script_free(definition);
            script->definition = NULL;
        }
        return script;
    }
    cxe_windows_script_close(script);
    return NULL;
}

void cxe_windows_script_configure_registry(const cxe_windows_script *script, guest_options *program, const char *default_file)
{
    if (program->registry_file) return;
    if (script->registry_in_memory) program->registry_in_memory = 1;
    else program->registry_file = default_file;
}

int cxe_windows_script_configure_arguments(cxe_windows_script *script, guest_options *program, char *error, size_t error_size)
{
    if (!script->arguments_set) return 1;
    if (program->argc > 1) {
        put_error(error, error_size, "Guest arguments are already set by the WINDOWS script");
        return 0;
    }
    script->guest_argv[0] = program->path;
    program->argc = script->guest_argc;
    program->argv = script->guest_argv;
    return 1;
}

int cxe_windows_script_is_adaptive_only(const cxe_windows_script *script)
{
    return script->count == 1u && script->actions[0].kind == ACTION_RUN;
}

static int caption_matches(const char *caption, const char *label)
{
    if (strcmp(caption, label) == 0) return 1;
    while (*caption && *label) {
        if (caption[0] == '&' && caption[1]) ++caption;
        if (*caption++ != *label++) return 0;
    }
    return !*caption && !*label;
}

static int visible(const xxemul_windows_gui_object *object)
{
    return (object->flags & XXEMUL_WINDOWS_GUI_VISIBLE) && object->width > 0 && object->height > 0;
}

static int named_window(const xxemul_windows_gui_object *object, const char *title)
{
    return (object->role == XXEMUL_WINDOWS_GUI_ROLE_WINDOW || object->role == XXEMUL_WINDOWS_GUI_ROLE_DIALOG) &&
        visible(object) && caption_matches(object->title, title);
}

static const xxemul_windows_gui_object *find_uuid(const xxemul_windows_gui_object *objects, size_t count, const char *uuid)
{
    for (size_t i = 0; i < count; ++i) if (!strcmp(objects[i].uuid, uuid)) return &objects[i];
    return NULL;
}

static int in_named_window(const xxemul_windows_gui_object *objects, size_t count, const xxemul_windows_gui_object *object,
                           const char *title)
{
    for (size_t depth = 0; depth < count && *object->parent_uuid; ++depth) {
        object = find_uuid(objects, count, object->parent_uuid);
        if (!object) break;
        if (named_window(object, title)) return 1;
    }
    return 0;
}

static int action_target(const xxemul_windows_gui_object *object)
{
    const uint32_t needed = XXEMUL_WINDOWS_GUI_ACTIVE | XXEMUL_WINDOWS_GUI_ENABLED;
    return visible(object) && (object->flags & needed) == needed;
}

static xxemul_status read_snapshot(cxe_windows_script *script, guest_machine *guest, size_t *count)
{
    xxemul_status status = guest_windows_ui_snapshot(guest, script->objects, script->capacity, count);
    if (*count <= script->capacity) return status;
    if (*count > SCRIPT_SNAPSHOT_MAX) return XXEMUL_STATUS_LIMIT_REACHED;
    if (status != XXEMUL_STATUS_OK && status != XXEMUL_STATUS_LIMIT_REACHED) return status;

    xxemul_windows_gui_object *objects = realloc(script->objects, *count * sizeof(*objects));
    if (!objects) return XXEMUL_STATUS_OUT_OF_MEMORY;
    script->objects = objects;
    script->capacity = *count;
    return guest_windows_ui_snapshot(guest, objects, script->capacity, count);
}

static const char *role_name(xxemul_windows_gui_role role)
{
    static const char *const names[] = {
        [XXEMUL_WINDOWS_GUI_ROLE_WINDOW] = "window", [XXEMUL_WINDOWS_GUI_ROLE_DIALOG] = "dialog",
        [XXEMUL_WINDOWS_GUI_ROLE_BUTTON] = "button", [XXEMUL_WINDOWS_GUI_ROLE_EDIT] = "edit",
        [XXEMUL_WINDOWS_GUI_ROLE_LABEL] = "label", [XXEMUL_WINDOWS_GUI_ROLE_LIST] = "list",
        [XXEMUL_WINDOWS_GUI_ROLE_COMBO] = "combo", [XXEMUL_WINDOWS_GUI_ROLE_CHECKBOX] = "checkbox",
        [XXEMUL_WINDOWS_GUI_ROLE_RADIO] = "radio", [XXEMUL_WINDOWS_GUI_ROLE_GROUP] = "group",
        [XXEMUL_WINDOWS_GUI_ROLE_SCROLLBAR] = "scrollbar", [XXEMUL_WINDOWS_GUI_ROLE_CONTROL] = "control"
    };
    return (unsigned)role < sizeof(names) / sizeof(names[0]) && names[role] ? names[role] : "control";
}

static JSVal snapshot_value(JSCtx *ctx, const xxemul_windows_gui_object *objects, size_t count)
{
    JSVal array = js_new_array(ctx);
    for (size_t i = 0; i < count; ++i) {
        const xxemul_windows_gui_object *object = &objects[i];
        JSVal value = js_new_object(ctx);
        js_set(ctx, value, "uuid", js_str(ctx, object->uuid));
        js_set(ctx, value, "parentUuid", js_str(ctx, object->parent_uuid));
        js_set(ctx, value, "title", js_str(ctx, object->title));
        js_set(ctx, value, "className", js_str(ctx, object->class_name));
        js_set(ctx, value, "role", js_str(ctx, role_name(object->role)));
        js_set(ctx, value, "visible", js_bool(visible(object)));
        js_set(ctx, value, "active", js_bool((object->flags & XXEMUL_WINDOWS_GUI_ACTIVE) != 0));
        js_set(ctx, value, "focused", js_bool((object->flags & XXEMUL_WINDOWS_GUI_FOCUSED) != 0));
        js_set(ctx, value, "enabled", js_bool((object->flags & XXEMUL_WINDOWS_GUI_ENABLED) != 0));
        js_set(ctx, value, "defaultButton", js_bool((object->flags & XXEMUL_WINDOWS_GUI_DEFAULT_BUTTON) != 0));
        if (object->flags & XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE)
            js_set(ctx, value, "checkState", js_num((object->flags & XXEMUL_WINDOWS_GUI_INDETERMINATE) ? 2 :
                                                   (object->flags & XXEMUL_WINDOWS_GUI_CHECKED) ? 1 : 0));
        js_set(ctx, value, "controlId", js_num(object->control_id));
        js_set(ctx, value, "x", js_num(object->x));
        js_set(ctx, value, "y", js_num(object->y));
        js_set(ctx, value, "width", js_num(object->width));
        js_set(ctx, value, "height", js_num(object->height));
        js_array_push(ctx, array, value);
    }
    return array;
}

static int snapshot_changed(const cxe_windows_script *script, size_t count)
{
    const uint32_t flags = XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ACTIVE |
                           XXEMUL_WINDOWS_GUI_ENABLED | XXEMUL_WINDOWS_GUI_FOCUSED |
                           XXEMUL_WINDOWS_GUI_DEFAULT_BUTTON | XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE |
                           XXEMUL_WINDOWS_GUI_CHECKED | XXEMUL_WINDOWS_GUI_INDETERMINATE;
    if (!script->has_snapshot || count != script->previous_count) return 1;
    for (size_t i = 0; i < count; ++i) {
        const xxemul_windows_gui_object *current = &script->objects[i], *previous = &script->previous_objects[i];
        if (((current->flags ^ previous->flags) & flags) || current->role != previous->role ||
            current->control_id != previous->control_id ||
            current->x != previous->x || current->y != previous->y ||
            current->width != previous->width || current->height != previous->height ||
            strcmp(current->uuid, previous->uuid) || strcmp(current->parent_uuid, previous->parent_uuid) ||
            strcmp(current->title, previous->title) || strcmp(current->class_name, previous->class_name))
            return 1;
    }
    return 0;
}

static void remember_snapshot(cxe_windows_script *script, size_t count)
{
    xxemul_windows_gui_object *objects = script->objects;
    size_t capacity = script->capacity;
    script->objects = script->previous_objects;
    script->capacity = script->previous_capacity;
    script->previous_objects = objects;
    script->previous_capacity = capacity;
    script->previous_count = count;
    script->has_snapshot = 1;
}

static xxemul_status click_at(guest_machine *guest, const char *uuid, int x, int y)
{
    xxemul_input_event event = {.type = XXEMUL_INPUT_POINTER_ABSOLUTE, .x = x, .y = y};
    xxemul_status status = guest_windows_ui_input(guest, uuid, &event);
    if (status != XXEMUL_STATUS_OK) return status;
    event.type = XXEMUL_INPUT_POINTER_BUTTON;
    event.button = 1u;
    event.pressed = 1u;
    status = guest_windows_ui_input(guest, uuid, &event);
    if (status != XXEMUL_STATUS_OK) return status;
    event.pressed = 0u;
    return guest_windows_ui_input(guest, uuid, &event);
}

static int snapshot_contains_pointer_target(const xxemul_windows_gui_object *objects, size_t count,
                                            const char *uuid, int x, int y)
{
    for (size_t i = 0u; i < count; ++i) {
        const xxemul_windows_gui_object *object = &objects[i];
        if (action_target(object) && (!uuid || !strcmp(object->uuid, uuid)) && x >= object->x && y >= object->y &&
            (int64_t)x < (int64_t)object->x + object->width && (int64_t)y < (int64_t)object->y + object->height)
            return 1;
    }
    return 0;
}

static int find_named_button(cxe_windows_script *script, size_t count, const script_action *action,
                             const xxemul_windows_gui_object **target)
{
    for (size_t i = 0; i < count; ++i) {
        const xxemul_windows_gui_object *object = &script->objects[i];
        /* Superclassed controls such as Delphi TButton appear as generic controls. */
        if ((object->role != XXEMUL_WINDOWS_GUI_ROLE_BUTTON && object->role != XXEMUL_WINDOWS_GUI_ROLE_CONTROL) ||
            !action_target(object) || !caption_matches(object->title, action->control) ||
            !in_named_window(script->objects, count, object, action->title)) continue;
        if (*target) return 0;
        *target = object;
    }
    return 1;
}

static cxe_windows_script_result time_out(cxe_windows_script *script, const script_action *action, char *error, size_t error_size)
{
    switch (action->kind) {
    case ACTION_CLICK:
        put_error(error, error_size, "WINDOWS.click timed out waiting for \"%s\" in \"%s\"", action->control, action->title);
        break;
    case ACTION_WAIT:
        put_error(error, error_size, "WINDOWS.wait timed out waiting for \"%s\"", action->title);
        break;
    case ACTION_CLICK_UUID:
        put_error(error, error_size, "WINDOWS.clickUuid timed out waiting for %s", action->control);
        break;
    case ACTION_CLICK_AT:
        put_error(error, error_size, "WINDOWS.clickAt timed out waiting for raster point (%d, %d)", action->x, action->y);
        break;
    case ACTION_WAIT_EXIT:
        put_error(error, error_size, "WINDOWS.waitExit timed out waiting for guest exit at action %zu", script->next + 1u);
        break;
    case ACTION_RUN:
        put_error(error, error_size, "WINDOWS.run timed out waiting for a guest UI change at action %zu", script->next + 1u);
        break;
    }
    return CXE_WINDOWS_SCRIPT_FAILED;
}

static const char *guest_state_name(guest_result state)
{
    static const char *const names[] = {"running", "waiting", "exited", "failed"};
    return (unsigned)state < sizeof(names) / sizeof(names[0]) ? names[state] : "unknown";
}

static void json_text(char *output, size_t capacity, const char *text)
{
    size_t used = 0;
    if (!capacity) return;
    while (text && *text) {
        unsigned char c = (unsigned char)*text;
        char escaped[7];
        const char *bytes = text;
        size_t source_count = 1, count = 1;
        if (c == '"' || c == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)c;
            bytes = escaped;
            count = 2;
        } else if (c < 0x20u) {
            snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)c);
            bytes = escaped;
            count = 6;
        } else if (c >= 0x80u) {
            count = (c & 0xe0u) == 0xc0u ? 2u : (c & 0xf0u) == 0xe0u ? 3u : (c & 0xf8u) == 0xf0u ? 4u : 1u;
            source_count = count;
        }
        if (used + count >= capacity) break;
        memcpy(output + used, bytes, count);
        used += count;
        text += source_count;
    }
    output[used] = 0;
}

static cxe_windows_script_result run_time_out(cxe_windows_script *script, const char *reason, guest_result state,
                                              uint64_t now, char *error, size_t error_size)
{
    const xxemul_windows_gui_object *objects = script->has_snapshot ? script->previous_objects : script->objects;
    size_t count = script->has_snapshot ? script->previous_count : 0;
    const xxemul_windows_gui_object *active = NULL;
    for (size_t i = 0; i < count; ++i) {
        const xxemul_windows_gui_object *object = &objects[i];
        if ((object->flags & XXEMUL_WINDOWS_GUI_ACTIVE) &&
            (object->role == XXEMUL_WINDOWS_GUI_ROLE_WINDOW || object->role == XXEMUL_WINDOWS_GUI_ROLE_DIALOG)) {
            active = object;
            break;
        }
    }
    char title[160], uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE * 2];
    json_text(title, sizeof(title), active ? active->title : "");
    json_text(uuid, sizeof(uuid), active ? active->uuid : "");
    put_error(error, error_size,
              "WINDOWS.run timeout: {\"reason\":\"%s\",\"action\":%zu,\"elapsedMs\":%llu,"
              "\"inactivityMs\":%llu,\"guestState\":\"%s\",\"lastSnapshot\":{\"objects\":%zu,"
              "\"activeUuid\":\"%s\",\"activeTitle\":\"%s\"}}",
              reason, script->next + 1u, (unsigned long long)(now - script->total_started_ms),
              (unsigned long long)(now - script->started_ms), guest_state_name(state), count, uuid, title);
    return CXE_WINDOWS_SCRIPT_FAILED;
}

static cxe_windows_script_result run_guest_failure(cxe_windows_script *script, const char *detail,
                                                   char *error, size_t error_size)
{
    char escaped[256];
    json_text(escaped, sizeof(escaped), detail ? detail : "");
    put_error(error, error_size,
              "WINDOWS.run failure: {\"reason\":\"guestFailure\",\"action\":%zu,\"guestState\":\"failed\",\"detail\":\"%s\"}",
              script->next + 1u, escaped);
    return CXE_WINDOWS_SCRIPT_FAILED;
}

static cxe_windows_script_result run_adaptive(cxe_windows_script *script, guest_machine *guest, guest_result state,
                                              uint64_t now, int *redraw, char *error, size_t error_size)
{
    const script_action *deadline = &script->actions[script->next];
    if (now - script->total_started_ms >= (unsigned)deadline->total_timeout)
        return run_time_out(script, "total", state, now, error, error_size);

    size_t count = 0;
    int exited = state == GUEST_EXITED;
    int exit_code = exited ? guest_exit_code(guest) : 0;
    if (!exited) {
        xxemul_status status = read_snapshot(script, guest, &count);
        if (status != XXEMUL_STATUS_OK) {
            put_error(error, error_size, "WINDOWS.run could not read the guest UI: %s", xxemul_status_string(status));
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        if (!snapshot_changed(script, count)) {
            if (deadline->timeout && now - script->started_ms >= (unsigned)deadline->timeout)
                return run_time_out(script, "inactivity", state, now, error, error_size);
            return CXE_WINDOWS_SCRIPT_PENDING;
        }
        script->started_ms = now;
    }

    JSCtx *ctx = xxdebug_script_context(script->definition);
    JSVal global = js_global(ctx);
    JSVal args[] = {snapshot_value(ctx, script->objects, count), exited ? js_num(exit_code) : js_undefined()};
    script->registry_directory[0] = 0;
    script->allow_registry_export = exited && exit_code == 0;
    script->allow_manifest_selection = script->allow_registry_export;
    script->in_adaptive_callback = !exited;
    JSVal action = js_call(ctx, script->adaptive_callback, global, 2, args);
    script->in_adaptive_callback = 0;
    script->allow_registry_export = 0;
    script->allow_manifest_selection = 0;
    js_release(ctx, args[0]);
    js_release(ctx, global);
    if (js_has_exception(ctx)) {
        const char *detail = js_error(ctx);
        put_error(error, error_size, "WINDOWS.run callback failed: %s", detail ? detail : "JavaScript exception");
        js_clear_error(ctx);
        js_release(ctx, action);
        return CXE_WINDOWS_SCRIPT_FAILED;
    }

    char uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE];
    int complete = action.tag == JT_BOOL && action.u.b;
    int waiting = js_is_undefined(action);
    int activate = !exited && read_string(action, uuid, sizeof(uuid)) && normalize_uuid(uuid);
    int check_state = 0, set_check_state = 0;
    int request_close = 0, type_text = 0;
    char text[WINDOWS_SCRIPT_TEXT_CAPACITY];
    int x = 0, y = 0, pointer_click = 0;
    char pointer_uuid[XXEMUL_WINDOWS_GUI_UUID_SIZE] = {0};
    if (!exited && action.tag == JT_OBJ) {
        JSVal target_value = js_get(ctx, action, "checkStateUuid");
        JSVal state_value = js_get(ctx, action, "checkState");
        set_check_state = read_string(target_value, uuid, sizeof(uuid)) && normalize_uuid(uuid) &&
            read_integer(ctx, state_value, 0, 2, &check_state);
        js_release(ctx, target_value);
        js_release(ctx, state_value);
        if (!set_check_state) {
            JSVal close_value = js_get(ctx, action, "closeUuid");
            request_close = read_string(close_value, uuid, sizeof(uuid)) && normalize_uuid(uuid);
            js_release(ctx, close_value);
        }
        if (!set_check_state && !request_close) {
            JSVal text_target = js_get(ctx, action, "textUuid");
            JSVal text_value = js_get(ctx, action, "textValue");
            type_text = read_string(text_target, uuid, sizeof(uuid)) && normalize_uuid(uuid) &&
                read_string(text_value, text, sizeof(text)) && text[0];
            js_release(ctx, text_target);
            js_release(ctx, text_value);
        }
        if (!set_check_state && !request_close && !type_text) {
            JSVal x_value = js_get(ctx, action, "clickAtX");
            JSVal y_value = js_get(ctx, action, "clickAtY");
            JSVal uuid_value = js_get(ctx, action, "clickAtUuid");
            pointer_click = read_integer(ctx, x_value, 0, INT_MAX, &x) && read_integer(ctx, y_value, 0, INT_MAX, &y) &&
                (js_is_undefined(uuid_value) || (read_string(uuid_value, pointer_uuid, sizeof(pointer_uuid)) && normalize_uuid(pointer_uuid)));
            js_release(ctx, x_value);
            js_release(ctx, y_value);
            js_release(ctx, uuid_value);
        }
    }
    js_release(ctx, action);
    if (complete) {
        if (script->registry_directory[0]) {
            xxemul_status status = guest_windows_export_registry(guest, script->registry_directory);
            if (status != XXEMUL_STATUS_OK) {
                put_error(error, error_size, "Cannot export Registry.ini to guest directory '%s': %s",
                          script->registry_directory, xxemul_status_string(status));
                return CXE_WINDOWS_SCRIPT_FAILED;
            }
        }
        if (!finish_extraction_manifest(script, guest, state, error, error_size)) return CXE_WINDOWS_SCRIPT_FAILED;
        script->next = script->count;
        return CXE_WINDOWS_SCRIPT_COMPLETE;
    }
    if (exited) {
        put_error(error, error_size, "Guest exited with code %d before the WINDOWS.run callback returned true", exit_code);
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    if (pointer_click) {
        const char *target = pointer_uuid[0] ? pointer_uuid : NULL;
        if (!snapshot_contains_pointer_target(script->objects, count, target, x, y)) {
            put_error(error, error_size, "WINDOWS.clickAt point (%d, %d) is outside the active guest UI", x, y);
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        xxemul_status status = click_at(guest, target, x, y);
        if (status != XXEMUL_STATUS_OK) {
            put_error(error, error_size, "WINDOWS.clickAt could not click (%d, %d): %s", x, y, xxemul_status_string(status));
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        if (redraw) *redraw = 1;
        /* Owner-drawn controls can change their pixels without altering the
         * exposed window tree. Recheck after the guest handles the click. */
        script->has_snapshot = 0;
        return CXE_WINDOWS_SCRIPT_PENDING;
    }
    if (type_text) {
        const xxemul_windows_gui_object *target = find_uuid(script->objects, count, uuid);
        const unsigned needed = XXEMUL_WINDOWS_GUI_ACTIVE | XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
        if (!target || (target->flags & needed) != needed) {
            put_error(error, error_size, "WINDOWS.typeText selected an unavailable guest object %s", uuid);
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        xxemul_status status = guest_windows_ui_type_text(guest, uuid, text);
        if (status != XXEMUL_STATUS_OK) {
            put_error(error, error_size, "WINDOWS.typeText could not type into %s: %s", uuid, xxemul_status_string(status));
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        if (redraw) *redraw = 1;
        script->has_snapshot = 0;
        return CXE_WINDOWS_SCRIPT_PENDING;
    }
    if (request_close) {
        const xxemul_windows_gui_object *window = find_uuid(script->objects, count, uuid);
        const unsigned needed = XXEMUL_WINDOWS_GUI_ACTIVE | XXEMUL_WINDOWS_GUI_VISIBLE | XXEMUL_WINDOWS_GUI_ENABLED;
        if (!window || (window->role != XXEMUL_WINDOWS_GUI_ROLE_WINDOW && window->role != XXEMUL_WINDOWS_GUI_ROLE_DIALOG) ||
            (window->flags & needed) != needed) {
            put_error(error, error_size, "WINDOWS.requestClose selected an unavailable guest window %s", uuid);
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        xxemul_status status = guest_windows_ui_request_close(guest, uuid);
        if (status != XXEMUL_STATUS_OK) {
            put_error(error, error_size, "WINDOWS.requestClose could not close %s: %s", uuid, xxemul_status_string(status));
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        if (redraw) *redraw = 1;
    } else if (activate || set_check_state) {
        const xxemul_windows_gui_object *target = find_uuid(script->objects, count, uuid);
        if (!target || (activate && !action_target(target)) ||
            (set_check_state && !(target->flags & XXEMUL_WINDOWS_GUI_HAS_CHECK_STATE))) {
            put_error(error, error_size, "WINDOWS.run selected an unavailable guest object: %s", uuid);
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        xxemul_status status = activate ? guest_windows_ui_activate(guest, target->uuid) :
            guest_windows_ui_set_check_state(guest, target->uuid, (unsigned)check_state);
        if (status != XXEMUL_STATUS_OK) {
            put_error(error, error_size, "WINDOWS.run could not %s %s: %s", activate ? "activate" : "set check state on", uuid,
                      xxemul_status_string(status));
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
        if (redraw) *redraw = 1;
    } else if (!waiting) {
        put_error(error, error_size, "WINDOWS.run callback must return a guest object UUID, an input action, undefined, or true");
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    remember_snapshot(script, count);
    return CXE_WINDOWS_SCRIPT_PENDING;
}

cxe_windows_script_result cxe_windows_script_update(cxe_windows_script *script, guest_machine *guest, guest_result state,
                                                     unsigned raster_width, unsigned raster_height, int *redraw,
                                                     char *error, size_t error_size)
{
    if (redraw) *redraw = 0;
    if (error && error_size) error[0] = 0;
    if (!script || !guest) {
        const char *detail = guest ? guest_error(guest) : NULL;
        put_error(error, error_size, "Guest UI script cannot continue%s%s", detail && *detail ? ": " : "",
                  detail ? detail : "");
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    if (script->manifest && !cxe_windows_manifest_prepare(script->manifest, guest, error, error_size))
        return CXE_WINDOWS_SCRIPT_FAILED;
    if (state == GUEST_FAILED) {
        const char *detail = guest_error(guest);
        if (script->next < script->count && script->actions[script->next].kind == ACTION_RUN)
            return run_guest_failure(script, detail, error, error_size);
        put_error(error, error_size, "Guest UI script cannot continue%s%s", detail && *detail ? ": " : "",
                  detail ? detail : "");
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    if (script->next == script->count) return CXE_WINDOWS_SCRIPT_COMPLETE;

    uint64_t now;
    if (!current_time(&now)) {
        put_error(error, error_size, "Cannot read the guest UI script clock");
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    if (!script->action_started) {
        script->started_ms = now;
        script->total_started_ms = now;
        script->action_started = 1;
    }

    const script_action *action = &script->actions[script->next];
    if (action->kind == ACTION_RUN) return run_adaptive(script, guest, state, now, redraw, error, error_size);
    int matched = 0;
    int clicked = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (state == GUEST_EXITED) {
        int code = guest_exit_code(guest);
        if (action->kind == ACTION_WAIT_EXIT && code == action->exit_code) matched = 1;
        else {
            if (action->kind == ACTION_WAIT_EXIT)
                put_error(error, error_size, "Guest exited with code %d, expected %d", code, action->exit_code);
            else
                put_error(error, error_size, "Guest exited with code %d before WINDOWS.%s at action %zu", code,
                          methods[action->kind].name, script->next + 1u);
            return CXE_WINDOWS_SCRIPT_FAILED;
        }
    } else if (action->kind == ACTION_CLICK_AT) {
        if ((unsigned)action->x < raster_width && (unsigned)action->y < raster_height) {
            status = click_at(guest, NULL, action->x, action->y);
            matched = clicked = status == XXEMUL_STATUS_OK;
        }
    } else if (action->kind != ACTION_WAIT_EXIT) {
        size_t count = 0;
        status = read_snapshot(script, guest, &count);
        if (status == XXEMUL_STATUS_OK) {
            const xxemul_windows_gui_object *target = NULL;
            switch (action->kind) {
            case ACTION_WAIT:
                for (size_t i = 0; i < count && !matched; ++i) matched = named_window(&script->objects[i], action->title);
                break;
            case ACTION_CLICK_UUID:
                target = find_uuid(script->objects, count, action->control);
                if (target && !action_target(target)) target = NULL;
                break;
            case ACTION_CLICK:
                if (!find_named_button(script, count, action, &target)) {
                    put_error(error, error_size, "Multiple enabled controls named \"%s\" in \"%s\"", action->control, action->title);
                    return CXE_WINDOWS_SCRIPT_FAILED;
                }
                break;
            default:
                break;
            }
            if (target) {
                status = guest_windows_ui_activate(guest, target->uuid);
                matched = clicked = status == XXEMUL_STATUS_OK;
            }
        }
    }
    if (status != XXEMUL_STATUS_OK) {
        put_error(error, error_size, "WINDOWS.%s at action %zu failed: %s", methods[action->kind].name,
                  script->next + 1u, xxemul_status_string(status));
        return CXE_WINDOWS_SCRIPT_FAILED;
    }
    if (matched) {
        ++script->next;
        script->action_started = 0;
        if (redraw && clicked) *redraw = 1;
        if (!clicked && script->next == script->count) {
            if (!finish_extraction_manifest(script, guest, state, error, error_size)) return CXE_WINDOWS_SCRIPT_FAILED;
            return CXE_WINDOWS_SCRIPT_COMPLETE;
        }
    } else if (now - script->started_ms >= (unsigned)action->timeout) {
        return time_out(script, action, error, error_size);
    }
    return CXE_WINDOWS_SCRIPT_PENDING;
}

void cxe_windows_script_close(cxe_windows_script *script)
{
    if (!script) return;
    if (script->definition) {
        js_release(xxdebug_script_context(script->definition), script->adaptive_callback);
        xxdebug_script_free(script->definition);
    }
    free(script->objects);
    free(script->previous_objects);
    cxe_windows_manifest_clear(script->manifest);
    free(script);
}

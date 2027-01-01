/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "retro_frontend.h"

#include <xxdebugscript/xxdebugscript.h>
#ifdef CX_RETRO_DEBUG_TARGET
#include <xxdebugscript/xxdebugscript_xxemul.h>
#endif
#if !defined(CX_RETRO_DEBUG_TARGET) || defined(CX_RETRO_DOS)
#include <xxfclib/js/xx_js.h>
#endif
#ifndef CX_RETRO_DEBUG_TARGET
#include <math.h>
#endif
#ifdef CX_NATIVE_WINDOWS
#include "windows_script.h"
#include "windows_manifest.h"
#endif

#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#elif defined(CX_NATIVE_WINDOWS)
#include <time.h>
#endif

static void script_output(void *context, int stream, const void *bytes, size_t size)
{
    FILE *output = stream == 2 ? stderr : stdout;
    (void)context;
    fwrite(bytes, 1, size, output);
    fflush(output);
}

#ifndef CX_RETRO_DEBUG_TARGET
typedef struct script_guest {
    guest_machine *machine;
    guest_result state;
    size_t remaining;
    int limited;
} script_guest;

static JSVal run_guest(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    size_t budget = guest->limited ? guest->remaining : 100000000u;
    (void)self;
    if (argc > 1) return js_throw(js, "GUEST.run expects at most one instruction count");
    if (argc == 1) {
        double count = js_to_number(js, argv[0]);
        if (!isfinite(count) || count != floor(count) || count < 1 || count > 100000000)
            return js_throw(js, "GUEST.run requires an instruction count of 1 through 100000000");
        if ((size_t)count < budget) budget = (size_t)count;
    }
    while (budget && guest->state <= GUEST_WAITING) {
        uint64_t executed = 0;
        size_t batch = budget < RETRO_BATCH ? budget : RETRO_BATCH;
        guest->state = guest_run(guest->machine, batch, &executed);
        if (executed > batch) return js_throw(js, "Guest exceeded the requested instruction batch");
        if (guest->limited) guest->remaining -= (size_t)executed;
        budget -= (size_t)executed;
        if (guest->state != GUEST_RUNNING || !executed) break;
    }
    if (guest->state == GUEST_FAILED) return js_throw(js, "%s", guest_error(guest->machine));
    if (guest->state == GUEST_EXITED) return js_str(js, "exited");
    if (guest->limited && !guest->remaining) return js_throw(js, "Guest instruction limit reached");
    return js_str(js, guest->state == GUEST_WAITING ? "waiting" : "running");
}

static JSVal key_guest(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    (void)self;
    if (argc != 1) return js_throw(js, "GUEST.key expects one byte");
    double key = js_to_number(js, argv[0]);
    if (!isfinite(key) || key != floor(key) || key < 1 || key > 255)
        return js_throw(js, "GUEST.key requires a byte from 1 through 255");
    return js_bool(guest->state <= GUEST_WAITING && retro_forward_key(guest->machine, (uint8_t)key, 0));
}

static JSVal guest_status(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    (void)self;
    (void)argv;
    if (argc) return js_throw(js, "GUEST.exitCode expects no arguments");
    return guest->state == GUEST_EXITED ? js_int(guest_exit_code(guest->machine)) : js_undefined();
}

#ifdef CX_NATIVE_WIN16
static JSVal guest_dialog(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    xxemul_win16_dialog dialog;
    (void)self;
    (void)argv;
    if (argc) return js_throw(js, "GUEST.dialog expects no arguments");
    if (!guest_win16_dialog(guest->machine, &dialog)) return js_undefined();
    JSVal result = js_new_object(js);
    js_set(js, result, "caption", js_str(js, dialog.caption));
    js_set(js, result, "text", js_str(js, dialog.text));
    js_set(js, result, "buttons", js_int((int)dialog.buttons));
    js_set(js, result, "defaultButton", js_int(dialog.default_button));
    return result;
}

static JSVal guest_resource_dialog(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    xxemul_win16_resource_dialog dialog;
    (void)self;
    (void)argv;
    if (argc) return js_throw(js, "GUEST.resourceDialog expects no arguments");
    if (!guest_win16_resource_dialog(guest->machine, &dialog)) return js_undefined();

    JSVal controls = js_new_array(js);
    for (uint16_t i = 0; i < dialog.control_count; ++i) {
        xxemul_win16_dialog_control control;
        if (!guest_win16_dialog_control(guest->machine, i, &control)) {
            js_release(js, controls);
            return js_throw(js, "Cannot read Win16 resource dialog control %u", (unsigned)i);
        }
        JSVal value = js_new_object(js);
        js_set(js, value, "id", js_int(control.id));
        js_set(js, value, "classAtom", js_int(control.class_atom));
        js_set(js, value, "enabled", js_bool(control.enabled != 0));
        js_set(js, value, "visible", js_bool(control.visible != 0));
        js_set(js, value, "x", js_int(control.x));
        js_set(js, value, "y", js_int(control.y));
        js_set(js, value, "width", js_int(control.width));
        js_set(js, value, "height", js_int(control.height));
        js_set(js, value, "text", js_str(js, control.text));
        js_array_push(js, controls, value);
    }
    JSVal result = js_new_object(js);
    js_set(js, result, "resourceId", js_int(dialog.resource_id));
    js_set(js, result, "caption", js_str(js, dialog.caption));
    js_set(js, result, "controls", controls);
    return result;
}

static int dialog_control_id(JSCtx *js, JSVal value, uint16_t *id)
{
    if (value.tag != JT_NUM) return 0;
    double number = js_to_number(js, value);
    if (!(number >= 0 && number <= UINT16_MAX) || (uint16_t)number != number) return 0;
    *id = (uint16_t)number;
    return 1;
}

static JSVal guest_click(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    uint16_t id;
    (void)self;
    if (argc != 1 || !dialog_control_id(js, argv[0], &id))
        return js_throw(js, "GUEST.click expects one Win16 control ID");
    return js_bool(guest->state <= GUEST_WAITING && guest_win16_dialog_click(guest->machine, id) == XXEMUL_STATUS_OK);
}

static JSVal guest_click_at(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    uint16_t index, x, y;
    (void)self;
    if (argc != 3 || !dialog_control_id(js, argv[0], &index) || !dialog_control_id(js, argv[1], &x) ||
        !dialog_control_id(js, argv[2], &y)) return js_throw(js, "GUEST.clickAt expects a control index and two client coordinates");
    return js_bool(guest->state <= GUEST_WAITING && guest_win16_dialog_click_at(guest->machine, index, x, y) == XXEMUL_STATUS_OK);
}

static JSVal guest_set_text(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    char text[sizeof(((xxemul_win16_dialog_control *)0)->text)];
    uint16_t id;
    (void)self;
    if (argc != 2 || !dialog_control_id(js, argv[0], &id) || argv[1].tag != JT_STR)
        return js_throw(js, "GUEST.setText expects a Win16 control ID and text string");
    size_t length = js_str_len(argv[1]);
    const char *value = js_str_data(argv[1]);
    if (!value || length >= sizeof(text) || memchr(value, 0, length))
        return js_throw(js, "GUEST.setText requires a string shorter than %u bytes without NUL", (unsigned)sizeof(text));
    memcpy(text, value, length);
    text[length] = 0;
    return js_bool(guest->state <= GUEST_WAITING && guest_win16_dialog_set_text(guest->machine, id, text) == XXEMUL_STATUS_OK);
}

static JSVal guest_check_state(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    uint16_t id, state;
    (void)self;
    if (argc != 1 || !dialog_control_id(js, argv[0], &id))
        return js_throw(js, "GUEST.checkState expects one Win16 control ID");
    return guest_win16_dialog_check_state(guest->machine, id, &state) ? js_int(state) : js_undefined();
}

static JSVal guest_list_items(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    uint16_t id;
    (void)self;
    if (argc != 1 || !dialog_control_id(js, argv[0], &id))
        return js_throw(js, "GUEST.listItems expects one Win16 listbox ID");
    JSVal result = js_new_array(js);
    for (unsigned row = 0u; row <= UINT16_MAX; ++row) {
        int selected;
        const char *text = guest_win16_dialog_list_item(guest->machine, id, (uint16_t)row, &selected);
        if (!text) break;
        JSVal item = js_new_object(js);
        js_set(js, item, "text", js_str(js, text));
        js_set(js, item, "selected", js_bool(selected));
        js_array_push(js, result, item);
    }
    return result;
}

static JSVal guest_select(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    script_guest *guest = context;
    uint16_t id;
    (void)self;
    if (argc != 2 || !dialog_control_id(js, argv[0], &id) || argv[1].tag != JT_STR)
        return js_throw(js, "GUEST.select expects a Win16 listbox ID and item text");
    const char *text = js_str_data(argv[1]);
    size_t length = js_str_len(argv[1]);
    if (!text || memchr(text, 0, length))
        return js_throw(js, "GUEST.select requires item text without NUL");
    return js_bool(guest->state <= GUEST_WAITING && guest_win16_dialog_select(guest->machine, id, text) == XXEMUL_STATUS_OK);
}
#endif

static xxdebug_script *open_automation(const char *path, script_guest *guest)
{
    xxdebug_script *script = xxdebug_script_new_automation(path);
    if (!script) return NULL;
    JSCtx *js = xxdebug_script_context(script);
    JSVal global = js_global(js), object = js_new_object(js);
    js_def_method(js, object, "run", run_guest, 1, guest);
    js_def_method(js, object, "key", key_guest, 1, guest);
    js_def_method(js, object, "exitCode", guest_status, 0, guest);
#ifdef CX_NATIVE_WIN16
    js_def_method(js, object, "dialog", guest_dialog, 0, guest);
    js_def_method(js, object, "resourceDialog", guest_resource_dialog, 0, guest);
    js_def_method(js, object, "click", guest_click, 1, guest);
    js_def_method(js, object, "clickAt", guest_click_at, 3, guest);
    js_def_method(js, object, "checkState", guest_check_state, 1, guest);
    js_def_method(js, object, "listItems", guest_list_items, 1, guest);
    js_def_method(js, object, "setText", guest_set_text, 2, guest);
    js_def_method(js, object, "select", guest_select, 2, guest);
#endif
    js_set(js, global, "GUEST", object);
    js_release(js, global);
    return script;
}
#endif

#if defined(CX_RETRO_DOS) && defined(CX_RETRO_DEBUG_TARGET)
static JSVal key_dos_debug_guest(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    (void)self;
    const char *usage = "DEBUGGER.key expects an ASCII byte and an optional DOS scan byte";
    if (argc < 1 || argc > 2 || argv[0].tag != JT_NUM || (argc == 2 && argv[1].tag != JT_NUM)) return js_throw(js, "%s", usage);
    double ascii = js_to_number(js, argv[0]);
    double scan = argc == 2 ? js_to_number(js, argv[1]) : 0;
    if (!(ascii >= 0 && ascii <= 255 && scan >= 0 && scan <= 255) || ascii != (uint8_t)ascii || scan != (uint8_t)scan)
        return js_throw(js, "%s", usage);
    return js_bool(retro_forward_key(context, (uint8_t)ascii, (uint8_t)scan));
}

static JSVal dos_debug_select_floppy(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    (void)self;
    if (argc != 2 || argv[0].tag != JT_NUM || argv[1].tag != JT_NUM)
        return js_throw(js, "DEBUGGER.selectFloppy expects a drive index and one-based disk number");
    double drive = js_to_number(js, argv[0]), disk = js_to_number(js, argv[1]);
    if ((drive != 0 && drive != 1) || !(disk >= 1 && disk <= GUEST_MAX_FLOPPY_MEDIA) || disk != (unsigned)disk)
        return js_throw(js, "Invalid DOS floppy drive or disk number");
    return js_bool(guest_select_floppy(context, (unsigned)drive, (unsigned)disk));
}

static JSVal dos_debug_exit_code(JSCtx *js, JSVal self, int argc, JSVal *argv, void *context)
{
    (void)self;
    (void)argv;
    if (argc) return js_throw(js, "DEBUGGER.exitCode expects no arguments");
    int status = xxdebug_script_exit_code(context);
    return status < 0 ? js_undefined() : js_int(status);
}

static void install_dos_debugger_methods(xxdebug_script *script, guest_machine *guest)
{
    JSCtx *js = xxdebug_script_context(script);
    JSVal global = js_global(js), debugger = js_get(js, global, "DEBUGGER");
    js_def_method(js, debugger, "key", key_dos_debug_guest, 1, guest);
    js_def_method(js, debugger, "selectFloppy", dos_debug_select_floppy, 2, guest);
    js_def_method(js, debugger, "exitCode", dos_debug_exit_code, 0, script);
    js_release(js, debugger);
    js_release(js, global);
}
#endif

int retro_script_run(const retro_options *options)
{
    char message[512] = {0};
    const char *error = NULL;
    int exit_code = -1;
    guest_machine *guest = guest_open(&options->guest, script_output, NULL, message, sizeof(message));
    if (!guest) {
        fprintf(stderr, CX_RETRO_NAME ": %s\n", message);
        return 2;
    }
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_debug_manifest reporting = {guest, NULL};
#endif
#ifdef CX_RETRO_DEBUG_TARGET
    xxemul_image_format format;
    uint64_t entry;
    xxemul *emulator = guest_debug_target(guest, &format, &entry);
    xxdebug_script *script = xxdebug_script_new_emul_process(emulator, options->guest.path, format, entry, options->max_steps);
    if (script) {
        xxdebug_script_set_launch(script, format, XXDEBUGSCRIPT_LAUNCH_CAPTURE_OUTPUT, 0, NULL, NULL);
#ifdef CX_NATIVE_WINDOWS
        cxe_windows_debug_manifest_install(&reporting, script);
#endif
#ifdef CX_RETRO_DOS
        install_dos_debugger_methods(script, guest);
#endif
    }
#else
    script_guest target = {guest, GUEST_RUNNING, options->max_steps, options->max_steps != 0};
    xxdebug_script *script = open_automation(options->guest.path, &target);
#endif
    int ok = script && (!options->script_options || xxdebug_script_set_options(script, options->script_options, &error)) &&
             xxdebug_script_run_file(script, options->script_path, &error);
#ifdef CX_NATIVE_WINDOWS
    if (ok && !cxe_windows_debug_manifest_finish(&reporting, script, message, sizeof(message))) {
        error = message;
        ok = 0;
    }
#endif
    if (!ok) {
        fprintf(stderr, CX_RETRO_NAME ": %s: %s\n", options->script_path, error ? error : "cannot initialize script");
    } else {
#ifdef CX_RETRO_DEBUG_TARGET
        exit_code = xxdebug_script_exit_code(script);
#ifdef CX_NATIVE_WINDOWS
        if (reporting.manifest && reporting.manifest->checkpoint) exit_code = -1;
#endif
#else
        if (target.state == GUEST_EXITED) exit_code = guest_exit_code(guest);
#endif
        if (exit_code >= 0) fprintf(stderr, "Guest exited with status %d\n", exit_code);
    }
    xxdebug_script_free(script);
#ifdef CX_NATIVE_WINDOWS
    cxe_windows_manifest_clear(reporting.manifest);
#endif
#ifdef CX_RETRO_GUEST_CPU
    if (guest && guest_cpu(guest)) (void)xxemul_flush_output(guest_cpu(guest));
#endif
    guest_close(guest);
    return ok ? 0 : 2;
}

#ifdef CX_NATIVE_WINDOWS
int retro_windows_script_run(const retro_options *options)
{
    char error[512] = {0};
    cxe_windows_script *script = cxe_windows_script_open(options->ui_script_path, options->script_options, error, sizeof(error));
    if (!script) {
        fprintf(stderr, CX_RETRO_NAME ": %s\n", error);
        return 2;
    }
    guest_options program = options->guest;
    if (!cxe_windows_script_configure_arguments(script, &program, error, sizeof(error))) {
        fprintf(stderr, CX_RETRO_NAME ": %s\n", error);
        cxe_windows_script_close(script);
        return 2;
    }
    cxe_windows_script_configure_registry(script, &program, options->default_registry_file);
    program.enable_display = 1;
#if defined(CX_RETRO_DOS) || defined(CX_RETRO_UNIVERSAL)
    /* A scripted display run gets the universal pointer too (DOS INT 33h). */
    program.enable_pointer = 1;
#endif
    guest_machine *guest = guest_open(&program, script_output, NULL, error, sizeof(error));
    xxemul_devices *devices = guest ? xxemul_devices_create() : NULL;
    if (guest && !devices) snprintf(error, sizeof(error), "Cannot create the guest display driver");
    if (devices) xxemul_devices_set_caps(devices, guest_device_caps(guest));

    int result = 2, refresh = 1;
    /* A pure WINDOWS.run callback reads guest objects and activates UUIDs.
     * Keep the display driver active and skip its host raster output. */
    const int publish_frames = !cxe_windows_script_is_adaptive_only(script);
    unsigned width = GUEST_VGA_WIDTH, height = GUEST_VGA_HEIGHT;
    size_t remaining = options->max_steps;
    guest_result state = GUEST_RUNNING;
    while (devices) {
        if (publish_frames && refresh && state < GUEST_EXITED) {
            xxemul_video_frame frame;
            xxemul_status video = guest_publish_video(guest, devices);
            if (video == XXEMUL_STATUS_OK && xxemul_devices_get_frame(devices, &frame)) {
                video = xxemul_video_frame_output_size(&frame, &width, &height);
            } else if (video == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) {
                width = GUEST_VGA_WIDTH;
                height = GUEST_VGA_HEIGHT;
            }
            if (video != XXEMUL_STATUS_OK && video != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) {
                snprintf(error, sizeof(error), "Guest display driver: %s", xxemul_status_string(video));
                break;
            }
        }
        int redraw = 0;
        cxe_windows_script_result update = cxe_windows_script_update(script, guest, state, width, height,
                                                                     &redraw, error, sizeof(error));
        if (update != CXE_WINDOWS_SCRIPT_PENDING) {
            result = update == CXE_WINDOWS_SCRIPT_COMPLETE ? 0 : 2;
            break;
        }
        if (state >= GUEST_EXITED) {
            snprintf(error, sizeof(error), "Guest stopped before the UI script finished");
            break;
        }
        uint64_t executed = 0;
        size_t batch = remaining && remaining < RETRO_BATCH ? remaining : RETRO_BATCH;
        guest_result before = state;
        state = guest_run(guest, batch, &executed);
        refresh = redraw || executed != 0 || state != before;
        if (options->max_steps) {
            remaining -= (size_t)executed;
            if (!remaining && state <= GUEST_WAITING) {
                snprintf(error, sizeof(error), "Guest instruction limit reached");
                break;
            }
        }
        if (state == GUEST_WAITING && !executed && !redraw) {
#ifdef _WIN32
            Sleep(5);
#else
            const struct timespec delay = {0, 5000000L};
            nanosleep(&delay, NULL);
#endif
        }
    }
    if (result) fprintf(stderr, CX_RETRO_NAME ": %s\n", *error ? error : "Windows UI script failed");
    xxemul_devices_destroy(devices);
#ifdef CX_RETRO_GUEST_CPU
    if (guest && guest_cpu(guest)) (void)xxemul_flush_output(guest_cpu(guest));
#endif
    if (guest) guest_close(guest);
    cxe_windows_script_close(script);
    return result;
}
#endif


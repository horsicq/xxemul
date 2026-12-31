/* SPDX-License-Identifier: MIT */
#ifndef CXE_WINDOWS_SCRIPT_H
#define CXE_WINDOWS_SCRIPT_H

#include "guest_machine.h"

typedef struct cxe_windows_script cxe_windows_script;
struct xxdebug_script;

/* The --script host owns the guest and keeps this binding alive through
 * script teardown. A stopped guest needs an explicit extraction checkpoint. */
typedef struct cxe_windows_debug_manifest {
    guest_machine *guest;
    struct cxe_windows_manifest *manifest;
} cxe_windows_debug_manifest;

void cxe_windows_debug_manifest_install(cxe_windows_debug_manifest *binding, struct xxdebug_script *script);
int cxe_windows_debug_manifest_finish(cxe_windows_debug_manifest *binding, struct xxdebug_script *script,
                                      char *error, size_t error_size);

typedef enum cxe_windows_script_result {
    CXE_WINDOWS_SCRIPT_PENDING,
    CXE_WINDOWS_SCRIPT_COMPLETE,
    CXE_WINDOWS_SCRIPT_FAILED
} cxe_windows_script_result;

/* Evaluate init() to record WINDOWS actions before guest execution.
 * Terminal WINDOWS.run(callback[, inactivityMs[, totalMs]]) keeps the script context alive.
 * It calls callback(objects, exitCode) on the first snapshot, each observable
 * change, and guest exit. Each object has uuid, parentUuid, title, className,
 * lowercase role, visible, active, enabled, focused, defaultButton, controlId,
 * x, y, width and height. On exit,
 * objects is empty and exitCode is the guest code. It is undefined while
 * running. Return an active, visible, enabled object's UUID to click it,
 * WINDOWS.setCheckState(uuid, state) to set a stock button's check state,
 * WINDOWS.clickAt(x, y[, uuid]) to click a point in the active guest UI,
 * undefined to wait for change, or true to complete. Throw to fail. The
 * Inactivity measures time between different guest UI snapshots; zero disables
 * that check. Total bounds the whole action, including guest waits. Omitting
 * total preserves the legacy behavior by using the inactivity value for both.
 * WINDOWS.exportRegistry(guestDirectory) can request a Registry.ini export
 * once from a callback at guest exit 0. The export runs if it returns true.
 * WINDOWS.extractionManifest(hostReport, freshHostOutput, freshGuestDirectory,
 * requiredRelativePaths) opts into journaled extraction and a JSON report.
 * Scripts pass their observed destination and selected component names to
 * WINDOWS.extractionSelection(directory, components) at successful guest exit.
 * Expected payloads are checked before the fresh output is published. */
cxe_windows_script *cxe_windows_script_open(const char *script_path, const char *script_options, char *error, size_t error_size);
void cxe_windows_script_configure_registry(const cxe_windows_script *script, guest_options *program, const char *default_file);
int cxe_windows_script_configure_arguments(cxe_windows_script *script, guest_options *program, char *error, size_t error_size);
int cxe_windows_script_is_adaptive_only(const cxe_windows_script *script);

/* Call between guest batches. A click always yields back to the guest before
 * the next action. All timeouts are measured using a monotonic wall clock. */
cxe_windows_script_result cxe_windows_script_update(cxe_windows_script *script, guest_machine *guest, guest_result state,
                                                     unsigned raster_width, unsigned raster_height, int *redraw,
                                                     char *error, size_t error_size);
void cxe_windows_script_close(cxe_windows_script *script);

#endif

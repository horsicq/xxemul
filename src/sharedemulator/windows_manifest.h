/* SPDX-License-Identifier: MIT */
#ifndef CXE_WINDOWS_MANIFEST_H
#define CXE_WINDOWS_MANIFEST_H

#include "guest_machine.h"

#include <stddef.h>

#define CXE_MANIFEST_PATH_SIZE 2048
#define CXE_MANIFEST_GUEST_PATH_SIZE 1024

typedef struct cxe_manifest_string_list {
    char **items;
    size_t count;
} cxe_manifest_string_list;

typedef struct cxe_manifest_registry cxe_manifest_registry;

typedef struct cxe_windows_manifest {
    int enabled, prepared, selected;
    int debugger, checkpoint;
    char report_path[CXE_MANIFEST_PATH_SIZE];
    char output_path[CXE_MANIFEST_PATH_SIZE];
    char guest_directory[CXE_MANIFEST_GUEST_PATH_SIZE];
    char script_name[256];
    char script_version[128];
    cxe_manifest_string_list required;
    cxe_manifest_string_list components;
    cxe_manifest_registry *registry; /* as it was before the guest ran */
} cxe_windows_manifest;

void cxe_windows_manifest_clear(cxe_windows_manifest *manifest);
int cxe_windows_manifest_configure(cxe_windows_manifest *manifest, const char *report_path, const char *output_path,
                                   const char *guest_directory, const char *const *required, size_t required_count,
                                   const char *script_name, const char *script_version, char *error, size_t error_size);
int cxe_windows_manifest_select(cxe_windows_manifest *manifest, const char *guest_directory,
                                const char *const *components, size_t component_count, char *error, size_t error_size);
int cxe_windows_manifest_prepare(cxe_windows_manifest *manifest, guest_machine *guest, char *error, size_t error_size);
int cxe_windows_manifest_finish(cxe_windows_manifest *manifest, guest_machine *guest, int exit_code,
                                char *error, size_t error_size);

#endif

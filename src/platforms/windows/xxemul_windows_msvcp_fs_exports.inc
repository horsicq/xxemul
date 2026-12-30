/* The filesystem ABI uses stdcall on x86, including its 8-byte results. */
#define WIN_MSVCP_FS_EXPORTS(X) \
    X(FULL_PATH, get_full_path_name, 12, 3) \
    X(OPEN_HANDLE, open_handle, 16, 4) \
    X(CLOSE_HANDLE, close_handle, 4, 1) \
    X(HANDLE_ATTRIBUTES, get_file_attributes_by_handle, 8, 2) \
    X(FINAL_PATH, get_final_path_name_by_handle, 16, 4) \
    X(COPY, copy_file, 12, 3) \
    X(ITERATOR_OPEN, directory_iterator_open, 12, 3) \
    X(ITERATOR_CLOSE, directory_iterator_close, 4, 1) \
    X(STATS, get_stats, 16, 4) \
    X(ITERATOR_ADVANCE, directory_iterator_advance, 8, 2) \
    X(CODE_PAGE, code_page, 0, 0) \
    X(NARROW_TO_WIDE, convert_narrow_to_wide, 20, 5) \
    X(WIDE_TO_NARROW, convert_wide_to_narrow, 20, 5) \
    X(WIDE_TO_NARROW_REPLACE, convert_wide_to_narrow_replace_chars, 20, 5) \
    X(EQUIVALENT, equivalent, 8, 2) \
    X(SET_WRITE_TIME, set_last_write_time, 12, 2) \
    X(PERMISSIONS, change_permissions, 12, 3) \
    X(TEMP_PATH, get_temp_path, 4, 1) \
    X(CURRENT_PATH, get_current_path, 8, 2) \
    X(SET_CURRENT_PATH, set_current_path, 4, 1) \
    X(CREATE_DIRECTORY_LINK, create_directory_symbolic_link, 8, 2) \
    X(CREATE_HARD_LINK, create_hard_link, 8, 2) \
    X(CREATE_FILE_LINK, create_symbolic_link, 8, 2) \
    X(READ_REPARSE, read_reparse_data_buffer, 12, 3) \
    X(WRITE_REPARSE, write_reparse_data_buffer, 8, 2) \
    X(IS_JUNCTION, is_junction_from_reparse_data_buffer, 4, 1) \
    X(READ_REPARSE_NAME, read_name_from_reparse_data_buffer, 12, 3) \
    X(CREATE_DIRECTORY, create_directory, 4, 1) \
    X(CREATE_DIRECTORY_TEMPLATE, create_directory_template, 8, 2) \
    X(REMOVE, remove, 4, 1) \
    X(RENAME, rename, 8, 2) \
    X(RESIZE, resize_file, 12, 2) \
    X(SPACE, space, 16, 4) \
    X(FILE_ID, get_file_id, 8, 2)

enum win_msvcp_fs_operation {
#define WIN_MSVCP_FS_ENUM(op, name, bytes, words) WIN_FS_##op,
    WIN_MSVCP_FS_EXPORTS(WIN_MSVCP_FS_ENUM)
#undef WIN_MSVCP_FS_ENUM
};

typedef struct win_msvcp_fs_export {
    const char *name, *decorated;
    enum win_msvcp_fs_operation operation;
    uint8_t words32, words64;
} win_msvcp_fs_export;

static const win_msvcp_fs_export win_msvcp_fs_exports[] = {
#define WIN_MSVCP_FS_ENTRY(op, name, bytes, words) \
    {"__std_fs_" #name, "___std_fs_" #name "@" #bytes, WIN_FS_##op, (bytes) / 4u, (words)},
    WIN_MSVCP_FS_EXPORTS(WIN_MSVCP_FS_ENTRY)
#undef WIN_MSVCP_FS_ENTRY
};
#undef WIN_MSVCP_FS_EXPORTS

static const win_msvcp_fs_export *win_msvcp_fs_export_of(const win_api *api)
{
    if (api->cpp_ready) return (const win_msvcp_fs_export *)api->cpp_files;
    if (api->name[0] != '_' || !win_msvcp_module(api->module)) return NULL;
    if (!win_prefix(api->name, "__std_fs_") && !win_prefix(api->name, "___std_fs_")) return NULL;
    for (size_t i = 0u; i < sizeof(win_msvcp_fs_exports) / sizeof(*win_msvcp_fs_exports); ++i) {
        const win_msvcp_fs_export *entry = &win_msvcp_fs_exports[i];
        if (!strcmp(api->name, entry->name) || (api->abi_x86_32 && !strcmp(api->name, entry->decorated))) return entry;
    }
    return NULL;
}

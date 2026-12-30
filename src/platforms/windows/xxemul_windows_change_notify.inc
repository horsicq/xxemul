/* A change notification is a manual-reset event. Guest filesystem operations
   signal it at commit time, so a change between the registration and first
   wait is retained. FindNextChangeNotification rearms it. */
static void win_change_notify(xxemul_windows *p, const char *path, uint32_t mask)
{
    if (!p->change_notifications || !path || !*path) return;
    for (size_t i = 0u; i < WIN_MAX_HANDLES; ++i) {
        win_handle *watch = &p->handles[i];
        if (!watch->references || watch->kind != WIN_HANDLE_EVENT || watch->signaled ||
            !(watch->change_filter & mask)) continue;
        const char *tail = xxemul_host_path_relative(watch->file_path, path);
        if (!tail || !*tail || (!watch->change_subtree && strpbrk(tail, "/\\"))) continue;
        watch->signaled = 1u;
    }
}

static void win_change_committed(xxemul_windows *p, const char *path, xxemul_windows_scratch_operation operation,
                                  const char *related)
{
    if (!p->change_notifications || !path || !*path) return;
    switch (operation) {
    case XXEMUL_WINDOWS_SCRATCH_CREATE: win_change_notify(p, path, 0x41u); break; /* FILE_NAME | CREATION */
    case XXEMUL_WINDOWS_SCRATCH_DELETE:
        if (!related) win_change_notify(p, path, 1u);
        break;
    case XXEMUL_WINDOWS_SCRATCH_RENAME: {
        uint32_t mask = xxemul_host_path_kind(path) == 2 ? 2u : 1u;
        win_change_notify(p, related, mask);
        win_change_notify(p, path, mask);
        break;
    }
    case XXEMUL_WINDOWS_SCRATCH_WRITE: win_change_notify(p, path, 0x18u); break; /* SIZE | LAST_WRITE */
    case XXEMUL_WINDOWS_SCRATCH_METADATA: win_change_notify(p, path, 0x74u); break;
    case XXEMUL_WINDOWS_SCRATCH_MKDIR: win_change_notify(p, path, 0x42u); break;
    case XXEMUL_WINDOWS_SCRATCH_RMDIR: win_change_notify(p, path, 2u); break;
    default: break;
    }
}

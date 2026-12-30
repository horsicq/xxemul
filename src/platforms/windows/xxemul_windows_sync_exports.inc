typedef enum win_windows_sync_op {
    WIN_WINDOWS_SYNC_NONE,
    WIN_WINDOWS_ONCE_INIT,
    WIN_WINDOWS_ONCE_BEGIN,
    WIN_WINDOWS_ONCE_EXECUTE,
    WIN_WINDOWS_ONCE_COMPLETE,
    WIN_WINDOWS_BARRIER_INIT,
    WIN_WINDOWS_BARRIER_ENTER,
    WIN_WINDOWS_BARRIER_DELETE,
    WIN_WINDOWS_SRW_INIT,
    WIN_WINDOWS_SRW_ACQUIRE_EXCLUSIVE,
    WIN_WINDOWS_SRW_ACQUIRE_SHARED,
    WIN_WINDOWS_SRW_TRY_EXCLUSIVE,
    WIN_WINDOWS_SRW_TRY_SHARED,
    WIN_WINDOWS_SRW_RELEASE_EXCLUSIVE,
    WIN_WINDOWS_SRW_RELEASE_SHARED,
    WIN_WINDOWS_COND_INIT,
    WIN_WINDOWS_COND_SLEEP,
    WIN_WINDOWS_COND_SLEEP_CS,
    WIN_WINDOWS_COND_WAKE_ONE,
    WIN_WINDOWS_COND_WAKE_ALL,
    WIN_WINDOWS_ADDRESS_SLEEP,
    WIN_WINDOWS_ADDRESS_WAKE_ONE,
    WIN_WINDOWS_ADDRESS_WAKE_ALL
} win_windows_sync_op;

typedef struct win_windows_sync_export {
    const char *name;
    win_windows_sync_op operation;
    uint8_t words;
} win_windows_sync_export;

static const win_windows_sync_export win_atomic_wait_exports[] = {
    {"__std_atomic_wait_direct", WIN_WINDOWS_ADDRESS_SLEEP, 4u},
    {"__std_atomic_notify_one_direct", WIN_WINDOWS_ADDRESS_WAKE_ONE, 1u},
    {"__std_atomic_notify_all_direct", WIN_WINDOWS_ADDRESS_WAKE_ALL, 1u}
};

static const win_windows_sync_export *win_windows_sync_export_of(const char *name)
{
    static const win_windows_sync_export exports[] = {
        {"InitOnceInitialize", WIN_WINDOWS_ONCE_INIT, 1u},
        {"InitOnceBeginInitialize", WIN_WINDOWS_ONCE_BEGIN, 4u},
        {"InitOnceExecuteOnce", WIN_WINDOWS_ONCE_EXECUTE, 4u},
        {"InitializeSynchronizationBarrier", WIN_WINDOWS_BARRIER_INIT, 3u},
        {"EnterSynchronizationBarrier", WIN_WINDOWS_BARRIER_ENTER, 2u},
        {"DeleteSynchronizationBarrier", WIN_WINDOWS_BARRIER_DELETE, 1u},
        {"InitOnceComplete", WIN_WINDOWS_ONCE_COMPLETE, 3u},
        {"__std_init_once_begin_initialize", WIN_WINDOWS_ONCE_BEGIN, 4u},
        {"__std_init_once_complete", WIN_WINDOWS_ONCE_COMPLETE, 3u},
        {"InitializeSRWLock", WIN_WINDOWS_SRW_INIT, 1u},
        {"AcquireSRWLockExclusive", WIN_WINDOWS_SRW_ACQUIRE_EXCLUSIVE, 1u},
        {"AcquireSRWLockShared", WIN_WINDOWS_SRW_ACQUIRE_SHARED, 1u},
        {"TryAcquireSRWLockExclusive", WIN_WINDOWS_SRW_TRY_EXCLUSIVE, 1u},
        {"TryAcquireSRWLockShared", WIN_WINDOWS_SRW_TRY_SHARED, 1u},
        {"ReleaseSRWLockExclusive", WIN_WINDOWS_SRW_RELEASE_EXCLUSIVE, 1u},
        {"ReleaseSRWLockShared", WIN_WINDOWS_SRW_RELEASE_SHARED, 1u},
        {"InitializeConditionVariable", WIN_WINDOWS_COND_INIT, 1u},
        {"SleepConditionVariableCS", WIN_WINDOWS_COND_SLEEP_CS, 3u},
        {"SleepConditionVariableSRW", WIN_WINDOWS_COND_SLEEP, 4u},
        {"WakeConditionVariable", WIN_WINDOWS_COND_WAKE_ONE, 1u},
        {"WakeAllConditionVariable", WIN_WINDOWS_COND_WAKE_ALL, 1u},
        {"WaitOnAddress", WIN_WINDOWS_ADDRESS_SLEEP, 4u},
        {"WakeByAddressSingle", WIN_WINDOWS_ADDRESS_WAKE_ONE, 1u},
        {"WakeByAddressAll", WIN_WINDOWS_ADDRESS_WAKE_ALL, 1u}
    };
    for (size_t i = 0u; i < sizeof(exports) / sizeof(*exports); ++i)
        if (!strcmp(name, exports[i].name)) return &exports[i];
    if (name[0] == '_' && name[1] == '_')
        for (size_t i = 0u; i < sizeof(win_atomic_wait_exports) / sizeof(*win_atomic_wait_exports); ++i)
            if (!strcmp(name, win_atomic_wait_exports[i].name)) return &win_atomic_wait_exports[i];
    return NULL;
}

typedef enum win_msvcp_task_op {
    WIN_MSVC_TASK_NO_ACTION,
    WIN_MSVC_TASK_ID,
    WIN_MSVC_TASK_CONTEXT_INIT,
    WIN_MSVC_TASK_CAPTURE_STACK,
    WIN_MSVC_TASK_SCHEDULE,
    WIN_MSVC_TASK_RESCHEDULE,
    WIN_MSVC_TASK_RELEASE,
    WIN_MSVC_TASK_UNOBSERVED
} win_msvcp_task_op;

typedef struct win_msvcp_task_export {
    const char *x86, *x64;
    win_msvcp_task_op operation;
    uint8_t words, member;
} win_msvcp_task_export;

static const win_msvcp_task_export win_msvcp_task_exports[] = {
    {"?GetCurrentThreadId@platform@details@Concurrency@@YAJXZ", "?GetCurrentThreadId@platform@details@Concurrency@@YAJXZ",
     WIN_MSVC_TASK_ID, 0u, 0u},
    {"??0task_continuation_context@Concurrency@@AAE@XZ", "??0task_continuation_context@Concurrency@@AEAA@XZ",
     WIN_MSVC_TASK_CONTEXT_INIT, 0u, 1u},
    {"?CaptureCallstack@platform@details@Concurrency@@YAIPAPAXII@Z",
     "?CaptureCallstack@platform@details@Concurrency@@YA_KPEAPEAX_K1@Z", WIN_MSVC_TASK_CAPTURE_STACK, 3u, 0u},
    {"?_Schedule_chore@details@Concurrency@@YAHPAU_Threadpool_chore@12@@Z",
     "?_Schedule_chore@details@Concurrency@@YAHPEAU_Threadpool_chore@12@@Z", WIN_MSVC_TASK_SCHEDULE, 1u, 0u},
    {"?_Reschedule_chore@details@Concurrency@@YAHPBU_Threadpool_chore@12@@Z",
     "?_Reschedule_chore@details@Concurrency@@YAHPEBU_Threadpool_chore@12@@Z", WIN_MSVC_TASK_RESCHEDULE, 1u, 0u},
    {"?_Release_chore@details@Concurrency@@YAXPAU_Threadpool_chore@12@@Z",
     "?_Release_chore@details@Concurrency@@YAXPEAU_Threadpool_chore@12@@Z", WIN_MSVC_TASK_RELEASE, 1u, 0u},
    {"?_Capture@_ContextCallback@details@Concurrency@@AAEXXZ", "?_Capture@_ContextCallback@details@Concurrency@@AEAAXXZ",
     WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_Reset@_ContextCallback@details@Concurrency@@AAEXXZ", "?_Reset@_ContextCallback@details@Concurrency@@AEAAXXZ",
     WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_LogScheduleTask@_TaskEventLogger@details@Concurrency@@QAEX_N@Z",
     "?_LogScheduleTask@_TaskEventLogger@details@Concurrency@@QEAAX_N@Z", WIN_MSVC_TASK_NO_ACTION, 1u, 1u},
    {"?_LogTaskCompleted@_TaskEventLogger@details@Concurrency@@QAEXXZ",
     "?_LogTaskCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_LogTaskExecutionCompleted@_TaskEventLogger@details@Concurrency@@QAEXXZ",
     "?_LogTaskExecutionCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_LogWorkItemStarted@_TaskEventLogger@details@Concurrency@@QAEXXZ",
     "?_LogWorkItemStarted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_LogWorkItemCompleted@_TaskEventLogger@details@Concurrency@@QAEXXZ",
     "?_LogWorkItemCompleted@_TaskEventLogger@details@Concurrency@@QEAAXXZ", WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_LogCancelTask@_TaskEventLogger@details@Concurrency@@QAEXXZ",
     "?_LogCancelTask@_TaskEventLogger@details@Concurrency@@QEAAXXZ", WIN_MSVC_TASK_NO_ACTION, 0u, 1u},
    {"?_ReportUnobservedException@details@Concurrency@@YAXXZ", "?_ReportUnobservedException@details@Concurrency@@YAXXZ",
     WIN_MSVC_TASK_UNOBSERVED, 0u, 0u}
};

static const win_msvcp_task_export *win_msvcp_task_export_of(const win_api *api)
{
    if (!win_msvcp_sync_module(api->module)) return NULL;
    for (size_t i = 0u; i < sizeof(win_msvcp_task_exports) / sizeof(*win_msvcp_task_exports); ++i) {
        const win_msvcp_task_export *entry = &win_msvcp_task_exports[i];
        if (!strcmp(api->name, api->abi_x86_32 ? entry->x86 : entry->x64)) return entry;
    }
    return NULL;
}

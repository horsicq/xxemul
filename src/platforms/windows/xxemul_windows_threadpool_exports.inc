typedef enum win_tp_operation {
    WIN_TP_CREATE_POOL, WIN_TP_CLOSE_POOL, WIN_TP_GET_STACK, WIN_TP_SET_STACK, WIN_TP_MINIMUM, WIN_TP_MAXIMUM,
    WIN_TP_CREATE_GROUP, WIN_TP_CLOSE_GROUP, WIN_TP_CLOSE_MEMBERS,
    WIN_TP_CREATE_WORK, WIN_TP_CREATE_TIMER, WIN_TP_CREATE_WAIT, WIN_TP_SUBMIT_SIMPLE, WIN_TP_SUBMIT,
    WIN_TP_CLOSE_WORK, WIN_TP_CLOSE_TIMER, WIN_TP_CLOSE_WAIT,
    WIN_TP_WAIT_WORK, WIN_TP_WAIT_TIMER, WIN_TP_WAIT_WAIT,
    WIN_TP_SET_TIMER, WIN_TP_SET_TIMER_EX, WIN_TP_IS_TIMER_SET, WIN_TP_SET_WAIT, WIN_TP_SET_WAIT_EX,
    WIN_TP_MAY_RUN_LONG, WIN_TP_DISASSOCIATE,
    WIN_TP_RETURN_EVENT, WIN_TP_RETURN_MUTEX, WIN_TP_RETURN_SEMAPHORE, WIN_TP_RETURN_CRITICAL, WIN_TP_RETURN_LIBRARY,
    WIN_TP_LEGACY_WORK, WIN_TP_LEGACY_CREATE_QUEUE, WIN_TP_LEGACY_DELETE_QUEUE, WIN_TP_LEGACY_DELETE_QUEUE_EX,
    WIN_TP_LEGACY_CREATE_TIMER, WIN_TP_LEGACY_CHANGE_TIMER, WIN_TP_LEGACY_DELETE_TIMER,
    WIN_TP_MULTIMEDIA_SET, WIN_TP_MULTIMEDIA_KILL,
    WIN_TP_IO_UNSUPPORTED
} win_tp_operation;

typedef struct win_tp_export {
    const char *name;
    win_tp_operation op;
    uint8_t words;
} win_tp_export;

static const win_tp_export *win_tp_export_of(const char *name)
{
    static const win_tp_export exports[] = {
        {"QueueUserWorkItem", WIN_TP_LEGACY_WORK, 3u},
        {"CreateTimerQueue", WIN_TP_LEGACY_CREATE_QUEUE, 0u},
        {"DeleteTimerQueue", WIN_TP_LEGACY_DELETE_QUEUE, 1u},
        {"DeleteTimerQueueEx", WIN_TP_LEGACY_DELETE_QUEUE_EX, 2u},
        {"CreateTimerQueueTimer", WIN_TP_LEGACY_CREATE_TIMER, 7u},
        {"ChangeTimerQueueTimer", WIN_TP_LEGACY_CHANGE_TIMER, 4u},
        {"DeleteTimerQueueTimer", WIN_TP_LEGACY_DELETE_TIMER, 3u},
        {"timeSetEvent", WIN_TP_MULTIMEDIA_SET, 5u},
        {"timeKillEvent", WIN_TP_MULTIMEDIA_KILL, 1u},
        {"CallbackMayRunLong", WIN_TP_MAY_RUN_LONG, 1u},
        {"CancelThreadpoolIo", WIN_TP_IO_UNSUPPORTED, 1u},
        {"CloseThreadpool", WIN_TP_CLOSE_POOL, 1u},
        {"CloseThreadpoolCleanupGroup", WIN_TP_CLOSE_GROUP, 1u},
        {"CloseThreadpoolCleanupGroupMembers", WIN_TP_CLOSE_MEMBERS, 3u},
        {"CloseThreadpoolIo", WIN_TP_IO_UNSUPPORTED, 1u},
        {"CloseThreadpoolTimer", WIN_TP_CLOSE_TIMER, 1u},
        {"CloseThreadpoolWait", WIN_TP_CLOSE_WAIT, 1u},
        {"CloseThreadpoolWork", WIN_TP_CLOSE_WORK, 1u},
        {"CreateThreadpool", WIN_TP_CREATE_POOL, 1u},
        {"CreateThreadpoolCleanupGroup", WIN_TP_CREATE_GROUP, 0u},
        {"CreateThreadpoolIo", WIN_TP_IO_UNSUPPORTED, 4u},
        {"CreateThreadpoolTimer", WIN_TP_CREATE_TIMER, 3u},
        {"CreateThreadpoolWait", WIN_TP_CREATE_WAIT, 3u},
        {"CreateThreadpoolWork", WIN_TP_CREATE_WORK, 3u},
        {"DisassociateCurrentThreadFromCallback", WIN_TP_DISASSOCIATE, 1u},
        {"FreeLibraryWhenCallbackReturns", WIN_TP_RETURN_LIBRARY, 2u},
        {"IsThreadpoolTimerSet", WIN_TP_IS_TIMER_SET, 1u},
        {"LeaveCriticalSectionWhenCallbackReturns", WIN_TP_RETURN_CRITICAL, 2u},
        {"QueryThreadpoolStackInformation", WIN_TP_GET_STACK, 2u},
        {"ReleaseMutexWhenCallbackReturns", WIN_TP_RETURN_MUTEX, 2u},
        {"ReleaseSemaphoreWhenCallbackReturns", WIN_TP_RETURN_SEMAPHORE, 3u},
        {"SetEventWhenCallbackReturns", WIN_TP_RETURN_EVENT, 2u},
        {"SetThreadpoolStackInformation", WIN_TP_SET_STACK, 2u},
        {"SetThreadpoolThreadMaximum", WIN_TP_MAXIMUM, 2u},
        {"SetThreadpoolThreadMinimum", WIN_TP_MINIMUM, 2u},
        {"SetThreadpoolTimer", WIN_TP_SET_TIMER, 4u},
        {"SetThreadpoolTimerEx", WIN_TP_SET_TIMER_EX, 4u},
        {"SetThreadpoolWait", WIN_TP_SET_WAIT, 3u},
        {"SetThreadpoolWaitEx", WIN_TP_SET_WAIT_EX, 4u},
        {"StartThreadpoolIo", WIN_TP_IO_UNSUPPORTED, 1u},
        {"SubmitThreadpoolWork", WIN_TP_SUBMIT, 1u},
        {"TrySubmitThreadpoolCallback", WIN_TP_SUBMIT_SIMPLE, 3u},
        {"WaitForThreadpoolIoCallbacks", WIN_TP_IO_UNSUPPORTED, 2u},
        {"WaitForThreadpoolTimerCallbacks", WIN_TP_WAIT_TIMER, 2u},
        {"WaitForThreadpoolWaitCallbacks", WIN_TP_WAIT_WAIT, 2u},
        {"WaitForThreadpoolWorkCallbacks", WIN_TP_WAIT_WORK, 2u},
    };
    if (!strstr(name, "Threadpool") && !strstr(name, "Callback") &&
        !strstr(name, "TimerQueue") && !win_equal(name, "QueueUserWorkItem") &&
        !win_equal(name, "timeSetEvent") && !win_equal(name, "timeKillEvent")) return NULL;
    for (size_t i = 0u; i < sizeof(exports) / sizeof(exports[0]); ++i)
        if (win_equal(name, exports[i].name)) return &exports[i];
    return NULL;
}

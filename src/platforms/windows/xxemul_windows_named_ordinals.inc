/* Copyright (c) 2026 hors<horsicq@gmail.com> */

/* Named ordinals for the default x86 compatibility profile.
 * Windows ordinals depend on the DLL build, so other profiles keep their metadata. */
typedef struct win_named_ordinal {
    const char *module, *name;
    uint16_t ordinal;
} win_named_ordinal;

static const win_named_ordinal win_named_ordinals[] = {
    {"kernel32.dll", "CloseHandle", 159u},
    {"kernel32.dll", "CompareStringW", 181u},
    {"kernel32.dll", "CreateEventA", 214u},
    {"kernel32.dll", "CreateFileA", 221u},
    {"kernel32.dll", "DeleteCriticalSection", 301u},
    {"kernel32.dll", "EnterCriticalSection", 336u},
    {"kernel32.dll", "ExitProcess", 381u},
    {"kernel32.dll", "FreeEnvironmentStringsA", 457u},
    {"kernel32.dll", "FreeEnvironmentStringsW", 458u},
    {"kernel32.dll", "FreeLibrary", 459u},
    {"kernel32.dll", "GetACP", 466u},
    {"kernel32.dll", "GetCPInfo", 481u},
    {"kernel32.dll", "GetCommandLineA", 502u},
    {"kernel32.dll", "GetCommandLineW", 503u},
    {"kernel32.dll", "GetCurrentProcess", 568u},
    {"kernel32.dll", "GetCurrentThreadId", 573u},
    {"kernel32.dll", "GetEnvironmentStrings", 598u},
    {"kernel32.dll", "GetEnvironmentStringsW", 600u},
    {"kernel32.dll", "GetFileType", 624u},
    {"kernel32.dll", "GetLastError", 644u},
    {"kernel32.dll", "GetModuleFileNameA", 663u},
    {"kernel32.dll", "GetModuleFileNameW", 664u},
    {"kernel32.dll", "GetModuleHandleA", 665u},
    {"kernel32.dll", "GetModuleHandleW", 668u},
    {"kernel32.dll", "GetOEMCP", 700u},
    {"kernel32.dll", "GetProcAddress", 723u},
    {"kernel32.dll", "GetProcessHeap", 730u},
    {"kernel32.dll", "GetStartupInfoA", 758u},
    {"kernel32.dll", "GetStartupInfoW", 759u},
    {"kernel32.dll", "GetStdHandle", 761u},
    {"kernel32.dll", "GetStringTypeA", 763u},
    {"kernel32.dll", "GetStringTypeW", 766u},
    {"kernel32.dll", "GetSystemInfo", 778u},
    {"kernel32.dll", "GetTickCount", 819u},
    {"kernel32.dll", "GetVersion", 836u},
    {"kernel32.dll", "HeapAlloc", 880u},
    {"kernel32.dll", "HeapCreate", 882u},
    {"kernel32.dll", "HeapDestroy", 883u},
    {"kernel32.dll", "HeapFree", 884u},
    {"kernel32.dll", "HeapReAlloc", 887u},
    {"kernel32.dll", "InitializeCriticalSection", 905u},
    {"kernel32.dll", "InterlockedDecrement", 916u},
    {"kernel32.dll", "InterlockedIncrement", 920u},
    {"kernel32.dll", "LCMapStringA", 987u},
    {"kernel32.dll", "LCMapStringW", 989u},
    {"kernel32.dll", "LeaveCriticalSection", 1001u},
    {"kernel32.dll", "LoadLibraryA", 1005u},
    {"kernel32.dll", "LocalAlloc", 1014u},
    {"kernel32.dll", "LocalFree", 1019u},
    {"kernel32.dll", "MultiByteToWideChar", 1052u},
    {"kernel32.dll", "RaiseException", 1168u},
    {"kernel32.dll", "RtlUnwind", 1283u},
    {"kernel32.dll", "SetConsoleCtrlHandler", 1305u},
    {"kernel32.dll", "SetEnvironmentVariableA", 1347u},
    {"kernel32.dll", "SetHandleCount", 1373u},
    {"kernel32.dll", "SetLastError", 1379u},
    {"kernel32.dll", "SetStdHandle", 1406u},
    {"kernel32.dll", "SetThreadLocale", 1424u},
    {"kernel32.dll", "SetUnhandledExceptionFilter", 1442u},
    {"kernel32.dll", "Sleep", 1458u},
    {"kernel32.dll", "SwitchToThread", 1469u},
    {"kernel32.dll", "TerminateProcess", 1474u},
    {"kernel32.dll", "TlsAlloc", 1492u},
    {"kernel32.dll", "TlsGetValue", 1495u},
    {"kernel32.dll", "TlsSetValue", 1496u},
    {"kernel32.dll", "UnhandledExceptionFilter", 1508u},
    {"kernel32.dll", "VerSetConditionMask", 1528u},
    {"kernel32.dll", "VerifyVersionInfoW", 1532u},
    {"kernel32.dll", "VirtualAlloc", 1533u},
    {"kernel32.dll", "VirtualFree", 1536u},
    {"kernel32.dll", "VirtualQuery", 1541u},
    {"kernel32.dll", "WideCharToMultiByte", 1589u},
    {"kernel32.dll", "WriteFile", 1609u},
    {"msvcrt.dll", "_XcptFilter", 130u},
    {"msvcrt.dll", "__argc", 159u},
    {"msvcrt.dll", "__argv", 160u},
    {"msvcrt.dll", "__getmainargs", 173u},
    {"msvcrt.dll", "__set_app_type", 238u},
    {"msvcrt.dll", "_controlfp", 322u},
    {"msvcrt.dll", "_environ", 368u},
    {"msvcrt.dll", "_except_handler3", 372u},
    {"msvcrt.dll", "_exit", 382u},
    {"msvcrt.dll", "_initterm", 502u},
    {"msvcrt.dll", "_strdup", 902u},
    {"msvcrt.dll", "exit", 1212u},
    {"msvcrt.dll", "strstr", 1363u},
    {"user32.dll", "CharUpperA", 1570u},
    {"user32.dll", "MessageBoxA", 2148u},
};

static const win_named_ordinal *win_named_ordinal_find(const xxemul_windows *process,
                                                     const char *module, const char *name, uint16_t ordinal)
{
    size_t i;
    /* Both Winsock import libraries use the same startup ordinal across
     * architectures. Resolve it to the existing offline guest API. */
    static const win_named_ordinal startup[] = {
        {"ws2_32.dll", "WSAStartup", 115u},
        {"wsock32.dll", "WSAStartup", 115u},
    };
    if (name ? !strcmp(name, "WSAStartup") : ordinal == 115u) {
        for (i = 0u; i < sizeof(startup) / sizeof(startup[0]); ++i)
            if (win_profile_module_equal(module, startup[i].module)) return &startup[i];
    }
    if (process->emulator->arch != XXEMUL_ARCH_X86 || process->emulator->mode != XXEMUL_MODE_X86_32 ||
        process->emulator->windows_version != XXEMUL_WINDOWS_VERSION_DEFAULT) return NULL;
    for (i = 0u; i < sizeof(win_named_ordinals) / sizeof(win_named_ordinals[0]); ++i) {
        const win_named_ordinal *identity = &win_named_ordinals[i];
        if ((name ? !strcmp(name, identity->name) : ordinal == identity->ordinal) &&
            win_profile_module_equal(module, identity->module)) return identity;
    }
    return NULL;
}

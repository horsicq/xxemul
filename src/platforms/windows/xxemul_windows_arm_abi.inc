/* The dispatcher uses a vector of integer slots. The ARM32 signatures say
 * where an argument consumes an aligned pair and whether the shared handler
 * expects that argument split into two slots, as its i386 callers pass it. */
typedef struct win_arm_import_signature {
    unsigned count, pair_mask, split_mask;
    uint8_t input_fp, result_fp, result_pair;
} win_arm_import_signature;

static int win_arm_import_abi(const win_api *api, uint8_t width, win_arm_import_signature *signature)
{
    const char *name = api->name;
    static const char *const scalar[] = {
        "_CorExeMain", "LoadLibraryA", "LoadLibraryW", "LoadLibraryExA", "LoadLibraryExW", "FreeLibrary",
        "GetProcAddress", "GetModuleHandleA", "GetModuleHandleW", "GetModuleHandleExA", "GetModuleHandleExW",
        "VirtualAlloc", "VirtualFree", "VirtualProtect", "VirtualQuery", "FlushInstructionCache", "CacheSync",
        "ExitProcess", "TerminateProcess", "GetStdHandle", "SetStdHandle", "GetCurrentProcess", "GetCurrentProcessId", "SwitchToThread",
        "GetConsoleMode", "SetConsoleMode", "GetConsoleCP", "GetConsoleOutputCP", "GetFileType", "IsProcessorFeaturePresent",
        "AreFileApisANSI", "CreateFileA", "CreateFileW", "ReadFile", "WriteFile", "WriteConsoleA", "WriteConsoleW", "FlushFileBuffers",
        "FindFirstFileA", "FindFirstFileW", "FindFirstFileExW", "FindNextFileA", "FindNextFileW", "FindClose",
        "GetFileSize", "GetFileSizeEx", "SetFilePointer", "SetEndOfFile", "GetFileAttributesA", "GetFileAttributesW",
        "GetStartupInfoA", "GetStartupInfoW", "QueryPerformanceCounter", "QueryPerformanceFrequency",
        "GetSystemTime", "GetSystemTimeAsFileTime", "GetSystemTimePreciseAsFileTime", "GetLocalTime", "GetTickCount",
        "MultiByteToWideChar", "WideCharToMultiByte", "GetACP", "GetOEMCP", "GetCPInfo", "IsValidCodePage",
        "LCMapStringA", "LCMapStringW", "LCMapStringEx", "GetStringTypeW", "GetLocaleInfoA", "GetLocaleInfoW",
        "CompareStringA", "CompareStringW", "RtlPcToFileHeader",
        "EncodePointer", "DecodePointer", "RtlEncodePointer", "RtlDecodePointer", "InitializeSListHead",
        "InterlockedPushEntrySList", "InterlockedPopEntrySList", "InterlockedFlushSList",
        "FlsAlloc", "FlsFree", "FlsGetValue", "FlsSetValue", "RaiseFailFastException",
        "__getmainargs", "__wgetmainargs", "__p___argc", "__p___argv", "__p___wargv", "__p__environ", "__p__wenviron",
        "__p__fmode", "__p__commode", "__p__acmdln", "__p__wcmdln", "__iob_func", "__acrt_iob_func",
        "_get_initial_narrow_environment", "_get_initial_wide_environment", "_get_narrow_winmain_command_line",
        "_get_wide_winmain_command_line", "_initialize_narrow_environment", "_initialize_wide_environment",
        "_configure_narrow_argv", "_configure_wide_argv", "_set_fmode", "_set_app_type", "__set_app_type",
        "_set_new_mode", "_set_invalid_parameter_handler", "_configthreadlocale", "_errno", "_c_exit", "_exit", "_XcptFilter",
        "atexit", "_onexit", "_crt_atexit", "_cexit", "__dllonexit", "_lock", "_unlock",
        "malloc", "calloc", "realloc", "free", "_msize", "_recalloc", "_aligned_malloc", "_aligned_free",
        "memcpy", "memmove", "memset", "memcmp", "memchr", "memcpy_s", "memmove_s",
        "strlen", "strnlen", "strcpy", "strncpy", "strcmp", "strncmp", "strcat", "strchr", "strrchr", "strstr", "_strdup",
        "wcslen", "wcsnlen", "wcscpy", "wcsncpy", "wcscmp", "wcsncmp", "wcschr", "wcsrchr",
        "strtol", "strtoul", "atoi", "abs", "rand", "srand", "isalpha", "isdigit", "isspace", "toupper", "tolower",
        "puts", "putchar", "fopen", "fopen_s", "_wfopen", "fclose", "fread", "fwrite", "fgets", "fputs", "fgetc", "fputc",
        "_lock_file", "_unlock_file", "fflush", "fseek", "ftell", "rewind", "feof", "ferror", "clearerr", "setvbuf",
        "printf", "wprintf", "fprintf", "sprintf", "_snprintf", "_snwprintf", "vsprintf", "_vsnprintf", "_vsnwprintf", "sscanf",
        "_open", "_wopen", "_close", "_read", "_write", "_lseek", "_fileno", "_isatty", "_get_osfhandle", "_setmode",
        "_localtime64", "_gmtime64", "_localtime64_s", "_gmtime64_s", "_beginthread", "_beginthreadex", "_endthread", "_endthreadex",
        "_abnormal_termination", "__abnormal_termination", "_purecall", "__std_type_info_destroy_list"
    };

    signature->count = api->argument_count;
    if (!strcmp(name, "setjmp") || !strcmp(name, "_setjmp") || !strcmp(name, "_setjmpex") || !strcmp(name, "__intrinsic_setjmp") || !strcmp(name, "longjmp") ||
        !strcmp(name, "_CxxThrowException")) signature->count = 2u;
    else if (!strcmp(name, "__CxxFrameHandler") || !strcmp(name, "__CxxFrameHandler2") ||
             !strcmp(name, "__CxxFrameHandler3") || !strcmp(name, "__CxxFrameHandler4")) signature->count = 4u;
    else if (!strcmp(name, "_isnan") || !strcmp(name, "floor") || !strcmp(name, "fabs") || !strcmp(name, "fabsf")) {
        signature->count = 1u;
        signature->input_fp = (uint8_t)(!strcmp(name, "fabsf") ? 4u : 8u);
        signature->result_fp = !strcmp(name, "_isnan") ? 0u : signature->input_fp;
    } else if (!strcmp(name, "AppPolicyGetProcessTerminationMethod")) signature->count = 2u;
    else if (!strcmp(name, "__crtSetUnhandledExceptionFilter") || !strcmp(name, "__setusermatherr") || !strcmp(name, "_set_fmode")) signature->count = 1u;
    else if (!strcmp(name, "_calloc_crt")) signature->count = 2u;
    else if (width == 8u) return 1;
    else if (!strcmp(name, "GetTickCount64") || !strcmp(name, "_time64") || !strcmp(name, "_ftelli64")) {
        signature->count = !strcmp(name, "GetTickCount64") ? 0u : 1u;
        signature->result_pair = 1u;
    } else if (!strcmp(name, "SetFilePointerEx") || !strcmp(name, "_fseeki64") || !strcmp(name, "_lseeki64")) {
        signature->count = !strcmp(name, "SetFilePointerEx") ? 4u : 3u;
        signature->pair_mask = signature->split_mask = 2u;
        signature->result_pair = (uint8_t)(!strcmp(name, "_lseeki64"));
    } else if (!strcmp(name, "VerSetConditionMask")) {
        signature->count = 3u;
        signature->pair_mask = signature->result_pair = 1u;
    } else if (!strcmp(name, "VerifyVersionInfoA") || !strcmp(name, "VerifyVersionInfoW")) {
        signature->count = 3u;
        signature->pair_mask = 4u;
    } else if (win_prefix(name, "__stdio_common_")) {
        const char *format = name + 15u;
        if (win_prefix(format, "vf")) signature->count = 5u;
        else if (win_prefix(format, "vsn")) signature->count = 7u;
        else if (win_prefix(format, "vs")) signature->count = 6u;
        else return 0;
        signature->pair_mask = signature->split_mask = 1u;
    } else {
        if (win_exception_api_name(name)) return 1;
        for (size_t i = 0u; i < sizeof(scalar) / sizeof(scalar[0]); ++i)
            if (!strcmp(name, scalar[i])) return 1;
        return 0;
    }
    return 1;
}

static int win_arm_import_arguments(xxemul_windows *process, const win_arm_import_signature *signature, uint64_t *arguments)
{
    unsigned slot = 0u, out = 0u;
    if (signature->input_fp) {
        /* S0 aliases the low half of D0 on ARM32. The CPU stores vector
         * register bytes in little-endian order on both host endians. */
        const uint8_t *fp = process->emulator->arm.v[0];
        arguments[0] = signature->input_fp == 4u ? win_le32(fp) : win_le64(fp);
        return 1;
    }
    for (unsigned i = 0u; i < signature->count; ++i) {
        uint64_t low, high;
        const int pair = (signature->pair_mask & (1u << i)) != 0u;
        if (pair) slot = (slot + 1u) & ~1u;
        if (out >= 16u || !win_get_arg(process, (uint8_t)slot++, &low)) return 0;
        if (!pair) arguments[out++] = low;
        else {
            if (!win_get_arg(process, (uint8_t)slot++, &high)) return 0;
            if (signature->split_mask & (1u << i)) {
                if (out == 15u) return 0;
                arguments[out++] = low;
                arguments[out++] = high;
            } else arguments[out++] = low | (high << 32u);
        }
    }
    return 1;
}

static void win_arm_import_result(xxemul *e, const win_arm_import_signature *signature, uint64_t result)
{
    if (signature->result_fp == 8u) win_put64(e->arm.v[0], result);
    else if (signature->result_fp == 4u) win_put32(e->arm.v[0], (uint32_t)result);
    else {
        e->arm.gpr[0] = win_word_size(e) == 8u ? result : (uint32_t)result;
        if (signature->result_pair) e->arm.gpr[1] = (uint32_t)(result >> 32u);
    }
}

static int win_arm_import_special(xxemul_windows *process, const char *name, const uint64_t *arguments, uint64_t *result, xxemul_status *status)
{
    const uint64_t bits = arguments[0];
    *status = XXEMUL_STATUS_OK;
    if (!strcmp(name, "_isnan"))
        *result = (bits & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000);
    else if (!strcmp(name, "fabs")) *result = bits & UINT64_C(0x7fffffffffffffff);
    else if (!strcmp(name, "fabsf")) *result = bits & UINT32_C(0x7fffffff);
    else if (!strcmp(name, "floor")) {
        double value;
        memcpy(&value, &bits, sizeof(value));
        value = floor(value);
        memcpy(result, &value, sizeof(value));
    } else if (!strcmp(name, "_get_initial_narrow_environment")) *result = process->envp_address;
    else if (!strcmp(name, "__crtSetUnhandledExceptionFilter")) process->unhandled_filter = bits;
    else if (!strcmp(name, "AppPolicyGetProcessTerminationMethod")) {
        /* These are desktop processes. A static UCRT consults this API
         * before choosing how to end the process after the on-exit table. */
        if (!arguments[1] || !win_store(process, arguments[1], 4u, 0u)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    }
    else if (!strcmp(name, "_set_fmode")) {
        if (!win_store(process, process->runtime_base + WIN_CRT_DATA_OFFSET + 28u, 4u, bits)) *status = XXEMUL_STATUS_ADDRESS_FAULT;
    } else if ((!strcmp(name, "atexit") || !strcmp(name, "_crt_atexit")) &&
               (!bits || process->onexit_count == WIN_MAX_ONEXIT)) *result = UINT32_MAX;
    else return 0;
    return 1;
}

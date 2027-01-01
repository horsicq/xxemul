/* SPDX-License-Identifier: MIT
 * The Windows version a guest runs under: the numbers it reports, the system
 * DLLs and functions that exist in it, and its registry values. Nothing is
 * hidden while no version was chosen; the numbers are then those of Windows 10. */

enum { WIN_SINCE_98 = 2, WIN_SINCE_NT, WIN_SINCE_XP64, WIN_SINCE_VISTA, WIN_SINCE_8, WIN_SINCE_11 };

#include "xxemul_windows_version_exports.inc"

typedef struct win_version_profile {
    const char *name, *product, *service_pack;
    uint32_t major, minor, build;
    uint16_t service_pack_major;
    uint8_t level; /* newest WIN_SINCE_* that exists there */
} win_version_profile;

static const win_version_profile *win_version(const xxemul_windows *process)
{
    static const win_version_profile
        win95 = {"Windows 95", "Microsoft Windows 95", "", 4u, 0u, 950u, 0u, WIN_SINCE_98 - 1},
        win98 = {"Windows 98", "Microsoft Windows 98", " A ", 4u, 10u, 2222u, 0u, WIN_SINCE_98},
        winxp = {"Windows XP", "Microsoft Windows XP", "Service Pack 3", 5u, 1u, 2600u, 3u, WIN_SINCE_NT},
        winxp64 = {"Windows XP x64", "Microsoft Windows XP", "Service Pack 2", 5u, 2u, 3790u, 2u, WIN_SINCE_XP64},
        win7 = {"Windows 7", "Windows 7 Professional", "Service Pack 1", 6u, 1u, 7601u, 1u, WIN_SINCE_VISTA},
        win10 = {"Windows 10", "Windows 10 Pro", "", 10u, 0u, 19045u, 0u, WIN_SINCE_8},
        /* Windows 11 still calls itself Windows 10 in ProductName. */
        win11 = {"Windows 11", "Windows 10 Pro", "", 10u, 0u, 26100u, 0u, WIN_SINCE_11};
    switch (process->emulator->windows_version) {
        case XXEMUL_WINDOWS_VERSION_95: return &win95;
        case XXEMUL_WINDOWS_VERSION_98: return &win98;
        case XXEMUL_WINDOWS_VERSION_XP: return win_word_size(process->emulator) == 8u ? &winxp64 : &winxp;
        case XXEMUL_WINDOWS_VERSION_7: return &win7;
        case XXEMUL_WINDOWS_VERSION_11: return &win11;
        default: return &win10;
    }
}

/* Windows 95 and 98 */
static int win_version_9x(const xxemul_windows *process)
{
    return process->emulator->windows_version == XXEMUL_WINDOWS_VERSION_95 || process->emulator->windows_version == XXEMUL_WINDOWS_VERSION_98;
}

static uint32_t win_version_build(const xxemul_windows *process)
{
    /* Windows 9x repeats the version in the high word of the build number. */
    const win_version_profile *version = win_version(process);
    return version->build | (win_version_9x(process) ? version->major << 24u | version->minor << 16u : 0u);
}

static uint32_t win_version_packed(const xxemul_windows *process)
{
    const win_version_profile *version = win_version(process);
    uint32_t low = version->minor << 8u | version->major;
    if (!win_version_9x(process)) return version->build << 16u | low;
    /* Only Windows 95 has its build number here. */
    return UINT32_C(0xc0000000) | (version->minor ? 0u : version->build << 16u) | low;
}

static const char *win_system_directory(const xxemul_windows *process)
{
    return win_version_9x(process) ? "C:\\Windows\\System" : "C:\\Windows\\System32";
}

/* The file name if path names a file of the system directory, else NULL. */
static const char *win_system_file(const xxemul_windows *process, const char *path)
{
    const char *directory = win_system_directory(process);
    while (*directory) {
        char c = *path == '/' ? '\\' : *path;
        if (tolower((unsigned char)c) != tolower((unsigned char)*directory)) return NULL;
        ++path;
        ++directory;
    }
    return *path == '\\' || *path == '/' ? path + 1 : NULL;
}

/* The Windows a system DLL first came with; 0 if in all of them, or if programs bring it along. */
static unsigned win_version_module_since(const char *module)
{
    static const struct { const char *name; uint8_t since; } modules[] = {
        {"kernelbase.dll", WIN_SINCE_VISTA}, {"dwmapi.dll", WIN_SINCE_VISTA}, {"bcrypt.dll", WIN_SINCE_VISTA}, {"bcryptprimitives.dll", WIN_SINCE_VISTA},
        {"ncrypt.dll", WIN_SINCE_VISTA}, {"propsys.dll", WIN_SINCE_VISTA}, {"wevtapi.dll", WIN_SINCE_VISTA}, {"avrt.dll", WIN_SINCE_VISTA},
        {"ktmw32.dll", WIN_SINCE_VISTA}, {"wer.dll", WIN_SINCE_VISTA}, {"dxgi.dll", WIN_SINCE_VISTA}, {"d3d11.dll", WIN_SINCE_VISTA},
        {"d2d1.dll", WIN_SINCE_VISTA}, {"dwrite.dll", WIN_SINCE_VISTA}, {"d3d12.dll", WIN_SINCE_8}, {"combase.dll", WIN_SINCE_8}, {"shcore.dll", WIN_SINCE_8},
        {"ucrtbase.dll", WIN_SINCE_NT}, {"psapi.dll", WIN_SINCE_NT}, {"wtsapi32.dll", WIN_SINCE_NT}, {"userenv.dll", WIN_SINCE_NT},
        {"uxtheme.dll", WIN_SINCE_NT}, {"winhttp.dll", WIN_SINCE_NT}, {"winsta.dll", WIN_SINCE_NT}, {"samlib.dll", WIN_SINCE_NT},
        {"ws2_32.dll", WIN_SINCE_98}, {"iphlpapi.dll", WIN_SINCE_98}, {"msimg32.dll", WIN_SINCE_98}, {"powrprof.dll", WIN_SINCE_98}
    };
    /* The API sets of Windows 7; later ones added more. */
    static const char *const contracts[] = {
        "core-console-l1-1-0.dll", "core-datetime-l1-1-0.dll", "core-debug-l1-1-0.dll", "core-delayload-l1-1-0.dll", "core-errorhandling-l1-1-0.dll",
        "core-fibers-l1-1-0.dll", "core-file-l1-1-0.dll", "core-handle-l1-1-0.dll", "core-heap-l1-1-0.dll", "core-interlocked-l1-1-0.dll",
        "core-io-l1-1-0.dll", "core-libraryloader-l1-1-0.dll", "core-localization-l1-1-0.dll", "core-localregistry-l1-1-0.dll", "core-memory-l1-1-0.dll",
        "core-misc-l1-1-0.dll", "core-namedpipe-l1-1-0.dll", "core-processenvironment-l1-1-0.dll", "core-processthreads-l1-1-0.dll", "core-profile-l1-1-0.dll",
        "core-rtlsupport-l1-1-0.dll", "core-string-l1-1-0.dll", "core-synch-l1-1-0.dll", "core-sysinfo-l1-1-0.dll", "core-threadpool-l1-1-0.dll",
        "core-ums-l1-1-0.dll", "core-util-l1-1-0.dll", "core-xstate-l1-1-0.dll", "security-base-l1-1-0.dll", "security-lsalookup-l1-1-0.dll",
        "security-sddl-l1-1-0.dll", "service-core-l1-1-0.dll", "service-management-l1-1-0.dll", "service-management-l2-1-0.dll", "service-winsvc-l1-1-0.dll"
    };
    if (win_prefix(module, "api-ms-win-crt-")) return WIN_SINCE_NT;
    if (win_prefix(module, "ext-ms-")) return WIN_SINCE_8;
    if (win_prefix(module, "api-ms-win-")) {
        for (size_t i = 0u; i < sizeof(contracts) / sizeof(contracts[0]); ++i)
            if (win_equal(module + 11u, contracts[i])) return WIN_SINCE_VISTA;
        return WIN_SINCE_8;
    }
    for (size_t i = 0u; i < sizeof(modules) / sizeof(modules[0]); ++i)
        if (win_equal(module, modules[i].name)) return modules[i].since;
    return 0u;
}

static int win_version_hides_module(const xxemul_windows *process, const char *name)
{
    char normalized[64];
    const char *base = name;
    if (!process->emulator->windows_version || !name) return 0;
    for (const char *at = name; *at; ++at)
        if (*at == '/' || *at == '\\') base = at + 1;
    if (snprintf(normalized, sizeof(normalized), strchr(base, '.') ? "%s" : "%s.dll", base) >= (int)sizeof(normalized)) return 0;
    return win_version_module_since(normalized) > win_version(process)->level;
}

static int win_version_name_in(const char *const *names, size_t count, const char *name)
{
    size_t low = 0u, high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        int order = strcmp(name, names[middle]);
        if (!order) return 1;
        if (order < 0) high = middle;
        else low = middle + 1u;
    }
    return 0;
}

/* The Windows a function of a system DLL first came with, or 0. */
static unsigned win_version_export_since(const char *module, const char *name)
{
    size_t low = 0u, high = sizeof(win_version_exports) / sizeof(win_version_exports[0]);
    /* The C runtimes and MFC come with the program. */
    if (win_prefix(module, "msvc") || win_prefix(module, "ucrtbase") || win_prefix(module, "vcruntime") || win_prefix(module, "mfc") ||
        win_equal(module, "crtdll.dll") || win_equal(module, "coredll.dll")) return 0u;
    while (low < high) {
        size_t middle = low + (high - low) / 2u;
        int order = strcmp(name, win_version_exports[middle].name);
        if (!order) return win_version_exports[middle].since;
        if (order < 0) high = middle;
        else low = middle + 1u;
    }
    /* The ntdll.dll of Windows 9x is a small helper library without the native API. */
    if (win_equal(module, "ntdll.dll") &&
        (!strncmp(name, "Nt", 2u) || !strncmp(name, "Zw", 2u) || !strncmp(name, "Ldr", 3u) || !strncmp(name, "Csr", 3u) ||
         !strncmp(name, "Dbg", 3u) || !strncmp(name, "Etw", 3u) || !strncmp(name, "Tp", 2u))) return WIN_SINCE_NT;
    return 0u;
}

static int win_version_hides_export(const xxemul_windows *process, const char *module, const char *name)
{
    return process->emulator->windows_version && name && win_version_export_since(module, name) > win_version(process)->level;
}

/* While the program is being loaded: why this Windows cannot run it. name is NULL for a whole DLL. */
static void win_version_missing(xxemul_windows *process, const char *module, const char *name)
{
    static const char *const since[] = {"", "Windows 95", "Windows 98", "Windows XP", "Windows XP x64", "Windows 7", "Windows 10", "Windows 11"};
    xxemul *emulator = process->emulator;
    unsigned level = name ? win_version_export_since(module, name) : win_version_module_since(module);
    if (!process->version_loading || emulator->windows_error[0] || level >= sizeof(since) / sizeof(since[0])) return;
    snprintf(emulator->windows_error, sizeof(emulator->windows_error), "%s has no %s%s%s. The program needs %s or later", win_version(process)->name,
             module, name ? "!" : "", name ? name : "", since[level]);
}

/* A program marked for a newer Windows is refused, as its loader does. */
static int win_version_accepts_image(xxemul_windows *process)
{
    const win_version_profile *version = win_version(process);
    unsigned major = process->image_subsystem_major, minor = process->image_subsystem_minor;
    if (!process->emulator->windows_version || (process->image_subsystem != 2u && process->image_subsystem != 3u) ||
        major < version->major || (major == version->major && minor <= version->minor)) return 1;
    snprintf(process->emulator->windows_error, sizeof(process->emulator->windows_error), "The program is marked for Windows version %u.%u, but %s is version %u.%u",
             major, minor, version->name, (unsigned)version->major, (unsigned)version->minor);
    return 0;
}

/* Windows 95 and 98 export most wide-character functions, and the ones for
 * security and services, only as stubs that fail with ERROR_CALL_NOT_IMPLEMENTED. */
static int win_version_9x_stub(const xxemul_windows *process, const win_api *api, uint64_t *result)
{
    size_t length;
    if (!win_version_9x(process)) return 0;
    if (!win_equal(api->module, "kernel32.dll") && !win_equal(api->module, "user32.dll") && !win_equal(api->module, "gdi32.dll") &&
        !win_equal(api->module, "advapi32.dll") && !win_equal(api->module, "comdlg32.dll")) return 0;
    length = strlen(api->name);
    if (!win_version_name_in(win_9x_failing, sizeof(win_9x_failing) / sizeof(win_9x_failing[0]), api->name) &&
        (length < 2u || api->name[length - 1u] != 'W' || win_version_name_in(win_9x_wide, sizeof(win_9x_wide) / sizeof(win_9x_wide[0]), api->name))) return 0;
    *result = 0u;
    if (win_equal(api->module, "advapi32.dll") && !strncmp(api->name, "Reg", 3u) && strncmp(api->name, "Register", 8u)) *result = 120u;
    else if (!strcmp(api->name, "CreateFileW") || !strcmp(api->name, "FindFirstFileW") || !strcmp(api->name, "GetFileAttributesW") ||
             !strcmp(api->name, "GetCompressedFileSizeW")) *result = UINT32_MAX;
    return 1;
}

/* Fill in an OSVERSIONINFO of the A or W kind; with extended, the fields of OSVERSIONINFOEX too. */
static void win_version_info(const xxemul_windows *process, uint8_t *bytes, int wide, int extended)
{
    const win_version_profile *version = win_version(process);
    size_t basic = wide ? 276u : 148u;
    win_put32(bytes, (uint32_t)(basic + (extended ? 8u : 0u)));
    win_put32(bytes + 4u, version->major);
    win_put32(bytes + 8u, version->minor);
    win_put32(bytes + 12u, win_version_build(process));
    win_put32(bytes + 16u, win_version_9x(process) ? 1u : 2u);
    for (size_t i = 0u; version->service_pack[i]; ++i) bytes[20u + i * (wide ? 2u : 1u)] = (uint8_t)version->service_pack[i];
    if (extended) {
        win_put16(bytes + basic, version->service_pack_major);
        bytes[basic + 6u] = 1u; /* VER_NT_WORKSTATION */
    }
}

static int win_registry_put(win_registry *registry, int key, const char *name, uint32_t type, const char *text, uint32_t number)
{
    uint16_t wide_name[WIN_REG_NAME] = {0};
    size_t slot, i, size = type == 1u ? (strlen(text) + 1u) * 2u : 4u;
    uint8_t *data = (uint8_t *)calloc(1u, size);
    if (!data) return 0;
    if (type == 1u) for (i = 0u; text[i]; ++i) data[i * 2u] = (uint8_t)text[i];
    else win_put32(data, number);
    for (i = 0u; name[i]; ++i) wide_name[i] = (uint8_t)name[i];
    for (slot = 0u; slot < registry->value_count; ++slot)
        if (registry->values[slot].key == (uint32_t)key && win_reg_name_equal(registry->values[slot].name, wide_name)) break;
    if (slot == WIN_REG_VALUES || (slot == registry->value_count && registry->bytes > WIN_REG_TOTAL - size)) {
        free(data);
        return 0;
    }
    win_reg_value *value = &registry->values[slot];
    if (slot == registry->value_count) {
        memset(value, 0, sizeof(*value));
        value->key = (uint32_t)key;
        memcpy(value->name, wide_name, sizeof(wide_name));
        ++registry->value_count;
    } else {
        registry->bytes -= value->size;
        free(value->data);
    }
    value->data = data;
    value->size = size;
    value->type = type;
    registry->bytes += size;
    return 1;
}

static void win_registry_drop(win_registry *registry, int key, const char *name)
{
    uint16_t wide_name[WIN_REG_NAME] = {0};
    for (size_t i = 0u; name[i]; ++i) wide_name[i] = (uint8_t)name[i];
    for (size_t slot = 0u; slot < registry->value_count; ++slot) {
        win_reg_value *value = &registry->values[slot];
        if (value->key != (uint32_t)key || !win_reg_name_equal(value->name, wide_name)) continue;
        registry->bytes -= value->size;
        free(value->data);
        --registry->value_count;
        memmove(value, value + 1, (registry->value_count - slot) * sizeof(*value));
        memset(&registry->values[registry->value_count], 0, sizeof(*value));
        return;
    }
}

/* more.com and other system programs take no switches and files at all unless
 * the command extensions are on, as setup leaves them. */
static void win_command_registry(xxemul_windows *process, win_registry *registry)
{
    static const char path[] = "Software\\Microsoft\\Command Processor";
    uint16_t wide[sizeof(path)];
    int key = 2; /* HKEY_LOCAL_MACHINE */
    if ((process->version_registry_ready & 2u) || win_version_9x(process)) return;
    for (size_t i = 0u; i < sizeof(path); ++i) wide[i] = (uint8_t)path[i];
    if (win_registry_find_path(registry, wide, 0, 0, &key)) { /* a registry file may have its own */
        key = 2;
        if (win_registry_find_path(registry, wide, 1, 0, &key) ||
            !win_registry_put(registry, key, "EnableExtensions", 4u, NULL, 1u) ||
            !win_registry_put(registry, key, "CompletionChar", 4u, NULL, 9u) ||
            !win_registry_put(registry, key, "PathCompletionChar", 4u, NULL, 9u) ||
            !win_registry_put(registry, key, "DefaultColor", 4u, NULL, 0u)) return;
    }
    process->version_registry_ready |= 2u;
}

/* Programs also read the version from HKEY_LOCAL_MACHINE. A chosen version
 * replaces what a registry file has there. */
static void win_version_registry(xxemul_windows *process, win_registry *registry)
{
    static const char nt_path[] = "Software\\Microsoft\\Windows NT\\CurrentVersion", old_path[] = "Software\\Microsoft\\Windows\\CurrentVersion";
    const win_version_profile *version = win_version(process);
    int old = win_version_9x(process), done, key = 2; /* HKEY_LOCAL_MACHINE */
    const char *path = old ? old_path : nt_path, *pack = old ? "SubVersionNumber" : "CSDVersion";
    uint16_t wide[64] = {0};
    char number[32];
    win_command_registry(process, registry);
    if (!process->emulator->windows_version || (process->version_registry_ready & 1u)) return;
    for (size_t i = 0u; path[i]; ++i) wide[i] = (uint8_t)path[i];
    if (win_registry_find_path(registry, wide, 1, 0, &key)) return;
    done = win_registry_put(registry, key, "ProductName", 1u, version->product, 0u) && win_registry_put(registry, key, "SystemRoot", 1u, "C:\\Windows", 0u);
    if (*version->service_pack) done = win_registry_put(registry, key, pack, 1u, version->service_pack, 0u) && done;
    else win_registry_drop(registry, key, pack);
    if (old) {
        snprintf(number, sizeof(number), "%u.%02u.%u", (unsigned)version->major, (unsigned)version->minor, (unsigned)version->build);
        done = win_registry_put(registry, key, "VersionNumber", 1u, number, 0u) && win_registry_put(registry, key, "Version", 1u, version->name, 0u) && done;
    } else {
        /* From Windows 10 on, CurrentVersion stays at 6.3 and the numbers have values of their own. */
        if (version->major >= 10u) {
            snprintf(number, sizeof(number), "6.3");
            done = win_registry_put(registry, key, "CurrentMajorVersionNumber", 4u, NULL, version->major) &&
                   win_registry_put(registry, key, "CurrentMinorVersionNumber", 4u, NULL, version->minor) && done;
        } else {
            snprintf(number, sizeof(number), "%u.%u", (unsigned)version->major, (unsigned)version->minor);
            win_registry_drop(registry, key, "CurrentMajorVersionNumber");
            win_registry_drop(registry, key, "CurrentMinorVersionNumber");
        }
        done = win_registry_put(registry, key, "CurrentVersion", 1u, number, 0u) && done;
        snprintf(number, sizeof(number), "%u", (unsigned)version->build);
        done = win_registry_put(registry, key, "CurrentBuild", 1u, number, 0u) && win_registry_put(registry, key, "CurrentBuildNumber", 1u, number, 0u) && done;
    }
    if (done) process->version_registry_ready |= 1u;
}

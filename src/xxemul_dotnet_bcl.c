/* Copyright (c) 2026 hors<horsicq@gmail.com>
 * SPDX-License-Identifier: MIT
 * Explicit bounded managed services. No CLR, process launch or unpacking
 * script is used: guest loaders and loaded entry points execute as real CIL. */
#if (defined(__unix__) || defined(__APPLE__)) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul/xxemul_dotnet_bcl.h"
#include "xxemul_dotnet_internal.h"
#include <xxfclib/formats/executable/dotnet/xx_dotnet_resources.h>
#include <xxfclib/algo/sha/xx_sha.h>
#include <xxfclib/algo/deflate/xx_deflate.h>
#include <xxfclib/algo/crc/xx_crc.h>
#include <xxfclib/io/xx_io.h>
#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

typedef struct bcl_module bcl_module;
typedef struct bcl_object bcl_object;
typedef struct bcl_collection bcl_collection;
typedef struct bcl_linq bcl_linq;
typedef struct bcl_virtual_file bcl_virtual_file;
typedef enum bcl_kind {
    BCL_STREAM,
    BCL_HASH,
    BCL_ENCODING,
    BCL_ASSEMBLY,
    BCL_METHOD,
    BCL_FIELD,
    BCL_TYPE,
    BCL_RESOURCE_MANAGER,
    BCL_WRITER,
    BCL_DOMAIN,
    BCL_PROCESS,
    BCL_FILE_INFO,
    BCL_DELEGATE,
    BCL_CONSTANT,
    BCL_ENUMERATOR,
    BCL_COLLECTION,
    BCL_COLLECTION_VIEW,
    BCL_COMPARER,
    BCL_UTILITY,
    BCL_LINQ_SEQUENCE,
    BCL_LINQ_ENUMERATOR,
    BCL_TUPLE,
    BCL_MONITOR,
    BCL_LINKED_NODE,
    BCL_LAZY,
    BCL_EXCEPTION_DETAILS,
    BCL_THREAD,
    BCL_WORK_ITEM,
    BCL_WAIT_HANDLE,
    BCL_TIMER,
    BCL_SEMAPHORE,
    BCL_TASK,
    BCL_PARALLEL_QUERY,
    BCL_REGEX,
    BCL_XML,
    BCL_DYNAMIC,
    BCL_PROPERTY,
    BCL_FRAMEWORK_MEMBER,
    BCL_PARAMETER,
    BCL_NUMBER_FORMAT,
    BCL_VERSION
} bcl_kind;
enum { BCL_NOT_STARTED, BCL_RUNNABLE, BCL_RUNNING, BCL_FINISHED, BCL_DELAYED, BCL_SUSPENDED };
struct bcl_object {
    bcl_object *next, *same_hash;
    xxemul_dotnet_vm *vm;
    uint32_t reference;
    bcl_kind kind;
    bcl_module *module;
    size_t index;
    uint8_t *bytes;
    size_t length, capacity, position;
    unsigned closed, codec, decoded, channel, insensitive;
    uint32_t source;
    char *name;
    xxemul_dotnet_value target;
    uint32_t method_token;
    const char *reflected_type, *declaring_type; /* Names of the metadata, the VM or the library table. */
    uint32_t monitor_depth, monitor_owner;
    uint8_t heap_traced;
    bcl_collection *collection;
    bcl_linq *linq;
};
struct bcl_module {
    bcl_module *next;
    const xxemul_dotnet_program *program;
    xxemul_dotnet_vm *vm;
    int owned, invoking;
    char *location;
};
enum {
    TYPE_System_Runtime_InteropServices_Marshal = 1,
    TYPE_System_Object = 2,
    TYPE_System_Exception = 3,
    TYPE_System_Type = 4,
    TYPE_System_Version = 5,
    TYPE_System_Environment = 6,
    TYPE_System_Math = 7,
    TYPE_System_Text_UTF8Encoding = 8,
    TYPE_System_Text_Encoding = 9,
    TYPE_System_Console = 10,
    TYPE_System_IO_TextWriter = 11,
    TYPE_System_Reflection_Assembly = 12,
    TYPE_System_Reflection_MethodBase = 13,
    TYPE_System_Reflection_MethodInfo = 14,
    TYPE_System_Resources_ResourceManager = 15,
    TYPE_System_IO_MemoryStream = 16,
    TYPE_System_IO_Compression_DeflateStream = 17,
    TYPE_System_IO_Compression_GZipStream = 18,
    TYPE_ICSharpCode_SharpZipLib_Zip_Compression_Streams_InflaterInputStream = 19,
    TYPE_System_IO_Stream = 20,
    TYPE_System_IO_FileStream = 21,
    TYPE_System_IO_UnmanagedMemoryStream = 22,
    TYPE_System_Security_Cryptography_SHA256 = 23,
    TYPE_System_Security_Cryptography_HashAlgorithm = 24,
    TYPE_System_IDisposable = 25,
    TYPE_System_BitConverter = 26,
    TYPE_System_String = 27,
    TYPE_System_Int32 = 28,
    TYPE_System_AppDomain = 29,
    TYPE_System_ResolveEventHandler = 30,
    TYPE_System_IO_Path = 31,
    TYPE_System_IO_Directory = 32,
    TYPE_System_IO_File = 33,
    TYPE_System_Enum = 34,
    TYPE_System_ValueType = 35,
    TYPE_Primitive = 36,
    TYPE_System_Text_StringBuilder = 37,
};
static const char *const bcl_type_names[] = {
    NULL,
    [TYPE_System_Runtime_InteropServices_Marshal] = "System.Runtime.InteropServices.Marshal",
    [TYPE_System_Object] = "System.Object",
    [TYPE_System_Exception] = "System.Exception",
    [TYPE_System_Type] = "System.Type",
    [TYPE_System_Version] = "System.Version",
    [TYPE_System_Environment] = "System.Environment",
    [TYPE_System_Math] = "System.Math",
    [TYPE_System_Text_UTF8Encoding] = "System.Text.UTF8Encoding",
    [TYPE_System_Text_Encoding] = "System.Text.Encoding",
    [TYPE_System_Console] = "System.Console",
    [TYPE_System_IO_TextWriter] = "System.IO.TextWriter",
    [TYPE_System_Reflection_Assembly] = "System.Reflection.Assembly",
    [TYPE_System_Reflection_MethodBase] = "System.Reflection.MethodBase",
    [TYPE_System_Reflection_MethodInfo] = "System.Reflection.MethodInfo",
    [TYPE_System_Resources_ResourceManager] = "System.Resources.ResourceManager",
    [TYPE_System_IO_MemoryStream] = "System.IO.MemoryStream",
    [TYPE_System_IO_Compression_DeflateStream] = "System.IO.Compression.DeflateStream",
    [TYPE_System_IO_Compression_GZipStream] = "System.IO.Compression.GZipStream",
    [TYPE_ICSharpCode_SharpZipLib_Zip_Compression_Streams_InflaterInputStream] = "ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream",
    [TYPE_System_IO_Stream] = "System.IO.Stream",
    [TYPE_System_IO_FileStream] = "System.IO.FileStream",
    [TYPE_System_IO_UnmanagedMemoryStream] = "System.IO.UnmanagedMemoryStream",
    [TYPE_System_Security_Cryptography_SHA256] = "System.Security.Cryptography.SHA256",
    [TYPE_System_Security_Cryptography_HashAlgorithm] = "System.Security.Cryptography.HashAlgorithm",
    [TYPE_System_IDisposable] = "System.IDisposable",
    [TYPE_System_BitConverter] = "System.BitConverter",
    [TYPE_System_String] = "System.String",
    [TYPE_System_Int32] = "System.Int32",
    [TYPE_System_AppDomain] = "System.AppDomain",
    [TYPE_System_ResolveEventHandler] = "System.ResolveEventHandler",
    [TYPE_System_IO_Path] = "System.IO.Path",
    [TYPE_System_IO_Directory] = "System.IO.Directory",
    [TYPE_System_IO_File] = "System.IO.File",
    [TYPE_System_Enum] = "System.Enum",
    [TYPE_System_ValueType] = "System.ValueType",
};
enum {
    METHOD_GetLastWin32Error = 1,
    METHOD__ctor = 2,
    METHOD_GetType = 3,
    METHOD_ReferenceEquals = 4,
    METHOD_ToString = 5,
    METHOD_get_Message = 6,
    METHOD_get_InnerException = 7,
    METHOD_GetTypeFromHandle = 8,
    METHOD_get_FullName = 9,
    METHOD_get_NewLine = 10,
    METHOD_Round = 11,
    METHOD_Floor = 12,
    METHOD_Ceiling = 13,
    METHOD_Sqrt = 14,
    METHOD_Abs = 15,
    METHOD_Truncate = 16,
    METHOD_Pow = 17,
    METHOD_get_UTF8 = 18,
    METHOD_set_OutputEncoding = 19,
    METHOD_get_Error = 20,
    METHOD_get_Out = 21,
    METHOD_Write = 22,
    METHOD_WriteLine = 23,
    METHOD_GetExecutingAssembly = 24,
    METHOD_GetCallingAssembly = 25,
    METHOD_GetEntryAssembly = 26,
    METHOD_Load = 27,
    METHOD_get_Location = 28,
    METHOD_GetManifestResourceStream = 29,
    METHOD_get_EntryPoint = 30,
    METHOD_GetParameters = 31,
    METHOD_Invoke = 32,
    METHOD_GetObject = 33,
    METHOD_Close = 34,
    METHOD_Dispose = 35,
    METHOD_ToArray = 36,
    METHOD_Read = 37,
    METHOD_Flush = 38,
    METHOD_Seek = 39,
    METHOD_get_Length = 40,
    METHOD_get_Position = 41,
    METHOD_Create = 42,
    METHOD_ComputeHash = 43,
    METHOD_GetBytes = 44,
    METHOD_ToInt32 = 45,
    METHOD_ToInt64 = 46,
    METHOD_Concat = 47,
    METHOD_op_Equality = 48,
    METHOD_Equals = 49,
    METHOD_op_Inequality = 50,
    METHOD_Replace = 51,
    METHOD_ToLower = 52,
    METHOD_ToLowerInvariant = 53,
    METHOD_ToUpperInvariant = 54,
    METHOD_StartsWith = 55,
    METHOD_Substring = 56,
    METHOD_get_Chars = 57,
    METHOD_Parse = 58,
    METHOD_get_CurrentDomain = 59,
    METHOD_add_AssemblyResolve = 60,
    METHOD_GetDirectoryName = 61,
    METHOD_GetFileName = 62,
    METHOD_GetFileNameWithoutExtension = 63,
    METHOD_GetFiles = 64,
    METHOD_Exists = 65,
    METHOD_OpenRead = 66,
    METHOD_Format = 67,
    METHOD_GetHashCode = 68,
    METHOD_ReadByte, METHOD_WriteByte, METHOD_set_Position, METHOD_CopyTo, METHOD_MemberwiseClone,
};
static const char *const bcl_name_names[] = {
    NULL,
    [METHOD_GetLastWin32Error] = "GetLastWin32Error",
    [METHOD__ctor] = ".ctor",
    [METHOD_GetType] = "GetType",
    [METHOD_ReferenceEquals] = "ReferenceEquals",
    [METHOD_ToString] = "ToString",
    [METHOD_get_Message] = "get_Message",
    [METHOD_get_InnerException] = "get_InnerException",
    [METHOD_GetTypeFromHandle] = "GetTypeFromHandle",
    [METHOD_get_FullName] = "get_FullName",
    [METHOD_get_NewLine] = "get_NewLine",
    [METHOD_Round] = "Round",
    [METHOD_Floor] = "Floor",
    [METHOD_Ceiling] = "Ceiling",
    [METHOD_Sqrt] = "Sqrt",
    [METHOD_Abs] = "Abs",
    [METHOD_Truncate] = "Truncate",
    [METHOD_Pow] = "Pow",
    [METHOD_get_UTF8] = "get_UTF8",
    [METHOD_set_OutputEncoding] = "set_OutputEncoding",
    [METHOD_get_Error] = "get_Error",
    [METHOD_get_Out] = "get_Out",
    [METHOD_Write] = "Write",
    [METHOD_WriteLine] = "WriteLine",
    [METHOD_GetExecutingAssembly] = "GetExecutingAssembly",
    [METHOD_GetCallingAssembly] = "GetCallingAssembly",
    [METHOD_GetEntryAssembly] = "GetEntryAssembly",
    [METHOD_Load] = "Load",
    [METHOD_get_Location] = "get_Location",
    [METHOD_GetManifestResourceStream] = "GetManifestResourceStream",
    [METHOD_get_EntryPoint] = "get_EntryPoint",
    [METHOD_GetParameters] = "GetParameters",
    [METHOD_Invoke] = "Invoke",
    [METHOD_GetObject] = "GetObject",
    [METHOD_Close] = "Close",
    [METHOD_Dispose] = "Dispose",
    [METHOD_ToArray] = "ToArray",
    [METHOD_Read] = "Read",
    [METHOD_Flush] = "Flush",
    [METHOD_Seek] = "Seek",
    [METHOD_get_Length] = "get_Length",
    [METHOD_get_Position] = "get_Position",
    [METHOD_Create] = "Create",
    [METHOD_ComputeHash] = "ComputeHash",
    [METHOD_GetBytes] = "GetBytes",
    [METHOD_ToInt32] = "ToInt32",
    [METHOD_ToInt64] = "ToInt64",
    [METHOD_Concat] = "Concat",
    [METHOD_op_Equality] = "op_Equality",
    [METHOD_Equals] = "Equals",
    [METHOD_op_Inequality] = "op_Inequality",
    [METHOD_Replace] = "Replace",
    [METHOD_ToLower] = "ToLower",
    [METHOD_ToLowerInvariant] = "ToLowerInvariant",
    [METHOD_ToUpperInvariant] = "ToUpperInvariant",
    [METHOD_StartsWith] = "StartsWith",
    [METHOD_Substring] = "Substring",
    [METHOD_get_Chars] = "get_Chars",
    [METHOD_Parse] = "Parse",
    [METHOD_get_CurrentDomain] = "get_CurrentDomain",
    [METHOD_add_AssemblyResolve] = "add_AssemblyResolve",
    [METHOD_GetDirectoryName] = "GetDirectoryName",
    [METHOD_GetFileName] = "GetFileName",
    [METHOD_GetFileNameWithoutExtension] = "GetFileNameWithoutExtension",
    [METHOD_GetFiles] = "GetFiles",
    [METHOD_Exists] = "Exists",
    [METHOD_OpenRead] = "OpenRead",
    [METHOD_Format] = "Format",
    [METHOD_GetHashCode] = "GetHashCode",
    [METHOD_ReadByte] = "ReadByte",
    [METHOD_WriteByte] = "WriteByte",
    [METHOD_set_Position] = "set_Position",
    [METHOD_CopyTo] = "CopyTo",
    [METHOD_MemberwiseClone] = "MemberwiseClone",
};

struct xxemul_dotnet_bcl_host {
    xxemul_dotnet_bcl_config config;
    xxemul_dotnet_bcl_statistics statistics;
    bcl_module *modules, *entry_module;
    bcl_object *objects, *resolver;
    bcl_object **buckets; /* records by handle; without it lookup() scans */
    size_t bucket_count, object_count;
    size_t module_count, native_bytes, output_bytes;
    uint64_t remaining_instructions;
    xxemul_dotnet_bcl_pinvoke_callback pinvoke_callback;
    void *pinvoke_context;
    int windows_marshalling;
    uint64_t max_native_instructions, remaining_native_instructions;
    uint32_t native_last_error, exit_code;
    uint32_t thread_id, thread_reference, next_thread_id;
    uint64_t wait_milliseconds;
    struct bcl_monitor_waiter *waiters;
    unsigned executing, invoke_depth, exit_requested, native_address_fault, linq_depth;
    struct bcl_root *roots;
    struct dynamic_library_operator *library_operators; /* For the runtime binder, built on first use. */
    size_t library_operator_count;
    int (*input_callback)(void *);
    void *input_context;
    int input_skip_lf;
    int input_pending;
    struct clock_culture *clock_culture; /* The last culture that formatted a date. */
    struct number_culture *number_cultures; /* Loaded by name. */
    const struct number_culture *number_current; /* NULL: find it again. */
    xxemul_dotnet_vm *culture_vm; /* Of the two objects. 0 is the culture of the user. */
    uint32_t current_culture, current_ui_culture;
    uint64_t guid_count;
    char user_culture[96];
    char *entry_path, *filesystem_root;
    uint32_t process_id;
    int argc;
    const char *const *argv;
    bcl_virtual_file *files;
    char diagnostic[512];
};

/* What a native service holds while guest code that it calls can collect:
 * locals, a value at every stride bytes of an array, a handle, and temporary
 * containers. A service that lets its callbacks collect (see
 * xxemul_dotnet_vm_collect_callbacks) keeps every reference it will use again
 * in its arguments, in a record of a live object or in one of these. */
typedef struct bcl_root {
    struct bcl_root *previous;
    const xxemul_dotnet_vm *vm;
    const xxemul_dotnet_value *values[4];
    const xxemul_dotnet_value *span;
    size_t count, stride;
    const uint32_t *reference;
    const bcl_collection *collection;
    const struct linq_cursor *cursor;
    const struct linq_groups *groups;
} bcl_root;

static void host_root(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_vm *vm, bcl_root *root)
{
    root->vm = vm;
    root->previous = h->roots;
    h->roots = root;
}
static void host_unroot(xxemul_dotnet_bcl_host *h, const bcl_root *root)
{
    h->roots = root->previous;
}
static void bcl_roots_visit(const xxemul_dotnet_bcl_host *h, const xxemul_dotnet_vm *vm,
                            void (*visit)(void *, uint32_t), void *visitor);

static xxemul_status bcl_dispatch(void *, xxemul_dotnet_vm *, const xxemul_dotnet_method_info *, const xxemul_dotnet_value *, size_t, xxemul_dotnet_value *);
enum { BUILDER_BOUND_LENGTH = 1, BUILDER_BOUND_CHAR, BUILDER_BOUND_SET_LENGTH, BUILDER_BOUND_APPEND_CHAR, BUILDER_BOUND_APPEND_STRING };
static int bcl_assignable(void *, const char *, const char *);
static int bcl_runnable(const bcl_object *);
static int framework_assembly(const char *assembly);
static int primitive_signature(const xxemul_dotnet_method_info *method, uint8_t primitive);
static void bcl_collection_free(xxemul_dotnet_bcl_host *h, bcl_collection *collection);
static void bcl_collection_visit(const bcl_collection *collection, void (*visit)(void *, uint32_t), void *visitor);
static void bcl_linq_free(xxemul_dotnet_bcl_host *h, bcl_linq *record);
static void bcl_linq_visit(const bcl_linq *record, void (*visit)(void *, uint32_t), void *visitor);
static xxemul_status bcl_tuple_string(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value, char **, size_t *, int *);
static xxemul_status bcl_keyvalue_text(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const xxemul_dotnet_type *,
    xxemul_dotnet_value, char **, size_t *);
static xxemul_status bcl_builder_string(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, uint32_t, char **, size_t *);
static xxemul_status bcl_member_text(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const bcl_object *, char **, size_t *);
struct number_culture;
/* NULL is the current culture. */
static xxemul_status bcl_decimal_text(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value, const struct number_culture *, char **, size_t *);
static xxemul_status bcl_decimal_format(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value,
    const struct number_culture *, const char *, size_t, char **, size_t *);
static xxemul_status bcl_decimal_field(xxemul_dotnet_vm *, const char *, int, xxemul_dotnet_value *, int *);
static xxemul_status bcl_clock_field(xxemul_dotnet_vm *, const char *, const char *, int, xxemul_dotnet_value *, int *);
static xxemul_status bcl_guid_format(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value,
                                     const char *, size_t, char **, size_t *);
static xxemul_status bcl_clock_format(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, const char *, xxemul_dotnet_value,
                                      xxemul_dotnet_value, const char *, size_t, char **, size_t *);
static xxemul_status bcl_clock_order(xxemul_dotnet_vm *, const xxemul_dotnet_type *, xxemul_dotnet_value,
    xxemul_dotnet_value, int32_t *);
static xxemul_status bcl_decimal_order(xxemul_dotnet_vm *, xxemul_dotnet_value, xxemul_dotnet_value, int32_t *);
static xxemul_status bcl_decimal_table_hash(xxemul_dotnet_vm *, xxemul_dotnet_value, uint32_t *);
#ifdef _WIN32
static xxemul_status bcl_linguistic_compare(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *,
    xxemul_dotnet_value, xxemul_dotnet_value, int32_t *);
#endif
static int bcl_invariant_provider(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value);
/* The numbers of a format provider, NULL of the current culture. */
static xxemul_status number_provider(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value, const struct number_culture **);
static const char *bcl_culture_name(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value);
static xxemul_status culture_guest_format(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, xxemul_dotnet_value, const char *, xxemul_dotnet_value *, int *);
static int32_t version_compare(const bcl_object *, const bcl_object *);
static uint32_t version_hash(const bcl_object *);
static bcl_object *version_record(xxemul_dotnet_vm *, xxemul_dotnet_value);
static void version_text(const bcl_object *, int, char [64]);
static int version_fields(const bcl_object *);
static xxemul_status aggregate_length(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, uint32_t, size_t *);
static xxemul_status aggregate_item(xxemul_dotnet_bcl_host *, xxemul_dotnet_vm *, uint32_t, size_t, xxemul_dotnet_value *);
static int culture_same(xxemul_dotnet_vm *, xxemul_dotnet_value, xxemul_dotnet_value);
static uint64_t stopwatch_frequency(void);
static xxemul_dotnet_value value(xxemul_dotnet_value_kind kind, uint64_t bits)
{
    xxemul_dotnet_value v;
    v.kind = kind;
    v.bits = bits;
    return v;
}
static xxemul_dotnet_value object_value(uint32_t reference)
{
    return value(XXEMUL_DOTNET_VALUE_OBJECT, reference);
}
static xxemul_status host_fail(xxemul_dotnet_bcl_host *h, xxemul_status status, const char *format, ...)
{
    va_list ap;
    if (!h->diagnostic[0]) {
        va_start(ap, format);
        vsnprintf(h->diagnostic, sizeof(h->diagnostic), format, ap);
        va_end(ap);
    }
    return status;
}
/* The framework the program was built for decides old behaviour, as in the CLR. */
static unsigned bcl_target_framework(const xxemul_dotnet_bcl_host *h)
{
    return h->entry_module ? h->entry_module->program->target_framework : 0;
}
static void *host_alloc(xxemul_dotnet_bcl_host *h, size_t bytes)
{
    void *p;
    if (!bytes) bytes = 1;
    if (bytes > h->config.max_native_bytes - h->native_bytes) return NULL;
    p = calloc(bytes, 1);
    if (p) h->native_bytes += bytes;
    return p;
}
static void host_free(xxemul_dotnet_bcl_host *h, void *p, size_t bytes)
{
    if (!p) return;
    if (!bytes) bytes = 1;
    free(p);
    h->native_bytes -= bytes;
}
static char *host_string(xxemul_dotnet_bcl_host *h, const char *s, size_t n)
{
    char *p;
    if (n == SIZE_MAX || !(p = host_alloc(h, n + 1))) return NULL;
    if (n) memcpy(p, s, n);
    return p;
}
static size_t lookup_bucket(const xxemul_dotnet_bcl_host *h, uint32_t reference)
{
    return (size_t)((reference * UINT32_C(0x9e3779b1)) >> 7) & (h->bucket_count - 1);
}
static bcl_object *lookup(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_vm *vm, uint32_t reference)
{
    bcl_object *o;
    if (h->buckets) {
        for (o = h->buckets[lookup_bucket(h, reference)]; o; o = o->same_hash)
            if (o->vm == vm && o->reference == reference) return o;
        return NULL;
    }
    for (o = h->objects; o; o = o->next)
        if (o->vm == vm && o->reference == reference) return o;
    return NULL;
}
/* Doubles the table when it is full. Without memory for it the old table, or
 * the scan, stays in use. */
static void lookup_grow(xxemul_dotnet_bcl_host *h)
{
    size_t count = h->bucket_count ? h->bucket_count * 2 : 256;
    bcl_object **buckets, *o;
    if (h->object_count < h->bucket_count || count > SIZE_MAX / sizeof(*buckets) || count > (size_t)1 << 28) return;
    buckets = host_alloc(h, count * sizeof(*buckets));
    if (!buckets) return;
    host_free(h, h->buckets, h->bucket_count * sizeof(*buckets));
    h->buckets = buckets;
    h->bucket_count = count;
    for (o = h->objects; o; o = o->next) { /* newest first, as in the scan */
        bcl_object **slot = &buckets[lookup_bucket(h, o->reference)];
        while (*slot) slot = &(*slot)->same_hash;
        o->same_hash = NULL;
        *slot = o;
    }
}
static void lookup_remove(xxemul_dotnet_bcl_host *h, bcl_object *object)
{
    bcl_object **link;
    --h->object_count;
    if (!h->buckets) return;
    for (link = &h->buckets[lookup_bucket(h, object->reference)]; *link; link = &(*link)->same_hash)
        if (*link == object) {
            *link = object->same_hash;
            return;
        }
}
static bcl_object *attach_new(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, bcl_kind kind)
{
    bcl_object *o = host_alloc(h, sizeof(*o));
    if (!o) return NULL;
    o->vm = vm;
    o->reference = reference;
    o->kind = kind;
    o->next = h->objects;
    h->objects = o;
    ++h->object_count;
    if (h->buckets) {
        /* The newest record of a handle comes first, as in the scan. */
        bcl_object **slot = &h->buckets[lookup_bucket(h, reference)];
        o->same_hash = *slot;
        *slot = o;
    }
    lookup_grow(h);
    return o;
}
static bcl_object *attach(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, bcl_kind kind)
{
    bcl_object *o = lookup(h, vm, reference);
    if (o) return o->kind == kind ? o : NULL;
    return attach_new(h, vm, reference, kind);
}
static xxemul_status new_host_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *type, bcl_kind kind, bcl_object **out)
{
    uint32_t reference;
    xxemul_status status = xxemul_dotnet_vm_new_object(vm, type, &reference);
    if (status != XXEMUL_STATUS_OK) return status;
    *out = attach_new(h, vm, reference, kind);
    return *out ? XXEMUL_STATUS_OK : host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "BCL host storage budget reached");
}

static xxemul_status bcl_type_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, xxemul_dotnet_value *out)
{
    bcl_object *o;
    xxemul_status status;
    for (o = h->objects; o; o = o->next)
        if (o->vm == vm && o->kind == BCL_TYPE && o->name && !strcmp(o->name, name)) {
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    status = new_host_object(h, vm, "System.Type", BCL_TYPE, &o);
    if (status != XXEMUL_STATUS_OK) return status;
    o->name = host_string(h, name, strlen(name));
    if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
    *out = object_value(o->reference);
    return XXEMUL_STATUS_OK;
}
static const char *get_string(xxemul_dotnet_vm *vm, xxemul_dotnet_value v, size_t *size)
{
    if (size) *size = 0;
    return v.kind == XXEMUL_DOTNET_VALUE_OBJECT && v.bits <= UINT32_MAX ? xxemul_dotnet_vm_get_string(vm, (uint32_t)v.bits, size) : NULL;
}
static int integer(xxemul_dotnet_value v, int64_t *n)
{
    if (v.kind == XXEMUL_DOTNET_VALUE_I4) {
        int32_t x;
        uint32_t bits = (uint32_t)v.bits;
        memcpy(&x, &bits, 4);
        *n = x;
        return 1;
    }
    if (v.kind == XXEMUL_DOTNET_VALUE_I8 || v.kind == XXEMUL_DOTNET_VALUE_NATIVE) {
        memcpy(n, &v.bits, 8);
        return 1;
    }
    return 0;
}
static xxemul_status text_result(xxemul_dotnet_vm *vm, const char *s, size_t n, xxemul_dotnet_value *out)
{
    uint32_t r;
    xxemul_status status = xxemul_dotnet_vm_new_string(vm, s, n, &r);
    if (status == XXEMUL_STATUS_OK) *out = object_value(r);
    return status;
}
static size_t utf8_write(char *text, uint32_t ch)
{
    if (ch < 0x80) {
        text[0] = (char)ch;
        return 1;
    }
    if (ch < 0x800) {
        text[0] = (char)(0xc0 | (ch >> 6));
        text[1] = (char)(0x80 | (ch & 63));
        return 2;
    }
    if (ch < 0x10000) {
        text[0] = (char)(0xe0 | (ch >> 12));
        text[1] = (char)(0x80 | ((ch >> 6) & 63));
        text[2] = (char)(0x80 | (ch & 63));
        return 3;
    }
    text[0] = (char)(0xf0 | (ch >> 18));
    text[1] = (char)(0x80 | ((ch >> 12) & 63));
    text[2] = (char)(0x80 | ((ch >> 6) & 63));
    text[3] = (char)(0x80 | (ch & 63));
    return 4;
}

/* Preserve the encoder's pairing of adjacent high and low surrogates, even
 * when they came from separate UTF8 sequences in the original string. */
static size_t utf16_slice(utf16_reader reader, size_t start, size_t count, char *out)
{
    size_t i, n = 0;
    uint16_t unit = 0, high = 0;
    char bytes[4];
    for (i = 0; i < start; ++i) (void)utf16_next(&reader, &unit);
    for (i = 0; i < count; ++i) {
        uint32_t ch;
        size_t used;
        (void)utf16_next(&reader, &unit);
        ch = unit;
        if (high) {
            if (unit >= 0xdc00 && unit <= 0xdfff) {
                ch = 0x10000u + (((uint32_t)high - 0xd800u) << 10) + unit - 0xdc00u;
            } else {
                used = utf8_write(bytes, high);
                if (out) memcpy(out + n, bytes, used);
                n += used;
            }
            high = 0;
        }
        if (ch >= 0xd800 && ch <= 0xdbff) high = unit;
        else {
            used = utf8_write(bytes, ch);
            if (out) memcpy(out + n, bytes, used);
            n += used;
        }
    }
    if (high) {
        size_t used = utf8_write(bytes, high);
        if (out) memcpy(out + n, bytes, used);
        n += used;
    }
    return n;
}

static xxemul_status units_to_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const uint16_t *p, size_t count, xxemul_dotnet_value *out)
{
    size_t i, n = 0;
    char *text;
    xxemul_status status;
    if (count > (SIZE_MAX - 1) / 3 || !(text = host_alloc(h, count * 3 + 1))) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < count; ++i) {
        uint32_t ch = p[i];
        if (ch >= 0xd800 && ch <= 0xdbff && i + 1 < count && p[i + 1] >= 0xdc00 && p[i + 1] <= 0xdfff) {
            ch = 0x10000 + ((ch - 0xd800) << 10) + p[++i] - 0xdc00;
        }
        n += utf8_write(text + n, ch);
    }
    status = text_result(vm, text, n, out);
    host_free(h, text, count * 3 + 1);
    return status;
}
static xxemul_status bytes_result(xxemul_dotnet_vm *vm, const uint8_t *p, size_t n, xxemul_dotnet_value *out)
{
    uint32_t r;
    size_t i;
    xxemul_status status = xxemul_dotnet_vm_new_array(vm, "System.Byte", n, &r);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < n; ++i)
        if ((status = xxemul_dotnet_vm_array_set(vm, r, i, value(XXEMUL_DOTNET_VALUE_I4, p[i]))) != XXEMUL_STATUS_OK) return status;
    *out = object_value(r);
    return XXEMUL_STATUS_OK;
}
static xxemul_status byte_array(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value array, uint8_t **data, size_t *size)
{
    const char *type;
    size_t i;
    xxemul_dotnet_value item;
    xxemul_status status;
    *data = NULL;
    *size = 0;
    if (array.kind != XXEMUL_DOTNET_VALUE_OBJECT || array.bits > UINT32_MAX || !(type = xxemul_dotnet_vm_object_type(vm, (uint32_t)array.bits)) ||
        strcmp(type, "System.Byte[]") || xxemul_dotnet_vm_array_length(vm, (uint32_t)array.bits, size) != XXEMUL_STATUS_OK || *size > h->config.max_image_bytes)
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    *data = host_alloc(h, *size);
    if (!*data) return XXEMUL_STATUS_LIMIT_REACHED;
    for (i = 0; i < *size; ++i) {
        status = xxemul_dotnet_vm_array_get(vm, (uint32_t)array.bits, i, &item);
        if (status != XXEMUL_STATUS_OK || item.kind != XXEMUL_DOTNET_VALUE_I4 || item.bits > 255) {
            host_free(h, *data, *size);
            *data = NULL;
            return XXEMUL_STATUS_DECODE_ERROR;
        }
        (*data)[i] = (uint8_t)item.bits;
    }
    return XXEMUL_STATUS_OK;
}
static bcl_module *module_for(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_program *program)
{
    bcl_module *m;
    for (m = h->modules; m; m = m->next)
        if (m->program == program) return m;
    return NULL;
}
static bcl_module *register_module(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_program *program, int owned, const char *location)
{
    bcl_module *m = module_for(h, program);
    if (m) return m;
    if (h->module_count >= h->config.max_loaded_assemblies || !(m = host_alloc(h, sizeof(*m)))) return NULL;
    m->program = program;
    m->owned = owned;
    m->location = host_string(h, location, strlen(location));
    if (!m->location) {
        host_free(h, m, sizeof(*m));
        return NULL;
    }
    m->next = h->modules;
    h->modules = m;
    ++h->module_count;
    ++h->statistics.assemblies_loaded;
    return m;
}
static xxemul_status assembly_object(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_module *module, xxemul_dotnet_value *out)
{
    bcl_object *o;
    xxemul_status status;
    if (!module) {
        *out = object_value(0);
        return XXEMUL_STATUS_OK;
    }
    for (o = h->objects; o; o = o->next)
        if (o->vm == vm && o->kind == BCL_ASSEMBLY && o->module == module) {
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    status = new_host_object(h, vm, "System.Reflection.Assembly", BCL_ASSEMBLY, &o);
    if (status == XXEMUL_STATUS_OK) {
        o->module = module;
        *out = object_value(o->reference);
    }
    return status;
}
static const char *parent_type(const char *type)
{
    if (!strncmp(type, "System.Runtime.CompilerServices.CallSite`1<", sizeof("System.Runtime.CompilerServices.CallSite`1<") - 1))
        return "System.Runtime.CompilerServices.CallSite";
    if (!strcmp(type, "System.Text.UTF8Encoding") || !strcmp(type, "System.Text.ASCIIEncoding") ||
        !strcmp(type, "System.Text.UnicodeEncoding")) return "System.Text.Encoding";
    if (!strcmp(type, "System.IO.MemoryStream") || !strcmp(type, "System.IO.FileStream") || !strcmp(type, "System.IO.UnmanagedMemoryStream") ||
        !strcmp(type, "System.IO.Compression.DeflateStream") || !strcmp(type, "System.IO.Compression.GZipStream") ||
        !strcmp(type, "ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream"))
        return "System.IO.Stream";
    if (!strcmp(type, "System.IO.Stream") || !strcmp(type, "System.Security.Cryptography.HashAlgorithm")) return "System.IDisposable";
    if (!strcmp(type, "System.IO.StringReader") || !strcmp(type, "System.IO.StreamReader")) return "System.IO.TextReader";
    if (!strcmp(type, "System.IO.TextReader")) return "System.IDisposable";
    if (!strcmp(type, "System.IO.StringWriter") || !strcmp(type, "System.IO.StreamWriter")) return "System.IO.TextWriter";
    if (!strcmp(type, "System.IO.TextWriter")) return "System.IDisposable";
    if (!strcmp(type, "System.Threading.ManualResetEvent") || !strcmp(type, "System.Threading.AutoResetEvent"))
        return "System.Threading.EventWaitHandle";
    if (!strcmp(type, "System.Threading.Timer") || !strcmp(type, "System.Threading.SemaphoreSlim")) return "System.IDisposable";
    if (!strcmp(type, "System.Threading.EventWaitHandle")) return "System.Threading.WaitHandle";
    if (!strncmp(type, "System.Threading.Tasks.Task`1<", sizeof("System.Threading.Tasks.Task`1<") - 1))
        return "System.Threading.Tasks.Task";
    if (!strcmp(type, "System.Threading.WaitHandle")) return "System.IDisposable";
    if (!strcmp(type, "System.Text.RegularExpressions.Match")) return "System.Text.RegularExpressions.Group";
    if (!strcmp(type, "System.Text.RegularExpressions.Group")) return "System.Text.RegularExpressions.Capture";
    if (!strcmp(type, "System.Text.RegularExpressions.Capture")) return "System.Object";
    if (!strcmp(type, "System.Security.Cryptography.SHA256") || !strcmp(type, "System.Security.Cryptography.SHA256Managed"))
        return "System.Security.Cryptography.HashAlgorithm";
    if (!strcmp(type, "System.Reflection.MethodInfo")) return "System.Reflection.MethodBase";
    if (!strcmp(type, "System.Reflection.MethodBase")) return "System.Reflection.MemberInfo";
    if (!strcmp(type, "System.Reflection.PropertyInfo") || !strcmp(type, "System.Reflection.FieldInfo") ||
        !strcmp(type, "System.Type")) return "System.Reflection.MemberInfo";
    if (!strcmp(type, "System.ResolveEventHandler")) return "System.MulticastDelegate";
    if (!strcmp(type, "System.MulticastDelegate")) return "System.Delegate";
    if (!strcmp(type, "System.Xml.XmlDocument") || !strcmp(type, "System.Xml.XmlElement")) return "System.Xml.XmlNode";
    if (!strcmp(type, "System.Xml.XmlText")) return "System.Xml.XmlCharacterData";
    if (!strcmp(type, "System.Xml.XmlCharacterData")) return "System.Xml.XmlNode";
    if (!strcmp(type, "System.Xml.XmlException")) return "System.SystemException";
    if (!strcmp(type, "System.ObjectDisposedException")) return "System.InvalidOperationException";
    if (!strcmp(type, "System.FieldAccessException") || !strcmp(type, "System.MissingMethodException")) return "System.MemberAccessException";
    if (!strcmp(type, "System.MemberAccessException")) return "System.SystemException";
    if (!strcmp(type, "System.SystemException") || !strcmp(type, "System.ApplicationException")) return "System.Exception";
    if (!strcmp(type, "System.Reflection.TargetInvocationException")) return "System.ApplicationException";
    if (!strcmp(type, "System.Reflection.TargetParameterCountException")) return "System.ApplicationException";
    if (!strcmp(type, "System.IO.InvalidDataException") || !strcmp(type, "System.IO.FileNotFoundException") || !strcmp(type, "System.IO.DirectoryNotFoundException"))
        return "System.IO.IOException";
    if (!strcmp(type, "System.ArgumentOutOfRangeException") || !strcmp(type, "System.ArgumentNullException")) return "System.ArgumentException";
    if (!strcmp(type, "System.ArgumentException") || !strcmp(type, "System.InvalidOperationException") || !strcmp(type, "System.NullReferenceException") ||
        !strcmp(type, "System.IndexOutOfRangeException") || !strcmp(type, "System.DivideByZeroException") || !strcmp(type, "System.OverflowException") ||
        !strcmp(type, "System.NotSupportedException") || !strcmp(type, "System.InvalidCastException") || !strcmp(type, "System.ObjectDisposedException") ||
        !strcmp(type, "System.FormatException") || !strcmp(type, "System.UnauthorizedAccessException") || !strcmp(type, "System.IO.IOException") ||
        !strcmp(type, "System.TypeLoadException") || !strcmp(type, "System.MissingMethodException") ||
        !strcmp(type, "System.Resources.MissingManifestResourceException") || !strcmp(type, "System.FieldAccessException") ||
        !strcmp(type, "System.BadImageFormatException") || !strcmp(type, "System.TypeInitializationException"))
        return "System.SystemException";
    return NULL;
}
/* The types of .NET Framework 4.8. An interface list has only those that
 * the base class does not implement. */
typedef struct library_type {
    const char *name;
    int16_t parent;
    uint32_t flags; /* TypeAttributes, but 1 value type and 2 members listed */
    uint16_t interface_begin, interface_count, member_begin, member_count;
} library_type;
typedef struct library_member {
    const char *name, *result, *parameters;
    uint16_t flags; /* Method attributes, 0x1000 generic, 0x2000 readable, 0x4000 writable,
                     * 0x8000 params array, for a property 0x200 default indexer, 0x800 a set accessor that is not public. */
    char kind;      /* M, P, F or C */
    const char *names; /* Of the type arguments up to a bar, then of the parameters; & marks out. */
} library_member;
enum { LIBRARY_MEMBERS = 2, LIBRARY_INTERFACE = 0x20, LIBRARY_ABSTRACT = 0x80, LIBRARY_SEALED = 0x100,
       LIBRARY_GENERIC = 0x1000, LIBRARY_READABLE = 0x2000, LIBRARY_WRITABLE = 0x4000, LIBRARY_CLOSED_SETTER = 0x800 };
#include "xxemul_dotnet_library.inc"

const xxemul_dotnet_class *xxemul_dotnet_library_enum(const char *name)
{
    size_t low = 0, high = sizeof(library_enums) / sizeof(*library_enums);
    while (low < high) {
        size_t middle = (low + high) / 2;
        int order = strcmp(name, library_enums[middle].name);
        if (!order) return library_enums + middle;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

static const library_type *library_find(const char *name)
{
    size_t low = 0, high = sizeof(library_types) / sizeof(*library_types);
    while (low < high) {
        size_t middle = (low + high) / 2;
        int order = strcmp(name, library_types[middle].name);
        if (!order) return library_types + middle;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

/* A class of the managed library that the table describes too: its members are those of the table. */
static int library_linked(const xxemul_dotnet_program *program, size_t type)
{
    return program->library_type_begin && type >= program->library_type_begin && type < program->type_def_count &&
           (library_find(program->types[type].name) || xxemul_dotnet_library_find_generic(program->types[type].name));
}

static const library_type *library_parent(const library_type *type)
{
    return type->parent < 0 ? NULL : library_types + type->parent;
}

const xxemul_dotnet_library_generic *xxemul_dotnet_library_find_generic(const char *name)
{
    size_t low = 0, high = sizeof(library_generics) / sizeof(*library_generics), length = strcspn(name, "<");
    if (!name[length] || !memchr(name, '`', length) || name[strlen(name) - 1] != '>') return NULL;
    while (low < high) {
        size_t middle = (low + high) / 2;
        int order = strncmp(name, library_generics[middle].name, length);
        if (!order) order = library_generics[middle].name[length] ? -1 : 0;
        if (!order) return library_generics + middle;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

int xxemul_dotnet_library_is(const char *source, const char *destination, int is_base)
{
    const library_type *start = library_find(source), *type, *last = start;
    const char *arguments = strchr(destination, '<');
    size_t i, definition = arguments ? (size_t)(arguments - destination) + 1 : 0;
    int unknown = 0;
    if (!start) return -1;
    if (!strcmp(destination, "System.Object")) return 1;
    for (type = start; type; last = type, type = library_parent(type)) {
        if (!strcmp(type->name, destination)) return 1;
        for (i = 0; i < type->interface_count; ++i) {
            const char *name = library_interfaces[type->interface_begin + i];
            if (!strcmp(name, destination)) return 1;
            /* Another argument can be compatible by variance. */
            if (definition && !strncmp(name, destination, definition)) unknown = 1;
        }
    }
    if (unknown || last->parent == -2) return -1;
    if (!is_base && (start->flags & (LIBRARY_ABSTRACT | LIBRARY_INTERFACE)) == LIBRARY_ABSTRACT) {
        const library_type *target = library_find(destination);
        /* The host gives some objects the name of their public base class. */
        if (definition || (target && (target->flags & LIBRARY_INTERFACE))) return -1;
        for (; target; target = library_parent(target)) if (target == start) return -1;
    }
    return 0;
}

static int bcl_assignable(void *context, const char *source, const char *destination)
{
    unsigned i;
    int answer;
    (void)context;
    if (!strcmp(source, destination) || !strcmp(destination, "System.Object")) return 1;
    if (!strcmp(source, "System.StringComparer"))
        return !strcmp(destination, "System.Collections.IComparer") ||
               !strcmp(destination, "System.Collections.IEqualityComparer") ||
               !strcmp(destination, "System.Collections.Generic.IComparer`1<System.String>") ||
               !strcmp(destination, "System.Collections.Generic.IEqualityComparer`1<System.String>");
    if (!strcmp(source, "System.Type")) {
        /* The object is a RuntimeType, which is not public. */
        static const char *const names[] = {
            "System.Reflection.TypeInfo", "System.Reflection.IReflectableType", "System.Runtime.Serialization.ISerializable", "System.ICloneable"};
        for (i = 0; i < sizeof(names) / sizeof(*names); ++i) if (!strcmp(destination, names[i])) return 1;
        return xxemul_dotnet_library_is(source, destination, 1) > 0;
    }
    if (!strcmp(source, "System.Reflection.MethodInfo") || !strcmp(source, "System.Reflection.ConstructorInfo") ||
        !strcmp(source, "System.Reflection.PropertyInfo") || !strcmp(source, "System.Reflection.FieldInfo") ||
        !strcmp(source, "System.Reflection.EventInfo") || !strcmp(source, "System.Reflection.Assembly") || !strcmp(source, "System.Reflection.Module"))
        /* The hidden classes of these objects add one interface. */
        return !strcmp(destination, "System.Runtime.Serialization.ISerializable") || xxemul_dotnet_library_is(source, destination, 1) > 0;
    if (!strcmp(source, "System.Collections.BitArray+BitArrayEnumeratorSimple"))
        return !strcmp(destination, "System.Collections.IEnumerator") || !strcmp(destination, "System.ICloneable");
    if (!strcmp(source, "System.Array+SZArrayEnumerator") || !strcmp(source, "System.Array+ArrayEnumerator"))
        return !strcmp(destination, "System.Collections.IEnumerator") || !strcmp(destination, "System.ICloneable");
    if (!strcmp(source, "System.CharEnumerator"))
        return !strcmp(destination, "System.Collections.IEnumerator") || !strcmp(destination, "System.ICloneable") ||
               !strcmp(destination, "System.IDisposable") || !strcmp(destination, "System.Collections.Generic.IEnumerator`1<System.Char>");
    if ((answer = xxemul_dotnet_library_is(source, destination, 0)) >= 0) return answer;
    for (i = 0; i < 32 && source; ++i) {
        if (!strcmp(source, destination)) return 1;
        source = parent_type(source);
    }
    return -1;
}
static xxemul_status buffer_reserve(xxemul_dotnet_bcl_host *h, bcl_object *o, size_t capacity)
{
    uint8_t *bytes;
    size_t target;
    if (capacity <= o->capacity) return XXEMUL_STATUS_OK;
    if (capacity > h->config.max_image_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    target = o->capacity ? o->capacity : h->config.max_image_bytes < 256 ? h->config.max_image_bytes : 256;
    while (target < capacity) {
        if (target > h->config.max_image_bytes / 2) {
            target = h->config.max_image_bytes;
            break;
        }
        target *= 2;
    }
    if (target > h->config.max_native_bytes - h->native_bytes + o->capacity) return XXEMUL_STATUS_LIMIT_REACHED;
    bytes = realloc(o->bytes, target);
    if (!bytes) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memset(bytes + o->capacity, 0, target - o->capacity);
    h->native_bytes += target - o->capacity;
    o->bytes = bytes;
    o->capacity = target;
    return XXEMUL_STATUS_OK;
}
static xxemul_status sync_array_stream(xxemul_dotnet_vm *vm, bcl_object *o)
{
    size_t i;
    xxemul_dotnet_value item;
    xxemul_status status;
    if (o->codec || !o->insensitive || !o->source) return XXEMUL_STATUS_OK;
    for (i = 0; i < o->length; ++i) {
        if ((status = xxemul_dotnet_vm_array_get(vm, o->source, i, &item)) != XXEMUL_STATUS_OK) return status;
        if (item.kind != XXEMUL_DOTNET_VALUE_I4 || item.bits > 255) return XXEMUL_STATUS_DECODE_ERROR;
        o->bytes[i] = (uint8_t)item.bits;
    }
    return XXEMUL_STATUS_OK;
}
typedef struct bcl_decode_sink {
    uint8_t *bytes;
    size_t capacity, position;
    int limit_reached;
} bcl_decode_sink;
static ssize_t decode_write(xx_io_device *device, const void *data, size_t size)
{
    bcl_decode_sink *sink = device->priv;
    if (size > sink->capacity - sink->position) {
        sink->limit_reached = 1;
        return -1;
    }
    if (size) memcpy(sink->bytes + sink->position, data, size);
    sink->position += size;
    return (ssize_t)size;
}
static int64_t decode_tell(xx_io_device *device)
{
    return (int64_t)((bcl_decode_sink *)device->priv)->position;
}
enum { BCL_DEFLATE_WRITE = 4 };

/* Finish a raw Deflate stream at Dispose. Keep the staging area within
 * the host byte budget and respect a non-expandable MemoryStream. */
static xxemul_status stream_finish_deflate(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o)
{
    bcl_object *destination = lookup(h, vm, o->source);
    size_t i, written, capacity;
    uint8_t *compressed;
    xxemul_status status = XXEMUL_STATUS_OK;
    if (!destination || destination->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
    if (!o->length) return XXEMUL_STATUS_OK;
    capacity = xx_zlib_stream_compress_bound(o->length);
    if (capacity > h->config.max_native_bytes - h->native_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
    compressed = host_alloc(h, capacity);
    if (!compressed) return XXEMUL_STATUS_LIMIT_REACHED;
    if (!xx_deflate_compress_memory(o->bytes, o->length, compressed, capacity, &written, 6, false))
        status = xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
    else if (destination->position > h->config.max_image_bytes || written > h->config.max_image_bytes - destination->position)
        status = XXEMUL_STATUS_LIMIT_REACHED;
    else if (destination->insensitive && destination->position + written > destination->length)
        status = xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
    else if ((status = buffer_reserve(h, destination, destination->position + written)) == XXEMUL_STATUS_OK) {
        memcpy(destination->bytes + destination->position, compressed, written);
        if (destination->insensitive) {
            for (i = 0; i < written; ++i) {
                status = xxemul_dotnet_vm_array_set(vm, destination->source, destination->position + i,
                                                   value(XXEMUL_DOTNET_VALUE_I4, compressed[i]));
                if (status != XXEMUL_STATUS_OK) break;
            }
        }
        destination->position += written;
        if (destination->length < destination->position) destination->length = destination->position;
    }
    host_free(h, compressed, capacity);
    return status;
}

/* Iterative and stops at an already closed stream: a guest-built source
 * chain must not recurse on the host stack, and a cycle must terminate. */
static xxemul_status close_stream(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o)
{
    while (o && !o->closed) {
        bcl_object *source = NULL;
        if (o->codec == BCL_DEFLATE_WRITE) {
            xxemul_status status = stream_finish_deflate(h, vm, o);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        o->closed = 1;
        if (o->codec) {
            if (!o->channel) source = lookup(h, vm, o->source);
            host_free(h, o->bytes, o->capacity);
            o->bytes = NULL;
            o->capacity = 0;
        }
        o = source && source->kind == BCL_STREAM ? source : NULL;
    }
    return XXEMUL_STATUS_OK;
}
/* Drop a stream's state before a .ctor runs again on an existing object. */
static void reset_stream(xxemul_dotnet_bcl_host *h, bcl_object *o)
{
    host_free(h, o->bytes, o->capacity);
    o->bytes = NULL;
    o->length = o->capacity = o->position = 0;
    o->closed = o->codec = o->decoded = o->channel = o->insensitive = 0;
    o->source = 0;
}
/* Would making `target` read from `source` close a cycle of codec streams? */
static int stream_source_cycle(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const bcl_object *target, const bcl_object *source)
{
    size_t steps = 0, limit = 0;
    const bcl_object *p;
    for (p = h->objects; p; p = p->next) ++limit;
    for (p = source; p && p->kind == BCL_STREAM; p = lookup(h, vm, p->source)) {
        if (p == target || ++steps > limit) return 1;
        if (!p->codec) break;
    }
    return 0;
}
static xxemul_status stream_decode(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, bcl_object *o)
{
    bcl_object *source;
    xx_io_device *src = NULL, sink_device = {0}, *dst = &sink_device;
    bcl_decode_sink sink = {0};
    xx_pd_struct pd = xx_pd_init();
    uint8_t *decoded;
    const uint8_t *input;
    size_t capacity = h->config.max_image_bytes;
    int64_t consumed = 0, written;
    size_t offset = 0, input_size;
    int okay = 0;
    xxemul_status status;
    if (!o->codec || o->decoded) return XXEMUL_STATUS_OK;
    if (o->codec == BCL_DEFLATE_WRITE) return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
    source = lookup(h, vm, o->source);
    if (!source || source->kind != BCL_STREAM || source->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
    if (source->position > source->length) return XXEMUL_STATUS_DECODE_ERROR;
    if ((status = sync_array_stream(vm, source)) != XXEMUL_STATUS_OK) return status;
    input_size = source->length - source->position;
    if (!input_size && o->codec == 2) {
        o->decoded = 1;
        return XXEMUL_STATUS_OK;
    }
    input = input_size ? source->bytes + source->position : (const uint8_t *)"";
    if (capacity > h->config.max_native_bytes - h->native_bytes) capacity = h->config.max_native_bytes - h->native_bytes;
    if (!capacity) return XXEMUL_STATUS_LIMIT_REACHED;
    decoded = host_alloc(h, capacity);
    if (!decoded) return XXEMUL_STATUS_LIMIT_REACHED;
    sink.bytes = decoded;
    sink.capacity = capacity;
    sink_device.priv = &sink;
    sink_device.write = decode_write;
    sink_device.tell = decode_tell;
    src = xx_io_mem_open_ro(input, input_size);
    if (src && dst) {
        if (o->codec == 1) {
            okay = input_size >= 6 && xx_zlib_stream_header_is_valid(input, input_size) &&
                   xx_deflate_unpack_device_ex(src, 2, (int64_t)input_size - 6, dst, false, (size_t)1 << ((input[0] >> 4) + 8), NULL, 0, &consumed, &pd) &&
                   consumed == (int64_t)input_size - 6;
        } else if (o->codec == 2) {
            okay = xx_deflate_unpack_device_ex(src, 0, (int64_t)input_size, dst, false, 0, NULL, 0, &consumed, &pd) && consumed == (int64_t)input_size;
        } else {
            const uint8_t *p = input;
            uint8_t flags = 0;
            if (input_size >= 18 && p[0] == 31 && p[1] == 139 && p[2] == 8 && !(p[3] & 0xe0)) {
                flags = p[3];
                offset = 10;
                if (flags & 4) {
                    size_t n;
                    if (input_size - offset < 2) goto decoded_done;
                    n = p[offset] | (size_t)p[offset + 1] << 8;
                    offset += 2;
                    if (n > input_size - offset) goto decoded_done;
                    offset += n;
                }
                if (flags & 8) {
                    while (offset < input_size && p[offset]) ++offset;
                    if (offset == input_size) goto decoded_done;
                    ++offset;
                }
                if (flags & 16) {
                    while (offset < input_size && p[offset]) ++offset;
                    if (offset == input_size) goto decoded_done;
                    ++offset;
                }
                if (flags & 2) {
                    uint16_t expected;
                    if (input_size - offset < 2) goto decoded_done;
                    expected = (uint16_t)(p[offset] | (uint16_t)p[offset + 1] << 8);
                    if ((uint16_t)xx_crc32(XX_CRC_TYPE_CRC32, p, offset) != expected) goto decoded_done;
                    offset += 2;
                }
                if (offset <= input_size && input_size - offset >= 8)
                    okay = xx_deflate_unpack_device_ex(src, (int64_t)offset, (int64_t)(input_size - offset - 8), dst, false, 0, NULL, 0, &consumed, &pd) &&
                           consumed == (int64_t)(input_size - offset - 8);
            }
        }
    }
decoded_done:
    written = dst ? xx_io_tell(dst) : -1;
    if (written < 0 || (uint64_t)written > capacity) okay = 0;
    if (okay && o->codec == 1) okay = xx_zlib_stream_trailer_matches(input, input_size, decoded, (size_t)written);
    if (okay && o->codec == 3) {
        const uint8_t *tail = source->bytes + source->length - 8;
        okay = xxemul_dotnet_u32(tail) == xx_crc32(XX_CRC_TYPE_CRC32, decoded, (size_t)written) && xxemul_dotnet_u32(tail + 4) == (uint32_t)written;
    }
    if (src) xx_io_close(src);
    if (!okay) {
        host_free(h, decoded, capacity);
        if (sink.limit_reached) return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "decompressed stream exceeds configured storage bound");
        return xxemul_dotnet_vm_raise_type(vm, "System.IO.InvalidDataException");
    }
    {
        size_t actual = written ? (size_t)written : 1;
        uint8_t *smaller = realloc(decoded, actual);
        if (!smaller) {
            host_free(h, decoded, capacity);
            return XXEMUL_STATUS_OUT_OF_MEMORY;
        }
        decoded = smaller;
        h->native_bytes -= capacity - actual;
        capacity = actual;
    }
    o->bytes = decoded;
    o->capacity = capacity;
    o->length = (size_t)written;
    o->decoded = 1;
    source->position = source->length;
    return XXEMUL_STATUS_OK;
}
static xxemul_status clone_value(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *from, xxemul_dotnet_vm *to, xxemul_dotnet_value in, xxemul_dotnet_value *out,
                                 unsigned depth)
{
    const char *text, *type;
    size_t n, i;
    uint32_t ref = 0;
    xxemul_status status;
    xxemul_dotnet_value item, cloned;
    if (from == to || in.kind != XXEMUL_DOTNET_VALUE_OBJECT || !in.bits) {
        *out = in;
        return XXEMUL_STATUS_OK;
    }
    if (depth > 32) return XXEMUL_STATUS_LIMIT_REACHED;
    text = xxemul_dotnet_vm_get_string(from, (uint32_t)in.bits, &n);
    if (text) return text_result(to, text, n, out);
    type = xxemul_dotnet_vm_object_type(from, (uint32_t)in.bits);
    if (!type) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (xxemul_dotnet_vm_unbox(from, (uint32_t)in.bits, &item) == XXEMUL_STATUS_OK) {
        status = xxemul_dotnet_vm_box(to, type, item, &ref);
        if (status == XXEMUL_STATUS_OK) *out = object_value(ref);
        return status;
    }
    n = strlen(type);
    if (n >= 2 && !strcmp(type + n - 2, "[]")) {
        char *element = host_string(h, type, n - 2);
        size_t length;
        if (!element) return XXEMUL_STATUS_LIMIT_REACHED;
        status = xxemul_dotnet_vm_array_length(from, (uint32_t)in.bits, &length);
        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_new_array(to, element, length, &ref);
        host_free(h, element, n - 1);
        if (status != XXEMUL_STATUS_OK) return status;
        for (i = 0; i < length; ++i) {
            if ((status = xxemul_dotnet_vm_array_get(from, (uint32_t)in.bits, i, &item)) != XXEMUL_STATUS_OK ||
                (status = clone_value(h, from, to, item, &cloned, depth + 1)) != XXEMUL_STATUS_OK ||
                (status = xxemul_dotnet_vm_array_set(to, ref, i, cloned)) != XXEMUL_STATUS_OK)
                return status;
        }
        *out = object_value(ref);
        return XXEMUL_STATUS_OK;
    }
    return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "cross-assembly reference type is unsupported: %s", type);
}
static int intrinsic_candidate(void *context, const xxemul_dotnet_method_info *m)
{
    xxemul_dotnet_bcl_host *h = context;
    if (m->has_this && !m->is_defined && framework_assembly(m->assembly_name)) {
        uint8_t primitive = xxemul_dotnet_primitive_type(m->type_name);
        if (primitive && primitive_signature(m, primitive)) return 1;
    }
    return (h->config.flags & XXEMUL_DOTNET_BCL_SHARPZIP_STREAMS) &&
           !strcmp(m->type_name, "ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream") &&
           (!strcmp(m->name, ".ctor") || !strcmp(m->name, "Read") || !strcmp(m->name, "Close") || !strcmp(m->name, "Dispose"));
}
static xxemul_status intrinsic_callback(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                        xxemul_dotnet_value *result, int *handled)
{
    *handled = 1;
    return bcl_dispatch(context, vm, m, a, count, result);
}
static const xxemul_dotnet_type guid_type = {.element_type = 17, .name = "System.Guid", .supported = 1};
static xxemul_status guid_hash(xxemul_dotnet_vm *vm, xxemul_dotnet_value item, uint32_t *hash);
static xxemul_status reflection_static_field(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_field_info *field, int store,
                                             xxemul_dotnet_value *result, int *handled);
static xxemul_status reflection_more(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out);
static xxemul_status reflection_parameter_text(xxemul_dotnet_bcl_host *h, const bcl_object *parameter, char **text, size_t *size);
static xxemul_status reflection_open_text(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *name, char **text, size_t *size);
static xxemul_status field_callback(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_field_info *field, int store, xxemul_dotnet_value *result, int *handled)
{
    xxemul_dotnet_bcl_host *h = context;
    bcl_object *o;
    xxemul_status status;
    uint32_t reference;
    *handled = 0;
    if (!framework_assembly(field->assembly_name)) return XXEMUL_STATUS_OK;
    if (!strcmp(field->type_name, "System.Decimal") && !strcmp(field->signature, "System.Decimal"))
        return bcl_decimal_field(vm, field->name, store, result, handled);
    if ((!strcmp(field->type_name, "System.DateTime") || !strcmp(field->type_name, "System.TimeSpan")) &&
        !strcmp(field->signature, field->type_name))
        return bcl_clock_field(vm, field->type_name, field->name, store, result, handled);
    if (!strcmp(field->type_name, "System.Guid") && !strcmp(field->name, "Empty")) {
        *handled = 1;
        if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
        *result = xxemul_dotnet_vm_default_value(vm, &guid_type);
        return XXEMUL_STATUS_OK;
    }
    status = reflection_static_field(h, vm, field, store, result, handled);
    if (status != XXEMUL_STATUS_OK || *handled) return status;
    if (!strcmp(field->type_name, "System.EventArgs") && !strcmp(field->name, "Empty") &&
        !strcmp(field->signature, "System.EventArgs")) {
        *handled = 1;
        if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
        for (o = h->objects; o; o = o->next)
            if (o->vm == vm && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, "System.EventArgs.Empty")) break;
        if (!o) {
            status = new_host_object(h, vm, "System.EventArgs", BCL_CONSTANT, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            o->name = host_string(h, "System.EventArgs.Empty", sizeof("System.EventArgs.Empty") - 1);
            if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
        }
        *result = object_value(o->reference);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(field->type_name, "System.Diagnostics.Stopwatch") &&
        (!strcmp(field->name, "Frequency") || !strcmp(field->name, "IsHighResolution"))) {
        *handled = 1;
        if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
        *result = !strcmp(field->name, "Frequency") ? value(XXEMUL_DOTNET_VALUE_I8, stopwatch_frequency()) :
                                                      value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    if ((!strcmp(field->type_name, "System.IntPtr") || !strcmp(field->type_name, "System.UIntPtr")) && !strcmp(field->name, "Zero")) {
        *handled = 1;
        if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
        result->kind = XXEMUL_DOTNET_VALUE_NATIVE;
        result->bits = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(field->type_name, "System.String") && !strcmp(field->name, "Empty") && !strcmp(field->signature, "System.String")) {
        *handled = 1;
        if (store) return xxemul_dotnet_vm_raise_type(vm, "System.FieldAccessException");
        for (o = h->objects; o; o = o->next)
            if (o->vm == vm && o->kind == BCL_CONSTANT && o->name && !strcmp(o->name, "System.String.Empty")) {
                *result = object_value(o->reference);
                return XXEMUL_STATUS_OK;
            }
        status = xxemul_dotnet_vm_new_string(vm, "", 0, &reference);
        if (status != XXEMUL_STATUS_OK) return status;
        o = attach(h, vm, reference, BCL_CONSTANT);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        o->name = host_string(h, "System.String.Empty", 19);
        if (!o->name) return XXEMUL_STATUS_LIMIT_REACHED;
        *result = object_value(reference);
        return XXEMUL_STATUS_OK;
    }
    return XXEMUL_STATUS_OK;
}
static int bcl_collectible(bcl_kind kind)
{
    return kind == BCL_ENUMERATOR || kind == BCL_COLLECTION || kind == BCL_COLLECTION_VIEW || kind == BCL_UTILITY ||
           kind == BCL_LINQ_SEQUENCE || kind == BCL_LINQ_ENUMERATOR || kind == BCL_TUPLE || kind == BCL_MONITOR ||
           kind == BCL_LINKED_NODE || kind == BCL_LAZY || kind == BCL_EXCEPTION_DETAILS ||
           kind == BCL_THREAD || kind == BCL_WORK_ITEM || kind == BCL_WAIT_HANDLE || kind == BCL_TASK ||
           kind == BCL_TIMER || kind == BCL_SEMAPHORE || kind == BCL_PARALLEL_QUERY ||
           kind == BCL_FILE_INFO || kind == BCL_PROCESS || kind == BCL_REGEX || kind == BCL_XML ||
           kind == BCL_DYNAMIC || kind == BCL_PROPERTY || kind == BCL_FIELD || kind == BCL_METHOD ||
           kind == BCL_FRAMEWORK_MEMBER || kind == BCL_PARAMETER || kind == BCL_VERSION;
}

static void bcl_heap_roots(void *context, const xxemul_dotnet_vm *vm,
                           void (*visit)(void *, uint32_t), void *visitor)
{
    const xxemul_dotnet_bcl_host *h = context;
    const bcl_object *object;
    for (object = h->objects; object; object = object->next) {
        if (object->vm != vm) continue;
        if (bcl_collectible(object->kind)) {
            if (object->monitor_depth || bcl_runnable(object)) visit(visitor, object->reference);
            continue;
        }
        visit(visitor, object->reference);
        visit(visitor, object->source);
        if (object->target.kind == XXEMUL_DOTNET_VALUE_OBJECT) visit(visitor, (uint32_t)object->target.bits);
    }
    bcl_roots_visit(h, vm, visit, visitor);
    if (h->culture_vm == vm) {
        visit(visitor, h->current_culture);
        visit(visitor, h->current_ui_culture);
    }
}

static void free_object(xxemul_dotnet_bcl_host *h, bcl_object *object)
{
    host_free(h, object->bytes, object->capacity);
    if (object->name) host_free(h, object->name, strlen(object->name) + 1);
    if (object->collection) bcl_collection_free(h, object->collection);
    if (object->linq) bcl_linq_free(h, object->linq);
    host_free(h, object, sizeof(*object));
}

/* An enumerator record lives as long as its object. The other records have
 * identities that a later call looks up again. */
static void bcl_heap_records(void *context, const xxemul_dotnet_vm *vm, xxemul_dotnet_heap_marked marked,
                             void (*visit)(void *, uint32_t), void *visitor)
{
    xxemul_dotnet_bcl_host *h = context;
    bcl_object **link = &h->objects, *object;
    while ((object = *link) != NULL) {
        if (object->vm == vm && bcl_collectible(object->kind)) {
            if (marked(visitor, object->reference)) {
                if (visit && !object->heap_traced) {
                    object->heap_traced = 1;
                    visit(visitor, object->source);
                    visit(visitor, xxemul_dotnet_vm_value_reference(object->target));
                    if (object->kind == BCL_LINKED_NODE) {
                        visit(visitor, (uint32_t)object->index);
                        visit(visitor, (uint32_t)object->position);
                    }
                    if (object->collection) bcl_collection_visit(object->collection, visit, visitor);
                    if (object->linq) bcl_linq_visit(object->linq, visit, visitor);
                } else if (!visit) object->heap_traced = 0;
            } else if (!visit) {
                *link = object->next;
                lookup_remove(h, object);
                free_object(h, object);
                continue;
            }
        }
        link = &object->next;
    }
}

static xxemul_status ensure_vm(xxemul_dotnet_bcl_host *h, bcl_module *module, uint64_t budget)
{
    xxemul_dotnet_vm_config config;
    xxemul_status status;
    if (module->vm) return XXEMUL_STATUS_OK;
    memset(&config, 0, sizeof(config));
    config.max_instructions = budget;
    config.max_heap_bytes = h->config.max_heap_bytes;
    config.external_callback = bcl_dispatch;
    config.external_context = h;
    config.intrinsic_callback = intrinsic_callback;
    config.intrinsic_context = h;
    config.field_callback = field_callback;
    config.field_context = h;
    config.assignability_callback = bcl_assignable;
    config.assignability_context = h;
    config.trace_callback = h->config.trace_callback;
    config.trace_context = h->config.trace_context;
    config.shared_instruction_budget = &h->remaining_instructions;
    module->vm = xxemul_dotnet_vm_create(module->program, &config, &status);
    if (module->vm) {
        xxemul_dotnet_vm_filter_intrinsics(module->vm, intrinsic_candidate);
        xxemul_dotnet_vm_bind_bcl(module->vm, &h->statistics.service_calls, &h->native_bytes, h->config.max_native_bytes);
        xxemul_dotnet_vm_collect_heap(module->vm, bcl_heap_roots, bcl_heap_records);
        if (h->config.flags & XXEMUL_DOTNET_BCL_COLLECT_STRESS) xxemul_dotnet_vm_collect_stress(module->vm, 1);
    }
    return module->vm ? XXEMUL_STATUS_OK : status;
}
static const char *exception_message(xxemul_dotnet_vm *, uint32_t, char *, size_t);

static xxemul_status reflected_invoke(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *caller, bcl_object *method, const xxemul_dotnet_value *a, size_t count,
                                      xxemul_dotnet_value *out)
{
    const xxemul_dotnet_method *target;
    xxemul_dotnet_value *arguments = NULL, item;
    size_t n = 0, i, offset = 0;
    xxemul_dotnet_result result;
    xxemul_status status;
    uint64_t used = xxemul_dotnet_vm_instruction_count(caller), budget;
    uint32_t boxed;
    if (count != 3 || !method || method->kind != BCL_METHOD || !method->module) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (h->invoke_depth >= 16) return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "managed host call depth reached");
    target = &method->module->program->methods[method->index];
    if (a[2].bits && xxemul_dotnet_vm_array_length(caller, (uint32_t)a[2].bits, &n) != XXEMUL_STATUS_OK)
        return xxemul_dotnet_vm_raise_type(caller, "System.ArgumentException");
    if (n != target->signature.parameter_count) return xxemul_dotnet_vm_raise_type(caller, "System.Reflection.TargetParameterCountException");
    if (used >= h->config.max_instructions) return XXEMUL_STATUS_LIMIT_REACHED;
    budget = h->config.max_instructions - used;
    if ((status = ensure_vm(h, method->module, budget)) != XXEMUL_STATUS_OK) return status;
    arguments = host_alloc(h, (n + (target->signature.has_this ? 1 : 0)) * sizeof(*arguments));
    if (!arguments) return XXEMUL_STATUS_LIMIT_REACHED;
    if (target->signature.has_this) {
        status = clone_value(h, caller, method->module->vm, a[1], &arguments[0], 0);
        if (status != XXEMUL_STATUS_OK) goto done;
        offset = 1;
    }
    for (i = 0; i < n; ++i) {
        if ((status = xxemul_dotnet_vm_array_get(caller, (uint32_t)a[2].bits, i, &item)) != XXEMUL_STATUS_OK) goto done;
        if (item.kind == XXEMUL_DOTNET_VALUE_OBJECT && item.bits && xxemul_dotnet_vm_unbox(caller, (uint32_t)item.bits, &arguments[i + offset]) == XXEMUL_STATUS_OK)
            continue;
        if ((status = clone_value(h, caller, method->module->vm, item, &arguments[i + offset], 0)) != XXEMUL_STATUS_OK) goto done;
    }
    ++h->statistics.reflected_invocations;
    ++h->invoke_depth;
    {
        int nested = method->module->invoking;
        uint64_t already;
        method->module->invoking = 1;
        status = nested ? xxemul_dotnet_vm_invoke_nested(method->module->vm, method->index, arguments, n + offset, &result)
                        : xxemul_dotnet_vm_invoke(method->module->vm, method->index, arguments, n + offset, &result);
        method->module->invoking = nested;
        --h->invoke_depth;
        already = xxemul_dotnet_vm_instruction_count(caller) - used;
        if (caller != method->module->vm && result.instructions > already &&
            xxemul_dotnet_vm_consume_instructions(caller, result.instructions - already) != XXEMUL_STATUS_OK)
            status = XXEMUL_STATUS_LIMIT_REACHED;
    }
    if (status != XXEMUL_STATUS_OK) {
        uint32_t exception = xxemul_dotnet_vm_exception(method->module->vm);
        if (exception && status == XXEMUL_STATUS_ADDRESS_FAULT) {
            const char *type = xxemul_dotnet_vm_object_type(method->module->vm, exception);
            char buffer[512];
            const char *message = exception_message(method->module->vm, exception, buffer, sizeof(buffer));
            uint32_t inner, wrapper, text;
            status = xxemul_dotnet_vm_new_object(caller, type ? type : "System.Exception", &inner);
            if (status != XXEMUL_STATUS_OK) goto done;
            status = xxemul_dotnet_vm_new_string(caller, message, strlen(message), &text);
            if (status != XXEMUL_STATUS_OK) goto done;
            xxemul_dotnet_vm_set_exception(caller, inner, text, 0);
            status = xxemul_dotnet_vm_new_object(caller, "System.Reflection.TargetInvocationException", &wrapper);
            if (status != XXEMUL_STATUS_OK) goto done;
            xxemul_dotnet_vm_set_exception(caller, wrapper, 0, inner);
            status = xxemul_dotnet_vm_raise(caller, wrapper);
            goto done;
        }
        host_fail(h, status, "loaded assembly invocation failed: %s", result.diagnostic);
        goto done;
    }
    if (result.value.kind == XXEMUL_DOTNET_VALUE_VOID) *out = object_value(0);
    else if (result.value.kind == XXEMUL_DOTNET_VALUE_OBJECT) status = clone_value(h, method->module->vm, caller, result.value, out, 0);
    else {
        status = xxemul_dotnet_vm_box(caller, target->signature.return_type.name, result.value, &boxed);
        if (status == XXEMUL_STATUS_OK) *out = object_value(boxed);
    }
done:
    host_free(h, arguments, (n + (target->signature.has_this ? 1 : 0)) * sizeof(*arguments));
    return status;
}

/* The CLR sorts the names of an enum with an unstable sort when the literals
 * are not declared in ascending order. The name of a duplicated value then
 * depends on that sort. */
static int enum_ambiguous(const xxemul_dotnet_class *type, uint64_t bits)
{
    size_t i, same = 0;
    int descending = 0;
    for (i = 0; i < type->enum_member_count; ++i) {
        same += type->enum_members[i].bits == bits;
        if (i && type->enum_members[i].field_rid < type->enum_members[i - 1].field_rid) descending = 1;
    }
    return descending && same > 1;
}

static xxemul_status enum_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_class *type,
                                  uint64_t bits, const char *format, size_t format_size, char **text, size_t *size)
{
    const xxemul_dotnet_enum_member *members = type->enum_members;
    size_t count = type->enum_member_count;
    unsigned width = 8u << ((type->enum_kind - 4u) / 2u);
    uint64_t mask = UINT64_MAX >> (64u - width);
    unsigned spec = format_size ? (unsigned char)format[0] | 0x20u : 'g';
    char number[32];
    const char *name = NULL;
    bits &= mask;
    if (format_size > 1 || (spec != 'g' && spec != 'f' && spec != 'd' && spec != 'x'))
        return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException",
            "Format String can be only \"G\", \"g\", \"X\", \"x\", \"F\", \"f\", \"D\" or \"d\".", NULL);
    if (!count && (type->token >> 24) == 1 && (spec == 'g' || spec == 'f'))
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "enum names of %s are unsupported", type->name);
    if (spec == 'x') {
        snprintf(number, sizeof(number), "%0*" PRIX64, (int)width / 4, bits);
        name = number;
    } else if (spec == 'f' || (spec == 'g' && type->enum_flags)) {
        const char *parts[64];
        size_t lengths[64], used = 0, total = 0;
        uint64_t remaining = bits;
        /* The CLR's loop also names all but the first of several zeros. */
        const int zeros = bits && count > 1 && !members[1].bits;
        while (count && (remaining || zeros)) {
            const xxemul_dotnet_enum_member *member = &members[--count];
            if (!count && !member->bits) break;
            if (used == sizeof(parts) / sizeof(*parts)) return XXEMUL_STATUS_LIMIT_REACHED;
            if ((member->bits || zeros) && (remaining & member->bits) == member->bits) {
                if (enum_ambiguous(type, member->bits)) goto ambiguous;
                parts[used] = member->name;
                lengths[used] = strlen(parts[used]);
                total += lengths[used++] + 2;
                remaining &= ~member->bits;
            }
        }
        if (used && !remaining) {
            char *at;
            *size = total - 2;
            *text = host_alloc(h, *size + 1);
            if (!*text) return XXEMUL_STATUS_LIMIT_REACHED;
            at = *text;
            while (used) {
                --used;
                memcpy(at, parts[used], lengths[used]);
                at += lengths[used];
                if (used) {
                    *at++ = ',';
                    *at++ = ' ';
                }
            }
            return XXEMUL_STATUS_OK;
        }
        if (!bits && enum_ambiguous(type, 0)) goto ambiguous;
        if (!bits && count && !members[0].bits) name = members[0].name;
    } else if (spec == 'g') {
        size_t first = 0;
        while (first < count) {
            size_t middle = first + (count - first - 1) / 2;
            if (members[middle].bits == bits) {
                if (enum_ambiguous(type, bits)) goto ambiguous;
                name = members[middle].name;
                break;
            }
            if (members[middle].bits < bits) first = middle + 1;
            else count = middle;
        }
    }
    if (!name) {
        if (!(type->enum_kind & 1u) && (bits >> (width - 1))) snprintf(number, sizeof(number), "-%" PRIu64, (0 - bits) & mask);
        else snprintf(number, sizeof(number), "%" PRIu64, bits);
        name = number;
    }
    *size = strlen(name);
    *text = host_string(h, name, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
ambiguous:
    return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "the name of a duplicated enum value is unsupported");
}

typedef struct primitive_digits {
    char text[32];
    int count, scale, negative;
} primitive_digits;

static int primitive_float_midpoint(double magnitude, int decimal_shift)
{
    uint64_t bits, significand;
    int exponent, shift;
    memcpy(&bits, &magnitude, sizeof(bits));
    exponent = (int)(bits >> 52);
    significand = bits & UINT64_C(0x000fffffffffffff);
    if (exponent) significand |= UINT64_C(1) << 52;
    else exponent = 1;
    /* A decimal halfway point has exactly one factor of two in its
     * denominator after scaling by the requested power of ten. */
    shift = 1074 - exponent - decimal_shift;
    if (shift < 0 || shift > 52 || (significand & ((UINT64_C(1) << shift) - 1))) return 0;
    significand >>= shift;
    if (significand % 4 != 1) return 0;
    /* The odd numerator must also cancel any factors of five in the
     * denominator. Powers of five cannot change its value modulo four. */
    while (decimal_shift < 0) {
        if (significand % 5) return 0;
        significand /= 5;
        ++decimal_shift;
    }
    return 1;
}

static void primitive_round_digits(primitive_digits *, int);

#include "xxemul_dotnet_x87_digits.inc"

static void primitive_float_digits(const xxemul_dotnet_vm *vm, primitive_digits *number, double magnitude, int precision)
{
    char scientific[32];
    const char *at;
    if (magnitude > 0 && xxemul_dotnet_vm_get_program(vm)->pointer_size == 4) {
        number->count = x87_digits(magnitude, number->text, &number->scale);
        primitive_round_digits(number, precision);
        while (number->count < precision) number->text[number->count++] = '0';
        return;
    }
    snprintf(scientific, sizeof(scientific), "%.*e", precision - 1, magnitude);
    number->count = 0;
    for (at = scientific; *at != 'e' && *at; ++at)
        if (*at >= '0' && *at <= '9') number->text[number->count++] = *at;
    number->scale = *at ? atoi(at + 1) + 1 : 1;
    if (!magnitude) number->count = 0;
    else if (number->count && (number->text[number->count - 1] - '0') % 2 == 0 &&
             primitive_float_midpoint(magnitude, precision - number->scale))
        /* Framework rounds a midpoint up in magnitude. The CRT may have
         * rounded it down to the even last digit. */
        ++number->text[number->count - 1];
}

static void primitive_round_digits(primitive_digits *number, int digits)
{
    if (digits >= 0 && digits < number->count) {
        if (number->text[digits] >= '5') {
            int i = digits;
            while (i && number->text[i - 1] == '9') --i;
            if (i) {
                ++number->text[i - 1];
                digits = i;
            } else {
                number->text[0] = '1';
                ++number->scale;
                digits = 1;
            }
        }
        number->count = digits;
    } else if (digits < 0) number->count = 0;
    while (number->count && number->text[number->count - 1] == '0') --number->count;
    if (!number->count) {
        number->scale = 0;
        number->negative = 0;
    }
}

#include "xxemul_dotnet_number_culture.inc"

static char primitive_digit(const primitive_digits *number, int index)
{
    return index >= 0 && index < number->count ? number->text[index] : '0';
}

static char *primitive_mark(char *out, const char *mark)
{
    size_t length = strlen(mark);
    memcpy(out, mark, length);
    return out + length;
}

static char *primitive_fixed_digits(char *out, const primitive_digits *number, int whole, int fraction, const number_sizes *sizes,
                                    const char *group, const char *point)
{
    int i;
    for (i = whole; i > 0; --i) {
        *out++ = primitive_digit(number, number->scale - i);
        if (sizes && i > 1 && number_boundary(sizes, i - 1)) out = primitive_mark(out, group);
    }
    if (fraction) out = primitive_mark(out, point);
    for (i = 0; i < fraction; ++i) *out++ = primitive_digit(number, number->scale + i);
    return out;
}

static unsigned primitive_integer_width(uint8_t kind, const xxemul_dotnet_vm *vm)
{
    if (kind == 4 || kind == 5) return 8;
    if (kind >= 3 && kind <= 7) return 16;
    if (kind == 10 || kind == 11) return 64;
    if (kind == 24 || kind == 25) return 8u * xxemul_dotnet_pointer_size(xxemul_dotnet_vm_get_program(vm));
    return 32;
}

static int primitive_integer_signed(uint8_t kind)
{
    return kind == 4 || kind == 6 || kind == 8 || kind == 10 || kind == 24;
}

static xxemul_status enum_compare(xxemul_dotnet_vm *vm, uint32_t left, uint32_t right,
                                    int has_flag, xxemul_dotnet_value *out)
{
    const xxemul_dotnet_class *type = xxemul_dotnet_vm_enum_type(vm, left);
    xxemul_dotnet_value a, b;
    unsigned width;
    uint64_t mask, x, y;
    if (!type) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!right) {
        if (has_flag) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, 1);
        return XXEMUL_STATUS_OK;
    }
    if (xxemul_dotnet_vm_enum_type(vm, right) != type) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    if (xxemul_dotnet_vm_unbox(vm, left, &a) != XXEMUL_STATUS_OK ||
        xxemul_dotnet_vm_unbox(vm, right, &b) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_DECODE_ERROR;
    width = primitive_integer_width(type->enum_kind, vm);
    mask = UINT64_MAX >> (64 - width);
    x = a.bits & mask;
    y = b.bits & mask;
    if (has_flag) *out = value(XXEMUL_DOTNET_VALUE_I4, (x & y) == y);
    else {
        if (primitive_integer_signed(type->enum_kind)) {
            uint64_t sign = UINT64_C(1) << (width - 1);
            x ^= sign;
            y ^= sign;
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)((x > y) - (x < y)));
    }
    return XXEMUL_STATUS_OK;
}

#include "xxemul_dotnet_custom_format.inc"

/* Split a standard numeric format into an upper-case letter and a
 * precision. A custom format gives zero. */
static int primitive_format_code(const char *format, size_t length, int *precision)
{
    size_t i = 1;
    int code = (unsigned char)format[0];
    *precision = -1;
    while (i < length && format[i] >= '0' && format[i] <= '9' && *precision < 10)
        *precision = 10 * (*precision < 0 ? 0 : *precision) + format[i++] - '0';
    if (code >= 'a' && code <= 'z') code -= 'a' - 'A';
    return (i < length && format[i]) || code < 'A' || code > 'Z' ? 0 : code;
}

/* The formats G with a precision, E, F, N, P and C. In a pattern # is the
 * number, $ the currency, % the percent sign and - the negative sign. */
static char *primitive_standard_digits(char *at, size_t capacity, primitive_digits *number, int format_code, int lower, int precision,
                                       const number_culture *culture)
{
    static const char *const negative_numbers[] = {"(#)", "-#", "- #", "#-", "# -"};
    static const char *const positive_money[] = {"$#", "#$", "$ #", "# $"};
    static const char *const negative_money[] = {"($#)", "-$#", "$-#", "$#-", "(#$)", "-#$", "#-$", "#$-", "-# $", "-$ #", "# $-",
                                                 "$ #-", "$ -#", "#- $", "($ #)", "(# $)"};
    static const char *const positive_percent[] = {"# %", "#%", "%#", "% #"};
    static const char *const negative_percent[] = {"-# %", "-#%", "-%#", "%-#", "%#-", "#-%", "#%-", "-% #", "# %-", "% #-", "% -#", "#- %"};
    const number_sizes *sizes = NULL;
    const char *point = culture->point, *group = culture->group, *pattern;
    int fraction, whole;
    if (format_code == 'G' || format_code == 'E') {
        int general = format_code == 'G';
        if (general) primitive_round_digits(number, precision);
        else {
            if (precision < 0) precision = 6;
            primitive_round_digits(number, precision + 1);
        }
        if (number->negative) at = primitive_mark(at, culture->negative);
        if (!general || number->scale > precision || number->scale <= -4) {
            int exponent = number->count ? number->scale - 1 : 0;
            fraction = general ? (number->count ? number->count - 1 : 0) : precision;
            number->scale = 1;
            at = primitive_fixed_digits(at, number, 1, fraction, NULL, "", point);
            *at++ = lower ? 'e' : 'E';
            at = primitive_mark(at, exponent < 0 ? culture->negative : culture->positive);
            at += snprintf(at, capacity - 4096, "%0*d", general ? 2 : 3, abs(exponent));
        } else {
            fraction = number->count > number->scale ? number->count - number->scale : 0;
            at = primitive_fixed_digits(at, number, number->scale > 0 ? number->scale : 1, fraction, NULL, "", point);
        }
        return at;
    }
    fraction = precision >= 0 ? precision : format_code == 'C' ? culture->money_digits : format_code == 'P' ? culture->percent_digits : culture->digits;
    if (format_code == 'P') number->scale += 2;
    primitive_round_digits(number, number->scale + fraction);
    whole = number->scale > 1 ? number->scale : 1;
    if (format_code == 'C') {
        pattern = number->negative ? negative_money[culture->money_negative & 15] : positive_money[culture->money_positive & 3];
        sizes = &culture->money_sizes;
        group = culture->money_group;
        point = culture->money_point;
    } else if (format_code == 'P') {
        pattern = number->negative ? negative_percent[culture->percent_negative % 12] : positive_percent[culture->percent_positive & 3];
        sizes = &culture->percent_sizes;
        group = culture->percent_group;
        point = culture->percent_point;
    } else if (format_code == 'N') {
        pattern = number->negative ? negative_numbers[culture->negative_pattern % 5] : "#";
        sizes = &culture->sizes;
    } else pattern = number->negative ? "-#" : "#";
    for (; *pattern; ++pattern) {
        if (*pattern == '#') at = primitive_fixed_digits(at, number, whole, fraction, sizes, group, point);
        else if (*pattern == '$') at = primitive_mark(at, culture->currency);
        else if (*pattern == '%') at = primitive_mark(at, culture->percent);
        else if (*pattern == '-') at = primitive_mark(at, culture->negative);
        else *at++ = *pattern;
    }
    return at;
}

static xxemul_status primitive_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint8_t kind, xxemul_dotnet_value input,
                                     const number_culture *culture, const char *format, size_t length, char **text, size_t *size)
{
    primitive_digits number = {{0}, 0, 0, 0};
    char buffer[8192], *at = buffer;
    const char *result = buffer;
    int precision = -1, format_code = 'G', lower = 0;
    int floating = kind == 12 || kind == 13;
    uint64_t bits = input.bits, magnitude = 0;
    double absolute = 0.0;
    if (kind == 2) {
        result = bits ? "True" : "False";
        at += strlen(result);
        goto copy;
    }
    if (kind == 3) {
        at += utf8_write(buffer, (uint16_t)bits);
        goto copy;
    }
    if (!culture) culture = number_current(h);
    if (length && format[0]) {
        format_code = primitive_format_code(format, length, &precision);
        lower = format[0] >= 'a' && format[0] <= 'z';
    }
    if (floating) {
        double input_float;
        memcpy(&input_float, &bits, sizeof(input_float));
        if (isnan(input_float) || isinf(input_float)) {
            result = isnan(input_float) ? culture->nan : input_float < 0 ? culture->minus_infinity : culture->infinity;
            at += strlen(result);
            goto copy;
        }
        absolute = fabs(input_float);
        number.negative = input_float < 0;
    } else {
        unsigned width = primitive_integer_width(kind, vm);
        uint64_t mask = UINT64_MAX >> (64 - width);
        bits &= mask;
        number.negative = primitive_integer_signed(kind) && (bits >> (width - 1));
        magnitude = number.negative ? (0 - bits) & mask : bits;
        number.count = snprintf(number.text, sizeof(number.text), "%" PRIu64, magnitude);
        number.scale = number.count;
    }
    switch (format_code) {
        case 'X':
        case 'D':
            if (floating) goto invalid;
            if (format_code == 'D' && number.negative) at = primitive_mark(at, culture->negative);
            at += snprintf(at, sizeof(buffer) - (size_t)(at - buffer),
                           format_code == 'D' ? "%.*" PRIu64 : lower ? "%.*" PRIx64 : "%.*" PRIX64,
                           precision > 0 ? precision : 1, format_code == 'D' ? magnitude : bits);
            goto copy;
        case 'R':
            if (!floating) goto invalid;
            /* Framework first tries the default precision and increases it
             * only when parsing those digits would change the value. */
            {
                char candidate[32];
                int normal = kind == 12 ? 7 : 15;
                double parsed;
                primitive_float_digits(vm, &number, absolute, normal);
                snprintf(candidate, sizeof(candidate), "%.*se%d", number.count, number.text, number.scale - number.count);
                parsed = strtod(candidate, NULL);
                precision = (kind == 12 ? (double)(float)parsed : parsed) == absolute ? normal : normal + 2;
            }
            format_code = 'G';
            lower = 0;
            break;
        case 'G': case 'E': case 'F': case 'N': case 'P': case 'C':
            break;
        case 0: break;
        default: goto invalid;
    }
    if (floating) {
        int normal = kind == 12 ? 7 : 15;
        int significant = precision + (format_code == 'E');
        if (significant > normal && (format_code == 'G' || format_code == 'E')) normal += 2;
        primitive_float_digits(vm, &number, absolute, normal);
        if (format_code == 'G' && precision <= 0) precision = normal;
    }
    if (format_code == 'G' && precision <= 0) {
        if (number.negative) at = primitive_mark(at, culture->negative);
        memcpy(at, number.text, (size_t)number.count);
        at += number.count;
    } else if (!format_code) return primitive_custom_format(h, culture, format, length, number, text, size);
    else at = primitive_standard_digits(at, sizeof(buffer), &number, format_code, lower, precision, culture);
copy:
    *size = (size_t)(at - buffer);
    *text = host_string(h, result, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
invalid:
    return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Format specifier was invalid.", NULL);
}

static const char *exception_message(xxemul_dotnet_vm *vm, uint32_t reference, char *buffer, size_t capacity);

static void closed_type_brackets(char *text, size_t size)
{
    size_t i;
    for (i = 0; i < size; ++i) {
        if (text[i] == '<') text[i] = '[';
        else if (text[i] == '>') text[i] = ']';
    }
}
static xxemul_status format_append(xxemul_dotnet_bcl_host *h, bcl_object *buffer, const char *part, size_t size, size_t padding, int left);
static xxemul_status stringify(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value in, char **text, size_t *size);

/* The VM uses angle brackets in signatures. Type.ToString uses square
 * brackets for the corresponding closed type display. */
static size_t exception_trace(custom_output *out, xxemul_dotnet_vm *vm, uint32_t reference, int separate);
/* Exception.ToString: the class, the message, the inner exceptions and the stack traces. */
static xxemul_status exception_string(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value in,
                                      const char *type, char **text, size_t *size)
{
    static const char arrow[] = " ---> ", end[] = "\r\n   --- End of inner exception stack trace ---";
    custom_output out = {.host = h};
    size_t nested = 0;
    const uint32_t outer = (uint32_t)in.bits;
    const int external = xxemul_dotnet_vm_object_is(vm, outer, "System.Runtime.InteropServices.ExternalException") == 1;
    /* These classes write ToString of the inner exception. */
    const int file = external || xxemul_dotnet_vm_object_is(vm, outer, "System.IO.FileNotFoundException") == 1;
    /* The inner exceptions are written here even if their classes override ToString. */
    for (;;) {
        char standard[512];
        const char *message;
        size_t length = 0;
        xxemul_dotnet_value own;
        int handled;
        xxemul_status status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_MESSAGE, &in, 1, &own, &handled);
        if (status != XXEMUL_STATUS_OK) {
            host_free(h, out.buffer.bytes, out.buffer.capacity);
            return status;
        }
        if (handled) message = own.bits ? get_string(vm, own, &length) : "";
        else {
            uint32_t reference = xxemul_dotnet_vm_exception_message(vm, (uint32_t)in.bits);
            if (reference) message = get_string(vm, object_value(reference), &length);
            else {
                message = exception_message(vm, (uint32_t)in.bits, standard, sizeof(standard));
                length = message ? strlen(message) : 0;
            }
        }
        if (!message) out.status = XXEMUL_STATUS_DECODE_ERROR;
        else {
            size_t begin = out.buffer.length;
            custom_append(&out, type, strlen(type));
            /* As Type.ToString, write the type arguments in square brackets. */
            if (out.status == XXEMUL_STATUS_OK && xxemul_dotnet_vm_closed_type(vm, type))
                closed_type_brackets((char *)out.buffer.bytes + begin, out.buffer.length - begin);
            if (external && (uint32_t)in.bits == outer) {
                char code[16];
                snprintf(code, sizeof(code), " (0x%08X)", (unsigned)*xxemul_dotnet_vm_exception_value(vm, outer, 'R'));
                custom_append(&out, code, strlen(code));
            }
            if (length) {
                custom_append(&out, ": ", 2);
                custom_append(&out, message, length);
            }
        }
        in = object_value(xxemul_dotnet_vm_exception_inner(vm, (uint32_t)in.bits));
        if (file) {
            /* The name of the file and ToString of the inner exception. */
            const bcl_object *details = lookup(h, vm, outer);
            const char *part = details && details->kind == BCL_EXCEPTION_DETAILS && details->source ?
                get_string(vm, object_value(details->source), &length) : NULL;
            char *inner;
            if (part && length) {
                custom_append(&out, "\r\nFile name: '", 14);
                custom_append(&out, part, length);
                custom_append(&out, "'", 1);
            }
            if (!in.bits || out.status != XXEMUL_STATUS_OK) break;
            custom_append(&out, arrow, sizeof(arrow) - 1);
            out.status = out.status == XXEMUL_STATUS_OK ? stringify(h, vm, in, &inner, &length) : out.status;
            if (out.status != XXEMUL_STATUS_OK) break;
            custom_append(&out, inner, length);
            host_free(h, inner, length + 1);
            break;
        }
        if (!in.bits || out.status != XXEMUL_STATUS_OK) break;
        type = xxemul_dotnet_vm_object_type(vm, (uint32_t)in.bits);
        if (!type) out.status = XXEMUL_STATUS_DECODE_ERROR;
        custom_append(&out, arrow, sizeof(arrow) - 1);
        ++nested;
    }
    for (;; --nested) {
        uint32_t item = outer;
        size_t i;
        for (i = 0; i < nested; ++i) item = xxemul_dotnet_vm_exception_inner(vm, item);
        if (item) exception_trace(&out, vm, item, 1);
        if (!nested) break;
        custom_append(&out, end, sizeof(end) - 1);
    }
    if (out.status == XXEMUL_STATUS_OK && xxemul_dotnet_vm_object_is(vm, outer, "System.AggregateException") == 1) {
        size_t count = 0, i, length;
        out.status = aggregate_length(h, vm, outer, &count);
        for (i = 0; i < count && out.status == XXEMUL_STATUS_OK; ++i) {
            char head[64], *part;
            out.status = aggregate_item(h, vm, outer, i, &in);
            if (out.status == XXEMUL_STATUS_OK) out.status = stringify(h, vm, in, &part, &length);
            if (out.status != XXEMUL_STATUS_OK) break;
            snprintf(head, sizeof(head), "\r\n---> (Inner Exception #%u) ", (unsigned)i);
            custom_append(&out, head, strlen(head));
            custom_append(&out, part, length);
            custom_append(&out, "<---\r\n", 6);
            host_free(h, part, length + 1);
        }
    }
    return custom_finish(&out, text, size);
}

static xxemul_status stringify_core(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value in,
                                     int use_override, char **text, size_t *size)
{
    const char *s, *type;
    char number[128];
    xxemul_dotnet_value unboxed;
    int64_t integer_value;
    bcl_object *o;
    *text = NULL;
    *size = 0;
    if (in.kind == XXEMUL_DOTNET_VALUE_OBJECT) {
        if (!in.bits) {
            *text = host_string(h, "", 0);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        s = get_string(vm, in, size);
        if (s) {
            *text = host_string(h, s, *size);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        type = xxemul_dotnet_vm_object_type(vm, (uint32_t)in.bits);
        if (!type) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!strcmp(type, "System.DBNull")) {
            *text = host_string(h, "", 0);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (!strcmp(type, "System.Text.StringBuilder") || !strcmp(type, "System.IO.StringWriter"))
            return bcl_builder_string(h, vm, (uint32_t)in.bits, text, size);
        if (!strcmp(type, "System.Guid")) return bcl_guid_format(h, vm, in, NULL, 0, text, size);
        if (!strcmp(type, "System.Decimal")) return bcl_decimal_text(h, vm, in, NULL, text, size);
        if (!strcmp(type, "System.DateTime") || !strcmp(type, "System.TimeSpan"))
            return bcl_clock_format(h, vm, type, in, object_value(0), NULL, 0, text, size);
        if (!strncmp(type, "System.Collections.Generic.KeyValuePair`2<", sizeof("System.Collections.Generic.KeyValuePair`2<") - 1)) {
            const xxemul_dotnet_type *pair = xxemul_dotnet_vm_closed_type(vm, type);
            if (!pair || xxemul_dotnet_vm_unbox(vm, (uint32_t)in.bits, &unboxed) != XXEMUL_STATUS_OK)
                return XXEMUL_STATUS_DECODE_ERROR;
            return bcl_keyvalue_text(h, vm, pair, unboxed, text, size);
        }
        if (!strncmp(type, "System.Tuple`", sizeof("System.Tuple`") - 1) ||
            !strncmp(type, "System.ValueTuple", sizeof("System.ValueTuple") - 1)) {
            int handled;
            xxemul_status status = bcl_tuple_string(h, vm, in, text, size, &handled);
            if (handled || status != XXEMUL_STATUS_OK) return status;
        }
        if (use_override) {
            xxemul_dotnet_value result;
            int handled;
            xxemul_status status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_TOSTRING, &in, 1, &result, &handled);
            if (status != XXEMUL_STATUS_OK) return status;
            if (handled) {
                s = result.bits ? get_string(vm, result, size) : "";
                if (!s) return XXEMUL_STATUS_DECODE_ERROR;
                *text = host_string(h, s, *size);
                return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
            }
        }
        if (xxemul_dotnet_vm_unbox(vm, (uint32_t)in.bits, &unboxed) == XXEMUL_STATUS_OK) {
            const xxemul_dotnet_class *enumeration = xxemul_dotnet_vm_enum_type(vm, (uint32_t)in.bits);
            uint8_t primitive = xxemul_dotnet_primitive_type(type);
            if (enumeration) return enum_string(h, vm, enumeration, unboxed.bits, NULL, 0, text, size);
            if (primitive) return primitive_string(h, vm, primitive, unboxed, NULL, NULL, 0, text, size);
            if ((xxemul_dotnet_framework_struct(type) || xxemul_dotnet_framework_generic_struct(type)) && !strstr(type, "Enumerator"))
                return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ToString on %s is unsupported", type);
            if (integer(unboxed, &integer_value) || unboxed.kind == XXEMUL_DOTNET_VALUE_F)
                return stringify_core(h, vm, unboxed, 0, text, size);
        }
        if (xxemul_dotnet_vm_object_is(vm, (uint32_t)in.bits, "System.Exception") == 1)
            return exception_string(h, vm, in, type, text, size);
        o = lookup(h, vm, (uint32_t)in.bits);
        if (o && (o->kind == BCL_METHOD || o->kind == BCL_PROPERTY || o->kind == BCL_FIELD || o->kind == BCL_FRAMEWORK_MEMBER))
            return bcl_member_text(h, vm, o, text, size);
        if (o && o->kind == BCL_CONSTANT && o->name && (!strcmp(type, "System.Globalization.CultureInfo"))) {
            s = strchr(o->name, ':') ? strchr(o->name, ':') + 1 : "";
            *size = strlen(s);
            *text = host_string(h, s, *size);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (o && o->kind == BCL_VERSION) {
            version_text(o, version_fields(o), number);
            *size = strlen(number);
            *text = host_string(h, number, *size);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (o && o->kind == BCL_PARAMETER) return reflection_parameter_text(h, o, text, size);
        if (o && o->kind == BCL_TYPE && o->name && strchr(o->name, '`') && !strpbrk(o->name, "<[&*")) return reflection_open_text(h, vm, o->name, text, size);
        s = o && o->kind == BCL_TYPE && o->name ? o->name : type;
        *size = strlen(s);
        *text = host_string(h, s, *size);
        if (*text && (s == type || (o && o->kind == BCL_TYPE)) && xxemul_dotnet_vm_closed_type(vm, s)) closed_type_brackets(*text, *size);
        return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
    }
    if (integer(in, &integer_value)) snprintf(number, sizeof(number), "%" PRId64, integer_value);
    else if (in.kind == XXEMUL_DOTNET_VALUE_F) return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "floating-point default formatting is unsupported");
    else return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    *size = strlen(number);
    *text = host_string(h, number, *size);
    return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
}

static xxemul_status stringify(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value in, char **text, size_t *size)
{
    return stringify_core(h, vm, in, 1, text, size);
}

static xxemul_status format_append(xxemul_dotnet_bcl_host *h, bcl_object *buffer, const char *part, size_t size, size_t padding, int left)
{
    size_t available = h->config.max_native_bytes - h->native_bytes + buffer->capacity;
    size_t end;
    char *at;
    if (!size && !padding) return XXEMUL_STATUS_OK;
    if (size > available - buffer->length || padding > available - buffer->length - size) return XXEMUL_STATUS_LIMIT_REACHED;
    end = buffer->length + size + padding;
    if (end > buffer->capacity) {
        size_t capacity = buffer->capacity ? 2 * buffer->capacity : 64;
        uint8_t *bytes;
        if (capacity < end || capacity > available) capacity = end;
        bytes = realloc(buffer->bytes, capacity);
        if (!bytes) return XXEMUL_STATUS_OUT_OF_MEMORY;
        h->native_bytes += capacity - buffer->capacity;
        buffer->bytes = bytes;
        buffer->capacity = capacity;
    }
    at = (char *)buffer->bytes + buffer->length;
    if (size) memcpy(at + (left ? 0 : padding), part, size);
    if (padding) memset(at + (left ? size : 0), ' ', padding);
    buffer->length = end;
    return XXEMUL_STATUS_OK;
}

static int format_number(const char *format, size_t size, size_t *at, size_t *number)
{
    size_t begin = *at;
    *number = 0;
    while (*at < size && format[*at] >= '0' && format[*at] <= '9' && *number < 1000000) {
        *number = 10 * *number + (size_t)(format[*at] - '0');
        ++*at;
    }
    while (*at < size && format[*at] == ' ') ++*at;
    /* As in the CLR, the digits end at 1000000 or more: a longer number
     * leaves a digit behind, which the caller refuses. */
    return begin < size && format[begin] >= '0' && format[begin] <= '9';
}

static xxemul_status format_item(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, xxemul_dotnet_value argument,
                                  const char *spec, size_t spec_size, xxemul_dotnet_value provider, char **text, size_t *size)
{
    const xxemul_dotnet_class *type;
    const char *name;
    uint8_t primitive;
    if (argument.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
    /* An empty format is the default one, as is a missing one. */
    if (!argument.bits) return stringify(h, vm, argument, text, size);
    type = xxemul_dotnet_vm_enum_type(vm, (uint32_t)argument.bits);
    name = xxemul_dotnet_vm_object_type(vm, (uint32_t)argument.bits);
    primitive = name ? xxemul_dotnet_primitive_type(name) : 0;
    if (name && !strcmp(name, "System.Guid"))
        return bcl_guid_format(h, vm, argument, spec, spec_size, text, size);
    if (name && (!strcmp(name, "System.DateTime") || !strcmp(name, "System.TimeSpan")))
        return bcl_clock_format(h, vm, name, argument, provider, spec, spec_size, text, size);
    if (!type && ((primitive >= 4 && primitive <= 13) || (name && !strcmp(name, "System.Decimal")))) {
        const number_culture *culture;
        xxemul_dotnet_value unboxed;
        xxemul_status status = number_provider(h, vm, provider, &culture);
        if (status != XXEMUL_STATUS_OK) return status;
        if (!primitive) return bcl_decimal_format(h, vm, argument, culture, spec, spec_size, text, size);
        status = xxemul_dotnet_vm_unbox(vm, (uint32_t)argument.bits, &unboxed);
        return status == XXEMUL_STATUS_OK ? primitive_string(h, vm, primitive, unboxed, culture, spec, spec_size, text, size) : status;
    }
    if (spec_size) {
        if (type) {
            xxemul_dotnet_value unboxed;
            xxemul_status status = xxemul_dotnet_vm_unbox(vm, (uint32_t)argument.bits, &unboxed);
            return status == XXEMUL_STATUS_OK ? enum_string(h, vm, type, unboxed.bits, spec, spec_size, text, size) : status;
        }
    }
    if (!type && !primitive) {
        xxemul_dotnet_value formatted;
        int handled;
        xxemul_status status = xxemul_dotnet_vm_format_guest(vm, argument, spec, spec_size, provider, &formatted, &handled);
        if (status != XXEMUL_STATUS_OK) return status;
        if (handled) {
            const char *result = formatted.bits ? get_string(vm, formatted, size) : "";
            if (!result) return XXEMUL_STATUS_DECODE_ERROR;
            if (!formatted.bits) *size = 0;
            *text = host_string(h, result, *size);
            return *text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (spec_size && xxemul_dotnet_vm_object_is(vm, (uint32_t)argument.bits, "System.IFormattable") == 1)
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "formatting of %s is unsupported", name);
    }
    return stringify(h, vm, argument, text, size);
}

static xxemul_status composite_format(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const char *signature,
                                       const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *out)
{
    bcl_object buffer = {0};
    const char *format;
    xxemul_dotnet_value provider = object_value(0), formatter = object_value(0);
    uint32_t array = 0;
    size_t size, at = 0;
    xxemul_status status = XXEMUL_STATUS_OK;
    char *unescaped = NULL;
    const char *message = "Input string was not in a correct format.";
    if (!strncmp(signature, "(System.IFormatProvider,", sizeof("(System.IFormatProvider,") - 1)) {
        if (arguments[0].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
        provider = arguments[0];
        if (provider.bits && arguments[1].bits) {
            int handled;
            status = culture_guest_format(h, vm, provider, "System.ICustomFormatter", &formatter, &handled);
            if (status != XXEMUL_STATUS_OK) return status;
            if (!handled) formatter = object_value(0);
        }
        ++arguments;
        --count;
    }
    format = get_string(vm, *arguments++, &size);
    if (!format)
        return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.",
                                             "format");
    --count;
    if (strstr(signature, "System.Object[])")) {
        if (arguments[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || arguments[0].bits > UINT32_MAX) return XXEMUL_STATUS_DECODE_ERROR;
        array = (uint32_t)arguments[0].bits;
        if (!array) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "args");
        status = xxemul_dotnet_vm_array_length(vm, array, &count);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    while (at < size) {
        size_t begin = at;
        while (at < size && format[at] != '{' && format[at] != '}') ++at;
        if (at != begin) status = format_append(h, &buffer, format + begin, at - begin, 0, 0);
        else if (at + 1 < size && format[at] == format[at + 1]) {
            status = format_append(h, &buffer, format + at, 1, 0, 0);
            at += 2;
        } else {
            size_t index, alignment = 0, spec_size = 0, part_size, units = 0;
            int left = 0;
            const char *spec = NULL;
            char *part;
            xxemul_dotnet_value argument;
            if (format[at++] != '{' || !format_number(format, size, &at, &index)) goto invalid;
            if (index >= count) {
                message = "Index (zero based) must be greater than or equal to zero and less than the size of the argument list.";
                goto invalid;
            }
            if (at < size && format[at] == ',') {
                ++at;
                while (at < size && format[at] == ' ') ++at;
                if (at < size && format[at] == '-') {
                    left = 1;
                    ++at;
                }
                if (!format_number(format, size, &at, &alignment)) goto invalid;
            }
            if (at < size && format[at] == ':') {
                /* Doubled braces stand for one brace also in the item's format. */
                if (!unescaped && !(unescaped = host_alloc(h, size))) {
                    status = XXEMUL_STATUS_LIMIT_REACHED;
                    break;
                }
                for (++at; at < size; ++at) {
                    if (format[at] == '{' || format[at] == '}') {
                        if (at + 1 == size || format[at] != format[at + 1]) {
                            if (format[at] == '{') goto invalid;
                            break;
                        }
                        ++at;
                    }
                    unescaped[spec_size++] = format[at];
                }
                spec = unescaped;
            }
            if (at == size || format[at++] != '}') goto invalid;
            if (array) {
                status = xxemul_dotnet_vm_array_get(vm, array, index, &argument);
                if (status != XXEMUL_STATUS_OK) break;
            } else argument = arguments[index];
            part = NULL;
            if (formatter.bits) {
                /* ICustomFormatter.Format. NULL leaves the argument to its own format. */
                xxemul_dotnet_value call[4], formatted = {0};
                uint32_t text = 0;
                int handled;
                call[0] = formatter;
                call[2] = argument;
                call[3] = provider;
                if (spec && spec_size && (status = xxemul_dotnet_vm_new_string(vm, spec, spec_size, &text)) != XXEMUL_STATUS_OK) break;
                call[1] = object_value(text);
                status = xxemul_dotnet_vm_interface_guest(vm, "System.ICustomFormatter", "Format",
                    "(System.String,System.Object,System.IFormatProvider)System.String", call, 4, &formatted, &handled);
                if (status != XXEMUL_STATUS_OK) break;
                if (!handled) {
                    status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "this ICustomFormatter is unsupported");
                    break;
                }
                if (formatted.bits) {
                    const char *own = get_string(vm, formatted, &part_size);
                    if (!own || !(part = host_string(h, own, part_size))) {
                        status = XXEMUL_STATUS_LIMIT_REACHED;
                        break;
                    }
                }
            }
            if (!part) status = format_item(h, vm, argument, spec, spec_size, provider, &part, &part_size);
            if (status != XXEMUL_STATUS_OK) break;
            if (alignment) {
                utf16_reader reader = {(const unsigned char *)part, 0, part_size, 0};
                uint16_t unit;
                while (utf16_next(&reader, &unit) > 0) ++units;
            }
            status = format_append(h, &buffer, part, part_size, alignment > units ? alignment - units : 0, left);
            host_free(h, part, part_size + 1);
        }
        if (status != XXEMUL_STATUS_OK) break;
    }
    if (status == XXEMUL_STATUS_OK) status = text_result(vm, buffer.length ? (const char *)buffer.bytes : "", buffer.length, out);
    goto done;
invalid:
    status = xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", message, NULL);
done:
    if (unescaped) host_free(h, unescaped, size);
    host_free(h, buffer.bytes, buffer.capacity);
    return status;
}

static const char console_newline[] = "\r\n";

static xxemul_status emit(xxemul_dotnet_bcl_host *h, unsigned stream, const char *p, size_t n)
{
    if (n > h->config.max_output_bytes - h->output_bytes) return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "managed output budget reached");
    h->output_bytes += n;
    if (h->config.output_callback) h->config.output_callback(h->config.output_context, stream, p, n);
    return XXEMUL_STATUS_OK;
}

static const char *exception_known(const char *type, uint32_t *result)
{
    static const struct { const char *name, *message; uint32_t result; } defaults[] = {
        {"System.SystemException", "System error.", 0x80131501u},
        {"System.ApplicationException", "Error in the application.", 0x80131600u},
        {"System.Reflection.TargetInvocationException", "Exception has been thrown by the target of an invocation.", 0x80131604u},
        {"System.Reflection.TargetParameterCountException", "Number of parameters specified does not match the expected number.", 0x8002000eu},
        {"System.Reflection.AmbiguousMatchException", "Ambiguous match found.", 0x8000211du},
        {"System.ArithmeticException", "Overflow or underflow in the arithmetic operation.", 0x80070216u},
        {"System.DivideByZeroException", "Attempted to divide by zero.", 0x80020012u},
        {"System.OverflowException", "Arithmetic operation resulted in an overflow.", 0x80131516u},
        {"System.NullReferenceException", "Object reference not set to an instance of an object.", 0x80004003u},
        {"System.IndexOutOfRangeException", "Index was outside the bounds of the array.", 0x80131508u},
        {"System.InvalidCastException", "Specified cast is not valid.", 0x80004002u},
        {"System.ArrayTypeMismatchException", "Attempted to access an element as a type incompatible with the array.", 0x80131503u},
        {"System.ArgumentException", "Value does not fall within the expected range.", 0x80070057u},
        {"System.ArgumentNullException", "Value cannot be null.", 0x80004003u},
        {"System.ArgumentOutOfRangeException", "Specified argument was out of the range of valid values.", 0x80131502u},
        {"System.InvalidOperationException", "Operation is not valid due to the current state of the object.", 0x80131509u},
        {"System.AggregateException", "One or more errors occurred.", 0x80131500u},
        {"System.FormatException", "One of the identified items was in an invalid format.", 0x80131537u},
        {"System.NotSupportedException", "Specified method is not supported.", 0x80131515u},
        {"System.NotImplementedException", "The method or operation is not implemented.", 0x80004001u},
        {"System.IO.IOException", "I/O error occurred.", 0x80131620u},
        {"System.IO.InvalidDataException", "Found invalid data while decoding.", 0x80131501u},
        {"System.IO.FileNotFoundException", "Unable to find the specified file.", 0x80070002u},
        {"System.IO.DirectoryNotFoundException", "Attempted to access a path that is not on the disk.", 0x80070003u},
        {"System.IO.EndOfStreamException", "Attempted to read past the end of the stream.", 0x80070026u},
        {"System.UnauthorizedAccessException", "Attempted to perform an unauthorized operation.", 0x80070005u},
        {"System.ObjectDisposedException", "Cannot access a disposed object.", 0x80131622u},
        {"System.OutOfMemoryException", "Insufficient memory to continue the execution of the program.", 0x8007000eu},
        {"System.StackOverflowException", "Operation caused a stack overflow.", 0x800703e9u},
        {"System.BadImageFormatException", "Format of the executable (.exe) or library (.dll) is invalid.", 0x8007000bu},
        {"System.FieldAccessException", "Attempted to access a field that is not accessible by the caller.", 0x80131507u},
        {"System.Resources.MissingManifestResourceException", "Unable to find manifest resource.", 0x80131532u},
        {"System.AccessViolationException", "Attempted to read or write protected memory. This is often an indication that other memory is corrupt.", 0x80004003u},
        {"System.AppDomainUnloadedException", "Attempted to access an unloaded AppDomain.", 0x80131014u},
        {"System.CannotUnloadAppDomainException", "Attempt to unload the AppDomain failed.", 0x80131015u},
        {"System.ContextMarshalException", "Attempted to marshal an object across a context boundary.", 0x80131504u},
        {"System.DataMisalignedException", "A datatype misalignment was detected in a load or store instruction.", 0x80131541u},
        {"System.Diagnostics.Tracing.EventSourceException", "An error occurred when writing to a listener.", 0x80131500u},
        {"System.ExecutionEngineException", "Internal error in the runtime.", 0x80131506u},
        {"System.Globalization.CultureNotFoundException", "Culture is not supported.", 0x80070057u},
        {"System.IO.DriveNotFoundException", "Attempted to access a drive that is not available.", 0x80070003u},
        {"System.IO.IsolatedStorage.IsolatedStorageException", "An error occurred while accessing IsolatedStorage.", 0x80131450u},
        {"System.IO.PathTooLongException", "The specified path, file name, or both are too long. The fully qualified file name must be less than 260 characters, and the directory name must be less than 248 characters.", 0x800700ceu},
        {"System.InsufficientExecutionStackException", "Insufficient stack to continue executing the program safely. This can happen from having too many functions on the call stack or function on the stack using too much stack space.", 0x80131578u},
        {"System.InsufficientMemoryException", "Insufficient memory to continue the execution of the program.", 0x8013153du},
        {"System.InvalidProgramException", "Common Language Runtime detected an invalid program.", 0x8013153au},
        {"System.InvalidTimeZoneException", "Exception of type 'System.InvalidTimeZoneException' was thrown.", 0x80131500u},
        {"System.MemberAccessException", "Cannot access member.", 0x8013151au},
        {"System.MethodAccessException", "Attempt to access the method failed.", 0x80131510u},
        {"System.MissingFieldException", "Attempted to access a non-existing field.", 0x80131511u},
        {"System.MissingMemberException", "Attempted to access a missing member.", 0x80131512u},
        {"System.MissingMethodException", "Attempted to access a missing method.", 0x80131513u},
        {"System.MulticastNotSupportedException", "Attempted to add multiple callbacks to a delegate that does not support multicast.", 0x80131514u},
        {"System.NotFiniteNumberException", "Number encountered was not a finite quantity.", 0x80131528u},
        {"System.OperationCanceledException", "The operation was canceled.", 0x8013153bu},
        {"System.PlatformNotSupportedException", "Operation is not supported on this platform.", 0x80131539u},
        {"System.RankException", "Attempted to operate on an array with the incorrect number of dimensions.", 0x80131517u},
        {"System.Reflection.CustomAttributeFormatException", "Binary format of the specified custom attribute was invalid.", 0x80131605u},
        {"System.Reflection.InvalidFilterCriteriaException", "Specified filter criteria was invalid.", 0x80131601u},
        {"System.Reflection.TargetException", "Error in the application.", 0x80131603u},
        {"System.Resources.MissingSatelliteAssemblyException", "Resource lookup fell back to the ultimate fallback resources in a satellite assembly, but that satellite either was not found or could not be loaded. Please consider reinstalling or repairing the application.", 0x80131536u},
        {"System.Runtime.InteropServices.COMException", "Error HRESULT E_FAIL has been returned from a call to a COM component.", 0x80004005u},
        {"System.Runtime.InteropServices.ExternalException", "External component has thrown an exception.", 0x80004005u},
        {"System.Runtime.InteropServices.InvalidComObjectException", "Attempt has been made to use a COM object that does not have a backing class factory.", 0x80131527u},
        {"System.Runtime.InteropServices.InvalidOleVariantTypeException", "Specified OLE variant was invalid.", 0x80131531u},
        {"System.Runtime.InteropServices.MarshalDirectiveException", "Marshaling directives are invalid.", 0x80131535u},
        {"System.Runtime.InteropServices.SEHException", "External component has thrown an exception.", 0x80004005u},
        {"System.Runtime.InteropServices.SafeArrayRankMismatchException", "Specified array was not of the expected rank.", 0x80131538u},
        {"System.Runtime.InteropServices.SafeArrayTypeMismatchException", "Specified array was not of the expected type.", 0x80131533u},
        {"System.Runtime.Remoting.RemotingException", "Unknown remoting error.", 0x8013150bu},
        {"System.Runtime.Remoting.RemotingTimeoutException", "Unknown remoting error.", 0x8013150bu},
        {"System.Runtime.Remoting.ServerException", "Unknown remoting error.", 0x8013150eu},
        {"System.Runtime.Serialization.SerializationException", "Serialization error.", 0x8013150cu},
        {"System.Security.Cryptography.CryptographicException", "Error occurred during a cryptographic operation.", 0x80131430u},
        {"System.Security.Cryptography.CryptographicUnexpectedOperationException", "Error occurred during a cryptographic operation.", 0x80131431u},
        {"System.Security.HostProtectionException", "System error.", 0x80131501u},
        {"System.Security.Policy.PolicyException", "Error occurred while performing a policy operation.", 0x80131416u},
        {"System.Security.Principal.IdentityNotMappedException", "Some or all identity references could not be translated.", 0x80131501u},
        {"System.Security.SecurityException", "Security error.", 0x8013150au},
        {"System.Security.VerificationException", "Operation could destabilize the runtime.", 0x8013150du},
        {"System.Security.XmlSyntaxException", "Invalid syntax.", 0x80131418u},
        {"System.Text.DecoderFallbackException", "Value does not fall within the expected range.", 0x80070057u},
        {"System.Text.EncoderFallbackException", "Value does not fall within the expected range.", 0x80070057u},
        {"System.Threading.AbandonedMutexException", "The wait completed due to an abandoned mutex.", 0x8013152du},
        {"System.Threading.LockRecursionException", "Exception of type 'System.Threading.LockRecursionException' was thrown.", 0x80131500u},
        {"System.Threading.SemaphoreFullException", "Adding the specified count to the semaphore would cause it to exceed its maximum count.", 0x80131501u},
        {"System.Threading.SynchronizationLockException", "Object synchronization method was called from an unsynchronized block of code.", 0x80131518u},
        {"System.Threading.Tasks.TaskCanceledException", "A task was canceled.", 0x8013153bu},
        {"System.Threading.Tasks.TaskSchedulerException", "An exception was thrown by a TaskScheduler.", 0x80131500u},
        {"System.Threading.ThreadInterruptedException", "Thread was interrupted from a waiting state.", 0x80131519u},
        {"System.Threading.ThreadStateException", "Thread was in an invalid state for the operation being executed.", 0x80131520u},
        {"System.Threading.WaitHandleCannotBeOpenedException", "No handle of the given name exists.", 0x8013152cu},
        {"System.TimeZoneNotFoundException", "Exception of type 'System.TimeZoneNotFoundException' was thrown.", 0x80131500u},
        {"System.TimeoutException", "The operation has timed out.", 0x80131505u},
        {"System.TypeUnloadedException", "Type had been unloaded.", 0x80131013u},
        {"System.ComponentModel.Design.CheckoutException", "External component has thrown an exception.", 0x80004005u},
        {"System.ComponentModel.InvalidAsynchronousStateException", "Exception of type 'System.ComponentModel.InvalidAsynchronousStateException' was thrown.", 0x80070057u},
        {"System.ComponentModel.InvalidEnumArgumentException", "Exception of type 'System.ComponentModel.InvalidEnumArgumentException' was thrown.", 0x80070057u},
        {"System.ComponentModel.WarningException", "Exception of type 'System.ComponentModel.WarningException' was thrown.", 0x80131501u},
        {"System.Configuration.ConfigurationException", "Exception of type 'System.Configuration.ConfigurationException' was thrown.", 0x80131902u},
        {"System.Configuration.SettingsPropertyIsReadOnlyException", "Exception of type 'System.Configuration.SettingsPropertyIsReadOnlyException' was thrown.", 0x80131500u},
        {"System.Configuration.SettingsPropertyNotFoundException", "Exception of type 'System.Configuration.SettingsPropertyNotFoundException' was thrown.", 0x80131500u},
        {"System.Configuration.SettingsPropertyWrongTypeException", "Exception of type 'System.Configuration.SettingsPropertyWrongTypeException' was thrown.", 0x80131500u},
        {"System.IO.InternalBufferOverflowException", "System error.", 0x80131905u},
        {"System.Net.WebException", "Operation is not valid due to the current state of the object.", 0x80131509u},
        {"System.Security.Authentication.AuthenticationException", "System error.", 0x80131501u},
        {"System.Security.Authentication.InvalidCredentialException", "System error.", 0x80131501u},
        {"System.Text.RegularExpressions.RegexMatchTimeoutException", "The operation has timed out.", 0x80131505u},
        {"System.UriFormatException", "One of the identified items was in an invalid format.", 0x80131537u},
        {"System.Management.Instrumentation.InstanceNotFoundException", "Exception of type 'System.Management.Instrumentation.InstanceNotFoundException' was thrown.", 0x80131500u},
        {"System.Management.Instrumentation.InstrumentationBaseException", "Exception of type 'System.Management.Instrumentation.InstrumentationBaseException' was thrown.", 0x80131500u},
        {"System.Management.Instrumentation.InstrumentationException", "Exception of type 'System.Management.Instrumentation.InstrumentationException' was thrown.", 0x80131500u},
        {"System.Collections.Generic.KeyNotFoundException", "The given key was not present in the dictionary.", 0x80131577u}
    };
    size_t i;
    for (i = 0; i < sizeof(defaults) / sizeof(*defaults); ++i)
        if (!strcmp(type, defaults[i].name)) {
            if (result) *result = defaults[i].result;
            return defaults[i].message;
        }
    return NULL;
}
static const char *exception_default(const char *type)
{
    return exception_known(type, NULL);
}

static const char *exception_message(xxemul_dotnet_vm *vm, uint32_t reference, char *buffer, size_t capacity)
{
    uint32_t text = xxemul_dotnet_vm_exception_message(vm, reference);
    const char *type = xxemul_dotnet_vm_object_type(vm, reference);
    const char *initializer = xxemul_dotnet_vm_exception_initializer(vm, reference);
    const char *message;
    if (text) return xxemul_dotnet_vm_get_string(vm, text, NULL);
    if (initializer) {
        snprintf(buffer, capacity, "The type initializer for '%s' threw an exception.", initializer);
        return buffer;
    }
    if (!type) return "";
    message = exception_default(type);
    if (message) return message;
    snprintf(buffer, capacity, "Exception of type '%s' was thrown.", type);
    if (strchr(type, '<')) closed_type_brackets(buffer, strlen(buffer));
    return buffer;
}

/* A constructor of a library exception. Without a message argument it stores
 * the text of its own class, also for a derived class. A null argument
 * selects the general text. */
static xxemul_status exception_construct(xxemul_dotnet_vm *vm, xxemul_dotnet_value object, const char *base, int given,
                                         xxemul_dotnet_value message, uint32_t inner)
{
    const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)object.bits), *text = exception_default(base);
    char general[512];
    uint32_t reference = given ? (uint32_t)message.bits : 0;
    if (type && !reference && (given ? exception_default(type) != NULL : text && strcmp(type, base))) {
        xxemul_status status;
        if (given) {
            snprintf(general, sizeof(general), "Exception of type '%s' was thrown.", type);
            text = general;
        }
        status = xxemul_dotnet_vm_new_string(vm, text, strlen(text), &reference);
        if (status != XXEMUL_STATUS_OK) return status;
    }
    xxemul_dotnet_vm_set_exception(vm, (uint32_t)object.bits, reference, inner);
    {
        uint32_t *result = xxemul_dotnet_vm_exception_value(vm, (uint32_t)object.bits, 'R');
        if (result) (void)exception_known(base, result);
    }
    return XXEMUL_STATUS_OK;
}

static int framework_assembly(const char *assembly)
{
    static const char *const names[] = {"mscorlib",
                                        "System.Private.CoreLib",
                                        "System.Runtime",
                                        "System.Runtime.InteropServices",
                                        "System.Console",
                                        "System",
                                        "System.Core",
                                        "System.Xml",
                                        "System.Xml.Linq",
                                        "System.Xml.ReaderWriter",
                                        "System.Xml.XDocument",
                                        "System.Xml.XmlDocument",
                                        "System.Numerics",
                                        "System.Runtime.Numerics",
                                        "System.Text.Encoding",
                                        "System.Text.Encoding.Extensions",
                                        "System.Security.Cryptography",
                                        "System.Security.Cryptography.Algorithms",
                                        "System.IO.Compression",
                                        "System.Resources.ResourceManager",
                                        "netstandard"};
    size_t i;
    if (!assembly) return 0;
    for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!strcmp(assembly, names[i])) return 1;
    return 0;
}
static int framework_scope(const xxemul_dotnet_method_info *m)
{
    return framework_assembly(m->assembly_name);
}
static int glob_match(const char *pattern, size_t pn, const char *text, size_t tn)
{
    size_t pi = 0, ti = 0, star = SIZE_MAX, retry = 0;
    while (ti < tn) {
        if (pi < pn && (pattern[pi] == '?' || pattern[pi] == text[ti])) {
            ++pi;
            ++ti;
        } else if (pi < pn && pattern[pi] == '*') {
            star = pi++;
            retry = ti;
        } else if (star != SIZE_MAX) {
            pi = star + 1;
            ti = ++retry;
        } else return 0;
    }
    while (pi < pn && pattern[pi] == '*') ++pi;
    return pi == pn;
}
typedef struct service_signature {
    const char *type, *name, *signature;
} service_signature;

static int primitive_signature(const xxemul_dotnet_method_info *method, uint8_t primitive)
{
    const char *signature = method->signature, *returns;
    char typed[64];
    if (!method->has_this) return 0;
    if (!strcmp(method->name, "ToString")) {
        if (!strcmp(signature, "()System.String")) return 1;
        if (primitive == 3 || primitive == 25) return 0;
        if (!strcmp(signature, "(System.IFormatProvider)System.String")) return primitive != 24;
        if (!strcmp(signature, "(System.String)System.String")) return primitive != 2;
        return primitive != 2 && primitive != 24 && !strcmp(signature, "(System.String,System.IFormatProvider)System.String");
    }
    if (!strcmp(method->name, "GetHashCode")) return !strcmp(signature, "()System.Int32");
    if (!strcmp(method->name, "Equals")) returns = "System.Boolean";
    else if (!strcmp(method->name, "CompareTo") && primitive < 24) returns = "System.Int32";
    else return 0;
    snprintf(typed, sizeof(typed), "(System.Object)%s", returns);
    if (!strcmp(signature, typed)) return 1;
    snprintf(typed, sizeof(typed), "(%s)%s", method->type_name, returns);
    return primitive < 24 && !strcmp(signature, typed);
}

static int supported_signature(const xxemul_dotnet_method_info *method)
{
    static const service_signature list[] = {
#define S(t, n, s) {t, n, s}
        S("System.Object", ".ctor", "()System.Void"),
        S("System.Object", "GetType", "()System.Type"),
        S("System.Object", "MemberwiseClone", "()System.Object"),
        S("System.Object", "ToString", "()System.String"),
        S("System.Object", "Equals", "(System.Object)System.Boolean"),
        S("System.Object", "Equals", "(System.Object,System.Object)System.Boolean"),
        S("System.Object", "GetHashCode", "()System.Int32"),
        S("System.Object", "ReferenceEquals", "(System.Object,System.Object)System.Boolean"),
        S("System.ValueType", "ToString", "()System.String"),
        S("System.Enum", "ToString", "()System.String"),
        S("System.Enum", "ToString", "(System.String)System.String"),
        S("System.Enum", "ToString", "(System.IFormatProvider)System.String"),
        S("System.Enum", "ToString", "(System.String,System.IFormatProvider)System.String"),
        S("System.Runtime.InteropServices.Marshal", "GetLastWin32Error", "()System.Int32"),
        S("System.Text.UTF8Encoding", ".ctor", "()System.Void"),
        S("System.Text.UTF8Encoding", ".ctor", "(System.Boolean)System.Void"),
        S("System.Text.UTF8Encoding", ".ctor", "(System.Boolean,System.Boolean)System.Void"),
        S("System.Text.Encoding", "get_UTF8", "()System.Text.Encoding"),
        S("System.Text.Encoding", "GetBytes", "(System.String)System.Byte[]"),
        S("System.Text.Encoding", "GetString", "(System.Byte[])System.String"),
        S("System.Console", "set_OutputEncoding", "(System.Text.Encoding)System.Void"),
        S("System.Console", "get_Error", "()System.IO.TextWriter"),
        S("System.Console", "get_Out", "()System.IO.TextWriter"),
        S("System.Reflection.Assembly", "GetExecutingAssembly", "()System.Reflection.Assembly"),
        S("System.Reflection.Assembly", "GetEntryAssembly", "()System.Reflection.Assembly"),
        S("System.Reflection.Assembly", "Load", "(System.Byte[])System.Reflection.Assembly"),
        S("System.Reflection.Assembly", "get_Location", "()System.String"),
        S("System.Reflection.Assembly", "GetManifestResourceStream", "(System.String)System.IO.Stream"),
        S("System.Reflection.Assembly", "get_EntryPoint", "()System.Reflection.MethodInfo"),
        S("System.Reflection.MethodBase", "GetParameters", "()System.Reflection.ParameterInfo[]"),
        S("System.Reflection.MethodInfo", "GetParameters", "()System.Reflection.ParameterInfo[]"),
        S("System.Reflection.MethodBase", "Invoke", "(System.Object,System.Object[])System.Object"),
        S("System.Reflection.MethodInfo", "Invoke", "(System.Object,System.Object[])System.Object"),
        S("System.Resources.ResourceManager", ".ctor", "(System.String,System.Reflection.Assembly)System.Void"),
        S("System.Resources.ResourceManager", "GetObject", "(System.String)System.Object"),
        S("System.IO.MemoryStream", ".ctor", "()System.Void"),
        S("System.IO.MemoryStream", ".ctor", "(System.Byte[])System.Void"),
        S("System.IO.MemoryStream", "ToArray", "()System.Byte[]"),
        S("System.IO.Compression.DeflateStream", ".ctor", "(System.IO.Stream,System.IO.Compression.CompressionMode)System.Void"),
        S("System.IO.Compression.DeflateStream", ".ctor", "(System.IO.Stream,System.IO.Compression.CompressionMode,System.Boolean)System.Void"),
        S("System.IO.Compression.GZipStream", ".ctor", "(System.IO.Stream,System.IO.Compression.CompressionMode)System.Void"),
        S("System.IO.Compression.GZipStream", ".ctor", "(System.IO.Stream,System.IO.Compression.CompressionMode,System.Boolean)System.Void"),
        S("ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream", ".ctor", "(System.IO.Stream)System.Void"),
        S("System.Security.Cryptography.SHA256", "Create", "()System.Security.Cryptography.SHA256"),
        S("System.Security.Cryptography.HashAlgorithm", "ComputeHash", "(System.IO.Stream)System.Byte[]"),
        S("System.Security.Cryptography.HashAlgorithm", "ComputeHash", "(System.Byte[])System.Byte[]"),
        S("System.IDisposable", "Dispose", "()System.Void"),
        S("System.Security.Cryptography.HashAlgorithm", "Dispose", "()System.Void"),
        S("System.Security.Cryptography.SHA256", "Dispose", "()System.Void"),
        S("System.BitConverter", "ToString", "(System.Byte[])System.String"),
        S("System.String", "Concat", "(System.Object)System.String"),
        S("System.String", "Concat", "(System.Object,System.Object)System.String"),
        S("System.String", "Concat", "(System.Object,System.Object,System.Object)System.String"),
        S("System.String", "Concat", "(System.Object[])System.String"),
        S("System.String", "Concat", "(System.String,System.String)System.String"),
        S("System.String", "Concat", "(System.String,System.String,System.String)System.String"),
        S("System.String", "Concat", "(System.String,System.String,System.String,System.String)System.String"),
        S("System.String", "Concat", "(System.String[])System.String"),
        S("System.String", "Format", "(System.String,System.Object)System.String"),
        S("System.String", "Format", "(System.String,System.Object,System.Object)System.String"),
        S("System.String", "Format", "(System.String,System.Object,System.Object,System.Object)System.String"),
        S("System.String", "Format", "(System.String,System.Object[])System.String"),
        S("System.String", "Format", "(System.IFormatProvider,System.String,System.Object)System.String"),
        S("System.String", "Format", "(System.IFormatProvider,System.String,System.Object,System.Object)System.String"),
        S("System.String", "Format", "(System.IFormatProvider,System.String,System.Object,System.Object,System.Object)System.String"),
        S("System.String", "Format", "(System.IFormatProvider,System.String,System.Object[])System.String"),
        S("System.String", "op_Equality", "(System.String,System.String)System.Boolean"),
        S("System.String", "op_Inequality", "(System.String,System.String)System.Boolean"),
        S("System.String", "Equals", "(System.String)System.Boolean"),
        S("System.String", "Equals", "(System.String,System.String)System.Boolean"),
        S("System.String", "Replace", "(System.String,System.String)System.String"),
        S("System.String", "ToLower", "()System.String"),
        S("System.String", "ToLowerInvariant", "()System.String"),
        S("System.String", "ToUpperInvariant", "()System.String"),
        S("System.String", "StartsWith", "(System.String)System.Boolean"),
        S("System.String", "Substring", "(System.Int32)System.String"),
        S("System.String", "Substring", "(System.Int32,System.Int32)System.String"),
        S("System.String", "get_Chars", "(System.Int32)System.Char"),
        S("System.String", "get_Length", "()System.Int32"),
        S("System.String", "ToString", "()System.String"),
        S("System.Int32", "Parse", "(System.String)System.Int32"),
        S("System.AppDomain", "get_CurrentDomain", "()System.AppDomain"),
        S("System.ResolveEventHandler", ".ctor", "(System.Object,System.IntPtr)System.Void"),
        S("System.AppDomain", "add_AssemblyResolve", "(System.ResolveEventHandler)System.Void"),
        S("System.IO.Path", "GetDirectoryName", "(System.String)System.String"),
        S("System.IO.Path", "GetFileName", "(System.String)System.String"),
        S("System.IO.Path", "GetFileNameWithoutExtension", "(System.String)System.String"),
        S("System.IO.Directory", "GetFiles", "(System.String,System.String)System.String[]"),
        S("System.IO.File", "Exists", "(System.String)System.Boolean"),
        S("System.IO.File", "OpenRead", "(System.String)System.IO.FileStream"),
        S("System.Exception", ".ctor", "()System.Void"),
        S("System.Exception", ".ctor", "(System.String)System.Void"),
        S("System.Exception", ".ctor", "(System.String,System.Exception)System.Void"),
        S("System.Exception", "GetType", "()System.Type"),
        S("System.Exception", "get_Message", "()System.String"),
        S("System.Exception", "ToString", "()System.String"),
        S("System.Exception", "get_InnerException", "()System.Exception"),
        S("System.Exception", "get_HelpLink", "()System.String"),
        S("System.Exception", "set_HelpLink", "(System.String)System.Void"),
        S("System.Exception", "set_Source", "(System.String)System.Void"),
        S("System.Exception", "get_HResult", "()System.Int32"),
        S("System.Exception", "set_HResult", "(System.Int32)System.Void"),
        S("System.Exception", "get_Source", "()System.String"),
        S("System.Exception", "get_TargetSite", "()System.Reflection.MethodBase"),
        S("System.Type", "ToString", "()System.String"),
        S("System.Type", "get_FullName", "()System.String"),
        S("System.Type", "GetTypeFromHandle", "(System.RuntimeTypeHandle)System.Type"),
        S("System.Environment", "get_NewLine", "()System.String"),
        S("System.IO.TextWriter", "get_NewLine", "()System.String"),
        S("System.Version", "ToString", "()System.String"),
        S("System.Math", "Round", "(System.Double)System.Double"),
        S("System.Math", "Floor", "(System.Double)System.Double"),
        S("System.Math", "Ceiling", "(System.Double)System.Double"),
        S("System.Math", "Sqrt", "(System.Double)System.Double"),
        S("System.Math", "Abs", "(System.Double)System.Double"),
        S("System.Math", "Truncate", "(System.Double)System.Double"),
        S("System.Math", "Pow", "(System.Double,System.Double)System.Double"),
        S("System.BitConverter", "GetBytes", "(System.Int32)System.Byte[]"),
        S("System.BitConverter", "GetBytes", "(System.Int64)System.Byte[]"),
        S("System.BitConverter", "GetBytes", "(System.UInt32)System.Byte[]"),
        S("System.BitConverter", "GetBytes", "(System.UInt64)System.Byte[]"),
        S("System.BitConverter", "ToInt32", "(System.Byte[],System.Int32)System.Int32"),
        S("System.BitConverter", "ToInt64", "(System.Byte[],System.Int32)System.Int64")
#undef S
    };
    size_t i;
    for (i = 0; i < sizeof(list) / sizeof(list[0]); ++i)
        if (!strcmp(method->type_name, list[i].type) && !strcmp(method->name, list[i].name) && !strcmp(method->signature, list[i].signature)) return 1;
    if (!strcmp(method->type_name, "System.Console") || !strcmp(method->type_name, "System.IO.TextWriter")) {
        static const char *const types[] = {"System.String", "System.Object", "System.Int32",   "System.Int64",
                                            "System.UInt32", "System.UInt64", "System.Boolean", "System.Char",
                                            "System.Single", "System.Double"};
        if (strcmp(method->name, "Write") && strcmp(method->name, "WriteLine")) return 0;
        if (!strcmp(method->signature, "()System.Void")) return 1;
        if (!strcmp(method->signature, "(System.String,System.Object)System.Void") ||
            !strcmp(method->signature, "(System.String,System.Object,System.Object)System.Void") ||
            !strcmp(method->signature, "(System.String,System.Object,System.Object,System.Object)System.Void") ||
            !strcmp(method->signature, "(System.String,System.Object[])System.Void")) return 1;
        for (i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
            char signature[128];
            snprintf(signature, sizeof(signature), "(%s)System.Void", types[i]);
            if (!strcmp(method->signature, signature)) return 1;
        }
    }
    if (!strcmp(method->type_name, "System.IO.Stream") || !strcmp(method->type_name, "System.IO.MemoryStream") || !strcmp(method->type_name, "System.IO.FileStream") ||
        !strcmp(method->type_name, "System.IO.UnmanagedMemoryStream") || !strcmp(method->type_name, "System.IO.Compression.DeflateStream") ||
        !strcmp(method->type_name, "System.IO.Compression.GZipStream") ||
        !strcmp(method->type_name, "ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream")) {
        if ((!strcmp(method->name, "Close") || !strcmp(method->name, "Flush") || !strcmp(method->name, "Dispose")) && !strcmp(method->signature, "()System.Void"))
            return 1;
        if (!strcmp(method->name, "Dispose") && !strcmp(method->signature, "(System.Boolean)System.Void")) return 1;
        if (!strcmp(method->name, "WriteByte") && !strcmp(method->signature, "(System.Byte)System.Void")) return 1;
        if (!strcmp(method->name, "ReadByte") && !strcmp(method->signature, "()System.Int32")) return 1;
        if (!strcmp(method->name, "set_Position") && !strcmp(method->signature, "(System.Int64)System.Void")) return 1;
        if (!strcmp(method->name, "CopyTo") && !strcmp(method->signature, "(System.IO.Stream)System.Void")) return 1;
        if (!strcmp(method->name, "Seek") && !strcmp(method->signature, "(System.Int64,System.IO.SeekOrigin)System.Int64")) return 1;
        if ((!strcmp(method->name, "get_Length") || !strcmp(method->name, "get_Position")) && !strcmp(method->signature, "()System.Int64")) return 1;
        if (!strcmp(method->name, "Read") && !strcmp(method->signature, "(System.Byte[],System.Int32,System.Int32)System.Int32")) return 1;
        if (!strcmp(method->name, "Write") && !strcmp(method->signature, "(System.Byte[],System.Int32,System.Int32)System.Void")) return 1;
    }
    return 0;
}

static uint8_t bcl_name_id(const char *text, const char *const *names, size_t count)
{
    size_t i;
    for (i = 1; i < count; ++i)
        if (!strcmp(text, names[i])) return (uint8_t)i;
    return 0;
}

static uint32_t bcl_bound_method(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method)
{
    uint32_t *slot = xxemul_dotnet_vm_bcl_binding(vm, method);
    uint32_t binding = slot ? *slot : 0;
    if (!binding) {
        int permitted = !strcmp(method->type_name, "ICSharpCode.SharpZipLib.Zip.Compression.Streams.InflaterInputStream")
                            ? (h->config.flags & XXEMUL_DOTNET_BCL_SHARPZIP_STREAMS) != 0
                            : framework_scope(method);
        binding = 1;
        if (permitted && supported_signature(method)) {
            unsigned type = bcl_name_id(method->type_name, bcl_type_names, sizeof(bcl_type_names) / sizeof(*bcl_type_names));
            unsigned name = bcl_name_id(method->name, bcl_name_names, sizeof(bcl_name_names) / sizeof(*bcl_name_names));
            unsigned fast = 0;
            if (type == TYPE_System_String) {
                if (name == METHOD_get_Length) fast = XXEMUL_DOTNET_STRING_LENGTH;
                if (name == METHOD_get_Chars) fast = XXEMUL_DOTNET_STRING_CHAR;
            } else if (type == TYPE_System_Exception && name == METHOD__ctor && !strcmp(method->signature, "(System.String)System.Void"))
                fast = XXEMUL_DOTNET_EXCEPTION_MESSAGE_CTOR;
            binding = 2u | ((uint32_t)type << 8) | ((uint32_t)name << 16) | ((uint32_t)fast << 24);
        } else if (permitted) {
            uint8_t primitive = xxemul_dotnet_primitive_type(method->type_name);
            if (primitive && primitive_signature(method, primitive))
                binding = 2u | ((uint32_t)TYPE_Primitive << 8) | ((uint32_t)primitive << 16);
            else if (!strcmp(method->type_name, "System.Text.StringBuilder")) {
                unsigned name = 0;
                if (!strcmp(method->name, "get_Length") && !strcmp(method->signature, "()System.Int32")) name = BUILDER_BOUND_LENGTH;
                else if (!strcmp(method->name, "get_Chars") && !strcmp(method->signature, "(System.Int32)System.Char")) name = BUILDER_BOUND_CHAR;
                else if (!strcmp(method->name, "set_Length") && !strcmp(method->signature, "(System.Int32)System.Void")) name = BUILDER_BOUND_SET_LENGTH;
                else if (!strcmp(method->name, "Append")) {
                    if (!strcmp(method->signature, "(System.Char)System.Text.StringBuilder")) name = BUILDER_BOUND_APPEND_CHAR;
                    else if (!strcmp(method->signature, "(System.String)System.Text.StringBuilder")) name = BUILDER_BOUND_APPEND_STRING;
                }
                binding = 2u | ((uint32_t)TYPE_System_Text_StringBuilder << 8) | ((uint32_t)name << 16);
            }
        }
        if (slot) *slot = binding;
    }
    return binding;
}

static int concat_strings(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_value *a,
                          size_t count, xxemul_dotnet_value *out, xxemul_status *status)
{
    const char *parts[4];
    char numbers[4][11];
    size_t lengths[4], i, total = 0;
    size_t available = h->config.max_native_bytes - h->native_bytes;
    uint32_t reference;
    char *text;
    for (i = 0; i < count; ++i) {
        parts[i] = get_string(vm, a[i], &lengths[i]);
        if (!parts[i]) {
            if (a[i].kind != XXEMUL_DOTNET_VALUE_OBJECT) return 0;
            if (a[i].bits) {
                uint32_t reference_id = (uint32_t)a[i].bits, magnitude;
                xxemul_dotnet_value boxed;
                const char *type;
                char *end = numbers[i] + sizeof(numbers[i]), *start = end;
                int negative;
                if (xxemul_dotnet_vm_unbox(vm, reference_id, &boxed) != XXEMUL_STATUS_OK || boxed.kind != XXEMUL_DOTNET_VALUE_I4)
                    return 0;
                type = xxemul_dotnet_vm_object_type(vm, reference_id);
                if (!type || strcmp(type, "System.Int32") || xxemul_dotnet_vm_enum_type(vm, reference_id)) return 0;
                /* Format the common boxed integer on the stack. The
                 * unsigned magnitude also covers Int32.MinValue. */
                magnitude = (uint32_t)boxed.bits;
                negative = magnitude > INT32_MAX;
                if (negative) magnitude = 0u - magnitude;
                do {
                    *--start = (char)('0' + magnitude % 10);
                    magnitude /= 10;
                } while (magnitude);
                if (negative) *--start = '-';
                parts[i] = start;
                lengths[i] = (size_t)(end - start);
            } else parts[i] = "";
        }
    }
    for (i = 0; i < count; ++i) {
        /* The old path held the accumulated buffer and the copied part
         * across realloc. Keep exactly that native budget check. */
        if (available - total < 2 || lengths[i] > (available - total - 2) / 2) {
            *status = XXEMUL_STATUS_LIMIT_REACHED;
            return 1;
        }
        total += lengths[i];
    }
    *status = xxemul_dotnet_vm_alloc_string(vm, total, &reference, &text);
    if (*status != XXEMUL_STATUS_OK) return 1;
    for (i = 0; i < count; ++i) {
        memcpy(text, parts[i], lengths[i]);
        text += lengths[i];
    }
    xxemul_dotnet_vm_finish_string(vm, reference);
    *out = object_value(reference);
    return 1;
}

static xxemul_status string_slice(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_value *a,
                                  size_t count, int character, const char *s, size_t n, xxemul_dotnet_value *out)
{
    utf16_reader reader = {(const unsigned char *)s, 0, n, 0};
    int ascii;
    size_t length = xxemul_dotnet_vm_string_units(vm, (uint32_t)a[0].bits, &ascii);
    size_t available = h->config.max_native_bytes - h->native_bytes, bytes;
    int64_t index = 0, requested;
    int index_valid = integer(a[1], &index);
    uint16_t found = 0;
    uint32_t reference;
    char *text;
    xxemul_status status;
    if (n >= available / sizeof(uint16_t)) return XXEMUL_STATUS_LIMIT_REACHED;
    available -= (n + 1) * sizeof(uint16_t);
    if (!ascii) {
        utf16_reader check = reader;
        uint16_t unit;
        int step;
        length = 0;
        while ((step = utf16_next(&check, &unit)) > 0) {
            if ((uint64_t)index == length) found = unit;
            ++length;
        }
        if (step < 0) return XXEMUL_STATUS_DECODE_ERROR;
    }
    if (!index_valid || index < 0 || (uint64_t)index > length)
        return xxemul_dotnet_vm_raise_type(vm, character ? "System.IndexOutOfRangeException" : "System.ArgumentOutOfRangeException");
    if (character) {
        if ((uint64_t)index == length) return xxemul_dotnet_vm_raise_type(vm, "System.IndexOutOfRangeException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, ascii ? (unsigned char)s[index] : found);
        return XXEMUL_STATUS_OK;
    }
    requested = (int64_t)length - index;
    if (count == 3 && (!integer(a[2], &requested) || requested < 0 || (uint64_t)requested > length - (size_t)index))
        return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    if (!available || (uint64_t)requested > (available - 1) / 3) return XXEMUL_STATUS_LIMIT_REACHED;
    if (ascii) return text_result(vm, s + index, (size_t)requested, out);
    bytes = utf16_slice(reader, (size_t)index, (size_t)requested, NULL);
    status = xxemul_dotnet_vm_alloc_string(vm, bytes, &reference, &text);
    if (status != XXEMUL_STATUS_OK) return status;
    (void)utf16_slice(reader, (size_t)index, (size_t)requested, text);
    xxemul_dotnet_vm_finish_string(vm, reference);
    *out = object_value(reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status string_dispatch(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, unsigned name, const char *signature,
                                     const xxemul_dotnet_value *a, size_t count, xxemul_dotnet_value *out, int *handled)
{
    const char *s;
    size_t n, i;
    xxemul_status status;
    *handled = 1;
    if (name == METHOD_Format) return composite_format(h, vm, signature, a, count, out);
    if (name == METHOD_Concat) {
        /* Fixed-arity strings and integers can copy directly into the result. */
        if (count >= 2 && count <= 4 && concat_strings(h, vm, a, count, out, &status)) return status;
        char *text = NULL;
        size_t total = 0, items = count;
        uint32_t array = 0;
        xxemul_dotnet_value item;
        if (count == 1 && (!strcmp(signature, "(System.Object[])System.String") || !strcmp(signature, "(System.String[])System.String"))) {
            if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            array = (uint32_t)a[0].bits;
            status = xxemul_dotnet_vm_array_length(vm, array, &items);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        text = host_alloc(h, 1);
        if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
        for (i = 0; i < items; ++i) {
            char *part, *grown;
            size_t part_size;
            if (array) {
                if ((status = xxemul_dotnet_vm_array_get(vm, array, i, &item)) != XXEMUL_STATUS_OK) goto concat_done;
            } else item = a[i];
            status = stringify(h, vm, item, &part, &part_size);
            if (status != XXEMUL_STATUS_OK) goto concat_done;
            if (part_size > h->config.max_native_bytes - total - 1 || part_size > h->config.max_native_bytes - h->native_bytes) {
                host_free(h, part, part_size + 1);
                status = XXEMUL_STATUS_LIMIT_REACHED;
                goto concat_done;
            }
            grown = realloc(text, total + part_size + 1);
            if (!grown) {
                host_free(h, part, part_size + 1);
                status = XXEMUL_STATUS_OUT_OF_MEMORY;
                goto concat_done;
            }
            text = grown;
            h->native_bytes += part_size;
            memcpy(text + total, part, part_size);
            total += part_size;
            text[total] = 0;
            host_free(h, part, part_size + 1);
        }
        status = text_result(vm, text, total, out);
    concat_done:
        host_free(h, text, total + 1);
        return status;
    }
    if ((name == METHOD_op_Equality || name == METHOD_Equals || name == METHOD_op_Inequality) && count == 2) {
        size_t na, nb;
        const char *sa = get_string(vm, a[0], &na), *sb = get_string(vm, a[1], &nb);
        int equal;
        if (!sa && !a[0].bits) equal = !sb && !a[1].bits;
        else equal = sa && sb && na == nb && !memcmp(sa, sb, na);
        if (name == METHOD_op_Inequality) equal = !equal;
        *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)equal);
        return XXEMUL_STATUS_OK;
    }
    if (!count || (s = get_string(vm, a[0], &n)) == NULL) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
    if (name == METHOD_Replace && count == 3) {
        size_t old_size, new_size, at = 0, total = 0;
        const char *old = get_string(vm, a[1], &old_size), *replacement = get_string(vm, a[2], &new_size);
        char *buffer;
        if (!old || !old_size) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        if (!replacement) {
            if (a[2].bits) return XXEMUL_STATUS_INVALID_ARGUMENT;
            replacement = "";
            new_size = 0;
        }
        while (at < n) {
            if (old_size <= n - at && !memcmp(s + at, old, old_size)) {
                if (new_size > h->config.max_native_bytes - total) return XXEMUL_STATUS_LIMIT_REACHED;
                total += new_size;
                at += old_size;
            } else {
                ++at;
                ++total;
            }
        }
        buffer = host_alloc(h, total + 1);
        if (!buffer) return XXEMUL_STATUS_LIMIT_REACHED;
        at = 0;
        i = 0;
        while (at < n) {
            if (old_size <= n - at && !memcmp(s + at, old, old_size)) {
                memcpy(buffer + i, replacement, new_size);
                i += new_size;
                at += old_size;
            } else buffer[i++] = s[at++];
        }
        status = text_result(vm, buffer, total, out);
        host_free(h, buffer, total + 1);
        return status;
    }
    if (name == METHOD_StartsWith && count == 2) {
        size_t length;
        const char *prefix = get_string(vm, a[1], &length);
        if (!prefix) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        *out = value(XXEMUL_DOTNET_VALUE_I4, length <= n && !memcmp(s, prefix, length));
        return XXEMUL_STATUS_OK;
    }
    if (name == METHOD_get_Length && count == 1) {
        int ascii;
        *out = value(XXEMUL_DOTNET_VALUE_I4, xxemul_dotnet_vm_string_units(vm, (uint32_t)a[0].bits, &ascii));
        return XXEMUL_STATUS_OK;
    }
    if ((name == METHOD_Substring && (count == 2 || count == 3)) || (name == METHOD_get_Chars && count == 2))
        return string_slice(h, vm, a, count, name == METHOD_get_Chars, s, n, out);
    if (name == METHOD_ToString && count == 1) {
        *out = a[0];
        return XXEMUL_STATUS_OK;
    }
    *handled = 0;
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

/* Service implementation below intentionally selects explicit types/methods.
 * An unrecognized overload or service returns UNSUPPORTED_INSTRUCTION. */
static int number_white_space(char ch)
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

static xxemul_status parse_int32(xxemul_dotnet_vm *vm, const char *text, size_t size, xxemul_dotnet_value *out)
{
    size_t i = 0, start;
    uint32_t magnitude = 0, limit;
    int negative = 0, overflow = 0;
    if (!text) return xxemul_dotnet_vm_raise_detail(vm, "System.ArgumentNullException", "Value cannot be null.", "String");
    while (i < size && number_white_space(text[i])) ++i;
    if (i < size && (text[i] == '-' || text[i] == '+')) negative = text[i++] == '-';
    start = i;
    limit = negative ? UINT32_C(2147483648) : UINT32_C(2147483647);
    for (; i < size && text[i] >= '0' && text[i] <= '9'; ++i) {
        uint32_t digit = (uint32_t)(text[i] - '0');
        if (magnitude > (limit - digit) / 10u) overflow = 1;
        else magnitude = magnitude * 10u + digit;
    }
    if (i == start) return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    while (i < size && number_white_space(text[i])) ++i;
    while (i < size && !text[i]) ++i;
    if (i != size) return xxemul_dotnet_vm_raise_detail(vm, "System.FormatException", "Input string was not in a correct format.", NULL);
    if (overflow) return xxemul_dotnet_vm_raise_detail(vm, "System.OverflowException",
        "Value was either too large or too small for an Int32.", NULL);
    *out = value(XXEMUL_DOTNET_VALUE_I4, negative ? 0u - magnitude : magnitude);
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_get_enumerator(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, uint32_t reference, xxemul_dotnet_value *out)
{
    const char *text, *type;
    size_t size, length;
    bcl_object *enumerator;
    xxemul_status status;
    text = get_string(vm, object_value(reference), &size);
    if (text) {
        type = "System.CharEnumerator";
        length = xxemul_dotnet_vm_string_units(vm, reference, NULL);
        if (length > SIZE_MAX / sizeof(uint16_t)) return XXEMUL_STATUS_LIMIT_REACHED;
    } else {
        const char *array_type = xxemul_dotnet_vm_object_type(vm, reference);
        if (xxemul_dotnet_vm_array_length(vm, reference, &length) != XXEMUL_STATUS_OK)
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        size = strlen(array_type);
        type = size >= 2 && !strcmp(array_type + size - 2, "[]") ? "System.Array+SZArrayEnumerator" : "System.Array+ArrayEnumerator";
    }
    status = new_host_object(h, vm, type, BCL_ENUMERATOR, &enumerator);
    if (status != XXEMUL_STATUS_OK) return status;
    enumerator->source = reference;
    enumerator->length = length;
    if (text && length) {
        utf16_reader reader = {(const unsigned char *)text, 0, size, 0};
        uint16_t *units = host_alloc(h, length * sizeof(*units));
        size_t i;
        if (!units) return XXEMUL_STATUS_LIMIT_REACHED;
        enumerator->bytes = (uint8_t *)units;
        enumerator->capacity = length * sizeof(*units);
        for (i = 0; i < length; ++i)
            if (utf16_next(&reader, &units[i]) != 1) return XXEMUL_STATUS_DECODE_ERROR;
    }
    *out = object_value(enumerator->reference);
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_enumerator_call(xxemul_dotnet_vm *vm, bcl_object *o, const char *name,
                                         const char *signature, xxemul_dotnet_value *out)
{
    if (!strcmp(name, "MoveNext") && !strcmp(signature, "()System.Boolean")) {
        if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        if (o->position <= o->length) ++o->position;
        *out = value(XXEMUL_DOTNET_VALUE_I4, o->position <= o->length);
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "Reset") && !strcmp(signature, "()System.Void")) {
        o->position = 0;
        return XXEMUL_STATUS_OK;
    }
    if (!strcmp(name, "get_Current") && (!strcmp(signature, "()System.Object") || !strcmp(signature, "()System.Char"))) {
        uint32_t item;
        xxemul_status status;
        if (!o->position || o->position > o->length || o->closed)
            return xxemul_dotnet_vm_raise_detail(vm, "System.InvalidOperationException",
                o->position ? "Enumeration already finished." : "Enumeration has not started. Call MoveNext.", NULL);
        if (o->bytes) {
            xxemul_dotnet_value character = value(XXEMUL_DOTNET_VALUE_I4, ((const uint16_t *)o->bytes)[o->position - 1]);
            if (!strcmp(signature, "()System.Char")) {
                *out = character;
                return XXEMUL_STATUS_OK;
            }
            status = xxemul_dotnet_vm_box(vm, "System.Char", character, &item);
        } else status = xxemul_dotnet_vm_boxed_array_item(vm, o->source, o->position - 1, &item);
        if (status == XXEMUL_STATUS_OK) *out = object_value(item);
        return status;
    }
    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
}

static int primitive_value_kind(uint8_t kind, xxemul_dotnet_value input)
{
    if (kind >= 24) return input.kind == XXEMUL_DOTNET_VALUE_NATIVE;
    if (kind >= 12) return input.kind == XXEMUL_DOTNET_VALUE_F;
    return input.kind == (kind >= 10 ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_I4);
}

static int32_t primitive_compare(xxemul_dotnet_vm *vm, uint8_t kind, uint64_t x, uint64_t y)
{
    unsigned width;
    uint64_t mask;
    if (kind == 12 || kind == 13) {
        double left, right;
        memcpy(&left, &x, sizeof(left));
        memcpy(&right, &y, sizeof(right));
        if (kind == 12) {
            left = (float)left;
            right = (float)right;
        }
        if (isnan(left) || isnan(right)) return !!isnan(right) - !!isnan(left);
        return (left > right) - (left < right);
    }
    if (kind == 2) return (x != 0) - (y != 0);
    width = primitive_integer_width(kind, vm);
    mask = UINT64_MAX >> (64 - width);
    x &= mask;
    y &= mask;
    if (primitive_integer_signed(kind)) {
        /* Flip the sign bit to compare in signed order without overflow. */
        uint64_t sign = UINT64_C(1) << (width - 1);
        x ^= sign;
        y ^= sign;
    }
    if (width <= 16) return (int32_t)x - (int32_t)y;
    return (x > y) - (x < y);
}

static uint32_t primitive_hash(uint8_t kind, uint64_t bits)
{
    uint32_t low = (uint32_t)bits;
    switch (kind) {
        case 2: return bits != 0;
        case 3: return (uint16_t)low | low << 16;
        case 4:
            low = (low & 0x80) ? low | UINT32_C(0xffffff00) : low & 0xff;
            return low ^ (low << 8);
        case 6:
            low = (low & 0x8000) ? low | UINT32_C(0xffff0000) : low & 0xffff;
            return (uint16_t)low | low << 16;
        case 10: case 11: return low ^ (uint32_t)(bits >> 32);
        case 12: {
            double f;
            float single;
            memcpy(&f, &bits, sizeof(f));
            single = (float)f;
            if (!single) return 0;
            memcpy(&low, &single, sizeof(low));
            return low;
        }
        case 13:
            if (!(bits << 1)) return 0;
            return low ^ (uint32_t)(bits >> 32);
        case 25: return low & UINT32_C(0x7fffffff);
        default: return low;
    }
}

static xxemul_status primitive_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                   uint8_t kind, const xxemul_dotnet_value *args, size_t count, xxemul_dotnet_value *out)
{
    xxemul_dotnet_value receiver = args[0];
    if (receiver.kind == XXEMUL_DOTNET_VALUE_OBJECT &&
        xxemul_dotnet_vm_unbox(vm, (uint32_t)receiver.bits, &receiver) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_DECODE_ERROR;
    if (!primitive_value_kind(kind, receiver)) return XXEMUL_STATUS_DECODE_ERROR;
    if (!strcmp(method->name, "ToString")) {
        const char *format = NULL;
        char *text;
        size_t length = 0, size;
        const number_culture *culture = NULL;
        xxemul_status status;
        if (count > 1 && !strncmp(method->signature, "(System.String", sizeof("(System.String") - 1)) {
            format = get_string(vm, args[1], &length);
            if (!format && (args[1].kind != XXEMUL_DOTNET_VALUE_OBJECT || args[1].bits)) return XXEMUL_STATUS_DECODE_ERROR;
        }
        if (strstr(method->signature, "System.IFormatProvider")) {
            if (args[count - 1].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
            status = number_provider(h, vm, args[count - 1], &culture);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        status = primitive_string(h, vm, kind, receiver, culture, format, length, &text, &size);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, size, out);
        host_free(h, text, size + 1);
        return status;
    }
    if (!strcmp(method->name, "GetHashCode")) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, primitive_hash(kind, receiver.bits));
        return XXEMUL_STATUS_OK;
    }
    {
        int equals = !strcmp(method->name, "Equals"), order;
        xxemul_dotnet_value other = args[1];
        if (!strncmp(method->signature, "(System.Object)", sizeof("(System.Object)") - 1)) {
            const char *type;
            if (other.kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
            type = xxemul_dotnet_vm_object_type(vm, (uint32_t)other.bits);
            if (!type || strcmp(type, method->type_name)) {
                if (!equals && other.bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
                *out = value(XXEMUL_DOTNET_VALUE_I4, equals ? 0u : 1u);
                return XXEMUL_STATUS_OK;
            }
            if (xxemul_dotnet_vm_unbox(vm, (uint32_t)other.bits, &other) != XXEMUL_STATUS_OK) return XXEMUL_STATUS_DECODE_ERROR;
        }
        if (!primitive_value_kind(kind, other)) return XXEMUL_STATUS_DECODE_ERROR;
        order = primitive_compare(vm, kind, receiver.bits, other.bits);
        *out = value(XXEMUL_DOTNET_VALUE_I4, equals ? (uint32_t)(order == 0) : (uint32_t)order);
        return XXEMUL_STATUS_OK;
    }
}

static const number_culture *number_of(xxemul_dotnet_bcl_host *h, const bcl_object *o);
#include "xxemul_dotnet_unicode.inc"
#include "xxemul_dotnet_math.inc"
#include "xxemul_dotnet_collections.inc"
#include "xxemul_dotnet_everyday.inc"
#include "xxemul_dotnet_list_members.inc"
#include "xxemul_dotnet_binary.inc"
#include "xxemul_dotnet_decimal.inc"
#include "xxemul_dotnet_linq.inc"
#include "xxemul_dotnet_utilities.inc"
#include "xxemul_dotnet_cultures.inc"
#include "xxemul_dotnet_culture_data.inc"
#include "xxemul_dotnet_exceptions.inc"
#include "xxemul_dotnet_guid.inc"
#include "xxemul_dotnet_generic_services.inc"
#include "xxemul_dotnet_threading.inc"
#include "xxemul_dotnet_text_files.inc"
#include "xxemul_dotnet_regex.inc"
#include "xxemul_dotnet_xml.inc"
#include "xxemul_dotnet_reflection.inc"
#include "xxemul_dotnet_dynamic.inc"
#include "xxemul_dotnet_reflection_invoke.inc"
#include "xxemul_dotnet_failures.inc"
#include "xxemul_dotnet_stack_trace.inc"

static void bcl_roots_visit(const xxemul_dotnet_bcl_host *h, const xxemul_dotnet_vm *vm,
                            void (*visit)(void *, uint32_t), void *visitor)
{
    const bcl_root *root;
    size_t i;
    for (root = h->roots; root; root = root->previous) {
        if (root->vm != vm) continue;
        for (i = 0; i < sizeof(root->values) / sizeof(*root->values); ++i)
            if (root->values[i]) visit(visitor, xxemul_dotnet_vm_value_reference(*root->values[i]));
        for (i = 0; i < root->count; ++i)
            visit(visitor, xxemul_dotnet_vm_value_reference(
                *(const xxemul_dotnet_value *)(const void *)((const char *)root->span + i * root->stride)));
        if (root->reference) visit(visitor, *root->reference);
        if (root->collection) bcl_collection_visit(root->collection, visit, visitor);
        if (root->cursor) linq_cursor_visit(root->cursor, visit, visitor);
        if (root->groups) {
            for (i = 0; i < root->groups->count; ++i) linq_cursor_visit(&root->groups->buffers[i], visit, visitor);
            if (root->groups->index) bcl_collection_visit(root->groups->index, visit, visitor);
        }
    }
}

static xxemul_status bcl_monitor_call(xxemul_dotnet_bcl_host *h, xxemul_dotnet_vm *vm,
                                      const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a,
                                      size_t count, xxemul_dotnet_value *result)
{
    const char *name = m->name;
    const char *signature = m->signature;
    bcl_object *o;
    int enter = !strcmp(name, "Enter"), try_enter = !strcmp(name, "TryEnter");
    int exit = !strcmp(name, "Exit"), get = !strcmp(name, "IsEntered");
    int byref = count >= 2 && a[count - 1].kind == XXEMUL_DOTNET_VALUE_BYREF;
    uint32_t owner = h->thread_id ? h->thread_id : 1;
    xxemul_status status;
    if (!strcmp(name, "Wait") || !strcmp(name, "Pulse") || !strcmp(name, "PulseAll"))
        return bcl_monitor_signal(h, vm, m, a, count, result);
    if (!enter && !try_enter && !exit && !get) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (!count || !a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
    if (enter && strcmp(signature, "(System.Object)System.Void") && strcmp(signature, "(System.Object,System.Boolean&)System.Void"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (try_enter && strcmp(signature, "(System.Object)System.Boolean") && strcmp(signature, "(System.Object,System.Int32)System.Boolean") &&
        strcmp(signature, "(System.Object,System.Boolean&)System.Void") && strcmp(signature, "(System.Object,System.Int32,System.Boolean&)System.Void"))
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if ((exit || get) && count != 1) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    o = lookup(h, vm, (uint32_t)a[0].bits);
    if (get) {
        *result = value(XXEMUL_DOTNET_VALUE_I4, o && o->monitor_depth && o->monitor_owner == owner);
        return XXEMUL_STATUS_OK;
    }
    if (exit) {
        if (!o || !o->monitor_depth || o->monitor_owner != owner)
            return xxemul_dotnet_vm_raise_type(vm, "System.Threading.SynchronizationLockException");
        --o->monitor_depth;
        return XXEMUL_STATUS_OK;
    }
    if (count > (byref ? 2u : 1u)) {
        int64_t timeout;
        if (!integer(a[1], &timeout)) return XXEMUL_STATUS_DECODE_ERROR;
        if (timeout < -1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
    }
    if (byref) {
        xxemul_dotnet_value taken;
        status = xxemul_dotnet_vm_read_reference(vm, a[count - 1], "System.Boolean", &taken);
        if (status != XXEMUL_STATUS_OK) return status;
        if (taken.bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
    }
    if (!o) o = attach_new(h, vm, (uint32_t)a[0].bits, BCL_MONITOR);
    if (!o || o->monitor_depth == UINT32_MAX) return XXEMUL_STATUS_LIMIT_REACHED;
    if (o->monitor_depth && o->monitor_owner != owner)
        return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "contended monitor: %s", m->selector);
    if (byref) {
        status = xxemul_dotnet_vm_write_reference(vm, a[count - 1], value(XXEMUL_DOTNET_VALUE_I4, 1));
        if (status != XXEMUL_STATUS_OK) return status;
    } else if (try_enter) *result = value(XXEMUL_DOTNET_VALUE_I4, 1);
    ++o->monitor_depth;
    o->monitor_owner = owner;
    return XXEMUL_STATUS_OK;
}

static xxemul_status bcl_dispatch(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *m, const xxemul_dotnet_value *a, size_t count,
                                  xxemul_dotnet_value *out)
{
    xxemul_dotnet_bcl_host *h = context;
    const char *s = NULL;
    uint32_t binding;
    unsigned t, name;
    size_t n = 0, i;
    int64_t x = 0, y = 0, z = 0;
    int generic_owner;
    bcl_object *o;
    xxemul_status status = XXEMUL_STATUS_OK;
    const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
    xxemul_dotnet_method_info inherited;
    *out = value(XXEMUL_DOTNET_VALUE_VOID, 0);
    ++h->statistics.service_calls;
    if (count == 1 && m->name[0] == '.' && !strcmp(m->type_name, "System.MarshalByRefObject")) return XXEMUL_STATUS_OK;
    /* base.Message in a class that extends ArgumentException and others. */
    if (count == 1 && m->has_this && !strcmp(m->name, "get_Message") && strcmp(m->type_name, "System.Exception") &&
        framework_assembly(m->assembly_name) && exception_default(m->type_name)) {
        inherited = *m;
        inherited.type_name = "System.Exception";
        m = &inherited;
    }
    if (m->flags & UINT32_C(0x2000)) {
        const xxemul_dotnet_pinvoke_info *native_binding = m->pinvoke;
        uint64_t before = h->remaining_native_instructions;
        uint32_t last_error = 0;
        xxemul_dotnet_value_kind expected;
        /* user32 MessageBox is the one GUI P/Invoke the collection uses. Its
         * string parameters fall outside the bounded scalar native ABI, so
         * handle it as an explicit managed service: emit the same marker the
         * native Windows MessageBox handler prints and return IDOK, so a GUI
         * sample "shows its box" and returns its value. */
        if (native_binding && native_binding->entry_point && (!strncmp(native_binding->entry_point, "MessageBox", 10)) &&
            native_binding->module_name && (strstr(native_binding->module_name, "user32") || strstr(native_binding->module_name, "USER32"))) {
            const char *text = NULL, *caption = NULL;
            size_t tn = 0, cn = 0;
            char *line;
            /* MessageBox[Ex](hWnd, text, caption, type[, langid]). VB marshals
             * the strings ByRef (String&), so an argument may be a BYREF to a
             * local holding the string; dereference it. */
            xxemul_dotnet_value av1 = count >= 2 ? a[1] : value(XXEMUL_DOTNET_VALUE_VOID, 0);
            xxemul_dotnet_value av2 = count >= 3 ? a[2] : value(XXEMUL_DOTNET_VALUE_VOID, 0);
            if (av1.kind == XXEMUL_DOTNET_VALUE_BYREF && av1.bits) av1 = *(const xxemul_dotnet_value *)(uintptr_t)av1.bits;
            if (av2.kind == XXEMUL_DOTNET_VALUE_BYREF && av2.bits) av2 = *(const xxemul_dotnet_value *)(uintptr_t)av2.bits;
            if (av1.kind == XXEMUL_DOTNET_VALUE_OBJECT) text = xxemul_dotnet_vm_get_string(vm, (uint32_t)av1.bits, &tn);
            if (av2.kind == XXEMUL_DOTNET_VALUE_OBJECT) caption = xxemul_dotnet_vm_get_string(vm, (uint32_t)av2.bits, &cn);
            if (!text) { text = ""; tn = 0; }
            if (!caption) { caption = ""; cn = 0; }
            line = host_alloc(h, tn + cn + 16);
            if (!line) return XXEMUL_STATUS_LIMIT_REACHED;
            n = (size_t)snprintf(line, tn + cn + 16, "[MessageBox] %.*s: %.*s\n", (int)cn, caption, (int)tn, text);
            ++h->statistics.service_calls;
            status = emit(h, 1, line, n);
            host_free(h, line, tn + cn + 16);
            if (status != XXEMUL_STATUS_OK) return status;
            *out = value(XXEMUL_DOTNET_VALUE_I4, 1u); /* IDOK */
            return XXEMUL_STATUS_OK;
        }
        if (native_binding && native_binding->module_name && native_binding->entry_point && !strcmp(native_binding->module_name, "xxemul") &&
            (status = culture_library_call(h, vm, native_binding->entry_point, a, count, out)) != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION)
            return status;
        if (!native_binding || count != native_binding->parameter_count || !h->pinvoke_callback ||
            (!native_binding->supported && !(h->windows_marshalling && ((const xxemul_dotnet_method *)m)->windows_marshalling)))
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported native P/Invoke: %s", m->selector);
        if (!before) return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "native P/Invoke instruction budget exhausted: %s", m->selector);
        ++h->statistics.native_calls;
        /* A caller-supplied provider can retain VM handles across calls. */
        if (!h->windows_marshalling) xxemul_dotnet_vm_collect_heap(vm, NULL, NULL);
        status = h->pinvoke_callback(h->pinvoke_context, vm, m, a, count, out, &last_error, &h->remaining_native_instructions);
        if (h->remaining_native_instructions > before)
            return host_fail(h, XXEMUL_STATUS_INVALID_ARGUMENT, "native provider increased instruction budget: %s", m->selector);
        h->statistics.native_instructions += before - h->remaining_native_instructions;
        if (status != XXEMUL_STATUS_OK) {
            h->native_address_fault = status == XXEMUL_STATUS_ADDRESS_FAULT && !xxemul_dotnet_vm_exception(vm);
            return host_fail(h, status, "native P/Invoke failed (%u): %s!%s", (unsigned)status, native_binding->module_name, native_binding->entry_point);
        }
        if (before == h->remaining_native_instructions)
            return host_fail(h, XXEMUL_STATUS_INVALID_ARGUMENT, "native provider completed without executing a guest instruction: %s", m->selector);
        switch (native_binding->return_type) {
            case 0x01: expected = XXEMUL_DOTNET_VALUE_VOID; break;
            case 0x0a:
            case 0x0b: expected = XXEMUL_DOTNET_VALUE_I8; break;
            case 0x18:
            case 0x19: expected = XXEMUL_DOTNET_VALUE_NATIVE; break;
            default: expected = XXEMUL_DOTNET_VALUE_I4; break;
        }
        if (out->kind != expected || (expected == XXEMUL_DOTNET_VALUE_I4 && out->bits > UINT32_MAX) ||
            (expected == XXEMUL_DOTNET_VALUE_NATIVE && xxemul_dotnet_vm_pointer_size(vm) == 4u && out->bits > UINT32_MAX) ||
            (native_binding->return_type == 0x02 && out->bits > 1u))
            return host_fail(h, XXEMUL_STATUS_INVALID_ARGUMENT, "native provider returned an incompatible scalar: %s", m->selector);
        if (native_binding->flags & 0x40u) h->native_last_error = last_error;
        return XXEMUL_STATUS_OK;
    }
    if (m->assembly_name && !strcmp(m->assembly_name, "Microsoft.CSharp"))
        return dynamic_binder(h, vm, m, a, count, out);
    if (m->assembly_name && !strcmp(m->assembly_name, "System.Core") &&
        collection_type_is(m->type_name, "System.Runtime.CompilerServices.CallSite`1"))
        return dynamic_site(h, vm, m, a, count, out);
    /* A site may use a framework delegate or a compiler-generated one.
     * Only targets created by dynamic_site are dispatched here. */
    if (m->has_this && count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT && !strcmp(m->name, "Invoke")) {
        const bcl_object *target = lookup(h, vm, (uint32_t)a[0].bits);
        if (target && target->kind == BCL_DYNAMIC && target->channel == DYNAMIC_TARGET)
            return dynamic_invoke(h, vm, target, m, a, count, out);
    }
    generic_owner = strchr(m->type_name, '`') != NULL;
    binding = generic_owner ? 1 : bcl_bound_method(h, vm, m);
    t = (uint8_t)(binding >> 8);
    if ((binding == 1 || t == TYPE_System_Object || t == TYPE_System_ValueType || t == TYPE_System_IDisposable) &&
        (generic_owner ||
        !strncmp(m->type_name, "System.Collections.I", sizeof("System.Collections.I") - 1) ||
        !strcmp(m->type_name, "System.StringComparer") ||
        !strcmp(m->type_name, "System.Linq.Enumerable") || !strcmp(m->type_name, "System.Tuple") ||
        !strcmp(m->type_name, "System.ValueTuple") ||
        ((!strcmp(m->type_name, "System.Object") || !strcmp(m->type_name, "System.ValueType")) &&
         (!strcmp(m->name, "Equals") || !strcmp(m->name, "GetHashCode"))) ||
        !strcmp(m->type_name, "System.IDisposable")) && framework_assembly(m->assembly_name)) {
        int handled;
        if (m->has_this && count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
            (collection_type_is(m->type_name, "System.Collections.Generic.List`1") ||
             collection_type_is(m->type_name, "System.Collections.Generic.Dictionary`2"))) {
            status = bcl_generic_collection_call(h, vm, m, a, count, out, &handled);
            if (handled) return status;
        }
        status = everyday_vector_call(h, vm, m, a, count, out, &handled);
        if (handled) return status;
        status = bcl_linq_call(h, vm, m, a, count, out, &handled);
        if (handled) {
            if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) goto unsupported;
            return status;
        }
        status = bcl_decimal_call(h, vm, m, a, count, out, &handled);
        if (handled) {
            if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) goto unsupported;
            return status;
        }
        status = bcl_generic_collection_call(h, vm, m, a, count, out, &handled);
        if (handled) return status;
    }
    if (binding == 1 && framework_assembly(m->assembly_name)) {
        if (m->has_this && count == 2 && !strcmp(m->name, "CompareTo") &&
            collection_type_is(m->type_name, "System.IComparable`1")) {
            status = bcl_framework_compare(vm, m, a, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!m->has_this && count == 2 && !strcmp(m->type_name, "System.String") && !strcmp(m->name, "Join")) {
            status = bcl_join_enumerable(h, vm, m, a, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (m->has_this && count && !strcmp(m->type_name, "System.Array")) {
            status = bcl_array_extended(vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (collection_type_is(m->type_name, "System.Lazy`1")) {
            status = bcl_lazy_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if ((!strcmp(m->type_name, "System.EventArgs") || !strcmp(m->type_name, "System.Attribute")) && m->has_this && count == 1 &&
            !strcmp(m->name, ".ctor") && !strcmp(m->signature, "()System.Void")) return XXEMUL_STATUS_OK;
        if (m->has_this && count && (!strcmp(m->type_name, "System.ArgumentException") ||
                                   !strcmp(m->type_name, "System.ArgumentNullException") ||
                                   !strcmp(m->type_name, "System.ArgumentOutOfRangeException") ||
                                   !strcmp(m->type_name, "System.Globalization.CultureNotFoundException"))) {
            status = bcl_argument_exception(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (m->has_this && count && (!strcmp(m->type_name, "System.AggregateException") || !strcmp(m->type_name, "System.ObjectDisposedException") ||
                                     !strcmp(m->type_name, "System.IO.FileNotFoundException") ||
                                     !strcmp(m->type_name, "System.ArgumentOutOfRangeException"))) {
            status = exception_details_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (m->has_this && count == 1 && !strcmp(m->name, "GetBaseException") &&
            (!strcmp(m->type_name, "System.Exception") || !strcmp(m->type_name, "System.AggregateException")))
            return exception_base(h, vm, (uint32_t)a[0].bits, out);
        if (m->has_this && count == 1 && !strcmp(m->name, "get_StackTrace") && !strcmp(m->type_name, "System.Exception")) {
            custom_output trace = {.host = h};
            size_t frames = exception_trace(&trace, vm, (uint32_t)a[0].bits, 0);
            status = trace.status;
            *out = object_value(0);
            if (status == XXEMUL_STATUS_OK && frames) status = text_result(vm, (const char *)trace.buffer.bytes, trace.buffer.length, out);
            host_free(h, trace.buffer.bytes, trace.buffer.capacity);
            return status;
        }
        if (!strcmp(m->type_name, "System.Version")) {
            status = bcl_version_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (count == 1 && (!strcmp(m->type_name, "System.Type") || !strcmp(m->type_name, "System.Reflection.MemberInfo")) &&
            !strcmp(m->name, "get_Name") && !strcmp(m->signature, "()System.String")) {
            o = lookup(h, vm, (uint32_t)a[0].bits);
            if (o && o->kind == BCL_TYPE && o->name) {
                const xxemul_dotnet_type *type = xxemul_dotnet_vm_closed_type(vm, o->name);
                const char *arguments = strchr(o->name, '<'), *end = arguments ? strrchr(o->name, '>') : NULL;
                char *text;
                size_t length, suffix;
                s = type && type->argument_count && (type->element_type == 17 || type->element_type == 18) ?
                    xxemul_dotnet_type_name(program, type->token) : o->name;
                if (!s) goto unsupported;
                /* The name of List<Int32>[] is List`1[]. A compiler name such as <Main>b__0 has no arity. */
                if (s != o->name || !end || !strchr(o->name, '`') || strchr(o->name, '`') > arguments) end = NULL;
                length = end ? (size_t)(arguments - s) : strlen(s);
                for (i = length; i && s[i - 1] != '+' && (s[i - 1] != '.' || memchr(s, '+', length)); --i) {}
                s += i;
                length -= i;
                suffix = end ? strlen(++end) : 0;
                if (!suffix) return text_result(vm, s, length, out);
                text = host_alloc(h, length + suffix);
                if (!text) return XXEMUL_STATUS_LIMIT_REACHED;
                memcpy(text, s, length);
                memcpy(text + length, end, suffix);
                status = text_result(vm, text, length + suffix, out);
                host_free(h, text, length + suffix);
                return status;
            }
        }
        if (!strcmp(m->type_name, "System.Type")) {
            if (count == 2 && (!strcmp(m->name, "op_Equality") || !strcmp(m->name, "op_Inequality")) &&
                !strcmp(m->signature, "(System.Type,System.Type)System.Boolean")) {
                int equal = a[0].bits == a[1].bits;
                *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)(equal != !strcmp(m->name, "op_Inequality")));
                return XXEMUL_STATUS_OK;
            }
            if (count == 1 && (!strcmp(m->name, "get_IsGenericType") || !strcmp(m->name, "GetGenericArguments"))) {
                const xxemul_dotnet_type *type;
                o = lookup(h, vm, (uint32_t)a[0].bits);
                if (!o || o->kind != BCL_TYPE || !o->name) goto unsupported;
                type = xxemul_dotnet_vm_closed_type(vm, o->name);
                int generic = type && type->argument_count && (type->element_type == 17 || type->element_type == 18);
                if (!type && strchr(o->name, '`')) {
                    status = reflection_more(h, vm, m, a, count, out);
                    if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
                    goto unsupported;
                }
                if (!strcmp(m->name, "get_IsGenericType")) {
                    *out = value(XXEMUL_DOTNET_VALUE_I4, (unsigned)generic);
                    return XXEMUL_STATUS_OK;
                }
                if (!strcmp(m->name, "GetGenericArguments")) {
                    uint32_t array;
                    size_t length = generic ? type->argument_count : 0;
                    status = xxemul_dotnet_vm_new_array(vm, "System.Type", length, &array);
                    if (status != XXEMUL_STATUS_OK) return status;
                    for (i = 0; i < length; ++i) {
                        xxemul_dotnet_value argument;
                        status = bcl_type_object(h, vm, type->arguments[i].name, &argument);
                        if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, argument);
                        if (status != XXEMUL_STATUS_OK) return status;
                    }
                    *out = object_value(array);
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        /* Compiler-generated iterators compare these IDs before reusing the
         * enumerable as its own enumerator. */
        if (!count && !strcmp(m->type_name, "System.Environment") && !strcmp(m->name, "GetCommandLineArgs") &&
            !strcmp(m->signature, "()System.String[]")) {
            xxemul_dotnet_root root;
            uint32_t array;
            status = xxemul_dotnet_vm_new_array(vm, "System.String", (size_t)h->argc + 1, &array);
            if (status != XXEMUL_STATUS_OK) return status;
            xxemul_dotnet_vm_push_root(vm, &root, object_value(array));
            for (i = 0; i <= (size_t)h->argc; ++i) {
                const char *argument = i ? h->argv[i - 1] : h->entry_path;
                xxemul_dotnet_value text;
                status = text_result(vm, argument, strlen(argument), &text);
                if (status == XXEMUL_STATUS_OK) status = xxemul_dotnet_vm_array_set(vm, array, i, text);
                if (status != XXEMUL_STATUS_OK) break;
            }
            xxemul_dotnet_vm_pop_root(vm, &root);
            if (status == XXEMUL_STATUS_OK) *out = object_value(array);
            return status;
        }
        if (!strcmp(m->type_name, "System.Diagnostics.Process")) {
            if (!count && !strcmp(m->name, "GetCurrentProcess") && !strcmp(m->signature, "()System.Diagnostics.Process")) {
                status = new_host_object(h, vm, m->type_name, BCL_PROCESS, &o);
                if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
                return status;
            }
            if (count == 1 && !strcmp(m->name, "get_Id") && !strcmp(m->signature, "()System.Int32")) {
                o = lookup(h, vm, (uint32_t)a[0].bits);
                if (o && o->kind == BCL_PROCESS) {
                    *out = value(XXEMUL_DOTNET_VALUE_I4, h->process_id ? h->process_id : 1);
                    return XXEMUL_STATUS_OK;
                }
            }
        }
        if (count == 2 && !strcmp(m->type_name, "System.AppDomain") && !strcmp(m->signature, "(System.EventHandler)System.Void") &&
            (!strcmp(m->name, "add_ProcessExit") || !strcmp(m->name, "remove_ProcessExit")))
            return xxemul_dotnet_vm_exit_event(vm, a, !strcmp(m->name, "remove_ProcessExit"));
        if (!strcmp(m->type_name, "System.GC") && ((!count && !strcmp(m->signature, "()System.Void")) ||
            (count == 1 && !strcmp(m->signature, "(System.Object)System.Void"))))
            return xxemul_dotnet_vm_gc(vm, m->name, count ? (uint32_t)a[0].bits : 0);
        if (count == 1 && !strcmp(m->type_name, "System.Object") && !strcmp(m->name, "Finalize") &&
            !strcmp(m->signature, "()System.Void")) return XXEMUL_STATUS_OK;
        if (!count && !strcmp(m->type_name, "System.Environment") &&
            !strcmp(m->name, "get_CurrentManagedThreadId") && !strcmp(m->signature, "()System.Int32")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, h->thread_id ? h->thread_id : 1);
            return XXEMUL_STATUS_OK;
        }
        if (!strcmp(m->type_name, "System.Threading.Thread")) {
            status = bcl_thread_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->name, ".ctor") && exception_default(m->type_name)) {
            if (count == 1 && !strcmp(m->signature, "()System.Void"))
                return exception_construct(vm, a[0], m->type_name, 0, object_value(0), 0);
            if (count == 3 && !strcmp(m->signature, "(System.String,System.Exception)System.Void"))
                return exception_construct(vm, a[0], m->type_name, 1, a[1], (uint32_t)a[2].bits);
            if (count == 3 && !strcmp(m->signature, "(System.String,System.Int32)System.Void") &&
                (!strcmp(m->type_name, "System.IO.IOException") || !strncmp(m->type_name, "System.Runtime.InteropServices.", 30))) {
                uint32_t *result;
                status = exception_construct(vm, a[0], m->type_name, 1, a[1], 0);
                result = xxemul_dotnet_vm_exception_value(vm, (uint32_t)a[0].bits, 'R');
                if (result) *result = (uint32_t)a[2].bits;
                return status;
            }
            if (count == 2 && !strcmp(m->signature, "(System.String)System.Void") &&
                strcmp(m->type_name, "System.ArgumentNullException") && strcmp(m->type_name, "System.ArgumentOutOfRangeException") &&
                strcmp(m->type_name, "System.ObjectDisposedException"))
                return exception_construct(vm, a[0], m->type_name, 1, a[1], 0);
        }
        if (!count && !strcmp(m->type_name, "System.IntPtr") && !strcmp(m->name, "get_Size") &&
            !strcmp(m->signature, "()System.Int32")) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, xxemul_dotnet_pointer_size(program));
            return XXEMUL_STATUS_OK;
        }
        if (count == 1 && !strcmp(m->type_name, "System.Environment") && !strcmp(m->name, "Exit") &&
            !strcmp(m->signature, "(System.Int32)System.Void")) {
            h->exit_requested = 1;
            h->exit_code = (uint32_t)a[0].bits;
            return XXEMUL_STATUS_HALTED;
        }
        if (!count && !strcmp(m->type_name, "System.Runtime.CompilerServices.RuntimeHelpers") &&
            !strcmp(m->name, "get_OffsetToStringData") && !strcmp(m->signature, "()System.Int32")) {
            unsigned width = program->managed_pointer_size ? program->managed_pointer_size : program->pointer_size;
            *out = value(XXEMUL_DOTNET_VALUE_I4, width + 4);
            return XXEMUL_STATUS_OK;
        }
        if (count == 1 && !strcmp(m->type_name, "System.Runtime.CompilerServices.RuntimeHelpers") && !strcmp(m->name, "GetHashCode")) {
            /* The same number as Object.GetHashCode of an object without its own one. */
            *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)a[0].bits);
            return XXEMUL_STATUS_OK;
        }
        if (count == 2 && !strcmp(m->type_name, "System.Runtime.CompilerServices.RuntimeHelpers") &&
            !strcmp(m->name, "InitializeArray") && !strcmp(m->signature, "(System.Array,System.RuntimeFieldHandle)System.Void"))
            return xxemul_dotnet_vm_initialize_array(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits);
        if (count == 2 && !strcmp(m->type_name, "System.IComparable") && !strcmp(m->name, "CompareTo") &&
            !strcmp(m->signature, "(System.Object)System.Int32")) {
            int32_t order;
            const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits);
            if (xxemul_dotnet_vm_enum_type(vm, (uint32_t)a[0].bits))
                return enum_compare(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits, 0, out);
            if (type && (!strcmp(type, "System.DateTime") || !strcmp(type, "System.TimeSpan"))) {
                int handled;
                status = xxemul_dotnet_vm_library_call(vm, "DateParser::Order(System.Object,System.Object)System.Int32", a, 2, out, &handled);
                if (status != XXEMUL_STATUS_OK || handled) return status;
            }
            status = xxemul_dotnet_vm_compare_boxed(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits, &order);
            if (status == XXEMUL_STATUS_OK) *out = value(XXEMUL_DOTNET_VALUE_I4, (uint32_t)order);
            return status;
        }
        if (count == 2 && !strcmp(m->type_name, "System.Enum")) {
            if (!strcmp(m->name, "HasFlag") && !strcmp(m->signature, "(System.Enum)System.Boolean"))
                return enum_compare(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits, 1, out);
            if (!strcmp(m->name, "CompareTo") && !strcmp(m->signature, "(System.Object)System.Int32"))
                return enum_compare(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits, 0, out);
        }
        if (count == 3 && !strcmp(m->type_name, "System.IFormattable") && !strcmp(m->name, "ToString") &&
            !strcmp(m->signature, "(System.String,System.IFormatProvider)System.String")) {
            const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits);
            if (type && !strcmp(type, "System.Guid")) return bcl_guid_call(vm, m, a, count, out);
            if (type && strcmp(type, "System.String") && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
                size_t length = 0, size = 0;
                const char *format = a[1].bits ? xxemul_dotnet_vm_get_string(vm, (uint32_t)a[1].bits, &length) : NULL;
                char *text = NULL;
                if (a[1].bits && !format) return XXEMUL_STATUS_DECODE_ERROR;
                status = format_item(h, vm, a[0], format, length, a[2], &text, &size);
                if (status == XXEMUL_STATUS_OK) status = text_result(vm, text, size, out);
                free(text);
                return status;
            }
        }
        if (count == 1 && (!strcmp(m->type_name, "System.Collections.IEnumerable") || !strcmp(m->type_name, "System.Array") ||
                           !strcmp(m->type_name, "System.String")) && !strcmp(m->name, "GetEnumerator") &&
            (!strcmp(m->signature, "()System.Collections.IEnumerator") || !strcmp(m->signature, "()System.CharEnumerator"))) {
            status = bcl_get_enumerator(h, vm, (uint32_t)a[0].bits, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (count == 1 && (!strcmp(m->type_name, "System.Collections.IEnumerator") || !strcmp(m->type_name, "System.CharEnumerator"))) {
            o = lookup(h, vm, (uint32_t)a[0].bits);
            if (o && o->kind == BCL_ENUMERATOR) return bcl_enumerator_call(vm, o, m->name, m->signature, out);
        }
        if (count == 1 && !strcmp(m->type_name, "System.Collections.ICollection") &&
            !strcmp(m->name, "get_Count") && !strcmp(m->signature, "()System.Int32") &&
            xxemul_dotnet_vm_array_length(vm, (uint32_t)a[0].bits, &n) == XXEMUL_STATUS_OK) {
            *out = value(XXEMUL_DOTNET_VALUE_I4, n);
            return XXEMUL_STATUS_OK;
        }
    }
    if (binding == 1) goto unsupported;
    t = (uint8_t)(binding >> 8);
    name = (uint8_t)(binding >> 16);
    if (t == TYPE_System_String) {
        int handled;
        status = string_dispatch(h, vm, name, m->signature, a, count, out, &handled);
        if (handled) return status;
        goto unsupported;
    }
    if (t == TYPE_Primitive) return primitive_call(h, vm, m, (uint8_t)name, a, count, out);
    if (t == TYPE_System_Text_StringBuilder) {
        if (name && count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT) {
            bcl_object *builder = lookup(h, vm, (uint32_t)a[0].bits);
            if (builder && builder->kind == BCL_UTILITY && builder->channel == BCL_BUILDER && builder->bytes &&
                builder_bound_call(vm, builder, name, a, count, out)) return XXEMUL_STATUS_OK;
        }
        int handled;
        status = bcl_utility_call(h, vm, m, a, count, out, &handled);
        if (handled && status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        goto unsupported;
    }

    o = count && a[0].kind == XXEMUL_DOTNET_VALUE_OBJECT ? lookup(h, vm, (uint32_t)a[0].bits) : NULL;
    if (t == TYPE_System_Runtime_InteropServices_Marshal && name == METHOD_GetLastWin32Error && !count) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, h->native_last_error);
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Object && name == METHOD__ctor && count == 1) return XXEMUL_STATUS_OK;
    if ((t == TYPE_System_Object || t == TYPE_System_Exception) && name == METHOD_GetType && count == 1) {
        const char *type = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits);
        if (!type) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        return bcl_type_object(h, vm, type, out);
    }
    if (t == TYPE_System_Object && name == METHOD_MemberwiseClone && count == 1) {
        uint32_t copy;
        if (!a[0].bits) return xxemul_dotnet_vm_raise_type(vm, "System.NullReferenceException");
        /* The state of a base class of the library is not a field here. */
        if (o) goto unsupported;
        status = xxemul_dotnet_vm_clone(vm, (uint32_t)a[0].bits, &copy);
        if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) goto unsupported;
        *out = object_value(copy);
        return status;
    }
    if (t == TYPE_System_Object && name == METHOD_ReferenceEquals && count == 2) {
        *out = value(XXEMUL_DOTNET_VALUE_I4, a[0].kind == a[1].kind && a[0].bits == a[1].bits);
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Object && name == METHOD_Equals && count == 2) {
        int equal = a[0].bits == a[1].bits;
        if (a[0].kind != XXEMUL_DOTNET_VALUE_OBJECT || a[1].kind != XXEMUL_DOTNET_VALUE_OBJECT) return XXEMUL_STATUS_DECODE_ERROR;
        if (!equal && a[0].bits && a[1].bits) {
            const char *left, *right;
            size_t left_size, right_size;
            int handled;
            if (!m->has_this) {
                status = xxemul_dotnet_vm_object_override(vm, XXEMUL_DOTNET_OBJECT_EQUALS, a, count, out, &handled);
                if (handled || status != XXEMUL_STATUS_OK) return status;
            }
            left = get_string(vm, a[0], &left_size);
            right = get_string(vm, a[1], &right_size);
            if (left && right) equal = left_size == right_size && !memcmp(left, right, left_size);
            else if (!(equal = xxemul_dotnet_vm_delegates_equal(vm, (uint32_t)a[0].bits, (uint32_t)a[1].bits))) {
                xxemul_dotnet_value boxed_left, boxed_right;
                if (xxemul_dotnet_vm_unbox(vm, (uint32_t)a[0].bits, &boxed_left) == XXEMUL_STATUS_OK &&
                    xxemul_dotnet_vm_unbox(vm, (uint32_t)a[1].bits, &boxed_right) == XXEMUL_STATUS_OK &&
                    !strcmp(xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), xxemul_dotnet_vm_object_type(vm, (uint32_t)a[1].bits))) {
                    if (boxed_left.kind == XXEMUL_DOTNET_VALUE_F) {
                        double dx, dy;
                        memcpy(&dx, &boxed_left.bits, sizeof(dx));
                        memcpy(&dy, &boxed_right.bits, sizeof(dy));
                        equal = dx == dy || (isnan(dx) && isnan(dy));
                    } else if (boxed_left.kind == XXEMUL_DOTNET_VALUE_I4 || boxed_left.kind == XXEMUL_DOTNET_VALUE_I8 || boxed_left.kind == XXEMUL_DOTNET_VALUE_NATIVE)
                        equal = boxed_left.bits == boxed_right.bits;
                    else {
                        status = collection_struct_equal(vm, xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), a[0], a[1], &equal);
                        if (status != XXEMUL_STATUS_OK) return status;
                    }
                } else {
                    const bcl_object *one = version_record(vm, a[0]), *two = version_record(vm, a[1]);
                    equal = one && two ? !version_compare(one, two) : culture_same(vm, a[0], a[1]);
                }
            }
        }
        *out = value(XXEMUL_DOTNET_VALUE_I4, equal != 0);
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Object && name == METHOD_GetHashCode && count == 1) {
        xxemul_dotnet_value unboxed;
        const char *type_name;
        uint32_t hash = (uint32_t)a[0].bits;
        s = get_string(vm, a[0], &n);
        if (s) {
            status = string_hash(vm, s, n, &hash);
            if (status != XXEMUL_STATUS_OK) return status;
        } else if ((type_name = xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits)) != NULL &&
                   xxemul_dotnet_vm_type_is(vm, type_name, "System.Delegate") == 1) {
            /* Equal delegates are different objects; their type is the same. */
            for (hash = 0; *type_name; ++type_name) hash = hash * 31 + (uint8_t)*type_name;
        } else if (xxemul_dotnet_vm_unbox(vm, (uint32_t)a[0].bits, &unboxed) == XXEMUL_STATUS_OK) {
            uint8_t primitive = xxemul_dotnet_primitive_type(xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits));
            int handled;
            status = bcl_clock_hash(vm, xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), a[0], &hash, &handled);
            if (status != XXEMUL_STATUS_OK) return status;
            if (handled) {}
            else if (primitive) hash = primitive_hash(primitive, unboxed.bits);
            else if (!strcmp(xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), "System.Guid")) {
                status = guid_hash(vm, a[0], &hash);
                if (status != XXEMUL_STATUS_OK) return status;
            }
            else if (unboxed.kind == XXEMUL_DOTNET_VALUE_F) {
                double f;
                memcpy(&f, &unboxed.bits, sizeof(f));
                if (!f) unboxed.bits = 0;
                else if (isnan(f)) unboxed.bits = UINT64_C(0x7ff8000000000000);
                hash = (uint32_t)unboxed.bits ^ (uint32_t)(unboxed.bits >> 32);
            } else if (unboxed.kind != XXEMUL_DOTNET_VALUE_I4 && unboxed.kind != XXEMUL_DOTNET_VALUE_I8 && unboxed.kind != XXEMUL_DOTNET_VALUE_NATIVE) {
                status = collection_struct_hash(vm, xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), a[0], &hash);
                if (status != XXEMUL_STATUS_OK) return status;
            } else hash = (uint32_t)unboxed.bits ^ (uint32_t)(unboxed.bits >> 32);
        } else if (version_record(vm, a[0])) hash = version_hash(version_record(vm, a[0]));
        *out = value(XXEMUL_DOTNET_VALUE_I4, hash);
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Enum && name == METHOD_ToString && count >= 1 && count <= 3) {
        const xxemul_dotnet_class *type = xxemul_dotnet_vm_enum_type(vm, (uint32_t)a[0].bits);
        const char *format = NULL;
        size_t format_size = 0;
        xxemul_dotnet_value underlying;
        char *text;
        if (!type || xxemul_dotnet_vm_unbox(vm, (uint32_t)a[0].bits, &underlying) != XXEMUL_STATUS_OK) goto unsupported;
        if (count > 1 && !strncmp(m->signature, "(System.String", sizeof("(System.String") - 1)) format = get_string(vm, a[1], &format_size);
        status = enum_string(h, vm, type, underlying.bits, format, format_size, &text, &n);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, n, out);
        host_free(h, text, n + 1);
        return status;
    }
    if ((t == TYPE_System_Object || t == TYPE_System_ValueType || t == TYPE_System_Type || t == TYPE_System_Version ||
         t == TYPE_System_Exception) && name == METHOD_ToString && count == 1) {
        char *text;
        status = stringify_core(h, vm, a[0], 0, &text, &n);
        if (status != XXEMUL_STATUS_OK) return status;
        status = text_result(vm, text, n, out);
        host_free(h, text, n + 1);
        return status;
    }
    if (t == TYPE_System_Exception) {
        if ((m->name[0] == 's' || m->name[0] == 'g') && m->name[3] == '_' && count <= 2 &&
            (!strcmp(m->name + 4, "HResult") || !strcmp(m->name + 4, "HelpLink") || !strcmp(m->name + 4, "Source"))) {
            const char which = m->name[4] == 'S' ? 'S' : m->name[5] == 'R' ? 'R' : 'L';
            uint32_t *kept = xxemul_dotnet_vm_exception_value(vm, (uint32_t)a[0].bits, which);
            if (!kept) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            if (count == 2) {
                *kept = (uint32_t)a[1].bits;
                return XXEMUL_STATUS_OK;
            }
            if (which == 'R') {
                uint32_t result = *kept;
                if (!result) {
                    result = UINT32_C(0x80131500);
                    (void)exception_known(xxemul_dotnet_vm_object_type(vm, (uint32_t)a[0].bits), &result);
                }
                *out = value(XXEMUL_DOTNET_VALUE_I4, result);
                return XXEMUL_STATUS_OK;
            }
            if (*kept || which == 'L') {
                *out = object_value(*kept);
                return XXEMUL_STATUS_OK;
            }
        }
        if (name == METHOD__ctor && (count == 1 || count == 2 || count == 3)) {
            xxemul_dotnet_vm_set_exception(vm, (uint32_t)a[0].bits, count >= 2 ? (uint32_t)a[1].bits : 0,
                                            count == 3 ? (uint32_t)a[2].bits : 0);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_get_Message && count == 1) {
            uint32_t message = xxemul_dotnet_vm_exception_message(vm, (uint32_t)a[0].bits);
            char buffer[512];
            if (message) {
                *out = object_value(message);
                return XXEMUL_STATUS_OK;
            }
            s = exception_message(vm, (uint32_t)a[0].bits, buffer, sizeof(buffer));
            return text_result(vm, s, strlen(s), out);
        }
        /* The assembly and the method that raised the exception. */
        if (count == 1 && (!strcmp(m->name, "get_Source") || !strcmp(m->name, "get_TargetSite"))) {
            uint32_t library;
            const xxemul_dotnet_method *raised = xxemul_dotnet_vm_exception_frame(vm, (uint32_t)a[0].bits, 0, &library);
            const xxemul_dotnet_program *program = xxemul_dotnet_vm_get_program(vm);
            *out = object_value(0);
            if (!raised) return XXEMUL_STATUS_OK;
            if (m->name[4] == 'S') {
                const char *assembly = raised->info.is_defined ? xxemul_dotnet_assembly_name(program) : raised->info.assembly_name;
                return text_result(vm, assembly, strcspn(assembly, ","), out);
            }
            if (!raised->info.is_defined)
                return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "Exception.TargetSite of a library method is unsupported");
            return reflection_method_object(h, vm, raised->info.type_name, raised->info.type_name, (size_t)(raised - program->methods), NULL, out);
        }
        if (name == METHOD_get_InnerException && count == 1) {
            *out = object_value(xxemul_dotnet_vm_exception_inner(vm, (uint32_t)a[0].bits));
            return XXEMUL_STATUS_OK;
        }
    }
    if (t == TYPE_System_Type && count == 1) {
        if (name == METHOD_GetTypeFromHandle && a[0].kind == XXEMUL_DOTNET_VALUE_NATIVE) {
            s = xxemul_dotnet_vm_type_name(vm, (uint32_t)a[0].bits);
            if (!s) return XXEMUL_STATUS_INVALID_IMAGE;
            return bcl_type_object(h, vm, s, out);
        }
        if (name == METHOD_get_FullName && o && o->kind == BCL_TYPE) {
            if (strchr(o->name, '<') && xxemul_dotnet_vm_closed_type(vm, o->name)) return reflection_type_name_text(h, vm, o->name, 0, out);
            return text_result(vm, o->name, strlen(o->name), out);
        }
    }
    if (name == METHOD_get_NewLine && ((t == TYPE_System_Environment && !count) ||
        (t == TYPE_System_IO_TextWriter && count == 1 && o && o->kind == BCL_WRITER)))
        return text_result(vm, console_newline, sizeof(console_newline) - 1, out);
    if (t == TYPE_System_Math && count >= 1 && a[0].kind == XXEMUL_DOTNET_VALUE_F) {
        double number, r = 0;
        int done = 1;
        uint64_t packed;
        memcpy(&number, &a[0].bits, sizeof(number));
        if (name == METHOD_Round && count == 1) r = rint(number); /* MidpointRounding.ToEven */
        else if (name == METHOD_Floor && count == 1) r = floor(number);
        else if (name == METHOD_Ceiling && count == 1) {
            unsigned width = program->managed_pointer_size ? program->managed_pointer_size : program->pointer_size;
            r = width == 8 && number > -1.0 && number < 0.0 ? 0.0 : ceil(number);
        } else if (name == METHOD_Sqrt && count == 1) r = sqrt(number);
        else if (name == METHOD_Abs && count == 1) r = fabs(number);
        else if (name == METHOD_Truncate && count == 1) r = trunc(number);
        else if (name == METHOD_Pow && count == 2 && a[1].kind == XXEMUL_DOTNET_VALUE_F) {
            double exponent;
            memcpy(&exponent, &a[1].bits, sizeof(exponent));
            r = math_pow(number, exponent);
        } else done = 0;
        if (done) {
            memcpy(&packed, &r, sizeof(packed));
            *out = value(XXEMUL_DOTNET_VALUE_F, packed);
            return XXEMUL_STATUS_OK;
        }
    }
    if (t == TYPE_System_Text_UTF8Encoding && name == METHOD__ctor && (count == 1 || count == 2 || count == 3)) {
        o = attach(h, vm, (uint32_t)a[0].bits, BCL_ENCODING);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        o->channel = count > 1 ? (unsigned)!!a[1].bits : 0;
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Text_Encoding && name == METHOD_get_UTF8 && count == 0) {
        for (o = h->objects; o; o = o->next)
            if (o->vm == vm && o->kind == BCL_ENCODING && o->index == 1 && o->codec == ENCODING_UTF8) {
                *out = object_value(o->reference);
                return XXEMUL_STATUS_OK;
            }
        status = new_host_object(h, vm, "System.Text.UTF8Encoding", BCL_ENCODING, &o);
        if (status == XXEMUL_STATUS_OK) {
            o->index = 1;
            *out = object_value(o->reference);
        }
        return status;
    }
    if (t == TYPE_System_Console) {
        if (name == METHOD_set_OutputEncoding && count == 1) {
            o = lookup(h, vm, (uint32_t)a[0].bits);
            return o && o->kind == BCL_ENCODING ? XXEMUL_STATUS_OK : XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        }
        if ((name == METHOD_get_Error || name == METHOD_get_Out) && count == 0) {
            unsigned channel = name == METHOD_get_Error ? 2 : 1;
            for (o = h->objects; o; o = o->next)
                if (o->vm == vm && o->kind == BCL_WRITER && o->channel == channel) {
                    *out = object_value(o->reference);
                    return XXEMUL_STATUS_OK;
                }
            status = new_host_object(h, vm, "System.IO.TextWriter", BCL_WRITER, &o);
            if (status == XXEMUL_STATUS_OK) {
                o->channel = channel;
                *out = object_value(o->reference);
            }
            return status;
        }
    }
    if ((t == TYPE_System_Console || t == TYPE_System_IO_TextWriter) && (name == METHOD_Write || name == METHOD_WriteLine)) {
        unsigned channel = 1;
        size_t begin = 0;
        char *text = NULL;
        if (t == TYPE_System_IO_TextWriter) {
            if (!o || o->kind != BCL_WRITER) goto unsupported;
            channel = o->channel;
            begin = 1;
        }
        if (count > begin + 1) {
            xxemul_dotnet_value formatted;
            const char *signature = m->signature;
            xxemul_dotnet_value absent[3] = {a[begin]};
            /* Console, unlike TextWriter, takes a null array as two null values. */
            if (t == TYPE_System_Console && count == 2 && !a[1].bits && a[1].kind == XXEMUL_DOTNET_VALUE_OBJECT &&
                strstr(signature, "System.Object[])")) {
                absent[1] = absent[2] = object_value(0);
                status = composite_format(h, vm, "(System.String,System.Object,System.Object)System.Void", absent, 3, &formatted);
            } else status = composite_format(h, vm, signature, a + begin, count - begin, &formatted);
            if (status != XXEMUL_STATUS_OK) return status;
            s = get_string(vm, formatted, &n);
            if (!s) return XXEMUL_STATUS_DECODE_ERROR;
            status = emit(h, channel, s, n);
            if (status != XXEMUL_STATUS_OK) return status;
        } else if (count > begin) {
            if (!strcmp(m->signature, "(System.Boolean)System.Void")) {
                s = a[begin].bits ? "True" : "False";
                n = strlen(s);
                text = host_string(h, s, n);
                status = text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
            } else if (!strcmp(m->signature, "(System.Char)System.Void")) {
                uint16_t unit = (uint16_t)a[begin].bits;
                xxemul_dotnet_value character;
                status = units_to_text(h, vm, &unit, 1, &character);
                if (status == XXEMUL_STATUS_OK) status = stringify(h, vm, character, &text, &n);
            } else if (!strcmp(m->signature, "(System.UInt32)System.Void") || !strcmp(m->signature, "(System.UInt64)System.Void")) {
                char number[32];
                uint64_t bits = !strcmp(m->signature, "(System.UInt32)System.Void") ? (uint32_t)a[begin].bits : a[begin].bits;
                snprintf(number, sizeof(number), "%" PRIu64, bits);
                n = strlen(number);
                text = host_string(h, number, n);
                status = text ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
            } else if (!strcmp(m->signature, "(System.Single)System.Void") || !strcmp(m->signature, "(System.Double)System.Void")) {
                uint8_t primitive = !strcmp(m->signature, "(System.Single)System.Void") ? 12 : 13;
                status = primitive_string(h, vm, primitive, a[begin], NULL, NULL, 0, &text, &n);
            } else status = stringify(h, vm, a[begin], &text, &n);
            if (status != XXEMUL_STATUS_OK) return status;
            status = emit(h, channel, text, n);
            host_free(h, text, n + 1);
            if (status != XXEMUL_STATUS_OK) return status;
        }
        if (name == METHOD_WriteLine) return emit(h, channel, console_newline, sizeof(console_newline) - 1);
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_Reflection_Assembly) {
        bcl_module *module = module_for(h, program);
        if ((name == METHOD_GetExecutingAssembly || name == METHOD_GetCallingAssembly) && count == 0) return assembly_object(h, vm, module, out);
        if (name == METHOD_GetEntryAssembly && count == 0) return assembly_object(h, vm, h->entry_module, out);
        if (name == METHOD_Load && count == 1) {
            uint8_t *bytes;
            size_t size;
            xxemul_dotnet_program *loaded;
            bcl_module *new_module;
            status = byte_array(h, vm, a[0], &bytes, &size);
            if (status != XXEMUL_STATUS_OK) return status;
            loaded = xxemul_dotnet_create(bytes, size, &status);
            host_free(h, bytes, size);
            if (!loaded) return status == XXEMUL_STATUS_INVALID_IMAGE ? xxemul_dotnet_vm_raise_type(vm, "System.BadImageFormatException") : status;
            {
                xxemul_dotnet_program *linked = xxemul_dotnet_with_library(loaded, h->pinvoke_callback != NULL, &status);
                if (status != XXEMUL_STATUS_OK || linked) xxemul_dotnet_destroy(loaded);
                if (status != XXEMUL_STATUS_OK) return status;
                if (linked) loaded = linked;
            }
            new_module = register_module(h, loaded, 1, "");
            if (!new_module) {
                xxemul_dotnet_destroy(loaded);
                return XXEMUL_STATUS_LIMIT_REACHED;
            }
            return assembly_object(h, vm, new_module, out);
        }
        if (!o || o->kind != BCL_ASSEMBLY) goto unsupported;
        if (name == METHOD_get_Location && count == 1) return text_result(vm, o->module->location, strlen(o->module->location), out);
        if (name == METHOD_GetManifestResourceStream && count == 2) {
            const xxemul_dotnet_resource_info *resource;
            s = get_string(vm, a[1], &n);
            if (!s || memchr(s, 0, n)) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            resource = xxemul_dotnet_resource_find(o->module->program, s);
            if (!resource || resource->implementation) {
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            status = new_host_object(h, vm, "System.IO.UnmanagedMemoryStream", BCL_STREAM, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            if ((status = buffer_reserve(h, o, resource->size)) != XXEMUL_STATUS_OK) return status;
            if (resource->size) memcpy(o->bytes, resource->data, resource->size);
            o->length = resource->size;
            o->channel = 2;
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_get_EntryPoint && count == 1) {
            size_t entry = xxemul_dotnet_entry_point(o->module->program);
            bcl_module *owner = o->module;
            if (entry == SIZE_MAX) {
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            status = new_host_object(h, vm, "System.Reflection.MethodInfo", BCL_METHOD, &o);
            if (status == XXEMUL_STATUS_OK) {
                o->module = owner;
                o->index = entry;
                if (owner->program == program)
                    o->reflected_type = o->declaring_type = xxemul_dotnet_type_name(program, program->methods[entry].owner_token);
                *out = object_value(o->reference);
            }
            return status;
        }
    }
    if ((t == TYPE_System_Reflection_MethodBase || t == TYPE_System_Reflection_MethodInfo) && o && o->kind == BCL_METHOD) {
        if (name == METHOD_GetParameters && count == 1) return reflection_get_parameters(h, vm, o, out);
        if (name == METHOD_Invoke && count == 3 && o->module && o->module->program == program)
            return reflection_invoke_record(h, vm, o, a[1], a[2], out);
        if (name == METHOD_Invoke) return reflected_invoke(h, vm, o, a, count, out);
    }
    if (t == TYPE_System_Resources_ResourceManager) {
        if (name == METHOD__ctor && count == 3) {
            bcl_object *assembly = lookup(h, vm, (uint32_t)a[2].bits);
            s = get_string(vm, a[1], &n);
            if (!s || memchr(s, 0, n) || !assembly || assembly->kind != BCL_ASSEMBLY) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            o = attach(h, vm, (uint32_t)a[0].bits, BCL_RESOURCE_MANAGER);
            if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
            o->module = assembly->module;
            o->name = host_string(h, s, n);
            return o->name ? XXEMUL_STATUS_OK : XXEMUL_STATUS_LIMIT_REACHED;
        }
        if (name == METHOD_GetObject && count == 2 && o && o->kind == BCL_RESOURCE_MANAGER) {
            const xxemul_dotnet_resource_info *resource;
            xx_dotnet_resources view;
            xx_dotnet_resource_entry entry;
            const char *error = NULL;
            char *container;
            s = get_string(vm, a[1], &n);
            if (!s) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
            i = strlen(o->name);
            container = host_alloc(h, i + 11);
            if (!container) return XXEMUL_STATUS_LIMIT_REACHED;
            memcpy(container, o->name, i);
            memcpy(container + i, ".resources", 11);
            resource = xxemul_dotnet_resource_find(o->module->program, container);
            host_free(h, container, i + 11);
            if (!resource || resource->implementation) return xxemul_dotnet_vm_raise_type(vm, "System.Resources.MissingManifestResourceException");
            if (!xx_dotnet_resources_open(resource->data, resource->size, &view, &error)) return xxemul_dotnet_vm_raise_type(vm, "System.IO.InvalidDataException");
            if (!xx_dotnet_resources_find(&view, (const uint8_t *)s, n, &entry, &error)) {
                if (error) return xxemul_dotnet_vm_raise_type(vm, "System.IO.InvalidDataException");
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            if (entry.type == 0) {
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            if (entry.type == 32) return bytes_result(vm, entry.data, entry.size, out);
            if (entry.type == 1) return text_result(vm, (const char *)entry.data, entry.size, out);
            if (entry.type == 33) {
                status = new_host_object(h, vm, "System.IO.UnmanagedMemoryStream", BCL_STREAM, &o);
                if (status != XXEMUL_STATUS_OK) return status;
                if ((status = buffer_reserve(h, o, entry.size)) != XXEMUL_STATUS_OK) return status;
                if (entry.size) memcpy(o->bytes, entry.data, entry.size);
                o->length = entry.size;
                o->channel = 2;
                *out = object_value(o->reference);
                return XXEMUL_STATUS_OK;
            }
            if (entry.type >= 2 && entry.type <= 13) {
                static const char *const names[] = {"System.Boolean", "System.Char",   "System.Byte",  "System.SByte",  "System.Int16",  "System.UInt16",
                                                    "System.Int32",   "System.UInt32", "System.Int64", "System.UInt64", "System.Single", "System.Double"};
                uint64_t bits = 0;
                uint32_t reference;
                xxemul_dotnet_value primitive;
                for (i = 0; i < entry.size; ++i) bits |= (uint64_t)entry.data[i] << (i * 8);
                primitive = value(entry.type >= 10 && entry.type <= 11 ? XXEMUL_DOTNET_VALUE_I8 : XXEMUL_DOTNET_VALUE_I4, bits);
                if (entry.type == 5) primitive.bits = (uint32_t)(int32_t)(int8_t)bits;
                if (entry.type == 6) primitive.bits = (uint32_t)(int32_t)(int16_t)bits;
                if (entry.type == 12) {
                    uint32_t raw = (uint32_t)bits;
                    float f;
                    double d;
                    memcpy(&f, &raw, 4);
                    d = f;
                    memcpy(&bits, &d, 8);
                    primitive = value(XXEMUL_DOTNET_VALUE_F, bits);
                }
                if (entry.type == 13) primitive = value(XXEMUL_DOTNET_VALUE_F, bits);
                status = xxemul_dotnet_vm_box(vm, names[entry.type - 2], primitive, &reference);
                if (status == XXEMUL_STATUS_OK) *out = object_value(reference);
                return status;
            }
            return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "ResourceManager value type %u unsupported", entry.type);
        }
    }
    if (t == TYPE_System_IO_MemoryStream && name == METHOD__ctor && (count == 1 || count == 2)) {
        uint8_t *bytes = NULL;
        size_t size = 0;
        o = attach(h, vm, (uint32_t)a[0].bits, BCL_STREAM);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        if (count == 2) {
            status = byte_array(h, vm, a[1], &bytes, &size);
            if (status != XXEMUL_STATUS_OK) return status;
            reset_stream(h, o); /* a repeated .ctor must not leak the old buffer */
            o->bytes = bytes;
            o->length = size;
            o->capacity = size ? size : 1;
            o->source = (uint32_t)a[1].bits;
            o->insensitive = 1;
        } else reset_stream(h, o);
        return XXEMUL_STATUS_OK;
    }
    if ((t == TYPE_System_IO_Compression_DeflateStream || t == TYPE_System_IO_Compression_GZipStream ||
         t == TYPE_ICSharpCode_SharpZipLib_Zip_Compression_Streams_InflaterInputStream) &&
        name == METHOD__ctor) {
        bcl_object *source;
        if (count < 2 || count > 4 || !(source = lookup(h, vm, (uint32_t)a[1].bits)) || source->kind != BCL_STREAM) goto unsupported;
        if (t != TYPE_ICSharpCode_SharpZipLib_Zip_Compression_Streams_InflaterInputStream) {
            if (count < 3 || a[2].bits > 1) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
            if (a[2].bits && t != TYPE_System_IO_Compression_DeflateStream) goto unsupported;
            if (a[2].bits && (source->codec || source->closed || source->channel == 2))
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        }
        o = attach(h, vm, (uint32_t)a[0].bits, BCL_STREAM);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        if (stream_source_cycle(h, vm, o, source)) /* self or a chain back to this stream */
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        reset_stream(h, o);
        o->source = (uint32_t)a[1].bits;
        o->codec = t == TYPE_System_IO_Compression_DeflateStream ? (a[2].bits ? BCL_DEFLATE_WRITE : 2) :
                   t == TYPE_System_IO_Compression_GZipStream ? 3 : 1;
        o->channel = count == 4 && a[3].bits ? 1 : 0;
        if (o->codec == 1) ++h->statistics.sharpzip_streams;
        return XXEMUL_STATUS_OK;
    }
    if (o && o->kind == BCL_STREAM &&
        (t == TYPE_System_IO_Stream || t == TYPE_System_IO_MemoryStream || t == TYPE_System_IO_FileStream || t == TYPE_System_IO_UnmanagedMemoryStream ||
         t == TYPE_System_IO_Compression_DeflateStream || t == TYPE_System_IO_Compression_GZipStream ||
         t == TYPE_ICSharpCode_SharpZipLib_Zip_Compression_Streams_InflaterInputStream)) {
        if ((name == METHOD_Close || name == METHOD_Dispose) && (count == 1 || count == 2)) {
            return close_stream(h, vm, o);
        }
        if (name == METHOD_ToArray && count == 1 && !o->codec && t == TYPE_System_IO_MemoryStream) {
            if ((status = sync_array_stream(vm, o)) != XXEMUL_STATUS_OK) return status;
            return bytes_result(vm, o->bytes, o->length, out);
        }
        if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        if (name == METHOD_set_Position && count == 2 && !o->codec) {
            if (a[1].bits > h->config.max_image_bytes) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            o->position = (size_t)a[1].bits;
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_ReadByte || name == METHOD_CopyTo) {
            if ((status = sync_array_stream(vm, o)) != XXEMUL_STATUS_OK) return status;
            if ((status = stream_decode(h, vm, o)) != XXEMUL_STATUS_OK) return status;
            if (name == METHOD_ReadByte) {
                *out = value(XXEMUL_DOTNET_VALUE_I4, o->position < o->length ? o->bytes[o->position++] : UINT32_MAX);
            } else {
                bcl_object *destination = lookup(h, vm, (uint32_t)a[1].bits);
                size_t bytes = o->position < o->length ? o->length - o->position : 0;
                if (!a[1].bits) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
                if (!destination || destination->kind != BCL_STREAM || destination == o || destination->insensitive) goto unsupported;
                if (destination->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
                if ((destination->codec && destination->codec != BCL_DEFLATE_WRITE) || destination->channel == 2)
                    return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
                if (destination->position > h->config.max_image_bytes || bytes > h->config.max_image_bytes - destination->position)
                    return XXEMUL_STATUS_LIMIT_REACHED;
                if ((status = buffer_reserve(h, destination, destination->position + bytes)) != XXEMUL_STATUS_OK) return status;
                if (bytes) memcpy(destination->bytes + destination->position, o->bytes + o->position, bytes);
                destination->position += bytes;
                if (destination->length < destination->position) destination->length = destination->position;
                o->position += bytes;
                ++h->statistics.stream_writes;
            }
            ++h->statistics.stream_reads;
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_WriteByte && count == 2) {
            if ((o->codec && o->codec != BCL_DEFLATE_WRITE) || o->channel == 2 || (o->insensitive && o->position >= o->length))
                return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
            if (o->position >= h->config.max_image_bytes) return XXEMUL_STATUS_LIMIT_REACHED;
            if ((status = buffer_reserve(h, o, o->position + 1)) != XXEMUL_STATUS_OK) return status;
            if (o->insensitive && (status = xxemul_dotnet_vm_array_set(vm, o->source, o->position, a[1])) != XXEMUL_STATUS_OK)
                return status;
            o->bytes[o->position++] = (uint8_t)a[1].bits;
            if (o->length < o->position) o->length = o->position;
            ++h->statistics.stream_writes;
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_Read && count == 4) {
            size_t array_length, read;
            xxemul_dotnet_value item;
            if (!integer(a[2], &x) || !integer(a[3], &y) || x < 0 || y < 0 || xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &array_length) != XXEMUL_STATUS_OK ||
                (uint64_t)x > array_length || (uint64_t)y > array_length - (size_t)x)
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            if (!y) {
                ++h->statistics.stream_reads;
                *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
                return XXEMUL_STATUS_OK;
            }
            if ((status = sync_array_stream(vm, o)) != XXEMUL_STATUS_OK) return status;
            if ((status = stream_decode(h, vm, o)) != XXEMUL_STATUS_OK) return status;
            read = o->position < o->length ? o->length - o->position : 0;
            if (read > (size_t)y) read = (size_t)y;
            for (i = 0; i < read; ++i) {
                item = value(XXEMUL_DOTNET_VALUE_I4, o->bytes[o->position + i]);
                if ((status = xxemul_dotnet_vm_array_set(vm, (uint32_t)a[1].bits, (size_t)x + i, item)) != XXEMUL_STATUS_OK) return status;
            }
            o->position += read;
            ++h->statistics.stream_reads;
            *out = value(XXEMUL_DOTNET_VALUE_I4, read);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_Write && count == 4) {
            size_t array_length;
            xxemul_dotnet_value item;
            if ((o->codec && o->codec != BCL_DEFLATE_WRITE) || o->channel == 2) return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
            if (!integer(a[2], &x) || !integer(a[3], &y) || x < 0 || y < 0 || xxemul_dotnet_vm_array_length(vm, (uint32_t)a[1].bits, &array_length) != XXEMUL_STATUS_OK ||
                (uint64_t)x > array_length || (uint64_t)y > array_length - (size_t)x || o->position > h->config.max_image_bytes ||
                (uint64_t)y > h->config.max_image_bytes - o->position)
                return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentOutOfRangeException");
            if (o->insensitive && o->position + (size_t)y > o->length) return xxemul_dotnet_vm_raise_type(vm, "System.NotSupportedException");
            if ((status = buffer_reserve(h, o, o->position + (size_t)y)) != XXEMUL_STATUS_OK) return status;
            for (i = 0; i < (size_t)y; ++i) {
                if ((status = xxemul_dotnet_vm_array_get(vm, (uint32_t)a[1].bits, (size_t)x + i, &item)) != XXEMUL_STATUS_OK) return status;
                if (item.kind != XXEMUL_DOTNET_VALUE_I4 || item.bits > 255) return XXEMUL_STATUS_DECODE_ERROR;
                o->bytes[o->position + i] = (uint8_t)item.bits;
                if (o->insensitive && (status = xxemul_dotnet_vm_array_set(vm, o->source, o->position + i, item)) != XXEMUL_STATUS_OK) return status;
            }
            o->position += (size_t)y;
            if (o->length < o->position) o->length = o->position;
            ++h->statistics.stream_writes;
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_Flush && count == 1) return XXEMUL_STATUS_OK;
        if (name == METHOD_Seek && count == 3) {
            int64_t target;
            if (o->codec || !integer(a[1], &x) || !integer(a[2], &y) || y < 0 || y > 2) goto unsupported;
            target = y == 0 ? 0 : y == 1 ? (int64_t)o->position : (int64_t)o->length;
            if ((x > 0 && target > INT64_MAX - x) || (x < 0 && target < INT64_MIN - x)) return xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
            target += x;
            if (target < 0 || (uint64_t)target > h->config.max_image_bytes) return xxemul_dotnet_vm_raise_type(vm, "System.IO.IOException");
            o->position = (size_t)target;
            *out = value(XXEMUL_DOTNET_VALUE_I8, (uint64_t)target);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_get_Length && count == 1 && !o->codec) {
            *out = value(XXEMUL_DOTNET_VALUE_I8, o->length);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_get_Position && count == 1 && !o->codec) {
            *out = value(XXEMUL_DOTNET_VALUE_I8, o->position);
            return XXEMUL_STATUS_OK;
        }
    }
    if (t == TYPE_System_Security_Cryptography_SHA256 && name == METHOD_Create && count == 0) {
        status = new_host_object(h, vm, "System.Security.Cryptography.SHA256", BCL_HASH, &o);
        if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
        return status;
    }
    if (t == TYPE_System_Security_Cryptography_HashAlgorithm && name == METHOD_ComputeHash && count == 2 && o && o->kind == BCL_HASH) {
        bcl_object *stream = lookup(h, vm, (uint32_t)a[1].bits);
        uint8_t digest[32];
        if (o->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ObjectDisposedException");
        if (!strcmp(m->signature, "(System.Byte[])System.Byte[]")) {
            uint8_t *bytes;
            size_t length;
            status = byte_array(h, vm, a[1], &bytes, &length);
            if (status != XXEMUL_STATUS_OK) return status;
            int okay = xx_sha256_memory(bytes, length, digest);
            host_free(h, bytes, length);
            if (!okay) return XXEMUL_STATUS_INVALID_ARGUMENT;
            ++h->statistics.sha256_operations;
            return bytes_result(vm, digest, sizeof(digest), out);
        }
        if (!stream || stream->kind != BCL_STREAM || stream->closed) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        if ((status = sync_array_stream(vm, stream)) != XXEMUL_STATUS_OK) return status;
        if ((status = stream_decode(h, vm, stream)) != XXEMUL_STATUS_OK) return status;
        if (stream->position > stream->length) return XXEMUL_STATUS_DECODE_ERROR;
        if (!xx_sha256_memory(stream->length > stream->position ? stream->bytes + stream->position : (const uint8_t *)"", stream->length - stream->position, digest))
            return XXEMUL_STATUS_INVALID_ARGUMENT;
        stream->position = stream->length;
        ++h->statistics.sha256_operations;
        return bytes_result(vm, digest, sizeof(digest), out);
    }
    if ((t == TYPE_System_IDisposable || t == TYPE_System_Security_Cryptography_HashAlgorithm || t == TYPE_System_Security_Cryptography_SHA256) &&
        name == METHOD_Dispose && count == 1) {
        if (o && o->kind == BCL_STREAM) {
            return close_stream(h, vm, o);
        }
        if (o && o->kind == BCL_HASH) {
            o->closed = 1;
            return XXEMUL_STATUS_OK;
        }
        if (o && o->kind == BCL_ENUMERATOR) {
            o->closed = 1;
            return XXEMUL_STATUS_OK;
        }
        goto unsupported;
    }
    if (t == TYPE_System_BitConverter) return bcl_bit_converter(h, vm, m, a, count, out);

    if (t == TYPE_System_Int32 && name == METHOD_Parse && count == 1) {
        s = get_string(vm, a[0], &n);
        return parse_int32(vm, s, n, out);
    }
    if (t == TYPE_System_AppDomain && name == METHOD_get_CurrentDomain && count == 0) {
        for (o = h->objects; o; o = o->next)
            if (o->vm == vm && o->kind == BCL_DOMAIN) {
                *out = object_value(o->reference);
                return XXEMUL_STATUS_OK;
            }
        status = new_host_object(h, vm, "System.AppDomain", BCL_DOMAIN, &o);
        if (status == XXEMUL_STATUS_OK) *out = object_value(o->reference);
        return status;
    }
    if (t == TYPE_System_ResolveEventHandler && name == METHOD__ctor && count == 3) {
        if (a[2].kind != XXEMUL_DOTNET_VALUE_NATIVE || a[2].bits > UINT32_MAX || xxemul_dotnet_resolve_token(program, (uint32_t)a[2].bits) == SIZE_MAX)
            return XXEMUL_STATUS_DECODE_ERROR;
        o = attach(h, vm, (uint32_t)a[0].bits, BCL_DELEGATE);
        if (!o) return XXEMUL_STATUS_LIMIT_REACHED;
        o->module = module_for(h, program);
        o->target = a[1];
        o->method_token = (uint32_t)a[2].bits;
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_AppDomain && name == METHOD_add_AssemblyResolve && count == 2 && o && o->kind == BCL_DOMAIN) {
        bcl_object *handler = lookup(h, vm, (uint32_t)a[1].bits);
        if (!handler || handler->kind != BCL_DELEGATE) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        h->resolver = handler;
        return XXEMUL_STATUS_OK;
    }
    if (t == TYPE_System_IO_Path && count == 1) {
        s = get_string(vm, a[0], &n);
        if (!s) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        if (name == METHOD_GetDirectoryName) {
            size_t end = n;
            while (end && s[end - 1] != '/' && s[end - 1] != '\\') --end;
            if (!end) {
                *out = object_value(0);
                return XXEMUL_STATUS_OK;
            }
            if (end > 1) --end;
            return text_result(vm, s, end, out);
        }
        if (name == METHOD_GetFileName || name == METHOD_GetFileNameWithoutExtension) {
            size_t start = n, end = n;
            while (start && s[start - 1] != '/' && s[start - 1] != '\\') --start;
            if (name == METHOD_GetFileNameWithoutExtension) {
                for (i = n; i > start; --i)
                    if (s[i - 1] == '.') {
                        end = i - 1;
                        break;
                    }
            }
            return text_result(vm, s + start, end - start, out);
        }
    }
    if (t == TYPE_System_IO_Directory && name == METHOD_GetFiles && count == 2) {
        size_t pattern_size;
        const char *pattern = get_string(vm, a[1], &pattern_size);
        uint32_t array;
        s = get_string(vm, a[0], &n);
        if (!s || !pattern) return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentException");
        {
            bcl_module *member;
            size_t matches = 0, at = 0, base = strlen(h->entry_path);
            while (base && h->entry_path[base - 1] != '/' && h->entry_path[base - 1] != '\\') --base;
            if (base > 1) --base;
            if (n != base || memcmp(s, h->entry_path, base)) return xxemul_dotnet_vm_raise_type(vm, "System.IO.DirectoryNotFoundException");
            for (member = h->modules; member; member = member->next) {
                size_t length = strlen(member->location), start = length;
                while (start && member->location[start - 1] != '/' && member->location[start - 1] != '\\') --start;
                if (length && start && start - 1 == n && !memcmp(member->location, s, n) && glob_match(pattern, pattern_size, member->location + start, length - start))
                    ++matches;
            }
            status = xxemul_dotnet_vm_new_array(vm, "System.String", matches, &array);
            if (status != XXEMUL_STATUS_OK) return status;
            for (member = h->modules; member; member = member->next) {
                size_t length = strlen(member->location), start = length;
                xxemul_dotnet_value text;
                while (start && member->location[start - 1] != '/' && member->location[start - 1] != '\\') --start;
                if (length && start && start - 1 == n && !memcmp(member->location, s, n) && glob_match(pattern, pattern_size, member->location + start, length - start)) {
                    if ((status = text_result(vm, member->location, length, &text)) != XXEMUL_STATUS_OK ||
                        (status = xxemul_dotnet_vm_array_set(vm, array, at++, text)) != XXEMUL_STATUS_OK)
                        return status;
                }
            }
            *out = object_value(array);
            return XXEMUL_STATUS_OK;
        }
    }
    if (t == TYPE_System_IO_File && count == 1) {
        bcl_module *member;
        s = get_string(vm, a[0], &n);
        if (!s) {
            if (name == METHOD_Exists) {
                *out = value(XXEMUL_DOTNET_VALUE_I4, 0);
                return XXEMUL_STATUS_OK;
            }
            return xxemul_dotnet_vm_raise_type(vm, "System.ArgumentNullException");
        }
        for (member = h->modules; member; member = member->next)
            if (strlen(member->location) == n && !memcmp(member->location, s, n) && n) break;
        if (name == METHOD_Exists) {
            if (!member && h->files) {
                status = bcl_text_file_call(h, vm, m, a, count, out);
                if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
            }
            *out = value(XXEMUL_DOTNET_VALUE_I4, member != NULL);
            return XXEMUL_STATUS_OK;
        }
        if (name == METHOD_OpenRead) {
            const uint8_t *bytes;
            size_t length;
            if (!member) return xxemul_dotnet_vm_raise_type(vm, "System.IO.FileNotFoundException");
            bytes = xxemul_dotnet_data(member->program, &length);
            status = new_host_object(h, vm, "System.IO.FileStream", BCL_STREAM, &o);
            if (status != XXEMUL_STATUS_OK) return status;
            if ((status = buffer_reserve(h, o, length)) != XXEMUL_STATUS_OK) return status;
            memcpy(o->bytes, bytes, length);
            o->length = length;
            o->channel = 2;
            *out = object_value(o->reference);
            return XXEMUL_STATUS_OK;
        }
    }
unsupported:
    (void)y;
    (void)z;
    if (framework_assembly(m->assembly_name)) {
        int handled;
        if (!strcmp(m->type_name, "System.Text.Encoding") || !strcmp(m->type_name, "System.Text.UTF8Encoding") ||
            !strcmp(m->type_name, "System.Text.UnicodeEncoding") || !strcmp(m->type_name, "System.Text.ASCIIEncoding")) {
            status = bcl_encoding_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.BitConverter")) {
            status = bcl_bit_converter(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Convert")) {
            status = bcl_base64(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->signature, "(System.Decimal)System.Void") &&
            (!strcmp(m->name, "Write") || !strcmp(m->name, "WriteLine")) &&
            ((!strcmp(m->type_name, "System.Console") && count == 1) ||
             (!strcmp(m->type_name, "System.IO.TextWriter") && count == 2))) {
            char *text = NULL;
            size_t length = 0;
            unsigned channel = 1;
            if (count == 2) {
                o = lookup(h, vm, (uint32_t)a[0].bits);
                if (!o || o->kind != BCL_WRITER) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                channel = o->channel;
            }
            status = bcl_decimal_text(h, vm, a[count - 1], NULL, &text, &length);
            if (status == XXEMUL_STATUS_OK) status = emit(h, channel, text, length);
            if (status == XXEMUL_STATUS_OK && !strcmp(m->name, "WriteLine")) status = emit(h, channel, console_newline, sizeof(console_newline) - 1);
            if (text) host_free(h, text, length + 1);
            return status;
        }
        status = bcl_decimal_call(h, vm, m, a, count, out, &handled);
        if (handled && status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        if (!strcmp(m->type_name, "System.Threading.Monitor")) {
            status = bcl_monitor_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Guid")) {
            status = bcl_guid_call(vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strncmp(m->type_name, "System.Xml.", sizeof("System.Xml.") - 1)) {
            status = bcl_xml_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strncmp(m->type_name, "System.Text.RegularExpressions.", sizeof("System.Text.RegularExpressions.") - 1)) {
            status = bcl_regex_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Activator") || !strcmp(m->type_name, "System.Type") ||
            !strcmp(m->type_name, "System.Attribute") || !strcmp(m->type_name, "System.Reflection.FieldInfo") ||
            !strcmp(m->type_name, "System.Reflection.MethodBase") || !strcmp(m->type_name, "System.Reflection.MethodInfo") ||
            !strcmp(m->type_name, "System.Reflection.Assembly") || !strcmp(m->type_name, "System.Reflection.MemberInfo") ||
            !strcmp(m->type_name, "System.Reflection.PropertyInfo") || !strcmp(m->type_name, "System.Reflection.ConstructorInfo") ||
            !strcmp(m->type_name, "System.Reflection.ParameterInfo") || !strcmp(m->type_name, "System.Delegate")) {
            status = bcl_reflection_call(h, vm, m, a, count, out);
            if (status == XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) status = reflection_more(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strncmp(m->type_name, "System.IO.", sizeof("System.IO.") - 1) || !strcmp(m->type_name, "System.IDisposable")) {
            status = bcl_text_file_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Threading.Interlocked")) {
            status = bcl_interlocked(vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Threading.ThreadPool") || !strcmp(m->type_name, "System.Threading.ManualResetEvent") ||
            !strcmp(m->type_name, "System.Threading.AutoResetEvent") || !strcmp(m->type_name, "System.Threading.Timer") ||
            !strcmp(m->type_name, "System.Threading.SemaphoreSlim") ||
            !strcmp(m->type_name, "System.Threading.EventWaitHandle") || !strcmp(m->type_name, "System.Threading.WaitHandle") ||
            !strcmp(m->type_name, "System.IDisposable")) {
            status = bcl_thread_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Threading.Tasks.Task") || collection_type_is(m->type_name, "System.Threading.Tasks.Task`1")) {
            status = bcl_task_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Threading.Tasks.Parallel") || !strcmp(m->type_name, "System.Threading.Tasks.ParallelLoopResult") ||
            !strcmp(m->type_name, "System.Linq.ParallelEnumerable")) {
            status = bcl_parallel_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        if (!strcmp(m->type_name, "System.Runtime.CompilerServices.TaskAwaiter") ||
            !strcmp(m->type_name, "System.Runtime.CompilerServices.AsyncTaskMethodBuilder") ||
            collection_type_is(m->type_name, "System.Runtime.CompilerServices.AsyncTaskMethodBuilder`1") ||
            collection_type_is(m->type_name, "System.Runtime.CompilerServices.TaskAwaiter`1")) {
            status = bcl_async_call(h, vm, m, a, count, out);
            if (status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
        status = bcl_everyday_call(h, vm, m, a, count, out, &handled);
        if (handled && status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        if (!handled) {
            status = bcl_utility_call(h, vm, m, a, count, out, &handled);
            if (handled && status != XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION) return status;
        }
    }
    if (xxemul_dotnet_vm_has_diagnostic(vm)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "unsupported CLR/BCL service: %s", m->selector);
}

/* Only console services are available to the debugger's output adapter. */
xxemul_status xxemul_dotnet_debug_console_call(void *context, xxemul_dotnet_vm *vm, const xxemul_dotnet_method_info *method,
                                               const xxemul_dotnet_value *arguments, size_t count, xxemul_dotnet_value *result)
{
    if (method->is_defined || method->pinvoke || (method->flags & UINT32_C(0x2000))) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    int console = !method->has_this && !strcmp(method->type_name, "System.Console");
    int writer = method->has_this && !strcmp(method->type_name, "System.IO.TextWriter");
    int getter = (console && (!strcmp(method->name, "get_Out") || !strcmp(method->name, "get_Error"))) ||
                 (writer && !strcmp(method->name, "get_NewLine"));
    int write = (console || writer) && (!strcmp(method->name, "Write") || !strcmp(method->name, "WriteLine"));
    if (!getter && !write) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    return bcl_dispatch(context, vm, method, arguments, count, result);
}

xxemul_dotnet_bcl_host *xxemul_dotnet_bcl_host_create(const xxemul_dotnet_bcl_config *config, xxemul_status *status)
{
    xxemul_dotnet_bcl_host *h = calloc(1, sizeof(*h));
    if (status) *status = XXEMUL_STATUS_OUT_OF_MEMORY;
    if (!h) return NULL;
    if (config) h->config = *config;
    if (!h->config.max_instructions) h->config.max_instructions = UINT64_C(1000000);
    if (!h->config.max_heap_bytes) h->config.max_heap_bytes = 0x1000000;
    if (!h->config.max_native_bytes) h->config.max_native_bytes = 0x4000000;
    if (!h->config.max_image_bytes) h->config.max_image_bytes = 0x1000000;
    if (!h->config.max_output_bytes) h->config.max_output_bytes = 0x400000;
    if (!h->config.max_loaded_assemblies) h->config.max_loaded_assemblies = 16;
    if (h->config.max_image_bytes > 0x10000000 || h->config.max_native_bytes > SIZE_MAX / 2 || h->config.max_loaded_assemblies > 256 ||
        (h->config.flags & ~(XXEMUL_DOTNET_BCL_SHARPZIP_STREAMS | XXEMUL_DOTNET_BCL_COLLECT_STRESS)) || h->config.filesystem_root) {
        if (status) *status = h->config.filesystem_root ? XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION : XXEMUL_STATUS_INVALID_ARGUMENT;
        free(h);
        return NULL;
    }
    h->entry_path = host_string(h, h->config.logical_entry_path ? h->config.logical_entry_path : "/app/program.exe",
                                strlen(h->config.logical_entry_path ? h->config.logical_entry_path : "/app/program.exe"));
    if (!h->entry_path) {
        if (status) *status = XXEMUL_STATUS_LIMIT_REACHED;
        free(h);
        return NULL;
    }
    if (status) *status = XXEMUL_STATUS_OK;
    return h;
}
void xxemul_dotnet_bcl_host_destroy(xxemul_dotnet_bcl_host *h)
{
    bcl_object *o, *next;
    bcl_module *m, *mn;
    if (!h) return;
    for (o = h->objects; o; o = next) {
        next = o->next;
        free_object(h, o);
    }
    host_free(h, h->buckets, h->bucket_count * sizeof(*h->buckets));
    for (m = h->modules; m; m = mn) {
        mn = m->next;
        if (m->vm) xxemul_dotnet_vm_destroy(m->vm);
        if (m->owned) xxemul_dotnet_destroy((xxemul_dotnet_program *)m->program);
        host_free(h, m->location, strlen(m->location) + 1);
        host_free(h, m, sizeof(*m));
    }
    vfs_clear(h);
    free(h->clock_culture);
    free(h->library_operators);
    while (h->number_cultures) {
        struct number_culture *next = h->number_cultures->next;
        free(h->number_cultures);
        h->number_cultures = next;
    }
    host_free(h, h->entry_path, strlen(h->entry_path) + 1);
    free(h);
}
void xxemul_dotnet_bcl_process_id(xxemul_dotnet_bcl_host *host, uint32_t process_id)
{
    host->process_id = process_id;
}

void xxemul_dotnet_bcl_enable_windows_marshalling(xxemul_dotnet_bcl_host *host)
{
    host->windows_marshalling = 1;
}

/* Borrow the UTF-16 storage only for the duration of a synchronous call. */
int xxemul_dotnet_bcl_builder_buffer(xxemul_dotnet_vm *vm, uint32_t reference, uint16_t **units,
                                     size_t **length, size_t *capacity)
{
    xxemul_dotnet_bcl_host *h = xxemul_dotnet_vm_bcl_context(vm);
    bcl_object *o = h ? lookup(h, vm, reference) : NULL;
    if (!o || o->kind != BCL_UTILITY || o->channel != BCL_BUILDER || !o->bytes) return 0;
    *units = (uint16_t *)o->bytes;
    *length = &o->length;
    *capacity = o->capacity / sizeof(uint16_t);
    return 1;
}

xxemul_status xxemul_dotnet_bcl_set_pinvoke_callback(xxemul_dotnet_bcl_host *h, xxemul_dotnet_bcl_pinvoke_callback callback, void *context,
                                                     uint64_t max_native_instructions)
{
    if (!h || h->executing || h->entry_module || (!callback && (context || max_native_instructions))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    h->windows_marshalling = 0;
    h->pinvoke_callback = callback;
    h->pinvoke_context = context;
    h->max_native_instructions = callback ? (max_native_instructions ? max_native_instructions : UINT64_C(0x100000)) : 0;
    return XXEMUL_STATUS_OK;
}
static xxemul_status bcl_execute_impl(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_program *program, int argc, const char *const *argv, xxemul_dotnet_result *result)
{
    bcl_module *module;
    size_t entry, i;
    uint32_t array;
    xxemul_dotnet_value argument;
    xxemul_status status;
    if (!h || !program || !result || argc < 0 || (argc && !argv) || h->executing) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    h->diagnostic[0] = 0;
    h->output_bytes = 0;
    h->remaining_instructions = h->config.max_instructions;
    h->remaining_native_instructions = h->max_native_instructions;
    {
        size_t size;
        xxemul_dotnet_data(program, &size);
        if (size > h->config.max_image_bytes) return host_fail(h, XXEMUL_STATUS_LIMIT_REACHED, "root image exceeds configured bound");
    }
    if (h->entry_module) return host_fail(h, XXEMUL_STATUS_INVALID_ARGUMENT, "host already executed an entry; create a fresh host for a new process");
    {
        xxemul_dotnet_program *linked = xxemul_dotnet_with_library(program, h->pinvoke_callback != NULL, &status);
        if (status != XXEMUL_STATUS_OK) return host_fail(h, status, "the managed library of the emulator cannot be added to the program");
        if (linked) program = linked;
        module = register_module(h, program, linked != NULL, h->entry_path);
        if (!module) {
            xxemul_dotnet_destroy(linked);
            return XXEMUL_STATUS_LIMIT_REACHED;
        }
    }
    h->entry_module = module;
    entry = xxemul_dotnet_entry_point(program);
    if (entry == SIZE_MAX) return host_fail(h, XXEMUL_STATUS_INVALID_IMAGE, "managed entry point is missing");
    if ((status = ensure_vm(h, module, h->config.max_instructions)) != XXEMUL_STATUS_OK) return status;
    status = xxemul_dotnet_vm_new_array(module->vm, "System.String", (size_t)argc, &array);
    if (status != XXEMUL_STATUS_OK) return status;
    for (i = 0; i < (size_t)argc; ++i) {
        xxemul_dotnet_value text;
        if (!argv[i]) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if ((status = text_result(module->vm, argv[i], strlen(argv[i]), &text)) != XXEMUL_STATUS_OK ||
            (status = xxemul_dotnet_vm_array_set(module->vm, array, i, text)) != XXEMUL_STATUS_OK)
            return status;
    }
    h->argc = argc;
    h->argv = argv;
    h->executing = 1;
    if (!h->next_thread_id) h->next_thread_id = 1;
    module->invoking = 1;
    argument = object_value(array);
    status = xxemul_dotnet_vm_invoke(module->vm, entry, &argument, program->methods[entry].signature.parameter_count ? 1 : 0, result);
    module->invoking = 0;
    h->executing = 0;
    h->argc = 0;
    h->argv = NULL;
    h->statistics.managed_instructions = h->config.max_instructions - h->remaining_instructions;
    if (status == XXEMUL_STATUS_OK && !h->exit_requested) {
        const bcl_object *thread;
        for (thread = h->objects; thread; thread = thread->next)
            if (thread->kind == BCL_THREAD && bcl_runnable(thread)) {
                status = host_fail(h, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "pending foreground System.Threading.Thread at entry return");
                break;
            }
    }
    if (h->exit_requested) {
        result->value = value(XXEMUL_DOTNET_VALUE_I4, h->exit_code);
        result->diagnostic[0] = 0;
        status = XXEMUL_STATUS_OK;
    } else if (status == XXEMUL_STATUS_OK && result->value.kind == XXEMUL_DOTNET_VALUE_VOID && h->exit_code) {
        result->value = value(XXEMUL_DOTNET_VALUE_I4, h->exit_code);
    } else if (status == XXEMUL_STATUS_ADDRESS_FAULT && xxemul_dotnet_vm_exception(module->vm)) {
        uint32_t reference = xxemul_dotnet_vm_exception(module->vm);
        uint32_t exit_code = xxemul_dotnet_vm_exception_exit_code(module->vm, reference);
        uint32_t chain[128];
        unsigned depth;
        /* Executable entry invocations report uncaught CLR exceptions as
         * process exits. Direct VM invocations still expose the exception. */
        status = emit(h, 2, "\nUnhandled Exception: ", sizeof("\nUnhandled Exception: ") - 1);
        for (depth = 0; reference && depth < 128 && status == XXEMUL_STATUS_OK; ++depth) {
            char buffer[512];
            const char *type = xxemul_dotnet_vm_object_type(module->vm, reference);
            const char *message = exception_message(module->vm, reference, buffer, sizeof(buffer));
            chain[depth] = reference;
            if (depth) status = emit(h, 2, " ---> ", 6);
            if (status == XXEMUL_STATUS_OK) status = emit(h, 2, type, strlen(type));
            if (status == XXEMUL_STATUS_OK) status = emit(h, 2, ": ", 2);
            if (status == XXEMUL_STATUS_OK) status = emit(h, 2, message, strlen(message));
            reference = xxemul_dotnet_vm_exception_inner(module->vm, reference);
        }
        while (depth && status == XXEMUL_STATUS_OK) {
            custom_output trace = {.host = h};
            exception_trace(&trace, module->vm, chain[--depth], 1);
            if (depth) custom_append(&trace, "\r\n   --- End of inner exception stack trace ---", 47);
            status = trace.status;
            if (status == XXEMUL_STATUS_OK) status = emit(h, 2, (const char *)trace.buffer.bytes, trace.buffer.length);
            host_free(h, trace.buffer.bytes, trace.buffer.capacity);
        }
        if (status == XXEMUL_STATUS_OK) status = emit(h, 2, "\n", 1);
        if (status == XXEMUL_STATUS_OK) {
            result->value = value(XXEMUL_DOTNET_VALUE_I4, exit_code);
            result->diagnostic[0] = 0;
        }
    } else if (status == XXEMUL_STATUS_LIMIT_REACHED && xxemul_dotnet_vm_limit_exit_code(module->vm)) {
        /* Keep the limit as a VM stop and report a failing executable exit. */
        status = emit(h, 2, result->diagnostic, strlen(result->diagnostic));
        if (status == XXEMUL_STATUS_OK) status = emit(h, 2, "\n", 1);
        if (status == XXEMUL_STATUS_OK) {
            result->value = value(XXEMUL_DOTNET_VALUE_I4, xxemul_dotnet_vm_limit_exit_code(module->vm));
            result->diagnostic[0] = 0;
        }
    }
    if (status == XXEMUL_STATUS_ADDRESS_FAULT && !h->native_address_fault && !xxemul_dotnet_vm_exception(module->vm))
        result->status = status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    if (status != XXEMUL_STATUS_OK && !h->diagnostic[0]) snprintf(h->diagnostic, sizeof(h->diagnostic), "%s", result->diagnostic);
    return status;
}
void xxemul_dotnet_bcl_input(xxemul_dotnet_bcl_host *h, int (*read_unit)(void *), void *context)
{
    h->input_callback = read_unit;
    h->input_context = context;
    h->input_pending = 0;
    h->input_skip_lf = 0;
}

xxemul_status xxemul_dotnet_bcl_execute(xxemul_dotnet_bcl_host *h, const xxemul_dotnet_program *program, int argc, const char *const *argv, xxemul_dotnet_result *result)
{
    xxemul_status status;
    if (!result) return XXEMUL_STATUS_INVALID_ARGUMENT;
    memset(result, 0, sizeof(*result));
    status = bcl_execute_impl(h, program, argc, argv, result);
    result->status = status;
    if (status != XXEMUL_STATUS_OK && h) {
        if (!h->diagnostic[0]) snprintf(h->diagnostic, sizeof(h->diagnostic), "managed BCL execution failed with status %u", (unsigned)status);
        if (!result->diagnostic[0]) snprintf(result->diagnostic, sizeof(result->diagnostic), "%.*s", (int)sizeof(result->diagnostic) - 1, h->diagnostic);
    }
    return status;
}
const char *xxemul_dotnet_bcl_diagnostic(const xxemul_dotnet_bcl_host *h)
{
    return h ? h->diagnostic : "invalid BCL host";
}
const xxemul_dotnet_bcl_statistics *xxemul_dotnet_bcl_get_statistics(const xxemul_dotnet_bcl_host *h)
{
    return h ? &h->statistics : NULL;
}

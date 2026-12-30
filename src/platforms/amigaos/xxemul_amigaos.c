/* Copyright (c) 2026 hors<horsicq@gmail.com> */

#include "xxemul_amigaos.h"
#include "xxemul_internal.h"
#include "../xxemul_host_path.h"
#include <xxemul/xxemul_file.h>

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXEC_BASE 0x10000u
#define TIMER_BASE 0x11000u
#define DOS_BASE 0x12000u
#define STUBS 0x14000u
#define EXIT_STUB 0x15000u
#define TASK_EXIT_STUB 0x15002u
#define PROGRAM_EXIT_STUB 0x15004u
#define ARGUMENTS 0x16000u
#define TASK 0x18000u
#define COMMAND 0x18200u
#define CLI 0x18400u
#define HANDLES 0x18800u
#define SLOT_COUNT 256u
#define EXEC_LIBRARIES (EXEC_BASE + 378u)
#define UTILITY_ROOT 0x19900u
#define EXTRA_STUBS 0x1000u
#define EXTRA_SLOTS 128u
#define LIB_NAMES 0x3800u
#define EXTRA_BASE 0x4800u
#define EXTRA_STRIDE 0xa00u
#define FILE_COUNT 64u
#define STACK_SIZE 8192u
#define TEXT_LIMIT (1024u * 1024u)

typedef struct amiga_block {
    uint32_t address, size, attributes;
    int used;
    struct amiga_block *next;
} amiga_block;
enum { TASK_READY, TASK_SIGNAL, TASK_PORT, TASK_SEMAPHORE, TASK_CHILD, TASK_REMOVED };
typedef struct amiga_task {
    struct amiga_task *next;
    xxemul_m68k_state cpu;
    uint32_t address, object, cwd, ioerr;
    unsigned wait, forbid;
    uint64_t order;
} amiga_task;

struct xxemul_amigaos {
    amiga_task main_task, *current;
    uint64_t order;
    unsigned slice;
    int reschedule;
    xxemul *e;
    xxemul_status terminal;
    int exit_code;
    uint32_t ioerr;
    uint64_t epoch, elapsed;
    struct amiga_timer *timers;
    char error[192], root[2048];
    xxemul_host_mounts mounts; /* host folders as volumes ("DH1:") */
    FILE *files[FILE_COUNT];
    struct dos_node *nodes, *file_nodes[FILE_COUNT];
    struct dos_lock *locks;
    struct dos_search *searches;
    struct dos_segment *segments;
    struct dos_invocation *programs;
    uint32_t cwd, next_key, unique_id;
    uint8_t console[FILE_COUNT]; /* 1: input, 2: output */
    int waiting;                 /* Read() needs the keyboard: repeat the call at wait_pc */
    uint32_t wait_pc;
    uint8_t comm[FILE_COUNT];    /* 0: none, else COM port + 1 (SER:/AUX: over the shared UART) */
    amiga_block *blocks;
    struct amiga_pool *pools;
};

/* The first three entries retain their original bases and trap numbers.
 * Additional libraries use the reserved area below ExecBase. HUNK images
 * always start at or above 0x20000. */
enum {
    LIB_EXEC, LIB_DOS, LIB_TIMER, LIB_UTILITY, LIB_FFP, LIB_TRANS, LIB_SP, LIB_SPTRANS, LIB_DP, LIB_DPTRANS,
    LIB_INTUITION, LIB_GRAPHICS, LIB_ICON, LIB_WORKBENCH, LIB_DISKFONT, LIB_LOCALE, LIB_EXPANSION, LIB_LAYERS, LIB_GADTOOLS, LIB_ASL,
    LIB_COUNT
};
static const char library_names[LIB_COUNT][28] = {
    "exec.library", "dos.library", "timer.device", "utility.library", "mathffp.library", "mathtrans.library",
    "mathieeesingbas.library", "mathieeesingtrans.library", "mathieeedoubbas.library", "mathieeedoubtrans.library",
    "intuition.library", "graphics.library", "icon.library", "workbench.library", "diskfont.library", "locale.library",
    "expansion.library", "layers.library", "gadtools.library", "asl.library"
};
#define FIRST_EXTRA_ID (LIB_UTILITY * SLOT_COUNT)
_Static_assert(FIRST_EXTRA_ID + (LIB_COUNT - LIB_UTILITY) * EXTRA_SLOTS <= 0xffd, "Amiga trap numbers exhausted");
_Static_assert(EXTRA_STUBS + (LIB_COUNT - LIB_UTILITY) * EXTRA_SLOTS * 4 <= LIB_NAMES, "Amiga stubs overlap library names");
_Static_assert(LIB_NAMES + sizeof(library_names) <= EXTRA_BASE - EXTRA_SLOTS * 6, "Amiga library names overlap vectors");
_Static_assert(EXTRA_BASE + (LIB_COUNT - LIB_UTILITY - 1) * EXTRA_STRIDE + 64 <= EXEC_BASE - SLOT_COUNT * 6, "Amiga libraries overlap Exec");

/* NDK library LVOs (positive magnitudes below).
 * Every six-byte vector JMPs to a distinct line-A/RTS stub. Keeping the stub
 * separate lets SetFunction return a callable original function address. */
typedef struct amiga_lvo {
    unsigned library, lvo;
    const char *name;
} amiga_lvo;
#define EX(n, s) {0, n, "exec.library/" s}
#define DOS(n, s) {1, n, "dos.library/" s}
#define UTIL(n, s) {LIB_UTILITY, n, "utility.library/" s}
#define BASIC(n, s) {LIB_FFP, n, "mathffp.library/SP" s}, {LIB_SP, n, "mathieeesingbas.library/IEEESP" s}, {LIB_DP, n, "mathieeedoubbas.library/IEEEDP" s}
#define TRANS(n, s) {LIB_TRANS, n, "mathtrans.library/SP" s}, {LIB_SPTRANS, n, "mathieeesingtrans.library/IEEESP" s}, {LIB_DPTRANS, n, "mathieeedoubtrans.library/IEEEDP" s}
static const amiga_lvo lvos[] = {
    BASIC(30, "Fix"), BASIC(36, "Flt"), BASIC(42, "Cmp"), BASIC(48, "Tst"), BASIC(54, "Abs"), BASIC(60, "Neg"),
    BASIC(66, "Add"), BASIC(72, "Sub"), BASIC(78, "Mul"), BASIC(84, "Div"), BASIC(90, "Floor"), BASIC(96, "Ceil"),
    TRANS(30, "Atan"), TRANS(36, "Sin"), TRANS(42, "Cos"), TRANS(48, "Tan"), TRANS(54, "Sincos"), TRANS(60, "Sinh"),
    TRANS(66, "Cosh"), TRANS(72, "Tanh"), TRANS(78, "Exp"), TRANS(84, "Log"), TRANS(90, "Pow"), TRANS(96, "Sqrt"),
    TRANS(102, "Tieee"), TRANS(108, "Fieee"), TRANS(114, "Asin"), TRANS(120, "Acos"), TRANS(126, "Log10"),
    UTIL(30, "FindTagItem"), UTIL(36, "GetTagData"), UTIL(42, "PackBoolTags"), UTIL(48, "NextTagItem"),
    UTIL(54, "FilterTagChanges"), UTIL(60, "MapTags"), UTIL(66, "AllocateTagItems"), UTIL(72, "CloneTagItems"),
    UTIL(78, "FreeTagItems"), UTIL(84, "RefreshTagItemClones"), UTIL(90, "TagInArray"), UTIL(96, "FilterTagItems"),
    UTIL(102, "CallHookPkt"), UTIL(120, "Amiga2Date"), UTIL(126, "Date2Amiga"), UTIL(132, "CheckDate"),
    UTIL(138, "SMult32"), UTIL(144, "UMult32"), UTIL(150, "SDivMod32"), UTIL(156, "UDivMod32"),
    UTIL(162, "Stricmp"), UTIL(168, "Strnicmp"), UTIL(174, "ToUpper"), UTIL(180, "ToLower"), UTIL(186, "ApplyTagChanges"),
    UTIL(198, "SMult64"), UTIL(204, "UMult64"), UTIL(210, "PackStructureTags"), UTIL(216, "UnpackStructureTags"),
    UTIL(222, "AddNamedObject"), UTIL(228, "AllocNamedObjectA"), UTIL(234, "AttemptRemNamedObject"), UTIL(240, "FindNamedObject"),
    UTIL(246, "FreeNamedObject"), UTIL(252, "NamedObjectName"), UTIL(258, "ReleaseNamedObject"), UTIL(264, "RemNamedObject"), UTIL(270, "GetUniqueID"),
    EX(552, "OpenLibrary"), EX(408, "OldOpenLibrary"), EX(414, "CloseLibrary"), EX(198, "AllocMem"),  EX(210, "FreeMem"),     EX(684, "AllocVec"),   EX(690, "FreeVec"),
    EX(216, "AvailMem"),    EX(222, "AllocEntry"),     EX(228, "FreeEntry"),    EX(534, "TypeOfMem"), EX(636, "CacheClearU"), EX(732, "StackSwap"),
    EX(240, "Insert"),      EX(246, "AddHead"),        EX(252, "AddTail"),      EX(258, "Remove"),    EX(264, "RemHead"),     EX(276, "FindName"),
    EX(696, "CreatePool"),  EX(702, "DeletePool"),     EX(708, "AllocPooled"),  EX(714, "FreePooled"),
    EX(324, "Signal"),      EX(330, "AllocSignal"),    EX(336, "FreeSignal"),   EX(354, "AddPort"),    EX(360, "RemPort"),    EX(366, "PutMsg"),    EX(390, "FindPort"),
    EX(444, "OpenDevice"),  EX(450, "CloseDevice"),    EX(456, "DoIO"),         EX(462, "SendIO"),     EX(468, "CheckIO"),    EX(474, "WaitIO"),    EX(480, "AbortIO"),
    EX(654, "CreateIORequest"), EX(660, "DeleteIORequest"), EX(666, "CreateMsgPort"), EX(672, "DeleteMsgPort"),
    {2, 42, "timer.device/AddTime"}, {2, 48, "timer.device/SubTime"}, {2, 54, "timer.device/CmpTime"},
    {2, 60, "timer.device/ReadEClock"}, {2, 66, "timer.device/GetSysTime"},
    EX(282, "AddTask"), EX(288, "RemTask"), EX(300, "SetTaskPri"), EX(486, "AddResource"), EX(492, "RemResource"), EX(498, "OpenResource"),
    EX(558, "InitSemaphore"), EX(564, "ObtainSemaphore"), EX(570, "ReleaseSemaphore"), EX(576, "AttemptSemaphore"),
    EX(294, "FindTask"),    EX(132, "Forbid"),         EX(138, "Permit"),       EX(306, "SetSignal"), EX(318, "Wait"),        EX(372, "GetMsg"),     EX(378, "ReplyMsg"),
    EX(384, "WaitPort"),    EX(624, "CopyMem"),        EX(630, "CopyMemQuick"), EX(522, "RawDoFmt"),  EX(420, "SetFunction"), DOS(60, "Output"),     DOS(54, "Input"),
    DOS(78, "Rename"), DOS(84, "Lock"), DOS(90, "UnLock"), DOS(96, "DupLock"), DOS(102, "Examine"), DOS(108, "ExNext"), DOS(114, "Info"),
    DOS(120, "CreateDir"), DOS(126, "CurrentDir"), DOS(174, "DeviceProc"), DOS(180, "SetComment"), DOS(186, "SetProtection"), DOS(210, "ParentDir"),
    DOS(228, "AllocDosObject"), DOS(234, "FreeDosObject"), DOS(372, "DupLockFromFH"), DOS(384, "ParentOfFH"), DOS(390, "ExamineFH"),
    DOS(402, "NameFromLock"), DOS(408, "NameFromFH"), DOS(420, "SameLock"), DOS(444, "MakeLink"), DOS(456, "SetFileSize"), DOS(612, "AssignLock"),
    DOS(138, "CreateProc"), DOS(150, "LoadSeg"), DOS(156, "UnLoadSeg"), DOS(222, "Execute"), DOS(498, "CreateNewProc"),
    DOS(504, "RunCommand"), DOS(534, "GetArgStr"), DOS(540, "SetArgStr"), DOS(606, "SystemTagList"),
    DOS(216, "IsInteractive"), DOS(306, "FGetC"), DOS(324, "FRead"), DOS(330, "FWrite"), DOS(336, "FGets"), DOS(348, "VFWritef"), DOS(360, "Flush"),
    DOS(468, "Fault"), DOS(474, "PrintFault"), DOS(492, "Cli"), DOS(798, "ReadArgs"), DOS(858, "FreeArgs"),
    DOS(822, "MatchFirst"), DOS(828, "MatchNext"), DOS(834, "MatchEnd"), DOS(840, "ParsePattern"), DOS(846, "MatchPattern"),
    DOS(870, "FilePart"), DOS(876, "PathPart"), DOS(882, "AddPart"), DOS(900, "SetVar"), DOS(906, "GetVar"), DOS(912, "DeleteVar"), DOS(918, "FindVar"),
    DOS(966, "ParsePatternNoCase"), DOS(972, "MatchPatternNoCase"),
    DOS(48, "Write"),       DOS(42, "Read"),           DOS(30, "Open"),         DOS(36, "Close"),     DOS(66, "Seek"),        DOS(72, "DeleteFile"), DOS(132, "IoErr"),
    DOS(948, "PutStr"),     DOS(954, "VPrintf"),       DOS(354, "VFPrintf"),    DOS(342, "FPuts"),    DOS(312, "FPutC"),      DOS(198, "Delay"),     DOS(144, "Exit"),
    DOS(192, "DateStamp"),  DOS(462, "SetIoErr")};
#undef EX
#undef DOS
#undef UTIL
#undef BASIC
#undef TRANS

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)(v >> 16));
    put16(p + 2, (uint16_t)v);
}
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static uint32_t library_base(unsigned lib)
{
    if (lib >= LIB_UTILITY) return EXTRA_BASE + (lib - LIB_UTILITY) * EXTRA_STRIDE;
    return lib == LIB_TIMER ? TIMER_BASE : lib == LIB_DOS ? DOS_BASE : EXEC_BASE;
}
static unsigned library_index(uint32_t base)
{
    unsigned lib;
    for (lib = 0; lib < LIB_COUNT && library_base(lib) != base; ++lib) {}
    return lib;
}
static unsigned library_slots(unsigned lib)
{
    return lib < LIB_UTILITY ? SLOT_COUNT : EXTRA_SLOTS;
}
static unsigned library_id(unsigned lib, unsigned slot)
{
    return (lib < LIB_UTILITY ? lib * SLOT_COUNT : FIRST_EXTRA_ID + (lib - LIB_UTILITY) * EXTRA_SLOTS) + slot - 1;
}
static uint32_t stub(unsigned lib, unsigned slot)
{
    unsigned id = library_id(lib, slot);
    return id < FIRST_EXTRA_ID ? STUBS + id * 4 : EXTRA_STUBS + (id - FIRST_EXTRA_ID) * 4;
}
static uint32_t handle(unsigned i)
{
    return (HANDLES + i * 64) >> 2;
}

static void stop(xxemul_amigaos *p, xxemul_status status, const char *message)
{
    p->terminal = status;
    p->e->halted = 1;
    if (message) snprintf(p->error, sizeof(p->error), "%s", message);
}
static int read_guest(xxemul_amigaos *p, uint32_t a, void *data, size_t n)
{
    if ((uint64_t)a + n > UINT64_C(0x100000000) || xxemul_read_memory(p->e, a, data, n) != XXEMUL_STATUS_OK) {
        stop(p, XXEMUL_STATUS_ADDRESS_FAULT, "AmigaOS: invalid guest read");
        return 0;
    }
    return 1;
}
static int write_guest(xxemul_amigaos *p, uint32_t a, const void *data, size_t n)
{
    if ((uint64_t)a + n > UINT64_C(0x100000000) || xxemul_write_memory(p->e, a, data, n) != XXEMUL_STATUS_OK) {
        stop(p, XXEMUL_STATUS_ADDRESS_FAULT, "AmigaOS: invalid guest write");
        return 0;
    }
    return 1;
}
static uint32_t get_number(xxemul_amigaos *p, uint32_t a, unsigned size)
{
    uint8_t b[4] = {0, 0, 0, 0};
    if (!read_guest(p, a, b + 4 - size, size)) return 0;
    return be32(b);
}
static int store_number(xxemul_amigaos *p, uint32_t a, uint32_t v)
{
    uint8_t b[4];
    put32(b, v);
    return write_guest(p, a, b, 4);
}
static int guest_string(xxemul_amigaos *p, uint32_t a, char *s, size_t capacity)
{
    size_t i;
    for (i = 0; i < capacity; ++i) {
        if ((uint64_t)a + i > UINT32_MAX || !read_guest(p, a + (uint32_t)i, s + i, 1)) return 0;
        if (!s[i]) return 1;
    }
    stop(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "AmigaOS: string exceeds service limit");
    return 0;
}
static uint32_t allocate_from(xxemul_amigaos *p, amiga_block *blocks, uint32_t size, uint32_t flags)
{
    amiga_block *b;
    uint32_t aligned;
    if (!size || size > UINT32_MAX - 7) return 0;
    aligned = (size + 7) & ~7u;
    for (b = blocks; b; b = b->next)
        if (!b->used && b->size >= aligned) {
            if (b->size > aligned) {
                amiga_block *tail = calloc(1, sizeof(*tail));
                if (!tail) return 0;
                tail->address = b->address + aligned;
                tail->size = b->size - aligned;
                tail->next = b->next;
                b->next = tail;
                b->size = aligned;
            }
            b->used = 1;
            b->attributes = 1u | (flags & 2u ? 2u : 4u); /* public chip or fast memory */
            if (flags & 0x10000u) memset(p->e->region_data + b->address, 0, b->size);
            return b->address;
        }
    return 0;
}
static uint32_t allocate(xxemul_amigaos *p, uint32_t size, uint32_t flags)
{
    return allocate_from(p, p->blocks, size, flags);
}
static void release_from(amiga_block *blocks, uint32_t address)
{
    amiga_block *b;
    if (!address) return;
    for (b = blocks; b; b = b->next)
        if (b->address == address && b->used) {
            b->used = 0;
            break;
        }
    for (b = blocks; b && b->next;) {
        if (!b->used && !b->next->used) {
            amiga_block *next = b->next;
            b->size += next->size;
            b->next = next->next;
            free(next);
        } else b = b->next;
    }
}
static void release(xxemul_amigaos *p, uint32_t address)
{
    release_from(p->blocks, address);
}

#include "xxemul_amiga_exec_memory.inc"
#include "xxemul_amiga_exec_io.inc"
#include "xxemul_amiga_exec_tasks.inc"

static int file_index(xxemul_amigaos *p, uint32_t fh)
{
    uint64_t address = (uint64_t)fh * 4;
    unsigned i;
    if (address < HANDLES || (address - HANDLES) % 64) return -1;
    i = (unsigned)((address - HANDLES) / 64);
    if (i >= FILE_COUNT || (!p->files[i] && !p->console[i] && !p->comm[i])) return -1;
    return (int)i;
}
#include "xxemul_amiga_dos_files.inc"

static uint32_t write_bytes(xxemul_amigaos *p, uint32_t fh, const void *data, size_t size)
{
    int i = file_index(p, fh);
    if (i < 0 || p->console[i] == 1) {
        p->ioerr = 209;
        return UINT32_MAX;
    }
    if (p->file_nodes[i] && (p->file_nodes[i]->protection & 4u)) {
        p->ioerr = 223;
        return UINT32_MAX;
    }
    if (p->comm[i]) {
        xxemul_serial_transmit(p->e, (unsigned)(p->comm[i] - 1), data, size);
    } else if (p->console[i] == 3) { /* NIL: */
        p->ioerr = 0;
        return (uint32_t)size;
    } else if (p->console[i]) {
        xxemul_emit_output(p->e, 1, data, size);
    } else if (fseek(p->files[i], 0, SEEK_CUR) || fwrite(data, 1, size, p->files[i]) != size) {
        p->ioerr = 221;
        return UINT32_MAX;
    }
    p->ioerr = 0;
    return (uint32_t)size;
}
static void console_echo(void *context, const uint8_t *bytes, size_t size)
{
    xxemul_amigaos *p = context;
    if (!xxemul_emit_output(p->e, 1, bytes, size)) fwrite(bytes, 1, size, stdout);
}

static uint32_t transfer(xxemul_amigaos *p, uint32_t fh, uint32_t address, uint32_t size, int writing)
{
    uint8_t buffer[4096];
    uint32_t done = 0;
    int i = file_index(p, fh);
    if (i < 0 || size > INT32_MAX) {
        p->ioerr = 209;
        return UINT32_MAX;
    }
    if ((uint64_t)address + size > p->e->region_size) {
        stop(p, XXEMUL_STATUS_ADDRESS_FAULT, "dos.library: invalid Read/Write buffer");
        return UINT32_MAX;
    }
    if (p->comm[i]) {
        unsigned port = (unsigned)(p->comm[i] - 1);
        while (done < size) {
            size_t n = size - done < sizeof(buffer) ? size - done : sizeof(buffer);
            if (writing) {
                if (!read_guest(p, address + done, buffer, n)) return UINT32_MAX;
                xxemul_serial_transmit(p->e, port, buffer, n);
                done += (uint32_t)n;
            } else {
                size_t got = xxemul_serial_read(p->e, port, buffer, n);
                if (!got) break; /* a non-blocking read returns what has arrived */
                if (!write_guest(p, address + done, buffer, got)) return UINT32_MAX;
                done += (uint32_t)got;
                if (got < n) break;
            }
        }
        p->ioerr = 0;
        return done;
    }
    if (!writing && p->file_nodes[i] && (p->file_nodes[i]->protection & 8u)) {
        p->ioerr = 224;
        return UINT32_MAX;
    }
    if (!writing && p->files[i] && fseek(p->files[i], 0, SEEK_CUR)) {
        p->ioerr = 219;
        return UINT32_MAX;
    }
    while (done < size) {
        size_t n = size - done < sizeof(buffer) ? size - done : sizeof(buffer);
        if (writing) {
            if (!read_guest(p, address + done, buffer, n) || write_bytes(p, fh, buffer, n) == UINT32_MAX) return UINT32_MAX;
        } else {
            if (p->console[i]) {
                size_t got;
                if (p->console[i] != 1) { /* an output window has no keyboard */
                    p->ioerr = 0;
                    return done;
                }
                if (xxemul_console_read(p->e, buffer, n, "\n", 0, xxemul_console_interactive(p->e) ? console_echo : NULL, p, &got) != XXEMUL_STATUS_OK) {
                    p->waiting = 1;
                    return 0;
                }
                if (got && !write_guest(p, address, buffer, got)) return UINT32_MAX;
                p->ioerr = 0;
                return (uint32_t)got;
            }
            n = fread(buffer, 1, n, p->files[i]);
            if (!n) {
                if (ferror(p->files[i])) {
                    p->ioerr = 212;
                    return UINT32_MAX;
                }
                break;
            }
            if (!write_guest(p, address + done, buffer, n)) return UINT32_MAX;
        }
        done += (uint32_t)n;
    }
    p->ioerr = 0;
    return done;
}
static uint32_t open_file(xxemul_amigaos *p, uint32_t name_address, uint32_t mode)
{
    char name[DOS_PATH], host[2048];
    unsigned i;
    if (mode != 1004 && mode != 1005 && mode != 1006) {
        p->ioerr = 209;
        return 0;
    }
    if (!guest_string(p, name_address, name, sizeof(name))) return 0;
    for (i = 2; i < FILE_COUNT && (p->files[i] || p->console[i] || p->comm[i]); ++i) {
    }
    if (i == FILE_COUNT) {
        p->ioerr = 103;
        return 0;
    }
    if (dos_equal(name, "NIL:", 5)) p->console[i] = 3;
    else if (!strcmp(name, "*") || !strcmp(name, "CONSOLE:")) p->console[i] = 2;
    else if (!strncmp(name, "SER:", 4) || !strncmp(name, "AUX:", 4)) {
        /* A serial stream is backed by the shared UART (port 0); any unit/params
         * after the colon are accepted and ignored. */
        unsigned serial_count = 0, parallel_count = 0;
        xxemul_get_ports(p->e, &serial_count, &parallel_count);
        if (serial_count < 1u) xxemul_set_ports(p->e, 1u, parallel_count);
        p->comm[i] = 1; /* COM port 0 */
    }
    else {
        dos_node *node = dos_lookup(p, name, 1, mode != 1005);
        if (!node || !dos_host(p, node->name, host, mode != 1005)) return 0;
        if (xxemul_host_path_kind(host) == 2) return dos_error(p, 212);
        if (dos_in_use(p, node, 0)) return dos_error(p, 202);
        if (mode == 1006 && (node->protection & 4u)) return dos_error(p, 223);
        if (mode == 1005 && (node->protection & 8u)) return dos_error(p, 224);
        p->files[i] = xxemul_fopen_utf8(host, mode == 1006 ? "w+b" : "r+b");
        if (!p->files[i] && mode == 1005 && (errno == EACCES || errno == EROFS)) p->files[i] = xxemul_fopen_utf8(host, "rb");
        if (!p->files[i] && mode == 1004 && errno == ENOENT) p->files[i] = xxemul_fopen_utf8(host, "w+b");
        if (!p->files[i]) {
            p->ioerr = errno == ENOENT ? 205 : 214;
            return 0;
        }
        p->file_nodes[i] = node;
    }
    p->ioerr = 0;
    return handle(i);
}

#include "xxemul_amiga_dos_args.inc"
#include "xxemul_amiga_dos_pattern.inc"
#include "xxemul_amiga_dos_programs.inc"

typedef struct text_buffer {
    char *data;
    size_t size, capacity;
} text_buffer;
static int append(text_buffer *b, const char *data, size_t n)
{
    if (n > TEXT_LIMIT - b->size) return 0;
    if (b->size + n + 1 > b->capacity) {
        size_t capacity = (b->size + n + 1) * 2;
        char *next = realloc(b->data, capacity);
        if (!next) return 0;
        b->data = next;
        b->capacity = capacity;
    }
    memcpy(b->data + b->size, data, n);
    b->size += n;
    b->data[b->size] = 0;
    return 1;
}
/* RawDoFmt and DOS V*Printf consume WORD numbers unless 'l' is present.
 * Pointers and BPTRs always occupy four bytes. No host varargs
 * are ever taken from guest memory. Width/precision are bounded to 4096. */
static int format_text(xxemul_amigaos *p, uint32_t fmt, uint32_t *arguments, text_buffer *out)
{
    char format[65536], string[65536], number[8192];
    size_t i = 0;
    if (!guest_string(p, fmt, format, sizeof(format))) return 0;
    while (format[i]) {
        unsigned width = 0, precision = 0, size;
        int left = 0, zero = 0, plus = 0, space = 0, alternate = 0, have_precision = 0, longword = 0;
        uint32_t value;
        char spec;
        const char *data;
        size_t length, padding;
        if (format[i] != '%') {
            if (!append(out, format + i++, 1)) goto limit;
            continue;
        }
        ++i;
        if (format[i] == '%') {
            if (!append(out, format + i++, 1)) goto limit;
            continue;
        }
        for (;;) {
            char f = format[i];
            if (f == '-') left = 1;
            else if (f == '0') zero = 1;
            else if (f == '+') plus = 1;
            else if (f == ' ') space = 1;
            else if (f == '#') alternate = 1;
            else break;
            ++i;
        }
        while (format[i] >= '0' && format[i] <= '9') {
            width = width * 10 + (unsigned)(format[i++] - '0');
            if (width > 4096) goto limit;
        }
        if (format[i] == '.') {
            ++i;
            have_precision = 1;
            while (format[i] >= '0' && format[i] <= '9') {
                precision = precision * 10 + (unsigned)(format[i++] - '0');
                if (precision > 4096) goto limit;
            }
        }
        if (format[i] == 'l') {
            longword = 1;
            ++i;
        }
        spec = format[i];
        if (!spec) goto unsupported;
        ++i;
        if (!strchr("diuxXscb", spec)) goto unsupported;
        size = longword || spec == 's' || spec == 'b' ? 4 : 2;
        value = get_number(p, *arguments, size);
        if (p->terminal || *arguments > UINT32_MAX - size) return 0;
        *arguments += size;
        if (spec == 's' || spec == 'b') {
            if (!value) {
                string[0] = 0;
                length = 0;
            } else if (spec == 's') {
                if (!guest_string(p, value, string, sizeof(string))) return 0;
                length = strlen(string);
            } else {
                uint8_t n;
                if (value > UINT32_MAX / 4 || !read_guest(p, value * 4, &n, 1) || !read_guest(p, value * 4 + 1, string, n)) return 0;
                length = n;
            }
            if (have_precision && length > precision) length = precision;
            data = string;
        } else if (spec == 'c') {
            string[0] = (char)value;
            data = string;
            length = 1;
        } else {
            char control[48];
            int n;
            snprintf(control, sizeof(control), "%%%s%s%s%s%s%u", left ? "-" : "", plus ? "+" : "", space ? " " : "", alternate ? "#" : "", zero ? "0" : "", width);
            if (have_precision) snprintf(control + strlen(control), sizeof(control) - strlen(control), ".%u", precision);
            if (spec == 'd' || spec == 'i') {
                strncat(control, PRId32, sizeof(control) - strlen(control) - 1);
                n = snprintf(number, sizeof(number), control, size == 2 ? (int32_t)(int16_t)value : (int32_t)value);
            } else {
                strncat(control, spec == 'u' ? PRIu32 : spec == 'x' ? PRIx32 : PRIX32, sizeof(control) - strlen(control) - 1);
                n = snprintf(number, sizeof(number), control, value);
            }
            if (n < 0 || (size_t)n >= sizeof(number)) goto limit;
            if (!append(out, number, (size_t)n)) goto limit;
            continue;
        }
        padding = width > length ? width - length : 0;
        if (!left)
            while (padding--)
                if (!append(out, " ", 1)) goto limit;
        if (!append(out, data, length)) goto limit;
        if (left)
            while (padding--)
                if (!append(out, " ", 1)) goto limit;
    }
    return 1;
unsupported:
    stop(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "AmigaOS: unsupported format conversion");
    return 0;
limit:
    stop(p, XXEMUL_STATUS_OUT_OF_MEMORY, "AmigaOS: formatted output exceeds bounded service capacity");
    return 0;
}
static void raw_format(xxemul_amigaos *p)
{
    xxemul_m68k_state *r = &p->e->m68k;
    text_buffer out = {0};
    uint32_t arguments = r->a[1];
    uint8_t code[4];
    int mode = r->a[2] <= 2 ? (int)r->a[2] : -1;
    /* Native RAWFMTFUNC_STRING (0), SERIAL (1), COUNT (2), or the documented
     * move.b d0,(a3)+; rts callback. Arbitrary guest callbacks are not run. */
    if (mode < 0 && read_guest(p, r->a[2], code, sizeof(code)) && !memcmp(code, "\x16\xc0\x4e\x75", 4)) mode = 0;
    if (mode < 0) {
        if (!p->terminal) stop(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, "exec.library/RawDoFmt: unsupported PutChProc");
        return;
    }
    if (format_text(p, r->a[0], &arguments, &out)) {
        if (!append(&out, "", 1)) stop(p, XXEMUL_STATUS_OUT_OF_MEMORY, "exec.library/RawDoFmt: output limit");
        else if (mode == 0) {
            if (write_guest(p, r->a[3], out.data, out.size)) r->a[3] += (uint32_t)out.size;
        } else if (mode == 1) xxemul_emit_output(p->e, 1, out.data, out.size - 1);
        else {
            uint32_t count = get_number(p, r->a[3], 4);
            if (!p->terminal) store_number(p, r->a[3], count + (uint32_t)out.size);
        }
        r->a[1] = arguments;
        r->d[0] = arguments;
    }
    free(out.data);
}
static uint32_t dos_format(xxemul_amigaos *p, uint32_t fh, uint32_t fmt, uint32_t args)
{
    text_buffer out = {0};
    uint32_t result = UINT32_MAX;
    if (format_text(p, fmt, &args, &out)) result = write_bytes(p, fh, out.data ? out.data : "", out.size);
    free(out.data);
    return result;
}
static void unknown(xxemul_amigaos *p, unsigned lib, unsigned lvo)
{
    char message[128];
    snprintf(message, sizeof(message), "%s: unsupported LVO -%u", library_names[lib], lvo);
    stop(p, XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION, message);
}
#include "xxemul_amiga_math.inc"
#include "xxemul_amiga_utility.inc"

static uint32_t exec_open_library(xxemul_amigaos *p, const char *name, uint32_t version)
{
    for (unsigned lib = 0; lib < LIB_COUNT; ++lib) {
        uint32_t base, count;
        if (lib == LIB_TIMER || strcmp(name, library_names[lib])) continue;
        base = library_base(lib);
        count = get_number(p, base + 32, 2);
        if (version > get_number(p, base + 20, 2) || count == UINT16_MAX) break;
        store_word(p, base + 32, (uint16_t)(count + 1));
        return base;
    }
    return 0;
}

static void exec_call(xxemul_amigaos *p, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    uint32_t value;
    char name[260];
    switch (lvo) {
        case 552:
        case 408:
            if (!guest_string(p, r->a[1], name, sizeof(name))) break;
            r->d[0] = exec_open_library(p, name, lvo == 552 ? r->d[0] : 0);
            break;
        case 414:
            if (library_index(r->a[1]) != LIB_COUNT && r->a[1] != TIMER_BASE) {
                value = get_number(p, r->a[1] + 32, 2);
                if (value) store_word(p, r->a[1] + 32, (uint16_t)(value - 1));
            }
            break;
        case 132: ++p->current->forbid; break;
        case 138:
            if (p->current->forbid && !--p->current->forbid) p->reschedule = 1;
            break;
        case 198:
        case 684: r->d[0] = allocate(p, r->d[0], r->d[1]); break;
        case 210:
        case 690: release(p, r->a[1]); break;
        case 216: r->d[0] = exec_available(p, r->d[1]); break;
        case 222: r->d[0] = exec_alloc_entry(p, r->a[0]); break;
        case 228: exec_free_entry(p, r->a[0]); break;
        case 240: exec_insert(p, r->a[0], r->a[1], r->a[2]); break;
        case 246: exec_insert(p, r->a[0], r->a[1], 0); break;
        case 252: exec_add_tail(p, r->a[0], r->a[1]); break;
        case 258: exec_remove(p, r->a[1]); break;
        case 264: r->d[0] = exec_rem_head(p, r->a[0]); break;
        case 276:
            r->d[0] = exec_find_name(p, r->a[0], r->a[1]);
            r->sr = (uint16_t)((r->sr & ~4u) | (!r->d[0] ? 4u : 0u));
            break;
        case 534: r->d[0] = exec_type_of_mem(p, r->a[1]); break;
        case 636: /* CacheClearU: discard the decoded instructions. RAM writes are immediate. */
            xx_mem_free(p->e->m68k_fast_cache);
            p->e->m68k_fast_cache = NULL;
            break;
        case 696: r->d[0] = r->a[0] = exec_create_pool(p, r->d[0], r->d[1], r->d[2]); break;
        case 702: exec_delete_pool(p, r->a[0]); break;
        case 708: r->d[0] = exec_alloc_pooled(p, r->a[0], r->d[0]); break;
        case 714: exec_free_pooled(p, r->a[0], r->a[1]); break;
        case 732: exec_stack_swap(p, r->a[0]); break;
        case 282: r->d[0] = exec_add_task(p, r->a[1], r->a[2], r->a[3]); break;
        case 288: exec_remove_task(p, r->a[1]); break;
        case 294: r->d[0] = exec_find_task(p, r->a[1]); break;
        case 300: r->d[0] = exec_set_priority(p, r->a[1], (uint8_t)r->d[0]); break;
        case 486: exec_add_tail(p, EXEC_RESOURCES, r->a[1]); break;
        case 492: exec_remove(p, r->a[1]); break;
        case 498: r->d[0] = exec_find_name(p, EXEC_RESOURCES, r->a[1]); break;
        case 558: exec_init_semaphore(p, r->a[0]); break;
        case 564: exec_obtain_semaphore(p, r->a[0], 0); break;
        case 570: exec_release_semaphore(p, r->a[0]); break;
        case 576: r->d[0] = exec_obtain_semaphore(p, r->a[0], 1); break;
        case 306: r->d[0] = exec_set_signal(p, exec_task(p), r->d[0], r->d[1]); break;
        case 318:
            value = exec_wait(p, r->d[0]);
            if (!value) exec_block(p, TASK_SIGNAL, r->d[0]);
            r->d[0] = value;
            break;
        case 324: exec_set_signal(p, r->a[1], r->d[0], r->d[0]); break;
        case 330: r->d[0] = exec_signal_bit(p, (int8_t)r->d[0], 1); break;
        case 336: exec_signal_bit(p, (int8_t)r->d[0], 0); break;
        case 354: exec_add_port(p, r->a[1]); break;
        case 360: exec_remove(p, r->a[1]); break;
        case 366: exec_put_msg(p, r->a[0], r->a[1], 0); break;
        case 372: r->d[0] = r->a[0] ? exec_rem_head(p, r->a[0] + 20) : 0; break;
        case 378: exec_reply_msg(p, r->a[1]); break;
        case 384:
            r->d[0] = exec_wait_port(p, r->a[0]);
            if (!r->d[0]) exec_block(p, TASK_PORT, r->a[0]);
            break;
        case 390: r->d[0] = exec_find_name(p, EXEC_PORTS, r->a[1]); break;
        case 444: r->d[0] = exec_open_device(p, r->a[0], r->d[0], r->a[1]); break;
        case 450: case 462: case 480: exec_io(p, lvo, r->a[1]); break;
        case 456: case 468: case 474: r->d[0] = exec_io(p, lvo, r->a[1]); break;
        case 654: r->d[0] = exec_create_request(p, r->a[0], r->d[0]); break;
        case 660: exec_io(p, lvo, r->a[0]); break;
        case 666: r->d[0] = exec_create_port(p); break;
        case 672:
            if (r->a[0] && get_number(p, r->a[0] + 8, 1) == 4) {
                exec_signal_bit(p, (int8_t)get_number(p, r->a[0] + 15, 1), 0);
                release(p, r->a[0]);
            }
            break;
        case 624:
        case 630: {
            uint32_t size = r->d[0];
            uint8_t *copy;
            if (!size) break;
            if (size > p->e->region_size || (uint64_t)r->a[0] + size > p->e->region_size || (uint64_t)r->a[1] + size > p->e->region_size) {
                stop(p, XXEMUL_STATUS_ADDRESS_FAULT, "exec.library/CopyMem: invalid buffer");
                break;
            }
            copy = malloc(size);
            if (!copy) {
                stop(p, XXEMUL_STATUS_OUT_OF_MEMORY, "exec.library/CopyMem: allocation failed");
                break;
            }
            if (read_guest(p, r->a[0], copy, size)) write_guest(p, r->a[1], copy, size);
            free(copy);
            break;
        }
        case 522: raw_format(p); break;
        case 420: {
            int32_t offset = (int32_t)r->a[0];
            unsigned lib;
            uint32_t address;
            uint8_t jump[6];
            lib = library_index(r->a[1]);
            if (lib == LIB_COUNT || offset >= 0 || offset % 6 || offset < -(int32_t)(library_slots(lib) * 6)) {
                r->d[0] = 0;
                break;
            }
            address = library_base(lib) + offset;
            value = get_number(p, address + 2, 4);
            put16(jump, 0x4ef9);
            put32(jump + 2, r->d[0]);
            if (write_guest(p, address, jump, sizeof(jump))) r->d[0] = value;
            break;
        }
        default: unknown(p, 0, lvo); break;
    }
}
#include "xxemul_amiga_dos_cli.inc"

static void dos_call(xxemul_amigaos *p, unsigned lvo)
{
    xxemul_m68k_state *r = &p->e->m68k;
    uint32_t d1 = r->d[1], d2 = r->d[2], d3 = r->d[3];
    char string[65536];
    int i;
    switch (lvo) {
        case 216: case 306: case 324: case 330: case 336: case 348: case 360:
            r->d[0] = dos_buffered(p, lvo, d1, d2, d3, r->d[4]);
            break;
        case 468: case 474: r->d[0] = dos_fault(p, lvo, d1, d2, d3, r->d[4]); break;
        case 492: r->d[0] = get_number(p, exec_task(p) + 172, 4) << 2; break;
        case 798: r->d[0] = dos_read_args(p, d1, d2, d3); break;
        case 858: dos_free_args(p, d1); break;
        case 822: case 828:
            r->d[0] = dos_match(p, lvo, d1, lvo == 822 ? d2 : d1);
            p->ioerr = r->d[0];
            break;
        case 834: dos_match_end(p, d1); break;
        case 840: case 846: case 966: case 972: r->d[0] = dos_pattern_call(p, lvo, d1, d2, d3); break;
        case 870: case 876: case 882: r->d[0] = dos_parts(p, lvo, d1, d2, d3); break;
        case 900: case 906: case 912: case 918: r->d[0] = dos_variable(p, lvo, d1, d2, d3, r->d[4]); break;
        case 60: r->d[0] = dos_stream(p, 1); break;
        case 54: r->d[0] = dos_stream(p, 0); break;
        case 138: case 150: case 156: case 222: case 498: case 504: case 606:
            dos_program_call(p, lvo);
            break;
        case 534: case 540:
            r->d[0] = get_number(p, exec_task(p) + 204, 4);
            if (lvo == 540) store_number(p, exec_task(p) + 204, d1);
            break;
        case 30: r->d[0] = open_file(p, d1, d2); break;
        case 36: r->d[0] = dos_close(p, d1); break;
        case 48:
        case 42: {
            uint32_t moved = transfer(p, d1, d2, d3, lvo == 48);
            if (!p->waiting) r->d[0] = moved;
            break;
        }
        case 66:
            i = file_index(p, d1);
            r->d[0] = UINT32_MAX;
            if (i < 0 || !p->files[i] || (int32_t)d3 < -1 || (int32_t)d3 > 1) p->ioerr = 219;
            else {
                long old = ftell(p->files[i]);
                if (old < 0 || (uint64_t)old > INT32_MAX || fseek(p->files[i], (int32_t)d2, d3 == UINT32_MAX ? SEEK_SET : d3 == 0 ? SEEK_CUR : SEEK_END)) p->ioerr = 219;
                else {
                    r->d[0] = (uint32_t)old;
                    p->ioerr = 0;
                }
            }
            break;
        case 72: case 78: case 84: case 90: case 96: case 102: case 108: case 114: case 120: case 126:
        case 174: case 180: case 186: case 210: case 228: case 234: case 372: case 384: case 390: case 402:
        case 408: case 420: case 444: case 456: case 612:
            r->d[0] = dos_file_call(p, lvo, d1, d2, d3);
            break;
        case 132: r->d[0] = p->ioerr; break;
        case 462:
            r->d[0] = p->ioerr;
            p->ioerr = d1;
            break;
        case 948:
        case 342:
            if (guest_string(p, lvo == 948 ? d1 : d2, string, sizeof(string)))
                r->d[0] = write_bytes(p, lvo == 948 ? dos_stream(p, 1) : d1, string, strlen(string)) == UINT32_MAX ? UINT32_MAX : 0;
            break;
        case 312: {
            uint8_t ch = (uint8_t)d2;
            r->d[0] = write_bytes(p, d1, &ch, 1) == UINT32_MAX ? UINT32_MAX : ch;
            break;
        }
        case 954: r->d[0] = dos_format(p, dos_stream(p, 1), d1, d2); break;
        case 354: r->d[0] = dos_format(p, d1, d2, d3); break;
        case 198: timer_advance(p, p->elapsed + (uint64_t)d1 * 20000); break; /* Delay in 50 Hz ticks */
        case 144: dos_program_exit(p, d1); break;
        case 192: {
            uint64_t seconds = (p->epoch + p->elapsed) / TIMER_SECOND;
            uint8_t stamp[12];
            put32(stamp, (uint32_t)(seconds / 86400));
            put32(stamp + 4, (uint32_t)(seconds % 86400 / 60));
            put32(stamp + 8, (uint32_t)(seconds % 60 * 50));
            if (write_guest(p, d1, stamp, sizeof(stamp))) r->d[0] = d1;
            break;
        }
        default: unknown(p, 1, lvo); break;
    }
}
static xxemul_status trap(xxemul *e, uint32_t vector, uint16_t opcode, void *context)
{
    xxemul_amigaos *p = context;
    uint32_t id = opcode & 0xfffu;
    if (vector != 10) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    p->wait_pc = e->m68k.pc;
    if (e->m68k.pc == EXIT_STUB && opcode == 0xafff) {
        p->exit_code = (int32_t)e->m68k.d[0];
        stop(p, XXEMUL_STATUS_HALTED, NULL);
    } else if (e->m68k.pc == PROGRAM_EXIT_STUB && opcode == 0xaffd) {
        dos_program_exit(p, e->m68k.d[0]);
    } else if (e->m68k.pc == TASK_EXIT_STUB && opcode == 0xaffe) {
        exec_remove_task(p, 0);
    } else {
        unsigned lib = id < FIRST_EXTRA_ID ? id / SLOT_COUNT : LIB_UTILITY + (id - FIRST_EXTRA_ID) / EXTRA_SLOTS;
        unsigned slot = (id < FIRST_EXTRA_ID ? id % SLOT_COUNT : (id - FIRST_EXTRA_ID) % EXTRA_SLOTS) + 1;
        unsigned lvo = slot * 6;
        if (lib >= LIB_COUNT || e->m68k.pc != stub(lib, slot)) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        timer_advance(p, p->elapsed + 1);
        switch (lib) {
            case LIB_EXEC: exec_call(p, lvo); break;
            case LIB_DOS: dos_call(p, lvo); break;
            case LIB_TIMER: timer_call(p, lvo); break;
            case LIB_UTILITY: utility_call(p, lvo); break;
            case LIB_FFP: case LIB_SP: case LIB_DP:
            case LIB_TRANS: case LIB_SPTRANS: case LIB_DPTRANS: math_call(p, lib, lvo); break;
            default: unknown(p, lib, lvo); break;
        }
    }
    /* Hook OK consumes line-A. after_step preserves the service's terminal
     * status instead of asking the CPU to deliver a hardware exception. */
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_amigaos_mount_volume(xxemul *e, const char *volume, const char *host_directory)
{
    if (!e || !e->amigaos || !volume || !*volume || strchr(volume, ':') || strchr(volume, '/')) return XXEMUL_STATUS_INVALID_ARGUMENT;
    return xxemul_host_mounts_add(&e->amigaos->mounts, volume, host_directory) ? XXEMUL_STATUS_OK : XXEMUL_STATUS_INVALID_ARGUMENT;
}

xxemul_status xxemul_amigaos_start(xxemul *e, const char *program, const char *workdir, int argc, const char *const *argv)
{
    xxemul_amigaos *p;
    uint8_t *memory;
    uint32_t sp, heap;
    size_t length = 0, name_length;
    const char *name = program, *cursor;
    unsigned lib, slot;
    int i;
    if (e->arch != XXEMUL_ARCH_M68K || !e->amiga_hunk_base || e->amigaos) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    for (i = 1; i < argc; ++i) {
        size_t n;
        if (!argv[i]) return XXEMUL_STATUS_INVALID_ARGUMENT;
        n = strlen(argv[i]);
        size_t separator = i > 1 ? 1u : 0u;
        if (length + separator > 4094 || n > 4094 - length - separator) return XXEMUL_STATUS_INVALID_ARGUMENT;
        length += n + separator;
    }
    if (length > 4094) return XXEMUL_STATUS_INVALID_ARGUMENT;
    p = calloc(1, sizeof(*p));
    if (!p) return XXEMUL_STATUS_OUT_OF_MEMORY;
    p->e = e;
    p->exit_code = -1;
    {
        const int64_t now = xxemul_guest_unixtime(e);
        if (now > 252460800) p->epoch = (uint64_t)(now - 252460800) * TIMER_SECOND;
    }
    if (!xxemul_host_root_path(p->root, sizeof(p->root), workdir)) {
        free(p);
        return XXEMUL_STATUS_IO_ERROR;
    }
    p->blocks = calloc(1, sizeof(*p->blocks));
    if (!p->blocks) {
        free(p);
        return XXEMUL_STATUS_OUT_OF_MEMORY;
    }
    heap = (e->amiga_hunk_end + 7) & ~7u;
    p->blocks->address = heap;
    p->blocks->size = 1024u * 1024u;
    memory = e->region_data;
    for (lib = 0; lib < LIB_COUNT; ++lib)
        for (slot = 1; slot <= library_slots(lib); ++slot) {
            uint32_t address = library_base(lib) - slot * 6, target = stub(lib, slot);
            put16(memory + address, 0x4ef9);
            put32(memory + address + 2, target);
            put16(memory + target, (uint16_t)(0xa000 + library_id(lib, slot)));
            put16(memory + target + 2, 0x4e75);
        }
    put32(memory + 4, EXEC_BASE);
    put16(memory + EXIT_STUB, 0xafff);
    put16(memory + TASK_EXIT_STUB, 0xaffe);
    put16(memory + PROGRAM_EXIT_STUB, 0xaffd);
    p->current = &p->main_task;
    p->main_task.address = TASK;
    exec_list_init(p, EXEC_RESOURCES);
    exec_list_init(p, DOS_GLOBALS);
    memory[DOS_HANDLER + 8] = 4;
    memory[DOS_HANDLER + 14] = 2;
    exec_list_init(p, DOS_HANDLER + 20);
    put32(memory + DOS_VOLUME + 4, 2); /* DLT_VOLUME */
    put32(memory + DOS_VOLUME + 8, DOS_HANDLER);
    put32(memory + DOS_VOLUME + 28, 0x444f5301u);
    memory[TASK + 15] = 2; /* TS_RUN */
    put16(memory + TASK + 16, 0xffffu);
    /* Guest Library records, including the node used by FindName on LibList. */
    exec_list_init(p, EXEC_LIBRARIES);
    exec_list_init(p, UTILITY_ROOT);
    for (lib = 0; lib < LIB_COUNT; ++lib) {
        uint32_t b = library_base(lib), text = LIB_NAMES + lib * (uint32_t)sizeof(library_names[lib]);
        memory[b + 8] = lib == LIB_TIMER ? 3 : 9;
        put32(memory + b + 10, text);
        put16(memory + b + 16, (uint16_t)(library_slots(lib) * 6));
        put16(memory + b + 18, lib ? 64 : 632);
        put16(memory + b + 20, 40);
        put32(memory + b + 24, text);
        memcpy(memory + text, library_names[lib], sizeof(library_names[lib]));
        if (lib != LIB_TIMER) exec_add_tail(p, EXEC_LIBRARIES, b);
    }
    put32(memory + EXEC_BASE + 276, TASK);
    exec_list_init(p, EXEC_PORTS);
    put32(memory + TASK + 18, 0xffff); /* reserve system and process signals */
    memory[TASK + 92 + 15] = 8; /* SIGB_DOS */
    memory[TASK + 8] = 13; /* NT_PROCESS */
    put32(memory + TASK + 58, (uint32_t)e->region_size - STACK_SIZE);
    put32(memory + TASK + 62, (uint32_t)e->region_size);
    memory[TASK + 92 + 8] = 4;                      /* pr_MsgPort.mp_Node.ln_Type = NT_MSGPORT */
    put32(memory + TASK + 92 + 16, TASK);           /* mp_SigTask */
    put32(memory + TASK + 92 + 20, TASK + 92 + 24); /* empty mp_MsgList */
    put32(memory + TASK + 92 + 28, TASK + 92 + 20);
    put32(memory + TASK + 132, STACK_SIZE);
    put32(memory + TASK + 156, handle(0));
    put32(memory + TASK + 160, handle(1));
    put32(memory + TASK + 172, CLI >> 2);
    put32(memory + TASK + 204, ARGUMENTS);
    exec_list_init(p, TASK + 208);
    put32(memory + CLI + 16, COMMAND >> 2); /* cli_CommandName */
    put32(memory + CLI + 28, handle(0));
    put32(memory + CLI + 32, handle(0));
    put32(memory + CLI + 48, handle(1));
    put32(memory + CLI + 52, STACK_SIZE / 4);
    put32(memory + CLI + 56, handle(1));
    put32(memory + CLI + 60, (e->amiga_hunk_base + 4) >> 2);
    for (cursor = program; *cursor; ++cursor)
        if (*cursor == '/' || *cursor == ':' || *cursor == '\\') name = cursor + 1;
    name_length = strlen(name);
    if (name_length > 255) name_length = 255;
    memory[COMMAND] = (uint8_t)name_length;
    memcpy(memory + COMMAND + 1, name, name_length);
    put32(memory + TASK + 10, COMMAND + 1);
    length = 0;
    for (i = 1; i < argc; ++i) {
        size_t n = strlen(argv[i]);
        if (i > 1) memory[ARGUMENTS + length++] = ' ';
        memcpy(memory + ARGUMENTS + length, argv[i], n);
        length += n;
    }
    memory[ARGUMENTS + length++] = '\n';
    memory[ARGUMENTS + length] = 0;
    p->console[0] = 1;
    p->console[1] = 2;
    sp = ((uint32_t)e->region_size - 8) & ~3u;
    put32(memory + sp, EXIT_STUB);
    put32(memory + sp + 4, STACK_SIZE);
    e->m68k.a[7] = sp;
    e->m68k.usp = sp;
    e->m68k.sr = 0;
    e->m68k.a[0] = ARGUMENTS;
    e->m68k.d[0] = (uint32_t)length;
    e->m68k.a[1] = e->m68k.a[2] = 0;
    e->amigaos = p;
    e->m68k_trap_hook = trap;
    e->m68k_trap_context = p;
    return XXEMUL_STATUS_OK;
}
void xxemul_amigaos_destroy(xxemul_amigaos *p)
{
    unsigned i;
    if (!p) return;
    for (i = 0; i < FILE_COUNT; ++i)
        if (p->files[i]) fclose(p->files[i]);
    while (p->searches) dos_match_end(p, p->searches->anchor);
    dos_programs_destroy(p);
    dos_files_destroy(p);
    while (p->main_task.next) {
        amiga_task *next = p->main_task.next->next;
        free(p->main_task.next);
        p->main_task.next = next;
    }
    while (p->timers) {
        amiga_timer *next = p->timers->next;
        free(p->timers);
        p->timers = next;
    }
    while (p->pools) exec_delete_pool(p, p->pools->header);
    while (p->blocks) {
        amiga_block *next = p->blocks->next;
        free(p->blocks);
        p->blocks = next;
    }
    xxemul_host_mounts_free(&p->mounts);
    free(p);
}
int xxemul_amigaos_exit_code(const xxemul_amigaos *p)
{
    return p->exit_code;
}
const char *xxemul_amigaos_error(const xxemul_amigaos *p)
{
    return p->error[0] ? p->error : NULL;
}
int xxemul_amigaos_step_quiet(const xxemul_amigaos *p)
{
    return !p || (!p->main_task.next && !p->reschedule && !p->waiting && !p->terminal);
}

xxemul_status xxemul_amigaos_after_step(xxemul_amigaos *p, xxemul_status status)
{
    if (p && p->waiting) {
        p->waiting = 0;
        p->e->m68k.pc = p->wait_pc;
        return XXEMUL_STATUS_INPUT_REQUIRED;
    }
    if (p && !p->terminal && status == XXEMUL_STATUS_OK) {
        if (p->main_task.next && ++p->slice >= TASK_SLICE) {
            timer_advance(p, p->elapsed + TASK_SLICE);
            p->reschedule = 1;
        }
        if (p->reschedule) exec_schedule(p);
    }
    return p && p->terminal ? p->terminal : status;
}
const char *xxemul_amigaos_symbol(const xxemul_amigaos *p, uint64_t address)
{
    size_t i;
    (void)p;
    if (address == EXIT_STUB) return "AmigaOS/CLIExit";
    if (address == PROGRAM_EXIT_STUB) return "AmigaOS/ProgramExit";
    if (address == TASK_EXIT_STUB) return "AmigaOS/TaskExit";
    if (address < EXTRA_STUBS || address >= EXIT_STUB) return NULL;
    for (i = 0; i < sizeof(lvos) / sizeof(lvos[0]); ++i) {
        if (address == library_base(lvos[i].library) - lvos[i].lvo || address == stub(lvos[i].library, lvos[i].lvo / 6)) return lvos[i].name;
    }
    return NULL;
}

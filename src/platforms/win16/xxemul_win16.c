/* SPDX-License-Identifier: MIT */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "xxemul_win16.h"
#include "../xxemul_dos_fcb.h"
#include "platforms/xxemul_host_path.h"
#include "platforms/xxemul_fat.h"
#include "xxemul_win16_dialogs.h"
#include "xxemul_win16_hooks.h"

#include <xxfclib/algo/mscompress/xx_mscompress.h>
#include <xxfclib/codepages/xx_codepage.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIN16_WINDOWS_FLAGS = 0x0425u };

static const struct {
    uint32_t windows_version;
    uint16_t dos_version, enhanced_mode_version;
} win16_versions[] = {
    [XXEMUL_WIN16_PROFILE_WIN31] = {UINT32_C(0x06160a03), 0x1606u, 0x0a03u},
    [XXEMUL_WIN16_PROFILE_WIN95] = {UINT32_C(0x07005f03), 0x0007u, 0x0004u},
};

enum win16_api {
    API_RESOURCE_DIALOG, API_WINDOW_CLASS, API_CAPTURE, API_POST_MESSAGE, API_TRANSLATE_MESSAGE, API_DISPATCH_MESSAGE,
    API_EXIT, API_FATAL_EXIT, API_VERSION, API_INIT_TASK, API_YIELD, API_WAIT_EVENT,
    API_INIT_APP, API_MESSAGE_BOX, API_MESSAGE_BEEP, API_WIN_HELP, API_POST_QUIT, API_GET_MESSAGE, API_REGISTER_WINDOW_MESSAGE,
    API_SET_TIMER, API_KILL_TIMER,
    API_MODULE_NAME, API_DOS_ENV, API_WIN_FLAGS, API_EXE_VERSION, API_WIN87_MATH,
    API_FILE_VERSION_SIZE, API_FILE_VERSION_INFO, API_QUERY_VERSION,
    API_FILE_OPEN, API_FILE_CREATE, API_FILE_CLOSE, API_FILE_READ, API_FILE_WRITE, API_FILE_SEEK, API_HUGE_FILE_READ, API_HUGE_FILE_WRITE, API_OPEN_FILE,
    API_LZ_OPEN_FILE, API_LZ_COPY_FILE, API_LZ_CLOSE, API_LZ_START, API_LZ_DONE,
    API_GLOBAL_ALLOC, API_GLOBAL_FREE, API_GLOBAL_LOCK, API_GLOBAL_UNLOCK, API_GLOBAL_SIZE,
    API_LOCAL_INIT, API_LOCAL_ALLOC, API_LOCAL_REALLOC, API_LOCAL_FREE, API_LOCAL_LOCK, API_LOCAL_UNLOCK, API_LOCAL_FLAGS,
    API_FIND_RESOURCE, API_LOAD_RESOURCE, API_FREE_RESOURCE, API_ACCESS_RESOURCE, API_SIZEOF_RESOURCE,
    API_STRING_LEN, API_STRING_COPY, API_STRING_COPY_BOUNDED, API_STRING_APPEND, API_HUGE_MOVE, API_DEBUG_OUT, API_SET_ERROR_MODE,
    API_GET_CURRENT_TASK, API_GET_WINDOW_TASK, API_DOS_CALL, API_MODULE_HANDLE, API_MODULE_USAGE, API_PROC_ADDRESS, API_LOCK_SEGMENT, API_UNLOCK_SEGMENT,
    API_GET_NUM_TASKS, API_TASK_FIRST, API_TASK_NEXT, API_IS_TASK, API_BAD_READ_PTR, API_BAD_WRITE_PTR,
    API_GLOBAL_REALLOC, API_STRING_COMPARE, API_STRING_COMPARE_INSENSITIVE, API_LOAD_ICON, API_DESTROY_ICON, API_LOAD_BITMAP, API_LOAD_STRING,
    API_CREATE_DIALOG, API_UPDATE_WINDOW, API_DESTROY_WINDOW, API_SHOW_WINDOW,
    API_SYSTEM_MENU, API_SCROLL_BAR, API_ACCELERATOR, API_ENUM_FONT_FAMILIES, API_SYSTEM_PARAMETERS,
    API_WINDOW_RECT, API_CLIENT_RECT, API_CLIENT_TO_SCREEN, API_SCREEN_TO_CLIENT, API_MAP_WINDOW_POINTS,
    API_SET_RECT, API_RECT_OPERATION, API_INFLATE_RECT, API_INTERSECT_RECT, API_ADJUST_WINDOW_RECT,
    API_DRAW_TEXT, API_MOVE_WINDOW, API_SET_WINDOW_POS, API_BRING_TO_TOP,
    API_SYSTEM_METRICS, API_DIALOG_BASE_UNITS,
    API_DDE, API_DESKTOP_WINDOW, API_LOAD_CURSOR, API_DESTROY_CURSOR, API_STOCK_OBJECT, API_SYSTEM_COLOR,
    API_CREATE_SOLID_BRUSH, API_CREATE_HATCH_BRUSH, API_CREATE_BRUSH_INDIRECT, API_SET_CURSOR,
    API_WINDOWS_DIRECTORY, API_SYSTEM_DIRECTORY, API_TEMP_DRIVE, API_TEMP_FILE_NAME,
    API_KEYBOARD_TYPE, API_KEYBOARD_CODE_PAGE,
    API_TICK_COUNT, API_ANSI_TO_OEM, API_OEM_TO_ANSI, API_ANSI_TO_OEM_BUFFER, API_OEM_TO_ANSI_BUFFER,
    API_IS_DBCS_LEAD_BYTE, API_WIN_EXEC,
    API_SHELL_EXECUTE,
    API_GLOBAL_HANDLE, API_GLOBAL_COMPACT, API_GET_FREE_SPACE, API_ANSI_UPPER, API_ANSI_LOWER, API_ANSI_UPPER_BUFFER,
    API_ANSI_NEXT, API_ANSI_PREV,
    API_ALLOC_SELECTOR, API_FREE_SELECTOR, API_PRESTO_CHANGO_SELECTOR, API_ALLOC_DATA_ALIAS, API_ALLOC_CODE_ALIAS,
    API_SELFLOAD_ALLOC, API_SELFLOAD_ENTRY, API_SELFLOAD_OWNER, API_PATCH_CODE_HANDLE, API_SELECTOR_ACCESS_RIGHTS,
    API_LOAD_LIBRARY, API_FREE_LIBRARY, API_MAKE_PROC_INSTANCE, API_FREE_PROC_INSTANCE, API_DRIVE_TYPE, API_PEEK_MESSAGE,
    API_SET_PROP, API_GET_PROP, API_REMOVE_PROP, API_IS_ICONIC, API_IS_ZOOMED, API_IS_WINDOW, API_IS_WINDOW_VISIBLE,
    API_DELETE_OBJECT, API_WVSPRINTF, API_GET_DC, API_GET_WINDOW_DC, API_RELEASE_DC, API_GDI_DC, API_MUL_DIV,
    API_INVALIDATE_RECT, API_INVALIDATE_RGN, API_VALIDATE_RECT, API_GET_UPDATE_RECT,
    API_PAINT_WINDOW, API_FILL_RECT, API_DRAW_FOCUS_RECT,
    API_PRIVATE_PROFILE_STRING, API_PRIVATE_PROFILE_INTEGER, API_WRITE_PRIVATE_PROFILE_STRING,
    API_GLOBAL_ATOM, API_SHELL_REGISTRY_KEY,
    API_SET_WINDOWS_HOOK, API_UNHOOK_WINDOWS_HOOK, API_CALL_NEXT_HOOK,
    API_OPEN_COMM, API_CLOSE_COMM, API_READ_COMM, API_WRITE_COMM, API_GET_COMM_ERROR,
    API_SET_COMM_STATE, API_GET_COMM_STATE, API_BUILD_COMM_DCB, API_FLUSH_COMM,
    API_TRANSMIT_COMM_CHAR, API_UNGET_COMM_CHAR, API_SET_COMM_BREAK, API_CLEAR_COMM_BREAK,
    API_SET_COMM_EVENT_MASK, API_GET_COMM_EVENT_MASK, API_ENABLE_COMM_NOTIFICATION,
    API_MULTIMEDIA, API_SYSTEM, API_WING, API_CATCH, API_THROW, API_USER_DRAW, API_USER_TEXT
};

typedef struct win16_api_entry {
    const char *module, *name;
    uint16_t ordinal;
    uint8_t bytes;
    enum win16_api api;
} win16_api_entry;

static const win16_api_entry known_apis[] = {
    {"KERNEL", "FatalExit", 1, 2, API_FATAL_EXIT},
    {"KERNEL", "ExitKernel", 2, 0, API_EXIT},
    {"KERNEL", "GetVersion", 3, 0, API_VERSION},
    {"KERNEL", "LocalInit", 4, 6, API_LOCAL_INIT},
    {"KERNEL", "LocalAlloc", 5, 4, API_LOCAL_ALLOC},
    {"KERNEL", "LocalReAlloc", 6, 6, API_LOCAL_REALLOC},
    {"KERNEL", "LocalFree", 7, 2, API_LOCAL_FREE},
    {"KERNEL", "LocalLock", 8, 2, API_LOCAL_LOCK},
    {"KERNEL", "LocalUnlock", 9, 2, API_LOCAL_UNLOCK},
    {"KERNEL", "LocalFlags", 12, 2, API_LOCAL_FLAGS},
    {"KERNEL", "GlobalAlloc", 15, 6, API_GLOBAL_ALLOC},
    {"KERNEL", "GlobalReAlloc", 16, 8, API_GLOBAL_REALLOC},
    {"KERNEL", "GlobalFree", 17, 2, API_GLOBAL_FREE},
    {"KERNEL", "GlobalLock", 18, 2, API_GLOBAL_LOCK},
    {"KERNEL", "GlobalUnlock", 19, 2, API_GLOBAL_UNLOCK},
    {"KERNEL", "GlobalSize", 20, 2, API_GLOBAL_SIZE},
    {"KERNEL", "GlobalHandle", 21, 2, API_GLOBAL_HANDLE},
    {"KERNEL", "LockSegment", 23, 2, API_LOCK_SEGMENT},
    {"KERNEL", "UnlockSegment", 24, 2, API_UNLOCK_SEGMENT},
    {"KERNEL", "GlobalCompact", 25, 4, API_GLOBAL_COMPACT},
    {"KERNEL", "Yield", 29, 0, API_YIELD},
    {"KERNEL", "WaitEvent", 30, 2, API_WAIT_EVENT},
    {"KERNEL", "GetCurrentTask", 36, 0, API_GET_CURRENT_TASK},
    {"KERNEL", "GetModuleHandle", 47, 4, API_MODULE_HANDLE},
    {"KERNEL", "GetModuleUsage", 48, 2, API_MODULE_USAGE},
    {"KERNEL", "GetModuleFileName", 49, 8, API_MODULE_NAME},
    {"KERNEL", "GetProcAddress", 50, 6, API_PROC_ADDRESS},
    {"KERNEL", "Catch", 55, 4, API_CATCH},
    {"KERNEL", "Throw", 56, 6, API_THROW},
    {"KERNEL", "FindResource", 60, 10, API_FIND_RESOURCE},
    {"KERNEL", "LoadResource", 61, 4, API_LOAD_RESOURCE},
    {"KERNEL", "FreeResource", 63, 2, API_FREE_RESOURCE},
    {"KERNEL", "AccessResource", 64, 4, API_ACCESS_RESOURCE},
    {"KERNEL", "SizeofResource", 65, 4, API_SIZEOF_RESOURCE},
    {"KERNEL", "LockResource", 62, 2, API_GLOBAL_LOCK},
    {"KERNEL", "MakeProcInstance", 51, 6, API_MAKE_PROC_INSTANCE},
    {"KERNEL", "FreeProcInstance", 52, 4, API_FREE_PROC_INSTANCE},
    {"KERNEL", "OpenFile", 74, 10, API_OPEN_FILE},
    {"KERNEL", "_lclose", 81, 2, API_FILE_CLOSE},
    {"KERNEL", "_lread", 82, 8, API_FILE_READ},
    {"KERNEL", "_lcreat", 83, 6, API_FILE_CREATE},
    {"KERNEL", "_llseek", 84, 8, API_FILE_SEEK},
    {"KERNEL", "_lopen", 85, 6, API_FILE_OPEN},
    {"KERNEL", "_lwrite", 86, 8, API_FILE_WRITE},
    {"KERNEL", "lstrcpy", 88, 8, API_STRING_COPY},
    {"KERNEL", "lstrcat", 89, 8, API_STRING_APPEND},
    {"KERNEL", "lstrlen", 90, 4, API_STRING_LEN},
    {"KERNEL", "InitTask", 91, 0, API_INIT_TASK},
    {"KERNEL", "GetTempDrive", 92, 2, API_TEMP_DRIVE},
    {"KERNEL", "LoadLibrary", 95, 4, API_LOAD_LIBRARY},
    {"KERNEL", "FreeLibrary", 96, 2, API_FREE_LIBRARY},
    {"KERNEL", "GetTempFileName", 97, 12, API_TEMP_FILE_NAME},
    {"KERNEL", "DOS3Call", 102, 0, API_DOS_CALL},
    {"KERNEL", "GetExeVersion", 105, 0, API_EXE_VERSION},
    {"KERNEL", "SetErrorMode", 107, 2, API_SET_ERROR_MODE},
    {"KERNEL", "PatchCodeHandle", 110, 2, API_PATCH_CODE_HANDLE},
    {"KERNEL", "OutputDebugString", 115, 4, API_DEBUG_OUT},
    {"KERNEL", "GetPrivateProfileInt", 127, 14, API_PRIVATE_PROFILE_INTEGER},
    {"KERNEL", "GetPrivateProfileString", 128, 22, API_PRIVATE_PROFILE_STRING},
    {"KERNEL", "WritePrivateProfileString", 129, 16, API_WRITE_PRIVATE_PROFILE_STRING},
    {"KERNEL", "GetDOSEnvironment", 131, 0, API_DOS_ENV},
    {"KERNEL", "GetWinFlags", 132, 0, API_WIN_FLAGS},
    {"KERNEL", "GetWindowsDirectory", 134, 6, API_WINDOWS_DIRECTORY},
    {"KERNEL", "GetSystemDirectory", 135, 6, API_SYSTEM_DIRECTORY},
    {"KERNEL", "GetDriveType", 136, 2, API_DRIVE_TYPE},
    {"KERNEL", "GetNumTasks", 152, 0, API_GET_NUM_TASKS},
    {"KERNEL", "WinExec", 166, 6, API_WIN_EXEC},
    {"KERNEL", "GetFreeSpace", 169, 2, API_GET_FREE_SPACE},
    {"KERNEL", "AllocCStoDSAlias", 170, 2, API_ALLOC_DATA_ALIAS},
    {"KERNEL", "AllocDStoCSAlias", 171, 2, API_ALLOC_CODE_ALIAS},
    {"KERNEL", "AllocAlias", 172, 2, API_ALLOC_DATA_ALIAS},
    {"KERNEL", "AllocSelector", 175, 2, API_ALLOC_SELECTOR},
    {"KERNEL", "FreeSelector", 176, 2, API_FREE_SELECTOR},
    {"KERNEL", "PrestoChangoSelector", 177, 4, API_PRESTO_CHANGO_SELECTOR},
    {"KERNEL", "SelectorAccessRights", 196, 6, API_SELECTOR_ACCESS_RIGHTS},
    {"KERNEL", "IsDBCSLeadByte", 207, 2, API_IS_DBCS_LEAD_BYTE},
    {"KERNEL", "IsTask", 320, 2, API_IS_TASK},
    {"KERNEL", "IsBadReadPtr", 334, 6, API_BAD_READ_PTR},
    {"KERNEL", "IsBadWritePtr", 335, 6, API_BAD_WRITE_PTR},
    {"KERNEL", "hmemcpy", 348, 12, API_HUGE_MOVE},
    {"KERNEL", "_hread", 349, 10, API_HUGE_FILE_READ},
    {"KERNEL", "lstrcpyn", 353, 10, API_STRING_COPY_BOUNDED},
    {"KERNEL", "_hwrite", 350, 10, API_HUGE_FILE_WRITE},
    {"USER", "MessageBox", 1, 12, API_MESSAGE_BOX},
    {"USER", "InitApp", 5, 2, API_INIT_APP},
    {"USER", "PostQuitMessage", 6, 2, API_POST_QUIT},
    {"USER", "SetTimer", 10, 10, API_SET_TIMER},
    {"USER", "KillTimer", 12, 4, API_KILL_TIMER},
    {"USER", "GetTickCount", 13, 0, API_TICK_COUNT},
    {"USER", "GetCurrentTime", 15, 0, API_TICK_COUNT},
    {"USER", "SetCapture", 18, 2, API_CAPTURE},
    {"USER", "ReleaseCapture", 19, 0, API_CAPTURE},
    {"USER", "SetFocus", 22, 2, API_RESOURCE_DIALOG},
    {"USER", "GetFocus", 23, 0, API_RESOURCE_DIALOG},
    {"USER", "RemoveProp", 24, 6, API_REMOVE_PROP},
    {"USER", "GetProp", 25, 6, API_GET_PROP},
    {"USER", "SetProp", 26, 8, API_SET_PROP},
    {"USER", "ClientToScreen", 28, 6, API_CLIENT_TO_SCREEN},
    {"USER", "ScreenToClient", 29, 6, API_SCREEN_TO_CLIENT},
    {"USER", "IsIconic", 31, 2, API_IS_ICONIC},
    {"USER", "GetWindowRect", 32, 6, API_WINDOW_RECT},
    {"USER", "GetClientRect", 33, 6, API_CLIENT_RECT},
    {"USER", "EnableWindow", 34, 4, API_RESOURCE_DIALOG},
    {"USER", "IsWindowEnabled", 35, 2, API_RESOURCE_DIALOG},
    {"USER", "GetWindowText", 36, 8, API_RESOURCE_DIALOG},
    {"USER", "SetWindowText", 37, 6, API_RESOURCE_DIALOG},
    {"USER", "GetWindowTextLength", 38, 2, API_RESOURCE_DIALOG},
    {"USER", "BeginPaint", 39, 6, API_PAINT_WINDOW},
    {"USER", "EndPaint", 40, 6, API_PAINT_WINDOW},
    {"USER", "CreateWindow", 41, 30, API_WINDOW_CLASS},
    {"USER", "ShowWindow", 42, 4, API_SHOW_WINDOW},
    {"USER", "BringWindowToTop", 45, 2, API_BRING_TO_TOP},
    {"USER", "GetParent", 46, 2, API_RESOURCE_DIALOG},
    {"USER", "IsChild", 48, 4, API_RESOURCE_DIALOG},
    {"USER", "FindWindow", 50, 8, API_WINDOW_CLASS},
    {"USER", "IsWindow", 47, 2, API_IS_WINDOW},
    {"USER", "IsWindowVisible", 49, 2, API_IS_WINDOW_VISIBLE},
    {"USER", "DestroyWindow", 53, 2, API_DESTROY_WINDOW},
    {"USER", "EnumWindows", 54, 8, API_WINDOW_CLASS},
    {"USER", "MoveWindow", 56, 12, API_MOVE_WINDOW},
    {"USER", "RegisterClass", 57, 4, API_WINDOW_CLASS},
    {"USER", "GetClassName", 58, 8, API_RESOURCE_DIALOG},
    {"USER", "SetActiveWindow", 59, 2, API_RESOURCE_DIALOG},
    {"USER", "GetActiveWindow", 60, 0, API_RESOURCE_DIALOG},
    {"USER", "ScrollWindow", 61, 14, API_USER_DRAW},
    {"USER", "SetScrollPos", 62, 8, API_SCROLL_BAR},
    {"USER", "GetScrollPos", 63, 4, API_SCROLL_BAR},
    {"USER", "SetScrollRange", 64, 10, API_SCROLL_BAR},
    {"USER", "GetDC", 66, 2, API_GET_DC},
    {"USER", "GetWindowDC", 67, 2, API_GET_WINDOW_DC},
    {"USER", "ReleaseDC", 68, 4, API_RELEASE_DC},
    {"USER", "SetCursor", 69, 2, API_SET_CURSOR},
    {"USER", "SetRect", 72, 12, API_SET_RECT},
    {"USER", "SetRectEmpty", 73, 4, API_RECT_OPERATION},
    {"USER", "CopyRect", 74, 8, API_RECT_OPERATION},
    {"USER", "IsRectEmpty", 75, 4, API_RECT_OPERATION},
    {"USER", "PtInRect", 76, 8, API_RECT_OPERATION},
    {"USER", "OffsetRect", 77, 8, API_RECT_OPERATION},
    {"USER", "InflateRect", 78, 8, API_INFLATE_RECT},
    {"USER", "FillRect", 81, 8, API_FILL_RECT},
    {"USER", "IntersectRect", 79, 12, API_INTERSECT_RECT},
    {"USER", "InvertRect", 82, 6, API_USER_DRAW},
    {"USER", "FrameRect", 83, 8, API_USER_DRAW},
    {"USER", "DrawIcon", 84, 8, API_USER_DRAW},
    {"USER", "DrawText", 85, 14, API_DRAW_TEXT},
    {"USER", "DialogBox", 87, 12, API_RESOURCE_DIALOG},
    {"USER", "EndDialog", 88, 4, API_RESOURCE_DIALOG},
    {"USER", "CreateDialog", 89, 12, API_CREATE_DIALOG},
    {"USER", "IsDialogMessage", 90, 6, API_RESOURCE_DIALOG},
    {"USER", "GetDlgItem", 91, 4, API_RESOURCE_DIALOG},
    {"USER", "SetDlgItemText", 92, 8, API_RESOURCE_DIALOG},
    {"USER", "GetDlgItemText", 93, 10, API_RESOURCE_DIALOG},
    {"USER", "SetDlgItemInt", 94, 8, API_RESOURCE_DIALOG},
    {"USER", "GetDlgItemInt", 95, 10, API_RESOURCE_DIALOG},
    {"USER", "CheckRadioButton", 96, 8, API_RESOURCE_DIALOG},
    {"USER", "CheckDlgButton", 97, 6, API_RESOURCE_DIALOG},
    {"USER", "IsDlgButtonChecked", 98, 4, API_RESOURCE_DIALOG},
    {"USER", "SendDlgItemMessage", 101, 12, API_RESOURCE_DIALOG},
    {"USER", "AdjustWindowRect", 102, 10, API_ADJUST_WINDOW_RECT},
    {"USER", "MessageBeep", 104, 2, API_MESSAGE_BEEP},
    {"USER", "FlashWindow", 105, 4, API_SYSTEM},
    {"USER", "DefWindowProc", 107, 10, API_WINDOW_CLASS},
    {"USER", "GetMessage", 108, 10, API_GET_MESSAGE},
    {"USER", "PeekMessage", 109, 12, API_PEEK_MESSAGE},
    {"USER", "PostMessage", 110, 10, API_POST_MESSAGE},
    {"USER", "SendMessage", 111, 10, API_WINDOW_CLASS},
    {"USER", "TranslateMessage", 113, 4, API_TRANSLATE_MESSAGE},
    {"USER", "DispatchMessage", 114, 4, API_DISPATCH_MESSAGE},
    {"USER", "RegisterWindowMessage", 118, 4, API_REGISTER_WINDOW_MESSAGE},
    {"USER", "SetWindowsHook", 121, 6, API_SET_WINDOWS_HOOK},
    {"USER", "CallWindowProc", 122, 14, API_WINDOW_CLASS},
    {"USER", "UpdateWindow", 124, 2, API_UPDATE_WINDOW},
    {"USER", "InvalidateRect", 125, 8, API_INVALIDATE_RECT},
    {"USER", "InvalidateRgn", 126, 6, API_INVALIDATE_RGN},
    {"USER", "ValidateRect", 127, 6, API_VALIDATE_RECT},
    {"USER", "GetWindowWord", 133, 4, API_WINDOW_CLASS},
    {"USER", "SetWindowWord", 134, 6, API_WINDOW_CLASS},
    {"USER", "GetWindowLong", 135, 4, API_WINDOW_CLASS},
    {"USER", "SetWindowLong", 136, 8, API_WINDOW_CLASS},
    /* Win16 registers clipboard formats and window messages in the same USER atom table. */
    {"USER", "EmptyClipboard", 139, 0, API_SYSTEM},
    {"USER", "GetClipboardOwner", 140, 0, API_SYSTEM},
    {"USER", "RegisterClipboardFormat", 145, 4, API_REGISTER_WINDOW_MESSAGE},
    {"USER", "CreateMenu", 151, 0, API_SYSTEM_MENU},
    {"USER", "DestroyMenu", 152, 2, API_SYSTEM_MENU},
    {"USER", "CheckMenuItem", 154, 6, API_SYSTEM_MENU},
    {"USER", "EnableMenuItem", 155, 6, API_SYSTEM_MENU},
    {"USER", "GetSystemMenu", 156, 4, API_SYSTEM_MENU},
    {"USER", "GetMenu", 157, 2, API_SYSTEM_MENU},
    {"USER", "GetSubMenu", 159, 4, API_SYSTEM_MENU},
    {"USER", "GetMenuString", 161, 12, API_SYSTEM_MENU},
    {"USER", "CreateCaret", 163, 8, API_SYSTEM},
    {"USER", "DestroyCaret", 164, 0, API_SYSTEM},
    {"USER", "SetCaretPos", 165, 4, API_SYSTEM},
    {"USER", "HideCaret", 166, 2, API_SYSTEM},
    {"USER", "ShowCaret", 167, 2, API_SYSTEM},
    {"USER", "WinHelp", 171, 12, API_WIN_HELP},
    {"USER", "LoadCursor", 173, 6, API_LOAD_CURSOR},
    {"USER", "LoadIcon", 174, 6, API_LOAD_ICON},
    {"USER", "LoadBitmap", 175, 6, API_LOAD_BITMAP},
    {"USER", "LoadString", 176, 10, API_LOAD_STRING},
    {"USER", "LoadAccelerators", 177, 6, API_ACCELERATOR},
    {"USER", "TranslateAccelerator", 178, 8, API_ACCELERATOR},
    {"USER", "GetSystemMetrics", 179, 2, API_SYSTEM_METRICS},
    {"USER", "GetSysColor", 180, 2, API_SYSTEM_COLOR},
    {"USER", "GetCaretPos", 183, 4, API_SYSTEM},
    {"USER", "GrayString", 185, 22, API_USER_TEXT},
    {"USER", "GetUpdateRect", 190, 8, API_GET_UPDATE_RECT},
    {"USER", "DlgDirListComboBox", 195, 12, API_RESOURCE_DIALOG},
    {"USER", "TabbedTextOut", 196, 20, API_USER_TEXT},
    {"USER", "CreateDialogIndirect", 219, 12, API_RESOURCE_DIALOG},
    {"USER", "GetWindowTask", 224, 2, API_GET_WINDOW_TASK},
    {"USER", "GetNextDlgGroupItem", 227, 6, API_RESOURCE_DIALOG},
    {"USER", "SetWindowPos", 232, 14, API_SET_WINDOW_POS},
    {"USER", "SetParent", 233, 4, API_RESOURCE_DIALOG},
    {"USER", "UnhookWindowsHook", 234, 6, API_UNHOOK_WINDOWS_HOOK},
    {"USER", "GetCapture", 236, 0, API_CAPTURE},
    {"USER", "IsZoomed", 272, 2, API_IS_ZOOMED},
    {"USER", "DialogBoxParam", 239, 16, API_RESOURCE_DIALOG},
    {"USER", "DialogBoxIndirectParam", 240, 14, API_RESOURCE_DIALOG},
    {"USER", "CreateDialogParam", 241, 16, API_RESOURCE_DIALOG},
    {"USER", "GetDialogBaseUnits", 243, 0, API_DIALOG_BASE_UNITS},
    {"USER", "EqualRect", 244, 8, API_RECT_OPERATION},
    {"USER", "GetMenuState", 250, 6, API_SYSTEM_MENU},
    {"USER", "MapWindowPoints", 258, 10, API_MAP_WINDOW_POINTS},
    {"USER", "GetWindow", 262, 4, API_RESOURCE_DIALOG},
    {"USER", "GetMenuItemCount", 263, 2, API_SYSTEM_MENU},
    {"USER", "GetMenuItemID", 264, 4, API_SYSTEM_MENU},
    {"USER", "ShowScrollBar", 267, 6, API_SCROLL_BAR},
    {"USER", "GlobalAddAtom", 268, 4, API_GLOBAL_ATOM},
    {"USER", "GlobalDeleteAtom", 269, 2, API_GLOBAL_ATOM},
    {"USER", "GlobalFindAtom", 270, 4, API_GLOBAL_ATOM},
    {"USER", "GlobalGetAtomName", 271, 8, API_GLOBAL_ATOM},
    {"USER", "GetDlgCtrlID", 277, 2, API_RESOURCE_DIALOG},
    {"USER", "SelectPalette", 282, 6, API_GDI_DC},
    {"USER", "RealizePalette", 283, 2, API_GDI_DC},
    {"USER", "GetDesktopWindow", 286, 0, API_DESKTOP_WINDOW},
    {"USER", "SetWindowsHookEx", 291, 10, API_SET_WINDOWS_HOOK},
    {"USER", "UnhookWindowsHookEx", 292, 4, API_UNHOOK_WINDOWS_HOOK},
    {"USER", "CallNextHookEx", 293, 12, API_CALL_NEXT_HOOK},
    {"USER", "GetWindowPlacement", 370, 6, API_RESOURCE_DIALOG},
    {"USER", "GetClassInfo", 404, 10, API_WINDOW_CLASS},
    {"USER", "InsertMenu", 410, 12, API_SYSTEM_MENU},
    {"USER", "AppendMenu", 411, 10, API_SYSTEM_MENU},
    {"USER", "RemoveMenu", 412, 6, API_SYSTEM_MENU},
    {"USER", "DeleteMenu", 413, 6, API_SYSTEM_MENU},
    {"USER", "ModifyMenu", 414, 12, API_SYSTEM_MENU},
    {"USER", "CreatePopupMenu", 415, 0, API_SYSTEM_MENU},
    {"USER", "TrackPopupMenu", 416, 16, API_SYSTEM_MENU},
    {"USER", "_wsprintf", 420, 0, API_WVSPRINTF},
    {"USER", "wvsprintf", 421, 12, API_WVSPRINTF},
    {"USER", "CreateWindowEx", 452, 34, API_WINDOW_CLASS},
    {"USER", "DrawFocusRect", 466, 6, API_DRAW_FOCUS_RECT},
    {"USER", "DestroyIcon", 457, 2, API_DESTROY_ICON},
    {"USER", "DestroyCursor", 458, 2, API_DESTROY_CURSOR},
    {"USER", "AnsiUpper", 431, 4, API_ANSI_UPPER},
    {"USER", "AnsiLower", 432, 4, API_ANSI_LOWER},
    {"USER", "AnsiUpperBuff", 437, 6, API_ANSI_UPPER_BUFFER},
    {"USER", "lstrcmp", 430, 8, API_STRING_COMPARE},
    {"USER", "lstrcmpi", 471, 8, API_STRING_COMPARE_INSENSITIVE},
    {"USER", "AnsiNext", 472, 4, API_ANSI_NEXT},
    {"USER", "AnsiPrev", 473, 8, API_ANSI_PREV},
    {"USER", "SystemParametersInfo", 483, 10, API_SYSTEM_PARAMETERS},
    /* Win 3.x serial comm API (USER.200-215), backed by the shared UART. */
    {"USER", "OpenComm", 200, 8, API_OPEN_COMM},
    {"USER", "SetCommState", 201, 4, API_SET_COMM_STATE},
    {"USER", "GetCommState", 202, 6, API_GET_COMM_STATE},
    {"USER", "GetCommError", 203, 6, API_GET_COMM_ERROR},
    {"USER", "ReadComm", 204, 8, API_READ_COMM},
    {"USER", "WriteComm", 205, 8, API_WRITE_COMM},
    {"USER", "TransmitCommChar", 206, 4, API_TRANSMIT_COMM_CHAR},
    {"USER", "CloseComm", 207, 2, API_CLOSE_COMM},
    {"USER", "SetCommEventMask", 208, 4, API_SET_COMM_EVENT_MASK},
    {"USER", "GetCommEventMask", 209, 4, API_GET_COMM_EVENT_MASK},
    {"USER", "SetCommBreak", 210, 2, API_SET_COMM_BREAK},
    {"USER", "ClearCommBreak", 211, 2, API_CLEAR_COMM_BREAK},
    {"USER", "UngetCommChar", 212, 4, API_UNGET_COMM_CHAR},
    {"USER", "BuildCommDCB", 213, 8, API_BUILD_COMM_DCB},
    {"USER", "FlushComm", 214, 4, API_FLUSH_COMM},
    {"USER", "EnableCommNotification", 215, 8, API_ENABLE_COMM_NOTIFICATION},
    {"SHELL", "RegOpenKey", 1, 12, API_SHELL_REGISTRY_KEY},
    {"SHELL", "RegCreateKey", 2, 12, API_SHELL_REGISTRY_KEY},
    {"SHELL", "RegCloseKey", 3, 4, API_SHELL_REGISTRY_KEY},
    {"SHELL", "RegSetValue", 5, 20, API_SHELL_REGISTRY_KEY},
    {"SHELL", "RegQueryValue", 6, 16, API_SHELL_REGISTRY_KEY},
    {"SHELL", "ShellExecute", 20, 20, API_SHELL_EXECUTE},
    {"WIN87EM", "__fpMath", 1, 0, API_WIN87_MATH},
    {"LZEXPAND", "LZOpenFile", 2, 10, API_LZ_OPEN_FILE},
    {"LZEXPAND", "LZClose", 6, 2, API_LZ_CLOSE},
    {"LZEXPAND", "LZStart", 7, 0, API_LZ_START},
    {"LZEXPAND", "CopyLZFile", 8, 4, API_LZ_COPY_FILE},
    {"LZEXPAND", "LZDone", 9, 0, API_LZ_DONE},
    {"VER", "GetFileVersionInfoSize", 6, 8, API_FILE_VERSION_SIZE},
    {"VER", "GetFileVersionInfo", 7, 16, API_FILE_VERSION_INFO},
    {"VER", "VerQueryValue", 11, 16, API_QUERY_VERSION},
    {"KEYBOARD", "AnsiToOem", 5, 8, API_ANSI_TO_OEM},
    {"KEYBOARD", "OemToAnsi", 6, 8, API_OEM_TO_ANSI},
    {"DDEML", "DdeInitialize", 2, 16, API_DDE},
    {"DDEML", "DdeUninitialize", 3, 4, API_DDE},
    {"DDEML", "DdeConnect", 7, 16, API_DDE},
    {"DDEML", "DdeDisconnect", 8, 4, API_DDE},
    {"DDEML", "DdeClientTransaction", 11, 28, API_DDE},
    {"DDEML", "DdeCreateDataHandle", 14, 24, API_DDE},
    {"DDEML", "DdeFreeDataHandle", 19, 4, API_DDE},
    {"DDEML", "DdeGetLastError", 20, 4, API_DDE},
    {"DDEML", "DdeCreateStringHandle", 21, 10, API_DDE},
    {"DDEML", "DdeFreeStringHandle", 22, 8, API_DDE},
    {"DDEML", "DdeQueryString", 23, 18, API_DDE},
    {"DDEML", "DdeNameService", 27, 14, API_DDE},
    {"KEYBOARD", "GetKeyboardType", 130, 2, API_KEYBOARD_TYPE},
    {"KEYBOARD", "GetKBCodePage", 132, 0, API_KEYBOARD_CODE_PAGE},
    {"KEYBOARD", "AnsiToOemBuff", 134, 10, API_ANSI_TO_OEM_BUFFER},
    {"KEYBOARD", "OemToAnsiBuff", 135, 10, API_OEM_TO_ANSI_BUFFER},
    {"GDI", "SetBkColor", 1, 6, API_GDI_DC},
    {"GDI", "SetBkMode", 2, 4, API_GDI_DC},
    {"GDI", "SetMapMode", 3, 4, API_GDI_DC},
    {"GDI", "SetTextColor", 9, 6, API_GDI_DC},
    {"GDI", "SetWindowOrg", 11, 6, API_GDI_DC},
    {"GDI", "SetWindowExt", 12, 6, API_GDI_DC},
    {"GDI", "SetViewportOrg", 13, 6, API_GDI_DC},
    {"GDI", "SetViewportExt", 14, 6, API_GDI_DC},
    {"GDI", "LineTo", 19, 6, API_GDI_DC},
    {"GDI", "MoveTo", 20, 6, API_GDI_DC},
    {"GDI", "ExcludeClipRect", 21, 10, API_GDI_DC},
    {"GDI", "IntersectClipRect", 22, 10, API_GDI_DC},
    {"GDI", "Arc", 23, 18, API_GDI_DC},
    {"GDI", "Ellipse", 24, 10, API_GDI_DC},
    {"GDI", "Pie", 26, 18, API_GDI_DC},
    {"GDI", "Rectangle", 27, 10, API_GDI_DC},
    {"GDI", "RoundRect", 28, 14, API_GDI_DC},
    {"GDI", "SaveDC", 30, 2, API_GDI_DC},
    {"GDI", "SetPixel", 31, 10, API_GDI_DC},
    {"GDI", "TextOut", 33, 12, API_GDI_DC},
    {"GDI", "BitBlt", 34, 20, API_GDI_DC},
    {"GDI", "Polygon", 36, 8, API_GDI_DC},
    {"GDI", "Polyline", 37, 8, API_GDI_DC},
    {"GDI", "Escape", 38, 14, API_GDI_DC},
    {"GDI", "RestoreDC", 39, 4, API_GDI_DC},
    {"GDI", "SelectClipRgn", 44, 4, API_GDI_DC},
    {"GDI", "SelectObject", 45, 4, API_GDI_DC},
    {"GDI", "CombineRgn", 47, 8, API_GDI_DC},
    {"GDI", "CreateBitmap", 48, 12, API_GDI_DC},
    {"GDI", "CreateBrushIndirect", 50, 4, API_CREATE_BRUSH_INDIRECT},
    {"GDI", "CreateCompatibleBitmap", 51, 6, API_GDI_DC},
    {"GDI", "CreateCompatibleDC", 52, 2, API_GDI_DC},
    {"GDI", "CreateDC", 53, 16, API_GDI_DC},
    {"GDI", "CreateEllipticRgn", 54, 8, API_GDI_DC},
    {"GDI", "CreateFont", 56, 30, API_GDI_DC},
    {"GDI", "CreateFontIndirect", 57, 4, API_GDI_DC},
    {"GDI", "CreateHatchBrush", 58, 6, API_CREATE_HATCH_BRUSH},
    {"GDI", "CreatePen", 61, 8, API_GDI_DC},
    {"GDI", "CreateRectRgn", 64, 8, API_GDI_DC},
    {"GDI", "CreateSolidBrush", 66, 4, API_CREATE_SOLID_BRUSH},
    {"GDI", "DPtoLP", 67, 8, API_GDI_DC},
    {"GDI", "DeleteDC", 68, 2, API_GDI_DC},
    {"GDI", "DeleteObject", 69, 2, API_DELETE_OBJECT},
    {"GDI", "EnumFonts", 70, 14, API_ENUM_FONT_FAMILIES},
    {"GDI", "GetClipBox", 77, 6, API_GDI_DC},
    {"GDI", "GetDeviceCaps", 80, 4, API_GDI_DC},
    {"GDI", "GetMapMode", 81, 2, API_GDI_DC},
    {"GDI", "GetObject", 82, 8, API_GDI_DC},
    {"GDI", "GetPixel", 83, 6, API_GDI_DC},
    {"GDI", "GetStockObject", 87, 2, API_STOCK_OBJECT},
    {"GDI", "GetTextExtent", 91, 8, API_GDI_DC},
    {"GDI", "GetTextMetrics", 93, 6, API_GDI_DC},
    {"GDI", "GetViewportExt", 94, 2, API_GDI_DC},
    {"GDI", "GetViewportOrg", 95, 2, API_GDI_DC},
    {"GDI", "GetWindowExt", 96, 2, API_GDI_DC},
    {"GDI", "GetWindowOrg", 97, 2, API_GDI_DC},
    {"GDI", "LPtoDP", 99, 8, API_GDI_DC},
    {"GDI", "CreateMetaFile", 125, 4, API_GDI_DC},
    {"GDI", "CloseMetaFile", 126, 2, API_GDI_DC},
    {"GDI", "DeleteMetaFile", 127, 2, API_GDI_DC},
    {"GDI", "MulDiv", 128, 6, API_MUL_DIV},
    {"GDI", "GetMetaFileBits", 159, 2, API_GDI_DC},
    {"GDI", "EnumFontFamilies", 330, 14, API_ENUM_FONT_FAMILIES},
    {"GDI", "GetCharWidth", 350, 10, API_GDI_DC},
    {"GDI", "ExtTextOut", 351, 22, API_GDI_DC},
    {"GDI", "CreatePalette", 360, 4, API_GDI_DC},
    {"GDI", "GDISelectPalette", 361, 6, API_GDI_DC},
    {"GDI", "GDIRealizePalette", 362, 2, API_GDI_DC},
    {"GDI", "GetPaletteEntries", 363, 10, API_GDI_DC},
    {"GDI", "UpdateColors", 366, 2, API_GDI_DC},
    {"GDI", "CreateDIBitmap", 442, 20, API_GDI_DC},
    {"GDI", "MoveToEx", 483, 10, API_GDI_DC},
    {"WING", "WinGCreateDC", 1001, 0, API_WING},
    {"WING", "WinGRecommendDIBFormat", 1002, 4, API_WING},
    {"WING", "WinGCreateBitmap", 1003, 10, API_WING},
    {"WING", "WinGGetDIBPointer", 1004, 6, API_WING},
    {"WING", "WinGGetDIBColorTable", 1005, 10, API_WING},
    {"WING", "WinGSetDIBColorTable", 1006, 10, API_WING},
    {"WING", "WinGCreateHalftonePalette", 1007, 0, API_WING},
    {"WING", "WinGCreateHalftoneBrush", 1008, 8, API_WING},
    {"WING", "WinGStretchBlt", 1009, 20, API_WING},
    {"WING", "WinGBitBlt", 1010, 16, API_WING},
    {"MMSYSTEM", "sndPlaySound", 2, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "mmsystemGetVersion", 5, 0, API_MULTIMEDIA},
    {"MMSYSTEM", "joyGetNumDevs", 101, 0, API_MULTIMEDIA},
    {"MMSYSTEM", "joyGetDevCaps", 102, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "joyGetPos", 103, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "joySetCalibration", 109, 26, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetNumDevs", 401, 0, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetDevCaps", 402, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetErrorText", 403, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutOpen", 404, 22, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutClose", 405, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutPrepareHeader", 406, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutUnprepareHeader", 407, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutWrite", 408, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutPause", 409, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutRestart", 410, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutReset", 411, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetPosition", 412, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetVolume", 415, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutSetVolume", 416, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "waveOutGetID", 420, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInGetNumDevs", 501, 0, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInGetDevCaps", 502, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInOpen", 504, 22, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInClose", 505, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInPrepareHeader", 506, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInUnprepareHeader", 507, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInAddBuffer", 508, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInStart", 509, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInStop", 510, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInReset", 511, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "waveInGetPosition", 512, 8, API_MULTIMEDIA},
    {"MMSYSTEM", "timeGetSystemTime", 601, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "timeGetDevCaps", 604, 6, API_MULTIMEDIA},
    {"MMSYSTEM", "timeBeginPeriod", 605, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "timeEndPeriod", 606, 2, API_MULTIMEDIA},
    {"MMSYSTEM", "timeGetTime", 607, 0, API_MULTIMEDIA},
    {"MMSYSTEM", "mciSendCommand", 701, 12, API_MULTIMEDIA},
    {"MMSYSTEM", "mciSendString", 702, 12, API_MULTIMEDIA},
    {"MMSYSTEM", "mciGetDeviceID", 703, 4, API_MULTIMEDIA},
    {"MMSYSTEM", "mciGetErrorString", 706, 10, API_MULTIMEDIA},
    {"GDI", "SetROP2", 4, 4, API_GDI_DC},
    {"GDI", "PatBlt", 29, 14, API_GDI_DC},
    {"GDI", "StretchBlt", 35, 24, API_GDI_DC},
    {"GDI", "GetBitmapBits", 74, 10, API_GDI_DC},
    {"GDI", "SetBitmapBits", 106, 10, API_GDI_DC},
    {"GDI", "UnrealizeObject", 150, 2, API_GDI_DC},
    {"GDI", "GetNearestColor", 154, 6, API_GDI_DC},
    {"GDI", "SetPaletteEntries", 364, 10, API_GDI_DC},
    {"GDI", "AnimatePalette", 367, 10, API_GDI_DC},
    {"GDI", "SetSystemPaletteUse", 373, 4, API_GDI_DC},
    {"GDI", "GetSystemPaletteUse", 374, 2, API_GDI_DC},
    {"GDI", "GetSystemPaletteEntries", 375, 10, API_GDI_DC},
    {"GDI", "StartDoc", 377, 6, API_GDI_DC},
    {"GDI", "EndDoc", 378, 2, API_GDI_DC},
    {"GDI", "StartPage", 379, 2, API_GDI_DC},
    {"GDI", "EndPage", 380, 2, API_GDI_DC},
    {"GDI", "StretchDIBits", 439, 32, API_GDI_DC},
    {"USER", "GetClassWord", 129, 4, API_WINDOW_CLASS},
    {"USER", "SetClassWord", 130, 6, API_WINDOW_CLASS},
    {"USER", "EnumTaskWindows", 225, 10, API_WINDOW_CLASS},
    {"USER", "GetTopWindow", 229, 2, API_WINDOW_CLASS},
    {"USER", "UnregisterClass", 403, 6, API_WINDOW_CLASS},
    {"USER", "GetCursorPos", 17, 4, API_SYSTEM},
    {"USER", "OpenIcon", 44, 2, API_SYSTEM},
    {"USER", "GetKeyState", 106, 2, API_SYSTEM},
    {"USER", "GetKeyboardState", 222, 4, API_SYSTEM},
    {"USER", "GetAsyncKeyState", 249, 2, API_SYSTEM},
    {"USER", "SetCursorPos", 70, 4, API_SYSTEM},
    {"USER", "ShowCursor", 71, 2, API_SYSTEM},
    {"USER", "OpenClipboard", 137, 2, API_SYSTEM},
    {"USER", "CloseClipboard", 138, 0, API_SYSTEM},
    {"KERNEL", "LockCurrentTask", 33, 2, API_SYSTEM},
    {"KERNEL", "GetSelectorBase", 186, 2, API_SYSTEM},
    {"KERNEL", "SetSelectorBase", 187, 6, API_SYSTEM},
    {"KERNEL", "GetSelectorLimit", 188, 2, API_SYSTEM},
    {"KERNEL", "SetSelectorLimit", 189, 6, API_SYSTEM},
    {"KERNEL", "GlobalPageLock", 191, 2, API_SYSTEM},
    {"KERNEL", "GlobalPageUnlock", 192, 2, API_SYSTEM},
    {"TOOLHELP", "ModuleFirst", 59, 4, API_SYSTEM},
    {"TOOLHELP", "ModuleNext", 60, 4, API_SYSTEM},
    {"COMMDLG", "PrintDlg", 20, 4, API_SYSTEM},
    {"DISPDIB", "DisplayDib", 1, 10, API_SYSTEM},
    {"TOOLHELP", "TaskFirst", 63, 4, API_TASK_FIRST},
    {"TOOLHELP", "TaskNext", 64, 4, API_TASK_NEXT},
    {"NESELF", "MyAlloc", 1, 6, API_SELFLOAD_ALLOC},
    {"NESELF", "EntryAddrProc", 2, 4, API_SELFLOAD_ENTRY},
    {"NESELF", "SetOwner", 3, 4, API_SELFLOAD_OWNER}
};

static unsigned upper(unsigned c)
{
    return c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c;
}

static uint8_t ansi_upper(uint8_t c)
{
    if ((c >= 0xe0u && c <= 0xf6u) || (c >= 0xf8u && c <= 0xfeu)) return (uint8_t)(c - 0x20u);
    if (c == 0x9au || c == 0x9cu || c == 0x9eu) return (uint8_t)(c - 0x10u);
    if (c == 0xffu) return 0x9fu;
    return (uint8_t)upper(c);
}

static uint8_t ansi_lower(uint8_t c)
{
    if ((c >= 0xc0u && c <= 0xd6u) || (c >= 0xd8u && c <= 0xdeu)) return (uint8_t)(c + 0x20u);
    if (c == 0x8au || c == 0x8cu || c == 0x8eu) return (uint8_t)(c + 0x10u);
    if (c == 0x9fu) return 0xffu;
    return c >= 'A' && c <= 'Z' ? (uint8_t)(c + ('a' - 'A')) : c;
}

static int equal_name(const char *a, const char *b)
{
    while (*a && upper((unsigned char)*a) == upper((unsigned char)*b)) { ++a; ++b; }
    return !*a && !*b;
}

uint16_t win16_selector(unsigned slot)
{
    return (uint16_t)(slot * 8u | 3u);
}

uint16_t win16_task_handle(const xxemul_win16 *process)
{
    /* A child has a private PSP selector but its HTASK identifies it to other guests. */
    if (!process->parent_task) return win16_selector(WIN16_PSP_SLOT);
    return (uint16_t)(WIN16_FIRST_CHILD_TASK + process->task_module - WIN16_FIRST_TASK_MODULE);
}

uint8_t *win16_slot_memory(const xxemul_win16 *process, unsigned slot)
{
    return process->cpu->region_data + slot * WIN16_SEGMENT_SIZE;
}

static uint8_t *descriptor_slot(const xxemul_win16 *process, unsigned slot)
{
    return process->cpu->region_data + WIN16_GDT_BASE + slot * 8u;
}

void win16_set_descriptor(xxemul_win16 *process, unsigned slot, uint32_t size, int code)
{
    uint8_t *descriptor = descriptor_slot(process, slot);
    uint32_t base = slot * WIN16_SEGMENT_SIZE;
    memset(descriptor, 0, 8u);
    if (!size) return;
    win16_put16(descriptor, (uint16_t)(size - 1u));
    win16_put16(descriptor + 2u, (uint16_t)base);
    descriptor[4] = (uint8_t)(base >> 16u);
    descriptor[5] = code ? 0xfbu : 0xf3u;
    descriptor[7] = (uint8_t)(base >> 24u);
}

static const uint8_t *get_descriptor(const xxemul_win16 *process, uint16_t selector)
{
    unsigned slot = selector >> 3u;
    if (!slot || slot >= WIN16_GDT_SLOTS || (selector & 4u)) return NULL;
    const uint8_t *descriptor = descriptor_slot(process, slot);
    return descriptor[5] & 0x80u ? descriptor : NULL;
}

static uint32_t descriptor_base(const uint8_t *descriptor)
{
    return (uint32_t)win16_u16(descriptor + 2u) | (uint32_t)descriptor[4] << 16u | (uint32_t)descriptor[7] << 24u;
}

int win16_load_register(xxemul_win16 *process, unsigned reg, uint16_t selector)
{
    xxemul_x86_segment_cache cache = {0};
    if (selector) {
        const uint8_t *descriptor = get_descriptor(process, selector);
        if (!descriptor || (reg == XXEMUL_X86_CS && !(descriptor[5] & 8u)) || (reg == XXEMUL_X86_SS && (descriptor[5] & 8u))) return 0;
        cache.access = descriptor[5];
        cache.base = descriptor_base(descriptor);
        cache.limit = win16_u16(descriptor);
    } else if (reg == XXEMUL_X86_CS || reg == XXEMUL_X86_SS) return 0;
    cache.valid = 1u;
    process->cpu->dos_segments[reg] = cache;
    process->cpu->x86.segment[reg] = selector;
    return 1;
}

uint8_t *win16_guest_pointer(const xxemul_win16 *process, uint32_t far_address, size_t count, int writing)
{
    uint16_t selector = (uint16_t)(far_address >> 16u), offset = (uint16_t)far_address;
    const uint8_t *descriptor = get_descriptor(process, selector);
    if (!descriptor || (writing && (descriptor[5] & 8u))) return NULL;
    const uint32_t length = 1u + win16_u16(descriptor);
    if (offset > length || count > length - offset) return NULL;
    uint64_t address = (uint64_t)descriptor_base(descriptor) + offset;
    if (address > process->cpu->region_size || count > process->cpu->region_size - address) return NULL;
    return process->cpu->region_data + (size_t)address;
}

uint8_t *win16_huge_pointer(const xxemul_win16 *process, uint32_t far_address, size_t count, int writing)
{
    uint8_t *first = win16_guest_pointer(process, far_address, 0u, writing);
    if (!first) return NULL;
    uint16_t selector = (uint16_t)(far_address >> 16u);
    uint32_t base = descriptor_base(get_descriptor(process, selector));
    uint64_t end = (uint64_t)(uint16_t)far_address + count;
    for (;;) {
        const uint8_t *descriptor = get_descriptor(process, selector);
        if (!descriptor || descriptor_base(descriptor) != base || (writing && (descriptor[5] & 8u))) return NULL;
        const uint32_t length = 1u + win16_u16(descriptor);
        if (end <= length) break;
        if (length != WIN16_SEGMENT_SIZE || selector > UINT16_MAX - 8u) return NULL;
        end -= WIN16_SEGMENT_SIZE;
        base += WIN16_SEGMENT_SIZE;
        selector = (uint16_t)(selector + 8u);
    }
    size_t offset = (size_t)(first - process->cpu->region_data);
    return count <= process->cpu->region_size - offset ? first : NULL;
}

#define pointer_at win16_guest_pointer

int win16_guest_code(const xxemul_win16 *process, uint32_t address)
{
    const uint8_t *descriptor = get_descriptor(process, (uint16_t)(address >> 16u));
    return descriptor && (descriptor[5] & 8u) && pointer_at(process, address, 1u, 0);
}

uint32_t win16_guest_segment_size(const xxemul_win16 *process, uint16_t selector)
{
    const uint8_t *descriptor = get_descriptor(process, selector);
    return descriptor ? (uint32_t)win16_u16(descriptor) + 1u : 0u;
}

static uint32_t far_pointer(uint16_t selector, uint16_t offset)
{
    return (uint32_t)selector << 16u | offset;
}

const char *win16_guest_string(const xxemul_win16 *process, uint32_t far_address, size_t *length)
{
    uint16_t selector = (uint16_t)(far_address >> 16u), offset = (uint16_t)far_address;
    const uint8_t *descriptor = get_descriptor(process, selector);
    if (!descriptor || offset > win16_u16(descriptor)) return NULL;
    size_t available = (size_t)win16_u16(descriptor) + 1u - offset;
    const uint8_t *str = pointer_at(process, far_address, available, 0);
    if (!str) return NULL;
    const uint8_t *end = memchr(str, 0, available);
    if (!end) return NULL;
    if (length) *length = (size_t)(end - str);
    return (const char *)str;
}

#define guest_string win16_guest_string

static const win16_api_entry *find_api(const char *module, const char *name, uint16_t ordinal)
{
    for (size_t i = 0; i < sizeof(known_apis) / sizeof(*known_apis); ++i) {
        const win16_api_entry *entry = &known_apis[i];
        if (equal_name(module, entry->module) && (ordinal ? entry->ordinal == ordinal : equal_name(name, entry->name))) return entry;
    }
    return NULL;
}

static uint16_t global_alloc(xxemul_win16 *process, uint32_t size, uint16_t flags);

int win16_bind_import(xxemul_win16 *process, const char *module, const char *name, uint16_t ordinal, uint16_t *selector, uint16_t *offset)
{
    char normalized[32];
    size_t modlen = strlen(module);
    if (modlen >= sizeof(normalized)) return 0;
    memcpy(normalized, module, modlen + 1u);
    if (modlen > 4u && (equal_name(normalized + modlen - 4u, ".DLL") || equal_name(normalized + modlen - 4u, ".EXE"))) normalized[modlen - 4u] = 0;
    if (equal_name(normalized, "KERNEL")) {
        if (ordinal == 178u || equal_name(name, "__WINFLAGS")) {
            *selector = 0u;
            *offset = WIN16_WINDOWS_FLAGS;
            return 1;
        }
        if (ordinal == 174u || equal_name(name, "__A000H")) {
            /* The desktop owns the display, so this selects private memory rather than VGA planes. */
            if (!process->video_selector) process->video_selector = global_alloc(process, WIN16_SEGMENT_SIZE, 0u);
            *selector = 0u;
            *offset = process->video_selector;
            return process->video_selector != 0u;
        }
        if (ordinal == 113u || ordinal == 114u || equal_name(name, "__AHSHIFT") || equal_name(name, "__AHINCR")) {
            *selector = 0u;
            *offset = (ordinal == 113u || equal_name(name, "__AHSHIFT")) ? 3u : 8u;
            return 1;
        }
    }
    const win16_api_entry *api = find_api(normalized, name, ordinal);
    if (api) { name = api->name; ordinal = api->ordinal; }
    size_t i;
    for (i = 0; i < process->import_count; ++i) {
        const win16_import *entry = &process->imports[i];
        if (entry->ordinal == ordinal && equal_name(normalized, entry->module) && equal_name(name, entry->name)) break;
    }
    if (i == process->import_count) {
        if ((i + 1u) * WIN16_GATE_STRIDE >= WIN16_PROC_THUNK_BASE) return 0;
        if (i == process->import_capacity) {
            size_t capacity = i ? i * 2u : 16u;
            win16_import *entries = realloc(process->imports, capacity * sizeof(*entries));
            if (!entries) return 0;
            process->imports = entries;
            process->import_capacity = capacity;
        }
        win16_import *entry = &process->imports[i];
        snprintf(entry->module, sizeof(entry->module), "%s", normalized);
        snprintf(entry->name, sizeof(entry->name), "%s", name);
        if (*name) snprintf(entry->symbol, sizeof(entry->symbol), "%s!%s", normalized, name);
        else snprintf(entry->symbol, sizeof(entry->symbol), "%s!#%u", normalized, (unsigned)ordinal);
        entry->ordinal = ordinal;
        ++process->import_count;
    }
    *selector = win16_selector(WIN16_GATE_SLOT);
    *offset = (uint16_t)((i + 1u) * WIN16_GATE_STRIDE);
    return 1;
}

int win16_record_import_fixup(xxemul_win16 *process, unsigned slot, uint16_t source, uint8_t type,
                              uint16_t selector, uint16_t offset)
{
    if (selector != win16_selector(WIN16_GATE_SLOT) || !offset || offset % WIN16_GATE_STRIDE) return 1;
    size_t index = offset / WIN16_GATE_STRIDE - 1u;
    if (index >= process->import_count) return 1;
    const win16_import *entry = &process->imports[index];
    if (find_api(entry->module, entry->name, entry->ordinal)) return 1;
    if (process->import_fixup_count == process->import_fixup_capacity) {
        size_t capacity = process->import_fixup_capacity ? process->import_fixup_capacity * 2u : 32u;
        win16_import_fixup *fixups = realloc(process->import_fixups, capacity * sizeof(*fixups));
        if (!fixups) return 0;
        process->import_fixups = fixups;
        process->import_fixup_capacity = capacity;
    }
    process->import_fixups[process->import_fixup_count++] = (win16_import_fixup){(uint32_t)index, (uint16_t)slot, source, type};
    return 1;
}

const char *xxemul_win16_symbol(const xxemul_win16 *process, uint64_t address)
{
    if (address < WIN16_GATE_SLOT * WIN16_SEGMENT_SIZE || address >= (WIN16_GATE_SLOT + 1u) * WIN16_SEGMENT_SIZE) return NULL;
    size_t offset = (size_t)address - WIN16_GATE_SLOT * WIN16_SEGMENT_SIZE;
    if (!offset) return "Win16 task return";
    return offset % WIN16_GATE_STRIDE == 0u && offset / WIN16_GATE_STRIDE <= process->import_count ? process->imports[offset / WIN16_GATE_STRIDE - 1u].symbol : NULL;
}

struct win16_local_block {
    struct win16_local_block *next;
    uint16_t handle, address, size, attributes;
    uint8_t locks;
};

struct win16_atom {
    char *name;
    uint32_t references;
};

void win16_destroy_local_blocks(struct win16_local_block **blocks)
{
    while (*blocks) {
        struct win16_local_block *block = *blocks;
        *blocks = block->next;
        free(block);
    }
}

void xxemul_win16_destroy(xxemul_win16 *process)
{
    if (!process) return;
    xxemul_destroy(process->child);
    win16_hooks_destroy(process);
    win16_find_destroy(process);
    win16_clear_window_properties(process);
    win16_release_menus(process, 0u);
    win16_release_accelerators(process, 0u);
    win16_release_scrollbars(process, 0u);
    win16_resource_dialog_destroy(process);
    win16_window_classes_destroy(process);
    win16_gdi_destroy(process);
    for (size_t i = 0; i < process->global_atom_capacity; ++i) free(process->global_atoms[i].name);
    free(process->global_atoms);
    for (size_t i = 0; i < process->registered_window_message_count; ++i) free(process->registered_window_messages[i]);
    free(process->registered_window_messages);
    free(process->broadcasts.entries);
    free(process->import_fixups);
    win16_wave_destroy(process);
    win16_dde_release(process);
    win16_destroy_local_blocks(&process->local_blocks);
    win16_libraries_destroy(process);
    for (unsigned i = 0; i < WIN16_MAX_FILES; ++i) if (process->files[i]) xx_io_close(process->files[i]);
    win16_selfload_destroy(process);
    for (unsigned i = WIN16_BOOT_DRIVE + 1u; i < WIN16_DRIVE_COUNT; ++i) free(process->drive_roots[i]);
    for (unsigned i = 0; i < WIN16_DRIVE_COUNT; ++i) if (process->drive_images[i]) xxemul_fat_close(process->drive_images[i]);
    xxemul_win16_resources_free(process->resources);
    free(process->imports);
    free(process->instance_prologues);
    free(process);
}

static uint64_t date_milliseconds(void)
{
    struct timespec now;
    if (timespec_get(&now, TIME_UTC) != TIME_UTC || now.tv_sec < 0) return 0u;
    return (uint64_t)now.tv_sec * 1000u + (uint64_t)now.tv_nsec / 1000000u;
}

uint32_t win16_tick_count(xxemul_win16 *process)
{
    /* Programs time memory fills to detect swapping. A host fill takes no measurable time, or
     * far too much when the host is busy, so an interval with a large fill lasts 10 ns per
     * byte, about the memory speed of the period, instead of the host time. Withheld host time
     * is paid back at no more than double speed, so a program that fills all the time keeps
     * the right pace and a measured fill does not jump. */
    uint64_t now = date_milliseconds();
    if (process->clock_start_ms) {
        uint64_t passed = process->clock_host_ms && now > process->clock_host_ms ? now - process->clock_host_ms : 0u;
        uint64_t filled = process->cpu->win16_filled_bytes, paid = 0u;
        if (filled) {
            uint64_t charge = filled / 100000u;
            process->cpu->win16_filled_bytes = 0u;
            process->clock_fill_rest += (uint32_t)(filled % 100000u);
            if (process->clock_fill_rest >= 100000u) {
                process->clock_fill_rest -= 100000u;
                ++charge;
            }
            if (passed > charge) {
                process->clock_start_ms += passed - charge;
                process->clock_withheld_ms += passed - charge;
            } else {
                process->clock_start_ms -= charge - passed;
            }
            if (process->clock_withheld_ms > 2000u) paid = process->clock_withheld_ms - 2000u;
        } else {
            paid = process->clock_withheld_ms < passed ? process->clock_withheld_ms : passed;
        }
        process->clock_withheld_ms -= paid;
        process->clock_start_ms -= paid;
    }
    process->clock_host_ms = now;
    if (process->clock_start_ms && now >= process->clock_start_ms && now - process->clock_start_ms > process->clock_elapsed_ms)
        process->clock_elapsed_ms = now - process->clock_start_ms;
    return (uint32_t)process->clock_elapsed_ms;
}

static int dos_separator(char character)
{
    return character == '\\' || character == '/';
}

static const char *path_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; ++p) if (dos_separator(*p) || *p == ':') base = p + 1;
    return base;
}

static const xxemul_win16 *image_alias_owner(const xxemul_win16 *process, const char *path)
{
    for (; process; process = process->parent_task) {
        if (*process->image_long_path && equal_name(process->image_path, path)) return process;
    }
    return NULL;
}

static const char *drive_root(const xxemul_win16 *process, unsigned drive)
{
    if (drive < WIN16_BOOT_DRIVE || drive >= WIN16_DRIVE_COUNT) return NULL;
    if (drive == WIN16_BOOT_DRIVE) return *process->workdir ? process->workdir : NULL;
    while (process->parent_task) process = process->parent_task;
    return process->drive_roots[drive];
}

/* The mounted FAT image for a drive letter index, or NULL for a host-dir drive. */
static struct xxemul_fat *drive_image(const xxemul_win16 *process, unsigned drive)
{
    if (drive >= WIN16_DRIVE_COUNT) return NULL;
    while (process->parent_task) process = process->parent_task;
    return process->drive_images[drive];
}

/* Translate OpenFile/_lopen access to FAT open flags (mode bits 0..1; create). */
static unsigned win16_fat_open_flags(uint16_t mode, int create)
{
    unsigned flags = XXEMUL_FAT_O_READ;
    if ((mode & 3u) == 1u) flags = XXEMUL_FAT_O_WRITE;
    else if ((mode & 3u) == 2u) flags = XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE;
    if (create) flags |= XXEMUL_FAT_O_READ | XXEMUL_FAT_O_WRITE | XXEMUL_FAT_O_CREATE | XXEMUL_FAT_O_TRUNC;
    return flags;
}

/* FAT error -> the DOS error number Win16 file services report. */
static uint16_t win16_fat_error(uint16_t err)
{
    switch (err) {
        case XXEMUL_FAT_OK: return 0u;
        case XXEMUL_FAT_ERR_FILE_NOT_FOUND: return 2u;
        case XXEMUL_FAT_ERR_PATH_NOT_FOUND: return 3u;
        case XXEMUL_FAT_ERR_TOO_MANY_OPEN: return 4u;
        case XXEMUL_FAT_ERR_WRITE_PROTECT: return 19u;
        case XXEMUL_FAT_ERR_FILE_EXISTS: return 80u;
        case XXEMUL_FAT_ERR_DISK_FULL: return 0x27u;
        default: return 5u;
    }
}

xxemul_status xxemul_win16_set_profile(xxemul *emulator, xxemul_win16_profile profile)
{
    if (!emulator || emulator->in_step || (profile != XXEMUL_WIN16_PROFILE_WIN31 && profile != XXEMUL_WIN16_PROFILE_WIN95))
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *process = emulator->win16;
    if (!process) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    if (process->started || process->parent_task) return XXEMUL_STATUS_INVALID_ARGUMENT;
    process->profile = profile;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_mount_drive(xxemul *emulator, char drive, const char *host_directory)
{
    if (!emulator || !host_directory || !*host_directory || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *process = emulator->win16;
    if (!process) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    unsigned letter = upper((uint8_t)drive);
    if (process->started || process->parent_task || letter < 'D' || letter > 'Z' || process->drive_roots[letter - 'A'])
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    char normalized[sizeof(process->workdir)];
    if (!xxemul_host_root_path(normalized, sizeof(normalized), host_directory)) return XXEMUL_STATUS_INVALID_ARGUMENT;
    size_t length = strlen(normalized) + 1u;
    char *root = malloc(length);
    if (!root) return XXEMUL_STATUS_OUT_OF_MEMORY;
    memcpy(root, normalized, length);
    process->drive_roots[letter - 'A'] = root;
    return XXEMUL_STATUS_OK;
}

xxemul_status xxemul_win16_mount_image(xxemul *emulator, char drive, const char *image_path, int writable)
{
    if (!emulator || !image_path || !*image_path || emulator->in_step) return XXEMUL_STATUS_INVALID_ARGUMENT;
    xxemul_win16 *process = emulator->win16;
    if (!process) return XXEMUL_STATUS_UNSUPPORTED_IMAGE;
    unsigned letter = upper((uint8_t)drive);
    if (process->started || process->parent_task || letter < 'A' || letter > 'Z' ||
        process->drive_roots[letter - 'A'] || process->drive_images[letter - 'A'])
        return XXEMUL_STATUS_INVALID_ARGUMENT;
    xx_io_device *io = xxemul_host_file_open(image_path, writable ? "r+b" : "rb");
    if (!io) return XXEMUL_STATUS_INVALID_ARGUMENT;
    struct xxemul_fat *image = xxemul_fat_open(io, writable);
    if (!image) { xx_io_close(io); return XXEMUL_STATUS_INVALID_ARGUMENT; }
    process->drive_images[letter - 'A'] = image;
    process->drive_image_writable[letter - 'A'] = writable ? 1u : 0u;
    return XXEMUL_STATUS_OK;
}

static unsigned host_name_character(char c)
{
    if (dos_separator(c)) return '\\';
#ifdef _WIN32
    return upper((uint8_t)c);
#else
    return (uint8_t)c;
#endif
}

const char *win16_directory_entry_name(const xxemul_win16 *process, unsigned drive, const char *host_directory, const char *name)
{
    const char *root = drive_root(process, drive);
    const char *directory = root ? xxemul_host_path_relative(root, host_directory) : NULL;
    char native_directory[sizeof(process->image_long_path)], native_name[sizeof(process->image_long_path)];
    if (!directory || !xxemul_host_dos_filename(native_directory, sizeof(native_directory), directory) ||
        !xxemul_host_dos_filename(native_name, sizeof(native_name), name)) return name;
    directory = native_directory;
    const size_t length = strlen(directory);
    for (; process; process = process->parent_task) {
        if (process->image_long_path[0] != (char)('A' + drive)) continue;
        const char *path = process->image_long_path + 3u;
        const char *base = path_basename(path);
        const size_t prefix = (size_t)(base - path);
        if ((prefix ? prefix - 1u : 0u) != length) continue;
#ifdef _WIN32
        if (!equal_name(base, native_name)) continue;
#else
        if (strcmp(base, native_name) != 0) continue;
#endif
        size_t i = 0;
        while (i < length && host_name_character(path[i]) == host_name_character(directory[i])) ++i;
        if (i == length) return path_basename(process->image_path);
    }
    return name;
}

static size_t short_name_part(char *out, size_t capacity, const char *first, const char *end)
{
    size_t length = 0;
    while (first != end && length + 1u < capacity) {
        unsigned c = upper((uint8_t)*first++);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("_$!#%&-{}()@'`^~", (int)c))
            out[length++] = (char)c;
    }
    out[length] = '\0';
    return length;
}

static void set_image_path(xxemul_win16 *process, const char *path)
{
    memcpy(process->image_path, path, strlen(path) + 1u);
    process->image_long_path[0] = '\0';
    const char *base = path_basename(path);
    uint8_t fields[11];
    if (xxemul_host_dos_short_pattern(base, fields, 0) && !strpbrk(base, "+,;=[]")) return;

    char host[sizeof(process->workdir)];
    const char *root = drive_root(process, upper((uint8_t)path[0]) - 'A');
    if (!root || xxemul_host_resolve_dos(root, path, host, sizeof(host), 0)) return;
    const char *relative = xxemul_host_path_relative(root, host);
    char native_relative[sizeof(process->image_path) - 3u];
    if (!relative || !xxemul_host_dos_filename(native_relative, sizeof(native_relative), relative)) return;
    relative = native_relative;
    size_t relative_length = strlen(relative);
    char long_path[sizeof(process->image_path)];
    if (relative_length >= sizeof(long_path) - 3u) return;
    memcpy(long_path, path, 3u);
    for (size_t i = 0; i <= relative_length; ++i) long_path[3u + i] = dos_separator(relative[i]) ? '\\' : relative[i];
    for (const xxemul_win16 *parent = process->parent_task; parent; parent = parent->parent_task) {
#ifdef _WIN32
        if (equal_name(parent->image_long_path, long_path)) {
#else
        if (strcmp(parent->image_long_path, long_path) == 0) {
#endif
            memcpy(process->image_path, parent->image_path, strlen(parent->image_path) + 1u);
            return;
        }
    }

    const char *end = base + strlen(base);
    const char *dot = strrchr(base, '.');
    char stem[7], extension[4];
    size_t stem_length = short_name_part(stem, sizeof(stem), base, dot ? dot : end);
    if (!stem_length) { memcpy(stem, "_", 2u); stem_length = 1u; }
    short_name_part(extension, sizeof(extension), dot ? dot + 1u : end, end);

    char candidate[sizeof(process->image_path)];
    size_t directory_length = (size_t)(base - path), capacity = sizeof(candidate) - directory_length;
    memcpy(candidate, path, directory_length);
    /* Reserve a guest name for this executable without creating an entry on the host. */
    for (unsigned index = 1; index <= 9999u; ++index) {
        int prefix_limit = index < 10u ? 6 : index < 100u ? 5 : index < 1000u ? 4 : 3;
        int prefix = stem_length < (size_t)prefix_limit ? (int)stem_length : prefix_limit;
        int length = snprintf(candidate + directory_length, capacity, "%.*s~%u%s%s", prefix, stem, index,
                              *extension ? "." : "", extension);
        if (length < 0 || (size_t)length >= capacity) return;
        if (image_alias_owner(process->parent_task, candidate) ||
            xxemul_host_resolve_dos(root, candidate, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY) != 2u) continue;

        memcpy(process->image_long_path, long_path, strlen(long_path) + 1u);
        memcpy(process->image_path, candidate, directory_length + (size_t)length + 1u);
        return;
    }
}

xxemul_status xxemul_win16_start(xxemul_win16 *process, const char *path, const char *workdir, int argc, const char *const *argv)
{
    if (process->started) return XXEMUL_STATUS_INVALID_ARGUMENT;
    if (process->parent_task) {
        if (strlen(path) >= sizeof(process->image_path)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        memcpy(process->workdir, process->parent_task->workdir, strlen(process->parent_task->workdir) + 1u);
        memcpy(process->cwd, process->parent_task->cwd, sizeof(process->cwd));
        process->current_drive = process->parent_task->current_drive;
        set_image_path(process, path);
    } else {
        if (!xxemul_host_root_path(process->workdir, sizeof(process->workdir), workdir)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        process->current_drive = WIN16_BOOT_DRIVE;
        const char *base = path_basename(path);
        char guest_path[sizeof(process->image_path)];
        char native_base[sizeof(guest_path) - 3u];
        if (xxemul_host_dos_filename(native_base, sizeof(native_base), base)) base = native_base;
        if (!*base || strlen(base) + 4u > sizeof(guest_path)) return XXEMUL_STATUS_INVALID_ARGUMENT;
        snprintf(guest_path, sizeof(guest_path), "C:\\%s", base);
        set_image_path(process, guest_path);
        process->task_module = WIN16_FIRST_TASK_MODULE;
        process->next_task_module = WIN16_FIRST_TASK_MODULE + 1u;
    }

    uint8_t *psp = win16_slot_memory(process, WIN16_PSP_SLOT);
    uint8_t *environment = win16_slot_memory(process, WIN16_ENV_SLOT);
    memcpy(environment, "COMSPEC=C:\\COMMAND.COM\0PATH=C:\\\0TEMP=C:\\", sizeof("COMSPEC=C:\\COMMAND.COM\0PATH=C:\\\0TEMP=C:\\"));
    size_t environment_length = sizeof("COMSPEC=C:\\COMMAND.COM\0PATH=C:\\\0TEMP=C:\\");
    win16_put16(environment + environment_length + 1u, 1u);
    memcpy(environment + environment_length + 3u, process->image_path, strlen(process->image_path) + 1u);
    win16_put16(psp, 0x20cdu);
    win16_put16(psp + 0x2cu, win16_selector(WIN16_ENV_SLOT));
    memset(psp + 0x18u, 0xff, 20u);
    psp[0x18u] = 0u;
    psp[0x19u] = 1u;
    psp[0x1au] = 2u;
    win16_put16(psp + 0x32u, 20u);
    win16_put32(psp + 0x34u, far_pointer(win16_selector(WIN16_PSP_SLOT), 0x18u));
    size_t used = 0;
    for (int i = 1; i < argc; ++i) {
        char native_arg[127];
        const char *arg = argv[i];
        if (!arg) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (!process->parent_task && xxemul_host_dos_filename(native_arg, sizeof(native_arg), arg)) arg = native_arg;
        size_t length = strlen(arg);
        int quoted = !*arg || strpbrk(arg, " \t") != NULL;
        if (length + (quoted ? 2u : 0u) + (used ? 1u : 0u) > 126u - used) return XXEMUL_STATUS_INVALID_ARGUMENT;
        if (used) psp[0x81u + used++] = ' ';
        if (quoted) psp[0x81u + used++] = '"';
        memcpy(psp + 0x81u + used, arg, length);
        used += length;
        if (quoted) psp[0x81u + used++] = '"';
    }
    psp[0x80u] = (uint8_t)used;
    psp[0x81u + used] = 0u;
    process->command_offset = used ? 0x81u : 0x80u;
    process->dta = far_pointer(win16_selector(WIN16_PSP_SLOT), 0x80u);
    process->started = 1u;
    process->initial_event = 1u;
    process->current_cursor = 0x0280u;
    process->show_command = 1u;
    process->clock_start_ms = date_milliseconds();
    win16_link_library_data(process);
    return XXEMUL_STATUS_OK;
}

int xxemul_win16_get_dialog(const xxemul *emulator, xxemul_win16_dialog *dialog)
{
    const xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    if (!process || !dialog || !process->dialog_pending || process->dialog_response) return 0;
    *dialog = process->dialog;
    return 1;
}

int xxemul_win16_get_window(const xxemul *emulator, xxemul_win16_dialog *window)
{
    const xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    if (process && (!process->window_visible || !process->window_handle)) process = emulator->win16;
    if (!process || !window || !process->window_visible || !process->window_handle) return 0;
    memset(window, 0, sizeof(*window));
    snprintf(window->caption, sizeof(window->caption), "%.*s", (int)sizeof(window->caption) - 1, process->window.caption);
    memcpy(window->text, process->window.text, sizeof(window->text));
    return 1;
}

xxemul_status xxemul_win16_respond_dialog(xxemul *emulator, uint16_t button_id)
{
    xxemul_win16 *process = xxemul_win16_focused_task(emulator);
    if (!process || emulator->in_step || process->cpu->in_step || !process->dialog_pending || process->dialog_response ||
        button_id >= 32u || !(process->dialog.buttons & (UINT32_C(1) << button_id))) return XXEMUL_STATUS_INVALID_ARGUMENT;
    process->dialog_response = button_id;
    return XXEMUL_STATUS_OK;
}

static void set_register(xxemul_win16 *process, unsigned reg, uint16_t value)
{
    uint64_t *target = &process->cpu->x86.gpr[reg];
    *target = (*target & ~UINT64_C(0xffff)) | value;
}

static xxemul_status finish_task(xxemul_win16 *process, uint16_t code)
{
    process->exit_code = code;
    return XXEMUL_STATUS_HALTED;
}

static xxemul_status defer_task_exit(xxemul_win16 *process, xxemul_status status)
{
    if (status != XXEMUL_STATUS_HALTED || !process->child) return status;
    /* Leave this task at its exit instruction until its active child has finished. */
    process->exit_code = -1;
    process->child_schedule = WIN16_CHILD_RUNNING;
    return XXEMUL_STATUS_OK;
}

static uint8_t *stack_frame(const xxemul_win16 *process, unsigned length)
{
    return pointer_at(process, far_pointer(process->cpu->x86.segment[XXEMUL_X86_SS], (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP]), length, 0);
}

static xxemul_status api_return(xxemul_win16 *process, const uint8_t *frame, unsigned bytes, uint32_t value, int long_value, int init_task)
{
    uint16_t selector = win16_u16(frame + 2u), ip = win16_u16(frame);
    const uint8_t *descriptor = get_descriptor(process, selector);
    if (!descriptor || ip > win16_u16(descriptor) || !win16_load_register(process, XXEMUL_X86_CS, selector)) return XXEMUL_STATUS_ADDRESS_FAULT;
    unsigned sp = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP] + 4u + bytes;
    if (init_task) {
        /* InitTask leaves one zero saved BP just below the caller's stack. */
        sp -= 2u;
        win16_put16((uint8_t *)frame + 2u, 0u);
    }
    process->cpu->x86.ip = ip;
    set_register(process, XXEMUL_X86_RSP, (uint16_t)sp);
    set_register(process, XXEMUL_X86_RAX, (uint16_t)value);
    if (long_value) set_register(process, XXEMUL_X86_RDX, (uint16_t)(value >> 16u));
    return XXEMUL_STATUS_OK;
}

xxemul_status win16_library_api_return(xxemul_win16 *process, unsigned argument_bytes, uint16_t result)
{
    const uint8_t *frame = stack_frame(process, 4u + argument_bytes);
    return frame ? api_return(process, frame, argument_bytes, result, 0, 0) : XXEMUL_STATUS_ADDRESS_FAULT;
}

uint16_t win16_absolute_path_from(const xxemul_win16 *process, const char *path, const char *directory,
                                 char *absolute, size_t capacity)
{
    if (!process->started || !path || !*path || capacity < 4u) return 3u;
    unsigned base_drive = directory ? (unsigned)(directory[0] - 'A') : process->current_drive;
    unsigned drive = base_drive;
    if (path[1] == ':') {
        drive = upper((uint8_t)path[0]) - 'A';
        path += 2;
    } else if (dos_separator(path[0]) && dos_separator(path[1])) return 5u;
    if (!drive_root(process, drive)) return 15u;
    absolute[0] = (char)('A' + drive);
    absolute[1] = ':';
    absolute[2] = '\\';
    char *normalized = absolute + 3u;
    capacity -= 3u;

    size_t used = 0u;
    if (dos_separator(*path)) {
        while (dos_separator(*path)) ++path;
    } else {
        const char *cwd = directory && drive == base_drive ? directory + 3u : process->cwd[drive];
        used = strlen(cwd);
        if (used >= capacity) return 3u;
        memcpy(normalized, cwd, used);
    }
    while (*path) {
        const char *component = path;
        while (*path && !dos_separator(*path)) ++path;
        size_t length = (size_t)(path - component);
        while (dos_separator(*path)) ++path;
        if (length == 1u && component[0] == '.') continue;
        if (length == 2u && component[0] == '.' && component[1] == '.') {
            if (!used) return 5u;
            while (used && normalized[used - 1u] != '\\') --used;
            if (used) --used;
            continue;
        }
        if (used + (used ? 1u : 0u) + length >= capacity) return 3u;
        if (used) normalized[used++] = '\\';
        memcpy(normalized + used, component, length);
        used += length;
    }
    normalized[used] = '\0';
    return 0u;
}

uint16_t win16_absolute_path(const xxemul_win16 *process, const char *path, char *absolute, size_t capacity)
{
    return win16_absolute_path_from(process, path, NULL, absolute, capacity);
}

static uint16_t resolve_absolute_path(const xxemul_win16 *process, const char *normalized, char *host, size_t capacity, int mode)
{
    const xxemul_win16 *owner = image_alias_owner(process, normalized);
    return xxemul_host_resolve_dos(drive_root(process, (unsigned)(normalized[0] - 'A')),
                               owner ? owner->image_long_path : normalized, host, capacity, mode);
}

uint16_t win16_resolve_path(const xxemul_win16 *process, const char *path, char *host, size_t capacity, int mode)
{
    char normalized[WIN16_PATH_SIZE + 3u];
    uint16_t error = win16_absolute_path(process, path, normalized, sizeof(normalized));
    return error ? error : resolve_absolute_path(process, normalized, host, capacity, mode);
}

static const char *win16_temp_environment(const xxemul_win16 *process)
{
    uint16_t selector = win16_selector(WIN16_ENV_SLOT);
    const uint8_t *descriptor = get_descriptor(process, selector);
    if (!descriptor) return NULL;
    size_t remaining = 1u + win16_u16(descriptor);
    const char *entry = (const char *)pointer_at(process, far_pointer(selector, 0u), remaining, 0);
    while (entry && remaining && *entry) {
        const char *end = memchr(entry, 0, remaining);
        if (!end) break;
        size_t length = (size_t)(end - entry);
        if (length > 5u && upper((uint8_t)entry[0]) == 'T' && upper((uint8_t)entry[1]) == 'E' &&
            upper((uint8_t)entry[2]) == 'M' && upper((uint8_t)entry[3]) == 'P' && entry[4] == '=') return entry + 5u;
        remaining -= length + 1u;
        entry = end + 1u;
    }
    return NULL;
}

static xxemul_status win16_temp_file_name(const xxemul_win16 *process, const uint8_t *args, uint32_t *result)
{
    enum { FORCE_DRIVE = 0x80u, TEMP_NAME_CAPACITY = 144u };
    uint8_t drive = (uint8_t)win16_u16(args + 10u);
    uint32_t prefix_address = win16_u32(args + 6u);
    uint16_t unique = win16_u16(args + 4u);
    const char *prefix = prefix_address ? guest_string(process, prefix_address, NULL) : "";
    char directory[WIN16_PATH_SIZE + 3u], name[TEMP_NAME_CAPACITY], host[4096];
    if (!prefix) return XXEMUL_STATUS_ADDRESS_FAULT;
    for (size_t i = 0; i < 3u && prefix[i]; ++i)
        if ((uint8_t)prefix[i] < 32u || strchr("\\/:*?\"<>|. +,;=[]", prefix[i])) return XXEMUL_STATUS_OK;

    if (drive & FORCE_DRIVE) {
        unsigned letter = upper(drive & ~FORCE_DRIVE);
        char current[] = {(char)(letter ? letter : (unsigned)'A' + process->current_drive), ':', 0};
        if (win16_absolute_path(process, current, directory, sizeof(directory)) ||
            resolve_absolute_path(process, directory, host, sizeof(host), 2)) return XXEMUL_STATUS_OK;
    } else {
        const char *temp = win16_temp_environment(process);
        if (win16_absolute_path(process, temp, directory, sizeof(directory)) ||
            resolve_absolute_path(process, directory, host, sizeof(host), 2))
            memcpy(directory, "C:\\", sizeof("C:\\"));
    }

    uint16_t number = unique ? unique : (uint16_t)time(NULL);
    size_t length = strlen(directory);
    const char *separator = dos_separator(directory[length - 1u]) ? "" : "\\";
    for (unsigned attempt = 0; attempt < UINT16_MAX; ++attempt, ++number) {
        if (!number) number = 1u;
        int written = snprintf(name, sizeof(name), "%s%s~%.3s%04X.TMP", directory, separator, prefix, (unsigned)number);
        if (written < 0 || (size_t)written >= sizeof(name)) return XXEMUL_STATUS_OK;
        uint8_t *output = pointer_at(process, win16_u32(args), (size_t)written + 1u, 1);
        if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (!unique) {
            if (resolve_absolute_path(process, name, host, sizeof(host), 1)) {
                if (!resolve_absolute_path(process, name, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY)) continue;
                return XXEMUL_STATUS_OK;
            }
            if (xxemul_host_path_kind(host) > 0) continue;
            errno = 0;
            xx_io_device *file = xxemul_host_file_open(host, "w+bx");
            if (!file) {
                if (errno == EEXIST || xxemul_host_path_kind(host) > 0) continue;
                return XXEMUL_STATUS_OK;
            }
            if (xx_io_close(file)) {
                xxemul_host_file_remove(host);
                return XXEMUL_STATUS_OK;
            }
        }
        memcpy(output, name, (size_t)written + 1u);
        *result = number;
        break;
    }
    return XXEMUL_STATUS_OK;
}

static uint16_t make_guest_directory(const xxemul_win16 *process, const char *path)
{
    char host[4096], normalized[WIN16_PATH_SIZE + 3u];
    struct xxemul_fat *image;
    uint16_t error = win16_absolute_path(process, path, normalized, sizeof(normalized));
    if (error) return error;
    image = drive_image(process, (unsigned)(normalized[0] - 'A'));
    if (image) return win16_fat_error(xxemul_fat_mkdir(image, normalized + 3u));
    error = resolve_absolute_path(process, normalized, host, sizeof(host), 1);
    if (error) return error;
    return xxemul_host_directory_create(host) == 0 ? 0u : 5u;
}

static uint16_t remove_guest_directory(const xxemul_win16 *process, const char *path)
{
    char host[4096], normalized[WIN16_PATH_SIZE + 3u];
    struct xxemul_fat *image;
    uint16_t error = win16_absolute_path(process, path, normalized, sizeof(normalized));
    if (error) return error;
    const char *directory = normalized + 3u;
    if (equal_name(directory, process->cwd[normalized[0] - 'A'])) return 0x10u;
    if (!*directory) return 5u;
    image = drive_image(process, (unsigned)(normalized[0] - 'A'));
    if (image) return win16_fat_error(xxemul_fat_rmdir(image, directory));
    error = resolve_absolute_path(process, normalized, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY);
    if (error) return error == 2u ? 3u : error;
    if (xxemul_host_path_kind(host) != 2) return 5u;
    return xxemul_host_directory_remove(host) == 0 ? 0u : errno == ENOENT ? 3u : 5u;
}

static uint16_t open_host_file(xxemul_win16 *process, const char *path, const char *access, uint16_t *error)
{
    for (unsigned i = 3; i < WIN16_MAX_FILES; ++i) {
        if (!process->files[i]) {
            process->files[i] = xxemul_host_file_open(path, access);
            *error = process->files[i] ? 0u : 5u;
            return process->files[i] ? (uint16_t)i : UINT16_MAX;
        }
    }
    *error = 4u;
    return UINT16_MAX;
}

/* Store an already-open device in the Win16 file table, returning its handle. */
static uint16_t win16_store_file(xxemul_win16 *process, xx_io_device *io, uint16_t *error)
{
    for (unsigned i = 3; i < WIN16_MAX_FILES; ++i) {
        if (!process->files[i]) { process->files[i] = io; *error = 0u; return (uint16_t)i; }
    }
    *error = 4u;
    return UINT16_MAX;
}

static uint16_t open_file(xxemul_win16 *process, uint32_t name, uint16_t mode, int create, uint16_t *error)
{
    const char *guest = guest_string(process, name, NULL);
    char normalized[WIN16_PATH_SIZE + 3u], path[4096];
    *error = win16_absolute_path(process, guest, normalized, sizeof(normalized));
    if (*error) return UINT16_MAX;
    if ((!create && (mode & 3u) == 3u) || (create && (mode & ~UINT16_C(0x20)))) {
        *error = create ? 5u : 12u;
        return UINT16_MAX;
    }
    struct xxemul_fat *image = drive_image(process, (unsigned)(normalized[0] - 'A'));
    if (image) {
        xxemul_fat_file *fat_file = NULL;
        uint16_t ferr = xxemul_fat_file_open(image, normalized + 3u, win16_fat_open_flags(mode, create), &fat_file);
        if (ferr) { *error = win16_fat_error(ferr); return UINT16_MAX; }
        xx_io_device *io = xxemul_fat_file_as_io(fat_file);
        if (!io) { xxemul_fat_file_close(fat_file); *error = 4u; return UINT16_MAX; }
        uint16_t handle = win16_store_file(process, io, error);
        if (handle == UINT16_MAX) xx_io_close(io);
        return handle;
    }
    *error = resolve_absolute_path(process, normalized, path, sizeof(path), create);
    if (*error) return UINT16_MAX;
    const char *access = create ? "w+b" : (mode & 3u) == 0u ? "rb" : "r+b";
    return open_host_file(process, path, access, error);
}

static uint16_t close_file(xxemul_win16 *process, uint16_t handle)
{
    if (handle >= WIN16_MAX_FILES || !process->files[handle]) return UINT16_MAX;
    xx_io_device *file = process->files[handle];
    process->files[handle] = NULL;
    win16_selfload_file_closed(process, handle);
    return xx_io_close(file) == 0 ? 0u : UINT16_MAX;
}

xx_io_device *win16_create_output(xxemul_win16 *process, uint32_t name)
{
    uint16_t error;
    if (!guest_string(process, name, NULL)) return NULL;
    uint16_t handle = open_file(process, name, 0u, 1, &error);
    if (handle == UINT16_MAX) return NULL;
    xx_io_device *file = process->files[handle];
    process->files[handle] = NULL;
    return file;
}

static xxemul_status legacy_open_file(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    enum { PATH_LENGTH = 128, OFSTRUCT_PATH = 8, OFSTRUCT_SIZE = OFSTRUCT_PATH + PATH_LENGTH,
           OF_DELETE = 0x0200, OF_CREATE = 0x1000, OF_EXIST = 0x4000, OF_REOPEN = 0x8000 };
    uint32_t ofs_address = win16_u32(args + 2u);
    *value = UINT16_MAX;
    if (!ofs_address) return XXEMUL_STATUS_OK;
    uint8_t *ofs = pointer_at(process, ofs_address, OFSTRUCT_SIZE, 1);
    if (!ofs) return XXEMUL_STATUS_ADDRESS_FAULT;

    uint16_t style = win16_u16(args);
    const char *name;
    if (style & OF_REOPEN) {
        /* Read the last resolved guest filename before updating OFSTRUCT. */
        name = (const char *)ofs + OFSTRUCT_PATH;
        if (!memchr(name, '\0', PATH_LENGTH)) name = NULL;
    } else {
        name = guest_string(process, win16_u32(args + 6u), NULL);
        if (!name) return XXEMUL_STATUS_ADDRESS_FAULT;
    }
    unsigned allowed = 0x0073u | OF_DELETE | OF_CREATE | OF_EXIST | OF_REOPEN;
    unsigned operation = style & (OF_DELETE | OF_CREATE | OF_EXIST);
    char path[PATH_LENGTH], host[4096];
    uint16_t error = win16_absolute_path(process, name, path, sizeof(path));
    memset(ofs, 0, OFSTRUCT_SIZE);
    ofs[0] = OFSTRUCT_SIZE;
    if (!error) {
        ofs[1] = 1u;
        memcpy(ofs + OFSTRUCT_PATH, path, strlen(path) + 1u);
        if ((style & ~allowed) || (style & 3u) == 3u || (operation & (operation - 1u))) error = 1u;
        else error = resolve_absolute_path(process, path, host, sizeof(host), operation == OF_CREATE);
    }
    if (!error && operation == OF_DELETE) {
        if (xxemul_host_file_remove(host) == 0) *value = 1u;
        else error = 5u;
    } else if (!error) {
        const char *access = operation == OF_CREATE ? "w+b" : ((style & 3u) ? "r+b" : "rb");
        uint16_t handle = open_host_file(process, host, access, &error);
        if (!error) {
            if ((style & OF_EXIST) && close_file(process, handle) == UINT16_MAX) error = 5u;
            else *value = handle;
        }
    }
    win16_put16(ofs + 2u, error);
    return XXEMUL_STATUS_OK;
}

enum { LZ_BAD_INPUT = -1, LZ_BAD_OUTPUT = -2, LZ_READ_ERROR = -3, LZ_WRITE_ERROR = -4,
       LZ_MEMORY_ERROR = -5, LZ_UNKNOWN_ALGORITHM = -8 };

static int32_t copy_szdd_file(xx_io_device *source, xx_io_device *destination, size_t output_size)
{
    enum { MAX_SZDD_BYTES = 64 * 1024 * 1024 };
    int64_t cursor = xx_io_tell(source), size = xx_io_size(source);
    if (cursor < 0 || size < cursor) return LZ_READ_ERROR;
    if (output_size > MAX_SZDD_BYTES || size - cursor > MAX_SZDD_BYTES) return LZ_MEMORY_ERROR;
    if (!output_size) return 0;
    size_t input_size = (size_t)(size - cursor);
    if (!input_size) return LZ_READ_ERROR;
    uint8_t *input = malloc(input_size), *output = malloc(output_size);
    int32_t result = LZ_MEMORY_ERROR;
    if (input && output) {
        if (xx_io_read(source, input, input_size) != (ssize_t)input_size ||
            !xx_mscompress_lzss_decode(input, input_size, output, output_size, 16u, NULL)) result = LZ_READ_ERROR;
        else if (xx_io_write(destination, output, output_size) != (ssize_t)output_size) result = LZ_WRITE_ERROR;
        else result = (int32_t)output_size;
    }
    free(input);
    free(output);
    return result;
}

static int32_t copy_lz_file(xxemul_win16 *process, uint16_t source_handle, uint16_t destination_handle)
{
    xx_io_device *source = source_handle < WIN16_MAX_FILES ? process->files[source_handle] : NULL;
    xx_io_device *destination = destination_handle < WIN16_MAX_FILES ? process->files[destination_handle] : NULL;
    if (!source) return LZ_BAD_INPUT;
    if (!destination || source == destination) return LZ_BAD_OUTPUT;

    uint8_t header[14], buffer[8192];
    ssize_t count = xx_io_read(source, header, sizeof(header));
    if (count < 0) return LZ_READ_ERROR;
    if (count >= 8 && !memcmp(header, "SZDD\x88\xf0\x27\x33", 8u)) {
        if (count != (ssize_t)sizeof(header)) return LZ_READ_ERROR;
        if (header[8] != 'A') return LZ_UNKNOWN_ALGORITHM;
        return copy_szdd_file(source, destination, win16_u32(header + 10u));
    }

    if (count && xx_io_write(destination, header, (size_t)count) != count) return LZ_WRITE_ERROR;
    int32_t copied = (int32_t)count;
    while ((count = xx_io_read(source, buffer, sizeof(buffer))) > 0) {
        if (count > INT32_MAX - copied || xx_io_write(destination, buffer, (size_t)count) != count) return LZ_WRITE_ERROR;
        copied += (int32_t)count;
    }
    return count < 0 ? LZ_READ_ERROR : copied;
}

static uint32_t file_transfer(xxemul_win16 *process, uint16_t handle, uint32_t address, uint32_t count, int write)
{
    xx_io_device *file = handle < WIN16_MAX_FILES ? process->files[handle] : NULL;
    if (!count) return write && (!file || xx_io_resize(file, xx_io_tell(file)) != 0) ? UINT32_MAX : 0u;
    if (count > INT32_MAX) return UINT32_MAX;
    uint8_t *data = pointer_at(process, address, count, !write);
    if (!data) return UINT32_MAX;
    if (write && (handle == 1u || handle == 2u)) return xxemul_emit_output(process->cpu, handle, data, count) ? count : UINT32_MAX;
    if (!file) return UINT32_MAX;
    ssize_t actual = write ? xx_io_write(file, data, count) : xx_io_read(file, data, count);
    return actual >= 0 ? (uint32_t)actual : UINT32_MAX;
}

static uint32_t seek_file(xxemul_win16 *process, uint16_t handle, uint32_t offset, uint16_t origin)
{
    xx_io_device *file = handle < WIN16_MAX_FILES ? process->files[handle] : NULL;
    int from = origin == 0u ? SEEK_SET : origin == 1u ? SEEK_CUR : SEEK_END;
    if (!file || origin > 2u || xx_io_seek64(file, (int32_t)offset, from) != 0) return UINT32_MAX;
    int64_t result = xx_io_tell(file);
    return result < 0 || result > INT32_MAX ? UINT32_MAX : (uint32_t)result;
}

/* Programs compare handles with 32 as signed words, so these stay positive. */
enum { KERNEL_MODULE = 0x7f01, USER_MODULE = 0x7f02, GDI_MODULE = 0x7f03, DDEML_MODULE = 0x7f04, VER_MODULE = 0x7f05,
       WING_MODULE = 0x7f06, MMSYSTEM_MODULE = 0x7f07, LAST_BUILTIN_MODULE = MMSYSTEM_MODULE };

static const win16_library *library_from_handle(const xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return NULL;
    for (const win16_library *library = process->libraries; library; library = library->next)
        if (library->segment_count && win16_library_instance(library) == handle) return library;
    return NULL;
}

const win16_resources *win16_module_resources(const xxemul_win16 *process, uint16_t module)
{
    const win16_library *library = library_from_handle(process, module);
    if (library) return library->resources;
    return module == win16_selector(process->instance_slot) && process->resource_status == XXEMUL_STATUS_OK ?
           process->resources : NULL;
}

static int library_owns_slot(const xxemul_win16 *process, unsigned slot)
{
    for (const win16_library *library = process->libraries; library; library = library->next)
        if (slot - library->first_slot < library->segment_count) return 1;
    return 0;
}

const xxemul_win16 *win16_first_task(const xxemul_win16 *task)
{
    while (task->parent_task) task = task->parent_task;
    return task;
}

static const xxemul_win16 *module_task_from_handle(const xxemul_win16 *process, uint16_t handle)
{
    if (handle < WIN16_FIRST_TASK_MODULE || handle > WIN16_LAST_TASK_MODULE) return NULL;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL)
        if (task->task_module == handle) return task;
    return NULL;
}

static int task_module_matches(const xxemul_win16 *task, const char *base)
{
    return equal_name(base, path_basename(task->image_path)) ||
           (*task->image_long_path && equal_name(base, path_basename(task->image_long_path))) ||
           (*task->module_name && equal_name(base, task->module_name));
}

/* Libraries a program loads by name. A copy among the program's files comes first. */
static uint16_t builtin_library(const char *path)
{
    enum { FILE_NOT_FOUND = 2 };
    const char *name = path ? path_basename(path) : "";
    if (equal_name(name, "WING") || equal_name(name, "WING.DLL")) return WING_MODULE;
    if (equal_name(name, "MMSYSTEM") || equal_name(name, "MMSYSTEM.DLL")) return MMSYSTEM_MODULE;
    return FILE_NOT_FOUND;
}

static uint16_t module_handle(const xxemul_win16 *process, uint32_t address)
{
    uint16_t instance = win16_selector(process->instance_slot);
    if (!(address >> 16u)) {
        if (!address || address == instance || address == win16_selector(WIN16_PSP_SLOT)) return instance;
        return (address >= KERNEL_MODULE && address <= LAST_BUILTIN_MODULE) ||
               library_from_handle(process, (uint16_t)address) ||
               module_task_from_handle(process, (uint16_t)address) ? (uint16_t)address : 0u;
    }
    const char *name = guest_string(process, address, NULL);
    if (!name) return 0u;
    const char *base = path_basename(name);
    if (equal_name(base, "KERNEL") || equal_name(base, "KERNEL.EXE") || equal_name(base, "KRNL386.EXE") || equal_name(base, "KRNL286.EXE")) return KERNEL_MODULE;
    if (equal_name(base, "USER") || equal_name(base, "USER.EXE")) return USER_MODULE;
    if (equal_name(base, "GDI") || equal_name(base, "GDI.EXE")) return GDI_MODULE;
    if (equal_name(base, "DDEML") || equal_name(base, "DDEML.DLL")) return DDEML_MODULE;
    if (equal_name(base, "VER") || equal_name(base, "VER.DLL")) return VER_MODULE;
    for (const win16_library *library = process->libraries; library; library = library->next)
        if (library->segment_count &&
            (equal_name(base, library->name) || equal_name(base, path_basename(library->path))))
            return win16_library_instance(library);
    if (task_module_matches(process, base)) return instance;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL)
        if (task != process && task_module_matches(task, base)) return task->task_module;
    return 0u;
}

static uint16_t module_usage(const xxemul_win16 *process, uint16_t handle)
{
    if (handle >= KERNEL_MODULE && handle <= LAST_BUILTIN_MODULE) return 1u;
    const win16_library *library = library_from_handle(process, handle);
    if (library) {
        if (library->state != WIN16_LIBRARY_INITIALIZED && library->state != WIN16_LIBRARY_INITIALIZING) return 0u;
        return library->imported && library->load_count < UINT16_MAX ?
               (uint16_t)(library->load_count + 1u) : library->load_count;
    }
    const xxemul_win16 *owner = handle == win16_selector(process->instance_slot) ? process :
                               module_task_from_handle(process, handle);
    if (!owner) return 0u;
    uint16_t count = 0u;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (equal_name(task->image_path, owner->image_path) ||
            (*task->image_long_path && equal_name(task->image_long_path, owner->image_long_path))) ++count;
    }
    return count;
}

static uint16_t window_task(const xxemul_win16 *process, uint16_t window)
{
    if (!window) return 0u;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL) {
        if (window == task->window_handle || win16_resource_window_exists(task, window)) return win16_task_handle(task);
    }
    return 0u;
}

static unsigned task_count(const xxemul_win16 *process)
{
    unsigned count = 0u;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL)
        ++count;
    return count;
}

static const xxemul_win16 *task_from_handle(const xxemul_win16 *process, uint16_t handle)
{
    if (!handle) return NULL;
    for (const xxemul_win16 *task = win16_first_task(process); task; task = task->child ? task->child->win16 : NULL)
        if (handle == win16_task_handle(task)) return task;
    return NULL;
}

static xxemul_status task_entry(const xxemul_win16 *process, uint32_t address, int first, uint32_t *value)
{
    enum { TASKENTRY_SIZE = 40, TASKENTRY_NAME = 26, TASKENTRY_NAME_LENGTH = 8, TASKENTRY_NEXT = 38 };
    if (!address) return XXEMUL_STATUS_OK;
    const uint8_t *header = pointer_at(process, address, 4u, 0);
    if (!header) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win16_u32(header) < TASKENTRY_SIZE) return XXEMUL_STATUS_OK;
    uint8_t *entry = pointer_at(process, address, TASKENTRY_SIZE, 1);
    if (!entry) return XXEMUL_STATUS_ADDRESS_FAULT;

    const xxemul_win16 *task = first ? win16_first_task(process) : task_from_handle(process, win16_u16(entry + TASKENTRY_NEXT));
    if (!task) return XXEMUL_STATUS_OK;

    memset(entry + 4u, 0, TASKENTRY_SIZE - 4u);
    uint16_t instance = task == process ? win16_selector(task->instance_slot) : task->task_module;
    uint16_t stack_pointer = (uint16_t)task->cpu->x86.gpr[XXEMUL_X86_RSP];
    uint16_t stack_low = task->stack_top > task->stack_size ? task->stack_top - task->stack_size : 0;
    win16_put16(entry + 4u, win16_task_handle(task));
    if (task->parent_task) win16_put16(entry + 6u, win16_task_handle(task->parent_task));
    win16_put16(entry + 8u, instance);
    win16_put16(entry + 10u, instance);
    win16_put16(entry + 12u, task->cpu->x86.segment[XXEMUL_X86_SS]);
    win16_put16(entry + 14u, stack_pointer);
    win16_put16(entry + 16u, stack_low);
    win16_put16(entry + 18u, stack_pointer < task->stack_top ? stack_pointer : task->stack_top);
    win16_put16(entry + 20u, task->stack_top);
    /* The scheduler has no guest event-queue handle. The PSP starts at offset zero. */
    const char *name = *task->module_name ? task->module_name : path_basename(task->image_path);
    for (unsigned index = 0u; index < TASKENTRY_NAME_LENGTH && name[index] && name[index] != '.'; ++index)
        entry[TASKENTRY_NAME + index] = (uint8_t)upper((uint8_t)name[index]);
    if (task->child) win16_put16(entry + TASKENTRY_NEXT, win16_task_handle(task->child->win16));
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

struct win16_property {
    struct win16_property *next;
    uint16_t window, atom, value;
    char name[256];
};

enum { WIN16_ADD_ATOM = 268, WIN16_DELETE_ATOM = 269, WIN16_GET_ATOM_NAME = 271,
       WIN16_STRING_ATOM_BASE = 0xc000, WIN16_STRING_ATOM_COUNT = 0x4000 };

static xxemul_win16 *desktop_task(xxemul_win16 *process)
{
    while (process->parent_task) process = process->parent_task;
    return process;
}

uint64_t win16_next_window_order(xxemul_win16 *process)
{
    xxemul_win16 *desktop = desktop_task(process);
    desktop->next_window_order += WIN16_WINDOW_ORDER_SPAN;
    return desktop->next_window_order;
}

static xxemul_status register_window_message(xxemul_win16 *process, uint32_t address, uint32_t *value)
{
    enum { REGISTERED_MESSAGE_BASE = 0xc000u, REGISTERED_MESSAGE_LIMIT = 0x4000u };
    if (!address) return XXEMUL_STATUS_OK;
    size_t length;
    const char *name = guest_string(process, address, &length);
    if (!name) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!length || length > 255u) return XXEMUL_STATUS_OK;

    xxemul_win16 *owner = desktop_task(process);
    size_t count = owner->registered_window_message_count;
    for (size_t i = 0u; i < count; ++i) {
        if (equal_name(owner->registered_window_messages[i], name)) {
            *value = REGISTERED_MESSAGE_BASE + (uint32_t)i;
            return XXEMUL_STATUS_OK;
        }
    }
    if (count == REGISTERED_MESSAGE_LIMIT) return XXEMUL_STATUS_OK;
    if (count == owner->registered_window_message_capacity) {
        size_t capacity = count ? count * 2u : 8u;
        char **names = realloc(owner->registered_window_messages, capacity * sizeof(*names));
        if (!names) return XXEMUL_STATUS_OK;
        owner->registered_window_messages = names;
        owner->registered_window_message_capacity = capacity;
    }
    char *copy = malloc(length + 1u);
    if (!copy) return XXEMUL_STATUS_OK;
    memcpy(copy, name, length + 1u);
    owner->registered_window_messages[count] = copy;
    owner->registered_window_message_count = count + 1u;
    *value = REGISTERED_MESSAGE_BASE + (uint32_t)count;
    return XXEMUL_STATUS_OK;
}

static struct win16_atom *global_atom_entry(xxemul_win16 *owner, uint16_t atom)
{
    if (atom < WIN16_STRING_ATOM_BASE) return NULL;
    size_t index = (size_t)(atom - WIN16_STRING_ATOM_BASE);
    if (index >= owner->global_atom_capacity || !owner->global_atoms[index].name) return NULL;
    return &owner->global_atoms[index];
}

static xxemul_status global_atom_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value)
{
    xxemul_win16 *owner = desktop_task(process);
    if (ordinal == WIN16_DELETE_ATOM) {
        struct win16_atom *entry = global_atom_entry(owner, win16_u16(args));
        if (entry && !--entry->references) {
            free(entry->name);
            *entry = (struct win16_atom){0};
        }
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == WIN16_GET_ATOM_NAME) {
        int16_t capacity = (int16_t)win16_u16(args);
        uint16_t atom = win16_u16(args + 6u);
        if (!atom || capacity <= 0) return XXEMUL_STATUS_OK;
        char number[8];
        const char *name = NULL;
        if (atom < WIN16_STRING_ATOM_BASE) {
            snprintf(number, sizeof(number), "#%u", (unsigned)atom);
            name = number;
        } else {
            struct win16_atom *entry = global_atom_entry(owner, atom);
            if (entry) name = entry->name;
        }
        if (!name) return XXEMUL_STATUS_OK;
        size_t length = strlen(name);
        if (length >= (size_t)capacity) length = (size_t)capacity - 1u;
        uint8_t *output = win16_guest_pointer(process, win16_u32(args + 2u), length + 1u, 1);
        if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
        memcpy(output, name, length);
        output[length] = 0;
        *value = (uint32_t)length;
        return XXEMUL_STATUS_OK;
    }

    uint32_t address = win16_u32(args);
    if (!(address >> 16u)) {
        if (address < WIN16_STRING_ATOM_BASE) *value = address;
        return XXEMUL_STATUS_OK;
    }
    size_t length;
    const char *name = guest_string(process, address, &length);
    if (!name) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (!length || length > 255u) return XXEMUL_STATUS_OK;
    if (*name == '#' && length > 1u && strspn(name + 1u, "0123456789") == length - 1u) {
        unsigned long integer = strtoul(name + 1u, NULL, 10);
        if (integer < WIN16_STRING_ATOM_BASE) *value = (uint32_t)integer;
        return XXEMUL_STATUS_OK;
    }

    size_t free_slot = owner->global_atom_capacity;
    for (size_t i = 0; i < owner->global_atom_capacity; ++i) {
        struct win16_atom *entry = &owner->global_atoms[i];
        if (!entry->name) {
            if (free_slot == owner->global_atom_capacity) free_slot = i;
        } else if (equal_name(entry->name, name)) {
            if (ordinal == WIN16_ADD_ATOM) {
                if (entry->references == UINT32_MAX) return XXEMUL_STATUS_OK;
                ++entry->references;
            }
            *value = (uint32_t)(WIN16_STRING_ATOM_BASE + i);
            return XXEMUL_STATUS_OK;
        }
    }
    if (ordinal != WIN16_ADD_ATOM || free_slot == WIN16_STRING_ATOM_COUNT) return XXEMUL_STATUS_OK;
    if (free_slot == owner->global_atom_capacity) {
        size_t capacity = free_slot ? free_slot * 2u : 16u;
        struct win16_atom *table = realloc(owner->global_atoms, capacity * sizeof(*table));
        if (!table) return XXEMUL_STATUS_OK;
        memset(table + free_slot, 0, (capacity - free_slot) * sizeof(*table));
        owner->global_atoms = table;
        owner->global_atom_capacity = capacity;
    }
    char *copy = malloc(length + 1u);
    if (!copy) return XXEMUL_STATUS_OK;
    memcpy(copy, name, length + 1u);
    owner->global_atoms[free_slot] = (struct win16_atom){copy, 1u};
    *value = (uint32_t)(WIN16_STRING_ATOM_BASE + free_slot);
    return XXEMUL_STATUS_OK;
}

void win16_clear_window_properties(xxemul_win16 *process)
{
    while (process->window_properties) {
        struct win16_property *next = process->window_properties->next;
        free(process->window_properties);
        process->window_properties = next;
    }
}

void win16_clear_window_state_for(xxemul_win16 *process, uint16_t handle)
{
    win16_discard_window_timers(process, handle);
    if (process->window_active == handle) process->window_active = 0u;
    if (process->flash_window == handle) process->flash_window = 0u;
    if (process->caret.window == handle) process->caret.window = 0u;
    if (process->clipboard_owner == handle) process->clipboard_owner = 0u;
    if (process->clipboard_window == handle) process->clipboard_open = 0u;
    if (process->window_focus == handle) process->window_focus = 0u;
    if (process->window_capture == handle) process->window_capture = 0u;
    win16_release_menus(process, handle);
    win16_release_scrollbars(process, handle);
    win16_gdi_discard_window(process, handle);
    struct win16_property **link = &process->window_properties;
    while (*link) {
        struct win16_property *entry = *link;
        if (entry->window == handle) {
            *link = entry->next;
            free(entry);
        } else link = &entry->next;
    }
}

static uint16_t window_property(xxemul_win16 *process, enum win16_api operation, const uint8_t *args)
{
    unsigned value_size = operation == API_SET_PROP ? 2u : 0u;
    uint16_t window = win16_u16(args + 4u + value_size);
    if (!window || (window != process->window_handle && !win16_resource_window_exists(process, window))) return 0u;
    uint32_t key = win16_u32(args + value_size);
    const char *name = NULL;
    size_t length = 0;
    uint16_t atom = 0u;
    if (key >> 16u) {
        name = guest_string(process, key, &length);
        if (!name || !length || length > 255u) return 0u;
    } else if (!(atom = (uint16_t)key)) return 0u;

    struct win16_property **link = &process->window_properties;
    unsigned count = 0;
    while (*link) {
        struct win16_property *entry = *link;
        if (entry->window == window && entry->atom == atom && (!name || equal_name(name, entry->name))) break;
        link = &(*link)->next;
        ++count;
    }
    if (operation == API_SET_PROP) {
        if (!*link) {
            if (count >= 128u || !(*link = calloc(1u, sizeof(**link)))) return 0u;
            (*link)->window = window;
            (*link)->atom = atom;
            if (name) memcpy((*link)->name, name, length + 1u);
        }
        (*link)->value = win16_u16(args);
        return 1u;
    }
    if (!*link) return 0u;
    struct win16_property *property = *link;
    uint16_t value = property->value;
    if (operation == API_REMOVE_PROP) {
        *link = property->next;
        free(property);
    }
    return value;
}

enum { WIN16_WS_VISIBLE = 0x10000000, WIN16_WS_MINIMIZE = 0x20000000, WIN16_WS_MAXIMIZE = 0x01000000 };

static uint32_t proc_address(xxemul_win16 *process, uint16_t handle, uint32_t argument)
{
    const char *name = (argument >> 16u) ? guest_string(process, argument, NULL) : "";
    uint16_t ordinal = (argument >> 16u) ? 0u : (uint16_t)argument;
    uint16_t selector, offset;
    if (!name) return 0u;
    uint32_t selfload_entry;
    if (handle == win16_selfload_module(process) && handle) return win16_selfload_entry(process, handle, ordinal);
    if (win16_selfload_import(process, handle, ordinal, name, &selfload_entry)) return selfload_entry;
    const win16_library *library = library_from_handle(process, handle);
    if (library)
        return library->state == WIN16_LIBRARY_INITIALIZED ? win16_library_export(library, name, ordinal) : 0u;
    static const char *const builtins[] = {"KERNEL", "USER", "GDI", "DDEML", "VER", "WING", "MMSYSTEM"};
    const char *module = handle >= KERNEL_MODULE && handle <= LAST_BUILTIN_MODULE ? builtins[handle - KERNEL_MODULE] : NULL;
    if (!module) return 0u;
    if (!find_api(module, name, ordinal) &&
        (handle != KERNEL_MODULE ||
         (ordinal != 113u && ordinal != 114u && ordinal != 174u && ordinal != 178u && !equal_name(name, "__A000H") && !equal_name(name, "__AHSHIFT") &&
          !equal_name(name, "__AHINCR") && !equal_name(name, "__WINFLAGS")))) return 0u;
    if (!win16_bind_import(process, module, name, ordinal, &selector, &offset)) return 0u;
    return far_pointer(selector, offset);
}

static uint32_t make_proc_instance(xxemul_win16 *process, uint32_t function, uint16_t instance)
{
    const uint8_t *code = get_descriptor(process, (uint16_t)(function >> 16u));
    if (!instance) instance = process->cpu->x86.segment[XXEMUL_X86_DS];
    const uint8_t *data = get_descriptor(process, instance);
    if (!code || !(code[5] & 8u) || (uint16_t)function > win16_u16(code) || !data || (data[5] & 8u)) return 0u;
    for (size_t i = 0; i < process->instance_prologue_count; ++i) {
        /* Native Win16 neutralizes this part of an EXE export. Skip it in
           the instance thunk so direct calls retain their original prologue. */
        if (process->instance_prologues[i] == function) {
            function += 3u;
            break;
        }
    }
    for (unsigned i = 0; i < WIN16_PROC_THUNK_COUNT; ++i) {
        if (process->proc_thunks[i]) continue;
        uint16_t offset = (uint16_t)(WIN16_PROC_THUNK_BASE + i * WIN16_PROC_THUNK_SIZE);
        uint8_t *thunk = win16_slot_memory(process, WIN16_GATE_SLOT) + offset;
        thunk[0] = 0xb8; /* mov ax, instance data selector */
        win16_put16(thunk + 1u, instance);
        thunk[3] = 0xea; /* jmp far guest procedure */
        win16_put32(thunk + 4u, function);
        process->proc_thunks[i] = 1u;
        return far_pointer(win16_selector(WIN16_GATE_SLOT), offset);
    }
    return 0u;
}

static void free_proc_instance(xxemul_win16 *process, uint32_t thunk)
{
    unsigned offset = (uint16_t)thunk;
    if ((thunk >> 16u) != win16_selector(WIN16_GATE_SLOT) || offset < WIN16_PROC_THUNK_BASE) return;
    unsigned entry = offset - WIN16_PROC_THUNK_BASE;
    if (entry % WIN16_PROC_THUNK_SIZE || entry / WIN16_PROC_THUNK_SIZE >= WIN16_PROC_THUNK_COUNT) return;
    process->proc_thunks[entry / WIN16_PROC_THUNK_SIZE] = 0u;
    memset(win16_slot_memory(process, WIN16_GATE_SLOT) + offset, 0xcc, WIN16_PROC_THUNK_SIZE);
}

static int local_clock(struct tm *local, long *nanoseconds)
{
    struct timespec now;
    if (timespec_get(&now, TIME_UTC) != TIME_UTC) return 0;
    time_t timestamp = now.tv_sec;
#if defined(_WIN32)
    if (localtime_s(local, &timestamp)) return 0;
#else
    if (!localtime_r(&timestamp, local)) return 0;
#endif
    *nanoseconds = now.tv_nsec;
    return 1;
}

static int dos_clock(uint16_t action, uint16_t *ax, uint16_t *cx, uint16_t *dx)
{
    struct tm local;
    long nanoseconds;
    if (!local_clock(&local, &nanoseconds)) return 0;
    if (action == 0x2au) {
        *ax = (uint16_t)((*ax & 0xff00u) | (unsigned)local.tm_wday);
        *cx = (uint16_t)(1900 + local.tm_year);
        *dx = (uint16_t)(((unsigned)(1 + local.tm_mon) << 8u) | (unsigned)local.tm_mday);
    } else {
        *cx = (uint16_t)(((unsigned)local.tm_hour << 8u) | (unsigned)local.tm_min);
        *dx = (uint16_t)(((unsigned)local.tm_sec << 8u) | (unsigned)(nanoseconds / 10000000L));
    }
    return 1;
}

static xxemul_status bios_clock_read(xxemul_win16 *process, xxemul_x86_state *state)
{
    struct tm local;
    long nanoseconds;
    if (!local_clock(&local, &nanoseconds)) return XXEMUL_STATUS_IO_ERROR;
    uint32_t day = ((uint32_t)(local.tm_year + 1900) << 9u) | (uint32_t)local.tm_yday;
    unsigned midnight = process->bios_clock_day && day > process->bios_clock_day;
    process->bios_clock_day = day;
    uint64_t seconds = (uint64_t)local.tm_hour * 3600u + (uint64_t)local.tm_min * 60u + (uint64_t)local.tm_sec;
    uint64_t ms = seconds * 1000u + (uint64_t)nanoseconds / 1000000u;
    if (ms >= UINT64_C(86400000)) ms = UINT64_C(86399999);
    uint32_t ticks = (uint32_t)(ms * UINT64_C(0x1800b0) / UINT64_C(86400000));
    set_register(process, XXEMUL_X86_RAX, (uint16_t)midnight);
    set_register(process, XXEMUL_X86_RCX, (uint16_t)(ticks >> 16u));
    set_register(process, XXEMUL_X86_RDX, (uint16_t)ticks);
    state->flags &= ~UINT64_C(1);
    return XXEMUL_STATUS_OK;
}

static uint16_t win16_bios_extended_memory(const xxemul_win16 *process)
{
    /* Protected-mode selectors use a separate arena from the emulated BIOS memory profile. */
    enum { WIN16_BIOS_MEMORY_SLOTS = 32 };
    size_t bytes = (process->first_dynamic_slot + WIN16_BIOS_MEMORY_SLOTS) * (size_t)WIN16_SEGMENT_SIZE;
    return xxemul_bios_extended_memory_kib(bytes);
}

int xxemul_win16_cmos_io(xxemul_win16 *process, uint16_t port, int input, uint8_t *value)
{
    if (!input && port == 0x70u) {
        /* Bit 7 is the NMI mask, outside the CMOS register address. */
        process->cmos_index = *value & 0x7fu;
        return 1;
    }
    if (!input || port != 0x71u || (process->cmos_index != 0x17u && process->cmos_index != 0x18u)) return 0;
    uint16_t extended_kib = win16_bios_extended_memory(process);
    *value = process->cmos_index == 0x17u ? (uint8_t)extended_kib : (uint8_t)(extended_kib >> 8u);
    return 1;
}

static void dos_extended_error(xxemul_win16 *process, uint16_t cx)
{
    uint16_t class_action;
    uint8_t locus = 1u; /* Unknown. */
    switch (process->dos_error) {
        case 0u: class_action = 0u; locus = 0u; break;
        case 1u: case 6u: class_action = 0x0704u; break; /* Application error, abort. */
        case 2u: case 3u: case 15u: case 18u:
            class_action = 0x0803u; locus = 2u; break; /* Not found, ask user, disk. */
        case 5u: class_action = 0x0303u; break; /* Authorization, ask user. */
        case 8u: class_action = 0x0104u; locus = 5u; break; /* Out of resources, abort, memory. */
        default: class_action = 0x0d04u; break; /* Unknown error, abort. */
    }
    set_register(process, XXEMUL_X86_RBX, class_action);
    set_register(process, XXEMUL_X86_RCX, (uint16_t)((uint16_t)locus << 8u) | (cx & 0x00ffu));
}

struct win16_fcb_input {
    const xxemul_win16 *process;
    uint16_t segment, offset;
};

static xxemul_status read_win16_fcb_byte(void *context, size_t offset, uint8_t *byte)
{
    const struct win16_fcb_input *input = context;
    if (offset > (size_t)UINT16_MAX - input->offset) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint8_t *source = pointer_at(input->process, far_pointer(input->segment, (uint16_t)(input->offset + offset)), 1u, 0);
    if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
    *byte = *source;
    return XXEMUL_STATUS_OK;
}

static xxemul_status parse_dos_fcb(xxemul_win16 *process)
{
    xxemul_x86_state *state = &process->cpu->x86;
    struct win16_fcb_input input = {process, state->segment[XXEMUL_X86_DS], (uint16_t)state->gpr[XXEMUL_X86_RSI]};
    uint16_t di = (uint16_t)state->gpr[XXEMUL_X86_RDI];
    uint8_t fcb[16], result;
    size_t consumed;
    uint8_t *destination = pointer_at(process, far_pointer(state->segment[XXEMUL_X86_ES], di), sizeof(fcb), 1);
    if (!destination) return XXEMUL_STATUS_ADDRESS_FAULT;
    memcpy(fcb, destination, sizeof(fcb));
    xxemul_status status = xxemul_dos_fcb_parse(read_win16_fcb_byte, &input, (uint8_t)state->gpr[XXEMUL_X86_RAX], fcb, &consumed, &result);
    if (status != XXEMUL_STATUS_OK) return status;
    memcpy(destination, fcb, sizeof(fcb));
    set_register(process, XXEMUL_X86_RSI, (uint16_t)(input.offset + consumed));
    state->gpr[XXEMUL_X86_RAX] = (state->gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xff)) | result;
    return XXEMUL_STATUS_OK;
}

static xxemul_status dos_service(xxemul_win16 *process)
{
    xxemul_x86_state *state = &process->cpu->x86;
    uint16_t ax = (uint16_t)state->gpr[XXEMUL_X86_RAX], action = ax >> 8u;
    uint16_t bx = (uint16_t)state->gpr[XXEMUL_X86_RBX], cx = (uint16_t)state->gpr[XXEMUL_X86_RCX], dx = (uint16_t)state->gpr[XXEMUL_X86_RDX];
    uint32_t ds_dx = far_pointer(state->segment[XXEMUL_X86_DS], dx);
    uint16_t result = 0u, error = 5u;
    switch (action) {
        case 0x00: return finish_task(process, 0u);
        case 0x0e: {
            unsigned drive = (uint8_t)dx;
            if (drive_root(process, drive)) process->current_drive = (uint8_t)drive;
            unsigned limit = WIN16_DRIVE_COUNT;
            while (limit > WIN16_BOOT_DRIVE + 1u && !drive_root(process, limit - 1u)) --limit;
            result = (uint16_t)((ax & 0xff00u) | limit);
            break;
        }
        case 0x19: result = process->current_drive; break;
        case 0x1a:
            if (!pointer_at(process, ds_dx, 1u, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
            process->dta = ds_dx;
            result = ax;
            break;
        case 0x25: {
            const uint8_t *descriptor = get_descriptor(process, state->segment[XXEMUL_X86_DS]);
            if (ds_dx && (!descriptor || !(descriptor[5] & 8u) || dx > win16_u16(descriptor))) result = UINT16_MAX;
            else process->dos_vectors[ax & 0xffu] = ds_dx;
            break;
        }
        case 0x29: return parse_dos_fcb(process);
        case 0x2a: case 0x2c:
            if (!dos_clock(action, &ax, &cx, &dx)) return XXEMUL_STATUS_IO_ERROR;
            result = ax;
            set_register(process, XXEMUL_X86_RCX, cx);
            set_register(process, XXEMUL_X86_RDX, dx);
            break;
        case 0x2f:
            if (!win16_load_register(process, XXEMUL_X86_ES, (uint16_t)(process->dta >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
            set_register(process, XXEMUL_X86_RBX, (uint16_t)process->dta);
            result = ax;
            break;
        case 0x30: result = win16_versions[process->profile].dos_version; set_register(process, XXEMUL_X86_RBX, 0u); break;
        case 0x33:
            if ((uint8_t)ax != 5u) {
                snprintf(process->error, sizeof(process->error), "Unsupported Win16 DOS service AX=%04X", (unsigned)ax);
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            set_register(process, XXEMUL_X86_RDX, (uint16_t)((dx & 0xff00u) | 3u)); /* C is the boot drive. */
            result = ax;
            break;
        case 0x35: {
            uint32_t vector = process->dos_vectors[ax & 0xffu];
            /* EMS detection reads the vector segment at offset 0Ah for a driver signature. */
            if (!vector && (uint8_t)ax == 0x67u)
                vector = far_pointer(win16_selector(WIN16_GATE_SLOT), WIN16_UNHOOKED_EMS_GATE);
            if (!win16_load_register(process, XXEMUL_X86_ES, (uint16_t)(vector >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
            set_register(process, XXEMUL_X86_RBX, (uint16_t)vector);
            break;
        }
        case 0x36: {
            unsigned drive = (uint8_t)dx ? (unsigned)(uint8_t)dx - 1u : process->current_drive;
            const char *root = drive_root(process, drive);
            uint16_t available, total;
            if (!root || !xxemul_host_dos_drive_space(root, &available, &total)) {
                result = UINT16_MAX;
                error = 0u;
                break;
            }
            result = 8u;
            set_register(process, XXEMUL_X86_RBX, available);
            set_register(process, XXEMUL_X86_RCX, 512u);
            set_register(process, XXEMUL_X86_RDX, total);
            break;
        }
        case 0x39:
            error = make_guest_directory(process, guest_string(process, ds_dx, NULL));
            result = error ? UINT16_MAX : 0u;
            break;
        case 0x3a:
            error = remove_guest_directory(process, guest_string(process, ds_dx, NULL));
            result = error ? UINT16_MAX : 0u;
            break;
        case 0x3b: {
            const char *directory = guest_string(process, ds_dx, NULL);
            char host[4096], normalized[WIN16_PATH_SIZE + 3u];
            error = win16_absolute_path(process, directory, normalized, sizeof(normalized));
            if (!error) error = resolve_absolute_path(process, normalized, host, sizeof(host), 2);
            if (error) result = UINT16_MAX;
            else memcpy(process->cwd[normalized[0] - 'A'], normalized + 3u, strlen(normalized + 3u) + 1u);
            break;
        }
        case 0x3c: result = open_file(process, ds_dx, cx, 1, &error); break;
        case 0x3d: result = open_file(process, ds_dx, ax & 0xffu, 0, &error); break;
        case 0x3e: error = 6u; result = close_file(process, bx); break;
        case 0x3f: result = (uint16_t)file_transfer(process, bx, ds_dx, cx, 0); break;
        case 0x40: result = (uint16_t)file_transfer(process, bx, ds_dx, cx, 1); break;
        case 0x41: {
            char host[4096], normalized[WIN16_PATH_SIZE + 3u];
            struct xxemul_fat *image = NULL;
            error = win16_absolute_path(process, guest_string(process, ds_dx, NULL), normalized, sizeof(normalized));
            if (!error && (image = drive_image(process, (unsigned)(normalized[0] - 'A'))) != NULL) {
                error = win16_fat_error(xxemul_fat_unlink(image, normalized + 3u));
            } else if (!error) {
                error = resolve_absolute_path(process, normalized, host, sizeof(host), 0);
                if (!error && xxemul_host_file_remove(host) != 0) error = 5u;
            }
            result = error ? UINT16_MAX : 0u;
            break;
        }
        case 0x42: {
            uint32_t position = seek_file(process, bx, (uint32_t)cx << 16u | dx, ax & 0xffu);
            error = 6u;
            if (position != UINT32_MAX) set_register(process, XXEMUL_X86_RDX, (uint16_t)(position >> 16u));
            result = (uint16_t)position;
            if (position != UINT32_MAX) error = 0u;
            break;
        }
        case 0x43: {
            unsigned subfunction = ax & 0xffu;
            if (subfunction > 1u) { error = 1u; result = UINT16_MAX; break; }
            char absolute[WIN16_PATH_SIZE + 3u], host[4096];
            struct xxemul_fat *image = NULL;
            error = win16_absolute_path(process, guest_string(process, ds_dx, NULL), absolute, sizeof(absolute));
            if (!error && !absolute[3]) {
                /* The virtual drive root is a directory and has no writable DOS entry. */
                if (subfunction) error = 5u;
                else cx = 0x10u;
            } else if (!error && (image = drive_image(process, (unsigned)(absolute[0] - 'A'))) != NULL) {
                if (subfunction) {
                    error = win16_fat_error(xxemul_fat_set_attributes(image, absolute + 3u, (uint16_t)(cx & 0x27u)));
                } else {
                    uint16_t attrs = 0u;
                    error = win16_fat_error(xxemul_fat_get_attributes(image, absolute + 3u, &attrs));
                    if (!error) cx = attrs;
                }
            } else if (!error) {
                error = resolve_absolute_path(process, absolute, host, sizeof(host), XXEMUL_HOST_RESOLVE_ENTRY);
                if (!error && !xxemul_host_file_dos_attributes(host, &cx, subfunction == 1u)) error = 5u;
            }
            if (!error && !subfunction) set_register(process, XXEMUL_X86_RCX, cx);
            result = error ? UINT16_MAX : 0u;
            break;
        }
        case 0x44: {
            unsigned subfunction = ax & 0xffu;
            result = ax;
            if (subfunction == 0u) {
                if (bx <= 2u) set_register(process, XXEMUL_X86_RDX, 0x80d3u);
                else if (bx < WIN16_MAX_FILES && process->files[bx]) set_register(process, XXEMUL_X86_RDX, 2u);
                else { error = 6u; result = UINT16_MAX; }
            } else if (subfunction == 8u || subfunction == 9u) {
                unsigned drive = (uint8_t)bx ? (unsigned)(uint8_t)bx - 1u : process->current_drive;
                if (!drive_root(process, drive)) { error = 15u; result = UINT16_MAX; }
                else if (subfunction == 8u) result = 1u;
                else set_register(process, XXEMUL_X86_RDX, 0u);
            } else { error = 1u; result = UINT16_MAX; }
            break;
        }
        case 0x47: {
            unsigned drive = (uint8_t)dx ? (unsigned)(uint8_t)dx - 1u : process->current_drive;
            if (!drive_root(process, drive)) { error = 15u; result = UINT16_MAX; break; }
            size_t length = strlen(process->cwd[drive]) + 1u;
            uint8_t *target = pointer_at(process, far_pointer(state->segment[XXEMUL_X86_DS], (uint16_t)state->gpr[XXEMUL_X86_RSI]), length, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(target, process->cwd[drive], length);
            result = 0x0100u;
            break;
        }
        case 0x4c: return finish_task(process, ax & 0xffu);
        case 0x4e: case 0x4f: {
            uint8_t *dta = pointer_at(process, process->dta, 43u, 1);
            if (!dta) return XXEMUL_STATUS_ADDRESS_FAULT;
            error = action == 0x4eu ? win16_find_first(process, guest_string(process, ds_dx, NULL), cx, dta) :
                    win16_find_next(process, dta);
            result = error ? UINT16_MAX : 0u;
            break;
        }
        case 0x51: case 0x62: set_register(process, XXEMUL_X86_RBX, win16_selector(WIN16_PSP_SLOT)); break;
        case 0x56: {
            uint32_t es_di = far_pointer(state->segment[XXEMUL_X86_ES], (uint16_t)state->gpr[XXEMUL_X86_RDI]);
            char source[4096], target[4096];
            char source_path[WIN16_PATH_SIZE + 3u], target_path[WIN16_PATH_SIZE + 3u];
            struct xxemul_fat *image = NULL;
            error = win16_absolute_path(process, guest_string(process, ds_dx, NULL), source_path, sizeof(source_path));
            if (!error) error = win16_absolute_path(process, guest_string(process, es_di, NULL), target_path, sizeof(target_path));
            if (!error && source_path[0] != target_path[0]) error = 17u;
            if (!error && (image = drive_image(process, (unsigned)(source_path[0] - 'A'))) != NULL) {
                error = win16_fat_error(xxemul_fat_rename(image, source_path + 3u, target_path + 3u));
            } else if (!error) {
                error = resolve_absolute_path(process, source_path, source, sizeof(source), 0);
                if (!error) error = resolve_absolute_path(process, target_path, target, sizeof(target), 1);
                if (!error && (xxemul_host_path_kind(target) != 0 || xxemul_host_file_rename(source, target) != 0)) error = 5u;
            }
            result = error ? UINT16_MAX : 0u;
            break;
        }
        case 0x57: {
            unsigned subfunction = ax & 0xffu;
            xx_io_device *file = bx < WIN16_MAX_FILES ? process->files[bx] : NULL;
            if (subfunction > 1u) error = 1u;
            else if (!file) error = 6u;
            else if (xx_io_file_dos_timestamp(file, &dx, &cx, subfunction == 1u)) error = 0u;
            if (!error && !subfunction) {
                set_register(process, XXEMUL_X86_RCX, cx);
                set_register(process, XXEMUL_X86_RDX, dx);
            }
            result = error ? UINT16_MAX : 0u;
            break;
        }
        case 0x59:
            /* The DOS handler accepts this query without consulting AL or BX. */
            dos_extended_error(process, cx);
            result = process->dos_error;
            break;
        case 0x68: {
            xx_io_device *file = bx < WIN16_MAX_FILES ? process->files[bx] : NULL;
            if (!file) { error = 6u; result = UINT16_MAX; }
            else if (!xx_io_file_flush(file)) { error = 5u; result = UINT16_MAX; }
            else result = ax;
            break;
        }
        default:
            snprintf(process->error, sizeof(process->error), "Unsupported Win16 DOS service AH=%02X", (unsigned)action);
            return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    int failed = result == UINT16_MAX && error;
    if (action != 0x59u) process->dos_error = failed ? error : 0u;
    state->flags = (state->flags & ~UINT64_C(1)) | (failed ? 1u : 0u);
    set_register(process, XXEMUL_X86_RAX, failed ? error : result);
    return XXEMUL_STATUS_OK;
}

static xxemul_status message_box(xxemul_win16 *process, const uint8_t *args, uint32_t *value)
{
    if (process->dialog_pending && process->dialog_response) {
        *value = process->dialog_response;
        process->dialog_pending = 0u;
        process->dialog_response = 0u;
        return XXEMUL_STATUS_OK;
    }
    if (process->dialog_pending) return XXEMUL_STATUS_INPUT_REQUIRED;
    static const uint8_t buttons[][3] = { {1, 0, 0}, {1, 2, 0}, {3, 4, 5}, {6, 7, 2}, {6, 7, 0}, {4, 2, 0} };
    uint16_t mode = win16_u16(args);
    unsigned type = mode & 0xfu, default_index = (mode >> 8u) & 3u;
    if (type >= sizeof(buttons) / sizeof(*buttons)) {
        snprintf(process->error, sizeof(process->error), "Unsupported Win16 MessageBox style %04X", (unsigned)mode);
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    uint32_t caption_address = win16_u32(args + 2u), text_address = win16_u32(args + 6u);
    const char *caption = caption_address ? guest_string(process, caption_address, NULL) : "Error";
    const char *text = text_address ? guest_string(process, text_address, NULL) : "";
    if (!caption || !text) return XXEMUL_STATUS_ADDRESS_FAULT;
    memset(&process->dialog, 0, sizeof(process->dialog));
    snprintf(process->dialog.caption, sizeof(process->dialog.caption), "%s", caption);
    snprintf(process->dialog.text, sizeof(process->dialog.text), "%s", text);
    for (unsigned i = 0; i < 3u && buttons[type][i]; ++i) process->dialog.buttons |= UINT32_C(1) << buttons[type][i];
    process->dialog.default_button = default_index < 3u && buttons[type][default_index] ? buttons[type][default_index] : buttons[type][0];
    process->dialog_pending = 1u;
    return XXEMUL_STATUS_INPUT_REQUIRED;
}

int win16_dynamic_slot_available(const xxemul_win16 *process, unsigned slot)
{
    unsigned index = slot - process->first_dynamic_slot;
    return index < WIN16_DYNAMIC_SEGMENTS && !process->discarded_globals[index] &&
           !process->selector_aliases[slot] && !get_descriptor(process, win16_selector(slot));
}

static unsigned free_dynamic_slot(const xxemul_win16 *process)
{
    for (unsigned i = 0; i < WIN16_DYNAMIC_SEGMENTS; ++i) {
        unsigned slot = process->first_dynamic_slot + i;
        if (win16_dynamic_slot_available(process, slot)) return slot;
    }
    return 0u;
}

static int alias_selector(const xxemul_win16 *process, uint16_t selector)
{
    unsigned slot = selector >> 3u;
    return !(selector & 4u) && slot < WIN16_GDT_SLOTS && process->selector_aliases[slot];
}

static const uint8_t *guest_alias_source(const xxemul_win16 *process, uint16_t selector)
{
    const uint8_t *descriptor = get_descriptor(process, selector);
    if (!descriptor) return NULL;
    uint32_t base = descriptor_base(descriptor);
    return base >= WIN16_PSP_SLOT * WIN16_SEGMENT_SIZE && (uint64_t)base + win16_u16(descriptor) < process->cpu->region_size ? descriptor : NULL;
}

static uint16_t alloc_selector(xxemul_win16 *process, uint16_t source)
{
    const uint8_t *descriptor = source ? guest_alias_source(process, source) : NULL;
    if (source && !descriptor) return 0u;
    unsigned slot = free_dynamic_slot(process);
    if (!slot) return 0u;
    process->selector_aliases[slot] = 1u;
    if (descriptor) memcpy(descriptor_slot(process, slot), descriptor, 8u);
    return win16_selector(slot);
}

static void release_aliases_for_slot(xxemul_win16 *process, unsigned slot, uint32_t limit)
{
    for (unsigned i = 0; i < WIN16_DYNAMIC_SEGMENTS; ++i) {
        unsigned alias = process->first_dynamic_slot + i;
        if (!process->selector_aliases[alias]) continue;
        uint8_t *descriptor = descriptor_slot(process, alias);
        uint32_t base = descriptor_base(descriptor);
        if ((descriptor[5] & 0x80u) && base / WIN16_SEGMENT_SIZE == slot &&
            (base % WIN16_SEGMENT_SIZE) + win16_u16(descriptor) >= limit) memset(descriptor, 0, 8u);
    }
}

enum { GLOBAL_MOVEABLE = 0x0002, GLOBAL_ZERO_INIT = 0x0040, GLOBAL_MODIFY = 0x0080 };
enum { GLOBAL_DISCARDED_DATA = 1, GLOBAL_DISCARDED_CODE };

static int discarded_global(const xxemul_win16 *process, uint16_t handle)
{
    handle = win16_selfload_global_selector(process, handle);
    unsigned slot = handle >> 3u;
    unsigned index = slot - process->first_dynamic_slot;
    return index < WIN16_DYNAMIC_SEGMENTS && handle == win16_selector(slot) && process->discarded_globals[index];
}

/* Mark a contiguous run as one block. NE huge pointers carry into the next selector by __AHINCR. */
static void set_huge_block(xxemul_win16 *process, unsigned slot, uint32_t size)
{
    unsigned first = slot - process->first_dynamic_slot;
    unsigned segments = (size - 1u) / WIN16_SEGMENT_SIZE + 1u;
    for (unsigned part = 0u; part < segments; ++part) {
        uint32_t left = size - part * WIN16_SEGMENT_SIZE;
        win16_set_descriptor(process, slot + part, left < WIN16_SEGMENT_SIZE ? left : WIN16_SEGMENT_SIZE, 0);
        process->loaded_resources[first + part].owner = (uint16_t)(first + 1u);
        process->loaded_resources[first + part].segments = 0u;
    }
    process->loaded_resources[first].segments = (uint16_t)segments;
    process->loaded_resources[first].huge_size = size;
}

static uint16_t huge_alloc(xxemul_win16 *process, uint32_t size)
{
    if (size > (uint32_t)WIN16_SEGMENT_SIZE * WIN16_DYNAMIC_SEGMENTS) return 0u;
    unsigned segments = (size - 1u) / WIN16_SEGMENT_SIZE + 1u, run = 0u;
    for (unsigned index = 0u; index < WIN16_DYNAMIC_SEGMENTS; ++index) {
        unsigned slot = process->first_dynamic_slot + index;
        run = win16_dynamic_slot_available(process, slot) ? run + 1u : 0u;
        if (run != segments) continue;
        slot -= segments - 1u;
        memset(win16_slot_memory(process, slot), 0, size);
        set_huge_block(process, slot, size);
        return win16_selector(slot);
    }
    return 0u;
}

static uint16_t global_alloc(xxemul_win16 *process, uint32_t size, uint16_t flags)
{
    if (!size && !(flags & GLOBAL_MOVEABLE)) return 0u;
    if (size > WIN16_SEGMENT_SIZE) return huge_alloc(process, size);
    unsigned slot = free_dynamic_slot(process);
    if (!slot) return 0u;
    if (size) {
        memset(win16_slot_memory(process, slot), 0, size);
        win16_set_descriptor(process, slot, size, 0);
    } else {
        /* Reserve the handle without making its selector usable until data is allocated. */
        process->discarded_globals[slot - process->first_dynamic_slot] = GLOBAL_DISCARDED_DATA;
    }
    return win16_selfload_register_global(process, win16_selector(slot), (flags & GLOBAL_MOVEABLE) != 0u);
}

uint32_t win16_selfload_allocate(xxemul_win16 *process, uint16_t flags, uint16_t size, uint16_t shift)
{
    if (!process->selfload || shift > 16u || size > (WIN16_SEGMENT_SIZE >> shift)) return 0u;
    uint32_t length = (uint32_t)size << shift;
    uint16_t handle = global_alloc(process, length, flags & 0x0010u ? GLOBAL_MOVEABLE : 0u);
    if (!handle) return 0u;
    if (!(flags & 1u)) {
        unsigned slot = handle >> 3u;
        if (length) win16_set_descriptor(process, slot, length, 1);
        else process->discarded_globals[slot - process->first_dynamic_slot] = GLOBAL_DISCARDED_CODE;
    }
    return length ? far_pointer(win16_selfload_global_selector(process, handle), handle) : far_pointer(handle, 0u);
}

static void release_global_slot(xxemul_win16 *process, unsigned slot)
{
    release_aliases_for_slot(process, slot, 0u);
    win16_set_descriptor(process, slot, 0u, 0);
    process->segment_locks[slot] = 0u;
    (void)win16_selfload_register_global(process, win16_selector(slot), 0);
    if (slot - process->first_dynamic_slot < WIN16_DYNAMIC_SEGMENTS) {
        unsigned resource = slot - process->first_dynamic_slot;
        process->discarded_globals[resource] = 0u;
        memset(&process->loaded_resources[resource], 0, sizeof(process->loaded_resources[resource]));
    }
}

static void release_resource_slots(xxemul_win16 *process, unsigned slot, unsigned segments)
{
    for (unsigned index = 0; index < segments; ++index) release_global_slot(process, slot + index);
}

uint16_t win16_global_allocate(xxemul_win16 *process, uint32_t size)
{
    return global_alloc(process, size, 0u);
}

void win16_global_release(xxemul_win16 *process, uint16_t handle)
{
    unsigned slot = handle >> 3u, resource = slot - process->first_dynamic_slot;
    if (resource >= WIN16_DYNAMIC_SEGMENTS) return;
    unsigned segments = process->loaded_resources[resource].segments;
    release_resource_slots(process, slot, segments ? segments : 1u);
}

void win16_unload_module_resources(xxemul_win16 *process, uint16_t module)
{
    for (unsigned index = 0u; index < WIN16_DYNAMIC_SEGMENTS; ++index)
        if (process->loaded_resources[index].segments && process->loaded_resources[index].module == module)
            release_resource_slots(process, process->first_dynamic_slot + index, process->loaded_resources[index].segments);
}

static uint16_t load_image_resource(xxemul_win16 *process, uint16_t module, uint16_t resource)
{
    size_t size = 0u;
    const uint8_t *bytes = win16_resource_data(win16_module_resources(process, module), resource, &size, NULL);
    if (!bytes || !size || size > (size_t)WIN16_SEGMENT_SIZE * WIN16_DYNAMIC_SEGMENTS) return 0u;
    for (unsigned index = 0; index < WIN16_DYNAMIC_SEGMENTS; ++index) {
        if (process->loaded_resources[index].resource == resource && process->loaded_resources[index].module == module) {
            if (process->loaded_resources[index].references == UINT16_MAX) return 0u;
            ++process->loaded_resources[index].references;
            return win16_selector(process->first_dynamic_slot + index);
        }
    }
    unsigned segments = (unsigned)((size - 1u) / WIN16_SEGMENT_SIZE) + 1u;
    unsigned run = 0u;
    for (unsigned index = 0; index < WIN16_DYNAMIC_SEGMENTS; ++index) {
        unsigned slot = process->first_dynamic_slot + index;
        if (!win16_dynamic_slot_available(process, slot)) {
            run = 0u;
            continue;
        }
        if (++run != segments) continue;

        /* NE huge pointers carry into the next selector by __AHINCR. */
        unsigned first = index + 1u - segments;
        for (unsigned part = 0; part < segments; ++part) {
            unsigned current = process->first_dynamic_slot + first + part;
            size_t chunk = size < WIN16_SEGMENT_SIZE ? size : WIN16_SEGMENT_SIZE;
            memcpy(win16_slot_memory(process, current), bytes, chunk);
            win16_set_descriptor(process, current, (uint32_t)chunk, 0);
            process->loaded_resources[first + part].owner = (uint16_t)(first + 1u);
            bytes += chunk;
            size -= chunk;
        }
        process->loaded_resources[first].resource = resource;
        process->loaded_resources[first].module = module;
        process->loaded_resources[first].references = 1u;
        process->loaded_resources[first].segments = (uint16_t)segments;
        return win16_selector(process->first_dynamic_slot + first);
    }
    return 0u;
}

static uint16_t free_image_resource(xxemul_win16 *process, uint16_t handle)
{
    unsigned slot = handle >> 3u;
    unsigned index = slot - process->first_dynamic_slot;
    if (index >= WIN16_DYNAMIC_SEGMENTS || handle != win16_selector(slot) ||
        !process->loaded_resources[index].references) return 1u;
    if (!--process->loaded_resources[index].references)
        release_resource_slots(process, slot, process->loaded_resources[index].segments);
    return 0u;
}

static uint16_t access_image_resource(xxemul_win16 *process, uint16_t module, uint32_t offset)
{
    char host[4096];
    const win16_library *library = library_from_handle(process, module);
    if (win16_resolve_path(process, library ? library->path : process->image_path, host, sizeof(host), 0))
        return UINT16_MAX;
    uint16_t error;
    uint16_t handle = open_host_file(process, host, "rb", &error);
    if (handle == UINT16_MAX || seek_file(process, handle, offset, 0u) != UINT32_MAX) return handle;
    close_file(process, handle);
    return UINT16_MAX;
}

const uint8_t *win16_global_bytes(const xxemul_win16 *process, uint16_t handle, size_t *length)
{
    const uint8_t *descriptor = alias_selector(process, handle) ? NULL : get_descriptor(process, handle);
    if (!descriptor || process->segment_locks[handle >> 3u] == UINT8_MAX) return NULL;
    *length = 1u + win16_u16(descriptor);
    return pointer_at(process, far_pointer(handle, 0u), *length, 0);
}

static uint16_t global_realloc(xxemul_win16 *process, uint16_t handle, uint32_t size, uint16_t flags);

enum {
    LOCAL_MOVEABLE = 0x0002, LOCAL_ZERO_INIT = 0x0040, LOCAL_MODIFY = 0x0080,
    LOCAL_DISCARDABLE = 0x0f00, LOCAL_DISCARDED = 0x4000, LOCAL_MAX_LOCKS = 0xfe
};

typedef struct win16_local_arena {
    struct win16_local_block **blocks;
    uint16_t *start, *limit, *next, *next_handle;
    uint16_t selector;
    uint8_t growable;
} win16_local_arena;

static win16_local_arena local_arena_for(xxemul_win16 *process, uint16_t requested_selector)
{
    uint16_t selector = requested_selector ? requested_selector : process->cpu->x86.segment[XXEMUL_X86_DS];
    for (win16_library *library = process->libraries; library; library = library->next) {
        if (selector && library->data_selector == selector)
            return (win16_local_arena){&library->local_blocks, &library->heap_start, &library->heap_limit,
                                       &library->local_next, &library->next_local_handle, selector, 0u};
    }
    uint16_t instance = win16_selector(process->instance_slot);
    if (requested_selector && requested_selector != instance) return (win16_local_arena){0};
    return (win16_local_arena){&process->local_blocks, &process->heap_start, &process->heap_limit,
                               &process->local_next, &process->next_local_handle, instance, 1u};
}

static uint16_t local_init(const xxemul_win16 *process, const win16_local_arena *arena, uint16_t first, uint16_t last)
{
    const uint8_t *descriptor = arena->selector ? get_descriptor(process, arena->selector) : NULL;
    if (!descriptor) return 0u;
    uint16_t limit = win16_u16(descriptor);
    if (!first) {
        /* With zero start the third argument is a heap size, measured back from the segment end. */
        if (!last || last >= limit) return 0u;
        first = limit - last;
        if (first < *arena->start) first = *arena->start;
        last = limit;
    }
    if (first >= last || last > limit) return 0u;
    if (first == *arena->start && last == *arena->limit) return 1u;
    if (first < *arena->next) return 0u;
    *arena->start = *arena->next = first;
    *arena->limit = last;
    return 1u;
}

static struct win16_local_block **local_handle_link(const win16_local_arena *arena, uint16_t handle)
{
    struct win16_local_block **link = arena->blocks;
    while (*link && (*link)->handle != handle) link = &(*link)->next;
    return link;
}

static uint16_t new_movable_local_handle(const win16_local_arena *arena)
{
    /* A fixed handle is a four-byte-aligned near pointer. Movable handles use the other Win16 tag. */
    uint16_t first = *arena->next_handle | 2u, handle = first;
    do {
        if (!*local_handle_link(arena, handle)) {
            *arena->next_handle = (uint16_t)(handle + 4u);
            return handle;
        }
        handle = (uint16_t)(handle + 4u);
    } while (handle != first);
    return 0u;
}

static struct win16_local_block **local_gap(const win16_local_arena *arena, uint16_t bytes, unsigned *address)
{
    unsigned at = ((unsigned)*arena->start + 3u) & ~3u;
    struct win16_local_block **link = arena->blocks;
    while (*link) {
        const struct win16_local_block *block = *link;
        if (at + bytes <= block->address) break;
        unsigned end = (unsigned)block->address + block->size;
        if (end > at) at = (end + 3u) & ~3u;
        link = &(*link)->next;
    }
    *address = at;
    return link;
}

static uint8_t *local_heap_memory(xxemul_win16 *process, const win16_local_arena *arena, unsigned at, uint16_t bytes)
{
    unsigned end = at + bytes;
    if (!at || end >= WIN16_SEGMENT_SIZE) return NULL;
    if (end > *arena->limit) {
        if (!arena->growable) return NULL;
        const uint8_t *descriptor = get_descriptor(process, arena->selector);
        if (!descriptor || *arena->limit != win16_u16(descriptor)) return NULL;
        /* Grow the DGROUP arena without moving its existing near allocations or stack. */
        unsigned capacity = (end + 1u + 0xfffu) & ~0xfffu;
        if (!global_realloc(process, arena->selector, capacity, 0x0040u)) return NULL;
        *arena->limit = (uint16_t)(capacity - 1u);
    }
    uint8_t *memory = pointer_at(process, far_pointer(arena->selector, (uint16_t)at), bytes, 1);
    if (memory && end > *arena->next) *arena->next = (uint16_t)end;
    return memory;
}

static uint16_t local_alloc(xxemul_win16 *process, const win16_local_arena *arena, uint16_t bytes, uint16_t flags)
{
    int movable = (flags & LOCAL_MOVEABLE) != 0u;
    if (!*arena->start || (!bytes && !movable)) return 0u;
    unsigned at = 0u;
    struct win16_local_block **link = bytes ? local_gap(arena, bytes, &at) : arena->blocks;
    uint16_t handle = movable ? new_movable_local_handle(arena) : (uint16_t)at;
    if (!handle) return 0u;
    struct win16_local_block *block = malloc(sizeof(*block));
    if (!block) return 0u;
    if (bytes) {
        uint8_t *memory = local_heap_memory(process, arena, at, bytes);
        if (!memory) { free(block); return 0u; }
        if (flags & LOCAL_ZERO_INIT) memset(memory, 0, bytes);
    }
    *block = (struct win16_local_block){*link, handle, (uint16_t)at, bytes,
                                       (uint16_t)(movable ? flags & LOCAL_DISCARDABLE : 0u), 0u};
    *link = block;
    return handle;
}

static uint16_t local_free(const win16_local_arena *arena, uint16_t handle)
{
    struct win16_local_block **link = local_handle_link(arena, handle);
    if (!*link || (*link)->locks) return handle;
    struct win16_local_block *block = *link;
    *link = block->next;
    free(block);
    return 0u;
}

static uint16_t local_realloc(xxemul_win16 *process, const win16_local_arena *arena,
                              uint16_t handle, uint16_t bytes, uint16_t flags)
{
    struct win16_local_block **link = local_handle_link(arena, handle);
    struct win16_local_block *block = *link;
    if (!block) return 0u;
    int movable = (handle & 2u) != 0u;
    if (flags & LOCAL_MODIFY) {
        if (flags & LOCAL_MOVEABLE) return 0u;
        if (movable) block->attributes = flags & LOCAL_DISCARDABLE;
        return handle;
    }
    if (!bytes) {
        if (block->locks || (flags && !(flags & LOCAL_MOVEABLE))) return 0u;
        if (movable && (flags & LOCAL_MOVEABLE)) {
            *link = block->next;
            block->address = block->size = 0u;
            block->next = *arena->blocks;
            *arena->blocks = block;
            return handle;
        }
        return local_free(arena, handle);
    }

    uint16_t old_size = block->size;
    unsigned at = block->address;
    if (old_size && bytes <= old_size) {
        block->size = bytes;
        return handle;
    }
    if (old_size && (!block->next || at + bytes <= block->next->address)) {
        uint8_t *memory = local_heap_memory(process, arena, at, bytes);
        if (memory) {
            if (flags & LOCAL_ZERO_INIT) memset(memory + old_size, 0, bytes - old_size);
            block->size = bytes;
            return handle;
        }
    }
    if (!(flags & LOCAL_MOVEABLE) && (!movable || block->locks)) return 0u;

    /* Include this object's old space in the gap search. Restore the list if the move cannot happen. */
    *link = block->next;
    struct win16_local_block **destination = local_gap(arena, bytes, &at);
    uint8_t *memory = local_heap_memory(process, arena, at, bytes);
    if (!memory) {
        *link = block;
        return 0u;
    }
    if (old_size) memmove(memory, win16_slot_memory(process, arena->selector >> 3u) + block->address, old_size);
    if (flags & LOCAL_ZERO_INIT) memset(memory + old_size, 0, bytes - old_size);
    block->address = (uint16_t)at;
    block->size = bytes;
    if (!movable) block->handle = block->address;
    block->next = *destination;
    *destination = block;
    return block->handle;
}

/* Resize a block that spans selectors before or after the call. New bytes are always zero. */
static uint16_t huge_realloc(xxemul_win16 *process, uint16_t handle, uint32_t size)
{
    if (!size || size > (uint32_t)WIN16_SEGMENT_SIZE * WIN16_DYNAMIC_SEGMENTS) return 0u;
    unsigned slot = handle >> 3u, resource = slot - process->first_dynamic_slot;
    uint32_t previous = process->loaded_resources[resource].huge_size;
    if (!previous) previous = 1u + win16_u16(get_descriptor(process, handle));
    unsigned held = (previous - 1u) / WIN16_SEGMENT_SIZE + 1u, needed = (size - 1u) / WIN16_SEGMENT_SIZE + 1u;
    unsigned available = held;
    while (available < needed && win16_dynamic_slot_available(process, slot + available)) ++available;
    if (available < needed) {
        uint16_t moved = global_alloc(process, size, GLOBAL_MOVEABLE);
        if (!moved) return 0u;
        memcpy(win16_slot_memory(process, moved >> 3u), win16_slot_memory(process, slot), previous < size ? previous : size);
        release_resource_slots(process, slot, held);
        return moved;
    }
    if (size > previous) memset(win16_slot_memory(process, slot) + previous, 0, size - previous);
    for (unsigned part = needed; part < held; ++part) release_global_slot(process, slot + part);
    if (size > WIN16_SEGMENT_SIZE) set_huge_block(process, slot, size);
    else {
        memset(&process->loaded_resources[resource], 0, sizeof(process->loaded_resources[resource]));
        win16_set_descriptor(process, slot, size, 0);
    }
    for (unsigned reg = 0; reg < XXEMUL_X86_SEGMENT_COUNT; ++reg) {
        uint16_t selector = process->cpu->x86.segment[reg];
        if (((unsigned)selector >> 3u) - slot < held) (void)win16_load_register(process, reg, selector);
    }
    return handle;
}

static uint16_t global_realloc(xxemul_win16 *process, uint16_t handle, uint32_t size, uint16_t flags)
{
    unsigned slot = handle >> 3u;
    if (discarded_global(process, handle)) {
        if (flags & GLOBAL_MODIFY) return handle;
        if (!size) return flags & GLOBAL_MOVEABLE ? handle : 0u;
        if (size > WIN16_SEGMENT_SIZE) return 0u;
        memset(win16_slot_memory(process, slot), 0, size);
        unsigned index = slot - process->first_dynamic_slot;
        win16_set_descriptor(process, slot, size, process->discarded_globals[index] == GLOBAL_DISCARDED_CODE);
        process->discarded_globals[index] = 0u;
        return handle;
    }
    const uint8_t *descriptor = get_descriptor(process, handle);
    if (!descriptor || alias_selector(process, handle)) return 0u;
    int code = (descriptor[5] & 8u) != 0u;
    if (code && !win16_selfload_owns_segment(process, handle)) return 0u;
    if (slot != process->instance_slot && slot < process->first_dynamic_slot) return 0u;
    if (library_owns_slot(process, slot)) return 0u;
    unsigned resource = slot - process->first_dynamic_slot;
    int huge = resource < WIN16_DYNAMIC_SEGMENTS && process->loaded_resources[resource].huge_size;
    if (resource < WIN16_DYNAMIC_SEGMENTS && process->loaded_resources[resource].owner && !huge) return 0u;
    if (!(flags & GLOBAL_MODIFY) && resource < WIN16_DYNAMIC_SEGMENTS && !code &&
        (huge || size > WIN16_SEGMENT_SIZE)) return huge_realloc(process, handle, size);
    if (flags & GLOBAL_MODIFY) return handle; /* GMEM_MODIFY changes movable/discard policy; arenas keep stable selectors. */
    if (!size || size > WIN16_SEGMENT_SIZE) return 0u;
    if (((unsigned)process->cpu->x86.segment[XXEMUL_X86_SS] >> 3u) == slot && size < (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP] + 12u) return 0u;
    uint32_t previous = (uint32_t)win16_u16(descriptor) + 1u;
    if (size > previous && (flags & GLOBAL_ZERO_INIT)) memset(win16_slot_memory(process, slot) + previous, 0, size - previous);
    if (size < previous) release_aliases_for_slot(process, slot, size);
    win16_set_descriptor(process, slot, size, code);
    for (unsigned reg = 0; reg < XXEMUL_X86_SEGMENT_COUNT; ++reg) {
        uint16_t selector = process->cpu->x86.segment[reg];
        if (((unsigned)selector >> 3u) == slot) (void)win16_load_register(process, reg, selector);
    }
    return handle;
}

static xxemul_status create_dialog(xxemul_win16 *process, const uint8_t *args, uint32_t *result, int *callback)
{
    uint16_t instance = win16_u16(args + 10u), parent = win16_u16(args + 4u);
    uint32_t resource = win16_u32(args + 6u), procedure = win16_u32(args);
    if ((instance && instance != win16_selector(process->instance_slot)) || (resource >> 16u) || parent || process->window_handle || process->callback_active) {
        snprintf(process->error, sizeof(process->error), "Unsupported Win16 CreateDialog module, name, parent, or multiple windows");
        return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
    }
    if (process->resource_status != XXEMUL_STATUS_OK) return process->resource_status;
    win16_dialog_template *dialog = malloc(sizeof(*dialog));
    if (!dialog) return XXEMUL_STATUS_OUT_OF_MEMORY;
    xxemul_status status = xxemul_win16_resources_dialog(process->resources, (uint16_t)resource, dialog);
    if (status == XXEMUL_STATUS_OK) {
        if (*dialog->class_name) {
            free(dialog);
            return win16_resource_dialog_api(process, 89u, args, result, callback);
        }
        memset(&process->window, 0, sizeof(process->window));
        snprintf(process->window.caption, sizeof(process->window.caption), "%s", *dialog->title ? dialog->title : process->module_name);
        size_t used = 0;
        for (unsigned i = 0; i < dialog->count; ++i) {
            const win16_dialog_control *control = &dialog->controls[i];
            if (control->class_atom != 0x82u && !equal_name(control->class_name, "STATIC")) {
                free(dialog);
                return win16_resource_dialog_api(process, 89u, args, result, callback);
            }
            if (*control->text && !control->text_id && used < sizeof(process->window.text) - 1u) {
                int count = snprintf(process->window.text + used, sizeof(process->window.text) - used, "%s%s", used ? "\n" : "", control->text);
                if (count > 0) used += (size_t)count;
            }
        }
        if (status == XXEMUL_STATUS_OK) {
            /* Map dialog units using the emulated 8x16 system font. */
            process->window_x = dialog->x * 2;
            process->window_y = dialog->y * 2;
            process->window_width = dialog->width * 2;
            process->window_height = dialog->height * 2;
            process->window_height += win16_window_caption_height(dialog->style);
            process->window_handle = win16_task_window(process, WIN16_MAIN_WINDOW);
            process->window_order = win16_next_window_order(process);
            process->window_class = NULL;
            memcpy(process->window_dialog_class, dialog->class_name, sizeof(process->window_dialog_class));
            process->window_style = dialog->style;
            process->window_visible = (dialog->style & UINT32_C(0x10000000)) != 0u;
            process->window_procedure = procedure;
            *result = process->window_handle;
        }
    }
    free(dialog);
    if (status != XXEMUL_STATUS_OK || !procedure) return status;
    uint16_t selector = (uint16_t)(procedure >> 16u), ip = (uint16_t)procedure;
    uint16_t original_sp = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RSP];
    uint16_t ss = process->cpu->x86.segment[XXEMUL_X86_SS];
    const uint8_t *code = get_descriptor(process, selector);
    if (original_sp < 14u || !code || !(code[5] & 8u) || ip > win16_u16(code)) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t *frame = pointer_at(process, far_pointer(ss, (uint16_t)(original_sp - 14u)), 14u, 1);
    if (!frame || !win16_load_register(process, XXEMUL_X86_CS, selector)) return XXEMUL_STATUS_ADDRESS_FAULT;
    win16_put16(frame, WIN16_CALLBACK_GATE);
    win16_put16(frame + 2u, win16_selector(WIN16_GATE_SLOT));
    win16_put32(frame + 4u, 0u);
    win16_put16(frame + 8u, 0u);
    win16_put16(frame + 10u, 0x0110u); /* WM_INITDIALOG */
    win16_put16(frame + 12u, process->window_handle);
    process->callback_active = 1u;
    process->callback_sp = original_sp;
    process->callback_arg_bytes = 12u;
    process->callback_result = process->window_handle;
    set_register(process, XXEMUL_X86_RSP, (uint16_t)(original_sp - 14u));
    process->cpu->x86.ip = ip;
    return XXEMUL_STATUS_OK;
}

static uint16_t load_icon(xxemul_win16 *process, uint16_t handle, uint32_t name)
{
    if (!handle && name >= WIN16_SYSTEM_ICON_FIRST_ID) {
        uint32_t index = name - WIN16_SYSTEM_ICON_FIRST_ID;
        if (index >= sizeof(process->system_icon_references) / sizeof(process->system_icon_references[0])) return 0u;
        if (process->system_icon_references[index] != UINT32_MAX) ++process->system_icon_references[index];
        return (uint16_t)(WIN16_SYSTEM_ICON_BASE + index);
    }
    if (handle != win16_selector(process->instance_slot) || process->resource_status != XXEMUL_STATUS_OK) return 0u;
    const uint8_t *bytes;
    size_t length;
    xxemul_status status;
    if (name >> 16u) {
        const char *text = guest_string(process, name, NULL);
        if (!text) return 0u;
        status = xxemul_win16_resources_named_slice(process->resources, 14u, text, &bytes, &length);
    } else status = xxemul_win16_resources_slice(process->resources, 14u, (uint16_t)name, &bytes, &length);
    if (status != XXEMUL_STATUS_OK || length < 6u || win16_u16(bytes) || win16_u16(bytes + 2u) != 1u || !win16_u16(bytes + 4u)) return 0u;
    for (unsigned i = 0; i < sizeof(process->module_icons) / sizeof(process->module_icons[0]); ++i) {
        if (!process->module_icons[i].resource || process->module_icons[i].resource == bytes) {
            process->module_icons[i].resource = bytes;
            process->module_icons[i].length = length;
            if (process->module_icons[i].references != UINT32_MAX) ++process->module_icons[i].references;
            return (uint16_t)(WIN16_MODULE_ICON_BASE + i);
        }
    }
    return 0u;
}

static uint16_t destroy_icon(xxemul_win16 *process, uint16_t icon)
{
    uint32_t *references;
    if (icon >= WIN16_SYSTEM_ICON_BASE) {
        unsigned index = icon - WIN16_SYSTEM_ICON_BASE;
        if (index >= sizeof(process->system_icon_references) / sizeof(process->system_icon_references[0])) return 0u;
        references = &process->system_icon_references[index];
    } else {
        if (icon < WIN16_MODULE_ICON_BASE) return 0u;
        unsigned index = icon - WIN16_MODULE_ICON_BASE;
        if (index >= sizeof(process->module_icons) / sizeof(process->module_icons[0]) || !process->module_icons[index].resource) return 0u;
        references = &process->module_icons[index].references;
    }
    /* A shared icon remains cached until its module is unloaded. */
    if (*references) --*references;
    return *references == 0u;
}

enum { WIN16_MODULE_CURSOR_BASE = 0x0260, WIN16_ARROW_CURSOR = 0x0280 };

static int stock_cursor(uint16_t cursor)
{
    return (cursor >= WIN16_ARROW_CURSOR && cursor <= 0x0284u) ||
           (cursor >= 0x0300u && cursor <= 0x0306u);
}

static uint16_t load_cursor(xxemul_win16 *process, uint16_t module, uint32_t name)
{
    if (!module) {
        if ((name >= 32512u && name <= 32516u) || (name >= 32640u && name <= 32646u))
            return (uint16_t)(WIN16_ARROW_CURSOR + name - 32512u);
        return 0u;
    }

    enum { RT_CURSOR = 1, RT_GROUP_CURSOR = 12, GROUP_HEADER_SIZE = 6, GROUP_ENTRY_SIZE = 14 };
    const win16_resources *resources = win16_module_resources(process, module);
    const char *text = name >> 16u ? guest_string(process, name, NULL) : NULL;
    if (!resources || ((name >> 16u) && !text)) return 0u;
    uint16_t resource = win16_resource_find(resources, RT_GROUP_CURSOR, NULL, (uint16_t)name, text);
    size_t size;
    const uint8_t *group = win16_resource_data(resources, resource, &size, NULL);
    if (!group || size < GROUP_HEADER_SIZE || win16_u16(group) || win16_u16(group + 2u) != 2u) return 0u;
    unsigned count = win16_u16(group + 4u);
    if (count > (size - GROUP_HEADER_SIZE) / GROUP_ENTRY_SIZE) return 0u;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *entry = group + GROUP_HEADER_SIZE + i * GROUP_ENTRY_SIZE;
        uint16_t image = win16_resource_find(resources, RT_CURSOR, NULL, win16_u16(entry + 12u), NULL);
        const uint8_t *data = win16_resource_data(resources, image, &size, NULL);
        uint32_t declared = win16_u32(entry + 8u);
        if (!data || declared < 16u || declared > size) continue;
        uint32_t header = win16_u32(data + 4u); /* DIB follows the hotspot coordinates. */
        if (header != 12u && (header < 40u || header > declared - 4u)) continue;
        unsigned slot = 0u, capacity = sizeof(process->module_cursors) / sizeof(process->module_cursors[0]);
        for (unsigned j = 0; j < capacity; ++j) {
            if (process->module_cursors[j].module == module && process->module_cursors[j].resource == resource)
                return (uint16_t)(WIN16_MODULE_CURSOR_BASE + j);
            if (!process->module_cursors[j].module) slot = j + 1u;
        }
        if (slot) {
            --slot;
            process->module_cursors[slot].module = module;
            process->module_cursors[slot].resource = resource;
            return (uint16_t)(WIN16_MODULE_CURSOR_BASE + slot);
        }
        break;
    }
    return 0u;
}

void win16_unload_module_cursors(xxemul_win16 *process, uint16_t module)
{
    for (unsigned i = 0; i < sizeof(process->module_cursors) / sizeof(process->module_cursors[0]); ++i) {
        if (process->module_cursors[i].module != module) continue;
        if (process->current_cursor == WIN16_MODULE_CURSOR_BASE + i) process->current_cursor = WIN16_ARROW_CURSOR;
        process->module_cursors[i].module = process->module_cursors[i].resource = 0u;
    }
}

static uint16_t screen_metric(uint16_t index)
{
    switch (index) {
        case 0u: case 16u: return 640u;
        case 1u: case 17u: return 480u;
        case 4u: return 18u;
        case 5u: case 6u: return 1u;
        case 7u: case 8u: return 3u;
        case 11u: case 12u: case 13u: case 14u: return 32u;
        case 2u: case 3u: case 9u: case 10u: case 20u: case 21u: return 16u; /* scroll bars */
        case 19u: return 1u; /* SM_MOUSEPRESENT */
        case 36u: case 37u: return 4u; /* double-click area */
        default: return 0u;
    }
}

static xxemul_status rectangle_operation(const xxemul_win16 *process, uint16_t ordinal,
                                          const uint8_t *args, uint32_t *value)
{
    enum { SET_RECT_EMPTY = 73, COPY_RECT = 74, IS_RECT_EMPTY = 75, PT_IN_RECT = 76,
           OFFSET_RECT = 77, EQUAL_RECT = 244 };
    if (ordinal == SET_RECT_EMPTY) {
        uint8_t *target = pointer_at(process, win16_u32(args), 8u, 1);
        if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
        memset(target, 0, 8u);
        *value = 1u;
        return XXEMUL_STATUS_OK;
    }
    if (ordinal == COPY_RECT || ordinal == EQUAL_RECT) {
        const uint8_t *source = pointer_at(process, win16_u32(args), 8u, 0);
        uint8_t *target = pointer_at(process, win16_u32(args + 4u), 8u, ordinal == COPY_RECT);
        if (!source || !target) return XXEMUL_STATUS_ADDRESS_FAULT;
        if (ordinal == COPY_RECT) {
            memmove(target, source, 8u);
            *value = 1u;
        } else *value = memcmp(source, target, 8u) == 0;
        return XXEMUL_STATUS_OK;
    }
    unsigned displacement = ordinal == IS_RECT_EMPTY ? 0u : 4u;
    uint8_t *rect = pointer_at(process, win16_u32(args + displacement), 8u, ordinal == OFFSET_RECT);
    if (!rect) return XXEMUL_STATUS_ADDRESS_FAULT;
    int16_t left = (int16_t)win16_u16(rect), top = (int16_t)win16_u16(rect + 2u);
    int16_t right = (int16_t)win16_u16(rect + 4u), bottom = (int16_t)win16_u16(rect + 6u);
    if (ordinal == OFFSET_RECT) {
        int16_t dx = (int16_t)win16_u16(args + 2u), dy = (int16_t)win16_u16(args);
        win16_put16(rect, (uint16_t)(left + dx));
        win16_put16(rect + 2u, (uint16_t)(top + dy));
        win16_put16(rect + 4u, (uint16_t)(right + dx));
        win16_put16(rect + 6u, (uint16_t)(bottom + dy));
        *value = 1u;
    } else if (ordinal == PT_IN_RECT) {
        int16_t x = (int16_t)win16_u16(args), y = (int16_t)win16_u16(args + 2u);
        *value = x >= left && x < right && y >= top && y < bottom;
    } else *value = left >= right || top >= bottom;
    return XXEMUL_STATUS_OK;
}

static uint32_t system_color(uint16_t index)
{
    /* Win3.x-style defaults in the emulated VGA palette, encoded as COLORREF. */
    static const uint32_t colors[] = {
        0x808080u, 0xc0c0c0u, 0x800000u, 0xffffffu, 0xffffffu, 0xffffffu, 0x000000u,
        0x000000u, 0x000000u, 0xffffffu, 0x808080u, 0xffffffu, 0xffffffu, 0x800000u,
        0xffffffu, 0xc0c0c0u, 0x808080u, 0x808080u, 0x000000u, 0x808080u, 0xffffffu
    };
    return index < sizeof(colors) / sizeof(*colors) ? colors[index] : 0u;
}

static uint16_t create_brush(xxemul_win16 *process, uint32_t color, int hollow)
{
    if (!hollow && color > 0xffffffu && (color >> 24u) != 1u && (color >> 24u) != 2u) return 0u;
    for (unsigned index = 0; index < sizeof(process->solid_brush_colors) / sizeof(*process->solid_brush_colors); ++index) {
        uint16_t bit = (uint16_t)(1u << index);
        if (!(process->solid_brushes_in_use & bit)) {
            process->solid_brushes_in_use |= bit;
            if (hollow) process->hollow_brushes |= bit;
            process->solid_brush_colors[index] = color;
            return (uint16_t)(WIN16_SOLID_BRUSH_FIRST + index);
        }
    }
    return 0u;
}

static xxemul_status translate_codepage(xxemul_win16 *process, const uint8_t *args, int to_oem, int buffer)
{
    size_t length, bytes;
    const uint8_t *input;
    if (buffer) {
        length = bytes = win16_u16(args);
        if (!length) return XXEMUL_STATUS_OK;
        args += 2u;
        input = pointer_at(process, win16_u32(args + 4u), length, 0);
    } else {
        input = (const uint8_t *)guest_string(process, win16_u32(args + 4u), &length);
        bytes = input ? length + 1u : 0u;
    }
    if (!input) return XXEMUL_STATUS_ADDRESS_FAULT;
    uint8_t *output = pointer_at(process, win16_u32(args), bytes, 1);
    if (!output) return XXEMUL_STATUS_ADDRESS_FAULT;
    const xx_codepage *source = xx_codepage_by_number(to_oem ? 1252u : 437u);
    const xx_codepage *destination = xx_codepage_by_number(to_oem ? 437u : 1252u);
    if (!source || !destination) {
        for (size_t i = 0; i < length; ++i) if ((uint8_t)input[i] >= 128u) return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
        memmove(output, input, bytes);
        return XXEMUL_STATUS_OK;
    }
    memmove(output, input, bytes); /* Win16 callers may convert paths in place. */
    for (size_t i = 0; i < length; ++i) {
        if (output[i] < 128u) continue;
        size_t written;
        uint32_t scalar = xx_codepage_decode_byte(source, output[i], '?');
        if (xx_codepage_encode(destination, scalar, output + i, 1u, &written) != XX_CODEPAGE_OK) output[i] = '?';
    }
    return XXEMUL_STATUS_OK;
}

/* Win 3.x serial comm API (USER.200-215). Device id = 0-based COM index
 * (OpenComm("COM1")->0 ...); data, line errors and modem status come from the
 * shared UART (process->cpu) so --serial / --serial-stdin / --serial-error work
 * exactly as for DOS. Returns the 16-bit value for AX (negative IE_* as 0xFFFF
 * etc.); sets *large for the one function (SetCommEventMask) that returns a far
 * pointer. Pascal args: rightmost parameter at offset 0. */
static uint16_t win16_comm_port_of(const char *name)
{
    if (name && (name[0] == 'C' || name[0] == 'c') && (name[1] == 'O' || name[1] == 'o') &&
        (name[2] == 'M' || name[2] == 'm') && name[3] >= '1' && name[3] <= '4' &&
        (name[4] == 0 || name[4] == ':'))
        return (uint16_t)(name[3] - '1');
    return 0xFFFFu;
}

static void win16_comm_ensure_port(xxemul_win16 *process, unsigned port)
{
    unsigned com = 0u, lpt = 0u;
    xxemul_get_ports(process->cpu, &com, &lpt);
    if (port + 1u > com) xxemul_set_ports(process->cpu, port + 1u, lpt);
}

/* The live comm-event word for GetCommEventMask / CN_EVENT (EV_RXCHAR 0x0001,
 * EV_ERR 0x0080), before masking by the app's SetCommEventMask selection. */
static unsigned win16_comm_events(xxemul_win16 *process, unsigned id)
{
    unsigned events = 0u;
    if (id >= WIN16_COMM_PORTS) return 0u;
    if (xxemul_serial_rx_count(process->cpu, id)) events |= 0x0001u;    /* EV_RXCHAR */
    if (xxemul_serial_line_errors(process->cpu, id)) events |= 0x0080u; /* EV_ERR */
    return events;
}

static uint32_t win16_comm_api(xxemul_win16 *process, const win16_api_entry *api,
                               const uint8_t *args, int *large)
{
    switch (api->api) {
        case API_OPEN_COMM: {
            const char *name = guest_string(process, win16_u32(args + 4u), NULL);
            uint16_t port = win16_comm_port_of(name);
            if (port >= WIN16_COMM_PORTS) return 0xFFFFu; /* IE_BADID */
            win16_comm_ensure_port(process, port);
            process->comm[port].open = 1u;
            process->comm[port].event_mask = 0u;
            process->comm[port].events = 0u;
            memset(process->comm[port].dcb, 0, WIN16_DCB_BYTES);
            process->comm[port].dcb[0] = (uint8_t)port; /* Id */
            process->comm[port].dcb[1] = 0x80u;         /* BaudRate 9600 = 0x2580 */
            process->comm[port].dcb[2] = 0x25u;
            process->comm[port].dcb[3] = 8u;            /* ByteSize */
            return port;                                /* device id */
        }
        case API_CLOSE_COMM: {
            uint16_t id = win16_u16(args);
            if (id < WIN16_COMM_PORTS) process->comm[id].open = 0u;
            return 0u;
        }
        case API_READ_COMM: {
            uint16_t id = win16_u16(args + 6u), cb = win16_u16(args);
            uint8_t *dst = cb ? pointer_at(process, win16_u32(args + 2u), cb, 1) : NULL;
            size_t got = 0u;
            if (id >= WIN16_COMM_PORTS) return 0xFFFFu;
            if (dst && cb) {
                size_t left = cb;
                while (left) {
                    uint8_t tmp[256];
                    size_t chunk = left > sizeof(tmp) ? sizeof(tmp) : left;
                    size_t n = xxemul_serial_read(process->cpu, id, tmp, chunk);
                    if (!n) break;
                    memcpy(dst + got, tmp, n);
                    got += n;
                    left -= n;
                }
            }
            /* Emptying the receive queue re-arms the WM_COMMNOTIFY edge so the
             * next arriving characters notify the window again. */
            if (xxemul_serial_rx_count(process->cpu, id) == 0u) process->comm[id].rx_idle = 1u;
            return (uint16_t)got;
        }
        case API_WRITE_COMM: {
            uint16_t id = win16_u16(args + 6u), cb = win16_u16(args);
            const uint8_t *src = cb ? pointer_at(process, win16_u32(args + 2u), cb, 0) : NULL;
            if (id >= WIN16_COMM_PORTS) return 0xFFFFu;
            if (src && cb) xxemul_serial_transmit(process->cpu, id, src, cb);
            /* Transmit is immediate, so the output queue is drained: arm CN_TRANSMIT. */
            if (process->comm[id].notify_hwnd && (process->comm[id].notify_flags & WIN16_CN_TRANSMIT))
                process->comm[id].tx_notify = 1u;
            return cb;
        }
        case API_GET_COMM_ERROR: {
            uint16_t id = win16_u16(args + 4u);
            uint32_t stat = win16_u32(args);
            unsigned errors = id < WIN16_COMM_PORTS ? xxemul_serial_take_line_errors(process->cpu, id) : 0u;
            unsigned inque = id < WIN16_COMM_PORTS ? xxemul_serial_rx_count(process->cpu, id) : 0u;
            if (stat >> 16u) { /* byte-packed 16-bit COMSTAT: BYTE status; UINT cbInQue; UINT cbOutQue (5 bytes) */
                uint8_t *p = pointer_at(process, stat, 5u, 1);
                if (p) { p[0] = 0; p[1] = (uint8_t)inque; p[2] = (uint8_t)(inque >> 8); p[3] = 0; p[4] = 0; }
            }
            return (uint16_t)errors; /* CE_* == LSR error bits (0x02 OE,0x04 PE,0x08 FE,0x10 BI) */
        }
        case API_SET_COMM_STATE: {
            const uint8_t *src = pointer_at(process, win16_u32(args), WIN16_DCB_BYTES, 0);
            uint16_t id;
            if (!src) return 0xFFFFu;
            id = src[0]; /* DCB.Id */
            if (id >= WIN16_COMM_PORTS) return 0xFFFFu;
            win16_comm_ensure_port(process, id);
            memcpy(process->comm[id].dcb, src, WIN16_DCB_BYTES);
            process->comm[id].open = 1u;
            return 0u;
        }
        case API_GET_COMM_STATE: {
            uint16_t id = win16_u16(args + 4u);
            uint8_t *dst = pointer_at(process, win16_u32(args), WIN16_DCB_BYTES, 1);
            if (id >= WIN16_COMM_PORTS || !dst) return 0xFFFFu;
            process->comm[id].dcb[0] = (uint8_t)id;
            memcpy(dst, process->comm[id].dcb, WIN16_DCB_BYTES);
            return 0u;
        }
        case API_BUILD_COMM_DCB: {
            const char *def = guest_string(process, win16_u32(args + 4u), NULL);
            uint8_t *dst = pointer_at(process, win16_u32(args), WIN16_DCB_BYTES, 1);
            unsigned long baud = 9600u;
            unsigned data = 8u, stop = 0u;
            char par = 'N';
            uint16_t id = 0u;
            if (!dst) return 0xFFFFu;
            if (def) {
                const char *s = def;
                if ((s[0] == 'C' || s[0] == 'c') && (s[1] == 'O' || s[1] == 'o') &&
                    (s[2] == 'M' || s[2] == 'm') && s[3] >= '1' && s[3] <= '4') {
                    id = (uint16_t)(s[3] - '1');
                    s += 4;
                    if (*s == ':') ++s;
                }
                while (*s == ' ') ++s;
                if (*s) baud = strtoul(s, NULL, 10);
                { const char *c = strchr(s, ',');
                  if (c && c[1]) { ++c; while (*c == ' ') ++c; par = *c;
                    { const char *d = strchr(c, ',');
                      if (d && d[1]) { ++d; while (*d == ' ') ++d; data = (unsigned)(*d - '0');
                        { const char *e = strchr(d, ',');
                          if (e && e[1] == '2') stop = 2u; } } } } }
            }
            memset(dst, 0, WIN16_DCB_BYTES);
            dst[0] = (uint8_t)id;
            dst[1] = (uint8_t)(baud & 0xFFu);
            dst[2] = (uint8_t)((baud >> 8) & 0xFFu);
            dst[3] = (uint8_t)data;
            dst[4] = (uint8_t)((par == 'O' || par == 'o') ? 1u : (par == 'E' || par == 'e') ? 2u :
                               (par == 'M' || par == 'm') ? 3u : (par == 'S' || par == 's') ? 4u : 0u);
            dst[5] = (uint8_t)stop;
            return 0u;
        }
        case API_FLUSH_COMM: {
            uint16_t id = win16_u16(args + 2u), queue = win16_u16(args);
            if (id < WIN16_COMM_PORTS && queue == 1u) { /* 1 = receive queue */
                uint8_t drop[64];
                while (xxemul_serial_read(process->cpu, id, drop, sizeof(drop)) != 0u) { }
            }
            return 0u;
        }
        case API_TRANSMIT_COMM_CHAR: {
            uint16_t id = win16_u16(args + 2u);
            uint8_t ch = (uint8_t)win16_u16(args);
            if (id >= WIN16_COMM_PORTS) return 0xFFFFu;
            xxemul_serial_transmit(process->cpu, id, &ch, 1u);
            return 0u;
        }
        case API_UNGET_COMM_CHAR: {
            uint16_t id = win16_u16(args + 2u);
            uint8_t ch = (uint8_t)win16_u16(args);
            if (id >= WIN16_COMM_PORTS) return 0xFFFFu;
            xxemul_serial_input(process->cpu, id, &ch, 1u);
            return 0u;
        }
        case API_SET_COMM_BREAK:
        case API_CLEAR_COMM_BREAK: {
            uint16_t id = win16_u16(args);
            return id < WIN16_COMM_PORTS ? 0u : 0xFFFFu;
        }
        case API_SET_COMM_EVENT_MASK: {
            uint16_t id = win16_u16(args + 2u), mask = win16_u16(args);
            if (id < WIN16_COMM_PORTS) process->comm[id].event_mask = mask;
            *large = 1; /* LPWORD (far) to the event word; NULL — poll via GetCommEventMask */
            return 0u;
        }
        case API_GET_COMM_EVENT_MASK: {
            uint16_t id = win16_u16(args + 2u), clear = win16_u16(args);
            unsigned events = 0u;
            if (id < WIN16_COMM_PORTS) {
                events = win16_comm_events(process, id) & process->comm[id].event_mask;
                process->comm[id].events &= (uint16_t)~clear;
            }
            return (uint16_t)events;
        }
        case API_ENABLE_COMM_NOTIFICATION: {
            /* EnableCommNotification(idComDev, hWnd, cbWriteNotify, cbOutQueue):
             * route WM_COMMNOTIFY to hWnd on receive (CN_RECEIVE) and, unless
             * cbWriteNotify is -1, when the transmit queue drains (CN_TRANSMIT).
             * hWnd==0 stops notification. The Win16 UART-interrupt analogue. */
            uint16_t id = win16_u16(args + 6u), hwnd = win16_u16(args + 4u), cb_write = win16_u16(args + 2u);
            if (id >= WIN16_COMM_PORTS) return 0u; /* FALSE */
            process->comm[id].notify_hwnd = hwnd;
            /* While notification is on: CN_RECEIVE and CN_EVENT (the latter gated
             * on a SetCommEventMask selection), plus CN_TRANSMIT unless cbWriteNotify
             * is -1. */
            process->comm[id].notify_flags = hwnd ? (uint16_t)(WIN16_CN_RECEIVE | WIN16_CN_EVENT |
                                             (cb_write != 0xFFFFu ? WIN16_CN_TRANSMIT : 0u)) : 0u;
            process->comm[id].rx_idle = 1u;
            process->comm[id].ev_idle = 1u;
            /* The transmit queue is empty at enable, so CN_TRANSMIT may fire at once. */
            process->comm[id].tx_notify = (hwnd && cb_write != 0xFFFFu) ? 1u : 0u;
            return 1u;
        }
        default:
            return 0u;
    }
}

/* Synthesize a WM_COMMNOTIFY for a serial port whose receive queue has pending
 * characters, once per empty->data transition (edge-gated by comm.rx_idle,
 * re-armed when ReadComm drains it). Modelled on win16_receive_timer: it is
 * produced on demand during GetMessage/PeekMessage rather than pushed, so a
 * blocked guest wakes on RX without a background feeder. */
static int win16_receive_comm(xxemul_win16 *process, const win16_message_filter *filter, int remove,
                              win16_message *message)
{
    for (unsigned id = 0u; id < WIN16_COMM_PORTS; ++id) {
        uint16_t flags = 0u;
        if (!process->comm[id].open || process->comm[id].notify_hwnd == 0u) continue;
        if ((process->comm[id].notify_flags & WIN16_CN_RECEIVE) && process->comm[id].rx_idle &&
            xxemul_serial_rx_count(process->cpu, id) != 0u)
            flags |= WIN16_CN_RECEIVE;
        if ((process->comm[id].notify_flags & WIN16_CN_TRANSMIT) && process->comm[id].tx_notify)
            flags |= WIN16_CN_TRANSMIT;
        if (process->comm[id].notify_flags & WIN16_CN_EVENT) {
            unsigned watched = win16_comm_events(process, id) & process->comm[id].event_mask;
            if (watched && process->comm[id].ev_idle) flags |= WIN16_CN_EVENT;
            else if (!watched) process->comm[id].ev_idle = 1u; /* re-arm when events clear */
        }
        if (!flags) continue;
        /* One WM_COMMNOTIFY carries the combined CN_* mask, as Win16 posts it. */
        win16_message candidate = {process->comm[id].notify_hwnd, WIN16_WM_COMMNOTIFY,
                                   (uint16_t)id, flags, 0u, 0, 0, 0};
        if (!win16_message_matches(filter, &candidate)) continue;
        *message = candidate;
        message->time = win16_tick_count(process);
        if (remove) {
            if (flags & WIN16_CN_RECEIVE) process->comm[id].rx_idle = 0u;
            if (flags & WIN16_CN_TRANSMIT) process->comm[id].tx_notify = 0u;
            if (flags & WIN16_CN_EVENT) process->comm[id].ev_idle = 0u;
        }
        return 1;
    }
    return 0;
}

/* MODULEENTRY: the main program first, then each mapped library. */
static xxemul_status module_entry(const xxemul_win16 *process, uint32_t address, int first, uint32_t *value)
{
    enum { MODULEENTRY_SIZE = 276, MODULEENTRY_NAME = 4, MODULEENTRY_HANDLE = 14, MODULEENTRY_USAGE = 16,
           MODULEENTRY_PATH = 18, MODULEENTRY_NEXT = 274 };
    if (!address) return XXEMUL_STATUS_OK;
    uint8_t *entry = pointer_at(process, address, MODULEENTRY_SIZE, 1);
    if (!entry) return XXEMUL_STATUS_ADDRESS_FAULT;
    if (win16_u32(entry) < MODULEENTRY_SIZE) return XXEMUL_STATUS_OK;
    unsigned wanted = first ? 0u : win16_u16(entry + MODULEENTRY_NEXT), index = 1u;
    if (!first && !wanted) return XXEMUL_STATUS_OK;
    const win16_library *library = process->libraries;
    while (library && index < wanted) {
        library = library->next;
        ++index;
    }
    if (wanted && !library) return XXEMUL_STATUS_OK;
    const char *path = wanted ? library->path : process->image_path;
    const char *name = wanted ? library->name : process->module_name;
    uint16_t handle = wanted ? win16_library_instance(library) : win16_selector(process->instance_slot);
    memset(entry + 4u, 0, MODULEENTRY_SIZE - 4u);
    snprintf((char *)entry + MODULEENTRY_NAME, 10u, "%.9s", *name ? name : path_basename(path));
    win16_put16(entry + MODULEENTRY_HANDLE, handle);
    win16_put16(entry + MODULEENTRY_USAGE, module_usage(process, handle));
    snprintf((char *)entry + MODULEENTRY_PATH, 256u, "%.255s", path);
    if (wanted ? library->next != NULL : process->libraries != NULL)
        win16_put16(entry + MODULEENTRY_NEXT, (uint16_t)(wanted + 1u));
    *value = 1u;
    return XXEMUL_STATUS_OK;
}

static xxemul_status selector_api(xxemul_win16 *process, uint16_t ordinal, const uint8_t *args, uint32_t *value, int *large)
{
    enum { SET_BASE = 187, GET_LIMIT = 188, SET_LIMIT = 189 };
    int setting = ordinal == SET_BASE || ordinal == SET_LIMIT;
    uint16_t selector = win16_u16(args + (setting ? 4u : 0u));
    if (!get_descriptor(process, selector)) {
        *large = !setting;
        return XXEMUL_STATUS_OK;
    }
    uint8_t *descriptor = descriptor_slot(process, selector >> 3u);
    if (!setting) {
        *value = ordinal == GET_LIMIT ? win16_u16(descriptor) : descriptor_base(descriptor);
        *large = 1;
        return XXEMUL_STATUS_OK;
    }
    uint32_t replacement = win16_u32(args);
    if (ordinal == SET_BASE) {
        win16_put16(descriptor + 2u, (uint16_t)replacement);
        descriptor[4] = (uint8_t)(replacement >> 16u);
        descriptor[7] = (uint8_t)(replacement >> 24u);
        *value = selector;
    } else win16_put16(descriptor, replacement > UINT16_MAX ? UINT16_MAX : (uint16_t)replacement);
    for (unsigned reg = 0; reg < XXEMUL_X86_SEGMENT_COUNT; ++reg)
        if (process->cpu->x86.segment[reg] == selector) (void)win16_load_register(process, reg, selector);
    return XXEMUL_STATUS_OK;
}

static xxemul_status system_api(xxemul_win16 *process, const win16_api_entry *api, const uint8_t *args,
                                uint32_t *value, int *large)
{
    enum { DISPLAYDIB_NOTSUPPORTED = 1 };
    if (equal_name(api->module, "TOOLHELP")) return module_entry(process, win16_u32(args), api->ordinal == 59u, value);
    if (equal_name(api->module, "DISPDIB")) {
        /* The desktop never gives up the display mode. Callers draw in their window instead. */
        *value = DISPLAYDIB_NOTSUPPORTED;
        return XXEMUL_STATUS_OK;
    }
    if (equal_name(api->module, "COMMDLG")) return XXEMUL_STATUS_OK; /* No printer is installed. */
    if (equal_name(api->module, "KERNEL")) {
        if (api->ordinal >= 186u && api->ordinal <= 189u) return selector_api(process, api->ordinal, args, value, large);
        /* Guest memory never pages, and tasks switch only when they yield. */
        *value = win16_u16(args) != 0u;
        return XXEMUL_STATUS_OK;
    }
    switch (api->ordinal) {
        case 17u: { /* GetCursorPos */
            uint8_t *point = pointer_at(process, win16_u32(args), 4u, 1);
            if (!point) return XXEMUL_STATUS_ADDRESS_FAULT;
            win16_put16(point, (uint16_t)process->pointer_x);
            win16_put16(point + 2u, (uint16_t)process->pointer_y);
            break;
        }
        case 106u: case 249u: { /* GetKeyState, GetAsyncKeyState */
            uint8_t key = process->key_state[win16_u16(args) & 0xffu];
            *value = (key & 0x80u ? 0x8000u : 0u) | (key & 1u);
            break;
        }
        case 222u: { /* GetKeyboardState */
            uint8_t *keys = pointer_at(process, win16_u32(args), sizeof(process->key_state), 1);
            if (!keys) return XXEMUL_STATUS_ADDRESS_FAULT;
            memcpy(keys, process->key_state, sizeof(process->key_state));
            break;
        }
        case 44u: { /* OpenIcon */
            uint16_t window = win16_u16(args);
            *value = window && (window == process->window_handle || win16_resource_window_exists(process, window));
            break;
        }
        case 70u: { /* SetCursorPos */
            int16_t x = (int16_t)win16_u16(args + 2u), y = (int16_t)win16_u16(args);
            process->pointer_x = x < 0 ? 0 : x < WIN16_SCREEN_WIDTH ? x : WIN16_SCREEN_WIDTH - 1;
            process->pointer_y = y < 0 ? 0 : y < WIN16_SCREEN_HEIGHT ? y : WIN16_SCREEN_HEIGHT - 1;
            break;
        }
        case 71u: /* ShowCursor */
            process->cursor_count = (int16_t)(process->cursor_count + (win16_u16(args) ? 1 : -1));
            *value = (uint16_t)process->cursor_count;
            break;
        case 105u: { /* FlashWindow */
            uint16_t window = win16_u16(args + 2u);
            if (!window || (window != process->window_handle && !win16_resource_window_exists(process, window))) break;
            int active = window == (process->window_active ? process->window_active : process->window_handle);
            *value = active != (process->flash_window == window);
            process->flash_window = win16_u16(args) && process->flash_window != window ? window : 0u;
            break;
        }
        case 137u: { /* OpenClipboard */
            uint16_t window = win16_u16(args);
            if (process->clipboard_open ||
                (window && window != process->window_handle && !win16_resource_window_exists(process, window))) break;
            process->clipboard_window = window;
            process->clipboard_open = 1u;
            *value = 1u;
            break;
        }
        case 138u: /* CloseClipboard */
            *value = process->clipboard_open;
            process->clipboard_open = 0u;
            break;
        case 139u: /* EmptyClipboard transfers ownership to the opener. */
            if (process->clipboard_open) {
                process->clipboard_owner = process->clipboard_window;
                *value = 1u;
            }
            break;
        case 140u: *value = process->clipboard_owner; break;
        case 163u: { /* CreateCaret initially hides the new caret. */
            uint16_t window = win16_u16(args + 6u);
            if (!window || (window != process->window_handle && !win16_resource_window_exists(process, window))) break;
            process->caret.window = window;
            process->caret.bitmap = win16_u16(args + 4u);
            process->caret.width = win16_u16(args + 2u) ? win16_u16(args + 2u) : 1u;
            process->caret.height = win16_u16(args) ? win16_u16(args) : 1u;
            process->caret.x = process->caret.y = 0;
            process->caret.hidden = 1u;
            break;
        }
        case 164u: process->caret.window = 0u; break;
        case 165u:
            if (process->caret.window) {
                process->caret.x = (int16_t)win16_u16(args + 2u);
                process->caret.y = (int16_t)win16_u16(args);
            }
            break;
        case 166u: case 167u:
            if (process->caret.window && (!win16_u16(args) || process->caret.window == win16_u16(args))) {
                if (api->ordinal == 166u && process->caret.hidden < UINT16_MAX) ++process->caret.hidden;
                if (api->ordinal == 167u && process->caret.hidden) --process->caret.hidden;
            }
            break;
        case 183u: {
            uint8_t *point = pointer_at(process, win16_u32(args), 4u, 1);
            if (!point) return XXEMUL_STATUS_ADDRESS_FAULT;
            win16_put16(point, process->caret.window ? (uint16_t)process->caret.x : 0u);
            win16_put16(point + 2u, process->caret.window ? (uint16_t)process->caret.y : 0u);
            break;
        }
        default: break;
    }
    return XXEMUL_STATUS_OK;
}

static xxemul_status invoke_api(xxemul_win16 *process, const win16_api_entry *api)
{
    int cdecl_format = api->api == API_WVSPRINTF && api->ordinal == 420u;
    const uint8_t *frame = stack_frame(process, 4u + (cdecl_format ? 8u : api->bytes));
    if (!frame) return XXEMUL_STATUS_ADDRESS_FAULT;
    const uint8_t *args = frame + 4u;
    const uint16_t instance = win16_selector(process->instance_slot);
    const uint16_t psp = win16_selector(WIN16_PSP_SLOT);
    uint32_t result = 0u;
    int large = 0, init = 0;
    switch (api->api) {
        case API_EXIT: return finish_task(process, 0u);
        case API_FATAL_EXIT: return finish_task(process, win16_u16(args));
        case API_VERSION: result = win16_versions[process->profile].windows_version; large = 1; break;
        case API_EXE_VERSION: result = 0x030au; break;
        case API_FILE_VERSION_SIZE: case API_FILE_VERSION_INFO: {
            xxemul_status status = win16_file_version(process, args, api->api == API_FILE_VERSION_SIZE, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            large = 1;
            break;
        }
        case API_QUERY_VERSION: {
            xxemul_status status = win16_query_version(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            large = 1;
            break;
        }
        case API_INIT_TASK: {
            uint16_t low = process->stack_top > process->stack_size ? process->stack_top - process->stack_size : 0;
            uint8_t *dgroup = pointer_at(process, far_pointer(instance, 0u), 16u, 1);
            if (!dgroup) return XXEMUL_STATUS_ADDRESS_FAULT;
            win16_put16(dgroup + 10u, low);
            win16_put16(dgroup + 12u, process->stack_top);
            win16_put16(dgroup + 14u, process->stack_top);
            set_register(process, XXEMUL_X86_RBX, process->command_offset ? process->command_offset : 0x80u);
            set_register(process, XXEMUL_X86_RCX, low);
            set_register(process, XXEMUL_X86_RDX, process->show_command);
            set_register(process, XXEMUL_X86_RSI, 0u);
            set_register(process, XXEMUL_X86_RDI, instance);
            if (!win16_load_register(process, XXEMUL_X86_ES, psp)) return XXEMUL_STATUS_ADDRESS_FAULT;
            result = 1u;
            init = 1;
            break;
        }
        case API_INIT_APP: result = win16_u16(args) == instance ? 1u : 0u; break;
        case API_CATCH: case API_THROW: {
            /* The nine words of a Win16 CATCHBUF are guest values. Save
             * the continuation after the Pascal callee pops its argument. */
            xxemul_x86_state *state = &process->cpu->x86;
            const unsigned regs[] = {XXEMUL_X86_RBP, XXEMUL_X86_RSI, XXEMUL_X86_RDI, XXEMUL_X86_RBX};
            int saving = api->api == API_CATCH;
            uint8_t *buf = pointer_at(process, win16_u32(args + (saving ? 0u : 2u)), 18u, saving);
            if (!buf) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (saving) {
                memmove(buf, frame, 4u);
                win16_put16(buf + 4u, (uint16_t)(state->gpr[XXEMUL_X86_RSP] + 8u));
                win16_put16(buf + 6u, state->segment[XXEMUL_X86_SS]);
                win16_put16(buf + 8u, state->segment[XXEMUL_X86_DS]);
                for (unsigned i = 0; i < 4u; ++i) win16_put16(buf + 10u + 2u * i, (uint16_t)state->gpr[regs[i]]);
                result = 0u;
                break;
            }
            if (!win16_guest_code(process, win16_u32(buf)) ||
                !win16_load_register(process, XXEMUL_X86_SS, win16_u16(buf + 6u)) ||
                !win16_load_register(process, XXEMUL_X86_DS, win16_u16(buf + 8u)) ||
                !win16_load_register(process, XXEMUL_X86_CS, win16_u16(buf + 2u))) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (unsigned i = 0; i < 4u; ++i) set_register(process, regs[i], win16_u16(buf + 10u + 2u * i));
            state->ip = win16_u16(buf);
            set_register(process, XXEMUL_X86_RSP, win16_u16(buf + 4u));
            set_register(process, XXEMUL_X86_RAX, win16_u16(args));
            return XXEMUL_STATUS_OK;
        }
        case API_YIELD:
            /* Switch tasks after the far return, at the same boundary as PeekMessage. */
            result = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RAX];
            break;
        case API_WAIT_EVENT:
            if (!process->initial_event) {
                snprintf(process->error, sizeof(process->error), "Win16 WaitEvent requires a task event source");
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            process->initial_event = 0u;
            break;
        case API_MESSAGE_BOX: {
            xxemul_status status = message_box(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_MESSAGE_BEEP:
            /* Win16 has no guest system sound output. Complete this void alert silently. */
            result = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RAX];
            break;
        case API_WIN_HELP: {
            enum { HELP_QUIT = 0x0002u };
            /* With no running help viewer, closing is already complete. */
            result = win16_u16(args + 4u) == HELP_QUIT;
            break;
        }
        case API_POST_QUIT: process->quitting = 1u; process->quit_code = win16_u16(args); break;
        case API_REGISTER_WINDOW_MESSAGE: {
            xxemul_status status = register_window_message(process, win16_u32(args), &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_KEYBOARD_TYPE: { /* an enhanced 101-key keyboard with 12 function keys */
            uint16_t kind = win16_u16(args);
            result = kind == 0u ? 4u : kind == 2u ? 12u : 0u;
            break;
        }
        case API_KEYBOARD_CODE_PAGE: result = 437u; break;
        case API_TICK_COUNT: result = win16_tick_count(process); large = 1; break;
        case API_SET_TIMER:
            result = win16_set_timer(process, win16_u16(args + 8u), win16_u16(args + 6u),
                                     win16_u16(args + 4u), win16_u32(args));
            break;
        case API_KILL_TIMER: result = win16_kill_timer(process, win16_u16(args + 2u), win16_u16(args)); break;
        case API_CAPTURE:
            if (api->ordinal == 236u) result = process->window_capture;
            else if (api->ordinal == 19u) {
                process->window_capture = 0u;
                result = 1u;
            } else {
                uint16_t window = win16_u16(args);
                if (window && (window == process->window_handle || win16_resource_window_exists(process, window))) {
                    result = process->window_capture;
                    process->window_capture = window;
                }
            }
            break;
        case API_WINDOW_CLASS: {
            int callback = 0;
            if (api->ordinal == 107u && win16_u16(args + 6u) == 0x0010u) { /* DefWindowProc(WM_CLOSE) */
                uint16_t handle = win16_u16(args + 8u);
                if (handle && handle == process->window_handle) {
                    uint32_t destroyed = 0u;
                    xxemul_status status = win16_destroy_window(process, handle, &destroyed, &callback);
                    if (status != XXEMUL_STATUS_OK || callback) return status;
                    large = 1;
                    break;
                }
            }
            xxemul_status status = win16_window_api(process, api->ordinal, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            large = api->ordinal == 107u || api->ordinal == 111u || api->ordinal == 122u ||
                    api->ordinal == 135u || api->ordinal == 136u;
            break;
        }
        case API_RESOURCE_DIALOG: {
            int callback = 0;
            xxemul_status status = win16_resource_dialog_api(process, api->ordinal, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            large = api->ordinal == 101u;
            break;
        }
        case API_CREATE_DIALOG: {
            if ((win16_u32(args + 6u) >> 16u) || win16_u16(args + 4u) || process->window_handle || process->resource_dialog) {
                int callback = 0;
                xxemul_status status = win16_resource_dialog_api(process, api->ordinal, args, &result, &callback);
                if (status != XXEMUL_STATUS_OK || callback) return status;
                break;
            }
            int callback = 0;
            xxemul_status status = create_dialog(process, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback || process->callback_active) return status;
            break;
        }
        case API_UPDATE_WINDOW: {
            int callback = 0;
            xxemul_status status = win16_update_window(process, win16_u16(args), &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_INVALIDATE_RECT: {
            xxemul_status status = win16_invalidate_rect(process, win16_u16(args + 6u), win16_u32(args + 2u),
                                                        win16_u16(args) != 0u);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_INVALIDATE_RGN: {
            if (win16_u16(args + 2u)) {
                snprintf(process->error, sizeof(process->error), "Win16 GDI region objects are unavailable");
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            xxemul_status status = win16_invalidate_rect(process, win16_u16(args + 4u), 0u, win16_u16(args) != 0u);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_VALIDATE_RECT: {
            xxemul_status status = win16_validate_rect(process, win16_u16(args + 4u), win16_u32(args));
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_GET_UPDATE_RECT: {
            xxemul_status status = win16_get_update_rect(process, win16_u16(args + 6u), win16_u32(args + 2u), &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_WINDOW_RECT: case API_CLIENT_RECT: {
            uint16_t window = win16_u16(args + 4u);
            int32_t rect[4];
            if (!win16_resource_window_rect(process, window, api->api == API_WINDOW_RECT, rect)) break;
            uint8_t *target = pointer_at(process, win16_u32(args), 8u, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (unsigned index = 0; index < 4u; ++index) win16_put16(target + 2u * index, (uint16_t)rect[index]);
            result = 1u;
            break;
        }
        case API_CLIENT_TO_SCREEN: case API_SCREEN_TO_CLIENT: {
            int32_t origin[2];
            if (!win16_window_client_origin(process, win16_u16(args + 4u), origin)) break;
            uint8_t *point = pointer_at(process, win16_u32(args), 4u, 1);
            if (!point) return XXEMUL_STATUS_ADDRESS_FAULT;
            int direction = api->api == API_CLIENT_TO_SCREEN ? 1 : -1;
            for (unsigned index = 0u; index < 2u; ++index) {
                uint8_t *coordinate = point + 2u * index;
                win16_put16(coordinate, (uint16_t)((int16_t)win16_u16(coordinate) + direction * origin[index]));
            }
            break;
        }
        case API_MAP_WINDOW_POINTS: {
            int32_t source[2] = {0, 0}, destination[2] = {0, 0};
            uint16_t from = win16_u16(args + 8u), to = win16_u16(args + 6u), count = win16_u16(args);
            if ((from && !win16_window_client_origin(process, from, source)) ||
                (to && !win16_window_client_origin(process, to, destination))) break;
            if (count) {
                uint8_t *points = pointer_at(process, win16_u32(args + 2u), (size_t)count * 4u, 1);
                if (!points) return XXEMUL_STATUS_ADDRESS_FAULT;
                for (unsigned index = 0u; index < count; ++index) {
                    for (unsigned axis = 0u; axis < 2u; ++axis) {
                        uint8_t *coordinate = points + 4u * index + 2u * axis;
                        win16_put16(coordinate, (uint16_t)((int16_t)win16_u16(coordinate) + source[axis] - destination[axis]));
                    }
                }
            }
            result = (uint32_t)(uint16_t)(source[1] - destination[1]) << 16u | (uint16_t)(source[0] - destination[0]);
            large = 1;
            break;
        }
        case API_SET_RECT: {
            uint8_t *target = pointer_at(process, win16_u32(args + 8u), 8u, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (unsigned index = 0; index < 4u; ++index)
                win16_put16(target + 2u * index, win16_u16(args + 6u - 2u * index));
            break;
        }
        case API_RECT_OPERATION: {
            xxemul_status status = rectangle_operation(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_INFLATE_RECT: {
            uint8_t *target = pointer_at(process, win16_u32(args + 4u), 8u, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            int16_t dx = (int16_t)win16_u16(args + 2u);
            int16_t dy = (int16_t)win16_u16(args);
            win16_put16(target, (uint16_t)(win16_u16(target) - dx));
            win16_put16(target + 2u, (uint16_t)(win16_u16(target + 2u) - dy));
            win16_put16(target + 4u, (uint16_t)(win16_u16(target + 4u) + dx));
            win16_put16(target + 6u, (uint16_t)(win16_u16(target + 6u) + dy));
            break;
        }
        case API_INTERSECT_RECT: {
            uint8_t *target = pointer_at(process, win16_u32(args + 8u), 8u, 1);
            const uint8_t *left = pointer_at(process, win16_u32(args + 4u), 8u, 0);
            const uint8_t *right = pointer_at(process, win16_u32(args), 8u, 0);
            if (!target || !left || !right) return XXEMUL_STATUS_ADDRESS_FAULT;
            int16_t rect[4];
            for (unsigned index = 0u; index < 4u; ++index) {
                int16_t a = (int16_t)win16_u16(left + 2u * index);
                int16_t b = (int16_t)win16_u16(right + 2u * index);
                rect[index] = (index < 2u ? a > b : a < b) ? a : b;
            }
            result = rect[0] < rect[2] && rect[1] < rect[3];
            for (unsigned index = 0u; index < 4u; ++index)
                win16_put16(target + 2u * index, result ? (uint16_t)rect[index] : 0u);
            break;
        }
        case API_ADJUST_WINDOW_RECT: {
            uint8_t *target = pointer_at(process, win16_u32(args + 6u), 8u, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            uint32_t style = win16_u32(args + 2u);
            int border = style & UINT32_C(0x00440000) ? screen_metric(7u) :
                         style & UINT32_C(0x00800000) ? screen_metric(5u) : 0;
            int top = border + win16_window_caption_height(style) + (win16_u16(args) ? screen_metric(4u) : 0);
            win16_put16(target, (uint16_t)((int16_t)win16_u16(target) - border));
            win16_put16(target + 2u, (uint16_t)((int16_t)win16_u16(target + 2u) - top));
            win16_put16(target + 4u, (uint16_t)((int16_t)win16_u16(target + 4u) + border));
            win16_put16(target + 6u, (uint16_t)((int16_t)win16_u16(target + 6u) + border));
            result = 1u;
            break;
        }
        case API_DRAW_TEXT: {
            xxemul_status status = win16_draw_text(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_USER_TEXT: {
            int callback = 0;
            xxemul_status status = win16_user_text(process, api->ordinal, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            large = api->ordinal == 196u;
            break;
        }
        case API_USER_DRAW: {
            xxemul_status status = win16_user_draw(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_FILL_RECT: case API_DRAW_FOCUS_RECT: {
            int focus = api->api == API_DRAW_FOCUS_RECT;
            const uint8_t *rect_args = focus ? args : args + 2u;
            xxemul_status status = win16_draw_user_rect(process, win16_u16(rect_args + 4u), win16_u32(rect_args),
                                                        focus ? 0u : win16_u16(args), focus, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_BRING_TO_TOP:
            result = win16_bring_to_top(process, win16_u16(args));
            break;
        case API_MOVE_WINDOW: case API_SET_WINDOW_POS: {
            uint32_t ignored = 0u;
            if (win16_finish_window_call(process, &ignored)) {
                result = 1u;
                break;
            }
            uint16_t handle = win16_u16(args + (api->api == API_MOVE_WINDOW ? 10u : 12u));
            /* MoveWindow without a repaint is SWP_NOREDRAW. */
            uint16_t flags = api->api == API_SET_WINDOW_POS ? win16_u16(args) : win16_u16(args) ? 0u : 8u;
            int32_t before[4], after[4];
            int notify = !(flags & 1u) && win16_window_has_procedure(process, handle) &&
                         win16_resource_window_rect(process, handle, 0, before);
            if (!process->window_handle || handle != process->window_handle) {
                result = win16_resource_window_move(process, handle, flags, (int16_t)win16_u16(args + 8u),
                    (int16_t)win16_u16(args + 6u), (int16_t)win16_u16(args + 4u), (int16_t)win16_u16(args + 2u));
            } else {
                int repaint = (!(flags & 1u) && (process->window_width != (int16_t)win16_u16(args + 4u) ||
                                                 process->window_height != (int16_t)win16_u16(args + 2u))) ||
                              ((flags & 0x0040u) && !process->window_visible);
                if (!(flags & 1u)) {
                    process->window_width = (int16_t)win16_u16(args + 4u);
                    process->window_height = (int16_t)win16_u16(args + 2u);
                }
                if (!(flags & 2u)) {
                    process->window_x = (int16_t)win16_u16(args + 8u);
                    process->window_y = (int16_t)win16_u16(args + 6u);
                }
                if (flags & 0x0040u) process->window_style |= WIN16_WS_VISIBLE;
                if (flags & 0x0080u) process->window_style &= ~(uint32_t)WIN16_WS_VISIBLE;
                if (flags & 0x00c0u) process->window_visible = (process->window_style & WIN16_WS_VISIBLE) != 0u;
                if (repaint && !(flags & 8u)) (void)win16_invalidate_rect(process, handle, 0u, 1);
                result = 1u;
            }
            /* A child console computes its rows and columns in WM_SIZE before the first WM_PAINT. */
            if (result && notify && win16_resource_window_rect(process, handle, 0, after) &&
                (before[2] != after[2] || before[3] != after[3])) {
                int callback = 0;
                uint32_t size = (uint32_t)(uint16_t)after[3] << 16u | (uint16_t)after[2];
                xxemul_status status = win16_dispatch_message(process, handle, 5u, 0u, size, &ignored, &callback);
                if (status != XXEMUL_STATUS_OK || callback) return status;
            }
            break;
        }
        case API_SYSTEM_METRICS: result = screen_metric(win16_u16(args)); break;
        case API_DIALOG_BASE_UNITS: result = (uint32_t)WIN16_FONT_HEIGHT << 16u | WIN16_FONT_WIDTH; large = 1; break;
        case API_SYSTEM_COLOR: result = system_color(win16_u16(args)); large = 1; break;
        case API_DESKTOP_WINDOW: result = 0x0101u; break;
        case API_SET_WINDOWS_HOOK:
            if (api->ordinal == 121u) {
                /* As with SetWindowsHookEx, dispatch only in this guest task. */
                result = win16_set_windows_hook(process, (int16_t)win16_u16(args + 4u), win16_u32(args),
                                                instance, win16_task_handle(process));
                large = 1;
                break;
            }
            result = win16_set_windows_hook(process, (int16_t)win16_u16(args + 8u), win16_u32(args + 4u),
                                           win16_u16(args + 2u), win16_u16(args));
            large = 1;
            break;
        case API_UNHOOK_WINDOWS_HOOK:
            result = api->ordinal == 234u ?
                win16_remove_hook_proc(process, (int16_t)win16_u16(args + 4u), win16_u32(args)) :
                win16_unhook_windows_hook(process, win16_u32(args));
            break;
        case API_CALL_NEXT_HOOK: {
            int callback = 0;
            xxemul_status status = win16_call_next_hook(process, win16_u32(args + 8u), (int16_t)win16_u16(args + 6u),
                                                        win16_u16(args + 4u), win16_u32(args), &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            large = 1;
            break;
        }
        case API_SYSTEM_MENU: {
            xxemul_status status = win16_menu_api(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_SCROLL_BAR: {
            xxemul_status status = win16_scroll_api(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_SYSTEM_PARAMETERS: {
            enum { SPI_GETSCREENSAVEACTIVE = 16, SPI_SETSCREENSAVEACTIVE = 17 };
            const uint16_t action = win16_u16(args + 8u);
            if (win16_u16(args)) break;
            xxemul_win16 *session = process;
            while (session->parent_task) session = session->parent_task;
            if (action == SPI_GETSCREENSAVEACTIVE) {
                uint8_t *enabled = pointer_at(process, win16_u32(args + 2u), 2u, 1);
                if (!enabled) return XXEMUL_STATUS_ADDRESS_FAULT;
                win16_put16(enabled, session->screen_saver_active);
                result = 1u;
            } else if (action == SPI_SETSCREENSAVEACTIVE) {
                session->screen_saver_active = win16_u16(args + 6u) != 0u;
                result = 1u;
            }
            break;
        }
        case API_ACCELERATOR: {
            int callback = 0;
            xxemul_status status = win16_accelerator_api(process, api->ordinal, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_SHOW_WINDOW: {
            int callback = 0;
            xxemul_status status = win16_show_window(process, win16_u16(args + 2u), win16_u16(args), &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_IS_ICONIC: case API_IS_ZOOMED: case API_IS_WINDOW: case API_IS_WINDOW_VISIBLE: {
            uint16_t handle = win16_u16(args);
            if (handle == 0x0101u) result = api->api == API_IS_WINDOW || api->api == API_IS_WINDOW_VISIBLE;
            else if (handle && handle == process->window_handle) {
                if (api->api == API_IS_ICONIC) result = (process->window_style & WIN16_WS_MINIMIZE) != 0u;
                else if (api->api == API_IS_ZOOMED) result = (process->window_style & WIN16_WS_MAXIMIZE) != 0u;
                else result = api->api == API_IS_WINDOW || process->window_visible;
            } else if (api->api == API_IS_WINDOW) result = win16_resource_window_exists(process, handle);
            else if (api->api == API_IS_WINDOW_VISIBLE) result = win16_resource_window_visible(process, handle);
            break;
        }
        case API_DESTROY_WINDOW: {
            int callback = 0;
            xxemul_status status = win16_destroy_window(process, win16_u16(args), &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_GET_PROP: case API_SET_PROP: case API_REMOVE_PROP: result = window_property(process, api->api, args); break;
        case API_GLOBAL_ATOM: {
            xxemul_status status = global_atom_api(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_SHELL_REGISTRY_KEY:
            /* The Windows 3.1 registration database defines HKEY_CLASSES_ROOT (1) only. */
            large = 1;
            if (win16_u32(args + api->bytes - 4u) == 1u) {
                if (api->ordinal == 3u) break; /* The predefined root remains open. */
                snprintf(process->error, sizeof(process->error), "Win16 class registration database is unavailable");
                return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            result = 2u; /* ERROR_BADKEY */
            break;
        case API_LOAD_ICON: result = load_icon(process, win16_u16(args + 4u), win16_u32(args)); break;
        case API_DESTROY_ICON: result = destroy_icon(process, win16_u16(args)); break;
        case API_LOAD_BITMAP: result = win16_load_bitmap(process, win16_u16(args + 4u), win16_u32(args)); break;
        case API_LOAD_CURSOR: result = load_cursor(process, win16_u16(args + 4u), win16_u32(args)); break;
        case API_DESTROY_CURSOR:
            /* Stock and module resource cursors are shared. DestroyCursor only accepts an owned cursor. */
            break;
        case API_SET_CURSOR: {
            uint16_t cursor = win16_u16(args);
            unsigned index = (unsigned)cursor - WIN16_MODULE_CURSOR_BASE;
            if (!cursor || stock_cursor(cursor) ||
                (index < sizeof(process->module_cursors) / sizeof(process->module_cursors[0]) &&
                 process->module_cursors[index].module)) {
                result = process->current_cursor;
                process->current_cursor = cursor;
            }
            break;
        }
        case API_STOCK_OBJECT: {
            uint16_t index = win16_u16(args);
            if (index <= 16u && index != 9u) result = WIN16_STOCK_OBJECT_FIRST + index;
            break;
        }
        case API_GET_DC: result = win16_get_dc(process, win16_u16(args)); break;
        case API_GET_WINDOW_DC: result = win16_get_window_dc(process, win16_u16(args)); break;
        case API_RELEASE_DC: result = win16_release_dc(process, win16_u16(args + 2u), win16_u16(args)); break;
        case API_PAINT_WINDOW: {
            int callback = 0;
            xxemul_status status = win16_paint_window(process, win16_u16(args + 4u), win16_u32(args), api->ordinal == 39u,
                                                      &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_GDI_DC: {
            xxemul_status status = win16_gdi_dc_api(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            unsigned ordinal = api->ordinal;
            large = ordinal == 1u || ordinal == 9u || (ordinal >= 11u && ordinal <= 14u) ||
                    ordinal == 20u || ordinal == 31u || ordinal == 74u || ordinal == 83u || ordinal == 91u ||
                    ordinal == 106u || ordinal == 154u || (ordinal >= 94u && ordinal <= 97u);
            break;
        }
        case API_WING: {
            xxemul_status status = win16_wing_api(process, api->ordinal, args, &result, &large);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_MULTIMEDIA: {
            xxemul_status status = win16_multimedia_api(process, api->ordinal, args, &result, &large);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_SYSTEM: {
            xxemul_status status = system_api(process, api, args, &result, &large);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_MUL_DIV: {
            int32_t divisor = (int16_t)win16_u16(args);
            int32_t product = (int32_t)(int16_t)win16_u16(args + 4u) * (int16_t)win16_u16(args + 2u);
            result = 0x8000u;
            if (!divisor) break;
            if (divisor < 0) {
                divisor = -divisor;
                product = -product;
            }
            int32_t rounded = (product + (product < 0 ? -(divisor / 2) : divisor / 2)) / divisor;
            if (rounded >= INT16_MIN && rounded <= INT16_MAX) result = (uint16_t)rounded;
            break;
        }
        case API_ENUM_FONT_FAMILIES: {
            int callback = 0;
            xxemul_status status = win16_enum_font_families(process, args, &result, &callback);
            if (status != XXEMUL_STATUS_OK || callback) return status;
            break;
        }
        case API_CREATE_SOLID_BRUSH: result = create_brush(process, win16_u32(args), 0); break;
        case API_CREATE_HATCH_BRUSH:
            if (win16_u16(args + 4u) <= 5u) {
                result = create_brush(process, win16_u32(args), 0);
                if (result) process->brush_hatches[result - WIN16_SOLID_BRUSH_FIRST] = (uint8_t)(1u + win16_u16(args + 4u));
            }
            break;
        case API_CREATE_BRUSH_INDIRECT: {
            enum { BS_SOLID = 0, BS_NULL = 1, LOGBRUSH_SIZE = 8 };
            const uint8_t *brush = pointer_at(process, win16_u32(args), LOGBRUSH_SIZE, 0);
            if (!brush) break;
            uint16_t style = win16_u16(brush);
            if (style == BS_SOLID || style == BS_NULL)
                result = create_brush(process, win16_u32(brush + 2u), style == BS_NULL);
            break;
        }
        case API_DELETE_OBJECT: {
            uint16_t handle = win16_u16(args);
            if (handle >= WIN16_SOLID_BRUSH_FIRST &&
                handle < WIN16_SOLID_BRUSH_FIRST + sizeof(process->solid_brush_colors) / sizeof(*process->solid_brush_colors)) {
                unsigned index = handle - WIN16_SOLID_BRUSH_FIRST;
                uint16_t mask = (uint16_t)(1u << index);
                if ((process->solid_brushes_in_use & mask) && !win16_gdi_object_selected(process, handle)) {
                    process->solid_brushes_in_use &= (uint16_t)~mask;
                    process->hollow_brushes &= (uint16_t)~mask;
                    process->solid_brush_colors[index] = 0u;
                    process->brush_hatches[index] = 0u;
                    result = 1u;
                }
            } else if (handle >= WIN16_STOCK_OBJECT_FIRST && handle <= WIN16_STOCK_OBJECT_FIRST + 16u &&
                       handle != WIN16_STOCK_OBJECT_FIRST + 9u) result = 1u;
            else if (handle >= WIN16_PEN_FIRST && handle < WIN16_PEN_FIRST + WIN16_PEN_COUNT)
                result = win16_delete_pen(process, handle);
            else if (handle >= WIN16_FONT_FIRST && handle < WIN16_FONT_FIRST + WIN16_FONT_COUNT)
                result = win16_delete_font(process, handle);
            else if (handle >= WIN16_REGION_FIRST && handle < WIN16_REGION_FIRST + WIN16_REGION_COUNT)
                result = win16_delete_region(process, handle);
            else if (handle >= WIN16_PALETTE_FIRST && handle < WIN16_PALETTE_FIRST + WIN16_PALETTE_COUNT)
                result = win16_delete_palette(process, handle);
            else result = win16_delete_bitmap(process, handle);
            break;
        }
        case API_LOAD_STRING: {
            uint16_t handle = win16_u16(args + 8u), id = win16_u16(args + 6u);
            int16_t capacity = (int16_t)win16_u16(args);
            const uint8_t *string;
            size_t length;
            const win16_library *library = library_from_handle(process, handle);
            if (capacity > 0 && (!handle || handle == instance || library)) {
                uint8_t *target = pointer_at(process, win16_u32(args + 2u), (size_t)capacity, 1);
                if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
                target[0] = 0;
                const win16_resources *resources = library ? library->resources : process->resources;
                if (xxemul_win16_resources_string(resources, id, &string, &length) == XXEMUL_STATUS_OK) {
                    if (length >= (size_t)capacity) length = (size_t)capacity - 1u;
                    memcpy(target, string, length);
                    target[length] = 0;
                    result = (uint32_t)length;
                }
            }
            break;
        }
        case API_GET_MESSAGE: case API_PEEK_MESSAGE: {
            int peeking = api->api == API_PEEK_MESSAGE;
            const uint8_t *filter_args = args + (peeking ? 2u : 0u);
            win16_message_filter filter = {
                win16_u16(filter_args + 4u), win16_u16(filter_args + 2u), win16_u16(filter_args),
                win16_resource_window_child, process, (uint8_t)win16_mouse_hook_active(process)
            };
            if (filter.hwnd && filter.hwnd != UINT16_MAX && filter.hwnd != process->window_handle &&
                filter.hwnd != 0x0101u && !win16_resource_window_exists(process, filter.hwnd)) {
                result = peeking ? 0u : UINT16_MAX;
                break;
            }
            win16_message message;
            uint32_t tick = win16_tick_count(process);
            int remove = !peeking || (win16_u16(args) & WIN16_PM_REMOVE);
            win16_message_result queued;
            for (;;) {
                queued = win16_messages_receive(process, &filter, 0, tick, &message);
                if (queued != WIN16_MESSAGE_READY || !message.mouse_input) break;
                if (!pointer_at(process, win16_u32(filter_args + 6u), WIN16_MSG16_SIZE, 1)) return XXEMUL_STATUS_ADDRESS_FAULT;
                uint32_t consumed = 0u;
                int callback = 0;
                xxemul_status status = win16_mouse_hook(process, &message, remove, &consumed, &callback);
                if (status != XXEMUL_STATUS_OK || callback) return status;
                if (!consumed) break;
                (void)win16_messages_receive(process, &filter, 1, tick, &message);
            }
            /* A pending serial receive delivers WM_COMMNOTIFY, ahead of timers. */
            int comm = queued == WIN16_MESSAGE_NONE && win16_receive_comm(process, &filter, 0, &message);
            if (comm) queued = WIN16_MESSAGE_READY;
            int paint = queued == WIN16_MESSAGE_NONE && win16_receive_paint(process, &filter, 0, tick, &message);
            if (paint) queued = WIN16_MESSAGE_READY;
            int timer = queued == WIN16_MESSAGE_NONE;
            if (timer) {
                if (!peeking && process->child_schedule == WIN16_PARENT_RUNNING) {
                    /* A blocking GetMessage yields before advancing time to the next timer. */
                    process->child_schedule = WIN16_CHILD_RUNNING;
                    return XXEMUL_STATUS_OK;
                }
                if (!win16_receive_timer(process, &filter, !peeking && !win16_first_task(process)->real_time, 0, &message)) {
                    if (!peeking) return XXEMUL_STATUS_INPUT_REQUIRED;
                    break;
                }
                queued = WIN16_MESSAGE_READY;
            }
            uint8_t *target = pointer_at(process, win16_u32(filter_args + 6u), WIN16_MSG16_SIZE, 1);
            if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (remove) {
                if (!paint && queued != WIN16_MESSAGE_NONE) win16_repeat_paints(process);
                if (comm) (void)win16_receive_comm(process, &filter, 1, &message);
                else if (paint) (void)win16_receive_paint(process, &filter, 1, tick, &message);
                else if (timer) (void)win16_receive_timer(process, &filter, 0, 1, &message);
                else (void)win16_messages_receive(process, &filter, 1, tick, &message);
            }
            win16_message_encode(target, &message);
            result = peeking || queued == WIN16_MESSAGE_READY;
            break;
        }
        case API_POST_MESSAGE: {
            win16_message message = {win16_u16(args + 8u), win16_u16(args + 6u), win16_u16(args + 4u),
                                     win16_u32(args), win16_tick_count(process), 0, 0, 0u};
            if (message.hwnd == UINT16_MAX) message.hwnd = process->window_handle;
            if (!message.hwnd || message.hwnd == process->window_handle || win16_resource_window_exists(process, message.hwnd))
                result = (uint32_t)win16_messages_post(&process->messages, &message);
            break;
        }
        case API_TRANSLATE_MESSAGE: case API_DISPATCH_MESSAGE: {
            const uint8_t *source = pointer_at(process, win16_u32(args), WIN16_MSG16_SIZE, 0);
            if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
            win16_message message;
            win16_message_decode(&message, source);
            if (api->api == API_DISPATCH_MESSAGE) {
                int callback = 0;
                xxemul_status status = message.id == WIN16_WM_TIMER && message.lparam ?
                    win16_dispatch_timer(process, &message, &result, &callback) :
                    win16_dispatch_message(process, message.hwnd, message.id, message.wparam, message.lparam, &result, &callback);
                if (status != XXEMUL_STATUS_OK || callback) return status;
                large = 1;
            }
            break;
        }
        case API_MODULE_NAME: {
            uint16_t length = win16_u16(args), handle = win16_u16(args + 6u);
            const win16_library *library = library_from_handle(process, handle);
            const xxemul_win16 *task = !handle || handle == instance || handle == win16_selfload_module(process) ?
                                      process : module_task_from_handle(process, handle);
            if (length && (task || library)) {
                uint8_t *target = pointer_at(process, win16_u32(args + 2u), length, 1);
                if (!target) return XXEMUL_STATUS_ADDRESS_FAULT;
                const char *path = library ? library->path : task->image_path;
                result = (uint32_t)strlen(path);
                if (result >= length) result = length - 1u;
                memcpy(target, path, result);
                target[result] = 0;
            }
            break;
        }
        case API_MODULE_HANDLE:
            result = far_pointer(instance, module_handle(process, win16_u32(args)));
            large = 1;
            break;
        case API_MODULE_USAGE: result = module_usage(process, win16_u16(args)); break;
        case API_PROC_ADDRESS:
            result = proc_address(process, win16_u16(args + 4u), win16_u32(args));
            large = 1;
            break;
        case API_MAKE_PROC_INSTANCE: result = make_proc_instance(process, win16_u32(args + 2u), win16_u16(args)); large = 1; break;
        case API_FREE_PROC_INSTANCE: free_proc_instance(process, win16_u32(args)); break;
        case API_LOAD_LIBRARY: {
            uint32_t address = win16_u32(args);
            uint16_t handle = address >> 16u ? module_handle(process, address) : 0u;
            if (handle >= KERNEL_MODULE && handle <= LAST_BUILTIN_MODULE) {
                result = handle;
                break;
            }
            int pending;
            xxemul_status status = win16_library_load(process, guest_string(process, address, NULL), &result, &pending);
            if (status != XXEMUL_STATUS_OK || pending) return status;
            if (result == 2u) result = builtin_library(guest_string(process, address, NULL));
            break;
        }
        case API_FREE_LIBRARY: {
            int pending;
            xxemul_status status = win16_library_free(process, win16_u16(args), win16_u16(frame + 2u), &pending);
            if (status != XXEMUL_STATUS_OK || pending) return status;
            break;
        }
        case API_DDE: {
            xxemul_status status = win16_dde_api(process, api->ordinal, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            large = api->ordinal == 7u || api->ordinal == 21u || api->ordinal == 23u || api->ordinal == 27u;
            break;
        }
        case API_PRIVATE_PROFILE_STRING: {
            xxemul_status status = win16_read_profile_string(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_PRIVATE_PROFILE_INTEGER: {
            xxemul_status status = win16_read_profile_integer(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_WRITE_PRIVATE_PROFILE_STRING: {
            xxemul_status status = win16_write_profile_string(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_DOS_ENV: result = far_pointer(win16_selector(WIN16_ENV_SLOT), 0u); large = 1; break;
        case API_WIN_FLAGS: result = WIN16_WINDOWS_FLAGS; large = 1; break;
        case API_WIN87_MATH: {
            xxemul_x86_state *state = &process->cpu->x86;
            uint16_t operation = (uint16_t)state->gpr[XXEMUL_X86_RBX];
            switch (operation) {
                case 0u: case 1u: case 2u:
                    xxemul_x86_reset_x87(process->cpu);
                    if (operation == 0u) state->flags &= ~UINT64_C(1);
                    if (operation == 2u) process->x87_exception_handler = 0u;
                    break;
                case 3u: {
                    uint16_t offset = (uint16_t)state->gpr[XXEMUL_X86_RAX];
                    uint16_t selector = state->segment[XXEMUL_X86_DS];
                    const uint8_t *descriptor = get_descriptor(process, selector);
                    if (!descriptor || !(descriptor[5] & 8u)) {
                        /* Borland's runtime supplies its handler in DX:AX. */
                        selector = (uint16_t)state->gpr[XXEMUL_X86_RDX];
                        descriptor = get_descriptor(process, selector);
                    }
                    if (!selector && !offset) process->x87_exception_handler = 0u;
                    else if (!descriptor || !(descriptor[5] & 8u) || offset > win16_u16(descriptor))
                        return XXEMUL_STATUS_ADDRESS_FAULT;
                    else process->x87_exception_handler = far_pointer(selector, offset);
                    result = offset;
                    break;
                }
                case 10u:
                    for (unsigned index = 0; index < 8u; ++index)
                        if (((process->cpu->x87_tags >> (index * 2u)) & 3u) != 3u) ++result;
                    break;
                case 11u: result = 1u; break;
                default:
                    snprintf(process->error, sizeof(process->error), "Unsupported Win16 WIN87EM operation BX=%04X", (unsigned)operation);
                    return XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
            break;
        }
        case API_DRIVE_TYPE: {
            unsigned drive = win16_u16(args);
            result = drive < WIN16_DRIVE_COUNT ? (drive_root(process, drive) ? 3u : 1u) : 0u;
            break;
        }
        case API_WINDOWS_DIRECTORY: case API_SYSTEM_DIRECTORY: {
            const char *path = api->api == API_WINDOWS_DIRECTORY ? "C:\\WINDOWS" : "C:\\WINDOWS\\SYSTEM";
            size_t length = strlen(path);
            uint16_t capacity = win16_u16(args);
            if (capacity <= length) result = (uint32_t)(length + 1u);
            else {
                uint8_t *destination = pointer_at(process, win16_u32(args + 2u), length + 1u, 1);
                if (!destination) return XXEMUL_STATUS_ADDRESS_FAULT;
                (void)make_guest_directory(process, "C:\\WINDOWS");
                if (api->api == API_SYSTEM_DIRECTORY) (void)make_guest_directory(process, path);
                memcpy(destination, path, length + 1u);
                result = (uint32_t)length;
            }
            break;
        }
        case API_WIN_EXEC: result = xxemul_win16_exec_child(process, guest_string(process, win16_u32(args + 2u), NULL), win16_u16(args)); break;
        case API_SHELL_EXECUTE: {
            uint32_t directory_address = win16_u32(args + 2u), parameters_address = win16_u32(args + 6u);
            uint32_t file_address = win16_u32(args + 10u), verb_address = win16_u32(args + 14u);
            const char *directory = directory_address ? guest_string(process, directory_address, NULL) : "";
            const char *parameters = parameters_address ? guest_string(process, parameters_address, NULL) : "";
            const char *file = file_address ? guest_string(process, file_address, NULL) : "";
            const char *verb = verb_address ? guest_string(process, verb_address, NULL) : "";
            if (!directory || !parameters || !file || !verb) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (*verb && !equal_name(verb, "open")) result = 31u; /* SE_ERR_NOASSOC. */
            else result = win16_shell_execute(process, file, parameters, directory, win16_u16(args));
            break;
        }
        case API_ALLOC_SELECTOR: result = alloc_selector(process, win16_u16(args)); break;
        case API_ALLOC_DATA_ALIAS: case API_ALLOC_CODE_ALIAS: {
            uint16_t source = win16_u16(args);
            if (source && (result = alloc_selector(process, source)))
                descriptor_slot(process, result >> 3u)[5] = api->api == API_ALLOC_CODE_ALIAS ? 0xfbu : 0xf3u;
            break;
        }
        case API_FREE_SELECTOR: {
            uint16_t selector = win16_u16(args);
            if (alias_selector(process, selector)) {
                process->selector_aliases[selector >> 3u] = 0u;
                win16_set_descriptor(process, selector >> 3u, 0u, 0);
            } else result = selector;
            break;
        }
        case API_PRESTO_CHANGO_SELECTOR: {
            uint16_t destination = win16_u16(args);
            uint16_t source_selector = win16_u16(args + 2u);
            const uint8_t *source = guest_alias_source(process, source_selector);
            if (source && (destination == source_selector || alias_selector(process, destination))) {
                uint8_t *descriptor = descriptor_slot(process, destination >> 3u);
                if (descriptor != source) memcpy(descriptor, source, 8u);
                descriptor[5] ^= 8u;
                result = destination;
            }
            break;
        }
        case API_SELECTOR_ACCESS_RIGHTS: {
            uint16_t selector = win16_u16(args + 4u);
            const uint8_t *descriptor = guest_alias_source(process, selector);
            if (!descriptor) break;
            if (!win16_u16(args + 2u)) result = descriptor[5] | (uint16_t)(descriptor[6] & 0xf0u) << 8u;
            else {
                uint16_t rights = win16_u16(args);
                if (!(rights & 0xf004u)) descriptor_slot(process, selector >> 3u)[5] = (uint8_t)(0xf0u | (rights & 0x0fu));
            }
            break;
        }
        case API_SELFLOAD_ALLOC:
            result = win16_selfload_allocate(process, win16_u16(args + 4u), win16_u16(args + 2u), win16_u16(args));
            large = 1;
            break;
        case API_SELFLOAD_ENTRY:
            result = win16_selfload_entry(process, win16_u16(args + 2u), win16_u16(args));
            set_register(process, XXEMUL_X86_RCX, win16_u16(args + 2u));
            large = 1;
            break;
        case API_SELFLOAD_OWNER: win16_selfload_set_owner(process, win16_u16(args + 2u), win16_u16(args)); break;
        case API_PATCH_CODE_HANDLE: result = win16_selfload_patch_code(process, win16_u16(args)); large = 1; break;
        case API_FILE_CREATE: case API_FILE_OPEN: {
            uint16_t error;
            result = open_file(process, win16_u32(args + 2u), win16_u16(args), api->api == API_FILE_CREATE, &error);
            break;
        }
        case API_OPEN_FILE: case API_LZ_OPEN_FILE: {
            xxemul_status status = legacy_open_file(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_LZ_COPY_FILE:
            result = (uint32_t)copy_lz_file(process, win16_u16(args + 2u), win16_u16(args));
            large = 1;
            break;
        case API_LZ_CLOSE: case API_LZ_DONE:
            if (api->api == API_LZ_CLOSE) (void)close_file(process, win16_u16(args));
            result = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RAX];
            break;
        case API_LZ_START: result = 1u; break;
        case API_FILE_CLOSE: result = close_file(process, win16_u16(args)); break;
        case API_FILE_READ: case API_FILE_WRITE:
            result = file_transfer(process, win16_u16(args + 6u), win16_u32(args + 2u), win16_u16(args), api->api == API_FILE_WRITE);
            break;
        case API_HUGE_FILE_READ: case API_HUGE_FILE_WRITE:
            result = file_transfer(process, win16_u16(args + 8u), win16_u32(args + 4u),
                                   win16_u32(args), api->api == API_HUGE_FILE_WRITE);
            large = 1;
            break;
        case API_FILE_SEEK: result = seek_file(process, win16_u16(args + 6u), win16_u32(args + 2u), win16_u16(args)); large = 1; break;
        case API_FIND_RESOURCE: {
            uint16_t module = win16_u16(args + 8u);
            const win16_resources *resources = win16_module_resources(process, module ? module : instance);
            if (!resources) break;
            uint32_t raw_type = win16_u32(args), raw_name = win16_u32(args + 4u);
            const char *type = raw_type >> 16u ? guest_string(process, raw_type, NULL) : NULL;
            const char *name = raw_name >> 16u ? guest_string(process, raw_name, NULL) : NULL;
            if ((!type && (raw_type >> 16u)) || (!name && (raw_name >> 16u))) return XXEMUL_STATUS_ADDRESS_FAULT;
            result = win16_resource_find(resources, (uint16_t)raw_type, type, (uint16_t)raw_name, name);
            break;
        }
        case API_LOAD_RESOURCE: case API_SIZEOF_RESOURCE: case API_ACCESS_RESOURCE: {
            uint16_t module = win16_u16(args + 2u), resource = win16_u16(args);
            if (api->api == API_ACCESS_RESOURCE) result = UINT16_MAX;
            if (api->api == API_SIZEOF_RESOURCE) large = 1;
            if (!module) module = instance;
            if (api->api == API_LOAD_RESOURCE) result = load_image_resource(process, module, resource);
            else {
                uint32_t offset;
                size_t size;
                if (win16_resource_data(win16_module_resources(process, module), resource, &size, &offset))
                    result = api->api == API_ACCESS_RESOURCE ? access_image_resource(process, module, offset) : (uint32_t)size;
            }
            break;
        }
        case API_FREE_RESOURCE: result = free_image_resource(process, win16_u16(args)); break;
        case API_GLOBAL_ALLOC: result = global_alloc(process, win16_u32(args), win16_u16(args + 4u)); break;
        case API_GLOBAL_REALLOC: result = global_realloc(process, win16_u16(args + 6u), win16_u32(args + 2u), win16_u16(args)); break;
        case API_LOCK_SEGMENT: case API_UNLOCK_SEGMENT: {
            uint16_t selector = win16_u16(args);
            if (selector == UINT16_MAX) selector = process->cpu->x86.segment[XXEMUL_X86_DS];
            if (get_descriptor(process, selector)) {
                uint8_t *locks = &process->segment_locks[selector >> 3u];
                if (api->api == API_LOCK_SEGMENT) {
                    if (*locks < UINT8_MAX) { ++*locks; result = selector; }
                } else if (*locks) --*locks;
            }
            break;
        }
        case API_GLOBAL_HANDLE: {
            uint16_t selector = win16_selfload_global_selector(process, win16_u16(args));
            if (get_descriptor(process, selector) && !alias_selector(process, selector))
                result = far_pointer(selector, win16_selfload_global_handle(process, selector));
            large = 1;
            break;
        }
        case API_GLOBAL_COMPACT:
            if (free_dynamic_slot(process)) result = WIN16_SEGMENT_SIZE;
            large = 1;
            break;
        case API_GET_FREE_SPACE:
            for (unsigned i = 0u; i < WIN16_DYNAMIC_SEGMENTS; ++i)
                if (win16_dynamic_slot_available(process, process->first_dynamic_slot + i)) result += WIN16_SEGMENT_SIZE;
            large = 1;
            break;
        case API_GLOBAL_FREE: case API_GLOBAL_LOCK: case API_GLOBAL_UNLOCK: case API_GLOBAL_SIZE: {
            uint16_t handle = win16_u16(args);
            const uint8_t *descriptor = alias_selector(process, handle) ? NULL : get_descriptor(process, handle);
            unsigned slot = handle >> 3u;
            unsigned resource = slot - process->first_dynamic_slot;
            if (resource >= WIN16_DYNAMIC_SEGMENTS) resource = WIN16_DYNAMIC_SEGMENTS;
            if (api->api == API_GLOBAL_FREE) {
                if (discarded_global(process, handle)) release_global_slot(process, slot);
                else if (descriptor && slot >= process->first_dynamic_slot && !library_owns_slot(process, slot)) {
                    if (resource == WIN16_DYNAMIC_SEGMENTS || !process->loaded_resources[resource].owner)
                        release_global_slot(process, slot);
                    else if (process->loaded_resources[resource].segments)
                        release_resource_slots(process, slot, process->loaded_resources[resource].segments);
                    else result = handle;
                }
                else result = handle;
            } else if (api->api == API_GLOBAL_LOCK) {
                if (descriptor && process->segment_locks[slot] < UINT8_MAX) {
                    ++process->segment_locks[slot];
                result = far_pointer(win16_selfload_global_selector(process, handle), 0u);
                }
                set_register(process, XXEMUL_X86_RCX, (uint16_t)(result >> 16u));
                large = 1;
            } else if (api->api == API_GLOBAL_UNLOCK) {
                if (descriptor && process->segment_locks[slot]) result = --process->segment_locks[slot] != 0u;
            }
            else if (api->api == API_GLOBAL_SIZE) {
                if (descriptor) {
                    size_t size;
                    if (resource < WIN16_DYNAMIC_SEGMENTS && process->loaded_resources[resource].huge_size)
                        result = process->loaded_resources[resource].huge_size;
                    else if (resource < WIN16_DYNAMIC_SEGMENTS && process->loaded_resources[resource].segments && win16_resource_data(
                            win16_module_resources(process, process->loaded_resources[resource].module),
                            process->loaded_resources[resource].resource, &size, NULL))
                        result = (uint32_t)size;
                    else result = 1u + win16_u16(descriptor);
                }
                large = 1;
            }
            break;
        }
        case API_LOCAL_INIT: {
            win16_local_arena arena = local_arena_for(process, win16_u16(args + 4u));
            result = local_init(process, &arena, win16_u16(args + 2u), win16_u16(args));
            break;
        }
        case API_LOCAL_ALLOC: {
            win16_local_arena arena = local_arena_for(process, 0u);
            result = local_alloc(process, &arena, win16_u16(args), win16_u16(args + 2u));
            break;
        }
        case API_LOCAL_REALLOC: {
            win16_local_arena arena = local_arena_for(process, 0u);
            result = local_realloc(process, &arena, win16_u16(args + 4u), win16_u16(args + 2u), win16_u16(args));
            break;
        }
        case API_LOCAL_FREE: {
            win16_local_arena arena = local_arena_for(process, 0u);
            result = local_free(&arena, win16_u16(args));
            break;
        }
        case API_LOCAL_LOCK: case API_LOCAL_UNLOCK: case API_LOCAL_FLAGS: {
            win16_local_arena arena = local_arena_for(process, 0u);
            uint16_t handle = win16_u16(args);
            struct win16_local_block *block = *local_handle_link(&arena, handle);
            if (api->api == API_LOCAL_LOCK) {
                large = 1;
                if (!block || !block->size) break;
                if ((handle & 2u) && block->locks < LOCAL_MAX_LOCKS) ++block->locks;
                result = block->address;
            } else if (api->api == API_LOCAL_UNLOCK) {
                if (block && block->locks) result = --block->locks;
            } else if (block) result = block->attributes | block->locks | (block->size ? 0u : LOCAL_DISCARDED);
            else result = UINT16_MAX;
            break;
        }
        case API_HUGE_MOVE: {
            uint32_t length = win16_u32(args);
            if (length) {
                const uint8_t *source = win16_huge_pointer(process, win16_u32(args + 4u), length, 0);
                uint8_t *destination = win16_huge_pointer(process, win16_u32(args + 8u), length, 1);
                if (!source || !destination) return XXEMUL_STATUS_ADDRESS_FAULT;
                memmove(destination, source, length);
            }
            break;
        }
        case API_STRING_LEN: case API_STRING_COPY: case API_STRING_APPEND: case API_DEBUG_OUT: {
            uint32_t source_address = win16_u32(args);
            if (api->api == API_STRING_LEN && !source_address) break;
            size_t length;
            const char *source = guest_string(process, source_address, &length);
            if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (api->api == API_STRING_LEN) result = (uint16_t)length;
            else if (api->api == API_DEBUG_OUT) (void)xxemul_emit_output(process->cpu, 2, source, length);
            else {
                result = win16_u32(args + 4u);
                size_t used = 0u;
                if (api->api == API_STRING_APPEND && !guest_string(process, result, &used))
                    return XXEMUL_STATUS_ADDRESS_FAULT;
                uint8_t *destination = pointer_at(process, result, used + length + 1u, 1);
                if (!destination) return XXEMUL_STATUS_ADDRESS_FAULT;
                memmove(destination + used, source, length + 1u);
                large = 1;
            }
            break;
        }
        case API_STRING_COPY_BOUNDED: {
            uint16_t capacity = win16_u16(args);
            result = win16_u32(args + 6u);
            large = 1;
            if (!capacity) break;
            uint32_t source_address = win16_u32(args + 2u);
            const uint8_t *source = pointer_at(process, source_address, 0u, 0);
            if (!source) return XXEMUL_STATUS_ADDRESS_FAULT;
            size_t available = win16_guest_segment_size(process, (uint16_t)(source_address >> 16u)) - (uint16_t)source_address;
            size_t limit = capacity - 1u;
            size_t scan = available < limit ? available : limit;
            const uint8_t *end = memchr(source, 0, scan);
            if (!end && scan != limit) return XXEMUL_STATUS_ADDRESS_FAULT;
            size_t length = end ? (size_t)(end - source) : limit;
            uint8_t *destination = pointer_at(process, result, length + 1u, 1);
            if (!destination) return XXEMUL_STATUS_ADDRESS_FAULT;
            memmove(destination, source, length);
            destination[length] = 0u;
            break;
        }
        case API_STRING_COMPARE: case API_STRING_COMPARE_INSENSITIVE: {
            const char *a = guest_string(process, win16_u32(args + 4u), NULL), *b = guest_string(process, win16_u32(args), NULL);
            if (!a || !b) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (api->api == API_STRING_COMPARE) {
                int order = strcmp(a, b);
                result = order < 0 ? UINT16_MAX : order != 0 ? 1u : 0u;
            } else {
                while (*a && ansi_upper((uint8_t)*a) == ansi_upper((uint8_t)*b)) { ++a; ++b; }
                unsigned x = ansi_upper((uint8_t)*a), y = ansi_upper((uint8_t)*b);
                result = x < y ? UINT16_MAX : x != y ? 1u : 0u;
            }
            break;
        }
        case API_ANSI_UPPER: case API_ANSI_LOWER: {
            uint8_t (*convert)(uint8_t) = api->api == API_ANSI_LOWER ? ansi_lower : ansi_upper;
            result = win16_u32(args);
            if (!(result >> 16u)) result = convert((uint8_t)result);
            else {
                size_t length;
                if (!guest_string(process, result, &length)) return XXEMUL_STATUS_ADDRESS_FAULT;
                uint8_t *text = pointer_at(process, result, length + 1u, 1);
                if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
                for (size_t i = 0; i < length; ++i) text[i] = convert(text[i]);
            }
            large = 1;
            break;
        }
        case API_ANSI_UPPER_BUFFER: {
            size_t length = win16_u16(args);
            if (!length) break;
            uint8_t *text = pointer_at(process, win16_u32(args + 2u), length, 1);
            if (!text) return XXEMUL_STATUS_ADDRESS_FAULT;
            for (size_t i = 0; i < length; ++i) text[i] = ansi_upper(text[i]);
            result = (uint16_t)length;
            break;
        }
        case API_ANSI_NEXT: {
            result = win16_u32(args);
            const uint8_t *current = pointer_at(process, result, 1u, 0);
            if (!current) return XXEMUL_STATUS_ADDRESS_FAULT;
            /* The Win16 ANSI code page is Windows-1252. */
            if (*current) {
                if (!pointer_at(process, result, 2u, 0)) return XXEMUL_STATUS_ADDRESS_FAULT;
                ++result;
            }
            large = 1;
            break;
        }
        case API_ANSI_PREV: {
            result = win16_u32(args);
            const uint8_t *current = pointer_at(process, result, 1u, 0);
            const uint8_t *start = pointer_at(process, win16_u32(args + 4u), 1u, 0);
            if (!current || !start) return XXEMUL_STATUS_ADDRESS_FAULT;
            if (current > start) {
                if (!(uint16_t)result) return XXEMUL_STATUS_ADDRESS_FAULT;
                --result;
            }
            large = 1;
            break;
        }
        case API_WVSPRINTF: {
            uint32_t destination, format, arguments;
            if (cdecl_format) {
                const xxemul_x86_state *state = &process->cpu->x86;
                unsigned argument_offset = (uint16_t)state->gpr[XXEMUL_X86_RSP] + 12u;
                if (argument_offset > UINT16_MAX) return XXEMUL_STATUS_ADDRESS_FAULT;
                destination = win16_u32(args);
                format = win16_u32(args + 4u);
                arguments = far_pointer(state->segment[XXEMUL_X86_SS], (uint16_t)argument_offset);
            } else {
                destination = win16_u32(args + 8u);
                format = win16_u32(args + 4u);
                arguments = win16_u32(args);
            }
            xxemul_status status = win16_format_guest(process, destination, format, arguments, &result);
            if (status != XXEMUL_STATUS_OK) {
                snprintf(process->error, sizeof(process->error), "Win16 %s: %s", api->name, xxemul_status_string(status));
                return status;
            }
            break;
        }
        case API_ANSI_TO_OEM: case API_OEM_TO_ANSI:
        case API_ANSI_TO_OEM_BUFFER: case API_OEM_TO_ANSI_BUFFER: {
            int buffer = api->api == API_ANSI_TO_OEM_BUFFER || api->api == API_OEM_TO_ANSI_BUFFER;
            int to_oem = api->api == API_ANSI_TO_OEM || api->api == API_ANSI_TO_OEM_BUFFER;
            xxemul_status status = translate_codepage(process, args, to_oem, buffer);
            if (status != XXEMUL_STATUS_OK) return status;
            result = buffer ? (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RAX] : 1u;
            break;
        }
        case API_IS_DBCS_LEAD_BYTE: break; /* The emulated ANSI code page is single-byte (1252). */
        case API_SET_ERROR_MODE: result = process->error_mode; process->error_mode = win16_u16(args); break;
        case API_GET_CURRENT_TASK: result = win16_task_handle(process); large = 1; break;
        case API_GET_NUM_TASKS: result = task_count(process); break;
        case API_IS_TASK: result = task_from_handle(process, win16_u16(args)) != NULL; break;
        case API_BAD_READ_PTR: case API_BAD_WRITE_PTR: {
            uint16_t length = win16_u16(args);
            uint32_t address = win16_u32(args + 2u);
            const uint8_t *descriptor = get_descriptor(process, (uint16_t)(address >> 16u));
            uint8_t access = descriptor ? descriptor[5] : 0u;
            int writing = api->api == API_BAD_WRITE_PTR;
            int permitted = writing ? (access & 0x1au) == 0x12u : (access & 0x10u) && (access & 0x0au) != 0x08u;
            result = !permitted || (length && !pointer_at(process, address, length, writing));
            break;
        }
        case API_TASK_FIRST: case API_TASK_NEXT: {
            xxemul_status status = task_entry(process, win16_u32(args), api->api == API_TASK_FIRST, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_GET_WINDOW_TASK: result = window_task(process, win16_u16(args)); break;
        case API_TEMP_DRIVE:
            /* The Win16 environment points TEMP at the boot drive. DX confirms success. */
            result = UINT32_C(0x00010000) | ((uint32_t)':' << 8u) | ('A' + WIN16_BOOT_DRIVE);
            large = 1;
            break;
        case API_TEMP_FILE_NAME: {
            xxemul_status status = win16_temp_file_name(process, args, &result);
            if (status != XXEMUL_STATUS_OK) return status;
            break;
        }
        case API_DOS_CALL: {
            xxemul_status status = dos_service(process);
            if (status != XXEMUL_STATUS_OK) return status;
            result = (uint16_t)process->cpu->x86.gpr[XXEMUL_X86_RAX];
            break;
        }
        case API_OPEN_COMM: case API_CLOSE_COMM: case API_READ_COMM: case API_WRITE_COMM:
        case API_GET_COMM_ERROR: case API_SET_COMM_STATE: case API_GET_COMM_STATE:
        case API_BUILD_COMM_DCB: case API_FLUSH_COMM: case API_TRANSMIT_COMM_CHAR:
        case API_UNGET_COMM_CHAR: case API_SET_COMM_BREAK: case API_CLEAR_COMM_BREAK:
        case API_SET_COMM_EVENT_MASK: case API_GET_COMM_EVENT_MASK: case API_ENABLE_COMM_NOTIFICATION:
            result = win16_comm_api(process, api, args, &large);
            break;
    }
    const int yield_to_child = process->child_schedule == WIN16_PARENT_RUNNING &&
        (api->api == API_YIELD || (api->api == API_PEEK_MESSAGE && !(win16_u16(args) & WIN16_PM_NOYIELD)));
    xxemul_status status = api_return(process, frame, api->bytes, result, large, init);
    if (status == XXEMUL_STATUS_OK) {
        if (yield_to_child) process->child_schedule = WIN16_CHILD_RUNNING;
        else if (api->api == API_YIELD && process->parent_task) process->parent_task->child_schedule = WIN16_PARENT_RUNNING;
    }
    return status;
}

/* XXEMUL_WIN16_TRACE lists the program's API calls: caller, argument words, then the result. */
static int trace_enabled(void)
{
    static int state = -1;
    if (state < 0) state = getenv("XXEMUL_WIN16_TRACE") != NULL;
    return state;
}

static void trace_call(const xxemul_win16 *process, const win16_import *entry, const win16_api_entry *api)
{
    unsigned bytes = api->bytes < 32u ? api->bytes : 32u;
    const uint8_t *frame = stack_frame(process, 4u + bytes);
    if (!frame) return;
    fprintf(stderr, "[win16] %04x:%04x %s!%s(", (unsigned)win16_u16(frame + 2u), (unsigned)win16_u16(frame), entry->module, api->name);
    for (unsigned at = bytes; at >= 2u; at -= 2u) {
        fprintf(stderr, "%s%x", at == bytes ? "" : ",", (unsigned)win16_u16(frame + 2u + at));
        const char *text = at >= 4u && win16_u16(frame + 2u + at) ? guest_string(process, win16_u32(frame + at), NULL) : NULL;
        if (text && (uint8_t)text[0] >= 32u && (uint8_t)text[1] >= 32u && strlen(text) < 80u) fprintf(stderr, "\"%s\"", text);
    }
    fprintf(stderr, ")");
}

/* Whether xxemul_win16_try_step() has nothing to do before ordinary instructions
 * of the current code segment (it does act on INT). */
int xxemul_win16_quiet(const xxemul_win16 *process)
{
    return (!process->child || process->child_schedule == WIN16_PARENT_RUNNING) && !win16_selfload_active(process) &&
           process->cpu->x86.segment[XXEMUL_X86_CS] != win16_selector(WIN16_GATE_SLOT);
}

int xxemul_win16_try_step(xxemul_win16 *process, xxemul_status *status)
{
    xxemul_x86_state *state = &process->cpu->x86;
    process->error[0] = 0;
    if (xxemul_win16_step_child(process, status)) return 1;
    if (win16_selfload_step(process, status)) return 1;
    if (state->segment[XXEMUL_X86_CS] == win16_selector(WIN16_GATE_SLOT)) {
        size_t offset = (size_t)state->ip;
        if (!offset) {
            *status = defer_task_exit(process, finish_task(process, (uint16_t)state->gpr[XXEMUL_X86_RAX]));
            return 1;
        }
        if (offset == WIN16_UNHOOKED_EMS_GATE) {
            const uint8_t *frame = stack_frame(process, 6u);
            *status = frame ? api_return(process, frame, 2u, (uint16_t)state->gpr[XXEMUL_X86_RAX], 0, 0) : XXEMUL_STATUS_ADDRESS_FAULT;
            if (*status == XXEMUL_STATUS_OK) state->flags = (state->flags & ~UINT64_C(0xffff)) | win16_u16(frame + 4u) | 2u;
            return 1;
        }
        if (offset == WIN16_RESOURCE_CALLBACK_GATE) { *status = win16_resource_dialog_callback(process); return 1; }
        if (offset == WIN16_WINDOW_CALLBACK_GATE) { *status = win16_window_callback(process); return 1; }
        if (offset == WIN16_WINDOW_CALL_GATE) { *status = win16_window_call_return(process); return 1; }
        if (offset == WIN16_LIBRARY_INIT_GATE) { *status = win16_library_finish_initialization(process); return 1; }
        if (offset == WIN16_HOOK_RETURN_GATE) { *status = win16_hook_return(process); return 1; }
        if (offset == WIN16_GRAY_RETURN_GATE) {
            const uint8_t *frame = stack_frame(process, 26u);
            uint32_t result = 0;
            *status = frame ? win16_gray_return(process, frame + 4u, &result) : XXEMUL_STATUS_ADDRESS_FAULT;
            if (*status == XXEMUL_STATUS_OK) *status = api_return(process, frame, 22u, result, 0, 0);
            return 1;
        }
        if (offset == WIN16_FONT_ENUM_GATE) {
            *status = win16_enum_font_return(process);
            if (*status == XXEMUL_STATUS_OK) {
                const uint8_t *frame = stack_frame(process, 18u);
                *status = frame ? api_return(process, frame, 14u, (uint16_t)state->gpr[XXEMUL_X86_RAX], 0, 0) :
                                  XXEMUL_STATUS_ADDRESS_FAULT;
            }
            return 1;
        }
        if (offset >= WIN16_PROC_THUNK_BASE && offset < WIN16_PROC_THUNK_BASE + WIN16_PROC_THUNK_COUNT * WIN16_PROC_THUNK_SIZE) {
            size_t entry = offset - WIN16_PROC_THUNK_BASE;
            size_t instruction = entry % WIN16_PROC_THUNK_SIZE;
            if (process->proc_thunks[entry / WIN16_PROC_THUNK_SIZE] && (instruction == 0u || instruction == 3u)) return 0;
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        if (offset == WIN16_CALLBACK_GATE && process->callback_active) {
            if ((uint16_t)state->gpr[XXEMUL_X86_RSP] != process->callback_sp) {
                snprintf(process->error, sizeof(process->error), "Win16 dialog procedure returned with an invalid stack");
                *status = XXEMUL_STATUS_ADDRESS_FAULT;
                return 1;
            }
            const uint8_t *frame = stack_frame(process, 4u + process->callback_arg_bytes);
            *status = frame ? api_return(process, frame, process->callback_arg_bytes,
                                         process->window_handle ? process->callback_result : 0u, 0, 0) : XXEMUL_STATUS_ADDRESS_FAULT;
            process->callback_active = 0u;
            return 1;
        }
        if (offset % WIN16_GATE_STRIDE != 0u || offset / WIN16_GATE_STRIDE > process->import_count) {
            *status = XXEMUL_STATUS_ADDRESS_FAULT;
            return 1;
        }
        const win16_import *entry = &process->imports[offset / WIN16_GATE_STRIDE - 1u];
        const win16_api_entry *api = find_api(entry->module, entry->name, entry->ordinal);
        if (process->wave && (!api || (api->api != API_DOS_CALL && api->api != API_INIT_TASK))) {
            /* DOS3Call takes its arguments in registers, which a callback may change. */
            int callback;
            *status = win16_wave_callback(process, &callback);
            if (callback || *status != XXEMUL_STATUS_OK) return 1;
        }
        if (!api) {
            /* Mapping a DLL can grow the import table. Keep the requested entry stable. */
            win16_import requested = *entry;
            int handled = 0;
            *status = win16_library_call(process, requested.module, requested.name, requested.ordinal, &handled);
            if (!handled && *status == XXEMUL_STATUS_OK) {
                snprintf(process->error, sizeof(process->error), "Unsupported Win16 import %s", requested.symbol);
                *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
            }
        } else {
            int tracing = trace_enabled();
            if (tracing) trace_call(process, entry, api);
            *status = defer_task_exit(process, invoke_api(process, api));
            if (tracing) fprintf(stderr, " = %04x:%04x\n", (unsigned)(uint16_t)state->gpr[XXEMUL_X86_RDX], (unsigned)(uint16_t)state->gpr[XXEMUL_X86_RAX]);
        }
        return 1;
    }
    if (state->ip <= UINT16_MAX) {
        const uint8_t *instruction = pointer_at(process, far_pointer(state->segment[XXEMUL_X86_CS], (uint16_t)state->ip), 2u, 0);
        if (instruction && instruction[0] == 0xcdu) {
            switch (instruction[1]) {
                case 0x10u:
                    if ((uint8_t)(state->gpr[XXEMUL_X86_RAX] >> 8u) == 0x0fu) {
                        /* The Win16 desktop uses VGA mode 12h with 80 columns and one page. */
                        state->gpr[XXEMUL_X86_RAX] = (state->gpr[XXEMUL_X86_RAX] & ~UINT64_C(0xffff)) | (80u << 8u) | 0x12u;
                        state->gpr[XXEMUL_X86_RBX] &= ~UINT64_C(0xff00);
                    } else if ((uint8_t)(state->gpr[XXEMUL_X86_RAX] >> 8u) == 0x12u &&
                               (uint8_t)state->gpr[XXEMUL_X86_RBX] == 0x10u) {
                        /* EGA configuration for the color VGA desktop: 256 KiB,
                           no feature bits, and the enhanced color switch setting. */
                        state->gpr[XXEMUL_X86_RBX] = (state->gpr[XXEMUL_X86_RBX] & ~UINT64_C(0xffff)) | 0x0003u;
                        state->gpr[XXEMUL_X86_RCX] = (state->gpr[XXEMUL_X86_RCX] & ~UINT64_C(0xffff)) | 0x0009u;
                    } else return 0;
                    *status = XXEMUL_STATUS_OK;
                    break;
                case 0x11u:
                    /* The VGA profile includes an x87 coprocessor (equipment bit 1). */
                    set_register(process, XXEMUL_X86_RAX, 2u);
                    *status = XXEMUL_STATUS_OK;
                    break;
                case 0x12u:
                    set_register(process, XXEMUL_X86_RAX, 640u);
                    *status = XXEMUL_STATUS_OK;
                    break;
                case 0x15u:
                    if ((uint8_t)(state->gpr[XXEMUL_X86_RAX] >> 8u) != 0x88u) return 0;
                    set_register(process, XXEMUL_X86_RAX, win16_bios_extended_memory(process));
                    state->flags &= ~UINT64_C(1);
                    *status = XXEMUL_STATUS_OK;
                    break;
                case 0x1au:
                    if ((uint8_t)(state->gpr[XXEMUL_X86_RAX] >> 8u) != 0u) return 0;
                    *status = bios_clock_read(process, state);
                    break;
                case 0x20u: *status = finish_task(process, 0u); break;
                case 0x21u: *status = dos_service(process); break;
                case WIN16_X87_WAIT_INTERRUPT:
                    if (process->cpu->x87_status & (uint16_t)~process->cpu->x87_control & 0x003fu) {
                        snprintf(process->error, sizeof(process->error), "Win16 x87 poll reached a pending unmasked exception%s",
                                 process->x87_exception_handler ? " with a registered guest handler" : "");
                        *status = XXEMUL_STATUS_UNSUPPORTED_INSTRUCTION;
                    } else *status = XXEMUL_STATUS_OK;
                    break;
                case 0x2fu:
                    switch ((uint16_t)state->gpr[XXEMUL_X86_RAX]) {
                        case 0x1500u:
                            /* No CD-ROM redirector is installed. Preserve the probe's BX=0. */
                            if ((uint16_t)state->gpr[XXEMUL_X86_RBX] != 0u) return 0;
                            break;
                        case 0x1600u:
                            /* Enhanced-mode installation check: major in AL, minor in AH. */
                            set_register(process, XXEMUL_X86_RAX, win16_versions[process->profile].enhanced_mode_version);
                            break;
                        case 0x1684u:
                            /* No virtual device exports an API entry point. */
                            (void)win16_load_register(process, XXEMUL_X86_ES, 0u);
                            set_register(process, XXEMUL_X86_RDI, 0u);
                            break;
                        case 0x168au:
                            /* An unavailable DPMI vendor extension leaves AL at 8Ah. */
                            break;
                        default: return 0;
                    }
                    *status = XXEMUL_STATUS_OK;
                    break;
                default: return 0;
            }
            if (*status == XXEMUL_STATUS_OK) state->ip = (uint16_t)(state->ip + 2u);
            *status = defer_task_exit(process, *status);
            return 1;
        }
    }
    return 0;
}

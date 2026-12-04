static int win_missing_unsuffixed_export(const char *module, const char *name)
{
    /* These SDK aliases are absent from both native PE32 and PE64 export tables.
     * The individual A and W exports are real and may be looked up separately. */
    static const char *const kernel32[] = {
        "CompareString", "CopyFile", "CreateDirectory", "CreateEvent", "CreateFile",
        "CreateFileMapping", "CreateMutex", "CreateProcess", "DeleteFile", "EnumSystemLocales",
        "ExpandEnvironmentStrings", "FindFirstFile", "FindFirstFileEx", "FindNextFile",
        "FindResource", "FindResourceEx", "FormatMessage", "FreeEnvironmentStrings",
        "GetCommandLine", "GetCurrentDirectory", "GetDateFormat", "GetDiskFreeSpace",
        "GetDiskFreeSpaceEx", "GetDriveType", "GetEnvironmentVariable", "GetFileAttributes",
        "GetLocaleInfo", "GetLogicalDriveStrings", "GetModuleFileName", "GetModuleHandle", "GetModuleHandleEx",
        "GetPrivateProfileInt", "GetPrivateProfileSection", "GetPrivateProfileSectionNames",
        "GetPrivateProfileString", "GetShortPathName", "GetStartupInfo", "GetStringType",
        "GetSystemDirectory", "GetTempFileName", "GetTempPath", "GetTimeFormat", "GetVersionEx",
        "GetVolumeInformation", "GetWindowsDirectory", "LCMapString", "LoadLibrary",
        "LoadLibraryEx", "MoveFile", "MoveFileEx", "OpenEvent", "OutputDebugString",
        "ReadConsole", "RemoveDirectory", "SearchPath", "SetCurrentDirectory",
        "SetEnvironmentVariable", "SetFileAttributes", "VerLanguageName", "WriteConsole",
        "WritePrivateProfileSection", "WritePrivateProfileString", NULL
    };
    static const char *const user32[] = {
        "AppendMenu", "CallWindowProc", "CharLower", "CharNext", "CharUpper", "CharUpperBuff",
        "CreateAcceleratorTable", "CreateDialogIndirectParam", "CreateDialogParam", "CreateWindowEx",
        "DefWindowProc", "DialogBoxIndirectParam", "DialogBoxParam", "DispatchMessage", "DrawText",
        "FindWindow", "FindWindowEx", "GetClassInfo", "GetClassInfoEx", "GetClassName", "GetDlgItemText",
        "GetMessage", "GetProp", "GetWindowLong", "GetWindowText", "GetWindowTextLength", "LoadBitmap",
        "LoadCursor", "LoadIcon", "LoadImage", "LoadString", "MessageBox", "PeekMessage",
        "PostMessage", "PostThreadMessage", "RegisterClass", "RegisterClassEx", "RegisterWindowMessage",
        "RemoveProp", "SendDlgItemMessage", "SendMessage", "SetDlgItemText", "SetProp",
        "SetWindowLong", "SetWindowText", "SystemParametersInfo", "UnregisterClass", "wsprintf", NULL
    };
    static const char *const gdi32[] = {
        "AddFontResource", "CreateDC", "CreateFontIndirect", "CreateIC", "EnumFontFamiliesEx",
        "GetObject", "GetTextExtentPoint", "GetTextExtentPoint32", "GetTextFace", "GetTextMetrics",
        "RemoveFontResource", "TextOut", NULL
    };
    const char *const *aliases;
    if (win_equal(module, "kernel32.dll")) aliases = kernel32;
    else if (win_equal(module, "user32.dll")) aliases = user32;
    else if (win_equal(module, "gdi32.dll")) aliases = gdi32;
    else return 0;
    for (; *aliases; ++aliases)
        if (strcmp(*aliases, name) == 0) return 1;
    return 0;
}

/* Missing imported stdcall metadata, verified against the pinned primary
 * .spec sources listed in mPACK_PE_Fix/static/abi_audit.json. Counts here are
 * logical arguments (one 64-bit POINT argument); x86 stack-word differences
 * are applied explicitly by win_resolve_entry. This table adds no API bodies. */
static uint8_t win_import_argument_count(const char *name)
{
    static const struct { const char *name; uint8_t count; } imports[] = {
        /* One-DWORD WINAPI calls dynamically resolved by Win32 installers. */
        {"SetDefaultDllDirectories", 1u}, /* kernel32.dll */
        {"CommandLineToArgvW", 2u}, /* shell32.dll */
        {"SetUserObjectInformationW", 4u}, /* user32.dll */
        {"InitializeSecurityDescriptor", 2u}, /* advapi32.dll */
        {"OpenThreadToken", 4u}, /* advapi32.dll */
        {"CreateWellKnownSid", 4u}, /* advapi32.dll */
        {"SetEntriesInAclW", 4u}, /* advapi32.dll */
        {"SetSecurityDescriptorDacl", 4u}, /* advapi32.dll */
        {"SetSecurityDescriptorOwner", 3u}, /* advapi32.dll */
        {"SetSecurityDescriptorGroup", 3u}, /* advapi32.dll */
        {"ConvertStringSidToSidA", 2u}, /* advapi32.dll */
        {"ConvertSidToStringSidA", 2u}, /* advapi32.dll */
        {"ConvertSecurityDescriptorToStringSecurityDescriptorA", 5u}, /* advapi32.dll */
        {"ConvertSecurityDescriptorToStringSecurityDescriptorW", 5u}, /* advapi32.dll */
        {"GetSecurityDescriptorControl", 3u}, /* advapi32.dll */
        {"SetSecurityDescriptorControl", 3u}, /* advapi32.dll */
        {"GetSecurityDescriptorSacl", 4u}, /* advapi32.dll */
        {"GetSecurityDescriptorOwner", 3u}, /* advapi32.dll */
        {"GetSecurityDescriptorGroup", 3u}, /* advapi32.dll */
        {"GetSecurityDescriptorLength", 1u}, /* advapi32.dll */
        {"IsValidSecurityDescriptor", 1u}, /* advapi32.dll */
        {"IsValidSid", 1u}, /* advapi32.dll */
        {"CopySid", 3u}, /* advapi32.dll */
        {"GetSidSubAuthority", 2u}, /* advapi32.dll */
        {"GetSidSubAuthorityCount", 1u}, /* advapi32.dll */
        {"GetSidIdentifierAuthority", 1u}, /* advapi32.dll */
        {"GetAce", 3u}, /* advapi32.dll */
        {"CoInitializeSecurity", 9u}, /* ole32.dll */
        {"SetSearchPathMode", 1u}, /* kernel32.dll */
        {"DisableProcessWindowsGhosting", 0u}, /* user32.dll */
        {"CreateMutexA", 3u}, /* kernel32.dll */
        {"CreateMutexW", 3u}, /* kernel32.dll */
        {"ReleaseMutex", 1u}, /* kernel32.dll */
        {"NdrDllGetClassObject", 6u}, /* rpcrt4.dll */
        {"StringFromGUID2", 3u}, /* ole32.dll */
        {"StringFromCLSID", 2u}, /* ole32.dll */
        {"ProgIDFromCLSID", 2u}, /* ole32.dll */
        {"StringFromIID", 2u}, /* ole32.dll */
        {"IIDFromString", 2u}, /* ole32.dll */
        {"VariantChangeType", 4u}, /* oleaut32.dll */
        {"DispGetParam", 5u}, /* oleaut32.dll */
        {"SetErrorInfo", 2u}, /* oleaut32.dll */
        {"CreateErrorInfo", 1u}, /* oleaut32.dll */
        {"CoMarshalInterThreadInterfaceInStream", 3u}, /* ole32.dll */
        {"CoGetInterfaceAndReleaseStream", 3u}, /* ole32.dll */
        {"EnumSystemLocalesA", 2u}, {"EnumSystemLocalesW", 2u}, /* kernel32.dll */
        {"VariantCopyInd", 2u}, /* oleaut32.dll */
        {"SafeArrayDestroy", 1u}, /* oleaut32.dll */
        {"SafeArrayGetDim", 1u}, /* oleaut32.dll */
        {"SafeArrayGetElemsize", 1u}, /* oleaut32.dll */
        {"SafeArrayGetVartype", 2u}, /* oleaut32.dll */
        {"SafeArrayLock", 1u}, /* oleaut32.dll */
        {"SafeArrayUnlock", 1u}, /* oleaut32.dll */
        {"SafeArrayCopy", 2u}, /* oleaut32.dll */

        /* Dynamically resolved during Win32 setup and user interface startup. */
        {"ChangeWindowMessageFilterEx", 4u}, /* user32.dll */
        {"CheckDlgButton", 3u}, /* user32.dll */
        {"CheckRadioButton", 4u}, /* user32.dll */
        {"IsDlgButtonChecked", 2u}, /* user32.dll */
        {"ExtractIconA", 3u}, /* shell32.dll */
        {"ExtractIconW", 3u}, /* shell32.dll */
        {"GetComputerNameA", 2u}, /* kernel32.dll */
        {"GetComputerNameW", 2u}, /* kernel32.dll */
        {"GetSystemWow64DirectoryA", 2u}, /* kernel32.dll */
        {"GetSystemWow64DirectoryW", 2u}, /* kernel32.dll */
        {"GetUserNameA", 2u}, /* advapi32.dll */
        {"GetUserNameW", 2u}, /* advapi32.dll */
        {"SendNotifyMessageA", 4u}, /* user32.dll */
        {"SendNotifyMessageW", 4u}, /* user32.dll */
        {"SHAutoComplete", 2u}, /* shlwapi.dll */
        {"SHGetFileInfoA", 5u}, /* shell32.dll */
        {"SHGetFileInfoW", 5u}, /* shell32.dll */
        {"SHGetKnownFolderPath", 4u}, /* shell32.dll */
        {"SHPathPrepareForWriteA", 4u}, /* shell32.dll */
        {"SHPathPrepareForWriteW", 4u}, /* shell32.dll */
        {"ShutdownBlockReasonCreate", 2u}, /* user32.dll */
        {"ShutdownBlockReasonDestroy", 1u}, /* user32.dll */

        /* Seven additional primary signatures use whitespace before(. */
        {"FlatSB_GetScrollInfo", 3u}, /* comctl32.dll:130 */
        {"FlatSB_GetScrollPos", 2u}, /* comctl32.dll:131 */
        {"FlatSB_SetScrollInfo", 4u}, /* comctl32.dll:134 */
        {"FlatSB_SetScrollPos", 4u}, /* comctl32.dll:135 */
        {"FlatSB_SetScrollProp", 4u}, /* comctl32.dll:136 */
        {"InterlockedCompareExchange", 3u}, /* kernel32.dll:986 */
        {"InterlockedExchangeAdd", 2u}, /* kernel32.dll:990 */

        /* WinAWT imports verified against the x86 Windows SDK import libraries. */
        {"Arc", 9u}, /* gdi32.dll */
        {"BeginPath", 1u}, /* gdi32.dll */
        {"EndPath", 1u}, /* gdi32.dll */
        {"ExtSelectClipRgn", 3u}, /* gdi32.dll */
        {"ExtTextOutW", 8u}, /* gdi32.dll */
        {"FillPath", 1u}, /* gdi32.dll */
        {"GetClipRgn", 2u}, /* gdi32.dll */
        {"GetNearestPaletteIndex", 2u}, /* gdi32.dll */
        {"OffsetClipRgn", 3u}, /* gdi32.dll */
        {"OffsetWindowOrgEx", 4u}, /* gdi32.dll */
        {"Pie", 9u}, /* gdi32.dll */
        {"Polygon", 3u}, /* gdi32.dll */
        {"Polyline", 3u}, /* gdi32.dll */
        {"RoundRect", 7u}, /* gdi32.dll */
        {"SetRectRgn", 5u}, /* gdi32.dll */
        {"TextOutW", 5u}, /* gdi32.dll */
        {"CreateIconIndirect", 1u}, /* user32.dll */
        {"DrawCaption", 4u}, /* user32.dll */
        {"DrawFocusRect", 2u}, /* user32.dll */
        {"InvalidateRgn", 3u}, /* user32.dll */
        {"MapVirtualKeyA", 2u}, /* user32.dll */
        {"ScrollDC", 7u}, /* user32.dll */
        {"SetMenuItemInfoA", 4u}, /* user32.dll */
        {"ToAscii", 5u}, /* user32.dll */

        /* Additional imported signatures: primary Wine evidence in
         * Packer_11_Research_20261104/FSG/native/abi_audit.json. */
        {"ActivateKeyboardLayout", 2u}, /* user32.dll:219 */
        {"CallWindowProcW", 5u}, /* user32.dll:253 */
        {"CharToOemW", 2u}, /* user32.dll:281 */
        {"CreateBrushIndirect", 1u}, /* gdi32.dll:57 */
        {"CreateHatchBrush", 2u}, /* gdi32.dll */
        {"CopyIcon", 1u}, /* user32.dll */
        {"CreateCursor", 7u}, /* user32.dll */
        {"CreateDIBSection", 6u}, /* gdi32.dll:66 */
        {"CreateDIBitmap", 6u}, /* gdi32.dll:67 */
        {"CreateHalftonePalette", 1u}, /* gdi32.dll:80 */
        {"CreateIcon", 7u}, /* user32.dll:330 */
        {"CreateRectRgn", 4u}, /* gdi32.dll:94 */
        {"CreateRectRgnIndirect", 1u},
        {"DefFrameProcW", 5u}, /* user32.dll:385 */
        {"DefMDIChildProcW", 4u}, /* user32.dll:387 */
        {"DeleteMenu", 3u}, /* user32.dll:393 */
        {"DrawEdge", 4u}, /* user32.dll:431 */
        {"DrawIconEx", 9u}, /* user32.dll:436 */
        {"DrawTextExW", 6u}, /* user32.dll:443 */
        {"DrawTextW", 5u}, /* user32.dll:444 */
        {"EnableScrollBar", 3u}, /* user32.dll:458 */
        {"EnumFontFamiliesA", 4u}, /* gdi32.dll */
        {"EnumFontFamiliesW", 4u}, /* gdi32.dll */
        {"EnumFontsA", 4u}, /* gdi32.dll */
        {"EnumFontsW", 4u}, /* gdi32.dll */
        {"OpenSCManagerA", 3u}, /* advapi32.dll */
        {"OpenSCManagerW", 3u}, /* advapi32.dll */
        {"SHGetPathFromIDList", 2u}, /* legacy shell32.dll ANSI export */
        {"SHGetPathFromIDListA", 2u}, /* shell32.dll */
        {"EnumChildWindows", 3u}, /* user32.dll:468 */
        {"EnumThreadWindows", 3u}, /* user32.dll:486 */
        {"FillRect", 3u}, /* user32.dll:495 */
        {"FrameRect", 3u}, /* user32.dll:502 */
        {"FrameRgn", 5u}, /* gdi32.dll:200 */
        {"GetBitmapBits", 3u}, /* gdi32.dll:330 */
        {"GetBrushOrgEx", 2u}, /* gdi32.dll:337 */
        {"GetClassLongW", 2u}, /* user32.dll:526 */
        {"GetDCEx", 3u}, /* user32.dll:546 */
        {"GetDCOrgEx", 2u}, /* gdi32.dll:369 */
        {"GetDiskFreeSpaceW", 5u}, /* kernel32.dll:664 */
        {"GetFileVersionInfoSizeW", 2u}, /* version.dll:7 */
        {"GetFileVersionInfoW", 4u}, /* version.dll:8 */
        {"GetIconInfo", 2u}, /* user32.dll:574 */
        {"GetKeyNameTextW", 3u}, /* user32.dll:583 */
        {"GetKeyboardLayoutList", 2u}, /* user32.dll:586 */
        {"GetKeyboardLayoutNameW", 1u}, /* user32.dll:588 */
        {"GetKeyboardState", 1u}, /* user32.dll:589 */
        {"GetMenuItemInfoW", 4u}, /* user32.dll:609 */
        {"GetMenuStringW", 5u}, /* user32.dll:613 */
        {"GetPaletteEntries", 4u}, /* gdi32.dll:427 */
        {"GetPropW", 2u}, /* user32.dll:656 */
        {"GetRgnBox", 2u}, /* gdi32.dll:441 */
        {"GetScrollInfo", 3u}, /* user32.dll:667 */
        {"GetSystemMenu", 2u}, /* user32.dll:677 */
        {"GetSystemPaletteEntries", 4u}, /* gdi32.dll:447 */
        {"GetTextExtentPoint32A", 4u}, /* gdi32.dll */
        {"GetTextExtentPoint32W", 4u}, /* gdi32.dll:459 */
        {"GetTextFaceA", 3u}, /* gdi32.dll */
        {"GetTextFaceW", 3u}, /* gdi32.dll */
        {"GetTextMetricsW", 2u}, /* gdi32.dll:467 */
        {"GetWindowLongW", 2u}, /* user32.dll:712 */
        {"GetWindowOrgEx", 2u}, /* gdi32.dll:473 */
        {"GetWindowPlacement", 2u}, /* user32.dll:717 */
        {"GlobalFindAtomW", 1u}, /* kernel32.dll:929 */
        {"ImageList_Add", 3u}, /* comctl32.dll:141 */
        {"ImageList_BeginDrag", 4u}, /* comctl32.dll:144 */
        {"ImageList_Create", 5u}, /* comctl32.dll:146 */
        {"ImageList_DragEnter", 3u}, /* comctl32.dll:148 */
        {"ImageList_DragLeave", 1u}, /* comctl32.dll:149 */
        {"ImageList_DragMove", 2u}, /* comctl32.dll:150 */
        {"ImageList_DragShowNolock", 1u}, /* comctl32.dll:151 */
        {"ImageList_Draw", 6u}, /* comctl32.dll */
        {"ImageList_DrawEx", 10u}, /* comctl32.dll:153 */
        {"ImageList_GetBkColor", 1u}, /* comctl32.dll:157 */
        {"ImageList_GetDragImage", 2u}, /* comctl32.dll:158 */
        {"ImageList_GetIconSize", 3u}, /* comctl32.dll:161 */
        {"ImageList_GetImageCount", 1u}, /* comctl32.dll:162 */
        {"ImageList_LoadImage", 7u}, /* comctl32.dll legacy ANSI export */
        {"ImageList_LoadImageA", 7u}, /* comctl32.dll */
        {"ImageList_LoadImageW", 7u}, /* comctl32.dll */
        {"ImageList_Read", 1u}, /* comctl32.dll:169 */
        {"ImageList_Remove", 2u}, /* comctl32.dll:170 */
        {"ImageList_Replace", 4u}, /* comctl32.dll */
        {"ImageList_ReplaceIcon", 3u}, /* comctl32.dll */
        {"ImageList_SetBkColor", 2u}, /* comctl32.dll:173 */
        {"ImageList_SetIconSize", 3u}, /* comctl32.dll:177 */
        {"ImageList_SetImageCount", 2u}, /* comctl32.dll:178 */
        {"ImageList_Write", 2u}, /* comctl32.dll:180 */
        {"InitializeFlatSB", 1u}, /* comctl32.dll:183 */
        {"InsertMenuItemW", 4u}, /* user32.dll:763 */
        {"InsertMenuW", 5u}, /* user32.dll:764 */
        {"InterlockedExchange", 2u}, /* kernel32.dll:989 */
        {"IsDialogMessageW", 2u}, /* user32.dll:783 */
        {"IsWindowUnicode", 1u}, /* user32.dll:809 */
        {"IsZoomed", 1u}, /* user32.dll:812 */
        {"LoadBitmapW", 2u}, /* user32.dll:818 */
        {"LoadKeyboardLayoutW", 2u}, /* user32.dll:829 */
        {"MapVirtualKeyW", 2u}, /* user32.dll:858 */
        {"MaskBlt", 12u}, /* gdi32.dll:484 */
        {"MsgWaitForMultipleObjects", 5u}, /* user32.dll:879 */
        {"MsgWaitForMultipleObjectsEx", 5u}, /* user32.dll:880 */
        {"RegFlushKey", 1u}, /* advapi32.dll:649 */
        {"RegisterClipboardFormatW", 1u}, /* user32.dll:958 */
        {"RemovePropW", 2u}, /* user32.dll:992 */
        {"SelectClipRgn", 2u}, /* gdi32.dll:578 */
        {"SetBrushOrgEx", 4u}, /* gdi32.dll:591 */
        {"SetCapture", 1u}, /* user32.dll:1019 */
        {"SetClassLongW", 3u}, /* user32.dll:1025 */
        {"SetDIBColorTable", 4u}, /* gdi32.dll:596 */
        {"SetMenuItemInfoW", 4u}, /* user32.dll:1066 */
        {"SetParent", 2u}, /* user32.dll:1070 */
        {"SetPixel", 4u}, /* gdi32.dll:617 */
        {"SetPropW", 3u}, /* user32.dll:1082 */
        {"SetWindowLongW", 3u}, /* user32.dll:1115 */
        {"SetWindowPlacement", 2u}, /* user32.dll:1116 */
        {"SetWindowsHookExW", 4u}, /* user32.dll:1127 */
        {"SignalObjectAndWait", 4u}, /* kernel32.dll:1534 */
        {"StretchBlt", 11u}, /* gdi32.dll:641 */
        {"TranslateMDISysAccel", 2u}, /* user32.dll:1167 */
        {"UnrealizeObject", 1u}, /* gdi32.dll:650 */
        {"VerQueryValueW", 4u}, /* version.dll:16 */
        {"WaitForMultipleObjectsEx", 5u}, /* kernel32.dll:1630 */
        {"WindowFromPoint", 1u}, /* user32.dll:1223 */
        {"_TrackMouseEvent", 1u}, /* comctl32.dll:189 */
        {"lstrcpyW", 2u}, /* kernel32.dll:1719 */

        {"AbortDoc", 1u}, /* gdi32.dll:18 */
        {"AdjustWindowRectEx", 4u}, /* user32.dll:223 */
        {"AppendMenuA", 4u}, /* user32.dll:230 */
        {"BeginDeferWindowPos", 1u}, /* user32.dll:235 */
        {"BeginPaint", 2u}, /* user32.dll:236 */
        {"BitBlt", 9u}, /* gdi32.dll:33 */
        {"BringWindowToTop", 1u}, /* user32.dll:238 */
        {"CLSIDFromProgID", 2u}, /* ole32.dll:6 */
        {"CLSIDFromString", 2u}, /* ole32.dll:8 */
        {"CallNextHookEx", 4u}, /* user32.dll:251 */
        {"CallWindowProcA", 5u}, /* user32.dll:252 */
        {"CheckMenuItem", 3u}, /* user32.dll:289 */
        {"ChooseColorA", 1u}, /* comdlg32.dll:1 */
        {"ChooseFontA", 1u}, /* comdlg32.dll:3 */
        {"ClientToScreen", 2u}, /* user32.dll:300 */
        {"ClosePrinter", 1u}, /* winspool.drv:64 */
        {"CoGetClassObject", 5u}, /* ole32.dll:34 */
        {"CoRegisterMessageFilter", 2u}, /* ole32.dll:73 */
        {"CoRevokeClassObject", 1u}, /* ole32.dll:81 */
        {"CoTaskMemAlloc", 1u}, /* ole32.dll:88 */
        {"GetHGlobalFromStream", 2u}, /* ole32.dll */
        {"CopyAcceleratorTableA", 3u}, /* user32.dll:310 */
        {"CopyRect", 2u}, /* user32.dll:314 */
        {"CreateBitmap", 5u}, /* gdi32.dll:53 */
        {"CreateCompatibleBitmap", 3u}, /* gdi32.dll:60 */
        {"CreateCompatibleDC", 1u}, /* gdi32.dll:61 */
        {"CreateDCA", 4u}, /* gdi32.dll:62 */
        {"CreateDialogIndirectParamA", 5u}, /* user32.dll:325 */
        {"CreateDirectoryA", 2u}, /* kernel32.dll:274 */
        {"CreateILockBytesOnHGlobal", 3u}, /* ole32.dll:105 */
        {"CreatePen", 3u}, /* gdi32.dll:90 */
        {"CreatePenIndirect", 1u}, /* gdi32.dll:91 */
        {"CreateSolidBrush", 1u}, /* gdi32.dll:101 */
        {"CreatePatternBrush", 1u}, /* gdi32.dll */
        {"GetObjectType", 1u}, /* gdi32.dll */
        {"SetBitmapBits", 3u}, /* gdi32.dll */
        {"CreateDIBPatternBrush", 2u}, /* gdi32.dll */
        {"CreateDIBPatternBrushPt", 2u}, /* gdi32.dll */
        {"CreateStreamOnHGlobal", 3u}, /* ole32.dll:110 */
        {"CreateWindowExA", 12u}, /* user32.dll:340 */
        {"DPtoLP", 3u}, /* gdi32.dll:151 */
        {"DefFrameProcA", 5u}, /* user32.dll:384 */
        {"DefMDIChildProcA", 4u}, /* user32.dll:386 */
        {"DefWindowProcA", 4u}, /* user32.dll:389 */
        {"DeferWindowPos", 8u}, /* user32.dll:391 */
        {"DeleteDC", 1u}, /* gdi32.dll:153 */
        {"DeleteEnhMetaFile", 1u}, /* gdi32.dll:154 */
        {"DestroyCursor", 1u}, /* user32.dll:397 */
        {"DestroyIcon", 1u}, /* user32.dll:399 */
        {"DestroyMenu", 1u}, /* user32.dll:400 */
        {"DestroyWindow", 1u}, /* user32.dll:403 */
        {"DispatchMessageA", 1u}, /* user32.dll:410 */
        {"DocumentPropertiesA", 6u}, /* winspool.drv:99 */
        {"DragFinish", 1u}, /* shell32.dll:292 */
        {"DragQueryFileA", 4u}, /* shell32.dll:294 */
        {"DragQueryFileW", 4u}, /* shell32.dll:295 */
        {"DragQueryPoint", 2u}, /* shell32.dll:296 */
        {"DrawFrameControl", 4u}, /* user32.dll:434 */
        {"DrawIcon", 4u}, /* user32.dll:435 */
        {"DrawMenuBar", 1u}, /* user32.dll:437 */
        {"DrawStateA", 10u}, /* user32.dll:439 */
        {"DrawTextA", 5u}, /* user32.dll:441 */
        {"Ellipse", 5u}, /* gdi32.dll:164 */
        {"EnableMenuItem", 3u}, /* user32.dll:454 */
        {"EnableWindow", 2u}, /* user32.dll:460 */
        {"EndDeferWindowPos", 1u}, /* user32.dll:461 */
        {"EndDoc", 1u}, /* gdi32.dll:166 */
        {"EndDocPrinter", 1u}, /* winspool.drv:102 */
        {"EndPage", 1u}, /* gdi32.dll:169 */
        {"EndPagePrinter", 1u}, /* winspool.drv:103 */
        {"EndPaint", 2u}, /* user32.dll:465 */
        {"EnumClipboardFormats", 1u}, /* user32.dll:469 */
        {"EqualRect", 2u}, /* user32.dll:490 */
        {"Escape", 5u}, /* gdi32.dll:183 */
        {"ExcludeClipRect", 5u}, /* gdi32.dll:186 */
        {"ExtFloodFill", 5u}, /* gdi32.dll:190 */
        {"ExtTextOutA", 8u}, /* gdi32.dll:192 */
        {"FillConsoleOutputAttribute", 5u}, /* kernel32.dll:480 */
        {"FillConsoleOutputCharacterA", 5u}, /* kernel32.dll:481 */
        {"FindTextA", 1u}, /* comdlg32.dll:9 */
        {"FormatMessageA", 7u}, /* kernel32.dll:535 */
        {"GetAsyncKeyState", 1u}, /* user32.dll:512 */
        {"GetBkColor", 1u}, /* gdi32.dll:333 */
        {"GetBkMode", 1u}, /* gdi32.dll:334 */
        {"GetBoundsRect", 3u}, /* gdi32.dll:335 */
        {"GetCaretPos", 1u}, /* user32.dll:518 */
        {"GetCharWidthA", 4u}, /* gdi32.dll:351 */
        {"GetClassInfoA", 3u}, /* user32.dll:519 */
        {"GetClassNameA", 3u}, /* user32.dll:527 */
        {"GetClientRect", 2u}, /* user32.dll:530 */
        {"GetClipBox", 2u}, /* gdi32.dll:360 */
        {"GetConsoleTitleA", 2u}, /* kernel32.dll:628 */
        {"GetCurrentObject", 2u}, /* gdi32.dll:365 */
        {"GetCurrentPositionEx", 2u}, /* gdi32.dll:366 */
        {"GetCursorPos", 1u}, /* user32.dll:544 */
        {"GetDIBColorTable", 4u}, /* gdi32.dll:371 */
        {"GetDIBits", 7u}, /* gdi32.dll:372 */
        {"GetDlgCtrlID", 1u}, /* user32.dll:555 */
        {"GetEnhMetaFileA", 1u}, /* gdi32.dll:378 */
        {"GetFileTitleA", 3u}, /* comdlg32.dll:11 */
        {"GetFullPathNameA", 4u}, /* kernel32.dll:707 */
        {"GetKeyState", 1u}, /* user32.dll:584 */
        {"GetLastActivePopup", 1u}, /* user32.dll:591 */
        {"GetMapMode", 1u}, /* gdi32.dll:411 */
        {"GetMenu", 1u}, /* user32.dll:599 */
        {"GetMenuItemCount", 1u}, /* user32.dll:606 */
        {"GetMenuItemID", 2u}, /* user32.dll:607 */
        {"GetMenuState", 3u}, /* user32.dll:611 */
        {"GetMessageA", 4u}, /* user32.dll:614 */
        {"GetNextDlgGroupItem", 3u}, /* user32.dll:622 */
        {"GetNextDlgTabItem", 3u}, /* user32.dll:623 */
        {"GetOpenFileNameA", 1u}, /* comdlg32.dll:13 */
        {"GetOpenFileNameW", 1u}, /* comdlg32.dll:14 */
        {"GetAncestor", 2u}, /* user32.dll */
        {"GetParent", 1u}, /* user32.dll:625 */
        {"GetPixel", 3u}, /* gdi32.dll:432 */
        {"GetPropA", 2u}, /* user32.dll:655 */
        {"GetROP2", 1u}, /* gdi32.dll:436 */
        {"GetSaveFileNameA", 1u}, /* comdlg32.dll:15 */
        {"GetSaveFileNameW", 1u}, /* comdlg32.dll:16 */
        {"GetScrollPos", 2u}, /* user32.dll:668 */
        {"GetScrollRange", 4u}, /* user32.dll:669 */
        {"GetStockObject", 1u}, /* gdi32.dll:442 */
        {"GetStringTypeA", 5u}, /* kernel32.dll:840 */
        {"GetSubMenu", 2u}, /* user32.dll:673 */
        {"GetSysColor", 1u}, /* user32.dll:674 */
        {"GetSysColorBrush", 1u}, /* user32.dll:675 */
        {"GetTabbedTextExtentA", 5u}, /* user32.dll:680 */
        {"GetTextColor", 1u}, /* gdi32.dll:453 */
        {"GetTextExtentPointA", 4u}, /* gdi32.dll:460 */
        {"GetTextExtentPointW", 4u}, /* gdi32.dll */
        {"GetTextMetricsA", 2u}, /* gdi32.dll:466 */
        {"GetTimeZoneInformation", 1u}, /* kernel32.dll:895 */
        {"GetTopWindow", 1u}, /* user32.dll:688 */
        {"GetUpdateRect", 3u}, /* user32.dll:691 */
        {"GetViewportExtEx", 2u}, /* gdi32.dll:469 */
        {"GetVolumeInformationA", 8u}, /* kernel32.dll:909 */
        {"GetWindow", 2u}, /* user32.dll:698 */
        {"GetWindowDC", 1u}, /* user32.dll:703 */
        {"GetWindowExtEx", 2u}, /* gdi32.dll:472 */
        {"GetWindowLongA", 2u}, /* user32.dll:709 */
        {"GetWindowRect", 2u}, /* user32.dll:719 */
        {"GetWindowTextLengthA", 1u}, /* user32.dll:724 */
        {"GetWindowTextLengthW", 1u}, /* user32.dll */
        {"GlobalAddAtomA", 1u}, /* kernel32.dll:923 */
        {"GlobalDeleteAtom", 1u}, /* kernel32.dll:927 */
        {"GlobalFlags", 1u}, /* kernel32.dll:931 */
        {"GlobalGetAtomNameA", 3u}, /* kernel32.dll:933 */
        {"GrayStringA", 9u}, /* user32.dll:730 */
        {"ImageList_Destroy", 1u}, /* comctl32.dll:147 */
        {"InflateRect", 3u}, /* user32.dll:744 */
        {"InsertMenuA", 5u}, /* user32.dll:761 */
        {"IntersectClipRect", 5u}, /* gdi32.dll:475 */
        {"IntersectRect", 3u}, /* user32.dll:767 */
        {"InvalidateRect", 3u}, /* user32.dll:768 */
        {"IsBadCodePtr", 1u}, /* kernel32.dll:999 */
        {"IsBadWritePtr", 2u}, /* kernel32.dll:1005 */
        {"IsChild", 2u}, /* user32.dll:779 */
        {"IsClipboardFormatAvailable", 1u}, /* user32.dll:780 */
        {"IsDialogMessageA", 2u}, /* user32.dll:782 */
        {"IsIconic", 1u}, /* user32.dll:787 */
        {"IsRectEmpty", 1u}, /* user32.dll:795 */
        {"IsWindow", 1u}, /* user32.dll:804 */
        {"IsWindowEnabled", 1u}, /* user32.dll:806 */
        {"IsWindowVisible", 1u}, /* user32.dll:810 */
        {"LCMapStringA", 6u}, /* kernel32.dll:1061 */
        {"LPtoDP", 3u}, /* gdi32.dll:479 */
        {"LineTo", 3u}, /* gdi32.dll:481 */
        {"LoadAcceleratorsA", 2u}, /* user32.dll:815 */
        {"LoadCursorA", 2u}, /* user32.dll:819 */
        {"CopyImage", 5u}, /* user32.dll */
        {"LoadImageA", 6u}, /* user32.dll:825 */
        {"LoadImageW", 6u}, /* user32.dll */
        {"LoadMenuA", 2u}, /* user32.dll:831 */
        {"LocalLock", 1u}, /* kernel32.dll:1093 */
        {"LocalUnlock", 1u}, /* kernel32.dll:1097 */
        {"LockFile", 5u}, /* kernel32.dll:1100 */
        {"MapDialogRect", 2u}, /* user32.dll:853 */
        {"MapWindowPoints", 4u}, /* user32.dll:860 */
        {"ModifyMenuA", 5u}, /* user32.dll:873 */
        {"MoveToEx", 4u}, /* gdi32.dll:487 */
        {"MulDiv", 3u}, /* kernel32.dll:1131 */
        {"OffsetRect", 3u}, /* user32.dll:888 */
        {"OffsetViewportOrgEx", 4u}, /* gdi32.dll:491 */
        {"OleInitialize", 1u}, /* ole32.dll:219 */
        {"OleIsCurrentClipboard", 1u}, /* ole32.dll:221 */
        {"OpenPrinterA", 3u}, /* winspool.drv:150 */
        {"PatBlt", 6u}, /* gdi32.dll:494 */
        {"PeekConsoleInputA", 4u}, /* kernel32.dll:1174 */
        {"PeekMessageA", 5u}, /* user32.dll:902 */
        {"PlayEnhMetaFile", 3u}, /* gdi32.dll:497 */
        {"PlaySoundA", 3u}, /* winmm.dll:20 */
        {"PostMessageA", 4u}, /* user32.dll:907 */
        {"PostQuitMessage", 1u}, /* user32.dll:909 */
        {"PostThreadMessageA", 4u}, /* user32.dll:910 */
        {"PrintDlgA", 1u}, /* comdlg32.dll:20 */
        {"PtInRect", 2u}, /* user32.dll:918 */
        {"PtVisible", 3u}, /* gdi32.dll:514 */
        {"RealizePalette", 1u}, /* gdi32.dll:516 */
        {"RectVisible", 2u}, /* gdi32.dll:518 */
        {"Rectangle", 5u}, /* gdi32.dll:519 */
        {"RedrawWindow", 4u}, /* user32.dll:951 */
        {"RegisterClassA", 1u}, /* user32.dll:953 */
        {"RegisterClipboardFormatA", 1u}, /* user32.dll:957 */
        {"RemoveDirectoryA", 1u}, /* kernel32.dll:1307 */
        {"RemoveMenu", 3u}, /* user32.dll:990 */
        {"RemovePropA", 2u}, /* user32.dll:991 */
        {"ReplaceTextA", 1u}, /* comdlg32.dll:24 */
        {"RestoreDC", 2u}, /* gdi32.dll:529 */
        {"ReuseDDElParam", 5u}, /* user32.dll:998 */
        {"SaveDC", 1u}, /* gdi32.dll:531 */
        {"ScaleViewportExtEx", 6u}, /* gdi32.dll:534 */
        {"ScaleWindowExtEx", 6u}, /* gdi32.dll:535 */
        {"ScreenToClient", 2u}, /* user32.dll:999 */
        {"ScrollWindow", 5u}, /* user32.dll:1002 */
        {"SelectObject", 2u}, /* gdi32.dll:580 */
        {"SelectPalette", 3u}, /* gdi32.dll:581 */
        {"SetAbortProc", 2u}, /* gdi32.dll:582 */
        {"SetActiveWindow", 1u}, /* user32.dll:1018 */
        {"SetBkColor", 2u}, /* gdi32.dll:587 */
        {"SetBkMode", 2u}, /* gdi32.dll:588 */
        {"SetBoundsRect", 3u}, /* gdi32.dll:589 */
        {"SetConsoleTitleA", 1u}, /* kernel32.dll:1417 */
        {"SetCursor", 1u}, /* user32.dll:1030 */
        {"SetFocus", 1u}, /* user32.dll:1045 */
        {"SetForegroundWindow", 1u}, /* user32.dll:1047 */
        {"SetMapMode", 2u}, /* gdi32.dll:609 */
        {"SetMenu", 2u}, /* user32.dll:1060 */
        {"SetMenuItemBitmaps", 5u}, /* user32.dll:1064 */
        {"SetPixelV", 4u}, /* gdi32.dll:619 */
        {"SetPropA", 3u}, /* user32.dll:1081 */
        {"SetROP2", 2u}, /* gdi32.dll:621 */
        {"SetRect", 5u}, /* user32.dll:1083 */
        {"SetRectEmpty", 1u}, /* user32.dll:1084 */
        {"SetScrollInfo", 4u}, /* user32.dll:1085 */
        {"SetScrollPos", 4u}, /* user32.dll:1086 */
        {"SetScrollRange", 5u}, /* user32.dll:1087 */
        {"SetStretchBltMode", 2u}, /* gdi32.dll:624 */
        {"GetStretchBltMode", 1u}, /* gdi32.dll */
        {"SetTextAlign", 2u}, /* gdi32.dll:626 */
        {"SetTextColor", 2u}, /* gdi32.dll:628 */
        {"SetViewportExtEx", 4u}, /* gdi32.dll:630 */
        {"SetViewportOrgEx", 4u}, /* gdi32.dll:631 */
        {"SetWindowExtEx", 4u}, /* gdi32.dll:634 */
        {"SetWindowLongA", 3u}, /* user32.dll:1112 */
        {"SetWindowOrgEx", 4u}, /* gdi32.dll:635 */
        {"SetWindowPos", 7u}, /* user32.dll:1117 */
        {"SetWindowsHookExA", 4u}, /* user32.dll:1125 */
        {"ShowOwnedPopups", 2u}, /* user32.dll:1132 */
        {"ShowScrollBar", 3u}, /* user32.dll:1133 */
        {"ShowWindow", 2u}, /* user32.dll:1136 */
        {"StartDocA", 2u}, /* gdi32.dll:637 */
        {"StartDocPrinterA", 3u}, /* winspool.drv:182 */
        {"StartPage", 1u}, /* gdi32.dll:640 */
        {"StartPagePrinter", 1u}, /* winspool.drv:184 */
        {"StgCreateDocfileOnILockBytes", 4u}, /* ole32.dll:273 */
        {"StgCreateDocfile", 4u}, /* ole32.dll */
        {"StgOpenStorageOnILockBytes", 6u}, /* ole32.dll:285 */
        {"StgOpenStorage", 6u}, /* ole32.dll */
        {"StretchDIBits", 13u}, /* gdi32.dll:642 */
        {"SetDIBits", 7u}, /* gdi32.dll */
        {"SetDIBitsToDevice", 12u}, /* gdi32.dll */
        {"SystemParametersInfoA", 4u}, /* user32.dll:1150 */
        {"TabbedTextOutA", 8u}, /* user32.dll:1153 */
        {"TextOutA", 5u}, /* gdi32.dll:646 */
        {"TrackPopupMenu", 7u}, /* user32.dll:1162 */
        {"TranslateAcceleratorA", 3u}, /* user32.dll:1165 */
        {"TranslateMessage", 1u}, /* user32.dll:1168 */
        {"UnhookWindowsHookEx", 1u}, /* user32.dll:1172 */
        {"UnlockFile", 5u}, /* kernel32.dll:1589 */
        {"UnpackDDElParam", 4u}, /* user32.dll:1176 */
        {"UpdateWindow", 1u}, /* user32.dll:1193 */
        {"ValidateRect", 2u}, /* user32.dll:1205 */
        {"ValidateRgn", 2u},
        {"WinHelpA", 4u}, /* user32.dll:1219 */
        {"WriteConsoleA", 5u}, /* kernel32.dll:1666 */
        {"WritePrinter", 4u}, /* winspool.drv:188 */
        {"WritePrivateProfileStringA", 4u}, /* kernel32.dll:1682 */
        {"lstrcatA", 2u}, /* kernel32.dll:1709 */
        {"lstrcatW", 2u}, /* kernel32.dll */
        {"lstrcmpA", 2u}, /* kernel32.dll:1712 */
        {"lstrcpyA", 2u}, /* kernel32.dll:1718 */
        {"wcscmp", 2u}, /* msvcrt.dll */
        {"_beginthreadex", 6u}, /* msvcrt.dll */
    };
    size_t i;
    for (i = 0u; i < sizeof(imports) / sizeof(imports[0]); ++i)
        if (win_equal(name, imports[i].name)) return imports[i].count;
    return UINT8_MAX; /* Unknown signature, distinct from a known zero-argument function. */
}

/* These modules are not modelled, but language runtimes load them by name (the
 * D runtime DbgHelp, the UCRT the AppPolicy queries) and carry on when a call
 * fails, so the x86 stack must stay balanced. All of these are WINAPI. The
 * value is in x86 stack words: a DWORD64 takes two. */
static int win_unmodelled_stack_words(const char *module, const char *name, uint8_t *words)
{
    static const struct { const char *name; uint8_t words; } exports[] = {
        {"ImagehlpApiVersion", 0u},   {"StackWalk64", 9u},          {"SymCleanup", 1u},           {"SymFunctionTableAccess64", 3u},
        {"SymGetLineFromAddr64", 5u}, {"SymGetModuleBase64", 3u},   {"SymGetModuleInfo64", 4u},   {"SymGetOptions", 0u},
        {"SymGetSearchPath", 3u},     {"SymGetSymFromAddr64", 5u},  {"SymInitialize", 3u},        {"SymLoadModule64", 7u},
        {"SymRegisterCallback64", 4u}, {"SymSetOptions", 1u},       {"SymUnloadModule64", 3u},
    };
    static const struct { const char *name; uint8_t words; } winsock[] = {
        {"accept", 3u}, {"bind", 3u}, {"closesocket", 1u}, {"connect", 3u},
        {"getpeername", 3u}, {"getsockname", 3u}, {"getsockopt", 5u}, {"htonl", 1u},
        {"htons", 1u}, {"inet_addr", 1u}, {"inet_ntoa", 1u}, {"ioctlsocket", 3u},
        {"listen", 2u}, {"ntohl", 1u}, {"ntohs", 1u}, {"recv", 4u},
        {"recvfrom", 6u}, {"select", 5u}, {"send", 4u}, {"sendto", 6u},
        {"setsockopt", 5u}, {"shutdown", 2u}, {"socket", 3u}, {"gethostbyaddr", 3u},
        {"gethostbyname", 1u}, {"getprotobyname", 1u}, {"getprotobynumber", 1u}, {"getservbyname", 2u},
        {"getservbyport", 2u}, {"gethostname", 2u}, {"WSAAsyncSelect", 4u}, {"WSAAsyncGetHostByAddr", 7u},
        {"WSAAsyncGetHostByName", 5u}, {"WSAAsyncGetProtoByNumber", 5u}, {"WSAAsyncGetProtoByName", 5u}, {"WSAAsyncGetServByPort", 6u},
        {"WSAAsyncGetServByName", 6u}, {"WSACancelAsyncRequest", 1u}, {"WSASetBlockingHook", 1u}, {"WSAUnhookBlockingHook", 0u},
        {"WSAGetLastError", 0u}, {"WSASetLastError", 1u}, {"WSACancelBlockingCall", 0u}, {"WSAIsBlocking", 0u},
        {"WSAStartup", 2u}, {"WSACleanup", 0u}, {"__WSAFDIsSet", 2u}, {"WSASocketA", 6u},
        {"WSASocketW", 6u}, {"WSARecv", 7u}, {"WSASend", 7u}, {"WSAIoctl", 9u},
        {"WSACreateEvent", 0u}, {"WSACloseEvent", 1u}, {"WSAEventSelect", 3u}, {"WSAEnumNetworkEvents", 3u},
        {"WSAWaitForMultipleEvents", 5u}, {"getaddrinfo", 4u}, {"freeaddrinfo", 1u}, {"getnameinfo", 7u},
    };
    /* Zero is a true answer here: the guest has the classic look, so there is
     * no theme to open and no paint buffer to begin, no input method, and no session ever changes. */
    static const struct { const char *module, *name; uint8_t words; } others[] = {
        {"uxtheme.dll", "IsAppThemed", 0u}, {"uxtheme.dll", "IsThemeActive", 0u},
        {"uxtheme.dll", "OpenThemeData", 2u}, {"uxtheme.dll", "OpenThemeDataForDpi", 3u}, {"uxtheme.dll", "GetWindowTheme", 1u},
        {"uxtheme.dll", "SetWindowTheme", 3u}, {"uxtheme.dll", "BufferedPaintInit", 0u}, {"uxtheme.dll", "BufferedPaintUnInit", 0u},
        {"uxtheme.dll", "BeginBufferedPaint", 5u},
        {"dwmapi.dll", "DwmIsCompositionEnabled", 1u}, {"dwmapi.dll", "DwmSetWindowAttribute", 4u}, {"dwmapi.dll", "DwmGetWindowAttribute", 4u},
        {"dwmapi.dll", "DwmExtendFrameIntoClientArea", 2u}, {"dwmapi.dll", "DwmEnableBlurBehindWindow", 2u}, {"dwmapi.dll", "DwmDefWindowProc", 5u},
        {"imm32.dll", "ImmAssociateContext", 2u}, {"imm32.dll", "ImmAssociateContextEx", 3u}, {"imm32.dll", "ImmGetContext", 1u},
        {"imm32.dll", "ImmReleaseContext", 2u}, {"imm32.dll", "ImmIsIME", 1u}, {"imm32.dll", "ImmGetCompositionStringW", 4u},
        {"imm32.dll", "ImmNotifyIME", 4u}, {"imm32.dll", "ImmSetOpenStatus", 2u}, {"imm32.dll", "ImmGetOpenStatus", 1u},
        {"imm32.dll", "ImmGetConversionStatus", 3u}, {"imm32.dll", "ImmSetConversionStatus", 3u}, {"imm32.dll", "ImmSetCompositionWindow", 2u},
        {"imm32.dll", "ImmSetCompositionFontW", 2u}, {"imm32.dll", "ImmGetDefaultIMEWnd", 1u}, {"imm32.dll", "ImmDisableIME", 1u},
        {"wtsapi32.dll", "WTSRegisterSessionNotification", 2u}, {"wtsapi32.dll", "WTSUnRegisterSessionNotification", 1u},
    };
    size_t i;
    for (i = 0u; i < sizeof(others) / sizeof(others[0]); ++i)
        if (strcmp(name, others[i].name) == 0 && win_equal(module, others[i].module)) {
            *words = others[i].words;
            return 1;
        }
    if (win_prefix(module, "api-ms-win-appmodel-runtime-") && strncmp(name, "AppPolicyGet", 12u) == 0) {
        *words = 2u; /* Every AppPolicyGet* query is (HANDLE token, enum *policy). */
        return 1;
    }
    if (win_equal(module, "wsock32.dll") || win_equal(module, "ws2_32.dll")) {
        for (i = 0u; i < sizeof(winsock) / sizeof(winsock[0]); ++i) {
            if (strcmp(name, winsock[i].name) == 0) {
                *words = winsock[i].words;
                return 1;
            }
        }
        return 0;
    }
    if (!win_equal(module, "dbghelp.dll")) return 0;
    for (i = 0u; i < sizeof(exports) / sizeof(exports[0]); ++i) {
        if (strcmp(name, exports[i].name) == 0) {
            *words = exports[i].words;
            return 1;
        }
    }
    return 0;
}

/* Generated from the forwarder DLLs in System32\\downlevel and SysWOW64\\downlevel of Windows 10.0.26100
 * and from the import libraries of the Windows SDK, hosts from apisetschema.dll (kernelbase as kernel32, combase as
 * ole32, sechost as advapi32, which this library models), and from the contracts that the programs of System32 import.
 * Complete export lists, sorted for binary search. */
static const char *const win_api_set_names_0[] = {
    "CreateNewAdvertisingId", "EnableAdvertisingId", "EnableAdvertisingIdForUser", "QueryAdvertisingId", "QueryAdvertisingIdStatus",
    "QueryAdvertisingIdStatusForUser",
};
static const char *const win_api_set_names_1[] = {
    "ClosePackageInfo", "GetApplicationUserModelId", "GetCurrentApplicationUserModelId", "GetCurrentPackageFamilyName", "GetCurrentPackageFullName",
    "GetCurrentPackageId", "GetCurrentPackageInfo", "GetCurrentPackagePath", "GetPackageFamilyName", "GetPackageFullName", "GetPackageId",
    "GetPackageInfo", "GetPackagePath", "GetPackagesByPackageFamily", "OpenPackageInfoByFullName", "PackageFamilyNameFromFullName",
    "PackageFamilyNameFromId", "PackageFullNameFromId", "PackageIdFromFullName", "PackageNameAndPublisherIdFromFamilyName",
};
static const char *const win_api_set_names_2[] = {
    "FindPackagesByPackageFamily", "FormatApplicationUserModelId", "GetApplicationUserModelIdFromToken", "GetPackageApplicationIds",
    "GetPackageFamilyNameFromToken", "GetPackageFullNameFromToken", "GetPackagePathByFullName", "GetStagedPackageOrigin",
    "GetStagedPackagePathByFullName", "OpenPackageInfoByFullNameForUser", "ParseApplicationUserModelId", "VerifyApplicationUserModelId",
    "VerifyPackageFamilyName", "VerifyPackageFullName", "VerifyPackageId", "VerifyPackageRelativeApplicationId",
};
static const char *const win_api_set_names_3[] = {
    "AppPolicyGetClrCompat", "AppPolicyGetCreateFileAccess", "AppPolicyGetLifecycleManagement", "AppPolicyGetMediaFoundationCodecLoading",
    "AppPolicyGetProcessTerminationMethod", "AppPolicyGetShowDeveloperDiagnostic", "AppPolicyGetThreadInitializationType",
    "AppPolicyGetWindowingModel",
};
static const char *const win_api_set_names_4[] = {
    "GetCurrentPackageInfo2", "GetCurrentPackagePath2", "GetPackageInfo2", "GetPackagePathByFullName2", "GetStagedPackagePathByFullName2",
};
static const char *const win_api_set_names_5[] = {
    "CheckIsMSIXPackage",
};
static const char *const win_api_set_names_6[] = {
    "AddPackageDependency", "DeletePackageDependency", "GetIdForPackageDependencyContext", "GetResolvedPackageFullNameForPackageDependency",
    "RemovePackageDependency", "TryCreatePackageDependency",
};
static const char *const win_api_set_names_7[] = {
    "GetPackageGraphRevisionId",
};
static const char *const win_api_set_names_8[] = {
    "AddPackageDependency2", "FindPackageDependency", "GetPackageDependencyInformation", "GetProcessesUsingPackageDependency",
    "GetResolvedPackageFullNameForPackageDependency2", "TryCreatePackageDependency2",
};
static const char *const win_api_set_names_9[] = {
    "NotifyBootConfigStatus",
};
static const char *const win_api_set_names_10[] = {
    "IsTextUnicode",
};
static const char *const win_api_set_names_11[] = {
    "IsApiSetImplemented",
};
static const char *const win_api_set_names_12[] = {
    "GetApiSetModuleBaseName",
};
static const char *const win_api_set_names_13[] = {
    "AddAtomA", "AddAtomW", "DeleteAtom", "FindAtomA", "FindAtomW", "GetAtomNameA", "GetAtomNameW", "GlobalAddAtomA", "GlobalAddAtomExA",
    "GlobalAddAtomExW", "GlobalAddAtomW", "GlobalDeleteAtom", "GlobalFindAtomA", "GlobalFindAtomW", "GlobalGetAtomNameA", "GlobalGetAtomNameW",
    "InitAtomTable",
};
static const char *const win_api_set_names_14[] = {
    "RaiseCustomSystemEventTrigger",
};
static const char *const win_api_set_names_15[] = {
    "AdjustCalendarDate", "ConvertCalDateTimeToSystemTime", "ConvertSystemTimeToCalDateTime", "GetCalendarDateFormatEx",
    "GetCalendarSupportedDateRange", "IsCalendarLeapYear", "UpdateCalendarDayOfWeek",
};
static const char *const win_api_set_names_16[] = {
    "CLSIDFromProgID", "CLSIDFromString", "CoAddRefServerProcess", "CoAllowUnmarshalerCLSID", "CoCancelCall", "CoCopyProxy",
    "CoCreateFreeThreadedMarshaler", "CoCreateGuid", "CoCreateInstance", "CoCreateInstanceEx", "CoCreateInstanceFromApp", "CoDecodeProxy",
    "CoDecrementMTAUsage", "CoDisableCallCancellation", "CoDisconnectContext", "CoDisconnectObject", "CoEnableCallCancellation",
    "CoFreeUnusedLibraries", "CoFreeUnusedLibrariesEx", "CoGetApartmentType", "CoGetCallContext", "CoGetCallerTID", "CoGetCancelObject",
    "CoGetClassObject", "CoGetContextToken", "CoGetCurrentLogicalThreadId", "CoGetCurrentProcess", "CoGetDefaultContext",
    "CoGetInterfaceAndReleaseStream", "CoGetMalloc", "CoGetMarshalSizeMax", "CoGetObjectContext", "CoGetPSClsid", "CoGetStandardMarshal",
    "CoGetStdMarshalEx", "CoGetTreatAsClass", "CoImpersonateClient", "CoIncrementMTAUsage", "CoInitializeEx", "CoInitializeSecurity",
    "CoInvalidateRemoteMachineBindings", "CoIsHandlerConnected", "CoLockObjectExternal", "CoMarshalHresult", "CoMarshalInterThreadInterfaceInStream",
    "CoMarshalInterface", "CoQueryAuthenticationServices", "CoQueryClientBlanket", "CoQueryProxyBlanket", "CoRegisterClassObject",
    "CoRegisterPSClsid", "CoRegisterSurrogate", "CoReleaseMarshalData", "CoReleaseServerProcess", "CoResumeClassObjects", "CoRevertToSelf",
    "CoRevokeClassObject", "CoSetCancelObject", "CoSetProxyBlanket", "CoSuspendClassObjects", "CoSwitchCallContext", "CoTaskMemAlloc",
    "CoTaskMemFree", "CoTaskMemRealloc", "CoTestCancel", "CoUninitialize", "CoUnmarshalHresult", "CoUnmarshalInterface", "CoWaitForMultipleHandles",
    "CoWaitForMultipleObjects", "CreateStreamOnHGlobal", "FreePropVariantArray", "GetHGlobalFromStream", "IIDFromString", "ProgIDFromCLSID",
    "PropVariantClear", "PropVariantCopy", "StringFromCLSID", "StringFromGUID2", "StringFromIID",
};
static const char *const win_api_set_names_17[] = {
    "CoRegisterActivationFilter", "RoGetAgileReference",
};
static const char *const win_api_set_names_18[] = {
    "CLSIDFromProgIDEx", "CoFileTimeNow",
};
static const char *const win_api_set_names_19[] = {
    "CoRegisterDeviceCatalog", "CoRevokeDeviceCatalog",
};
static const char *const win_api_set_names_20[] = {
    "CreateILockBytesOnHGlobal", "FmtIdToPropStgName", "GetConvertStg", "GetHGlobalFromILockBytes", "PropStgNameToFmtId", "ReadClassStg",
    "ReadClassStm", "StgCreateDocfile", "StgCreateDocfileOnILockBytes", "StgCreatePropSetStg", "StgCreatePropStg", "StgCreateStorageEx",
    "StgIsStorageFile", "StgIsStorageILockBytes", "StgOpenPropStg", "StgOpenStorage", "StgOpenStorageEx", "StgOpenStorageOnILockBytes", "StgSetTimes",
    "WriteClassStg", "WriteClassStm",
};
static const char *const win_api_set_names_21[] = {
    "CStdAsyncStubBuffer2_Connect", "CStdAsyncStubBuffer2_Disconnect", "CStdAsyncStubBuffer2_Release", "CStdAsyncStubBuffer_AddRef",
    "CStdAsyncStubBuffer_Connect", "CStdAsyncStubBuffer_Disconnect", "CStdAsyncStubBuffer_Invoke", "CStdAsyncStubBuffer_QueryInterface",
    "CStdAsyncStubBuffer_Release", "CStdStubBuffer2_Connect", "CStdStubBuffer2_CountRefs", "CStdStubBuffer2_Disconnect",
    "CStdStubBuffer2_QueryInterface", "NdrProxyForwardingFunction10", "NdrProxyForwardingFunction11", "NdrProxyForwardingFunction12",
    "NdrProxyForwardingFunction13", "NdrProxyForwardingFunction14", "NdrProxyForwardingFunction15", "NdrProxyForwardingFunction16",
    "NdrProxyForwardingFunction17", "NdrProxyForwardingFunction18", "NdrProxyForwardingFunction19", "NdrProxyForwardingFunction20",
    "NdrProxyForwardingFunction21", "NdrProxyForwardingFunction22", "NdrProxyForwardingFunction23", "NdrProxyForwardingFunction24",
    "NdrProxyForwardingFunction25", "NdrProxyForwardingFunction26", "NdrProxyForwardingFunction27", "NdrProxyForwardingFunction28",
    "NdrProxyForwardingFunction29", "NdrProxyForwardingFunction3", "NdrProxyForwardingFunction30", "NdrProxyForwardingFunction31",
    "NdrProxyForwardingFunction32", "NdrProxyForwardingFunction4", "NdrProxyForwardingFunction5", "NdrProxyForwardingFunction6",
    "NdrProxyForwardingFunction7", "NdrProxyForwardingFunction8", "NdrProxyForwardingFunction9", "ObjectStublessClient10", "ObjectStublessClient11",
    "ObjectStublessClient12", "ObjectStublessClient13", "ObjectStublessClient14", "ObjectStublessClient15", "ObjectStublessClient16",
    "ObjectStublessClient17", "ObjectStublessClient18", "ObjectStublessClient19", "ObjectStublessClient20", "ObjectStublessClient21",
    "ObjectStublessClient22", "ObjectStublessClient23", "ObjectStublessClient24", "ObjectStublessClient25", "ObjectStublessClient26",
    "ObjectStublessClient27", "ObjectStublessClient28", "ObjectStublessClient29", "ObjectStublessClient3", "ObjectStublessClient30",
    "ObjectStublessClient31", "ObjectStublessClient32", "ObjectStublessClient4", "ObjectStublessClient5", "ObjectStublessClient6",
    "ObjectStublessClient7", "ObjectStublessClient8", "ObjectStublessClient9",
};
static const char *const win_api_set_names_22[] = {
    "CLSIDFromOle1Class", "CoDeactivateObject", "CoGetActivationState", "CoGetApartmentID", "CoGetCallState", "CoGetErrorInfo",
    "CoGetInstanceFromFile", "CoGetInstanceFromIStorage", "CoGetModuleArchitecture", "CoGetModuleType", "CoGetProcessIdentifier",
    "CoGetSystemSecurityPermissions", "CoPopServiceDomain", "CoPushServiceDomain", "CoReactivateObject", "CoRegisterInitializeSpy",
    "CoRegisterMallocSpy", "CoRegisterMessageFilter", "CoRegisterRacActivationToken", "CoRegisterSurrogateEx", "CoRetireServer",
    "CoRevokeInitializeSpy", "CoRevokeMallocSpy", "CoRevokeRacActivationToken", "CoSetErrorInfo", "FreePropVariantArrayWorker",
    "InternalCoStdMarshalObject", "InternalServerExceptionFilter", "InternalTlsAllocData", "UpdateDCOMSettings",
};
static const char *const win_api_set_names_23[] = {
    "ClearCommBreak", "ClearCommError", "EscapeCommFunction", "GetCommConfig", "GetCommMask", "GetCommModemStatus", "GetCommProperties",
    "GetCommState", "GetCommTimeouts", "PurgeComm", "SetCommBreak", "SetCommConfig", "SetCommMask", "SetCommState", "SetCommTimeouts", "SetupComm",
    "TransmitCommChar", "WaitCommEvent",
};
static const char *const win_api_set_names_24[] = {
    "OpenCommPort",
};
static const char *const win_api_set_names_25[] = {
    "GetCommPorts",
};
static const char *const win_api_set_names_26[] = {
    "AllocConsole", "GetConsoleCP", "GetConsoleMode", "GetConsoleOutputCP", "GetNumberOfConsoleInputEvents", "PeekConsoleInputA", "ReadConsoleA",
    "ReadConsoleInputA", "ReadConsoleInputW", "ReadConsoleW", "SetConsoleCtrlHandler", "SetConsoleMode", "WriteConsoleA", "WriteConsoleW",
};
static const char *const win_api_set_names_27[] = {
    "AttachConsole", "FreeConsole", "PeekConsoleInputA", "PeekConsoleInputW",
};
static const char *const win_api_set_names_28[] = {
    "ClosePseudoConsole", "CreatePseudoConsole", "ResizePseudoConsole",
};
static const char *const win_api_set_names_29[] = {
    "AllocConsoleWithOptions", "ReleasePseudoConsole",
};
static const char *const win_api_set_names_30[] = {
    "CreateConsoleScreenBuffer", "FillConsoleOutputAttribute", "FillConsoleOutputCharacterA", "FillConsoleOutputCharacterW",
    "FlushConsoleInputBuffer", "GenerateConsoleCtrlEvent", "GetConsoleCursorInfo", "GetConsoleScreenBufferInfo", "GetConsoleScreenBufferInfoEx",
    "GetLargestConsoleWindowSize", "ReadConsoleOutputA", "ReadConsoleOutputAttribute", "ReadConsoleOutputCharacterA", "ReadConsoleOutputCharacterW",
    "ReadConsoleOutputW", "ScrollConsoleScreenBufferA", "ScrollConsoleScreenBufferW", "SetConsoleActiveScreenBuffer", "SetConsoleCP",
    "SetConsoleCursorInfo", "SetConsoleCursorPosition", "SetConsoleOutputCP", "SetConsoleScreenBufferInfoEx", "SetConsoleScreenBufferSize",
    "SetConsoleTextAttribute", "SetConsoleWindowInfo", "WriteConsoleInputA", "WriteConsoleInputW", "WriteConsoleOutputA",
    "WriteConsoleOutputAttribute", "WriteConsoleOutputCharacterA", "WriteConsoleOutputCharacterW", "WriteConsoleOutputW",
};
static const char *const win_api_set_names_31[] = {
    "GetConsoleOriginalTitleA", "GetConsoleOriginalTitleW", "GetConsoleTitleA", "GetConsoleTitleW", "SetConsoleTitleA", "SetConsoleTitleW",
};
static const char *const win_api_set_names_32[] = {
    "AddConsoleAliasA", "AddConsoleAliasW", "ExpungeConsoleCommandHistoryA", "ExpungeConsoleCommandHistoryW", "GetConsoleAliasA",
    "GetConsoleAliasExesA", "GetConsoleAliasExesLengthA", "GetConsoleAliasExesLengthW", "GetConsoleAliasExesW", "GetConsoleAliasW",
    "GetConsoleAliasesA", "GetConsoleAliasesLengthA", "GetConsoleAliasesLengthW", "GetConsoleAliasesW", "GetConsoleCommandHistoryA",
    "GetConsoleCommandHistoryLengthA", "GetConsoleCommandHistoryLengthW", "GetConsoleCommandHistoryW", "GetConsoleDisplayMode", "GetConsoleFontSize",
    "GetConsoleHistoryInfo", "GetConsoleProcessList", "GetConsoleSelectionInfo", "GetConsoleWindow", "GetCurrentConsoleFont",
    "GetCurrentConsoleFontEx", "GetNumberOfConsoleMouseButtons", "SetConsoleDisplayMode", "SetConsoleHistoryInfo", "SetConsoleNumberOfCommandsA",
    "SetConsoleNumberOfCommandsW", "SetCurrentConsoleFontEx",
};
static const char *const win_api_set_names_33[] = {
    "GetDateFormatA", "GetDateFormatW", "GetTimeFormatA", "GetTimeFormatW",
};
static const char *const win_api_set_names_34[] = {
    "GetDateFormatEx", "GetTimeFormatEx",
};
static const char *const win_api_set_names_35[] = {
    "GetDurationFormatEx",
};
static const char *const win_api_set_names_36[] = {
    "DebugBreak", "IsDebuggerPresent", "OutputDebugStringA", "OutputDebugStringW",
};
static const char *const win_api_set_names_37[] = {
    "CheckRemoteDebuggerPresent", "ContinueDebugEvent", "DebugActiveProcess", "DebugActiveProcessStop", "DebugBreak",
    "IsDebuggerPresent", "WaitForDebugEvent",
};
static const char *const win_api_set_names_38[] = {
    "WaitForDebugEventEx",
};
static const char *const win_api_set_names_39[] = {
    "MiniDumpReadDumpStream", "MiniDumpWriteDump",
};
static const char *const win_api_set_names_40[] = {
    "DelayLoadFailureHook",
};
static const char *const win_api_set_names_41[] = {
    "ResolveDelayLoadedAPI", "ResolveDelayLoadsFromDll",
};
static const char *const win_api_set_names_42[] = {
    "CreateEnclave", "InitializeEnclave", "IsEnclaveTypeSupported", "LoadEnclaveData",
};
static const char *const win_api_set_names_43[] = {
    "CallEnclave", "DeleteEnclave", "LoadEnclaveImageA", "LoadEnclaveImageW", "TerminateEnclave",
};
static const char *const win_api_set_names_44[] = {
    "GetErrorMode", "GetLastError", "RaiseException", "SetErrorMode", "SetLastError", "SetUnhandledExceptionFilter", "UnhandledExceptionFilter",
};
static const char *const win_api_set_names_45[] = {
    "AddVectoredContinueHandler", "AddVectoredExceptionHandler", "GetLastError", "RaiseException", "RemoveVectoredContinueHandler",
    "RemoveVectoredExceptionHandler", "RestoreLastError", "SetLastError", "SetUnhandledExceptionFilter", "UnhandledExceptionFilter",
};
static const char *const win_api_set_names_46[] = {
    "RaiseFailFastException",
};
static const char *const win_api_set_names_47[] = {
    "FatalAppExitA", "FatalAppExitW", "GetThreadErrorMode", "SetThreadErrorMode", "TerminateProcessOnMemoryExhaustion",
};
static const char *const win_api_set_names_48[] = {
    "GetFeatureEnabledState", "RecordFeatureError", "RecordFeatureUsage", "SubscribeFeatureStateChangeNotification",
    "UnsubscribeFeatureStateChangeNotification",
};
static const char *const win_api_set_names_49[] = {
    "GetFeatureVariant",
};
static const char *const win_api_set_names_50[] = {
    "GetFeatureToggleConfiguration", "GetFeatureTogglesChangeToken", "NotifyFeatureToggleUsage",
};
static const char *const win_api_set_names_51[] = {
    "FlsAlloc", "FlsFree", "FlsGetValue", "FlsSetValue",
};
static const char *const win_api_set_names_52[] = {
    "FlsAlloc", "FlsFree", "FlsGetValue", "FlsSetValue", "IsThreadAFiber",
};
static const char *const win_api_set_names_53[] = {
    "FlsGetValue2",
};
static const char *const win_api_set_names_54[] = {
    "ConvertFiberToThread", "ConvertThreadToFiber", "CreateFiber", "DeleteFiber", "SwitchToFiber",
};
static const char *const win_api_set_names_55[] = {
    "ConvertThreadToFiberEx", "CreateFiberEx",
};
static const char *const win_api_set_names_56[] = {
    "DefineDosDeviceA", "DeleteVolumeMountPointA", "FindFirstVolumeA", "FindNextVolumeA", "GetLogicalDriveStringsA",
    "GetVolumeNameForVolumeMountPointA", "GetVolumePathNameA", "GetVolumePathNamesForVolumeNameA", "QueryDosDeviceA",
};
static const char *const win_api_set_names_57[] = {
    "CopyFileExA", "CreateDirectoryExA", "CreateSymbolicLinkA", "MoveFileWithProgressA", "ReplaceFileA",
};
static const char *const win_api_set_names_58[] = {
    "CopyFileFromAppW", "CreateDirectoryFromAppW", "CreateFile2FromAppW", "CreateFileFromAppW", "DeleteFileFromAppW", "FindFirstFileExFromAppW",
    "GetFileAttributesExFromAppW", "MoveFileFromAppW", "RemoveDirectoryFromAppW", "ReplaceFileFromAppW", "SetFileAttributesFromAppW",
};
static const char *const win_api_set_names_59[] = {
    "CompareFileTime", "CreateDirectoryA", "CreateDirectoryW", "CreateFileA", "CreateFileW", "DefineDosDeviceW", "DeleteFileA",
    "DeleteFileW", "DeleteVolumeMountPointW", "FileTimeToLocalFileTime", "FileTimeToSystemTime", "FindClose",
    "FindCloseChangeNotification", "FindFirstChangeNotificationA", "FindFirstChangeNotificationW", "FindFirstFileA", "FindFirstFileExA",
    "FindFirstFileExW", "FindFirstFileNameW", "FindFirstFileW", "FindFirstVolumeW", "FindNextChangeNotification", "FindNextFileA",
    "FindNextFileNameW", "FindNextFileW", "FindNextVolumeW", "FindVolumeClose", "FlushFileBuffers", "GetDiskFreeSpaceA",
    "GetDiskFreeSpaceExA", "GetDiskFreeSpaceExW", "GetDiskFreeSpaceW", "GetDriveTypeA", "GetDriveTypeW", "GetFileAttributesA",
    "GetFileAttributesExA", "GetFileAttributesExW", "GetFileAttributesW", "GetFileInformationByHandle", "GetFileSize", "GetFileSizeEx",
    "GetFileTime", "GetFileType", "GetFinalPathNameByHandleA", "GetFinalPathNameByHandleW", "GetFullPathNameA", "GetFullPathNameW",
    "GetLogicalDriveStringsW", "GetLogicalDrives", "GetLongPathNameA", "GetLongPathNameW", "GetShortPathNameW", "GetTempFileNameW",
    "GetVolumeInformationByHandleW", "GetVolumeInformationW", "GetVolumePathNameW", "LocalFileTimeToFileTime", "LockFile", "LockFileEx",
    "QueryDosDeviceW", "ReadFile", "ReadFileEx", "ReadFileScatter", "RemoveDirectoryA", "RemoveDirectoryW", "SetEndOfFile",
    "SetFileAttributesA", "SetFileAttributesW", "SetFileInformationByHandle", "SetFilePointer", "SetFilePointerEx", "SetFileTime",
    "SetFileValidData", "UnlockFile", "UnlockFileEx", "WriteFile", "WriteFileEx", "WriteFileGather",
};
static const char *const win_api_set_names_60[] = {
    "CreateFile2", "CreateFileW", "GetFileAttributesExW", "GetTempPathW", "GetVolumeNameForVolumeMountPointW",
    "GetVolumePathNamesForVolumeNameW", "ReadFile", "SetFilePointer", "WriteFile",
};
static const char *const win_api_set_names_61[] = {
    "GetCompressedFileSizeA", "GetCompressedFileSizeW", "SetFileIoOverlappedRange",
};
static const char *const win_api_set_names_62[] = {
    "AreFileApisANSI", "FindFirstStreamW", "FindNextStreamW", "GetTempFileNameA", "GetTempPathA", "GetVolumeInformationA", "SetFileApisToANSI",
    "SetFileApisToOEM",
};
static const char *const win_api_set_names_63[] = {
    "GetDiskSpaceInformationA", "GetDiskSpaceInformationW", "GetTempPath2A", "GetTempPath2W",
};
static const char *const win_api_set_names_64[] = {
    "AreShortNamesEnabled", "GetTempPath2A", "GetTempPath2W",
};
static const char *const win_api_set_names_65[] = {
    "CreateDirectory2A", "CreateDirectory2W", "CreateFile3", "DeleteFile2A", "DeleteFile2W", "RemoveDirectory2A", "RemoveDirectory2W",
};
static const char *const win_api_set_names_66[] = {
    "CopyFile2", "CopyFileExW", "CreateDirectoryExW", "CreateHardLinkW", "CreateSymbolicLinkW", "GetFileInformationByHandleEx", "MoveFileExW",
    "MoveFileWithProgressW", "ReOpenFile", "ReadDirectoryChangesW", "ReplaceFileW",
};
static const char *const win_api_set_names_67[] = {
    "OpenFileById",
};
static const char *const win_api_set_names_68[] = {
    "CopyFileW", "CreateHardLinkA",
};
static const char *const win_api_set_names_69[] = {
    "ReadDirectoryChangesExW",
};
static const char *const win_api_set_names_70[] = {
    "GetFileInformationByName",
};
static const char *const win_api_set_names_71[] = {
    "GetFirmwareEnvironmentVariableA", "GetFirmwareEnvironmentVariableExA", "GetFirmwareEnvironmentVariableExW", "GetFirmwareEnvironmentVariableW",
    "SetFirmwareEnvironmentVariableA", "SetFirmwareEnvironmentVariableExA", "SetFirmwareEnvironmentVariableExW", "SetFirmwareEnvironmentVariableW",
};
static const char *const win_api_set_names_72[] = {
    "CloseHandle", "CompareObjectHandles", "DuplicateHandle", "GetHandleInformation", "SetHandleInformation",
};
static const char *const win_api_set_names_73[] = {
    "GetProcessHeap", "GetProcessHeaps", "HeapAlloc", "HeapCompact", "HeapCreate", "HeapDestroy", "HeapFree", "HeapLock", "HeapQueryInformation",
    "HeapReAlloc", "HeapSetInformation", "HeapSize", "HeapSummary", "HeapUnlock", "HeapValidate", "HeapWalk",
};
static const char *const win_api_set_names_74[] = {
    "GlobalAlloc", "GlobalFree", "LocalAlloc", "LocalFree", "LocalLock", "LocalReAlloc", "LocalUnlock",
};
static const char *const win_api_set_names_75[] = {
    "GlobalAlloc", "GlobalFlags", "GlobalFree", "GlobalHandle", "GlobalLock", "GlobalReAlloc", "GlobalSize", "GlobalUnlock", "LocalAlloc",
    "LocalFlags", "LocalFree", "LocalLock", "LocalReAlloc", "LocalSize", "LocalUnlock",
};
static const char *const win_api_set_names_76[] = {
    "InitializeSListHead", "InterlockedCompareExchange", "InterlockedCompareExchange64", "InterlockedDecrement", "InterlockedExchange",
    "InterlockedExchangeAdd", "InterlockedFlushSList", "InterlockedIncrement", "InterlockedPopEntrySList", "InterlockedPushEntrySList",
    "InterlockedPushListSList", "QueryDepthSList",
};
static const char *const win_api_set_names_77[] = {
    "InitializeSListHead", "InterlockedFlushSList", "InterlockedPushListSListEx",
};
static const char *const win_api_set_names_78[] = {
    "CancelIoEx", "CreateIoCompletionPort", "DeviceIoControl", "GetOverlappedResult", "GetQueuedCompletionStatus", "GetQueuedCompletionStatusEx",
    "PostQueuedCompletionStatus",
};
static const char *const win_api_set_names_79[] = {
    "CancelIo", "CancelSynchronousIo", "GetOverlappedResultEx",
};
static const char *const win_api_set_names_80[] = {
    "BuildIoRingCancelRequest", "BuildIoRingReadFile", "BuildIoRingRegisterBuffers", "BuildIoRingRegisterFileHandles", "CloseIoRing", "CreateIoRing",
    "GetIoRingInfo", "IsIoRingOpSupported", "PopIoRingCompletion", "QueryIoRingCapabilities", "SetIoRingCompletionEvent", "SubmitIoRing",
};
static const char *const win_api_set_names_81[] = {
    "BuildIoRingFlushFile", "BuildIoRingWriteFile",
};
static const char *const win_api_set_names_82[] = {
    "BuildIoRingReadFileScatter", "BuildIoRingWriteFileGather",
};
static const char *const win_api_set_names_83[] = {
    "IsProcessInJob",
};
static const char *const win_api_set_names_84[] = {
    "AssignProcessToJobObject", "CreateJobObjectW", "OpenJobObjectW", "QueryInformationJobObject", "SetInformationJobObject", "TerminateJobObject",
};
static const char *const win_api_set_names_85[] = {
    "FreeMemoryJobObject", "QueryIoRateControlInformationJobObject", "SetIoRateControlInformationJobObject",
};
static const char *const win_api_set_names_86[] = {
    "AddLocalAlternateComputerNameA", "CreateFileMappingNumaA", "CreateFileTransactedA", "CreateJobObjectA", "FindFirstVolumeMountPointA",
    "FindNextVolumeMountPointA", "GetFileAttributesTransactedA", "OpenJobObjectA", "SetDllDirectoryA", "SetVolumeLabelA", "SetVolumeMountPointA",
};
static const char *const win_api_set_names_87[] = {
    "AddLocalAlternateComputerNameW", "BackupRead", "BackupSeek", "BackupWrite", "BindIoCompletionCallback", "CopyFileA", "CopyFileW",
    "CreateFileMappingA", "CreateFileTransactedW", "CreateMailslotA", "CreateNamedPipeA", "CreateSemaphoreW", "DnsHostnameToComputerNameW",
    "DosDateTimeToFileTime", "FatalAppExitA", "FatalAppExitW", "FileTimeToDosDateTime", "FindResourceA", "FindResourceExA", "FindResourceW",
    "GetComputerNameA", "GetComputerNameW", "GetConsoleWindow", "GetDurationFormatEx", "GetMaximumProcessorGroupCount", "GetNamedPipeClientProcessId",
    "GetNamedPipeServerProcessId", "GetShortPathNameA", "GetStartupInfoA", "GetStringTypeExA", "GetSystemPowerStatus", "GetSystemWow64DirectoryA",
    "GetSystemWow64DirectoryW", "GetTapeParameters", "GetTempPathA", "GetThreadSelectorEntry", "GlobalMemoryStatus", "IsSystemResumeAutomatic",
    "LoadLibraryA", "LoadLibraryW", "MoveFileA", "MoveFileExA", "MoveFileW", "MulDiv", "OpenFile", "PulseEvent", "RaiseFailFastException",
    "RegisterWaitForSingleObject", "RequestWakeupLatency", "SetConsoleTitleA", "SetFileCompletionNotificationModes", "SetHandleCount",
    "SetMailslotInfo", "SetSystemPowerState", "SetVolumeLabelW", "UnregisterWait", "WTSGetActiveConsoleSessionId", "WaitForMultipleObjects",
};
static const char *const win_api_set_names_88[] = {
    "CreateSemaphoreW", "FindFirstVolumeMountPointW", "FindNextVolumeMountPointW", "FindVolumeMountPointClose",
    "GetFileAttributesTransactedW", "GetFirmwareType", "GetNumaAvailableMemoryNodeEx", "GetNumaNodeProcessorMask",
    "GetNumaProcessorNodeEx", "PowerClearRequest", "PowerCreateRequest", "PowerSetRequest", "SetDllDirectoryW",
    "SetThreadIdealProcessor", "SetVolumeMountPointW", "VerifyVersionInfoW",
};
static const char *const win_api_set_names_89[] = {
    "GetBinaryTypeW", "Module32First", "Module32Next", "OpenFileMappingA", "OpenMutexA", "Process32First", "Process32Next",
    "SetTermsrvAppInstallMode", "VerifyVersionInfoA",
};
static const char *const win_api_set_names_90[] = {
    "CopyFileTransactedW", "CreateDirectoryTransactedW", "CreateHardLinkTransactedW", "CreateMailslotW", "CreateSymbolicLinkTransactedW",
    "DeleteFileTransactedW", "FindFirstFileTransactedW", "GetBinaryTypeA", "GetCompressedFileSizeTransactedW", "GetFullPathNameTransactedW",
    "GetLongPathNameTransactedW", "MoveFileTransactedW", "RemoveDirectoryTransactedW", "SetFileAttributesTransactedW",
};
static const char *const win_api_set_names_91[] = {
    "GetMailslotInfo",
};
static const char *const win_api_set_names_92[] = {
    "GetDllDirectoryW", "SetThreadExecutionState",
};
static const char *const win_api_set_names_93[] = {
    "GetDevicePowerState", "GetMaximumProcessorCount",
};
static const char *const win_api_set_names_94[] = {
    "BaseSetLastNTError", "CheckElevation", "CheckElevationEnabled", "CompareCalendarDates", "DosPathToSessionPathW", "EnumerateLocalComputerNamesW",
    "GetCalendarMonthsInYear", "RegisterWaitForInputIdle", "RemoveLocalAlternateComputerNameW", "SetLocalPrimaryComputerNameW",
    "Wow64EnableWow64FsRedirection", "_lclose", "_lcreat", "_llseek", "_lopen", "_lread", "_lwrite",
};
static const char *const win_api_set_names_95[] = {
    "PrivCopyFileExW",
};
static const char *const win_api_set_names_96[] = {
    "MulDiv",
};
static const char *const win_api_set_names_97[] = {
    "AddDllDirectory", "DisableThreadLibraryCalls", "FindResourceExW", "FindStringOrdinal", "FreeLibrary", "FreeLibraryAndExitThread", "FreeResource",
    "GetModuleFileNameA", "GetModuleFileNameW", "GetModuleHandleA", "GetModuleHandleExA", "GetModuleHandleExW", "GetModuleHandleW", "GetProcAddress",
    "LoadLibraryExA", "LoadLibraryExW", "LoadResource", "LoadStringA", "LoadStringW", "LockResource", "RemoveDllDirectory",
    "SetDefaultDllDirectories", "SizeofResource",
};
static const char *const win_api_set_names_98[] = {
    "EnumResourceLanguagesExA", "EnumResourceLanguagesExW", "EnumResourceNamesExA", "EnumResourceNamesExW", "EnumResourceTypesExA",
    "EnumResourceTypesExW", "FreeLibrary", "GetModuleHandleW", "GetProcAddress", "LoadLibraryExW",
};
static const char *const win_api_set_names_99[] = {
    "AddDllDirectory", "DisableThreadLibraryCalls", "EnumResourceLanguagesExA", "EnumResourceLanguagesExW", "EnumResourceNamesExA",
    "EnumResourceNamesExW", "EnumResourceTypesExA", "EnumResourceTypesExW", "FindResourceExW", "FindStringOrdinal", "FreeLibrary",
    "FreeLibraryAndExitThread", "FreeResource", "GetModuleFileNameA", "GetModuleFileNameW", "GetModuleHandleA", "GetModuleHandleExA",
    "GetModuleHandleExW", "GetModuleHandleW", "GetProcAddress", "LoadLibraryExA", "LoadLibraryExW", "LoadResource", "LoadStringA", "LoadStringW",
    "LockResource", "RemoveDllDirectory", "SetDefaultDllDirectories", "SizeofResource",
};
static const char *const win_api_set_names_100[] = {
    "FindResourceW", "LoadLibraryA", "LoadLibraryW",
};
static const char *const win_api_set_names_101[] = {
    "EnumResourceNamesW",
};
static const char *const win_api_set_names_102[] = {
    "EnumResourceNamesA",
};
static const char *const win_api_set_names_103[] = {
    "LoadPackagedLibrary", "QueryOptionalDelayLoadedAPI",
};
static const char *const win_api_set_names_104[] = {
    "EnumCalendarInfoA", "EnumCalendarInfoExA", "EnumDateFormatsA", "EnumDateFormatsExA", "EnumLanguageGroupLocalesA", "EnumSystemCodePagesA",
    "EnumSystemLanguageGroupsA", "EnumTimeFormatsA", "EnumUILanguagesA", "FoldStringA", "GetCPInfoExA", "GetCalendarInfoA", "GetCurrencyFormatA",
    "GetGeoInfoA", "GetNumberFormatA", "GetStringTypeExA", "SetCalendarInfoA", "SetLocaleInfoA",
};
static const char *const win_api_set_names_105[] = {
    "ConvertDefaultLocale", "EnumSystemGeoID", "EnumSystemLocalesA", "EnumSystemLocalesW", "FindNLSString", "FindNLSStringEx", "FormatMessageA",
    "FormatMessageW", "GetACP", "GetCPInfo", "GetCPInfoExW", "GetCalendarInfoEx", "GetCalendarInfoW", "GetFileMUIInfo", "GetFileMUIPath",
    "GetGeoInfoW", "GetLocaleInfoA", "GetLocaleInfoEx", "GetLocaleInfoW", "GetNLSVersion", "GetNLSVersionEx", "GetOEMCP",
    "GetProcessPreferredUILanguages", "GetSystemDefaultLCID", "GetSystemDefaultLangID", "GetSystemPreferredUILanguages", "GetThreadLocale",
    "GetThreadPreferredUILanguages", "GetThreadUILanguage", "GetUILanguageInfo", "GetUserDefaultLCID", "GetUserDefaultLangID",
    "GetUserDefaultLocaleName", "GetUserGeoID", "GetUserPreferredUILanguages", "IdnToAscii", "IdnToUnicode", "IsDBCSLeadByte", "IsDBCSLeadByteEx",
    "IsNLSDefinedString", "IsValidCodePage", "IsValidLanguageGroup", "IsValidLocale", "IsValidLocaleName", "IsValidNLSVersion", "LCMapStringA",
    "LCMapStringEx", "LCMapStringW", "LocaleNameToLCID", "ResolveLocaleName", "SetCalendarInfoW", "SetLocaleInfoW", "SetProcessPreferredUILanguages",
    "SetThreadLocale", "SetThreadPreferredUILanguages", "SetThreadUILanguage", "SetUserGeoID", "VerLanguageNameA", "VerLanguageNameW",
};
static const char *const win_api_set_names_106[] = {
    "EnumSystemLocalesEx",
};
static const char *const win_api_set_names_107[] = {
    "GetSystemDefaultLocaleName", "LCIDToLocaleName",
};
static const char *const win_api_set_names_108[] = {
    "EnumSystemGeoNames", "GetGeoInfoEx", "GetUserDefaultGeoName", "SetUserGeoName",
};
static const char *const win_api_set_names_109[] = {
    "RestoreThreadPreferredUILanguages", "SetThreadPreferredUILanguages2",
};
static const char *const win_api_set_names_110[] = {
    "EnumCalendarInfoExEx", "EnumCalendarInfoExW", "EnumCalendarInfoW", "EnumDateFormatsExEx", "EnumDateFormatsExW", "EnumDateFormatsW",
    "EnumSystemCodePagesW", "EnumTimeFormatsEx", "EnumTimeFormatsW", "GetCurrencyFormatEx", "GetCurrencyFormatW", "GetNumberFormatEx",
};
static const char *const win_api_set_names_111[] = {
    "CompareStringA", "EnumLanguageGroupLocalesW", "EnumSystemLanguageGroupsW", "EnumUILanguagesW", "GetNumberFormatW", "GetStringTypeA",
    "GetSystemDefaultLocaleName", "GetSystemDefaultUILanguage", "GetUserDefaultUILanguage", "LCIDToLocaleName",
};
static const char *const win_api_set_names_112[] = {
    "CLIPFORMAT_UserFree", "CLIPFORMAT_UserFree64", "CLIPFORMAT_UserMarshal", "CLIPFORMAT_UserMarshal64", "CLIPFORMAT_UserSize",
    "CLIPFORMAT_UserSize64", "CLIPFORMAT_UserUnmarshal", "CLIPFORMAT_UserUnmarshal64", "HACCEL_UserFree", "HACCEL_UserFree64", "HACCEL_UserMarshal",
    "HACCEL_UserMarshal64", "HACCEL_UserSize", "HACCEL_UserSize64", "HACCEL_UserUnmarshal", "HACCEL_UserUnmarshal64", "HBITMAP_UserFree",
    "HBITMAP_UserFree64", "HBITMAP_UserMarshal", "HBITMAP_UserMarshal64", "HBITMAP_UserSize", "HBITMAP_UserSize64", "HBITMAP_UserUnmarshal",
    "HBITMAP_UserUnmarshal64", "HBRUSH_UserFree", "HBRUSH_UserFree64", "HBRUSH_UserMarshal", "HBRUSH_UserMarshal64", "HBRUSH_UserSize",
    "HBRUSH_UserSize64", "HBRUSH_UserUnmarshal", "HBRUSH_UserUnmarshal64", "HDC_UserFree", "HDC_UserFree64", "HDC_UserMarshal", "HDC_UserMarshal64",
    "HDC_UserSize", "HDC_UserSize64", "HDC_UserUnmarshal", "HDC_UserUnmarshal64", "HGLOBAL_UserFree", "HGLOBAL_UserFree64", "HGLOBAL_UserMarshal",
    "HGLOBAL_UserMarshal64", "HGLOBAL_UserSize", "HGLOBAL_UserSize64", "HGLOBAL_UserUnmarshal", "HGLOBAL_UserUnmarshal64", "HICON_UserFree",
    "HICON_UserFree64", "HICON_UserMarshal", "HICON_UserMarshal64", "HICON_UserSize", "HICON_UserSize64", "HICON_UserUnmarshal",
    "HICON_UserUnmarshal64", "HMENU_UserFree", "HMENU_UserFree64", "HMENU_UserMarshal", "HMENU_UserMarshal64", "HMENU_UserSize", "HMENU_UserSize64",
    "HMENU_UserUnmarshal", "HMENU_UserUnmarshal64", "HMONITOR_UserFree", "HMONITOR_UserFree64", "HMONITOR_UserMarshal", "HMONITOR_UserMarshal64",
    "HMONITOR_UserSize", "HMONITOR_UserSize64", "HMONITOR_UserUnmarshal", "HMONITOR_UserUnmarshal64", "HPALETTE_UserFree", "HPALETTE_UserFree64",
    "HPALETTE_UserMarshal", "HPALETTE_UserMarshal64", "HPALETTE_UserSize", "HPALETTE_UserSize64", "HPALETTE_UserUnmarshal",
    "HPALETTE_UserUnmarshal64", "HRGN_UserFree", "HRGN_UserFree64", "HRGN_UserMarshal", "HRGN_UserMarshal64", "HRGN_UserSize", "HRGN_UserSize64",
    "HRGN_UserUnmarshal", "HRGN_UserUnmarshal64", "HWND_UserFree", "HWND_UserFree64", "HWND_UserMarshal", "HWND_UserMarshal64", "HWND_UserSize",
    "HWND_UserSize64", "HWND_UserUnmarshal", "HWND_UserUnmarshal64",
};
static const char *const win_api_set_names_113[] = {
    "CreateFileMappingW", "FlushViewOfFile", "MapViewOfFile", "MapViewOfFileEx", "OpenFileMappingW", "ReadProcessMemory", "UnmapViewOfFile",
    "VirtualAlloc", "VirtualAllocEx", "VirtualFree", "VirtualFreeEx", "VirtualProtect", "VirtualProtectEx", "VirtualQuery", "VirtualQueryEx",
    "WriteProcessMemory",
};
static const char *const win_api_set_names_114[] = {
    "CreateFileMappingFromApp", "CreateFileMappingNumaW", "CreateFileMappingW", "CreateMemoryResourceNotification",
    "GetLargePageMinimum", "GetProcessWorkingSetSize", "GetProcessWorkingSetSizeEx", "GetSystemFileCacheSize", "GetWriteWatch",
    "MapViewOfFile", "MapViewOfFileFromApp", "PrefetchVirtualMemory", "QueryMemoryResourceNotification", "ResetWriteWatch",
    "SetProcessWorkingSetSize", "SetProcessWorkingSetSizeEx", "SetSystemFileCacheSize", "UnmapViewOfFile", "UnmapViewOfFileEx",
    "VirtualAlloc", "VirtualFree", "VirtualLock", "VirtualProtect", "VirtualQuery", "VirtualUnlock",
};
static const char *const win_api_set_names_115[] = {
    "AllocateUserPhysicalPages", "AllocateUserPhysicalPagesNuma", "DiscardVirtualMemory", "FreeUserPhysicalPages",
    "GetMemoryErrorHandlingCapabilities", "MapUserPhysicalPages", "OfferVirtualMemory", "ReclaimVirtualMemory", "RegisterBadMemoryNotification",
    "UnregisterBadMemoryNotification", "VirtualAllocExNuma",
};
static const char *const win_api_set_names_116[] = {
    "OpenFileMappingFromApp", "SetProcessValidCallTargets", "VirtualAllocFromApp", "VirtualProtectFromApp",
};
static const char *const win_api_set_names_117[] = {
    "QueryVirtualMemoryInformation",
};
static const char *const win_api_set_names_118[] = {
    "MapViewOfFileNuma2", "UnmapViewOfFile2", "VirtualUnlockEx",
};
static const char *const win_api_set_names_119[] = {
    "MapViewOfFile3", "MapViewOfFile3FromApp", "VirtualAlloc2", "VirtualAlloc2FromApp",
};
static const char *const win_api_set_names_120[] = {
    "CreateFileMapping2", "SetProcessValidCallTargetsForMappedView",
};
static const char *const win_api_set_names_121[] = {
    "AllocateUserPhysicalPages2", "OpenDedicatedMemoryPartition", "QueryPartitionInformation",
};
static const char *const win_api_set_names_122[] = {
    "GetMemoryNumaClosestInitiatorNode", "GetMemoryNumaPerformanceInformation",
};
static const char *const win_api_set_names_123[] = {
    "GetNamedPipeClientComputerNameA", "GetNamedPipeHandleStateA", "WaitNamedPipeA",
};
static const char *const win_api_set_names_124[] = {
    "CallNamedPipeA",
};
static const char *const win_api_set_names_125[] = {
    "ConnectNamedPipe", "CreateNamedPipeW", "CreatePipe", "DisconnectNamedPipe", "GetNamedPipeClientComputerNameW", "ImpersonateNamedPipeClient",
    "PeekNamedPipe", "SetNamedPipeHandleState", "TransactNamedPipe", "WaitNamedPipeW",
};
static const char *const win_api_set_names_126[] = {
    "GetNamedPipeHandleStateW", "GetNamedPipeInfo",
};
static const char *const win_api_set_names_127[] = {
    "CallNamedPipeW",
};
static const char *const win_api_set_names_128[] = {
    "CreateBoundaryDescriptorA", "CreatePrivateNamespaceA", "OpenPrivateNamespaceA",
};
static const char *const win_api_set_names_129[] = {
    "AddSIDToBoundaryDescriptor", "ClosePrivateNamespace", "CreateBoundaryDescriptorW", "CreatePrivateNamespaceW", "DeleteBoundaryDescriptor",
    "OpenPrivateNamespaceW",
};
static const char *const win_api_set_names_130[] = {
    "GetStringScripts", "IdnToNameprepUnicode", "IsNormalizedString", "NormalizeString", "VerifyScripts",
};
static const char *const win_api_set_names_131[] = {
    "PathAllocCanonicalize", "PathAllocCombine", "PathCchAddBackslash", "PathCchAddBackslashEx", "PathCchAddExtension", "PathCchAppend",
    "PathCchAppendEx", "PathCchCanonicalize", "PathCchCanonicalizeEx", "PathCchCombine", "PathCchCombineEx", "PathCchFindExtension", "PathCchIsRoot",
    "PathCchRemoveBackslash", "PathCchRemoveBackslashEx", "PathCchRemoveExtension", "PathCchRemoveFileSpec", "PathCchRenameExtension",
    "PathCchSkipRoot", "PathCchStripPrefix", "PathCchStripToRoot", "PathIsUNCEx",
};
static const char *const win_api_set_names_132[] = {
    "PerfCreateInstance", "PerfDecrementULongCounterValue", "PerfDecrementULongLongCounterValue", "PerfDeleteInstance",
    "PerfIncrementULongCounterValue", "PerfIncrementULongLongCounterValue", "PerfQueryInstance", "PerfSetCounterRefValue", "PerfSetCounterSetInfo",
    "PerfSetULongCounterValue", "PerfSetULongLongCounterValue", "PerfStartProvider", "PerfStartProviderEx", "PerfStopProvider",
};
static const char *const win_api_set_names_133[] = {
    "GetPrivateProfileIntA", "GetPrivateProfileIntW", "GetPrivateProfileSectionW", "GetPrivateProfileStringA", "GetPrivateProfileStringW",
    "GetProfileIntA", "GetProfileIntW", "GetProfileSectionA", "GetProfileSectionW", "GetProfileStringA", "GetProfileStringW",
    "WritePrivateProfileSectionA", "WritePrivateProfileStringA", "WritePrivateProfileStringW",
};
static const char *const win_api_set_names_134[] = {
    "GetPrivateProfileSectionA", "WritePrivateProfileSectionW",
};
static const char *const win_api_set_names_135[] = {
    "SetEnvironmentStringsA",
};
static const char *const win_api_set_names_136[] = {
    "ExpandEnvironmentStringsA", "ExpandEnvironmentStringsW", "FreeEnvironmentStringsA", "FreeEnvironmentStringsW", "GetCommandLineA",
    "GetCommandLineW", "GetCurrentDirectoryA", "GetCurrentDirectoryW", "GetEnvironmentStrings", "GetEnvironmentStringsW", "GetEnvironmentVariableA",
    "GetEnvironmentVariableW", "GetStdHandle", "SearchPathW", "SetCurrentDirectoryA", "SetCurrentDirectoryW", "SetEnvironmentStringsW",
    "SetEnvironmentVariableA", "SetEnvironmentVariableW", "SetStdHandle", "SetStdHandleEx",
};
static const char *const win_api_set_names_137[] = {
    "GetEnvironmentVariableW", "NeedCurrentDirectoryForExePathA", "NeedCurrentDirectoryForExePathW", "SearchPathA",
};
static const char *const win_api_set_names_138[] = {
    "PssCaptureSnapshot", "PssDuplicateSnapshot", "PssFreeSnapshot", "PssQuerySnapshot", "PssWalkMarkerCreate", "PssWalkMarkerFree",
    "PssWalkMarkerGetPosition", "PssWalkMarkerSeekToBeginning", "PssWalkMarkerSetPosition", "PssWalkSnapshot",
};
static const char *const win_api_set_names_139[] = {
    "CreateProcessA", "CreateProcessAsUserW", "CreateProcessW", "CreateRemoteThread", "CreateRemoteThreadEx", "CreateThread",
    "DeleteProcThreadAttributeList", "ExitProcess", "ExitThread", "FlushProcessWriteBuffers", "GetCurrentProcess", "GetCurrentProcessId",
    "GetCurrentThread", "GetCurrentThreadId", "GetExitCodeProcess", "GetExitCodeThread", "GetPriorityClass", "GetProcessId", "GetProcessIdOfThread",
    "GetProcessTimes", "GetProcessVersion", "GetStartupInfoW", "GetThreadId", "GetThreadPriority", "GetThreadPriorityBoost",
    "InitializeProcThreadAttributeList", "OpenProcessToken", "OpenThread", "OpenThreadToken", "ProcessIdToSessionId",
    "QueryProcessAffinityUpdateMode", "QueueUserAPC", "ResumeThread", "SetPriorityClass", "SetProcessAffinityUpdateMode",
    "SetProcessShutdownParameters", "SetThreadPriority", "SetThreadPriorityBoost", "SetThreadStackGuarantee", "SetThreadToken", "SuspendThread",
    "SwitchToThread", "TerminateProcess", "TerminateThread", "TlsAlloc", "TlsFree", "TlsGetValue", "TlsSetValue", "UpdateProcThreadAttribute",
};
static const char *const win_api_set_names_140[] = {
    "FlushInstructionCache", "GetCurrentProcess", "GetCurrentProcessId", "GetCurrentProcessorNumber", "GetCurrentProcessorNumberEx",
    "GetCurrentThreadId", "GetCurrentThreadStackLimits", "GetProcessHandleCount", "GetProcessMitigationPolicy", "GetThreadContext",
    "GetThreadIdealProcessorEx", "GetThreadTimes", "IsProcessorFeaturePresent", "OpenProcess", "SetProcessMitigationPolicy",
    "SetThreadContext", "SetThreadIdealProcessorEx", "SwitchToThread", "TerminateProcess", "TlsAlloc", "TlsFree", "TlsGetValue",
    "TlsSetValue",
};
static const char *const win_api_set_names_141[] = {
    "GetProcessPriorityBoost", "GetSystemTimes", "GetThreadIOPendingFlag", "GetThreadInformation", "IsProcessCritical", "QueryProtectedPolicy",
    "SetProcessPriorityBoost", "SetProtectedPolicy", "SetThreadInformation",
};
static const char *const win_api_set_names_142[] = {
    "CreateProcessAsUserA", "GetProcessDefaultCpuSets", "GetProcessInformation", "GetProcessShutdownParameters", "GetSystemCpuSetInformation",
    "GetThreadDescription", "GetThreadSelectedCpuSets", "SetProcessDefaultCpuSets", "SetProcessInformation", "SetThreadDescription",
    "SetThreadIdealProcessor", "SetThreadSelectedCpuSets",
};
static const char *const win_api_set_names_143[] = {
    "SetProcessDynamicEHContinuationTargets",
};
static const char *const win_api_set_names_144[] = {
    "QueueUserAPC2",
};
static const char *const win_api_set_names_145[] = {
    "GetProcessDefaultCpuSetMasks", "GetThreadSelectedCpuSetMasks", "SetProcessDefaultCpuSetMasks", "SetProcessDynamicEnforcedCetCompatibleRanges",
    "SetThreadSelectedCpuSetMasks",
};
static const char *const win_api_set_names_146[] = {
    "GetMachineTypeAttributes",
};
static const char *const win_api_set_names_147[] = {
    "TlsGetValue2",
};
static const char *const win_api_set_names_148[] = {
    "GetProcessGroupAffinity", "GetThreadGroupAffinity", "SetThreadGroupAffinity",
};
static const char *const win_api_set_names_149[] = {
    "GetActiveProcessorCount", "GetProcessAffinityMask", "GetProcessIoCounters", "SetProcessAffinityMask", "SetThreadAffinityMask",
};
static const char *const win_api_set_names_150[] = {
    "GetActiveProcessorGroupCount",
};
static const char *const win_api_set_names_151[] = {
    "QueryPerformanceCounter", "QueryPerformanceFrequency",
};
static const char *const win_api_set_names_152[] = {
    "K32EnumPageFilesA", "K32GetDeviceDriverBaseNameA", "K32GetDeviceDriverFileNameA", "K32GetMappedFileNameA", "K32GetModuleBaseNameA",
    "K32GetModuleFileNameExA", "K32GetProcessImageFileNameA", "QueryFullProcessImageNameA",
};
static const char *const win_api_set_names_153[] = {
    "K32EmptyWorkingSet", "K32EnumDeviceDrivers", "K32EnumPageFilesW", "K32EnumProcessModules", "K32EnumProcessModulesEx", "K32EnumProcesses",
    "K32GetDeviceDriverBaseNameW", "K32GetDeviceDriverFileNameW", "K32GetMappedFileNameW", "K32GetModuleBaseNameW", "K32GetModuleFileNameExW",
    "K32GetModuleInformation", "K32GetPerformanceInfo", "K32GetProcessImageFileNameW", "K32GetProcessMemoryInfo", "K32GetWsChanges",
    "K32GetWsChangesEx", "K32InitializeProcessForWsWatch", "K32QueryWorkingSet", "K32QueryWorkingSetEx", "QueryFullProcessImageNameW",
};
static const char *const win_api_set_names_154[] = {
    "RegisterAppStateChangeNotification", "UnregisterAppStateChangeNotification",
};
static const char *const win_api_set_names_155[] = {
    "RegisterAppConstrainedChangeNotification", "UnregisterAppConstrainedChangeNotification",
};
static const char *const win_api_set_names_156[] = {
    "QuirkGetData", "QuirkGetData2", "QuirkIsEnabled", "QuirkIsEnabled2", "QuirkIsEnabled3", "QuirkIsEnabledForPackage", "QuirkIsEnabledForPackage2",
    "QuirkIsEnabledForProcess",
};
static const char *const win_api_set_names_157[] = {
    "QuirkIsEnabledForPackage3", "QuirkIsEnabledForPackage4",
};
static const char *const win_api_set_names_158[] = {
    "QueryIdleProcessorCycleTime", "QueryIdleProcessorCycleTimeEx", "QueryProcessCycleTime", "QueryThreadCycleTime", "QueryUnbiasedInterruptTime",
};
static const char *const win_api_set_names_159[] = {
    "QueryInterruptTime", "QueryInterruptTimePrecise", "QueryUnbiasedInterruptTimePrecise",
};
static const char *const win_api_set_names_160[] = {
    "ConvertAuxiliaryCounterToPerformanceCounter", "ConvertPerformanceCounterToAuxiliaryCounter", "QueryAuxiliaryCounterFrequency",
};
static const char *const win_api_set_names_161[] = {
    "RegCloseKey", "RegCopyTreeW", "RegCreateKeyExA", "RegCreateKeyExW", "RegDeleteKeyExA", "RegDeleteKeyExW", "RegDeleteTreeA", "RegDeleteTreeW",
    "RegDeleteValueA", "RegDeleteValueW", "RegDisablePredefinedCacheEx", "RegEnumKeyExA", "RegEnumKeyExW", "RegEnumValueA", "RegEnumValueW",
    "RegFlushKey", "RegGetKeySecurity", "RegGetValueA", "RegGetValueW", "RegLoadAppKeyA", "RegLoadAppKeyW", "RegLoadKeyA", "RegLoadKeyW",
    "RegLoadMUIStringA", "RegLoadMUIStringW", "RegNotifyChangeKeyValue", "RegOpenCurrentUser", "RegOpenKeyExA", "RegOpenKeyExW",
    "RegOpenUserClassesRoot", "RegQueryInfoKeyA", "RegQueryInfoKeyW", "RegQueryValueExA", "RegQueryValueExW", "RegRestoreKeyA", "RegRestoreKeyW",
    "RegSaveKeyExA", "RegSaveKeyExW", "RegSetKeySecurity", "RegSetValueExA", "RegSetValueExW", "RegUnLoadKeyA", "RegUnLoadKeyW",
};
static const char *const win_api_set_names_162[] = {
    "RegDeleteKeyValueA", "RegDeleteKeyValueW", "RegSetKeyValueA", "RegSetKeyValueW",
};
static const char *const win_api_set_names_163[] = {
    "RegQueryMultipleValuesA", "RegQueryMultipleValuesW",
};
static const char *const win_api_set_names_164[] = {
    "RegConnectRegistryA", "RegConnectRegistryW", "RegCopyTreeA", "RegCreateKeyA", "RegCreateKeyTransactedA", "RegCreateKeyTransactedW",
    "RegCreateKeyW", "RegDeleteKeyA", "RegDeleteKeyTransactedA", "RegDeleteKeyTransactedW", "RegDeleteKeyValueA", "RegDeleteKeyValueW",
    "RegDeleteKeyW", "RegDisablePredefinedCache", "RegEnumKeyA", "RegEnumKeyW", "RegOpenKeyA", "RegOpenKeyTransactedA", "RegOpenKeyTransactedW",
    "RegOpenKeyW", "RegOverridePredefKey", "RegQueryMultipleValuesA", "RegQueryMultipleValuesW", "RegQueryValueA", "RegQueryValueW", "RegReplaceKeyA",
    "RegReplaceKeyW", "RegSaveKeyA", "RegSaveKeyW", "RegSetKeyValueA", "RegSetKeyValueW", "RegSetValueA", "RegSetValueW",
};
static const char *const win_api_set_names_165[] = {
    "RtlAddFunctionTable", "RtlCaptureContext", "RtlCaptureStackBackTrace", "RtlCompareMemory", "RtlDeleteFunctionTable",
    "RtlInstallFunctionTableCallback", "RtlIsEcCode", "RtlLookupFunctionEntry", "RtlPcToFileHeader", "RtlRaiseException", "RtlRestoreContext",
    "RtlUnwind", "RtlUnwindEx", "RtlVirtualUnwind",
};
static const char *const win_api_set_names_166[] = {
    "RtlAddGrowableFunctionTable", "RtlCaptureContext", "RtlCompareMemory", "RtlDeleteGrowableFunctionTable", "RtlGrowFunctionTable",
    "RtlLookupFunctionEntry", "RtlPcToFileHeader", "RtlRaiseException", "RtlUnwindEx", "RtlVirtualUnwind",
};
static const char *const win_api_set_names_167[] = {
    "RtlCaptureContext2",
};
static const char *const win_api_set_names_168[] = {
    "RtlRestoreContext", "RtlVirtualUnwind2",
};
static const char *const win_api_set_names_169[] = {
    "IsCharBlankW", "IsCharCntrlW", "IsCharDigitW", "IsCharPunctW", "IsCharSpaceA", "IsCharSpaceW", "IsCharXDigitW", "PathAddBackslashA",
    "PathAddBackslashW", "PathAddExtensionA", "PathAddExtensionW", "PathAppendA", "PathAppendW", "PathCanonicalizeA", "PathCanonicalizeW",
    "PathCombineA", "PathCombineW", "PathCommonPrefixA", "PathCommonPrefixW", "PathFileExistsA", "PathFileExistsW", "PathFindExtensionA",
    "PathFindExtensionW", "PathFindFileNameA", "PathFindFileNameW", "PathFindNextComponentA", "PathFindNextComponentW", "PathGetArgsA",
    "PathGetArgsW", "PathGetCharTypeA", "PathGetCharTypeW", "PathGetDriveNumberA", "PathGetDriveNumberW", "PathIsFileSpecA", "PathIsFileSpecW",
    "PathIsLFNFileSpecA", "PathIsLFNFileSpecW", "PathIsPrefixA", "PathIsPrefixW", "PathIsRelativeA", "PathIsRelativeW", "PathIsRootA", "PathIsRootW",
    "PathIsSameRootA", "PathIsSameRootW", "PathIsUNCA", "PathIsUNCServerA", "PathIsUNCServerShareA", "PathIsUNCServerShareW", "PathIsUNCServerW",
    "PathIsUNCW", "PathIsValidCharA", "PathIsValidCharW", "PathMatchSpecA", "PathMatchSpecExA", "PathMatchSpecExW", "PathMatchSpecW",
    "PathParseIconLocationA", "PathParseIconLocationW", "PathQuoteSpacesA", "PathQuoteSpacesW", "PathRelativePathToA", "PathRelativePathToW",
    "PathRemoveBackslashA", "PathRemoveBackslashW", "PathRemoveBlanksA", "PathRemoveBlanksW", "PathRemoveExtensionA", "PathRemoveExtensionW",
    "PathRemoveFileSpecA", "PathRemoveFileSpecW", "PathRenameExtensionA", "PathRenameExtensionW", "PathSearchAndQualifyA", "PathSearchAndQualifyW",
    "PathSkipRootA", "PathSkipRootW", "PathStripPathA", "PathStripPathW", "PathStripToRootA", "PathStripToRootW", "PathUnExpandEnvStringsA",
    "PathUnExpandEnvStringsW", "PathUnquoteSpacesA", "PathUnquoteSpacesW", "SHExpandEnvironmentStringsA", "SHExpandEnvironmentStringsW",
    "SHTruncateString",
};
static const char *const win_api_set_names_170[] = {
    "QISearch", "SHLoadIndirectString", "StrCSpnA", "StrCSpnIA", "StrCSpnIW", "StrCSpnW", "StrCatBuffA", "StrCatBuffW", "StrCatChainW", "StrChrA",
    "StrChrIA", "StrChrIW", "StrChrNIW", "StrChrNW", "StrChrW", "StrCmpCA", "StrCmpCW", "StrCmpICA", "StrCmpICW", "StrCmpIW", "StrCmpLogicalW",
    "StrCmpNA", "StrCmpNCA", "StrCmpNCW", "StrCmpNIA", "StrCmpNICA", "StrCmpNICW", "StrCmpNIW", "StrCmpNW", "StrCmpW", "StrCpyNW", "StrCpyNXA",
    "StrCpyNXW", "StrDupA", "StrDupW", "StrIsIntlEqualA", "StrIsIntlEqualW", "StrPBrkA", "StrPBrkW", "StrRChrA", "StrRChrIA", "StrRChrIW", "StrRChrW",
    "StrRStrIA", "StrRStrIW", "StrSpnA", "StrSpnW", "StrStrA", "StrStrIA", "StrStrIW", "StrStrNIW", "StrStrNW", "StrStrW", "StrToInt64ExA",
    "StrToInt64ExW", "StrToIntA", "StrToIntExA", "StrToIntExW", "StrToIntW", "StrTrimA", "StrTrimW",
};
static const char *const win_api_set_names_171[] = {
    "AbortSystemShutdownA", "InitiateShutdownA", "InitiateSystemShutdownA", "InitiateSystemShutdownExA",
};
static const char *const win_api_set_names_172[] = {
    "AbortSystemShutdownW", "InitiateSystemShutdownExW", "InitiateSystemShutdownW",
};
static const char *const win_api_set_names_173[] = {
    "InitiateShutdownW",
};
static const char *const win_api_set_names_174[] = {
    "CreateActCtxA", "FindActCtxSectionStringA",
};
static const char *const win_api_set_names_175[] = {
    "ActivateActCtx", "AddRefActCtx", "CreateActCtxW", "DeactivateActCtx", "FindActCtxSectionGuid", "FindActCtxSectionStringW", "GetCurrentActCtx",
    "QueryActCtxSettingsW", "QueryActCtxW", "ReleaseActCtx", "ZombifyActCtx",
};
static const char *const win_api_set_names_176[] = {
    "SLQueryLicenseValueFromApp", "SLQueryLicenseValueFromApp2",
};
static const char *const win_api_set_names_177[] = {
    "GetRegistryValueWithFallbackW",
};
static const char *const win_api_set_names_178[] = {
    "CompareStringEx", "CompareStringOrdinal", "CompareStringW", "FoldStringW", "GetStringTypeExW", "GetStringTypeW", "MultiByteToWideChar",
    "WideCharToMultiByte",
};
static const char *const win_api_set_names_179[] = {
    "CharLowerBuffW", "CharLowerW", "CharNextW", "CharPrevW", "CharUpperBuffW", "CharUpperW", "IsCharAlphaNumericW", "IsCharAlphaW", "IsCharLowerW",
    "IsCharUpperW",
};
static const char *const win_api_set_names_180[] = {
    "SHLoadIndirectString",
};
static const char *const win_api_set_names_181[] = {
    "lstrcatW", "lstrcmpA", "lstrcmpW", "lstrcmpiA", "lstrcmpiW", "lstrcpyW", "lstrcpynA", "lstrcpynW", "lstrlenA", "lstrlenW",
};
static const char *const win_api_set_names_182[] = {
    "lstrcatA", "lstrcpyA",
};
static const char *const win_api_set_names_183[] = {
    "CharLowerA", "CharLowerBuffA", "CharNextA", "CharNextExA", "CharPrevA", "CharPrevExA", "CharUpperA", "CharUpperBuffA", "IsCharAlphaA",
    "IsCharAlphaNumericA", "IsCharLowerA", "IsCharUpperA",
};
static const char *const win_api_set_names_184[] = {
    "LoadStringA", "LoadStringW",
};
static const char *const win_api_set_names_185[] = {
    "CreateSemaphoreA", "CreateSemaphoreExA", "CreateWaitableTimerA", "CreateWaitableTimerExA", "OpenMutexA", "OpenSemaphoreA", "OpenWaitableTimerA",
};
static const char *const win_api_set_names_186[] = {
    "AcquireSRWLockExclusive", "AcquireSRWLockShared", "CancelWaitableTimer", "CreateEventA", "CreateEventExA", "CreateEventExW",
    "CreateEventW", "CreateMutexA", "CreateMutexExA", "CreateMutexExW", "CreateMutexW", "CreateSemaphoreExW", "CreateWaitableTimerExW",
    "DeleteCriticalSection", "EnterCriticalSection", "InitializeCriticalSection", "InitializeCriticalSectionAndSpinCount",
    "InitializeCriticalSectionEx", "InitializeSRWLock", "LeaveCriticalSection", "OpenEventA", "OpenEventW", "OpenMutexW", "OpenProcess",
    "OpenSemaphoreW", "OpenWaitableTimerW", "ReleaseMutex", "ReleaseSRWLockExclusive", "ReleaseSRWLockShared", "ReleaseSemaphore",
    "ResetEvent", "SetCriticalSectionSpinCount", "SetEvent", "SetWaitableTimer", "SetWaitableTimerEx", "SleepEx",
    "TryAcquireSRWLockExclusive", "TryAcquireSRWLockShared", "TryEnterCriticalSection", "WaitForMultipleObjectsEx",
    "WaitForSingleObject", "WaitForSingleObjectEx",
};
static const char *const win_api_set_names_187[] = {
    "CreateEventW", "CreateMutexW", "DeleteCriticalSection", "DeleteSynchronizationBarrier", "EnterCriticalSection",
    "EnterSynchronizationBarrier", "InitOnceBeginInitialize", "InitOnceComplete", "InitOnceExecuteOnce", "InitOnceInitialize",
    "InitializeConditionVariable", "InitializeCriticalSection", "InitializeCriticalSectionAndSpinCount",
    "InitializeSynchronizationBarrier", "LeaveCriticalSection", "ReleaseMutex", "ReleaseSemaphore", "ResetEvent", "SetEvent",
    "SignalObjectAndWait", "Sleep", "SleepConditionVariableCS", "SleepConditionVariableSRW", "SleepEx", "WaitForSingleObjectEx",
    "WaitOnAddress", "WakeAllConditionVariable", "WakeByAddressAll", "WakeByAddressSingle", "WakeConditionVariable",
};
static const char *const win_api_set_names_188[] = {
    "CreateSemaphoreW", "CreateWaitableTimerW", "WaitForMultipleObjects",
};
static const char *const win_api_set_names_189[] = {
    "GetComputerNameExA", "GetComputerNameExW", "GetLocalTime", "GetLogicalProcessorInformation", "GetLogicalProcessorInformationEx",
    "GetSystemDirectoryA", "GetSystemDirectoryW", "GetSystemInfo", "GetSystemTime", "GetSystemTimeAdjustment",
    "GetSystemTimeAsFileTime", "GetSystemWindowsDirectoryA", "GetSystemWindowsDirectoryW", "GetTickCount", "GetTickCount64",
    "GetTimeZoneInformation", "GetVersion", "GetVersionExA", "GetVersionExW", "GetWindowsDirectoryA", "GetWindowsDirectoryW",
    "GlobalMemoryStatusEx", "SetLocalTime", "SystemTimeToFileTime", "SystemTimeToTzSpecificLocalTime",
};
static const char *const win_api_set_names_190[] = {
    "EnumSystemFirmwareTables", "GetNativeSystemInfo", "GetOsSafeBootMode", "GetProductInfo", "GetSystemFirmwareTable", "GetSystemInfo",
    "GetSystemTimeAsFileTime", "GetSystemTimePreciseAsFileTime", "SetComputerNameExW", "SetSystemTime", "VerSetConditionMask",
};
static const char *const win_api_set_names_191[] = {
    "DnsHostnameToComputerNameExW", "GetPhysicallyInstalledSystemMemory", "InstallELAMCertificateInfo", "SetComputerNameEx2W",
    "SetSystemTimeAdjustment",
};
static const char *const win_api_set_names_192[] = {
    "GetProcessorSystemCycleTime",
};
static const char *const win_api_set_names_193[] = {
    "GetIntegratedDisplaySize", "GetOsManufacturingMode", "SetComputerNameA", "SetComputerNameExA", "SetComputerNameW",
};
static const char *const win_api_set_names_194[] = {
    "GetSystemTimeAdjustmentPrecise", "SetSystemTimeAdjustmentPrecise",
};
static const char *const win_api_set_names_195[] = {
    "GetSystemLeapSecondInformation",
};
static const char *const win_api_set_names_196[] = {
    "IsUserCetAvailableInEnvironment",
};
static const char *const win_api_set_names_197[] = {
    "GetDeveloperDriveEnablementState",
};
static const char *const win_api_set_names_198[] = {
    "GetRuntimeAttestationReport",
};
static const char *const win_api_set_names_199[] = {
    "GetUserNameA", "GetUserNameW",
};
static const char *const win_api_set_names_200[] = {
    "GetNumaHighestNodeNumber", "GetNumaNodeProcessorMaskEx",
};
static const char *const win_api_set_names_201[] = {
    "GetNumaProximityNodeEx",
};
static const char *const win_api_set_names_202[] = {
    "GetNumaNodeProcessorMask2",
};
static const char *const win_api_set_names_203[] = {
    "CallbackMayRunLong", "CancelThreadpoolIo", "CloseThreadpool", "CloseThreadpoolCleanupGroup", "CloseThreadpoolCleanupGroupMembers",
    "CloseThreadpoolIo", "CloseThreadpoolTimer", "CloseThreadpoolWait", "CloseThreadpoolWork", "CreateThreadpool", "CreateThreadpoolCleanupGroup",
    "CreateThreadpoolIo", "CreateThreadpoolTimer", "CreateThreadpoolWait", "CreateThreadpoolWork", "DisassociateCurrentThreadFromCallback",
    "FreeLibraryWhenCallbackReturns", "IsThreadpoolTimerSet", "LeaveCriticalSectionWhenCallbackReturns", "QueryThreadpoolStackInformation",
    "ReleaseMutexWhenCallbackReturns", "ReleaseSemaphoreWhenCallbackReturns", "SetEventWhenCallbackReturns", "SetThreadpoolStackInformation",
    "SetThreadpoolThreadMaximum", "SetThreadpoolThreadMinimum", "SetThreadpoolTimer", "SetThreadpoolTimerEx", "SetThreadpoolWait",
    "SetThreadpoolWaitEx", "StartThreadpoolIo", "SubmitThreadpoolWork", "TrySubmitThreadpoolCallback", "WaitForThreadpoolIoCallbacks",
    "WaitForThreadpoolTimerCallbacks", "WaitForThreadpoolWaitCallbacks", "WaitForThreadpoolWorkCallbacks",
};
static const char *const win_api_set_names_204[] = {
    "ChangeTimerQueueTimer", "CreateTimerQueue", "CreateTimerQueueTimer", "DeleteTimerQueue", "DeleteTimerQueueEx", "DeleteTimerQueueTimer",
    "QueueUserWorkItem", "UnregisterWaitEx",
};
static const char *const win_api_set_names_205[] = {
    "RegisterWaitForSingleObjectEx",
};
static const char *const win_api_set_names_206[] = {
    "EnumDynamicTimeZoneInformation", "FileTimeToSystemTime", "GetDynamicTimeZoneInformation", "GetDynamicTimeZoneInformationEffectiveYears",
    "GetTimeZoneInformation", "GetTimeZoneInformationForYear", "SetDynamicTimeZoneInformation", "SetTimeZoneInformation", "SystemTimeToFileTime",
    "SystemTimeToTzSpecificLocalTime", "SystemTimeToTzSpecificLocalTimeEx", "TzSpecificLocalTimeToSystemTime", "TzSpecificLocalTimeToSystemTimeEx",
};
static const char *const win_api_set_names_207[] = {
    "LocalFileTimeToLocalSystemTime", "LocalSystemTimeToLocalFileTime",
};
static const char *const win_api_set_names_208[] = {
    "CreateToolhelp32Snapshot", "Module32FirstW", "Module32NextW", "Process32FirstW", "Process32NextW", "Thread32First", "Thread32Next",
};
static const char *const win_api_set_names_209[] = {
    "Heap32First", "Heap32ListFirst", "Heap32ListNext", "Heap32Next",
};
static const char *const win_api_set_names_210[] = {
    "GetAcceptLanguagesA", "GetAcceptLanguagesW", "HashData", "IsInternetESCEnabled", "ParseURLA", "ParseURLW", "PathCreateFromUrlA",
    "PathCreateFromUrlAlloc", "PathCreateFromUrlW", "PathIsURLA", "PathIsURLW", "UrlApplySchemeA", "UrlApplySchemeW", "UrlCanonicalizeA",
    "UrlCanonicalizeW", "UrlCombineA", "UrlCombineW", "UrlCompareA", "UrlCompareW", "UrlCreateFromPathA", "UrlCreateFromPathW", "UrlEscapeA",
    "UrlEscapeW", "UrlFixupW", "UrlGetLocationA", "UrlGetLocationW", "UrlGetPartA", "UrlGetPartW", "UrlHashA", "UrlHashW", "UrlIsA",
    "UrlIsNoHistoryA", "UrlIsNoHistoryW", "UrlIsOpaqueA", "UrlIsOpaqueW", "UrlIsW", "UrlUnescapeA", "UrlUnescapeW",
};
static const char *const win_api_set_names_211[] = {
    "Beep", "DecodePointer", "DecodeSystemPointer", "EncodePointer", "EncodeSystemPointer",
};
static const char *const win_api_set_names_212[] = {
    "DecodeRemotePointer", "EncodeRemotePointer",
};
static const char *const win_api_set_names_213[] = {
    "GetFileVersionInfoExW", "GetFileVersionInfoSizeExW", "VerFindFileW", "VerQueryValueW",
};
static const char *const win_api_set_names_214[] = {
    "GetFileVersionInfoSizeW", "GetFileVersionInfoW",
};
static const char *const win_api_set_names_215[] = {
    "GetFileVersionInfoExA", "GetFileVersionInfoSizeExA", "VerFindFileA", "VerQueryValueA",
};
static const char *const win_api_set_names_216[] = {
    "GetFileVersionInfoA", "GetFileVersionInfoSizeA",
};
static const char *const win_api_set_names_217[] = {
    "CeipIsOptedIn",
};
static const char *const win_api_set_names_218[] = {
    "GetApplicationRecoveryCallback", "GetApplicationRestartSettings", "WerGetFlags", "WerRegisterFile", "WerRegisterMemoryBlock",
    "WerRegisterRuntimeExceptionModule", "WerSetFlags", "WerUnregisterFile", "WerUnregisterMemoryBlock", "WerUnregisterRuntimeExceptionModule",
    "WerpNotifyLoadStringResource", "WerpNotifyUseStringResource",
};
static const char *const win_api_set_names_219[] = {
    "WerRegisterAdditionalProcess", "WerRegisterCustomMetadata", "WerRegisterExcludedMemoryBlock", "WerUnregisterAdditionalProcess",
    "WerUnregisterCustomMetadata", "WerUnregisterExcludedMemoryBlock",
};
static const char *const win_api_set_names_220[] = {
    "WerRegisterAppLocalDump", "WerUnregisterAppLocalDump",
};
static const char *const win_api_set_names_221[] = {
    "RegisterApplicationRestart", "UnregisterApplicationRestart", "WerSetMaxProcessHoldMilliseconds",
};
static const char *const win_api_set_names_222[] = {
    "GetRestrictedErrorInfo", "RoCaptureErrorContext", "RoFailFastWithErrorContext", "RoGetErrorReportingFlags", "RoOriginateError",
    "RoOriginateErrorW", "RoResolveRestrictedErrorInfoReference", "RoSetErrorReportingFlags", "RoTransformError", "RoTransformErrorW",
    "SetRestrictedErrorInfo",
};
static const char *const win_api_set_names_223[] = {
    "IsErrorPropagationEnabled", "RoClearError", "RoGetMatchingRestrictedErrorInfo", "RoInspectCapturedStackBackTrace", "RoInspectThreadErrorInfo",
    "RoOriginateLanguageException", "RoReportFailedDelegate", "RoReportUnhandledError",
};
static const char *const win_api_set_names_224[] = {
    "RoActivateInstance", "RoGetActivationFactory", "RoGetApartmentIdentifier", "RoInitialize", "RoRegisterActivationFactories",
    "RoRegisterForApartmentShutdown", "RoRevokeActivationFactories", "RoUninitialize", "RoUnregisterForApartmentShutdown",
};
static const char *const win_api_set_names_225[] = {
    "RoGetActivatableClassRegistration", "RoGetServerActivatableClasses",
};
static const char *const win_api_set_names_226[] = {
    "RoGetBufferMarshaler",
};
static const char *const win_api_set_names_227[] = {
    "RoFreeParameterizedTypeExtra", "RoGetParameterizedTypeInstanceIID", "RoParameterizedTypeExtraGetTypeSignature",
};
static const char *const win_api_set_names_228[] = {
    "HSTRING_UserFree", "HSTRING_UserFree64", "HSTRING_UserMarshal", "HSTRING_UserMarshal64", "HSTRING_UserSize", "HSTRING_UserSize64",
    "HSTRING_UserUnmarshal", "HSTRING_UserUnmarshal64", "WindowsCompareStringOrdinal", "WindowsConcatString", "WindowsCreateString",
    "WindowsCreateStringReference", "WindowsDeleteString", "WindowsDeleteStringBuffer", "WindowsDuplicateString", "WindowsGetStringLen",
    "WindowsGetStringRawBuffer", "WindowsInspectString", "WindowsIsStringEmpty", "WindowsPreallocateStringBuffer", "WindowsPromoteStringBuffer",
    "WindowsReplaceString", "WindowsStringHasEmbeddedNull", "WindowsSubstring", "WindowsSubstringWithSpecifiedLength", "WindowsTrimStringEnd",
    "WindowsTrimStringStart",
};
static const char *const win_api_set_names_229[] = {
    "WindowsInspectString2",
};
static const char *const win_api_set_names_230[] = {
    "IsWow64Process", "Wow64DisableWow64FsRedirection", "Wow64EnableWow64FsRedirection", "Wow64RevertWow64FsRedirection",
};
static const char *const win_api_set_names_231[] = {
    "GetSystemWow64Directory2A", "GetSystemWow64Directory2W", "GetSystemWow64DirectoryA", "GetSystemWow64DirectoryW", "IsWow64Process2",
    "Wow64SetThreadDefaultGuestMachine",
};
static const char *const win_api_set_names_232[] = {
    "IsWow64GuestMachineSupported",
};
static const char *const win_api_set_names_233[] = {
    "Wow64GetThreadContext", "Wow64SetThreadContext", "Wow64SuspendThread",
};
static const char *const win_api_set_names_234[] = {
    "RtlCopyExtendedContext", "RtlGetEnabledExtendedFeatures", "RtlGetExtendedContextLength", "RtlGetExtendedFeaturesMask",
    "RtlInitializeExtendedContext", "RtlLocateExtendedFeature", "RtlLocateLegacyContext", "RtlSetExtendedFeaturesMask",
};
static const char *const win_api_set_names_235[] = {
    "RtlCopyContext",
};
static const char *const win_api_set_names_236[] = {
    "RtlLocateExtendedFeature2",
};
static const char *const win_api_set_names_237[] = {
    "RtlGetExtendedContextLength2", "RtlInitializeExtendedContext2",
};
static const char *const win_api_set_names_238[] = {
    "CopyContext", "GetEnabledXStateFeatures", "GetXStateFeaturesMask", "InitializeContext", "LocateXStateFeature", "SetXStateFeaturesMask",
};
static const char *const win_api_set_names_239[] = {
    "InitializeContext2",
};
static const char *const win_api_set_names_240[] = {
    "EnableProcessOptionalXStateFeatures", "GetThreadEnabledXStateFeatures",
};
static const char *const win_api_set_names_241[] = {
    "__conio_common_vcprintf", "__conio_common_vcprintf_p", "__conio_common_vcprintf_s", "__conio_common_vcscanf", "__conio_common_vcwprintf",
    "__conio_common_vcwprintf_p", "__conio_common_vcwprintf_s", "__conio_common_vcwscanf", "_cgets", "_cgets_s", "_cgetws", "_cgetws_s", "_cputs",
    "_cputws", "_getch", "_getch_nolock", "_getche", "_getche_nolock", "_getwch", "_getwch_nolock", "_getwche", "_getwche_nolock", "_putch",
    "_putch_nolock", "_putwch", "_putwch_nolock", "_ungetch", "_ungetch_nolock", "_ungetwch", "_ungetwch_nolock",
};
static const char *const win_api_set_names_242[] = {
    "__toascii", "_atodbl", "_atodbl_l", "_atof_l", "_atoflt", "_atoflt_l", "_atoi64", "_atoi64_l", "_atoi_l", "_atol_l", "_atoldbl", "_atoldbl_l",
    "_atoll_l", "_ecvt", "_ecvt_s", "_fcvt", "_fcvt_s", "_gcvt", "_gcvt_s", "_i64toa", "_i64toa_s", "_i64tow", "_i64tow_s", "_itoa", "_itoa_s",
    "_itow", "_itow_s", "_ltoa", "_ltoa_s", "_ltow", "_ltow_s", "_strtod_l", "_strtof_l", "_strtoi64", "_strtoi64_l", "_strtoimax_l", "_strtol_l",
    "_strtold_l", "_strtoll_l", "_strtoui64", "_strtoui64_l", "_strtoul_l", "_strtoull_l", "_strtoumax_l", "_ui64toa", "_ui64toa_s", "_ui64tow",
    "_ui64tow_s", "_ultoa", "_ultoa_s", "_ultow", "_ultow_s", "_wcstod_l", "_wcstof_l", "_wcstoi64", "_wcstoi64_l", "_wcstoimax_l", "_wcstol_l",
    "_wcstold_l", "_wcstoll_l", "_wcstombs_l", "_wcstombs_s_l", "_wcstoui64", "_wcstoui64_l", "_wcstoul_l", "_wcstoull_l", "_wcstoumax_l",
    "_wctomb_l", "_wctomb_s_l", "_wtof", "_wtof_l", "_wtoi", "_wtoi64", "_wtoi64_l", "_wtoi_l", "_wtol", "_wtol_l", "_wtoll", "_wtoll_l", "atof",
    "atoi", "atol", "atoll", "btowc", "c16rtomb", "c32rtomb", "mbrtoc16", "mbrtoc32", "mbrtowc", "mbsrtowcs", "mbsrtowcs_s", "mbstowcs", "mbstowcs_s",
    "mbtowc", "strtod", "strtof", "strtoimax", "strtol", "strtold", "strtoll", "strtoul", "strtoull", "strtoumax", "wcrtomb", "wcrtomb_s",
    "wcsrtombs", "wcsrtombs_s", "wcstod", "wcstof", "wcstoimax", "wcstol", "wcstold", "wcstoll", "wcstombs", "wcstombs_s", "wcstoul", "wcstoull",
    "wcstoumax", "wctob", "wctomb", "wctomb_s", "wctrans",
};
static const char *const win_api_set_names_243[] = {
    "__p__environ", "__p__wenviron", "_dupenv_s", "_putenv", "_putenv_s", "_searchenv", "_searchenv_s", "_wdupenv_s", "_wgetcwd", "_wgetdcwd",
    "_wgetenv", "_wgetenv_s", "_wputenv", "_wputenv_s", "_wsearchenv", "_wsearchenv_s", "getenv", "getenv_s",
};
static const char *const win_api_set_names_244[] = {
    "_access", "_access_s", "_chdir", "_chdrive", "_chmod", "_findclose", "_findfirst32", "_findfirst32i64", "_findfirst64", "_findfirst64i32",
    "_findnext32", "_findnext32i64", "_findnext64", "_findnext64i32", "_fstat32", "_fstat32i64", "_fstat64", "_fstat64i32", "_fullpath",
    "_getdiskfree", "_getdrive", "_getdrives", "_lock_file", "_makepath", "_makepath_s", "_mkdir", "_rmdir", "_splitpath", "_splitpath_s", "_stat32",
    "_stat32i64", "_stat64", "_stat64i32", "_umask", "_umask_s", "_unlink", "_unlock_file", "_waccess", "_waccess_s", "_wchdir", "_wchmod",
    "_wfindfirst32", "_wfindfirst32i64", "_wfindfirst64", "_wfindfirst64i32", "_wfindnext32", "_wfindnext32i64", "_wfindnext64", "_wfindnext64i32",
    "_wfullpath", "_wmakepath", "_wmakepath_s", "_wmkdir", "_wremove", "_wrename", "_wrmdir", "_wsplitpath", "_wsplitpath_s", "_wstat32",
    "_wstat32i64", "_wstat64", "_wstat64i32", "_wunlink", "remove", "rename",
};
static const char *const win_api_set_names_245[] = {
    "_aligned_free", "_aligned_malloc", "_aligned_msize", "_aligned_offset_malloc", "_aligned_offset_realloc", "_aligned_offset_recalloc",
    "_aligned_realloc", "_aligned_recalloc", "_callnewh", "_calloc_base", "_expand", "_free_base", "_get_heap_handle", "_heapchk", "_heapmin",
    "_heapwalk", "_malloc_base", "_msize", "_query_new_handler", "_query_new_mode", "_realloc_base", "_recalloc", "_set_new_mode", "calloc", "free",
    "malloc", "realloc",
};
static const char *const win_api_set_names_246[] = {
    "___lc_codepage_func", "___lc_collate_cp_func", "___lc_locale_name_func", "___mb_cur_max_func", "___mb_cur_max_l_func",
    "__initialize_lconv_for_unsigned_char", "__pctype_func", "__pwctype_func", "_configthreadlocale", "_create_locale", "_free_locale",
    "_get_current_locale", "_getmbcp", "_lock_locales", "_setmbcp", "_unlock_locales", "_wcreate_locale", "_wsetlocale", "localeconv", "setlocale",
};
static const char *const win_api_set_names_247[] = {
    "_CIacos", "_CIasin", "_CIatan", "_CIatan2", "_CIcos", "_CIcosh", "_CIexp", "_CIfmod", "_CIlog", "_CIlog10", "_CIpow", "_CIsin", "_CIsinh",
    "_CIsqrt", "_CItan", "_CItanh", "_Cbuild", "_Cmulcc", "_Cmulcr", "_FCbuild", "_FCmulcc", "_FCmulcr", "_LCbuild", "_LCmulcc", "_LCmulcr",
    "__libm_sse2_acos", "__libm_sse2_acosf", "__libm_sse2_asin", "__libm_sse2_asinf", "__libm_sse2_atan", "__libm_sse2_atan2", "__libm_sse2_atanf",
    "__libm_sse2_cos", "__libm_sse2_cosf", "__libm_sse2_exp", "__libm_sse2_expf", "__libm_sse2_log", "__libm_sse2_log10", "__libm_sse2_log10f",
    "__libm_sse2_logf", "__libm_sse2_pow", "__libm_sse2_powf", "__libm_sse2_sin", "__libm_sse2_sinf", "__libm_sse2_tan", "__libm_sse2_tanf",
    "__setusermatherr", "_cabs", "_chgsign", "_chgsignf", "_copysign", "_copysignf", "_d_int", "_dclass", "_dexp", "_dlog", "_dnorm", "_dpcomp",
    "_dpoly", "_dscale", "_dsign", "_dsin", "_dtest", "_dunscale", "_except1", "_fd_int", "_fdclass", "_fdexp", "_fdlog", "_fdnorm", "_fdopen",
    "_fdpcomp", "_fdpoly", "_fdscale", "_fdsign", "_fdsin", "_fdtest", "_fdunscale", "_finite", "_finitef", "_fpclass", "_fpclassf", "_ftol",
    "_get_FMA3_enable", "_hypot", "_hypotf", "_isnan", "_isnanf", "_j0", "_j1", "_jn", "_ld_int", "_ldclass", "_ldexp", "_ldlog", "_ldpcomp",
    "_ldpoly", "_ldscale", "_ldsign", "_ldsin", "_ldtest", "_ldunscale", "_libm_sse2_acos_precise", "_libm_sse2_asin_precise",
    "_libm_sse2_atan_precise", "_libm_sse2_cos_precise", "_libm_sse2_exp_precise", "_libm_sse2_log10_precise", "_libm_sse2_log_precise",
    "_libm_sse2_pow_precise", "_libm_sse2_sin_precise", "_libm_sse2_sqrt_precise", "_libm_sse2_tan_precise", "_logb", "_logbf", "_nextafter",
    "_nextafterf", "_scalb", "_scalbf", "_set_FMA3_enable", "_set_SSE2_enable", "_y0", "_y1", "_yn", "acos", "acosf", "acosh", "acoshf", "acoshl",
    "asin", "asinf", "asinh", "asinhf", "asinhl", "atan", "atan2", "atan2f", "atanf", "atanh", "atanhf", "atanhl", "cabs", "cabsf", "cabsl", "cacos",
    "cacosf", "cacosh", "cacoshf", "cacoshl", "cacosl", "carg", "cargf", "cargl", "casin", "casinf", "casinh", "casinhf", "casinhl", "casinl",
    "catan", "catanf", "catanh", "catanhf", "catanhl", "catanl", "cbrt", "cbrtf", "cbrtl", "ccos", "ccosf", "ccosh", "ccoshf", "ccoshl", "ccosl",
    "ceil", "ceilf", "cexp", "cexpf", "cexpl", "cimag", "cimagf", "cimagl", "clog", "clog10", "clog10f", "clog10l", "clogf", "clogl", "conj", "conjf",
    "conjl", "copysign", "copysignf", "copysignl", "cos", "cosf", "cosh", "coshf", "cpow", "cpowf", "cpowl", "cproj", "cprojf", "cprojl", "creal",
    "crealf", "creall", "csin", "csinf", "csinh", "csinhf", "csinhl", "csinl", "csqrt", "csqrtf", "csqrtl", "ctan", "ctanf", "ctanh", "ctanhf",
    "ctanhl", "ctanl", "erf", "erfc", "erfcf", "erfcl", "erff", "erfl", "exp", "exp2", "exp2f", "exp2l", "expf", "expm1", "expm1f", "expm1l", "fabs",
    "fdim", "fdimf", "fdiml", "floor", "floorf", "fma", "fmaf", "fmal", "fmax", "fmaxf", "fmaxl", "fmin", "fminf", "fminl", "fmod", "fmodf", "frexp",
    "hypot", "ilogb", "ilogbf", "ilogbl", "ldexp", "lgamma", "lgammaf", "lgammal", "llrint", "llrintf", "llrintl", "llround", "llroundf", "llroundl",
    "log", "log10", "log10f", "log1p", "log1pf", "log1pl", "log2", "log2f", "log2l", "logb", "logbf", "logbl", "logf", "lrint", "lrintf", "lrintl",
    "lround", "lroundf", "lroundl", "modf", "modff", "nan", "nanf", "nanl", "nearbyint", "nearbyintf", "nearbyintl", "nextafter", "nextafterf",
    "nextafterl", "nexttoward", "nexttowardf", "nexttowardl", "norm", "normf", "norml", "pow", "powf", "remainder", "remainderf", "remainderl",
    "remquo", "remquof", "remquol", "rint", "rintf", "rintl", "round", "roundf", "roundl", "scalbln", "scalblnf", "scalblnl", "scalbn", "scalbnf",
    "scalbnl", "sin", "sinf", "sinh", "sinhf", "sqrt", "sqrtf", "tan", "tanf", "tanh", "tanhf", "tgamma", "tgammaf", "tgammal", "trunc", "truncf",
    "truncl",
};
static const char *const win_api_set_names_248[] = {
    "__p__mbcasemap", "__p__mbctype", "_ismbbalnum", "_ismbbalnum_l", "_ismbbalpha", "_ismbbalpha_l", "_ismbbblank", "_ismbbblank_l", "_ismbbgraph",
    "_ismbbgraph_l", "_ismbbkalnum", "_ismbbkalnum_l", "_ismbbkana", "_ismbbkana_l", "_ismbbkprint", "_ismbbkprint_l", "_ismbbkpunct",
    "_ismbbkpunct_l", "_ismbblead", "_ismbblead_l", "_ismbbprint", "_ismbbprint_l", "_ismbbpunct", "_ismbbpunct_l", "_ismbbtrail", "_ismbbtrail_l",
    "_ismbcalnum", "_ismbcalnum_l", "_ismbcalpha", "_ismbcalpha_l", "_ismbcblank", "_ismbcblank_l", "_ismbcdigit", "_ismbcdigit_l", "_ismbcgraph",
    "_ismbcgraph_l", "_ismbchira", "_ismbchira_l", "_ismbckata", "_ismbckata_l", "_ismbcl0", "_ismbcl0_l", "_ismbcl1", "_ismbcl1_l", "_ismbcl2",
    "_ismbcl2_l", "_ismbclegal", "_ismbclegal_l", "_ismbclower", "_ismbclower_l", "_ismbcprint", "_ismbcprint_l", "_ismbcpunct", "_ismbcpunct_l",
    "_ismbcspace", "_ismbcspace_l", "_ismbcsymbol", "_ismbcsymbol_l", "_ismbcupper", "_ismbcupper_l", "_ismbslead", "_ismbslead_l", "_ismbstrail",
    "_ismbstrail_l", "_mbbtombc", "_mbbtombc_l", "_mbbtype", "_mbbtype_l", "_mbcasemap", "_mbccpy", "_mbccpy_l", "_mbccpy_s", "_mbccpy_s_l",
    "_mbcjistojms", "_mbcjistojms_l", "_mbcjmstojis", "_mbcjmstojis_l", "_mbclen", "_mbclen_l", "_mbctohira", "_mbctohira_l", "_mbctokata",
    "_mbctokata_l", "_mbctolower", "_mbctolower_l", "_mbctombb", "_mbctombb_l", "_mbctoupper", "_mbctoupper_l", "_mblen_l", "_mbsbtype",
    "_mbsbtype_l", "_mbscat_s", "_mbscat_s_l", "_mbschr", "_mbschr_l", "_mbscmp", "_mbscmp_l", "_mbscoll", "_mbscoll_l", "_mbscpy_s", "_mbscpy_s_l",
    "_mbscspn", "_mbscspn_l", "_mbsdec", "_mbsdec_l", "_mbsdup", "_mbsicmp", "_mbsicmp_l", "_mbsicoll", "_mbsicoll_l", "_mbsinc", "_mbsinc_l",
    "_mbslen", "_mbslen_l", "_mbslwr", "_mbslwr_l", "_mbslwr_s", "_mbslwr_s_l", "_mbsnbcat", "_mbsnbcat_l", "_mbsnbcat_s", "_mbsnbcat_s_l",
    "_mbsnbcmp", "_mbsnbcmp_l", "_mbsnbcnt", "_mbsnbcnt_l", "_mbsnbcoll", "_mbsnbcoll_l", "_mbsnbcpy", "_mbsnbcpy_l", "_mbsnbcpy_s", "_mbsnbcpy_s_l",
    "_mbsnbicmp", "_mbsnbicmp_l", "_mbsnbicoll", "_mbsnbicoll_l", "_mbsnbset", "_mbsnbset_l", "_mbsnbset_s", "_mbsnbset_s_l", "_mbsncat",
    "_mbsncat_l", "_mbsncat_s", "_mbsncat_s_l", "_mbsnccnt", "_mbsnccnt_l", "_mbsncmp", "_mbsncmp_l", "_mbsncoll", "_mbsncoll_l", "_mbsncpy",
    "_mbsncpy_l", "_mbsncpy_s", "_mbsncpy_s_l", "_mbsnextc", "_mbsnextc_l", "_mbsnicmp", "_mbsnicmp_l", "_mbsnicoll", "_mbsnicoll_l", "_mbsninc",
    "_mbsninc_l", "_mbsnlen", "_mbsnlen_l", "_mbsnset", "_mbsnset_l", "_mbsnset_s", "_mbsnset_s_l", "_mbspbrk", "_mbspbrk_l", "_mbsrchr",
    "_mbsrchr_l", "_mbsrev", "_mbsrev_l", "_mbsset", "_mbsset_l", "_mbsset_s", "_mbsset_s_l", "_mbsspn", "_mbsspn_l", "_mbsspnp", "_mbsspnp_l",
    "_mbsstr", "_mbsstr_l", "_mbstok", "_mbstok_l", "_mbstok_s", "_mbstok_s_l", "_mbstowcs_l", "_mbstowcs_s_l", "_mbstrlen", "_mbstrlen_l",
    "_mbstrnlen", "_mbstrnlen_l", "_mbsupr", "_mbsupr_l", "_mbsupr_s", "_mbsupr_s_l", "_mbtowc_l",
};
static const char *const win_api_set_names_249[] = {
    "_CreateFrameInfo", "_CxxThrowException", "_EH_prolog", "_FindAndUnlinkFrame", "_GetImageBase", "_GetThrowImageBase",
    "_IsExceptionObjectToBeDestroyed", "_NLG_Dispatch2", "_NLG_Return", "_NLG_Return2", "_SetImageBase", "_SetThrowImageBase",
    "_SetWinRTOutOfMemoryExceptionCallback", "__AdjustPointer", "__BuildCatchObject", "__BuildCatchObjectHelper", "__C_specific_handler",
    "__C_specific_handler_noexcept", "__CxxDetectRethrow", "__CxxExceptionFilter", "__CxxFrameHandler", "__CxxFrameHandler2", "__CxxFrameHandler3",
    "__CxxFrameHandler4", "__CxxLongjmpUnwind", "__CxxQueryExceptionSize", "__CxxRegisterExceptionObject", "__CxxUnregisterExceptionObject",
    "__DestructExceptionObject", "__FrameUnwindFilter", "__GetPlatformExceptionInfo", "__NLG_Dispatch2", "__NLG_Return2", "__RTCastToVoid",
    "__RTDynamicCast", "__RTtypeid", "__TypeMatch", "__current_exception", "__current_exception_context", "__dcrt_get_wide_environment_from_os",
    "__dcrt_initial_narrow_environment", "__intrinsic_abnormal_termination", "__intrinsic_setjmp", "__intrinsic_setjmpex", "__processing_throw",
    "__report_gsfailure", "__std_exception_copy", "__std_exception_destroy", "__std_terminate", "__std_type_info_compare",
    "__std_type_info_destroy_list", "__std_type_info_hash", "__std_type_info_name", "__unDName", "__unDNameEx", "__uncaught_exception",
    "__uncaught_exceptions", "_chkesp", "_except_handler2", "_except_handler3", "_except_handler4_common", "_get_purecall_handler", "_get_unexpected",
    "_global_unwind2", "_is_exception_typeof", "_local_unwind", "_local_unwind2", "_local_unwind4", "_longjmpex", "_o__CIacos", "_o__CIasin",
    "_o__CIatan", "_o__CIatan2", "_o__CIcos", "_o__CIcosh", "_o__CIexp", "_o__CIfmod", "_o__CIlog", "_o__CIlog10", "_o__CIpow", "_o__CIsin",
    "_o__CIsinh", "_o__CIsqrt", "_o__CItan", "_o__CItanh", "_o__Getdays", "_o__Getmonths", "_o__Gettnames", "_o__Strftime", "_o__W_Getdays",
    "_o__W_Getmonths", "_o__W_Gettnames", "_o__Wcsftime", "_o____lc_codepage_func", "_o____lc_collate_cp_func", "_o____lc_locale_name_func",
    "_o____mb_cur_max_func", "_o___acrt_iob_func", "_o___conio_common_vcprintf", "_o___conio_common_vcprintf_p", "_o___conio_common_vcprintf_s",
    "_o___conio_common_vcscanf", "_o___conio_common_vcwprintf", "_o___conio_common_vcwprintf_p", "_o___conio_common_vcwprintf_s",
    "_o___conio_common_vcwscanf", "_o___daylight", "_o___dstbias", "_o___fpe_flt_rounds", "_o___libm_sse2_acos", "_o___libm_sse2_acosf",
    "_o___libm_sse2_asin", "_o___libm_sse2_asinf", "_o___libm_sse2_atan", "_o___libm_sse2_atan2", "_o___libm_sse2_atanf", "_o___libm_sse2_cos",
    "_o___libm_sse2_cosf", "_o___libm_sse2_exp", "_o___libm_sse2_expf", "_o___libm_sse2_log", "_o___libm_sse2_log10", "_o___libm_sse2_log10f",
    "_o___libm_sse2_logf", "_o___libm_sse2_pow", "_o___libm_sse2_powf", "_o___libm_sse2_sin", "_o___libm_sse2_sinf", "_o___libm_sse2_tan",
    "_o___libm_sse2_tanf", "_o___p___argc", "_o___p___argv", "_o___p___wargv", "_o___p__acmdln", "_o___p__commode", "_o___p__environ",
    "_o___p__fmode", "_o___p__mbcasemap", "_o___p__mbctype", "_o___p__pgmptr", "_o___p__wcmdln", "_o___p__wenviron", "_o___p__wpgmptr",
    "_o___pctype_func", "_o___pwctype_func", "_o___std_exception_copy", "_o___std_exception_destroy", "_o___std_type_info_destroy_list",
    "_o___std_type_info_name", "_o___stdio_common_vfprintf", "_o___stdio_common_vfprintf_p", "_o___stdio_common_vfprintf_s",
    "_o___stdio_common_vfscanf", "_o___stdio_common_vfwprintf", "_o___stdio_common_vfwprintf_p", "_o___stdio_common_vfwprintf_s",
    "_o___stdio_common_vfwscanf", "_o___stdio_common_vsnprintf_s", "_o___stdio_common_vsnwprintf_s", "_o___stdio_common_vsprintf",
    "_o___stdio_common_vsprintf_p", "_o___stdio_common_vsprintf_s", "_o___stdio_common_vsscanf", "_o___stdio_common_vswprintf",
    "_o___stdio_common_vswprintf_p", "_o___stdio_common_vswprintf_s", "_o___stdio_common_vswscanf", "_o___timezone", "_o___tzname", "_o___wcserror",
    "_o__access", "_o__access_s", "_o__aligned_free", "_o__aligned_malloc", "_o__aligned_msize", "_o__aligned_offset_malloc",
    "_o__aligned_offset_realloc", "_o__aligned_offset_recalloc", "_o__aligned_realloc", "_o__aligned_recalloc", "_o__atodbl", "_o__atodbl_l",
    "_o__atof_l", "_o__atoflt", "_o__atoflt_l", "_o__atoi64", "_o__atoi64_l", "_o__atoi_l", "_o__atol_l", "_o__atoldbl", "_o__atoldbl_l",
    "_o__atoll_l", "_o__beep", "_o__beginthread", "_o__beginthreadex", "_o__cabs", "_o__callnewh", "_o__calloc_base", "_o__cexit", "_o__cgets",
    "_o__cgets_s", "_o__cgetws", "_o__cgetws_s", "_o__chdir", "_o__chdrive", "_o__chmod", "_o__chsize", "_o__chsize_s", "_o__close", "_o__commit",
    "_o__configthreadlocale", "_o__configure_narrow_argv", "_o__configure_wide_argv", "_o__controlfp_s", "_o__cputs", "_o__cputws", "_o__creat",
    "_o__create_locale", "_o__crt_atexit", "_o__ctime32_s", "_o__ctime64_s", "_o__cwait", "_o__d_int", "_o__dclass", "_o__difftime32",
    "_o__difftime64", "_o__dlog", "_o__dnorm", "_o__dpcomp", "_o__dpoly", "_o__dscale", "_o__dsign", "_o__dsin", "_o__dtest", "_o__dunscale",
    "_o__dup", "_o__dup2", "_o__dupenv_s", "_o__ecvt", "_o__ecvt_s", "_o__endthread", "_o__endthreadex", "_o__eof", "_o__errno", "_o__except1",
    "_o__execute_onexit_table", "_o__execv", "_o__execve", "_o__execvp", "_o__execvpe", "_o__exit", "_o__expand", "_o__fclose_nolock",
    "_o__fcloseall", "_o__fcvt", "_o__fcvt_s", "_o__fd_int", "_o__fdclass", "_o__fdexp", "_o__fdlog", "_o__fdopen", "_o__fdpcomp", "_o__fdpoly",
    "_o__fdscale", "_o__fdsign", "_o__fdsin", "_o__fflush_nolock", "_o__fgetc_nolock", "_o__fgetchar", "_o__fgetwc_nolock", "_o__fgetwchar",
    "_o__filelength", "_o__filelengthi64", "_o__fileno", "_o__findclose", "_o__findfirst32", "_o__findfirst32i64", "_o__findfirst64",
    "_o__findfirst64i32", "_o__findnext32", "_o__findnext32i64", "_o__findnext64", "_o__findnext64i32", "_o__flushall", "_o__fpclass", "_o__fpclassf",
    "_o__fputc_nolock", "_o__fputchar", "_o__fputwc_nolock", "_o__fputwchar", "_o__fread_nolock", "_o__fread_nolock_s", "_o__free_base",
    "_o__free_locale", "_o__fseek_nolock", "_o__fseeki64", "_o__fseeki64_nolock", "_o__fsopen", "_o__fstat32", "_o__fstat32i64", "_o__fstat64",
    "_o__fstat64i32", "_o__ftell_nolock", "_o__ftelli64", "_o__ftelli64_nolock", "_o__ftime32", "_o__ftime32_s", "_o__ftime64", "_o__ftime64_s",
    "_o__fullpath", "_o__futime32", "_o__futime64", "_o__fwrite_nolock", "_o__gcvt", "_o__gcvt_s", "_o__get_daylight", "_o__get_doserrno",
    "_o__get_dstbias", "_o__get_errno", "_o__get_fmode", "_o__get_heap_handle", "_o__get_initial_narrow_environment",
    "_o__get_initial_wide_environment", "_o__get_invalid_parameter_handler", "_o__get_narrow_winmain_command_line", "_o__get_osfhandle",
    "_o__get_pgmptr", "_o__get_stream_buffer_pointers", "_o__get_terminate", "_o__get_thread_local_invalid_parameter_handler", "_o__get_timezone",
    "_o__get_tzname", "_o__get_wide_winmain_command_line", "_o__get_wpgmptr", "_o__getc_nolock", "_o__getch", "_o__getch_nolock", "_o__getche",
    "_o__getche_nolock", "_o__getcwd", "_o__getdcwd", "_o__getdiskfree", "_o__getdllprocaddr", "_o__getdrive", "_o__getdrives", "_o__getmbcp",
    "_o__getsystime", "_o__getw", "_o__getwc_nolock", "_o__getwch", "_o__getwch_nolock", "_o__getwche", "_o__getwche_nolock", "_o__getws",
    "_o__getws_s", "_o__gmtime32", "_o__gmtime32_s", "_o__gmtime64", "_o__gmtime64_s", "_o__heapchk", "_o__heapmin", "_o__hypot", "_o__hypotf",
    "_o__i64toa", "_o__i64toa_s", "_o__i64tow", "_o__i64tow_s", "_o__initialize_narrow_environment", "_o__initialize_onexit_table",
    "_o__initialize_wide_environment", "_o__invalid_parameter_noinfo", "_o__invalid_parameter_noinfo_noreturn", "_o__isatty", "_o__isctype",
    "_o__isctype_l", "_o__isleadbyte_l", "_o__ismbbalnum", "_o__ismbbalnum_l", "_o__ismbbalpha", "_o__ismbbalpha_l", "_o__ismbbblank",
    "_o__ismbbblank_l", "_o__ismbbgraph", "_o__ismbbgraph_l", "_o__ismbbkalnum", "_o__ismbbkalnum_l", "_o__ismbbkana", "_o__ismbbkana_l",
    "_o__ismbbkprint", "_o__ismbbkprint_l", "_o__ismbbkpunct", "_o__ismbbkpunct_l", "_o__ismbblead", "_o__ismbblead_l", "_o__ismbbprint",
    "_o__ismbbprint_l", "_o__ismbbpunct", "_o__ismbbpunct_l", "_o__ismbbtrail", "_o__ismbbtrail_l", "_o__ismbcalnum", "_o__ismbcalnum_l",
    "_o__ismbcalpha", "_o__ismbcalpha_l", "_o__ismbcblank", "_o__ismbcblank_l", "_o__ismbcdigit", "_o__ismbcdigit_l", "_o__ismbcgraph",
    "_o__ismbcgraph_l", "_o__ismbchira", "_o__ismbchira_l", "_o__ismbckata", "_o__ismbckata_l", "_o__ismbcl0", "_o__ismbcl0_l", "_o__ismbcl1",
    "_o__ismbcl1_l", "_o__ismbcl2", "_o__ismbcl2_l", "_o__ismbclegal", "_o__ismbclegal_l", "_o__ismbclower", "_o__ismbclower_l", "_o__ismbcprint",
    "_o__ismbcprint_l", "_o__ismbcpunct", "_o__ismbcpunct_l", "_o__ismbcspace", "_o__ismbcspace_l", "_o__ismbcsymbol", "_o__ismbcsymbol_l",
    "_o__ismbcupper", "_o__ismbcupper_l", "_o__ismbslead", "_o__ismbslead_l", "_o__ismbstrail", "_o__ismbstrail_l", "_o__iswctype_l", "_o__itoa",
    "_o__itoa_s", "_o__itow", "_o__itow_s", "_o__j0", "_o__j1", "_o__jn", "_o__kbhit", "_o__ld_int", "_o__ldclass", "_o__ldexp", "_o__ldlog",
    "_o__ldpcomp", "_o__ldpoly", "_o__ldscale", "_o__ldsign", "_o__ldsin", "_o__ldtest", "_o__ldunscale", "_o__lfind", "_o__lfind_s",
    "_o__libm_sse2_acos_precise", "_o__libm_sse2_asin_precise", "_o__libm_sse2_atan_precise", "_o__libm_sse2_cos_precise",
    "_o__libm_sse2_exp_precise", "_o__libm_sse2_log10_precise", "_o__libm_sse2_log_precise", "_o__libm_sse2_pow_precise", "_o__libm_sse2_sin_precise",
    "_o__libm_sse2_sqrt_precise", "_o__libm_sse2_tan_precise", "_o__loaddll", "_o__localtime32", "_o__localtime32_s", "_o__localtime64",
    "_o__localtime64_s", "_o__lock_file", "_o__locking", "_o__logb", "_o__logbf", "_o__lsearch", "_o__lsearch_s", "_o__lseek", "_o__lseeki64",
    "_o__ltoa", "_o__ltoa_s", "_o__ltow", "_o__ltow_s", "_o__makepath", "_o__makepath_s", "_o__malloc_base", "_o__mbbtombc", "_o__mbbtombc_l",
    "_o__mbbtype", "_o__mbbtype_l", "_o__mbccpy", "_o__mbccpy_l", "_o__mbccpy_s", "_o__mbccpy_s_l", "_o__mbcjistojms", "_o__mbcjistojms_l",
    "_o__mbcjmstojis", "_o__mbcjmstojis_l", "_o__mbclen", "_o__mbclen_l", "_o__mbctohira", "_o__mbctohira_l", "_o__mbctokata", "_o__mbctokata_l",
    "_o__mbctolower", "_o__mbctolower_l", "_o__mbctombb", "_o__mbctombb_l", "_o__mbctoupper", "_o__mbctoupper_l", "_o__mblen_l", "_o__mbsbtype",
    "_o__mbsbtype_l", "_o__mbscat_s", "_o__mbscat_s_l", "_o__mbschr", "_o__mbschr_l", "_o__mbscmp", "_o__mbscmp_l", "_o__mbscoll", "_o__mbscoll_l",
    "_o__mbscpy_s", "_o__mbscpy_s_l", "_o__mbscspn", "_o__mbscspn_l", "_o__mbsdec", "_o__mbsdec_l", "_o__mbsicmp", "_o__mbsicmp_l", "_o__mbsicoll",
    "_o__mbsicoll_l", "_o__mbsinc", "_o__mbsinc_l", "_o__mbslen", "_o__mbslen_l", "_o__mbslwr", "_o__mbslwr_l", "_o__mbslwr_s", "_o__mbslwr_s_l",
    "_o__mbsnbcat", "_o__mbsnbcat_l", "_o__mbsnbcat_s", "_o__mbsnbcat_s_l", "_o__mbsnbcmp", "_o__mbsnbcmp_l", "_o__mbsnbcnt", "_o__mbsnbcnt_l",
    "_o__mbsnbcoll", "_o__mbsnbcoll_l", "_o__mbsnbcpy", "_o__mbsnbcpy_l", "_o__mbsnbcpy_s", "_o__mbsnbcpy_s_l", "_o__mbsnbicmp", "_o__mbsnbicmp_l",
    "_o__mbsnbicoll", "_o__mbsnbicoll_l", "_o__mbsnbset", "_o__mbsnbset_l", "_o__mbsnbset_s", "_o__mbsnbset_s_l", "_o__mbsncat", "_o__mbsncat_l",
    "_o__mbsncat_s", "_o__mbsncat_s_l", "_o__mbsnccnt", "_o__mbsnccnt_l", "_o__mbsncmp", "_o__mbsncmp_l", "_o__mbsncoll", "_o__mbsncoll_l",
    "_o__mbsncpy", "_o__mbsncpy_l", "_o__mbsncpy_s", "_o__mbsncpy_s_l", "_o__mbsnextc", "_o__mbsnextc_l", "_o__mbsnicmp", "_o__mbsnicmp_l",
    "_o__mbsnicoll", "_o__mbsnicoll_l", "_o__mbsninc", "_o__mbsninc_l", "_o__mbsnlen", "_o__mbsnlen_l", "_o__mbsnset", "_o__mbsnset_l",
    "_o__mbsnset_s", "_o__mbsnset_s_l", "_o__mbspbrk", "_o__mbspbrk_l", "_o__mbsrchr", "_o__mbsrchr_l", "_o__mbsrev", "_o__mbsrev_l", "_o__mbsset",
    "_o__mbsset_l", "_o__mbsset_s", "_o__mbsset_s_l", "_o__mbsspn", "_o__mbsspn_l", "_o__mbsspnp", "_o__mbsspnp_l", "_o__mbsstr", "_o__mbsstr_l",
    "_o__mbstok", "_o__mbstok_l", "_o__mbstok_s", "_o__mbstok_s_l", "_o__mbstowcs_l", "_o__mbstowcs_s_l", "_o__mbstrlen", "_o__mbstrlen_l",
    "_o__mbstrnlen", "_o__mbstrnlen_l", "_o__mbsupr", "_o__mbsupr_l", "_o__mbsupr_s", "_o__mbsupr_s_l", "_o__mbtowc_l", "_o__memicmp",
    "_o__memicmp_l", "_o__mkdir", "_o__mkgmtime32", "_o__mkgmtime64", "_o__mktemp", "_o__mktemp_s", "_o__mktime32", "_o__mktime64", "_o__msize",
    "_o__nextafter", "_o__nextafterf", "_o__open_osfhandle", "_o__pclose", "_o__pipe", "_o__popen", "_o__purecall", "_o__putc_nolock", "_o__putch",
    "_o__putch_nolock", "_o__putenv", "_o__putenv_s", "_o__putw", "_o__putwc_nolock", "_o__putwch", "_o__putwch_nolock", "_o__putws", "_o__read",
    "_o__realloc_base", "_o__recalloc", "_o__register_onexit_function", "_o__resetstkoflw", "_o__rmdir", "_o__rmtmp", "_o__scalb", "_o__scalbf",
    "_o__searchenv", "_o__searchenv_s", "_o__seh_filter_dll", "_o__seh_filter_exe", "_o__set_abort_behavior", "_o__set_app_type", "_o__set_doserrno",
    "_o__set_errno", "_o__set_fmode", "_o__set_invalid_parameter_handler", "_o__set_new_handler", "_o__set_new_mode",
    "_o__set_thread_local_invalid_parameter_handler", "_o__seterrormode", "_o__setmbcp", "_o__setmode", "_o__setsystime", "_o__sleep", "_o__sopen",
    "_o__sopen_dispatch", "_o__sopen_s", "_o__spawnv", "_o__spawnve", "_o__spawnvp", "_o__spawnvpe", "_o__splitpath", "_o__splitpath_s", "_o__stat32",
    "_o__stat32i64", "_o__stat64", "_o__stat64i32", "_o__strcoll_l", "_o__strdate", "_o__strdate_s", "_o__strdup", "_o__strerror", "_o__strerror_s",
    "_o__strftime_l", "_o__stricmp", "_o__stricmp_l", "_o__stricoll", "_o__stricoll_l", "_o__strlwr", "_o__strlwr_l", "_o__strlwr_s",
    "_o__strlwr_s_l", "_o__strncoll", "_o__strncoll_l", "_o__strnicmp", "_o__strnicmp_l", "_o__strnicoll", "_o__strnicoll_l", "_o__strnset_s",
    "_o__strset_s", "_o__strtime", "_o__strtime_s", "_o__strtod_l", "_o__strtof_l", "_o__strtoi64", "_o__strtoi64_l", "_o__strtol_l", "_o__strtold_l",
    "_o__strtoll_l", "_o__strtoui64", "_o__strtoui64_l", "_o__strtoul_l", "_o__strtoull_l", "_o__strupr", "_o__strupr_l", "_o__strupr_s",
    "_o__strupr_s_l", "_o__strxfrm_l", "_o__swab", "_o__tell", "_o__telli64", "_o__timespec32_get", "_o__timespec64_get", "_o__tolower",
    "_o__tolower_l", "_o__toupper", "_o__toupper_l", "_o__towlower_l", "_o__towupper_l", "_o__tzset", "_o__ui64toa", "_o__ui64toa_s", "_o__ui64tow",
    "_o__ui64tow_s", "_o__ultoa", "_o__ultoa_s", "_o__ultow", "_o__ultow_s", "_o__umask", "_o__umask_s", "_o__ungetc_nolock", "_o__ungetch",
    "_o__ungetch_nolock", "_o__ungetwc_nolock", "_o__ungetwch", "_o__ungetwch_nolock", "_o__unlink", "_o__unloaddll", "_o__unlock_file",
    "_o__utime32", "_o__utime64", "_o__waccess", "_o__waccess_s", "_o__wasctime", "_o__wasctime_s", "_o__wchdir", "_o__wchmod", "_o__wcreat",
    "_o__wcreate_locale", "_o__wcscoll_l", "_o__wcsdup", "_o__wcserror", "_o__wcserror_s", "_o__wcsftime_l", "_o__wcsicmp", "_o__wcsicmp_l",
    "_o__wcsicoll", "_o__wcsicoll_l", "_o__wcslwr", "_o__wcslwr_l", "_o__wcslwr_s", "_o__wcslwr_s_l", "_o__wcsncoll", "_o__wcsncoll_l",
    "_o__wcsnicmp", "_o__wcsnicmp_l", "_o__wcsnicoll", "_o__wcsnicoll_l", "_o__wcsnset", "_o__wcsnset_s", "_o__wcsset", "_o__wcsset_s",
    "_o__wcstod_l", "_o__wcstof_l", "_o__wcstoi64", "_o__wcstoi64_l", "_o__wcstol_l", "_o__wcstold_l", "_o__wcstoll_l", "_o__wcstombs_l",
    "_o__wcstombs_s_l", "_o__wcstoui64", "_o__wcstoui64_l", "_o__wcstoul_l", "_o__wcstoull_l", "_o__wcsupr", "_o__wcsupr_l", "_o__wcsupr_s",
    "_o__wcsupr_s_l", "_o__wcsxfrm_l", "_o__wctime32", "_o__wctime32_s", "_o__wctime64", "_o__wctime64_s", "_o__wctomb_l", "_o__wctomb_s_l",
    "_o__wdupenv_s", "_o__wexecv", "_o__wexecve", "_o__wexecvp", "_o__wexecvpe", "_o__wfdopen", "_o__wfindfirst32", "_o__wfindfirst32i64",
    "_o__wfindfirst64", "_o__wfindfirst64i32", "_o__wfindnext32", "_o__wfindnext32i64", "_o__wfindnext64", "_o__wfindnext64i32", "_o__wfopen",
    "_o__wfopen_s", "_o__wfreopen", "_o__wfreopen_s", "_o__wfsopen", "_o__wfullpath", "_o__wgetcwd", "_o__wgetdcwd", "_o__wgetenv", "_o__wgetenv_s",
    "_o__wmakepath", "_o__wmakepath_s", "_o__wmkdir", "_o__wmktemp", "_o__wmktemp_s", "_o__wperror", "_o__wpopen", "_o__wputenv", "_o__wputenv_s",
    "_o__wremove", "_o__wrename", "_o__write", "_o__wrmdir", "_o__wsearchenv", "_o__wsearchenv_s", "_o__wsetlocale", "_o__wsopen_dispatch",
    "_o__wsopen_s", "_o__wspawnv", "_o__wspawnve", "_o__wspawnvp", "_o__wspawnvpe", "_o__wsplitpath", "_o__wsplitpath_s", "_o__wstat32",
    "_o__wstat32i64", "_o__wstat64", "_o__wstat64i32", "_o__wstrdate", "_o__wstrdate_s", "_o__wstrtime", "_o__wstrtime_s", "_o__wsystem",
    "_o__wtmpnam_s", "_o__wtof", "_o__wtof_l", "_o__wtoi", "_o__wtoi64", "_o__wtoi64_l", "_o__wtoi_l", "_o__wtol", "_o__wtol_l", "_o__wtoll",
    "_o__wtoll_l", "_o__wunlink", "_o__wutime32", "_o__wutime64", "_o__y0", "_o__y1", "_o__yn", "_o_abort", "_o_acos", "_o_acosf", "_o_acosh",
    "_o_acoshf", "_o_acoshl", "_o_asctime", "_o_asctime_s", "_o_asin", "_o_asinf", "_o_asinh", "_o_asinhf", "_o_asinhl", "_o_atan", "_o_atan2",
    "_o_atan2f", "_o_atanf", "_o_atanh", "_o_atanhf", "_o_atanhl", "_o_atof", "_o_atoi", "_o_atol", "_o_atoll", "_o_bsearch", "_o_bsearch_s",
    "_o_btowc", "_o_calloc", "_o_cbrt", "_o_cbrtf", "_o_ceil", "_o_ceilf", "_o_clearerr", "_o_clearerr_s", "_o_cos", "_o_cosf", "_o_cosh", "_o_coshf",
    "_o_erf", "_o_erfc", "_o_erfcf", "_o_erfcl", "_o_erff", "_o_erfl", "_o_exit", "_o_exp", "_o_exp2", "_o_exp2f", "_o_exp2l", "_o_expf", "_o_fabs",
    "_o_fabsf", "_o_fclose", "_o_feof", "_o_ferror", "_o_fflush", "_o_fgetc", "_o_fgetpos", "_o_fgets", "_o_fgetwc", "_o_fgetws", "_o_floor",
    "_o_floorf", "_o_fma", "_o_fmaf", "_o_fmal", "_o_fmod", "_o_fmodf", "_o_fopen", "_o_fopen_s", "_o_fputc", "_o_fputs", "_o_fputwc", "_o_fputws",
    "_o_fread", "_o_fread_s", "_o_free", "_o_freopen", "_o_freopen_s", "_o_frexp", "_o_fseek", "_o_fsetpos", "_o_ftell", "_o_fwrite", "_o_getc",
    "_o_getchar", "_o_getenv", "_o_getenv_s", "_o_gets", "_o_gets_s", "_o_getwc", "_o_getwchar", "_o_hypot", "_o_is_wctype", "_o_isalnum",
    "_o_isalpha", "_o_isblank", "_o_iscntrl", "_o_isdigit", "_o_isgraph", "_o_isleadbyte", "_o_islower", "_o_isprint", "_o_ispunct", "_o_isspace",
    "_o_isupper", "_o_iswalnum", "_o_iswalpha", "_o_iswascii", "_o_iswblank", "_o_iswcntrl", "_o_iswctype", "_o_iswdigit", "_o_iswgraph",
    "_o_iswlower", "_o_iswprint", "_o_iswpunct", "_o_iswspace", "_o_iswupper", "_o_iswxdigit", "_o_isxdigit", "_o_ldexp", "_o_lgamma", "_o_lgammaf",
    "_o_lgammal", "_o_llrint", "_o_llrintf", "_o_llrintl", "_o_llround", "_o_llroundf", "_o_llroundl", "_o_localeconv", "_o_log", "_o_log10",
    "_o_log10f", "_o_log1p", "_o_log1pf", "_o_log1pl", "_o_log2", "_o_log2f", "_o_log2l", "_o_logb", "_o_logbf", "_o_logbl", "_o_logf", "_o_lrint",
    "_o_lrintf", "_o_lrintl", "_o_lround", "_o_lroundf", "_o_lroundl", "_o_malloc", "_o_mblen", "_o_mbrlen", "_o_mbrtoc16", "_o_mbrtoc32",
    "_o_mbrtowc", "_o_mbsrtowcs", "_o_mbsrtowcs_s", "_o_mbstowcs", "_o_mbstowcs_s", "_o_mbtowc", "_o_memcpy_s", "_o_memset", "_o_modf", "_o_modff",
    "_o_nan", "_o_nanf", "_o_nanl", "_o_nearbyint", "_o_nearbyintf", "_o_nearbyintl", "_o_nextafter", "_o_nextafterf", "_o_nextafterl",
    "_o_nexttoward", "_o_nexttowardf", "_o_nexttowardl", "_o_pow", "_o_powf", "_o_putc", "_o_putchar", "_o_puts", "_o_putwc", "_o_putwchar",
    "_o_qsort", "_o_qsort_s", "_o_raise", "_o_rand", "_o_rand_s", "_o_realloc", "_o_remainder", "_o_remainderf", "_o_remainderl", "_o_remove",
    "_o_remquo", "_o_remquof", "_o_remquol", "_o_rename", "_o_rewind", "_o_rint", "_o_rintf", "_o_rintl", "_o_round", "_o_roundf", "_o_roundl",
    "_o_scalbln", "_o_scalblnf", "_o_scalblnl", "_o_scalbn", "_o_scalbnf", "_o_scalbnl", "_o_set_terminate", "_o_setbuf", "_o_setlocale",
    "_o_setvbuf", "_o_sin", "_o_sinf", "_o_sinh", "_o_sinhf", "_o_sqrt", "_o_sqrtf", "_o_srand", "_o_strcat_s", "_o_strcoll", "_o_strcpy_s",
    "_o_strerror", "_o_strerror_s", "_o_strftime", "_o_strncat_s", "_o_strncpy_s", "_o_strtod", "_o_strtof", "_o_strtok", "_o_strtok_s", "_o_strtol",
    "_o_strtold", "_o_strtoll", "_o_strtoul", "_o_strtoull", "_o_system", "_o_tan", "_o_tanf", "_o_tanh", "_o_tanhf", "_o_terminate", "_o_tgamma",
    "_o_tgammaf", "_o_tgammal", "_o_tmpfile_s", "_o_tmpnam_s", "_o_tolower", "_o_toupper", "_o_towlower", "_o_towupper", "_o_ungetc", "_o_ungetwc",
    "_o_wcrtomb", "_o_wcrtomb_s", "_o_wcscat_s", "_o_wcscoll", "_o_wcscpy", "_o_wcscpy_s", "_o_wcsftime", "_o_wcsncat_s", "_o_wcsncpy_s",
    "_o_wcsrtombs", "_o_wcsrtombs_s", "_o_wcstod", "_o_wcstof", "_o_wcstok", "_o_wcstok_s", "_o_wcstol", "_o_wcstold", "_o_wcstoll", "_o_wcstombs",
    "_o_wcstombs_s", "_o_wcstoul", "_o_wcstoull", "_o_wctob", "_o_wctomb", "_o_wctomb_s", "_o_wmemcpy_s", "_o_wmemmove_s", "_purecall",
    "_seh_longjmp_unwind", "_seh_longjmp_unwind4", "_set_purecall_handler", "_set_se_translator", "_setjmp3", "longjmp", "memchr", "memcmp", "memcpy",
    "memmove", "set_unexpected", "setjmp", "strchr", "strrchr", "strstr", "unexpected", "wcschr", "wcsrchr", "wcsstr",
};
static const char *const win_api_set_names_250[] = {
    "_beep", "_cwait", "_execl", "_execle", "_execlp", "_execlpe", "_execv", "_execve", "_execvp", "_execvpe", "_loaddll", "_spawnl", "_spawnle",
    "_spawnlp", "_spawnlpe", "_spawnv", "_spawnve", "_spawnvp", "_spawnvpe", "_unloaddll", "_wexecl", "_wexecle", "_wexeclp", "_wexeclpe", "_wexecv",
    "_wexecve", "_wexecvp", "_wexecvpe", "_wspawnl", "_wspawnle", "_wspawnlp", "_wspawnlpe", "_wspawnv", "_wspawnve", "_wspawnvp", "_wspawnvpe",
};
static const char *const win_api_set_names_251[] = {
    "_Exit", "__control87_2", "__doserrno", "__fpe_flt_rounds", "__fpecode", "__p___argc", "__p___argv", "__p___wargv", "__p__acmdln", "__p__pgmptr",
    "__p__wcmdln", "__p__wpgmptr", "__pxcptinfoptrs", "__sys_errlist", "__sys_nerr", "__threadhandle", "__threadid", "__wcserror", "__wcserror_s",
    "_assert", "_beginthread", "_beginthreadex", "_c_exit", "_cexit", "_clearfp", "_configure_narrow_argv", "_configure_wide_argv", "_control87",
    "_controlfp", "_controlfp_s", "_crt_at_quick_exit", "_crt_atexit", "_crt_debugger_hook", "_endthread", "_endthreadex", "_errno",
    "_execute_onexit_table", "_exit", "_fpieee_flt", "_fpreset", "_get_doserrno", "_get_errno", "_get_initial_narrow_environment",
    "_get_initial_wide_environment", "_get_invalid_parameter_handler", "_get_narrow_winmain_command_line", "_get_pgmptr", "_get_terminate",
    "_get_thread_local_invalid_parameter_handler", "_get_wide_winmain_command_line", "_get_wpgmptr", "_getdllprocaddr", "_getpid",
    "_initialize_narrow_environment", "_initialize_onexit_table", "_initialize_wide_environment", "_initterm", "_initterm_e",
    "_invalid_parameter_noinfo", "_invalid_parameter_noinfo_noreturn", "_invoke_watson", "_query_app_type", "_register_onexit_function",
    "_register_thread_local_exe_atexit_callback", "_resetstkoflw", "_seh_filter_dll", "_seh_filter_exe", "_set_abort_behavior", "_set_app_type",
    "_set_controlfp", "_set_doserrno", "_set_errno", "_set_error_mode", "_set_invalid_parameter_handler", "_set_new_handler",
    "_set_thread_local_invalid_parameter_handler", "_seterrormode", "_sleep", "_statusfp", "_statusfp2", "_strerror", "_strerror_s", "_wassert",
    "_wcserror", "_wcserror_s", "_wperror", "_wsystem", "abort", "exit", "feclearexcept", "fegetenv", "fegetexceptflag", "fegetround", "feholdexcept",
    "fesetenv", "fesetexceptflag", "fesetround", "fetestexcept", "perror", "quick_exit", "raise", "set_terminate", "signal", "strerror", "strerror_s",
    "system", "terminate",
};
static const char *const win_api_set_names_252[] = {
    "__acrt_iob_func", "__p__commode", "__p__fmode", "__stdio_common_vfprintf", "__stdio_common_vfprintf_p", "__stdio_common_vfprintf_s",
    "__stdio_common_vfscanf", "__stdio_common_vfwprintf", "__stdio_common_vfwprintf_p", "__stdio_common_vfwprintf_s", "__stdio_common_vfwscanf",
    "__stdio_common_vsnprintf_s", "__stdio_common_vsnwprintf_s", "__stdio_common_vsprintf", "__stdio_common_vsprintf_p", "__stdio_common_vsprintf_s",
    "__stdio_common_vsscanf", "__stdio_common_vswprintf", "__stdio_common_vswprintf_p", "__stdio_common_vswprintf_s", "__stdio_common_vswscanf",
    "_chsize", "_chsize_s", "_close", "_commit", "_creat", "_dup", "_dup2", "_eof", "_fclose_nolock", "_fcloseall", "_fflush_nolock", "_fgetc_nolock",
    "_fgetchar", "_fgetwc_nolock", "_fgetwchar", "_filelength", "_filelengthi64", "_fileno", "_flushall", "_fputc_nolock", "_fputchar",
    "_fputwc_nolock", "_fputwchar", "_fread_nolock", "_fread_nolock_s", "_fseek_nolock", "_fseeki64", "_fseeki64_nolock", "_fsopen", "_ftell_nolock",
    "_ftelli64", "_ftelli64_nolock", "_fwrite_nolock", "_get_fmode", "_get_osfhandle", "_get_printf_count_output", "_get_stream_buffer_pointers",
    "_getc_nolock", "_getcwd", "_getdcwd", "_getmaxstdio", "_getw", "_getwc_nolock", "_getws", "_getws_s", "_isatty", "_kbhit", "_locking", "_lseek",
    "_lseeki64", "_mktemp", "_mktemp_s", "_open", "_open_osfhandle", "_pclose", "_pipe", "_popen", "_putc_nolock", "_putw", "_putwc_nolock", "_putws",
    "_read", "_rmtmp", "_set_fmode", "_set_printf_count_output", "_setmaxstdio", "_setmode", "_sopen", "_sopen_dispatch", "_sopen_s", "_tell",
    "_telli64", "_tempnam", "_ungetc_nolock", "_ungetwc_nolock", "_wcreat", "_wfdopen", "_wfopen", "_wfopen_s", "_wfreopen", "_wfreopen_s",
    "_wfsopen", "_wmktemp", "_wmktemp_s", "_wopen", "_wpopen", "_write", "_wsopen", "_wsopen_dispatch", "_wsopen_s", "_wtempnam", "_wtmpnam",
    "_wtmpnam_s", "clearerr", "clearerr_s", "fclose", "feof", "ferror", "fflush", "fgetc", "fgetpos", "fgets", "fgetwc", "fgetws", "fopen", "fopen_s",
    "fputc", "fputs", "fputwc", "fputws", "fread", "fread_s", "freopen", "freopen_s", "fseek", "fsetpos", "ftell", "fwrite", "getc", "getchar",
    "gets", "gets_s", "getwc", "getwchar", "putc", "putchar", "puts", "putwc", "putwchar", "rewind", "setbuf", "setvbuf", "tmpfile", "tmpfile_s",
    "tmpnam", "tmpnam_s", "ungetc", "ungetwc",
};
static const char *const win_api_set_names_253[] = {
    "__isascii", "__iscsym", "__iscsymf", "__iswcsym", "__iswcsymf", "__strncnt", "__wcsncnt", "_isalnum_l", "_isalpha_l", "_isblank_l", "_iscntrl_l",
    "_isctype", "_isctype_l", "_isdigit_l", "_isgraph_l", "_isleadbyte_l", "_islower_l", "_isprint_l", "_ispunct_l", "_isspace_l", "_isupper_l",
    "_iswalnum_l", "_iswalpha_l", "_iswblank_l", "_iswcntrl_l", "_iswcsym_l", "_iswcsymf_l", "_iswctype_l", "_iswdigit_l", "_iswgraph_l",
    "_iswlower_l", "_iswprint_l", "_iswpunct_l", "_iswspace_l", "_iswupper_l", "_iswxdigit_l", "_isxdigit_l", "_memccpy", "_memicmp", "_memicmp_l",
    "_strcoll_l", "_strdup", "_stricmp", "_stricmp_l", "_stricoll", "_stricoll_l", "_strlwr", "_strlwr_l", "_strlwr_s", "_strlwr_s_l", "_strncoll",
    "_strncoll_l", "_strnicmp", "_strnicmp_l", "_strnicoll", "_strnicoll_l", "_strnset", "_strnset_s", "_strrev", "_strset", "_strset_s", "_strupr",
    "_strupr_l", "_strupr_s", "_strupr_s_l", "_strxfrm_l", "_tolower", "_tolower_l", "_toupper", "_toupper_l", "_towlower_l", "_towupper_l",
    "_wcscoll_l", "_wcsdup", "_wcsicmp", "_wcsicmp_l", "_wcsicoll", "_wcsicoll_l", "_wcslwr", "_wcslwr_l", "_wcslwr_s", "_wcslwr_s_l", "_wcsncoll",
    "_wcsncoll_l", "_wcsnicmp", "_wcsnicmp_l", "_wcsnicoll", "_wcsnicoll_l", "_wcsnset", "_wcsnset_s", "_wcsrev", "_wcsset", "_wcsset_s", "_wcsupr",
    "_wcsupr_l", "_wcsupr_s", "_wcsupr_s_l", "_wcsxfrm_l", "_wctype", "is_wctype", "isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph",
    "isleadbyte", "islower", "isprint", "ispunct", "isspace", "isupper", "iswalnum", "iswalpha", "iswascii", "iswblank", "iswcntrl", "iswctype",
    "iswdigit", "iswgraph", "iswlower", "iswprint", "iswpunct", "iswspace", "iswupper", "iswxdigit", "isxdigit", "mblen", "mbrlen", "memcpy_s",
    "memmove_s", "memset", "strcat", "strcat_s", "strcmp", "strcoll", "strcpy", "strcpy_s", "strcspn", "strlen", "strncat", "strncat_s", "strncmp",
    "strncpy", "strncpy_s", "strnlen", "strpbrk", "strspn", "strtok", "strtok_s", "strxfrm", "tolower", "toupper", "towctrans", "towlower",
    "towupper", "wcscat", "wcscat_s", "wcscmp", "wcscoll", "wcscpy", "wcscpy_s", "wcscspn", "wcslen", "wcsncat", "wcsncat_s", "wcsncmp", "wcsncpy",
    "wcsncpy_s", "wcsnlen", "wcspbrk", "wcsspn", "wcstok", "wcstok_s", "wcsxfrm", "wctype", "wmemcpy_s", "wmemmove_s",
};
static const char *const win_api_set_names_254[] = {
    "_Getdays", "_Getmonths", "_Gettnames", "_Strftime", "_W_Getdays", "_W_Getmonths", "_W_Gettnames", "_Wcsftime", "__daylight", "__dstbias",
    "__timezone", "__tzname", "_ctime32", "_ctime32_s", "_ctime64", "_ctime64_s", "_difftime32", "_difftime64", "_ftime32", "_ftime32_s", "_ftime64",
    "_ftime64_s", "_futime32", "_futime64", "_get_daylight", "_get_dstbias", "_get_timezone", "_get_tzname", "_getsystime", "_gmtime32",
    "_gmtime32_s", "_gmtime64", "_gmtime64_s", "_localtime32", "_localtime32_s", "_localtime64", "_localtime64_s", "_mkgmtime32", "_mkgmtime64",
    "_mktime32", "_mktime64", "_setsystime", "_strdate", "_strdate_s", "_strftime_l", "_strtime", "_strtime_s", "_time32", "_time64",
    "_timespec32_get", "_timespec64_get", "_tzset", "_utime32", "_utime64", "_wasctime", "_wasctime_s", "_wcsftime_l", "_wctime32", "_wctime32_s",
    "_wctime64", "_wctime64_s", "_wstrdate", "_wstrdate_s", "_wstrtime", "_wstrtime_s", "_wutime32", "_wutime64", "asctime", "asctime_s", "clock",
    "strftime", "wcsftime",
};
static const char *const win_api_set_names_255[] = {
    "_abs64", "_byteswap_uint64", "_byteswap_ulong", "_byteswap_ushort", "_lfind", "_lfind_s", "_lrotl", "_lrotr", "_lsearch", "_lsearch_s", "_rotl",
    "_rotl64", "_rotr", "_rotr64", "_swab", "abs", "bsearch", "bsearch_s", "div", "imaxabs", "imaxdiv", "labs", "ldiv", "llabs", "lldiv", "qsort",
    "qsort_s", "rand", "rand_s", "srand",
};
static const char *const win_api_set_names_256[] = {
    "CM_Delete_Class_Key", "CM_Delete_DevNode_Key", "CM_Delete_Device_Interface_KeyW", "CM_Disable_DevNode", "CM_Enable_DevNode", "CM_Get_Child",
    "CM_Get_Class_PropertyW", "CM_Get_Class_Property_Keys", "CM_Get_Class_Registry_PropertyW", "CM_Get_Depth", "CM_Get_DevNode_PropertyW",
    "CM_Get_DevNode_Property_Keys", "CM_Get_DevNode_Registry_PropertyW", "CM_Get_DevNode_Status", "CM_Get_Device_IDW", "CM_Get_Device_ID_ListW",
    "CM_Get_Device_ID_List_SizeW", "CM_Get_Device_ID_Size", "CM_Get_Device_Interface_ListW", "CM_Get_Device_Interface_List_SizeW",
    "CM_Get_Device_Interface_PropertyW", "CM_Get_Device_Interface_Property_KeysW", "CM_Get_Parent", "CM_Get_Sibling", "CM_Locate_DevNodeW",
    "CM_Open_Class_KeyW", "CM_Open_DevNode_Key", "CM_Open_Device_Interface_KeyW", "CM_Query_And_Remove_SubTreeW", "CM_Register_Notification",
    "CM_Set_Class_PropertyW", "CM_Set_Class_Registry_PropertyW", "CM_Set_DevNode_PropertyW", "CM_Set_DevNode_Registry_PropertyW",
    "CM_Set_Device_Interface_PropertyW", "CM_Setup_DevNode", "CM_Uninstall_DevNode", "CM_Unregister_Notification",
};
static const char *const win_api_set_names_257[] = {
    "CM_Delete_Class_Key", "CM_Delete_DevNode_Key", "CM_Delete_Device_Interface_KeyW", "CM_Disable_DevNode", "CM_Enable_DevNode", "CM_Get_Child",
    "CM_Get_Class_PropertyW", "CM_Get_Class_Property_Keys", "CM_Get_Class_Registry_PropertyW", "CM_Get_Depth", "CM_Get_DevNode_PropertyW",
    "CM_Get_DevNode_Property_Keys", "CM_Get_DevNode_Registry_PropertyW", "CM_Get_DevNode_Status", "CM_Get_Device_IDW", "CM_Get_Device_ID_ListW",
    "CM_Get_Device_ID_List_SizeW", "CM_Get_Device_ID_Size", "CM_Get_Device_Interface_ListW", "CM_Get_Device_Interface_List_SizeW",
    "CM_Get_Device_Interface_PropertyW", "CM_Get_Device_Interface_Property_KeysW", "CM_Get_Parent", "CM_Get_Sibling", "CM_Locate_DevNodeW",
    "CM_MapCrToWin32Err", "CM_Open_Class_KeyW", "CM_Open_DevNode_Key", "CM_Open_Device_Interface_KeyW", "CM_Query_And_Remove_SubTreeW",
    "CM_Register_Notification", "CM_Set_Class_PropertyW", "CM_Set_Class_Registry_PropertyW", "CM_Set_DevNode_PropertyW",
    "CM_Set_DevNode_Registry_PropertyW", "CM_Set_Device_Interface_PropertyW", "CM_Setup_DevNode", "CM_Uninstall_DevNode",
    "CM_Unregister_Notification",
};
static const char *const win_api_set_names_258[] = {
    "CM_Delete_Device_Interface_KeyA", "CM_Get_Class_Registry_PropertyA", "CM_Get_DevNode_Registry_PropertyA", "CM_Get_Device_IDA",
    "CM_Get_Device_ID_ListA", "CM_Get_Device_ID_List_SizeA", "CM_Get_Device_Interface_ListA", "CM_Get_Device_Interface_List_SizeA",
    "CM_Locate_DevNodeA", "CM_Open_Class_KeyA", "CM_Open_Device_Interface_KeyA", "CM_Query_And_Remove_SubTreeA", "CM_Set_Class_Registry_PropertyA",
    "CM_Set_DevNode_Registry_PropertyA",
};
static const char *const win_api_set_names_259[] = {
    "DevCloseObjectQuery", "DevCreateObjectQuery", "DevCreateObjectQueryFromId", "DevCreateObjectQueryFromIds", "DevFindProperty",
    "DevFreeObjectProperties", "DevFreeObjects", "DevGetObjectProperties", "DevGetObjects", "DevSetObjectProperties",
};
static const char *const win_api_set_names_260[] = {
    "DevCreateObjectQueryEx", "DevCreateObjectQueryFromIdEx", "DevCreateObjectQueryFromIdsEx", "DevGetObjectPropertiesEx", "DevGetObjectsEx",
};
static const char *const win_api_set_names_261[] = {
    "SwDeviceClose", "SwDeviceCreate", "SwDeviceInterfacePropertySet", "SwDeviceInterfaceRegister", "SwDeviceInterfaceSetState",
    "SwDevicePropertySet", "SwMemFree",
};
static const char *const win_api_set_names_262[] = {
    "SwDeviceGetLifetime", "SwDeviceSetLifetime",
};
static const char *const win_api_set_names_263[] = {
    "AccessCheck", "AccessCheckAndAuditAlarmW", "AccessCheckByType", "AccessCheckByTypeAndAuditAlarmW", "AccessCheckByTypeResultList",
    "AccessCheckByTypeResultListAndAuditAlarmByHandleW", "AccessCheckByTypeResultListAndAuditAlarmW", "AddAccessAllowedAce", "AddAccessAllowedAceEx",
    "AddAccessAllowedObjectAce", "AddAccessDeniedAce", "AddAccessDeniedAceEx", "AddAccessDeniedObjectAce", "AddAce", "AddAuditAccessAce",
    "AddAuditAccessAceEx", "AddAuditAccessObjectAce", "AddMandatoryAce", "AdjustTokenGroups", "AdjustTokenPrivileges", "AllocateAndInitializeSid",
    "AllocateLocallyUniqueId", "AreAllAccessesGranted", "AreAnyAccessesGranted", "CheckTokenMembership", "ConvertToAutoInheritPrivateObjectSecurity",
    "CopySid", "CreatePrivateObjectSecurity", "CreatePrivateObjectSecurityEx", "CreatePrivateObjectSecurityWithMultipleInheritance",
    "CreateProcessAsUserW", "CreateRestrictedToken", "CreateWellKnownSid", "DeleteAce", "DestroyPrivateObjectSecurity", "DuplicateToken",
    "DuplicateTokenEx", "EqualDomainSid", "EqualPrefixSid", "EqualSid", "EventActivityIdControl", "EventEnabled", "EventProviderEnabled",
    "EventRegister", "EventUnregister", "EventWrite", "EventWriteEx", "EventWriteString", "EventWriteTransfer", "FindFirstFreeAce", "FreeSid",
    "GetAce", "GetAclInformation", "GetFileSecurityW", "GetKernelObjectSecurity", "GetLengthSid", "GetPrivateObjectSecurity",
    "GetSecurityDescriptorControl", "GetSecurityDescriptorDacl", "GetSecurityDescriptorGroup", "GetSecurityDescriptorLength",
    "GetSecurityDescriptorOwner", "GetSecurityDescriptorRMControl", "GetSecurityDescriptorSacl", "GetSidIdentifierAuthority", "GetSidLengthRequired",
    "GetSidSubAuthority", "GetSidSubAuthorityCount", "GetTokenInformation", "GetTraceEnableFlags", "GetTraceEnableLevel", "GetTraceLoggerHandle",
    "GetWindowsAccountDomainSid", "ImpersonateAnonymousToken", "ImpersonateLoggedOnUser", "ImpersonateNamedPipeClient", "ImpersonateSelf",
    "InitializeAcl", "InitializeSecurityDescriptor", "InitializeSid", "IsTokenRestricted", "IsValidAcl", "IsValidSecurityDescriptor", "IsValidSid",
    "IsWellKnownSid", "MakeAbsoluteSD", "MakeSelfRelativeSD", "MapGenericMask", "ObjectCloseAuditAlarmW", "ObjectDeleteAuditAlarmW",
    "ObjectOpenAuditAlarmW", "ObjectPrivilegeAuditAlarmW", "OpenProcessToken", "OpenThreadToken", "PrivilegeCheck", "PrivilegedServiceAuditAlarmW",
    "QuerySecurityAccessMask", "RegCloseKey", "RegCopyTreeW", "RegCreateKeyExA", "RegCreateKeyExW", "RegDeleteKeyExA", "RegDeleteKeyExW",
    "RegDeleteTreeA", "RegDeleteTreeW", "RegDeleteValueA", "RegDeleteValueW", "RegDisablePredefinedCacheEx", "RegEnumKeyExA", "RegEnumKeyExW",
    "RegEnumValueA", "RegEnumValueW", "RegFlushKey", "RegGetKeySecurity", "RegGetValueA", "RegGetValueW", "RegLoadAppKeyA", "RegLoadAppKeyW",
    "RegLoadKeyA", "RegLoadKeyW", "RegLoadMUIStringA", "RegLoadMUIStringW", "RegNotifyChangeKeyValue", "RegOpenCurrentUser", "RegOpenKeyExA",
    "RegOpenKeyExW", "RegOpenUserClassesRoot", "RegQueryInfoKeyA", "RegQueryInfoKeyW", "RegQueryValueExA", "RegQueryValueExW", "RegRestoreKeyA",
    "RegRestoreKeyW", "RegSaveKeyExA", "RegSaveKeyExW", "RegSetKeySecurity", "RegSetValueExA", "RegSetValueExW", "RegUnLoadKeyA", "RegUnLoadKeyW",
    "RegisterTraceGuidsW", "RevertToSelf", "SetAclInformation", "SetFileSecurityW", "SetKernelObjectSecurity", "SetPrivateObjectSecurity",
    "SetPrivateObjectSecurityEx", "SetSecurityAccessMask", "SetSecurityDescriptorControl", "SetSecurityDescriptorDacl", "SetSecurityDescriptorGroup",
    "SetSecurityDescriptorOwner", "SetSecurityDescriptorRMControl", "SetSecurityDescriptorSacl", "SetThreadToken", "SetTokenInformation",
    "TraceEvent", "TraceMessage", "TraceMessageVa", "UnregisterTraceGuids",
};
static const char *const win_api_set_names_264[] = {
    "ChangeServiceConfig2A", "ChangeServiceConfig2W", "ChangeServiceConfigA", "ChangeServiceConfigW", "CloseServiceHandle", "CloseTrace",
    "ControlService", "ControlServiceExA", "ControlServiceExW", "ControlTraceA", "ControlTraceW",
    "ConvertSecurityDescriptorToStringSecurityDescriptorW", "ConvertSidToStringSidW", "ConvertStringSecurityDescriptorToSecurityDescriptorW",
    "ConvertStringSidToSidW", "CreateServiceA", "CreateServiceW", "CredDeleteA", "CredDeleteW", "CredEnumerateA", "CredEnumerateW",
    "CredFindBestCredentialA", "CredFindBestCredentialW", "CredFree", "CredGetSessionTypes", "CredGetTargetInfoA", "CredGetTargetInfoW",
    "CredIsMarshaledCredentialW", "CredIsProtectedA", "CredIsProtectedW", "CredMarshalCredentialA", "CredMarshalCredentialW", "CredProtectA",
    "CredProtectW", "CredReadA", "CredReadDomainCredentialsA", "CredReadDomainCredentialsW", "CredReadW", "CredUnmarshalCredentialA",
    "CredUnmarshalCredentialW", "CredUnprotectA", "CredUnprotectW", "CredWriteA", "CredWriteDomainCredentialsA", "CredWriteDomainCredentialsW",
    "CredWriteW", "DeleteService", "EnableTraceEx2", "EnumDependentServicesW", "EnumServicesStatusExW", "EnumerateTraceGuidsEx", "EventAccessControl",
    "EventAccessQuery", "EventAccessRemove", "NotifyServiceStatusChangeA", "NotifyServiceStatusChangeW", "OpenSCManagerA", "OpenSCManagerW",
    "OpenServiceA", "OpenServiceW", "OpenTraceW", "ProcessTrace", "QueryAllTracesA", "QueryAllTracesW", "QueryServiceConfig2A",
    "QueryServiceConfig2W", "QueryServiceConfigA", "QueryServiceConfigW", "QueryServiceObjectSecurity", "QueryServiceStatus", "QueryServiceStatusEx",
    "RegisterServiceCtrlHandlerA", "RegisterServiceCtrlHandlerExA", "RegisterServiceCtrlHandlerExW", "RegisterServiceCtrlHandlerW",
    "RegisterTraceGuidsA", "RemoveTraceCallback", "SetServiceObjectSecurity", "SetServiceStatus", "SetTraceCallback", "StartServiceA",
    "StartServiceCtrlDispatcherA", "StartServiceCtrlDispatcherW", "StartServiceW", "StartTraceA", "StartTraceW", "StopTraceW", "TraceSetInformation",
};
static const char *const win_api_set_names_265[] = {
    "IdnToAscii", "IdnToUnicode",
};
static const char *const win_api_set_names_266[] = {
    "CLSIDFromProgID", "CLSIDFromString", "CoAddRefServerProcess", "CoCancelCall", "CoCopyProxy", "CoCreateFreeThreadedMarshaler", "CoCreateGuid",
    "CoCreateInstance", "CoCreateInstanceEx", "CoDisableCallCancellation", "CoDisconnectContext", "CoDisconnectObject", "CoEnableCallCancellation",
    "CoFreeUnusedLibraries", "CoFreeUnusedLibrariesEx", "CoGetApartmentType", "CoGetCallContext", "CoGetCallerTID", "CoGetCancelObject",
    "CoGetClassObject", "CoGetContextToken", "CoGetCurrentLogicalThreadId", "CoGetCurrentProcess", "CoGetDefaultContext",
    "CoGetInterfaceAndReleaseStream", "CoGetMalloc", "CoGetMarshalSizeMax", "CoGetObjectContext", "CoGetPSClsid", "CoGetStandardMarshal",
    "CoGetStdMarshalEx", "CoGetTreatAsClass", "CoImpersonateClient", "CoInitializeEx", "CoInitializeSecurity", "CoInvalidateRemoteMachineBindings",
    "CoIsHandlerConnected", "CoLockObjectExternal", "CoMarshalHresult", "CoMarshalInterThreadInterfaceInStream", "CoMarshalInterface",
    "CoQueryAuthenticationServices", "CoQueryClientBlanket", "CoQueryProxyBlanket", "CoRegisterClassObject", "CoRegisterInitializeSpy",
    "CoRegisterMessageFilter", "CoRegisterPSClsid", "CoRegisterSurrogate", "CoReleaseMarshalData", "CoReleaseServerProcess", "CoResumeClassObjects",
    "CoRevertToSelf", "CoRevokeClassObject", "CoRevokeInitializeSpy", "CoSetCancelObject", "CoSetProxyBlanket", "CoSuspendClassObjects",
    "CoSwitchCallContext", "CoTaskMemAlloc", "CoTaskMemFree", "CoTaskMemRealloc", "CoTestCancel", "CoUninitialize", "CoUnmarshalHresult",
    "CoUnmarshalInterface", "CoWaitForMultipleHandles", "CreateErrorInfo", "CreateStreamOnHGlobal", "FreePropVariantArray", "GetErrorInfo",
    "GetHGlobalFromStream", "IIDFromString", "ProgIDFromCLSID", "PropVariantClear", "PropVariantCopy", "SetErrorInfo", "StringFromCLSID",
    "StringFromGUID2", "StringFromIID",
};
static const char *const win_api_set_names_267[] = {
    "CommandLineToArgvW", "GetCurrentProcessExplicitAppUserModelID", "SetCurrentProcessExplicitAppUserModelID",
};
static const char *const win_api_set_names_268[] = {
    "GetAcceptLanguagesW", "HashData", "IsCharSpaceA", "IsCharSpaceW", "IsInternetESCEnabled", "ParseURLW", "PathAddBackslashA", "PathAddBackslashW",
    "PathAddExtensionA", "PathAddExtensionW", "PathAppendA", "PathAppendW", "PathCanonicalizeA", "PathCanonicalizeW", "PathCombineA", "PathCombineW",
    "PathCommonPrefixA", "PathCommonPrefixW", "PathCreateFromUrlAlloc", "PathCreateFromUrlW", "PathFileExistsA", "PathFileExistsW",
    "PathFindExtensionA", "PathFindExtensionW", "PathFindFileNameA", "PathFindFileNameW", "PathFindNextComponentA", "PathFindNextComponentW",
    "PathGetArgsA", "PathGetArgsW", "PathGetCharTypeA", "PathGetCharTypeW", "PathGetDriveNumberA", "PathGetDriveNumberW", "PathIsFileSpecA",
    "PathIsFileSpecW", "PathIsLFNFileSpecA", "PathIsLFNFileSpecW", "PathIsPrefixA", "PathIsPrefixW", "PathIsRelativeA", "PathIsRelativeW",
    "PathIsRootA", "PathIsRootW", "PathIsSameRootA", "PathIsSameRootW", "PathIsUNCA", "PathIsUNCServerA", "PathIsUNCServerShareA",
    "PathIsUNCServerShareW", "PathIsUNCServerW", "PathIsUNCW", "PathIsURLW", "PathMatchSpecA", "PathMatchSpecExA", "PathMatchSpecExW",
    "PathMatchSpecW", "PathParseIconLocationA", "PathParseIconLocationW", "PathQuoteSpacesA", "PathQuoteSpacesW", "PathRelativePathToA",
    "PathRelativePathToW", "PathRemoveBackslashA", "PathRemoveBackslashW", "PathRemoveBlanksA", "PathRemoveBlanksW", "PathRemoveExtensionA",
    "PathRemoveExtensionW", "PathRemoveFileSpecA", "PathRemoveFileSpecW", "PathRenameExtensionA", "PathRenameExtensionW", "PathSearchAndQualifyA",
    "PathSearchAndQualifyW", "PathSkipRootA", "PathSkipRootW", "PathStripPathA", "PathStripPathW", "PathStripToRootA", "PathStripToRootW",
    "PathUnExpandEnvStringsA", "PathUnExpandEnvStringsW", "PathUnquoteSpacesA", "PathUnquoteSpacesW", "QISearch", "SHLoadIndirectString",
    "SHRegCloseUSKey", "SHRegDeleteUSValueA", "SHRegDeleteUSValueW", "SHRegEnumUSKeyA", "SHRegEnumUSKeyW", "SHRegGetBoolUSValueA",
    "SHRegGetBoolUSValueW", "SHRegGetUSValueA", "SHRegGetUSValueW", "SHRegOpenUSKeyA", "SHRegOpenUSKeyW", "SHRegQueryUSValueA", "SHRegQueryUSValueW",
    "SHRegSetUSValueA", "SHRegSetUSValueW", "StrCSpnA", "StrCSpnIA", "StrCSpnIW", "StrCSpnW", "StrCatBuffA", "StrCatBuffW", "StrCatChainW", "StrChrA",
    "StrChrIA", "StrChrIW", "StrChrNIW", "StrChrNW", "StrChrW", "StrCmpCA", "StrCmpCW", "StrCmpICA", "StrCmpICW", "StrCmpIW", "StrCmpLogicalW",
    "StrCmpNA", "StrCmpNCA", "StrCmpNCW", "StrCmpNIA", "StrCmpNICA", "StrCmpNICW", "StrCmpNIW", "StrCmpNW", "StrCmpW", "StrCpyNW", "StrDupA",
    "StrDupW", "StrIsIntlEqualA", "StrIsIntlEqualW", "StrPBrkA", "StrPBrkW", "StrRChrA", "StrRChrIA", "StrRChrIW", "StrRChrW", "StrRStrIA",
    "StrRStrIW", "StrSpnA", "StrSpnW", "StrStrA", "StrStrIA", "StrStrIW", "StrStrNIW", "StrStrNW", "StrStrW", "StrToInt64ExA", "StrToInt64ExW",
    "StrToIntA", "StrToIntExA", "StrToIntExW", "StrToIntW", "StrTrimA", "StrTrimW", "UrlApplySchemeW", "UrlCanonicalizeW", "UrlCombineA",
    "UrlCombineW", "UrlCreateFromPathW", "UrlEscapeW", "UrlFixupW", "UrlGetLocationW", "UrlGetPartW", "UrlIsW", "UrlUnescapeA", "UrlUnescapeW",
};
static const char *const win_api_set_names_269[] = {
    "IStream_Copy", "IStream_Read", "IStream_ReadStr", "IStream_Reset", "IStream_Size", "IStream_Write", "IStream_WriteStr", "IUnknown_AtomicRelease",
    "IUnknown_GetSite", "IUnknown_QueryService", "IUnknown_Set", "IUnknown_SetSite", "IsOS", "SHAnsiToAnsi", "SHAnsiToUnicode", "SHCopyKeyA",
    "SHCopyKeyW", "SHCreateMemStream", "SHCreateStreamOnFileA", "SHCreateStreamOnFileEx", "SHCreateStreamOnFileW", "SHCreateThread",
    "SHCreateThreadRef", "SHCreateThreadWithHandle", "SHDeleteEmptyKeyA", "SHDeleteEmptyKeyW", "SHDeleteKeyA", "SHDeleteKeyW", "SHDeleteValueA",
    "SHDeleteValueW", "SHEnumKeyExA", "SHEnumKeyExW", "SHEnumValueA", "SHEnumValueW", "SHGetThreadRef", "SHGetValueA", "SHGetValueW",
    "SHOpenRegStream2A", "SHOpenRegStream2W", "SHOpenRegStreamA", "SHOpenRegStreamW", "SHQueryInfoKeyA", "SHQueryInfoKeyW", "SHQueryValueExA",
    "SHQueryValueExW", "SHRegDuplicateHKey", "SHRegGetIntW", "SHRegGetPathA", "SHRegGetPathW", "SHRegGetValueA", "SHRegGetValueW", "SHRegSetPathA",
    "SHRegSetPathW", "SHReleaseThreadRef", "SHSetThreadRef", "SHSetValueA", "SHSetValueW", "SHStrDupA", "SHStrDupW", "SHUnicodeToAnsi",
    "SHUnicodeToUnicode",
};
static const char *const win_api_set_names_270[] = {
    "CharLowerA", "CharLowerBuffA", "CharLowerBuffW", "CharLowerW", "CharNextA", "CharNextExA", "CharNextW", "CharPrevA", "CharPrevExA", "CharPrevW",
    "CharUpperA", "CharUpperBuffA", "CharUpperBuffW", "CharUpperW", "IsCharAlphaA", "IsCharAlphaNumericA", "IsCharAlphaNumericW", "IsCharAlphaW",
    "IsCharLowerA", "IsCharLowerW", "IsCharUpperA", "IsCharUpperW", "LoadStringA", "LoadStringW",
};
static const char *const win_api_set_names_271[] = {
    "GetFileVersionInfoExW", "GetFileVersionInfoSizeExW", "VerFindFileA", "VerFindFileW", "VerQueryValueA", "VerQueryValueW",
};
static const char *const win_api_set_names_272[] = {
    "D3DKMTAcquireKeyedMutex", "D3DKMTAcquireKeyedMutex2", "D3DKMTCacheHybridQueryValue", "D3DKMTCheckExclusiveOwnership",
    "D3DKMTCheckMonitorPowerState", "D3DKMTCheckOcclusion", "D3DKMTCheckSharedResourceAccess", "D3DKMTCheckVidPnExclusiveOwnership",
    "D3DKMTCloseAdapter", "D3DKMTConfigureSharedResource", "D3DKMTCreateAllocation", "D3DKMTCreateAllocation2", "D3DKMTCreateContext",
    "D3DKMTCreateDCFromMemory", "D3DKMTCreateDevice", "D3DKMTCreateKeyedMutex", "D3DKMTCreateKeyedMutex2", "D3DKMTCreateOutputDupl",
    "D3DKMTCreateOverlay", "D3DKMTCreateSynchronizationObject", "D3DKMTCreateSynchronizationObject2", "D3DKMTDestroyAllocation",
    "D3DKMTDestroyContext", "D3DKMTDestroyDCFromMemory", "D3DKMTDestroyDevice", "D3DKMTDestroyKeyedMutex", "D3DKMTDestroyOutputDupl",
    "D3DKMTDestroyOverlay", "D3DKMTDestroySynchronizationObject", "D3DKMTEscape", "D3DKMTFlipOverlay", "D3DKMTGetCachedHybridQueryValue",
    "D3DKMTGetContextSchedulingPriority", "D3DKMTGetDeviceState", "D3DKMTGetDisplayModeList", "D3DKMTGetMultisampleMethodList",
    "D3DKMTGetOverlayState", "D3DKMTGetPresentHistory", "D3DKMTGetPresentQueueEvent", "D3DKMTGetProcessSchedulingPriorityClass",
    "D3DKMTGetRuntimeData", "D3DKMTGetScanLine", "D3DKMTGetSharedPrimaryHandle", "D3DKMTGetSharedResourceAdapterLuid", "D3DKMTInvalidateActiveVidPn",
    "D3DKMTLock", "D3DKMTOfferAllocations", "D3DKMTOpenAdapterFromDeviceName", "D3DKMTOpenAdapterFromGdiDisplayName", "D3DKMTOpenAdapterFromHdc",
    "D3DKMTOpenKeyedMutex", "D3DKMTOpenKeyedMutex2", "D3DKMTOpenNtHandleFromName", "D3DKMTOpenResource", "D3DKMTOpenResource2",
    "D3DKMTOpenResourceFromNtHandle", "D3DKMTOpenSyncObjectFromNtHandle", "D3DKMTOpenSynchronizationObject", "D3DKMTOutputDuplGetFrameInfo",
    "D3DKMTOutputDuplGetMetaData", "D3DKMTOutputDuplGetPointerShapeData", "D3DKMTOutputDuplPresent", "D3DKMTOutputDuplReleaseFrame",
    "D3DKMTPollDisplayChildren", "D3DKMTPresent", "D3DKMTQueryAdapterInfo", "D3DKMTQueryAllocationResidency",
    "D3DKMTQueryRemoteVidPnSourceFromGdiDisplayName", "D3DKMTQueryResourceInfo", "D3DKMTQueryResourceInfoFromNtHandle", "D3DKMTQueryStatistics",
    "D3DKMTReclaimAllocations", "D3DKMTReleaseKeyedMutex", "D3DKMTReleaseKeyedMutex2", "D3DKMTReleaseProcessVidPnSourceOwners", "D3DKMTRender",
    "D3DKMTSetAllocationPriority", "D3DKMTSetContextSchedulingPriority", "D3DKMTSetDisplayMode", "D3DKMTSetDisplayPrivateDriverFormat",
    "D3DKMTSetGammaRamp", "D3DKMTSetProcessSchedulingPriorityClass", "D3DKMTSetQueuedLimit", "D3DKMTSetStereoEnabled", "D3DKMTSetVidPnSourceOwner",
    "D3DKMTShareObjects", "D3DKMTSharedPrimaryLockNotification", "D3DKMTSharedPrimaryUnLockNotification", "D3DKMTSignalSynchronizationObject",
    "D3DKMTSignalSynchronizationObject2", "D3DKMTUnlock", "D3DKMTUpdateOverlay", "D3DKMTWaitForIdle", "D3DKMTWaitForSynchronizationObject",
    "D3DKMTWaitForSynchronizationObject2", "D3DKMTWaitForVerticalBlankEvent", "GdiEntry13",
};
static const char *const win_api_set_names_273[] = {
    "D3DKMTAdjustFullscreenGamma", "D3DKMTChangeVideoMemoryReservation", "D3DKMTCheckMultiPlaneOverlaySupport2", "D3DKMTCreateContextVirtual",
    "D3DKMTCreatePagingQueue", "D3DKMTDestroyAllocation2", "D3DKMTDestroyPagingQueue", "D3DKMTEvict", "D3DKMTFlushHeapTransitions",
    "D3DKMTFreeGpuVirtualAddress", "D3DKMTGetResourcePresentPrivateDriverData", "D3DKMTInvalidateCache", "D3DKMTLock2", "D3DKMTMakeResident",
    "D3DKMTMapGpuVirtualAddress", "D3DKMTMarkDeviceAsError", "D3DKMTNetDispGetNextChunkInfo", "D3DKMTNetDispQueryMiracastDisplayDeviceStatus",
    "D3DKMTNetDispQueryMiracastDisplayDeviceSupport", "D3DKMTNetDispStartMiracastDisplayDevice2", "D3DKMTNetDispStartMiracastDisplayDeviceEx",
    "D3DKMTNetDispStopMiracastDisplayDevice", "D3DKMTOpenAdapterFromLuid", "D3DKMTOpenSyncObjectFromNtHandle2",
    "D3DKMTOpenSyncObjectNtHandleFromName", "D3DKMTPresentMultiPlaneOverlay2", "D3DKMTQueryClockCalibration", "D3DKMTQueryVidPnExclusiveOwnership",
    "D3DKMTQueryVideoMemoryInfo", "D3DKMTReclaimAllocations2", "D3DKMTRegisterTrimNotification", "D3DKMTReserveGpuVirtualAddress",
    "D3DKMTSetHwProtectionTeardownRecovery", "D3DKMTSetStablePowerState", "D3DKMTSetVidPnSourceHwProtection",
    "D3DKMTSignalSynchronizationObjectFromCpu", "D3DKMTSignalSynchronizationObjectFromGpu", "D3DKMTSignalSynchronizationObjectFromGpu2",
    "D3DKMTSubmitCommand", "D3DKMTUnlock2", "D3DKMTUnregisterTrimNotification", "D3DKMTUpdateAllocationProperty", "D3DKMTUpdateGpuVirtualAddress",
    "D3DKMTWaitForSynchronizationObjectFromCpu", "D3DKMTWaitForSynchronizationObjectFromGpu",
};
static const char *const win_api_set_names_274[] = {
    "D3DKMTAbandonSwapChain", "D3DKMTAcquireSwapChain", "D3DKMTCheckMultiPlaneOverlaySupport3", "D3DKMTCreateHwContext", "D3DKMTCreateHwQueue",
    "D3DKMTCreateSwapChain", "D3DKMTDestroyHwContext", "D3DKMTDestroyHwQueue", "D3DKMTEnumAdapters2", "D3DKMTGetSetSwapChainMetadata",
    "D3DKMTOpenSwapChain", "D3DKMTPresentMultiPlaneOverlay3", "D3DKMTQueryFSEBlock", "D3DKMTQueryProcessOfferInfo", "D3DKMTReleaseSwapChain",
    "D3DKMTSetDodIndirectSwapchain", "D3DKMTSetFSEBlock", "D3DKMTSubmitCommandToHwQueue", "D3DKMTSubmitSignalSyncObjectsToHwQueue",
    "D3DKMTSubmitWaitForSyncObjectsToHwQueue", "D3DKMTTrimProcessCommitment",
};
static const char *const win_api_set_names_275[] = {
    "D3DKMTGetAllocationPriority", "D3DKMTGetDWMVerticalBlankEvent", "D3DKMTGetMemoryBudgetTarget", "D3DKMTGetMultiPlaneOverlayCaps",
    "D3DKMTGetPostCompositionCaps", "D3DKMTGetProcessSchedulingPriorityBand", "D3DKMTGetYieldPercentage", "D3DKMTSetMemoryBudgetTarget",
    "D3DKMTSetProcessSchedulingPriorityBand", "D3DKMTSetSyncRefreshCountWaitTarget", "D3DKMTSetVidPnSourceOwner1", "D3DKMTSetYieldPercentage",
    "D3DKMTWaitForVerticalBlankEvent2",
};
static const char *const win_api_set_names_276[] = {
    "D3DKMTAddSurfaceToSwapChain", "D3DKMTCreateBundleObject", "D3DKMTCreateProtectedSession", "D3DKMTCreateTrackedWorkload", "D3DKMTDDisplayEnum",
    "D3DKMTDestroyProtectedSession", "D3DKMTDestroyTrackedWorkload", "D3DKMTDispMgrCreate", "D3DKMTDispMgrSourceOperation",
    "D3DKMTDispMgrTargetOperation", "D3DKMTExtractBundleObject", "D3DKMTGetAvailableTrackedWorkloadIndex", "D3DKMTGetProcessDeviceRemovalSupport",
    "D3DKMTGetProcessList", "D3DKMTGetTrackedWorkloadStatistics", "D3DKMTOpenBundleObjectNtHandleFromName", "D3DKMTOpenKeyedMutexFromNtHandle",
    "D3DKMTOpenProtectedSessionFromNtHandle", "D3DKMTOutputDuplPresentToHwQueue", "D3DKMTPresentRedirected",
    "D3DKMTQueryProtectedSessionInfoFromNtHandle", "D3DKMTQueryProtectedSessionStatus", "D3DKMTRegisterVailProcess",
    "D3DKMTRemoveSurfaceFromSwapChain", "D3DKMTResetTrackedWorkloadStatistics", "D3DKMTSetContextInProcessSchedulingPriority",
    "D3DKMTSetMonitorColorSpaceTransform", "D3DKMTSetProcessDeviceRemovalSupport", "D3DKMTSetVidPnSourceOwner2", "D3DKMTSubmitPresentBltToHwQueue",
    "D3DKMTSubmitPresentToHwQueue", "D3DKMTUnOrderedPresentSwapChain", "D3DKMTUpdateTrackedWorkload", "D3DKMTVailConnect", "D3DKMTVailDisconnect",
    "D3DKMTVailPromoteCompositionSurface",
};
static const char *const win_api_set_names_277[] = {
    "D3DKMTDispMgrOperation",
};
static const char *const win_api_set_names_278[] = {
    "D3DKMTDisplayPortOperation", "D3DKMTDuplicateHandle", "D3DKMTEnumAdapters3", "D3DKMTPinResources", "D3DKMTUnpinResources",
};
static const char *const win_api_set_names_279[] = {
    "D3DKMTGetProperties", "D3DKMTGetSwapChainSurfacePhysicalAddress", "D3DKMTSetProperties",
};
static const char *const win_api_set_names_280[] = {
    "D3DKMTDisplayMuxSwitchExecute", "D3DKMTDisplayMuxSwitchFinish", "D3DKMTDisplayMuxSwitchPrepare",
};
static const char *const win_api_set_names_281[] = {
    "D3DKMTDDisplayEnum2",
};
static const char *const win_api_set_names_282[] = {
    "GetTraceEnableFlags", "GetTraceEnableLevel", "GetTraceLoggerHandle", "RegisterTraceGuidsW", "TraceEvent", "TraceMessage", "TraceMessageVa",
    "UnregisterTraceGuids",
};
static const char *const win_api_set_names_283[] = {
    "CloseTrace", "OpenTraceW", "ProcessTrace",
};
static const char *const win_api_set_names_284[] = {
    "QueryTraceProcessingHandle",
};
static const char *const win_api_set_names_285[] = {
    "OpenTraceFromBufferStream", "OpenTraceFromFile", "OpenTraceFromRealTimeLogger", "OpenTraceFromRealTimeLoggerWithAllocationOptions",
    "ProcessTraceAddBufferToBufferStream", "ProcessTraceBufferDecrementReference", "ProcessTraceBufferIncrementReference",
};
static const char *const win_api_set_names_286[] = {
    "ControlTraceW", "EnableTraceEx2", "EnumerateTraceGuidsEx", "EventAccessControl", "EventAccessQuery", "EventAccessRemove", "QueryAllTracesW",
    "StartTraceW", "StopTraceW", "TraceQueryInformation", "TraceSetInformation",
};
static const char *const win_api_set_names_287[] = {
    "TraceConfigureLastBranchRecord",
};
static const char *const win_api_set_names_288[] = {
    "ControlTraceA", "EnableTrace", "EnableTraceEx", "EnumerateTraceGuids", "FlushTraceA", "FlushTraceW", "OpenTraceA", "QueryAllTracesA",
    "QueryTraceA", "QueryTraceW", "StartTraceA", "StopTraceA", "UpdateTraceA", "UpdateTraceW",
};
static const char *const win_api_set_names_289[] = {
    "RegisterTraceGuidsA", "RemoveTraceCallback", "SetTraceCallback",
};
static const char *const win_api_set_names_290[] = {
    "EventActivityIdControl", "EventEnabled", "EventProviderEnabled", "EventRegister", "EventSetInformation", "EventUnregister", "EventWrite",
    "EventWriteEx", "EventWriteString", "EventWriteTransfer",
};
static const char *const win_api_set_names_291[] = {
    "TdhEnumerateManifestProviderEvents", "TdhEnumerateProviderFieldInformation", "TdhEnumerateProviders", "TdhFormatProperty",
    "TdhGetEventInformation", "TdhGetEventMapInformation", "TdhGetManifestEventInformation", "TdhGetProperty", "TdhGetPropertySize",
    "TdhLoadManifest", "TdhQueryProviderFieldInformation", "TdhUnloadManifest",
};
static const char *const win_api_set_names_292[] = {
    "TdhLoadManifestFromMemory", "TdhUnloadManifestFromMemory",
};
static const char *const win_api_set_names_293[] = {
    "TdhEnumerateProvidersForDecodingSource",
};
static const char *const win_api_set_names_294[] = {
    "DeregisterEventSource", "GetEventLogInformation", "RegisterEventSourceA", "RegisterEventSourceW", "ReportEventA", "ReportEventW",
};
static const char *const win_api_set_names_295[] = {
    "GetGamingDeviceModelInformation",
};
static const char *const win_api_set_names_296[] = {
    "GetExpandedResourceExclusiveCpuCount", "HasExpandedResources", "ReleaseExclusiveCpuSets",
};
static const char *const win_api_set_names_297[] = {
    "ProcessPendingGameUI", "ShowChangeFriendRelationshipUI", "ShowGameInviteUI", "ShowPlayerPickerUI", "ShowProfileCardUI",
    "ShowTitleAchievementsUI", "TryCancelPendingGameUI",
};
static const char *const win_api_set_names_298[] = {
    "CheckGamingPrivilegeSilently", "CheckGamingPrivilegeWithUI",
};
static const char *const win_api_set_names_299[] = {
    "CheckGamingPrivilegeSilentlyForUser", "CheckGamingPrivilegeWithUIForUser", "ShowChangeFriendRelationshipUIForUser", "ShowGameInviteUIForUser",
    "ShowPlayerPickerUIForUser", "ShowProfileCardUIForUser", "ShowTitleAchievementsUIForUser",
};
static const char *const win_api_set_names_300[] = {
    "ShowGameInviteUIWithContext", "ShowGameInviteUIWithContextForUser",
};
static const char *const win_api_set_names_301[] = {
    "ShowCustomizeUserProfileUI", "ShowCustomizeUserProfileUIForUser", "ShowFindFriendsUI", "ShowFindFriendsUIForUser", "ShowGameInfoUI",
    "ShowGameInfoUIForUser", "ShowUserSettingsUI", "ShowUserSettingsUIForUser",
};
static const char *const win_api_set_names_302[] = {
    "CloseDriver", "DefDriverProc", "DriverCallback", "DrvGetModuleHandle", "GetDriverModuleHandle", "OpenDriver", "SendDriverMessage",
    "mmDrvInstall", "mmioAdvance", "mmioAscend", "mmioClose", "mmioCreateChunk", "mmioDescend", "mmioFlush", "mmioGetInfo", "mmioInstallIOProcA",
    "mmioInstallIOProcW", "mmioOpenA", "mmioOpenW", "mmioRead", "mmioRenameA", "mmioRenameW", "mmioSeek", "mmioSendMessage", "mmioSetBuffer",
    "mmioSetInfo", "mmioStringToFOURCCA", "mmioStringToFOURCCW", "mmioWrite",
};
static const char *const win_api_set_names_303[] = {
    "sndOpenSound",
};
static const char *const win_api_set_names_304[] = {
    "auxGetDevCapsA", "auxGetDevCapsW", "auxGetNumDevs", "auxGetVolume", "auxOutMessage", "auxSetVolume", "midiConnect", "midiDisconnect",
    "midiInAddBuffer", "midiInClose", "midiInGetDevCapsA", "midiInGetDevCapsW", "midiInGetErrorTextA", "midiInGetErrorTextW", "midiInGetID",
    "midiInGetNumDevs", "midiInMessage", "midiInOpen", "midiInPrepareHeader", "midiInReset", "midiInStart", "midiInStop", "midiInUnprepareHeader",
    "midiOutCacheDrumPatches", "midiOutCachePatches", "midiOutClose", "midiOutGetDevCapsA", "midiOutGetDevCapsW", "midiOutGetErrorTextA",
    "midiOutGetErrorTextW", "midiOutGetID", "midiOutGetNumDevs", "midiOutGetVolume", "midiOutLongMsg", "midiOutMessage", "midiOutOpen",
    "midiOutPrepareHeader", "midiOutReset", "midiOutSetVolume", "midiOutShortMsg", "midiOutUnprepareHeader", "midiStreamClose", "midiStreamOpen",
    "midiStreamOut", "midiStreamPause", "midiStreamPosition", "midiStreamProperty", "midiStreamRestart", "midiStreamStop", "mixerClose",
    "mixerGetControlDetailsA", "mixerGetControlDetailsW", "mixerGetDevCapsA", "mixerGetDevCapsW", "mixerGetID", "mixerGetLineControlsA",
    "mixerGetLineControlsW", "mixerGetLineInfoA", "mixerGetLineInfoW", "mixerGetNumDevs", "mixerMessage", "mixerOpen", "mixerSetControlDetails",
    "waveInAddBuffer", "waveInClose", "waveInGetDevCapsA", "waveInGetDevCapsW", "waveInGetErrorTextA", "waveInGetErrorTextW", "waveInGetID",
    "waveInGetNumDevs", "waveInGetPosition", "waveInMessage", "waveInOpen", "waveInPrepareHeader", "waveInReset", "waveInStart", "waveInStop",
    "waveInUnprepareHeader", "waveOutBreakLoop", "waveOutClose", "waveOutGetDevCapsA", "waveOutGetDevCapsW", "waveOutGetErrorTextA",
    "waveOutGetErrorTextW", "waveOutGetID", "waveOutGetNumDevs", "waveOutGetPitch", "waveOutGetPlaybackRate", "waveOutGetPosition",
    "waveOutGetVolume", "waveOutMessage", "waveOutOpen", "waveOutPause", "waveOutPrepareHeader", "waveOutReset", "waveOutRestart", "waveOutSetPitch",
    "waveOutSetPlaybackRate", "waveOutSetVolume", "waveOutUnprepareHeader", "waveOutWrite",
};
static const char *const win_api_set_names_305[] = {
    "timeBeginPeriod", "timeEndPeriod", "timeGetDevCaps", "timeGetSystemTime", "timeGetTime",
};
static const char *const win_api_set_names_306[] = {
    "NetworkIsolationDiagnoseConnectFailureAndGetInfo", "NetworkIsolationEnumAppContainers", "NetworkIsolationFreeAppContainers",
    "NetworkIsolationGetAppContainerConfig", "NetworkIsolationRegisterForAppContainerChanges", "NetworkIsolationSetAppContainerConfig",
    "NetworkIsolationSetupAppContainerBinaries", "NetworkIsolationUnregisterForAppContainerChanges",
};
static const char *const win_api_set_names_307[] = {
    "NetworkIsolationDiagnoseConnectFailure",
};
static const char *const win_api_set_names_308[] = {
    "ChangeDisplaySettingsExW", "DisplayConfigGetDeviceInfo", "DisplayConfigSetDeviceInfo", "EnumDisplayDevicesW", "EnumDisplayMonitors",
    "EnumDisplaySettingsExW", "EnumDisplaySettingsW", "GetDisplayConfigBufferSizes", "GetMonitorInfoW", "GetSystemMetrics", "QueryDisplayConfig",
    "SystemParametersInfoW",
};
static const char *const win_api_set_names_309[] = {
    "OOBEComplete", "RegisterWaitUntilOOBECompleted", "UnregisterWaitUntilOOBECompleted",
};
static const char *const win_api_set_names_310[] = {
    "PerfAddCounters", "PerfCloseQueryHandle", "PerfDeleteCounters", "PerfEnumerateCounterSet", "PerfEnumerateCounterSetInstances",
    "PerfOpenQueryHandle", "PerfQueryCounterData", "PerfQueryCounterInfo", "PerfQueryCounterSetRegistrationInfo",
};
static const char *const win_api_set_names_311[] = {
    "CallNtPowerInformation", "GetPwrCapabilities", "PowerDeterminePlatformRoleEx", "PowerRegisterSuspendResumeNotification",
    "PowerUnregisterSuspendResumeNotification",
};
static const char *const win_api_set_names_312[] = {
    "PowerCloseEnvironmentalMonitor", "PowerCloseLimitsMitigation", "PowerCloseLimitsPolicy", "PowerRegisterEnvironmentalMonitor",
    "PowerRegisterLimitsMitigation", "PowerRegisterLimitsPolicy", "PowerReportLimitsEvent", "PowerUpdateEnvironmentalMonitorState",
    "PowerUpdateEnvironmentalMonitorThresholds", "PowerUpdateLimitsMitigation",
};
static const char *const win_api_set_names_313[] = {
    "PowerGetActiveScheme", "PowerReadACValue", "PowerReadDCValue", "PowerSetActiveScheme", "PowerSettingRegisterNotification",
    "PowerSettingUnregisterNotification", "PowerWriteACValueIndex", "PowerWriteDCValueIndex",
};
static const char *const win_api_set_names_314[] = {
    "PowerRegisterForEffectivePowerModeNotifications", "PowerUnregisterFromEffectivePowerModeNotifications",
};
static const char *const win_api_set_names_315[] = {
    "RoGetMetaDataFile", "RoParseTypeName", "RoResolveNamespace",
};
static const char *const win_api_set_names_316[] = {
    "RoCreateNonAgilePropertySet", "RoCreatePropertySetSerializer", "RoIsApiContractMajorVersionPresent", "RoIsApiContractPresent",
};
static const char *const win_api_set_names_317[] = {
    "OleFlushClipboard", "OleGetClipboard", "OleIsCurrentClipboard", "OleSetClipboard",
};
static const char *const win_api_set_names_318[] = {
    "GetAppContainerNamedObjectPath",
};
static const char *const win_api_set_names_319[] = {
    "AuditComputeEffectivePolicyBySid", "AuditFree", "AuditQuerySystemPolicy", "AuditSetSystemPolicy",
};
static const char *const win_api_set_names_320[] = {
    "AuditEnumerateCategories", "AuditEnumeratePerUserPolicy", "AuditEnumerateSubCategories", "AuditLookupCategoryNameW",
    "AuditLookupSubCategoryNameW", "AuditQueryGlobalSaclW", "AuditQueryPerUserPolicy", "AuditQuerySecurity", "AuditSetGlobalSaclW",
    "AuditSetPerUserPolicy", "AuditSetSecurity",
};
static const char *const win_api_set_names_321[] = {
    "GetFileSecurityA", "SetFileSecurityA",
};
static const char *const win_api_set_names_322[] = {
    "AccessCheck", "AccessCheckAndAuditAlarmW", "AccessCheckByType", "AccessCheckByTypeAndAuditAlarmW", "AccessCheckByTypeResultList",
    "AccessCheckByTypeResultListAndAuditAlarmByHandleW", "AccessCheckByTypeResultListAndAuditAlarmW", "AddAccessAllowedAce", "AddAccessAllowedAceEx",
    "AddAccessAllowedObjectAce", "AddAccessDeniedAce", "AddAccessDeniedAceEx", "AddAccessDeniedObjectAce", "AddAce", "AddAuditAccessAce",
    "AddAuditAccessAceEx", "AddAuditAccessObjectAce", "AddMandatoryAce", "AdjustTokenGroups", "AdjustTokenPrivileges", "AllocateAndInitializeSid",
    "AllocateLocallyUniqueId", "AreAllAccessesGranted", "AreAnyAccessesGranted", "CheckTokenMembership", "ConvertToAutoInheritPrivateObjectSecurity",
    "CopySid", "CreatePrivateObjectSecurity", "CreatePrivateObjectSecurityEx", "CreatePrivateObjectSecurityWithMultipleInheritance",
    "CreateRestrictedToken", "CreateWellKnownSid", "DeleteAce", "DestroyPrivateObjectSecurity", "DuplicateToken", "DuplicateTokenEx",
    "EqualDomainSid", "EqualPrefixSid", "EqualSid", "FindFirstFreeAce", "FreeSid", "GetAce", "GetAclInformation", "GetFileSecurityW",
    "GetKernelObjectSecurity", "GetLengthSid", "GetPrivateObjectSecurity", "GetSecurityDescriptorControl", "GetSecurityDescriptorDacl",
    "GetSecurityDescriptorGroup", "GetSecurityDescriptorLength", "GetSecurityDescriptorOwner", "GetSecurityDescriptorRMControl",
    "GetSecurityDescriptorSacl", "GetSidIdentifierAuthority", "GetSidLengthRequired", "GetSidSubAuthority", "GetSidSubAuthorityCount",
    "GetTokenInformation", "GetWindowsAccountDomainSid", "ImpersonateAnonymousToken", "ImpersonateLoggedOnUser", "ImpersonateSelf", "InitializeAcl",
    "InitializeSecurityDescriptor", "InitializeSid", "IsTokenRestricted", "IsValidAcl", "IsValidRelativeSecurityDescriptor",
    "IsValidSecurityDescriptor", "IsValidSid", "IsWellKnownSid", "MakeAbsoluteSD", "MakeAbsoluteSD2", "MakeSelfRelativeSD", "MapGenericMask",
    "ObjectCloseAuditAlarmW", "ObjectDeleteAuditAlarmW", "ObjectOpenAuditAlarmW", "ObjectPrivilegeAuditAlarmW", "PrivilegeCheck",
    "PrivilegedServiceAuditAlarmW", "QuerySecurityAccessMask", "RevertToSelf", "SetAclInformation", "SetFileSecurityW", "SetKernelObjectSecurity",
    "SetPrivateObjectSecurity", "SetPrivateObjectSecurityEx", "SetSecurityAccessMask", "SetSecurityDescriptorControl", "SetSecurityDescriptorDacl",
    "SetSecurityDescriptorGroup", "SetSecurityDescriptorOwner", "SetSecurityDescriptorRMControl", "SetSecurityDescriptorSacl", "SetTokenInformation",
};
static const char *const win_api_set_names_323[] = {
    "AddResourceAttributeAce", "AddScopedPolicyIDAce", "CheckTokenCapability", "CheckTokenMembershipEx", "GetAppContainerAce",
    "GetCachedSigningLevel", "SetCachedSigningLevel",
};
static const char *const win_api_set_names_324[] = {
    "CveEventWrite",
};
static const char *const win_api_set_names_325[] = {
    "DeriveCapabilitySidsFromName",
};
static const char *const win_api_set_names_326[] = {
    "CreateProcessWithLogonW", "CreateProcessWithTokenW",
};
static const char *const win_api_set_names_327[] = {
    "CredDeleteA", "CredDeleteW", "CredEnumerateA", "CredEnumerateW", "CredFindBestCredentialA", "CredFindBestCredentialW", "CredFree",
    "CredGetSessionTypes", "CredGetTargetInfoA", "CredGetTargetInfoW", "CredIsMarshaledCredentialW", "CredIsProtectedA", "CredIsProtectedW",
    "CredMarshalCredentialA", "CredMarshalCredentialW", "CredProtectA", "CredProtectW", "CredReadA", "CredReadDomainCredentialsA",
    "CredReadDomainCredentialsW", "CredReadW", "CredUnmarshalCredentialA", "CredUnmarshalCredentialW", "CredUnprotectA", "CredUnprotectW",
    "CredWriteA", "CredWriteDomainCredentialsA", "CredWriteDomainCredentialsW", "CredWriteW",
};
static const char *const win_api_set_names_328[] = {
    "CryptAcquireContextA", "CryptAcquireContextW", "CryptContextAddRef", "CryptCreateHash", "CryptDecrypt", "CryptDeriveKey", "CryptDestroyHash",
    "CryptDestroyKey", "CryptDuplicateHash", "CryptDuplicateKey", "CryptEncrypt", "CryptEnumProviderTypesA", "CryptEnumProviderTypesW",
    "CryptEnumProvidersA", "CryptEnumProvidersW", "CryptExportKey", "CryptGenKey", "CryptGenRandom", "CryptGetDefaultProviderA",
    "CryptGetDefaultProviderW", "CryptGetHashParam", "CryptGetKeyParam", "CryptGetProvParam", "CryptGetUserKey", "CryptHashData",
    "CryptHashSessionKey", "CryptImportKey", "CryptReleaseContext", "CryptSetHashParam", "CryptSetKeyParam", "CryptSetProvParam", "CryptSetProviderA",
    "CryptSetProviderExA", "CryptSetProviderExW", "CryptSetProviderW", "CryptSignHashA", "CryptSignHashW", "CryptVerifySignatureA",
    "CryptVerifySignatureW",
};
static const char *const win_api_set_names_329[] = {
    "IsProcessInIsolatedContainer",
};
static const char *const win_api_set_names_330[] = {
    "IsProcessInWDAGContainer",
};
static const char *const win_api_set_names_331[] = {
    "LogonUserExW",
};
static const char *const win_api_set_names_332[] = {
    "LogonUserA", "LogonUserExA", "LogonUserW",
};
static const char *const win_api_set_names_333[] = {
    "LookupAccountNameA", "LookupAccountSidA", "LookupPrivilegeDisplayNameA", "LookupPrivilegeNameA", "LookupPrivilegeValueA",
};
static const char *const win_api_set_names_334[] = {
    "LookupAccountNameW", "LookupAccountSidW", "LookupPrivilegeDisplayNameW", "LookupPrivilegeNameW", "LookupPrivilegeValueW",
    "LsaEnumerateTrustedDomains",
};
static const char *const win_api_set_names_335[] = {
    "LsaManageSidNameMapping",
};
static const char *const win_api_set_names_336[] = {
    "LsaAddAccountRights", "LsaClose", "LsaCreateSecret", "LsaEnumerateAccountRights", "LsaEnumerateAccountsWithUserRight", "LsaFreeMemory",
    "LsaICLookupNames", "LsaICLookupNamesWithCreds", "LsaICLookupSids", "LsaICLookupSidsWithCreds", "LsaLookupNames2", "LsaLookupSids",
    "LsaLookupSids2", "LsaOpenPolicy", "LsaOpenSecret", "LsaQueryInformationPolicy", "LsaQuerySecret", "LsaRemoveAccountRights",
    "LsaRetrievePrivateData", "LsaSetInformationPolicy", "LsaSetSecret", "LsaStorePrivateData",
};
static const char *const win_api_set_names_337[] = {
    "GetExplicitEntriesFromAclA", "GetNamedSecurityInfoA", "SetEntriesInAclA", "SetNamedSecurityInfoA",
};
static const char *const win_api_set_names_338[] = {
    "GetExplicitEntriesFromAclW", "GetNamedSecurityInfoW", "GetSecurityInfo", "SetEntriesInAclW", "SetNamedSecurityInfoW", "SetSecurityInfo",
};
static const char *const win_api_set_names_339[] = {
    "ConvertSidToStringSidA", "ConvertStringSidToSidA",
};
static const char *const win_api_set_names_340[] = {
    "ConvertSecurityDescriptorToStringSecurityDescriptorW", "ConvertSidToStringSidW", "ConvertStringSecurityDescriptorToSecurityDescriptorW",
    "ConvertStringSidToSidW",
};
static const char *const win_api_set_names_341[] = {
    "SystemFunction036", "SystemFunction040", "SystemFunction041",
};
static const char *const win_api_set_names_342[] = {
    "BuildImpersonateTrusteeW", "BuildSecurityDescriptorW", "BuildTrusteeWithObjectsAndSidW", "BuildTrusteeWithSidW",
};
static const char *const win_api_set_names_343[] = {
    "BuildExplicitAccessWithNameW", "BuildTrusteeWithNameW", "GetAuditedPermissionsFromAclW", "GetEffectiveRightsFromAclW",
};
static const char *const win_api_set_names_344[] = {
    "BuildExplicitAccessWithNameA", "BuildImpersonateTrusteeA", "BuildSecurityDescriptorA", "BuildTrusteeWithNameA", "BuildTrusteeWithObjectsAndSidA",
    "BuildTrusteeWithSidA", "GetAuditedPermissionsFromAclA", "GetEffectiveRightsFromAclA",
};
static const char *const win_api_set_names_345[] = {
    "EnumServicesStatusA", "EnumServicesStatusExA", "GetServiceDisplayNameA", "GetServiceKeyNameA",
};
static const char *const win_api_set_names_346[] = {
    "EnumDependentServicesA",
};
static const char *const win_api_set_names_347[] = {
    "RegisterServiceCtrlHandlerExW", "SetServiceStatus", "StartServiceCtrlDispatcherW",
};
static const char *const win_api_set_names_348[] = {
    "EnumDependentServicesW", "EnumServicesStatusExW", "QueryServiceDynamicInformation",
};
static const char *const win_api_set_names_349[] = {
    "GetServiceDisplayNameW", "GetServiceKeyNameW",
};
static const char *const win_api_set_names_350[] = {
    "GetServiceRegistryStateKey",
};
static const char *const win_api_set_names_351[] = {
    "GetServiceDirectory",
};
static const char *const win_api_set_names_352[] = {
    "GetSharedServiceDirectory", "GetSharedServiceRegistryStateKey",
};
static const char *const win_api_set_names_353[] = {
    "EnumServicesStatusW",
};
static const char *const win_api_set_names_354[] = {
    "CloseServiceHandle", "ControlServiceExW", "CreateServiceW", "DeleteService", "OpenSCManagerW", "OpenServiceW", "StartServiceW",
};
static const char *const win_api_set_names_355[] = {
    "ChangeServiceConfig2W", "ChangeServiceConfigW", "NotifyServiceStatusChangeW", "QueryServiceConfig2W", "QueryServiceConfigW",
    "QueryServiceObjectSecurity", "QueryServiceStatusEx", "SetServiceObjectSecurity",
};
static const char *const win_api_set_names_356[] = {
    "I_QueryTagInformation", "I_ScBroadcastServiceControlMessage", "I_ScIsSecurityProcess", "I_ScPnPGetServiceName", "I_ScQueryServiceConfig",
    "I_ScRegisterDeviceNotification", "I_ScRpcBindA", "I_ScRpcBindW", "I_ScSendPnPMessage", "I_ScSendTSMessage", "I_ScSetServiceBitsA",
    "I_ScSetServiceBitsW", "I_ScUnregisterDeviceNotification", "I_ScValidatePnPService", "SubscribeServiceChangeNotifications",
    "UnsubscribeServiceChangeNotifications", "WaitServiceState",
};
static const char *const win_api_set_names_357[] = {
    "I_QueryTagInformation", "I_ScBroadcastServiceControlMessage", "I_ScIsSecurityProcess", "I_ScPnPGetServiceName", "I_ScQueryServiceConfig",
    "I_ScRegisterDeviceNotification", "I_ScRegisterPreshutdownRestart", "I_ScRpcBindA", "I_ScRpcBindW", "I_ScSendPnPMessage", "I_ScSendTSMessage",
    "I_ScSetServiceBitsA", "I_ScSetServiceBitsW", "I_ScUnregisterDeviceNotification", "I_ScValidatePnPService", "SubscribeServiceChangeNotifications",
    "UnsubscribeServiceChangeNotifications", "WaitServiceState",
};
static const char *const win_api_set_names_358[] = {
    "ChangeServiceConfig2A", "ChangeServiceConfigA", "ControlService", "ControlServiceExA", "CreateServiceA", "I_QueryTagInformation",
    "I_ScBroadcastServiceControlMessage", "I_ScIsSecurityProcess", "I_ScPnPGetServiceName", "I_ScQueryServiceConfig", "I_ScRpcBindA", "I_ScRpcBindW",
    "I_ScSendPnPMessage", "I_ScSendTSMessage", "I_ScValidatePnPService", "NotifyServiceStatusChangeA", "OpenSCManagerA", "OpenServiceA",
    "QueryServiceConfig2A", "QueryServiceConfigA", "QueryServiceStatus", "RegisterServiceCtrlHandlerA", "RegisterServiceCtrlHandlerExA",
    "RegisterServiceCtrlHandlerW", "StartServiceA", "StartServiceCtrlDispatcherA",
};
static const char *const win_api_set_names_359[] = {
    "CommandLineToArgvW", "SHStrDupA", "SHStrDupW",
};
static const char *const win_api_set_names_360[] = {
    "SHCopyKeyA", "SHCopyKeyW", "SHDeleteEmptyKeyA", "SHDeleteEmptyKeyW", "SHDeleteKeyA", "SHDeleteKeyW", "SHDeleteValueA", "SHDeleteValueW",
    "SHEnumKeyExA", "SHEnumKeyExW", "SHEnumValueA", "SHEnumValueW", "SHGetValueA", "SHGetValueW", "SHQueryInfoKeyA", "SHQueryInfoKeyW",
    "SHQueryValueExA", "SHQueryValueExW", "SHRegDuplicateHKey", "SHRegGetIntW", "SHRegGetPathA", "SHRegGetPathW", "SHRegGetValueA", "SHRegGetValueW",
    "SHRegSetPathA", "SHRegSetPathW", "SHSetValueA", "SHSetValueW",
};
static const char *const win_api_set_names_361[] = {
    "SHRegGetValueFromHKCUHKLM",
};
static const char *const win_api_set_names_362[] = {
    "GetScaleFactorForDevice", "RegisterScaleChangeNotifications", "RevokeScaleChangeNotifications",
};
static const char *const win_api_set_names_363[] = {
    "GetDpiForMonitor", "GetProcessDpiAwareness", "GetScaleFactorForMonitor", "RegisterScaleChangeEvent", "SetProcessDpiAwareness",
    "UnregisterScaleChangeEvent",
};
static const char *const win_api_set_names_364[] = {
    "GetDpiForShellUIComponent",
};
static const char *const win_api_set_names_365[] = {
    "IStream_Copy", "IStream_Read", "IStream_ReadStr", "IStream_Reset", "IStream_Size", "IStream_Write", "IStream_WriteStr", "SHCreateMemStream",
    "SHCreateStreamOnFileA", "SHCreateStreamOnFileEx", "SHCreateStreamOnFileW", "SHOpenRegStream2A", "SHOpenRegStream2W", "SHOpenRegStreamA",
    "SHOpenRegStreamW",
};
static const char *const win_api_set_names_366[] = {
    "CreateRandomAccessStreamOnFile", "CreateRandomAccessStreamOverStream", "CreateStreamOverRandomAccessStream",
};
static const char *const win_api_set_names_367[] = {
    "GetCurrentProcessExplicitAppUserModelID", "IsOS", "SetCurrentProcessExplicitAppUserModelID",
};
static const char *const win_api_set_names_368[] = {
    "SHAnsiToAnsi", "SHAnsiToUnicode", "SHUnicodeToAnsi", "SHUnicodeToUnicode",
};
static const char *const win_api_set_names_369[] = {
    "SHAssocEnumHandlers", "SHAssocEnumHandlersForProtocolByApplication",
};
static const char *const win_api_set_names_370[] = {
    "ILAppendID", "ILClone", "ILCloneFirst", "ILCombine", "ILFindChild", "ILFindLastID", "ILFree", "ILGetNext", "ILGetSize", "ILIsEqual",
    "ILIsParent", "ILRemoveLastID", "SHBindToFolderIDListParent", "SHBindToFolderIDListParentEx", "SHBindToObject", "SHBindToParent",
    "SHCreateItemFromIDList", "SHCreateItemFromParsingName", "SHCreateItemWithParent", "SHGetIDListFromObject", "SHGetNameFromIDList",
    "SHParseDisplayName",
};
static const char *const win_api_set_names_371[] = {
    "SHCreateShellItemArrayFromIDLists", "SHCreateShellItemArrayFromShellItem",
};
static const char *const win_api_set_names_372[] = {
    "LsaLookupNames",
};
static const char *const win_api_set_names_373[] = {
    "CreateIUriBuilder", "CreateUri", "CreateUriWithFragment",
};
static const char *const win_api_set_names_374[] = {
    "DXCoreCreateAdapterFactory",
};
static const char *const win_api_set_names_375[] = {
    "RegisterLampArrayCallback", "TrySetLampArrayWorkerThreadAffinityMask", "UnregisterLampArrayCallback",
};
static const char *const win_api_set_names_376[] = {
    "RegisterLampArrayStatusCallback",
};
static const char *const win_api_set_names_377[] = {
    "WFDLowPrivIsWfdSupportedInt", "WlanCloseHandle", "WlanDeleteProfile", "WlanEnumInterfaces", "WlanFreeMemory", "WlanGetAvailableNetworkList",
    "WlanGetProfile", "WlanGetProfileIndex", "WlanGetProfileList", "WlanGetProfileMetadata", "WlanGetProfileSsidList", "WlanLowPrivCloseHandle",
    "WlanLowPrivOpenHandle", "WlanLowPrivSetInterface", "WlanOpenHandle", "WlanQueryInterface", "WlanReasonCodeToString", "WlanSetProfile",
    "WlanSetProfileMetadata", "WlanSignalValueToBar", "WlanSsidToDisplayName", "WlanUtf8SsidToDisplayName",
};
static const char *const win_api_set_names_378[] = {
    "CreateActivityCoordinatorPolicy", "DestroyActivityCoordinatorPolicy", "GetActivityCoordinatorPolicyResourceCondition",
    "SetActivityCoordinatorPolicyResourceCondition", "SubscribeActivityCoordinatorPolicy", "UnsubscribeActivityCoordinatorPolicy",
};
static const char *const win_api_set_names_379[] = {
    "IsActivityCoordinatorResourceSupported",
};
static const char *const win_api_set_names_380[] = {
    "PathCleanupSpec", "PathIsExe", "SHGetDesktopFolder", "SHGetFileInfoW", "SHGetFolderLocation", "SHGetFolderPathA", "SHGetFolderPathAndSubDirW",
    "SHGetFolderPathW", "SHGetInstanceExplorer", "SHGetKnownFolderPath", "SHGetSpecialFolderPathA", "SHGetSpecialFolderPathW", "SHSetKnownFolderPath",
};
static const char *const win_api_set_names_381[] = {
    "PathMakeUniqueName", "SHFlushSFCache",
};
static const char *const win_api_set_names_382[] = {
    "SHOpenFolderAndSelectItems",
};
static const char *const win_api_set_names_383[] = {
    "UiaHostProviderFromHwnd", "UiaReturnRawElementProvider",
};
static const char *const win_api_set_names_384[] = {
    "UiaClientsAreListening", "UiaDisconnectProvider", "UiaGetReservedMixedAttributeValue", "UiaGetReservedNotSupportedValue", "UiaLookupId",
    "UiaRaiseAutomationEvent", "UiaRaiseAutomationPropertyChangedEvent", "UiaRaiseStructureChangedEvent",
};
static const char *const win_api_set_names_385[] = {
    "UiaDisconnectAllProviders", "UiaRaiseTextEditTextChangedEvent",
};
static const char *const win_api_set_names_386[] = {
    "UiaRaiseChangesEvent",
};
static const char *const win_api_set_names_387[] = {
    "CloseThreadWaitChainSession", "GetThreadWaitChain", "OpenThreadWaitChainSession", "RegisterWaitChainCOMCallback",
};
static const char *const win_api_set_names_388[] = {
    "GetWindowFromWindowId", "GetWindowIdFromWindow",
};
/* No forwarder DLL or import library of these two exists any more, only
 * programs that import them: the names are the ones documented for them. */
static const char *const win_api_set_names_389[] = {"ApiSetQueryApiSetPresence"};
static const char *const win_api_set_names_390[] = {
    "FormatMessageA", "FormatMessageW", "GlobalAlloc", "GlobalFree", "IsProcessInJob", "IsWow64Process", "LocalAlloc", "LocalFree", "LocalLock",
    "LocalReAlloc", "LocalUnlock", "Sleep", "Wow64DisableWow64FsRedirection", "Wow64RevertWow64FsRedirection", "lstrcmpA", "lstrcmpW",
    "lstrcmpiA", "lstrcmpiW", "lstrlenA", "lstrlenW",
};
static const struct win_api_set_contract {
    win_api_set_mapping mapping;
    const char *const *names;
    size_t count;
} win_api_set_contracts[] = {
    {{"api-ms-win-appmodel-advertisingid-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_0, 6u},
    {{"api-ms-win-appmodel-runtime-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_1, 20u},
    {{"api-ms-win-appmodel-runtime-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_2, 16u},
    {{"api-ms-win-appmodel-runtime-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_3, 8u},
    {{"api-ms-win-appmodel-runtime-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_4, 5u},
    {{"api-ms-win-appmodel-runtime-l1-1-4.dll", "kernel32.dll", ""}, win_api_set_names_5, 1u},
    {{"api-ms-win-appmodel-runtime-l1-1-5.dll", "kernel32.dll", ""}, win_api_set_names_6, 6u},
    {{"api-ms-win-appmodel-runtime-l1-1-6.dll", "kernel32.dll", ""}, win_api_set_names_7, 1u},
    {{"api-ms-win-appmodel-runtime-l1-1-7.dll", "kernel32.dll", ""}, win_api_set_names_8, 6u},
    {{"api-ms-win-base-bootconfig-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_9, 1u},
    {{"api-ms-win-base-util-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_10, 1u},
    {{"api-ms-win-core-apiquery-l1-1-0.dll", "ntdll.dll", ""}, win_api_set_names_389, 1u},
    {{"api-ms-win-core-apiquery-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_11, 1u},
    {{"api-ms-win-core-apiquery-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_12, 1u},
    {{"api-ms-win-core-atoms-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_13, 17u},
    {{"api-ms-win-core-backgroundtask-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_14, 1u},
    {{"api-ms-win-core-calendar-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_15, 7u},
    {{"api-ms-win-core-com-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_16, 80u},
    {{"api-ms-win-core-com-l1-1-1.dll", "ole32.dll", ""}, win_api_set_names_17, 2u},
    {{"api-ms-win-core-com-l1-1-2.dll", "ole32.dll", ""}, win_api_set_names_18, 2u},
    {{"api-ms-win-core-com-l1-1-3.dll", "ole32.dll", ""}, win_api_set_names_19, 2u},
    {{"api-ms-win-core-com-l2-1-1.dll", "coml2.dll", ""}, win_api_set_names_20, 21u},
    {{"api-ms-win-core-com-midlproxystub-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_21, 73u},
    {{"api-ms-win-core-com-private-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_22, 30u},
    {{"api-ms-win-core-comm-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_23, 18u},
    {{"api-ms-win-core-comm-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_24, 1u},
    {{"api-ms-win-core-comm-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_25, 1u},
    {{"api-ms-win-core-console-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_26, 14u},
    {{"api-ms-win-core-console-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_27, 4u},
    {{"api-ms-win-core-console-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_28, 3u},
    {{"api-ms-win-core-console-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_29, 2u},
    {{"api-ms-win-core-console-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_30, 33u},
    {{"api-ms-win-core-console-l2-2-0.dll", "kernel32.dll", ""}, win_api_set_names_31, 6u},
    {{"api-ms-win-core-console-l3-2-0.dll", "kernel32.dll", ""}, win_api_set_names_32, 32u},
    {{"api-ms-win-core-datetime-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_33, 4u},
    {{"api-ms-win-core-datetime-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_34, 2u},
    {{"api-ms-win-core-datetime-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_35, 1u},
    {{"api-ms-win-core-debug-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_36, 4u},
    {{"api-ms-win-core-debug-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_37, 7u},
    {{"api-ms-win-core-debug-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_38, 1u},
    {{"api-ms-win-core-debug-minidump-l1-1-0.dll", "dbgcore.dll", ""}, win_api_set_names_39, 2u},
    {{"api-ms-win-core-delayload-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_40, 1u},
    {{"api-ms-win-core-delayload-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_41, 2u},
    {{"api-ms-win-core-enclave-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_42, 4u},
    {{"api-ms-win-core-enclave-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_43, 5u},
    {{"api-ms-win-core-errorhandling-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_44, 7u},
    {{"api-ms-win-core-errorhandling-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_45, 10u},
    {{"api-ms-win-core-errorhandling-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_46, 1u},
    {{"api-ms-win-core-errorhandling-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_47, 5u},
    {{"api-ms-win-core-featurestaging-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_48, 5u},
    {{"api-ms-win-core-featurestaging-l1-1-1.dll", "shcore.dll", ""}, win_api_set_names_49, 1u},
    {{"api-ms-win-core-featuretoggles-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_50, 3u},
    {{"api-ms-win-core-fibers-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_51, 4u},
    {{"api-ms-win-core-fibers-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_52, 5u},
    {{"api-ms-win-core-fibers-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_53, 1u},
    {{"api-ms-win-core-fibers-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_54, 5u},
    {{"api-ms-win-core-fibers-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_55, 2u},
    {{"api-ms-win-core-file-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_56, 9u},
    {{"api-ms-win-core-file-ansi-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_57, 5u},
    {{"api-ms-win-core-file-fromapp-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_58, 11u},
    {{"api-ms-win-core-file-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_59, 78u},
    {{"api-ms-win-core-file-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_60, 9u},
    {{"api-ms-win-core-file-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_61, 3u},
    {{"api-ms-win-core-file-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_62, 8u},
    {{"api-ms-win-core-file-l1-2-3.dll", "kernel32.dll", ""}, win_api_set_names_63, 4u},
    {{"api-ms-win-core-file-l1-2-4.dll", "kernel32.dll", ""}, win_api_set_names_64, 3u},
    {{"api-ms-win-core-file-l1-2-5.dll", "kernel32.dll", ""}, win_api_set_names_65, 7u},
    {{"api-ms-win-core-file-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_66, 11u},
    {{"api-ms-win-core-file-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_67, 1u},
    {{"api-ms-win-core-file-l2-1-2.dll", "kernel32.dll", ""}, win_api_set_names_68, 2u},
    {{"api-ms-win-core-file-l2-1-3.dll", "kernel32.dll", ""}, win_api_set_names_69, 1u},
    {{"api-ms-win-core-file-l2-1-4.dll", "kernel32.dll", ""}, win_api_set_names_70, 1u},
    {{"api-ms-win-core-firmware-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_71, 8u},
    {{"api-ms-win-core-handle-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_72, 5u},
    {{"api-ms-win-core-heap-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_73, 16u},
    {{"api-ms-win-core-heap-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_74, 7u},
    {{"api-ms-win-core-heap-obsolete-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_75, 15u},
    {{"api-ms-win-core-interlocked-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_76, 12u},
    {{"api-ms-win-core-interlocked-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_77, 3u},
    {{"api-ms-win-core-io-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_78, 7u},
    {{"api-ms-win-core-io-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_79, 3u},
    {{"api-ms-win-core-ioring-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_80, 12u},
    {{"api-ms-win-core-ioring-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_81, 2u},
    {{"api-ms-win-core-ioring-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_82, 2u},
    {{"api-ms-win-core-job-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_83, 1u},
    {{"api-ms-win-core-job-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_84, 6u},
    {{"api-ms-win-core-job-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_85, 3u},
    {{"api-ms-win-core-kernel32-legacy-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_86, 11u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_87, 58u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_88, 16u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_89, 9u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_90, 14u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-4.dll", "kernel32.dll", ""}, win_api_set_names_91, 1u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-5.dll", "kernel32.dll", ""}, win_api_set_names_92, 2u},
    {{"api-ms-win-core-kernel32-legacy-l1-1-6.dll", "kernel32.dll", ""}, win_api_set_names_93, 2u},
    {{"api-ms-win-core-kernel32-private-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_94, 17u},
    {{"api-ms-win-core-kernel32-private-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_95, 1u},
    {{"api-ms-win-core-largeinteger-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_96, 1u},
    {{"api-ms-win-core-libraryloader-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_97, 23u},
    {{"api-ms-win-core-libraryloader-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_98, 10u},
    {{"api-ms-win-core-libraryloader-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_99, 29u},
    {{"api-ms-win-core-libraryloader-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_100, 3u},
    {{"api-ms-win-core-libraryloader-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_101, 1u},
    {{"api-ms-win-core-libraryloader-l1-2-3.dll", "kernel32.dll", ""}, win_api_set_names_102, 1u},
    {{"api-ms-win-core-libraryloader-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_103, 2u},
    {{"api-ms-win-core-localization-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_104, 18u},
    {{"api-ms-win-core-localization-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_105, 59u},
    {{"api-ms-win-core-localization-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_106, 1u},
    {{"api-ms-win-core-localization-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_107, 2u},
    {{"api-ms-win-core-localization-l1-2-3.dll", "kernel32.dll", ""}, win_api_set_names_108, 4u},
    {{"api-ms-win-core-localization-l1-2-4.dll", "kernel32.dll", ""}, win_api_set_names_109, 2u},
    {{"api-ms-win-core-localization-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_110, 12u},
    {{"api-ms-win-core-localization-obsolete-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_111, 10u},
    {{"api-ms-win-core-marshal-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_112, 96u},
    {{"api-ms-win-core-memory-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_113, 16u},
    {{"api-ms-win-core-memory-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_114, 25u},
    {{"api-ms-win-core-memory-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_115, 11u},
    {{"api-ms-win-core-memory-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_116, 4u},
    {{"api-ms-win-core-memory-l1-1-4.dll", "kernel32.dll", ""}, win_api_set_names_117, 1u},
    {{"api-ms-win-core-memory-l1-1-5.dll", "kernel32.dll", ""}, win_api_set_names_118, 3u},
    {{"api-ms-win-core-memory-l1-1-6.dll", "kernel32.dll", ""}, win_api_set_names_119, 4u},
    {{"api-ms-win-core-memory-l1-1-7.dll", "kernel32.dll", ""}, win_api_set_names_120, 2u},
    {{"api-ms-win-core-memory-l1-1-8.dll", "kernel32.dll", ""}, win_api_set_names_121, 3u},
    {{"api-ms-win-core-memory-l1-1-9.dll", "kernel32.dll", ""}, win_api_set_names_122, 2u},
    {{"api-ms-win-core-misc-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_390, 20u},
    {{"api-ms-win-core-namedpipe-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_123, 3u},
    {{"api-ms-win-core-namedpipe-ansi-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_124, 1u},
    {{"api-ms-win-core-namedpipe-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_125, 10u},
    {{"api-ms-win-core-namedpipe-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_126, 2u},
    {{"api-ms-win-core-namedpipe-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_127, 1u},
    {{"api-ms-win-core-namespace-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_128, 3u},
    {{"api-ms-win-core-namespace-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_129, 6u},
    {{"api-ms-win-core-normalization-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_130, 5u},
    {{"api-ms-win-core-path-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_131, 22u},
    {{"api-ms-win-core-perfcounters-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_132, 14u},
    {{"api-ms-win-core-privateprofile-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_133, 14u},
    {{"api-ms-win-core-privateprofile-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_134, 2u},
    {{"api-ms-win-core-processenvironment-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_135, 1u},
    {{"api-ms-win-core-processenvironment-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_136, 21u},
    {{"api-ms-win-core-processenvironment-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_137, 4u},
    {{"api-ms-win-core-processsnapshot-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_138, 10u},
    {{"api-ms-win-core-processthreads-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_139, 49u},
    {{"api-ms-win-core-processthreads-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_140, 23u},
    {{"api-ms-win-core-processthreads-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_141, 9u},
    {{"api-ms-win-core-processthreads-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_142, 12u},
    {{"api-ms-win-core-processthreads-l1-1-4.dll", "kernel32.dll", ""}, win_api_set_names_143, 1u},
    {{"api-ms-win-core-processthreads-l1-1-5.dll", "kernel32.dll", ""}, win_api_set_names_144, 1u},
    {{"api-ms-win-core-processthreads-l1-1-6.dll", "kernel32.dll", ""}, win_api_set_names_145, 5u},
    {{"api-ms-win-core-processthreads-l1-1-7.dll", "kernel32.dll", ""}, win_api_set_names_146, 1u},
    {{"api-ms-win-core-processthreads-l1-1-8.dll", "kernel32.dll", ""}, win_api_set_names_147, 1u},
    {{"api-ms-win-core-processtopology-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_148, 3u},
    {{"api-ms-win-core-processtopology-obsolete-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_149, 5u},
    {{"api-ms-win-core-processtopology-obsolete-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_150, 1u},
    {{"api-ms-win-core-profile-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_151, 2u},
    {{"api-ms-win-core-psapi-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_152, 8u},
    {{"api-ms-win-core-psapi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_153, 21u},
    {{"api-ms-win-core-psm-appnotify-l1-1-0.dll", "twinapi.appcore.dll", ""}, win_api_set_names_154, 2u},
    {{"api-ms-win-core-psm-appnotify-l1-1-1.dll", "twinapi.appcore.dll", ""}, win_api_set_names_155, 2u},
    {{"api-ms-win-core-quirks-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_156, 8u},
    {{"api-ms-win-core-quirks-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_157, 2u},
    {{"api-ms-win-core-realtime-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_158, 5u},
    {{"api-ms-win-core-realtime-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_159, 3u},
    {{"api-ms-win-core-realtime-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_160, 3u},
    {{"api-ms-win-core-registry-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_161, 43u},
    {{"api-ms-win-core-registry-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_162, 4u},
    {{"api-ms-win-core-registry-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_163, 2u},
    {{"api-ms-win-core-registry-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_164, 33u},
    {{"api-ms-win-core-rtlsupport-l1-1-0.dll", "ntdll.dll", ""}, win_api_set_names_165, 14u},
    {{"api-ms-win-core-rtlsupport-l1-2-0.dll", "ntdll.dll", ""}, win_api_set_names_166, 10u},
    {{"api-ms-win-core-rtlsupport-l1-2-1.dll", "ntdll.dll", ""}, win_api_set_names_167, 1u},
    {{"api-ms-win-core-rtlsupport-l1-2-2.dll", "ntdll.dll", ""}, win_api_set_names_168, 2u},
    {{"api-ms-win-core-shlwapi-legacy-l1-1-0.dll", "shlwapi.dll", ""}, win_api_set_names_169, 88u},
    {{"api-ms-win-core-shlwapi-obsolete-l1-1-0.dll", "shlwapi.dll", ""}, win_api_set_names_170, 61u},
    {{"api-ms-win-core-shutdown-ansi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_171, 4u},
    {{"api-ms-win-core-shutdown-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_172, 3u},
    {{"api-ms-win-core-shutdown-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_173, 1u},
    {{"api-ms-win-core-sidebyside-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_174, 2u},
    {{"api-ms-win-core-sidebyside-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_175, 11u},
    {{"api-ms-win-core-slapi-l1-1-0.dll", "clipc.dll", ""}, win_api_set_names_176, 2u},
    {{"api-ms-win-core-state-helpers-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_177, 1u},
    {{"api-ms-win-core-string-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_178, 8u},
    {{"api-ms-win-core-string-l2-1-0.dll", "user32.dll", ""}, win_api_set_names_179, 10u},
    {{"api-ms-win-core-string-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_180, 1u},
    {{"api-ms-win-core-string-obsolete-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_181, 10u},
    {{"api-ms-win-core-string-obsolete-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_182, 2u},
    {{"api-ms-win-core-stringansi-l1-1-0.dll", "user32.dll", ""}, win_api_set_names_183, 12u},
    {{"api-ms-win-core-stringloader-l1-1-1.dll", "user32.dll", ""}, win_api_set_names_184, 2u},
    {{"api-ms-win-core-synch-ansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_185, 7u},
    {{"api-ms-win-core-synch-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_186, 42u},
    {{"api-ms-win-core-synch-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_187, 30u},
    {{"api-ms-win-core-synch-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_188, 3u},
    {{"api-ms-win-core-sysinfo-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_189, 25u},
    {{"api-ms-win-core-sysinfo-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_190, 11u},
    {{"api-ms-win-core-sysinfo-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_191, 5u},
    {{"api-ms-win-core-sysinfo-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_192, 1u},
    {{"api-ms-win-core-sysinfo-l1-2-3.dll", "kernel32.dll", ""}, win_api_set_names_193, 5u},
    {{"api-ms-win-core-sysinfo-l1-2-4.dll", "kernel32.dll", ""}, win_api_set_names_194, 2u},
    {{"api-ms-win-core-sysinfo-l1-2-5.dll", "kernel32.dll", ""}, win_api_set_names_195, 1u},
    {{"api-ms-win-core-sysinfo-l1-2-6.dll", "kernel32.dll", ""}, win_api_set_names_196, 1u},
    {{"api-ms-win-core-sysinfo-l1-2-7.dll", "kernel32.dll", ""}, win_api_set_names_197, 1u},
    {{"api-ms-win-core-sysinfo-l1-2-8.dll", "kernel32.dll", ""}, win_api_set_names_198, 1u},
    {{"api-ms-win-core-sysinfo-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_199, 2u},
    {{"api-ms-win-core-systemtopology-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_200, 2u},
    {{"api-ms-win-core-systemtopology-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_201, 1u},
    {{"api-ms-win-core-systemtopology-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_202, 1u},
    {{"api-ms-win-core-threadpool-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_203, 37u},
    {{"api-ms-win-core-threadpool-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_203, 37u},
    {{"api-ms-win-core-threadpool-legacy-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_204, 8u},
    {{"api-ms-win-core-threadpool-private-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_205, 1u},
    {{"api-ms-win-core-timezone-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_206, 13u},
    {{"api-ms-win-core-timezone-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_207, 2u},
    {{"api-ms-win-core-toolhelp-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_208, 7u},
    {{"api-ms-win-core-toolhelp-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_209, 4u},
    {{"api-ms-win-core-url-l1-1-0.dll", "shlwapi.dll", ""}, win_api_set_names_210, 38u},
    {{"api-ms-win-core-util-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_211, 5u},
    {{"api-ms-win-core-util-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_212, 2u},
    {{"api-ms-win-core-version-l1-1-0.dll", "version.dll", ""}, win_api_set_names_213, 4u},
    {{"api-ms-win-core-version-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_214, 2u},
    {{"api-ms-win-core-versionansi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_215, 4u},
    {{"api-ms-win-core-versionansi-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_216, 2u},
    {{"api-ms-win-core-windowsceip-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_217, 1u},
    {{"api-ms-win-core-windowserrorreporting-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_218, 12u},
    {{"api-ms-win-core-windowserrorreporting-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_219, 6u},
    {{"api-ms-win-core-windowserrorreporting-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_220, 2u},
    {{"api-ms-win-core-windowserrorreporting-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_221, 3u},
    {{"api-ms-win-core-winrt-error-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_222, 11u},
    {{"api-ms-win-core-winrt-error-l1-1-1.dll", "ole32.dll", ""}, win_api_set_names_223, 8u},
    {{"api-ms-win-core-winrt-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_224, 9u},
    {{"api-ms-win-core-winrt-registration-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_225, 2u},
    {{"api-ms-win-core-winrt-robuffer-l1-1-0.dll", "wintypes.dll", ""}, win_api_set_names_226, 1u},
    {{"api-ms-win-core-winrt-roparameterizediid-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_227, 3u},
    {{"api-ms-win-core-winrt-string-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_228, 27u},
    {{"api-ms-win-core-winrt-string-l1-1-1.dll", "ole32.dll", ""}, win_api_set_names_229, 1u},
    {{"api-ms-win-core-wow64-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_230, 4u},
    {{"api-ms-win-core-wow64-l1-1-1.dll", "kernel32.dll", ""}, win_api_set_names_231, 6u},
    {{"api-ms-win-core-wow64-l1-1-2.dll", "kernel32.dll", ""}, win_api_set_names_232, 1u},
    {{"api-ms-win-core-wow64-l1-1-3.dll", "kernel32.dll", ""}, win_api_set_names_233, 3u},
    {{"api-ms-win-core-xstate-l1-1-0.dll", "ntdll.dll", ""}, win_api_set_names_234, 8u},
    {{"api-ms-win-core-xstate-l1-1-1.dll", "ntdll.dll", ""}, win_api_set_names_235, 1u},
    {{"api-ms-win-core-xstate-l1-1-2.dll", "ntdll.dll", ""}, win_api_set_names_236, 1u},
    {{"api-ms-win-core-xstate-l1-1-3.dll", "ntdll.dll", ""}, win_api_set_names_237, 2u},
    {{"api-ms-win-core-xstate-l2-1-0.dll", "kernel32.dll", ""}, win_api_set_names_238, 6u},
    {{"api-ms-win-core-xstate-l2-1-1.dll", "kernel32.dll", ""}, win_api_set_names_239, 1u},
    {{"api-ms-win-core-xstate-l2-1-2.dll", "kernel32.dll", ""}, win_api_set_names_240, 2u},
    {{"api-ms-win-crt-conio-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_241, 30u},
    {{"api-ms-win-crt-convert-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_242, 122u},
    {{"api-ms-win-crt-environment-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_243, 18u},
    {{"api-ms-win-crt-filesystem-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_244, 65u},
    {{"api-ms-win-crt-heap-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_245, 27u},
    {{"api-ms-win-crt-locale-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_246, 20u},
    {{"api-ms-win-crt-math-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_247, 340u},
    {{"api-ms-win-crt-multibyte-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_248, 200u},
    {{"api-ms-win-crt-private-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_249, 1199u},
    {{"api-ms-win-crt-process-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_250, 36u},
    {{"api-ms-win-crt-runtime-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_251, 107u},
    {{"api-ms-win-crt-stdio-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_252, 159u},
    {{"api-ms-win-crt-string-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_253, 178u},
    {{"api-ms-win-crt-time-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_254, 72u},
    {{"api-ms-win-crt-utility-l1-1-0.dll", "ucrtbase.dll", ""}, win_api_set_names_255, 30u},
    {{"api-ms-win-devices-config-l1-1-0.dll", "cfgmgr32.dll", ""}, win_api_set_names_256, 38u},
    {{"api-ms-win-devices-config-l1-1-1.dll", "cfgmgr32.dll", ""}, win_api_set_names_257, 39u},
    {{"api-ms-win-devices-config-l1-1-2.dll", "cfgmgr32.dll", ""}, win_api_set_names_258, 14u},
    {{"api-ms-win-devices-query-l1-1-0.dll", "cfgmgr32.dll", ""}, win_api_set_names_259, 10u},
    {{"api-ms-win-devices-query-l1-1-1.dll", "cfgmgr32.dll", ""}, win_api_set_names_260, 5u},
    {{"api-ms-win-devices-swdevice-l1-1-0.dll", "cfgmgr32.dll", ""}, win_api_set_names_261, 7u},
    {{"api-ms-win-devices-swdevice-l1-1-1.dll", "cfgmgr32.dll", ""}, win_api_set_names_262, 2u},
    {{"api-ms-win-downlevel-advapi32-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_263, 160u},
    {{"api-ms-win-downlevel-advapi32-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_264, 88u},
    {{"api-ms-win-downlevel-normaliz-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_265, 2u},
    {{"api-ms-win-downlevel-ole32-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_266, 80u},
    {{"api-ms-win-downlevel-shell32-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_267, 3u},
    {{"api-ms-win-downlevel-shlwapi-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_268, 171u},
    {{"api-ms-win-downlevel-shlwapi-l2-1-0.dll", "shcore.dll", ""}, win_api_set_names_269, 61u},
    {{"api-ms-win-downlevel-user32-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_270, 24u},
    {{"api-ms-win-downlevel-version-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_271, 6u},
    {{"api-ms-win-dx-d3dkmt-l1-1-0.dll", "gdi32.dll", ""}, win_api_set_names_272, 97u},
    {{"api-ms-win-dx-d3dkmt-l1-1-1.dll", "gdi32.dll", ""}, win_api_set_names_273, 45u},
    {{"api-ms-win-dx-d3dkmt-l1-1-2.dll", "gdi32.dll", ""}, win_api_set_names_274, 21u},
    {{"api-ms-win-dx-d3dkmt-l1-1-3.dll", "gdi32.dll", ""}, win_api_set_names_275, 13u},
    {{"api-ms-win-dx-d3dkmt-l1-1-4.dll", "gdi32.dll", ""}, win_api_set_names_276, 36u},
    {{"api-ms-win-dx-d3dkmt-l1-1-5.dll", "gdi32.dll", ""}, win_api_set_names_277, 1u},
    {{"api-ms-win-dx-d3dkmt-l1-1-6.dll", "gdi32.dll", ""}, win_api_set_names_278, 5u},
    {{"api-ms-win-dx-d3dkmt-l1-1-7.dll", "gdi32.dll", ""}, win_api_set_names_279, 3u},
    {{"api-ms-win-dx-d3dkmt-l1-1-8.dll", "gdi32.dll", ""}, win_api_set_names_280, 3u},
    {{"api-ms-win-dx-d3dkmt-l1-1-9.dll", "gdi32.dll", ""}, win_api_set_names_281, 1u},
    {{"api-ms-win-eventing-classicprovider-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_282, 8u},
    {{"api-ms-win-eventing-consumer-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_283, 3u},
    {{"api-ms-win-eventing-consumer-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_284, 1u},
    {{"api-ms-win-eventing-consumer-l1-1-2.dll", "advapi32.dll", ""}, win_api_set_names_285, 7u},
    {{"api-ms-win-eventing-controller-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_286, 11u},
    {{"api-ms-win-eventing-controller-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_287, 1u},
    {{"api-ms-win-eventing-legacy-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_288, 14u},
    {{"api-ms-win-eventing-obsolete-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_289, 3u},
    {{"api-ms-win-eventing-provider-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_290, 10u},
    {{"api-ms-win-eventing-tdh-l1-1-0.dll", "tdh.dll", ""}, win_api_set_names_291, 12u},
    {{"api-ms-win-eventing-tdh-l1-1-1.dll", "tdh.dll", ""}, win_api_set_names_292, 2u},
    {{"api-ms-win-eventing-tdh-l1-1-2.dll", "tdh.dll", ""}, win_api_set_names_293, 1u},
    {{"api-ms-win-eventlog-legacy-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_294, 6u},
    {{"api-ms-win-gaming-deviceinformation-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_295, 1u},
    {{"api-ms-win-gaming-expandedresources-l1-1-0.dll", "gamemode.dll", ""}, win_api_set_names_296, 3u},
    {{"api-ms-win-gaming-tcui-l1-1-0.dll", "gamingtcui.dll", ""}, win_api_set_names_297, 7u},
    {{"api-ms-win-gaming-tcui-l1-1-1.dll", "gamingtcui.dll", ""}, win_api_set_names_298, 2u},
    {{"api-ms-win-gaming-tcui-l1-1-2.dll", "gamingtcui.dll", ""}, win_api_set_names_299, 7u},
    {{"api-ms-win-gaming-tcui-l1-1-3.dll", "gamingtcui.dll", ""}, win_api_set_names_300, 2u},
    {{"api-ms-win-gaming-tcui-l1-1-4.dll", "gamingtcui.dll", ""}, win_api_set_names_301, 8u},
    {{"api-ms-win-mm-misc-l1-1-0.dll", "winmmbase.dll", ""}, win_api_set_names_302, 29u},
    {{"api-ms-win-mm-misc-l1-1-1.dll", "winmmbase.dll", ""}, win_api_set_names_303, 1u},
    {{"api-ms-win-mm-mme-l1-1-0.dll", "winmmbase.dll", ""}, win_api_set_names_304, 102u},
    {{"api-ms-win-mm-time-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_305, 5u},
    {{"api-ms-win-net-isolation-l1-1-0.dll", "firewallapi.dll", ""}, win_api_set_names_306, 8u},
    {{"api-ms-win-net-isolation-l1-1-1.dll", "firewallapi.dll", ""}, win_api_set_names_307, 1u},
    {{"api-ms-win-ntuser-sysparams-l1-1-0.dll", "user32.dll", ""}, win_api_set_names_308, 12u},
    {{"api-ms-win-oobe-notification-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_309, 3u},
    {{"api-ms-win-perf-legacy-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_310, 9u},
    {{"api-ms-win-power-base-l1-1-0.dll", "powrprof.dll", ""}, win_api_set_names_311, 5u},
    {{"api-ms-win-power-limitsmanagement-l1-1-0.dll", "powrprof.dll", ""}, win_api_set_names_312, 10u},
    {{"api-ms-win-power-setting-l1-1-0.dll", "powrprof.dll", ""}, win_api_set_names_313, 8u},
    {{"api-ms-win-power-setting-l1-1-1.dll", "powrprof.dll", ""}, win_api_set_names_314, 2u},
    {{"api-ms-win-ro-typeresolution-l1-1-0.dll", "wintypes.dll", ""}, win_api_set_names_315, 3u},
    {{"api-ms-win-ro-typeresolution-l1-1-1.dll", "wintypes.dll", ""}, win_api_set_names_316, 4u},
    {{"api-ms-win-rtcore-ole32-clipboard-l1-1-0.dll", "ole32.dll", ""}, win_api_set_names_317, 4u},
    {{"api-ms-win-security-appcontainer-l1-1-0.dll", "kernel32.dll", ""}, win_api_set_names_318, 1u},
    {{"api-ms-win-security-audit-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_319, 4u},
    {{"api-ms-win-security-audit-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_320, 11u},
    {{"api-ms-win-security-base-ansi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_321, 2u},
    {{"api-ms-win-security-base-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_322, 97u},
    {{"api-ms-win-security-base-l1-2-0.dll", "kernel32.dll", ""}, win_api_set_names_323, 7u},
    {{"api-ms-win-security-base-l1-2-1.dll", "kernel32.dll", ""}, win_api_set_names_324, 1u},
    {{"api-ms-win-security-base-l1-2-2.dll", "kernel32.dll", ""}, win_api_set_names_325, 1u},
    {{"api-ms-win-security-cpwl-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_326, 2u},
    {{"api-ms-win-security-credentials-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_327, 29u},
    {{"api-ms-win-security-cryptoapi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_328, 39u},
    {{"api-ms-win-security-isolatedcontainer-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_329, 1u},
    {{"api-ms-win-security-isolatedcontainer-l1-1-1.dll", "shcore.dll", ""}, win_api_set_names_330, 1u},
    {{"api-ms-win-security-logon-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_331, 1u},
    {{"api-ms-win-security-logon-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_332, 3u},
    {{"api-ms-win-security-lsalookup-ansi-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_333, 5u},
    {{"api-ms-win-security-lsalookup-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_334, 6u},
    {{"api-ms-win-security-lsalookup-l2-1-1.dll", "advapi32.dll", ""}, win_api_set_names_335, 1u},
    {{"api-ms-win-security-lsapolicy-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_336, 22u},
    {{"api-ms-win-security-provider-ansi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_337, 4u},
    {{"api-ms-win-security-provider-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_338, 6u},
    {{"api-ms-win-security-sddl-ansi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_339, 2u},
    {{"api-ms-win-security-sddl-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_340, 4u},
    {{"api-ms-win-security-systemfunctions-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_341, 3u},
    {{"api-ms-win-security-trustee-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_342, 4u},
    {{"api-ms-win-security-trustee-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_343, 4u},
    {{"api-ms-win-security-trustee-l1-1-2.dll", "advapi32.dll", ""}, win_api_set_names_344, 8u},
    {{"api-ms-win-service-core-ansi-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_345, 4u},
    {{"api-ms-win-service-core-ansi-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_346, 1u},
    {{"api-ms-win-service-core-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_347, 3u},
    {{"api-ms-win-service-core-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_348, 3u},
    {{"api-ms-win-service-core-l1-1-2.dll", "advapi32.dll", ""}, win_api_set_names_349, 2u},
    {{"api-ms-win-service-core-l1-1-3.dll", "advapi32.dll", ""}, win_api_set_names_350, 1u},
    {{"api-ms-win-service-core-l1-1-4.dll", "advapi32.dll", ""}, win_api_set_names_351, 1u},
    {{"api-ms-win-service-core-l1-1-5.dll", "advapi32.dll", ""}, win_api_set_names_352, 2u},
    {{"api-ms-win-service-legacy-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_353, 1u},
    {{"api-ms-win-service-management-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_354, 7u},
    {{"api-ms-win-service-management-l2-1-0.dll", "advapi32.dll", ""}, win_api_set_names_355, 8u},
    {{"api-ms-win-service-private-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_356, 17u},
    {{"api-ms-win-service-private-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_357, 18u},
    {{"api-ms-win-service-winsvc-l1-1-0.dll", "advapi32.dll", ""}, win_api_set_names_358, 26u},
    {{"api-ms-win-shcore-obsolete-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_359, 3u},
    {{"api-ms-win-shcore-registry-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_360, 28u},
    {{"api-ms-win-shcore-registry-l1-1-1.dll", "shcore.dll", ""}, win_api_set_names_361, 1u},
    {{"api-ms-win-shcore-scaling-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_362, 3u},
    {{"api-ms-win-shcore-scaling-l1-1-1.dll", "shcore.dll", ""}, win_api_set_names_363, 6u},
    {{"api-ms-win-shcore-scaling-l1-1-2.dll", "shcore.dll", ""}, win_api_set_names_364, 1u},
    {{"api-ms-win-shcore-stream-l1-1-0.dll", "shlwapi.dll", ""}, win_api_set_names_365, 15u},
    {{"api-ms-win-shcore-stream-winrt-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_366, 3u},
    {{"api-ms-win-shcore-sysinfo-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_367, 3u},
    {{"api-ms-win-shcore-unicodeansi-l1-1-0.dll", "shcore.dll", ""}, win_api_set_names_368, 4u},
    {{"api-ms-win-shell-associations-l1-1-3.dll", "shell32.dll", ""}, win_api_set_names_369, 2u},
    {{"api-ms-win-shell-namespace-l1-1-0.dll", "shell32.dll", ""}, win_api_set_names_370, 22u},
    {{"api-ms-win-shell-namespace-l1-1-1.dll", "shell32.dll", ""}, win_api_set_names_371, 2u},
    {{"ext-ms-win-advapi32-lsa-l1-1-1.dll", "advapi32.dll", ""}, win_api_set_names_372, 1u},
    {{"ext-ms-win-core-iuri-l1-1-0.dll", "urlmon.dll", ""}, win_api_set_names_373, 3u},
    {{"ext-ms-win-dxcore-l1-1-0.dll", "dxcore.dll", ""}, win_api_set_names_374, 1u},
    {{"ext-ms-win-lighting-lamparray-l1-1-0.dll", "lamparray.dll", ""}, win_api_set_names_375, 3u},
    {{"ext-ms-win-lighting-lamparray-l1-1-1.dll", "lamparray.dll", ""}, win_api_set_names_376, 1u},
    {{"ext-ms-win-networking-wlanapi-l1-1-0.dll", "wlanapi.dll", ""}, win_api_set_names_377, 22u},
    {{"ext-ms-win-resourcemanager-activitycoordinator-l1-1-0.dll", "rmclient.dll", ""}, win_api_set_names_378, 6u},
    {{"ext-ms-win-resourcemanager-activitycoordinator-l1-1-1.dll", "rmclient.dll", ""}, win_api_set_names_379, 1u},
    {{"ext-ms-win-shell32-shellfolders-l1-1-0.dll", "shell32.dll", ""}, win_api_set_names_380, 13u},
    {{"ext-ms-win-shell32-shellfolders-l1-1-1.dll", "shell32.dll", ""}, win_api_set_names_381, 2u},
    {{"ext-ms-win-shell32-shellfolders-l1-2-1.dll", "shell32.dll", ""}, win_api_set_names_382, 1u},
    {{"ext-ms-win-uiacore-l1-1-0.dll", "uiautomationcore.dll", ""}, win_api_set_names_383, 2u},
    {{"ext-ms-win-uiacore-l1-1-1.dll", "uiautomationcore.dll", ""}, win_api_set_names_384, 8u},
    {{"ext-ms-win-uiacore-l1-1-2.dll", "uiautomationcore.dll", ""}, win_api_set_names_385, 2u},
    {{"ext-ms-win-uiacore-l1-1-3.dll", "uiautomationcore.dll", ""}, win_api_set_names_386, 1u},
    {{"ext-ms-win-wer-wct-l1-1-0.dll", "wer.dll", ""}, win_api_set_names_387, 4u},
    {{"ext-ms-win-windowing-external-l1-1-0.dll", "windows.ui.dll", ""}, win_api_set_names_388, 2u},
};

/* Contract exports that the dispatcher handles by name, and _initialize_onexit_table, _seh_filter_exe, _register_thread_local_exe_atexit_callback,
 * _register_onexit_function, terminate, _controlfp_s, _crt_at_quick_exit, _execute_onexit_table, _seh_filter_dll, _ismbblead, _callnewh, _except1,
 * for which the default result zero is what the runtime start-up code expects. */
static const char *const win_api_set_handled[] = {
    "AccessCheckByTypeResultListAndAuditAlarmByHandleW", "AcquireSRWLockExclusive", "AcquireSRWLockShared",
    "ActivateActCtx", "AddAccessAllowedAce", "AddAtomA", "AddAtomW", "AddDllDirectory",
    "AddLocalAlternateComputerNameA", "AddLocalAlternateComputerNameW", "AddMandatoryAce",
    "AddPackageDependency", "AddPackageDependency2", "AddRefActCtx", "AddResourceAttributeAce",
    "AddSIDToBoundaryDescriptor", "AddScopedPolicyIDAce", "AddVectoredContinueHandler",
    "AddVectoredExceptionHandler", "AdjustTokenPrivileges", "AllocConsole", "AllocConsoleWithOptions",
    "AllocateAndInitializeSid", "AllocateUserPhysicalPages", "AllocateUserPhysicalPagesNuma",
    "AppPolicyGetClrCompat", "AppPolicyGetCreateFileAccess", "AppPolicyGetLifecycleManagement",
    "AppPolicyGetMediaFoundationCodecLoading", "AppPolicyGetProcessTerminationMethod", "AppPolicyGetShowDeveloperDiagnostic",
    "AppPolicyGetThreadInitializationType", "AppPolicyGetWindowingModel", "AreFileApisANSI", "AreShortNamesEnabled",
    "AssignProcessToJobObject", "AttachConsole", "AuditComputeEffectivePolicyBySid",
    "AuditEnumerateCategories", "AuditEnumeratePerUserPolicy", "AuditEnumerateSubCategories", "AuditFree",
    "AuditLookupCategoryNameW", "AuditLookupSubCategoryNameW", "AuditQueryGlobalSaclW",
    "AuditQueryPerUserPolicy", "AuditQuerySecurity", "AuditQuerySystemPolicy", "AuditSetGlobalSaclW",
    "AuditSetPerUserPolicy", "AuditSetSecurity", "AuditSetSystemPolicy", "BackupRead", "BackupSeek",
    "BackupWrite", "BaseSetLastNTError", "BindIoCompletionCallback", "BuildIoRingCancelRequest",
    "BuildIoRingFlushFile", "BuildIoRingReadFile", "BuildIoRingReadFileScatter", "BuildIoRingRegisterBuffers",
    "BuildIoRingRegisterFileHandles", "BuildIoRingWriteFile", "BuildIoRingWriteFileGather",
    "BuildTrusteeWithObjectsAndSidA", "BuildTrusteeWithObjectsAndSidW", "CLSIDFromProgID", "CLSIDFromString",
    "CallbackMayRunLong", "CancelIo", "CancelIoEx", "CancelSynchronousIo", "CancelThreadpoolIo",
    "CancelWaitableTimer", "CeipIsOptedIn", "ChangeServiceConfigA", "ChangeServiceConfigW", "CharLowerA",
    "CharLowerBuffA", "CharLowerBuffW", "CharLowerW", "CharNextA", "CharNextW", "CharPrevA", "CharPrevW",
    "CharUpperA", "CharUpperBuffA", "CharUpperBuffW", "CharUpperW", "CheckElevation", "CheckElevationEnabled",
    "CheckRemoteDebuggerPresent", "CheckTokenCapability", "CheckTokenMembership", "CheckTokenMembershipEx",
    "ClearCommBreak", "ClearCommError", "CloseHandle", "CloseIoRing", "ClosePrivateNamespace",
    "ClosePseudoConsole", "CloseServiceHandle", "CloseThreadWaitChainSession", "CloseThreadpool",
    "CloseThreadpoolCleanupGroup", "CloseThreadpoolCleanupGroupMembers", "CloseThreadpoolIo",
    "CloseThreadpoolTimer", "CloseThreadpoolWait", "CloseThreadpoolWork", "CloseTrace",
    "CoAllowUnmarshalerCLSID", "CoCreateGuid", "CoCreateInstance", "CoCreateInstanceFromApp", "CoDecodeProxy",
    "CoDecrementMTAUsage", "CoDisconnectContext", "CoFreeUnusedLibraries", "CoGetApartmentType",
    "CoGetClassObject", "CoGetInterfaceAndReleaseStream", "CoGetPSClsid", "CoIncrementMTAUsage",
    "CoInitializeEx", "CoInitializeSecurity", "CoMarshalInterThreadInterfaceInStream", "CoRegisterClassObject",
    "CoRegisterMessageFilter", "CoRegisterPSClsid", "CoRevokeClassObject", "CoTaskMemAlloc", "CoTaskMemFree",
    "CoUninitialize", "CoWaitForMultipleObjects", "CommandLineToArgvW", "CompareFileTime", "CompareStringA",
    "CompareStringEx", "CompareStringOrdinal", "CompareStringW", "ConnectNamedPipe", "ContinueDebugEvent",
    "ControlService", "ControlServiceExA", "ControlServiceExW", "ControlTraceA", "ControlTraceW",
    "ConvertFiberToThread", "ConvertSidToStringSidW", "ConvertStringSidToSidW", "ConvertThreadToFiber",
    "ConvertThreadToFiberEx", "CopyFile2", "CopyFileA", "CopyFileExA", "CopyFileExW", "CopyFileTransactedW",
    "CopyFileW", "CreateActCtxA", "CreateActCtxW", "CreateBoundaryDescriptorA", "CreateBoundaryDescriptorW",
    "CreateConsoleScreenBuffer", "CreateDirectory2A", "CreateDirectory2W", "CreateDirectoryA",
    "CreateDirectoryTransactedW", "CreateDirectoryW", "CreateErrorInfo", "CreateEventA", "CreateEventExA",
    "CreateEventExW", "CreateEventW", "CreateFiber", "CreateFiberEx", "CreateFile2", "CreateFile3",
    "CreateFileA", "CreateFileMappingA", "CreateFileMappingFromApp", "CreateFileMappingNumaA",
    "CreateFileMappingNumaW", "CreateFileMappingW", "CreateFileTransactedA", "CreateFileTransactedW",
    "CreateFileW", "CreateHardLinkA", "CreateHardLinkTransactedW", "CreateHardLinkW",
    "CreateILockBytesOnHGlobal", "CreateIoCompletionPort", "CreateIoRing", "CreateJobObjectA",
    "CreateJobObjectW", "CreateMemoryResourceNotification", "CreateMutexA", "CreateMutexExA", "CreateMutexExW",
    "CreateMutexW", "CreateNamedPipeA", "CreatePipe", "CreatePrivateNamespaceA", "CreatePrivateNamespaceW",
    "CreatePrivateObjectSecurityWithMultipleInheritance", "CreateProcessA", "CreateProcessW",
    "CreateProcessWithTokenW", "CreatePseudoConsole", "CreateRemoteThread", "CreateRemoteThreadEx",
    "CreateSemaphoreA", "CreateSemaphoreExA", "CreateSemaphoreExW", "CreateSemaphoreW", "CreateServiceA",
    "CreateServiceW", "CreateStreamOnHGlobal", "CreateSymbolicLinkA", "CreateSymbolicLinkTransactedW",
    "CreateSymbolicLinkW", "CreateThread", "CreateThreadpool", "CreateThreadpoolCleanupGroup",
    "CreateThreadpoolIo", "CreateThreadpoolTimer", "CreateThreadpoolWait", "CreateThreadpoolWork",
    "CreateTimerQueue", "CreateTimerQueueTimer", "CreateToolhelp32Snapshot", "CreateWaitableTimerA",
    "CreateWaitableTimerExA", "CreateWaitableTimerExW", "CreateWaitableTimerW", "CreateWellKnownSid",
    "CredDeleteA", "CredDeleteW", "CredEnumerateA", "CredEnumerateW", "CredFindBestCredentialA",
    "CredFindBestCredentialW", "CredFree", "CredGetSessionTypes", "CredGetTargetInfoA", "CredGetTargetInfoW",
    "CredIsMarshaledCredentialW", "CredIsProtectedA", "CredIsProtectedW", "CredMarshalCredentialA",
    "CredMarshalCredentialW", "CredProtectA", "CredProtectW", "CredReadA", "CredReadDomainCredentialsA",
    "CredReadDomainCredentialsW", "CredReadW", "CredUnmarshalCredentialA", "CredUnmarshalCredentialW",
    "CredUnprotectA", "CredUnprotectW", "CredWriteA", "CredWriteDomainCredentialsA",
    "CredWriteDomainCredentialsW", "CredWriteW", "CryptAcquireContextA", "CryptAcquireContextW",
    "CryptCreateHash", "CryptDecrypt", "CryptDeriveKey", "CryptDestroyHash", "CryptDestroyKey", "CryptEncrypt",
    "CryptGenRandom", "CryptGetHashParam", "CryptHashData", "CryptReleaseContext", "CveEventWrite",
    "DeactivateActCtx", "DebugActiveProcess", "DebugActiveProcessStop", "DebugBreak", "DecodePointer",
    "DecodeSystemPointer", "DeleteAtom", "DeleteBoundaryDescriptor", "DeleteCriticalSection", "DeleteFiber",
    "DeleteFile2A", "DeleteFile2W", "DeleteFileA", "DeleteFileTransactedW", "DeleteFileW",
    "DeletePackageDependency", "DeleteProcThreadAttributeList", "DeleteService", "DeleteTimerQueueEx",
    "DeleteTimerQueueTimer", "DeregisterEventSource", "DeviceIoControl", "DisableThreadLibraryCalls",
    "DisassociateCurrentThreadFromCallback", "DiscardVirtualMemory", "DisconnectNamedPipe",
    "DisplayConfigGetDeviceInfo", "DisplayConfigSetDeviceInfo", "DnsHostnameToComputerNameW",
    "DosDateTimeToFileTime", "DosPathToSessionPathW", "DuplicateHandle", "DuplicateToken",
    "EnableProcessOptionalXStateFeatures", "EnableTrace", "EnableTraceEx", "EnableTraceEx2", "EncodePointer",
    "EncodeSystemPointer", "EnterCriticalSection", "EnumCalendarInfoA", "EnumCalendarInfoExEx",
    "EnumDateFormatsExEx", "EnumDependentServicesA", "EnumDependentServicesW", "EnumDisplayDevicesW",
    "EnumDisplayMonitors", "EnumDisplaySettingsW", "EnumDynamicTimeZoneInformation",
    "EnumLanguageGroupLocalesA", "EnumLanguageGroupLocalesW", "EnumResourceLanguagesExA",
    "EnumResourceLanguagesExW", "EnumResourceNamesA", "EnumResourceNamesExA", "EnumResourceNamesExW",
    "EnumResourceNamesW", "EnumResourceTypesExA", "EnumResourceTypesExW", "EnumServicesStatusA",
    "EnumServicesStatusExA", "EnumServicesStatusExW", "EnumServicesStatusW", "EnumSystemFirmwareTables",
    "EnumSystemGeoID", "EnumSystemGeoNames", "EnumSystemLanguageGroupsA", "EnumSystemLanguageGroupsW",
    "EnumSystemLocalesA", "EnumSystemLocalesEx", "EnumSystemLocalesW", "EnumTimeFormatsEx", "EnumUILanguagesA",
    "EnumUILanguagesW", "EnumerateLocalComputerNamesW", "EnumerateTraceGuids", "EnumerateTraceGuidsEx",
    "EqualDomainSid", "EqualSid", "EscapeCommFunction", "EventAccessControl", "EventAccessQuery",
    "EventAccessRemove", "EventActivityIdControl", "EventEnabled", "EventProviderEnabled", "EventRegister",
    "EventSetInformation", "EventUnregister", "EventWrite", "EventWriteEx", "EventWriteString",
    "EventWriteTransfer", "ExitProcess", "ExitThread", "ExpandEnvironmentStringsA",
    "ExpandEnvironmentStringsW", "FileTimeToDosDateTime", "FileTimeToLocalFileTime", "FileTimeToSystemTime",
    "FillConsoleOutputAttribute", "FillConsoleOutputCharacterA", "FindActCtxSectionGuid",
    "FindActCtxSectionStringA", "FindActCtxSectionStringW", "FindAtomA", "FindAtomW", "FindClose",
    "FindFirstFileA", "FindFirstFileExA", "FindFirstFileExW", "FindFirstFileNameW", "FindFirstFileTransactedW",
    "FindFirstFileW", "FindFirstStreamW", "FindNLSString", "FindNLSStringEx", "FindNextFileA",
    "FindNextFileNameW", "FindNextFileW", "FindNextStreamW", "FindPackageDependency", "FindResourceA",
    "FindResourceExA", "FindResourceExW", "FindResourceW", "FindStringOrdinal", "FlsAlloc", "FlsFree",
    "FlsGetValue", "FlsGetValue2", "FlsSetValue", "FlushConsoleInputBuffer", "FlushFileBuffers",
    "FlushInstructionCache", "FlushProcessWriteBuffers", "FlushTraceA", "FlushTraceW", "FlushViewOfFile",
    "FoldStringW", "FormatMessageA", "FormatMessageW", "FreeConsole", "FreeEnvironmentStringsA",
    "FreeEnvironmentStringsW", "FreeLibrary", "FreeLibraryAndExitThread", "FreeLibraryWhenCallbackReturns",
    "FreeResource", "FreeSid", "FreeUserPhysicalPages", "GetACP", "GetActiveProcessorCount",
    "GetActiveProcessorGroupCount", "GetAppContainerAce", "GetAppContainerNamedObjectPath",
    "GetApplicationRecoveryCallback", "GetApplicationRestartSettings", "GetAtomNameA", "GetAtomNameW",
    "GetBinaryTypeA", "GetCPInfo", "GetCachedSigningLevel", "GetCalendarInfoEx", "GetCommMask",
    "GetCommModemStatus", "GetCommState", "GetCommTimeouts", "GetCommandLineA", "GetCommandLineW",
    "GetCompressedFileSizeTransactedW", "GetCompressedFileSizeW", "GetComputerNameA", "GetComputerNameExA",
    "GetComputerNameExW", "GetComputerNameW", "GetConsoleCP", "GetConsoleCursorInfo", "GetConsoleHistoryInfo",
    "GetConsoleMode", "GetConsoleOriginalTitleA", "GetConsoleOriginalTitleW", "GetConsoleOutputCP",
    "GetConsoleProcessList", "GetConsoleScreenBufferInfo", "GetConsoleScreenBufferInfoEx",
    "GetConsoleSelectionInfo", "GetConsoleTitleA", "GetCurrencyFormatEx", "GetCurrentActCtx",
    "GetCurrentConsoleFontEx", "GetCurrentDirectoryA", "GetCurrentDirectoryW", "GetCurrentPackageId",
    "GetCurrentProcess", "GetCurrentProcessExplicitAppUserModelID", "GetCurrentProcessId",
    "GetCurrentProcessorNumber", "GetCurrentProcessorNumberEx", "GetCurrentThread", "GetCurrentThreadId",
    "GetCurrentThreadStackLimits", "GetDateFormatA", "GetDateFormatEx", "GetDateFormatW",
    "GetDeveloperDriveEnablementState", "GetDiskFreeSpaceA", "GetDiskFreeSpaceExA", "GetDiskFreeSpaceExW",
    "GetDiskFreeSpaceW", "GetDisplayConfigBufferSizes", "GetDllDirectoryW", "GetDriveTypeA", "GetDriveTypeW",
    "GetDurationFormatEx", "GetDynamicTimeZoneInformation", "GetDynamicTimeZoneInformationEffectiveYears",
    "GetEnvironmentStrings", "GetEnvironmentStringsW", "GetEnvironmentVariableA", "GetEnvironmentVariableW",
    "GetErrorInfo", "GetErrorMode", "GetEventLogInformation", "GetExitCodeProcess", "GetExitCodeThread",
    "GetFileAttributesA", "GetFileAttributesExA", "GetFileAttributesExW", "GetFileAttributesTransactedA",
    "GetFileAttributesTransactedW", "GetFileAttributesW", "GetFileInformationByHandle",
    "GetFileInformationByHandleEx", "GetFileInformationByName", "GetFileMUIInfo", "GetFileMUIPath",
    "GetFileSecurityA", "GetFileSize", "GetFileSizeEx", "GetFileTime", "GetFileType", "GetFileVersionInfoA",
    "GetFileVersionInfoExW", "GetFileVersionInfoSizeA", "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW",
    "GetFileVersionInfoW", "GetFinalPathNameByHandleA", "GetFinalPathNameByHandleW",
    "GetFirmwareEnvironmentVariableA", "GetFirmwareEnvironmentVariableExA",
    "GetFirmwareEnvironmentVariableExW", "GetFirmwareEnvironmentVariableW", "GetFirmwareType",
    "GetFullPathNameA", "GetFullPathNameTransactedW", "GetFullPathNameW", "GetGeoInfoA", "GetGeoInfoEx",
    "GetGeoInfoW", "GetHGlobalFromStream", "GetHandleInformation", "GetIdForPackageDependencyContext",
    "GetIoRingInfo", "GetLargePageMinimum", "GetLargestConsoleWindowSize", "GetLastError", "GetLocalTime",
    "GetLocaleInfoA", "GetLocaleInfoEx", "GetLocaleInfoW", "GetLogicalDriveStringsA",
    "GetLogicalDriveStringsW", "GetLogicalDrives", "GetLogicalProcessorInformation",
    "GetLogicalProcessorInformationEx", "GetLongPathNameA", "GetLongPathNameTransactedW", "GetLongPathNameW",
    "GetMachineTypeAttributes", "GetMaximumProcessorCount", "GetMaximumProcessorGroupCount",
    "GetMemoryErrorHandlingCapabilities", "GetMemoryNumaClosestInitiatorNode",
    "GetMemoryNumaPerformanceInformation", "GetModuleFileNameA", "GetModuleFileNameW", "GetModuleHandleA",
    "GetModuleHandleExA", "GetModuleHandleExW", "GetModuleHandleW", "GetMonitorInfoW", "GetNLSVersion",
    "GetNLSVersionEx", "GetNamedPipeClientComputerNameA", "GetNamedPipeClientComputerNameW",
    "GetNamedPipeClientProcessId", "GetNamedPipeServerProcessId", "GetNativeSystemInfo",
    "GetNumaAvailableMemoryNodeEx", "GetNumaHighestNodeNumber", "GetNumaNodeProcessorMask",
    "GetNumaNodeProcessorMaskEx", "GetNumaProcessorNodeEx", "GetNumaProximityNodeEx", "GetNumberFormatEx",
    "GetNumberOfConsoleMouseButtons", "GetOEMCP", "GetPackageDependencyInformation",
    "GetPackageGraphRevisionId", "GetPhysicallyInstalledSystemMemory", "GetPrivateProfileIntA",
    "GetPrivateProfileIntW", "GetPrivateProfileSectionA", "GetPrivateProfileSectionW",
    "GetPrivateProfileStringA", "GetPrivateProfileStringW", "GetProcAddress", "GetProcessAffinityMask",
    "GetProcessDefaultCpuSets", "GetProcessGroupAffinity", "GetProcessHandleCount", "GetProcessHeap",
    "GetProcessHeaps", "GetProcessId", "GetProcessIdOfThread", "GetProcessInformation", "GetProcessIoCounters",
    "GetProcessMitigationPolicy", "GetProcessPreferredUILanguages", "GetProcessPriorityBoost",
    "GetProcessTimes", "GetProcessVersion", "GetProcessWorkingSetSizeEx", "GetProcessesUsingPackageDependency",
    "GetProcessorSystemCycleTime", "GetProductInfo", "GetProfileIntW", "GetProfileStringA",
    "GetProfileStringW", "GetQueuedCompletionStatus", "GetQueuedCompletionStatusEx",
    "GetResolvedPackageFullNameForPackageDependency", "GetResolvedPackageFullNameForPackageDependency2",
    "GetRuntimeAttestationReport", "GetSecurityDescriptorRMControl", "GetServiceDisplayNameA",
    "GetServiceDisplayNameW", "GetServiceKeyNameA", "GetServiceKeyNameW", "GetShortPathNameA",
    "GetShortPathNameW", "GetStartupInfoA", "GetStartupInfoW", "GetStdHandle", "GetStringScripts",
    "GetStringTypeA", "GetStringTypeExA", "GetStringTypeExW", "GetStringTypeW", "GetSystemCpuSetInformation",
    "GetSystemDefaultLCID", "GetSystemDefaultLangID", "GetSystemDefaultLocaleName",
    "GetSystemDefaultUILanguage", "GetSystemDirectoryA", "GetSystemDirectoryW", "GetSystemFileCacheSize",
    "GetSystemFirmwareTable", "GetSystemInfo", "GetSystemMetrics", "GetSystemPreferredUILanguages",
    "GetSystemTime", "GetSystemTimeAsFileTime", "GetSystemTimePreciseAsFileTime", "GetSystemTimes",
    "GetSystemWindowsDirectoryA", "GetSystemWindowsDirectoryW", "GetSystemWow64DirectoryA",
    "GetSystemWow64DirectoryW", "GetTempFileNameA", "GetTempFileNameW", "GetTempPath2A", "GetTempPath2W",
    "GetTempPathA", "GetTempPathW", "GetThreadContext", "GetThreadDescription",
    "GetThreadEnabledXStateFeatures", "GetThreadErrorMode", "GetThreadGroupAffinity", "GetThreadIOPendingFlag",
    "GetThreadId", "GetThreadIdealProcessorEx", "GetThreadInformation", "GetThreadLocale",
    "GetThreadPreferredUILanguages", "GetThreadPriority", "GetThreadPriorityBoost", "GetThreadSelectedCpuSets",
    "GetThreadUILanguage", "GetThreadWaitChain", "GetTickCount", "GetTickCount64", "GetTimeFormatEx",
    "GetTimeZoneInformation", "GetTimeZoneInformationForYear", "GetTokenInformation", "GetTraceEnableFlags",
    "GetTraceEnableLevel", "GetTraceLoggerHandle", "GetUILanguageInfo", "GetUserDefaultLCID",
    "GetUserDefaultLangID", "GetUserDefaultLocaleName", "GetUserDefaultUILanguage", "GetUserGeoID",
    "GetUserNameA", "GetUserNameW", "GetUserPreferredUILanguages", "GetVersion", "GetVersionExA",
    "GetVersionExW", "GetVolumeInformationA", "GetVolumeInformationByHandleW", "GetVolumeInformationW",
    "GetVolumePathNamesForVolumeNameA", "GetVolumePathNamesForVolumeNameW", "GetWindowsAccountDomainSid",
    "GetWindowsDirectoryA", "GetWindowsDirectoryW", "GetWriteWatch", "GlobalAddAtomA", "GlobalAddAtomW",
    "GlobalAlloc", "GlobalDeleteAtom", "GlobalFindAtomA", "GlobalFindAtomW", "GlobalFlags", "GlobalFree",
    "GlobalGetAtomNameA", "GlobalGetAtomNameW", "GlobalHandle", "GlobalLock", "GlobalMemoryStatus",
    "GlobalMemoryStatusEx", "GlobalReAlloc", "GlobalSize", "GlobalUnlock", "HeapAlloc", "HeapCompact",
    "HeapCreate", "HeapDestroy", "HeapFree", "HeapQueryInformation", "HeapReAlloc", "HeapSetInformation",
    "HeapSize", "HeapValidate", "IIDFromString", "IStream_Copy", "IStream_Read", "IStream_ReadStr",
    "IStream_Reset", "IStream_Size", "IStream_Write", "IStream_WriteStr", "IUnknown_AtomicRelease",
    "IUnknown_GetSite", "IUnknown_QueryService", "IUnknown_Set", "IUnknown_SetSite",
    "ImpersonateAnonymousToken", "ImpersonateSelf", "InitOnceBeginInitialize", "InitOnceComplete",
    "InitOnceExecuteOnce", "InitOnceInitialize", "InitializeAcl", "InitializeConditionVariable",
    "InitializeContext2", "InitializeCriticalSection", "InitializeCriticalSectionAndSpinCount",
    "InitializeCriticalSectionEx", "InitializeProcThreadAttributeList", "InitializeSListHead",
    "InitializeSRWLock", "InitializeSecurityDescriptor", "InitiateShutdownA", "InitiateShutdownW",
    "InitiateSystemShutdownExA", "InitiateSystemShutdownExW", "InterlockedCompareExchange",
    "InterlockedCompareExchange64", "InterlockedDecrement", "InterlockedExchange", "InterlockedExchangeAdd",
    "InterlockedFlushSList", "InterlockedIncrement", "InterlockedPopEntrySList", "InterlockedPushEntrySList",
    "InterlockedPushListSListEx", "IsDBCSLeadByte", "IsDBCSLeadByteEx", "IsDebuggerPresent",
    "IsIoRingOpSupported", "IsNLSDefinedString", "IsNormalizedString", "IsOS", "IsProcessCritical",
    "IsProcessInJob", "IsProcessorFeaturePresent", "IsSystemResumeAutomatic", "IsThreadAFiber",
    "IsThreadpoolTimerSet", "IsUserCetAvailableInEnvironment", "IsValidCodePage", "IsValidLanguageGroup",
    "IsValidLocale", "IsValidLocaleName", "IsValidNLSVersion", "IsValidRelativeSecurityDescriptor",
    "IsWellKnownSid", "IsWow64GuestMachineSupported", "IsWow64Process", "IsWow64Process2",
    "K32EmptyWorkingSet", "K32EnumDeviceDrivers", "K32EnumPageFilesA", "K32EnumPageFilesW",
    "K32EnumProcessModules", "K32EnumProcessModulesEx", "K32EnumProcesses", "K32GetDeviceDriverBaseNameA",
    "K32GetDeviceDriverBaseNameW", "K32GetDeviceDriverFileNameA", "K32GetDeviceDriverFileNameW",
    "K32GetMappedFileNameA", "K32GetMappedFileNameW", "K32GetModuleBaseNameA", "K32GetModuleBaseNameW",
    "K32GetModuleFileNameExA", "K32GetModuleFileNameExW", "K32GetModuleInformation", "K32GetPerformanceInfo",
    "K32GetProcessImageFileNameA", "K32GetProcessImageFileNameW", "K32GetProcessMemoryInfo", "K32GetWsChanges",
    "K32GetWsChangesEx", "K32InitializeProcessForWsWatch", "K32QueryWorkingSet", "K32QueryWorkingSetEx",
    "LCIDToLocaleName", "LCMapStringA", "LCMapStringEx", "LCMapStringW", "LeaveCriticalSection",
    "LeaveCriticalSectionWhenCallbackReturns", "LoadLibraryA", "LoadLibraryExA", "LoadLibraryExW",
    "LoadLibraryW", "LoadPackagedLibrary", "LoadResource", "LoadStringA", "LoadStringW", "LocalAlloc",
    "LocalFileTimeToFileTime", "LocalFileTimeToLocalSystemTime", "LocalFree", "LocalLock", "LocalReAlloc",
    "LocalSystemTimeToLocalFileTime", "LocalUnlock", "LocaleNameToLCID", "LockFile", "LockFileEx",
    "LockResource", "LogonUserExA", "LogonUserExW", "LookupAccountNameA", "LookupAccountSidA",
    "LookupAccountSidW", "LookupPrivilegeNameA", "LookupPrivilegeValueA", "LookupPrivilegeValueW",
    "LsaAddAccountRights", "LsaClose", "LsaICLookupNamesWithCreds", "LsaICLookupSidsWithCreds",
    "LsaLookupNames2", "LsaLookupSids2", "LsaManageSidNameMapping", "LsaOpenPolicy", "MakeAbsoluteSD2",
    "MapUserPhysicalPages", "MapViewOfFile", "MapViewOfFileEx", "MapViewOfFileFromApp", "Module32First",
    "Module32FirstW", "Module32Next", "Module32NextW", "MoveFileA", "MoveFileExA", "MoveFileExW",
    "MoveFileTransactedW", "MoveFileW", "MoveFileWithProgressA", "MoveFileWithProgressW", "MulDiv",
    "MultiByteToWideChar", "NeedCurrentDirectoryForExePathA", "NeedCurrentDirectoryForExePathW",
    "NormalizeString", "NotifyServiceStatusChangeA", "NotifyServiceStatusChangeW", "OOBEComplete",
    "OfferVirtualMemory", "OleFlushClipboard", "OleIsCurrentClipboard", "OpenEventA", "OpenEventW", "OpenFile",
    "OpenFileById", "OpenMutexA", "OpenMutexW", "OpenPrivateNamespaceA", "OpenPrivateNamespaceW",
    "OpenProcess", "OpenProcessToken", "OpenSCManagerA", "OpenSCManagerW", "OpenServiceA", "OpenServiceW",
    "OpenThread", "OpenThreadToken", "OpenThreadWaitChainSession", "OpenTraceA", "OpenTraceW",
    "OpenWaitableTimerA", "OpenWaitableTimerW", "OutputDebugStringA", "OutputDebugStringW", "ParseURLA",
    "ParseURLW", "PathCreateFromUrlAlloc", "PathFindExtensionA", "PathFindExtensionW", "PathFindFileNameA",
    "PathFindFileNameW", "PathMatchSpecExA", "PathMatchSpecExW", "PeekConsoleInputA", "PeekNamedPipe",
    "PerfAddCounters", "PerfCloseQueryHandle", "PerfCreateInstance", "PerfDecrementULongCounterValue",
    "PerfDecrementULongLongCounterValue", "PerfDeleteCounters", "PerfDeleteInstance",
    "PerfEnumerateCounterSet", "PerfEnumerateCounterSetInstances", "PerfIncrementULongCounterValue",
    "PerfIncrementULongLongCounterValue", "PerfOpenQueryHandle", "PerfQueryCounterData",
    "PerfQueryCounterInfo", "PerfQueryCounterSetRegistrationInfo", "PerfQueryInstance",
    "PerfSetCounterRefValue", "PerfSetCounterSetInfo", "PerfSetULongCounterValue",
    "PerfSetULongLongCounterValue", "PerfStartProvider", "PerfStartProviderEx", "PerfStopProvider",
    "PopIoRingCompletion", "PostQueuedCompletionStatus", "PowerClearRequest", "PowerCreateRequest",
    "PowerDeterminePlatformRoleEx", "PowerGetActiveScheme", "PowerReadACValue", "PowerReadDCValue",
    "PowerRegisterForEffectivePowerModeNotifications", "PowerRegisterSuspendResumeNotification",
    "PowerSetActiveScheme", "PowerSetRequest", "PowerSettingRegisterNotification",
    "PowerSettingUnregisterNotification", "PowerUnregisterFromEffectivePowerModeNotifications",
    "PowerUnregisterSuspendResumeNotification", "PowerWriteACValueIndex", "PowerWriteDCValueIndex",
    "PrefetchVirtualMemory", "Process32First", "Process32FirstW", "Process32Next", "Process32NextW",
    "ProcessIdToSessionId", "ProcessTrace", "ProgIDFromCLSID", "PssCaptureSnapshot", "PssDuplicateSnapshot",
    "PssFreeSnapshot", "PssQuerySnapshot", "PssWalkMarkerCreate", "PssWalkMarkerFree",
    "PssWalkMarkerGetPosition", "PssWalkMarkerSeekToBeginning", "PssWalkMarkerSetPosition", "PssWalkSnapshot",
    "PurgeComm", "QISearch", "QueryActCtxSettingsW", "QueryActCtxW", "QueryAllTracesA", "QueryAllTracesW",
    "QueryDepthSList", "QueryDisplayConfig", "QueryFullProcessImageNameA", "QueryFullProcessImageNameW",
    "QueryIdleProcessorCycleTime", "QueryIdleProcessorCycleTimeEx", "QueryIoRingCapabilities",
    "QueryMemoryResourceNotification", "QueryPerformanceCounter", "QueryPerformanceFrequency",
    "QueryProcessAffinityUpdateMode", "QueryProcessCycleTime", "QueryProtectedPolicy",
    "QuerySecurityAccessMask", "QueryServiceConfigA", "QueryServiceConfigW", "QueryServiceStatus",
    "QueryServiceStatusEx", "QueryThreadCycleTime", "QueryThreadpoolStackInformation", "QueryTraceA",
    "QueryTraceProcessingHandle", "QueryTraceW", "QueryUnbiasedInterruptTime", "QueueUserAPC", "QueueUserAPC2",
    "QueueUserWorkItem", "RaiseException", "RaiseFailFastException", "ReOpenFile", "ReadConsoleA",
    "ReadConsoleInputA", "ReadConsoleInputW", "ReadConsoleOutputA", "ReadConsoleW", "ReadDirectoryChangesExW",
    "ReadDirectoryChangesW", "ReadFile", "ReadFileEx", "ReadProcessMemory", "ReclaimVirtualMemory",
    "RegCloseKey", "RegCopyTreeA", "RegCopyTreeW", "RegCreateKeyA", "RegCreateKeyExA", "RegCreateKeyExW",
    "RegCreateKeyTransactedA", "RegCreateKeyTransactedW", "RegCreateKeyW", "RegDeleteKeyA", "RegDeleteKeyExA",
    "RegDeleteKeyExW", "RegDeleteKeyTransactedA", "RegDeleteKeyTransactedW", "RegDeleteKeyValueA",
    "RegDeleteKeyValueW", "RegDeleteKeyW", "RegDeleteTreeA", "RegDeleteTreeW", "RegDisablePredefinedCache",
    "RegDisablePredefinedCacheEx", "RegEnumKeyExA", "RegEnumKeyExW", "RegFlushKey", "RegGetValueA",
    "RegGetValueW", "RegLoadAppKeyA", "RegLoadAppKeyW", "RegLoadMUIStringA", "RegLoadMUIStringW",
    "RegOpenCurrentUser", "RegOpenKeyA", "RegOpenKeyExA", "RegOpenKeyExW", "RegOpenKeyTransactedA",
    "RegOpenKeyTransactedW", "RegOpenKeyW", "RegOpenUserClassesRoot", "RegQueryInfoKeyW", "RegQueryValueA",
    "RegQueryValueExA", "RegQueryValueExW", "RegQueryValueW", "RegSaveKeyExA", "RegSaveKeyExW",
    "RegSetKeyValueA", "RegSetKeyValueW", "RegSetValueA", "RegSetValueExA", "RegSetValueExW", "RegSetValueW",
    "RegisterApplicationRestart", "RegisterBadMemoryNotification", "RegisterEventSourceA",
    "RegisterServiceCtrlHandlerA", "RegisterServiceCtrlHandlerExA", "RegisterServiceCtrlHandlerExW",
    "RegisterServiceCtrlHandlerW", "RegisterTraceGuidsA", "RegisterTraceGuidsW",
    "RegisterWaitChainCOMCallback", "RegisterWaitForSingleObject", "RegisterWaitForSingleObjectEx",
    "RegisterWaitUntilOOBECompleted", "ReleaseActCtx", "ReleaseMutex", "ReleaseMutexWhenCallbackReturns",
    "ReleasePseudoConsole", "ReleaseSRWLockExclusive", "ReleaseSRWLockShared", "ReleaseSemaphore",
    "ReleaseSemaphoreWhenCallbackReturns", "RemoveDirectory2A", "RemoveDirectory2W", "RemoveDirectoryA",
    "RemoveDirectoryTransactedW", "RemoveDirectoryW", "RemoveDllDirectory",
    "RemoveLocalAlternateComputerNameW", "RemovePackageDependency", "RemoveTraceCallback",
    "RemoveVectoredContinueHandler", "RemoveVectoredExceptionHandler", "ReplaceFileA", "ReplaceFileW",
    "ReportEventA", "ResetEvent", "ResetWriteWatch", "ResizePseudoConsole", "ResolveDelayLoadedAPI",
    "ResolveDelayLoadsFromDll", "ResolveLocaleName", "RestoreLastError", "ResumeThread", "RoGetAgileReference",
    "RtlAddFunctionTable", "RtlCaptureContext", "RtlCaptureStackBackTrace", "RtlCompareMemory",
    "RtlDeleteFunctionTable", "RtlInstallFunctionTableCallback", "RtlIsEcCode", "RtlLookupFunctionEntry",
    "RtlPcToFileHeader", "RtlRaiseException", "RtlRestoreContext", "RtlUnwind", "RtlUnwindEx",
    "RtlVirtualUnwind", "RtlVirtualUnwind2", "SHAnsiToAnsi", "SHAnsiToUnicode", "SHAssocEnumHandlers",
    "SHAssocEnumHandlersForProtocolByApplication", "SHBindToFolderIDListParent",
    "SHBindToFolderIDListParentEx", "SHBindToObject", "SHCreateItemFromIDList", "SHCreateItemFromParsingName",
    "SHCreateItemWithParent", "SHCreateMemStream", "SHCreateShellItemArrayFromIDLists",
    "SHCreateShellItemArrayFromShellItem", "SHCreateThreadWithHandle", "SHDeleteKeyW", "SHDeleteValueW",
    "SHGetFileInfoW", "SHGetFolderPathA", "SHGetFolderPathW", "SHGetIDListFromObject", "SHGetKnownFolderPath",
    "SHGetNameFromIDList", "SHRegGetIntW", "SHSetKnownFolderPath", "SHUnicodeToAnsi", "SHUnicodeToUnicode",
    "ScrollConsoleScreenBufferA", "SearchPathA", "SearchPathW", "SetCachedSigningLevel", "SetCommBreak",
    "SetCommMask", "SetCommState", "SetCommTimeouts", "SetComputerNameExA", "SetComputerNameExW",
    "SetConsoleActiveScreenBuffer", "SetConsoleCP", "SetConsoleCtrlHandler", "SetConsoleCursorInfo",
    "SetConsoleCursorPosition", "SetConsoleHistoryInfo", "SetConsoleMode", "SetConsoleOutputCP",
    "SetConsoleScreenBufferInfoEx", "SetConsoleScreenBufferSize", "SetConsoleTextAttribute",
    "SetConsoleTitleA", "SetConsoleWindowInfo", "SetCurrentConsoleFontEx", "SetCurrentDirectoryA",
    "SetCurrentDirectoryW", "SetCurrentProcessExplicitAppUserModelID", "SetDefaultDllDirectories",
    "SetDllDirectoryA", "SetDllDirectoryW", "SetDynamicTimeZoneInformation", "SetEndOfFile",
    "SetEntriesInAclW", "SetEnvironmentStringsA", "SetEnvironmentStringsW", "SetEnvironmentVariableA",
    "SetEnvironmentVariableW", "SetErrorInfo", "SetErrorMode", "SetEvent", "SetEventWhenCallbackReturns",
    "SetFileApisToOEM", "SetFileAttributesA", "SetFileAttributesTransactedW", "SetFileAttributesW",
    "SetFileCompletionNotificationModes", "SetFileInformationByHandle", "SetFileIoOverlappedRange",
    "SetFilePointer", "SetFilePointerEx", "SetFileSecurityA", "SetFileTime", "SetFileValidData",
    "SetFirmwareEnvironmentVariableA", "SetFirmwareEnvironmentVariableExA",
    "SetFirmwareEnvironmentVariableExW", "SetFirmwareEnvironmentVariableW", "SetHandleCount",
    "SetIoRingCompletionEvent", "SetLastError", "SetLocalPrimaryComputerNameW", "SetPriorityClass",
    "SetProcessAffinityMask", "SetProcessAffinityUpdateMode", "SetProcessDefaultCpuSets",
    "SetProcessDynamicEHContinuationTargets", "SetProcessDynamicEnforcedCetCompatibleRanges",
    "SetProcessInformation", "SetProcessMitigationPolicy", "SetProcessPreferredUILanguages",
    "SetProcessPriorityBoost", "SetProcessWorkingSetSizeEx", "SetProtectedPolicy", "SetSecurityAccessMask",
    "SetSecurityDescriptorDacl", "SetSecurityDescriptorGroup", "SetSecurityDescriptorOwner",
    "SetSecurityDescriptorRMControl", "SetServiceStatus", "SetStdHandle", "SetStdHandleEx",
    "SetSystemFileCacheSize", "SetSystemTimeAdjustment", "SetThreadAffinityMask", "SetThreadContext",
    "SetThreadDescription", "SetThreadErrorMode", "SetThreadExecutionState", "SetThreadGroupAffinity",
    "SetThreadIdealProcessor", "SetThreadIdealProcessorEx", "SetThreadInformation", "SetThreadLocale",
    "SetThreadPreferredUILanguages", "SetThreadPriority", "SetThreadPriorityBoost", "SetThreadSelectedCpuSets",
    "SetThreadStackGuarantee", "SetThreadpoolStackInformation", "SetThreadpoolThreadMaximum",
    "SetThreadpoolThreadMinimum", "SetThreadpoolTimer", "SetThreadpoolWait", "SetTraceCallback",
    "SetUnhandledExceptionFilter", "SetUserGeoID", "SetUserGeoName", "SetWaitableTimer", "SetWaitableTimerEx",
    "SetupComm", "SignalObjectAndWait", "SizeofResource", "Sleep", "SleepConditionVariableCS",
    "SleepConditionVariableSRW", "SleepEx", "StartServiceA", "StartServiceCtrlDispatcherA",
    "StartServiceCtrlDispatcherW", "StartServiceW", "StartThreadpoolIo", "StartTraceA", "StartTraceW",
    "StgCreateDocfile", "StgCreateDocfileOnILockBytes", "StgOpenStorage", "StgOpenStorageOnILockBytes",
    "StopTraceA", "StopTraceW", "StrCmpNCA", "StrCmpNCW", "StrCmpNICA", "StrCmpNICW", "StringFromCLSID",
    "StringFromGUID2", "StringFromIID", "SubmitIoRing", "SubmitThreadpoolWork", "SuspendThread",
    "SwitchToFiber", "SwitchToThread", "SystemFunction036", "SystemFunction040", "SystemFunction041",
    "SystemParametersInfoW", "SystemTimeToFileTime", "SystemTimeToTzSpecificLocalTime",
    "SystemTimeToTzSpecificLocalTimeEx", "TerminateProcess", "TerminateThread", "Thread32First",
    "Thread32Next", "TlsAlloc", "TlsFree", "TlsGetValue", "TlsGetValue2", "TlsSetValue", "TraceEvent",
    "TraceMessage", "TraceMessageVa", "TraceQueryInformation", "TraceSetInformation",
    "TryAcquireSRWLockExclusive", "TryAcquireSRWLockShared", "TryCreatePackageDependency",
    "TryCreatePackageDependency2", "TryEnterCriticalSection", "TrySubmitThreadpoolCallback",
    "TzSpecificLocalTimeToSystemTime", "TzSpecificLocalTimeToSystemTimeEx", "UnhandledExceptionFilter",
    "UnlockFile", "UnlockFileEx", "UnmapViewOfFile", "UnmapViewOfFileEx", "UnregisterApplicationRestart",
    "UnregisterBadMemoryNotification", "UnregisterTraceGuids", "UnregisterWait", "UnregisterWaitEx",
    "UnregisterWaitUntilOOBECompleted", "UpdateProcThreadAttribute", "UpdateTraceA", "UpdateTraceW",
    "UrlFixupW", "VerQueryValueA", "VerQueryValueW", "VerSetConditionMask", "VerifyScripts",
    "VerifyVersionInfoA", "VerifyVersionInfoW", "VirtualAlloc", "VirtualAllocEx", "VirtualAllocExNuma",
    "VirtualFree", "VirtualFreeEx", "VirtualLock", "VirtualProtect", "VirtualProtectEx", "VirtualQuery",
    "VirtualQueryEx", "VirtualUnlock", "WTSGetActiveConsoleSessionId", "WaitCommEvent", "WaitForDebugEvent",
    "WaitForDebugEventEx", "WaitForMultipleObjects", "WaitForMultipleObjectsEx", "WaitForSingleObject",
    "WaitForSingleObjectEx", "WaitForThreadpoolIoCallbacks", "WaitForThreadpoolTimerCallbacks",
    "WaitForThreadpoolWaitCallbacks", "WaitForThreadpoolWorkCallbacks", "WaitOnAddress", "WaitServiceState",
    "WakeAllConditionVariable", "WakeByAddressAll", "WakeByAddressSingle", "WakeConditionVariable",
    "WerGetFlags", "WerRegisterAdditionalProcess", "WerRegisterAppLocalDump", "WerRegisterCustomMetadata",
    "WerRegisterExcludedMemoryBlock", "WerRegisterFile", "WerRegisterMemoryBlock",
    "WerRegisterRuntimeExceptionModule", "WerSetFlags", "WerUnregisterAdditionalProcess",
    "WerUnregisterAppLocalDump", "WerUnregisterCustomMetadata", "WerUnregisterExcludedMemoryBlock",
    "WerUnregisterFile", "WerUnregisterMemoryBlock", "WerUnregisterRuntimeExceptionModule",
    "WideCharToMultiByte", "Wow64DisableWow64FsRedirection", "Wow64EnableWow64FsRedirection",
    "Wow64GetThreadContext", "Wow64RevertWow64FsRedirection", "Wow64SetThreadContext", "Wow64SuspendThread",
    "WriteConsoleA", "WriteConsoleInputA", "WriteConsoleOutputA", "WriteConsoleOutputAttribute",
    "WriteConsoleOutputW", "WriteConsoleW", "WriteFile", "WriteFileEx", "WritePrivateProfileStringA",
    "WritePrivateProfileStringW", "WriteProcessMemory", "ZombifyActCtx", "_CIatan2", "_CIfmod", "_CIsqrt",
    "_CrtDbgReport", "_CrtDbgReportW", "_CrtDumpMemoryLeaks", "_CrtSetDbgFlag", "_CrtSetReportFile",
    "_CrtSetReportHook", "_CrtSetReportMode", "_CxxThrowException", "_Exit", "_XcptFilter",
    "__C_specific_handler", "__CxxFrameHandler", "__CxxFrameHandler2", "__CxxFrameHandler3",
    "__CxxFrameHandler4", "__RTCastToVoid", "__RTDynamicCast", "__RTtypeid", "___lc_codepage_func",
    "___mb_cur_max_func", "__acrt_iob_func", "__current_exception", "__current_exception_context",
    "__intrinsic_setjmp", "__isascii", "__iscsym", "__iscsymf", "__libm_sse2_log10f", "__libm_sse2_logf",
    "__p___argc", "__p___argv", "__p___wargv", "__p__acmdln", "__p__commode", "__p__environ", "__p__fmode",
    "__p__wcmdln", "__p__wenviron", "__processing_throw", "__setusermatherr", "__std_exception_copy",
    "__std_exception_destroy", "__std_terminate", "__std_type_info_compare", "__std_type_info_destroy_list",
    "__std_type_info_hash", "__std_type_info_name", "__stdio_common_vfprintf", "__stdio_common_vfprintf_s",
    "__stdio_common_vfscanf", "__stdio_common_vfwprintf", "__stdio_common_vfwprintf_s",
    "__stdio_common_vfwscanf", "__stdio_common_vsnprintf_s", "__stdio_common_vsnwprintf_s",
    "__stdio_common_vsprintf", "__stdio_common_vsprintf_s", "__stdio_common_vsscanf",
    "__stdio_common_vswprintf", "__stdio_common_vswprintf_s", "__stdio_common_vswscanf", "__toascii",
    "__uncaught_exception", "__uncaught_exceptions", "_access", "_access_s", "_aligned_free",
    "_aligned_malloc", "_aligned_offset_malloc", "_aligned_offset_realloc", "_atoi64", "_beginthread",
    "_beginthreadex", "_c_exit", "_callnewh", "_calloc_dbg", "_cexit", "_chdir", "_chgsign", "_chmod",
    "_chsize", "_chsize_s", "_clearfp", "_close", "_commit", "_configthreadlocale", "_configure_narrow_argv",
    "_configure_wide_argv", "_control87", "_controlfp", "_controlfp_s", "_copysign", "_create_locale",
    "_crt_at_quick_exit", "_crt_atexit", "_ctime32_s", "_ctime64", "_ctime64_s", "_dup", "_dupenv_s",
    "_endthread", "_endthreadex", "_errno", "_except1", "_except_handler3", "_except_handler4_common",
    "_execute_onexit_table", "_exit", "_filelength", "_filelengthi64", "_fileno", "_findclose", "_findfirst32",
    "_findfirst32i64", "_findfirst64", "_findfirst64i32", "_findnext32", "_findnext32i64", "_findnext64",
    "_findnext64i32", "_free_dbg", "_free_locale", "_fseeki64", "_fstat32", "_fstat32i64", "_fstat64",
    "_fstat64i32", "_ftelli64", "_fullpath", "_get_fmode", "_get_initial_narrow_environment",
    "_get_initial_wide_environment", "_get_invalid_parameter_handler", "_get_narrow_winmain_command_line",
    "_get_osfhandle", "_get_stream_buffer_pointers", "_get_terminate",
    "_get_thread_local_invalid_parameter_handler", "_get_wide_winmain_command_line", "_getcwd", "_getdcwd",
    "_gmtime32_s", "_gmtime64", "_gmtime64_s", "_heapchk", "_hypot", "_i64toa", "_i64toa_s", "_i64tow",
    "_i64tow_s", "_initialize_narrow_environment", "_initialize_onexit_table", "_initialize_wide_environment",
    "_initterm", "_initterm_e", "_invalid_parameter_noinfo", "_invalid_parameter_noinfo_noreturn",
    "_invoke_watson", "_isatty", "_isctype", "_ismbblead", "_itoa", "_itoa_s", "_itow", "_itow_s", "_j0",
    "_j1", "_jn", "_kbhit", "_lclose", "_lcreat", "_lfind", "_libm_sse2_sqrt_precise", "_llseek",
    "_local_unwind", "_local_unwind4", "_localtime32_s", "_localtime64", "_localtime64_s", "_lock_file",
    "_lopen", "_lread", "_lsearch", "_lseek", "_lseeki64", "_ltoa", "_ltoa_s", "_ltow", "_ltow_s", "_lwrite",
    "_makepath", "_makepath_s", "_malloc_dbg", "_mbscat_s", "_mbscat_s_l", "_mbschr", "_mbscmp", "_mbscpy_s",
    "_mbscpy_s_l", "_mbsdec", "_mbsdup", "_mbsicmp", "_mbsicoll", "_mbsinc", "_mbslen", "_mbslwr", "_mbslwr_s",
    "_mbslwr_s_l", "_mbsnbcat_s", "_mbsnbcat_s_l", "_mbsnbcmp", "_mbsnbcpy", "_mbsnbcpy_s", "_mbsnbcpy_s_l",
    "_mbsnbicmp", "_mbsnbset", "_mbsncat", "_mbsncat_s", "_mbsncat_s_l", "_mbsncmp", "_mbsncpy", "_mbsncpy_s",
    "_mbsncpy_s_l", "_mbsnextc", "_mbsnicmp", "_mbsninc", "_mbsnset", "_mbspbrk", "_mbsrchr", "_mbsrev",
    "_mbsset", "_mbsspn", "_mbsspnp", "_mbsstr", "_mbstok", "_mbstok_s", "_mbstok_s_l", "_mbsupr", "_mbsupr_s",
    "_mbsupr_s_l", "_mbtowc_l", "_memccpy", "_memicmp", "_memicmp_l", "_mkdir", "_msize", "_nextafter",
    "_o___std_exception_copy", "_o___std_exception_destroy", "_o___std_type_info_destroy_list",
    "_o___std_type_info_name", "_o__chdir", "_o__fstat32", "_o__fstat32i64", "_o__fstat64i32", "_o__get_fmode",
    "_o__get_stream_buffer_pointers", "_o__get_terminate", "_o__getcwd", "_o__getdcwd", "_o__resetstkoflw",
    "_o__seh_filter_dll", "_o__seh_filter_exe", "_o__set_abort_behavior", "_o__set_fmode", "_o__utime32",
    "_o__utime64", "_o__wchdir", "_o__wchmod", "_o__wfopen", "_o__wfopen_s", "_o__wfreopen", "_o__wfreopen_s",
    "_o__wfullpath", "_o__wgetcwd", "_o__wgetdcwd", "_o__wmakepath", "_o__wmkdir", "_o__wremove", "_o__wrmdir",
    "_o__wsplitpath", "_o__wtmpnam_s", "_o__wunlink", "_o__wutime32", "_o__wutime64", "_o_abort", "_o_fgetws",
    "_o_fopen", "_o_fopen_s", "_o_freopen", "_o_freopen_s", "_o_raise", "_o_set_terminate", "_o_signal",
    "_o_terminate", "_o_tmpfile_s", "_open", "_purecall", "_putenv", "_putenv_s", "_putw", "_read",
    "_realloc_dbg", "_recalloc", "_register_onexit_function", "_register_thread_local_exe_atexit_callback",
    "_resetstkoflw", "_rmdir", "_seh_filter_dll", "_seh_filter_exe", "_set_abort_behavior", "_set_app_type",
    "_set_error_mode", "_set_fmode", "_set_invalid_parameter_handler", "_set_new_mode", "_set_se_translator",
    "_set_thread_local_invalid_parameter_handler", "_setjmp3", "_setmbcp", "_setmode", "_sopen", "_splitpath",
    "_splitpath_s", "_stat32", "_stat32i64", "_stat64", "_stat64i32", "_strdate_s", "_strdup", "_stricmp",
    "_strlwr", "_strlwr_l", "_strlwr_s", "_strlwr_s_l", "_strnicmp", "_strnset", "_strnset_s", "_strset_s",
    "_strtime_s", "_strupr", "_strupr_l", "_strupr_s", "_strupr_s_l", "_tempnam", "_time64", "_ui64toa",
    "_ui64toa_s", "_ui64tow", "_ui64tow_s", "_ultoa", "_ultoa_s", "_ultow", "_ultow_s", "_unlink",
    "_unlock_file", "_utime32", "_utime64", "_waccess", "_waccess_s", "_wasctime_s", "_wchdir", "_wchmod",
    "_wcreate_locale", "_wcsdup", "_wcsicmp", "_wcslwr", "_wcslwr_l", "_wcslwr_s", "_wcslwr_s_l", "_wcsnicmp",
    "_wcsnset", "_wcsnset_s", "_wcsrev", "_wcsset_s", "_wcstoi64", "_wcstoui64", "_wcsupr", "_wcsupr_l",
    "_wcsupr_s", "_wcsupr_s_l", "_wctime32_s", "_wctime64_s", "_wfindfirst32", "_wfindfirst32i64",
    "_wfindfirst64", "_wfindfirst64i32", "_wfindnext32", "_wfindnext32i64", "_wfindnext64", "_wfindnext64i32",
    "_wfopen", "_wfopen_s", "_wfreopen", "_wfreopen_s", "_wfullpath", "_wgetcwd", "_wgetdcwd", "_wmakepath",
    "_wmakepath_s", "_wmkdir", "_wopen", "_wputenv", "_wputenv_s", "_wremove", "_wrename", "_write", "_wrmdir",
    "_wsplitpath", "_wsplitpath_s", "_wstat32", "_wstat32i64", "_wstat64", "_wstat64i32", "_wtempnam",
    "_wtmpnam", "_wtmpnam_s", "_wtoi", "_wtoi64", "_wtol", "_wtoll", "_wunlink", "_wutime32", "_wutime64",
    "_y0", "abort", "acos", "asctime", "asctime_s", "asin", "atan", "atan2", "atanh", "atanhl", "atoi", "atol",
    "atoll", "bsearch", "bsearch_s", "calloc", "ceil", "ceilf", "clearerr", "clock", "copysign", "cos", "cosf",
    "cosh", "exit", "exp", "fabs", "fclose", "fdim", "fdiml", "feof", "ferror", "fflush", "fgetc", "fgetpos",
    "fgets", "fgetws", "floor", "floorf", "fmod", "fopen", "fopen_s", "fputc", "fputs", "fread", "fread_s",
    "free", "freopen", "freopen_s", "fseek", "fsetpos", "ftell", "fwrite", "getc", "getchar", "getenv",
    "getenv_s", "gets_s", "hypot", "isalnum", "isalpha", "iscntrl", "isdigit", "isgraph", "islower", "isprint",
    "ispunct", "isspace", "isupper", "iswalnum", "iswalpha", "iswascii", "iswctype", "iswdigit", "iswgraph",
    "iswlower", "iswprint", "iswspace", "iswxdigit", "isxdigit", "lgamma", "lgammal", "llrint", "localeconv",
    "log", "log10", "log2", "log2f", "longjmp", "lrint", "lstrcatA", "lstrcatW", "lstrcmpA", "lstrcmpW",
    "lstrcmpiA", "lstrcmpiW", "lstrcpyA", "lstrcpyW", "lstrcpynA", "lstrcpynW", "lstrlenA", "lstrlenW",
    "malloc", "mbrlen", "mbrtowc", "mbstowcs", "mbstowcs_s", "mbtowc", "memchr", "memcmp", "memcpy",
    "memcpy_s", "memmove", "memmove_s", "memset", "mixerGetNumDevs", "mixerOpen", "modf", "nan", "nearbyint",
    "perror", "pow", "powf", "putc", "putchar", "puts", "qsort", "qsort_s", "quick_exit", "raise", "rand",
    "rand_s", "realloc", "remainder", "remainderf", "remove", "rename", "rewind", "rint", "set_terminate",
    "setjmp", "setlocale", "setvbuf", "signal", "sin", "sinf", "sinh", "sqrt", "srand", "strcat", "strcat_s",
    "strchr", "strcmp", "strcpy", "strcpy_s", "strcspn", "strerror", "strerror_s", "strftime", "strlen",
    "strncat", "strncat_s", "strncmp", "strncpy", "strncpy_s", "strnlen", "strpbrk", "strrchr", "strspn",
    "strstr", "strtok", "strtok_s", "strtol", "strtoll", "strtoul", "strtoull", "tan", "tanf", "tanh",
    "terminate", "timeBeginPeriod", "timeEndPeriod", "timeGetTime", "tmpfile", "tmpfile_s", "tmpnam",
    "tmpnam_s", "tolower", "toupper", "towlower", "towupper", "ungetc", "wcrtomb", "wcscat", "wcscat_s",
    "wcschr", "wcscmp", "wcscpy", "wcscpy_s", "wcscspn", "wcslen", "wcsncat", "wcsncat_s", "wcsncmp",
    "wcsncpy", "wcsncpy_s", "wcsnlen", "wcspbrk", "wcsrchr", "wcsspn", "wcsstr", "wcstok_s", "wcstol",
    "wcstoll", "wcstombs", "wcstombs_s", "wcstoul", "wcstoull", "wctype", "wmemcpy_s", "wmemmove_s"
};

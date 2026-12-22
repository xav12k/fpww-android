# FPWW runtime: imports the USF4 runtime does not implement yet
Generated from FireProWrestlingW.exe. kernel32/user32 are partly covered by the USF4 HLE; all other DLLs are new.

## hid.dll (12)
HidP_GetCaps, HidD_GetPreparsedData, HidD_GetProductString, HidD_GetManufacturerString, HidD_GetSerialNumberString, HidD_GetIndexedString, HidP_GetButtonCaps, HidP_MaxDataListLength, HidD_FreePreparsedData, HidP_GetData, HidP_GetValueCaps, HidD_GetHidGuid

## kernel32.dll (78)
GetWindowsDirectoryW, FormatMessageA, GetLocalTime, LocalFree, SetFilePointerEx, GetFileAttributesExW, SetFileAttributesW, GetFileAttributesW, MoveFileExW, FindNextFileW, FindFirstFileW, ReplaceFileW, GetTempFileNameW, LoadLibraryExW, GlobalUnlock, GlobalLock, GlobalAlloc, RemoveDirectoryW, SetFileTime, GetDiskFreeSpaceExA, lstrcpynA, lstrcpyA, lstrcpynW, GetCommandLineW, ExpandEnvironmentStringsW, GetThreadContext, GetEnvironmentVariableA, GetVersionExA, GetCurrentDirectoryA, VerifyVersionInfoW, VerSetConditionMask, GetSystemPowerStatus, GetUserDefaultUILanguage, GetComputerNameW, GetTempPathW, OpenEventW, DebugBreak, GetOverlappedResult, CancelIo, FileTimeToDosDateTime, lstrlenA, GlobalMemoryStatus, DuplicateHandle, SetConsoleCtrlHandler, GetDriveTypeA, FindFirstFileExA, GetProcessAffinityMask, VirtualProtect, FlushConsoleInputBuffer, SwitchToThread, InitializeSListHead, InterlockedPushEntrySList, InterlockedPopEntrySList, InterlockedFlushSList, OpenEventA, SetWaitableTimer, CreateWaitableTimerA, SetConsoleMode, ReadConsoleInputA, FlushInstructionCache, SignalObjectAndWait, VerifyVersionInfoA, ExpandEnvironmentStringsA, GetVersion, SleepEx, GetQueuedCompletionStatus, CreateIoCompletionPort, SetHandleInformation, FormatMessageW, HeapQueryInformation, CreateFileMappingA, MapViewOfFile, UnmapViewOfFile, SetDllDirectoryW, WaitForSingleObjectEx, DeleteFileW, CopyFileW, GetStartupInfoA

## user32.dll (75)
ClientToScreen, GetMessageTime, MapVirtualKeyExA, GetMessagePos, GetKeyNameTextW, LoadKeyboardLayoutA, wvsprintfA, GetMonitorInfoA, GetFocus, ShowCursor, SetWindowTextW, GetDlgItem, IsDlgButtonChecked, CopyImage, SetWindowLongA, GetMessageA, PeekMessageA, SetCursorPos, RegisterDeviceNotificationW, GetMessageExtraInfo, PtInRect, DispatchMessageA, UnregisterDeviceNotification, DestroyIcon, DestroyCursor, ChangeDisplaySettingsA, GetDC, ReleaseDC, CreateIconIndirect, IsClipboardFormatAvailable, GetClipboardData, OpenClipboard, EmptyClipboard, CloseClipboard, SetClipboardData, WindowFromPoint, GetCaretBlinkTime, EnumDisplaySettingsA, UpdateWindow, GetKeyState, DialogBoxParamA, EndDialog, ScreenToClient, CheckDlgButton, GetAncestor, CreateDialogParamW, DialogBoxParamW, LoadIconA, SendDlgItemMessageW, SetDlgItemTextA, SetDlgItemTextW, CopyRect, AdjustWindowRectEx, ClipCursor, MonitorFromWindow, IsDialogMessageW, GetProcessWindowStation, GetUserObjectInformationW, SendMessageA, UnregisterClassW, RegisterClassW, EnumDisplayMonitors, EnumDisplayDevicesA, EnableWindow, GetParent, ValidateRect, CreateDialogParamA, GetWindowLongA, GetThreadDesktop, GetUserObjectInformationA, EnumWindows, RegisterWindowMessageA, SendMessageTimeoutA, LoadCursorA, wsprintfA

## version.dll (5)
GetFileVersionInfoSizeA, GetFileVersionInfoA, GetFileVersionInfoSizeW, GetFileVersionInfoW, VerQueryValueA

## ole32.dll (9)
PropVariantClear, CoCreateGuid, CoTaskMemAlloc, CoTaskMemFree, CoCreateInstance, CoUninitialize, CoSetProxyBlanket, StringFromGUID2, CoInitialize

## shlwapi.dll (3)
PathFileExistsW, SHDeleteKeyW, PathCanonicalizeW

## advapi32.dll (25)
RegCloseKey, RegisterEventSourceA, ReportEventA, DeregisterEventSource, CryptImportKey, CryptVerifySignatureA, CryptDestroyKey, OpenProcessToken, GetTokenInformation, GetSidSubAuthority, GetUserNameA, RegOpenKeyExW, RegCreateKeyW, RegSetValueExA, RegQueryValueExA, RegDeleteValueA, CryptGetHashParam, CryptDestroyHash, CryptHashData, CryptReleaseContext, CryptCreateHash, CryptAcquireContextA, RegQueryValueExW, RegSetValueExW, RegCreateKeyExW

## gdi32.dll (8)
ChoosePixelFormat, SwapBuffers, GetDeviceCaps, SetPixelFormat, GetObjectA, DeleteObject, CreateBitmap, CreateDIBSection

## shell32.dll (4)
SHFileOperationW, SHGetFolderPathW, ShellExecuteW, CommandLineToArgvW

## opengl32.dll (6)
wglGetCurrentContext, wglCreateContext, wglMakeCurrent, wglDeleteContext, wglGetProcAddress, wglGetCurrentDC

## winmm.dll (23)
waveInGetNumDevs, timeGetTime, timeEndPeriod, waveOutGetNumDevs, waveOutGetDevCapsA, waveOutGetDevCapsW, waveOutClose, waveOutOpen, waveOutUnprepareHeader, waveOutWrite, waveOutReset, waveOutGetPosition, waveInAddBuffer, waveInPrepareHeader, waveInUnprepareHeader, waveInGetDevCapsA, waveInGetDevCapsW, waveInStart, waveInOpen, waveInClose, waveInReset, waveOutPrepareHeader, timeBeginPeriod

## ws2_32.dll (46)
WSAEnumNetworkEvents, WSAResetEvent, WSAWaitForMultipleEvents, WSACloseEvent, WSAEventSelect, WSACreateEvent, WSASetEvent, #108, #103, #116, #14, #8, #15, #9, #5, #53, #16, #52, #22, #13, #1, WSARecvFrom, WSAIoctl, getnameinfo, getaddrinfo, #17, #20, #19, #57, #23, #4, #2, #11, #115, #18, #151, #12, #6, freeaddrinfo, WSASocketA, #112, #111, #21, #10, #7, #3

## oleaut32.dll (5)
#9, #2, #6, #12, #8

## imm32.dll (8)
ImmReleaseContext, ImmSetOpenStatus, ImmGetConversionStatus, ImmGetCompositionStringW, ImmAssociateContextEx, ImmAssociateContext, ImmGetContext, ImmSetCompositionStringW

## dnsapi.dll (2)
DnsQuery_A, DnsFree

## iphlpapi.dll (1)
GetIpAddrTable

## winhttp.dll (1)
WinHttpGetIEProxyConfigForCurrentUser

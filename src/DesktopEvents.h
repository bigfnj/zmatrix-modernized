#pragma once

#include <windows.h>
#include <tchar.h>

// ---------------------------------------------------------------------------
// Desktop & input monitoring (modernized).
//
// The original ZMatrix used a global WH_GETMESSAGE hook installed via
// SetWindowsHookEx from a DLL (MsgHook.dll). That requires DLL injection into
// other processes, which is fragile and increasingly restricted.
//
// This modernization replaces the desktop monitoring hook with WinEvent hooks
// (SetWinEventHook, WINEVENT_OUTOFCONTEXT) and replaces the screen-saver input
// hook with GetLastInputInfo polling.
// ---------------------------------------------------------------------------

#define UWM_DESKTOPREDRAW_ID _T("UWM_DESKTOPREDRAW-{FDE2E62D-58EA-4d5c-8EDB-EBA3E9555C9C}")
#define UWM_DESKTOPITEMCHANGED_ID _T("UWM_DESKTOPITEMCHANGED-{D0B60191-7AC6-424b-B94D-9D6822A17D17}")

#ifdef __cplusplus
extern "C" {
#endif

bool SetMouseMessageHook(HWND hWnd);
bool ClearMouseMessageHook(HWND hWnd);

bool SetDesktopMonitorHook(HWND hWnd);
bool ClearDesktopMonitorHook(HWND hWnd);

// Helper used by the main render loop when in screen saver mode.
// Returns true if any user input happened since SetMouseMessageHook().
bool ZM_ScreenSaverInputDetected();

#ifdef __cplusplus
}
#endif

#pragma once

#include <windows.h>
#include <tchar.h>

#include "zsMatrix/IzsMatrix.h"

// Internal configuration support.
//
// Replaces the legacy Config.dll (Borland/VCL) and keeps configuration
// reading/writing inside the main executable.
//
// The persisted config format remains INI-style and compatible with existing
// ZMatrix.cfg files.

bool ZM_LoadConfigFromFile(IzsMatrix* Matrix, unsigned int& RefreshTime, DWORD& Priority, const _TCHAR* FileName, UINT targetDpi);
bool ZM_SaveConfigToFile(const IzsMatrix* Matrix, unsigned int RefreshTime, DWORD Priority, const _TCHAR* FileName, UINT currentDpi);

// Minimal built-in "UI": open the config file in the user's editor and allow
// reloading.
// Returns true if the caller should reload/apply after the UI flow.
bool ZM_LaunchConfigUi(HWND owner, const _TCHAR* configFilePath, const _TCHAR* title);

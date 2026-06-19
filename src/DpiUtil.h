#pragma once

#include <windows.h>

// Small DPI helper layer for modern Windows.
// - Enables Per-Monitor DPI awareness (V2 when available)
// - Provides safe wrappers for GetDpiForWindow / GetDpiForSystem

// Returns true if any DPI awareness mode was successfully enabled.
bool ZM_EnablePerMonitorDpiAwareness();

// Returns the DPI for the given window if possible, otherwise falls back to system DPI.
UINT ZM_GetDpiForWindowSafe(HWND hwnd);

// Returns the system DPI if possible, otherwise returns 96.
UINT ZM_GetDpiForSystemSafe();

// Scale an integer value from one DPI to another (MulDiv-based, handles negatives).
int ZM_ScaleIntForDpi(int value, UINT fromDpi, UINT toDpi);

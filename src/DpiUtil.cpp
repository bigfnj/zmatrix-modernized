#include "DpiUtil.h"

#include <shellscalingapi.h> // for PROCESS_DPI_AWARENESS (Windows SDK)

#pragma comment(lib, "Shcore.lib")

// We intentionally resolve most DPI APIs dynamically to keep the binary tolerant
// to older OS versions (even though the target is Win11).

static UINT FallbackSystemDpi()
{
    HDC dc = GetDC(NULL);
    UINT dpi = 96;
    if(dc)
    {
        int logPixelsX = GetDeviceCaps(dc, LOGPIXELSX);
        if(logPixelsX > 0) dpi = (UINT)logPixelsX;
        ReleaseDC(NULL, dc);
    }
    return dpi;
}

bool ZM_EnablePerMonitorDpiAwareness()
{
    // Try the newest API first.
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if(user32)
    {
        typedef BOOL (WINAPI *SetProcessDpiAwarenessContextFn)(DPI_AWARENESS_CONTEXT);
        auto pSetCtx = (SetProcessDpiAwarenessContextFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if(pSetCtx)
        {
            // PER_MONITOR_AWARE_V2 is the modern best practice.
            if(pSetCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                return true;

            // Fallback to V1.
            if(pSetCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE))
                return true;

            // At minimum, become system-DPI aware.
            if(pSetCtx(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE))
                return true;
        }

        // Legacy fallback.
        typedef BOOL (WINAPI *SetProcessDPIAwareFn)();
        auto pSetAware = (SetProcessDPIAwareFn)GetProcAddress(user32, "SetProcessDPIAware");
        if(pSetAware)
        {
            if(pSetAware())
                return true;
        }
    }

    // Shcore fallback (Windows 8.1+)
    HMODULE shcore = LoadLibraryW(L"Shcore.dll");
    if(shcore)
    {
        typedef HRESULT (WINAPI *SetProcessDpiAwarenessFn)(PROCESS_DPI_AWARENESS);
        auto pSetAw = (SetProcessDpiAwarenessFn)GetProcAddress(shcore, "SetProcessDpiAwareness");
        if(pSetAw)
        {
            if(SUCCEEDED(pSetAw(PROCESS_PER_MONITOR_DPI_AWARE)))
            {
                FreeLibrary(shcore);
                return true;
            }
        }
        FreeLibrary(shcore);
    }

    return false;
}

UINT ZM_GetDpiForSystemSafe()
{
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if(user32)
    {
        typedef UINT (WINAPI *GetDpiForSystemFn)();
        auto pGet = (GetDpiForSystemFn)GetProcAddress(user32, "GetDpiForSystem");
        if(pGet)
        {
            UINT dpi = pGet();
            if(dpi != 0) return dpi;
        }
    }

    return FallbackSystemDpi();
}

UINT ZM_GetDpiForWindowSafe(HWND hwnd)
{
    if(hwnd)
    {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if(user32)
        {
            typedef UINT (WINAPI *GetDpiForWindowFn)(HWND);
            auto pGet = (GetDpiForWindowFn)GetProcAddress(user32, "GetDpiForWindow");
            if(pGet)
            {
                UINT dpi = pGet(hwnd);
                if(dpi != 0) return dpi;
            }
        }
    }

    return ZM_GetDpiForSystemSafe();
}

int ZM_ScaleIntForDpi(int value, UINT fromDpi, UINT toDpi)
{
    if(fromDpi == 0) fromDpi = 96;
    if(toDpi == 0) toDpi = 96;

    if(fromDpi == toDpi) return value;

    return MulDiv(value, (int)toDpi, (int)fromDpi);
}

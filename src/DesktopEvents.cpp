#include "DesktopEvents.h"

#include <atomic>

// globals owned by ZMatrix (declared in globals.cpp)
extern HWND ghShellDLL;
extern HWND ghSysListView;

// ---------------------------------------------------------------------------
// Screen saver input detection (no hooks, no injection)
// ---------------------------------------------------------------------------

static std::atomic<HWND> gInputTarget{ nullptr };
static std::atomic<DWORD> gLastInputAtStart{ 0 };

static DWORD QueryLastInputTick()
{
    LASTINPUTINFO li = {};
    li.cbSize = sizeof(li);
    if(GetLastInputInfo(&li))
        return li.dwTime;
    return GetTickCount();
}

bool SetMouseMessageHook(HWND hWnd)
{
    HWND expectedNull = nullptr;
    if(!gInputTarget.compare_exchange_strong(expectedNull, hWnd))
    {
        // Already active.
        return false;
    }

    gLastInputAtStart.store(QueryLastInputTick());
    return true;
}

bool ClearMouseMessageHook(HWND hWnd)
{
    HWND cur = gInputTarget.load();
    if(cur == nullptr) return false;
    if(cur != hWnd) return false;

    gInputTarget.store(nullptr);
    gLastInputAtStart.store(0);
    return true;
}

bool ZM_ScreenSaverInputDetected()
{
    if(gInputTarget.load() == nullptr)
        return false;

    DWORD start = gLastInputAtStart.load();
    DWORD now = QueryLastInputTick();

    // Handle tick wrap correctly via signed subtraction.
    return (int)(now - start) > 0;
}

// ---------------------------------------------------------------------------
// Desktop monitoring using WinEvent hooks (no DLL injection)
// ---------------------------------------------------------------------------

static HWINEVENTHOOK gWinEventHook = nullptr;
static HWND gTargetWindow = nullptr;

static UINT gMsgDesktopRedraw = 0;
static UINT gMsgDesktopItemChanged = 0;

static DWORD gLastIconPostTick = 0;

static void PostDebounced(HWND target, UINT msg, DWORD& lastTick, DWORD minIntervalMs)
{
    const DWORD now = GetTickCount();
    if((DWORD)(now - lastTick) >= minIntervalMs)
    {
        lastTick = now;
        PostMessage(target, msg, 0, 0);
    }
}

static void CALLBACK WinEventProc(HWINEVENTHOOK /*hook*/, DWORD event, HWND hwnd, LONG idObject, LONG /*idChild*/, DWORD /*eventThread*/, DWORD /*eventTime*/)
{
    if(gTargetWindow == nullptr || hwnd == nullptr)
        return;

    // Desktop icon / list view changes.
    if(ghSysListView && hwnd == ghSysListView)
    {
        switch(event)
        {
            case EVENT_OBJECT_LOCATIONCHANGE:
            case EVENT_OBJECT_REORDER:
            case EVENT_OBJECT_NAMECHANGE:
            case EVENT_OBJECT_CREATE:
            case EVENT_OBJECT_DESTROY:
            case EVENT_OBJECT_SHOW:
            case EVENT_OBJECT_HIDE:
            case EVENT_OBJECT_STATECHANGE:
                // Debounce: icon drags can be very chatty.
                PostDebounced(gTargetWindow, gMsgDesktopItemChanged, gLastIconPostTick, 100);
                break;
            default:
                break;
        }
    }
}

bool SetDesktopMonitorHook(HWND hWnd)
{
    if(gWinEventHook != nullptr)
        return false;

    gTargetWindow = hWnd;

    gMsgDesktopRedraw = RegisterWindowMessage(UWM_DESKTOPREDRAW_ID);
    gMsgDesktopItemChanged = RegisterWindowMessage(UWM_DESKTOPITEMCHANGED_ID);

    // Listen to common accessibility/object events. We only react to a small
    // subset in the callback.
    DWORD explorerPid = 0;
		if(ghShellDLL)
		{
			GetWindowThreadProcessId(ghShellDLL, &explorerPid);
		}

		gWinEventHook = SetWinEventHook(
			EVENT_OBJECT_CREATE,
			EVENT_OBJECT_NAMECHANGE,
			NULL,
			WinEventProc,
			explorerPid,
			0,
			WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS
		);

    if(gWinEventHook == nullptr)
    {
        gTargetWindow = nullptr;
        return false;
    }

    return true;
}

bool ClearDesktopMonitorHook(HWND hWnd)
{
    if(gWinEventHook == nullptr)
        return false;
    if(hWnd != gTargetWindow)
        return false;

    UnhookWinEvent(gWinEventHook);
    gWinEventHook = nullptr;
    gTargetWindow = nullptr;

    return true;
}

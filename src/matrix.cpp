/*!=========================================================================
//
//  Program:   ZMatrix
//  Module:    $RCSfile: matrix.cpp,v $
//  Language:  C/C++
//  Date:      $Date: 2003/05/14 04:34:13 $
//  Version:   $Revision: 1.36 $
//
//  Copyright (c) 2001-2002 Z. Shaker
//  All rights reserved.
//  See License.txt for details.
//
//  This file is part of ZMatrix.
//
//  ZMatrix is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation; either version 2 of the License, or
//  (at your option) any later version.
//
//  ZMatrix is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with ZMatrix; if not, write to the Free Software
//  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//
//=========================================================================*/

#include "globals.h"
using namespace std; // OK in .cpp files
#include "ConfigMessages.h"
#include "DpiUtil.h"
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#include "zsMatrix/zsMatrix.h"
#include "TopLevelListenerWindow.h"
#include "RegistryListenerThread.h"
#include <stdio.h>
#include <vector>
#include <atomic>
#include <objbase.h>
#include <shlobj.h>
#include <KnownFolders.h>
//#include "hooks/hooks.h"

#define WM_COEFF_GETTER(CoeffSuffix) \
case(WM_GET_COEFF_##CoeffSuffix): \
	{ \
		if(MatrixObject != NULL) \
		{ \
			float Coeff = (float) MatrixObject->GetCoeff##CoeffSuffix(); \
 \
			return (LRESULT)(Coeff); \
		} \
		else \
		{ \
			return 0; \
		} \
	} \
	break;

#define WM_COEFF_SETTER(CoeffSuffix) \
case(WM_SET_COEFF_##CoeffSuffix): \
	{ \
		if(MatrixObject != NULL) \
		{ \
			MatrixObject->SetCoeff##CoeffSuffix((float)lParam); \
 \
			return 0; \
		} \
		else \
		{ \
			return 0; \
		} \
	} \
	break;


LRESULT CALLBACK WindowProc(HWND,UINT,WPARAM,LPARAM);

static BOOL gDwmCompositionEnabled = FALSE;
static HWND gDesktopHostWnd = NULL;

// When running as an overlay (behind icons), our child window still needs an explicit
// background paint. Otherwise the unpainted client area defaults to black/uninitialized
// pixels and looks like the wallpaper is "blacked out".
//
// We paint the full background exactly when needed (startup + after BG bitmap refresh).
static std::atomic<bool> gNeedFullBgPaint{true};

static void PaintFullBackgroundToDC(HDC hdc)
{
    if(!hdc || MatrixObject == NULL)
        return;

    // If the Matrix is configured for a bitmap background, blit the captured BG bitmap.
    // Otherwise, fill with the configured solid BG color.
    if(MatrixObject->GetBGMode() == bgmodeBitmap)
    {
        HDC bgdc = MatrixObject->GetBGDC();
        HBITMAP bgbmp = MatrixObject->GetBGBitmap();
        if(!bgdc || !bgbmp)
            return;

        BITMAP bm = {};
        if(GetObject(bgbmp, sizeof(bm), &bm) == 0)
        {
            bm.bmWidth = (int)gscreenWidth;
            bm.bmHeight = (int)gscreenHeight;
        }

        const int w = (bm.bmWidth > 0) ? bm.bmWidth : (int)gscreenWidth;
        const int h = (bm.bmHeight > 0) ? bm.bmHeight : (int)gscreenHeight;

        const int bgState = SaveDC(bgdc);
        SelectObject(bgdc, bgbmp);
        BitBlt(hdc, 0, 0, w, h, bgdc, 0, 0, SRCCOPY);
        RestoreDC(bgdc, bgState);
    }
    else
    {
        BYTE r=0,g=0,b=0,a=0;
        MatrixObject->GetBGColor(r,g,b,a);
        const COLORREF bg = RGB(r,g,b);
        HBRUSH br = CreateSolidBrush(bg);
        if(!br) return;
        RECT rc = {0,0,(LONG)gscreenWidth,(LONG)gscreenHeight};
        FillRect(hdc, &rc, br);
        DeleteObject(br);
    }
}

static bool GetKnownFolderPath(REFKNOWNFOLDERID folderId, bool create, _tstring& out)
{
	PWSTR pszPath = nullptr;
	const DWORD flags = create ? KF_FLAG_CREATE : 0;
	const HRESULT hr = SHGetKnownFolderPath(folderId, flags, NULL, &pszPath);
	if(SUCCEEDED(hr) && pszPath)
	{
#ifdef UNICODE
		out = pszPath;
#else
		// Convert wide string to narrow for ANSI builds
		int len = WideCharToMultiByte(CP_ACP, 0, pszPath, -1, NULL, 0, NULL, NULL);
		if(len > 0)
		{
			std::vector<char> buf(len);
			WideCharToMultiByte(CP_ACP, 0, pszPath, -1, buf.data(), len, NULL, NULL);
			out = buf.data();
		}
#endif
		CoTaskMemFree(pszPath);
		return true;
	}
	if(pszPath)
	{
		CoTaskMemFree(pszPath);
	}
	return false;
}

//===========================================================================
// Multi-monitor / virtual-screen helpers
//===========================================================================

static void UpdateVirtualScreenMetrics()
{
	gscreenWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
	if(gscreenWidth == 0) gscreenWidth = GetSystemMetrics(SM_CXSCREEN);

	gscreenHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
	if(gscreenHeight == 0) gscreenHeight = GetSystemMetrics(SM_CYSCREEN);

	gscreenTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
	gscreenLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
}

struct DesktopEnumData
{
	HWND defView = NULL;
	HWND defViewParent = NULL;
};

static BOOL CALLBACK EnumDesktopWindowsProc(HWND hwnd, LPARAM lParam)
{
	DesktopEnumData* data = reinterpret_cast<DesktopEnumData*>(lParam);
	if(!data) return TRUE;

	HWND defView = FindWindowEx(hwnd, NULL, _TEXT("SHELLDLL_DefView"), NULL);
	if(defView != NULL)
	{
		// Ensure this is the desktop icon host.
		HWND listView = FindWindowEx(defView, NULL, _TEXT("SysListView32"), NULL);
		if(listView == NULL)
			return TRUE;

		data->defView = defView;
		data->defViewParent = hwnd;
		return FALSE; // stop enumeration
	}
	return TRUE;
}

// Finds the best host window to parent the Matrix rendering window under.
// Goal:
//  - Cover the full *virtual screen* (multi-monitor) rather than only the
//    primary monitor.
//  - Stay behind desktop icons.
//
// On modern Explorer shells:
//  - A top-level WorkerW hosts SHELLDLL_DefView (icons).
//  - A sibling WorkerW often exists behind the icons; parenting there is a
//    common technique for wallpaper-like rendering.
//
// Returns a host HWND (may be NULL) and updates ghProgman/ghShellDLL/ghSysListView.
static HWND FindDesktopHostWindow()
{
	LiteStepMode = false;

	ghProgman = FindWindow(_TEXT("Progman"), NULL);
	ghShellDLL = NULL;
	ghSysListView = NULL;

	// Ask Progman to create a WorkerW host window (harmless if already created).
	if(ghProgman != NULL)
	{
		DWORD_PTR dwResult = 0;
		SendMessageTimeout(ghProgman, 0x052C, 0, 0, SMTO_NORMAL, 1000, &dwResult);
	}

	DesktopEnumData data;
	EnumWindows(EnumDesktopWindowsProc, reinterpret_cast<LPARAM>(&data));

	HWND host = NULL;
	if(data.defView != NULL)
	{
		ghShellDLL = data.defView;
		ghSysListView = FindWindowEx(ghShellDLL, 0, _TEXT("SysListView32"), NULL);

		// Prefer the WorkerW *behind* the icon host. This tends to span the full
		// virtual desktop (multi-monitor) and sits behind SHELLDLL_DefView.
		if(data.defViewParent != NULL)
		{
			HWND workerBehind = FindWindowEx(NULL, data.defViewParent, _TEXT("WorkerW"), NULL);
			host = (workerBehind != NULL) ? workerBehind : data.defViewParent;
		}
	}

	// LiteStep / alternative shell fallback
	if((host == NULL) || (ghShellDLL == NULL) || (ghSysListView == NULL))
	{
		ghProgman = FindWindow(_TEXT("DesktopBackgroundClass"), NULL);

		if(ghProgman != NULL)
		{
			ghShellDLL = FindWindowEx(ghProgman, 0, _TEXT("DeskFolder"), NULL);
			ghSysListView = FindWindowEx(ghShellDLL, 0, _TEXT("SysListView32"), NULL);
			LiteStepMode = true;
			host = ghProgman;
		}
		else
		{
			ghShellDLL = NULL;
			ghSysListView = NULL;
			host = GetDesktopWindow();
		}
	}

	return host;
}

static void ApplyDesktopLayoutUpdate()
{
	// Recompute virtual-screen metrics (multi-monitor).
	UpdateVirtualScreenMetrics();

	// Region must match the new virtual screen size.
	if(ValidRGN != NULL)
	{
		DeleteObject(ValidRGN);
		ValidRGN = NULL;
	}
	ValidRGN = CreateRectRgn(0, 0, gscreenWidth, gscreenHeight);

	// Re-acquire desktop host/handles. Explorer can re-parent these during
	// resolution/monitor topology changes.
	gDesktopHostWnd = FindDesktopHostWindow();

	// Re-parent / re-size the rendering window.
	if(ghWnd != NULL && gDesktopHostWnd != NULL)
	{
		HWND curParent = GetParent(ghWnd);
		if(curParent != gDesktopHostWnd)
		{
			SetParent(ghWnd, gDesktopHostWnd);
		}

		POINT hostOrigin = {0,0};
		ClientToScreen(gDesktopHostWnd, &hostOrigin);
		const int x = gscreenLeft - hostOrigin.x;
		const int y = gscreenTop - hostOrigin.y;

		SetWindowPos(ghWnd, HWND_BOTTOM, x, y, (int)gscreenWidth, (int)gscreenHeight,
			SWP_NOACTIVATE | SWP_SHOWWINDOW);
		EnableWindow(ghWnd, FALSE);
	}

	// Keep the screen-saver dummy window aligned too.
	if(ScreenSaverDummyWindow != NULL)
	{
		SetWindowPos(ScreenSaverDummyWindow, HWND_TOPMOST, gscreenLeft, gscreenTop, (int)gscreenWidth, (int)gscreenHeight,
			SWP_NOACTIVATE | SWP_SHOWWINDOW);
	}

	// Refresh background + target buffers.
	if(MatrixObject != NULL && ghWnd != NULL)
	{
		HBITMAP NewBGBitmap = Refresh();
		MatrixObject->UpdateTarget(ghWnd, NewBGBitmap);
		gNeedFullBgPaint = true;
		DeleteObject(NewBGBitmap);
	}
}
//===========================================================================
//===========================================================================
int WINAPI _tWinMain(HINSTANCE hInstance, HINSTANCE hPrevInst, LPTSTR lpszArgs, int nWinMode)
{
	// Enable Per-Monitor DPI awareness (V2 when available).
	ZM_EnablePerMonitorDpiAwareness();
	// Cache whether DWM composition is enabled (Win11: typically always on).
	DwmIsCompositionEnabled(&gDwmCompositionEnabled);

	CreateMutex(NULL, FALSE,_T("ZMatrix"));

	// I need this because windows continously calls the screen saver to start the program
	// in no time at all I would have 2000 instances of this code *shiver*
	if (!(FindWindow(ListenerClassName,NULL)==NULL))
		return 0;

	ghInstance = hInstance;

	MSG msg;
	WNDCLASSEX wc;

	// Measure the *virtual screen* (multi-monitor aware).
	UpdateVirtualScreenMetrics();
	ValidRGN = CreateRectRgn(0, 0, gscreenWidth, gscreenHeight);

	// Choose the best desktop host window so we can render across the full
	// virtual screen and remain behind icons.
	gDesktopHostWnd = FindDesktopHostWindow();


	/* Define a window class */
	wc.cbSize = sizeof(WNDCLASSEX);
	wc.hInstance = hInstance;
	wc.lpszClassName = szWinName;
	wc.lpfnWndProc = WindowProc;
	wc.style = 0;

	wc.hIcon = LoadIcon(NULL, IDI_WINLOGO);
	wc.hIconSm = LoadIcon(NULL, IDI_WINLOGO);
	wc.hCursor = LoadCursor(NULL,IDC_ARROW);

	wc.lpszMenuName = NULL;
	wc.cbClsExtra = 0;
	wc.cbWndExtra = 0;
	
	wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);

	if (!RegisterClassEx(&wc)) return 0;

	// Use modern COM init flags; disable legacy OLE1 DDE.
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

	StoreOrigDesktop();

	gSysTrayMenu  = LoadMenu(hInstance,MAKEINTRESOURCE(ID_SYSTRAYMENU));
	gSysTrayPopup = GetSubMenu(gSysTrayMenu,0);
	SetMenuDefaultItem(gSysTrayPopup,0,true);

	// Create the rendering window under a desktop host that spans the *virtual*
	// screen when possible (multi-monitor). This is enabled by default.
	HWND parentForMatrix = (gDesktopHostWnd != NULL) ? gDesktopHostWnd : NULL;
	if(parentForMatrix == NULL)
	{
		// Fallback chain.
		if(LiteStepMode && ghProgman != NULL)
			parentForMatrix = ghProgman;
		else if(ghShellDLL != NULL)
			parentForMatrix = ghShellDLL;
		else
			parentForMatrix = GetDesktopWindow();
	}

	POINT parentOrigin = {0,0};
	ClientToScreen(parentForMatrix, &parentOrigin);

	const int x = gscreenLeft - parentOrigin.x;
	const int y = gscreenTop - parentOrigin.y;

	ghWnd = CreateWindowEx(
		WS_EX_TRANSPARENT,
		szWinName,
		_TEXT("Matrix Code"),
		WS_CHILDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
		x,
		y,
		(int)gscreenWidth,
		(int)gscreenHeight,
		parentForMatrix,
		NULL,
		hInstance,
		NULL);

	// Absolute fallback: last resort, try the desktop window.
	if(ghWnd == NULL && parentForMatrix != GetDesktopWindow())
	{
		parentForMatrix = GetDesktopWindow();
		parentOrigin = {0,0};
		ClientToScreen(parentForMatrix, &parentOrigin);
		ghWnd = CreateWindowEx(
			WS_EX_TRANSPARENT,
			szWinName,
			_TEXT("Matrix Code"),
			WS_CHILDWINDOW | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
			gscreenLeft - parentOrigin.x,
			gscreenTop - parentOrigin.y,
			(int)gscreenWidth,
			(int)gscreenHeight,
			parentForMatrix,
			NULL,
			hInstance,
			NULL);
	}

	if(ghWnd != NULL)
	{
		EnableWindow(ghWnd, FALSE);
		SetWindowPos(ghWnd, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE);
	}




	if(!GetKnownFolderPath(FOLDERID_CommonStartup, false, AllUsersStartupDirectoryPath))
	{
		EnableMenuItem(gSysTrayPopup,ID_ALL_USERS_AUTO_START,MF_GRAYED);
		//MB("Failed to get All Users Startup folder");
	}
	AllUsersStartupShortcutPath = AllUsersStartupDirectoryPath;
	AllUsersStartupShortcutPath += _T("\\ZMatrix.lnk");

	if(!GetKnownFolderPath(FOLDERID_Startup, false, CurrentUserStartupDirectoryPath))
	{
		MB("Failed to get Current User Startup folder");
	}
	CurrentUserStartupShortcutPath = CurrentUserStartupDirectoryPath;
	CurrentUserStartupShortcutPath += _T("\\ZMatrix.lnk");

	if(!GetMatrixCommandLine(MatrixCommandLine))
	{
		MB("Failed to get ZMatrix command line path");
	}

	if(!GetKnownFolderPath(FOLDERID_RoamingAppData, true, CurrentUserAppDataDirectoryPath))
	{
		MB("Failed to get Application Data folder");
	}

	AppConfigDirectoryPath = CurrentUserAppDataDirectoryPath;
	AppConfigDirectoryPath.append(_TEXT("\\.ZMatrix"));
	if(!DirectoryExists(AppConfigDirectoryPath.c_str()))
	{
		CreateDirectory(AppConfigDirectoryPath.c_str(),NULL);
	}
	AppConfigFilePath = AppConfigDirectoryPath;
	AppConfigFilePath.append(_TEXT("\\ZMatrix.cfg"));

	AppScreenSaverConfigFilePath = AppConfigDirectoryPath;
	AppScreenSaverConfigFilePath.append(_TEXT("\\ZMatrixScreenSaver.cfg"));

	AppMiscConfigFilePath = AppConfigDirectoryPath;
	AppMiscConfigFilePath.append(_TEXT("\\ZMatrixMisc.cfg"));



	CreateTopLevelListener();
	CreateRegistryListenerThread();


	DWORD Err = GetLastError();

	IconData.cbSize = sizeof(NOTIFYICONDATA);
	IconData.hWnd = ghWnd;
	IconData.uID = 0;
	IconData.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
	IconData.uCallbackMessage = WM_TRAYICON;
	IconData.hIcon = LoadIcon(hInstance,MAKEINTRESOURCE(IDI_MATRIX_ICON));
	_tcscpy_s(IconData.szTip, _countof(IconData.szTip), _TEXT("ZMatrix"));

	Shell_NotifyIcon(NIM_ADD,&IconData);







	ShowWindow(ghWnd,nWinMode);
	UpdateWindow(ghWnd);

	// Modernization: avoid requiring COM registration of a separate zsMatrix.dll.
	// The original code used CoCreateInstanceEx(CLSID_ZSMATRIX, ...) which requires
	// COM registry entries (often admin rights). Building zsMatrix into the
	// solution lets us instantiate it directly.
	// Capture an initial background bitmap up-front so zsMatrix can initialize
	// its internal backing DCs/bitmaps safely.
	HBITMAP hBGBitmap = Refresh();
	if(hBGBitmap == NULL)
	{
		// Fallback: create a black bitmap at the current virtual-screen size.
		HDC screen = GetDC(NULL);
		if(screen)
		{
			hBGBitmap = CreateCompatibleBitmap(screen, (int)gscreenWidth, (int)gscreenHeight);
			HDC mem = CreateCompatibleDC(screen);
			if(mem && hBGBitmap)
			{
				HGDIOBJ old = SelectObject(mem, hBGBitmap);
				PatBlt(mem, 0, 0, (int)gscreenWidth, (int)gscreenHeight, BLACKNESS);
				SelectObject(mem, old);
			}
			if(mem) DeleteDC(mem);
			ReleaseDC(NULL, screen);
		}
	}

	try
	{
		MatrixObject = (IzsMatrix*) new zsMatrix(ghWnd, hBGBitmap);
	}
	catch(...)
	{
		MatrixObject = NULL;
	}
	if(hBGBitmap)
		DeleteObject(hBGBitmap);
	if(MatrixObject == NULL)
	{
		MB("Failed to create MatrixObject");

		StopRegistryListenerThread();
		DestroyTopLevelListener();

		RestoreOrigDesktop();

		Shell_NotifyIcon(NIM_DELETE,&IconData);

		DeleteObject(ValidRGN);
		DestroyMenu(gSysTrayMenu);
		DestroyIcon(IconData.hIcon);

		if(!DestroyWindow(ghWnd))
			MB("Failed to delete ZMatrix rendering window");

		if(!UnregisterClass(szWinName,ghInstance))
			MB("Failed to unregister ZMatrix rendering class");

		CoUninitialize();
		return 0;
	}

	SetDesktopMonitorHook(ghWnd);
	// MatrixObject is initialized with the current background bitmap; subsequent
	// refreshes will be applied via SetBGBitmap() in the timer loop.

	LoadConfig(MatrixObject,RefreshTime);

	// Ensure the overlay window starts with a correctly painted background.
	// Without this, the first ~refresh interval can appear as a black "wipe" over the wallpaper.
	{
		HDC hdc = GetDC(ghWnd);
		if(hdc)
		{
			PaintFullBackgroundToDC(hdc);
			ReleaseDC(ghWnd, hdc);
			gNeedFullBgPaint = false;
		}
	}

	ProcessMiscConfiguration();



	ReadyToScreenSave = true;
	if(OutstandingScreenSaveRequest)
	{
		vector<OutstandingScreenSaveRequestPair>::iterator Iter = OutstandingScreenSaveRequestParams.begin();
		for(;Iter != OutstandingScreenSaveRequestParams.end(); ++Iter)
		{
			PostMessage(ghWnd,WM_START_SCREENSAVE,Iter->first,Iter->second);
		}
		OutstandingScreenSaveRequestParams.clear();
	}

	while (GetMessage(&msg,NULL,0,0))
	{
		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	BeforeClose();


	CoUninitialize();

	return (int)(intptr_t)msg.wParam;
}

static COLORREF ExpectedBGColor = GetSysColor(COLOR_DESKTOP);
//===========================================================================
//===========================================================================
LRESULT CALLBACK WindowProc(HWND hWnd,UINT message,WPARAM wParam,LPARAM lParam)
{
	static UINT UWM_DESKTOPREDRAW = RegisterWindowMessage(UWM_DESKTOPREDRAW_ID);
	static UINT UWM_DESKTOPITEMCHANGED = RegisterWindowMessage(UWM_DESKTOPITEMCHANGED_ID);
	static UINT UWM_ZM_CONFIG_APPLY = RegisterWindowMessage(UWM_ZM_CONFIG_APPLY_ID);
	static POINT pt;
	static int mouseCounter = 0;
	static int mouseDelay = 2;			// how many pixels moved by the mouse to wait before killing screensaver
	static bool ScheduledRegionUpdate = false;
	static bool ScheduledDesktopLayoutUpdate = false;

	switch(message)
	{
	//case(WM_SYSCOMMAND):
	case(WM_LBUTTONDOWN):
	case(WM_RBUTTONDOWN):
	case(WM_MBUTTONDOWN):
	case(WM_KEYDOWN):
	case(WM_SYSKEYDOWN):
		{
			if(InScreenSaveMode)
			{
				EndScreenSaveMode();
				//LogToFile("Ending screensave mode because of a button/key/syscommand (0x%X)",message);

			}
		}
		break;
	case(WM_MOUSEMOVE):
		{
			if(InScreenSaveMode)
			{
				POINT MousePoint;
				GetCursorPos(&MousePoint);
				mouseCounter += abs(MousePoint.x - MouseScreenPointAtScreenSaveStart.x);
				mouseCounter += abs(MousePoint.y - MouseScreenPointAtScreenSaveStart.y);

				if (mouseCounter > mouseDelay)
				{
					EndScreenSaveMode();
					mouseCounter = 0;
					//LogToFile("Ending screensave mode because of a mouse move");
				}
			}

		}
		break;
	case(WM_START_SCREENSAVE):
		{
			if(ReadyToScreenSave)
			{
				BeginScreenSaveMode((HWND)wParam,(UINT)lParam);
				OutstandingScreenSaveRequest = false;
			}
			else
			{
				OutstandingScreenSaveRequestParams.push_back(OutstandingScreenSaveRequestPair(wParam,lParam));
				OutstandingScreenSaveRequest = true;
			}
		}
		break;
	case(WM_END_SCREENSAVE):
		{
			EndScreenSaveMode();
		}
		break;
	case(WM_DISPLAYCHANGE):
		{
			// Monitor topology / resolution change.
			ScheduledDesktopLayoutUpdate = true;
		}
		break;
	case(WM_SETTINGCHANGE):
		{
			// WM_SETTINGCHANGE is broad; only react to changes likely to affect the
			// desktop work area (region).
			if(wParam == SPI_SETWORKAREA)
				ScheduledRegionUpdate = true;
		}
		break;
	case(WM_DPICHANGED):
case(WM_DPICHANGED_BEFOREPARENT):
case(WM_DPICHANGED_AFTERPARENT):
		{
			// Per-monitor DPI change. Re-load config so fonts/spacing scale.
			if(MatrixObject != NULL)
				LoadConfig(MatrixObject, RefreshTime, AppConfigFilePath.c_str());
		}
		break;
case(WM_TIMER):
		{
			switch(wParam)
			{
			case(REFRESH_TIMER_ID):
				{
					if(ScheduledDesktopLayoutUpdate)
					{
						ApplyDesktopLayoutUpdate();
						ScheduledDesktopLayoutUpdate = false;
						ScheduledRegionUpdate = false;
					}

					if(ScheduledRegionUpdate)
					{
						UpdateRegions();
						ScheduledRegionUpdate = false;
					}

					EnforceDesktop();

					if(InScreenSaveMode)
					{
						// Modernized: no DLL-injection hooks. Detect input via GetLastInputInfo().
						if(ZM_ScreenSaverInputDetected())
						{
							PostMessage(ghWnd, WM_END_SCREENSAVE, 0, 0);
						}
						else
						{
							// DWM-friendly: render into our full-screen dummy window instead of the
							// raw screen DC.
							HWND renderWnd = (ScreenSaverDummyWindow != NULL) ? ScreenSaverDummyWindow : hWnd;

							POINT origin = {0,0};
							ClientToScreen(renderWnd, &origin);

							HDC hdc = GetDC(renderWnd);
							if(hdc)
							{
								OffsetViewportOrgEx(hdc, gscreenLeft - origin.x, gscreenTop - origin.y, NULL);

								if(gNeedFullBgPaint)
								{
									PaintFullBackgroundToDC(hdc);
									gNeedFullBgPaint = false;
								}

								if(MatrixObject != NULL)
									MatrixObject->Render(hdc);

								ReleaseDC(renderWnd, hdc);
							}

							if(gDwmCompositionEnabled)
							{
								DwmFlush();
							}
						}
					}
					else
					{
						POINT TestPoint = {0,0};
						ClientToScreen(ghWnd,&TestPoint);

						HDC hdc = GetDC(hWnd);
						if(hdc)
						{
							SelectClipRgn(hdc,ValidRGN);
							OffsetViewportOrgEx(hdc,gscreenLeft-TestPoint.x,gscreenTop-TestPoint.y,NULL);

							if(gNeedFullBgPaint)
							{
								PaintFullBackgroundToDC(hdc);
								gNeedFullBgPaint = false;
							}

							if(MatrixObject != NULL)
								MatrixObject->Render(hdc);

							ReleaseDC(hWnd,hdc);
						}
					}

				}
				break;
			case(SINGLE_CLICK_TIMER_ID):
				{
					KillTimer(ghWnd,SINGLE_CLICK_TIMER_ID);
					if(Paused)
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_UNCHECKED);
						SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
						Paused = false;
					}
					else
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_CHECKED);
						KillTimer(ghWnd,REFRESH_TIMER_ID);
						Paused = true;
					}
				}
				break;
			default:
				{
				}
				break;
			}
		}
		break;
	case(WM_COMMAND):
		{
			WORD wID = LOWORD(wParam);

			switch(wID)
			{
			case(IDCLOSE):
				{
					//Do this here and now because otherwise, the program may be
					//killed before it gets done.
					BeforeClose();
					PostQuitMessage(0);
				}
				break;
		case(ID_REFRESH):
			{
				HBITMAP NewBGBitmap = Refresh();
				if(MatrixObject != NULL)
					MatrixObject->SetBGBitmap(NewBGBitmap);
				gNeedFullBgPaint = true;
				if(!DeleteObject(NewBGBitmap))
				{
					MB("Failed to delete new BG bitmap during a refresh");
				}
			}
				break;
			case(ID_SCREENSAVE):
				{
					if(InScreenSaveMode)
					{
						EndScreenSaveMode();
					}
					else
					{
						BeginScreenSaveMode();
					}
				}
				break;
			case(ID_SET_AS_SCREENSAVER):
				{
					SetZMatrixSS_NoBackup();
				}
				break;
			case(ID_ALWAYS_SET_AS_SCREENSAVER_WHILE_RUNNING):
				{
					SetAlwaysSetAsScreenSaverWhileRunning(!AlwaysSetAsScreenSaverWhileRunning);
				}
				break;
			case(ID_BLEND_SCREENSAVER_WITH_BG_ONLY):
				{
					SetBlendScreenSaverWithBGOnly(!BlendScreenSaverWithBGOnly);
				}
				break;
			case(ID_DELETE_SCREEN_SAVER_CONFIG):
				{
					DeleteFile(AppScreenSaverConfigFilePath.c_str());
				}
				break;
			case(ID_EDIT_SCREEN_SAVER_CONFIG):
				{
					LaunchScreenSaverConfig(MatrixObject);
				}
				break;
			case(ID_ALL_USERS_AUTO_START):
				{
					UINT State = GetMenuState(gSysTrayPopup,ID_ALL_USERS_AUTO_START,MF_BYCOMMAND);

					if(State & MF_CHECKED)
					{
						RemoveLink(AllUsersStartupShortcutPath.c_str());
					}
					else
					{
						CreateLink(MatrixCommandLine.c_str(),AllUsersStartupShortcutPath.c_str());
					}
				}
				break;
			case(ID_CURRENT_USER_AUTO_START):
				{
					UINT State = GetMenuState(gSysTrayPopup,ID_CURRENT_USER_AUTO_START,MF_BYCOMMAND);

					if(State & MF_CHECKED)
					{
						RemoveLink(CurrentUserStartupShortcutPath.c_str());
					}
					else
					{
						CreateLink(MatrixCommandLine.c_str(),CurrentUserStartupShortcutPath.c_str());
					}
				}
				break;
			case(ID_CONFIGURE):
				{
					LaunchConfig(MatrixObject);
				}
				break;
			case(ID_ABOUT):
				{
					const _TCHAR* msg =
						_T("ZMatrix (modern build)\n\n")
						_T("Original author: Z. Shaker (2001-2003)\n")
						_T("Modernization: Visual Studio / Win11 compatibility\n")
						_T(" - No DLL-injection hooks (WinEvent + input polling)\n")
						_T(" - Built-in configuration (no Config.dll)\n")
						_T(" - Multi-monitor (virtual screen) support\n")
						_T(" - DPI-awareness improvements\n");
					MessageBox(ghWnd, msg, _T("About ZMatrix"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
				}
				break;
			case(ID_DONATE):
				{
					ShellExecute(NULL,_T("open"),DONATE_URL, NULL, NULL, SW_SHOWNORMAL);
				}
				break;
			case(ID_HELP_REQ):
				{
					// The legacy build shipped a compiled HTML help (.chm). The modern
					// VS2026 package keeps a README alongside the binaries instead.
					_TCHAR modulePath[MAX_PATH + 1] = {0};
					DWORD len = GetModuleFileName(NULL, modulePath, MAX_PATH);
					if(len == 0 || len >= MAX_PATH)
					{
						MessageBox(ghWnd, _T("Unable to locate the executable path."), _T("ZMatrix Help"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
						break;
					}

					_TCHAR* lastSlash = _tcsrchr(modulePath, _T('\\'));
					if(lastSlash)
						*(lastSlash + 1) = 0;

					_tstring readmePath(modulePath);
					readmePath += _T("README_Win11.md");

					if(!FileExists(readmePath.c_str()))
					{
						MessageBox(ghWnd,
							_T("Help file not found.\n\nExpected: README_Win11.md next to ZMatrix.exe"),
							_T("ZMatrix Help"),
							MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
						break;
					}

					ShellExecute(NULL, _T("open"), readmePath.c_str(), NULL, NULL, SW_SHOWNORMAL);
				}
				break;
			case(ID_HIRE):
				{
					const _TCHAR* msg =
						_T("This legacy menu item came from the original Config.dll UI.\n")
						_T("In the modern build, the Config.dll dependency was removed.\n\n")
						_T("You can still edit configuration via the built-in Config menu.");
					MessageBox(ghWnd, msg, _T("ZMatrix"), MB_OK | MB_ICONINFORMATION | MB_TOPMOST);
				}
				break;
			case(ID_PAUSE):
				{
					if(Paused)
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_UNCHECKED);
						SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
						Paused = false;
					}
					else
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_CHECKED);
						KillTimer(ghWnd,REFRESH_TIMER_ID);
						Paused = true;
					}
				}
				break;
			default:
				{
					return DefWindowProc(hWnd,message,wParam,lParam);
				}
				break;
			}
		}
		break;
	case(WM_TRAYICON):
		{
			switch(lParam)
			{
			case(WM_RBUTTONUP):
				{
					if(Paused)
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_CHECKED);
					}
					else
					{
						CheckMenuItem(gSysTrayPopup,ID_PAUSE,MF_UNCHECKED);
					}

					if(FileExists(AllUsersStartupShortcutPath.c_str()))
					{
						CheckMenuItem(gSysTrayPopup,ID_ALL_USERS_AUTO_START,MF_CHECKED);
					}
					else
					{
						CheckMenuItem(gSysTrayPopup,ID_ALL_USERS_AUTO_START,MF_UNCHECKED);
					}

					if(FileExists(CurrentUserStartupShortcutPath.c_str()))
					{
						CheckMenuItem(gSysTrayPopup,ID_CURRENT_USER_AUTO_START,MF_CHECKED);
					}
					else
					{
						CheckMenuItem(gSysTrayPopup,ID_CURRENT_USER_AUTO_START,MF_UNCHECKED);
					}

					if(FileExists(AppScreenSaverConfigFilePath.c_str()))
					{
						EnableMenuItem(gSysTrayPopup,ID_DELETE_SCREEN_SAVER_CONFIG,MF_ENABLED);
					}
					else
					{
						EnableMenuItem(gSysTrayPopup,ID_DELETE_SCREEN_SAVER_CONFIG,MF_GRAYED);
					}


					GetCursorPos(&pt);
					SetForegroundWindow(hWnd);
					TrackPopupMenu(gSysTrayPopup,0,pt.x,pt.y,0,hWnd,NULL);
					PostMessage(hWnd, WM_NULL, 0, 0);

				}
				break;
			case(WM_LBUTTONDOWN):
				{
					SetTimer(ghWnd,SINGLE_CLICK_TIMER_ID,GetDoubleClickTime()+1,0);
				}
				break;
			case(WM_LBUTTONDBLCLK):
				{
					KillTimer(ghWnd,SINGLE_CLICK_TIMER_ID);
					PostMessage(hWnd, WM_NULL, 0, 0);
					LaunchConfig(MatrixObject);
				}
				break;
			default:
				{
				}
				break;
			}
		}
		break;
	case(WM_CLOSE):
		{
			DestroyWindow(hWnd);
			return 0;
		}
		break;
	case(WM_DESTROY):
		{
			BeforeClose();
			PostQuitMessage(0);
			return 0;
		}
		break;
	case(WM_QUERYENDSESSION):
		{
			return TRUE;
		}
		break;
	case(WM_ENDSESSION):
		{
			if(wParam)
			{
				BeforeClose();
				PostQuitMessage(0);
			}
			return 0;
		}
		break;
	case(WM_DESKTOPWALLPAPERCHANGED):
		{

			HKEY hKey;

			if(ERROR_SUCCESS == RegOpenKeyEx(HKEY_CURRENT_USER,_TEXT("Control Panel\\Desktop"),0,KEY_READ,&hKey))
			{
				DWORD WallpaperBufferSize = MAX_PATH + 1;
				_TCHAR *WallpaperBuffer = (_TCHAR *) malloc(WallpaperBufferSize*sizeof(_TCHAR));

				RegQueryStringAndRealloc(hKey,_T("Wallpaper"),WallpaperBuffer,WallpaperBufferSize);


				if(WallpaperBuffer != NULL)
				{
					if((!WallpaperChangesToIgnore.empty()) && (!_tcsicmp(WallpaperChangesToIgnore.front().c_str(),WallpaperBuffer)) )
					{
						WallpaperChangesToIgnore.pop_front();
					}
					else
					{
						StoreOrigWallpaper(WallpaperBuffer);

						if(DesktopColorIsCleared)
						{
							RestoreOrigDesktopColor();
							HBITMAP NewBGBitmap = UpdateBG();
							if(MatrixObject != NULL)
								MatrixObject->SetBGBitmap(NewBGBitmap);
							gNeedFullBgPaint = true;
							if(!DeleteObject(NewBGBitmap))
							{
								MB("Failed to delete new BG bitmap during a desktop wallpaper change");
							}
							if(WallpaperIsCleared)
							{
								ClearWallpaper();
							}
							ClearDesktopColor();
						}
						else
						{
							HBITMAP NewBGBitmap = UpdateBG();
							if(MatrixObject != NULL)
								MatrixObject->SetBGBitmap(NewBGBitmap);
							gNeedFullBgPaint = true;
							if(!DeleteObject(NewBGBitmap))
							{
								MB("Failed to delete new BG bitmap during a desktop wallpaper change");
							}
							if(WallpaperIsCleared)
							{
								ClearWallpaper();
							}
						}

					}

					free(WallpaperBuffer);
				}

				RegCloseKey(hKey);

			}


		}
		break;
	case(WM_SYSCOLORCHANGE):
		{

			COLORREF CurrentBGColor = GetSysColor(COLOR_DESKTOP);

			if((!BGColorChangesToIgnore.empty()) && (BGColorChangesToIgnore.front() == CurrentBGColor) )
			{
				BGColorChangesToIgnore.pop_front();
			}
			else
			{
				if(CurrentBGColor != ExpectedBGColor)
				{
					StoreOrigDesktopColor(&CurrentBGColor);

					if(WallpaperIsCleared)
					{
						RestoreOrigWallpaper();
						HBITMAP NewBGBitmap = UpdateBG();
						if(MatrixObject != NULL)
							MatrixObject->SetBGBitmap(NewBGBitmap);
						gNeedFullBgPaint = true;
						if(!DeleteObject(NewBGBitmap))
						{
							MB("Failed to delete new BG bitmap during a desktop color change");
						}
						if(DesktopColorIsCleared)
						{
							ClearDesktopColor();
						}
						ClearWallpaper();
					}
					else
					{
						HBITMAP NewBGBitmap = UpdateBG();
						if(MatrixObject != NULL)
							MatrixObject->SetBGBitmap(NewBGBitmap);
						gNeedFullBgPaint = true;
						if(!DeleteObject(NewBGBitmap))
						{
							MB("Failed to delete new BG bitmap during a desktop color change");
						}
						if(DesktopColorIsCleared)
						{
							ClearDesktopColor();
						}
					}

				}

			}

			ExpectedBGColor = CurrentBGColor;


		}
		break;
	case(WM_OTHERDESKTOPSETTINGCHANGED):
		{
			if(MatrixObject != NULL)
			{
				HBITMAP NewBGBitmap = Refresh();
				MatrixObject->SetBGBitmap(NewBGBitmap);
				gNeedFullBgPaint = true;
				if(!DeleteObject(NewBGBitmap))
				{
					MB("Failed to delete new BG bitmap during a desktop wallpaper change");
				}
			}
		}
		break;
	case(WM_ERASEBKGND):
		{
			return 1;
		}
		break;
	case(WM_GET_MATRIX_OBJECT):
		{
			return (LRESULT)MatrixObject;
		}
		break;
	WM_COEFF_GETTER(R0);
	WM_COEFF_SETTER(R0);
	WM_COEFF_GETTER(R1);
	WM_COEFF_SETTER(R1);

	WM_COEFF_GETTER(G0);
	WM_COEFF_SETTER(G0);
	WM_COEFF_GETTER(G1);
	WM_COEFF_SETTER(G1);

	WM_COEFF_GETTER(B0);
	WM_COEFF_SETTER(B0);
	WM_COEFF_GETTER(B1);
	WM_COEFF_SETTER(B1);
	default:
		{
			if(message == UWM_DESKTOPREDRAW)
			{
				return DefWindowProc(hWnd,message,wParam,lParam);
			}
			else if(message == UWM_DESKTOPITEMCHANGED)
			{
				// Coalesce icon/desktop item churn (dragging, renaming, etc.).
				// The expensive region recompute is executed from the render timer.
				ScheduledRegionUpdate = true;
			}
			else if(message == UWM_ZM_CONFIG_APPLY)
			{
				const _TCHAR* path = (const _TCHAR*)lParam;
				if(path != NULL && path[0] != 0)
				{
					LoadConfig(MatrixObject, RefreshTime, path);
					
					// Apply button semantics are "Apply & Refresh": re-capture the current
					// desktop background so the overlay updates immediately.
					HBITMAP NewBGBitmap = Refresh();
					if(NewBGBitmap)
					{
						MatrixObject->SetBGBitmap(NewBGBitmap);
						gNeedFullBgPaint = true;
						DeleteObject(NewBGBitmap);
					}
				}
				return 0;
			}
			else
			{
				return DefWindowProc(hWnd,message,wParam,lParam);
			}
		}
		break;
	}
	return DefWindowProc(hWnd,message,wParam,lParam);
}

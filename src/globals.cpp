/*!=========================================================================
//
//  Program:   ZMatrix
//  Module:    $RCSfile: globals.cpp,v $
//  Language:  C/C++
//  Date:      $Date: 2003/04/13 22:01:43 $
//  Version:   $Revision: 1.29 $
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
#include "ConfigInternal.h"
#include "DpiUtil.h"
#include "RegistryListenerThread.h"
#include "TopLevelListenerWindow.h"

#include <wininet.h>
#include <shlguid.h>
#include <shlobj.h>

// Win11 overlay build: do NOT mutate system wallpaper or desktop colors.
// The original ZMatrix cleared/restored the desktop background to achieve a black canvas.
// For a proper overlay on modern Windows, we keep the user's desktop intact and render
// our own background (captured via UpdateBG) inside the Matrix window.
static const bool kAllowSystemDesktopChanges = false;

unsigned int RefreshTime = 50;
HANDLE DESKTOPREDRAW_Event = CreateEvent(NULL,FALSE,FALSE,DESKTOPREDRAW_EVENT_ID);

_TCHAR szWinName[] = _TEXT("ZMatrix");
_TCHAR DummyMatrixWindowClassName[] = _TEXT("DummyZMatrixWindowClass");

unsigned int gscreenWidth = 0;
unsigned int gscreenHeight = 0;
int gscreenTop = 0;
int gscreenLeft = 0;


HDC ghdc;
HMENU gSysTrayMenu;
HMENU gSysTrayPopup;

HINSTANCE ghInstance;
HWND ghWnd = NULL;
HWND ghProgman = NULL;
HWND ghShellDLL = NULL;
HWND ghSysListView = NULL;
bool LiteStepMode = false;

NOTIFYICONDATA IconData;
HRGN ValidRGN = NULL;

IzsMatrix *PreScreenSaveMatrixObject = NULL;
bool PreScreenSavePauseState = false;
unsigned int PreScreenSaveRefreshTime = 50;
DWORD PreScreenSavePriorityClass = IDLE_PRIORITY_CLASS;
WNDCLASSEX ScreenSaverDummyClass = {
		/* Define a window class */
	sizeof(WNDCLASSEX),
	0,
	DefWindowProc,
	0,
	0,
	ghInstance,
	LoadIcon(NULL, IDI_WINLOGO),
	LoadCursor(NULL,IDC_ARROW),
	(HBRUSH)GetStockObject(NULL_BRUSH),
	NULL,
	_TEXT("DummyZMatrixWindowClass"),
	LoadIcon(NULL, IDI_WINLOGO)
};


HWND ScreenSaverDummyWindow = NULL;

IzsMatrix *MatrixObject = NULL;

bool Paused = false;

bool DesktopIsCleared = false;
bool WallpaperIsCleared = false;
bool DesktopColorIsCleared = false;

bool OrigDesktopColorIsValid = false;
COLORREF OrigDesktopColor = GetSysColor(COLOR_DESKTOP);

bool OrigWallpaperIsValid = false;
_tstring OrigWallpaperString;


_tstring AllUsersStartupDirectoryPath;
_tstring AllUsersStartupShortcutPath;
_tstring CurrentUserStartupDirectoryPath;
_tstring CurrentUserStartupShortcutPath;

_tstring MatrixCommandLine;

_tstring CurrentUserAppDataDirectoryPath;
_tstring AppConfigDirectoryPath;
_tstring AppConfigFilePath;
_tstring AppScreenSaverConfigFilePath;
_tstring AppMiscConfigFilePath;

bool ReadyToScreenSave = false;
bool OutstandingScreenSaveRequest = false;
bool InScreenSaveMode = false;
bool UnSetSSWhenDone = false;
vector<OutstandingScreenSaveRequestPair> OutstandingScreenSaveRequestParams;
POINT MouseScreenPointAtScreenSaveStart = {0,0};
bool AlwaysSetAsScreenSaverWhileRunning = false;
bool BlendScreenSaverWithBGOnly = false;

typedef pair<HWND,UINT> NotificationPair;
vector<NotificationPair> WindowsToNotifyWhenSSDone;

deque<IgnoredWallpaperChangeElement> WallpaperChangesToIgnore;
deque<IgnoredBGColorChangeElement> BGColorChangesToIgnore;


vector<HWND> MinimizedWindows;

static bool AlreadyInConfig = false;

//===========================================================================
//===========================================================================
static int getNumColors( int nBits )
{
	
	switch ( nBits ) {
	case 1 : return 2;
	case 4 : return 16;
	case 8 : return 256;
	case 24: return 0;
//	default:
//		assert( false );
	} return 0;
}
//===========================================================================
//===========================================================================
static BITMAP *getInfo( HBITMAP hbmp )
{
	
	static BITMAP bitmap = { { 0 } };
	GetObject( hbmp, sizeof bitmap, &bitmap );
	return &bitmap;
}
//===========================================================================
//===========================================================================
bool SaveBitmap( HBITMAP hbmp, LPCTSTR pszFile )
{
	
	const BITMAP *pBitmap = getInfo( hbmp );
	const int nNumColors = getNumColors( pBitmap->bmBitsPixel );
	const UINT nPalSize = nNumColors * sizeof( RGBQUAD );
	const long lBytes = pBitmap->bmHeight *
		MulDiv( 4, pBitmap->bmWidthBytes + 3, 4 );
	BYTE *pImage = (BYTE *) malloc( lBytes );
	if ( 0 == pImage ) {
		return false;
	}
	
	BITMAPINFOHEADER bitmapInfoHeader = {
		0
	};
	bitmapInfoHeader.biSize = (DWORD)sizeof(BITMAPINFOHEADER);
	bitmapInfoHeader.biWidth = pBitmap->bmWidth;
	bitmapInfoHeader.biHeight = pBitmap->bmHeight;
	bitmapInfoHeader.biPlanes = 1;
	bitmapInfoHeader.biBitCount = (WORD)pBitmap->bmBitsPixel;
	bitmapInfoHeader.biCompression = BI_RGB;
	bitmapInfoHeader.biSizeImage = (DWORD)lBytes;
	bitmapInfoHeader.biXPelsPerMeter = 0;
	bitmapInfoHeader.biYPelsPerMeter = 0;
	bitmapInfoHeader.biClrUsed = 0;
	bitmapInfoHeader.biClrImportant = 0;
	
	const int nHeaderSize = sizeof( BITMAPFILEHEADER ) +
		sizeof( BITMAPINFOHEADER ) + nPalSize;
	BITMAPFILEHEADER bitmapFileHeader = {0};
	bitmapFileHeader.bfType = MAKEWORD('B', 'M');
	bitmapFileHeader.bfSize = (DWORD)(nHeaderSize + lBytes);
	bitmapFileHeader.bfReserved1 = 0;
	bitmapFileHeader.bfReserved2 = 0;
	bitmapFileHeader.bfOffBits = (DWORD)nHeaderSize;
	
	HDC hdc = GetDC( 0 );
	const BOOL bOK = GetDIBits(
		hdc, hbmp, 0, (WORD) pBitmap->bmHeight, pImage,
		(BITMAPINFO *) &bitmapInfoHeader, DIB_RGB_COLORS );
	ReleaseDC( 0, hdc );
	if ( !bOK ) {
		free( pImage );
		return false;
	}
	
	HANDLE h = CreateFile( pszFile,
		GENERIC_READ | GENERIC_WRITE,
		FILE_SHARE_READ, 0, CREATE_ALWAYS, 0, 0 );
	if ( INVALID_HANDLE_VALUE == h ) {
		free( pImage );
		return false;
	}
	
	DWORD dwBytesWritten = 0;
	WriteFile( h, &bitmapFileHeader, sizeof bitmapFileHeader,
		&dwBytesWritten, 0 );
	WriteFile( h, &bitmapInfoHeader, sizeof bitmapInfoHeader,
		&dwBytesWritten, 0 );
	
	if ( 0 < nPalSize ) {
		// Palette saving not implemented - would leak pImage if we returned here
		// Clean up and return failure
		CloseHandle( h );
		free( pImage );
		DeleteFile( pszFile );  // Remove the partial file
		return false;
	}
	
	// Save image:
	WriteFile( h, pImage, lBytes, &dwBytesWritten, 0 );
//	assert( dwBytesWritten == lBytes );
	
	CloseHandle( h );
	free( pImage );
	return true;
}
//===========================================================================
//===========================================================================
void LogToFile(const _TCHAR *format, ...)
{
	static bool FirstRun = true;

	static _TCHAR buffer[2048];
	va_list	ap;
	va_start(ap, format);
	_vsntprintf_s(buffer, _countof(buffer), _TRUNCATE, format, ap);
	va_end(ap);

	// Cleanup the log?

	if (FirstRun)
	{
		DeleteFile(_T("ZMatrixLog.txt"));
		FirstRun = false;
	}

	// Open the log file

	FILE	*fp = NULL;
	_tfopen_s(&fp, _T("ZMatrixLog.txt"), _T("ab"));

	if (!fp) return;

	// Spit out the data to the log

	_ftprintf(fp,_T("%s\r\n"), buffer);
	fclose(fp);
}
//===========================================================================
//===========================================================================
BOOL CALLBACK MinimizeWindowsProc(HWND hWnd,LPARAM lParam)
{
	if ( !IsWindowVisible( hWnd ) )
		return TRUE;

	if ( GetWindow( hWnd, GW_OWNER ) )
		return TRUE;

	LONG_PTR styleEx = GetWindowLongPtr( hWnd, GWL_EXSTYLE );

	if (!( styleEx & WS_EX_APPWINDOW ))
	{
		if ( styleEx & WS_EX_TOOLWINDOW )
			return TRUE;
	}


	if(!IsIconic(hWnd))
	{
		SendMessage(hWnd,WM_SETREDRAW,FALSE,0);
		ShowWindow(hWnd,SW_SHOWMINNOACTIVE);
		SendMessage(hWnd,WM_SETREDRAW,TRUE,0);

		MinimizedWindows.push_back(hWnd);
	}

	return TRUE;
}
//===========================================================================
//===========================================================================
void MinimizeAll(void)
{
	MinimizedWindows.clear();
	EnumWindows(MinimizeWindowsProc,NULL);
}
//===========================================================================
//===========================================================================
void UndoMinimizeAll(void)
{
	vector<HWND>::reverse_iterator Iter = MinimizedWindows.rbegin();
	for(;Iter != MinimizedWindows.rend();++Iter)
	{
		SendMessage(*Iter,WM_SETREDRAW,FALSE,0);
		ShowWindow(*Iter,SW_RESTORE);
		SendMessage(*Iter,WM_SETREDRAW,TRUE,0);
	}
	MinimizedWindows.clear();
}
//===========================================================================
//===========================================================================
void StoreOrigWallpaper(const _TCHAR *NewPaper)
{
	if(NewPaper != NULL)
	{
		OrigWallpaperString = NewPaper;
		OrigWallpaperIsValid = true;
	}
	else
	{
		// Win11: rely on SPI_GETDESKWALLPAPER (Active Desktop / WIN9X code paths removed).
		_TCHAR TempBuff[MAX_PATH + 1] = {0};
		if(SystemParametersInfo(SPI_GETDESKWALLPAPER, MAX_PATH, TempBuff, 0))
		{
			OrigWallpaperString = TempBuff;
			OrigWallpaperIsValid = true;
		}
		else
		{
			OrigWallpaperString.clear();
			OrigWallpaperIsValid = false;
		}
	}
}
//===========================================================================
//===========================================================================
void StoreOrigDesktopColor(const COLORREF *NewColor)
{
	if(NewColor != NULL)
	{
		OrigDesktopColor = *NewColor;
		OrigDesktopColorIsValid = true;
	}
	else
	{
		OrigDesktopColor = GetSysColor(COLOR_DESKTOP);
		OrigDesktopColorIsValid = true;
	}
}
//===========================================================================
//===========================================================================
void StoreOrigDesktop(const _TCHAR *NewPaper, const COLORREF *NewColor)
{
	StoreOrigWallpaper(NewPaper);
	StoreOrigDesktopColor(NewColor);
}
//===========================================================================
//===========================================================================
void RestoreOrigWallpaper(void)
{
	if(!kAllowSystemDesktopChanges)
		return;

	if(OrigWallpaperIsValid)
	{
		//LogToFile(_T("Restoring wallpaper to %s\n"),OrigWallpaperString.c_str());
		SystemParametersInfo(SPI_SETDESKWALLPAPER, 0, const_cast<_TCHAR *>(OrigWallpaperString.c_str()), SPIF_SENDCHANGE);
		WallpaperIsCleared = false;
		DesktopIsCleared = (WallpaperIsCleared && DesktopColorIsCleared);
	}
}
//===========================================================================
//===========================================================================
void RestoreOrigDesktopColor(void)
{
	if(!kAllowSystemDesktopChanges)
		return;

	if(OrigDesktopColorIsValid)
	{
		int DesktopColorID = COLOR_DESKTOP;

		BGColorChangesToIgnore.push_back(OrigDesktopColor);
		SetSysColors(1,&DesktopColorID,&OrigDesktopColor);
		DesktopColorIsCleared = false;

		DesktopIsCleared = (WallpaperIsCleared && DesktopColorIsCleared);
	}

}
//===========================================================================
//===========================================================================
void RestoreOrigDesktop(void)
{
	RestoreOrigDesktopColor();
	RestoreOrigWallpaper();
}
//===========================================================================
//===========================================================================
void ClearWallpaper(void)
{
	if(!kAllowSystemDesktopChanges)
		return;

	SystemParametersInfo(SPI_SETDESKWALLPAPER, 0, (void *)_T(""), SPIF_SENDCHANGE);
	WallpaperIsCleared = true;


	DesktopIsCleared = (WallpaperIsCleared && DesktopColorIsCleared);
}
//===========================================================================
//===========================================================================
void ClearDesktopColor(void)
{
	if(!kAllowSystemDesktopChanges)
		return;

	INT DesktopColorID = COLOR_DESKTOP;
	COLORREF BlackColor = 0;

	BGColorChangesToIgnore.push_back(BlackColor);
	SetSysColors(1,&DesktopColorID,&BlackColor);
	DesktopColorIsCleared = true;

	DesktopIsCleared = (WallpaperIsCleared && DesktopColorIsCleared);
}
//===========================================================================
//===========================================================================
void ClearDesktop(void)
{
	if(!kAllowSystemDesktopChanges)
		return;

	ClearDesktopColor();
	ClearWallpaper();
}
//===========================================================================
//===========================================================================
void EnforceDesktop(void)
{
	if(MatrixObject == NULL) return;
	BYTE CurrentBGAlpha = GetBGAlpha();

	if( !DesktopIsCleared && ((CurrentBGAlpha < 128) || (MatrixObject->GetBGMode() == bgmodeColor)))
	{
		ClearDesktop();
	}
	else if(DesktopIsCleared && ((CurrentBGAlpha >= 128) && (MatrixObject->GetBGMode() != bgmodeColor)))
	{
		RestoreOrigDesktop();
	}
}
//===========================================================================
//===========================================================================
BYTE GetBGAlpha(void)
{
	BYTE R,G,B,A;
	if(MatrixObject != NULL)
	{
		MatrixObject->GetBGColor(R,G,B,A);
		return A;
	}
	return 0;
}
//===========================================================================
//===========================================================================
HBITMAP UpdateBG(void)
{
	// Win11: capture the desktop background off-screen.
	//
	// The original code included special handling for the deprecated
	// Active Desktop / Internet Explorer_Server window. Those paths are
	// removed; modern Windows uses DWM composition.
	HDC screen = GetDC(NULL);
	if(!screen)
	{
		// Extremely unlikely, but avoid propagating NULL to callers.
		return CreateBitmap(1, 1, 1, 32, NULL);
	}

	const int Width = (int)gscreenWidth;
	const int Height = (int)gscreenHeight;

	HBITMAP hBGBitmap = CreateCompatibleBitmap(screen, Width, Height);
	if(!hBGBitmap)
	{
		ReleaseDC(NULL, screen);
		return CreateBitmap(1, 1, 1, 32, NULL);
	}

	HDC mem = CreateCompatibleDC(screen);
	if(!mem)
	{
		DeleteObject(hBGBitmap);
		ReleaseDC(NULL, screen);
		return CreateBitmap(1, 1, 1, 32, NULL);
	}

	HBITMAP old = (HBITMAP)SelectObject(mem, hBGBitmap);

	// Align the DC so (0,0) in the bitmap corresponds to the virtual-screen origin.
	SetWindowOrgEx(mem, gscreenLeft, gscreenTop, NULL);

	// Paint the wallpaper/background into our off-screen bitmap.
	// PaintDesktop returns non-zero on success.
	PaintDesktop(mem);

	SelectObject(mem, old);
	DeleteDC(mem);
	ReleaseDC(NULL, screen);

	return hBGBitmap;
}
//===========================================================================
//===========================================================================
void UpdateRegions(void)
{
	if(ghSysListView != NULL)
	{
		DWORD ListViewStyles;
		HRGN hListViewRGN = CreateRectRgn(0,0,0,0);
		HRGN hWndRGN = CreateRectRgn(0,0,gscreenWidth,gscreenHeight);
		const unsigned int MaxRgnAttempts = 2;


		ListViewStyles = ListView_GetExtendedListViewStyle(ghSysListView);
		//SelfPostedDesktopStyleChanges++;
		SendMessage(ghSysListView,LVM_SETEXTENDEDLISTVIEWSTYLE,LVS_EX_REGIONAL,0xFFFF);

		RedrawWindow(ghSysListView,NULL,NULL,RDW_ERASE|RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);


		//hListViewRGN = CreateRectRgn(0,0,0,0);
		unsigned int RgnAttempts = 0;
		while((RgnAttempts < MaxRgnAttempts) &&
			  (GetWindowRgn(ghSysListView,hListViewRGN) == ERROR)
			 )
		{
			RgnAttempts++;
		}

		if(RgnAttempts >= MaxRgnAttempts)
		{
			//This is not neccessarily an error condition, because
			//it may arise if there are no icons on the desktop.
			//MB("Failed to get RGN for SysListView");
			DeleteObject(hListViewRGN);
			DeleteObject(hWndRGN);
			return;
		}

		//SelfPostedDesktopStyleChanges++;
		SendMessage(ghSysListView,LVM_SETEXTENDEDLISTVIEWSTYLE,LVS_EX_REGIONAL,ListViewStyles);

		//if(GetWindowRgn(hWnd,hWndRGN) == ERROR) MB("Error, couldn't get RGN for hWnd");

		// Map the SysListView32 region into the matrix window's coordinate space.
		//
		// In the original implementation, ghWnd and ghSysListView were siblings
		// under the same parent, so their origins aligned implicitly.
		//
		// With modern Win10/11 Explorer shells (and our multi-monitor host), ghWnd
		// may live under a different WorkerW than SHELLDLL_DefView. In that case we
		// must translate the icon region so clipping is correct.
		if(ghWnd != NULL)
		{
			POINT lvOrigin = {0,0};
			POINT wndOrigin = {0,0};
			ClientToScreen(ghSysListView, &lvOrigin);
			ClientToScreen(ghWnd, &wndOrigin);
			OffsetRgn(hListViewRGN, lvOrigin.x - wndOrigin.x, lvOrigin.y - wndOrigin.y);
		}

		if(CombineRgn(ValidRGN,hWndRGN,hListViewRGN,RGN_DIFF) == ERROR) MB("Error, couldn't calculate the diff region");

		DeleteObject(hListViewRGN);
		DeleteObject(hWndRGN);
	}
}
//===========================================================================
//===========================================================================
HBITMAP Refresh(void)
{
	if(DesktopIsCleared)
	{
		RestoreOrigDesktop();
		UpdateRegions();
		HBITMAP RetVal = UpdateBG();
		ClearDesktop();

		return RetVal;
	}
	else
	{
		UpdateRegions();
		HBITMAP RetVal = UpdateBG();

		return RetVal;
	}
}
//===========================================================================
//===========================================================================
bool DirectoryExists(const _TCHAR *DirName)
{
	if(DirName == NULL) return false;

	DWORD Attrib = GetFileAttributes((_TCHAR *)DirName);

	return ((Attrib != INVALID_FILE_ATTRIBUTES) && (FILE_ATTRIBUTE_DIRECTORY & Attrib));
}
//===========================================================================
//===========================================================================
bool FileExists(const _TCHAR *DirName)
{
	if(DirName == NULL) return false;

	DWORD Attrib = GetFileAttributes((_TCHAR *)DirName);

	return ((Attrib != INVALID_FILE_ATTRIBUTES) && (!(FILE_ATTRIBUTE_DIRECTORY & Attrib)));
}
//===========================================================================
//===========================================================================
HRESULT CreateLink(const TCHAR *LinkTarget, const TCHAR *LinkLocation) 
{ 
	if((LinkTarget == NULL) || (LinkLocation == NULL))
	{
		return -1;
	}

    HRESULT hres; 
    IShellLink* psl; 
 
    // Get a pointer to the IShellLink interface. 
    hres = CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLink, (LPVOID *) &psl); 

    if (SUCCEEDED(hres))
	{ 
        IPersistFile* ppf; 
 
        // Set the path to the shortcut target and add the 
        // description. 
        psl->SetPath(LinkTarget);
 
       // Query IShellLink for the IPersistFile interface for saving the 
       // shortcut in persistent storage. 
        hres = psl->QueryInterface(IID_IPersistFile,(LPVOID*)&ppf); 
 
        if (SUCCEEDED(hres))
		{
			// Save the link by calling IPersistFile::Save.
			// (Unicode build: TCHAR == WCHAR, so no manual conversion required.)
#ifdef UNICODE
			hres = ppf->Save(LinkLocation, TRUE);
#else
			const int wlen = MultiByteToWideChar(CP_ACP, 0, LinkLocation, -1, NULL, 0);
			if(wlen > 0)
			{
				vector<wchar_t> wbuf((size_t)wlen);
				MultiByteToWideChar(CP_ACP, 0, LinkLocation, -1, wbuf.data(), wlen);
				hres = ppf->Save(wbuf.data(), TRUE);
			}
			else
			{
				hres = E_FAIL;
			}
#endif
            ppf->Release(); 
        } 
        psl->Release(); 
    } 
    return hres; 
}
//===========================================================================
//===========================================================================
void RemoveLink(const TCHAR *LinkLocation) 
{
    DeleteFile(LinkLocation);
}
//===========================================================================
//===========================================================================
bool GetMatrixCommandLine(_tstring &Target)
{
	unsigned int RetStrSize = 128;
	_TCHAR *RetStr = (_TCHAR *)malloc(sizeof(_TCHAR)*RetStrSize);
	if(RetStr == NULL)
	{
		Target = _T("matrix.exe");
		return false;
	}

	while((RetStrSize - 1) == GetPrivateProfileString(_T("ZMatrixSS"),_T("MatrixCommandLine"),_T("matrix.exe"),RetStr,RetStrSize,_T("ZMatrixSS.ini")))
	{
		RetStrSize += 128;
		_TCHAR *NewRetStr = (_TCHAR *)realloc(RetStr,sizeof(_TCHAR)*RetStrSize);
		if(NewRetStr == NULL)
		{
			free(RetStr);
			Target = _T("matrix.exe");
			return false;
		}
		RetStr = NewRetStr;
	}

	Target = RetStr;

	free(RetStr);

	return true;
}
//===========================================================================
//===========================================================================
void BeginScreenSaveMode(HWND WindowToNotify,UINT MessageToSend)
{
	if(WindowToNotify != NULL)
	{
		NotificationPair NewPair(WindowToNotify,MessageToSend);
		if(WindowsToNotifyWhenSSDone.end() == find(WindowsToNotifyWhenSSDone.begin(),WindowsToNotifyWhenSSDone.end(),NewPair))
		{
			WindowsToNotifyWhenSSDone.push_back(NewPair);
		}
	}

	if(!InScreenSaveMode)
	{
		if(MatrixObject == NULL) return;

        // Modernization: avoid COM activation/registration by directly instantiating
        // the renderer implementation.
        try
        {
            PreScreenSaveMatrixObject = (IzsMatrix*) new zsMatrix(*MatrixObject);
        }
        catch(...)
        {
            PreScreenSaveMatrixObject = NULL;
        }
        if(PreScreenSaveMatrixObject == NULL)
        {
            MB("Failed to create PreScreenSaveMatrixObject");
            return;
        }
		PreScreenSaveRefreshTime = RefreshTime;
		PreScreenSavePriorityClass = GetPriorityClass(GetCurrentProcess());
		PreScreenSavePauseState = Paused;
		Paused = false;

		if(BlendScreenSaverWithBGOnly)
		{
			if(FileExists(AppScreenSaverConfigFilePath.c_str()))
			{
				LoadConfig(MatrixObject,RefreshTime,AppScreenSaverConfigFilePath.c_str());
				SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
			}
		}
		else
		{
			if(DesktopIsCleared)
			{
				RestoreOrigDesktop();
			}


			HDC target = GetDC(0);
			SetViewportOrgEx(target,gscreenLeft,gscreenTop,NULL);
			HDC TempDC = CreateCompatibleDC(target);



			RECT ClientRect;
			GetClientRect(ghWnd,&ClientRect);
			int Width = ClientRect.right - ClientRect.left;
			int Height = ClientRect.bottom - ClientRect.top;

			HBITMAP hBGBitmap = CreateCompatibleBitmap(target,Width,Height);


			HBITMAP hOldTempBmp = (HBITMAP)SelectObject(TempDC,hBGBitmap);
			BitBlt(TempDC,0,0,Width,Height,target,ClientRect.left,ClientRect.top,SRCCOPY);
			SelectObject(TempDC,hOldTempBmp);
			DeleteDC(TempDC);

			SetViewportOrgEx(target,0,0,NULL);
			ReleaseDC(0,target);


			if(FileExists(AppScreenSaverConfigFilePath.c_str()))
			{
				LoadConfig(MatrixObject,RefreshTime,AppScreenSaverConfigFilePath.c_str());
				SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
			}



			MatrixObject->SetBGBitmap(hBGBitmap);

			if(!DeleteObject(hBGBitmap))
			{
				DWORD Temp = GetLastError();
				MB("Failed to delete old BG bitmap after starting a screensave");
			}


			BYTE CurrentBGAlpha = GetBGAlpha();
			if( !DesktopIsCleared && ((CurrentBGAlpha < 128) || (MatrixObject->GetBGMode() == bgmodeColor)))
			{
				ClearDesktop();
			}
		}



		if (!RegisterClassEx(&ScreenSaverDummyClass))
		{
			MB("Failed to register dummy matrix window class");
		}
		else
		{

			ScreenSaverDummyWindow = CreateWindowEx(WS_EX_TOPMOST|WS_EX_TOOLWINDOW,DummyMatrixWindowClassName,_T("DummyMatrixWindow"),WS_POPUP,gscreenLeft,gscreenTop,gscreenWidth,gscreenHeight,
													NULL,NULL,ghInstance,NULL);

			ShowWindow(ScreenSaverDummyWindow,SW_SHOW);
		}

		GetCursorPos(&MouseScreenPointAtScreenSaveStart);
		ShowCursor(FALSE);

		InScreenSaveMode = true;
		SetMouseMessageHook(ghWnd);
		CheckMenuItem(gSysTrayPopup,ID_SCREENSAVE,MF_CHECKED);
	}
}
//===========================================================================
//===========================================================================
void EndScreenSaveMode(void)
{

	if(InScreenSaveMode)
	{



		if((MatrixObject != NULL) && (PreScreenSaveMatrixObject != NULL))
		{
			MatrixObject->CopyFrom(*PreScreenSaveMatrixObject);
			PreScreenSaveMatrixObject->Release();
			PreScreenSaveMatrixObject = NULL;

			RefreshTime = PreScreenSaveRefreshTime;

			if(PreScreenSavePauseState)
			{
				KillTimer(ghWnd,REFRESH_TIMER_ID);
				Paused = true;
			}
			else
			{
				SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
			}

			SetPriorityClass(GetCurrentProcess(),PreScreenSavePriorityClass);

/*
//SaveBitmap(PreScreenSaveBGBitmap,_T("BitmapSetAfterScreenSave.bmp"));
			HBITMAP OldBitmap = MatrixObject->SetBGBitmap_NonCopy(PreScreenSaveBGBitmap);
//SaveBitmap(OldBitmap,_T("BitmapReplacedAfterScreenSave.bmp"));

			PreScreenSaveBGBitmap = NULL;

			if(!DeleteObject(OldBitmap))
			{
				DWORD Temp = GetLastError();
				MB("Failed to delete old BG bitmap after a screensave");
			}
*/

		}


		InScreenSaveMode = false;
		ClearMouseMessageHook(ghWnd);
		CheckMenuItem(gSysTrayPopup,ID_SCREENSAVE,MF_UNCHECKED);


		ShowWindow(ScreenSaverDummyWindow,SW_HIDE);

		if(!DestroyWindow(ScreenSaverDummyWindow))
		{
			MB("Failed to destroy dummy matrix window");
		}


		if (!UnregisterClass(DummyMatrixWindowClassName,ghInstance))
		{
			MB("Failed to unregister dummy matrix window class");
		}

		ShowCursor(TRUE);

		EnforceDesktop();

		RedrawWindow(NULL,NULL,NULL,RDW_ALLCHILDREN | RDW_ERASE | RDW_INVALIDATE | RDW_ERASENOW);
		//SendMessage(HWND_BROADCAST,WM_PAINT,0,0);

	}


	vector<NotificationPair>::iterator Iter = WindowsToNotifyWhenSSDone.begin();

	for(;Iter != WindowsToNotifyWhenSSDone.end();++Iter)
	{
		PostMessage(Iter->first,Iter->second,0,0);
	}
	WindowsToNotifyWhenSSDone.clear();
}
//===========================================================================
//===========================================================================
static _tstring GetZMatrixScreenSaverPath()
{
	// Win11: prefer the screen saver that ships alongside the main executable
	// (bin\<Configuration>\ZMatrixSS.scr).
	_TCHAR modulePath[MAX_PATH + 1] = {0};
	const DWORD len = GetModuleFileName(NULL, modulePath, MAX_PATH);
	if(len == 0 || len >= MAX_PATH)
	{
		return _tstring();
	}

	_TCHAR* lastSlash = _tcsrchr(modulePath, _T('\\'));
	if(!lastSlash)
	{
		lastSlash = _tcsrchr(modulePath, _T('/'));
	}
	if(lastSlash)
	{
		*(lastSlash + 1) = _T('\0'); // keep trailing slash
	}

	_tstring path = modulePath;
	path += _T("ZMatrixSS.scr");
	return path;
}

static bool IsZMatrixScreenSaverPath(const _TCHAR* value)
{
	const _tstring expected = GetZMatrixScreenSaverPath();
	return (!expected.empty() && value && (_tcsicmp(expected.c_str(), value) == 0));
}

//===========================================================================
//===========================================================================
void SetZMatrixSS(void)
{

	HKEY hKey;


	if(ERROR_SUCCESS == RegOpenKeyEx(HKEY_CURRENT_USER,_T("Control Panel\\Desktop"),0,KEY_READ | KEY_WRITE,&hKey))
	{
		_TCHAR ScreenSaverPathBuffer[MAX_PATH+1];
		DWORD BufferPathInBytes = sizeof(_TCHAR)*(MAX_PATH + 1);
		memset(ScreenSaverPathBuffer,0,BufferPathInBytes);


		DWORD TypeQueried = 0;
		DWORD QueriedSize = BufferPathInBytes;
		if(ERROR_SUCCESS == RegQueryValueEx(hKey,_T("SCRNSAVE.EXE"),0,&TypeQueried,(LPBYTE)ScreenSaverPathBuffer,&QueriedSize))
		{
			if(TypeQueried == REG_SZ)
			{
				const DWORD cbPre = (DWORD)((_tcslen(ScreenSaverPathBuffer) + 1) * sizeof(_TCHAR));
				if(ERROR_SUCCESS != RegSetValueEx(hKey,_T("SCRNSAVE.EXE_PreZMatrix"),0,REG_SZ,(LPBYTE)ScreenSaverPathBuffer,cbPre))
				{
					MB("Failed to backup previous screensaver.");
				}
			}
			else
			{
				MB("Previous screensaver not backed up because of bizzare queried type.");
			}
		}

		const _tstring ssPath = GetZMatrixScreenSaverPath();
		if(ssPath.empty())
		{
			MB("Failed to resolve ZMatrixSS.scr path.");
			RegCloseKey(hKey);
			return;
		}
		_tcscpy_s(ScreenSaverPathBuffer, _countof(ScreenSaverPathBuffer), ssPath.c_str());

		const DWORD cbSet = (DWORD)((_tcslen(ScreenSaverPathBuffer) + 1) * sizeof(_TCHAR));
		if(ERROR_SUCCESS != RegSetValueEx(hKey,_T("SCRNSAVE.EXE"),0,REG_SZ,(LPBYTE)ScreenSaverPathBuffer,cbSet))
		{
			MB("Failed to set ZMatrixSS as the current screen saver.(RegSetValueEx)");
		}

		RegCloseKey(hKey);
	}
	else
	{
		MB("Failed to set ZMatrixSS as the current screen saver.(RegOpenKeyEx)");
	}
}
//===========================================================================
//===========================================================================
void UnSetZMatrixSS(void)
{

	HKEY hKey;


	if(ERROR_SUCCESS == RegOpenKeyEx(HKEY_CURRENT_USER,_T("Control Panel\\Desktop"),0,KEY_READ | KEY_WRITE,&hKey))
	{
		_TCHAR ScreenSaverPathBuffer[MAX_PATH+1];
		DWORD BufferPathInBytes = sizeof(_TCHAR)*(MAX_PATH + 1);
		memset(ScreenSaverPathBuffer,0,BufferPathInBytes);


		DWORD TypeQueried = 0;
		DWORD QueriedSize = BufferPathInBytes;
		if(ERROR_SUCCESS == RegQueryValueEx(hKey,_T("SCRNSAVE.EXE"),0,&TypeQueried,(LPBYTE)ScreenSaverPathBuffer,&QueriedSize))
		{
			if(TypeQueried == REG_SZ)
			{
				if(IsZMatrixScreenSaverPath(ScreenSaverPathBuffer))
				{
					TypeQueried = 0;
					QueriedSize = BufferPathInBytes;
					memset(ScreenSaverPathBuffer,0,BufferPathInBytes);

					if(ERROR_SUCCESS == RegQueryValueEx(hKey,_T("SCRNSAVE.EXE_PreZMatrix"),0,&TypeQueried,(LPBYTE)ScreenSaverPathBuffer,&QueriedSize))
					{
						if(TypeQueried == REG_SZ)
						{
							const DWORD cbRestore = (DWORD)((_tcslen(ScreenSaverPathBuffer) + 1) * sizeof(_TCHAR));
							if(ERROR_SUCCESS != RegSetValueEx(hKey,_T("SCRNSAVE.EXE"),0,REG_SZ,(LPBYTE)ScreenSaverPathBuffer,cbRestore))
							{
								MB("Failed to restore previous screensaver.");
							}

							RegDeleteValue(hKey,_T("SCRNSAVE.EXE_PreZMatrix"));

						}
						else
						{
							MB("Previous screensaver not restored because of bizzare queried type when reading backed up screensaver.");
						}
					}
					else
					{
						RegDeleteValue(hKey,_T("SCRNSAVE.EXE"));
					}
				}
				else
				{
					RegDeleteValue(hKey,_T("SCRNSAVE.EXE_PreZMatrix"));
				}
			}
			else
			{
				MB("Previous screensaver not restored because of bizzare queried type when reading current screensaver.");
			}
		}



		RegCloseKey(hKey);
	}
	else
	{
		MB("Failed to restore the original screen saver.(RegOpenKeyEx)");
	}
}
//===========================================================================
//===========================================================================
void SetZMatrixSS_NoBackup(void)
{
	HKEY hKey;


	if(ERROR_SUCCESS == RegOpenKeyEx(HKEY_CURRENT_USER,_T("Control Panel\\Desktop"),0,KEY_READ | KEY_WRITE,&hKey))
	{
		_TCHAR ScreenSaverPathBuffer[MAX_PATH+1];
		DWORD BufferPathInBytes = sizeof(_TCHAR)*(MAX_PATH + 1);
		memset(ScreenSaverPathBuffer,0,BufferPathInBytes);

		const _tstring ssPath = GetZMatrixScreenSaverPath();
		if(ssPath.empty())
		{
			MB("Failed to resolve ZMatrixSS.scr path.");
			RegCloseKey(hKey);
			return;
		}
		_tcscpy_s(ScreenSaverPathBuffer, _countof(ScreenSaverPathBuffer), ssPath.c_str());

		const DWORD cbSet = (DWORD)((_tcslen(ScreenSaverPathBuffer) + 1) * sizeof(_TCHAR));
		if(ERROR_SUCCESS != RegSetValueEx(hKey,_T("SCRNSAVE.EXE"),0,REG_SZ,(LPBYTE)ScreenSaverPathBuffer,cbSet))
		{
			MB("Failed to set ZMatrixSS as the current screen saver.(RegSetValueEx)");
		}

		RegCloseKey(hKey);
	}
	else
	{
		MB("Failed to set ZMatrixSS as the current screen saver.(RegOpenKeyEx)");
	}
}
//===========================================================================
//===========================================================================
void ProcessMiscConfiguration(void)
{
	unsigned int RetStrSize = 128;
	_TCHAR *RetStr = (_TCHAR *)malloc(sizeof(_TCHAR)*RetStrSize);
	if(RetStr == NULL) return;

	while((RetStrSize - 1) == GetPrivateProfileString(_T("ZMatrix"),_T("SetAsScreenSaverWhileRunning"),_T("false"),RetStr,RetStrSize,_T("./ZMatrix.ini")))
	{
		RetStrSize += 128;
		_TCHAR *NewRetStr = (_TCHAR *)realloc(RetStr,sizeof(_TCHAR)*RetStrSize);
		if(NewRetStr == NULL) break;
		RetStr = NewRetStr;
	}

	if(!_tcsicmp(_T("true"),RetStr))
	{
		SetZMatrixSS();
		UnSetSSWhenDone = true;

		AlwaysSetAsScreenSaverWhileRunning = true;
		CheckMenuItem(gSysTrayPopup,ID_ALWAYS_SET_AS_SCREENSAVER_WHILE_RUNNING,MF_CHECKED);
	}
	else
	{
		AlwaysSetAsScreenSaverWhileRunning = false;
		CheckMenuItem(gSysTrayPopup,ID_ALWAYS_SET_AS_SCREENSAVER_WHILE_RUNNING,MF_UNCHECKED);
	}




	while((RetStrSize - 1) == GetPrivateProfileString(_T("General"),_T("BlendScreenSaverWithBGOnly"),_T("false"),RetStr,RetStrSize,AppMiscConfigFilePath.c_str()))
	{
		RetStrSize += 128;
		_TCHAR *NewRetStr = (_TCHAR *)realloc(RetStr,sizeof(_TCHAR)*RetStrSize);
		if(NewRetStr == NULL) break;
		RetStr = NewRetStr;
	}

	if(!_tcsicmp(_T("true"),RetStr))
	{
		BlendScreenSaverWithBGOnly = true;
		CheckMenuItem(gSysTrayPopup,ID_BLEND_SCREENSAVER_WITH_BG_ONLY,MF_CHECKED);
	}
	else
	{
		BlendScreenSaverWithBGOnly = false;
		CheckMenuItem(gSysTrayPopup,ID_BLEND_SCREENSAVER_WITH_BG_ONLY,MF_UNCHECKED);
	}



	free(RetStr);

}
//===========================================================================
//===========================================================================
void SetAlwaysSetAsScreenSaverWhileRunning(bool NewVal)
{
	if(NewVal != AlwaysSetAsScreenSaverWhileRunning)
	{
		if(NewVal)
		{
			AlwaysSetAsScreenSaverWhileRunning = true;
			CheckMenuItem(gSysTrayPopup,ID_ALWAYS_SET_AS_SCREENSAVER_WHILE_RUNNING,MF_CHECKED);

			SetZMatrixSS();
			UnSetSSWhenDone = true;

			WritePrivateProfileString(_T("ZMatrix"),_T("SetAsScreenSaverWhileRunning"),_T("true"),_T("./ZMatrix.ini"));
		}
		else
		{
			AlwaysSetAsScreenSaverWhileRunning = false;
			CheckMenuItem(gSysTrayPopup,ID_ALWAYS_SET_AS_SCREENSAVER_WHILE_RUNNING,MF_UNCHECKED);

			UnSetZMatrixSS();
			UnSetSSWhenDone = false;

			WritePrivateProfileString(_T("ZMatrix"),_T("SetAsScreenSaverWhileRunning"),_T("false"),_T("./ZMatrix.ini"));
		}
	}
}
//===========================================================================
//===========================================================================
void SetBlendScreenSaverWithBGOnly(bool NewVal)
{
	if(NewVal != BlendScreenSaverWithBGOnly)
	{
		if(NewVal)
		{
			BlendScreenSaverWithBGOnly = true;
			CheckMenuItem(gSysTrayPopup,ID_BLEND_SCREENSAVER_WITH_BG_ONLY,MF_CHECKED);

			WritePrivateProfileString(_T("General"),_T("BlendScreenSaverWithBGOnly"),_T("true"),AppMiscConfigFilePath.c_str());
		}
		else
		{
			BlendScreenSaverWithBGOnly = false;
			CheckMenuItem(gSysTrayPopup,ID_BLEND_SCREENSAVER_WITH_BG_ONLY,MF_UNCHECKED);

			WritePrivateProfileString(_T("General"),_T("BlendScreenSaverWithBGOnly"),_T("false"),AppMiscConfigFilePath.c_str());
		}
	}
}
//===========================================================================
//===========================================================================
bool LaunchConfig(IzsMatrix *&ObjectToConfig)
{
    bool RetVal = false;

    if(ObjectToConfig == NULL)
        return false;

    if(!AlreadyInConfig)
    {
        AlreadyInConfig = true;

        // Local backup so we can revert if the user cancels.
        IzsMatrix *BackupObjectToConfig = NULL;
        try
        {
            BackupObjectToConfig = (IzsMatrix*) new zsMatrix(*ObjectToConfig);
        }
        catch(...)
        {
            BackupObjectToConfig = NULL;
        }
        if(BackupObjectToConfig == NULL)
        {
            MB("Failed to create BackupObjectToConfig");
            AlreadyInConfig = false;
            return false;
        }

        unsigned int BackupRefreshTime = RefreshTime;
        DWORD BackupPriority = GetPriorityClass(GetCurrentProcess());

        UINT PreviousPauseMenuItemState = EnableMenuItem(gSysTrayMenu,ID_PAUSE,MF_GRAYED);
        bool PreviousPauseState = Paused;
        if(Paused)
        {
            SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
            Paused = false;
        }

        // Ensure the config file exists.
        if(!FileExists(AppConfigFilePath.c_str()))
        {
            CopyFile(_TEXT("default.cfg"), AppConfigFilePath.c_str(), FALSE);
        }

        // Built-in config flow: open the file, then (optionally) reload.
        if(ZM_LaunchConfigUi(ghWnd, AppConfigFilePath.c_str(), _T("ZMatrix Configuration")))
        {
            // Reload settings from disk and apply.
            LoadConfig(ObjectToConfig, RefreshTime, AppConfigFilePath.c_str());
            RetVal = true;
        }
        else
        {
            // Revert.
            ObjectToConfig->CopyFrom(*BackupObjectToConfig);
            RefreshTime = BackupRefreshTime;
            SetPriorityClass(GetCurrentProcess(), BackupPriority);
            RetVal = false;
        }

        if(PreviousPauseState)
        {
            KillTimer(ghWnd,REFRESH_TIMER_ID);
            Paused = true;
        }
        else
        {
            SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
        }

        EnableMenuItem(gSysTrayMenu,ID_PAUSE,PreviousPauseMenuItemState);

        BackupObjectToConfig->Release();
        AlreadyInConfig = false;
    }

    // Historically this persisted any in-memory changes made by the UI.
    // In this modern build, the UI edits the .cfg file directly; we still
    // normalize/write the file to ensure ConfigDPI and other keys are present.
    if(RetVal)
    {
        SaveConfig(ObjectToConfig, RefreshTime);
    }

    return RetVal;
}

//===========================================================================
//===========================================================================
bool LaunchScreenSaverConfig(IzsMatrix *&ObjectToConfig)
{
    bool RetVal = false;

    if(ObjectToConfig == NULL)
        return false;

    if(!AlreadyInConfig)
    {
        AlreadyInConfig = true;

        IzsMatrix *BackupObjectToConfig = NULL;
        try
        {
            BackupObjectToConfig = (IzsMatrix*) new zsMatrix(*ObjectToConfig);
        }
        catch(...)
        {
            BackupObjectToConfig = NULL;
        }
        if(BackupObjectToConfig == NULL)
        {
            MB("Failed to create BackupObjectToConfig");
            AlreadyInConfig = false;
            return false;
        }

        unsigned int BackupRefreshTime = RefreshTime;
        DWORD BackupPriority = GetPriorityClass(GetCurrentProcess());

        bool CreatedFile = false;
        if(!FileExists(AppScreenSaverConfigFilePath.c_str()))
        {
            // Seed screen saver config from the main config if possible.
            if(FileExists(AppConfigFilePath.c_str()))
                CopyFile(AppConfigFilePath.c_str(), AppScreenSaverConfigFilePath.c_str(), TRUE);
            else
                CopyFile(_TEXT("default.cfg"), AppScreenSaverConfigFilePath.c_str(), FALSE);
            CreatedFile = true;
        }

        UINT PreviousPauseMenuItemState = EnableMenuItem(gSysTrayMenu,ID_PAUSE,MF_GRAYED);
        bool PreviousPauseState = Paused;
        Paused = false;

        // Preview the screen saver config live while editing.
        LoadConfig(ObjectToConfig, RefreshTime, AppScreenSaverConfigFilePath.c_str());
        SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);

        if(ZM_LaunchConfigUi(ghWnd, AppScreenSaverConfigFilePath.c_str(), _T("ZMatrix Screen Saver Configuration")))
        {
            // Reload to reflect edits.
            LoadConfig(ObjectToConfig, RefreshTime, AppScreenSaverConfigFilePath.c_str());

            // Persist a normalized copy.
            SaveConfig(ObjectToConfig, RefreshTime, AppScreenSaverConfigFilePath.c_str());

            // Restore the running (non-screensaver) configuration.
            ObjectToConfig->CopyFrom(*BackupObjectToConfig);
            RefreshTime = BackupRefreshTime;
            SetPriorityClass(GetCurrentProcess(), BackupPriority);

            RetVal = true;
        }
        else
        {
            // Cancel: revert preview and optionally remove a newly created file.
            ObjectToConfig->CopyFrom(*BackupObjectToConfig);
            RefreshTime = BackupRefreshTime;
            SetPriorityClass(GetCurrentProcess(), BackupPriority);

            if(CreatedFile)
            {
                DeleteFile(AppScreenSaverConfigFilePath.c_str());
            }

            RetVal = false;
        }

        if(PreviousPauseState)
        {
            KillTimer(ghWnd,REFRESH_TIMER_ID);
            Paused = true;
        }
        else
        {
            SetTimer(ghWnd,REFRESH_TIMER_ID,RefreshTime,0);
        }

        EnableMenuItem(gSysTrayMenu,ID_PAUSE,PreviousPauseMenuItemState);

        BackupObjectToConfig->Release();
        AlreadyInConfig = false;
    }

    return RetVal;
}

//===========================================================================
//===========================================================================
bool SaveConfig(IzsMatrix *Matrix,unsigned int RefreshTime,const _TCHAR *ConfigFile)
{
    if(Matrix == NULL)
        return false;

    if(ConfigFile == NULL)
    {
        ConfigFile = AppConfigFilePath.c_str();
    }

    const UINT dpi = ZM_GetDpiForWindowSafe(ghWnd);
    return ZM_SaveConfigToFile(Matrix, RefreshTime, GetPriorityClass(GetCurrentProcess()), ConfigFile, dpi);
}

//===========================================================================
//===========================================================================
bool LoadConfig(IzsMatrix *Matrix,unsigned int &RefreshTime,const _TCHAR *ConfigFile)
{
    if(Matrix == NULL)
        return false;

    if(ConfigFile == NULL)
    {
        ConfigFile = AppConfigFilePath.c_str();
    }

    if(!FileExists(ConfigFile))
    {
        CopyFile(_TEXT("default.cfg"), (_TCHAR *)ConfigFile, FALSE);
    }

    DWORD PriorityClass = IDLE_PRIORITY_CLASS;
    const UINT dpi = ZM_GetDpiForWindowSafe(ghWnd);

    bool RetVal = false;
    try
    {
        RetVal = ZM_LoadConfigFromFile(Matrix, RefreshTime, PriorityClass, ConfigFile, dpi);
    }
    catch(...)
    {
        MB("Exception while loading config file");
        RetVal = false;
    }

    SetPriorityClass(GetCurrentProcess(), PriorityClass);
    SetTimer(ghWnd, REFRESH_TIMER_ID, RefreshTime, NULL);

    Paused = false;

    return RetVal;
}

//===========================================================================
//===========================================================================
void BeforeClose(void)
{
	//Do these things here and now because otherwise, the program may be
	//killed before it gets done.

	static bool AlreadyClosing = false;

	if(!AlreadyClosing)
	{
		AlreadyClosing = true;

		ClearDesktopMonitorHook(ghWnd);

		//SaveConfig(MatrixObject,RefreshTime);

		if(UnSetSSWhenDone)
		{
			UnSetZMatrixSS();
		}


		StopRegistryListenerThread();
		DestroyTopLevelListener();

		RestoreOrigDesktop();
		ShowCursor(TRUE);


		DeleteObject(ValidRGN);
		DestroyMenu(gSysTrayMenu);
		DestroyIcon(IconData.hIcon);



		Shell_NotifyIcon(NIM_DELETE,&IconData);

		MatrixObject->Release();

		MatrixObject = NULL;

		if(PreScreenSaveMatrixObject != NULL)
		{
			PreScreenSaveMatrixObject->Release();
			PreScreenSaveMatrixObject = NULL;
		}

		if(!DestroyWindow(ghWnd))
			MB("Failed to delete ZMatrix rendering window");

		if(!UnregisterClass(szWinName,ghInstance))
			MB("Failed to unregister ZMatrix rendering class");
	}
}
//===========================================================================
//===========================================================================
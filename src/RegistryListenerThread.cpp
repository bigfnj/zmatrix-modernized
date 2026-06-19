/*!=========================================================================
//
//  Program:   ZMatrix
//  Module:    $RCSfile: RegistryListenerThread.cpp,v $
//  Language:  C/C++
//  Date:      $Date: 2003/05/12 07:43:56 $
//  Version:   $Revision: 1.8 $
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

#include "RegistryListenerThread.h"
using namespace std; // OK in .cpp files


DWORD RegistryListenerThreadId = 0;
HANDLE RegistryThreadHandle = NULL;

HANDLE StopRegistryListenerEvent = NULL;



//===========================================================================
//===========================================================================
void RegQueryStringAndRealloc(HKEY hKey,const _TCHAR *ValueName,_TCHAR * &Buffer,DWORD &BufferSizeInTCHARs)
{
	DWORD BufferSizeInBytes = BufferSizeInTCHARs*sizeof(_TCHAR);

	while(ERROR_MORE_DATA == RegQueryValueEx(hKey,ValueName,NULL,NULL,(LPBYTE)Buffer,&BufferSizeInBytes))
	{
		BufferSizeInTCHARs = BufferSizeInBytes/sizeof(_TCHAR);
		if(BufferSizeInBytes%sizeof(_TCHAR))
		{
			BufferSizeInTCHARs++;
		}
		BufferSizeInBytes = BufferSizeInTCHARs*sizeof(_TCHAR);

		_TCHAR *NewBuffer = (_TCHAR *) realloc(Buffer,BufferSizeInBytes);
		if(NewBuffer == NULL)
		{
			// realloc failed; original Buffer is still valid. Bail out.
			break;
		}
		Buffer = NewBuffer;
	}
	Buffer[(BufferSizeInBytes/sizeof(_TCHAR)) - 1] = '\0';
}
//===========================================================================
//===========================================================================
DWORD WINAPI RegistryListenerThread(LPVOID lpParameter)
{

	HANDLE HandlesToWaitFor[2];
	HANDLE RegistryChangedEvent = CreateEvent(NULL,FALSE,FALSE,NULL);
	HKEY hKey;
	DWORD SignaledHandle = 0;
	bool Done = false;

	_tstring WallpaperBeforeWait;
	_tstring WallpaperAfterWait;
	_tstring WallpaperStyleBeforeWait;
	_tstring WallpaperStyleAfterWait;
	_tstring TileWallpaperBeforeWait;
	_tstring TileWallpaperAfterWait;
	_tstring PatternBeforeWait;
	_tstring PatternAfterWait;
	_TCHAR *Buffer = (_TCHAR *)malloc(sizeof(_TCHAR)*(MAX_PATH + 1));
	DWORD BufferSizeInTCHARs = MAX_PATH + 1;

	HandlesToWaitFor[0] = StopRegistryListenerEvent;
	HandlesToWaitFor[1] = RegistryChangedEvent;



	if(ERROR_SUCCESS == RegOpenKeyEx(HKEY_CURRENT_USER,_TEXT("Control Panel\\Desktop"),0,KEY_NOTIFY | KEY_READ,&hKey))
	{

		while(!Done)
		{

			RegQueryStringAndRealloc(hKey,_T("Wallpaper"),Buffer,BufferSizeInTCHARs);
			WallpaperBeforeWait = Buffer;
			RegQueryStringAndRealloc(hKey,_T("WallpaperStyle"),Buffer,BufferSizeInTCHARs);
			WallpaperStyleBeforeWait = Buffer;
			RegQueryStringAndRealloc(hKey,_T("TileWallpaper"),Buffer,BufferSizeInTCHARs);
			TileWallpaperBeforeWait = Buffer;
			RegQueryStringAndRealloc(hKey,_T("Pattern"),Buffer,BufferSizeInTCHARs);
			PatternBeforeWait = Buffer;



			if(ERROR_SUCCESS == RegNotifyChangeKeyValue(hKey,FALSE,REG_NOTIFY_CHANGE_LAST_SET,RegistryChangedEvent,TRUE))
			{
				SignaledHandle = WaitForMultipleObjects(2,HandlesToWaitFor,FALSE,INFINITE);

				switch(SignaledHandle)
				{
				//Triggered by a stop request
				case(WAIT_OBJECT_0):
					{
						Done = true;
					}
					break;
				//Triggered by a registry change
				case(WAIT_OBJECT_0 + 1):
					{

						RegQueryStringAndRealloc(hKey,_T("WallpaperStyle"),Buffer,BufferSizeInTCHARs);
						WallpaperStyleAfterWait = Buffer;
						RegQueryStringAndRealloc(hKey,_T("TileWallpaper"),Buffer,BufferSizeInTCHARs);
						TileWallpaperAfterWait = Buffer;
						RegQueryStringAndRealloc(hKey,_T("Pattern"),Buffer,BufferSizeInTCHARs);
						PatternAfterWait = Buffer;
						RegQueryStringAndRealloc(hKey,_T("Wallpaper"),Buffer,BufferSizeInTCHARs);
						WallpaperAfterWait = Buffer;


						if(WallpaperAfterWait.compare(WallpaperBeforeWait))
						{
							PostMessage(ghWnd,WM_DESKTOPWALLPAPERCHANGED,0,0);
						}
						else if((WallpaperStyleAfterWait.compare(WallpaperStyleBeforeWait)) ||
								(TileWallpaperAfterWait.compare(TileWallpaperBeforeWait)) ||
								(PatternAfterWait.compare(PatternBeforeWait))
							   )
						{
							PostMessage(ghWnd,WM_OTHERDESKTOPSETTINGCHANGED,0,0);
						}

					}
					break;
				default:
					{
					}
					break;
				}

			}
			else
			{
				Done = true;
			}
		}


		RegCloseKey(hKey);
	}

	CloseHandle(RegistryChangedEvent);

	if(Buffer != NULL)
	{
		free(Buffer);
	}

	return 0;

}
//===========================================================================
//===========================================================================
void CreateRegistryListenerThread(void)
{
	StopRegistryListenerEvent = CreateEvent(NULL,TRUE,FALSE,NULL);

	RegistryThreadHandle = CreateThread(NULL,0,RegistryListenerThread,NULL,0,&RegistryListenerThreadId);
}
//===========================================================================
//===========================================================================
void StopRegistryListenerThread(void)
{
	SetEvent(StopRegistryListenerEvent);

	// Wait generously for the thread to finish. If it doesn't exit in time,
	// log the error but do NOT call TerminateThread (it corrupts process state).
	DWORD RetVal = WaitForSingleObject(RegistryThreadHandle, 8000);
	if(RetVal != WAIT_OBJECT_0)
	{
		_tstring ErrMessage(_T("Registry listener thread did not exit cleanly: "));
		switch(RetVal)
		{
		case(WAIT_ABANDONED):
			ErrMessage += _T("WAIT_ABANDONED");
			break;
		case(WAIT_TIMEOUT):
			ErrMessage += _T("WAIT_TIMEOUT");
			break;
		case(WAIT_FAILED):
			{
				DWORD Err = GetLastError();
				_TCHAR ErrorAsString[32];
				_sntprintf_s(ErrorAsString, _countof(ErrorAsString), _TRUNCATE, _T("%lu"), (unsigned long)Err);
				ErrMessage += _T("WAIT_FAILED (error ");
				ErrMessage += ErrorAsString;
				ErrMessage += _T(")");
			}
			break;
		}
		OutputDebugString(ErrMessage.c_str());
		OutputDebugString(_T("\n"));
	}
	CloseHandle(RegistryThreadHandle);
	RegistryThreadHandle = NULL;
	CloseHandle(StopRegistryListenerEvent);
	StopRegistryListenerEvent = NULL;
}

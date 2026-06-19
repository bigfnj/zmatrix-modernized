#pragma once

#include <tchar.h>

// Registered window message used to request a running ZMatrix instance
// to reload and apply a configuration file.
//
// lParam: const _TCHAR* path to config file (pointer is valid in-process)
#define UWM_ZM_CONFIG_APPLY_ID _T("UWM_ZM_CONFIG_APPLY-{F0C7E5C5-0A1B-4B70-9C6B-7A3F0B1F3C2D}")

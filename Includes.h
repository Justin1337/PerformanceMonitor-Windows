#pragma once

// Target the Windows 10 API surface.
#ifdef _WIN32_WINNT
#undef _WIN32_WINNT
#endif
#define _WIN32_WINNT 0x0A00

#ifdef NTDDI_VERSION
#undef NTDDI_VERSION
#endif
#define NTDDI_VERSION 0x0A000000

#ifdef WINVER
#undef WINVER
#endif
#define WINVER 0x0A00

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <unknwn.h>
#include <objidl.h>

// UI / DWM / Shell
#include <dwmapi.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>

// GDI+
#include <gdiplus.h>

// PDH (GPU)
#include <pdh.h>
#include <pdhmsg.h>

// Networking
#include <iphlpapi.h>
#include <netioapi.h>

// STL
#include <stdint.h>
#include <string>
#include <vector>

// Link libs
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "pdh.lib")
#pragma comment(lib, "iphlpapi.lib")

#pragma comment(lib, "comdlg32.lib")

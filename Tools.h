#pragma once
#include "Includes.h"
#include <string>

// Helpers
int  ClampInt(int v, int lo, int hi);
int  MaxInt(int a, int b);
BYTE AlphaFromPct(int pct);

std::wstring GetExePath();

// Blur
void EnableBlurBehind(HWND hwnd, bool enable);

// Dialogs
bool PickColorDialog(HWND owner, COLORREF& ioColor);
bool PickFontDialog(HWND owner, LOGFONTW& ioLf);

// Launch at sign-in (HKCU Run)
bool IsAutostartEnabled();
bool StartupLinkMatches();
bool SetAutostartEnabled(bool enable);

bool IsOwnRunCommand(const std::wstring& cmd);

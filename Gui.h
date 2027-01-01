// Gui.h
#pragma once
#include "Includes.h"
#include "Enums.h"
#include "Config.h"
#include "Metrics.h"

struct GuiState
{
    HWND hwndWidget = nullptr;
    HWND hwndSettings = nullptr;
    HWND hwndClock = nullptr;

    bool trayAdded = false;
    HICON trayIcon = nullptr;
};

bool GuiInit(HINSTANCE hInst, GuiState& io);
void GuiShutdown(GuiState& io);
bool GuiClosing();
HWND GuiClockWindow();

// Render trigger
void GuiRequestRedraw();

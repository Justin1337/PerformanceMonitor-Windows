#pragma once
#include "Includes.h"

#include "Gui.h"
#include "Config.h"
#include "Metrics.h"

struct AppState
{
    ULONG_PTR gdiToken = 0;
    GuiState  gui{};
    bool      running = false;
};

bool AppInit(HINSTANCE hInst, AppState& io);
void AppShutdown(AppState& io);

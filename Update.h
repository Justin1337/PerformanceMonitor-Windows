#pragma once
#include "Includes.h"
#include "Version.h"

namespace Update {
    // Run before app initialization. A negative result continues startup.
    int Dispatch(int argc, wchar_t** argv);
    void Ready(HWND widget);

    // UI thread only. Gameplay, recording and recovery block updates.
    void Request(HWND widget, bool blocked);
    void Tick(HWND widget, bool blocked);
    void RefreshColors();
    bool Busy();
    void Shutdown();
}

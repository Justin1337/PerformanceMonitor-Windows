#pragma once
#include "Metrics.h"

namespace Gaming {
    // All state belongs to the UI thread. The hook only posts messages.
    bool Init(HWND widget);
    void Focus();
    void Tick(HWND widget, const MetricsSnapshot& sample, bool fresh);
    void Menu(HWND widget);
    void Toggle(HWND widget);
    bool AutoEnabled();
    void Stop();
    void Shutdown();
    bool Blocked();
    bool Running();
    const wchar_t* Label();
    DWORD Pid();
}

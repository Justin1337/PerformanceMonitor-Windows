#pragma once
#include <windows.h>
#include <string>

namespace Legacy {
    // Startup reads and backs up files. Only Review requests consent and starts
    // a time-limited recovery operation.
    std::wstring Inspect();
    std::wstring Status();
    bool Pending();
    void Review(HWND parent);
    void Shutdown();
}

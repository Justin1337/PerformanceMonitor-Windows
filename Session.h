#pragma once
#include <windows.h>
#include <string>

namespace Session {
    // Call before UI startup. A return value of -1 delegates to the main program.
    int Dispatch(int argc, wchar_t** argv);
    // Only live processes in the same user account and Windows session qualify.
    // Requires SYNCHRONIZE and PROCESS_QUERY_LIMITED_INFORMATION.
    bool Identify(HANDLE process, std::wstring& path);

    // The guard rechecks foreground ownership before raising the game's priority.
    // Start accepts a request. Only Active confirms that the change took effect.
    bool Start(HANDLE game, DWORD seconds);
    void Stop();
    void Shutdown();   // Stop both guards and join after the message loop exits.
    bool Recover();    // At startup or on explicit retry.

    bool Busy();
    bool Active();
    bool Pending();
    std::wstring Status();

    // Independent of priority and foreground ownership. The game handle
    // identifies the process whose lifetime bounds the power plan change.
    namespace Power {
        bool Start(HANDLE game);
        void Stop();
        bool Busy();
        bool Active();
        bool Pending();
        bool Changed(); // The last session preserved an external plan selection.
        std::wstring Status();
        bool Recover();
    }
}

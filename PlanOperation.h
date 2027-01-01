#pragma once
#include <windows.h>

// The power guard runs independently of the shorter priority sessions.
namespace PlanOperation {
enum class Result : DWORD {
    Restored=80, Unavailable, Blocked, Failed, Pending, Changed, NoChange,
    Cancelled, OnBattery, StartupRequired, ProvisionFailed
};
Result Run(HANDLE stop,HANDLE widget,HANDLE game,HANDLE confirmed);
Result Recover();
}

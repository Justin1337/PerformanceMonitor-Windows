#pragma once
#include <windows.h>
#include <string>
#include <vector>

// The LUID links DXGI adapters to PDH instances within a session.
// Do not use it as a persistent hardware identifier.
struct AdapterProfile
{
    std::wstring name;
    ULONGLONG luid = 0;
    UINT vendor = 0;
    SIZE_T dedicatedBytes = 0;
};

struct SystemProfile
{
    std::wstring cpuName, gpuName;
    std::vector<AdapterProfile> adapters;
    bool topologyKnown = false, isHybridCpu = false, smt = false;
    DWORD logicalCores = 0, physicalCores = 0, processorGroups = 0;
    DWORD ramMB = 0;
    int acPower = -1; // 1 AC, 0 battery, -1 unknown
    bool isWifi = false;
    DWORD linkMbps = 0;
    bool isAdmin = false;
};

std::vector<AdapterProfile> ReadAdapters();
SystemProfile ReadSystemProfile();

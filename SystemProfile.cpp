#include "Includes.h"
#include "SystemProfile.h"
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <intrin.h>
#include <cstring>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "advapi32.lib")

namespace
{
    bool IsElevated()
    {
        HANDLE token{};
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
        TOKEN_ELEVATION elevation{};
        DWORD size = sizeof(elevation);
        const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, size, &size);
        CloseHandle(token);
        return ok && elevation.TokenIsElevated;
    }

    std::wstring CpuName()
    {
        // The extended CPUID brand string contains at most 48 ASCII characters.
        int registers[4]{};
        __cpuid(registers, 0x80000000);
        if (static_cast<unsigned>(registers[0]) < 0x80000004) return L"(unknown)";
        char name[49]{};
        for (int i = 0; i < 3; ++i)
        {
            __cpuid(registers, 0x80000002 + i);
            std::memcpy(name + 16 * i, registers, 16);
        }
        const std::string text(name);
        const auto first = text.find_first_not_of(" \t");
        if (first == std::string::npos) return L"(unknown)";
        const auto trimmed = text.substr(first, text.find_last_not_of(" \t") - first + 1);
        return std::wstring(trimmed.begin(), trimmed.end());
    }

    void ReadTopology(SystemProfile& profile)
    {
        // Count across processor groups and respect variable record sizes.
        // Discard the entire topology if any record has an unexpected layout.
        profile.logicalCores = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        profile.processorGroups = GetActiveProcessorGroupCount();
        DWORD length = 0;
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length) ||
            GetLastError() != ERROR_INSUFFICIENT_BUFFER || !length || length > 16 * 1024 * 1024) return;
        std::vector<BYTE> buffer(length);
        using Record = SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
        if (!GetLogicalProcessorInformationEx(RelationProcessorCore,
            reinterpret_cast<Record*>(buffer.data()), &length)) return;
        DWORD cores = 0;
        bool smt = false;
        BYTE low = 255, high = 0;
        for (DWORD pos = 0; pos < length;)
        {
            constexpr size_t minimum = offsetof(Record, Processor) + sizeof(PROCESSOR_RELATIONSHIP);
            if (length - pos < minimum) return;
            const auto* record = reinterpret_cast<const Record*>(buffer.data() + pos);
            if (record->Relationship != RelationProcessorCore ||
                record->Size < minimum || record->Size > length - pos) return;
            const auto& cpu = record->Processor;
            low = std::min(low, cpu.EfficiencyClass);
            high = std::max(high, cpu.EfficiencyClass);
            smt |= (cpu.Flags & LTP_PC_SMT) != 0;
            ++cores;
            pos += record->Size;
        }
        profile.physicalCores = cores;
        profile.topologyKnown = cores > 0;
        profile.smt = smt;
        profile.isHybridCpu = high > low; // Use efficiency classes, not the CPU name.
    }

    void ReadLink(SystemProfile& profile)
    {
        MIB_IF_TABLE2* table = nullptr;
        if (GetIfTable2(&table) != NO_ERROR || !table) return;
        for (ULONG i = 0; i < table->NumEntries; ++i)
        {
            const MIB_IF_ROW2& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp ||
                !row.InterfaceAndOperStatusFlags.HardwareInterface ||
                row.TransmitLinkSpeed == MAXULONG64) continue;
            const auto rate = row.TransmitLinkSpeed / 1000000;
            if (rate > profile.linkMbps && rate <= MAXDWORD)
            {
                profile.linkMbps = static_cast<DWORD>(rate);
                profile.isWifi = row.Type == IF_TYPE_IEEE80211;
            }
        }
        FreeMibTable(table);
    }
}

std::vector<AdapterProfile> ReadAdapters()
{
    using Microsoft::WRL::ComPtr;
    std::vector<AdapterProfile> result;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return result;
    for (UINT i = 0; ; ++i)
    {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        const auto luid = (static_cast<ULONGLONG>(desc.AdapterLuid.HighPart) << 32)
                        | desc.AdapterLuid.LowPart;
        result.push_back({ desc.Description, luid, desc.VendorId, desc.DedicatedVideoMemory });
    }
    return result;
}

SystemProfile ReadSystemProfile()
{
    SystemProfile p;
    p.isAdmin = IsElevated();
    p.cpuName = CpuName();
    p.adapters = ReadAdapters();
    p.gpuName = p.adapters.empty() ? L"(unknown)" : p.adapters.front().name;
    ReadTopology(p);
    MEMORYSTATUSEX memory{ sizeof(memory) };
    if (GlobalMemoryStatusEx(&memory))
        p.ramMB = static_cast<DWORD>(memory.ullTotalPhys / 1048576);
    SYSTEM_POWER_STATUS power{};
    if (GetSystemPowerStatus(&power) && power.ACLineStatus <= 1) p.acPower = power.ACLineStatus;
    ReadLink(p);
    return p;
}

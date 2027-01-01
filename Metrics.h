#pragma once
#include "Includes.h"
#include "Enums.h"
#include <cmath>
#include <limits>

// NaN marks missing data. A measured zero is valid.
// Defer rounding until display.
inline constexpr float kMissingMetric = std::numeric_limits<float>::quiet_NaN();

struct MetricsSnapshot
{
    LONGLONG qpc = 0, frequency = 0;     // QPC ticks and ticks per second
    double seconds = 0;                  // Seconds since the last sample, zero at startup
    float cpu = kMissingMetric;          // GetSystemTimes, total CPU usage (%)
    float ram = kMissingMetric;          // GlobalMemoryStatusEx, physical memory in use (%)
    float gpu = kMissingMetric;          // PDH, busiest individual 3D engine (%)
    float disk = kMissingMetric;         // PDH, busiest drive (%)
    float net = kMissingMetric;          // NetIO2, greater of receive and transmit utilization (%)
    float temp = kMissingMetric;         // NVML, selected GPU temperature (°C)
    float cpuTemp = kMissingMetric;      // CPU sensor or CPU thermal zone (°C)
    float rxMbps = kMissingMetric, txMbps = kMissingMetric; // NetIO2, Mbit/s
    float busiestGpu = kMissingMetric;   // PDH, busiest GPU engine of any type (%)
    float dedicatedMiB = kMissingMetric, sharedMiB = kMissingMetric; // PDH, adapter memory usage
    float capacityMiB = kMissingMetric;  // DXGI, dedicated capacity rather than budget
    float availableMiB = kMissingMetric, commitMiB = kMissingMetric; // Available physical memory and committed memory
    float pageReads = kMissingMetric;    // PDH, reads per second to resolve hard page faults
    float gameCpu = kMissingMetric;      // GetProcessTimes, percentage of one logical processor
    float maxCore = kMissingMetric;      // PDH, busiest logical processor (%)
    std::wstring adapterName, engineName, diskName, netName;
    ULONGLONG adapterLuid = 0, netLuid = 0;
    DWORD gamePid = 0;
    bool gameAdapterConfirmed = false;    // The game PID has an active 3D engine on this adapter.
};

// UI thread only. Availability describes the latest sample.
// Missing data must not change the user's choice of visible rows.
extern uint32_t gMetricAvail;
void MetricsInit();
void MetricsShutdown();
void MetricsReset(); // Clear delta baselines after standby or a session change.
bool TickMetrics(MetricsSnapshot& out, bool economy = false, DWORD gamePid = 0, bool visible = true);
bool GpuIsAvailable();

inline constexpr int kHistN = 40;
struct Ring
{
    int head = 0, count = 0;
    void Push(float value, LONGLONG qpc);
    float Get(int idx) const; // Index zero is the oldest sample.
    LONGLONG Time(int idx) const;
private:
    float values[kHistN]{};
    LONGLONG times[kHistN]{};
};

Ring* HistForMetric(uint32_t bit);

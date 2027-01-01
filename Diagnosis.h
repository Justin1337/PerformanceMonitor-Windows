#pragma once
#include "Metrics.h"
#include <algorithm>
#include <array>

namespace Diagnosis {
// The UI thread tracks only the last 30 seconds for the current foreground
// game. A measurement is never used to choose a process or to grant consent.
class Window {
    static constexpr double length = 30.0, minimum = .85*length;
    enum Flag : unsigned {
        CpuValid=1, GpuValid=2, GpuBusy=4, RamValid=8, RamBusy=16,
        Complete=32, StartLoad=64, KeepLoad=128
    };
    struct Interval {
        double elapsed{}, measured{};
        unsigned flags{};
    };
    // 120 entries at 250 ms, plus room for timer jitter.
    std::array<Interval,160> ring{};
    size_t cursor{}, count{};
    LONGLONG tick{}, frequency{};
    DWORD pid{};
    ULONGLONG adapter{};
    unsigned cores{};
    struct Evidence {
        unsigned samples{};
        double span{}, gpu{}, ram{}, gpuBusy{}, ramBusy{}, complete{}, startLoad{}, recentLoad{};
    } t;
    bool gpu{}, ram{};

    static bool percent(double value) { return value >= 0 && value <= 100; }
    static bool known(double value) { return value >= 0 && std::isfinite(value); }

    static unsigned assess(const MetricsSnapshot& s, unsigned n)
    {
        unsigned flags = percent(s.cpu) ? unsigned(CpuValid) : 0u;
        if (percent(s.gpu) && (std::isnan(s.busiestGpu) || percent(s.busiestGpu))) {
            flags |= GpuValid;
            if (s.gpu >= 95 || s.busiestGpu >= 95) flags |= GpuBusy;
        }
        // High RAM usage alone does not establish memory pressure.
        if (percent(s.ram) && known(s.availableMiB) && known(s.pageReads)) {
            flags |= RamValid;
            if (s.ram >= 90 && s.availableMiB <= 1536 && s.pageReads >= 5) flags |= RamBusy;
        }
        if (!n || !(flags & CpuValid) || !(flags & GpuValid) || !(flags & RamValid) ||
            !s.gameAdapterConfirmed || !s.adapterLuid || !percent(s.maxCore) ||
            !known(s.gameCpu) || s.gameCpu <= 0 || s.gameCpu > 100.0*n) return flags;

        // Convert system utilization to single-logical-processor units before
        // subtracting the game's CPU time. Allow slight clock skew between APIs.
        const double other = double(s.cpu)*n - s.gameCpu;
        if (other < -5.0) return flags;
        flags |= Complete;
        if (flags & RamBusy) return flags;
        const double busiest = std::isnan(s.busiestGpu) ? s.gpu : std::max(s.gpu,s.busiestGpu);
        if (s.cpu >= 65 && s.maxCore >= 90 && s.gameCpu >= 50 && other >= 75 && busiest < 80)
            flags |= StartLoad;
        if (s.cpu >= 55 && s.maxCore >= 80 && s.gameCpu >= 40 && other >= 50 && busiest < 90)
            flags |= KeepLoad;
        return flags;
    }

    bool full() const { return t.span >= length - 1e-8; }
    void update()
    {
        // A short interval after a gap covers only its measured tail.
        // Clip the oldest interval at the exact observation boundary.
        t = {};
        for (size_t i = 0; i < count && t.span < length; ++i) {
            const auto& x = ring[(cursor + ring.size() - 1 - i) % ring.size()];
            const double span = std::min(length - t.span, x.elapsed);
            const double dt = std::min(span, x.measured);
            if (dt > 0 && (x.flags & CpuValid)) ++t.samples;
            if (t.recentLoad == t.span && (x.flags & StartLoad)) t.recentLoad += dt;
            t.span += span;
            auto add = [&](unsigned bit, double& seconds) { if (x.flags & bit) seconds += dt; };
            add(GpuValid, t.gpu); add(GpuBusy, t.gpuBusy);
            add(RamValid, t.ram); add(RamBusy, t.ramBusy);
            add(Complete, t.complete); add(StartLoad, t.startLoad);
        }
        // Keep pressure warnings until the load has clearly subsided.
        gpu = full() && t.gpu >= minimum && t.gpuBusy >= t.gpu*(gpu ? .45 : .70);
        ram = full() && t.ram >= minimum && t.ramBusy >= t.ram*(ram ? .20 : .40);
    }

public:
    void reset() { *this = Window{}; }
    bool ready() const { return full() && t.samples >= 25 && t.complete >= minimum; }
    bool adaptiveStart() const {
        return ready() && t.startLoad >= .70*t.complete && t.recentLoad >= 5.0 && !gpu && !ram;
    }
    // The session controller enforces the five-second grace period.
    bool adaptiveKeep() const {
        if (!count) return false;
        const auto& latest = ring[(cursor + ring.size() - 1) % ring.size()];
        return latest.measured == latest.elapsed && (latest.flags & KeepLoad) != 0;
    }

    void sample(const MetricsSnapshot& s, unsigned logicalCores)
    {
        if (!s.gamePid || s.qpc <= 0 || s.frequency <= 0) { reset(); return; }
        // Start a fresh time base after process changes, adapter changes or long gaps.
        const bool restart = !tick || pid != s.gamePid || adapter != s.adapterLuid ||
            cores != logicalCores || frequency != s.frequency || s.qpc <= tick;
        const double elapsed = restart ? 0.0 : double(s.qpc-tick)/double(s.frequency);
        if (restart || elapsed > 4.5) {
            reset();
            frequency = s.frequency; tick = s.qpc; pid = s.gamePid;
            adapter = s.adapterLuid; cores = logicalCores;
            return;
        }
        tick = s.qpc;
        // Reject intervals that double-count time beyond a small rounding tolerance.
        const double measured = s.seconds > 0 && s.seconds <= elapsed + 1e-6 ?
            std::min(s.seconds, elapsed) : 0.0;
        ring[cursor] = { elapsed, measured, assess(s, logicalCores) };
        cursor = (cursor+1) % ring.size();
        count = std::min(count+1, ring.size());
        update();
    }

    std::wstring summary() const
    {
        if (!full()) return L"Checking load · " + std::to_wstring(int(t.span)) + L" of 30 s";
        if (ram) return L"Memory pressure · priority unchanged";
        if (gpu) return L"High GPU load · priority unchanged";
        if (!ready()) return L"Waiting for reliable CPU, GPU and memory readings";
        if (adaptiveStart()) return L"Sustained CPU contention";
        return L"Waiting for sustained CPU contention";
    }
};
}

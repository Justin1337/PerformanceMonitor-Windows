#include "Metrics.h"
#include "Config.h"
#include "SystemProfile.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <psapi.h>
#include <winternl.h>
#include <d3dkmthk.h>

#pragma comment(lib, "psapi.lib")

uint32_t gMetricAvail = 0;

namespace
{
    constexpr double MiB = 1048576.0;
    using Clock = std::chrono::steady_clock;

    ULONGLONG Ticks(FILETIME t)
    {
        return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
    }

    struct Cpu
    {
        ULONGLONG idle, kernel, user;
        bool valid;

        static Cpu Read()
        {
            FILETIME i{}, k{}, u{};
            if (!GetSystemTimes(&i, &k, &u)) return {};
            return { Ticks(i), Ticks(k), Ticks(u), true };
        }

        float Since(const Cpu& prev) const
        {
            if (!valid || !prev.valid || idle < prev.idle || kernel < prev.kernel || user < prev.user)
                return kMissingMetric;
            // Kernel time includes idle time. Subtract the idle delta once.
            const auto total = (kernel - prev.kernel) + (user - prev.user);
            if (!total || idle - prev.idle > total) return kMissingMetric;
            return static_cast<float>(100.0 * (total - (idle - prev.idle)) / total);
        }
    };

    struct ProcessTime
    {
        ULONGLONG created = 0, cpu = 0;
        static ProcessTime Read(DWORD pid)
        {
            if (!pid) return {};
            HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
            if (!h) return {};
            FILETIME c{}, e{}, k{}, u{};
            bool ok = GetProcessTimes(h, &c, &e, &k, &u) && WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
            CloseHandle(h);
            return ok ? ProcessTime{ Ticks(c), Ticks(k) + Ticks(u) } : ProcessTime{};
        }
    };

    void Memory(MetricsSnapshot& s)
    {
        MEMORYSTATUSEX m{ sizeof(m) };
        if (GlobalMemoryStatusEx(&m) && m.ullTotalPhys && m.ullAvailPhys <= m.ullTotalPhys)
        {
            s.availableMiB = static_cast<float>(m.ullAvailPhys / MiB);
            s.ram = static_cast<float>(100.0 * (m.ullTotalPhys - m.ullAvailPhys) / m.ullTotalPhys);
        }
        PERFORMANCE_INFORMATION pi{ sizeof(pi) };
        if (GetPerformanceInfo(&pi, sizeof(pi)))
            s.commitMiB = static_cast<float>(pi.CommitTotal * (pi.PageSize / MiB));
    }

    // Prefer a physical link, falling back to one virtual interface. Never sum both.
    // Reset the baseline on LUID changes, link changes or counter resets.
    struct Link
    {
        ULONGLONG rx, tx, down, up;
        bool Rates(const Link& previous, double dt, MetricsSnapshot& s) const
        {
            if (!(dt > 0) || rx < previous.rx || tx < previous.tx ||
                down != previous.down || up != previous.up) return false;
            const double in = (rx - previous.rx) * 8.0 / dt;
            const double out = (tx - previous.tx) * 8.0 / dt;
            s.rxMbps = static_cast<float>(in / 1e6);
            s.txMbps = static_cast<float>(out / 1e6);
            // Full-duplex links have independent receive and transmit capacities.
            if (down && up && down != MAXULONG64 && up != MAXULONG64)
                s.net = static_cast<float>(std::min(100.0, std::max(in / down, out / up) * 100.0));
            return true;
        }
    };

    struct Network
    {
        std::map<ULONGLONG, Link> links;
        void Collect(const MIB_IF_ROW2* rows, ULONG size, MetricsSnapshot& s)
        {
            std::map<ULONGLONG, Link> current;
            int rank = -1;
            float peak = -1;
            for (ULONG i = 0; i < size; ++i)
            {
                const auto& row = rows[i];
                if (row.OperStatus != IfOperStatusUp || row.Type == IF_TYPE_SOFTWARE_LOOPBACK ||
                    row.MediaConnectState == MediaConnectStateDisconnected) continue;
                const auto id = row.InterfaceLuid.Value;
                const Link now{ row.InOctets, row.OutOctets, row.ReceiveLinkSpeed, row.TransmitLinkSpeed };
                current.emplace(id, now);
                const auto prev = links.find(id);
                MetricsSnapshot reading;
                const bool valid = prev != links.end() && now.Rates(prev->second, s.seconds, reading);
                const int priority = 2 * row.InterfaceAndOperStatusFlags.HardwareInterface + int(valid);
                const float speed = valid ? reading.rxMbps + reading.txMbps : -1;
                if (priority < rank || (priority == rank && speed <= peak)) continue;
                peak = speed;
                rank = priority;
                s.rxMbps = reading.rxMbps;
                s.txMbps = reading.txMbps;
                s.net = reading.net;
                s.netName = row.Alias;
                s.netLuid = id;
            }
            links.swap(current);
        }
        void Read(MetricsSnapshot& s)
        {
            MIB_IF_TABLE2* raw = nullptr;
            if (GetIfTable2(&raw) != NO_ERROR || !raw) { links.clear(); return; }
            std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> table(raw, &FreeMibTable);
            Collect(table->Table, table->NumEntries, s);
        }
    };

    bool Valid(const PDH_FMT_COUNTERVALUE& v)
    {
        return (v.CStatus == PDH_CSTATUS_VALID_DATA || v.CStatus == PDH_CSTATUS_NEW_DATA) &&
               std::isfinite(v.doubleValue) && v.doubleValue >= 0;
    }

    using Item = PDH_FMT_COUNTERVALUE_ITEM_W;
    // A second MORE_DATA result may report an unreliable size.
    // Start each retry with a fresh size query and limit the number of attempts to three.
    template<class Fetch, class Visit>
    bool CounterArray(Fetch fetch, Visit visit)
    {
        for (int attempt = 0; attempt < 3; ++attempt)
        {
            DWORD bytes = 0, n = 0;
            if (fetch(&bytes, &n, nullptr) != PDH_MORE_DATA || !bytes || bytes > 32 * 1024 * 1024)
                return false;
            std::vector<BYTE> storage(bytes);
            auto* items = reinterpret_cast<Item*>(storage.data());
            DWORD status = fetch(&bytes, &n, items);
            if (status == PDH_MORE_DATA || status == PDH_INVALID_ARGUMENT) continue;
            if (status != ERROR_SUCCESS || n > storage.size() / sizeof(Item)) return false;
            // A nonempty array may contain only invalid instances. Report
            // failure so a persistently stale query reaches the retry path.
            bool usable = false;
            for (DWORD i = 0; i < n; ++i)
                if (items[i].szName && *items[i].szName && Valid(items[i].FmtValue))
                {
                    visit(items[i].szName, items[i].FmtValue.doubleValue);
                    usable = true;
                }
            return usable;
        }
        return false;
    }

    template<class Visit>
    bool Array(PDH_HCOUNTER counter, Visit visit)
    {
        if (!counter) return false;
        return CounterArray([&](DWORD* bytes, DWORD* n, Item* items)
        {
            return PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                                 bytes, n, items);
        }, visit);
    }

    struct Gpu
    {
        using Key = std::tuple<ULONGLONG, unsigned, unsigned, std::wstring>;
        // Combine process contributions only for the same LUID, physical node,
        // engine index and engine type.
        std::map<Key, double> engines;
        std::map<Key, double> target;
        void Add(const wchar_t* name, double value, DWORD game)
        {
            unsigned pid, hi, lo, node, number;
            wchar_t type[64]{};
            if (swscanf_s(name, L"pid_%u_luid_0x%x_0x%x_phys_%u_eng_%u_engtype_%63ls",
                          &pid, &hi, &lo, &node, &number, type, 64u) != 6) return;
            Key key{ (static_cast<ULONGLONG>(hi) << 32) | lo, node, number, type };
            engines[key] += value;
            if (game && game == pid) target[key] += value;
        }

        unsigned Select(const std::vector<AdapterProfile>& adapters, MetricsSnapshot& s) const
        {
            // Default to the first hardware adapter. Prefer the game's busiest 3D engine.
            // Never combine readings across adapters.
            ULONGLONG luid = adapters.empty() ? 0 : adapters.front().luid;
            unsigned node = 0;
            double best = 0;
            for (const auto& entry : target)
            {
                const auto& [id, physical, index, type] = entry.first;
                if (_wcsicmp(type.c_str(), L"3D") || entry.second <= best) continue;
                best = entry.second;
                luid = id;
                node = physical;
            }
            if (!luid && !engines.empty()) luid = std::get<0>(engines.begin()->first);
            s.adapterLuid = luid;
            s.gameAdapterConfirmed = luid && best > 0;
            for (const auto& adapter : adapters)
                if (adapter.luid == luid)
                {
                    s.adapterName = adapter.name;
                    if (adapter.dedicatedBytes)
                        s.capacityMiB = static_cast<float>(adapter.dedicatedBytes / MiB);
                }
            for (const auto& [key, usage] : engines)
            {
                const auto& [id, physical, index, type] = key;
                if (id != luid || physical != node) continue;
                const auto value = static_cast<float>(std::min(100.0, usage));
                if (!std::isfinite(s.busiestGpu) || value > s.busiestGpu)
                {
                    s.busiestGpu = value;
                    s.engineName = type + L" #" + std::to_wstring(index);
                }
                if (!_wcsicmp(type.c_str(), L"3D") && (!std::isfinite(s.gpu) || value > s.gpu))
                    s.gpu = value;
            }
            return node;
        }
    };

    // DXGI can expose multiple LUIDs for one GPU.
    // Use the PCI address to match the physical device to NVML.
    bool PciAddress(ULONGLONG luid, char (&address)[32])
    {
        HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        if (!gdi) return false;
        const auto open = reinterpret_cast<PFND3DKMT_OPENADAPTERFROMLUID>(
            GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
        const auto query = reinterpret_cast<PFND3DKMT_QUERYADAPTERINFO>(
            GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
        const auto close = reinterpret_cast<PFND3DKMT_CLOSEADAPTER>(
            GetProcAddress(gdi, "D3DKMTCloseAdapter"));
        if (!open || !query || !close) return false;
        D3DKMT_OPENADAPTERFROMLUID request{};
        request.AdapterLuid.LowPart = static_cast<DWORD>(luid);
        request.AdapterLuid.HighPart = static_cast<LONG>(luid >> 32);
        if (open(&request) < 0) return false;
        D3DKMT_ADAPTERADDRESS pci{};
        D3DKMT_QUERYADAPTERINFO info{};
        info.hAdapter = request.hAdapter;
        info.Type = KMTQAITYPE_ADAPTERADDRESS;
        info.pPrivateDriverData = &pci;
        info.PrivateDriverDataSize = sizeof(pci);
        const auto status = query(&info);
        D3DKMT_CLOSEADAPTER release{ request.hAdapter };
        if (close(&release) < 0 || status < 0) return false;
        if (pci.BusNumber > 255 || pci.DeviceNumber > 31 || pci.FunctionNumber > 7) return false;
        return sprintf_s(address, "%02x:%02x.%x", pci.BusNumber, pci.DeviceNumber, pci.FunctionNumber) > 0;
    }

    // Load an installed NVML library from System32 only. Bind once per LUID
    // and report a temperature only for an unambiguous match.
    struct Temperature
    {
        HMODULE module = nullptr;
        void* device = nullptr;
        int (*shutdown)() = nullptr;
        int (*read)(void*, unsigned, unsigned*) = nullptr;
        bool initialized = false;
        unsigned failures = 0;
        Clock::time_point retry{};
        ULONGLONG bound = 0, failedAdapter = 0;

        ~Temperature() { Close(); }

        void Close()
        {
            if (initialized) shutdown();
            if (module) FreeLibrary(module);
            initialized = false;
            module = nullptr;
            device = nullptr;
            bound = 0;
            failures = 0;
            read = nullptr;
            shutdown = nullptr;
        }

        void Open()
        {
            module = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module) return;
            const auto init = reinterpret_cast<int(*)()>(GetProcAddress(module, "nvmlInit_v2"));
            shutdown = reinterpret_cast<decltype(shutdown)>(GetProcAddress(module, "nvmlShutdown"));
            read = reinterpret_cast<decltype(read)>(GetProcAddress(module, "nvmlDeviceGetTemperature"));
            initialized = init && shutdown && read && init() == 0;
        }

        void Bind(ULONGLONG luid, bool single)
        {
            device = nullptr;
            bound = luid;
            const auto pci = reinterpret_cast<int(*)(const char*, void**)>(
                GetProcAddress(module, "nvmlDeviceGetHandleByPciBusId_v2"));
            char address[32]{};
            void* candidate = nullptr;
            if (pci && PciAddress(luid, address) && !pci(address, &candidate))
            {
                device = candidate;
                return;
            }
            // Without PCI data, require a unique match on both sides.
            if (!single) return;
            const auto count = reinterpret_cast<int(*)(unsigned*)>(GetProcAddress(module, "nvmlDeviceGetCount_v2"));
            const auto at = reinterpret_cast<int(*)(unsigned, void**)>(GetProcAddress(module, "nvmlDeviceGetHandleByIndex_v2"));
            unsigned n = 0;
            if (count && at && !count(&n) && n == 1 && !at(0, &candidate)) device = candidate;
        }

        float Read(const std::vector<AdapterProfile>& adapters, ULONGLONG luid)
        {
            int matches = 0;
            bool selected = false;
            for (const auto& adapter : adapters)
                if (adapter.vendor == 0x10de)
                {
                    ++matches;
                    selected |= adapter.luid == luid;
                }
            if (!selected || !luid || (failedAdapter == luid && Clock::now() < retry)) return kMissingMetric;
            if (!initialized) Open();
            if (initialized && bound != luid) Bind(luid, matches == 1);
            unsigned c = 0;
            if (device && !read(device, 0, &c) && c > 0 && c < 150)
            {
                failures = 0;
                return static_cast<float>(c);
            }
            // Driver restarts can invalidate a previously working device
            // without changing the LUID. Back off before reacquiring it.
            if (!device || ++failures >= 3)
            {
                Close();
                failedAdapter = luid;
                retry = Clock::now() + std::chrono::seconds(30);
            }
            return kMissingMetric;
        }
    };

    struct Options
    {
        uint32_t enabled = 0;
        int ms = 1000;
        bool economy = false;
        DWORD pid = 0;
        bool operator!=(const Options& other) const
        {
            return enabled != other.enabled || ms != other.ms ||
                   economy != other.economy || pid != other.pid;
        }
    };

    // Only the sampler owns these handles. Query together once per interval
    // and validate each counter independently.
    class Counters
    {
        PDH_HQUERY query = nullptr;
        PDH_HCOUNTER gpu{}, disk{}, dedicated{}, shared{}, pages{}, core{};
        bool warm = false, missing = false;
        Clock::time_point retry{};
        unsigned failures = 0;

        void Add(PDH_HCOUNTER& counter, const wchar_t* path)
        {
            if (PdhAddEnglishCounterW(query, path, 0, &counter) != ERROR_SUCCESS)
            {
                counter = nullptr;
                missing = true;
            }
        }

        void Open(const Options& cfg)
        {
            retry = Clock::now() + std::chrono::seconds(30);
            missing = false;
            if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS)
            {
                query = nullptr;
                return;
            }
            if ((cfg.enabled & MET_DISK) || cfg.pid)
                Add(disk, LR"(\PhysicalDisk(*)\% Idle Time)");
            if ((cfg.enabled & MET_GPU) || cfg.pid)
            {
                Add(gpu, LR"(\GPU Engine(*)\Utilization Percentage)");
                if (!cfg.economy || cfg.pid)
                {
                    Add(dedicated, LR"(\GPU Adapter Memory(*)\Dedicated Usage)");
                    Add(shared, LR"(\GPU Adapter Memory(*)\Shared Usage)");
                }
            }
            if (cfg.pid)
            {
                Add(pages, LR"(\Memory\Page Reads/sec)");
                Add(core, LR"(\Processor Information(*)\% Processor Time)");
            }
        }

        void Close()
        {
            if (query) PdhCloseQuery(query);
            query = nullptr;
            gpu = disk = dedicated = shared = pages = core = nullptr;
            warm = false;
            failures = 0;
        }

    public:
        ~Counters() { Close(); }
        void Read(const Options& cfg, MetricsSnapshot& s, const std::vector<AdapterProfile>& adapters)
        {
            if (!cfg.pid && !(cfg.enabled & (MET_GPU | MET_DISK))) return;
            if ((!query || missing || failures >= 3) && Clock::now() >= retry)
            {
                Close();
                Open(cfg);
            }
            if (!query) return;
            if (PdhCollectQueryData(query) != ERROR_SUCCESS)
            {
                warm = false;
                ++failures;
                return;
            }
            if (!warm) { warm = true; return; }
            bool ok = true;
            if (disk) ok &= Array(disk, [&](const wchar_t* name, double idle)
            {
                // Exclude _Total when enumerating physical drives.
                if (name[0] < L'0' || name[0] > L'9') return;
                const auto load = static_cast<float>(std::max(0.0, 100.0 - idle));
                if (!std::isfinite(s.disk) || load > s.disk) { s.disk = load; s.diskName = name; }
            });
            if (pages)
            {
                PDH_FMT_COUNTERVALUE v{};
                if (PdhGetFormattedCounterValue(pages, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
                                                nullptr, &v) == ERROR_SUCCESS && Valid(v))
                    s.pageReads = static_cast<float>(v.doubleValue);
                else ok = false;
            }
            if (core) ok &= Array(core, [&](const wchar_t* name, double load)
            {
                if (wcschr(name, L'_')) return; // Exclude _Total and group subtotals.
                if (!std::isfinite(s.maxCore) || load > s.maxCore)
                    s.maxCore = static_cast<float>(std::min(load, 100.0));
            });
            Gpu readings;
            if (gpu) ok &= Array(gpu, [&](const wchar_t* name, double usage)
            {
                readings.Add(name, usage, cfg.pid);
            });
            const auto node = readings.Select(adapters, s);
            auto memory = [&](PDH_HCOUNTER counter, float& value)
            {
                if (counter) ok &= Array(counter, [&](const wchar_t* name, double bytes)
                {
                    unsigned hi, lo, physical;
                    if (swscanf_s(name, L"luid_0x%x_0x%x_phys_%u", &hi, &lo, &physical) == 3 &&
                        ((static_cast<ULONGLONG>(hi) << 32) | lo) == s.adapterLuid && node == physical)
                        value = static_cast<float>(bytes / MiB);
                });
            };
            memory(dedicated, s.dedicatedMiB);
            memory(shared, s.sharedMiB);
            failures = ok ? 0 : failures + 1;
        }
    };

    struct Sampler
    {
        LONGLONG last = 0;
        Cpu cpu{};
        ProcessTime process;
        Counters counters;
        Network network;
        Temperature temp;
        std::vector<AdapterProfile> adapters;
        Clock::time_point nextInventory{};

        MetricsSnapshot Read(const Options& cfg)
        {
            MetricsSnapshot s;
            LARGE_INTEGER now{}, frequency{};
            if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&now)) return s;
            s.frequency = frequency.QuadPart;
            s.qpc = now.QuadPart;
            s.gamePid = cfg.pid;
            if (last) s.seconds = static_cast<double>(s.qpc - last) / s.frequency;
            last = s.qpc;
            if (s.seconds < 0 || s.seconds > std::max(5.0, 2.5 * cfg.ms / 1000.0))
            {
                // Emit a single gap marker after a long pause and reset all delta baselines.
                s.seconds = -1;
                return s;
            }
            const auto current = Cpu::Read();
            s.cpu = current.Since(cpu);
            cpu = current;
            if (cfg.pid)
            {
                const auto sample = ProcessTime::Read(cfg.pid);
                if (sample.created && sample.created == process.created &&
                    sample.cpu >= process.cpu && s.seconds > 0)
                    s.gameCpu = static_cast<float>((sample.cpu - process.cpu) / (100000.0 * s.seconds));
                process = sample;
            }
            Memory(s);
            if (cfg.enabled & MET_NET) network.Read(s);
            if ((cfg.pid || (cfg.enabled & (MET_GPU | MET_TEMP))) && Clock::now() >= nextInventory)
            {
                adapters = ReadAdapters();
                nextInventory = Clock::now() + std::chrono::seconds(60);
            }
            if (!adapters.empty()) s.adapterLuid = adapters.front().luid;
            counters.Read(cfg, s, adapters);
            if (!cfg.economy && (cfg.enabled & MET_TEMP))
                s.temp = temp.Read(adapters, s.adapterLuid);
            return s;
        }
    };

    // The UI owns the ring buffers. A bounded queue transfers immutable samples
    // from the worker to the UI.
    Ring histories[kMetricCount];
    std::mutex gate;
    std::condition_variable signal;
    std::thread worker;
    bool stopping = false;
    unsigned generation = 0;
    std::deque<MetricsSnapshot> pending;
    Options options;

    void Run()
    {
        std::unique_ptr<Sampler> sampler;
        unsigned active = 0;
        std::unique_lock<std::mutex> lock(gate);
        while (!stopping)
        {
            const auto cfg = options;
            const auto requested = generation;
            lock.unlock();
            const auto due = Clock::now() + std::chrono::milliseconds(cfg.ms);
            MetricsSnapshot sample;
            try
            {
                if (!sampler || requested != active)
                    sampler = std::make_unique<Sampler>();
                active = requested;
                sample = sampler->Read(cfg);
                if (sample.seconds < 0) { sample.seconds = 0; sampler.reset(); }
            }
            catch (...)
            {
                // Never reissue a stale sample with a fresh timestamp after a provider or allocation failure.
                sampler.reset();
                sample = {};
            }
            lock.lock();
            if (requested == generation && !stopping)
            {
                if (pending.size() == kHistN) pending.pop_front();
                pending.push_back(std::move(sample));
            }
            signal.wait_until(lock, due, [&] { return stopping || requested != generation; });
        }
    }

    Options SettingsFor(bool economy, DWORD gamePid)
    {
        // Maintain game sampling for the 30-second window even at low widget refresh rates.
        return { gMetricEnabled, economy ? 3000 : std::clamp(gS.updateMs, 250, gamePid ? 1000 : 30000),
                 economy, gamePid };
    }

    void Record(const MetricsSnapshot& s)
    {
        const float values[] = { s.cpu, s.ram, s.gpu, s.disk, s.net, s.temp };
        static_assert(_countof(values) == _countof(histories));
        gMetricAvail = 0;
        for (size_t i = 0; i < _countof(values); ++i)
        {
            const auto flag = 1u << i;
            if (std::isfinite(values[i]) || (flag == MET_NET && std::isfinite(s.rxMbps)))
                gMetricAvail |= flag;
            if (gMetricEnabled & flag) histories[i].Push(values[i], s.qpc);
        }
    }
}

void Ring::Push(float value, LONGLONG qpc)
{
    if (qpc <= 0) return;
    if (count && qpc <= Time(count-1)) head = count = 0;
    values[head] = value;
    times[head] = qpc;
    head = (head + 1) % kHistN;
    if (count < kHistN) ++count;
}

float Ring::Get(int idx) const
{
    return idx >= 0 && idx < count ? values[(head - count + idx + kHistN) % kHistN] : kMissingMetric;
}

LONGLONG Ring::Time(int idx) const
{
    return idx >= 0 && idx < count ? times[(head - count + idx + kHistN) % kHistN] : 0;
}

Ring* HistForMetric(uint32_t bit)
{
    for (size_t i = 0; i < _countof(histories); ++i)
        if (bit == (1u << i)) return &histories[i];
    return nullptr;
}

bool GpuIsAvailable() { return (gMetricAvail & MET_GPU) != 0; }

void MetricsInit()
{
    if (worker.joinable()) return;
    stopping = false;
    options = SettingsFor(false, 0);
    MetricsReset();
    worker = std::thread(Run);
}

void MetricsShutdown()
{
    {
        std::lock_guard<std::mutex> lock(gate);
        stopping = true;
        pending.clear();
    }
    signal.notify_one();
    if (worker.joinable()) worker.join();
    gMetricAvail = 0;
}

void MetricsReset()
{
    std::lock_guard<std::mutex> lock(gate);
    ++generation;
    pending.clear();
    for (auto& ring : histories) ring = {};
    gMetricAvail = 0;
    signal.notify_one();
}

bool TickMetrics(MetricsSnapshot& out, bool economy, DWORD gamePid)
{
    const auto request = SettingsFor(economy, gamePid);
    std::lock_guard<std::mutex> lock(gate);
    if (request != options)
    {
        // Preserve other curves when a selection changes. Switching sessions,
        // cadence or power-saving mode starts a new timeline.
        const bool sameSource = request.pid==options.pid && request.ms==options.ms &&
            request.economy==options.economy;
        const uint32_t keep = sameSource ? request.enabled & options.enabled : 0;
        for (size_t i=0; i<_countof(histories); ++i)
            if (!(keep & (1u<<i))) histories[i] = {};
        const auto adapter = out.adapterLuid, network = out.netLuid;
        options = request;
        ++generation;
        pending.clear();
        signal.notify_one();
        out = {};
        if (keep & (MET_GPU|MET_TEMP)) out.adapterLuid = adapter;
        if (keep & MET_NET) out.netLuid = network;
        gMetricAvail = 0;
        return true;
    }
    if (pending.empty()) return false;
    for (const auto& sample : pending)
    {
        // Separate different data sources visually even when both samples are valid.
        if (out.adapterLuid != sample.adapterLuid)
        {
            *HistForMetric(MET_GPU) = {};
            *HistForMetric(MET_TEMP) = {};
        }
        if (out.netLuid != sample.netLuid) *HistForMetric(MET_NET) = {};
        Record(sample);
        out = sample;
    }
    pending.clear();
    return true;
}

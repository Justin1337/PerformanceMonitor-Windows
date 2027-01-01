#pragma once
#include "Metrics.h"
#include <wbemidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <thread>
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

// WMI exposes firmware thermal zones and, on some machines, named sensors.
// Ignore generic zones, trip points and readings without a CPU association.
namespace CpuTemperature {
using Microsoft::WRL::ComPtr;
using Text = std::wstring_view;

inline bool plausible(float c) { return std::isfinite(c) && c > 0 && c < 150; }
inline bool digits(Text s) {
    return !s.empty() && s.find_first_not_of(L"0123456789") == Text::npos;
}
inline bool cpuLabel(Text name) {
    if (name.empty() || name.size() > 256) return false;
    wchar_t normalized[256];
    std::copy(name.begin(),name.end(),normalized);
    for (size_t i = 0; i < name.size(); ++i) {
        auto& ch = normalized[i];
        if (ch >= L'a' && ch <= L'z') ch = static_cast<wchar_t>(ch - L'a' + L'A');
    }
    Text label(normalized,name.size());
    // Instance names can include the ACPI namespace and an instance index.
    const auto separator = label.find_last_of(L"\\./");
    if (separator != Text::npos) label.remove_prefix(separator + 1);
    const auto index = label.rfind(L'_');
    if (index != Text::npos && digits(label.substr(index + 1))) label = label.substr(0,index);
    if (label == L"CPU" || label == L"PROCESSOR" || label == L"CPU PACKAGE" ||
        label == L"CPU TEMPERATURE" || label == L"CPU TEMP" || label == L"CPU THERMAL ZONE")
        return true;
    for (Text prefix : {L"CPU",L"CPU ",L"PROCESSOR ",L"CPU CORE ",L"CPU CORE #"})
        if (label.substr(0,prefix.size()) == prefix && digits(label.substr(prefix.size()))) return true;
    return false;
}

enum class Source { Sensor, ThermalCounter, Acpi };
inline float celsius(Source source, float raw, float kelvin = kMissingMetric) {
    if (source == Source::Sensor) return raw * 0.1f; // Tenths of a degree Celsius
    const float c = raw * 0.1f - 273.15f; // Both high-resolution fields use tenths of a kelvin.
    return source == Source::ThermalCounter && !plausible(c) ? kelvin - 273.15f : c;
}

struct Property {
    VARIANT v{};
    Property(IWbemClassObject* row, LPCWSTR key) { row->Get(key,0,&v,nullptr,nullptr); }
    ~Property() { VariantClear(&v); }
    Property(const Property&) = delete;
    Property& operator=(const Property&) = delete;
    Text text() const {
        return v.vt == VT_BSTR && v.bstrVal ? Text(v.bstrVal,SysStringLen(v.bstrVal)) : Text{};
    }
    float number() const {
        if (v.vt == VT_R4) return v.fltVal;
        if (v.vt == VT_R8) return static_cast<float>(v.dblVal);
        if (v.vt == VT_I4) return static_cast<float>(v.lVal);
        if (v.vt == VT_UI4) return static_cast<float>(v.ulVal);
        return kMissingMetric;
    }
};

// Bound synchronous COM calls as well as the semisynchronous query. A delayed
// provider can only hold the temperature worker, never the main sampler.
class Deadline {
    DWORD id = GetCurrentThreadId();
    static void CALLBACK cancel(PTP_CALLBACK_INSTANCE,void* context,PTP_TIMER) {
        const HRESULT initialized = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        CoCancelCall(*static_cast<DWORD*>(context),0);
        if (SUCCEEDED(initialized)) CoUninitialize();
    }
    PTP_TIMER timer = CreateThreadpoolTimer(cancel,&id,nullptr);
public:
    Deadline() {
        if (!timer) return;
        LARGE_INTEGER relative{};
        relative.QuadPart = -1500LL * 10000;
        FILETIME when{relative.LowPart,static_cast<DWORD>(relative.HighPart)};
        SetThreadpoolTimer(timer,&when,250,0);
    }
    bool armed() const { return timer != nullptr; }
    ~Deadline() {
        if (!timer) return;
        SetThreadpoolTimer(timer,nullptr,0,0);
        WaitForThreadpoolTimerCallbacks(timer,TRUE);
        CloseThreadpoolTimer(timer);
    }
};

struct Provider {
    Source source;
    const wchar_t* name;
    const wchar_t* queryText;
    ComPtr<IWbemServices> service;
    ULONGLONG retry = 0;
    Provider(Source kind, const wchar_t* path, const wchar_t* wql) : source(kind), name(path), queryText(wql) {}
    bool connect() {
        if (service) return true;
        ComPtr<IWbemLocator> locator;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&locator)))) return false;
        BSTR path = SysAllocString(name);
        if (!path) return false;
        HRESULT hr = locator->ConnectServer(path,nullptr,nullptr,nullptr,
            WBEM_FLAG_CONNECT_USE_MAX_WAIT,nullptr,nullptr,&service);
        SysFreeString(path);
        return SUCCEEDED(hr) && service && SUCCEEDED(CoSetProxyBlanket(service.Get(),
            RPC_C_AUTHN_WINNT,RPC_C_AUTHZ_NONE,nullptr,RPC_C_AUTHN_LEVEL_CALL,
            RPC_C_IMP_LEVEL_IMPERSONATE,nullptr,EOAC_NONE));
    }
    float query() {
        Deadline deadline;
        const auto end = GetTickCount64()+1500;
        if (!deadline.armed() || !connect() || GetTickCount64() >= end) return kMissingMetric;
        BSTR language = SysAllocString(L"WQL");
        BSTR statement = SysAllocString(queryText);
        ComPtr<IEnumWbemClassObject> rows;
        HRESULT hr = language && statement ? service->ExecQuery(language,statement,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,nullptr,&rows) : E_OUTOFMEMORY;
        SysFreeString(statement);
        SysFreeString(language);
        if (FAILED(hr) || !rows) return kMissingMetric;
        float result = kMissingMetric;
        for (unsigned i=0; i<1024 && GetTickCount64()<end; ++i) {
            ComPtr<IWbemClassObject> row;
            ULONG count{};
            hr = rows->Next(100,1,&row,&count);
            if (FAILED(hr)) return kMissingMetric;
            if (!count && hr == WBEM_S_FALSE) return result;
            if (!count && hr == WBEM_S_TIMEDOUT) continue;
            if (count != 1 || !row) return kMissingMetric;
            Property label(row.Get(),source == Source::Acpi ? L"InstanceName" : L"Name");
            if (!cpuLabel(label.text())) continue;
            const auto field = source == Source::Acpi ? L"CurrentTemperature" :
                source == Source::Sensor ? L"CurrentReading" : L"HighPrecisionTemperature";
            float raw = Property(row.Get(),field).number();
            float kelvin = source == Source::ThermalCounter
                ? Property(row.Get(),L"Temperature").number() : kMissingMetric;
            float c = celsius(source,raw,kelvin);
            if (plausible(c) && !(result >= c)) result = c;
        }
        return kMissingMetric; // Never promote partial results to a full sample.
    }
    float read() {
        if (GetTickCount64() < retry) return kMissingMetric;
        auto r = query();
        if (!plausible(r)) {
            service.Reset();
            retry = GetTickCount64()+60000;
        }
        return r;
    }
};

class Reader {
    std::mutex gate;
    std::condition_variable signal;
    std::thread worker;
    bool stop = false, enabled = false;
    unsigned generation = 0;
    int interval = 1000;
    ULONGLONG sampled = 0;
    float current = kMissingMetric;

    void run() {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
        const bool cancelable = com && SUCCEEDED(CoEnableCallCancellation(nullptr));
        {
            Provider providers[] = {
                {Source::Sensor,L"ROOT\\CIMV2",L"SELECT Name, CurrentReading FROM CIM_TemperatureSensor"},
                {Source::ThermalCounter,L"ROOT\\CIMV2",L"SELECT Name, HighPrecisionTemperature, Temperature "
                    L"FROM Win32_PerfFormattedData_Counters_ThermalZoneInformation"},
                {Source::Acpi,L"ROOT\\WMI",L"SELECT InstanceName, CurrentTemperature FROM MSAcpi_ThermalZoneTemperature"}
            };
            std::unique_lock<std::mutex> lock(gate);
            while (!stop) {
                signal.wait(lock,[&] { return enabled || stop; });
                if (stop) break;
                const auto token = generation;
                const auto due = std::chrono::steady_clock::now() + std::chrono::milliseconds(interval);
                float c = kMissingMetric;
                if (cancelable) {
                    for (auto& provider : providers) {
                        lock.unlock();
                        c = provider.read();
                        lock.lock();
                        if (plausible(c) || token != generation || stop) break;
                    }
                }
                if (token != generation || stop) continue;
                current = c;
                sampled = GetTickCount64();
                signal.wait_until(lock,due,[&] { return token != generation || stop; });
            }
        }
        if (cancelable) CoDisableCallCancellation(nullptr);
        if (com) CoUninitialize();
    }
public:
    ~Reader() {
        if (!worker.joinable()) return;
        {
            std::lock_guard<std::mutex> lock(gate);
            stop = true;
        }
        signal.notify_one();
        worker.join();
    }
    // Called only by the sampler. Discard in-flight results across visibility changes.
    float sample(bool requested,int ms) {
        if (!requested && !worker.joinable()) return kMissingMetric;
        const int period = std::clamp(ms,1000,30000);
        std::lock_guard<std::mutex> lock(gate);
        if (requested && !worker.joinable()) {
            try { worker = std::thread(&Reader::run,this); }
            catch (...) { return kMissingMetric; }
        }
        if (requested != enabled || period != interval) {
            enabled = requested;
            interval = period;
            ++generation;
            current = kMissingMetric;
            signal.notify_one();
        }
        return enabled && GetTickCount64()-sampled <= static_cast<ULONGLONG>(period+1000)
            ? current : kMissingMetric;
    }
};
} // namespace CpuTemperature

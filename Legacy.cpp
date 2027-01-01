// Legacy text files are unsigned. Neither startup nor RunOnce automatically
// changes processes, services or power plans.
#include "Legacy.h"
#include <powrprof.h>
#include <winsvc.h>
#include <atomic>
#include <algorithm>
#include <thread>
#include <mutex>
#include <sstream>
#include <vector>
#pragma comment(lib, "powrprof.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")

namespace Legacy {
namespace {
struct State {
    std::mutex lock;
    std::wstring status;
    std::atomic<bool> pending{false}, running{false}, stop{false};
    std::thread worker;
    ~State() { stop = true; if (worker.joinable()) worker.join(); }
} state;

void setStatus(const std::wstring& text, bool pending = true) {
    std::lock_guard<std::mutex> guard(state.lock);
    state.status = text;
    state.pending = pending;
}

struct File {
    std::wstring path, backup;
    std::string bytes;
};
struct Data {
    std::vector<File> files;
    std::vector<const wchar_t*> services;
    GUID previous{};
    bool hasPlan{}, hasState{};
};

bool readFile(const std::wstring& path, std::string& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    bool ok = GetFileInformationByHandle(h, &info) && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        info.nNumberOfLinks == 1 && !info.nFileSizeHigh && info.nFileSizeLow <= 1024 * 1024;
    if (ok) {
        bytes.resize(info.nFileSizeLow);
        DWORD read{};
        ok = ReadFile(h, bytes.data(), info.nFileSizeLow, &read, nullptr) && read == bytes.size();
    }
    return CloseHandle(h) && ok;
}

// Pass only these fixed service names to the service manager.
// Never pass strings read directly from legacy files.
bool parse(const std::string& bytes, Data& data) {
    static const wchar_t* const allowed[] = {
        L"WSearch", L"SysMain", L"DiagTrack", L"WerSvc", L"Fax", L"WMPNetworkSvc",
        L"MapsBroker", L"lfsvc", L"Spooler", L"wuauserv", L"BITS", L"DoSvc", L"UsoSvc", L"WaaSMedicSvc"
    };
    if (data.hasState || bytes.empty() || bytes.size() > 4096 || bytes.back() != '\n') return false;
    data.hasState = true;
    std::istringstream input(bytes);
    std::string line;
    unsigned row{};
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        for (auto c : line) if (c < 32 || c > 126) return false;
        std::wstring text(line.begin(), line.end());
        if (++row == 1) {
            if (text != L"ACTIVE=1") return false;
        } else if (row == 2) {
            if (text.rfind(L"PREVSCHEME=", 0)) return false;
            if (text.size() > 11) {
                auto guid = text.substr(11);
                if (guid.size() != 38 || guid.front() != L'{' || guid.back() != L'}' ||
                    FAILED(CLSIDFromString(guid.c_str(), &data.previous))) return false;
                data.hasPlan = true;
            }
        } else {
            if (text.rfind(L"SERVICE=", 0)) return false;
            auto svc = std::find_if(std::begin(allowed), std::end(allowed),
                [&](const wchar_t* candidate) { return text.substr(8) == candidate; });
            if (svc == std::end(allowed) ||
                std::find(data.services.begin(), data.services.end(), *svc) != data.services.end()) return false;
            data.services.push_back(*svc);
        }
    }
    return row >= 2;
}

bool directory(const std::wstring& dir) {
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    auto attributes = GetFileAttributesW(dir.c_str());
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool inspectFiles(Data& data) {
    wchar_t local[2048]{}, module[2048]{};
    DWORD a = GetEnvironmentVariableW(L"LOCALAPPDATA", local, _countof(local));
    DWORD b = GetModuleFileNameW(nullptr, module, _countof(module));
    if (a < 3 || a >= _countof(local) || !b || b >= _countof(module)) return false;
    auto last = wcsrchr(module, L'\\');
    if (!last) return false;
    *last = 0;
    const auto root = std::wstring(local) + L"\\MonitoringWidget";
    const auto archive = root + L"\\Legacy";
    const auto suffix = L"\\Leistungsmonitoring-Windows\\";
    std::vector<std::wstring> sources{
        std::wstring(local) + suffix + L"gameboost.state",
        std::wstring(local) + suffix + L"gameboost.process.state",
        std::wstring(module) + L"\\gamingmode.marker"
    };
    if (_wcsicmp(module, local)) {
        sources.push_back(std::wstring(module) + suffix + L"gameboost.state");
        sources.push_back(std::wstring(module) + suffix + L"gameboost.process.state");
    }
    bool ok = true;
    for (size_t i = 0; i < sources.size(); ++i) {
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        const auto& path = sources[i];
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attrs)) {
            auto error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) ok = false;
            continue;
        }
        // Keep a separate backup per source and file version. Never overwrite one.
        const auto backup = archive + L"\\" + std::to_wstring(i) + L"-" +
            std::to_wstring(attrs.ftLastWriteTime.dwHighDateTime) + L"-" +
            std::to_wstring(attrs.ftLastWriteTime.dwLowDateTime) + L".bak";
        std::string bytes, saved;
        if (!directory(root) || !directory(archive) || !readFile(path, bytes) ||
            (!CopyFileW(path.c_str(), backup.c_str(), TRUE) && GetLastError() != ERROR_FILE_EXISTS) ||
            !readFile(backup, saved) || bytes != saved) { ok = false; continue; }
        data.files.push_back({path, backup, bytes});
        if ((i == 0 || i == 3) && !parse(bytes, data)) ok = false;
    }
    return ok;
}

// Legacy files record only the previous plan.
// Preserve unrelated plans and unrecognized copies.
bool knownPlan(const GUID& current, const GUID& previous) {
    constexpr GUID ultimate{0xe9a42b02,0xd5df,0x448d,{0xaa,0x00,0x03,0xf1,0x47,0x49,0xeb,0x61}};
    constexpr GUID high{0x8c5e7fda,0xe8bf,0x4a96,{0x9a,0x85,0xa6,0xe2,0x3a,0x8c,0x63,0x5c}};
    return current == previous || current == ultimate || current == high;
}
bool activePlan(GUID& result) {
    GUID* active{};
    if (PowerGetActiveScheme(nullptr, &active) != ERROR_SUCCESS || !active) return false;
    result = *active;
    LocalFree(active);
    return true;
}
bool canRestore(const GUID& plan, GUID& current) {
    for (ULONG i = 0; i < 1024; ++i) {
        GUID existing{};
        DWORD size = sizeof existing;
        if (PowerEnumerate(nullptr, nullptr, nullptr, ACCESS_SCHEME, i,
            reinterpret_cast<UCHAR*>(&existing), &size) != ERROR_SUCCESS) return false;
        if (size == sizeof existing && existing == plan)
            return activePlan(current) && knownPlan(current, plan);
    }
    return false;
}

struct ServiceHandle {
    SC_HANDLE h;
    ~ServiceHandle() { if (h) CloseServiceHandle(h); }
};

// Timeout in milliseconds. Confirm that the service actually reaches RUNNING.
template<class Query, class Clock, class Pause>
bool waitRunning(Query query, Clock now, Pause pause) {
    const auto end = now() + 15000;
    while (!state.stop && now() < end) {
        auto status = query();
        if (status == SERVICE_RUNNING) return true;
        if (status != SERVICE_START_PENDING) return false;
        pause();
    }
    return false;
}

bool resumeService(const wchar_t* approved) {
    ServiceHandle scm{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)};
    if (!scm.h) return false;
    ServiceHandle service{OpenServiceW(scm.h, approved, SERVICE_QUERY_STATUS)};
    if (!service.h) return false;
    auto query = [&]() -> DWORD {
        SERVICE_STATUS_PROCESS status{};
        DWORD size{};
        if (!QueryServiceStatusEx(service.h, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&status),
            sizeof status, &size) || !(status.dwServiceType & SERVICE_WIN32)) return 0;
        return status.dwCurrentState;
    };
    auto initial = query();
    if (initial == SERVICE_RUNNING) return true;
    if (initial == SERVICE_STOPPED && !state.stop) {
        ServiceHandle start{OpenServiceW(scm.h, approved, SERVICE_START)};
        if (!start.h || (!StartServiceW(start.h, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING))
            return false;
    }
    return waitRunning(query, GetTickCount64, [] { Sleep(200); });
}

bool unchanged(const File& file) {
    std::string current, saved;
    return readFile(file.path, current) && readFile(file.backup, saved) &&
        current == file.bytes && saved == file.bytes;
}

void restore(const Data& data, GUID expected) {
    for (const auto& file : data.files)
        if (!unchanged(file)) return setStatus(L"Legacy files changed · recovery pending");
    for (auto it = data.services.rbegin(); it != data.services.rend(); ++it) {
        if (state.stop || !resumeService(*it))
            return setStatus(std::wstring(L"Service recovery pending · check permissions, service status and timeout · ") + *it);
    }
    if (data.hasPlan) {
        GUID active{};
        if (state.stop || !canRestore(data.previous, active) || active != expected ||
            (active != data.previous && PowerSetActiveScheme(nullptr, &data.previous) != ERROR_SUCCESS) ||
            !activePlan(active) || active != data.previous) return setStatus(L"Previous power plan not restored · check the selected plan");
    }
    for (const auto& file : data.files) {
        GUID id{};
        wchar_t key[64]{};
        if (state.stop || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, key, _countof(key)) ||
            !unchanged(file) || !MoveFileExW(file.path.c_str(), (file.path + L".archiv-" + key).c_str(),
                MOVEFILE_WRITE_THROUGH)) return setStatus(L"Legacy files still need to be archived");
    }
    setStatus(L"Legacy files archived · old process settings were not applied", false);
}
} // namespace

std::wstring Status() {
    std::lock_guard<std::mutex> guard(state.lock);
    return state.status;
}
bool Pending() { return state.pending || state.running; }

std::wstring Inspect() {
    if (state.running) return Status();
    Data data;
    if (!inspectFiles(data)) setStatus(L"Legacy data is unclear or the backup failed. No automatic changes were made.");
    else if (!data.files.empty()) setStatus(L"Legacy files backed up · old process IDs ignored. Review the previous session.");
    else setStatus(L"", false);
    return Status();
}

void Review(HWND parent) {
    if (state.running) return;
    if (state.worker.joinable()) state.worker.join();
    Data data;
    GUID expected{};
    if (!inspectFiles(data) || (data.hasPlan && !canRestore(data.previous, expected))) {
        setStatus(L"Recovery pending. Check the legacy files and the current power plan before continuing.");
        MessageBoxW(parent, Status().c_str(), L"Previous session", MB_ICONWARNING);
        return;
    }
    if (data.files.empty()) { setStatus(L"", false); return; }
    std::wstring text = L"Do these files belong to your previous gaming session?\n\n"
        L"The files have been backed up. No changes will be made using old process IDs.";
    if (!data.services.empty()) {
        text += L"\n\nRestart these services if needed. The previous session marked them as stopped.";
        for (auto svc : data.services) text += std::wstring(L"\n") + svc;
    }
    if (data.hasPlan) {
        wchar_t old[64]{}, current[64]{};
        if (!StringFromGUID2(expected, current, _countof(current)) ||
            !StringFromGUID2(data.previous, old, _countof(old)))
            return setStatus(L"Could not identify the power plan. No changes made.");
        text += std::wstring(L"\n\nCurrent power plan · ") + current + L"\nRestore previous plan · " + old;
    }
    text += L"\n\nContinue only if you recognize this session. Restore the settings and archive the files now?";
    if (MessageBoxW(parent, text.c_str(), L"Review previous session", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
        return;
    state.running = true;
    setStatus(L"Checking the previous session…");
    try {
        state.worker = std::thread([data = std::move(data), expected] {
            try { restore(data, expected); }
            catch (...) { setStatus(L"Could not restore the previous session"); }
            state.running = false;
        });
        // The legacy RunOnce entry has no message loop. Wait for the selected
        // operation to finish before releasing the widget lock.
        if (!parent) {
            state.worker.join();
            MessageBoxW(nullptr, Status().c_str(), L"Previous session", Pending() ? MB_ICONWARNING : MB_ICONINFORMATION);
        }
    } catch (...) {
        setStatus(L"Could not start recovery for the previous session");
        state.running = false;
    }
}

void Shutdown() {
    state.stop = true;
    if (state.worker.joinable()) state.worker.join();
}
} // namespace Legacy

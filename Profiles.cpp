#include "Metrics.h"
#include "Profiles.h"
#include <bcrypt.h>
#include <powrprof.h>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "powrprof.lib")

namespace Profiles {
namespace {
using Text = std::wstring;

// Existing per-game records are named by the SHA-256 of the UTF-16 path.
Text keyOf(const Text& path) {
    if (path.empty() || path.size() > 32767) return {};
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    BYTE hash[32]{};
    auto status = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(path.c_str())),
        static_cast<ULONG>(path.size()*sizeof(wchar_t)), hash, sizeof hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (status < 0) return {};
    constexpr wchar_t hex[] = L"0123456789abcdef";
    Text key;
    for (BYTE b : hash) { key += hex[b>>4]; key += hex[b&15]; }
    return key;
}

// A previous pair of reported regressions can only veto an increase.
// Never convert a legacy record into permission or create a new record.
bool priorRegression(const Text& path) {
    wchar_t root[2048]{};
    const auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", root, _countof(root));
    const auto key = keyOf(path);
    if (n < 3 || n >= _countof(root) || root[1] != L':' || root[2] != L'\\' || key.empty()) return true;
    const auto base = Text(root) + L"\\MonitoringWidget\\Profiles\\" + key;
    for (auto suffix : {L".comparison.ini", L".evidence.ini"}) {
        const auto file = base + suffix;
        WIN32_FILE_ATTRIBUTE_DATA attrs{};
        if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &attrs)) {
            const auto error = GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) continue;
            return true;
        }
        if (attrs.nFileSizeHigh || attrs.nFileSizeLow > 65536 ||
            (attrs.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) return true;
        auto get = [&](const wchar_t* name) {
            wchar_t value[128]{};
            GetPrivateProfileStringW(L"Profil", name, L"", value, _countof(value), file.c_str());
            return Text(value);
        };
        if (get(L"Adverse") == L"2" && !_wcsicmp(get(L"GameId").c_str(), key.c_str()))
            return true;
    }
    return false;
}

// Runtime state is confined to the widget thread. A PID correlates samples
// only. The session guard holds the actual process handle.
struct Conditions {
    DWORD pid{};
    ULONGLONG gpu{};
    GUID plan{};
    DWORD width{}, height{}, hz{};
};
Conditions active;

bool readConditions(const MetricsSnapshot& sample, Conditions& out) {
    SYSTEM_POWER_STATUS power{};
    if (!sample.gamePid || !sample.adapterLuid || !GetSystemPowerStatus(&power) || power.ACLineStatus != 1)
        return false;
    GUID* plan{};
    if (PowerGetActiveScheme(nullptr, &plan) != ERROR_SUCCESS || !plan) return false;
    const GUID scheme = *plan;
    LocalFree(plan);
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    if (scheme == GUID{} || !EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) ||
        !mode.dmPelsWidth || !mode.dmPelsHeight || mode.dmDisplayFrequency <= 1) return false;
    out = {sample.gamePid, sample.adapterLuid, scheme, mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency};
    return true;
}
}

bool BeginAdaptive(const std::wstring& selected, const MetricsSnapshot& sample) {
    active = {};
    if (selected.empty() || !sample.gameAdapterConfirmed) return false;
    try {
        return !priorRegression(selected) && readConditions(sample, active);
    } catch (...) { return false; }
}

bool StillApplicable(const MetricsSnapshot& sample) {
    Conditions now;
    if (active.pid && readConditions(sample, now) && now.pid == active.pid && now.gpu == active.gpu &&
        now.plan == active.plan && now.width == active.width && now.height == active.height && now.hz == active.hz)
        return true;
    active = {};
    return false;
}
}

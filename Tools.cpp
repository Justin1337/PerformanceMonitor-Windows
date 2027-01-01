#include "Tools.h"
#include <shlobj.h>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

// ============================================================================
// Helpers
// ============================================================================
int ClampInt(int v, int lo, int hi) { return (v < lo) ? lo : (v > hi) ? hi : v; }
int MaxInt(int a, int b) { return (a > b) ? a : b; }
BYTE AlphaFromPct(int pct) { return (BYTE)ClampInt((pct * 255) / 100, 0, 255); }

std::wstring GetExePath()
{
    std::wstring buf(32768,0);
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), DWORD(buf.size()));
    if (!n || n >= buf.size()) return {};
    buf.resize(n);
    return buf;
}

// ============================================================================
// Blur
// ============================================================================
void EnableBlurBehind(HWND hwnd, bool enable)
{
    DWM_BLURBEHIND bb{};
    bb.dwFlags = DWM_BB_ENABLE;
    bb.fEnable = enable ? TRUE : FALSE;
    (void)DwmEnableBlurBehindWindow(hwnd, &bb);
}

// ============================================================================
// Dialogs
// ============================================================================
bool PickColorDialog(HWND owner, COLORREF& ioColor)
{
    static COLORREF custom[16]{};
    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = owner;
    cc.rgbResult = ioColor;
    cc.lpCustColors = custom;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) { ioColor = cc.rgbResult; return true; }
    return false;
}

bool PickFontDialog(HWND owner, LOGFONTW& ioLf)
{
    CHOOSEFONTW cf{};
    cf.lStructSize = sizeof(cf);
    cf.hwndOwner = owner;
    cf.lpLogFont = &ioLf;
    cf.Flags = CF_INITTOLOGFONTSTRUCT | CF_SCREENFONTS | CF_EFFECTS;
    return ChooseFontW(&cf) == TRUE;
}

// ============================================================================
// Launch at sign-in
// ============================================================================
static const wchar_t* kRunKeyPath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValueName = L"MonitoringWidget";


// Match the entire command without arguments. Preserve unrelated entries,
// including executables with the same filename in another directory.
bool IsOwnRunCommand(const std::wstring& cmd)
{
    const auto path = GetExePath();
    return !path.empty() && (!_wcsicmp(cmd.c_str(), (L"\"" + path + L"\"").c_str()) ||
        (path.find(L' ') == std::wstring::npos && !_wcsicmp(cmd.c_str(), path.c_str())));
}

enum class RunEntry { Absent, Own, Other };
static RunEntry InspectRun()
{
    // Longer Run entries cannot match this executable.
    wchar_t cmd[1024]{};
    DWORD cb = sizeof(cmd);
    LONG rc = RegGetValueW(HKEY_CURRENT_USER, kRunKeyPath, kRunValueName,
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, cmd, &cb);
    if (rc == ERROR_FILE_NOT_FOUND) return RunEntry::Absent;
    if (rc != ERROR_SUCCESS || cb != (wcslen(cmd)+1)*sizeof(wchar_t)) return RunEntry::Other;
    return IsOwnRunCommand(cmd) ? RunEntry::Own : RunEntry::Other;
}

bool IsAutostartEnabled() { return InspectRun() == RunEntry::Own; }

bool StartupLinkMatches() {
    wchar_t folder[MAX_PATH]{};
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_STARTUP,nullptr,SHGFP_TYPE_CURRENT,folder))) return false;
    const auto path=std::wstring(folder)+L"\\Monitoring.exe.lnk";
    if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES) return false;
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    IShellLinkW* link{}; bool matches=false;
    if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))) {
        IPersistFile* file{};
        if(SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
            wchar_t target[MAX_PATH]{},args[512]{};
            matches=SUCCEEDED(file->Load(path.c_str(),STGM_READ)) &&
                SUCCEEDED(link->GetPath(target,MAX_PATH,nullptr,SLGP_RAWPATH)) &&
                SUCCEEDED(link->GetArguments(args,512)) && !*args && !_wcsicmp(target,GetExePath().c_str());
            file->Release();
        }
        link->Release();
    }
    if(SUCCEEDED(init)) CoUninitialize();
    return matches;
}
bool SetAutostartEnabled(bool enable)
{
    // Complete this local registry operation before returning to the menu.
    const std::wstring cmd = L"\"" + GetExePath() + L"\"";
    const auto state = InspectRun();
    if (state == RunEntry::Other || cmd.size() <= 2 || cmd.size() >= 260) return false;
    if ((state == RunEntry::Own) == enable) return true;
    const LONG rc = enable ? RegSetKeyValueW(HKEY_CURRENT_USER, kRunKeyPath,
        kRunValueName, REG_SZ, cmd.c_str(), DWORD((cmd.size()+1)*sizeof(wchar_t)))
        : RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKeyPath, kRunValueName);
    return rc == ERROR_SUCCESS && InspectRun() == (enable ? RunEntry::Own : RunEntry::Absent);
}

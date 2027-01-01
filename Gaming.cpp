#include "Gaming.h"
#include "Config.h"
#include "SteamDetect.h"
#include "GamePicker.h"
#include "SystemProfile.h"
#include "Session.h"
#include "Update.h"
#include "Legacy.h"
#include "Profiles.h"
#include "Diagnosis.h"
#include <filesystem>
#include <memory>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <future>

namespace Gaming {
namespace {
namespace fs = std::filesystem;
using std::wstring;
using Process = std::unique_ptr<void,decltype(&CloseHandle)>;
Process game(nullptr,CloseHandle);
HWND owner{};
HWINEVENTHOOK hook{};
wstring selected, info, lastLoad;
bool enabled{}, suspended{}, ambiguous{}, started{}, ending{};
ULONGLONG since{}, lost{}, nextCheck{}, nextIdentityCheck{}, observedAt{}, unsuitableSince{};
SystemProfile machine;
Diagnosis::Window recent;
MetricsSnapshot observed;

Process open(DWORD pid)
{
    return Process(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid),CloseHandle);
}
bool alive(const Process& p) { return p && WaitForSingleObject(p.get(),0) == WAIT_TIMEOUT; }
DWORD foreground()
{
    DWORD pid{};
    GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    return pid;
}
bool protectedImage(wstring path)
{
    std::transform(path.begin(),path.end(),path.begin(),[](wchar_t c){ return wchar_t(towlower(c)); });
    const auto name = fs::path(path).filename().wstring();
    if (path.find(L"\\windows\\") != wstring::npos || name.size() < 5 ||
        name.substr(name.size()-4) != L".exe") return true;
    for (auto part : {L"launcher",L"helper",L"updater",L"crash",L"chrome",L"firefox",
        L"msedge",L"brave",L"opera.exe",L"browser",L"vlc.exe",L"monitoring.exe",
        L"steam.exe",L"anticheat",L"battleye",L"discord",L"teams.exe",L"webview"})
        if (name.find(part) != wstring::npos) return true;
    return false;
}
bool matches(const wstring& path, const wstring& expected)
{
    return !expected.empty() && !path.empty() && !_wcsicmp(path.c_str(),expected.c_str());
}
void CALLBACK foregroundEvent(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD)
{
    // Defer process inspection to the UI thread.
    PostMessageW(owner,WM_APP+66,0,0);
}

void resetSamples()
{
    since=lost=observedAt=unsuitableSince=0;
    observed={};
    lastLoad.clear();
    recent.reset();
}

fs::path gameIni() { return fs::path(GetAppDataIniPath()).parent_path()/L"games.ini"; }

using Paths = std::vector<wstring>;
GamePicker::Preferences choices;
Paths targets;
bool choosing{};
std::future<Paths> scanning;
ULONGLONG nextScan{};
DWORD scannedPid{};

bool containsPath(const Paths& list,const wstring& path)
{
    return std::any_of(list.begin(),list.end(),[&](const auto& entry){ return matches(entry,path); });
}

bool localGame(const wstring& path)
{
    return path.size()>3 && path.size()<=2000 && path[1]==L':' && path[2]==L'\\' &&
        path.find_first_of(L"\r\n\"")==wstring::npos && !protectedImage(path);
}

// Only full paths can enter the foreground matcher. An exclusion applies to
// the whole installation, even if a launcher starts suggesting a different EXE.
Paths resolveGames(const GamePicker::Preferences& prefs)
{
    Paths result;
    auto add=[&](const wstring& file) {
        if (!localGame(file) || !GamePicker::Detail::usable(file)) return;
        std::error_code ec;
        auto path=fs::canonical(file,ec).wstring();
        if (ec || !GamePicker::Detail::usable(path) || containsPath(result,path)) return;
        if (prefs.all && (containsPath(prefs.excluded,file) || containsPath(prefs.excluded,path))) return;
        result.push_back(std::move(path));
    };
    for (const auto& file:prefs.included) add(file);
    if (!prefs.all) return result;
    for (const auto& entry:DetectInstalledGames()) {
        auto belongs=[&](const wstring& path) {
            return GamePicker::Detail::inside(path,entry.installDir) || containsPath(entry.candidates,path);
        };
        if (std::any_of(prefs.excluded.begin(),prefs.excluded.end(),belongs)) {
            result.erase(std::remove_if(result.begin(),result.end(),belongs),result.end());
        } else if (std::none_of(prefs.included.begin(),prefs.included.end(),belongs)) {
            add(entry.exePath);
        }
    }
    return result;
}

void useTargets(Paths next)
{
    targets=std::move(next);
    if (!containsPath(targets,selected)) selected=targets.empty()?wstring{}:targets.front();
}

wstring stored(const wchar_t* section,const wstring& key)
{
    wchar_t file[2048]{};
    auto size=GetPrivateProfileStringW(section,key.c_str(),L"",file,_countof(file),gameIni().c_str());
    return size<_countof(file)-1 ? file : L"";
}
bool savedAutomatic(const wstring& path)
{
    return matches(path,stored(L"Spiel",L"AutomatikEXE"));
}

constexpr size_t maxEntries=4096;
void loadGames()
{
    selected=stored(L"Spiel",L"EXE");
    if (!localGame(selected)) selected.clear();
    const auto mode=stored(L"Library",L"Mode");
    if (mode.empty()) {
        // Keep the Auto state only for the previously selected executable.
        if (!selected.empty()) choices.included.push_back(selected);
        enabled=savedAutomatic(selected);
    } else {
        GamePicker::Preferences prefs;
        auto load=[&](const wchar_t* countKey,const wchar_t* prefix,Paths& list) {
            const auto digits=stored(L"Library",countKey);
            if (digits.empty() || digits.size()>4) return false;
            UINT n=0;
            for (auto c:digits) {
                if (c<L'0' || c>L'9') return false;
                n=10*n+UINT(c-L'0');
            }
            if (n>maxEntries) return false;
            for (UINT i=0;i<n;++i) {
                auto path=stored(L"Library",prefix+std::to_wstring(i));
                if (!localGame(path)) return false;
                list.push_back(std::move(path));
            }
            return true;
        };
        if ((mode!=L"Selected" && mode!=L"All") ||
            !load(L"IncludedCount",L"Include",prefs.included) ||
            !load(L"ExcludedCount",L"Exclude",prefs.excluded)) {
            selected.clear();
            info=L"Auto is off · review the saved games";
            return;
        }
        prefs.all=mode==L"All";
        choices=std::move(prefs);
        enabled=stored(L"Library",L"Enabled")==L"1";
    }
    try { useTargets(resolveGames(choices)); }
    catch (...) { selected.clear(); enabled=false; }
    if (selected.empty() && !choices.all) enabled=false;
}

// Write the mode, exceptions and opt-in as one UTF-16 profile. A partial
// exclusion list must never become an active all-games configuration.
bool saveGames()
{
    if (choices.included.size()>maxEntries || choices.excluded.size()>maxEntries) return false;
    wstring data=L"\xFEFF[Spiel]\r\nAppId=0\r\nEXE="+selected+L"\r\nAutomatikEXE="+
        (enabled?selected:L"")+L"\r\n[Library]\r\nMode="+(choices.all?L"All":L"Selected")+
        L"\r\nEnabled="+(enabled?L"1":L"0")+L"\r\n";
    auto append=[&](const wchar_t* countKey,const wchar_t* prefix,const Paths& list) {
        data+=wstring(countKey)+L"="+std::to_wstring(list.size())+L"\r\n";
        for (size_t i=0;i<list.size();++i) {
            if (!localGame(list[i])) return false;
            data+=prefix+std::to_wstring(i)+L"="+list[i]+L"\r\n";
        }
        return true;
    };
    if (!append(L"IncludedCount",L"Include",choices.included) ||
        !append(L"ExcludedCount",L"Exclude",choices.excluded)) return false;
    auto file=gameIni();
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(file.parent_path().c_str(),L"pmg",0,temp)) return false;
    std::ofstream out(fs::path(temp),std::ios::binary|std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()*sizeof(wchar_t)));
    out.close();
    if (!out || !MoveFileExW(temp,file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp);
        return false;
    }
    WritePrivateProfileStringW(nullptr,nullptr,nullptr,file.c_str());
    return true;
}

bool choose(HWND hwnd,bool turnOn=false)
{
    if (choosing || Running()) return false;
    auto next=choices;
    choosing=true;
    const bool accepted=GamePicker::pick(hwnd,selected,turnOn,next);
    choosing=false;
    if (!accepted || ending || Running()) return false;
    Paths resolved;
    try { resolved=resolveGames(next); }
    catch (...) { info=L"Could not read the installed games"; return false; }
    if (resolved.empty()) {
        MessageBoxW(hwnd,L"Choose a local game executable.",L"No eligible games",MB_ICONWARNING);
        return false;
    }
    if (scanning.valid()) scanning.wait();
    scanning={};
    scannedPid=0;
    choices=std::move(next);
    useTargets(std::move(resolved));
    if (targets.empty()) enabled=false;
    game.reset();
    resetSamples();
    suspended=ambiguous=false;
    info=enabled ? L"Auto is on · waiting for a game" : L"Auto is off";
    if (!turnOn && !saveGames())
        MessageBoxW(hwnd,L"Your choices apply to this session only.",L"Could not save games",MB_ICONWARNING);
    return true;
}

// A newly installed game can appear while the widget is already running.
// Keep launcher scans off the sampling thread and out of active sessions.
void refreshFor(DWORD pid,const wstring& path)
{
    if (!choices.all || !enabled || choosing || Running() || scanning.valid() ||
        pid==scannedPid || !localGame(path) || GetTickCount64()<nextScan) return;
    nextScan=GetTickCount64()+60000;
    scannedPid=pid;
    try {
        scanning=std::async(std::launch::async,[prefs=choices]{return resolveGames(prefs);});
    } catch (...) { info=L"Open Manage games to refresh the list"; }
}

BOOL CALLBACK findOther(HWND hwnd, LPARAM value)
{
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd,GW_OWNER)) return TRUE;
    DWORD id{};
    GetWindowThreadProcessId(hwnd,&id);
    if (!id || id==Pid() || id==GetCurrentProcessId()) return TRUE;
    auto h=open(id);
    wstring path;
    if (!Session::Identify(h.get(),path) || !matches(path,selected)) return TRUE;
    *reinterpret_cast<bool*>(value)=true;
    return FALSE;
}
bool multiple()
{
    bool other{};
    return !EnumWindows(findOther,reinterpret_cast<LPARAM>(&other)) || other;
}

UINT popup(HWND hwnd, HMENU menu)
{
    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    const auto id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,hwnd,nullptr);
    DestroyMenu(menu);
    return id;
}
} // namespace

bool Init(HWND hwnd)
{
    owner=hwnd;
    machine=ReadSystemProfile();
    loadGames();
    if (enabled) info=L"Auto is on · waiting for a game";
    hook=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,
        foregroundEvent,0,0,WINEVENT_OUTOFCONTEXT);
    Focus();
    return true;
}

DWORD Pid() { return game ? GetProcessId(game.get()) : 0; }
bool AutoEnabled() { return enabled; }
bool Running() { return started || Session::Busy(); }
bool Blocked() { return Running() || alive(game) || Session::Pending() || Legacy::Pending(); }

const wchar_t* Label()
{
    if (Session::Pending() || Legacy::Pending()) return L"Recovery pending";
    if (Session::Active()) return L"Auto · Active";
    if (Session::Busy()) return started ? L"Auto · Starting" : L"Restoring priority";
    if (!enabled) return L"Gaming · Off";
    if (!game) return L"Gaming · On";
    if (suspended || ambiguous) return L"Auto · Paused";
    return recent.ready()?L"Auto · Ready":L"Auto · Checking";
}

void Stop()
{
    Session::Stop();
    started=false;
    suspended=true;
    resetSamples();
    info=L"Auto paused";
}

// A focus or load transition always requires fresh foreground measurements.
void pauseAutomatic(const wchar_t* reason)
{
    Stop();
    suspended=false;
    info=reason;
}

void Toggle(HWND hwnd)
{
    if (ending || choosing) return;
    if (enabled) {
        enabled=false;
        Stop();
        info=L"Auto is off";
        if (!saveGames())
            MessageBoxW(hwnd,L"Auto is off for this session. The change could not be saved.",
                L"Gaming",MB_ICONWARNING);
        return;
    }
    if (Session::Pending() || Legacy::Pending() || Update::Busy() || Running()) return;
    try {
        useTargets(resolveGames(choices));
        wstring bound;
        if (game && (!Session::Identify(game.get(),bound) || !matches(bound,selected))) game.reset();
    } catch (...) { info=L"Could not read the installed games"; return; }
    if (targets.empty() && !choose(hwnd,true)) return;
    if (ending || Running() || Session::Pending() || Legacy::Pending() || Update::Busy() ||
        !containsPath(targets,selected)) return;
    resetSamples();
    enabled=true;
    suspended=false;
    info=L"Auto is on · waiting for a game";
    if (!saveGames() || !savedAutomatic(selected))
        info=L"Auto is on for this session only · could not save the setting";
    Focus();
}

void Shutdown()
{
    ending=true;
    if (hook) UnhookWinEvent(hook);
    Stop();
    game.reset();
    if (scanning.valid()) scanning.wait();
}

void Focus()
{
    if (ending || choosing || (targets.empty() && !(enabled && choices.all))) return;
    const DWORD id=foreground();
    if (game && !alive(game)) {
        game.reset();
        Stop();
        ambiguous=false;
        info=L"Game exited";
    }
    if (id && id!=GetCurrentProcessId() && id!=Pid()) {
        auto check=open(id);
        wstring path;
        if (Session::Identify(check.get(),path)) {
            const bool allowed=containsPath(targets,path);
            if (!allowed) refreshFor(id,path);
            if (allowed && started) {
                // The old guard must restore priority before another PID is bound.
                pauseAutomatic(L"Switching games · restoring priority");
                nextCheck=0;
            }
            if (allowed && !Running() && !Session::Pending()) {
                selected=path;
                game=std::move(check);
                resetSamples();
                suspended=ambiguous=multiple();
                info=ambiguous ? L"Multiple instances · Auto paused" :
                    enabled ? L"Auto is on · checking CPU load" : L"Game detected · Auto is off";
                Update::Tick(owner,true);
            } else if (allowed && Session::Busy()) nextCheck=0;
        }
    }
    if (!game) return;
    if (lost && GetTickCount64()-lost>=3000) {
        pauseAutomatic(L"Game lost focus · waiting for new samples");
        return;
    }
    if (id==Pid()) {
        lost=0;
        if (ambiguous && !multiple()) {
            ambiguous=suspended=false;
            resetSamples();
            info=L"Single game instance detected";
        }
    } else if (started) {
        if (!lost) lost=GetTickCount64();
    } else if (observedAt && lastLoad.empty()) {
        // Opening the widget menu takes focus. Keep the last reading for
        // display only. It must not count towards a later priority change.
        lastLoad=recent.summary();
        recent.reset();
    }
}

void Tick(HWND,const MetricsSnapshot& s,bool fresh)
{
    const auto now=GetTickCount64();
    if (ending || choosing) return;
    if (!Running() && scanning.valid() && scanning.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto result=scanning.get();
            if (enabled && choices.all && (!alive(game) || containsPath(result,selected))) {
                useTargets(std::move(result));
                nextCheck=0;
            }
        } catch (...) { info=L"Open Manage games to refresh the list"; }
    }
    if (now>=nextCheck || (game && (!alive(game) || started))) {
        nextCheck=now+4000;
        Focus();
    }
    const bool gameSample=fresh && game && s.gamePid==Pid() && s.qpc>0 && alive(game) && foreground()==Pid();
    if (gameSample && !lost && !ambiguous) {
        // GetSystemTimes cannot establish total CPU usage across processor groups.
        recent.sample(s,machine.processorGroups==1?machine.logicalCores:0);
        observed=s;
        observedAt=now;
        lastLoad.clear();
    }
    if (!started) {
        if (!enabled || suspended || ambiguous || !gameSample || !s.gameAdapterConfirmed ||
            Running() || Session::Pending() || Legacy::Pending() || Update::Busy() ||
            !recent.adaptiveStart()) return;
        wstring actual;
        ambiguous=multiple();
        if (ambiguous || !Session::Identify(game.get(),actual) || !matches(actual,selected) ||
            !containsPath(targets,actual)) {
            suspended=true;
            info=L"Auto paused · could not identify a single game instance";
            return;
        }
        if (!Profiles::BeginAdaptive(selected,s)) {
            suspended=true;
            info=L"Auto paused · AC power and a supported configuration are required";
            return;
        }
        if (foreground()!=Pid()) { resetSamples(); return; }
        if (GetPriorityClass(game.get())!=NORMAL_PRIORITY_CLASS) {
            suspended=true;
            info=L"Existing game priority preserved";
            return;
        }
        since=now;
        nextIdentityCheck=now+4000;
        unsuitableSince=lost=0;
        started=Session::Start(game.get(),3600);
        if (!started) { Stop(); info=L"Auto paused · activation unconfirmed"; }
        else info=L"CPU contention · Above Normal priority requested";
        return;
    }
    if (!Session::Busy()) {
        Stop();
        info=L"Auto paused · check the recovery status";
        return;
    }
    if (now-since>=3600000) { Stop(); info=L"Session time limit reached"; return; }
    if (lost) return;
    if (now>=nextIdentityCheck) {
        nextIdentityCheck=now+4000;
        if (multiple()) {
            Stop();
            ambiguous=true;
            info=L"Auto paused · second game instance detected";
            return;
        }
    }
    if (gameSample && !Profiles::StillApplicable(s)) {
        Stop();
        info=L"Auto paused · power or display configuration changed";
        return;
    }
    // A brief drop in contention does not immediately undo the priority change.
    if (recent.adaptiveKeep()) unsuitableSince=0;
    else if (!unsuitableSince) unsuitableSince=now;
    if (!observedAt || now-observedAt>5000 || (unsuitableSince && now-unsuitableSince>=5000))
        pauseAutomatic(L"Load changed · checking again");
}

void Menu(HWND hwnd)
{
    if (ending || choosing) return;
    HMENU m=CreatePopupMenu();
    if (!m) return;
    auto add=[&](UINT id,const wstring& title,bool allow=true) {
        AppendMenuW(m,allow && id ? MF_STRING : MF_STRING|MF_GRAYED,id,title.c_str());
    };
    add(0,Label());
    if (game) add(0,fs::path(selected).filename().wstring());
    if (enabled && observedAt && !suspended && !started) add(0,lastLoad.empty()?recent.summary():lastLoad);
    else if (!info.empty() && !Session::Active()) add(0,info);
    if (enabled && observedAt && !suspended) {
        auto percent=[](float v) -> wstring {
            return v>=0 && v<=100 ? std::to_wstring(std::lround(v))+L"%" : L"–";
        };
        add(0,L"CPU "+percent(observed.cpu)+L" · GPU "+
            (observed.gameAdapterConfirmed?percent(observed.gpu):L"–")+L" · "+
            std::to_wstring((GetTickCount64()-observedAt)/1000)+L" s ago");
    }
    if (Session::Pending() || Session::Busy()) add(0,Session::Status());
    if (!Legacy::Status().empty()) add(0,Legacy::Status());
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);
    add(14,enabled?L"Turn off Auto":selected.empty()?L"Turn on Auto · choose games…":L"Turn on Auto",
        enabled || (!Running() && !Session::Pending() && !Legacy::Pending() && !Update::Busy()));
    add(2,L"Manage games…",!Running());
    add(0,wstring(choices.all?L"All games":L"Selected games")+L" · "+std::to_wstring(targets.size())+L" available");
    if (Session::Pending() || Legacy::Pending()) add(10,L"Retry recovery",!Running());
    const auto id=popup(hwnd,m);
    if (id==14) Toggle(hwnd);
    else if (id==2 && choose(hwnd)) Focus();
    else if (id==10 && !Running()) {
        if (Legacy::Pending()) Legacy::Review(hwnd);
        if (Session::Pending()) Session::Recover();
    }
}
}

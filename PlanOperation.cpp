#include "Tools.h"
#include "PlanOperation.h"
#include <bcrypt.h>
#include <powrprof.h>
#include <wtsapi32.h>

#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"powrprof.lib")
#pragma comment(lib,"wtsapi32.lib")

namespace PlanOperation {
namespace {
constexpr GUID balanced{0x381b4222,0xf694,0x41f0,{0x96,0x85,0xff,0x5b,0xb2,0x60,0xdf,0x2e}};
constexpr GUID ultimate{0xe9a42b02,0xd5df,0x448d,{0xaa,0x00,0x03,0xf1,0x47,0x49,0xeb,0x61}};

bool readPlan(GUID& id) {
    GUID* current{};
    if (PowerGetActiveScheme(nullptr,&current)!=ERROR_SUCCESS || !current) return false;
    id=*current;
    LocalFree(current);
    return id!=GUID{};
}

// Windows assigns a new GUID to a copy of the Ultimate Performance template.
// Never pick arbitrarily between copies or create a new plan at game launch.
bool findPlans(GUID& target) {
    bool foundBalanced=false;
    target={};
    for (DWORD i=0;i<1024;++i) {
        GUID id{};
        DWORD bytes=sizeof id;
        const DWORD status=PowerEnumerate(nullptr,nullptr,nullptr,ACCESS_SCHEME,i,
            reinterpret_cast<UCHAR*>(&id),&bytes);
        if (status==ERROR_NO_MORE_ITEMS) return foundBalanced && target!=GUID{};
        if (status!=ERROR_SUCCESS || bytes!=sizeof id) return false;
        if (id==balanced) { foundBalanced=true; continue; }
        wchar_t name[512]{};
        bytes=sizeof name;
        if (PowerReadFriendlyName(nullptr,&id,nullptr,nullptr,reinterpret_cast<UCHAR*>(name),&bytes)
            !=ERROR_SUCCESS || bytes>sizeof name || !wmemchr(name,0,_countof(name))) return false;
        if (id==ultimate || !_wcsicmp(name,L"Ultimative Leistung") ||
            !_wcsicmp(name,L"Ultimate Performance")) {
            if (target!=GUID{}) return false;
            target=id;
        }
    }
    return false;
}

bool onAC() {
    SYSTEM_POWER_STATUS status{};
    return GetSystemPowerStatus(&status) && status.ACLineStatus==1;
}

bool consoleSession() {
    DWORD self{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(),&self) || self!=WTSGetActiveConsoleSessionId())
        return false;
    WTS_SESSION_INFOW* list{};
    DWORD count{};
    if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE,0,1,&list,&count)) return false;
    bool ok=true;
    for (DWORD i=0;i<count && ok;++i) {
        const auto& s=list[i];
        if (!s.SessionId || s.SessionId==self || s.State==WTSListen) continue;
        wchar_t* name{};
        DWORD bytes{};
        ok=WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,s.SessionId,WTSUserName,&name,&bytes)
            && name && !*name;
        if (name) WTSFreeMemory(name);
    }
    WTSFreeMemory(list);
    return ok;
}

// Require an existing recovery path. Never add a scheduled task or startup entry.
bool startupEnabled(const wchar_t* key,const wchar_t* name) {
    BYTE state[64]{};
    DWORD bytes=sizeof state;
    auto rc=RegGetValueW(HKEY_CURRENT_USER,key,name,RRF_RT_REG_BINARY,nullptr,state,&bytes);
    return rc==ERROR_FILE_NOT_FOUND || (rc==ERROR_SUCCESS && bytes && state[0]==2);
}
bool recoveryAvailable() {
    return (StartupLinkMatches() && startupEnabled(
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder",
        L"Monitoring.exe.lnk")) || (IsAutostartEnabled() && startupEnabled(
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
        L"MonitoringWidget"));
}

struct Lease {
    HANDLE mutex=CreateMutexW(nullptr,FALSE,L"Global\\MonitoringWidget.Power.1");
    bool owned{};
    std::wstring file;
    bool lock(DWORD timeout) {
        if (!mutex) return false;
        const DWORD wait=WaitForSingleObject(mutex,timeout);
        owned=wait==WAIT_OBJECT_0 || wait==WAIT_ABANDONED;
        if (!owned) return false;
        wchar_t root[2048]{};
        const auto n=GetEnvironmentVariableW(L"LOCALAPPDATA",root,_countof(root));
        if (n<3 || n>=_countof(root) || root[1]!=L':' || root[2]!=L'\\') return false;
        auto dir=std::wstring(root)+L"\\MonitoringWidget";
        if (!CreateDirectoryW(dir.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
        const DWORD attrs=GetFileAttributesW(dir.c_str());
        if (attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        file=dir+L"\\gaming.power";
        return true;
    }
    ~Lease() {
        if (owned) ReleaseMutex(mutex);
        if (mutex) CloseHandle(mutex);
    }
};

enum class Phase : DWORD { Intent=1, Applied, Done, Override };
struct Record {
    DWORD magic{0x3157504d},version{1},sequence{},pid{};
    GUID session{},original{},target{},observed{};
    FILETIME birth{};
    Phase phase{Phase::Intent};
    BYTE digest[32]{};
};
static_assert(offsetof(Record,digest)+32==sizeof(Record));

bool seal(Record& r) {
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return false;
    auto status=BCryptHash(alg,nullptr,0,reinterpret_cast<PUCHAR>(&r),
        static_cast<ULONG>(offsetof(Record,digest)),r.digest,sizeof r.digest);
    return BCryptCloseAlgorithmProvider(alg,0)>=0 && status>=0;
}
bool valid(const Record& r) {
    Record check=r;
    return r.magic==0x3157504d && r.version==1 && r.pid && r.session!=GUID{} &&
        (r.birth.dwHighDateTime || r.birth.dwLowDateTime) && r.target!=GUID{} && r.target!=balanced &&
        r.original!=GUID{} && r.observed!=GUID{} && r.sequence>=1 && r.sequence<=3 &&
        ((r.phase==Phase::Intent && r.observed==r.original && r.sequence==1) ||
         (r.phase==Phase::Applied && r.observed==r.target && r.sequence==2) ||
         (r.phase==Phase::Done && r.observed==balanced && r.sequence>=2) ||
         (r.phase==Phase::Override && r.observed!=r.target && r.sequence>=2)) &&
        seal(check) && !memcmp(check.digest,r.digest,sizeof r.digest);
}
bool absent(const std::wstring& path) {
    return GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND;
}
bool removeFile(const std::wstring& path) {
    return DeleteFileW(path.c_str()) || GetLastError()==ERROR_FILE_NOT_FOUND;
}
bool clear(const Lease& l) {
    return removeFile(l.file+L".tmp") && removeFile(l.file+L".bak") && removeFile(l.file);
}
bool save(const Lease& l,Record& r) {
    const auto tmp=l.file+L".tmp",backup=l.file+L".bak";
    ++r.sequence;
    if (!seal(r) || !valid(r) || !removeFile(tmp)) return false;
    HANDLE h=CreateFileW(tmp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr);
    if (h==INVALID_HANDLE_VALUE) return false;
    DWORD size{};
    bool good=WriteFile(h,&r,sizeof r,&size,nullptr) && size==sizeof r && FlushFileBuffers(h);
    if (!CloseHandle(h) || !good) { removeFile(tmp); return false; }
    if (r.sequence==1) return MoveFileExW(tmp.c_str(),l.file.c_str(),MOVEFILE_WRITE_THROUGH)!=FALSE;
    return ReplaceFileW(l.file.c_str(),tmp.c_str(),backup.c_str(),0,nullptr,nullptr)!=FALSE;
}
bool load(const Lease& l,Record& r) {
    HANDLE h=CreateFileW(l.file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (h==INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    DWORD bytes{};
    const bool good=GetFileInformationByHandle(h,&info) && info.nNumberOfLinks==1 &&
        !(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) && !info.nFileSizeHigh &&
        info.nFileSizeLow==sizeof r && ReadFile(h,&r,sizeof r,&bytes,nullptr) && bytes==sizeof r;
    return CloseHandle(h) && good && valid(r);
}

// The only automatic recovery destination is the Windows Balanced plan.
// A manual change wins, even if a game is still running.
Result restore(const Lease& l,bool external=false) {
    if (absent(l.file)) {
        const auto backup=l.file+L".bak";
        if (absent(backup)) return removeFile(l.file+L".tmp") ? Result::NoChange : Result::Pending;
        if (!MoveFileExW(backup.c_str(),l.file.c_str(),MOVEFILE_WRITE_THROUGH)) return Result::Pending;
    }
    Record r{};
    if (!load(l,r)) return Result::Pending;
    if (r.phase==Phase::Done || r.phase==Phase::Override)
        return clear(l) ? (r.phase==Phase::Done ? Result::Restored : Result::Changed) : Result::Pending;
    GUID now{};
    if (!readPlan(now)) return Result::Pending;
    if (now==r.target && !external) {
        if (PowerSetActiveScheme(nullptr,&balanced)!=ERROR_SUCCESS ||
            !readPlan(now) || now!=balanced) return Result::Pending;
    }
    if (now==r.target) return Result::Pending;
    r.observed=now;
    r.phase=now==balanced && !external ? Phase::Done : Phase::Override;
    if (!save(l,r) || !clear(l)) return Result::Pending;
    return r.phase==Phase::Done ? Result::Restored : Result::Changed;
}
} // namespace

Result Recover() {
    Lease lease;
    return lease.lock(3000) ? restore(lease) : Result::Blocked;
}

Result Run(HANDLE stop,HANDLE widget,HANDLE game,HANDLE confirmed) {
    Lease lease;
    if (!lease.lock(0)) return Result::Blocked;
    if (!absent(lease.file) || !absent(lease.file+L".bak")) return Result::Pending;
    if (!onAC()) return Result::OnBattery;
    if (!consoleSession()) return Result::Failed;
    if (!recoveryAvailable()) return Result::StartupRequired;
    Record r{};
    FILETIME end{},kernel{},user{};
    if (!findPlans(r.target)) return Result::Unavailable;
    if (!(r.pid=GetProcessId(game)) || !GetProcessTimes(game,&r.birth,&end,&kernel,&user) ||
        FAILED(CoCreateGuid(&r.session)) || !readPlan(r.original)) return Result::Failed;
    HANDLE handles[]={stop,widget,game};
    r.observed=r.original;
    if (!save(lease,r)) return Result::Pending;
    GUID now{};
    if (WaitForMultipleObjects(3,handles,FALSE,0)!=WAIT_TIMEOUT || !onAC() ||
        !consoleSession() || !readPlan(now) || now!=r.original)
        return clear(lease) ? Result::Cancelled : Result::Pending;
    const DWORD rc=now==r.target ? ERROR_SUCCESS : PowerSetActiveScheme(nullptr,&r.target);
    if (!readPlan(now)) return restore(lease)==Result::Pending ? Result::Pending : Result::Failed;
    if (now!=r.target) return clear(lease) ? Result::Failed : Result::Pending;
    r.phase=Phase::Applied;
    r.observed=now;
    if (rc!=ERROR_SUCCESS || !save(lease,r) || !SetEvent(confirmed))
        return restore(lease)==Result::Pending ? Result::Pending : Result::Failed;
    for (;;) {
        if (WaitForMultipleObjects(3,handles,FALSE,1500)!=WAIT_TIMEOUT || !onAC() || !consoleSession())
            return restore(lease);
        if (!readPlan(now)) return restore(lease);
        if (now!=r.target) return restore(lease,true);
    }
}
}

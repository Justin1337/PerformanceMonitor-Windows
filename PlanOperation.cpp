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

// All installations use the same destination, even across Windows profiles.
constexpr GUID provisioned{0x01a2d208,0x3830,0x787a,{0xba,0xd2,0x1c,0xea,0xde,0xa1,0x90,0x9a}};

bool readPlan(GUID& id) {
    GUID* current{};
    if (PowerGetActiveScheme(nullptr,&current)!=ERROR_SUCCESS || !current) return false;
    id=*current;
    LocalFree(current);
    return id!=GUID{};
}

enum class Plans { Ready, Missing, Unavailable };

bool planName(const GUID& id,std::wstring& result) {
    wchar_t name[512]{};
    DWORD bytes=sizeof name;
    if (PowerReadFriendlyName(nullptr,&id,nullptr,nullptr,reinterpret_cast<UCHAR*>(name),&bytes)
        !=ERROR_SUCCESS || !bytes || bytes>sizeof name || !*name || !wmemchr(name,0,_countof(name)))
        return false;
    result=name;
    return true;
}

// Only a complete, unambiguous inventory can establish that a plan is missing.
Plans findPlans(GUID& target) {
    bool foundBalanced=false;
    target={};
    std::wstring localized;
    planName(ultimate,localized);
    for (DWORD i=0;i<1024;++i) {
        GUID id{};
        DWORD bytes=sizeof id;
        const DWORD status=PowerEnumerate(nullptr,nullptr,nullptr,ACCESS_SCHEME,i,
            reinterpret_cast<UCHAR*>(&id),&bytes);
        if (status==ERROR_NO_MORE_ITEMS) {
            if (!foundBalanced) return Plans::Unavailable;
            return target==GUID{} ? Plans::Missing : Plans::Ready;
        }
        if (status!=ERROR_SUCCESS || bytes!=sizeof id || id==GUID{}) return Plans::Unavailable;
        if (id==balanced) { foundBalanced=true; continue; }
        if (id!=ultimate && id!=provisioned) {
            std::wstring name;
            if (!planName(id,name)) return Plans::Unavailable;
            if (_wcsicmp(name.c_str(),L"Ultimative Leistung") &&
                _wcsicmp(name.c_str(),L"Ultimate Performance") &&
                _wcsicmp(name.c_str(),localized.c_str())) continue;
        }
        if (target!=GUID{}) return Plans::Unavailable;
        target=id;
    }
    return Plans::Unavailable;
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

// Reserve the attempt before starting powercfg. This marker outlives the
// recovery journal, including after a timeout, crash or manual plan deletion.
bool reserveAttempt(const Lease& lease) {
    const auto path=lease.file+L".ultimate-once";
    HANDLE file=CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_WRITE_THROUGH,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    DWORD bytes{};
    const bool saved=WriteFile(file,&provisioned,sizeof provisioned,&bytes,nullptr) &&
        bytes==sizeof provisioned && FlushFileBuffers(file);
    return CloseHandle(file) && saved;
}

bool createUltimate(const Lease& lease) {
    wchar_t system[MAX_PATH]{},source[39]{},dest[39]{};
    const UINT length=GetSystemDirectoryW(system,_countof(system));
    if (!length || length>=_countof(system) ||
        StringFromGUID2(ultimate,source,_countof(source))!=39 ||
        StringFromGUID2(provisioned,dest,_countof(dest))!=39) return false;
    const auto exe=std::wstring(system)+L"\\powercfg.exe";
    // powercfg accepts bare GUIDs. Omitting the destination generates a random ID.
    auto args=L"\""+exe+L"\" /duplicatescheme "+std::wstring(source+1,36)+L" "+std::wstring(dest+1,36);
    STARTUPINFOW si{};
    si.cb=sizeof si;
    PROCESS_INFORMATION process{};
    if (!reserveAttempt(lease) || !CreateProcessW(exe.c_str(),args.data(),nullptr,nullptr,FALSE,
        CREATE_NO_WINDOW,nullptr,system,&si,&process)) return false;
    CloseHandle(process.hThread);
    DWORD code{};
    const bool success=WaitForSingleObject(process.hProcess,8000)==WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.hProcess,&code) && code==0;
    CloseHandle(process.hProcess);
    return success;
}

// The global plan lock covers discovery, optional creation and verification.
Result ensureUltimate(const Lease& lease,GUID& target) {
    const auto plans=findPlans(target);
    if (plans==Plans::Ready) return Result::NoChange;
    if (plans!=Plans::Missing) return Result::Unavailable;
    if (!createUltimate(lease) || findPlans(target)!=Plans::Ready || target!=provisioned)
        return Result::ProvisionFailed;
    return Result::NoChange;
}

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
Result restore(const Lease& l,const GUID* observedChange=nullptr) {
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
    if (observedChange) now=*observedChange;
    else if (!readPlan(now)) return Result::Pending;
    // A user may have picked Balanced just before the game exited. Preserve
    // that choice across overlapping games, even if the poll missed it.
    const bool external=observedChange || (r.phase==Phase::Applied && now!=r.target);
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
    if (!(r.pid=GetProcessId(game)) || !GetProcessTimes(game,&r.birth,&end,&kernel,&user) ||
        FAILED(CoCreateGuid(&r.session)) || !readPlan(r.original)) return Result::Failed;
    HANDLE handles[]={stop,widget,game};
    if (WaitForMultipleObjects(3,handles,FALSE,0)!=WAIT_TIMEOUT) return Result::Cancelled;
    const auto available=ensureUltimate(lease,r.target);
    if (available!=Result::NoChange) return available;
    r.observed=r.original;
    if (!save(lease,r)) return Result::Pending;
    GUID now{};
    if (WaitForMultipleObjects(3,handles,FALSE,0)!=WAIT_TIMEOUT || !onAC() ||
        !consoleSession() || !readPlan(now))
        return clear(lease) ? Result::Cancelled : Result::Pending;
    if (now!=r.original) return clear(lease) ? Result::Changed : Result::Pending;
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
        if (now!=r.target) return restore(lease,&now);
    }
}
}

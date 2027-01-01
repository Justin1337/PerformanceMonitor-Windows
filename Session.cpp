// One priority change per gaming session. The guard owns the per-user writer lock.
// Recovery may take ownership only after the guard exits.
#include "Session.h"
#include <sddl.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <memory>
#include <thread>
#include <vector>
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

namespace Session {
namespace {
constexpr DWORD readProcess = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE;
constexpr DWORD writeProcess = readProcess | PROCESS_SET_INFORMATION;
constexpr DWORD limitSeconds = 3600;

struct Handle {
    HANDLE value{};
    Handle() = default;
    explicit Handle(HANDLE h) : value(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    ~Handle() { if (value) CloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : value(other.value) { other.value = nullptr; }
    operator HANDLE() const { return value; }
    bool close() {
        HANDLE old = value;
        value = nullptr;
        return old && CloseHandle(old);
    }
};

// Read the SID and session from the process token without another PID lookup.
// Reject processes with unverified ownership.
struct Owner {
    wchar_t sid[192]{};
    DWORD session{};
};
bool ownerOf(HANDLE process, Owner& owner) {
    Handle token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.value)) return false;
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size{};
    if (!GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size) ||
        !GetTokenInformation(token, TokenSessionId, &owner.session, sizeof(DWORD), &size)) return false;
    LPWSTR text{};
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &text)) return false;
    const bool ok = wcslen(text) < _countof(owner.sid) && !wcscpy_s(owner.sid, text);
    LocalFree(text);
    return ok;
}

struct Identity {
    Owner user;
    DWORD pid{};
    FILETIME birth{};
    wchar_t path[2048]{};
};
bool identity(HANDLE process, Identity& id) {
    FILETIME exit{}, kernel{}, user{};
    DWORD length = _countof(id.path);
    Owner self{};
    if (!process || !(id.pid = GetProcessId(process)) ||
        !GetProcessTimes(process, &id.birth, &exit, &kernel, &user) ||
        !ownerOf(process, id.user) || !ownerOf(GetCurrentProcess(), self) ||
        id.user.session != self.session || wcscmp(id.user.sid, self.sid) ||
        !QueryFullProcessImageNameW(process, 0, id.path, &length)) return false;
    // Resolve links and short names before comparing local executable paths.
    if (length < 4 || id.path[1] != L':' || id.path[2] != L'\\') return false;
    Handle image(CreateFileW(id.path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    wchar_t canonical[_countof(id.path) + 4]{};
    const DWORD n = image ? GetFinalPathNameByHandleW(image, canonical, _countof(canonical), 0) : 0;
    if (n <= 7 || n >= _countof(canonical) || wcsncmp(canonical, L"\\\\?\\", 4) ||
        canonical[5] != L':' || wcscpy_s(id.path, canonical + 4)) return false;
    return WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
}

bool same(const Identity& a, const Identity& b) {
    return a.pid == b.pid && !CompareFileTime(&a.birth, &b.birth) &&
        a.user.session == b.user.session && !wcscmp(a.user.sid, b.user.sid) &&
        !wcscmp(a.path, b.path);
}

struct Writer {
    Handle mutex;
    bool owns{};
    std::wstring file;
    Owner self{};
    explicit Writer(DWORD timeout) {
        if (!ownerOf(GetCurrentProcess(), self)) return;
        std::wstring name = std::wstring(L"Global\\MonitoringWidget.Session.1.") + self.sid;
        mutex.value = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!mutex) return;
        const DWORD wait = WaitForSingleObject(mutex, timeout);
        owns = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
        if (!owns) return;
        wchar_t root[2048]{};
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", root, _countof(root));
        if (n < 3 || n >= _countof(root) || root[1] != L':' || root[2] != L'\\') return;
        const auto dir = std::wstring(root) + L"\\MonitoringWidget";
        if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
        const DWORD attrs = GetFileAttributesW(dir.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return;
        file = dir + L"\\gaming.session";
    }
    ~Writer() { if (owns) ReleaseMutex(mutex); }
};

// Fixed x86/x64 record stored in local AppData. No executable commands.
// The digest detects corruption but does not authenticate a user.
enum class Stage : DWORD { Intent = 1, Applied, Conflict, Done };
struct Record {
    DWORD magic{0x314d534c}, schema{1};
    DWORD sequence{};
    GUID id{};
    Identity target{};
    DWORD original{NORMAL_PRIORITY_CLASS}, intended{}, observed{};
    Stage stage{Stage::Intent};
    BYTE digest[32]{};
};
static_assert(offsetof(Record, digest) + 32 == sizeof(Record), "The digest must be the final field");

bool checksum(Record& r) {
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    const auto status = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(&r),
        static_cast<ULONG>(offsetof(Record, digest)), r.digest, sizeof(r.digest));
    return BCryptCloseAlgorithmProvider(alg, 0) >= 0 && status >= 0;
}
bool valid(const Record& r, const Owner& self) {
    Record check = r;
    const GUID empty{};
    return r.magic == 0x314d534c && r.schema == 1 && r.sequence > 0 &&
        r.sequence != MAXDWORD && memcmp(&r.id, &empty, sizeof(GUID)) &&
        r.original == NORMAL_PRIORITY_CLASS &&
        (r.intended == ABOVE_NORMAL_PRIORITY_CLASS || r.intended == BELOW_NORMAL_PRIORITY_CLASS) &&
        (r.stage == Stage::Intent ? r.observed == r.original :
         r.stage == Stage::Applied ? r.observed == r.intended :
         r.stage == Stage::Done ? !r.observed || r.observed == r.original :
         r.stage == Stage::Conflict && (r.observed == IDLE_PRIORITY_CLASS ||
             r.observed == HIGH_PRIORITY_CLASS || r.observed == REALTIME_PRIORITY_CLASS ||
             r.observed == ABOVE_NORMAL_PRIORITY_CLASS || r.observed == BELOW_NORMAL_PRIORITY_CLASS) &&
             r.observed != r.intended) &&
        r.target.pid && (r.target.birth.dwHighDateTime || r.target.birth.dwLowDateTime) &&
        wmemchr(r.target.path, 0, _countof(r.target.path)) && r.target.path[1] == L':' && r.target.path[2] == L'\\' &&
        wmemchr(r.target.user.sid, 0, _countof(r.target.user.sid)) && !wcscmp(r.target.user.sid, self.sid) &&
        checksum(check) && !memcmp(r.digest, check.digest, sizeof r.digest);
}


// Hold the writer lock. Initial creation must never replace a pending journal.
// ReplaceFile does not provide a usable write-through flag.
bool missing(const std::wstring& file) {
    return GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetLastError() == ERROR_FILE_NOT_FOUND;
}
bool erase(const std::wstring& file) {
    return DeleteFileW(file.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool save(const Writer& w, Record& r, bool first) {
    const auto tmp = w.file + L".tmp", bak = w.file + L".bak";
    if (w.file.empty() || !erase(tmp) || ++r.sequence == MAXDWORD ||
        !checksum(r) || !valid(r, w.self)) return false;
    Handle out(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr));
    if (!out) return false;
    DWORD written{};
    const bool flushed = WriteFile(out, &r, sizeof r, &written, nullptr) &&
        written == sizeof r && FlushFileBuffers(out);
    if (!out.close() || !flushed) { erase(tmp); return false; }
    if (first) {
        if (MoveFileExW(tmp.c_str(), w.file.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    } else if (ReplaceFileW(w.file.c_str(), tmp.c_str(), bak.c_str(), 0, nullptr, nullptr)) {
        return true;
    }
    erase(tmp);
    return false;
}
bool load(const Writer& w, Record& r) {
    Handle in(CreateFileW(w.file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    DWORD read{};
    return in && GetFileInformationByHandle(in, &info) && info.nNumberOfLinks == 1 &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow == sizeof r &&
        ReadFile(in, &r, sizeof r, &read, nullptr) && read == sizeof r && in.close() && valid(r, w.self);
}

enum Result : DWORD {
    Restored = 31, Ended, Nothing, NoChange, Respected, Cancelled, Unverified,
    Denied, Open, Conflict, Invalid, Failed, Blocked, Rescue
};

Result finish(const Writer& w, Record& r, Result result) {
    if (r.stage != Stage::Done) {
        r.stage = Stage::Done;
        r.observed = result == Ended ? 0 : r.original;
        if (!save(w, r, false)) return Open;
    }
    return erase(w.file + L".bak") && erase(w.file) ? result : Open;
}

// Use the same recovery path after an interrupted write or a normal stop.
// Verify the full process identity before restoring priority.
Result restore(const Writer& w) {
    if (!w.owns) return Blocked;
    if (w.file.empty()) return Open;
    if (missing(w.file)) {
        // An interrupted ReplaceFile can leave only the backup.
        // Validate it before taking any recovery action.
        auto backup = w.file + L".bak";
        if (missing(backup)) return erase(w.file + L".tmp") ? Nothing : Open;
        if (!MoveFileExW(backup.c_str(), w.file.c_str(), MOVEFILE_WRITE_THROUGH)) return Open;
    }
    Record r{};
    if (!load(w, r)) return Invalid;
    if (r.stage == Stage::Done) return finish(w, r, r.observed ? Restored : Ended);
    Handle p(OpenProcess(readProcess, FALSE, r.target.pid));
    if (!p) return GetLastError() == ERROR_INVALID_PARAMETER ? finish(w, r, Ended) : Denied;
    FILETIME birth{}, exit{}, kernel{}, user{};
    if (WaitForSingleObject(p, 0) == WAIT_OBJECT_0 ||
        (GetProcessTimes(p, &birth, &exit, &kernel, &user) && CompareFileTime(&birth, &r.target.birth)))
        return finish(w, r, Ended);
    Identity live{};
    if (!identity(p, live)) return Denied;
    if (!same(live, r.target)) return Open; // A path mismatch alone does not establish process exit.
    DWORD value = GetPriorityClass(p);
    if (!value) return Denied;
    if (value == r.intended) {
        Handle writer(OpenProcess(writeProcess, FALSE, r.target.pid));
        Identity verified{};
        if (!writer || !identity(writer, verified) || !same(verified, r.target)) return Denied;
        value = GetPriorityClass(writer);
        if (!value) return Denied;
        if (value == r.intended) {
            if (!SetPriorityClass(writer, r.original) || GetPriorityClass(writer) != r.original)
                return Open;
            value = r.original;
        }
    }
    if (value == r.original) return finish(w, r, Restored);
    if (r.stage != Stage::Conflict || r.observed != value) {
        r.observed = value;
        r.stage = Stage::Conflict;
        if (!save(w, r, false)) return Open;
    }
    return Conflict;
}

enum Channel { Widget, Game, StopEvent, Ready, Go, Confirmed, Count };

bool foreground(DWORD pid) {
    DWORD current{};
    GetWindowThreadProcessId(GetForegroundWindow(), &current);
    return current == pid;
}

Result guard(HANDLE (&channel)[Count], DWORD seconds) {
    HANDLE stop[] = {channel[StopEvent], channel[Widget], channel[Game], channel[Go]};
    // Keep the long image paths off the thread stack.
    struct Identities { Identity widget, game, own; };
    auto ids = std::make_unique<Identities>();
    auto& widget = ids->widget;
    auto& game = ids->game;
    auto& own = ids->own;
    if (!identity(channel[Widget], widget) || !identity(channel[Game], game) ||
        !identity(GetCurrentProcess(), own) || wcscmp(own.path, widget.path) ||
        widget.pid == own.pid || game.pid == widget.pid || game.pid == own.pid) return Unverified;
    Writer w(0);
    if (!w.owns) return Blocked;
    if (w.file.empty() || !missing(w.file) || !missing(w.file + L".bak")) return Open;
    // Wait for both parties before opening a writable process handle.
    // The widget can cancel during verification.
    if (!SetEvent(channel[Ready]) || WaitForMultipleObjects(4, stop, FALSE, 10000) != WAIT_OBJECT_0 + 3)
        return Cancelled;
    Handle p(OpenProcess(writeProcess, FALSE, game.pid));
    Identity check{};
    if (!p || !identity(p, check) || !same(game, check)) return Denied;
    BOOL critical{};
    if (!IsProcessCritical(p, &critical) || critical) return Denied;
    Record r{};
    r.target = game;
    r.intended = ABOVE_NORMAL_PRIORITY_CLASS;
    r.observed = GetPriorityClass(p);
    if (!r.observed) return Denied;
    if (r.observed == r.intended) return NoChange;
    if (r.observed != r.original) return Respected;
    if (FAILED(CoCreateGuid(&r.id))) return Failed;
    auto cannotStart = [&]() {
        return WaitForMultipleObjects(3, stop, FALSE, 0) != WAIT_TIMEOUT ||
            !foreground(game.pid);
    };
    if (cannotStart()) return Cancelled;
    if (!save(w, r, true)) return Open;
    // Recheck focus and priority after flushing the journal.
    // Only attempt a rollback after attempting a write.
    if (GetPriorityClass(p) != r.original || cannotStart()) {
        // Only the initial intent exists. An external change to the same target
        // priority belongs to the other writer.
        if (erase(w.file)) return Cancelled;
        return finish(w, r, Cancelled);
    }
    const BOOL applied = SetPriorityClass(p, r.intended);
    r.observed = GetPriorityClass(p);
    r.stage = Stage::Applied;
    if (!applied || r.observed != r.intended || !save(w, r, false) || !SetEvent(channel[Confirmed])) {
        const auto result = restore(w);
        return result == Restored ? Failed : result;
    }
    // Leave external changes intact. The widget handles brief focus changes.
    const ULONGLONG until = GetTickCount64() + 1000ULL * seconds;
    bool waitError = false;
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= until || GetPriorityClass(p) != r.intended) break;
        DWORD waitMs = static_cast<DWORD>(until - now);
        const DWORD interval = 2000;
        if (waitMs > interval) waitMs = interval;
        const DWORD wait = WaitForMultipleObjects(3, stop, FALSE, waitMs);
        if (wait == WAIT_TIMEOUT) continue;
        waitError = wait == WAIT_FAILED;
        break;
    }
    const auto result = restore(w);
    return waitError && result == Restored ? Failed : result;
}

// Process references must be inherited handles encoded as decimal integers.
// Reject file paths, free text and process IDs.
bool number(const wchar_t* text, uintptr_t& value) {
    if (!text || !*text) return false;
    value = 0;
    for (; *text; ++text) {
        if (*text < L'0' || *text > L'9') return false;
        const auto digit = static_cast<uintptr_t>(*text - L'0');
        if (value > (UINTPTR_MAX - digit) / 10) return false;
        value = 10 * value + digit;
    }
    return true;
}

struct Attributes {
    std::vector<BYTE> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};
    bool build(HANDLE (&channel)[Count]) {
        SIZE_T size{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return false;
        storage.resize(size);
        auto p = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(p, 1, 0, &size)) return false;
        list = p;
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, channel,
            sizeof channel, nullptr, nullptr) != FALSE;
    }
    ~Attributes() { if (list) DeleteProcThreadAttributeList(list); }
};

bool duplicate(HANDLE from, Handle& to, DWORD access, BOOL inherit) {
    return from && DuplicateHandle(GetCurrentProcess(), from, GetCurrentProcess(), &to.value,
        access, inherit, 0);
}

bool launch(HANDLE game, DWORD seconds,
    HANDLE stop, HANDLE ready, HANDLE go, HANDLE confirmed, Handle& child) {
    // Duplicate the widget pseudo-handle into a real inheritable handle.
    Handle inherited[Count];
    if (!duplicate(GetCurrentProcess(), inherited[Widget], readProcess, TRUE) ||
        !duplicate(game, inherited[Game], readProcess, TRUE) ||
        !duplicate(stop, inherited[StopEvent], SYNCHRONIZE, TRUE) ||
        !duplicate(ready, inherited[Ready], EVENT_MODIFY_STATE, TRUE) ||
        !duplicate(go, inherited[Go], SYNCHRONIZE, TRUE) ||
        !duplicate(confirmed, inherited[Confirmed], EVENT_MODIFY_STATE, TRUE)) return false;
    wchar_t exe[2048]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, _countof(exe));
    if (!n || n >= _countof(exe)) return false;
    std::wstring args = L"\"" + std::wstring(exe) + L"\" --session-guard " +
        std::to_wstring(seconds);
    HANDLE channel[Count]{};
    for (int i = 0; i < Count; ++i) {
        channel[i] = inherited[i];
        args += L" " + std::to_wstring(reinterpret_cast<uintptr_t>(channel[i]));
    }
    Attributes attrs;
    if (!attrs.build(channel)) return false;
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.lpAttributeList = attrs.list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe, args.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT |
        CREATE_NO_WINDOW, nullptr, nullptr, &si.StartupInfo, &process)) return false;
    child.value = process.hProcess;
    CloseHandle(process.hThread);
    return true;
}

// Use per-request events so late results cannot reach another session.
struct Control {
    std::mutex lock;
    std::wstring status{L"Off"};
    std::atomic<bool> busy{false}, active{false}, pending{false};
    Handle stop;
    std::thread worker;
    ~Control() {
        if (worker.joinable()) { SetEvent(stop); worker.join(); }
    }
} control;

void message(const wchar_t* text) {
    std::lock_guard<std::mutex> guard(control.lock);
    control.status = text;
}

bool report(Result result) {
    control.pending = result == Open || result == Conflict || result == Invalid || result == Blocked;
    switch (result) {
    case Nothing: message(L"Off"); break;
    case Restored: message(L"Off · original priority verified"); break;
    case Ended: message(L"Off · process exited and the change expired"); break;
    case Respected: message(L"Monitoring only · existing priority preserved"); break;
    case NoChange: message(L"No change needed"); break;
    case Cancelled: message(L"Canceled · no active session"); break;
    case Unverified: message(L"Monitoring only · could not verify process identity"); break;
    case Denied: message(L"Monitoring only · access denied"); break;
    case Invalid: message(L"Recovery pending · the session journal is unreadable or invalid"); break;
    case Conflict: message(L"Conflict · another priority change was preserved. Check again."); break;
    case Blocked: message(L"Recovery pending · another session is running or the lock failed"); break;
    case Open: message(L"Recovery pending · check permissions and the session journal"); break;
    case Rescue: message(L"Guard exited · original priority verified again"); break;
    default: message(L"Session failed · no change confirmed"); break;
    }
    return !control.pending;
}

Result recovery() {
    Writer w(2500);
    const auto result = restore(w);
    return result == Denied ? Open : result;
}

Result supervise(HANDLE game, DWORD seconds) {
    Handle ready(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle go(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle confirmed(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Handle child;
    if (!ready || !go || !confirmed || !launch(game, seconds,
        control.stop, ready, go, confirmed, child)) return Failed;
    HANDLE waits[] = {child, control.stop, ready};
    DWORD event = WaitForMultipleObjects(3, waits, FALSE, 15000);
    if (event == WAIT_OBJECT_0 + 2 && SetEvent(go)) {
        waits[2] = confirmed;
        event = WaitForMultipleObjects(3, waits, FALSE, 15000);
        if (event == WAIT_OBJECT_0 + 2) {
            control.active = true;
            message(L"Active · game priority confirmed at Above Normal");
            event = WaitForMultipleObjects(2, waits, FALSE, seconds * 1000 + 1000);
        }
    }
    control.active = false;
    message(L"Restoring priority…");
    if (event != WAIT_OBJECT_0) {
        SetEvent(control.stop);
        if (WaitForSingleObject(child, 10000) != WAIT_OBJECT_0) return Open;
    }
    // Recover only after the child exits and the writer lock is acquired.
    // An exit code cannot establish that the journal is clear or valid.
    DWORD code{};
    const auto status = GetExitCodeProcess(child, &code) && code >= Restored && code <= Blocked
        ? static_cast<Result>(code) : Failed;
    if (status == Conflict || status == Blocked || status == Invalid) return status;
    const auto rescued = recovery();
    if (rescued == Restored) return Rescue;
    return rescued == Nothing ? status : rescued;
}
} // namespace

int Dispatch(int argc, wchar_t** argv) {
    if (argc < 2 || wcscmp(argv[1], L"--session-guard")) return -1;
    uintptr_t seconds{};
    if (argc != Count + 3 || !number(argv[2], seconds) || !seconds || seconds > limitSeconds)
        return ERROR_INVALID_PARAMETER;
    HANDLE handles[Count]{};
    for (int i = 0; i < Count; ++i) {
        uintptr_t h{};
        DWORD flags{};
        if (!number(argv[i + 3], h) || !h || h >= UINTPTR_MAX - 16) return ERROR_INVALID_PARAMETER;
        handles[i] = reinterpret_cast<HANDLE>(h);
        if (!GetHandleInformation(handles[i], &flags) || !(flags & HANDLE_FLAG_INHERIT))
            return ERROR_INVALID_HANDLE;
        for (int j = 0; j < i; ++j) if (handles[j] == handles[i]) return ERROR_INVALID_PARAMETER;
    }
    try { return guard(handles, static_cast<DWORD>(seconds)); }
    catch (...) { return Open; }
}

bool Identify(HANDLE process, std::wstring& path) {
    Identity id{};
    path.clear();
    if (!identity(process, id)) return false;
    path = id.path;
    return true;
}

bool Busy() { return control.busy; }
bool Active() { return control.active; }
bool Pending() { return control.pending; }
std::wstring Status() {
    std::lock_guard<std::mutex> guard(control.lock);
    return control.status;
}

bool Recover() {
    if (Busy()) return false;
    if (control.worker.joinable()) control.worker.join();
    try { return report(recovery()); }
    catch (...) { return report(Open); }
}

bool Start(HANDLE game, DWORD seconds) {
    if (Busy() || Pending() || !seconds || seconds > limitSeconds) return false;
    if (control.worker.joinable()) control.worker.join();
    if (control.stop) control.stop.close();
    Handle g;
    control.stop.value = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!control.stop || !duplicate(game, g, readProcess, FALSE)) {
        report(Unverified);
        return false;
    }
    control.busy = true;
    try {
        message(L"Checking the target process…");
        control.worker = std::thread([gameHandle = std::move(g), seconds] {
            try { report(supervise(gameHandle, seconds)); }
            catch (...) { SetEvent(control.stop); control.active = false; report(Open); }
            control.busy = false;
        });
    } catch (...) {
        control.busy = false;
        report(Failed);
        return false;
    }
    return true;
}

void Stop() { if (Busy()) SetEvent(control.stop); }

void Shutdown() {
    Stop();
    if (control.worker.joinable()) control.worker.join();
    if (control.stop) control.stop.close();
}
} // namespace Session

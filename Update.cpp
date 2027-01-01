// Anonymous release checks, signed downloads and local replacement.
#include "Update.h"
#include "Modern.h"
#include "UpdateKey.h"
#include <winhttp.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <ctime>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "windowsapp.lib")
#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace Update {
namespace {
using Str = std::wstring;
using Bytes = std::vector<BYTE>;
using Version = std::array<unsigned, 3>;
namespace Json = winrt::Windows::Data::Json;
constexpr wchar_t Product[] = L"PerformanceMonitor-Windows";
constexpr wchar_t Api[] = L"/repos/Justin1337/PerformanceMonitor-Windows";
constexpr wchar_t Tag[] = L"v" LM_VERSION_W;
constexpr DWORD MaxExe = 64 * 1024 * 1024, MaxJson = 2 * 1024 * 1024;
#ifdef _WIN64
constexpr wchar_t Arch[] = L"x64";
constexpr WORD Machine = IMAGE_FILE_MACHINE_AMD64;
#else
constexpr wchar_t Arch[] = L"x86";
constexpr WORD Machine = IMAGE_FILE_MACHINE_I386;
#endif
constexpr char PublicKey[] = LM_RELEASE_KEY;
static_assert(LM_MAJOR <= 65535 && LM_MINOR <= 65535 && LM_PATCH <= 65535,
    "Version exceeds the VERSIONINFO range");

// Only verified bytes can enable installation.
enum class Phase { Checking, Queued, Current, Missing, Unconfigured, Manual, CheckingPackage,
    Downloading, Available, Starting, Failed };
struct Problem { Str text; Phase phase = Phase::Failed; };
void require(bool ok, const Str& message)
{
    if (!ok) throw Problem{message};
}

// Parse three 16-bit VERSIONINFO fields with no trailing text.
Version parse(const Str& tag)
{
    const Str bad = L"The release tag must use v1.2.3 format.";
    require(tag.size() >= 6 && tag.size() <= 18 && tag[0] == L'v', bad);
    Version v{};
    size_t i = 1;
    for (unsigned field = 0; field < v.size(); ++field) {
        size_t first = i;
        while (i < tag.size() && tag[i] >= L'0' && tag[i] <= L'9') {
            v[field] = v[field] * 10 + tag[i++] - L'0';
            require(v[field] <= 65535, bad);
        }
        require(first < i && (tag[first] != L'0' || i - first == 1), bad);
        if (field < 2) require(i < tag.size() && tag[i++] == L'.', bad);
    }
    require(i == tag.size(), bad);
    return v;
}

Str fileName(const Str& tag)
{
    return Str(Product) + L"-" + tag + L"-win-" + Arch + L".exe";
}

struct Asset {
    uint64_t id = 0;
    DWORD size = 0;
    Str digest;
};
struct Release {
    Str tag, notes;
    Asset exe, manifest, signature;
};

// Windows.Data.Json checks types. Bound numbers before integer conversion.
Release metadata(const Bytes& data)
{
    // Each check runs in a new apartment. Do not retain a factory between checks.
    const auto factory=winrt::try_get_activation_factory<Json::JsonObject,Json::IJsonObjectStatics>();
    require(bool(factory), L"Windows could not open the JSON reader.");
    auto root = factory.Parse(winrt::to_hstring(std::string_view(
        reinterpret_cast<const char*>(data.data()), data.size())));
    require(!root.GetNamedBoolean(L"draft") && !root.GetNamedBoolean(L"prerelease"),
        L"Only stable releases can be installed.");
    Release r;
    r.tag = root.GetNamedString(L"tag_name");
    if (parse(r.tag) <= parse(Tag)) return r;
    auto body = root.GetNamedValue(L"body", nullptr);
    if (body && body.ValueType() == Json::JsonValueType::String)
        r.notes = Str(body.GetString()).substr(0, 4096);
    Str name = fileName(r.tag);
    for (auto const& entry : root.GetNamedArray(L"assets")) {
        auto obj = entry.GetObject();
        Str n(obj.GetNamedString(L"name"));
        Asset* a = n == name ? &r.exe : n == name + L".manifest.txt" ? &r.manifest
            : n == name + L".sig" ? &r.signature : nullptr;
        if (!a) continue;
        require(!a->id && obj.GetNamedString(L"state") == L"uploaded",
            L"The release contains duplicate or incomplete files.");
        double id = obj.GetNamedNumber(L"id"), len = obj.GetNamedNumber(L"size");
        require(id > 0 && id < 9007199254740992. && std::floor(id) == id &&
            len > 0 && len <= (a == &r.exe ? MaxExe : 4096) && std::floor(len) == len,
            L"The release file ID or size is invalid.");
        a->id = static_cast<uint64_t>(id);
        a->size = static_cast<DWORD>(len);
        auto digest = obj.GetNamedValue(L"digest", nullptr);
        if (digest && digest.ValueType() != Json::JsonValueType::Null) {
            a->digest = digest.GetString();
            require(!a->digest.empty(), L"GitHub returned an empty checksum.");
        }
    }
    require(r.exe.id && r.manifest.id && r.signature.id &&
        r.exe.id != r.manifest.id && r.exe.id != r.signature.id && r.signature.id != r.manifest.id,
        L"This release is missing the package, manifest or signature for your PC.");
    return r;
}

struct CloseHandleOnce {
    void operator()(HANDLE h) const { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
using Handle = std::unique_ptr<void, CloseHandleOnce>;
using Web = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

Bytes sha(const Bytes& data)
{
    Bytes result(32);
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
        const_cast<BYTE*>(data.data()), static_cast<ULONG>(data.size()),
        result.data(), 32) == 0, L"Could not calculate the SHA-256 checksum.");
    return result;
}
Str hex(const Bytes& data)
{
    Str out;
    for (auto b : data) {
        constexpr wchar_t chars[] = L"0123456789abcdef";
        out += chars[b >> 4];
        out += chars[b & 15];
    }
    return out;
}

// Verify the exact manifest bytes using the built-in RSA key and SHA-256.
bool validSignature(const Bytes& document, const Bytes& signature)
{
    if (!PublicKey[0]) return false;
    Bytes blob(4096);
    DWORD size = static_cast<DWORD>(blob.size());
    if (!CryptStringToBinaryA(PublicKey, 0, CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
        blob.data(), &size, nullptr, nullptr) || size < sizeof(BCRYPT_RSAKEY_BLOB)) return false;
    BCRYPT_RSAKEY_BLOB head{};
    memcpy(&head, blob.data(), sizeof(head));
    if (head.Magic != BCRYPT_RSAPUBLIC_MAGIC || head.BitLength < 3072 ||
        head.BitLength > 8192 || head.BitLength / 8 != signature.size()) return false;
    auto hash = sha(document);
    BCRYPT_KEY_HANDLE key = nullptr;
    if (BCryptImportKeyPair(BCRYPT_RSA_ALG_HANDLE, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key,
        blob.data(), size, 0) != 0) return false;
    BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    auto status = BCryptVerifySignature(key, &padding, hash.data(), 32,
        const_cast<BYTE*>(signature.data()), static_cast<ULONG>(signature.size()),
        BCRYPT_PAD_PKCS1);
    BCryptDestroyKey(key);
    return status == 0;
}

// Fixed ASCII field order rejects duplicate or unrecognized data.
Bytes manifestBytes(const Str& tag, DWORD size, const Str& digest)
{
    Str text = Str(L"LM1\n") + Product + L"\n" + tag + L"\n" + Arch + L"\n" +
        fileName(tag) + L"\n" + std::to_wstring(size) + L"\n" + digest + L"\n";
    auto encoded = winrt::to_string(text);
    return Bytes(encoded.begin(), encoded.end());
}

Str verify(const Bytes& document, const Bytes& signature, const Str& tag, DWORD size)
{
    require(parse(tag) > parse(Tag) && validSignature(document, signature),
        L"The signature is invalid or the version cannot be installed.");
    require(document.size() >= 65, L"The package manifest is incomplete.");
    Str digest(document.end() - 65, document.end() - 1);
    require(digest.find_first_not_of(L"0123456789abcdef") == Str::npos &&
        document == manifestBytes(tag, size, digest), L"The signed manifest does not match this release.");
    return digest;
}

Str image()
{
    wchar_t path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    require(n && n < MAX_PATH, L"The installation path is unsupported.");
    return path;
}

// Reject redirected directories, reparse points and hard links.
void checkPath(const Str& path)
{
    const Str error = L"Choose a local folder without links or redirects.";
    require(path.size() < MAX_PATH && path.size() > 3 && path[1] == L':' && path[2] == L'\\' &&
        path.find(L':', 2) == Str::npos && GetDriveTypeW(path.substr(0, 3).c_str()) == DRIVE_FIXED, error);
    for (size_t i = 3; (i = path.find(L'\\', i)) != Str::npos; ++i) {
        DWORD flags = GetFileAttributesW(path.substr(0, i).c_str());
        require(flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY)
            && !(flags & FILE_ATTRIBUTE_REPARSE_POINT), error);
    }
}
Handle openRead(const Str& path, DWORD share = FILE_SHARE_READ)
{
    checkPath(path);
    Handle h(CreateFileW(path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    wchar_t finalPath[MAX_PATH+8]{};
    auto n = GetFinalPathNameByHandleW(h.get(), finalPath, MAX_PATH+8, FILE_NAME_NORMALIZED);
    require(n > 4 && n < MAX_PATH+8 && _wcsicmp(finalPath + 4, path.c_str()) == 0 &&
        GetFileInformationByHandle(h.get(), &info) && info.nNumberOfLinks == 1 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)),
        L"An update file is missing, locked or linked.");
    return h;
}
Bytes read(HANDLE h, DWORD limit = MaxExe)
{
    LARGE_INTEGER size{};
    require(GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart <= limit,
        L"The file size is invalid.");
    Bytes data(static_cast<size_t>(size.QuadPart));
    DWORD n = 0;
    require(ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &n, nullptr) &&
        n == data.size(), L"Could not read the entire file.");
    return data;
}
Bytes readFile(const Str& path, DWORD limit = MaxExe)
{
    auto h = openRead(path);
    return read(h.get(), limit);
}
void writeNew(const Str& path, const Bytes& data)
{
    checkPath(path);
    ULARGE_INTEGER available{};
    require(GetDiskFreeSpaceExW(path.substr(0, path.rfind(L'\\')).c_str(), &available, nullptr, nullptr)
        && available.QuadPart > data.size(), L"Free up disk space and try again.");
    Handle h(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    require(h.get() != INVALID_HANDLE_VALUE, L"Check write access and existing update files.");
    DWORD n = 0;
    bool ok = WriteFile(h.get(), data.data(), static_cast<DWORD>(data.size()), &n, nullptr)
        && n == data.size() && FlushFileBuffers(h.get());
    BOOL closed = CloseHandle(h.release());
    if (!ok || !closed) {
        DeleteFileW(path.c_str());
        throw Problem{L"Could not save the update."};
    }
}

Str cacheRoot()
{
    PWSTR local = nullptr;
    require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)),
        L"The local app folder is unavailable.");
    Str dir(local);
    CoTaskMemFree(local);
    dir += Str(L"\\MonitoringWidget-Update-") + Arch;
    checkPath(dir);
    require(CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS,
        L"The update folder is read-only.");
    checkPath(dir + L"\\check");
    return dir + L"\\";
}
Str randomName()
{
    Bytes id(12);
    require(BCryptGenRandom(nullptr, id.data(), static_cast<ULONG>(id.size()),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0, L"Could not create a temporary file name.");
    return hex(id);
}
void cacheFile(const Str& path, const Bytes& data)
{
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        require(readFile(path) == data, L"The cached file changed. Installation stopped.");
        return;
    }
    Str temp = path.substr(0, path.rfind(L'\\') + 1) + randomName() + L".part";
    writeNew(temp, data);
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw Problem{L"Could not store the package locally."};
    }
}

// Inspect resources without executing the locked download.
void validatePE(const Str& path, const Bytes& data, const Str& tag)
{
    const Str error = L"The package architecture, product or version does not match.";
    IMAGE_DOS_HEADER dos{};
    require(data.size() >= sizeof(dos), error);
    memcpy(&dos, data.data(), sizeof(dos));
    IMAGE_NT_HEADERS nt{};
    require(dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew > 0 &&
        static_cast<size_t>(dos.e_lfanew) + sizeof(nt) <= data.size(), error);
    memcpy(&nt, data.data() + dos.e_lfanew, sizeof(nt));
    require(nt.Signature == IMAGE_NT_SIGNATURE && nt.FileHeader.Machine == Machine &&
        !(nt.FileHeader.Characteristics & IMAGE_FILE_DLL), error);
    DWORD unused{};
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &unused);
    require(size && size < MaxJson, error);
    Bytes buffer(size);
    UINT count = 0;
    LPVOID p = nullptr;
    require(GetFileVersionInfoW(path.c_str(), 0, size, buffer.data()) &&
        VerQueryValueW(buffer.data(), L"\\", &p, &count) && count >= sizeof(VS_FIXEDFILEINFO), error);
    if (!p) throw Problem{error};
    VS_FIXEDFILEINFO info{};
    memcpy(&info,p,sizeof(info));
    auto v = parse(tag);
    require(info.dwSignature == VS_FFI_SIGNATURE && info.dwFileType == VFT_APP &&
        info.dwFileVersionMS == DWORD(MAKELONG(v[1], v[0])) && info.dwFileVersionLS == DWORD(MAKELONG(0, v[2])) &&
        info.dwProductVersionMS == info.dwFileVersionMS && info.dwProductVersionLS == info.dwFileVersionLS &&
        VerQueryValueW(buffer.data(), L"\\StringFileInfo\\040904B0\\ProductName", &p, &count) &&
        p && count == _countof(Product) && !wmemcmp(static_cast<wchar_t*>(p), Product, count), error);
}

// Only one worker. Read its final result after joining.
std::atomic<bool> cancel{}, finished{};
std::thread job;
std::mutex statusLock;
Str status, offered, etag;
Bytes cached;
// The WinHTTP worker owns the rate limit deadline.
ULONGLONG retryAt{};
bool pending{}, installing{}, approved{};
HWND dialog{}, textBox{}, installBtn{}, closeBtn{};
Handle child, ready, proceed, readyToSignal;
struct Presentation {
    Phase phase = Phase::Checking;
    Str version, notes;
    unsigned percent{};
    DWORD bytes{};
    unsigned long long revision{};
} presentation;
void report(Str message, Phase phase = Phase::Failed, unsigned percent = 0, const Release* release = nullptr)
{
    std::lock_guard<std::mutex> l(statusLock);
    if (!release && presentation.phase == phase && presentation.percent == percent && status == message) return;
    if (phase == Phase::Checking || phase == Phase::Queued) {
        presentation.version.clear();
        presentation.notes.clear();
        presentation.bytes = 0;
    }
    if (release) {
        presentation.version = release->tag;
        presentation.notes = release->notes;
        presentation.bytes = release->exe.size;
    }
    presentation.phase = phase;
    presentation.percent = percent;
    ++presentation.revision;
    status = std::move(message);
}
void checkStop() { require(!cancel, L"Canceled."); }

Str header(HINTERNET request, const wchar_t* name)
{
    Str result(8192,0);
    DWORD size = DWORD(result.size()*sizeof(wchar_t));
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CUSTOM, name, result.data(), &size, nullptr)) return {};
    result.resize(size / sizeof(wchar_t));
    return result;
}

bool redirect(const Str& url, Str& host, Str& path)
{
    size_t slash = url.find(L'/', 8);
    if (url.compare(0, 8, L"https://") || slash == Str::npos ||
        url.find_first_of(L"\r\n\\# \t") != Str::npos) return false;
    host = url.substr(8, slash - 8);
    path = url.substr(slash);
    return host == L"release-assets.githubusercontent.com" || host == L"objects.githubusercontent.com"
        || host == L"github-releases.githubusercontent.com";
}
void networkError()
{
    auto code = GetLastError();
    if (code == ERROR_WINHTTP_TIMEOUT) throw Problem{L"The connection timed out. Try again later."};
    if (code == ERROR_WINHTTP_SECURE_FAILURE) throw Problem{L"Windows could not verify the server certificate."};
    throw Problem{L"Check your network or proxy. Windows error " + std::to_wstring(code)};
}

Bytes receive(HINTERNET session, Str path, const Asset* asset = nullptr)
{
    Str host = L"api.github.com";
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    DWORD options = WINHTTP_FLAG_SECURE;
    const auto limit = asset ? asset->size : MaxJson;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        checkStop();
        Web connection(WinHttpConnect(session, host.c_str(), port, 0), WinHttpCloseHandle);
        if (!connection) networkError();
        Web req(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, options), WinHttpCloseHandle);
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        DWORD disable = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        if (!req || !WinHttpSetOption(req.get(), WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy))
            || !WinHttpSetOption(req.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable))) networkError();
        Str heads = L"X-GitHub-Api-Version: 2022-11-28\r\nAccept: ";
        heads += asset ? L"application/octet-stream\r\n" : L"application/vnd.github+json\r\n";
        if (!asset && !etag.empty()) heads += L"If-None-Match: " + etag + L"\r\n";
        if (!WinHttpSendRequest(req.get(), heads.c_str(), DWORD(heads.size()), nullptr, 0, 0, 0) ||
            !WinHttpReceiveResponse(req.get(), nullptr)) networkError();
        DWORD code{}, cb = sizeof(code);
        if (!WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            nullptr, &code, &cb, nullptr)) networkError();
        if (code == 304 && !asset) {
            if (!cached.empty() && !etag.empty()) return cached;
            require(!attempt, L"The cached release information is unavailable.");
            etag.clear();
            continue;
        }
        if (asset && (code == 302 || code == 301 || code == 307 || code == 308)) {
            require(redirect(header(req.get(), L"Location"), host, path), L"Blocked an untrusted download redirect.");
            continue;
        }
        if (code == 404) throw Problem{asset ? L"The release file is no longer available." :
            L"No public release was found. The project may still be private.", Phase::Missing};
        if (code == 401) throw Problem{L"GitHub requires authentication for this project (401)."};
        if (code == 403 || code == 429) {
            auto wait = header(req.get(), L"Retry-After");
            auto reset = header(req.get(), L"X-RateLimit-Reset");
            auto seconds = [](const Str& s) -> uint64_t {
                if (s.empty() || s.size() > 10 || s.find_first_not_of(L"0123456789") != Str::npos) return 0;
                return _wcstoui64(s.c_str(), nullptr, 10);
            };
            const auto now = static_cast<uint64_t>(std::time(nullptr));
            const auto until = seconds(reset);
            auto pause = seconds(wait);
            if (!pause) pause = until > now ? until - now : 60;
            retryAt = GetTickCount64() + pause * 1000;
            throw Problem{L"GitHub rate limit (HTTP " + std::to_wstring(code) + L"). " +
                L"Try again in " + std::to_wstring(pause) + L" s."};
        }
        require(code == 200, L"The server returned HTTP " + std::to_wstring(code));
        Bytes data;
        auto start = GetTickCount64();
        Bytes block(32768);
        for (;;) {
            checkStop();
            require(GetTickCount64() - start < 120000, L"The download timed out. Try again later.");
            DWORD count{};
            if (!WinHttpReadData(req.get(), block.data(), DWORD(block.size()), &count)) networkError();
            if (!count) break;
            require(data.size() + count <= limit, L"The download exceeds the expected file size.");
            data.insert(data.end(), block.begin(), block.begin() + count);
            if (asset && limit > 4096) {
                auto progress = static_cast<unsigned>(data.size() * 100ULL / limit);
                report(std::to_wstring(progress) + L"% downloaded", Phase::Downloading, progress);
            }
        }
        if (asset) {
            require(data.size() == limit, L"The download ended early. Try again.");
            require(asset->digest.empty() || L"sha256:" + hex(sha(data)) == asset->digest,
                L"The file does not match the GitHub checksum.");
        } else {
            auto tag = header(req.get(), L"ETag");
            if (tag.find_first_of(L"\r\n") == Str::npos) { cached = data; etag = tag; }
        }
        return data;
    }
    throw Problem{L"Too many download redirects."};
}

void check()
{
    auto now = GetTickCount64();
    if (now < retryAt) throw Problem{L"GitHub rate limit. Try again in " +
        std::to_wstring((retryAt - now + 999) / 1000) + L" s."};
    Web web(WinHttpOpen(L"PerformanceMonitor-Windows/" LM_VERSION_W,
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!web || !WinHttpSetTimeouts(web.get(), 3000, 3000, 3000, 4000)) networkError();
    auto r = metadata(receive(web.get(), Str(Api) + L"/releases/latest"));
    if (parse(r.tag) <= parse(Tag)) {
        report(L"Up to date", Phase::Current, 0, &r);
        return;
    }
    // A missing release key disables every asset request and installation.
    if (!PublicKey[0]) {
        report(L"This build has no release key. Install a trusted build manually.", Phase::Unconfigured, 0, &r);
        return;
    }
    report(L"Verifying the signed manifest.", Phase::CheckingPackage, 0, &r);
    auto get = [&](const Asset& a) {
        return receive(web.get(), Str(Api) + L"/releases/assets/" + std::to_wstring(a.id), &a);
    };
    auto manifest = get(r.manifest);
    auto sig = get(r.signature);
    Str digest = verify(manifest, sig, r.tag, r.exe.size);
    require(r.exe.digest.empty() || r.exe.digest == L"sha256:" + digest, L"The GitHub checksum differs from the signed manifest.");
    checkStop();
    Str path = cacheRoot() + fileName(r.tag);
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        auto body = get(r.exe);
        require(hex(sha(body)) == digest, L"The SHA-256 checksum does not match.");
        cacheFile(path, body);
    }
    auto file = openRead(path);
    auto bytes = read(file.get());
    require(bytes.size() == r.exe.size && hex(sha(bytes)) == digest, L"The cached package failed verification.");
    validatePE(path, bytes, r.tag);
    cacheFile(path + L".manifest.txt", manifest);
    cacheFile(path + L".sig", sig);
    checkStop();
    offered = r.tag;
    report(L"Available " + r.tag, Phase::Available, 100, &r);
}
void worker()
{
    try {
        winrt::init_apartment();
        struct Uninit { ~Uninit() { winrt::uninit_apartment(); } } uninit;
        check();
    }
    catch (const Problem& e) { report(e.text,e.phase); }
    catch (...) { report(L"Could not read or verify the release information."); }
    finished = true;
}

// Writable installations use a byte-identical helper next to the running installation.
// A versioned name avoids overwriting an older helper.
constexpr wchar_t suffix[] = L".lm-update-" LM_VERSION_W L".exe";
Str lockName(const Str& path)
{
    Str normalized = path;
    CharUpperBuffW(normalized.data(), static_cast<DWORD>(normalized.size()));
    auto utf8 = winrt::to_string(normalized);
    return L"Global\\PerformanceMonitor.Update." + hex(sha(Bytes(utf8.begin(), utf8.end())));
}
Str number(HANDLE h) { return std::to_wstring(reinterpret_cast<uintptr_t>(h)); }
HANDLE inherited(const wchar_t* arg)
{
    wchar_t* end = nullptr;
    auto h = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(arg, &end, 10)));
    DWORD flags{};
    require(h && end && !*end && number(h) == arg && GetHandleInformation(h, &flags) &&
        (flags & HANDLE_FLAG_INHERIT), L"The update handoff is invalid.");
    return h;
}
Handle event()
{
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    Handle h(CreateEventW(&sa, TRUE, FALSE, nullptr));
    require(bool(h), L"Windows could not create the update event.");
    return h;
}
Handle launch(const Str& path, const Str& args, std::vector<HANDLE> handles)
{
    SIZE_T size{};
    if (InitializeProcThreadAttributeList(nullptr, 1, 0, &size) || GetLastError()!=ERROR_INSUFFICIENT_BUFFER || !size)
        throw Problem{L"Windows could not prepare the update process."};
    Bytes buffer(size);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!list || !InitializeProcThreadAttributeList(list, 1, 0, &size)) throw Problem{L"The startup options are invalid."};
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    Str cmd = L"\"" + path + L"\" " + args;
    BOOL ok = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(),
        handles.size() * sizeof(HANDLE), nullptr, nullptr) &&
        CreateProcessW(path.c_str(), cmd.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
            nullptr, nullptr, &si.StartupInfo, &process);
    DeleteProcThreadAttributeList(list);
    if (!ok) throw Problem{L"Restart failed."};
    if (process.hThread) CloseHandle(process.hThread);
    return Handle(process.hProcess);
}
void inform(const Str& message)
{
    MessageBoxW(nullptr, message.c_str(), L"Update", MB_OK | MB_ICONWARNING);
}
// Privileged updates are restricted to the running image under Program Files.
// Neither a destination path nor a command to run crosses the UAC boundary.
bool protectedInstall(const Str& path)
{
    for (const auto* folder : {&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86, &FOLDERID_ProgramFilesX64}) {
        PWSTR root{};
        if (FAILED(SHGetKnownFolderPath(*folder, KF_FLAG_DONT_VERIFY, nullptr, &root))) continue;
        const Str prefix = Str(root) + L"\\";
        CoTaskMemFree(root);
        if (!_wcsnicmp(path.c_str(), prefix.c_str(), prefix.size())) return true;
    }
    return false;
}

bool elevated()
{
    HANDLE raw{};
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw) != FALSE, L"Cannot check update permissions.");
    Handle token(raw);
    TOKEN_ELEVATION level{};
    DWORD size{};
    require(GetTokenInformation(raw, TokenElevation, &level, sizeof level, &size) != FALSE,
        L"Cannot check update permissions.");
    return level.TokenIsElevated != 0;
}

// ShellExecuteEx cannot pass the widget's inherited handles through UAC.
// Each update has a fresh session-local channel containing only event signals.
struct Signals {
    enum Index { Staged, Consent, Launch, Started, Exited, Count };
    Handle events[Count];
    HANDLE operator[](Index i) const { return events[i].get(); }
    Signals(const Str& id, bool create)
    {
        const Str error = L"Could not connect the update processes.";
        require(id.size()==24 && id.find_first_not_of(L"0123456789abcdef")==Str::npos, error);
        for (int i=0; i<Count; ++i) {
            const Str name=L"Local\\PerformanceMonitor.Install."+id+L"."+std::to_wstring(i);
            if (create) {
                HANDLE h=CreateEventW(nullptr,FALSE,FALSE,name.c_str());
                const auto code=GetLastError();
                events[i].reset(h);
                require(h && code!=ERROR_ALREADY_EXISTS,error);
            } else {
                const DWORD access = i==Staged || i==Launch ? EVENT_MODIFY_STATE : SYNCHRONIZE;
                events[i].reset(OpenEventW(access,FALSE,name.c_str()));
                require(bool(events[i]),error);
            }
        }
    }
};

void prepare()
{
    Str target = image(), helper = target + suffix;
    auto own = readFile(target);
    validatePE(target, own, Tag);
    const bool privileged=protectedInstall(target);
    require(!privileged || !elevated(), L"Restart the widget as a standard user before installing.");
    Handle trusted;
    if (!privileged) {
        if (GetFileAttributesW(helper.c_str()) == INVALID_FILE_ATTRIBUTES) writeNew(helper, own);
        trusted = openRead(helper);
        require(read(trusted.get()) == own, L"A different update helper already exists. Check it before retrying.");
    }
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, TRUE, GetCurrentProcessId()));
    require(bool(parent), L"Windows could not identify the running app.");
    ready = event();
    proceed = event();
    const Str mode = privileged ? L"--update-relay " : L"--updater ";
    child = launch(privileged ? target : helper, mode + number(parent.get()) + L" " + number(ready.get()) + L" " +
        number(proceed.get()) + L" " + offered, {parent.get(), ready.get(), proceed.get()});
}

// Wait for AppInit or process exit. Never replace a live image on timeout.
bool restart(const Str& target)
{
    try {
        auto signal = event();
        auto process = launch(target, L"--update-ready " + number(signal.get()), {signal.get()});
        HANDLE pair[] = {signal.get(), process.get()};
        auto result = WaitForMultipleObjects(2, pair, FALSE, 30000);
        if (result == WAIT_OBJECT_0) return true;
        require(result == WAIT_OBJECT_0 + 1 || WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0,
            L"The new version is not responding. The backup and recovery log are available for repair.");
        return false;
    } catch (const Problem& e) {
        if (e.text == L"Restart failed.") return false;
        throw;
    }
}
// The original user starts both the new widget and any restored version.
// Only the installed executable can request the privileged file exchange.
int relay(HANDLE parent, HANDLE staged, HANDLE consent, const Str& tag)
{
    const Str target=image();
    require(!elevated() && protectedInstall(target) && parse(tag)>parse(Tag), L"Invalid install request.");
    wchar_t current[MAX_PATH]{};
    DWORD size=MAX_PATH;
    require(QueryFullProcessImageNameW(parent,0,current,&size) && target==current &&
        WaitForSingleObject(parent,0)==WAIT_TIMEOUT, L"The widget is no longer available.");
    validatePE(target,readFile(target),Tag);
    // Give the restarted standard-user widget access to the install lock.
    Handle gate(CreateEventW(nullptr,TRUE,FALSE,lockName(target).c_str()));
    require(gate && GetLastError()!=ERROR_ALREADY_EXISTS,L"Another update is in progress.");
    const auto id=randomName();
    Signals channel(id,true);
    const auto args=L"--update-admin "+std::to_wstring(GetProcessId(parent))+L" "+id+L" "+tag;
    const auto dir=target.substr(0,target.rfind(L'\\'));
    SHELLEXECUTEINFOW info{};
    info.cbSize=sizeof info;
    info.fMask=SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb=L"runas";
    info.lpFile=target.c_str();
    info.lpParameters=args.c_str();
    info.lpDirectory=dir.c_str();
    info.nShow=SW_HIDE;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    const BOOL started=ShellExecuteExW(&info);
    const auto error=GetLastError();
    if (SUCCEEDED(com)) CoUninitialize();
    if (!started) return error==ERROR_CANCELLED ? ERROR_CANCELLED : ERROR_ACCESS_DENIED;
    Handle installer(info.hProcess);
    require(bool(installer),L"Windows did not start the installer.");
    HANDLE wait[]={installer.get(),channel[Signals::Staged]};
    auto state=WaitForMultipleObjects(2,wait,FALSE,60000);
    if (state==WAIT_OBJECT_0+1) {
        require(SetEvent(staged)!=FALSE,L"Cannot notify the widget.");
        HANDLE approval[]={installer.get(),consent,parent};
        state=WaitForMultipleObjects(3,approval,FALSE,30000);
        if (state==WAIT_OBJECT_0+1) {
            require(SetEvent(channel[Signals::Consent])!=FALSE,L"Installation was interrupted.");
            wait[1]=channel[Signals::Launch];
            // One launch for the new version, one more only for a verified rollback.
            for (int attempts=0; attempts<2; ++attempts) {
                state=WaitForMultipleObjects(2,wait,FALSE,90000);
                if (state!=WAIT_OBJECT_0+1) break;
                require(WaitForSingleObject(parent,0)==WAIT_OBJECT_0,L"The widget is still running.");
                const bool ok=restart(target);
                require(SetEvent(channel[ok ? Signals::Started : Signals::Exited])!=FALSE,L"Cannot confirm startup.");
                if (ok || attempts==1) return ok ? ERROR_SUCCESS : ERROR_APP_INIT_FAILURE;
            }
        }
    }
    DWORD code{};
    return state==WAIT_OBJECT_0 && GetExitCodeProcess(installer.get(),&code) ? int(code) : ERROR_CANCELLED;
}

Handle widgetProcess(const Str& pid)
{
    const DWORD value=wcstoul(pid.c_str(),nullptr,10);
    const Str error=L"Run the update with the same Windows account.";
    require(value && std::to_wstring(value)==pid,error);
    Handle parent(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,FALSE,value));
    DWORD a{},b{};
    require(parent && ProcessIdToSessionId(value,&a) && ProcessIdToSessionId(GetCurrentProcessId(),&b) &&
        a==b,error);
    auto user=[&](HANDLE process) {
        HANDLE raw{};
        require(OpenProcessToken(process,TOKEN_QUERY,&raw)!=FALSE,error);
        Handle token(raw);
        Bytes data(sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE);
        DWORD bytes{};
        require(GetTokenInformation(raw,TokenUser,data.data(),DWORD(data.size()),&bytes)!=FALSE,error);
        return data;
    };
    auto owner=user(parent.get()),self=user(GetCurrentProcess());
    require(EqualSid(reinterpret_cast<TOKEN_USER*>(owner.data())->User.Sid,
        reinterpret_cast<TOKEN_USER*>(self.data())->User.Sid)!=FALSE,error);
    return parent;
}

bool startWidget(const Str& target, const Signals* signals)
{
    if (!signals) return restart(target);
    const auto& channel=*signals;
    HANDLE result[]={channel[Signals::Started],channel[Signals::Exited]};
    require(SetEvent(channel[Signals::Launch])!=FALSE,L"Cannot contact the restart helper.");
    const auto state=WaitForMultipleObjects(2,result,FALSE,45000);
    require(state==WAIT_OBJECT_0 || state==WAIT_OBJECT_0+1,
        L"Startup was not confirmed. Check the widget and the backup before retrying.");
    return state==WAIT_OBJECT_0;
}

int helper(HANDLE parent, HANDLE staged, HANDLE consent, const Str& tag, const Signals* signals=nullptr)
{
    Str path = image();
    if (signals) {
        require(elevated() && protectedInstall(path), L"Invalid administrator update request.");
    } else {
        require(path.size() > wcslen(suffix) && path.substr(path.size() - wcslen(suffix)) == suffix,
            L"Unrecognized update helper.");
    }
    const Str target = signals ? path : path.substr(0, path.size() - wcslen(suffix));
    wchar_t name[MAX_PATH]{};
    DWORD n = MAX_PATH;
    require(QueryFullProcessImageNameW(parent, 0, name, &n) && target == name &&
        WaitForSingleObject(parent, 0) == WAIT_TIMEOUT && parse(tag) > parse(Tag), L"Invalid update request.");
    const auto key=lockName(target);
    Handle gate(signals ? OpenEventW(SYNCHRONIZE,FALSE,key.c_str()) :
        CreateEventW(nullptr,TRUE,FALSE,key.c_str()));
    require(gate && (signals || GetLastError()!=ERROR_ALREADY_EXISTS),L"Another update is in progress.");
    // The old image remains mapped by the privileged installer during replacement.
    const Str backup = target + (signals ? L".lm-backup-" LM_VERSION_W : L".lm-backup");
    const Str journal = target + L".lm-journal", next = target + L".lm-next";
    require(GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(journal.c_str()) == INVALID_FILE_ATTRIBUTES, L"Resolve the previous update before installing another.");
    auto original = readFile(target);
    validatePE(target,original,Tag);
    require(original == readFile(path), L"The update helper does not match this app.");
    Str cache = cacheRoot() + fileName(tag);
    auto body = readFile(cache);
    Str expected = verify(readFile(cache + L".manifest.txt", 4096), readFile(cache + L".sig", 4096),
        tag, DWORD(body.size()));
    require(hex(sha(body)) == expected, L"The package changed after verification.");
    // Reuse a leftover stage only if it matches the freshly verified package.
    // Unknown files remain untouched. Preserve recovery data after journaling.
    struct Stage {
        const Str& file;
        bool owned{};
        ~Stage() { if (owned) DeleteFileW(file.c_str()); }
    } stage{next};
    if (GetFileAttributesW(next.c_str())==INVALID_FILE_ATTRIBUTES) {
        writeNew(next, body);
        stage.owned=true;
    }
    auto nextLock = openRead(next);
    require(read(nextLock.get())==body,L"Another update file is already staged.");
    stage.owned=true;
    validatePE(next, body, tag);
    require(SetEvent(staged) != FALSE, L"The update handoff was interrupted.");
    // The widget may exit before the relay forwards its approval.
    HANDLE pair[] = {consent, parent};
    const auto approval=signals ? WaitForSingleObject(consent,35000) :
        WaitForMultipleObjects(2,pair,FALSE,30000);
    if (approval!=WAIT_OBJECT_0 || WaitForSingleObject(parent,30000)!=WAIT_OBJECT_0)
        return ERROR_CANCELLED;
    try {
        DWORD code{};
        require(GetExitCodeProcess(parent, &code) && !code, L"The widget did not close normally.");
        auto line = winrt::to_string(L"LM1\n" + hex(sha(original)) + L"\n" + expected + L"\n" + tag + L"\n");
        const Bytes record(line.begin(), line.end());
        writeNew(journal, record);
        stage.owned=false;
        auto finish = [&] {
            require(readFile(journal,4096) == record && DeleteFileW(journal.c_str()),
                L"The widget restarted, but the recovery log could not be cleared.");
        };
        LARGE_INTEGER start{};
        require(SetFilePointerEx(nextLock.get(),start,nullptr,FILE_BEGIN) &&
            readFile(target) == original && read(nextLock.get()) == body &&
            GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES, L"The installation files changed.");
        nextLock.reset();
        if (!ReplaceFileW(target.c_str(), next.c_str(), backup.c_str(), 0, nullptr, nullptr)) {
            // A sharing violation can leave both images untouched. Never guess after a partial exchange.
            auto previous = openRead(target);
            require(read(previous.get()) == original && readFile(next) == body &&
                GetFileAttributesW(backup.c_str()) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND &&
                readFile(journal,4096) == record, L"Windows blocked the update. Check the installation folder and backup.");
            require(startWidget(target,signals), L"The previous version is unchanged. Launch it manually.");
            // A locked, verified stage is reusable. It must not leave the journal blocking a retry.
            require(readFile(next) == body, L"The staged file changed during restart.");
            const bool removed = DeleteFileW(next.c_str()) != FALSE;
            finish();
            inform(removed ? L"Windows blocked the update. The previous version restarted. Close any apps using the file and retry."
                : L"The previous version restarted. Close any apps using the staged file and retry.\n" + next);
            return ERROR_RETRY;
        }
        auto installed = openRead(target);
        require(read(installed.get()) == body && readFile(backup) == original, L"Could not verify the installed version.");
        if (!startWidget(target,signals)) {
            installed.reset();
            require(readFile(backup) == original && readFile(target) == body &&
                (signals ? MoveFileExW(backup.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) :
                           ReplaceFileW(target.c_str(), backup.c_str(), nullptr, 0, nullptr, nullptr)),
                L"Windows blocked recovery. Check the backup before restoring it.");
            auto restored = openRead(target);
            require(read(restored.get()) == original, L"Could not verify the restored version.");
            require(startWidget(target,signals), L"Previous version restored. Launch it manually.");
            finish();
            inform(L"The new version could not start. The previous version has been restored.");
            return ERROR_RETRY;
        }
        require(readFile(backup) == original && (signals || DeleteFileW(backup.c_str())),
            L"The update started, but the backup needs attention.");
        finish();
        return 0;
    } catch (const Problem& p) {
        inform(p.text + L"\nBackup (if available)  " + backup + L"\nRecovery log  " + journal);
        return ERROR_WRITE_FAULT;
    }
}

// The window thread owns all controls. The worker publishes snapshots.
struct DialogView {
    HWND owner{}, title{}, releases{}, notes{}, hover{};
    HFONT heading{}, body{}, label{}, semibold{};
    HBRUSH background{}, surface{};
    int dpi = 96, cardY{}, footerY{}, width{};
    bool contrast{}, dark{}, blocked{}, canInstall{}, working{}, moving{};
    COLORREF canvas{}, panel{}, ink{}, muted{}, border{}, accent{}, button{}, buttonInk{}, footer{};
    Presentation data;
    Str headline, detail;
} ui;

int px(int n) { return MulDiv(n,ui.dpi,96); }
COLORREF blend(COLORREF a, COLORREF b, int percent)
{
    auto mix = [=](int left, int right) { return (left*(100-percent)+right*percent)/100; };
    return RGB(mix(GetRValue(a),GetRValue(b)), mix(GetGValue(a),GetGValue(b)), mix(GetBValue(a),GetBValue(b)));
}
Gdiplus::Color color(COLORREF c) { return Gdiplus::Color(GetRValue(c),GetGValue(c),GetBValue(c)); }

void freeDrawing()
{
    for (auto item : {ui.heading,ui.label,ui.semibold,ui.body}) if (item) DeleteObject(item);
    if (ui.background) DeleteObject(ui.background);
    if (ui.surface) DeleteObject(ui.surface);
    ui.heading = ui.label = ui.semibold = ui.body = nullptr;
    ui.background = ui.surface = nullptr;
}

void accentColors()
{
    ui.accent = ui.contrast ? GetSysColor(COLOR_HIGHLIGHT) : Modern::accentColor(ui.dark);
    ui.button = ui.contrast ? ui.accent : Modern::buttonColor(ui.dark);
    ui.buttonInk = ui.contrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : Modern::buttonInk(ui.button);
}

// Follow Windows colors and preserve high contrast.
void appearance()
{
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof hc;
    ui.contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof hc,&hc,0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
    ui.dark = !ui.contrast && Modern::darkMode();
    auto theme = [](int system, COLORREF day, COLORREF night) {
        return ui.contrast ? GetSysColor(system) : ui.dark ? night : day;
    };
    ui.canvas = theme(COLOR_WINDOW,RGB(243,243,243),RGB(32,32,32));
    ui.panel = theme(COLOR_WINDOW,RGB(255,255,255),RGB(43,43,43));
    ui.footer = theme(COLOR_WINDOW,RGB(249,249,249),RGB(39,39,39));
    ui.ink = theme(COLOR_WINDOWTEXT,RGB(26,26,26),RGB(245,245,245));
    ui.muted = theme(COLOR_WINDOWTEXT,RGB(95,95,95),RGB(200,200,200));
    ui.border = theme(COLOR_WINDOWTEXT,RGB(222,222,222),RGB(63,63,63));
    accentColors();
    // Unsupported DWM attributes leave the system frame unchanged.
    BOOL dark = ui.dark;
    if (FAILED(DwmSetWindowAttribute(dialog,20,&dark,sizeof dark)))
        DwmSetWindowAttribute(dialog,19,&dark,sizeof dark);
    DWORD rounded = 2;
    DwmSetWindowAttribute(dialog,33,&rounded,sizeof rounded);
    auto font = [](int height, int weight) {
        return CreateFontW(-px(height),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    };
    freeDrawing();
    ui.background = CreateSolidBrush(ui.canvas);
    ui.surface = CreateSolidBrush(ui.panel);
    ui.heading = font(20,FW_SEMIBOLD);
    ui.semibold = font(14,FW_SEMIBOLD);
    ui.body = font(14,FW_NORMAL);
    ui.label = font(12,FW_NORMAL);
    for (HWND h : {ui.title,textBox,ui.notes,installBtn,closeBtn,ui.releases})
        SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(h==ui.title ? ui.heading : ui.body),FALSE);
}

// Layout units are DIPs. Fall back to device DPI on older Windows builds.
template<typename T> T userProc(const char* name)
{
    auto address = GetProcAddress(GetModuleHandleW(L"user32.dll"),name);
    T proc{};
    static_assert(sizeof(proc)==sizeof(address));
    memcpy(&proc,&address,sizeof proc);
    return proc;
}
int scaleOf(HWND h)
{
    static auto dpi = userProc<UINT(WINAPI*)(HWND)>("GetDpiForWindow");
    if (dpi) { auto n = dpi(h); if (n) return static_cast<int>(n); }
    HDC dc = GetDC(h);
    int n = dc ? GetDeviceCaps(dc,LOGPIXELSX) : 96;
    if (dc) ReleaseDC(h,dc);
    return n > 0 ? n : 96;
}

bool linkVisible() { return ui.data.phase == Phase::Missing || ui.data.phase == Phase::Unconfigured; }
bool installVisible() { return ui.data.phase==Phase::Available || ui.data.phase==Phase::Manual; }
bool notesVisible() { return !ui.data.notes.empty() && (ui.data.phase == Phase::Available || ui.data.phase == Phase::Unconfigured); }
bool primaryVisible() { return installVisible() || linkVisible(); }
bool progressVisible() { return ui.data.phase == Phase::Downloading; }

void arrange(bool nearOwner, const RECT* suggested = nullptr)
{
    if (ui.moving || !dialog) return;
    ui.moving = true;
    RECT anchor{};
    if (suggested) anchor = *suggested;
    else GetWindowRect(nearOwner ? ui.owner : dialog,&anchor);
    MONITORINFO screen{};
    screen.cbSize = sizeof screen;
    if (!GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&screen)) {
        ui.moving = false;
        return;
    }
    RECT frame{};
    auto style = DWORD(GetWindowLongPtrW(dialog,GWL_STYLE));
    auto ex = DWORD(GetWindowLongPtrW(dialog,GWL_EXSTYLE));
    static auto adjust = userProc<BOOL(WINAPI*)(LPRECT,DWORD,BOOL,DWORD,UINT)>("AdjustWindowRectExForDpi");
    if (!adjust || !adjust(&frame,style,FALSE,ex,ui.dpi)) AdjustWindowRectEx(&frame,style,FALSE,ex);
    const auto& work = screen.rcWork;
    const int fw = frame.right-frame.left, fh = frame.bottom-frame.top;
    const int margin = px(24), left = px(84);
    ui.width = (std::min)(px(456),int(work.right-work.left)-fw);
    int inner = (std::max)(1,ui.width-left-margin);
    RECT measure{0,0,inner,0};
    HDC dc = GetDC(dialog);
    if (dc) {
        auto old = SelectObject(dc,ui.body);
        DrawTextW(dc,ui.detail.c_str(),-1,&measure,DT_CALCRECT|DT_WORDBREAK|DT_NOPREFIX);
        SelectObject(dc,old);
        ReleaseDC(dialog,dc);
    }
    int detailHeight = (std::max)(px(36),int(measure.bottom)+px(3));
    ui.cardY = px(72)+detailHeight+(progressVisible()? px(12):0);
    int maxClient = work.bottom-work.top-fh;
    int base = ui.cardY + px(64+20);
    int extra = notesVisible() ? (std::min)(px(154),(std::max)(0,maxClient-base-px(66))) : 0;
    ui.footerY = base + extra;
    int width = ui.width+fw, height = ui.footerY+px(66)+fh;
    int x=anchor.left, y=anchor.top;
    if (nearOwner) {
        const int space = px(12);
        if (anchor.right+space+width <= work.right) x = anchor.right+space;
        else if (anchor.left-space-width >= work.left) x = anchor.left-space-width;
        else {
            x = (anchor.left+anchor.right-width)/2;
            y = anchor.bottom+space+height <= work.bottom ? anchor.bottom+space : anchor.top-space-height;
        }
    }
    x = std::clamp(x,int(work.left),(std::max)(int(work.left),int(work.right)-width));
    y = std::clamp(y,int(work.top),(std::max)(int(work.top),int(work.bottom)-height));
    SetWindowPos(dialog,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    auto place = [](HWND h,int a,int b,int w,int heightPx,bool show=true) {
        SetWindowPos(h,nullptr,a,b,w,heightPx,SWP_NOZORDER|SWP_NOACTIVATE|(show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
    };
    place(ui.title,left,px(20),inner,px(29));
    place(textBox,left,px(52),inner,detailHeight);
    const int right = ui.width-margin;
    const int button = px(98);
    const int yButton = ui.footerY+px(16);
    place(installBtn,right-button,yButton,button,px(34),installVisible());
    place(ui.releases,right-button,yButton,button,px(34),linkVisible());
    place(closeBtn,right-button-(primaryVisible()?button+px(8):0),yButton,button,px(34));
    place(ui.notes,margin+px(12),base+px(35),ui.width-2*margin-px(24),(std::max)(1,extra-px(64)),extra>=px(88));
    ui.moving = false;
    RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

// Render native controls and status glyphs with the app's GDI+ instance.
void panel(HDC dc, RECT r, COLORREF fill, COLORREF edge, int radius)
{
    using namespace Gdiplus;
    const int w = r.right-r.left, h = r.bottom-r.top;
    if (w<2 || h<2) return;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    GraphicsPath path;
    int d = (std::min)(px(radius)*2,(std::min)(w-1,h-1));
    path.AddArc(r.left,r.top,d,d,180,90);
    path.AddArc(r.right-1-d,r.top,d,d,270,90);
    path.AddArc(r.right-1-d,r.bottom-1-d,d,d,0,90);
    path.AddArc(r.left,r.bottom-1-d,d,d,90,90);
    path.CloseFigure();
    SolidBrush brush(color(fill));
    Pen pen(color(edge),1.f);
    g.FillPath(&brush,&path);
    g.DrawPath(&pen,&path);
}
void symbol(HDC dc)
{
    using namespace Gdiplus;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(REAL(px(24)),REAL(px(24)));
    g.ScaleTransform(ui.dpi/96.f,ui.dpi/96.f);
    auto phase = ui.data.phase;
    auto accent = ui.accent;
    if (phase==Phase::Failed && !ui.contrast) accent=ui.dark?RGB(255,166,153):RGB(178,52,36);
    SolidBrush disc(color(ui.contrast?ui.panel:blend(ui.canvas,accent,ui.dark?16:10)));
    g.FillEllipse(&disc,0,0,46,46);
    Pen stroke(color(ui.contrast ? ui.ink : accent),2.f);
    stroke.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    stroke.SetLineJoin(LineJoinRound);
    auto line = [&](int x,int y,int x2,int y2){g.DrawLine(&stroke,x,y,x2,y2);};
    if (phase==Phase::Current) {
        g.DrawEllipse(&stroke,12,12,22,22);
        line(18,23,22,27); line(22,27,29,19);
    } else if (phase==Phase::Missing || phase==Phase::Failed) {
        g.DrawEllipse(&stroke,12,12,22,22);
        bool warning = phase==Phase::Failed;
        line(23,warning?17:22,23,warning?24:29);
        line(23,warning?28:17,23,warning?29:18);
    } else if (phase==Phase::Unconfigured || phase==Phase::Manual) {
        g.DrawArc(&stroke,17,11,12,12,180,180);
        line(17,17,17,20); line(29,17,29,20);
        g.DrawRectangle(&stroke,14,20,18,13); line(23,25,23,28);
    } else if (phase==Phase::Queued) {
        g.DrawEllipse(&stroke,12,12,22,22); line(23,16,23,23); line(23,23,28,26);
    } else if (phase==Phase::Available || phase==Phase::Downloading) {
        line(23,12,23,27); line(17,21,23,27); line(23,27,29,21);
        line(13,28,13,33); line(13,33,33,33); line(33,33,33,28);
    } else {
        g.DrawArc(&stroke,12,12,22,22,192,137); g.DrawArc(&stroke,12,12,22,22,12,137);
        line(33,12,33,18); line(33,18,27,18); line(13,34,13,28); line(13,28,19,28);
    }
}
void fillRect(HDC dc, RECT r, COLORREF c)
{
    SetDCBrushColor(dc,c);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void label(HDC dc, const wchar_t* text, HFONT font, COLORREF ink, RECT rect, UINT flags = DT_LEFT)
{
    auto old = SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,ink);
    DrawTextW(dc,text,-1,&rect,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|flags);
    SelectObject(dc,old);
}
void paint(HDC dc, RECT bounds)
{
    fillRect(dc,bounds,ui.canvas);
    symbol(dc);
    auto left = px(24), right = ui.width-left, mid = ui.width/2, y = ui.cardY;
    if (progressVisible()) {
        auto bar = RECT{left,y-px(15),right,y-px(12)};
        fillRect(dc,bar,ui.border);
        bar.right = left+MulDiv(right-left,ui.data.percent,100);
        fillRect(dc,bar,ui.accent);
    }
    panel(dc,{left,y,right,y+px(64)},ui.panel,ui.border,8);
    fillRect(dc,{mid,y+px(14),mid+1,y+px(50)},ui.border);
    auto column = [&](int x,int end,const wchar_t* key,const Str& value) {
        x += px(16); end -= px(8);
        label(dc,key,ui.label,ui.muted,{x,y+px(9),end,y+px(27)});
        label(dc,value.c_str(),ui.semibold,ui.ink,{x,y+px(28),end,y+px(53)});
    };
    column(left,mid,L"Installed",Str(Tag)+L"  ·  "+Arch);
    Str latest = ui.data.version.empty()?L"—":ui.data.version;
    if (ui.data.bytes) {
        wchar_t size[40]{};
        if (ui.data.bytes < 1024*1024) swprintf_s(size,L"  ·  %lu KB",(ui.data.bytes+1023)/1024);
        else swprintf_s(size,L"  ·  %.1f MB",ui.data.bytes/1048576.);
        latest+=size;
    }
    column(mid,right,L"Latest",latest);
    if (notesVisible() && ui.footerY-y-px(84)>=px(88)) {
        y += px(84);
        label(dc,L"Release notes",ui.semibold,ui.ink,{left,y,right,y+px(20)});
        panel(dc,{left,y+px(26),right,ui.footerY-px(20)},ui.panel,ui.border,8);
    }
    fillRect(dc,{0,ui.footerY,ui.width,bounds.bottom},ui.footer);
    fillRect(dc,{0,ui.footerY,ui.width,ui.footerY+1},ui.border);
}

void paintButton(const DRAWITEMSTRUCT& item)
{
    auto h = item.hwndItem;
    bool enabled = !(item.itemState & ODS_DISABLED);
    bool focus = (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT);
    bool primary = enabled && (h != closeBtn || !primaryVisible());
    auto fill = primary ? ui.button : ui.panel;
    auto ink = enabled ? (primary?ui.buttonInk:ui.ink) : ui.muted;
    auto edge = primary ? fill : ui.border;
    if (enabled && !ui.contrast) {
        // Keep the selected button color exact during hover and press.
        bool pressed = (item.itemState & ODS_SELECTED) != 0;
        if (primary) edge = blend(fill,ink,pressed ? 55 : ui.hover == h ? 32 : 14);
        else if (pressed || ui.hover == h) fill = blend(fill,ink,pressed ? 15 : 7);
    }
    RECT rect = item.rcItem;
    fillRect(item.hDC,rect,ui.footer);
    panel(item.hDC,rect,fill,edge,5);
    wchar_t text[32]{};
    GetWindowTextW(h,text,_countof(text));
    label(item.hDC,text,ui.body,ink,rect,DT_CENTER);
    if (focus) { InflateRect(&rect,-px(3),-px(3)); DrawFocusRect(item.hDC,&rect); }
}

// Handle modeless keyboard navigation without changing the app's message loop.
LRESULT CALLBACK input(HWND h,UINT msg,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR)
{
    if (msg==WM_KEYDOWN) {
        if (w==VK_ESCAPE) { SendMessageW(dialog,WM_CLOSE,0,0); return 0; }
        if (w==VK_TAB) {
            HWND next = GetNextDlgTabItem(dialog,h,GetKeyState(VK_SHIFT)<0);
            if (next) SetFocus(next);
            return 0;
        }
        if (w==VK_RETURN && h!=ui.notes) { SendMessageW(h,BM_CLICK,0,0); return 0; }
    }
    if (msg==WM_MOUSEMOVE && h!=ui.notes && h!=ui.hover) {
        TRACKMOUSEEVENT tracker{sizeof(TRACKMOUSEEVENT),TME_LEAVE,h,0};
        if (TrackMouseEvent(&tracker)) ui.hover=h;
        InvalidateRect(h,nullptr,FALSE);
    }
    if (msg==WM_MOUSELEAVE && ui.hover==h) { ui.hover=nullptr; InvalidateRect(h,nullptr,FALSE); }
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(h,input,id);
    return DefSubclassProc(h,msg,w,l);
}

void refresh(bool blocked, bool opening = false)
{
    if (!dialog || (!opening && !IsWindowVisible(dialog))) return;
    bool working = Busy() || pending;
    bool canInstall = !working && !blocked && !offered.empty();
    Str message;
    {
        std::lock_guard<std::mutex> guard(statusLock);
        if (!opening && ui.data.revision==presentation.revision && ui.blocked==blocked &&
            ui.canInstall==canInstall && ui.working==working) return;
        ui.data=presentation;
        message=status;
    }
    ui.blocked=blocked;
    ui.working=working;
    ui.canInstall=canInstall;
    ui.detail=message;
    switch (ui.data.phase) {
    case Phase::Checking: ui.headline=L"Checking for updates"; break;
    case Phase::Queued: ui.headline=L"Check scheduled"; break;
    case Phase::Missing: ui.headline=L"Release unavailable"; break;
    case Phase::Unconfigured: ui.headline=L"Installation unavailable"; break;
    case Phase::Manual: ui.headline=L"Installation paused"; break;
    case Phase::Failed: ui.headline=L"Update unavailable"; break;
    case Phase::CheckingPackage: ui.headline=L"Checking the package"; break;
    case Phase::Starting: ui.headline=L"Preparing to restart"; break;
    case Phase::Current: {
        ui.headline=L"Up to date";
        wchar_t time[48]{};
        if (GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,TIME_NOSECONDS,nullptr,nullptr,time,_countof(time)))
            ui.detail=Str(L"Last checked at ")+time;
        else ui.detail=L"No newer stable release on GitHub.";
        break;
    }
    case Phase::Downloading: ui.headline=L"Downloading update"; break;
    case Phase::Available:
        ui.headline=L"Ready to install";
        ui.detail=blocked ? L"Finish your session before installing." :
            L"Signature verified. Approve any Windows prompt to install and restart.";
        break;
    }
    if (working) SetTimer(dialog,1,160,nullptr); else KillTimer(dialog,1);
    SetWindowTextW(ui.title,ui.headline.c_str());
    SetWindowTextW(textBox,ui.detail.c_str());
    SetWindowTextW(closeBtn,working?L"Cancel":ui.data.phase==Phase::Available?L"Later":L"Close");
    EnableWindow(installBtn,canInstall && installVisible());
    if (notesVisible()) {
        // Display remote release notes as plain text only.
        Str lines;
        for (auto c : ui.data.notes) {
            if (c==L'\r') continue;
            if (c==L'\n') lines+=L'\r';
            lines+=c;
        }
        SetWindowTextW(ui.notes,lines.c_str());
    }
    arrange(opening);
}

LRESULT CALLBACK Window(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg) {
    case WM_COMMAND: {
        const auto control=reinterpret_cast<HWND>(l);
        if (HIWORD(w)!=BN_CLICKED) break;
        if (LOWORD(w)==1 && control==installBtn && ui.canInstall && installVisible()) {
            approved=true;
            EnableWindow(installBtn,FALSE);
            return 0;
        }
        if (LOWORD(w)==4 && control==ui.releases && linkVisible()) {
            // This click opens a fixed project page, never a URL from a release.
            auto result = ShellExecuteW(hwnd,L"open",
                L"https://github.com/Justin1337/PerformanceMonitor-Windows/releases",nullptr,nullptr,SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(result)<=32)
                MessageBoxW(hwnd,L"Windows could not open your browser.",L"Releases",MB_ICONWARNING);
            return 0;
        }
        if (LOWORD(w)!=2 || control!=closeBtn) break;
        [[fallthrough]];
    }
    case WM_CLOSE:
        pending = approved = false;
        cancel = true;
        KillTimer(hwnd,1);
        ShowWindow(hwnd,SW_HIDE);
        return 0;
    case WM_TIMER:
        if (w==1) refresh(ui.blocked);
        return 0;
    case WM_DPICHANGED:
        if (ui.title) {
            ui.dpi=HIWORD(w);
            appearance();
            arrange(false,reinterpret_cast<RECT*>(l));
        }
        return 0;
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        if (ui.title) { appearance(); arrange(false); }
        break;
    case WM_DISPLAYCHANGE:
        if (ui.title) arrange(false);
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        bool notes = reinterpret_cast<HWND>(l)==ui.notes;
        auto dc=reinterpret_cast<HDC>(w);
        SetTextColor(dc,reinterpret_cast<HWND>(l)==textBox?ui.muted:ui.ink);
        SetBkColor(dc,notes?ui.panel:ui.canvas);
        return reinterpret_cast<LRESULT>(notes?ui.surface:ui.background);
    }
    case WM_DRAWITEM:
        if (l) { paintButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l)); return TRUE; }
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc=BeginPaint(hwnd,&ps);
        RECT r{};
        if (dc && GetClientRect(hwnd,&r) && r.right>0 && r.bottom>0) {
            HDC buffer=CreateCompatibleDC(dc);
            HBITMAP imageBuffer=buffer?CreateCompatibleBitmap(dc,r.right,r.bottom):nullptr;
            if (imageBuffer) {
                auto old=SelectObject(buffer,imageBuffer);
                paint(buffer,r);
                BitBlt(dc,0,0,r.right,r.bottom,buffer,0,0,SRCCOPY);
                SelectObject(buffer,old);
                DeleteObject(imageBuffer);
            } else paint(dc,r);
            if (buffer) DeleteDC(buffer);
        }
        EndPaint(hwnd,&ps);
        return 0;
    }
    case WM_NCDESTROY:
        freeDrawing();
        ui={};
        dialog=textBox=installBtn=closeBtn=nullptr;
        break;
    }
    return DefWindowProcW(hwnd,msg,w,l);
}

bool show(HWND widget)
{
    if (IsWindow(dialog)) return true;
    WNDCLASSW c{};
    c.hInstance=GetModuleHandleW(nullptr);
    c.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
    c.lpszClassName=L"LMUpdate";
    c.hIcon=reinterpret_cast<HICON>(GetClassLongPtrW(widget,GCLP_HICON));
    c.lpfnWndProc=Window;
    if (!RegisterClassW(&c) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    RECT r{};
    GetWindowRect(widget,&r);
    dialog=CreateWindowExW(WS_EX_DLGMODALFRAME,c.lpszClassName,L"Updates",
        WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN,r.left,r.top,456,260,
        widget,nullptr,c.hInstance,nullptr);
    if (!dialog) return false;
    ui.owner=widget;
    ui.dpi=scaleOf(dialog);
    auto control=[&](const wchar_t* type,const wchar_t* text,DWORD style,INT_PTR id) {
        HWND childWindow=CreateWindowExW(0,type,text,WS_CHILD|style,0,0,0,0,dialog,
            reinterpret_cast<HMENU>(id),c.hInstance,nullptr);
        if (childWindow && (style & WS_TABSTOP)) SetWindowSubclass(childWindow,input,1,0);
        return childWindow;
    };
    ui.title=control(L"STATIC",L"",SS_NOPREFIX,5);
    textBox=control(L"STATIC",L"",SS_NOPREFIX,3);
    ui.notes=control(L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_TABSTOP,6);
    closeBtn=control(L"BUTTON",L"Close",BS_OWNERDRAW|WS_TABSTOP,2);
    installBtn=control(L"BUTTON",L"Install",BS_OWNERDRAW|WS_TABSTOP,1);
    ui.releases=control(L"BUTTON",L"Releases",BS_OWNERDRAW|WS_TABSTOP,4);
    if (!ui.title || !textBox || !ui.notes || !closeBtn || !installBtn || !ui.releases) {
        DestroyWindow(dialog);
        return false;
    }
    appearance();
    return true;
}
} // namespace

int Dispatch(int argc, wchar_t** argv)
{
    try {
        if (argc > 1 && !wcscmp(argv[1], L"--update-relay")) {
            if (argc != 6) return ERROR_INVALID_PARAMETER;
            return relay(inherited(argv[2]),inherited(argv[3]),inherited(argv[4]),argv[5]);
        }
        if (argc > 1 && !wcscmp(argv[1], L"--update-admin")) {
            if (argc != 5 || !elevated() || !protectedInstall(image())) return ERROR_ACCESS_DENIED;
            Handle parent;
            try { parent=widgetProcess(argv[2]); }
            catch (const Problem&) { return ERROR_ACCESS_DENIED; }
            Signals channel(argv[3],false);
            return helper(parent.get(),channel[Signals::Staged],channel[Signals::Consent],argv[4],&channel);
        }
        if (argc > 1 && !wcscmp(argv[1], L"--updater")) {
            if (argc != 6) return ERROR_INVALID_PARAMETER;
            return helper(inherited(argv[2]), inherited(argv[3]), inherited(argv[4]), argv[5]);
        }
        if (argc == 3 && !wcscmp(argv[1], L"--update-ready")) {
            Str target = image();
            Handle gate(OpenEventW(SYNCHRONIZE, FALSE, lockName(target).c_str()));
            if (!gate || GetFileAttributesW((target + L".lm-journal").c_str()) == INVALID_FILE_ATTRIBUTES)
                return ERROR_INVALID_PARAMETER;
            validatePE(target, readFile(target), Tag);
            readyToSignal.reset(inherited(argv[2]));
        } else if (argc == 1) {
            auto path = image();
            Handle gate(OpenEventW(SYNCHRONIZE, FALSE, lockName(path).c_str()));
            if (gate || GetLastError() != ERROR_FILE_NOT_FOUND) return ERROR_BUSY;
            if (GetFileAttributesW((path + L".lm-journal").c_str()) != INVALID_FILE_ATTRIBUTES)
                inform(L"An update was interrupted. Check the recovery log and any matching backup before retrying.\n"
                    L"Recovery log  " + path + L".lm-journal\nBackup files  " + path + L".lm-backup*");
        }
        return -1;
    } catch (...) { return ERROR_INVALID_DATA; }
}
void Ready(HWND widget)
{
    if (readyToSignal && IsWindow(widget)) {
        SetEvent(readyToSignal.get());
        readyToSignal.reset();
    }
}

bool Busy() { return job.joinable() || installing; }
void RefreshColors()
{
    if (!IsWindow(dialog)) return;
    appearance();
    RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void Request(HWND widget, bool blocked)
{
    if (!show(widget)) { inform(L"Could not open the update window."); return; }
    // Closing cancels the worker asynchronously. Queue a fresh check if reopened before it exits.
    if (!Busy() || (job.joinable() && cancel)) pending = true;
    Tick(widget, blocked);
    refresh(blocked,true);
    ShowWindow(dialog,SW_SHOWNORMAL);
    SetForegroundWindow(dialog);
    SetFocus(closeBtn);
}

void Tick(HWND widget, bool blocked)
{
    if (installing) {
        if (blocked) cancel = true;
        if (WaitForSingleObject(child.get(), 0) != WAIT_TIMEOUT) {
            DWORD code{};
            GetExitCodeProcess(child.get(),&code);
            child.reset();
            installing = false;
            report(code==ERROR_CANCELLED ? L"Installation canceled. Choose Install to try again." :
                code==ERROR_ACCESS_DENIED ? L"Approve the Windows prompt with the same account to install." :
                L"Could not prepare the update. Check the package and installation folder, then retry.", Phase::Manual);
        } else if (!cancel && WaitForSingleObject(ready.get(), 0) == WAIT_OBJECT_0) {
            if (SetEvent(proceed.get())) PostMessageW(widget, WM_CLOSE, 0, 0);
            cancel = true;
        }
    }
    if (job.joinable()) {
        if (blocked && !cancel) { pending = true; cancel = true; }
        if (finished) job.join();
    }
    if (!Busy() && approved) {
        approved = false;
        if (!blocked && !offered.empty()) {
            try { cancel = false; prepare(); installing = true; report(L"Checking files before restarting the widget.",Phase::Starting); }
            catch (const Problem& e) { report(e.text, Phase::Manual); }
            catch (...) { report(L"The update helper could not start. Check the installation folder and retry.", Phase::Manual); }
        }
    }
    if (pending && !Busy()) {
        if (blocked) report(L"Updates will resume when your session and recovery finish.",Phase::Queued);
        else {
            pending = cancel = finished = false;
            offered.clear();
            report(L"GitHub  ·  Stable channel", Phase::Checking);
            try { job = std::thread(worker); }
            catch (...) { report(L"Could not start the update check."); }
        }
    }
    refresh(blocked);
}
void Shutdown()
{
    cancel = true;
    if (job.joinable()) job.join();
    if (IsWindow(dialog)) DestroyWindow(dialog);
    dialog = nullptr;
}

} // namespace Update

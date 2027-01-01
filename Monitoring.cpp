// Internal commands run before widget initialization.
#include "Monitoring.h"
#include "Tools.h"
#include "Session.h"
#include "Gaming.h"
#include "Update.h"
#include "Legacy.h"
#include <sddl.h>
#include <memory>

bool AppInit(HINSTANCE hInst, AppState& io)
{
    // Fall back on older Windows 10 builds.
    using DpiFn=BOOL (WINAPI*)(HANDLE);
    HMODULE user=GetModuleHandleW(L"user32.dll");
    auto dpi=user ? reinterpret_cast<DpiFn>(GetProcAddress(user,"SetProcessDpiAwarenessContext")) : nullptr;
    if (!dpi || !dpi(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) SetProcessDPIAware();
    Gdiplus::GdiplusStartupInput input{};
    if (Gdiplus::GdiplusStartup(&io.gdiToken, &input, nullptr) != Gdiplus::Ok)
        return false;
    LoadSettings();
    MetricsInit();
    io.running = GuiInit(hInst,io.gui);
    return io.running;
}

void AppShutdown(AppState& io)
{
    // Keep window handles alive until worker shutdown completes.
    Gaming::Shutdown();
    Session::Shutdown();
    Update::Shutdown();
    Legacy::Shutdown();
    if (io.gdiToken) {
        GuiShutdown(io.gui);
        MetricsShutdown();
        if (io.running) SaveSettings();
        Gdiplus::GdiplusShutdown(io.gdiToken);
        io.gdiToken = 0;
    }
    io.running = false;
}

// Hold the per-user mutex through session recovery and shutdown.
static HANDLE WidgetLock()
{
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)) return nullptr;
    alignas(TOKEN_USER) BYTE buf[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};
    DWORD size{};
    BOOL ok = GetTokenInformation(token,TokenUser,buf,sizeof(buf),&size);
    CloseHandle(token);
    LPWSTR sid{};
    if (!ok || !ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid,&sid)) return nullptr;
    std::wstring name = std::wstring(L"Global\\Leistungsmonitoring.Widget.")+sid;
    LocalFree(sid);
    return CreateMutexW(nullptr,FALSE,name.c_str());
}

static int Run(HINSTANCE instance, int argc, wchar_t** argv)
{
    if (argc < 1) return ERROR_INVALID_PARAMETER;
    int code = Session::Dispatch(argc,argv);
    if (code >= 0) return code;
    code = Update::Dispatch(argc,argv);
    if (code >= 0) return code;

    auto exact = [&](const wchar_t* flag) { return argc == 2 && !wcscmp(argv[1],flag); };
    const bool old = exact(L"--boost-revert");
    const bool updated = argc == 3 && !wcscmp(argv[1],L"--update-ready");
    if (argc != 1 && !old && !updated) return ERROR_INVALID_PARAMETER;
    std::unique_ptr<void,decltype(&CloseHandle)> widget(WidgetLock(),CloseHandle);
    if (!widget) return ERROR_ACCESS_DENIED;
    DWORD wait = WaitForSingleObject(widget.get(),0);
    if (wait == WAIT_TIMEOUT) {
        if (!updated && !old) {
            HWND h = FindWindowW(kWidgetClass,nullptr);
            if (h) PostMessageW(h,WM_COMMAND,IDM_TRAY_SHOW_SETTINGS,0);
            return 0;
        }
        return ERROR_BUSY;
    }
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return ERROR_LOCK_FAILED;

    const auto legacy = Legacy::Inspect();
    if (old) {
        if (!legacy.empty()) Legacy::Review(nullptr);
        Legacy::Shutdown();
        ReleaseMutex(widget.get());
        return Legacy::Pending() ? ERROR_RETRY : 0;
    }

    // Recover pending changes before enabling new sessions.
    Session::Power::Recover();
    Session::Recover();
    AppState app{};
    int result = ERROR_APP_INIT_FAILURE;
    if (AppInit(instance,app)) {
        HWND hwnd = app.gui.hwndWidget;
        if (Gaming::Init(hwnd)) {
            Update::Ready(hwnd);
            if (!legacy.empty() || Session::Pending() || Session::Power::Pending())
                MessageBoxW(hwnd,(legacy+L"\n"+Session::Status()+L"\n"+Session::Power::Status()).c_str(),
                    L"Review recovery options",MB_ICONWARNING);
            MSG message{};
            // WM_CLOSE can run inside a popup menu's nested message loop.
            int state = 0;
            while (!GuiClosing() && (state = GetMessageW(&message,nullptr,0,0)) > 0) {
                if (IsWindowVisible(app.gui.hwndSettings) && message.message>=WM_KEYFIRST &&
                    message.message<=WM_KEYLAST && IsDialogMessageW(app.gui.hwndSettings,&message)) continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            result = state == -1 ? ERROR_INVALID_DATA : (GuiClosing() ? 0 : int(message.wParam));
        }
    }
    AppShutdown(app);
    ReleaseMutex(widget.get());
    return Session::Pending() || Session::Power::Pending() ? ERROR_RETRY : result;
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int)
{
    int count{};
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(),&count);
    if (!args) return ERROR_INVALID_PARAMETER;
    auto result = Run(instance,count,args);
    LocalFree(args);
    return result;
}

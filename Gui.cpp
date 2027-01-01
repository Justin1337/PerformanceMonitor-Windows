#include "Includes.h"
#include "Gui.h"
#include "Settings.h"
#include "Tools.h"
#include "Session.h"
#include "Gaming.h"
#include "Update.h"
#include "Resource.h"
#include <wtsapi32.h>
#include <cmath>
#include <tuple>
#pragma comment(lib, "wtsapi32.lib")

static UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
static bool closing = false;
bool GuiClosing() { return closing; }
static bool hidden = false;
static bool dragging = false;
static GuiState* gGui = nullptr;
HWND GuiClockWindow() { return gGui ? gGui->hwndClock : nullptr; }
static MetricsSnapshot gSnap{};

// ------------------------- Helpers -----------------------------------------

static COLORREF PickColorByCutoff(float v)
{
    return (v > (float)gS.cutoffPct) ? Palette::active.alert : Palette::active.text;
}

static int CountEnabledMetrics()
{
    int n = 0;
    if (gMetricEnabled & MET_CPU)  n++;
    if (gMetricEnabled & MET_RAM)  n++;
    if (gMetricEnabled & MET_GPU)  n++;
    if (gMetricEnabled & MET_DISK) n++;
    if (gMetricEnabled & MET_NET) n++;
    if (gMetricEnabled & MET_TEMP) n++;
    if (n <= 0) n = 1;
    return n;
}

static bool AnyGraphEnabled()
{
    return (gMetricEnabled & gMetricGraphs & kAllMetrics) != 0;
}

static POINT PtFromLParamClient(LPARAM lParam)
{
    return POINT{
        (int)(short)LOWORD(lParam),
        (int)(short)HIWORD(lParam)
    };
}

// ------------------------- Rounded window region ---------------------------

static int gLastRgnW = -1;
static int gLastRgnH = -1;
static int gLastRgnR = -1;

static void ApplyWidgetRegion(HWND hwnd)
{
    if (!hwnd) return;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    int W = rc.right - rc.left;
    int H = rc.bottom - rc.top;

    // Use the same corner diameter for hit testing and the painted panel.
    const int r=ClampInt(gS.cornerRadiusPx,0,std::min({60,W/2,H/2}));

    if (W == gLastRgnW && H == gLastRgnH && r == gLastRgnR)
        return;

    if (W <= 0 || H <= 0) return;
    HRGN region = r ? CreateRoundRectRgn(0, 0, W + 1, H + 1, 2*r, 2*r) : nullptr;
    if (r && !region) return;
    // The system owns the region only after SetWindowRgn succeeds.
    if (!SetWindowRgn(hwnd, region, TRUE)) {
        if (region) DeleteObject(region);
        return;
    }
    gLastRgnW = W;
    gLastRgnH = H;
    gLastRgnR = r;
}

static void TrayAdd(HWND hwnd)
{
    if (!gGui || gGui->trayAdded) return;

    // Shared resource owned by the module.
    if (!gGui->trayIcon) gGui->trayIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
        MAKEINTRESOURCEW(IDI_SMALL), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!gGui->trayIcon) gGui->trayIcon = LoadIconW(nullptr, IDI_APPLICATION);

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = TRAY_ID;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = gGui->trayIcon;
    wcscpy_s(nid.szTip, L"Performance Monitor");

    if (Shell_NotifyIconW(NIM_ADD, &nid))
        gGui->trayAdded = true;
}

static void TrayRemove(HWND hwnd)
{
    if (!gGui || !gGui->trayAdded) return;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = TRAY_ID;
    Shell_NotifyIconW(NIM_DELETE, &nid);

    gGui->trayAdded = false;
}

static void ShowContextMenu(HWND hwnd)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, IDM_TRAY_SHOW_SETTINGS, L"Settings");
    AppendMenuW(menu, MF_STRING, IDM_GAME, L"Gaming mode…");
    if (HMENU clock=CreatePopupMenu()) {
        AppendMenuW(clock,MF_STRING,IDM_CLOCK_OFF,L"Off");
        int checked=IDM_CLOCK_OFF;
        for (const auto& item:WidgetSettings::clockButtons) {
            if (!WidgetSettings::clockAvailable(item)) continue;
            AppendMenuW(clock,MF_STRING,item.id,item.label);
            if (gS.showClock && item.side==gS.preferredClockPosition()) checked=item.id;
        }
        CheckMenuRadioItem(clock,IDM_CLOCK_OFF,IDM_CLOCK_RIGHT,checked,MF_BYCOMMAND);
        if (!AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(clock),L"Clock")) DestroyMenu(clock);
    }
    AppendMenuW(menu, MF_STRING | (gS.greenGraphs ? MF_CHECKED : MF_UNCHECKED),
        WidgetSettings::greenGraphs, L"Green graphs");
    AppendMenuW(menu, MF_STRING, IDM_HIDE, hidden ? L"Show widget" : L"Hide widget");
    AppendMenuW(menu, MF_STRING, IDM_TRAY_CHECK_UPDATES, L"Check for updates…");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_TRAY_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);

    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

// ------------------------- Graph History -----------------------------------

static void DrawSparkline(Gdiplus::Graphics& g, const Ring& r, const Gdiplus::RectF& box,
                          COLORREF c, BYTE alpha, float scale, float ceiling)
{
    if (!r.count || !alpha || box.Width <= 0 || box.Height <= 0) return;
    const auto first = r.Time(0);
    const auto span = r.Time(r.count-1) - first;
    if (first <= 0 || span < 0) return;

    const Gdiplus::Color ink(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
    Gdiplus::Pen pen(ink, 1.6f*scale);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush dot(ink);
    Gdiplus::PointF points[kHistN];
    int count = 0;
    auto flush = [&] {
        if (count > 1) g.DrawLines(&pen,points,count);
        else if (count == 1) {
            const float radius=1.5f*scale;
            g.FillEllipse(&dot,points[0].X-radius,points[0].Y-radius,2*radius,2*radius);
        }
        count = 0;
    };
    // Missing samples split the line. A new sensor starts with a single dot.
    for (int i=0; i<r.count; ++i) {
        const float v = r.Get(i);
        if (!std::isfinite(v)) { flush(); continue; }
        const float fraction = span ? float(double(r.Time(i)-first)/span) : 1.f;
        points[count++] = {box.X + box.Width*fraction,
            box.Y + box.Height*(1.f-std::clamp(v,0.f,ceiling)/ceiling)};
    }
    flush();
}

// ------------------------- Render cache (Performance) -----------------------

static int     gRcW = 0, gRcH = 0;
static HDC     gRcMem = nullptr;
static HBITMAP gRcDib = nullptr;
static void* gRcBits = nullptr;
static HGDIOBJ gRcOldBmp = nullptr;

static void FreeRenderCache()
{
    if (gRcMem)
    {
        if (gRcOldBmp)
        {
            SelectObject(gRcMem, gRcOldBmp);
            gRcOldBmp = nullptr;
        }
        DeleteDC(gRcMem);
        gRcMem = nullptr;
    }
    if (gRcDib)
    {
        DeleteObject(gRcDib);
        gRcDib = nullptr;
    }
    gRcBits = nullptr;
    gRcW = gRcH = 0;
}

static void EnsureRenderCache(HDC screen, int W, int H)
{
    if (gRcMem && gRcDib && gRcBits && gRcW == W && gRcH == H)
        return;

    FreeRenderCache();

    gRcMem = CreateCompatibleDC(screen);
    if (!gRcMem) return;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    gRcDib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &gRcBits, nullptr, 0);
    if (!gRcDib || !gRcBits) { FreeRenderCache(); return; }
    gRcW = W; gRcH = H;

    gRcOldBmp = SelectObject(gRcMem, gRcDib);
    if (!gRcOldBmp || gRcOldBmp == HGDI_ERROR) {
        gRcOldBmp = nullptr;
        FreeRenderCache();
    }
}

// ------------------------- Gaming Button layout ----------------------------

// Use the same DPI for measurement, drawing and hit testing.
static int WidgetDpi()
{
    using DpiFn=UINT (WINAPI*)(HWND);
    static auto dll=GetModuleHandleW(L"user32.dll");
    static auto getDpi=dll ? reinterpret_cast<DpiFn>(GetProcAddress(dll,"GetDpiForWindow")) : nullptr;
    UINT dpi=getDpi && gGui && gGui->hwndWidget ? getDpi(gGui->hwndWidget) : 96;
    return ClampInt(static_cast<int>(dpi),96,384);
}

static int WidgetFontPx(const LOGFONTW& font)
{
    return MulDiv(-ClampInt(font.lfHeight,-72,-10),WidgetDpi(),96);
}

static int WidgetRowPx()
{
    int main=WidgetFontPx(gS.fontMain);
    return !gS.matchValueFont && AnyGraphEnabled() ?
        MaxInt(main,WidgetFontPx(gS.fontGraph)) : main;
}

// Reserve the graph band only when a visible horizontal metric needs it.
static int GraphBandPx()
{
    return gS.layout==LayoutMode::Horizontal && AnyGraphEnabled() ? MulDiv(32,WidgetDpi(),96) : 0;
}

static void ComputeGamingButtonSizePx(int pxMain, int& outW, int& outH)
{
    int h = pxMain + 12;
    int w = pxMain * 11;
    if (w < 140) w = 140;
    if (h < 24)  h = 24;
    outW = w;
    outH = h;
}

static RECT GetGamingButtonRect(int W, int H, int pxMain, int enabledCount, bool horizontal)
{
    const int pad = 8;

    int bw = 0, bh = 0;
    ComputeGamingButtonSizePx(pxMain, bw, bh);

    RECT r{ 0,0,0,0 };

    if (!gS.showGamingBtn)
        return r;

    if (horizontal)
    {
        int xRight = W - pad;
        r.right = xRight;
        r.left = MaxInt(pad,xRight - bw);

        r.top = GraphBandPx() ? MaxInt(pad,(H-bh)/2) : pad;
        r.bottom = std::min(H-pad,int(r.top)+bh);
    }
    else
    {
        r.left = pad;
        r.right = W - pad;

        r.bottom = H - pad;
        r.top = r.bottom - bh;

        if (r.top < pad) { r.top = pad; r.bottom = pad + bh; }
    }

    (void)enabledCount;
    return r;
}

static bool RectIsZero(const RECT& r)
{
    return (r.left == 0 && r.right == 0 && r.top == 0 && r.bottom == 0);
}

static bool PtInRectClient(const RECT& r, int x, int y)
{
    return (x >= r.left && x < r.right && y >= r.top && y < r.bottom);
}

// ------------------------- Widget: desired size ----------------------------

static void ComputeDesiredWidgetSize(int& outW, int& outH)
{
    const int pxMain = WidgetRowPx();

    const int pad = 8;
    const int gap = 6;
    const int rowH = pxMain + 8;
    const int graphW = 80;
    const int labelPad = 10;

    const int enabledCount = CountEnabledMetrics();
    const bool horizontal = (gS.layout == LayoutMode::Horizontal);

    int btnW = 0, btnH = 0;
    ComputeGamingButtonSizePx(pxMain, btnW, btnH);

    if (horizontal)
    {
        const int minCellW = MulDiv((gMetricEnabled & MET_NET) ? 250 : 165, pxMain, 18);
        int metricsW = enabledCount * minCellW;
        int wantBtnW = (gS.showGamingBtn != 0) ? (gap + btnW) : 0;

        outW = pad * 2 + metricsW + wantBtnW;
        outH = pad * 2 + MaxInt(rowH + GraphBandPx(), gS.showGamingBtn ? btnH : 0);
    }
    else
    {
        outH = pad * 2 + enabledCount * rowH + (enabledCount - 1) * gap;

        if (gS.showGamingBtn != 0)
            outH += gap + btnH;

        const int textBlockW = labelPad + MulDiv((gMetricEnabled & MET_NET) ? 255 : 180, pxMain, 18);
        const bool wantGraph = AnyGraphEnabled();

        outW = pad * 2 + textBlockW + (wantGraph ? (gap + graphW) : 0);

        if (gS.showGamingBtn != 0)
            outW = MaxInt(outW, pad * 2 + btnW);
    }

    outW = MaxInt(outW, 180);
    outH = MaxInt(outH, 60);
}

// ------------------------- Render Widget -----------------------------------

static void addRoundRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float rad)
{
    if (rad <= 0.0f)
    {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    float d = rad * 2.0f;
    path.StartFigure();
    path.AddArc(x, y, d, d, 180, 90);
    path.AddArc(x + w - d, y, d, d, 270, 90);
    path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    path.AddArc(x, y + h - d, d, d, 90, 90);
    path.CloseFigure();
}

static void drawPanel(Gdiplus::Graphics& g,int W,int H,BYTE aBg,BYTE aText)
{
    const int r=ClampInt(gS.cornerRadiusPx,0,std::min({60,W/2,H/2}));
    Gdiplus::GraphicsPath roundPath;
    addRoundRect(roundPath, 0.0f, 0.0f, (float)W, (float)H, (float)r);

    // A nonzero alpha preserves hit testing with an invisible background.
    {
        const BYTE aHit = 1;
        Gdiplus::SolidBrush hit(Gdiplus::Color(aHit, 0, 0, 0));
        g.FillPath(&hit, &roundPath);
    }

    if (aBg > 0)
    {
        Gdiplus::SolidBrush bg(Gdiplus::Color(aBg,
            GetRValue(Palette::active.panel), GetGValue(Palette::active.panel), GetBValue(Palette::active.panel)));
        g.FillPath(&bg, &roundPath);
    }

    // Border
    if (gS.borderEnable && gS.borderPx > 0)
    {
        BYTE aBorder = (aBg > 0) ? aBg : aText;
        if (aBorder > 0)
        {
            Gdiplus::Pen pen(
                Gdiplus::Color(aBorder,
                    GetRValue(Palette::active.border), GetGValue(Palette::active.border), GetBValue(Palette::active.border)),
                (Gdiplus::REAL)gS.borderPx
            );
            g.DrawPath(&pen, &roundPath);
        }
    }
}

static void RenderWidget(HWND hwnd)
{
    RECT rc{};
    GetClientRect(hwnd, &rc);

    const int W = rc.right - rc.left;
    const int H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) return;

    HDC screen = GetDC(nullptr);
    if (!screen) return;
    EnsureRenderCache(screen, W, H);
    if (!gRcBits) { ReleaseDC(nullptr,screen); return; }

    if (gRcBits)
        memset(gRcBits, 0, (size_t)W * (size_t)H * 4);

    Gdiplus::Graphics g(gRcMem);

    g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    {
        Gdiplus::SolidBrush clear(Gdiplus::Color(0, 0, 0, 0));
        g.FillRectangle(&clear, 0, 0, W, H);
    }
    g.SetCompositingMode(Gdiplus::CompositingModeSourceOver);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    const bool high=WidgetSettings::t.high;
    const BYTE aBg = high ? 255 : AlphaFromPct(Palette::opacity());
    const BYTE aText = high ? 255 : AlphaFromPct(gS.textAlphaPct);
    const BYTE aGraph = high ? 255 : AlphaFromPct(gS.graphAlphaPct);

    drawPanel(g,W,H,aBg,aText);

    // Fonts
    const int pxMain = WidgetRowPx();

    const wchar_t* faceMain = (gS.fontMain.lfFaceName[0] ? gS.fontMain.lfFaceName : L"Segoe UI");
    Gdiplus::FontFamily famMain(faceMain);

    int styleMain = (gS.fontMain.lfWeight >= FW_BOLD) ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular;
    if (gS.fontMain.lfItalic) styleMain |= Gdiplus::FontStyleItalic;

    // Installed families can lack the requested cut, especially after
    // importing a profile from another computer. Keep the readings visible.
    Gdiplus::Font fontMain(famMain.IsAvailable() && famMain.IsStyleAvailable(styleMain)
        ? &famMain : Gdiplus::FontFamily::GenericSansSerif(),
        (Gdiplus::REAL)WidgetFontPx(gS.fontMain), styleMain, Gdiplus::UnitPixel);
    Gdiplus::FontFamily famGraph(gS.fontGraph.lfFaceName);
    int graphStyle = gS.fontGraph.lfWeight>=FW_BOLD ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular;
    if (gS.fontGraph.lfItalic) graphStyle |= Gdiplus::FontStyleItalic;
    Gdiplus::Font fontGraph(famGraph.IsAvailable()?&famGraph:Gdiplus::FontFamily::GenericSansSerif(),
        (Gdiplus::REAL)WidgetFontPx(gS.fontGraph),graphStyle,Gdiplus::UnitPixel);
    const bool separateFont = !gS.matchValueFont && famGraph.IsAvailable() &&
        fontGraph.GetLastStatus()==Gdiplus::Ok;

    // Items
    struct Item { uint32_t bit; const wchar_t* label; float val; };
    Item items[] = {
        { MET_CPU, L"CPU", gSnap.cpu }, { MET_RAM, L"RAM", gSnap.ram },
        { MET_GPU, L"GPU 3D", gSnap.gpu }, { MET_DISK, L"Disk", gSnap.disk },
        { MET_NET, L"NET", gSnap.net }, { MET_TEMP, L"GPU temp", gSnap.temp }
    };
    static_assert(_countof(items)==kMetricCount);

    const int enabledCount = CountEnabledMetrics();
    const float scale = WidgetDpi()/96.f;
    const int band = GraphBandPx();
    const int pad = 8;
    const int gap = 6;
    const int rowH = pxMain + 8;
    const int graphW = 80;
    const int labelPad = 10;

    const bool horizontal = (gS.layout == LayoutMode::Horizontal);

    RECT btnRc = GetGamingButtonRect(W, H, pxMain, enabledCount, horizontal);

    auto drawOne = [&](int x, int y, int cellW, const Item& it)
        {
            COLORREF col = PickColorByCutoff(it.val);
            Gdiplus::SolidBrush brText(Gdiplus::Color(aText, GetRValue(col), GetGValue(col), GetBValue(col)));

            wchar_t buf[64]{};
            if (it.bit == MET_NET && std::isfinite(gSnap.rxMbps) && std::isfinite(gSnap.txMbps))
                swprintf_s(buf, L"↓ %.1f  ↑ %.1f Mbit/s", gSnap.rxMbps, gSnap.txMbps);
            else if (!std::isfinite(it.val)) swprintf_s(buf,L"%s  –", it.label);
            else swprintf_s(buf, (it.bit==MET_TEMP) ? L"%s  %.0f °C" : L"%s  %.0f %%", it.label, it.val);

            const bool wantGraph = (gMetricGraphs & it.bit) != 0;
            const int inset = horizontal ? std::min(labelPad,cellW/16) : labelPad;
            const int textW = cellW - inset - (horizontal ? inset : wantGraph ? graphW+gap : 0);
            if (textW <= 0) return;
            Gdiplus::RectF rText{float(x+inset),float(y),float(textW),float(rowH)};
            Gdiplus::StringFormat format;
            format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            if (horizontal) {
                format.SetAlignment(Gdiplus::StringAlignmentCenter);
                format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            }
            const auto font = wantGraph && separateFont ? &fontGraph : &fontMain;
            // Keep the reading and unit visible on a narrow monitor.
            if (horizontal && textW < 10*pxMain) {
                Gdiplus::RectF size{};
                g.MeasureString(buf,-1,font,Gdiplus::PointF(0.f,0.f),&size);
                if (size.Width > textW) {
                    const auto name = (it.bit & (MET_GPU|MET_TEMP)) ? L"GPU" : it.label;
                    if (it.bit==MET_NET && std::isfinite(gSnap.rxMbps) && std::isfinite(gSnap.txMbps))
                        swprintf_s(buf,L"↓%.1f ↑%.1f Mbit/s",gSnap.rxMbps,gSnap.txMbps);
                    else if (!std::isfinite(it.val))
                        swprintf_s(buf,L"%s –%s",name,(it.bit==MET_TEMP) ? L"°C" : L"");
                    else swprintf_s(buf,L"%s %.0f%s",name,it.val,
                        (it.bit==MET_TEMP) ? L"°C" : L"%");
                }
            }
            g.DrawString(buf,-1,font,rText,&format,&brText);

            if (!wantGraph) return;
            const auto* history=HistForMetric(it.bit);
            if (!history) return;
            const float margin = 3.f*scale;
            const Gdiplus::RectF box = horizontal
                ? Gdiplus::RectF(float(x+inset)+margin,float(y+rowH)+margin,
                    textW-2*margin,band-2*margin)
                : Gdiplus::RectF(float(x+cellW-graphW),float(y)+margin,
                    float(graphW),rowH-2*margin);
            const float ceiling=(it.bit==MET_TEMP) ? 150.f : 100.f;
            DrawSparkline(g,*history,box,Palette::active.graph,aGraph,scale,ceiling);
        };

    if (horizontal)
    {
        // Use actual client bounds after Windows clamps a wide widget to its monitor.
        const int right = gS.showGamingBtn ? btnRc.left-gap : W-pad;
        const int available = MaxInt(0,right-pad);
        const int normal = MulDiv((gMetricEnabled & MET_NET) ? 250 : 165,pxMain,18);
        const int extra = (gMetricEnabled & MET_NET) && enabledCount>1
            ? std::clamp(normal-available/enabledCount,0,available/(enabledCount+1)) : 0;
        int x=pad, remaining=enabledCount;
        int shared=available-extra;
        for (const auto& it : items)
        {
            if (!(gMetricEnabled & it.bit)) continue;
            const int share=shared/remaining;
            const int width=share+(it.bit==MET_NET ? extra : 0);
            drawOne(x,pad,width,it);
            shared-=share;
            --remaining;
            x+=width;
        }
    }
    else
    {
        int y = pad;
        for (const auto& it : items)
        {
            if (!(gMetricEnabled & it.bit)) continue;
            drawOne(0, y, W - pad * 2, it);
            y += rowH + gap;
        }
    }

    // Gaming Button (ALWAYS LAST)
    if (gS.showGamingBtn != 0 && !RectIsZero(btnRc))
    {
        const bool custom = Palette::active.gaming != CLR_INVALID;
        const COLORREF background = custom ? Palette::active.gaming : Palette::active.panel;
        const BYTE aBtnBg = custom ? 255 : (aBg > 0 ? aBg : (BYTE)2);
        const BYTE aBtnBd = aBtnBg;

        int br = (gS.cornerRadiusPx > 0) ? (gS.cornerRadiusPx / 2) : 6;
        if (br < 4) br = 4;
        if (br > 14) br = 14;

        Gdiplus::GraphicsPath bpath;
        addRoundRect(bpath,
            (float)btnRc.left, (float)btnRc.top,
            (float)(btnRc.right - btnRc.left), (float)(btnRc.bottom - btnRc.top),
            (float)br);

        Gdiplus::SolidBrush bfill(Gdiplus::Color(aBtnBg,
            GetRValue(background), GetGValue(background), GetBValue(background)));
        g.FillPath(&bfill, &bpath);

        Gdiplus::Pen bpen(Gdiplus::Color(aBtnBd,
            GetRValue(Palette::active.border), GetGValue(Palette::active.border), GetBValue(Palette::active.border)), 1.0f);
        g.DrawPath(&bpen, &bpath);

        const COLORREF txt = high ? GetSysColor(COLOR_HIGHLIGHTTEXT) :
            custom ? Modern::buttonInk(background) : Palette::active.text;
        Gdiplus::SolidBrush btxt(Gdiplus::Color(custom ? 255 : aText, GetRValue(txt), GetGValue(txt), GetBValue(txt)));

        const wchar_t* label = Gaming::Label();

        Gdiplus::RectF tr((float)btnRc.left, (float)btnRc.top,
            (float)(btnRc.right - btnRc.left), (float)(btnRc.bottom - btnRc.top));

        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetTrimming(Gdiplus::StringTrimmingNone);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        g.DrawString(label, -1, &fontMain, tr, &fmt, &btxt);
    }

    // Commit layered
    SIZE  szWnd{ W, H };
    POINT ptSrc{ 0, 0 };

    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    g.Flush(Gdiplus::FlushIntentionSync);
    UpdateLayeredWindow(hwnd, screen, nullptr, &szWnd, gRcMem, &ptSrc, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

// An owned window keeps the metric layout, hit targets and saved anchor independent of the clock.
namespace ClockWidget {
struct Layout {
    LONG widgetLeft,widgetTop;
    RECT clock;
};

ClockPosition position()
{
    return gS.showClock ? gS.preferredClockPosition() : ClockPosition::Off;
}

// Keep the date and margins independent of the digit size. Use a fixed
// line height for all digits so the clock stays still at minute changes.
struct ClockMetrics {
    float reference, timeTop, bottomPadding;
    int height;
};

ClockMetrics measure(int width,int dpi,int available)
{
    // At 96 DPI, allow 34 px for the date and gap, 47 px for the
    // normal time line and 11 px below it. Fit narrow or shallow displays.
    const float unit=std::min({dpi/96.f,width*.49f/112.f,available/63.f});
    const float top=34*unit, bottom=11*unit;
    const float digits=47*unit*(gS.clockSize/100.f);
    const int height=std::min(available,std::max(40,int(std::lround(top+digits+bottom))));
    return {112*unit,top,bottom,height};
}

// Reserve space on the selected side. Only the displayed position moves.
Layout arrange(const RECT& owner,const RECT& work,int dpi,ClockPosition choice,bool moving=false)
{
    const Layout alone{owner.left,owner.top,{}};
    if (choice==ClockPosition::Off || IsRectEmpty(&owner) || IsRectEmpty(&work)) return alone;
    const int gap=MulDiv(8,dpi,96);
    // Keep both panels together across display edges. Fit them to the work area on drop.
    if (choice==ClockPosition::Left || choice==ClockPosition::Right) {
        const bool left=choice==ClockPosition::Left;
        const int widgetWidth=owner.right-owner.left;
        const int room=work.right-work.left-widgetWidth-gap;
        const int width=std::min(room,MulDiv(230,dpi,96));
        if (width<80 || owner.bottom-owner.top<40) return alone;
        const int reserve=width+gap;
        LONG x=owner.left;
        if (!moving) x=left ? std::max(x,work.left+reserve) : std::min(x,work.right-widgetWidth-reserve);
        const LONG clockX=left ? x-reserve : x+widgetWidth+gap;
        return {x,owner.top,{clockX,owner.top,clockX+width,owner.bottom}};
    }
    const int width=std::min({int(owner.right-owner.left),int(work.right-work.left),MulDiv(360,dpi,96)});
    const int widgetHeight=owner.bottom-owner.top;
    const int room=work.bottom-work.top-widgetHeight-gap;
    if (width<80 || room<40) return alone;
    const int height=measure(width,dpi,room).height;
    const bool above=choice==ClockPosition::Above;
    const int reserve=height+gap;
    LONG top=owner.top;
    if (!moving) top=above ? std::max(top,work.top+reserve) : std::min(top,work.bottom-widgetHeight-reserve);
    const LONG left=moving ? owner.left : ClampInt(owner.left,work.left,work.right-width);
    const LONG y=above ? top-reserve : top+widgetHeight+gap;
    return {owner.left,top,{left,y,left+width,y+height}};
}

// During a layout change the clock can move from one axis to the other.
// Reconstruct the original pair so repeated switches never accumulate rounding or clamping.
POINT alignEdges(const WidgetPlacement::Anchor& anchor,const RECT& work,RECT owner,int dpi)
{
    POINT pt{owner.left,owner.top};
    if (!gS.showClock || gS.placementLayout==gS.layout ||
        anchor.workWidth<=anchor.freeX || anchor.workHeight<=anchor.freeY) return pt;

    const RECT originalWork{0,0,anchor.workWidth,anchor.workHeight};
    const RECT original{anchor.x,anchor.y,anchor.x+anchor.workWidth-anchor.freeX,
                        anchor.y+anchor.workHeight-anchor.freeY};
    auto bounds=[](RECT panel,const Layout& layout) {
        OffsetRect(&panel,layout.widgetLeft-panel.left,layout.widgetTop-panel.top);
        RECT pair{};
        UnionRect(&pair,&panel,&layout.clock);
        return pair;
    };
    const auto previous=bounds(original,arrange(original,originalWork,anchor.dpi,
                                               gS.preferredClockPosition(gS.placementLayout)));
    const auto current=bounds(owner,arrange(owner,work,dpi,position(),true));
    auto shift=[&](LONG nearGap,LONG farGap,LONG start,LONG end,LONG low,LONG high) {
        const LONG distance=std::min(nearGap,farGap);
        if (distance>anchor.dpi || nearGap==farGap) return 0L;
        const LONG margin=std::min<LONG>(MulDiv(distance,dpi,anchor.dpi),high-low-(end-start));
        return nearGap<farGap ? low+margin-start : high-margin-end;
    };
    pt.x+=shift(previous.left,originalWork.right-previous.right,current.left,current.right,work.left,work.right);
    pt.y+=shift(previous.top,originalWork.bottom-previous.bottom,current.top,current.bottom,work.top,work.bottom);
    return pt;
}

// Size the side clock for the whole digit set. A narrow time such as 11:11
// must not enlarge the type and push the date around at the next minute.
static Gdiplus::SizeF digitBounds(const Gdiplus::FontFamily* face,int style,float em,
                                  const Gdiplus::StringFormat& format)
{
    Gdiplus::SizeF span{};
    wchar_t sample[]=L"00\u2009:\u200900";
    for (wchar_t d=L'0';d<=L'9';++d) {
        sample[0]=sample[1]=sample[5]=sample[6]=d;
        Gdiplus::GraphicsPath path;
        path.AddString(sample,-1,face,style,em,Gdiplus::PointF(),&format);
        Gdiplus::RectF bounds{};
        path.GetBounds(&bounds);
        span.Width=std::max(span.Width,bounds.Width);
        span.Height=std::max(span.Height,bounds.Height);
    }
    return span;
}

void draw(Gdiplus::Graphics& g,int width,int height,int dpi,const SYSTEMTIME& local)
{
    using namespace Gdiplus;
    const bool high=WidgetSettings::t.high;
    const BYTE alpha=high ? 255 : AlphaFromPct(gS.textAlphaPct);
    g.Clear(Color(0,0,0,0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    drawPanel(g,width,height,high ? 255 : AlphaFromPct(Palette::opacity()),alpha);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

    wchar_t date[256]{},time[8]{};
    if (!GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_LONGDATE,&local,nullptr,date,_countof(date),nullptr))
        swprintf_s(date,L"%04u-%02u-%02u",unsigned(local.wYear),unsigned(local.wMonth),unsigned(local.wDay));
    swprintf_s(time,L"%02u\u2009:\u2009%02u",unsigned(local.wHour),unsigned(local.wMinute));
    const auto text=Palette::active.text;
    SolidBrush ink(Color(alpha,GetRValue(text),GetGValue(text),GetBValue(text)));
    const auto& font=gS.fontMain;
    FontFamily chosen(*font.lfFaceName ? font.lfFaceName : L"Segoe UI");
    const auto* face=chosen.IsAvailable() ? &chosen : FontFamily::GenericSansSerif();
    // Some families expose only italic or bold faces. Prefer a cut in the selected family.
    int plain=font.lfItalic ? FontStyleItalic : FontStyleRegular;
    if (!face->IsStyleAvailable(plain)) {
        const int alternate=plain^FontStyleItalic;
        if (face->IsStyleAvailable(alternate)) plain=alternate;
        else if (face->IsStyleAvailable(plain|FontStyleBold)) plain|=FontStyleBold;
        else if (face->IsStyleAvailable(alternate|FontStyleBold)) plain=alternate|FontStyleBold;
        else face=FontFamily::GenericSansSerif();
    }
    const int weight=gS.clockWeight;
    const bool bold=weight>=4 && !(plain&FontStyleBold) && face->IsStyleAvailable(plain|FontStyleBold);
    const int style=bold ? plain|FontStyleBold : plain;
    const bool side=gS.sideClock();
    const auto metrics=side ? ClockMetrics{} : measure(width,dpi,height);
    const float scale=side ? dpi/96.f : std::min(dpi/96.f,metrics.reference/100.f);
    const float inset=side ? std::min({10.f*scale,width*.065f,height*.16f}) : 10.f*scale;
    const float pad=std::max(inset,float(gS.borderEnable ? gS.borderPx : 0)+3.f);
    if (width<=2*pad) return;
    StringFormat format(StringFormat::GenericTypographic());
    format.SetFormatFlags(StringFormatFlagsNoWrap|StringFormatFlagsNoClip);

    // Adjust the same typeface's outlines between its regular and bold cuts.
    // Font families without a bold cut use a wider stroke for the last two steps.
    constexpr float strokes[]={-.025f,-.0125f,0,.020f,0,.027f};
    static_assert(_countof(strokes)==_countof(WidgetSettings::weights));
    const float em=side ? 100.f : metrics.reference*.55f*(gS.clockSize/100.f);
    const float stroke=em*(weight>=4 && !bold ? .04f+.02f*(weight-4) : strokes[weight]);
    GraphicsPath glyphs(FillModeWinding);
    glyphs.AddString(time,-1,face,style,em,PointF(),&format);
    RectF box{};
    glyphs.GetBounds(&box);
    const float available=width-2*pad;
    float lineHeight=height-metrics.timeTop-metrics.bottomPadding;
    float timeCenter=metrics.timeTop+lineHeight*.5f;
    float dateCenter=metrics.reference*.17f, dateSize=13.f*scale;
    float fit=1.f;
    if (side) {
        // The widget fixes the height. Keep both lines together when a
        // narrow card limits the digits before they fill the available height.
        const float dateBand=std::min(height*.31f,24.f*scale);
        const float gap=std::min(height*.05f,6.f*scale);
        lineHeight=height*.85f-dateBand-gap;
        const auto span=digitBounds(face,style,em,format);
        const float digitWidth=std::max(span.Width,box.Width)+std::abs(stroke);
        const float digitHeight=std::max(span.Height,box.Height)+std::abs(stroke);
        if (digitWidth>0 && digitHeight>0) fit=std::min(available/digitWidth,lineHeight/digitHeight);
        timeCenter=(height+dateBand+gap)*.5f;
        dateCenter=(height-digitHeight*fit-gap)*.5f;
        dateSize=dateBand*.76f;
    } else if (box.Width>0 && box.Height>0) {
        fit=std::min({1.f,available/(box.Width+std::abs(stroke)),lineHeight/(box.Height+std::abs(stroke))});
    }
    Font dateFont(face,dateSize,plain,UnitPixel);
    RectF label{};
    g.MeasureString(date,-1,&dateFont,PointF(),&format,&label);
    // Prefer the local short date over shrinking a long date to unreadable type.
    if (side && available<label.Width*.68f &&
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,DATE_SHORTDATE,&local,nullptr,date,_countof(date),nullptr))
        g.MeasureString(date,-1,&dateFont,PointF(),&format,&label);
    if (label.Width>0) {
        const float factor=std::min(1.f,available/label.Width);
        Font fitted(face,dateSize*factor,plain,UnitPixel);
        g.DrawString(date,-1,&fitted,PointF(pad,dateCenter-label.Height*factor*.5f),&format,&ink);
    }
    if (box.Width<=0 || box.Height<=0) return;
    // Reduce a single coverage mask so thin outlines stay smooth over translucent panels.
    const int samples=dpi>144 ? 2 : 4;
    Bitmap layer(width*samples,height*samples,PixelFormat32bppPARGB);
    {
        Graphics mask(&layer);
        mask.Clear(Color(0,0,0,0));
        mask.SetCompositingMode(CompositingModeSourceCopy);
        mask.SetSmoothingMode(SmoothingModeNone);
        mask.ScaleTransform(float(samples),float(samples));
        mask.TranslateTransform(pad+std::abs(stroke)*.5f*(side?fit:1.f),timeCenter);
        mask.ScaleTransform(fit,fit);
        mask.TranslateTransform(-box.X,-box.Y-box.Height*.5f);
        mask.FillPath(&ink,&glyphs);
        if (stroke!=0) {
            Pen edge(Color(stroke<0 ? 0 : alpha,GetRValue(text),GetGValue(text),GetBValue(text)),std::abs(stroke));
            edge.SetLineJoin(LineJoinRound);
            mask.DrawPath(&edge,&glyphs);
        }
    }
    const auto state=g.Save();
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(&layer,Rect(0,0,width,height),0,0,width*samples,height*samples,UnitPixel);
    g.Restore(state);
}

LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp)
{
    const HWND owner=GetWindow(h,GW_OWNER);
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        if (gS.dragMoveEnable && owner && !closing) {
            // Let the metrics window run the native move loop and save the shared position.
            POINT pt=PtFromLParamClient(lp);
            if (ClientToScreen(h,&pt))
                return SendMessageW(owner,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pt.x,pt.y));
        }
        break;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU: ShowContextMenu(owner); return 0;
    case WM_LBUTTONDBLCLK: PostMessageW(owner,WM_COMMAND,IDM_TRAY_SHOW_SETTINGS,0); return 0;
    case WM_CLOSE: PostMessageW(owner,WM_COMMAND,IDM_CLOCK_OFF,0); return 0;
    }
    return DefWindowProcW(h,msg,wp,lp);
}

HWND create(HWND owner)
{
    WNDCLASSW c{};
    c.hInstance=GetModuleHandleW(nullptr);
    c.lpszClassName=L"MONCLOCK";
    c.style=CS_DBLCLKS;
    c.lpfnWndProc=proc;
    c.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassW(&c) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,c.lpszClassName,L"Clock",
        WS_POPUP,0,0,0,0,owner,nullptr,c.hInstance,nullptr);
}

bool paint(HWND window,const RECT& target,int dpi,const SYSTEMTIME& local)
{
    SIZE size{target.right-target.left,target.bottom-target.top};
    POINT dest{target.left,target.top},origin{};
    BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=size.cx;
    info.bmiHeader.biHeight=-size.cy;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    void* bits{};
    HDC dc=CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HBITMAP image=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    bool ok=false;
    if (image && bits) {
        {
            Gdiplus::Bitmap buffer(size.cx,size.cy,4*size.cx,PixelFormat32bppPARGB,static_cast<BYTE*>(bits));
            Gdiplus::Graphics graphics(&buffer);
            draw(graphics,size.cx,size.cy,dpi,local);
        }
        auto previous=SelectObject(dc,image);
        if (previous && previous!=HGDI_ERROR) {
            ok=UpdateLayeredWindow(window,nullptr,&dest,&size,dc,&origin,0,&blend,ULW_ALPHA)!=FALSE;
            SelectObject(dc,previous);
        }
    }
    if (image) DeleteObject(image);
    DeleteDC(dc);
    return ok;
}

// Reuse the widget timer. Rebuild the clock surface only on a minute or style change.
void sync(bool force=false)
{
    if (!gGui || !gGui->hwndWidget || closing) return;
    auto& clock=gGui->hwndClock;
    const HWND owner=gGui->hwndWidget;
    if (hidden || !gS.showClock || !IsWindowVisible(owner)) {
        if (clock && IsWindowVisible(clock)) ShowWindow(clock,SW_HIDE);
        return;
    }
    RECT rect{};
    if (!GetWindowRect(owner,&rect)) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const int dpi=WidgetDpi();
    const auto& colors=Palette::active;
    auto stamp=std::make_tuple(now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,dpi,
        colors.panel,colors.text,colors.border,Palette::opacity(),gS.textAlphaPct,gS.borderEnable,
        gS.borderPx,gS.cornerRadiusPx,WidgetSettings::t.high,position(),gS.clockWeight,gS.clockSize,gS.topmost);
    static decltype(stamp) last{};
    static RECT anchor{},previous{};
    static LOGFONTW previousFont{};
    const bool refresh=force || !clock || !IsWindowVisible(clock) || last!=stamp ||
        previousFont.lfItalic!=gS.fontMain.lfItalic ||
        wcscmp(previousFont.lfFaceName,gS.fontMain.lfFaceName)!=0;
    if (!refresh && EqualRect(&anchor,&rect)) return;
    MONITORINFO screen{};
    screen.cbSize=sizeof(screen);
    if (!GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&screen)) return;
    const auto layout=arrange(rect,screen.rcWork,dpi,position(),dragging);
    const RECT& target=layout.clock;
    // A display change may still require repositioning the owner.
    if (layout.widgetLeft!=rect.left || layout.widgetTop!=rect.top || IsRectEmpty(&target)) {
        if (clock && IsWindowVisible(clock)) ShowWindow(clock,SW_HIDE);
        return;
    }
    if (!clock) clock=create(owner);
    if (!clock) return;
    if (refresh || target.right-target.left!=previous.right-previous.left ||
        target.bottom-target.top!=previous.bottom-previous.top) {
        if (!paint(clock,target,dpi,now)) return;
        if (!IsWindowVisible(clock)) ShowWindow(clock,SW_SHOWNOACTIVATE);
    } else if (!EqualRect(&target,&previous)) {
        if (!SetWindowPos(clock,nullptr,target.left,target.top,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE)) return;
    }
    last=stamp;
    previousFont=gS.fontMain;
    anchor=rect;
    previous=target;
}
} // namespace ClockWidget

// Coalesce display changes during exclusive fullscreen transitions.
namespace {
constexpr UINT_PTR positionTimer=2;
bool placing{}, settleAgain{};
RECT dragStart{};
HMONITOR dragDisplay{};
POINT clockOffset{};
SIZE requested{};
LayoutMode requestedLayout=LayoutMode::Vertical;
ClockPosition requestedClock=ClockPosition::Off;
int requestedClockSize{};

void schedulePlacement(HWND hwnd, bool settle=true)
{
    if (closing || dragging) return;
    settleAgain=settleAgain || settle;
    SetTimer(hwnd,positionTimer,200,nullptr);
}

WidgetPlacement::Screen describe(HMONITOR monitor)
{
    MONITORINFOEXW info{};
    info.cbSize=sizeof(info);
    if (!GetMonitorInfoW(monitor,&info) || info.rcWork.left>=info.rcWork.right ||
        info.rcWork.top>=info.rcWork.bottom) return {};
    WidgetPlacement::Screen screen{info.rcWork,info.szDevice,{}};
    DISPLAY_DEVICEW device{};
    device.cb=sizeof(device);
    // Use the device interface when Windows reports one.
    for (DWORD i=0;EnumDisplayDevicesW(info.szDevice,i,&device,EDD_GET_DEVICE_INTERFACE_NAME);++i) {
        if ((device.StateFlags & DISPLAY_DEVICE_ACTIVE) && *device.DeviceID) {
            screen.id=device.DeviceID;
            break;
        }
    }
    return screen;
}

BOOL CALLBACK collectScreen(HMONITOR mon,HDC,LPRECT,LPARAM data)
{
    auto& displays=*reinterpret_cast<std::vector<WidgetPlacement::Screen>*>(data);
    auto screen=describe(mon);
    if (!screen.name.empty()) displays.push_back(std::move(screen));
    return TRUE;
}

void desiredSize(int& width,int& height)
{
    ComputeDesiredWidgetSize(width,height);
    if (!gS.autoSize) {
        width=MaxInt(width,gS.winW);
        height=MaxInt(height,gS.winH);
    }
}

// Only a deliberate drag or initial migration changes the saved anchor.
void ApplyWidgetRect(HWND hwnd, const POINT* manual=nullptr, HMONITOR draggedTo=nullptr)
{
    if (!hwnd || placing || dragging || closing) return;
    const bool capture=manual || !gS.placement.valid();
    const POINT wanted=manual ? *manual : POINT{gS.posX,gS.posY};
    int width{},height{};
    desiredSize(width,height);
    WidgetPlacement::Screen screen;
    if (capture) {
        // Use the origin when the requested size spans several displays.
        screen=describe(draggedTo ? draggedTo : MonitorFromPoint(wanted,MONITOR_DEFAULTTONEAREST));
    } else {
        std::vector<WidgetPlacement::Screen> displays;
        EnumDisplayMonitors(nullptr,nullptr,collectScreen,reinterpret_cast<LPARAM>(&displays));
        if (auto match=WidgetPlacement::find(displays,gS.placement)) screen=*match;
        else screen=describe(MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY));
    }
    if (screen.name.empty()) return;
    const RECT& area=screen.work;
    placing=true;
    // Moving between monitors updates window DPI after SetWindowPos.
    for (int pass=0;pass<2;++pass) {
        const int dpi=WidgetDpi();
        desiredSize(width,height);
        requested={width,height};
        width=std::min(width,int(area.right-area.left));
        height=std::min(height,int(area.bottom-area.top));
        auto reference=capture ? WidgetPlacement::capture(screen,wanted,width,height,dpi) : gS.placement;
        auto pt=WidgetPlacement::locate(reference,area,width,height,dpi);
        if (!capture)
            pt=ClockWidget::alignEdges(reference,area,{pt.x,pt.y,pt.x+width,pt.y+height},dpi);
        const auto side=ClockWidget::position();
        const auto layout=ClockWidget::arrange({pt.x,pt.y,pt.x+width,pt.y+height},area,dpi,side);
        if (!SetWindowPos(hwnd,gS.topmost?HWND_TOPMOST:HWND_NOTOPMOST,
            layout.widgetLeft,layout.widgetTop,width,height,SWP_NOACTIVATE)) {
            requested={};
            break;
        }
        if (dpi!=WidgetDpi() && pass==0) continue;
        requestedLayout=gS.layout;
        requestedClock=side;
        requestedClockSize=gS.clockSize;
        clockOffset={layout.widgetLeft-pt.x,layout.widgetTop-pt.y};
        // Older profiles only stored free travel. Preserve their first
        // displayed position before tracking content and display sizes separately.
        if (!capture && !reference.workWidth && screen.name==reference.name && dpi==reference.dpi) {
            gS.placement=WidgetPlacement::capture(screen,pt,width,height,dpi);
            gS.placementLayout=gS.layout;
        }
        if (capture) {
            gS.placement=reference;
            gS.placementLayout=gS.layout;
            gS.posX=pt.x;
            gS.posY=pt.y;
            if (manual) SaveWidgetPosition();
        }
        break;
    }
    placing=false;
    ApplyWidgetRegion(hwnd);
    ClockWidget::sync(true);
    if (gGui) WidgetSettings::requestWallpaper(gGui->hwndSettings);
}
} // namespace

static LRESULT CALLBACK WidgetProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (taskbarCreated && msg == taskbarCreated) {
        TrayRemove(hwnd);
        TrayAdd(hwnd);
        if (hidden && gGui && !gGui->trayAdded) {
            hidden=false;
            ShowWindow(hwnd,SW_SHOWNOACTIVATE);
            GuiRequestRedraw();
        }
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        TrayAdd(hwnd);
        WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
        if (!SetTimer(hwnd, kTimerId, 500, nullptr)) return -1;
        return 0;

    case WM_DPICHANGED:
    {
        // Commit a new anchor only after the drag ends.
        const auto* r=reinterpret_cast<const RECT*>(lParam);
        if (dragging && r)
            SetWindowPos(hwnd,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,
                         SWP_NOZORDER|SWP_NOACTIVATE);
        else if (!placing) schedulePlacement(hwnd);
        return 0;
    }
    case WM_DISPLAYCHANGE:
        schedulePlacement(hwnd);
        MetricsReset();
        return 0;
    case WM_TIMECHANGE:
        ClockWidget::sync(true);
        return 0;
    case WM_SETTINGCHANGE:
        ClockWidget::sync(true);
        if (wParam==SPI_SETWORKAREA) schedulePlacement(hwnd);
        break;
    case WM_WTSSESSION_CHANGE:
    case WM_POWERBROADCAST:
        if (msg == WM_WTSSESSION_CHANGE || wParam == PBT_APMSUSPEND ||
            wParam == PBT_APMRESUMEAUTOMATIC) {
            Gaming::Stop();
            MetricsReset();
            schedulePlacement(hwnd);
        }
        return TRUE;
    case WM_APP + 66:
        Gaming::Focus();
        return 0;

    case WM_NCHITTEST:
    {
        LRESULT ht = DefWindowProcW(hwnd, msg, wParam, lParam);

        if (ht == HTCLIENT && gS.dragMoveEnable)
        {
            POINT ptScreen{ (int)(short)LOWORD(lParam), (int)(short)HIWORD(lParam) };
            POINT pt = ptScreen;
            ScreenToClient(hwnd, &pt);

            RECT rc{};
            GetClientRect(hwnd, &rc);
            int W = rc.right - rc.left;
            int H = rc.bottom - rc.top;

            const int pxMain = WidgetRowPx();

            int enabledCount = CountEnabledMetrics();
            const bool horizontal = (gS.layout == LayoutMode::Horizontal);

            RECT brc = GetGamingButtonRect(W, H, pxMain, enabledCount, horizontal);
            if (gS.showGamingBtn != 0 && !RectIsZero(brc) && PtInRectClient(brc, pt.x, pt.y))
                return HTCLIENT;

            return HTCAPTION;
        }

        return ht;
    }

    case WM_LBUTTONUP:
    {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;

        const int pxMain = WidgetRowPx();

        int enabledCount = CountEnabledMetrics();
        const bool horizontal = (gS.layout == LayoutMode::Horizontal);

        RECT brc = GetGamingButtonRect(W, H, pxMain, enabledCount, horizontal);
        POINT pt = PtFromLParamClient(lParam);

        if (gS.showGamingBtn != 0 && !RectIsZero(brc) && PtInRectClient(brc, pt.x, pt.y))
        {
            Gaming::Toggle(hwnd);
            GuiRequestRedraw();
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam==positionTimer) {
            KillTimer(hwnd,positionTimer);
            if (!closing && !dragging) {
                ApplyWidgetRect(hwnd);
                GuiRequestRedraw();
                // Windows can move windows again after the first notification.
                if (settleAgain) {
                    settleAgain=false;
                    SetTimer(hwnd,positionTimer,1200,nullptr);
                }
            }
            return 0;
        }
        if (wParam == kTimerId && !closing) {
            const bool economy=hidden && !Gaming::Running() && !(Gaming::AutoEnabled() && Gaming::Pid());
            const bool fresh=TickMetrics(gSnap,economy,Gaming::Pid());
            Gaming::Tick(hwnd,gSnap,fresh);
            Update::Tick(hwnd,Gaming::Blocked());
            if (!hidden && fresh) GuiRequestRedraw();
            else if (!hidden) ClockWidget::sync();
        }
        return 0;
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (!wParam) return 0;
        [[fallthrough]];
    case WM_CLOSE:
        // Keep window handles valid until the workers stop.
        if (!closing) {
            closing = true;
            KillTimer(hwnd, kTimerId);
            Gaming::Stop();
        }
        EndMenu();
        PostQuitMessage(0);
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU)
        {
            ShowContextMenu(hwnd);
            return 0;
        }
        if (lParam == WM_LBUTTONDBLCLK)
        {
            if (gGui && gGui->hwndSettings)
            {
                BOOL vis = IsWindowVisible(gGui->hwndSettings);
                if(vis) WidgetSettings::close(gGui->hwndSettings);
                else WidgetSettings::show(gGui->hwndSettings);
            }
            return 0;
        }
        return 0;

    case WM_NCLBUTTONDBLCLK:
    case WM_LBUTTONDBLCLK:
        if (gGui && gGui->hwndSettings) WidgetSettings::show(gGui->hwndSettings);
        return 0;
    // The draggable widget returns HTCAPTION. Handle its non-client mouse
    // messages here so Windows cannot substitute the system window menu.
    case WM_NCRBUTTONDOWN:
    case WM_NCRBUTTONDBLCLK:
        return 0;
    case WM_NCRBUTTONUP:
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU:
        ShowContextMenu(hwnd);
        return 0;

    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDM_TRAY_SHOW_SETTINGS:
            if (gGui && gGui->hwndSettings) WidgetSettings::show(gGui->hwndSettings);
            return 0;
        case WidgetSettings::greenGraphs:
            if (gGui && gGui->hwndSettings) {
                WidgetSettings::command(gGui->hwndSettings,WidgetSettings::greenGraphs);
                SaveSettings();
            }
            return 0;
        case IDM_CLOCK_OFF:
        case IDM_CLOCK_ABOVE:
        case IDM_CLOCK_BELOW:
        case IDM_CLOCK_LEFT:
        case IDM_CLOCK_RIGHT:
            if (const auto* item=WidgetSettings::clockButton(LOWORD(wParam)))
                gS.selectClockPosition(item->side);
            else gS.selectClockPosition(ClockPosition::Off);
            GuiRequestRedraw();
            if (gGui && gGui->hwndSettings)
                WidgetSettings::layout(gGui->hwndSettings);
            SaveSettings();
            return 0;
        case IDM_TRAY_CHECK_UPDATES:
            Update::Request(hwnd,Gaming::Blocked());
            return 0;
        case IDM_GAME:
            Gaming::Menu(hwnd);
            GuiRequestRedraw();
            return 0;
        case IDM_HIDE:
            if (gGui && gGui->trayAdded) {
                hidden = !hidden;
                ShowWindow(hwnd,hidden ? SW_HIDE : SW_SHOWNOACTIVATE);
                if (!hidden) GuiRequestRedraw();
                else ClockWidget::sync();
            }
            return 0;
        case IDM_TRAY_EXIT:
            PostMessageW(hwnd, WM_CLOSE,0,0);
            return 0;
        }
        break;

    case WM_ENTERSIZEMOVE:
        KillTimer(hwnd,positionTimer);
        settleAgain=false;
        dragDisplay=MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST);
        dragging=GetWindowRect(hwnd,&dragStart)!=FALSE;
        return 0;

    case WM_SIZE:
    case WM_MOVE:
        if (dragging) ClockWidget::sync();
        // A move initiated by the OS must not overwrite the saved anchor.
        if (!dragging && !placing && gGui && gGui->hwndWidget && !IsIconic(hwnd))
            schedulePlacement(hwnd,false);
        return 0;

    case WM_EXITSIZEMOVE:
    {
        RECT wr{};
        const bool changed=dragging && GetWindowRect(hwnd,&wr) &&
            (wr.left!=dragStart.left || wr.top!=dragStart.top);
        dragging=false;
        const auto display=changed ? MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST) : nullptr;
        POINT pt{wr.left,wr.top};
        // Preserve the saved anchor on any axis the user did not move.
        if (changed && display==dragDisplay) {
            if (wr.left==dragStart.left) pt.x-=clockOffset.x;
            if (wr.top==dragStart.top) pt.y-=clockOffset.y;
        }
        ApplyWidgetRect(hwnd,changed?&pt:nullptr,display);
        GuiRequestRedraw();
        return 0;
    }

    case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
        KillTimer(hwnd,positionTimer);
        WTSUnRegisterSessionNotification(hwnd);
        TrayRemove(hwnd);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// Public API
// ============================================================================

bool GuiInit(HINSTANCE hInst, GuiState& io)
{
    gGui = &io;
    Modern::colorMode = gS.colorMode;

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    // Register Widget
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = hInst;
    wc.lpfnWndProc = WidgetProc;
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = kWidgetClass;
    wc.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_MONITORING));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(IDI_SMALL), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    // Register Settings
    WNDCLASSEXW sc{};
    sc.cbSize = sizeof(sc);
    sc.hInstance = hInst;
    sc.lpfnWndProc = WidgetSettings::proc;
    sc.lpszClassName = kSettingsClass;
    sc.hIcon = wc.hIcon;
    sc.hIconSm = wc.hIconSm;
    sc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    sc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&sc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    // Widget window
    io.hwndWidget = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED,
        kWidgetClass, L"Performance Monitor",
        WS_POPUP,
        gS.posX, gS.posY, gS.winW, gS.winH,
        nullptr, nullptr, hInst, nullptr);

    if (!io.hwndWidget) return false;

    // Settings window (owned toolwindow)
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;

    io.hwndSettings = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT,
        kSettingsClass,
        L"Performance Monitor",
        style,
        gS.posX, gS.posY, 460, 530,
        io.hwndWidget,
        nullptr, hInst, nullptr
    );

    if (!io.hwndSettings) return false;
    ApplyWidgetRect(io.hwndWidget);

    ShowWindow(io.hwndWidget, SW_SHOWNOACTIVATE);
    UpdateWindow(io.hwndWidget);

    TickMetrics(gSnap);

    GuiRequestRedraw();

    return true;
}

void GuiShutdown(GuiState& io)
{
    if (io.hwndClock) { DestroyWindow(io.hwndClock); io.hwndClock=nullptr; }
    if (io.hwndSettings) { DestroyWindow(io.hwndSettings); io.hwndSettings = nullptr; }
    if (io.hwndWidget) { DestroyWindow(io.hwndWidget);   io.hwndWidget = nullptr; }

    io.trayIcon = nullptr;
    io.trayAdded = false;

    FreeRenderCache();

    gGui = nullptr;
}

void GuiRequestRedraw()
{
    if (!gGui || !gGui->hwndWidget) return;

    int wantW{},wantH{};
    desiredSize(wantW,wantH);
    const bool clockChanged=requestedClock!=ClockWidget::position() ||
        (gS.showClock && requestedClockSize!=gS.clockSize);
    if (!dragging && (wantW!=requested.cx || wantH!=requested.cy || requestedLayout!=gS.layout || clockChanged))
        ApplyWidgetRect(gGui->hwndWidget);
    ApplyWidgetRegion(gGui->hwndWidget);
    if (!hidden) RenderWidget(gGui->hwndWidget);
    ClockWidget::sync();
}

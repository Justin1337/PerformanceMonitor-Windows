#include "Config.h"
#include "Tools.h"

// ============================================================================
// Config.cpp — Settings + INI
// ============================================================================

Settings gS{};
constexpr uint32_t defaultMetrics = MET_CPU | MET_RAM | MET_GPU | MET_DISK | MET_NET;
constexpr uint32_t defaultGraphs = MET_CPU | MET_RAM | MET_GPU;
uint32_t gMetricEnabled = defaultMetrics;
uint32_t gMetricGraphs = defaultGraphs;

static DWORD StoreColor(COLORREF c) { return (DWORD)c; }
static COLORREF ParseColor(DWORD v) { return (COLORREF)(v & 0x00FFFFFF); }

static int ReadIniInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int defv)
{
    return (int)GetPrivateProfileIntW(sec, key, defv, ini.c_str());
}
static void WriteIniInt(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, int v)
{
    wchar_t buf[16]{};
    swprintf_s(buf, L"%d", v);
    WritePrivateProfileStringW(sec, key, buf, ini.c_str());
}
static std::wstring ReadIniStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const wchar_t* defv)
{
    wchar_t buf[512]{}; GetPrivateProfileStringW(sec, key, defv, buf, 512, ini.c_str());
    return buf;
}
static void WriteIniStr(const std::wstring& ini, const wchar_t* sec, const wchar_t* key, const std::wstring& v)
{
    WritePrivateProfileStringW(sec, key, v.c_str(), ini.c_str());
}

// Keep posX and posY for compatibility. Import changes made by legacy versions.
static WidgetPlacement::Anchor ReadWidgetPosition(const std::wstring& ini)
{
    const auto sec=L"WidgetPosition";
    if (ReadIniInt(ini,sec,L"version",0)!=1 ||
        ReadIniInt(ini,sec,L"baseX",INT_MIN)!=gS.posX || ReadIniInt(ini,sec,L"baseY",INT_MIN)!=gS.posY)
        return {};
    WidgetPlacement::Anchor a{ReadIniStr(ini,sec,L"display",L""),
        ReadIniStr(ini,sec,L"monitor",L""), ReadIniInt(ini,sec,L"x",-1),
        ReadIniInt(ini,sec,L"y",-1), ReadIniInt(ini,sec,L"freeX",-1),
        ReadIniInt(ini,sec,L"freeY",-1), ReadIniInt(ini,sec,L"dpi",0),
        ReadIniInt(ini,sec,L"workWidth",0), ReadIniInt(ini,sec,L"workHeight",0)};
    return a.valid()?a:WidgetPlacement::Anchor{};
}

void SaveWidgetPosition()
{
    const auto ini=GetAppDataIniPath();
    WriteIniInt(ini,L"Widget",L"posX",gS.posX);
    WriteIniInt(ini,L"Widget",L"posY",gS.posY);
    const auto& a=gS.placement;
    if (!a.valid()) return;
    // Store the anchor separately. Temporary window or display changes do not update it.
    std::wstring section;
    auto add=[&](const wchar_t* key,const std::wstring& text) {
        section+=key;
        section+=L'=';
        section+=text;
        section+=L'\0';
    };
    add(L"version",L"1");
    add(L"display",a.name);
    add(L"monitor",a.id);
    add(L"baseX",std::to_wstring(gS.posX));
    add(L"baseY",std::to_wstring(gS.posY));
    add(L"x",std::to_wstring(a.x));
    add(L"y",std::to_wstring(a.y));
    add(L"freeX",std::to_wstring(a.freeX));
    add(L"freeY",std::to_wstring(a.freeY));
    add(L"dpi",std::to_wstring(a.dpi));
    add(L"workWidth",std::to_wstring(a.workWidth));
    add(L"workHeight",std::to_wstring(a.workHeight));
    add(L"layout",std::to_wstring(static_cast<int>(gS.placementLayout)));
    // c_str supplies the second null terminator required by the Windows string list.
    if (!WritePrivateProfileSectionW(L"WidgetPosition",section.c_str(),ini.c_str()))
        OutputDebugStringW(L"Could not save the widget position.\n");
}

void Settings::SetDefaultFonts()
{
    ZeroMemory(&fontMain, sizeof(fontMain));
    wcscpy_s(fontMain.lfFaceName, L"Segoe UI");
    fontMain.lfHeight = -18;
    fontMain.lfWeight = FW_SEMIBOLD;
    fontMain.lfQuality = CLEARTYPE_QUALITY;

    ZeroMemory(&fontGraph, sizeof(fontGraph));
    wcscpy_s(fontGraph.lfFaceName, L"Segoe UI");
    fontGraph.lfHeight = -14;
    fontGraph.lfWeight = FW_NORMAL;
    fontGraph.lfQuality = CLEARTYPE_QUALITY;
}

std::wstring GetAppDataIniPath()
{
    wchar_t appdata[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"settings.ini";

    std::wstring dir = std::wstring(appdata) + L"\\MonitoringWidget";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\settings.ini";
}

void LoadSettings()
{
    gS = Settings{};
    gS.SetDefaultFonts();
    const std::wstring ini = GetAppDataIniPath();
    const wchar_t* sec = L"Widget";

    const bool savedColors = ReadIniInt(ini,sec,L"bgColor",-1) != -1 ||
        ReadIniInt(ini,sec,L"buttonColor",-1) != -1;
    gS.colorMode = ClampInt(ReadIniInt(ini,sec,L"colorMode",0),0,2);
    gS.palette = ClampInt(ReadIniInt(ini,sec,L"palette",savedColors ? 0 : 2),0,5);
    gS.presetOpacity = ClampInt(ReadIniInt(ini,sec,L"presetOpacity",90),0,100);
    gS.cutoffPct = ClampInt(ReadIniInt(ini, sec, L"cutoffPct", 90), 1, 100);
    gS.bgAlphaPct = ClampInt(ReadIniInt(ini, sec, L"bgAlphaPct", 65), 0, 100);
    gS.textAlphaPct = ClampInt(ReadIniInt(ini, sec, L"textAlphaPct", 100), 0, 100);
    gS.graphAlphaPct = ClampInt(ReadIniInt(ini, sec, L"graphAlphaPct", 100), 0, 100);
    gS.greenGraphs = ReadIniInt(ini,sec,L"greenGraphs",1) != 0;
    gS.graphColor = ParseColor((DWORD)ReadIniInt(ini, sec, L"graphColor", (int)StoreColor(gS.graphColor)));

    gS.textColor = ParseColor((DWORD)ReadIniInt(ini, sec, L"textColor", (int)StoreColor(gS.textColor)));
    gS.warnColor = ParseColor((DWORD)ReadIniInt(ini, sec, L"warnColor", (int)StoreColor(gS.warnColor)));
    gS.bgColor = ParseColor((DWORD)ReadIniInt(ini, sec, L"bgColor", (int)StoreColor(gS.bgColor)));

    auto optionalColor = [&](const wchar_t* name) -> COLORREF {
        const int c = ReadIniInt(ini, sec, name, -1);
        return (c >= 0 && c <= 0x00ffffff) ? COLORREF(c) : CLR_INVALID;
    };
    gS.buttonColor = optionalColor(L"buttonColor");
    gS.gamingButtonColor = optionalColor(L"gamingButtonColor");

    gS.borderEnable = ReadIniInt(ini, sec, L"borderEnable", 1) != 0;
    gS.borderColor = ParseColor((DWORD)ReadIniInt(ini, sec, L"borderColor", (int)StoreColor(gS.borderColor)));
    gS.borderPx = ClampInt(ReadIniInt(ini, sec, L"borderPx", 1), 0, 20);

    gS.winW = ClampInt(ReadIniInt(ini, sec, L"winW", 220), 120, 4096);
    gS.winH = ClampInt(ReadIniInt(ini, sec, L"winH", 90), 60, 2160);
    gS.posX = ClampInt(ReadIniInt(ini, sec, L"posX", 40),-1000000,1000000);
    gS.posY = ClampInt(ReadIniInt(ini, sec, L"posY", 40),-1000000,1000000);
    gS.placement = ReadWidgetPosition(ini);

    gS.topmost = ReadIniInt(ini, sec, L"topmost", 1) != 0;
    gS.dragMoveEnable = ReadIniInt(ini, sec, L"dragMoveEnable", 0) != 0;

    gS.clockSize = ClampInt(ReadIniInt(ini, sec, L"clockSize", 85), 40, 120);
    gS.clockWeight = ClampInt(ReadIniInt(ini, sec, L"clockWeight", 0), 0, 5);
    gS.showClock = ReadIniInt(ini, sec, L"showClock", 0) != 0;
    gS.clockPosition = ReadIniInt(ini, sec, L"clockPosition", 1) == 2 ? ClockPosition::Below : ClockPosition::Above;
    const int horizontal = ReadIniInt(ini, sec, L"horizontalClockPosition", 0);
    gS.horizontalClockPosition = horizontal >= static_cast<int>(ClockPosition::Above) &&
        horizontal <= static_cast<int>(ClockPosition::Right)
        ? static_cast<ClockPosition>(horizontal) : ClockPosition::Off;
    gS.layout = (LayoutMode)ClampInt(ReadIniInt(ini, sec, L"layout", 0), 0, 1);
    // Older profiles only recorded the current layout.
    const int origin=ReadIniInt(ini,L"WidgetPosition",L"layout",static_cast<int>(gS.layout));
    gS.placementLayout=origin==0 || origin==1 ? static_cast<LayoutMode>(origin) : gS.layout;
    gS.cornerRadiusPx = ClampInt(ReadIniInt(ini, sec, L"cornerRadiusPx", 0), 0, 60);

    const auto savedMetrics = uint32_t(ReadIniInt(ini, sec, L"metricEnabled", int(defaultMetrics)));
    gMetricEnabled = savedMetrics & kAllMetrics;
    gMetricGraphs = ReadIniInt(ini, sec, L"metricGraphs", int(defaultGraphs & gMetricEnabled)) & kAllMetrics;
    // Older versions allowed an explicit graph selection on a hidden metric.
    gMetricEnabled |= gMetricGraphs;
    // Keep the widget usable if a profile only selected a retired reading.
    if (!gMetricEnabled && (savedMetrics & ~kAllMetrics)) gMetricEnabled = MET_CPU;

    // Fonts
    {
        std::wstring face = ReadIniStr(ini, sec, L"fontMainFace", gS.fontMain.lfFaceName);
        wcsncpy_s(gS.fontMain.lfFaceName, face.c_str(), LF_FACESIZE - 1);
        gS.fontMain.lfHeight = ReadIniInt(ini, sec, L"fontMainHeight", gS.fontMain.lfHeight);
        gS.fontMain.lfWeight = ReadIniInt(ini, sec, L"fontMainWeight", gS.fontMain.lfWeight);
        gS.fontMain.lfItalic = (BYTE)(ReadIniInt(ini, sec, L"fontMainItalic", 0) ? 1 : 0);
        gS.fontMain.lfQuality = CLEARTYPE_QUALITY;
    }
    {
        std::wstring face = ReadIniStr(ini, sec, L"fontGraphFace", gS.fontGraph.lfFaceName);
        wcsncpy_s(gS.fontGraph.lfFaceName, face.c_str(), LF_FACESIZE - 1);
        gS.fontGraph.lfHeight = ReadIniInt(ini, sec, L"fontGraphHeight", gS.fontGraph.lfHeight);
        gS.fontGraph.lfWeight = ReadIniInt(ini, sec, L"fontGraphWeight", gS.fontGraph.lfWeight);
        gS.fontGraph.lfItalic = (BYTE)(ReadIniInt(ini, sec, L"fontGraphItalic", 0) ? 1 : 0);
        gS.fontGraph.lfQuality = CLEARTYPE_QUALITY;
        // Keep a separately chosen font on upgrade. The old default follows the value font.
        const bool original = !_wcsicmp(gS.fontGraph.lfFaceName,L"Segoe UI") &&
            gS.fontGraph.lfHeight==-14 && gS.fontGraph.lfWeight==FW_NORMAL && !gS.fontGraph.lfItalic;
        gS.matchValueFont = ReadIniInt(ini,sec,L"matchValueFont",original) != 0;
    }

    // Gaming button and mode
    gS.showGamingBtn = ClampInt(ReadIniInt(ini, sec, L"showGamingBtn", gS.showGamingBtn), 0, 1);
    gS.autoSize = ReadIniInt(ini, sec, L"autoSize", gS.autoSize) != 0;
}

void SaveSettings()
{
    const std::wstring ini = GetAppDataIniPath();
    const wchar_t* sec = L"Widget";

    WriteIniInt(ini, sec, L"colorMode", gS.colorMode);
    WriteIniInt(ini, sec, L"palette", gS.palette);
    WriteIniInt(ini, sec, L"presetOpacity", gS.presetOpacity);
    WriteIniInt(ini, sec, L"cutoffPct", gS.cutoffPct);
    WriteIniInt(ini, sec, L"bgAlphaPct", gS.bgAlphaPct);
    WriteIniInt(ini, sec, L"textAlphaPct", gS.textAlphaPct);
    WriteIniInt(ini, sec, L"graphAlphaPct", gS.graphAlphaPct);

    WriteIniInt(ini, sec, L"textColor", (int)StoreColor(gS.textColor));
    WriteIniInt(ini, sec, L"warnColor", (int)StoreColor(gS.warnColor));
    WriteIniInt(ini, sec, L"bgColor", (int)StoreColor(gS.bgColor));

    WriteIniInt(ini, sec, L"buttonColor", (int)gS.buttonColor);
    WriteIniInt(ini, sec, L"gamingButtonColor", (int)gS.gamingButtonColor);

    WriteIniInt(ini, sec, L"borderEnable", gS.borderEnable ? 1 : 0);
    WriteIniInt(ini, sec, L"borderColor", (int)StoreColor(gS.borderColor));
    WriteIniInt(ini, sec, L"borderPx", gS.borderPx);

    WriteIniInt(ini, sec, L"winW", gS.winW);
    WriteIniInt(ini, sec, L"winH", gS.winH);
    SaveWidgetPosition();

    WriteIniInt(ini, sec, L"topmost", gS.topmost ? 1 : 0);
    WriteIniInt(ini, sec, L"dragMoveEnable", gS.dragMoveEnable ? 1 : 0);

    WriteIniInt(ini, sec, L"layout", (int)gS.layout);
    WriteIniInt(ini, sec, L"clockWeight", gS.clockWeight);
    WriteIniInt(ini, sec, L"clockSize", gS.clockSize);
    WriteIniInt(ini, sec, L"showClock", gS.showClock ? 1 : 0);
    WriteIniInt(ini, sec, L"clockPosition", static_cast<int>(gS.clockPosition));
    WriteIniInt(ini, sec, L"horizontalClockPosition", static_cast<int>(gS.horizontalClockPosition));

    WriteIniInt(ini, sec, L"metricEnabled", (int)gMetricEnabled);
    WriteIniInt(ini, sec, L"metricGraphs", (int)gMetricGraphs);

    WriteIniStr(ini, sec, L"fontMainFace", gS.fontMain.lfFaceName);
    WriteIniInt(ini, sec, L"fontMainHeight", gS.fontMain.lfHeight);
    WriteIniInt(ini, sec, L"fontMainWeight", gS.fontMain.lfWeight);
    WriteIniInt(ini, sec, L"fontMainItalic", gS.fontMain.lfItalic ? 1 : 0);

    WriteIniStr(ini, sec, L"fontGraphFace", gS.fontGraph.lfFaceName);
    WriteIniInt(ini, sec, L"fontGraphHeight", gS.fontGraph.lfHeight);
    WriteIniInt(ini, sec, L"fontGraphWeight", gS.fontGraph.lfWeight);
    WriteIniInt(ini, sec, L"fontGraphItalic", gS.fontGraph.lfItalic ? 1 : 0);
    WriteIniInt(ini, sec, L"matchValueFont", gS.matchValueFont);
    WriteIniInt(ini, sec, L"greenGraphs", gS.greenGraphs);
    WriteIniInt(ini, sec, L"graphColor", (int)StoreColor(gS.graphColor));

    WriteIniInt(ini, sec, L"cornerRadiusPx", ClampInt(gS.cornerRadiusPx, 0, 60));

    // Gaming button and mode
    WriteIniInt(ini, sec, L"showGamingBtn", ClampInt(gS.showGamingBtn, 0, 1));
    WriteIniInt(ini, sec, L"gamingMode", 0);
    WriteIniInt(ini, sec, L"autoSize", gS.autoSize);
}

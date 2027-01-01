#pragma once
#include "Includes.h"

// ============================================================================
// Enums.h — Window IDs and metric flags
// ============================================================================

inline constexpr const wchar_t* kWidgetClass = L"MONWIDGET";
inline constexpr const wchar_t* kSettingsClass = L"MONSETTINGS";

inline constexpr UINT_PTR kTimerId = 1;
inline constexpr UINT     WM_TRAYICON = WM_APP + 10;
inline constexpr UINT     TRAY_ID = 1;

// Layout
enum class LayoutMode : int { Vertical = 0, Horizontal = 1 };
enum class ClockPosition : int { Off, Above, Below, Left, Right };

// Metrics
enum MetricBit : uint32_t {
    MET_CPU = 1u << 0,
    MET_RAM = 1u << 1,
    MET_GPU = 1u << 2,
    MET_DISK = 1u << 3,
    MET_NET = 1u << 4,
    MET_TEMP = 1u << 5,
};
inline constexpr uint32_t kAllMetrics =
    MET_CPU | MET_RAM | MET_GPU | MET_DISK | MET_NET | MET_TEMP;
inline constexpr int kMetricCount = 6;
static_assert(kAllMetrics == (1u << kMetricCount) - 1);

// Tray menu
enum TrayMenuId : int {
    IDM_TRAY_SHOW_SETTINGS = 2001,
    IDM_TRAY_EXIT = 2002,
    IDM_TRAY_CHECK_UPDATES = 2003,
    IDM_GAME = 2004,
    IDM_HIDE = 2005,
    IDM_AUTO_SIZE = 2006,
    IDM_GAME_BUTTON = 2007,
    IDM_CLOCK_OFF = 2008,
    IDM_CLOCK_ABOVE = 2009,
    IDM_CLOCK_BELOW = 2010,
    IDM_CLOCK_LEFT = 2011,
    IDM_CLOCK_RIGHT = 2012,
};

// Settings Controls IDs
enum CtrlId : int
{
    // Metric enable
    IDC_CHK_CPU = 3001,
    IDC_CHK_RAM = 3002,
    IDC_CHK_GPU = 3003,
    IDC_CHK_DISK = 3004,
    IDC_CHK_NET = 3005,
    IDC_CHK_TEMP = 3006,

    // Graph enable per metric
    IDC_G_CPU = 3011,
    IDC_G_RAM = 3012,
    IDC_G_GPU = 3013,
    IDC_G_DISK = 3014,
    IDC_G_NET = 3015,
    IDC_G_TEMP = 3016,

    // Layout
    IDC_RAD_VERT = 3021,
    IDC_RAD_HORZ = 3022,

    // Sliders
    IDC_SLD_BG_ALPHA = 3031,
    IDC_SLD_TEXT_ALPHA = 3032,
    IDC_SLD_GRAPH_ALPHA = 3033,

    // Buttons
    IDC_BTN_HIDE = 3042,

    IDC_CHK_DRAGMOVE = 3201,
    IDC_BTN_AUTOSTART = 3202,
    IDC_SLD_RADIUS = 3203,
};

// Colors and fonts
#define IDC_BTN_BGCOL        4101
#define IDC_BTN_TEXTCOL      4102
#define IDC_BTN_GRAPHCOL     4103
#define IDC_BTN_FONT_MAIN    4104
#define IDC_BTN_FONT_GRAPH   4105

#define IDC_CHK_TOPMOST      4111

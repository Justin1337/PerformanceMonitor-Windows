#pragma once
#include "Includes.h"
#include "Enums.h"
#include "WidgetPlacement.h"

// ============================================================================
// Widget settings and persistence
// ============================================================================

struct Settings
{
    LOGFONTW fontMain{};
    LOGFONTW fontGraph{};
    bool matchValueFont = true;
    bool greenGraphs = true;

    COLORREF textColor = RGB(230, 230, 230);
    COLORREF warnColor = RGB(255, 0, 0);
    COLORREF bgColor = RGB(0, 0, 0);
    COLORREF graphColor = RGB(230, 230, 230);

    // Modes follow Windows, force light, or force dark. The custom colors
    // stay in the profile when a paired palette is selected.
    int colorMode = 0, palette = 0, presetOpacity = 90;

    // CLR_INVALID follows the Windows accent or the widget background.
    COLORREF buttonColor = CLR_INVALID;
    COLORREF gamingButtonColor = CLR_INVALID;

    bool     borderEnable = true;
    COLORREF borderColor = RGB(255, 255, 255);
    int      borderPx = 1;

    int cutoffPct = 90;
    int bgAlphaPct = 65;   // Background opacity
    int textAlphaPct = 100;  // Text alpha
    int graphAlphaPct = 100;  // Graph alpha

    int updateMs = 1000;
    bool autoSize = false;

    int winW = 220;
    int winH = 90;
    int posX = 40;
    int posY = 40;
    WidgetPlacement::Anchor placement;
    LayoutMode placementLayout = LayoutMode::Vertical;

    int cornerRadiusPx = 0;   // 0..60 (INI int)

    bool topmost = true;
    bool dragMoveEnable = false;

    // Gaming button and mode
    int showGamingBtn = 1; // Show the button in the widget.
    // Active changes belong to the current session only.

    LayoutMode layout = LayoutMode::Vertical;
    bool showClock = false;
    int clockWeight = 0;
    int clockSize = 85; // Percentage of the original time size.
    ClockPosition clockPosition = ClockPosition::Above;
    // Inherit the previous shared position until a horizontal preference is set.
    ClockPosition horizontalClockPosition = ClockPosition::Off;

    ClockPosition preferredClockPosition(LayoutMode mode) const {
        return mode==LayoutMode::Horizontal && horizontalClockPosition!=ClockPosition::Off
            ? horizontalClockPosition : clockPosition;
    }
    ClockPosition preferredClockPosition() const { return preferredClockPosition(layout); }

    bool sideClock() const {
        const auto side=preferredClockPosition();
        return side==ClockPosition::Left || side==ClockPosition::Right;
    }

    void selectClockPosition(ClockPosition pos) {
        if (pos==ClockPosition::Off) {
            showClock=false;
            return;
        }
        if (layout==LayoutMode::Horizontal) horizontalClockPosition=pos;
        else if (pos==ClockPosition::Above || pos==ClockPosition::Below) clockPosition=pos;
        else return;
        showClock=true;
    }

    void SetDefaultFonts();
};

// Shared settings
extern Settings  gS;
extern uint32_t  gMetricEnabled; // Metrics selected for display
extern uint32_t  gMetricGraphs;  // Metrics with sparklines enabled

std::wstring GetAppDataIniPath();
void LoadSettings();
void SaveSettings();
void SaveWidgetPosition();

#pragma once
#include "Config.h"
#include "Modern.h"

namespace Palette {
enum Id { Custom, Desktop, Ocean, Mint, Iris, Sunset };
struct Colors {
    COLORREF panel, text, graph, alert, border, buttons, gaming;
};
inline Colors active{};
inline COLORREF wallpaper=CLR_INVALID;

inline COLORREF mix(COLORREF a,COLORREF b,int percent) {
    auto part=[=](int x,int y){return (x*(100-percent)+y*percent+50)/100;};
    return RGB(part(GetRValue(a),GetRValue(b)),part(GetGValue(a),GetGValue(b)),part(GetBValue(a),GetBValue(b)));
}

inline Colors base(int id,bool dark) {
    if (id==Custom)
        return {gS.bgColor,gS.textColor,gS.graphColor,gS.warnColor,gS.borderColor,gS.buttonColor,gS.gamingButtonColor};
    COLORREF tone{};
    switch(id) {
    case Desktop: tone=wallpaper==CLR_INVALID ? Modern::systemAccent() : wallpaper; break;
    case Mint:    tone=RGB(15,159,118); break;
    case Iris:    tone=RGB(139,95,220); break;
    case Sunset:  tone=RGB(231,97,48); break;
    default:      tone=RGB(25,126,218); break;
    }
    const auto shade=dark ? RGB(14,17,23) : RGB(252,253,255);
    const auto panel=mix(shade,tone,dark?14:7);
    const auto ink=dark ? RGB(246,249,255) : RGB(18,26,38);
    const auto accent=Modern::legibleAccent(tone,dark);
    const auto alert=dark ? RGB(255,154,144) : RGB(169,30,51);
    return {panel,ink,accent,alert,mix(panel,accent,39),accent,mix(panel,accent,dark?31:21)};
}
// Apply the override to previews and the widget without replacing saved colors.
inline Colors get(int id,bool dark) {
    auto c=base(id,dark);
    if (gS.greenGraphs)
        c.graph=Modern::luminance(c.panel)<.20 ? RGB(30,255,90) : RGB(0,104,46);
    return c;
}
inline void refresh(bool dark,bool high) {
    active=get(gS.palette,dark);
    Modern::customButtonColor=active.buttons;
    if (high) {
        const auto bg=GetSysColor(COLOR_WINDOW),fg=GetSysColor(COLOR_WINDOWTEXT);
        active={bg,fg,fg,fg,fg,GetSysColor(COLOR_HIGHLIGHT),GetSysColor(COLOR_HIGHLIGHT)};
    }
}
inline int& opacity() {
    return gS.palette==Custom ? gS.bgAlphaPct : gS.presetOpacity;
}
// An explicit color edit starts from the visible palette. Selecting a preset
// alone never overwrites the user's saved custom colors.
inline void beginEdit() {
    if (gS.palette==Custom) return;
    auto c=base(gS.palette,Modern::darkMode());
    gS.bgColor=c.panel;
    gS.textColor=c.text;
    gS.graphColor=c.graph;
    gS.warnColor=c.alert;
    gS.borderColor=c.border;
    gS.buttonColor=c.buttons;
    gS.gamingButtonColor=c.gaming;
    gS.bgAlphaPct=gS.presetOpacity;
    gS.palette=Custom;
}
}

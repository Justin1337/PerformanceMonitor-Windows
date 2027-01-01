#pragma once
#include "Modern.h"
#include "Palette.h"
#include "DesktopColor.h"
#include <future>
#include <chrono>
#include "Version.h"
#include "Tools.h"
#include "Gui.h"
#include "Update.h"
#include <shlobj.h>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

// Single window, owned by the UI thread. The widget keeps its own visual style.
namespace WidgetSettings {
using namespace Modern;
constexpr int pageMetrics=5101,pageStyle=5102,pageWindow=5103,pageThemes=5108;
constexpr int pages[]={pageMetrics,pageThemes,pageStyle,pageWindow};
constexpr int modeFirst=5110,paletteFirst=5120;
constexpr int greenGraphs=5126,matchValueFont=5127;
constexpr int order[]={Palette::Desktop,Palette::Ocean,Palette::Mint,Palette::Iris,Palette::Sunset,Palette::Custom};
constexpr const wchar_t* names[]={L"Custom",L"Desktop",L"Ocean",L"Mint",L"Iris",L"Sunset"};
constexpr const wchar_t* modes[]={L"System",L"Light",L"Dark"};
constexpr UINT_PTR wallpaperTimer=20;
inline std::future<COLORREF> pending;
inline HMONITOR display{};
inline bool dirty{};
inline bool isTab(int id) { return std::find(std::begin(pages),std::end(pages),id)!=std::end(pages); }
inline bool isMode(int id) { return id>=modeFirst && id<modeFirst+3; }
inline bool isPalette(int id) { return id>=paletteFirst && id<paletteFirst+6; }
constexpr int warnColor=5104, buttonSwatch=5105, gamingSwatch=5106, resetButtons=5107;
constexpr int panelWidth=456,panelHeight=526;
inline Theme t;
inline int page=pageMetrics;
inline bool placing{},startEnabled{},startupFolder{};
constexpr int checks[]={IDC_CHK_CPU,IDC_CHK_RAM,IDC_CHK_GPU,IDC_CHK_DISK,IDC_CHK_NET,IDC_CHK_TEMP};
constexpr int charts[]={IDC_G_CPU,IDC_G_RAM,IDC_G_GPU,IDC_G_DISK,IDC_G_NET,IDC_G_TEMP};
constexpr int bits[]={MET_CPU,MET_RAM,MET_GPU,MET_DISK,MET_NET,MET_TEMP};
constexpr const wchar_t* metrics[]={L"CPU usage",L"Memory",L"GPU usage",L"Disk activity",L"Network",L"GPU temperature"};
static_assert(_countof(checks)==kMetricCount && _countof(charts)==kMetricCount &&
              _countof(bits)==kMetricCount && _countof(metrics)==kMetricCount);
constexpr int metricRow=52;
constexpr int styles[]={IDC_BTN_BGCOL,IDC_BTN_TEXTCOL,IDC_BTN_GRAPHCOL,warnColor,IDC_BTN_FONT_MAIN,IDC_BTN_FONT_GRAPH};
constexpr int clockWeight=5129,clockSize=5130;
constexpr int sliders[]={IDC_SLD_BG_ALPHA,IDC_SLD_TEXT_ALPHA,IDC_SLD_GRAPH_ALPHA,IDC_SLD_RADIUS,clockWeight,clockSize};
constexpr const wchar_t* sliderLabels[]={L"Background opacity",L"Text opacity",L"Graph opacity",L"Corner radius",L"Time weight",L"Time size"};
constexpr const wchar_t* weights[]={L"Light",L"Semilight",L"Regular",L"Semibold",L"Bold",L"Black"};
static_assert(_countof(sliders)==_countof(sliderLabels));
constexpr int showClock=5128,behaviorRow=36,clockRow=4,clockSliderStep=28;
struct ClockButton { int id; ClockPosition side; const wchar_t* label; };
constexpr ClockButton clockButtons[]={
    {IDM_CLOCK_ABOVE,ClockPosition::Above,L"Above"},
    {IDM_CLOCK_BELOW,ClockPosition::Below,L"Below"},
    {IDM_CLOCK_LEFT,ClockPosition::Left,L"Left"},
    {IDM_CLOCK_RIGHT,ClockPosition::Right,L"Right"}
};
inline const ClockButton* clockButton(int id) {
    for(const auto& item:clockButtons) if(item.id==id) return &item;
    return nullptr;
}
inline bool clockAvailable(const ClockButton& item) {
    return gS.layout==LayoutMode::Horizontal ||
        item.side==ClockPosition::Above || item.side==ClockPosition::Below;
}
constexpr int behaviorY(int i) { return 187+i*behaviorRow+(i>clockRow ? 2*clockSliderStep+2 : 0); }
constexpr int clockSliderY(int id) {
    return behaviorY(clockRow)+behaviorRow+(id==clockSize ? clockSliderStep : 0);
}
constexpr int options[]={IDC_CHK_TOPMOST,IDC_CHK_DRAGMOVE,IDM_AUTO_SIZE,IDM_GAME_BUTTON,showClock,IDC_BTN_AUTOSTART};
constexpr const wchar_t* behaviors[]={L"Always on top",L"Drag to move",L"Fit widget to content",L"Show Gaming button",L"Show clock",L"Start with Windows"};
constexpr int optionCount=int(_countof(options));
static_assert(optionCount==_countof(behaviors) && options[clockRow]==showClock);

inline COLORREF visibleColor(int id) {
    auto c=Palette::get(gS.palette,t.dark);
    switch(id) {
    case IDC_BTN_BGCOL: return c.panel;
    case IDC_BTN_TEXTCOL: return c.text;
    case IDC_BTN_GRAPHCOL: return c.graph;
    case warnColor: return c.alert;
    case buttonSwatch: return c.buttons==CLR_INVALID ? t.buttonFill : c.buttons;
    default: return c.gaming==CLR_INVALID ? c.panel : c.gaming;
    }
}
inline COLORREF* swatch(int id) {
    switch(id) {
    case IDC_BTN_BGCOL: return &gS.bgColor;
    case IDC_BTN_TEXTCOL: return &gS.textColor;
    case IDC_BTN_GRAPHCOL: return &gS.graphColor;
    case warnColor: return &gS.warnColor;
    case buttonSwatch: return &gS.buttonColor;
    case gamingSwatch: return &gS.gamingButtonColor;
    default: return nullptr;
    }
}
inline int& value(int id) {
    switch(id) {
    case IDC_SLD_BG_ALPHA: return Palette::opacity();
    case IDC_SLD_TEXT_ALPHA: return gS.textAlphaPct;
    case clockWeight: return gS.clockWeight;
    case clockSize: return gS.clockSize;
    case IDC_SLD_GRAPH_ALPHA: return gS.graphAlphaPct;
    default: return gS.cornerRadiusPx;
    }
}
inline bool checked(int id) {
    if(isMode(id)) return id==modeFirst+gS.colorMode;
    if(isPalette(id)) return id==paletteFirst+gS.palette;
    if(isTab(id)) return id==page;
    if(const auto* item=clockButton(id)) return item->side==gS.preferredClockPosition();
    for(int i=0;i<kMetricCount;++i) {
        if(id==checks[i]) return (gMetricEnabled&bits[i])!=0;
        if(id==charts[i]) return (gMetricGraphs&bits[i])!=0;
    }
    switch(id) {
    case greenGraphs: return gS.greenGraphs;
    case matchValueFont: return gS.matchValueFont;
    case IDC_CHK_TOPMOST: return gS.topmost;
    case IDC_CHK_DRAGMOVE: return gS.dragMoveEnable;
    case IDM_AUTO_SIZE: return gS.autoSize;
    case IDM_GAME_BUTTON: return gS.showGamingBtn!=0;
    case showClock: return gS.showClock;
    case IDC_BTN_AUTOSTART: return startEnabled;
    default: return false;
    }
}
// Owner-drawn buttons keep their state in the widget settings.
inline LRESULT CALLBACK toggleProc(HWND button,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if(msg==BM_GETCHECK) return checked(int(id)) ? BST_CHECKED : BST_UNCHECKED;
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(button,toggleProc,id);
    return DefSubclassProc(button,msg,wp,lp);
}
inline void layout(HWND h) {
    for(int i=0;i<4;++i) t.move(h,pages[i],22+104*i,56,100,36);
    for(int i=0;i<3;++i) t.move(h,modeFirst+i,22+140*i,136,132,42,page==pageThemes);
    t.move(h,greenGraphs,295,188,139,34,page==pageThemes);
    t.move(h,matchValueFont,235,394,183,21,page==pageStyle);
    for(int i=0;i<6;++i) t.move(h,paletteFirst+order[i],22+140*(i%3),225+119*(i/3),132,110,page==pageThemes);
    for(int i=0;i<kMetricCount;++i) {
        t.move(h,checks[i],245,139+metricRow*i,64,40,page==pageMetrics);
        t.move(h,charts[i],337,139+metricRow*i,64,40,page==pageMetrics);
    }
    for(int i=0;i<4;++i) {
        t.move(h,styles[i],34+i*99,134,91,36,page==pageStyle);
        t.move(h,sliders[i],201,247+34*i,207,26,page==pageStyle);
    }
    t.move(h,buttonSwatch,34,177,121,36,page==pageStyle);
    t.move(h,gamingSwatch,163,177,121,36,page==pageStyle);
    t.move(h,resetButtons,292,177,130,36,page==pageStyle);
    t.move(h,IDC_BTN_FONT_MAIN,38,415,183,36,page==pageStyle);
    t.move(h,IDC_BTN_FONT_GRAPH,235,415,183,36,page==pageStyle);
    t.move(h,IDC_RAD_VERT,38,133,183,34,page==pageWindow);
    t.move(h,IDC_RAD_HORZ,235,133,183,34,page==pageWindow);
    for(int i=0;i<optionCount;++i) t.move(h,options[i],351,behaviorY(i)+1,64,behaviorRow-2,page==pageWindow);
    const bool horizontal=gS.layout==LayoutMode::Horizontal;
    for(int i=0;i<int(_countof(clockButtons));++i) {
        const auto& item=clockButtons[i];
        const bool visible=page==pageWindow && clockAvailable(item);
        if(!visible && GetFocus()==GetDlgItem(h,item.id))
            SetFocus(GetDlgItem(h,page==pageWindow ? IDC_RAD_VERT : page));
        t.move(h,item.id,horizontal?122+58*i:178+84*i,behaviorY(clockRow)+3,
            horizontal?53:78,30,visible);
    }
    t.move(h,clockWeight,178,clockSliderY(clockWeight),162,26,page==pageWindow);
    t.move(h,clockSize,178,clockSliderY(clockSize),162,26,page==pageWindow && !gS.sideClock());
    t.move(h,IDC_BTN_HIDE,328,474,106,34);
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
inline void applyTheme(HWND h,int scale) {
    Modern::colorMode=gS.colorMode;
    Modern::customButtonColor=Palette::get(gS.palette,Modern::darkMode()).buttons;
    t.init(h,scale);
    Palette::refresh(t.dark,t.high);
    t.style(h);
    SendDlgItemMessageW(h,IDC_SLD_BG_ALPHA,TBM_SETPOS,TRUE,Palette::opacity());
    Update::RefreshColors();
}
inline void refreshTheme(HWND h) {
    if(placing || !t.body) return;
    placing=true;
    applyTheme(h,t.scale);
    placing=false;
    GuiRequestRedraw();
}

// Only the selected desktop palette reads a wallpaper. Coalesce messages
// during display changes and discard results from the previous monitor.
inline void requestWallpaper(HWND h,bool changed=false) {
    if (!h || gS.palette!=Palette::Desktop) return;
    auto monitor=MonitorFromWindow(GetWindow(h,GW_OWNER),MONITOR_DEFAULTTONEAREST);
    if(!changed && display==monitor) return;
    if(pending.valid()) { dirty=true; return; }
    display=monitor;
    dirty=false;
    if(!SetTimer(h,wallpaperTimer,150,nullptr)) {display=nullptr; return;}
    try {pending=std::async(std::launch::async,DesktopColor::read,monitor);}
    catch (...) {KillTimer(h,wallpaperTimer);display=nullptr;}
}
inline void wallpaperReady(HWND h) {
    if(!pending.valid() || pending.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) return;
    KillTimer(h,wallpaperTimer);
    COLORREF result=CLR_INVALID;
    try { result=pending.get(); } catch (...) {}
    if(gS.palette!=Palette::Desktop) {display=nullptr;return;}
    if(dirty) {requestWallpaper(h,true);return;}
    Palette::wallpaper=result;
    refreshTheme(h);
    InvalidateRect(h,nullptr,FALSE);
}

// Place relative to the widget once per opening. After that only changes to
// the panel's own display can resize it or clamp it back into the work area.
inline void position(HWND h,bool opening,const RECT* suggested=nullptr) {
    if(placing || !h) return;
    placing=true;
    HWND reference=opening?GetWindow(h,GW_OWNER):h;
    int scale=fit(reference,panelWidth,panelHeight);
    if(!t.body || scale!=t.scale) applyTheme(h,scale);
    RECT previous{};
    GetWindowRect(h,&previous);
    place(h,reference,t.px(panelWidth),t.px(panelHeight),opening ? nullptr : suggested ? suggested : &previous,
          opening ? GuiClockWindow() : nullptr);
    layout(h);
    placing=false;
}
inline void show(HWND h) {
    if(!h) return;
    startupFolder=StartupLinkMatches();
    startEnabled=startupFolder || IsAutostartEnabled();
    if(!IsWindowVisible(h)) position(h,true);
    ShowWindow(h,SW_SHOWNORMAL);
    SetForegroundWindow(h);
    SetFocus(GetDlgItem(h,page));
}
inline void paint(HWND h,HDC dc) {
    RECT client{}; GetClientRect(h,&client); fill(dc,client,t.bg);
    auto label=[&](const std::wstring& s,int x,int y,int w,int ht,HFONT font,COLORREF c,UINT align=DT_LEFT) {
        text(dc,font,s,t.box(x,y,w,ht),c,align);
    };
    auto card=[&](int y,int ht){round(dc,t.box(22,y,412,ht),t.px(8),t.surface,t.edge);};
    auto line=[&](int y){fill(dc,t.box(38,y,380,1),t.edge);};
    label(L"Widget settings",24,12,395,35,t.heading,t.fg);
    if(page==pageMetrics) {
        label(L"Metric",39,101,176,26,t.small,t.dim);
        label(L"Show",245,101,64,26,t.small,t.dim,DT_CENTER);
        label(L"Graph",337,101,64,26,t.small,t.dim,DT_CENTER);
        card(133,metricRow*kMetricCount+1);
        for(int i=0;i<kMetricCount;++i){
            if(i) line(133+i*metricRow);
            label(metrics[i],40,134+metricRow*i,194,metricRow-1,t.body,t.fg);
        }
    } else if(page==pageThemes) {
        label(L"Mode",24,103,400,27,t.bold,t.fg);
        label(L"Color palette",24,192,260,27,t.bold,t.fg);
    } else if(page==pageStyle) {
        card(107,119);
        label(L"Colors",38,110,310,23,t.small,t.dim);
        card(238,144);
        for(int i=0;i<4;++i) label(sliderLabels[i],38,243+34*i,158,34,t.body,t.fg);
        card(394,69);
        label(L"Value font",39,394,170,21,t.small,t.dim);
    } else {
        card(107,69);
        label(L"Layout",38,109,312,22,t.small,t.dim);
        card(behaviorY(0),behaviorY(optionCount)-behaviorY(0));
        label(L"Time weight",40,clockSliderY(clockWeight),130,26,t.small,t.dim);
        label(weights[gS.clockWeight],346,clockSliderY(clockWeight),74,26,t.small,t.dim,DT_CENTER);
        label(L"Time size",40,clockSliderY(clockSize),130,26,t.small,t.dim);
        if(gS.sideClock()) {
            label(L"Matches widget height",178,clockSliderY(clockSize),162,26,t.small,t.dim);
            label(L"Auto",346,clockSliderY(clockSize),74,26,t.small,t.dim,DT_CENTER);
        } else label(std::to_wstring(gS.clockSize)+L"%",346,clockSliderY(clockSize),74,26,t.small,t.dim,DT_CENTER);
        for(int i=0;i<optionCount;++i) {
            const int y=behaviorY(i);
            if(i) line(y);
            if(options[i]==IDC_BTN_AUTOSTART && startupFolder) {
                label(behaviors[i],40,y+1,285,18,t.body,t.fg);
                label(L"Managed in the Windows Startup folder",40,y+18,300,16,t.small,t.dim);
            } else label(behaviors[i],40,y,i==clockRow?80:290,behaviorRow,t.body,t.fg);
        }
    }
    if(page==pageThemes) {
        const wchar_t* first=t.high ? L"Windows high contrast is active." :
            gS.palette==Palette::Custom ? L"Custom keeps your widget colors." :
            gS.palette==Palette::Desktop ? (pending.valid()?L"Reading desktop colors…":
                Palette::wallpaper==CLR_INVALID?L"Using the Windows accent color.":L"Colors follow your desktop wallpaper.") :
            gS.colorMode==0 ? L"Mode follows your Windows settings." :
            t.dark ? L"Dark mode" : L"Light mode";
        label(first,24,469,296,22,t.small,t.dim);
        label(L"Fine-tune colors in Appearance.",24,489,299,22,t.small,t.dim);
    } else label(L"Performance Monitor  " LM_VERSION_W,24,475,295,32,t.small,t.dim);
}
inline void modeButton(const DRAWITEMSTRUCT& d,int index,bool hot) {
    auto dc=d.hDC;
    const bool selected=gS.colorMode==index;
    auto bg=selected?t.buttonFill:hot?t.hover:t.surface;
    auto fg=selected?t.onAccent:t.fg;
    fill(dc,d.rcItem,t.bg);
    round(dc,d.rcItem,t.px(7),bg,selected?t.buttonEdge:t.edge);
    {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.ScaleTransform(t.scale/96.f,t.scale/96.f);
        Gdiplus::Pen pen(color(fg),1.6f);
        pen.SetLineCap(Gdiplus::LineCapRound,Gdiplus::LineCapRound,Gdiplus::DashCapRound);
        if(index==0) {
            g.DrawRectangle(&pen,22,14,18,12);
            g.DrawLine(&pen,31,26,31,29);
            g.DrawLine(&pen,27,29,35,29);
        } else if(index==1) {
            g.DrawEllipse(&pen,26,16,10,10);
            for(int i=0;i<8;++i) {
                const float a=i*.78539816f,x=std::cos(a),y=std::sin(a);
                g.DrawLine(&pen,31+8*x,21+8*y,31+10*x,21+10*y);
            }
        } else {
            Gdiplus::GraphicsPath moon;
            moon.AddBezier(32,12,18,12,19,32,33,30);
            moon.AddBezier(33,30,37,29,39,26,40,23);
            moon.AddBezier(40,23,32,27,27,19,32,12);
            g.DrawPath(&pen,&moon);
        }
    }
    text(dc,t.bold,modes[index],t.box(51,0,80,42),fg);
    focus(d);
}

inline void paletteButton(const DRAWITEMSTRUCT& d,int id,bool hot) {
    auto dc=d.hDC;
    const bool selected=gS.palette==id;
    const auto c=Palette::get(id,t.dark);
    const auto base=hot?t.hover:t.surface;
    fill(dc,d.rcItem,t.bg);
    round(dc,d.rcItem,t.px(9),base,selected?t.accent:t.edge);
    if(selected) round(dc,t.box(1,1,130,108),t.px(8),base,t.accent);
    const auto bg=t.high?t.surface:c.panel, ink=t.high?t.fg:c.text;
    const auto graph=t.high?t.fg:c.graph;
    const auto button=t.high?t.accent:c.buttons==CLR_INVALID?t.buttonFill:c.buttons;
    round(dc,t.box(9,9,114,64),t.px(5),bg,t.high?t.edge:c.border);
    text(dc,t.small,L"CPU",t.box(18,14,64,20),ink);
    round(dc,t.box(93,20,20,8),t.px(4),button,button);
    {
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.ScaleTransform(t.scale/96.f,t.scale/96.f);
        Gdiplus::Point line[]={{18,56},{28,52},{37,55},{47,40},{54,50},{63,47},
            {72,58},{83,42},{93,49},{100,44},{113,40}};
        Gdiplus::Pen stroke(color(graph),1.9f);
        stroke.SetLineJoin(Gdiplus::LineJoinRound);
        g.DrawLines(&stroke,line,_countof(line));
        if(selected) {
            Gdiplus::SolidBrush dot(color(t.buttonFill));
            g.FillEllipse(&dot,103,82,17,17);
            Gdiplus::Pen check(color(t.onAccent),1.7f);
            g.DrawLine(&check,107,90,110,93);
            g.DrawLine(&check,110,93,116,87);
        }
    }
    text(dc,t.bold,names[id],t.box(13,75,87,31),t.fg);
    focus(d);
}
inline void draw(const DRAWITEMSTRUCT& d) {
    auto dc=d.hDC; RECT r=d.rcItem; int id=d.CtlID;
    const bool hot=GetPropW(d.hwndItem,L"LMHot")!=nullptr;
    wchar_t label[200]{}; GetWindowTextW(d.hwndItem,label,200);
    if(id==IDC_BTN_HIDE) {drawButton(d,t,true,t.bg); return;}
    if(isMode(id)) {modeButton(d,id-modeFirst,hot);return;}
    if(isPalette(id)) {paletteButton(d,id-paletteFirst,hot);return;}
    if(isTab(id)) {
        fill(dc,r,t.bg);
        if(hot || id==page) round(dc,r,t.px(6),id==page?t.surface:t.hover,id==page?t.edge:t.hover);
        text(dc,t.bold,label,r,id==page?t.fg:t.dim,DT_CENTER);
        if(id==page) round(dc,t.box(36,32,28,3),t.px(2),t.accent,t.accent);
    } else if(id==greenGraphs || id==matchValueFont) {
        const bool on=checked(id), compact=id==matchValueFont;
        const int y=compact?3:8, size=compact?15:18;
        fill(dc,r,compact?t.surface:t.bg);
        round(dc,t.box(2,y,size,size),t.px(4),on?t.buttonFill:hot?t.hover:t.surface,
              on?t.buttonEdge:t.dim);
        if(on) {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.ScaleTransform(t.scale/96.f,t.scale/96.f);
            Gdiplus::Pen mark(color(t.onAccent),1.8f);
            mark.SetLineJoin(Gdiplus::LineJoinRound);
            Gdiplus::PointF points[]={{2+size*.22f,y+size*.50f},{2+size*.43f,y+size*.72f},
                {2+size*.80f,y+size*.28f}};
            g.DrawLines(&mark,points,3);
        }
        r.left+=t.px(size+10);
        text(dc,compact?t.small:t.body,label,r,compact?t.dim:t.fg);
    } else if(clockButton(id)) {
        drawButton(d,t,checked(id),t.surface);
        return;
    } else if(id==IDC_RAD_VERT || id==IDC_RAD_HORZ) {
        drawButton(d,t,(id==IDC_RAD_VERT)==(gS.layout==LayoutMode::Vertical),t.surface);
        return;
    } else if(id==resetButtons) {
        drawButton(d,t,false,t.surface);
        return;
    } else if(swatch(id)) {
        const auto fillColor=visibleColor(id);
        fill(dc,r,t.surface); round(dc,r,t.px(5),hot?t.hover:t.surface,t.edge);
        round(dc,t.box(8,10,16,16),t.px(5),fillColor,t.edge);
        r.left+=t.px(30); text(dc,t.small,label,r,t.fg);
    } else if(id==IDC_BTN_FONT_MAIN || id==IDC_BTN_FONT_GRAPH) {
        fill(dc,r,t.surface); round(dc,r,t.px(5),hot?t.hover:t.surface,t.edge);
        InflateRect(&r,-t.px(10),0);
        const auto& font=(id==IDC_BTN_FONT_MAIN || gS.matchValueFont)?gS.fontMain:gS.fontGraph;
        text(dc,t.body,font.lfFaceName,r,t.fg);
    } else {
        const bool on=checked(id);
        fill(dc,r,t.surface);
        const int center=page==pageWindow ? behaviorRow/2-1 : 20;
        auto track=t.box(11,center-10,42,20);
        round(dc,track,t.px(10),on?t.buttonFill:hot?t.hover:t.surface,on?t.buttonEdge:t.dim);
        int size=(hot || (d.itemState&ODS_SELECTED))?14:12;
        auto dot=t.box((on?43:21)-size/2,center-size/2,size,size);
        auto inkColor=on?t.onAccent:t.dim;
        round(dc,dot,t.px(8),inkColor,inkColor);
    }
    focus(d);
}
inline LRESULT CALLBACK sliderProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if(msg==WM_NCDESTROY) RemoveWindowSubclass(h,sliderProc,id);
    if(msg==WM_ERASEBKGND) return 1;
    if(msg==WM_PAINT || msg==WM_PRINTCLIENT) {
        PAINTSTRUCT ps{};
        HDC dc=msg==WM_PAINT?BeginPaint(h,&ps):(HDC)wp;
        RECT r{},thumb{};GetClientRect(h,&r);
        SendMessageW(h,TBM_GETTHUMBRECT,0,(LPARAM)&thumb);
        int x=(thumb.left+thumb.right)/2, y=height(r)/2;
        int radius=t.px(8);
        // The themed thumb can be narrower than the painted clock controls.
        if((id==clockWeight || id==clockSize) && width(r)>=2*radius)
            x=std::clamp(x,radius,width(r)-radius);
        fill(dc,r,t.surface);
        fill(dc,rect(0,y-t.px(2),width(r),t.px(4)),t.edge);
        fill(dc,rect(0,y-t.px(2),x,t.px(4)),t.accent);
        round(dc,rect(x-radius,y-radius,radius*2,radius*2),radius,t.surface,t.dim);
        radius=t.px(5);
        round(dc,rect(x-radius,y-radius,radius*2,radius*2),radius,t.accent,t.accent);
        if(GetFocus()==h) DrawFocusRect(dc,&r);
        if(msg==WM_PAINT) EndPaint(h,&ps);
        return 0;
    }
    auto result=DefSubclassProc(h,msg,wp,lp);
    if(msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP || msg==WM_KEYDOWN ||
        msg==WM_SETFOCUS || msg==WM_KILLFOCUS || (msg==WM_MOUSEMOVE && (wp&MK_LBUTTON)))
        InvalidateRect(h,nullptr,FALSE);
    return result;
}
inline void create(HWND h) {
    button(h,pageMetrics,L"Metrics");button(h,pageThemes,L"Themes");
    button(h,pageStyle,L"Appearance");button(h,pageWindow,L"Behavior");
    for(int id:pages) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    for(int i=0;i<3;++i) SetWindowSubclass(button(h,modeFirst+i,modes[i]),toggleProc,modeFirst+i,0);
    SetWindowSubclass(button(h,greenGraphs,L"Green graphs"),toggleProc,greenGraphs,0);
    for(int i:order) SetWindowSubclass(button(h,paletteFirst+i,names[i]),toggleProc,paletteFirst+i,0);
    for(int i=0;i<kMetricCount;++i) {
        button(h,checks[i],(std::wstring(L"Show ")+metrics[i]).c_str());
        button(h,charts[i],(std::wstring(L"Graph ")+metrics[i]).c_str());
    }
    const wchar_t* labelsByStyle[]={L"Panel",L"Text",L"Graph",L"Alert",L"Value font",L"Font with graph"};
    for(int i=0;i<4;++i) button(h,styles[i],labelsByStyle[i]);
    button(h,buttonSwatch,L"Buttons");
    button(h,gamingSwatch,L"Gaming");
    button(h,resetButtons,L"Reset buttons");
    for(int i=0;i<int(_countof(sliders));++i) {
        int id=sliders[i];
        HWND child=CreateWindowExW(0,TRACKBAR_CLASSW,sliderLabels[i],WS_CHILD|WS_TABSTOP|TBS_NOTICKS,
            0,0,180,28,h,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
        const int limit=id==clockWeight ? int(_countof(weights))-1 : id==clockSize ? 120 : id==IDC_SLD_RADIUS ? 60 : 100;
        SendMessageW(child,TBM_SETRANGE,FALSE,MAKELONG(id==clockSize ? 40 : 0,limit));
        SendMessageW(child,TBM_SETPOS,FALSE,value(id));
        SetWindowSubclass(child,sliderProc,id,0);
    }
    button(h,styles[4],labelsByStyle[4]);
    SetWindowSubclass(button(h,matchValueFont,L"Same font with graphs"),toggleProc,matchValueFont,0);
    button(h,styles[5],labelsByStyle[5]);
    button(h,IDC_RAD_VERT,L"Vertical");button(h,IDC_RAD_HORZ,L"Horizontal");
    for(int i=0;i<optionCount;++i) {
        if(i==clockRow) {
            for(const auto& item:clockButtons)
                SetWindowSubclass(button(h,item.id,item.label),toggleProc,item.id,0);
        }
        button(h,options[i],behaviors[i]);
    }
    for(int id:checks) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    for(int id:charts) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    for(int id:options) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    button(h,IDC_BTN_HIDE,L"Done");
    applyTheme(h,fit(GetWindow(h,GW_OWNER),panelWidth,panelHeight));
    layout(h);
}
inline void close(HWND h) {
    SaveSettings();
    ShowWindow(h,SW_HIDE);
}
inline void command(HWND h,int id) {
    if(id==IDCANCEL || id==IDC_BTN_HIDE || id==IDOK) { close(h); return; }
    if(isTab(id)) { page=id; layout(h); return; }
    if(isMode(id) || isPalette(id)) {
        if(isMode(id)) gS.colorMode=id-modeFirst;
        else {
            gS.palette=id-paletteFirst;
            requestWallpaper(h,true);
        }
        refreshTheme(h);
        return;
    }
    if(id==IDC_BTN_AUTOSTART) {
        if(startupFolder) {
            ShellExecuteW(h,L"open",L"shell:startup",nullptr,nullptr,SW_SHOWNORMAL);
            return;
        }
        if(!SetAutostartEnabled(!IsAutostartEnabled()))
            MessageBoxW(h,L"Windows could not change the startup entry.",L"Startup",MB_ICONWARNING);
        startEnabled=IsAutostartEnabled();
    }
    if(id==greenGraphs) {
        gS.greenGraphs=!gS.greenGraphs;
        refreshTheme(h);
        return;
    }
    if(id==resetButtons || swatch(id)) {
        if(id==resetButtons) {
            Palette::beginEdit();
            gS.buttonColor=gS.gamingButtonColor=CLR_INVALID;
        } else {
            auto selected=visibleColor(id);
            if(!PickColorDialog(h,selected)) return;
            Palette::beginEdit();
            *swatch(id)=selected;
            if(id==IDC_BTN_GRAPHCOL) gS.greenGraphs=false;
        }
        refreshTheme(h);
        return;
    }
    if(id==matchValueFont) gS.matchValueFont=!gS.matchValueFont;
    if(id==IDC_BTN_FONT_MAIN || id==IDC_BTN_FONT_GRAPH) {
        auto font=(id==IDC_BTN_FONT_MAIN || gS.matchValueFont)?gS.fontMain:gS.fontGraph;
        if(!PickFontDialog(h,font)) return;
        if(id==IDC_BTN_FONT_MAIN) gS.fontMain=font;
        else {
            gS.fontGraph=font;
            gS.matchValueFont=false;
        }
    }
    for(int i=0;i<kMetricCount;++i) {
        if(id==checks[i]) {
            gMetricEnabled^=bits[i];
            gMetricGraphs&=gMetricEnabled;
        } else if(id==charts[i]) {
            gMetricGraphs^=bits[i];
            gMetricEnabled|=gMetricGraphs;
        }
    }
    if(id==IDC_RAD_VERT || id==IDC_RAD_HORZ) {
        gS.layout=id==IDC_RAD_VERT ? LayoutMode::Vertical : LayoutMode::Horizontal;
        layout(h);
    }
    if(id==IDC_CHK_TOPMOST) gS.topmost=!gS.topmost;
    if(id==IDC_CHK_DRAGMOVE) gS.dragMoveEnable=!gS.dragMoveEnable;
    if(id==IDM_AUTO_SIZE) gS.autoSize=!gS.autoSize;
    if(id==IDM_GAME_BUTTON) gS.showGamingBtn=!gS.showGamingBtn;
    if(id==showClock) gS.showClock=!gS.showClock;
    if(const auto* item=clockButton(id)) {
        if(!clockAvailable(*item)) return;
        gS.selectClockPosition(item->side);
        layout(h);
    }
    if(id==IDC_CHK_TOPMOST)
        SetWindowPos(GetWindow(h,GW_OWNER),gS.topmost?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    GuiRequestRedraw();
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
inline LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: create(h); return 0;
    case WM_SIZE: if(!placing && t.body) layout(h); return 0;
    case WM_TIMER:
        if(wp==wallpaperTimer) { wallpaperReady(h); return 0; }
        break;
    case WM_DPICHANGED:
        if(IsWindowVisible(h)) position(h,false,reinterpret_cast<const RECT*>(lp));
        return 0;
    case WM_DISPLAYCHANGE:
        if(IsWindowVisible(h)) position(h,false);
        requestWallpaper(h,true);
        return 0;
    case WM_SETTINGCHANGE:
        if(wp==SPI_SETWORKAREA && IsWindowVisible(h)) position(h,false);
        if(wp==SPI_SETDESKWALLPAPER) requestWallpaper(h,true);
        [[fallthrough]];
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        refreshTheme(h);
        return 0;
    case WM_COMMAND: if(HIWORD(wp)==BN_CLICKED) command(h,LOWORD(wp)); return 0;
    case WM_HSCROLL:
        if(lp) {
            int id=GetDlgCtrlID((HWND)lp);
            if(id==clockSize && gS.sideClock()) return 0;
            if(std::find(std::begin(sliders),std::end(sliders),id)!=std::end(sliders)) {
                value(id)=int(SendMessageW((HWND)lp,TBM_GETPOS,0,0));
                InvalidateRect((HWND)lp,nullptr,FALSE);
                if(id==clockWeight || id==clockSize) {
                    const auto label=t.box(346,clockSliderY(id),74,26);
                    InvalidateRect(h,&label,FALSE);
                }
                GuiRequestRedraw();
            }
        }
        return 0;
    case WM_CTLCOLORSTATIC: return (LRESULT)t.card;
    case WM_ERASEBKGND:return 1;
    case WM_DRAWITEM:draw(*(DRAWITEMSTRUCT*)lp);return TRUE;
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps); paint(h,dc); EndPaint(h,&ps); return 0;
    }
    case WM_CLOSE:close(h);return 0;
    case WM_NCDESTROY:t.clear();break;
    }
    return DefWindowProcW(h,msg,wp,lp);
}
}

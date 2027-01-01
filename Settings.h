#pragma once
#include "Modern.h"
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
constexpr int pageMetrics=5101,pageStyle=5102,pageWindow=5103;
constexpr int warnColor=5104, buttonSwatch=5105, gamingSwatch=5106, resetButtons=5107;
constexpr int panelWidth=456,panelHeight=526;
inline Theme t;
inline int page=pageMetrics;
inline bool placing{},startEnabled{},startupFolder{};
constexpr int checks[]={IDC_CHK_CPU,IDC_CHK_RAM,IDC_CHK_GPU,IDC_CHK_DISK,IDC_CHK_NET,IDC_CHK_TEMP,IDC_CHK_CPU_TEMP};
constexpr int charts[]={IDC_G_CPU,IDC_G_RAM,IDC_G_GPU,IDC_G_DISK,IDC_G_NET,IDC_G_TEMP,IDC_G_CPU_TEMP};
constexpr int bits[]={MET_CPU,MET_RAM,MET_GPU,MET_DISK,MET_NET,MET_TEMP,MET_CPU_TEMP};
constexpr const wchar_t* metrics[]={L"CPU usage",L"Memory",L"GPU usage",L"Disk activity",L"Network",L"GPU temperature",L"CPU temperature"};
constexpr int styles[]={IDC_BTN_BGCOL,IDC_BTN_TEXTCOL,IDC_BTN_GRAPHCOL,warnColor,IDC_BTN_FONT_MAIN,IDC_BTN_FONT_GRAPH};
constexpr int sliders[]={IDC_SLD_BG_ALPHA,IDC_SLD_TEXT_ALPHA,IDC_SLD_GRAPH_ALPHA,IDC_SLD_RADIUS};
constexpr int options[]={IDC_CHK_TOPMOST,IDC_CHK_DRAGMOVE,IDM_AUTO_SIZE,IDM_GAME_BUTTON,IDC_BTN_AUTOSTART};
constexpr const wchar_t* behaviors[]={L"Always on top",L"Drag to move",L"Fit widget to content",L"Show Gaming button",L"Start with Windows"};

inline bool linkStartsThisApp() {
    wchar_t folder[MAX_PATH]{};
    if(FAILED(SHGetFolderPathW(nullptr,CSIDL_STARTUP,nullptr,SHGFP_TYPE_CURRENT,folder))) return false;
    const auto path=std::wstring(folder)+L"\\Monitoring.exe.lnk";
    if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES) return false;
    HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    IShellLinkW* link{}; bool matches=false;
    if(SUCCEEDED(CoCreateInstance(CLSID_ShellLink,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&link)))) {
        IPersistFile* file{};
        if(SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
            wchar_t target[MAX_PATH]{},args[512]{};
            matches=SUCCEEDED(file->Load(path.c_str(),STGM_READ)) &&
                SUCCEEDED(link->GetPath(target,MAX_PATH,nullptr,SLGP_RAWPATH)) &&
                SUCCEEDED(link->GetArguments(args,512)) && !*args && !_wcsicmp(target,GetExePath().c_str());
            file->Release();
        }
        link->Release();
    }
    if(SUCCEEDED(init)) CoUninitialize();
    return matches;
}
inline COLORREF* swatch(int id) {
    switch(id) {
    case IDC_BTN_BGCOL: return &gS.bgColor;
    case IDC_BTN_TEXTCOL: return &gS.textColor;
    case IDC_BTN_GRAPHCOL: return &gS.graphColor;
    case warnColor: return &gS.warnColor;
    default: return nullptr;
    }
}
inline COLORREF buttonSwatchValue(int id) {
    if(id==buttonSwatch) return gS.buttonColor==CLR_INVALID ? t.buttonFill : gS.buttonColor;
    return gS.gamingButtonColor==CLR_INVALID ? gS.bgColor : gS.gamingButtonColor;
}
inline int& value(int id) {
    switch(id) {
    case IDC_SLD_BG_ALPHA: return gS.bgAlphaPct;
    case IDC_SLD_TEXT_ALPHA: return gS.textAlphaPct;
    case IDC_SLD_GRAPH_ALPHA: return gS.graphAlphaPct;
    default: return gS.cornerRadiusPx;
    }
}
inline bool checked(int id) {
    for(int i=0;i<7;++i) {
        if(id==checks[i]) return (gMetricEnabled&bits[i])!=0;
        if(id==charts[i]) return (gMetricGraphs&bits[i])!=0;
    }
    switch(id) {
    case IDC_CHK_TOPMOST: return gS.topmost;
    case IDC_CHK_DRAGMOVE: return gS.dragMoveEnable;
    case IDM_AUTO_SIZE: return gS.autoSize;
    case IDM_GAME_BUTTON: return gS.showGamingBtn!=0;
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
    for(int i=0;i<3;++i) t.move(h,pageMetrics+i,22+138*i,56,136,36);
    for(int i=0;i<7;++i) {
        t.move(h,checks[i],245,135+45*i,64,40,page==pageMetrics);
        t.move(h,charts[i],337,135+45*i,64,40,page==pageMetrics);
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
    t.move(h,IDC_RAD_VERT,38,137,183,34,page==pageWindow);
    t.move(h,IDC_RAD_HORZ,235,137,183,34,page==pageWindow);
    for(int i=0;i<5;++i) t.move(h,options[i],351,204+i*51,64,40,page==pageWindow);
    t.move(h,IDC_BTN_HIDE,328,474,106,34);
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
inline void position(HWND h) {
    if(placing || !h) return;
    placing=true;
    HWND widget=GetWindow(h,GW_OWNER);
    int s=fit(widget,panelWidth,panelHeight);
    if(!t.body || s!=t.scale) { t.init(h,s); t.style(h); }
    place(h,widget,t.px(panelWidth),t.px(panelHeight));
    layout(h);
    placing=false;
}
inline void show(HWND h) {
    if(!h) return;
    startupFolder=linkStartsThisApp();
    startEnabled=startupFolder || IsAutostartEnabled();
    position(h);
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
        card(133,316);
        for(int i=0;i<7;++i){
            if(i) line(133+i*45);
            label(metrics[i],40,134+45*i,194,44,t.body,t.fg);
        }
    } else if(page==pageStyle) {
        card(107,119);
        label(L"Colors",38,110,310,23,t.small,t.dim);
        card(238,144);
        const wchar_t* names[]={L"Background opacity",L"Text opacity",L"Graph opacity",L"Corner radius"};
        for(int i=0;i<4;++i) label(names[i],38,243+34*i,158,34,t.body,t.fg);
        card(394,69);
        label(L"Value font",39,394,170,21,t.small,t.dim);
        label(L"Font with graph",236,394,170,21,t.small,t.dim);
    } else {
        card(107,78);
        label(L"Layout",38,111,312,24,t.small,t.dim);
        card(198,256);
        for(int i=0;i<5;++i) {
            if(i) line(198+i*51);
            if(i==4 && startupFolder) {
                label(behaviors[i],40,406,285,22,t.body,t.fg);
                label(L"Managed in the Windows Startup folder",40,427,300,18,t.small,t.dim);
            } else label(behaviors[i],40,199+i*51,290,50,t.body,t.fg);
        }
    }
    if (page==pageMetrics && (gMetricEnabled & MET_CPU_TEMP) && !(gMetricAvail & MET_CPU_TEMP)) {
        label(L"Windows reports no CPU temperature.",24,469,296,22,t.small,t.dim);
        label(L"The widget checks again automatically.",24,489,299,22,t.small,t.dim);
    } else label(L"Performance Monitor  " LM_VERSION_W,24,475,295,32,t.small,t.dim);
}
inline void draw(const DRAWITEMSTRUCT& d) {
    auto dc=d.hDC; RECT r=d.rcItem; int id=d.CtlID;
    const bool hot=GetPropW(d.hwndItem,L"LMHot")!=nullptr;
    wchar_t label[200]{}; GetWindowTextW(d.hwndItem,label,200);
    if(id==IDC_BTN_HIDE) {drawButton(d,t,true,t.bg); return;}
    if(id>=pageMetrics && id<=pageWindow) {
        fill(dc,r,t.bg);
        if(hot || id==page) round(dc,r,t.px(6),id==page?t.surface:t.hover,id==page?t.edge:t.hover);
        text(dc,t.bold,label,r,id==page?t.fg:t.dim,DT_CENTER);
        if(id==page) round(dc,t.box(54,32,28,3),t.px(2),t.accent,t.accent);
    } else if(id==IDC_RAD_VERT || id==IDC_RAD_HORZ) {
        drawButton(d,t,(id==IDC_RAD_VERT)==(gS.layout==LayoutMode::Vertical),t.surface);
        return;
    } else if(id==resetButtons) {
        drawButton(d,t,false,t.surface);
        return;
    } else if(id==buttonSwatch || id==gamingSwatch || swatch(id)) {
        const auto c=swatch(id);
        const auto fillColor=c ? *c : buttonSwatchValue(id);
        fill(dc,r,t.surface); round(dc,r,t.px(5),hot?t.hover:t.surface,t.edge);
        round(dc,t.box(8,10,16,16),t.px(5),fillColor,t.edge);
        r.left+=t.px(30); text(dc,t.small,label,r,t.fg);
    } else if(id==IDC_BTN_FONT_MAIN || id==IDC_BTN_FONT_GRAPH) {
        fill(dc,r,t.surface); round(dc,r,t.px(5),hot?t.hover:t.surface,t.edge);
        InflateRect(&r,-t.px(10),0);
        text(dc,t.body,id==IDC_BTN_FONT_MAIN?gS.fontMain.lfFaceName:gS.fontGraph.lfFaceName,r,t.fg);
    } else {
        const bool on=checked(id);
        fill(dc,r,t.surface);
        auto track=t.box(11,10,42,20);
        round(dc,track,t.px(10),on?t.buttonFill:hot?t.hover:t.surface,on?t.buttonEdge:t.dim);
        int size=(hot || (d.itemState&ODS_SELECTED))?14:12;
        auto dot=t.box((on?43:21)-size/2,20-size/2,size,size);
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
        fill(dc,r,t.surface);
        fill(dc,rect(0,y-t.px(2),width(r),t.px(4)),t.edge);
        fill(dc,rect(0,y-t.px(2),x,t.px(4)),t.accent);
        int radius=t.px(8);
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
    t.init(h,fit(GetWindow(h,GW_OWNER),panelWidth,panelHeight));
    button(h,pageMetrics,L"Metrics");button(h,pageStyle,L"Appearance");button(h,pageWindow,L"Behavior");
    for(int i=0;i<7;++i) {
        button(h,checks[i],(std::wstring(L"Show ")+metrics[i]).c_str());
        button(h,charts[i],(std::wstring(L"Graph ")+metrics[i]).c_str());
    }
    const wchar_t* names[]={L"Panel",L"Text",L"Graph",L"Alert",L"Value font",L"Font with graph"};
    for(int i=0;i<4;++i) button(h,styles[i],names[i]);
    button(h,buttonSwatch,L"Buttons");
    button(h,gamingSwatch,L"Gaming");
    button(h,resetButtons,L"Reset buttons");
    const wchar_t* labels[]={L"Background opacity",L"Text opacity",L"Graph opacity",L"Corner radius"};
    for(int i=0;i<4;++i) {
        int id=sliders[i];
        HWND child=CreateWindowExW(0,TRACKBAR_CLASSW,labels[i],WS_CHILD|WS_TABSTOP|TBS_NOTICKS,
            0,0,180,28,h,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(child,TBM_SETRANGE,FALSE,MAKELONG(0,id==IDC_SLD_RADIUS?60:100));
        SendMessageW(child,TBM_SETPOS,FALSE,value(id));
        SetWindowSubclass(child,sliderProc,id,0);
    }
    for(int i=4;i<6;++i) button(h,styles[i],names[i]);
    button(h,IDC_RAD_VERT,L"Vertical");button(h,IDC_RAD_HORZ,L"Horizontal");
    for(int i=0;i<5;++i) button(h,options[i],behaviors[i]);
    for(int id:checks) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    for(int id:charts) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    for(int id:options) SetWindowSubclass(GetDlgItem(h,id),toggleProc,id,0);
    button(h,IDC_BTN_HIDE,L"Done");
    t.style(h);
    layout(h);
}
inline void close(HWND h) {
    SaveSettings();
    ShowWindow(h,SW_HIDE);
}
inline void command(HWND h,int id) {
    if(id==IDCANCEL || id==IDC_BTN_HIDE || id==IDOK) { close(h); return; }
    if(id>=pageMetrics && id<=pageWindow) { page=id; layout(h); return; }
    if(id==IDC_BTN_AUTOSTART) {
        if(startupFolder) {
            ShellExecuteW(h,L"open",L"shell:startup",nullptr,nullptr,SW_SHOWNORMAL);
            return;
        }
        if(!SetAutostartEnabled(!IsAutostartEnabled()))
            MessageBoxW(h,L"Windows could not change the startup entry.",L"Startup",MB_ICONWARNING);
        startEnabled=IsAutostartEnabled();
    }
    if(id==buttonSwatch || id==gamingSwatch || id==resetButtons) {
        if(id==resetButtons) {
            gS.buttonColor=gS.gamingButtonColor=CLR_INVALID;
        } else {
            auto selected=buttonSwatchValue(id);
            if(!PickColorDialog(h,selected)) return;
            if(id==buttonSwatch) gS.buttonColor=selected;
            else gS.gamingButtonColor=selected;
        }
        Modern::customButtonColor=gS.buttonColor;
        t.refreshAccent();
        Update::RefreshColors();
    }
    if(auto c=swatch(id)) PickColorDialog(h,*c);
    if(id==IDC_BTN_FONT_MAIN) PickFontDialog(h,gS.fontMain);
    if(id==IDC_BTN_FONT_GRAPH) PickFontDialog(h,gS.fontGraph);
    for(int i=0;i<7;++i) {
        if(id==checks[i]) gMetricEnabled^=bits[i];
        if(id==charts[i]) gMetricGraphs^=bits[i];
    }
    if(id==IDC_RAD_VERT || id==IDC_RAD_HORZ)
        gS.layout=id==IDC_RAD_VERT ? LayoutMode::Vertical : LayoutMode::Horizontal;
    if(id==IDC_CHK_TOPMOST) gS.topmost=!gS.topmost;
    if(id==IDC_CHK_DRAGMOVE) gS.dragMoveEnable=!gS.dragMoveEnable;
    if(id==IDM_AUTO_SIZE) gS.autoSize=!gS.autoSize;
    if(id==IDM_GAME_BUTTON) gS.showGamingBtn=!gS.showGamingBtn;
    if(id==IDC_CHK_TOPMOST)
        SetWindowPos(GetWindow(h,GW_OWNER),gS.topmost?HWND_TOPMOST:HWND_NOTOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
    GuiRequestRedraw();
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
inline LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE: create(h); return 0;
    case WM_SIZE: if(!placing && t.body) layout(h); return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE: if(IsWindowVisible(h)) position(h); return 0;
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
        if(!placing && t.body) {
            t.init(h,fit(GetWindow(h,GW_OWNER),panelWidth,panelHeight));
            t.style(h);
            if(IsWindowVisible(h)) position(h);
        }
        return 0;
    case WM_COMMAND: if(HIWORD(wp)==BN_CLICKED) command(h,LOWORD(wp)); return 0;
    case WM_HSCROLL:
        if(lp) {
            int id=GetDlgCtrlID((HWND)lp);
            if(std::find(std::begin(sliders),std::end(sliders),id)!=std::end(sliders)) {
                value(id)=int(SendMessageW((HWND)lp,TBM_GETPOS,0,0));
                InvalidateRect((HWND)lp,nullptr,FALSE);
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

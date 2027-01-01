#pragma once
#include "Includes.h"
#include <algorithm>
#include <cmath>
#include <uxtheme.h>
#pragma comment(lib,"uxtheme.lib")
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

#ifdef small
#undef small
#endif

namespace Modern {
inline RECT rect(int x,int y,int w,int h) { return {x,y,x+w,y+h}; }
inline int width(RECT r) { return r.right-r.left; }
inline int height(RECT r) { return r.bottom-r.top; }
inline UINT dpi(HWND h) {
    using Fn=UINT(WINAPI*)(HWND);
    static auto fn=reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
    return fn && h ? std::max(96u,fn(h)) : 96;
}
inline RECT workArea(HWND owner) {
    MONITORINFO m{sizeof(m)};
    if(GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&m)) return m.rcWork;
    RECT r{};
    SystemParametersInfoW(SPI_GETWORKAREA,0,&r,0);
    return r;
}
// Always use the widget's current work area, including negative desktop origins.
inline RECT adjacent(RECT desk,RECT widget,int w,int h,int gap) {
    w=std::min(w,width(desk)); h=std::min(h,height(desk));
    const int right=desk.right-widget.right, left=widget.left-desk.left;
    const int bottom=desk.bottom-widget.bottom, top=widget.top-desk.top;
    int x=widget.left+(width(widget)-w)/2, y=widget.top+(height(widget)-h)/2;
    if (right>=w+gap) x=widget.right+gap;
    else if (left>=w+gap) x=widget.left-gap-w;
    else if (bottom>=h+gap) y=widget.bottom+gap;
    else if (top>=h+gap) y=widget.top-gap-h;
    else if (std::max(left,right)*h >= std::max(top,bottom)*w)
        x=right>=left ? desk.right-w : desk.left;
    else y=bottom>=top ? desk.bottom-h : desk.top;
    return rect(std::clamp(x,int(desk.left),int(desk.right)-w),
        std::clamp(y,int(desk.top),int(desk.bottom)-h),w,h);
}
inline int fit(HWND owner,int w,int h) {
    RECT a=workArea(owner);
    return std::max(1,std::min({int(dpi(owner)),(width(a)-30)*96/w,(height(a)-76)*96/h}));
}
inline void place(HWND h,HWND owner,int w,int tall,const RECT* keep=nullptr,HWND companion=nullptr) {
    RECT anchor{}; GetWindowRect(owner,&anchor);
    RECT extra{};
    if(companion && IsWindowVisible(companion) && GetWindowRect(companion,&extra))
        UnionRect(&anchor,&anchor,&extra);
    RECT r=rect(0,0,w,tall);
    auto style=DWORD(GetWindowLongPtrW(h,GWL_STYLE));
    auto ex=DWORD(GetWindowLongPtrW(h,GWL_EXSTYLE));
    using Fn=BOOL(WINAPI*)(LPRECT,DWORD,BOOL,DWORD,UINT);
    static auto adjust=reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"AdjustWindowRectExForDpi"));
    if (!adjust || !adjust(&r,style,FALSE,ex,dpi(owner))) AdjustWindowRectEx(&r,style,FALSE,ex);
    RECT target=adjacent(workArea(owner),anchor,width(r),height(r),MulDiv(10,dpi(owner),96));
    if (keep) {
        const auto desk=workArea(owner);
        target=rect(std::clamp(int(keep->left),int(desk.left),int(desk.right)-width(target)),
            std::clamp(int(keep->top),int(desk.top),int(desk.bottom)-height(target)),width(target),height(target));
    }
    RECT current{};
    if (!GetWindowRect(h,&current) || !EqualRect(&current,&target))
        SetWindowPos(h,nullptr,target.left,target.top,width(target),height(target),SWP_NOACTIVATE|SWP_NOZORDER);
}
inline void fill(HDC dc,RECT r,COLORREF c) {
    SetDCBrushColor(dc,c); FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
}
inline Gdiplus::Color color(COLORREF c) { return {255, GetRValue(c),GetGValue(c),GetBValue(c)}; }
inline void round(HDC dc,RECT r,int radius,COLORREF bg,COLORREF line) {
    using namespace Gdiplus;
    if (width(r)<2 || height(r)<2) return;
    Graphics g(dc);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    float x=r.left+.5f,y=r.top+.5f,w=float(width(r)-1),h=float(height(r)-1);
    float d=std::max(1.f,std::min({radius*2.f,w,h}));
    GraphicsPath path;
    path.AddArc(x,y,d,d,180,90); path.AddArc(x+w-d,y,d,d,270,90);
    path.AddArc(x+w-d,y+h-d,d,d,0,90); path.AddArc(x,y+h-d,d,d,90,90);
    path.CloseFigure();
    SolidBrush brush(color(bg)); g.FillPath(&brush,&path);
    if(line!=bg){ Pen pen(color(line),1.f); g.DrawPath(&pen,&path); }
}
inline void text(HDC dc,HFONT font,const std::wstring& label,RECT r,COLORREF c,UINT align=DT_LEFT) {
    auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,c);
    DrawTextW(dc,label.c_str(),-1,&r,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|align);
    SelectObject(dc,old);
}
// The UI thread shares the selected color between the widget's dialogs.
inline COLORREF customButtonColor=CLR_INVALID;
inline int colorMode=0;
inline bool darkMode() {
    if (colorMode) return colorMode==2;
    DWORD light=1,bytes=sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes);
    return light==0;
}
inline double luminance(COLORREF c) {
    auto linear=[](BYTE channel) {
        double x=channel/255.;
        return x<=.04045 ? x/12.92 : std::pow((x+.055)/1.055,2.4);
    };
    return .2126*linear(GetRValue(c))+.7152*linear(GetGValue(c))+.0722*linear(GetBValue(c));
}
inline COLORREF buttonInk(COLORREF background) {
    const double light=luminance(background)+.05;
    return light/.05 >= 1.05/light ? RGB(0,0,0) : RGB(255,255,255);
}
// Small indicators and text need contrast against the surrounding surface.
inline COLORREF systemAccent() {
    DWORD c{},bytes=sizeof(c);
    if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\DWM",L"AccentColor",
        RRF_RT_REG_DWORD,nullptr,&c,&bytes)!=ERROR_SUCCESS) c=RGB(0,103,192);
    return c & 0xffffff;
}
inline COLORREF legibleAccent(COLORREF c,bool dark) {
    auto adjust=[dark](int v){return (v*86+(dark?255:0)*14)/100;};
    for(int pass=0;pass<10;++pass) {
        const double lum=luminance(c);
        if(dark ? lum>=.42 : lum<=.17) break;
        c=RGB(adjust(GetRValue(c)),adjust(GetGValue(c)),adjust(GetBValue(c)));
    }
    return c;
}
inline COLORREF accentColor(bool dark) {
    return legibleAccent(customButtonColor==CLR_INVALID ? systemAccent() : customButtonColor,dark);
}
inline COLORREF buttonColor(bool dark) {
    return customButtonColor==CLR_INVALID ? accentColor(dark) : customButtonColor;
}
struct Theme {
    bool dark{},high{};
    COLORREF bg{},surface{},fg{},dim{},edge{},hover{},accent{},buttonFill{},onAccent{},buttonEdge{};
    int scale=96;
    HFONT body{},bold{},small{},heading{};
    HBRUSH card{};
    Theme()=default;
    Theme(const Theme&)=delete;
    ~Theme(){clear();}
    void clear(){
        for(auto f:{body,bold,small,heading}) if(f) DeleteObject(f);
        if(card) DeleteObject(card);
        body=bold=small=heading=nullptr; card=nullptr;
    }
    int px(int v) const {return MulDiv(v,scale,96);}
    RECT box(int x,int y,int w,int h) const {return {px(x),px(y),px(x+w),px(y+h)};}
    void refreshAccent() {
        if(high) {
            buttonFill=buttonEdge=accent=GetSysColor(COLOR_HIGHLIGHT);
            onAccent=GetSysColor(COLOR_HIGHLIGHTTEXT);
            return;
        }
        accent=accentColor(dark);
        buttonFill=customButtonColor==CLR_INVALID ? accent : customButtonColor;
        onAccent=buttonInk(buttonFill);
        const double a=luminance(buttonFill)+.05,b=luminance(surface)+.05;
        buttonEdge=std::max(a,b)<3*std::min(a,b) ? dim : buttonFill;
    }
    void init(HWND h,int s) {
        clear(); scale=s;
        HIGHCONTRASTW hc{sizeof(hc)};
        high=SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON);
        dark=darkMode() && !high;
        bg=dark?RGB(32,32,32):RGB(243,243,243);
        surface=dark?RGB(43,43,43):RGB(255,255,255);
        fg=dark?RGB(245,245,245):RGB(26,26,26);
        dim=dark?RGB(200,200,200):RGB(95,95,95);
        edge=dark?RGB(64,64,64):RGB(222,222,222);
        hover=dark?RGB(57,57,57):RGB(235,235,235);
        if(high) {
            bg=surface=GetSysColor(COLOR_WINDOW); fg=dim=edge=GetSysColor(COLOR_WINDOWTEXT);
            hover=surface;
        }
        refreshAccent();
        BOOL useDark=dark; DWORD corner=2;
        DwmSetWindowAttribute(h,20,&useDark,sizeof(useDark));
        DwmSetWindowAttribute(h,33,&corner,sizeof(corner));
        DwmSetWindowAttribute(h,35,&bg,sizeof(bg));
        card=CreateSolidBrush(surface);
        auto font=[&](int size,int weight){
            return CreateFontW(-px(size),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        };
        body=font(14,400); bold=font(14,600); small=font(12,400); heading=font(22,600);
    }
    void move(HWND h,int id,int x,int y,int w,int tall,bool show=true) const {
        HWND child=GetDlgItem(h,id);
        RECT r=box(x,y,w,tall);
        SetWindowPos(child,nullptr,r.left,r.top,width(r),height(r),SWP_NOZORDER|SWP_NOACTIVATE|
            (show?SWP_SHOWWINDOW:SWP_HIDEWINDOW));
    }
    void style(HWND h) const {
        for(HWND child=GetWindow(h,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)) {
            SetWindowTheme(child,dark?L"DarkMode_Explorer":L"Explorer",nullptr);
            SendMessageW(child,WM_SETFONT,(WPARAM)body,FALSE);
        }
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
};
inline LRESULT CALLBACK hoverProc(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if(msg==WM_MOUSEMOVE && !GetPropW(h,L"LMHot")) {
        TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,h,0};
        TrackMouseEvent(&t); SetPropW(h,L"LMHot",(HANDLE)1); InvalidateRect(h,nullptr,FALSE);
    }
    if(msg==WM_MOUSELEAVE || msg==WM_NCDESTROY) {
        RemovePropW(h,L"LMHot");
        if(msg==WM_NCDESTROY) RemoveWindowSubclass(h,hoverProc,id);
        else InvalidateRect(h,nullptr,FALSE);
    }
    return DefSubclassProc(h,msg,wp,lp);
}
inline HWND button(HWND h,int id,const wchar_t* t) {
    HWND b=CreateWindowExW(0,L"BUTTON",t,WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,1,1,h,
        (HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    if(b) SetWindowSubclass(b,hoverProc,1,0);
    return b;
}
inline void focus(const DRAWITEMSTRUCT& d) {
    if ((d.itemState&ODS_FOCUS) && !(d.itemState&ODS_NOFOCUSRECT)){
        RECT r=d.rcItem; InflateRect(&r,-2,-2); DrawFocusRect(d.hDC,&r);
    }
}
inline void drawButton(const DRAWITEMSTRUCT& d,const Theme& t,bool primary,COLORREF base) {
    wchar_t label[256]{}; GetWindowTextW(d.hwndItem,label,256);
    HDC dc=d.hDC; RECT r=d.rcItem;
    bool enabled=!(d.itemState&ODS_DISABLED), hot=GetPropW(d.hwndItem,L"LMHot")!=nullptr;
    auto c=primary && enabled ? t.buttonFill : hot||!enabled ? t.hover : t.surface;
    fill(dc,r,base);
    if(d.itemState&ODS_SELECTED) InflateRect(&r,-1,-1);
    round(dc,r,t.px(5),c,primary && enabled ? t.buttonEdge : t.edge);
    text(dc,t.bold,label,r,!enabled?t.dim:primary?t.onAccent:t.fg,DT_CENTER);
    focus(d);
}
}

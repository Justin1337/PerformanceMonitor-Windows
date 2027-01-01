#pragma once
#include "Includes.h"
#include <algorithm>

// Persist the anchor, never a transient monitor handle.
namespace WidgetPlacement {
struct Screen {
    RECT work{};
    std::wstring name;   // GDI display name
    std::wstring id;     // Monitor device interface
};

struct Anchor {
    std::wstring name, id;
    int x{}, y{};        // Offset from the original work area
    int freeX{}, freeY{}; // Travel available to the original window
    int dpi{};
    int workWidth{}, workHeight{};
    bool valid() const {
        return !name.empty() && name.size()<CCHDEVICENAME && id.size()<128 &&
            dpi>=48 && dpi<=960 && freeX>=0 && freeX<=1000000 && freeY>=0 && freeY<=1000000 &&
            workWidth>=0 && workWidth<=1000000 && workHeight>=0 && workHeight<=1000000 &&
            x>=0 && x<=freeX && y>=0 && y<=freeY;
    }
};

// Prefer the monitor interface over a display number that may change.
// Use the device interface when Windows reports one.
inline const Screen* find(const std::vector<Screen>& screens, const Anchor& a) {
    const Screen* fallback=nullptr;
    for (const auto& screen : screens) {
        if (!a.id.empty() && !_wcsicmp(a.id.c_str(),screen.id.c_str())) return &screen;
        if ((a.id.empty() || screen.id.empty()) && !_wcsicmp(a.name.c_str(),screen.name.c_str()))
            fallback=&screen;
    }
    return fallback;
}

inline int space(LONG start, LONG end, int length) {
    return std::max(0,int(end-start)-length);
}

inline Anchor capture(const Screen& screen, POINT p, int w, int h, int dpi) {
    const auto& r=screen.work;
    const int dx=space(r.left,r.right,w), dy=space(r.top,r.bottom,h);
    return {screen.name,screen.id,std::clamp(int(p.x-r.left),0,dx),
        std::clamp(int(p.y-r.top),0,dy),dx,dy,dpi,int(r.right-r.left),int(r.bottom-r.top)};
}

// Keep edge distances in logical pixels and interior positions proportional.
// Recalculate from the original anchor to avoid cumulative rounding errors.
inline int offset(int pos, int original, int available, int oldDpi, int newDpi, int saved=0, int current=0) {
    if (!original || !available) return 0;
    const int distance=std::min(pos,original-pos);
    if (distance<=oldDpi && 2*distance<original) {
        const int edge=std::clamp(MulDiv(distance,newDpi,oldDpi),0,available);
        return pos==distance ? edge : available-edge;
    }
    // Interior anchors scale with the display, independently of content size.
    if (saved && current) return std::clamp(MulDiv(pos,current,saved),0,available);
    return MulDiv(pos,available,original);
}

inline POINT locate(const Anchor& a, const RECT& r, int w, int h, int dpi) {
    return {r.left+offset(a.x,a.freeX,space(r.left,r.right,w),a.dpi,dpi,a.workWidth,r.right-r.left),
            r.top+offset(a.y,a.freeY,space(r.top,r.bottom,h),a.dpi,dpi,a.workHeight,r.bottom-r.top)};
}
} // namespace WidgetPlacement

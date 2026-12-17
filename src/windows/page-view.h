#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace fsu101 {
inline POINT middle(RECT r) { return {(r.left+r.right)/2,(r.top+r.bottom)/2}; }

// Store a position on the page so resizing the viewport preserves the point of interest.
class PageView {
public:
    double zoom=1;
    RECT page(RECT port,SIZE aspect) const {
        const LONG width=std::max(1L,port.right-port.left), height=std::max(1L,port.bottom-port.top);
        const double fit=std::min(double(width)/aspect.cx,double(height)/aspect.cy);
        const LONG w=std::max(1L,std::lround(fit*aspect.cx*zoom));
        const LONG h=std::max(1L,std::lround(fit*aspect.cy*zoom));
        auto origin=[](LONG lo,LONG span,LONG size,double center) {
            if (size<=span) return lo+(span-size)/2;
            return lo+std::clamp(std::lround(span*.5-center*size),span-size,0L);
        };
        const LONG x=origin(port.left,width,w,cx_), y=origin(port.top,height,h,cy_);
        return {x,y,x+w,y+h};
    }
    void set(RECT port,SIZE aspect,double next,POINT anchor) {
        const RECT old=page(port,aspect);
        zoom=next;
        const RECT scaled=page(port,aspect);
        const POINT c=middle(port);
        auto center=[](LONG point,LONG origin,LONG length,LONG midpoint,LONG new_length,LONG span) {
            const double margin=std::min(.5,.5*span/new_length);
            return std::clamp(double(point-origin)/length+double(midpoint-point)/new_length,margin,1-margin);
        };
        cx_=center(anchor.x,old.left,old.right-old.left,c.x,scaled.right-scaled.left,port.right-port.left);
        cy_=center(anchor.y,old.top,old.bottom-old.top,c.y,scaled.bottom-scaled.top,port.bottom-port.top);
    }
    void pan(RECT port,SIZE aspect,LONG dx,LONG dy) {
        const RECT r=page(port,aspect);
        auto shifted=[](LONG lo,LONG hi,LONG origin,LONG size,LONG delta) {
            if (size<=hi-lo) return .5;
            const LONG moved=std::clamp(origin+delta,hi-size,lo);
            return (double(lo+hi)*.5-moved)/size;
        };
        cx_=shifted(port.left,port.right,r.left,r.right-r.left,dx);
        cy_=shifted(port.top,port.bottom,r.top,r.bottom-r.top,dy);
    }
    int wheel_steps(int delta) {
        wheel_+=delta;
        const int steps=wheel_/WHEEL_DELTA;
        wheel_%=WHEEL_DELTA;
        return steps;
    }
private:
    double cx_=.5, cy_=.5;
    int wheel_=0;
};

// Stretch only visible source pixels. A large scan at pixel size can extend far off screen.
inline void draw_page(HDC dc,RECT page,RECT port,const BITMAPINFO* info,const void* pixels) {
    RECT shown{};
    if (!IntersectRect(&shown,&page,&port)) return;
    const LONG w=info->bmiHeader.biWidth,h=std::abs(info->bmiHeader.biHeight);
    auto span=[](LONG lo,LONG hi,LONG base,LONG extent,LONG pixels) -> std::pair<LONG,LONG> {
        return {std::clamp(LONG(std::floor(double(lo-base)*pixels/extent)),0L,pixels-1),
                std::clamp(LONG(std::ceil(double(hi-base)*pixels/extent)),1L,pixels)};
    };
    const auto [sx,ex]=span(shown.left,shown.right,page.left,page.right-page.left,w);
    const auto [sy,ey]=span(shown.top,shown.bottom,page.top,page.bottom-page.top,h);
    const LONG left=page.left+MulDiv(sx,page.right-page.left,w), top=page.top+MulDiv(sy,page.bottom-page.top,h);
    const LONG right=page.left+MulDiv(ex,page.right-page.left,w), bottom=page.top+MulDiv(ey,page.bottom-page.top,h);
    // Hand GDI the visible scanlines starting at source Y=0. This also avoids
    // the inconsistent interpretation of a nonzero source Y for top-down DIBs.
    struct { BITMAPINFOHEADER header; RGBQUAD palette[256]; } slice{};
    slice.header=info->bmiHeader;
    const auto entries=slice.header.biClrUsed;
    if (entries>256) return;
    std::memcpy(slice.palette,info->bmiColors,entries*sizeof(RGBQUAD));
    const bool top_down=slice.header.biHeight<0;
    const auto stride=(std::size_t(w)*slice.header.biBitCount+31)/32*4;
    const auto* rows=static_cast<const BYTE*>(pixels)+stride*(top_down ? sy : h-ey);
    slice.header.biHeight=top_down ? -(ey-sy) : ey-sy;
    slice.header.biSizeImage=static_cast<DWORD>(stride*(ey-sy));
    SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
    StretchDIBits(dc,left,top,right-left,bottom-top,sx,0,ex-sx,ey-sy,rows,
                  reinterpret_cast<const BITMAPINFO*>(&slice),DIB_RGB_COLORS,SRCCOPY);
}
}

#include "scan-style.h"
#include <commctrl.h>
#include <algorithm>
#include <cwchar>

namespace fsu101 {
PanelColors PanelColors::current()
{
    HIGHCONTRASTW hc{sizeof(hc),0,nullptr};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) && (hc.dwFlags&HCF_HIGHCONTRASTON)) {
        const auto bg=GetSysColor(COLOR_WINDOW), text=GetSysColor(COLOR_WINDOWTEXT);
        const auto edge=GetSysColor(COLOR_GRAYTEXT), accent=GetSysColor(COLOR_HIGHLIGHT);
        return {bg,edge,text,text,edge,accent,bg,bg,text,text,edge,accent,GetSysColor(COLOR_HIGHLIGHTTEXT),edge};
    }
    return {RGB(33,48,57),RGB(45,61,71),RGB(246,250,251),RGB(177,199,204),RGB(113,134,142),RGB(90,224,204),
            RGB(255,255,255),RGB(245,248,249),RGB(24,43,50),RGB(81,103,113),RGB(198,211,215),
            RGB(0,102,94),RGB(255,255,255),RGB(140,152,157)};
}

void fill(HDC dc,RECT r,COLORREF color)
{
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void outline(HDC dc,RECT r,COLORREF color)
{
    SetDCBrushColor(dc,color);
    FrameRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void rounded(HDC dc,RECT r,int radius,COLORREF background,COLORREF border)
{
    const auto old_pen=SelectObject(dc,GetStockObject(DC_PEN));
    const auto old_brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    SetDCPenColor(dc,border); SetDCBrushColor(dc,background);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,radius*2,radius*2);
    SelectObject(dc,old_brush); SelectObject(dc,old_pen);
}
namespace {
void caption(HWND control,HDC dc,RECT r,COLORREF color,UINT align)
{
    wchar_t text[160]{};
    GetWindowTextW(control,text,160);
    const auto font=SelectObject(dc,reinterpret_cast<HFONT>(SendMessageW(control,WM_GETFONT,0,0)));
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&r,align|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS);
    SelectObject(dc,font);
}
void focus(HWND control,HDC dc,RECT r,int inset)
{
    if (GetFocus()!=control || (SendMessageW(control,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)) return;
    InflateRect(&r,-inset,-inset);
    DrawFocusRect(dc,&r);
}
}
void paint_action(const DRAWITEMSTRUCT& item,const PanelColors& c,int dpi,bool primary,bool on_desk)
{
    auto px=[dpi](int n){return std::max(1,MulDiv(n,dpi,96));};
    const bool disabled=item.itemState&ODS_DISABLED, pressed=item.itemState&ODS_SELECTED;
    RECT r=item.rcItem;
    const COLORREF base=on_desk ? c.desk : c.surface;
    const COLORREF bg=disabled ? (on_desk ? c.desk : c.footer) :
        pressed ? (primary ? c.ink : on_desk ? c.grid : c.border) : primary ? c.accent : on_desk ? c.grid : c.surface;
    const COLORREF stroke=primary && !disabled ? bg : on_desk ? c.glass_edge : c.border;
    const COLORREF ink=disabled ? c.disabled : primary ? c.on_accent : on_desk ? c.desk_text : c.ink;
    fill(item.hDC,r,base);
    rounded(item.hDC,r,px(6),bg,stroke);
    if (pressed) OffsetRect(&r,0,px(1));
    caption(item.hwndItem,item.hDC,r,ink,DT_CENTER);
    focus(item.hwndItem,item.hDC,item.rcItem,px(3));
}

void paint_slider(HWND track,HDC dc,const PanelColors& c,int dpi)
{
    auto px=[dpi](int n){return std::max(1,MulDiv(n,dpi,96));};
    RECT r{}, thumb{}, channel{};
    GetClientRect(track,&r);
    SendMessageW(track,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
    SendMessageW(track,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));
    const LONG x=(thumb.left+thumb.right)/2, y=(r.top+r.bottom)/2;
    const int radius=px(7), half=px(2);
    const bool enabled=IsWindowEnabled(track);
    const COLORREF active=enabled ? c.accent : c.border;
    fill(dc,r,c.surface);
    rounded(dc,{channel.left,y-half,channel.right,y+half},half,c.border,c.border);
    if (x>channel.left) rounded(dc,{channel.left,y-half,x,y+half},half,active,active);
    RECT knob{x-radius,y-radius,x+radius+1,y+radius+1};
    rounded(dc,knob,radius,enabled ? c.surface : c.footer,active);
    InflateRect(&knob,-px(3),-px(3)); rounded(dc,knob,radius,active,active);
    focus(track,dc,r,1);
}

void paint_combo(HWND combo,HDC dc,const PanelColors& c,int dpi)
{
    auto px=[dpi](int n){return std::max(1,MulDiv(n,dpi,96));};
    RECT r{}; GetClientRect(combo,&r);
    const bool enabled=IsWindowEnabled(combo), focused=GetFocus()==combo;
    fill(dc,r,c.surface);
    rounded(dc,r,px(5),enabled ? c.surface : c.footer,focused ? c.accent : c.border);
    RECT text=r; text.left+=px(9); text.right-=px(27);
    caption(combo,dc,text,enabled ? c.ink : c.disabled,DT_LEFT);
    const LONG x=r.right-px(15), y=r.bottom/2;
    const auto old=SelectObject(dc,GetStockObject(DC_PEN));
    SetDCPenColor(dc,enabled ? c.muted : c.disabled);
    MoveToEx(dc,x-px(4),y-px(2),nullptr); LineTo(dc,x,y+px(2)); LineTo(dc,x+px(4)+1,y-px(2)-1);
    SelectObject(dc,old); focus(combo,dc,r,px(3));
}

void paint_rulers(HDC dc,RECT g,RECT port,SIZE bed,const PanelColors& c,HFONT font,int dpi)
{
    auto px=[dpi](int n){return std::max(1,MulDiv(n,dpi,96));};
    const auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT); SetTextColor(dc,c.desk_muted);
    const LONG left=std::max(port.left,g.left), top=std::max(port.top,g.top);
    RECT unit{left-px(40),top-px(27),left-px(12),top-px(10)};
    DrawTextW(dc,L"mm",2,&unit,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
    for (int axis=0;axis<2;++axis) {
        const int units=axis ? bed.cy : bed.cx;
        const int length=axis ? g.bottom-g.top : g.right-g.left;
        for (int mm=0;mm*12000<=units*254;mm+=10) {
            // Bed coordinates are 1/1200 inch. One millimeter spans 12000/254 units.
            const int pos=MulDiv(length,mm*12000,units*254);
            const bool major=mm%50==0;
            const int tick=px(major ? 6 : 3);
            const LONG x=g.left+pos, y=g.top+pos;
            if (axis ? (y<port.top || y>port.bottom) : (x<port.left || x>port.right)) continue;
            if (axis) fill(dc,{left-px(3)-tick,y,left-px(3),y+1},c.desk_muted);
            else fill(dc,{x,top-px(3)-tick,x+1,top-px(3)},c.desk_muted);
            if (!major || (axis && mm==0)) continue;
            wchar_t text[8]; std::swprintf(text,8,L"%d",mm);
            RECT label=axis ? RECT{left-px(40),y-px(8),left-px(12),y+px(9)}
                            : RECT{x-px(15),top-px(27),x+px(15),top-px(10)};
            DrawTextW(dc,text,-1,&label,DT_VCENTER|DT_SINGLELINE|(axis ? DT_RIGHT : DT_CENTER));
        }
    }
    SelectObject(dc,old);
}
}

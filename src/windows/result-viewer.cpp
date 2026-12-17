#include "result-viewer.h"
#include "page-view.h"
#include "scan-style.h"
#include "../common/protocol.h"
#include <windowsx.h>
#include <cwchar>
#include <string>

namespace fsu101 {
namespace {
constexpr wchar_t viewer_class[]=L"FSU101.ScannedPage.1";
enum { less=200, more, fit_page, actual_size, page_info };
struct Viewer {
    const BITMAPINFO* info;
    const BYTE* pixels;
    SIZE size;
    PageView view{};
    PanelColors colors=PanelColors::current();
    HFONT font=nullptr;
    POINT last{};
    bool dragging=false;
    int dpi=96;

    int px(int n) const {return MulDiv(n,dpi,96);}
    RECT port(HWND win) const {
        RECT r{}; GetClientRect(win,&r);
        r.top=std::min(r.bottom,LONG(px(48)));
        InflateRect(&r,-std::min<LONG>(px(12),std::max(0L,(r.right-r.left-1)/2)),
                       -std::min<LONG>(px(12),std::max(0L,(r.bottom-r.top-1)/2)));
        return r;
    }
    double pixel_zoom(RECT port) const {
        return std::max(double(size.cx)/std::max(1L,port.right-port.left),
                        double(size.cy)/std::max(1L,port.bottom-port.top));
    }
    void update_info(HWND win) const {
        const int scale=std::lround(100*view.zoom/pixel_zoom(port(win)));
        const LONG resolution=MulDiv(info->bmiHeader.biXPelsPerMeter,254,10000);
        wchar_t text[112];
        std::swprintf(text,112,L"%ld × %ld px   ·   %ld dpi   ·   %d%%",size.cx,size.cy,resolution,scale);
        SetDlgItemTextW(win,page_info,text);
    }
    void layout(HWND win) {
        dpi=GetDpiForWindow(win);
        auto old=font;
        font=CreateFontW(-px(14),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        RECT r{}; GetClientRect(win,&r);
        int x=r.right-px(189);
        for (int id:{less,more,fit_page,actual_size}) {
            const int width=px(id==less || id==more ? 29 : 46);
            MoveWindow(GetDlgItem(win,id),x,px(9),width,px(30),TRUE);
            SendDlgItemMessageW(win,id,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE); x+=width+px(5);
        }
        MoveWindow(GetDlgItem(win,page_info),px(14),px(4),std::max(1L,r.right-px(211)),px(40),TRUE);
        SendDlgItemMessageW(win,page_info,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        update_info(win);
        if (old) DeleteObject(old);
        InvalidateRect(win,nullptr,FALSE);
    }
    void zoom(HWND win,int command,int steps,POINT anchor) {
        const RECT p=port(win);
        const double actual=pixel_zoom(p);
        double next=command==fit_page ? 1.0 : command==actual_size ? actual :
            std::clamp(view.zoom*std::pow(std::sqrt(2.),steps),std::min(1.,actual),std::max(8.,actual*2));
        view.set(p,size,next,anchor); update_info(win); InvalidateRect(win,nullptr,FALSE);
    }
    void paint(HWND win,HDC dc) const {
        RECT r{}; GetClientRect(win,&r);
        RECT p=port(win), page=view.page(p,size);
        fill(dc,r,colors.desk);
        draw_page(dc,page,p,info,pixels);
        RECT header{0,0,r.right,px(48)}; fill(dc,header,colors.surface);
    }
};
LRESULT CALLBACK procedure(HWND win,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NCCREATE) {
        auto* create=reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(win,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* v=reinterpret_cast<Viewer*>(GetWindowLongPtrW(win,GWLP_USERDATA));
    if (!v) return DefWindowProcW(win,msg,wp,lp);
    POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch(msg) {
    case WM_CREATE:
        if (!CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_CENTERIMAGE|SS_ENDELLIPSIS,0,0,0,0,win,
                           reinterpret_cast<HMENU>(INT_PTR(page_info)),GetModuleHandleW(nullptr),nullptr)) return -1;
        for (auto [id,text]:{std::pair{int(less),L"−"}, {more,L"+"}, {fit_page,L"Fit"}, {actual_size,L"1:1"}})
            if (!CreateWindowW(L"BUTTON",text,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,win,
                reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr)) return -1;
        v->layout(win); return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={v->px(400),v->px(220)}; return 0;
    case WM_SIZE: v->layout(win); return 0;
    case WM_DPICHANGED: {
        RECT r=*reinterpret_cast<const RECT*>(lp);
        SetWindowPos(win,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE|SWP_NOZORDER);
        v->layout(win); return 0;
    }
    case WM_SYSCOLORCHANGE: case WM_SETTINGCHANGE: case WM_THEMECHANGED:
        v->colors=PanelColors::current(); RedrawWindow(win,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN); break;
    case WM_CTLCOLORSTATIC: {
        const auto dc=reinterpret_cast<HDC>(wp);
        SetBkColor(dc,v->colors.surface); SetTextColor(dc,v->colors.ink); SetDCBrushColor(dc,v->colors.surface);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    case WM_DRAWITEM:
        paint_action(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp),v->colors,v->dpi,false,false); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(win,&ps); v->paint(win,dc); EndPaint(win,&ps); return 0;
    }
    case WM_PRINTCLIENT: v->paint(win,reinterpret_cast<HDC>(wp)); return 0;
    case WM_COMMAND:
        if (LOWORD(wp)>=less && LOWORD(wp)<=actual_size) {
            v->zoom(win,LOWORD(wp),LOWORD(wp)==more ? 1 : -1,middle(v->port(win))); return 0;
        }
        break;
    case WM_MOUSEWHEEL:
        ScreenToClient(win,&pt); v->zoom(win,0,v->view.wheel_steps(GET_WHEEL_DELTA_WPARAM(wp)),pt); return 0;
    case WM_LBUTTONDOWN: case WM_MBUTTONDOWN:
        if (pt.y>=v->px(48)) {SetFocus(win); SetCapture(win); v->last=pt; v->dragging=true;}
        return 0;
    case WM_MOUSEMOVE:
        if (v->dragging) {
            v->view.pan(v->port(win),v->size,pt.x-v->last.x,pt.y-v->last.y);
            v->last=pt; InvalidateRect(win,nullptr,FALSE);
        }
        return 0;
    case WM_LBUTTONUP: case WM_MBUTTONUP: case WM_CANCELMODE:
        if (GetCapture()==win) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED: v->dragging=false; return 0;
    case WM_SETCURSOR: if (LOWORD(lp)==HTCLIENT) {SetCursor(LoadCursor(nullptr,IDC_HAND));return TRUE;} break;
    case WM_DESTROY: if (v->font) DeleteObject(v->font); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(win,msg,wp,lp);
}
}
}
int view_scanned_page(const wchar_t* argument) {
    using namespace fsu101;
    wchar_t* end=nullptr;
    auto handle=reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(std::wcstoull(argument,&end,10)));
    if (!handle || *end) return 2;
    const auto* info=static_cast<const BITMAPINFO*>(MapViewOfFile(handle,FILE_MAP_READ,0,0,0));
    if (!info) return 2;
    CloseHandle(handle);
    MEMORY_BASIC_INFORMATION region{};
    const auto& h=info->bmiHeader;
    if (!VirtualQuery(info,&region,sizeof(region)) || h.biSize!=sizeof(h) || h.biPlanes!=1 ||
        h.biWidth<=0 || h.biWidth>LONG(FSU101_BED_WIDTH) || h.biHeight<=0 || h.biHeight>LONG(FSU101_BED_HEIGHT) ||
        h.biCompression!=BI_RGB || (h.biBitCount!=1 && h.biBitCount!=8 && h.biBitCount!=24)) return 2;
    const unsigned palette=h.biBitCount==24 ? 0 : 1u<<h.biBitCount;
    const size_t offset=sizeof(h)+palette*sizeof(RGBQUAD);
    const size_t bytes=size_t((h.biWidth*h.biBitCount+31)/32)*4*h.biHeight;
    if (h.biClrUsed!=palette || bytes!=h.biSizeImage || offset+bytes>region.RegionSize) return 2;
    Viewer viewer{info,reinterpret_cast<const BYTE*>(info)+offset,{h.biWidth,h.biHeight}};
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{}; wc.hInstance=GetModuleHandleW(nullptr); wc.lpfnWndProc=procedure; wc.lpszClassName=viewer_class;
    wc.hCursor=LoadCursor(nullptr,IDC_ARROW); wc.hIcon=LoadIcon(nullptr,IDI_APPLICATION);
    if (!RegisterClassW(&wc)) return 3;
    MONITORINFO mon{sizeof(mon),{},{},0};
    GetMonitorInfoW(MonitorFromPoint(POINT{},MONITOR_DEFAULTTOPRIMARY),&mon);
    int dpi=GetDpiForSystem();
    HWND win=CreateWindowW(viewer_class,L"Canon FSU101 — Scanned page",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
        CW_USEDEFAULT,CW_USEDEFAULT,std::min<LONG>(MulDiv(800,dpi,96),mon.rcWork.right-mon.rcWork.left),
        std::min<LONG>(MulDiv(840,dpi,96),mon.rcWork.bottom-mon.rcWork.top),nullptr,nullptr,wc.hInstance,&viewer);
    if (!win) return 3;
    ShowWindow(win,SW_SHOWNOACTIVATE);
    MSG m{};
    while (GetMessageW(&m,nullptr,0,0)>0) {
        if (m.message==WM_KEYDOWN && m.wParam==VK_ESCAPE) {DestroyWindow(win);continue;}
        if (m.message==WM_KEYDOWN && m.wParam==VK_TAB && IsDialogMessageW(win,&m)) continue;
        TranslateMessage(&m); DispatchMessageW(&m);
    }
    UnmapViewOfFile(info); return 0;
}

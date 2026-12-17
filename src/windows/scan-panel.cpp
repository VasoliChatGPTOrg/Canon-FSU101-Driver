#include "scan-panel.h"
#include "preview-geometry.h"
#include "crop-export.h"
#include "document-options.h"
#include "../worker/image-processing.h"
#include <windowsx.h>
#include <commdlg.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <string>

namespace fsu101 {
namespace {
enum ControlId {
    canvas_id = 120, preset_id, area_title, image_title, preset_label, dpi_label, mode_label,
    tones_title, paper_label, area_note, left_label, top_label, width_label, height_label,
    slider_id = 140, tone_label = 150, min_label = 160, max_label = 170,
    zoom_out=180, zoom_in, zoom_fit, zoom_label, switch_view, document_menu, actual_size,
    image_menu, tool, copy_crop, save_crop, copy_all, save_all, top_left
};
constexpr std::array zoom_levels{100,150,200,300,400,600,800};
SIZE bed(const FsuRequest& request)
{
    return (request.flags&FSU101_AMBIENT) ? SIZE{FSU101_A4_WIDTH,FSU101_A4_HEIGHT} : SIZE{bed_width,bed_height};
}
constexpr UINT_PTR tone_timer = 2;
enum Grip { west = 1, east = 2, north = 4, south = 8, move = 16, draw = 32 };

struct Preset {
    const wchar_t* name;
    unsigned dpi, mode, gamma, threshold;
    int brightness, contrast;
};
constexpr std::array profiles{
    Preset{L"Printed text / OCR", 300, FSU_GRAY, 110, 128, 0, 0},
    Preset{L"Small type", 600, FSU_GRAY, 110, 128, 0, 0},
    Preset{L"Faint print", 400, FSU_GRAY, 95, 128, -8, 12},
    Preset{L"Book / uneven background", 300, FSU_ADAPTIVE, 100, 134, 0, 0},
    Preset{L"Color photograph", 600, FSU_RGB, 110, 128, 0, 0}
};
struct Tone { int edit, low, high; const wchar_t* name; };
constexpr std::array tones{
    Tone{brightness_control,-100,100,L"Brightness"}, Tone{contrast_control,-100,100,L"Contrast"},
    Tone{gamma_control,50,300,L"Gamma"}, Tone{threshold_control,0,255,L"Threshold"}
};
constexpr const wchar_t* modes[]{L"Grayscale", L"Color (RGB)", L"Black & white", L"Error diffusion", L"Adaptive text"};

std::wstring number(int value, int decimals = 0)
{
    wchar_t s[32];
    if (decimals == 2) std::swprintf(s, std::size(s), L"%d.%02d", value / 100, value % 100);
    else if (decimals == 1) std::swprintf(s, std::size(s), L"%d.%d", value / 10, value % 10);
    else std::swprintf(s, std::size(s), L"%d", value);
    return s;
}

bool field(HWND window, int id, int decimals, int low, int high, int& value)
{
    wchar_t s[40]{};
    GetDlgItemTextW(window,id,s,static_cast<int>(std::size(s)));
    for (auto& c : s) if (c == L',') c = L'.';
    wchar_t* end = nullptr;
    const double v = std::wcstod(s,&end) * (decimals == 2 ? 100 : decimals == 1 ? 10 : 1);
    // x87 may retain a fractional rounding error for a displayed endpoint
    // such as 355.6 mm multiplied by ten. Compare at the field precision.
    if (end == s || *end || !std::isfinite(v) || v < low-1e-8 || v > high+1e-8) return false;
    value = static_cast<int>(std::lround(v));
    return true;
}
void choose(HWND win,int id,unsigned item) { SendDlgItemMessageW(win,id,CB_SETCURSEL,item,0); }
int chosen(HWND win,int id) { return static_cast<int>(SendDlgItemMessageW(win,id,CB_GETCURSEL,0,0)); }
RECT area(const FsuRequest& r) {
    return {static_cast<LONG>(r.x),static_cast<LONG>(r.y),static_cast<LONG>(r.x+r.width),static_cast<LONG>(r.y+r.height)};
}
void set_area(FsuRequest& r,RECT a) { r.x=a.left; r.y=a.top; r.width=a.right-a.left; r.height=a.bottom-a.top; }
int tone_value(const FsuRequest& r,int i) {
    const int v[]{r.brightness,r.contrast,static_cast<int>(r.gamma),static_cast<int>(r.threshold)};
    return v[i];
}
void set_tone(FsuRequest& r,int i,int v) {
    switch (i) { case 0: r.brightness=v; break; case 1: r.contrast=v; break; case 2: r.gamma=v; break; case 3: r.threshold=v; break; }
}
}

SIZE ScanPanel::initial_size(HWND parent,DWORD style)
{
    MONITORINFO monitor{sizeof(MONITORINFO),{}, {},0};
    GetMonitorInfoW(MonitorFromWindow(parent,MONITOR_DEFAULTTOPRIMARY),&monitor);
    const UINT parent_dpi = parent ? GetDpiForWindow(parent) : 0;
    const UINT dpi = parent_dpi ? parent_dpi : GetDpiForSystem();
    RECT bounds{0,0,MulDiv(960,dpi,96),MulDiv(704,dpi,96)};
    AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_TOOLWINDOW,dpi);
    return {std::min(bounds.right-bounds.left,monitor.rcWork.right-monitor.rcWork.left),
            std::min(bounds.bottom-bounds.top,monitor.rcWork.bottom-monitor.rcWork.top)};
}

bool ScanPanel::create(HWND window,const FsuRequest& request,unsigned paper,bool settings_only)
{
    window_=window; values_=request; paper_=paper; busy_=false; syncing_=true; preview_pending_=false;
    view_={}; scan_view_={}; reviewing_=false; hand_=false; zoom_index_=0; panning_=false;
    colors_=PanelColors::current();
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_BAR_CLASSES};
    bool ok=InitCommonControlsEx(&controls)!=FALSE;
    auto child=[&](const wchar_t* type,const wchar_t* title,DWORD style,int id,DWORD ex=0) {
        HWND item=CreateWindowExW(ex,type,title,WS_VISIBLE|WS_CHILD|style,0,0,1,1,window,
                                  reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        ok=ok && item;
        return item;
    };
    auto label=[&](const wchar_t* text,int id,DWORD style=SS_LEFT) {child(L"STATIC",text,style|SS_CENTERIMAGE,id);};
    auto custom_face=[&](HWND control) {
        ok=ok && SetWindowSubclass(control,control_proc,1,reinterpret_cast<DWORD_PTR>(this));
        return control;
    };
    auto combo=[&](int id){return custom_face(child(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL,id));};
    auto add=[](HWND list,const wchar_t* text) {SendMessageW(list,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(text));};
    auto edit=[&](int id){child(L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_AUTOHSCROLL,id);};

    label(L"Scan area",area_title);
    if (!settings_only) child(L"BUTTON",L"Preview glass",WS_TABSTOP|BS_OWNERDRAW,preview_button);
    canvas_=child(L"STATIC",L"Scan area preview",SS_NOTIFY,canvas_id);
    ok=ok && SetWindowSubclass(canvas_,canvas_proc,1,reinterpret_cast<DWORD_PTR>(this));
    child(L"BUTTON",L"Image…",WS_TABSTOP|BS_OWNERDRAW,image_menu);
    child(L"BUTTON",L"Pan",WS_TABSTOP|BS_OWNERDRAW,tool);
    label(L"Drag to crop",area_note);
    for (const auto& [id,text] : {std::pair{zoom_out,L"−"}, {zoom_in,L"+"}, {zoom_fit,L"Fit"}})
        child(L"BUTTON",text,WS_TABSTOP|BS_OWNERDRAW,id);
    label(L"100%",zoom_label,SS_CENTER);
    label(L"Page size",paper_label);
    HWND size=combo(size_control);
    for (const auto& p:papers) add(size,p.label);
    choose(window,size_control,paper_);
    child(L"BUTTON",L"Auto-trim borders",WS_TABSTOP|BS_AUTOCHECKBOX,automatic_control);
    const wchar_t* fields[]{L"Left (mm)",L"Top (mm)",L"Width (mm)",L"Height (mm)"};
    for (int i=0;i<4;++i) { label(fields[i],left_label+i); edit(crop_left+i); }

    label(L"Image settings",image_title);
    child(L"BUTTON",L"Options…",WS_TABSTOP|BS_OWNERDRAW,document_menu);
    label(L"Quality preset",preset_label);
    HWND preset=combo(preset_id);
    for (const auto& p:profiles) add(preset,p.name);
    add(preset,L"Custom");
    label(L"Resolution",dpi_label); label(L"Image mode",mode_label);
    HWND dpi=combo(resolution_control);
    for (auto d:resolutions) add(dpi,(std::to_wstring(d)+L" dpi").c_str());
    HWND mode=combo(mode_control);
    for (const auto* text:modes) add(mode,text);
    label(L"Tone adjustments",tones_title);
    for (int i=0;i<4;++i) {
        const Tone& t=tones[i];
        label(t.name,tone_label+i);
        edit(t.edit);
        HWND slider=custom_face(child(TRACKBAR_CLASSW,t.name,TBS_HORZ|TBS_NOTICKS|WS_TABSTOP,slider_id+i));
        SendMessageW(slider,TBM_SETRANGEMIN,FALSE,t.low);
        SendMessageW(slider,TBM_SETRANGEMAX,FALSE,t.high);
        SendMessageW(slider,TBM_SETPAGESIZE,0,i==2 ? 10 : 5);
        const int decimals=i==2 ? 2 : 0;
        label(number(t.low,decimals).c_str(),min_label+i);
        label(number(t.high,decimals).c_str(),max_label+i,SS_RIGHT);
    }
    child(L"BUTTON",L"Wait for scanner START",WS_TABSTOP|BS_AUTOCHECKBOX,button_control);
    if (!settings_only) {
        ShowWindow(child(L"BUTTON",L"Last scan",WS_TABSTOP|BS_OWNERDRAW,switch_view),SW_HIDE);
        ShowWindow(child(L"BUTTON",L"1:1",WS_TABSTOP|BS_OWNERDRAW,actual_size),SW_HIDE);
    }
    CheckDlgButton(window,automatic_control,(request.flags&FSU101_AUTO_CROP) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(window,button_control,(request.flags&FSU101_BUTTON_START) ? BST_CHECKED : BST_UNCHECKED);
    label(L"Ready",status_control);
    child(L"BUTTON",L"Close",WS_TABSTOP|BS_OWNERDRAW,close_button);
    child(L"BUTTON",settings_only ? L"Apply" : L"Scan",WS_TABSTOP|BS_OWNERDRAW,scan_button);
    syncing_=false;
    if (!ok) return false;
    sync_area(); sync_tones(); match_preset();
    scale_=0; layout(); enable(true);
    return true;
}

void ScanPanel::layout()
{
    RECT r{}; GetClientRect(window_,&r);
    if (!r.right || !r.bottom) return;
    const int scale=std::max(1,std::min({static_cast<int>(GetDpiForWindow(window_)),MulDiv(r.right,96,720),MulDiv(r.bottom,96,508)}));
    auto px=[scale](int n){return MulDiv(n,scale,96);};
    if (scale!=scale_) {
        const HFONT old_fonts[]{font_,title_font_,small_font_,group_font_};
        auto font=[&](int height,int weight) {
            return CreateFontW(-px(height),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        };
        font_=font(14,FW_NORMAL); title_font_=font(23,FW_SEMIBOLD);
        small_font_=font(12,FW_NORMAL); group_font_=font(16,FW_SEMIBOLD);
        for (HWND c=GetWindow(window_,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)) {
            const int id=GetDlgCtrlID(c);
            HFONT face=font_;
            if (id==area_title || id==image_title) face=title_font_;
            else if (id==tones_title || id==scan_button) face=group_font_;
            else if (id==area_note || (id>=left_label && id<=height_label) ||
                     (id>=min_label && id<max_label+4)) face=small_font_;
            SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(face),TRUE);
        }
        for (HFONT old:old_fonts) if (old) DeleteObject(old);
        scale_=scale;
    }
    const int w=MulDiv(r.right,96,scale), h=MulDiv(r.bottom,96,scale);
    const int pad=w<780 ? 16 : 24;
    const int side=std::clamp(w/3-8,248,332), x=w-side-pad;
    const int split=x-pad, left=pad, preview_w=split-2*pad;
    const int desk=h-158, footer=h-54;
    const int extra=std::clamp(h-508,0,150);
    const int rule=166+extra/9;
    inspector_x_=px(split); desk_bottom_=px(desk); footer_y_=px(footer); tone_rule_=px(rule);
    auto place=[&](int id,int xx,int yy,int width,int height) {
        if (HWND c=GetDlgItem(window_,id)) MoveWindow(c,px(xx),px(yy),px(width),px(height),TRUE);
    };
    auto dropdown=[&](int id,int xx,int yy,int width,int list_height) {
        place(id,xx,yy,width,list_height);
        SendDlgItemMessageW(window_,id,CB_SETITEMHEIGHT,static_cast<WPARAM>(-1),px(27));
    };
    auto entry=[&](int id,int xx,int yy,int width) {place(id,xx+6,yy+5,width-12,18);};
    const bool has_scan=!scan_pixels_.empty();
    place(area_title,left,12,preview_w-(has_scan ? 224 : 130),36);
    place(switch_view,split-pad-212,14,92,32);
    place(preview_button,split-pad-114,14,114,32);
    place(canvas_id,0,54,split,desk-93);
    const int tools_width=reviewing_ ? 190 : 145;
    place(image_menu,left,desk-35,72,26);
    place(tool,left+77,desk-35,56,26);
    const int note_width=preview_w-tools_width-148;
    place(area_note,left+141,desk-34,note_width>=100 ? note_width : 0,25);
    const int z=split-pad-tools_width;
    place(zoom_out,z,desk-35,27,26); place(zoom_label,z+28,desk-35,45,26);
    place(zoom_in,z+74,desk-35,27,26); place(zoom_fit,z+106,desk-35,39,26);
    place(actual_size,z+150,desk-35,40,26);
    place(paper_label,left,desk+9,65,29);
    const int paper_w=std::clamp(preview_w-235,95,185);
    dropdown(size_control,left+68,desk+9,paper_w,244);
    place(automatic_control,left+80+paper_w,desk+9,preview_w-80-paper_w,28);
    const int cell=(preview_w-30)/4;
    for (int i=0;i<4;++i) {
        place(left_label+i,left+i*(cell+10),desk+44,cell,17);
        entry(crop_left+i,left+i*(cell+10),desk+64,cell);
    }
    place(image_title,x,12,side-88,36); place(document_menu,x+side-84,15,84,30);
    place(preset_label,x,54,side,18); dropdown(preset_id,x,75,side,230);
    const int first=side*2/5;
    place(dpi_label,x,111,first,18); place(mode_label,x+first+10,111,side-first-10,18);
    dropdown(resolution_control,x,132,first,215); dropdown(mode_control,x+first+10,132,side-first-10,205);
    place(tones_title,x,rule+9,side-62,28);
    for (int i=0;i<4;++i) {
        const int y=rule+34+i*(46+extra/10);
        place(tone_label+i,x,y,side-70,27); entry(tones[i].edit,x+side-58,y,58);
        place(min_label+i,x,y+32,36,18); place(slider_id+i,x+36,y+30,side-72,23);
        place(max_label+i,x+side-36,y+32,36,18);
    }
    place(button_control,x,footer-33,side,23);
    place(status_control,left,footer+10,w-282,33);
    place(close_button,w-pad-197,footer+10,82,34);
    place(scan_button,w-pad-104,footer+10,104,34);
    RedrawWindow(window_,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);

}

void ScanPanel::sync_area()
{
    syncing_=true;
    choose(window_,size_control,paper_);
    const unsigned values[]{values_.x,values_.y,values_.width,values_.height};
    for (int i=0;i<4;++i)
        SetDlgItemTextW(window_,crop_left+i,number(tenths_mm(values[i]),1).c_str());
    syncing_=false;
    InvalidateRect(canvas_,nullptr,FALSE);
}
bool ScanPanel::read_area()
{
    const auto extent=bed(values_);
    const unsigned current[]{values_.x,values_.y,values_.width,values_.height};
    unsigned result[4];
    for (int i=0;i<4;++i) {
        const unsigned limit=i%2 ? extent.cy : extent.cx;
        int mm=0;
        if (!field(window_,crop_left+i,1,0,static_cast<int>(tenths_mm(limit)),mm)) return false;
        // Keep exact mouse/TWAIN coordinates when their rounded display is unchanged.
        result[i]=static_cast<unsigned>(mm)==tenths_mm(current[i]) ? current[i] : std::min(millimeters(mm),limit);
    }
    if (result[2]<16 || result[3]<16 || result[0]+result[2]>unsigned(extent.cx) || result[1]+result[3]>unsigned(extent.cy)) return false;
    values_.x=result[0]; values_.y=result[1]; values_.width=result[2]; values_.height=result[3];
    return true;
}
void ScanPanel::sync_tones()
{
    syncing_=true;
    choose(window_,resolution_control,static_cast<unsigned>(std::find(resolutions.begin(),resolutions.end(),values_.dpi)-resolutions.begin()));
    choose(window_,mode_control,values_.mode);
    for (int i=0;i<4;++i) {
        const int v=tone_value(values_,i);
        SendDlgItemMessageW(window_,slider_id+i,TBM_SETPOS,TRUE,v);
        SetDlgItemTextW(window_,tones[i].edit,number(v,i==2 ? 2 : 0).c_str());
    }
    syncing_=false;
}
bool ScanPanel::read_tones()
{
    for (int i=0;i<4;++i) {
        if (i==3 && values_.mode<FSU_BINARY && !(values_.flags&fsu_multistream)) continue;
        int value=0;
        if (!field(window_,tones[i].edit,i==2 ? 2 : 0,tones[i].low,tones[i].high,value)) return false;
        set_tone(values_,i,value);
        SendDlgItemMessageW(window_,slider_id+i,TBM_SETPOS,TRUE,value);
    }
    return true;
}
void ScanPanel::match_preset()
{
    unsigned i=0;
    for (const auto& p:profiles) {
        if (values_.dpi==p.dpi && values_.mode==p.mode && values_.gamma==p.gamma &&
            values_.brightness==p.brightness && values_.contrast==p.contrast &&
            (values_.mode<FSU_BINARY || values_.threshold==p.threshold)) break;
        ++i;
    }
    choose(window_,preset_id,i);
}
bool ScanPanel::read(FsuRequest& request,unsigned& paper)
{
    if (!read_area() || !read_tones()) return false;
    values_.flags &= ~(FSU101_AUTO_CROP|FSU101_BUTTON_START);
    if ((values_.flags&FSU101_AMBIENT) && !fits_ambient(values_)) return false;
    if (IsDlgButtonChecked(window_,automatic_control)==BST_CHECKED) values_.flags|=FSU101_AUTO_CROP;
    if (IsDlgButtonChecked(window_,button_control)==BST_CHECKED) values_.flags|=FSU101_BUTTON_START;
    request=values_; paper=paper_;
    return true;
}
void ScanPanel::enable(bool enabled)
{
    busy_=!enabled;
    for (int id:std::initializer_list<int>{scan_button,preview_button,document_menu,automatic_control,button_control,size_control,preset_id,
                 resolution_control,mode_control,crop_left,crop_top,crop_width,crop_height})
        if (HWND item=GetDlgItem(window_,id)) EnableWindow(item,enabled);
    EnableWindow(canvas_,enabled || reviewing_);
    for (int i=0;i<4;++i) {
        const bool active=enabled && (i!=3 || values_.mode>=FSU_BINARY || (values_.flags&fsu_multistream));
        for (int id:{tones[i].edit,slider_id+i,tone_label+i,min_label+i,max_label+i})
            EnableWindow(GetDlgItem(window_,id),active);
    }
    sync_zoom();
    InvalidateRect(window_,nullptr,FALSE);
}

bool ScanPanel::scanned_page(Frame&& frame) try
{
    if (!window_ || !canvas_ || !frame.width || !frame.height) return false;
    const PackedDib dib(frame);
    if (frame.pixels.size()!=size_t(dib.row_bytes)*frame.height) return false;
    dib.take_for_display(std::move(frame),scan_info_,scan_pixels_);
    scan_view_={}; scan_hand_=true;
    scan_crop_={0,0,scan_size().cx,scan_size().cy};
    show_result(true);
    UpdateWindow(canvas_);
    return true;
}
catch (const std::bad_alloc&) { return false; }

void ScanPanel::show_result(bool show)
{
    reset_drag(false);
    reviewing_=show;
    SetDlgItemTextW(window_,area_title,show ? L"Scanned page" : L"Scan area");
    SetWindowTextW(canvas_,show ? L"Scanned page" : L"Scan area preview");
    SetDlgItemTextW(window_,switch_view,show ? L"Scan area" : L"Last scan");
    if (show) {
        const SIZE size=scan_size();
        const LONG dpi=MulDiv(scan_info_.header.biXPelsPerMeter,254,10000);
        wchar_t text[96];
        std::swprintf(text,std::size(text),L"%ld × %ld px  ·  %ld dpi",size.cx,size.cy,dpi);
        SetDlgItemTextW(window_,area_note,text);
    } else SetDlgItemTextW(window_,area_note,hand_ ? L"Drag to pan" : L"Drag to crop");
    ShowWindow(GetDlgItem(window_,switch_view),scan_pixels_.empty() ? SW_HIDE : SW_SHOWNA);
    ShowWindow(GetDlgItem(window_,actual_size),show ? SW_SHOWNA : SW_HIDE);
    EnableWindow(canvas_,show || !busy_);
    layout();
    sync_zoom();
}

void ScanPanel::paint_window(HDC dc)
{
    RECT r{}; GetClientRect(window_,&r);
    fill(dc,r,colors_.surface);
    fill(dc,{0,0,inspector_x_,desk_bottom_},colors_.desk);
    fill(dc,{0,desk_bottom_,inspector_x_,footer_y_},colors_.footer);
    fill(dc,{inspector_x_,0,inspector_x_+1,footer_y_},colors_.border);
    fill(dc,{0,footer_y_,r.right,footer_y_+1},colors_.border);
    const int pad=MulDiv(20,scale_,96);
    fill(dc,{inspector_x_+pad,tone_rule_,r.right-pad,tone_rule_+1},colors_.border);
    for (int id=gamma_control;id<=crop_height;++id) {
        const HWND edit=GetDlgItem(window_,id);
        RECT box{};
        if (!edit || !GetWindowRect(edit,&box)) continue;
        MapWindowPoints(nullptr,window_,reinterpret_cast<POINT*>(&box),2);
        InflateRect(&box,MulDiv(6,scale_,96),MulDiv(5,scale_,96));
        rounded(dc,box,MulDiv(5,scale_,96),IsWindowEnabled(edit) ? colors_.surface : colors_.footer,
                GetFocus()==edit ? colors_.accent : colors_.border);
    }
}

bool ScanPanel::message(HWND window,UINT msg,WPARAM wp,LPARAM lp,LRESULT& result)
{
    if (window!=window_) return false;
    if (msg==WM_NCDESTROY) {
        for (HFONT f:{font_,title_font_,small_font_,group_font_}) if (f) DeleteObject(f);
        font_=title_font_=small_font_=group_font_=nullptr; window_=canvas_=nullptr;
        reference_={}; display_=std::vector<uint32_t>{}; scan_pixels_=std::vector<uint8_t>{}; drag_=0;
        return false;
    }
    if (msg==WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc=BeginPaint(window,&paint); paint_window(dc); EndPaint(window,&paint);
        return true;
    }
    if (msg==WM_ERASEBKGND) {result=1; return true;}
    if (msg==WM_SYSCOLORCHANGE || msg==WM_SETTINGCHANGE || msg==WM_THEMECHANGED) {
        colors_=PanelColors::current();
        RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return false;
    }
    if (msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLOREDIT || msg==WM_CTLCOLORBTN) {
        const auto item=reinterpret_cast<HWND>(lp);
        const int id=GetDlgCtrlID(item);
        auto dc=reinterpret_cast<HDC>(wp);
        COLORREF bg=colors_.surface, fg=colors_.ink;
        if (id==area_title || id==area_note || id==preview_button || (id>=zoom_out && id<=zoom_label)) {
            bg=colors_.desk; fg=id==area_note ? colors_.desk_muted : colors_.desk_text;
        } else if (id==paper_label || id==automatic_control || (id>=left_label && id<=height_label)) {
            bg=colors_.footer; fg=colors_.muted;
        } else if (id==status_control || (id>=min_label && id<max_label+4)) fg=colors_.muted;
        if (!IsWindowEnabled(item)) {
            fg=colors_.disabled;
            if (id>=gamma_control && id<=threshold_control) bg=colors_.footer;
        }
        SetBkColor(dc,bg); SetDCBrushColor(dc,bg); SetTextColor(dc,fg);
        result=reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH)); return true;
    }
    if (msg==WM_DRAWITEM && (wp==scan_button || wp==close_button || wp==document_menu || wp==preview_button || wp==switch_view || wp==actual_size || wp==image_menu || wp==tool || (wp>=zoom_out && wp<=zoom_fit))) {
        paint_action(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp),colors_,scale_,wp==scan_button,wp==preview_button || wp==switch_view || wp==actual_size || wp==image_menu || wp==tool || (wp>=zoom_out && wp<=zoom_fit));
        result=TRUE; return true;
    }
    if (msg==WM_SIZE && canvas_) { layout(); sync_zoom(); return true; }
    if (msg==WM_DPICHANGED) {
        const auto* r=reinterpret_cast<RECT*>(lp);
        SetWindowPos(window,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);
        layout(); sync_zoom(); return true;
    }
    if (msg==WM_GETMINMAXINFO) {
        auto* info=reinterpret_cast<MINMAXINFO*>(lp);
        const int dpi=GetDpiForWindow(window);
        RECT r{0,0,MulDiv(720,dpi,96),MulDiv(508,dpi,96)};
        AdjustWindowRectExForDpi(&r,static_cast<DWORD>(GetWindowLongPtrW(window,GWL_STYLE)),FALSE,WS_EX_TOOLWINDOW,dpi);
        MONITORINFO monitor{sizeof(MONITORINFO),{}, {},0};
        GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor);
        info->ptMinTrackSize={std::min(r.right-r.left,monitor.rcWork.right-monitor.rcWork.left),
                              std::min(r.bottom-r.top,monitor.rcWork.bottom-monitor.rcWork.top)};
        return true;
    }
    if (msg==WM_TIMER && wp==tone_timer) {
        KillTimer(window,tone_timer); refresh_preview(); return true;
    }
    if (msg==WM_MOUSEWHEEL && wheel(wp,lp)) return true;
    if (msg==WM_HSCROLL && lp && !busy_) {
        const int i=GetDlgCtrlID(reinterpret_cast<HWND>(lp))-slider_id;
        if (i<0 || i>=4) return false;
        const int v=static_cast<int>(SendMessageW(reinterpret_cast<HWND>(lp),TBM_GETPOS,0,0));
        set_tone(values_,i,v);
        syncing_=true;
        SetDlgItemTextW(window,tones[i].edit,number(v,i==2 ? 2 : 0).c_str());
        syncing_=false;
        match_preset();
        // Coalesce thumb updates without postponing the display until mouse-up.
        if (!reference_.pixels.empty() && !preview_pending_) {
            preview_pending_=SetTimer(window,tone_timer,25,nullptr)!=0;
            if (!preview_pending_) refresh_preview();
        }
        return true;
    }
    if (msg!=WM_COMMAND || syncing_) return false;
    const int id=LOWORD(wp), code=HIWORD(wp);
    if (code==BN_CLICKED && id>=image_menu && id<=top_left && (!busy_ || reviewing_)) {
        if (id==image_menu) {
            RECT r{}; GetWindowRect(GetDlgItem(window_,id),&r);
            image_menu_at({r.left,r.bottom});
        } else image_action(id);
        return true;
    }
    if (code==BN_CLICKED && id>=zoom_out && id<=zoom_fit) {
        if (id==zoom_fit && reviewing_) {
            scan_view_={}; sync_zoom(); InvalidateRect(canvas_,nullptr,FALSE);
        } else change_zoom(id==zoom_fit ? -int(zoom_levels.size()) : id==zoom_in ? 1 : -1,middle(viewport()));
        return true;
    }
    if (code==BN_CLICKED && id==actual_size && reviewing_) {
        scan_view_.set(viewport(),scan_size(),pixel_zoom(),middle(viewport()));
        sync_zoom(); InvalidateRect(canvas_,nullptr,FALSE); return true;
    }
    if (code==BN_CLICKED && id==switch_view && !scan_pixels_.empty()) {
        show_result(!reviewing_); return true;
    }
    if (busy_) return false;
    if (code==BN_CLICKED && id==document_menu) { document_options(); return true; }
    if ((code==EN_SETFOCUS || code==EN_KILLFOCUS) && id>=gamma_control && id<=crop_height)
        InvalidateRect(window,nullptr,FALSE);
    if (code==CBN_SELCHANGE) {
        const int index=chosen(window,id);
        if (index<0) return false;
        if (id==size_control) {
            paper_=static_cast<unsigned>(index);
            if (paper_<custom_paper) {
                values_.x=values_.y=0; values_.width=papers[paper_].width; values_.height=papers[paper_].height;
            }
            if (!fits_ambient(values_) && (values_.flags&FSU101_AMBIENT)) {
                values_.flags &= ~FSU101_AMBIENT;
                reference_={}; display_.clear();
                SetDlgItemTextW(window_,status_control,L"Open-cover compensation is off for this page size.");
            }
            sync_area(); return true;
        }
        if (id==preset_id) {
            if (static_cast<unsigned>(index)>=profiles.size()) return true;
            const auto& p=profiles[index];
            values_.dpi=p.dpi; values_.mode=p.mode; values_.gamma=p.gamma; values_.threshold=p.threshold;
            values_.brightness=p.brightness; values_.contrast=p.contrast;
            sync_tones();
        } else if (id==mode_control) {
            values_.mode=static_cast<unsigned>(index); match_preset();
        } else if (id==resolution_control) {
            values_.dpi=resolutions[index]; match_preset();
            InvalidateRect(canvas_,nullptr,FALSE);
            return true;
        } else return false;
        if (values_.mode!=FSU_RGB) values_.flags &= ~(FSU101_AUTO_COLOR|fsu_multistream);
        enable(true); refresh_preview(); return true;
    }
    if (code==EN_CHANGE && id>=crop_left && id<=crop_height) {
        paper_=custom_paper; choose(window,size_control,paper_);
        if (read_area()) InvalidateRect(canvas_,nullptr,FALSE);
        return true;
    }
    if (code==EN_CHANGE && id>=gamma_control && id<=threshold_control) {
        if (read_tones()) {match_preset(); refresh_preview();}
        return true;
    }
    return false;
}

void ScanPanel::image_menu_at(POINT point)
{
    if (selecting_area() || (!reviewing_ && (busy_ || display_.empty()))) return;
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu,MF_STRING,copy_crop,L"Copy selection");
    AppendMenuW(menu,MF_STRING,save_crop,L"Save selection as BMP…");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,copy_all,L"Copy entire image");
    AppendMenuW(menu,MF_STRING,save_all,L"Save entire image as BMP…");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,tool,hand() ? L"Select area" : L"Pan and hide frame");
    AppendMenuW(menu,MF_STRING,top_left,L"Go to top left");
    choosing_options_=true;
    const int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,point.x,point.y,0,window_,nullptr);
    DestroyMenu(menu);
    choosing_options_=false;
    if (id) image_action(id);
}
void ScanPanel::image_action(int id)
{
    if (selecting_area() || (busy_ && !reviewing_)) return;
    if (id==tool || id==top_left) {
        if (id==top_left) {
            (reviewing_ ? scan_view_ : view_).pan(viewport(),extent(),1000000,1000000);
        }
        (reviewing_ ? scan_hand_ : hand_)=id==top_left || !hand();
        if (!reviewing_) SetDlgItemTextW(window_,area_note,hand() ? L"Drag to pan" : L"Drag to crop");
        sync_zoom(); InvalidateRect(canvas_,nullptr,FALSE);
    } else if (reviewing_ || !display_.empty()) {
        choosing_options_=true;
        try { export_image(id==save_crop || id==save_all,id==save_all || id==copy_all); }
        catch (const std::bad_alloc&) {SetDlgItemTextW(window_,status_control,L"Not enough memory to export this image.");}
        choosing_options_=false;
    }
}
void ScanPanel::export_image(bool save,bool whole)
{
    if (!reviewing_ && preview_pending_ && !refresh_preview()) {
        SetDlgItemTextW(window_,status_control,L"Could not render this preview."); return;
    }
    const SIZE size=reviewing_ ? scan_size() : SIZE{LONG(reference_.width),LONG(reference_.height)};
    RECT crop{0,0,size.cx,size.cy};
    if (!whole && reviewing_) crop=scan_crop_;
    if (!whole && !reviewing_) {
        const SIZE e=bed(values_);
        const RECT bounds=preview_bounds({0,0,e.cx,e.cy},e,size,values_), r=area(values_);
        auto sample=[](LONG x,LONG origin,LONG end,LONG count) {
            return std::clamp<LONG>(MulDiv(x-origin,count,end-origin),0,count);
        };
        crop={sample(r.left,bounds.left,bounds.right,size.cx),sample(r.top,bounds.top,bounds.bottom,size.cy),
              sample(r.right,bounds.left,bounds.right,size.cx),sample(r.bottom,bounds.top,bounds.bottom,size.cy)};
    }
    if (IsRectEmpty(&crop)) {SetDlgItemTextW(window_,status_control,L"Select an area inside the image."); return;}
    const auto& h=scan_info_.header;
    const void* data=reviewing_ ? static_cast<const void*>(scan_pixels_.data()) : display_.data();
    CropExport image(data,size.cx,reviewing_ ? h.biBitCount : 32,reviewing_ ? h.biXPelsPerMeter : 5906,crop);
    if (save) {
        wchar_t path[MAX_PATH]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize=sizeof dialog; dialog.hwndOwner=window_;
        dialog.lpstrFilter=L"Bitmap (*.bmp)\0*.bmp\0";
        dialog.lpstrFile=path; dialog.nMaxFile=MAX_PATH; dialog.lpstrDefExt=L"bmp";
        dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT;
        if (!GetSaveFileNameW(&dialog)) return;
        SetDlgItemTextW(window_,status_control,image.save(path) ? L"Image saved." : L"Could not save the image.");
    } else SetDlgItemTextW(window_,status_control,image.copy(window_) ? L"Image copied." : L"Could not copy the image.");
}

void ScanPanel::profile_file(bool save)
{
    struct Profile { uint32_t version; FsuRequest request; };
    Profile profile{1,{}};
    unsigned paper=paper_;
    if (save && !read(profile.request,paper)) {
        SetDlgItemTextW(window_,status_control,L"Check the scan frame and tone settings before saving."); return;
    }
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog); dialog.hwndOwner=window_;
    dialog.lpstrFilter=L"FSU101 scan settings (*.fsu101)\0*.fsu101\0";
    dialog.lpstrFile=path; dialog.nMaxFile=MAX_PATH; dialog.lpstrDefExt=L"fsu101";
    dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))) return;
    wchar_t temporary[MAX_PATH]{};
    if (save) {
        std::wstring directory(path);
        auto slash=directory.find_last_of(L"\\/");
        if (slash==std::wstring::npos || !GetTempFileNameW(directory.substr(0,slash+1).c_str(),L"FSU",0,temporary)) {
            SetDlgItemTextW(window_,status_control,L"Could not create the scan settings file."); return;
        }
    }
    HANDLE file=CreateFileW(save ? temporary : path,save ? GENERIC_WRITE : GENERIC_READ,
                            save ? 0 : FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    DWORD bytes=0; LARGE_INTEGER size{};
    bool ok=false;
    if (file!=INVALID_HANDLE_VALUE) {
        ok=save ? WriteFile(file,&profile,sizeof(profile),&bytes,nullptr)!=0 :
            GetFileSizeEx(file,&size) && size.QuadPart==sizeof(profile) && ReadFile(file,&profile,sizeof(profile),&bytes,nullptr);
        ok=CloseHandle(file) && ok && bytes==sizeof(profile);
    }
    if (save) {
        ok=ok && MoveFileExW(temporary,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
        if (!ok) DeleteFileW(temporary);
    }
    if (ok && !save) {
        auto optical=profile.request;
        optical.flags &= ~(fsu_multistream|fsu_text_orientation|fsu_barcodes);
        ok=profile.version==1 && fsu_valid_scan(&optical) && !(optical.flags&FSU101_PREVIEW) &&
            (!(profile.request.flags&fsu_multistream) || (optical.mode==FSU_RGB && !(optical.flags&FSU101_AUTO_COLOR))) &&
            (!(profile.request.flags&fsu_text_orientation) || !(optical.flags&FSU101_ROTATION_MASK));
        if (ok) {
            if ((values_.flags^profile.request.flags)&FSU101_AMBIENT) {reference_={}; display_.clear();}
            values_=profile.request; paper_=custom_paper;
            if (!values_.x && !values_.y) for (unsigned i=0;i<custom_paper;++i)
                if (papers[i].width==values_.width && papers[i].height==values_.height) {paper_=i;break;}
            CheckDlgButton(window_,automatic_control,(values_.flags&FSU101_AUTO_CROP) ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(window_,button_control,(values_.flags&FSU101_BUTTON_START) ? BST_CHECKED : BST_UNCHECKED);
            sync_area(); sync_tones(); match_preset(); enable(true); refresh_preview();
        }
    }
    SetDlgItemTextW(window_,status_control,ok ? (save ? L"Scan settings saved." : L"Scan settings loaded.") :
        (save ? L"Could not save the settings file." : L"Could not read compatible scan settings."));
}

void ScanPanel::document_options()
{
    HMENU menu=CreatePopupMenu();
    if (!menu) return;
    choosing_options_=true;
    struct Reset { bool& value; ~Reset(){value=false;} } reset{choosing_options_};
    constexpr unsigned toggle_first=1, ink_first=40, turn_first=60;
    for (unsigned i=0;i<document_toggles.size();++i) {
        const auto& option=document_toggles[i];
        if (i==1 || i==7) AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING|((values_.flags&option.flag) ? MF_CHECKED : 0),
                    toggle_first+i,option.label);
    }
    auto submenu=[&](const auto& names,unsigned first,unsigned selected,const wchar_t* title) {
        HMENU child=CreatePopupMenu();
        if (!child) return;
        for (unsigned i=0;i<names.size();++i) AppendMenuW(child,MF_STRING,first+i,names[i]);
        CheckMenuRadioItem(child,first,first+unsigned(names.size())-1,first+selected,MF_BYCOMMAND);
        if (!AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(child),title)) DestroyMenu(child);
    };
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    submenu(ink_names,ink_first,(values_.flags&FSU101_INK_MASK)>>FSU101_INK_SHIFT,L"Form ink");
    submenu(rotation_names,turn_first,(values_.flags&FSU101_ROTATION_MASK)>>FSU101_ROTATION_SHIFT,L"Page rotation");
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,80,L"Save scan settings…");
    AppendMenuW(menu,MF_STRING,81,L"Load scan settings…");
    RECT button{}; GetWindowRect(GetDlgItem(window_,document_menu),&button);
    unsigned id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTALIGN,button.right,button.bottom,0,window_,nullptr);
    DestroyMenu(menu);
    if (!id) return;
    if (id==80 || id==81) { profile_file(id==80); return; }
    if (id>=ink_first && id<ink_first+ink_names.size()) {
        values_.flags=(values_.flags&~FSU101_INK_MASK)|((id-ink_first)<<FSU101_INK_SHIFT);
    } else if (id>=turn_first && id<turn_first+rotation_names.size()) {
        values_.flags=(values_.flags&~(FSU101_ROTATION_MASK|fsu_text_orientation))|((id-turn_first)<<FSU101_ROTATION_SHIFT);
    } else if (id<=document_toggles.size()) {
        const unsigned flag=document_toggles[id-toggle_first].flag;
        toggle_document(values_,flag,!(values_.flags&flag));
        if (flag==FSU101_AMBIENT) {
            reference_={}; display_.clear(); InvalidateRect(canvas_,nullptr,FALSE);
            if ((values_.flags&flag) && !fits_ambient(values_)) {
                paper_=1; values_.x=values_.y=0;
                values_.width=papers[paper_].width; values_.height=papers[paper_].height;
                sync_area();
            }
            SetDlgItemTextW(window_,status_control,(values_.flags&flag) ?
                L"Open cover · up to A4. Keep the page still for both passes." : L"Normal illumination selected.");
        }
        sync_tones(); match_preset(); enable(true);
    }
    refresh_preview();
}

bool ScanPanel::preview(Frame&& frame) try
{
    if (frame.mode!=FSU_RGB || !frame.width || !frame.height ||
        frame.pixels.size()!=static_cast<std::size_t>(frame.width)*frame.height*3) return false;
    const auto extent=bed(values_);
    if (frame.width!=unsigned(extent.cx)/8 || frame.height!=unsigned(extent.cy)/8) return false;
    reference_=std::move(frame); // Keep every 150 dpi sample for close inspection.
    display_.clear();
    if (!refresh_preview()) return false;
    view_={}; zoom_index_=0; hand_=false;
    show_result(false);
    return true;
}
catch (const std::bad_alloc&) { return false; }

bool ScanPanel::refresh_preview() try
{
    preview_pending_=false;
    if (reference_.pixels.empty() || !canvas_) return false;
    const unsigned w=reference_.width,h=reference_.height;
    const unsigned channels=values_.mode==FSU_RGB || (values_.flags&FSU101_INK_MASK) ? 3 : 1;
    std::array<uint8_t,256> gamma{};
    for (unsigned i=0;i<256;++i)
        gamma[i]=static_cast<uint8_t>(std::lround(255.0*std::pow(i/255.0,100.0/values_.gamma)));
    std::vector<uint8_t> samples(static_cast<size_t>(w)*h*channels);
    for (size_t i=0;i<size_t(w)*h;++i) {
        const auto* rgb=&reference_.pixels[3*i];
        if (channels==1) samples[i]=gamma[(77u*rgb[0]+150u*rgb[1]+29u*rgb[2]+128)/256];
        else for (unsigned c=0;c<3;++c) samples[3*i+c]=gamma[rgb[c]];
    }
    FsuRequest r=values_; r.flags=FSU101_PREVIEW|(values_.flags&(FSU101_DOCUMENT_FLAGS|FSU101_INK_MASK)); r.x=r.y=0; r.width=w*8; r.height=h*8;
    Image input{samples.data(),w,h,w*channels,channels};
    FsuResponse reply{}; uint8_t* buffer=nullptr; size_t capacity=0; const uint8_t* pixels=nullptr;
    const bool rendered=fsu_render(&r,input,&reply,&buffer,&capacity,&pixels)!=0;
    std::unique_ptr<uint8_t,decltype(&std::free)> release(buffer,&std::free);
    if (!rendered) return false;
    display_.resize(size_t(w)*h);
    for (unsigned y=0;y<h;++y) {
        const auto* row=pixels+size_t(y)*fsu_stride(w,r.mode);
        for (unsigned x=0;x<w;++x) {
            uint32_t color;
            if (r.mode==FSU_RGB) color=(uint32_t(row[3*x])<<16)|(uint32_t(row[3*x+1])<<8)|row[3*x+2];
            else {
                unsigned gray=r.mode==FSU_GRAY ? row[x] : ((row[x/8]&(0x80u>>(x%8))) ? 255 : 0);
                color=gray*0x010101u;
            }
            display_[size_t(y)*w+x]=color;
        }
    }
    InvalidateRect(canvas_,nullptr,FALSE);
    return true;
}
catch (const std::bad_alloc&) { return false; }

RECT ScanPanel::viewport() const
{
    RECT r{}; GetClientRect(canvas_,&r);
    const int margin=MulDiv(32,scale_,96);
    InflateRect(&r,-std::min<int>(margin,std::max(0L,(r.right-1)/2)),
                   -std::min<int>(margin,std::max(0L,(r.bottom-1)/2)));
    return r;
}
SIZE ScanPanel::extent() const {return reviewing_ ? scan_size() : bed(values_);}
RECT ScanPanel::glass() const { return (reviewing_ ? scan_view_ : view_).page(viewport(),extent()); }
double ScanPanel::pixel_zoom() const
{
    const auto r=viewport(); const auto size=scan_size();
    return std::max(double(size.cx)/std::max(1L,r.right-r.left),double(size.cy)/std::max(1L,r.bottom-r.top));
}
void ScanPanel::sync_zoom()
{
    EnableWindow(GetDlgItem(window_,image_menu),reviewing_ || (!busy_ && !display_.empty()));
    EnableWindow(GetDlgItem(window_,tool),reviewing_ || !busy_);
    SetDlgItemTextW(window_,tool,hand() ? L"Crop" : L"Pan");
    if (reviewing_) {
        const double actual=pixel_zoom();
        EnableWindow(GetDlgItem(window_,zoom_out),scan_view_.zoom>std::min(1.,actual));
        EnableWindow(GetDlgItem(window_,zoom_in),scan_view_.zoom<std::max(8.,actual*2));
        EnableWindow(GetDlgItem(window_,zoom_fit),scan_view_.zoom!=1.);
        SetDlgItemTextW(window_,zoom_label,(std::to_wstring(std::lround(100*scan_view_.zoom/actual))+L"%").c_str());
        return;
    }
    EnableWindow(GetDlgItem(window_,zoom_out),!busy_ && zoom_index_>0);
    EnableWindow(GetDlgItem(window_,zoom_fit),!busy_ && zoom_index_>0);
    EnableWindow(GetDlgItem(window_,zoom_in),!busy_ && zoom_index_+1<zoom_levels.size());
    SetDlgItemTextW(window_,zoom_label,(std::to_wstring(zoom_levels[zoom_index_])+L"%").c_str());
}
void ScanPanel::change_zoom(int steps,POINT anchor)
{
    if (reviewing_) {
        if (!steps || selecting_area()) return;
        const double actual=pixel_zoom();
        const double next=std::clamp(scan_view_.zoom*std::pow(std::sqrt(2.),steps),std::min(1.,actual),std::max(8.,actual*2));
        scan_view_.set(viewport(),scan_size(),next,anchor);
        sync_zoom(); InvalidateRect(canvas_,nullptr,FALSE); return;
    }
    const unsigned next=std::clamp(int(zoom_index_)+steps,0,int(zoom_levels.size()-1));
    if (busy_ || selecting_area() || next==zoom_index_) return;
    zoom_index_=next; view_.set(viewport(),bed(values_),zoom_levels[next]/100.0,anchor);
    sync_zoom(); InvalidateRect(canvas_,nullptr,FALSE);
}
bool ScanPanel::wheel(WPARAM wp,LPARAM lp)
{
    POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    ScreenToClient(canvas_,&p);
    RECT client{}; GetClientRect(canvas_,&client);
    if (!PtInRect(&client,p)) return false;
    auto& view=reviewing_ ? scan_view_ : view_;
    change_zoom(view.wheel_steps(GET_WHEEL_DELTA_WPARAM(wp)),p); return true;
}
bool ScanPanel::handle_wheel_event(const MSG& event)
{
    POINT screen{GET_X_LPARAM(event.lParam),GET_Y_LPARAM(event.lParam)};
    return canvas_ && (!busy_ || reviewing_) && event.message==WM_MOUSEWHEEL && WindowFromPoint(screen)==canvas_ &&
           wheel(event.wParam,event.lParam);
}
RECT ScanPanel::selection(const RECT& g) const
{
    const auto extent=this->extent();
    RECT r=reviewing_ ? scan_crop_ : area(values_);
    return {g.left+MulDiv(r.left,g.right-g.left,extent.cx),g.top+MulDiv(r.top,g.bottom-g.top,extent.cy),
            g.left+MulDiv(r.right,g.right-g.left,extent.cx),g.top+MulDiv(r.bottom,g.bottom-g.top,extent.cy)};
}
int ScanPanel::hit(POINT p) const
{
    const RECT g=glass(),s=selection(g);
    RECT port=viewport(); InflateRect(&port,4,4);
    if (!PtInRect(&port,p)) return 0;
    const int pad=std::max(4,MulDiv(5,scale_,96));
    RECT nearby=s; InflateRect(&nearby,pad,pad);
    if (PtInRect(&nearby,p)) {
        int grip=0;
        if (std::abs(p.x-s.left)<=pad) grip|=west;
        else if (std::abs(p.x-s.right)<=pad) grip|=east;
        if (std::abs(p.y-s.top)<=pad) grip|=north;
        else if (std::abs(p.y-s.bottom)<=pad) grip|=south;
        if (grip) return grip;
        if ((reviewing_ ? scan_crop_.right-scan_crop_.left<scan_size().cx || scan_crop_.bottom-scan_crop_.top<scan_size().cy : paper_==custom_paper) && PtInRect(&s,p) && !(GetKeyState(VK_SHIFT)&0x8000)) return move;
    }
    return PtInRect(&g,p) ? draw : 0;
}
void ScanPanel::drag_to(POINT point)
{
    const RECT g=glass();
    const auto extent=this->extent();
    auto units=[&](POINT pt) -> POINT {
        return {MulDiv(std::clamp(pt.x,g.left,g.right)-g.left,extent.cx,g.right-g.left),
                MulDiv(std::clamp(pt.y,g.top,g.bottom)-g.top,extent.cy,g.bottom-g.top)};
    };
    const POINT a=units(anchor_), b=units(point);
    RECT r=original_;
    const LONG min_size=reviewing_ ? 1 : 16;
    const LONG bw=extent.cx, bh=extent.cy;
    if (drag_==draw) {
        if (b.x==a.x || b.y==a.y) return;
        r={std::min(a.x,b.x),std::min(a.y,b.y),std::max(a.x,b.x),std::max(a.y,b.y)};
        if (r.right-r.left<min_size || r.bottom-r.top<min_size) return;
    } else if (drag_==move) {
        OffsetRect(&r,std::clamp(b.x-a.x,-r.left,bw-r.right),std::clamp(b.y-a.y,-r.top,bh-r.bottom));
    } else {
        if (drag_&west) r.left=std::clamp(original_.left+b.x-a.x,0L,r.right-min_size);
        if (drag_&east) r.right=std::clamp(original_.right+b.x-a.x,r.left+min_size,bw);
        if (drag_&north) r.top=std::clamp(original_.top+b.y-a.y,0L,r.bottom-min_size);
        if (drag_&south) r.bottom=std::clamp(original_.bottom+b.y-a.y,r.top+min_size,bh);
    }
    if (reviewing_) {scan_crop_=r; InvalidateRect(canvas_,nullptr,FALSE); return;}
    paper_=custom_paper; set_area(values_,r); sync_area();
}
void ScanPanel::reset_drag(bool cancel)
{
    if (!drag_ && !panning_) return;
    if (panning_) cancel=false;
    drag_=0; panning_=false;
    if (cancel && reviewing_) {scan_crop_=original_; InvalidateRect(canvas_,nullptr,FALSE);}
    else if (cancel) {paper_=original_paper_; set_area(values_,original_); sync_area();}
    if (GetCapture()==canvas_) ReleaseCapture();
}
void ScanPanel::paint_canvas(HWND canvas,HDC target)
{
    PAINTSTRUCT ps{}; HDC dc=target ? target : BeginPaint(canvas,&ps);
    RECT client{}; GetClientRect(canvas,&client);
    HDC buf=CreateCompatibleDC(dc);
    HBITMAP image=CreateCompatibleBitmap(dc,client.right,client.bottom);
    HGDIOBJ previous=SelectObject(buf,image);
    fill(buf,client,colors_.desk);
    const int pitch=std::max(8,MulDiv(16,scale_,96));
    for (int y=pitch/2;y<client.bottom;y+=pitch)
        for (int x=pitch/2;x<client.right;x+=pitch) SetPixelV(buf,x,y,colors_.grid);
    const RECT port=viewport();
    const RECT g=reviewing_ ? scan_view_.page(port,scan_size()) : glass();
    const int saved=SaveDC(buf);
    IntersectClipRect(buf,port.left-4,port.top-4,port.right+4,port.bottom+4);
    RECT shadow=g; OffsetRect(&shadow,MulDiv(3,scale_,96),MulDiv(5,scale_,96));
    fill(buf,shadow,RGB(23,34,41));
    fill(buf,g,RGB(255,255,255));
    if (reviewing_) {
        draw_page(buf,g,port,reinterpret_cast<const BITMAPINFO*>(&scan_info_),scan_pixels_.data());
    } else if (!display_.empty()) {
        BITMAPINFO info{};
        auto& h=info.bmiHeader; h.biSize=sizeof(h); h.biWidth=reference_.width;
        h.biHeight=-static_cast<LONG>(reference_.height); h.biPlanes=1; h.biBitCount=32; h.biCompression=BI_RGB;
        const RECT bounds=preview_bounds(g,bed(values_),{h.biWidth,-h.biHeight},values_);
        const int clip=SaveDC(buf);
        IntersectClipRect(buf,g.left,g.top,g.right,g.bottom);
        draw_page(buf,bounds,port,&info,display_.data());
        RestoreDC(buf,clip);
    } else {
        SelectObject(buf,font_); SetBkMode(buf,TRANSPARENT); SetTextColor(buf,RGB(82,95,104));
        RECT text=g;
        DrawTextW(buf,L"Scanner glass",-1,&text,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
    }
    if (!hand()) {
        const RECT s=selection(g);
        // Dim just the four bands outside the active frame.
        HDC tint=CreateCompatibleDC(dc); HBITMAP pixel=CreateCompatibleBitmap(dc,1,1);
        auto oldpixel=SelectObject(tint,pixel); SetPixelV(tint,0,0,RGB(22,37,50));
        const RECT bands[]={{g.left,g.top,g.right,s.top},{g.left,s.bottom,g.right,g.bottom},
                            {g.left,s.top,s.left,s.bottom},{s.right,s.top,g.right,s.bottom}};
        for (const auto& b:bands)
            if (b.right>b.left && b.bottom>b.top) AlphaBlend(buf,b.left,b.top,b.right-b.left,b.bottom-b.top,tint,0,0,1,1,{AC_SRC_OVER,0,65,0});
        SelectObject(tint,oldpixel); DeleteObject(pixel); DeleteDC(tint);
        RECT edge=s;
        outline(buf,edge,colors_.accent);
        InflateRect(&edge,-1,-1);
        outline(buf,edge,colors_.selection);
        int grip=std::max(3,MulDiv(4,scale_,96));
        for (LONG x:{s.left,(s.left+s.right)/2,s.right}) for (LONG y:{s.top,(s.top+s.bottom)/2,s.bottom}) {
            if (x==(s.left+s.right)/2 && y==(s.top+s.bottom)/2) continue;
            RECT handle{x-grip,y-grip,x+grip+1,y+grip+1};
            rounded(buf,handle,2,colors_.on_accent,colors_.accent);
        }
    }
    RestoreDC(buf,saved);
    if (!reviewing_) paint_rulers(buf,g,port,bed(values_),colors_,small_font_,scale_);
    BitBlt(dc,0,0,client.right,client.bottom,buf,0,0,SRCCOPY);
    SelectObject(buf,previous); DeleteObject(image); DeleteDC(buf);
    if (!target) EndPaint(canvas,&ps);
}

LRESULT CALLBACK ScanPanel::control_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data)
{
    auto& panel=*reinterpret_cast<ScanPanel*>(data);
    if (msg==WM_MOUSEWHEEL && panel.wheel(wp,lp)) return 0;
    if (msg==WM_ERASEBKGND) return 1;
    if (msg==WM_PAINT || msg==WM_PRINTCLIENT) {
        PAINTSTRUCT paint{};
        HDC dc=msg==WM_PAINT ? BeginPaint(hwnd,&paint) : reinterpret_cast<HDC>(wp);
        const int id=GetDlgCtrlID(hwnd);
        if (id>=slider_id && id<slider_id+4) paint_slider(hwnd,dc,panel.colors_,panel.scale_);
        else paint_combo(hwnd,dc,panel.colors_,panel.scale_);
        if (msg==WM_PAINT) EndPaint(hwnd,&paint);
        return 0;
    }
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(hwnd,control_proc,1);
    const LRESULT result=DefSubclassProc(hwnd,msg,wp,lp);
    if (msg==WM_ENABLE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==CB_SETCURSEL ||
        msg==WM_KEYUP || msg==WM_LBUTTONUP || msg==WM_MOUSEMOVE || msg==TBM_SETPOS)
        InvalidateRect(hwnd,nullptr,FALSE);
    return result;
}
LRESULT CALLBACK ScanPanel::canvas_proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data)
{
    auto& panel=*reinterpret_cast<ScanPanel*>(data);
    POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch (msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: panel.paint_canvas(hwnd,nullptr); return 0;
    case WM_PRINTCLIENT: panel.paint_canvas(hwnd,reinterpret_cast<HDC>(wp)); return 0;
    case WM_CONTEXTMENU:
        if (lp==-1) {p=middle(panel.viewport()); ClientToScreen(hwnd,&p);}
        panel.image_menu_at(p); return 0;
    case WM_SETCURSOR: {
        if (panel.hand() || panel.panning_) {SetCursor(LoadCursor(nullptr,IDC_HAND)); return TRUE;}
        GetCursorPos(&p); ScreenToClient(hwnd,&p);
        int grip=panel.drag_ ? panel.drag_ : panel.hit(p);
        LPCTSTR cursor=IDC_ARROW;
        if (grip==draw) cursor=IDC_CROSS;
        else if (grip==move) cursor=IDC_SIZEALL;
        else if (grip==(west|north) || grip==(east|south)) cursor=IDC_SIZENWSE;
        else if (grip==(west|south) || grip==(east|north)) cursor=IDC_SIZENESW;
        else if (grip&(west|east)) cursor=IDC_SIZEWE;
        else if (grip&(north|south)) cursor=IDC_SIZENS;
        if (panel.zoom_index_ && (panel.panning_ || (GetKeyState(VK_SPACE)&0x8000))) cursor=IDC_HAND;
        SetCursor(LoadCursor(nullptr,cursor)); return TRUE;
    }
    case WM_MOUSEWHEEL: if (panel.wheel(wp,lp)) return 0; break;
    case WM_MBUTTONDOWN: case WM_LBUTTONDOWN:
        if ((panel.busy_ && !panel.reviewing_) || panel.selecting_area()) return 0;
        if (panel.hand() || msg==WM_MBUTTONDOWN || (GetKeyState(VK_SPACE)&0x8000)) {
            if (panel.reviewing_ || panel.zoom_index_) {
                panel.panning_=true; panel.anchor_=p;
                SetFocus(hwnd); SetCapture(hwnd); SetCursor(LoadCursor(nullptr,IDC_HAND));
            }
            return 0;
        }
        if ((panel.drag_=panel.hit(p))!=0) {
            SetFocus(hwnd); panel.anchor_=p; panel.original_=panel.reviewing_ ? panel.scan_crop_ : area(panel.values_);
            panel.original_paper_=panel.paper_; SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (panel.panning_) {
            auto& view=panel.reviewing_ ? panel.scan_view_ : panel.view_;
            view.pan(panel.viewport(),panel.reviewing_ ? panel.scan_size() : bed(panel.values_),p.x-panel.anchor_.x,p.y-panel.anchor_.y);
            panel.anchor_=p; InvalidateRect(hwnd,nullptr,FALSE);
        } else if (panel.drag_) panel.drag_to(p);
        return 0;
    case WM_MBUTTONUP: if (panel.panning_) panel.reset_drag(false); return 0;
    case WM_LBUTTONUP: if (panel.drag_) panel.drag_to(p); panel.reset_drag(false); return 0;
    case WM_CANCELMODE: case WM_CAPTURECHANGED: panel.reset_drag(true); return 0;
    case WM_KEYDOWN:
        if (wp==VK_HOME) {panel.image_action(top_left); return 0;}
        if (wp==VK_ESCAPE) {panel.reset_drag(true); return 0;} break;
    case WM_NCDESTROY: RemoveWindowSubclass(hwnd,canvas_proc,1); break;
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
}
}

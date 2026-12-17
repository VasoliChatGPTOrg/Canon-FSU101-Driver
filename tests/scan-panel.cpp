// Native source UI regression. The installed worker uses the optical fixture.
#include "../src/windows/page-view.h"
#include "../src/windows/crop-export.h"
#include "../src/windows/preview-geometry.h"
#include "../src/windows/packed-dib.h"
#include <commctrl.h>
#include <twain.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#define CHECK(test) do { if (!(test)) { std::fprintf(stderr,"Panel check on line %d: %s\n",__LINE__,#test); std::exit(1); } } while (false)
namespace {
TW_UINT16 event;
TW_UINT16 TW_CALLINGSTYLE notify(pTW_IDENTITY,pTW_IDENTITY,TW_UINT32,TW_UINT16,TW_UINT16 message,TW_MEMREF)
{
    event=message;
    return TWRC_SUCCESS;
}
template<class Done>
void wait_until(Done done) {
    const auto deadline=GetTickCount64()+20000;
    while (!done() && GetTickCount64()<deadline) {
        MSG m{};
        while (PeekMessageW(&m,nullptr,0,0,PM_REMOVE)) {TranslateMessage(&m); DispatchMessageW(&m);}
        Sleep(5);
    }
    CHECK(done());
}
bool text_is(HWND window,int id,const wchar_t* expected) {
    wchar_t text[160];
    GetDlgItemTextW(window,id,text,160);
    return !std::wcscmp(text,expected);
}
void select(HWND window,int id,int item) {
    SendDlgItemMessageW(window,id,CB_SETCURSEL,item,0);
    SendMessageW(window,WM_COMMAND,MAKEWPARAM(id,CBN_SELCHANGE),reinterpret_cast<LPARAM>(GetDlgItem(window,id)));
}
COLORREF canvas_pixel(HWND canvas,int x,int y) {
    RECT r{}; GetClientRect(canvas,&r);
    HDC window=GetDC(canvas),dc=CreateCompatibleDC(window);
    auto bmp=CreateCompatibleBitmap(window,r.right,r.bottom); auto old=SelectObject(dc,bmp);
    SendMessageW(canvas,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
    const auto pixel=GetPixel(dc,x,y);
    SelectObject(dc,old); DeleteObject(bmp); DeleteDC(dc); ReleaseDC(canvas,window);
    return pixel;
}
void check_copy(HWND win,int command,int width,int height,int depth) {
    SendMessageW(win,WM_COMMAND,command,0);
    CHECK(OpenClipboard(win));
    auto data=GetClipboardData(CF_DIB);
    auto h=static_cast<const BITMAPINFOHEADER*>(GlobalLock(data));
    if (h) std::fprintf(stderr,"Export %d got %ld x %ld x %u, expected %d x %d x %d\n",command,h->biWidth,h->biHeight,h->biBitCount,width,height,depth);
    CHECK(h && h->biWidth==width && h->biHeight==height && h->biBitCount==depth);
    GlobalUnlock(data);
    CHECK(CloseClipboard());
}
void check_bitmap() {
    const BYTE pixels[]={0x55,0,0,0,0xaa,0,0,0};
    fsu101::CropExport image(pixels,8,1,11811,{1,0,7,2});
    wchar_t dir[MAX_PATH],path[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH,dir) && GetTempFileNameW(dir,L"FSU",0,path));
    CHECK(image.save(path));
    HANDLE file=CreateFileW(path,GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
    BYTE bytes[70]{}; DWORD done=0;
    CHECK(ReadFile(file,bytes,sizeof bytes,&done,nullptr) && done==sizeof bytes);
    CHECK(bytes[0]=='B' && bytes[1]=='M' && bytes[10]==62 && bytes[62]==0x54 && bytes[66]==0xa8);
    CloseHandle(file); DeleteFileW(path);
}
void check_preview_bounds() {
    using fsu101::preview_bounds;
    const SIZE bed{10223,16800}, pixels{1277,2100};
    auto request=fsu_request(300);
    const RECT glass{0,0,10223,16800};
    const RECT rgb{0,0,10216,16800}, gray{-11,5,10205,16792};
    for (unsigned dpi:{150u,200u,300u,400u,600u,1200u}) {
        request.dpi=dpi;
        for (unsigned mode:{FSU_GRAY,FSU_BINARY,FSU_ADAPTIVE,FSU_DIFFUSION,FSU_RGB}) {
            request.mode=mode;
            auto bounds=preview_bounds(glass,bed,pixels,request);
            CHECK(EqualRect(&bounds,(dpi<=300 && mode!=FSU_RGB) ? &gray : &rgb));
        }
    }
    request=fsu_request(300);
    request.flags=1u<<FSU101_INK_SHIFT;
    auto ink=preview_bounds(glass,bed,pixels,request);
    CHECK(EqualRect(&ink,&rgb));
    request.flags=FSU101_AMBIENT;
    const auto a4=preview_bounds({0,0,9921,14031},{9921,14031},{1240,1753},request);
    CHECK(a4.left==-11 && a4.right==9909 && a4.top==5 && a4.bottom==14018);

    // A zoomed and panned glass must keep the same registration. Positions
    // are measured from the left/top of the image in the two-axis test.
    request.flags=0;
    const RECT zoom{-1100,-2100,1456,2100};
    const auto target=preview_bounds(zoom,bed,pixels,request);
    auto within_pixel=[](double a,double b){return std::abs(a-b)<1.;};
    for (auto [x,expected]:{std::pair{104.04,101.72},{1287.80,1285.02},{2468.95,2466.49}})
        CHECK(within_pixel(target.left+x*(target.right-target.left)/2554,zoom.left+expected));
    for (auto [y,expected]:{std::pair{580.76,581.88},{2352.50,2352.16},{4124.30,4122.58}})
        CHECK(within_pixel(target.top+y*(target.bottom-target.top)/4200,zoom.top+expected));
}
void check_clipped_bitmap(HWND win) {
    HDC screen=GetDC(win), dc=CreateCompatibleDC(screen);
    HBITMAP bmp=CreateCompatibleBitmap(screen,4,4);
    const auto old=SelectObject(dc,bmp);
    for (LONG height:{8,-8}) {
        BITMAPINFO info{};
        auto& h=info.bmiHeader; h.biSize=sizeof(h); h.biWidth=8; h.biHeight=height; h.biPlanes=1; h.biBitCount=32;
        DWORD pixels[64];
        for (int y=0;y<8;++y) for (int x=0;x<8;++x)
            pixels[8*(height<0 ? y : 7-y)+x]=DWORD(x*25)<<16 | DWORD(y*25)<<8;
        fsu101::draw_page(dc,{-2,-4,6,4},{0,0,4,4},&info,pixels);
        for (int y=0;y<4;++y) for (int x=0;x<4;++x)
            CHECK(GetPixel(dc,x,y)==RGB((x+2)*25,(y+4)*25,0));
    }
    SelectObject(dc,old); DeleteObject(bmp); DeleteDC(dc); ReleaseDC(win,screen);
}
void check_display_rows() {
    using namespace fsu101;
    for (unsigned mode:{FSU_RGB,FSU_GRAY,FSU_BINARY,FSU_DIFFUSION,FSU_ADAPTIVE}) {
        Frame frame{13,3,600,mode,{}};
        PackedDib layout(frame);
        frame.pixels.resize(size_t(layout.row_bytes)*frame.height);
        for (size_t i=0;i<frame.pixels.size();++i) frame.pixels[i]=uint8_t(i*33+13);
        std::vector<uint8_t> transferred(layout.size),display;
        layout.write(frame,transferred.data());
        DisplayDibInfo info{};
        layout.take_for_display(std::move(frame),info,display);
        CHECK(info.header.biWidth==13 && info.header.biHeight==-3 && info.header.biBitCount==layout.bits);
        CHECK(display.size()==layout.stride*3);
        CHECK(!std::memcmp(info.palette,transferred.data()+sizeof(BITMAPINFOHEADER),layout.palette_size*sizeof(RGBQUAD)));
        for (unsigned y=0;y<3;++y)
            CHECK(!std::memcmp(display.data()+y*layout.stride,transferred.data()+layout.offset+(2-y)*layout.stride,layout.stride));
    }
}
void slide(HWND window,int i,int value) {
    HWND track=GetDlgItem(window,140+i);
    SendMessageW(track,TBM_SETPOS,TRUE,value);
    SendMessageW(window,WM_HSCROLL,MAKEWPARAM(TB_THUMBTRACK,value),reinterpret_cast<LPARAM>(track));
}
void drag(HWND canvas,int x0,int y0,int x1,int y1) {
    SendMessageW(canvas,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x0,y0));
    SendMessageW(canvas,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x1,y1));
    SendMessageW(canvas,WM_LBUTTONUP,0,MAKELPARAM(x1,y1));
}
}
int main(int argc,char** argv) {
    CHECK(argc==2);
    HMODULE module=LoadLibraryA(argv[1]); CHECK(module);
    DSENTRYPROC entry{}; auto address=GetProcAddress(module,"DS_Entry"); std::memcpy(&entry,&address,sizeof(entry)); CHECK(entry);
    TW_IDENTITY app{},ds{}; app.Id=1;
    auto call=[&](TW_UINT32 group,TW_UINT16 dat,TW_UINT16 msg,TW_MEMREF arg){return entry(&app,group,dat,msg,arg);};
    TW_ENTRYPOINT manager{}; manager.Size=sizeof(manager); manager.DSM_Entry=notify;
    CHECK(call(DG_CONTROL,DAT_ENTRYPOINT,MSG_SET,&manager)==TWRC_SUCCESS);
    CHECK(call(DG_CONTROL,DAT_IDENTITY,MSG_GET,&ds)==TWRC_SUCCESS);
    CHECK(call(DG_CONTROL,DAT_IDENTITY,MSG_OPENDS,&ds)==TWRC_SUCCESS);
    TW_USERINTERFACE ui{TRUE,FALSE,nullptr};
    CHECK(call(DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS);
    auto win=FindWindowW(L"FSU101.Source.1",L"Canon FSU101"); CHECK(win);
    KillTimer(win,107); // This test controls acquisition. The separate START test exercises polling.
    HWND canvas=GetDlgItem(win,120); CHECK(canvas);
    check_bitmap();
    check_preview_bounds();
    check_clipped_bitmap(win);
    check_display_rows();
    CHECK(!IsWindowEnabled(GetDlgItem(win,143)));
    CHECK(SendDlgItemMessageW(win,141,TBM_GETRANGEMIN,0,0)==-100);
    CHECK(SendDlgItemMessageW(win,142,TBM_GETRANGEMAX,0,0)==300);
    HWND preset=GetDlgItem(win,121);
    SendMessageW(preset,CB_SHOWDROPDOWN,TRUE,0);
    CHECK(SendMessageW(preset,CB_GETDROPPEDSTATE,0,0));
    SendMessageW(preset,CB_SHOWDROPDOWN,FALSE,0);
    HWND brightness=GetDlgItem(win,140);
    SetFocus(brightness);
    SendMessageW(brightness,WM_KEYDOWN,VK_RIGHT,0);
    SendMessageW(brightness,WM_KEYUP,VK_RIGHT,0);
    CHECK(text_is(win,109,L"1"));
    select(win,121,3); CHECK(IsWindowEnabled(GetDlgItem(win,143))); CHECK(text_is(win,111,L"134"));
    select(win,121,0); CHECK(text_is(win,108,L"1.10"));
    RECT r{}; GetClientRect(canvas,&r); const int x=r.right/2,y=r.bottom/2;
    // Reproduce a fixed on-screen drag before and after magnification.
    auto mm=[&](int id){wchar_t t[32]; GetDlgItemTextW(win,id,t,32); return std::wcstod(t,nullptr);};
    select(win,104,8);
    CHECK(text_is(win,114,L"215.9") && text_is(win,115,L"355.6"));
    select(win,104,9);
    CHECK(text_is(win,114,L"216.4") && text_is(win,115,L"355.6"));
    drag(canvas,x-30,y-30,x+30,y+30);
    const double baseline=mm(114);
    select(win,104,9);
    POINT cursor{x,y+15}; ClientToScreen(canvas,&cursor);
    for (int i=0;i<4;++i)
        SendMessageW(win,WM_MOUSEWHEEL,MAKEWPARAM(0,60),MAKELPARAM(cursor.x,cursor.y));
    CHECK(text_is(win,183,L"200%"));
    drag(canvas,x-30,y-30,x+30,y+30);
    CHECK(std::abs(2*mm(114)-baseline)<.5);
    const double before_pan=mm(113);
    SendMessageW(canvas,WM_MBUTTONDOWN,MK_MBUTTON,MAKELPARAM(x,y));
    SendMessageW(canvas,WM_MOUSEMOVE,MK_MBUTTON,MAKELPARAM(x,y+40));
    SendMessageW(canvas,WM_MBUTTONUP,0,MAKELPARAM(x,y+40));
    CHECK(mm(113)==before_pan);
    select(win,104,9);
    drag(canvas,x-30,y+10,x+30,y+70);
    CHECK(std::abs(mm(113)-before_pan)<.3);
    SendDlgItemMessageW(win,182,BM_CLICK,0,0);
    CHECK(text_is(win,183,L"100%") && !IsWindowEnabled(GetDlgItem(win,180)));
    select(win,104,9);
    drag(canvas,x-42,y-49,x+42,y+49);
    CHECK(SendDlgItemMessageW(win,104,CB_GETCURSEL,0,0)==10);
    wchar_t before[32],after[32]; GetDlgItemTextW(win,112,before,32);
    drag(canvas,x,y,x+10,y+10); GetDlgItemTextW(win,112,after,32); CHECK(std::wcstod(after,nullptr)>std::wcstod(before,nullptr));
    GetDlgItemTextW(win,114,before,32);
    drag(canvas,x+52,y+59,x+77,y+83); GetDlgItemTextW(win,114,after,32); CHECK(std::wcstod(after,nullptr)>std::wcstod(before,nullptr));
    SendDlgItemMessageW(win,105,BM_CLICK,0,0);
    wait_until([&]{return text_is(win,116,L"Preview ready. Adjust the scan area or press Scan.");});
    CHECK(!event && text_is(win,114,after));
    SendDlgItemMessageW(win,181,BM_CLICK,0,0);
    CHECK(text_is(win,183,L"150%") && text_is(win,114,after));
    CHECK(!IsWindowVisible(GetDlgItem(win,184)));
    check_copy(win,191,1277,2100,24);
    SendDlgItemMessageW(win,188,BM_CLICK,0,0);
    CHECK(text_is(win,188,L"Crop"));
    drag(canvas,x,y,x,y+50);
    CHECK(text_is(win,114,after));
    SendDlgItemMessageW(win,188,BM_CLICK,0,0);
    SendDlgItemMessageW(win,182,BM_CLICK,0,0);
    SendDlgItemMessageW(win,181,BM_CLICK,0,0);
    slide(win,0,-100);
    wait_until([&]{return canvas_pixel(canvas,x,y)==RGB(0,0,0);});
    slide(win,0,100);
    wait_until([&]{return canvas_pixel(canvas,x,y)==RGB(255,255,255);});
    CHECK(SendDlgItemMessageW(win,121,CB_GETCURSEL,0,0)==5);
    select(win,121,0);
    const COLORREF original=canvas_pixel(canvas,x,y);
    CHECK(GetRValue(original)>0 && GetRValue(original)<255);
    slide(win,2,50);
    wait_until([&]{return GetRValue(canvas_pixel(canvas,x,y))<GetRValue(original);});
    slide(win,2,110);
    wait_until([&]{return canvas_pixel(canvas,x,y)==original;});
    slide(win,1,-100);
    wait_until([&]{return canvas_pixel(canvas,x,y)==RGB(128,128,128);});
    select(win,103,2);
    slide(win,3,0);
    wait_until([&]{return canvas_pixel(canvas,x,y)==RGB(255,255,255);});
    slide(win,3,255);
    wait_until([&]{return canvas_pixel(canvas,x,y)==RGB(0,0,0);});
    select(win,121,0);
    CHECK(canvas_pixel(canvas,x,y)==original);
    CHECK(!event);
    CHECK(text_is(win,114,after));
    SetDlgItemTextW(win,112,L"190.0"); SetDlgItemTextW(win,113,L"12.0");
    SetDlgItemTextW(win,114,L"25.4"); SetDlgItemTextW(win,115,L"50.8");
    SendDlgItemMessageW(win,100,BM_CLICK,0,0);
    wait_until([]{return event==MSG_XFERREADY;});
    TW_IMAGEINFO info{}; CHECK(call(DG_IMAGE,DAT_IMAGEINFO,MSG_GET,&info)==TWRC_SUCCESS);
    CHECK(info.ImageWidth==300 && info.ImageLength==600 && info.BitsPerPixel==8);
    TW_HANDLE page{}; CHECK(call(DG_IMAGE,DAT_IMAGENATIVEXFER,MSG_GET,&page)==TWRC_XFERDONE);
    const auto* dib=static_cast<const BITMAPINFO*>(GlobalLock(page)); CHECK(dib && dib->bmiHeader.biBitCount==8);
    const auto* rows=reinterpret_cast<const BYTE*>(dib->bmiColors+256);
    const unsigned shade_left=rows[299*300+20], shade_right=rows[299*300+280];
    CHECK(shade_left>shade_right);
    GlobalUnlock(page); GlobalFree(page);
    TW_PENDINGXFERS pending{}; CHECK(call(DG_CONTROL,DAT_PENDINGXFERS,MSG_ENDXFER,&pending)==TWRC_SUCCESS);
    CHECK(text_is(win,122,L"Scanned page") && text_is(win,184,L"Scan area"));
    CHECK(text_is(win,129,L"300 × 600 px  ·  300 dpi"));
    SendDlgItemMessageW(win,186,BM_CLICK,0,0);
    CHECK(text_is(win,183,L"100%"));
    CHECK(GetRValue(canvas_pixel(canvas,x-130,y))==shade_left);
    CHECK(GetRValue(canvas_pixel(canvas,x+130,y))==shade_right);
    slide(win,0,-100);
    CHECK(GetRValue(canvas_pixel(canvas,x-130,y))==shade_left);
    drag(canvas,x,y,x,y+25);
    check_copy(win,189,300,600,8);
    SendDlgItemMessageW(win,188,BM_CLICK,0,0);
    drag(canvas,x-50,y-45,x+50,y+45);
    check_copy(win,189,100,90,8);
    check_copy(win,191,300,600,8);
    CHECK(text_is(win,112,L"190.0") && text_is(win,114,L"25.4"));
    SendDlgItemMessageW(win,184,BM_CLICK,0,0);
    CHECK(text_is(win,122,L"Scan area") && text_is(win,184,L"Last scan") && text_is(win,183,L"150%"));
    CHECK(!IsWindowVisible(GetDlgItem(win,186)));
    SendDlgItemMessageW(win,184,BM_CLICK,0,0);
    CHECK(text_is(win,122,L"Scanned page") && text_is(win,183,L"100%"));
    SendDlgItemMessageW(win,182,BM_CLICK,0,0);
    CHECK(!IsWindowEnabled(GetDlgItem(win,182)));
    CHECK(!FindWindowW(L"FSU101.ScannedPage.1",nullptr));
    // A new overview restores the live crop, even after inspecting a finished page.
    event=0;
    SendDlgItemMessageW(win,105,BM_CLICK,0,0);
    wait_until([&]{return text_is(win,116,L"Preview ready. Adjust the scan area or press Scan.");});
    CHECK(!event && text_is(win,122,L"Scan area") && text_is(win,114,L"25.4"));
    CHECK(text_is(win,184,L"Last scan") && text_is(win,183,L"100%"));
    // Inverse mono registration maps y=567..2967 to preview rows 70..371.
    check_copy(win,189,150,301,24);
    CHECK(call(DG_CONTROL,DAT_USERINTERFACE,MSG_DISABLEDS,&ui)==TWRC_SUCCESS);
    CHECK(call(DG_CONTROL,DAT_IDENTITY,MSG_CLOSEDS,&ds)==TWRC_SUCCESS);
    FreeLibrary(module);
    std::puts("The accepted page replaced the glass preview. Actual pixels, zoom, crop and return to glass passed.");
    std::puts("Mouse selection, move, resize, full-bed preview, local tone simulation, presets and cropped TWAIN transfer passed.");
}

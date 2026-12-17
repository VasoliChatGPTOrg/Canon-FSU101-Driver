// Interactive hardware diagnostic. Drive the installed native TWAIN dialog.
#include <windows.h>
#include "../src/windows/scan-options.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <stdexcept>
#include <string>

namespace {
TW_UINT16 notification;
TW_UINT16 TW_CALLINGSTYLE receive(pTW_IDENTITY,pTW_IDENTITY,TW_UINT32,TW_UINT16,TW_UINT16 message,TW_MEMREF)
{
    notification=message;
    return TWRC_SUCCESS;
}
void require(bool okay,const char* explanation)
{
    if (!okay) throw std::runtime_error(explanation);
}
void pump()
{
    MSG message{};
    while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    require(notification!=MSG_CLOSEDSREQ && notification!=MSG_CLOSEDSOK,"The scan dialog was closed.");
}
template<class Ready>
void wait_for(Ready ready,unsigned milliseconds,const char* failure)
{
    const auto deadline=GetTickCount64()+milliseconds;
    do {
        pump();
        if (ready()) return;
        Sleep(10);
    } while (GetTickCount64()<deadline);
    throw std::runtime_error(failure);
}

struct TwainSession {
    HMODULE module=nullptr;
    DSENTRYPROC entry{};
    TW_IDENTITY app{}, source{};
    TW_USERINTERFACE ui{TRUE,FALSE,nullptr};
    bool opened=false,enabled=false;
    TW_UINT16 call(TW_UINT32 group,TW_UINT16 data,TW_UINT16 message,TW_MEMREF arg) {
        return entry(&app,group,data,message,arg);
    }
    void open(const wchar_t* path) {
        module=LoadLibraryW(path);
        require(module!=nullptr,"Could not load the installed x64 FSU101 TWAIN source.");
        const auto address=GetProcAddress(module,"DS_Entry");
        std::memcpy(&entry,&address,sizeof entry);
        require(entry!=nullptr,"The installed source has no TWAIN entry point.");
        app.Id=1;
        TW_ENTRYPOINT manager{};
        manager.Size=sizeof manager;
        manager.DSM_Entry=receive;
        require(call(DG_CONTROL,DAT_ENTRYPOINT,MSG_SET,&manager)==TWRC_SUCCESS,"Could not set up the TWAIN callback.");
        require(call(DG_CONTROL,DAT_IDENTITY,MSG_GET,&source)==TWRC_SUCCESS,"Could not identify the TWAIN source.");
        require(call(DG_CONTROL,DAT_IDENTITY,MSG_OPENDS,&source)==TWRC_SUCCESS,"Could not open the TWAIN source.");
        opened=true;
        require(call(DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS,"Could not open the scanner dialog.");
        enabled=true;
    }
    ~TwainSession() {
        if (enabled) {
            TW_PENDINGXFERS pending{};
            call(DG_CONTROL,DAT_PENDINGXFERS,MSG_RESET,&pending);
            call(DG_CONTROL,DAT_USERINTERFACE,MSG_DISABLEDS,&ui);
        }
        if (opened) call(DG_CONTROL,DAT_IDENTITY,MSG_CLOSEDS,&source);
        if (module) FreeLibrary(module);
    }
};

struct NativePage {
    HGLOBAL handle=nullptr;
    const BITMAPINFOHEADER* bitmap=nullptr;
    ~NativePage() {
        if (bitmap) GlobalUnlock(handle);
        if (handle) GlobalFree(handle);
    }
    void save(const wchar_t* path) const {
        const auto& h=*bitmap;
        require(h.biSize==sizeof h && h.biWidth>0 && h.biHeight>0 && h.biCompression==BI_RGB,
                "Unexpected native bitmap layout.");
        const size_t offset=sizeof h+size_t(h.biClrUsed)*sizeof(RGBQUAD);
        const size_t size=offset+h.biSizeImage;
        require(size<=GlobalSize(handle) && size<=UINT32_MAX-sizeof(BITMAPFILEHEADER),"Incomplete native bitmap.");
        BITMAPFILEHEADER header{};
        header.bfType=0x4d42;
        header.bfOffBits=sizeof header+static_cast<DWORD>(offset);
        header.bfSize=sizeof header+static_cast<DWORD>(size);
        FILE* file=_wfopen(path,L"wb");
        require(file!=nullptr,"Could not create the bitmap file.");
        const bool written=std::fwrite(&header,sizeof header,1,file)==1 && std::fwrite(bitmap,size,1,file)==1;
        const bool closed=std::fclose(file)==0;
        require(written && closed,"Could not write the bitmap file.");
        std::printf("Saved %ld x %ld pixels\n",h.biWidth,h.biHeight);
    }
};

void accepted_page(TwainSession& session,const std::wstring& path)
{
    NativePage page;
    require(session.call(DG_IMAGE,DAT_IMAGENATIVEXFER,MSG_GET,&page.handle)==TWRC_XFERDONE,"Native TWAIN transfer failed.");
    page.bitmap=static_cast<const BITMAPINFOHEADER*>(GlobalLock(page.handle));
    require(page.bitmap!=nullptr && GlobalSize(page.handle)>=sizeof(BITMAPINFOHEADER),"Could not lock the native page.");
    page.save(path.c_str());
    TW_PENDINGXFERS pending{};
    require(session.call(DG_CONTROL,DAT_PENDINGXFERS,MSG_ENDXFER,&pending)==TWRC_SUCCESS &&
            pending.Count==0,"Could not finish the TWAIN transfer.");
    notification=0;
}

bool text_is(HWND window,int id,const wchar_t* value)
{
    wchar_t text[128]{};
    GetDlgItemTextW(window,id,text,128);
    return std::wcscmp(text,value)==0;
}
void select_option(HWND window,int id,int choice)
{
    HWND control=GetDlgItem(window,id);
    require(SendMessageW(control,CB_SETCURSEL,choice,0)!=CB_ERR,"The requested scan setting is unavailable.");
    SendMessageW(window,WM_COMMAND,MAKEWPARAM(id,CBN_SELCHANGE),reinterpret_cast<LPARAM>(control));
}
}

int wmain(int argc,wchar_t** argv)
try {
    using namespace fsu101;
    require(argc==9,"Expected source path, output directory, left, top, width, height, DPI and mode.");
    const std::wstring output=std::wstring(argv[2])+L"\\";
    const auto dpi=static_cast<unsigned>(std::wcstoul(argv[7],nullptr,10));
    const auto resolution=std::find(resolutions.begin(),resolutions.end(),dpi);
    require(resolution!=resolutions.end(),"The requested DPI is unavailable.");
    TwainSession session;
    session.open(argv[1]);
    const auto window=FindWindowW(L"FSU101.Source.1",L"Canon FSU101");
    require(window && GetWindowThreadProcessId(window,nullptr)==GetCurrentThreadId(),"Could not find the native scanner dialog.");
    KillTimer(window,button_control);
    select_option(window,resolution_control,static_cast<int>(resolution-resolutions.begin()));
    select_option(window,mode_control,std::wcscmp(argv[8],L"Color")==0 ? FSU_RGB : FSU_GRAY);
    for (int i=0;i<4;++i) SetDlgItemTextW(window,crop_left+i,argv[3+i]);

    std::puts("Taking the full-glass preview and the on-screen Scan pass automatically.");
    std::fflush(stdout);
    SendDlgItemMessageW(window,preview_button,BM_CLICK,0,0);
    wait_for([&] {return text_is(window,116,L"Preview ready. Adjust the scan area or press Scan.");},120000,"Preview did not complete.");
    SendDlgItemMessageW(window,scan_button,BM_CLICK,0,0);
    wait_for([] {return notification==MSG_XFERREADY;},120000,"The on-screen Scan pass did not complete.");
    accepted_page(session,output+L"01-click.bmp");

    constexpr int status_control=116;
    constexpr int switch_view=184;
    // Restore the same glass preview. Provide no on-screen scan trigger in
    // this phase, so the page must originate in the physical button poll.
    SendDlgItemMessageW(window,switch_view,BM_CLICK,0,0);
    EnableWindow(GetDlgItem(window,scan_button),FALSE);
    EnableWindow(GetDlgItem(window,preview_button),FALSE);
    SetDlgItemTextW(window,status_control,L"Press and release the physical START button now.");
    std::puts("Press and release the physical START button on the scanner now.");
    std::fflush(stdout);
    require(SetTimer(window,button_control,40,nullptr)!=0,"Could not start the physical button poll.");
    wait_for([] {return notification==MSG_XFERREADY;},180000,"The physical START pass did not complete.");
    KillTimer(window,button_control);
    accepted_page(session,output+L"02-start.bmp");

    SendDlgItemMessageW(window,switch_view,BM_CLICK,0,0);
    SendDlgItemMessageW(window,scan_button,BM_CLICK,0,0);
    wait_for([] {return notification==MSG_XFERREADY;},120000,"The repeated on-screen Scan pass did not complete.");
    accepted_page(session,output+L"03-click-warm.bmp");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"%s\n",error.what());
    return 1;
}

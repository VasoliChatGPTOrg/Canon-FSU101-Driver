#include <windows.h>
#include <twain.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef FSU_NATIVE_TWAIN
#include "../src/windows/document-options.h"
#include "../src/windows/barcodes.h"
#include "../src/windows/page-output.h"
#endif

#define VERIFY(condition) \
    do { \
        if (!(condition)) { \
            std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
            std::exit(EXIT_FAILURE); \
        } \
    } while (false)

namespace {

TW_IDENTITY app{};
TW_UINT16 event_received;

TW_UINT16 TW_CALLINGSTYLE notify(pTW_IDENTITY, pTW_IDENTITY destination, TW_UINT32 group,
                                TW_UINT16 data, TW_UINT16 message, TW_MEMREF)
{
    VERIFY(destination && destination->Id == app.Id);
    VERIFY(group == DG_CONTROL && data == DAT_NULL);
    event_received = message;
    return TWRC_SUCCESS;
}

void await_event(TW_UINT16 event)
{
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (!event_received && GetTickCount64() < deadline) {
        MSG message{};
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&message);
        else
            Sleep(5);
    }
    VERIFY(event_received == event);
    event_received = 0;
}

void select_one(DSENTRYPROC source, TW_UINT16 cap, TW_UINT16 type, TW_UINT32 item)
{
    HGLOBAL global = GlobalAlloc(GMEM_MOVEABLE, sizeof(TW_ONEVALUE));
    VERIFY(global != nullptr);
    auto* setting = static_cast<TW_ONEVALUE*>(GlobalLock(global));
    VERIFY(setting != nullptr);
    *setting = {type, item};
    GlobalUnlock(global);
    TW_CAPABILITY capability{cap, TWON_ONEVALUE, global};
    VERIFY(source(&app, DG_CONTROL, DAT_CAPABILITY, MSG_SET, &capability) == TWRC_SUCCESS);
    GlobalFree(global);
}

TW_IMAGEINFO enable_and_read_info(DSENTRYPROC source)
{
    TW_USERINTERFACE ui{};
    VERIFY(source(&app, DG_CONTROL, DAT_USERINTERFACE, MSG_ENABLEDS, &ui) == TWRC_SUCCESS);
    await_event(MSG_XFERREADY);
    TW_IMAGEINFO info{};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGEINFO, MSG_GET, &info) == TWRC_SUCCESS);
    VERIFY(info.ImageWidth == 2550 && info.ImageLength == 3300);
    VERIFY(info.XResolution.Whole == 300 && info.YResolution.Whole == 300);
    VERIFY(info.BitsPerPixel == 8 && info.SamplesPerPixel == 1 && info.PixelType == TWPT_GRAY);
    return info;
}

void end_and_disable(DSENTRYPROC source)
{
    TW_PENDINGXFERS pending{};
    VERIFY(source(&app, DG_CONTROL, DAT_PENDINGXFERS, MSG_ENDXFER, &pending) == TWRC_SUCCESS);
    VERIFY(pending.Count == 0);
    TW_USERINTERFACE ui{};
    VERIFY(source(&app, DG_CONTROL, DAT_USERINTERFACE, MSG_DISABLEDS, &ui) == TWRC_SUCCESS);
}

void verify_native(DSENTRYPROC source)
{
    enable_and_read_info(source);
    TW_HANDLE bitmap{};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGENATIVEXFER, MSG_GET, &bitmap) == TWRC_XFERDONE);
    const auto* bytes = static_cast<const unsigned char*>(GlobalLock(bitmap));
    VERIFY(bytes != nullptr);
    const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(bytes);
    VERIFY(header->biWidth == 2550 && header->biHeight == 3300 && header->biBitCount == 8);

    const auto* palette = reinterpret_cast<const RGBQUAD*>(bytes + sizeof(BITMAPINFOHEADER));
    VERIFY(palette[127].rgbBlue == 127 && palette[127].rgbGreen == 127 && palette[127].rgbRed == 127);
    const auto* pixels = bytes + sizeof(BITMAPINFOHEADER) + 256 * sizeof(RGBQUAD);
    VERIFY(pixels[0] == 3299 % 251 && pixels[2550] == 0 && pixels[2551] == 0);
    VERIFY(pixels[3299 * 2552] == 0 && pixels[3299 * 2552 + 1] == 1);
    GlobalUnlock(bitmap);
    GlobalFree(bitmap);
    end_and_disable(source);
}

void verify_memory(DSENTRYPROC source)
{
    select_one(source, ICAP_XFERMECH, TWTY_UINT16, TWSX_MEMORY);
    enable_and_read_info(source);
    std::vector<unsigned char> buffer(2550 * 32);
    TW_IMAGEMEMXFER image{};
    image.Memory = {TWMF_APPOWNS | TWMF_POINTER, static_cast<TW_UINT32>(buffer.size()), buffer.data()};
    unsigned total_rows = 0;
    TW_UINT16 result;
    do {
        result = source(&app, DG_IMAGE, DAT_IMAGEMEMXFER, MSG_GET, &image);
        VERIFY(result == TWRC_SUCCESS || result == TWRC_XFERDONE);
        VERIFY(image.YOffset == total_rows && image.XOffset == 0 && image.BytesPerRow == 2550);
        VERIFY(image.Rows > 0 && image.BytesWritten == image.Rows * 2550);
        VERIFY(buffer[0] == total_rows % 251);
        total_rows += image.Rows;
    } while (result != TWRC_XFERDONE);
    VERIFY(total_rows == 3300);
    end_and_disable(source);
}

void verify_expanded(DSENTRYPROC source)
{
    select_one(source, ICAP_XRESOLUTION, TWTY_FIX32, 200);
    select_one(source, ICAP_XFERMECH, TWTY_UINT16, TWSX_NATIVE);
    select_one(source, ICAP_PIXELTYPE, TWTY_UINT16, TWPT_RGB);
    TW_CAPABILITY range{ICAP_BRIGHTNESS, 0, nullptr};
    VERIFY(source(&app, DG_CONTROL, DAT_CAPABILITY, MSG_GET, &range) == TWRC_SUCCESS);
    VERIFY(range.ConType == TWON_RANGE);
    auto* limits = static_cast<TW_RANGE*>(GlobalLock(range.hContainer));
    VERIFY(limits && static_cast<TW_INT16>(limits->MinValue) == -1000 && limits->MaxValue == 1000);
    GlobalUnlock(range.hContainer);
    GlobalFree(range.hContainer);

    TW_IMAGELAYOUT layout{{{1, 0}, {2, 0}, {3, 0}, {4, 0}}, 0, 0, 0};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGELAYOUT, MSG_SET, &layout) == TWRC_SUCCESS);

    TW_USERINTERFACE ui{};
    VERIFY(source(&app, DG_CONTROL, DAT_USERINTERFACE, MSG_ENABLEDS, &ui) == TWRC_SUCCESS);
    await_event(MSG_XFERREADY);
    TW_IMAGEINFO info{};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGEINFO, MSG_GET, &info) == TWRC_SUCCESS);
    VERIFY(info.ImageWidth == 400 && info.ImageLength == 400);
    VERIFY(info.SamplesPerPixel == 3 && info.BitsPerPixel == 24 && info.PixelType == TWPT_RGB);

    TW_HANDLE bitmap{};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGENATIVEXFER, MSG_GET, &bitmap) == TWRC_XFERDONE);
    const auto* bytes = static_cast<const unsigned char*>(GlobalLock(bitmap));
    VERIFY(bytes != nullptr);
    const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(bytes);
    VERIFY(header->biBitCount == 24 && header->biClrUsed == 0);
    const auto* pixel = bytes + sizeof(BITMAPINFOHEADER);
    VERIFY(pixel[0] == 30 && pixel[1] == 20 && pixel[2] == 10);
    GlobalUnlock(bitmap);
    GlobalFree(bitmap);
    end_and_disable(source);

    select_one(source, ICAP_XFERMECH, TWTY_UINT16, TWSX_MEMORY);
    select_one(source, ICAP_PIXELTYPE, TWTY_UINT16, TWPT_BW);
    select_one(source, ICAP_BITDEPTHREDUCTION, TWTY_UINT16, TWBR_DIFFUSION);
    VERIFY(source(&app, DG_CONTROL, DAT_USERINTERFACE, MSG_ENABLEDS, &ui) == TWRC_SUCCESS);
    await_event(MSG_XFERREADY);
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGEINFO, MSG_GET, &info) == TWRC_SUCCESS);
    VERIFY(info.SamplesPerPixel == 1 && info.BitsPerPixel == 1 && info.PixelType == TWPT_BW);

    std::vector<unsigned char> rows(50 * 400);
    TW_IMAGEMEMXFER image{};
    image.Memory = {TWMF_APPOWNS | TWMF_POINTER, static_cast<TW_UINT32>(rows.size()), rows.data()};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGEMEMXFER, MSG_GET, &image) == TWRC_XFERDONE);
    VERIFY(image.BytesPerRow == 50 && image.Columns == 400 && image.Rows == 400);
    VERIFY(rows[0] == 0xa0 && rows[50] == 0xa1);
    end_and_disable(source);
}

#ifdef FSU_NATIVE_TWAIN
void verify_barcode_images()
{
    using namespace fsu101;
    // EAN-8, 96385074. Bars are independently encoded L/R symbol strings.
    std::string bits="101" "0001011" "0101111" "0111101" "0110111" "01010"
                     "1001110" "1110010" "1000100" "1011100" "101";
    std::atomic_bool cancelled{false};
    auto label=[&](const std::string& modules) {
        Frame f{unsigned(40+2*modules.size()),40,150,FSU_GRAY,{}};
        f.pixels.resize(f.width*f.height,255);
        for (unsigned y=5;y<35;++y) for (unsigned x=0;x<modules.size()*2;++x)
            if (modules[x/2]=='1') f.pixels[y*f.width+20+x]=10;
        return f;
    };
    Frame retail=label(bits);
    auto result=detect_barcodes(retail,cancelled);
    VERIFY(result.size()==1 && result[0].type==TWBT_EAN8 && result[0].text=="96385074");
    prepare_output(retail,1u<<FSU101_ROTATION_SHIFT);
    result=detect_barcodes(retail,cancelled);
    VERIFY(result.size()==1 && result[0].rotation==TWBCOR_ROT90 && result[0].text=="96385074");
    bits.replace(bits.size()-10,7,"1001110"); // Corrupt the check digit.
    VERIFY(detect_barcodes(label(bits),cancelled).empty());
    std::string code;
    for (auto widths:{"121121211","211112112","121121211"}) { // * A *
        bool black=true;
        for (const char* s=widths;*s;++s) {code.append(*s=='2' ? 3 : 1,black ? '1' : '0');black=!black;}
        code+='0';
    }
    result=detect_barcodes(label(code),cancelled);
    VERIFY(result.size()==1 && result[0].type==TWBT_3OF9 && result[0].text=="A");
    Frame rgb{24,12,150,FSU_RGB,{}};
    rgb.pixels.resize(24*12*3,190);
    std::fill_n(rgb.pixels.begin(),3*24,0);
    for (unsigned x=0;x<24;++x) rgb.pixels[x*3]=235;
    prepare_output(rgb,FSU101_AUTO_COLOR);
    VERIFY(rgb.mode==FSU_RGB);
    Frame binary=binary_copy(rgb,120);
    prepare_output(binary,1u<<FSU101_ROTATION_SHIFT);
    VERIFY(binary.width==12 && binary.height==24 && binary.pixels[0]==0xff && binary.pixels[1]==0xe0);
}

void verify_document_options(DSENTRYPROC source)
{
    using namespace fsu101;
    verify_barcode_images();
    select_one(source,ICAP_SUPPORTEDSIZES,TWTY_UINT16,TWSS_USLEGAL);
    TW_IMAGELAYOUT current{};
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGELAYOUT,MSG_GET,&current)==TWRC_SUCCESS);
    VERIFY(current.Frame.Bottom.Whole==14 && current.Frame.Bottom.Frac==0);
    select_one(source,cap_ambient,TWTY_BOOL,1);
    TW_IMAGELAYOUT too_long{{{0,0},{0,0},{8,0},{14,0}},0,0,0};
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGELAYOUT,MSG_SET,&too_long)==TWRC_FAILURE);
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGELAYOUT,MSG_GET,&current)==TWRC_SUCCESS);
    VERIFY(current.Frame.Right.Whole==8 && current.Frame.Bottom.Whole==11);
    for (auto cap:{cap_background,cap_border,cap_punch,cap_descreen,cap_sharpen,TW_UINT16(ICAP_AUTOMATICDESKEW)})
        select_one(source,cap,TWTY_BOOL,1);
    select_one(source,cap_ink,TWTY_UINT16,1);
    select_one(source,ICAP_ROTATION,TWTY_FIX32,90);
    select_one(source,ICAP_BARCODEDETECTIONENABLED,TWTY_BOOL,1);
    select_one(source,cap_multistream,TWTY_BOOL,1);
    TW_IMAGELAYOUT region{{{0,0},{0,0},{1,0},{2,0}},0,0,0};
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGELAYOUT,MSG_SET,&region)==TWRC_SUCCESS);
    select_one(source,ICAP_XRESOLUTION,TWTY_FIX32,150);
    TW_USERINTERFACE ui{};
    VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS);
    await_event(MSG_XFERREADY);
    TW_PENDINGXFERS pending{};
    VERIFY(source(&app,DG_CONTROL,DAT_PENDINGXFERS,MSG_GET,&pending)==TWRC_SUCCESS && pending.Count==2);
    for (int stream=0;stream<2;++stream) {
        TW_IMAGEINFO info{};
        VERIFY(source(&app,DG_IMAGE,DAT_IMAGEINFO,MSG_GET,&info)==TWRC_SUCCESS);
        VERIFY(info.ImageWidth==300 && info.ImageLength==150 && info.PixelType==(stream ? TWPT_BW : TWPT_RGB));
        TW_HANDLE dib=nullptr;
        VERIFY(source(&app,DG_IMAGE,DAT_IMAGENATIVEXFER,MSG_GET,&dib)==TWRC_XFERDONE);
        GlobalFree(dib);
        TW_EXTIMAGEINFO meta{}; meta.NumInfos=1; meta.Info[0].InfoID=TWEI_BARCODECOUNT;
        VERIFY(source(&app,DG_IMAGE,DAT_EXTIMAGEINFO,MSG_GET,&meta)==TWRC_SUCCESS);
        VERIFY(meta.Info[0].ReturnCode==TWRC_SUCCESS && meta.Info[0].NumItems==1 && meta.Info[0].Item==0);
        VERIFY(source(&app,DG_CONTROL,DAT_PENDINGXFERS,MSG_ENDXFER,&pending)==TWRC_SUCCESS && pending.Count==1-stream);
    }
    VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_DISABLEDS,&ui)==TWRC_SUCCESS);
    select_one(source,cap_ambient,TWTY_BOOL,0);
    select_one(source,ICAP_AUTOMATICCOLORENABLED,TWTY_BOOL,1);
    VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS);
    await_event(MSG_XFERREADY);
    TW_IMAGEINFO info{};
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGEINFO,MSG_GET,&info)==TWRC_SUCCESS && info.PixelType==TWPT_GRAY);
    TW_HANDLE dib=nullptr;
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGENATIVEXFER,MSG_GET,&dib)==TWRC_XFERDONE);
    GlobalFree(dib); end_and_disable(source);
    std::puts("Passed open-cover pair, document capabilities, rotated dual transfers, barcode metadata and automatic color.");
}

void verify_front_panel(DSENTRYPROC source)
{
    // The fixture supplies release, START, then a continuously held START.
    // No client Scan command is sent. The source must transfer exactly one page.
    TW_USERINTERFACE ui{};
    ui.ShowUI=TRUE;
    VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS);
    const HWND panel=FindWindowW(L"FSU101.Source.1",L"Canon FSU101");
    VERIFY(panel && CheckDlgButton(panel,184,BST_UNCHECKED));
    await_event(MSG_XFERREADY);
    TW_HANDLE image{};
    VERIFY(source(&app,DG_IMAGE,DAT_IMAGENATIVEXFER,MSG_GET,&image)==TWRC_XFERDONE);
    auto* header=static_cast<BITMAPINFOHEADER*>(GlobalLock(image));
    VERIFY(header && header->biWidth==2550 && header->biHeight==3300);
    GlobalUnlock(image); GlobalFree(image);
    TW_PENDINGXFERS pending{};
    VERIFY(source(&app,DG_CONTROL,DAT_PENDINGXFERS,MSG_ENDXFER,&pending)==TWRC_SUCCESS);
    const auto until=GetTickCount64()+1200;
    while (GetTickCount64()<until) {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(10);
    }
    VERIFY(!event_received);
    VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_DISABLEDS,&ui)==TWRC_SUCCESS);
    std::puts("Physical START produced one TWAIN page; held START did not produce a duplicate.");
}
#endif

}

int main(int argc, char** argv)
{
    VERIFY(argc == 2 || (argc == 3 && (std::strcmp(argv[2], "--identify-only") == 0 || std::strcmp(argv[2], "--button-page") == 0 || std::strcmp(argv[2], "--document-options") == 0)));
    HMODULE library = LoadLibraryA(argv[1]);
    if (!library)
        std::fprintf(stderr, "LoadLibrary failed: %lu\n", GetLastError());
    VERIFY(library != nullptr);
    DSENTRYPROC source{};
    const auto entry = GetProcAddress(library, "DS_Entry");
    static_assert(sizeof(source) == sizeof(entry));
    std::memcpy(&source, &entry, sizeof(source));
    VERIFY(source != nullptr);
    app.Id = 42;

    TW_IDENTITY identity{};
    VERIFY(source(&app, DG_CONTROL, DAT_IDENTITY, MSG_GET, &identity) == TWRC_SUCCESS);
#ifdef FSU_NATIVE_TWAIN
    VERIFY(std::strcmp(identity.ProductName, "Canon FSU101 Native") == 0);
#else
    VERIFY(std::strcmp(identity.ProductName, "Canon FSU101 Standalone") == 0);
#endif
    VERIFY((identity.SupportedGroups & (DG_CONTROL | DG_IMAGE | DF_DS2))
           == (DG_CONTROL | DG_IMAGE | DF_DS2));

    TW_ENTRYPOINT manager{};
    manager.Size = sizeof(manager);
    manager.DSM_Entry = notify;
    VERIFY(source(&app, DG_CONTROL, DAT_ENTRYPOINT, MSG_SET, &manager) == TWRC_SUCCESS);
    identity.Id = 99;
    VERIFY(source(&app, DG_CONTROL, DAT_IDENTITY, MSG_OPENDS, &identity) == TWRC_SUCCESS);
    TW_IMAGEINFO unavailable{};
    VERIFY(source(&app, DG_IMAGE, DAT_IMAGEINFO, MSG_GET, &unavailable) == TWRC_FAILURE);
    TW_STATUS status{};
    VERIFY(source(&app, DG_CONTROL, DAT_STATUS, MSG_GET, &status) == TWRC_SUCCESS);
    VERIFY(status.ConditionCode == TWCC_SEQERROR);

    TW_CAPABILITY resolution{ICAP_XRESOLUTION, 0, nullptr};
    VERIFY(source(&app, DG_CONTROL, DAT_CAPABILITY, MSG_GET, &resolution) == TWRC_SUCCESS);
    auto* list = static_cast<TW_ENUMERATION*>(GlobalLock(resolution.hContainer));
#ifdef FSU_NATIVE_TWAIN
    VERIFY(list && list->NumItems == 6 && list->DefaultIndex == 2);
#else
    VERIFY(list && list->NumItems == 6 && list->DefaultIndex == 4);
#endif
    GlobalUnlock(resolution.hContainer);
    GlobalFree(resolution.hContainer);
#ifdef FSU_NATIVE_TWAIN
    if (argc==3 && std::strcmp(argv[2],"--document-options")==0) {
        verify_document_options(source);
    } else if (argc==3 && std::strcmp(argv[2],"--button-page")==0) {
        verify_front_panel(source);
    } else if (argc == 3) {
        TW_USERINTERFACE ui{};
        VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_ENABLEDS,&ui)==TWRC_SUCCESS);
        await_event(MSG_CLOSEDSREQ);
        VERIFY(source(&app,DG_CONTROL,DAT_STATUS,MSG_GET,&status)==TWRC_SUCCESS);
        VERIFY(status.ConditionCode==TWCC_CHECKDEVICEONLINE);
        VERIFY(source(&app,DG_CONTROL,DAT_USERINTERFACE,MSG_DISABLEDS,&ui)==TWRC_SUCCESS);
    }
#endif
    if (argc == 2) {
        select_one(source, ICAP_XRESOLUTION, TWTY_FIX32, 300);
        verify_native(source);
        verify_memory(source);
        verify_expanded(source);
    }

    VERIFY(source(&app, DG_CONTROL, DAT_IDENTITY, MSG_CLOSEDS, &identity) == TWRC_SUCCESS);
    VERIFY(FreeLibrary(library) != FALSE);
    if (argc == 2)
        std::puts("Passed TWAIN capabilities, asynchronous delivery, crop, grayscale, RGB DIB, packed bilevel and close.");
    else
        std::puts("Opened and queried the packaged TWAIN source.");
}

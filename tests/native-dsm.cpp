#include <windows.h>
#include <twain.h>
#include <cstdio>
#include <cstring>

// Uses the host message loop from TWAIN 1.x, including the DSM's delivery of
// MSG_XFERREADY to the application through DAT_EVENT/MSG_PROCESSEVENT.
bool acquire_page(DSMENTRYPROC dsm, TW_IDENTITY& app, TW_IDENTITY& device, HWND parent)
{
    auto call = [&](TW_UINT32 group, TW_UINT16 data, TW_UINT16 message, TW_MEMREF argument) {
        return dsm(&app, &device, group, data, message, argument);
    };
    TW_CAPABILITY cap{ICAP_XRESOLUTION, TWON_DONTCARE16, nullptr};
    if (call(DG_CONTROL, DAT_CAPABILITY, MSG_GETCURRENT, &cap) != TWRC_SUCCESS) return false;
    const auto* value = static_cast<const TW_ONEVALUE*>(GlobalLock(cap.hContainer));
    const bool resolution_ok = value && cap.ConType == TWON_ONEVALUE &&
        value->ItemType == TWTY_FIX32 && value->Item == 300;
    if (value) GlobalUnlock(cap.hContainer);
    GlobalFree(cap.hContainer);
    if (!resolution_ok) return false;

    TW_USERINTERFACE ui{FALSE, FALSE, parent};
    if (call(DG_CONTROL, DAT_USERINTERFACE, MSG_ENABLEDS, &ui) != TWRC_SUCCESS) return false;
    const auto deadline = GetTickCount64() + 20000;
    TW_UINT16 event = MSG_NULL;
    while (event == MSG_NULL && GetTickCount64() < deadline) {
        MSG msg{};
        if (!PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 100, QS_ALLINPUT);
            continue;
        }
        TW_EVENT incoming{&msg, MSG_NULL};
        const auto result = call(DG_CONTROL, DAT_EVENT, MSG_PROCESSEVENT, &incoming);
        if (result != TWRC_DSEVENT && result != TWRC_NOTDSEVENT) return false;
        event = incoming.TWMessage;
        if (result == TWRC_NOTDSEVENT) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (event != MSG_XFERREADY) {
        std::fprintf(stderr, "Expected MSG_XFERREADY, received 0x%04x\n", event);
        return false;
    }
    TW_HANDLE dib{};
    if (call(DG_IMAGE, DAT_IMAGENATIVEXFER, MSG_GET, &dib) != TWRC_XFERDONE || !dib) return false;
    const auto* header = static_cast<const BITMAPINFOHEADER*>(GlobalLock(dib));
    const bool geometry_ok = header && header->biWidth == 2550 && header->biHeight == 3300 &&
        header->biBitCount == 8;
    if (header) GlobalUnlock(dib);
    GlobalFree(dib);
    TW_PENDINGXFERS pending{};
    return geometry_ok && call(DG_CONTROL, DAT_PENDINGXFERS, MSG_ENDXFER, &pending) == TWRC_SUCCESS &&
        pending.Count == 0 && call(DG_CONTROL, DAT_USERINTERFACE, MSG_DISABLEDS, &ui) == TWRC_SUCCESS;
}

int main(int argc,char** argv)
{
    const bool legacy = argc==3 && std::strcmp(argv[2],"--legacy-page")==0;
    if (argc!=2 && !legacy) return 1;
    HMODULE dll=LoadLibraryA(argv[1]);
    if (!dll) { std::fprintf(stderr,"Cannot load %s: %lu\n",argv[1],GetLastError()); return 2; }
    auto address=GetProcAddress(dll,"DSM_Entry");
    DSMENTRYPROC dsm{};
    std::memcpy(&dsm,&address,sizeof dsm);
    if (!dsm) return 3;
    TW_IDENTITY app{}, device{};
    app.ProtocolMajor=legacy ? 1 : 2; app.ProtocolMinor=legacy ? 9 : 5;
    app.SupportedGroups=DG_CONTROL|DG_IMAGE;
    if (!legacy) app.SupportedGroups |= DF_APP2;
    std::strcpy(app.Manufacturer,"FSU101"); std::strcpy(app.ProductFamily,"Tests");
    std::strcpy(app.ProductName,"FSU101 DSM enumeration");
    HWND parent=CreateWindowW(L"STATIC",L"FSU101 DSM test",WS_OVERLAPPEDWINDOW,
                              0,0,320,240,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!parent) return 4;
    if (dsm(&app,nullptr,DG_CONTROL,DAT_PARENT,MSG_OPENDSM,&parent)!=TWRC_SUCCESS) return 4;
    auto rc=dsm(&app,nullptr,DG_CONTROL,DAT_IDENTITY,MSG_GETFIRST,&device);
    bool found=false;
    while (rc==TWRC_SUCCESS) {
        if (!std::strcmp(device.ProductName,"Canon FSU101 Native")) {
            found=dsm(&app,nullptr,DG_CONTROL,DAT_IDENTITY,MSG_OPENDS,&device)==TWRC_SUCCESS;
            if (!found) {
                TW_STATUS status{};
                dsm(&app,nullptr,DG_CONTROL,DAT_STATUS,MSG_GET,&status);
                std::fprintf(stderr,"MSG_OPENDS failed, TWAIN condition %u\n",status.ConditionCode);
            }
            if (found && legacy) found=acquire_page(dsm,app,device,parent);
            if (found) found=dsm(&app,nullptr,DG_CONTROL,DAT_IDENTITY,MSG_CLOSEDS,&device)==TWRC_SUCCESS;
            break;
        }
        rc=dsm(&app,nullptr,DG_CONTROL,DAT_IDENTITY,MSG_GETNEXT,&device);
    }
    dsm(&app,nullptr,DG_CONTROL,DAT_PARENT,MSG_CLOSEDSM,&parent);
    DestroyWindow(parent);
    FreeLibrary(dll);
    if (found) std::puts("TWAIN DSM enumerated, opened and closed Canon FSU101 Native.");
    if (found && legacy) std::puts("Windows TWAIN 1.x DSM delivered a 2550 x 3300 native DIB through its event loop.");
    return found ? 0 : 5;
}

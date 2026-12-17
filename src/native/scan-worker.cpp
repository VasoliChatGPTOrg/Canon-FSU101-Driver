#include "fsu-usb.h"
#include "../windows/result-viewer.h"
#include "buttons.h"
#include "build-version.h"
#include "page-plan.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <memory>
#include <thread>

#ifdef FSU_TEST_OPTICS
#include "../../tests/worker-fixture.h"
#else
using WorkerScanner = FsuUsbScanner;
#endif

namespace {
bool pipe_io(HANDLE pipe,void* address,std::size_t bytes,bool send)
{
    auto* cursor=static_cast<std::uint8_t*>(address);
    while (bytes) {
        DWORD done=0, chunk=static_cast<DWORD>(std::min<std::size_t>(bytes,65536));
        BOOL ok=send ? WriteFile(pipe,cursor,chunk,&done,nullptr) : ReadFile(pipe,cursor,chunk,&done,nullptr);
        if (!ok || !done) return false;
        bytes-=done; cursor+=done;
    }
    return true;
}
FsuStatus status(unsigned error) {
    if (!error) return FSU_OK;
    if (error==ERROR_NOT_FOUND || error==ERROR_DEVICE_NOT_CONNECTED) return FSU_NO_SCANNER;
    if (error==ERROR_BUSY || error==ERROR_SHARING_VIOLATION) return FSU_BUSY;
    if (error==ERROR_CANCELLED) return FSU_STOPPED;
    return FSU_ACQUISITION_ERROR;
}
int worker(fsu101::CropTravel travel,fsu101::HomeAlignment home=fsu101::HomeAlignment::disabled) {
    HANDLE in=GetStdHandle(STD_INPUT_HANDLE), out=GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(in)!=FILE_TYPE_PIPE || GetFileType(out)!=FILE_TYPE_PIPE) return 2;
    std::unique_ptr<WorkerScanner> scanner;
    bool home_marker_missing=false;
    FsuRequest previous{};
    FsuRequest request{};
    auto last_request=GetTickCount64();
    for (;;) {
        // While a client keeps its TWAIN session open, release the optical
        // hardware at the idle deadline. A new request reopens and calibrates it.
        if (scanner && GetTickCount64()-last_request>=fsu101::idle_timeout_ms)
            scanner.reset();
        if (scanner) {
            DWORD available=0;
            if (!PeekNamedPipe(in,nullptr,0,nullptr,&available,nullptr)) break;
            if (!available) {
                Sleep(20);
                continue;
            }
        }
        if (!pipe_io(in,&request,sizeof request,false)) break;
        if (request.magic==FSU101_MAGIC && request.operation==FSU101_READ_BUTTON) {
            // Sample only on a TWAIN client's request. A poll neither powers the
            // optics nor extends the calibration or two-minute standby deadline.
            std::uint8_t raw=0;
            unsigned error=0;
            if (scanner) {
                error=scanner->buttons(raw);
            } else {
                WorkerScanner buttons_only;
                error=buttons_only.open();
                if (!error) error=buttons_only.buttons(raw);
            }
            FsuButtonResponse event{FSU101_MAGIC,status(error),raw,0};
            if (!pipe_io(out,&event,sizeof event,true)) break;
            continue;
        }
        FsuResponse reply{FSU101_MAGIC,FSU_BAD_REQUEST,0,0};
        std::vector<std::uint8_t> page;
        std::uint8_t* buffer=nullptr;
        std::size_t capacity=0;
        const std::uint8_t* result=nullptr;
        unsigned leading_rows=0;
        if (fsu_valid_scan(&request)) {
            DWORD error=0;
            const fsu101::PagePlan plan(request,travel);
            if (!scanner || std::memcmp(&previous,&request,sizeof request)!=0) {
                scanner.reset();
                scanner=std::make_unique<WorkerScanner>();
                error=scanner->open_for_scan("TWAIN worker");
                previous=request;
            }
            if (!error) {
                std::atomic_bool cancelled{false};
                std::jthread watch([&](std::stop_token stop) {
                    DWORD available=0;
                    while (!stop.stop_requested()) {
                        if (!PeekNamedPipe(in,nullptr,0,nullptr,&available,nullptr)) {
                            cancelled=true; return;
                        }
                        Sleep(25);
                    }
                });
                if (request.flags & FSU101_BUTTON_START) {
                    error=scanner->wait_for_start(cancelled);
                    if (error==ERROR_TIMEOUT) error=ERROR_CANCELLED;
                }
                if (!error) {
                    const auto acquire=[&](bool trial) {
                        return scanner->scan_page(request.gamma,cancelled,page,plan.rows,plan.optical,plan.sensor_channels,
                                                  plan.full_width,(request.flags&FSU101_AMBIENT)!=0,trial);
                    };
                    auto scan=acquire(!home_marker_missing && plan.fits_home_alignment(request,home));
                    if (!scan.error && scan.from_home && !scan.leading_rows) {
                        // Reacquire from the optical reference. Avoid an
                        // extra failed fast pass on subsequent pages in this session.
                        home_marker_missing=true;
                        scan=acquire(false);
                    }
                    error=scan.error;
                    leading_rows=scan.leading_rows;
                }
            }
            reply.status=status(error);
            if (error) scanner.reset();
            if (!error) {
                if (!plan.render(request,page,reply,buffer,capacity,result,leading_rows)) reply.status=FSU_ACQUISITION_ERROR;
            }
        }
        std::unique_ptr<std::uint8_t,decltype(&std::free)> release(buffer,&std::free);
        if (!pipe_io(out,&reply,sizeof reply,true)) break;
        if (reply.status==FSU_OK && !pipe_io(out,const_cast<std::uint8_t*>(result),
                std::size_t(fsu_stride(reply.width,request.mode))*reply.height,true)) break;
        last_request=GetTickCount64();
    }
    return 0;
}
std::atomic_bool console_cancelled{false};
BOOL WINAPI stop_scan(DWORD reason)
{
    if (reason!=CTRL_C_EVENT && reason!=CTRL_BREAK_EVENT) return FALSE;
    console_cancelled=true;
    return TRUE;
}
int button_diagnostic() {
    FsuUsbScanner scanner;
    if (auto error=scanner.open()) { std::fprintf(stderr,"Open FSU101: %lu\n",error); return 2; }
    std::puts("Press and release START, then STOP. This test polls for 30 seconds.");
    const auto end=GetTickCount64()+30000;
    int previous=-1;
    while (GetTickCount64()<end) {
        std::uint8_t raw=0;
        if (auto error=scanner.buttons(raw)) {std::fprintf(stderr,"Read buttons: %u\n",error); return 3;}
        if (raw!=previous) {
            auto key=fsu101::button_state(raw);
            const char* label=key==fsu101::Button::start ? "START" : key==fsu101::Button::stop ? "STOP" :
                              key==fsu101::Button::released ? "released" : "unknown";
            std::printf("0x%02x %s\n",raw,label);
            std::fflush(stdout); previous=raw;
        }
        Sleep(50);
    }
    return 0;
}
int diagnostic() {
    FsuUsbScanner scanner;
    std::puts("FSU101 Native TWAIN " FSU_NATIVE_VERSION);
    scanner.enable_diagnostics();
    DWORD error=scanner.open_for_scan("standalone scan test");
    if (error) { std::fprintf(stderr,"Open FSU101: Windows error %lu\n",error); return 2; }
    if (!SetConsoleCtrlHandler(stop_scan,TRUE)) return 4;
    std::vector<std::uint8_t> page;
    for (unsigned n=1;n<=2;++n) {
        auto started=GetTickCount64();
        auto fault=scanner.scan_page(110,console_cancelled,page);
        std::printf("Page %u: %s, Windows error %u, %zu bytes, %llu ms\n",
                    n,fault.stage,fault.error,page.size(),GetTickCount64()-started);
        if (fault.error) return 3;
    }
    return 0;
}
}
int wmain(int argc,wchar_t** argv) {
    try {
        if (argc==3 && !std::wcscmp(argv[1],L"--view-page")) return view_scanned_page(argv[2]);
        if (argc==2 && !std::wcscmp(argv[1],L"--version")) {
            std::puts("FSU101 Native TWAIN " FSU_NATIVE_VERSION);
            return 0;
        }
        if (argc==2 && !std::wcscmp(argv[1],L"--worker")) return worker(fsu101::CropTravel::verified_short,fsu101::HomeAlignment::verified);
        if (argc==2 && !std::wcscmp(argv[1],L"--worker-short-crop-trial")) return worker(fsu101::CropTravel::trial_short);
        if (argc==2 && !std::wcscmp(argv[1],L"--worker-home-alignment-trial"))
            return worker(fsu101::CropTravel::verified_short,fsu101::HomeAlignment::trial);
        if (argc==2 && !std::wcscmp(argv[1],L"--worker-standard-travel")) return worker(fsu101::CropTravel::standard);
        if (argc==2 && !std::wcscmp(argv[1],L"--buttons")) return button_diagnostic();
        if (argc==2 && !std::wcscmp(argv[1],L"--test-scan")) return diagnostic();
    } catch (const std::exception& e) {
        std::fprintf(stderr,"FSU101: %s\n",e.what()); return 4;
    }
    std::fputs("Usage: fsu101-scan.exe --test-scan | --buttons | --version\n",stderr);
    return 1;
}

#include "options.h"
#include "../native/buttons.h"
#include <cstdio>
#include <cstdlib>

namespace {
using namespace fsu101;
using namespace fsu101::sane;
std::vector<std::string> names;
std::vector<SANE_Device> devices;
std::vector<const SANE_Device*> listing;
struct Session {
    std::unique_ptr<Device> usb;
    Options options;
    std::atomic_bool cancelled{false};
    bool ready=false;
    std::vector<uint8_t> page;
    uint8_t* buffer=nullptr;
    const uint8_t* pixels=nullptr;
    size_t remaining=0;
    SANE_Parameters delivered{};
    void clear() {
        ready=false; pixels=nullptr; remaining=0;
        std::free(buffer); buffer=nullptr;
        std::vector<uint8_t>().swap(page);
    }
    ~Session() {clear();}
    SANE_Status wait_start() {
        StartPress press;
        auto end=usb->now_ms()+idle_timeout_ms;
        while (!cancelled && usb->now_ms()<end) {
            uint8_t raw=0;
            if (read_buttons([&](auto setup,auto bytes){return usb->vendor(setup,bytes);},raw)) return SANE_STATUS_IO_ERROR;
            auto key=button_state(raw);
            if (key==Button::stop) break;
            if (press.update(key)) return SANE_STATUS_GOOD;
            usb->sleep_ms(40);
        }
        return SANE_STATUS_CANCELLED;
    }
    static SANE_Parameters params(unsigned mode,unsigned width,unsigned height) {
        return {mode==FSU_RGB ? SANE_FRAME_RGB : SANE_FRAME_GRAY,SANE_TRUE,
                int(fsu_stride(width,mode)),int(width),int(height),mode>=FSU_BINARY ? 1 : 8};
    }
    SANE_Status start() {
        if (ready && !cancelled) return SANE_STATUS_DEVICE_BUSY;
        clear();
        const auto request=options.request();
        if (!fsu_valid_scan(&request)) return SANE_STATUS_INVAL;
        cancelled=false;
        if (request.flags&FSU101_BUTTON_START) {
            auto rc=wait_start();
            if (rc!=SANE_STATUS_GOOD) return rc;
        }
        PagePlan plan(request);
        usb->prepare(plan);
        ReflectiveCalibration calibration;
        auto fault=scan_reflective(*usb,calibration,request.gamma,cancelled,page,plan.rows,
                                   plan.optical,plan.sensor_channels,plan.full_width,request.flags&FSU101_AMBIENT);
        const auto off=usb->standby();
        if (off || fault.error) {
            usb->measurement(fault.stage,fault.error,off);
            if (fault.error==1223 || cancelled) return SANE_STATUS_CANCELLED;
            if (fault.error==170) return SANE_STATUS_DEVICE_BUSY;
            return SANE_STATUS_IO_ERROR;
        }
        size_t capacity=0;
        FsuResponse reply{};
        if (cancelled) return SANE_STATUS_CANCELLED;
        if (!plan.render(request,page,reply,buffer,capacity,pixels)) return SANE_STATUS_IO_ERROR;
        if (pixels==buffer) std::vector<uint8_t>().swap(page);
        delivered=params(request.mode,reply.width,reply.height);
        remaining=size_t(delivered.bytes_per_line)*delivered.lines;
        ready=true;
        return SANE_STATUS_GOOD;
    }
};
Session& session(SANE_Handle handle) {return *static_cast<Session*>(handle);}
}

// SANE's dll backend resolves sane_<name>_<operation> in this module.
extern "C" {
SANE_Status sane_fsu101_init(SANE_Int* version,SANE_Auth_Callback) {
    if (version) *version=SANE_VERSION_CODE(1,0,1);
    return fsu101::sane::initialize();
}
void sane_fsu101_exit() {
    listing.clear(); devices.clear(); names.clear();
    fsu101::sane::shutdown();
}
SANE_Status sane_fsu101_get_devices(const SANE_Device*** out,SANE_Bool) try {
    if (!out) return SANE_STATUS_INVAL;
    listing.clear(); devices.clear(); names.clear();
    const auto rc=fsu101::sane::discover(names);
    if (rc!=SANE_STATUS_GOOD) return rc;
    for (auto& name:names) devices.push_back({name.c_str(),"Canon","Flatbed Scanner Unit 101","flatbed scanner"});
    for (auto& d:devices) listing.push_back(&d);
    listing.push_back(nullptr);
    *out=listing.data();
    return SANE_STATUS_GOOD;
} catch (...) {return SANE_STATUS_NO_MEM;}
SANE_Status sane_fsu101_open(SANE_String_Const name,SANE_Handle* out) try {
    if (!name || !out) return SANE_STATUS_INVAL;
    auto s=std::make_unique<Session>();
    auto rc=fsu101::sane::connect(name,s->usb);
    if (rc==SANE_STATUS_GOOD) *out=s.release();
    return rc;
} catch (...) {return SANE_STATUS_NO_MEM;}
void sane_fsu101_close(SANE_Handle handle) {delete static_cast<Session*>(handle);}
const SANE_Option_Descriptor* sane_fsu101_get_option_descriptor(SANE_Handle handle,SANE_Int id) {
    if (!handle || id<0 || id>=fsu101::sane::option_count) return nullptr;
    return &session(handle).options.descriptor[id];
}
SANE_Status sane_fsu101_control_option(SANE_Handle handle,SANE_Int id,SANE_Action action,void* data,SANE_Int* info) {
    if (!handle) return SANE_STATUS_INVAL;
    auto& s=session(handle);
    if (s.ready && !s.cancelled && action!=SANE_ACTION_GET_VALUE) return SANE_STATUS_DEVICE_BUSY;
    return s.options.control(id,action,data,info);
}
SANE_Status sane_fsu101_get_parameters(SANE_Handle handle,SANE_Parameters* params) {
    if (!handle) return SANE_STATUS_INVAL;
    auto& s=session(handle);
    if (s.ready && !s.cancelled) {
        if (params) *params=s.delivered;
        return SANE_STATUS_GOOD;
    }
    auto r=s.options.request();
    if (!fsu_valid_scan(&r)) return SANE_STATUS_INVAL;
    auto span=[dpi=fsu_dpi(&r)](unsigned origin,unsigned length) {
        const auto sensor=dpi==400 ? 600 : dpi;
        const unsigned n=(origin+length)*sensor/1200-origin*sensor/1200;
        return dpi==400 ? n*2/3 : n;
    };
    if (params) *params=Session::params(r.mode,span(r.x,r.width),span(r.y,r.height));
    return SANE_STATUS_GOOD;
}
SANE_Status sane_fsu101_start(SANE_Handle handle) {
    if (!handle) return SANE_STATUS_INVAL;
    auto& s=session(handle);
    SANE_Status rc;
    try {rc=s.start();}
    catch (const std::bad_alloc&) {rc=SANE_STATUS_NO_MEM;}
    catch (...) {rc=SANE_STATUS_IO_ERROR;}
    if (rc!=SANE_STATUS_GOOD && rc!=SANE_STATUS_DEVICE_BUSY) {s.usb->standby(); s.clear();}
    return rc;
}
SANE_Status sane_fsu101_read(SANE_Handle handle,SANE_Byte* data,SANE_Int max,SANE_Int* length) {
    if (!handle || !data || max<=0 || !length) return SANE_STATUS_INVAL;
    *length=0;
    auto& s=session(handle);
    if (s.cancelled) {s.clear(); return SANE_STATUS_CANCELLED;}
    if (!s.ready) return SANE_STATUS_INVAL;
    if (!s.remaining) {s.clear(); return SANE_STATUS_EOF;}
    const auto n=std::min(s.remaining,size_t(max));
    // SANE lineart is MSB-first, with 1 for black. The shared renderer uses 1 for white.
    if (s.delivered.depth==1) {
        for (size_t i=0;i<n;++i) data[i]=uint8_t(~s.pixels[i]);
    } else std::memcpy(data,s.pixels,n);
    s.pixels+=n; s.remaining-=n; *length=int(n);
    return SANE_STATUS_GOOD;
}
void sane_fsu101_cancel(SANE_Handle handle) {if (handle) session(handle).cancelled=true;}
SANE_Status sane_fsu101_set_io_mode(SANE_Handle handle,SANE_Bool nonblocking) {
    if (!handle || !session(handle).ready) return SANE_STATUS_INVAL;
    return nonblocking ? SANE_STATUS_UNSUPPORTED : SANE_STATUS_GOOD;
}
SANE_Status sane_fsu101_get_select_fd(SANE_Handle,SANE_Int*) {return SANE_STATUS_UNSUPPORTED;}
}

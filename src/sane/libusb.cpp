#include "device.h"
#include "../native/image-fifo.h"
#include <libusb.h>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace fsu101::sane {
namespace {
libusb_context* context=nullptr;
constexpr unsigned timeout=20000;
SANE_Status status(int code) {
    switch (code) {
    case LIBUSB_SUCCESS: return SANE_STATUS_GOOD;
    case LIBUSB_ERROR_BUSY: return SANE_STATUS_DEVICE_BUSY;
    case LIBUSB_ERROR_ACCESS: return SANE_STATUS_ACCESS_DENIED;
    case LIBUSB_ERROR_NO_MEM: return SANE_STATUS_NO_MEM;
    case LIBUSB_ERROR_NO_DEVICE: return SANE_STATUS_INVAL;
    default: return SANE_STATUS_IO_ERROR;
    }
}
// Error values are shared with the controller state machine.
unsigned error(int code) {
    if (!code) return 0;
    if (code==LIBUSB_ERROR_TIMEOUT) return 1460;
    if (code==LIBUSB_ERROR_NO_DEVICE) return 1167;
    if (code==LIBUSB_ERROR_BUSY) return 170;
    return 1117;
}
class Usb final : public Device {
    libusb_device_handle* handle_=nullptr;
    int interface_=-1;
    bool active_=false;
public:
    ~Usb() override {
        if (!handle_) return;
        standby();
        if (interface_>=0) libusb_release_interface(handle_,interface_);
        libusb_close(handle_);
    }
    SANE_Status claim(libusb_device* device) {
        libusb_config_descriptor* raw=nullptr;
        int rc=libusb_get_active_config_descriptor(device,&raw);
        if (rc) return status(rc);
        std::unique_ptr<libusb_config_descriptor,decltype(&libusb_free_config_descriptor)> config(raw,libusb_free_config_descriptor);
        int selected=-1;
        for (unsigned i=0;i<config->bNumInterfaces;++i) {
            const auto& iface=config->interface[i];
            if (iface.num_altsetting!=1) continue;
            const auto& alt=iface.altsetting[0];
            bool in=false,out=false;
            for (unsigned j=0;j<alt.bNumEndpoints;++j) {
                const auto& ep=alt.endpoint[j];
                if ((ep.bmAttributes&LIBUSB_TRANSFER_TYPE_MASK)!=LIBUSB_TRANSFER_TYPE_BULK || ep.wMaxPacketSize!=512) continue;
                in|=ep.bEndpointAddress==0x81;
                out|=ep.bEndpointAddress==0x02;
            }
            if (in && out) selected=alt.bInterfaceNumber;
        }
        if (selected<0) return SANE_STATUS_UNSUPPORTED;
        rc=libusb_open(device,&handle_);
        if (rc) return status(rc);
        rc=libusb_claim_interface(handle_,selected);
        if (!rc) interface_=selected;
        return status(rc);
    }
    unsigned vendor(VendorControl setup,std::span<uint8_t> data) override {
        if (data.size()>UINT16_MAX) return 87;
        const int n=libusb_control_transfer(handle_,setup.type,setup.request,setup.value,setup.index,
                                            data.data(),static_cast<uint16_t>(data.size()),timeout);
        return n<0 ? error(n) : size_t(n)==data.size() ? 0 : 13;
    }
    unsigned reg(uint8_t id,uint8_t& value) override {
        std::array<uint8_t,2> reply{};
        if (auto err=vendor(register_read(id),reply)) return err;
        if (reply[1]!=0x55) return 13;
        value=reply[0];
        return 0;
    }
    unsigned store(uint32_t address,std::span<const uint8_t> bytes) override {
        if (bytes.empty() || bytes.size()>INT_MAX) return 87;
        auto header=memory_header(address,static_cast<uint32_t>(bytes.size()));
        if (auto err=vendor(memory_select(true),header)) return err;
        int written=0;
        const auto rc=libusb_bulk_transfer(handle_,0x02,const_cast<uint8_t*>(bytes.data()),int(bytes.size()),&written,timeout);
        return rc ? error(rc) : size_t(written)==bytes.size() ? 0 : 29;
    }
    unsigned fetch(uint32_t address,std::span<uint8_t> bytes) override {
        return read_memory(address,bytes,[this](auto setup,auto& header){return vendor(setup,header);},
            [this](auto block,uint32_t& count) {
                int n=0;
                const auto rc=libusb_bulk_transfer(handle_,0x81,block.data(),int(block.size()),&n,timeout);
                count=n;
                return error(rc);
            });
    }
    uint64_t now_ms() override {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }
    void sleep_ms(unsigned ms) override {std::this_thread::sleep_for(std::chrono::milliseconds(ms));}
    void acquisition_started() override {active_=true;}
    unsigned standby() override {
        if (!active_) return 0;
        active_=false;
        return enter_optical_standby(*this);
    }
    void measurement(const char* stage,unsigned a,unsigned b) override {
        if (std::getenv("SANE_DEBUG_FSU101")) std::fprintf(stderr,"[fsu101] %s %u %u\n",stage,a,b);
    }
};
template<class Visitor>
SANE_Status enumerate(Visitor visit) {
    if (!context) return SANE_STATUS_INVAL;
    libusb_device** list=nullptr;
    const auto count=libusb_get_device_list(context,&list);
    if (count<0) return status(int(count));
    auto release=[](libusb_device** d){libusb_free_device_list(d,1);};
    std::unique_ptr<libusb_device*,decltype(release)> devices(list,release);
    for (auto i=0;i<count;++i) {
        libusb_device_descriptor desc{};
        if (libusb_get_device_descriptor(list[i],&desc) || desc.idVendor!=0x1083 || desc.idProduct!=0x162e) continue;
        char name[32];
        std::snprintf(name,sizeof name,"usb:%03u:%03u",unsigned(libusb_get_bus_number(list[i])),unsigned(libusb_get_device_address(list[i])));
        if (visit(name,list[i])) break;
    }
    return SANE_STATUS_GOOD;
}
}
SANE_Status initialize() {return status(libusb_init(&context));}
void shutdown() {
    if (context) libusb_exit(context);
    context=nullptr;
}
SANE_Status discover(std::vector<std::string>& names) {
    return enumerate([&](const char* name,libusb_device*){names.emplace_back(name); return false;});
}
SANE_Status connect(const char* name,std::unique_ptr<Device>& usb) {
    SANE_Status result=SANE_STATUS_INVAL;
    auto rc=enumerate([&](const char* id,libusb_device* device) {
        if (*name && std::strcmp(id,name)) return false;
        auto opened=std::make_unique<Usb>();
        result=opened->claim(device);
        if (result==SANE_STATUS_GOOD) usb=std::move(opened);
        return true;
    });
    return rc==SANE_STATUS_GOOD ? result : rc;
}
}

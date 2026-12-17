#include "../src/sane/device.h"
#include "optical-fixture.h"
#include <cstring>

namespace fsu101::sane {
struct TestDevice final : Device {
    testing::OpticalFixture fixture;
    void prepare(const PagePlan& plan) override {
        fixture.dpi=plan.optical; fixture.channels=plan.sensor_channels;
        fixture.rows=plan.rows; fixture.full_width=plan.full_width;
    }
    unsigned standby() override {return enter_optical_standby(fixture);}
    unsigned vendor(VendorControl s,std::span<uint8_t> b) override {return fixture.vendor(s,b);}
    unsigned reg(uint8_t id,uint8_t& v) override {return fixture.reg(id,v);}
    unsigned store(uint32_t address,std::span<const uint8_t> b) override {return fixture.store(address,b);}
    unsigned fetch(uint32_t address,std::span<uint8_t> b) override {return fixture.fetch(address,b);}
    uint64_t now_ms() override {return fixture.now_ms();}
    void sleep_ms(unsigned ms) override {fixture.sleep_ms(ms);}
};
SANE_Status initialize(){return SANE_STATUS_GOOD;}
void shutdown(){}
SANE_Status discover(std::vector<std::string>& names) {names.emplace_back("fixture"); return SANE_STATUS_GOOD;}
SANE_Status connect(const char* name,std::unique_ptr<Device>& usb) {
    if (*name && std::strcmp(name,"fixture")) return SANE_STATUS_INVAL;
    usb=std::make_unique<TestDevice>();
    return SANE_STATUS_GOOD;
}
}

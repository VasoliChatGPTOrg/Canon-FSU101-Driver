#pragma once
#include "../native/page-plan.h"
#include "../native/reflective.h"
#include <sane/sane.h>
#include <memory>
#include <string>

namespace fsu101::sane {
struct Device : ReflectiveUsb {
    virtual void prepare(const PagePlan&) {}
    virtual unsigned standby()=0;
};
SANE_Status initialize();
void shutdown();
SANE_Status discover(std::vector<std::string>& names);
SANE_Status connect(const char* name,std::unique_ptr<Device>& usb);
}

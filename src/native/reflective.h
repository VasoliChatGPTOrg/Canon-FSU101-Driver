#pragma once
#include "controller.h"
#include <atomic>
#include <vector>

// Unit-specific reflective profile. The transport owns an exclusive USB handle.
namespace fsu101 {
class ReflectiveUsb {
public:
    virtual ~ReflectiveUsb() = default;
    virtual unsigned vendor(VendorControl setup, std::span<std::uint8_t> payload) = 0;
    virtual unsigned reg(std::uint8_t id, std::uint8_t& value) = 0;
    virtual unsigned store(std::uint32_t address, std::span<const std::uint8_t> bytes) = 0;
    virtual unsigned fetch(std::uint32_t address, std::span<std::uint8_t> bytes) = 0;
    virtual std::uint64_t now_ms() = 0;
    virtual void sleep_ms(unsigned milliseconds) = 0;
    virtual void acquisition_started() {}
    virtual void measurement(const char*, unsigned, unsigned) {}
};
constexpr unsigned idle_timeout_ms = 120000;
unsigned enter_optical_standby(ReflectiveUsb& usb);
struct ReflectiveCalibration {
    unsigned first_pixel = 0;
    std::array<std::uint8_t,3> gains{};
    unsigned dpi=0, channels=0;
    std::vector<std::uint16_t> dark, white;
    std::uint64_t acquired = 0;
    bool valid = false;
};
struct ScanFault {
    const char* stage;
    unsigned error;
    bool from_home=false;
    unsigned leading_rows=0;
};
ScanFault scan_reflective(ReflectiveUsb& usb, ReflectiveCalibration& calibration,
                          unsigned gamma_percent, const std::atomic_bool& cancelled,
                          std::vector<std::uint8_t>& pixels, unsigned rows = 3301, unsigned dpi = 300, unsigned channels = 1, bool full_width = false, bool ambient = false, bool home_trial = false);
}

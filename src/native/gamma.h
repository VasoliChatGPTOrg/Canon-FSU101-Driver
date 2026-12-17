#pragma once
#include "controller.h"
#include <cmath>

namespace fsu101 {
// Invert the caller's 16-bit tone curve at input levels 0, 256, ..., 65280.
// Binary search evaluates only the needed points of the original power law.
inline bool gray_gamma_table(unsigned gamma_percent, std::array<std::uint8_t,512>& table)
{
    if (gamma_percent < 50 || gamma_percent > 300) return false;
    unsigned first = 0;
    for (unsigned entry = 0; entry < 256; ++entry) {
        unsigned last = 65535;
        while (first < last) {
            unsigned middle = first + (last-first)/2;
            auto level = static_cast<unsigned>(65535.0 * std::pow(middle/65535.0, gamma_percent/100.0));
            if (level < 256*entry) first = middle + 1;
            else last = middle;
        }
        table[2*entry] = static_cast<std::uint8_t>(first);
        table[2*entry+1] = static_cast<std::uint8_t>(first >> 8);
    }
    return true;
}

// Idle high-speed FSU101 with bulk-OUT aligned to an even packet boundary.
// Each 512-byte table takes one packet, followed by the four-byte toggle write.
template<class Status, class Control, class Write>
std::uint32_t upload_gray_gamma(unsigned percent, Status status, Control control, Write write)
{
    std::array<std::uint8_t,512> table{};
    if (!gray_gamma_table(percent, table)) return 87;
    std::array<std::uint8_t,4> padding{};
    std::array<std::uint8_t,2> bank{0xbd,0}, range{0xbe,7};
    constexpr VendorControl set_reg{0x40,0x83,0x83,0};
    for (std::uint32_t address : {0x01000000u, 0x01000200u, 0x01000400u}) {
        std::uint8_t flags = 0;
        if (auto error = status(flags)) return error;
        if (flags & 1) return 170; // ERROR_BUSY, motor still enabled
        if (auto error = control(set_reg, bank)) return error;
        if (auto error = control(set_reg, range)) return error;
        if (auto error = write(address, table)) return error;
        if (auto error = write(0x01100000, padding)) return error;
    }
    return 0;
}
}

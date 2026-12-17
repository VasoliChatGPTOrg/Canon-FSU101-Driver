#pragma once
#include <array>
#include <cmath>
#include <cstdint>

namespace fsu101 {
// Full-width reflective 300 dpi grayscale profile. Frequencies are in Hz and
// each little-endian entry specifies the interval in controller timer ticks.
enum class Ramp300 : unsigned { edge_travel, edge_acquisition, edge_return, shading_acquisition,
                                shading_return, page_travel, page_acquisition, shading600,
                                shading_rgb300, page_rgb300, shading_rgb600,
                                shading_gray1200, shading_rgb1200, page1200 };

inline bool make_ramp300(Ramp300 ramp, std::array<std::uint8_t,2040>& data)
{
    struct Timing { unsigned clock_divisor, peak_rate, final_interval; };
    static constexpr Timing timings[] = {
        {24,5000,500}, {48,3638,687}, {48,5000,250}, {32,1820,2062},
        {32,5000,375}, {16,5000,750}, {16,8000,687},
        {48,1820,1375}, {48,916,2732}, {24,7322,683}, {48,608,4125},
        {48,910,2750}, {48,8000,8250}, {24,8000,11000}};
    auto id = static_cast<unsigned>(ramp);
    if (id >= std::size(timings)) return false;
    auto p = timings[id];
    for (unsigned i = 0; i < 1020; ++i) {
        // The first two periods are equal. Truncate the rate before dividing
        // the 60 MHz clock, then hold the final interval once it is reached.
        unsigned step = i == 0 ? 1 : i;
        std::uint64_t square = std::uint64_t(p.peak_rate) * p.peak_rate * step / 1019;
        auto rate = static_cast<unsigned>(std::sqrt(static_cast<double>(square)));
        unsigned period = 60000000u / (p.clock_divisor * rate);
        if (period < p.final_interval) period = p.final_interval;
        if (period > UINT16_MAX) period = UINT16_MAX;
        data[2*i] = static_cast<std::uint8_t>(period);
        data[2*i+1] = static_cast<std::uint8_t>(period >> 8);
    }
    return true;
}

inline std::array<std::uint8_t,510> constant_period300(std::uint16_t period)
{
    // Two constant-speed tables seen in the analog and shading measurements.
    std::array<std::uint8_t,510> data{};
    for (unsigned i = 0; i < 255; ++i) {
        data[2*i] = static_cast<std::uint8_t>(period);
        data[2*i+1] = static_cast<std::uint8_t>(period >> 8);
    }
    return data;
}

inline std::array<std::uint8_t,128> phase_table300(bool quarter_step)
{
    constexpr std::array<std::uint8_t,16> phases{
        0x33,0x32,0x35,0x38,0x3c,0x18,0x15,0x12,0x03,0x02,0x05,0x08,0x0c,0x28,0x25,0x22};
    std::array<std::uint8_t,128> data{};
    for (unsigned i = 0; i < phases.size(); i += quarter_step ? 1 : 2)
        data[8*i] = phases[i];
    return data;
}
// Stage the four RAM banks after positioning and before the page launch.
// The caller selects RAM bank mode first. No movement is triggered here.
template<class Idle, class Write>
std::uint32_t stage_page_ramps300(Idle idle, Write write)
{
    std::array<std::uint8_t,2040> scan{}, travel{};
    make_ramp300(Ramp300::page_acquisition, scan);
    make_ramp300(Ramp300::page_travel, travel);
    for (std::uint32_t address : {0x10000000u, 0x10008000u, 0x10004000u, 0x1000c000u}) {
        if (auto error = idle()) return error;
        if (auto error = write(address, address == 0x1000c000 ? travel : scan)) return error;
    }
    return 0;
}

}

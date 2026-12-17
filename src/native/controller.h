#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace fsu101 {
// First hardware trial uses the ordinary 300 dpi monochrome motion profile.
// Keep line counts at or above A6 length and well below Letter. These
// limits apply only to the explicit short-crop diagnostic.
inline constexpr unsigned short_min_extent = 4964;  // about 105 mm
inline constexpr unsigned short_max_extent = 12000; // 254 mm
inline constexpr unsigned short_tail = 240;         // 5.08 mm after the crop

struct VendorControl {
    std::uint8_t type, request;
    std::uint16_t value, index;
};

inline constexpr VendorControl register_read(std::uint8_t reg)
{
    return {0xc0, 0x04, 0x8e, static_cast<std::uint16_t>((reg << 8) | 0x22)};
}

// The helper's write-side bRequest equals wValue on the physical USB bus.
inline constexpr VendorControl memory_select(bool to_device)
{
    return {0x40, 0x82, 0x82, static_cast<std::uint16_t>(to_device)};
}

inline constexpr std::array<std::uint8_t,8> memory_header(std::uint32_t address, std::uint32_t bytes)
{
    std::array<std::uint8_t,8> header{};
    for (unsigned i = 0; i < 4; ++i) {
        header[i] = static_cast<std::uint8_t>(address >> (8*i));
        header[i+4] = static_cast<std::uint8_t>(bytes >> (8*i));
    }
    return header;
}

inline bool valid_cover(std::uint8_t sensors,int ambient_lid=-1)
{
    if (ambient_lid<0) return (sensors&0x20)!=0;
    return (sensors&0x10) && !(sensors&0x08) && int((sensors&0x20)!=0)==ambient_lid;
}

// One call per started page. The first FIFO request can be larger than the current
// valid-word count. Data continues arriving while the bulk read is in progress.
template<class Register, class Pause>
std::uint32_t wait_page_data(Register read, Pause pause,int ambient_lid=-1)
{
    for (;;) {
        std::uint8_t status = 0, sensors = 0;
        if (auto error = read(0x41, status)) return error;
        if (auto error = read(0x40, sensors)) return error;
        if (!valid_cover(sensors,ambient_lid)) return 21; // ERROR_NOT_READY, cover sensor deasserted
        if (!(status & 0x40)) {
            std::uint32_t count = 0;
            for (unsigned reg = 0x42; reg <= 0x45; ++reg) {
                std::uint8_t part = 0;
                if (auto error = read(reg, part)) return error;
                count = (count << 8) | part;
            }
            // A completed scan can have a readable tail while the live
            // word counter is zero. ReadFile still validates the transfer.
            if (count || (status & 0x10)) return 0;
        }
        // SCANFSH can still describe the previous action immediately after
        // a strobe. Give an empty FIFO until the existing deadline to fill.
        if (auto error = pause()) {
            if (error == 1460 && (status & 0x10)) return 38;
            return error;
        }
    }
}

template<class ReadRows, class Cancel>
std::uint32_t collect_gray_rows(std::span<std::uint8_t> page, std::size_t stride,
                                ReadRows read_rows, Cancel cancelled)
{
    if (!stride || page.empty() || page.size() % stride) return 87;
    while (!page.empty()) {
        if (cancelled()) return 1223; // ERROR_CANCELLED
        auto rows = std::min<std::size_t>(page.size()/stride, 100);
        auto block = page.first(rows*stride);
        if (auto error = read_rows(block)) return error;
        page = page.subspan(block.size());
    }
    return 0;
}
}

#pragma once
#include <cstdint>
#include <span>

namespace fsu101 {
inline constexpr unsigned home_origin_guard_rows=64;

// Experimental 300 dpi 2550-column grayscale signature. The factory band
// is dark from about column 400 to 2178, with bright shoulders. Find its
// leading edge in a limited window before any part of the document is used.
inline unsigned home_origin_rows(std::span<const std::uint8_t> image)
{
    constexpr unsigned width=2550;
    if (image.size()<width*home_origin_guard_rows) return 0;
    auto average=[&](unsigned row,unsigned left,unsigned right) {
        unsigned sum=0, n=0;
        for (unsigned x=left;x<right;x+=8) {
            sum+=image[row*width+x];
            ++n;
        }
        return int(sum/n);
    };
    auto center=[&](unsigned row) {return average(row,480,2064);};
    auto has_band=[&](unsigned row) {
        return average(row,280,352)>165 && average(row,2240,2376)>165 &&
               average(row,432,480)<65 && average(row,2104,2152)<65 && center(row)<65;
    };
    if (center(0)<160) return 0;
    for (unsigned y=3;y<=16;++y) {
        if (center(y-1)<120 || center(y)>=120) continue;
        if (!has_band(y+4) || !has_band(y+10) || !has_band(y+14)) continue;
        // The measured distance from the mid-contrast band edge to the
        // reference image origin was about 41 rows on this 300 dpi path.
        // Selecting the nearest row using the transition avoids a constant
        // displacement from the home switch when the start position varies.
        return (center(y-1)-120 < 120-center(y) ? y-1 : y)+41;
    }
    return 0;
}
}

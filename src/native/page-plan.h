#pragma once
#include "../worker/image-processing.h"
#include "controller.h"
#include "home-origin.h"
#include <cstdint>
#include <vector>

namespace fsu101 {
// Area average across 300 dpi CCD samples. Common units are integral for
// both 300->150 (2:1) and 300->200 (3:2). Ignore the final controller overscan row.
inline std::vector<std::uint8_t> reduce(const std::vector<std::uint8_t>& input,unsigned dpi,unsigned height,unsigned channels,unsigned source_width,unsigned w) {
    const unsigned denominator=dpi==150 ? 1 : 2, step=dpi==150 ? 2 : 3;
    std::vector<std::uint8_t> out(w*height*channels);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<w;++x) {
        for (unsigned c=0;c<channels;++c) {
            unsigned sum=0;
            for (unsigned sy=0;sy<step;++sy) for (unsigned sx=0;sx<step;++sx) {
                auto raw=(step*y+sy)/denominator*source_width+(step*x+sx)/denominator;
                sum+=input[raw*channels+c];
            }
            out[(y*w+x)*channels+c]=static_cast<std::uint8_t>((sum+step*step/2)/(step*step));
        }
    }
    return out;
}

// Use identical sensor coverage and downsampling on USBSCAN and libusb.
enum class CropTravel { standard, verified_short, trial_short };
enum class HomeAlignment { disabled, verified, trial };

struct PagePlan {
    unsigned output_dpi, optical, channels, sensor_channels, raw_width, extent, rows;
    bool full_width;
    explicit PagePlan(const FsuRequest& request, CropTravel travel = CropTravel::standard) {
        output_dpi=fsu_dpi(&request);
        optical=output_dpi==1200 ? 1200 : output_dpi<=300 ? 300 : 600;
        full_width=request.x+request.width>FSU101_LETTER_WIDTH;
        channels=(request.mode==FSU_RGB || (request.flags&FSU101_INK_MASK)) ? 3 : 1;
        sensor_channels=(full_width && optical==600) ? 3 : channels;
        raw_width=(full_width ? 2556u : 2550u)*optical/300;
        const unsigned bottom=request.y+request.height;
        extent=bottom>FSU101_A4_HEIGHT ? FSU101_BED_HEIGHT :
                              bottom>FSU101_LETTER_HEIGHT ? FSU101_A4_HEIGHT : FSU101_LETTER_HEIGHT;
        const bool eligible=output_dpi==300 && request.mode==FSU_GRAY && sensor_channels==1 && !full_width &&
                            !(request.flags&(FSU101_PREVIEW|FSU101_AMBIENT));
        if (eligible && travel!=CropTravel::standard && bottom<=verified_short_extent-short_tail) {
            extent=verified_short_extent;
        } else if (eligible && travel==CropTravel::trial_short && bottom<=short_max_extent-short_tail) {
            extent=bottom+short_tail;
        }
        rows=extent*optical/1200+1;
    }
    bool fits_home_alignment(const FsuRequest& request, HomeAlignment policy) const {
        if (policy==HomeAlignment::disabled) return false;
        if (policy==HomeAlignment::verified && extent!=verified_short_extent && extent!=FSU101_LETTER_HEIGHT)
            return false;
        return output_dpi==300 && request.mode==FSU_GRAY && sensor_channels==1 && request.gamma==110 &&
               !full_width && !(request.flags&(FSU101_PREVIEW|FSU101_AMBIENT)) &&
               (request.y+request.height)/4+home_origin_guard_rows<=extent/4;
    }
    bool render(const FsuRequest& request, std::vector<std::uint8_t>& page, FsuResponse& reply,
                std::uint8_t*& buffer, std::size_t& capacity, const std::uint8_t*& result, unsigned leading_rows=0) const {
        unsigned dpi=optical;
        if (output_dpi<300) dpi=output_dpi;
        const unsigned height=extent*dpi/1200-leading_rows;
        if (channels!=sensor_channels) {
            const auto count=page.size()/3;
            for (std::size_t n=0;n<count;++n)
                page[n]=static_cast<std::uint8_t>((77*page[3*n]+150*page[3*n+1]+29*page[3*n+2]+128)>>8);
            page.resize(count);
        }
        unsigned stride=raw_width*channels;
        const unsigned width=(full_width ? FSU101_BED_WIDTH : FSU101_LETTER_WIDTH)*dpi/1200;
        if (output_dpi<300) {
            page=reduce(page,dpi,height,channels,raw_width,width);
            stride=width*channels;
        }
        Image img{page.data()+size_t(leading_rows)*stride,width,height,stride,channels};
        return fsu_render(&request,img,&reply,&buffer,&capacity,&result)!=0;
    }
};
}

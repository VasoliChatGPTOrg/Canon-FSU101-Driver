#pragma once
#include "backend.h"
#include <algorithm>
#include <utility>

namespace fsu101 {
inline Frame binary_copy(const Frame& f,unsigned threshold)
{
    Frame out{f.width,f.height,f.dpi,FSU_BINARY,{}};
    const unsigned stride=fsu_stride(f.width,FSU_BINARY);
    out.pixels.resize(size_t(stride)*f.height);
    for (unsigned y=0;y<f.height;++y) {
        const auto* src=f.pixels.data()+size_t(y)*f.width*3;
        uint8_t* dst=out.pixels.data()+size_t(y)*stride;
        for (unsigned x=0;x<f.width;++x,src+=3)
            if ((77*src[0]+150*src[1]+29*src[2]+128)/256>=int(threshold))
                dst[x/8]|=uint8_t(0x80>>(x%8));
    }
    return out;
}
// These transformations run after the checked worker frame has arrived and
// before XFERREADY. DAT_IMAGEINFO and both transfer methods see the same page.
inline void prepare_output(Frame& frame, unsigned flags)
{
    if ((flags&FSU101_AUTO_COLOR) && frame.mode==FSU_RGB) {
        const size_t count=size_t(frame.width)*frame.height;
        // A cluster test rejects isolated CCD noise while retaining small colored stamps.
        unsigned hits=0;
        for (unsigned y=0;y<frame.height && hits<4;y+=2) {
            for (unsigned x=0;x+1<frame.width && hits<4;x+=2) {
                const auto* p=&frame.pixels[(size_t(y)*frame.width+x)*3];
                bool colored=true;
                for (unsigned j=0;j<2;++j,p+=3) {
                    auto [low,high]=std::minmax({p[0],p[1],p[2]});
                    colored=colored && high-low>32;
                }
                if (colored) ++hits;
            }
        }
        if (hits<4) {
            for (size_t i=0;i<count;++i) {
                const auto* p=frame.pixels.data()+i*3;
                frame.pixels[i]=static_cast<uint8_t>((77*p[0]+150*p[1]+29*p[2]+128)/256);
            }
            frame.pixels.resize(count);
            frame.mode=FSU_GRAY;
        }
    }
    const unsigned turn=(flags&FSU101_ROTATION_MASK)>>FSU101_ROTATION_SHIFT;
    if (!turn) return;
    const unsigned w=frame.width,h=frame.height, new_width=(turn%2) ? h : w, new_height=(turn%2) ? w : h;
    const unsigned stride=fsu_stride(w,frame.mode), new_stride=fsu_stride(new_width,frame.mode);
    std::vector<uint8_t> rotated(size_t(new_stride)*new_height);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        unsigned ox=turn==1 ? h-1-y : turn==2 ? w-1-x : y;
        unsigned oy=turn==1 ? x : turn==2 ? h-1-y : w-1-x;
        const uint8_t* row=frame.pixels.data()+size_t(y)*stride;
        uint8_t* out=rotated.data()+size_t(oy)*new_stride;
        if (frame.mode==FSU_RGB) std::copy_n(row+x*3,3,out+ox*3);
        else if (frame.mode==FSU_GRAY) out[ox]=row[x];
        else if (row[x/8] & (0x80>>(x%8))) out[ox/8]|=uint8_t(0x80>>(ox%8));
    }
    frame.width=new_width; frame.height=new_height; frame.pixels.swap(rotated);
}
}

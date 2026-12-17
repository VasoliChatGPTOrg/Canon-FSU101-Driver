#pragma once
#include "../src/native/reflective.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace fsu101::testing {
class OpticalFixture : public fsu101::ReflectiveUsb {
public:
    std::array<std::uint8_t,256> regs{};
    std::atomic_bool cancel{false};
    unsigned strobes=0, lock_travels=0, pages=0, dark=0, optical=0, stop=0, blocks=0, position=0;
    bool miss_mark=false, jam=false, stale_counter=false, broken_cover=false, interrupt=false, disconnected=false;
    std::uint64_t clock=1000;
    unsigned dpi=300, channels=1, rows=3301, lines=0, history_reads=0;
    bool held_stop=false, full_width=false, weak_initial=false;
    unsigned weak_columns=0, ambient_level=0, unlit_pages=0;
    bool fail_after_ambient=false, missed_origin=false;
    unsigned strip_count=734, origin_moves=0, origin_feed=0, decel_bytes=0;
    void counter(unsigned value) {
        regs[0x48]=value>>16; regs[0x49]=value>>8; regs[0x4a]=value&255;
    }
    OpticalFixture() { regs[0]=5;regs[0x41]=0x48;regs[0x40]=0x70;regs[0x45]=1; }
    unsigned vendor(fsu101::VendorControl s,std::span<std::uint8_t> data) override {
        if (s.type==0xc0 && s.request==0x0c && s.value==0x8a) {
            assert(data.size()==1 && !s.index);
            data[0]=held_stop ? 0x3c : 0x5c;
        } else if (s.type==0xc0 && s.value==0x8a) {
            // Physical Windows unit returned 0x15 during a stationary strip.
            data[0]=(regs[2]&0x10) ? 0x33 : 0x15;
        } else if (s.request==0x83) {
            for (unsigned n=0;n<data.size();n+=2) {
                auto r=data[n],v=data[n+1];regs[r]=v;
                if (r==0x0b && v==0x8c) regs[0x41]|=0x80;
                if (r==0x0d && v==0x10) ++stop;
                if (r==0x0f) {
                    ++strobes;
                    if (regs[2]==0x38 && regs[0x0d]==5 && regs[0x3e]==1 && regs[0x3f]==0xd4)
                        ++lock_travels;
                    if (regs[2]&0x10) {
                        if (regs[1]&1) regs[0x41]&=~8;
                        else if (regs[2]&4) regs[0x41]|=8;
                        else regs[0x41]&=~8;
                        if ((regs[2]&0x38)==0x18 && !(regs[1]&1)) {
                            position=stale_counter ? 0 : 557;
                            counter(position);
                        }
                        if (dpi==300 && channels==3 && regs[2]==0x3c && regs[0x80]==0x7c) {
                            ++origin_moves;
                            origin_feed=regs[0x6a]*8+regs[0x3f];
                            if (!missed_origin) counter(strip_count-2*origin_feed);
                            regs[0x41]&=~8; // page origin is not the home switch
                        }
                    }
                    regs[0x41]&=~0x40;
                    if (jam) regs[0x41]|=1;
                }
                if (r==0x01 && !(v&1) && pages && lines==rows) regs[0x41]|=8;
            }
        }
        return 0;
    }
    unsigned reg(std::uint8_t id,std::uint8_t& value) override {
        value=(id==0x40 && broken_cover) ? 0 : regs[id];
        return 0;
    }
    unsigned store(std::uint32_t address,std::span<const std::uint8_t> data) override {
        assert(address==0x01000a00 || address==0x01100000 || (address>=0x10000000 && address<=0x1000c000));
        if (address==0x10008000) decel_bytes=static_cast<unsigned>(data.size());
        assert(!data.empty());return 0;
    }
    unsigned fetch(std::uint32_t address,std::span<std::uint8_t> data) override {
        assert(address==0x10000000);
        if (disconnected) return 1167;
        if (data.size()==5400*350) {
            ++optical;
            std::fill(data.begin(),data.end(),240);
            if (!miss_mark) {
                for (unsigned y=145;y<160;++y) std::fill_n(data.begin()+y*5400+5304,32,0);
                for (unsigned y=201;y<212;++y) std::fill_n(data.begin()+y*5400,5400,0);
            }
            counter(1917);
        } else if (regs[0x26]==0 && (regs[0x27]==32 || regs[0x27]==56)) {
            const auto strip_stride=9*dpi*channels*2;
            assert(data.size()==strip_stride*32 || (channels==3 && data.size()==strip_stride*24));
            bool light=regs[3]&16;
            if (regs[2]&0x10) counter(strip_count);
            if (!light && data.size()==strip_stride*32) ++dark;
            for (unsigned i=0;i<data.size();i+=2) {
                const unsigned column=(i%strip_stride)/(2*channels);
                const bool weak=(weak_initial && !dark && light) || column < weak_columns;
                data[i]=0;
                data[i+1]=light ? (weak ? 0 : 220) : 8;
            }
        } else {
            unsigned width=(full_width ? 2556u : 2550u)*dpi/300, stride=width*channels;
            unsigned prime=channels==3 ? dpi/25 : 0;
            assert(256u*regs[0x26]+regs[0x27]==rows+prime);
            if (fail_after_ambient && unlit_pages && (regs[3]&16)) return 1167;
            if (lines==rows) {lines=0;blocks=0;}
            if (!blocks && prime && data.size()==prime*stride) {
                ++history_reads;
            } else {
                auto n=std::min(rows-lines,100u);
                assert(data.size()==stride*n);
                if (!blocks++) { ++pages; if (!(regs[3]&16)) ++unlit_pages; }
                lines+=n;
            }
            for (unsigned i=0;i<data.size();++i) {
                unsigned signal=(regs[3]&16) ? ((i%stride<100*channels) ? 32 : 201) : 8;
                if (i%stride<stride/2) signal+=ambient_level;
                data[i]=static_cast<std::uint8_t>(std::min(255u,signal));
            }
            if (interrupt) cancel=true;
        }
        return 0;
    }
    std::uint64_t now_ms() override { return clock; }
    void sleep_ms(unsigned ms) override {clock+=ms;}
};
}

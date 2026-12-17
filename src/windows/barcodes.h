#pragma once
#include "backend.h"
#include <twain.h>
#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace fsu101 {
struct Barcode { std::string text; unsigned type=0,x=0,y=0,rotation=0; };
namespace barcode {
struct Run { unsigned pos, width; };
constexpr char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-. $/+%*";
constexpr std::array<unsigned,44> code39_patterns{
    0x034,0x121,0x061,0x160,0x031,0x130,0x070,0x025,0x124,0x064,
    0x109,0x049,0x148,0x019,0x118,0x058,0x00d,0x10c,0x04c,0x01c,
    0x103,0x043,0x142,0x013,0x112,0x052,0x007,0x106,0x046,0x016,
    0x181,0x0c1,0x1c0,0x091,0x190,0x0d0,0x085,0x184,0x0c4,0x0a8,0x0a2,0x08a,0x02a,0x094
};
inline char symbol(const Run* runs)
{
    std::array<unsigned,9> sizes{};
    for (unsigned i=0;i<9;++i) sizes[i]=runs[i].width;
    std::sort(sizes.begin(),sizes.end());
    if (sizes[5]*3>sizes[6]*2 || sizes[8]>sizes[0]*5) return 0;
    unsigned bits=0;
    for (unsigned i=0;i<9;++i) bits=2*bits+(runs[i].width>=sizes[6]);
    auto it=std::find(code39_patterns.begin(),code39_patterns.end(),bits);
    return it==code39_patterns.end() ? 0 : alphabet[it-code39_patterns.begin()];
}
inline Barcode read39(const std::vector<Run>& runs,size_t i)
{
    if (i+9>=runs.size() || runs[i-1].width<5*runs[i].width || symbol(&runs[i])!='*') return {};
    std::string text;
    for (i+=10;i+9<runs.size() && text.size()<=100;i+=10) {
        char c=symbol(&runs[i]);
        if (c=='*' && !text.empty() && runs[i+9].width>=5*runs[i].width) return {text,TWBT_3OF9};
        if (!c || c=='*') break;
        text.push_back(c);
    }
    return {};
}

inline Barcode retail(const std::vector<Run>& runs,size_t start,unsigned digits)
{
    const unsigned total=digits==8 ? 43 : 59;
    if (start+total>=runs.size()) return {};
    const unsigned width=runs[start+total].pos-runs[start].pos, modules=digits==8 ? 67 : 95;
    if (width<modules || runs[start-1].width*modules<width*5 ||
        runs[start+total].width*modules<width*5) return {};
    auto measure=[&](size_t n) {return (runs[n].width*modules+width/2)/width;};
    auto guard=[&](size_t n,unsigned len) {for (unsigned j=0;j<len;++j) if (measure(n+j)!=1) return false; return true;};
    if (!guard(start,3) || !guard(start+total-3,3)) return {};
    constexpr std::array<unsigned,10> widths{3211,2221,2122,1411,1132,1231,1114,1312,1213,3112};
    constexpr std::array<unsigned,10> parity{0,11,13,14,19,25,28,21,22,26};
    unsigned half=digits==8 ? 4 : 6, pattern=0;
    std::string value;
    size_t i=start+3;
    for (unsigned d=0;d<2*half;++d,i+=4) {
        if (d==half) { if (!guard(i,5)) return {}; i+=5; }
        unsigned direct=0,rev=0;
        for (unsigned j=0;j<4;++j) {
            direct=direct*10+measure(i+j); rev=rev*10+measure(i+3-j);
        }
        auto it=std::find(widths.begin(),widths.end(),direct);
        if (d<half) pattern*=2;
        if (it==widths.end() && digits==13 && d<half) {
            it=std::find(widths.begin(),widths.end(),rev); ++pattern;
        }
        if (it==widths.end()) return {};
        value.push_back(char('0'+(it-widths.begin())));
    }
    if (digits==13) {
        auto it=std::find(parity.begin(),parity.end(),pattern);
        if (it==parity.end()) return {};
        value.insert(value.begin(),char('0'+(it-parity.begin())));
    }
    unsigned sum=0;
    for (unsigned d=0;d<digits;++d) sum+=(value[digits-1-d]-'0')*(d%2 ? 3 : 1);
    if (sum%10) return {};
    if (digits==13 && value.front()=='0') return {value.substr(1),TWBT_UPCA};
    return {value,static_cast<unsigned>(digits==8 ? TWBT_EAN8 : TWBT_EAN13)};
}
}
inline std::vector<Barcode> detect_barcodes(const Frame& f,const std::atomic_bool& cancelled)
{
    struct Hit { Barcode code; unsigned last,reads; };
    std::vector<Hit> hits;
    const unsigned step=std::max(1u,f.dpi/32);
    for (unsigned rotation=0;rotation<4;++rotation) {
        bool vertical=rotation%2;
        unsigned length=vertical ? f.height : f.width, lines=vertical ? f.width : f.height;
        std::vector<uint8_t> line(length);
        std::vector<barcode::Run> runs;
        for (unsigned v=0;v<lines;v+=step) {
            if (cancelled) return {};
            for (unsigned u=0;u<length;++u) {
                unsigned pos=rotation>=2 ? length-1-u : u;
                unsigned x=vertical ? v : pos, y=vertical ? pos : v;
                const auto* p=f.pixels.data()+size_t(y)*fsu_stride(f.width,f.mode);
                line[u]=f.mode==FSU_RGB ? uint8_t((77*p[3*x]+150*p[3*x+1]+29*p[3*x+2])/256) :
                        f.mode==FSU_GRAY ? p[x] : (p[x/8]&(0x80>>(x%8))) ? 255 : 0;
            }
            auto [lo,hi]=std::minmax_element(line.begin(),line.end());
            if (*hi-*lo<55) continue;
            unsigned threshold=(*lo+*hi)/2;
            runs.clear(); runs.push_back({0,0}); bool dark=false;
            for (unsigned u=0;u<length;++u) {
                if ((line[u]<threshold)!=dark) {dark=!dark;runs.push_back({u,0});}
                ++runs.back().width;
            }
            for (size_t j=1;j+9<runs.size();j+=2) {
                Barcode found=barcode::read39(runs,j);
                if (found.text.empty()) found=barcode::retail(runs,j,13);
                if (found.text.empty()) found=barcode::retail(runs,j,8);
                if (found.text.empty()) continue;
                unsigned pos=rotation>=2 ? length-1-runs[j].pos : runs[j].pos;
                found.rotation=rotation; found.x=vertical ? v : pos;found.y=vertical ? pos : v;
                auto it=std::find_if(hits.begin(),hits.end(),[&](const Hit& hit) {
                    return hit.code.rotation==rotation && hit.code.text==found.text && v-hit.last<=step*3 &&
                        std::abs(int(vertical ? hit.code.y : hit.code.x)-int(pos))<=int(step*3);
                });
                if (it!=hits.end()) { if (it->last!=v) ++it->reads; it->last=v; }
                else if (hits.size()<256) hits.push_back({std::move(found),v,1});
            }
        }
    }
    std::vector<Barcode> result;
    for (auto& hit:hits) if (hit.reads>=2) result.push_back(std::move(hit.code));
    return result;
}
}

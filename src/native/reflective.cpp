#include "reflective.h"
#include "home-origin.h"
#include "reflective-profile.h"
#include "gray300-profile.h"
#include "calibration.h"
#include "ccd-modes.h"
#include "pixels.h"
#include "buttons.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace fsu101 {
namespace {
constexpr unsigned bad_data = 13, not_ready = 21, timed_out = 1460, cancelled_io = 1223;
constexpr unsigned strip_rows = 32;
constexpr std::uint32_t fifo = 0x10000000;

void check(unsigned error) { if (error) throw error; }

class Acquisition {
public:
    ReflectiveUsb& usb;
    const std::atomic_bool& cancel;
    const CcdMode& mode;
    const unsigned sensor_width, page_width;
    const bool open_cover_mode=false;
    int initial_cover=-1;
    bool strip_ready=false;
    bool scan_from_home=false;
    bool rgb300() const { return mode.channels==3 && mode.dpi==300; }
    bool gray300() const { return mode.channels==1 && mode.dpi==300; }
    unsigned gpio() const { return mode.channels==3 || mode.dpi==1200 ? 0x65 : 0x45; }

    const char* stage = "USB status";
    bool touched = false;
    void progress(const char* name) {
        stage=name;
        usb.measurement(stage,mode.dpi,mode.channels);
    }

    std::uint64_t next_button_poll=0;
    void checkpoint() {
        if (cancel.load()) throw cancelled_io;
        if (touched && usb.now_ms()>=next_button_poll) {
            std::uint8_t raw=0;
            check(read_buttons([&](auto setup,auto b){return usb.vendor(setup,b);},raw));
            next_button_poll=usb.now_ms()+100;
            if (button_state(raw)==Button::stop) throw cancelled_io;
        }
    }
    std::uint8_t read(unsigned id) {
        std::uint8_t value = 0;
        check(usb.reg(static_cast<std::uint8_t>(id), value));
        return value;
    }
    void regs(std::span<const std::uint16_t> words) {
        std::array<std::uint8_t,64> data{};
        while (!words.empty()) {
            auto block = words.first(std::min<std::size_t>(words.size(),32));
            for (std::size_t i=0; i<block.size(); ++i) {
                data[2*i] = static_cast<std::uint8_t>(block[i] >> 8);
                data[2*i+1] = static_cast<std::uint8_t>(block[i]);
            }
            check(usb.vendor({0x40,0x83,0x83,0}, std::span(data).first(block.size()*2)));
            words = words.subspan(block.size());
        }
    }
    void write(std::initializer_list<std::uint16_t> words) { regs(words); }
    void set(unsigned r, unsigned v) { write({static_cast<std::uint16_t>((r<<8)|v)}); }
    void extended(unsigned index, std::uint8_t data) {
        check(usb.vendor({0x40,0x8c,0x8c,static_cast<std::uint16_t>(index)}, {&data,1}));
    }
    void cover() {
        checkpoint();
        const auto sensors=read(0x40);
        if (open_cover_mode) {
            // GL846 R40: COVERSNR may be low for this explicitly selected reflective
            // mode. Reject a lost controller signature, a jam, or a change of lid
            // position between optical measurements. Motor/home checks still apply.
            const int lid=(sensors&0x20)!=0;
            if (!valid_cover(sensors,initial_cover<0 ? lid : initial_cover)) {
                usb.measurement("Unstable open-cover sensor state",sensors,initial_cover<0 ? 0u : unsigned(initial_cover));
                throw not_ready;
            }
            initial_cover=lid;
        } else if (!(sensors & 0x20)) {
            usb.measurement("Cover signal missing (sensors, expected mask)",sensors,0x20);
            throw not_ready;
        }
    }
    void idle() {
        cover();
        if (read(0x41) & 1) throw 170u;
    }
    void wait_idle(unsigned timeout=4000) {
        auto end = usb.now_ms()+timeout;
        for (;;) {
            cover();
            if (!(read(0x41) & 1)) return;
            if (usb.now_ms() >= end) throw timed_out;
            usb.sleep_ms(4);
        }
    }
    void wait_home_sensor(bool home, unsigned timeout=4000) {
        const auto end=usb.now_ms()+timeout;
        for (;;) {
            cover();
            const auto status=read(0x41);
            if (!(status&1) && bool(status&8)==home) return;
            if (usb.now_ms()>=end) {
                usb.measurement("Motor status and expected home bit",status,home ? 8 : 0);
                throw timed_out;
            }
            usb.sleep_ms(5);
        }
    }
    void strobe() {
        cover();
        write({0x0fff});
        usb.sleep_ms(5); // allow the motor/status latch to see the action edge
    }
    void lamp(bool on) {
        auto flags=read(3);
        auto port = read(0x6c) & ~2u;
        set(0x6c,port);
        if (on) {
            set(0x6c,port|2);
            set(3,flags & 0x7f);
            set(3,flags | 0x80);
        }
        set(3,on ? (flags|0x90) : ((flags|0x80)&~0x10));
        usb.sleep_ms(on ? 60 : 20);
    }
    void latch(unsigned port) { set(0xa6,port|2); set(0xa6,port); write({0x9f00}); }
    void data_start(bool motor) {
        std::array<std::uint8_t,4> query{0,10,0,1}, reply{};
        check(usb.vendor({0x40,0x8b,0x8b,6},query));
        check(usb.vendor({0xc0,4,0x8a,5},reply));
        // APB address 0x01000a00 is the motor-phase window. Its live value
        // changes with carriage position, including during stationary sampling.
        // Readiness is established by cover, motor, FIFO and transfer status.
        usb.measurement("Motor phase sample and motion request",reply[0],motor);
        write({0x6bf2});
        set(0x0d,motor ? 0x15 : 0x11);
        strobe();
        write({0x6b72});
    }
    void await_fifo(bool streaming) {
        const auto deadline=usb.now_ms()+5000;
        if (streaming) {
            check(wait_page_data([&](unsigned r, auto& v){checkpoint(); return usb.reg(r,v);},
                [&](){if (usb.now_ms()>=deadline) return timed_out; usb.sleep_ms(3); return 0u;},initial_cover));
        } else {
            while (read(0x41)&0x40) {
                cover();
                if (usb.now_ms()>=deadline) throw timed_out;
                usb.sleep_ms(2);
            }
        }
    }
    void halt_optics(unsigned port) {
        write({0x0a00}); set(0xa6,port); write({0x0140,0x0560});
        wait_idle();
    }
    void ramp(Ramp300 kind, std::uint32_t bank, bool short_table=false) {
        idle();
        std::array<std::uint8_t,2040> bytes{};
        make_ramp300(kind,bytes);
        check(usb.store(fifo+bank,std::span(bytes).first(short_table ? 510 : bytes.size())));
    }
    void banks(Ramp300 scan, Ramp300 travel,unsigned port, bool legal_gray=false) {
        latch(port);
        for (unsigned bank : {0u,0x8000u,0x4000u}) ramp(scan,bank,legal_gray && bank==0x8000);
        ramp(travel,0xc000);
    }
    void phases(bool quarter, bool pad=false) {
        auto data=phase_table300(quarter);
        check(usb.store(0x01000a00,data));
        if (pad) {
            std::array<std::uint8_t,4> zero{};
            check(usb.store(0x01100000,zero));
        }
    }
    void frontend(unsigned reg, unsigned value) {
        set(0x51,reg); write({0x3a00}); set(0x3b,value);
    }
    void frontend_base(bool reference) {
        frontend(0,reference ? 0x78 : 0x58);
        frontend(1,reference ? 0xf0 : 0x90);
        for (unsigned r=2;r<8;++r) frontend(r,0);
        extended(0x10,0x0e); extended(0x13,0x0e); write({0x0b8b});
    }
    void start_controller() {
        progress("controller initialization");
        checkpoint();
        if (read(0x41)&1) throw 170u;
        usb.measurement("Initial controller status and sensors",read(0x41),read(0x40));
        touched=true; usb.acquisition_started();
        // Enter scanner mode, then initialize the reflective sensor and its SDRAM.
        std::array<std::uint8_t,2> mode{1,0}, clock{0x8b,9};
        check(usb.vendor({0x40,0x8c,0x8c,0x1c},mode));
        check(usb.vendor({0x40,0x8c,0x8c,0x17},clock));
        write({0x0d02,0x0840,0x0210,0x0860,0xbb00,0xbc0f});
        phases(true,true);
        extended(0x0f,0x11);
        regs(reflective::controller_power);
        extended(0x10,0x0e); extended(0x13,0x0e); write({0x0b8c});
        usb.measurement("Controller register 0 and USB product ID",read(0),0x162e);
        write({0xa613,0xa611});
        regs(reflective::sensor_base);
        frontend_base(true);
        write({0xa665,0xa667,0xa665,0xd00a,0xd11b});
        progress("initial cover and motor sensors");
        const auto end=usb.now_ms()+500;
        while (!open_cover_mode && !(read(0x40) & 0x20) && usb.now_ms()<end) {
            if (cancel.load()) throw cancelled_io;
            usb.sleep_ms(10);
        }
        idle();
    }
    FsuEdge reference_mark(bool reuse_parked_home) {
        progress("carriage lock and home sensors");
        regs(reflective::sensor_reference);
        frontend_base(true);
        write({0xb800,0xbe07,0xa644});
        const auto status=read(0x41);
        // Warm monochrome scans have already returned to Home in this
        // session. Require live Home, power and idle before reusing it.
        const bool verified_home=reuse_parked_home && (status&0x89)==0x88;
        if (!(status&8)) {
            progress("recovering initial home position");
            // A previous interrupted scan may have left the head off the switch.
            // The measured reverse seek stops at the home sensor. Verify idle
            // and home before permitting any forward movement.
            ramp(Ramp300::edge_travel,0xc000);
            set(0x0d,5); regs(reflective::seek_home);
            strobe(); wait_home_sensor(true,7000);
        }
        if (verified_home) {
            progress("Warm scan: home verified without lock travel");
        } else {
            progress("leaving home for lock check");
            ramp(Ramp300::edge_travel,0xc000);
            regs(reflective::travel_out);
            strobe(); wait_home_sensor(false);
            progress("return from lock check");
            set(0xa6,0x44); ramp(Ramp300::edge_travel,0xc000);
            regs(reflective::seek_home);
            strobe(); wait_home_sensor(true);
        }
        progress("optical reference");
        lamp(true);
        banks(Ramp300::edge_acquisition,Ramp300::edge_return,0x45);
        regs(reflective::reference_memory);
        write({0x0210,0x0860}); phases(true);
        regs(reflective::reference_scan);
        for (unsigned r=2;r<5;++r) frontend(r,20);
        std::vector<std::uint8_t> bytes(FSU_EDGE_WIDTH*FSU_EDGE_HEIGHT);
        data_start(true); await_fifo(true);
        check(usb.fetch(fifo,bytes));
        halt_optics(0x45);
        FsuEdge edge{};
        progress("optical reference mark detection");
        if (!fsu_find_edge(bytes.data(),bytes.size(),&edge)) throw bad_data;
        usb.measurement("Optical mark (x, y)",edge.x,edge.y);
        return edge;
    }
    unsigned step_count() { // Read latched counter only after motion has stopped.
        unsigned high=read(0x48), middle=read(0x49);
        return ((high&31)<<16)|(middle<<8)|read(0x4a);
    }
    void position_strip(const FsuEdge& edge) {
        progress("white reference position");
        int target=static_cast<int>(4*edge.y)-244;
        int position=static_cast<int>(step_count());
        // Reference-frame travel is confined to the calibration strip. Reject
        // stale/wrapped counters before programming feed length or direction.
        usb.measurement("Shading position (current, target)",position,target);
        if (target<200 || target>1152 || position<0 || position>3072) throw bad_data;
        unsigned half_steps=static_cast<unsigned>(std::abs(target-position))/2;
        if (half_steps<2) return;
        unsigned ramp_entries=(half_steps-1)/8;
        if (ramp_entries>254) throw bad_data;
        ramp(Ramp300::edge_travel,0xc000);
        regs(reflective::shading_position);
        set(0x02,target<position ? 0x1c : 0x18);
        set(0x3f,half_steps-8*ramp_entries); set(0x6a,ramp_entries);
        strobe(); wait_idle();
        int reached=static_cast<int>(step_count());
        usb.measurement("Shading position (reached, target)",reached,target);
        if (std::abs(reached-target)>8) throw not_ready;
    }
    std::vector<std::uint16_t> strip(bool illuminated, bool traverse) {
        lamp(illuminated);
        if (traverse) {
            banks(mode.shading,mode.shading_return,gpio());
        } else {
            latch(gpio()); idle();
            auto timing=constant_period300(mode.constant_period);
            check(usb.store(fifo,timing));
        }
        if (gray300()) regs(reflective::gray_memory); else regs(reflective::reference_memory);
        if (traverse) {
            write({0x0210,0x0860}); phases(true); regs(reflective::white_strip); regs(mode.white);
        } else {
            write({0x0240,0x0840}); regs(reflective::stationary_strip); regs(mode.stationary);
        }
        const unsigned samples_per_row=sensor_width*mode.channels;
        const unsigned end=mode.strip_start+sensor_width/mode.sample_scale;
        set(0x30,0); set(0x31,mode.strip_start); set(0x32,end>>8); set(0x33,end&255);
        const unsigned discard=mode.channels==3 ? 24 : 0;
        set(0x27,strip_rows+discard);
        std::vector<std::uint8_t> bytes(samples_per_row*strip_rows*2);
        data_start(traverse); await_fifo(traverse);
        if (discard) check(usb.fetch(fifo,std::span(bytes).first(samples_per_row*discard*2)));
        check(usb.fetch(fifo,bytes));
        halt_optics(gpio());
        std::vector<std::uint16_t> levels(samples_per_row);
        for (unsigned x=0; x<samples_per_row; ++x) {
            std::array<std::uint16_t,strip_rows> samples{};
            for (unsigned y=0; y<strip_rows; ++y) {
                auto i=2*(y*samples_per_row+x);
                samples[y]=static_cast<std::uint16_t>(bytes[i] | (bytes[i+1]<<8));
            }
            std::nth_element(samples.begin(),samples.begin()+strip_rows/2,samples.end());
            levels[x]=samples[strip_rows/2];
        }
        return levels;
    }
    FsuEdge prepare_strip(bool reuse_parked_home=false) {
        start_controller();
        auto edge=reference_mark(reuse_parked_home);
        position_strip(edge);
        regs(reflective::sensor_gray); regs(mode.sensor); frontend_base(!gray300());
        for (unsigned r=5;r<8;++r) frontend(r,64);
        return edge;
    }
    unsigned first_page_pixel(const FsuEdge& edge) const {
        unsigned first;
        if (mode.dpi==1200) first=26+2*edge.x;
        else if (gray300()) first=42+edge.x/2;
        else if (mode.dpi==600 && mode.channels==3) first=28+edge.x;
        else first=29+edge.x/2;
        const unsigned letter_width=17*mode.dpi/2;
        return first-(page_width-letter_width)/mode.sample_scale;
    }
    void calibrate(ReflectiveCalibration& cal,const FsuEdge& edge) {
        cal.first_pixel=first_page_pixel(edge);
        if (cal.first_pixel<mode.strip_start) throw bad_data;
        const auto offset=(cal.first_pixel-mode.strip_start)*mode.sample_scale;
        if (offset+page_width>sensor_width) throw bad_data;
        progress("analog gain");
        auto initial=strip(true,false);
        std::vector<std::uint16_t> channel(page_width);
        for (unsigned c=0;c<mode.channels;++c) {
            for (unsigned x=0;x<page_width;++x) channel[x]=initial[(offset+x)*mode.channels+c];
            auto middle=channel.begin()+page_width/2;
            std::nth_element(channel.begin(),middle,channel.end());
            std::uint8_t gain=0;
            if (!fsu_afe_gain(0,*middle,0xf000,&gain)) throw bad_data;
            cal.gains[c]=gain;
            usb.measurement("White median and analog gain",*middle,gain);
            if (mode.channels==1) for (unsigned r=2;r<5;++r) frontend(r,gain);
            else frontend(2+c,gain);
        }
        progress("dark and white calibration");
        auto dark=strip(false,false), light=strip(true,true);
        const unsigned stride=page_width*mode.channels;
        cal.dark.resize(stride); cal.white.resize(stride);
        for (unsigned c=0; c<mode.channels; ++c) {
            unsigned usable=0;
            for (unsigned x=0; x<page_width; ++x) {
                const unsigned k=x*mode.channels+c, i=offset*mode.channels+k;
                if (unsigned(light[i])>=unsigned(dark[i])+2048) {
                    cal.dark[k]=dark[i]; cal.white[k]=light[i];
                    ++usable;
                } else {
                    // A weak column cannot provide a reliable divisor. Apply
                    // unity correction to it and retain the other measurements.
                    cal.dark[k]=0; cal.white[k]=65535;
                }
            }
            if (usable<page_width)
                usb.measurement("Weak shading columns (channel, count)",c,page_width-usable);
            if (usable<=page_width/2) throw bad_data;
        }
        cal.dpi=mode.dpi; cal.channels=mode.channels;
        strip_ready=true;
    }
    void position_rgb300() {
        // The reverse feed is relative to the end of the moving white strip.
        // Reference sweeps group four counter ticks and leave 168..171 at
        // the page origin. A fixed feed from the model's 1917 is incorrect.
        const unsigned current=step_count();
        usb.measurement("RGB strip counter and target",current,168);
        // Only allow a short reverse move from a plausible strip position.
        // Reject a stale optical reference (1917), zero or a wrapped counter.
        if (current<512 || current>1536) throw bad_data;
        const unsigned half_steps=(current/4-42)*2;
        const unsigned entries=(half_steps-1)/8;
        set(0x3f,half_steps-8*entries); set(0x6a,entries);
        strobe(); wait_idle();
        // This origin may be past the home switch. The end of the page
        // still requires a confirmed return home before any further pass.
        const unsigned reached=step_count();
        const unsigned target=current-2*half_steps;
        usb.measurement("RGB page counter (reached, target)",reached,target);
        if (reached+8<target || reached>target+8) throw not_ready;
    }
    void read_page(ReflectiveCalibration& cal,std::vector<std::uint8_t>& pixels,unsigned page_rows,
                   bool illuminated,bool subtract_reference) {
        if (mode.dpi==300 && !strip_ready && !scan_from_home) {
            // A warm 300 dpi grayscale pass from auto-home was 47 rows
            // late on a physical unit. Use the same optical reference and
            // strip approach as a cold pass. Reuse shading only at its origin.
            const auto edge=prepare_strip(gray300() && !open_cover_mode && cal.valid);
            if (first_page_pixel(edge)!=cal.first_pixel) {
                cal.valid=false;
                calibrate(cal,edge);
                cal.acquired=usb.now_ms();
                cal.valid=true;
            } else {
                for (unsigned c=0;c<3;++c) frontend(2+c,cal.gains[gray300() ? 0 : c]);
                strip(true,true);
            }
        }
        strip_ready=false;
        progress("page positioning");
        idle(); touched=true;
        lamp(illuminated);
        ramp(mode.home,0xc000);
        regs(reflective::page_home); regs(mode.home_settings);
        if (rgb300()) position_rgb300();
        else { strobe(); wait_home_sensor(true); }
        progress(illuminated ? "page acquisition" : "ambient reference (lamp off)");
        // The Legal 300 gray profile shortens only the deceleration bank.
        const bool legal_gray=gray300() && page_rows==14*mode.dpi+1;
        banks(mode.scan,mode.scan_return,gpio(),legal_gray);
        if (gray300()) regs(reflective::gray_memory); else regs(reflective::reference_memory);
        write({0x0230,0x0860}); phases(mode.quarter_step);
        auto first=cal.first_pixel, end=first+page_width/mode.sample_scale;
        set(0x30,first>>8); set(0x31,first&255); set(0x32,end>>8); set(0x33,end&255);
        regs(reflective::gray_page); regs(mode.page);
        if (page_width!=17*mode.dpi/2) {
            const unsigned maxwd=mode.dpi==1200 ? (mode.channels==3 ? 0x1edb : 0x1833) :
                                 mode.dpi==600 ? 0x19dd : (mode.channels==3 ? 0x175e : 0xd5);
            set(0x35,0); set(0x36,maxwd>>8); set(0x37,maxwd&255);
        }
        if (legal_gray) set(0x69,0x24);
        const unsigned history_rows=mode.channels==3 ? mode.dpi/25 : 0;
        const unsigned sensor_rows=page_rows+history_rows;
        usb.measurement("Programmed scan length (page rows, optical dpi)",page_rows,mode.dpi);
        const auto pass_start=usb.now_ms();
        set(0x26,sensor_rows>>8); set(0x27,sensor_rows&255);
        write({0x0141,0x0560}); // host applies fresh flat-field and gamma to linear samples
        const unsigned stride=page_width*mode.channels;
        pixels.resize(stride*page_rows);
        if (!illuminated) lamp(false); // Apply after all mode-specific page registers.
        data_start(true); await_fifo(true);
        std::vector<std::uint8_t> lit_block;
        if (subtract_reference) lit_block.resize(100*stride);
        const unsigned history=history_rows*stride;
        std::vector<std::uint8_t> window;
        if (history) {
            window.resize(history+100*stride);
            check(usb.fetch(fifo,std::span(window).first(history)));
        }
        check(collect_gray_rows(pixels,stride,[&](auto block) -> unsigned {
            cover();
            auto output=subtract_reference ? std::span(lit_block).first(block.size()) : block;
            if (!history) check(usb.fetch(fifo,output));
            else {
                auto raw=std::span(window).first(history+block.size());
                check(usb.fetch(fifo,raw.subspan(history)));
                if (!fsu_align_rgb24(raw.data(),raw.size(),page_width,mode.dpi,output.data(),output.size())) return bad_data;
                std::memmove(window.data(),window.data()+block.size(),history);
            }
            if (subtract_reference) {
                // The two passes have identical CCD order and alignment. Remove only
                // the excess over the calibrated dark offset. Flat-field follows once.
                for (size_t start=0;start<block.size();start+=stride) {
                    for (unsigned x=0;x<page_width;++x) for (unsigned c=0;c<mode.channels;++c) {
                        const unsigned k=(history ? page_width-1-x : x)*mode.channels+c;
                        const size_t j=start+x*mode.channels+c;
                        int ambient=std::max(0,int(block[j])-int((cal.dark[k]+128u)/257u));
                        block[j]=static_cast<std::uint8_t>(std::max(0,int(output[j])-ambient));
                    }
                }
            }
            return 0;
        },[&](){return cancel.load();}));
        usb.measurement("Image read duration (milliseconds, page rows)",static_cast<unsigned>(usb.now_ms()-pass_start),page_rows);
        progress("return home");
        set(0x6c,read(0x6c)&~2u); write({0x0383}); set(0x6d,read(0x6d)); write({0x7e00,0x0140,0x0a00});
        set(0xa6,gpio()); write({0x0140,0x0560});
        wait_home_sensor(true,7000);
    }
    void scan(ReflectiveCalibration& cal,unsigned gamma,std::vector<std::uint8_t>& pixels,unsigned page_rows,bool ambient) {
        if (ambient) read_page(cal,pixels,page_rows,false,false);
        read_page(cal,pixels,page_rows,true,ambient);
        const unsigned stride=page_width*mode.channels;
        const bool history=mode.channels==3;
        progress("image correction");
        std::array<std::uint8_t,4096> tone{};
        for (unsigned i=0;i<tone.size();++i)
            tone[i]=static_cast<std::uint8_t>(std::lround(255*std::pow(i/4095.0,100.0/gamma)));
        for (unsigned y=0;y<page_rows;++y) {
            checkpoint();
            auto* row=pixels.data()+y*stride;
            for (unsigned x=0;x<page_width;++x) {
                // RGB alignment already mirrored the row. Calibration uses sensor order.
                unsigned sensor_x=history ? page_width-1-x : x;
                for (unsigned c=0;c<mode.channels;++c) {
                    unsigned k=sensor_x*mode.channels+c, j=x*mode.channels+c;
                    int signal=std::max(0,int(row[j])*257-int(cal.dark[k]));
                    int level=std::min(4095,signal*4095/(cal.white[k]-cal.dark[k]));
                    row[j]=tone[level];
                }
            }
            if (!history) std::reverse(row,row+page_width);
        }
    }
    void stop_after_failure() noexcept {
        if (!touched) return;
        // FULLSTP then disable the scan path. Do not issue a blind return-home move.
        std::array<std::uint8_t,6> stop{0x0d,0x10,0x01,0x40,0x02,0x40};
        usb.vendor({0x40,0x83,0x83,0},stop);
    }
};
}
// Disable illumination and CCD exposure using the reference driver's shutdown
// sequence. Poll the motor before touching sensor clocks. Never strobe motion.
unsigned enter_optical_standby(ReflectiveUsb& usb)
{
    auto set = [&](unsigned reg,unsigned value) {
        std::array<std::uint8_t,2> pair{static_cast<std::uint8_t>(reg),static_cast<std::uint8_t>(value)};
        check(usb.vendor({0x40,0x83,0x83,0},pair));
    };
    auto clear_bits = [&](unsigned reg,unsigned mask) {
        std::uint8_t value=0;
        check(usb.reg(reg,value));
        set(reg,value & ~mask);
    };
    try {
        clear_bits(0x6c,2);
        clear_bits(3,0x10);
        const auto end=usb.now_ms()+3000;
        for (;;) {
            std::uint8_t status=0;
            check(usb.reg(0x41,status));
            if (!(status & 5)) break;
            if (usb.now_ms()>=end) return timed_out;
            usb.sleep_ms(25);
        }
        clear_bits(0x02,0x10); // disable motor drive only after the motor has stopped
        for (unsigned r=0x70;r<=0x7c;++r) set(r,0);
        for (auto [reg,mask] : {std::pair{0x16,0x80},{0x18,0x10},{0x1c,0x20}})
            clear_bits(reg,mask);
        return 0;
    } catch (unsigned error) { return error; }
}
ScanFault scan_reflective(ReflectiveUsb& usb, ReflectiveCalibration& cal,unsigned gamma,
                          const std::atomic_bool& cancelled,std::vector<std::uint8_t>& pixels,unsigned rows,unsigned dpi,unsigned channels,bool full_width, bool ambient, bool home_trial)
{
    const auto& mode=ccd_mode(dpi,channels);
    const unsigned width=(full_width ? 2556u : 2550u)*mode.dpi/300;
    Acquisition capture{usb,cancelled,mode,9*mode.dpi,width,ambient};
    pixels.clear();
    try {
        const bool short_crop=mode.dpi==300 && mode.channels==1 && !full_width && !ambient &&
            rows>=verified_short_extent/4+1 && rows<=short_max_extent/4+1;
        if ((dpi!=300 && dpi!=600 && dpi!=1200) || (channels!=1 && channels!=3) || gamma<50 || gamma>300 ||
            (rows!=11*dpi+1 && rows!=3508*dpi/300 && (ambient || rows!=14*dpi+1) && !short_crop)) throw 87u;
        // The 600 dpi monochrome path returns 5,110 samples at maximum bed
        // width. The worker uses the 5,112-sample RGB profile for this request.
        if (full_width && dpi==600 && channels==1) throw 87u;
        if (cal.valid) {
            capture.cover();
            const auto status=capture.read(0x41);
            if (status&1) throw 170u;
            // The Linux power-on check invalidates shading when PWRBIT is
            // clear. A carriage off home also needs the cold positioning path.
            if ((status & 0x88)!=0x88) cal.valid=false;
        }
        if (!cal.valid || cal.dark.size()!=width*channels || cal.dpi!=dpi || cal.channels!=channels || usb.now_ms()-cal.acquired>=idle_timeout_ms) {
            cal.valid=false;
            capture.calibrate(cal,capture.prepare_strip());
            cal.acquired=usb.now_ms(); cal.valid=true;
        } else if (home_trial && dpi==300 && channels==1 && gamma==110 && !full_width && !ambient) {
            capture.scan_from_home=true;
        }
        capture.scan(cal,gamma,pixels,rows,ambient);
        unsigned leading_rows=0;
        if (capture.scan_from_home) {
            leading_rows=home_origin_rows(pixels);
            usb.measurement("Home trial band (discard rows, guard)",leading_rows,home_origin_guard_rows);
        }
        return {"complete",0,capture.scan_from_home,leading_rows};
    } catch (unsigned code) {
        capture.stop_after_failure();
        cal.valid=false; pixels.clear(); return {capture.stage,code};
    } catch (...) {
        capture.stop_after_failure(); cal.valid=false; pixels.clear(); throw;
    }
}
}

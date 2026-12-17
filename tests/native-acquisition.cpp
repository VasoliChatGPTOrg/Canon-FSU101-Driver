#include "optical-fixture.h"
#include "../src/native/page-plan.h"
using Device = fsu101::testing::OpticalFixture;
int main() {
    {
        constexpr unsigned width=2550;
        std::vector<std::uint8_t> frame(fsu101::home_origin_guard_rows*width,245);
        assert(fsu101::home_origin_rows(frame)==0);
        for (unsigned y=8;y<28;++y)
            std::fill_n(frame.begin()+y*width+400,1778,10);
        assert(fsu101::home_origin_rows(frame)==49);
        for (unsigned y=8;y<28;++y)
            std::fill_n(frame.begin()+y*width+2180,370,10);
        assert(fsu101::home_origin_rows(frame)==0);
    }
    {
        Device home;
        fsu101::ReflectiveCalibration fresh;
        std::vector<std::uint8_t> page;
        auto read=[&](bool trial) {
            return fsu101::scan_reflective(home,fresh,110,home.cancel,page,3301,300,1,false,false,trial);
        };
        auto cold=read(true);
        assert(!cold.error && !cold.from_home && home.optical==1);
        auto warm=read(true);
        assert(!warm.error && warm.from_home && !warm.leading_rows && home.optical==1 && home.pages==2);
        auto fallback=read(false);
        assert(!fallback.error && !fallback.from_home && home.optical==2 && home.pages==3);
        FsuRequest crop=fsu_request(300);
        assert(!fsu101::PagePlan(crop).fits_home_alignment(crop,fsu101::HomeAlignment::trial));
        crop.height-=fsu101::home_origin_guard_rows*4;
        assert(fsu101::PagePlan(crop).fits_home_alignment(crop,fsu101::HomeAlignment::verified));
        assert(!fsu101::PagePlan(crop).fits_home_alignment(crop,fsu101::HomeAlignment::disabled));
        crop.height=13500;
        assert(!fsu101::PagePlan(crop).fits_home_alignment(crop,fsu101::HomeAlignment::verified));
        assert(fsu101::PagePlan(crop).fits_home_alignment(crop,fsu101::HomeAlignment::trial));
        crop.height=3000;
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::verified_short)
                   .fits_home_alignment(crop,fsu101::HomeAlignment::verified));
        crop.height=fsu101::verified_short_extent-fsu101::short_tail;
        const fsu101::PagePlan edge(crop,fsu101::CropTravel::verified_short);
        assert(edge.rows==1242 && !edge.fits_home_alignment(crop,fsu101::HomeAlignment::verified));
    }
    {
        FsuRequest crop=fsu_request(300);
        crop.x=60; crop.y=120; crop.width=crop.height=3600;
        const fsu101::PagePlan standard(crop), short_plan(crop,fsu101::CropTravel::verified_short);
        assert(standard.rows==3301 && short_plan.rows==1242);
        Device fixture;
        fsu101::ReflectiveCalibration fresh;
        std::vector<std::uint8_t> page;
        fixture.rows=short_plan.rows;
        auto scan=fsu101::scan_reflective(fixture,fresh,110,fixture.cancel,page,short_plan.rows);
        assert(!scan.error && fixture.lines==short_plan.rows && (fixture.regs[0x41]&8));
        assert(page.size()==std::size_t(short_plan.rows)*short_plan.raw_width);
        assert(fsu101::scan_reflective(fixture,fresh,110,fixture.cancel,page,1000).error==87);
        crop.mode=FSU_RGB;
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::verified_short).rows==standard.rows);
        crop.mode=FSU_GRAY; crop.y=1400;
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::verified_short).rows==3301);
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::trial_short).rows==1311);
        crop.y=11000;
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::verified_short).rows==4201);
        crop.y=120; crop.flags=FSU101_AMBIENT;
        assert(fsu101::PagePlan(crop,fsu101::CropTravel::verified_short).rows==standard.rows);
    }
    Device io; fsu101::ReflectiveCalibration cal; std::vector<std::uint8_t> page;
    auto run=[&]() { return fsu101::scan_reflective(io,cal,100,io.cancel,page); };
    auto first=run(); if(first.error) std::fprintf(stderr,"%s: %u\n",first.stage,first.error);
    assert(!first.error && cal.valid && page.size()==2550*3301 && io.dark==1 && io.optical==1);
    assert(page[0]>215 && page[2549]<33 && cal.first_pixel==137 && io.lock_travels==1);
    assert(!run().error && io.optical==2 && io.dark==1 && io.pages==2 && io.lock_travels==1);
    io.regs[0x41]&=~0x80;
    assert(!run().error && io.optical==3 && io.dark==2 && io.lock_travels==2);
    io.regs[0x41]&=~8;
    assert(!run().error && io.optical==4 && io.dark==3 && io.lock_travels==3);
    io.clock+=120001;
    assert(!run().error && io.optical==5 && io.dark==4 && io.pages==5 && io.lock_travels==4);
    io.interrupt=true; assert(run().error==1223 && !cal.valid && page.empty() && io.stop==1);
    {
        Device warm;
        fsu101::ReflectiveCalibration fresh;
        auto scan=[&]() {return fsu101::scan_reflective(warm,fresh,100,warm.cancel,page);};
        assert(!scan().error && warm.pages==1);
        warm.miss_mark=true;
        assert(scan().error==13 && !fresh.valid && page.empty() && warm.pages==1 && warm.stop==1);
    }
    for (int scenario=0;scenario<6;++scenario) {
        Device bad;
        bad.broken_cover=scenario==0;bad.miss_mark=scenario==1;bad.stale_counter=scenario==2;
        bad.jam=scenario==3;bad.disconnected=scenario==4;bad.held_stop=scenario==5;
        fsu101::ReflectiveCalibration fresh;
        auto f=fsu101::scan_reflective(bad,fresh,110,bad.cancel,page);
        assert(f.error && !fresh.valid && !bad.pages && page.empty());
        if (scenario==0) assert(!bad.strobes);
    }
    {
        Device unparked;
        unparked.regs[0x41] &= ~8;
        fsu101::ReflectiveCalibration fresh;
        auto result=fsu101::scan_reflective(unparked,fresh,100,unparked.cancel,page);
        assert(!result.error && (unparked.regs[0x41]&8) && unparked.pages==1);
        const auto moves=unparked.strobes;
        unparked.regs[0x02]|=0x10;
        unparked.regs[3]|=0x10;
        unparked.regs[0x6c]|=2;
        assert(!fsu101::enter_optical_standby(unparked));
        assert(!(unparked.regs[3]&0x10) && !(unparked.regs[0x6c]&2));
        assert(!(unparked.regs[0x02]&0x10));
        for (unsigned r=0x70;r<=0x7c;++r) assert(!unparked.regs[r]);
        assert(unparked.strobes==moves);
        unparked.regs[0x41]|=1;
        unparked.regs[0x70]=5;
        assert(fsu101::enter_optical_standby(unparked)==1460);
        assert(unparked.regs[0x70]==5 && unparked.strobes==moves);
    }
    {
        Device weak;
        weak.regs[0]=0x85;
        weak.weak_initial=true;
        weak.weak_columns=120;
        fsu101::ReflectiveCalibration fresh;
        auto result=fsu101::scan_reflective(weak,fresh,100,weak.cancel,page);
        assert(!result.error && fresh.valid && weak.pages==1);
        assert(fresh.white.front()==65535 && fresh.dark.front()==0 && fresh.dark.back()!=0);
        weak.weak_columns=9*weak.dpi;
        fresh.valid=false;
        result=fsu101::scan_reflective(weak,fresh,100,weak.cancel,page);
        assert(result.error==13 && !fresh.valid && page.empty() && weak.pages==1);
    }
    for (unsigned channels:{1u,3u}) {
        Device ambient;
        ambient.channels=channels;
        fsu101::ReflectiveCalibration fresh;
        auto read=[&](bool compensate) {
            return fsu101::scan_reflective(ambient,fresh,110,ambient.cancel,page,3301,300,channels,false,compensate);
        };
        assert(!read(false).error && ambient.unlit_pages==0);
        auto baseline=page;
        ambient.ambient_level=24;
        assert(!read(false).error && page!=baseline);
        ambient.regs[0x40]&=~0x20; // Stable open lid for the paired exposures.
        assert(read(false).error==21);
        auto paired=read(true);
        if (paired.error || page!=baseline || ambient.pages!=4)
            std::fprintf(stderr,"Ambient %u channels: %s %u, %u unlit of %u pages, equal=%d\n",channels,paired.stage,paired.error,ambient.unlit_pages,ambient.pages,page==baseline);
        assert(!paired.error && page==baseline && ambient.unlit_pages==1 && ambient.pages==4);
        ambient.fail_after_ambient=true;
        assert(read(true).error==1167 && page.empty() && !fresh.valid && ambient.stop==1);
    }
    {
        Device rgb; rgb.channels=3; rgb.full_width=true; rgb.rows=4201;
        fsu101::ReflectiveCalibration fresh;
        auto read=[&]() {return fsu101::scan_reflective(rgb,fresh,100,rgb.cancel,page,4201,300,3,true);};
        // Four consecutive counter values share the same programmed feed.
        for (auto count : {732u,733u,734u,735u,736u,958u}) {
            rgb.strip_count=count;
            assert(!read().error && page.size()==2556u*4201*3);
            assert(rgb.origin_feed==(count==958 ? 394u : count==736 ? 284u : 282u));
            assert(rgb.decel_bytes==2040 && rgb.regs[0x69]==0x40);
        }
        assert(rgb.origin_moves==6 && rgb.optical==6 && rgb.dark==1);
        rgb.missed_origin=true;
        assert(read().error==21 && !fresh.valid && page.empty() && rgb.pages==6);
        for (auto count : {0u,1917u,0x1fff28u}) {
            rgb.strip_count=count;
            assert(read().error==13 && rgb.origin_moves==7 && !fresh.valid && page.empty());
        }
    }
    {
        Device gray; gray.rows=4201;
        fsu101::ReflectiveCalibration fresh;
        auto read=[&](unsigned rows,bool ambient=false) {
            return fsu101::scan_reflective(gray,fresh,100,gray.cancel,page,rows,300,1,false,ambient);
        };
        assert(read(4202).error==87 && read(4201,true).error==87 && !gray.strobes);
        assert(!read(4201).error && page.size()==2550u*4201);
        assert(gray.decel_bytes==510 && gray.regs[0x69]==0x24);
        gray.lines=gray.blocks=0; gray.rows=3508;
        assert(!read(3508).error && gray.decel_bytes==2040 && gray.regs[0x69]==0x77);
    }
    for (unsigned dpi : {300u,600u,1200u}) {
        for (unsigned channels : {1u,3u}) {
            Device model; model.channels=channels; model.dpi=dpi; model.rows=3508*dpi/300;
            model.full_width = channels==3 || dpi==1200;
            fsu101::ReflectiveCalibration fresh;
            auto fault=fsu101::scan_reflective(model,fresh,100,model.cancel,page,model.rows,dpi,channels,model.full_width);
            if (fault.error) std::fprintf(stderr,"%u dpi, %u channels: %s (%u)\n",dpi,channels,fault.stage,fault.error);
            assert(!fault.error && model.pages==1 && model.dark==1 && model.history_reads==(channels==3));
            assert(page.size()==std::size_t((model.full_width ? 2556 : 2550)*dpi/300)*channels*model.rows);
            assert(page.front()>215 && page.back()<33);
        }
    }
    std::puts("Passed cold calibration, warm acquisition, expiration, image orientation and fault recovery on the USB model.");
}

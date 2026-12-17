#pragma once
#include "optical-fixture.h"
class WorkerScanner {
    fsu101::testing::OpticalFixture fixture_;
    fsu101::ReflectiveCalibration calibration_;
    bool scanned_=false;
public:
    unsigned buttons(std::uint8_t& raw) {
        static unsigned polls=0;
        raw=++polls<=2 ? 0x5c : 0x54;
        return 0;
    }
    unsigned open() { return 0; }
    ~WorkerScanner() {
        if (!scanned_) return;
        auto rc=fsu101::enter_optical_standby(fixture_);
        std::fprintf(stderr,"Fixture standby %u\n",rc);
        std::fflush(stderr);
    }
    unsigned open_for_scan(const char*) { return open(); }
    unsigned wait_for_start(const std::atomic_bool&) { return ERROR_NOT_SUPPORTED; }
    fsu101::ScanFault scan_page(unsigned gamma, const std::atomic_bool& cancelled,
                               std::vector<std::uint8_t>& page, unsigned rows,
                               unsigned dpi, unsigned channels, bool full_width, bool ambient, bool home_trial = false) {
        scanned_=true;
        fixture_.dpi=dpi; fixture_.channels=channels; fixture_.rows=rows; fixture_.full_width=full_width;
        return fsu101::scan_reflective(fixture_,calibration_,gamma,cancelled,page,rows,dpi,channels,full_width,ambient,home_trial);
    }
};

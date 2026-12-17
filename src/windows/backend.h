#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <vector>

#include "../common/protocol.h"

namespace fsu101 {

struct Frame {
    unsigned width = 0;
    unsigned height = 0;
    unsigned dpi = 0;
    unsigned mode = FSU_GRAY;
    std::vector<std::uint8_t> pixels;
};

class ScanWorker {
public:
    ScanWorker() = default;
    ScanWorker(const ScanWorker&) = delete;
    ScanWorker& operator=(const ScanWorker&) = delete;
    ~ScanWorker();

    FsuStatus scan(const FsuRequest& request, Frame& frame, const std::atomic_bool& cancelled);
    void close();
#ifdef FSU_NATIVE_TWAIN
    bool poll_button(std::uint8_t& sample);
#endif

private:
    bool start();
    bool read(void* target, std::size_t length, ULONGLONG deadline,
              const std::atomic_bool& cancelled);

#ifdef FSU_NATIVE_TWAIN
    ULONGLONG button_deadline_ = 0;
    ULONGLONG next_button_open_ = 0;
#endif
    HANDLE process_ = nullptr;
    HANDLE input_ = nullptr;
    HANDLE output_ = nullptr;
};

}

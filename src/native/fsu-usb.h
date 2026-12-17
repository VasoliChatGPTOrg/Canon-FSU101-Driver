#pragma once
#include <windows.h>
#include "reflective.h"
#include <cstdint>
#include <string>
#include <cstdio>
#include <span>
#include <vector>

// Opens only the USB imaging interface of one Canon flatbed 1083:162e.
class FsuUsbScanner : private fsu101::ReflectiveUsb {
public:
    FsuUsbScanner() = default;
    FsuUsbScanner(const FsuUsbScanner&) = delete;
    FsuUsbScanner& operator=(const FsuUsbScanner&) = delete;
    ~FsuUsbScanner();
    DWORD open();
    DWORD read_status(std::uint8_t& status);
    DWORD check_bulk_link();
    unsigned buttons(std::uint8_t& raw);
    unsigned wait_for_start(const std::atomic_bool& cancelled);
    DWORD open_for_scan(const char* role);
    void enable_diagnostics() { diagnostics_ = true; }
    fsu101::ScanFault scan_page(unsigned gamma, const std::atomic_bool& cancelled,
                                   std::vector<std::uint8_t>& pixels, unsigned rows = 3301,
                                   unsigned dpi = 300, unsigned channels = 1, bool full_width = false, bool ambient = false, bool home_trial = false);
    // Initialized idle controller, synchronized high-speed bulk OUT.
    DWORD set_gray_gamma(unsigned percent);
    // Call only after reference positioning for the calibrated 300 dpi Letter page.
    DWORD load_gray300_page_ramps();
    // The controller must already have been configured, calibrated and started for Letter gray.
    DWORD read_started_gray_page(std::span<std::uint8_t> page, unsigned dpi, HANDLE cancel = nullptr);
    DWORD read_image(std::span<std::uint8_t> pixels);
    DWORD read_gray_rows(std::span<std::uint8_t> pixels, std::size_t stride);
    // Supply the previously retained raw rows in window, or an empty vector at page start.
    DWORD read_rgb_rows(std::span<std::uint8_t> pixels, unsigned width, unsigned dpi,
                        std::vector<std::uint8_t>& window);
    const std::wstring& path() const { return path_; }

private:
    bool diagnostics_ = false, optics_used_ = false;
    std::FILE* log_ = nullptr;
    void acquisition_started() override { optics_used_=true; }
    void measurement(const char* name,unsigned first,unsigned second) override;
    fsu101::ReflectiveCalibration calibration_;
    unsigned vendor(fsu101::VendorControl s, std::span<std::uint8_t> b) override { return control(s,b); }
    unsigned reg(std::uint8_t id, std::uint8_t& value) override { return read_register(id,value); }
    unsigned store(std::uint32_t a, std::span<const std::uint8_t> b) override { return write_memory(a,b); }
    unsigned fetch(std::uint32_t a, std::span<std::uint8_t> b) override { return read_memory(a,b); }
    std::uint64_t now_ms() override { return GetTickCount64(); }
    void sleep_ms(unsigned ms) override { Sleep(ms); }
    DWORD check_pipes(unsigned& out_packet_size);
    DWORD read_register(std::uint8_t reg, std::uint8_t& data);
    DWORD control(fsu101::VendorControl setup, std::span<std::uint8_t> data);
    DWORD write_memory(std::uint32_t address, std::span<const std::uint8_t> payload);
    DWORD read_memory(std::uint32_t address, std::span<std::uint8_t> data);
    DWORD ioctl(DWORD code, void* input, DWORD input_size, void* output,
                DWORD output_size, DWORD& transferred);
    HANDLE device_ = INVALID_HANDLE_VALUE;
    std::wstring path_;
};

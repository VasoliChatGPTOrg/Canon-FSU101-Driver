#include "fsu-usb.h"
#include "buttons.h"
#include "image-fifo.h"
#include "gamma.h"
#include "gray300-profile.h"
#include "pixels.h"
#include "session-log.h"
#include "vendor-ioctl.h"
#include <setupapi.h>
#include <cfgmgr32.h>
#include <winioctl.h>
#include <usbscan.h>
#include <cstdio>
#include <cstring>
#include <cstddef>

namespace {
constexpr GUID imaging_interface{0x6bdd1fc6, 0x810f, 0x11d0, {0xbe, 0xc7, 0x08, 0x00, 0x2b, 0xe2, 0x09, 0x2f}};

class Devices {
public:
    HDEVINFO value = SetupDiGetClassDevsW(&imaging_interface, nullptr, nullptr,
                                          DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    ~Devices() { if (value != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(value); }
};

template<class Start>
DWORD transfer(HANDLE device, DWORD& transferred, Start start)
{
    OVERLAPPED operation{};
    operation.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!operation.hEvent)
        return GetLastError();
    DWORD error = ERROR_SUCCESS;
    if (!start(operation)) {
        error = GetLastError();
        if (error == ERROR_IO_PENDING) {
            DWORD wait = WaitForSingleObject(operation.hEvent, 3000);
            if (wait == WAIT_OBJECT_0) {
                error = GetOverlappedResult(device, &operation, &transferred, FALSE)
                    ? ERROR_SUCCESS : GetLastError();
            } else {
                error = wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
                CancelIoEx(device, &operation);
                GetOverlappedResult(device, &operation, &transferred, TRUE);
            }
        }
    }
    CloseHandle(operation.hEvent);
    return error;
}

}

FsuUsbScanner::~FsuUsbScanner()
{
    if (optics_used_) {
        auto error=fsu101::enter_optical_standby(*this);
        measurement("Optical standby, Windows error",error,0);
    }
    if (log_) std::fclose(log_);
    if (device_ != INVALID_HANDLE_VALUE) CloseHandle(device_);
}

DWORD FsuUsbScanner::ioctl(DWORD code, void* input, DWORD input_size, void* output,
                           DWORD output_size, DWORD& transferred)
{
    return transfer(device_, transferred, [&](OVERLAPPED& operation) {
        return DeviceIoControl(device_, code, input, input_size, output, output_size, &transferred, &operation);
    });
}

DWORD FsuUsbScanner::open()
{
    if (device_ != INVALID_HANDLE_VALUE)
        return ERROR_ALREADY_INITIALIZED;
    Devices devices;
    if (devices.value == INVALID_HANDLE_VALUE)
        return GetLastError();
    std::wstring selected;
    for (DWORD i = 0; ; ++i) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof iface;
        if (!SetupDiEnumDeviceInterfaces(devices.value, nullptr, &imaging_interface, i, &iface)) {
            DWORD error = GetLastError();
            if (error != ERROR_NO_MORE_ITEMS)
                return error;
            break;
        }
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(devices.value, &iface, nullptr, 0, &bytes, nullptr);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            return ERROR_INVALID_DATA;
        std::vector<BYTE> buffer(bytes);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof *detail;
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof info;
        if (!SetupDiGetDeviceInterfaceDetailW(devices.value, &iface, detail, bytes, nullptr, &info))
            return GetLastError();
        wchar_t instance[MAX_DEVICE_ID_LEN]{};
        if (!SetupDiGetDeviceInstanceIdW(devices.value, &info, instance, MAX_DEVICE_ID_LEN, nullptr))
            return GetLastError();
        constexpr wchar_t id[] = L"USB\\VID_1083&PID_162E";
        const size_t length = ARRAYSIZE(id) - 1;
        if (_wcsnicmp(instance, id, length) || (instance[length] != L'\\' && instance[length] != L'&'))
            continue;
        if (!selected.empty())
            return ERROR_MORE_DATA;
        selected = detail->DevicePath;
    }
    if (selected.empty())
        return ERROR_NOT_FOUND;
    device_ = CreateFileW(selected.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                          nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (device_ == INVALID_HANDLE_VALUE)
        return GetLastError();
    DEVICE_DESCRIPTOR descriptor{};
    DWORD bytes = 0;
    DWORD error = ioctl(IOCTL_GET_DEVICE_DESCRIPTOR, nullptr, 0, &descriptor, sizeof descriptor, bytes);
    if (error == ERROR_SUCCESS && (bytes != sizeof descriptor || descriptor.usVendorId != 0x1083
                                   || descriptor.usProductId != 0x162e))
        error = ERROR_BAD_DEVICE;
    if (error) {
        CloseHandle(device_);
        device_ = INVALID_HANDLE_VALUE;
        return error;
    }
    path_ = selected;
    return ERROR_SUCCESS;
}

DWORD FsuUsbScanner::read_status(std::uint8_t& status)
{
    return read_register(0x41, status);
}

DWORD FsuUsbScanner::control(fsu101::VendorControl setup, std::span<std::uint8_t> data)
{
    DWORD result=fsu101::vendor_ioctl(setup, data,
        [&](DWORD code, void* in, DWORD in_size, void* out, DWORD out_size, DWORD& bytes) {
            return ioctl(code, in, in_size, out, out_size, bytes);
        });
    if (result) {
        measurement("Failed USB control (request, index)",setup.request,setup.index);
        measurement("USB wValue and Windows error",setup.value,result);
    }
    return result;
}

DWORD FsuUsbScanner::read_register(std::uint8_t reg, std::uint8_t& data)
{
    std::array<std::uint8_t,2> reply{};
    DWORD error = control(fsu101::register_read(reg), reply);
    if (error) return error;
    if (reply[1] != 0x55) return ERROR_INVALID_DATA;
    data = reply[0];
    return ERROR_SUCCESS;
}

DWORD FsuUsbScanner::check_pipes(unsigned& out_packet_size)
{
    USBSCAN_PIPE_CONFIGURATION config{};
    DWORD bytes = 0;
    DWORD error = ioctl(IOCTL_GET_PIPE_CONFIGURATION, nullptr, 0, &config, sizeof config, bytes);
    if (error) return error;
    constexpr auto prefix = offsetof(USBSCAN_PIPE_CONFIGURATION, PipeInfo);
    if (bytes < prefix || config.NumberOfPipes > MAX_NUM_PIPES ||
        config.NumberOfPipes > (bytes-prefix)/sizeof(config.PipeInfo[0])) return ERROR_INVALID_DATA;
    unsigned inputs = 0, outputs = 0;
    for (ULONG i = 0; i < config.NumberOfPipes; ++i) {
        const auto& pipe = config.PipeInfo[i];
        if (pipe.PipeType != USBSCAN_PIPE_BULK) continue;
        if (pipe.EndpointAddress == 0x81) ++inputs;
        else if (pipe.EndpointAddress == 0x02) {
            out_packet_size = pipe.MaximumPacketSize;
            ++outputs;
        }
        else return ERROR_BAD_DEVICE; // Default usbscan data pipe would be ambiguous.
    }
    if (inputs != 1 || outputs != 1) return ERROR_BAD_DEVICE;
    return ERROR_SUCCESS;
}

DWORD FsuUsbScanner::check_bulk_link()
{
    unsigned packet_size = 0;
    DWORD error = check_pipes(packet_size);
    if (error) return error;
    std::uint8_t status = 0;
    error = read_status(status);
    if (error) return error;
    if (status & 1) return ERROR_BUSY;
    // Four-byte RAM read seen in both the physical identification sequence and the
    // reference model. Data depends on the current device state.
    std::array<std::uint8_t,4> sample{};
    error = read_memory(0x01000000, sample);
    if (error) return error;
    // A pair of short packets preserves bulk-IN toggle parity between sessions.
    return read_memory(0x01000000, sample);
}

DWORD FsuUsbScanner::set_gray_gamma(unsigned percent)
{
    unsigned packet_size = 0;
    DWORD error = check_pipes(packet_size);
    if (error) return error;
    if (packet_size != 512) return ERROR_NOT_SUPPORTED;
    return fsu101::upload_gray_gamma(percent,
        [&](std::uint8_t& flags) { return read_status(flags); },
        [&](fsu101::VendorControl setup, std::span<std::uint8_t> payload) { return control(setup, payload); },
        [&](std::uint32_t address, std::span<const std::uint8_t> payload) {
            return write_memory(address, payload);
        });
}

DWORD FsuUsbScanner::write_memory(std::uint32_t address, std::span<const std::uint8_t> payload)
{
    if (payload.empty() || payload.size() > UINT32_MAX) return ERROR_INVALID_PARAMETER;
    auto size = static_cast<DWORD>(payload.size());
    auto header = fsu101::memory_header(address, size);
    DWORD error = control(fsu101::memory_select(true), header);
    if (error) return error;
    DWORD count = 0;
    error = transfer(device_, count, [&](OVERLAPPED& operation) {
        return WriteFile(device_, payload.data(), size, &count, &operation);
    });
    if (!error && count != size) return ERROR_WRITE_FAULT;
    return error;
}

DWORD FsuUsbScanner::load_gray300_page_ramps()
{
    // A 2,040-byte transfer spans four 512-byte packets.
    unsigned packet_size = 0;
    DWORD error = check_pipes(packet_size);
    if (error) return error;
    if (packet_size != 512) return ERROR_NOT_SUPPORTED;
    auto idle = [&]() -> DWORD {
        std::uint8_t flags = 0;
        DWORD result = read_status(flags);
        if (result) return result;
        return flags & 1 ? ERROR_BUSY : ERROR_SUCCESS;
    };
    if ((error = idle()) != ERROR_SUCCESS) return error;
    std::array<std::uint8_t,2> bank{0x9f,0};
    if ((error = control({0x40,0x83,0x83,0}, bank)) != ERROR_SUCCESS) return error;
    return fsu101::stage_page_ramps300(idle,
        [&](std::uint32_t address, std::span<const std::uint8_t> data) { return write_memory(address, data); });
}

DWORD FsuUsbScanner::read_image(std::span<std::uint8_t> pixels)
{
    return read_memory(0x10000000, pixels);
}

DWORD FsuUsbScanner::read_memory(std::uint32_t address, std::span<std::uint8_t> pixels)
{
    return fsu101::read_memory(address, pixels,
        [&](fsu101::VendorControl setup, std::array<std::uint8_t,8>& header) {
            return control(setup, header);
        },
        [&](std::span<std::uint8_t> block, std::uint32_t& received) {
            DWORD count = 0;
            DWORD error = transfer(device_, count, [&](OVERLAPPED& operation) {
                return ReadFile(device_, block.data(), static_cast<DWORD>(block.size()), &count, &operation);
            });
            received = count;
            return error;
        });
}

DWORD FsuUsbScanner::read_started_gray_page(std::span<std::uint8_t> page, unsigned dpi, HANDLE cancel)
{
    if (dpi != 300 && dpi != 600) return ERROR_INVALID_PARAMETER;
    std::size_t stride = dpi * 17 / 2;
    if (page.size() != stride * (11*dpi + 1)) return ERROR_INVALID_PARAMETER;
    auto cancelled = [&]() { return cancel && WaitForSingleObject(cancel, 0) == WAIT_OBJECT_0; };
    if (cancelled()) return ERROR_CANCELLED;
    ULONGLONG deadline = GetTickCount64() + 20000;
    DWORD error = fsu101::wait_page_data(
        [&](unsigned reg, std::uint8_t& value) { return read_register(static_cast<std::uint8_t>(reg), value); },
        [&]() -> DWORD {
            if (cancelled()) return ERROR_CANCELLED;
            if (GetTickCount64() >= deadline) return ERROR_TIMEOUT;
            Sleep(3);
            return ERROR_SUCCESS;
        });
    if (error) return error;
    return fsu101::collect_gray_rows(page, stride,
        [&](std::span<std::uint8_t> block) { return read_gray_rows(block, stride); }, cancelled);
}

DWORD FsuUsbScanner::read_gray_rows(std::span<std::uint8_t> pixels, std::size_t stride)
{
    if ((stride != 2550 && stride != 5100) || pixels.size() % stride)
        return ERROR_INVALID_PARAMETER;
    DWORD error = read_image(pixels);
    if (error) return error;
    fsu101::orient_gray_rows(pixels, stride);
    return ERROR_SUCCESS;
}

DWORD FsuUsbScanner::read_rgb_rows(std::span<std::uint8_t> pixels, unsigned width, unsigned dpi,
                                   std::vector<std::uint8_t>& window)
{
    if ((dpi != 300 && dpi != 600) || width != 17 * dpi / 2 || pixels.empty())
        return ERROR_INVALID_PARAMETER;
    size_t stride = 3u * width, history = (dpi / 25) * stride;
    if (pixels.size() % stride || pixels.size() > 100 * stride || (!window.empty() && window.size() != history))
        return ERROR_INVALID_PARAMETER;
    // The reference primes the sensor line delay with its own FIFO request.
    bool prime = window.empty();
    window.resize(history + pixels.size());
    std::span<std::uint8_t> raw(window);
    DWORD error = prime ? read_image(raw.first(history)) : ERROR_SUCCESS;
    if (!error) error = read_image(raw.subspan(history));
    if (error) {
        window.clear();
        return error;
    }
    if (!fsu_align_rgb24(raw.data(), raw.size(), width, dpi, pixels.data(), pixels.size())) {
        window.clear();
        return ERROR_INVALID_DATA;
    }
    std::memmove(window.data(), window.data() + pixels.size(), history);
    window.resize(history);
    return ERROR_SUCCESS;
}

fsu101::ScanFault FsuUsbScanner::scan_page(unsigned gamma,const std::atomic_bool& cancelled,
                                              std::vector<std::uint8_t>& pixels,unsigned rows,unsigned dpi,unsigned channels,bool full_width, bool ambient, bool home_trial)
{
    unsigned packet = 0;
    DWORD error = check_pipes(packet);
    if (error || packet != 512) {
        calibration_.valid = false;
        pixels.clear();
        measurement("High-speed USB endpoints (Windows error, packet size)",error,packet);
        return {"high-speed USB endpoints", error ? static_cast<unsigned>(error) : ERROR_NOT_SUPPORTED};
    }
    const auto result=fsu101::scan_reflective(*this,calibration_,gamma,cancelled,pixels,rows,dpi,channels,full_width,ambient,home_trial);
    if (result.error) {
        measurement("Failed stage (Windows error, bytes)",result.error,static_cast<unsigned>(pixels.size()));
        std::uint8_t status=0, sensors=0;
        if (!reg(0x41,status) && !reg(0x40,sensors)) measurement("Controller status and sensors",status,sensors);
    } else {
        measurement("Page complete (rows, bytes)",rows,static_cast<unsigned>(pixels.size()));
    }
    return result;
}

DWORD FsuUsbScanner::open_for_scan(const char* role)
{
    if (!log_) log_=fsu_open_session_log(L"FSU101-last-scan.log",role);
    const DWORD error=open();
    measurement("Open USB (Windows error, process ID)",error,GetCurrentProcessId());
    return error;
}

void FsuUsbScanner::measurement(const char* name,unsigned first,unsigned second)
{
    if (log_) {
        std::fprintf(log_,"%llu ms  %s: %u, %u\n",GetTickCount64(),name,first,second);
        std::fflush(log_);
    }
    if (diagnostics_) {
        std::printf("%s: %u, %u\n",name,first,second);
        std::fflush(stdout);
    }
}

unsigned FsuUsbScanner::buttons(std::uint8_t& raw)
{
    return fsu101::read_buttons([&](auto setup,auto payload){return control(setup,payload);},raw);
}

unsigned FsuUsbScanner::wait_for_start(const std::atomic_bool& cancelled)
{
    const auto deadline=GetTickCount64()+120000;
    fsu101::StartPress start;
    while (!cancelled && GetTickCount64()<deadline) {
        std::uint8_t raw=0;
        if (auto error=buttons(raw)) return error;
        auto state=fsu101::button_state(raw);
        if (state==fsu101::Button::stop) return ERROR_CANCELLED;
        if (start.update(state)) return ERROR_SUCCESS;
        Sleep(50);
    }
    return cancelled ? ERROR_CANCELLED : ERROR_TIMEOUT;
}

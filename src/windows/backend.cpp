#include "backend.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <span>

namespace fsu101 {
namespace {

class Handle {
public:
    explicit Handle(HANDLE value = nullptr) : value_(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { if (value_ && value_ != INVALID_HANDLE_VALUE) CloseHandle(value_); }
    HANDLE get() const { return value_; }
    HANDLE* out() { return &value_; }
    HANDLE release() { HANDLE result = value_; value_ = nullptr; return result; }

private:
    HANDLE value_;
};

constexpr ULONGLONG transfer_timeout = 190'000;

HANDLE launch(const std::wstring& executable,std::wstring& command,STARTUPINFOEXW& startup,std::span<HANDLE> handles)
{
    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes)
        return nullptr;
    std::vector<std::max_align_t> attributes(
        (bytes + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes))
        return nullptr;

    startup.StartupInfo.cb=sizeof(startup); startup.lpAttributeList=list;
    PROCESS_INFORMATION child{};
    const bool launched = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                    handles.data(), handles.size_bytes(),
                                                    nullptr, nullptr)
        && CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                          &startup.StartupInfo, &child);
    DeleteProcThreadAttributeList(list);
    if (!launched)
        return nullptr;

    CloseHandle(child.hThread);
    return child.hProcess;
}

}

ScanWorker::~ScanWorker()
{
    close();
}

bool ScanWorker::start()
{
    wchar_t system[MAX_PATH];
#if defined(_WIN64) && !defined(FSU_NATIVE_TWAIN)
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
#else
    const UINT size = GetWindowsDirectoryW(system, MAX_PATH);
#endif
    if (!size || size >= MAX_PATH)
        return false;

    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle parent_write, child_read, parent_read, child_write;
    if (!CreatePipe(child_read.out(), parent_write.out(), &inherited, 4096)
        || !CreatePipe(parent_read.out(), child_write.out(), &inherited, 256 * 1024)
        || !SetHandleInformation(parent_write.get(), HANDLE_FLAG_INHERIT, 0)
        || !SetHandleInformation(parent_read.get(), HANDLE_FLAG_INHERIT, 0))
        return false;

    Handle errors(CreateFileW(L"NUL", GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (errors.get() == INVALID_HANDLE_VALUE)
        return false;

    HANDLE child_handles[] = {child_read.get(), child_write.get(), errors.get()};
#ifdef FSU_NATIVE_TWAIN
    const std::wstring executable = std::wstring(system) + L"\\twain_64\\FSU101Native\\fsu101-scan.exe";
    std::wstring command = L"\"" + executable + L"\" --worker";
#else
#ifdef _WIN64
    const std::wstring executable = std::wstring(system) + L"\\wsl.exe";
#else
    const std::wstring executable = std::wstring(system) + L"\\Sysnative\\wsl.exe";
#endif
    std::wstring command = L"\"" + executable
        + L"\" --distribution Ubuntu-22.04 --exec " L"/usr/local/libexec/fsu101/worker";
#endif
    STARTUPINFOEXW startup{};
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = child_handles[0];
    startup.StartupInfo.hStdOutput = child_handles[1];
    startup.StartupInfo.hStdError = child_handles[2];
    process_=launch(executable,command,startup,child_handles);
    if (!process_) return false;
    input_ = parent_write.release();
    output_ = parent_read.release();
    return true;
}

void ScanWorker::close()
{
#ifdef FSU_NATIVE_TWAIN
    button_deadline_=0;
#endif
    if (!process_)
        return;

    CloseHandle(input_);
    CloseHandle(output_);
#ifdef FSU_NATIVE_TWAIN
    constexpr DWORD close_timeout = 12000; // pipe closure cancels native acquisition and stops the controller
#else
    constexpr DWORD close_timeout = 250;
#endif
    if (WaitForSingleObject(process_, close_timeout) == WAIT_TIMEOUT) {
        TerminateProcess(process_, 1);
        WaitForSingleObject(process_, 500);
    }
    CloseHandle(process_);
    process_ = input_ = output_ = nullptr;
}

bool ScanWorker::read(void* target, std::size_t length, ULONGLONG deadline,
                     const std::atomic_bool& cancelled)
{
    auto* cursor = static_cast<std::uint8_t*>(target);
    while (length && !cancelled && GetTickCount64() < deadline) {
        DWORD available = 0;
        if (!PeekNamedPipe(output_, nullptr, 0, nullptr, &available, nullptr))
            return false;
        if (!available) {
            if (WaitForSingleObject(process_, 5) != WAIT_TIMEOUT)
                return false;
            continue;
        }

        DWORD received = 0;
        const auto size = static_cast<DWORD>(std::min<std::size_t>(length, available));
        if (!ReadFile(output_, cursor, size, &received, nullptr) || !received)
            return false;

        cursor += received;
        length -= received;
    }
    return length == 0 && !cancelled;
}

#ifdef FSU_NATIVE_TWAIN
bool ScanWorker::poll_button(std::uint8_t& sample)
{
    const auto now=GetTickCount64();
    if (now<next_button_open_) return false;
    auto unavailable=[&]() {
        next_button_open_=now+1000;
        sample=0; // disarm until a release is observed after reconnect
        return true;
    };
    if (!button_deadline_) {
        if (!process_ && !start()) return unavailable();
        FsuRequest request{};
        request.magic=FSU101_MAGIC;
        request.operation=FSU101_READ_BUTTON;
        DWORD written=0;
        if (!WriteFile(input_,&request,sizeof request,&written,nullptr) || written!=sizeof request) {
            close();
            return unavailable();
        }
        button_deadline_=now+4000;
    }
    DWORD bytes=0;
    if (!PeekNamedPipe(output_,nullptr,0,nullptr,&bytes,nullptr) || now>=button_deadline_) {
        close();
        return unavailable();
    }
    FsuButtonResponse reply{};
    if (bytes<sizeof reply) return false;
    button_deadline_=0;
    if (!ReadFile(output_,&reply,sizeof reply,&bytes,nullptr) || bytes!=sizeof reply ||
        reply.magic!=FSU101_MAGIC || reply.raw_button>255) {
        close();
        return unavailable();
    }
    if (reply.status!=FSU_OK) return unavailable();
    sample=static_cast<std::uint8_t>(reply.raw_button);
    return true;
}
#endif

FsuStatus ScanWorker::scan(const FsuRequest& request, Frame& frame, const std::atomic_bool& cancelled)
{
    static_assert(sizeof(FsuRequest) == 52 && sizeof(FsuResponse) == 16);
    if (cancelled)
        return FSU_STOPPED;
    if (process_ && WaitForSingleObject(process_, 0) != WAIT_TIMEOUT)
        close();
#ifdef FSU_NATIVE_TWAIN
    // The user can click Scan between posting a GPIO poll and its completion.
    // Consume that one reply before using the same pipe for image transfer.
    if (button_deadline_) {
        FsuButtonResponse pending{};
        if (!read(&pending,sizeof pending,button_deadline_,cancelled) || pending.magic!=FSU101_MAGIC)
            close();
        button_deadline_=0;
        if (cancelled) return FSU_STOPPED;
    }
#endif
    if (!process_ && !start())
        return FSU_VENDOR_ERROR;

    const ULONGLONG deadline = GetTickCount64() + ((request.flags&FSU101_AMBIENT) ? 2*transfer_timeout : transfer_timeout)
        + ((request.flags & FSU101_BUTTON_START) ? 120000 : 0);
    FsuResponse response{};
    DWORD written = 0;
    const bool received = WriteFile(input_, &request, sizeof request, &written, nullptr)
        && written == sizeof request && read(&response, sizeof response, deadline, cancelled);

    if (!received || response.magic != FSU101_MAGIC || response.status > FSU_STOPPED) {
        close();
        return cancelled ? FSU_STOPPED : FSU_VENDOR_ERROR;
    }
    if (response.status != FSU_OK) {
        close();
        return static_cast<FsuStatus>(response.status);
    }

    const unsigned dpi = fsu_dpi(&request);
    const unsigned maximum_width = (request.width * dpi + 1199) / 1200;
    const unsigned maximum_height = (request.height * dpi + 1199) / 1200;
    if (!response.width || !response.height
        || response.width > maximum_width || response.height > maximum_height) {
        close();
        return FSU_ACQUISITION_ERROR;
    }
    const auto bytes = static_cast<std::uint64_t>(fsu_stride(response.width, request.mode)) * response.height;
    if (bytes > FSU101_MAX_FRAME) {
        close();
        return FSU_ACQUISITION_ERROR;
    }

    frame = {response.width, response.height, dpi, request.mode, {}};
    frame.pixels.resize(static_cast<std::size_t>(bytes));
    if (!read(frame.pixels.data(), frame.pixels.size(), deadline, cancelled)) {
        close();
        frame = {};
        return cancelled ? FSU_STOPPED : FSU_ACQUISITION_ERROR;
    }

    return FSU_OK;
}

}

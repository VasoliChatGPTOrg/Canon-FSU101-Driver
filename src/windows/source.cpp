#ifdef FSU_NATIVE_TWAIN
#include "scan-panel.h"
#include "document-options.h"
#include "page-output.h"
#include "text-orientation.h"
#include "barcodes.h"
#include "../native/buttons.h"
#include "../native/session-log.h"
#include <memory>
#endif
#include "backend.h"
#include "packed-dib.h"
#include "scan-options.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <span>

namespace fsu101 {
namespace {

static_assert(sizeof(TW_IDENTITY) == 156 && sizeof(TW_ONEVALUE) == 6);

constexpr wchar_t window_class[] = L"FSU101.Source.1";
constexpr UINT scan_complete = WM_APP + 1;
constexpr auto default_mechanism = TWSX_NATIVE;

enum class State { closed = 3, open, enabled, ready, transferring };

constexpr auto capabilities = std::to_array<TW_UINT16>({
    CAP_SUPPORTEDCAPS, CAP_XFERCOUNT, CAP_UICONTROLLABLE, CAP_INDICATORS,
    CAP_FEEDERENABLED, CAP_FEEDERLOADED, CAP_DUPLEX, CAP_DUPLEXENABLED, ICAP_COMPRESSION, ICAP_PIXELTYPE,
    ICAP_UNITS, ICAP_XFERMECH, ICAP_XRESOLUTION, ICAP_YRESOLUTION,
    ICAP_XNATIVERESOLUTION, ICAP_YNATIVERESOLUTION, ICAP_SUPPORTEDSIZES,
    ICAP_PHYSICALWIDTH, ICAP_PHYSICALHEIGHT, ICAP_BITDEPTH,
    ICAP_PIXELFLAVOR, ICAP_PLANARCHUNKY, ICAP_UNDEFINEDIMAGESIZE,
    ICAP_GAMMA, ICAP_BRIGHTNESS, ICAP_CONTRAST, ICAP_THRESHOLD, ICAP_AUTOMATICBORDERDETECTION,
#ifdef FSU_NATIVE_TWAIN
    cap_ambient,cap_background,cap_border,cap_punch,cap_descreen,cap_sharpen,cap_ink,cap_multistream,
    ICAP_AUTOMATICDESKEW,ICAP_IMAGEFILTER,ICAP_ROTATION,ICAP_AUTOMATICROTATE,ICAP_AUTOMATICCOLORENABLED,
    ICAP_AUTOMATICCOLORNONCOLORPIXELTYPE,ICAP_EXTIMAGEINFO,ICAP_SUPPORTEDEXTIMAGEINFO,
    ICAP_BARCODEDETECTIONENABLED,ICAP_SUPPORTEDBARCODETYPES,
#endif
    ICAP_FRAMES, ICAP_MAXFRAMES, ICAP_BITORDER, ICAP_BITDEPTHREDUCTION
});

TW_FIX32 fixed(unsigned whole, unsigned fraction = 0)
{
    return {static_cast<TW_INT16>(whole), static_cast<TW_UINT16>(fraction)};
}

TW_UINT32 fixed_item(unsigned whole, unsigned fraction = 0)
{
    const TW_FIX32 value = fixed(whole, fraction);
    TW_UINT32 item;
    std::memcpy(&item, &value, sizeof item);
    return item;
}

TW_FIX32 inch_from_geometry(unsigned coordinate)
{
    const unsigned twain = (coordinate * 65536u + 600) / 1200;
    return fixed(twain / 65536, twain % 65536);
}

int geometry_from_inch(const TW_FIX32& value)
{
    if (value.Whole < 0 || value.Whole > 12)
        return -1;

    return (value.Whole * 65536 + value.Frac) * 1200u / 65536u
        + (((value.Whole * 65536u + value.Frac) * 1200u) % 65536u >= 32768u);
}

TW_UINT32 scaled_item(int hundredths)
{
    const int raw = static_cast<int>(hundredths * (65536.0 / 100.0)
                                    + (hundredths < 0 ? -0.5 : 0.5));
    return fixed_item(static_cast<TW_UINT16>(raw >> 16), raw & 0xffff);
}

int item_to_scaled(TW_UINT32 item)
{
    const auto whole = static_cast<TW_INT16>(item & 0xffffu);
    const double value = whole * 100.0 + (item >> 16) * (100.0 / 65536.0);
    return static_cast<int>(value + (value < 0 ? -0.5 : 0.5));
}

TW_FRAME selected_frame(const FsuRequest& settings)
{
    return {inch_from_geometry(settings.x), inch_from_geometry(settings.y),
            inch_from_geometry(settings.x + settings.width),
            inch_from_geometry(settings.y + settings.height)};
}

bool valid_frame(unsigned x, unsigned y, unsigned width, unsigned height)
{
    return x < bed_width && y < bed_height
        && width >= 16 && width <= bed_width - x
        && height >= 16 && height <= bed_height - y;
}

TW_UINT16 pixel_type(unsigned mode)
{
    return mode == FSU_RGB ? TWPT_RGB : mode == FSU_GRAY ? TWPT_GRAY : TWPT_BW;
}

unsigned sample_bits(unsigned mode)
{
    return mode >= FSU_BINARY ? 1 : 8;
}

unsigned samples_per_pixel(unsigned mode)
{
    return mode == FSU_RGB ? 3 : 1;
}

HGLOBAL build_dib(const Frame& frame)
{
    const PackedDib layout(frame);
    HGLOBAL bitmap=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,layout.size);
    if (!bitmap) return nullptr;
    auto* bytes=static_cast<std::uint8_t*>(GlobalLock(bitmap));
    if (!bytes) { GlobalFree(bitmap); return nullptr; }
    layout.write(frame,bytes);
    GlobalUnlock(bitmap);
    return bitmap;
}

TW_IDENTITY identity()
{
    TW_IDENTITY id{};
    id.Version.MajorNum = 0;
    id.Version.MinorNum = native_source ? 3 : 1;
    id.Version.Language = TWLG_USA;
    id.Version.Country = TWCY_USA;
#ifdef FSU_NATIVE_TWAIN
    std::strcpy(id.Version.Info, "FSU101 TWAIN " FSU_NATIVE_VERSION);
#else
    std::strcpy(id.Version.Info, "FSU101 TWAIN 0.1");
#endif
    id.ProtocolMajor = TWON_PROTOCOLMAJOR;
    id.ProtocolMinor = TWON_PROTOCOLMINOR;
    id.SupportedGroups = DG_CONTROL | DG_IMAGE | DF_DS2;
    std::strcpy(id.Manufacturer, "FSU101 Community Driver");
    std::strcpy(id.ProductFamily, "Flatbed Scanners");
    std::strcpy(id.ProductName, native_source ? "Canon FSU101 Native" : "Canon FSU101 Standalone");
    return id;
}

// TWAIN 1.x does not send DAT_ENTRYPOINT. Its DSM is already loaded by the
// application before it calls DS_Entry. The host owns the module's lifetime.
DSMENTRYPROC legacy_manager_entry()
{
    const HMODULE module = GetModuleHandleW(L"TWAIN_32.dll");
    if (!module) return nullptr;
    const auto address = GetProcAddress(module, "DSM_Entry");
    DSMENTRYPROC entry{};
    static_assert(sizeof(entry) == sizeof(address));
    std::memcpy(&entry, &address, sizeof(entry));
    return entry;
}

class Source {
public:
    TW_UINT16 dispatch(const TW_IDENTITY* app, TW_UINT32 group, TW_UINT16 data,
                       TW_UINT16 message, void* argument);
    TW_UINT16 fail(TW_UINT16 reason) { condition_ = reason; return TWRC_FAILURE; }

private:
    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);
    bool create_window(HWND parent, bool visible);
    void start_scan(bool preview = false, bool physical_start = false);
    void abort_scan(bool keep_idle_worker = false);
    void finish_scan();
    void request_close(TW_UINT16 message);
    void notify(TW_UINT16 message);
    bool read_settings();
    void show_crop(const FsuRequest& settings);
    void apply_paper(unsigned index);
    bool apply_frame(const TW_FRAME& frame);
    void mark_controls(bool enabled);
    void clear_preview();
    void paint(HWND window);
    void set_status(const wchar_t* text);
    TW_UINT16 enable(const TW_USERINTERFACE& ui, bool settings_only);
    TW_UINT16 frame_capability(TW_CAPABILITY& capability, TW_UINT16 message);
    TW_UINT16 get_capability(TW_CAPABILITY& capability, TW_UINT16 message);
    TW_UINT16 pending(TW_PENDINGXFERS& pending, TW_UINT16 message);
    TW_UINT16 image_info(TW_IMAGEINFO& info);
    TW_UINT16 native_image(TW_HANDLE& destination);
    TW_UINT16 memory_image(TW_IMAGEMEMXFER& destination);
    TW_HANDLE allocate(TW_UINT32 bytes);
    void* lock(TW_HANDLE handle);
    void unlock(TW_HANDLE handle);
    void free(TW_HANDLE handle);
    TW_UINT16 one_value(TW_CAPABILITY& capability, TW_UINT16 type, TW_UINT32 value);
    TW_UINT16 range(TW_CAPABILITY& capability, TW_UINT32 minimum, TW_UINT32 maximum,
                    TW_UINT32 step, TW_UINT32 current, TW_UINT32 default_value);
    TW_UINT16 enumeration(TW_CAPABILITY& capability, TW_UINT16 type,
                         const TW_UINT32* items, TW_UINT32 size,
                         TW_UINT32 current, TW_UINT32 default_value);

    std::recursive_mutex dispatch_mutex_;
    State state_ = State::closed;
    TW_UINT16 condition_ = TWCC_SUCCESS;
    TW_ENTRYPOINT manager_{};
    TW_IDENTITY app_{}, self_{};
    DWORD owner_thread_ = 0;
    HWND window_ = nullptr;
    HWND scan_button_ = nullptr;
    HWND dpi_control_ = nullptr;
    HWND status_ = nullptr;
    HGLOBAL preview_image_ = nullptr;
    unsigned paper_ = 0;
    bool window_class_owned_ = false;
    HINSTANCE window_module_ = nullptr;
    bool settings_only_ = false;
    bool visible_ = false;
    FsuRequest settings_ = fsu_request(default_dpi);
    unsigned bitonal_mode_ = FSU_BINARY;
    bool previewing_ = false;
    TW_UINT16 mechanism_ = default_mechanism;
    TW_INT16 transfer_count_ = -1;
    unsigned delivered_ = 0;
    unsigned row_ = 0;
    Frame frame_;
    FsuStatus scan_result_ = FSU_OK;
#ifdef FSU_NATIVE_TWAIN
    TW_UINT16 extended_image_info(TW_EXTIMAGEINFO& extended);
    Frame second_stream_;
    std::vector<Barcode> barcodes_;
    bool extended_enabled_=true;
    ScanPanel panel_;
    fsu101::StartPress physical_start_;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> session_log_{nullptr, &std::fclose};
    void log_event(const char* name, unsigned first, unsigned second) {
        if (!session_log_) return;
        std::fprintf(session_log_.get(), "%llu ms  %s: %u, %u\n", GetTickCount64(), name, first, second);
        std::fflush(session_log_.get());
    }
#endif
    ScanWorker worker_;
    std::thread acquisition_;
    std::atomic_bool cancelled_{false};
};

void Source::set_status(const wchar_t* text)
{
    if (status_)
        SetWindowTextW(status_, text);
}

bool Source::create_window(HWND parent, bool visible)
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                           | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&window_proc), &module))
        return false;

    WNDCLASSW registration{};
    registration.hInstance = module;
    registration.lpfnWndProc = window_proc;
    registration.lpszClassName = window_class;
    registration.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    registration.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&registration))
        return false;
    window_class_owned_ = true;
    window_module_ = module;

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    int width = 765, height = 435;
#ifdef FSU_NATIVE_TWAIN
    if (visible) {
        style |= WS_THICKFRAME | WS_MAXIMIZEBOX | WS_CLIPCHILDREN;
        const auto size = ScanPanel::initial_size(parent, style);
        width = size.cx;
        height = size.cy;
    }
#endif
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, window_class, L"Canon FSU101",
                              style, CW_USEDEFAULT, CW_USEDEFAULT, width, height,
                              visible ? parent : HWND_MESSAGE, nullptr, module, this);
    if (!window_) {
        UnregisterClassW(window_class, module);
        window_class_owned_ = false;
        return false;
    }
    if (!visible)
        return true;

#ifdef FSU_NATIVE_TWAIN
    if (!panel_.create(window_, settings_, paper_, settings_only_)) {
        DestroyWindow(window_);
        UnregisterClassW(window_class, module);
        window_class_owned_ = false;
        window_ = nullptr;
        return false;
    }
    status_ = GetDlgItem(window_, status_control);
#else
    auto control = [&](const wchar_t* kind, const wchar_t* label, DWORD style,
                       int x, int y, int width, int height, int id = 0) {
        return CreateWindowW(kind, label, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
                             window_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), module, nullptr);
    };
    auto combo = [&](int id, int x, int y, int width) {
        return control(L"COMBOBOX", L"", WS_TABSTOP | CBS_DROPDOWNLIST, x, y, width, 220, id);
    };
    auto edit = [&](int id, int x, int y, int width, int value) {
        control(L"EDIT", L"", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, x, y, width, 23, id);
        SetDlgItemInt(window_, id, static_cast<UINT>(value), TRUE);
    };
    auto label = [&](const wchar_t* text, int x, int y, int width) {
        control(L"STATIC", text, 0, x, y, width, 22);
    };
    auto add_item = [](HWND list, const wchar_t* text) {
        SendMessageW(list, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    };

    label(L"Resolution", 15, 16, 105);
    dpi_control_ = combo(resolution_control, 118, 12, 245);
    for (unsigned dpi : resolutions)
        add_item(dpi_control_, (std::to_wstring(dpi) + L" dpi").c_str());
    SendMessageW(dpi_control_, CB_SETCURSEL,
                 std::find(resolutions.begin(), resolutions.end(), settings_.dpi) - resolutions.begin(), 0);

    label(L"Image mode", 15, 50, 105);
    HWND mode = combo(mode_control, 118, 46, 245);
    constexpr const wchar_t* labels[]{L"Grayscale",L"Color RGB (experimental)",L"Black & white",L"Error diffusion",L"Adaptive text"};
    for (unsigned i=0; i<std::size(labels); ++i) {
        add_item(mode,labels[i]);
        auto item=SendMessageW(mode,CB_GETCOUNT,0,0)-1;
        SendMessageW(mode,CB_SETITEMDATA,item,i);
        if (settings_.mode==i) SendMessageW(mode,CB_SETCURSEL,item,0);
    }

    label(L"Page size", 15, 84, 105);
    HWND size = combo(size_control, 118, 80, 245);
    for (const Paper& paper : papers)
        add_item(size, paper.label);
    SendMessageW(size, CB_SETCURSEL, paper_, 0);
    label(L"Custom crop (mm x10): left / top / width / height", 15, 118, 350);
    edit(crop_left, 15, 140, 76, 0);
    edit(crop_top, 102, 140, 76, 0);
    edit(crop_width, 190, 140, 76, 0);
    edit(crop_height, 277, 140, 86, 0);
    show_crop(settings_);

    label(L"Gamma x100", 15, 178, 106);
    label(L"Brightness", 190, 178, 108);
    label(L"Contrast", 15, 212, 105);
    label(L"Threshold", 190, 212, 108);
    edit(gamma_control, 118, 174, 54, settings_.gamma);
    edit(brightness_control, 307, 174, 56, settings_.brightness);
    edit(contrast_control, 118, 208, 54, settings_.contrast);
    edit(threshold_control, 307, 208, 56, settings_.threshold);

    control(L"BUTTON", L"Automatic border crop", WS_TABSTOP | BS_AUTOCHECKBOX,
            15, 245, 300, 22, automatic_control);
    control(L"BUTTON", L"Wait for scanner START (experimental)", WS_TABSTOP | BS_AUTOCHECKBOX,
            15, 271, 350, 23, button_control);
    CheckDlgButton(window_, automatic_control, (settings_.flags & FSU101_AUTO_CROP) ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(window_, button_control, (settings_.flags & FSU101_BUTTON_START) ? BST_CHECKED : BST_UNCHECKED);
    status_ = control(L"STATIC", L"Ready", 0, 15, 304, 355, 42);
    scan_button_ = control(L"BUTTON", settings_only_ ? L"Apply" : L"Scan",
                           WS_TABSTOP | BS_DEFPUSHBUTTON, 15, 351, 112, 30, scan_button);
    if (!settings_only_)
        control(L"BUTTON", L"Preview", WS_TABSTOP, 133, 351, 108, 30, preview_button);
    control(L"BUTTON", L"Close", WS_TABSTOP, 249, 351, 114, 30, close_button);

    if (!dpi_control_ || !mode || !size || !status_ || !scan_button_) {
        DestroyWindow(window_);
        UnregisterClassW(window_class, module);
        window_ = nullptr;
        window_class_owned_ = false;
        scan_button_ = dpi_control_ = status_ = nullptr;
        return false;
    }
#endif
    ShowWindow(window_, SW_SHOWNORMAL);
    return true;
}

LRESULT CALLBACK Source::window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* source = reinterpret_cast<Source*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!source)
        return DefWindowProcW(window, message, wp, lp);

#ifdef FSU_NATIVE_TWAIN
    LRESULT panel_result=0;
    if (source->visible_ && source->panel_.message(window, message, wp, lp, panel_result))
        return panel_result;
    if (message==WM_TIMER && wp==button_control) {
        if (source->visible_ && !source->settings_only_ && source->state_==State::enabled &&
            !source->acquisition_.joinable() &&
            (source->transfer_count_<0 || source->delivered_<unsigned(source->transfer_count_))) {
            std::uint8_t raw=0;
            if (source->worker_.poll_button(raw)) {
                const auto key=fsu101::button_state(raw);
                if (key==fsu101::Button::unknown || key==fsu101::Button::stop) source->physical_start_.reset();
                if (source->physical_start_.update(key) && !source->panel_.selecting_area() && source->read_settings())
                    source->start_scan(false,true);
            }
        }
        return 0;
    }
#endif
    if (message == scan_complete) {
        source->finish_scan();
        return 0;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wp) == close_button)) {
        source->request_close(MSG_CLOSEDSREQ);
        return 0;
    }
    if (!native_source && message == WM_PAINT && source->visible_) {
        source->paint(window);
        return 0;
    }
    if (message == WM_COMMAND && LOWORD(wp) == size_control && HIWORD(wp) == CBN_SELCHANGE) {
        const LRESULT selection = SendDlgItemMessageW(window, size_control, CB_GETCURSEL, 0, 0);
        if (selection >= 0 && static_cast<std::size_t>(selection) < papers.size()) {
            source->apply_paper(static_cast<unsigned>(selection));
            source->mark_controls(true);
        }
        return 0;
    }
    if (message == WM_COMMAND && HIWORD(wp) == BN_CLICKED
        && (LOWORD(wp) == scan_button || LOWORD(wp) == preview_button)) {
        if (!source->read_settings())
            return 0;
        if (source->settings_only_)
            source->request_close(MSG_CLOSEDSOK);
        else
            source->start_scan(LOWORD(wp) == preview_button);
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}

void Source::show_crop(const FsuRequest& settings)
{
    SetDlgItemInt(window_, crop_left, tenths_mm(settings.x), FALSE);
    SetDlgItemInt(window_, crop_top, tenths_mm(settings.y), FALSE);
    SetDlgItemInt(window_, crop_width, tenths_mm(settings.width), FALSE);
    SetDlgItemInt(window_, crop_height, tenths_mm(settings.height), FALSE);
}

void Source::apply_paper(unsigned index)
{
    paper_ = index;
    if (index != custom_paper) {
        settings_.x = settings_.y = 0;
        settings_.width = papers[index].width;
        settings_.height = papers[index].height;
    }
    if (window_)
        show_crop(settings_);
}

bool Source::apply_frame(const TW_FRAME& frame)
{
    const int left = geometry_from_inch(frame.Left);
    const int top = geometry_from_inch(frame.Top);
    const int right = geometry_from_inch(frame.Right);
    const int bottom = geometry_from_inch(frame.Bottom);
    if ((settings_.flags&FSU101_AMBIENT) && (right>int(FSU101_A4_WIDTH) || bottom>int(FSU101_A4_HEIGHT))) return false;
    if (left < 0 || top < 0 || right <= left || bottom <= top
        || !valid_frame(left, top, right - left, bottom - top))
        return false;

    settings_.x = static_cast<unsigned>(left);
    settings_.y = static_cast<unsigned>(top);
    settings_.width = static_cast<unsigned>(right - left);
    settings_.height = static_cast<unsigned>(bottom - top);
    paper_ = custom_paper;
    return true;
}

bool Source::read_settings()
{
#ifdef FSU_NATIVE_TWAIN
    if (!panel_.read(settings_, paper_)) {
        set_status(L"Check the crop and tone values. Open-cover scans must fit inside A4.");
        return false;
    }
    if (settings_.mode >= FSU_BINARY) bitonal_mode_ = settings_.mode;
    return true;
#else
    bool valid = true;
    auto number = [&](int control, bool signed_value) {
        BOOL parsed = FALSE;
        const UINT value = GetDlgItemInt(window_, control, &parsed, signed_value ? TRUE : FALSE);
        valid = valid && parsed;
        return value;
    };

    FsuRequest requested = settings_;
    const LRESULT dpi = SendMessageW(dpi_control_, CB_GETCURSEL, 0, 0);
    const LRESULT mode = SendDlgItemMessageW(window_, mode_control, CB_GETCURSEL, 0, 0);
    if (dpi < 0 || static_cast<std::size_t>(dpi) >= resolutions.size() || mode < 0 || mode > FSU_ADAPTIVE)
        return false;

    requested.dpi = resolutions[dpi];
    requested.mode = static_cast<unsigned>(SendDlgItemMessageW(window_, mode_control, CB_GETITEMDATA, mode, 0));
    requested.gamma = number(gamma_control, false);
    requested.brightness = static_cast<int>(number(brightness_control, true));
    requested.contrast = static_cast<int>(number(contrast_control, true));
    requested.threshold = number(threshold_control, false);
    if (paper_ == custom_paper) {
        const unsigned left = number(crop_left, false), top = number(crop_top, false);
        const unsigned width = number(crop_width, false), height = number(crop_height, false);
        valid = valid && left <= tenths_mm(bed_width) && top <= tenths_mm(bed_height)
            && width <= tenths_mm(bed_width) && height <= tenths_mm(bed_height);
        if (valid) {
            requested.x = millimeters(left);
            requested.y = millimeters(top);
            requested.width = width == tenths_mm(bed_width) ? bed_width : millimeters(width);
            requested.height = millimeters(height);
        }
    }
    requested.flags = 0;
    if (IsDlgButtonChecked(window_, automatic_control) == BST_CHECKED)
        requested.flags |= FSU101_AUTO_CROP;
    if (IsDlgButtonChecked(window_, button_control) == BST_CHECKED)
        requested.flags |= FSU101_BUTTON_START;

    if (!valid || !valid_frame(requested.x, requested.y, requested.width, requested.height)
        || requested.gamma < 50 || requested.gamma > 300 || requested.threshold > 255
        || requested.brightness < -100 || requested.brightness > 100
        || requested.contrast < -100 || requested.contrast > 100) {
        set_status(L"Check crop or tone values. Gamma 50-300; threshold 0-255; brightness and contrast -100 to 100.");
        return false;
    }
    settings_ = requested;
    if (settings_.mode >= FSU_BINARY)
        bitonal_mode_ = settings_.mode;
    return true;
#endif
}

void Source::mark_controls(bool enabled)
{
    if (!visible_)
        return;
#ifdef FSU_NATIVE_TWAIN
    panel_.enable(enabled);
#else
    for (int id : {scan_button, preview_button, resolution_control, mode_control, size_control,
                   automatic_control, button_control, gamma_control, brightness_control,
                   contrast_control, threshold_control, crop_left, crop_top, crop_width, crop_height}) {
        const bool is_crop = id >= crop_left && id <= crop_height;
        if (HWND item = GetDlgItem(window_, id))
            EnableWindow(item, enabled && (!is_crop || paper_ == custom_paper));
    }
#endif
}

void Source::clear_preview()
{
    if (preview_image_) {
        GlobalFree(preview_image_);
        preview_image_ = nullptr;
    }
}

void Source::paint(HWND window)
{
    PAINTSTRUCT paint{};
    HDC context = BeginPaint(window, &paint);
    const RECT panel{381, 12, 733, 382};
    FillRect(context, &panel, GetSysColorBrush(COLOR_WINDOW));
    auto* bitmap = preview_image_ ? static_cast<BITMAPINFO*>(GlobalLock(preview_image_)) : nullptr;
    if (bitmap) {
        const auto& header = bitmap->bmiHeader;
        int width = panel.right - panel.left - 8;
        int height = width * header.biHeight / header.biWidth;
        if (height > panel.bottom - panel.top - 8) {
            height = panel.bottom - panel.top - 8;
            width = height * header.biWidth / header.biHeight;
        }
        const auto* pixels = reinterpret_cast<const char*>(bitmap) + sizeof header
            + header.biClrUsed * sizeof(RGBQUAD);
        SetStretchBltMode(context, HALFTONE);
        StretchDIBits(context, panel.left + 4, panel.top + 4, width, height, 0, 0,
                      header.biWidth, header.biHeight, pixels, bitmap, DIB_RGB_COLORS, SRCCOPY);
        GlobalUnlock(preview_image_);
    }
    EndPaint(window, &paint);
}

void Source::notify(TW_UINT16 message)
{
    if (manager_.DSM_Entry)
        manager_.DSM_Entry(&self_, &app_, DG_CONTROL, DAT_NULL, message, nullptr);
}

void Source::request_close(TW_UINT16 message)
{
    if (state_ == State::enabled)
        abort_scan(true);
    notify(message);
}

void Source::start_scan(bool preview, bool physical_start)
{
    if (state_ != State::enabled || acquisition_.joinable())
        return;

#ifdef FSU_NATIVE_TWAIN
    physical_start_.reset();
#endif
    previewing_ = preview;
    mark_controls(false);
    FsuRequest request = settings_;
    if (physical_start) request.flags &= ~FSU101_BUTTON_START;
    if (preview) {
        request.flags = FSU101_PREVIEW;
#ifdef FSU_NATIVE_TWAIN
        request.flags |= settings_.flags & FSU101_AMBIENT;
        request.dpi = 150;
        request.x = request.y = 0;
        request.width = (request.flags&FSU101_AMBIENT) ? FSU101_A4_WIDTH : bed_width;
        request.height = (request.flags&FSU101_AMBIENT) ? FSU101_A4_HEIGHT : bed_height;
        request.mode = FSU_RGB;
        request.gamma = 100;
        request.brightness = request.contrast = 0;
#else
        request.mode = FSU_GRAY;
#endif
    }
#ifdef FSU_NATIVE_TWAIN
    log_event("Scan requested (dpi, pixel mode)", request.dpi, request.mode);
    log_event("Scan trigger (physical START, preview)", physical_start, preview);
    log_event("Scan options (flags, transfer mechanism)", request.flags, mechanism_);
    log_event("Scan origin (x, y in 1/1200 inch)", request.x, request.y);
    log_event("Scan extent (width, height in 1/1200 inch)", request.width, request.height);
#endif
    set_status(request.flags & FSU101_BUTTON_START ? L"Press scanner START. STOP cancels the wait."
               : preview ? L"Acquiring preview..." : L"Scanning...");
    cancelled_ = false;
    try {
        acquisition_ = std::thread([this, window = window_, request] {
            try {
#ifdef FSU_NATIVE_TWAIN
                second_stream_={};
                barcodes_.clear();
                FsuRequest optical=request;
                optical.flags &= ~(fsu_multistream|fsu_text_orientation|fsu_barcodes);
                scan_result_=worker_.scan(optical,frame_,cancelled_);
                if (scan_result_==FSU_OK && !(request.flags&FSU101_PREVIEW)) {
                    unsigned flags=request.flags;
                    if (flags&fsu_text_orientation)
                        flags|=text_orientation(frame_,cancelled_)<<FSU101_ROTATION_SHIFT;
                    prepare_output(frame_,flags);
                    if ((flags&fsu_barcodes) && extended_enabled_) barcodes_=detect_barcodes(frame_,cancelled_);
                    if ((flags&fsu_multistream) && frame_.mode==FSU_RGB &&
                        (transfer_count_<0 || delivered_+1<unsigned(transfer_count_)))
                        second_stream_=binary_copy(frame_,request.threshold);
                }
#else
                scan_result_ = worker_.scan(request, frame_, cancelled_);
#endif
            } catch (...) {
                worker_.close();
                scan_result_ = FSU_ACQUISITION_ERROR;
            }
            if (!cancelled_)
                PostMessageW(window, scan_complete, 0, 0);
        });
    } catch (...) {
        scan_result_ = FSU_ACQUISITION_ERROR;
        PostMessageW(window_, scan_complete, 0, 0);
    }
}

void Source::abort_scan(bool keep_idle_worker)
{
    const bool acquisition_pending = acquisition_.joinable();
    cancelled_ = true;
    if (acquisition_pending)
        acquisition_.join();
    MSG obsolete{};
    if (window_)
        while (PeekMessageW(&obsolete, window_, scan_complete, scan_complete, PM_REMOVE)) {}
    if (acquisition_pending || !keep_idle_worker)
        worker_.close();
    frame_ = {};
#ifdef FSU_NATIVE_TWAIN
    second_stream_={}; barcodes_.clear();
#endif
    row_ = 0;
}

void Source::finish_scan()
{
    if (acquisition_.joinable())
        acquisition_.join();
    if (state_ != State::enabled || cancelled_)
        return;

#ifdef FSU_NATIVE_TWAIN
    log_event("Acquisition result (FSU status, bytes)", scan_result_, static_cast<unsigned>(frame_.pixels.size()));
#endif
    if (scan_result_ == FSU_OK && previewing_) {
#ifdef FSU_NATIVE_TWAIN
        const bool shown=panel_.preview(std::move(frame_));
        frame_ = {};
        mark_controls(true);
        set_status(shown ? L"Preview ready. Adjust the scan area or press Scan." : L"Unable to display the preview.");
#else
        clear_preview();
        preview_image_ = build_dib(frame_);
        frame_ = {};
        mark_controls(true);
        set_status(preview_image_ ? L"Preview ready. Select Scan to transfer the final image."
                                 : L"Unable to display the preview.");
        InvalidateRect(window_, nullptr, FALSE);
#endif
        return;
    }
    if (scan_result_ == FSU_OK) {
        row_ = 0;
        state_ = State::ready;
        set_status(L"Transferring page...");
        notify(MSG_XFERREADY);
        return;
    }

    condition_ = scan_result_ == FSU_BUSY ? TWCC_MAXCONNECTIONS
        : scan_result_ == FSU_NO_SCANNER ? TWCC_CHECKDEVICEONLINE : TWCC_OPERATIONERROR;
    switch (scan_result_) {
    case FSU_STOPPED: set_status(L"Scanner trigger cancelled or timed out."); break;
    case FSU_NO_SCANNER: set_status(native_source ? L"Connect the FSU101 directly to Windows." : L"Scanner unavailable. Attach the FSU101 to Ubuntu in WSL."); break;
    case FSU_BUSY: set_status(L"Scanner in use. Close the other acquisition session."); break;
    default: set_status(native_source ? L"USB acquisition failed. Run fsu101-scan.exe --test-scan for the stage and error." : L"Acquisition failed. Check WSL and the Canon package."); break;
    }
    if (visible_) {
        mark_controls(true);
    } else {
        notify(MSG_CLOSEDSREQ);
    }
}

TW_UINT16 Source::enable(const TW_USERINTERFACE& ui, bool settings_only)
{
    if (state_ != State::open)
        return fail(TWCC_SEQERROR);
    settings_only_ = settings_only;
    visible_ = settings_only || ui.ShowUI != FALSE;
    delivered_ = 0;
#ifdef FSU_NATIVE_TWAIN
    log_event("Enable source (show UI, settings only)", visible_, settings_only_);
#endif
    if (!create_window(static_cast<HWND>(ui.hParent), visible_)) {
#ifdef FSU_NATIVE_TWAIN
        log_event("Create source window failed (Windows error, source state)", GetLastError(), static_cast<unsigned>(state_));
#endif
        return fail(TWCC_OPERATIONERROR);
    }

    state_ = State::enabled;
    mark_controls(true);
#ifdef FSU_NATIVE_TWAIN
    physical_start_.reset();
    if (visible_ && !settings_only_) {
        if (SetTimer(window_,button_control,40,nullptr))
            set_status(L"Ready. Press scanner START or select Scan.");
    }
#endif
    if (!visible_)
        start_scan();
    return TWRC_SUCCESS;
}

TW_HANDLE Source::allocate(TW_UINT32 bytes)
{
    return manager_.DSM_MemAllocate ? manager_.DSM_MemAllocate(bytes)
        : GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
}

void* Source::lock(TW_HANDLE handle)
{
    return manager_.DSM_MemLock ? manager_.DSM_MemLock(handle) : GlobalLock(handle);
}

void Source::unlock(TW_HANDLE handle)
{
    if (manager_.DSM_MemUnlock)
        manager_.DSM_MemUnlock(handle);
    else
        GlobalUnlock(handle);
}

void Source::free(TW_HANDLE handle)
{
    if (manager_.DSM_MemFree)
        manager_.DSM_MemFree(handle);
    else
        GlobalFree(handle);
}

TW_UINT16 Source::one_value(TW_CAPABILITY& capability, TW_UINT16 type, TW_UINT32 value)
{
    TW_HANDLE handle = allocate(sizeof(TW_ONEVALUE));
    if (!handle)
        return fail(TWCC_LOWMEMORY);
    auto* result = static_cast<TW_ONEVALUE*>(lock(handle));
    if (!result) {
        free(handle);
        return fail(TWCC_LOWMEMORY);
    }
    *result = {type, value};
    unlock(handle);
    capability.ConType = TWON_ONEVALUE;
    capability.hContainer = handle;
    return TWRC_SUCCESS;
}

TW_UINT16 Source::range(TW_CAPABILITY& capability, TW_UINT32 low, TW_UINT32 high,
                        TW_UINT32 step, TW_UINT32 current, TW_UINT32 default_value)
{
    TW_HANDLE handle = allocate(sizeof(TW_RANGE));
    if (!handle)
        return fail(TWCC_LOWMEMORY);
    auto* result = static_cast<TW_RANGE*>(lock(handle));
    if (!result) {
        free(handle);
        return fail(TWCC_LOWMEMORY);
    }
    *result = {TWTY_FIX32, low, high, step, default_value, current};
    unlock(handle);
    capability.ConType = TWON_RANGE;
    capability.hContainer = handle;
    return TWRC_SUCCESS;
}

TW_UINT16 Source::enumeration(TW_CAPABILITY& capability, TW_UINT16 type,
                             const TW_UINT32* items, TW_UINT32 size,
                             TW_UINT32 current, TW_UINT32 default_value)
{
    const unsigned item_size = type == TWTY_FIX32 ? sizeof(TW_FIX32) : sizeof(TW_UINT16);
    TW_HANDLE handle = allocate(offsetof(TW_ENUMERATION, ItemList) + size * item_size);
    if (!handle)
        return fail(TWCC_LOWMEMORY);

    auto* values = static_cast<TW_ENUMERATION*>(lock(handle));
    if (!values) {
        free(handle);
        return fail(TWCC_LOWMEMORY);
    }
    values->ItemType = type;
    values->NumItems = size;
    values->CurrentIndex = 0;
    values->DefaultIndex = 0;
    for (unsigned index = 0; index < size; ++index) {
        if (items[index] == current)
            values->CurrentIndex = index;
        if (items[index] == default_value)
            values->DefaultIndex = index;
        std::memcpy(values->ItemList + index * item_size, &items[index], item_size);
    }
    unlock(handle);
    capability.ConType = TWON_ENUMERATION;
    capability.hContainer = handle;
    return TWRC_SUCCESS;
}

TW_UINT16 Source::frame_capability(TW_CAPABILITY& capability, TW_UINT16 message)
{
    constexpr auto operations = TWQC_GET | TWQC_GETCURRENT | TWQC_GETDEFAULT | TWQC_SET | TWQC_RESET;
    if (message == MSG_QUERYSUPPORT)
        return one_value(capability, TWTY_UINT32, operations);

    if (message == MSG_SET || message == MSG_RESET) {
        if (state_ != State::open)
            return fail(TWCC_SEQERROR);
        if (message == MSG_RESET) {
            apply_paper((settings_.flags&FSU101_AMBIENT) ? 1u : 0u);
        } else {
            if (!capability.hContainer || (capability.ConType != TWON_ARRAY
                                          && capability.ConType != TWON_ONEVALUE))
                return fail(TWCC_BADVALUE);

            const bool array = capability.ConType == TWON_ARRAY;
            const auto offset = array ? offsetof(TW_ARRAY, ItemList) : offsetof(TW_ONEVALUE, Item);
            if (GlobalSize(capability.hContainer) < offset + sizeof(TW_FRAME))
                return fail(TWCC_BADVALUE);
            const auto* container = static_cast<const std::uint8_t*>(lock(capability.hContainer));
            if (!container)
                return fail(TWCC_BADVALUE);
            const auto* header = reinterpret_cast<const TW_ARRAY*>(container);
            const bool valid = header->ItemType == TWTY_FRAME && (!array || header->NumItems == 1);
            TW_FRAME frame{};
            if (valid)
                std::memcpy(&frame, container + offset, sizeof frame);
            unlock(capability.hContainer);
            if (!valid || !apply_frame(frame))
                return fail(TWCC_BADVALUE);
            return TWRC_SUCCESS;
        }
    } else if (message != MSG_GET && message != MSG_GETCURRENT && message != MSG_GETDEFAULT) {
        return fail(TWCC_CAPBADOPERATION);
    }

    TW_HANDLE handle = allocate(offsetof(TW_ARRAY, ItemList) + sizeof(TW_FRAME));
    if (!handle)
        return fail(TWCC_LOWMEMORY);
    auto* array = static_cast<TW_ARRAY*>(lock(handle));
    if (!array) {
        free(handle);
        return fail(TWCC_LOWMEMORY);
    }

    array->ItemType = TWTY_FRAME;
    array->NumItems = 1;
    const TW_FRAME frame = selected_frame(message == MSG_GETDEFAULT ? fsu_request(default_dpi) : settings_);
    std::memcpy(array->ItemList, &frame, sizeof frame);
    unlock(handle);
    capability.ConType = TWON_ARRAY;
    capability.hContainer = handle;
    return TWRC_SUCCESS;
}

TW_UINT16 Source::get_capability(TW_CAPABILITY& capability, TW_UINT16 message)
{
    if (state_ == State::closed)
        return fail(TWCC_SEQERROR);
    if (capability.Cap == ICAP_FRAMES)
        return frame_capability(capability, message);
    if (capability.Cap == CAP_SUPPORTEDCAPS
#ifdef FSU_NATIVE_TWAIN
        || capability.Cap==ICAP_SUPPORTEDEXTIMAGEINFO || capability.Cap==ICAP_SUPPORTEDBARCODETYPES
#endif
        ) {
        const bool supported_caps=capability.Cap==CAP_SUPPORTEDCAPS;
        if (message == MSG_QUERYSUPPORT)
            return one_value(capability,TWTY_UINT32,supported_caps ? TWQC_GET : TWQC_GET|TWQC_GETCURRENT|TWQC_GETDEFAULT);
        if (message != MSG_GET && (supported_caps || (message!=MSG_GETCURRENT && message!=MSG_GETDEFAULT)))
            return fail(TWCC_CAPBADOPERATION);

        std::span<const TW_UINT16> items=capabilities;
#ifdef FSU_NATIVE_TWAIN
        static constexpr TW_UINT16 metadata[]{TWEI_BARCODECOUNT,TWEI_BARCODETYPE,TWEI_BARCODEX,TWEI_BARCODEY,
            TWEI_BARCODEROTATION,TWEI_BARCODETEXT,TWEI_BARCODETEXTLENGTH};
        static constexpr TW_UINT16 types[]{TWBT_3OF9,TWBT_EAN8,TWBT_EAN13,TWBT_UPCA};
        if (capability.Cap==ICAP_SUPPORTEDEXTIMAGEINFO) items=metadata;
        if (capability.Cap==ICAP_SUPPORTEDBARCODETYPES) items=types;
#endif
        TW_HANDLE handle = allocate(offsetof(TW_ARRAY, ItemList) + static_cast<TW_UINT32>(items.size_bytes()));
        if (!handle)
            return fail(TWCC_LOWMEMORY);
        auto* array = static_cast<TW_ARRAY*>(lock(handle));
        if (!array) {
            free(handle);
            return fail(TWCC_LOWMEMORY);
        }
        array->ItemType = TWTY_UINT16;
        array->NumItems = static_cast<TW_UINT32>(items.size());
        std::memcpy(array->ItemList, items.data(), items.size_bytes());
        unlock(handle);
        capability.ConType = TWON_ARRAY;
        capability.hContainer = handle;
        return TWRC_SUCCESS;
    }

    TW_UINT16 type = TWTY_UINT16;
    TW_UINT32 current = 0, default_value = 0;
    bool writable = false;
    const TW_UINT32* choices = nullptr;
    TW_UINT32 choice_count = 0;
    std::array<TW_UINT32, resolutions.size()> resolution_items{};
    std::transform(resolutions.begin(), resolutions.end(), resolution_items.begin(),
                   [](unsigned dpi) { return fixed_item(dpi); });
    constexpr TW_UINT32 modes[] = {TWPT_BW, TWPT_GRAY, TWPT_RGB};
    constexpr TW_UINT32 bitonal_options[] = {TWBR_THRESHOLD, TWBR_DIFFUSION, TWBR_DYNAMICTHRESHOLD};
    constexpr TW_UINT32 sizes[] = {TWSS_NONE, TWSS_USLETTER, TWSS_A4, TWSS_A5,
                                   TWSS_JISB5, TWSS_JISB6,
#ifdef FSU_NATIVE_TWAIN
                                   TWSS_USLEGAL,
#endif
                                   TWSS_MAXSIZE};
    TW_UINT32 low = 0, high = 0, step = 0;
    bool has_range = false;
    constexpr TW_UINT32 mechanisms[] = {TWSX_NATIVE, TWSX_MEMORY};
#ifdef FSU_NATIVE_TWAIN
    unsigned flag=0;
    for (const auto& option:document_toggles) if (option.cap==capability.Cap) flag=option.flag;
    constexpr TW_UINT32 bools[]{0,1}, inks[]{0,1,2,3,4,5,6}, filters[]{TWIF_NONE,TWIF_LOWPASS,TWIF_HIGHPASS};
    const TW_UINT32 turns[]{fixed_item(0),fixed_item(90),fixed_item(180),fixed_item(270)};
    if (flag) {
        type=TWTY_BOOL; current=(settings_.flags&flag)!=0; writable=true; choices=bools; choice_count=2;
    } else
#endif
    switch (capability.Cap) {
#ifdef FSU_NATIVE_TWAIN
    case ICAP_IMAGEFILTER:
        choices=filters; choice_count=3; writable=true;
        current=(settings_.flags&FSU101_DESCREEN) ? TWIF_LOWPASS : (settings_.flags&FSU101_SHARPEN) ? TWIF_HIGHPASS : TWIF_NONE;
        break;
    case cap_ink:
        choices=inks; choice_count=7; current=(settings_.flags&FSU101_INK_MASK)>>FSU101_INK_SHIFT; writable=true; break;
    case ICAP_ROTATION:
        type=TWTY_FIX32; choices=turns; choice_count=4; writable=true;
        current=turns[(settings_.flags&FSU101_ROTATION_MASK)>>FSU101_ROTATION_SHIFT]; break;
    case ICAP_EXTIMAGEINFO: type=TWTY_BOOL; writable=true; current=extended_enabled_; default_value=TRUE; break;
    case ICAP_AUTOMATICCOLORNONCOLORPIXELTYPE: current=TWPT_GRAY; writable=true; break;
#endif
    case CAP_XFERCOUNT:
        type = TWTY_INT16;
        current = static_cast<TW_UINT16>(transfer_count_);
        default_value = UINT16_MAX;
        writable = true;
        break;
    case ICAP_XRESOLUTION:
    case ICAP_YRESOLUTION:
        type = TWTY_FIX32;
        current = fixed_item(settings_.dpi);
        default_value = fixed_item(default_dpi);
        choices = resolution_items.data();
        choice_count = static_cast<TW_UINT32>(resolution_items.size());
        writable = true;
        break;
    case ICAP_XFERMECH:
        current = mechanism_;
        default_value = default_mechanism;
        choices = mechanisms;
        choice_count = 2;
        writable = true;
        break;
    case CAP_UICONTROLLABLE: type = TWTY_BOOL; current = TRUE; break;
    case CAP_FEEDERLOADED: type = TWTY_BOOL; break;
    case CAP_DUPLEX: current = TWDX_NONE; break;
    case CAP_INDICATORS:
    case CAP_FEEDERENABLED:
    case CAP_DUPLEXENABLED: type = TWTY_BOOL; writable = true; break;
    case ICAP_UNDEFINEDIMAGESIZE:
    case ICAP_AUTOMATICBORDERDETECTION:
        type = TWTY_BOOL;
        current = (settings_.flags & FSU101_AUTO_CROP) != 0;
        writable = capability.Cap == ICAP_AUTOMATICBORDERDETECTION;
        break;
    case ICAP_COMPRESSION: current = TWCP_NONE; writable = true; break;
    case ICAP_PIXELTYPE:
        current = pixel_type(settings_.mode);
        default_value = TWPT_GRAY;
        choices = modes;
        choice_count = 3;
        writable = true;
        break;
    case ICAP_UNITS: current = TWUN_INCHES; writable = true; break;
    case ICAP_SUPPORTEDSIZES:
        current = papers[paper_].capability;
        default_value = TWSS_USLETTER;
        choices = sizes;
        choice_count = static_cast<TW_UINT32>(std::size(sizes));
        writable = true;
        break;
    case ICAP_PHYSICALWIDTH:
    case ICAP_PHYSICALHEIGHT: {
        type = TWTY_FIX32;
        const auto dimension = inch_from_geometry(capability.Cap == ICAP_PHYSICALWIDTH
                                                   ? bed_width : bed_height);
        current = fixed_item(dimension.Whole, dimension.Frac);
        break;
    }
    case ICAP_XNATIVERESOLUTION:
    case ICAP_YNATIVERESOLUTION: type = TWTY_FIX32; current = fixed_item(1200); break;
    case ICAP_BITDEPTH:
        current = sample_bits(settings_.mode) * samples_per_pixel(settings_.mode);
        writable = true;
        break;
    case ICAP_BITORDER: current = TWBO_MSBFIRST; writable = true; break;
    case ICAP_MAXFRAMES: current = 1; break;
    case ICAP_BITDEPTHREDUCTION:
        current = bitonal_options[bitonal_mode_ - FSU_BINARY];
        default_value = TWBR_THRESHOLD;
        choices = bitonal_options;
        choice_count = 3;
        writable = true;
        break;
    case ICAP_GAMMA:
        type = TWTY_FIX32;
        has_range = writable = true;
        low = scaled_item(50);
        high = scaled_item(300);
        step = scaled_item(1);
        current = scaled_item(settings_.gamma);
        default_value = scaled_item(110);
        break;
    case ICAP_BRIGHTNESS:
    case ICAP_CONTRAST:
        type = TWTY_FIX32;
        has_range = writable = true;
        low = scaled_item(-100000);
        high = scaled_item(100000);
        step = scaled_item(1000);
        current = scaled_item(1000 * (capability.Cap == ICAP_BRIGHTNESS
                                     ? settings_.brightness : settings_.contrast));
        break;
    case ICAP_THRESHOLD:
        type = TWTY_FIX32;
        has_range = writable = true;
        low = fixed_item(0);
        high = fixed_item(255);
        step = fixed_item(1);
        current = fixed_item(settings_.threshold);
        default_value = fixed_item(128);
        break;
    case ICAP_PIXELFLAVOR: current = TWPF_CHOCOLATE; writable = true; break;
    case ICAP_PLANARCHUNKY: current = TWPC_CHUNKY; writable = true; break;
    default:
        if (message == MSG_QUERYSUPPORT)
            return one_value(capability, TWTY_UINT32, 0);
        return fail(TWCC_CAPUNSUPPORTED);
    }
    if (!choices && !has_range && capability.Cap != ICAP_EXTIMAGEINFO && capability.Cap != CAP_XFERCOUNT
        && capability.Cap != ICAP_AUTOMATICBORDERDETECTION)
        default_value = current;

    if (message == MSG_QUERYSUPPORT) {
        const TW_UINT32 query = TWQC_GET | TWQC_GETCURRENT | TWQC_GETDEFAULT
            | (writable ? TWQC_SET | TWQC_RESET : 0);
        return one_value(capability, TWTY_UINT32, query);
    }
    if (message == MSG_GET && has_range)
        return range(capability, low, high, step, current, default_value);
    if (message == MSG_GET && choices)
        return enumeration(capability, type, choices, choice_count, current, default_value);
    if (message == MSG_GET || message == MSG_GETCURRENT || message == MSG_GETDEFAULT)
        return one_value(capability, type, message == MSG_GETDEFAULT ? default_value : current);
    if (!writable || (message != MSG_SET && message != MSG_RESET))
        return fail(TWCC_CAPBADOPERATION);
    if (state_ != State::open)
        return fail(TWCC_SEQERROR);

    TW_UINT32 requested = default_value;
    if (message == MSG_SET) {
        if (capability.ConType != TWON_ONEVALUE || !capability.hContainer)
            return fail(TWCC_BADVALUE);
        auto* value = static_cast<TW_ONEVALUE*>(lock(capability.hContainer));
        if (!value)
            return fail(TWCC_BADVALUE);
        const bool valid_type = value->ItemType == type;
        requested = value->Item;
        unlock(capability.hContainer);
        if (!valid_type)
            return fail(TWCC_BADVALUE);
        if (type != TWTY_FIX32)
            requested &= UINT16_MAX;
    }

    if (has_range && (item_to_scaled(requested) < item_to_scaled(low)
                      || item_to_scaled(requested) > item_to_scaled(high)))
        return fail(TWCC_BADVALUE);
    if (choices && std::find(choices, choices + choice_count, requested) == choices + choice_count)
        return fail(TWCC_BADVALUE);
#ifdef FSU_NATIVE_TWAIN
    if (flag) {
        if (flag==FSU101_AMBIENT && requested && !fits_ambient(settings_)) apply_paper(1);
        toggle_document(settings_,flag,requested!=0);
    } else
#endif
    switch (capability.Cap) {
#ifdef FSU_NATIVE_TWAIN
    case ICAP_EXTIMAGEINFO:
        if (requested>1) return fail(TWCC_BADVALUE);
        extended_enabled_=requested!=0; break;
    case ICAP_IMAGEFILTER:
        settings_.flags &= ~(FSU101_SHARPEN|FSU101_DESCREEN);
        if (requested!=TWIF_NONE) settings_.flags |= requested==TWIF_LOWPASS ? FSU101_DESCREEN : FSU101_SHARPEN;
        break;
    case cap_ink:
        settings_.flags=(settings_.flags&~FSU101_INK_MASK)|(requested<<FSU101_INK_SHIFT); break;
    case ICAP_ROTATION:
        settings_.flags=(settings_.flags&~(FSU101_ROTATION_MASK|fsu_text_orientation))|
            (((requested&UINT16_MAX)/90)<<FSU101_ROTATION_SHIFT); break;
#endif
    case CAP_XFERCOUNT:
        if (requested != UINT16_MAX && (requested == 0 || requested > INT16_MAX))
            return fail(TWCC_BADVALUE);
        transfer_count_ = static_cast<TW_INT16>(requested);
        break;
    case ICAP_XFERMECH:
        mechanism_ = static_cast<TW_UINT16>(requested);
        break;
    case ICAP_XRESOLUTION:
    case ICAP_YRESOLUTION:
        settings_.dpi = requested & UINT16_MAX;
        break;
    case ICAP_PIXELTYPE:
        if (requested == TWPT_RGB)
            settings_.mode = FSU_RGB;
        else if (requested == TWPT_GRAY)
            settings_.mode = FSU_GRAY;
        else
            settings_.mode = bitonal_mode_;
#ifdef FSU_NATIVE_TWAIN
        if (settings_.mode!=FSU_RGB) settings_.flags &= ~(fsu_multistream|FSU101_AUTO_COLOR);
#endif
        break;
    case ICAP_BITDEPTHREDUCTION:
        bitonal_mode_ = FSU_BINARY + static_cast<unsigned>(
            std::find(choices, choices + choice_count, requested) - choices);
        if (settings_.mode >= FSU_BINARY)
            settings_.mode = bitonal_mode_;
        break;
    case ICAP_SUPPORTEDSIZES:
        if (requested == TWSS_NONE) {
            paper_ = custom_paper;
        } else {
            const auto found = std::find_if(papers.begin(), papers.end(), [&](const Paper& paper) {
                return paper.capability == requested;
            });
            if ((settings_.flags&FSU101_AMBIENT) && (found->width>FSU101_A4_WIDTH || found->height>FSU101_A4_HEIGHT)) return fail(TWCC_BADVALUE);
            apply_paper(static_cast<unsigned>(found - papers.begin()));
        }
        break;
    case ICAP_AUTOMATICBORDERDETECTION:
        if (requested > 1)
            return fail(TWCC_BADVALUE);
        settings_.flags = (settings_.flags & ~FSU101_AUTO_CROP) | (requested ? FSU101_AUTO_CROP : 0u);
        break;
    case ICAP_GAMMA: settings_.gamma = static_cast<unsigned>(item_to_scaled(requested)); break;
    case ICAP_BRIGHTNESS: settings_.brightness = item_to_scaled(requested) / 1000; break;
    case ICAP_CONTRAST: settings_.contrast = item_to_scaled(requested) / 1000; break;
    case ICAP_THRESHOLD: settings_.threshold = (requested & 0xffffu) + ((requested >> 16) >= 32768u); break;
    default:
        if (requested != current)
            return fail(TWCC_BADVALUE);
        break;
    }

    if (message == MSG_RESET)
        return one_value(capability, type, requested);
    return TWRC_SUCCESS;
}

TW_UINT16 Source::pending(TW_PENDINGXFERS& pending, TW_UINT16 message)
{
    if (state_ < State::enabled)
        return fail(TWCC_SEQERROR);
    pending.Count = state_ >= State::ready ? 1 : 0;
#ifdef FSU_NATIVE_TWAIN
    if (pending.Count && !second_stream_.pixels.empty()) ++pending.Count;
#endif
    pending.EOJ = 0;
    if (message == MSG_GET)
        return TWRC_SUCCESS;
    if (message == MSG_ENDXFER) {
        if (state_ != State::transferring || row_ != frame_.height)
            return fail(TWCC_SEQERROR);
        ++delivered_;
#ifdef FSU_NATIVE_TWAIN
        log_event("Application accepted page (width, height)", frame_.width, frame_.height);
        const bool preview_failed=visible_ && !settings_only_ && !panel_.scanned_page(std::move(frame_));
        if (preview_failed) log_event("Could not display the accepted page",frame_.width,frame_.height);
        if (!second_stream_.pixels.empty()) {
            frame_=std::move(second_stream_); second_stream_={};
            row_=0; state_=State::ready; pending.Count=1;
            return TWRC_SUCCESS;
        }
        barcodes_.clear();
#endif
        frame_ = {};
        row_ = 0;
        state_ = State::enabled;
        pending.Count = 0;
        const bool another_page = visible_ && (transfer_count_ < 0 || delivered_ < unsigned(transfer_count_));
        if (another_page) {
            mark_controls(true);
            set_status(native_source ? L"Page sent. Press scanner START or select Scan for the next page."
                                     : L"Page sent. Turn the page, then select Scan.");
        } else {
            set_status(L"Page sent.");
        }
#ifdef FSU_NATIVE_TWAIN
        if (preview_failed) set_status(L"Page sent. The preview could not display this page.");
#endif
        return TWRC_SUCCESS;
    }
    if (message == MSG_RESET) {
        abort_scan();
        state_ = State::enabled;
        pending.Count = 0;
        if (visible_ && !settings_only_) {
            mark_controls(true);
            set_status(L"Ready");
        }
        return TWRC_SUCCESS;
    }
    return fail(TWCC_BADPROTOCOL);
}

#ifdef FSU_NATIVE_TWAIN
TW_UINT16 Source::extended_image_info(TW_EXTIMAGEINFO& extended)
{
    if (state_!=State::transferring) return fail(TWCC_SEQERROR);
    if (!extended_enabled_) return fail(TWCC_CAPBADOPERATION);
    for (TW_UINT32 i=0;i<extended.NumInfos;++i) {
        auto& field=extended.Info[i];
        field.ItemType=TWTY_UINT32; field.Item=0; field.NumItems=0;
        field.ReturnCode=TWRC_SUCCESS;
        if (field.InfoID==TWEI_BARCODECOUNT) {
            field.Item=(settings_.flags&fsu_barcodes) ? barcodes_.size() : UINT32_MAX;
            field.NumItems=1; continue;
        }
        if (field.InfoID!=TWEI_BARCODETYPE && field.InfoID!=TWEI_BARCODEX && field.InfoID!=TWEI_BARCODEY &&
            field.InfoID!=TWEI_BARCODEROTATION && field.InfoID!=TWEI_BARCODETEXT && field.InfoID!=TWEI_BARCODETEXTLENGTH) {
            field.ReturnCode=TWRC_INFONOTSUPPORTED; continue;
        }
        if (barcodes_.empty()) { field.ReturnCode=TWRC_DATANOTAVAILABLE; continue; }
        std::vector<TW_UINT32> numbers;
        std::string text;
        for (const auto& code:barcodes_) {
            switch (field.InfoID) {
            case TWEI_BARCODETYPE: numbers.push_back(code.type); break;
            case TWEI_BARCODEX: numbers.push_back(code.x); break;
            case TWEI_BARCODEY: numbers.push_back(code.y); break;
            case TWEI_BARCODEROTATION: numbers.push_back(code.rotation); break;
            case TWEI_BARCODETEXTLENGTH: numbers.push_back(static_cast<TW_UINT32>(code.text.size())); break;
            case TWEI_BARCODETEXT: text+=code.text; break;
            }
        }
        field.NumItems=static_cast<TW_UINT16>(barcodes_.size());
        auto bytes=numbers.size()*sizeof(TW_UINT32);
        if (bytes && bytes<=sizeof(field.Item)) { std::memcpy(&field.Item,numbers.data(),bytes); continue; }
        if (!text.empty()) { field.ItemType=TWTY_HANDLE; bytes=text.size()+1; }
        TW_HANDLE h=allocate(static_cast<TW_UINT32>(bytes));
        void* dst=h ? lock(h) : nullptr;
        if (!dst) {
            if (h) free(h);
            field.NumItems=0; field.ReturnCode=TWRC_DATANOTAVAILABLE; continue;
        }
        if (!text.empty()) std::memcpy(dst,text.c_str(),bytes);
        else std::memcpy(dst,numbers.data(),bytes);
        unlock(h); field.Item=reinterpret_cast<TW_UINTPTR>(h);
    }
    return TWRC_SUCCESS;
}
#endif

TW_UINT16 Source::image_info(TW_IMAGEINFO& info)
{
    if (state_ < State::ready)
        return fail(TWCC_SEQERROR);

    info = {};
    info.XResolution = info.YResolution = fixed(frame_.dpi);
    info.ImageWidth = frame_.width;
    info.ImageLength = frame_.height;
    info.SamplesPerPixel = static_cast<TW_INT16>(samples_per_pixel(frame_.mode));
    const auto bits = static_cast<TW_INT16>(sample_bits(frame_.mode));
    for (int channel = 0; channel < info.SamplesPerPixel; ++channel)
        info.BitsPerSample[channel] = bits;
    info.BitsPerPixel = info.SamplesPerPixel * bits;
    info.PixelType = pixel_type(frame_.mode);
    info.Compression = TWCP_NONE;
    return TWRC_SUCCESS;
}

TW_UINT16 Source::native_image(TW_HANDLE& destination)
{
    if (state_ != State::ready || mechanism_ != TWSX_NATIVE)
        return fail(TWCC_SEQERROR);

    HGLOBAL bitmap = build_dib(frame_);
    if (!bitmap)
        return fail(TWCC_LOWMEMORY);

    destination = bitmap;
    row_ = frame_.height;
    state_ = State::transferring;
    return TWRC_XFERDONE;
}

TW_UINT16 Source::memory_image(TW_IMAGEMEMXFER& destination)
{
    if (state_ < State::ready || mechanism_ != TWSX_MEMORY || row_ >= frame_.height)
        return fail(TWCC_SEQERROR);

    auto& memory = destination.Memory;
    const unsigned stride = fsu_stride(frame_.width, frame_.mode);
    if (memory.Length < stride || !memory.TheMem
        || !(memory.Flags & TWMF_APPOWNS)
        || (memory.Flags & (TWMF_POINTER | TWMF_HANDLE)) == 0
        || (memory.Flags & (TWMF_POINTER | TWMF_HANDLE)) == (TWMF_POINTER | TWMF_HANDLE))
        return fail(TWCC_BADVALUE);

    const bool use_handle = (memory.Flags & TWMF_HANDLE) != 0;
    void* buffer = use_handle ? lock(memory.TheMem) : memory.TheMem;
    if (!buffer)
        return fail(TWCC_BADVALUE);
    const unsigned rows = std::min<unsigned>(frame_.height - row_, memory.Length / stride);
    const unsigned bytes = rows * stride;
    std::memcpy(buffer, frame_.pixels.data() + std::size_t(row_) * stride, bytes);
    if (use_handle)
        unlock(memory.TheMem);

    destination.Compression = TWCP_NONE;
    destination.BytesPerRow = stride;
    destination.Columns = frame_.width;
    destination.Rows = rows;
    destination.XOffset = 0;
    destination.YOffset = row_;
    destination.BytesWritten = bytes;
    row_ += rows;
    state_ = State::transferring;
    return row_ == frame_.height ? TWRC_XFERDONE : TWRC_SUCCESS;
}

TW_UINT16 Source::dispatch(const TW_IDENTITY* app, TW_UINT32 group, TW_UINT16 data,
                           TW_UINT16 message, void* argument)
{
    const std::lock_guard guard(dispatch_mutex_);
    if (group == DG_CONTROL && data == DAT_IDENTITY && message == MSG_GET && argument) {
        auto& id = *static_cast<TW_IDENTITY*>(argument);
        const auto requested_id = id.Id;
        id = identity();
        id.Id = requested_id;
        return TWRC_SUCCESS;
    }
    if (owner_thread_ && owner_thread_ != GetCurrentThreadId())
        return TWRC_FAILURE;
    if (group == DG_CONTROL && data == DAT_STATUS && message == MSG_GET && argument) {
        *static_cast<TW_STATUS*>(argument) = {};
        static_cast<TW_STATUS*>(argument)->ConditionCode = condition_;
        condition_ = TWCC_SUCCESS;
        return TWRC_SUCCESS;
    }

    if (group == DG_CONTROL && data == DAT_ENTRYPOINT && message == MSG_SET && argument) {
        if (state_ != State::closed)
            return fail(TWCC_SEQERROR);
        const auto& entry = *static_cast<TW_ENTRYPOINT*>(argument);
        if (entry.Size < sizeof(TW_ENTRYPOINT) || !entry.DSM_Entry)
            return fail(TWCC_BADVALUE);
        manager_ = entry;
        return TWRC_SUCCESS;
    }

    if (group == DG_CONTROL && data == DAT_IDENTITY && message == MSG_OPENDS && argument && app) {
        if (state_ != State::closed)
            return fail(TWCC_MAXCONNECTIONS);
#ifdef FSU_NATIVE_TWAIN
        session_log_.reset(fsu_open_session_log(L"FSU101-last-twain.log", "TWAIN source"));
        if (session_log_) {
            std::fprintf(session_log_.get(), "Open source: %.*s, TWAIN %u.%u, %zu-bit host, manager via %s\n",
                         static_cast<int>(sizeof(app->ProductName)), app->ProductName,
                         app->ProtocolMajor, app->ProtocolMinor, sizeof(void*) * 8,
                         manager_.DSM_Entry ? "DAT_ENTRYPOINT" : "TWAIN_32.dll");
            std::fflush(session_log_.get());
        }
#endif
        if (!manager_.DSM_Entry)
            manager_.DSM_Entry = legacy_manager_entry();
        if (!manager_.DSM_Entry) {
#ifdef FSU_NATIVE_TWAIN
            log_event("Manager entry point unavailable (TWAIN condition, app ID)", TWCC_BADPROTOCOL, app->Id);
            session_log_.reset();
#endif
            return fail(TWCC_BADPROTOCOL);
        }
        app_ = *app;
        self_ = identity();
        self_.Id = static_cast<TW_IDENTITY*>(argument)->Id;
        owner_thread_ = GetCurrentThreadId();
        settings_ = fsu_request(default_dpi);
#ifdef FSU_NATIVE_TWAIN
        extended_enabled_=true;
#endif
        bitonal_mode_ = FSU_BINARY;
        paper_ = 0;
        mechanism_ = default_mechanism;
        transfer_count_ = -1;
        delivered_ = 0;
        condition_ = TWCC_SUCCESS;
        state_ = State::open;
        return TWRC_SUCCESS;
    }

    if (state_ == State::closed || !app || app->Id != app_.Id)
        return fail(TWCC_SEQERROR);
    if (group == DG_CONTROL && data == DAT_IDENTITY && message == MSG_CLOSEDS) {
        if (state_ != State::open)
            return fail(TWCC_SEQERROR);
        abort_scan();
        state_ = State::closed;
        owner_thread_ = 0;
        manager_ = {};
#ifdef FSU_NATIVE_TWAIN
        log_event("Close source (pages delivered, app ID)", delivered_, app_.Id);
        session_log_.reset();
#endif
        return TWRC_SUCCESS;
    }
    if (!argument)
        return fail(TWCC_BADVALUE);

    if (group == DG_CONTROL) {
        switch (data) {
        case DAT_CAPABILITY: {
            auto& cap = *static_cast<TW_CAPABILITY*>(argument);
            const auto result = get_capability(cap, message);
#ifdef FSU_NATIVE_TWAIN
            if (result == TWRC_FAILURE && session_log_) {
                std::fprintf(session_log_.get(), "Capability 0x%04x, message 0x%04x, TWAIN condition %u\n",
                             cap.Cap, message, condition_);
                std::fflush(session_log_.get());
            }
#endif
            return result;
        }
        case DAT_PENDINGXFERS: return pending(*static_cast<TW_PENDINGXFERS*>(argument), message);
        case DAT_USERINTERFACE:
            if (message == MSG_ENABLEDS || message == MSG_ENABLEDSUIONLY) {
                auto& ui = *static_cast<TW_USERINTERFACE*>(argument);
                ui.ModalUI = FALSE;
                return enable(ui, message == MSG_ENABLEDSUIONLY);
            }
            if (message != MSG_DISABLEDS || state_ != State::enabled)
                return fail(TWCC_SEQERROR);
#ifdef FSU_NATIVE_TWAIN
            KillTimer(window_,button_control);
            log_event("Disable source (pages delivered, acquisition pending)", delivered_, acquisition_.joinable());
#endif
            abort_scan(!native_source);
            clear_preview();
            DestroyWindow(window_);
            if (window_class_owned_)
                UnregisterClassW(window_class, window_module_);
            window_class_owned_ = false;
            window_ = scan_button_ = dpi_control_ = status_ = nullptr;
            state_ = State::open;
            return TWRC_SUCCESS;
        case DAT_EVENT:
            if (message == MSG_PROCESSEVENT && state_ >= State::enabled) {
                static_cast<TW_EVENT*>(argument)->TWMessage = MSG_NULL;
#ifdef FSU_NATIVE_TWAIN
                auto* msg = static_cast<MSG*>(static_cast<TW_EVENT*>(argument)->pEvent);
                if (visible_ && msg && panel_.handle_wheel_event(*msg)) return TWRC_DSEVENT;
                if (visible_ && msg && (msg->hwnd == window_ || IsChild(window_, msg->hwnd)) &&
                    msg->message == WM_KEYDOWN && msg->wParam == VK_TAB &&
                    IsDialogMessageW(window_, msg)) return TWRC_DSEVENT;
#endif
                return TWRC_NOTDSEVENT;
            }
            return fail(TWCC_SEQERROR);
        case DAT_SETUPMEMXFER:
            if (message == MSG_GET) {
                const unsigned width = frame_.width ? frame_.width
                    : (settings_.width * settings_.dpi + 1199) / 1200;
                const unsigned stride = fsu_stride(width, frame_.width ? frame_.mode : settings_.mode);
                *static_cast<TW_SETUPMEMXFER*>(argument) = {stride, stride * 128, stride * 32};
                return TWRC_SUCCESS;
            }
            break;
        }
    }

    if (group == DG_IMAGE) {
        switch (data) {
#ifdef FSU_NATIVE_TWAIN
        case DAT_EXTIMAGEINFO:
            if (message==MSG_GET) return extended_image_info(*static_cast<TW_EXTIMAGEINFO*>(argument));
            break;
#endif
        case DAT_IMAGEINFO:
            if (message == MSG_GET)
                return image_info(*static_cast<TW_IMAGEINFO*>(argument));
            break;
        case DAT_IMAGENATIVEXFER:
            if (message == MSG_GET)
                return native_image(*static_cast<TW_HANDLE*>(argument));
            break;
        case DAT_IMAGEMEMXFER:
            if (message == MSG_GET)
                return memory_image(*static_cast<TW_IMAGEMEMXFER*>(argument));
            break;
        case DAT_IMAGELAYOUT: {
            auto& layout = *static_cast<TW_IMAGELAYOUT*>(argument);
            if (message == MSG_SET) {
                if (state_ != State::open)
                    return fail(TWCC_SEQERROR);
                return apply_frame(layout.Frame) ? TWRC_SUCCESS : fail(TWCC_BADVALUE);
            }
            if (message == MSG_RESET) {
                if (state_ != State::open)
                    return fail(TWCC_SEQERROR);
                apply_paper((settings_.flags&FSU101_AMBIENT) ? 1u : 0u);
            }
            if (message == MSG_GET || message == MSG_GETDEFAULT || message == MSG_RESET) {
                layout = {selected_frame(message == MSG_GETDEFAULT ? fsu_request(default_dpi) : settings_),
                          1, delivered_ + 1, 1};
                return TWRC_SUCCESS;
            }
            break;
        }
        }
    }
    return fail(TWCC_BADPROTOCOL);
}

}
}

extern "C" __declspec(dllexport) TW_UINT16 TW_CALLINGSTYLE
DS_Entry(pTW_IDENTITY app, TW_UINT32 group, TW_UINT16 data, TW_UINT16 message, TW_MEMREF argument)
{
    static fsu101::Source source;
    try {
        return source.dispatch(app, group, data, message, argument);
    } catch (const std::bad_alloc&) {
        return source.fail(TWCC_LOWMEMORY);
    } catch (...) {
        return source.fail(TWCC_OPERATIONERROR);
    }
}

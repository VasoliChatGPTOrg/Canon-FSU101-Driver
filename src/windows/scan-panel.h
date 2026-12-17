#pragma once
#include "packed-dib.h"
#include "scan-options.h"
#include "scan-style.h"
#include "page-view.h"
#include <commctrl.h>

namespace fsu101 {
constexpr int status_control = 116;

// The panel edits one TWAIN request. It never opens the device or initiates a transfer.
class ScanPanel {
public:
    static SIZE initial_size(HWND parent, DWORD style);
    bool create(HWND window, const FsuRequest& request, unsigned paper, bool settings_only);
    bool message(HWND window, UINT message, WPARAM wp, LPARAM lp, LRESULT& result);
    void enable(bool enabled);
    bool read(FsuRequest& request, unsigned& paper);
    bool preview(Frame&& frame);
    bool scanned_page(Frame&& frame);
    bool selecting_area() const { return drag_ != 0 || panning_ || choosing_options_; }
    bool handle_wheel_event(const MSG& event);

private:
    static LRESULT CALLBACK canvas_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    static LRESULT CALLBACK control_proc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void paint_window(HDC dc);
    void layout();
    void sync_area();
    void document_options();
    void profile_file(bool save);
    bool read_area();
    bool read_tones();
    void sync_tones();
    void match_preset();
    bool refresh_preview();
    void paint_canvas(HWND canvas, HDC target);
    RECT viewport() const;
    RECT glass() const;
    void change_zoom(int steps, POINT anchor);
    void sync_zoom();
    bool wheel(WPARAM wp, LPARAM lp);
    void show_result(bool show);
    double pixel_zoom() const;
    SIZE scan_size() const {return {scan_info_.header.biWidth,-scan_info_.header.biHeight};}
    PageView view_, scan_view_;
    DisplayDibInfo scan_info_{};
    std::vector<uint8_t> scan_pixels_;
    bool reviewing_=false, hand_=false, scan_hand_=true;
    RECT scan_crop_{};
    bool hand() const {return reviewing_ ? scan_hand_ : hand_;}
    SIZE extent() const;
    void image_menu_at(POINT point);
    void image_action(int id);
    void export_image(bool save, bool whole);
    bool panning_=false, choosing_options_=false;
    unsigned zoom_index_=0;
    RECT selection(const RECT& glass) const;
    int hit(POINT point) const;
    void drag_to(POINT point);
    void reset_drag(bool cancel);
    HWND window_ = nullptr, canvas_ = nullptr;
    HFONT font_ = nullptr, title_font_ = nullptr, small_font_ = nullptr, group_font_ = nullptr;
    PanelColors colors_{};
    int inspector_x_=0, desk_bottom_=0, footer_y_=0, tone_rule_=0;
    int scale_ = 96;
    bool busy_ = false, syncing_ = false, preview_pending_ = false;
    FsuRequest values_{};
    unsigned paper_ = 0;
    int drag_ = 0;
    POINT anchor_{};
    RECT original_{};
    unsigned original_paper_ = 0;
    Frame reference_;
    std::vector<std::uint32_t> display_;
};
}

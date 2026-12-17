#pragma once
#include <windows.h>

namespace fsu101 {
struct PanelColors {
    COLORREF desk, grid, desk_text, desk_muted, glass_edge, selection;
    COLORREF surface, footer, ink, muted, border, accent, on_accent, disabled;
    static PanelColors current();
};

void fill(HDC dc, RECT rect, COLORREF color);
void outline(HDC dc, RECT rect, COLORREF color);
void rounded(HDC dc, RECT rect, int radius, COLORREF background, COLORREF border);
void paint_action(const DRAWITEMSTRUCT& item, const PanelColors& colors, int dpi, bool primary, bool on_desk);
void paint_slider(HWND track, HDC dc, const PanelColors& colors, int dpi);
void paint_combo(HWND combo, HDC dc, const PanelColors& colors, int dpi);
void paint_rulers(HDC dc, RECT glass, RECT viewport, SIZE bed, const PanelColors& colors, HFONT font, int dpi);
}

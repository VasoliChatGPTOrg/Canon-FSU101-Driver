#pragma once
#include "scan-options.h"

namespace fsu101 {
constexpr unsigned fsu_multistream=1u<<16, fsu_text_orientation=1u<<17, fsu_barcodes=1u<<18;
constexpr TW_UINT16 cap_ambient=CAP_CUSTOMBASE+1, cap_background=CAP_CUSTOMBASE+2,
    cap_border=CAP_CUSTOMBASE+3, cap_punch=CAP_CUSTOMBASE+4, cap_descreen=CAP_CUSTOMBASE+5,
    cap_sharpen=CAP_CUSTOMBASE+6, cap_ink=CAP_CUSTOMBASE+7, cap_multistream=CAP_CUSTOMBASE+8;

struct DocumentToggle { TW_UINT16 cap; unsigned flag; const wchar_t* label; };
constexpr std::array document_toggles{
    DocumentToggle{cap_ambient,FSU101_AMBIENT,L"Open cover · ambient reference (up to A4)"},
    DocumentToggle{cap_background,FSU101_BACKGROUND,L"Suppress bleed-through and paper background"},
    DocumentToggle{cap_border,FSU101_BORDER,L"Erase dark borders"},
    DocumentToggle{cap_punch,FSU101_PUNCH,L"Erase punch holes"},
    DocumentToggle{ICAP_AUTOMATICDESKEW,FSU101_DESKEW,L"Straighten text lines after scan"},
    DocumentToggle{cap_descreen,FSU101_DESCREEN,L"Reduce printed halftone (moiré)"},
    DocumentToggle{cap_sharpen,FSU101_SHARPEN,L"Emphasize edges"},
    DocumentToggle{ICAP_AUTOMATICCOLORENABLED,FSU101_AUTO_COLOR,L"Detect color or grayscale"},
    DocumentToggle{cap_multistream,fsu_multistream,L"Send color and black-and-white copies"},
    DocumentToggle{ICAP_AUTOMATICROTATE,fsu_text_orientation,L"Orient page using Windows text recognition"},
    DocumentToggle{ICAP_BARCODEDETECTIONENABLED,fsu_barcodes,L"Read barcodes for TWAIN applications"}
};
constexpr std::array ink_names{L"Original colors",L"Drop red",L"Drop green",L"Drop blue",
    L"Emphasize red",L"Emphasize green",L"Emphasize blue"};
constexpr std::array rotation_names{L"As placed",L"90° clockwise",L"180°",L"90° counterclockwise"};
inline bool fits_ambient(const FsuRequest& r) { return fsu_fits_a4(&r); }
inline void toggle_document(FsuRequest& r,unsigned flag,bool on) {
    r.flags &= ~flag;
    if (!on) return;
    if (flag==fsu_multistream || flag==FSU101_AUTO_COLOR) {
        r.mode=FSU_RGB; r.flags &= ~(fsu_multistream|FSU101_AUTO_COLOR);
    }
    if (flag==FSU101_SHARPEN || flag==FSU101_DESCREEN) r.flags &= ~(FSU101_SHARPEN|FSU101_DESCREEN);
    if (flag==fsu_text_orientation) r.flags &= ~FSU101_ROTATION_MASK;
    r.flags |= flag;
}
}

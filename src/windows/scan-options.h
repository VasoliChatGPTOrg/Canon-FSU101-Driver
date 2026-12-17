#pragma once
#include "../common/protocol.h"
#include <twain.h>
#include <array>

namespace fsu101 {
constexpr int scan_button = 100;
constexpr int close_button = 101;
constexpr int resolution_control = 102;
constexpr int mode_control = 103;
constexpr int size_control = 104;
constexpr int preview_button = 105;
constexpr int automatic_control = 106;
constexpr int button_control = 107;
constexpr int gamma_control = 108;
constexpr int brightness_control = 109;
constexpr int contrast_control = 110;
constexpr int threshold_control = 111;
constexpr int crop_left = 112;
constexpr int crop_top = 113;
constexpr int crop_width = 114;
constexpr int crop_height = 115;

#ifdef FSU_NATIVE_TWAIN
constexpr unsigned bed_width=FSU101_BED_WIDTH, bed_height=FSU101_BED_HEIGHT, default_dpi=300;
constexpr bool native_source = true;
#else
constexpr unsigned bed_width=FSU101_BED_WIDTH, bed_height=FSU101_A4_HEIGHT, default_dpi=600;
constexpr bool native_source = false;
#endif
constexpr std::array<unsigned, 6> resolutions{150, 200, 300, 400, 600, 1200};

struct Paper {
    TW_UINT16 capability;
    const wchar_t* label;
    unsigned width;
    unsigned height;
};

constexpr unsigned millimeters(unsigned tenths)
{
    return (tenths * 1200 + 127) / 254;
}

constexpr unsigned tenths_mm(unsigned geometry)
{
    return (geometry * 254 + 600) / 1200;
}

constexpr std::array papers{
    Paper{TWSS_USLETTER, L"Letter", FSU101_LETTER_WIDTH, FSU101_LETTER_HEIGHT},
    Paper{TWSS_A4, L"A4", millimeters(2100), millimeters(2970)},
    Paper{TWSS_A5, L"A5", millimeters(1480), millimeters(2100)},
    Paper{TWSS_NONE, L"A5 landscape", millimeters(2100), millimeters(1480)},
    Paper{TWSS_NONE, L"A6 landscape", millimeters(1480), millimeters(1050)},
    Paper{TWSS_JISB5, L"JIS B5", millimeters(1820), millimeters(2570)},
    Paper{TWSS_JISB6, L"JIS B6", millimeters(1280), millimeters(1820)},
    Paper{TWSS_NONE, L"JIS B6 landscape", millimeters(1820), millimeters(1280)},
#ifdef FSU_NATIVE_TWAIN
    Paper{TWSS_USLEGAL, L"Legal", FSU101_LETTER_WIDTH, FSU101_BED_HEIGHT},
#endif
    Paper{TWSS_MAXSIZE, L"Maximum", bed_width, bed_height},
    Paper{TWSS_NONE, L"Custom crop", 0, 0},
};
constexpr auto custom_paper = papers.size() - 1;
}

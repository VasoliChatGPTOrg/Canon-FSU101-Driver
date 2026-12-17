#pragma once
#include "../common/protocol.h"
#include <windows.h>

namespace fsu101 {
// Place the cached 150 dpi RGB pixels in the final sensor's coordinates.
// The glass, crop handles and TWAIN request all stay in 1/1200 inch units.
inline RECT preview_bounds(RECT glass, SIZE bed, SIZE samples, const FsuRequest& scan)
{
    // Acquisition rounds down to whole pixels. Stretching the last sample
    // to the end of the bed would bias the far edge by up to seven units.
    RECT area{0,0,samples.cx*8,samples.cy*8};
    if (scan.dpi<=300 && scan.mode!=FSU_RGB && !(scan.flags&FSU101_INK_MASK)) {
        // Two-axis ruler capture, docs/HARDWARE-300.md. Gray and bitonal
        // use the mono CCD path. Ink filtering still uses the RGB path.
        OffsetRect(&area,-11,5);
        area.bottom-=MulDiv(samples.cy*8,1,1300);
    }
    const LONG w=glass.right-glass.left, h=glass.bottom-glass.top;
    return {glass.left+MulDiv(area.left,w,bed.cx),glass.top+MulDiv(area.top,h,bed.cy),
            glass.left+MulDiv(area.right,w,bed.cx),glass.top+MulDiv(area.bottom,h,bed.cy)};
}
}

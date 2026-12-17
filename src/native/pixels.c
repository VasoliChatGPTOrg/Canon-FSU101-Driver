#include "pixels.h"

bool fsu_align_rgb24(const uint8_t *raw, size_t raw_bytes, unsigned width, unsigned dpi,
                     uint8_t *rgb, size_t rgb_bytes)
{
    if (!raw || !rgb || !width || width > 10224 || (dpi != 300 && dpi != 600 && dpi != 1200))
        return false;
    size_t stride = 3u * width;
    size_t delay = (dpi / 50) * stride;
    if (rgb_bytes % stride || raw_bytes < 2 * delay || raw_bytes - 2 * delay != rgb_bytes)
        return false;
    for (size_t row = 0; row < rgb_bytes; row += stride) {
        for (size_t out = 0; out < stride; out += 3) {
            const uint8_t *pixel = raw + row + stride - 3 - out;
            rgb[row + out] = pixel[2 * delay];
            rgb[row + out + 1] = pixel[delay + 1];
            rgb[row + out + 2] = pixel[2];
        }
    }
    return true;
}

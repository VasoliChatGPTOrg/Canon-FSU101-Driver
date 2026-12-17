#ifndef FSU101_PIXELS_H
#define FSU101_PIXELS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sensor rows and output rows have the same interleaved RGB stride.
   To decode N rows, supply N + 2*(dpi/50) raw rows. Retain those last
   2*(dpi/50) raw rows as the start of the next window. Buffers are disjoint. */
bool fsu_align_rgb24(const uint8_t *raw, size_t raw_bytes, unsigned width, unsigned dpi,
                     uint8_t *rgb, size_t rgb_bytes);
#ifdef __cplusplus
}
#endif
#endif

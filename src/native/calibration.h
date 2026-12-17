#ifndef FSU101_CALIBRATION_H
#define FSU101_CALIBRATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { FSU_EDGE_WIDTH = 5400, FSU_EDGE_HEIGHT = 350 };
typedef struct {
    unsigned x, y, threshold;
} FsuEdge;

/* Reflective 600 dpi edge frame used during 300/600 dpi scan initialization. */
bool fsu_find_edge(const uint8_t *frame, size_t bytes, FsuEdge *edge);

/* Next six-bit AFE gain from one channel's white reference measurement.
   The caller selects the target for its sensor/depth profile. */
bool fsu_afe_gain(unsigned current, uint16_t measured, uint16_t target, uint8_t *next);

typedef struct {
    uint16_t target[3];
    uint16_t right_target[3];
    bool split_targets, subtract_dark, double_scale;
} FsuShadingProfile;

/* Replace each white measurement with the controller gain. Samples are
   [dark, white] pairs, with one or three pairs per sensor column. */
bool fsu_shading_gains(uint16_t *samples, size_t words, unsigned channels,
                       const FsuShadingProfile *profile);

/* Pack into a caller-initialized controller buffer. The prefix and the four
   reserved words per page retain their contents. Input and output are disjoint.
   The starting offset counts payload words within the first page (0..251). */
bool fsu_pack_shading(uint8_t *out, size_t capacity, size_t offset,
                      const uint16_t *samples, size_t words, size_t *used);

#ifdef __cplusplus
}
#endif
#endif

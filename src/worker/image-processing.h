#ifndef FSU101_IMAGE_PROCESSING_H
#define FSU101_IMAGE_PROCESSING_H

#include "../common/protocol.h"
#include <stdint.h>
#include <stddef.h>

typedef struct {
    const uint8_t *pixels;
    unsigned width, height, stride, channels;
} Image;

#ifdef __cplusplus
extern "C"
#endif
int fsu_render(const FsuRequest *request, Image input, FsuResponse *response,
               uint8_t **buffer, size_t *capacity, const uint8_t **result);

#endif

#include "calibration.h"

static int dark_edge(const uint8_t *line, unsigned stride, int first, int end, unsigned cutoff)
{
    int count = 0;
    for (int pos = first; pos < end; ++pos) {
        if (line[(size_t)pos * stride] <= cutoff) {
            if (++count == 6)
                return pos - count;
        } else {
            if (count == 5)
                return pos - count;
            count = 0;
        }
    }
    return -1;
}

bool fsu_find_edge(const uint8_t *frame, size_t bytes, FsuEdge *edge)
{
    static const unsigned cutoffs[] = {55, 65, 80, 100};
    if (!frame || !edge || bytes != (size_t)FSU_EDGE_WIDTH * FSU_EDGE_HEIGHT)
        return false;
    for (size_t i = 0; i < sizeof(cutoffs) / sizeof(cutoffs[0]); ++i) {
        int y = dark_edge(frame + 2700, FSU_EDGE_WIDTH, 120, FSU_EDGE_HEIGHT, cutoffs[i]);
        if (y < 50)
            continue;
        const uint8_t *row = frame + (size_t)(y - 50) * FSU_EDGE_WIDTH;
        int x = dark_edge(row, 1, 2700, FSU_EDGE_WIDTH, cutoffs[i]) - 5112;
        if (x > 0 && x <= 299) {
            *edge = (FsuEdge){(unsigned)x, (unsigned)y, cutoffs[i]};
            return true;
        }
    }
    return false;
}

bool fsu_afe_gain(unsigned current, uint16_t measured, uint16_t target, uint8_t *next)
{
    if (current > 63 || !target || !next)
        return false;
    if (!measured) {
        *next = 63;
        return true;
    }
    // The i386 reference stores each modeled gain and measurement as binary64.
    // Its coefficient literals are binary64, with extended intermediate precision.
    const long double slope = 0x1.3666666666666p+2L;    // binary64 4.85
    const long double max_gain = 0x1.7666666666666p+2L; // binary64 5.85
    double gain = (double)(max_gain / (1 + (63 - current) / 63.0L * slope));
    double signal = (double)(measured / (long double)gain);
    double required = (double)(target / (long double)signal);
    if (required < 1) required = 1;
    if (required > max_gain) required = (double)max_gain;
    int code = (int)(63 - (max_gain / required - 1) / slope * 63);
    *next = (uint8_t)(code < 0 ? 0 : code > 63 ? 63 : code);
    return true;
}

bool fsu_shading_gains(uint16_t *samples, size_t words, unsigned channels,
                       const FsuShadingProfile *profile)
{
    if (!profile || (!samples && words) || (channels != 1 && channels != 3))
        return false;
    unsigned stride = 2 * channels;
    if (words % stride)
        return false;
    size_t columns = words / stride;
    uint32_t scale = profile->double_scale ? 0x4000u : 0x2000u;
    for (size_t x = 0; x < columns; ++x, samples += stride) {
        const uint16_t *targets = profile->split_targets && x > columns / 2
                                ? profile->right_target : profile->target;
        uint32_t divisor[3];
        bool missing = false;
        for (unsigned c = 0; c < channels; ++c) {
            uint32_t dark = samples[2 * c], white = samples[2 * c + 1];
            divisor[c] = white;
            if (profile->subtract_dark)
                divisor[c] = white > dark ? white - dark : 1u;
            if (divisor[c] == 0)
                missing = true;
        }
        for (unsigned c = 0; c < channels; ++c) {
            uint16_t gain = missing ? (uint16_t)scale : (uint16_t)(scale * targets[c] / divisor[c]);
            samples[2 * c + 1] = gain ? gain : UINT16_MAX;
        }
    }
    return true;
}

bool fsu_pack_shading(uint8_t *out, size_t capacity, size_t offset,
                      const uint16_t *samples, size_t words, size_t *used)
{
    enum { payload = 252, padding = 4 };
    if (!used || offset >= payload || (!samples && words) || words > SIZE_MAX / 2 - offset)
        return false;
    size_t total = offset + words;
    size_t pages = total / payload;
    if (offset && total == payload)
        pages = 0;
    if (pages > (SIZE_MAX / 2 - total) / padding)
        return false;
    size_t bytes = (total + pages * padding) * 2;
    if (capacity < bytes || (!out && bytes))
        return false;

    size_t pos = 2 * offset;
    size_t left = payload - offset;
    for (size_t i = 0; i < words; ++i) {
        if (left == 0) {
            pos += 2 * padding;
            left = payload;
        }
        out[pos++] = (uint8_t)samples[i];
        out[pos++] = (uint8_t)(samples[i] >> 8);
        --left;
    }
    *used = bytes;
    return true;
}

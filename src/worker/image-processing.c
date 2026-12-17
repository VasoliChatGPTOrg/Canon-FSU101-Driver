#include "image-processing.h"

#include <stdlib.h>
#include <string.h>

static unsigned maximum(unsigned a, unsigned b) { return a > b ? a : b; }
static unsigned minimum(unsigned a, unsigned b) { return a < b ? a : b; }

static int reserve(uint8_t **buffer, size_t *capacity, size_t length)
{
    if (length <= *capacity)
        return 1;
    uint8_t *replacement = realloc(*buffer, length);
    if (!replacement)
        return 0;
    *buffer = replacement;
    *capacity = length;
    return 1;
}

static void build_tone(const FsuRequest *request, uint8_t table[256])
{
    for (int shade = 0; shade <= 255; ++shade) {
        int value = (shade - 128) * (100 + request->contrast) / 100
            + 128 + request->brightness * 255 / 100;
        table[shade] = value < 0 ? 0 : value > 255 ? 255 : (uint8_t)value;
    }
}

static unsigned brightness_at(Image image, unsigned x, unsigned y)
{
    const uint8_t *pixel = image.pixels + (size_t)y * image.stride + x * image.channels;
    if (image.channels == 1)
        return pixel[0];
    return (77u * pixel[0] + 150u * pixel[1] + 29u * pixel[2]) / 256u;
}

#include "document-processing.h"

/* Only crop against a consistent background at all four corners. A white lid
   over a white page may have no detectable border; keep the requested frame. */
static void crop_border(Image image, unsigned *left, unsigned *top,
                        unsigned *right, unsigned *bottom)
{
    unsigned corners[] = {
        brightness_at(image, 0, 0), brightness_at(image, image.width - 1, 0),
        brightness_at(image, 0, image.height - 1),
        brightness_at(image, image.width - 1, image.height - 1)
    };
    unsigned dark = 255, light = 0, total = 0;
    for (unsigned index = 0; index < 4; ++index) {
        dark = minimum(dark, corners[index]);
        light = maximum(light, corners[index]);
        total += corners[index];
    }
    if (light - dark > 20)
        return;
    unsigned background = total / 4;
    unsigned threshold = 26 + light - dark;
    unsigned x0 = image.width, x1 = 0, y0 = image.height, y1 = 0;
    unsigned step = 4;
    for (unsigned y = 0; y < image.height; y += step) {
        unsigned hits = 0, first = image.width, last = 0;
        for (unsigned x = 0; x < image.width; x += step) {
            unsigned value = brightness_at(image, x, y);
            if (maximum(value, background) - minimum(value, background) <= threshold)
                continue;
            first = minimum(first, x);
            last = x;
            ++hits;
        }
        if (hits < maximum(4, image.width / (40 * step)))
            continue;
        x0 = minimum(x0, first);
        x1 = maximum(x1, last);
        y0 = minimum(y0, y);
        y1 = y;
    }
    if (x1 <= x0 || y1 <= y0 || x1 - x0 < image.width / 3 || y1 - y0 < image.height / 3)
        return;

    unsigned margin = maximum(8, minimum(image.width, image.height) / 35);
    const unsigned origin_x = *left, origin_y = *top;
    *left = origin_x + (x0 > margin ? x0 - margin : 0);
    *top = origin_y + (y0 > margin ? y0 - margin : 0);
    *right = origin_x + minimum(x1 + margin + step, image.width);
    *bottom = origin_y + minimum(y1 + margin + step, image.height);
}

static unsigned sample(Image image, unsigned x, unsigned y, unsigned channel, int reduce)
{
    if (!reduce)
        return image.pixels[(size_t)y * image.stride + x * image.channels + channel];

    const unsigned ix = x * 3 / 2;
    const unsigned iy = y * 3 / 2;
    const unsigned wx = x % 2 ? 1 : 2;
    const unsigned wy = y % 2 ? 1 : 2;
    const unsigned x1 = minimum(ix + 1, image.width - 1);
    const unsigned y1 = minimum(iy + 1, image.height - 1);
    const uint8_t *top = image.pixels + (size_t)iy * image.stride;
    const uint8_t *bottom = image.pixels + (size_t)y1 * image.stride;
    const unsigned a = wx * top[ix * image.channels + channel]
        + (3 - wx) * top[x1 * image.channels + channel];
    const unsigned b = wx * bottom[ix * image.channels + channel]
        + (3 - wx) * bottom[x1 * image.channels + channel];
    return (wy * a + (3 - wy) * b + 4) / 9;
}

static void pack_binary(const uint8_t *gray, unsigned width, unsigned height,
                        uint8_t *binary, unsigned mode, unsigned threshold,
                        int *errors, unsigned *columns)
{
    const unsigned stride = (width + 7u) / 8u;
    const unsigned radius = 12;
    if (mode == FSU_ADAPTIVE) {
        for (unsigned row = 0; row <= minimum(radius, height - 1); ++row)
            for (unsigned x = 0; x < width; ++x)
                columns[x] += gray[(size_t)row * width + x];
    }
    for (unsigned y = 0; y < height; ++y) {
        uint8_t *output = binary + (size_t)y * stride;
        memset(output, 0, stride);

        int *current = errors ? errors + (y % 2) * (width + 2) : NULL;
        int *next = errors ? errors + (1 - y % 2) * (width + 2) : NULL;
        if (next)
            memset(next, 0, (width + 2) * sizeof *next);
        unsigned rolling = 0;
        unsigned rows = minimum(y + radius + 1, height) - (y > radius ? y - radius : 0);
        if (columns)
            for (unsigned x = 0; x <= minimum(radius, width - 1); ++x)
                rolling += columns[x];

        for (unsigned x = 0; x < width; ++x) {
            int value = gray[(size_t)y * width + x];
            int cut = (int)threshold;
            if (current)
                value += current[x + 1] / 16;
            if (columns) {
                unsigned span = minimum(x + radius + 1, width) - (x > radius ? x - radius : 0);
                cut = (int)(rolling / (rows * span)) - 16 + (int)threshold - 128;
                if (x >= radius)
                    rolling -= columns[x - radius];
                if (x + radius + 1 < width)
                    rolling += columns[x + radius + 1];
            }
            int white = value >= cut;
            if (white)
                output[x / 8] |= (uint8_t)(0x80u >> (x % 8));
            if (current) {
                int error = value - (white ? 255 : 0);
                current[x + 2] += error * 7;
                next[x] += error * 3;
                next[x + 1] += error * 5;
                next[x + 2] += error;
            }
        }
        if (columns) {
            for (unsigned x = 0; x < width; ++x) {
                if (y >= radius)
                    columns[x] -= gray[(size_t)(y - radius) * width + x];
                if (y + radius + 1 < height)
                    columns[x] += gray[(size_t)(y + radius + 1) * width + x];
            }
        }
    }
}

int fsu_render(const FsuRequest *request, Image input, FsuResponse *response,
               uint8_t **buffer, size_t *capacity, const uint8_t **result)
{
    const unsigned dpi = fsu_dpi(request);
    const unsigned hardware_dpi = dpi == 400 ? 600 : dpi;
    unsigned left = request->x * hardware_dpi / 1200;
    unsigned top = request->y * hardware_dpi / 1200;
    unsigned right = (request->x + request->width) * hardware_dpi / 1200;
    unsigned bottom = (request->y + request->height) * hardware_dpi / 1200;
    if (right > input.width || bottom > input.height || right <= left || bottom <= top)
        return 0;
    if (request->flags & FSU101_AUTO_CROP) {
        Image requested = {
            input.pixels + (size_t)top * input.stride + left * input.channels,
            right - left, bottom - top, input.stride, input.channels
        };
        crop_border(requested, &left, &top, &right, &bottom);
    }
    input.pixels += (size_t)top * input.stride + left * input.channels;
    input.width = right - left;
    input.height = bottom - top;
    const int reduce = dpi == 400;
    response->width = reduce ? input.width * 2 / 3 : input.width;
    response->height = reduce ? input.height * 2 / 3 : input.height;
    const size_t bytes = (size_t)fsu_stride(response->width, request->mode) * response->height;
    if (!bytes || bytes > FSU101_MAX_FRAME)
        return 0;

    const int binary = request->mode >= FSU_BINARY;
    const unsigned channels=request->mode==FSU_RGB ? 3u : 1u;
    if (input.channels!=1 && input.channels!=3) return 0;
    if (channels==3 && input.channels!=3) return 0;
    const unsigned ink=(request->flags&FSU101_INK_MASK)>>FSU101_INK_SHIFT;
    if (ink && (ink>6 || input.channels!=3)) return 0;
    if (!(request->flags & FSU101_DOCUMENT_FLAGS) && !ink && channels==input.channels && !reduce && !binary && !request->brightness && !request->contrast
        && input.width * input.channels == input.stride) {
        *result = input.pixels;
        return 1;
    }

    const size_t plane = binary ? (size_t)response->width * response->height : 0;
    if (!reserve(buffer, capacity, bytes + plane))
        return 0;
    uint8_t *rendered = *buffer + (binary ? bytes : 0);
    uint8_t tone[256];
    build_tone(request, tone);
    for (unsigned y = 0; y < response->height; ++y) {
        uint8_t *row = rendered + (size_t)y * response->width * channels;
        for (unsigned x = 0; x < response->width; ++x) {
            uint8_t pixel[3];
            for (unsigned c=0;c<input.channels;++c) pixel[c]=(uint8_t)sample(input,x,y,c,reduce);
            if (ink) {
                unsigned c=(ink-1)%3;
                int delta=(int)pixel[c]-(int)maximum(pixel[(c+1)%3],pixel[(c+2)%3]);
                unsigned weight=delta>0 ? minimum(128,(unsigned)delta*2) : 0;
                for (unsigned i=0;i<3;++i)
                    pixel[i]=(uint8_t)((pixel[i]*(128-weight)+(ink<=3 ? 255 : 0)*weight+64)/128);
            }
            if (channels==1) *row++=tone[luminance(pixel,input.channels)];
            else for (unsigned c=0;c<3;++c) *row++=tone[pixel[c]];
        }
    }
    Image working={rendered,response->width,response->height,response->width*channels,channels};
    if ((request->flags & FSU101_BORDER)) erase_borders(rendered,working);
    if ((request->flags & FSU101_PUNCH)) erase_holes(rendered,working,dpi);
    if ((request->flags & FSU101_BACKGROUND) && !clear_background(rendered,working,dpi)) return 0;
    if ((request->flags & FSU101_DESCREEN) && !filter_detail(rendered,working,0)) return 0;
    if ((request->flags & FSU101_SHARPEN) && !filter_detail(rendered,working,1)) return 0;
    /* The preview frame refers to the glass. Straighten the delivered crop
       only, because rotating the whole preview would move pixels across it. */
    if ((request->flags & FSU101_DESKEW) && !(request->flags & FSU101_PREVIEW)
        && !deskew_page(rendered,working)) return 0;
    if (binary) {
        int *errors = request->mode == FSU_DIFFUSION ? calloc(2 * (response->width + 2), sizeof *errors) : NULL;
        unsigned *columns = request->mode == FSU_ADAPTIVE ? calloc(response->width, sizeof *columns) : NULL;
        if ((request->mode == FSU_DIFFUSION && !errors) || (request->mode == FSU_ADAPTIVE && !columns)) {
            free(errors);
            free(columns);
            return 0;
        }
        pack_binary(rendered, response->width, response->height, *buffer, request->mode,
                    request->threshold, errors, columns);
        free(errors);
        free(columns);
    }
    *result = *buffer;
    return 1;
}

#ifndef FSU101_PROTOCOL_H
#define FSU101_PROTOCOL_H

#include <stdint.h>

/* Both targets use little-endian 32-bit fields. A new magic rejects old peers. */
#define FSU101_MAGIC UINT32_C(0x32555346)
#define FSU101_SCAN 1u
#define FSU101_READ_BUTTON 2u
#define FSU101_MAX_FRAME (512u * 1024u * 1024u)
#define FSU101_BED_WIDTH 10223u
#define FSU101_BED_HEIGHT 16800u
#define FSU101_A4_HEIGHT 14031u
#define FSU101_LETTER_WIDTH 10200u
#define FSU101_LETTER_HEIGHT 13200u
#define FSU101_AUTO_CROP 1u
#define FSU101_BUTTON_START 2u
#define FSU101_PREVIEW 4u
#define FSU101_AMBIENT 8u
#define FSU101_BACKGROUND 16u
#define FSU101_BORDER 32u
#define FSU101_DESKEW 64u
#define FSU101_PUNCH 128u
#define FSU101_DESCREEN 256u
#define FSU101_SHARPEN 512u
/* 1..3 drop red/green/blue; 4..6 emphasize red/green/blue. */
#define FSU101_INK_SHIFT 10u
#define FSU101_INK_MASK (7u << FSU101_INK_SHIFT)
#define FSU101_ROTATION_SHIFT 13u
#define FSU101_ROTATION_MASK (3u << FSU101_ROTATION_SHIFT)
#define FSU101_AUTO_COLOR (1u << 15)
#define FSU101_DOCUMENT_FLAGS (FSU101_BACKGROUND | FSU101_BORDER | FSU101_DESKEW | FSU101_PUNCH | FSU101_DESCREEN | FSU101_SHARPEN)
#define FSU101_A4_WIDTH 9921u

enum FsuStatus {
    FSU_OK, FSU_BAD_REQUEST, FSU_NO_SCANNER, FSU_BUSY, FSU_VENDOR_ERROR,
    FSU_ACQUISITION_ERROR, FSU_STOPPED
};

enum FsuMode { FSU_GRAY, FSU_RGB, FSU_BINARY, FSU_DIFFUSION, FSU_ADAPTIVE };

typedef struct {
    uint32_t magic, operation, dpi, mode;
    uint32_t x, y, width, height; /* 1/1200-inch bed coordinates */
    uint32_t gamma, threshold;   /* gamma x 100, threshold 0-255 */
    int32_t brightness, contrast; /* -100 to 100 */
    uint32_t flags;
} FsuRequest;

typedef struct {
    uint32_t magic, status, width, height;
} FsuResponse;

typedef struct {
    uint32_t magic, status, raw_button, reserved;
} FsuButtonResponse;

static inline FsuRequest fsu_request(unsigned dpi)
{
    FsuRequest request = {
        FSU101_MAGIC, FSU101_SCAN, dpi, FSU_GRAY, 0, 0,
        FSU101_LETTER_WIDTH, FSU101_LETTER_HEIGHT, 110, 128, 0, 0, 0
    };
    return request;
}

static inline int fsu_fits_a4(const FsuRequest *r) {
    return r->width<=FSU101_A4_WIDTH && r->x<=FSU101_A4_WIDTH-r->width
        && r->height<=FSU101_A4_HEIGHT && r->y<=FSU101_A4_HEIGHT-r->height;
}

static inline int fsu_valid_scan(const FsuRequest *input) {
    const FsuRequest r=*input;
    return r.magic==FSU101_MAGIC && r.operation==FSU101_SCAN && (r.dpi==150 || r.dpi==200 || r.dpi==300 || r.dpi==400 || r.dpi==600 || r.dpi==1200)
        && r.mode<=FSU_ADAPTIVE && !(r.flags&~(FSU101_PREVIEW|FSU101_AUTO_CROP|FSU101_BUTTON_START|FSU101_AMBIENT|FSU101_DOCUMENT_FLAGS|FSU101_INK_MASK|FSU101_ROTATION_MASK|FSU101_AUTO_COLOR))
        && (r.flags&(FSU101_SHARPEN|FSU101_DESCREEN))!=(FSU101_SHARPEN|FSU101_DESCREEN)
        && ((r.flags&FSU101_INK_MASK)>>FSU101_INK_SHIFT)<7
        && (!(r.flags&FSU101_AUTO_COLOR) || r.mode==FSU_RGB)
        && (!(r.flags&FSU101_AMBIENT) || fsu_fits_a4(&r))
        && r.width>=16 && r.width<=FSU101_BED_WIDTH && r.x<=FSU101_BED_WIDTH-r.width
        && r.height>=16 && r.height<=FSU101_BED_HEIGHT && r.y<=FSU101_BED_HEIGHT-r.height
        && r.brightness>=-100 && r.brightness<=100 && r.contrast>=-100 && r.contrast<=100
        && r.gamma>=50 && r.gamma<=300 && r.threshold<=255;
}

static inline uint32_t fsu_stride(uint32_t width, uint32_t mode)
{
    return mode == FSU_RGB ? width * 3u : mode == FSU_GRAY ? width : (width + 7u) / 8u;
}

static inline unsigned fsu_dpi(const FsuRequest *request)
{
    return request->flags & FSU101_PREVIEW ? 150u : request->dpi;
}

#endif

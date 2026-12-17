#include "../src/native/calibration.h"
#include "../src/native/pixels.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef FSU_REFERENCE
#include <dlfcn.h>
_Static_assert(sizeof(void *) == 4, "Linux reference requires the i386 ABI");
static void (*ref_afe)(void *, int *, int *, int, int);
static int (*ref_pack)(void *, uint16_t *, uint16_t *, int, int);
static void (*ref_gain)(void *, uint16_t *, uint16_t *, uint16_t *, int, int, int);
static unsigned char (*ref_edge)(void *, uint16_t, uint16_t, uint16_t *, uint16_t *,
                                uint16_t, uint16_t, uint8_t *, uint8_t, int);

static void set_ptr(uint8_t *field, void *p) { memcpy(field, &p, sizeof(p)); }

/* Small data-only contexts for the three exports in the checksum-pinned ELF.
   They are private to this comparison and have no place in the Windows driver. */
static void compare_gains(uint16_t *samples, size_t words, unsigned channels, const FsuShadingProfile *p)
{
    uint8_t ctx[0xa00] = {0}, asic[32] = {0}, regs[256] = {0};
    int targets[10] = {0}, mode = !p->subtract_dark;
    int *target_ptr = targets, *mode_ptr = &mode;
    for (size_t c = 0; c < 3; ++c) {
        targets[c] = p->target[c];
        targets[7+c] = p->right_target[c];
    }
    set_ptr(ctx+0x204, asic);
    set_ptr(asic+0x10, regs);
    set_ptr(ctx+0xec, &target_ptr);
    set_ptr(ctx+0x100, &mode_ptr);
    regs[6] = p->double_scale ? 8 : 0;
    ctx[0x99b] = p->split_targets;
    ctx[0x9a5] = channels == 1;
    unsigned stride = channels * 2;
    ref_gain(ctx, samples+1, channels == 3 ? samples+3 : NULL, channels == 3 ? samples+5 : NULL,
             (int)(words / stride), (int)stride, channels == 3 ? 48 : 16);
}

static void compare_edge(const uint8_t *frame, const FsuEdge *found)
{
    const size_t bytes = FSU_EDGE_WIDTH * FSU_EDGE_HEIGHT;
    uint8_t ctx[0xa00] = {0};
    int style = 1, geometry[] = {0,0,10224}, dpi = 600, units = 1200;
    int *style_ptr = &style, *geo_ptr = geometry, *unit_ptr = &units;
    set_ptr(ctx+0x1c0, &style_ptr);
    set_ptr(ctx+0x1c, &geo_ptr);
    set_ptr(ctx+0x30, &unit_ptr);
    memcpy(ctx+0x298, &dpi, sizeof(dpi));
    uint8_t *mask = malloc(bytes);
    assert(mask);
    static const unsigned levels[] = {55,65,80,100};
    bool accepted = false;
    for (unsigned l = 0; l < 4; ++l) {
        for (size_t j = 0; j < bytes; ++j)
            mask[j] = frame[j] > levels[l] ? 200 : 0;
        uint16_t x = 0, y = 0;
        if (ref_edge(ctx,1350,0,&x,&y,2700,350,mask,200,1) && x && y) {
            assert(found && found->x == x && found->y == y && found->threshold == levels[l]);
            accepted = true;
            break;
        }
    }
    assert(accepted == (found != NULL));
    free(mask);
}
#endif

static void test_edges(void)
{
    const size_t bytes = FSU_EDGE_WIDTH * FSU_EDGE_HEIGHT;
    uint8_t *frame = malloc(bytes);
    assert(frame);
    const struct { unsigned gray, run, side, expected; } cases[] = {
        {0,6,5200,55}, {55,5,5200,55}, {56,6,5200,65}, {65,7,5200,65},
        {66,6,5200,80}, {81,5,5200,100}, {100,6,5114,100},
        {101,6,5200,0}, {0,4,5200,0}, {0,6,5113,0}, {0,6,5000,0},
    };
    for (size_t i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        memset(frame, 240, bytes);
        unsigned run = cases[i].run;
        for (unsigned j = 0; j < run; ++j)
            frame[(170+j)*FSU_EDGE_WIDTH+2700] = (uint8_t)cases[i].gray;
        unsigned y = run == 5 ? 170 : 169;
        memset(frame+(y-50)*FSU_EDGE_WIDTH+cases[i].side, (int)cases[i].gray, run);
        FsuEdge edge = {0};
        bool ok = fsu_find_edge(frame, bytes, &edge);
        assert(ok == (cases[i].expected != 0));
        if (ok) {
            unsigned x = cases[i].side - (run == 5 ? 0 : 1) - 5112;
            assert(edge.x == x && edge.y == y && edge.threshold == cases[i].expected);
        }
#ifdef FSU_REFERENCE
        compare_edge(frame, ok ? &edge : NULL);
#endif
    }
    FsuEdge edge;
    assert(!fsu_find_edge(frame, bytes-1, &edge));
    free(frame);
}

static void test_afe(void)
{
    static const uint16_t readings[] = {0,1,32767,0xefff,0xf000,0xf001,0xf800,65535};
    static const uint16_t target[] = {0xf000,0xf800};
    uint8_t next;
    uint32_t digest = UINT32_C(2166136261);
    assert(!fsu_afe_gain(64, 1, 1, &next));
    assert(!fsu_afe_gain(1, 1, 0, &next));
#ifdef FSU_REFERENCE
    uint8_t ctx[0xa00] = {0};
    int table[] = {0xf000,0,0,0,0,0xf800}, *table_ptr = table;
    set_ptr(ctx+0xf8, &table_ptr);
#endif
    for (int kind = 0; kind < 2; ++kind) {
#ifdef FSU_REFERENCE
        int depth = kind == 0 ? 48 : 16;
        memcpy(ctx+0x294, &depth, sizeof(depth));
#endif
        for (int current = 0; current <= 63; ++current) {
            for (size_t j = 0; j < sizeof(readings)/sizeof(readings[0]); ++j) {
                assert(fsu_afe_gain((unsigned)current, readings[j], target[kind], &next));
                digest = (digest ^ next) * UINT32_C(16777619);
                assert(next <= 63);
                if (readings[j] < 2) assert(next == 63);
#ifdef FSU_REFERENCE
                int other = 17, original = current;
                ref_afe(ctx, &other, &original, 9, readings[j]);
                assert(original == next && other == 17);
#endif
            }
        }
    }
    assert(digest == UINT32_C(0xb2d0ab27));
}

static void test_gains(void)
{
    uint32_t digest = UINT32_C(2166136261);
    uint16_t sanity[] = {2,6, 0,0, 12,12};
    FsuShadingProfile p = {{1,8,0xd003}, {12,0xa123,3}, false,false,false};
    assert(fsu_shading_gains(sanity, 6, 1, &p));
    assert(sanity[1] == 1365 && sanity[3] == 8192 && sanity[5] == 682);
    assert(!fsu_shading_gains(sanity, 5, 1, &p));
    assert(!fsu_shading_gains(sanity, 6, 0, &p));
    for (unsigned flags = 0; flags < 8; ++flags) {
        p.subtract_dark = !!(flags & 1);
        p.split_targets = !!(flags & 2);
        p.double_scale = !!(flags & 4);
        for (unsigned channels = 1; channels <= 3; channels += 2) {
            for (unsigned columns = 1; columns <= 65; ++columns) {
                uint16_t raw[65*6], actual[65*6];
                size_t words = columns*channels*2;
                for (size_t j = 0; j < words; ++j)
                    raw[j] = (uint16_t)(j * 37439u + columns * 761u);
                raw[1] = columns % 2 ? 0 : raw[0];
                memcpy(actual, raw, words*sizeof(*raw));
                assert(fsu_shading_gains(actual, words, channels, &p));
                for (size_t j = 0; j < words; j+=2) {
                    assert(actual[j] == raw[j]);
                    digest = (digest ^ actual[j+1]) * UINT32_C(16777619);
                }
#ifdef FSU_REFERENCE
                compare_gains(raw, words, channels, &p);
                assert(memcmp(raw, actual, words*sizeof(*raw)) == 0);
#endif
            }
        }
    }
    assert(digest == UINT32_C(0x0e7071d5));
}

static void test_packing(void)
{
    enum { count = 761 };
    uint16_t src[count], baseline[1100];
    uint8_t actual[sizeof(baseline)];
    for (size_t j = 0; j < count; ++j) src[j] = (uint16_t)(j*2707u+3u);
    for (size_t offset = 0; offset < 252; ++offset) {
        size_t first = 252-offset;
        const size_t lengths[] = {0,1,first-1,first,first+1,first+251,first+252,first+253,count};
        for (size_t i = 0; i < sizeof(lengths)/sizeof(lengths[0]); ++i) {
            size_t n = lengths[i], used = 0;
            memset(actual, 0xd7, sizeof(actual));
            memset(baseline, 0xd7, sizeof(baseline));
            assert(fsu_pack_shading(actual, sizeof(actual), offset, src, n, &used));
            for (size_t j = 0; j < n; ++j) {
                size_t logical = offset+j, pos = logical/252*256 + logical%252;
                assert(actual[pos*2] == (uint8_t)src[j] && actual[pos*2+1] == (uint8_t)(src[j]>>8));
            }
#ifdef FSU_REFERENCE
            int result = ref_pack(NULL, baseline, src, (int)n, (int)offset);
            assert((size_t)result == used && !memcmp(actual, baseline, sizeof(actual)));
#endif
            if (used) {
                memset(actual, 0xd7, sizeof(actual));
                assert(!fsu_pack_shading(actual, used-1, offset, src, n, &used));
                for (size_t j = 0; j < sizeof(actual); ++j) assert(actual[j] == 0xd7);
            }
        }
    }
    size_t used;
    assert(!fsu_pack_shading(actual, sizeof(actual), 252, src, 1, &used));
    assert(!fsu_pack_shading(actual, sizeof(actual), 12, src, SIZE_MAX, &used));
}

static void test_color_rows(void)
{
    enum { width = 7, stride = 3*width, height = 3 };
    uint8_t raw[(height+24)*stride], output[height*stride];
    for (unsigned y = 0; y < height+24; ++y)
        for (unsigned x = 0; x < width; ++x)
            for (unsigned c = 0; c < 3; ++c)
                raw[y*stride + x*3 + c] = (uint8_t)(7*y + x + 31*c);
    for (unsigned dpi = 300; dpi <= 600; dpi *= 2) {
        unsigned spacing = dpi / 50;
        size_t bytes = (height + 2*spacing)*stride;
        assert(fsu_align_rgb24(raw, bytes, width, dpi, output, sizeof(output)));
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x)
                for (unsigned c = 0; c < 3; ++c)
                    assert(output[y*stride + 3*x + c] ==
                           (uint8_t)(7*(y + (2-c)*spacing) + width-1-x + 31*c));
        assert(!fsu_align_rgb24(raw, bytes-1, width, dpi, output, sizeof(output)));
        assert(!fsu_align_rgb24(raw, bytes, width, dpi, output, sizeof(output)-1));
    }
    assert(!fsu_align_rgb24(raw, sizeof(raw), width, 400, output, sizeof(output)));
}

int main(int argc, char **argv)
{
#ifdef FSU_REFERENCE
    assert(argc == 2);
    void *so = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!so) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    ref_afe = dlsym(so, "_ZN7CDevice17GetAfeCalibrationERiS0_ii");
    ref_pack = dlsym(so, "_ZN7CDevice20NormalizeShadingDataEPtS0_ii");
    ref_gain = dlsym(so, "_ZN7CDevice25CalculateWhiteShadingGainEPtS0_S0_iii");
    ref_edge = dlsym(so, "_ZN7CDevice14SearchStartPosEttPtS0_ttPhhi");
    assert(ref_afe && ref_pack && ref_gain && ref_edge);
#else
    (void)argc; (void)argv;
#endif
    test_color_rows();
    test_edges();
    test_afe();
    test_gains();
    test_packing();
    puts("Passed 11 optical frames, 1024 AFE settings, 1040 shading tables and 2268 packing cases.");
    return 0;
}

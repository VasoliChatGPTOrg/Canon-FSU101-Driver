#include "../src/worker/image-processing.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    FsuRequest bed=fsu_request(300);
    bed.width=FSU101_BED_WIDTH;
    bed.height=16800;
    assert(fsu_valid_scan(&bed));
    bed.y=1;
    assert(!fsu_valid_scan(&bed));
    bed.flags=FSU101_AMBIENT;
    bed.width=FSU101_A4_WIDTH;
    bed.height=FSU101_A4_HEIGHT;
    assert(!fsu_valid_scan(&bed));
    bed.y=0;
    assert(fsu_valid_scan(&bed));
    uint8_t pixels[100 * 100];
    memset(pixels, 240, sizeof pixels);
    uint8_t *result_storage = NULL;
    size_t capacity = 0;
    const uint8_t *result = NULL;
    const Image source = {pixels, 100, 100, 100, 1};
    FsuResponse response = {0};
    FsuRequest request = fsu_request(1200);
    request.width = request.height = 100;
    request.flags = FSU101_AUTO_CROP;

    assert(fsu_render(&request, source, &response, &result_storage, &capacity, &result));
    assert(response.width == 100 && response.height == 100);

    for (unsigned row = 20; row < 80; ++row)
        memset(pixels + row * 100 + 20, 40, 60);
    assert(fsu_render(&request, source, &response, &result_storage, &capacity, &result));
    assert(response.width == 76 && response.height == 76);
    assert(result[0] == 240 && result[10 * response.width + 10] == 40
           && result[response.width * response.height - 1] == 240);
    request=fsu_request(300); request.width=request.height=400;
    memset(pixels,218,sizeof pixels);
    for (unsigned y=0;y<100;++y) memset(pixels+100*y,14,5);
    memset(pixels+100*22+20,18,35);
    request.flags=FSU101_BORDER;
    assert(fsu_render(&request,source,&response,&result_storage,&capacity,&result));
    assert(response.width==100 && response.height==100 && result[2500]==255 && result[2505]==218 && result[2225]==18);
    request.flags=FSU101_BACKGROUND;
    memset(pixels+100*50+20,202,55);
    assert(fsu_render(&request,source,&response,&result_storage,&capacity,&result));
    assert(result[5525]==255 && result[5025]==255 && result[2225]==18);
    memset(pixels,252,sizeof pixels);
    for (int y=0;y<100;++y) for (int x=0;x<100;++x)
        if ((x-24)*(x-24)+(y-50)*(y-50)<=19*19) pixels[100*y+x]=18;
    memset(pixels+100*78+60,12,15);
    request.flags=FSU101_PUNCH;
    assert(fsu_render(&request,source,&response,&result_storage,&capacity,&result));
    assert(result[5024]==255 && result[7865]==12);
    memset(pixels,200,sizeof pixels); pixels[5050]=100;
    request.flags=FSU101_DESCREEN;
    assert(fsu_render(&request,source,&response,&result_storage,&capacity,&result) && result[5050]==175);
    request.flags=FSU101_SHARPEN;
    assert(fsu_render(&request,source,&response,&result_storage,&capacity,&result) && result[5050]==25);
    uint8_t rgb[60*3];
    for (unsigned i=0;i<sizeof rgb;i+=3) {rgb[i]=200;rgb[i+1]=25;rgb[i+2]=15;}
    Image color={rgb,10,6,30,3};
    request.width=40;request.height=24;
    for (unsigned mode=FSU_GRAY;mode<=FSU_ADAPTIVE;++mode) {
        request.flags=1u<<FSU101_INK_SHIFT; request.mode=mode;
        assert(fsu_render(&request,color,&response,&result_storage,&capacity,&result));
        assert(result[0]==255);
        request.flags=4u<<FSU101_INK_SHIFT;
        assert(fsu_render(&request,color,&response,&result_storage,&capacity,&result));
        if (mode!=FSU_ADAPTIVE) assert(result[0]==0);
    }
    /* A tilted set of text baselines becomes horizontal without resizing. */
    uint8_t lines[360*150];
    memset(lines,244,sizeof lines);
    for (unsigned x=30;x<320;++x) for (unsigned y=22;y<110;y+=16)
        if (x%21<16) lines[(y+x/16)*360+x]=22;
    Image slanted={lines,360,150,360,1};
    request.width=1440;request.height=600;request.mode=FSU_GRAY;request.flags=FSU101_DESKEW;
    assert(fsu_render(&request,slanted,&response,&result_storage,&capacity,&result));
    unsigned longest=0;
    for (unsigned y=0;y<150;++y) {
        unsigned dark=0;
        for (unsigned x=0;x<360;++x) dark+=result[y*360+x]<80;
        if (dark>longest) longest=dark;
    }
    assert(longest>90 && response.width==360 && response.height==150);

    /* The crop frame points to glass coordinates, so a preview must keep
       this same tilted image in its original position when deskew is on. */
    request.width=360*8;
    request.height=150*8;
    request.flags=FSU101_PREVIEW|FSU101_DESKEW;
    assert(fsu_render(&request,slanted,&response,&result_storage,&capacity,&result));
    assert(response.width==360 && response.height==150);
    assert(memcmp(result,lines,sizeof lines)==0);
    free(result_storage);
    return 0;
}

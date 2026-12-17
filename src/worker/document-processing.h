/* Private image operations on unpacked 8-bit gray or interleaved RGB rows. */
#ifndef FSU_DOCUMENT_PROCESSING_H
#define FSU_DOCUMENT_PROCESSING_H

static unsigned luminance(const uint8_t *p, unsigned channels)
{
    return channels == 1 ? p[0] : (77u*p[0] + 150u*p[1] + 29u*p[2] + 128)/256;
}

static unsigned edge_depth(Image im, int vertical, int reverse)
{
    unsigned depth = vertical ? im.width : im.height;
    unsigned length = vertical ? im.height : im.width;
    unsigned limit = minimum(depth/6, 2048), samples = minimum(length, 128);
    for (unsigned i=0; i<limit; ++i) {
        unsigned hits=0, coord=reverse ? depth-1-i : i;
        for (unsigned j=0; j<samples; ++j) {
            unsigned pos=(j*length+length/2)/samples;
            if (brightness_at(im, vertical ? coord : pos, vertical ? pos : coord)<92) ++hits;
        }
        if (hits*4 < samples*3) return i;
    }
    return 0; /* No paper boundary found in the inspected band. */
}

static void erase_borders(uint8_t *pixels, Image im)
{
    unsigned left=edge_depth(im,1,0), right=edge_depth(im,1,1);
    unsigned top=edge_depth(im,0,0), bottom=edge_depth(im,0,1);
    for (unsigned y=0; y<im.height; ++y) {
        uint8_t *row=pixels+(size_t)y*im.stride;
        if (y<top || y>=im.height-bottom) memset(row,255,im.stride);
        else {
            memset(row,255,left*im.channels);
            memset(row+im.stride-right*im.channels,255,right*im.channels);
        }
    }
}

/* Estimate the paper from the bright end of a sparse local histogram.
   Only lift near-neutral ink close to that paper. Protect saturated marks. */
static int clear_background(uint8_t *pixels, Image im, unsigned dpi)
{
    unsigned tile=maximum(24,dpi/4), nx=(im.width+tile-1)/tile, ny=(im.height+tile-1)/tile;
    uint8_t *paper=malloc((size_t)nx*ny);
    if (!paper) return 0;
    for (unsigned ty=0; ty<ny; ++ty) for (unsigned tx=0; tx<nx; ++tx) {
        unsigned hist[64]={0}, count=0, step=maximum(1,tile/20);
        for (unsigned y=ty*tile; y<minimum((ty+1)*tile,im.height); y+=step)
            for (unsigned x=tx*tile; x<minimum((tx+1)*tile,im.width); x+=step) {
                ++hist[brightness_at(im,x,y)/4]; ++count;
            }
        unsigned q=63, sum=hist[q];
        while (q && sum*6<count) sum+=hist[--q];
        paper[(size_t)ty*nx+tx]=(uint8_t)maximum(152,4*q+3);
    }
    for (unsigned y=0; y<im.height; ++y) {
        unsigned gy=y>tile/2 ? y-tile/2 : 0, iy=gy/tile, by=minimum(iy+1,ny-1), fy=gy%tile;
        uint8_t *p=pixels+(size_t)y*im.stride;
        for (unsigned x=0; x<im.width; ++x,p+=im.channels) {
            unsigned gx=x>tile/2 ? x-tile/2 : 0, ix=gx/tile, bx=minimum(ix+1,nx-1), fx=gx%tile;
            unsigned a=(tile-fx)*paper[iy*nx+ix]+fx*paper[iy*nx+bx];
            unsigned b=(tile-fx)*paper[by*nx+ix]+fx*paper[by*nx+bx];
            unsigned white=((tile-fy)*a+fy*b)/(tile*tile);
            int difference=(int)white-(int)luminance(p,im.channels);
            if (difference>=68) continue;
            unsigned strength=(unsigned)(68-(difference<22 ? 22 : difference));
            if (im.channels==3) {
                unsigned chroma=maximum(p[0],maximum(p[1],p[2]))-minimum(p[0],minimum(p[1],p[2]));
                strength=strength*(48-minimum(chroma,48))/48;
            }
            for (unsigned c=0; c<im.channels; ++c) p[c]+=(uint8_t)((255-p[c])*strength/46);
        }
    }
    free(paper); return 1;
}

static int filter_detail(uint8_t *pixels, Image im, int sharpen)
{
    unsigned s=im.stride, ch=im.channels;
    uint8_t *lines=malloc((size_t)3*s);
    if (!lines) return 0;
    if (im.height>1) memcpy(lines,pixels,(size_t)2*s);
    for (unsigned y=1; y+1<im.height; ++y) {
        uint8_t *next=lines+((y+1)%3)*s;
        memcpy(next,pixels+(size_t)(y+1)*s,s);
        const uint8_t *mid=lines+(y%3)*s, *prev=lines+((y-1)%3)*s;
        uint8_t *dst=pixels+(size_t)y*s;
        for (unsigned j=ch; j+ch<s; ++j) {
            int smooth=(prev[j-ch]+2*prev[j]+prev[j+ch]+2*mid[j-ch]+4*mid[j]+2*mid[j+ch]
                       +next[j-ch]+2*next[j]+next[j+ch]+8)/16;
            int v=sharpen ? 2*mid[j]-smooth : smooth;
            dst[j]=(uint8_t)(v<0 ? 0 : v>255 ? 255 : v);
        }
    }
    free(lines); return 1;
}

/* A punch must have the size and almost-circular silhouette of a binding hole
   and a light surround. Sample both axes, then validate the entire candidate. */
static void erase_holes(uint8_t *pixels, Image im, unsigned dpi)
{
    unsigned small=maximum(4,dpi*3/25), large=maximum(small,dpi*9/25);
    unsigned step=maximum(1,small/3), margin=dpi*18/25+1;
    for (unsigned y=1; y+1<im.height; y+=step) {
        for (unsigned x=1; x+1<im.width; x+=step) {
            if (y>margin && y+margin<im.height && x>margin && x+margin<im.width) {
                x=im.width-margin-1; continue;
            }
            if (brightness_at(im,x,y)>70) continue;
            unsigned l=x,r=x,t=y,b=y;
            while (l && x-l<=large && brightness_at(im,l-1,y)<110) --l;
            while (r+1<im.width && r-x<=large && brightness_at(im,r+1,y)<110) ++r;
            unsigned cx=(l+r)/2;
            while (t && y-t<=large && brightness_at(im,cx,t-1)<110) --t;
            while (b+1<im.height && b-y<=large && brightness_at(im,cx,b+1)<110) ++b;
            unsigned cy=(t+b)/2;
            l=r=cx;
            while (l && cx-l<=large && brightness_at(im,l-1,cy)<110) --l;
            while (r+1<im.width && r-cx<=large && brightness_at(im,r+1,cy)<110) ++r;
            unsigned w=r-l+1,h=b-t+1;
            if (w<small || w>large || h<small || h>large || minimum(w,h)*5<maximum(w,h)*4 ||
                l<2 || t<2 || r+2>=im.width || b+2>=im.height) continue;
            unsigned dark=0, rim=0;
            for (unsigned i=t-1;i<=b+1;++i) {
                rim+=brightness_at(im,l-1,i)<150 || brightness_at(im,r+1,i)<150;
                for (unsigned j=l;j<=r;++j) if (i>=t && i<=b) dark+=brightness_at(im,j,i)<110;
            }
            for (unsigned j=l;j<=r;++j) rim+=brightness_at(im,j,t-1)<150 || brightness_at(im,j,b+1)<150;
            if (rim>(w+h)/12 || dark*100<w*h*64 || dark*100>w*h*86) continue;
            for (unsigned i=t-1;i<=b+1;++i)
                memset(pixels+(size_t)i*im.stride+(l-1)*im.channels,255,(w+2)*im.channels);
        }
    }
}

/* Score near-horizontal text baselines at thumbnail scale. A page with too
   little ink or no clear projection peak keeps its original orientation. */
static int deskew_page(uint8_t *pixels, Image im)
{
    unsigned step=maximum(1,(maximum(im.width,im.height)+599)/600);
    unsigned w=(im.width+step-1)/step, h=(im.height+step-1)/step, pad=w/8+2;
    uint8_t *ink=calloc((size_t)w*h,1);
    unsigned *hist=calloc(h+2*pad,sizeof *hist);
    if (!ink || !hist) { free(ink); free(hist); return 0; }
    unsigned count=0;
    for (unsigned y=1;y<h;++y) for (unsigned x=w/24;x<w-w/24;++x) {
        unsigned v=brightness_at(im,x*step,y*step);
        if (v<150 && brightness_at(im,x*step,(y-1)*step)>v+36) { ink[y*w+x]=1; ++count; }
    }
    uint64_t best=0,straight=0;
    int slope=0;
    if (count>w/2) for (int k=-16;k<=16;++k) {
        memset(hist,0,(h+2*pad)*sizeof *hist);
        for (unsigned x=0;x<w;++x) {
            int offset=(int)pad-((int)x-(int)w/2)*k/192;
            for (unsigned y=1;y<h;++y) if (ink[y*w+x]) ++hist[(int)y+offset];
        }
        uint64_t score=0;
        for (unsigned y=0;y<h+2*pad;++y) score+=(uint64_t)hist[y]*hist[y];
        if (!k) straight=score;
        if (score>best || (score==best && abs(k)<abs(slope))) {best=score;slope=k;}
    }
    free(ink);free(hist);
    if (!slope || best*100<straight*118) return 1;
    /* Fixed-point inverse rotation with a white fill, keeping the same frame. */
    uint8_t *src=malloc((size_t)im.stride*im.height);
    if (!src) return 0;
    memcpy(src,pixels,(size_t)im.stride*im.height);
    int cos_q=65536-(slope*slope*65536)/(2*192*192), sin_q=slope*65536/192;
    for (unsigned y=0;y<im.height;++y) {
        int dy=(int)y-(int)im.height/2;
        int64_t u=(int64_t)(im.width/2)*65536-(int64_t)(im.width/2)*cos_q-(int64_t)dy*sin_q+32768;
        int64_t v=(int64_t)(im.height/2)*65536-(int64_t)(im.width/2)*sin_q+(int64_t)dy*cos_q+32768;
        uint8_t *row=pixels+(size_t)y*im.stride;
        for (unsigned x=0;x<im.width;++x,u+=cos_q,v+=sin_q,row+=im.channels) {
            if (u<0 || v<0 || (unsigned)(u>>16)>=im.width || (unsigned)(v>>16)>=im.height) memset(row,255,im.channels);
            else memcpy(row,src+(size_t)(v>>16)*im.stride+(u>>16)*im.channels,im.channels);
        }
    }
    free(src); return 1;
}
#endif

#pragma once
#include "backend.h"
#include <cstring>
#include <utility>

namespace fsu101 {
struct DisplayDibInfo {
    BITMAPINFOHEADER header{};
    RGBQUAD palette[256]{};
};
// Share pixel format, palettes and alignment between TWAIN and the scan canvas.
struct PackedDib {
    explicit PackedDib(const Frame& frame) :
        bits(frame.mode==FSU_RGB ? 24u : frame.mode==FSU_GRAY ? 8u : 1u),
        palette_size(bits<=8 ? 1u<<bits : 0u),row_bytes(fsu_stride(frame.width,frame.mode)),
        stride((row_bytes+3u)&~3u),offset(sizeof(BITMAPINFOHEADER)+palette_size*sizeof(RGBQUAD)),
        size(offset+std::size_t(stride)*frame.height) {}
    unsigned bits,palette_size,row_bytes,stride,offset;
    std::size_t size;

    void describe(const Frame& frame,BITMAPINFOHEADER* header,RGBQUAD* palette) const {
        header->biSize = sizeof *header;
        header->biWidth = frame.width;
        header->biHeight = frame.height;
        header->biPlanes = 1;
        header->biBitCount = static_cast<WORD>(bits);
        header->biCompression = BI_RGB;
        header->biSizeImage = stride * frame.height;
        header->biXPelsPerMeter = header->biYPelsPerMeter = (frame.dpi * 10000 + 127) / 254;
        header->biClrUsed = palette_size;

        for (unsigned index = 0; index < palette_size; ++index) {
            const auto shade = static_cast<BYTE>(index * 255 / (palette_size - 1));
            palette[index] = {shade, shade, shade, 0};
        }

    }

    // The native transfer uses a bottom-up DIB in its own allocation.
    void write(const Frame& frame,std::uint8_t* bytes) const {
        describe(frame,reinterpret_cast<BITMAPINFOHEADER*>(bytes),
                 reinterpret_cast<RGBQUAD*>(bytes+sizeof(BITMAPINFOHEADER)));
        for (unsigned y = 0; y < frame.height; ++y) {
            auto* target = bytes + offset + std::size_t(frame.height - 1 - y) * stride;
            const auto* source = frame.pixels.data() + std::size_t(y) * row_bytes;
            if (frame.mode == FSU_RGB) {
                for (unsigned x = 0; x < row_bytes; x += 3) {
                    target[x] = source[x + 2];
                    target[x + 1] = source[x + 1];
                    target[x + 2] = source[x];
                }
            } else {
                std::memcpy(target, source, row_bytes);
            }
        }
    }

    // ENDXFER releases the source's original pixels. Keep them top-down and at
    // their delivered bit depth so reviewing a 1200 dpi page needs no BGRA copy.
    void take_for_display(Frame&& frame,DisplayDibInfo& info,std::vector<uint8_t>& pixels) const {
        const bool pad=stride!=row_bytes;
        if (pad) {
            const size_t padded=size_t(stride)*frame.height;
            frame.pixels.reserve(padded);
            frame.pixels.resize(padded);
        }
        if (pad || frame.mode==FSU_RGB) {
            for (unsigned y=frame.height;y-- > 0;) {
                auto* row=frame.pixels.data()+size_t(y)*stride;
                if (pad) {
                    std::memmove(row,frame.pixels.data()+size_t(y)*row_bytes,row_bytes);
                    std::memset(row+row_bytes,0,stride-row_bytes);
                }
                if (frame.mode==FSU_RGB)
                    for (unsigned x=0;x<row_bytes;x+=3) std::swap(row[x],row[x+2]);
            }
        }
        describe(frame,&info.header,info.palette);
        info.header.biHeight=-info.header.biHeight;
        pixels=std::move(frame.pixels);
    }
};
}

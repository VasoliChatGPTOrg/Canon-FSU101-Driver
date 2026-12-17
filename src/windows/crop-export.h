#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace fsu101 {
// Export the top-down canvas source, never the scaled window or its overlays.
// Preserve the delivered gray / binary palettes, even for unaligned crops.
class CropExport {
    const BYTE* pixels_;
    RECT area_;
    unsigned source_bits_, source_stride_;
    BITMAPINFOHEADER header_{};
public:
    CropExport(const void* pixels, LONG width, unsigned bits, LONG ppm, RECT selection)
        : pixels_(static_cast<const BYTE*>(pixels)), area_(selection), source_bits_(bits),
          source_stride_((width*bits+31)/32*4) {
        auto& h=header_;
        h.biSize=sizeof h;
        h.biWidth=area_.right-area_.left;
        h.biHeight=area_.bottom-area_.top;
        h.biPlanes=1;
        h.biBitCount=bits==32 ? 24 : bits;
        h.biClrUsed=bits<=8 ? 1u<<bits : 0;
        h.biXPelsPerMeter=h.biYPelsPerMeter=ppm;
        h.biSizeImage=stride()*h.biHeight;
    }
    unsigned stride() const {return (header_.biWidth*header_.biBitCount+31)/32*4;}
    unsigned offset() const {return sizeof header_+header_.biClrUsed*sizeof(RGBQUAD);}
    template<class Write> bool write(Write send) const {
        if (!send(&header_,sizeof header_)) return false;
        for (unsigned i=0;i<header_.biClrUsed;++i) {
            BYTE v=static_cast<BYTE>(i*255/(header_.biClrUsed-1));
            RGBQUAD gray{v,v,v,0};
            if (!send(&gray,sizeof gray)) return false;
        }
        std::vector<BYTE> row(stride());
        for (LONG y=area_.bottom;y-->area_.top;) {
            const auto* src=pixels_+size_t(y)*source_stride_;
            if (source_bits_==1) {
                std::memset(row.data(),0,row.size());
                for (LONG x=0;x<header_.biWidth;++x) {
                    const LONG pos=x+area_.left;
                    if (src[pos/8]&(128>>(pos%8))) row[x/8]|=128>>(x%8);
                }
            } else if (source_bits_==32) {
                for (LONG x=0;x<header_.biWidth;++x)
                    std::memcpy(row.data()+3*x,src+4*(area_.left+x),3);
            } else {
                const auto bytes=source_bits_/8;
                std::memcpy(row.data(),src+area_.left*bytes,header_.biWidth*bytes);
            }
            if (!send(row.data(),stride())) return false;
        }
        return true;
    }
    bool copy(HWND owner) const {
        HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,offset()+header_.biSizeImage);
        if (!data) return false;
        auto* cursor=static_cast<BYTE*>(GlobalLock(data));
        bool ok=false;
        if (cursor) {
            try {
                ok=write([&](const void* ptr,DWORD size) {
                    std::memcpy(cursor,ptr,size); cursor+=size; return true;
                });
            } catch (const std::bad_alloc&) {}
            GlobalUnlock(data);
        }
        if (ok && OpenClipboard(owner)) {
            ok=EmptyClipboard() && SetClipboardData(CF_DIB,data);
            CloseClipboard();
            if (ok) return true;
        }
        GlobalFree(data);
        return false;
    }
    bool save(const std::wstring& path) const {
        wchar_t temp[MAX_PATH]{};
        const auto slash=path.find_last_of(L"\\/");
        if (slash==std::wstring::npos || !GetTempFileNameW(path.substr(0,slash+1).c_str(),L"FSU",0,temp)) return false;
        HANDLE file=CreateFileW(temp,GENERIC_WRITE,0,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file!=INVALID_HANDLE_VALUE) {
            auto send=[&](const void* ptr,DWORD size) {
                DWORD done=0;
                return WriteFile(file,ptr,size,&done,nullptr) && done==size;
            };
            BITMAPFILEHEADER bmp{};
            bmp.bfType=0x4d42;
            bmp.bfOffBits=sizeof bmp+offset();
            bmp.bfSize=bmp.bfOffBits+header_.biSizeImage;
            bool ok=false;
            try {ok=send(&bmp,sizeof bmp) && write(send);} catch (const std::bad_alloc&) {}
            if (CloseHandle(file) && ok && MoveFileExW(temp,path.c_str(),MOVEFILE_REPLACE_EXISTING)) return true;
        }
        DeleteFileW(temp);
        return false;
    }
};
}

#include "text-orientation.h"
#include <roapi.h>
#include <winstring.h>
#include <robuffer.h>
#include <asyncinfo.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>

namespace fsu101 {
namespace {
using Microsoft::WRL::ComPtr;

// The MinGW releases used by the two build environments provide different
// WinRT headers. Declare the required prefixes from the public Windows SDK ABI.
struct Buffer : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Capacity(UINT32*)=0;
    virtual HRESULT STDMETHODCALLTYPE get_Length(UINT32*)=0;
    virtual HRESULT STDMETHODCALLTYPE put_Length(UINT32)=0;
};
struct Buffers : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Create(UINT32,Buffer**)=0;
};
constexpr GUID buffers_id{0x71af914d,0xc10f,0x484b,{0xbc,0x50,0x14,0xbc,0x62,0x3b,0x3a,0x27}};
struct Bitmaps : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Copy(IInspectable*,IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE Convert(IInspectable*,int,IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE ConvertWithAlpha(IInspectable*,int,int,IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE CreateCopyFromBuffer(Buffer*,int,INT32,INT32,IInspectable**)=0;
};
constexpr GUID bitmaps_id{0xdf0385db,0x672f,0x4a9d,{0x80,0x6e,0xc2,0x44,0x2f,0x34,0x3e,0x86}};
constexpr int gray8=62;
struct Angle : IInspectable { virtual HRESULT STDMETHODCALLTYPE get_Value(double*)=0; };
struct Result : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Lines(IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE get_TextAngle(Angle**)=0;
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING*)=0;
};
struct Recognition : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(IUnknown*)=0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(IUnknown**)=0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(Result**)=0;
};
struct Engine : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE RecognizeAsync(IInspectable*,Recognition**)=0;
};
struct Engines : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_MaxImageDimension(UINT32*)=0;
    virtual HRESULT STDMETHODCALLTYPE get_AvailableRecognizerLanguages(IInspectable**)=0;
    virtual HRESULT STDMETHODCALLTYPE IsLanguageSupported(IInspectable*,boolean*)=0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromLanguage(IInspectable*,Engine**)=0;
    virtual HRESULT STDMETHODCALLTYPE TryCreateFromUserProfileLanguages(Engine**)=0;
};
constexpr GUID engines_id{0x5bffa85a,0x3384,0x3540,{0x99,0x40,0x69,0x91,0x20,0xd4,0x28,0xa8}};

template<class Interface> bool factory(const wchar_t* name,REFIID id,ComPtr<Interface>& destination)
{
    HSTRING str=nullptr;
    if (FAILED(WindowsCreateString(name,static_cast<UINT32>(wcslen(name)),&str))) return false;
    HRESULT hr=RoGetActivationFactory(str,id,reinterpret_cast<void**>(destination.GetAddressOf()));
    WindowsDeleteString(str);
    return SUCCEEDED(hr);
}

unsigned score_text(HSTRING text)
{
    UINT32 length=0;
    const auto* chars=WindowsGetStringRawBuffer(text,&length);
    unsigned score=0,word=0;
    for (UINT32 i=0;i<=length;++i) {
        WORD type=0;
        if (i<length && GetStringTypeW(CT_CTYPE1,chars+i,1,&type) && (type&(C1_ALPHA|C1_DIGIT))) ++word;
        else { if (word>=2) score+=std::min(word,12u); word=0; }
    }
    return score;
}
}

unsigned text_orientation(const Frame& f,const std::atomic_bool& cancelled)
{
    const HRESULT init=RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(init)) return 0;
    struct Apartment { ~Apartment(){RoUninitialize();} } apartment;
    ComPtr<Engines> engines;
    ComPtr<Engine> engine;
    ComPtr<Buffers> buffers;
    ComPtr<Bitmaps> bitmaps;
    UINT32 limit=0;
    if (!factory(L"Windows.Media.Ocr.OcrEngine",engines_id,engines) ||
        FAILED(engines->TryCreateFromUserProfileLanguages(&engine)) || !engine ||
        FAILED(engines->get_MaxImageDimension(&limit)) || !limit ||
        !factory(L"Windows.Storage.Streams.Buffer",buffers_id,buffers) ||
        !factory(L"Windows.Graphics.Imaging.SoftwareBitmap",bitmaps_id,bitmaps)) return 0;
    limit=std::min(limit,1800u);
    const unsigned step=(std::max(f.width,f.height)+limit-1)/limit;
    const unsigned w=(f.width+step-1)/step,h=(f.height+step-1)/step;
    ComPtr<Buffer> buffer;
    ComPtr<Windows::Storage::Streams::IBufferByteAccess> bytes;
    BYTE* data=nullptr;
    if (FAILED(buffers->Create(w*h,&buffer)) || FAILED(buffer->put_Length(w*h)) ||
        FAILED(buffer.As(&bytes)) || FAILED(bytes->Buffer(&data))) return 0;
    std::array<unsigned,4> scores{};
    const auto deadline=GetTickCount64()+12000;
    for (unsigned turn=0;turn<4;++turn) {
        const unsigned outw=(turn&1) ? h : w;
        for (unsigned y=0;y<h;++y) {
            if (cancelled || GetTickCount64()>=deadline) return 0;
            const auto* row=f.pixels.data()+size_t(y*step)*fsu_stride(f.width,f.mode);
            for (unsigned x=0;x<w;++x) {
                unsigned ix=x*step;
                unsigned ox=turn==0 ? x : turn==1 ? h-1-y : turn==2 ? w-1-x : y;
                unsigned oy=turn==0 ? y : turn==1 ? x : turn==2 ? h-1-y : w-1-x;
                if (f.mode==FSU_RGB) data[oy*outw+ox]=uint8_t((77*row[ix*3]+150*row[ix*3+1]+29*row[ix*3+2])/256);
                else if (f.mode==FSU_GRAY) data[oy*outw+ox]=row[ix];
                else data[oy*outw+ox]=(row[ix/8]&(0x80>>(ix%8))) ? 255 : 0;
            }
        }
        ComPtr<IInspectable> bitmap;
        ComPtr<Recognition> operation;
        ComPtr<IAsyncInfo> info;
        if (FAILED(bitmaps->CreateCopyFromBuffer(buffer.Get(),gray8,outw,w*h/outw,&bitmap)) ||
            FAILED(engine->RecognizeAsync(bitmap.Get(),&operation)) || FAILED(operation.As(&info))) return 0;
        AsyncStatus status=Started;
        while (SUCCEEDED(info->get_Status(&status)) && status==Started) {
            if (cancelled || GetTickCount64()>=deadline) { info->Cancel(); return 0; }
            Sleep(15);
        }
        ComPtr<Result> result;
        HSTRING text=nullptr;
        if (status!=Completed || FAILED(operation->GetResults(&result)) || FAILED(result->get_Text(&text))) return 0;
        unsigned candidate=turn;
        ComPtr<Angle> angle;
        double degrees=0;
        if (SUCCEEDED(result->get_TextAngle(&angle)) && angle && SUCCEEDED(angle->get_Value(&degrees)) &&
            std::isfinite(degrees) && std::abs(degrees)<=360) {
            const int quarter=int(std::lround(degrees/90));
            if (std::abs(degrees-90*quarter)<15)
                candidate=unsigned(int(turn)-quarter+8)%4;
        }
        scores[candidate]+=score_text(text); WindowsDeleteString(text);
    }
    unsigned best=unsigned(std::max_element(scores.begin(),scores.end())-scores.begin());
    unsigned winner=scores[best]; scores[best]=0;
    unsigned runner=*std::max_element(scores.begin(),scores.end());
    return winner>=12 && winner>=runner+4 && winner*4>=runner*5 ? best : 0;
}
}

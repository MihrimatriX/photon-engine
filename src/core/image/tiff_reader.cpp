// tiff_reader.cpp — Windows Imaging Component ile TIFF çözme.
#include "core/image/tiff_reader.h"

#include "core/platform/path.h"

#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>
#endif

namespace photon {

bool fileIsTiff(const std::string& path) {
    std::ifstream in(pathFromUtf8(path), std::ios::binary);
    unsigned char b[4] = {};
    if (!in.read(reinterpret_cast<char*>(b), 4)) return false;
    return (b[0] == 'I' && b[1] == 'I' && (b[2] == 42 || b[2] == 43) && b[3] == 0) || (b[0] == 'M' && b[1] == 'M' && b[2] == 0 && (b[3] == 42 || b[3] == 43));
}

#ifdef _WIN32

bool tiffSupported() { return true; }

bool decodeTiffFile(const std::string& path, int channels, int maxDim, std::vector<uint8_t>& out, int& w, int& h) {
    using Microsoft::WRL::ComPtr;
    // Dokular arka plan iş parçacıklarında okunur: COM her çağrıda açılıp kapanır. İş parçacığı başka kiplerde
    // açılmışsa (RPC_E_CHANGED_MODE) olduğu gibi kullanılır.
    struct Com {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~Com() {
            if (SUCCEEDED(hr)) CoUninitialize();
        }
    } com;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(pathFromUtf8(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder))) return false;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return false;
    UINT fw = 0, fh = 0;
    if (FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0 || fw > static_cast<UINT>(maxDim) || fh > static_cast<UINT>(maxDim)) return false;
    ComPtr<IWICBitmapSource> rgba;
    if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame.Get(), &rgba))) return false;
    const size_t n = static_cast<size_t>(fw) * fh;
    std::vector<uint8_t> px(n * 4);
    // CopyPixels tamponun boyunu 32 bit alır: büyük doku şerit şerit okunur.
    constexpr UINT kRows = 512;
    for (UINT y = 0; y < fh; y += kRows) {
        const UINT rows = fh - y < kRows ? fh - y : kRows;
        const WICRect r{0, static_cast<INT>(y), static_cast<INT>(fw), static_cast<INT>(rows)};
        if (FAILED(rgba->CopyPixels(&r, fw * 4, fw * 4 * rows, px.data() + static_cast<size_t>(y) * fw * 4))) return false;
    }
    if (channels == 3) {
        for (size_t i = 0; i < n; ++i)
            for (size_t c = 0; c < 3; ++c) px[i * 3 + c] = px[i * 4 + c];
        px.resize(n * 3);
    }
    out = std::move(px);
    w = static_cast<int>(fw);
    h = static_cast<int>(fh);
    return true;
}

#else

bool tiffSupported() { return false; }
bool decodeTiffFile(const std::string&, int, int, std::vector<uint8_t>&, int&, int&) { return false; }

#endif

} // namespace photon

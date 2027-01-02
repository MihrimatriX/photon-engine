// video_mp4.cpp — bkz. video_mp4.h.
//
// Media Foundation DLL'leri çalışırken yüklenir: doğrudan bağlansa program, bu DLL'lerin bulunmadığı
// Windows N sürümlerinde hiç açılmazdı.
#include "core/io/video_mp4.h"

#include "core/image/image_io.h"
#include "core/platform/path.h"
#include "core/platform/process.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numeric>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h önce gelmeli
#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#endif

namespace photon {

namespace fs = std::filesystem;

namespace {

bool fail(std::string* error, const std::string& text) {
    if (error) *error = text;
    return false;
}

#ifdef _WIN32

uint64_t bigEndian(const char* p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v = v << 8 | static_cast<uint8_t>(p[i]);
    return v;
}

/// moov içindeki parça adreslerini (stco, co64) @p shift bayt ileri alır. Yapı beklenmedikse ya da 32 bit
/// yetmiyorsa false.
bool shiftChunkOffsets(char* box, size_t size, uint64_t shift) {
    for (size_t at = 0; at < size;) {
        if (size - at < 8) return false;
        const size_t length = static_cast<size_t>(bigEndian(box + at, 4));
        if (length < 8 || length > size - at) return false;
        const std::string type(box + at + 4, 4);
        char* body = box + at + 8;
        if (type == "moov" || type == "trak" || type == "mdia" || type == "minf" || type == "stbl") {
            if (!shiftChunkOffsets(body, length - 8, shift)) return false;
        } else if (type == "stco" || type == "co64") {
            const int bytes = type == "stco" ? 4 : 8;
            if (length < 16 || bigEndian(body + 4, 4) * bytes > length - 16) return false;
            const size_t count = static_cast<size_t>(bigEndian(body + 4, 4));
            for (size_t i = 0; i < count; ++i) {
                char* entry = body + 8 + i * static_cast<size_t>(bytes);
                uint64_t v = bigEndian(entry, bytes) + shift;
                if (bytes == 4 && v > 0xFFFFFFFFull) return false;
                for (int b = bytes - 1; b >= 0; --b, v >>= 8) entry[b] = static_cast<char>(v & 0xFF);
            }
        }
        at += length;
    }
    return true;
}

/// Kodlayıcı dizini (moov) sona yazar; burada görüntü verisinin (mdat) önüne alınır. Media Foundation'ın bu işi
/// yapan ayarı (MF_MPEG4SINK_MOOV_BEFORE_MDAT) bozuk dosya üretti. Olmazsa dosya olduğu gibi kalır, yine oynar.
void moveIndexFirst(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::error_code ec;
    const uint64_t total = fs::file_size(path, ec);
    uint64_t data = 0, index = 0, indexSize = 0;
    for (uint64_t at = 0; in && at + 8 <= total;) {
        char head[16] = {};
        in.seekg(static_cast<std::streamoff>(at));
        in.read(head, 8);
        uint64_t length = bigEndian(head, 4);
        if (length == 1 && in.read(head + 8, 8)) length = bigEndian(head + 8, 8);
        if (length < 8 || length > total - at) return;
        const std::string type(head + 4, 4);
        if (type == "mdat" && !data) data = at;
        if (type == "moov") index = at, indexSize = length;
        at += length;
    }
    if (!in || !data || index < data || indexSize > (1u << 30)) return;
    std::vector<char> moov(static_cast<size_t>(indexSize));
    in.seekg(static_cast<std::streamoff>(index));
    if (!in.read(moov.data(), static_cast<std::streamsize>(moov.size())) || !shiftChunkOffsets(moov.data(), moov.size(), indexSize)) return;

    fs::path ordered = path;
    ordered += ".tmp";
    std::ofstream out(ordered, std::ios::binary);
    std::vector<char> block(1u << 20);
    const auto copy = [&](uint64_t from, uint64_t to) {
        in.seekg(static_cast<std::streamoff>(from));
        while (from < to && in && out) {
            const auto n = static_cast<std::streamsize>(std::min<uint64_t>(block.size(), to - from));
            in.read(block.data(), n);
            out.write(block.data(), n);
            from += static_cast<uint64_t>(n);
        }
    };
    copy(0, data);
    out.write(moov.data(), static_cast<std::streamsize>(moov.size()));
    copy(data, index);
    copy(index + indexSize, total);
    out.close();
    const bool ok = in && out;
    in.close();
    if (ok) fs::rename(ordered, path, ec);
    if (!ok || ec) fs::remove(ordered, ec);
}

using Microsoft::WRL::ComPtr;

struct MediaFoundation {
    HMODULE platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readWrite = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&::MFStartup) startup = find<decltype(&::MFStartup)>(platform, "MFStartup");
    decltype(&::MFShutdown) shutdown = find<decltype(&::MFShutdown)>(platform, "MFShutdown");
    decltype(&::MFCreateAttributes) createAttributes = find<decltype(&::MFCreateAttributes)>(platform, "MFCreateAttributes");
    decltype(&::MFCreateMediaType) createMediaType = find<decltype(&::MFCreateMediaType)>(platform, "MFCreateMediaType");
    decltype(&::MFCreateSample) createSample = find<decltype(&::MFCreateSample)>(platform, "MFCreateSample");
    decltype(&::MFCreateMemoryBuffer) createBuffer = find<decltype(&::MFCreateMemoryBuffer)>(platform, "MFCreateMemoryBuffer");
    decltype(&::MFCreateSinkWriterFromURL) createWriter =
        find<decltype(&::MFCreateSinkWriterFromURL)>(readWrite, "MFCreateSinkWriterFromURL");
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    bool started = startup && shutdown && createAttributes && createMediaType && createSample && createBuffer && createWriter &&
                   SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));

    MediaFoundation() = default;
    MediaFoundation(const MediaFoundation&) = delete;
    MediaFoundation& operator=(const MediaFoundation&) = delete;
    ~MediaFoundation() {
        if (started) shutdown();
        if (com) CoUninitialize();
        if (readWrite) FreeLibrary(readWrite);
        if (platform) FreeLibrary(platform);
    }

private:
    template <class F>
    static F find(HMODULE module, const char* name) {
        return module ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
    }
};

std::string code(HRESULT hr) {
    char text[16];
    std::snprintf(text, sizeof(text), " (0x%08lX)", static_cast<unsigned long>(hr));
    return text;
}

/// sRGB kodlu RGBA → NV12, BT.709 sınırlı aralık; renk 2×2 pikselin ortalamasıdır.
void toNv12(const uint8_t* rgba, int sourceWidth, int w, int h, uint8_t* out) {
    const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
    const auto pixel = [&](int x, int y) { return rgba + (static_cast<size_t>(y) * sourceWidth + x) * 4; };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = pixel(x, y);
            *out++ = byte(16.0f + (0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2]) * (219.0f / 255.0f));
        }
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2) {
            const uint8_t *a = pixel(x, y), *b = pixel(x + 1, y), *c = pixel(x, y + 1), *d = pixel(x + 1, y + 1);
            const float r = (a[0] + b[0] + c[0] + d[0]) * 0.25f, g = (a[1] + b[1] + c[1] + d[1]) * 0.25f,
                        bl = (a[2] + b[2] + c[2] + d[2]) * 0.25f;
            const float luma = 0.2126f * r + 0.7152f * g + 0.0722f * bl;
            *out++ = byte(128.0f + (bl - luma) / 1.8556f * (224.0f / 255.0f));
            *out++ = byte(128.0f + (r - luma) / 1.5748f * (224.0f / 255.0f));
        }
}

/// Videoda saydamlık yoktur: PNG'nin düz alfası siyahın üstüne bindirilir (yoksa yarı saydam kenar tam renk olur).
void flattenAlpha(std::vector<uint8_t>& rgba) {
    for (size_t i = 0; i + 3 < rgba.size(); i += 4)
        if (const unsigned a = rgba[i + 3]; a != 255)
            for (size_t c = 0; c < 3; ++c) rgba[i + c] = static_cast<uint8_t>((rgba[i + c] * a + 127u) / 255u);
}

/// Media Foundation yoksa ya da bu boyutu kodlayamıyorsa @p unsupported true olur (ffmpeg denenir).
bool encodeWithMediaFoundation(const std::vector<std::string>& frames, const fs::path& out, const VideoOptions& options,
                               std::string* error, const std::atomic<bool>* cancel, bool& unsupported) {
    unsupported = true;
    MediaFoundation mf;
    if (!mf.started) return fail(error, "Windows'un video kodlayıcısı (Media Foundation) bu sistemde yok");

    std::vector<uint8_t> rgba;
    int sourceWidth = 0, sourceHeight = 0;
    if (!loadRGBA8(frames.front(), rgba, sourceWidth, sourceHeight)) {
        unsupported = false;
        return fail(error, "Kare okunamadı: " + frames.front());
    }
    const int w = sourceWidth & ~1, h = sourceHeight & ~1;
    const UINT32 rate = static_cast<UINT32>(std::lround(options.fps * 1000.0f)), divisor = std::gcd(rate, 1000u);

    ComPtr<IMFAttributes> settings, encoder;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFMediaType> target, source;
    DWORD stream = 0;
    HRESULT hr = mf.createAttributes(&settings, 1);
    if (SUCCEEDED(hr)) hr = settings->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (SUCCEEDED(hr)) hr = mf.createWriter(out.c_str(), nullptr, settings.Get(), &writer);
    const auto describe = [&](IMFMediaType* type, const GUID& format) {
        HRESULT r = type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        if (SUCCEEDED(r)) r = type->SetGUID(MF_MT_SUBTYPE, format);
        if (SUCCEEDED(r)) r = MFSetAttributeSize(type, MF_MT_FRAME_SIZE, static_cast<UINT32>(w), static_cast<UINT32>(h));
        if (SUCCEEDED(r)) r = MFSetAttributeRatio(type, MF_MT_FRAME_RATE, rate / divisor, 1000u / divisor);
        if (SUCCEEDED(r)) r = MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        if (SUCCEEDED(r)) r = type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        if (SUCCEEDED(r)) r = type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
        if (SUCCEEDED(r)) r = type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
        if (SUCCEEDED(r)) r = type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
        if (SUCCEEDED(r)) r = type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        return r;
    };
    if (SUCCEEDED(hr)) hr = mf.createMediaType(&target);
    if (SUCCEEDED(hr)) hr = describe(target.Get(), MFVideoFormat_H264);
    // Zorunlu alan; nitelik kipinde yalnız başlangıç tahminidir.
    if (SUCCEEDED(hr))
        hr = target->SetUINT32(MF_MT_AVG_BITRATE,
                               static_cast<UINT32>(std::clamp(0.15 * w * h * static_cast<double>(options.fps), 5e5, 1e8)));
    if (SUCCEEDED(hr)) hr = target->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    if (SUCCEEDED(hr)) hr = writer->AddStream(target.Get(), &stream);
    if (SUCCEEDED(hr)) hr = mf.createMediaType(&source);
    if (SUCCEEDED(hr)) hr = describe(source.Get(), MFVideoFormat_NV12);
    if (SUCCEEDED(hr)) hr = source->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(w));
    if (SUCCEEDED(hr)) hr = mf.createAttributes(&encoder, 4);
    if (SUCCEEDED(hr)) hr = encoder->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
    if (SUCCEEDED(hr)) hr = encoder->SetUINT32(CODECAPI_AVEncCommonQuality, static_cast<UINT32>(std::clamp(options.quality, 1, 100)));
    if (SUCCEEDED(hr)) hr = encoder->SetUINT32(CODECAPI_AVEncMPVGOPSize, static_cast<UINT32>(std::lround(options.fps * 2.0f)));
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(stream, source.Get(), encoder.Get());
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();
    if (FAILED(hr))
        return fail(error, "Windows'un H.264 kodlayıcısı " + std::to_string(w) + "x" + std::to_string(h) + " boyutunu kabul etmedi" + code(hr));
    unsupported = false;

    const DWORD bytes = static_cast<DWORD>(w) * static_cast<DWORD>(h) * 3 / 2;
    const auto time = [&](size_t i) { return static_cast<LONGLONG>(std::llround(static_cast<double>(i) * 1e7 / options.fps)); };
    for (size_t i = 0; i < frames.size(); ++i) {
        if (cancel && *cancel) return fail(error, "durduruldu");
        int fw = sourceWidth, fh = sourceHeight;
        if (i > 0 && !loadRGBA8(frames[i], rgba, fw, fh)) return fail(error, "Kare okunamadı: " + frames[i]);
        if (fw != sourceWidth || fh != sourceHeight) return fail(error, "Karelerin boyutu aynı değil: " + frames[i]);
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE* data = nullptr;
        hr = mf.createBuffer(bytes, &buffer);
        if (SUCCEEDED(hr)) hr = buffer->Lock(&data, nullptr, nullptr);
        if (SUCCEEDED(hr)) {
            flattenAlpha(rgba);
            toNv12(rgba.data(), sourceWidth, w, h, data);
            buffer->Unlock();
            hr = buffer->SetCurrentLength(bytes);
        }
        if (SUCCEEDED(hr)) hr = mf.createSample(&sample);
        if (SUCCEEDED(hr)) hr = sample->AddBuffer(buffer.Get());
        if (SUCCEEDED(hr)) hr = sample->SetSampleTime(time(i));
        if (SUCCEEDED(hr)) hr = sample->SetSampleDuration(time(i + 1) - time(i));
        if (SUCCEEDED(hr)) hr = writer->WriteSample(stream, sample.Get());
        if (FAILED(hr)) return fail(error, "Kare kodlanamadı: " + frames[i] + code(hr));
    }
    if (hr = writer->Finalize(); FAILED(hr)) return fail(error, "Video dosyası tamamlanamadı" + code(hr));
    return true;
}

#endif // _WIN32

bool encodeWithFfmpeg(const std::vector<std::string>& frames, const fs::path& out, const VideoOptions& options, std::string* error) {
    const fs::path list = pathFromUtf8(pathToUtf8(out) + ".txt");
    {
        std::ofstream f(list, std::ios::binary);
        for (const std::string& frame : frames) {
            std::error_code ec;
            std::string escaped;
            for (const char c : pathToUtf8(fs::absolute(pathFromUtf8(frame), ec))) escaped += c == '\'' ? std::string("'\\''") : std::string(1, c);
            f << "file '" << escaped << "'\n";
        }
        if (!f) return fail(error, "Yazılamadı: " + pathToUtf8(list));
    }
    const int crf = std::clamp(static_cast<int>(std::lround(38.0f - 0.275f * static_cast<float>(options.quality))), 8, 40); // 80 → 16
    const ProcessResult r = runProcess({"ffmpeg", "-y", "-nostdin", "-loglevel", "error", "-r", std::to_string(options.fps), "-f", "concat",
                                        "-safe", "0", "-i", pathToUtf8(list), "-vf",
                                        "format=gbrap,premultiply=inplace=1,crop=trunc(iw/2)*2:trunc(ih/2)*2,scale=out_color_matrix=bt709:out_range=tv", "-c:v", "libx264",
                                        "-crf", std::to_string(crf), "-pix_fmt", "yuv420p", "-color_primaries", "bt709", "-color_trc",
                                        "bt709", "-colorspace", "bt709", "-movflags", "+faststart", pathToUtf8(out)},
                                       3600);
    std::error_code ec;
    fs::remove(list, ec);
    if (!r.started) return fail(error, "ffmpeg bulunamadı");
    if (r.timedOut || r.exitCode != 0) return fail(error, "ffmpeg: " + r.output.substr(0, 400));
    return true;
}

} // namespace

bool encodeVideoMp4(const std::vector<std::string>& frames, const std::string& outPath, const VideoOptions& options, std::string* error,
                    const std::atomic<bool>* cancel) {
    if (frames.empty()) return fail(error, "Kare yok");
    if (!(options.fps >= 1.0f && options.fps <= 240.0f)) return fail(error, "Kare hızı 1–240 arasında olmalı");
    const fs::path out = pathFromUtf8(outPath);
    fs::path part = out;
    part.replace_extension(".part.mp4");
    std::error_code ec;
    bool ok = false, tryFfmpeg = true;
#ifdef _WIN32
    ok = encodeWithMediaFoundation(frames, part, options, error, cancel, tryFfmpeg);
    if (ok) moveIndexFirst(part);
#endif
    if (!ok && tryFfmpeg) {
        std::string why;
        ok = encodeWithFfmpeg(frames, part, options, &why);
        if (!ok && error) *error = error->empty() ? why : *error + "; " + why;
    }
    if (ok) {
        fs::rename(part, out, ec);
        ok = !ec || fail(error, "Yazılamadı: " + outPath);
    }
    if (!ok) fs::remove(part, ec);
    else if (error) error->clear();
    return ok;
}

std::vector<std::string> listVideoFrames(const std::string& folder) {
    std::vector<std::string> frames;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(folder), ec)) {
        std::string ext = pathToUtf8(e.path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if ((ext == ".png" || ext == ".jpg" || ext == ".jpeg") && e.is_regular_file(ec)) frames.push_back(pathToUtf8(e.path()));
    }
    std::sort(frames.begin(), frames.end());
    return frames;
}

} // namespace photon

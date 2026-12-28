// image_styles.cpp — Hazır görüntü stilleri, kullanıcı stillerinin dosyası ve küçük resimleri.
#include "scene/image_styles.h"

#include "core/color/transfer.h"
#include "core/platform/path.h"
#include "scene/document.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace photon {

const std::vector<ImageStyle>& builtinImageStyles() {
    static const std::vector<ImageStyle> styles = [] {
        std::vector<ImageStyle> s;
        auto add = [&](const char* id, const char* name, const char* hint, ToneMapOperator tmo, auto&& set) {
            ImageStyle st;
            st.id = id;
            st.name = name;
            st.hint = hint;
            st.tmo = tmo;
            set(st.imager);
            s.push_back(std::move(st));
        };
        using T = ToneMapOperator;
        add("neutral", "Nötr", "Malzeme renkleri olduğu gibi", T::PBRNeutral, [](ImagerSettings&) {});
        add("product", "Ürün", "Katalog çekimi: hafif kontrast ve parıltı", T::PBRNeutral, [](ImagerSettings& i) {
            i.contrast = 1.08f; i.saturation = 1.06f; i.bloomIntensity = 0.05f;
        });
        add("vivid", "Canlı", "Doygun renkler, güçlü kontrast", T::PBRNeutral, [](ImagerSettings& i) {
            i.contrast = 1.15f; i.saturation = 1.32f;
        });
        add("cinema", "Sinema", "Yumuşak ışıklar, koyu köşeler", T::AgX, [](ImagerSettings& i) {
            i.contrast = 1.2f; i.saturation = 1.05f; i.vignette = 0.28f; i.bloomIntensity = 0.12f;
        });
        add("warm", "Sıcak akşam", "Altın saat tonu", T::AgX, [](ImagerSettings& i) {
            i.whiteBalanceK = 8600.0f; i.contrast = 1.1f; i.saturation = 1.12f; i.bloomIntensity = 0.15f;
        });
        add("cool", "Serin sabah", "Mavimsi, sakin", T::PBRNeutral, [](ImagerSettings& i) {
            i.whiteBalanceK = 5300.0f; i.contrast = 1.05f; i.saturation = 0.92f;
        });
        add("film", "Soluk film", "Düşük kontrastlı eski film", T::AgX, [](ImagerSettings& i) {
            i.whiteBalanceK = 7200.0f; i.contrast = 0.86f; i.saturation = 0.78f; i.vignette = 0.15f;
        });
        add("night", "Gece parıltısı", "Işık kaynakları yıldız gibi parlar", T::ACES, [](ImagerSettings& i) {
            i.bloomIntensity = 0.45f; i.bloomRadius = 0.06f; i.glareIntensity = 0.35f; i.contrast = 1.08f;
        });
        add("mono", "Siyah beyaz", "Form ve ışık öne çıkar", T::Filmic, [](ImagerSettings& i) {
            i.saturation = 0.0f; i.contrast = 1.18f; i.vignette = 0.18f;
        });
        return s;
    }();
    return styles;
}

int findImageStyle(const std::vector<ImageStyle>& styles, ToneMapOperator tmo, const ImagerSettings& a) {
    auto near = [](float x, float y) { return std::abs(x - y) < 1e-4f * std::max({1.0f, std::abs(x), std::abs(y)}); };
    for (int i = 0; i < static_cast<int>(styles.size()); ++i) {
        const ImagerSettings& b = styles[static_cast<size_t>(i)].imager;
        if (styles[static_cast<size_t>(i)].tmo != tmo) continue;
        // Kapalı efektin yarıçapı, açısı gibi ayrıntıları görüntüyü değiştirmez: karşılaştırılmaz.
        const bool bloom = near(a.bloomIntensity, b.bloomIntensity) &&
                           (b.bloomIntensity <= 0.0f || (near(a.bloomRadius, b.bloomRadius) && near(a.bloomThreshold, b.bloomThreshold)));
        const bool glare = near(a.glareIntensity, b.glareIntensity) &&
                           (b.glareIntensity <= 0.0f || (a.glareBlades == b.glareBlades && near(a.glareAngleDeg, b.glareAngleDeg) &&
                                                         near(a.glareLength, b.glareLength)));
        if (bloom && glare && near(a.whiteBalanceK, b.whiteBalanceK) && near(a.tint, b.tint) &&
            near(a.saturation, b.saturation) && near(a.contrast, b.contrast) && near(a.vignette, b.vignette) &&
            near(a.chromaticAberration, b.chromaticAberration))
            return i;
    }
    return -1;
}

std::vector<ImageStyle> loadUserImageStyles(const std::string& file) {
    std::vector<ImageStyle> out;
    std::ifstream in(pathFromUtf8(file));
    if (!in) return out;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_array()) return out;
    for (const auto& e : j) {
        if (!e.is_object()) continue;
        try {
            ImageStyle s;
            s.name = e.value("name", std::string());
            if (s.name.empty()) continue;
            s.id = "user:" + s.name;
            s.hint = "Sizin stiliniz";
            s.tmo = static_cast<ToneMapOperator>(std::clamp(e.value("toneMap", static_cast<int>(s.tmo)), 0, kToneMapOperatorMax));
            s.imager = imagerFromJson(e.value("imager", nlohmann::json::object()));
            s.user = true;
            out.push_back(std::move(s));
        } catch (const nlohmann::json::exception&) {
            continue; // bozuk kayıt ötekileri götürmesin
        }
    }
    return out;
}

bool saveUserImageStyles(const std::string& file, const std::vector<ImageStyle>& styles) {
    nlohmann::json j = nlohmann::json::array();
    for (const ImageStyle& s : styles)
        if (s.user) j.push_back({{"name", s.name}, {"toneMap", static_cast<int>(s.tmo)}, {"imager", imagerToJson(s.imager)}});
    const std::filesystem::path target = pathFromUtf8(file);
    const std::filesystem::path tmp = std::filesystem::path(target).concat(".tmp");
    {
        std::ofstream out(tmp);
        if (!out) return false;
        out << j.dump(2);
        if (!out.flush()) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, target, ec);
    return !ec;
}

Image cropDownsample(const Image& hdr, int w, int h) {
    Image out(w, h);
    if (hdr.width() <= 0 || hdr.height() <= 0) return out;
    // Hedef en-boy oranındaki en büyük orta parça.
    const float aspect = static_cast<float>(w) / static_cast<float>(h);
    float cw = static_cast<float>(hdr.width()), ch = cw / aspect;
    if (ch > static_cast<float>(hdr.height())) {
        ch = static_cast<float>(hdr.height());
        cw = ch * aspect;
    }
    const float x0 = (static_cast<float>(hdr.width()) - cw) * 0.5f, y0 = (static_cast<float>(hdr.height()) - ch) * 0.5f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int sx0 = std::clamp(static_cast<int>(x0 + cw * static_cast<float>(x) / static_cast<float>(w)), 0, hdr.width() - 1);
            const int sy0 = std::clamp(static_cast<int>(y0 + ch * static_cast<float>(y) / static_cast<float>(h)), 0, hdr.height() - 1);
            const int sx1 = std::clamp(static_cast<int>(x0 + cw * static_cast<float>(x + 1) / static_cast<float>(w)), sx0 + 1, hdr.width());
            const int sy1 = std::clamp(static_cast<int>(y0 + ch * static_cast<float>(y + 1) / static_cast<float>(h)), sy0 + 1, hdr.height());
            Color3f sum(0.0f);
            for (int sy = sy0; sy < sy1; ++sy)
                for (int sx = sx0; sx < sx1; ++sx) sum += hdr.getPixel(sx, sy);
            out.setPixel(x, y, sum / static_cast<float>((sx1 - sx0) * (sy1 - sy0)));
        }
    return out;
}

std::vector<uint8_t> styledThumbnail(const Image& hdr, ToneMapOperator tmo, const ImagerSettings& imager, float exposureEV) {
    Image im = hdr;
    if (!imager.isIdentity()) applyImager(im, imager, exposureEV);
    std::vector<uint8_t> px(static_cast<size_t>(im.width()) * static_cast<size_t>(im.height()) * 4, 255);
    for (int y = 0; y < im.height(); ++y)
        for (int x = 0; x < im.width(); ++x) {
            const Color3f d = toneMap(im.getPixel(x, y), tmo, exposureEV);
            uint8_t* p = &px[(static_cast<size_t>(y) * static_cast<size_t>(im.width()) + static_cast<size_t>(x)) * 4];
            p[0] = quantizeUnorm8(d.r);
            p[1] = quantizeUnorm8(d.g);
            p[2] = quantizeUnorm8(d.b);
        }
    return px;
}

} // namespace photon

// image_styles.h — Tek tıkla uygulanan görüntü stilleri (KeyShot'ın "Image Styles"ı, Lumion'un stilleri):
// ton eğrisi + görüntüleyici ayarları. Pozlamaya dokunmaz: o sahnenin ışığına bağlıdır, stil değil.
#pragma once

#include "core/image/image.h"
#include "core/image/imager.h"
#include "core/image/tone_mapping.h"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

struct ImageStyle {
    std::string id;
    std::string name;
    std::string hint;
    ToneMapOperator tmo = ToneMapOperator::PBRNeutral;
    ImagerSettings imager;
    bool user = false;      ///< kullanıcının kaydettiği (silinebilir)
};

/// Uygulamayla gelen stiller; ilki etkisiz "Nötr".
const std::vector<ImageStyle>& builtinImageStyles();

/// Bu ayarlar hangi stil? -1 = hiçbiri ("Özel").
int findImageStyle(const std::vector<ImageStyle>& styles, ToneMapOperator tmo, const ImagerSettings& imager);

/// Kullanıcı stilleri (styles.json). Bozuk dosya boş liste verir.
std::vector<ImageStyle> loadUserImageStyles(const std::string& file);
bool saveUserImageStyles(const std::string& file, const std::vector<ImageStyle>& styles);

/// HDR'nin @p w × @p h'ye alan ortalamasıyla küçültülmüş, ortadan kırpılmış kopyası (küçük resimler).
Image cropDownsample(const Image& hdr, int w, int h);
/// Stilin (görüntüleyici + ton eğrisi) uygulandığı RGBA8 küçük resim.
std::vector<uint8_t> styledThumbnail(const Image& hdr, ToneMapOperator tmo, const ImagerSettings& imager, float exposureEV);

} // namespace photon

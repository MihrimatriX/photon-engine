// texture_set.h — Doku setini dosya adlarından tanıma: Substance, Poly Haven, ambientCG, Megascans, Unreal ve
// Unity adlandırmaları, paketli dokular (ORM, ARM, MaskMap), Metal/Pürüzlülük ve Specular/Glossiness.
#pragma once

#include "scene/material_library.h"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

/// Bir doku dosyasının malzemedeki görevi.
enum class TextureRole {
    Unknown,
    BaseColor,
    Normal,
    Roughness,
    Glossiness,
    Metalness,
    SpecularColor,     ///< S/G iş akışının yansıma rengi
    AO,
    Bump,
    Displacement,
    Opacity,
    Emission,
    Coat,
    CoatRoughness,
    Transmission,
    Subsurface,
    SheenColor,
    Anisotropy,
    ORM,               ///< R AO, G pürüzlülük, B metalik (glTF, Unreal; ARM ile aynı)
    RMA,               ///< R pürüzlülük, G metalik, B AO
    MRA,               ///< R metalik, G pürüzlülük, B AO
    MetallicSmoothness,///< Unity: RGB metalik, A parlaklık
    MaskMap,           ///< Unity HDRP: R metalik, G AO, A parlaklık
    SpecularSmoothness,///< RGB yansıma rengi, A parlaklık
    Count
};

const char* textureRoleName(TextureRole r); ///< arayüz adı

struct TextureSetFile {
    std::string path;
    TextureRole role = TextureRole::Unknown;
};

struct TextureSet {
    std::string name; ///< dosyaların ortak adı ("leather_red_03")
    std::vector<TextureSetFile> files;
    bool normalDirectX = false;
    bool normalFromName = false; ///< yön dosya adında yazıyordu (yoksa detectDirectXNormal ile bakılır)

    TextureSetFile* find(TextureRole r);
    const TextureSetFile* find(TextureRole r) const { return const_cast<TextureSet*>(this)->find(r); }
    bool specGloss() const; ///< yansıma rengi var, metalik yok
};

/// Dosyaları ortak adlarına göre setlere ayırır ve her birinin görevini adından bulur. Aynı görevde birden çok
/// dosya varsa çözünürlüğü yüksek olan kalır; OpenGL ve DirectX normali birlikteyse OpenGL alınır. UDIM karoları
/// tek dosya sayılır (yolu "<UDIM>" desenidir).
std::vector<TextureSet> recognizeTextureSets(const std::vector<std::string>& paths);

/// Tek bir malzemeye bırakılan haritalar: görevleri adlarından. @p unplaced: adı bir şey söylemeyen ya da görevi
/// dolu olan dosyalar (kullanıcıya sorulur). @p materials: kendi başına bir malzeme eden set sayısı; 1'den
/// büyükse dosyalar tek malzemenin değildir.
struct MapAssignment {
    TextureSet set;
    std::vector<std::string> unplaced;
    int materials = 0;
};
MapAssignment assignMaps(const std::vector<std::string>& paths);

/// Haritanın göstermek ve tanımak için 8-bit pikselleri (EXR ve HDR dahil; UDIM setinde ilk karo).
bool loadMapPixels(const std::string& path, std::vector<uint8_t>& rgba, int& w, int& h);
/// Adı bir şey söylemeyen haritanın görevi, görüntüsünden: birim vektörler Normal, renkli görüntü BaseColor. Gri
/// harita pürüzlülük, AO ya da yükseklik olabilir: Unknown.
TextureRole guessTextureRole(const uint8_t* rgba, int w, int h);

/// Klasördeki resim dosyaları (alt klasörlere inmez), ada göre sıralı.
std::vector<std::string> imagesInFolder(const std::string& folder);

/// Dosya adından tek dosyanın görevi. @p stem ortak adı, @p directX / @p openGL ad içinde yazan normal yönünü alır.
TextureRole textureRoleFromName(const std::string& path, std::string* stem = nullptr, bool* directX = nullptr, bool* openGL = nullptr);

/// Normal haritasının yeşil kanalı aşağı mı bakıyor? Gerçek bir yüzeyin eğim alanı dönmesizdir
/// (∂p/∂y = ∂q/∂x); iki türevin işareti uyuşmuyorsa yeşil ters çevrilmiştir. Düz ya da kararsız haritada false.
bool detectDirectXNormal(const Image& normal, float* confidence = nullptr);

/// Setten malzeme: iş akışı, kanallar, aralıklar ve normal yönü kurulmuş.
MaterialPreset presetFromTextureSet(const TextureSet& set);

} // namespace photon

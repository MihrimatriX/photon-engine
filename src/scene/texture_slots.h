// texture_slots.h — Malzemenin doku yuvaları tek listede: arayüz, sürükle-bırak ve eşzamansız yükleme hepsi
// buradan geçer. Harita atanınca kanal, normal yönü ve parlaklık terslemesi dosya adından (yön, ad söylemiyorsa
// görüntünün kendisinden) kurulur; kapalı duran katman açılır, yani atanan doku hemen görünür.
#pragma once

#include "materials/disney.h"
#include "scene/material_library.h"
#include "scene/texture_set.h"

#include <string>
#include <vector>

namespace photon {

enum class TextureSlot {
    Albedo,
    Metalness,
    Roughness,
    Specular,
    SpecularColor, ///< Specular/Glossiness iş akışı
    Transmission,
    Opacity,
    Normal,
    Bump,
    Ao,
    Displacement,
    Coat,
    CoatRoughness,
    Anisotropy,
    SheenColor,
    Subsurface,
    Emission,
    DirtMask, ///< kir maskesi (pbr_maps.h SurfaceDirt)
    Count
};

const char* textureSlotName(TextureSlot slot); ///< arayüz adı
/// Yuva tek değer mi okuyor (kanal seçilebilir)? Renk ve normal yuvalarında false.
bool textureSlotIsScalar(TextureSlot slot);

std::string textureSlotPath(const DisneyMaterial& d, TextureSlot slot);
/// Yuvadaki yüklü görüntü; yoksa nullptr.
std::shared_ptr<const Image> textureSlotImage(const DisneyMaterial& d, TextureSlot slot);
/// Yuvada harita var mı: dosyası bilinen ya da modele gömülü gelen.
bool textureSlotUsed(const DisneyMaterial& d, TextureSlot slot);
/// Haritayı yuvaya koyar; boş yol kaldırır. Dosya okunamazsa false (yuva yine de yolu taşır).
bool setTextureSlot(DisneyMaterial& d, TextureSlot slot, const std::string& path);

/// Yalnız dosyayı ve kanalı değiştirir: güç, aralık ve katman ayarlarına dokunmaz (düğüm grafiğinin sonucu).
void setTextureSlotFile(DisneyMaterial& d, TextureSlot slot, const std::string& path, MapChannel channel = MapChannel::Auto);
/// Dosyasız görüntü: yuvanın yolu boşalır. Kabartmada görüntü normal haritasıdır (heightToNormal).
void setTextureSlotImage(DisneyMaterial& d, TextureSlot slot, std::shared_ptr<Image> image);

MapChannel textureSlotChannel(const DisneyMaterial& d, TextureSlot slot);
void setTextureSlotChannel(DisneyMaterial& d, TextureSlot slot, MapChannel channel);
/// Pürüzlülük ve metaliklikte aralığın yönü (min > max), öteki tek değerli yuvalarda "tersi" bayrağı.
bool textureSlotInverted(const DisneyMaterial& d, TextureSlot slot);
void setTextureSlotInverted(DisneyMaterial& d, TextureSlot slot, bool invert);

/// Specular/Parlaklık ↔ Metal/Pürüzlülük geçişi: dokusuz renkler yüzey aynı görünecek biçimde çevrilir.
void setSpecGlossWorkflow(DisneyMaterial& d, bool specGloss);

/// @p path ile aynı klasörde, aynı setten olup malzemede henüz kullanılmayan dokular.
std::vector<std::string> unusedSiblingTextures(const DisneyMaterial& d, const std::string& path);

/// Tanınan setin haritalarını var olan malzemeye ekler: setteki yuvalar değişir, ötekiler ve kullanıcının
/// renk, güç, doku yerleşimi ayarları kalır.
MaterialPreset mergeTextureSet(MaterialPreset current, const TextureSet& set);

/// Bu görevdeki doku yuvaya uygun mu (doku seçicide öne alınır).
bool textureSlotSuits(TextureSlot slot, TextureRole role);
/// Bu görevdeki haritanın gideceği yuva; tanınmayan görev için TextureSlot::Count.
TextureSlot slotForRole(TextureRole role);

} // namespace photon

// label.h — Etiketler (logo, çıkartma, ürün etiketi): bir malzemenin üstüne düzlemsel izdüşümle
// konan görüntü katmanları (KeyShot "Labels", V-Ray "Decal").
//
// Etiket malzemeye aittir ve parçanın NESNE uzayında tanımlıdır: merkez, yüzey normali (izdüşüm
// doğrultusu), yukarı yönü ve genişliği. Böylece parça taşınınca etiket onunla gider; aynı malzemeyi
// paylaşan parçaların her biri etiketi kendi uzayında alır. Render derlemesi (scene_graph) etiketli
// malzemeyi parçanın dünya dönüşümüyle LabeledMaterial'a (labeled_material.h) sarar.
//
// Görüntünün alfası kapsamadır: saydam yerde alttaki malzeme görünür. Etiket yüzeyi kendi malzemesidir
// (kâğıt, metal folyo: pürüzlülük / metaliklik / speküler); alttaki cam ya da boya etikete karışmaz.
#pragma once

#include "core/image/image.h"
#include "core/math/vec.h"

#include <memory>
#include <string>

namespace photon {

/// Etiket görüntüsünün yüklü hali. Renk doğrusal ve mipmap'lidir; tam saydam piksellerin rengi en
/// yakın opak komşulardan doldurulur (kenar dolgusu), yoksa çift doğrusal okuma kenarda koyu saçak
/// bırakırdı. alpha boşsa dosyada saydamlık yoktur (her yer opak).
struct LabelImage {
    std::shared_ptr<Image> color;
    std::shared_ptr<Image> alpha;
    int width = 0;
    int height = 0;
};

/// PNG / JPEG / TGA / BMP / WebP dosyasını etiket görüntüsü olarak okur; okunamazsa nullptr.
std::shared_ptr<const LabelImage> loadLabelImage(const std::string& path);

struct Label {
    /// Etiket izdüşüm kipi (F4.25): düzlemsel, silindirik (şişe/kutu), küresel (top/kubbe).
    enum class Projection : uint8_t { Planar = 0, Cylindrical = 1, Spherical = 2 };

    std::string image;                        ///< dosya yolu
    std::shared_ptr<const LabelImage> pixels; ///< yüklü görüntü (kopyalar paylaşır, değişmez)

    // Yerleşim (parçanın nesne uzayında).
    Projection projection = Projection::Planar;
    Vec3f center{0.0f, 0.0f, 0.0f};
    Vec3f normal{0.0f, 0.0f, 1.0f}; ///< etiketin baktığı yön (yüzeyin dış normali)
    Vec3f up{0.0f, 1.0f, 0.0f};     ///< görüntünün üstü bu yöne bakar (normale dik olması gerekmez)
    float width = 0.1f;             ///< nesne birimi; yükseklik görüntünün en-boy oranından
    float rotation = 0.0f;          ///< derece, normal çevresinde
    float depth = 0.0f;             ///< izdüşüm derinliği / silindir-küre yarıçapı; 0 = otomatik
    bool flip = false;              ///< yatay aynalama
    bool twoSided = false;          ///< arkaya bakan yüzlere de (ters sarımlı modeller, ince levhalar)

    // Etiket yüzeyi.
    float opacity = 1.0f;
    float roughness = 0.35f;
    float metallic = 0.0f;
    float specular = 0.5f;

    /// Görüntüyü yükler (image ve pixels). Okunamazsa false; image yine yazılır (kayıp dosya
    /// projede kalır, render'da etiket görünmez).
    bool loadImage(const std::string& path);
    /// yükseklik / genişlik (görüntü yoksa 1).
    float aspect() const;
    float height() const { return width * aspect(); }
    /// Otomatik derinlik: genişlik ve yüksekliğin büyüğünün yarısı. Kavisli yüzeyde (şişe) etiketin
    /// sarılmasına yeter, parçanın arka duvarına geçmez.
    float effectiveDepth() const;
    /// Nesne uzayında birim eksenler: right (görüntünün +u'su), upAxis (+v), n. Döndürme dahil.
    void frame(Vec3f& right, Vec3f& upAxis, Vec3f& n) const;
};

} // namespace photon

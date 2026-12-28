// light_mix.h — Canlı ışık karışımı: ışıkların şiddeti ve rengi render sırasında, birikimi
// sıfırlamadan ayarlanır (Corona ve V-Ray'in "LightMix"i). Her ışık (ya da aynı EXR grubundaki
// ışıklar) bir kanaldır; viewport her kanalı ayrı biriktirir ve ekrandaki görüntü
// Σ kazanç · kanal olur. Kazançlar belgede durur (LightDesc::mixGain / mixTint,
// EnvironmentDesc::mixGain): karışım kapalıyken, son render'da ve CLI'da ışığa çarpan olarak
// girer, yani her yol aynı görüntüyü verir.
#pragma once

#include "scene/document.h"

#include <string>
#include <vector>

namespace photon {

struct LightMixChannel {
    std::string name;            ///< ekranda görünen ad (ışığın ya da grubun adı)
    std::string group;           ///< render'daki ışık grubu adı (kanal i = grup i + 1)
    std::vector<int> lights;     ///< kanaldaki ışıklar (LightDesc sırası); ortam kanalında boş
    bool environment = false;
};

/// Kanal sayısı sınırı: 16 ışık grubundan biri ışığı bilinmeyen katkıya ayrılır.
constexpr int kMaxLightMixChannels = 15;

/// Belgedeki kanallar: önce ortam (yoğunluğu > 0 ise), sonra ışıklar belge sırasında. Kapalı ve şiddeti 0
/// ışıklar atlanır. Aynı lightGroup adlı ışıklar tek kanaldır. Sınırı aşan ışıklar son kanalda toplanır.
std::vector<LightMixChannel> lightMixChannels(const std::vector<LightDesc>& lights, const EnvironmentDesc& env);

float lightMixGain(const LightMixChannel& ch, const std::vector<LightDesc>& lights, const EnvironmentDesc& env);
Color3f lightMixTint(const LightMixChannel& ch, const std::vector<LightDesc>& lights);
void setLightMixGain(const LightMixChannel& ch, float gain, std::vector<LightDesc>& lights, EnvironmentDesc& env);
void setLightMixTint(const LightMixChannel& ch, const Color3f& tint, std::vector<LightDesc>& lights);

/// Karışım açıkken derlenen belge: kazançlar 1, her ışık kanalının grubunda. groups buildRenderScene'e
/// verilir (0. eleman: ışığı bilinmeyen katkı).
struct LightMixScene {
    std::vector<LightDesc> lights;
    EnvironmentDesc environment;
    std::vector<std::string> groups;
};
LightMixScene lightMixScene(const std::vector<LightDesc>& lights, const EnvironmentDesc& env);

/// Render oturumuna verilen kazançlar (LightMixScene::groups ile aynı sıra). @p solo >= 0: yalnız o kanal;
/// ışığı bilinmeyen katkı da gizlenir.
std::vector<Color3f> lightMixGains(const std::vector<LightMixChannel>& channels, const std::vector<LightDesc>& lights,
                                   const EnvironmentDesc& env, int solo = -1);

/// Herhangi bir kazanç ya da renk 1'den farklı mı?
bool lightMixActive(const std::vector<LightDesc>& lights, const EnvironmentDesc& env);
void resetLightMix(std::vector<LightDesc>& lights, EnvironmentDesc& env);
/// Kazançları ışıkların kendi şiddetine ve rengine yazar, karışımı 1'e döndürür (görüntü değişmez).
/// Kazancı 0 olan ışık kapatılır: şiddeti korunur, sonra yeniden açılabilir.
void bakeLightMix(std::vector<LightDesc>& lights, EnvironmentDesc& env);

} // namespace photon

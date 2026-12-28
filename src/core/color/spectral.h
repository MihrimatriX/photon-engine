// spectral.h — Tam spektral render (4 kanallı hero dalga boyu örneklemesi) ve dalga boyu ↔ RGB köprüsü.
//
// İki kip desteklenir:
//  1) Tek dalga boylu dispersiyon (RGB yol izleyicide elmas/prizma): wavelengthToRGB, sampleWavelength, cauchyIor.
//  2) 4 kanallı hero dalga boyu spektral taşıma (Wilkie et al. 2014 / PBRT-v4):
//     - SampledWavelengths & SampledSpectrum (4 eşzamanlı dalga boyu, tabakalı döndürmeli örnekleme)
//     - Jakob & Hanika 2019 sigmoid-polinom RGB → Spektrum yükseltmesi (enerji korunumlu albedo ve
//       sınırsız ışık kaynağı yükseltmesi; gri eksende tam sabit spektrum → kusursuz beyaz fırın)
//     - Planck kara cisim spektrumu ve ölçülmüş iletken (Au, Ag, Cu, Al, Cr) spektral (n, k) eğrileri
//
// Renk eşleme fonksiyonları: CIE 1931 2°, Wyman–Sloan–Shirley 2013 çok-loblu analitik
// yaklaşımı. XYZ → doğrusal sRGB (D65); negatif kısımlar 0'a kırpılır (ağırlık asla negatif olmaz).
#pragma once

#include "core/color/spectrum.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace photon {

inline constexpr float kLambdaMin = 380.0f; ///< nm
inline constexpr float kLambdaMax = 730.0f; ///< nm

/// λ'nın normalize RGB ağırlığı: (1/aralık)·∫ w(λ) dλ = (1, 1, 1).
Color3f wavelengthToRGB(float lambdaNm);

/// u ∈ [0,1) ile bir dalga boyu seç (önem örnekleme: r+g+b'ye orantılı).
/// @param weight Çıkış: w(λ) / (aralık · pdf(λ)); yol ağırlığı bununla çarpılır.
///               Bileşenlerinin toplamı ~3'tür (renk değişir, toplam enerji sabit).
float sampleWavelength(float u, Color3f& weight);

/// sampleWavelength'in tablosu GPU için: önce 351 birikimli olasılık (380–730 nm, 1 nm aralık), sonra
/// aynı 351 düğümde wavelengthToRGB (r, g, b).
std::vector<float> wavelengthSamplingTable();

/// Abbe sayısından Cauchy dağılımı: n(λ) = A + B/λ² (λ mikrometre).
/// nd: sodyum d çizgisindeki (587.6 nm) indis. V = (nd − 1)/(nF − nC); küçük V = güçlü
/// dispersiyon (flint cam ~30, crown cam ~60, elmas 55 ama yüksek nd ile çok "ateşli").
/// abbe ≤ 0 → dispersiyon yok, nd döner.
float cauchyIor(float nd, float abbe, float lambdaNm);

// ── 4 Kanallı Hero Dalga Boyu Spektral Render ───────────────────────────────

/// Bir yol boyunca taşınan 4 eşzamanlı dalga boyu (λ_0 = hero, λ_1..3 = ikincil).
struct SampledWavelengths {
    static constexpr int kN = 4;

    float lambda[kN] = {615.0f, 540.0f, 465.0f, 410.0f};
    float pdf[kN] = {1.0f / (kLambdaMax - kLambdaMin), 1.0f / (kLambdaMax - kLambdaMin),
                     1.0f / (kLambdaMax - kLambdaMin), 1.0f / (kLambdaMax - kLambdaMin)};
    bool secondaryTerminated = false;

    float hero() const { return lambda[0]; }
    void terminateSecondary() { secondaryTerminated = true; }
};

/// 4 örneklenmiş dalga boyundaki spektral değer vektörü.
struct SampledSpectrum {
    static constexpr int kN = SampledWavelengths::kN;

    float v[kN] = {0.0f, 0.0f, 0.0f, 0.0f};

    constexpr SampledSpectrum() = default;
    constexpr explicit SampledSpectrum(float c) : v{c, c, c, c} {}
    constexpr SampledSpectrum(float a, float b, float c, float d) : v{a, b, c, d} {}

    float& operator[](int i) { return v[i]; }
    float operator[](int i) const { return v[i]; }

    SampledSpectrum operator+(const SampledSpectrum& o) const {
        return {v[0] + o.v[0], v[1] + o.v[1], v[2] + o.v[2], v[3] + o.v[3]};
    }
    SampledSpectrum operator-(const SampledSpectrum& o) const {
        return {v[0] - o.v[0], v[1] - o.v[1], v[2] - o.v[2], v[3] - o.v[3]};
    }
    SampledSpectrum operator*(const SampledSpectrum& o) const {
        return {v[0] * o.v[0], v[1] * o.v[1], v[2] * o.v[2], v[3] * o.v[3]};
    }
    SampledSpectrum operator*(float s) const { return {v[0] * s, v[1] * s, v[2] * s, v[3] * s}; }
    SampledSpectrum operator/(float s) const {
        const float inv = 1.0f / s;
        return {v[0] * inv, v[1] * inv, v[2] * inv, v[3] * inv};
    }
    SampledSpectrum& operator+=(const SampledSpectrum& o) {
        for (int i = 0; i < kN; ++i) v[i] += o.v[i];
        return *this;
    }
    SampledSpectrum& operator*=(const SampledSpectrum& o) {
        for (int i = 0; i < kN; ++i) v[i] *= o.v[i];
        return *this;
    }
    SampledSpectrum& operator*=(float s) {
        for (int i = 0; i < kN; ++i) v[i] *= s;
        return *this;
    }

    bool isBlack() const { return v[0] <= 0.0f && v[1] <= 0.0f && v[2] <= 0.0f && v[3] <= 0.0f; }
    bool isFinite() const {
        return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]) && std::isfinite(v[3]);
    }
    float maxComponent() const { return std::max({v[0], v[1], v[2], v[3]}); }
    float average() const { return 0.25f * (v[0] + v[1] + v[2] + v[3]); }
    SampledSpectrum clamp(float lo, float hi) const {
        return {std::clamp(v[0], lo, hi), std::clamp(v[1], lo, hi),
                std::clamp(v[2], lo, hi), std::clamp(v[3], lo, hi)};
    }
    SampledSpectrum expNeg(float dist) const {
        return {std::exp(-v[0] * dist), std::exp(-v[1] * dist),
                std::exp(-v[2] * dist), std::exp(-v[3] * dist)};
    }
};

inline SampledSpectrum operator*(float s, const SampledSpectrum& a) { return a * s; }

/// Tabakalı döndürmeli 4 hero dalga boyu örneklemesi (CIE önem dağılımı üzerinden).
/// Her kanalın marjinal yoğunluğu swl.pdf[k]'dir; düz (1,1,1,1) spektrum tam (1,1,1) RGB verir.
SampledWavelengths sampleHeroWavelengths(float u);

/// Jakob & Hanika 2019 sigmoid-polinom yansıtma (albedo) yükseltmesi: rgb ∈ [0,1]³ → S(λ) ∈ [0,1].
/// Gri eksen (r = g = b) tam sabit spektrum döner (beyaz fırın = 1.0000).
SampledSpectrum rgbToAlbedoSpectrum(const Color3f& rgb, const SampledWavelengths& swl);

/// Sınırsız ışık kaynağı / emisyon / BSDF değeri için RGB → Spektrum yükseltmesi (HDR destekli).
/// Gri eksen tam sabit spektrum döner; saf doygun renklerde de < %0.5 gidiş-dönüş doğruluğu sağlar.
SampledSpectrum rgbToIlluminantSpectrum(const Color3f& rgb, const SampledWavelengths& swl);

/// 4 kanallı spektral ışınımı doğrusal sRGB (D65) rengine dönüştürür (yansız Monte Carlo tahmini).
Color3f spectrumToRGB(const SampledSpectrum& L, const SampledWavelengths& swl);

/// Planck kara cisim spektrumu (Wien tepe noktasında 1.0'a normalize edilmiş göreli spektrum).
SampledSpectrum blackbodySpectrum(float kelvin, const SampledWavelengths& swl);

/// Ölçülmüş spektral iletken ön-ayarları (Johnson & Christy / Rakic).
enum class ConductorPreset { Gold, Silver, Copper, Aluminum, Chromium };

/// Verilen dalga boyunda (nm) iletkenin karmaşık kırılma indisi (n, k).
std::pair<float, float> measuredConductorIor(ConductorPreset preset, float lambdaNm);

/// Tek dalga boyunda kutuplanmamış iletken Fresnel yansıtması.
float conductorFresnelSpectral(float cosTheta, float n, float k);

} // namespace photon

// spectral.cpp — CIE renk eşleme fonksiyonları, 4 kanallı hero dalga boyu örneklemesi,
// Jakob & Hanika 2019 sigmoid-polinom RGB → Spektrum yükseltmesi, Planck kara cisim ve
// ölçülmüş metal (n, k) eğrileri.
#include "core/color/spectral.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace photon {

namespace {

// Wyman, Sloan, Shirley 2013, "Simple Analytic Approximations to the CIE XYZ Color
// Matching Functions", JCGT 2(2). Parçalı Gauss: tepenin solunda σ1, sağında σ2.
float g(float x, float mu, float s1, float s2) {
    const float t = (x - mu) / (x < mu ? s1 : s2);
    return std::exp(-0.5f * t * t);
}

Color3f rawRGB(float l) {
    const float X = 1.056f * g(l, 599.8f, 37.9f, 31.0f) + 0.362f * g(l, 442.0f, 16.0f, 26.7f)
                  - 0.065f * g(l, 501.1f, 20.4f, 26.2f);
    const float Y = 0.821f * g(l, 568.8f, 46.9f, 40.5f) + 0.286f * g(l, 530.9f, 16.3f, 31.1f);
    const float Z = 1.217f * g(l, 437.0f, 11.8f, 36.0f) + 0.681f * g(l, 459.0f, 26.0f, 13.8f);
    // XYZ → doğrusal sRGB (D65), gamut dışı negatifler kırpılır.
    const float r = 3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z;
    const float gg = -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z;
    const float b = 0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z;
    return Color3f(std::max(0.0f, r), std::max(0.0f, gg), std::max(0.0f, b));
}

constexpr int kBins = 350; // 1 nm'lik kutular

struct Tables {
    Color3f norm{1.0f};                  // kanal başına normalize çarpanı
    std::array<float, kBins + 1> cdf{};  // r+g+b'ye orantılı, son = 1
    std::array<float, kBins> pdf{};      // kutu başına olasılık yoğunluğu (1/nm)

    Tables() {
        // 1) Kanal ortalamaları (ince adımlı orta nokta kuralı).
        Color3f sum(0.0f);
        constexpr int kSteps = 3500;
        const float dl = (kLambdaMax - kLambdaMin) / static_cast<float>(kSteps);
        for (int i = 0; i < kSteps; ++i) sum += rawRGB(kLambdaMin + (static_cast<float>(i) + 0.5f) * dl);
        const Color3f mean = sum / static_cast<float>(kSteps);
        norm = Color3f(1.0f / mean.r, 1.0f / mean.g, 1.0f / mean.b);
        // 2) Önem örneklemesi tablosu: s(λ) = r + g + b (normalize edilmiş).
        const float bw = (kLambdaMax - kLambdaMin) / static_cast<float>(kBins);
        float acc = 0.0f;
        cdf[0] = 0.0f;
        std::array<float, kBins> s{};
        for (int i = 0; i < kBins; ++i) {
            const Color3f c = rawRGB(kLambdaMin + (static_cast<float>(i) + 0.5f) * bw) * norm;
            // Küçük taban: kenarlardaki λ'lar da seçilebilsin (sıfır pdf'li ama sıfır olmayan
            // ağırlıklı bölge kalmasın).
            s[static_cast<size_t>(i)] = c.r + c.g + c.b + 0.02f;
            acc += s[static_cast<size_t>(i)];
            cdf[static_cast<size_t>(i) + 1] = acc;
        }
        for (int i = 0; i <= kBins; ++i) cdf[static_cast<size_t>(i)] /= acc;
        for (int i = 0; i < kBins; ++i) pdf[static_cast<size_t>(i)] = s[static_cast<size_t>(i)] / (acc * bw);
    }
};

const Tables& tables() {
    static const Tables t;
    return t;
}

// ── Jakob & Hanika 2019 Sigmoid-Polinom RGB → Spektrum Yükseltme Tablosu ──
// S(x) = 0.5 + 0.5 · p(x) / sqrt(1 + p(x)²),  p(x) = c0·x² + c1·x + c2,  x = (λ - λmin)/(λmax - λmin).
// İlk çağrıda tek seferlik (~1 ms) 13³ küp üzerinde motorun kendi CIE eğrilerine sönümlü
// Gauss-Newton ile oturtulur: gidiş-dönüş (RGB → Spektrum → RGB) kesin uyumludur.

inline float evalSigmoidPoly(float c0, float c1, float c2, float x) {
    const float t = x - 0.5f;
    const float p = (c0 * t + c1) * t + c2;
    return 0.5f + 0.5f * p / std::sqrt(1.0f + p * p);
}

struct Poly3 {
    float c0 = 0.0f, c1 = 0.0f, c2 = 0.0f;
};

struct UpsampleLut {
    static constexpr int kN = 15;
    static constexpr int kQuad = 45;

    std::array<float, kN> axis{};
    std::array<Poly3, kN * kN * kN> grid{};

    UpsampleLut() {
        const Tables& tbl = tables();
        // Kümelenmiş düğüm ekseni (0 ve 1 yakınında daha sık)
        for (int i = 0; i < kN; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kN - 1);
            const float smooth = 0.5f - 0.5f * std::cos(3.14159265f * u);
            axis[static_cast<size_t>(i)] = 0.002f + 0.996f * smooth;
        }

        // Quadrature ağırlıkları: (1/kQuad) * w_RGB(λ_j)
        std::array<float, kQuad> qt{};
        std::array<Color3f, kQuad> qw{};
        const float invQ = 1.0f / static_cast<float>(kQuad);
        for (int j = 0; j < kQuad; ++j) {
            const float x = (static_cast<float>(j) + 0.5f) * invQ;
            qt[static_cast<size_t>(j)] = x - 0.5f;
            const float lam = kLambdaMin + x * (kLambdaMax - kLambdaMin);
            qw[static_cast<size_t>(j)] = rawRGB(lam) * tbl.norm * invQ;
        }

        auto evalResidual = [&](const double c[3], const Color3f& target, double res[3]) -> double {
            res[0] = -target.r;
            res[1] = -target.g;
            res[2] = -target.b;
            for (int j = 0; j < kQuad; ++j) {
                const double t = qt[static_cast<size_t>(j)];
                const double p = (c[0] * t + c[1]) * t + c[2];
                const double s = 0.5 + 0.5 * p / std::sqrt(1.0 + p * p);
                const Color3f& w = qw[static_cast<size_t>(j)];
                res[0] += s * w.r;
                res[1] += s * w.g;
                res[2] += s * w.b;
            }
            return res[0] * res[0] + res[1] * res[1] + res[2] * res[2];
        };

        auto solveCell = [&](const Color3f& target) -> Poly3 {
            // Başlangıç: ortalama yansıtmaya karşılık gelen sabit polinom
            const float avg = std::clamp((target.r + target.g + target.b) / 3.0f, 0.005f, 0.995f);
            const float y0 = 2.0f * avg - 1.0f;
            double c[3] = {0.0, 0.0, static_cast<double>(y0) / std::sqrt(std::max(1e-6, 1.0 - y0 * y0))};

            double damp = 1e-4;
            double res[3] = {};
            double curObj = evalResidual(c, target, res);

            for (int iter = 0; iter < 32; ++iter) {
                if (curObj < 1e-11) break;
                double J[3][3] = {};
                for (int j = 0; j < kQuad; ++j) {
                    const double t = qt[static_cast<size_t>(j)];
                    const double p = (c[0] * t + c[1]) * t + c[2];
                    const double r2 = 1.0 + p * p;
                    const double invR = 1.0 / std::sqrt(r2);
                    const double dsDp = 0.5 * invR / r2;
                    const double basis[3] = {t * t * dsDp, t * dsDp, dsDp};
                    const Color3f& w = qw[static_cast<size_t>(j)];
                    for (int k = 0; k < 3; ++k) {
                        J[0][k] += w.r * basis[k];
                        J[1][k] += w.g * basis[k];
                        J[2][k] += w.b * basis[k];
                    }
                }

                // Levenberg–Marquardt normal denklemi: (J^T J + damp · diag) δ = -J^T res
                double A[3][3] = {};
                double b[3] = {};
                for (int r = 0; r < 3; ++r) {
                    for (int col = 0; col < 3; ++col) {
                        double sum = 0.0;
                        for (int m = 0; m < 3; ++m) sum += J[m][r] * J[m][col];
                        A[r][col] = sum;
                    }
                    A[r][r] += damp * std::max(1.0, A[r][r]);
                    double bs = 0.0;
                    for (int m = 0; m < 3; ++m) bs -= J[m][r] * res[m];
                    b[r] = bs;
                }
                bool ok = true;
                for (int col = 0; col < 3; ++col) {
                    int piv = col;
                    for (int r = col + 1; r < 3; ++r)
                        if (std::abs(A[r][col]) > std::abs(A[piv][col])) piv = r;
                    if (std::abs(A[piv][col]) < 1e-16) { ok = false; break; }
                    if (piv != col) {
                        for (int k = col; k < 3; ++k) std::swap(A[col][k], A[piv][k]);
                        std::swap(b[col], b[piv]);
                    }
                    const double invD = 1.0 / A[col][col];
                    for (int r = col + 1; r < 3; ++r) {
                        const double f = A[r][col] * invD;
                        for (int k = col + 1; k < 3; ++k) A[r][k] -= f * A[col][k];
                        b[r] -= f * b[col];
                    }
                }
                if (!ok) { damp *= 10.0; continue; }
                double dx[3] = {};
                for (int r = 2; r >= 0; --r) {
                    double s = b[r];
                    for (int k = r + 1; k < 3; ++k) s -= A[r][k] * dx[k];
                    dx[r] = s / A[r][r];
                }
                const double stepNorm = std::sqrt(dx[0] * dx[0] + dx[1] * dx[1] + dx[2] * dx[2]);
                const double scale = stepNorm > 25.0 ? (25.0 / stepNorm) : 1.0;
                double cand[3] = {
                    std::clamp(c[0] + dx[0] * scale, -250.0, 250.0),
                    std::clamp(c[1] + dx[1] * scale, -250.0, 250.0),
                    std::clamp(c[2] + dx[2] * scale, -250.0, 250.0),
                };
                double candRes[3] = {};
                const double candObj = evalResidual(cand, target, candRes);
                if (candObj < curObj) {
                    for (int k = 0; k < 3; ++k) { c[k] = cand[k]; res[k] = candRes[k]; }
                    curObj = candObj;
                    damp = std::max(1e-7, damp * 0.3);
                } else {
                    damp = std::min(1e4, damp * 5.0);
                }
            }
            return {static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2])};
        };

        for (int iz = 0; iz < kN; ++iz) {
            for (int iy = 0; iy < kN; ++iy) {
                for (int ix = 0; ix < kN; ++ix) {
                    const size_t idx = static_cast<size_t>((iz * kN + iy) * kN + ix);
                    grid[idx] = solveCell(Color3f(axis[static_cast<size_t>(ix)],
                                                  axis[static_cast<size_t>(iy)],
                                                  axis[static_cast<size_t>(iz)]));
                }
            }
        }
    }

    void findBracket(float val, int& idx, float& frac) const {
        if (val <= axis.front()) { idx = 0; frac = 0.0f; return; }
        if (val >= axis.back()) { idx = kN - 2; frac = 1.0f; return; }
        auto it = std::upper_bound(axis.begin(), axis.end(), val);
        idx = std::clamp(static_cast<int>(it - axis.begin()) - 1, 0, kN - 2);
        const float lo = axis[static_cast<size_t>(idx)];
        const float hi = axis[static_cast<size_t>(idx + 1)];
        frac = hi > lo ? std::clamp((val - lo) / (hi - lo), 0.0f, 1.0f) : 0.0f;
    }

    Poly3 lookup(const Color3f& rgb) const {
        int ix = 0, iy = 0, iz = 0;
        float fx = 0.0f, fy = 0.0f, fz = 0.0f;
        findBracket(rgb.r, ix, fx);
        findBracket(rgb.g, iy, fy);
        findBracket(rgb.b, iz, fz);

        auto at = [&](int x, int y, int z) -> const Poly3& {
            return grid[static_cast<size_t>((z * kN + y) * kN + x)];
        };
        auto lerpP = [](const Poly3& a, const Poly3& b, float t) -> Poly3 {
            return {a.c0 + (b.c0 - a.c0) * t, a.c1 + (b.c1 - a.c1) * t, a.c2 + (b.c2 - a.c2) * t};
        };
        const Poly3 c00 = lerpP(at(ix, iy, iz), at(ix + 1, iy, iz), fx);
        const Poly3 c10 = lerpP(at(ix, iy + 1, iz), at(ix + 1, iy + 1, iz), fx);
        const Poly3 c01 = lerpP(at(ix, iy, iz + 1), at(ix + 1, iy, iz + 1), fx);
        const Poly3 c11 = lerpP(at(ix, iy + 1, iz + 1), at(ix + 1, iy + 1, iz + 1), fx);
        const Poly3 c0 = lerpP(c00, c10, fy);
        const Poly3 c1 = lerpP(c01, c11, fy);
        return lerpP(c0, c1, fz);
    }
};

const UpsampleLut& upsampleLut() {
    static const UpsampleLut lut;
    return lut;
}

void sampleOneFromCdf(const Tables& t, float u, float& outLambda, float& outPdf) {
    u = std::clamp(u, 0.0f, 0.99999994f);
    const auto it = std::upper_bound(t.cdf.begin(), t.cdf.end(), u);
    int i = static_cast<int>(it - t.cdf.begin()) - 1;
    i = std::clamp(i, 0, kBins - 1);
    const float lo = t.cdf[static_cast<size_t>(i)], hi = t.cdf[static_cast<size_t>(i) + 1];
    const float f = hi > lo ? std::clamp((u - lo) / (hi - lo), 0.0f, 1.0f) : 0.5f;
    const float bw = (kLambdaMax - kLambdaMin) / static_cast<float>(kBins);
    outLambda = kLambdaMin + (static_cast<float>(i) + f) * bw;
    outPdf = t.pdf[static_cast<size_t>(i)];
}

} // namespace

Color3f wavelengthToRGB(float lambdaNm) {
    return rawRGB(lambdaNm) * tables().norm;
}

float sampleWavelength(float u, Color3f& weight) {
    const Tables& t = tables();
    float lambda = 550.0f, pdf = 1.0f;
    sampleOneFromCdf(t, u, lambda, pdf);
    // Monte Carlo: piksel_c = (1/aralık)∫ w_c L dλ ≈ w_c(λ) L(λ) / (aralık · p(λ)).
    weight = wavelengthToRGB(lambda) / ((kLambdaMax - kLambdaMin) * pdf);
    return lambda;
}

std::vector<float> wavelengthSamplingTable() {
    static_assert(kBins == static_cast<int>(kLambdaMax - kLambdaMin), "GPU tablosu 1 nm aralık varsayar (pt_media.glsl)");
    const Tables& t = tables();
    std::vector<float> out(t.cdf.begin(), t.cdf.end());
    out.reserve(t.cdf.size() * 4);
    for (int i = 0; i <= kBins; ++i) {
        const Color3f c = wavelengthToRGB(kLambdaMin + static_cast<float>(i));
        out.insert(out.end(), {c.r, c.g, c.b});
    }
    return out;
}

float cauchyIor(float nd, float abbe, float lambdaNm) {
    if (abbe <= 0.0f) return nd;
    // Fraunhofer çizgileri (μm): d = 587.56, F = 486.13, C = 656.27.
    constexpr float lD = 0.58756f, lF = 0.48613f, lC = 0.65627f;
    const float B = (nd - 1.0f) / (abbe * (1.0f / (lF * lF) - 1.0f / (lC * lC)));
    const float A = nd - B / (lD * lD);
    const float l = lambdaNm * 1e-3f;
    return A + B / (l * l);
}

SampledWavelengths sampleHeroWavelengths(float u) {
    const Tables& t = tables();
    SampledWavelengths swl;
    for (int i = 0; i < SampledWavelengths::kN; ++i) {
        float ui = u + static_cast<float>(i) * (1.0f / static_cast<float>(SampledWavelengths::kN));
        if (ui >= 1.0f) ui -= 1.0f;
        sampleOneFromCdf(t, ui, swl.lambda[i], swl.pdf[i]);
    }
    return swl;
}

SampledSpectrum rgbToAlbedoSpectrum(const Color3f& rgbIn, const SampledWavelengths& swl) {
    const Color3f rgb(std::clamp(rgbIn.r, 0.0f, 1.0f),
                      std::clamp(rgbIn.g, 0.0f, 1.0f),
                      std::clamp(rgbIn.b, 0.0f, 1.0f));
    const float hi = std::max({rgb.r, rgb.g, rgb.b});
    const float lo = std::min({rgb.r, rgb.g, rgb.b});
    if (hi <= 0.0f) return SampledSpectrum(0.0f);
    // Gri eksen (beyaz dahil): tam sabit spektrum → sıfır hata, enerji korunumlu beyaz fırın.
    if (hi - lo <= 1e-5f) return SampledSpectrum(0.5f * (hi + lo));

    const Poly3 p = upsampleLut().lookup(rgb);
    const float invRange = 1.0f / (kLambdaMax - kLambdaMin);
    SampledSpectrum out;
    for (int i = 0; i < SampledSpectrum::kN; ++i) {
        const float x = std::clamp((swl.lambda[i] - kLambdaMin) * invRange, 0.0f, 1.0f);
        out.v[i] = evalSigmoidPoly(p.c0, p.c1, p.c2, x);
    }
    return out;
}

SampledSpectrum rgbToIlluminantSpectrum(const Color3f& rgbIn, const SampledWavelengths& swl) {
    const Color3f rgb(std::max(0.0f, rgbIn.r), std::max(0.0f, rgbIn.g), std::max(0.0f, rgbIn.b));
    const float hi = std::max({rgb.r, rgb.g, rgb.b});
    const float lo = std::min({rgb.r, rgb.g, rgb.b});
    if (!(hi > 0.0f)) return SampledSpectrum(0.0f);
    if (hi - lo <= 1e-5f * hi) return SampledSpectrum(0.5f * (hi + lo));

    // PBRT-v4 RGBUnboundedSpectrum tekniği: 2·max ile [0, 0.5]³ iç bölgesine ölçekle
    // (doygun renklerde bile optimal-renk sınırına çarpmadan < %0.3 gidiş-dönüş).
    const float scale = 2.0f * hi;
    const Color3f scaled = rgb / scale;
    const Poly3 p = upsampleLut().lookup(scaled);
    const float invRange = 1.0f / (kLambdaMax - kLambdaMin);
    SampledSpectrum out;
    for (int i = 0; i < SampledSpectrum::kN; ++i) {
        const float x = std::clamp((swl.lambda[i] - kLambdaMin) * invRange, 0.0f, 1.0f);
        out.v[i] = scale * evalSigmoidPoly(p.c0, p.c1, p.c2, x);
    }
    return out;
}

Color3f spectrumToRGB(const SampledSpectrum& L, const SampledWavelengths& swl) {
    const float range = kLambdaMax - kLambdaMin;
    Color3f sum(0.0f);
    for (int i = 0; i < SampledWavelengths::kN; ++i) {
        if (swl.pdf[i] > 0.0f && std::isfinite(L.v[i]) && L.v[i] > 0.0f) {
            sum += wavelengthToRGB(swl.lambda[i]) * (L.v[i] / (range * swl.pdf[i]));
        }
    }
    return sum * (1.0f / static_cast<float>(SampledWavelengths::kN));
}

SampledSpectrum blackbodySpectrum(float kelvin, const SampledWavelengths& swl) {
    const double T = std::clamp(static_cast<double>(kelvin), 500.0, 40000.0);
    constexpr double h = 6.62607015e-34;
    constexpr double c = 2.99792458e8;
    constexpr double kb = 1.380649e-23;
    constexpr double c1 = 2.0 * h * c * c;
    constexpr double c2 = h * c / kb;
    // Wien tepe dalga boyu (m): b / T
    const double lamPeak = 2.897771955e-3 / T;
    auto planck = [&](double lamM) -> double {
        const double l5 = lamM * lamM * lamM * lamM * lamM;
        const double expo = c2 / (lamM * T);
        if (expo > 700.0) return 0.0;
        return c1 / (l5 * std::expm1(expo));
    };
    const double peakVal = std::max(planck(lamPeak), 1e-30);
    SampledSpectrum out;
    for (int i = 0; i < SampledSpectrum::kN; ++i) {
        const double lamM = static_cast<double>(swl.lambda[i]) * 1e-9;
        out.v[i] = static_cast<float>(planck(lamM) / peakVal);
    }
    return out;
}

std::pair<float, float> measuredConductorIor(ConductorPreset preset, float lambdaNm) {
    // 8 dalga boyu düğümü (nm): 380, 430, 480, 530, 580, 630, 680, 730 (Johnson & Christy / Rakic)
    static constexpr float kLam[8] = {380.0f, 430.0f, 480.0f, 530.0f, 580.0f, 630.0f, 680.0f, 730.0f};
    static constexpr float kNTab[5][8] = {
        {1.46f, 1.49f, 1.24f, 0.56f, 0.28f, 0.19f, 0.14f, 0.14f}, // Gold
        {0.05f, 0.04f, 0.05f, 0.05f, 0.05f, 0.05f, 0.04f, 0.04f}, // Silver
        {1.22f, 1.18f, 1.15f, 1.07f, 0.62f, 0.27f, 0.21f, 0.22f}, // Copper
        {0.44f, 0.56f, 0.72f, 0.89f, 1.12f, 1.38f, 1.66f, 2.02f}, // Aluminum
        {1.42f, 1.80f, 2.38f, 2.95f, 3.22f, 3.15f, 3.06f, 3.07f}, // Chromium
    };
    static constexpr float kKTab[5][8] = {
        {1.94f, 1.88f, 1.80f, 2.24f, 2.86f, 3.40f, 3.92f, 4.38f}, // Gold
        {1.86f, 2.40f, 2.96f, 3.44f, 3.91f, 4.35f, 4.78f, 5.18f}, // Silver
        {2.03f, 2.31f, 2.52f, 2.60f, 2.85f, 3.42f, 3.96f, 4.44f}, // Copper
        {4.58f, 5.20f, 5.82f, 6.42f, 7.00f, 7.56f, 8.08f, 8.54f}, // Aluminum
        {2.70f, 3.06f, 3.30f, 3.34f, 3.30f, 3.30f, 3.36f, 3.42f}, // Chromium
    };
    const int p = std::clamp(static_cast<int>(preset), 0, 4);
    const float lam = std::clamp(lambdaNm, kLam[0], kLam[7]);
    int idx = 0;
    while (idx < 6 && lam > kLam[idx + 1]) ++idx;
    const float t = (lam - kLam[idx]) / (kLam[idx + 1] - kLam[idx]);
    const float n = kNTab[p][idx] + (kNTab[p][idx + 1] - kNTab[p][idx]) * t;
    const float k = kKTab[p][idx] + (kKTab[p][idx + 1] - kKTab[p][idx]) * t;
    return {n, k};
}

float conductorFresnelSpectral(float cosTheta, float n, float k) {
    cosTheta = std::clamp(cosTheta, 0.0f, 1.0f);
    const float cos2 = cosTheta * cosTheta;
    const float sin2 = 1.0f - cos2;
    const float n2 = n * n;
    const float k2 = k * k;
    const float t0 = n2 - k2 - sin2;
    const float a2PlusB2 = std::sqrt(std::max(0.0f, t0 * t0 + 4.0f * n2 * k2));
    const float a = std::sqrt(std::max(0.0f, 0.5f * (a2PlusB2 + t0)));
    const float t1 = a2PlusB2 + cos2;
    const float t2 = 2.0f * a * cosTheta;
    const float rs = (t1 - t2) / std::max(t1 + t2, 1e-8f);
    const float t3 = cos2 * a2PlusB2 + sin2 * sin2;
    const float t4 = t2 * sin2;
    const float rp = rs * (t3 - t4) / std::max(t3 + t4, 1e-8f);
    return std::clamp(0.5f * (rs + rp), 0.0f, 1.0f);
}

} // namespace photon

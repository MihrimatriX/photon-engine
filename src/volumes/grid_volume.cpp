// grid_volume.cpp — Majorant ızgarası, DDA yürüyüşü, delta/oran izleme, emisyon ve kara cisim.
#include "volumes/grid_volume.h"
#include "core/math/constants.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace photon {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isTemperatureName(const std::string& n) {
    const std::string l = lower(n);
    return l == "temperature" || l == "temp" || l == "heat";
}
bool isEmissionName(const std::string& n) {
    const std::string l = lower(n);
    return l == "flame" || l == "flames" || l == "fire" || l == "emission" || l == "emit";
}

// CIE 1931 2° renk eşleme fonksiyonları, Wyman–Sloan–Shirley 2013 çok-loblu yaklaşımı.
float lobe(float x, float mu, float s1, float s2) {
    const float t = (x - mu) / (x < mu ? s1 : s2);
    return std::exp(-0.5f * t * t);
}
Vec3f cieXyz(float l) {
    return {1.056f * lobe(l, 599.8f, 37.9f, 31.0f) + 0.362f * lobe(l, 442.0f, 16.0f, 26.7f) -
                0.065f * lobe(l, 501.1f, 20.4f, 26.2f),
            0.821f * lobe(l, 568.8f, 46.9f, 40.5f) + 0.286f * lobe(l, 530.9f, 16.3f, 31.1f),
            1.217f * lobe(l, 437.0f, 11.8f, 36.0f) + 0.681f * lobe(l, 459.0f, 26.0f, 13.8f)};
}

constexpr float kBbMin = 800.0f, kBbMax = 12000.0f;
constexpr int kBbEntries = 256;

struct BlackbodyTable {
    std::array<Color3f, kBbEntries> c;
    BlackbodyTable() {
        for (int i = 0; i < kBbEntries; ++i) {
            const double T = kBbMin * std::pow(double(kBbMax) / kBbMin, double(i) / (kBbEntries - 1));
            double X = 0, Y = 0, Z = 0;
            for (int l = 360; l <= 830; l += 2) {
                const double lm = l * 1e-9;
                // Planck: B ∝ λ⁻⁵ / (e^{hc/λkT} − 1); c2 = hc/k = 1.4388e-2 m·K.
                const double b = 1.0 / (std::pow(lm, 5.0) * (std::exp(1.4388e-2 / (lm * T)) - 1.0));
                const Vec3f m = cieXyz(static_cast<float>(l));
                X += b * m.x;
                Y += b * m.y;
                Z += b * m.z;
            }
            // XYZ → doğrusal sRGB (D65), gamut dışı negatifler kırpılır, parlaklık 1'e ölçeklenir.
            Color3f rgb(static_cast<float>(3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z),
                        static_cast<float>(-0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z),
                        static_cast<float>(0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z));
            rgb = Color3f(std::max(0.0f, rgb.r), std::max(0.0f, rgb.g), std::max(0.0f, rgb.b));
            const float lum = rgb.luminance();
            c[static_cast<size_t>(i)] = lum > 0.0f ? rgb / lum : Color3f(1.0f);
        }
    }
};

/// Stefan–Boltzmann sabiti × 10⁻⁶ / π (Cycles ile aynı ölçek: T = 1000 K → ≈ 0.018).
constexpr float kStefanBoltzmann = 5.670373e-8f * 1e-6f / PI;

bool nearIdentity(const Mat4f& m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (std::abs(m(r, c) - (r == c ? 1.0f : 0.0f)) > 1e-5f) return false;
    return true;
}

} // namespace

Color3f blackbodyColor(float kelvin) {
    static const BlackbodyTable table;
    const float T = std::clamp(kelvin, kBbMin, kBbMax);
    const float x = std::log(T / kBbMin) / std::log(kBbMax / kBbMin) * (kBbEntries - 1);
    const int i = std::min(static_cast<int>(x), kBbEntries - 2);
    const float f = x - static_cast<float>(i);
    return table.c[static_cast<size_t>(i)] * (1.0f - f) + table.c[static_cast<size_t>(i) + 1] * f;
}

AABB volumeObjectBounds(const VolumeAsset& asset, const VolumeParams& params) {
    AABB box;
    auto add = [&](const std::string& name) {
        const VolumeGrid* g = name.empty() ? nullptr : asset.find(name);
        if (!g || g->activeBox().empty()) return;
        const IndexBox& b = g->activeBox();
        for (int c = 0; c < 8; ++c) {
            const Vec3f q(static_cast<float>((c & 1) ? b.hi[0] + 1 : b.lo[0] - 1),
                          static_cast<float>((c & 2) ? b.hi[1] + 1 : b.lo[1] - 1),
                          static_cast<float>((c & 4) ? b.hi[2] + 1 : b.lo[2] - 1));
            box.merge(g->indexToObject().transformPoint(q));
        }
    };
    add(params.densityGrid);
    if (params.emissionStrength > 0.0f) add(params.emissionGrid);
    if (params.blackbodyIntensity > 0.0f) add(params.temperatureGrid);
    return box;
}

VolumeParams defaultVolumeParams(const VolumeAsset& asset) {
    std::vector<std::string> names;
    for (const auto& g : asset.grids)
        if (g) names.push_back(g->name());
    return defaultVolumeParams(names);
}

VolumeParams defaultVolumeParams(const std::vector<std::string>& names) {
    VolumeParams p;
    p.densityGrid.clear();
    for (const std::string& n : names)
        if (lower(n) == "density") p.densityGrid = n;
    for (const std::string& n : names) {
        if (p.temperatureGrid.empty() && isTemperatureName(n)) p.temperatureGrid = n;
        if (p.emissionGrid.empty() && isEmissionName(n)) p.emissionGrid = n;
    }
    if (p.densityGrid.empty()) {
        for (const std::string& n : names)
            if (!isTemperatureName(n) && !isEmissionName(n)) {
                p.densityGrid = n;
                break;
            }
    }
    if (!p.temperatureGrid.empty()) {
        p.blackbodyIntensity = 1.0f;
    } else if (!p.emissionGrid.empty()) {
        p.emissionStrength = 1.0f;
        p.emissionColor = Color3f(1.0f, 0.45f, 0.12f); // alev turuncusu
    }
    return p;
}

GridVolume::GridVolume(std::shared_ptr<const VolumeAsset> asset, const VolumeParams& params,
                       const Transform& objectToWorld, uint64_t nodeUid)
    : m_asset(std::move(asset)), m_params(params), m_nodeUid(nodeUid) {
    if (!m_asset) return;
    m_params.anisotropy = std::clamp(m_params.anisotropy, -0.99f, 0.99f);
    m_params.density = std::max(0.0f, m_params.density);
    const VolumeGrid* dens = m_params.densityGrid.empty() ? nullptr : m_asset->find(m_params.densityGrid);
    const VolumeGrid* temp = m_params.temperatureGrid.empty() ? nullptr : m_asset->find(m_params.temperatureGrid);
    const VolumeGrid* emis = m_params.emissionGrid.empty() ? nullptr : m_asset->find(m_params.emissionGrid);
    if (dens && dens->activeBox().empty()) dens = nullptr;
    const bool wantEmission = m_params.emissionStrength > 0.0f && (emis || dens);
    const bool wantBlackbody = m_params.blackbodyIntensity > 0.0f && temp;
    if (!wantEmission) emis = nullptr;
    if (!wantBlackbody) temp = nullptr;

    m_ref = dens ? dens : (emis ? emis : temp);
    if (!m_ref || m_ref->activeBox().empty()) return;
    m_refIndexToWorld = objectToWorld * m_ref->indexToObject();
    m_refWorldToIndex = m_refIndexToWorld.inverse();
    auto bind = [&](GridRef& r, const VolumeGrid* g) {
        r.grid = g;
        if (!g) return;
        // referans indis → bu ızgaranın indisi (nesne dönüşümü sadeleşir)
        r.fromRef = g->indexToObject().inverse() * m_ref->indexToObject();
        r.sameSpace = nearIdentity(r.fromRef.matrix());
    };
    bind(m_density, dens);
    bind(m_temperature, temp);
    bind(m_emission, emis);
    buildMajorant();
}

float GridVolume::sampleRef(const GridRef& g, const Vec3f& pi) const {
    return g.sameSpace ? g.grid->sample(pi) : g.grid->sample(g.fromRef.transformPoint(pi));
}

float GridVolume::sigmaTAt(const Vec3f& pi) const {
    if (!m_density.grid) return 0.0f;
    return m_params.density * std::max(0.0f, sampleRef(m_density, pi));
}

Color3f GridVolume::emissionAt(const Vec3f& pi) const {
    Color3f e(0.0f);
    if (m_params.emissionStrength > 0.0f) {
        const GridRef& src = m_emission.grid ? m_emission : m_density;
        const float v = src.grid ? sampleRef(src, pi) : 0.0f;
        if (v > 0.0f) e += m_params.emissionColor * (m_params.emissionStrength * v);
    }
    if (m_temperature.grid) {
        const float T = m_params.temperatureOffset + m_params.temperatureScale * sampleRef(m_temperature, pi);
        if (T > 1.0f) {
            const float T2 = T * T;
            e += blackbodyColor(T) * m_params.blackbodyTint * (m_params.blackbodyIntensity * kStefanBoltzmann * T2 * T2);
        }
    }
    return e;
}

float GridVolume::sigmaT(const Vec3f& p) const {
    return m_valid ? sigmaTAt(m_refWorldToIndex.transformPoint(p)) : 0.0f;
}

Color3f GridVolume::emission(const Vec3f& p) const {
    return m_valid && m_emissive ? emissionAt(m_refWorldToIndex.transformPoint(p)) : Color3f(0.0f);
}

void GridVolume::buildMajorant() {
    // Majorant indis uzayındadır: düğüm dönüşümüne ve yoğunluk çarpanına bağlı değil. Aynı dosya,
    // aynı ızgara seçimi ve emisyon ayarıyla yeniden derlemede (her arayüz düzenlemesi) önbellekten
    // gelir; büyük bir bulutta voksel dolaşımı yarım saniyeyi bulabilir.
    char key[256];
    std::snprintf(key, sizeof(key), "%s|%s|%s|%d|%d|%.9g|%.9g", m_params.densityGrid.c_str(),
                  m_emission.grid ? m_params.emissionGrid.c_str() : "", m_temperature.grid ? m_params.temperatureGrid.c_str() : "",
                  m_params.emissionStrength > 0.0f ? 1 : 0, m_temperature.grid ? 1 : 0,
                  static_cast<double>(m_params.temperatureScale), static_cast<double>(m_params.temperatureOffset));
    {
        std::lock_guard<std::mutex> lock(m_asset->cacheMutex);
        for (const auto& [k, m] : m_asset->majorantCache)
            if (k == key) m_majorant = m;
    }
    if (!m_majorant) {
        auto built = buildMajorantData();
        if (!built) return;
        std::lock_guard<std::mutex> lock(m_asset->cacheMutex);
        if (m_asset->majorantCache.size() >= 8) m_asset->majorantCache.erase(m_asset->majorantCache.begin());
        m_asset->majorantCache.emplace_back(key, built);
        m_majorant = std::move(built);
    }
    const VolumeMajorant& M = *m_majorant;
    m_lo = M.lo;
    m_cell = M.cell;
    for (int a = 0; a < 3; ++a) m_res[a] = M.res[a];
    m_maj = M.maj.data();
    m_emits = M.emits.data();
    m_emissive = M.emissive;

    // Yayan hücrede σ̄ en az 4 / (hücrenin en kısa dünya boyu): hücre başına ~4 deneme noktası.
    float voxelMin = INFINITY_F;
    for (int a = 0; a < 3; ++a) {
        Vec3f axis(0.0f);
        axis[a] = 1.0f;
        voxelMin = std::min(voxelMin, m_refIndexToWorld.transformVector(axis).length());
    }
    m_emitFloor = voxelMin > 0.0f ? 4.0f / (m_cell * voxelMin) : 0.0f;

    // Dünya sınırları: alan kutusunun köşeleri.
    m_worldBounds = AABB();
    for (int c = 0; c < 8; ++c) {
        const Vec3f q(m_lo.x + ((c & 1) ? m_res[0] * m_cell : 0.0f), m_lo.y + ((c & 2) ? m_res[1] * m_cell : 0.0f),
                      m_lo.z + ((c & 4) ? m_res[2] * m_cell : 0.0f));
        m_worldBounds.merge(m_refIndexToWorld.transformPoint(q));
    }
    const bool attenuates = m_density.grid && m_params.density > 0.0f && M.anyDensity;
    m_valid = attenuates || m_emissive;
}

std::shared_ptr<const VolumeMajorant> GridVolume::buildMajorantData() const {
    auto out = std::make_shared<VolumeMajorant>();
    VolumeMajorant& M = *out;
    // 1. Alan: etkin kutular, trilineer desteği için birer voksel genişletilmiş (referans indisinde).
    float lo[3] = {INFINITY_F, INFINITY_F, INFINITY_F};
    float hi[3] = {-INFINITY_F, -INFINITY_F, -INFINITY_F};
    auto mapped = [&](const GridRef& g, const IndexBox& b, float box[2][3]) {
        if (g.sameSpace) {
            for (int a = 0; a < 3; ++a) {
                box[0][a] = static_cast<float>(b.lo[a]) - 1.0f;
                box[1][a] = static_cast<float>(b.hi[a]) + 1.0f;
            }
            return;
        }
        const Transform toRef = g.fromRef.inverse();
        for (int a = 0; a < 3; ++a) {
            box[0][a] = INFINITY_F;
            box[1][a] = -INFINITY_F;
        }
        for (int c = 0; c < 8; ++c) {
            const Vec3f q(static_cast<float>((c & 1) ? b.hi[0] + 1 : b.lo[0] - 1),
                          static_cast<float>((c & 2) ? b.hi[1] + 1 : b.lo[1] - 1),
                          static_cast<float>((c & 4) ? b.hi[2] + 1 : b.lo[2] - 1));
            const Vec3f r = toRef.transformPoint(q);
            for (int a = 0; a < 3; ++a) {
                box[0][a] = std::min(box[0][a], r[a]);
                box[1][a] = std::max(box[1][a], r[a]);
            }
        }
    };
    auto include = [&](const GridRef& g) {
        if (!g.grid || g.grid->activeBox().empty()) return;
        float box[2][3];
        mapped(g, g.grid->activeBox(), box);
        for (int a = 0; a < 3; ++a) {
            lo[a] = std::min(lo[a], box[0][a]);
            hi[a] = std::max(hi[a], box[1][a]);
        }
    };
    include(m_density);
    include(m_emission);
    include(m_temperature);
    if (!(lo[0] < hi[0] && lo[1] < hi[1] && lo[2] < hi[2])) return nullptr;

    float maxExtent = 0.0f;
    for (int a = 0; a < 3; ++a) maxExtent = std::max(maxExtent, hi[a] - lo[a]);
    // Hücre ≥ 4 voksel, eksen başına ≤ ~64 hücre (en çok 64³ × 5 B ≈ 1.3 MB).
    M.cell = std::max(4.0f, std::ceil(maxExtent / 64.0f));
    for (int a = 0; a < 3; ++a) {
        M.lo[a] = lo[a];
        M.res[a] = std::max(1, static_cast<int>(std::ceil((hi[a] - lo[a]) / M.cell)));
    }
    const size_t cells = static_cast<size_t>(M.res[0]) * M.res[1] * M.res[2];
    M.maj.assign(cells, m_density.grid ? std::max(0.0f, m_density.grid->background()) : 0.0f);
    M.emits.assign(cells, 0);

    auto splat = [&](const GridRef& g, const IndexBox& b, auto&& apply) {
        float box[2][3];
        mapped(g, b, box);
        int c0[3], c1[3];
        for (int a = 0; a < 3; ++a) {
            c0[a] = std::clamp(static_cast<int>(std::floor((box[0][a] - M.lo[a]) / M.cell)), 0, M.res[a] - 1);
            c1[a] = std::clamp(static_cast<int>(std::floor((box[1][a] - M.lo[a]) / M.cell)), 0, M.res[a] - 1);
        }
        for (int z = c0[2]; z <= c1[2]; ++z)
            for (int y = c0[1]; y <= c1[1]; ++y)
                for (int x = c0[0]; x <= c1[0]; ++x)
                    apply(static_cast<size_t>(x) + static_cast<size_t>(M.res[0]) * (y + static_cast<size_t>(M.res[1]) * z));
    };

    // 2. Yoğunluk majorantı: hücreye değen her etkin voksel/karo.
    if (m_density.grid) {
        m_density.grid->forEachActive([&](const IndexBox& b, float v) {
            if (!(v > 0.0f)) return;
            splat(m_density, b, [&](size_t i) { M.maj[i] = std::max(M.maj[i], v); });
        });
    }
    M.anyDensity = std::any_of(M.maj.begin(), M.maj.end(), [](float v) { return v > 0.0f; });

    // 3. Yayan hücreler.
    if (m_params.emissionStrength > 0.0f) {
        if (m_emission.grid) {
            m_emission.grid->forEachActive([&](const IndexBox& b, float v) {
                if (v > 0.0f) splat(m_emission, b, [&](size_t i) { M.emits[i] = 1; });
            });
        } else if (m_density.grid) {
            for (size_t i = 0; i < cells; ++i) M.emits[i] = M.maj[i] > 0.0f ? 1 : 0;
        }
    }
    if (m_temperature.grid) {
        const auto temperature = [&](float v) { return m_params.temperatureOffset + m_params.temperatureScale * v; };
        if (temperature(m_temperature.grid->background()) > 1.0f) {
            std::fill(M.emits.begin(), M.emits.end(), uint8_t(1));
        } else {
            m_temperature.grid->forEachActive([&](const IndexBox& b, float v) {
                if (temperature(v) > 1.0f) splat(m_temperature, b, [&](size_t i) { M.emits[i] = 1; });
            });
        }
    }
    M.emissive = std::any_of(M.emits.begin(), M.emits.end(), [](uint8_t e) { return e != 0; });
    return out;
}

template<typename Fn>
void GridVolume::march(const Vec3f& o, const Vec3f& d, float tMax, bool emitFloor, RNG& rng, Fn&& step) const {
    const Vec3f oi = m_refWorldToIndex.transformPoint(o);
    const Vec3f di = m_refWorldToIndex.transformVector(d);
    float t0 = 0.0f, t1 = tMax;
    for (int a = 0; a < 3; ++a) {
        const float aLo = m_lo[a], aHi = m_lo[a] + static_cast<float>(m_res[a]) * m_cell;
        if (std::abs(di[a]) < 1e-30f) {
            if (oi[a] < aLo || oi[a] > aHi) return;
            continue;
        }
        const float inv = 1.0f / di[a];
        float ta = (aLo - oi[a]) * inv, tb = (aHi - oi[a]) * inv;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (!(t0 < t1)) return;
    }

    int cell[3], stepA[3];
    float tNext[3], tDelta[3];
    const Vec3f pEnter = oi + di * t0;
    for (int a = 0; a < 3; ++a) {
        cell[a] = std::clamp(static_cast<int>(std::floor((pEnter[a] - m_lo[a]) / m_cell)), 0, m_res[a] - 1);
        if (di[a] > 1e-30f) {
            stepA[a] = 1;
            tNext[a] = (m_lo[a] + static_cast<float>(cell[a] + 1) * m_cell - oi[a]) / di[a];
            tDelta[a] = m_cell / di[a];
        } else if (di[a] < -1e-30f) {
            stepA[a] = -1;
            tNext[a] = (m_lo[a] + static_cast<float>(cell[a]) * m_cell - oi[a]) / di[a];
            tDelta[a] = -m_cell / di[a];
        } else {
            stepA[a] = 0;
            tNext[a] = INFINITY_F;
            tDelta[a] = INFINITY_F;
        }
    }

    float t = t0;
    const int maxSteps = m_res[0] + m_res[1] + m_res[2] + 3;
    for (int s = 0; s < maxSteps && t < t1; ++s) {
        const int axis = tNext[0] < tNext[1] ? (tNext[0] < tNext[2] ? 0 : 2) : (tNext[1] < tNext[2] ? 1 : 2);
        const float tEnd = std::min(tNext[axis], t1);
        const size_t idx =
            static_cast<size_t>(cell[0]) + static_cast<size_t>(m_res[0]) * (cell[1] + static_cast<size_t>(m_res[1]) * cell[2]);
        float sig = m_params.density * m_maj[idx];
        if (emitFloor && m_emits[idx]) sig = std::max(sig, m_emitFloor);
        if (sig > 0.0f && tEnd > t) {
            float tt = t;
            for (;;) {
                // Üstel adım; hücre sınırında bellek yoksunluğu sayesinde yeniden başlanır.
                tt -= std::log(1.0f - rng.uniformFloat()) / sig;
                if (!(tt < tEnd)) break;
                if (!step(tt, sig, oi + di * tt)) return;
            }
        }
        t = std::max(t, tEnd);
        if (tEnd >= t1) break;
        cell[axis] += stepA[axis];
        if (cell[axis] < 0 || cell[axis] >= m_res[axis]) break;
        tNext[axis] += tDelta[axis];
    }
}

float GridVolume::sampleCollision(const Vec3f& o, const Vec3f& d, float tMax, RNG& rng, Color3f* emission,
                                  const Color3f& homSigmaT, float emitStop) const {
    if (!m_valid) return INFINITY_F;
    const bool wantE = emission && m_emissive;
    const bool homogeneous = !homSigmaT.isBlack();
    float hit = INFINITY_F;
    march(o, d, tMax, wantE, rng, [&](float t, float sig, const Vec3f& pi) {
        // Tekrar yürüyüşünde (emitStop ≥ 0) t* sonrası gereksiz: dizi orada kesilir.
        if (t > emitStop && emitStop >= 0.0f) return false;
        if (wantE && t <= emitStop) {
            const Color3f e = emissionAt(pi);
            if (!e.isBlack()) {
                Color3f w(1.0f / sig);
                if (homogeneous)
                    w = Color3f(std::exp(-homSigmaT.r * t), std::exp(-homSigmaT.g * t), std::exp(-homSigmaT.b * t)) / sig;
                *emission += e * w;
            }
        }
        const float st = sigmaTAt(pi);
        if (st > 0.0f && rng.uniformFloat() * sig < st) {
            hit = t;
            return false;
        }
        return true;
    });
    return hit;
}

float GridVolume::transmittance(const Vec3f& o, const Vec3f& d, float tMax, RNG& rng) const {
    if (!m_valid || !m_density.grid) return 1.0f;
    float T = 1.0f;
    march(o, d, tMax, false, rng, [&](float, float sig, const Vec3f& pi) {
        T *= 1.0f - std::min(1.0f, sigmaTAt(pi) / sig);
        if (T < 0.1f) {
            // Rus ruleti: p = T / 0.1 olasılıkla 0.1'e yükselt, yoksa sıfırla (yansız).
            if (rng.uniformFloat() * 0.1f >= T) {
                T = 0.0f;
                return false;
            }
            T = 0.1f;
        }
        return T > 0.0f;
    });
    return T;
}

GridVolume::GpuVolumeExport GridVolume::exportGpuData(int maxAxisRes) const {
    GpuVolumeExport out;
    if (!m_valid) return out;
    out.worldToRefIndex = m_refWorldToIndex.matrix();
    out.majLo = m_lo;
    out.majCell = m_cell;
    out.emitFloor = m_emitFloor;
    for (int a = 0; a < 3; ++a) out.majRes[a] = m_res[a];

    const size_t majCount = static_cast<size_t>(m_res[0]) * m_res[1] * m_res[2];
    out.majPacked.resize(majCount);
    for (size_t i = 0; i < majCount; ++i) {
        out.majPacked[i] = m_emits[i] ? -(m_maj[i] + 1.0f) : m_maj[i];
    }

    // Referans indis kutusunun köşeleri: [m_lo, m_lo + m_res * m_cell]
    const int cap = std::clamp(maxAxisRes, 8, 192);
    Vec3f extent(static_cast<float>(m_res[0]) * m_cell,
                 static_cast<float>(m_res[1]) * m_cell,
                 static_cast<float>(m_res[2]) * m_cell);
    out.voxOrigin = m_lo;
    for (int a = 0; a < 3; ++a) {
        const int natural = std::max(2, static_cast<int>(std::ceil(extent[a])) + 1);
        out.voxRes[a] = std::min(natural, cap);
        out.voxScale[a] = extent[a] > 1e-6f ? static_cast<float>(out.voxRes[a] - 1) / extent[a] : 1.0f;
    }

    const size_t voxCount = static_cast<size_t>(out.voxRes[0]) * out.voxRes[1] * out.voxRes[2];
    auto bakeGrid = [&](const GridRef& g, std::vector<float>& dst) {
        dst.assign(voxCount, 0.0f);
        for (int z = 0; z < out.voxRes[2]; ++z) {
            const float pz = out.voxOrigin.z + static_cast<float>(z) / out.voxScale.z;
            for (int y = 0; y < out.voxRes[1]; ++y) {
                const float py = out.voxOrigin.y + static_cast<float>(y) / out.voxScale.y;
                const size_t rowBase = static_cast<size_t>(out.voxRes[0]) * (static_cast<size_t>(y) +
                                       static_cast<size_t>(out.voxRes[1]) * static_cast<size_t>(z));
                for (int x = 0; x < out.voxRes[0]; ++x) {
                    const float px = out.voxOrigin.x + static_cast<float>(x) / out.voxScale.x;
                    dst[rowBase + static_cast<size_t>(x)] = sampleRef(g, Vec3f(px, py, pz));
                }
            }
        }
    };

    if (m_density.grid) {
        out.hasDensity = true;
        bakeGrid(m_density, out.density);
    }
    if (m_temperature.grid) {
        out.hasTemperature = true;
        bakeGrid(m_temperature, out.temperature);
    }
    if (m_emission.grid) {
        out.hasEmissionGrid = true;
        bakeGrid(m_emission, out.emission);
    }
    return out;
}

} // namespace photon

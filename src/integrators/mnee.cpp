// mnee.cpp — Manifold Next Event Estimation (Hanika, Droske, Dachsbacher 2015).
// Kırıcı yüzey zinciri boyunca yarı-vektör kısıtlarını (C_i = [s_i·h_i, t_i·h_i] = 0)
// kesin yüzey eğriliğiyle (küre için analitik 1/R, mesh için yumuşak normal gradyanı)
// Newton–Raphson iterasyonu ile çözer ve genelleştirilmiş geometrik Jacobian'ı hesaplar.
#include "integrators/mnee.h"
#include "core/math/frame.h"
#include "core/math/transform.h"
#include "core/math/utils.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/ray_spawn.h"
#include "geometry/shape.h"
#include "geometry/sphere.h"
#include "lights/light.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/material.h"
#include "materials/microfacet.h"
#include "volumes/volume_set.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace photon {

namespace {

constexpr int kMaxChain = 4;
constexpr int kMaxNewtonIters = 16;

struct Vec3d {
    double x = 0.0, y = 0.0, z = 0.0;
    Vec3d() = default;
    Vec3d(double a, double b, double c) : x(a), y(b), z(c) {}
    explicit Vec3d(const Vec3f& v) : x(v.x), y(v.y), z(v.z) {}

    Vec3d operator+(const Vec3d& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3d operator-(const Vec3d& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3d operator-() const { return {-x, -y, -z}; }
    Vec3d operator*(double s) const { return {x * s, y * s, z * s}; }
    double dot(const Vec3d& o) const { return x * o.x + y * o.y + z * o.z; }
    double lengthSq() const { return x * x + y * y + z * z; }
    double length() const { return std::sqrt(lengthSq()); }
    Vec3d normalized() const {
        const double l = length();
        return l > 1e-15 ? Vec3d(x / l, y / l, z / l) : Vec3d(0.0, 0.0, 0.0);
    }
    Vec3f toFloat() const { return Vec3f(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)); }
};

/// (I - v v^T) * x / scale: birim vektör türev projektörü.
Vec3d projectPerp(const Vec3d& v, const Vec3d& x, double invScale) {
    const double vx = v.dot(x);
    return (x - v * vx) * invScale;
}

Color3f expNegColor(const Color3f& sigma, float t) {
    return Color3f(std::exp(-sigma.r * t), std::exp(-sigma.g * t), std::exp(-sigma.b * t));
}

Color3f crossingTint(const Material* mat, const SurfaceInteraction& si) {
    if (const auto* d = dynamic_cast<const Dielectric*>(mat)) return d->tint();
    if (const auto* p = dynamic_cast<const DisneyMaterial*>(mat)) {
        const auto sp = p->resolve(si);
        const float w = std::clamp(sp.specularTransmission, 0.0f, 1.0f) * (1.0f - sp.metallic);
        return sp.baseColor * w;
    }
    return Color3f(1.0f);
}

struct SpecVertex {
    Vec3d p;
    Vec3d n;       ///< Dışa bakan birim gölgelendirme normali (hava/dış taraf)
    Vec3d ng;      ///< Dışa bakan geometrik normal
    Vec3d s, t;    ///< Birim teğet çerçevesi (s × t = n)
    Vec3d dnDu;    ///< ∂n/∂u (s yönünde)
    Vec3d dnDv;    ///< ∂n/∂v (t yönünde)
    Vec3f pError;
    const void* hitObject = nullptr;
    const Material* material = nullptr;
    const Sphere* sphere = nullptr;
    SurfaceInteraction si;
    double etaMat = 1.5;
    double etaMinus = 1.0;
    double etaPlus = 1.5;
    double sgn = -1.0;
    bool entering = true;
};

/// Kesişim noktasında dış normal, ortonormal teğet çerçevesi ve yüzey eğriliği (∂n/∂u, ∂n/∂v).
void fillVertexGeometry(const SurfaceInteraction& hit, float rayTime, SpecVertex& v) {
    v.si = hit;
    v.p = Vec3d(hit.point);
    v.pError = hit.pError;
    v.hitObject = hit.hitObject;
    v.material = hit.material;
    const auto* shapePtr = static_cast<const Shape*>(hit.hitObject);
    v.sphere = shapePtr ? dynamic_cast<const Sphere*>(shapePtr) : nullptr;

    const Vec3f outNg = hit.ng.lengthSquared() > 1e-12f ? hit.ng.normalized() : Vec3f(0.0f, 1.0f, 0.0f);
    const Vec3f outNs = (hit.frontFace ? hit.normal : -hit.normal).normalized();
    v.ng = Vec3d(outNg);
    v.n = Vec3d(outNs);
    const Frame fr(outNs);
    v.s = Vec3d(fr.s);
    v.t = Vec3d(fr.t);
    v.dnDu = Vec3d(0.0, 0.0, 0.0);
    v.dnDv = Vec3d(0.0, 0.0, 0.0);

    if (v.sphere) {
        const double invR = v.sphere->radius() > 1e-6f ? 1.0 / static_cast<double>(v.sphere->radius()) : 0.0;
        v.dnDu = v.s * invR;
        v.dnDv = v.t * invR;
        return;
    }

    if (hit.primIndex < 0 || !shapePtr) return;
    const TriangleMesh* mesh = nullptr;
    Transform xf;
    bool hasXf = false;
    if (const auto* inst = dynamic_cast<const MeshInstance*>(shapePtr)) {
        mesh = inst->mesh().get();
        xf = inst->transformAt(rayTime);
        hasXf = true;
    } else if (const auto* tm = dynamic_cast<const TriangleMesh*>(shapePtr)) {
        mesh = tm;
    }
    if (!mesh || static_cast<size_t>(hit.primIndex) >= mesh->numTriangles()) return;
    if (mesh->normals().size() != mesh->positions().size()) return;

    const size_t triIdx = static_cast<size_t>(hit.primIndex);
    const size_t off = triIdx * 3;
    const uint32_t i0 = mesh->indices()[off];
    const uint32_t i1 = mesh->indices()[off + 1];
    const uint32_t i2 = mesh->indices()[off + 2];

    Vec3f p0, p1, p2;
    mesh->triangleVerticesAt(triIdx, rayTime, p0, p1, p2);
    const bool deformN = mesh->hasDeformation() && rayTime > 0.0f &&
                         mesh->normalsT1().size() == mesh->positions().size();
    const float a = deformN ? std::clamp(rayTime, 0.0f, 1.0f) : 0.0f;
    const float b = 1.0f - a;
    auto fetchN = [&](uint32_t idx) -> Vec3f {
        Vec3f nn = deformN ? (mesh->normals()[idx] * b + mesh->normalsT1()[idx] * a) : mesh->normals()[idx];
        if (hasXf) nn = xf.transformNormal(nn);
        return nn.lengthSquared() > 1e-12f ? nn.normalized() : outNs;
    };
    if (hasXf) {
        p0 = xf.transformPoint(p0);
        p1 = xf.transformPoint(p1);
        p2 = xf.transformPoint(p2);
    }
    const Vec3d P0(p0), P1(p1), P2(p2);
    const Vec3d N0(fetchN(i0)), N1(fetchN(i1)), N2(fetchN(i2));
    const Vec3d E1 = P1 - P0;
    const Vec3d E2 = P2 - P0;
    const double g00 = E1.dot(E1), g01 = E1.dot(E2), g11 = E2.dot(E2);
    const double det = g00 * g11 - g01 * g01;
    if (std::abs(det) < 1e-14) return;
    const double invDet = 1.0 / det;

    // Kesişim noktasındaki barisentrikler → normalize edilmemiş normalin uzunluğu ||N||.
    const Vec3d rel = v.p - P0;
    const double r0 = E1.dot(rel), r1 = E2.dot(rel);
    const double b1 = (g11 * r0 - g01 * r1) * invDet;
    const double b2 = (-g01 * r0 + g00 * r1) * invDet;
    const double b0 = 1.0 - b1 - b2;
    const Vec3d Ninterp = N0 * b0 + N1 * b1 + N2 * b2;
    const double lenN = Ninterp.length();
    if (lenN < 1e-8) return;
    const double invLenN = 1.0 / lenN;
    const Vec3d dN1 = N1 - N0;
    const Vec3d dN2 = N2 - N0;

    auto gradAlong = [&](const Vec3d& dir) -> Vec3d {
        const double q0 = E1.dot(dir), q1 = E2.dot(dir);
        const double db1 = (g11 * q0 - g01 * q1) * invDet;
        const double db2 = (-g01 * q0 + g00 * q1) * invDet;
        const Vec3d dN = dN1 * db1 + dN2 * db2;
        return (dN - v.n * v.n.dot(dN)) * invLenN;
    };
    v.dnDu = gradAlong(v.s);
    v.dnDv = gradAlong(v.t);
}

/// Küçük yoğun lineer sistem çözücü (n ≤ 8, kısmi pivotlu Gauss eleme, çoklu sağ taraf).
bool solveLinearSystem(int n, double A[2 * kMaxChain][2 * kMaxChain],
                       double B[2 * kMaxChain][2], int nRhs, double& outAbsDet) {
    outAbsDet = 1.0;
    for (int col = 0; col < n; ++col) {
        int piv = col;
        double best = std::abs(A[col][col]);
        for (int row = col + 1; row < n; ++row) {
            const double val = std::abs(A[row][col]);
            if (val > best) {
                best = val;
                piv = row;
            }
        }
        if (best < 1e-13 || !std::isfinite(best)) return false;
        if (piv != col) {
            for (int c = col; c < n; ++c) std::swap(A[col][c], A[piv][c]);
            for (int r = 0; r < nRhs; ++r) std::swap(B[col][r], B[piv][r]);
        }
        const double diag = A[col][col];
        outAbsDet *= std::abs(diag);
        const double invDiag = 1.0 / diag;
        for (int row = col + 1; row < n; ++row) {
            const double f = A[row][col] * invDiag;
            A[row][col] = 0.0;
            for (int c = col + 1; c < n; ++c) A[row][c] -= f * A[col][c];
            for (int r = 0; r < nRhs; ++r) B[row][r] -= f * B[col][r];
        }
    }
    for (int row = n - 1; row >= 0; --row) {
        const double invDiag = 1.0 / A[row][row];
        for (int r = 0; r < nRhs; ++r) {
            double sum = B[row][r];
            for (int c = row + 1; c < n; ++c) sum -= A[row][c] * B[c][r];
            B[row][r] = sum * invDiag;
            if (!std::isfinite(B[row][r])) return false;
        }
    }
    return true;
}

/// Kısıt vektörü C (2m) ve blok-üçköşegen Jacobian J (2m × 2m) kurulumu.
/// İsteğe bağlı olarak ışık pertürbasyonu türev matrisi K (2 × 2) da doldurulur.
bool buildManifoldSystem(const std::array<SpecVertex, kMaxChain>& v, int m,
                         const Vec3d& p0, const Vec3d& pLight, const Vec3d& omegaL, bool isDirectional,
                         double C[2 * kMaxChain], double J[2 * kMaxChain][2 * kMaxChain],
                         double K[2][2] = nullptr, Vec3d* outSL = nullptr, Vec3d* outTL = nullptr) {
    const int dim = 2 * m;
    for (int r = 0; r < dim; ++r) {
        C[r] = 0.0;
        for (int c = 0; c < dim; ++c) J[r][c] = 0.0;
    }
    if (K) {
        K[0][0] = K[0][1] = K[1][0] = K[1][1] = 0.0;
    }

    for (int i = 0; i < m; ++i) {
        const Vec3d& pPrev = (i == 0) ? p0 : v[static_cast<size_t>(i - 1)].p;
        const Vec3d dVecM = pPrev - v[static_cast<size_t>(i)].p;
        const double dMinus = dVecM.length();
        if (dMinus < 1e-8) return false;
        const Vec3d wMinus = dVecM * (1.0 / dMinus);

        Vec3d wPlus;
        double invDPlus = 0.0;
        if (isDirectional && i == m - 1) {
            wPlus = omegaL;
            invDPlus = 0.0;
        } else {
            const Vec3d& pNext = (i == m - 1) ? pLight : v[static_cast<size_t>(i + 1)].p;
            const Vec3d dVecP = pNext - v[static_cast<size_t>(i)].p;
            const double dPlus = dVecP.length();
            if (dPlus < 1e-8) return false;
            wPlus = dVecP * (1.0 / dPlus);
            invDPlus = 1.0 / dPlus;
        }

        const SpecVertex& vi = v[static_cast<size_t>(i)];
        const Vec3d H = (wMinus * vi.etaMinus + wPlus * vi.etaPlus) * vi.sgn;
        const double lenH = H.length();
        if (lenH < 1e-10) return false;
        const double invLenH = 1.0 / lenH;
        const Vec3d h = H * invLenH;

        C[2 * i + 0] = vi.s.dot(h);
        C[2 * i + 1] = vi.t.dot(h);

        const double invDMinus = 1.0 / dMinus;
        const double nDotH = vi.n.dot(h);

        // Alt-köşegen blok A_i = ∂C_i / ∂(u_{i-1}, v_{i-1})
        if (i > 0) {
            const SpecVertex& vp = v[static_cast<size_t>(i - 1)];
            const Vec3d cols[2] = {vp.s, vp.t};
            for (int k = 0; k < 2; ++k) {
                const Vec3d dH = projectPerp(wMinus, cols[k], invDMinus) * (vi.sgn * vi.etaMinus);
                const Vec3d dh = projectPerp(h, dH, invLenH);
                J[2 * i + 0][2 * (i - 1) + k] = vi.s.dot(dh);
                J[2 * i + 1][2 * (i - 1) + k] = vi.t.dot(dh);
            }
        }

        // Köşegen blok B_i = ∂C_i / ∂(u_i, v_i)
        {
            const Vec3d dirs[2] = {vi.s, vi.t};
            const Vec3d dns[2] = {vi.dnDu, vi.dnDv};
            for (int k = 0; k < 2; ++k) {
                Vec3d dH = projectPerp(wMinus, dirs[k], invDMinus) * (-vi.sgn * vi.etaMinus);
                if (invDPlus > 0.0) {
                    dH = dH + projectPerp(wPlus, dirs[k], invDPlus) * (-vi.sgn * vi.etaPlus);
                }
                const Vec3d dh = projectPerp(h, dH, invLenH);
                J[2 * i + 0][2 * i + k] = vi.s.dot(dh) - nDotH * vi.s.dot(dns[k]);
                J[2 * i + 1][2 * i + k] = vi.t.dot(dh) - nDotH * vi.t.dot(dns[k]);
            }
        }

        // Üst-köşegen blok Cblk_i = ∂C_i / ∂(u_{i+1}, v_{i+1})
        if (i + 1 < m) {
            const SpecVertex& vn = v[static_cast<size_t>(i + 1)];
            const Vec3d cols[2] = {vn.s, vn.t};
            for (int k = 0; k < 2; ++k) {
                const Vec3d dH = projectPerp(wPlus, cols[k], invDPlus) * (vi.sgn * vi.etaPlus);
                const Vec3d dh = projectPerp(h, dH, invLenH);
                J[2 * i + 0][2 * (i + 1) + k] = vi.s.dot(dh);
                J[2 * i + 1][2 * (i + 1) + k] = vi.t.dot(dh);
            }
        }

        // Son köşede ışık pertürbasyonu türev matrisi K = ∂C_{m-1} / ∂q
        if (K && i == m - 1) {
            const Frame lFrame(wPlus.toFloat().normalized());
            const Vec3d sL(lFrame.s), tL(lFrame.t);
            if (outSL) *outSL = sL;
            if (outTL) *outTL = tL;
            const Vec3d cols[2] = {sL, tL};
            for (int k = 0; k < 2; ++k) {
                // Sonlu ışık: ∂w^+/∂q = (I - w^+ w^{+T}) sL / dPlus = sL / dPlus (sL ⟂ w^+)
                // Yönlü ışık: ∂ω_L/∂q = sL (birim küre üzerinde teğet)
                const double scale = isDirectional ? 1.0 : invDPlus;
                const Vec3d dH = cols[k] * (vi.sgn * vi.etaPlus * scale);
                const Vec3d dh = projectPerp(h, dH, invLenH);
                K[0][k] = vi.s.dot(dh);
                K[1][k] = vi.t.dot(dh);
            }
        }
    }
    return true;
}

/// Önerilen teğet adımını ilgili sahne yüzeyine yeniden iz düşürür.
bool projectOntoSurface(const Scene& scene, const SpecVertex& orig, const Vec3d& prevP,
                        const Vec3d& propP, float rayTime, SpecVertex& out) {
    out = orig;
    if (orig.sphere) {
        const Vec3d c(orig.sphere->center());
        const Vec3d rad = propP - c;
        if (rad.lengthSq() < 1e-12) return false;
        const Vec3d outN = rad.normalized();
        const double R = static_cast<double>(orig.sphere->radius());
        out.p = c + outN * R;
        out.n = outN;
        out.ng = outN;
        const Frame fr(outN.toFloat());
        out.s = Vec3d(fr.s);
        out.t = Vec3d(fr.t);
        const double invR = R > 1e-6 ? 1.0 / R : 0.0;
        out.dnDu = out.s * invR;
        out.dnDv = out.t * invR;
        out.si.point = out.p.toFloat();
        out.si.ng = out.ng.toFloat();
        out.si.normal = out.entering ? out.n.toFloat() : (-out.n).toFloat();
        out.si.frontFace = out.entering;
        out.pError = Vec3f(std::abs(out.si.point.x), std::abs(out.si.point.y), std::abs(out.si.point.z)) * 1e-5f +
                     Vec3f(1e-5f);
        return true;
    }

    // Genel üçgen ağı: önce önceki köşeden önerilen noktaya ışın at (Hanika 2015).
    const Vec3d seg = propP - prevP;
    const double segLen = seg.length();
    if (segLen > 1e-6) {
        const Vec3f dir = (seg * (1.0 / segLen)).toFloat();
        Ray r(prevP.toFloat() + dir * 1e-4f, dir, 0.0f, static_cast<float>(segLen * 2.0));
        r.time = rayTime;
        r.visibilityMask = VisAll;
        SurfaceInteraction hit;
        if (scene.intersect(r, hit) && hit.hitObject == orig.hitObject && isMneeCausticCaster(hit.material)) {
            fillVertexGeometry(hit, rayTime, out);
            out.etaMat = static_cast<double>(hit.material->refractiveIndex(hit));
            out.entering = orig.entering;
            out.etaMinus = orig.etaMinus;
            out.etaPlus = orig.etaPlus;
            out.sgn = orig.sgn;
            return true;
        }
    }

    // Yedek: teğet düzlemden yüzey normali boyunca iki yönlü kısa iz düşüm.
    const float probeHalf = std::max(0.05f, static_cast<float>((propP - orig.p).length() * 2.0));
    const Vec3f nDir = orig.n.toFloat();
    for (float sign : {1.0f, -1.0f}) {
        const Vec3f start = propP.toFloat() + nDir * (sign * probeHalf);
        Ray r(start, nDir * (-sign), 0.0f, 2.0f * probeHalf);
        r.time = rayTime;
        r.visibilityMask = VisAll;
        SurfaceInteraction hit;
        if (scene.intersect(r, hit) && hit.hitObject == orig.hitObject && isMneeCausticCaster(hit.material)) {
            fillVertexGeometry(hit, rayTime, out);
            out.etaMat = static_cast<double>(hit.material->refractiveIndex(hit));
            out.entering = orig.entering;
            out.etaMinus = orig.etaMinus;
            out.etaPlus = orig.etaPlus;
            out.sgn = orig.sgn;
            return true;
        }
    }
    return false;
}

bool segmentClear(const Scene& scene, const Vec3f& from, const Vec3f& fromErr, const Vec3f& fromNg,
                  const Vec3f& to, float rayTime, bool checkShadowLink, int lightIndex) {
    const Vec3f d = to - from;
    const float dist = d.length();
    if (!(dist > 1e-5f)) return false;
    const Vec3f dir = d / dist;
    const Vec3f org = offsetRayOrigin(from, fromErr, fromNg, dir);
    const float rem = (to - org).length();
    const float margin = std::max(1e-4f, rem * 1e-3f);
    if (rem <= margin) return true;
    Ray r(org, dir, 0.0f, rem - margin);
    r.time = rayTime;
    r.visibilityMask = VisShadow;
    if (!checkShadowLink || !scene.hasShadowLinkFor(lightIndex)) {
        return !scene.intersectAny(r);
    }
    SurfaceInteraction hit;
    return !scene.intersect(r, hit) || !scene.isShadowLinked(lightIndex, scene.nodeUidOf(hit));
}

} // namespace

bool isMneeCausticCaster(const Material* mat) {
    if (!mat || !mat->isVolumeBoundary() || mat->transmitsShadows()) return false;
    if (const auto* d = dynamic_cast<const Dielectric*>(mat)) {
        return !d->thinWalled() && d->roughness() <= 0.05f;
    }
    if (const auto* p = dynamic_cast<const DisneyMaterial*>(mat)) {
        return p->specularTransmission() > 0.5f && p->roughness() <= 0.05f;
    }
    return mat->isDelta();
}

MneeResult evaluateMnee(const Scene& scene, const SurfaceInteraction& x0, const Vec3f& wo,
                        const Vec3f& shadingN, const Light& light, const LightSample& ls,
                        int lightIndex, float rayTime) {
    MneeResult out;
    if (!x0.material || !ls.isValid()) return out;

    const bool isDelta = light.isDelta();
    const bool isDirectional = isDelta && ls.distance >= 1e29f;
    // Sonlu olmayan delta dışı ışıklar (ortam ışığı) MNEE'ye girmez: BSDF örneklemesi zaten bulur.
    if (!isDirectional && ls.distance >= 1e29f) return out;
    if (!isDelta && ls.lightNormal.lengthSquared() <= 1e-12f) return out;

    const Vec3d p0(x0.point);
    const Vec3d omegaL(ls.wi);
    const Vec3d pLight = isDirectional ? Vec3d(0.0, 0.0, 0.0) : Vec3d(x0.point + ls.wi * ls.distance);

    // 1. Düz ışın boyunca kırıcı kostik zincirini tohumla (1 ≤ m ≤ kMaxChain).
    std::array<SpecVertex, kMaxChain> chain;
    int m = 0;
    Vec3f probeOrigin = spawnOrigin(x0, ls.wi);
    float remaining = isDirectional ? 1e30f : std::max(0.0f, ls.distance * (1.0f - 1e-4f));

    for (int step = 0; step < 16 && remaining > 1e-5f; ++step) {
        Ray probe(probeOrigin, ls.wi, 0.0f, remaining);
        probe.time = rayTime;
        probe.visibilityMask = VisAll;
        SurfaceInteraction hit;
        if (!scene.intersect(probe, hit)) break;
        if (scene.hasShadowLinkFor(lightIndex) && !scene.isShadowLinked(lightIndex, scene.nodeUidOf(hit))) {
            probeOrigin = offsetRayOrigin(hit.point, hit.pError, hit.ng, ls.wi);
            remaining -= hit.t;
            continue;
        }
        if (!isMneeCausticCaster(hit.material)) return out; // opak engelleyici
        if (m >= kMaxChain) return out;

        const float ior = hit.material->refractiveIndex(hit);
        if (!(ior > 1.0f + 1e-4f)) return out;

        SpecVertex& sv = chain[static_cast<size_t>(m++)];
        fillVertexGeometry(hit, rayTime, sv);
        sv.etaMat = static_cast<double>(ior);
        sv.entering = ls.wi.dot(hit.ng) < 0.0f;
        sv.etaMinus = sv.entering ? 1.0 : sv.etaMat;
        sv.etaPlus = sv.entering ? sv.etaMat : 1.0;
        sv.sgn = sv.etaMat >= 1.0 ? -1.0 : 1.0;

        probeOrigin = offsetRayOrigin(hit.point, hit.pError, hit.ng, ls.wi);
        remaining -= hit.t;
    }

    if (m == 0) return out;

    // 2. Newton–Raphson yarı-vektör manifold yürüyüşü.
    double C[2 * kMaxChain];
    double J[2 * kMaxChain][2 * kMaxChain];
    bool converged = false;

    for (int iter = 0; iter < kMaxNewtonIters; ++iter) {
        if (!buildManifoldSystem(chain, m, p0, pLight, omegaL, isDirectional, C, J)) return out;
        double maxC = 0.0;
        double normC = 0.0;
        for (int i = 0; i < 2 * m; ++i) {
            maxC = std::max(maxC, std::abs(C[i]));
            normC += C[i] * C[i];
        }
        if (maxC < 1e-5) {
            converged = true;
            break;
        }

        double rhs[2 * kMaxChain][2]{};
        for (int i = 0; i < 2 * m; ++i) rhs[i][0] = -C[i];
        double absDet = 0.0;
        if (!solveLinearSystem(2 * m, J, rhs, 1, absDet)) return out;

        // Adım büyüklüğünü yerel komşu mesafesiyle sınırla (sıyırma açısında patlamasın).
        double stepScale = 1.0;
        for (int i = 0; i < m; ++i) {
            const double du = rhs[2 * i + 0][0];
            const double dv = rhs[2 * i + 1][0];
            const double stepLen = std::hypot(du, dv);
            const Vec3d& pPrev = (i == 0) ? p0 : chain[static_cast<size_t>(i - 1)].p;
            double minNeighbor = (pPrev - chain[static_cast<size_t>(i)].p).length();
            if (!isDirectional || i + 1 < m) {
                const Vec3d& pNext = (i + 1 == m) ? pLight : chain[static_cast<size_t>(i + 1)].p;
                minNeighbor = std::min(minNeighbor, (pNext - chain[static_cast<size_t>(i)].p).length());
            }
            const double cap = std::max(0.05, 0.5 * minNeighbor);
            if (stepLen > cap) stepScale = std::min(stepScale, cap / stepLen);
        }

        bool accepted = false;
        double beta = stepScale;
        for (int lsTry = 0; lsTry < 5; ++lsTry) {
            std::array<SpecVertex, kMaxChain> cand = chain;
            bool projOk = true;
            for (int i = 0; i < m; ++i) {
                const Vec3d& prevP = (i == 0) ? p0 : cand[static_cast<size_t>(i - 1)].p;
                const Vec3d prop = chain[static_cast<size_t>(i)].p +
                                   chain[static_cast<size_t>(i)].s * (beta * rhs[2 * i + 0][0]) +
                                   chain[static_cast<size_t>(i)].t * (beta * rhs[2 * i + 1][0]);
                if (!projectOntoSurface(scene, chain[static_cast<size_t>(i)], prevP, prop, rayTime,
                                        cand[static_cast<size_t>(i)])) {
                    projOk = false;
                    break;
                }
            }
            if (projOk) {
                double Cnew[2 * kMaxChain];
                double Jnew[2 * kMaxChain][2 * kMaxChain];
                if (buildManifoldSystem(cand, m, p0, pLight, omegaL, isDirectional, Cnew, Jnew)) {
                    double normNew = 0.0;
                    for (int i = 0; i < 2 * m; ++i) normNew += Cnew[i] * Cnew[i];
                    if (normNew < normC || lsTry == 4) {
                        chain = cand;
                        accepted = true;
                        break;
                    }
                }
            }
            beta *= 0.5;
        }
        if (!accepted) return out;
    }

    // 3. Yakınsama + K (ışık pertürbasyonu türev matrisi) ile son doğrulama.
    double K[2][2];
    if (!buildManifoldSystem(chain, m, p0, pLight, omegaL, isDirectional, C, J, K)) return out;
    double finalMaxC = 0.0;
    for (int i = 0; i < 2 * m; ++i) finalMaxC = std::max(finalMaxC, std::abs(C[i]));
    if (!converged && finalMaxC > 1e-4) return out;

    // 4. Alıcı BSDF ve segment görünürlüğü + Fresnel + Beer–Lambert kontrolü.
    const Vec3d d0Vec = chain[0].p - p0;
    const double d0 = d0Vec.length();
    if (d0 < 1e-6) return out;
    const Vec3f w0 = (d0Vec * (1.0 / d0)).toFloat();

    const Color3f f0 = x0.material->eval(wo, w0, x0);
    const float cos0 = std::abs(w0.dot(shadingN));
    if (f0.isBlack() || !(cos0 > 0.0f)) return out;

    // İlk segment (x0 → v0)
    if (!segmentClear(scene, x0.point, x0.pError, x0.ng.lengthSquared() > 0.0f ? x0.ng : x0.normal,
                      chain[0].p.toFloat(), rayTime, true, lightIndex)) {
        return out;
    }

    Color3f specT(1.0f);
    for (int i = 0; i < m; ++i) {
        const SpecVertex& vi = chain[static_cast<size_t>(i)];
        const Vec3d& pPrev = (i == 0) ? p0 : chain[static_cast<size_t>(i - 1)].p;
        const Vec3d wMinus = (pPrev - vi.p).normalized();
        const Vec3d wPlus = (isDirectional && i == m - 1)
                                ? omegaL
                                : (((i == m - 1) ? pLight : chain[static_cast<size_t>(i + 1)].p) - vi.p).normalized();

        const double cosIn = wMinus.dot(vi.n);
        const double cosOut = wPlus.dot(vi.n);
        // Kırılma normalin iki farklı tarafında olmalı ve giriş/çıkış yönü tutmalı.
        if (cosIn * cosOut >= 0.0) return out;
        if ((cosIn > 0.0) != vi.entering) return out;

        const float F = fresnelDielectric(static_cast<float>(cosIn), 1.0f, static_cast<float>(vi.etaMat));
        if (F >= 0.9999f) return out; // Tam iç yansıma (TIR)
        specT *= crossingTint(vi.material, vi.si) * (1.0f - F);
        if (specT.isBlack()) return out;

        if (i + 1 < m) {
            const SpecVertex& vn = chain[static_cast<size_t>(i + 1)];
            if (!segmentClear(scene, vi.p.toFloat(), vi.pError, vi.ng.toFloat(),
                              vn.p.toFloat(), rayTime, false, lightIndex)) {
                return out;
            }
            if (vi.entering) {
                if (const Medium* med = vi.material->interiorMedium()) {
                    const float segDist = static_cast<float>((vn.p - vi.p).length());
                    specT *= expNegColor(med->sigmaT(), segDist);
                }
            }
        }
    }

    // Son segment (v_{m-1} → ışık)
    const SpecVertex& vLast = chain[static_cast<size_t>(m - 1)];
    const Vec3f wLast = isDirectional ? ls.wi : (pLight - vLast.p).normalized().toFloat();
    if (isDirectional) {
        const Vec3f org = offsetRayOrigin(vLast.p.toFloat(), vLast.pError, vLast.ng.toFloat(), wLast);
        Ray r(org, wLast, 0.0f, 1e30f);
        r.time = rayTime;
        r.visibilityMask = VisShadow;
        if (scene.intersectAny(r)) return out;
    } else {
        if (!segmentClear(scene, vLast.p.toFloat(), vLast.pError, vLast.ng.toFloat(),
                          pLight.toFloat(), rayTime, true, lightIndex)) {
            return out;
        }
    }

    // 5. Genelleştirilmiş geometrik Jacobian: J · T = [0; ...; -K] → |det(∂ω0 / ∂q)|.
    double rhsJ[2 * kMaxChain][2]{};
    rhsJ[2 * (m - 1) + 0][0] = -K[0][0];
    rhsJ[2 * (m - 1) + 0][1] = -K[0][1];
    rhsJ[2 * (m - 1) + 1][0] = -K[1][0];
    rhsJ[2 * (m - 1) + 1][1] = -K[1][1];

    double absDetJ = 0.0;
    if (!solveLinearSystem(2 * m, J, rhsJ, 2, absDetJ)) return out;
    if (absDetJ < 1e-12) return out;

    const double detT1 = std::abs(rhsJ[0][0] * rhsJ[1][1] - rhsJ[0][1] * rhsJ[1][0]);
    const double cosSpec0 = std::abs(Vec3d(w0).dot(chain[0].n));
    const double geomFactor = (cosSpec0 / (d0 * d0)) * detT1;
    if (!std::isfinite(geomFactor) || geomFactor <= 0.0) return out;

    Color3f contrib;
    if (isDirectional) {
        contrib = f0 * ls.Li * specT * static_cast<float>(static_cast<double>(cos0) * geomFactor);
    } else if (isDelta) {
        const Color3f intensity = ls.Li * (ls.distance * ls.distance);
        contrib = f0 * intensity * specT * static_cast<float>(static_cast<double>(cos0) * geomFactor);
    } else {
        const float cosStraight = std::abs(ls.wi.dot(ls.lightNormal));
        const float pdfArea = ls.pdf * cosStraight / (ls.distance * ls.distance);
        const float cosRefract = ls.twoSided ? std::abs(wLast.dot(ls.lightNormal))
                                             : std::max(0.0f, (-wLast).dot(ls.lightNormal));
        if (!(pdfArea > 1e-12f) || !(cosRefract > 1e-6f)) return out;
        const double factor = static_cast<double>(cos0) * geomFactor *
                              (static_cast<double>(cosRefract) / static_cast<double>(pdfArea));
        contrib = f0 * ls.Li * specT * static_cast<float>(factor);
    }

    if (!contrib.isFinite() || contrib.isBlack()) return out;
    out.contribution = contrib;
    out.wi = w0;
    out.valid = true;
    return out;
}

} // namespace photon

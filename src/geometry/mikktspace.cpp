// mikktspace.cpp — MikkTSpace açı ağırlıklı, el yönü (handedness) korumalı teğet hesabı (F7.7).
// Her üçgenin UV türevinden birim teğet ve el yönü (w = ±1) çıkarılır; ortak köşelerde
// aynı el yönüne sahip yüzlerin teğetleri iç köşe açısıyla ağırlıklandırılarak toplanır
// (üçgenleme yönüne duyarsız pürüzsüz teğetler), ardından Gram–Schmidt ile dikleştirilir.
#include "geometry/mikktspace.h"
#include "core/math/frame.h"

#include <algorithm>
#include <cmath>

namespace photon {

namespace {

float safeAngle(const Vec3f& a, const Vec3f& b) {
    const float la = a.lengthSquared();
    const float lb = b.lengthSquared();
    if (la <= 1e-24f || lb <= 1e-24f) return 0.0f;
    const float c = std::clamp(a.dot(b) / std::sqrt(la * lb), -1.0f, 1.0f);
    return std::acos(c);
}

Vec4f fallbackTangent(const Vec3f& n) {
    const Frame f(n.lengthSquared() > 1e-12f ? n.normalized() : Vec3f(0.0f, 1.0f, 0.0f));
    return Vec4f(f.s.x, f.s.y, f.s.z, 1.0f);
}

} // namespace

std::vector<Vec4f> computeMikkTSpaceTangents(const std::vector<Vec3f>& positions,
                                             const std::vector<Vec3f>& normals,
                                             const std::vector<Vec2f>& uvs,
                                             const std::vector<uint32_t>& indices) {
    const size_t nVerts = positions.size();
    std::vector<Vec4f> out(nVerts, Vec4f(1.0f, 0.0f, 0.0f, 1.0f));
    if (nVerts == 0 || indices.size() < 3) return out;

    const bool hasNormals = normals.size() == nVerts;
    const bool hasUvs = uvs.size() == nVerts;

    // Köşe normalleri yoksa alan ağırlıklı yüz normallerinden türet.
    std::vector<Vec3f> calcNormals;
    const std::vector<Vec3f>* nrmPtr = &normals;
    if (!hasNormals) {
        calcNormals.assign(nVerts, Vec3f(0.0f));
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            const uint32_t i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
            if (i0 >= nVerts || i1 >= nVerts || i2 >= nVerts) continue;
            const Vec3f fn = (positions[i1] - positions[i0]).cross(positions[i2] - positions[i0]);
            calcNormals[i0] += fn;
            calcNormals[i1] += fn;
            calcNormals[i2] += fn;
        }
        for (Vec3f& n : calcNormals) {
            n = n.lengthSquared() > 1e-12f ? n.normalized() : Vec3f(0.0f, 1.0f, 0.0f);
        }
        nrmPtr = &calcNormals;
    }

    if (!hasUvs) {
        for (size_t i = 0; i < nVerts; ++i) out[i] = fallbackTangent((*nrmPtr)[i]);
        return out;
    }

    // Aynalanmış UV dikişlerinin birbirini iptal etmemesi için pozitif ve negatif el yönlü
    // birikimler ayrı tutulur; baskın ağırlıklı yön köşenin teğetini belirler.
    struct Accum {
        Vec3f tPos{0.0f}, bPos{0.0f};
        float wPos = 0.0f;
        Vec3f tNeg{0.0f}, bNeg{0.0f};
        float wNeg = 0.0f;
    };
    std::vector<Accum> accum(nVerts);

    const size_t nTris = indices.size() / 3;
    for (size_t tri = 0; tri < nTris; ++tri) {
        const uint32_t idx[3] = {indices[tri * 3], indices[tri * 3 + 1], indices[tri * 3 + 2]};
        if (idx[0] >= nVerts || idx[1] >= nVerts || idx[2] >= nVerts) continue;

        const Vec3f& p0 = positions[idx[0]];
        const Vec3f& p1 = positions[idx[1]];
        const Vec3f& p2 = positions[idx[2]];
        const Vec3f e1 = p1 - p0;
        const Vec3f e2 = p2 - p0;

        const Vec2f d1 = uvs[idx[1]] - uvs[idx[0]];
        const Vec2f d2 = uvs[idx[2]] - uvs[idx[0]];
        const float det = d1.x * d2.y - d2.x * d1.y;
        if (std::abs(det) <= 1e-14f) continue;

        const float invDet = 1.0f / det;
        Vec3f faceT = (e1 * d2.y - e2 * d1.y) * invDet;
        Vec3f faceB = (e2 * d1.x - e1 * d2.x) * invDet;
        const float lenT2 = faceT.lengthSquared();
        const float lenB2 = faceB.lengthSquared();
        if (lenT2 <= 1e-24f || lenB2 <= 1e-24f) continue;
        faceT = faceT / std::sqrt(lenT2);
        faceB = faceB / std::sqrt(lenB2);

        // Üçgenin her köşesindeki iç açı (MikkTSpace açı ağırlığı).
        const float angles[3] = {
            safeAngle(p1 - p0, p2 - p0),
            safeAngle(p2 - p1, p0 - p1),
            safeAngle(p0 - p2, p1 - p2),
        };

        for (int c = 0; c < 3; ++c) {
            const uint32_t vi = idx[c];
            const float w = angles[c];
            if (!(w > 0.0f)) continue;
            const Vec3f& N = (*nrmPtr)[vi];
            // Köşe normaline izdüşürülmüş yüz teğeti (Mikkelsen §3.3).
            Vec3f projT = faceT - N * faceT.dot(N);
            const float ptLen2 = projT.lengthSquared();
            if (ptLen2 <= 1e-16f) continue;
            projT = projT / std::sqrt(ptLen2);

            Vec3f projB = faceB - N * faceB.dot(N);
            const float pbLen2 = projB.lengthSquared();
            projB = pbLen2 > 1e-16f ? (projB / std::sqrt(pbLen2)) : N.cross(projT);

            const float sign = (N.cross(projT).dot(projB) < 0.0f) ? -1.0f : 1.0f;
            Accum& a = accum[vi];
            if (sign >= 0.0f) {
                a.tPos += projT * w;
                a.bPos += projB * w;
                a.wPos += w;
            } else {
                a.tNeg += projT * w;
                a.bNeg += projB * w;
                a.wNeg += w;
            }
        }
    }

    for (size_t i = 0; i < nVerts; ++i) {
        Vec3f N = (*nrmPtr)[i];
        if (N.lengthSquared() <= 1e-12f) {
            out[i] = Vec4f(1.0f, 0.0f, 0.0f, 1.0f);
            continue;
        }
        N = N.normalized();
        const Accum& a = accum[i];
        const bool usePos = a.wPos >= a.wNeg;
        const Vec3f rawT = usePos ? a.tPos : a.tNeg;
        const Vec3f rawB = usePos ? a.bPos : a.bNeg;
        Vec3f T = rawT - N * rawT.dot(N);
        const float len2 = T.lengthSquared();
        if (len2 <= 1e-12f) {
            out[i] = fallbackTangent(N);
            continue;
        }
        T = T / std::sqrt(len2);
        // rawB = ∂P/∂v; motorda v görüntüde aşağı artar, bitangent ise yukarı bakar (OpenGL yeşili).
        const float w = (N.cross(T).dot(rawB) < 0.0f) ? 1.0f : -1.0f;
        out[i] = Vec4f(T.x, T.y, T.z, w);
    }
    return out;
}

} // namespace photon

// material_preview.cpp — Önizleme stüdyosu, önizleme nesneleri ve adım adım render.
#include "app/material_preview.h"

#include "core/color/transfer.h"
#include "core/math/constants.h"
#include "engine/denoiser.h"
#include "engine/renderer.h"
#include "geometry/displacement.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/sphere.h"
#include "geometry/uv_projection.h"
#include "materials/disney.h"
#include "scene/primitives.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <functional>

namespace photon {

namespace {

struct Verts {
    std::vector<Vec3f> p, n;
    std::vector<Vec2f> uv;
    std::vector<uint32_t> idx;
    /// (nu+1) × (nv+1) nokta; f(u, v) konumu, normali ve UV'yi verir. Yüzler verilen normale bakar.
    template <typename F>
    void grid(int nu, int nv, F&& f) {
        const auto base = static_cast<uint32_t>(p.size());
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) {
                Vec3f a, b;
                Vec2f t;
                f(static_cast<float>(i) / static_cast<float>(nu), static_cast<float>(j) / static_cast<float>(nv), a, b, t);
                p.push_back(a);
                n.push_back(b);
                uv.push_back(t);
            }
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const uint32_t a = base + static_cast<uint32_t>(j * (nu + 1) + i), b = a + 1, c = a + static_cast<uint32_t>(nu + 1), d = c + 1;
                const Vec3f face = (p[d] - p[a]).cross(p[c] - p[b]);
                const bool flip = face.dot(n[a] + n[b] + n[c] + n[d]) < 0.0f;
                const uint32_t quad[6] = {a, b, d, a, d, c}, back[6] = {a, d, b, a, c, d};
                for (const uint32_t k : flip ? back : quad) idx.push_back(k);
            }
    }
    std::shared_ptr<TriangleMesh> mesh(const Material* m) { return std::make_shared<TriangleMesh>(std::move(p), std::move(n), std::move(uv), std::move(idx), m); }
};

/// Yarıçap–yükseklik eğrisinin döndürülmesi. Doku, küre çevresinde dört kez döner ve her yerde kare kalır.
void lathe(Verts& out, const std::vector<Vec2f>& profile, int around, float& run) {
    constexpr float kRepeat = 4.0f, kRadius = 0.92f;
    std::vector<float> at{run};
    for (size_t i = 1; i < profile.size(); ++i) at.push_back(at.back() + (profile[i] - profile[i - 1]).length() * kRepeat / (TWO_PI * kRadius));
    const int segments = static_cast<int>(profile.size()) - 1;
    out.grid(around, segments, [&](float u, float v, Vec3f& p, Vec3f& n, Vec2f& t) {
        const auto k = static_cast<size_t>(std::lround(v * static_cast<float>(segments)));
        const Vec2f a = profile[k > 0 ? k - 1 : 0], b = profile[std::min(k + 1, profile.size() - 1)];
        const Vec2f d = b - a; // profil aşağıdan yukarı: dış normal (dy, −dr)
        const float phi = TWO_PI * u, c = std::cos(phi), s = -std::sin(phi);
        p = Vec3f(profile[k].x * c, profile[k].y, profile[k].x * s);
        n = Vec3f(d.y * c, -d.x, d.y * s).normalized();
        t = Vec2f(u * kRepeat, -at[k]); // v aşağı artar
    });
    run = at.back();
}

/// @p first'ten sonraki köşelere küresel UV: doku yatayda dört kez döner, merkezden bakışla yapışır. Dikişte ve
/// kutuplarda köşe çoğaltılır (tekrar tam sayı olduğu için dikiş görünmez).
void sphericalUv(Verts& v, size_t firstVertex, size_t firstIndex, const Vec3f& center) {
    constexpr float kRepeat = 4.0f;
    auto polar = [&](const Vec3f& p, bool& pole) {
        const Vec3f d = (p - center).normalized();
        pole = d.x * d.x + d.z * d.z < 1e-7f;
        return Vec2f((std::atan2(-d.z, d.x) / TWO_PI + 0.75f) * kRepeat, std::acos(std::clamp(d.y, -1.0f, 1.0f)) / PI * kRepeat * 0.5f);
    };
    for (size_t i = firstVertex; i < v.p.size(); ++i) {
        bool pole = false;
        v.uv[i] = polar(v.p[i], pole);
    }
    for (size_t t = firstIndex; t + 2 < v.idx.size(); t += 3) {
        Vec2f uv[3];
        bool pole[3];
        for (size_t k = 0; k < 3; ++k) uv[k] = polar(v.p[v.idx[t + k]], pole[k]);
        const Vec2f was[3] = {uv[0], uv[1], uv[2]};
        float hi = -1e9f;
        for (size_t k = 0; k < 3; ++k)
            if (!pole[k]) hi = std::max(hi, uv[k].x);
        float sum = 0.0f, n = 0.0f;
        for (size_t k = 0; k < 3; ++k)
            if (!pole[k]) {
                if (hi - uv[k].x > kRepeat * 0.5f) uv[k].x += kRepeat;
                sum += uv[k].x, n += 1.0f;
            }
        for (size_t k = 0; k < 3; ++k) {
            if (pole[k] && n > 0.0f) uv[k].x = sum / n;
            if (uv[k].x == was[k].x) continue;
            const uint32_t from = v.idx[t + k];
            v.idx[t + k] = static_cast<uint32_t>(v.p.size());
            v.p.push_back(Vec3f(v.p[from]));
            v.n.push_back(Vec3f(v.n[from]));
            v.uv.push_back(uv[k]);
        }
    }
}

/// Test objesi: bir yanı açık kalın kabuk (açıklığın çevresinde bilezik ve ince oluk), içinde çekirdek küre, altında
/// kademeli kaide. Büyük eğri yüzey, yuvarlatılmış kenar, içbükey iç yüzey, dar yarık ve düz halka bir arada: kaplama,
/// metal, cam, kumaş ve SSS'in hepsi bir bakışta okunur. Kabuk, çekirdek ve kaide kapalı hacimlerdir (cam doğru kırılır).
void testerMesh(Verts& v) {
    constexpr float R = 0.92f, kInner = 0.775f, kCore = 0.60f, kOpen = 37.0f;
    const Vec3f center(0.0f, 1.075f, 0.0f);
    float run = 0.0f;
    // Kabuğun kesiti, açıklığın eksenine göre: dış yüzey alttan açıklığa, dudak, iç yüzey geri alta.
    std::vector<Vec2f> shell;
    auto at = [&](float deg, float r) {
        const float a = deg * DEG_TO_RAD;
        shell.emplace_back(std::max(r * std::sin(a), 0.0f), r * std::cos(a));
    };
    auto smooth = [](float t) { return t * t * (3.0f - 2.0f * t); };
    for (int i = 0; i <= 64; ++i) at(180.0f - 124.0f * static_cast<float>(i) / 64.0f, R); // 180° → 56°
    for (int i = 1; i <= 8; ++i) at(56.0f - 1.6f * static_cast<float>(i) / 8.0f, R - 0.026f * smooth(static_cast<float>(i) / 8.0f)); // oluk
    for (int i = 1; i <= 3; ++i) at(54.4f - 1.2f * static_cast<float>(i) / 3.0f, R - 0.026f);
    for (int i = 1; i <= 8; ++i) at(53.2f - 1.8f * static_cast<float>(i) / 8.0f, R - 0.026f + 0.046f * smooth(static_cast<float>(i) / 8.0f)); // bilezik
    for (int i = 1; i <= 8; ++i) at(51.4f - 11.4f * static_cast<float>(i) / 8.0f, R + 0.02f);
    // Dudak: iki yuvarlak köşe ve arasında düz alın. Köşe yarıçapı 0.03.
    {
        const float a = kOpen * DEG_TO_RAD, round = 0.03f;
        const Vec2f radial(std::sin(a), std::cos(a)), inward(-std::cos(a), std::sin(a)); // dışarı ve açıklığın içine doğru
        const Vec2f o = radial * (R + 0.02f - round) - inward * round, i0 = radial * (kInner + round) - inward * round;
        for (int k = 0; k <= 8; ++k) {
            const float t = PI * 0.5f * static_cast<float>(k) / 8.0f;
            shell.push_back(o + radial * (round * std::cos(t)) + inward * (round * std::sin(t)));
        }
        for (int k = 0; k <= 8; ++k) {
            const float t = PI * 0.5f * static_cast<float>(k) / 8.0f;
            shell.push_back(i0 + inward * (round * std::cos(t)) - radial * (round * std::sin(t)));
        }
    }
    for (int i = 1; i <= 64; ++i) at(kOpen + 3.0f + (177.0f - kOpen) * static_cast<float>(i) / 64.0f, kInner);
    lathe(v, shell, 160, run);
    // Açıklık sağ öne ve biraz yukarı bakar: solda ve ortada kesintisiz yüzey kalır.
    const Vec3f axis = Vec3f(0.66f, 0.42f, 0.62f).normalized(), side = Vec3f(0.0f, 1.0f, 0.0f).cross(axis).normalized(), up = axis.cross(side);
    auto tilt = [&](const Vec3f& q) { return side * q.z + axis * q.y + up * q.x; };
    for (auto& q : v.p) q = tilt(q) + center;
    for (auto& q : v.n) q = tilt(q);
    // Çekirdek.
    std::vector<Vec2f> core;
    for (int i = 0; i <= 64; ++i) {
        const float a = PI * static_cast<float>(i) / 64.0f;
        core.emplace_back(std::max(kCore * std::sin(a), 0.0f), center.y - kCore * std::cos(a));
    }
    lathe(v, core, 128, run);
    sphericalUv(v, 0, 0, center);
    // Kaide: iki basamak ve küreyi tutan yuva (araya 4 binde bir boşluk).
    auto rest = [&](float r) { return center.y - std::sqrt((R + 0.004f) * (R + 0.004f) - r * r); };
    std::vector<Vec2f> base = {{0.0f, 0.0f},     {0.30f, 0.0f},    {0.60f, 0.0f},    {0.70f, 0.0f},    {0.725f, 0.005f}, {0.742f, 0.018f}, {0.75f, 0.038f}, {0.75f, 0.06f},   {0.75f, 0.085f},
                               {0.745f, 0.105f}, {0.73f, 0.119f}, {0.71f, 0.125f},  {0.68f, 0.125f},  {0.63f, 0.125f},  {0.612f, 0.127f},  {0.60f, 0.134f}, {0.594f, 0.146f}, {0.592f, 0.165f}};
    const float lip = rest(0.52f);
    for (const Vec2f& q : {Vec2f(0.590f, lip - 0.03f), Vec2f(0.585f, lip - 0.012f), Vec2f(0.572f, lip - 0.001f), Vec2f(0.555f, lip + 0.002f), Vec2f(0.537f, lip + 0.001f)}) base.push_back(q);
    for (int i = 0; i <= 14; ++i) {
        const float r = 0.52f * (1.0f - static_cast<float>(i) / 14.0f);
        base.emplace_back(r, rest(r));
    }
    lathe(v, base, 128, run);
}

/// Malzemesiz nesne; yer değiştirme uygulanmamış.
std::shared_ptr<TriangleMesh> previewMesh(PreviewShape shape) {
    Verts v;
    switch (shape) {
        case PreviewShape::Tester: testerMesh(v); break;
        case PreviewShape::Model: break;
        case PreviewShape::Ball: {
            // Kaideli küre: düz, keskin ve içbükey yüzeyler tek nesnede; kenar parlaması ve gölge de görünür.
            constexpr float R = 0.92f, cy = 1.10f;
            float run = 0.0f;
            lathe(v, {{0.66f, 0.0f}, {0.72f, 0.02f}, {0.75f, 0.06f}, {0.75f, 0.12f}, {0.73f, 0.155f}, {0.69f, 0.17f}}, 128, run);
            lathe(v, {{0.69f, 0.17f}, {0.56f, 0.175f}, {0.47f, 0.195f}, {0.42f, 0.235f}, {0.40f, 0.29f}}, 128, run);
            const float start = std::asin(0.40f / R);
            std::vector<Vec2f> ball;
            for (int i = 0; i <= 72; ++i) {
                const float a = start + (PI - start) * static_cast<float>(i) / 72.0f; // güney kutbundan açı
                ball.emplace_back(std::max(R * std::sin(a), 0.0f), cy - R * std::cos(a));
            }
            lathe(v, ball, 128, run);
            break;
        }
        case PreviewShape::Sheet:
            // Öne doğru kıvrılan levha: doku düz okunur, kıvrımda yansıma kayar.
            v.grid(96, 64, [](float u, float t, Vec3f& p, Vec3f& n, Vec2f& uv) {
                const float a = (t - 0.5f) * 1.5f, r = 1.5f, w = 2.1f;
                const float lift = 0.05f * std::sin(u * TWO_PI);
                p = Vec3f((u - 0.5f) * w, 1.02f + r * std::sin(a), -0.35f + r * (1.0f - std::cos(a)) * 0.9f + lift);
                n = Vec3f(-0.05f * TWO_PI * std::cos(u * TWO_PI) / w, -std::sin(a) * 0.9f, std::cos(a)).normalized();
                uv = Vec2f(u * 2.0f, (1.0f - t) * 2.0f * 1.5f * r / w);
            });
            break;
        case PreviewShape::Ring:
        case PreviewShape::Cube:
        case PreviewShape::Sphere: {
            const bool ring = shape == PreviewShape::Ring;
            auto src = makePrimitiveMesh(ring ? PrimitiveKind::Torus : shape == PreviewShape::Cube ? PrimitiveKind::Cube : PrimitiveKind::Sphere);
            const float s = ring ? 1.75f : shape == PreviewShape::Cube ? 1.35f : 2.0f;
            v.p = src->positions();
            v.n = src->normals();
            v.uv = src->uvs();
            v.idx = src->indices();
            const float tilt = ring ? 62.0f * DEG_TO_RAD : 0.0f, turn = shape == PreviewShape::Cube ? 32.0f * DEG_TO_RAD : 0.0f;
            auto rot = [&](Vec3f q) {
                q = Vec3f(q.x, q.y * std::cos(tilt) - q.z * std::sin(tilt), q.y * std::sin(tilt) + q.z * std::cos(tilt));
                return Vec3f(q.x * std::cos(turn) + q.z * std::sin(turn), q.y, -q.x * std::sin(turn) + q.z * std::cos(turn));
            };
            float low = 1e9f;
            for (auto& q : v.p) q = rot(q * s), low = std::min(low, q.y);
            for (auto& q : v.p) q.y -= low;
            for (auto& q : v.n) q = rot(q);
            if (ring)
                for (auto& t : v.uv) t = Vec2f(t.x * 6.0f, t.y * 3.0f);
            break;
        }
    }
    return v.mesh(nullptr);
}

} // namespace

PreviewModel makePreviewModel(const SceneNode& root, const std::string& name) {
    PreviewModel out;
    out.name = name;
    struct Part {
        std::shared_ptr<TriangleMesh> mesh;
        Transform world;
        bool uv = false;
    };
    std::vector<Part> parts;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (!n.visible) return;
        std::shared_ptr<TriangleMesh> m = n.mesh;
        Transform world = n.worldTransform();
        if (n.type == SceneNodeType::Sphere && n.sphereRadius > 0.0f) { // çözümsel küre: 1 birimlik hazır küre, tabanı y = 0'da
            m = makePrimitiveMesh(PrimitiveKind::Sphere);
            const float d = n.sphereRadius * 2.0f;
            world = world * Transform::translate(Vec3f(0.0f, -n.sphereRadius, 0.0f)) * Transform::scale(Vec3f(d, d, d));
        }
        if (m && m->numTriangles() > 0) parts.push_back({m, world, hasUsableUvs(*m)});
        for (const auto& c : n.children) walk(*c);
    };
    walk(root);
    if (parts.empty()) return out;
    AABB box = AABB::empty();
    for (const Part& p : parts)
        for (const Vec3f& q : p.mesh->positions()) box.merge(p.world.transformPoint(q));
    const Vec3f mid((box.pMin.x + box.pMax.x) * 0.5f, box.pMin.y, (box.pMin.z + box.pMax.z) * 0.5f);
    float radius = 0.0f; // düşey eksen çevresinde dönerken taşmasın
    for (const Part& p : parts)
        for (const Vec3f& q : p.mesh->positions()) {
            const Vec3f d = p.world.transformPoint(q) - mid;
            radius = std::max(radius, std::sqrt(d.x * d.x + d.z * d.z));
        }
    const float size = std::max((box.pMax.y - box.pMin.y) / 1.95f, radius * 2.0f / 2.2f);
    if (!(size > 0.0f) || !std::isfinite(size)) return out;
    const float s = 1.0f / size;
    // UV'si olanlar ve olmayanlar ayrı birleşir: ikincilere sahne ölçüsünde kutu UV verilir.
    Verts all, bare;
    for (const Part& p : parts) {
        Verts& v = p.uv ? all : bare;
        const auto base = static_cast<uint32_t>(v.p.size());
        const auto& pos = p.mesh->positions();
        const auto& nrm = p.mesh->normals();
        for (size_t i = 0; i < pos.size(); ++i) {
            v.p.push_back((p.world.transformPoint(pos[i]) - mid) * s);
            v.n.push_back(i < nrm.size() ? p.world.transformNormal(nrm[i]).normalized() : Vec3f(0.0f, 1.0f, 0.0f));
            v.uv.push_back(p.uv ? p.mesh->uvs()[i] : Vec2f(0.0f, 0.0f));
        }
        const auto& idx = p.mesh->indices();
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            uint32_t k[3] = {base + idx[t], base + idx[t + 1], base + idx[t + 2]};
            // Aynalanmış parçada sarım yönü döner: normalle aynı yana baksın.
            if ((v.p[k[1]] - v.p[k[0]]).cross(v.p[k[2]] - v.p[k[0]]).dot(v.n[k[0]] + v.n[k[1]] + v.n[k[2]]) < 0.0f) std::swap(k[1], k[2]);
            v.idx.insert(v.idx.end(), {k[0], k[1], k[2]});
        }
    }
    if (!bare.p.empty()) {
        UvProjection box1;
        box1.mode = UvProjection::Mode::Box;
        box1.tile = 1.0f;
        if (const auto m = projectUvs(*bare.mesh(nullptr), box1)) {
            const auto base = static_cast<uint32_t>(all.p.size());
            all.p.insert(all.p.end(), m->positions().begin(), m->positions().end());
            all.n.insert(all.n.end(), m->normals().begin(), m->normals().end());
            all.uv.insert(all.uv.end(), m->uvs().begin(), m->uvs().end());
            for (const uint32_t i : m->indices()) all.idx.push_back(base + i);
        }
    }
    out.height = (box.pMax.y - box.pMin.y) * s;
    out.mesh = all.mesh(nullptr);
    return out;
}

std::shared_ptr<const TriangleMesh> previewObject(const PreviewView& view, const Material& mat) {
    if (view.shape == PreviewShape::Sphere) return nullptr;
    std::shared_ptr<const TriangleMesh> mesh = view.shape == PreviewShape::Model && view.model ? view.model->mesh : nullptr;
    if (!mesh) mesh = previewMesh(view.shape == PreviewShape::Model ? PreviewShape::Tester : view.shape);
    const auto* d = dynamic_cast<const DisneyMaterial*>(&mat);
    if (!d || !d->displacementImage() || d->displacementScale() == 0.0f) return mesh;
    DisplacementParams dp;
    dp.map = d->displacementImage();
    dp.scale = d->displacementScale();
    dp.midlevel = d->displacementMidlevel();
    dp.subdivLevel = std::min(d->displacementSubdivLevel(), 2);
    dp.vectorDisplacement = d->displacementVector();
    dp.tex = d->textureTransform();
    dp.boxMapping = d->textureMapping() == DisneyMaterial::TextureMapping::Box;
    return applyDisplacement(*mesh, dp, nullptr);
}

std::shared_ptr<Scene> makeMaterialStage(const std::shared_ptr<Material>& mat, const PreviewView& view, const std::shared_ptr<const Image>& envImage, std::shared_ptr<const TriangleMesh> mesh) {
    auto scene = std::make_shared<Scene>();
    auto groundMat = std::make_shared<DisneyMaterial>(Color3f(0.2f), 0.0f, 0.85f, 0.2f);
    scene->retainMaterial(mat);
    scene->retainMaterial(groundMat);
    if (view.shape == PreviewShape::Sphere) {
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 1.0f, 0.0f), 1.0f, mat.get()));
    } else {
        if (!mesh) mesh = previewObject(view, *mat);
        scene->addShape(std::make_shared<MeshInstance>(mesh, Transform(), mat.get()));
    }
    const float turn = view.yaw * DEG_TO_RAD, lightTurn = view.light * DEG_TO_RAD - turn;
    auto around = [](const Vec3f& q, float a) { return Vec3f(q.x * std::cos(a) + q.z * std::sin(a), q.y, -q.x * std::sin(a) + q.z * std::cos(a)); };
    {
        // Dikişsiz fon: düz zemin, çeyrek daire, duvar.
        std::vector<Vec3f> v, n;
        std::vector<uint32_t> idx;
        constexpr float kHalf = 14.0f, kBack = -3.4f, kSweep = 2.6f;
        auto row = [&](float z, float y, float ny, float nz) {
            const auto base = static_cast<uint32_t>(v.size());
            for (const float x : {-kHalf, kHalf}) {
                v.push_back(around(Vec3f(x, y, z), -turn)); // fon kameranın karşısında kalır
                n.push_back(around(Vec3f(0.0f, ny, nz), -turn));
            }
            if (base >= 2) idx.insert(idx.end(), {base - 2, base - 1, base + 1, base - 2, base + 1, base});
        };
        row(9.0f, 0.0f, 1.0f, 0.0f);
        for (int k = 0; k <= 16; ++k) {
            const float a = PI * 0.5f * static_cast<float>(k) / 16.0f;
            row(kBack + kSweep * (1.0f - std::sin(a)), kSweep * (1.0f - std::cos(a)), std::cos(a), std::sin(a));
        }
        row(kBack, 9.0f, 0.0f, 1.0f);
        scene->addShape(std::make_shared<TriangleMesh>(std::move(v), std::move(n), std::vector<Vec2f>{}, std::move(idx), groundMat.get()));
    }
    auto softbox = [&](const Vec3f& at, float w, float h, float power) {
        LightDesc l;
        l.type = LightDesc::Type::Area;
        l.position = around(at, lightTurn);
        l.target = Vec3f(0.0f, 1.0f, 0.0f);
        l.width = w;
        l.height = h;
        l.intensity = power;
        return l;
    };
    for (auto& l : buildLights({softbox(Vec3f(-3.4f, 4.6f, 3.4f), 2.6f, 2.6f, 7.0f), softbox(Vec3f(3.6f, 2.0f, -1.2f), 0.7f, 3.4f, 7.0f)})) scene->addLight(std::move(l));
    std::shared_ptr<const Image> env = envImage;
    if (!env) env = makeProceduralSky(Color3f(0.8f, 0.82f, 0.9f), Color3f(0.5f));
    scene->setEnvironment(std::make_shared<EnvironmentLight>(env, 0.8f - lightTurn, 1.0f));
    scene->buildAccelerator();
    return scene;
}

CameraParams materialStageCamera(const PreviewView& view) {
    CameraParams cam;
    const float y = view.shape == PreviewShape::Cube ? 0.68f : view.shape == PreviewShape::Model && view.model ? view.model->height * 0.5f : 0.97f;
    cam.target = Vec3f(0.0f, y, 0.0f);
    cam.fovDeg = 25.5f;
    const float dist = 5.456f / std::clamp(view.zoom, 0.4f, 8.0f), a = std::clamp(8.22f + view.pitch, -6.0f, 75.0f) * DEG_TO_RAD, t = -view.yaw * DEG_TO_RAD;
    cam.eye = cam.target + Vec3f(std::sin(t) * std::cos(a), std::sin(a), std::cos(t) * std::cos(a)) * dist;
    cam.eye.y = std::max(cam.eye.y, 0.03f); // zeminin altına inmesin
    return cam;
}

void StudioPreview::start(const std::string& studioHdr, EnvironmentCache* cache) {
    if (m_thread.joinable()) return;
    m_studioHdr = studioHdr;
    m_envCache = cache;
    m_quit = false;
    m_thread = std::thread([this] { threadMain(); });
}

void StudioPreview::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_hasNext = false;
    }
    m_cancel = true;
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void StudioPreview::request(std::shared_ptr<Material> material, const PreviewView& view, int size, int spp) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_next = {std::move(material), view, std::clamp(size, 64, 1024), std::max(spp, 2)};
        m_hasNext = true;
        // Kilit altında: iş parçacığı isteği aldıktan sonra gelen bir iptal yeni render'ı yarıda bırakırdı.
        m_progress = 0.0f;
        m_cancel = true;
    }
    m_cv.notify_one();
}

bool StudioPreview::upload() {
    std::vector<uint8_t> px;
    int w = 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_pixNew) return false;
        px.swap(m_pixels);
        w = m_pixW;
        m_pixNew = false;
    }
    if (!m_tex) {
        glGenTextures(1, &m_tex);
        glBindTexture(GL_TEXTURE_2D, m_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_texW = 0;
    }
    glBindTexture(GL_TEXTURE_2D, m_tex);
    if (m_texW == w) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, w, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, w, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    m_texW = w;
    return true;
}

void StudioPreview::clearTexture() {
    if (m_tex) glDeleteTextures(1, &m_tex);
    m_tex = 0;
    m_texW = 0;
}

void StudioPreview::threadMain() {
    while (true) {
        Request r;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            m_cv.wait(lk, [&] { return m_quit || m_hasNext; });
            if (m_quit) return;
            r = std::move(m_next);
            m_hasNext = false;
            m_cancel = false;
        }
        try {
            render(r);
        } catch (const std::exception&) {
            m_progress = 1.0f;
        }
    }
}

void StudioPreview::render(const Request& r) {
    std::shared_ptr<const Image> env;
    if (!m_studioHdr.empty() && m_envCache) env = m_envCache->get(m_studioHdr);
    {
        std::vector<float> key;
        std::shared_ptr<const Image> disp;
        if (const auto* d = dynamic_cast<const DisneyMaterial*>(r.material.get()); d && d->displacementImage() && d->displacementScale() != 0.0f) {
            disp = d->displacementImage();
            const TextureMatrix t = d->textureTransform();
            key = {d->displacementScale(), d->displacementMidlevel(), static_cast<float>(d->displacementSubdivLevel()), d->displacementVector() ? 1.0f : 0.0f,
                   d->textureMapping() == DisneyMaterial::TextureMapping::Box ? 1.0f : 0.0f, t.m00, t.m01, t.m10, t.m11, t.tx, t.ty};
        }
        auto& o = m_object;
        if (!o.mesh || o.shape != r.view.shape || o.model != r.view.model || o.displacement != disp || o.key != key)
            o = {r.view.shape, r.view.model, disp, key, previewObject(r.view, *r.material)};
    }
    const std::shared_ptr<Scene> scene = makeMaterialStage(r.material, r.view, env, m_object.mesh);
    const auto camera = makeCamera(materialStageCamera(r.view), 1.0f);
    RenderSettings rs;
    rs.width = rs.height = r.size;
    rs.samplesPerPixel = r.spp;
    rs.maxBounces = 10;
    rs.numThreads = std::max(2, static_cast<int>(std::thread::hardware_concurrency()) * 3 / 4); // atölye odaktayken viewport durur; arayüze yer kalsın
    Renderer renderer;
    Denoiser denoiser;
    Film film(r.size, r.size);
    AovFilms aovs;
    aovs.resize(r.size, r.size);
    int done = 0, batch = 2;
    while (done < r.spp) {
        const int count = std::min(batch, r.spp - done);
        // İlk parti her zaman biter: sürüklerken de görüntü akar. Sonrası yeni istek gelince bırakılır.
        const SampleBatchResult res = renderer.renderSamples(*scene, *camera, rs, film, done, count, done == 0 ? nullptr : &m_cancel, &aovs);
        if (!res.completed) return;
        done += count;
        batch = std::min(batch * 2, 32);
        Image img = film.resolve();
        const Image albedo = aovs.albedo.resolve(), normal = aovs.normal.resolve();
        denoiser.run(img, &albedo, &normal, Denoiser::Quality::Balanced);
        std::vector<uint8_t> px(static_cast<size_t>(r.size) * static_cast<size_t>(r.size) * 4);
        for (int y = 0; y < r.size; ++y)
            for (int x = 0; x < r.size; ++x) {
                const Color3f d = toneMap(img.getPixel(x, y), ToneMapOperator::PBRNeutral, 0.0f);
                const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(r.size) + static_cast<size_t>(x)) * 4;
                px[i] = quantizeUnorm8(d.r, tpdfDither(x, y, 0));
                px[i + 1] = quantizeUnorm8(d.g, tpdfDither(x, y, 1));
                px[i + 2] = quantizeUnorm8(d.b, tpdfDither(x, y, 2));
                px[i + 3] = 255;
            }
        std::lock_guard<std::mutex> lk(m_mutex);
        m_pixels = std::move(px);
        m_pixW = r.size;
        m_pixNew = true;
        if (m_hasNext) return;
        m_progress = static_cast<float>(done) / static_cast<float>(r.spp);
    }
}

} // namespace photon

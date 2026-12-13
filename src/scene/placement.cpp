// placement.cpp — Yerleştirme ve boyutlandırma yardımcılarının uygulaması. Dönüşümler dünya
// uzayında kurulur ve düğümün ebeveynine göre yerel dönüşüme çevrilir; böylece grup içindeki
// (dönmüş / ölçeklenmiş ebeveynli) düğümlerde de sonuç dünya eksenlerine göredir.
#include "scene/placement.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <unordered_map>
#include <vector>

namespace photon {

namespace {

bool validBox(const AABB& b) { return b.pMin.x <= b.pMax.x && b.pMin.y <= b.pMax.y && b.pMin.z <= b.pMax.z; }

float maxDim(const AABB& b) {
    const Vec3f d = b.diagonal();
    return std::max({d.x, d.y, d.z});
}

/// Düğüme dünya uzayında @p world dönüşümünü soldan uygular.
void applyWorld(SceneNode& node, const Transform& world) {
    const Mat4f newWorld = world.matrix() * node.worldTransform().matrix();
    const Mat4f parentInv = node.parent ? node.parent->worldTransform().inverseMatrix() : Transform().matrix();
    node.localTransform = Transform(parentInv * newWorld);
}

} // namespace

Vec3f placementShift(ImportPlacement placement, const AABB& model, const AABB& scene) {
    if (!validBox(model) || placement == ImportPlacement::Original) return Vec3f(0.0f);
    const Vec3f c = model.centroid();
    Vec3f shift(0.0f, -model.pMin.y, 0.0f);
    if (!validBox(scene)) {
        // Boş sahne: model sahnenin ortasına gelir.
        shift.x = -c.x;
        shift.z = -c.z;
        return shift;
    }
    if (placement == ImportPlacement::Beside) {
        // Var olan içeriğin +X yanına, derinlikte ortalı; aralık iki tarafın büyüğünün %15'i.
        const float gap = 0.15f * std::max(maxDim(model), maxDim(scene));
        shift.x = scene.pMax.x + gap - model.pMin.x;
        shift.z = scene.centroid().z - c.z;
    }
    return shift;
}

UnitSuggestion suggestUnitFix(float modelSize, float referenceSize) {
    UnitSuggestion none;
    if (!(modelSize > 0.0f) || !std::isfinite(modelSize)) return none;
    // Makul aralık: sahnedeki tipik nesnenin 1/20'si – 20 katı; sahne boşsa 5 cm – 5 m, hedef
    // 30 cm (ürün ölçeği: iki birim de aralığa düşüyorsa CAD'de yaygın olan küçük birim seçilir,
    // ör. 150 birim → 150 mm; 150 cm değil).
    float lo = 0.05f, hi = 5.0f, target = 0.3f;
    if (referenceSize > 0.0f) {
        lo = referenceSize / 20.0f;
        hi = referenceSize * 20.0f;
        target = referenceSize;
    }
    if (modelSize >= lo && modelSize <= hi) return none;

    struct Candidate { float factor; const char* text; };
    static const Candidate kCandidates[] = {
        {0.001f, "milimetre → metre (×0.001)"},   {0.01f, "santimetre → metre (×0.01)"},
        {0.0254f, "inç → metre (×0.0254)"},       {0.1f, "×0.1"},
        {10.0f, "×10"},                           {39.3701f, "metre → inç (×39.37)"},
        {100.0f, "metre → santimetre (×100)"},    {1000.0f, "metre → milimetre (×1000)"},
    };
    UnitSuggestion best;
    float bestErr = std::abs(std::log(modelSize / target));
    for (const Candidate& c : kCandidates) {
        const float scaled = modelSize * c.factor;
        if (scaled < lo || scaled > hi) continue;
        const float err = std::abs(std::log(scaled / target));
        if (err < bestErr) {
            bestErr = err;
            best.factor = c.factor;
            best.description = c.text;
        }
    }
    return best;
}

void scaleNodeAboutBase(SceneNode& node, float factor) {
    if (!(factor > 0.0f) || !std::isfinite(factor) || factor == 1.0f) return;
    const AABB box = SceneGraph::nodeWorldBounds(node);
    if (!validBox(box)) return;
    const Vec3f c = box.centroid();
    const Vec3f pivot(c.x, box.pMin.y, c.z);
    applyWorld(node, Transform::translate(pivot) * Transform::scale(Vec3f(factor)) * Transform::translate(-pivot));
}

bool setNodeDimension(SceneNode& node, int axis, float size) {
    const AABB box = SceneGraph::nodeWorldBounds(node);
    if (!validBox(box) || axis < 0 || axis > 2 || !(size > 0.0f)) return false;
    const float current = box.diagonal()[axis];
    if (!(current > 1e-9f)) return false;
    scaleNodeAboutBase(node, size / current);
    return true;
}

void rotateNodeAboutCenter(SceneNode& node, int axis, float degrees) {
    const AABB before = SceneGraph::nodeWorldBounds(node);
    if (!validBox(before)) return;
    const Vec3f c = before.centroid();
    const float rad = degrees * (PI / 180.0f);
    const Transform rot = axis == 0 ? Transform::rotateX(rad) : axis == 2 ? Transform::rotateZ(rad) : Transform::rotateY(rad);
    applyWorld(node, Transform::translate(c) * rot * Transform::translate(-c));
    // Taban eski yüksekliğinde kalsın (zemine oturan model döndükten sonra da zeminde).
    const AABB after = SceneGraph::nodeWorldBounds(node);
    if (validBox(after)) applyWorld(node, Transform::translate(Vec3f(0.0f, before.pMin.y - after.pMin.y, 0.0f)));
}

Vec3f surfaceSnapShift(const AABB& box, const Vec3f& point, const Vec3f& normal) {
    if (!validBox(box)) return Vec3f(0.0f);
    const float len = normal.length();
    const Vec3f n = len > 1e-6f ? normal / len : Vec3f(0.0f, 1.0f, 0.0f);
    const Vec3f half = box.diagonal() * 0.5f;
    // Kutunun n yönündeki destek uzaklığı (merkezden yüzeye değen noktaya).
    const float support = std::abs(n.x) * half.x + std::abs(n.y) * half.y + std::abs(n.z) * half.z;
    return point + n * support - box.centroid();
}

Vec3f nodePivotWorld(const SceneNode& node, PivotMode mode) {
    const Mat4f w = node.worldTransform().matrix();
    const auto toWorld = [&w](const Vec3f& p) {
        const Vec4f q = w * Vec4f(p.x, p.y, p.z, 1.0f);
        return Vec3f(q.x, q.y, q.z);
    };
    if (node.hasPivot) return toWorld(node.pivot);
    const AABB box = SceneGraph::nodeWorldBounds(node);
    if (mode == PivotMode::Origin || !validBox(box)) return toWorld(Vec3f(0.0f));
    const Vec3f c = box.centroid();
    return mode == PivotMode::Base ? Vec3f(c.x, box.pMin.y, c.z) : c;
}

void setNodePivotWorld(SceneNode& node, const Vec3f& worldPoint) {
    const Vec4f q = node.worldTransform().inverseMatrix() * Vec4f(worldPoint.x, worldPoint.y, worldPoint.z, 1.0f);
    node.pivot = Vec3f(q.x, q.y, q.z);
    node.hasPivot = true;
}

size_t transferMaterialsByName(const SceneNode& from, SceneNode& to) {
    std::unordered_map<std::string, std::vector<std::shared_ptr<Material>>> mats;
    std::function<void(const SceneNode&)> collect = [&](const SceneNode& n) {
        if (n.mesh || n.type == SceneNodeType::Sphere) mats[n.name].push_back(n.material);
        for (const auto& c : n.children) collect(*c);
    };
    collect(from);
    std::unordered_map<std::string, size_t> used;
    size_t kept = 0;
    std::function<void(SceneNode&)> apply = [&](SceneNode& n) {
        if (n.mesh || n.type == SceneNodeType::Sphere) {
            if (auto it = mats.find(n.name); it != mats.end()) {
                size_t& k = used[n.name];
                // Aynı adlı parçalar sırayla; yeni dosyada daha çok varsa sonuncunun malzemesi sürer.
                const auto& m = it->second[std::min(k, it->second.size() - 1)];
                ++k;
                if (m) {
                    n.material = m;
                    ++kept;
                }
            }
        }
        for (auto& c : n.children) apply(*c);
    };
    apply(to);
    return kept;
}

float typicalObjectSize(const SceneGraph& graph, const SceneNode* exclude) {
    std::vector<float> sizes;
    for (const auto& child : graph.root()->children) {
        if (!child || child.get() == exclude || !child->visible) continue;
        const AABB box = SceneGraph::nodeWorldBounds(*child);
        if (!validBox(box)) continue;
        const float s = maxDim(box);
        if (s > 0.0f) sizes.push_back(s);
    }
    if (sizes.empty()) return 0.0f;
    std::nth_element(sizes.begin(), sizes.begin() + static_cast<long>(sizes.size() / 2), sizes.end());
    return sizes[sizes.size() / 2];
}

} // namespace photon

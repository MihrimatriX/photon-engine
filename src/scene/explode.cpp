// explode.cpp — Patlatılmış görünüm hesabı (bkz. explode.h).
//
// Her uygulamada: (1) alt ağaçtaki eski ötelemeler çıkarılır (birleşik hal), (2) her düğümün kendi
// geometrisinin ve alt ağacının dünya kutusu bir kez ölçülür, (3) her birimin TOPLAM dünya kayması
// D hesaplanır, (4) birimin kendi ötelemesi D eksi en yakın birim atasının D'si olur ve ebeveynin
// doğrusal kısmının tersiyle ebeveyn uzayına çevrilir. Böylece iç içe birimler (Kademeli seviye,
// alt parçası olan parçalar) kaymayı iki kez almaz.
#include "scene/explode.h"

#include "volumes/grid_volume.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <vector>

namespace photon {

namespace {

bool hasOwnGeometry(const SceneNode& n) {
    switch (n.type) {
        case SceneNodeType::Mesh: return n.mesh != nullptr;
        case SceneNodeType::Sphere: return n.sphereRadius > 0.0f;
        case SceneNodeType::Volume: return n.volume != nullptr;
        case SceneNodeType::Hair: return n.hair != nullptr && n.hair->segmentCount() > 0;
        default: return false;
    }
}

bool hasGeometry(const SceneNode& n) {
    if (n.type == SceneNodeType::Light) return false;
    if (hasOwnGeometry(n)) return true;
    for (const auto& c : n.children)
        if (hasGeometry(*c)) return true;
    return false;
}

int geometryChildCount(const SceneNode& n) {
    int count = 0;
    for (const auto& c : n.children)
        if (hasGeometry(*c)) ++count;
    return count;
}

bool validBox(const AABB& b) { return b.pMin.x <= b.pMax.x; }

/// Düğümün kendi geometrisinin dünya kutusu (gizli düğümler dahil: gizlemek patlatmayı değiştirmesin).
AABB ownWorldBox(const SceneNode& n, const Transform& world) {
    if (n.type == SceneNodeType::Mesh && n.mesh) return world.transformAABB(n.mesh->bounds());
    if (n.type == SceneNodeType::Sphere && n.sphereRadius > 0.0f)
        return world.transformAABB(AABB(Vec3f(-n.sphereRadius), Vec3f(n.sphereRadius)));
    if (n.type == SceneNodeType::Hair && n.hair && n.hair->segmentCount() > 0)
        return world.transformAABB(n.hair->bounds());
    if (n.type == SceneNodeType::Volume && n.volume) {
        const AABB b = volumeObjectBounds(*n.volume, n.volumeParams);
        if (validBox(b)) return world.transformAABB(b);
    }
    return AABB();
}

struct NodeInfo {
    SceneNode* node = nullptr;
    int parent = -1;       ///< ebeveynin dizini (kök için -1)
    Transform world;       ///< birleşik haldeki dünya dönüşümü
    AABB own;              ///< kendi geometrisi
    AABB tree;             ///< alt ağacı (kendisi dahil)
    bool unit = false;
    Vec3f total{0.0f};     ///< birimin toplam dünya kayması
};

/// @p v: parçanın merkezden uzaklığı, @p size: montajın (grubun) boyutu, @p effAmount: bu parçanın
/// etkin açılma oranı (0..1; explodeStep kademelendirmesinde parçaya göre değişir). Bkz. kExplodeGap.
Vec3f shiftFor(Vec3f v, const ExplodeSettings& s, float size, float effAmount) {
    switch (s.direction) {
        case ExplodeSettings::Direction::AxisX: v = Vec3f(v.x, 0.0f, 0.0f); break;
        case ExplodeSettings::Direction::AxisY: v = Vec3f(0.0f, v.y, 0.0f); break;
        case ExplodeSettings::Direction::AxisZ: v = Vec3f(0.0f, 0.0f, v.z); break;
        default: break;
    }
    const float len = v.length();
    if (!(len > kExplodeDeadZone * size) || effAmount <= 0.0f) return Vec3f(0.0f);
    return v * ((1.0f + kExplodeGap * size / len) * s.spread * effAmount);
}

/// Parça adım sırası @p step ∈ [0, maxStep] için etkin patlatma oranı (F4.29).
/// maxStep == 0 ise tüm parçalar eşzamanlı olarak @p globalAmount ile açılır.
float stepEffectiveAmount(float globalAmount, int step, int maxStep) {
    if (maxStep <= 0) return globalAmount;
    const int clampedStep = std::max(0, step);
    const float u = globalAmount * static_cast<float>(maxStep + 1) - static_cast<float>(clampedStep);
    return std::clamp(u, 0.0f, 1.0f);
}

float boxSize(const AABB& b) { return validBox(b) ? b.diagonal().length() : 0.0f; }

} // namespace

bool canExplode(const SceneNode& node) {
    return node.type != SceneNodeType::Light && geometryChildCount(node) >= 2;
}

SceneNode* explodeTargetFor(SceneNode* node) {
    if (!node) return nullptr;
    SceneNode* exploded = nullptr;
    for (SceneNode* n = node; n; n = n->parent)
        if (n->explode.amount > 0.0f) exploded = n;
    if (exploded) return exploded;
    // Seçilen grup tek çocuklu sarmalayıcıysa (dosya kökü → üst montaj) içeri inilir.
    for (SceneNode* n = node; n;) {
        if (canExplode(*n)) return n;
        SceneNode* only = nullptr;
        for (const auto& c : n->children) {
            if (!hasGeometry(*c)) continue;
            if (only) {
                only = nullptr;
                break;
            }
            only = c.get();
        }
        n = only;
    }
    for (SceneNode* n = node->parent; n; n = n->parent)
        if (canExplode(*n)) return n;
    return nullptr;
}

void clearExplodeOffsets(SceneNode& root) {
    std::vector<SceneNode*> stack;
    for (auto& c : root.children) stack.push_back(c.get());
    while (!stack.empty()) {
        SceneNode* n = stack.back();
        stack.pop_back();
        const Vec3f& o = n->explodeOffset;
        if (o.x != 0.0f || o.y != 0.0f || o.z != 0.0f) {
            n->localTransform = Transform::translate(-o) * n->localTransform;
            n->explodeOffset = Vec3f(0.0f);
        }
        n->explode.amount = 0.0f; // iç içe kök kapanır (ayarları kalır)
        for (auto& c : n->children) stack.push_back(c.get());
    }
}

ExplodeResult applyExplode(SceneNode& root) {
    clearExplodeOffsets(root);
    ExplodeResult result;
    const ExplodeSettings& s = root.explode;

    // Ağacı düzleştir (ebeveyn önce), birleşik haldeki dönüşümler ve kutular.
    std::vector<NodeInfo> info;
    info.push_back({&root, -1, root.worldTransform(), AABB(), AABB(), false, Vec3f(0.0f)});
    for (size_t i = 0; i < info.size(); ++i) {
        SceneNode* n = info[i].node;
        info[i].own = ownWorldBox(*n, info[i].world);
        for (auto& c : n->children) {
            if (c->type == SceneNodeType::Light) continue;
            NodeInfo ci;
            ci.node = c.get();
            ci.parent = static_cast<int>(i);
            ci.world = info[i].world * c->localTransform;
            info.push_back(ci);
        }
    }
    for (size_t i = info.size(); i-- > 0;) {
        info[i].tree.merge(info[i].own);
        if (info[i].parent >= 0 && validBox(info[i].tree)) info[static_cast<size_t>(info[i].parent)].tree.merge(info[i].tree);
    }
    if (s.amount <= 0.0f || !validBox(info[0].tree)) return result;

    // Birimler ve en büyük adım sırası (explodeStep > 0 ise kademeli açılış).
    using Level = ExplodeSettings::Level;
    int maxStep = 0;
    for (size_t i = 1; i < info.size(); ++i) {
        NodeInfo& ni = info[i];
        if (!validBox(ni.tree)) continue;
        switch (s.level) {
            case Level::Children: ni.unit = ni.parent == 0; break;
            case Level::Parts: ni.unit = validBox(ni.own); break;
            case Level::Hierarchical: ni.unit = true; break;
        }
        if (ni.unit) {
            ++result.units;
            if (ni.node->explodeStep > maxStep) maxStep = ni.node->explodeStep;
        }
    }
    // Birimin kutusu: Tüm parçalar seviyesinde kendi geometrisi, diğerlerinde alt ağacı.
    auto unitBox = [&](const NodeInfo& ni) -> const AABB& { return s.level == Level::Parts ? ni.own : ni.tree; };

    // Patlatma merkezi: birimlerin (Kademeli'de kardeşlerin) en büyüğünün merkezi ya da montajın merkezi.
    // En büyük birim tam yerinde kalır (gövde).
    auto centerOf = [&](int group, const std::vector<int>& members, int* anchor) -> Vec3f {
        *anchor = -1;
        if (s.anchorLargest && members.size() >= 2) {
            float best = -1.0f;
            for (int m : members) {
                const float sz = boxSize(unitBox(info[static_cast<size_t>(m)]));
                if (sz > best) {
                    best = sz;
                    *anchor = m;
                }
            }
            return unitBox(info[static_cast<size_t>(*anchor)]).centroid();
        }
        return info[static_cast<size_t>(group)].tree.centroid();
    };

    if (s.level == Level::Hierarchical) {
        // Her grup kendi çocuklarını kendi merkezinden açar; kayma atadan çocuğa birikir.
        std::unordered_map<int, std::vector<int>> kids;
        for (size_t i = 1; i < info.size(); ++i)
            if (info[i].unit) kids[info[i].parent].push_back(static_cast<int>(i));
        for (size_t g = 0; g < info.size(); ++g) {
            auto it = kids.find(static_cast<int>(g));
            if (it == kids.end()) continue;
            int anchor = -1;
            const Vec3f c = centerOf(static_cast<int>(g), it->second, &anchor);
            const Vec3f base = g == 0 ? Vec3f(0.0f) : info[g].total;
            const float size = boxSize(info[g].tree);
            for (int m : it->second) {
                NodeInfo& ni = info[static_cast<size_t>(m)];
                const float eff = stepEffectiveAmount(s.amount, ni.node->explodeStep, maxStep);
                ni.total = base + (m == anchor ? Vec3f(0.0f) : shiftFor(ni.tree.centroid() - c, s, size, eff));
            }
        }
    } else {
        std::vector<int> members;
        for (size_t i = 1; i < info.size(); ++i)
            if (info[i].unit) members.push_back(static_cast<int>(i));
        int anchor = -1;
        const Vec3f c = centerOf(0, members, &anchor);
        const float size = boxSize(info[0].tree);
        for (int m : members) {
            NodeInfo& ni = info[static_cast<size_t>(m)];
            const float eff = stepEffectiveAmount(s.amount, ni.node->explodeStep, maxStep);
            ni.total = m == anchor ? Vec3f(0.0f) : shiftFor(unitBox(ni).centroid() - c, s, size, eff);
        }
    }

    // Bir düğümün aldığı kayma: kendisi ya da en yakın birim atası (kök altında); yoksa sıfır.
    auto inherited = [&](size_t i) -> Vec3f {
        for (int p = info[i].parent; p > 0; p = info[static_cast<size_t>(p)].parent)
            if (info[static_cast<size_t>(p)].unit) return info[static_cast<size_t>(p)].total;
        return Vec3f(0.0f);
    };

    if (s.keepGround) {
        // En alt nokta birleşik haldeki yükseklikte kalsın: tüm birimlere aynı dikey kayma.
        float baseMin = std::numeric_limits<float>::max(), explodedMin = baseMin;
        for (size_t i = 0; i < info.size(); ++i) {
            if (!validBox(info[i].own)) continue;
            const Vec3f t = info[i].unit ? info[i].total : (i == 0 ? Vec3f(0.0f) : inherited(i));
            baseMin = std::min(baseMin, info[i].own.pMin.y);
            explodedMin = std::min(explodedMin, info[i].own.pMin.y + t.y);
        }
        const float lift = baseMin - explodedMin;
        if (std::isfinite(lift) && lift != 0.0f)
            for (NodeInfo& ni : info)
                if (ni.unit) ni.total.y += lift;
    }

    const float tiny = 1e-7f * std::max(1e-6f, boxSize(info[0].tree));
    for (size_t i = 1; i < info.size(); ++i) {
        NodeInfo& ni = info[i];
        if (!ni.unit) continue;
        const Vec3f own = ni.total - inherited(i);
        if (own.length() <= tiny) continue;
        // Ebeveynin doğrusal kısmının tersi: dünya kayması → ebeveyn uzayında öteleme.
        const Vec3f off = info[static_cast<size_t>(ni.parent)].world.inverse().transformVector(own);
        ni.node->localTransform = Transform::translate(off) * ni.node->localTransform;
        ni.node->explodeOffset = off;
        ++result.moved;
    }
    return result;
}

float explodeEase(float u) {
    u = std::clamp(u, 0.0f, 1.0f);
    return u * u * (3.0f - 2.0f * u);
}

float explodeAnimationAmount(int frame, int frames, int mode) {
    if (frames <= 1) return mode == 1 ? 0.0f : 1.0f;
    float u = static_cast<float>(frame) / static_cast<float>(frames - 1);
    if (mode == 1) u = 1.0f - u;
    else if (mode == 2) u = 1.0f - std::abs(2.0f * u - 1.0f);
    return explodeEase(u);
}

std::vector<ExplodeGuideLine> collectExplodeGuides(const SceneNode& root) {
    std::vector<ExplodeGuideLine> lines;
    auto walk = [&](auto&& self, const SceneNode& node, const Transform& parentWorld, const Vec3f& accWorldShift) -> void {
        const Vec3f worldOwnShift = parentWorld.transformVector(node.explodeOffset);
        const Vec3f totalShift = accWorldShift + worldOwnShift;
        const Transform world = parentWorld * node.localTransform;
        const bool moved = node.explodeOffset.lengthSquared() > 1e-12f;
        if (moved && node.visible) {
            AABB box = ownWorldBox(node, world);
            if (!validBox(box)) {
                // Grup düğümünün alt ağaç merkezi
                auto subtreeBox = [&](auto&& sub, const SceneNode& cur, const Transform& w) -> AABB {
                    AABB b = ownWorldBox(cur, w);
                    for (const auto& ch : cur.children)
                        if (ch && ch->visible) b.merge(sub(sub, *ch, w * ch->localTransform));
                    return b;
                };
                box = subtreeBox(subtreeBox, node, world);
            }
            const Vec3f explodedCenter = validBox(box) ? box.centroid() : world.transformPoint(Vec3f(0.0f));
            const Vec3f assembledCenter = explodedCenter - totalShift;
            if ((explodedCenter - assembledCenter).lengthSquared() > 1e-10f)
                lines.push_back(ExplodeGuideLine{assembledCenter, explodedCenter, node.explodeStep});
        }
        for (const auto& c : node.children)
            if (c) self(self, *c, world, totalShift);
    };
    const Transform rootParent = root.parent ? root.parent->worldTransform() : Transform();
    walk(walk, root, rootParent, Vec3f(0.0f));
    return lines;
}

} // namespace photon

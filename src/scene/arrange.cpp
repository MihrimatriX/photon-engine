#include "scene/arrange.h"

#include "core/math/constants.h"
#include "core/math/transform.h"
#include "scene/scene_graph.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>

namespace photon {

namespace {

float edgeOf(const AABB& b, int axis, AlignEdge e) {
    return e == AlignEdge::Min ? b.pMin[axis] : e == AlignEdge::Max ? b.pMax[axis] : 0.5f * (b.pMin[axis] + b.pMax[axis]);
}

Vec3f along(int axis, float v) { return Vec3f(axis == 0 ? v : 0.0f, axis == 1 ? v : 0.0f, axis == 2 ? v : 0.0f); }

/// Kopya başına yinelenebilir [−1, 1] sayı (dizi büyüyünce öncekiler değişmez).
float jitter(uint32_t seed, uint32_t index, uint32_t channel) {
    uint32_t h = seed * 0x9E3779B1u ^ index * 0x85EBCA77u ^ channel * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return static_cast<float>(h) / 4294967295.0f * 2.0f - 1.0f;
}

bool validBox(const AABB& b) { return b.pMin.x <= b.pMax.x; }

} // namespace

Vec3f alignShift(const AABB& box, const AABB& ref, int axis, AlignEdge edge) {
    return along(axis, edgeOf(ref, axis, edge) - edgeOf(box, axis, edge));
}

std::vector<Vec3f> distributeShifts(const std::vector<AABB>& boxes, int axis) {
    std::vector<Vec3f> out(boxes.size(), Vec3f(0.0f));
    if (boxes.size() < 3) return out;
    std::vector<size_t> order(boxes.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return edgeOf(boxes[a], axis, AlignEdge::Center) < edgeOf(boxes[b], axis, AlignEdge::Center);
    });
    const AABB& first = boxes[order.front()];
    const AABB& last = boxes[order.back()];
    float inner = 0.0f;
    for (size_t k = 1; k + 1 < order.size(); ++k) inner += boxes[order[k]].pMax[axis] - boxes[order[k]].pMin[axis];
    const float gap = (last.pMin[axis] - first.pMax[axis] - inner) / static_cast<float>(boxes.size() - 1);
    float at = first.pMax[axis] + gap;
    for (size_t k = 1; k + 1 < order.size(); ++k) {
        const AABB& b = boxes[order[k]];
        out[order[k]] = along(axis, at - b.pMin[axis]);
        at += b.pMax[axis] - b.pMin[axis] + gap;
    }
    return out;
}

std::vector<Mat4f> arrayTransforms(const ArraySpec& s, const AABB& box) {
    std::vector<Mat4f> out;
    const int total = s.total();
    if (total < 2 || !validBox(box)) return out;
    out.reserve(static_cast<size_t>(total) - 1);
    const Vec3f size = box.pMax - box.pMin, c = box.centroid();
    const Vec3f base(c.x, box.pMin.y, c.z);
    auto spin = [](const Vec3f& pivot, float degrees, float scale) {
        return (Transform::translate(pivot) * Transform::rotateY(degrees * DEG_TO_RAD) * Transform::scale(Vec3f(scale)) *
                Transform::translate(Vec3f(-pivot.x, -pivot.y, -pivot.z)))
            .matrix();
    };
    for (int i = 1; i < total; ++i) {
        Mat4f place = Mat4f::identity();
        if (s.mode == ArraySpec::Mode::Circle) {
            // Özgün çemberin +X ucundadır; merkez yarıçap kadar solunda.
            const bool full = std::abs(std::abs(s.angle) - 360.0f) < 1e-3f;
            const float step = s.angle / static_cast<float>(full ? total : total - 1);
            const Vec3f center(base.x - s.radius, base.y, base.z);
            const float deg = step * static_cast<float>(i);
            if (s.faceOut) {
                place = spin(center, deg, 1.0f);
            } else {
                const Mat4f turn = spin(center, deg, 1.0f);
                const Vec4f p = turn * Vec4f(base.x, base.y, base.z, 1.0f);
                place = Transform::translate(Vec3f(p.x - base.x, p.y - base.y, p.z - base.z)).matrix();
            }
        } else if (s.mode == ArraySpec::Mode::Grid) {
            const int ix = i % s.count, iz = i / s.count;
            place = Transform::translate(Vec3f(static_cast<float>(ix) * (size.x + s.gap), 0.0f,
                                               static_cast<float>(iz) * (size.z + s.gap)))
                        .matrix();
        } else {
            place = Transform::translate(along(s.axis, static_cast<float>(i) * (size[s.axis] + s.gap))).matrix();
        }
        if (s.jitterRotation != 0.0f || s.jitterScale != 0.0f) {
            const uint32_t k = static_cast<uint32_t>(i);
            const float scale = std::max(0.05f, 1.0f + s.jitterScale * jitter(s.seed, k, 1));
            place = place * spin(base, s.jitterRotation * jitter(s.seed, k, 0), scale);
        }
        out.push_back(place);
    }
    return out;
}

SnapResult snapToNeighbors(const AABB& moving, const std::vector<AABB>& others, const bool axes[3], float threshold) {
    SnapResult out;
    if (!validBox(moving)) return out;
    for (int a = 0; a < 3; ++a) {
        if (!axes[a]) continue;
        float best = threshold, shift = 0.0f;
        SnapGuide guide;
        bool found = false;
        auto consider = [&](float from, float to, int other) {
            const float d = std::abs(to - from);
            if (d >= best) return;
            best = d;
            shift = to - from;
            guide = {a, to, other};
            found = true;
        };
        const float m[3] = {moving.pMin[a], 0.5f * (moving.pMin[a] + moving.pMax[a]), moving.pMax[a]};
        for (size_t i = 0; i < others.size(); ++i) {
            const AABB& o = others[i];
            if (!validBox(o)) continue;
            const int k = static_cast<int>(i);
            consider(m[1], 0.5f * (o.pMin[a] + o.pMax[a]), k);
            consider(m[0], o.pMin[a], k);
            consider(m[2], o.pMax[a], k);
            consider(m[0], o.pMax[a], k); // değen kenarlar
            consider(m[2], o.pMin[a], k);
        }
        if (a == 1) consider(m[0], 0.0f, -1);
        if (!found) continue;
        out.shift = out.shift + along(a, shift);
        out.guides.push_back(guide);
    }
    return out;
}

void transformNodeWorld(SceneNode& node, const Mat4f& delta) {
    const Mat4f world = delta * node.worldTransform().matrix();
    node.localTransform = node.parent ? Transform(node.parent->worldTransform().inverseMatrix() * world) : Transform(world);
}

Vec3f OrientedBox::corner(int i) const {
    const Vec4f p = frame * Vec4f(i & 1 ? local.pMax.x : local.pMin.x, i & 2 ? local.pMax.y : local.pMin.y,
                                  i & 4 ? local.pMax.z : local.pMin.z, 1.0f);
    return Vec3f(p.x, p.y, p.z);
}

OrientedBox nodeOrientedBox(const SceneNode& node) {
    struct Part {
        const SceneNode* node;
        Transform toRoot; ///< parça → düğümün kendi uzayı
    };
    std::vector<Part> meshes;
    bool other = false; // küre, saç, hacim: genel yol
    std::function<void(const SceneNode&, const Transform&)> walk = [&](const SceneNode& n, const Transform& xf) {
        if (!n.visible) return;
        if (n.mesh) meshes.push_back({&n, xf});
        else if (n.type != SceneNodeType::Group) other = true;
        for (const auto& c : n.children) walk(*c, xf * c->localTransform);
    };
    walk(node, Transform{});
    OrientedBox out;
    if (other || meshes.empty()) {
        out.local = SceneGraph::nodeWorldBounds(node);
        return out;
    }
    const Mat4f world = node.worldTransform().matrix();
    if (meshes.size() == 1) {
        out.frame = world * meshes.front().toRoot.matrix();
        out.local = meshes.front().node->mesh->bounds();
        return out;
    }
    out.frame = world;
    for (const Part& p : meshes) out.local.merge(p.toRoot.transformAABB(p.node->mesh->bounds()));
    return out;
}

} // namespace photon

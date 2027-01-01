// caustics.cpp — Kostik hedeflerinin seçimi (bkz. caustics.h).
#include "integrators/caustics.h"

#include "geometry/cylinder.h"
#include "geometry/disk.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/sphere.h"
#include "geometry/triangle.h"
#include "materials/material.h"
#include "engine/scene.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace photon {
namespace {

const Material* materialOf(const Shape* s) {
    if (const auto* inst = dynamic_cast<const MeshInstance*>(s))
        return inst->material() ? inst->material() : inst->mesh() ? inst->mesh()->material() : nullptr;
    if (const auto* mesh = dynamic_cast<const TriangleMesh*>(s)) return mesh->material();
    if (const auto* tri = dynamic_cast<const Triangle*>(s)) return tri->material();
    if (const auto* sphere = dynamic_cast<const Sphere*>(s)) return sphere->material();
    if (const auto* disk = dynamic_cast<const Disk*>(s)) return disk->material();
    if (const auto* cyl = dynamic_cast<const Cylinder*>(s)) return cyl->material();
    return nullptr; // saç kostik düşürmez
}

/// Kalabalığı en çok @p limit kümeye böler: her adımda en büyük kutulu küme, merkezlerinin en geniş ekseninde ikiye ayrılır.
std::vector<AABB> cluster(std::vector<AABB> boxes, size_t limit) {
    struct Group {
        size_t begin, end;
        AABB box;
    };
    const auto bound = [&](size_t b, size_t e) {
        AABB box;
        for (size_t i = b; i < e; ++i) box.merge(boxes[i]);
        return Group{b, e, box};
    };
    std::vector<Group> groups{bound(0, boxes.size())};
    while (groups.size() < limit) {
        Group* big = nullptr;
        for (Group& g : groups)
            if (g.end - g.begin > 1 && (!big || g.box.surfaceArea() > big->box.surfaceArea())) big = &g;
        if (!big) break;
        AABB centers;
        for (size_t i = big->begin; i < big->end; ++i) centers.merge(boxes[i].centroid());
        const int axis = centers.maxExtent();
        const size_t b = big->begin, e = big->end, mid = (b + e) / 2;
        std::nth_element(boxes.begin() + static_cast<std::ptrdiff_t>(b), boxes.begin() + static_cast<std::ptrdiff_t>(mid),
                         boxes.begin() + static_cast<std::ptrdiff_t>(e),
                         [axis](const AABB& x, const AABB& y) { return x.centroid()[axis] < y.centroid()[axis]; });
        *big = bound(b, mid);
        groups.push_back(bound(mid, e));
    }
    std::vector<AABB> out;
    for (const Group& g : groups) out.push_back(g.box);
    return out;
}

} // namespace

std::vector<AABB> causticTargets(const Scene& scene) {
    std::vector<AABB> boxes;
    for (const auto& shape : scene.shapes()) {
        const Material* m = shape ? materialOf(shape.get()) : nullptr;
        if (!m || !m->mayCastCaustics()) continue;
        // Pay: düz ayna kalınlıksız kalmasın, yuvarlama hatası yüzeydeki noktayı kutudan çıkarmasın.
        AABB box = shape->bounds();
        const Vec3f& a = box.pMin;
        const Vec3f& b = box.pMax;
        const float far = std::max({std::abs(a.x), std::abs(a.y), std::abs(a.z), std::abs(b.x), std::abs(b.y), std::abs(b.z)});
        if (!std::isfinite(far) || a.x > b.x) continue;
        const Vec3f pad(2e-4f * box.diagonal().length() + 4e-6f * far + 1e-6f);
        boxes.emplace_back(a - pad, b + pad);
    }
    const auto sortBySize = [&] {
        std::sort(boxes.begin(), boxes.end(), [](const AABB& x, const AABB& y) { return x.surfaceArea() > y.surfaceArea(); });
    };
    if (boxes.size() > 4096) boxes = cluster(std::move(boxes), 1024);
    sortBySize();
    std::vector<AABB> kept;
    for (const AABB& b : boxes)
        if (std::none_of(kept.begin(), kept.end(), [&](const AABB& k) { return k.contains(b.pMin) && k.contains(b.pMax); }))
            kept.push_back(b);
    boxes = std::move(kept);
    if (boxes.size() > kMaxCausticTargets) {
        boxes = cluster(std::move(boxes), kMaxCausticTargets);
        sortBySize();
    }
    return boxes;
}

CausticPass planCaustics(const std::vector<AABB>& targets, const CameraGpuDesc& camera, int width, int height) {
    CausticPass plan;
    if (targets.empty() || width <= 0 || height <= 0) return plan;
    // Odak düzlemindeki pikselin boyu, uzaklıkla orantılı büyür (ortografikte sabit).
    const Vec3f center = camera.lowerLeft + (camera.horizontal + camera.vertical) * 0.5f - camera.position;
    const float pixel = camera.vertical.length() / static_cast<float>(height);
    const float perMetre = pixel / std::max(center.length(), 1e-6f);

    float areaSum = 0.0f, viewSum = 0.0f;
    std::vector<float> view;
    for (const AABB& b : targets) {
        const float area = b.surfaceArea(), d2 = (b.centroid() - camera.position).lengthSquared();
        areaSum += area;
        view.push_back(camera.orthographic ? area : area / (d2 + area));
        viewSum += view.back();
    }
    float logRadius = 0.0f;
    for (size_t i = 0; i < targets.size(); ++i) {
        const float p = 0.5f * targets[i].surfaceArea() / areaSum + 0.5f * view[i] / viewSum;
        plan.pick.push_back(p);
        const float size = targets[i].diagonal().length();
        const float dist = std::max((targets[i].centroid() - camera.position).length(), 0.25f * size);
        logRadius += p * std::log(std::min(2.5f * (camera.orthographic ? pixel : perMetre * dist), 0.02f * size));
    }
    plan.radius = std::exp(logRadius);
    plan.photons = std::clamp(std::bit_ceil(static_cast<uint32_t>(width) * static_cast<uint32_t>(height) / 2u), 1u << 16, 1u << 20);
    return plan;
}

} // namespace photon

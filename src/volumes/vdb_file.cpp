// vdb_file.cpp — .vdb okuma (OpenVDB → NanoVDB) ve yazma.
//
// NanoVDB ızgarası tek bir bitişik bellek bloğudur (kök + iki iç düzey + 8³ yapraklar, düğüm
// başına min/max istatistikleri). Okuma salt-okunur ve iş parçacığı güvenlidir: her örnek
// kendi ReadAccessor'ını kurar (birkaç işaretçi), trilineer örnekleyici 8 komşuyu tek ağaç
// inişiyle bulur. GPU yolu aynı bloğu olduğu gibi yükleyebilecek.
#include "volumes/vdb_file.h"

#if defined(PHOTON_HAS_OPENVDB)
#include <openvdb/openvdb.h>
#include <openvdb/io/File.h>
#include <nanovdb/NanoVDB.h>
#include <nanovdb/GridHandle.h>
#include <nanovdb/HostBuffer.h>
#include <nanovdb/math/SampleFromVoxels.h>
#include <nanovdb/tools/CreateNanoGrid.h>
#include <mutex>
#endif

#include "core/platform/path.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <mutex>

namespace photon {

std::shared_ptr<const VolumeAsset> loadVdbShared(const std::string& path, std::string* error,
                                                 std::vector<std::string>* warnings) {
    static std::mutex mutex;
    static std::map<std::string, std::pair<std::filesystem::file_time_type, std::weak_ptr<const VolumeAsset>>> cache;
    std::error_code ec;
    const std::filesystem::path fp = pathFromUtf8(path);
    const auto stamp = std::filesystem::last_write_time(fp, ec);
    const std::string key = pathToUtf8(std::filesystem::absolute(fp, ec).lexically_normal());
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = cache.find(key);
        if (it != cache.end() && it->second.first == stamp)
            if (auto alive = it->second.second.lock()) return alive;
    }
    std::shared_ptr<const VolumeAsset> asset = loadVdb(path, error, warnings);
    if (asset) {
        std::lock_guard<std::mutex> lock(mutex);
        cache[key] = {stamp, asset};
    }
    return asset;
}

#if defined(PHOTON_HAS_OPENVDB)

namespace {

void initOpenVdb() {
    static std::once_flag once;
    std::call_once(once, [] { openvdb::initialize(); });
}

/// OpenVDB satır-vektör kuralını (p' = p · M) motorun sütun-vektör matrisine çevirir.
Transform toTransform(const openvdb::math::Mat4d& m) {
    Mat4f out(static_cast<float>(m(0, 0)), static_cast<float>(m(1, 0)), static_cast<float>(m(2, 0)),
              static_cast<float>(m(3, 0)), static_cast<float>(m(0, 1)), static_cast<float>(m(1, 1)),
              static_cast<float>(m(2, 1)), static_cast<float>(m(3, 1)), static_cast<float>(m(0, 2)),
              static_cast<float>(m(1, 2)), static_cast<float>(m(2, 2)), static_cast<float>(m(3, 2)), 0.0f, 0.0f,
              0.0f, 1.0f);
    return Transform(out);
}

openvdb::math::Mat4d toOpenVdb(const Transform& xf) {
    const Mat4f& m = xf.matrix();
    openvdb::math::Mat4d out;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out(r, c) = static_cast<double>(m(c, r));
    return out;
}

class NanoFloatGrid final : public VolumeGrid {
public:
    NanoFloatGrid(nanovdb::GridHandle<nanovdb::HostBuffer> handle, std::string name, const Transform& xf,
                  const IndexBox& box)
        : m_handle(std::move(handle)), m_grid(m_handle.grid<float>()) {
        m_name = std::move(name);
        m_indexToObject = xf;
        m_activeBox = box;
        if (m_grid) {
            const auto& root = m_grid->tree().root();
            m_background = root.background();
            m_minValue = root.minimum();
            m_maxValue = root.maximum();
        }
    }

    bool valid() const { return m_grid != nullptr; }

    float sample(const Vec3f& p) const override {
        auto acc = m_grid->getAccessor();
        auto smp = nanovdb::math::createSampler<1>(acc);
        return smp(nanovdb::math::Vec3<float>(p.x, p.y, p.z));
    }

    void forEachActive(const std::function<void(const IndexBox&, float)>& fn) const override {
        using TreeT = nanovdb::NanoTree<float>;
        using LeafT = typename TreeT::LeafNodeType;
        using LowerT = typename TreeT::Node1;
        using UpperT = typename TreeT::Node2;
        const TreeT& tree = m_grid->tree();
        auto box = [](const nanovdb::Coord& o, int extent) {
            IndexBox b;
            for (int a = 0; a < 3; ++a) {
                b.lo[a] = o[a];
                b.hi[a] = o[a] + extent - 1;
            }
            return b;
        };
        // Yapraklar: etkin vokseller.
        if (const LeafT* leaf = tree.getFirstNode<0>()) {
            for (uint32_t i = 0, n = tree.nodeCount(0); i < n; ++i, ++leaf) {
                for (auto it = leaf->valueMask().beginOn(); it; ++it) fn(box(leaf->offsetToGlobalCoord(*it), 1), leaf->getValue(*it));
            }
        }
        // İç düğümlerin etkin sabit karoları (8³ ve 128³) ve kök karoları (4096³).
        auto tiles = [&](const auto* node, uint32_t count, int extent) {
            for (uint32_t i = 0; node && i < count; ++i, ++node) {
                const auto* data = node->data();
                for (auto it = node->valueMask().beginOn(); it; ++it) {
                    if (data->isChild(*it)) continue;
                    fn(box(node->offsetToGlobalCoord(*it), extent), data->getValue(*it));
                }
            }
        };
        tiles(tree.template getFirstNode<1>(), tree.nodeCount(1), static_cast<int>(LeafT::DIM));
        tiles(tree.template getFirstNode<2>(), tree.nodeCount(2), static_cast<int>(LowerT::DIM));
        const auto& root = tree.root();
        for (uint32_t i = 0; i < root.tileCount(); ++i) {
            const auto* t = root.tile(i);
            if (t->isActive()) fn(box(t->origin(), static_cast<int>(UpperT::DIM)), t->value);
        }
    }

    size_t memoryBytes() const override { return m_handle.bufferSize(); }

private:
    nanovdb::GridHandle<nanovdb::HostBuffer> m_handle;
    const nanovdb::NanoGrid<float>* m_grid = nullptr;
};

template<typename GridT>
std::shared_ptr<VolumeGrid> convertGrid(const GridT& grid, const Transform& xf) {
    const openvdb::CoordBBox bb = grid.evalActiveVoxelBoundingBox();
    IndexBox box;
    if (!bb.empty()) {
        for (int a = 0; a < 3; ++a) {
            box.lo[a] = bb.min()[a];
            box.hi[a] = bb.max()[a];
        }
    }
    auto handle = nanovdb::tools::createNanoGrid<GridT, float>(grid);
    auto out = std::make_shared<NanoFloatGrid>(std::move(handle), grid.getName(), xf, box);
    if (!out->valid()) return nullptr;
    return out;
}

} // namespace

bool vdbSupported() { return true; }

std::shared_ptr<VolumeAsset> loadVdb(const std::string& path, std::string* error, std::vector<std::string>* warnings) {
    initOpenVdb();
    auto asset = std::make_shared<VolumeAsset>();
    asset->path = path;
    try {
        openvdb::io::File file(path);
        file.open();
        for (auto it = file.beginName(); it != file.endName(); ++it) {
            const std::string name = it.gridName();
            openvdb::GridBase::Ptr base = file.readGrid(name);
            if (!base) continue;
            const openvdb::math::Transform& tf = base->transform();
            if (!tf.isLinear()) {
                if (warnings) warnings->push_back(name + ": non-linear (frustum) transform is not supported");
                continue;
            }
            const Transform xf = toTransform(tf.baseMap()->getAffineMap()->getMat4());
            std::shared_ptr<VolumeGrid> grid;
            if (auto g = openvdb::gridPtrCast<openvdb::FloatGrid>(base)) {
                grid = convertGrid(*g, xf);
            } else if (auto d = openvdb::gridPtrCast<openvdb::DoubleGrid>(base)) {
                grid = convertGrid(*d, xf);
            } else if (auto h = openvdb::gridPtrCast<openvdb::HalfGrid>(base)) {
                const openvdb::FloatGrid f(*h); // değer dönüştüren kopya (half → float)
                grid = convertGrid(f, xf);
            } else {
                if (warnings) warnings->push_back(name + ": " + base->valueType() + " grid skipped (only scalar grids)");
                continue;
            }
            if (grid) asset->grids.push_back(std::move(grid));
        }
        file.close();
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return nullptr;
    }
    if (asset->grids.empty()) {
        if (error) *error = "no scalar grids in " + path;
        return nullptr;
    }
    return asset;
}

bool writeVdb(const std::string& path, const std::vector<const VolumeGrid*>& grids, std::string* error) {
    initOpenVdb();
    try {
        openvdb::GridPtrVec out;
        for (const VolumeGrid* g : grids) {
            if (!g) continue;
            auto f = openvdb::FloatGrid::create(g->background());
            auto acc = f->getAccessor();
            g->forEachActive([&](const IndexBox& b, float v) {
                if (b.lo[0] == b.hi[0] && b.lo[1] == b.hi[1] && b.lo[2] == b.hi[2]) {
                    acc.setValueOn(openvdb::Coord(b.lo[0], b.lo[1], b.lo[2]), v);
                } else {
                    f->tree().fill(openvdb::CoordBBox(openvdb::Coord(b.lo[0], b.lo[1], b.lo[2]),
                                                      openvdb::Coord(b.hi[0], b.hi[1], b.hi[2])),
                                   v, true);
                }
            });
            f->setTransform(openvdb::math::Transform::createLinearTransform(toOpenVdb(g->indexToObject())));
            f->setName(g->name());
            f->setGridClass(openvdb::GRID_FOG_VOLUME);
            out.push_back(f);
        }
        openvdb::io::File file(path);
        file.write(out);
        file.close();
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        return false;
    }
    return true;
}

#else // !PHOTON_HAS_OPENVDB

bool vdbSupported() { return false; }

std::shared_ptr<VolumeAsset> loadVdb(const std::string& path, std::string* error, std::vector<std::string>*) {
    if (error) *error = "built without OpenVDB (run scripts/build_openvdb): " + path;
    return nullptr;
}

bool writeVdb(const std::string&, const std::vector<const VolumeGrid*>&, std::string* error) {
    if (error) *error = "built without OpenVDB";
    return false;
}

#endif

} // namespace photon

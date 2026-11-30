// volume_grid.cpp — Yoğun dizi ızgarası (testler ve yordamsal hacimler).
#include "volumes/volume_grid.h"
#include <algorithm>
#include <cmath>

namespace photon {

namespace {

class DenseGrid final : public VolumeGrid {
public:
    DenseGrid(std::string name, int nx, int ny, int nz, std::vector<float> values, const Transform& xf)
        : m_nx(nx), m_ny(ny), m_nz(nz), m_values(std::move(values)) {
        m_name = std::move(name);
        m_indexToObject = xf;
        m_values.resize(static_cast<size_t>(nx) * ny * nz, 0.0f);
        m_activeBox.lo[0] = m_activeBox.lo[1] = m_activeBox.lo[2] = 0;
        m_activeBox.hi[0] = nx - 1;
        m_activeBox.hi[1] = ny - 1;
        m_activeBox.hi[2] = nz - 1;
        if (!m_values.empty()) {
            const auto [mn, mx] = std::minmax_element(m_values.begin(), m_values.end());
            m_minValue = *mn;
            m_maxValue = *mx;
        }
    }

    float sample(const Vec3f& p) const override {
        const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
        const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), z0 = static_cast<int>(fz);
        const float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
        auto v = [&](int x, int y, int z) -> float {
            if (x < 0 || y < 0 || z < 0 || x >= m_nx || y >= m_ny || z >= m_nz) return 0.0f;
            return m_values[static_cast<size_t>(x) + static_cast<size_t>(m_nx) * (y + static_cast<size_t>(m_ny) * z)];
        };
        const float c00 = v(x0, y0, z0) * (1 - tx) + v(x0 + 1, y0, z0) * tx;
        const float c10 = v(x0, y0 + 1, z0) * (1 - tx) + v(x0 + 1, y0 + 1, z0) * tx;
        const float c01 = v(x0, y0, z0 + 1) * (1 - tx) + v(x0 + 1, y0, z0 + 1) * tx;
        const float c11 = v(x0, y0 + 1, z0 + 1) * (1 - tx) + v(x0 + 1, y0 + 1, z0 + 1) * tx;
        const float c0 = c00 * (1 - ty) + c10 * ty;
        const float c1 = c01 * (1 - ty) + c11 * ty;
        return c0 * (1 - tz) + c1 * tz;
    }

    void forEachActive(const std::function<void(const IndexBox&, float)>& fn) const override {
        IndexBox b;
        for (int z = 0; z < m_nz; ++z)
            for (int y = 0; y < m_ny; ++y)
                for (int x = 0; x < m_nx; ++x) {
                    b.lo[0] = b.hi[0] = x;
                    b.lo[1] = b.hi[1] = y;
                    b.lo[2] = b.hi[2] = z;
                    fn(b, m_values[static_cast<size_t>(x) + static_cast<size_t>(m_nx) * (y + static_cast<size_t>(m_ny) * z)]);
                }
    }

    size_t memoryBytes() const override { return m_values.size() * sizeof(float); }

private:
    int m_nx, m_ny, m_nz;
    std::vector<float> m_values;
};

} // namespace

std::shared_ptr<VolumeGrid> makeDenseGrid(std::string name, int nx, int ny, int nz, std::vector<float> values,
                                          const Transform& indexToObject) {
    if (nx <= 0 || ny <= 0 || nz <= 0) return nullptr;
    return std::make_shared<DenseGrid>(std::move(name), nx, ny, nz, std::move(values), indexToObject);
}

} // namespace photon

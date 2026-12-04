// look.cpp — Varyasyonları kaydetme, uygulama ve toplu render dosya adları. Bkz. look.h.
#include "scene/look.h"

#include "scene/material_library.h"

#include <functional>
#include <set>
#include <unordered_map>

namespace photon {

namespace {

/// Malzeme kopyaları, paylaşımı koruyarak: aynı kaynağın kopyası bir kez üretilir.
class MaterialCopier {
public:
    explicit MaterialCopier(bool enabled) : m_enabled(enabled) {}

    std::shared_ptr<Material> operator()(const std::shared_ptr<Material>& m) {
        if (!m || !m_enabled) return m;
        auto it = m_memo.find(m.get());
        if (it != m_memo.end()) return it->second;
        std::shared_ptr<Material> copy = cloneMaterial(*m);
        if (!copy) copy = m; // kopyalanamayan tür: paylaşılır (değişmez kabul edilir)
        m_memo.emplace(m.get(), copy);
        return copy;
    }

private:
    bool m_enabled;
    std::unordered_map<const Material*, std::shared_ptr<Material>> m_memo;
};

bool hasMaterialSlot(const SceneNode& n) {
    return n.type == SceneNodeType::Mesh || n.type == SceneNodeType::Sphere;
}

void forEachNode(const SceneNode& n, const std::function<void(const SceneNode&)>& fn) {
    fn(n);
    for (const auto& c : n.children) forEachNode(*c, fn);
}

void indexNodes(SceneNode& n, std::unordered_map<uint64_t, SceneNode*>& out) {
    out[n.uid] = &n;
    for (auto& c : n.children) indexNodes(*c, out);
}

std::string sanitizeFileName(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        const bool bad = c < 0x20 || c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' ||
                         c == '|' || c == '?' || c == '*';
        out.push_back(bad ? '_' : static_cast<char>(c));
    }
    // Windows sondaki nokta ve boşluğu siler; baştaki/sondaki boşluk da dosya adında istenmez.
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    size_t start = 0;
    while (start < out.size() && out[start] == ' ') ++start;
    return out.substr(start);
}

} // namespace

Look captureLook(const SceneNode& root, const std::vector<LightDesc>& lights, const EnvironmentDesc& environment,
                 std::string name, uint8_t parts, bool copyMaterials) {
    Look look;
    look.name = std::move(name);
    look.parts = static_cast<uint8_t>(parts & Look::AllParts);
    MaterialCopier copy(copyMaterials);
    forEachNode(root, [&](const SceneNode& n) {
        if (&n == &root) return; // kök sahnenin kendisi: görünürlüğü ve malzemesi yok
        if (look.has(Look::Materials) && hasMaterialSlot(n) && n.material)
            look.materials.emplace_back(n.uid, copy(n.material));
        if (look.has(Look::Visibility)) look.visibility.emplace_back(n.uid, n.visible);
    });
    if (look.has(Look::Environment)) {
        look.environment = environment;
        look.lights = lights;
    }
    return look;
}

LookApplyResult applyLook(const Look& look, SceneNode& root, std::vector<LightDesc>& lights,
                          EnvironmentDesc& environment, bool copyMaterials) {
    LookApplyResult r;
    std::unordered_map<uint64_t, SceneNode*> nodes;
    indexNodes(root, nodes);
    std::set<uint64_t> missing;
    if (look.has(Look::Materials)) {
        MaterialCopier copy(copyMaterials);
        for (const auto& [uid, mat] : look.materials) {
            auto it = nodes.find(uid);
            if (it == nodes.end() || !hasMaterialSlot(*it->second)) {
                missing.insert(uid);
                continue;
            }
            if (!mat) continue;
            it->second->material = copy(mat);
            ++r.materials;
        }
    }
    if (look.has(Look::Visibility)) {
        for (const auto& [uid, visible] : look.visibility) {
            auto it = nodes.find(uid);
            if (it == nodes.end()) {
                missing.insert(uid);
                continue;
            }
            if (it->second->visible != visible) {
                it->second->visible = visible;
                ++r.visibility;
            }
        }
    }
    if (look.has(Look::Environment)) {
        environment = look.environment;
        lights = look.lights;
        r.environment = true;
    }
    r.missing = missing.size();
    return r;
}

std::vector<std::string> lookOutputPaths(const std::string& basePath, const std::vector<std::string>& names) {
    // Dizgeyle bölünür (std::filesystem değil): kullanıcının yazdığı ayırıcılar her platformda korunur.
    const size_t slash = basePath.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? std::string() : basePath.substr(0, slash + 1);
    const std::string file = basePath.substr(dir.size());
    const size_t dot = file.find_last_of('.');
    const std::string stem = dot == std::string::npos || dot == 0 ? file : file.substr(0, dot);
    const std::string ext = stem.size() == file.size() ? std::string() : file.substr(dot);
    std::vector<std::string> out;
    std::set<std::string> used;
    for (size_t i = 0; i < names.size(); ++i) {
        std::string label = sanitizeFileName(names[i]);
        if (label.empty()) label = "Varyasyon " + std::to_string(i + 1);
        std::string candidate = stem + "_" + label;
        for (int k = 2; used.count(candidate) > 0; ++k) candidate = stem + "_" + label + "_" + std::to_string(k);
        used.insert(candidate);
        out.push_back(dir + candidate + ext);
    }
    return out;
}

} // namespace photon

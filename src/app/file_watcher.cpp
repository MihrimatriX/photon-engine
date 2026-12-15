// file_watcher.cpp — Sahnedeki içe aktarılmış model dosyaları için mtime yoklayıcısı (F4.34).
// Bkz. file_watcher.h.
#include "app/file_watcher.h"

#include "core/platform/path.h"

#include <functional>
#include <unordered_set>

namespace photon {

namespace {

void collectSourceNodes(const SceneNode& root, std::vector<const SceneNode*>& out) {
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (!n.sourcePath.empty()) out.push_back(&n);
        for (const auto& c : n.children)
            if (c) walk(*c);
    };
    walk(root);
}

} // namespace

void SceneFileWatcher::sync(const SceneGraph& graph) {
    m_mtimes.clear();
    if (!graph.root()) return;
    std::vector<const SceneNode*> nodes;
    collectSourceNodes(*graph.root(), nodes);
    std::error_code ec;
    for (const SceneNode* n : nodes) {
        const auto p = pathFromUtf8(n->sourcePath);
        if (std::filesystem::is_regular_file(p, ec)) {
            const auto t = std::filesystem::last_write_time(p, ec);
            if (!ec) m_mtimes[n->uid] = t;
        }
    }
}

std::vector<SceneFileWatcher::ChangedEntry> SceneFileWatcher::poll(const SceneGraph& graph) {
    std::vector<ChangedEntry> changed;
    if (!graph.root()) {
        m_mtimes.clear();
        return changed;
    }
    std::vector<const SceneNode*> nodes;
    collectSourceNodes(*graph.root(), nodes);
    std::unordered_set<uint64_t> alive;
    std::error_code ec;
    for (const SceneNode* n : nodes) {
        alive.insert(n->uid);
        const auto p = pathFromUtf8(n->sourcePath);
        if (!std::filesystem::is_regular_file(p, ec)) continue;
        const auto t = std::filesystem::last_write_time(p, ec);
        if (ec) continue;
        auto it = m_mtimes.find(n->uid);
        if (it == m_mtimes.end()) {
            // İlk kez görülen kaynak: temel zaman damgasını kaydet, tetikleme.
            m_mtimes.emplace(n->uid, t);
        } else if (t != it->second) {
            it->second = t;
            changed.push_back(ChangedEntry{n->uid, n->sourcePath});
        }
    }
    for (auto it = m_mtimes.begin(); it != m_mtimes.end();) {
        if (!alive.count(it->first)) it = m_mtimes.erase(it);
        else ++it;
    }
    return changed;
}

} // namespace photon

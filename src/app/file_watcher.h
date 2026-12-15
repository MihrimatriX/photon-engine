// file_watcher.h — Sahnedeki içe aktarılmış model dosyalarının değişiklik izlemesi (F4.34).
// Harici OS izleyici bağımlılığı olmadan std::filesystem::last_write_time yoklamasıyla
// çalışır; değişiklik algılanınca (bir kez bildirilip yeni zaman damgası kaydedilerek)
// uygulamanın reimportSource() çağrısını tetikler.
#pragma once

#include "scene/scene_graph.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace photon {

class SceneFileWatcher {
public:
    struct ChangedEntry {
        uint64_t nodeUid = 0;
        std::string path;
    };

    /// Sahne ağacındaki tüm sourcePath taşıyan düğümlerin mevcut değiştirilme zamanlarını
    /// kaydeder (yeniden yükleme tetiklemeden temel durum oluşturur).
    void sync(const SceneGraph& graph);

    /// Sahnedeki izlenen dosyaları yoklar; son kayıttan daha yeni olanları döner ve
    /// zaman damgalarını günceller.
    std::vector<ChangedEntry> poll(const SceneGraph& graph);

    void clear() { m_mtimes.clear(); }
    size_t watchedCount() const { return m_mtimes.size(); }

private:
    std::unordered_map<uint64_t, std::filesystem::file_time_type> m_mtimes;
};

} // namespace photon

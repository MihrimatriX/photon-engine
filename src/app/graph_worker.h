// graph_worker.h — Atölyedeki düğüm grafiğinin arka plan hesabı: her değişiklikte önce hızlı taslak ve düğüm
// küçük resimleri, kullanıcı durunca da tam kaliteli önizleme dokuları. UI iş parçacığı sonucu her karede yoklar.
#pragma once

#include "scene/material_graph.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace photon {

class GraphWorker {
public:
    static constexpr int kThumb = 96;
    struct Result {
        uint64_t rev = 0;
        bool final = false; ///< taslak değil
        GraphMaps maps;
        /// Dosyadan gelen dokular bu kopyada yüklüdür; yaşadığı sürece aynı yolu malzemeye koymak anlıktır.
        std::shared_ptr<DisneyMaterial> warm;
        std::vector<std::pair<int, std::vector<uint8_t>>> thumbs; ///< düğüm, kThumb² RGBA8 (yalnız taslakta)
        std::vector<std::pair<int, std::string>> problems;
    };
    ~GraphWorker() { stop(); }
    /// En son istek geçerlidir; süren tam kalite hesabı bırakılır.
    void request(std::shared_ptr<const MaterialGraph> graph, uint64_t rev);
    bool take(Result& out);
    void stop();

private:
    void threadMain();
    void publish(Result r);

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::shared_ptr<const MaterialGraph> m_next;
    uint64_t m_nextRev = 0;
    std::vector<Result> m_ready; ///< en çok bir taslak ve bir son
    bool m_quit = false;
    std::atomic<bool> m_cancel{false};
};

} // namespace photon

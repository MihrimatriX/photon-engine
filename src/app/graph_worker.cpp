// graph_worker.cpp — Düğüm grafiğinin iki aşamalı hesabı.
#include "app/graph_worker.h"

#include <algorithm>
#include <chrono>

namespace photon {

void GraphWorker::request(std::shared_ptr<const MaterialGraph> graph, uint64_t rev) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_next = std::move(graph);
        m_nextRev = rev;
        m_cancel = true;
        if (!m_thread.joinable()) {
            m_quit = false;
            m_thread = std::thread([this] { threadMain(); });
        }
    }
    m_cv.notify_one();
}

bool GraphWorker::take(Result& out) {
    std::lock_guard<std::mutex> lk(m_mutex);
    if (m_ready.empty()) return false;
    out = std::move(m_ready.front());
    m_ready.erase(m_ready.begin());
    return true;
}

void GraphWorker::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_next.reset();
        m_cancel = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void GraphWorker::publish(Result r) {
    std::lock_guard<std::mutex> lk(m_mutex);
    // Alınmamış eski sonuçların yerine geçer; küçük resimler ancak yenisi varsa atılır.
    if (r.thumbs.empty() && !m_ready.empty()) r.thumbs = std::move(m_ready.back().thumbs);
    m_ready.clear();
    m_ready.push_back(std::move(r));
}

void GraphWorker::threadMain() {
    GraphBaker baker;
    std::shared_ptr<DisneyMaterial> warm; // bir önceki sonucun dosyaları: yeni hesap onları yeniden okumasın
    while (true) {
        std::shared_ptr<const MaterialGraph> graph;
        uint64_t rev = 0;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            m_cv.wait(lk, [&] { return m_quit || m_next; });
            if (m_quit) return;
            graph = std::move(m_next);
            rev = m_nextRev;
            m_cancel = false;
        }
        auto run = [&](int size, int samples, bool final, const std::atomic<bool>* cancel) {
            Result r;
            r.rev = rev;
            r.final = final;
            r.maps = baker.images(*graph, {size, samples, cancel});
            r.problems = baker.problems();
            if (cancel && cancel->load()) return false;
            r.warm = std::make_shared<DisneyMaterial>(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
            applyGraphMaps(*r.warm, r.maps);
            warm = r.warm;
            if (!final) r.thumbs = baker.thumbnails(*graph, kThumb);
            publish(std::move(r));
            return true;
        };
        try {
            run(384, 1, false, nullptr); // taslak her zaman biter: sürüklerken görüntü akar
            {
                std::unique_lock<std::mutex> lk(m_mutex);
                if (m_cv.wait_for(lk, std::chrono::milliseconds(220), [&] { return m_quit || m_next; })) continue;
            }
            run(std::clamp(graph->resolution > 0 ? graph->resolution : 1024, 256, 1024), 2, true, &m_cancel);
        } catch (const std::exception&) { // bellek yetmedi, dosya hesabın ortasında silindi...
            Result r;
            r.rev = rev;
            r.final = true;
            publish(std::move(r));
        }
    }
}

} // namespace photon

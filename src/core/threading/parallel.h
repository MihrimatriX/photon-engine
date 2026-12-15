// parallel.h — Görüntüyü karolara bölüp thread havuzunda paralel işleyen yardımcılar.
//
// parallelFor2D, W×H görüntüyü tileSize×tileSize karolara böler, merkezden dışa spiral
// sırayla dizer ve işçi sayısı kadar görev göndererek atomik iş çalma (work stealing)
// ile işler. Böylece binlerce future/kapanış (closure) tahsisi yapılmaz, merkezdeki
// ürün etkileşimli görünümde ilk milisaniyelerde netleşir ve `cancel` bayrağına anında
// yanıt verilir.
#pragma once

#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <vector>

namespace photon {

/// Uygulama ömrü boyunca yaşayan ortak havuz. Bir çekirdek UI thread'ine kalsın
/// diye işçi sayısı hardware_concurrency - 1 (en az 1).
inline ThreadPool& getThreadPool() {
    static ThreadPool pool(std::max(1u, std::thread::hardware_concurrency() > 1
                                           ? std::thread::hardware_concurrency() - 1
                                           : 1u));
    return pool;
}

/// Karoları merkezden dışa spiral sırasıyla atomik iş-çalma döngüsünde paralel işler.
/// Bir karo istisna atarsa diğer işçilerin bitmesi beklenir, sonra ilk istisna yeniden
/// fırlatılır (yığın belleği güvenliği).
/// @return Tüm karolar işlendiyse true; iptal edildiyse false.
inline bool parallelFor2D(int width, int height, const std::function<void(int, int, int, int)>& func,
                          int tileSize = 16, ThreadPool* poolOverride = nullptr,
                          const std::atomic<bool>* cancel = nullptr) {
    if (width <= 0 || height <= 0) {
        return true;
    }

    if (tileSize <= 0) {
        tileSize = 16;
    }

    struct Tile {
        int x0, x1, y0, y1;
        int dist2;
    };

    const int nx = (width + tileSize - 1) / tileSize;
    const int ny = (height + tileSize - 1) / tileSize;
    const int cx = width / 2;
    const int cy = height / 2;

    std::vector<Tile> tiles;
    tiles.reserve(static_cast<size_t>(nx) * static_cast<size_t>(ny));
    for (int y = 0; y < height; y += tileSize) {
        const int yEnd = std::min(y + tileSize, height);
        const int ty = (y + yEnd) / 2 - cy;
        for (int x = 0; x < width; x += tileSize) {
            const int xEnd = std::min(x + tileSize, width);
            const int tx = (x + xEnd) / 2 - cx;
            tiles.push_back(Tile{x, xEnd, y, yEnd, tx * tx + ty * ty});
        }
    }

    // Merkezden dışa sırala: etkileşimli viewport'ta odak noktası önce netleşir.
    std::stable_sort(tiles.begin(), tiles.end(),
                     [](const Tile& a, const Tile& b) { return a.dist2 < b.dist2; });

    ThreadPool& pool = poolOverride ? *poolOverride : getThreadPool();
    const size_t tileCount = tiles.size();
    const size_t workers = std::max<size_t>(1, std::min(tileCount, std::max<size_t>(1, pool.threadCount())));

    if (workers == 1) {
        for (const Tile& t : tiles) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return false;
            func(t.x0, t.x1, t.y0, t.y1);
        }
        return !(cancel && cancel->load(std::memory_order_relaxed));
    }

    std::atomic<size_t> nextTile{0};
    std::atomic<bool> failed{false};
    std::mutex errMutex;
    std::exception_ptr firstError;

    std::vector<std::future<void>> futures;
    futures.reserve(workers);
    for (size_t w = 0; w < workers; ++w) {
        futures.push_back(pool.submit([&]() {
            for (;;) {
                if ((cancel && cancel->load(std::memory_order_relaxed)) ||
                    failed.load(std::memory_order_relaxed)) {
                    return;
                }
                const size_t idx = nextTile.fetch_add(1, std::memory_order_relaxed);
                if (idx >= tileCount) return;
                const Tile& t = tiles[idx];
                try {
                    func(t.x0, t.x1, t.y0, t.y1);
                } catch (...) {
                    std::lock_guard<std::mutex> lock(errMutex);
                    if (!firstError) firstError = std::current_exception();
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
            }
        }));
    }

    for (auto& f : futures) f.get();
    if (firstError) std::rethrow_exception(firstError);
    return !(cancel && cancel->load(std::memory_order_relaxed));
}

} // namespace photon

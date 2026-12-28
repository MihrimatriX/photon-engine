// thumbnails.h — Kütüphane küçük resimleri: malzeme küreleri ve HDRI önizlemeleri.
//
// Malzeme küçük resimleri motorun kendisiyle (path tracer + OIDN) bir stüdyo
// ortamında render edilir; kütüphanede görünen küre son render'la birebir aynı
// fiziği kullanır. İş arka plan thread'inde yapılır, sonuçlar diske (kullanıcı
// önbellek klasörü) yazılır: ikinci açılışta anında yüklenir. OpenGL dokuları
// yalnız UI thread'inde (uploadReady) oluşturulur.
#pragma once

#include "scene/material_library.h"
#include "scene/document.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace photon {

class ThumbnailBaker {
public:
    ThumbnailBaker() = default;
    ~ThumbnailBaker();

    /// @param cacheDir  Disk önbelleği klasörü.
    /// @param studioHdr Malzeme küreleri için aydınlatma HDRI'ı (boşsa prosedürel).
    /// @p bundledDir: uygulamayla gelen hazır küçük resimler (assets/thumbs); bulunmayanlar render edilip
    /// @p cacheDir'e yazılır.
    void start(const std::string& cacheDir, const std::string& bundledDir, const std::string& studioHdr, EnvironmentCache* cache);
    void stop();

    void requestMaterial(const std::string& key, const MaterialPreset& preset, bool force = false);
    void requestEnvironment(const std::string& key, const std::string& hdrPath,
                            const Color3f& zenith, const Color3f& horizon);
    void requestSky(const std::string& key, const SkyParams& params);
    /// Kütüphanenin bütün malzeme kürelerini JPG olarak @p outDir'e yazar (assets/thumbs; bkz. --bake-thumbs).
    /// Pencere ve OpenGL istemez. Yazılan dosya sayısını döner.
    static int bakeLibrary(const std::string& assetsRoot, const std::string& outDir);
    /// Resim dosyası (doku kütüphanesi). Aynı anahtar bir kez istenir; okunamayan dosyanın dokusu olmaz.
    void requestImage(const std::string& key, const std::string& path);

    /// Biten işleri GL dokusuna çevirir (UI thread'i). Yeni doku geldiyse true.
    bool uploadReady();
    /// Önbellekteki tüm GL dokularını siler (GL bağlamı yok edilmeden önce, F8.5).
    void clearTextures();
    /// Anahtarın dokusu; henüz yoksa 0.
    unsigned int texture(const std::string& key) const;
    bool busy() const { return m_pending.load() > 0; }

    static constexpr int kMaterialSize = 160;

private:
    struct Job {
        std::string key;
        bool isMaterial = true;
        std::string imagePath; ///< doluysa resim dosyası
        MaterialPreset preset;
        std::string hdrPath;
        Color3f zenith, horizon;
        bool isSky = false;
        SkyParams sky;
        bool force = false;
    };
    struct Result {
        std::string key;
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
    };

    void threadMain();
    Result bakeMaterial(const Job& job);
    Result bakeEnvironment(const Job& job);
    Result bakeImage(const Job& job);

    std::string m_cacheDir, m_bundledDir;
    std::string m_studioHdr;
    std::string m_assetsRoot; ///< Dosya adı özetinde doku yolları buna göre yazılır
    bool m_writeJpg = false;  ///< bakeLibrary: önbellek PNG'si yerine JPG
    EnvironmentCache* m_envCache = nullptr;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<Job> m_jobs;
    std::vector<Result> m_done;
    bool m_quit = false;
    std::atomic<int> m_pending{0};
    std::map<std::string, unsigned int> m_textures;
    std::set<std::string> m_imagesRequested;
};

} // namespace photon

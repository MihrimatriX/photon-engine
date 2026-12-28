// render_history.h — Görüntü geçmişinin diskteki hâli (kullanıcı klasörü / history).
//
// Her görüntü üç dosyadır: <kimlik>.png (tam), <kimlik>_t.png (kart için küçük) ve <kimlik>.json (ad,
// bilgi, kamera, proje). JSON en son yazılır: yarım kalan bir kayıt listede görünmez. Sınıf GL ya da
// ImGui bilmez; çağrıları arka planda yapılabilir.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace photon {

struct HistoryEntry {
    std::string id;       ///< dosyaların ortak adı; sıralama anahtarıdır (tarih-saat + sıra)
    std::string name;
    std::string info;     ///< "1920 × 1080 · 256 örnek · 12 sn"
    std::string project;  ///< hangi proje açıkken alındı
    bool final = false;
    nlohmann::json camera;
};

class RenderHistory {
public:
    static constexpr size_t kMaxEntries = 60; ///< diskte tutulan görüntü; en eskiler silinir
    static constexpr int kThumbSide = 480;

    explicit RenderHistory(std::filesystem::path dir) : m_dir(std::move(dir)) {}

    /// Bu görüntü için kullanılmamış bir kimlik.
    std::string newId() const;
    /// Üç dosyayı yazar ve fazlasını siler. @p rgba satır 0 = üst.
    bool save(const HistoryEntry& e, const std::vector<uint8_t>& rgba, int w, int h) const;
    /// Yalnız bilgileri yeniden yazar (ad değişti).
    bool writeInfo(const HistoryEntry& e) const;
    void remove(const std::string& id) const;
    /// En yenisi başta. Bozuk ya da eksik kayıtlar atlanır.
    std::vector<HistoryEntry> list() const;

    /// Kart boyuna küçültülmüş kopya (uzun kenar kThumbSide).
    static std::vector<uint8_t> thumbnail(const std::vector<uint8_t>& rgba, int w, int h, int& tw, int& th);

    std::string imagePath(const std::string& id) const;
    std::string thumbPath(const std::string& id) const;
    const std::filesystem::path& dir() const { return m_dir; }

private:
    std::filesystem::path m_dir;
};

} // namespace photon

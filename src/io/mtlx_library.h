// mtlx_library.h — MaterialX standart kütüphanesi (nodedef'ler ve alt grafik tanımları).
//
// Düğüm grafiğindeki her düğüm bir nodedef'tir (ör. ND_multiply_color3FA). Kütüphane iki şey söyler:
//   * girişlerin türü ve varsayılan değeri (yazılmamış girişler için),
//   * düğümün nasıl tanımlandığı: kaynak kodlu "temel" düğüm mü (mtlx_graph.h buildPrimitive), yoksa
//     başka düğümlerden kurulmuş bir alt grafik mi (place2d, tiledimage, colorcorrect, hsvadjust, ...).
// Alt grafikli düğümler burada temel düğümlere açılır; böylece anlamları MaterialX'in kendi
// tanımıyla aynıdır ve elle yazılmış bir eşdeğere gerek kalmaz.
//
// MaterialX kitaplığı (MaterialXCore + MaterialXFormat) yalnız bu dosyanın .cpp'sinde kullanılır;
// başlık MaterialX türü içermez.
#pragma once

#include "io/mtlx_graph.h"

#include <memory>
#include <string>
#include <vector>

namespace photon::mtlx {

class Library {
public:
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    /// Standart kütüphaneyi ilk geçerli klasörden yükler (içinde "stdlib" olan bir "libraries"
    /// klasörü ya da onun üstü). Sonuç süreç boyunca önbelleklenir. Yüklenemezse nullptr.
    static std::shared_ptr<const Library> load(const std::vector<std::string>& searchPaths, std::string* error = nullptr);
    /// Standart kütüphanenin aranacağı yerler: PHOTON_MTLX_LIBRARIES, exe/materialx/libraries, kaynak ağacı.
    static std::vector<std::string> searchPaths();

    struct InputInfo {
        std::string type;
        std::string value;           ///< varsayılan değer dizgisi (boş olabilir)
        std::string defaultGeomProp; ///< "UV0", "Pobject", ... (değer yerine geometri girdisi)
    };
    bool input(const std::string& nodedef, const std::string& name, InputInfo& out) const;

    /// Yazılmamış girişin değeri: nodedef varsayılanı (sabit) ya da geometri girdisi (UV0 → texcoord).
    /// -1: giriş yok ya da varsayılanı pişirilemeyen bir geometri girdisi (ctx.unsupported'a yazılır).
    int defaultInput(BuildContext& ctx, const std::string& nodedef, const std::string& name, int components) const;

    /// Çıktının türü ("" → nodedef'in tek çıktısı).
    std::string outputType(const std::string& nodedef, const std::string& output) const;
    std::string category(const std::string& nodedef) const;

    /// nodedef'i @p id olan düğümü kurar: temel ise buildPrimitive, alt grafikli ise açılır.
    /// @p in düğüm örneğinin girişlerini çözer. -1: desteklenmeyen düğüm (ctx.unsupported'a yazılır).
    int buildNode(BuildContext& ctx, const std::string& id, const std::string& output, InputResolver& in,
                  int depth = 0) const;

    /// Kütüphanedeki nodedef sayısı (tanı için).
    size_t nodeDefCount() const;

    /// Kütüphanenin belgesi (MaterialX::Document); .mtlx okuyucusu düğümlerin tanımını burada bulur.
    std::shared_ptr<const void> document() const;

private:
    Library();
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace photon::mtlx

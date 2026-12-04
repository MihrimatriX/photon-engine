// brep_data.h — Kitaplıktan bağımsız NURBS B-rep tanımı: bir dosya biçimi okuyucusu (Rhino .3dm,
// openNURBS) kesin yüzeyleri buraya yazar, BrepMesher (Open CASCADE) onları üçgenler. Böylece iki
// büyük kitaplığın başlıkları aynı derleme birimine girmez.
//
// Kurallar ders kitabındaki (ve Open CASCADE'deki) gibidir:
//   • eğri/yüzey uçlarında kenetli (clamped) tam düğüm dizisi: kontrol noktası sayısı + derece + 1,
//   • kontrol noktaları Öklid koordinatında; ağırlıklar ayrı (boşsa rasyonel değil),
//   • bir yüzün ilk döngüsü dış sınırdır ve parametre uzayında saat yönünün tersinedir, iç
//     döngüler (delikler) saat yönündedir; yüz "reversed" ise normali yüzeyinkinin tersidir.
#pragma once

#include <vector>

namespace photon {

struct BrepNurbsCurve {
    int dim = 3;                 ///< 2: parametre uzayında (kırpma eğrisi), 3: uzayda (kenar)
    int degree = 1;
    std::vector<double> knots;   ///< tam dizi, azalmayan; tanım aralığı [knots[degree], knots[n]]
    std::vector<double> points;  ///< dim × n
    std::vector<double> weights; ///< n ya da boş
    int count() const { return dim > 0 ? static_cast<int>(points.size()) / dim : 0; }
    double first() const { return knots.empty() ? 0.0 : knots[static_cast<size_t>(degree)]; }
    double last() const { return knots.empty() ? 0.0 : knots[knots.size() - 1 - static_cast<size_t>(degree)]; }
};

struct BrepNurbsSurface {
    int degreeU = 1, degreeV = 1;
    int countU = 0, countV = 0;
    std::vector<double> knotsU, knotsV; ///< tam diziler (countU + degreeU + 1, countV + degreeV + 1)
    std::vector<double> points;         ///< 3 × countU × countV, U ana sıra: (i·countV + j)
    std::vector<double> weights;        ///< countU × countV ya da boş
};

/// Bir döngüdeki kırpma: kenarın yüzdeki izi. Eğri kırpmanın yönünde ve kendi tanım aralığındadır.
struct BrepTrim {
    enum class Kind { Edge, Singular };
    Kind kind = Kind::Edge;
    int edge = -1;         ///< Edge: BrepData::edges sırası
    bool reversed = false; ///< Edge: kırpma kenarın ters yönünde ilerler
    int vertex = -1;       ///< Singular: yüzeyin büzüldüğü nokta (küre kutbu)
    BrepNurbsCurve curve;  ///< dim = 2
};

struct BrepLoop {
    std::vector<BrepTrim> trims;
};

struct BrepFace {
    bool valid = false; ///< yüzey NURBS'e çevrilemediyse false (üçgenlenmez)
    BrepNurbsSurface surface;
    bool reversed = false;
    std::vector<BrepLoop> loops; ///< ilki dış sınır
};

struct BrepEdge {
    BrepNurbsCurve curve; ///< dim = 3; yönü v0 → v1
    int v0 = -1, v1 = -1;
    double tolerance = 0.0;
};

struct BrepVertex {
    double p[3] = {0.0, 0.0, 0.0};
    double tolerance = 0.0;
};

struct BrepData {
    std::vector<BrepVertex> vertices;
    std::vector<BrepEdge> edges;
    std::vector<BrepFace> faces;
    double tolerance = 1e-3; ///< modelin mutlak toleransı (model biriminde)
};

} // namespace photon

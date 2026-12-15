// rhino_loader.cpp — Rhino .3dm → ImportedModel (openNURBS). Bkz. rhino_loader.h.
#include "io/rhino_loader.h"

#include "core/math/constants.h"
#include "core/platform/path.h"
#include "io/brep_data.h"
#include "materials/disney.h"
#ifdef PHOTON_HAS_OCCT
#include "io/brep_mesher.h"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// openNURBS en sonda: Windows'ta <windows.h>'ı içerir, makroları önceki başlıklara dokunmasın.
#include "opennurbs_public.h"

namespace photon {

bool RhinoLoader::available() { return true; }

namespace {

/// openNURBS'ün süreç geneli durumu (yazı tipleri, ON::Begin) tek seferde kurulur; okumalar sırayla.
std::mutex gRhinoMutex;
std::once_flag gRhinoInit;

/// openNURBS'ün CMake'i statik kitaplığı da OPENNURBS_EXPORTS ile derler; o yüzden ON::Begin()'in
/// "statik bağlamada sınıf tanımlarını zorla bağla" bölümü derlenmez. Dosya okuyucu nesneleri sınıf
/// kimliğinden (ON_ClassId) üretir: hiçbir yerden çağrılmayan bir sınıfın nesne dosyası bağlanmazsa o
/// türdeki nesneler sessizce okunmaz. Aynı liste burada çağrılır.
void linkClassIds() {
    const ON_Object* p = nullptr;
    (void)ON_Object::Cast(p), (void)ON_3dmObjectAttributes::Cast(p), (void)ON_Bitmap::Cast(p);
    (void)ON_EmbeddedBitmap::Cast(p), (void)ON_WindowsBitmap::Cast(p), (void)ON_WindowsBitmapEx::Cast(p);
    (void)ON_DimStyle::Cast(p), (void)ON_DocumentUserStringList::Cast(p), (void)ON_TextStyle::Cast(p);
    (void)ON_Geometry::Cast(p), (void)ON_Annotation::Cast(p), (void)ON_Text::Cast(p), (void)ON_Leader::Cast(p);
    (void)ON_Dimension::Cast(p), (void)ON_DimLinear::Cast(p), (void)ON_DimAngular::Cast(p);
    (void)ON_DimRadial::Cast(p), (void)ON_DimOrdinate::Cast(p), (void)ON_Centermark::Cast(p);
    (void)ON_Brep::Cast(p), (void)ON_BrepLoop::Cast(p), (void)ON_Curve::Cast(p), (void)ON_ArcCurve::Cast(p);
    (void)ON_CurveOnSurface::Cast(p), (void)ON_CurveProxy::Cast(p), (void)ON_BrepEdge::Cast(p);
    (void)ON_BrepTrim::Cast(p), (void)ON_LineCurve::Cast(p), (void)ON_NurbsCurve::Cast(p);
    (void)ON_PolyCurve::Cast(p), (void)ON_PolylineCurve::Cast(p), (void)ON_DetailView::Cast(p);
    (void)ON_Hatch::Cast(p), (void)ON_InstanceDefinition::Cast(p), (void)ON_InstanceRef::Cast(p);
    (void)ON_Light::Cast(p), (void)ON_Mesh::Cast(p), (void)ON_MeshComponentRef::Cast(p);
    (void)ON_MorphControl::Cast(p), (void)ON_NurbsCage::Cast(p), (void)ON_Point::Cast(p);
    (void)ON_BrepVertex::Cast(p), (void)ON_PointCloud::Cast(p), (void)ON_PointGrid::Cast(p);
    (void)ON_Surface::Cast(p), (void)ON_Extrusion::Cast(p), (void)ON_NurbsSurface::Cast(p);
    (void)ON_PlaneSurface::Cast(p), (void)ON_ClippingPlaneSurface::Cast(p), (void)ON_RevSurface::Cast(p);
    (void)ON_SumSurface::Cast(p), (void)ON_SurfaceProxy::Cast(p), (void)ON_BrepFace::Cast(p);
    (void)ON_OffsetSurface::Cast(p), (void)ON_TextDot::Cast(p), (void)ON_Viewport::Cast(p);
    (void)ON_Group::Cast(p), (void)ON_HatchPattern::Cast(p), (void)ON_HistoryRecord::Cast(p);
    (void)ON_Layer::Cast(p), (void)ON_Linetype::Cast(p), (void)ON_Material::Cast(p), (void)ON_Texture::Cast(p);
    (void)ON_TextureMapping::Cast(p), (void)ON_UserData::Cast(p), (void)ON_UnknownUserData::Cast(p);
    (void)ON_UserStringList::Cast(p), (void)ON_SubD::Cast(p), (void)ON_EmbeddedFile::Cast(p);
}

std::string utf8(const ON_wString& s) {
    const ON_String u(s); // UTF-8
    const char* p = static_cast<const char*>(u);
    std::string out = p ? std::string(p) : std::string();
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    return out;
}

struct UuidHash {
    size_t operator()(const ON_UUID& u) const {
        uint64_t a = 0, b = 0;
        std::memcpy(&a, &u, 8);
        std::memcpy(&b, reinterpret_cast<const unsigned char*>(&u) + 8, 8);
        return std::hash<uint64_t>()(a ^ (b * 0x9E3779B97F4A7C15ull));
    }
};

float srgbToLinear(float c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
Color3f linear(const ON_Color& c) {
    return Color3f(srgbToLinear(static_cast<float>(c.FractionRed())), srgbToLinear(static_cast<float>(c.FractionGreen())),
                   srgbToLinear(static_cast<float>(c.FractionBlue())));
}
// Rhino renkleri (PBR dahil) ekrandaki sRGB değerleridir; doğrusal iş akışı onları gama 2.2 ile açar.
Color3f linear(const ON_4fColor& c) {
    return Color3f(srgbToLinear(c.Red()), srgbToLinear(c.Green()), srgbToLinear(c.Blue()));
}

// ── Kesin yüzeyler → BrepData ───────────────────────────────────────────────────────────────

/// openNURBS eğrisi → kenetli tam düğüm dizili NURBS. openNURBS her uçta bir "fazla" düğümü yazmaz
/// (düğüm sayısı = derece + kontrol noktası − 1); kenetlendikten sonra uç düğümler yinelenir.
bool nurbsCurve(const ON_NurbsCurve& src, int dim, BrepNurbsCurve& out) {
    ON_NurbsCurve c(src);
    if (c.CVCount() < 2 || c.Order() < 2) return false;
    if (!c.IsClamped(2)) c.ClampEnd(2);
    const int order = c.Order(), n = c.CVCount(), kc = c.KnotCount();
    out.dim = dim;
    out.degree = order - 1;
    out.knots.assign(static_cast<size_t>(n + order), 0.0);
    out.knots[0] = c.Knot(0);
    for (int i = 0; i < kc; ++i) out.knots[static_cast<size_t>(i) + 1] = c.Knot(i);
    out.knots.back() = c.Knot(kc - 1);
    out.points.assign(static_cast<size_t>(n * dim), 0.0);
    out.weights.clear();
    const bool rational = c.IsRational();
    if (rational) out.weights.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        ON_3dPoint p;
        if (!c.GetCV(i, p)) return false;
        for (int k = 0; k < dim; ++k) out.points[static_cast<size_t>(i * dim + k)] = p[k];
        if (rational) out.weights[static_cast<size_t>(i)] = c.Weight(i);
    }
    return true;
}

bool nurbsSurface(const ON_NurbsSurface& src, BrepNurbsSurface& out) {
    ON_NurbsSurface s(src);
    for (int dir = 0; dir < 2; ++dir) {
        if (s.CVCount(dir) < 2 || s.Order(dir) < 2) return false;
        if (!s.IsClamped(dir, 2)) s.ClampEnd(dir, 2);
    }
    out.degreeU = s.Order(0) - 1;
    out.degreeV = s.Order(1) - 1;
    out.countU = s.CVCount(0);
    out.countV = s.CVCount(1);
    auto knots = [&](int dir, std::vector<double>& k) {
        const int kc = s.KnotCount(dir);
        k.assign(static_cast<size_t>(s.CVCount(dir) + s.Order(dir)), 0.0);
        k[0] = s.Knot(dir, 0);
        for (int i = 0; i < kc; ++i) k[static_cast<size_t>(i) + 1] = s.Knot(dir, i);
        k.back() = s.Knot(dir, kc - 1);
    };
    knots(0, out.knotsU);
    knots(1, out.knotsV);
    const bool rational = s.IsRational();
    out.points.assign(static_cast<size_t>(3 * out.countU * out.countV), 0.0);
    out.weights.clear();
    if (rational) out.weights.resize(static_cast<size_t>(out.countU * out.countV));
    for (int i = 0; i < out.countU; ++i)
        for (int j = 0; j < out.countV; ++j) {
            ON_3dPoint p;
            if (!s.GetCV(i, j, p)) return false;
            const size_t o = static_cast<size_t>(i * out.countV + j);
            out.points[3 * o] = p.x;
            out.points[3 * o + 1] = p.y;
            out.points[3 * o + 2] = p.z;
            if (rational) out.weights[o] = s.Weight(i, j);
        }
    return true;
}

double validTolerance(double t) { return (ON_IsValid(t) && t > 0.0) ? t : 0.0; }

/// Kırpmanın parametre eğrisi. Yüzeyin NURBS biçimi aynı parametreyle (rc = 1) gelmişse kırpmanın
/// NURBS biçimi; değilse (dönel yüzey, açı ↔ rasyonel parametre) kırpma örneklenip her nokta NURBS
/// parametresine taşınır ve kırık çizgi olur (sınır noktaları yine 3B kenardan gelir).
bool trimCurve(const ON_BrepFace& face, const ON_BrepTrim& trim, int surfaceRc, BrepNurbsCurve& out) {
    if (surfaceRc == 1) {
        ON_NurbsCurve nc;
        return trim.GetNurbForm(nc) > 0 && nurbsCurve(nc, 2, out);
    }
    const ON_Interval dom = trim.Domain();
    if (!dom.IsIncreasing()) return false;
    const int samples = std::clamp(8 * std::max(1, trim.SpanCount()), 16, 256);
    out.dim = 2;
    out.degree = 1;
    out.points.clear();
    out.weights.clear();
    out.knots.clear();
    out.knots.push_back(dom[0]);
    for (int k = 0; k <= samples; ++k) {
        const double t = dom.ParameterAt(static_cast<double>(k) / samples);
        const ON_3dPoint uv = trim.PointAt(t);
        double s = 0.0, u = 0.0;
        if (!face.GetNurbFormParameterFromSurfaceParameter(uv.x, uv.y, &s, &u)) return false;
        out.points.push_back(s);
        out.points.push_back(u);
        out.knots.push_back(t);
    }
    out.knots.push_back(dom[1]);
    return true;
}

/// ON_Brep → BrepData. Çevrilemeyen yüzler valid = false kalır.
[[maybe_unused]] void brepData(const ON_Brep& b, double tolerance, BrepData& d) {
    d.tolerance = tolerance;
    d.vertices.resize(static_cast<size_t>(b.m_V.Count()));
    for (int i = 0; i < b.m_V.Count(); ++i) {
        const ON_BrepVertex& v = b.m_V[i];
        BrepVertex& o = d.vertices[static_cast<size_t>(i)];
        o.p[0] = v.point.x;
        o.p[1] = v.point.y;
        o.p[2] = v.point.z;
        o.tolerance = validTolerance(v.m_tolerance);
    }
    d.edges.resize(static_cast<size_t>(b.m_E.Count()));
    for (int i = 0; i < b.m_E.Count(); ++i) {
        const ON_BrepEdge& e = b.m_E[i];
        BrepEdge& o = d.edges[static_cast<size_t>(i)];
        o.v0 = e.m_vi[0];
        o.v1 = e.m_vi[1];
        o.tolerance = validTolerance(e.m_tolerance);
        ON_NurbsCurve nc;
        if (e.GetNurbForm(nc) <= 0 || !nurbsCurve(nc, 3, o.curve)) o.curve = BrepNurbsCurve{};
    }
    d.faces.resize(static_cast<size_t>(b.m_F.Count()));
    for (int fi = 0; fi < b.m_F.Count(); ++fi) {
        const ON_BrepFace& f = b.m_F[fi];
        BrepFace& o = d.faces[static_cast<size_t>(fi)];
        ON_NurbsSurface ns;
        const int rc = f.GetNurbForm(ns);
        if (rc <= 0 || !nurbsSurface(ns, o.surface)) continue;
        o.reversed = f.m_bRev;
        bool ok = true;
        for (int li = 0; li < f.m_li.Count() && ok; ++li) {
            const int loopIndex = f.m_li[li];
            if (loopIndex < 0 || loopIndex >= b.m_L.Count()) continue;
            const ON_BrepLoop& loop = b.m_L[loopIndex];
            if (loop.m_type != ON_BrepLoop::outer && loop.m_type != ON_BrepLoop::inner) continue;
            BrepLoop out;
            for (int k = 0; k < loop.m_ti.Count() && ok; ++k) {
                const int ti = loop.m_ti[k];
                if (ti < 0 || ti >= b.m_T.Count()) {
                    ok = false;
                    break;
                }
                const ON_BrepTrim& t = b.m_T[ti];
                BrepTrim tr;
                if (t.m_type == ON_BrepTrim::singular) {
                    tr.kind = BrepTrim::Kind::Singular;
                    tr.vertex = t.m_vi[0];
                } else if (t.m_ei >= 0) {
                    tr.kind = BrepTrim::Kind::Edge;
                    tr.edge = t.m_ei;
                    tr.reversed = t.m_bRev3d;
                } else {
                    continue; // yüzey üzerinde eğri/nokta: sınır değil
                }
                if (!trimCurve(f, t, rc, tr.curve)) {
                    ok = false;
                    break;
                }
                out.trims.push_back(std::move(tr));
            }
            if (loop.m_type == ON_BrepLoop::outer)
                o.loops.insert(o.loops.begin(), std::move(out));
            else
                o.loops.push_back(std::move(out));
        }
        o.valid = ok && !o.loops.empty();
    }
}

// ── Meshler ─────────────────────────────────────────────────────────────────────────────────

void addOnMesh(const ON_Mesh& m, MeshBuilder& b) {
    const int nv = m.VertexCount();
    const bool hasN = m.HasVertexNormals() && m.m_N.Count() == nv;
    const bool hasT = m.m_T.Count() == nv;
    auto corner = [&](int i) {
        const ON_3dPoint p = m.Vertex(i);
        Vec3f n(0.0f);
        if (hasN) n = Vec3f(m.m_N[i].x, m.m_N[i].y, m.m_N[i].z);
        Vec2f uv(0.0f);
        if (hasT) uv = Vec2f(m.m_T[i].x, 1.0f - m.m_T[i].y);
        b.addCorner(Vec3f(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)), n, uv);
    };
    for (int fi = 0; fi < m.m_F.Count(); ++fi) {
        const ON_MeshFace& f = m.m_F[fi];
        bool ok = true;
        for (int k = 0; k < 4; ++k) ok = ok && f.vi[k] >= 0 && f.vi[k] < nv;
        if (!ok) continue;
        corner(f.vi[0]);
        corner(f.vi[1]);
        corner(f.vi[2]);
        if (f.IsQuad()) {
            corner(f.vi[0]);
            corner(f.vi[2]);
            corner(f.vi[3]);
        }
    }
}

[[maybe_unused]] double meshArea(const ON_Mesh* m) {
    if (!m) return 0.0;
    const int nv = m->VertexCount();
    double area = 0.0;
    auto tri = [&](int a, int b, int c) {
        const ON_3dPoint p = m->Vertex(a), q = m->Vertex(b), r = m->Vertex(c);
        area += 0.5 * ON_CrossProduct(q - p, r - p).Length();
    };
    for (int fi = 0; fi < m->m_F.Count(); ++fi) {
        const ON_MeshFace& f = m->m_F[fi];
        bool ok = true;
        for (int k = 0; k < 4; ++k) ok = ok && f.vi[k] >= 0 && f.vi[k] < nv;
        if (!ok) continue;
        tri(f.vi[0], f.vi[1], f.vi[2]);
        if (f.IsQuad()) tri(f.vi[0], f.vi[2], f.vi[3]);
    }
    return area;
}

// ── SubD ───────────────────────────────────────────────────────────────────────────────────

/// Dörtgenin köşe doku koordinatları (yüz köşe sırasında).
using QuadUv = std::array<ON_2dPoint, 4>;

/// Catmull-Clark bölmesinde n kenarlı yüzün i. alt dörtgeninin köşeleri (openNURBS sırası):
/// [kenar(i−1) ortası, köşe i, kenar(i) ortası, yüz merkezi]. c: yüzün köşe koordinatları.
QuadUv subQuadUv(const std::vector<ON_2dPoint>& c, size_t i) {
    const size_t n = c.size();
    ON_2dPoint center(0.0, 0.0);
    for (const ON_2dPoint& p : c) center += p;
    center = center / static_cast<double>(n);
    const ON_2dPoint& prev = c[(i + n - 1) % n];
    const ON_2dPoint& next = c[(i + 1) % n];
    return {ON_2dPoint::Midpoint(prev, c[i]), c[i], ON_2dPoint::Midpoint(c[i], next), center};
}

/// İlk bölmede oluşan alt dörtgenlerin doku koordinatları, Rhino'nun SubD doku türüne göre:
/// paketli (varsayılan; yüzün paket dikdörtgeni, yoksa birim kare), paketsiz (birim kare) ya da yüz
/// doku noktaları. Eşlemeden (FromMapping) gelenler ve diğerleri sıfırdır.
void levelOneUv(const ON_SubD& subd, std::vector<QuadUv>& out) {
    const ON_SubDTextureCoordinateType type = subd.TextureCoordinateType();
    const bool packed = type == ON_SubDTextureCoordinateType::Packed || type == ON_SubDTextureCoordinateType::Unset;
    const bool unpacked = type == ON_SubDTextureCoordinateType::Unpacked;
    const bool points = type == ON_SubDTextureCoordinateType::FromFaceTexturePoints;
    ON_SubDFaceIterator fit(subd);
    for (const ON_SubDFace* f = fit.FirstFace(); f; f = fit.NextFace()) {
        const unsigned n = f->EdgeCount();
        std::vector<ON_2dPoint> c(n, ON_2dPoint::Origin);
        if (points && f->TexturePointsAreSet()) {
            for (unsigned k = 0; k < n; ++k) {
                const ON_3dPoint t = f->TexturePoint(k);
                c[k] = ON_2dPoint(t.x, t.y);
            }
        } else if ((packed && f->PackRectIsSet()) && n != 4) {
            // Üçgen ve n-gen: her alt dörtgen yüz dikdörtgeninin bir parçası (Rhino'nun parça dikdörtgeni).
            for (unsigned i = 0; i < n; ++i) {
                ON_2dPoint r[4];
                if (!f->GetMeshFragmentPackRectCorners(false, i, r)) {
                    out.push_back({ON_2dPoint::Origin, ON_2dPoint::Origin, ON_2dPoint::Origin, ON_2dPoint::Origin});
                    continue;
                }
                double x0 = r[0].x, x1 = r[0].x, y0 = r[0].y, y1 = r[0].y;
                for (const ON_2dPoint& q : r) {
                    x0 = std::min(x0, q.x);
                    x1 = std::max(x1, q.x);
                    y0 = std::min(y0, q.y);
                    y1 = std::max(y1, q.y);
                }
                // Köşe i → (x0, y0); yüz yönünde dönen dörtgen: [orta(i−1), köşe i, orta(i), merkez].
                out.push_back({ON_2dPoint(x0, y1), ON_2dPoint(x0, y0), ON_2dPoint(x1, y0), ON_2dPoint(x1, y1)});
            }
            continue;
        } else if (packed && f->PackRectIsSet()) {
            for (unsigned k = 0; k < 4; ++k) c[k] = f->PackRectCorner(false, static_cast<int>(k));
        } else if (packed || unpacked) {
            if (n == 4) {
                c = {ON_2dPoint(0, 0), ON_2dPoint(1, 0), ON_2dPoint(1, 1), ON_2dPoint(0, 1)};
            } else {
                for (unsigned k = 0; k < n; ++k) {
                    const double a = 2.0 * ON_PI * k / n;
                    c[k] = ON_2dPoint(0.5 + 0.5 * std::cos(a), 0.5 + 0.5 * std::sin(a));
                }
            }
        }
        for (unsigned i = 0; i < n; ++i) out.push_back(subQuadUv(c, i));
    }
}

/// SubD: Catmull-Clark bölme + limit yüzeyi noktaları ve normalleri. Yüz malzeme kanalına göre gruplu.
/// Doku koordinatları ilk düzeyin yüzlerinden bölmeler boyunca taşınır (openNURBS her yüzün alt
/// dörtgenlerini sırayla ekler); sıra tutmazsa UV'siz kalır.
bool meshSubD(const ON_SubD& subd, unsigned levels, std::map<int, MeshBuilder>& byChannel) {
    ON_SubD c(subd);
    while (levels > 1 && c.GlobalSubdivideQuadCount(levels) > 4000000u) --levels;
    std::vector<QuadUv> uv;
    levelOneUv(c, uv);
    for (unsigned level = 0; level < levels; ++level) {
        if (!c.GlobalSubdivide(1)) return false;
        if (level == 0) continue;
        std::vector<QuadUv> next;
        next.reserve(uv.size() * 4);
        for (const QuadUv& q : uv) {
            const std::vector<ON_2dPoint> corners(q.begin(), q.end());
            for (size_t i = 0; i < 4; ++i) next.push_back(subQuadUv(corners, i));
        }
        uv.swap(next);
    }
    if (uv.size() != c.FaceCount()) uv.clear();
    ON_SubDFaceIterator fit(c);
    bool any = false;
    size_t index = 0;
    for (const ON_SubDFace* f = fit.FirstFace(); f; f = fit.NextFace(), ++index) {
        const unsigned n = f->EdgeCount();
        if (n < 3) continue;
        MeshBuilder& b = byChannel[f->MaterialChannelIndex()];
        std::vector<Vec3f> p(n), nn(n);
        std::vector<Vec2f> t(n, Vec2f(0.0f));
        bool ok = true;
        for (unsigned k = 0; k < n; ++k) {
            const ON_SubDVertex* v = f->Vertex(k);
            if (!v) {
                ok = false;
                break;
            }
            const ON_3dPoint q = v->SurfacePoint();
            const ON_3dVector d = v->SurfaceNormal(f, true);
            p[k] = Vec3f(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z));
            nn[k] = d.IsValid() ? Vec3f(static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.z)) : Vec3f(0.0f);
            if (!uv.empty() && n == 4)
                t[k] = Vec2f(static_cast<float>(uv[index][k].x), 1.0f - static_cast<float>(uv[index][k].y));
        }
        if (!ok) continue;
        for (unsigned k = 1; k + 1 < n; ++k) {
            b.addCorner(p[0], nn[0], t[0]);
            b.addCorner(p[k], nn[k], t[k]);
            b.addCorner(p[k + 1], nn[k + 1], t[k + 1]);
        }
        any = true;
    }
    return any;
}

unsigned subdLevels(CadQuality q) {
    switch (q) {
    case CadQuality::Draft: return 2;
    case CadQuality::Fine: return 4;
    case CadQuality::Ultra: return 5;
    case CadQuality::Normal:
    default: return 3;
    }
}

// ── Model ──────────────────────────────────────────────────────────────────────────────────

struct Piece {
    std::shared_ptr<TriangleMesh> mesh;
    int channel = 0; ///< 0: nesnenin malzemesi; > 0: yüzün malzeme kanalı
};

struct Object {
    const ON_Geometry* geometry = nullptr;
    const ON_3dmObjectAttributes* attributes = nullptr;
};

/// Bir geometri nesnesinin üçgenleri: blok örnekleri arasında paylaşılır.
struct Geom {
    const ON_Brep* brep = nullptr;          ///< üçgenlenecek B-rep (Brep, ya da ekstrüzyon/yüzeyin Brep biçimi)
    std::unique_ptr<ON_Brep> ownedBrep;
    const ON_Mesh* objectRenderMesh = nullptr; ///< ekstrüzyon: tüm nesnenin render meshi
    bool preferRenderMesh = false;           ///< özel doku eşlemesi: dosyadaki mesh doğru UV'yi taşır
    int mesher = -1;
    bool built = false;
    std::vector<Piece> pieces;
};

struct Ctx {
    ONX_Model& model;
    std::filesystem::path dir;
    CadQuality quality;
    double tolerance = 0.001;
    ImportedModel out;
    std::unordered_map<ON_UUID, Object, UuidHash> objects;
    std::unordered_map<ON_UUID, Geom, UuidHash> geoms;
    std::unordered_map<std::string, std::shared_ptr<Material>> materials;
    std::unordered_map<std::string, std::string> embeddedTextures; ///< küçük harfli yol/ad → önbellek yolu
    std::set<std::string> missingTextures;
    size_t renderMeshFaces = 0;   ///< Open CASCADE yerine dosyadaki meshi kullanılan yüz
    size_t missingFaces = 0;      ///< hiç üçgeni olmayan yüz
    size_t meshlessObjects = 0;   ///< Open CASCADE'siz derlemede meshi olmayan NURBS nesnesi
    size_t unsupportedLights = 0; ///< desteklenmeyen/ortam Rhino ışığı
    int unnamed = 0;
#ifdef PHOTON_HAS_OCCT
    BrepMesher mesher;
#endif

    Ctx(ONX_Model& m, std::filesystem::path d, CadQuality q) : model(m), dir(std::move(d)), quality(q) {}

    std::string nextName(const char* prefix) { return std::string(prefix) + " " + std::to_string(++unnamed); }

    static std::string normalizeKey(std::string s) {
        for (char& c : s) {
            if (c == '\\') c = '/';
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    }

    static std::string baseNameOf(const std::string& pathStr) {
        const size_t slash = pathStr.find_last_of("/\\");
        return slash == std::string::npos ? pathStr : pathStr.substr(slash + 1);
    }

    /// .3dm içine gömülü doku/bitmap bileşenlerini önbelleğe çıkarır (F4.20).
    void indexEmbeddedTextures() {
        auto registerEntry = [&](const std::string& rawName, const std::string& cached) {
            if (cached.empty() || rawName.empty()) return;
            const std::string fullKey = normalizeKey(rawName);
            const std::string baseKey = normalizeKey(baseNameOf(rawName));
            if (!fullKey.empty()) embeddedTextures.emplace(fullKey, cached);
            if (!baseKey.empty()) embeddedTextures.emplace(baseKey, cached);
        };

        // Modern Rhino 6/7/8 gömülü dosyaları (ON_EmbeddedFile)
        ONX_ModelComponentIterator efit(model, ON_ModelComponent::Type::EmbeddedFile);
        for (const ON_ModelComponent* mc = efit.FirstComponent(); mc; mc = efit.NextComponent()) {
            const ON_EmbeddedFile* ef = ON_EmbeddedFile::Cast(mc);
            if (!ef || ef->Error() || ef->Length() == 0) continue;
            ON_Buffer buf;
            if (!ef->SaveToBuffer(buf) || buf.Size() == 0) continue;
            std::vector<unsigned char> bytes(static_cast<size_t>(buf.Size()));
            buf.SeekFromStart(0);
            if (buf.Read(buf.Size(), bytes.data()) != buf.Size()) continue;
            const std::string cached = cacheEmbeddedTexture(bytes.data(), bytes.size());
            registerEntry(utf8(ef->Filename()), cached);
            registerEntry(utf8(ef->Name()), cached);
        }

        // Eski Rhino gömülü bitmap bileşenleri (ON_EmbeddedBitmap)
        ONX_ModelComponentIterator imit(model, ON_ModelComponent::Type::Image);
        for (const ON_ModelComponent* mc = imit.FirstComponent(); mc; mc = imit.NextComponent()) {
            const ON_EmbeddedBitmap* eb = ON_EmbeddedBitmap::Cast(mc);
            if (!eb || !eb->m_buffer || eb->m_sizeof_buffer == 0) continue;
            const std::string cached = cacheEmbeddedTexture(eb->m_buffer, eb->m_sizeof_buffer);
            registerEntry(utf8(eb->FileReference().FullPath()), cached);
            registerEntry(utf8(eb->FileReference().RelativePath()), cached);
            registerEntry(utf8(eb->Name()), cached);
        }
    }

    /// Rhino ON_Light → motor dünya uzayında ImportedLight (F4.20).
    void addLight(const ON_Light& l, const ON_3dmObjectAttributes* a, const Transform& rootXform, double metersPerUnit) {
        if (!l.IsEnabled()) return;
        ImportedLight il;
        il.name = a ? utf8(a->Name()) : std::string();
        if (il.name.empty()) il.name = utf8(l.m_light_name);
        if (il.name.empty()) il.name = nextName("Işık");

        Color3f col = linear(l.Diffuse());
        if (col.isBlack()) col = Color3f(1.0f);
        il.color = col;

        const double powerW = l.PowerWatts();
        const double rawI = std::max(0.0, l.Intensity());
        const float baseIntensity = static_cast<float>(powerW > 0.0 ? powerW : rawI);

        auto toWorldPt = [&](const ON_3dPoint& p) {
            return rootXform.transformPoint(Vec3f(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)));
        };
        auto toWorldDir = [&](const ON_3dVector& v, const Vec3f& fallback) {
            const Vec3f w = rootXform.transformVector(Vec3f(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z)));
            const float lenSq = w.lengthSquared();
            return lenSq > 1e-12f ? (w / std::sqrt(lenSq)) : fallback;
        };

        const ON_3dPoint loc = l.Location();
        const ON_3dVector dir = l.Direction();
        const float aimDist = static_cast<float>(std::max(0.05, dir.Length() * metersPerUnit));

        if (l.IsPointLight()) {
            il.type = ImportedLight::Type::Point;
            il.position = toWorldPt(loc);
            il.radius = static_cast<float>(std::max(0.0, l.Radius()) * metersPerUnit);
            il.intensity = baseIntensity;
        } else if (l.IsDirectionalLight()) {
            il.type = ImportedLight::Type::Directional;
            il.position = toWorldPt(loc);
            il.direction = toWorldDir(dir, Vec3f(0.0f, -1.0f, 0.0f));
            il.intensity = baseIntensity;
        } else if (l.IsSpotLight()) {
            il.type = ImportedLight::Type::Spot;
            il.position = toWorldPt(loc);
            il.direction = toWorldDir(dir, Vec3f(0.0f, -1.0f, 0.0f));
            il.aimDistance = aimDist;
            il.coneAngleDeg = std::clamp(2.0f * static_cast<float>(l.SpotAngleDegrees()), 1.0f, 179.0f);
            il.coneBlend = std::clamp(1.0f - static_cast<float>(l.HotSpot()), 0.0f, 1.0f);
            il.intensity = baseIntensity;
        } else if (l.IsRectangularLight()) {
            il.type = ImportedLight::Type::Area;
            il.areaShape = ImportedLight::AreaShape::Rectangle;
            il.twoSided = false;
            const ON_3dVector lenVec = l.Length();
            const ON_3dVector widVec = l.Width();
            const ON_3dPoint center = loc + (lenVec + widVec) * 0.5;
            il.position = toWorldPt(center);
            ON_3dVector emitDir = dir;
            if (emitDir.LengthSquared() < 1e-12) emitDir = ON_CrossProduct(lenVec, widVec);
            il.direction = toWorldDir(emitDir, Vec3f(0.0f, -1.0f, 0.0f));
            il.aimDistance = aimDist;
            il.width = static_cast<float>(std::max(1e-4, lenVec.Length() * metersPerUnit));
            il.height = static_cast<float>(std::max(1e-4, widVec.Length() * metersPerUnit));
            il.intensity = baseIntensity;
        } else if (l.IsLinearLight()) {
            il.type = ImportedLight::Type::Area;
            il.areaShape = ImportedLight::AreaShape::Tube;
            il.twoSided = true;
            const ON_3dVector lenVec = l.Length();
            const ON_3dPoint center = loc + lenVec * 0.5;
            il.position = toWorldPt(center);
            il.direction = toWorldDir(lenVec, Vec3f(1.0f, 0.0f, 0.0f));
            il.width = static_cast<float>(std::max(1e-4, lenVec.Length() * metersPerUnit));
            const double wLen = l.Width().Length() * metersPerUnit;
            il.height = static_cast<float>(wLen > 1e-4 ? wLen : 0.02);
            il.intensity = baseIntensity;
        } else {
            ++unsupportedLights;
            return;
        }
        out.lights.push_back(std::move(il));
    }

    /// Rhino ON_ClippingPlaneSurface → motor dünya uzayında ImportedClippingPlane (F4.20).
    void addClippingPlane(const ON_ClippingPlaneSurface& cp, const ON_3dmObjectAttributes* a, const Transform& rootXform) {
        const ON_Plane& pl = cp.m_clipping_plane.m_plane.IsValid() ? cp.m_clipping_plane.m_plane : cp.m_plane;
        if (!pl.IsValid()) return;
        const Vec3f origin = rootXform.transformPoint(
            Vec3f(static_cast<float>(pl.origin.x), static_cast<float>(pl.origin.y), static_cast<float>(pl.origin.z)));
        const Vec3f nRaw = rootXform.transformVector(
            Vec3f(static_cast<float>(pl.zaxis.x), static_cast<float>(pl.zaxis.y), static_cast<float>(pl.zaxis.z)));
        const float nLenSq = nRaw.lengthSquared();
        if (nLenSq < 1e-12f) return;
        const Vec3f n = nRaw / std::sqrt(nLenSq);
        ImportedClippingPlane icp;
        icp.name = a ? utf8(a->Name()) : std::string();
        if (icp.name.empty()) icp.name = nextName("Kesme Düzlemi");
        icp.normal = n;
        icp.d = -n.dot(origin);
        icp.enabled = cp.m_clipping_plane.m_bEnabled;
        out.clippingPlanes.push_back(std::move(icp));
    }

    // ── Malzemeler ──

    const ON_Material* materialFromIndex(int index) const {
        if (index < 0) return nullptr;
        const ON_Material* m = ON_Material::Cast(model.MaterialFromIndex(index).ModelComponent());
        return (m && m->Index() >= 0) ? m : nullptr;
    }

    const ON_Layer* layer(int index) const {
        const ON_Layer* l = ON_Layer::Cast(model.LayerFromIndex(index).ModelComponent());
        return (l && l->Index() >= 0) ? l : nullptr;
    }

    /// Nesnenin Rhino malzemesi: nesneden, katmandan ya da (blok içindeki) ebeveynden.
    const ON_Material* baseMaterial(const ON_3dmObjectAttributes& a, const ON_Material* parent, bool hasParent) const {
        switch (a.MaterialSource()) {
        case ON::material_from_object: return materialFromIndex(a.m_material_index);
        case ON::material_from_parent:
            if (hasParent) return parent;
            break;
        default: break;
        }
        const ON_Layer* l = layer(a.m_layer_index);
        return l ? materialFromIndex(l->RenderMaterialIndex()) : nullptr;
    }

    std::string texturePath(const ON_FileReference& ref) {
        namespace fs = std::filesystem;
        std::error_code ec;
        const std::string full = utf8(ref.FullPath()), rel = utf8(ref.RelativePath());
        std::vector<fs::path> candidates;
        if (!full.empty()) candidates.push_back(pathFromUtf8(full));
        if (!rel.empty()) candidates.push_back(dir / pathFromUtf8(rel));
        // Windows yolu başka makinede: dosya adını .3dm'nin yanında ara.
        std::string name = baseNameOf(full.empty() ? rel : full);
        if (!name.empty()) candidates.push_back(dir / pathFromUtf8(name));
        for (const fs::path& p : candidates)
            if (fs::is_regular_file(p, ec)) return pathToUtf8(p);
        // Diskte bulunamadıysa .3dm içine gömülü dokulardan/bitmaplerden çöz.
        for (const std::string& raw : {full, rel, name}) {
            if (raw.empty()) continue;
            auto it = embeddedTextures.find(normalizeKey(raw));
            if (it != embeddedTextures.end()) return it->second;
        }
        if (!name.empty()) missingTextures.insert(name);
        return {};
    }

    std::shared_ptr<Material> makeMaterial(const ON_Material& m) {
        Color3f base(0.5f);
        float metallic = 0.0f, roughness = 0.5f, specular = 0.5f, transmission = 0.0f, ior = 1.5f;
        float clearcoat = 0.0f, clearcoatRoughness = 0.03f, alpha = 1.0f;
        Color3f emission(0.0f);
        if (m.IsPhysicallyBased()) {
            const auto pbr = m.PhysicallyBased();
            base = linear(pbr->BaseColor());
            metallic = static_cast<float>(pbr->Metallic());
            roughness = static_cast<float>(pbr->Roughness());
            specular = static_cast<float>(pbr->Specular());
            clearcoat = static_cast<float>(pbr->Clearcoat());
            clearcoatRoughness = static_cast<float>(pbr->ClearcoatRoughness());
            transmission = 1.0f - static_cast<float>(pbr->Opacity());
            ior = static_cast<float>(pbr->OpacityIOR());
            emission = linear(pbr->Emission());
            alpha = static_cast<float>(pbr->Alpha());
        } else {
            // Klasik Rhino malzemesi: parlaklık (shine) → Phong üssü n = 128·s → Beckmann α = √(2/(n+2))
            // → GGX pürüzlülüğü √α. Yansıtıcılık Fresnel'li ise kaplama, değilse ayna (metal) katmanı.
            base = linear(m.Diffuse());
            const float s = static_cast<float>(std::clamp(m.m_shine / ON_Material::MaxShine, 0.0, 1.0));
            roughness = std::sqrt(std::sqrt(2.0f / (128.0f * s + 2.0f)));
            const float fior = static_cast<float>(std::clamp(m.m_fresnel_index_of_refraction, 1.0, 3.0));
            specular = std::clamp(std::pow((fior - 1.0f) / (fior + 1.0f), 2.0f) / 0.08f, 0.0f, 2.0f);
            const float r = static_cast<float>(std::clamp(m.m_reflectivity, 0.0, 1.0));
            if (r > 0.0f) {
                const float gloss = std::clamp(static_cast<float>(m.m_reflection_glossiness), 0.02f, 1.0f);
                if (m.FresnelReflections()) {
                    clearcoat = r;
                    clearcoatRoughness = gloss;
                } else {
                    metallic = r;
                    base = base * (1.0f - r) + linear(m.m_reflection) * r;
                    roughness = std::min(roughness, gloss);
                }
            }
            transmission = static_cast<float>(std::clamp(m.m_transparency, 0.0, 1.0));
            ior = static_cast<float>(m.m_index_of_refraction);
            emission = linear(m.m_emission);
        }
        auto d = std::make_shared<DisneyMaterial>(base.clamp(0.0f, 1.0f), std::clamp(metallic, 0.0f, 1.0f),
                                                  std::clamp(roughness, 0.02f, 1.0f), std::clamp(specular, 0.0f, 2.0f));
        if (clearcoat > 0.0f) {
            d->setClearCoat(clearcoat);
            d->setClearCoatRoughness(clearcoatRoughness);
        }
        if (transmission > 0.02f) {
            d->setSpecularTransmission(transmission);
            if (ior > 1.0001f) d->setIor(ior);
        }
        if (!emission.isBlack()) d->setEmission(emission);
        if (alpha < 0.999f) d->setOpacity(alpha);
        for (int i = 0; i < m.m_textures.Count(); ++i) {
            const ON_Texture& t = m.m_textures[i];
            if (!t.m_bOn) continue;
            const ON_Texture::TYPE type = t.m_type;
            if (type != ON_Texture::TYPE::diffuse_texture && type != ON_Texture::TYPE::opacity_texture &&
                type != ON_Texture::TYPE::bump_texture && type != ON_Texture::TYPE::pbr_roughness_texture &&
                type != ON_Texture::TYPE::pbr_metallic_texture && type != ON_Texture::TYPE::pbr_emission_texture &&
                type != ON_Texture::TYPE::pbr_displacement_texture)
                continue;
            const std::string file = texturePath(t.m_image_file_reference);
            if (file.empty()) continue;
            switch (type) {
            case ON_Texture::TYPE::diffuse_texture: {
                d->setAlbedoMap(file);
                const double su = t.m_uvw.m_xform[0][0], sv = t.m_uvw.m_xform[1][1];
                if (su > 1e-4 && std::abs(su - sv) < 1e-3 * su) d->setTextureScale(static_cast<float>(su));
                break;
            }
            case ON_Texture::TYPE::opacity_texture: d->setOpacityMap(file); break;
            case ON_Texture::TYPE::bump_texture: d->setNormalMap(file); break;
            case ON_Texture::TYPE::pbr_roughness_texture: d->setRoughnessMap(file); break;
            case ON_Texture::TYPE::pbr_metallic_texture: d->setMetalnessMap(file); break;
            case ON_Texture::TYPE::pbr_emission_texture: d->setEmissionMap(file); break;
            case ON_Texture::TYPE::pbr_displacement_texture: d->setDisplacementMap(file); break;
            default: break;
            }
        }
        return d;
    }

    std::shared_ptr<Material> material(const ON_Material* m) {
        if (!m) return nullptr;
        char key[64];
        ON_UuidToString(m->Id(), key);
        auto& slot = materials[std::string("m:") + key];
        if (!slot) slot = makeMaterial(*m);
        return slot;
    }

    std::shared_ptr<Material> colorMaterial(const ON_Color& c) {
        char key[32];
        std::snprintf(key, sizeof(key), "c:%02X%02X%02X", c.Red(), c.Green(), c.Blue());
        auto& slot = materials[key];
        if (!slot) slot = std::make_shared<DisneyMaterial>(linear(c), 0.0f, 0.4f, 0.5f);
        return slot;
    }

    /// Kanal malzemesi (yüz başına malzeme): temel malzemenin kanal tablosundan.
    std::shared_ptr<Material> channelMaterial(const ON_Material* base, int channel, const std::shared_ptr<Material>& fallback) {
        if (!base || channel <= 0) return fallback;
        const ON_UUID id = base->MaterialChannelIdFromIndex(channel);
        if (ON_UuidIsNil(id)) return fallback;
        const ON_Material* m = ON_Material::Cast(model.MaterialFromId(id).ModelComponent());
        return (m && m->Index() >= 0) ? material(m) : fallback;
    }

    /// Parçanın kaynak malzeme adı (şablonlar eşler): kanal ya da temel Rhino malzemesinin adı; malzeme
    /// yoksa nesne renginin "#RRGGBB" hali (STEP ile aynı biçim).
    std::string materialNameOf(const ON_Material* base, int channel, bool hasColor, const ON_Color& color) const {
        const ON_Material* m = base;
        if (base && channel > 0) {
            const ON_UUID id = base->MaterialChannelIdFromIndex(channel);
            const ON_Material* c = ON_UuidIsNil(id) ? nullptr : ON_Material::Cast(model.MaterialFromId(id).ModelComponent());
            if (c && c->Index() >= 0) m = c;
        }
        if (m) {
            const std::string n = utf8(m->Name());
            if (!n.empty()) return n;
        }
        if (!hasColor) return {};
        char buf[16];
        std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", color.Red(), color.Green(), color.Blue());
        return buf;
    }

    // ── Geometri ──

    /// Nesnenin üçgenlenecek biçimini hazırlar (B-rep'ler Open CASCADE'e eklenir; üçgenleme sonra).
    void prepare(const ON_UUID& id, const Object& o) {
        if (geoms.count(id)) return;
        Geom& g = geoms[id];
        const ON_Geometry* geo = o.geometry;
        if (const ON_Brep* b = ON_Brep::Cast(geo)) {
            g.brep = b;
        } else if (const ON_Extrusion* e = ON_Extrusion::Cast(geo)) {
            g.objectRenderMesh = e->Mesh(ON::render_mesh);
            g.ownedBrep.reset(e->BrepForm(nullptr));
            g.brep = g.ownedBrep.get();
        } else if (const ON_Surface* s = ON_Surface::Cast(geo)) {
            g.ownedBrep.reset(s->BrepForm(nullptr));
            g.brep = g.ownedBrep.get();
        }
        g.preferRenderMesh = o.attributes && o.attributes->m_rendering_attributes.m_mappings.Count() > 0;
#ifdef PHOTON_HAS_OCCT
        if (g.brep) {
            BrepData d;
            brepData(*g.brep, tolerance, d);
            g.mesher = mesher.add(d);
        }
#endif
    }

    /// Nesnenin parçaları (ilk örnekte üretilir).
    const std::vector<Piece>& pieces(const ON_UUID& id, const Object& o) {
        Geom& g = geoms[id];
        if (g.built) return g.pieces;
        g.built = true;
        std::map<int, MeshBuilder> byChannel;
        const ON_Geometry* geo = o.geometry;
        if (const ON_Mesh* mesh = ON_Mesh::Cast(geo)) {
            addOnMesh(*mesh, byChannel[0]);
        } else if (const ON_SubD* subd = ON_SubD::Cast(geo)) {
            if (!meshSubD(*subd, subdLevels(quality), byChannel)) ++missingFaces;
        } else if (g.brep) {
            buildBrep(g, byChannel);
        }
        for (auto& [channel, b] : byChannel)
            if (auto mesh = b.build(nullptr)) g.pieces.push_back(Piece{std::move(mesh), channel});
        return g.pieces;
    }

    void buildBrep(Geom& g, std::map<int, MeshBuilder>& byChannel) {
        const ON_Brep& b = *g.brep;
        const int nf = b.m_F.Count();
#ifdef PHOTON_HAS_OCCT
        if (g.mesher >= 0) {
            // Ekstrüzyon: yüzlerin kendi meshi yok, karşılaştırma tüm nesnenin render meshiyle.
            if (g.objectRenderMesh) {
                double occ = 0.0;
                bool all = true;
                for (int fi = 0; fi < nf && all; ++fi) {
                    const double a = mesher.faceArea(g.mesher, fi);
                    all = a > 0.0;
                    occ += a;
                }
                if (all && !g.preferRenderMesh && areaAgrees(occ, meshArea(g.objectRenderMesh))) {
                    for (int fi = 0; fi < nf; ++fi) mesher.addFace(g.mesher, fi, byChannel[b.m_F[fi].MaterialChannelIndex()]);
                } else {
                    addOnMesh(*g.objectRenderMesh, byChannel[0]);
                    ++renderMeshFaces;
                }
                return;
            }
            for (int fi = 0; fi < nf; ++fi) {
                const ON_BrepFace& f = b.m_F[fi];
                const ON_Mesh* rm = f.Mesh(ON::render_mesh);
                MeshBuilder& out = byChannel[f.MaterialChannelIndex()];
                const double a = mesher.faceArea(g.mesher, fi);
                const bool occOk = a > 0.0 && !(rm && (g.preferRenderMesh || !areaAgrees(a, meshArea(rm))));
                if (occOk && mesher.addFace(g.mesher, fi, out)) continue;
                if (rm) {
                    addOnMesh(*rm, out);
                    ++renderMeshFaces;
                } else {
                    ++missingFaces;
                }
            }
            return;
        }
#endif
        // Open CASCADE yok ya da B-rep çevrilemedi: Rhino'nun kaydettiği render meshleri.
        if (g.objectRenderMesh) {
            addOnMesh(*g.objectRenderMesh, byChannel[0]);
            return;
        }
        bool any = false;
        for (int fi = 0; fi < nf; ++fi) {
            const ON_BrepFace& f = b.m_F[fi];
            if (const ON_Mesh* rm = f.Mesh(ON::render_mesh)) {
                addOnMesh(*rm, byChannel[f.MaterialChannelIndex()]);
                any = true;
            } else {
                ++missingFaces;
            }
        }
#ifndef PHOTON_HAS_OCCT
        if (!any) ++meshlessObjects;
#else
        (void)any;
#endif
    }

    /// Open CASCADE üçgenlerinin alanı Rhino'nun render meshininkiyle tutuyor mu? Kaba render meshi
    /// eğrilerde alanı biraz eksik ölçer; kırpması yanlış çevrilmiş yüz ise çok farklı çıkar.
    static bool areaAgrees(double occ, double rhino) {
        if (!(rhino > 0.0)) return true;
        const double r = occ / rhino;
        return r > 0.9 && r < 1.25;
    }

    // ── Ağaç ──

    std::string objectName(const Object& o) {
        std::string n = o.attributes ? utf8(o.attributes->Name()) : std::string();
        if (!n.empty()) return n;
        const ON_Geometry* g = o.geometry;
        if (ON_Mesh::Cast(g)) return nextName("Mesh");
        if (ON_SubD::Cast(g)) return nextName("SubD");
        if (const ON_Brep* b = ON_Brep::Cast(g)) return nextName(b->IsSolid() ? "Katı" : "Yüzey");
        if (const ON_Extrusion* e = ON_Extrusion::Cast(g)) return nextName(e->IsCapped() == 3 ? "Katı" : "Yüzey");
        return nextName("Yüzey");
    }

    /// Nesne düğümü (blok örneği ise blok tanımının nesneleriyle). @p parent: blok içinde ebeveyn malzemesi.
    bool addObject(ImportedNode& into, const ON_UUID& id, const ON_Material* parentMat, bool hasParent,
                   const ON_Color* parentColor, int depth) {
        auto it = objects.find(id);
        if (it == objects.end()) return false;
        const Object& o = it->second;
        const ON_3dmObjectAttributes* a = o.attributes;
        const ON_3dmObjectAttributes& attrs = a ? *a : ON_3dmObjectAttributes::DefaultAttributes;
        const ON_Material* base = baseMaterial(attrs, parentMat, hasParent);
        ON_Color color = attrs.m_color;
        bool hasColor = attrs.ColorSource() == ON::color_from_object;
        if (attrs.ColorSource() == ON::color_from_parent && parentColor) {
            color = *parentColor;
            hasColor = true;
        }

        if (const ON_InstanceRef* ref = ON_InstanceRef::Cast(o.geometry)) {
            if (depth > 16) return false;
            const ON_InstanceDefinition* def = ON_InstanceDefinition::Cast(
                model.ComponentFromId(ON_ModelComponent::Type::InstanceDefinition, ref->m_instance_definition_uuid).ModelComponent());
            if (!def) return false;
            ImportedNode node;
            node.name = a ? utf8(a->Name()) : std::string();
            if (node.name.empty()) node.name = utf8(def->Name());
            if (node.name.empty()) node.name = nextName("Blok");
            node.visible = attrs.IsVisible();
            Mat4f m = Mat4f::identity();
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) m(r, c) = static_cast<float>(ref->m_xform.m_xform[r][c]);
            node.local = Transform(m);
            const ON_SimpleArray<ON_UUID>& ids = def->InstanceGeometryIdList();
            for (int i = 0; i < ids.Count(); ++i) addObject(node, ids[i], base, true, hasColor ? &color : nullptr, depth + 1);
            if (node.children.empty() && node.meshes.empty()) return false;
            into.children.push_back(std::move(node));
            return true;
        }

        const std::vector<Piece>& ps = pieces(id, o);
        if (ps.empty()) return false;
        std::shared_ptr<Material> mat = material(base);
        if (!mat && hasColor) mat = colorMaterial(color);
        ImportedNode node;
        node.name = objectName(o);
        node.visible = attrs.IsVisible();
        for (const Piece& p : ps) {
            ImportedMesh im;
            im.mesh = p.mesh;
            im.material = channelMaterial(base, p.channel, mat);
            im.materialName = materialNameOf(base, p.channel, hasColor, color);
            im.name = node.name;
            if (ps.size() > 1 && p.channel > 0) im.name += " · " + std::to_string(p.channel);
            node.meshes.push_back(static_cast<int>(out.meshes.size()));
            out.meshes.push_back(std::move(im));
        }
        into.children.push_back(std::move(node));
        return true;
    }
};

} // namespace

ImportedModel RhinoLoader::load(const std::string& path, std::string* error, CadQuality quality, double unitMetersIfNone) {
    std::lock_guard<std::mutex> lock(gRhinoMutex);
    std::call_once(gRhinoInit, [] {
        linkClassIds();
        ON::Begin();
    });
    auto fail = [&](std::string msg) {
        if (error) *error = std::move(msg);
        return ImportedModel{};
    };
    try {
        ONX_Model model;
        bool readOk = false;
        {
            const ON_wString wpath(path.c_str()); // UTF-8 → geniş karakter (Windows'ta Unicode yol)
            FILE* fp = ON::OpenFile(static_cast<const wchar_t*>(wpath), L"rb");
            if (!fp) return fail("Dosya açılamadı: " + path);
            ON_BinaryFile archive(ON::archive_mode::read3dm, fp);
            readOk = model.Read(archive, nullptr);
            ON::CloseFile(fp);
        }
        if (!readOk && model.ActiveComponentCount(ON_ModelComponent::Type::ModelGeometry) == 0)
            return fail("Rhino dosyası okunamadı (bozuk ya da desteklenmeyen sürüm): " + path);

        Ctx ctx(model, pathFromUtf8(path).parent_path(), quality);
        if (!readOk) ctx.out.warnings.push_back("Dosyanın bir kısmı okunamadı; okunabilen nesneler alındı");
        const ON_3dmUnitsAndTolerances& ut = model.m_settings.m_ModelUnitsAndTolerances;
        ctx.tolerance = (ut.m_absolute_tolerance > 0.0 && ON_IsValid(ut.m_absolute_tolerance)) ? ut.m_absolute_tolerance : 0.001;
        double metersPerUnit = ut.m_unit_system.MetersPerUnit(ON_DBL_QNAN);
        if (ut.m_unit_system.UnitSystem() == ON::LengthUnitSystem::None || !(metersPerUnit > 0.0) || !std::isfinite(metersPerUnit))
            metersPerUnit = unitMetersIfNone > 0.0 ? unitMetersIfNone : 1.0;

        // Rhino: Z yukarı, dosyanın birimi → motor: Y yukarı, metre.
        const Transform rootXform = Transform::rotateX(-0.5f * PI) * Transform::scale(Vec3f(static_cast<float>(metersPerUnit)));
        ctx.indexEmbeddedTextures();

        // Nesneler; blok tanımlarının nesneleri yalnız örnekleriyle gelir.
        std::vector<ON_UUID> topLevel;
        std::unordered_map<ON_UUID, bool, UuidHash> seenLightIds;
        ON_BoundingBox box;
        ONX_ModelComponentIterator it(model, ON_ModelComponent::Type::ModelGeometry);
        for (const ON_ModelComponent* mc = it.FirstComponent(); mc; mc = it.NextComponent()) {
            const ON_ModelGeometryComponent* mg = ON_ModelGeometryComponent::Cast(mc);
            if (!mg) continue;
            Object o{mg->Geometry(nullptr), mg->Attributes(nullptr)};
            if (!o.geometry) continue;
            const ON_UUID id = o.attributes ? o.attributes->m_uuid : mc->Id();
            ctx.objects[id] = o;
            if (o.attributes && o.attributes->IsInstanceDefinitionObject()) continue;
            if (const ON_ClippingPlaneSurface* cp = ON_ClippingPlaneSurface::Cast(o.geometry)) {
                ctx.addClippingPlane(*cp, o.attributes, rootXform);
                continue;
            }
            if (const ON_Light* light = ON_Light::Cast(o.geometry)) {
                if (seenLightIds.emplace(id, true).second)
                    ctx.addLight(*light, o.attributes, rootXform, metersPerUnit);
                continue;
            }
            const bool surfaceLike = ON_Brep::Cast(o.geometry) || ON_Extrusion::Cast(o.geometry) || ON_Surface::Cast(o.geometry) ||
                                     ON_Mesh::Cast(o.geometry) || ON_SubD::Cast(o.geometry) || ON_InstanceRef::Cast(o.geometry);
            if (!surfaceLike) continue;
            topLevel.push_back(id);
            box.Union(o.geometry->BoundingBox());
        }

        // Rhino ışık tablosu (ON_ModelComponent::Type::RenderLight)
        ONX_ModelComponentIterator rlit(model, ON_ModelComponent::Type::RenderLight);
        for (const ON_ModelComponent* mc = rlit.FirstComponent(); mc; mc = rlit.NextComponent()) {
            const ON_ModelGeometryComponent* mg = ON_ModelGeometryComponent::Cast(mc);
            if (!mg) continue;
            const ON_Light* light = ON_Light::Cast(mg->Geometry(nullptr));
            if (!light) continue;
            const ON_3dmObjectAttributes* a = mg->Attributes(nullptr);
            if (a && a->IsInstanceDefinitionObject()) continue;
            const ON_UUID id = a ? a->m_uuid : mc->Id();
            if (seenLightIds.emplace(id, true).second)
                ctx.addLight(*light, a, rootXform, metersPerUnit);
        }

        // Kullanılan geometri (blok içleri dahil) hazırlanır, B-rep'ler tek seferde üçgenlenir.
        std::function<void(const ON_UUID&, int)> need = [&](const ON_UUID& id, int depth) {
            auto oit = ctx.objects.find(id);
            if (oit == ctx.objects.end() || depth > 16) return;
            if (const ON_InstanceRef* ref = ON_InstanceRef::Cast(oit->second.geometry)) {
                const ON_InstanceDefinition* def = ON_InstanceDefinition::Cast(
                    model.ComponentFromId(ON_ModelComponent::Type::InstanceDefinition, ref->m_instance_definition_uuid).ModelComponent());
                if (!def) return;
                const ON_SimpleArray<ON_UUID>& ids = def->InstanceGeometryIdList();
                for (int i = 0; i < ids.Count(); ++i) need(ids[i], depth + 1);
                return;
            }
            ctx.prepare(id, oit->second);
        };
        for (const ON_UUID& id : topLevel) need(id, 0);
#ifdef PHOTON_HAS_OCCT
        const double diag = box.IsValid() ? box.Diagonal().Length() : 1.0;
        const CadTessellation q = cadTessellation(quality);
        ctx.mesher.mesh(std::max(diag * q.linearRelative, 1e-9), q.angularRad);
#endif

        // Katman ağacı: yalnız nesnesi (ya da nesneli alt katmanı) olan katmanlar düğüm olur.
        std::map<int, std::vector<ON_UUID>> byLayer;
        for (const ON_UUID& id : topLevel) {
            const ON_3dmObjectAttributes* a = ctx.objects[id].attributes;
            byLayer[a ? a->m_layer_index : 0].push_back(id);
        }
        std::map<int, std::vector<int>> childLayers; // ebeveyn katman (−1: kök) → alt katmanlar
        ONX_ModelComponentIterator lit(model, ON_ModelComponent::Type::Layer);
        for (const ON_ModelComponent* mc = lit.FirstComponent(); mc; mc = lit.NextComponent()) {
            const ON_Layer* l = ON_Layer::Cast(mc);
            if (!l || l->Index() < 0) continue;
            int parent = -1;
            if (!ON_UuidIsNil(l->ParentLayerId())) {
                const ON_Layer* p = ON_Layer::Cast(model.LayerFromId(l->ParentLayerId()).ModelComponent());
                if (p && p->Index() >= 0) parent = p->Index();
            }
            childLayers[parent].push_back(l->Index());
        }
        for (auto& [k, v] : childLayers) std::sort(v.begin(), v.end());
        std::set<int> emitted;
        std::function<bool(int, ImportedNode&, int)> emitLayer = [&](int index, ImportedNode& into, int depth) {
            if (depth > 64 || !emitted.insert(index).second) return false;
            const ON_Layer* l = ctx.layer(index);
            ImportedNode node;
            node.name = l ? utf8(l->Name()) : std::string();
            if (node.name.empty()) node.name = "Katman " + std::to_string(index + 1);
            node.visible = !l || l->IsVisible();
            auto objs = byLayer.find(index);
            if (objs != byLayer.end())
                for (const ON_UUID& id : objs->second) ctx.addObject(node, id, nullptr, false, nullptr, 0);
            auto kids = childLayers.find(index);
            if (kids != childLayers.end())
                for (int c : kids->second) emitLayer(c, node, depth + 1);
            if (node.children.empty()) return false;
            into.children.push_back(std::move(node));
            return true;
        };
        ImportedModel& out = ctx.out;
        for (int index : childLayers[-1]) emitLayer(index, out.root, 0);
        // Katman tablosunda olmayan katman indisli nesneler (bozuk dosya) kökte.
        for (auto& [index, ids] : byLayer)
            if (!emitted.count(index))
                for (const ON_UUID& id : ids) ctx.addObject(out.root, id, nullptr, false, nullptr, 0);
        // Tek görünür katman: ara düğüm gereksiz.
        if (out.root.children.size() == 1 && out.root.meshes.empty() && out.root.children[0].visible &&
            !out.root.children[0].children.empty()) {
            ImportedNode only = std::move(out.root.children[0]);
            out.root.children = std::move(only.children);
        }

        out.root.name = pathToUtf8(pathFromUtf8(path).stem());
        out.root.local = rootXform;

        if (out.meshes.empty() && out.lights.empty()) {
            ImportedModel empty;
            if (error)
                *error = ctx.meshlessObjects > 0
                             ? "Rhino dosyasındaki NURBS yüzeylerinin kayıtlı meshi yok ve bu sürüm Open CASCADE olmadan derlendi"
                             : "Rhino dosyasında yüzey, mesh ya da SubD bulunamadı: " + path;
            return empty;
        }
        if (ctx.renderMeshFaces > 0)
            out.warnings.push_back(std::to_string(ctx.renderMeshFaces) +
                                   " NURBS yüzü yeniden üçgenlenemedi; Rhino'nun kaydettiği render meshi kullanıldı");
        if (ctx.missingFaces > 0)
            out.warnings.push_back(std::to_string(ctx.missingFaces) + " yüz üçgenlenemedi ve dosyada meshi yok (atlandı)");
        if (ctx.meshlessObjects > 0)
            out.warnings.push_back(std::to_string(ctx.meshlessObjects) +
                                   " NURBS nesnesinin kayıtlı meshi yok (Open CASCADE'siz derleme): atlandı");
        if (ctx.unsupportedLights > 0)
            out.warnings.push_back(std::to_string(ctx.unsupportedLights) + " desteklenmeyen Rhino ışığı atlandı");
        if (!ctx.missingTextures.empty()) {
            std::string list;
            for (const std::string& n : ctx.missingTextures) list += (list.empty() ? "" : ", ") + n;
            out.warnings.push_back("Bulunamayan dokular: " + list);
        }
        return out;
    } catch (const std::exception& e) {
        return fail(std::string("Rhino dosyası okunurken hata: ") + e.what());
    }
}

} // namespace photon

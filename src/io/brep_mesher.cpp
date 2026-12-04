// brep_mesher.cpp — BrepData → Open CASCADE topolojisi (BRep_Builder) → BRepMesh. Bkz. brep_mesher.h.
//
// Çeviri: her kenar bir Open CASCADE kenarı (3B eğrisi, uç noktaları paylaşılan köşeler), her
// kırpma o kenarın yüzdeki parametre eğrisi (pcurve). Dikiş kenarı (silindirin u = 0 ve u = 2π
// çizgisi) aynı yüzde iki pcurve alır. Tekil kırpma (küre kutbu) dejenere kenar olur. Kırpma
// eğrilerinin parametresi kenarınkiyle aynı değildir (Rhino'da bağımsızdır): önce doğrusal olarak
// kenarın aralığına eşlenir, sonra BRepLib::SameParameter onları 3B eğriyle tam uyumlu yeniden kurar.
#include "io/brep_mesher.h"

#include <BRepLib.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <IMeshTools_Parameters.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_Array2.hxx>
#include <Poly_Triangulation.hxx>
#include <Precision.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pnt.hxx>
#include <gp_Pnt2d.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace photon {

namespace {

/// Tam düğüm dizisi → farklı düğümler ve katlılıkları (Open CASCADE biçimi).
bool splitKnots(const std::vector<double>& flat, std::vector<double>& knots, std::vector<int>& mults) {
    knots.clear();
    mults.clear();
    if (flat.size() < 2) return false;
    const double eps = 1e-12 * std::max(1.0, std::abs(flat.back() - flat.front()));
    for (double v : flat) {
        if (!std::isfinite(v)) return false;
        if (!knots.empty() && v - knots.back() <= eps) {
            ++mults.back();
        } else {
            if (!knots.empty() && v < knots.back()) return false;
            knots.push_back(v);
            mults.push_back(1);
        }
    }
    return knots.size() >= 2;
}

NCollection_Array1<double> realArray(const std::vector<double>& v) {
    NCollection_Array1<double> a(1, static_cast<int>(v.size()));
    for (size_t i = 0; i < v.size(); ++i) a(static_cast<int>(i) + 1) = v[i];
    return a;
}

NCollection_Array1<int> intArray(const std::vector<int>& v) {
    NCollection_Array1<int> a(1, static_cast<int>(v.size()));
    for (size_t i = 0; i < v.size(); ++i) a(static_cast<int>(i) + 1) = v[i];
    return a;
}

occ::handle<Geom_BSplineCurve> makeCurve3(const BrepNurbsCurve& c) {
    const int n = c.count();
    std::vector<double> k;
    std::vector<int> m;
    if (c.dim != 3 || n < 2 || !splitKnots(c.knots, k, m)) return {};
    NCollection_Array1<gp_Pnt> poles(1, n);
    for (int i = 0; i < n; ++i) poles(i + 1) = gp_Pnt(c.points[3 * i], c.points[3 * i + 1], c.points[3 * i + 2]);
    if (c.weights.empty()) return new Geom_BSplineCurve(poles, realArray(k), intArray(m), c.degree);
    return new Geom_BSplineCurve(poles, realArray(c.weights), realArray(k), intArray(m), c.degree);
}

/// Kırpma eğrisi → pcurve. @p reverse: kenarın yönüne çevir; tanım aralığı [t0, t1]'e doğrusal eşlenir.
occ::handle<Geom2d_BSplineCurve> makeCurve2(const BrepNurbsCurve& c, bool reverse, double t0, double t1) {
    const int n = c.count();
    const double a = c.first(), b = c.last();
    if (c.dim != 2 || n < 2 || !(b > a) || !(t1 > t0)) return {};
    std::vector<double> flat = c.knots, pts = c.points, w = c.weights;
    if (reverse) {
        std::reverse(flat.begin(), flat.end());
        for (double& v : flat) v = a + b - v;
        for (int i = 0; i < n / 2; ++i) {
            std::swap(pts[2 * i], pts[2 * (n - 1 - i)]);
            std::swap(pts[2 * i + 1], pts[2 * (n - 1 - i) + 1]);
        }
        std::reverse(w.begin(), w.end());
    }
    const double s = (t1 - t0) / (b - a);
    for (double& v : flat) v = t0 + (v - a) * s;
    std::vector<double> k;
    std::vector<int> m;
    if (!splitKnots(flat, k, m)) return {};
    NCollection_Array1<gp_Pnt2d> poles(1, n);
    for (int i = 0; i < n; ++i) poles(i + 1) = gp_Pnt2d(pts[2 * i], pts[2 * i + 1]);
    if (w.empty()) return new Geom2d_BSplineCurve(poles, realArray(k), intArray(m), c.degree);
    return new Geom2d_BSplineCurve(poles, realArray(w), realArray(k), intArray(m), c.degree);
}

occ::handle<Geom_BSplineSurface> makeSurface(const BrepNurbsSurface& s) {
    std::vector<double> ku, kv;
    std::vector<int> mu, mv;
    if (s.countU < 2 || s.countV < 2 || s.points.size() != static_cast<size_t>(3 * s.countU * s.countV) ||
        !splitKnots(s.knotsU, ku, mu) || !splitKnots(s.knotsV, kv, mv))
        return {};
    NCollection_Array2<gp_Pnt> poles(1, s.countU, 1, s.countV);
    for (int i = 0; i < s.countU; ++i)
        for (int j = 0; j < s.countV; ++j) {
            const size_t o = 3 * static_cast<size_t>(i * s.countV + j);
            poles(i + 1, j + 1) = gp_Pnt(s.points[o], s.points[o + 1], s.points[o + 2]);
        }
    if (s.weights.empty())
        return new Geom_BSplineSurface(poles, realArray(ku), realArray(kv), intArray(mu), intArray(mv), s.degreeU, s.degreeV);
    NCollection_Array2<double> w(1, s.countU, 1, s.countV);
    for (int i = 0; i < s.countU; ++i)
        for (int j = 0; j < s.countV; ++j) w(i + 1, j + 1) = s.weights[static_cast<size_t>(i * s.countV + j)];
    return new Geom_BSplineSurface(poles, w, realArray(ku), realArray(kv), intArray(mu), intArray(mv), s.degreeU,
                                   s.degreeV);
}

struct FaceRec {
    TopoDS_Face face;               ///< boş: çevrilemedi
    double u0 = 0, u1 = 1, v0 = 0, v1 = 1; ///< UV'yi [0, 1]'e taşımak için yüzey aralığı
};

} // namespace

struct BrepMesher::Impl {
    std::vector<std::vector<FaceRec>> breps;
    TopoDS_Compound all;
    bool any = false;
    size_t failed = 0;
    IMeshTools_Parameters params;
    BRep_Builder B;

    Impl() { B.MakeCompound(all); }

    const FaceRec* rec(int brep, int face) const {
        if (brep < 0 || brep >= static_cast<int>(breps.size())) return nullptr;
        const auto& faces = breps[static_cast<size_t>(brep)];
        if (face < 0 || face >= static_cast<int>(faces.size())) return nullptr;
        const FaceRec& r = faces[static_cast<size_t>(face)];
        return r.face.IsNull() ? nullptr : &r;
    }

    static occ::handle<Poly_Triangulation> triangulation(const TopoDS_Face& f, TopLoc_Location& loc) {
        return BRep_Tool::Triangulation(f, loc);
    }
};

BrepMesher::BrepMesher() : m(std::make_unique<Impl>()) {}
BrepMesher::~BrepMesher() = default;

int BrepMesher::add(const BrepData& d) {
    const BRep_Builder& B = m->B;
    const double tol = std::max(d.tolerance, Precision::Confusion());
    std::vector<FaceRec> faces(d.faces.size());

    // 3B eğriler; köşe toleransı eğri uçlarıyla köşe noktası arasındaki boşluğu da kapsar.
    std::vector<occ::handle<Geom_BSplineCurve>> curves(d.edges.size());
    std::vector<double> vtol(d.vertices.size(), tol);
    for (size_t i = 0; i < d.vertices.size(); ++i) vtol[i] = std::max(vtol[i], d.vertices[i].tolerance);
    auto vertexOk = [&](int v) { return v >= 0 && v < static_cast<int>(d.vertices.size()); };
    for (size_t i = 0; i < d.edges.size(); ++i) {
        const BrepEdge& e = d.edges[i];
        if (!vertexOk(e.v0) || !vertexOk(e.v1)) continue;
        try {
            curves[i] = makeCurve3(e.curve);
        } catch (const Standard_Failure&) {
            curves[i].Nullify();
        }
        if (curves[i].IsNull()) continue;
        const int ends[2] = {e.v0, e.v1};
        const double params[2] = {curves[i]->FirstParameter(), curves[i]->LastParameter()};
        for (int k = 0; k < 2; ++k) {
            const BrepVertex& v = d.vertices[static_cast<size_t>(ends[k])];
            const double gap = curves[i]->Value(params[k]).Distance(gp_Pnt(v.p[0], v.p[1], v.p[2]));
            double& t = vtol[static_cast<size_t>(ends[k])];
            t = std::max(t, gap * 1.01);
        }
    }
    std::vector<TopoDS_Vertex> verts(d.vertices.size());
    for (size_t i = 0; i < d.vertices.size(); ++i)
        B.MakeVertex(verts[i], gp_Pnt(d.vertices[i].p[0], d.vertices[i].p[1], d.vertices[i].p[2]), vtol[i]);
    std::vector<TopoDS_Edge> edges(d.edges.size());
    for (size_t i = 0; i < d.edges.size(); ++i) {
        if (curves[i].IsNull()) continue;
        const BrepEdge& e = d.edges[i];
        TopoDS_Edge E;
        B.MakeEdge(E, curves[i], std::max(tol, e.tolerance));
        B.Add(E, verts[static_cast<size_t>(e.v0)].Oriented(TopAbs_FORWARD));
        B.Add(E, verts[static_cast<size_t>(e.v1)].Oriented(TopAbs_REVERSED));
        B.Range(E, curves[i]->FirstParameter(), curves[i]->LastParameter());
        edges[i] = E;
    }

    TopoDS_Compound shape;
    B.MakeCompound(shape);
    int built = 0;
    for (size_t fi = 0; fi < d.faces.size(); ++fi) {
        const BrepFace& f = d.faces[fi];
        if (!f.valid || f.loops.empty()) continue;
        try {
            occ::handle<Geom_BSplineSurface> surf = makeSurface(f.surface);
            if (surf.IsNull()) continue;
            TopoDS_Face F;
            B.MakeFace(F, surf, tol);
            struct PC {
                occ::handle<Geom2d_Curve> fwd, rev;
            };
            std::map<int, PC> pcurves; // bu yüzdeki kenar → pcurve(ler)
            bool ok = true;
            for (const BrepLoop& loop : f.loops) {
                TopoDS_Wire W;
                B.MakeWire(W);
                int count = 0;
                for (const BrepTrim& t : loop.trims) {
                    if (t.kind == BrepTrim::Kind::Edge) {
                        if (t.edge < 0 || t.edge >= static_cast<int>(edges.size()) || edges[static_cast<size_t>(t.edge)].IsNull()) {
                            ok = false;
                            break;
                        }
                        const occ::handle<Geom_BSplineCurve>& c3 = curves[static_cast<size_t>(t.edge)];
                        occ::handle<Geom2d_BSplineCurve> pc = makeCurve2(t.curve, t.reversed, c3->FirstParameter(), c3->LastParameter());
                        if (pc.IsNull()) {
                            ok = false;
                            break;
                        }
                        PC& slot = pcurves[t.edge];
                        occ::handle<Geom2d_Curve>& dst = t.reversed ? slot.rev : slot.fwd;
                        if (dst.IsNull()) dst = pc;
                        B.Add(W, edges[static_cast<size_t>(t.edge)].Oriented(t.reversed ? TopAbs_REVERSED : TopAbs_FORWARD));
                        ++count;
                    } else {
                        const double a = t.curve.first(), b = t.curve.last();
                        occ::handle<Geom2d_BSplineCurve> pc = makeCurve2(t.curve, false, a, b);
                        if (pc.IsNull()) {
                            ok = false;
                            break;
                        }
                        TopoDS_Vertex V;
                        if (vertexOk(t.vertex)) {
                            V = verts[static_cast<size_t>(t.vertex)];
                        } else {
                            const gp_Pnt2d uv = pc->Value(a);
                            B.MakeVertex(V, surf->Value(uv.X(), uv.Y()), tol);
                        }
                        TopoDS_Edge De;
                        B.MakeEdge(De);
                        B.Add(De, V.Oriented(TopAbs_FORWARD));
                        B.Add(De, V.Oriented(TopAbs_REVERSED));
                        B.UpdateEdge(De, pc, F, tol);
                        B.Degenerated(De, true);
                        B.Range(De, a, b);
                        B.Add(W, De);
                        ++count;
                    }
                }
                if (!ok) break;
                if (count > 0) {
                    W.Closed(true);
                    B.Add(F, W);
                }
            }
            if (!ok) continue;
            for (auto& [ei, pc] : pcurves) {
                const TopoDS_Edge& E = edges[static_cast<size_t>(ei)];
                if (!pc.fwd.IsNull() && !pc.rev.IsNull())
                    B.UpdateEdge(E, pc.fwd, pc.rev, F, tol); // dikiş: ileri yön, geri yön
                else
                    B.UpdateEdge(E, pc.fwd.IsNull() ? pc.rev : pc.fwd, F, tol);
            }
            if (f.reversed) F.Orientation(TopAbs_REVERSED);
            FaceRec& r = faces[fi];
            r.face = F;
            surf->Bounds(r.u0, r.u1, r.v0, r.v1);
            B.Add(shape, F);
            ++built;
        } catch (const Standard_Failure&) {
            // Bozuk yüzey ya da düğüm dizisi: yüz atlanır (çağıran dosyadaki meshe düşebilir).
        }
    }
    for (const FaceRec& r : faces)
        if (r.face.IsNull()) ++m->failed;
    if (built == 0) return -1;
    try {
        for (const TopoDS_Edge& E : edges)
            if (!E.IsNull()) B.SameParameter(E, false);
        BRepLib::SameParameter(shape, tol);
        BRepLib::UpdateTolerances(shape);
    } catch (const Standard_Failure&) {
    }
    B.Add(m->all, shape);
    m->any = true;
    m->breps.push_back(std::move(faces));
    return static_cast<int>(m->breps.size()) - 1;
}

void BrepMesher::mesh(double deflection, double angularRad) {
    if (!m->any) return;
    IMeshTools_Parameters& mp = m->params;
    mp.Deflection = std::max(deflection, 1e-9);
    mp.Angle = angularRad;
    mp.InParallel = true;
    mp.Relative = false;
    try {
        BRepMesh_IncrementalMesh mesher(m->all, mp);
    } catch (const Standard_Failure&) {
    }
    // Üçgenlenemeyen yüzler: tek başına onarılıp (ShapeFix) yeniden denenir. Onarılan yüz komşularıyla
    // kenar paylaşmayabilir; yine de deliksiz bir yüz, eksik yüzden iyidir.
    for (auto& faces : m->breps)
        for (FaceRec& r : faces) {
            if (r.face.IsNull()) continue;
            TopLoc_Location loc;
            if (!Impl::triangulation(r.face, loc).IsNull()) continue;
            try {
                ShapeFix_Face fix(r.face);
                fix.Perform();
                TopoDS_Face g = fix.Face();
                BRepMesh_IncrementalMesh again(g, mp);
                if (!Impl::triangulation(g, loc).IsNull()) {
                    r.face = g;
                    continue;
                }
            } catch (const Standard_Failure&) {
            }
            r.face.Nullify();
            ++m->failed;
        }
}

double BrepMesher::faceArea(int brep, int face) const {
    const FaceRec* r = m->rec(brep, face);
    if (!r) return -1.0;
    TopLoc_Location loc;
    const occ::handle<Poly_Triangulation> tri = Impl::triangulation(r->face, loc);
    if (tri.IsNull() || tri->NbTriangles() == 0) return -1.0;
    const gp_Trsf trsf = loc.Transformation();
    double area = 0.0;
    for (int t = 1; t <= tri->NbTriangles(); ++t) {
        int n[3];
        tri->Triangle(t).Get(n[0], n[1], n[2]);
        gp_Pnt p[3] = {tri->Node(n[0]), tri->Node(n[1]), tri->Node(n[2])};
        for (gp_Pnt& q : p) q.Transform(trsf);
        const gp_Vec a(p[0], p[1]), b(p[0], p[2]);
        area += 0.5 * a.Crossed(b).Magnitude();
    }
    return area;
}

bool BrepMesher::addFace(int brep, int face, MeshBuilder& out) const {
    const FaceRec* r = m->rec(brep, face);
    if (!r) return false;
    TopLoc_Location loc;
    const occ::handle<Poly_Triangulation> tri = Impl::triangulation(r->face, loc);
    if (tri.IsNull() || tri->NbTriangles() == 0) return false;
    try {
        BRepLib_ToolTriangulatedShape::ComputeNormals(r->face, tri);
    } catch (const Standard_Failure&) {
    }
    const gp_Trsf trsf = loc.Transformation();
    const bool identity = trsf.Form() == gp_Identity;
    const bool reversed = r->face.Orientation() == TopAbs_REVERSED;
    const bool flip = reversed != (trsf.VectorialPart().Determinant() < 0.0);
    const double du = r->u1 - r->u0, dv = r->v1 - r->v0;
    for (int t = 1; t <= tri->NbTriangles(); ++t) {
        int n[3];
        tri->Triangle(t).Get(n[0], n[1], n[2]);
        if (flip) std::swap(n[1], n[2]);
        if (n[0] == n[1] || n[1] == n[2] || n[0] == n[2]) continue;
        for (int k : n) {
            gp_Pnt p = tri->Node(k);
            gp_Dir d = tri->HasNormals() ? tri->Normal(k) : gp_Dir(0, 0, 1);
            if (!identity) {
                p.Transform(trsf);
                d.Transform(trsf);
            }
            if (reversed) d.Reverse();
            Vec2f uv(0.0f);
            if (tri->HasUVNodes() && du > 0.0 && dv > 0.0) {
                const gp_Pnt2d q = tri->UVNode(k);
                // Rhino dokuları gibi alt sol köşe başlangıç; motor UV'si üstten (OBJ yükleyicisiyle aynı çevirme).
                uv = Vec2f(static_cast<float>((q.X() - r->u0) / du), 1.0f - static_cast<float>((q.Y() - r->v0) / dv));
            }
            out.addCorner(Vec3f(static_cast<float>(p.X()), static_cast<float>(p.Y()), static_cast<float>(p.Z())),
                          tri->HasNormals() ? Vec3f(static_cast<float>(d.X()), static_cast<float>(d.Y()), static_cast<float>(d.Z()))
                                            : Vec3f(0.0f),
                          uv);
        }
    }
    return true;
}

size_t BrepMesher::failedFaces() const { return m->failed; }

} // namespace photon

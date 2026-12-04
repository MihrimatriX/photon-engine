// test_cad_import.cpp — STEP/IGES içe aktarma (Open CASCADE). Test dosyaları OCCT'nin XCAF yazıcısıyla
// geçici klasöre üretilir (Alembic testi gibi): montaj ağacı, örnek paylaşımı, örnek ve yüz rengi,
// gizli örnek, çok gövdeli parça, birim (inç), kapalı ve dışa dönük üçgenleme, kalite, katman/renk
// birleştirme, bozuk dosya ve proje kaydında kalitenin korunması.
#include <gtest/gtest.h>

#include "io/cad_loader.h"
#include "materials/disney.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/scene_node.h"
#include "core/platform/path.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <DESTEP_Parameters.hxx>
#include <IGESCAFControl_Writer.hxx>
#include <STEPCAFControl_Writer.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_LayerTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Pln.hxx>
#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path cadDir() {
    fs::path d = fs::temp_directory_path() / "photon_cad_test";
    fs::create_directories(d);
    return d;
}

/// XCAF belgesi kurup @p fill ile doldurur ve dosyaya yazar (uzantıya göre STEP ya da IGES).
void writeDoc(const fs::path& path, const std::function<void(const occ::handle<TDocStd_Document>&)>& fill,
              double unitMm = 1.0, UnitsMethods_LengthUnit stepUnit = UnitsMethods_LengthUnit_Millimeter) {
    occ::handle<XCAFApp_Application> app = XCAFApp_Application::GetApplication();
    occ::handle<TDocStd_Document> doc;
    app->NewDocument("MDTV-XCAF", doc);
    XCAFDoc_DocumentTool::SetLengthUnit(doc, unitMm, UnitsMethods_LengthUnit_Millimeter);
    fill(doc);
    XCAFDoc_DocumentTool::ShapeTool(doc->Main())->UpdateAssemblies();
    const std::string p = pathToUtf8(path);
    if (path.extension() == ".igs") {
        IGESCAFControl_Writer w;
        w.SetColorMode(true);
        w.SetNameMode(true);
        w.SetLayerMode(true);
        ASSERT_TRUE(w.Perform(doc, p.c_str()));
    } else {
        STEPCAFControl_Writer w;
        w.SetColorMode(true);
        w.SetNameMode(true);
        w.SetLayerMode(true);
        DESTEP_Parameters params;
        params.WriteUnit = stepUnit;
        ASSERT_TRUE(w.Transfer(doc, params, STEPControl_AsIs));
        ASSERT_EQ(w.Write(p.c_str()), IFSelect_RetDone);
    }
    app->Close(doc);
}

Quantity_Color srgb(double r, double g, double b) { return Quantity_Color(r, g, b, Quantity_TOC_sRGB); }

void setName(const TDF_Label& l, const char* utf8) { TDataStd_Name::Set(l, TCollection_ExtendedString(utf8, true)); }

/// Montaj: Kutu (yeşil, 100×50×30 mm) üç kez (biri mavi örnek rengiyle, biri gizli), Mil (gri
/// silindir r=10 h=80, üst yüzü kırmızı), İkiz gövde (iki ayrı kutudan oluşan tek parça).
const fs::path& assemblyStep() {
    static const fs::path path = [] {
        fs::path p = cadDir() / "montaj.step";
        writeDoc(p, [](const occ::handle<TDocStd_Document>& doc) {
            auto st = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
            auto ct = XCAFDoc_DocumentTool::ColorTool(doc->Main());
            const TDF_Label box = st->AddShape(BRepPrimAPI_MakeBox(100.0, 50.0, 30.0).Shape(), false);
            setName(box, "Kutu");
            ct->SetColor(box, srgb(0.2, 0.6, 0.2), XCAFDoc_ColorSurf);

            const TopoDS_Shape cyl = BRepPrimAPI_MakeCylinder(10.0, 80.0).Shape();
            const TDF_Label shaft = st->AddShape(cyl, false);
            setName(shaft, "Mil");
            ct->SetColor(shaft, srgb(0.5, 0.5, 0.5), XCAFDoc_ColorSurf);
            for (TopExp_Explorer ex(cyl, TopAbs_FACE); ex.More(); ex.Next()) {
                Bnd_Box b;
                BRepBndLib::Add(ex.Current(), b);
                double x0, y0, z0, x1, y1, z1;
                b.Get(x0, y0, z0, x1, y1, z1);
                if (z0 > 79.0) ct->SetColor(st->AddSubShape(shaft, ex.Current()), srgb(0.8, 0.1, 0.1), XCAFDoc_ColorSurf);
            }

            BRep_Builder bb;
            TopoDS_Compound twin;
            bb.MakeCompound(twin);
            bb.Add(twin, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), 10.0, 10.0, 10.0).Shape());
            bb.Add(twin, BRepPrimAPI_MakeBox(gp_Pnt(20, 0, 0), 10.0, 10.0, 10.0).Shape());
            const TDF_Label twinL = st->AddShape(twin, false);
            setName(twinL, "İkiz gövde");

            const TDF_Label assembly = st->NewShape();
            setName(assembly, "Montaj");
            auto at = [](double x, double y, double z) {
                gp_Trsf t;
                t.SetTranslation(gp_Vec(x, y, z));
                return TopLoc_Location(t);
            };
            st->AddComponent(assembly, box, at(0, 0, 0));
            ct->SetColor(st->AddComponent(assembly, box, at(200, 0, 0)), srgb(0.1, 0.2, 0.9), XCAFDoc_ColorSurf);
            st->AddComponent(assembly, shaft, at(0, 100, 0));
            st->AddComponent(assembly, twinL, at(0, -100, 0));
            ct->SetVisibility(st->AddComponent(assembly, box, at(400, 0, 0)), false);
        });
        return p;
    }();
    return path;
}

ImportedModel loadOrFail(const fs::path& p, CadQuality q = CadQuality::Normal) {
    std::string err;
    ImportedModel m = CadLoader::load(pathToUtf8(p), &err, q);
    EXPECT_TRUE(err.empty()) << err;
    return m;
}

const ImportedNode* findNode(const ImportedNode& n, const std::string& name) {
    if (n.name == name) return &n;
    for (const ImportedNode& c : n.children)
        if (const ImportedNode* f = findNode(c, name)) return f;
    return nullptr;
}

void collectNodes(const ImportedNode& n, std::vector<const ImportedNode*>& out) {
    out.push_back(&n);
    for (const ImportedNode& c : n.children) collectNodes(c, out);
}

Color3f baseColor(const ImportedMesh& m) {
    auto d = std::dynamic_pointer_cast<DisneyMaterial>(m.material);
    return d ? d->baseColor() : Color3f(-1.0f);
}

/// Konuma göre kaynaklanmış (normaller yüz kenarlarında farklı olduğundan köşeler ayrıdır) kapalılık:
/// her yönlü kenar tam bir kez, tersi de tam bir kez → kapalı ve tutarlı yönlü 2-manifold.
/// İşaretli hacim (diverjans teoremi) dışa dönük normallerde pozitiftir.
struct Closure {
    bool closed = true;
    double volume = 0.0;
};
Closure closure(const TriangleMesh& mesh) {
    const auto& p = mesh.positions();
    const auto& idx = mesh.indices();
    std::map<std::tuple<long, long, long>, int> weld;
    std::vector<int> id(p.size());
    for (size_t i = 0; i < p.size(); ++i) {
        const auto key = std::make_tuple(std::lround(p[i].x * 1e3), std::lround(p[i].y * 1e3), std::lround(p[i].z * 1e3));
        id[i] = weld.emplace(key, static_cast<int>(weld.size())).first->second;
    }
    std::map<std::pair<int, int>, int> edges;
    Closure c;
    for (size_t t = 0; t + 2 < idx.size(); t += 3) {
        const int v[3] = {id[idx[t]], id[idx[t + 1]], id[idx[t + 2]]};
        for (int k = 0; k < 3; ++k) ++edges[{v[k], v[(k + 1) % 3]}];
        const Vec3f a = p[idx[t]], b = p[idx[t + 1]], cc = p[idx[t + 2]];
        c.volume += a.dot(b.cross(cc)) / 6.0;
    }
    for (const auto& [e, n] : edges) {
        auto rev = edges.find({e.second, e.first});
        if (n != 1 || rev == edges.end() || rev->second != 1) c.closed = false;
    }
    return c;
}

} // namespace

TEST(CadImport, AvailableAndExtensions) {
    EXPECT_TRUE(CadLoader::available());
    for (const char* f : {"a.stp", "a.STEP", "a.igs", "a.Iges"}) EXPECT_TRUE(isSupportedModelFile(f)) << f;
    EXPECT_NE(supportedModelPatterns().find("*.step"), std::string::npos);
}

TEST(CadImport, AssemblyTreeInstancesAndUnits) {
    const ImportedModel m = loadOrFail(assemblyStep());
    ASSERT_FALSE(m.empty());
    // mm → m kökte.
    EXPECT_NEAR(m.root.local.transformVector(Vec3f(1, 0, 0)).x, 0.001f, 1e-7f);

    // Tek serbest şekil (Montaj) kökle birleşir: çocuklar doğrudan örnekler.
    std::vector<const ImportedNode*> nodes;
    collectNodes(m.root, nodes);
    std::vector<const ImportedNode*> boxes;
    for (const ImportedNode* n : nodes)
        if (n->name == "Kutu") boxes.push_back(n);
    ASSERT_EQ(boxes.size(), 3u);
    for (const ImportedNode* b : boxes) ASSERT_EQ(b->meshes.size(), 1u);

    // Örnekler geometriyi paylaşır, ama her örnek kendi girdisini (sourceIndex) alır.
    const ImportedMesh& b0 = m.meshes[static_cast<size_t>(boxes[0]->meshes[0])];
    const ImportedMesh& b1 = m.meshes[static_cast<size_t>(boxes[1]->meshes[0])];
    EXPECT_EQ(b0.mesh.get(), b1.mesh.get());
    EXPECT_NE(boxes[0]->meshes[0], boxes[1]->meshes[0]);

    // Konumlar: ikinci örnek +200 mm X'te (parça uzayı mm, örnek dönüşümü mm).
    EXPECT_NEAR(boxes[1]->local.transformPoint(Vec3f(0.0f)).x, 200.0f, 1e-3f);
    const AABB bb = b0.mesh->bounds();
    EXPECT_NEAR(bb.pMax.x - bb.pMin.x, 100.0f, 1e-3f);
    EXPECT_NEAR(bb.pMax.y - bb.pMin.y, 50.0f, 1e-3f);
    EXPECT_NEAR(bb.pMax.z - bb.pMin.z, 30.0f, 1e-3f);

    // Renkler: parça yeşil, ikinci örnek kendi rengiyle mavi (doğrusal: sRGB 0.6 → ~0.318).
    const Color3f green = baseColor(b0), blue = baseColor(b1);
    EXPECT_NEAR(green.g, 0.318f, 0.01f);
    EXPECT_GT(green.g, green.r);
    EXPECT_GT(blue.b, blue.g);
    // Aynı renk aynı malzeme nesnesi.
    const ImportedMesh& b2 = m.meshes[static_cast<size_t>(boxes[2]->meshes[0])];
    EXPECT_EQ(b0.material.get(), b2.material.get());

    // Gizli örnek gizli gelir; diğerleri görünür.
    EXPECT_TRUE(boxes[0]->visible);
    EXPECT_TRUE(boxes[1]->visible);
    EXPECT_FALSE(boxes[2]->visible);
}

TEST(CadImport, FaceColorSplitsPartAndBodiesBecomeNodes) {
    const ImportedModel m = loadOrFail(assemblyStep());
    const ImportedNode* shaft = findNode(m.root, "Mil");
    ASSERT_NE(shaft, nullptr);
    // Gri gövde + kırmızı üst yüz: iki parça, adlarında renk.
    ASSERT_EQ(shaft->meshes.size(), 2u);
    bool red = false, grey = false;
    for (int k : shaft->meshes) {
        const ImportedMesh& im = m.meshes[static_cast<size_t>(k)];
        const Color3f c = baseColor(im);
        red = red || (c.r > 0.5f && c.g < 0.05f);
        grey = grey || std::abs(c.r - c.g) < 1e-3f;
        EXPECT_NE(im.name.find("Mil · #"), std::string::npos) << im.name;
    }
    EXPECT_TRUE(red);
    EXPECT_TRUE(grey);

    // İki gövdeli parça: her gövde bir düğüm; UTF-8 ad korunur.
    const ImportedNode* twin = findNode(m.root, "İkiz gövde");
    ASSERT_NE(twin, nullptr);
    EXPECT_EQ(twin->children.size(), 2u);
}

TEST(CadImport, SolidsAreClosedAndOutwardFacing) {
    const ImportedModel m = loadOrFail(assemblyStep());
    const ImportedNode* box = findNode(m.root, "Kutu");
    ASSERT_NE(box, nullptr);
    const Closure c = closure(*m.meshes[static_cast<size_t>(box->meshes[0])].mesh);
    EXPECT_TRUE(c.closed);
    EXPECT_NEAR(c.volume, 100.0 * 50.0 * 30.0, 1.0);

    // Silindir iki parçaya bölündü: birlikte kapalı; hacim πr²h'ye yakın (Normal kalite, < %1).
    const ImportedNode* shaft = findNode(m.root, "Mil");
    ASSERT_NE(shaft, nullptr);
    std::vector<Vec3f> pos;
    std::vector<uint32_t> idx;
    for (int k : shaft->meshes) {
        const TriangleMesh& tm = *m.meshes[static_cast<size_t>(k)].mesh;
        const uint32_t base = static_cast<uint32_t>(pos.size());
        pos.insert(pos.end(), tm.positions().begin(), tm.positions().end());
        for (uint32_t i : tm.indices()) idx.push_back(base + i);
    }
    const TriangleMesh merged(pos, {}, {}, idx, nullptr);
    const Closure cc = closure(merged);
    EXPECT_TRUE(cc.closed);
    const double exact = 3.14159265358979 * 10.0 * 10.0 * 80.0;
    EXPECT_GT(cc.volume, 0.99 * exact);
    EXPECT_LE(cc.volume, exact * 1.0001);

    // Normaller gerçek yüzeyden: yan yüzde yarıçap yönünde (z bileşeni yok, birim uzunluk).
    for (int k : shaft->meshes) {
        const TriangleMesh& tm = *m.meshes[static_cast<size_t>(k)].mesh;
        ASSERT_EQ(tm.normals().size(), tm.positions().size());
        for (size_t i = 0; i < tm.positions().size(); ++i) {
            const Vec3f& n = tm.normals()[i];
            EXPECT_NEAR(n.length(), 1.0f, 1e-3f);
            const Vec3f& q = tm.positions()[i];
            if (std::abs(n.z) < 0.5f) {
                EXPECT_NEAR(n.dot(Vec3f(q.x, q.y, 0.0f).normalized()), 1.0f, 1e-3f);
            }
        }
    }
}

TEST(CadImport, QualityControlsTriangleCount) {
    auto shaftTris = [](CadQuality q) {
        const ImportedModel m = loadOrFail(assemblyStep(), q);
        size_t n = 0;
        if (const ImportedNode* s = findNode(m.root, "Mil"))
            for (int k : s->meshes) n += m.meshes[static_cast<size_t>(k)].mesh->numTriangles();
        return n;
    };
    const size_t draft = shaftTris(CadQuality::Draft), normal = shaftTris(CadQuality::Normal),
                 ultra = shaftTris(CadQuality::Ultra);
    EXPECT_GT(normal, draft);
    EXPECT_GT(ultra, 2 * normal);
}

TEST(CadImport, StepInchesConvertToMillimeters) {
    const fs::path p = cadDir() / "inch.stp";
    writeDoc(
        p,
        [](const occ::handle<TDocStd_Document>& doc) {
            auto st = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
            setName(st->AddShape(BRepPrimAPI_MakeBox(1.0, 2.0, 3.0).Shape(), false), "İnç kutu");
        },
        25.4, UnitsMethods_LengthUnit_Inch);
    {
        std::ifstream in(p);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_NE(text.find("INCH"), std::string::npos); // dosya gerçekten inç yazılmış
    }
    const ImportedModel m = loadOrFail(p);
    ASSERT_EQ(m.meshes.size(), 1u);
    const AABB bb = m.meshes[0].mesh->bounds();
    EXPECT_NEAR(bb.pMax.z - bb.pMin.z, 76.2f, 1e-3f);
    // Malzemesiz parça: çağıran varsayılanı verir.
    EXPECT_EQ(m.meshes[0].material, nullptr);
}

TEST(CadImport, IgesColoredSolid) {
    const fs::path p = cadDir() / "kutu.igs";
    writeDoc(p, [](const occ::handle<TDocStd_Document>& doc) {
        auto st = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
        auto ct = XCAFDoc_DocumentTool::ColorTool(doc->Main());
        const TDF_Label l = st->AddShape(BRepPrimAPI_MakeBox(40.0, 40.0, 40.0).Shape(), false);
        ct->SetColor(l, srgb(0.9, 0.5, 0.1), XCAFDoc_ColorSurf);
    });
    const ImportedModel m = loadOrFail(p);
    ASSERT_FALSE(m.meshes.empty());
    double volume = 0.0;
    for (const ImportedMesh& im : m.meshes) {
        volume += closure(*im.mesh).volume;
        const Color3f c = baseColor(im);
        EXPECT_GT(c.r, c.g);
        EXPECT_GT(c.g, c.b);
    }
    EXPECT_NEAR(volume, 40.0 * 40.0 * 40.0, 1.0);
}

TEST(CadImport, ManyFreeSurfacesMergeByLayerAndColor) {
    const fs::path p = cadDir() / "yuzeyler.step";
    writeDoc(p, [](const occ::handle<TDocStd_Document>& doc) {
        auto st = XCAFDoc_DocumentTool::ShapeTool(doc->Main());
        auto ct = XCAFDoc_DocumentTool::ColorTool(doc->Main());
        auto lt = XCAFDoc_DocumentTool::LayerTool(doc->Main());
        for (int i = 0; i < 80; ++i) {
            const gp_Pln plane(gp_Pnt(static_cast<double>(i) * 12.0, 0, 0), gp::DZ());
            const TDF_Label l = st->AddShape(BRepBuilderAPI_MakeFace(plane, 0.0, 10.0, 0.0, 10.0).Face(), false);
            ct->SetColor(l, i % 2 ? srgb(1, 0, 0) : srgb(0, 0, 1), XCAFDoc_ColorSurf);
            lt->SetLayer(l, TCollection_ExtendedString(i < 40 ? "Gövde" : "Kapak", true));
        }
    });
    const ImportedModel m = loadOrFail(p);
    // 80 yüz → 2 katman düğümü × 2 renk.
    ASSERT_EQ(m.root.children.size(), 2u);
    std::set<std::string> layers;
    for (const ImportedNode& c : m.root.children) {
        layers.insert(c.name);
        EXPECT_EQ(c.meshes.size(), 2u) << c.name;
    }
    EXPECT_TRUE(layers.count("Katman Gövde"));
    EXPECT_TRUE(layers.count("Katman Kapak"));
    size_t tris = 0;
    for (const ImportedMesh& im : m.meshes) tris += im.mesh->numTriangles();
    EXPECT_EQ(tris, 160u); // her kare iki üçgen
    EXPECT_FALSE(m.warnings.empty());
}

TEST(CadImport, BrokenFileFailsCleanly) {
    const fs::path p = cadDir() / "bozuk.step";
    {
        std::ofstream out(p);
        out << "ISO-10303-21;\nHEADER;\nDATA;\n#1 = PRODUCT('x',#2);\n#2 = SOMETHING((((;\nENDSEC;\n";
    }
    std::string err;
    const ImportedModel m = CadLoader::load(pathToUtf8(p), &err);
    EXPECT_TRUE(m.empty());
    EXPECT_FALSE(err.empty());
    std::string err2;
    EXPECT_EQ(importModelFile(pathToUtf8(p), &err2), nullptr);
    EXPECT_FALSE(err2.empty());
}

TEST(CadImport, SceneGroupKeepsQualityAcrossProjectReload) {
    ModelImportOptions opt;
    opt.cadQuality = CadQuality::Fine;
    std::string err;
    std::vector<std::string> warnings;
    auto group = importModelFile(pathToUtf8(assemblyStep()), &err, opt, &warnings);
    ASSERT_NE(group, nullptr) << err;
    EXPECT_EQ(group->cadQuality, static_cast<int>(CadQuality::Fine));
    // Her mesh düğümünün sourceIndex'i benzersiz (proje eşlemesi), gizli örnek gizli.
    std::set<int> seen;
    int hidden = 0;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (n.type == SceneNodeType::Mesh) {
            EXPECT_TRUE(seen.insert(n.sourceIndex).second) << n.sourceIndex;
        }
        if (!n.visible) ++hidden;
        for (const auto& c : n.children) walk(*c);
    };
    walk(*group);
    EXPECT_EQ(hidden, 1);
    EXPECT_GE(seen.size(), 7u); // 3 kutu + 2 mil parçası + 2 gövde
    size_t trisFine = 0;
    std::function<void(const SceneNode&)> count = [&](const SceneNode& n) {
        if (n.mesh) trisFine += n.mesh->numTriangles();
        for (const auto& c : n.children) count(*c);
    };
    count(*group);

    // Proje kaydı kaliteyi yazar; yeniden açılış aynı kalitede üçgenler (varsayılan Normal değil).
    SceneGraph graph;
    graph.root()->addChild(std::move(group));
    ProjectData data;
    const std::string dir = pathToUtf8(cadDir());
    const std::string text = projectJsonText(graph, data, dir);
    EXPECT_NE(nlohmann::json::parse(text).dump().find("\"tessellation\":2"), std::string::npos);
    SceneGraph reloaded;
    ProjectData reloadedData;
    ASSERT_TRUE(loadProjectJson(text, dir, reloaded, reloadedData, &err)) << err;
    ASSERT_EQ(reloaded.root()->children.size(), 1u);
    const SceneNode& back = *reloaded.root()->children[0];
    EXPECT_EQ(back.cadQuality, static_cast<int>(CadQuality::Fine));
    size_t trisBack = 0;
    std::function<void(const SceneNode&)> countBack = [&](const SceneNode& n) {
        if (n.mesh) trisBack += n.mesh->numTriangles();
        if (!n.visible) ++hidden;
        for (const auto& c : n.children) countBack(*c);
    };
    countBack(back);
    EXPECT_EQ(trisBack, trisFine);
    EXPECT_EQ(hidden, 2); // gizli örnek yeniden açılışta da gizli
}

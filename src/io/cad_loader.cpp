// cad_loader.cpp — STEP/IGES → ImportedModel (Open CASCADE XCAF + BRepMesh). Bkz. cad_loader.h.
#include "io/cad_loader.h"

#include "materials/disney.h"

#include <BRepBndLib.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_Printer.hxx>
#include <NCollection_HSequence.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_Sequence.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_ColorRGBA.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <TCollection_AsciiString.hxx>
#include <TCollection_ExtendedString.hxx>
#include <TCollection_HAsciiString.hxx>
#include <TDF_Label.hxx>
#include <TDF_Tool.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Iterator.hxx>
#include <UnitsMethods_LengthUnit.hxx>
#include <XCAFApp_Application.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_LayerTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <XCAFDoc_VisMaterial.hxx>
#include <XCAFDoc_VisMaterialTool.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <unordered_map>

namespace photon {

bool CadLoader::available() { return true; }

namespace {

/// OCCT okuyucularının ayarları (Interface_Static) ve XCAF uygulaması süreç genelidir: içe
/// aktarmalar sırayla yapılır. Üçgenleme kendi içinde paraleldir.
std::mutex gOcctMutex;

std::string labelName(const TDF_Label& label) {
    occ::handle<TDataStd_Name> n;
    if (label.IsNull() || !label.FindAttribute(TDataStd_Name::GetID(), n)) return {};
    std::string s = TCollection_AsciiString(n->Get()).ToCString(); // UTF-8
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    return s;
}

/// STEP örnek adları çoğu zaman anlamsızdır (boş, "NAUO12", "=>[0:1:1:3]"): o zaman ürün adı.
bool meaningfulInstanceName(const std::string& s) {
    if (s.empty() || s.rfind("=>", 0) == 0) return false;
    if (s.rfind("NAUO", 0) == 0 &&
        std::all_of(s.begin() + 4, s.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }))
        return false;
    return true;
}

/// Görünüm: renk (yüzey, yoksa genel) ve STEP görüntü malzemesi. Malzeme renkten önceliklidir.
struct Style {
    bool hasColor = false;
    Color3f color{0.72f}; // doğrusal (OCCT sRGB dosya değerlerini doğrusala çevirir)
    float alpha = 1.0f;
    occ::handle<XCAFDoc_VisMaterial> mat;
    bool defined() const { return hasColor || !mat.IsNull(); }
};

Style styleOf(const TDF_Label& label) {
    Style s;
    Quantity_ColorRGBA c;
    if (XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorSurf, c) || XCAFDoc_ColorTool::GetColor(label, XCAFDoc_ColorGen, c)) {
        s.hasColor = true;
        const Quantity_Color& rgb = c.GetRGB();
        s.color = Color3f(static_cast<float>(rgb.Red()), static_cast<float>(rgb.Green()), static_cast<float>(rgb.Blue()));
        s.alpha = c.Alpha();
    }
    s.mat = XCAFDoc_VisMaterialTool::GetShapeMaterial(label);
    return s;
}

/// Aynı görünüm → aynı anahtar (malzeme nesnesi paylaşılır).
std::string styleKey(const Style& s) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%.4f,%.4f,%.4f,%.3f|%p", s.hasColor ? s.color.r : -1.0f, s.color.g, s.color.b,
                  s.alpha, static_cast<const void*>(s.mat.get()));
    return buf;
}

/// Parça adına eklenen görünüm etiketi: malzeme adı, yoksa sRGB onaltılık renk.
std::string styleLabel(const Style& s) {
    if (!s.mat.IsNull() && !s.mat->RawName().IsNull() && s.mat->RawName()->Length() > 0)
        return s.mat->RawName()->ToCString();
    Quantity_Color c(s.color.r, s.color.g, s.color.b, Quantity_TOC_RGB);
    double r = 0, g = 0, b = 0;
    c.Values(r, g, b, Quantity_TOC_sRGB);
    auto byte = [](double v) { return static_cast<int>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0)); };
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", byte(r), byte(g), byte(b));
    return buf;
}

std::shared_ptr<Material> makeMaterial(const Style& s) {
    Color3f base = s.color;
    float metallic = 0.0f, roughness = 0.4f, specular = 0.5f, alpha = s.alpha;
    Color3f emission(0.0f);
    if (!s.mat.IsNull() && s.mat->HasPbrMaterial()) {
        const XCAFDoc_VisMaterialPBR& p = s.mat->PbrMaterial();
        const Quantity_Color& rgb = p.BaseColor.GetRGB();
        base = Color3f(static_cast<float>(rgb.Red()), static_cast<float>(rgb.Green()), static_cast<float>(rgb.Blue()));
        alpha = p.BaseColor.Alpha();
        metallic = std::clamp(p.Metallic, 0.0f, 1.0f);
        roughness = std::clamp(p.Roughness, 0.001f, 1.0f);
        const float ior = std::clamp(p.RefractionIndex, 1.0f, 3.0f);
        specular = std::clamp(std::pow((ior - 1.0f) / (ior + 1.0f), 2.0f) / 0.08f, 0.0f, 2.0f);
        emission = Color3f(p.EmissiveFactor.r(), p.EmissiveFactor.g(), p.EmissiveFactor.b());
    } else if (!s.mat.IsNull() && s.mat->HasCommonMaterial()) {
        // Phong (STEP "surface_style_rendering_with_properties"): parlaklık → üs n = 128·s →
        // Beckmann α = √(2/(n+2)) → GGX pürüzlülüğü √α.
        const XCAFDoc_VisMaterialCommon& c = s.mat->CommonMaterial();
        base = Color3f(static_cast<float>(c.DiffuseColor.Red()), static_cast<float>(c.DiffuseColor.Green()),
                       static_cast<float>(c.DiffuseColor.Blue()));
        alpha = 1.0f - std::clamp(c.Transparency, 0.0f, 1.0f);
        const float n = 128.0f * std::clamp(c.Shininess, 0.0f, 1.0f);
        roughness = std::clamp(std::sqrt(std::sqrt(2.0f / (n + 2.0f))), 0.02f, 1.0f);
    }
    auto d = std::make_shared<DisneyMaterial>(base.clamp(0.0f, 1.0f), metallic, roughness, specular);
    if (!emission.isBlack()) d->setEmission(emission);
    if (alpha < 0.98f) {
        // CAD saydamlığı (kapak, lens, gösterge camı): ışık geçiren kırıcı katman. Kesik doku gibi
        // delik açmak yerine ışığı yüzeyin içinden geçirir; renk tondur.
        d->setSpecularTransmission(1.0f - std::max(alpha, 0.0f));
        d->setRoughness(std::min(roughness, 0.05f));
    }
    return d;
}

/// Yüzün üçgenlerini (BRepMesh çıktısı) parça uzayında ekler. Normaller gerçek yüzeyden
/// (UV düğümlerinde); yüzeyi olmayan (STEP'te üçgenli) yüzlerde üçgenlerin ortalaması.
bool addFace(const TopoDS_Face& face, MeshBuilder& b) {
    TopLoc_Location loc;
    const occ::handle<Poly_Triangulation>& tri = BRep_Tool::Triangulation(face, loc);
    if (tri.IsNull() || tri->NbTriangles() == 0) return false;
    BRepLib_ToolTriangulatedShape::ComputeNormals(face, tri);
    const gp_Trsf trsf = loc.Transformation();
    const bool identity = trsf.Form() == gp_Identity;
    const bool reversed = face.Orientation() == TopAbs_REVERSED;
    const bool flip = reversed != (trsf.VectorialPart().Determinant() < 0.0);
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
            b.addCorner(Vec3f(static_cast<float>(p.X()), static_cast<float>(p.Y()), static_cast<float>(p.Z())),
                        tri->HasNormals() ? Vec3f(static_cast<float>(d.X()), static_cast<float>(d.Y()), static_cast<float>(d.Z()))
                                          : Vec3f(0.0f),
                        Vec2f(0.0f));
        }
    }
    return true;
}

/// Bir gövdenin yüzleri, yüz düzeyi görünüme göre gruplanmış ve üçgenlenmiş (ilk görülme sırası).
struct FaceGroup {
    bool styled = false; ///< yüz/gövde düzeyinde kendi görünümü var (yoksa örneğinkini alır)
    Style style;
    std::shared_ptr<TriangleMesh> mesh;
};
struct Body {
    std::string name;
    std::vector<FaceGroup> groups;
};
/// Parça (XCAF basit şekil etiketi) geometrisi: örnekler arasında paylaşılır.
struct PartGeom {
    std::vector<Body> bodies;
};

using FaceStyleMap = NCollection_IndexedDataMap<TopoDS_Shape, Style, TopTools_ShapeMapHasher>;

struct Ctx {
    occ::handle<XCAFDoc_ShapeTool> shapes;
    occ::handle<XCAFDoc_LayerTool> layers;
    ImportedModel model;
    std::unordered_map<std::string, PartGeom> parts; // etiket girdisi ("0:1:1:3") → geometri
    std::unordered_map<std::string, std::shared_ptr<Material>> materials;
    size_t failedFaces = 0;
    int unnamed = 0;

    std::shared_ptr<Material> material(const Style& s) {
        if (!s.defined()) return nullptr;
        auto& m = materials[styleKey(s)];
        if (!m) m = makeMaterial(s);
        return m;
    }

    std::string nextName(const char* prefix) { return std::string(prefix) + " " + std::to_string(++unnamed); }

    /// Bir yüz kümesini görünüm gruplarına ayırıp üçgenler.
    std::vector<FaceGroup> buildGroups(const TopoDS_Shape& shape, const FaceStyleMap& faceStyles) {
        std::vector<FaceGroup> groups;
        std::vector<MeshBuilder> builders;
        std::unordered_map<std::string, size_t> index;
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
            const TopoDS_Face& face = TopoDS::Face(ex.Current());
            const Style* fs = faceStyles.Seek(face);
            const std::string key = fs ? styleKey(*fs) : std::string();
            auto it = index.find(key);
            if (it == index.end()) {
                it = index.emplace(key, groups.size()).first;
                FaceGroup g;
                g.styled = fs != nullptr;
                if (fs) g.style = *fs;
                groups.push_back(std::move(g));
                builders.emplace_back();
            }
            if (!addFace(face, builders[it->second])) ++failedFaces;
        }
        std::vector<FaceGroup> out;
        for (size_t i = 0; i < groups.size(); ++i) {
            groups[i].mesh = builders[i].build(nullptr);
            if (groups[i].mesh) out.push_back(std::move(groups[i]));
        }
        return out;
    }

    /// Parçanın alt şekil etiketlerindeki görünümler (gövde, kabuk, yüz) yüzlere dağıtılır; küçük
    /// şekil büyüğü ezer. Adlı alt şekiller gövde adı için toplanır.
    void collectSubStyles(const TDF_Label& part, FaceStyleMap& faceStyles,
                          NCollection_IndexedDataMap<TopoDS_Shape, std::string, TopTools_ShapeMapHasher>& names) {
        NCollection_Sequence<TDF_Label> subs;
        XCAFDoc_ShapeTool::GetSubShapes(part, subs);
        std::vector<std::pair<TopoDS_Shape, Style>> styled;
        for (NCollection_Sequence<TDF_Label>::Iterator it(subs); it.More(); it.Next()) {
            const TopoDS_Shape sh = XCAFDoc_ShapeTool::GetShape(it.Value());
            if (sh.IsNull()) continue;
            Style st = styleOf(it.Value());
            if (st.defined()) styled.emplace_back(sh, st);
            const std::string n = labelName(it.Value());
            if (!n.empty() && !names.Contains(sh)) names.Add(sh, n);
        }
        std::stable_sort(styled.begin(), styled.end(),
                         [](const auto& a, const auto& b) { return a.first.ShapeType() < b.first.ShapeType(); });
        for (const auto& [sh, st] : styled) {
            for (TopExp_Explorer ex(sh, TopAbs_FACE); ex.More(); ex.Next()) {
                if (Style* cur = faceStyles.ChangeSeek(ex.Current())) *cur = st;
                else faceStyles.Add(ex.Current(), st);
            }
        }
    }

    const PartGeom& part(const TDF_Label& label, const std::string& partName) {
        TCollection_AsciiString entry;
        TDF_Tool::Entry(label, entry);
        auto found = parts.find(entry.ToCString());
        if (found != parts.end()) return found->second;
        PartGeom geom;
        const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(label);
        if (!shape.IsNull()) {
            FaceStyleMap faceStyles;
            NCollection_IndexedDataMap<TopoDS_Shape, std::string, TopTools_ShapeMapHasher> names;
            collectSubStyles(label, faceStyles, names);
            // Çok gövdeli parça (birden çok katı/kabuk içeren bileşik): her gövde ayrı düğüm.
            std::vector<TopoDS_Shape> bodies;
            if (shape.ShapeType() == TopAbs_COMPOUND) {
                for (TopoDS_Iterator it(shape); it.More(); it.Next())
                    if (TopExp_Explorer(it.Value(), TopAbs_FACE).More()) bodies.push_back(it.Value());
            }
            if (bodies.size() <= 1) bodies.assign(1, shape);
            int k = 0;
            for (const TopoDS_Shape& b : bodies) {
                ++k;
                Body body;
                if (const std::string* n = names.Seek(b)) body.name = *n;
                else body.name = bodies.size() > 1 ? partName + " · " + std::to_string(k) : partName;
                body.groups = buildGroups(b, faceStyles);
                if (!body.groups.empty()) geom.bodies.push_back(std::move(body));
            }
        }
        return parts.emplace(entry.ToCString(), std::move(geom)).first->second;
    }

    /// Gövde → mesh girdileri. Her örnek kendi girdilerini alır (proje dosyası parçaları sourceIndex
    /// ile eşler, benzersiz olmalı); TriangleMesh ve malzeme paylaşılır.
    void addBodyMeshes(const Body& body, const std::string& name, const Style& inherited, std::vector<int>& out) {
        for (const FaceGroup& g : body.groups) {
            ImportedMesh im;
            im.mesh = g.mesh;
            const Style& st = g.styled ? g.style : inherited;
            im.material = material(st);
            im.name = name;
            // Malzeme adı XCAF malzemesinden, yoksa rengin "#RRGGBB" hali (şablonda renkle eşleşir).
            if (st.defined()) im.materialName = styleLabel(st);
            if (body.groups.size() > 1 && st.defined()) im.name += " · " + im.materialName;
            out.push_back(static_cast<int>(model.meshes.size()));
            model.meshes.push_back(std::move(im));
        }
    }

    /// XCAF etiketi (örnek ya da serbest şekil) → düğüm. @p inherited üst montajın görünümü.
    bool buildNode(const TDF_Label& label, const Style& inherited, int depth, ImportedNode& node) {
        if (depth > 64) return false;
        TDF_Label proto = label;
        Style style = inherited;
        node.visible = XCAFDoc_ColorTool::IsVisible(label);
        if (XCAFDoc_ShapeTool::IsReference(label)) {
            if (!XCAFDoc_ShapeTool::GetReferredShape(label, proto)) return false;
            const gp_Trsf t = XCAFDoc_ShapeTool::GetLocation(label).Transformation();
            Mat4f m = Mat4f::identity();
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) m(r, c) = static_cast<float>(t.Value(r + 1, c + 1));
                m(r, 3) = static_cast<float>(t.Value(r + 1, 4));
            }
            node.local = Transform(m);
            const std::string inst = labelName(label);
            node.name = meaningfulInstanceName(inst) ? inst : labelName(proto);
            // Öncelik: örneğin kendi görünümü > parçanınki > üst montajınki.
            if (Style s = styleOf(proto); s.defined()) style = s;
            if (Style s = styleOf(label); s.defined()) style = s;
            node.visible = node.visible && XCAFDoc_ColorTool::IsVisible(proto);
        } else {
            node.name = labelName(proto);
            if (Style s = styleOf(proto); s.defined()) style = s;
        }
        const bool assembly = XCAFDoc_ShapeTool::IsAssembly(proto);
        if (node.name.empty()) node.name = nextName(assembly ? "Montaj" : "Parça");

        if (assembly) {
            NCollection_Sequence<TDF_Label> comps;
            XCAFDoc_ShapeTool::GetComponents(proto, comps);
            for (NCollection_Sequence<TDF_Label>::Iterator it(comps); it.More(); it.Next()) {
                ImportedNode child;
                if (buildNode(it.Value(), style, depth + 1, child)) node.children.push_back(std::move(child));
            }
            return !node.children.empty();
        }
        // Gövde adları parçanın (ürünün) adından: geometri örnekler arasında paylaşılır.
        const std::string protoName = labelName(proto);
        const PartGeom& geom = part(proto, protoName.empty() ? node.name : protoName);
        if (geom.bodies.size() == 1) {
            addBodyMeshes(geom.bodies[0], node.name, style, node.meshes);
        } else {
            for (const Body& body : geom.bodies) {
                ImportedNode child;
                child.name = body.name;
                addBodyMeshes(body, body.name, style, child.meshes);
                node.children.push_back(std::move(child));
            }
        }
        return !node.meshes.empty() || !node.children.empty();
    }

    /// Şeklin katmanı (ilk katman adı). STEP okuyucusu katmanı çoğu zaman ürünün etiketine değil temsil
    /// öğesine (yüz, kabuk) bağlar: önce etiket, sonra alt şekil etiketleri, sonra şeklin kendisi ve yüzleri.
    std::string layerOf(const TDF_Label& label, const TopoDS_Shape& shape) {
        if (layers.IsNull()) return {};
        occ::handle<NCollection_HSequence<TCollection_ExtendedString>> names;
        auto first = [&]() -> std::string {
            return !names.IsNull() && !names->IsEmpty() ? TCollection_AsciiString(names->First()).ToCString() : std::string();
        };
        if (layers->GetLayers(label, names) && !first().empty()) return first();
        NCollection_Sequence<TDF_Label> subs;
        XCAFDoc_ShapeTool::GetSubShapes(label, subs);
        for (NCollection_Sequence<TDF_Label>::Iterator it(subs); it.More(); it.Next())
            if (layers->GetLayers(it.Value(), names) && !first().empty()) return first();
        if (layers->GetLayers(shape, names) && !first().empty()) return first();
        for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next())
            if (layers->GetLayers(ex.Current(), names) && !first().empty()) return first();
        return {};
    }

    /// Çok sayıda serbest yüzey/gövde (çoğu IGES, bazı STEP "yüzey modelleri"): her biri ayrı düğüm
    /// olsa ağaç binlerce satır olurdu. Katmana (IGES seviyesi) göre düğüm, katman içinde renge göre
    /// birleşik mesh.
    void buildMerged(const NCollection_Sequence<TDF_Label>& free) {
        struct Layer {
            std::string name;
            std::vector<std::string> keys;
            std::unordered_map<std::string, std::pair<Style, MeshBuilder>> groups;
        };
        std::vector<Layer> layerList;
        std::unordered_map<std::string, size_t> layerIndex;
        for (NCollection_Sequence<TDF_Label>::Iterator it(free); it.More(); it.Next()) {
            const TDF_Label& label = it.Value();
            const TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(label);
            if (shape.IsNull() || !XCAFDoc_ColorTool::IsVisible(label)) continue;
            const std::string layerName = layerOf(label, shape);
            auto li = layerIndex.find(layerName);
            if (li == layerIndex.end()) {
                li = layerIndex.emplace(layerName, layerList.size()).first;
                layerList.push_back(Layer{layerName, {}, {}});
            }
            Layer& layer = layerList[li->second];
            FaceStyleMap faceStyles;
            NCollection_IndexedDataMap<TopoDS_Shape, std::string, TopTools_ShapeMapHasher> unusedNames;
            collectSubStyles(label, faceStyles, unusedNames);
            const Style own = styleOf(label);
            for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
                const Style* fs = faceStyles.Seek(ex.Current());
                const Style& st = fs ? *fs : own;
                const std::string key = st.defined() ? styleKey(st) : std::string();
                auto g = layer.groups.find(key);
                if (g == layer.groups.end()) {
                    g = layer.groups.emplace(key, std::make_pair(st, MeshBuilder())).first;
                    layer.keys.push_back(key);
                }
                if (!addFace(TopoDS::Face(ex.Current()), g->second.second)) ++failedFaces;
            }
        }
        const bool nested = layerList.size() > 1;
        for (Layer& layer : layerList) {
            ImportedNode ln;
            ln.name = layer.name.empty() ? std::string("Katmansız") : "Katman " + layer.name;
            for (const std::string& key : layer.keys) {
                auto& [st, builder] = layer.groups.at(key);
                ImportedMesh im;
                im.mesh = builder.build(nullptr);
                if (!im.mesh) continue;
                im.material = material(st);
                im.name = st.defined() ? "Yüzeyler · " + styleLabel(st) : std::string("Yüzeyler");
                if (st.defined()) im.materialName = styleLabel(st);
                (nested ? ln.meshes : model.root.meshes).push_back(static_cast<int>(model.meshes.size()));
                model.meshes.push_back(std::move(im));
            }
            if (nested && !ln.meshes.empty()) model.root.children.push_back(std::move(ln));
        }
    }
};

/// XCAF belgesi: uygulama tekildir; belge iş bitince kapatılır.
struct DocGuard {
    occ::handle<XCAFApp_Application> app = XCAFApp_Application::GetApplication();
    occ::handle<TDocStd_Document> doc;
    DocGuard() { app->NewDocument("MDTV-XCAF", doc); }
    ~DocGuard() {
        if (!doc.IsNull() && doc->IsOpened()) app->Close(doc);
    }
};

bool isIdentity(const Transform& t) {
    const Mat4f& m = t.matrix();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (std::abs(m(r, c) - (r == c ? 1.0f : 0.0f)) > 1e-7f) return false;
    return true;
}

std::string lowerExt(const std::string& path) {
    const size_t dot = path.find_last_of('.');
    const size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    std::string e = path.substr(dot);
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

} // namespace

ImportedModel CadLoader::load(const std::string& path, std::string* error, CadQuality quality) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return ImportedModel{};
    };
    const std::string ext = lowerExt(path);
    const bool step = ext == ".stp" || ext == ".step";
    if (!step && ext != ".igs" && ext != ".iges") return fail("CAD dosyası değil: " + path);

    std::lock_guard<std::mutex> lock(gOcctMutex);
    try {
        // OCCT okuyucuları istatistik ve izleme satırlarını konsola yazar; hata zaten @p error'a gelir.
        static const bool quiet = [] {
            for (const occ::handle<Message_Printer>& printer : Message::DefaultMessenger()->Printers())
                printer->SetTraceLevel(Message_Fail);
            return true;
        }();
        (void)quiet;
        DocGuard g;
        if (g.doc.IsNull()) return fail("Open CASCADE belgesi oluşturulamadı");
        // Geometri milimetrede okunur (dosyanın birimi ne olursa olsun çevrilir): CAD toleransları
        // bu ölçeğe göre ayarlıdır. Kök düğüm metreye çevirir.
        XCAFDoc_DocumentTool::SetLengthUnit(g.doc, 1.0, UnitsMethods_LengthUnit_Millimeter);
        // OCCT dosya adlarını UTF-8 alır (Windows'ta geniş karaktere kendisi çevirir).
        if (step) {
            STEPCAFControl_Reader reader;
            reader.SetColorMode(true);
            reader.SetNameMode(true);
            reader.SetLayerMode(true);
            reader.SetPropsMode(false);
            if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) return fail("STEP dosyası okunamadı: " + path);
            if (!reader.Transfer(g.doc)) return fail("STEP dosyasında aktarılabilir şekil yok: " + path);
        } else {
            IGESCAFControl_Reader reader;
            reader.SetColorMode(true);
            reader.SetNameMode(true);
            reader.SetLayerMode(true);
            if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) return fail("IGES dosyası okunamadı: " + path);
            if (!reader.Transfer(g.doc)) return fail("IGES dosyasında aktarılabilir şekil yok: " + path);
        }

        Ctx ctx;
        ctx.shapes = XCAFDoc_DocumentTool::ShapeTool(g.doc->Main());
        ctx.layers = XCAFDoc_DocumentTool::LayerTool(g.doc->Main());
        NCollection_Sequence<TDF_Label> free;
        ctx.shapes->GetFreeShapes(free);
        if (free.IsEmpty()) return fail("Dosyada şekil yok: " + path);

        // Tüm serbest şekiller tek seferde, paralel üçgenlenir. Örnekler aynı yüzü (TShape) paylaşır:
        // her parça bir kez üçgenlenir. Kiriş sapması modelin köşegenine göre.
        BRep_Builder bb;
        TopoDS_Compound all;
        bb.MakeCompound(all);
        bool anyAssembly = false;
        for (NCollection_Sequence<TDF_Label>::Iterator it(free); it.More(); it.Next()) {
            const TopoDS_Shape sh = XCAFDoc_ShapeTool::GetShape(it.Value());
            if (!sh.IsNull()) bb.Add(all, sh);
            anyAssembly = anyAssembly || XCAFDoc_ShapeTool::IsAssembly(it.Value());
        }
        Bnd_Box box;
        BRepBndLib::Add(all, box, false);
        if (box.IsVoid()) return fail("Dosyada yüzey yok (yalnız eğri ya da nokta): " + path);
        const double diag = std::sqrt(box.SquareExtent());
        const CadTessellation q = cadTessellation(quality);
        IMeshTools_Parameters mp;
        mp.Deflection = std::max(diag * q.linearRelative, 1e-4);
        mp.Angle = q.angularRad;
        mp.InParallel = true;
        mp.Relative = false;
        BRepMesh_IncrementalMesh mesher(all, mp);

        // Ağaç: montajlar, örnekler, parçalar. Montajsız çok sayıda serbest şekil birleştirilir.
        constexpr int kMergeThreshold = 64;
        if (!anyAssembly && free.Length() > kMergeThreshold) {
            ctx.buildMerged(free);
            ctx.model.warnings.push_back(std::to_string(free.Length()) +
                                         " serbest yüzey/gövde katmana ve renge göre birleştirildi");
        } else {
            const Style none;
            for (NCollection_Sequence<TDF_Label>::Iterator it(free); it.More(); it.Next()) {
                ImportedNode n;
                if (ctx.buildNode(it.Value(), none, 0, n)) ctx.model.root.children.push_back(std::move(n));
            }
            // Tek serbest şekil: içe aktarılan grup zaten dosyanın adını taşır, ara düğüm gereksiz.
            if (ctx.model.root.children.size() == 1 && isIdentity(ctx.model.root.children[0].local) &&
                ctx.model.root.children[0].visible) {
                ImportedNode only = std::move(ctx.model.root.children[0]);
                ctx.model.root.children.clear();
                ctx.model.root.meshes = std::move(only.meshes);
                ctx.model.root.children = std::move(only.children);
            }
        }
        if (ctx.model.meshes.empty()) return fail("Dosyadaki yüzeyler üçgenlenemedi: " + path);
        if (ctx.failedFaces > 0)
            ctx.model.warnings.push_back(std::to_string(ctx.failedFaces) + " yüz üçgenlenemedi (bozuk ya da kırpılmış yüzey)");
        ctx.model.root.local = Transform::scale(Vec3f(0.001f)); // mm → m
        return std::move(ctx.model);
    } catch (const Standard_Failure& e) {
        // OCCT 8: Standard_Failure std::exception'dan türer; mesajı boş olabilir, türü yine bilgilidir.
        const char* msg = e.what();
        return fail(std::string("Open CASCADE hatası: ") + e.ExceptionType() + (msg && *msg ? std::string(": ") + msg : std::string()) +
                    " (" + path + ")");
    } catch (const std::exception& e) {
        return fail(std::string("CAD içe aktarma hatası: ") + e.what());
    }
}

} // namespace photon

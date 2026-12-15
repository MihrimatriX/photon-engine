// rhino_testkit.cpp — Rhino test dosyaları (openNURBS ONX_Model yazıcısı). Bkz. rhino_testkit.h.
#include "rhino_testkit.h"

#include <cstring>
#include <mutex>

#include "opennurbs_public.h"

namespace photon::rhino_test {

namespace {

void begin() {
    static std::once_flag once;
    std::call_once(once, [] { ON::Begin(); });
}

ON_3dmObjectAttributes attrs(int layer, const wchar_t* name) {
    ON_3dmObjectAttributes a;
    a.m_layer_index = layer;
    if (name) a.SetName(name, true);
    a.m_uuid = ON_CreateId();
    return a;
}

int addMaterial(ONX_Model& model, const ON_Material& m) {
    const ON_ModelComponentReference ref = model.AddModelComponent(m, true);
    return ref.ModelComponent() ? ref.ModelComponent()->Index() : -1;
}

/// Brep'i ekler; ONX_Model bir kopya saklar.
void addGeometry(ONX_Model& model, const ON_Object& geometry, const ON_3dmObjectAttributes& a) {
    model.AddModelGeometryComponent(&geometry, &a, false);
}

bool write(const ONX_Model& model, const std::string& path) {
    const ON_wString wpath(path.c_str());
    return model.Write(static_cast<const wchar_t*>(wpath), 0, nullptr);
}

} // namespace

bool writeScene(const std::string& path, bool inches) {
    begin();
    ONX_Model model;
    model.m_settings.m_ModelUnitsAndTolerances.m_unit_system = inches ? ON_UnitSystem::Inches : ON_UnitSystem::Millimeters;
    model.m_settings.m_ModelUnitsAndTolerances.m_absolute_tolerance = 0.001;

    ON_Material red;
    red.SetName(L"Kırmızı metal");
    red.ToPhysicallyBased();
    red.PhysicallyBased()->SetBaseColor(ON_4fColor(0.8f, 0.1f, 0.1f, 1.0f));
    red.PhysicallyBased()->SetMetallic(1.0);
    red.PhysicallyBased()->SetRoughness(0.3);
    const int redIndex = addMaterial(model, red);

    ON_Material glass;
    glass.SetName(L"Mavi cam");
    glass.SetDiffuse(ON_Color(0, 0, 255));
    glass.SetShine(0.8 * ON_Material::MaxShine);
    glass.SetTransparency(0.5);
    glass.m_index_of_refraction = 1.5;
    const int glassIndex = addMaterial(model, glass);
    if (redIndex < 0 || glassIndex < 0) return false;

    ON_Layer body;
    body.SetName(L"Gövde");
    body.SetRenderMaterialIndex(redIndex);
    const ON_ModelComponentReference bodyRef = model.AddModelComponent(body, true);
    const ON_Layer* bodyLayer = ON_Layer::Cast(bodyRef.ModelComponent());
    if (!bodyLayer) return false;
    const int bodyIndex = bodyLayer->Index();
    ON_Layer screws;
    screws.SetName(L"Vidalar");
    screws.SetParentLayerId(bodyLayer->Id());
    const int screwsIndex = ON_Layer::Cast(model.AddModelComponent(screws, true).ModelComponent())->Index();
    ON_Layer hidden;
    hidden.SetName(L"Gizli");
    hidden.SetVisible(false);
    const int hiddenIndex = ON_Layer::Cast(model.AddModelComponent(hidden, true).ModelComponent())->Index();

    // Kutu (katman malzemesi).
    {
        const ON_3dPoint c[8] = {ON_3dPoint(0, 0, 0),   ON_3dPoint(10, 0, 0),  ON_3dPoint(10, 20, 0),  ON_3dPoint(0, 20, 0),
                                 ON_3dPoint(0, 0, 30), ON_3dPoint(10, 0, 30), ON_3dPoint(10, 20, 30), ON_3dPoint(0, 20, 30)};
        ON_Brep* box = ON_BrepBox(c);
        if (!box) return false;
        addGeometry(model, *box, attrs(bodyIndex, L"Kutu"));
        delete box;
    }
    // Küre (nesne malzemesi): dönel yüzey, kutuplarda tekil kırpmalar.
    {
        ON_Brep* sphere = ON_BrepSphere(ON_Sphere(ON_3dPoint(50, 0, 0), 5.0));
        if (!sphere) return false;
        ON_3dmObjectAttributes a = attrs(bodyIndex, L"Küre");
        a.SetMaterialSource(ON::material_from_object);
        a.m_material_index = glassIndex;
        addGeometry(model, *sphere, a);
        delete sphere;
    }
    // Delikli plaka: dış dörtgen, içte daire (iç döngü).
    {
        const ON_Plane plane(ON_3dPoint(0, 0, -10), ON_3dVector::ZAxis);
        ON_Polyline rect;
        rect.Append(ON_3dPoint(-50, -50, -10));
        rect.Append(ON_3dPoint(50, -50, -10));
        rect.Append(ON_3dPoint(50, 50, -10));
        rect.Append(ON_3dPoint(-50, 50, -10));
        rect.Append(ON_3dPoint(-50, -50, -10));
        ON_PolylineCurve outer(rect);
        ON_Brep* plate = ON_BrepTrimmedPlane(plane, outer);
        if (!plate) return false;
        ON_SimpleArray<ON_Curve*> hole;
        hole.Append(new ON_ArcCurve(ON_Circle(plane, ON_3dPoint(0, 0, -10), 20.0)));
        const bool ok = plate->NewPlanarFaceLoop(0, ON_BrepLoop::inner, hole, false);
        if (ok) addGeometry(model, *plate, attrs(bodyIndex, L"Plaka"));
        delete plate;
        if (!ok) return false;
    }
    // Ekstrüzyon (Rhino'nun hafif silindir/boru nesnesi).
    {
        const ON_Circle circle(ON_Plane(ON_3dPoint(0, 40, 0), ON_3dVector::ZAxis), 3.0);
        ON_Extrusion* tube = ON_Extrusion::Cylinder(ON_Cylinder(circle, 10.0), true, true);
        if (!tube) return false;
        addGeometry(model, *tube, attrs(bodyIndex, L"Boru"));
        delete tube;
    }
    // SubD: birim küpün kontrol ağı.
    {
        ON_Mesh cube(6, 8, false, false);
        const ON_3dPoint v[8] = {ON_3dPoint(0, 0, 0), ON_3dPoint(1, 0, 0), ON_3dPoint(1, 1, 0), ON_3dPoint(0, 1, 0),
                                 ON_3dPoint(0, 0, 1), ON_3dPoint(1, 0, 1), ON_3dPoint(1, 1, 1), ON_3dPoint(0, 1, 1)};
        for (const ON_3dPoint& p : v) cube.SetVertex(cube.VertexCount(), p);
        const int f[6][4] = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}};
        for (int i = 0; i < 6; ++i) cube.SetQuad(i, f[i][0], f[i][1], f[i][2], f[i][3]);
        ON_SubD* subd = ON_SubD::CreateFromMesh(&cube, nullptr, nullptr);
        if (!subd) return false;
        subd->Transform(ON_Xform::TranslationTransformation(ON_3dVector(-30, 0, 0)));
        addGeometry(model, *subd, attrs(bodyIndex, L"Yastık"));
        delete subd;
    }
    // Tek başına yüzey (Brep değil).
    {
        ON_PlaneSurface plane(ON_Plane(ON_3dPoint(0, 0, 50), ON_3dVector::ZAxis));
        plane.SetExtents(0, ON_Interval(0, 10), true);
        plane.SetExtents(1, ON_Interval(0, 10), true);
        addGeometry(model, plane, attrs(bodyIndex, L"Yüzey"));
    }
    // Gizli katmanda nesne renkli mesh.
    {
        ON_Mesh quad(1, 4, false, false);
        quad.SetVertex(0, ON_3dPoint(0, 0, 0));
        quad.SetVertex(1, ON_3dPoint(1, 0, 0));
        quad.SetVertex(2, ON_3dPoint(1, 1, 0));
        quad.SetVertex(3, ON_3dPoint(0, 1, 0));
        quad.SetQuad(0, 0, 1, 2, 3);
        quad.ComputeVertexNormals();
        ON_3dmObjectAttributes a = attrs(hiddenIndex, L"Ağ");
        a.SetColorSource(ON::color_from_object);
        a.m_color = ON_Color(0, 255, 0);
        addGeometry(model, quad, a);
    }
    // Blok: tanım nesnesi (yalnız örnekleriyle görünür) ve iki örnek.
    {
        ON_Brep* screw = ON_BrepCylinder(ON_Cylinder(ON_Circle(ON_Plane::World_xy, 1.0), 5.0), true, true);
        if (!screw) return false;
        ON_3dmObjectAttributes a = attrs(screwsIndex, L"Vida gövdesi");
        a.SetMode(ON::idef_object);
        a.SetMaterialSource(ON::material_from_parent);
        addGeometry(model, *screw, a);
        delete screw;

        ON_InstanceDefinition def;
        def.SetName(L"Vida");
        ON_SimpleArray<ON_UUID> ids;
        ids.Append(a.m_uuid);
        def.SetInstanceGeometryIdList(ids);
        const ON_ModelComponentReference defRef = model.AddModelComponent(def, true);
        if (!defRef.ModelComponent()) return false;
        const ON_UUID defId = defRef.ModelComponent()->Id();

        ON_InstanceRef first;
        first.m_instance_definition_uuid = defId;
        first.m_xform = ON_Xform::TranslationTransformation(ON_3dVector(20, 0, 0));
        ON_3dmObjectAttributes fa = attrs(screwsIndex, L"Vida 1");
        fa.SetMaterialSource(ON::material_from_object);
        fa.m_material_index = glassIndex;
        addGeometry(model, first, fa);

        ON_InstanceRef second;
        second.m_instance_definition_uuid = defId;
        second.m_xform = ON_Xform::TranslationTransformation(ON_3dVector(25, 0, 0));
        addGeometry(model, second, attrs(screwsIndex, nullptr));
    }
    return write(model, path);
}

bool writeMismatchedRenderMesh(const std::string& path) {
    begin();
    ONX_Model model;
    model.m_settings.m_ModelUnitsAndTolerances.m_unit_system = ON_UnitSystem::Millimeters;
    const int layer = model.AddDefaultLayer(L"Varsayılan", ON_Color::Black);
    ON_PlaneSurface* plane = new ON_PlaneSurface(ON_Plane::World_xy);
    plane->SetExtents(0, ON_Interval(0, 10), true);
    plane->SetExtents(1, ON_Interval(0, 10), true);
    ON_Brep brep;
    if (!brep.Create(plane)) return false;
    // Yalnız yarısını örten bir "render meshi": alanı yeniden üçgenlemeninkinin yarısı.
    ON_Mesh* half = new ON_Mesh(1, 4, false, true);
    half->SetVertex(0, ON_3dPoint(0, 0, 0));
    half->SetVertex(1, ON_3dPoint(10, 0, 0));
    half->SetVertex(2, ON_3dPoint(10, 5, 0));
    half->SetVertex(3, ON_3dPoint(0, 5, 0));
    half->SetQuad(0, 0, 1, 2, 3);
    half->ComputeVertexNormals();
    brep.m_F[0].SetMesh(ON::render_mesh, half);
    addGeometry(model, brep, attrs(layer, L"Kare"));
    return write(model, path);
}

bool writeLightsClippingAndEmbedded(const std::string& path, const unsigned char* pngBytes, size_t pngSize) {
    begin();
    ONX_Model model;
    model.m_settings.m_ModelUnitsAndTolerances.m_unit_system = ON_UnitSystem::Millimeters;
    const int layer = model.AddDefaultLayer(L"Sahne", ON_Color::Black);

    // Gömülü PNG dosyası (diskte olmayan sahte bir yol ile referans verilir; 3DM bitmap tablosu)
    const wchar_t* fakePath = L"C:\\nonexistent_machine\\embedded_albedo.png";
    if (pngBytes && pngSize > 0) {
        ON_EmbeddedBitmap eb;
        eb.Create(pngSize);
        if (!eb.m_buffer) return false;
        std::memcpy(const_cast<void*>(eb.m_buffer), pngBytes, pngSize);
        eb.m_buffer_crc32 = ON_CRC32(0, pngSize, pngBytes);
        ON_FileReference fr;
        fr.SetFullPath(fakePath, false);
        eb.SetFileReference(fr);
        model.AddModelComponent(eb, true);
    }

    ON_Material texMat;
    texMat.SetName(L"Gömülü Doku");
    texMat.ToPhysicallyBased();
    texMat.PhysicallyBased()->SetBaseColor(ON_4fColor(1.0f, 1.0f, 1.0f, 1.0f));
    ON_Texture tex;
    tex.m_type = ON_Texture::TYPE::diffuse_texture;
    tex.m_bOn = true;
    tex.m_image_file_reference.SetFullPath(fakePath, false);
    texMat.AddTexture(tex);
    const int matIdx = addMaterial(model, texMat);
    if (matIdx < 0) return false;

    // Mesh nesnesi (OCCT olmadan da okunur)
    {
        ON_Mesh quad(1, 4, false, true);
        quad.SetVertex(0, ON_3dPoint(0, 0, 0));
        quad.SetVertex(1, ON_3dPoint(1000, 0, 0));
        quad.SetVertex(2, ON_3dPoint(1000, 1000, 0));
        quad.SetVertex(3, ON_3dPoint(0, 1000, 0));
        quad.SetTextureCoord(0, 0.0f, 0.0f);
        quad.SetTextureCoord(1, 1.0f, 0.0f);
        quad.SetTextureCoord(2, 1.0f, 1.0f);
        quad.SetTextureCoord(3, 0.0f, 1.0f);
        quad.SetQuad(0, 0, 1, 2, 3);
        quad.ComputeVertexNormals();
        ON_3dmObjectAttributes a = attrs(layer, L"Zemin");
        a.SetMaterialSource(ON::material_from_object);
        a.m_material_index = matIdx;
        addGeometry(model, quad, a);
    }

    // Kesme düzlemi (z = 500 mm, normal +Z → motor uzayında y = 0.5 m, normal +Y)
    {
        ON_Plane pl(ON_3dPoint(0, 0, 500), ON_3dVector::ZAxis);
        ON_ClippingPlaneSurface cp(pl);
        cp.m_clipping_plane.m_plane = pl;
        cp.m_clipping_plane.m_bEnabled = true;
        addGeometry(model, cp, attrs(layer, L"Kesit"));
    }

    // 1. Nokta ışığı (0, 0, 2000 mm → (0, 2, 0) m)
    {
        ON_Light pt;
        pt.SetStyle(ON::world_point_light);
        pt.SetLocation(ON_3dPoint(0, 0, 2000));
        pt.SetDiffuse(ON_Color(255, 255, 255));
        pt.SetIntensity(12.0);
        pt.SetRadius(100.0); // 0.1 m
        addGeometry(model, pt, attrs(layer, L"NoktaIşık"));
    }
    // 2. Yönlü ışık (-Z yönü → -Y yönü)
    {
        ON_Light dir;
        dir.SetStyle(ON::world_directional_light);
        dir.SetLocation(ON_3dPoint(0, 0, 3000));
        dir.SetDirection(ON_3dVector(0, 0, -1));
        dir.SetIntensity(3.5);
        addGeometry(model, dir, attrs(layer, L"Güneş"));
    }
    // 3. Spot ışık
    {
        ON_Light spot;
        spot.SetStyle(ON::world_spot_light);
        spot.SetLocation(ON_3dPoint(1000, 0, 2000));
        spot.SetDirection(ON_3dVector(0, 0, -2000));
        spot.SetSpotAngleDegrees(25.0);
        spot.SetHotSpot(0.6);
        spot.SetIntensity(20.0);
        addGeometry(model, spot, attrs(layer, L"SpotIşık"));
    }
    // 4. Dikdörtgen alan ışığı (köşe (0,0,1500), kenarlar (1000,0,0) ve (0,500,0))
    {
        ON_Light rect;
        rect.SetStyle(ON::world_rectangular_light);
        rect.SetLocation(ON_3dPoint(0, 0, 1500));
        rect.SetLength(ON_3dVector(1000, 0, 0));
        rect.SetWidth(ON_3dVector(0, 500, 0));
        rect.SetDirection(ON_3dVector(0, 0, -1000));
        rect.SetIntensity(8.0);
        addGeometry(model, rect, attrs(layer, L"PanelIşık"));
    }
    // 5. Çizgisel ışık (tüp)
    {
        ON_Light lin;
        lin.SetStyle(ON::world_linear_light);
        lin.SetLocation(ON_3dPoint(-500, 0, 1000));
        lin.SetLength(ON_3dVector(1000, 0, 0));
        lin.SetWidth(ON_3dVector(0, 50, 0));
        lin.SetIntensity(6.0);
        addGeometry(model, lin, attrs(layer, L"TüpIşık"));
    }

    return write(model, path);
}

} // namespace photon::rhino_test

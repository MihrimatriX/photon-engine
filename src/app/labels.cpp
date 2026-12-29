// labels.cpp — Etiketler (logo, ürün etiketi): ekleme, modelde tıklayarak yerleştirme, Malzeme
// sekmesindeki düzenleyici ve görüntü bırakınca sorulan menü. Bkz. materials/label.h.
//
// Etiket malzemeye aittir ve parçanın nesne uzayında saklanır. Yerleştirme, tıklanan noktayı ve
// yüzey normalini parçanın dünya dönüşümünün tersiyle yerel uzaya çevirir; görüntünün üstü kameranın
// yukarısına bakar (kullanıcı gördüğü gibi yapıştırır).
#include "app/application.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "ui/file_dialog.h"
#include "ui/icons.h"
#include "ui/drag_drop.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace photon {

namespace {

/// Kameranın dünya uzayındaki yukarı yönü (ufka göre; tepeden bakışta ileri yön kullanılır).
Vec3f cameraUp(const CameraParams& c) {
    const Vec3f f = (c.target - c.eye).normalized();
    Vec3f right = f.cross(Vec3f(0.0f, 1.0f, 0.0f));
    if (right.lengthSquared() < 1e-8f) return Vec3f(0.0f, 0.0f, -1.0f);
    right = right.normalized();
    return right.cross(f).normalized();
}

/// Parçanın yerel sınır kutusu (mesh konumları ya da küre).
AABB localBounds(const SceneNode& n) {
    if (n.mesh) return n.mesh->bounds();
    if (n.type == SceneNodeType::Sphere && n.sphereRadius > 0.0f)
        return AABB(Vec3f(-n.sphereRadius), Vec3f(n.sphereRadius));
    return AABB(Vec3f(-0.5f), Vec3f(0.5f));
}

const FileDialogFilter kImageFilter[] = {{"Resimler", kImageFilePatterns}};

float roundedBoxDist(float px, float py, float cx, float cy, float hx, float hy, float r) {
    const float qx = std::abs(px - cx) - hx + r, qy = std::abs(py - cy) - hy + r;
    const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

} // namespace

bool writeDemoLabelImage(const std::string& path) {
    // Uzaklık alanlarıyla kenar yumuşatmalı rozet: krem zemin, lacivert çerçeve, turuncu halka ve
    // yazı yerine üç çubuk. Dışı saydam.
    const int w = 512, h = 256;
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
    const float paper[3] = {246, 240, 228}, navy[3] = {24, 36, 64}, orange[3] = {236, 104, 28};
    auto cov = [](float d) { return std::clamp(0.5f - d, 0.0f, 1.0f); };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float fx = static_cast<float>(x) + 0.5f, fy = static_cast<float>(y) + 0.5f;
            float c[3] = {paper[0], paper[1], paper[2]};
            auto mix = [&](const float* col, float t) {
                for (int k = 0; k < 3; ++k) c[k] += (col[k] - c[k]) * t;
            };
            const float box = roundedBoxDist(fx, fy, 256, 128, 248, 120, 52);
            mix(navy, std::clamp(box + 12.5f, 0.0f, 1.0f));
            const float r = std::hypot(fx - 130.0f, fy - 128.0f);
            mix(orange, cov(r - 78.0f));
            mix(paper, cov(std::abs(r - 46.0f) - 9.0f));
            const float bars[3][3] = {{84, 236, 460}, {128, 236, 410}, {172, 236, 350}};
            for (int i = 0; i < 3; ++i) {
                const float* b = bars[i];
                const float d = roundedBoxDist(fx, fy, 0.5f * (b[1] + b[2]), b[0], 0.5f * (b[2] - b[1]), 13, 13);
                mix(i == 1 ? orange : navy, cov(d));
            }
            uint8_t* o = &px[(static_cast<size_t>(y) * w + x) * 4];
            for (int k = 0; k < 3; ++k) o[k] = static_cast<uint8_t>(std::lround(std::clamp(c[k], 0.0f, 255.0f)));
            o[3] = static_cast<uint8_t>(std::lround(255.0f * cov(box)));
        }
    }
    return saveRGBA8PNG(px.data(), w, h, path, false);
}

void Application::setLabelPlacement(Label& l, const SceneNode& node, const Vec3f& pointW, const Vec3f& normalW,
                                    bool backFace) {
    const Transform inv = node.worldTransform().inverse();
    l.center = inv.transformPoint(pointW);
    // Ters dönüşümün normal dönüşümü Mᵀ: dünya normali yerel uzaya.
    l.normal = inv.transformNormal(normalW).normalized();
    l.up = inv.transformVector(cameraUp(cameraParams())).normalized();
    // Ters sarımlı yüzeye (tıklanan yüz modelin "arkası" sayılıyor) etiket ancak iki yüzlü görünür.
    if (backFace) l.twoSided = true;
}

bool Application::addLabel(uint64_t nodeUid, const std::string& image, const Vec3f* pointW, const Vec3f* normalW,
                           bool backFace) {
    if (isUdimPattern(image)) { // etiket tek resimdir
        const std::vector<std::string> files = textureFiles(image);
        return !files.empty() && addLabel(nodeUid, files.front(), pointW, normalW, backFace);
    }
    SceneNode* node = m_s.graph.findByUid(nodeUid);
    if (!node || !node->material) {
        setStatus("Etiket için önce malzemeli bir parça seçin", true);
        return false;
    }
    Label l;
    if (!l.loadImage(image)) {
        setStatus("Görüntü okunamadı: " + ui::fileName(image), true);
        return false;
    }
    const AABB b = localBounds(*node);
    const Vec3f ext = b.pMax - b.pMin;
    l.width = std::max(1e-4f, 0.45f * std::max({ext.x, ext.y, ext.z}));
    if (pointW && normalW) {
        setLabelPlacement(l, *node, *pointW, *normalW, backFace);
    } else {
        // Konum verilmediyse: parçanın ekrandaki ortasına doğru bakan ışının çarptığı yer; ışın
        // başka bir şeye çarparsa sınır kutusunun ortası, kameraya dönük.
        const Transform world = node->worldTransform();
        const Vec3f centerW = world.transformPoint(b.centroid());
        const CameraParams cam = cameraParams();
        const Vec3f eye = cam.eye;
        bool placed = false;
        if (m_s.compiled) {
            Ray r(eye, (centerW - eye).normalized());
            SurfaceInteraction si;
            if (m_s.compiled->intersect(r, si) && m_s.compiled->nodeUidOf(si) == nodeUid) {
                const Vec3f n = si.normal.dot(r.direction) > 0.0f ? -si.normal : si.normal;
                setLabelPlacement(l, *node, si.point, n, si.ng.dot(r.direction) > 0.0f);
                placed = true;
            }
        }
        if (!placed) {
            // Kutunun ortasından kameraya dönük; derinlik parçanın yarısını aşar ki izdüşüm yüzeye
            // ulaşsın (arka yüzleri yön testi eler).
            setLabelPlacement(l, *node, centerW, (eye - centerW).normalized(), false);
            l.depth = 0.6f * std::max({ext.x, ext.y, ext.z});
        }
    }
    pushUndo();
    node->material->labels().push_back(std::move(l));
    addTexture(image);
    // Viewport'a bırakınca bırakılan parça seçilir; panelden eklerken seçim zaten doğru (grup
    // seçiliyse grup kalır).
    if (pointW) selectNode(nodeUid);
    m_s.rightTab = 1;
    m_s.materialTab = 1;
    markDocumentChanged();
    setStatus("Etiket eklendi: " + ui::fileName(image) + ". Yerini değiştirmek için Yerleştir'e basıp modele tıklayın");
    return true;
}

void Application::placeLabelAt(uint64_t hitUid, const Vec3f& pointW, const Vec3f& normalW, bool backFace) {
    SceneNode* owner = m_s.graph.findByUid(m_s.placingLabelNode);
    SceneNode* hit = m_s.graph.findByUid(hitUid);
    const int idx = m_s.placingLabel;
    if (!owner || !owner->material || idx < 0 || idx >= static_cast<int>(owner->material->labels().size())) {
        m_s.placingLabel = -1;
        return;
    }
    if (!hit || hit->material != owner->material) {
        setStatus("Etiket yalnız bu malzemeyi kullanan bir parçaya konabilir", true);
        return;
    }
    pushUndo();
    setLabelPlacement(owner->material->labels()[static_cast<size_t>(idx)], *hit, pointW, normalW, backFace);
    markDocumentChanged();
    setStatus("Etiket yerleştirildi");
}

void Application::drawLabelsSection(SceneNode& node, const std::shared_ptr<Material>& mat) {
    const ui::Palette& pal = ui::palette();
    std::vector<Label>& labels = mat->labels();
    const float w = ImGui::GetContentRegionAvail().x;
    if (ui::GhostButton(ICON_PLUS "  Etiket ekle…", ImVec2(w, 0))) {
        std::string p;
        if (showFileDialog(p, FileDialogMode::Open, "Etiket görüntüsü", kImageFilter, 1)) addLabel(node.uid, p);
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture))
            addLabel(node.uid, static_cast<const char*>(p->Data));
        ImGui::EndDragDropTarget();
    }
    if (labels.empty()) {
        ui::Hint("Logo ya da ürün etiketi (saydam PNG) ekleyin: parçanın yüzeyine yapışır, parçayla birlikte "
                 "hareket eder. Görüntüyü viewport'ta parçanın üzerine bırakmak da etiket ekler.");
        return;
    }
    const AABB b = localBounds(node);
    const Vec3f ext = b.pMax - b.pMin;
    const float size = std::max(1e-4f, std::max({ext.x, ext.y, ext.z}));
    int remove = -1;
    bool changed = false;
    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        Label& l = labels[static_cast<size_t>(i)];
        ImGui::PushID(i);
        ImGui::Spacing();
        // Başlık: dosya adı, yerleştir ve sil.
        const bool placing = m_s.placingLabel == i && m_s.placingLabelNode == node.uid;
        const float bs = ImGui::GetFrameHeight();
        ImGui::AlignTextToFramePadding();
        ImGui::PushStyleColor(ImGuiCol_Text, l.pixels ? pal.text : pal.danger);
        const std::string title = std::string(ICON_TAG "  ") + (l.image.empty() ? "Etiket" : ui::fileName(l.image));
        ImGui::TextUnformatted(title.c_str());
        ImGui::PopStyleColor();
        if (!l.pixels && ImGui::IsItemHovered()) ui::Tooltip(("Görüntü bulunamadı: " + l.image).c_str());
        ImGui::SameLine(w - 2.0f * bs - 4.0f);
        if (ui::IconButton(ICON_CROSSHAIR, "Yerleştir: modelde etiketin merkezine tıklayın", placing)) {
            if (placing) {
                m_s.placingLabel = -1;
            } else {
                m_s.placingLabel = i;
                m_s.placingLabelNode = node.uid;
                m_s.pickFocus = m_s.pickHighlight = false;
            }
        }
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_TRASH_2, "Etiketi sil")) remove = i;

        if (ui::BeginProps("lbl", 0.36f)) {
            std::string img = l.image;
            if (textureSlot("Görüntü", img) && !img.empty()) {
                pushUndo();
                if (!l.loadImage(img)) setStatus("Görüntü okunamadı: " + ui::fileName(img), true);
                changed = true;
            }
            auto slider = [&](const char* label, const char* id, float& v, float lo, float hi, const char* fmt,
                              ImGuiSliderFlags flags = 0, const char* tip = nullptr) {
                ui::Prop(label, tip);
                float x = v;
                if (ui::SliderF(id, &x, lo, hi, fmt, flags)) {
                    coalescedUndo(ImGui::GetID(id));
                    v = x;
                    changed = true;
                }
            };
            ui::Prop("İzdüşüm", "Düzlemsel: düz yüzler, Silindirik: şişe/kutu, Küresel: top/kubbe");
            int projIdx = static_cast<int>(l.projection);
            static const char* kProjNames[] = {"Düzlemsel", "Silindirik", "Küresel"};
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::Combo("##proj", &projIdx, kProjNames, 3)) {
                pushUndo();
                l.projection = static_cast<Label::Projection>(std::clamp(projIdx, 0, 2));
                changed = true;
            }
            slider("Genişlik", "##w", l.width, size * 0.01f, size * 2.0f, "%.4f", ImGuiSliderFlags_Logarithmic,
                   "Parçanın birimiyle; yükseklik görüntünün en-boy oranından");
            slider(l.projection == Label::Projection::Planar ? "Derinlik" : "Yarıçap", "##dep", l.depth, 0.0f,
                   size * 2.0f, "%.4f", 0, "0 = otomatik; silindirik/küreselde sarım yarıçapı");
            slider("Döndür", "##rot", l.rotation, -180.0f, 180.0f, "%.0f°");
            slider("Opaklık", "##op", l.opacity, 0.0f, 1.0f, "%.2f");
            slider("Pürüzlülük", "##rough", l.roughness, 0.0f, 1.0f, "%.2f", 0,
                   "Kâğıt ~0.5, parlak baskı ~0.15, metal folyoda metalikle birlikte düşük");
            slider("Metalik", "##metal", l.metallic, 0.0f, 1.0f, "%.2f", 0, "Metal folyo / sıcak baskı için 1");
            ui::Prop("Aynala");
            bool flip = l.flip;
            if (ui::Toggle("flip", &flip)) {
                pushUndo();
                l.flip = flip;
                changed = true;
            }
            ui::Prop("Arka yüzlere de", "Etiket parçanın içinden geçip arkaya bakan yüzlere de düşer. Ters "
                                        "sarımlı modellerde ve ince levhalarda gerekir");
            bool two = l.twoSided;
            if (ui::Toggle("two", &two)) {
                pushUndo();
                l.twoSided = two;
                changed = true;
            }
            ui::EndProps();
        }
        ImGui::PopID();
    }
    if (remove >= 0) {
        pushUndo();
        labels.erase(labels.begin() + remove);
        if (m_s.placingLabelNode == node.uid) m_s.placingLabel = -1;
        changed = true;
    }
    if (changed) markDocumentChanged(true);
    ImGui::Spacing();
    ui::Hint("Son eklenen etiket üsttedir. Etiketler CPU, Vulkan GPU ve Gerçek Zamanlı viewport'ta "
             "desteklenir; malzemeyle kaydedilir ve varyasyonlara girer.");
}

bool Application::openLabelDrop(const std::string& image, float u, float v) {
    Vec3f hit, n;
    bool back = false;
    const uint64_t uid = pickAt(u, v, &hit, &n, &back);
    SceneNode* node = m_s.graph.findByUid(uid);
    if (!node || !node->material) return false;
    m_s.labelDrop.open = true;
    m_s.labelDrop.image = image;
    m_s.labelDrop.nodeUid = uid;
    m_s.labelDrop.point = hit;
    m_s.labelDrop.normal = n;
    m_s.labelDrop.backFace = back;
    m_s.labelDrop.screenX = m_vpOrigin.x + u * m_vpSize.x;
    m_s.labelDrop.screenY = m_vpOrigin.y + v * m_vpSize.y;
    return true;
}

void Application::drawLabelDropMenu() {
    if (m_s.labelDrop.open) {
        ImGui::OpenPopup("labeldrop");
        ImGui::SetNextWindowPos(ImVec2(m_s.labelDrop.screenX, m_s.labelDrop.screenY));
        m_s.labelDrop.open = false;
    }
    if (!ImGui::BeginPopup("labeldrop")) return;
    AppState::LabelDrop& d = m_s.labelDrop;
    SceneNode* n = m_s.graph.findByUid(d.nodeUid);
    ImGui::TextColored(ui::palette().textDim, "%s → %s", ui::fileName(d.image).c_str(), n ? n->name.c_str() : "?");
    ImGui::Separator();
    if (ImGui::MenuItem(ICON_TAG "  Etiket olarak buraya yapıştır")) {
        addLabel(d.nodeUid, d.image, &d.point, &d.normal, d.backFace);
        ImGui::CloseCurrentPopup();
    }
    auto disney = n ? std::dynamic_pointer_cast<DisneyMaterial>(n->material) : nullptr;
    const TextureRole role = textureRoleFromName(d.image); // "…_normal.png" taban rengi olmasın
    const bool color = role == TextureRole::Unknown || role == TextureRole::BaseColor;
    if (ImGui::MenuItem((ICON_IMAGE "  " + (color ? std::string("Taban rengi dokusu olarak") : std::string(textureRoleName(role)) + " haritası olarak")).c_str(), nullptr, false, disney != nullptr)) {
        const uint64_t targetUid = d.nodeUid;
        const std::string path = d.image;
        selectNode(targetUid);
        if (color) applyTextureSlotAsync(targetUid, TextureSlot::Albedo, path);
        else placeMaps({disney, targetUid}, {path});
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace photon

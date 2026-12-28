// mtlx_loader.cpp — .mtlx belgesi → motor malzemesi.
//
// Her malzeme iki geçişte okunur. Yoklama geçişinde dokuların pikseli okunmaz: grafik kurulur ve her girişin
// motorun ayarlarıyla anlatılıp anlatılamayacağına bakılır (LinearMap: değer = A · doku + b). Anlatılamayanlar
// için grafik gerçek görüntülerle yeniden kurulup pişirilir.
//
// Motorun malzemesinde tek UV dönüşümü vardır. Bütün haritalar aynı dönüşümü kullanıyorsa malzemeye geçer;
// kullanmıyorsa dönüşüm dokuya işlenir.
#include "io/mtlx_loader.h"

#include "core/color/color_management.h"
#include "core/color/transfer.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/math/texture_placement.h"
#include "core/platform/path.h"
#include "io/imported_model.h"
#include "io/mtlx_library.h"
#include "materials/dielectric.h"
#include "materials/disney.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/XmlIo.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <unordered_map>

namespace mx = MaterialX;

namespace photon {
namespace {

using mtlx::Op;
using mtlx::Value;

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isFloatFile(const std::string& path) {
    const std::string ext = lower(pathToUtf8(pathFromUtf8(path).extension()));
    return ext == ".exr" || ext == ".hdr";
}

// ─────────────────────────────── Renk uzayları ───────────────────────────────

using ColorFn = std::function<Color3f(const Color3f&)>;

struct ColorSpaceInfo {
    enum class Kind { Auto, Linear, Srgb, Convert, Unknown } kind = Kind::Auto;
    ColorFn convert;
};

/// MaterialX renk uzayı adı → doğrusal Rec.709. Yaygın adlar burada, gerisi OCIO varsa onunla.
ColorSpaceInfo colorSpace(const std::string& name) {
    using Kind = ColorSpaceInfo::Kind;
    const std::string n = lower(name);
    auto is = [&](std::initializer_list<const char*> names) { return std::any_of(names.begin(), names.end(), [&](const char* s) { return n == s; }); };
    auto gamma = [](float g) { return [g](const Color3f& c) { return Color3f(std::pow(std::max(c.r, 0.0f), g), std::pow(std::max(c.g, 0.0f), g), std::pow(std::max(c.b, 0.0f), g)); }; };
    auto decode = [](const Color3f& c) { return Color3f(srgbDecode(c.r), srgbDecode(c.g), srgbDecode(c.b)); };
    if (n.empty() || n == "auto") return {Kind::Auto, {}};
    if (is({"none", "raw", "data", "linear", "identity", "lin_rec709", "lin_rec709_scene", "utility - raw"})) return {Kind::Linear, {}};
    if (is({"srgb_texture", "srgb", "srgb_rec709_scene", "srgb_rec709_display", "srgb_tx", "utility - srgb - texture"})) return {Kind::Srgb, decode};
    if (is({"acescg", "lin_ap1", "lin_ap1_scene"})) return {Kind::Convert, acescgToRec709};
    if (is({"lin_displayp3", "lin_p3d65_scene"})) return {Kind::Convert, displayP3ToRec709};
    if (is({"srgb_displayp3", "srgb_p3d65_scene"})) return {Kind::Convert, [decode](const Color3f& c) { return displayP3ToRec709(decode(c)); }};
    if (is({"lin_rec2020", "lin_rec2020_scene"})) return {Kind::Convert, rec2020ToRec709};
    if (is({"g22_rec709", "g22_rec709_scene", "gamma22"})) return {Kind::Convert, gamma(2.2f)};
    if (is({"g18_rec709", "g18_rec709_scene", "gamma18"})) return {Kind::Convert, gamma(1.8f)};
    if (is({"g24_rec709", "gamma24", "rec709_display"})) return {Kind::Convert, gamma(2.4f)};
    if (is({"g22_ap1", "g22_ap1_scene"})) return {Kind::Convert, [g = gamma(2.2f)](const Color3f& c) { return acescgToRec709(g(c)); }};
    if (auto conv = colorSpaceToWorking(name))
        return {Kind::Convert, [conv](const Color3f& c) {
                    float v[3] = {c.r, c.g, c.b};
                    conv->apply(v, 1);
                    return Color3f(v[0], v[1], v[2]);
                }};
    return {Kind::Unknown, {}};
}

// ─────────────────────────────── Doğrusal okuma ───────────────────────────────

/// Tek değerli okuma: değer = offset + scale · kanal.
struct ScalarRead {
    MapChannel channel = MapChannel::R;
    float scale = 1.0f, offset = 0.0f;
};

std::optional<ScalarRead> scalarRead(const mtlx::LinearMap& m) {
    if (m.source < 0) return std::nullopt;
    for (int k = 1; k < std::min(m.n, 3); ++k) // renk olarak yazılmış tek değer: satırlar aynı olmalı
        for (int c = 0; c < 4; ++c)
            if (std::abs(m.a[k][c] - m.a[0][c]) > 1e-4f || std::abs(m.b[k] - m.b[0]) > 1e-4f) return std::nullopt;
    const float* a = m.a[0];
    ScalarRead r;
    r.offset = m.b[0];
    int used = 0, last = 0;
    for (int c = 0; c < 4; ++c)
        if (std::abs(a[c]) > 1e-6f) ++used, last = c;
    if (used == 1) {
        r.channel = static_cast<MapChannel>(static_cast<int>(MapChannel::R) + last);
        r.scale = a[last];
        return r;
    }
    if (used == 3 && a[3] == 0.0f && std::abs(a[0] - a[1]) < 1e-3f && std::abs(a[0] - a[2]) < 1e-3f) {
        r.channel = MapChannel::Gray;
        r.scale = a[0] + a[1] + a[2];
        return r;
    }
    return std::nullopt;
}

// ─────────────────────────────── UV dönüşümü ───────────────────────────────

/// MaterialX UV dönüşümü (t yukarı) → motorun matrisi (v aşağı).
TextureMatrix downward(const Affine2& a) {
    TextureMatrix m;
    m.m00 = a.m[0], m.m01 = -a.m[1], m.m10 = -a.m[3], m.m11 = a.m[4];
    m.tx = a.m[1] + a.m[2];
    m.ty = 1.0f - a.m[4] - a.m[5];
    return m;
}

struct Placement {
    float repeat = 1.0f;
    TexturePlacement place;
    TextureMatrix matrix() const { return textureMatrix(place, repeat, true); }
};

/// Dönüşümü tekrar + döndürme + kaydırma olarak yazar. Aynalama ve eğme yazılamaz (boş döner).
std::optional<Placement> placementOf(const Affine2& uv, bool periodic) {
    TextureMatrix m = downward(uv);
    if (periodic) { // yinelenen dokuda kaymanın tam sayı kısmı görünmez
        m.tx -= std::round(m.tx);
        m.ty -= std::round(m.ty);
    }
    const float su = std::hypot(m.m00, m.m01), sv = std::hypot(m.m10, m.m11);
    if (su < 1e-4f || sv < 1e-4f) return std::nullopt;
    Placement p;
    p.repeat = su;
    p.place.stretch = std::abs(sv / su - 1.0f) < 1e-5f ? 1.0f : sv / su;
    float deg = std::atan2(-m.m01 / su, m.m00 / su) / DEG_TO_RAD;
    if (std::abs(deg - std::round(deg)) < 1e-3f) deg = std::round(deg);
    p.place.rotation = deg == 0.0f ? 0.0f : deg;
    const TextureMatrix r = p.matrix();
    // tex = M · (uv − kaydırma) + t₀: istenen t'yi veren kaydırma.
    const float det = r.m00 * r.m11 - r.m01 * r.m10, dx = r.tx - m.tx, dy = r.ty - m.ty;
    auto snap = [](float v) { return std::abs(v) < 1e-5f ? 0.0f : v; };
    p.place.offset = Vec2f(snap((r.m11 * dx - r.m01 * dy) / det), snap((r.m00 * dy - r.m10 * dx) / det));
    const TextureMatrix f = p.matrix();
    const float tol = 1e-3f * std::max({su, sv, 1.0f});
    for (float e : {f.m00 - m.m00, f.m01 - m.m01, f.m10 - m.m10, f.m11 - m.m11, f.tx - m.tx, f.ty - m.ty})
        if (std::abs(e) > tol) return std::nullopt;
    return p;
}

// ─────────────────────────────── Belge okuyucu ───────────────────────────────

class NodeResolver;
class Reader;

/// Kurulan bir grafik. Yoklama ağında görüntüler 1×1'dir; gerçek ağda dosyadan okunur.
struct Net {
    Net(Reader& r, bool p);
    Reader& reader;
    bool probe;
    mtlx::Graph graph;
    mtlx::BuildContext ctx;
    std::unordered_map<std::string, int> memo;
    int missing = 0; ///< bulunamayan dosya sayısı: girişin varsayılanı kullanılır
};

/// Bir girişin bağlandığı yer.
struct Connection {
    mx::NodePtr node;
    std::string output;
    mx::InputPtr value;          ///< bağlı değil: değeri taşıyan giriş
    std::string interfaceName;   ///< dışarıdaki düğümün girişi (özel düğümün grafiği)
    bool broken = false;
};

class Reader {
public:
    Reader(std::shared_ptr<const mtlx::Library> l, mx::DocumentPtr d, std::filesystem::path dir)
        : lib(std::move(l)), doc(std::move(d)), m_dir(std::move(dir)) {}

    Connection follow(mx::InputPtr in) const;
    std::string nodeDefOf(const mx::NodePtr& node, mx::NodeDefPtr* own = nullptr) const;
    int build(Net& net, const mx::NodePtr& node, const std::string& output, mtlx::InputResolver* outer, int depth);
    std::string resolveFile(const mx::InputPtr& in, std::string& written) const;
    std::shared_ptr<const mtlx::GraphImage> load(const std::string& path, const std::string& cs, bool color, bool probe);

    std::shared_ptr<const mtlx::Library> lib;
    mx::DocumentPtr doc;
    std::set<std::string> unsupportedNodes, missingFiles, averaged, ignored, unknownSpaces, flattened;

private:
    std::filesystem::path m_dir;
    std::unordered_map<std::string, std::shared_ptr<const mtlx::GraphImage>> m_images;
};

std::shared_ptr<const mtlx::GraphImage> loadCallback(const std::string& path, const std::string& cs, bool color, void* user) {
    const Net& net = *static_cast<Net*>(user);
    return net.reader.load(path, cs, color, net.probe);
}

Net::Net(Reader& r, bool p) : reader(r), probe(p) {
    ctx.graph = &graph;
    ctx.loadImage = &loadCallback;
    ctx.user = this;
}

/// hextiledimage ve hextilednormalmap: altıgen karoları rastgele döndürüp karıştırır. Motorda karşılığı yok;
/// aynı doku aynı sıklıkta düz döşenir (tiledimage) ve kullanıcıya bildirilir.
bool isHexTiled(const mx::NodePtr& node) { return node->getCategory().rfind("hextiled", 0) == 0; }

/// Düğümün girişleri: bağlıysa üreten ağ, yazılmışsa sabit, değilse tanımının varsayılanı.
class NodeResolver final : public mtlx::InputResolver {
public:
    NodeResolver(Net& net, mx::NodePtr node, std::string id, mx::NodeDefPtr own, mtlx::InputResolver* outer, int depth)
        : m_net(net), m_node(std::move(node)), m_id(std::move(id)), m_own(std::move(own)), m_outer(outer), m_depth(depth) {}

    int input(const std::string& name, int components) override {
        std::string type, value, geom;
        const bool known = definition(name, type, value, geom);
        const int n = std::max(known && mtlx::componentsOf(type) > 0 ? mtlx::componentsOf(type) : components, 1);
        if (const mx::InputPtr in = m_node->getActiveInput(isHexTiled(m_node) && name == "uvtiling" ? "tiling" : name)) {
            const Connection c = m_net.reader.follow(in);
            if (!c.interfaceName.empty()) return m_outer ? m_outer->input(c.interfaceName, n) : -1;
            if (c.broken) {
                m_net.ctx.unsupported.push_back(m_node->getName() + "." + name + " (kopuk bağlantı)");
                return -1;
            }
            if (c.node) {
                const bool same = c.node->getParent() == m_node->getParent();
                return m_net.reader.build(m_net, c.node, c.output, same ? m_outer : nullptr, m_depth + 1);
            }
            if (c.value && !c.value->getValueString().empty()) return constant(c.value, n);
        }
        if (!known) return -1;
        if (!m_own) return m_net.reader.lib->defaultInput(m_net.ctx, m_id, name, n);
        if (geom == "UV0" && n == 2) return m_net.graph.add(Op::TexCoord, 2, {});
        return m_net.graph.constant(broadcast(mtlx::parseValue(value), mtlx::componentsOf(type)), n);
    }

    std::string string(const std::string& name) override {
        if (const mx::InputPtr in = m_node->getActiveInput(name)) {
            const Connection c = m_net.reader.follow(in);
            if (!c.interfaceName.empty()) return m_outer ? m_outer->string(c.interfaceName) : std::string();
            if (c.value) return c.value->getValueString();
        }
        std::string type, value, geom;
        return definition(name, type, value, geom) ? value : std::string();
    }

    bool file(const std::string& name, std::string& path, std::string& colorspace) override {
        const mx::InputPtr in = m_node->getActiveInput(name);
        if (!in) return false;
        const Connection c = m_net.reader.follow(in);
        if (!c.interfaceName.empty()) return m_outer && m_outer->file(c.interfaceName, path, colorspace);
        if (!c.value || c.value->getValueString().empty()) return false;
        std::string written;
        path = m_net.reader.resolveFile(c.value, written);
        if (path.empty()) {
            m_net.reader.missingFiles.insert(written);
            ++m_net.missing;
            return false;
        }
        // Renk uzayı yalnız renk türünde anlamlıdır; vektör ve sayı dosyadaki değerdir.
        const std::string& type = m_node->getType();
        colorspace = type.rfind("color", 0) == 0 || type == "multioutput" ? c.value->getActiveColorSpace() : "raw";
        return true;
    }

private:
    static Value broadcast(const Value& v, int n) { return n == 1 ? Value::splat(v[0]) : v; }

    bool definition(const std::string& name, std::string& type, std::string& value, std::string& geom) const {
        if (m_own) {
            const mx::InputPtr in = m_own->getActiveInput(name);
            if (!in) return false;
            type = in->getType(), value = in->getValueString(), geom = in->getDefaultGeomPropString();
            return true;
        }
        mtlx::Library::InputInfo info;
        if (!m_net.reader.lib->input(m_id, name, info)) return false;
        type = info.type, value = info.value, geom = info.defaultGeomProp;
        return true;
    }

    int constant(const mx::InputPtr& in, int n) {
        Value v = broadcast(mtlx::parseValue(in->getValueString()), mtlx::componentsOf(in->getType()));
        if (in->getType().rfind("color", 0) == 0)
            if (const ColorSpaceInfo cs = colorSpace(in->getActiveColorSpace()); cs.convert) {
                const Color3f c = cs.convert(Color3f(v[0], v[1], v[2]));
                v[0] = c.r, v[1] = c.g, v[2] = c.b;
            }
        return m_net.graph.constant(v, n);
    }

    Net& m_net;
    mx::NodePtr m_node;
    std::string m_id;
    mx::NodeDefPtr m_own; ///< belgenin kendi düğüm tanımı (yoksa standart kütüphane)
    mtlx::InputResolver* m_outer;
    int m_depth;
};

/// Bağlantıyı düğüm grafiklerinin giriş ve çıkışlarından geçerek üreten düğüme kadar izler.
Connection Reader::follow(mx::InputPtr in) const {
    auto nodeIn = [&](const mx::ConstElementPtr& scope, const std::string& name) -> mx::NodePtr {
        if (const auto graph = scope ? scope->asA<mx::GraphElement>() : nullptr)
            if (const mx::NodePtr n = graph->getNode(name)) return n;
        return doc->getNode(name);
    };
    auto broken = [] {
        Connection c;
        c.broken = true;
        return c;
    };
    for (int guard = 0; in && guard < 32; ++guard) {
        if (in->hasInterfaceName()) {
            const auto graph = in->getAncestorOfType<mx::NodeGraph>();
            if (graph && graph->hasNodeDefString()) {
                Connection c;
                c.interfaceName = in->getInterfaceName();
                return c;
            }
            if (const mx::InputPtr gi = graph ? graph->getInput(in->getInterfaceName()) : nullptr) {
                in = gi;
                continue;
            }
        }
        if (in->hasNodeGraphString() || (in->hasOutputString() && !in->hasNodeName())) {
            mx::OutputPtr out = in->getConnectedOutput();
            for (int k = 0; out && !out->hasNodeName() && out->hasNodeGraphString() && k < 32; ++k) out = out->getConnectedOutput();
            const mx::NodePtr node = out ? nodeIn(out->getParent(), out->getNodeName()) : nullptr;
            if (!node) return broken();
            return {node, out->getOutputString(), nullptr, {}, false};
        }
        if (in->hasNodeName()) {
            const mx::NodePtr node = nodeIn(in->getParent()->getParent(), in->getNodeName());
            if (!node) return broken();
            return {node, in->getOutputString(), nullptr, {}, false};
        }
        Connection c;
        c.value = in;
        return c;
    }
    return broken();
}

/// Düğümün tanımının adı. @p own: tanım standart kütüphanede değil, belgenin kendisinde.
std::string Reader::nodeDefOf(const mx::NodePtr& node, mx::NodeDefPtr* own) const {
    if (node->hasNodeDefString() && !lib->category(node->getNodeDefString()).empty()) return node->getNodeDefString();
    mx::NodeDefPtr nd = node->getNodeDef();
    if (!nd) nd = node->getNodeDef(mx::EMPTY_STRING, true);
    if (!nd) return {};
    if (lib->category(nd->getName()).empty()) {
        if (!own) return {};
        *own = nd;
    }
    return nd->getName();
}

int Reader::build(Net& net, const mx::NodePtr& node, const std::string& output, mtlx::InputResolver* outer, int depth) {
    const std::string key = node->getNamePath() + "|" + output;
    if (!outer)
        if (auto it = net.memo.find(key); it != net.memo.end()) return it->second;
    auto unsupported = [&](const std::string& what) {
        net.ctx.unsupported.push_back(what);
        return -1;
    };
    if (depth > 64) return unsupported(node->getCategory() + " (derinlik)");
    if (!outer) net.memo[key] = -1; // döngüye karşı
    const int missing = net.missing;
    mx::NodeDefPtr own;
    std::string id = nodeDefOf(node, &own);
    if (id.empty()) return unsupported(node->getCategory());
    if (node->getCategory() == "hextiledimage" && !own) {
        flattened.insert(node->getCategory());
        id = "ND_tiledimage_" + node->getType();
    }
    NodeResolver in(net, node, id, own, outer, depth);
    int r = -1;
    if (!own) {
        r = lib->buildNode(net.ctx, id, output, in, depth);
    } else {
        // Belgede tanımlı düğüm: grafiği açılır, arayüz girişleri bu düğümden okunur.
        const mx::InterfaceElementPtr impl = own->getImplementation();
        const mx::NodeGraphPtr graph = impl ? impl->asA<mx::NodeGraph>() : nullptr;
        mx::OutputPtr out;
        if (graph) out = output.empty() ? nullptr : graph->getOutput(output);
        if (graph && !out && !graph->getOutputs().empty()) out = graph->getOutputs().front();
        const mx::NodePtr inner = out ? graph->getNode(out->getNodeName()) : nullptr;
        if (!inner) return unsupported(node->getCategory());
        r = build(net, inner, out->getOutputString(), &in, depth + 1);
    }
    if (net.missing != missing) r = -1; // dosyası olmayan doku siyah değil, girişin varsayılanı olsun
    if (!outer) net.memo[key] = r;
    return r;
}

/// Doku yolu: fileprefix ve belirteçler uygulanır; önce malzemeyi yazan dosyanın, sonra belgenin klasörüne
/// göre aranır. Bulunamazsa boş döner, @p written belgede yazan addır.
std::string Reader::resolveFile(const mx::InputPtr& in, std::string& written) const {
    written = in->getResolvedValueString();
    std::replace(written.begin(), written.end(), '\\', '/');
    const std::filesystem::path file = pathFromUtf8(written);
    std::vector<std::filesystem::path> tries;
    if (file.is_absolute()) {
        tries.push_back(file);
    } else {
        if (const std::string& uri = in->getActiveSourceUri(); !uri.empty()) tries.push_back(pathFromUtf8(uri).parent_path() / file);
        tries.push_back(m_dir / file);
    }
    tries.push_back(m_dir / file.filename());
    tries.push_back(m_dir / "textures" / file.filename());
    for (const auto& t : tries) {
        const std::string p = pathToUtf8(t.lexically_normal());
        if (!textureFiles(p).empty()) return p;
    }
    return {};
}

/// Grafiğin görüntüsü: doğrusal RGB (+ alfa). Yoklamada piksel okunmaz.
std::shared_ptr<const mtlx::GraphImage> Reader::load(const std::string& path, const std::string& cs, bool color, bool probe) {
    using Encoding = mtlx::GraphImage::Encoding;
    const bool isFloat = isFloatFile(path);
    ColorSpaceInfo info = color ? colorSpace(cs) : ColorSpaceInfo{ColorSpaceInfo::Kind::Linear, {}};
    if (info.kind == ColorSpaceInfo::Kind::Unknown) {
        unknownSpaces.insert(cs);
        info = {};
    }
    if (info.kind == ColorSpaceInfo::Kind::Auto) info.kind = isFloat ? ColorSpaceInfo::Kind::Linear : ColorSpaceInfo::Kind::Srgb;
    Encoding enc = info.kind == ColorSpaceInfo::Kind::Linear ? Encoding::Linear : info.kind == ColorSpaceInfo::Kind::Srgb ? Encoding::Srgb : Encoding::Converted;
    if (isFloat && enc == Encoding::Srgb) enc = Encoding::Converted; // kayan noktalı dosyada sRGB eğrisi
    const std::string key = path + (enc == Encoding::Linear ? "|raw" : enc == Encoding::Srgb ? "|srgb" : "|" + cs);
    const std::string cacheKey = key + (probe ? "|?" : "");
    if (auto it = m_images.find(cacheKey); it != m_images.end()) return it->second;

    auto img = std::make_shared<mtlx::GraphImage>();
    img->encoding = enc;
    std::error_code ec;
    const auto mtime = std::filesystem::last_write_time(pathFromUtf8(path), ec).time_since_epoch().count();
    img->key = key + "|" + std::to_string(static_cast<long long>(mtime));
    std::optional<Image> pixels;
    if (probe) {
        pixels.emplace(1, 1);
    } else if (isFloat) {
        pixels = lower(path).ends_with(".hdr") ? loadImageHDR(path) : loadImageEXR(path);
    } else {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (loadRGBA8(path, rgba, w, h) && w > 0 && h > 0) {
            const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
            std::vector<uint8_t> rgb(count * 3u);
            auto alpha = std::make_shared<std::vector<float>>(count);
            bool hasAlpha = false;
            for (size_t i = 0; i < count; ++i) {
                for (size_t k = 0; k < 3; ++k) rgb[i * 3 + k] = rgba[i * 4 + k];
                (*alpha)[i] = rgba[i * 4 + 3] / 255.0f;
                hasAlpha |= rgba[i * 4 + 3] != 255;
            }
            if (hasAlpha) img->alpha = std::move(alpha);
            pixels = Image::createCompact8(w, h, rgb.data(), enc == Encoding::Srgb ? Image::StorageFormat::U8Srgb : Image::StorageFormat::U8Linear);
        }
    }
    std::shared_ptr<const mtlx::GraphImage> r;
    if (pixels && pixels->width() > 0) {
        if (enc == Encoding::Converted && !probe && info.convert) {
            Image out(pixels->width(), pixels->height());
            for (int y = 0; y < out.height(); ++y)
                for (int x = 0; x < out.width(); ++x) out.setPixel(x, y, info.convert(pixels->getPixel(x, y)));
            pixels = std::move(out);
        }
        img->rgb = std::make_shared<const Image>(std::move(*pixels));
        r = std::move(img);
    }
    m_images.emplace(cacheKey, r);
    return r;
}

// ─────────────────────────────── Yüzey → malzeme ───────────────────────────────

enum class Use { Color, Scalar, Normal, Height };

/// Bir yuvaya bağlanacak doku: değer = offset + scale · kanal (Scalar, Height) ya da tint · renk (Color).
struct MapRef {
    std::string path;
    MapChannel channel = MapChannel::Auto;
    float scale = 1.0f, offset = 0.0f;
    Color3f tint{1.0f};
    bool directX = false;
};

/// Motorun yuvaları hangi doğrusal okumaları anlar?
enum class Form {
    Range,     ///< pürüzlülük, metalik: herhangi bir aralık
    Factor,    ///< değer = k · doku (opaklık)
    Invertible,///< k · doku ya da k · (1 − doku) (vernik, geçirgenlik, ...)
    Occlusion, ///< 1 − güç · (1 − doku), ters de olabilir
    Any,       ///< kabartma: ölçek ve sıfır noktası önemsiz
    Red,       ///< yer değiştirme: kanal seçilemez, kırmızı okunur
};

struct Request {
    Use use = Use::Color;
    Form form = Form::Any;
    bool hdr = false; ///< 1'i aşabilen renk: pişirilirse EXR yazılır
    std::function<int(Net&)> build;
    std::function<void(const MapRef&)> apply;
};

bool nearly(float a, float b, float eps = 2e-3f) { return std::abs(a - b) <= eps; }

class Surface {
public:
    Surface(Reader& r, mx::NodePtr shader, std::string id) : m_r(r), m_shader(std::move(shader)), m_id(std::move(id)), m_probe(r, true) {}

    /// Yüzey modelini okur; tanınmıyorsa false.
    bool read();
    void displacement(const mx::NodePtr& node);
    /// Dokuları bağlar ve malzemeyi verir.
    std::shared_ptr<Material> finish();

private:
    // Girişler
    bool has(const char* name) const {
        mtlx::Library::InputInfo info;
        return name && m_r.lib->input(m_id, name, info);
    }
    bool authored(const char* name) const { return name && m_shader->getActiveInput(name) != nullptr; }
    int root(Net& net, const char* name) {
        const size_t bad = net.ctx.unsupported.size();
        NodeResolver in(net, m_shader, m_id, nullptr, nullptr, 0);
        const int r = in.input(name, 1);
        if (r >= 0 && net.ctx.unsupported.size() == bad) return r;
        collectUnsupported(net);
        mtlx::Library::InputInfo info;
        if (!m_r.lib->input(m_id, name, info) || info.value.empty()) return -1;
        return m_r.lib->defaultInput(net.ctx, m_id, name, 1);
    }
    void collectUnsupported(Net& net) {
        m_r.unsupportedNodes.insert(net.ctx.unsupported.begin(), net.ctx.unsupported.end());
        net.ctx.unsupported.clear();
    }
    int probe(const char* name) {
        if (!has(name)) return -1;
        auto [it, fresh] = m_roots.try_emplace(name, -1);
        if (fresh) it->second = root(m_probe, name);
        return it->second;
    }
    bool varying(const char* name) {
        const int i = probe(name);
        return i >= 0 && m_probe.graph.varying(i);
    }
    /// Sabit değer; dokulu girişte dokunun ortalaması.
    Value value(const char* name, const Value& def) {
        const int i = probe(name);
        if (i < 0) return def;
        if (!m_probe.graph.varying(i)) {
            const Value v = m_probe.graph.eval(i, Vec2f(0.0f));
            return m_probe.graph.componentsOf(i) == 1 ? Value::splat(v[0]) : v;
        }
        m_r.averaged.insert(name);
        const int j = root(real(), name);
        if (j < 0) return def;
        mtlx::BakeOptions small;
        small.maxResolution = small.proceduralResolution = 256;
        return mtlx::bake(real().graph, j, small).value;
    }
    float num(const char* name, float def) { return value(name, Value::splat(def))[0]; }
    Color3f color(const char* name, const Color3f& def) {
        const Value v = value(name, Value{{def.r, def.g, def.b, 1.0f}});
        return Color3f(v[0], v[1], v[2]);
    }
    Net& real() {
        if (!m_real) m_real = std::make_unique<Net>(m_r, false);
        return *m_real;
    }

    // Yuvalar
    void request(Use use, Form form, std::function<int(Net&)> build, std::function<void(const MapRef&)> apply, bool hdr = false) {
        m_requests.push_back({use, form, hdr, std::move(build), std::move(apply)});
    }
    std::function<int(Net&)> source(const char* name) {
        return [this, name](Net& net) { return root(net, name); };
    }
    /// @p layer verilirse taban rengin kökünü alıp üstüne bir çarpan ekler (dokulu vernik rengi).
    void baseColor(const char* name, const char* weight, const Color3f& def, const std::function<int(Net&, int)>& layer = {});
    void occlusion(std::function<int(Net&)> build);
    void range(const char* name, std::string& slot, MapChannel PbrMaps::*channel, float PbrMaps::*lo, float PbrMaps::*hi, MapChannel natural, float& constant);
    /// Kaydırıcı + isteğe bağlı harita: dokulu girişte harita bağlanır, kaydırıcı çarpan olur.
    void layer(const char* name, float def, ScalarMap PbrMaps::*slot, std::function<void(float)> set, float gain = 1.0f);
    void opacity(const char* name, float threshold);
    void normal(const char* name);
    void emission(const char* amount, const char* tint, float gain);
    void transmissionColor(const char* name, float transmission);
    /// Motorda karşılığı olmayan girişler: yalnız bağlı ya da varsayılandan farklı olanlar bildirilir.
    void ignore(std::initializer_list<const char*> names) {
        for (const char* n : names) {
            const mx::InputPtr in = m_shader->getActiveInput(n);
            if (!in) continue;
            const Connection c = m_r.follow(in);
            mtlx::Library::InputInfo info;
            if (!c.node && m_r.lib->input(m_id, n, info)) {
                const std::string written = c.value ? c.value->getValueString() : std::string();
                if (written.empty() || info.value.empty() || mtlx::parseValue(written).v == mtlx::parseValue(info.value).v) continue;
            }
            m_r.ignored.insert(n);
        }
    }

    void principled(bool openPbr);
    void gltf();
    void preview();
    void disney();
    void unlit();
    struct Glass {
        Color3f tint{1.0f}, absorption{1.0f}, scatter{0.0f};
        float depth = 0.0f, scatterAnisotropy = 0.0f, abbe = 0.0f, film = 0.0f, filmIor = 1.4f;
        bool thin = false;
    };
    std::shared_ptr<Material> glass(const Glass& g) const;

    std::optional<MapRef> direct(const Request& rq, int root, const TextureMatrix& uv) const;
    MapRef bake(const Request& rq, bool textureSpace, const TextureMatrix& placement);

    Reader& m_r;
    mx::NodePtr m_shader;
    std::string m_id;
    Net m_probe;
    std::unique_ptr<Net> m_real;
    std::unordered_map<std::string, int> m_roots;
    std::vector<Request> m_requests;

    std::shared_ptr<DisneyMaterial> m_d = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    std::shared_ptr<Material> m_glass;
    PbrMaps m_maps;
    std::string m_albedo, m_rough, m_metal, m_normal, m_opacity, m_emission, m_displacement;
    float m_roughness = 0.5f, m_metallic = 0.0f;
};

/// Rengi tek değerli bir dokuyla çarpan kök: (renk, gölge). AO'yu renkten ayırır.
std::optional<std::pair<int, int>> splitOcclusion(const mtlx::Graph& g, int i) {
    if (i < 0 || g.node(i).op != Op::Multiply || g.node(i).in.size() < 2) return std::nullopt;
    for (int k = 0; k < 2; ++k) {
        const int c = g.node(i).in[static_cast<size_t>(k)], s = g.node(i).in[static_cast<size_t>(1 - k)];
        if (!g.varying(s)) continue;
        const auto m = mtlx::linearMap(g, s);
        const auto r = m ? scalarRead(*m) : std::nullopt;
        if (r && (nearly(r->offset + r->scale, 1.0f) || nearly(r->offset, 1.0f))) return std::pair(c, s);
    }
    return std::nullopt;
}

void Surface::occlusion(std::function<int(Net&)> build) {
    request(Use::Scalar, Form::Occlusion, std::move(build), [this](const MapRef& r) {
        m_maps.ao.path = r.path;
        m_maps.ao.channel = r.channel == MapChannel::R ? MapChannel::Auto : r.channel;
        m_maps.ao.invert = r.scale < 0.0f;
        m_maps.aoStrength = std::clamp(std::abs(r.scale), 0.0f, 1.0f);
    });
}

void Surface::baseColor(const char* name, const char* weight, const Color3f& def, const std::function<int(Net&, int)>& layer) {
    auto product = [this, name, weight, layer](Net& net) {
        int c = root(net, name);
        const int w = weight && has(weight) ? root(net, weight) : -1;
        if (c < 0) return c;
        if (w >= 0 && (net.graph.varying(w) || net.graph.eval(w, Vec2f(0.0f))[0] != 1.0f)) c = net.graph.add(Op::Multiply, 3, {c, w});
        return layer ? layer(net, c) : c;
    };
    const mtlx::Graph& g = m_probe.graph;
    const int i = product(m_probe);
    if (i < 0) {
        m_d->setBaseColor(def);
        return;
    }
    int c = i;
    std::function<int(Net&)> build = product;
    if (const auto ao = splitOcclusion(g, i)) {
        c = ao->first;
        build = [product](Net& net) {
            const int p = product(net);
            const auto s = splitOcclusion(net.graph, p);
            return s ? s->first : p;
        };
        occlusion([product](Net& net) {
            const auto s = splitOcclusion(net.graph, product(net));
            return s ? s->second : -1;
        });
    }
    if (!g.varying(c)) {
        const Value v = g.eval(c, Vec2f(0.0f));
        m_d->setBaseColor(g.componentsOf(c) == 1 ? Color3f(v[0]) : Color3f(v[0], v[1], v[2]));
        return;
    }
    request(Use::Color, Form::Any, std::move(build), [this](const MapRef& r) {
        m_albedo = r.path;
        m_maps.tint = r.tint;
        m_d->setBaseColor(r.tint.clamp(0.0f, 1.0f));
    });
}

void Surface::range(const char* name, std::string& slot, MapChannel PbrMaps::*channel, float PbrMaps::*lo, float PbrMaps::*hi, MapChannel natural, float& constant) {
    if (!varying(name)) {
        constant = std::clamp(num(name, constant), 0.0f, 1.0f);
        return;
    }
    request(Use::Scalar, Form::Range, source(name), [this, &slot, channel, lo, hi, natural, &constant](const MapRef& r) {
        slot = r.path;
        m_maps.*channel = r.channel == natural ? MapChannel::Auto : r.channel;
        m_maps.*lo = r.offset;
        m_maps.*hi = r.offset + r.scale;
        constant = std::clamp(r.offset + 0.5f * r.scale, 0.0f, 1.0f);
    });
}

void Surface::layer(const char* name, float def, ScalarMap PbrMaps::*slot, std::function<void(float)> set, float gain) {
    if (!varying(name)) {
        set(gain * num(name, def));
        return;
    }
    request(Use::Scalar, Form::Invertible, source(name), [this, slot, set, gain](const MapRef& r) {
        ScalarMap& m = m_maps.*slot;
        m.path = r.path;
        m.channel = r.channel == MapChannel::R ? MapChannel::Auto : r.channel;
        m.invert = r.scale < 0.0f;
        set(gain * std::abs(r.scale));
    });
}

/// Kesme (presence) opaklığı. @p threshold > 0: altı tamamen saydam, üstü tamamen opak.
void Surface::opacity(const char* name, float threshold) {
    auto build = [this, name, threshold](Net& net) {
        const int o = root(net, name);
        if (o < 0 || threshold <= 0.0f) return o;
        return net.graph.add(Op::IfGreaterEq, 1, {o, net.graph.constant(Value::splat(threshold), 1)});
    };
    if (!varying(name)) {
        float o = std::clamp(num(name, 1.0f), 0.0f, 1.0f);
        if (threshold > 0.0f) o = o >= threshold ? 1.0f : 0.0f;
        m_d->setOpacity(o);
        return;
    }
    request(Use::Scalar, Form::Factor, build, [this](const MapRef& r) {
        m_opacity = r.path;
        m_maps.opacityChannel = r.channel;
        m_d->setOpacity(std::clamp(r.scale, 0.0f, 1.0f));
    });
}

/// Işıma: şiddet · renk. Dokulu renk ışıma haritası olur, şiddet çarpanı.
void Surface::emission(const char* amount, const char* tint, float gain) {
    const float lum = (amount ? num(amount, 1.0f) : 1.0f) * gain;
    if (lum <= 0.0f) return;
    if (!varying(tint)) {
        m_d->setEmission(color(tint, Color3f(0.0f)) * lum);
        return;
    }
    request(Use::Color, Form::Any, source(tint), [this, lum](const MapRef& r) {
        m_emission = r.path;
        m_d->setEmission(r.tint * lum);
    }, true);
}

/// Motorun tek taban rengi hem difüzü hem geçen ışığı boyar: geçirgenlik payınca geçiş rengine kayar.
void Surface::transmissionColor(const char* name, float transmission) {
    if (transmission <= 0.0f || !has(name) || varying(name)) return;
    for (const Request& r : m_requests)
        if (r.use == Use::Color) return; // dokulu tabanda doku kalır
    m_d->setBaseColor(lerp(m_d->baseColor(), color(name, Color3f(1.0f)), std::clamp(transmission, 0.0f, 1.0f)));
}

/// Normal girişi: normalmap (doku, şiddet, DirectX yeşili), bump ya da heighttonormal (yükseklik).
void Surface::normal(const char* name) {
    if (!has(name)) return;
    const mx::InputPtr in = m_shader->getActiveInput(name);
    if (!in) return;
    Connection c = m_r.follow(in);
    for (int guard = 0; c.node && guard < 8; ++guard) {
        const mx::NodePtr node = c.node;
        const std::string category = node->getCategory();
        std::string id = m_r.nodeDefOf(node);
        auto constant = [&](const char* input, const Value& def) {
            NodeResolver r(m_probe, node, id, nullptr, nullptr, 0);
            const int i = r.input(input, 1);
            if (i < 0) return def;
            if (m_probe.graph.varying(i)) {
                m_r.averaged.insert(category + "." + input);
                return def;
            }
            const Value v = m_probe.graph.eval(i, Vec2f(0.0f));
            return m_probe.graph.componentsOf(i) == 1 ? Value::splat(v[0]) : v;
        };
        auto next = [&](const char* input) {
            const mx::InputPtr i = node->getActiveInput(input);
            c = i ? m_r.follow(i) : Connection{};
        };
        auto height = [&](const char* input, float strength) {
            request(Use::Height, Form::Any, [this, node, id, input](Net& net) {
                NodeResolver r(net, node, id, nullptr, nullptr, 0);
                return r.input(input, 1);
            }, [this, strength](const MapRef& r) {
                m_maps.bump = {r.path, r.channel == MapChannel::R ? MapChannel::Auto : r.channel, r.scale < 0.0f};
                m_maps.bumpStrength = strength * std::abs(r.scale);
            });
        };
        if (category == "dot") {
            next("in");
            continue;
        }
        if (category == "bump") {
            height("height", constant("scale", Value::splat(1.0f))[0]);
            next("normal"); // altında bir normal haritası olabilir
            continue;
        }
        const bool gltf = category == "gltf_normalmap", hex = category == "hextilednormalmap";
        if (category != "normalmap" && !gltf && !hex) {
            m_r.unsupportedNodes.insert(category);
            return;
        }
        const Value scale = gltf ? Value::splat(1.0f) : constant(hex ? "strength" : "scale", Value::splat(1.0f));
        if (!gltf && !hex) {
            const mx::InputPtr src = node->getActiveInput("in");
            const Connection up = src ? m_r.follow(src) : Connection{};
            if (up.node && up.node->getCategory() == "heighttonormal") {
                const float s = scale[0];
                c = up;
                const mx::NodePtr h = up.node;
                const std::string hid = m_r.nodeDefOf(h);
                NodeResolver r(m_probe, h, hid, nullptr, nullptr, 0);
                const int k = r.input("scale", 1);
                const float hs = k >= 0 && !m_probe.graph.varying(k) ? m_probe.graph.eval(k, Vec2f(0.0f))[0] : 1.0f;
                request(Use::Height, Form::Any, [this, h, hid](Net& net) {
                    NodeResolver hr(net, h, hid, nullptr, nullptr, 0);
                    return hr.input("in", 1);
                }, [this, s, hs](const MapRef& m) {
                    m_maps.bump = {m.path, m.channel == MapChannel::R ? MapChannel::Auto : m.channel, m.scale < 0.0f};
                    m_maps.bumpStrength = s * hs * std::abs(m.scale);
                });
                return;
            }
        }
        const bool flip = hex ? constant("flip_g", Value{})[0] > 0.5f : scale[0] * scale[1] < 0.0f;
        if (hex) {
            m_r.flattened.insert(category);
            id = "ND_tiledimage_vector3";
        }
        if (gltf) id = "ND_gltf_image_vector3_vector3_1_0"; // gltf_normalmap = gltf_image + normalmap
        request(Use::Normal, Form::Any, [this, node, id, image = gltf || hex, flip](Net& net) {
            NodeResolver r(net, node, id, nullptr, nullptr, 0);
            const int i = image ? m_r.lib->buildNode(net.ctx, id, "", r) : r.input("in", 3);
            if (i < 0 || !flip) return i;
            mtlx::Graph& g = net.graph;
            const int green = g.add(Op::Invert, 1, {g.add(Op::Extract, 1, {i}, 1), g.constant(Value::splat(1.0f), 1)});
            return g.add(Op::Combine, 3, {g.add(Op::Extract, 1, {i}, 0), green, g.add(Op::Extract, 1, {i}, 2)});
        }, [this, s = std::abs(scale[0])](const MapRef& r) {
            m_normal = r.path;
            m_maps.normalStrength = s;
            m_maps.normalDirectX = r.directX;
        });
        return;
    }
}

/// surfacematerial'in displacementshader girişi: skaler yer değiştirme.
void Surface::displacement(const mx::NodePtr& node) {
    if (!node || m_glass) return;
    const std::string id = m_r.nodeDefOf(node);
    if (id != "ND_displacement_float") {
        m_r.ignored.insert("displacement (vektör)");
        return;
    }
    NodeResolver in(m_probe, node, id, nullptr, nullptr, 0);
    const int s = in.input("scale", 1), v = in.input("displacement", 1);
    if (v < 0 || !m_probe.graph.varying(v)) return;
    const float scale = s >= 0 && !m_probe.graph.varying(s) ? m_probe.graph.eval(s, Vec2f(0.0f))[0] : 1.0f;
    request(Use::Height, Form::Red, [node, id](Net& net) {
        NodeResolver r(net, node, id, nullptr, nullptr, 0);
        return r.input("displacement", 1);
    }, [this, scale](const MapRef& r) {
        m_displacement = r.path;
        m_d->setDisplacementScale(scale * r.scale);
        m_d->setDisplacementMidlevel(r.scale != 0.0f ? -r.offset / r.scale : 0.0f);
    });
}

std::shared_ptr<Material> Surface::glass(const Glass& g) const {
    // Köpük: ince duvarlı camda motorun kırılma indisi filmin indisidir (içi hava).
    const float ior = g.thin && g.film > 0.0f ? g.filmIor : m_d->ior();
    auto m = std::make_shared<Dielectric>(std::clamp(ior, 1.0001f, 3.0f), g.tint.clamp(0.0f, 1.0f), m_roughness <= 0.02f ? 0.0f : m_roughness);
    if (g.thin) {
        m->setThinWalled(true);
        m->setThinFilm(g.film);
        return m;
    }
    if (g.depth > 0.0f) {
        m->setAbsorption(g.absorption.clamp(0.0f, 1.0f), g.depth);
        // MaterialX saçılma katsayısını renk / derinlik olarak tanımlar.
        const float s = std::max({g.scatter.r, g.scatter.g, g.scatter.b});
        if (s > 0.0f) m->setScattering(s / g.depth, g.scatter / s, g.scatterAnisotropy);
    }
    m->setAbbe(g.abbe);
    m->setThinFilm(g.film);
    return m;
}

/// OpenPBR ve Standard Surface: aynı katmanlar, farklı adlar ve birimler.
void Surface::principled(bool openPbr) {
    auto n = [&](const char* open, const char* standard) { return openPbr ? open : standard; };
    DisneyMaterial& d = *m_d;
    const char* coat = n("coat_weight", "coat");
    const bool coated = varying(coat) || num(coat, 0.0f) > 0.0f;
    // Vernik altındaki her şeyi mix(1, coat_color, coat) ile çarpar; motorun vernik rengi tek değerdir. Dokulu
    // vernik rengi aynı çarpanla taban rengine geçer (metalde ve difüzde aynı sonuç).
    const bool coatMap = coated && !varying(coat) && varying("coat_color");
    std::function<int(Net&, int)> tint;
    if (coatMap)
        tint = [this, w = num(coat, 0.0f)](Net& net, int base) {
            const int c = root(net, "coat_color");
            if (c < 0) return base;
            mtlx::Graph& g = net.graph;
            const int under = w >= 1.0f ? c : g.add(Op::Mix, 3, {c, g.constant(Value::splat(1.0f), 3), g.constant(Value::splat(w), 1)});
            return g.add(Op::Multiply, 3, {base, under});
        };
    baseColor("base_color", n("base_weight", "base"), Color3f(0.8f), tint);
    range(n("base_metalness", "metalness"), m_metal, &PbrMaps::metalnessChannel, &PbrMaps::metalnessMin, &PbrMaps::metalnessMax, MapChannel::B, m_metallic);
    range("specular_roughness", m_rough, &PbrMaps::roughnessChannel, &PbrMaps::roughnessMin, &PbrMaps::roughnessMax, MapChannel::G, m_roughness);
    d.setDiffuseRoughness(num(n("base_diffuse_roughness", "diffuse_roughness"), 0.0f));
    layer(n("specular_weight", "specular"), 1.0f, &PbrMaps::specular, [&d](float v) { d.setSpecular(std::clamp(v, 0.0f, 1.0f)); }, 0.5f);
    d.setEdgeTint(color("specular_color", Color3f(1.0f)));
    d.setIor(num(n("specular_ior", "specular_IOR"), 1.5f));
    layer(n("specular_roughness_anisotropy", "specular_anisotropy"), 0.0f, &PbrMaps::anisotropy, [&d](float v) { d.setAnisotropy(v); });

    const char* transmission = n("transmission_weight", "transmission");
    const bool fuzzy = varying(n("fuzz_weight", "sheen")) || num(n("fuzz_weight", "sheen"), 0.0f) > 0.0f;
    const float film = n("thin_film_weight", nullptr) && num("thin_film_weight", 0.0f) <= 0.0f ? 0.0f : num("thin_film_thickness", 0.0f) * (openPbr ? 1000.0f : 1.0f);
    const float filmIor = num(n("thin_film_ior", "thin_film_IOR"), 1.4f);
    const bool thin = num(n("geometry_thin_walled", "thin_walled"), 0.0f) > 0.5f;
    normal(n("geometry_normal", "normal"));
    if (!varying(transmission) && num(transmission, 0.0f) >= 0.99f && m_requests.empty() && m_metallic <= 0.01f && !coated && !fuzzy && !varying("transmission_color")) {
        // Tam geçirgen, dokusuz yalıtkan: motorun cam malzemesi (soğurma, saçılma, ince duvar, dispersiyon).
        Glass g;
        g.depth = num("transmission_depth", 0.0f);
        const Color3f tc = color("transmission_color", Color3f(1.0f));
        (g.depth > 0.0f ? g.absorption : g.tint) = tc;
        g.scatter = color("transmission_scatter", Color3f(0.0f));
        g.scatterAnisotropy = num("transmission_scatter_anisotropy", 0.0f);
        if (!openPbr) g.abbe = num("transmission_dispersion", 0.0f);
        else if (const float s = num("transmission_dispersion_scale", 0.0f); s > 0.0f) g.abbe = num("transmission_dispersion_abbe_number", 20.0f) / s;
        g.film = film;
        g.filmIor = filmIor;
        g.thin = thin;
        m_glass = glass(g);
        return;
    }
    if (thin) m_r.ignored.insert(n("geometry_thin_walled", "thin_walled"));
    layer(transmission, 0.0f, &PbrMaps::transmission, [&d](float v) { d.setSpecularTransmission(v); });
    transmissionColor("transmission_color", d.specularTransmission());

    layer(n("subsurface_weight", "subsurface"), 0.0f, &PbrMaps::subsurface, [&d](float v) { d.setSubsurface(v); });
    if (d.subsurface() > 0.0f || varying(n("subsurface_weight", "subsurface"))) {
        d.setSubsurfaceScale(num(n("subsurface_radius", "subsurface_scale"), 1.0f));
        d.setSubsurfaceRadius(color(n("subsurface_radius_scale", "subsurface_radius"), Color3f(1.0f)));
        d.setSubsurfaceAnisotropy(num(n("subsurface_scatter_anisotropy", "subsurface_anisotropy"), 0.0f));
        if (!varying("subsurface_color")) transmissionColor("subsurface_color", d.subsurface());
    }
    if (fuzzy) {
        d.setSheen(num(n("fuzz_weight", "sheen"), 0.0f));
        d.setSheenRoughness(num(n("fuzz_roughness", "sheen_roughness"), 0.5f));
        const char* fuzz = n("fuzz_color", "sheen_color");
        if (varying(fuzz))
            request(Use::Color, Form::Any, source(fuzz), [this](const MapRef& r) {
                m_maps.sheenColorMap = r.path;
                m_d->setSheenColor(r.tint);
            });
        else d.setSheenColor(color(fuzz, Color3f(1.0f)));
    }
    if (coated) {
        layer(coat, 0.0f, &PbrMaps::coat, [&d](float v) { d.setClearCoat(v); });
        layer("coat_roughness", openPbr ? 0.0f : 0.1f, &PbrMaps::coatRoughness, [&d](float v) { d.setClearCoatRoughness(v); });
        d.setCoatIor(num(n("coat_ior", "coat_IOR"), openPbr ? 1.6f : 1.5f));
        if (!coatMap) d.setCoatTint(color("coat_color", Color3f(1.0f)));
    }
    if (film > 0.0f) d.setThinFilm(film, filmIor);
    if (openPbr) emission("emission_luminance", "emission_color", 1.0f);
    else emission("emission", "emission_color", 1.0f);
    opacity(n("geometry_opacity", "opacity"), 0.0f);
    ignore({"geometry_coat_normal", "coat_normal", "specular_rotation", "coat_anisotropy", "coat_roughness_anisotropy", "transmission_extra_roughness"});
}

void Surface::gltf() {
    DisneyMaterial& d = *m_d;
    m_metallic = m_roughness = 1.0f;
    baseColor("base_color", nullptr, Color3f(1.0f));
    range("metallic", m_metal, &PbrMaps::metalnessChannel, &PbrMaps::metalnessMin, &PbrMaps::metalnessMax, MapChannel::B, m_metallic);
    range("roughness", m_rough, &PbrMaps::roughnessChannel, &PbrMaps::roughnessMin, &PbrMaps::roughnessMax, MapChannel::G, m_roughness);
    normal("normal");
    d.setIor(num("ior", 1.5f));
    layer("specular", 1.0f, &PbrMaps::specular, [&d](float v) { d.setSpecular(std::clamp(v, 0.0f, 1.0f)); }, 0.5f);
    d.setEdgeTint(color("specular_color", Color3f(1.0f)));
    d.setAnisotropy(num("anisotropy_strength", 0.0f));
    const bool coated = varying("clearcoat") || num("clearcoat", 0.0f) > 0.0f;
    const float film = num("iridescence", 0.0f) > 0.0f ? num("iridescence_thickness", 100.0f) : 0.0f;
    const int alphaMode = static_cast<int>(num("alpha_mode", 0.0f));
    const Color3f sheen = varying("sheen_color") ? Color3f(1.0f) : color("sheen_color", Color3f(0.0f));
    if (!varying("transmission") && num("transmission", 0.0f) >= 0.99f && m_requests.empty() && m_metallic <= 0.01f && !coated && sheen.isBlack() && alphaMode == 0) {
        Glass g;
        g.tint = d.baseColor();
        g.thin = num("thickness", 0.0f) <= 0.0f; // glTF: kalınlık yoksa ince duvar
        g.depth = num("attenuation_distance", 0.0f);
        g.absorption = color("attenuation_color", Color3f(1.0f));
        if (const float disp = num("dispersion", 0.0f); disp > 0.0f) g.abbe = 20.0f / disp;
        g.film = film;
        g.filmIor = num("iridescence_ior", 1.3f);
        m_glass = glass(g);
        return;
    }
    if (varying("occlusion")) occlusion(source("occlusion"));
    layer("transmission", 0.0f, &PbrMaps::transmission, [&d](float v) { d.setSpecularTransmission(v); });
    if (coated) {
        layer("clearcoat", 0.0f, &PbrMaps::coat, [&d](float v) { d.setClearCoat(v); });
        layer("clearcoat_roughness", 0.0f, &PbrMaps::coatRoughness, [&d](float v) { d.setClearCoatRoughness(v); });
        d.setCoatIor(1.5f);
    }
    if (!sheen.isBlack()) {
        d.setSheenRoughness(num("sheen_roughness", 0.0f));
        if (varying("sheen_color")) {
            request(Use::Color, Form::Any, source("sheen_color"), [this](const MapRef& r) {
                m_maps.sheenColorMap = r.path;
                const float w = std::max({r.tint.r, r.tint.g, r.tint.b, 1e-4f});
                m_d->setSheen(std::min(w, 1.0f));
                m_d->setSheenColor(r.tint / w);
            });
        } else {
            const float w = std::max({sheen.r, sheen.g, sheen.b});
            d.setSheen(std::min(w, 1.0f));
            d.setSheenColor(sheen / w);
        }
    }
    if (film > 0.0f) d.setThinFilm(film, num("iridescence_ior", 1.3f));
    emission(nullptr, "emissive", has("emissive_strength") ? num("emissive_strength", 1.0f) : 1.0f);
    if (alphaMode != 0) opacity("alpha", alphaMode == 1 ? num("alpha_cutoff", 0.5f) : 0.0f);
    ignore({"clearcoat_normal", "anisotropy_rotation"});
}

void Surface::preview() {
    DisneyMaterial& d = *m_d;
    m_roughness = 0.5f;
    baseColor("diffuseColor", nullptr, Color3f(0.18f));
    range("roughness", m_rough, &PbrMaps::roughnessChannel, &PbrMaps::roughnessMin, &PbrMaps::roughnessMax, MapChannel::G, m_roughness);
    d.setIor(num("ior", 1.5f));
    if (num("useSpecularWorkflow", 0.0f) > 0.5f) {
        m_maps.specGloss = true;
        m_maps.specularFactor = Color3f(1.0f);
        if (varying("specularColor"))
            request(Use::Color, Form::Any, source("specularColor"), [this](const MapRef& r) {
                m_maps.specularColorMap = r.path;
                m_maps.specularFactor = r.tint;
            });
        else m_maps.specularFactor = color("specularColor", Color3f(0.0f));
    } else {
        range("metallic", m_metal, &PbrMaps::metalnessChannel, &PbrMaps::metalnessMin, &PbrMaps::metalnessMax, MapChannel::B, m_metallic);
    }
    if (varying("clearcoat") || num("clearcoat", 0.0f) > 0.0f) {
        layer("clearcoat", 0.0f, &PbrMaps::coat, [&d](float v) { d.setClearCoat(v); });
        layer("clearcoatRoughness", 0.01f, &PbrMaps::coatRoughness, [&d](float v) { d.setClearCoatRoughness(v); });
    }
    emission(nullptr, "emissiveColor", 1.0f);
    normal("normal");
    if (varying("occlusion")) occlusion(source("occlusion"));
    const float threshold = num("opacityThreshold", 0.0f);
    if (threshold > 0.0f || varying("opacity") || num("opacityMode", 0.0f) > 0.5f) {
        opacity("opacity", threshold);
    } else if (const float o = std::clamp(num("opacity", 1.0f), 0.0f, 1.0f); o < 1.0f) {
        // "transparent": opaklık yalnız difüzü azaltır, yansıma kalır → kırılan cam.
        d.setSpecularTransmission(1.0f - o);
        if (m_requests.empty()) d.setBaseColor(lerp(d.baseColor(), Color3f(1.0f), 1.0f - o));
    }
}

void Surface::disney() {
    DisneyMaterial& d = *m_d;
    baseColor("baseColor", nullptr, Color3f(0.16f));
    range("metallic", m_metal, &PbrMaps::metalnessChannel, &PbrMaps::metalnessMin, &PbrMaps::metalnessMax, MapChannel::B, m_metallic);
    range("roughness", m_rough, &PbrMaps::roughnessChannel, &PbrMaps::roughnessMin, &PbrMaps::roughnessMax, MapChannel::G, m_roughness);
    layer("anisotropic", 0.0f, &PbrMaps::anisotropy, [&d](float v) { d.setAnisotropy(v); });
    layer("specular", 0.5f, &PbrMaps::specular, [&d](float v) { d.setSpecular(std::clamp(v, 0.0f, 1.0f)); });
    d.setIor(num("ior", 1.5f));
    if (const float s = num("sheen", 0.0f); s > 0.0f) {
        d.setSheen(s);
        const Color3f b = d.baseColor();
        const float m = std::max({b.r, b.g, b.b, 1e-4f});
        d.setSheenColor(lerp(Color3f(1.0f), b / m, std::clamp(num("sheenTint", 0.5f), 0.0f, 1.0f)));
    }
    layer("clearcoat", 0.0f, &PbrMaps::coat, [&d](float v) { d.setClearCoat(v); });
    d.setClearCoatRoughness(std::sqrt(0.1f + (0.001f - 0.1f) * std::clamp(num("clearcoatGloss", 1.0f), 0.0f, 1.0f)));
    layer("specTrans", 0.0f, &PbrMaps::transmission, [&d](float v) { d.setSpecularTransmission(v); });
    layer("subsurface", 0.0f, &PbrMaps::subsurface, [&d](float v) { d.setSubsurface(v); });
    if (d.subsurface() > 0.0f) d.setSubsurfaceRadius(color("subsurfaceDistance", Color3f(1.0f)));
    if (has("normal")) normal("normal");
}

void Surface::unlit() {
    m_d->setBaseColor(Color3f(0.0f));
    m_d->setSpecular(0.0f);
    m_roughness = 1.0f;
    emission("emission", "emission_color", 1.0f);
    opacity("opacity", 0.0f);
}

/// Yoklama sonucunu motorun ayarına çevirir; anlatılamıyorsa boş döner.
std::optional<MapRef> Surface::direct(const Request& rq, int root, const TextureMatrix& uv) const {
    using Encoding = mtlx::GraphImage::Encoding;
    const auto m = mtlx::linearMap(m_probe.graph, root);
    if (!m || m->source < 0 || m_probe.graph.node(m->source).op != Op::Image) return std::nullopt;
    const mtlx::GraphImage& img = m_probe.graph.image(m_probe.graph.node(m->source).ip);
    const bool isFloat = isFloatFile(img.file);
    MapRef r;
    r.path = img.file;
    if (rq.use == Use::Color) {
        // Renk yuvası 8 bit dosyayı sRGB, kayan noktalıyı doğrusal okur.
        if (m->n < 3 || !(img.encoding == Encoding::Srgb || (isFloat && img.encoding == Encoding::Linear))) return std::nullopt;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(m->b[k]) > 1e-4f || m->a[k][k] < 0.0f) return std::nullopt;
            for (int c = 0; c < 4; ++c)
                if (c != k && std::abs(m->a[k][c]) > 1e-4f) return std::nullopt;
        }
        r.tint = Color3f(m->a[0][0], m->a[1][1], m->a[2][2]);
        return r;
    }
    if (img.encoding != Encoding::Linear) return std::nullopt;
    if (rq.use == Use::Normal) {
        if (m->n != 3) return std::nullopt;
        // Motor normali dokuyla birlikte döndürür: ağın sonucu R · diag(1, ±1, 1) · doku olmalı.
        const float len = std::hypot(uv.m00, uv.m01), c = uv.m00 / len, s = -uv.m01 / len;
        for (float f : {1.0f, -1.0f}) {
            const float want[3][3] = {{c, -s * f, 0.0f}, {s, c * f, 0.0f}, {0.0f, 0.0f, 1.0f}};
            const float b[3] = {0.5f * (1.0f - c + s * f), 0.5f * (1.0f - s - c * f), 0.0f};
            bool same = true;
            for (int k = 0; k < 3; ++k) {
                same &= nearly(m->b[k], b[k]) && m->a[k][3] == 0.0f;
                for (int j = 0; j < 3; ++j) same &= nearly(m->a[k][j], want[k][j]);
            }
            if (same) {
                r.directX = f < 0.0f;
                return r;
            }
        }
        return std::nullopt;
    }
    const auto sc = scalarRead(*m);
    if (!sc || (isFloat && sc->channel == MapChannel::A)) return std::nullopt;
    const float k = sc->scale, b = sc->offset;
    bool ok = false;
    switch (rq.form) {
    case Form::Range: ok = b > -1e-3f && b < 1.001f && b + k > -1e-3f && b + k < 1.001f; break;
    case Form::Factor: ok = nearly(b, 0.0f) && k > 0.0f && k < 1.001f; break;
    case Form::Invertible: ok = (nearly(b, 0.0f) && k > 0.0f) || (k < 0.0f && nearly(b, -k)); break;
    case Form::Occlusion: ok = (nearly(b + k, 1.0f) && k > 0.0f && k < 1.001f) || (nearly(b, 1.0f) && k < 0.0f && k > -1.001f); break;
    case Form::Any: ok = k != 0.0f; break;
    case Form::Red: ok = k != 0.0f && sc->channel == MapChannel::R; break;
    }
    if (!ok) return std::nullopt;
    r.channel = sc->channel;
    r.scale = k;
    r.offset = b;
    return r;
}

/// Ağı gerçek görüntülerle kurup dokuya yazar (önbellekte varsa yeniden yazmaz). UDIM'de karo başına bir dosya.
MapRef Surface::bake(const Request& rq, bool textureSpace, const TextureMatrix& placement) {
    Net& net = real();
    mtlx::Graph& g = net.graph;
    int root = rq.build(net);
    MapRef r;
    if (root < 0) return r;
    if (rq.use == Use::Normal && placement.m01 != 0.0f) {
        // Motor normali dokuyla döndürecek; MaterialX döndürmez: önden ters yöne çevrilir.
        const float len = std::hypot(placement.m00, placement.m01), c = placement.m00 / len, s = -placement.m01 / len;
        auto row = [&](float x, float y) {
            const int d = g.add(Op::DotProduct, 1, {root, g.constant(Value{{x, y, 0.0f, 0.0f}}, 3)});
            return g.add(Op::Add, 1, {d, g.constant(Value::splat(0.5f * (1.0f - x - y)), 1)});
        };
        root = g.add(Op::Combine, 3, {row(c, s), row(-s, c), g.add(Op::Extract, 1, {root}, 2)});
    }
    std::set<std::pair<int, int>> tiles;
    bool floats = false;
    for (int i : g.schedule(root)) {
        if (g.node(i).op != Op::Image) continue;
        const mtlx::GraphImage& img = g.image(g.node(i).ip);
        floats |= isFloatFile(img.file);
        for (const mtlx::UdimTile& t : img.udimTiles) tiles.insert({t.uTile, t.vTile});
    }
    const bool color = rq.use == Use::Color, exr = rq.use == Use::Height || (color && (rq.hdr || floats));
    const char* ext = exr ? ".exr" : ".png";
    mtlx::BakeOptions opt;
    opt.allowTextureSpace = textureSpace;
    opt.planOnly = true;
    const mtlx::BakeResult plan = mtlx::bake(g, root, opt);
    if (plan.kind == mtlx::BakeResult::Kind::Constant) return r;
    char key[96];
    std::snprintf(key, sizeof(key), "mtlx3|%016llx|%dx%d|%d|%d", static_cast<unsigned long long>(g.hash(root)), plan.width, plan.height,
                  plan.textureSpace ? 1 : 0, static_cast<int>(rq.use));
    const std::string path = derivedTexturePath(key, (tiles.empty() ? std::string(ext) : "_" + std::string(kUdimToken) + ext).c_str());
    if (path.empty()) return r;
    opt.planOnly = false;
    if (tiles.empty()) tiles.insert({0, 0});
    for (const auto& [tu, tv] : tiles) {
        const std::string file = udimTilePath(path, 1001 + tu + 10 * tv);
        std::error_code ec;
        const std::filesystem::path out = pathFromUtf8(file);
        if (std::filesystem::file_size(out, ec) > 0 && !ec) continue;
        opt.origin = Vec2f(static_cast<float>(tu), static_cast<float>(tv));
        const mtlx::BakeResult full = mtlx::bake(g, root, opt);
        const std::string tmp = file + ".tmp" + ext;
        bool ok = false;
        if (exr) {
            ok = saveImageEXR(full.image, tmp, ExrCompression::Piz);
        } else {
            const int w = full.image.width(), h = full.image.height();
            std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const Color3f c = full.image.getPixel(x, y);
                    uint8_t* p = &px[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u];
                    for (int k = 0; k < 3; ++k) {
                        const float v = std::clamp(k == 0 ? c.r : k == 1 ? c.g : c.b, 0.0f, 1.0f);
                        p[k] = static_cast<uint8_t>(std::lround((color ? srgbEncode(v) : v) * 255.0f));
                    }
                }
            ok = saveRGBA8PNG(px.data(), w, h, tmp, false);
        }
        if (ok) std::filesystem::rename(pathFromUtf8(tmp), out, ec);
        if (!ok || ec) {
            std::filesystem::remove(pathFromUtf8(tmp), ec);
            return r;
        }
    }
    r.path = path;
    r.channel = rq.use == Use::Color || rq.use == Use::Normal ? MapChannel::Auto : MapChannel::R;
    return r;
}

/// İstenen haritaları bağlar: UV dönüşümü seçilir, anlatılabilen ağlar doğrudan, kalanlar pişirilerek.
std::shared_ptr<Material> Surface::finish() {
    if (m_glass) return m_glass;
    struct Entry { int root; mtlx::BakeResult plan; };
    std::vector<Entry> entries;
    std::optional<Affine2> shared;
    bool same = true, udim = false;
    for (const Request& rq : m_requests) {
        Entry e{rq.build(m_probe), {}};
        if (e.root >= 0) {
            mtlx::BakeOptions plan;
            plan.planOnly = true;
            e.plan = mtlx::bake(m_probe.graph, e.root, plan);
            const Affine2 uv = e.plan.textureSpace ? e.plan.uv : Affine2{};
            if (!shared) shared = uv;
            else same &= *shared == uv;
            for (int i : m_probe.graph.schedule(e.root))
                if (m_probe.graph.node(i).op == Op::Image) udim |= isUdimPattern(m_probe.graph.image(m_probe.graph.node(i).ip).file);
        }
        entries.push_back(std::move(e));
    }
    collectUnsupported(m_probe);
    Affine2 uv;
    Placement place;
    if (shared && same)
        if (const auto p = placementOf(*shared, !udim)) uv = *shared, place = *p;
    const TextureMatrix matrix = place.matrix();
    for (size_t i = 0; i < m_requests.size(); ++i) {
        const Entry& e = entries[i];
        if (e.root < 0) continue;
        const bool fits = e.plan.textureSpace && e.plan.uv == uv;
        std::optional<MapRef> r;
        if (fits) r = direct(m_requests[i], e.root, matrix);
        if (!r) r = bake(m_requests[i], fits, matrix);
        if (!r->path.empty()) m_requests[i].apply(*r);
    }
    DisneyMaterial& d = *m_d;
    d.setTextureScale(place.repeat);
    d.setTexturePlacement(place.place);
    d.setRoughness(m_roughness);
    d.setMetallic(m_metallic);
    d.setPbrMaps(m_maps); // kanal seçimi dokular yüklenirken uygulanır
    if (!m_albedo.empty()) d.setAlbedoMap(m_albedo);
    if (!m_rough.empty()) d.setRoughnessMap(m_rough);
    if (!m_metal.empty()) d.setMetalnessMap(m_metal);
    if (!m_normal.empty()) d.setNormalMap(m_normal);
    if (!m_opacity.empty()) d.setOpacityMap(m_opacity);
    if (!m_emission.empty()) d.setEmissionMap(m_emission);
    if (!m_displacement.empty()) d.setDisplacementMap(m_displacement);
    return m_d;
}

bool Surface::read() {
    const auto is = [&](const char* prefix) { return m_id.rfind(prefix, 0) == 0; };
    if (is("ND_open_pbr_surface")) principled(true);
    else if (is("ND_standard_surface")) principled(false);
    else if (is("ND_gltf_pbr")) gltf();
    else if (is("ND_UsdPreviewSurface")) preview();
    else if (is("ND_disney_principled")) disney();
    else if (is("ND_surface_unlit")) unlit();
    else return false;
    return true;
}

// ─────────────────────────────── Dosya ───────────────────────────────

/// Belgeyi okur. Yol UTF-8'dir: MaterialX'in dosya okuyucusu ANSI sayar, bu yüzden dosya burada açılır;
/// xi:include ile çağrılan belgeler de kendi klasörlerine göre aynı yoldan okunur.
void readDocument(const mx::DocumentPtr& doc, const std::filesystem::path& path, const mx::XmlReadOptions* parent) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("dosya açılamadı: " + pathToUtf8(path));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    mx::XmlReadOptions options = parent ? *parent : mx::XmlReadOptions();
    options.readXIncludeFunction = [dir = path.parent_path()](mx::DocumentPtr d, const mx::FilePath& href, const mx::FileSearchPath&, const mx::XmlReadOptions* o) {
        const std::filesystem::path file = dir / pathFromUtf8(href.asString());
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) readDocument(d, file, o); // standart kütüphane zaten yüklü
    };
    doc->setSourceUri(pathToUtf8(path));
    mx::readFromXmlString(doc, text, mx::FileSearchPath(), &options);
}

std::string joined(const std::set<std::string>& names, size_t limit = 6) {
    std::string s;
    size_t k = 0;
    for (const std::string& n : names) {
        if (k++ == limit) return s + " ve " + std::to_string(names.size() - limit) + " tane daha";
        s += (s.empty() ? "" : ", ") + n;
    }
    return s;
}

} // namespace

std::vector<MtlxMaterial> loadMtlxMaterials(const std::string& path, std::string* error, std::vector<std::string>* warnings) {
    std::vector<MtlxMaterial> out;
    auto fail = [&](const std::string& what) {
        if (error) *error = "MaterialX: " + what;
        out.clear();
        return out;
    };
    try {
        std::string libError;
        const auto lib = mtlx::Library::load(mtlx::Library::searchPaths(), &libError);
        if (!lib) return fail(libError);
        const std::filesystem::path file = std::filesystem::absolute(pathFromUtf8(path));
        const mx::DocumentPtr doc = mx::createDocument();
        readDocument(doc, file, nullptr);
        doc->setDataLibrary(std::static_pointer_cast<const mx::Document>(lib->document()));
        Reader reader(lib, doc, file.parent_path());

        // Malzemeler; hiç yoksa (yalnız gölgelendirici yazan araçlar) yüzey düğümleri.
        // Görünen ad: varsa uiname, yoksa düğüm adı ("M_Tiled_Brass" → "Tiled Brass").
        auto nameOf = [](const mx::NodePtr& node) {
            if (const std::string& ui = node->getAttribute("uiname"); !ui.empty()) return ui;
            std::string s = node->getName();
            if (s.size() > 2 && s.rfind("M_", 0) == 0) s.erase(0, 2);
            std::replace(s.begin(), s.end(), '_', ' ');
            return s;
        };
        struct Item { std::string name; mx::NodePtr surface, displacement; };
        std::vector<Item> items;
        auto connected = [&](const mx::NodePtr& node, const char* input) -> mx::NodePtr {
            const mx::InputPtr in = node->getActiveInput(input);
            return in ? reader.follow(in).node : nullptr;
        };
        for (const mx::NodePtr& m : doc->getMaterialNodes())
            if (m->getCategory() == "surfacematerial")
                items.push_back({nameOf(m), connected(m, "surfaceshader"), connected(m, "displacementshader")});
        if (items.empty())
            for (const mx::NodePtr& s : doc->getNodesOfType("surfaceshader")) items.push_back({nameOf(s), s, nullptr});

        std::set<std::string> models;
        for (const Item& it : items) {
            if (!it.surface) continue;
            Surface surface(reader, it.surface, reader.nodeDefOf(it.surface));
            if (!surface.read()) {
                models.insert(it.surface->getCategory());
                continue;
            }
            surface.displacement(it.displacement);
            out.push_back({it.name, surface.finish()});
        }
        if (warnings) {
            auto add = [&](const std::set<std::string>& names, const char* what) {
                if (!names.empty()) warnings->push_back(what + joined(names));
            };
            add(models, "Tanınmayan yüzey modeli: ");
            add(reader.missingFiles, "Doku bulunamadı: ");
            add(reader.unsupportedNodes, "Okunamayan düğümlerin yerine varsayılan değer kondu: ");
            add(reader.averaged, "Dokusu ortalamaya indirildi: ");
            add(reader.flattened, "Rastgele karolama yerine düz döşendi: ");
            add(reader.ignored, "Karşılığı olmayan ayarlar: ");
            add(reader.unknownSpaces, "Tanınmayan renk uzayı: ");
        }
        if (out.empty()) return fail(models.empty() ? "dosyada malzeme yok" : "tanınmayan yüzey modeli: " + joined(models));
    } catch (const std::exception& e) {
        return fail(e.what());
    }
    return out;
}

} // namespace photon

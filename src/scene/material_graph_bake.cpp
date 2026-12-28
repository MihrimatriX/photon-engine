// material_graph_bake.cpp — Düğüm grafiğini ara gösterime çevirir ve sonuçları dokuya pişirir.
#include "scene/material_graph.h"

#include "core/color/transfer.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "io/graph_functions.h"
#include "io/imported_model.h"
#include "scene/texture_set.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>

namespace photon {

using mtlx::Fn;
using mtlx::Op;
using mtlx::Value;

namespace {

bool isFloatFile(const std::string& path) {
    std::string e = pathToUtf8(pathFromUtf8(path).extension());
    for (char& c : e) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return e == ".exr" || e == ".hdr";
}

/// "Doku" düğümü renk olarak mı okunur? Otomatikte dosya adı belirler; tanınmayan ad renktir.
bool readsAsColor(const MaterialGraph& g, const GraphNode& n) {
    const int space = static_cast<int>(g.value(n, "space")[0]);
    if (space != 0) return space == 1;
    const TextureRole r = textureRoleFromName(n.file);
    return r == TextureRole::Unknown || r == TextureRole::BaseColor || r == TextureRole::Emission || r == TextureRole::SpecularColor;
}

/// Boyu @p side'ı geçen görüntüyü yarılayarak küçültür (taslak ve küçük resim için).
void shrink(std::optional<Image>& img, std::shared_ptr<std::vector<float>>& alpha, int side) {
    if (side <= 0 || !img || std::max(img->width(), img->height()) <= side) return;
    int level = 0, w = img->width(), h = img->height();
    while (std::max(w, h) > side) {
        const int nw = std::max(w / 2, 1), nh = std::max(h / 2, 1);
        if (alpha) {
            auto next = std::make_shared<std::vector<float>>(static_cast<size_t>(nw) * static_cast<size_t>(nh));
            auto at = [&](int x, int y) { return (*alpha)[static_cast<size_t>(std::min(y, h - 1)) * static_cast<size_t>(w) + static_cast<size_t>(std::min(x, w - 1))]; };
            for (int y = 0; y < nh; ++y)
                for (int x = 0; x < nw; ++x)
                    (*next)[static_cast<size_t>(y) * static_cast<size_t>(nw) + static_cast<size_t>(x)] = 0.25f * (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1));
            alpha = std::move(next);
        }
        w = nw;
        h = nh;
        ++level;
    }
    img->buildMipmaps();
    Image small = img->mipImage(std::min(level, img->mipLevels() - 1));
    if (alpha && (small.width() != w || small.height() != h)) alpha.reset();
    img = std::move(small);
}

std::vector<uint8_t> toBytes(const Image& img, bool srgb) {
    const int w = img.width(), h = img.height();
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 3u);
    size_t i = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Color3f c = img.getPixel(x, y);
            for (const float f : {c.r, c.g, c.b}) {
                const float v = std::clamp(f, 0.0f, 1.0f);
                px[i++] = static_cast<uint8_t>(std::lround((srgb ? srgbEncode(v) : v) * 255.0f));
            }
        }
    return px;
}

bool isColorSlot(TextureSlot s) { return s == TextureSlot::Albedo || s == TextureSlot::Emission || s == TextureSlot::SheenColor; }
bool isHeightSlot(TextureSlot s) { return s == TextureSlot::Bump || s == TextureSlot::Displacement; }

} // namespace

struct GraphBaker::Compiled {
    mtlx::Graph ir;
    std::map<int, std::vector<int>> out;                    ///< düğüm → çıktılarının ara gösterimdeki yeri
    std::vector<std::pair<TextureSlot, int>> slots;         ///< pişecek yuvalar
    GraphMaps direct;                                       ///< dosyası olduğu gibi kullanılacak yuvalar
};

std::shared_ptr<const mtlx::GraphImage> GraphBaker::load(const std::string& file, bool srgb, int maxSide) {
    std::error_code ec;
    const auto path = pathFromUtf8(file);
    const auto mtime = std::filesystem::last_write_time(path, ec).time_since_epoch().count();
    if (ec) return nullptr;
    const std::string key = file + (srgb ? "|srgb|" : "|raw|") + std::to_string(static_cast<long long>(mtime)) + "|" + std::to_string(maxSide);
    m_used.push_back(key);
    if (auto it = m_images.find(key); it != m_images.end()) return it->second;
    auto img = std::make_shared<mtlx::GraphImage>();
    img->file = file;
    img->key = key;
    std::optional<Image> pixels;
    if (isFloatFile(file)) {
        pixels = pathToUtf8(path.extension()) == ".hdr" ? loadImageHDR(file) : loadImageEXR(file);
    } else {
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (loadRGBA8(file, rgba, w, h) && w > 0 && h > 0) {
            const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
            std::vector<uint8_t> rgb(count * 3u);
            bool hasAlpha = false;
            for (size_t i = 0; i < count; ++i) {
                for (size_t k = 0; k < 3; ++k) rgb[i * 3 + k] = rgba[i * 4 + k];
                hasAlpha |= rgba[i * 4 + 3] != 255;
            }
            if (hasAlpha) {
                img->alpha = std::make_shared<std::vector<float>>(count);
                for (size_t i = 0; i < count; ++i) (*img->alpha)[i] = static_cast<float>(rgba[i * 4 + 3]) / 255.0f;
            }
            pixels = Image::createCompact8(w, h, rgb.data(), srgb ? Image::StorageFormat::U8Srgb : Image::StorageFormat::U8Linear);
        }
    }
    std::shared_ptr<const mtlx::GraphImage> r;
    if (pixels && pixels->width() > 0) {
        shrink(pixels, img->alpha, maxSide);
        img->rgb = std::make_shared<const Image>(std::move(*pixels));
        r = std::move(img);
    }
    m_images.emplace(key, r);
    return r;
}

void GraphBaker::compile(const MaterialGraph& g, int maxSide, Compiled& c) {
    mtlx::Graph& ir = c.ir;
    m_problems.clear();
    m_used.clear();
    auto constant = [&](float v) { return ir.constant(Value::splat(v), 1); };
    auto fn = [&](Fn f, int n, std::vector<int> in) { return ir.add(Op::Function, n, std::move(in), static_cast<int>(f)); };
    auto pick = [&](int i, int k) { return ir.add(Op::Extract, 1, {i}, k); };
    const int uv0 = ir.add(Op::TexCoord, 2, {});
    /// Bağ türleri arasında çevirme.
    auto convert = [&](int i, PinType to) {
        const int n = ir.componentsOf(i);
        switch (to) {
            case PinType::Value: return n == 1 ? i : n == 2 ? pick(i, 0) : ir.add(Op::DotProduct, 1, {i, ir.constant(Value{{1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f, 0.0f}}, 3)});
            case PinType::Color: return n == 3 ? i : n == 1 ? ir.add(Op::Convert, 3, {i}) : ir.add(Op::Combine, 3, {i, constant(0.0f)});
            case PinType::Uv: return n == 2 ? i : n == 1 ? ir.add(Op::Convert, 2, {i}) : ir.add(Op::Combine, 2, {pick(i, 0), pick(i, 1)});
        }
        return i;
    };

    std::function<const std::vector<int>&(int)> build;
    auto linked = [&](const GraphLink& l) {
        const GraphNodeDef* d = graphNodeDef(g.find(l.from)->type);
        const std::vector<int>& outs = build(l.from);
        size_t k = 0;
        while (k + 1 < d->outputs.size() && l.out != d->outputs[k].key) ++k;
        return outs[k];
    };
    build = [&](int id) -> const std::vector<int>& {
        if (auto it = c.out.find(id); it != c.out.end()) return it->second;
        const GraphNode& n = *g.find(id);
        const GraphNodeDef& def = *graphNodeDef(n.type);
        auto in = [&](const char* key) {
            const GraphParam& p = *def.param(key);
            if (const GraphLink* l = g.linkTo(id, key)) return convert(linked(*l), p.type());
            if (p.kind == GraphParam::Kind::Uv) return uv0;
            return ir.constant(g.value(n, key), p.kind == GraphParam::Kind::Color ? 3 : 1);
        };
        auto num = [&](const char* key) { return g.value(n, key)[0]; };
        std::vector<int> r;
        const std::string& t = n.type;
        if (t == "image") {
            const int uv = in("uv");
            const bool srgb = readsAsColor(g, n) && !isFloatFile(n.file);
            std::shared_ptr<const mtlx::GraphImage> img;
            if (isUdimPattern(n.file)) {
                auto set = std::make_shared<mtlx::GraphImage>();
                set->file = n.file;
                set->key = n.file;
                for (const UdimFile& f : udimFiles(n.file))
                    if (const auto tile = load(f.path, srgb, maxSide)) {
                        set->udimTiles.push_back({f.column(), f.row(), tile->rgb, tile->alpha});
                        set->key += "|" + tile->key;
                    }
                set->fallback = Value{{0.5f, 0.5f, 0.5f, 1.0f}};
                if (!set->udimTiles.empty()) img = set;
            } else if (!n.file.empty()) {
                img = load(n.file, srgb, maxSide);
            }
            if (!img) m_problems.emplace_back(id, n.file.empty() ? "Dosya seçilmedi" : "Doku okunamadı: " + n.file);
            const int px = img ? ir.add(Op::Image, 4, {uv}, ir.addImage(*img)) : ir.constant(Value{{0.5f, 0.5f, 0.5f, 1.0f}}, 4);
            r = {ir.add(Op::Convert, 3, {px}), pick(px, 0), pick(px, 1), pick(px, 2), pick(px, 3)};
        } else if (t == "color") {
            r = {in("color")};
        } else if (t == "value") {
            r = {in("value")};
        } else if (t == "noise") {
            // Uzatma beneği yatayda büyütür: U ölçeği küçülür, en az bir tam tekrar kalır.
            const float scale = num("scale"), stretch = num("stretch");
            const float su = std::max(1.0f, std::round(scale / std::sqrt(stretch))), sv = std::max(1.0f, std::round(scale * std::sqrt(stretch)));
            r = {pick(fn(Fn::Noise, 4, {in("uv"), constant(su), constant(sv), constant(num("detail")), in("rough"), in("warp"), constant(num("seed")), constant(num("kind"))}), 0)};
        } else if (t == "cells") {
            const int v = fn(Fn::Cells, 4, {in("uv"), constant(num("scale")), in("jitter"), constant(num("seed"))});
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "bricks") {
            const int v = fn(Fn::Bricks, 4, {in("uv"), constant(num("cols")), constant(num("rows")), constant(num("offset")), in("gap"), in("soft"), constant(num("seed"))});
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "checker") {
            r = {pick(fn(Fn::Checker, 4, {in("uv"), constant(num("cols")), constant(num("rows"))}), 0)};
        } else if (t == "stripes") {
            const int v = fn(Fn::Stripes, 4, {in("uv"), constant(num("count")), in("width"), in("soft"), constant(num("dir")), constant(num("seed"))});
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "dots") {
            const int v = fn(Fn::Dots, 4, {in("uv"), constant(num("cols")), constant(num("rows")), in("size"), in("soft"), constant(num("offset")), constant(num("shape")), constant(num("seed"))});
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "scratches") {
            r = {pick(fn(Fn::Scratches, 4, {in("uv"), constant(num("density")), in("length"), in("width"), constant(num("angle")), constant(num("spread")), constant(num("seed"))}), 0)};
        } else if (t == "weave") {
            const int v = fn(Fn::Weave, 4, {in("uv"), constant(num("count")), constant(num("kind")), constant(num("seed"))});
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "gradient") {
            r = {pick(fn(Fn::Gradient, 4, {in("uv"), constant(num("kind"))}), 0)};
        } else if (t == "mix") {
            r = {fn(Fn::Blend, 3, {in("a"), in("b"), in("fac"), constant(num("mode"))})};
        } else if (t == "ramp") {
            // Duraklar listede sırasız durabilir (arayüzde birbirini geçerler).
            const int stops = static_cast<int>(num("count"));
            std::vector<int> order(static_cast<size_t>(stops));
            for (int i = 0; i < stops; ++i) order[static_cast<size_t>(i)] = i;
            auto at = [&](int i) { return num(("p" + std::to_string(i)).c_str()); };
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return at(a) < at(b); });
            std::vector<int> args{in("t"), constant(num("interp")), constant(static_cast<float>(stops))};
            for (int i : order) {
                args.push_back(constant(at(i)));
                args.push_back(ir.constant(g.value(n, "c" + std::to_string(i)), 3));
            }
            r = {fn(Fn::Ramp, 3, std::move(args))};
        } else if (t == "adjust") {
            r = {fn(Fn::Adjust, 3, {in("color"), in("hue"), in("sat"), in("val"), constant(num("contrast"))})};
        } else if (t == "invert") {
            r = {ir.add(Op::Invert, 3, {in("color"), constant(1.0f)})};
        } else if (t == "split") {
            const int v = in("color");
            r = {pick(v, 0), pick(v, 1), pick(v, 2)};
        } else if (t == "combine") {
            r = {ir.add(Op::Combine, 3, {in("r"), in("g"), in("b")})};
        } else if (t == "levels") {
            const int lo = constant(num("inLow")), hi = constant(num("inHigh"));
            const int k = ir.add(Op::Clamp, 1, {ir.add(Op::Remap, 1, {in("in"), lo, hi, constant(0.0f), constant(1.0f)}), constant(0.0f), constant(1.0f)});
            r = {ir.add(Op::Mix, 1, {in("outHigh"), in("outLow"), k})};
        } else if (t == "threshold") {
            const int level = in("level"), half = ir.add(Op::Add, 1, {ir.add(Op::Multiply, 1, {in("soft"), constant(0.5f)}), constant(1e-4f)});
            r = {ir.add(Op::Smoothstep, 1, {in("in"), ir.add(Op::Subtract, 1, {level, half}), ir.add(Op::Add, 1, {level, half})})};
        } else if (t == "math") {
            static constexpr Op kOps[] = {Op::Add, Op::Subtract, Op::Multiply, Op::Divide, Op::Power, Op::Min, Op::Max};
            const int a = in("a"), b = in("b"), op = static_cast<int>(num("op"));
            int v = op < 7 ? ir.add(kOps[op], 1, {op == 4 ? ir.add(Op::Max, 1, {a, constant(0.0f)}) : a, b}) : ir.add(Op::Abs, 1, {ir.add(Op::Subtract, 1, {a, b})});
            if (num("clamp") > 0.5f) v = ir.add(Op::Clamp, 1, {v, constant(0.0f), constant(1.0f)});
            r = {v};
        } else if (t == "transform") {
            const int half = ir.constant(Value::splat(0.5f), 2);
            int p = in("uv");
            if (num("angle") != 0.0f) p = ir.add(Op::Add, 2, {ir.add(Op::Rotate2d, 2, {ir.add(Op::Subtract, 2, {p, half}), constant(num("angle"))}), half});
            p = ir.add(Op::Multiply, 2, {p, ir.constant(Value{{num("scaleU"), num("scaleV"), 0.0f, 0.0f}}, 2)});
            r = {ir.add(Op::Add, 2, {p, ir.constant(Value{{num("offsetU"), num("offsetV"), 0.0f, 0.0f}}, 2)})};
        } else if (t == "warp") {
            const int uv = in("uv"), amount = in("amount"), scale = constant(num("scale")), detail = constant(num("detail"));
            auto axis = [&](float seed) {
                const int v = pick(fn(Fn::Noise, 4, {uv, scale, scale, detail, constant(0.5f), constant(0.0f), constant(num("seed") + seed), constant(0.0f)}), 0);
                return ir.add(Op::Multiply, 1, {ir.add(Op::Subtract, 1, {v, constant(0.5f)}), amount});
            };
            r = {ir.add(Op::Add, 2, {uv, ir.add(Op::Combine, 2, {axis(1009.0f), axis(2003.0f)})})};
        }
        if (r.empty()) r.push_back(constant(0.0f)); // "output"
        return c.out[id] = std::move(r);
    };
    for (const GraphNode& n : g.nodes) build(n.id);

    const int result = g.output();
    for (const GraphSlotPin& s : graphSlotPins()) {
        const GraphLink* l = g.linkTo(result, s.key);
        if (!l) continue;
        // Dokudan yuvaya doğrudan giden bağ: dosya olduğu gibi kullanılır (kayıpsız, yeni dosya yazılmaz).
        const GraphNode& src = *g.find(l->from);
        if (src.type == "image" && !src.file.empty() && !g.linkTo(src.id, "uv")) {
            const bool isColor = readsAsColor(g, src), floats = isFloatFile(src.file);
            const bool ok = std::none_of(m_problems.begin(), m_problems.end(), [&](const auto& p) { return p.first == src.id; });
            MapChannel ch = MapChannel::Auto;
            bool direct = false;
            if (isColorSlot(s.slot)) direct = l->out == "color" && (isColor || floats);
            else if (s.slot == TextureSlot::Normal) direct = l->out == "color" && (!isColor || floats);
            else if (s.slot != TextureSlot::Displacement && (!isColor || (floats && l->out != "a"))) {
                ch = l->out == "r" ? MapChannel::R : l->out == "g" ? MapChannel::G : l->out == "b" ? MapChannel::B : l->out == "a" ? MapChannel::A : MapChannel::Gray;
                direct = true;
            } else if (s.slot != TextureSlot::Displacement && l->out == "a") {
                ch = MapChannel::A;
                direct = !floats;
            }
            if (ok && direct) {
                c.direct.push_back({s.slot, {nullptr, src.file, ch}});
                continue;
            }
        }
        c.slots.emplace_back(s.slot, convert(linked(*l), s.type));
    }
    // Artık kullanılmayan görüntüler bellekte durmasın.
    std::erase_if(m_images, [&](const auto& e) { return std::find(m_used.begin(), m_used.end(), e.first) == m_used.end() && m_images.size() > 24; });
}

namespace {

/// Çıktının okuduğu UDIM karoları (sütun, satır); UDIM yoksa tek (0, 0).
std::vector<std::pair<int, int>> tilesOf(const mtlx::Graph& ir, int out, bool& udim) {
    std::set<std::pair<int, int>> t;
    for (int i : ir.schedule(out))
        if (ir.node(i).op == Op::Image)
            for (const mtlx::UdimTile& k : ir.image(ir.node(i).ip).udimTiles) t.insert({k.uTile, k.vTile});
    udim = !t.empty();
    if (!udim) t.insert({0, 0});
    return {t.begin(), t.end()};
}

mtlx::BakeOptions bakeOptions(const MaterialGraph& g, int size) {
    mtlx::BakeOptions o;
    o.allowTextureSpace = false; // döşeme düğümde yapıldıysa karoya işlenir, yapılmadıysa malzemenindir
    o.fixedResolution = size > 0 ? size : g.resolution;
    o.samples = 2;
    return o;
}

/// Sabit sonuç da doku olur (4 piksel): yuva hep aynı yoldan beslenir.
Image pixelsOf(const mtlx::Graph& ir, int out, const mtlx::BakeOptions& opt) {
    mtlx::BakeResult b = mtlx::bake(ir, out, opt);
    if (b.kind == mtlx::BakeResult::Kind::Texture) return std::move(b.image);
    Image flat(4, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) flat.setPixel(x, y, Color3f(b.value[0], b.value[1], b.value[2]));
    return flat;
}

} // namespace

GraphMaps GraphBaker::images(const MaterialGraph& g, const Options& opt) {
    Compiled c;
    compile(g, opt.size > 0 ? opt.size : 0, c);
    GraphMaps maps = c.direct;
    mtlx::BakeOptions bo = bakeOptions(g, opt.size);
    bo.samples = opt.samples;
    bo.cancel = opt.cancel;
    auto cancelled = [&] { return opt.cancel && opt.cancel->load(); };
    for (const auto& [slot, out] : c.slots) {
        bool udim = false;
        std::vector<std::pair<int, std::shared_ptr<const Image>>> tiles;
        for (const auto& [tu, tv] : tilesOf(c.ir, out, udim)) {
            if (cancelled()) return {};
            bo.origin = Vec2f(static_cast<float>(tu), static_cast<float>(tv));
            const Image px = pixelsOf(c.ir, out, bo);
            if (cancelled()) return {};
            std::shared_ptr<Image> r;
            if (slot == TextureSlot::Bump) r = std::make_shared<Image>(heightToNormal(px));
            else if (slot == TextureSlot::Displacement) r = std::make_shared<Image>(px);
            else r = std::make_shared<Image>(Image::createCompact8(px.width(), px.height(), toBytes(px, isColorSlot(slot)).data(), isColorSlot(slot) ? Image::StorageFormat::U8Srgb : Image::StorageFormat::U8Linear));
            r->buildMipmaps();
            tiles.emplace_back(1001 + tu + 10 * tv, std::move(r));
        }
        maps.push_back({slot, {udim ? std::make_shared<Image>(Image::fromUdim(tiles)) : std::const_pointer_cast<Image>(tiles.front().second), {}, MapChannel::Auto}});
    }
    return maps;
}

GraphMaps GraphBaker::files(const MaterialGraph& g, std::string* error) {
    Compiled c;
    compile(g, 0, c);
    auto fail = [&](const std::string& what) {
        if (error) *error = what;
        return GraphMaps{};
    };
    GraphMaps maps = c.direct;
    mtlx::BakeOptions bo = bakeOptions(g, 0);
    for (const auto& [slot, out] : c.slots) {
        const bool exr = isHeightSlot(slot); // 8 bit yükseklik basamak yapar
        const char* ext = exr ? ".exr" : ".png";
        bo.planOnly = true;
        const mtlx::BakeResult plan = mtlx::bake(c.ir, out, bo);
        bo.planOnly = false;
        bool udim = false;
        const auto tiles = tilesOf(c.ir, out, udim);
        char key[96];
        std::snprintf(key, sizeof(key), "graph1|%016llx|%d|%d", static_cast<unsigned long long>(c.ir.hash(out)), plan.width, isColorSlot(slot) ? 1 : exr ? 2 : 0);
        const std::string path = derivedTexturePath(key, (udim ? "_" + std::string(kUdimToken) + ext : std::string(ext)).c_str());
        if (path.empty()) return fail("Doku önbelleği klasörü açılamadı");
        for (const auto& [tu, tv] : tiles) {
            const std::string file = udim ? udimTilePath(path, 1001 + tu + 10 * tv) : path;
            const std::filesystem::path target = pathFromUtf8(file);
            std::error_code ec;
            if (std::filesystem::file_size(target, ec) > 0 && !ec) continue;
            bo.origin = Vec2f(static_cast<float>(tu), static_cast<float>(tv));
            const Image px = pixelsOf(c.ir, out, bo);
            const std::string tmp = file + ".tmp" + ext;
            bool ok = false;
            if (exr) {
                ok = saveImageEXR(px, tmp, ExrCompression::Piz);
            } else {
                const std::vector<uint8_t> rgb = toBytes(px, isColorSlot(slot));
                std::vector<uint8_t> rgba(rgb.size() / 3 * 4, 255);
                for (size_t i = 0; i < rgb.size() / 3; ++i)
                    for (size_t k = 0; k < 3; ++k) rgba[i * 4 + k] = rgb[i * 3 + k];
                ok = saveRGBA8PNG(rgba.data(), px.width(), px.height(), tmp, false);
            }
            if (ok) std::filesystem::rename(pathFromUtf8(tmp), target, ec);
            if (!ok || ec) {
                std::filesystem::remove(pathFromUtf8(tmp), ec);
                return fail("Doku yazılamadı: " + file);
            }
        }
        maps.push_back({slot, {nullptr, path, MapChannel::Auto}});
    }
    return maps;
}

std::vector<std::pair<int, std::vector<uint8_t>>> GraphBaker::thumbnails(const MaterialGraph& g, int size) {
    Compiled c;
    compile(g, size * 2, c);
    std::vector<int> ids, outs;
    for (const GraphNode& n : g.nodes) {
        if (n.type == "output") continue;
        int out = c.out[n.id].front();
        // UV düğümü renk olarak bir şey anlatmaz: dönüşüm bir dama üstünde gösterilir.
        if (graphNodeDef(n.type)->outputs.front().type == PinType::Uv)
            out = c.ir.add(Op::Function, 4, {out, c.ir.constant(Value::splat(4.0f), 1), c.ir.constant(Value::splat(4.0f), 1)}, static_cast<int>(Fn::Checker));
        ids.push_back(n.id);
        outs.push_back(out);
    }
    std::vector<std::pair<int, std::vector<uint8_t>>> r;
    if (outs.empty()) return r;
    const std::vector<Value> px = mtlx::evalGrid(c.ir, outs, size * 2, size * 2); // 2 × 2 örnek
    const size_t count = outs.size(), side = static_cast<size_t>(size), row = side * 2;
    for (size_t k = 0; k < count; ++k) {
        std::vector<uint8_t> rgba(side * side * 4, 255);
        for (size_t y = 0; y < side; ++y)
            for (size_t x = 0; x < side; ++x)
                for (int ch = 0; ch < 3; ++ch) {
                    float sum = 0.0f;
                    for (size_t j = 0; j < 2; ++j)
                        for (size_t i = 0; i < 2; ++i) {
                            const float v = px[((y * 2 + j) * row + x * 2 + i) * count + k][ch];
                            sum += std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f;
                        }
                    // Değerler oldukları parlaklıkta görünsün: 0,5 orta gri; renkler doğrusal ışıktır.
                    const bool scalar = c.ir.componentsOf(outs[k]) != 3;
                    rgba[(y * side + x) * 4 + static_cast<size_t>(ch)] = static_cast<uint8_t>(std::lround((scalar ? sum * 0.25f : srgbEncode(sum * 0.25f)) * 255.0f));
                }
        r.emplace_back(ids[k], std::move(rgba));
    }
    return r;
}

} // namespace photon

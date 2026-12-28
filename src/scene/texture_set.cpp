// texture_set.cpp — Doku adlarını sözcüklere ayırıp görev tablosunda arama.
#include "scene/texture_set.h"

#include "core/image/udim.h"
#include "core/platform/path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <unordered_map>

namespace photon {

namespace fs = std::filesystem;

namespace {

/// Ad parçaları: ayırıcılar ve büyük harf geçişleri ("BaseColor" → base, color; "NormalGL" → normal, gl).
std::vector<std::string> words(const std::string& stem) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        if (!cur.empty()) out.push_back(cur);
        cur.clear();
    };
    for (size_t i = 0; i < stem.size(); ++i) {
        const auto c = static_cast<unsigned char>(stem[i]);
        if (c < 0x80 && !std::isalnum(c)) {
            flush();
            continue;
        }
        const bool upper = c < 0x80 && std::isupper(c);
        const auto prev = i > 0 ? static_cast<unsigned char>(stem[i - 1]) : 0;
        const auto next = i + 1 < stem.size() ? static_cast<unsigned char>(stem[i + 1]) : 0;
        const bool afterLower = prev < 0x80 && std::islower(prev);
        const bool lastOfAcronym = prev < 0x80 && std::isupper(prev) && next < 0x80 && std::islower(next);
        if (upper && (afterLower || lastOfAcronym)) flush();
        cur += static_cast<char>(c < 0x80 ? std::tolower(c) : c);
    }
    flush();
    // Büyük harfle bölünen yön adları yeniden birleşir: "DirectX" → direct + x, "OpenGL" → open + gl.
    for (size_t i = 0; i + 1 < out.size(); ++i)
        if ((out[i] == "direct" && out[i + 1] == "x") || (out[i] == "open" && out[i + 1] == "gl")) {
            out[i] += out[i + 1];
            out.erase(out.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        }
    return out;
}

const std::unordered_map<std::string, TextureRole>& roleTable() {
    using R = TextureRole;
    static const std::unordered_map<std::string, R> t = {
        {"basecolor", R::BaseColor}, {"basecolour", R::BaseColor}, {"albedo", R::BaseColor}, {"alb", R::BaseColor}, {"diffuse", R::BaseColor},
        {"diff", R::BaseColor}, {"dif", R::BaseColor}, {"color", R::BaseColor}, {"colour", R::BaseColor}, {"col", R::BaseColor}, {"basemap", R::BaseColor},
        {"diffusecolor", R::BaseColor}, {"albedotransparency", R::BaseColor}, {"bc", R::BaseColor}, {"d", R::BaseColor},
        {"normal", R::Normal}, {"normals", R::Normal}, {"nor", R::Normal}, {"nrm", R::Normal}, {"norm", R::Normal}, {"nmap", R::Normal}, {"n", R::Normal},
        {"roughness", R::Roughness}, {"rough", R::Roughness}, {"rgh", R::Roughness}, {"r", R::Roughness},
        {"glossiness", R::Glossiness}, {"gloss", R::Glossiness}, {"glos", R::Glossiness}, {"smoothness", R::Glossiness}, {"smooth", R::Glossiness},
        {"metalness", R::Metalness}, {"metallic", R::Metalness}, {"metal", R::Metalness}, {"met", R::Metalness}, {"mtl", R::Metalness}, {"m", R::Metalness},
        {"specular", R::SpecularColor}, {"spec", R::SpecularColor}, {"specularcolor", R::SpecularColor}, {"reflection", R::SpecularColor}, {"refl", R::SpecularColor}, {"s", R::SpecularColor},
        {"ao", R::AO}, {"ambientocclusion", R::AO}, {"occlusion", R::AO}, {"occ", R::AO}, {"mixedao", R::AO},
        {"bump", R::Bump}, {"bmp", R::Bump},
        {"height", R::Displacement}, {"displacement", R::Displacement}, {"displace", R::Displacement}, {"disp", R::Displacement}, {"hgt", R::Displacement}, {"heightmap", R::Displacement}, {"h", R::Displacement},
        {"opacity", R::Opacity}, {"alpha", R::Opacity}, {"mask", R::Opacity}, {"transparency", R::Opacity}, {"cutout", R::Opacity}, {"o", R::Opacity},
        {"emissive", R::Emission}, {"emission", R::Emission}, {"emit", R::Emission}, {"emis", R::Emission}, {"glow", R::Emission}, {"selfillumination", R::Emission}, {"emissivecolor", R::Emission}, {"e", R::Emission},
        {"clearcoat", R::Coat}, {"coat", R::Coat}, {"coatweight", R::Coat}, {"clearcoatroughness", R::CoatRoughness}, {"coatroughness", R::CoatRoughness},
        {"transmission", R::Transmission}, {"transmissive", R::Transmission}, {"refraction", R::Transmission},
        {"subsurface", R::Subsurface}, {"sss", R::Subsurface}, {"scattering", R::Subsurface},
        {"sheen", R::SheenColor}, {"sheencolor", R::SheenColor}, {"fuzz", R::SheenColor},
        {"anisotropy", R::Anisotropy}, {"aniso", R::Anisotropy}, {"anisotropylevel", R::Anisotropy},
        {"orm", R::ORM}, {"arm", R::ORM}, {"aorm", R::ORM}, {"occlusionroughnessmetallic", R::ORM}, {"metallicroughness", R::ORM}, {"metalrough", R::ORM}, {"aorm", R::ORM}, {"roughnessmetallic", R::ORM},
        {"rma", R::RMA}, {"mra", R::MRA}, {"mrao", R::MRA}, {"metallicroughnessao", R::MRA},
        {"metallicsmoothness", R::MetallicSmoothness}, {"metalsmoothness", R::MetallicSmoothness}, {"metallicgloss", R::MetallicSmoothness},
        {"maskmap", R::MaskMap}, {"mads", R::MaskMap},
        {"specularsmoothness", R::SpecularSmoothness}, {"specularglossiness", R::SpecularSmoothness}, {"specgloss", R::SpecularSmoothness}, {"specglos", R::SpecularSmoothness}};
    return t;
}

bool allDigits(const std::string& w) { return !w.empty() && std::all_of(w.begin(), w.end(), [](unsigned char c) { return std::isdigit(c); }); }

/// Görevden sonra gelebilen, anlam taşımayan sözcükler: çözünürlük, biçim, normal yönü, sürüm.
bool isNoise(const std::string& w) {
    static const char* const kWords[] = {"gl", "ogl", "opengl", "dx", "directx", "d3d", "jpg", "jpeg", "png", "tga", "tif", "tiff", "exr", "8b", "16b", "8bit", "16bit",
                                         "srgb", "raw", "linear", "acescg", "utility", "map", "tex", "texture", "lod0", "seamless", "tile", "tiled", "s", "l", "xl", "udim"};
    if (std::any_of(std::begin(kWords), std::end(kWords), [&](const char* k) { return w == k; })) return true;
    if (w.size() >= 2 && w.back() == 'k' && allDigits(w.substr(0, w.size() - 1))) return true; // 2k, 16k
    if (w.size() >= 2 && w[0] == 'v' && allDigits(w.substr(1))) return true;                   // v2
    if (allDigits(w)) return w.size() >= 3 && std::stol(w.substr(0, 6)) >= 128;                // 1024, 4096
    const size_t x = w.find('x');
    return x != std::string::npos && allDigits(w.substr(0, x)) && allDigits(w.substr(x + 1)); // 2048x2048
}

/// Adda yazan çözünürlük (piksel); yoksa 0.
int resolutionOf(const std::string& path) {
    int best = 0;
    for (const std::string& w : words(pathToUtf8(pathFromUtf8(path).stem()))) {
        if (w.size() >= 2 && w.size() <= 4 && w.back() == 'k' && allDigits(w.substr(0, w.size() - 1))) best = std::max(best, std::stoi(w) * 1024);
        else if (allDigits(w) && w.size() >= 3 && w.size() <= 5 && std::stoi(w) >= 128) best = std::max(best, std::stoi(w));
    }
    return best;
}

std::string lowerExt(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

} // namespace

const char* textureRoleName(TextureRole r) {
    static const char* const kNames[static_cast<int>(TextureRole::Count)] = {
        "Kullanma", "Taban rengi", "Normal", "Pürüzlülük", "Parlaklık (gloss)", "Metalik", "Yansıma rengi (specular)", "AO (ortam gölgesi)",
        "Kabartma", "Yükseklik", "Opaklık", "Işıma", "Vernik", "Vernik pürüzlülüğü", "Geçirgenlik", "Yüzey altı", "Kumaş rengi", "Anizotropi",
        "ORM / ARM paketi", "RMA paketi", "MRA paketi", "Metalik + parlaklık (Unity)", "MaskMap (Unity HDRP)", "Yansıma + parlaklık"};
    return kNames[static_cast<int>(r)];
}

TextureSetFile* TextureSet::find(TextureRole r) {
    for (auto& f : files)
        if (f.role == r) return &f;
    return nullptr;
}

bool TextureSet::specGloss() const {
    const bool metal = find(TextureRole::Metalness) || find(TextureRole::ORM) || find(TextureRole::RMA) || find(TextureRole::MRA) ||
                       find(TextureRole::MetallicSmoothness) || find(TextureRole::MaskMap);
    // Megascans "Specular"ı metal/pürüzlülük setinde de verir (yalıtkan F0): pürüzlülük varsa S/G sayılmaz.
    return !metal && (find(TextureRole::SpecularSmoothness) || (find(TextureRole::SpecularColor) && !find(TextureRole::Roughness)));
}

TextureRole textureRoleFromName(const std::string& path, std::string* stem, bool* directX, bool* openGL) {
    const std::string raw = pathToUtf8(pathFromUtf8(path).stem());
    const std::vector<std::string> w = words(raw);
    const auto& table = roleTable();
    for (const std::string& t : w) {
        if (directX && (t == "dx" || t == "directx" || t == "d3d")) *directX = true;
        if (openGL && (t == "gl" || t == "ogl" || t == "opengl")) *openGL = true;
    }
    auto prefix = [&](size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i)
            if (!(i == 0 && w[i] == "t" && n > 1)) s += (s.empty() ? "" : " ") + w[i]; // Unreal'ın "T_" öneki
        return s;
    };
    for (size_t e = w.size(); e-- > 0;) {
        for (size_t len = std::min<size_t>(3, e + 1); len >= 1; --len) {
            const size_t first = e + 1 - len;
            if (first == 0 && w.size() > len) continue; // görev adın başında olamaz ("metal_plate" bir metaliklik haritası değil)
            std::string phrase;
            for (size_t k = first; k <= e; ++k) phrase += w[k];
            const auto it = table.find(phrase);
            if (it == table.end()) continue;
            if (phrase.size() == 1 && isNoise(phrase) && e > 1 && w[e - 1].size() > 2 && table.count(w[e - 1])) continue; // "Brick_height_S": S boyuttur
            size_t n = first;
            while (n > 1 && isNoise(w[n - 1])) --n; // "Metal032_2K-JPG_Color"
            if (stem) *stem = prefix(n);
            return it->second;
        }
        if (!isNoise(w[e])) break;
    }
    size_t n = w.size();
    while (n > 1 && isNoise(w[n - 1])) --n;
    if (stem) *stem = prefix(n);
    return TextureRole::Unknown;
}

std::vector<TextureSet> recognizeTextureSets(const std::vector<std::string>& paths) {
    std::map<std::string, TextureSet> sets;
    std::map<std::string, std::string> normalKind; // set → "gl", "dx", ""
    for (const std::string& path : collapseUdim(paths)) {
        std::string stem;
        bool dx = false, gl = false;
        const TextureRole role = textureRoleFromName(path, &stem, &dx, &gl);
        TextureSet& set = sets[stem];
        set.name = stem;
        if (role != TextureRole::Unknown)
            if (TextureSetFile* same = set.find(role)) {
                bool replace = resolutionOf(path) > resolutionOf(same->path);
                if (role == TextureRole::Normal) {
                    const std::string have = normalKind[stem];
                    if (have == "dx" && gl) replace = true;
                    if (have == "gl" && dx) replace = false;
                }
                if (replace) {
                    same->path = path;
                    if (role == TextureRole::Normal) normalKind[stem] = dx ? "dx" : (gl ? "gl" : "");
                }
                continue;
            }
        if (role == TextureRole::Normal) normalKind[stem] = dx ? "dx" : (gl ? "gl" : "");
        set.files.push_back({path, role});
    }
    // Adında görev yazmayan dosya ("wood.jpg"): adını taşıdığı setin taban rengi, yoksa tek başına bir taban rengi.
    std::vector<TextureSet> out;
    for (auto& [key, set] : sets) {
        for (auto& f : set.files)
            if (f.role == TextureRole::Unknown && !set.find(TextureRole::BaseColor)) f.role = TextureRole::BaseColor;
        set.normalDirectX = normalKind[key] == "dx";
        set.normalFromName = !normalKind[key].empty();
        std::stable_sort(set.files.begin(), set.files.end(), [](const TextureSetFile& a, const TextureSetFile& b) {
            return (a.role == TextureRole::Unknown ? 1000 : static_cast<int>(a.role)) < (b.role == TextureRole::Unknown ? 1000 : static_cast<int>(b.role));
        });
        out.push_back(std::move(set));
    }
    return out;
}

std::vector<std::string> imagesInFolder(const std::string& folder) {
    static const char* const kExt[] = {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".webp", ".exr", ".hdr"};
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(folder), ec)) {
        const std::string ext = lowerExt(e.path());
        if (e.is_regular_file(ec) && std::any_of(std::begin(kExt), std::end(kExt), [&](const char* k) { return ext == k; }))
            out.push_back(pathToUtf8(e.path()));
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool detectDirectXNormal(const Image& normal, float* confidence) {
    if (const Image::UdimGrid* g = normal.udim()) // karoların hepsi aynı programdan çıkar: ilki yeter
        for (const auto& t : g->tiles)
            if (t) return detectDirectXNormal(*t, confidence);
    const int w = normal.width(), h = normal.height();
    if (confidence) *confidence = 0.0f;
    if (w < 32 || h < 32) return false;
    if (w > 1024 || h > 1024) { // büyük haritanın ortası karar için yeter
        const int cw = std::min(w, 1024), ch = std::min(h, 1024), ox = (w - cw) / 2, oy = (h - ch) / 2;
        Image crop(cw, ch);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x) crop.setPixel(x, y, normal.getPixel(ox + x, oy + y));
        return detectDirectXNormal(crop, confidence);
    }
    // p = −x/z ve q = −y/z yüksekliğin x ve yukarı yöndeki eğimi (OpenGL). Küçük bir karenin çevresinde eğimin toplamı
    // sıfırdır: alt–üst kenarlardaki p farkı sağ–sol kenarlardaki q farkına eşittir. Kenar boyunca toplamak, tek
    // noktadaki türevin aksine karenin içindeki ayrıntının inceliğinden etkilenmez.
    std::vector<std::pair<float, float>> table(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const Color3f c = normal.getPixel(x, y);
            const float z = std::max(c.b * 2.0f - 1.0f, 0.1f);
            table[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = {-(c.r * 2.0f - 1.0f) / z, -(c.g * 2.0f - 1.0f) / z};
        }
    auto slope = [&](int x, int y) -> const std::pair<float, float>& {
        return table[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
    };
    const int step = std::max(1, std::min(w, h) / 256);
    double sum = 0.0;
    for (const int r : {1, 3, 12}) { // taranmış haritalarda uyum küçük ama her ölçekte aynı işaretli çıkar
        double cross = 0.0, a2 = 0.0, b2 = 0.0;
        for (int y = r; y < h - r; y += step)
            for (int x = r; x < w - r; x += step) {
                double dpUp = 0.0, dqRight = 0.0;
                for (int i = -r; i <= r; ++i) {
                    const double k = std::abs(i) == r ? 0.5 : 1.0; // köşeler iki kenarda ortak
                    dpUp += k * (slope(x + i, y - r).first - slope(x + i, y + r).first); // görüntüde yukarı = −y
                    dqRight += k * (slope(x + r, y + i).second - slope(x - r, y + i).second);
                }
                cross += dpUp * dqRight;
                a2 += dpUp * dpUp;
                b2 += dqRight * dqRight;
            }
        const double norm = std::sqrt(a2 * b2);
        if (norm > 1e-9) sum += cross / norm;
    }
    if (confidence) *confidence = static_cast<float>(std::min(std::abs(sum), 1.0));
    return sum < -0.03;
}

MaterialPreset presetFromTextureSet(const TextureSet& set) {
    using R = TextureRole;
    MaterialPreset p;
    p.name = set.name;
    if (!p.name.empty()) p.name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(p.name[0])));
    p.category = "Benim";
    p.baseColor = Color3f(0.8f);
    p.roughness = 0.5f;
    PbrMaps& m = p.pbr;
    auto path = [&](R r) { const TextureSetFile* f = set.find(r); return f ? f->path : std::string(); };
    auto rough = [&](const std::string& file, MapChannel ch, bool gloss) {
        p.roughnessMap = file;
        m.roughnessChannel = ch;
        m.roughnessMin = gloss ? 1.0f : 0.0f;
        m.roughnessMax = gloss ? 0.0f : 1.0f;
    };
    auto metal = [&](const std::string& file, MapChannel ch) {
        p.metalnessMap = file;
        m.metalnessChannel = ch;
        p.metallic = 1.0f;
    };
    p.albedoMap = path(R::BaseColor);
    p.normalMap = path(R::Normal);
    m.normalDirectX = set.normalDirectX;

    // Paketli dokular önce; aynı değerin ayrı dosyası varsa o kazanır.
    if (const std::string f = path(R::ORM); !f.empty()) {
        rough(f, MapChannel::Auto, false);
        metal(f, MapChannel::Auto);
        m.ao = {f, MapChannel::Auto, false};
    }
    if (const std::string f = path(R::RMA); !f.empty()) {
        rough(f, MapChannel::R, false);
        metal(f, MapChannel::G);
        m.ao = {f, MapChannel::B, false};
    }
    if (const std::string f = path(R::MRA); !f.empty()) {
        rough(f, MapChannel::G, false);
        metal(f, MapChannel::R);
        m.ao = {f, MapChannel::B, false};
    }
    if (const std::string f = path(R::MetallicSmoothness); !f.empty()) {
        rough(f, MapChannel::A, true);
        metal(f, MapChannel::R);
    }
    if (const std::string f = path(R::MaskMap); !f.empty()) {
        rough(f, MapChannel::A, true);
        metal(f, MapChannel::R);
        m.ao = {f, MapChannel::G, false};
    }
    // Ayrı gri dosyalar hangi kanala yazılmış olursa olsun aynı değeri verir; Auto dosyayı kopyasız paylaşır.
    if (const std::string f = path(R::Metalness); !f.empty()) metal(f, MapChannel::Auto);
    if (const std::string f = path(R::Glossiness); !f.empty()) rough(f, MapChannel::Auto, true);
    if (const std::string f = path(R::Roughness); !f.empty()) rough(f, MapChannel::Auto, false);
    if (const std::string f = path(R::AO); !f.empty()) m.ao = {f, MapChannel::Auto, false};
    if (set.specGloss()) {
        m.specGloss = true;
        m.specularFactor = Color3f(1.0f);
        const std::string packed = path(R::SpecularSmoothness);
        m.specularColorMap = packed.empty() ? path(R::SpecularColor) : packed;
        if (!packed.empty() && p.roughnessMap.empty()) rough(packed, MapChannel::A, true);
        p.metallic = 0.0f;
        p.metalnessMap.clear();
    }

    // Yükseklik: normal haritası yoksa kabartma olur. Varsa ayrıntı zaten normaldedir; yer değiştirme yuvasına
    // kapalı (genlik 0) konur, kullanıcı isterse açar.
    const std::string height = path(R::Displacement);
    m.bump.path = path(R::Bump);
    if (!height.empty()) {
        if (p.normalMap.empty() && m.bump.path.empty()) m.bump.path = height;
        else p.displacementMap = height;
    }
    p.opacityMap = path(R::Opacity);
    p.emissionMap = path(R::Emission);
    if (const std::string f = path(R::Coat); !f.empty()) {
        m.coat.path = f;
        p.clearCoat = 1.0f;
    }
    if (const std::string f = path(R::CoatRoughness); !f.empty()) {
        m.coatRoughness.path = f;
        p.clearCoatRoughness = 1.0f;
        if (p.clearCoat <= 0.0f) p.clearCoat = 1.0f;
    }
    if (const std::string f = path(R::Transmission); !f.empty()) {
        m.transmission.path = f;
        p.specularTransmission = 1.0f;
    }
    if (const std::string f = path(R::Subsurface); !f.empty()) {
        m.subsurface.path = f;
        p.subsurface = 1.0f;
        p.subsurfaceScale = 0.005f;
    }
    if (const std::string f = path(R::SheenColor); !f.empty()) {
        m.sheenColorMap = f;
        p.sheen = 1.0f;
    }
    if (const std::string f = path(R::Anisotropy); !f.empty()) {
        m.anisotropy.path = f;
        p.anisotropy = 1.0f;
    }
    return p;
}

} // namespace photon

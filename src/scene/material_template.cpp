// material_template.cpp — Malzeme şablonlarının eşleştirmesi, uygulanması ve dosyaları.
// Bkz. material_template.h.
#include "scene/material_template.h"

#include "core/platform/path.h"
#include "materials/lambertian.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace photon {

using json = nlohmann::json;

namespace {

/// UTF-8 karakterin katlanmış ASCII karşılığı (yoksa boş). @p len okunan bayt sayısını alır.
/// Kapsam: Türkçe harfler ve Batı Avrupa dillerinin yaygın aksanlı harfleri (Latin-1).
const char* foldUtf8(const unsigned char* s, size_t avail, size_t& len) {
    len = 1;
    if (avail < 2) return nullptr;
    const unsigned c0 = s[0], c1 = s[1];
    if (c0 == 0xC4) {
        len = 2;
        switch (c1) {
            case 0xB0: case 0xB1: return "i";        // İ ı
            case 0x9E: case 0x9F: return "g";        // Ğ ğ
            case 0x86: case 0x87: return "c";        // Ć ć
            default: len = 1; return nullptr;
        }
    }
    if (c0 == 0xC5) {
        len = 2;
        switch (c1) {
            case 0x9E: case 0x9F: case 0xA0: case 0xA1: return "s"; // Ş ş Š š
            case 0xBD: case 0xBE: return "z";                       // Ž ž
            case 0x92: case 0x93: return "oe";                      // Œ œ
            default: len = 1; return nullptr;
        }
    }
    if (c0 == 0xC3) {
        len = 2;
        if (c1 >= 0x80 && c1 <= 0x85) return "a";   // À-Å
        if (c1 >= 0xA0 && c1 <= 0xA5) return "a";   // à-å
        if (c1 == 0x86 || c1 == 0xA6) return "ae";
        if (c1 == 0x87 || c1 == 0xA7) return "c";   // Ç ç
        if ((c1 >= 0x88 && c1 <= 0x8B) || (c1 >= 0xA8 && c1 <= 0xAB)) return "e";
        if ((c1 >= 0x8C && c1 <= 0x8F) || (c1 >= 0xAC && c1 <= 0xAF)) return "i";
        if (c1 == 0x91 || c1 == 0xB1) return "n";
        if ((c1 >= 0x92 && c1 <= 0x96) || (c1 >= 0xB2 && c1 <= 0xB6) || c1 == 0x98 || c1 == 0xB8) return "o";
        if ((c1 >= 0x99 && c1 <= 0x9C) || (c1 >= 0xB9 && c1 <= 0xBC)) return "u";
        if (c1 == 0x9D || c1 == 0xBD || c1 == 0xBF) return "y";
        if (c1 == 0x9F) return "ss";
        len = 1;
        return nullptr;
    }
    return nullptr;
}

/// Katlanmış ad; her çıkış karakteri için "harf mi / rakam mı / büyük harfle mi başladı" bilgisi.
struct Folded {
    std::string text;
    std::vector<uint8_t> kind; ///< 0 ayraç, 1 harf, 2 rakam
    std::vector<bool> upper;   ///< kaynakta büyük harf (camelCase sınırı için)
};

Folded foldDetailed(std::string_view s) {
    Folded f;
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = p[i];
        if (c < 0x80) {
            if (c >= 'A' && c <= 'Z') {
                f.text.push_back(static_cast<char>(c - 'A' + 'a'));
                f.kind.push_back(1);
                f.upper.push_back(true);
            } else if ((c >= 'a' && c <= 'z')) {
                f.text.push_back(static_cast<char>(c));
                f.kind.push_back(1);
                f.upper.push_back(false);
            } else if (c >= '0' && c <= '9') {
                f.text.push_back(static_cast<char>(c));
                f.kind.push_back(2);
                f.upper.push_back(false);
            } else {
                f.text.push_back(' ');
                f.kind.push_back(0);
                f.upper.push_back(false);
            }
            ++i;
            continue;
        }
        size_t len = 1;
        if (const char* rep = foldUtf8(p + i, s.size() - i, len)) {
            // Büyük harf: Türkçe/Latin-1 büyük harfleri tek kodlu bölgede (ilk yarı) durur.
            const bool up = (p[i] == 0xC3 && p[i + 1] < 0xA0) ||
                            (p[i] == 0xC4 && (p[i + 1] == 0xB0 || p[i + 1] == 0x9E || p[i + 1] == 0x86)) ||
                            (p[i] == 0xC5 && (p[i + 1] == 0x9E || p[i + 1] == 0xA0 || p[i + 1] == 0xBD || p[i + 1] == 0x92));
            for (const char* r = rep; *r; ++r) {
                f.text.push_back(*r);
                f.kind.push_back(1);
                f.upper.push_back(up && r == rep);
            }
            i += len;
            continue;
        }
        // Tanınmayan çok baytlı karakter (Kiril, Çince, ...): olduğu gibi, harf sayılır.
        size_t n = 1;
        if ((c & 0xE0) == 0xC0) n = 2;
        else if ((c & 0xF0) == 0xE0) n = 3;
        else if ((c & 0xF8) == 0xF0) n = 4;
        n = std::min(n, s.size() - i);
        for (size_t k = 0; k < n; ++k) {
            f.text.push_back(static_cast<char>(p[i + k]));
            f.kind.push_back(1);
            f.upper.push_back(false);
        }
        i += n;
    }
    return f;
}

/// Desenin seçenekleri: virgül ya da | ile ayrılmış, boşlukları kırpılmış, boş olanlar atılmış.
std::vector<std::string> alternatives(const std::string& pattern) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        const size_t a = cur.find_first_not_of(" \t");
        const size_t b = cur.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(cur.substr(a, b - a + 1));
        cur.clear();
    };
    for (char c : pattern) {
        if (c == ',' || c == '|' || c == ';') flush();
        else cur.push_back(c);
    }
    flush();
    return out;
}

/// Ad kelimesi desen kelimesi mi? Tam eşitlik ya da desenin ardından yaygın bir ek (çoğul / iyelik):
/// "screws", "boxes", "vidalar", "camlari", "vidası" (katlanmış: "vidasi").
bool tokenMatches(const std::string& name, const std::string& pat) {
    if (name == pat) return true;
    if (name.size() <= pat.size() || name.compare(0, pat.size(), pat) != 0) return false;
    static const char* kSuffixes[] = {"s", "es", "lar", "ler", "i", "u", "si", "su", "lari", "leri", "nin", "nun"};
    const std::string_view rest(name.data() + pat.size(), name.size() - pat.size());
    for (const char* s : kSuffixes)
        if (rest == s) return true;
    return false;
}

/// Karşılaştırmaya hazır ad ya da desen seçeneği: katlanmış metin ve kelimeleri (bir kez hesaplanır).
struct Prepared {
    std::string folded;
    std::vector<std::string> tokens;
};

Prepared prepare(std::string_view s) { return {foldName(s), nameTokens(s)}; }

struct Lab {
    float L = 0.0f, a = 0.0f, b = 0.0f;
};

/// Doğrusal sRGB → CIELAB (D65). ΔE = Lab uzayında Öklid uzaklığı (CIE 1976).
Lab toLab(const Color3f& c) {
    const float r = std::max(c.r, 0.0f), g = std::max(c.g, 0.0f), b = std::max(c.b, 0.0f);
    const float X = (0.4124564f * r + 0.3575761f * g + 0.1804375f * b) / 0.95047f;
    const float Y = 0.2126729f * r + 0.7151522f * g + 0.0721750f * b;
    const float Z = (0.0193339f * r + 0.1191920f * g + 0.9503041f * b) / 1.08883f;
    const auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    const float fx = f(X), fy = f(Y), fz = f(Z);
    return {116.0f * fy - 16.0f, 500.0f * (fx - fy), 200.0f * (fy - fz)};
}

float labDistance(const Lab& p, const Lab& q) {
    return std::sqrt((p.L - q.L) * (p.L - q.L) + (p.a - q.a) * (p.a - q.a) + (p.b - q.b) * (p.b - q.b));
}

struct CompiledRule {
    MaterialRule::Field field = MaterialRule::Field::Any;
    MaterialRule::Match match = MaterialRule::Match::Word;
    bool all = false; ///< "*"
    std::vector<Prepared> alts;
    std::optional<std::regex> regex;
    std::vector<Lab> colors; ///< Field::Color: desendeki renkler
    float tolerance = 10.0f;
};

CompiledRule compileRule(const MaterialRule& r) {
    CompiledRule c;
    c.field = r.field;
    c.match = r.match;
    c.tolerance = std::max(0.0f, r.tolerance);
    if (r.match == MaterialRule::Match::Regex && r.field != MaterialRule::Field::Color) {
        // Güvenlik: aşırı uzun desenleri reddet, sözdizimi hatasını yakala (çökme yok).
        if (!r.pattern.empty() && r.pattern.size() <= 256) {
            try {
                c.regex.emplace(r.pattern, std::regex::ECMAScript | std::regex::icase);
            } catch (const std::regex_error&) {
                c.regex.reset();
            }
        }
        return c;
    }
    for (const std::string& a : alternatives(r.pattern)) {
        if (r.field == MaterialRule::Field::Color) {
            Color3f col;
            if (parseHexColor(a, col)) c.colors.push_back(toLab(col));
            continue;
        }
        if (a == "*") c.all = true;
        Prepared p = prepare(a);
        if (!p.folded.empty()) c.alts.push_back(std::move(p));
    }
    return c;
}

bool nameMatches(const Prepared& name, const std::string& raw, const CompiledRule& r) {
    if (r.match == MaterialRule::Match::Regex) {
        if (!r.regex || raw.empty()) return false;
        try {
            return std::regex_search(raw, *r.regex) || std::regex_search(name.folded, *r.regex);
        } catch (const std::regex_error&) {
            return false;
        }
    }
    if (name.folded.empty()) return false;
    for (const Prepared& alt : r.alts) {
        switch (r.match) {
            case MaterialRule::Match::Word: {
                const std::vector<std::string>& pt = alt.tokens;
                const std::vector<std::string>& tokens = name.tokens;
                if (pt.empty() || pt.size() > tokens.size()) break;
                for (size_t s = 0; s + pt.size() <= tokens.size(); ++s) {
                    bool ok = true;
                    for (size_t k = 0; k < pt.size() && ok; ++k) {
                        // Ek yalnız son kelimede: "o ring" "o rings"i bulur, "os ring"i değil.
                        ok = k + 1 == pt.size() ? tokenMatches(tokens[s + k], pt[k]) : tokens[s + k] == pt[k];
                    }
                    if (ok) return true;
                }
                break;
            }
            case MaterialRule::Match::Contains:
                if (name.folded.find(alt.folded) != std::string::npos) return true;
                break;
            case MaterialRule::Match::Exact:
                if (name.folded == alt.folded) return true;
                break;
            case MaterialRule::Match::StartsWith:
                if (name.folded.compare(0, alt.folded.size(), alt.folded) == 0) return true;
                break;
            case MaterialRule::Match::Regex:
                break;
        }
    }
    return false;
}

struct PreparedNames {
    Prepared part;
    std::string rawPart;
    std::vector<const Prepared*> groups;
    std::vector<const std::string*> rawGroups;
    Prepared material;
    std::string rawMaterial;
    bool hasColor = false;
    Lab color;
};

bool compiledMatches(const CompiledRule& r, const PreparedNames& n) {
    if (r.field == MaterialRule::Field::Color) {
        if (!n.hasColor) return false;
        for (const Lab& c : r.colors)
            if (labDistance(c, n.color) <= r.tolerance) return true;
        return false;
    }
    if (r.all) return true;
    if (r.match != MaterialRule::Match::Regex && r.alts.empty()) return false;
    if (r.match == MaterialRule::Match::Regex && !r.regex) return false;
    if (r.field != MaterialRule::Field::Material && nameMatches(n.part, n.rawPart, r)) return true;
    if (r.field == MaterialRule::Field::Any)
        for (size_t gi = 0; gi < n.groups.size(); ++gi)
            if (nameMatches(*n.groups[gi], *n.rawGroups[gi], r)) return true;
    return r.field != MaterialRule::Field::Part && nameMatches(n.material, n.rawMaterial, r);
}

int compiledMatch(const std::vector<CompiledRule>& rules, const PreparedNames& n) {
    for (size_t i = 0; i < rules.size(); ++i)
        if (compiledMatches(rules[i], n)) return static_cast<int>(i);
    return -1;
}

std::vector<CompiledRule> compileTemplate(const MaterialTemplate& t) {
    std::vector<CompiledRule> out;
    out.reserve(t.rules.size());
    for (const MaterialRule& r : t.rules) out.push_back(compileRule(r));
    return out;
}

const char* fieldName(MaterialRule::Field f) {
    switch (f) {
        case MaterialRule::Field::Part: return "part";
        case MaterialRule::Field::Material: return "material";
        case MaterialRule::Field::Color: return "color";
        default: return "any";
    }
}

const char* matchName(MaterialRule::Match m) {
    switch (m) {
        case MaterialRule::Match::Contains: return "contains";
        case MaterialRule::Match::Exact: return "exact";
        case MaterialRule::Match::StartsWith: return "startsWith";
        case MaterialRule::Match::Regex: return "regex";
        default: return "word";
    }
}

std::string slugify(const std::string& name) {
    const std::string f = foldName(name);
    std::string out;
    for (char c : f) {
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (alnum) out.push_back(c);
        else if (!out.empty() && out.back() != '_') out.push_back('_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "sablon" : out;
}

void forEachPart(SceneNode& n, const std::function<void(SceneNode&)>& fn) {
    if (n.type == SceneNodeType::Mesh || n.type == SceneNodeType::Sphere) fn(n);
    for (auto& c : n.children) forEachPart(*c, fn);
}

/// "Rengi koru" için parçanın şimdiki rengi ve renk dokusu. Cam ve renksiz malzemelerde false.
bool currentColor(const Material& m, Color3f& color, MaterialPreset& texSource) {
    if (const auto* l = dynamic_cast<const Lambertian*>(&m)) {
        color = l->albedo();
        return true;
    }
    texSource = MaterialLibrary::presetFromMaterial(m, "");
    if (texSource.kind == MaterialKind::Glass) return false;
    color = texSource.baseColor;
    return true;
}

std::string colorKey(const Color3f& c, const std::string& map) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f,%.4f,%.4f|", c.r, c.g, c.b);
    return buf + map;
}

/// Renk kuralları için parçanın rengi: kaynak dosyadaki renk (CAD yükleyicileri "#RRGGBB" yazar),
/// yoksa şimdiki malzemenin taban rengi. Dokulu taban renginde renk anlamlı değildir.
bool partColor(const SceneNode& node, Color3f& out) {
    if (parseHexColor(node.sourceMaterial, out)) return true;
    if (!node.material) return false;
    MaterialPreset src;
    if (!currentColor(*node.material, out, src)) return false;
    return src.albedoMap.empty();
}

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

float srgbToLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
float linearToSrgb(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

/// Parça adının kökü: sondaki sıra numarası, kopya eki ve ayraçlar atılır ("Vida M3 (2)" → "vida m",
/// "Conta_014" → "conta"). Katlanmış kelimeler boşlukla birleştirilir; Kelime kipinde desen olur.
std::string nameStem(const std::string& name) {
    std::vector<std::string> tokens = nameTokens(name);
    while (!tokens.empty() && std::all_of(tokens.back().begin(), tokens.back().end(),
                                          [](char ch) { return ch >= '0' && ch <= '9'; }))
        tokens.pop_back();
    std::string out;
    for (const std::string& t : tokens) out += (out.empty() ? "" : " ") + t;
    return out;
}

} // namespace

std::string foldName(std::string_view s) {
    std::string t = foldDetailed(s).text;
    // Ayraçlar tek boşluğa: "Vida__M3" ile "vida m3" aynı.
    std::string out;
    for (char c : t) {
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out.push_back(c);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::vector<std::string> nameTokens(std::string_view s) {
    const Folded f = foldDetailed(s);
    std::vector<std::string> out;
    std::string cur;
    uint8_t prevKind = 0;
    bool prevUpper = false;
    for (size_t i = 0; i < f.text.size(); ++i) {
        const uint8_t k = f.kind[i];
        bool split = k == 0 || (prevKind != 0 && k != prevKind);
        // camelCase: küçük harften sonra büyük harf ("CameraBody" → camera, body); "PCBBoard" gibi
        // büyük harf dizileri bölünmez (kısaltmalar bütün kalır).
        if (!split && k == 1 && prevKind == 1 && f.upper[i] && !prevUpper) split = true;
        if (split && !cur.empty()) {
            out.push_back(cur);
            cur.clear();
        }
        if (k != 0) cur.push_back(f.text[i]);
        prevKind = k;
        prevUpper = k == 1 && f.upper[i];
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool parseHexColor(std::string_view text, Color3f& linear) {
    size_t b = 0, e = text.size();
    while (b < e && (text[b] == ' ' || text[b] == '\t')) ++b;
    while (e > b && (text[e - 1] == ' ' || text[e - 1] == '\t')) --e;
    if (e - b < 2 || text[b] != '#') return false;
    const std::string_view hex = text.substr(b + 1, e - b - 1);
    if (hex.size() != 6 && hex.size() != 3) return false;
    float ch[3];
    for (int i = 0; i < 3; ++i) {
        const int hi = hexDigit(hex.size() == 6 ? hex[static_cast<size_t>(i) * 2] : hex[static_cast<size_t>(i)]);
        const int lo = hexDigit(hex.size() == 6 ? hex[static_cast<size_t>(i) * 2 + 1] : hex[static_cast<size_t>(i)]);
        if (hi < 0 || lo < 0) return false;
        ch[i] = srgbToLinear(static_cast<float>(hi * 16 + lo) / 255.0f);
    }
    linear = Color3f(ch[0], ch[1], ch[2]);
    return true;
}

std::string hexColor(const Color3f& linear) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", static_cast<int>(std::lround(linearToSrgb(linear.r) * 255.0f)),
                  static_cast<int>(std::lround(linearToSrgb(linear.g) * 255.0f)),
                  static_cast<int>(std::lround(linearToSrgb(linear.b) * 255.0f)));
    return buf;
}

float colorDeltaE(const Color3f& a, const Color3f& b) { return labDistance(toLab(a), toLab(b)); }

bool ruleMatches(const MaterialRule& rule, const PartNames& names) {
    MaterialTemplate t;
    t.rules = {rule};
    return matchTemplate(t, names) == 0;
}

int matchTemplate(const MaterialTemplate& t, const PartNames& names) {
    std::vector<Prepared> groups;
    groups.reserve(names.groups.size());
    for (const std::string& g : names.groups) groups.push_back(prepare(g));
    PreparedNames n;
    n.part = prepare(names.part);
    n.rawPart = names.part;
    n.material = prepare(names.material);
    n.rawMaterial = names.material;
    n.hasColor = names.hasColor;
    if (names.hasColor) n.color = toLab(names.color);
    for (size_t i = 0; i < groups.size(); ++i) {
        n.groups.push_back(&groups[i]);
        n.rawGroups.push_back(&names.groups[i]);
    }
    return compiledMatch(compileTemplate(t), n);
}

PartNames partNamesOf(const SceneNode& node, const SceneNode* root) {
    PartNames n;
    n.part = node.name;
    n.material = node.sourceMaterial;
    n.hasColor = partColor(node, n.color);
    if (&node == root) return n;
    for (const SceneNode* p = node.parent; p; p = p->parent) {
        if (!p->parent) break;                 // sahne kökü
        if (!p->sourcePath.empty()) break;     // içe aktarılan dosyanın kökü (adı dosya adıdır)
        n.groups.push_back(p->name);
        if (p == root) break;
    }
    return n;
}

std::vector<TemplateMatch> matchTemplateTree(const MaterialTemplate& t, SceneNode& root) {
    // Kurallar bir kez derlenir; grup adları grup başına bir kez hazırlanır (büyük montajda binlerce parça).
    const std::vector<CompiledRule> rules = compileTemplate(t);
    // Parça rengi yalnız renk kuralı varsa çıkarılır (malzemeden preset üretmek ucuz değil).
    const bool needColor = std::any_of(rules.begin(), rules.end(), [](const CompiledRule& r) {
        return r.field == MaterialRule::Field::Color;
    });
    std::unordered_map<const SceneNode*, Prepared> groupCache;
    std::vector<TemplateMatch> out;
    forEachPart(root, [&](SceneNode& node) {
        PreparedNames n;
        n.part = prepare(node.name);
        n.rawPart = node.name;
        n.material = prepare(node.sourceMaterial);
        n.rawMaterial = node.sourceMaterial;
        if (needColor) {
            Color3f col;
            n.hasColor = partColor(node, col);
            if (n.hasColor) n.color = toLab(col);
        }
        if (&node != &root) {
            for (const SceneNode* p = node.parent; p; p = p->parent) {
                if (!p->parent || !p->sourcePath.empty()) break;
                auto it = groupCache.find(p);
                if (it == groupCache.end()) it = groupCache.emplace(p, prepare(p->name)).first;
                n.groups.push_back(&it->second);
                n.rawGroups.push_back(&p->name);
                if (p == &root) break;
            }
        }
        out.push_back({&node, compiledMatch(rules, n)});
    });
    return out;
}

TemplateApplyResult applyMaterialTemplate(const MaterialTemplate& t, SceneNode& root, const MaterialLibrary& lib) {
    TemplateApplyResult r;
    r.perRule.assign(t.rules.size(), 0);
    // Kural (+ korunan renk) başına tek malzeme; etiketli eski malzeme başına onun etiketli kopyası.
    std::map<std::pair<int, std::string>, std::shared_ptr<Material>> shared;
    std::unordered_map<const Material*, std::shared_ptr<Material>> labeled;
    for (const TemplateMatch& m : matchTemplateTree(t, root)) {
        ++r.parts;
        if (m.rule < 0) continue;
        const MaterialRule& rule = t.rules[static_cast<size_t>(m.rule)];
        const MaterialPreset* preset = lib.findById(rule.materialId);
        if (!preset) {
            if (std::find(r.missing.begin(), r.missing.end(), rule.materialId) == r.missing.end())
                r.missing.push_back(rule.materialId);
            continue;
        }
        MaterialPreset p = *preset;
        std::string key;
        const std::shared_ptr<Material> old = m.node->material;
        if (rule.keepColor && old && p.kind != MaterialKind::Glass) {
            Color3f c;
            MaterialPreset src;
            if (currentColor(*old, c, src)) {
                p.baseColor = c;
                if (!src.albedoMap.empty()) {
                    p.albedoMap = src.albedoMap;
                    p.boxMapping = src.boxMapping;
                    p.texScale = src.texScale;
                    p.texPlacement = src.texPlacement;
                }
                key = colorKey(c, p.albedoMap);
            }
        }
        std::shared_ptr<Material>& mat = shared[{m.rule, key}];
        if (!mat) mat = MaterialLibrary::createMaterial(p);
        if (!mat) continue;
        std::shared_ptr<Material> assign = mat;
        if (old && old->hasLabels()) {
            std::shared_ptr<Material>& copy = labeled[old.get()];
            if (!copy) {
                copy = cloneMaterial(*mat);
                if (copy) copy->labels() = old->labels();
            }
            if (copy) assign = copy;
        }
        m.node->material = assign;
        ++r.matched;
        ++r.perRule[static_cast<size_t>(m.rule)];
    }
    return r;
}

MaterialTemplate learnTemplate(SceneNode& root, const MaterialLibrary& lib, const std::string& name, int* skipped) {
    MaterialTemplate t;
    t.name = name;
    if (skipped) *skipped = 0;

    // Kütüphane imzaları: tam eşleşme ve rengi/renk dokusu yok sayılan eşleşme ("rengi koru").
    const auto colorless = [](MaterialPreset p) {
        p.baseColor = Color3f(0.0f);
        p.albedoMap.clear();
        return presetSignature(p);
    };
    std::unordered_map<std::string, std::string> exact, byShape;
    for (const MaterialPreset& p : lib.presets()) {
        exact.emplace(presetSignature(p), p.id);
        if (p.kind != MaterialKind::Glass) byShape.emplace(colorless(p), p.id);
    }

    struct Group {
        std::string materialId;
        bool keepColor = false;
        std::vector<const SceneNode*> parts;
    };
    std::vector<Group> groups;
    std::map<std::pair<std::string, bool>, size_t> groupOf;
    std::unordered_map<const Material*, std::pair<std::string, bool>> memo;
    std::vector<const SceneNode*> all;
    forEachPart(root, [&](SceneNode& node) {
        all.push_back(&node);
        if (!node.material) return;
        auto it = memo.find(node.material.get());
        if (it == memo.end()) {
            MaterialPreset p = MaterialLibrary::presetFromMaterial(*node.material, "");
            p.roundEdges = 0.0f; // parçaya özgü ayar, malzemenin kimliği değil
            std::pair<std::string, bool> found;
            if (auto e = exact.find(presetSignature(p)); e != exact.end()) found = {e->second, false};
            else if (auto s = byShape.find(colorless(p)); p.kind != MaterialKind::Glass && s != byShape.end())
                found = {s->second, true};
            it = memo.emplace(node.material.get(), found).first;
        }
        if (it->second.first.empty()) {
            if (skipped) ++*skipped;
            return;
        }
        auto [g, inserted] = groupOf.emplace(it->second, groups.size());
        if (inserted) groups.push_back({it->second.first, it->second.second, {}});
        groups[g->second].parts.push_back(&node);
    });

    // Her grup için adaylar sırayla denenir; aday kural tek başına uygulandığında TAM OLARAK grubun
    // parçalarını yakalıyorsa (eksik yok, fazla yok) alınır. Böylece öğrenilen şablon aynı montajda
    // aynı atamayı üretir ve başka parçaları boyamaz.
    for (const Group& g : groups) {
        const std::unordered_set<const SceneNode*> inGroup(g.parts.begin(), g.parts.end());
        const auto valuesOf = [&](const std::function<std::string(const SceneNode&)>& key, std::string& pattern) {
            std::unordered_set<std::string> seen;
            pattern.clear();
            for (const SceneNode* n : g.parts) {
                const std::string k = key(*n);
                if (k.empty()) return false;
                if (seen.insert(k).second) pattern += (pattern.empty() ? "" : ", ") + k;
            }
            return seen.size() <= 24; // daha uzun liste bir kural değil, bir dökümdür
        };
        const auto exactlyThisGroup = [&](const MaterialRule& r) {
            MaterialTemplate probe;
            probe.rules = {r};
            size_t hits = 0;
            for (const TemplateMatch& m : matchTemplateTree(probe, root)) {
                if (m.rule < 0) continue;
                if (!inGroup.count(m.node)) return false;
                ++hits;
            }
            return hits == inGroup.size();
        };

        struct Candidate {
            MaterialRule::Field field;
            MaterialRule::Match match;
            std::function<std::string(const SceneNode&)> key;
        };
        const Candidate candidates[] = {
            {MaterialRule::Field::Material, MaterialRule::Match::Exact,
             [](const SceneNode& n) {
                 Color3f c;
                 return parseHexColor(n.sourceMaterial, c) ? std::string() : foldName(n.sourceMaterial);
             }},
            {MaterialRule::Field::Color, MaterialRule::Match::Word,
             [](const SceneNode& n) {
                 Color3f c;
                 return parseHexColor(n.sourceMaterial, c) ? hexColor(c) : std::string();
             }},
            {MaterialRule::Field::Part, MaterialRule::Match::Word, [](const SceneNode& n) { return nameStem(n.name); }},
            {MaterialRule::Field::Part, MaterialRule::Match::Exact, [](const SceneNode& n) { return foldName(n.name); }},
        };
        bool learned = false;
        for (const Candidate& c : candidates) {
            MaterialRule r;
            r.materialId = g.materialId;
            r.keepColor = g.keepColor;
            r.field = c.field;
            r.match = c.match;
            r.tolerance = 4.0f; // renk kuralı: aynı rengin yuvarlama sapmaları, komşu tonlar değil
            if (!valuesOf(c.key, r.pattern) || !exactlyThisGroup(r)) continue;
            t.rules.push_back(std::move(r));
            learned = true;
            break;
        }
        // Ne adı ne rengi ayırt edici: kural yazmak başka parçaları da boyardı.
        if (!learned && skipped) *skipped += static_cast<int>(g.parts.size());
    }
    return t;
}

json templateToJson(const MaterialTemplate& t) {
    json j;
    j["name"] = t.name;
    json rules = json::array();
    for (const MaterialRule& r : t.rules) {
        json jr = {{"pattern", r.pattern}, {"material", r.materialId}};
        if (r.field != MaterialRule::Field::Any) jr["field"] = fieldName(r.field);
        if (r.match != MaterialRule::Match::Word) jr["match"] = matchName(r.match);
        if (r.keepColor) jr["keepColor"] = true;
        if (r.field == MaterialRule::Field::Color) jr["tolerance"] = r.tolerance;
        rules.push_back(std::move(jr));
    }
    j["rules"] = std::move(rules);
    return j;
}

MaterialTemplate templateFromJson(const json& j) {
    MaterialTemplate t;
    if (!j.is_object()) return t;
    t.name = j.value("name", std::string("Şablon"));
    for (const json& jr : j.value("rules", json::array())) {
        if (!jr.is_object()) continue;
        MaterialRule r;
        r.pattern = jr.value("pattern", std::string());
        r.materialId = jr.value("material", std::string());
        const std::string f = jr.value("field", std::string("any"));
        r.field = f == "part" ? MaterialRule::Field::Part
                  : f == "material" ? MaterialRule::Field::Material
                  : f == "color"    ? MaterialRule::Field::Color
                                    : MaterialRule::Field::Any;
        r.tolerance = std::clamp(jr.value("tolerance", 10.0f), 0.0f, 200.0f);
        const std::string m = jr.value("match", std::string("word"));
        r.match = m == "contains"     ? MaterialRule::Match::Contains
                  : m == "exact"      ? MaterialRule::Match::Exact
                  : m == "startsWith" ? MaterialRule::Match::StartsWith
                  : m == "regex"      ? MaterialRule::Match::Regex
                                      : MaterialRule::Match::Word;
        r.keepColor = jr.value("keepColor", false);
        t.rules.push_back(std::move(r));
    }
    return t;
}

std::vector<MaterialTemplate> loadTemplatesFromDirectory(const std::string& dir, bool builtin) {
    namespace fs = std::filesystem;
    std::vector<MaterialTemplate> out;
    std::error_code ec;
    const fs::path d = pathFromUtf8(dir);
    if (!fs::is_directory(d, ec)) return out;
    for (const auto& e : fs::directory_iterator(d, ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != ".json") continue;
        std::ifstream in(e.path());
        const json j = json::parse(in, nullptr, false);
        if (j.is_discarded() || !j.is_object()) continue;
        try {
            MaterialTemplate t = templateFromJson(j);
            t.id = pathToUtf8(e.path().stem());
            t.file = pathToUtf8(e.path());
            t.builtin = builtin;
            out.push_back(std::move(t));
        } catch (const json::exception&) {
            // yanlış türde alan: şablon atlanır
        }
    }
    std::sort(out.begin(), out.end(), [](const MaterialTemplate& a, const MaterialTemplate& b) {
        return foldName(a.name) < foldName(b.name);
    });
    return out;
}

bool saveTemplate(MaterialTemplate& t, const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path d = pathFromUtf8(dir);
    fs::create_directories(d, ec);
    if (t.id.empty()) {
        const std::string base = slugify(t.name);
        t.id = base;
        for (int i = 2; fs::exists(d / pathFromUtf8(t.id + ".json"), ec); ++i) t.id = base + "_" + std::to_string(i);
    }
    const fs::path file = d / pathFromUtf8(t.id + ".json");
    const fs::path tmp = fs::path(file).concat(".tmp");
    {
        std::ofstream out(tmp);
        if (!out) return false;
        out << templateToJson(t).dump(2);
        if (!out) return false;
    }
    fs::rename(tmp, file, ec);
    if (ec) return false;
    t.file = pathToUtf8(file);
    t.builtin = false;
    return true;
}

} // namespace photon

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
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <unordered_map>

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

struct CompiledRule {
    MaterialRule::Field field = MaterialRule::Field::Any;
    MaterialRule::Match match = MaterialRule::Match::Word;
    bool all = false; ///< "*"
    std::vector<Prepared> alts;
    std::optional<std::regex> regex;
    Color3f targetColor{0.5f, 0.5f, 0.5f};
    float colorTolerance = 0.15f;
};

CompiledRule compileRule(const MaterialRule& r) {
    CompiledRule c;
    c.field = r.field;
    c.match = r.match;
    c.targetColor = r.targetColor;
    c.colorTolerance = std::max(0.0f, r.colorTolerance);
    if (r.match == MaterialRule::Match::Color) {
        return c;
    }
    if (r.match == MaterialRule::Match::Regex) {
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
            case MaterialRule::Match::Color:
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
    Color3f color{0.0f};
};

bool compiledMatches(const CompiledRule& r, const PreparedNames& n) {
    if (r.match == MaterialRule::Match::Color) {
        if (!n.hasColor) return false;
        const float dr = n.color.r - r.targetColor.r;
        const float dg = n.color.g - r.targetColor.g;
        const float db = n.color.b - r.targetColor.b;
        return std::sqrt(dr * dr + dg * dg + db * db) <= r.colorTolerance;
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
        default: return "any";
    }
}

const char* matchName(MaterialRule::Match m) {
    switch (m) {
        case MaterialRule::Match::Contains: return "contains";
        case MaterialRule::Match::Exact: return "exact";
        case MaterialRule::Match::StartsWith: return "startsWith";
        case MaterialRule::Match::Regex: return "regex";
        case MaterialRule::Match::Color: return "color";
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
    n.color = names.color;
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
    if (node.material) {
        Color3f c;
        MaterialPreset dummy;
        if (currentColor(*node.material, c, dummy)) {
            n.hasColor = true;
            n.color = c;
        }
    }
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
    std::unordered_map<const SceneNode*, Prepared> groupCache;
    std::vector<TemplateMatch> out;
    forEachPart(root, [&](SceneNode& node) {
        PreparedNames n;
        n.part = prepare(node.name);
        n.rawPart = node.name;
        n.material = prepare(node.sourceMaterial);
        n.rawMaterial = node.sourceMaterial;
        if (node.material) {
            Color3f c;
            MaterialPreset dummy;
            if (currentColor(*node.material, c, dummy)) {
                n.hasColor = true;
                n.color = c;
            }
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

MaterialTemplate learnTemplateFromScene(const SceneNode& root, const MaterialLibrary& lib, std::string name) {
    MaterialTemplate out;
    out.name = std::move(name);
    if (lib.presets().empty()) return out;

    auto nearestPresetId = [&](const Material& mat) -> std::string {
        const MaterialPreset src = MaterialLibrary::presetFromMaterial(mat, "");
        float bestDist = std::numeric_limits<float>::max();
        std::string bestId;
        for (const MaterialPreset& p : lib.presets()) {
            float d = 0.0f;
            if (p.kind != src.kind) d += 10.0f;
            const float dr = p.baseColor.r - src.baseColor.r;
            const float dg = p.baseColor.g - src.baseColor.g;
            const float db = p.baseColor.b - src.baseColor.b;
            d += std::sqrt(dr * dr + dg * dg + db * db);
            d += std::abs(p.metallic - src.metallic) * 1.5f;
            d += std::abs(p.roughness - src.roughness) * 1.2f;
            d += std::abs(p.ior - src.ior) * 0.5f;
            if (d < bestDist) {
                bestDist = d;
                bestId = p.id;
            }
        }
        return bestId;
    };

    std::unordered_map<std::string, bool> seenKey;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if ((n.type == SceneNodeType::Mesh || n.type == SceneNodeType::Sphere) && n.material) {
            const std::string presetId = nearestPresetId(*n.material);
            if (!presetId.empty()) {
                MaterialRule r;
                r.materialId = presetId;
                r.match = MaterialRule::Match::Exact;
                if (!n.sourceMaterial.empty()) {
                    r.field = MaterialRule::Field::Material;
                    r.pattern = n.sourceMaterial;
                } else {
                    r.field = MaterialRule::Field::Part;
                    r.pattern = n.name;
                }
                const std::string dedupKey = std::to_string(static_cast<int>(r.field)) + "|" + foldName(r.pattern);
                if (!r.pattern.empty() && seenKey.emplace(dedupKey, true).second)
                    out.rules.push_back(std::move(r));
            }
        }
        for (const auto& c : n.children)
            if (c) walk(*c);
    };
    walk(root);
    return out;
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
        if (r.match == MaterialRule::Match::Color) {
            jr["targetColor"] = {r.targetColor.r, r.targetColor.g, r.targetColor.b};
            jr["colorTolerance"] = r.colorTolerance;
        }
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
        r.field = f == "part" ? MaterialRule::Field::Part : f == "material" ? MaterialRule::Field::Material
                                                                            : MaterialRule::Field::Any;
        const std::string m = jr.value("match", std::string("word"));
        r.match = m == "contains"     ? MaterialRule::Match::Contains
                  : m == "exact"      ? MaterialRule::Match::Exact
                  : m == "startsWith" ? MaterialRule::Match::StartsWith
                  : m == "regex"      ? MaterialRule::Match::Regex
                  : m == "color"      ? MaterialRule::Match::Color
                                      : MaterialRule::Match::Word;
        r.keepColor = jr.value("keepColor", false);
        if (jr.contains("targetColor") && jr["targetColor"].is_array() && jr["targetColor"].size() >= 3) {
            r.targetColor = Color3f(jr["targetColor"][0].get<float>(),
                                    jr["targetColor"][1].get<float>(),
                                    jr["targetColor"][2].get<float>());
        }
        r.colorTolerance = jr.value("colorTolerance", 0.15f);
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

// mtlx_library.cpp — MaterialX standart kütüphanesini okur ve alt grafikli düğümleri temel düğümlere açar.
#include "io/mtlx_library.h"

#include "core/platform/path.h"

#include <MaterialXCore/Document.h>
#include <MaterialXFormat/XmlIo.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <unordered_map>

namespace mx = MaterialX;

namespace photon::mtlx {

struct Library::Impl {
    mx::DocumentPtr doc;
    std::unordered_map<std::string, mx::NodeGraphPtr> graphs; ///< nodedef adı → alt grafik tanımı
};

Library::Library() : m(std::make_unique<Impl>()) {}
Library::~Library() = default;

namespace {

/// Klasörün içinde stdlib/stdlib_defs.mtlx var mı? @p dir "libraries" ya da onun üstü olabilir.
std::optional<std::filesystem::path> librariesDir(const std::string& dir) {
    std::error_code ec;
    const std::filesystem::path p = pathFromUtf8(dir);
    if (std::filesystem::exists(p / "stdlib" / "stdlib_defs.mtlx", ec)) return p;
    if (std::filesystem::exists(p / "libraries" / "stdlib" / "stdlib_defs.mtlx", ec)) return p / "libraries";
    return std::nullopt;
}

/// Klasördeki .mtlx dosyaları, alt klasörleriyle. gen* klasörleri gölgelendirici üreteçlerinindir, okunmaz.
/// Dosyalar burada açılır: MaterialX'in kendi okuyucusu yolu ANSI sayar, Türkçe karakterli klasörde açamaz.
void loadFolder(const std::filesystem::path& dir, const mx::DocumentPtr& doc) {
    std::vector<std::filesystem::path> files, folders;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.is_directory()) folders.push_back(e.path());
        else if (e.path().extension() == ".mtlx") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    std::sort(folders.begin(), folders.end());
    for (const auto& f : files) {
        std::ifstream in(f, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const mx::DocumentPtr part = mx::createDocument();
        mx::readFromXmlString(part, text);
        doc->importLibrary(part);
    }
    for (const auto& f : folders)
        if (pathToUtf8(f.filename()).rfind("gen", 0) != 0) loadFolder(f, doc);
}

} // namespace

std::vector<std::string> Library::searchPaths() {
    std::vector<std::string> paths;
#ifdef _MSC_VER
    char* env = nullptr;
    size_t len = 0;
    if (_dupenv_s(&env, &len, "PHOTON_MTLX_LIBRARIES") == 0 && env) {
        paths.emplace_back(env);
        std::free(env);
    }
#else
    if (const char* env = std::getenv("PHOTON_MTLX_LIBRARIES")) paths.emplace_back(env);
#endif
    paths.push_back(pathToUtf8(executableDir() / "materialx" / "libraries"));
#ifdef PHOTON_MTLX_SOURCE_LIBRARIES
    paths.emplace_back(PHOTON_MTLX_SOURCE_LIBRARIES);
#endif
    return paths;
}

std::shared_ptr<const Library> Library::load(const std::vector<std::string>& searchPaths, std::string* error) {
    static std::mutex mutex;
    static std::shared_ptr<const Library> cached;
    std::lock_guard<std::mutex> lock(mutex);
    if (cached) return cached;
    for (const std::string& sp : searchPaths) {
        if (sp.empty()) continue;
        const auto dir = librariesDir(sp);
        if (!dir) continue;
        try {
            std::shared_ptr<Library> lib(new Library());
            lib->m->doc = mx::createDocument();
            loadFolder(*dir, lib->m->doc);
            for (const mx::NodeGraphPtr& ng : lib->m->doc->getNodeGraphs()) {
                const std::string nd = ng->getNodeDefString();
                if (!nd.empty()) lib->m->graphs[nd] = ng;
            }
            if (lib->m->doc->getNodeDefs().empty()) continue;
            cached = lib;
            return cached;
        } catch (const std::exception& e) {
            if (error) *error = e.what();
        }
    }
    if (error && error->empty()) *error = "MaterialX standart kütüphanesi bulunamadı";
    return nullptr;
}

std::shared_ptr<const void> Library::document() const { return m->doc; }

size_t Library::nodeDefCount() const { return m->doc ? m->doc->getNodeDefs().size() : 0; }

bool Library::input(const std::string& nodedef, const std::string& name, InputInfo& out) const {
    const mx::NodeDefPtr nd = m->doc->getNodeDef(nodedef);
    if (!nd) return false;
    const mx::InputPtr in = nd->getActiveInput(name);
    if (!in) return false;
    out.type = in->getType();
    out.value = in->getValueString();
    out.defaultGeomProp = in->getDefaultGeomPropString();
    return true;
}

int Library::defaultInput(BuildContext& ctx, const std::string& nodedef, const std::string& name, int components) const {
    InputInfo info;
    if (!input(nodedef, name, info)) return -1;
    const int n = componentsOf(info.type) > 0 ? componentsOf(info.type) : components;
    if (!info.value.empty()) {
        Value v = parseValue(info.value);
        if (componentsOf(info.type) == 1) v = Value::splat(v[0]);
        return ctx.graph->constant(v, std::max(n, 1));
    }
    if (info.defaultGeomProp == "UV0" && n == 2) {
        // Varsayılan UV kümesi: grafik başka bir küme okuyorsa ikisi birden pişirilemez.
        if (ctx.primvarSet && !ctx.primvar.empty()) {
            ctx.unsupported.push_back("UV0 + " + ctx.primvar);
            return -1;
        }
        ctx.primvarSet = true;
        return ctx.graph->add(Op::TexCoord, 2, {});
    }
    if (!info.defaultGeomProp.empty()) {
        // Uyarıda yalnız "Pobject" değil, kullanıcının grafikte gördüğü düğüm de geçsin
        // (örn. "noise3d.position=Pobject": bağlanmamış position girişi nesne uzayı konumu ister).
        const mx::NodeDefPtr nd = m->doc->getNodeDef(nodedef);
        const std::string node = nd ? nd->getNodeString() : std::string();
        ctx.unsupported.push_back(node.empty() ? info.defaultGeomProp : node + "." + name + "=" + info.defaultGeomProp);
        return -1;
    }
    return ctx.graph->constant(Value{}, std::max(n, 1));
}

std::string Library::outputType(const std::string& nodedef, const std::string& output) const {
    const mx::NodeDefPtr nd = m->doc->getNodeDef(nodedef);
    if (!nd) return {};
    if (!output.empty()) {
        if (const mx::OutputPtr o = nd->getActiveOutput(output)) return o->getType();
    }
    const std::vector<mx::OutputPtr> outs = nd->getActiveOutputs();
    if (!outs.empty()) return outs.front()->getType();
    return nd->getType();
}

std::string Library::category(const std::string& nodedef) const {
    const mx::NodeDefPtr nd = m->doc->getNodeDef(nodedef);
    return nd ? nd->getNodeString() : std::string();
}

namespace {

/// Alt grafiğin içindeki bir düğümün girişlerini çözer: nodename → kardeş düğüm, interfacename →
/// dıştaki örneğin girişi, value → sabit, yoksa nodedef varsayılanı.
class InnerResolver final : public InputResolver {
public:
    InnerResolver(const Library& lib, BuildContext& ctx, const mx::NodeGraphPtr& ng, const mx::NodePtr& node,
                  const std::string& nodedef, InputResolver& outer, std::unordered_map<std::string, int>& memo, int depth)
        : m_lib(lib), m_ctx(ctx), m_ng(ng), m_node(node), m_nodedef(nodedef), m_outer(outer), m_memo(memo), m_depth(depth) {}

    int input(const std::string& name, int components) override {
        const mx::InputPtr in = m_node->getInput(name);
        Library::InputInfo info;
        const bool known = m_lib.input(m_nodedef, name, info);
        const int n = known && componentsOf(info.type) > 0 ? componentsOf(info.type) : components;
        if (in) {
            if (in->hasInterfaceName()) return m_outer.input(in->getInterfaceName(), n);
            if (in->hasNodeName()) return buildSibling(in->getNodeName(), in->getOutputString());
            if (in->hasValueString()) return m_ctx.graph->constant(parseValue(in->getValueString()), std::max(n, 1));
        }
        return known ? m_lib.defaultInput(m_ctx, m_nodedef, name, n) : -1;
    }

    std::string string(const std::string& name) override {
        const mx::InputPtr in = m_node->getInput(name);
        if (in && in->hasInterfaceName()) return m_outer.string(in->getInterfaceName());
        if (in && in->hasValueString()) return in->getValueString();
        Library::InputInfo info;
        return m_lib.input(m_nodedef, name, info) ? info.value : std::string();
    }

    bool file(const std::string& name, std::string& path, std::string& colorspace) override {
        const mx::InputPtr in = m_node->getInput(name);
        if (in && in->hasInterfaceName()) return m_outer.file(in->getInterfaceName(), path, colorspace);
        return false; // kütüphane alt grafikleri dosya adı sabitlemez
    }

private:
    int buildSibling(const std::string& nodeName, const std::string& output) {
        const std::string key = nodeName + "." + output;
        if (auto it = m_memo.find(key); it != m_memo.end()) return it->second;
        const mx::NodePtr sib = m_ng->getNode(nodeName);
        int r = -1;
        if (sib) {
            const mx::NodeDefPtr nd = sib->getNodeDef();
            if (nd) {
                InnerResolver inner(m_lib, m_ctx, m_ng, sib, nd->getName(), m_outer, m_memo, m_depth);
                r = m_lib.buildNode(m_ctx, nd->getName(), output, inner, m_depth + 1);
            } else {
                m_ctx.unsupported.push_back(sib->getCategory());
            }
        }
        m_memo[key] = r;
        return r;
    }

    const Library& m_lib;
    BuildContext& m_ctx;
    mx::NodeGraphPtr m_ng;
    mx::NodePtr m_node;
    std::string m_nodedef;
    InputResolver& m_outer;
    std::unordered_map<std::string, int>& m_memo;
    int m_depth;
};

} // namespace

int Library::buildNode(BuildContext& ctx, const std::string& id, const std::string& output, InputResolver& in,
                       int depth) const {
    if (depth > 48) {
        ctx.unsupported.push_back(id + " (derinlik)");
        return -1;
    }
    const mx::NodeDefPtr nd = m->doc->getNodeDef(id);
    if (!nd) {
        ctx.unsupported.push_back(id);
        return -1;
    }
    if (auto it = m->graphs.find(id); it != m->graphs.end()) {
        const mx::NodeGraphPtr& ng = it->second;
        mx::OutputPtr out = output.empty() ? nullptr : ng->getOutput(output);
        if (!out) {
            const std::vector<mx::OutputPtr> outs = ng->getOutputs();
            if (outs.empty()) return -1;
            out = outs.front();
        }
        std::unordered_map<std::string, int> memo;
        if (out->hasInterfaceName()) return in.input(out->getInterfaceName(), componentsOf(out->getType()));
        const mx::NodePtr node = ng->getNode(out->getNodeName());
        if (!node || !node->getNodeDef()) {
            ctx.unsupported.push_back(node ? node->getCategory() : id);
            return -1;
        }
        InnerResolver inner(*this, ctx, ng, node, node->getNodeDef()->getName(), in, memo, depth);
        return buildNode(ctx, node->getNodeDef()->getName(), out->getOutputString(), inner, depth + 1);
    }
    const int n = componentsOf(outputType(id, output));
    if (n <= 0) {
        ctx.unsupported.push_back(nd->getNodeString());
        return -1;
    }
    const int r = buildPrimitive(ctx, nd->getNodeString(), n, in);
    if (r == -2) {
        ctx.unsupported.push_back(nd->getNodeString());
        return -1;
    }
    return r;
}

} // namespace photon::mtlx

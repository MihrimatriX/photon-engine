// mtlx_graph.h — MaterialX düğüm grafiklerini değerlendiren küçük ara gösterim (IR) ve "pişirme".
//
// MaterialX bir malzemenin girişlerini (taban rengi, pürüzlülük, ...) düğüm grafiğiyle hesaplar: doku,
// renk düzeltme, karışım, gürültü, rampa. Motorun malzemesi sabit ya da doku alır. Bu modül grafiği
// doku uzayında değerlendirip sonucu ya sabite (grafik UV'ye bağlı değilse) ya da bir dokuya çevirir.
// Doku CPU'da ve GPU'da aynı şekilde kullanılır.
//
// Düğümler MaterialX standart kütüphanesinin "temel" düğümleridir (genglsl'de kaynak kodla yazılmış
// olanlar: add, mix, image, noise2d, ...). Standart kütüphanede alt grafikle tanımlı düğümler
// (place2d, tiledimage, colorcorrect, hsvadjust, checkerboard, range, ...) mtlx_library.* tarafından
// bu temel düğümlere açılır; böylece anlamları MaterialX'in kendi tanımıyla birebir aynıdır.
//
// Sınırlar: yalnız 2B (UV) grafikler. Konum, normal, zaman gibi geometri girdisi isteyen düğümler
// (noise3d, position, ...) pişirilemez; çağıran malzemenin varsayılanına döner ve uyarır.
#pragma once

#include "core/image/image.h"
#include "core/math/vec.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace photon {

/// 2B afin dönüşüm (UV): p' = (m0·x + m1·y + m2, m3·x + m4·y + m5).
struct Affine2 {
    float m[6] = {1, 0, 0, 0, 1, 0};
    bool identity() const;
    Vec2f apply(const Vec2f& p) const { return Vec2f(m[0] * p.x + m[1] * p.y + m[2], m[3] * p.x + m[4] * p.y + m[5]); }
    /// this ∘ o: önce o, sonra this.
    Affine2 after(const Affine2& o) const;
    bool operator==(const Affine2& o) const;
    static Affine2 scale(float sx, float sy);
    static Affine2 translate(float tx, float ty);
    static Affine2 rotate(float deg); ///< saat yönü tersine, derece
};

namespace mtlx {

/// En fazla 4 bileşenli değer (float, vector2/3/4, color3/4; tamsayı ve mantıksal da float olarak).
struct Value {
    std::array<float, 4> v{0.0f, 0.0f, 0.0f, 0.0f};
    static Value splat(float s) { return Value{{s, s, s, s}}; }
    float operator[](int i) const { return v[static_cast<size_t>(i)]; }
    float& operator[](int i) { return v[static_cast<size_t>(i)]; }
};

/// MaterialX tür adının bileşen sayısı: float/integer/boolean 1, vector2 2, color3/vector3 3,
/// color4/vector4 4; değer türü olmayanlar (string, filename, shader) 0.
int componentsOf(const std::string& type);

/// "0.5, 0.25, 1" gibi MaterialX değer dizgisini okur ("true"/"false" dahil).
Value parseValue(const std::string& s);

/// UDIM çoklu karo dilimi (1001 + uTile + 10 * vTile).
struct UdimTile {
    int uTile = 0;
    int vTile = 0;
    std::shared_ptr<const Image> rgb;
    std::shared_ptr<std::vector<float>> alpha;
};

/// Grafikte kullanılan bir görüntü: doğrusal renk (+ isteğe bağlı alfa), UDIM karoları, adres kipleri.
struct GraphImage {
    std::shared_ptr<const Image> rgb;          ///< doğrusal (tekli görüntü)
    std::shared_ptr<std::vector<float>> alpha; ///< w·h, isteğe bağlı (yoksa 1)
    std::vector<UdimTile> udimTiles;           ///< doluysa (floor(s), floor(t)) karosundan örnekler
    int uMode = 2, vMode = 2;                  ///< 0 constant, 1 clamp, 2 periodic, 3 mirror
    Value fallback;                            ///< "default": görüntü yoksa ya da constant kipte dışarıda
    std::string key;                           ///< önbellek anahtarı (dosya + renk uzayı)
    /// Dosyanın değerleri nasıl okundu: olduğu gibi, sRGB çözülerek ya da başka bir renk uzayından çevrilerek.
    enum class Encoding : uint8_t { Linear, Srgb, Converted } encoding = Encoding::Linear;
    std::string file;                          ///< dosya ya da <UDIM> deseni
    int width() const { return rgb ? rgb->width() : (udimTiles.empty() || !udimTiles[0].rgb ? 0 : udimTiles[0].rgb->width()); }
    int height() const { return rgb ? rgb->height() : (udimTiles.empty() || !udimTiles[0].rgb ? 0 : udimTiles[0].rgb->height()); }
    Value sample(float s, float t) const;      ///< MaterialX UV'si (t yukarı; UDIM destekli)
};

/// "<UDIM>" içeren bir dosya yolunun diskteki karoları, (numara, yol) olarak (bkz. core/image/udim.h).
std::vector<std::pair<int, std::string>> resolveUdimTiles(const std::string& pattern);

enum class Op : uint8_t {
    Constant, TexCoord, Image,
    Position, Normal,
    Add, Subtract, Multiply, Divide, Modulo, Power, Min, Max, Atan2,
    Abs, Floor, Ceil, Round, Fract, Sign, Sqrt, Exp, Ln, Sin, Cos, Tan, Asin, Acos,
    Invert, Clamp, Mix, Remap, Smoothstep, IfGreater, IfGreaterEq, IfEqual,
    And, Or, Not,
    DotProduct, CrossProduct, Magnitude, Normalize, Rotate2d,
    Combine, Extract, Convert, Luminance, RgbToHsv, HsvToRgb,
    RampLR, RampTB, SplitLR, SplitTB,
    Noise2d, Fractal2d, CellNoise2d, WorleyNoise2d,
    Noise3d, Fractal3d, CellNoise3d, WorleyNoise3d, Triplanar,
    Plus, Minus, Difference, Burn, Dodge, Screen, Inside, Outside, Premult, Unpremult,
    Over, In, Out, Mask, Matte,
    Function, ///< MaterialX dışı yerleşik işlev (graph_functions.h); ip = Fn
};

struct Node {
    Op op = Op::Constant;
    uint8_t n = 1;              ///< çıktı bileşen sayısı
    std::vector<int> in;        ///< giriş düğümleri (sıra işleme göre)
    Value c;                    ///< sabit değer
    int ip = 0;                 ///< tamsayı parametre (extract indeksi, gürültü oktavı/stili, görüntü)
};

/// Düğüm grafiği. Düğümler girişlerinden sonra eklenir: dizin sırası topolojik sıradır.
class Graph {
public:
    int constant(const Value& v, int n);
    int add(Op op, int n, std::vector<int> in, int ip = 0, const Value& c = {});
    int addImage(GraphImage img);
    const Node& node(int i) const { return m_nodes[static_cast<size_t>(i)]; }
    int size() const { return static_cast<int>(m_nodes.size()); }
    const GraphImage& image(int i) const { return m_images[static_cast<size_t>(i)]; }
    int componentsOf(int i) const { return m_nodes[static_cast<size_t>(i)].n; }

    /// @p out'un bağlı olduğu düğümler, topolojik sırada.
    std::vector<int> schedule(int out) const;
    /// Grafik UV'ye veya 3B konuma/normale bağlı mı?
    bool varying(int out) const;
    /// Grafik 3B konum/normal/triplanar düğümü kullanıyor mu?
    bool uses3D(int out) const;
    /// Tek bir UV noktasında değerlendirir (MaterialX UV'si, t yukarı).
    Value eval(int out, Vec2f st) const;
    /// 3B yüzey noktasında değerlendirir (Position/Normal/Noise3d/Triplanar düğümleri için).
    Value eval3D(int out, Vec3f pos, Vec3f normal, Vec2f st = Vec2f(0.0f)) const;
    /// @p out'un yapısal özeti (düğümler, sabitler, görüntü anahtarları): aynı özet aynı pişirme sonucu
    /// demektir, pişmiş doku önbelleğinin anahtarıdır.
    uint64_t hash(int out) const;

    /// Sabit katlama ve aynı (op, girişler, sabit) düğümlerin birleştirilmesi yok; grafikler küçük.
private:
    friend struct Evaluator;
    std::vector<Node> m_nodes;
    std::vector<GraphImage> m_images;
};

/// Bir düğümün tek kaynağa (bir görüntü ya da UV) doğrusal bağlılığı: değer[k] = Σ a[k][c] · kaynak[c] + b[k].
struct LinearMap {
    int source = -1; ///< Op::Image ya da Op::TexCoord düğümü; -1: sabit
    int n = 1;
    float a[4][4] = {};
    float b[4] = {};
};

/// @p i düğümünü doğrusal eşleme olarak çözer; kaynaklar birden çoksa ya da işlem doğrusal değilse boş döner.
std::optional<LinearMap> linearMap(const Graph& g, int i, int depth = 0);

/// Pişirme sonucu.
struct BakeResult {
    enum class Kind { Constant, Texture } kind = Kind::Constant;
    Value value;          ///< Constant: değer; Texture: ortalama
    Image image;          ///< Texture: doğrusal RGB (skaler grafiklerde üç kanal aynı)
    std::vector<float> alpha; ///< 4 bileşenli çıktıda dördüncü kanal (yoksa boş)
    Affine2 uv;           ///< malzemenin UV dönüşümü (doku uzayında pişirildiyse görüntülerin ortak dönüşümü)
    bool textureSpace = false;
    int components = 1;
    int width = 0, height = 0; ///< Texture: pişirme çözünürlüğü (planOnly'de de dolar)
};

struct BakeOptions {
    int maxResolution = 4096;
    int proceduralResolution = 1024; ///< görüntüsüz (gürültü, rampa) grafiklerin çözünürlüğü
    bool allowTextureSpace = true;   ///< false: her zaman ağ UV'sinde [0, 1]² (dönüşüm dokuya işlenir)
    /// UDIM karosu: pişirme alanının başlangıcı (tam sayı UV; (1, 0) = 1002).
    Vec2f origin{0.0f, 0.0f};
    /// > 0: çözünürlük görüntülerden bağımsız, tam bu kenar (malzeme grafiğinin kendi ayarı, taslak önizleme).
    int fixedResolution = 0;
    /// Piksel başına kenar örneği (2 = 4 örnek): keskin desenlerin kenarı tırtıklanmasın.
    int samples = 1;
    /// Dolarsa pişirme yarıda kesilir; sonuç kullanılmaz.
    const std::atomic<bool>* cancel = nullptr;
    /// true: yalnız kip, çözünürlük ve UV dönüşümü belirlenir, piksel hesaplanmaz (önbellek denetimi için).
    bool planOnly = false;
};

/// @p out düğümünü pişirir. Görüntülerin hepsi aynı UV dönüşümünü kullanıyor ve grafik başka yerde
/// UV okumuyorsa en büyük görüntünün çözünürlüğünde doku uzayında pişirilir (döşeme malzemenin UV'sine
/// geçer, keskinlik kaybolmaz). Aksi halde ağ UV'sinde [0, 1]² aralığında.
BakeResult bake(const Graph& g, int out, const BakeOptions& opt = {});

/// Birçok düğümü aynı anda w × h ızgarasında değerlendirir (düğüm küçük resimleri). Sonuç satır satır, üstten
/// aşağı: out[(y·w + x)·outs.size() + k].
std::vector<Value> evalGrid(const Graph& g, const std::vector<int>& outs, int w, int h);

/// MaterialX gürültüleri (OSL'in noise kütüphanesinden; mx_noise.glsl ile aynı sayılar).
float perlinNoise2d(float x, float y);
Value perlinNoise2dVec3(float x, float y);
float cellNoise2d(float x, float y);
Value cellNoise2dVec3(float x, float y);
Value worleyNoise2d(float x, float y, float jitter, int style, int components);

float perlinNoise3d(Vec3f p);
Value perlinNoise3dVec3(Vec3f p);
float cellNoise3d(Vec3f p);
Value cellNoise3dVec3(Vec3f p);
Value worleyNoise3d(Vec3f p, float jitter, int style, int components);

/// Bir düğüm örneğinin girişlerini çözen arayüz (USD gölgelendiricisi ya da kütüphane alt grafiği).
class InputResolver {
public:
    virtual ~InputResolver() = default;
    /// Girişin IR düğümü (bağlıysa alt grafik, değilse yazılmış ya da varsayılan sabit).
    /// -1: çözülemedi (desteklenmeyen düğüm); hata Builder'a yazılmıştır.
    virtual int input(const std::string& name, int components) = 0;
    /// Dizgi girişi (adres kipi, filtre); yoksa boş.
    virtual std::string string(const std::string& name) = 0;
    /// Dosya girişi: yerel dosya ve renk uzayı ("" otomatik). false: dosya yok.
    virtual bool file(const std::string& name, std::string& path, std::string& colorspace) = 0;
};

/// Görüntü yükleyici: çağıran (USD yükleyicisi) USDZ içi dosyaları ve önbelleği bilir.
using ImageLoader = std::shared_ptr<const GraphImage> (*)(const std::string& path, const std::string& colorspace,
                                                         bool color, void* user);

struct BuildContext {
    Graph* graph = nullptr;
    ImageLoader loadImage = nullptr;
    void* user = nullptr;
    std::vector<std::string> unsupported; ///< pişirilemeyen düğüm kategorileri
    /// Grafiğin okuduğu UV kümesi ("" = varsayılan, UV0/st). Bir grafik tek küme okuyabilir: motorun
    /// malzemesi tek UV kümesi kullanır.
    std::string primvar;
    bool primvarSet = false;
};

/// Temel (kaynak kodlu) MaterialX düğümünü IR'ye çevirir. @p category MaterialX düğüm adı ("add",
/// "image", ...), @p n çıktı bileşen sayısı. -2: bu kategori temel değil (alt grafikle açılmalı);
/// -1: temel ama pişirilemez ya da girişlerinden biri çözülemedi.
int buildPrimitive(BuildContext& ctx, const std::string& category, int n, InputResolver& in);

} // namespace mtlx
} // namespace photon

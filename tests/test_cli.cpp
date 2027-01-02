// photon_render uçtan uca: gerçek programı çalıştırır (CPU, küçük görüntüler).
//   - projede kayıtlı çıktı ayarları kullanılır, komut satırındaki kazanır; --out yoksa ad girdiden gelir;
//   - --pack / --info ve çıkış kodları (0, 1, 2, 3);
//   - --frames: aralığı bölmek tek seferde almakla aynı dosyaları verir; --resume var olanı atlar;
//   - --video: kare dizisinden ve hazır kare klasöründen MP4.
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/image/tone_mapping.h"
#include "core/platform/path.h"
#include "core/platform/process.h"
#include "materials/disney.h"
#include "scene/package.h"
#include "scene/primitives.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace photon;
namespace fs = std::filesystem;

namespace {

/// Her test kendi klasöründe; paket önbelleği de oraya (kullanıcı klasörüne yazılmaz).
class Cli : public ::testing::Test {
protected:
    void SetUp() override {
        dir = fs::temp_directory_path() / "photon_cli" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(dir);
        fs::create_directories(dir);
        oldDir = fs::current_path();
        fs::current_path(dir); // --out verilmeyen çıktı çalışma klasörüne yazılır
        setUserDir(dir / "kullanici");
    }
    void TearDown() override {
        setUserDir({});
        fs::current_path(oldDir);
    }

    static void setUserDir(const fs::path& p) {
#ifdef _WIN32
        _wputenv_s(L"PHOTON_USER_DIR", p.wstring().c_str());
#else
        if (p.empty()) unsetenv("PHOTON_USER_DIR");
        else setenv("PHOTON_USER_DIR", p.c_str(), 1);
#endif
    }

    /// Render'lar CPU'da ve gürültü gidermesiz: hızlı, makineden bağımsız.
    ProcessResult render(std::vector<std::string> args) {
        args.insert(args.begin(), PHOTON_RENDER_EXE);
        args.insert(args.end(), {"--device", "cpu"});
        ProcessResult r = runProcess(args, 120);
        EXPECT_TRUE(r.started);
        EXPECT_FALSE(r.timedOut);
        return r;
    }

    /// Dokulu küp, kayıtlı çıktı ayarları ve 5 karelik kamera animasyonu.
    void writeProject(const std::string& name) {
        Image tex(4, 4);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) tex.setPixel(x, y, ((x + y) & 1) ? Color3f(0.9f, 0.2f, 0.1f) : Color3f(0.1f));
        ASSERT_TRUE(saveImagePNG(tex, "doku.png"));
        SceneGraph graph;
        auto n = std::make_unique<SceneNode>("Küp", SceneNodeType::Mesh);
        n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
        auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
        mat->setAlbedoMap(pathToUtf8(fs::absolute("doku.png")));
        n->material = mat;
        graph.root()->addChild(std::move(n));
        ProjectData d;
        d.render = {{"maxBounces", 3}, {"output", {{"width", 48}, {"height", 32}, {"spp", 2}, {"turntableSpp", 1}, {"denoise", false}}}};
        CameraTrack track;
        track.fps = 4.0f;
        CameraKey k;
        k.eye = Vec3f(0.0f, 1.0f, 5.0f);
        track.setKey(k);
        k.time = 1.0f;
        k.eye = Vec3f(4.0f, 2.0f, 3.0f);
        track.setKey(k);
        d.cameraTracks.push_back(track);
        std::string err;
        ASSERT_TRUE(saveProject(name, graph, d, &err)) << err;
    }

    static std::string bytes(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }

    fs::path dir, oldDir;
};

bool has(const ProcessResult& r, const char* text) { return r.output.find(text) != std::string::npos; }

} // namespace

TEST_F(Cli, PackageRendersTheSameImageElsewhere) {
    writeProject("sahne.photon");
    ProcessResult r = render({"sahne.photon", "--seed", "3"}); // ad, boyut, örnek: hepsi projeden
    ASSERT_EQ(r.exitCode, 0) << r.output;
    const std::optional<Image> first = loadImageLDR("sahne.png");
    ASSERT_TRUE(first) << r.output;
    EXPECT_EQ(first->width(), 48);
    EXPECT_EQ(first->height(), 32);
    EXPECT_TRUE(has(r, "48x32, 2 spp, 3 sekme, gürültü giderme kapalı")) << r.output;

    r = render({"sahne.photon", "--pack", "Ürün paketi.photonpack"});
    ASSERT_EQ(r.exitCode, 0) << r.output;

    // "Öteki bilgisayar": özgün proje ve dokusu yok, paket başka klasörde.
    const fs::path other = dir / "öteki";
    fs::create_directories(other);
    fs::rename(pathFromUtf8("Ürün paketi.photonpack"), other / pathFromUtf8("Ürün paketi.photonpack"));
    fs::remove("sahne.photon");
    fs::remove("doku.png");
    fs::current_path(other);
    r = render({"Ürün paketi.photonpack", "--seed", "3"});
    fs::current_path(dir);
    ASSERT_EQ(r.exitCode, 0) << r.output;
    EXPECT_EQ(bytes(other / pathFromUtf8("Ürün paketi.png")), bytes("sahne.png"));
}

TEST_F(Cli, CommandLineWinsOverTheProject) {
    writeProject("sahne.photon");
    ProcessResult r = render({"sahne.photon", "--res", "20x10", "--spp", "1", "--bounces", "2", "--out", "alt/klasor/a.png"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    EXPECT_TRUE(has(r, "20x10, 1 spp, 2 sekme")) << r.output;
    EXPECT_TRUE(fs::exists("alt/klasor/a.png"));
    EXPECT_FALSE(fs::exists("alt/klasor/a.png.part"));

    // --pack ile verilen ayarlar pakete girer.
    r = render({"sahne.photon", "--res", "24x16", "--spp", "5", "--pack", "p"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    r = render({"p.photonpack", "--info"});
    EXPECT_EQ(r.exitCode, 0);
    EXPECT_TRUE(has(r, "24x16, 5 spp")) << r.output;
    EXPECT_TRUE(has(r, "1 mesh (1 ayrı geometri), 12 üçgen")) << r.output;
    EXPECT_TRUE(has(r, "1 doku")) << r.output;
    EXPECT_TRUE(has(r, "0-4 (5 kare, 4 fps")) << r.output;
    EXPECT_TRUE(has(r, "Yazan     : PhotonEngine ")) << r.output;
}

TEST_F(Cli, PackKeepsEveryRenderFlag) {
    writeProject("sahne.photon");
    ProcessResult r = render({"sahne.photon", "--caustics", "--tonemap", "agx", "--clamp", "10", "--seed", "5", "--filter", "gaussian",
                              "--filter-width", "2", "--sampler", "sobol", "--fnumber", "4", "--shutter-speed", "1/60", "--motion-blur",
                              "--shutter", "90", "--guiding", "--passes", "--pack", "p"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    SceneGraph g;
    ProjectData d;
    std::string err;
    ASSERT_TRUE(loadPackage("p.photonpack", g, d, &err, "acik")) << err;
    ToneMapOperator agx{};
    ASSERT_TRUE(toneMapFromId("agx", agx));
    EXPECT_EQ(d.render.value("toneMap", -1), static_cast<int>(agx));
    EXPECT_TRUE(d.render.value("caustics", false));
    EXPECT_TRUE(d.render.value("motionBlur", false));
    EXPECT_TRUE(d.render.value("pathGuiding", false));
    EXPECT_TRUE(d.render["output"].value("passes", false));
    EXPECT_FLOAT_EQ(d.render.value("clampIndirect", 0.0f), 10.0f);
    EXPECT_FLOAT_EQ(d.render.value("shutterAngle", 0.0f), 90.0f);
    EXPECT_FLOAT_EQ(d.render.value("filterWidth", 0.0f), 2.0f);
    EXPECT_EQ(d.render.value("seed", 0), 5);
    EXPECT_EQ(d.render.value("pixelFilter", ""), "gaussian");
    EXPECT_EQ(d.render.value("sampler", ""), "sobol");
    EXPECT_FLOAT_EQ(d.render["photoExposure"].value("fNumber", 0.0f), 4.0f);
    EXPECT_NEAR(d.render["photoExposure"].value("shutter", 0.0f), 1.0f / 60.0f, 1e-5f);
    EXPECT_EQ(render({"sahne.photon", "--tonemap", "yok", "--pack", "q"}).exitCode, 2);
    EXPECT_FALSE(fs::exists("q.photonpack"));
}

TEST_F(Cli, MissingFilesAndBadInputSetTheExitCode) {
    writeProject("sahne.photon");
    fs::remove("doku.png");
    ProcessResult r = render({"sahne.photon", "--pack", "eksik.photonpack"});
    EXPECT_EQ(r.exitCode, 3) << r.output; // yazıldı ama eksik
    EXPECT_TRUE(has(r, "doku.png")) << r.output;
    EXPECT_TRUE(fs::exists("eksik.photonpack"));

    std::ofstream("bozuk.photonpack") << "PK bu bir paket değil";
    EXPECT_EQ(render({"bozuk.photonpack"}).exitCode, 1);
    EXPECT_EQ(render({"sahne.photon", "--frames", "5-9"}).exitCode, 2); // animasyon 0-4
    r = render({"--cornell", "--frames", "all", "--out", "c.png"});
    EXPECT_EQ(r.exitCode, 1);
    EXPECT_TRUE(has(r, "animasyonu yok")) << r.output;
}

TEST_F(Cli, FramesCanBeSplitAndResumed) {
    writeProject("sahne.photon");
    ProcessResult r = render({"sahne.photon", "--frames", "all", "--out", "tam/k.png"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    ASSERT_EQ(render({"sahne.photon", "--frames", "0-4x2", "--out", "bol/k.png"}).exitCode, 0);
    EXPECT_FALSE(fs::exists("bol/k.0001.png"));
    const auto stamp = fs::last_write_time("bol/k.0002.png");
    std::ofstream("bol/k.0003.png"); // boş dosya: yarım kalmış sayılır, yeniden render edilir
    r = render({"sahne.photon", "--frames", "0-90", "--out", "bol/k.png", "--resume"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    EXPECT_TRUE(has(r, "3 görüntü zaten var")) << r.output;
    EXPECT_EQ(fs::last_write_time("bol/k.0002.png"), stamp);
    for (const char* f : {"k.0000.png", "k.0001.png", "k.0002.png", "k.0003.png", "k.0004.png"}) {
        ASSERT_TRUE(fs::exists(fs::path("tam") / f)) << f;
        EXPECT_EQ(bytes(fs::path("tam") / f), bytes(fs::path("bol") / f)) << f;
    }
    EXPECT_FALSE(fs::exists("tam/k.0005.png"));
    EXPECT_NE(bytes("tam/k.0000.png"), bytes("tam/k.0004.png"));
}

TEST_F(Cli, FramesBecomeAVideo) {
    writeProject("sahne.photon");
    ProcessResult r = render({"sahne.photon", "--res", "161x120", "--frames", "all", "--out", "k/a.png", "--video", "film"});
    // Kodlayıcısız makine: Linux'ta ffmpeg kurulu değil, Windows Server'da Media Foundation özelliği kapalı.
    if (r.exitCode != 0 && has(r, "ffmpeg bulunamadı") && (has(r, "bu sistemde yok") || has(r, "0xC00D5212") || !has(r, "Windows")))
        GTEST_SKIP() << r.output;
    ASSERT_EQ(r.exitCode, 0) << r.output; // tek sayılı genişlik de olur
    EXPECT_TRUE(has(r, "5 kare, 4 fps")) << r.output;
    // Kutular dosyayı boşluksuz kaplar, dizin (moov) görüntüden önce gelir ki video inerken oynasın; dizindeki ilk
    // parça adresi de gerçekten görüntü verisinin (mdat) içini gösterir.
    const std::string film = bytes("film.mp4");
    const auto number = [&](size_t at) {
        size_t v = 0;
        for (size_t i = at; i < at + 4; ++i) v = v << 8 | static_cast<unsigned char>(film[i]);
        return v;
    };
    std::string boxes;
    size_t at = 0, data = 0;
    for (size_t length = 0; at + 8 <= film.size(); at += length) {
        boxes += film.substr(at + 4, 4) + " ";
        if (film.compare(at + 4, 4, "mdat") == 0) data = at;
        length = number(at);
        ASSERT_GE(length, 8u) << boxes;
    }
    EXPECT_EQ(at, film.size()) << boxes;
    ASSERT_NE(boxes.find("moov "), std::string::npos) << boxes;
    ASSERT_NE(boxes.find("mdat "), std::string::npos) << boxes;
    EXPECT_LT(boxes.find("moov "), boxes.find("mdat ")) << boxes;
    EXPECT_NE(film.find("avc1"), std::string::npos);
    const size_t offsets = film.find("stco");
    ASSERT_NE(offsets, std::string::npos);
    EXPECT_GE(number(offsets + 12), data + 8);
    EXPECT_LT(number(offsets + 12), data + number(data));
    EXPECT_FALSE(fs::exists("film.part.mp4"));

    r = render({"k", "--video", "klasor.mp4", "--fps", "12"});
    ASSERT_EQ(r.exitCode, 0) << r.output;
    EXPECT_TRUE(has(r, "5 kare, 12 fps")) << r.output;
    EXPECT_TRUE(fs::exists("klasor.mp4"));

    // Boyutu farklı bir kare: yarım video bırakmadan hata.
    ASSERT_TRUE(saveImagePNG(Image(64, 64), "k/b.png"));
    EXPECT_EQ(render({"k", "--video", "bozuk.mp4"}).exitCode, 1);
    EXPECT_FALSE(fs::exists("bozuk.mp4"));
    EXPECT_FALSE(fs::exists("bozuk.part.mp4"));
    EXPECT_EQ(render({"sahne.photon", "--video", "x.mp4"}).exitCode, 2); // kare dizisi istenmemiş

    // Yazılamayan video yolu render'dan önce anlaşılır; olmayan klasör oluşturulur.
    std::ofstream("dosya") << "klasör değil";
    r = render({"sahne.photon", "--frames", "all", "--out", "bos/a.png", "--video", "dosya/film.mp4"});
    EXPECT_EQ(r.exitCode, 1) << r.output;
    EXPECT_FALSE(fs::exists("bos/a.0000.png"));

    // Saydam kareler siyahın üstüne biner: önceden elle bindirilmiş karelerle aynı görüntü verisi çıkar.
    fs::create_directories("saydam");
    fs::create_directories("opak");
    Image color(64, 64), alpha(64, 64), flat(64, 64);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const float a = x < 32 ? 1.0f : 0.0f;
            alpha.setPixel(x, y, Color3f(a));
            color.setPixel(x, y, Color3f(0.8f, 0.4f, 0.2f) * a);
            flat.setPixel(x, y, Color3f(0.8f, 0.4f, 0.2f) * a);
        }
    ASSERT_TRUE(saveImagePNGAlpha(color, alpha, "saydam/a.png", ToneMapOperator::Linear, 0.0f));
    ASSERT_TRUE(saveImagePNG(flat, "opak/a.png", ToneMapOperator::Linear, 0.0f));
    ASSERT_EQ(render({"saydam", "--video", "yeni/s.mp4"}).exitCode, 0);
    ASSERT_EQ(render({"opak", "--video", "yeni/o.mp4"}).exitCode, 0);
    const auto pictures = [&](const char* name) {
        const std::string all = bytes(name);
        return all.substr(all.find("mdat"));
    };
    EXPECT_EQ(pictures("yeni/s.mp4"), pictures("yeni/o.mp4"));
}

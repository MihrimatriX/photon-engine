# PhotonEngine — Mimari

Her alt sistem `src/<modül>/` altında statik bir kütüphanedir. Her hedef `src/`'yi include kökü
olarak verir: `#include "core/math/vec.h"`.

Bu sayfa ağacın bugünkü halini anlatır. Planlanan işler: [`memory-bank/01-gorevler.md`](../memory-bank/01-gorevler.md).

---

## 1. Bağlantı grafiği

```
photon_app ──► photon_ui (tema, widget, orbit kamera, dosya diyaloğu) ──► imgui, photon_core
     ├──► photon_scene ──► photon_engine ──► integrators, io, camera, samplers, lights,
     │                         │              materials, geometry, volumes (OpenVDB/NanoVDB), core
     │                         ├──► embree4 (varsa)     └──► OIDN (varsa)
     │                         
     └──► imguizmo, glfw, OpenGL
photon_render (CLI) ──► photon_scene (render: RenderDevice + RenderSession, uygulamayla aynı yol)
     └──► photon_hydra_driver (--hydra) ──► usd_ms: UsdImaging ──PlugRegistry──► hdPhoton
hdPhoton (Hydra eklentisi, paylaşımlı) ──► photon_scene, photon_engine, photon_io (statik içinde), usd_ms
photon_tests ──► photon_engine, photon_scene, photon_hydra_driver, gtest
```

## 2. Bir karenin yolculuğu (viewport)

```
 UI thread (ImGui, ~60 fps)                      Render thread (RenderController)
 ─────────────────────────                       ────────────────────────────────
 kullanıcı düzenler ──► belge (AppState):
   SceneGraph, LightDesc[], EnvironmentDesc
        │  markDocumentChanged()
        ▼
 compileIfDirty(): buildRenderScene()
   ağaç → dünya uzayına bake, zemin, ışıklar,
   ortam (HDRI + CDF), Embree/BVH
        │  setScene(shared_ptr<const Scene>) ──────► sıradaki pass yeni sahneyi alır
 her kare: setCamera / setDisplay ─────────────────► değiştiyse restart (birikim = 0)
                                                    RenderSession(Interactive).advance()
                                                      → RenderDevice::render (CPU: karolar)
                                                      tracePixel → PathTracer::Li
                                                      Film += örnek, AOV += albedo/normal/alfa
                                                    etkileşimde: 1/2–1/8 çözünürlük + OIDN(fast)
                                                    durunca: tam çözünürlük, 2^k örnekte OIDN
                                                    ton eşleme → RGBA8 → publish()
 uploadViewportFrame() ◄── fetchFrame() ◄──────────
   glTexSubImage2D → ImGui::Image
```

Kurallar:
- **UI hiçbir zaman bir pass'i beklemez.** Sahne değişince yeni, değişmez bir `Scene` kurulur ve
  `shared_ptr` ile verilir; render thread'i eskisini pass bitene kadar tutar.
- **Yerinde değişen tek şey malzeme parametreleridir** (kaydırıcı sürüklerken her karede sahne
  derlemek pahalı olurdu). Bunun için `RenderController::edit()` / `Application::editLive()`:
  mevcut pass iptal edilir (karo/satır düzeyinde, milisaniyeler), sahne kilidi alınır, değer
  yazılır, birikim yeniden başlar.
- **İptal:** `parallelFor2D` bir `atomic<bool>` alır; karolar ve satırlar başlamadan önce kontrol eder.
- **Son render** malzemeleri kopyalanmış (izole) ayrı bir sahneyle kendi iş parçacığında çalışır;
  viewport bu sırada duraklatılır.

## 2b. Cihazlar ve modlar (engine/render_device, engine/render_session)

Render iki eksende ayrılır. Hangi cihazda ("nerede") ve hangi modda ("nasıl") çalışacağı birbirinden
bağımsızdır. Yol izleme çekirdeği (`PathTracer`) her ikisinde de aynıdır.

```
             viewport        son render / turntable        photon_render (CLI)
                 │                     │                            │
                 ▼                     ▼                            ▼
          RenderSession(Interactive)   RenderSession(Final) ◄───────┘
          1 örneklik pass'ler          hedef örnek / süre / yakınsama, büyüyen partiler
                 └──────────────┬──────────────┘
                                ▼
                RenderDevice  ──  setScene() yalnız sahne değişince
                    │             render(kamera, ayarlar, hedef filmler, örnek aralığı)
     ┌──────────────┼───────────────────┬───────────────────────────┐
     ▼              ▼                   ▼                           ▼
 CpuDevice       CUDA (plan, Faz 9)   OptiX / Vulkan RT / DXR      (Realtime modu:
 Renderer +      GTX 1080 sm_61:      RT çekirdekli kartlar         kare başına 1 örnek
 Embree +        hesaplama, CWBVH     (Turing+)                     + zamansal yeniden
 iş parçacıkları                                                    kullanım + RT denoise)
```

Katmanların görevleri:
- **`RenderDevice`**: sahneyi yükler ve bir örnek aralığını hedef filmlere biriktirir.
  - `features()` hangi çıktıları desteklediğini söyler. Yeni bir GPU arka ucu ilk günden her şeyi
    desteklemeyebilir; oturum desteklenmeyen çıktıyı kapatır ve uyarır.
  - `enumerateDevices()` CPU'yu ve CUDA sürücüsüyle bulunan GPU'ları listeler. Sürücü çalışma
    zamanında yüklenir, derlemede bağımlılık yoktur.
  - Arka ucu olmayan cihaz nedeniyle birlikte "kullanılamaz" görünür. Örnek: "Pascal, sm_61; RT
    çekirdeği yok (OptiX 9, DXR 1.1+ ve RTXPT çalışmaz)".
- **`VulkanDevice`** (`engine/vulkan_device.*`, `engine/shaders/`): Vulkan 1.1 compute (megakernel ve
  4 aşamalı wavefront), `VK_KHR_ray_query` donanım RT ve `HybridDevice` (GPU + CPU). GLSL çekirdekleri
  önceden SPIR-V'e derlenir (`scripts/compile_shaders.sh`); derlemede Vulkan SDK gerekmez.
  - Malzemeler CPU ile aynı modeldir: `pathtracer_common.glsl` içindeki Disney/OpenPBR BSDF,
    `materials/disney.cpp`'nin karşılığıdır (EON difüz, F82 kenar tonu, çoklu saçılma telafisi,
    Kulla–Conty katmanları, Charlie sheen, specular ağırlığı, difüz ve speküler geçirgenlik, VNDF
    örnekleme). Enerji tabloları CPU'da bir kez kurulur ve binding 20 ile yüklenir; iki taraf aynı
    sayıları okur. `VulkanV2.DisneyLobesMatchCpu` 15 malzemede ortalamayı %2 içinde tutar (1024
    örnekte fark %0,5'in altında; eski GLSL modelinde pürüzlü metal %27 sönüktü).
  - Işıklar (`pt_lights.glsl`): HDRI alias tablosu + güneş konisi, noktaya özel ışık seçimi, ışık BVH'si ve
    dikdörtgende katı açı örneklemesi CPU ile aynıdır (tablolar `EnvironmentLight` ve `LightSampler`'dan gelir).
    `VulkanV2.LightSamplingNoiseMatchesCpu` yalnız ortalamayı değil gürültüyü de karşılaştırır.
  - Bellek ve gönderim: sahne ve kuyruklar VRAM'de (ara tamponla yüklenir), sonuç CPU önbellekli tampona
    kopyalanır. Parti ~0.1 sn'lik gönderimlere bölünür (Windows TDR sınırı ~2 sn). `Auto` ekran kartında
    wavefront'u seçer.
  - GPU'da henüz yok: IES profili, gölge yakalayıcı, cam içi ortam, dispersiyon, saç. `Scene::cpuOnlyFeature`
    bunları bulur, `deviceForScene` sahneyi uyarıyla CPU'ya yönlendirir.
- **`RenderSession`**: mod politikasını taşır: parti boyu, durma koşulları (hedef, süre,
  uyarlamalı yakınsama), çıktılar (AOV, geçişler) ve gürültü gidermeli çözüm.
  - Final modda parti boyu ölçülen hıza göre ~`batchSeconds` sürecek şekilde büyür. Karo-önce
    örnekleme 1 örneklik pass'lerden ~%7 hızlıdır. Süre sınırı aşılmaz.
  - Örnekleyici (piksel, örnek indeksi) ikilisine göre deterministiktir. 8 örneklik bir parti,
    sekiz tek örneklik pass ile bit bit aynı filmi verir; viewport ve son render aynı görüntüye
    yakınsar (`RenderDevice.BatchEqualsSinglePassesBitForBit`).
- **Sahne yükleme**: viewport, sahneyi bir sürüm sayacıyla takip eder (`setScene` ve yerinde
  malzeme düzenlemesinde artar). Kamera hareketi yeniden yükleme yapmaz. CPU'da bu bedavadır; bir
  GPU cihazında tampon kopyasını yalnız gerektiğinde yapmak anlamına gelir.

**RTXPT ile ilişkisi.** NVIDIA RTX Path Tracing'in (v1.9) kullanılabilir fikri, tek bir yol izleme
çekirdeğinin Reference ve Realtime modlarında paylaşılmasıdır; bu katman o ayrımı kurar. RTXPT
kodu doğrudan alınmaz:
- **Lisans:** NVIDIA RTX SDKs lisansı, açık kaynak değil. Kaynağın açık kaynak lisansına girmesini
  yasaklar; DLSS/NGX yalnız NVIDIA GPU'lu sistemler için lisanslıdır.
- **Platform:** Windows-only, D3D12 (Vulkan isteğe bağlı). DXR 1.1 + SM 6.6 + Resource Binding
  Tier 3 ister; varsayılan Agility SDK ile DXR 1.2 / SM 6.9.
- **Sürücü:** 595.71+ ister. Pascal'ın son sürücü dalı R580 olduğundan GTX 1080'de çalışmaz.

Alınacak fikirlerin kaynakları yayımlanmış makalelerdir: ReSTIR DI/GI, SHaRC radyans önbelleği,
ışık BVH'si + uyarlamalı NEE, ışın konileriyle MIP seçimi, opaklık mikro haritaları.

## 2c. Gerçek zamanlı mod (app/raster_view, scene/realtime_scene)

Viewport'un "Gerçek zamanlı" modu ışın izlemez: geometriyi OpenGL 3.3 ile rasterleştirir ve her
pikseli bir kez gölgelendirir (forward PBR). Amaç oyun motoru hızında **aynı** sahneyi göstermektir;
bu yüzden bütün girdiler ışın izleyicinin tanımlarından hazırlanır ve hazırlık GL'den bağımsız,
testli bir modüldedir (`scene/realtime_scene.*`, `tests/test_realtime_scene.cpp`):

| Girdi | Kaynak | Not |
|---|---|---|
| Ortam | `EnvironmentLight::evalSky` → 1024×512 equirect (dünya yönleri) | Fiziksel gökte güneş zaten ayrı; HDRI'de güneş lekesi **ayıklanır** (`extractSunFromMap`: tepe ≥ 300× ortalama ve bölge < ~3.5°) ve gölgeli yönlü ışık olur. Zemin açıkken alt yarıküre aydınlanmış zemin rengi (ρ·E/π). |
| Difüz ortam | SH9 ışınımı (Ramamoorthi–Hanrahan) | Işıkların zemine verdiği pay `uGroundExtra` ile analitik eklenir (alt yarıküre π/2·(1 − n_y)); ışık değişince harita yeniden pişmez. |
| Parlak ortam | equirect mip zinciri, `textureLod` (α → teksel açısı) + Karis'in analitik env-BRDF'i | Küp harita ve BRDF LUT yerine (F8.1'in yalın sürümü). |
| Işıklar | `packRealtimeLights`: aynı `lightEmission` (Kelvin), nokta/spot I, alan L·A·|cos|, yönlü E | Alan ışığı küre ışık yaklaşımıyla (Karis 2013: en yakın nokta + lob genişletme). Sahne merkezine verdiği ışınıma göre sıralı; en çok 16. |
| Gölgeler | 2×2 derinlik atlası (4096²), en güçlü 4 ışık | `shadowProjection`: sahne kutusu + kutunun zemine düşen gölge izi kapsanır. PCSS: 16 örnekli engelleyici araması + 32 örnekli Vogel diski; kadraj kenarında söner. Camlar ayrı atlasta, gölgeleri kısmidir (%55). |
| Temas gölgesi | en üst düzey nesnelerin (grup ise bir alt düzey) zemin izleri | eliptik Gauss; ekran uzayı AO'nun titreşimsiz karşılığı. |
| Malzeme | `MaterialLibrary::presetFromMaterial` + `DisneyMaterial::*Image()` | Taban rengi, metal, pürüzlülük, specular (F0 = 0.08·s), vernik, emisyon; albedo (sRGB doku), ORM kanalları (G pürüzlülük, B metal), normal (türevlerden kotanjant çerçevesi), kutu eşleme. |
| Ton eşleme | `buildToneLut`: viewport'un operatörü 64³ LUT (log2 shaper) | Shader'da eğri yeniden yazılmaz; sapma ≤ ~4/255. Beyaz dengesi `whiteBalanceMatrix` ile aynı. ACES 2.0 / OCIO görünümü `toneMap`'in hızlı yolundan pişer; görünüm değişince (`ocioViewGeneration`) yeniden. |

Çizim sırası (`RasterView::renderRealtime`): gölge atlası → cam derinlik atlası → arka plan (ortam ya
da düz renk) → opak yüzeyler → zemin (gölge yakalayıcıda yalnız alfa karartması) → cam (arkadan öne;
çarpımsal geçirgenlik, sonra ön çarpımlı Fresnel bindirme: F·yansıma + (1 − F)·w·kırılan ortam).
Ton eşleme piksel başına yapılır, MSAA çözümü ekran değerlerinde olur (kenarlar yumuşak).

**Bilinen sınırlar:** ekran uzayı yansıma/kırılma yok (krom kürede nesneler değil ortam görünür), IES
profilleri yalnız koni olarak, SSS/dispersiyon/kostik yok, görüntüleyiciden (imager) yalnız beyaz dengesi.

## 3. İki sahne temsili

| | `SceneGraph` (scene/) | `Scene` (engine/) |
|---|---|---|
| Kim kullanır | UI, proje dosyası, geri al | render, seçim ışınları |
| İçerik | düğüm ağacı: yerel dönüşüm, mesh (değişmez, paylaşılan), malzeme, görünürlük, uid | dünya uzayına bake edilmiş mesh'ler, ışık listesi, ortam, arka plan, BVH/Embree |
| Değişebilir mi | evet | hayır (her değişiklikte yenisi) |
| Köprü | `buildRenderScene()` (scene/document.cpp) | |

Işıklar ve ortam da belgede sade tanımlar olarak tutulur (`LightDesc`, `EnvironmentDesc`); her
derlemede `buildLights()` / `buildEnvironment()` ile değişmez render nesnelerine dönüşür.

Derleme sırasında bulunan sorunlar `Scene::warnings()`'te toplanır; uygulama bunları durum çubuğunda,
`photon_render` stderr'de gösterir. İki kaynağı var: (1) tersi olmayan dönüşümlü düğümler
(`Transform::isInvertible`, göreli hacim testi; sıfır ölçek gibi) derlenmez ve adıyla bildirilir,
gizmo böyle bir dönüşümü baştan reddeder; (2) eş düzlemli örtüşen yayıcılar
(`lights/emitter_overlap.*`: düzlem kovaları + süpürme + 2B ayırıcı eksen testi) sayılır, çünkü üst
üste binen iki ışık yüzeyi parlaklığı sessizce ikiye katlar.

### 3a. İçe aktarma (io/, scene/model_import)

FBX, glTF, Alembic, USD ve CAD yükleyicileri ortak `ImportedModel`'i doldurur (io/imported_model.h): düğüm
ağacı yerel dönüşümlerle, mesh'ler düğümün yerel uzayında, aynı kaynağı kullanan düğümler aynı
`TriangleMesh`'i paylaşır. `importModelFile` bunu `SceneGraph` grubuna çevirir; `meshes[i]`'nin sırası
`sourceIndex` olur ve proje dosyası parçaları bu sırayla eşler.

**glTF (io/gltf_loader.cpp, cgltf 1.15).** Her (düğüm, primitive) bir parça; geometri önbelleği
(primitive, düğüm) anahtarlıdır ama düğüm yalnız iskeletli ya da düğüme özel morf ağırlıklı mesh'te
anahtara girer, gerisi paylaşılır. İskelet ve morf varsayılan duruşta pişirilir (iskeletli mesh, glTF
kuralıyla, düğüm dönüşümünü yok sayıp köke birim dönüşümle konur). `EXT_mesh_gpu_instancing` örnekleri
mesh'i paylaşan çocuk düğümlerdir. Sıkıştırma okumadan önce açılır: meshopt görünümleri `view->data`'ya
(sahipliği cgltf'te, `cgltf_free` bırakır), Draco primitive'i kendi okuyucusuyla.

Malzemeler motorun Disney/OpenPBR malzemesine gider; tam geçirgen, dokusuz, opak yalıtkan `Dielectric`
olur (hacim varsa soğurma ve Abbe = 20 / dispersiyon, yoksa ince duvar + ince film). Motor dokuyu yalnız
taban rengi, pürüz/metal, normal ve opaklıkta taşır: faktör × doku çarpımı bu dördünde türetilmiş dokuya
pişirilir (taban rengi doğrusal EXR, diğerleri PNG), diğer dokulu girişler dokunun ortalamasıyla alınır
ve uyarıya yazılır. `KHR_texture_transform` mesh UV'sine uygulanır (tek UV kümesi: taban renginin);
dönüş yönü spesifikasyonun metnine ve Khronos TextureTransformTest'e uyar (README'deki GLSL'in tersi).
Işık şiddeti glTF'in sayısal değeriyle alınır; modelin merkezindeki toplam ışınım 50'yi aşarsa dosya
fotometrik birim yazmıştır (Blender W × 683) ve 683'e bölünür.

Hiyerarşiden önce kaydedilmiş projelerde glTF parçaları dünya uzayına gömülü düz bir liste olarak
eşleniyordu: bu projelerin kaynak grubunda `"layout": 2` yoktur, `ModelImportOptions::legacyFlatGltf`
ile aynı düz biçimde açılır ve `SceneNode::legacyFlatImport` yeniden kayıtta korunur.

**CAD (io/cad_loader.cpp, Open CASCADE 8.0.2).** STEP ve IGES XCAF belgesine okunur (adlar, renkler,
katmanlar, görüntü malzemeleri). Belgenin uzunluk birimi okumadan önce milimetreye sabitlenir: dosya
hangi birimde olursa olsun geometri mm gelir (CAD toleransları bu ölçeğe göredir), kök düğüm 0.001 ile
metreye çevirir. Tüm serbest şekiller tek bileşikte, paralel `BRepMesh_IncrementalMesh` ile üçgenlenir;
kiriş sapması model köşegenine göre, açı sapması mutlak (`cadTessellation`). Örnekler aynı `TShape`'i
paylaştığından her parça bir kez üçgenlenir. Normaller UV düğümlerinde gerçek yüzeyden
(`BRepLib_ToolTriangulatedShape::ComputeNormals`); yüz `REVERSED` ise ya da konum aynalıysa sarma
çevrilir.

Ağaç XCAF etiketlerinden kurulur: başvuru (örnek) → konumuyla düğüm, montaj → çocuklar, basit şekil →
parça. Parça geometrisi etiket girdisiyle önbelleğe alınır (`PartGeom`: gövdeler × görünüm grupları);
her örnek kendi `ImportedMesh` girdilerini alır, çünkü proje dosyası parçaları `sourceIndex` ile eşler ve
bu benzersiz olmalıdır. Görünüm önceliği: yüz/gövde alt şekli > örnek > parça > üst montaj; aynı görünüm
aynı malzeme nesnesidir. Montajsız, 64'ten çok serbest şekil (yüzey modelli IGES) katman × renk başına tek
mesh'e birleşir. OCCT okuyucularının ayarları süreç genelidir: yüklemeler bir mutex ile sıralanır.
Kalite `SceneNode::cadQuality` → proje dosyasında `"tessellation"`; yeniden açılış aynı kaliteyle
üçgenler (parça sırası kaliteden bağımsız). OCCT yalnız paylaşılan kitaplık olarak, değiştirilmeden
kullanılır (LGPL-2.1 + OCCT istisnası).

**Rhino (io/rhino_loader.cpp, openNURBS v9.1; io/brep_mesher.cpp).** `.3dm` `ONX_Model`'e okunur
(kısmi okumada uyarı). openNURBS statik bağlanır ve kendi `OPENNURBS_EXPORTS`'u yüzünden `ON::Begin()`
sınıf kimliklerini bağlamaya zorlamaz: `linkClassIds()` gereken her sınıfın `Cast`'ini çağırır, yoksa
okuyucu nesneleri tanımaz. Birim dosyadan (`None` → içe aktarma birimi); kök düğüm Z-yukarıyı Y-yukarıya
döndürür ve metreye ölçekler, bu yüzden `options.zUp` .3dm'ye uygulanmaz.

Geometri: B-rep, ekstrüzyon (`BrepForm`) ve tek başına yüzey openNURBS'ten bağımsız bir veri yapısına
(`io/brep_data.h`: NURBS eğri/yüzey, kenar, kırpma, döngü) çevrilir; `BrepMesher` bunu Open CASCADE'de
`BRep_Builder` ile paylaşılan kenarlı, dikişli, tekil kırpmalı bir kabuğa kurar, `BRepLib::SameParameter`
sonrası tüm modeli tek paralel `BRepMesh_IncrementalMesh` ile STEP ile aynı kaliteden üçgenler. Yüzeyin
NURBS biçimi farklı parametreli ise (dönel yüzey, `GetNurbForm` = 2) kırpma eğrileri örneklenip yeni
parametreye eşlenir. Her yüzün alanı dosyadaki render meshiyle karşılaştırılır (0.9–1.25 dışı → dosyanın
meshi; özel doku eşlemesi varsa her zaman dosyanın meshi, UV'si doğru olduğu için). OCCT'siz derlemede
yalnız render meshleri kullanılır. SubD'ler kaliteye göre 2–5 kez Catmull-Clark bölünür (en çok 4M
dörtgen), noktalar ve normaller limit yüzeyinden; doku koordinatları Rhino'nun paketli SubD UV'sinden
(yüzün paket dikdörtgeni, n-gende parça dikdörtgeni) bölmeler boyunca taşınır: openNURBS her yüzün alt
dörtgenlerini sırayla ve [kenar(i−1) ortası, köşe i, kenar(i) ortası, merkez] düzeninde ekler.

Malzeme kaynağı nesne / katman / blok ebeveyni; Rhino PBR doğrudan, klasik malzeme parlaklıktan
(Phong → GGX), yansıtıcılıktan (Fresnel'li → kaplama, değilse metal), saydamlık ve IOR'dan çevrilir;
renkler sRGB'den doğrusala. Blok örnekleri (16 düzeye kadar iç içe) geometriyi paylaşır, katman ağacı
yalnız içerikli katmanlardan kurulur. Işıklar, gömülü dokular ve kesit düzlemleri henüz okunmaz
(uyarı verilir).

### 3b. Hydra render delegesi (hydra/)

hdPhoton, OpenUSD'nin Hydra 1.0 render delegesi arayüzünü uygular; uygulama (usdview, Solaris,
`photon_render --hydra`) sahneyi UsdImaging sahne indeksinden verir, hdPhoton motorun render yolunu
(`buildRenderScene` → `RenderDevice` → `RenderSession`) çalıştırır. Çeviri içe aktarıcıyla paylaşılır
(`io/usd_convert.h`, `usdconv::Converter`): iki kol aynı sahneyi kurar ve aynı Mitsuba referanslarını
aynı eşiklerle tutar (`tests/test_hydra.cpp`).

- **Prim'ler** (`prims.*`): `Sync` yalnız kirli bitleri okur ve `SceneState`'teki kayda yazar (mesh,
  malzeme, ışık, hacim, alan; her kayıt bir sürüm numarası taşır). Mesh: topoloji, noktalar, normaller,
  UV kümeleri, `displayColor`, GeomSubset'ler, örnekleyici dönüşümleri (iç içe örnekleyiciler çarpılır).
  Örtük şekiller (sphere, cube, cylinder, cone, capsule, plane) sahne indeksinin şemalarından okunup
  içe aktarıcının üçgenleyicisine bellek içi bir UsdGeom prim'i olarak verilir.
- **Malzemeler**: Hydra'nın düz `HdMaterialNetwork2`'si bellek içi bir UsdStage'e aynı yollarla UsdShade
  olarak geri yazılır (düğüm adları malzemeye göreli gelir; giriş türleri `typeName:` girdisinden, yoksa
  Sdr'den; `colorSpace:` girdisi öznitelik meta verisine, UsdUVTexture'da `sourceColorSpace`'e). Uç
  bağlantısı `ND_*` düğümündeyse `mtlx` bağlamına, değilse evrensel bağlama konur ve içe aktarıcının
  `Converter::material`'ı çalışır. Böylece MaterialX grafikleri, doku pişirme ve OpenPBR eşlemesi tek yerde.
- **Işıklar**: Hydra parametrelerinden bellek içi bir UsdLux prim'i (dönüşüm, `inputs:*`, ShapingAPI,
  `poleAxis` varsa DomeLight_1) kurulup `Converter::light` → `importExtrasFromWorld` ile `LightDesc`'e
  çevrilir. Kubbe yoksa ortam ışığı yoktur (UsdLux kuralı), arka plan siyah.
- **Render geçişi** (`render_pass.*`): kamera Hydra'nın görünüm/izdüşüm matrislerinden geri kurulur
  (dikey FOV, en-boy, pencere kaydırması, ortografik; fStop/odak varsa ince mercek). Sahne sürümü, ayar
  sürümü, kamera, veri penceresi ya da AOV bağlaması değişince işçi iş parçacığı yeniden başlar; her
  parti (0.25 sn) renk tamponuna yazılır. Hydra tamponunda satır 0 alttadır.
- **Kilitler**: `SceneState::mutex` kayıtları, `converterMutex` paylaşılan çeviriciyi korur; BVH kilitsiz
  kurulur (ağaç kayıtlardan bağımsız, mesh ve malzemeler değişmez paylaşımlı).
- **Eklenti**: `HdPhotonRendererPlugin` global ad alanındadır (TfType adı plugInfo.json'dakiyle aynı
  olmalı). Linux'ta semboller gizli ve statik kitaplıklar `--exclude-libs` ile dışa verilmez: aynı
  süreçte başka bir Photon kopyasıyla çakışmaz. `renderer_plugin.cpp` C++17'yle ayrı nesne kitaplığında
  derlenir: USD 26.11'in `retainedDataSource.h`'si C++20'de derlenmez (DR 2237).
- **Sınırlar**: usdMtlx'in belge düzeyindeki renk uzayı (customLayerData) Hydra'dan görünmez; MeshLightAPI
  (geometri ışığı) Hydra'da desteklenmez; hacim parametreleri (yoğunluk ölçeği, albedo, g) varsayılandır
  (USD'de standart hacim malzemesi yok); DomeLight_1 `poleAxis = scene` Y-yukarı varsayar; Hydra'da
  sahnenin `metersPerUnit`/`upAxis`'i uygulanmaz (Hydra kuralı: uygulama sahne birimini verir).

## 4. Geri al

`UndoStack<DocSnapshot>`: her düzenlemeden önce belgenin tam kopyası (ağaç + ışıklar + ortam).
Geometri değişmez olduğu için paylaşılır; yalnız malzemeler ve dönüşümler kopyalanır. Kaydırıcı
sürüklemeleri tek adımda birleşir (`undoPoint`).

### 4a. Varyasyonlar (scene/look.*, app/looks.cpp)

KeyShot'taki Studio / Material Variation / Model Set'in karşılığı. `Look` sahnenin seçilen kısımlarının
anlık kaydıdır: parça malzemeleri, parça görünürlüğü, kamera (uygulamanın JSON'u), ortam + ışıklar
(`parts` bit maskesi). Düğümler `uid` ile eşlenir; sonradan silinen parça atlanıp sayılır, sonradan
eklenen olduğu gibi kalır. Malzemeler hem kaydederken hem uygularken derin kopyalanır (`cloneMaterial`,
aynı kaynağı paylaşanlar kopyada da paylaşır), böylece sahnedeki düzenleme kayıtlı varyasyonu bozmaz.
Uygulama tek geri al adımıdır. Proje dosyasında `"looks"` alanı malzemelere dizinle, düğümlere
`linkUid` ile bağlanır ve yüklerken yeni uid'lere çevrilir; varyasyonsuz projede alan yazılmaz.

Toplu render bir kuyruktur (`AppState::lookBatch`, her karede `tickLookBatch`). Her adımda UI thread'inde:
sahnenin o kısımları kopyasız kaydedilir (`captureLook(..., false)`), varyasyon kopyasız uygulanır,
`startFinalRender` yalıtılmış render sahnesini kurar (malzemeler orada kopyalanır), ardından kayıt birebir
geri yüklenir. Render thread'i yalnız kendi sahnesini görür; kullanıcının sahnesi değişmez. Dosya adları
`lookOutputPaths`: `urun.png` → `urun_<ad>.png`, geçersiz karakterler `_`, aynı adlar `_2`. Bir adım
başarısız olursa kuyruk durur.

### 4b. Etiketler (materials/label.*, materials/labeled_material.*, app/labels.cpp)

KeyShot'taki Labels'ın karşılığı. `Label` malzemenin içinde (`Material::labels()`) parçanın **nesne
uzayında** saklanır: merkez, normal, yukarı, genişlik (yükseklik görüntünün en-boyundan), döndürme,
derinlik, aynalama, iki yüz, opaklık ve etiket yüzeyinin pürüzlülük / metalik / yansıması. Malzemeyle
birlikte kopyalandığı için geri al, varyasyonlar ve proje dosyası (`"labels"`, görüntü yolu PathMap'ten)
ayrıca bir şey yapmaz. Malzeme yeni bir nesneyle değiştirildiğinde (cam düzenleme, tür değişimi,
kütüphaneden bırakma, yapıştırma) etiketler parçada kalır.

Render: `SceneGraph::compileNode` etiketli malzemeyi düğüm başına bir `LabeledMaterial`'a sarar (alttaki
malzeme + dünya uzayına taşınmış izdüşümler; eksenler kovaryant, `M⁻ᵀ`). `Scene::intersect` her
isabette `Material::resolveAt`'i çağırır (yalnız sahnede etiket varsa): nokta etiketin kutusunda, derinlik
aralığında ve (iki yüzlü değilse) etikete dönük yüzdeyse kapsama = opaklık × alfa. Kısmi kapsamada seçim
noktanın karmasıyla rastgeledir; beklenen değer "over" karışımıdır (PBRT-v4 MixMaterial yolu), aynı nokta
NEE, BSDF ve gölge ışınlarında aynı seçimi verir. Seçilen etiket `si.uv`'yi kendi görüntü koordinatıyla
değiştirir ve Disney yüzeyi döner. Böylece integratör tek bir BSDF görür: alttaki camın delta lobları,
ortam takibi ve geçirgen gölgeleri etiketin dışında aynen kalır. Görüntü sRGB 8 bit mipmap'li; saydam
piksellerin rengi komşulardan doldurulur ki çift doğrusal okuma kenarda koyu hale bırakmasın.

Sınırlar: GPU (Vulkan) ve gerçek zamanlı mod etiket çizmez; `deviceForScene` etiketli sahneyi CPU'ya
yönlendirir ve nedeni viewport'ta yazar. İzdüşüm yalnız düzlemsel.

Arayüz: Malzeme sekmesinde "Malzeme / Etiketler" alt sekmesi; viewport'a görüntü bırakmak "etiket mi,
taban rengi dokusu mu?" menüsünü açar; yerleştirme kipinde tıklanan nokta ve yüzey normali parçanın ters
dünya dönüşümüyle nesne uzayına çevrilir, görüntünün üstü kameranın yukarısına bakar.

### 4c. Malzeme şablonları (scene/material_template.*, app/material_templates.cpp)

KeyShot'taki Material Templates'in karşılığı. `MaterialTemplate` sıralı kurallardır; kural bir desen
(virgül, `|` ya da `;` ile seçenekler, `*` her parça), bir alan (parça adı / kaynak malzeme adı / ikisi ve
üst gruplar), bir eşleşme kipi (kelime, içerir, tam, ile başlar), bir kütüphane malzemesi ve "rengi koru"dur.
İlk eşleşen kural kazanır.

Renk alanı (`"field":"color"`): desen `#RRGGBB`'dir ve parçanın kaynak rengiyle CIELAB ΔE uzaklığı
kuralın toleransından (`"tolerance"`, varsayılan 10) küçükse eşleşir. `learnTemplate` sahnedeki
atamalardan şablon üretir: aynı kütüphane malzemesini paylaşan parçalar bir gruptur; aday kurallar
sırayla denenir (kaynak malzeme adı, kaynak rengi, ortak ad kökü, tam ad) ve bir aday yalnız tam o
grubu seçiyorsa kabul edilir. Kural bulunamayan gruplar sayılıp bildirilir.

Adlar karşılaştırmadan önce katlanır (`foldName`): ASCII küçük harf, Türkçe ve Latin-1 aksanları ASCII
tabanına (ı/İ→i, ş→s, ß→ss), ayraçlar tek boşluğa. Kelime kipinde ad `nameTokens` ile bölünür: ayraçlar,
harf ↔ rakam ve küçük → BÜYÜK geçişleri (BÜYÜK harf dizileri, yani kısaltmalar, bölünmez). Desen
kelimeleri bitişik ve bütün olarak aranır; yalnız son kelime yaygın bir ek alabilir (`s, es, lar, ler,
i, u, si, su, lari, leri, nin, nun`), böylece "Camlar", "vidaları" yakalanır, "Camera" yakalanmaz. Kurallar
bir kez derlenir, adlar bir kez hazırlanır ve grup adları ağaç yürüyüşünde düğüm başına önbelleklenir.

Adlar: parçanın adı, üst grupları (en yakından uygulama köküne kadar; içe aktarılan dosyanın kökü, yani
`sourcePath`'li grup ve sahne kökü katılmaz) ve `SceneNode::sourceMaterial`. Bu son alanı yükleyiciler
doldurur (`ImportedMesh::materialName`): glTF / FBX / USD malzeme adı, Alembic yüz kümesi, OBJ `usemtl`,
CAD'de XCAF malzeme adı ya da renk (`#RRGGBB`), Rhino'da malzeme adı ya da nesne rengi. Projeyle
(`"srcMaterial"`) ve `cloneTree` ile taşınır. OBJ parçaları artık dosyadaki şekil adını alır (birden çok
malzemeli şekilde "şekil · malzeme").

Uygulama tek geri al adımıdır. Aynı kurala düşen parçalar tek bir malzeme nesnesini paylaşır (birini
düzenlemek hepsini değiştirir); "rengi koru"da anahtar (kural, renk, renk dokusu) olur ve renk
`presetFromMaterial` ile okunur (doku eşlemesiyle birlikte). Cam hedeflerde ve cam kaynaklarda renk
korunmaz. Parçanın etiketleri yeni malzemeye taşınır (eski malzeme başına bir etiketli kopya).
Kütüphanede bulunmayan malzeme kimlikleri raporlanır, o kuralın parçaları değişmez.

Şablonlar JSON'dur: hazırlar `assets/material_templates/` (salt okunur, "Çoğalt" düzenlenebilir kopya
açar), kullanıcınınkiler `<kullanıcı klasörü>/material_templates/<id>.json` (geçici dosya + yeniden
adlandırma ile yazılır). İçe aktarma tercihi (`ImportPrefs::materialTemplate`) seçilmişse şablon her
içe aktarımda model sahneye eklenmeden uygulanır; canlı bağlantı güncellemelerinde uygulanmaz.

### 4d. Patlatılmış görünüm (scene/explode.*, app/explode.cpp)

Montajın parçalarını ayırır (CAD ürün sunumu, montaj talimatı). Ayar montaj grubundadır
(`SceneNode::explode`: açıklık 0–1, uzaklık katı, yön merkezden / X / Y / Z, seviye, gövde yerinde,
zemin sabit). Uygulamak hareket eden her düğümün `localTransform`'una ebeveyn uzayında bir öteleme ekler
ve bunu `SceneNode::explodeOffset`'te tutar. Böylece render, seçim, gizmo, GPU ve gerçek zamanlı modlar
ayrı bir yol bilmeden patlatılmış hali görür. Öteleme her zaman geri çıkarılabildiği için birleşik konum
kaybolmaz: kullanıcının patlatılmış parçayı taşıması da birleşik konuma işlenir.

Her uygulamada önce alt ağaçtaki ötelemeler çıkarılır, kutular birleşik halde bir kez ölçülür (mesh'in
yerel kutusu dünya dönüşümüyle; gizli düğümler dahil ki gizlemek sonucu değiştirmesin). Her birimin
toplam dünya kayması `D = v · (1 + 0,2 · boyut / |v|) · uzaklık · açıklık`; `v` birimin merkezinin patlatma
merkezine uzaklığı (eksen kipinde yalnız o bileşeni), boyut montajın kutu köşegeni. Orantılı kısım üst
üste dizilen parçaları birbirinden ayırır; sabit kısım (`kExplodeGap`) gövdeye yakın ince parçaların
(ön cam, kapak) da görünür biçimde ayrılmasını sağlar. Merkeze boyutun %1'inden yakın birim kımıldamaz
(CAD'deki kayan nokta farkları rastgele yöne itmesin). Patlatma merkezi en büyük birimin (gövde) merkezidir ve o birim kımıldamaz; kapalıysa
montajın kutusunun merkezi. Seviyeler: doğrudan çocuklar (alt montajlar tek parça), kendi geometrisi olan
her düğüm, ya da kademeli (her grup çocuklarını kendi merkezinden açar, kaymalar atadan çocuğa birikir).
Düğümün kendi ötelemesi `D − en yakın birim atasının D'si`dir, ebeveynin doğrusal kısmının tersiyle
ebeveyn uzayına çevrilir (ölçekli / döndürülmüş dosya kökleri). "Zemin sabit" tüm birimlere aynı dikey
kaymayı ekler ki montajın en alt noktası yerinde kalsın; otomatik zemin her derlemede sahnenin altına
konduğu için aksi halde zemin iner ve kadraj kayar.

Bir patlatma kökü alt ağacının sahibidir: uygulanınca iç içe kökler kapanır. Arayüzde hedef montaj
seçimden bulunur (`explodeTargetFor`): patlatılmış en üst ata, yoksa seçimin kendisi ya da tek çocuklu
sarmalayıcıların altındaki ilk montaj (dosya kökü → üst montaj), yoksa en yakın montaj atası. Proje
dosyasında `"explode"` (yalnız açıklık > 0 iken) ve `"explodeOffset"`; `"xf"` ötelemeyi içerir.

Animasyon: sahnenin malzemeleriyle birlikte özel bir kopyası (`cloneTree(…, true)`) render iş
parçacığına verilir; her karede kopyada açıklık değişir (smoothstep, aç / kapat / aç ve kapat), render
sahnesi `buildRenderScene` ile yeniden kurulur (ortam önbelleği kilitli, paylaşılır), cihaza tam sahne
olarak verilir ve kare PNG yazılır. İsteğe bağlı olarak zaman çizelgesindeki kamera izi de oynar.
Kareler bitince `core/io/video_mp4.*` aynı klasöre `video.mp4` yazar (kamera animasyonu, turntable ve
`photon_render --video` ile ortak): Windows'ta Media Foundation (DLL çalışırken yüklenir), yoksa ffmpeg.

## 5. Işık taşıma (integrators/path_tracer.cpp)

Tek bir `PathTracer::Li` döngüsü; her yineleme bir doğru parçası + bir yüzey köşesidir.

```
 kesişim ─► (kameraya görünmez ışık? içinden geç)
   │
   ├─ sahnede VDB hacmi varsa: [0, t_yüzey] aralığında delta izleme (VolumeSet::sample);
   │     yol boyunca hacim emisyonu eklenir; çarpışma olduysa hacim köşesi: NEE (oran izlemeli
   │     gölge) + HG faz MIS'i, throughput ×= albedo, 'continue' (sekme sayılır)
   ├─ ortam yığınının tepesinde bir Medium varsa: Beer–Lambert / serbest uçuş
   │     saçılma olduysa ─► HG faz yönü, 'continue' (sekme sayılmaz)
   ├─ ıskaladı: arka plan / ortam (+ güneş konisi), MIS
   ├─ gölge yakalayıcı + kamera ışını: arka plan × görünen ışık oranı, dur
   ├─ yayıcı: MIS (önceki köşenin LightPicker'ı + Light::pdfLiHit, O(1))
   ├─ ilk dispersiyonlu yüzey: λ seç, throughput ×= w(λ)/pdf
   ├─ yuvarlatılmış kenar: gölgelendirme normali komşu yüzeylerle harmanlanır
   ├─ NEE (delta değilse): LightPicker.build(p, n) → ışık seç → sampleLi → gölge
   │     (ince duvarlı camda renkli geçirgenlik) → f·Li·|cos|/pdf × MIS
   └─ BSDF: Material::sampleFull →
         subsurface  → rastgele yürüyüş, çıkışta beyaz Lambert köşesi (NEE dahil)
         passThrough → ince duvar: MIS durumu korunur, sekme sayılmaz
         normal      → throughput, hacim sınırıysa ortam yığınına gir/çık, Rus ruleti
```

- **Malzeme sözleşmesi** (`materials/material.h`): `sampleFull` → `BSDFSample {wi, f, pdf, delta,
  subsurface, passThrough, weight}`; `isVolumeBoundary`/`interiorMedium` (hacim), `isDispersive`,
  `subsurfaceCoeffs`, `transmitsShadows`/`shadowTransmittance`, `roundEdgeRadius`.
- **Ortamlar:** `Medium {σa, σs, g}` homojen. Renkli σt'de kanal throughput'a orantılı seçilir,
  pdf kanalların karışımıdır (spektral MIS, PBRT-v4 §14.2). İçeride NEE yapılmaz: ışıklar kırıcı
  sınırın dışındadır; saçılmadan sonra bulunan yayım tam ağırlık alır.
- **Heterojen hacimler** (`volumes/`): `.vdb` okuması OpenVDB ile, render NanoVDB ile (salt okunur,
  iş parçacığı güvenli; trilineer örnekleyici 8 komşuyu tek inişle bulur). `GridVolume` hacmin indis
  uzayını C³ voksellik (C = max(4, ⌈en büyük kenar / 64⌉)) hücrelere böler; her hücre trilineer
  desteğiyle birlikte en büyük yoğunluğu tutar (majorant, dosya başına önbellekli: yoğunluk ölçeği ve
  düğüm dönüşümü değişince yeniden kurulmaz). Işın hücreler arasında 3B DDA ile yürür, boş hücreler tek
  adımda geçilir. Çarpışma: delta izleme (analog); gölge: oran izleme + T < 0.1'de Rus ruleti; emisyon:
  geçici çarpışmalarda Σ ε/σ̄ (yansız), emisyonlu hücrelerde σ̄ ≥ 4/(C·voksel) tabanı. Örtüşen hacimler:
  bağımsız ilk çarpışmaların en yakını; emisyon aynı tohumla t ≤ t* için yeniden yürütülür. Parametreler
  Cycles Principled Volume anlamında (yoğunluk, albedo, g, emisyon, kara cisim T⁴). Hacim köşesinde
  ışıkların normali yoktur (sıfır normal). Doğrulama: `tests/test_volumes.cpp` (analitik geçirgenlik,
  üstel çarpışma dağılımı, emisyon integrali, Stefan–Boltzmann, beyaz fırın) ve Mitsuba 3 altın
  görüntüsü `volume_smoke` (.photon ve UsdVol). GPU cihazları hacmi henüz desteklemez:
  `deviceForScene` hacimli sahneyi CPU'ya yönlendirir ve viewport bunu not olarak gösterir.
- **SSS:** Chiang 2016 ters çevirmesi (A, d → α, σt), anizotropide benzerlik ilkesi; yürüyüş
  `randomWalkSubsurface` (en çok 256 adım, 8. adımdan sonra Rus ruleti).
- **Dispersiyon:** `core/color/spectral.*`: Wyman–Sloan–Shirley CIE eğrileri → doğrusal sRGB,
  negatifler kırpılır, kanallar beyaza normalize; λ, r+g+b'ye orantılı tablodan seçilir.
- **Işık seçimi:** `LightPicker` her köşede `Light::importance(p, n)` (kaba ışınım tahmini) ile
  %85 orantılı + %15 düzgün karışım kurar; 33'ten çok ışıkta düzgün seçime döner. Aynı dağılım
  bir sonraki isabette MIS için kullanılır.
- **Alan ışığı:** `AreaLight::sampleLi` küresel dikdörtgen (Ureña 2013); Ω < 1e-3 sr'de alan örneklemesi.
  Tek yüzlüde (yeni ışıkların varsayılanı) arkadaki alıcı ışık almaz, ışığın yüzeyi arkadan siyahtır.
- **Şekilli ışıklar** (`lights/shape_lights.*`): disk/elips (alanda düzgün), küre (alıcının gördüğü
  koni içinde katı açıda düzgün, PBRT-v4; küçük açıda Taylor dalı), tüp (açık silindir, yalnız
  alıcıya bakan yarım şerit: φ0 ± arccos(r/ρ), tüm boy). Sahneye kendi analitik şekilleriyle
  (`geometry/disk.*`, `sphere.*`, `cylinder.*`) tek yüzlü yayıcı olarak eklenir; NEE ve BSDF
  isabeti aynı yüzeyi gördüğü için MIS tutarlıdır. GPU'da aynı şekiller ikincil BVH'dedir.
- **Ortam ışığı:** luminance × sin θ dağılımından 2B CDF + isteğe bağlı güneş konisi (karışım pdf'i).
- **Pozlama:** `RenderSettings::displayEV()` = EV telafisi + `PhotoExposure::ev()` (`core/image/exposure.h`:
  EV100 = log2(N²/t) − log2(ISO/100); referans f/8, 1/125 sn, ISO 100 → 0). Ton eşleme, görüntüleyici ve
  dosya kaydı yalnız bunu okur; birikim sıfırlanmaz. Animasyonda hareket bulanıklığı süresi
  `shutterFraction(fps)`'ten gelir.
- **Delta yüzeyler** (`Material::isDelta()`): ayna ve pürüzsüz camda NEE yapılmaz.
- **Rus ruleti:** 3. sekmeden sonra, throughput'un en büyük bileşeni × yolun geçtiği kırılmaların η²
  çarpımına göre (`Material::refractiveIndex`; PBRT-v4 `etaScale`). Radyans ölçeklemesi (1/η²) camdan
  çıkınca geri geldiği için yolun gerçek katkısını göstermez; çarpansız rulette cam içi yollar (kostikler)
  gereksiz ölüyordu. Denenip alınmayanlar (kostikli Cornell, verim = 1/(relMSE·süre), taban 4.2): yalnız η²
  6.5 (seçilen), + %95 üst sınır 6.0, başlangıç 1. sekme 6.6 / 5. sekme 6.2 / 8. sekme 7.3 (kazanç sahneye
  bağlı ve sığ sahnelerde süre kaybı; 3 kaldı). GPU çekirdeklerinde henüz yok. **Parlama sınırı** (isteğe bağlı) yalnız
  ikinci ve sonraki delta-olmayan köşeden bulunan ışığa uygulanır.
- **Kostik foton haritası** (`integrators/caustics.*`, `shaders/caustics.comp`, `shaders/pt_caustics.glsl`; yalnız GPU,
  `RenderSettings::caustics`): her örnekten önce ışıklardan kırıcı ve yansıtıcı cisimlerin kutularına foton atılır,
  cisimden çıkıp ilk değdikleri mat yüzeye yazılır; yol izleyici yakındakileri toplar, yarıçap örnekle küçülür.
  Çift sayım olmaz: "yüzey → kostik cisimler (≥ 1) → ışık" diye biten yol yalnız fotonlarındır, yol izleyici o
  zincirde ışığa isabeti ve cisim üstündeki ışık örneğini saymaz. İnce duvarlı cam fotonu yalnız düz geçirir, ışığı
  yansıtınca zincir başa döner. Işık kutunun içindeyse (fanustaki ampul, vitrindeki panel) kutu yüzeyindeki nokta
  giriş değil çıkış sayılır ve foton ışıktan başlar: dışbükey kutuda ışının tek çıkışı vardır, ağırlık aynıdır. CPU'da karşılığı yok: ayar yok sayılır, yol izleme aynı ortalamaya gürültüyle gider.
- **Örnekleyici** (`samplers/`): Owen karıştırmalı Sobol (Burley 2020), Sobol'ün ilk iki boyutu her
  boyut çiftinde yeniden kullanılır (dolgu). İki örnekleme deseni (`RenderSettings::samplingPattern`):
  - `Sobol` (`sobol_sampler.*`): tohum = karma(piksel, boyut). Pikseller bağımsızdır, hata beyaz gürültüdür.
  - `BlueNoise` (`blue_noise_sampler.*`, varsayılan; Ahmed & Wonka 2020, pbrt-v4 ZSobol ve Cycles
    "Blue-Noise" ile aynı fikir): bütün görüntü tek diziyi paylaşır, indeks = `Morton(x, y) << k | örnek`,
    tohum pikselden bağımsızdır. İndeks boyut başına Owen karıştırılır (her bit üstündeki bitlere göre
    çevrilir): hizalı bloklar hizalı kalır, yani tek pikselin 2^k örneği de 2×2, 4×4, ... piksel
    blokları da birlikte ağdır. Komşu piksellerin hataları birbirini götürür, hata yüksek frekanslara
    gider. Maliyeti `Sobol` ile aynıdır (aynı üç karma).
  - Dizi uzatılamadığı için bütçe (2^k) mod politikasıdır (`RenderSession::begin`): örnek sayısı belli
    son render'da hedef kadar; etkileşimli modda 1 (ilk örnek mavi gürültülü, sonrası piksel başına
    Owen-Sobol); süre sınırlı ve uyarlamalı son render'da `Sobol`. GPU çekirdekleri kendi
    örnekleyicisini kullanır.
  - Tohum (`RenderSettings::seed`, F5.16): desen tabanına altın oranla katılır; 0 önceki görüntüyü
    bit bit verir. Animasyon, turntable ve patlatma kareleri kare numarasını tohum yapar (yoksa gürültü
    kareler arasında sabit durur ve "kirli cam" gibi görünür); CLI'da `--seed N`. GPU çekirdekleri
    tohumu henüz okumaz.
  - Ölçüm (`bench/scenes/showcase.photon`, 640×360, 2048 örnek referans, firefly'lar %99.5'te
    kırpılmış): piksel başına hata aynı (oran 0.99–1.03); 5×5 kutuyla süzülmüş (düşük frekanslı)
    relMSE 1 / 4 / 16 örnekte 0.83 / 0.89 / 0.92; OIDN sonrası relMSE 0.87 / 1.04 / 0.99. Tek boyutlu
    integrandda (test) düşük frekans enerjisi 0.27–0.46. Kazanç en çok 1 örnekte (viewport) ve az
    boyutlu ışık taşımada; çok sekmeli yollarda boyut arttıkça azalır.
  - Tohumlar karodan ve iş parçacığından bağımsızdır: görüntü iş parçacığı sayısına ve karo boyutuna
    göre bit bit aynıdır (`RenderDeterminism.ImageIsIndependentOfThreadCountAndTileSize`).

## 5b. Malzeme modeli (materials/)

- `DisneyMaterial`: Burley difüz, VNDF örneklemeli anizotrop GGX, sheen, vernik, ince yüzey geçirgenliği,
  SSS lobu, **F82 kenar tonu** ve **ince film** (`fresnel.h`: karmaşık Fresnel, Gulbrandsen, Airy),
  **Turquin 2019 çoklu saçılma telafisi** (`microfacet.cpp`: 32×32 E(μ, α) tablosu), **pullar**
  (3B Voronoi hücreleri; pulda taban yerine dar GGX lobu).
- `Dielectric`: delta/pürüzlü cam (PBRT-v4 DielectricBxDF), iç ortam (soğurma + saçılma), Abbe
  dispersiyonu, ince duvar (+ film).
- **Kir ve kenar aşınması** (`pbr_maps.h` `SurfaceDirt`, CPU ve GPU): malzemenin üstünde opak bir katman. Komşuluk
  isabet noktasından atılan kısa ışınlarla ölçülür (kir içbükey, aşınma dışbükey yerde), isteğe bağlı maske dokusuyla
  çarpılır ve isabet başına ağırlığı kadar olasılıkla seçilir; pişirme ve UV gerekmez.
- Parametreler `MaterialPreset` ile taşınır; preset dosyaları ve proje dosyası aynı JSON anahtarlarını
  kullanır (`presetAdvancedToJson/FromJson`), küçük resim önbelleği `presetSignature` ile anahtarlanır.
- Hazır kütüphane (`assets/materials/`): iki haneli adlar (`10_…`) elle yazılmış, `<n>g_…` / `<n>h_…`
  `scripts/gen_material_library.py`'nin ürettiği dokusuz malzemelerdir (renkler sRGB'den doğrusala,
  metallerde ölçülmüş F0, kenar tonu F0'ın %60 beyaza kaydırılmışı; kimlik çakışırsa betik durur).
  `MaterialPreset::tags` İngilizce arama sözcükleridir. `presetMatchesSearch` ad, kategori, kimlik ve
  etiketleri `foldName` ile (Türkçe/Latin aksan, büyük/küçük harf; malzeme şablonlarıyla aynı katlama)
  katlar, sorgudaki her sözcüğün herhangi bir yerde geçmesini ister (sıra serbest). Favoriler
  kullanıcı tercihlerinde kimlik listesidir (`AppState::favoriteMaterials`). Kart küçük resimleri
  `libraryThumbnailPreset`'ten geçer: renkli camın soğurma mesafesi (gerçek kalınlık, mm–cm) 2 birim
  çaplı önizleme küresinin çapına eşlenir, yoksa küre siyaha döner; seçili malzemenin önizlemesi ve
  render gerçek değerleri kullanır.
- **MaterialX düğüm grafikleri** (`io/mtlx_graph.*`, `io/mtlx_library.*`): malzeme girişine bağlı ağ
  doğrudan "dosya + UV dönüşümü" değilse küçük bir IR'ye kurulur. Düğümler MaterialX standart
  kütüphanesinin "temel" (genglsl'de kaynak kodlu) düğümleridir; alt grafikle tanımlı olanlar
  (place2d, tiledimage, colorcorrect, switch, ...) kütüphanenin kendi `nodegraph`'ından açılır, sabit
  koşullu dallar kurulurken katlanır. Grafik sabite ya da doğrusal EXR dokuya pişirilir: tüm görüntüler
  ortak bir afin UV zinciri kullanıyorsa doku uzayında (kaynak çözünürlüğü, döşeme malzemenin UV'sine
  geçer), değilse ağ UV'sinde. Konum/normal isteyen düğümler pişirilmez (uyarı adı verir).
- **`.mtlx` okuyucusu** (`io/mtlx_loader.*`; OpenUSD gerekmez, uygulama her derlemede bunu kullanır): MaterialX'in
  belge modeli yalnız ayrıştırma içindir, bağlantılar `Reader::follow` ile grafik giriş/çıkışlarından izlenir.
  Her yüzey girişi önce 1×1 görüntülerle bir *yoklama* grafiğine kurulur. `mtlx::linearMap` ağı "değer = A · kaynak
  + b" olarak çözebilirse (`Surface::direct`) özgün dosya ve motorun ayarları (kanal, aralık, ters, çarpan, AO,
  normal yönü) yazılır; çözemezse ağ gerçek görüntülerle kurulup pişirilir (`Surface::bake`; UDIM'de karo başına).
  UV zinciri de aynı `linearMap`'le bulunur, `placementOf` onu tekrar + döndürme + kaydırmaya çevirir; haritaların
  dönüşümleri farklıysa malzemeye özdeş dönüşüm yazılır ve her ağ kendi UV'siyle pişer. Motor normali dokuyla
  döndürür, MaterialX döndürmez: dışa aktarıcının yazdığı telafi tanınır, dış dosyada normal ters çevrilip pişer.
  Dokulu vernik rengi, vernik çarpanıyla taban rengine geçer. Eksik dokuda girişin varsayılanı kullanılır.
  Dosyayı MaterialX'in kendisi açmaz (Windows'ta yolu ANSI sayar): `pathFromUtf8` ile okunup dizgiden ayrıştırılır.
  Pişmiş doku önbelleğe grafiğin yapısal özetiyle girer (`Graph::hash`; görüntü anahtarı dosya +
  renk uzayı + değişiklik zamanı): yeniden açılışta yalnız plan ve 128² ortalama hesaplanır.
- **Malzeme düğüm grafiği** (`scene/material_graph*.{h,cpp}`, arayüz `app/ui_material_graph.cpp`, F4.42): render motoru
  grafiği görmez. `MaterialGraph` yukarıdaki IR'ye derlenir (kendi desen ve renk işlevleri `Op::Function`,
  `io/graph_functions.*`), sonuç doku yuvalarına pişer; CPU, GPU ve gerçek zamanlı görünüm sıradan doku okur.
  Alan bir karodur ([0, 1]² UV) ve desenler dikişsizdir. Yuvaya doğrudan bağlı doku pişmez, dosyanın kendisi kullanılır.
  Grafik `DisneyMaterial::graph()` ve `MaterialPreset::graph`'ta değişmez bir nesne olarak taşınır (geri al kopya
  tutmaz); JSON'da `"graph"`, düğümlerin görüntüleri öteki dokular gibi `"maps"`te (`graph<kimlik>`). Pişen dokular
  içerik özetiyle önbelleğe yazılır; silinmişse proje açılırken yeniden pişer (`ensureGraphMaps`).
  Önizleme: `app/graph_worker.*` önce 384 piksellik taslak ve düğüm küçük resimlerini, kullanıcı durunca 1024 piksele
  kadar tam kaliteyi bellekte hesaplar; dosyaya yalnız kaydederken ve parçaya uygularken yazılır.
  Bağlanan yuvada çarpan duran ayarlar nötre alınır (`openGraphSlot`), bağ kalkınca katman kapanır (`closeGraphSlot`).
  Sınır: konum, normal ve eğrilik girdileri, 3B gürültü ve komşu piksel isteyen işlemler (bulanıklaştırma) yok.
- **Dosya bırakma** (`app/file_drag.*`, `app/ui_material_maps.cpp`, F4.43): GLFW yalnız bırakma anını bildirir ve o
  karede ImGui'nin imleci hâlâ pencerenin dışındadır; bırakılan yer bu yüzden ImGui'den okunmaz. Pencere kendi OLE
  hedefini (`IDropTarget`) kurar: sürükleme boyunca konum ve dosyalar gelir (`onFileHover`), hedef yuva önceden yanar.
  Yönetici olarak açılmış uygulamada ve öteki sistemlerde GLFW'nin olayı kullanılır, konum `glfwGetCursorPos`'tan.
  Çizilen her yuva `addMapTarget` ile yerini yazar; `processDrops` bir önceki karenin yerlerine bakar. Görev sırası:
  üstündeki yuva → addaki görev (`assignMaps`) → görüntüden normal ya da renk (`guessTextureRole`) → kullanıcıya sor.
- **Önizleme nesnesi** (`app/material_preview.*`): nesne sahnede durur; döndürürken kamera, ışıklar ve fon birlikte
  döner, böylece ağ ve BVH girdisi sürüklerken yeniden kurulmaz ve ışık bakışa göre sabit kalır. Kullanıcının modeli
  tek ağa birleşir, 2 birime sığdırılır, UV'si yoksa kutu izdüşümü alır.
- `DisneyMaterial::loadMap` aynı dosyayı kullanan malzemelere aynı `Image`'ı verir (zayıf işaretçili
  süreç önbelleği; görüntüler yüklendikten sonra değişmez).
- Normal haritası (F5.3): pertürbe edilmiş normal bakış yönünün arkasına düşerse bakışa doğru bükülür
  (`bendNormalTowardView`; siyah leke yok) ve BSDF değeri cos_bükülmüş / cos_temel ile ölçeklenir
  (`normalMapCosScale`; ışık iki normalin zıt tarafındaysa 0). Aynı düzeltme `sample`, `eval`, `pdf`,
  `evalPdf` ve `sampleFull`'da uygulanır, yoksa MIS ağırlıkları tutmaz.
- Dokulu emisyon (F7.20): `DisneyMaterial::setEmissionMap`; `emitted(si)` dokuyu UV'de okur.
  `Scene::addShape` yayıcı mesh'in her üçgeni için UV'li bir `TriangleLight` kurar: gücü 8×8 katmanlı
  doku ortalamasıdır (ışık seçici parlak üçgenleri daha sık seçer), `sampleLi` örneklenen noktadaki
  doku rengini döndürür. GPU çekirdekleri şimdilik `averageEmission()` kullanır.

## 5c. Ortam ve gök (lights/)

- `sky_model.*`: Nishita tek saçılma (Rayleigh + Mie + ozon çadır profili), 512×256 equirect; güneş
  diski ayrı döner (atmosfer geçirgenliğiyle renklenir). NOAA güneş konumu. `EnvironmentCache::sky`
  son 4 sonucu tutar.
- `EnvironmentDesc::Kind::Sky` → `buildEnvironment` gök görüntüsü + `EnvironmentLight::setSun`.
- `spot_light.*` + `ies.*`: koni düşüşü (smoothstep) ve IES LM-63 profili (simetri katlama).

## 6. Kesişim

- `EmbreeAccel` (engine/embree_accel.*): Embree 4 varsa üretim yolu. Embree yalnız t ve
  barisentrikleri verir; yüzey verisi motorun `Triangle::fillHit` koduyla hesaplanır.
- `BVH` (geometry/bvh.*): kendi 12 kovalı SAH BVH'miz; yaprak sırasında yalın üçgen dizisi, yakın
  çocuk önce, gölge ışınlarında erken çıkış. Embree yoksa ve testlerde kullanılır.

## 7. Renk hattı

Sahne doğrusal Rec.709. `Film` (toplam + sayı + parlaklık²) → `resolve()` ortalama → (OIDN) →
**görüntüleyici** (`core/image/imager.*`: renk sapması → bloom → glare → beyaz dengesi → kontrast /
doygunluk → vinyet) → pozlama (2^EV) → ton eğrisi (PBR Nötr / AgX / ACES / ...) → sRGB OETF →
titreşimli 8 bit. EXR çıktısı ton eşlenmemiş ve görüntüleyicisiz doğrusal radyanstır. Şeffaf arka
planda renk önceden çarpılmış biriktiği için PNG'ye yazarken alfaya bölünür; gölge yakalayıcıda
alfa gölgenin opaklığıdır.

Uyarlamalı örnekleme `Film::relativeError` (sqrt(var/n) / (ortalama + 0.01)) ile karar verir: son
render'da piksel başına her 8 örnekte, ilerlemeli pass'lerde 3×3 komşulukla.

### 7a. Renk yönetimi (core/color/color_management.*, OpenColorIO 2.6)

`PHOTON_HAS_OCIO` tanımlıysa (third_party/ocio bulunduysa) iki ton eşleme seçeneği OCIO'dan gelir:

| Operatör | Yapılandırma | Ekran → görünüm |
|---|---|---|
| `ACES2` | yerleşik, sabit sürüm: `ocio://cg-config-v5.0.0_aces-v2.1_ocio-v2.6` | `sRGB - Display` → `ACES 2.0 - SDR 100 nits (Rec.709)` |
| `Ocio` | `RenderSettings::ocio` (`OcioView`: config, display, view, look); config boşsa `$OCIO`, o da yoksa yerleşik | kullanıcının seçtiği; boş alan yapılandırmanın varsayılanı |

Kaynak renk uzayı her yapılandırmada aranan çalışma uzayıdır (`lin_rec709` ve eşdeğer adları, yoksa
`Config::IdentifyBuiltinColorSpace`). İşlemci `LegacyViewingPipeline` ile kurulur (look geçersiz
kılma), `getOptimizedCPUProcessor(F32)`.

İki yol:
- **Hızlı (piksel başına):** OCIO'dan pişirilmiş 97³ 3B LUT, log2 eksen (2⁻¹⁴ … 4096), dört yüzlü
  aradeğerleme (`color_detail::displayViewFast`). Viewport, küçük resimler ve gerçek zamanlı modun
  64³ LUT'u bunu kullanır. Ortalama sapma ~0.07/255; çok doygun mavide en çok ~12/255 (ACES 2'nin
  gamut sıkıştırması keskin).
- **Birebir (satır):** `toneMapRow` → `displayViewExact`, OCIO'nun kendisi (~0.5 µs/piksel). PNG/JPEG
  kayıtları bununla, satırlara bölünmüş `std::thread`'lerle (paylaşılan havuzun içinden çağrılabildiği
  için havuz kullanılmaz).

`setOcioView` süreç geneli görünümü kurar; çözülemezse hata metni döner ve `Ocio` operatörü ACES 2'ye
düşer. Her değişiklik `ocioViewGeneration`'ı artırır; render denetleyicisi ve viewport LUT'u buna bakıp
yeniden üretir. OCIO yoksa iki seçenek ACES 1 eğrisine düşer, arayüzde gizlenir.

**Doku renk uzayları.** `classifyColorSpace` adı (OCIO, MaterialX ya da USD adı: `srgb_texture`,
`acescg`/`lin_ap1`, `lin_displayp3`, `adobergb`, `ACES2065-1`, `raw`, ...) yerleşik yapılandırmanın
takma adlarıyla çözer: sRGB Rec.709 motorun kendi sRGB çözücüsünde, doğrusal Rec.709 ve veri
dönüşümsüz, diğerleri `colorSpaceToWorking` (önbellekli OCIO işlemcisi) ile çevrilir. USD
yükleyicide kaynak: özelliğin `colorSpace` meta verisi, yoksa en güçlü katmanın
`customLayerData["colorSpace"]`'i (usdMtlx MaterialX belgesinin `colorspace`'ini oraya yazar). Renk
sabitleri (`color3f` girişler) de aynı dönüşümden geçer; çevrilen dokular önbellek anahtarına
`|ocio:<ad>` ekler.

**Sınırlar:** çalışma uzayı doğrusal Rec.709 (ACEScg render uzayı yok); sRGB dışı ekranlar için PNG'ye
cICP/ICC etiketi yazılmaz; UsdLux ışık renkleri çevrilmez; `.photon` projesi OCIO yapılandırmasının yalnız yolunu
saklar (`.photonpack` dosyayı ve LUT'larını taşır).

**Başkasından gelen paket** yalnız kendi klasöründeki dosyaları açar: dışarıyı gösteren doku, HDRI ve IES yolu eksik
dosya sayılır, kaynak modele bağ açılmaz (bir Maya ya da 3ds Max dosyası o programı başlatırdı), OCIO yapılandırması
LUT'ları paketin dışından okuyamaz (`packageRootOf`, `ConfinedFiles`).

## 8. Uygulama dosyaları (src/app)

| Dosya | Sorumluluk |
|---|---|
| `application.*` | pencere, ImGui, ana döngü, kısayollar, sürükle-bırak, ekran görüntüsü modu |
| `render_controller.*` | viewport render thread'i, çözünürlük merdiveni, OIDN, yayınlama |
| `scene_ops.cpp` | belge işlemleri, geri al, proje kaydet/aç, seçim ışını |
| `final_render.cpp` | son render, turntable ve kamera animasyonu işleri |
| `raster_view.*` | GPU modları: Gerçek zamanlı (PBR, gölge atlası), Katı, Tel kafes, Normaller |
| `live_link.*` | DCC canlı bağlantı sunucusu (127.0.0.1, jeton, satır başına JSON) |
| `animation.cpp`, `camera_keys.h` | zaman çizelgesi, kamera anahtar kareleri, oynatma |
| `looks.cpp` | varyasyonlar (kaydet / uygula / sahne paneli) ve toplu render kuyruğu (§4a) |
| `labels.cpp` | etiketler: ekleme, modelde tıklayarak yerleştirme, Malzeme → Etiketler paneli, bırakma menüsü (§4b) |
| `material_templates.cpp` | malzeme şablonları penceresi (kural tablosu, canlı eşleşme önizlemesi), içe aktarırken uygulama, demo montajı (§4c) |
| `explode.cpp` | patlatılmış görünüm: hedef montaj, Nesne → Patlatılmış görünüm bölümü, açılış / kapanış animasyonu render'ı (§4d) |
| `thumbnails.*` | malzeme küreleri ve HDRI önizlemeleri (arka planda, disk önbellekli) |
| `ui_layout.cpp` | menü, panel yerleşimi, durum çubuğu, kısayollar |
| `ui_library.cpp`, `ui_viewport.cpp`, `ui_scene.cpp`, `ui_properties.cpp`, `ui_render.cpp` | paneller |
| `ui_common.*` | panel başlığı, küçük resim kartı, TRS ayrıştırma |

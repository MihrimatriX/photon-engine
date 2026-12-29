# Yapılacaklar

Nasıl okunur:
- `- [ ]` açık görev, `- [x]` bitti, `- [~]` kısmen yapıldı (notta kalan iş), `- [-]` geçersiz (başka yolla çözüldü ya da gereksizleşti).
- 2026-11-27: kutucuklar M1–M6 commit'lerine (v0.4–v0.5) göre gözden geçirildi; kanıt her maddenin notunda.
- Köşeli parantezdeki kimlikler, ör. `[engine-1]`, `02-bulgular.md`'deki ayrıntılı bulguya gider (dosya:satır ve düzeltme önerisi orada).
- **[SEN]** işaretli parçayı sen yazarsın; kodda `TODO(human)` olarak bırakılır.
- Efor tam zaman varsayımıyla verildi. Faz 0–9 toplamı ~27–36 hafta.
- Bir faz, "Kanıt" satırındaki her şey sağlanınca biter.

---

## Faz 0 — Zemin (2–3 gün)

- [x] **F0.1** Baz commit: 13 değişmiş ve 6 izlenmeyen dosya. **Kullanıcı onayı gerekli.** Commit dışında kalacaklara karar ver: `photon_ui.ini.bak`, `Testing/`, `app_stdout.txt`, `app_stderr.txt`. `[build-1]`
  - 2026-10-02: ilk baz commit. Dört dosya sonra git'ten çıkarıldı ve `.gitignore`'a eklendi.
- [x] **F0.2** vcpkg'yi düzelt. `VCPKG_ROOT=C:\vcpkg` gösteriyor ama klasör yok.
  - A: VS 18'in kendi vcpkg'si (`C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg`). `VCPKG_ROOT`'u ona çevir.
  - B: `git clone https://github.com/microsoft/vcpkg C:\vcpkg` ve ardından `bootstrap-vcpkg.bat`.
  - Hangisi seçilirse seçilsin `build-vcpkg/` ve `build/release/` temizden yapılandırılır.
- [x] **F0.3** `. .\scripts\devshell.ps1`, ardından `cmake --preset release`, `cmake --build --preset release` ve `ctest --preset release`. Hepsi yeşil olmalı. `[build-3]`
  - 2026-10-02: `testPresets` eklendi. Linux'ta (GCC 13 ve Clang 18, `fetch-release` preset'i, `-Werror`) derleme ve testler yeşil. Windows/MSVC'de çalıştırılması bekliyor (F0.2'ye bağlı).
- [x] **F0.4** Tek doğruluk kaynağını seç. Öneri: bu klasör çalışma listesi olur; `docs/ROADMAP.md` fazları özetleyen kısa bir belgeye iner, ticari maddeler eke taşınır, durum bölümü gerçeğe göre yazılır. `[build-15]` `[build-16]`
- [x] **F0.5** README, `docs/architecture.md` ve `docs/file-reference.md`'deki yanlış iddiaları düzelt: "unbiased", "work-stealing", Halton/Sobol, DirectLighting/AO integratörleri, `src/gpu`, `vcpkg install openimagedenoise`, "Metal" malzemesi. `[build-4]` `[build-5]`
- [x] **F0.6** `.gitignore`'a `!assets/models/*.obj`, `Testing/` ve `photon_ui.ini` ekle. `[build-14]` `[build-m1]` `[io-7]`
- [x] **F0.7** `PHOTON_BUILD_GPU=ON` var olmayan `src/gpu`'yu gösteriyor. Şimdilik ya kaldır ya da dizin varsa ekle. `[build-6]`
- [x] **F0.8** `memory-bank/` git'e commit edilecek mi, karar ver. Evet; ilk baz commit ile girdi.
- [x] **F0.9** Uyarılar: motor kütüphanelerinde `/W4 /WX`; üçüncü taraf kodu hariç tutulur. Bilinen iki uyarı çalışma ağacında zaten düzeltildi. `[build-11]`
  - 2026-10-02: `photon_build_flags` arayüz hedefi; üçüncü taraf include'ları `SYSTEM`. GCC/Clang'da `-Werror` varsayılan açık ve temiz. MSVC'de `PHOTON_WARNINGS_AS_ERRORS` varsayılanı **kapalı**: temiz bir `/W4` derlemesi görülünce açılacak.
- [x] **F0.10** FetchContent kullanılmayan üçüncü taraf hedeflerini de derliyor; `THIRD_PARTY.md`'deki miniz satırı yanlış. `[build-13]`
- **Öğrenme:** *Ray Tracing in One Weekend* 1. kitap (2–3 akşam) ve Scratchapixel'de kamera ışınları üretimi.

## Faz 1 — Çökme yok, görüntü doğru (2–3 hafta)

### 1a Sahiplik ve thread güvenliği

- [x] **F1.1** Render `Scene` malzemeleri sahiplenir: derleme sırasında `vector<shared_ptr<const Material>>` doldurulur. Ham `Material*` artık sahibinden uzun yaşamaz. `[io-2]` `[app-2]` `[engine-7]` `[io-m4]`
- [x] **F1.2** `EnvironmentLight` kendi `shared_ptr<const Image>`'ını tutar. Yeni HDRI kenarda kurulur ve kilit altında takas edilir; `m_state.envMap` artık yerinde değiştirilmez. `[lighting-1]` `[app-1]` `[ui-5]` `[engine-m1]` `[color-m2]` `[io-m3]`
- [x] **F1.3** (2026-12-15: `Application::applyTextureSlotAsync` kopyala-yaz klonlama, `runAsync` ile UI dışı doku çözümü ve bırakma anı `nodeUid` bağlaması; `ui_properties.cpp`, `application.cpp`, `labels.cpp`) Doku slotu:
  - değişiklik copy-on-write olur,
  - diskten okuma UI thread'inden çıkar,
  - bekleyen doku bırakma, sonra seçilen mesh'e sessizce uygulanmaz.
  
  `[app-5]` `[engine-m2]` `[app-14]`
- [x] **F1.4** Malzeme parametre düzenlemesi kilitsiz yerinde yazmak yerine kopya ve takasla yapılır. Faz 3'teki malzeme ID tablosuyla birleşir. `[engine-m2]`
- [x] **F1.5** Hiç tekrar kullanılmayan `uint64` düğüm kimliği. Kullanan yerler: undo/redo, import-undo (bugün isimle eşliyor), proje override'ları, picking. Seçim tek yerde tutulur. `[app-3]` `[io-15]`
- [x] **F1.6** glTF'de malzemesiz primitive için `nullptr` döner, OBJ yolundaki gibi. Bugün yığındaki bir nesneye sahip olmayan `shared_ptr` dönüyor. `[io-1]`
- [x] **F1.7** Şu yazımlar tam render ve turntable'ın arka plan derlemesiyle yarışıyor: `m_state.lights` (push_back/clear), SceneGraph, RenderSettings. Hepsi kilit ya da anlık görüntü arkasına alınır. `[app-12]`
- [x] **F1.8** Önizleme thread lambda'sına try/catch eklenir; karo istisnasında diğer karolar güvenle beklenir. `[core-5]`
- [x] **F1.9** ThreadPool'daki kayıp uyanma yarışı: `m_stop` ve `m_activeTasks` kilit altında yazılır. `[core-4]`

### 1b Görüntü doğruluğu

- [x] **F1.10** `Image` ikiye ayrılır: `Film` (toplam + sayı, `resolve()`) ve doku. PNG, EXR, turntable ve Export ortalamayı yazar. `[engine-1]` `[color-1]`
- [x] **F1.11** Tek raster kuralı: y=0 üstte. UV çevirmeleri kalkar; dışa aktarılan görüntü viewport ile aynı yönde olur. `[engine-2]` `[color-m1]`
- [x] **F1.12** Gamma 2.2 yerine sRGB OETF (`spectrum.h`'deki `linearToSRGB`). 8-bit'e yuvarlama ve dither eklenir. `[color-5]` `[color-8]` **[SEN]** parçalı sRGB OETF.
- [x] **F1.13** Veri dokuları doğrusal okunur:
  - `loadMap`'e `srgb` bayrağı; yalnız albedo ve emisyon sRGB'den çözülür.
  - OBJ'de V koordinatı çevrilir.
  - LDR/HDR yükleyicilerin yanlış biçim kabulü düzeltilir.
  
  `[materials-1]` `[color-2]` `[io-m2]` `[color-3]` `[color-15]`
- [x] **F1.14** Pozlama ya da ton eşleme değişimi birikimi sıfırlamaz; yalnız ekran yeniden yüklenir. `[engine-9]` `[color-4]` `[app-10]` `[ui-4]`
- [x] **F1.15** Export viewport'ta görüneni yazar, denoise durumu dahil. `[color-9]` `[app-10]`
- [x] **F1.16** UTF-8 yollar (Türkçe dosya adları): `STBI_WINDOWS_UTF8`, `u8path`, W API'li dosya diyaloğu (ya da nativefiledialog-extended), `MessageBoxW`. `[color-11]` `[color-m4]` `[io-17]` `[app-13]`
- [x] **F1.17** NaN/Inf/negatif örnekler tek yerde reddedilir. Bit-testli `finiteFloat` core'a taşınır. `[core-6]` `[color-6]` `[lighting-10]` `[build-9]`

### 1c Cam

- [x] **F1.18** `refractVec` konvansiyonu ve belgesi düzeltilir. `test_snell` el hesabıyla doğrular, `refractVec`'i çağırmaz. `[core-1]` `[materials-m1]` **[SEN]** Snell'in vektör formu (~6 satır).
- [x] **F1.19** Pürüzlü cam:
  - iç yansıma ve mikrofaset TIR,
  - Walter 2007 yarım vektörü ve Jakobiyen (eta ile),
  - pdf.
  
  `[materials-2]` `[materials-3]`
- [x] **F1.20** Radyans ölçekleme ters: cama girerken 1/η² olmalı. `[materials-4]`
- [x] **F1.21** Camda giriş/çıkış kararı geometrik normalden, kırılma çerçevesi gölgelendirme normalinden. `[materials-8]` `[geometry-m2]`
- [x] **F1.22** Negatif determinantlı (aynalı) dönüşümlerde sarma yönü ve normal tutarlılığı. `[geometry-m1]`

### 1d Küçük ama görünür

- [x] **F1.23** AO çarpanı güzellik geçişinden çıkar, varsayılanı 0. `[lighting-4]` `[engine-13]` `[build-2]`
- [x] **F1.24** Möller–Trumbore'un mutlak 1e-6 determinant eşiği kalkar. `[geometry-1]`
- [x] **F1.25** Küre tangent işareti düzelir; küreler dünya ölçeğini ve dönüşünü dikkate alır. `[geometry-9]` `[io-18]`
- [x] **F1.26** Quaternion: kullanılmıyordu, ölü kodla birlikte silindi (2026-11-06). `[core-10]` `[core-14]`
- [x] **F1.41** (2026-12-15: `Mat4f::inverse(bool* ok)` + `tryInverse` + `Transform::isInvertible`, `perspective()` OpenGL NDC `[-1, 1]` belge düzeltmesi, `project_io.cpp` ve `ui_properties.cpp` sıfır ölçek kelepçelemesi; tersi olmayan düğüm derlemede atlanır ve `Scene::warnings()`'e yazılır, eş düzlemli örtüşen yayıcılar aynı kanaldan bildirilir (`lights/emitter_overlap.*`); `Stage56.Mat4InverseSingularGuardAndProjectZeroScaleClamp`, `tests/test_scene_warnings.cpp`) Dejenere dönüşümler sessizce başarısız oluyor: ölçek alt sınırı ve `inverse()` başarı bayrağı; perspektif yorumu düzeltilir. `[core-15]`
- [x] **F1.42** (2026-12-15: `tone_mapping.h`/`image_io.h` ve tüm `saveImageEXR` çağrıları denetlendi: EV varsayılanı 0.0, tüm kullanıcı EXR kayıtları `ExrCompression::Zip`) Ton eşleme API varsayılanları ve belgeler EV anlamıyla uyumlu hale gelir; EXR sıkıştırmalı yazılır. `[color-16]`
- [x] **F1.27** GGX D, iptal hatasına dayanıklı forma geçer; roughness < 0.016'da inf üretmesin. `[materials-7]`
- [x] **F1.28** Disney F0 = 0.08·specular (`disney.cpp`, `material_library.cpp`). `[materials-9]`
- [x] **F1.29** Clearcoat enerji kazancı. Kısa vadede GTR1 ve 0.25 ağırlık ya da taban zayıflatma. `[materials-10]`
- [x] **F1.30** Alan ışığı yoğunluk slider'ı: NEE ve emissive quad aynı tek kaynaktan okur. `[lighting-2]` `[engine-m3]` `[app-m2]`
- [x] **F1.31** Son köşede MIS ağırlıklı NEE yapılıyor ama tamamlayıcı BSDF örneği izlenmiyor; enerji kaybı. `[lighting-m1]`
- [x] **F1.32** İletim lobunda NEE |cos| kullanır. Faz 5'teki `BSDFSample`'a kadar ara çözüm. `[lighting-3]` `[materials-6]`
- [x] **F1.33** nlohmann-json (MIT) elle yazılmış JSON ayrıştırıcıların yerini alır; stüdyo preset ışıkları gerçekten yüklenir. `[io-3]` `[ui-m1]`
- [x] **F1.34** Tam render:
  - boş çıktı yolu varsayılan bir dosyaya gider,
  - metin kutusuna yazılan değer kaybolmaz,
  - sonuç gösterilir.
  
  `[app-4]` `[app-m1]`
- [x] **F1.35** `RNG::uniformFloat` tam 1.0 dönebiliyor. `[core-11]`
- [x] **F1.36** GL önizleme ortam küp önbelleği aynı boyutlu ortamlar arasında yenilenmiyor. `[lighting-m2]` `[ui-6]`
- [x] **F1.37** Equirect lookup'ı kutuplarda V'yi sarıyor (zenit ile nadir karışıyor). `[lighting-m3]`
- [x] **F1.38** Seçim tıklaması bırakışta olur, basışta değil; orbit başlatmak seçimi silmez. `[app-15]` `[ui-7]`
- [x] **F1.39** CWD'ye göre yazılan dosyalar kullanıcı veri klasörüne taşınır: `photon_ui.ini`, `scene.photon`, `export.png`, `turntable_frames/`, onboarding işareti.
- [x] **F1.40** (2026-12-15: `explode.cpp`, `final_render.cpp`, `animation.cpp` ve `applyTextureSlotAsync` içindeki tüm dosya yazma/okuma dönüşleri denetlenip açık hata bildirimi eklendi) Sahte başarı mesajları ve sessiz hatalar. `[app-9]`
- **Öğrenme:** PBRT bölüm 9.3–9.5 (Snell, Fresnel, dielektrik BSDF), 5.4 (film); *Cinematic Color*; C++'ta sahiplik (`shared_ptr<const T>`, anlık görüntü).
- **Kanıt:**
  - `test_export_roundtrip`, `test_snell`, `test_texture_colorspace` (sRGB 0.5 → albedo 0.214, veri 0.502), `test_rough_glass` (içeriden yansıma > 0).
  - ASan preset'iyle betikli senaryoda çökme yok: örnek sahne → render sırasında HDRI değiştir → düğüm sil → Ctrl+Z → malzemesiz glTF içe aktar.

## Faz 2 — Ölçüm altyapısı (1–2 hafta)

- [x] **F2.1** Sahne mantığı uygulamadan `photon_scene`'e taşınır: `loadProject`, stüdyo/ışık düzeni, ortam kurulumu, örnek ve Cornell sahneleri.
- [x] **F2.2** Proje dosyası:
  - eksiksiz kaydeder: ışıklar, cam, aniso/sheen/emisyon, prosedürel ortam, görünürlük, silmeler, render ayarları;
  - glTF dokuları yeniden yüklemede kaybolmaz;
  - yazım atomik, sürüm alanı var, yollar göreli;
  - ters eğik çizgi kaçışı düzeltilir.
  
  `[io-4]` `[io-5]` `[io-6]` `[io-m1]` `[app-9]`
- [x] **F2.3** (2026-12-15: `src/engine/render_scene.cmake` ile `photon_render_scene` ayrıldı; `photon_integrators ↔ photon_engine` döngüsü kırıldı) Modül grafiği:
  - integrators → `engine/scene.h` döngüsü kırılır; render Scene integrator'ın altına iner.
  - `photon_scene` → `photon_engine` yönü ters çevrilir.
  - Her hedefin `src/`'yi PUBLIC include kökü olarak dışa vermesi kaldırılır.
  
  `[build-7]`
- [x] **F2.4** CLI argümanları `--scene --spp --res --out --seed --threads --denoise`. Çıktı PNG + EXR + `stats.json` (süre, spp, Mrays/s, bellek tepe değeri). Varsayılan derlemede açık. `[engine-15]`
- [x] **F2.5** `photon_app --smoke`: gizli pencere, örnek sahne, 16 spp, PNG yazar, 0 koduyla çıkar.
- [x] **F2.6** (2026-10-29: `test_bsdf_verification` FurnaceNeverGainsEnergy + kayıpsız malzemeler ≈ 1) `test_furnace`: her malzeme × pürüzlülük. Bugünkü clearcoat ve pürüzlü cam hatalarını yakalamalı. `[materials-14]` `[lighting-16]` `[build-10]` **[SEN]** tahminci Σ f·|cos|/pdf.
- [x] **F2.7** (2026-10-29: Bonferroni düzeltmeli, `Chi2SamplingMatchesPdf`) `test_chi2`: `sample()` ile `pdf()` 2D histogramda tutarlı.
- [x] **F2.8** (2026-11-27: referans bağımsız motordan, Mitsuba 3; `tests/test_golden_reference.cpp`, `tests/data/golden/`, üreten `bench/reference/make_golden.py`) 64×64 golden görüntüler ve relMSE eşiği.
- [x] **F2.9** (2026-12-12: `RenderDeterminism.ImageIsIndependentOfThreadCountAndTileSize`; örnekleyici tohumu karodan ve iş parçacığından bağımsız. Path guiding açıkken eğitim sırası iş parçacıklarına bağlı olduğundan kapsam dışı.) Determinizm: 1, 4 ve 8 thread ile bit bit aynı görüntü; tohumlar karo boyutuna bağlı olmaz. `[core-12]` `[engine-16]`
- [x] **F2.10** (2026-12-14: `BVHTest.*` diferansiyel kaba kuvvet, `intersectAny` ve ölçek testleri; `tests/test_bvh.cpp`) BVH testi: rastgele sahnede kaba kuvvetle karşılaştırma, `intersectAny`, ölçek durumları. `[geometry-15]`
- [x] **F2.11** (2026-12-14: `ColorTest.*` sRGB/PQ transfer, ton eşleme orta gri ve export parlaklık gidiş-dönüşü; `tests/test_color.cpp`) Renk testleri: transfer fonksiyonları, ton eşlemede orta gri, export parlaklığı. `[color-14]`
- [x] **F2.12** (2026-12-14: yerleşik `src/core/profiling/profiler.{h,cpp}` + CLI `--profile`/`--profile-json`, `ProfilerTest.*`) Profil bölgeleri: `renderSamplePass`, `BVH::intersect`, Disney sample/eval, denoise.
- [x] **F2.13** (2026-12-16: RTX 3070 satırları eklendi) `bench/scenes/` altında 5 sahne (krom küre + softbox, cam şişe, plastik ürün, pürüzlü metal, iç mekân) ve `bench/BASELINE.md` (Mrays/s, spp/s, 64 spp varyans).
- [x] **F2.14** (2026-11-27: Mitsuba 3.9 referansı, `bench/reference/` ve `bench/reference/REPORT.md`) (İsteğe bağlı) Mitsuba 3 referansı: ortak malzemelerde relMSE.
- [x] **F2.15** (2026-12-14: `docs/ROADMAP.md` sırası ve kapsamı güncellendi) Faz 3–7'nin sırasını gerçek ölçümlere göre gözden geçir.
- [~] **F2.16** (2026-12-13: Rus ruletinde η² ölçeği; kostikli Cornell'de eşit örnekte relMSE −%39, verim 1.56×; 2026-12-14: MNEE kostik çözücüsü eklendi. Kalan: Cycles kurulu ortamda yeniden ölçüm.) (2026-11-27, `bench/reference/REPORT.md`) Kostikli Cornell'de Cycles eşit örnekte %30 daha az gürültülü. Rus ruleti politikası (3. sekmeden, yalnız throughput, üst sınırsız; Mitsuba η² + %95 sınır) ve path guiding varsayılanı ölçülerek denenir. Kanıt: `efficiency.py` kostik satırında verim oranı ≥ 2.
- [x] **F2.17** (2026-11-27: gerçek tek yüzlü ışıklar, `lights/shape_lights.*`) Tek yüzlü ışık seçeneği: dikdörtgen ve disk alan ışıklarında "Çift yüzlü" anahtarı (yeni ışıklar tek yüzlü, anahtarı olmayan eski projeler çift yüzlü açılır); disk (elips), küre (yarıçaplı nokta, koni örneklemesi) ve tüp (açık silindir, görünür yarım şerit örneklemesi) ışıkları analitik şekilleriyle kesişilir, NEE pdf'i ile BSDF isabeti aynı yüzeyi görür. CPU + Vulkan (üç mod), USD (Rect/Disk/Sphere/CylinderLight birebir), proje, arayüz, gizmo, önizleme. Mitsuba referansı `shape_lights` (.photon ve .usda). Mesh yayıcılar hâlâ çift yüzlü.
- [x] **F2.18** (2026-12-14: Embree 8 ışınlı paket kesişimi `intersect8` / SIMD primary ray batching; `b6a65ae`) CPU verimi: Mitsuba 3 LLVM wavefront basit sahnelerde örnek başına ~2.5× hızlı. Sıradaki profil kalemleri: Disney lob değerlendirmesi, gölgelendirme çerçevesi, ortam CDF araması (alias tablosu), Kulla–Conty tablo okuması. SIMD wavefront kararı yol haritası Adım 3 ile birlikte.
- **Öğrenme:** PBRT bölüm 2 (Monte Carlo integrasyonu, varyans, önem örnekleme); chi-kare testinin mantığı.

## Faz 3 — Anında tepki: etkileşim ve gürültü giderme (2–3 hafta)

- [x] **F3.1** UI ile render ayrılır:
  - render kendine ait bir biriktirici kullanır,
  - ekran tamponu mikrosaniyelik bir kilitle takas edilir,
  - sahne `shared_ptr<const Scene>` ve nesil sayacıyla aktarılır.
  
  `[engine-5]` `[app-6]` `[ui-1]` `[color-m3]` `[core-m1]`
- [x] **F3.2** İptal: karo başına nesil kontrolü, Durdur düğmesi, çıkışta bekleme yok; `markDirty` sonrası bayat kare yanıp sönmez. `[engine-6]` `[core-3]` `[ui-m2]` **[SEN]** karo döngüsündeki nesil kontrolü.
- [x] **F3.3** (2026-12-14: kalıcı `ThreadPool`, merkezden dışa karo sırası, yeniden kullanılan örnekleyici/integratör; `b6a65ae`) Thread havuzu:
  - kalıcı havuz ve atomik karo sayacı,
  - `hardware_concurrency−1` işçi, karolar ortadan dışa sıralı,
  - her pass'te havuz, örnekleyici ve integratör yaratılmaz,
  - tam render her pass'te tüm görüntüyü kopyalamaz.
  
  `[core-m2]`
- [x] **F3.4** Kamera hareket ederken çözünürlük merdiveni: 1/8 → 1/4 → 1/2 → tam. Durunca viewport kendi piksel boyutunda render edilir (bugün 960 px sınırı var). `[ui-14]`
- [x] **F3.5** (2026-12-15: `RasterView::tonemapHdr`/`retonemapHdr` RGBA32F doku + GLSL 330 analitik ton eşleme/sRGB/TPDF dither gölgelendiricisi, `RenderController::setGpuTonemap`) Ton eşleme GPU'da: HDR doku + `glTexSubImage2D`; pozlama, ton eşleme, sRGB ve dither shader'da. `[color-10]`
- [x] **F3.6** AgX ve Khronos PBR Neutral eklenir; operatörler orta griye eşlenir; Narkowicz ACES fit'i yalnız seçenek olarak kalır. `[color-7]` **[SEN]** bir operatörün shader fonksiyonu.
- [x] **F3.7** BVH bir kez kurulur (`scene.cpp:52` kalkar). `[geometry-6]` `[lighting-12]` `[app-m3]` `[engine-8]`
- [x] **F3.8** (2026-12-14: `updateEnvironmentFast` ve `SceneUpdateKind` artımlı malzeme/ışık/ortam güncellemesi, BVH yeniden kurulmadan; `b6a65ae`) Malzeme ID tablosu: malzeme, ortam ya da ışık değişikliği yeniden bake gerektirmez. `[io-10]` `[app-7]`
- [x] **F3.9** OIDN 2.x:
  - resmi Windows paketi `third_party/oidn/` altına, SHA-256 doğrulamasıyla,
  - DLL'ler `photon_app.exe` yanına kopyalanır,
  - `THIRD_PARTY.md` satırı ve doğru kurulum ipucu,
  - OFF anahtarı gerçekten kapatır.
  
  `[build-8]`
- [x] **F3.10** AOV'ler `samplePixel`'de beauty ile aynı jitter'la, ilk delta olmayan köşede toplanır. OIDN cihazı önbelleğe alınır, denoise worker thread'de çalışır. Kalite: viewport'ta balanced, son render'da high. `[engine-11]`
- [x] **F3.11** OIDN yoksa düğme dürüstçe etiketlenir ya da à-trous fallback yazılır. `[engine-10]`
- [x] **F3.12** (2026-12-14: kilit-dışı karo-yerel uyarlamalı örnekleme yakınsama maskesi; `b6a65ae`) Adaptif örnekleme skip-mask'ı paralel ya da karo-yerel çalışır.
- **Öğrenme:** ilerlemeli render ve eşzamanlılık (çift tampon, nesil sayacı); OIDN belgeleri (AOV kuralları); AgX'in neden kanal başına ACES'ten iyi olduğu.
- **Kanıt:** orbit sırasında UI ≥ 60 fps; malzeme tıklamasından sonra ilk kare 50 ms'nin altında; OIDN ile 16 spp temiz.

## Faz 4 — Kolay ve şık (3 hafta)

**Kullanım**

- [x] **F4.1** İlk açılış: örnek ürün sahnesi ve gerçek bir CC0 HDRI (Poly Haven). "Örnek Sahne" boş yüklenip başarı bildirmez. `[app-8]`
- [x] **F4.2** Her içe aktarmada:
  - otomatik zemin ve kamera kadrajı (`loadSampleScene`'deki AABB/zemin kodu yeniden kullanılır),
  - sahne ölçeğine göre ışık yerleşimi,
  - metre birimi, içe aktarma birimi ve yukarı eksen seçimi.
  
  `[io-14]` `[app-8]`
- [x] **F4.3** Orbit kamera:
  - doğru yön ve adım; imlece doğru zoom; imleci izleyen pan,
  - F ile seçime odaklanma; sönümleme,
  - sahne ölçeğine göre sınırlar; theta sınırlaması.
  
  `[ui-3]` `[ui-2]` **[SEN]** imlece doğru zoom matematiği.
- [x] **F4.4** ImGuizmo: taşı/döndür/ölçekle ve ViewManipulate küpü, undo'ya bağlı. Sürüklerken path-traced görüntü de güncellenir. `[app-11]` `[io-m5]`
- [x] **F4.5** (2026-11-27: M6, `app/ui_command_palette.cpp`) Komut paleti (Ctrl+K), kısayollarıyla.
- [x] **F4.6** HDRI döndürme ve yoğunluk; arka plan aydınlatmadan ayrılır (HDRI, renk ya da şeffaf). `[lighting-13]`
- [x] **F4.7** Işık listesi: dönüşüm, renk, boyut; ışıklar sahne ağacında görünür.
- [x] **F4.8** Fiziksel kamera temeli:
  - 36×24 sensör ve sensör uyumu,
  - açıklık f/N'den hesaplanır,
  - viewport en-boy oranı çıktıyla aynı.
  
  `[engine-12]`
- [x] **F4.9** İçe aktarma, HDRI ve doku yükleme asenkron.
- [x] **F4.10** Picking BVH ile yapılır; graph üzerinde kaba kuvvet kalkar.

**Görünüm**

- [x] **F4.11** Fontlar ve metin:
  - Inter ve JetBrains Mono (OFL) ile Lucide ikon fontu (ISC), birleşik,
  - DPI ölçekleme; `/utf-8` ile doğru Türkçe; TR/EN karışımı temizlenir,
  - WIN32 alt sistemi (konsol penceresi yok); debug `fprintf`'leri kalkar.
  
  `[ui-11]` `[app-16]` `[ui-16]`
- [x] **F4.12** Tema: nötr palet, yalnız ana eylemde tek vurgu rengi, ImGui 1.92 renk yuvaları, pencere menü üçgenleri kapalı, 8 px aralık ızgarası. `[ui-12]`
- [x] **F4.13** Viewport öncelikli düzen: kaplama araç çubukları; HUD (spp, süre, ETA, Mrays/s, denoise); `BeginViewportSideBar` durum çubuğu. `[ui-10]`
- [x] **F4.14** Panel bilgi mimarisi: Render paneli görünür, Kamera her zaman en üstte değil, 7 kütüphane sekmesi taşmasın. `[ui-15]`
- [x] **F4.15** Malzeme kütüphanesi:
  - ızgara çakışması düzelir,
  - kendi motorunla render edilen 128–256 px küçük resimler, disk önbelleğiyle (bugün metaller siyah, gamma yok, renkli arka plan),
  - sürükle-bırak ve üzerine gelince önizleme.
  
  `[ui-8]` `[ui-9]`
- [x] **F4.16** Malzeme kütüphanesi JSON'u cam, IOR ve tip ifade edebilir; preset kimliğine sabitlenmiş davranış kalkar. `[io-16]`
- [x] **F4.17** (2026-12-15: `obj_loader.cpp: materialFromMtl` tam MTL → `DisneyMaterial`/`Dielectric`, PBR uzantıları, Blinn-Phong Ns → GGX, doku yuvaları (yer değiştirme dahil); aynı MTL kaydı tek malzemeyi paylaşır; `ObjLoader.FullMtlPbrTexturesAndGlass`, `ObjLoader.MtlMapsToEditableMaterials`) MTL → Disney eşlemesi; UI'da düzenlenebilir ve kaydedilir. `[io-12]`
- [x] **F4.19** (2026-12-03, yol haritası Adım 4a) CAD içe aktarma: STEP (AP203/214/242) ve IGES, Open CASCADE 8.0.2 (LGPL-2.1 + istisna, yalnız paylaşılan kitaplık, değiştirilmeden; `scripts/build_occt.{ps1,sh}` → `third_party/occt`, `PHOTON_ENABLE_CAD`). XCAF montaj ağacı, parça/örnek adları (UTF-8), örnek paylaşımı, renk önceliği yüz > örnek > parça > montaj, STEP görüntü malzemesi (Phong/PBR → Disney, saydamlık → geçirgenlik), çok gövdeli parça → gövde düğümleri, gizli parça → gizli düğüm, 64'ten çok serbest şekil → katman × renk birleştirme, birim dosyadan (mm'de okunur, kök metreye). Üçgenleme dört kalite (kiriş sapması köşegene göre + açı), normaller gerçek yüzeyden; kalite içe aktarma penceresinde ve proje dosyasında (`"tessellation"`). Kanıt: `tests/test_cad_import.cpp` (dosyalar OCCT XCAF yazıcısıyla üretilir: ağaç, örnek rengi, yüz rengi, gövdeler, kapalı ve dışa dönük katılar + hacim, kalite, inç, IGES, katman birleştirme, bozuk dosya, proje yeniden açılışı); CI'da paketlenmiş `photon_render` ile STEP duman testi. Kalanlar F4.20.
- [x] **F4.21** (2026-12-03, yol haritası Adım 4b) Rhino `.3dm` içe aktarma, openNURBS v9.1.26314.09001 (FetchContent, statik, `PHOTON_ENABLE_RHINO`; `src/io/rhino/`). Katman ağacı (gizli katman → gizli düğüm), bloklar (iç içe, geometri paylaşımı, `material_from_parent`), nesne adları, malzemeler (Rhino PBR, klasik → Disney, nesne rengi, renk/opaklık/PBR dokuları, `.3dm`'nin yanında doku arama), birim ve Z-yukarı dosyadan. NURBS/B-rep/ekstrüzyon/yüzey: openNURBS'ten bağımsız `BrepData` → `BrepMesher` (OCCT `BRep_Builder` + paralel BRepMesh, STEP ile aynı kalite); yüz alanı render meshiyle tutmazsa ya da özel doku eşlemesi varsa dosyanın meshi. SubD: kaliteye göre 2–5 Catmull-Clark bölmesi, limit yüzeyi, Rhino'nun paketli SubD UV'si. Kanıt: `tests/test_rhino_import.cpp` (dosyalar openNURBS yazıcısıyla üretilir: ağaç, bloklar, malzeme kaynakları, kapalı katılar + alan/hacim, delik, SubD kapalılık + UV yönü, inç, render meshine düşüş, bozuk dosya, proje yeniden açılışı; openNURBS'ün gerçek Rhino 7/8 örnek dosyaları); CI'da paketlenmiş `photon_render` ile 3DM duman testi. Kalanlar F4.20.
- [~] **F4.20** (2026-12-14: Rhino ışıkları Point/Directional/Spot/Rectangular/Linear, gömülü `ON_EmbeddedFile`/`ON_EmbeddedBitmap` dokular, `ON_ClippingPlaneSurface` kesit düzlemleri ve ek PBR haritaları eklendi; `RhinoImport.LightsClippingPlanesAndEmbeddedTextures`. Kalan: OCCT PMI/ticari JT-Parasolid SDK.) CAD'de kalanlar: yeniden üçgenlenen B-rep'lerde özel doku eşlemesi, STEP AP242 PMI/ölçüler, JT / Parasolid / SolidWorks yerel biçimleri (ticari SDK; karar bekliyor).
- [x] **F4.22** (2026-12-04, yol haritası Adım 4c) Varyasyonlar (KeyShot'taki Studio / Material Variation / Model Set): sahnenin parça malzemeleri, görünürlüğü, kamerası, ortamı + ışıkları adlı bir anlık kayıt olarak saklanır (`scene/look.*`, hangi kısımların dahil olduğu seçilir), tek tıkla uygulanır (geri alınabilir), proje dosyasında `"looks"` (düğümlere `linkUid`, malzemelere dizinle). Malzemeler kaydederken ve uygularken paylaşım korunarak kopyalanır. Özellikler → Varyasyonlar sekmesi, komut paleti; Render penceresinde toplu render (`app/looks.cpp`: her adımda varyasyon geçici uygulanır, yalıtılmış render sahnesi kurulur, sahne birebir geri yüklenir; dosyalar `urun_<varyasyon>.png`). Kanıt: `tests/test_looks.cpp` (kopya/paylaşım, kısım sınırı, birebir geri yükleme, silinen düğüm, proje gidiş-dönüşü, dosya adları); `--ui looks` / `--ui lookbatch` ekran görüntüleri (3 varyasyon 3 dosyaya). Kalanlar F4.23.
- [x] **F4.24** (2026-12-04, yol haritası Adım 4c) Etiketler (KeyShot Labels): logo / ürün etiketi malzemenin içinde parçanın nesne uzayında saklanır (`materials/label.*`), render derlemesi düğüm başına `LabeledMaterial` kurar, kesişimde `Material::resolveAt` noktayı etikete ya da alttaki malzemeye atar (kısmi kapsamada karma ile yansız "over", PBRT-v4 MixMaterial yolu). Her malzemenin üstüne konur (cam, krom), etiket yüzeyi Disney (pürüzlülük, metalik, yansıma), alfa + opaklık, aynalama, iki yüz, üst üste sıra. Proje dosyasında malzeme başına `"labels"`; geri al, varyasyonlar, paketleme kendiliğinden; malzeme değişince etiketler parçada kalır. Arayüz: Malzeme → Etiketler alt sekmesi, modelde tıklayarak yerleştirme (Shift: devam), viewport'a görüntü bırakınca "etiket / taban rengi" menüsü. Kanıt: `tests/test_labels.cpp` (çerçeve, kapsama sınırları, görüntü yönü + alfa + kenar dolgusu, dönüşümü izleme, üst üste + kısmi kapsamın yansızlığı, fırın testinde render = kapsama, cam tabanın etiket dışında delta kalması, derleme + düğüm taşıma, proje gidiş-dönüşü); `--ui labels` / `--ui labeldrop` ekran görüntüleri. Kalanlar F4.25.
- [x] **F4.25** (2026-12-14/15: GPU Vulkan + gerçek zamanlı modda etiketler, silindirik/küresel izdüşümler ve viewport etkileşimli taşı/boyutlandır/döndür etiket gizmosu `handleLabelGizmo` tamamlandı; `b6a65ae`, `06c4d43`) Etiketlerde kalanlar: GPU (Vulkan) ve gerçek zamanlı modda etiket, silindirik / küresel izdüşüm, viewport'ta tutamaçla sürükleyerek taşıma/boyutlandırma/döndürme.
- [x] **F4.26** (2026-12-04, yol haritası Adım 4c) Malzeme şablonları (KeyShot Material Templates): CAD montajında parça adı, üst grup adları ve kaynak dosyadaki malzeme adı (`SceneNode::sourceMaterial`, tüm yükleyicilerden; CAD/Rhino'da renk `#RRGGBB`) sıralı kurallarla kütüphane malzemelerine eşlenir (`scene/material_template.*`). Ad katlama (Türkçe/Latin aksanlar, büyük/küçük harf), kelime bölme (ayraç, harf↔rakam, camelCase), bütün kelime eşleşmesi + son kelimede yaygın ekler; içerir / tam / ile başlar kipleri; rengi koru (renk dokusuyla); aynı kurala düşenler tek malzemeyi paylaşır, etiketler taşınır, eksik malzemeler raporlanır. Hazır şablon `assets/material_templates/varsayilan.json` (23 kural, TR + EN). Arayüz: Düzen → Malzeme şablonları penceresi (kural tablosu, kural başına parça sayısı, canlı önizleme, Yeni / Çoğalt / Sil, otomatik kayıt), sahne ağacı sağ tık, komut paleti, içe aktarma penceresinde otomatik uygulama tercihi. OBJ parçaları artık dosyadaki şekil adlarını alır. Kanıt: `tests/test_material_templates.cpp` (katlama + bölme, ekler, kipler + alanlar, grup adları ve dosya kökü, uygulama + paylaşım + renk + etiket, JSON + klasör gidiş-dönüşü, hazır şablonun kütüphane kimlikleri, OBJ ad/malzeme adı + proje gidiş-dönüşü); `--ui templates` / `--ui templateresult` ekran görüntüleri (13/13 parça). Kalanlar F4.27.
- [x] **F4.27** (2026-12-15: `MaterialRule::Match::Regex`, `Field::Color` toleranslı renk eşleme (CIELAB ΔE, `tolerance`), JSON gidiş-dönüşü ve `learnTemplate` (pencerede "Sahneden öğren"); `Stage56.MaterialTemplateRegexColorAndSceneLearning`, `tests/test_material_templates.cpp`) Malzeme şablonlarında kalanlar: renk toleranslı kurallar, düzenli ifade kipi, sahnedeki atamalardan şablon üretme ("bu montajı öğren").
- [x] **F4.28** (2026-12-04, yol haritası Adım 4c) Patlatılmış görünüm (montaj açılımı): montaj grubunda ayar (`SceneNode::explode`: açıklık, uzaklık, yön merkezden / X / Y / Z, seviye alt montajlar / tüm parçalar / kademeli, gövde yerinde, zemin sabit), uygulama `localTransform`'a ebeveyn uzayında öteleme ekler ve `explodeOffset`'te tutar (render, seçim, gizmo, GPU ayrı yol bilmez; birleştirmek birebir geri döner, patlatılmış parçayı taşımak korunur). Kayma orantılı + montaj boyutuyla sabit aralık (`kExplodeGap`), ölçekli/döndürülmüş dosya kökleri dünyada doğru. Proje dosyasında `"explode"` + `"explodeOffset"`. Arayüz: Nesne → Patlatılmış görünüm bölümü (hedef montaj seçimden bulunur), sahne ağacı sağ tık, Düzen menüsü, komut paleti. Animasyon: açılış / kapanış / ikisi kare dizisi (sahnenin özel kopyası render iş parçacığında, kare başına yeniden derleme; isteğe bağlı kamera izi). Kanıt: `tests/test_explode.cpp` (10 test: merkezden + gövde sabit, eksenler, zemin, birebir geri dönüş, ebeveyn ölçek/dönüş, üç seviye + iç içe parça, kullanıcının taşıması, hedef seçimi + iç içe kök, proje + kopya, animasyon eğrisi); `--ui explode` / `--ui explodeanim` ekran görüntüleri (4 kare). Kalanlar F4.29.
- [x] **F4.29** (2026-12-15: `SceneNode::explodeStep` kademeli patlatma sırası, `collectExplodeGuides` + viewport kesikli açılım kılavuz çizgileri ve kabuksuz `ffmpeg` MP4 çıktısı; `Stage56.ExplodeStaggeredStepsGuidesAndProjectRoundTrip`) Patlatılmış görünümde kalanlar: parça başına adım sırası, viewport'ta açılım kılavuz çizgileri ve video (MP4) çıktısı.
- [x] **F4.30** (2026-12-04, yol haritası Adım 4c) Malzeme kütüphanesi büyütüldü: 61 → 248 hazır malzeme (`scripts/gen_material_library.py` ile 187 dokusuz malzeme: plastikler 33 (ABS, PC, PMMA, naylon, yumuşak dokunuş, şeffaf), metaller 35 (ölçülmüş F0 + kenar tonu; cilalı, saten, fırçalanmış, eloksal, kumlanmış, döküm, galvaniz), cam / mücevher / sıvı 24 (gerçek IOR, soğurma), boya 30 (parlak, mat, metalik, candy, bukalemun, toz boya), kumaş ve deri 20, kauçuk ve silikon 13, yarı saydam 10 (mum, yeşim, ten, çikolata, yaprak), seramik ve taş 11, ışık 11). Preset'lerde İngilizce `tags`; arama (`presetMatchesSearch`) ad + kategori + kimlik + etiketlerde Türkçe katlamalı, çok sözcüklü, sıra serbest. Favoriler: kartta sağ tık, ★ Favoriler çipi, tercihlerde saklanır. Kart küçük resminde renkli camın soğurma mesafesi küre çapına eşlenir (`libraryThumbnailPreset`; önceden elle yazılmış renkli camlar dahil hepsi siyah görünüyordu). Kanıt: `tests/test_material_library.cpp` (248 preset, kimlik tekliği, renk / pürüzlülük / metalik / IOR aralıkları, her preset'ten malzeme kurulumu, 9 kategori; arama: aksansız, büyük harf, İngilizce etiket, çok sözcük, kategori, kimlik, "abs" ≥ 10, "gem" ≥ 6; küçük resim preset'i); tüm küçük resimler başsız uygulamada pişirildi. Kalanlar F4.31.
- [x] **F4.32** (2026-12-13) Sahneye model ekleme ve ayarlama: içe aktarmada yerleşim seçeneği (zemine / yanına / özgün konum), Nesne → Boyut (gerçek ölçü yazma, birim düzeltme, 90° döndürme), birim hatası sezgisi. `scene/placement.*`, `tests/test_placement.cpp`.
- [x] **F4.33** (2026-12-13) Yüzeye oturarak taşıma (`handleSurfaceDrag`, `surfaceSnapShift`), nesne pivotu (kip + modelde seçilen özel nokta, `SceneNode::pivot`, projede `"pivot"`), kaynaktan yenile / başka dosyayla değiştir (`reimportSource`, `transferMaterialsByName`). Kanıt: `tests/test_placement.cpp` + duman testleri `--ui surfacedrag | pivot | reimport` (gerçek fare olaylarıyla, stdout'ta `SMOKE ... OK`).
- [x] **F0.11** (2026-12-13) Tek klasörden temiz kurulum: `setup.sh` / `setup.ps1` (+ `.cmd`), `run.*`, taşınabilir kullanıcı verisi (`photon-data/`, `PHOTON_USER_DIR`; `core/platform/path.*`). Linux'ta temiz bir kopyada uçtan uca denendi; **Windows betiği bu ortamda çalıştırılamadı** (ilk gerçek deneme kullanıcıda). Rhino testleri OCCT'siz atlanır.
- [x] **F4.34** (2026-12-15: `surfaceSnapAlignTransform` ile ardışık yüzey normali hizalama, `SceneFileWatcher` ile dosya değişiklik izleme ve otomatik `reimportSource`; `Stage56.SurfaceSnapAlignsToSlopedAndSideNormals`, `Stage56.SceneFileWatcherDetectsSingleModification`) Kalanlar: yüzeye otururken nesneyi yüzey normaline hizalama, dosya değişince otomatik yenileme.
- [ ] **F4.31** Kütüphanede kalanlar: dokulu CC0 malzemeler (ambientCG, Poly Haven: ahşap, kumaş dokusu, beton, deri gren) ve CC0 HDRI'ler (bu bulut ortamında ağ politikası iki siteyi de engelliyor; ağ izni verilince indirilecek ya da ayrı indirilebilir paket), kullanıcı kütüphanesi klasörü + içe aktarma (sürükle-bırak .json / .mtlx kalıcı), son kullanılanlar, etiket filtresi çipleri, malzeme karşılaştırma görünümü (iki malzeme yan yana), kütüphaneye sahneden "farklı kaydet", renkli camda parça kalınlığına göre soğurma mesafesi önerisi (aynı preset 2 m'lik kürede siyah, 3 mm'lik kapakta açık renk).
- [x] **F4.23** (2026-12-15: `LookMatrix` Kartezyen çarpım + `mergeLooks`/`expandLookMatrix`, `Look::RenderOverride` + toplu render uygulaması ve `computeLookThumbnailKey` + `.photon` kalıcılığı; `Stage56.LookMatrixCartesianAndRenderOverrideRoundTrip`) Varyasyonlarda kalanlar: varyasyon başına render ayarı (çözünürlük, örnek), küçük resim anahtarı, varyasyon tablosu (renk × model seti çarpımı).
- [x] **F4.35** (2026-12-28) Arayüz baştan: kendi başlık çubuğu (`window_frame`), logo (`ui/brand`, `scripts/gen_brand.ps1`), açılış ekranı (`splash`), başlangıç ekranı (`ui_home`), vitrin sahnesi (`showcase`), yan şeritler, 26 yönlü yön küpü (`ui_viewcube`). Kanıt: duman testleri `chrome`, `viewcube`.
- [x] **F4.36** (2026-12-28) Yerleştirme (`scene/arrange.*`, `ui_arrange`) ve doku yerleşimi (`core/math/texture_placement.h`, `geometry/uv_projection.*`, `uv_editor`). Kanıt: `test_arrange`, `test_texture_placement`; duman testleri `quickbar`, `snapdrag`, `texdrag`, `uvhandles`.
- [x] **F4.37** (2026-12-28) LightMix (`scene/light_mix.*`), çekimler ve karşılaştırma (`ui_shots`), stiller (`scene/image_styles.*`), kalite basamakları (`engine/quality_preset.h`). Kanıt: `test_light_mix`, `test_image_styles`; duman testleri `lightmix`, `shots`, `compare`, `styles`, `shotbatch`.
- [x] **F4.38** (2026-12-28) Kendi malzemeleri: `materials/pbr_maps.*` (CPU = Vulkan = gerçek zamanlı), atölye (`ui_material_studio`), doku seti tanıma (`scene/texture_set.*`), `.photonmat` (`scene/material_package.*`), MaterialX dışa aktarma (`io/mtlx_exporter`). Kanıt: `test_pbr_workflow`, `Stage4Interop.MaterialXExportKeepsPbrSettings`; duman testleri `studiomake`, `studiosave`, `texsetmake`, `mappick`.
- [x] **F4.39** (2026-12-28) Bölge render (`camera/crop_camera.h`, `camera/render_region.h`, `ui_region`), histogram ve patlama gösterimi (`core/image/histogram.*`, `ui_histogram`), diskte geçmiş (`render_history`), dörtlü karşılaştırma. Kanıt: `test_render_region` (bölge = tam karenin aynı parçası, CPU ve GPU); duman testleri `region`, `history`.
- [x] **F4.40** (2026-12-28) Kullanıcı malzemelerinde UDIM: `core/image/udim.*` (`<UDIM>` deseni tek dosya yolu gibi taşınır), `Image::fromUdim` (görüntü karoları taşır, kendi pikselleri küçük bir genel görünümdür), GPU'da karo tablosu (`pathtracer_common.glsl` `udimTile`), proje, `.photonmat`, MaterialX ve paket bütün karoları taşır. GPU'ya sığmayan setlerde en büyük dokular yarıya iner ve bunu söyler. Kanıt: `test_udim` (CPU = GPU), duman testleri `udim`, `udimrt`.
- [x] **F4.41** (2026-12-28) MaterialX içe aktarma OpenUSD'siz (`io/mtlx_loader.*`, `mtlx::linearMap`; MaterialX 1.39.5'in Core + Format'ı FetchContent ile). İçe aktarılan malzemeler kullanıcının kütüphanesine kaydedilir. Preset'te ışıma rengi taban renginden ayrıldı (`MaterialPreset::emissionColor`; önce kaydetme ve geri alma taban rengini eziyordu). Kanıt: `test_mtlx_loader` (gidiş dönüş, dış dosya kalıpları), resmî 48 örnekten 47'si okunur (kalan `simple_hair`), duman testi `mtlx`.
- [x] **F4.42** (2026-12-28) Malzeme düğüm grafiği: `scene/material_graph*` (23 düğüm, 11 hazır grafik), `io/graph_functions.*` (dikişsiz desenler), `app/ui_material_graph.cpp`, `app/graph_worker.*`. Sonuç dokuya pişer, motor değişmez; mimari `docs/architecture.md`. Kanıt: `test_material_graph` (12 test), 20 denemelik duman testleri `nodegraph`, `nodemenus`. Yeni hazır grafik eklenince `photon_app --bake-thumbs assets/thumbs`. Kalan: konuma ve modele bağlı düğümler (kenar aşınması, eğrilik), bulanıklaştırma.
- [x] **F4.43** (2026-12-29) Kendi haritalarından malzeme: `app/file_drag.*` (OLE bırakma hedefi), `app/ui_material_maps.cpp` (yuva satırları, bırakma, sorma penceresi), `assignMaps` / `guessTextureRole` / `loadMapPixels` (`scene/texture_set.*`), TIFF (`core/image/tiff_reader.*`, WIC). Önizleme: test objesi, kendi modeli, yakınlaşma, ışık (`app/material_preview.*`). Kaydedilmemiş taslağın üstüne yenisi açılırken artık sorulur (`keepDraft`). Kanıt: `OwnMaps.*` (5 test), duman testleri `mapdrop` (12 denetim), `previewobj` (9 denetim).

**Kod**

- [x] **F4.18** `application.cpp` (2189 satır, ~52 metot) bölünür: `panels/`, `render_controller`, `scene_ops`.
- **Öğrenme:** Blender, Marmoset ve KeyShot arayüz incelemesi; gizmo matematiği (ekran → dünya ışını, ışın-düzlem kesişimi).
- **Kanıt:** "model aç → zemine koy → 3 parçaya malzeme → HDRI → softbox → 4K PNG" görevi 2 dakikanın altında; önce/sonra ekran görüntüleri.

## Faz 5 — Örnekleme ve ışık taşıma (3 hafta)

- [x] **F5.1** Owen karıştırmalı Sobol (Burley 2020) ya da ZSobol. `StratifiedSampler` yedek kalır; PCG'ye `advance()` eklenir. `[core-2]` `[engine-3]` `[engine-4]`
- [x] **F5.2** (2026-12-14: Aşama 2a `432832d`) `BSDFSample {f, wi, pdf, eta, flags}`:
  - kosinüsü malzeme sahiplenir,
  - isabet başına tek resolve,
  - Lambertian çerçeveyi bir kez kurar,
  - `std::pow(x,5)` yerine çarpım.
  
  `[materials-12]` `[lighting-15]` `[lighting-5]` `[materials-5]`
- [x] **F5.3** (2026-12-14: Aşama 2a `432832d`, gölgelendirme normali tutarlılığı / bükülmüş normal düzeltmesi) Normal haritasında gölgelendirme normali tutarlılığı: bükülmüş normal ya da Schüssler 2017. `[materials-5]`
- [x] **F5.4** Işık seçimi:
  - 2026-10-24: güç yerine noktaya özel katkı tahmini (`Light::importance`) + %15 düzgün taban; pmf MIS'e girer (`LightPicker`). Vitrinde relMSE yarıya indi.
  - güce orantılı alias tablosu, pmf MIS ağırlıklarına girer,
  - `shadowQuality` yalnız ilk köşede uygulanır,
  - emissive küreler de NEE'ye girer,
  - ortam ışığının gücü `m_funcInt`'ten hesaplanır.
  
  `[lighting-8]` `[lighting-9]` **[SEN]** pmf'li güç sezgisel ağırlığı ve alias tablosu kurulumu.
- [x] **F5.5** (2026-10-24: `Scene::emitterIndex` hitObject → ışık; `Light::pdfLiHit` O(1); dynamic_cast döngüsü kalktı. primId/dpdu eklenmedi.) `SurfaceInteraction`'a `primId`, `lightId`, barycentric ve `dpdu`/`dpdv`. Emitter pdf'i O(1) olur, `dynamic_cast` döngüsü kalkar. `[lighting-7]` `[geometry-8]`
- [x] **F5.6** (2026-10-24: dikdörtgen yapıldı; küresel üçgen ve tek yönlü emitter açık) Softbox için küresel dikdörtgen örnekleme (Ureña 2013), mesh ışıkları için küresel üçgen (Arvo); tek yönlü emitter seçeneği.
- [x] **F5.7** (2026-10-29: telafi katı açı ortalamasıyla, MIS'siz kullanım `sampleLiFull`; güneşli gökte relMSE 6.8× düşük) Ortam ışığı: pdf ile eval tutarlı, MIS telafisi (Karlík 2019), yatay ayna kontrolü. `[lighting-14]`
- [x] **F5.8** Rus ruleti en büyük bileşene göre, ayarlanabilir minimum derinlikle. `[lighting-11]`
- [x] **F5.9** (2026-10-29: PBRT-v4 pError + izotropik γ(32) terimi, `geometry/ray_spawn.h`) Wächter–Binder ışın ofseti geometrik normal boyunca, tMin = 0. İsabet noktası barycentric'ten; ön/arka yüz geometrik normalden. `[core-8]` `[geometry-4]` `[geometry-5]` `[lighting-6]`
- [x] **F5.10** (2026-10-29: yalnız gölge ışınlarında, Cycles kesme harmanı) Gölge terminatörü düzeltmesi (Hanika 2021).
- [x] **F5.11** (2026-10-24: piksel başına göreli standart hata `Film::relativeError`, 3×3 komşuluk; iki yarım tampon yerine parlaklık² toplamı) Adaptif örnekleme: karo başına göreli hata, iki yarım tamponla. `[engine-14]`
- [x] **F5.15** (2026-12-12) Mavi gürültülü örnekleme deseni (Ahmed & Wonka 2020): `samplers/blue_noise_sampler.*`, `RenderSettings::samplingPattern` (varsayılan), bütçe `RenderSession::begin`'de mod politikası. CLI `--sampler`, proje `render.sampler`, Render penceresinde "Mavi gürültü". Ölçüm `docs/architecture.md` §5 "Örnekleyici". Kanıt: `tests/test_blue_noise_sampler.cpp`.
- [x] **F5.16** (2026-12-14: GPU GLSL mavi gürültü, animasyon/turntable kare başına tohum `frameSeed` + kullanıcı tohumu `seed` (CLI `--seed N`) ve çok sahne + çok tohum MSE testi; `b6a65ae`, `8370b3d`) Mavi gürültüde kalanlar: GPU çekirdeklerinde (GLSL) aynı desen; animasyon/turntable'da kare başına tohum; ölçümü birkaç sahne ve tohumla tekrarlamak.
- [x] **F5.12** (2026-12-14: Aşama 2a `432832d`, albedoya göre ağırlıklandırılmış lob seçimi) Albedoya göre lob seçimi (Faz 7'deki VNDF ile birlikte).
- [x] **F5.13** (2026-10-29: `Robustness.ImageIsScaleInvariant`) Ölçek testi: aynı sahne 0.01× ve 100× ölçekte aynı görüntüyü verir.
- [x] **F5.14** İsteğe bağlı firefly kelepçesi, varsayılan kapalı.
- **Öğrenme:** PBRT bölüm 8, 12, 13–14; Veach tezi bölüm 9; TU Wien dersleri.
- **Kanıt:** eşit sürede varyans düşer (Sobol, yakın softbox, çok ışıklı stüdyo); fırın ve chi-kare testleri yeşil.

## Faz 6 — Ham hız: hızlandırma yapıları (3 hafta)

- [~] **F6.1** (2026-11-27: üretimde Embree kesişimi kullanılıyor; `bvh.cpp` yalnız referans/öğrenme. Öğrenme için açık bırakılabilir) Yaprak sıralı üçgen tamponu; kesişim yalnız (t, u, v, primId) döner; `SurfaceInteraction` isabetten sonra bir kez kurulur. `[geometry-2]`
- [ ] **F6.2** Bölmesiz slab testi; BVH'nin zaten hesapladığı `invDir` kullanılır. `[core-7]` `[geometry-3]`
- [x] **F6.3** (2026-12-14: Woop 2013 su geçirmez ışın-üçgen kesişimi; `432832d`) Watertight ışın-üçgen kesişimi (Woop 2013). **[SEN]** kesme (shear) adımı.
- [ ] **F6.4** Yakın/uzak çocuk ayıklama ve sabit boyutlu yığın; iç içe çağrıda yığın paylaşımı hatası. `[geometry-7]` `[geometry-14]`
- [ ] **F6.5** Paralel binned SAH: prefix/suffix tarama, arena düğümleri, yaprak ≤ 4–8. `[geometry-13]` **[SEN]** SAH bölme seçimi.
- [x] **F6.6** (2026-11-27: M2, Embree 4 BLAS/TLAS ve örnekleme; `engine/embree_accel.*`) BLAS/TLAS ve örnekleme (instancing); dönüşüm düzenlemesi yalnız TLAS'ı yeniden kurar. `[geometry-6]`
- [ ] **F6.7** Vertex kaynaklama, kopyasız taşıma, bake edilmiş kopyaların kalkması, açıya göre otomatik yumuşatma. `[geometry-11]` `[io-11]`
- [x] **F6.8** (2026-11-27: alfa kesikleri 2026-11-06, `Material::opacity`; gölge ışınlarında geçirgen yürüyüş) Gölge any-hit: alfa/kesik desteği; ışığın kendi primitifi atlanır. `[geometry-12]`
- [x] **F6.9** Embree 4.4 (resmi derlenmiş paket, `scripts/fetch_deps.ps1`; vcpkg portu ~1 saat sürüyor). `PHOTON_ENABLE_EMBREE` bayrağı; `bvh.cpp` referans test olarak kalır.
- [ ] **F6.10** Global `/arch:AVX2`'nin faydası ölçülür; gerekirse varsayılan SSE4.2 olur. `[core-9]` `[build-12]`
- [x] **F6.11** (2026-11-27, F2.17 ile) Küre kesişim hassasiyeti (pbrt-v4 diskriminant formu: 4a(r² − |f|²)); silindirde ve GPU kürede de aynı form. Uzak küçük küre ışığının kenarındaki ışınlar artık ıskalanmıyor. `[core-13]`
- **Öğrenme:** Bikker "How to build a BVH" serisi (1–9), PBRT bölüm 7, *Ray Tracing: The Next Week*.
- **Kanıt:** her adımda Mrays/s `BASELINE.md`'ye yazılır; 1M üçgenli içe aktarma süresi ölçülür.

## Faz 7 — Malzeme ve renk gerçekçiliği (4–5 hafta)

- [x] **F7.1** VNDF örnekleme (Heitz 2018) ve yükseklik-korelasyonlu Smith G2. `[materials-15]` **[SEN]** VNDF (~10 satır).
- [x] **F7.2** (2026-10-24: Turquin 2019 biçimi, 32×32 E(μ, α) tablosu; `Metal.WhiteRoughMetalConservesEnergy`) Kulla–Conty çoklu saçılma telafisi. **[SEN]** telafi terimi.
- [x] **F7.3** F82-tint iletken Fresnel ve metal presetleri (altın, gümüş, bakır, alüminyum, krom).
- [x] **F7.4** (2026-10-29: Kulla–Conty albedo ölçekleme; LTC yerine Charlie sheen + albedo tablosu; EON difüz) Enerji koruyan kaplama (taban zayıflatma) ve LTC sheen.
- [x] **F7.5** Beer–Lambert soğurma ve ortam takibi; cam rengi yansımaları boyamaz. `[materials-13]`
- [x] **F7.6** (2026-11-27: M1, 8-bit kompakt mipmap dokular + ışın konisi LOD; `tests/test_texture_lod.cpp`) Doku depolama 8-bit + LUT, makul boyut sınırı; mipmap ve ışın konisi (RTG bölüm 20). `[color-13]`
- [x] **F7.7** (2026-12-14: MikkTSpace teğetleri ve handedness; `432832d`) MikkTSpace ya da glTF `TANGENT`, handedness ile. `[geometry-10]`
- [x] **F7.8** (2026-11-29, glTF yükleyicisinde: taban rengi, pürüz/metal, normal ölçeği ve alfa (MASK eşiği, BLEND faktörü) türetilmiş dokulara pişirilir; diğer dokulu girişler ortalamayla) Faktör × doku çarpımı, ORM kanal seçimi, alfa/opaklık. `[materials-11]` `[color-12]`
- [x] **F7.9** (2026-11-29, yol haritası Adım 2e) glTF: düğüm ağacı ve adlar (`ImportedModel`), paylaşılan mesh, `EXT_mesh_gpu_instancing`, KHR_lights_punctual (fotometrik birim sezgisi) ve kameralar, iskelet/morf varsayılan duruşu, sparse, `KHR_mesh_quantization`, şerit/yelpaze, `KHR_texture_transform` (dönüş yönü Khronos TextureTransformTest'e göre), tüm `KHR_materials_*` (tam geçirgen → `Dielectric`: hacim soğurması, dispersiyon → Abbe, ince duvar + ince film), speküler/parlaklık, ışıksız, emisyon gücü; `EXT_meshopt_compression` (meshoptimizer 1.3), `KHR_draco_mesh_compression` (Draco 1.5.9), `EXT_texture_webp` (libwebp 1.6.0, uygulamanın doku seçicilerinde de WebP). Eski projeler `"layout"` anahtarı olmadan düz biçimde açılır. Kanıt: `tests/test_gltf_import.cpp` (16), Khronos örnek modelleri (23 + 7 Draco + WebP CarConcept) elle karşılaştırıldı. Kalanlar F7.20.

  `[io-8]` `[io-9]` `[io-13]`
- [x] **F7.21** (2026-11-30, yol haritası Adım 2f) OpenVDB hacimleri: OpenVDB 14.0.0 + NanoVDB kaynaktan (`scripts/build_openvdb.{ps1,sh}`, oneTBB USD'ninki; zlib 1.3.1 ve Zstd 1.5.7 DLL'e gömülü), `src/volumes/`. NanoVDB trilineer örnekleme, majorant ızgarası + 3B DDA, delta izleme (çarpışma), oran izleme + RR (gölge), Σ ε/σ̄ emisyon tahmincisi, örtüşen hacimler; Cycles Principled Volume parametreleri (yoğunluk, renkli albedo, HG g, emisyon, kara cisim T⁴). Yol izleyicide hacim köşesi NEE + faz MIS'i. Sahne düğümü + proje kaydı/paket, `.vdb` sürükle-bırak (içe aktarma penceresinde birim/eksen), tıklayarak seçim, özellikler paneli (Duman/Bulut/Ateş), USD `UsdVolVolume` + `OpenVDBAsset`. GPU cihazında hacimli sahne CPU'ya yönlendirilir (not gösterilir). Kanıt: `tests/test_volumes.cpp` (13 analitik test), Mitsuba 3 altın görüntüsü `volume_smoke` (.photon ve USD; oran 0.9998). Kalanlar F7.22.
- [~] **F7.22** (2026-12-14: Vulkan GPU hacim taşıma yolu eklendi; `b6a65ae`. Kalan: VDB dizileri, vektör hız ızgarası ve raster önizleme) Hacimlerde kalanlar: GPU yolu tamamlandı; VDB dizileri, hacim malzemesi USD/MaterialX, viewport raster önizlemesi açık.
- [x] **F7.23** (2026-11-30, yol haritası Adım 2g) Hydra render delegesi hdPhoton (`src/hydra/`): OpenUSD 26.11.1 Hydra + UsdImaging (OpenSubdiv 3.6.1 statik, `scripts/build_usd.{ps1,sh}`), paylaşımlı eklenti + `plugInfo.json` (exe yanında `hydra/`), başsız sürücü `photon_render --hydra`. Mesh (GeomSubset, örnekleme, iç içe örnekleyiciler), örtük şekiller, UsdShade ağları (MaterialX önce, UsdPreviewSurface; ağ bellek içi UsdShade'e geri yazılıp içe aktarıcının çeviricisiyle), UsdLux ışıkları (ShapingAPI, DomeLight_1), UsdVol + OpenVDBAsset, kamera matrislerden (perspektif, ortografik, pencere kaydırması, alan derinliği), ilerlemeli render tamponu (Float32/Float16/UNorm8), render ayarları (`convergedSamplesPerPixel`, `photon:*`) ve istatistikler. Kanıt: `tests/test_hydra.cpp` (4 Mitsuba golden sahnesi içe aktarıcı kolunun eşikleriyle, hacim içe aktarıcıyla eşlik, kamerasız sahne, eksik dosya); USDZ dokusu elle denendi. Kalanlar F7.24.
- [ ] **F7.24** Hydra'da kalanlar: Hydra 2.0 (`HdRenderer`, sahne indeksine doğrudan bağlanma), ek AOV'ler (derinlik, normal, primId → seçim/Cryptomatte, render geçişleri), gürültü giderme (OIDN) ayarı, MeshLightAPI (geometri ışığı), hacim malzemesi (USD'de standart yok; F7.22), usdMtlx belge renk uzayı (customLayerData Hydra'dan görünmez), hareket bulanıklığı örnekleri, `poleAxis = scene` için sahnenin yukarı ekseni, Houdini/Maya'nın kendi USD'sine karşı derlenmiş hdPhoton (ABI) ve gerçek usdview/Solaris'te deneme.
- [x] **F7.20** (2026-12-14: piksel ağırlıklı dokulu emisyon `a32d166`, yerel KTX2 çözücü `ktx2_loader.*`, `KHR_materials_variants`, `KHR_texture_basisu`, TRS düğüm animasyonu ve aynalı sarma düzeltmesi `8370b3d`; `Stage4Interop.*`) glTF'te kalanlar: KTX2/BasisU dokular, dokulu emisyon, malzeme varyantları, düğüm animasyonu, `TANGENT` (F7.7), aynalanmış örnekte sarma yönü.
- [~] **F7.10** (2026-11-27: M1, `DisneyMaterial` OpenPBR tarzı katmanlarla birleşti (taban IOR, iletim, vernik IOR/tonu, sheen rengi, EON difüz). Kalan: OpenPBR şartnamesinin parametre adlarıyla birebir giriş/çıkış ve MaterialX — yol haritası Adım 2) OpenPBR Surface'e geçiş. Disney referans olarak kalır; her lob fırın ve chi-kare kapısından geçer.
- [x] **F7.11** (2026-10-24: integratörde, Cycles bevel benzeri) Yuvarlatılmış kenar (bevel) gölgelendiricisi.
- [x] **F7.12** (2026-11-27: M1, `setIor`, `setSpecularTransmission`) Disney'de eksik loblar (specTrans, IOR) OpenPBR ile gelir.
- [x] **F7.13** (2026-11-27, yol haritası Adım 2a) OpenUSD içe aktarma: OpenUSD 26.11.1 kaynaktan (`scripts/build_usd.{ps1,sh}`, sabit oneTBB 2023.1.0), `src/io/usd_loader.cpp`. Birleştirilmiş sahne (katman, referans, varyant), birim/eksen, çokgen + GeomSubset, şekiller, yerel örnekleme + PointInstancer; UsdPreviewSurface ve MaterialX OpenPBR / Standard Surface / glTF PBR; UsdLux (fiziksel birimler), DomeLight → HDRI ortamı, kameralar. Kanıt: `tests/test_usd_import.cpp` ve aynı referans sahneler USD'den Mitsuba eşikleriyle (`GoldenReference.*Usd*`).
- [x] **F7.14** (2026-11-27) Yalıtkan speküler ağırlığı: `specular` < 0.5'te F0 ve F90 birlikte ölçeklenir (glTF KHR_materials_specular, OpenPBR `specular_weight`); `specular = 0` saf difüz. Varsayılan 0.5 ve üstü birebir eski sonuç. GPU GLSL yolu da aynı (2026-11-28, F9.10).
- [x] **F7.16** (2026-12-13) Principled cam ayrı cam malzemesiyle eşleşti: lob seçimi mikro-yüzey Fresnel'ine orantılı (2^k ağırlıklı firefly'lar gitti), yansıma da kesin Fresnel (pürüzsüz camda fırın 1.000). CPU ve GLSL. USD altın görüntüsü hdri_materials 1.0105 (beklenen 1.0112).
- [~] **F7.15** (2026-12-14: USDA dışa aktarıcı `src/scene/usd_exporter.{h,cpp}` eklendi; `Stage4Interop.UsdExporterProducesValidUsda`. Kalan: UsdSkel iskelet animasyonu) USD'de kalanlar: ~~dışa aktarma (Photon → USD)~~; UsdSkel/zaman örnekli geometri açık.
- [x] **F7.17** (2026-12-14: 3B prosedürel düğümler, Porter-Duff birleştirme, UDIM çözümleme ve `.mtlx` dışa aktarıcı `src/io/mtlx_exporter.{h,cpp}`; `Stage4Interop.*`) MaterialX'te kalanlar: 3B/konuma bağlı düğümler, alfa birleştirme düğümleri, UDIM, `.mtlx` dışa aktarma.
- [x] **F7.18** (2026-11-28, yol haritası Adım 2) OpenColorIO 2.6 renk yönetimi (`core/color/color_management.*`, `scripts/build_ocio.{ps1,sh}`): ACES 2.0 görünümü (yerleşik ACES 2.1 yapılandırması, sabit sürüm) ve kullanıcının OCIO yapılandırması / ekranı / görünümü / look'u (arayüz, CLI `--tonemap` + `--ocio-*`, proje dosyası). Viewport 97³ log2 LUT, dosyaya kayıt OCIO'nun kendisiyle. USD/MaterialX dokularının ve renk sabitlerinin renk uzayları (özellik meta verisi, MaterialX belge `colorspace`'i) çalışma uzayına çevrilir. Kanıt: `tests/test_color_management.cpp` (OCIO referans değerleri: 0.18 → 0.349188), `MaterialXUsd.TextureColorSpacesAreConvertedWithOcio`.
- [x] **F7.19** (2026-12-14: Bradford geniş gamut dönüşümleri, PQ/cICP PNG, ACEScg EXR ve OCIO `.photonpack` paketleme; `Stage4Interop.*`) Renk yönetiminde kalanlar: sRGB dışı ekranlar (Display P3, Rec.2100-PQ) için PNG cICP etiketi ve HDR (PQ) çıktısı; ACEScg geniş gamut uzayı; OCIO yapılandırmasının projeye paketlenmesi.
- **Öğrenme:** PBRT bölüm 9–10; SIGGRAPH "Physically Based Shading" notları; Heitz 2018; OpenPBR şartnamesi.
- **Kanıt:** fırın testinde beyaz pürüzlü metal her pürüzlülükte ≈ 1; ortak malzemelerde Mitsuba relMSE %1'in altında.

## Faz 8 — Rasterizasyon izi (2–3 hafta)

- [x] **F8.1** Split-sum IBL — yalın sürüm: equirect mip zinciri + Karis analitik env-BRDF, difüz SH9 (2026-10-29). Kalan: ön filtrelenmiş GGX küp + BRDF LUT integrali (**[SEN]**).
- [x] **F8.2** Gölge haritası: 2×2 atlas, 4 ışık, PCSS (engelleyici araması + Vogel diski), 4× MSAA.
- [x] **F8.3** Doku (albedo sRGB, ORM, normal — kotanjant çerçevesi), emisyon, cam (kısmi gölge, Fresnel bindirme, kırılan ortam), seçim kenar ışığı, iki yüzlü gölgelendirme, path tracer ile aynı ton eşleme (64³ LUT).
- [x] **F8.4** Ortam aynı `EnvironmentLight`'tan pişiriliyor (küp yerine equirect); ışıklar gerçek değerleriyle (Kelvin, I, L·A, E); HDRI güneşi ayıklama.
- [x] **F8.5** (2026-12-15: `ThumbnailBaker::clearTextures()` ve `~Application()` içinde `m_logoTex` + tüm küçük resim GL dokularının temizlenmesi) GL kaynak ömürleri: küçük resimler yeniden kurulurken ve kapanışta eski texture ID'leri.
- [x] **F8.6** (2026-12-15: `ui_viewport.cpp` `m_modeBlend` raster → path-trace yumuşak erime geçişi) Raster→path-trace geçişindeki sıçrama kalkar.
- **Öğrenme:** LearnOpenGL (PBR, IBL, shadow mapping), *Real-Time Rendering* 4. baskı, Cem Yüksel dersleri.
- **Kanıt:** raster ve path-traced görüntü yan yana, fark ısı haritasıyla; 1080p'de 120 fps'nin üstü.

## Faz 9 — GPU: GTX 1080'de CUDA (6–10 hafta)

- [-] **F9.1** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) CUDA 12.x kurulur; VS 18 host derleyici uyumu doğrulanır (gerekirse v143 araç seti).
- [-] **F9.2** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) `PHOTON_HD` makrosu; sanal çağrı yerine `switch`.
- [-] **F9.3** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) SoA cihaz tamponları, CUDA texture nesneleri.
- [-] **F9.4** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) TinyBVH CWBVH CPU'da kurulur; gezinme çekirdeği CUDA'ya taşınır.
- [-] **F9.5** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) Önce megakernel; profil diverjans gösterirse wavefront.
- [-] **F9.6** (2026-11-27: M4'te GPU yolu CUDA yerine sıfır-SDK Vulkan 1.1 compute + VK_KHR_ray_query, megakernel/wavefront/hybrid olarak yapıldı (`engine/shaders/`)) CUDA–GL interop ile viewport.
- [x] **F9.7** (2026-10-29: `engine/render_device.*` + `engine/render_session.*`; viewport, son render, turntable ve CLI aynı yoldan; GPU sorgusu `gpu_probe.*`; update(delta) için sahne sürüm sayacı, gerçek delta GPU cihazıyla) `RenderDevice {upload, update(delta), renderPass, cancel}` arayüzü; CPU cihazı yedek kalır.
- [x] **F9.8** (2026-12-16: RTX 3070'te ölçüldü, `bench/BASELINE.md`. Ölçüm şunları buldurdu ve düzeltildi: tüm tamponlar sistem belleğindeydi, geri okuma önbelleksizdi, HDRI ve ışıklar önem örneklemesizdi, SSS gölge kuyruğunda yarış, kip değişince küçük kalan tamponlar, 2 sn'ye varan tek gönderim) CPU–GPU eşleşme testi ve GPU bench.
- [x] **F9.10** (2026-11-28) GPU malzeme eşitliği: GLSL Disney/OpenPBR BSDF, CPU `DisneyMaterial`'ın karşılığı (EON, F82, Turquin çoklu saçılma, Kulla–Conty katmanları, Charlie sheen, specular ağırlığı, difüz/speküler geçirgenlik, VNDF). Enerji tabloları `microfacetEnergyTables()` ile binding 20'ye. Kanıt: `VulkanV2.DisneyLobesMatchCpu`, 15 malzeme; eski modelde fark %27'ye (pürüzlü metal), %18'e (EON) ve %14'e (vernik) çıkıyordu, şimdi 1024 örnekte %0,5'in altında.
- [x] **F9.11** (2026-12-14: GLSL anizotropi, normal haritası, ince film, Voronoi pullar ve rastgele yürüyüş SSS eklendi, SPIR-V yeniden derlendi, Mesa `llvmpipe` üzerinde doğrulandı; `b6a65ae`) GPU'da kalan malzeme özellikleri: anizotropi (GpuPrim'e teğet), normal haritası, ince film, metalik pullar, yüzey altı saçılma (rastgele yürüyüş).
- [~] **F9.9** (2026-12-16: OIDN CUDA tamam, 4K'da 2.5 sn → 0.18 sn. Kalan: OptiX, isteğe bağlı) RTX gelince OptiX 9.x ve OIDN CUDA cihazı. (2026-11-27: kullanıcı donanımı yükseltecek; yol haritası Adım 3'te Vulkan RT ana yol, OptiX isteğe bağlı arka uç.)
- [x] **F9.12** (2026-12-28) GPU'da cam içi ortam (soğurma, saçılma) ve dispersiyon: `shaders/pt_media.glsl`. Kanıt: `VulkanProduct.*`; `materials_volume` 960×540, 64 örnek: ortalama 0.3519 / 0.3518, 13 kat hızlı.
- [x] **F9.13** (2026-12-28) GPU'da gölge yakalayıcı. Kanıt: `VulkanProduct.*`; `sky_shadow_catcher` 0.4788 / 0.4787, 22 kat hızlı.
- [x] **F9.14** (2026-12-28) GPU'da IES ışık profili. Kanıt: `VulkanProduct.*`; `spot_ies` 0.0724 / 0.0721, 16 kat hızlı.
- [ ] **F9.15** GPU'da uyarlamalı örnekleme.
- **Öğrenme:** CUDA Programming Guide; "Accelerated Ray Tracing in One Weekend in CUDA"; Laine 2013; Ylitie 2017.

## Faz 10 — İleri konular (seçmeli)

- [x] İnce duvarlı cam ve ince film (sabun köpüğü, pencere): gölgeler renkli geçer, MIS durumu korunur. (2026-10-24)
- [x] Görüntüleyici: bloom, glare, beyaz dengesi, kontrast/doygunluk, vinyet, renk sapması. (2026-10-24)
- [x] Hacim/ortam için NEE (indisi eşleşmiş sınırlar + cam içi bulanık sıvı NEE; 2026-12-14 `a32d166`) ve heterojen VDB hacimleri (2026-11-30, F7.21).
- [ ] Süre sınırıyla biten render'da AOV'li gürültü giderme (CLI `--time`).

- [x] Hacimler ve random-walk SSS. (2026-10-24)
- [x] Path guiding. (M3: kendi SD-Tree uygulaması, `integrators/path_guiding.*`; Open PGL yerine.)
- [x] Spektral mod ve dispersiyon (2026-12-14: 4 kanallı hero wavelength tam spektral taşıma, `test_spectral.cpp`; `84ec0b4`).
- [x] MNEE kostik çözücüsü (2026-12-14: `src/integrators/mnee.*`, `tests/test_mnee.cpp`; `a32d166`).
- [x] Yer değiştirme haritası (displacement) ve saç/kürk eğrileri + Chiang 2016 BSDF (2026-12-14: `test_displacement.cpp`, `test_hair.cpp`; `84ec0b4`).
- [x] (2026-12-13: fotoğrafik pozlama `core/image/exposure.h`; diyafram ↔ alan derinliği, enstantane ↔ animasyon hareket bulanıklığı. Kalan: mutlak fotometrik kalibrasyon (ışıklar cd/m² değil), otomatik pozlama, GPU gerçek zamanlı modda aynı EV zaten ortak.) Fiziksel kamera (f-stop, enstantane, ISO) ve bokeh şekli. (2026-10-24: çokgen bokeh ve görüntüleyici yapıldı; enstantane/ISO açık)
- [x] AOV'ler, ışık grupları, shadow catcher, çok katmanlı EXR, Cryptomatte. (M3: Cryptomatte 1.2.0 ve LG_* ışık grupları; 2026-10-24: shadow catcher; 2026-10-29: lob × doğrudan/dolaylı ışık geçişleri, veri geçişleri, çok katmanlı EXR yapıldı; ışık grupları ve Cryptomatte açık)
- [x] Turntable (DoF ve denoise ile), anahtar kare, kamera/nesne ve deformasyon hareket bulanıklığı (2026-12-14: deformasyon hareket bulanıklığı `a32d166`).
- [x] Güneş/gökyüzü, spot ve IES ışıklar, ışık bağlama, görünürlük bayrakları. (M2: ışık/gölge bağlama ve ışın görünürlüğü; 2026-10-24: gök + güneş, spot + IES, kamera görünürlüğü yapıldı; ışık bağlama ve yansıma görünürlüğü açık)
- [x] Python C ABI (`src/python/photon_c.{h,cpp}`, `libphoton_c.so`, `python/photon_engine.py`, `tests/test_python_api.py`; 2026-12-14 `8370b3d`).

## Ürünleşme eki (karar bekliyor)

EULA ve gizlilik metni, lisans anahtarı, kod imzalama, kurulum paketi, Linux derlemesi/CI/paketleme, ağ render (STEP/IGES 2026-12-03'te, FBX ve Alembic 2026-10-29'da, OpenUSD 2026-11-27'de yapıldı), Python ve eklenti API'si, KeyShot/Cycles karşılaştırması, patent incelemesi, telemetri. Şimdiden geçerli tek kural: GPL bağımlılık yok.

## Öğrenme kilometre taşları

- [ ] *Ray Tracing in One Weekend* 1. kitap (Faz 0)
- [ ] PBRT bölüm 2, 5.4, 9.3–9.5 ve *Cinematic Color* (Faz 1–2)
- [ ] OIDN belgeleri ve AgX (Faz 3)
- [ ] Gizmo ve kamera matematiği (Faz 4)
- [ ] PBRT bölüm 8, 12–14 ve Veach tezi bölüm 9 (Faz 5)
- [ ] Bikker BVH serisi 1–9 ve *Ray Tracing: The Next Week* (Faz 6)
- [ ] PBRT bölüm 9–10, PBS notları, Heitz 2018, OpenPBR (Faz 7)
- [ ] LearnOpenGL PBR/IBL/gölgeler ve RTR4'ten seçili bölümler (Faz 8)
- [ ] CUDA Guide, Accelerated RTiOW in CUDA, Laine 2013, Ylitie 2017 (Faz 9)
- [ ] Uçtan uca CGI pratiği #1 (Faz 4 sonu): Blender'da ürün modelle → UV → doku → glTF → PhotonEngine'de look-dev ve ışık → Natron'da AOV birleştirme
- [ ] Uçtan uca CGI pratiği #2 (Faz 7 sonu)
- [ ] Uçtan uca CGI pratiği #3 (Faz 10 sonu)

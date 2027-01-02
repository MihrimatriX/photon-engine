# PhotonEngine memory bank — bağlam

Bu klasör projenin çalışma hafızası. Yeni bir oturumda sırasıyla okunur:
1. Bu dosya: hedef, kararlar, makine, kaldığımız yer.
2. `01-gorevler.md`: bütün fazların görev listesi. Bitenler `[x]` ile işaretlenir.
3. `02-bulgular.md`: 2026-10-02 taramasının doğrulanmış bulguları. Görevler buradaki kimliklere atıf yapar, ör. `[engine-1]`.

Her çalışma oturumunun sonunda iki şey güncellenir: aşağıdaki "Kaldığımız yer" bölümü ve görev kutuları.

## Hedef

1. **Ürün:** kullanımı kolay, son derece hızlı ve fiziksel olarak gerçekçi bir render motoru, şık bir arayüzle.
2. **Öğrenme:** bu proje üzerinden bilgisayar grafiği ve CGI pipeline'ının tamamını öğrenmek.

## Kararlar (2026-10-02)

- **Seviye:** grafikte yeni, matematik tarafı sağlam.
- **Yaklaşım:** her parçada en kaliteli sonucu veren yol seçilir. Kritik parçaların önce yalın, kendi sürümü yazılır (öğrenme ve test referansı için); üretimde en iyi kütüphane kullanılır (Embree 4, OIDN 2).
- **Sıra:** önce doğruluk ve kararlılık, sonra ölçüm, sonra hız. Yanlış görüntüyü hızlandırmak anlamsız.
- **Ticari hedef belirsiz, kapı açık:**
  - GPL bağımlılık yok, LGPL yalnız dinamik bağlanır.
  - Her yeni bağımlılık `docs/THIRD_PARTY.md`'ye yazılır.
  - Ticari maddeler `01-gorevler.md`'deki "Ürünleşme (karar bekliyor)" ekinde durur.
- **GPU:** GTX 1080 üzerinde CUDA 12.x ve TinyBVH CWBVH. Çekirdekler `PHOTON_HD` ile CPU ile paylaşılır. OptiX yalnız RTX kart gelince. Vulkan/DXR ikinci bir shading kod tabanı demek; yalnız seçmeli öğrenme egzersizi.
- **Hafif süreç:** her görev için önce kırmızı sonra yeşil bir test. Görüntü değişiyorsa bench sayısı ya da önce/sonra ekran görüntüsü eklenir. ADR ve Linux CI yalnız ürünleşme kararıyla gelir. Windows CI + otomatik sürüm 2026-10-30 kullanıcı isteğiyle geldi (sürüm notları `docs/releases/`).
- **Hız rakamları tahmin.** Plandaki tüm "N× hızlanma" değerleri ölçülmedi. Faz 2'deki gerçek Mrays/s ölçümünden sonra Faz 3–7'nin sırası yeniden değerlendirilir.

## Öğrenme yöntemi (her görev için)

1. İlgili bölümü oku (bkz. "Kaynaklar").
2. Motorda kodu bul ve neden yanlış ya da eksik olduğunu gör (`02-bulgular.md`).
3. Kırmızı testi yaz.
4. Kilit 2–10 satırı **sen** yazarsın. Görevlerde **[SEN]** ile işaretli; kodda `TODO(human)` olarak bırakılır. Gerisini Claude yazar.
5. Test yeşile döner, ölçülür, bir paragraf not alınır.

## Makine ve araçlar

- **Donanım:** i7-6700K (4 çekirdek, 8 iş parçacığı, AVX2, AVX-512 yok), 32 GB RAM.
- **GPU:** GTX 1080 (Pascal sm_61, 8 GB), sürücü 582.66. R580 Pascal'ın son dalı; güvenlik güncellemeleri 2028-10'a kadar.
  - CUDA 13 sm_61 desteğini kaldırdı; **CUDA 12.x** kullanılacak.
  - OptiX 9.1 Turing ve R590+ istiyor; bu kartta çalışmaz.
  - Vulkan'da `VK_KHR_ray_tracing_pipeline` var, `ray_query` yok.
  - OIDN Pascal'da GPU modunda çalışmaz, yalnız CPU'da.
- **Derleyici:** MSVC (VS 18 Community). `cmake` yalnız VS geliştirici kabuğunda bulunur: `. .\scripts\devshell.ps1`.
- **vcpkg:**
  - `VCPKG_ROOT=C:\vcpkg` (kullanıcı ortam değişkeni) ama **bu klasör yok**.
  - VS 18'in kendi vcpkg'si var: `C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg`, sürüm 2026-07-27, `usegitregistry: true`. Bu sayede `builtin-baseline` git kaydından çözülebilir.
  - `build-vcpkg/` ve `build/release/` önbellekleri `C:/vcpkg` toolchain'ine bağlı; yeniden yapılandırmada kırılır.
- **vcpkg port durumu:**
  - OIDN yok (`ports/openimagedenoise` ve `ports/oidn` 404); resmi derlenmiş paketten alınacak.
  - Embree 4.4.1 var (`embree`). Varsayılan özelliklerinde `tasking-tbb` açık.
  - Diğerleri (nlohmann-json, tracy, imguizmo, nativefiledialog-extended) uygulama sırasında doğrulanacak.

## Kaldığımız yer

- **2026-10-02:**
  - 22 ajanlı tarama bitti ve plan onaylandı. Bu memory bank yazıldı.
  - **Henüz hiçbir kod değişikliği yapılmadı.**
- **2026-10-02 (oturum 2, bulut):**
  - Faz 0 bitti ve push edildi. F0.2/F0.3 Windows'ta doğrulanacak; MSVC `/WX` varsayılanı kapalı (F0.9).
  - Faz 1b **yarım (WIP commit, derlenmiyor)**. Yapılanlar: `core/math/float_bits.h`, `core/color/transfer.{h,cpp}` (sRGB; `srgbEncode` TODO(human), şimdilik gamma 2.2), `core/image/film.{h,cpp}` (toplam+sayı, NaN/negatif reddi), `core/platform/path.h` (UTF-8 yollar), `Image` artık yalnız düz RGB, `image_io` (ortalama + dither'lı PNG, half+ZIP EXR, `TextureEncoding` sRGB/Linear, LDR/HDR biçim kontrolü, STBI UTF-8), tone mapping (EV varsayılanı 0, sRGB encode), denoiser ve renderer `Film`'e geçti (y=0 üstte, `renderProgressive` iptal edilebilir ve `Image` döner), OBJ'de V çevrildi, Disney veri haritaları doğrusal, viewport_texture sadeleşti.
  - **Kalan (derlemeyi tamamlamak için):** `application.{h,cpp}`: `accumImage` → `Film accumFilm` + `Image displayImage` + `displayDirty`; render thread `accumFilm.resize`; UI upload'ta kilit altında `resolve()`, denoise ve upload kilit dışında; export `displayImage`'ı yazar; tam render `renderProgressive` dönüş değerini kaydeder; ton eşleme/pozlama `markDirty` yerine `displayDirty`; CPU dokusu UV (0,0)-(1,1), GL önizleme (0,1)-(1,0); `gpuTexture` silinir. `tests/test_product.cpp` Denoise testleri `Image`/`Film`'e göre güncellenir. Ardından yeni testler: `test_export_roundtrip`, `test_texture_colorspace`; `tests/learning/test_srgb_oetf.cpp` ayrı `photon_learning_tests` hedefinde, ctest etiketi `todo_human`.
  - Sonra Faz 1c (cam: `refractVec` gövdesi TODO(human) olarak kalır, kırmızı `test_snell` learning hedefine), 1d ve 1a.
- **2026-10-06 (oturum 3, "KeyShot'un yerini alacak" büyük geçiş, dal `keyshot-overhaul`):**
  - Windows/MSVC derlemesi ilk kez yeşil: VS 18'in kendi vcpkg'si (`VCPKG_ROOT` oturumda ona çevrilir), testler geçiyor.
  - **Fizik (paralel ajan, birleştirildi):** cam kırılması ters değil, eta² ölçekleme, PBRT-v4 pürüzlü cam + VNDF, kararlı GGX, F0 = 0.08·specular, enerji korunan clearcoat, iletimde |cos| NEE, son köşe, MIS'te ışık seçim olasılığı, max-bileşen Rus ruleti, NaN koruması, Owen-Sobol örnekleyici (üretimde), kesin sRGB OETF, küçük üçgen eşiği, küre teğeti. `refractVec` TODO(human)'ı ve `srgbEncode` TODO(human)'ı kapandı.
  - **Motor:** iptal edilebilir karolar, kayıp-uyanma yarışı kapandı, Scene malzemeleri sahiplenir, BVH tek sefer, ortam ışığı `shared_ptr<const Image>` + döndürme/parlaklık, arka plan (ortam/renk/şeffaf), AOV'ler örnek başına (ek ışın yok, `PathTracer::Li(..., PrimaryHit*)`), kalıcı OIDN cihazı (2.5.1, `third_party/oidn`), AgX + Khronos PBR Nötr, PNG alfa/JPEG çıktısı, `Material::isDelta/evalPdf`, Embree 4 (`engine/embree_accel.*`, kendi BVH yedek), yalın üçgen testli BVH gezinmesi.
  - **Belge katmanı (scene/):** JSON malzeme kütüphanesi (42 preset, dokulu olanlar dahil, kutu eşleme + tekrar), `LightDesc`/`EnvironmentDesc`, kameraya göreli stüdyo preset'leri (6), model içe aktarma, proje v2 (her şey kaydedilir, göreli yollar, atomik yazım), anlık-görüntü geri al, `buildRenderScene`.
  - **Uygulama yeniden yazıldı (src/app, 13 dosya):** UI'ı bekletmeyen `RenderController` (çözünürlük merdiveni + etkileşimde OIDN), motorla render edilen küçük resimler (disk önbelleği), ImGuizmo, yön küpü, imlece doğru zoom, çift tık pivot, seçim/üzerine gelme kutuları, ışık şekilleri, kayıtlı kameralar, malzeme kopyala/yapıştır, asenkron içe aktarma/HDRI, son render penceresi (önizleme, kalan süre, durdur ve kaydet), turntable, `--screenshot` modu. Inter + Lucide, Türkçe arayüz, WIN32 alt sistemi, kullanıcı klasörü `%APPDATA%/PhotonEngine`.
  - **CLI:** `photon_render` proje/model render eder, `--stats` yazar. `bench/scenes/showcase.photon`.
  - **Yorumlar:** her kaynak dosyada Türkçe başlık; özel mantığa açıklamalar. `docs/file-reference.md` başlıklardan üretilir (`scripts/gen_file_reference.sh`).
  - **Ölçüm (i7-6700K, 960×540, 8 sekme, Embree öncesi):** 2.3 M örnek/sn; tek thread profil: kesişim %44, malzeme değerlendirme %27.
- **2026-10-06 (oturum 4, paketleme):**
  - `scripts/package.ps1` → `dist/PhotonEngine-0.1.0-win64.zip` (74 MB, taşınabilir; VC++ CRT uygulama yanında, lisans metinleri `lisanslar/`). Kullanıcı kılavuzu `packaging/KULLANIM.txt`.
  - Paket temiz klasörde denendi: CLI proje/model renderı ve uygulama (`--ui material|object|render|about`) çalışıyor.
  - Düzeltmeler: CLI model modu artık uygulamayla aynı "Ürün Stüdyosu" preset'ini + HDRI'ı kullanıyor ve modeli zemine oturtuyor (önce aşırı pozlanıyordu); `findAssetsRoot/executableDir` `core/platform/path.cpp`'ye taşındı; içe aktarılan model seçili kalıyor (applyStudio seçimi siliyordu); Hakkında'da sürüm (`PHOTON_VERSION`).
  - Not: `--screenshot` çekimleri sırasında pencere odak alır; kullanıcı o an tıklar/yazarsa görüntü bozulur (yanlış alarm olarak hata sanıldı).
- **2026-10-06 (oturum 5, sahne ve kontroller):**
  - `SceneGraph`: `reparent` / `move` / `group` / `ungroup` / `topmost` / `detachFromSource` (dünya konumu korunur, döngü reddedilir); `tests/test_scene_edit.cpp` (7 test).
  - **Veri kaybı düzeltildi:** içe aktarılmış modelin parçası aynı grupta çoğaltılınca kopya projede geometrisiz kaydediliyor, açılışta kayboluyordu. Kopyalanan/taşınan parçaların kaynak bağı koparılır, geometri gömülür.
  - Çoklu seçim (`selNodes` + birincil `selUid`), Ctrl/Shift+tık, Ctrl+A, ↑/↓; sahne panelinde sürükle-bırak, arama (Türkçe harf katlama), F2/çift tık ad (başka satıra tıklayınca kaydeder), ışık sağ tık menüsü, gizle/izole/hepsini göster (H/I/Alt+H), grupla/çöz (Ctrl+G/Ctrl+Shift+G).
  - Tutamaç: pivot seçimin ortası, çoklu nesne, ışık taşıma, adımlı hareket (mıknatıs / Ctrl), yerel/dünya eksen; geri al adımı ilk değişiklikte (önceden ilk kare değişmezse kaçıyordu).
  - Malzeme: "Bağımsız yap" (paylaşılan malzemeyi ayır). Nesne sekmesi çoklu seçimde toplu işlemler.
  - `--ui multi|group|filter|lightgizmo` ekran görüntüsü durumları.
- **2026-10-06 (oturum 6, şekiller, görüntü modları, kompakt arayüz):**
  - `scene/primitives.*`: küp, küre, silindir, koni, düzlem, simit (1 birimlik kutu, taban y=0, dışa bakan sarma; `test_primitives`). Kütüphane → Model'de sürüklenebilir kutucuklar, Ekle menüsü, sahne panelindeki "+". Boyut sahnedeki nesnelerin ortanca boyu (toplam boyuna bağlıyken her şekil bir öncekinden büyük geliyordu).
  - Görüntü modları (`ViewMode`, Z): Render, Kil (`buildRenderScene(..., clay)` → tek mat gri malzeme, yalnız viewport), Katı / Tel kafes / Normaller (`app/raster_view.*`: OpenGL 3.3, 3.x işlevleri glfwGetProcAddress ile, 4× MSAA FBO, hidden-line tel kafes, zemin ızgarası). GPU modlarında ışın izleyici duraklar. "Tel kafes bindir" Render/Kil üstüne.
  - Kompakt tema: 14 px yazı, dar dolgular; malzeme ızgarası 4 sütun; araç çubuğu kutusu düğmelerin gerçek boyutundan (ImDrawList kanalları).
- **2026-10-24 (oturum 7, bulut, "KeyShot/Octane seviyesi" geçişi, dal `ccr-7dde8115-rf4vin`, sürüm 0.2.0):**
  - Linux: vcpkg'siz FetchContent yolu artık `photon_app`'i de derliyor (ImGuizmo commit sabitlemesi + `src/` düzeni, imgui_stdlib, `<cstdint>`); Xvfb altında `--screenshot` ile arayüz doğrulandı.
  - **Hacimler:** `Medium`, ortam yığını, Beer–Lambert, spektral MIS serbest uçuş, HG faz. Cam: soğurma rengi/mesafesi, bulanıklık.
  - **SSS:** Disney `subsurface` (Blender 4 anlamı), Chiang 2016 ters çevirmesi, rastgele yürüyüş, beyaz Lambert çıkış köşesi.
  - **Dispersiyon:** `core/color/spectral.*` (CIE → sRGB, beyaza normalize, önem örneklemeli λ), Cauchy/Abbe.
  - **Metaller:** F82 kenar tonu, Turquin çoklu saçılma telafisi (E tablosu), ölçülmüş n,k'den preset'ler. **İnce film** (Airy, Gulbrandsen tabanı), **pullar** (Voronoi).
  - **Işıklar:** küresel dikdörtgen örnekleme, noktaya özel ışık seçimi (`LightPicker`), O(1) yayıcı pdf, kameraya görünmez alan ışığı (yeni ışıklarda varsayılan), spot + IES (`assets/ies`, prosedürel).
  - **Ortam:** Nishita fiziksel gök + örneklenen güneş konisi, NOAA konum/saat; **gölge yakalayıcı** zemin.
  - **Görüntü:** görüntüleyici (bloom, glare, beyaz dengesi, kontrast, doygunluk, vinyet, renk sapması), çokgen bokeh, gürültü eşikli uyarlamalı örnekleme, dolaylı parlama sınırı; CLI `--noise/--clamp/--time`.
  - **Yuvarlatılmış kenarlar** (integratörde bevel normali) ve **ince duvarlı cam** (+ film; sabun köpüğü).
  - Arayüz: malzeme panelinde tüm yeni bölümler (cam paneli artık preset üzerinden kuruluyor: önceden IOR değişince gelişmiş alanlar kayboluyordu), Ortam'da HDRI/fiziksel gök, Işıklar'da spot/IES, Kamera'da diyafram kanatları, Görüntü'de görüntüleyici. Kütüphanede 5 fiziksel gök hazırı ve ~20 yeni malzeme.
  - Testler 56 → 133 (fırın testleri: saçan ortam, dispersiyonlu cam, ince duvar, beyaz pürüzlü metal; küresel dikdörtgen kareleme; güneş konumu; gölge yakalayıcı; görüntüleyici; uyarlamalı hata).
  - Kod incelemesi düzeltmeleri: keskin/ince duvarlı camın ağırlığı |cos θi|'ye bölünüyor (integratörün kosinüsü iki kez sayılıyordu); düz renk arka planda geçiş (pass-through) ıskası arka planı biriktiriyor; ışın başlangıç ofseti **geometrik** normal boyunca (yumuşak normalli + saçan camda fırın 0.88 → 1.0); Abbe ≥ 10, spektral IOR ≥ 1.0001; `visibleToCamera` eksik proje dosyalarında görünür.
  - Ölçüm: `bench/BASELINE.md` "Linux" bölümü; `scripts/compare_exr.py`; sahneler `scripts/gen_material_scenes.py`.
- **2026-10-29 (oturum 8, bulut, "dünyanın en iyi render uygulaması" + 3B uygulama entegrasyonu, dal `ccr-f83d8156-rqn1yj`):**
  - Eksik analizi: `docs/EKSIK_ANALIZI.md` (öncelikli liste, alternatifler, bu oturumun ölçümleri).
  - **Malzeme:** enerji korunan Principled katmanlama (Kulla–Conty; beyaz plastik fırında 1.58 → 1.00), EON difüz (`diffuseRoughness`), Charlie sheen (`sheenRoughness`), ORM kanal düzeltmesi; `test_bsdf_verification` (chi-kare + fırın).
  - **Görüntü:** piksel filtresi (filtre önem örneklemesi; eski projeler kutu).
  - **Sağlamlık:** pError'lı ışın başlangıcı, tMin = 0, gölge terminatörü (yalnız gölge ışınlarında); ölçek testi.
  - **Işık:** ışık BVH'si + üçgen başına yayıcı (LED şeritte 2.9×); HDRI MIS telafisi (güneşli gökte 6.8×).
  - **Geçişler:** lob × doğrudan/dolaylı + emisyon/ortam + veri geçişleri, çok katmanlı EXR (CLI `--passes`, Render penceresi).
  - **Entegrasyon:** FBX (ufbx v0.23.1) ve Alembic 1.8.12 (+ Imath 3.2.3, CMake ≥ 3.29) içe aktarma; hiyerarşi/ad/instancing, birim/eksen, malzeme eşleme, gömülü doku önbelleği; içe aktarma penceresi, imlecin altına bırakma, son dosyalar.
  - Testler 133 → 157.
  - **Cihaz/mod katmanı (F9.7, RTXPT incelemesinden sonra):** `RenderDevice` (CPU; GPU'lar CUDA sürücüsü dinamik yüklenerek listelenir, arka uç yok), `RenderSession` (Interactive / Final: parti boyu, hedef/süre/yakınsama, AOV/geçiş, denoise). Viewport, son render, turntable ve CLI tek yoldan; CLI `--device`, `--list-devices`; Render penceresinde Cihaz; `--ui finalrender` duman testi. RTXPT doğrudan alınmadı: NVIDIA RTX SDKs lisansı, Windows/D3D12, sürücü 595.71+ (GTX 1080'de çalışmaz). Testler → 165.
  - **Doğrulama:** Embree + OIDN derlemesi, ASan + UBSan + LSan temiz; Embree ile kendi BVH aynı görüntü (relMSE 3e-5).
  - **3ds Max / Maya / Blender:** `integrations/` (canlı bağlantı betikleri, ortak istemci + `sync_client.py`), `app/live_link.*` (127.0.0.1, 128-bit jeton, JSON satırı, yerinde güncelleme), `scene/dcc_convert.*` + `core/platform/process.*` (kabuksuz süreç, zaman aşımı), FBX kamera/ışık/kamera animasyonu (`ImportExtras`), `scene/camera_animation.*` + zaman çizelgesi, `.photonpack` (`core/io/zip`, `scene/mesh_binary`, `scene/package`).
  - **Kamera ve ışık araçları:** `placeLightForHighlight` (document), Kelvin (`temperatureColor`, `LightDesc.temperatureK`, proje `"temperature"`), lens kaydırma (`setShift`; GPU izdüşümünde de), iki noktalı perspektif, kompozisyon kılavuzları ve çıktı kadrajı.
  - **Gerçek zamanlı mod (Faz 8):** `scene/realtime_scene.*` (ortam pişirme, HDRI güneşi ayıklama, SH9, ışık listesi, gölge izdüşümü, ton LUT'u) + `app/raster_view.*` (`ViewMode::Realtime`, PBR shader, 2×2 PCSS gölge atlası, cam atlası, arka plan, cam iki geçiş). Ayrıntı `docs/architecture.md` §2c. Testler → 203.
- **2026-10-30 (oturum 8 devamı, sürüm 0.3.0):**
  - **Windows CI ve otomatik sürüm:** `.github/workflows/windows.yml` (windows-2025, MSVC, vcpkg'siz `fetch-release` + `fetch_deps.ps1`; her push'ta derle, test, `package.ps1`, paketlenmiş CLI ile duman testi, zip + SHA-256 artifact; `v*` etiketinde ayrı iş `gh release create`, notlar `docs/releases/<etiket>.md`, etiket = CMake sürümü denetimi). `package.ps1` hem vcpkg hem FetchContent derlemesiyle çalışır; lisansı bulunamayan bileşende durur; `integrations\` pakete girer. MSVC `/bigobj`.
  - Windows'a özel kod yolları MinGW-w64 ile sözdizimi denetiminden geçirildi (`-fsyntax-only -Wvla -Wpedantic`, 128 dosya temiz); MSVC'nin kendisi CI'da.
  - GitHub Pages (`docs/index.html`, main'den yayınlanıyor): 0.3 bölümü, gerçek zamanlı görünüm, İndir düğmeleri (`releases/latest`), güncel yol haritası sayıları.
- **2026-11-06 (oturum 9, yerel Windows, kesikler + veri güvenliği):**
  - Bu makinede ilk temiz kurulum: `fetch_deps.ps1` + `cmake --preset fetch-release` (vcpkg gerekmiyor, ~7,5 dk). Tüm testler yeşil, photon kodunda 0 MSVC uyarısı; bu yüzden `/WX` her yerde varsayılan açık (F0.9). tinyexr C4702'si `image_io.cpp`'de susturuldu. CI 2026-11-02'de zaten yeşildi, "Windows'ta derlenmedi" notu eskimişti.
  - **Alfa kesikleri:** `Material::opacity`, Disney'de çarpan + `opacityMap`. Mevcut ince duvarlı cam mekanizması kullanıldı: gölge ışını `shadowTransmittance` ile (kesik varsa yavaş yol), kamera/sekme ışını `passesCutout` ile stokastik geçiş; Embree filtresi gerekmedi, iki kesişim arka ucu aynı kodla çalışıyor. Maske: dosyanın alfası, yoksa gri (doğrusal). Proje/preset/paket kalıcılığı. glTF `alphaMode`/`alphaCutoff`, baseColor alfası. FBX: `opacity` + klasik `TransparentColor`/`TransparencyFactor` (eskiden malzemeyi cama çeviriyordu). Gerçek zamanlı: alpha hashing, gölgede 0.5 eşiği. Arayüz: Temel > Opaklık, Dokular > Opaklık.
  - **Veri güvenliği:** otomatik kayıt (`tickAutosave`, 120 sn, anlık görüntü + arka plan yazımı), çökme kurtarma sorusu, kaydedilmemiş işte çıkış/yeni/aç onayı (eskiden pencere kapanınca iş sessizce gidiyordu). `scripts/smoke_recovery.ps1` gerçek uygulamayla uçtan uca dener (GPU ister, CI'da yok).
  - Temizlik: kullanılmayan `quaternion.h` silindi (F1.26). F6.9, F7.1 kutuları gerçeğe getirildi.
  - **Dikkat:** GitHub'da etiket ve sürüm yok; sitenin İndir düğmeleri `releases/latest` adresine gidiyor. `v0.3.0` etiketi atılırsa CI paketi üretip yayımlar.
  - Bu makinede `gh` ve Python yok; GitHub sorguları `Invoke-RestMethod` ile.
- **2026-11-26 (oturum 10, bulut, v0.4.0 + v0.5.0 Stüdyo Prodüksiyon Sprinti, dal `feat/v0.5.0`):**
  - **M1 — Temeller, OpenPBR & Kompakt Mipmap:** Birleşik OpenPBR / glTF 2.0 (`ior`, `specularTransmission`, `coatIor`, `coatTint`, `sheenColor`), 8-bit kompakt mipmap dokular (~%83 bellek tasarrufu) ve Ray Cone LOD (`TextureMipMap`, RTG §20).
  - **M2 — BLAS/TLAS Instancing, Görünürlük, Işık/Gölge Bağlama & Motion Blur:** Embree 4 + CPU `SceneInstance` BLAS/TLAS instancing, nesne başına ışın görünürlük maskesi (`VisCamera|Diffuse|Glossy|Transmission|Shadow`), `LightLinkSet` ışık ve gölge bağlama, kamera + nesne doğrusal hareket bulanıklığı (`TransformTrack`, enstantane açısı).
  - **M3 — Prodüksiyon Geçişleri & Path Guiding:** Psyop Cryptomatte 1.2.0 (`CryptoObject`/`CryptoMaterial` + MurmurHash3-32 manifest), ışık grupları (`LG_*` EXR katmanları), Müller 2017 SD-Tree Path Guiding (`GuidingField`).
  - **M4 — GPU Engine v2:** Vulkan SDK derleme bağımlılığı olmadan dinamik yükleyicili (`vulkan_abi.h`) Vulkan 1.1 Compute SAH BVH2 + 4 aşamalı Wavefront + `VK_KHR_ray_query` Donanım RT shader'ları (önceden derlenmiş SPIR-V başlıkları repoda), eşzamanlı `HybridDevice` (GPU+CPU) ve artımlı `updateScene(Materials|Lights|Transforms)` + FNV-1a BLAS önbelleği.
  - **M5 — Gerçek Zamanlı OpenGL 3.3 Viewport v2:** Heitz 2016 64×64 LTC dikdörtgen alan ışıkları (`ltc_lut.*`), Spot IES 1D dokulu atlas, Jimenez 2016 GTAO + çift yanlı bulanıklaştırma, 5 seviyeli Hi-Z SSR, 5 seviyeli Jimenez/Karis HDR Bloom ve CPU ile birebir GPU Imager + 64³ ToneLut kompoziti.
  - **M6 — Stüdyo UX & v0.5.0:** `Ctrl+K` Türkçe bulanık aramalı Komut Paleti (40+ eylem), canlı viewport performans HUD'u (`Vulkan RT/WF/Compute` / `Hibrit` / `CPU`, M örnek/sn, VRAM, bayraklar), Özellikler ve Render panellerinde OpenPBR, ışın görünürlüğü, ışık/gölge bağlama, ışık grubu, Motion Blur, Path Guiding ve GPU modu denetimleri. Sürüm `0.5.0`.
- **2026-11-27 (oturum 11, bulut, yol haritası Adım 1 "kalite kanıtı", dal `claude/project-thread-zlqmmf`):**
  - Kullanıcı hedefi: KeyShot/Octane/V-Ray'i geçen, en yeni standartları destekleyen, kullanımı kolay motor; ticarileşme sonra. 4 adımlı plan onaylandı: 1) kalite kanıtı → 2) standartlar (OpenUSD, MaterialX/OpenPBR, OCIO/ACES 2, glTF, OpenVDB, Hydra) → 3) donanım yükseltmesi sonrası GPU (Vulkan RT ana yol, ReSTIR DI, GPU OIDN, OptiX isteğe bağlı) → 4) kullanım kolaylığı + CAD (STEP/IGES, 3DM).
  - `bench/reference/`: Mitsuba 3 ve Cycles ile aynı sahne karşılaştırması, `REPORT.md`. Photon yansız (Cornell difüz/kostik oran 0.9999/1.0000, gürültü tabanında); pürüzlü metal Mitsuba'dan %12 parlak (Kulla–Conty), Cycles çoklu saçılmalı GGX ile %0.3. Cycles'a göre eşit sürede 1.2–2.2× daha temiz.
  - Hızlandırma: Sobol örnekleyici bit bit aynı hızlı sürüm (profilde %28 → %11), Lambert, satır içi `getPixel`, yoğunluğu 0 ortam sahneye girmez → 4 iş parçacığında +%17–37.
  - F2.8 altın görüntüler Mitsuba referanslı. Linux için `scripts/fetch_deps.sh` (Embree + OIDN). Görev listesi M1–M6'ya göre işaretlendi; yeni maddeler F2.16–F2.18.
- **2026-11-27 (oturum 12, bulut, yol haritası Adım 2a "OpenUSD", aynı dal, ikinci PR):**
  - OpenUSD 26.11.1 kaynaktan, monolitik `usd_ms` (Python/Hydra/araçlar kapalı); `scripts/build_usd.ps1` (CI, önbellekli) ve `build_usd.sh`. USD, motorun bağlandığı TBB'nin başlıklarıyla derlenmeli (ABI): oneTBB 2023.1.0 `third_party/tbb`'de sabit.
  - `src/io/usd_loader.cpp`: sahne birleştirme, birim/eksen, mesh/şekil/örnekleme, UsdPreviewSurface + MaterialX OpenPBR/Standard Surface/glTF PBR, UsdLux, DomeLight (USD latlong'u Photon'un aynası), kameralar. Uygulama kubbe ortamını ışık tercihiyle birlikte alır.
  - Malzeme modeli: yalıtkan speküler ağırlığı (F7.14). Referans sahneler `.usda` olarak da üretiliyor (`refscenes.py to_usd`), aynı Mitsuba eşiklerini tutuyor.
- **2026-11-27 (oturum 13, bulut, yol haritası Adım 2b "şekilli ışıklar", aynı dal, üçüncü PR):**
  - F2.17: tek yüzlü alan ışıkları (yeni ışıklar tek yüzlü; anahtarı olmayan eski projeler çift yüzlü açılır), disk (elips), küre (yarıçaplı nokta ışık, koni örneklemesi) ve tüp (açık silindir, görünür yarım şerit) ışıkları. Analitik şekiller `geometry/disk.*`, `cylinder.*`; ışıklar `lights/shape_lights.*`. Sahneye tek yüzlü siyah Lambert yayıcı olarak bağlanır.
  - Vulkan: GpuPrim bit 4 disk, bit 5 silindir (ikincil BVH); GpuLight tür 5 disk, 6 küre, 7 tüp; malzeme bayrağı bit 3 tek yüzlü yayım. SPIR-V başlıkları `scripts/compile_shaders.sh` (glslangValidator 15) ile yeniden üretildi.
  - Küre ve silindir kesişiminde pbrt-v4 ayırtacı (F6.11): uzak küçük küre ışığının kenar ışınları ıskalanıyordu.
  - USD: Rect/Disk/Sphere/CylinderLight birebir (yaklaşık uyarısı kalktı). Test verisindeki `inputs:treatAsPoint` yanlıştı: bu OpenUSD sürümünde öznitelik ön eksiz `treatAsPoint`.
  - Mitsuba altın sahnesi `shape_lights` (.photon + .usda): oran 1.0002, medyan 0.0027, p95 0.0092. Çift yüzlü ışık oranı 1.105 yapardı.
- **2026-11-28 (oturum 14, bulut, aynı dal, dördüncü PR):**
  - F9.10 GPU malzeme eşitliği: GLSL Disney/OpenPBR BSDF CPU modelinin karşılığı oldu (EON, F82, çoklu saçılma, Kulla–Conty katmanları, Charlie sheen, specular ağırlığı, geçirgenlik, VNDF). Mikro-yüzey enerji tabloları CPU'dan binding 20 ile yüklenir. `VulkanV2.DisneyLobesMatchCpu`: 15 malzemede fark %27'den (pürüzlü metal) %0,5'in altına indi. Cam (ayrı `Dielectric`) zaten %0,5 içindeydi.
- **2026-11-28 (oturum 15, bulut, aynı dal, beşinci PR):**
  - MaterialX 1.39.5 (Apache-2.0): `build_usd.{sh,ps1}` Core + Format'ı statik derleyip USD'yi `PXR_ENABLE_MATERIALX_SUPPORT=ON` ile yeniden derler; usdMtlx eklentisi `.mtlx`'i UsdShade'e çevirir, standart kütüphane `usd/usdMtlx/resources/libraries`'e gelir. `usd_ms` MaterialX sembolü dışa vermez, motorun kendi statik kopyası çakışmaz.
  - `io/mtlx_graph.*`: 2B IR (temel düğümler, OSL kökenli gürültüler, HSV), pişirme (doku uzayı ya da ağ UV'si, en çok 4K, prosedürel 1K). `io/mtlx_library.*`: nodedef varsayılanları, alt grafik açma, sabit koşullu dalları katlama (switch → place2d tek dal).
  - `usd_loader`: `readParam` önce doğrudan doku okuyucusunu dener, tanımadığı ağı pişirir; yalnız sayı istenen girişte doku ortalaması. Pişmiş dokular `cacheDerivedImage` ile EXR (PIZ: stb'nin zlib'iyle ZIP'ten ~4 kat hızlı); anahtar grafiğin yapısal özeti (`Graph::hash`, görüntü anahtarında değişiklik zamanı) + çözünürlük: önce `planOnly` plan ve 128² ortalama, tam pişirme yalnız önbellekte yoksa. `loadMaterials` (geometrisiz) → uygulama `.mtlx`'i bırakınca kütüphanenin "MaterialX" kategorisine ekler; eşit döşeme malzemenin doku ölçeğine, ötelemeli döşeme ağ UV'sinde dokuya.
  - Düzeltmeler: doğrudan okuyucuda `tiledimage` `uvoffset` işareti (MaterialX: st·tiling − offset); `MaterialPreset` metalik haritasını taşır; `DisneyMaterial::loadMap` uzantıya göre okuyucu seçer (EXR'de boş hata satırları yok) ve aynı dosyayı kullanan malzemeler görüntüyü paylaşır (zayıf işaretçili önbellek; anahtar yol + kodlama + değişiklik zamanı + boyut); usdMtlx'in look kopyaları (`Looks/L/Materials/X` → salt başvuru) kütüphaneye girmez. MaterialX'in satranç takımı örneği 31 → 12 sn (önbellekle 8.5 sn).
  - Testler: `test_materialx.cpp` (16) ve doku paylaşımı (`DisneyMaterial.MaterialsShareLoadedTextureFiles`): IR, standart kütüphane (checkerboard, hsvadjust, colorcorrect, place2d), USD'de pişirme, USD'den `.mtlx` başvurusu, tek başına `.mtlx`, look kopyaları, pişmiş doku önbelleği, uyarıda düğüm adı.
- **2026-11-28 (oturum 16, bulut, aynı dal, beşinci PR'ın ikinci commit'i):**
  - F7.18 OpenColorIO 2.6.0 (BSD-3): `build_ocio.{sh,ps1}` paylaşılan kitaplık, OCIO'nun kendi bağımlılıkları gömülü (`OCIO_INSTALL_EXT_PACKAGES=ALL`), lisansları `third_party/ocio/licenses` → paket `lisanslar/ocio-*.txt`. CI önbellekli, duman testi `--tonemap aces2`.
  - Ton eşleme `ACES2` (yerleşik `ocio://cg-config-v5.0.0_aces-v2.1_ocio-v2.6`, sRGB ekran, "ACES 2.0 - SDR 100 nits (Rec.709)") ve `Ocio` (kullanıcının config/ekran/görünüm/look'u). ACES 2'nin CPU maliyeti ~0.5 µs/piksel: viewport ve küçük resimler 97³ log2 LUT (ortalama 0.07/255, çok doygun mavide ~12/255), PNG/JPEG kaydı OCIO'nun kendisi (satır başına `std::thread`; paylaşılan havuzun içinden çağrılabildiği için havuz değil).
  - Doku renk uzayları: USD özelliğinin `colorSpace` meta verisi; usdMtlx MaterialX belgesinin `colorspace`'ini katmanın `customLayerData["colorSpace"]`'ine yazar (özellikte yok). Renk sabitleri de çevrilir. ACEScg (1,0,0) → Rec.709 (1.705, −0.130, −0.024).
  - `ToneMapOperator` sırası korunur (eski projeler aynı açılır); yeniler `Linear`'dan sonra. Proje dosyasında `render.ocio`. `"aces"` kimliği ACES 2'yi seçer, eski eğri `aces1`.
- **2026-11-29 (oturum 17, bulut, aynı dal, beşinci PR'ın üçüncü commit'i):**
  - F7.9 glTF yükleyicisi baştan yazıldı: `GltfLoader::loadModel` → `ImportedModel` (hiyerarşi, adlar, paylaşılan geometri); eski `load` aynı parça sırasında dünya uzayına düzleştirir. Proje dosyasında kaynak grubuna `"layout": 2`; anahtarsız eski projeler `ModelImportOptions::legacyFlatGltf` ile düz açılır, `SceneNode::legacyFlatImport` yeniden kayıtta korunur.
  - Yeni bağımlılıklar: meshoptimizer 1.3 (MIT, yalnız çözücü kaynakları), Draco 1.5.9 (Apache-2.0, `DRACO_GLTF_BITSTREAM`), libwebp 1.6.0 (BSD-3, yalnız `webpdecoder`; `image_io` imzadan tanır, uygulamanın doku seçicileri `.webp` kabul eder). Hepsi FetchContent, statik.
  - Düzeltilen hatalar: `KHR_texture_transform` dönüşünde README'deki GLSL'i izlemek Khronos testinde oku "Error"a çeviriyordu (R = [[cos, sin], [−sin, cos]] doğru); meshopt çözülmüş tamponu `cgltf_free` de bıraktığı için çift `free` (sahiplik cgltf'e, `malloc`); taban rengi faktörü 8 bit sRGB görüntüye geri yazılıp yeniden nicemleniyordu (artık kayan noktalı EXR); faktörü 0 olan dokulu girişler boşuna "ortalama" uyarısı veriyordu.
- **2026-11-30 (oturum 18, bulut, yol haritası Adım 2g "Hydra", aynı dal, yedinci PR):**
  - F7.23 hdPhoton Hydra render delegesi (`src/hydra/`): paylaşımlı eklenti + plugInfo.json, başsız sürücü (`photon_render --hydra`, testler). USD artık Hydra + UsdImaging ile derleniyor; Hydra'nın pxOsd'si için OpenSubdiv 3.6.1 (statik, `third_party/opensubdiv`). İçe aktarıcının çeviricisi paylaşıma açıldı (`io/usd_convert.h`): malzeme ağları bellek içi UsdShade'e, ışıklar bellek içi UsdLux'a geri yazılıp aynı kodla çevrilir. 4 golden sahne Hydra'dan Mitsuba eşiklerini tutuyor; hacim içe aktarıcıyla eşlik testinde.
  - Tuzaklar: USD 26.11 `retainedDataSource.h` C++20'de derlenmez (DR 2237) → `renderer_plugin.cpp` C++17 nesne kitaplığında; eklenti sınıfı global ad alanında (TfType adı); sahne indeksi malzeme düğüm adlarını göreli verir ve uç bağlantısının çıkış adı boş gelebilir; `executableDir()` Linux'ta artık `/proc/self/exe`.
- **2026-12-03 (oturum 19, bulut, yol haritası Adım 4a "CAD", aynı dal, sekizinci PR):**
  - Kullanıcı Adım 3'ten (GPU hızı, donanım bekliyor) önce Adım 4'ü seçti: kolaylık + CAD. Sıra: STEP/IGES → Rhino .3dm → kullanım kolaylığı.
  - F4.19 STEP/IGES içe aktarma (`src/io/cad_loader.cpp`), Open CASCADE 8.0.2 yalnız gereken araç takımlarıyla (`BUILD_ADDITIONAL_TOOLKITS=TKDESTEP;TKDEIGES;TKXCAF;TKMesh`, tüm modüller kapalı → 25 TK kitaplığı; TKXCAF görüntüleme takımlarına bağlı ama OpenGL/FreeType'sız derlenir).
  - Tuzaklar: OCCT 8'de `TDF_LabelSequence` gibi typedef'ler kalktı (`NCollection_Sequence<TDF_Label>`), tutamaç `occ::handle<T>`; OCCT renkleri doğrusal saklar (dosyanın sRGB'si okurken çevrilir); okuyucu ayarları süreç genelidir (yüklemeler mutex'le sıralı); belgenin birimi okumadan önce mm'ye sabitlenmezse geometri `xstep.cascade.unit` genel ayarına göre gelir.
  - F4.21 Rhino `.3dm` (`src/io/rhino_loader.cpp`, openNURBS v9.1 statik; B-rep üçgenleme `src/io/brep_mesher.cpp` ile OCCT'de, STEP ile ortak kalite). PR #16'ya eklendi.
  - Tuzaklar: openNURBS CMake'i `OPENNURBS_EXPORTS`'u hep tanımlar → statik bağlamada `ON::Begin()` sınıf kimliklerini bağlamaz, okuyucu nesneleri tanımaz (`linkClassIds()`); MSVC'de `/DWIN32` kaldırılmalı ve `../rhino4/SDK/Visualizers/opennurbs.natvis` bulunmalı (boş dosya yazılır); zlib ↔ OpenNURBS bağlama döngüsü; `GetNurbForm` 2 dönerse kırpmalar yeni parametreye eşlenmeli; OCCT kutuplarda (küre) 4 manifold olmayan kenar bırakır, doğal OCCT küresinde de; UV'siz SubD'de doku köşe pikseli (çoğu zaman siyah) okunur → paketli SubD UV'si; bulut makinesinde `-j` varsayılanı belleği aşıyor (`-j 3`).
- **2026-12-04 (oturum 20, bulut, yol haritası Adım 4c "kullanım kolaylığı", PR #16 birleşmesini bekleyen yeni dal):**
  - KeyShot / V-Ray / Octane karşılaştırmasıyla ilk iş seçildi: varyasyonlar + toplu render (ürün görselinde en sık iş: aynı model birkaç renk seçeneğiyle).
  - F4.22 varyasyonlar (`scene/look.*`, `app/looks.cpp`, Özellikler → Varyasyonlar sekmesi). Kullanıcıya görünen ad "Varyasyon": "Görünüm" zaten görüntü modu ve OCIO görünümü için kullanılıyor.
  - Tuzaklar: toplu render dosya adları `std::filesystem` ile değil dizgeyle bölünür (Windows'ta `/` → `\` olup test ve kullanıcının yazdığı yol bozulmasın); uygulama varyasyonu kopyasız uygular (`copyMaterials=false`) çünkü `startFinalRender`'ın yalıtılmış sahnesi malzemeleri zaten kopyalar ve geri yükleme birebir olmalı.
  - F4.24 etiketler (PR #17 birleşti, PR #18): etiket malzemeye ait (nesne uzayı), render'da `LabeledMaterial` + `Material::resolveAt`. Kullanıcıya görünen ad "Etiket".
  - Tasarım kararları: ayrı bir BSDF karışımı yerine kesişimde malzeme seçimi, çünkü alttaki malzemenin delta lobları, ortam takibi ve gölge geçirgenliği bozulmadan kalır; kısmi kapsama noktanın karmasıyla seçilir ki NEE ve BSDF aynı noktada aynı malzemeyi görsün. Malzemeyi değiştiren her yol (cam düzenleme, tür, kütüphaneden bırakma, yapıştırma) etiketleri yeni malzemeye taşır.
  - F4.26 malzeme şablonları (PR #18 birleşti, PR #19): parça / grup / kaynak malzeme adından kütüphane malzemesine kurallar. Kullanıcıya görünen ad "Malzeme şablonu".
  - Tasarım kararları: varsayılan eşleşme "bütün kelime" (içerir değil), çünkü CAD adlarında "cam" ↔ "Camera", "pin" ↔ "spinner" gibi yanlış eşleşmeler kullanıcıyı şablondan soğutur; Türkçe çoğul/iyelik ekleri yalnız son kelimede kabul edilir. Yükleyiciler kaynak malzeme adını `SceneNode::sourceMaterial`'a yazar (CAD'de renk `#RRGGBB`, çünkü STEP montajlarının çoğunda malzeme adı yok, renk var). İçe aktarılan dosyanın kök grubu grup adlarına katılmaz (adı dosya adıdır, her parçayı yakalardı).
  - Tuzak: tinyobj'nin etkin malzemesi `o` nesneleri arasında sürer; OBJ'de adsız şekil (kendi `usemtl`'i yoksa) bir önceki malzemeyi alır.
  - F4.28 patlatılmış görünüm (PR #19 birleşti, yeni PR): montaj grubunda ayar, parçalarda `explodeOffset`. Kullanıcıya görünen ad "Patlatılmış görünüm", kaydırıcı "Açıklık".
  - Tasarım kararları: ayrı bir "görüntüleme ötelemesi" katmanı yerine öteleme `localTransform`'a yazılır ve ayrıca hatırlanır, çünkü render, seçim, gizmo, GPU ve gerçek zamanlı modlar bir şey bilmeden çalışır ve öteleme her zaman geri çıkarılabilir. Kayma yalnız orantılı olsaydı gövdeye yakın ince parçalar (ön cam, kapak) neredeyse ayrılmıyordu (ilk ekran görüntüsü); montaj boyutunun %20'si sabit aralık eklendi. Animasyon kare başına sahneyi yeniden kurar ama kullanıcının sahnesine değil, özel kopyasına dokunur.
  - F4.30 kütüphane büyütme (PR #20 birleşti, yeni PR): kullanıcı karar kartında "Kütüphaneyi büyüt"ü seçti. 187 dokusuz malzeme betikle üretildi (toplam 248), arama + İngilizce etiketler + favoriler.
  - Tasarım kararları: üretilen malzemeler JSON olarak depoda (çalışma anında üretim yok), böylece kullanıcı ve şablonlar kimliklere güvenebilir ve dosyalar elle düzeltilebilir. Arama malzeme şablonlarının `foldName`'ini kullanır ki "çelik" / "celik" / "ÇELİK" her yerde aynı davransın. Küçük resim kontrol sayfası (248 malzeme) renkli cam, sıvı ve mücevherlerin 2 m çaplı önizleme küresinde siyah çıktığını gösterdi (fiziksel olarak doğru, mesafeler mm–cm); kart küçük resminde mesafe küre çapına eşlenir, render ve seçili malzeme önizlemesi gerçek değerle kalır.
  - Engel: bu bulut ortamının ağ politikası api.polyhaven.com, dl.polyhaven.org ve ambientcg.com'u engelliyor (403), dokulu CC0 malzemeler ve HDRI'ler indirilemedi (F4.31).
  - Tuzak: `"\x01fav"` gibi bir dizgede `\x` kaçışı sonraki onaltılık harfleri de yutar (`\x01fa`) → `"\x01" "favorites"`. GCC 13 `-O3`'te `vector<string>::insert(begin() + 1, …)` yanlış `-Warray-bounds` uyarısı veriyor (`-Werror`) → `push_back` ile kur.
- **2026-12-28 (oturum 21, yerel Windows, RTX 3070, `feat/studio-ui-pbr`):**
  - Kullanıcı isteği: Corona, V-Ray, KeyShot, Lumion ve Marmoset ile boy ölçüşen arayüz; yerleştirme ve UV'nin kolaylaşması; kendi penceresi, logosu ve açılış ekranı; kendi malzemeleri ve tam PBR. Araştırma ve madde madde durum: `docs/RAKIP_ARAYUZ_ARASTIRMASI.md`. Yapılanlar F4.35–F4.42. Açık kalan: bulut malzeme kütüphanesi (barındırma ve içerik lisansı kararı kullanıcıda).
  - Yol üstünde düzeltilen hatalar: normal haritasının yönü ve gürültü gidericiye giden normal; kutu eşlemede arka yüz; wavefront GPU yolunun opaklık haritasını yok sayması; küçük sahnelerde sabit ışın ofsetleri; GPU'da renkli camın yansımasının boyanmaması ve yaklaşık Fresnel; "Otomatik" cihazın adının yanlış yazılması.
  - Tuzaklar: motorun UV'sinde v üstten aşağıdır (glTF), MaterialX'te alttan yukarı: matris çevrilmeden yazılırsa döndürülmüş doku ters döner. MaterialX'te veri dokusunun renk uzayı `none`'dır, `raw` resmî kod üreticide hata verir. Specular/Parlaklık dönüşümünde F0 < 0.04 ayrı daldır (metal payı 0), yalnız kökü kenetlemek yetmez. Dışa aktarılan çizge resmî MaterialX 1.39.6 ile doğrulandı ve motorun formülleriyle sayısal karşılaştırıldı (fark ≤ 4e-6).
  - Shader değişince `scripts/compile_shaders.ps1`; ilk çalıştırma sürücünün derlemesi yüzünden bir kez yavaştır.
  - GPU çekirdeklerinin sürücü derlemesi ~27 sn'dir ve neredeyse tamamı `shade` çekirdeğidir (koşut derlemenin faydası yok). NVIDIA'nın önbelleği program dosyasına bağlıdır, her derlemede sıfırlanır; bu yüzden `KernelCache` (`engine/vulkan_kernel_cache.*`) derlenmiş çekirdekleri `gpu_cache`'e yazar (ilk çalıştırma 29.5 → 2.3 sn). Hazırlık sürerken CPU çizer (`RenderDevice::prepare`).
  - Bölge render çekirdekleri değiştirmez: `CropCamera` alt dikdörtgenin ışınlarını tam karedekiyle aynı üretir.
- **2026-12-29 (oturum 21 devamı):**
  - Kullanıcı: kendi haritalarını Marmoset gibi atıp malzeme yapamıyor; önizlemede 3B test objesi istiyor. Yapılan F4.43.
  - Neden: Gezgin'den sürüklerken ImGui'nin imleci -FLT_MAX'tır, `processDrops` ise `NewFrame`'den önce `io.MousePos` okuyordu; atölyeye ya da yuvaya bırakılan dosya hiç tanınmıyor, seçili parçanın taban rengine gidiyordu. Duman testleri olayı doğrudan `onDrop`'a verdiği için görmemişti; `FileDrag::simulate` artık Windows'un nesnesini (CF_HDROP) kayıtlı hedefe verir.
  - Aynı oturumda bulunan eski hata: atölye odaktayken viewport'un durması GPU ton eşlemede çalışmıyordu (`m_viewTex` boş kalıyor).
  - Tuzak: `SHCreateDataObject`'e klasörsüz tam PIDL verilince CF_HDROP boş gelir; `IShellItemArray` → `BHID_DataObject` kullan.
- **2027-01-01 (oturum 22, dal `nihai-surum`):**
  - Kullanıcı: "en nihai hali", kendiliğinden sürüm, daha iyi sayfa, gerçekçiliğin kanıtı, taşınabilir sahne, kostik / kir / parmak izi sınayan ayrıntılı sahne.
  - **Sürüm:** main'e birleşen iş pakete giren bir dosyayı değiştirdiyse sürüm numarası commit başlıklarından hesaplanır ve yayımlanır (`scripts/release.py`, `windows.yml`).
  - **Paket:** `.photonpack` başka bilgisayarda arayüzsüz render edilir (`--pack`, `--info`, `--frames`, `--resume`, `--video`); yabancı paket kendi klasörünün dışındaki dosyaya ulaşamaz.
  - **Kostik:** GPU'da ilerlemeli foton haritası. CPU'da yok (taslağı: `path_tracer.cpp` Li döngüsünde toplama, `renderer.cpp` parça döngüsünde foton atma).
  - **Kir ve aşınma**, camla ortak yüzeyli sıvılar; GPU'da gölge terminatörü ve siluet düzeltmesi (CPU'nun ön/arka kararı artık geometrik normalden).
  - **Kanıt:** `bench/photo` (gerçek fotoğraf ↔ render; kupa 22,9 dB, elma ve oyun kolu fotoğraftan parlak), `bench/gallery` (ücretsiz sahneler, sofra, film).
  - Tuzaklar: foton haritalı sahnede 8 GB kartta aynı anda ikiden fazla render süreci belleği doldurup hepsini durdurur. Media Foundation'ın `MF_MPEG4SINK_MOOV_BEFORE_MDAT` ayarı bozuk MP4 üretir; dizin elle başa alınır. HDRI arka planı aynalıydı (düzeldi).
- **Sıradaki adımlar:**
  - CPU'da kostik foton haritası; elma ve oyun kolundaki parlaklık farkı (tek pürüzlülük yetmiyor, doku olarak kestirim).
  - Adım 4 sürüyor: STEP/IGES, Rhino .3dm, varyasyonlar, etiketler, malzeme şablonları ve patlatılmış görünüm tamam; kütüphane büyütme (F4.30) yapıldı; sıradaki adaylar: ilk açılışta örnek sahne + kısa rehber, ürün sunum kamera hazırları / turntable sihirbazı. CAD'de kalanlar F4.20, varyasyonlarda F4.23, etiketlerde F4.25, şablonlarda F4.27, patlatmada F4.29, kütüphanede F4.31.
  - Adım 2 tamam (OpenUSD, şekilli ışıklar, MaterialX, OCIO/ACES 2, glTF, OpenVDB, Hydra). Adım 3 (GPU hızı) donanım yükseltmesinden sonra. Hydra'da kalanlar F7.24. glTF'te kalanlar F7.20 (KTX2, emisyon dokusu, varyant seçimi, animasyon). MaterialX'te kalanlar F7.17 (3B düğümler için vuruş başına değerlendirme), renk yönetiminde kalanlar F7.19 (cICP/ICC, ACEScg render uzayı). Mesh yayıcılar hâlâ çift yüzlü.
  - GPU'da kalan malzeme özellikleri (F9.11): anizotropi, normal haritası, ince film, pullar, SSS.
  - Gerçek 3ds Max / Maya / Blender ile canlı bağlantı ve doğrudan açma denemesi (bu ortamda yok); Windows'ta `CreateProcessW` yolu.
  - Gerçek zamanlı mod: TAA (zamansal kenar yumuşatma) ve GPU Katı modunda doku/ışık desteği.
  - OIDN ile yeni sahneler (SSS kanal gürültüsü) denenmeli; yüksek performanslı RTX/RDNA kartlarda Vulkan RT benchmark ölçümü ve `bench/BASELINE.md` güncellemesi.
  - Pullar ve kutu eşleme dünya uzayında (nesne hareket edince kayar) → nesne uzayı.
  - Tutamaç sürüklenirken Esc ile iptal (şimdilik Ctrl+Z).
  - Kurulum paketi (Inno Setup, makinede yok), kod imzalama, log + çökme dökümü.
  - TODO(human) öğrenme maddeleri önceki oturumda kullanıcı isteğiyle tamamlandı; istenirse ilgili fonksiyonlar egzersiz olarak yeniden boşaltılabilir.

## Kaynaklar (CG/CGI pipeline)

| Aşama | Kaynak | |
|---|---|---|
| ışın izleme, örnekleme, BSDF, ışık taşıma, hızlandırma, GPU | [PBRT 4. baskı](https://pbr-book.org/4ed/contents) | ücretsiz |
| ışın izleme, Monte Carlo | [Ray Tracing in One Weekend serisi](https://raytracing.github.io/) | ücretsiz |
| hızlandırma yapıları | [How to Build a BVH (Jacco Bikker, 9 bölüm) + TinyBVH](https://jacco.ompf2.com/2022/04/13/how-to-build-a-bvh-part-1-basics/) | ücretsiz |
| matematik, rasterizasyon, geometri, animasyon | [CMU 15-462/662 (Keenan Crane)](http://15462.courses.cs.cmu.edu/) | ücretsiz |
| matematik, rasterizasyon, ışın izleme | [Scratchapixel](https://www.scratchapixel.com/) | ücretsiz |
| rasterizasyon, gerçek zamanlı | [LearnOpenGL](https://learnopengl.com/) | ücretsiz |
| ışık taşıma, MIS | [Veach tezi (1997)](https://graphics.stanford.edu/papers/veach_thesis/) | ücretsiz |
| BSDF, malzemeler | [SIGGRAPH Physically Based Shading notları](https://blog.selfshadow.com/publications/) | ücretsiz |
| GGX örnekleme | [Heitz 2018, VNDF](https://jcgt.org/published/0007/04/01/) | ücretsiz |
| QMC örnekleme | [Burley 2020, hash tabanlı Owen karıştırma](https://jcgt.org/published/0009/04/01/) | ücretsiz |
| sağlam ofset, ışın konisi, terminatör | [Ray Tracing Gems I ve II](https://www.realtimerendering.com/raytracinggems/) | ücretsiz |
| gerçek zamanlı | [Real-Time Rendering, 4. baskı](https://www.realtimerendering.com/) | ücretli |
| temel kitap | [Fundamentals of Computer Graphics, 5. baskı](https://www.routledge.com/Fundamentals-of-Computer-Graphics/Marschner-Shirley/p/book/9780367505035) | ücretli |
| GPU, shader, ışın izleme dersleri | [Cem Yüksel dersleri](https://www.youtube.com/@cmyuksel) | ücretsiz |
| render dersi | [TU Wien Rendering (Károly Zsolnai-Fehér)](https://users.cg.tuwien.ac.at/zsolnai/gfx/rendering-course/) | ücretsiz |
| renk bilimi | [Cinematic Color + Blender AgX belgeleri](https://cinematiccolor.org/) | ücretsiz |
| renk bilimi | [Khronos PBR Neutral](https://github.com/KhronosGroup/ToneMapping) | ücretsiz |
| gürültü giderme | [OIDN belgeleri](https://www.openimagedenoise.org/documentation.html) | ücretsiz |
| malzeme, look-dev | [OpenPBR Surface](https://academysoftwarefoundation.github.io/OpenPBR/) | ücretsiz |
| referans render | [Mitsuba 3](https://mitsuba.readthedocs.io/) | ücretsiz |
| GPU wavefront | [Laine, Karras, Aila 2013](https://research.nvidia.com/publication/2013-07_megakernels-considered-harmful-wavefront-path-tracing-gpus) | ücretsiz |
| GPU BVH | [Ylitie, Karras, Laine 2017, CWBVH](https://research.nvidia.com/publication/2017-07_efficient-incoherent-ray-traversal-gpus-through-compressed-wide-bvhs) | ücretsiz |
| CUDA | [Accelerated Ray Tracing in One Weekend in CUDA](https://developer.nvidia.com/blog/accelerated-ray-tracing-cuda/) | ücretsiz |
| Vulkan (seçmeli) | [Vulkan Tutorial + nvpro RT tutorial](https://vulkan-tutorial.com/) | ücretsiz |
| geometri işleme | [Discrete Differential Geometry (Keenan Crane)](https://www.cs.cmu.edu/~kmcrane/Projects/DDG/) | ücretsiz |
| UV, parametrizasyon | [libigl tutorial](https://libigl.github.io/tutorial/) (+ xatlas) | ücretsiz |
| üretim pipeline'ı, USD | [OpenUSD belgeleri](https://openusd.org/release/index.html) | ücretsiz |
| compositing | [Natron kılavuzu](https://natron.readthedocs.io/) | ücretsiz |
| animasyon | [The Orange Duck (Daniel Holden)](https://theorangeduck.com/) | ücretsiz |
| stüdyo pipeline'ı | [VFX Reference Platform](https://vfxplatform.com/) | ücretsiz |

Kaynak bağlantılarının çoğu 2026-10-02'de yeniden doğrulanmadı; ilk kullanımda kontrol et.
- **2026-12-12 (oturum 21, bulut, "motorun derinliği: görüntü oluşumu", dal `claude/clever-hopper-ayn03x`):**
  - Kullanıcı isteği: malzemeden çok motorun çekirdeğine ve görüntü oluşumuna inmek; tanıtım dili "ultra gerçekçi ve hızlı"; her dosyanın başında açıklama. Başlıklar zaten vardı; eksik kalan `.clang-format` ve iki `.comp` shader'ına eklendi (JSON dosyaları yorum taşıyamaz), `docs/file-reference.md` yeniden üretildi.
  - F5.15 mavi gürültülü örnekleme (`samplers/blue_noise_sampler.*`, ortak bit işlemleri `sobol_bits.h`). Varsayılan desen; eski projeler de bununla açılır (beklenen görüntü aynı, yalnız gürültünün dağılımı değişir).
  - Tasarım kararları: (1) pbrt-v4'ün 4 tabanlı basamak permütasyonu yerine indeksin ikili Owen karıştırması: ilk sürüm (basamak başına 64 bit karma) render'ı %7–15 yavaşlatıyordu, ikili sürüm Sobol ile aynı hızda ve aynı mavi gürültü kalitesinde (test oranı 0.27–0.46). (2) Dizi uzatılamadığı için bütçe mod politikası: son render'da hedef örnek, etkileşimde 1, süre sınırlı/uyarlamalıda Sobol (Cycles'ın "Pure" / "First" ayrımı). (3) 32 bite sığmayan üst Morton bitleri tohuma katılır.
  - Ölçüm dürüst sonucu: gerçek sahnede kazanç mütevazı (düşük frekanslı hata −%8…−%17, 1 örnek + OIDN −%13, 4 ve 16 örnekte OIDN sonrası nötr). Ham relMSE birkaç firefly pikseliyle 2 kat oynuyor; karşılaştırmada hata %99.5'te kırpıldı. README'de bu sayılar var, "rakiplerden iyi" gibi ölçülmemiş bir iddia yok.
  - F2.9 determinizm testi (iş parçacığı ve karo boyutu). `LightSampler.ManyEmitters...` eşiği düzgün seçim için 0.05 → 0.08 (8 örnekte gürültü; bulgu `[lighting-2026-12-12]`).
  - Bu bulut makinesinde: Embree + OIDN var; USD/OCIO/OpenVDB/OCCT yok. 332 test geçiyor (`--gtest_filter=-RhinoImport*`), Rhino testleri OCCT'siz kırık (bulgu `[build-2026-12-12]`).
  - Sıradaki görüntü oluşumu adayları: F2.16 Rus ruleti politikası (kostikli Cornell), fiziksel pozlama (enstantane, ISO), F5.16.
- **2026-12-13 (oturum 22, bulut, aynı dal):**
  - F2.16 Rus ruleti: `russianRoulette(..., etaScale)`; `Material::refractiveIndex`. Kök neden: F1.20'nin radyans ölçeklemesi (1/η²) ruletin baktığı throughput'u cam içinde 0.44'e indiriyordu. Fırın testi `Media.RouletteDoesNotKillPathsInsideGlass`: beyaz fırındaki cam kürede tek tek örnekler de 1.
  - Fiziksel pozlama: `PhotoExposure`, `RenderSettings::displayEV()`; tüm tüketiciler (viewport, son render, turntable, animasyon, patlatma, CLI) buna geçti. Tasarım kararı: mutlak kalibrasyon yok (ışık birimleri göreli; EV100 = 13 sahneleri 8000 kat karartırdı), referans ayar 0 EV.
  - F4.32 model ekleme/ayarlama. Karar: birim sezgisi yalnız ÖNERİR, kendiliğinden ölçeklemez (150 birim hem mm hem cm olabilir); boş sahnede hedef 30 cm (ürün ölçeği).
  - Ekran görüntüsü durumu `--ui photo`. 343 test geçiyor (`-RhinoImport*`).
  - F4.33 (aynı oturum, PR'dan önce): yüzeye oturarak taşıma, pivot, kaynaktan yenile/değiştir. Tasarım kararları: (1) yüzey kipi açıkken taşıma tutamacı gizlenir, nesnenin kendisi sürüklenir (tutamacın ortası nesnenin üstünde durduğu için ikisi çakışıyordu); (2) sürüklenen nesnenin kendi yüzeyleri ışın sürdürülerek atlanır, yüzey yoksa y = 0; (3) kutu yüzeye "destek uzaklığı" kadar oturur (duvarda da gömülmez); (4) özel pivot düğümün yerel uzayında saklanır; (5) ekransız ortamda etkileşim `smokeInput` ile ImGui'ye gerçek fare olayları verilerek doğrulanır. Tutamaçta eksen başına ölçek zaten vardı (ImGuizmo SCALE).
  - 347 test geçiyor (`-RhinoImport*`).
- **2026-12-13 (oturum 23, bulut, PR #23 birleştikten sonra aynı dal adı, yeni PR):**
  - PR #23 birleşti ama Windows CI kırmızıydı: (1) `application.cpp` MSVC C4701; (2) `GoldenReference.HdriMaterialsUsd` ve `Hydra.HdriMaterials` oran 1.0019 (beklenen 1.0112 ± 0.006). **Ders: PR açmadan önce CI sonucuna bakılmadı; bulut makinesinde USD olmadığı için USD testleri hiç koşmamıştı.**
  - (2)'nin kök nedeni örnekleyici değil: USD camı principled cama eşleniyor ve orada yansıma/kırılma sabit %50/%50 seçiliyordu (tam iç yansımada ağırlık 2^k). USD'siz yeniden üretim: `.photon` sahnesinde cam → `disney` + `specularTransmission: 1`; 96×48'de Sobol 4096 örnekte 1.066, mavi gürültü 1024'te 1.0018 (CI'daki sayı). Düzeltme: `sampleGlassLobe` (h → F(wo·h) ile seçim). İki desen de yansız: 16 tohumda 1.0112 ± 0.0012 / 1.0109 ± 0.0015.
  - F0.11 tek klasörden kurulum. Tuzak: derleme `assets/`'i exe'nin yanına kopyalar, taşınabilir klasör bu yüzden assets köküne göre değil exe'den yukarı doğru aranır.
  - 355 test, filtresiz geçiyor (Rhino'nun OCCT isteyen 6 testi atlanır).
  - Aynı oturum, PR #24 üstüne: (1) GLSL çekirdeklerine principled cam örneklemesi + Rus ruleti η² (`BsdfSampleGpu.etaScale`, wavefront'ta `GpuPathState.pad.x`), SPIR-V yeniden üretildi; (2) principled camda yansıma kesin Fresnel (F7.16 kapandı); (3) `[lighting-2026-12-12]` çözüldü: ışık seçici yansız, LED test sahnesi eş düzlemli örtüşen yayıcılar içeriyordu; (4) CI'da `setup.cmd` / `run.cmd` duman adımı.
  - **Bu bulut makinesinde GPU testleri koşturulabiliyor:** `VK_ICD_FILENAMES=/opt/swiftshader-llvm-fast/vk_swiftshader_icd.json` (SwiftShader; megakernel, wavefront ve ray query yolları, 8 test ~3 dk). OpenUSD de `scripts/build_usd.sh` ile ~75 dk'da (3 iş) derlendi; USD + GPU ile 401 test geçiyor.
  - Düzeltme: geçen notta "Yenile USD/Rhino/Alembic'te birimi sıfırlayabilir" denmişti; yanlış. Üç yükleyici de birimi kök dönüşüme yazıyor, Yenile kök dönüşümü koruyor.
- **2026-12-13 (oturum 23 sonu):** PR #24 birleşti, ana dal yeşil. `docs/ROADMAP.md` açık 57 + yarım 7 maddeyi yedi aşamaya dizen güncel yol haritası oldu (sıra: hız → gerçekçilik → kanıt; diğerleri araya). Üç karar kullanıcıda: GPU donanımı geldi mi, displacement / saç / spektral alınacak mı, ticari hedef.
- **2026-12-15 (PR #27 birleştirmesi, `main` ← `feat/roadmap-complete`):** #26 ile `main`'e giren altı madde (F5.3, F7.20, F1.41, F4.17, F4.27, F5.16) bu dalda ikinci kez yazılmıştı; çakışmalar tek uygulamaya indirildi:
  - Bu daldaki uygulama kaldı: F5.3 (`shadingNormal` + `ensureValidReflection`; integratör kosinüsü bu normalden alır), F7.20 (`hasEmission` / `hasTexturedEmission` / `emission()`, dokulu `TriangleLight`, GPU emisyon dokusu). `main`'deki eşdeğerleri (`emissionColor()`, `hasEmissionTexture()`, `normalMapCosScale`) kaldırıldı; testleri yeni sözleşmeye uyarlandı.
  - `main`'deki uygulama kaldı: F4.17 (`materialFromMtl`; yer değiştirme haritası eklendi), F1.41 (`tryInverse` / `isInvertible`, atlanan dejenere düğüm + `countOverlappingEmitters` uyarıları; `Mat4f::inverse(bool* ok)` de duruyor, tekillik eşiği tam sıfır), F4.27'nin renk kuralı ve öğrenmesi (`Field::Color` + CIELAB `tolerance`, `learnTemplate`). Bu daldan `Match::Regex` kaldı; `Match::Color` ve `learnTemplateFromScene` kaldırıldı.
  - F5.16: iki tohum birlikte: `RenderSettings::seed` (kullanıcı, `--seed`) ve `frameSeed` (kare numarası); `samplerSeed()` / `gpuSeed()` ikisini birleştirir.
- **2026-12-14 – 2026-12-15 (oturum 24, dal `feat/roadmap-complete`, Aşama 1–6 tam geçişi):**
  - Kullanıcı kararları doğrultusunda fiziksel ekran kartı gerektiren ölçümler/OptiX (`F9.8`, `F9.9`), ticari rakip lisansları, ağ engelli dış varlık indirmeleri (`F4.31`) ve 7. aşama ürünleşme hariç **1–6. aşamaların tamamı** uygulandı ve 6 kilometre taşı commit'i olarak işlendi:
    - `432832d` **Aşama 2a (Temel gerçekçilik):** Pürüzlü cam çoklu saçılma telafisi (CPU + GLSL), MikkTSpace teğetleri (`F7.7`), su geçirmez üçgen kesişimi (Woop 2013, `F6.3`), gölgelendirme normali tutarlılığı (`F5.3`), sade BSDF arayüzü ve albedoya göre lob seçimi (`F5.2`, `F5.12`).
    - `a32d166` **Aşama 2b (İleri taşıma):** Piksel ağırlıklı dokulu emisyon (`F7.20`), cam içi bulanık ortam NEE, MNEE kostik çözücüsü (`src/integrators/mnee.*`) ve deformasyon hareket bulanıklığı.
    - `84ec0b4` **Aşama 2c (Üç büyük özellik):** Yer değiştirme haritası (displacement + alt-bölüm), saç/kürk eğrileri ve Chiang 2016 BSDF (`HairCurves`, `HairMaterial`), 4 kanallı hero wavelength tam spektral taşıma.
    - `b6a65ae` **Aşama 1 (Hız & GPU eşitliği):** GPU'da tüm malzeme özellikleri (`F9.11`: anizotropi, normal haritası, ince film, pullar, SSS), GPU hacimleri (`F7.22`), GPU ve gerçek zamanlı etiketler (`F4.25`), GPU mavi gürültü ve kare başına tohum (`F5.16`), Embree 8 ışınlı paket (SIMD, `F2.18`), kalıcı iş parçacığı havuzu (`F3.3`), kilit-dışı karo-yerel uyarlamalı örnekleme (`F3.12`) ve artımlı ortam güncellemesi (`F3.8`).
    - `8370b3d` **Aşama 3 & 4 (Kanıt & birlikte çalışabilirlik):** Yerleşik profil (`src/core/profiling/profiler.*`, `--profile`/`--profile-json`, `F2.12`), BVH diferansiyel/renk/çok-sahne mavi gürültü testleri (`F2.10`, `F2.11`, `F5.16`), güncel `bench/BASELINE.md` (`F2.13`), USDA dışa aktarma (`F7.15`), geniş gamut Bradford/PQ/cICP PNG/ACEScg EXR/OCIO paketleme (`F7.19`), yerel KTX2 çözücü + glTF varyant/animasyon/aynalı sarma (`F7.20`), MaterialX 3B prosedürel/Porter-Duff/UDIM/`.mtlx` dışa aktarma (`F7.17`), Rhino ışıkları/gömülü dokular/kesit düzlemleri (`F4.20`) ve Python C ABI (`libphoton_c.so`, `python/photon_engine.py`, `tests/test_python_api.py`).
    - `06c4d43` **Aşama 5 & 6 (Kullanım kolaylığı & sağlamlık):** Tam OBJ/MTL → `DisneyMaterial`/`Dielectric` + doku eşlemesi (`F4.17`), yüzeye eğim hizalama + `SceneFileWatcher` (`F4.34`), etkileşimli viewport etiket gizmosu (`F4.25`), `LookMatrix` + varyasyon başına render ayarı + küçük resim anahtarı (`F4.23`), kademeli patlatma adımları + kesikli kılavuz çizgileri + kabuksuz `ffmpeg` MP4 çıktısı (`F4.29`), `MaterialTemplate` regex/renk toleransı/sahneden öğrenme (`F4.27`), kopyala-yaz eşzamansız doku yükleme (`F1.3`), sahte başarı/sessiz hata kapatma (`F1.40`), `Mat4f::inverse(ok)` ve sıfır ölçek koruması (`F1.41`), EV/EXR doğrulaması (`F1.42`), `photon_render_scene` döngü kırma (`F2.3`), OpenGL 3.3 GPU viewport ton eşleme gölgelendiricisi (`F3.5`), küçük resim/logo GL kaynak temizliği (`F8.5`), raster → path-trace yumuşak geçişi (`F8.6`) ve eşdüzlemli çakışan alan/disk ışıkları uyarısı.
  - **Doğrulama:** `ctest --preset fetch-release` 427/427 (419 geçti, 0 hata, 8 isteğe bağlı OpenVDB/OCCT atlandı; `VulkanV2.*` Mesa `llvmpipe` üzerinde yeşil), `python3 tests/test_python_api.py` geçti (`photon_c 0.5.0`), Xvfb altında `photon_app --screenshot` (800×600 PNG) geçti. Yeni dış bağımlılık eklenmedi (`THIRD_PARTY.md` güncel). `docs/file-reference.md` (298 dosya) yenilendi.
  - **Kalan (donanım / dış ortam / ticari karar):** Fiziksel GPU ölçümü (`F9.8`) ve OptiX/CUDA OIDN (`F9.9`), ticari rakiplerle yan yana ölçüm, ağ izniyle harici CC0 varlık indirme (`F4.31`), OpenUSD/Houdini/Maya ortamında Hydra 2.0 (`F7.24`) ve 7. aşama ürünleşme.

- **2026-12-14 (oturum 24, bulut, dal `claude/dreamy-faraday-26bxoy`, PR açılmadı):** Yol haritasından bu makinede doğrulanabilen maddeler alındı (gerçek GPU yok → 2., 5. ve 6. aşama).
  - Kapandı: **F5.3** (normal haritası: bükülmüş normal + kosinüs düzeltmesi), **F1.41** (tersi olmayan dönüşümler + `Scene::warnings()`; eş düzlemli örtüşen yayıcı uyarısı da aynı kanalda), **F4.17** (MTL → Disney/cam).
  - Parça: **F7.20** dokulu emisyon (CPU; üçgen başına dokulu ışık), **F4.27** renk toleranslı kural + "Sahneden öğren", **F5.16** kare başına tohum (`--seed`).
  - Doğrulama: USD/OCCT/OpenVDB'siz derlemede 371 test geçiyor, 16 atlanıyor. **Koşmayanlar:** USD ve Rhino testleri (bu oturumda USD derlenmedi), Windows/MSVC derlemesi, arayüz değişikliklerinin gözle kontrolü (özellikler paneli "Işıma" yuvası, şablon penceresi, gizmo uyarısı). PR açılırsa önce CI'a bakılacak.
  - Bilinen eksik: GPU çekirdekleri dokulu emisyonu ve tohumu bilmiyor (ortalama emisyon, sabit tohum); CPU ile GPU bu iki durumda ayrışır.
  - Sıradaki küçükler: F6.3 (su geçirmez üçgen), F7.7 (MikkTSpace), F2.10–F2.11 testleri, pürüzlü cam çoklu saçılma telafisi.

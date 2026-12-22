# Ölçüm tabanı

Makine: i7-6700K (4 çekirdek / 8 iş parçacığı), 32 GB, Windows 11, MSVC 19.51 Release (/O2, /arch:AVX2, /fp:fast).
Sahne: `bench/scenes/showcase.photon` (ürün vitrini: ~13 bin üçgen, 3 alan ışığı + HDRI, cam, krom, araç boyası).
Komut: `photon_render bench/scenes/showcase.photon --res 960x540 --spp 32 --no-denoise`.
"Örnek" = bir kamera yolu (8 sekmeye kadar). Birim: milyon örnek / saniye.

| Tarih | Değişiklik | 8 thread | 1 thread |
|---|---|---|---|
| 2026-10-06 | Başlangıç (kendi BVH, her adayda tam gölgelendirme) | 2.32 | 0.46 |
| 2026-10-06 | Yalın üçgen testli BVH gezinmesi | 2.12 (ölçüm gürültüsü; darboğaz değilmiş) | — |
| 2026-10-06 | Embree 4 + `isDelta` / `evalPdf` (köşe başına 3 gereksiz BSDF değerlendirmesi kalktı) | **3.64** | **0.72** |

Tek thread profil (Embree öncesi, köşe başına çevrim payı): kesişim %44, malzeme değerlendirme %27,
ışık örnekleme %6, ortam değerlendirme %3, kalan (örnekleyici, Rus ruleti, ofset) %20.

1080p, 128 örnek, OIDN: 78 sn (`showcase_1080p.png`, `showcase_stats.json`).

## Linux bulut kabı (2026-10-24, sürüm 0.2.0)

Makine: 4 vCPU (AVX2), GCC 13.3 `-O3 -mavx2 -mfma -ffast-math`, Embree ve OIDN yok (motorun kendi
BVH'si). Mutlak hızlar yukarıdaki i7-6700K satırlarıyla karşılaştırılamaz; burada önemli olan aynı
makinedeki eski/yeni farkıdır.

**Gürültü (eşit örnek).** `showcase.photon`, 480×270, `--no-denoise`; referans: yeni motorla 2048 spp.
relMSE = ort((x − ref)² / (ref² + 0.01)) — `scripts/compare_exr.py`.

| | 16 spp relMSE | 64 spp relMSE | ortalama parlaklık |
|---|---|---|---|
| önceki commit (`36e61ef`: düzgün ışık seçimi, alan örneklemesi) | 0.1428 | 0.0422 | 0.4354 |
| yeni (noktaya özel ışık seçimi + küresel dikdörtgen) | **0.0743** | **0.0200** | 0.4354 |

Örnek başına süre ±%10 içinde aynı; eşit sürede verim ~1.9×. Ortalamalar referansla aynı (yansız).

**Uyarlamalı örnekleme.** Aynı sahne, `--noise 0.05 --spp 512`: piksel başına ortalama 347 örnek,
relMSE 0.0024. Düzgün örneklemenin 347 spp'deki beklenen değeri (160 spp ölçümünden 1/N ile)
0.0036 → aynı örnek bütçesinde ~1.5× daha az hata.

**Yeni sahneler** (`bench/scenes/`, `scripts/gen_material_scenes.py`): `materials_volume` (SSS, renkli
ve bulanık cam, dispersiyon), `materials_metal` (ölçülmüş metaller, ince film, pullar), `sky_shadow_catcher`,
`spot_ies`, `bokeh_imager`, `features_misc` (yuvarlatılmış kenar, sabun köpüğü, ince pencere).
1200×500, 320 spp, 12 sekme, gürültü giderme kapalı render'ları `docs/img/v2-*.jpg`. 4 iş parçacığında süreler: `materials_volume` 174 sn, `materials_metal` 162 sn, `features_misc` 205 sn.

## Linux bulut kabı, Embree 4.4.1 (2026-11-27, Adım 1)

Makine: 4 vCPU Intel Xeon @ 2.3 GHz (AVX2), GCC 13.3, Embree 4.4.1 + OIDN 2.5.1 (`scripts/fetch_deps.sh`).
`--threads 4 --no-denoise --filter box --bounces 64` (vitrin: projedeki 8 sekme), M örnek/sn, iki ölçüm ortalaması.

| Sahne | Çözünürlük, spp | `main` (v0.5.0) | örnekleyici + Lambert + satır içi getPixel + 0 ortam |
|---|---|---|---|
| referans Cornell, difüz | 256², 256 | 1.88 | **2.58** (+%37) |
| referans Cornell, kostik | 256², 256 | 1.89 | **2.56** (+%35) |
| referans HDRI malzemeleri | 384×192, 256 | 3.44 | **4.24** (+%23) |
| `showcase.photon` | 480×270, 64 | 1.83 | **2.13** (+%17) |

Doğruluk (Mitsuba 3) ve verim (Cycles) ölçümleri: [`reference/REPORT.md`](reference/REPORT.md).

## Linux bulut kabı, Aşama 1 + Aşama 3 (2026-12-14, Embree 4.4.1 8-ışın paketi + Vose alias + spiral karo)

Makine: Linux x86_64 bulut VM (Intel Xeon @ 2.30 GHz, AVX2/FMA), GCC 13.3 `-O3 -mavx2 -mfma`, Embree 4.4.1 + OIDN 2.5.1 + Vulkan 1.4 (`llvmpipe`).
Aşama 1 CPU hızlandırmaları (4×2 birincil ışın paketi `rtcIntersect8`, O(1) Vose alias ortam tablosu, merkezden dışa spiral karo sıralaması, kalıcı iş parçacığı havuzu) ve dahili `--profile` bölge ölçümü:

| Sahne | Çözünürlük, spp | Render süresi | M örnek/sn | `buildAccelerator` | `savePNG` |
|---|---|---|---|---|---|
| `--cornell` (8 sekme, `--filter box --no-denoise`) | 256×256, 64 | 18.74 sn | 0.224 | 1.53 ms | 31.3 ms |
| `bench/scenes/showcase.photon` (8 sekme, `--filter box --no-denoise`) | 480×270, 32 | 14.36 sn | 0.289 | 5.05 ms | 50.0 ms |

**Mavi gürültü (F5.16, 48×48 @ 2 spp, 4 tohum ortalaması, 5×5 düşük frekans MSE):**
- Stüdyo küre: `blue/sobol = 0.392` (**2.55×** daha düşük düşük-frekans hatası)
- Cornell kutusu: `blue/sobol = 0.498` (**2.01×** daha düşük düşük-frekans hatası)

## Windows, RTX 3070 (2026-12-16, ilk fiziksel GPU ölçümü; F9.8, F9.9)

Makine: Ryzen 9 5900X (12 çekirdek / 24 iş parçacığı), 64 GB, GeForce RTX 3070 8 GB (sürücü 621.47), Windows 11,
MSVC Release, Embree 4.4.1, OIDN 2.5.1. Sahne: `showcase.photon`, 8 sekme. Shader önbelleği sıcak (bir sürücü
kurulumundan sonraki ilk açılışta wavefront ~5 sn, RT megakernel ~11 sn derlenir).

**Hız** (960×540, `--no-denoise`, M örnek/sn; CPU 256 spp, "sonra" GPU satırları 1024 spp, "önce" 256 spp):

| Cihaz / kip | Önce | Sonra |
|---|---|---|
| CPU | 6.7 | 6.3 |
| GPU wavefront (artık `auto`) | 3.0 | **140** |
| GPU RT megakernel (eski `auto`) | 35 | 33 |
| GPU compute megakernel | 13 | 8 |
| Hibrit | 25 | 140 (CPU payı %10'un altında: yalnız GPU) |

Megakernel kiplerinde örnek başına iş arttı (önem örneklemeli ışıklar); gürültüleri de aşağıdaki oranda düştü.

**Gürültü** (480×270, 256 spp, CPU 8192 spp referansına relMSE):

| | relMSE |
|---|---|
| CPU | 0.0051 |
| GPU wavefront, önce (HDRI kosinüsle, ışıklar eşit olasılıkla) | 0.0735 |
| GPU wavefront, sonra (`pt_lights.glsl`) | **0.0048** |
| GPU RT megakernel, önce / sonra | 0.0916 / 0.0071 |

Ortalama parlaklık farkı her durumda %0.03'ün altında.

**Baştan sona** (64 spp + OIDN):

| Çözünürlük | CPU + OIDN CPU | GPU + OIDN CUDA | |
|---|---|---|---|
| 1920×1080 | 22.5 sn | **1.3 sn** | 17× |
| 3840×2160 | 90.3 sn | **4.6 sn** | 20× |

**Yalnız OIDN** (yüksek kalite, albedo + normal): 1080p 649 → 58 ms, 4K 2.5 sn → 177 ms; görüntüler aynı (relMSE < 1e-5).

**CPU–GPU eşliği** (480×270, 512 spp, ortalama farkı): bokeh_imager %-0.09, features_misc %0.06, materials_metal
%0.00, showcase %0.01. `spot_ies`, `sky_shadow_catcher` ve `materials_volume` GPU'nun henüz izlemediği özellikler
içerir (sırasıyla +%147, -%73, +%9 sapıyordu); artık uyarıyla CPU'da render edilir (`Scene::cpuOnlyFeature`).

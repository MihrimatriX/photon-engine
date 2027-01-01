# Üçüncü taraf bağımlılıklar

Bu dosyada satırı olmayan bağımlılık eklenmez. GPL lisanslı bağımlılık yasaktır; LGPL yalnız dinamik bağlanırsa kabul edilir.

vcpkg paketleri `vcpkg.json` (builtin-baseline `eb2d3a3279fd019cb7733072d86900d0ad2a1aef`) sürümlerini izler. FetchContent sabitlemeleri `CMakeLists.txt`'deki `GIT_TAG` / `URL` değerleridir. glfw, imgui, imguizmo ve nlohmann-json için vcpkg bulunamazsa FetchContent yedekleri derlenir; `fetch-*` preset'leri her zaman yedekleri kullanır.

| Ad | Sürüm / sabitleme | Lisans | Bağlantı biçimi |
| --- | --- | --- | --- |
| stb (stb_image, stb_image_write) | `2c980bb5…` | MIT ya da Unlicense | FetchContent, başlık (`photon_core`) |
| tinyobjloader | `v2.0.0rc13` | MIT (earcut: ISC) | FetchContent, başlık (`photon_io`) |
| tinyexr | `v1.0.8` | BSD-3-Clause (miniz derlenmez; stb zlib kullanılır) | FetchContent, başlık (`photon_core`) |
| cgltf | `v1.15` | MIT | FetchContent, başlık (`photon_io`) |
| meshoptimizer | `v1.3`; yalnız çözücü kaynakları (`vertexcodec`, `indexcodec`, `vertexfilter`), kitaplığın kendi CMake'i kullanılmaz | MIT | statik (`photon_meshopt` → `photon_io`); testler aynı dosyalardaki kodlayıcıyı da çağırır |
| Draco (Google) | `1.5.9`; yalnız glTF bit akışı (`DRACO_GLTF_BITSTREAM`), araçlar, testler, kurulum kapalı; önce kurulu paket (`draco::draco`) aranır | Apache-2.0 | statik (`photon_io`), `PHOTON_ENABLE_DRACO`; testler kodlayıcıyı da kullanır |
| libwebp (Google) | `v1.6.0`; yalnız çözücü kitaplık (`webpdecoder`), araçlar ve kodlayıcı derlenmez | BSD-3-Clause + patent izni (`PATENTS`) | statik (`photon_core`), `PHOTON_ENABLE_WEBP`; MSVC'de `WEBP_MSC_*` makroları verilir (upstream dc2a7e4'ün karşılığı, CMakeLists.txt); `COPYING` ve `PATENTS` → paket `lisanslar/` |
| nlohmann/json | vcpkg 3.12.0 (yedek: 3.11.3) | MIT | başlık (`photon_scene`, uygulama) |
| googletest | `v1.14.0` | BSD-3-Clause | statik, yalnız testler |
| glfw3 | vcpkg 3.5.1 (yedek: 3.4) | Zlib | dinamik (`glfw3.dll`) |
| Dear ImGui (docking) | vcpkg 1.92.9 | MIT | statik |
| ImGuizmo | vcpkg 1.10 (yedek: master `105e4fde…`, `src/` düzeni) | MIT | statik |
| Intel Embree | vcpkg 4.4.x (`geometry-triangle`, `geometry-user`; TBB'siz) | Apache-2.0 | dinamik (`embree4.dll`) |
| ufbx | `v0.23.1` (`ufbx.c`/`ufbx.h`, SHA-256 sabitli `file(DOWNLOAD)`) | MIT ya da kamu malı (Unlicense) | statik (`photon_ufbx`, `photon_io`) |
| Alembic | `1.8.12` (yalnız Ogawa; HDF5, Python, araçlar kapalı); önce kurulu paket aranır | BSD-3-Clause | statik (`photon_io`), `PHOTON_ENABLE_ALEMBIC`, CMake ≥ 3.29 |
| Imath | `v3.2.3` (Alembic bağımlılığı) | BSD-3-Clause | statik |
| Intel Open Image Denoise | 2.5.1, resmi Windows paketi (`scripts/fetch_deps.ps1` → `third_party/oidn`) | Apache-2.0 (oneTBB: Apache-2.0) | dinamik (`OpenImageDenoise*.dll`, `tbb12.dll`) |
| OpenUSD (Pixar) | `v26.11.1`, kaynaktan (`scripts/build_usd.ps1` / `build_usd.sh` → `third_party/usd`); monolitik; Hydra (hd, hdsi, hdMtlx) ve UsdImaging açık, Python, OpenGL/Storm, usdview, araçlar kapalı | Tomorrow Open Source Technology License 1.0 (Apache-2.0 tabanlı, ticari kullanım serbest; Pixar adı/markası kullanılmaz). Gömülü: double-conversion (BSD-3), pegtl (MIT), Ryu (Apache-2.0 / Boost) | dinamik (`usd_ms.dll` + `usd/`, `plugin/usd/` eklenti tanımları), `PHOTON_ENABLE_USD`; Hydra render delegesi `hydra/hdPhoton.dll` + `plugInfo.json` (`PHOTON_ENABLE_HYDRA`) |
| oneTBB | `2023.1.0`, resmi paket, SHA-256 sabitli (`build_usd.*` → `third_party/tbb`); OIDN'nin `tbb12.dll`'iyle aynı sürüm | Apache-2.0 | dinamik (`tbb12.dll`); OpenUSD ona karşı derlenir |
| MaterialX (ASWF) | `v1.39.5`, kaynaktan (`scripts/build_usd.ps1` / `build_usd.sh` → `third_party/materialx`); yalnız Core + Format (+ USD'nin istediği GenShader), üreteçler, görüntüleyici, Python kapalı. OpenUSD'siz derlemede aynı sürüm FetchContent ile indirilir ve yalnız Core + Format derlenir | Apache-2.0. Gömülü: pugixml 1.9 (MIT, Arseny Kapoulkine) | statik: USD'nin `usdMtlx` eklentisi `usd_ms` içinde (sembol dışa vermez), motorun kendi kopyası `photon_io` içinde; standart kütüphane (`libraries/*.mtlx`) exe'nin yanında `materialx/libraries` (USD için ayrıca `usd/usdMtlx/resources/libraries`) altında dağıtılır |
| OpenSubdiv (Pixar) | `v3_6_1` (OpenUSD 26.11'in `build_usd.py`'siyle aynı), kaynaktan (`scripts/build_usd.ps1` / `build_usd.sh` → `third_party/opensubdiv`); yalnız CPU çekirdeği (`osdCPU`), OpenGL, DirectX, CUDA, OpenCL, TBB, OpenMP kapalı | Modified Apache 2.0 License (Apache-2.0 + Pixar ad/marka maddesi; ticari kullanım serbest) | statik: Hydra'nın `pxOsd`'si için `usd_ms` içinde; lisans metni `third_party/usd/LICENSE-opensubdiv.txt` → paket `lisanslar/opensubdiv.txt` |
| OpenColorIO (ASWF) | `v2.6.0`, kaynaktan (`scripts/build_ocio.ps1` / `build_ocio.sh` → `third_party/ocio`); uygulamalar, Python, testler kapalı; yerleşik ACES 2.1 yapılandırması (`ocio://cg-config-v5.0.0_aces-v2.1_ocio-v2.6`) kitaplığın içinde | BSD-3-Clause. Gömülü (OCIO'nun kendi sabitlediği sürümler, `OCIO_INSTALL_EXT_PACKAGES=ALL`): yaml-cpp (MIT), expat (MIT), pystring (BSD-3), Imath (BSD-3), minizip-ng (Zlib), zlib (Zlib), xxHash (BSD-2), SampleICC (ICC Software License 0.2, BSD tarzı) | dinamik (`OpenColorIO_2_6.dll` / `libOpenColorIO.so.2.6`), `PHOTON_ENABLE_OCIO`; lisans metinleri `third_party/ocio/LICENSE` ve `licenses/` → paket `lisanslar/` |
| OpenVDB + NanoVDB (ASWF) | `v14.0.0`, kaynaktan (`scripts/build_openvdb.ps1` / `build_openvdb.sh` → `third_party/openvdb`); araçlar, Python, AX, testler kapalı; NanoVDB yalnız başlık; upstream'in `ZLIB::ZLIB`'i dışa açık bağlantıya koyması betikte düzeltilir (zlib DLL'in içinde kalır) | Apache-2.0. İçinde gelen: Blosc (BSD-3), BloscLZ/FastLZ (MIT), LZ4 (BSD-2), Imath Half (BSD-3), VCL (Apache-2.0) | dinamik (`openvdb.dll` / `libopenvdb.so.14.0`, oneTBB'ye karşı), `PHOTON_ENABLE_OPENVDB`; render yalnız NanoVDB ile örnekler; lisans metinleri `third_party/openvdb/LICENSE` ve `licenses/` → paket `lisanslar/` |
| zlib (OpenVDB için) | `v1.3.1`, kaynaktan (`build_openvdb.*`) | Zlib | statik, `openvdb.dll` içine gömülü |
| Zstandard (OpenVDB için) | `v1.5.7`, kaynaktan (`build_openvdb.*`; yalnız statik kitaplık) | BSD-3-Clause | statik, `openvdb.dll` içine gömülü |
| Open CASCADE Technology (OCCT) | `V8_0_2`, kaynaktan, değiştirilmeden (`scripts/build_occt.ps1` / `build_occt.sh` → `third_party/occt`); yalnız `TKDESTEP`, `TKDEIGES`, `TKXCAF`, `TKMesh` ve bağımlılıkları (25 araç takımı); Draw, örnekler, OpenGL/D3D/GLES, FreeType, FreeImage, Tcl/Tk, TBB, VTK, FFmpeg, OpenVR, RapidJSON, Draco kapalı; dış bağımlılık yok | LGPL-2.1 + Open CASCADE LGPL İstisnası (başlık şablonları ve satır içi kod uygulamaya girebilir) | **yalnız dinamik** (`TK*.dll` / `libTK*.so.8.0`), `PHOTON_ENABLE_CAD`; kullanıcı DLL'leri kendi OCCT derlemesiyle değiştirebilir; lisans metinleri `third_party/occt/LICENSE_LGPL_21.txt` ve `OCCT_LGPL_EXCEPTION.txt` → paket `lisanslar/` |
| openNURBS (Robert McNeel & Associates) | `v9.1.26314.09001`, FetchContent (sığ klon); yalnız `OpenNURBS` statik kitaplığı, örnekler ve testler derlenmez | openNURBS lisansı: telif ve garanti reddi bildirimi korunur, kullanım (ticari dahil) serbest ("There are no restrictions", developer.rhino3d.com); Rhino/openNURBS markaları kullanılmaz. Gömülü: zlib (Zlib, değiştirilmemiş alt küme), Linux/macOS'ta FreeType 2.6.3 (FreeType Project License; FTL/GPLv2 çift lisansından FTL seçilir), Linux'ta android_uuid (libuuid, BSD-3 tarzı) | statik (`photon_rhino` → `photon_scene`), `PHOTON_ENABLE_RHINO`; Windows'ta FreeType ve uuid derlenmez; lisans metni `LICENSE` → paket `lisanslar/opennurbs.txt` |

## Varlıklar (assets/)

| Varlık | Kaynak | Lisans |
| --- | --- | --- |
| Inter (Regular, Medium, SemiBold) | rsms/inter v4.1 | SIL Open Font License 1.1 (`assets/fonts/Inter-LICENSE.txt`) |
| Lucide ikon fontu | lucide-static 1.52.0 | ISC (`assets/fonts/Lucide-LICENSE.txt`) |
| Instrument Sans (yalnız tanıtım sayfası, pakete girmez) | Instrument/instrument-sans | SIL Open Font License 1.1 (`docs/font/OFL.txt`) |
| HDRI'lar: studio_small_09, brown_photostudio_02, photo_studio_01, kloppenheim_06, sunflowers_puresky (1k) | Poly Haven | CC0 |
| Dokular: wood_table_001, leather_red_03, fabric_pattern_07, metal_plate, rubber_tiles (1k; renk, normal GL, pürüzlülük) | Poly Haven | CC0 |
| Örnek sahneler (`assets/scenes`), modeller: marble_bust_01, lemon, pocket_watch, food_lychee_01, vintage_microscope, strawberry_chocolate_cake, tea_set_01; dokular: wood_table_worn, plastered_wall_05; HDRI'lar: artist_workshop, poly_haven_studio, studio_small_09, brown_photostudio_02 (doku ve HDRI'lar küçültüldü) | Poly Haven; yapanlar `bench/gallery/README.md`'de | CC0 |
| Örnek sahneler, parmak izi ve leke haritaları: Fingerprints009, Smear002, SurfaceImperfections014 | ambientCG | CC0 |
| Örnek sahneler, Toy Car | Khronos glTF Sample Assets; Guido Odendahl, Eric Chadwick | CC0 |
| Örnek modeller (`assets/models`) | `scripts/gen_sample_models.py` ile depoda üretildi | CC0 |
| IES profilleri (`assets/ies`) | `scripts/gen_ies_profiles.py` ile depoda üretildi (prosedürel) | CC0 |

## Uyarlanan kod (C++'a çevrildi)

| Ne | Kaynak | Lisans | Nerede |
| --- | --- | --- | --- |
| MaterialX gürültüleri (Perlin 2B, hücre, Worley, fraktal) ve HSV dönüşümleri | MaterialX `libraries/stdlib/genglsl/lib/mx_noise.glsl`, `mx_hsv.glsl` (v1.39.5); onlar da Open Shading Language `oslnoise.h` / `opcolor.cpp`'den (Copyright (c) 2009-2010 Sony Pictures Imageworks Inc., et al.) | Apache-2.0; OSL kökeni BSD-3-Clause | `src/io/mtlx_graph.cpp` |

## Yalnız formül / veri olarak kullanılanlar (kod alınmadı)

| Ne | Kaynak |
| --- | --- |
| CIE 1931 renk eşleme yaklaşımı | Wyman, Sloan, Shirley 2013, JCGT 2(2) |
| Planck ve gün ışığı kromatiklik eğrileri, Bradford matrisi | Kim vd. 2002; CIE 15; Lam 1985 |
| Atmosfer katsayıları (Rayleigh, Mie, ozon) | Nishita 1993; Bruneton & Neyret 2008 |
| Güneş konumu | NOAA General Solar Position Calculations |
| Metal n, k değerleri (preset'lerin F0 ve F82 tonu) | refractiveindex.info (Johnson & Christy 1972, Rakić 1995) |

## Test verisi (dağıtılmaz)

| Ne | Kaynak | Lisans |
| --- | --- | --- |
| 5 FBX dosyası (Blender 2.79/2.93, 3ds Max 2009; SHA-256 sabitli) | ufbx deposu `data/` | ufbx deposunun lisansı (MIT / kamu malı) |
| `tests/data/golden/*.usda` (referans sahnelerin OpenUSD kopyası) | `bench/reference/refscenes.py` (`to_usd`) ile depoda üretildi | CC0 |

## Tanıtım sayfasındaki ve README'deki görseller (pakette yok)

| Görsel | İçindeki üçüncü taraf | Lisans |
| --- | --- | --- |
| `docs/img/galeri/`, `docs/img/sofra/` | Khronos glTF Sample Assets, Poly Haven, ambientCG, McGuire Archive modelleri ve dokuları; kişi kişi liste `bench/gallery/README.md` | CC BY 4.0, CC BY 3.0, CC0 |
| `docs/img/foto/` | Objects With Lighting fotoğrafları ve taramaları (Ummenhofer vd., 3DV 2024); `bench/photo/README.md` | CDLA-Permissive-2.0 |

## Geliştirme araçları (dağıtılmaz)

| Ad | Lisans | Kullanım |
| --- | --- | --- |
| OpenEXR Python modülü | BSD-3-Clause | `scripts/compare_exr.py` (relMSE ölçümü) |

Kaldırılan: glm (2026-10-02, hiçbir dosya kullanmıyordu); GL raster önizleme modülü (`src/preview`, 2026-10-06, yerini çözünürlük merdivenli path-traced viewport aldı).

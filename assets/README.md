# PhotonEngine assets

Offline-friendly content for the desktop app. Paths are resolved relative to this folder (`assetsRoot`).

## Layout

| Path | Purpose |
|------|---------|
| `materials/*.json` | Disney PBR material presets. Two-digit names (`10_…`) are hand-made; `<n>g_…` / `<n>h_…` are written by `scripts/gen_material_library.py` (re-run it after editing the lists; it deletes and rewrites only its own files). `"tags"` holds English search words. |
| `environments/*.json` | Procedural / HDR environment entries |
| `studios/*.json` | Camera + light + env packs |
| `scenes/` | Sample scenes of the start screen as self-contained `.photonpack` files, written by `bench/gallery/ornekler.py`. They open untitled, so saving never overwrites them. CC0 content only; sources in `docs/THIRD_PARTY.md` |
| `models/` | Built-in sample meshes and the products of the showcase scene |
| `textures/` | CC0 texture sets (Poly Haven) and the printed labels of the showcase products |
| `thumbs/` | Pre-rendered material thumbnails, so the library is filled on first launch. Rebuild with `photon_app --bake-thumbs` after changing a preset; a stale file is ignored and rendered again. |
| `branding/` | App icon and logo, written by `scripts/gen_brand.ps1`; `demo_*.jpg` are the start screen pictures of the sample scenes |

## Sample models (`models/`)

All meshes below are **procedurally generated in-repo** (no third-party downloads) by `scripts/gen_sample_models.py`. Treat as public domain / CC0. Units are meters, Y is up.

| File | Format | Notes |
|------|--------|-------|
| `cube.obj` | OBJ | Product cube, 1×1×1 m, sits on y = 0 |
| `sphere.obj` | OBJ | UV sphere, r = 0.5 m, centred at the origin |
| `product_stand.obj` | OBJ | Round pedestal, r = 0.6 m, top at y = 0.45 m |
| `sample_box.gltf` | glTF 2.0 | Soft-white PBR box with embedded buffer |
| `floor.obj` | OBJ | Ground plane, 12×12 m at y = 0 |
| `perfume_bottle.obj`, `serum_bottle.obj`, `cream_jar.obj`, `display_set.obj` | OBJ | Showcase products and set at real size, written by `scripts/gen_product_models.py`; the label images come from `scripts/gen_product_labels.ps1` |

## Opening the test environment

In the app:

1. Start screen (**Yardım → Başlangıç ekranı**) or **Dosya → Örnek sahneler**: *Sofra* (wine glass, candle, fruit; caustics on), *Oyuncak araba*, *Mikroskop*, *Çilekli pasta*, *Çay takımı*, *Kozmetik vitrini* (showcase products), *Malzeme küreleri* (stand and spheres), *Cornell kutusu*
2. **Kütüphane → Model**: drag a sample model into the viewport

## User materials

Materials made in the app are not written here. They live in the user folder (`%APPDATA%/PhotonEngine/materials`, or `PHOTON_USER_DIR`) as JSON plus copied textures. A `.photonmat` file is a ZIP with `malzeme.json` and its textures.

Texture sets are recognised by file name: `<set>_<role>_<resolution>`, for example `oak_diff_2k.jpg`, `oak_nor_gl_2k.png`, `oak_arm_2k.jpg`. `nor_gl` / `nor_dx` sets the normal direction; packed `ORM`, `ARM` and `MaskMap` files fill several slots at once.

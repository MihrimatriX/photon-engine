#!/usr/bin/env python3
# test_python_api.py — PhotonEngine Python ctypes + photon_c C ABI doğrulama testi.

import math
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "python"))

import photon_engine as pe


def main() -> int:
    ver = pe.version()
    assert ver and "." in ver, f"Beklenmeyen sürüm: {ver!r}"

    with tempfile.TemporaryDirectory(prefix="photon_py_test_") as tmp:
        tmp_dir = Path(tmp)
        png_path = tmp_dir / "out.png"
        exr_path = tmp_dir / "out.exr"

        with pe.Scene() as scene:
            scene.add_plane(y=0.0, half_size=5.0, color=(0.6, 0.6, 0.6), roughness=0.8)
            scene.add_sphere(center=(0.0, 0.5, 0.0), radius=0.5, color=(0.85, 0.25, 0.2), metallic=0.1, roughness=0.25)
            scene.add_area_light(
                position=(-1.0, 3.0, -1.0),
                u=(2.0, 0.0, 0.0),
                v=(0.0, 0.0, 2.0),
                radiance=(12.0, 12.0, 12.0),
                two_sided=True,
            )
            scene.set_environment(color=(0.3, 0.4, 0.6), intensity=0.5)
            scene.set_camera(eye=(0.0, 1.0, 2.6), target=(0.0, 0.5, 0.0), fov_deg=40.0)

            scene.render_png(str(png_path), width=32, height=32, spp=4, max_bounces=3, exposure=0.0, denoise=False)
            scene.render_exr(str(exr_path), width=32, height=32, spp=4, max_bounces=3, denoise=False)
            rgb = scene.render_rgb(width=32, height=32, spp=4, max_bounces=3, exposure=0.0, denoise=False)

            assert png_path.is_file() and png_path.stat().st_size > 100
            assert png_path.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"
            assert exr_path.is_file() and exr_path.stat().st_size > 100
            assert exr_path.read_bytes()[:4] == b"\x76\x2f\x31\x01"
            assert len(rgb) == 32 * 32 * 3
            assert all(math.isfinite(v) for v in rgb), "NaN/Inf piksel üretildi"
            mean_val = sum(rgb) / len(rgb)
            assert mean_val > 0.05, f"Görüntü beklenmedik biçimde karanlık: mean={mean_val}"

            # Hata bildirimi doğrulaması
            try:
                scene.load_file(str(tmp_dir / "yok_boyle_bir_dosya.photon"))
                raise AssertionError("Olmayan dosya yüklemesi hata vermeliydi")
            except pe.PhotonError as err:
                assert str(err), "Hata iletisi boş olmamalı"

    print(f"test_python_api OK (photon_c {ver})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

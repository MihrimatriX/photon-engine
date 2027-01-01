"""Sofranın döngü animasyonu: kare başına bir sahne yazar ve render eder. Yarıda kesilirse kaldığı yerden sürer.

    python bench/gallery/film.py <photon_render> <varlık klasörü> <kare klasörü> [--frames 144] [--res 1280x800] [--spp 192] [--jobs 2]

Sahne yüklenirken ekran kartı boş kalmasın diye iki süreç yan yana çalışır. Her süreç sahneyi kart belleğine ayrıca
koyar: 8 GB'lık kartta ikiden fazlası belleği doldurur ve hepsi durma noktasına gelir. Bitince video:

    photon_render <kare klasörü> --video sofra.mp4 --fps 24
"""
import argparse
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import sofra

p = argparse.ArgumentParser()
p.add_argument("exe"), p.add_argument("assets"), p.add_argument("out")
p.add_argument("--frames", type=int, default=144), p.add_argument("--only"), p.add_argument("--res", default="1280x800")
p.add_argument("--spp", default="192"), p.add_argument("--jobs", type=int, default=2)
a = p.parse_args()
exe, assets, out = str(Path(a.exe).resolve()), Path(a.assets).resolve(), Path(a.out).resolve()
size = tuple(int(x) for x in a.res.split("x"))


def frame(i):
    image = out / f"kare.{i:04d}.png"
    if image.exists():
        return
    scene = sofra.scene(assets, out / "sahne", turn=i / a.frames, size=size, name=f"kare_{i:04d}")
    part = image.with_suffix(".part.png")
    r = subprocess.run([exe, str(scene), "--res", a.res, "--spp", a.spp, "--out", str(part)], capture_output=True)
    scene.unlink()
    if r.returncode:
        raise SystemExit(f"kare {i}: {r.stderr.decode('utf-8', 'replace')[-400:]}")
    part.replace(image)
    print(i, r.stdout.decode("utf-8", "replace").strip().splitlines()[-1][:90], flush=True)


sofra.scene(assets, out / "sahne", turn=0.0, size=size, name="ilk").unlink()  # ortak haritalar bir kez üretilir
with ThreadPoolExecutor(a.jobs) as pool:
    list(pool.map(frame, [int(x) for x in a.only.split(",")] if a.only else range(a.frames)))

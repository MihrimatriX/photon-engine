"""Sofranın döngü animasyonu. Yarıda kesilirse kaldığı yerden sürer.

    python bench/gallery/film.py <photon_render> <varlık klasörü> <kare klasörü> [--frames 144] [--res 1280x800] [--spp 128] [--jobs 2]

Sahne bir kez kurulup .photonpack olarak açılır (ikili geometri); kare başına yalnız kamera, ışıklar ve alev yazılır.
Yüklenirken ekran kartı boş kalmasın diye iki süreç yan yana çalışır. Her süreç sahneyi kart belleğine ayrıca
koyar: 8 GB'lık kartta ikiden fazlası belleği doldurur ve hepsi durma noktasına gelir. Bitince video:

    photon_render <kare klasörü> --video sofra.mp4 --fps 24
"""
import argparse
import json
import subprocess
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import sofra

p = argparse.ArgumentParser()
p.add_argument("exe"), p.add_argument("assets"), p.add_argument("out")
p.add_argument("--frames", type=int, default=144), p.add_argument("--only"), p.add_argument("--res", default="1280x800")
p.add_argument("--spp", default="128"), p.add_argument("--jobs", type=int, default=2)
a = p.parse_args()
exe, assets, out = str(Path(a.exe).resolve()), Path(a.assets).resolve(), Path(a.out).resolve()
size = tuple(int(x) for x in a.res.split("x"))


def find(nodes, name):
    return next((n for k in nodes for n in [k if k.get("name") == name else find(k.get("children", []), name)] if n), None)


def frame(i):
    image = out / f"kare.{i:04d}.png"
    if image.exists():
        return
    camera, lights, flame = sofra.motion(i / a.frames)
    project = json.loads(base)
    project.update(camera=camera, lights=lights)
    find(project["nodes"], "Alev")["geometry"] = flame["geometry"]
    scene = work / f"kare_{i:04d}.photon"
    scene.write_text(json.dumps(project, ensure_ascii=False), encoding="utf-8")
    part = image.with_suffix(".part.png")
    r = subprocess.run([exe, str(scene), "--res", a.res, "--spp", a.spp, "--out", str(part)], capture_output=True)
    scene.unlink()
    if r.returncode:
        raise SystemExit(f"kare {i}: {r.stderr.decode('utf-8', 'replace')[-400:]}")
    part.replace(image)
    print(i, *[x for x in r.stdout.decode("utf-8", "replace").splitlines() if x.startswith("Sahne:")], flush=True)


work = out / "sahne"
if not (work / "project.photon").exists():
    first, pack = sofra.scene(assets, work, turn=0.0, size=size, name="ilk"), work / "ilk.photonpack"
    subprocess.run([exe, str(first), "--pack", str(pack)], check=True, capture_output=True)
    with zipfile.ZipFile(pack) as z:
        z.extractall(work)
    first.unlink(), pack.unlink()
base = (work / "project.photon").read_text(encoding="utf-8")
with ThreadPoolExecutor(a.jobs) as pool:
    list(pool.map(frame, [int(x) for x in a.only.split(",")] if a.only else range(a.frames)))

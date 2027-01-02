#!/usr/bin/env python3
"""Galeri sahnelerinin modellerini ve HDRI'larını resmi adreslerinden indirir (~700 MB). Yalnız standart kütüphane.

    python bench/gallery/fetch.py <klasör>
"""
import hashlib
import json
import sys
import urllib.request
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

# Khronos örnekleri sabit bir commit'ten: render'lar yeniden üretilebilir kalır.
KHRONOS = "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/6927e3f720516e33929f0361d564a2c075f4b3d2/Models/"
GLB = ["ABeautifulGame", "AnisotropyBarnLamp", "MosquitoInAmber", "ToyCar", "CommercialRefrigerator", "SheenWoodLeatherSofa"]
HAVEN = ["vintage_microscope", "tea_set_01", "strawberry_chocolate_cake", "mid_century_lounge_chair", "mantel_clock_01", "wine_bottles_01",
         "lemon", "marble_bust_01", "pocket_watch", "food_lychee_01:2k", "wood_table_worn", "plastered_wall_05:2k"]
ACG = ["Fingerprints009", "Smear002", "SurfaceImperfections014"]
HDRI = ["photo_studio_loft_hall", "studio_small_09", "studio_small_08", "monochrome_studio_02", "brown_photostudio_02",
        "artist_workshop", "cayley_interior", "wooden_lounge", "poly_haven_studio"]
SALLE = "https://casual-effects.com/g3d/data10/research/model/salle_de_bain/salle_de_bain.zip"


def get(url):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "gallery-fetch/1.0"}), timeout=120) as r:
        return r.read()


def haven(out, asset):
    """Poly Haven glTF'i ve yanındaki dosyalar: (yol, adres, md5). ad:2k başka çözünürlük ister."""
    asset, _, res = asset.partition(":")
    folder = (out / "ph" / asset).resolve()
    g = json.loads(get(f"https://api.polyhaven.com/files/{asset}"))["gltf"][res or "4k"]["gltf"]
    files = [(folder / f"{asset}.gltf", g["url"], g["md5"])]
    for rel, f in g["include"].items():
        path = (folder / rel).resolve()
        if not path.is_relative_to(folder):
            raise ValueError(f"güvensiz yol: {rel}")
        files.append((path, f["url"], f["md5"]))
    return files


def download(job):
    path, url, md5 = job
    if path.exists():
        return 0
    data = get(url)
    if md5 and hashlib.md5(data).hexdigest() != md5:
        raise ValueError(f"özet tutmuyor: {url}")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return len(data)


def main():
    out = Path(sys.argv[1])
    jobs = [(out / "khronos" / f"{n}.glb", f"{KHRONOS}{n}/glTF-Binary/{n}.glb", None) for n in GLB]
    jobs += [(out / "hdri" / f"{h}_4k.hdr", f"https://dl.polyhaven.org/file/ph-assets/HDRIs/hdr/4k/{h}_4k.hdr", None) for h in HDRI]
    jobs.append((out / "salle" / "salle_de_bain.zip", SALLE, None))
    jobs += [(out / "acg" / f"{a}.zip", f"https://ambientcg.com/get?file={a}_2K-JPG.zip", None) for a in ACG]
    with ThreadPoolExecutor(8) as pool:
        for files in pool.map(lambda a: haven(out, a), HAVEN):
            jobs += files
        total = sum(pool.map(download, jobs))
    with zipfile.ZipFile(out / "salle" / "salle_de_bain.zip") as z:
        z.extractall(out / "salle" / "x")
    for a in ACG:
        with zipfile.ZipFile(out / "acg" / f"{a}.zip") as z:
            z.extractall(out / "acg" / a)
    print(f"{len(jobs)} dosya, {total / 1e6:.0f} MB indirildi")


if __name__ == "__main__":
    main()

"""Uygulamayla gelen örnek sahneler: assets/scenes/*.photonpack ve başlangıç ekranındaki küçük resimleri.

    python bench/gallery/ornekler.py <photon_render> <varlıklar> [ad ...]

Galeri sahneleri paketlenir, sonra indirmesi küçük olsun diye dokuları küçültülür: renk ve veri dokuları JPEG, HDRI
1K ya da 2K. Geometri ve malzemeler aynı kalır. Yalnız CC0 modeller: uygulamayı dağıtan kimseye atıf yükü binmez.
pip install pillow numpy
"""
import io
import json
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

import numpy as np
from PIL import Image

import scenes
import sofra

ROOT = Path(__file__).resolve().parents[2]
# ad: (dokunun en uzun kenarı, HDRI genişliği). Arka planı görünen sahnelerin HDRI'ı 2K.
SAMPLES = {"sofra": (2048, 2048), "araba": (2048, 2048), "mikroskop": (2048, 1024), "pasta": (2048, 1024), "cay": (2048, 1024)}
LIMITS = {"plastered_wall_05": 1024}  # odak dışındaki duvar


def read_hdr(data):
    """Radiance RGBE (satır satır RLE) → float32 RGB."""
    f = io.BytesIO(data)
    while f.readline().strip():
        pass
    _, h, _, w = f.readline().split()
    h, w, buf, at = int(h), int(w), data, f.tell()
    out = np.empty((h, 4, w), np.uint8)
    for y in range(h):
        if buf[at:at + 2] != b"\x02\x02":
            raise ValueError("RLE olmayan HDR")
        at += 4
        for c in range(4):
            x = 0
            while x < w:
                n = buf[at]
                if n > 128:
                    out[y, c, x:x + n - 128] = buf[at + 1]
                    x, at = x + n - 128, at + 2
                else:
                    out[y, c, x:x + n] = np.frombuffer(buf, np.uint8, n, at + 1)
                    x, at = x + n, at + 1 + n
    rgb, e = out[:, :3].astype(np.float32), out[:, 3:].astype(np.int32)
    return np.where(e > 0, np.ldexp(rgb, e - 136), 0).transpose(0, 2, 1)


def write_hdr(img):
    h, w, _ = img.shape
    m, e = np.frexp(img.max(2))
    scale = np.where(img.max(2) > 1e-32, np.ldexp(np.float32(1), 8 - e), 0)
    rgbe = np.dstack([np.clip(img * scale[..., None] + 0.5, 0, 255), np.where(scale > 0, e + 128, 0)]).astype(np.uint8)
    out = bytearray(f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {h} +X {w}\n".encode())
    for row in rgbe:  # satır başlığı RLE'dir ama veri olduğu gibi yazılır: gürültülü fotoğrafta tekrar yoktur
        out += bytes((2, 2, w >> 8, w & 255))
        for c in range(4):
            line = row[:, c].tobytes()
            for x in range(0, w, 128):
                part = line[x:x + 128]
                out.append(len(part))
                out += part
    return bytes(out)


def shrink(name, data, size, hdri, lossless):
    """(yeni ad, yeni içerik). lossless: ışıma dokusu; JPEG siyah piksellere ışık sızdırırdı."""
    stem, ext = name.rsplit(".", 1)
    if ext == "hdr":
        img = read_hdr(data)
        k = img.shape[1] // hdri
        if k > 1:
            h, w = img.shape[0] // k, img.shape[1] // k
            img = img[:h * k, :w * k].reshape(h, k, w, k, 3).mean((1, 3))  # enerji korunur
        return name, write_hdr(img)
    if ext not in ("png", "jpg", "jpeg"):
        return name, data
    img = Image.open(io.BytesIO(data))
    limit = next((v for k, v in LIMITS.items() if k in name), size)
    alpha = img.mode in ("RGBA", "LA", "P") and img.convert("RGBA").getextrema()[3][0] < 255
    if img.mode.startswith("I") or (alpha and max(img.size) <= limit):
        return name, data
    if max(img.size) > limit:
        img = img.resize([max(1, round(s * limit / max(img.size))) for s in img.size], Image.Resampling.LANCZOS)
    out = io.BytesIO()
    if alpha or lossless:
        img.save(out, "PNG", optimize=True)
    else:
        img.convert("L" if img.mode in ("1", "L") else "RGB").save(out, "JPEG", quality=88, subsampling=0, optimize=True)
        stem, ext = stem, "jpg"
    return (f"{stem}.{ext}", out.getvalue()) if len(out.getvalue()) < len(data) else (name, data)


def slim(src, dst, size, hdri):
    with zipfile.ZipFile(src) as z:
        glow = {m.get("maps", {}).get("emission") for m in json.loads(z.read("project.photon"))["materials"]}
        names = {n: shrink(n, z.read(n), size, hdri, n in glow) if n.startswith("assets/") else (n, z.read(n)) for n in z.namelist()}

    def rename(v):
        if isinstance(v, dict):
            return {k: rename(x) for k, x in v.items()}
        if isinstance(v, list):
            return [rename(x) for x in v]
        return names[v][0] if isinstance(v, str) and v in names else v
    project = rename(json.loads(names["project.photon"][1]))
    names["project.photon"] = ("project.photon", json.dumps(project, ensure_ascii=False).encode())
    with zipfile.ZipFile(dst, "w") as z:
        for name, data in names.values():
            info = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))  # tarih yok: aynı girdi aynı dosyayı verir
            photo = name.endswith((".jpg", ".png"))
            z.writestr(info, data, zipfile.ZIP_STORED if photo else zipfile.ZIP_DEFLATED, 9)


def main():
    render, assets = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    out = ROOT / "assets" / "scenes"
    out.mkdir(exist_ok=True)
    for name in sys.argv[3:] or SAMPLES:
        size, hdri = SAMPLES[name]
        with tempfile.TemporaryDirectory() as tmp:
            tmp = Path(tmp)
            if name == "sofra":
                project = sofra.scene(assets, tmp)
            else:
                project = tmp / f"{name}.photon"
                scenes.SCENES[name](assets, project)
            subprocess.run([render, project, "--pack", tmp / "ham.photonpack"], check=True, stdout=subprocess.DEVNULL)
            slim(tmp / "ham.photonpack", out / f"{name}.photonpack", size, hdri)
        thumb = ROOT / "assets" / "branding" / f"demo_{name}.jpg"
        subprocess.run([render, out / f"{name}.photonpack", "--res", "400x225", "--spp", "1024", "--out", thumb], check=True, stdout=subprocess.DEVNULL)
        print(f"{name}: {(out / f'{name}.photonpack').stat().st_size / 1e6:.1f} MB")


if __name__ == "__main__":
    main()

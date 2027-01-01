#!/usr/bin/env python3
"""Gerçek fotoğraf ↔ PhotonEngine karşılaştırması (Objects With Lighting veri seti).

Malzeme yalnız `inputs/` fotoğraflarından kestirilir; ileri model PhotonEngine'in kendisidir (python/photon_engine.py,
CPU yolu). Sonra cisim, kestirimde hiç kullanılmayan fotoğrafların (gt_*) kamerasından ve ışığında render edilip
fotoğrafla karşılaştırılır.

    python bench/photo/owl.py fit  <photon_c.dll> <veri/apple/test> <çalışma klasörü>
    python bench/photo/owl.py test <photon_c.dll> <veri/apple/test> <çalışma klasörü> <görsel klasörü> [--spp N]

Model: saydam olmayan dielektrik (Disney, IOR 1,5), tepe noktası başına albedo + cismin tamamı için tek
pürüzlülük. Gereken paketler: numpy, Pillow, OpenEXR.

Eksenler: veri seti Z yukarı, motor Y yukarı: (x, y, z) → (x, z, −y). Bu dönüşümle veri setinin ortam haritası
motorun haritasıyla aynı düzene gelir (+X ortada, +y dörtte birde); yeniden örnekleme gerekmez.
"""
from __future__ import annotations

import ctypes
import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "python"))
import photon_engine  # noqa: E402

GAMMA = 2.2                                   # veri setinin tek ton eğrisi: y = (x · 2^pozlama)^(1/2,2)
TO_Y_UP = np.array([[1, 0, 0], [0, 0, 1], [0, -1, 0]], dtype=np.float64)
TABLE = 0.001                                 # masa z = 0'dadır; taramadaki mesh altında masadaki yansımayı da içerir, kesilir
ROUGHNESS = (0.05, 0.1, 0.15, 0.2, 0.25, 0.3, 0.4, 0.5)


# ─────────────────────────────── veri ───────────────────────────────

class Camera:
    def __init__(self, path):
        rows = [np.array(l.split(), dtype=np.float64) for l in Path(path).read_text().strip().splitlines()]
        k, self.R, self.t = np.array(rows[:3]), np.array(rows[3:6]), rows[6]
        self.f, self.c = k[0, 0], np.array([k[0, 2], k[1, 2]])
        self.size = int(rows[7][0]), int(rows[7][1])
        self.eye = -self.R.T @ self.t
        if tuple(self.c * 2) != self.size:
            raise ValueError(f"ana nokta ortada değil: {path}")

    def project(self, p):
        """Dünya noktası → piksel (merkezler 0,5) ve derinlik."""
        q = p @ self.R.T + self.t
        return q[:, :2] / q[:, 2:] * self.f + self.c, q[:, 2]


def read_photo(path, exposure):
    """Doğrusal ışınım ve doymamış piksel maskesi."""
    a = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255
    return a ** GAMMA / 2.0 ** exposure, a.max(-1) < 0.985


def read_mask(path):
    a = np.asarray(Image.open(path).convert("L"))
    return a > a.max() / 2


def number(path):
    return float(Path(path).read_text().split()[0])


def read_ply(path):
    """trimesh'in yazdığı ikili PLY: float xyz + uchar/int üçgen listesi."""
    data = Path(path).read_bytes()
    end = data.index(b"end_header\n") + 11
    head = data[:end].decode("ascii", "replace")
    if "binary_little_endian" not in head or "property list uchar int vertex_indices" not in head:
        raise ValueError(f"beklenmeyen PLY düzeni: {path}")
    count = {l.split()[1]: int(l.split()[2]) for l in head.splitlines() if l.startswith("element")}
    v = np.frombuffer(data, "<f4", count["vertex"] * 3, end).reshape(-1, 3).astype(np.float64)
    f = np.frombuffer(data, np.dtype([("n", "u1"), ("i", "<i4", 3)]), count["face"], end + v.shape[0] * 12)
    if (f["n"] != 3).any():
        raise ValueError("yalnız üçgen mesh")
    return v, f["i"].astype(np.int64)


# ─────────────────────────────── mesh ve doku atlası ───────────────────────────────

def spread(x):
    for s, m in ((16, 0x030000FF), (8, 0x0300F00F), (4, 0x030C30C3), (2, 0x09249249)):
        x = (x | x << s) & m
    return x


class Mesh:
    """Tepe rengini dokuya taşır: her üçgen 2×2 texel'lik bir göz. Texel merkezlerinde c0, c1, c2 ve
    c1+c2−c0 durduğu için çift doğrusal süzme üçgen içinde tam olarak tepe renklerinin doğrusal karışımını verir.
    Gözler Morton sırasındadır: mipmap komşu göze taşarsa yüzeyde de komşu olan renkle karışır."""

    def __init__(self, path):
        self.v, f = read_ply(path)
        a, b, c = (self.v[f[:, k]] for k in range(3))
        n = np.cross(b - a, c - a)
        keep = (np.linalg.norm(n, axis=1) > 0) & (np.minimum(np.minimum(a, b), c)[:, 2] > TABLE)
        f, n, mid = f[keep], n[keep], ((a + b + c) / 3)[keep]
        q = ((mid - mid.min(0)) / np.ptp(mid, axis=0).max() * 1023).astype(np.int64)
        order = np.argsort(spread(q[:, 0]) | spread(q[:, 1]) << 1 | spread(q[:, 2]) << 2, kind="stable")
        used, f = np.unique(f[order], return_inverse=True)
        self.v, self.f, n = self.v[used], f.reshape(-1, 3), n[order]
        self.n = np.zeros_like(self.v)
        for k in range(3):
            for ax in range(3):
                self.n[:, ax] += np.bincount(self.f[:, k], n[:, ax], len(self.v))
        self.n /= np.maximum(np.linalg.norm(self.n, axis=1, keepdims=True), 1e-20)
        # Morton eğrisi üzerinde göz yerleşimi
        self.side = 1 << math.ceil(math.log2(math.sqrt(len(self.f))))
        i = np.arange(len(self.f))
        self.cell = np.stack([sum((i >> 2 * b & 1) << b for b in range(12)), sum((i >> 2 * b + 1 & 1) << b for b in range(12))], 1)

    def write_glb(self, path):
        corner = np.array([[0.5, 0.5], [1.5, 0.5], [0.5, 1.5]])
        uv = ((self.cell[:, None] * 2 + corner) / (2 * self.side)).reshape(-1, 2).astype("<f4")
        p = (self.v[self.f.reshape(-1)] @ TO_Y_UP.T).astype("<f4")
        n = (self.n[self.f.reshape(-1)] @ TO_Y_UP.T).astype("<f4")
        idx = np.arange(len(p), dtype="<u4")
        blobs, views, at = [idx.tobytes(), p.tobytes(), n.tobytes(), uv.tobytes()], [], 0
        for k, b in enumerate(blobs):
            views.append({"buffer": 0, "byteOffset": at, "byteLength": len(b), "target": 34962 if k else 34963})
            at += len(b)
        acc = [{"bufferView": 0, "componentType": 5125, "count": len(idx), "type": "SCALAR"},
               {"bufferView": 1, "componentType": 5126, "count": len(p), "type": "VEC3", "min": p.min(0).tolist(), "max": p.max(0).tolist()},
               {"bufferView": 2, "componentType": 5126, "count": len(p), "type": "VEC3"},
               {"bufferView": 3, "componentType": 5126, "count": len(p), "type": "VEC2"}]
        doc = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "Cisim"}],
               "meshes": [{"primitives": [{"indices": 0, "attributes": {"POSITION": 1, "NORMAL": 2, "TEXCOORD_0": 3}}]}],
               "accessors": acc, "bufferViews": views, "buffers": [{"byteLength": at}]}
        j = json.dumps(doc).encode()
        j += b" " * (-len(j) % 4)
        with open(path, "wb") as out:
            out.write(b"glTF" + np.array([2, 28 + len(j) + at, len(j)], "<u4").tobytes() + b"JSON" + j)
            out.write(np.array([at], "<u4").tobytes() + b"BIN\0" + b"".join(blobs))

    def write_texture(self, path, color):
        import OpenEXR
        c = color[self.f]
        tex = np.zeros((2 * self.side, 2 * self.side, 3), np.float32) + color.mean(0, dtype=np.float32)
        x, y = self.cell[:, 0] * 2, self.cell[:, 1] * 2
        tex[y, x], tex[y, x + 1], tex[y + 1, x] = c[:, 0], c[:, 1], c[:, 2]
        tex[y + 1, x + 1] = np.clip(c[:, 1] + c[:, 2] - c[:, 0], 0, 1)
        with OpenEXR.File({"compression": OpenEXR.ZIP_COMPRESSION, "type": OpenEXR.scanlineimage}, {"RGB": tex}) as f:
            f.write(str(path))


# ─────────────────────────────── render ───────────────────────────────

class Engine:
    """Tek cisimli sahne; malzeme ya da ışık değişince yeniden yüklenir, kamera değişince yüklenmez."""

    def __init__(self, library, work):
        self.library, self.work, self.scene = str(library), work, None

    def load(self, material, hdr=None):
        """hdr yoksa ortam siyahtır (yalnız ışıma)."""
        env = {"rotation": 0.0, "mirrored": False, "ground": {"enabled": False}, "background": {"mode": "environment"}}
        env.update({"hdr": Path(hdr).resolve().as_posix(), "intensity": 1.0} if hdr else {"zenith": [0, 0, 0], "horizon": [0, 0, 0]})
        project = {"format": "photon-project", "version": 2, "environment": env, "lights": [],
                   "materials": [{"name": "Cisim", "type": "disney", "specular": 0.5, **material}],
                   "nodes": [{"name": "Cisim", "type": "group", "source": (self.work / "mesh.glb").resolve().as_posix(),
                              "children": [{"sourceIndex": 0, "name": "Cisim", "type": "mesh", "material": 0}]}]}
        path = self.work / "sahne.photon"
        path.write_text(json.dumps(project), encoding="utf-8")
        if self.scene:
            self.scene.close()
        self.scene = photon_engine.Scene(self.library)
        self.scene.load_file(str(path))

    def render(self, cam, spp, scale=1.0, bounces=8, denoise=False):
        """Gerçek kameranın yerinden doğrusal ışınım (yuvarlanma dahil; ana nokta ortada)."""
        w, h = round(cam.size[0] * scale), round(cam.size[1] * scale)
        y_up = lambda p: tuple(TO_Y_UP @ p)
        self.scene.set_camera(y_up(cam.eye), y_up(cam.eye + cam.R[2]), y_up(-cam.R[1]), math.degrees(2 * math.atan(cam.c[1] / cam.f)))
        buf = np.empty((h, w, 3), np.float32)
        s = self.scene
        s._check(s._lib.photon_render_to_rgb_buffer(s._handle, w, h, spp, bounces, 0.0, int(denoise), buf.ctypes.data_as(ctypes.POINTER(ctypes.c_float))))
        return buf


def bilinear(img, xy):
    """xy: piksel koordinatı, merkezler 0,5."""
    h, w = img.shape[:2]
    x, y = np.clip(xy[..., 0] - 0.5, 0, w - 1.001), np.clip(xy[..., 1] - 0.5, 0, h - 1.001)
    i, j = x.astype(int), y.astype(int)
    a, b = (x - i)[..., None], (y - j)[..., None]
    return (img[j, i] * (1 - a) + img[j, i + 1] * a) * (1 - b) + (img[j + 1, i] * (1 - a) + img[j + 1, i + 1] * a) * b


# ─────────────────────────────── malzeme kestirimi ───────────────────────────────

def visible(xy, z, width, tolerance=0.004):
    """Derinlik tamponu (tepe noktaları pikselden sıktır; 3×3 en küçük, arada kalan boşlukları kapatır)."""
    i, j = np.floor(xy).astype(int).T
    j, near = j + 1, np.full((j.max() + 4, width + 2), np.inf)
    i = np.clip(i, -1, width) + 1
    np.minimum.at(near, (np.maximum(j, 0), i), z)
    for axis in (0, 1):
        near = np.minimum(near, np.minimum(np.roll(near, 1, axis), np.roll(near, -1, axis)))
    return z < near[np.maximum(j, 0), i] + tolerance


class Views:
    """Girdi fotoğraflarının tepe noktalarına izdüşümü."""

    def __init__(self, engine, data, mesh):
        self.engine, self.mesh, self.items, self.scale = engine, mesh, [], 0.5
        ev = number(data / "inputs" / "exposure.txt")
        self.white = 0.985 ** GAMMA / 2.0 ** ev
        for p in sorted((data / "inputs").glob("camera_*.txt")):
            cam = Camera(p)
            lin, ok = read_photo(p.with_name(p.name.replace("camera", "image")).with_suffix(".png"), ev)
            mask = read_mask(p.with_name(p.name.replace("camera", "mask")).with_suffix(".png"))
            half = lin.reshape(lin.shape[0] // 2, 2, lin.shape[1] // 2, 2, 3).mean((1, 3))  # render ile aynı çözünürlük
            uv, z = cam.project(mesh.v)
            inside = bilinear((mask & ok)[..., None].astype(np.float32), uv)[:, 0] > 0.999
            seen = visible(uv * self.scale, z, round(cam.size[0] * self.scale))
            away = cam.eye - mesh.v
            facing = (away / np.linalg.norm(away, axis=1, keepdims=True) * mesh.n).sum(1)
            self.items.append((cam, uv * self.scale, bilinear(lin, uv).astype(np.float32),
                               np.where(inside & seen & (facing > 0.25), facing, 0).astype(np.float32), ok.mean() < 0.99,
                               np.where((bilinear(mask[..., None].astype(np.float32), uv)[:, 0] > 0.999) & seen & (facing > 0.25), bilinear(half, uv / 2).max(-1), np.nan).astype(np.float32)))
        if sum(i[4] for i in self.items) > len(self.items) / 2:  # kar, açık gökyüzü: patlayan yer her karede var, ayırt etmez
            self.items = [i[:4] + (False,) + i[5:] for i in self.items]

    def shade(self, hdr, material, spp, step=1):
        """Her görünüş için tepe noktalarındaki ışınım."""
        self.engine.load(material, hdr)
        return np.stack([bilinear(self.engine.render(cam, spp, self.scale, denoise=True), uv).astype(np.float32) for cam, uv, *_ in self.items[::step]])

    def gloss_error(self, model, trust, step=1):
        """Parlamaların keskinliği: en parlak %5'in dağılım farkı (ekran uzayı). Piksel piksel hata, keskin parlamayı
        bir piksel kaymada iki kez cezalandırıp hep mat malzeme seçtirir; dağılım kaymadan etkilenmez."""
        level, total = np.linspace(0.95, 0.9995, 40), 0.0
        for i, m, t in zip(self.items[::step], model, trust):
            on = np.isfinite(i[5])
            a, b = (np.minimum(np.quantile(x[on], level), self.white) ** (1 / GAMMA) for x in (i[5], m.max(-1)))
            total += t * ((a - b) ** 2).mean()
        return math.sqrt(total / trust.sum())

    def photos(self, step=1):
        return np.stack([i[2] for i in self.items[::step]]), np.stack([i[3] for i in self.items[::step]]), np.array([i[4] for i in self.items[::step]])


def solve(photo, diff, gloss, w, glare, albedo):
    """Dayanıklı en küçük kareler: çarpan · (albedo · diff/eski_albedo + gloss) + perde ≈ fotoğraf.

    Girdi fotoğrafları elde çekilmiştir ve ışık haritası çeken kişi yokken ölçülmüştür; iki etki ayıklanır:
      çarpan  Işığın önünde durunca cisim kararır. Kişi ışığı yalnız azaltabilir: en parlak oturan beşte bir,
              ışığı kapatılmamış sayılır (çarpan 1).
      perde   Işık kaynağı kadrajda patlıyorsa (glare) mercek parlaması cismin üstüne sabit bir ışık ekler.
    Bozuk fotoğrafın ağırlığı düşüktür: ancak başka fotoğrafın görmediği yerde belirleyici olur.
    Döner: albedo, görülme, hata (RMSE, ekran uzayı), fotoğraf ağırlıkları, kestirilen ışınım."""
    unit, n = diff / albedo, len(photo)
    gain, veil = np.ones((n, 1, 1), np.float32), np.zeros((n, 1, 3), np.float32)
    trust = np.where(glare, 1e-3, 1.0).astype(np.float32)[:, None, None]
    weight = w[..., None] * trust
    for _ in range(12):
        new = (weight * gain * unit * (photo - veil - gain * gloss)).sum(0) / np.maximum((weight * (gain * unit) ** 2).sum(0), 1e-12)
        model = unit * new + gloss
        known = (w > 0) & (((w > 0) & ~glare[:, None]).sum(0) >= 2)
        ratio = np.array([np.median(photo[k][s].sum(-1) / np.maximum(model[k][s].sum(-1), 1e-9)) for k, s in enumerate(known)])
        gain = np.where(glare, 1, np.minimum(ratio / np.percentile(ratio[~glare], 80), 1)).astype(np.float32)[:, None, None]
        veil = np.stack([np.maximum(np.median((photo - model)[k][s], axis=0), 0) if glare[k] else np.zeros(3) for k, s in enumerate(known)]).astype(np.float32)[:, None]
        err = np.abs(gain * model + veil - photo) / (0.04 * photo + 0.02 * photo.mean() + 1e-9)
        weight = w[..., None] * trust * gain ** 4 / (1 + err.mean(-1, keepdims=True) ** 2)
    seen = (w > 0).sum(0) >= 2
    new = np.clip(new, 0.002, 0.98)
    shown = lambda x: np.clip(x, 0, None) ** (1 / GAMMA)
    model, trust = gain * (unit * new + gloss) + veil, (trust * gain ** 4)[..., 0]
    err, w = ((shown(model) - shown(photo)) ** 2).mean(-1)[:, seen], (w * trust)[:, seen]
    return np.where(seen[:, None], new, np.median(new[seen], axis=0)), seen, math.sqrt((err * w).sum() / w.sum()), trust[:, 0], model


def fit(library, data, work):
    work.mkdir(parents=True, exist_ok=True)
    mesh, hdr, engine = Mesh(data / "neus_mesh.ply"), data / "env_512_rotated.hdr", Engine(library, work)
    mesh.write_glb(work / "mesh.glb")
    views = Views(engine, data, mesh)
    print(f"{len(mesh.v)} tepe, {len(mesh.f)} üçgen, doku {2 * mesh.side}², {len(views.items)} girdi fotoğrafı", flush=True)
    # Siyah cisim yalnız yansımayı verir; farkı yayınık paydır (yüzeyler arası yansıma dahil).
    black = lambda r: {"baseColor": [0, 0, 0], "roughness": r}
    # 1) Pürüzlülük: her dördüncü girdi fotoğrafıyla, parlamaların dağılımı fotoğrafa en yakın olan.
    photo, w, glare = views.photos(4)
    base = views.shade(hdr, {"baseColor": [0.4] * 3, "roughness": 0.3}, 16, 4) - views.shade(hdr, black(0.3), 16, 4)
    trace = {}
    for r in ROUGHNESS:
        _, _, err, trust, model = solve(photo, base, views.shade(hdr, black(r), 16, 4), w, glare, 0.4)
        trace[r] = views.gloss_error(model, trust, 4)
        print(f"pürüzlülük {r:.2f}: parlama hatası {trace[r]:.5f}, piksel hatası {err:.5f}", flush=True)
    rough = min(trace, key=trace.get)
    # 2) Albedo: bütün girdi fotoğrafları; sonraki turlar yüzeyler arası yansımayı kestirilen renkle hesaplar
    #    (salınarak yakınsar, bu yüzden geometrik ortalamayla sönümlü).
    photo, w, glare = views.photos()
    gloss, albedo, material = views.shade(hdr, black(rough), 32), np.float32(0.4), {"baseColor": [0.4] * 3}
    for turn in range(3):
        full = views.shade(hdr, {**material, "roughness": rough}, 32)
        new, seen, err, trust, _ = solve(photo, np.maximum(full - gloss, 0), gloss, w, glare, albedo)
        albedo = np.sqrt(new * albedo) if turn else new
        mesh.write_texture(work / "albedo.exr", albedo)
        material = {"baseColor": [1, 1, 1], "maps": {"albedo": (work / "albedo.exr").resolve().as_posix()}}
        print(f"tur {turn + 1}: girdi hatası {err:.5f}, güvenilen fotoğraf {(trust > 0.5).sum()}/{len(trust)}, görülen tepe %{seen.mean() * 100:.1f}, ortalama albedo {albedo[seen].mean(0).round(3)}", flush=True)
    (work / "fit.json").write_text(json.dumps({"roughness": rough, "trace": trace}), encoding="utf-8")


# ─────────────────────────────── sınama ───────────────────────────────

def display(lin, ev):
    return np.clip(np.clip(lin, 0, None) * 2.0 ** ev, 0, 1) ** (1 / GAMMA)


def psnr(a, b, mask):
    return -10 * math.log10(((a - b)[mask] ** 2).mean())


def balanced(lin, photo, mask):
    """Veri setinin kuralı: doymamış piksellerde ortalama mutlak hatayı en aza indiren kanal başına ölçek
    (renk dengesi pozlamadan en çok 2 kat ayrılabilir)."""
    use = mask & (photo.max(-1) < 1)
    x, y = lin[use], photo[use]
    cost = lambda s, k: np.abs(np.clip(x[:, k] * s, 0, 1) ** (1 / GAMMA) - y[:, k]).mean()
    scale = []
    for k in range(3):
        centre, width = math.log2(np.median(y[:, k] ** GAMMA) / max(np.median(x[:, k]), 1e-9)), 1.0
        for _ in range(5):
            grid = np.linspace(centre - width, centre + width, 21)
            centre, width = grid[int(np.argmin([cost(2.0 ** g, k) for g in grid]))], width / 8
        scale.append(2.0 ** centre)
    return np.array(scale)


def crop_box(mask, size, margin=0.35, aspect=4 / 3):
    ys, xs = np.nonzero(mask)
    cx, cy = (xs.min() + xs.max()) / 2, (ys.min() + ys.max()) / 2
    h = max(np.ptp(ys) * (1 + margin), np.ptp(xs) * (1 + margin) / aspect)
    h = min(h, size[1], size[0] / aspect)
    w = h * aspect
    x, y = np.clip(cx - w / 2, 0, size[0] - w), np.clip(cy - h / 2, 0, size[1] - h)
    return tuple(int(round(v)) for v in (x, y, x + w, y + h))


def test(library, data, work, out, spp):
    out.mkdir(parents=True, exist_ok=True)
    name, engine = data.parent.name, Engine(library, work)
    rough = json.loads((work / "fit.json").read_text(encoding="utf-8"))["roughness"]
    material = {"baseColor": [1, 1, 1], "maps": {"albedo": (work / "albedo.exr").resolve().as_posix()}, "roughness": rough}
    cams = {p.stem[-4:]: Camera(p) for p in sorted(data.glob("gt_camera_*.txt"))}
    engine.load({"baseColor": [0, 0, 0], "specular": 0.0, "emission": [1, 1, 1]})
    cover = {k: engine.render(c, 32, bounces=1)[..., :1].clip(0, 1) for k, c in cams.items()}
    rows = []
    for k, cam in cams.items():
        ev = number(data / f"gt_exposure_{k}.txt")
        photo = np.asarray(Image.open(data / f"gt_image_{k}.png").convert("RGB"), np.float64) / 255
        mask = read_mask(data / f"gt_mask_{k}.png")
        engine.load(material, data / f"gt_env_512_rotated_{k}.hdr")
        lin = engine.render(cam, spp, denoise=True).astype(np.float64)
        shown, scale = display(lin, ev), balanced(lin, photo, mask)
        row = {"gorunus": k, "psnr": round(psnr(shown, photo, mask), 2), "psnr_dengeli": round(psnr(display(lin * scale, 0), photo, mask), 2),
               "olcek": (scale / 2.0 ** ev).round(3).tolist(), "taramada_olmayan_yuzde": round(100 * float((cover[k][mask] < 0.5).mean()), 2)}
        rows.append(row)
        print(name, row, flush=True)
        # Görsel: maske içinde ve taramanın kapladığı yerde render, başka her yerde fotoğrafın kendisi.
        a = cover[k] * mask[..., None]
        box = crop_box(mask, cam.size)
        for tag, img in (("foto", photo), ("render", shown * a + photo * (1 - a)), ("cisim_foto", photo * a + 0.5 * (1 - a)), ("cisim_render", shown * a + 0.5 * (1 - a))):
            im = Image.fromarray((np.clip(img, 0, 1) * 255 + 0.5).astype(np.uint8))
            (im.crop(box) if tag.startswith("cisim") else im).save(out / f"{name}_{k}_{tag}.png")
    (out / f"{name}.json").write_text(json.dumps({"cisim": name, "puruzluluk": rough, "spp": spp, "sonuc": rows}, indent=1), encoding="utf-8")


def main():
    a = sys.argv[1:]
    spp = int(a[a.index("--spp") + 1]) if "--spp" in a else 512
    if a[0] == "fit":
        fit(Path(a[1]), Path(a[2]), Path(a[3]))
    else:
        test(Path(a[1]), Path(a[2]), Path(a[3]), Path(a[4]), spp)


if __name__ == "__main__":
    main()

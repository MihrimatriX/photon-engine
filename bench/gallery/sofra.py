"""Natürmort: motorun zor konularını tek sahnede toplayan sofra. Sabit kare ve animasyon aynı tanımdan çıkar.

  * iç içe kırılma: kadehte şarap (1,345) ve bardakta su (1,333), cam (1,52) ile ortak yüzeyde bağıl indisle buluşur
  * kostik: küçük ve parlak güneş camdan, sudan ve şaraptan geçip masaya düşer
  * yüzey altı saçılma: yanan mum, üzüm, limon ve mermer büst
  * kir: kadehte parmak izi ve dudak izi, üzümde buğu, masada nesnelerin dibine oturan kir

Cam, sıvı, mum ve üzüm burada gerçek ölçüleriyle üretilir (metre); büst, limon, saat ve masa dokusu Poly Haven'dan
(CC0), parmak izi dokusu ambientCG'den (CC0).
"""
import json
import math
import random
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

import photonscene as ps

GLASS, WINE, WATER = 1.52, 1.345, 1.333
SEGMENTS = 192


# ── Döner yüzeyler ───────────────────────────────────────────────────────

def spline(points, step=0.0013):
    """Noktalardan geçen Catmull–Rom eğrisi, yaklaşık eşit aralıklı."""
    p = [points[0]] + list(points) + [points[-1]]
    out = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        n = max(2, int(math.dist(b, c) / step))
        for i in range(n):
            t = i / n
            out.append(tuple(0.5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t * t
                                    + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t ** 3) for k in (0, 1)))
    out.append(tuple(points[-1]))
    return [(max(r, 0.0), y) for r, y in out]


def offset(profile, thickness):
    """Profili dış normali yönünde kalınlık(t) kadar iter (t: 0 başlangıç, 1 son)."""
    out = []
    for i, (r, y) in enumerate(profile):
        a, b = profile[max(i - 1, 0)], profile[min(i + 1, len(profile) - 1)]
        dr, dy = b[0] - a[0], b[1] - a[1]
        l, h = math.hypot(dr, dy) or 1.0, thickness(i / (len(profile) - 1))
        out.append((max(r + dy / l * h, 0.0), y - dr / l * h))
    return out


def lathe(name, material, profile, at=(0, 0, 0), sharp=40.0, warp=None, v0=0.0):
    """Profili Y ekseni çevresinde döndürür. Yön: eğri yukarı çıkarken normal dışa bakar. UV metre cinsindendir
    (u çevreye, v eğri boyuna; u tam sayıda döner). warp(x, y, z) → (x, y, z) köşeleri kaydırır."""
    clean = [profile[0]] + [q for p, q in zip(profile, profile[1:]) if math.dist(p, q) > 1e-7]
    rows, run = [], v0
    for i, (r, y) in enumerate(clean):
        if i:
            run += math.dist(clean[i - 1], clean[i])
        ts = [(b[0] - a[0], b[1] - a[1]) for a, b in ((clean[i - 1], clean[i]) if i else (clean[0], clean[1]),
                                                      (clean[i], clean[i + 1]) if i + 1 < len(clean) else (clean[-2], clean[-1]))]
        ts = [(a / math.hypot(a, b), b / math.hypot(a, b)) for a, b in ts]
        if ts[0][0] * ts[1][0] + ts[0][1] * ts[1][1] > math.cos(math.radians(sharp)):
            m = (ts[0][0] + ts[1][0], ts[0][1] + ts[1][1])
            l = math.hypot(*m)
            rows.append((r, y, run, (m[0] / l, m[1] / l)))
        else:
            rows += [(r, y, run, ts[0]), (r, y, run, ts[1])]
    p, n, uv, idx = [], [], [], []
    for r, y, v, (tr, ty) in rows:
        for s in range(SEGMENTS + 1):
            a = 2 * math.pi * s / SEGMENTS
            c, d = math.cos(a), math.sin(a)
            q = (r * c, y, r * d)
            p += [x + o for x, o in zip(warp(*q) if warp else q, at)]
            n += [ty * c, -tr, ty * d]
            uv += [s / SEGMENTS, v]
    w = SEGMENTS + 1
    for i in range(len(rows) - 1):
        if rows[i][:2] == rows[i + 1][:2]:
            continue
        for s in range(SEGMENTS):
            a, b, c, d = i * w + s, i * w + s + 1, (i + 1) * w + s, (i + 1) * w + s + 1
            if rows[i][0] > 1e-9:
                idx += [a, c, b]
            if rows[i + 1][0] > 1e-9:
                idx += [b, c, d]
    return {"name": name, "type": "mesh", "material": material,
            "geometry": {"p": [round(x, 8) for x in p], "n": [round(x, 5) for x in n], "uv": [round(x, 6) for x in uv], "i": idx}}


def vessel(name, inner, outer, level, at, mats, meniscus=0.0011):
    """Kap ve içindeki sıvı. Sıvının değdiği iç duvar yalnız bir kez vardır ve cam→sıvı bağıl indisini taşır.
    inner: dipten ağza iç profil, outer: tabandan ağza dış profil (ikisi de yukarı doğru)."""
    cut = next(i for i, (_, y) in enumerate(inner) if y > level)
    (r0, y0), (r1, y1) = inner[cut - 1], inner[cut]
    edge = (r0 + (r1 - r0) * (level - y0) / (y1 - y0), level)
    rim = [((outer[-1][0] + inner[-1][0]) / 2 + (outer[-1][0] - inner[-1][0]) / 2 * math.cos(a),
            inner[-1][1] + (outer[-1][0] - inner[-1][0]) / 2 * math.sin(a)) for a in [math.pi * i / 12 for i in range(13)]]
    dry = [edge] + inner[cut:]
    def height(x, z):  # menisküs: sıvı cama değdiği yerde tırmanır
        return meniscus * math.exp((math.hypot(x, z) - edge[0]) / 0.0013) - meniscus
    rings = [edge[0] * (1 - (1 - i / 60) ** 2) for i in range(60, -1, -1)]
    top = lathe(f"{name} sıvı yüzeyi", mats[2], [(r, level) for r in rings], at, warp=lambda x, y, z: (x, y + height(x, z), z))
    smooth_normals(top)
    return [lathe(f"{name} cam", mats[0], outer + rim[1:-1] + dry[::-1], at),
            lathe(f"{name} cam–sıvı", mats[1], inner[:cut] + [edge], at), top]


def smooth_normals(node):
    """Köşe normallerini üçgenlerden yeniden hesaplar (dönerken kaydırılan yüzeyler için)."""
    g = node["geometry"]
    p, idx, n = g["p"], g["i"], {}
    key = lambda i: (round(p[3 * i], 7), round(p[3 * i + 1], 7), round(p[3 * i + 2], 7))
    for t in range(0, len(idx), 3):
        a, b, c = (p[3 * i:3 * i + 3] for i in idx[t:t + 3])
        u, v = ps.sub(b, a), ps.sub(c, a)
        m = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        for i in idx[t:t + 3]:
            n[key(i)] = ps.add(n.get(key(i), (0, 0, 0)), m)
    for i in range(len(p) // 3):
        m = n.get(key(i), (0, 1, 0))
        l = ps.length(m) or 1.0
        g["n"][3 * i:3 * i + 3] = [round(x / l, 5) for x in m]


def ball(name, material, at, r, squash=(1, 1, 1)):
    """Küre; squash eksenlerindeki ölçek."""
    return {"name": name, "type": "sphere", "radius": r, "material": material,
            "xf": [squash[0], 0, 0, at[0], 0, squash[1], 0, at[1], 0, 0, squash[2], at[2], 0, 0, 0, 1]}


# ── Parmak izi haritası ──────────────────────────────────────────────────

def smudges(acg, out, circumference, height):
    """Kadehin pürüzlülük haritası: tutulan yerde dört parmak ve başparmak, ağız kenarında dudak izi, her yerde çok
    hafif bulaşık buğusu. Harita kadehi bir kez sarar; ölçek gerçektir (parmak ucu ~17 mm)."""
    w = 4096
    px = w / circumference  # piksel / metre
    h = int(height * px)
    src = Image.open(acg / "Fingerprints009/Fingerprints009_2K-JPG_Opacity.jpg").convert("L")
    haze = Image.open(acg / "Smear002/Smear002_2K-JPG_Roughness.jpg").convert("L").resize((1024, 1024))
    base = Image.new("L", (w, h))
    for x in range(0, w, 1024):
        for y in range(0, h, 1024):
            base.paste(haze, (x, y))
    base = base.point(lambda v: int(v * 0.10))
    # Dokudaki belirgin izler (merkez ve yarı boy, 2048'lik görüntüde).
    prints = [(780, 860, 190, 130), (760, 1290, 190, 120), (1480, 230, 150, 170), (420, 1040, 120, 140), (1850, 900, 180, 120)]
    def stamp(u, y, i, size, angle, gain):
        cx, cy, a, b = prints[i]
        tile = src.crop((cx - a, cy - b, cx + a, cy + b))
        k = size * px / (2 * a)
        mask = Image.new("L", tile.size)  # parmak ucunun değme alanı ovaldir, baskı kenara doğru zayıflar
        ImageDraw.Draw(mask).ellipse((int(a * 0.16), int(b * 0.10), int(a * 1.84), int(b * 1.90)), fill=255)
        mask = mask.filter(ImageFilter.GaussianBlur(min(a, b) * 0.13))
        tile = ImageChops.multiply(tile, mask).resize((int(2 * a * k), int(2 * b * k)), Image.LANCZOS).rotate(angle, expand=True)
        layer = Image.new("L", (w, h))
        layer.paste(tile.point(lambda v: min(255, int(v * gain))), (int(u * w - tile.width / 2), int(h - y * px - tile.height / 2)))
        return layer
    rng = random.Random(4)
    # u: lathe açısı / 360; kamera kabaca u = 0,19'a bakar. y: kâsenin dibinden yay uzunluğu (şarap ~0,058'de biter).
    for u, y, i, size, angle, gain in [(0.120, 0.104, 0, 0.022, 72, 2.2), (0.180, 0.098, 1, 0.023, 84, 2.5), (0.240, 0.091, 4, 0.022, 97, 2.2),
                                       (0.292, 0.081, 3, 0.019, 108, 2.0), (0.640, 0.088, 2, 0.024, 20, 2.0), (0.820, 0.095, 4, 0.023, 60, 1.6)]:
        base = ImageChops.lighter(base, stamp(u, y, i, size, angle, gain))
    for k in range(9):  # dudak izi: ağız kenarında üst üste yatık izler
        base = ImageChops.lighter(base, stamp(0.33 + rng.uniform(-0.03, 0.03), height - 0.006 + rng.uniform(-0.003, 0.002), k % 5,
                                              rng.uniform(0.014, 0.022), rng.uniform(-15, 15), 1.5))
    base.save(out / "kadeh_izleri.png")
    return out / "kadeh_izleri.png"


def bowl_profile():
    inner = spline([(0.0, 0.1020), (0.010, 0.1025), (0.022, 0.1062), (0.0335, 0.1155), (0.0405, 0.1320), (0.0418, 0.1480), (0.0398, 0.1700),
                    (0.0362, 0.1950), (0.0335, 0.2140)])
    shell = offset(inner, lambda t: 0.0010 + 0.0016 * (1 - t) ** 3)
    start = next(i for i, (r, _) in enumerate(shell) if r > 0.0125)
    foot = spline([(0.0362, 0.0012), (0.0360, 0.0021), (0.0300, 0.0034), (0.0170, 0.0058), (0.0078, 0.0110), (0.0046, 0.0240), (0.0039, 0.0480),
                   (0.0041, 0.0760), (0.0058, 0.0915), shell[start]])
    under = [(0.0, 0.0016), (0.0200, 0.0014), (0.0345, 0.0), (0.0358, 0.0004)]
    return inner, spline(under)[:-1] + foot[:-1] + shell[start:]


def tumbler_profile():
    inner = spline([(0.0, 0.0105), (0.0200, 0.0105), (0.0275, 0.0118), (0.0305, 0.0160), (0.0318, 0.0400), (0.0335, 0.0700), (0.0350, 0.0960)])
    outer = spline([(0.0, 0.0012), (0.0240, 0.0012), (0.0285, 0.0), (0.0315, 0.0014), (0.0330, 0.0070), (0.0340, 0.0400), (0.0353, 0.0700), (0.0366, 0.0960)])
    return inner, outer


# ── Sahne ────────────────────────────────────────────────────────────────

def textures(folder, name, res):
    t = folder / name / "textures"
    return {k: (t / f"{name}_{s}_{res}.jpg").as_posix() for k, s in
            (("albedo", "diff"), ("normal", "nor_gl"), ("roughness", "rough"), ("roughness", "arm")) if (t / f"{name}_{s}_{res}.jpg").exists()}


def scene(assets, out, turn=None, size=(1920, 1200), spp=1024, name="sofra", close=False):
    """turn: animasyon döngüsündeki yer, 0..1 (None: sabit kare). Kamera masanın önünde süzülür, güneş kayar ve kostikler
    masada gezer, alev titrer; 1'de 0'daki kareye dönülür."""
    wave = (lambda k, phase=0.0: math.sin(2 * math.pi * k * turn + phase)) if turn is not None else (lambda k, phase=0.0: 0.0)
    a, ph, acg = assets, assets / "ph", assets / "acg"
    out.mkdir(parents=True, exist_ok=True)
    inner, outer = bowl_profile()
    length = sum(math.dist(p, q) for p, q in zip(outer, outer[1:]))
    bowl = sum(math.dist(p, q) for p, q in zip(inner, inner[1:]))
    prints = out / "kadeh_izleri.png"
    if not prints.exists():
        smudges(acg, out, 2 * math.pi * 0.042, bowl)
    M, index = [], {}
    def mat(key, **m):
        index[key] = len(M)
        M.append(m)
        return index[key]
    wine = {"color": [0.72, 0.075, 0.095], "distance": 0.016}
    # Kadehin v'si tabandan başlar; harita yalnız kâsenin boyuna yayılır: v = (yol − sap) / kâse.
    mat("kadeh", type="disney", baseColor=[1, 1, 1], metallic=0, roughness=0.0, specular=0.5, ior=GLASS, specularTransmission=1.0,
        mapping="uv", texScale=1.0, maps={"roughness": prints.as_posix()}, pbr={"roughness": {"channel": "r", "range": [0.0, 0.55]}},
        texPlacement={"offset": [0, 0], "rotation": 0, "stretch": 1.0})
    mat("şarap–cam", type="glass", ior=WINE / GLASS, roughness=0.0, tint=[1, 1, 1], absorption=wine)
    mat("şarap", type="glass", ior=WINE, roughness=0.0, tint=[1, 1, 1], absorption=wine)
    mat("cam", type="glass", ior=GLASS, roughness=0.0, tint=[1, 1, 1])
    mat("su–cam", type="glass", ior=WATER / GLASS, roughness=0.0, tint=[1, 1, 1])
    mat("su", type="glass", ior=WATER, roughness=0.0, tint=[1, 1, 1])
    mat("kabarcık", type="glass", ior=1 / WATER, roughness=0.0, tint=[1, 1, 1])
    mat("mum", type="disney", baseColor=[0.95, 0.88, 0.74], metallic=0, roughness=0.42, specular=0.45,
        subsurface={"weight": 1.0, "radius": [1.0, 0.62, 0.34], "scale": 0.006, "anisotropy": 0.0})
    mat("fitil", type="disney", baseColor=[0.02, 0.017, 0.015], metallic=0, roughness=0.9, specular=0.3)
    mat("alev", type="lambert", albedo=[0, 0, 0], emission=[92, 41, 9])
    for k, tone in enumerate(([0.36, 0.40, 0.085], [0.41, 0.39, 0.090], [0.30, 0.37, 0.085])):
        mat(f"üzüm {k}", type="disney", baseColor=tone, metallic=0, roughness=0.20, specular=0.5,
            subsurface={"weight": 1.0, "radius": [0.85, 1.0, 0.25], "scale": 0.0048, "anisotropy": 0.5}, mapping="box", texScale=22,
            maps={"dirtMask": (acg / "SurfaceImperfections014/SurfaceImperfections014_2K-JPG_Opacity.jpg").as_posix()},
            pbr={"dirt": {"color": [0.62, 0.66, 0.52], "amount": 0.34, "roughness": 0.75, "radius": 0.0}})
    mat("masa", type="disney", baseColor=[0.5, 0.35, 0.22], metallic=0, roughness=0.5, specular=0.5, mapping="uv", texScale=1.0,
        maps=textures(ph, "wood_table_worn", "4k"),
        pbr={"tint": [0.62, 0.55, 0.50], "roughness": {"range": [0.0, 0.75]}, "dirt": {"color": [0.02, 0.015, 0.011], "amount": 0.9, "roughness": 0.7, "radius": 0.012}})
    mat("duvar", type="disney", baseColor=[0.16, 0.14, 0.12], metallic=0, roughness=0.9, specular=0.2, mapping="uv", texScale=1.0,
        maps=textures(ph, "plastered_wall_05", "2k"), pbr={"tint": [0.34, 0.27, 0.22]})

    nodes = []
    def quad(name, material, corner, u, v, tile):
        n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        n = ps.mul(n, 1 / ps.length(n))
        p = corner + ps.add(corner, u) + ps.add(ps.add(corner, u), v) + ps.add(corner, v)
        lu, lv = ps.length(u) / tile, ps.length(v) / tile
        nodes.append({"name": name, "type": "mesh", "material": index[material],
                      "geometry": {"p": p, "n": n * 4, "uv": [0, 0, lu, 0, lu, lv, 0, lv], "i": [0, 1, 2, 0, 2, 3]}})
    quad("Masa", "masa", [-1.2, 0, 0.9], [2.4, 0, 0], [0, 0, -1.7], 0.9)
    quad("Duvar", "duvar", [-4, -0.5, -2.1], [8, 0, 0], [0, 4, 0], 1.6)

    nodes += vessel("Kadeh", inner, outer, 0.1400, [0.0, 0.0, 0.0], (index["kadeh"], index["şarap–cam"], index["şarap"]))
    stem = length - bowl
    uv = nodes[-3]["geometry"]["uv"]
    uv[1::2] = [1 - min(max((v - stem) / bowl, 0.001), 0.999) if v <= length else 0.999 for v in uv[1::2]]

    cup = [0.118, 0.0, -0.045]
    ti, to = tumbler_profile()
    nodes += vessel("Bardak", ti, to, 0.0640, cup, (index["cam"], index["su–cam"], index["su"]))
    rng = random.Random(11)
    for k in range(70):  # bardağın içine tutunmuş hava kabarcıkları
        r, ang, y = rng.uniform(0.0002, 0.0007), rng.uniform(0, 2 * math.pi), rng.uniform(0.014, 0.060)
        wall = next(q for q in ti if q[1] >= y)[0]
        nodes.append(ball(f"Kabarcık {k}", index["kabarcık"], ps.add(cup, ((wall - r * 1.02) * math.cos(ang), y, (wall - r * 1.02) * math.sin(ang))), r))

    # Mum: erimiş havuzlu üst, yanlardan akan damlalar, fitil ve alev.
    ct, ch, cr = [-0.155, 0.0, -0.105], 0.150, 0.024
    drips = [(rng.uniform(0, 2 * math.pi), rng.uniform(0.012, 0.055), rng.uniform(0.0011, 0.0022)) for _ in range(9)]
    def melt(x, y, z):
        r, ang = math.hypot(x, z), math.atan2(z, x)
        if r < cr * 0.9 or y < 0.01:
            return x, y, z
        push = sum(w * math.exp(-((ang - c + math.pi) % (2 * math.pi) - math.pi) ** 2 / 0.018) *
                   max(0.0, min(1.0, (y - (ch - l)) / 0.004)) * (1.25 if y < ch - l + 0.006 else 0.8) for c, l, w in drips)
        k = (r + push + 0.0004 * math.sin(ang * 3 + y * 90)) / r
        return x * k, y, z * k
    side = [(0.0, 0.0), (cr, 0.0)] + [(cr, ch * i / 110) for i in range(1, 108)]
    lip = spline([(cr, ch * 107 / 110), (cr * 0.985, ch + 0.0010), (cr * 0.93, ch + 0.0016), (cr * 0.84, ch), (cr * 0.72, ch - 0.0050), (cr * 0.4, ch - 0.0066), (0.0, ch - 0.0068)])
    wax = lathe("Mum", index["mum"], side + lip[1:], ct, warp=melt)
    smooth_normals(wax)
    nodes.append(wax)
    flick = 1 + 0.05 * wave(7, 1) + 0.05 * wave(16) * wave(3, 2)
    lean = 0.0020 * wave(3) + 0.0012 * wave(8, 2)
    nodes.append(lathe("Fitil", index["fitil"], [(0.0009, ch - 0.008), (0.0009, ch + 0.0045), (0.0006, ch + 0.0060), (0.0, ch + 0.0062)], ct,
                       warp=lambda x, y, z: (x + 9 * max(0, y - ch + 0.004) ** 2 * 6, y, z)))
    fh = 0.030 * flick
    flame = spline([(0.0, 0.0), (0.0030, 0.0022), (0.0046, 0.0075), (0.0041, 0.0130), (0.0024, 0.0200), (0.0008, 0.0270), (0.0, 0.0300)], 0.0004)
    nodes.append(lathe("Alev", index["alev"], [(r, ch + 0.0035 + y / 0.030 * fh) for r, y in flame], ct,
                       warp=lambda x, y, z: (x + lean * ((y - ch) / 0.03) ** 2 + 0.0008, y, z)))

    # Üzüm salkımı: birbirine değen taneler, aşağıdan yukarı yerleştirilir.
    grapes, tries = [], 0
    while len(grapes) < 46 and tries < 60000:
        tries += 1
        r = rng.uniform(0.0084, 0.0105)
        u, v = rng.gauss(0, 0.030), rng.gauss(0, 0.017)
        x, z = -0.108 + u * 0.95 + v * 0.2, 0.085 + v - u * 0.25
        y = r
        for gx, gy, gz, gr in grapes:
            d = math.hypot(x - gx, z - gz)
            if d < (r + gr) * 0.985:
                y = max(y, gy + math.sqrt(((r + gr) * 0.985) ** 2 - d * d))
        if y < 0.041 - 0.35 * abs(u):
            grapes.append((x, y, z, r))
    for k, (x, y, z, r) in enumerate(grapes):
        # Taneler hafif uzundur ve her biri başka yöne yatar: R · diag(1, s, 1).
        s, tilt, turn = rng.uniform(1.04, 1.16), rng.uniform(0.2, 1.4), rng.uniform(0, 6.283)
        c, d, e, f = math.cos(tilt), math.sin(tilt), math.cos(turn), math.sin(turn)
        rot = [[e, d * f, -c * f], [0, c, d], [f, -d * e, c * e]]
        m = [rot[i][j] * (s if j == 1 else 1) if j < 3 else (x, y, z)[i] for i in range(3) for j in range(4)] + [0, 0, 0, 1]
        nodes.append({"name": f"Üzüm {k}", "type": "sphere", "radius": r, "material": index[f"üzüm {k % 3}"], "xf": m})

    def prop(asset, turn, at, scale=1.0, override=None):
        path = ph / asset / f"{asset}.gltf"
        lo, _ = ps.bounds(path)
        nodes.append(ps.model(path, asset, ps.matrix(scale, turn, (at[0], at[1] - lo[1] * scale, at[2])), override))
    prop("marble_bust_01", 10, (0.265, 0.0, -0.250), 0.46)
    # Limon yan yatar: Ry(25°) · Rz(82°).
    k, c, d, e, f = 0.85, math.cos(1.43), math.sin(1.43), math.cos(0.44), math.sin(0.44)
    nodes.append(ps.model(ph / "lemon/lemon.gltf", "Limon", [k * e * c, -k * e * d, k * f, -0.022, k * d, k * c, 0, 0.0335 * k,
                                                            -k * f * c, k * f * d, k * e, 0.128, 0, 0, 0, 1]))
    prop("food_lychee_01", 80, (-0.205, 0.0, 0.065))
    prop("pocket_watch", -32, (0.232, 0.0, 0.020))

    # Güneş sol arkadan, 50 dereceden gelir: kostikler kadehin önündeki boş masaya düşer. 
    az = math.radians(-122 + 15 * wave(1, 0.9))
    sun = [1.55 * math.cos(az), 1.42, 1.55 * math.sin(az)]
    eye_az, eye_y, eye_r = math.radians(84 - 9 * wave(1)), 0.275 - 0.022 * wave(1, 1.2), 0.76
    cam = ps.camera((0.02 + eye_r * math.cos(eye_az), eye_y, eye_r * math.sin(eye_az)), (0.022, 0.072, 0.012), mm=60, fstop=5.6,
                    focus=(0.0, 0.15, 0.04), blades=9)
    if close:  # parmak izleri: kâsenin yakın planı
        cam = ps.camera((0.13, 0.245, 0.34), (0.004, 0.158, 0), mm=85, fstop=16, focus=(0.012, 0.16, 0.038), blades=9)
    ps.write(out / f"{name}.photon", nodes=nodes, cam=cam, hdr=a / "hdri/artist_workshop_4k.hdr", rotation=150, env=0.16,
             lights=[ps.softbox(sun, (0.0, 0.05, 0.0), 0.045, 0.045, 17500, (1.0, 0.80, 0.58), name="Güneş"),
                     ps.softbox((-1.3, 0.9, 0.5), (0, 0.1, 0), 0.7, 0.9, 3.2, (0.62, 0.78, 1.0), name="Pencere")],
             materials=M, tonemap=4, exposure=0.0, bounces=24, size=size, spp=spp)
    return out / f"{name}.photon"


if __name__ == "__main__":
    import sys
    assets, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    print(scene(assets, out), scene(assets, out, size=(1440, 1800), name="sofra_yakin", close=True))

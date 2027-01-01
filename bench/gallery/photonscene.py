"""`.photon` projesi yazan küçük yardımcı: kamera, ışık, fon ve glTF yerleştirme. Yalnız standart kütüphane.

Motorun sözleşmesi: sağ el, Y yukarı, metre. Kamera hedef + küresel konumla (radius, theta, phi) yazılır.
"""
import json
import math
import struct
from pathlib import Path


def sub(a, b): return [x - y for x, y in zip(a, b)]
def add(a, b): return [x + y for x, y in zip(a, b)]
def mul(a, s): return [x * s for x in a]
def length(a): return math.sqrt(sum(x * x for x in a))


def camera(eye, target, mm=50.0, fstop=0.0, focus=None, blades=0, shift=(0.0, 0.0)):
    """35 mm eşdeğeri odak uzaklığı (24 mm sensör yüksekliği). fstop > 0 alan derinliği açar; focus bir nokta."""
    d = sub(eye, target)
    r = length(d)
    cam = {"target": list(target), "radius": r, "theta": math.acos(d[1] / r), "phi": math.atan2(d[2], d[0]),
           "fov": math.degrees(2 * math.atan(12.0 / mm)), "focalLengthMm": mm, "shiftX": shift[0], "shiftY": shift[1]}
    if fstop > 0:
        fwd = mul(d, -1 / r)
        cam.update(aperture=mm * 0.001 / (2 * fstop), fStop=fstop, apertureBlades=blades, focusExplicit=focus is not None,
                   focusDistance=sum(x * y for x, y in zip(sub(focus, eye), fwd)) if focus else r)
    return cam


def matrix(scale=1.0, turn=0.0, at=(0, 0, 0)):
    """Ölçek, Y ekseni etrafında dönüş (derece), öteleme; satır öncelikli 4×4."""
    c, s = math.cos(math.radians(turn)) * scale, math.sin(math.radians(turn)) * scale
    return [c, 0, s, at[0], 0, scale, 0, at[1], -s, 0, c, at[2], 0, 0, 0, 1]


def softbox(at, target, w, h, power, color=(1, 1, 1), visible=False, name="Softbox"):
    return {"type": "area", "name": name, "enabled": True, "position": list(at), "target": list(target), "width": w,
            "height": h, "intensity": power, "color": list(color), "twoSided": False, "visibleToCamera": visible}


def _gltf(path):
    data = Path(path).read_bytes()
    if data[:4] == b"glTF":
        n = struct.unpack("<I", data[12:16])[0]
        return json.loads(data[20:20 + n])
    return json.loads(data)


def _matmul(a, b):
    return [sum(a[i * 4 + k] * b[k * 4 + j] for k in range(4)) for i in range(4) for j in range(4)]


def _local(n):
    if "matrix" in n:
        m = n["matrix"]
        return [m[c * 4 + r] for r in range(4) for c in range(4)]
    t, (x, y, z, w), s = n.get("translation", [0, 0, 0]), n.get("rotation", [0, 0, 0, 1]), n.get("scale", [1, 1, 1])
    r = [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 2 * (x * y + z * w), 1 - 2 * (x * x + z * z),
         2 * (y * z - x * w), 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]
    return [r[0] * s[0], r[1] * s[1], r[2] * s[2], t[0], r[3] * s[0], r[4] * s[1], r[5] * s[2], t[1],
            r[6] * s[0], r[7] * s[1], r[8] * s[2], t[2], 0, 0, 0, 1]


def gltf_parts(path):
    """Sahnedeki parçalar: (düğüm adı, malzeme adı, alt köşe, üst köşe), dosya sırasıyla, dünya uzayında."""
    g, out = _gltf(path), []

    def visit(i, parent):
        n = g["nodes"][i]
        m = _matmul(parent, _local(n))
        if "mesh" in n:
            for p in g["meshes"][n["mesh"]]["primitives"]:
                a = g["accessors"][p["attributes"]["POSITION"]]
                lo, hi = a["min"], a["max"]
                corners = [[(lo, hi)[i >> k & 1][k] for k in range(3)] for i in range(8)]
                pts = [[sum(m[r * 4 + c] * v[c] for c in range(3)) + m[r * 4 + 3] for r in range(3)] for v in corners]
                mat = g["materials"][p["material"]].get("name", "") if "material" in p else ""
                out.append((n.get("name", g["meshes"][n["mesh"]].get("name", "")), mat,
                            [min(q[k] for q in pts) for k in range(3)], [max(q[k] for q in pts) for k in range(3)]))
        for c in n.get("children", []):
            visit(c, m)

    for r in g["scenes"][g.get("scene", 0)]["nodes"]:
        visit(r, [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1])
    return out


def bounds(path):
    parts = gltf_parts(path)
    return [min(p[2][k] for p in parts) for k in range(3)], [max(p[3][k] for p in parts) for k in range(3)]


def model(path, name, xf=None, override=None, only=None):
    """glTF/GLB'yi kendi malzemeleriyle ekler. override: {malzeme adı: materials indeksi}; only: yalnız bu düğümler."""
    override = override or {}
    kids = []
    for k, (node, mat, _, _) in enumerate(gltf_parts(path)):
        if only is not None and node not in only:
            continue
        kid = {"sourceIndex": k, "name": node or f"Parça {k}", "type": "mesh"}
        if mat in override:
            kid["material"] = override[mat]
        kids.append(kid)
    return {"name": name, "type": "group", "source": Path(path).resolve().as_posix(), "xf": xf or matrix(), "children": kids}


def sweep(material, width, depth, height, radius, y=0.0, back=None, name="Fon"):
    """Kıvrımlı stüdyo fonu: önde düz zemin, arkada yukarı kıvrılan duvar. back: kıvrımın başladığı −Z uzaklığı."""
    back = depth / 2 if back is None else back
    profile = [(depth, y, 0.0, 1.0)] + [(-back - radius * math.sin(t), y + radius * (1 - math.cos(t)), math.sin(t), math.cos(t))
                                       for t in (math.pi / 2 * i / 48 for i in range(49))]
    profile.append((-back - radius, y + height, 1.0, 0.0))
    p, n, uv, idx, run = [], [], [], [], 0.0
    for i, (z, py, nz, ny) in enumerate(profile):
        if i:
            run += math.hypot(z - profile[i - 1][0], py - profile[i - 1][1])
        for sx in (-1, 1):
            p += [sx * width / 2, py, z]
            n += [0.0, ny, nz]
            uv += [sx * width / 2, run]
        if i:
            a = 2 * (i - 1)
            idx += [a, a + 1, a + 3, a, a + 3, a + 2]
    return {"name": name, "type": "mesh", "material": material, "geometry": {"p": p, "n": n, "uv": uv, "i": idx}}


def write(path, *, nodes, cam, hdr=None, rotation=0.0, env=1.0, background=None, lights=(), materials=(), ground=False,
          tonemap=4, exposure=0.0, bounces=12, imager=None, size=(1920, 1080), spp=1024, sky=None):
    environment = {"rotation": rotation, "intensity": env, "mirrored": False, "ground": {"enabled": ground},
                   "background": {"mode": "environment"} if background is None else {"mode": "color", "color": list(background)}}
    if hdr:
        environment["hdr"] = Path(hdr).resolve().as_posix()
    else:
        environment.update(zenith=[0, 0, 0], horizon=[0, 0, 0])
    if sky:
        environment.update(kind="sky", sky=sky)
    Path(path).write_text(json.dumps({
        "format": "photon-project", "version": 2, "camera": cam, "environment": environment, "lights": list(lights),
        "materials": list(materials), "nodes": nodes,
        "render": {"maxBounces": bounces, "toneMap": tonemap, "exposure": exposure, "pixelFilter": "blackman-harris",
                   "filterWidth": 1.5, "denoise": True, "caustics": True, "imager": {"contrast": 1.14, "saturation": 1.06, "vignette": 0.12, "bloom": 0.03, **(imager or {})},
                   "output": {"width": size[0], "height": size[1], "spp": spp, "format": 0}}}, ensure_ascii=False, indent=1),
        encoding="utf-8")

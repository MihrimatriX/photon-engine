#!/usr/bin/env python3
"""Galeri sahneleri: internetten alınan bedava modellerle kurulan kareler. `.photon` projelerini yazar.

    python bench/gallery/fetch.py  <klasör>            # modelleri ve HDRI'ları indir (~450 MB)
    python bench/gallery/scenes.py <klasör> [ad ...]   # <klasör>/scenes/<ad>.photon
    photon_render <klasör>/scenes/mikroskop.photon --out mikroskop.png

Modellerin sahipleri ve lisansları README.md'de.
"""
import sys
from pathlib import Path

from photonscene import camera, matrix, model, softbox, sweep, write

PORTRAIT = (1440, 1800)
WARM, COOL = (1.0, 0.93, 0.84), (0.9, 0.95, 1.0)


def matte(color, rough=0.85, spec=0.35, **kw):
    return {"type": "disney", "baseColor": list(color), "metallic": 0.0, "roughness": rough, "specular": spec, **kw}


def mikroskop(a, out):
    m = a / "ph/vintage_microscope/vintage_microscope.gltf"
    write(out, size=PORTRAIT, nodes=[sweep(0, 4, 1.5, 2.5, 0.5, back=0.45), model(m, "Mikroskop", matrix(turn=-38))],
          materials=[matte((0.085, 0.11, 0.115), 0.7)],
          cam=camera((0.0, 0.33, 1.55), (0.0, 0.198, 0), 78, fstop=5.6, focus=(0, 0.25, 0.04)),
          hdr=a / "hdri/studio_small_09_4k.hdr", env=0.45, rotation=40, background=(0, 0, 0),
          lights=[softbox((-0.9, 1.0, 0.6), (0, 0.2, 0), 0.5, 0.9, 13, WARM), softbox((0.8, 0.5, -0.35), (0, 0.2, 0), 0.25, 0.9, 16, COOL)])


def saraplar(a, out):
    m = a / "ph/wine_bottles_01/wine_bottles_01.gltf"
    at = lambda node, x, z, turn: model(m, node, matrix(turn=turn, at=(x, 0, z)), only={f"wine_bottles_01_{node}"})
    # Şişeler dosyada yan yana durur (x = 0, 0.21, 0.41, 0.60); her biri yerine ayrı taşınır.
    write(out, size=PORTRAIT, nodes=[sweep(0, 6, 2, 3, 0.6, back=0.5), at("bordeaux", -0.235, 0.02, 0), at("alsace", 0.085, -0.03, 0)],
          materials=[matte((0.46, 0.33, 0.24), 0.55)], cam=camera((0.10, 0.27, 1.35), (0.03, 0.155, 0), 72, fstop=8),
          hdr=a / "hdri/brown_photostudio_02_4k.hdr", env=0.5, background=(0, 0, 0), bounces=32,
          lights=[softbox((-0.9, 0.7, -0.6), (0, 0.12, 0), 0.6, 0.9, 20, WARM), softbox((1.0, 0.7, 0.8), (0, 0.15, 0), 0.3, 0.9, 6)])


def cay(a, out):
    m = a / "ph/tea_set_01/tea_set_01.gltf"
    part = lambda names, at: model(m, names[0], matrix(at=at), only={f"tea_set_01_{n}" for n in names})
    write(out, nodes=[sweep(0, 6, 2, 3, 0.6, back=0.8),
                      part(["teapot_01", "teapot_01_lid"], (0.27, 0, -0.10)), part(["sugar_cup_01", "sugar_cup_01_lid"], (0.31, 0, -0.10)),
                      part(["saucer_circular_04"], (-0.05, 0, 0.27)), part(["cup_small_01"], (-0.05, 0.007, 0.034))],
          materials=[matte((0.16, 0.22, 0.20), 0.5)], cam=camera((0.10, 0.34, 0.95), (0.055, 0.062, 0.02), 84, fstop=5.6, focus=(0.1, 0.05, 0.12)),
          hdr=a / "hdri/brown_photostudio_02_4k.hdr", env=0.45, background=(0, 0, 0),
          lights=[softbox((-1.0, 0.7, -0.25), (0, 0, 0), 0.6, 0.6, 20, WARM)])


def pasta(a, out):
    m = a / "ph/strawberry_chocolate_cake/strawberry_chocolate_cake.gltf"
    write(out, nodes=[sweep(0, 4, 1.5, 2, 0.4, back=0.4), model(m, "Pasta", matrix(turn=20))],
          materials=[matte((0.46, 0.34, 0.27), 0.5)], cam=camera((0.0, 0.24, 0.68), (0, 0.032, 0), 85, fstop=8, focus=(0, 0.06, 0.06)),
          hdr=a / "hdri/artist_workshop_4k.hdr", env=0.6, background=(0, 0, 0),
          lights=[softbox((-0.6, 0.5, -0.45), (0, 0.03, 0), 0.4, 0.4, 26, WARM)])


def satranc(a, out):
    m = a / "khronos/ABeautifulGame.glb"
    write(out, nodes=[sweep(0, 6, 2, 3, 0.6, back=1.0), model(m, "Satranç", matrix(turn=180))],
          materials=[matte((0.085, 0.06, 0.045), 0.45)],
          cam=camera((0.34, 0.235, 0.74), (0.015, 0.078, 0.05), 65, fstop=8, focus=(0.03, 0.12, 0.22)),
          hdr=a / "hdri/photo_studio_loft_hall_4k.hdr", env=0.7, background=(0, 0, 0), bounces=24,
          lights=[softbox((-0.9, 0.8, -0.5), (0, 0.05, 0), 0.5, 0.5, 30, WARM)])


def lamba(a, out):
    m = a / "khronos/AnisotropyBarnLamp.glb"
    wall = {"name": "Duvar", "type": "mesh", "material": 0, "geometry": {
        "p": [-3, -2, 0, 3, -2, 0, 3, 2, 0, -3, 2, 0], "n": [0, 0, 1] * 4, "uv": [0, 0, 1, 0, 1, 1, 0, 1], "i": [0, 1, 2, 0, 2, 3]}}
    glow = {"type": "disney", "baseColor": [0, 0, 0], "metallic": 0.0, "roughness": 1.0, "specular": 0.0, "emission": [420, 190, 60]}
    write(out, size=PORTRAIT, nodes=[wall, model(m, "Lamba", override={"Lamp Filament": 1})], materials=[matte((0.055, 0.085, 0.085), 0.8), glow],
          cam=camera((0.50, -0.19, 0.80), (-0.005, -0.075, 0.09), 78, fstop=8, focus=(0, -0.06, 0.2)),
          hdr=a / "hdri/monochrome_studio_02_4k.hdr", env=0.4, background=(0, 0, 0), bounces=24,
          lights=[softbox((-0.5, 0.35, 0.6), (0, -0.05, 0.1), 0.15, 0.7, 12)])


def kehribar(a, out):
    m = a / "khronos/MosquitoInAmber.glb"
    write(out, nodes=[sweep(0, 3, 1, 1.5, 0.3, y=-0.0485, back=0.25), model(m, "Kehribar", matrix(turn=0))],
          materials=[matte((0.50, 0.46, 0.42), 0.5)], cam=camera((0.0, 0.05, 0.42), (0, 0.0, 0), 100, fstop=11),
          hdr=a / "hdri/studio_small_08_4k.hdr", env=0.5, background=(0, 0, 0), bounces=32,
          lights=[softbox((-0.2, 0.25, -0.35), (0, 0, 0), 0.25, 0.25, 30, WARM)])


def araba(a, out):
    m = a / "khronos/ToyCar.glb"
    write(out, nodes=[model(m, "Oyuncak araba", matrix(scale=10))], exposure=-0.3,
          cam=camera((0.50, 0.26, 0.60), (0.0, 0.055, 0.005), 78, fstop=8, focus=(0.06, 0.06, 0.12)),
          hdr=a / "hdri/poly_haven_studio_4k.hdr", env=0.9, lights=[softbox((-0.6, 0.8, 0.2), (0, 0, 0), 0.4, 0.4, 10, WARM)])


def buzdolabi(a, out):
    m = a / "khronos/CommercialRefrigerator.glb"
    write(out, nodes=[sweep(0, 12, 4, 6, 0.8, back=0.9), model(m, "Dolap", matrix(turn=24))], materials=[matte((0.50, 0.44, 0.37), 0.6)],
          cam=camera((0.2, 1.3, 4.2), (0, 1.2, 0), 75), hdr=a / "hdri/wooden_lounge_4k.hdr", env=0.7, background=(0, 0, 0), bounces=24,
          lights=[softbox((-2.0, 2.4, 2.0), (0, 1.2, 0), 1.0, 1.6, 8, WARM)])


def kanepe(a, out):
    m = a / "khronos/SheenWoodLeatherSofa.glb"
    write(out, nodes=[sweep(0, 14, 5, 7, 1.0, back=1.0), model(m, "Kanepe", matrix(turn=-20))], materials=[matte((0.34, 0.40, 0.36), 0.7)],
          cam=camera((0.0, 1.15, 4.4), (0, 0.52, 0), 55), hdr=a / "hdri/cayley_interior_4k.hdr", env=0.7, background=(0, 0, 0),
          lights=[softbox((-2.6, 2.4, 1.6), (0, 0.5, 0), 1.6, 1.6, 8, WARM)])


# Banyo: OBJ yalnız eski Phong değerleri taşır, malzemeler burada yeniden kurulur (parça sırası dosyadaki usemtl sırası).
def banyo(a, out):
    tex = (a / "salle/x/textures").resolve().as_posix()
    d = lambda c, r, **k: {"type": "disney", "baseColor": list(c), "metallic": 0.0, "roughness": r, "specular": 0.5, **k}
    mats = [d((0.90, 0.88, 0.85), 0.25, metallic=1.0), d((0.85, 0.85, 0.85), 0.3), d((0.02, 0.02, 0.02), 0.4), d((0.86, 0.86, 0.85), 0.08),
            d((0.80, 0.80, 0.79), 0.35), d((1, 1, 1), 0.35, maps={"albedo": f"{tex}/Wood_BaseColor.jpg"}),
            {"type": "disney", "baseColor": [0.93, 0.93, 0.93], "metallic": 1.0, "roughness": 0.02, "specular": 0.5}, d((0.03, 0.03, 0.03), 0.3),
            d((0.80, 0.79, 0.77), 0.7), d((0.78, 0.76, 0.72), 0.95, sheen=0.5), d((0.62, 0.60, 0.57), 0.3, metallic=1.0),
            d((0.035, 0.028, 0.025), 0.3),
            d((1, 1, 1), 0.3, maps={"albedo": f"{tex}/WoodFloor_BaseColor.jpg"}), d((0.85, 0.83, 0.78), 0.5)]  # son ikisi zemin ve etiket; etiketteki gerçek marka kullanılmaz
    k = 0.08
    kids = [{"sourceIndex": i, "type": "mesh", "material": i} for i in range(14)]  # 14: eski ışık levhası, gök onun yerini alır
    at = lambda x, y, z: (x * k, y * k, z * k)
    write(out, nodes=[{"name": "Banyo", "type": "group", "source": (a / "salle/x/salle_de_bain.obj").resolve().as_posix(), "xf": matrix(k), "children": kids}],
          materials=mats, cam=camera(at(13, 15, 20), at(-5, 9, -16), 24), exposure=4.6, bounces=16, env=1.0,
          sky={"elevation": 32, "azimuth": -70, "turbidity": 2.5, "ozone": 1.0, "groundAlbedo": 0.3, "sunSize": 0.6, "sunStrength": 1.0})


def saat(a, out):
    m = a / "ph/mantel_clock_01/mantel_clock_01.gltf"
    write(out, nodes=[sweep(0, 4, 1.5, 2, 0.4, back=0.4), model(m, "Saat", matrix(turn=-18))],
          materials=[matte((0.42, 0.30, 0.22), 0.6)], cam=camera((0.05, 0.15, 0.95), (0, 0.078, 0), 85, fstop=8, focus=(0, 0.09, 0.05)),
          hdr=a / "hdri/studio_small_09_4k.hdr", env=0.4, background=(0, 0, 0),
          lights=[softbox((-0.7, 0.6, 0.35), (0, 0.07, 0), 0.4, 0.6, 10, WARM)])


def koltuk(a, out):
    m = a / "ph/mid_century_lounge_chair/mid_century_lounge_chair.gltf"
    write(out, size=PORTRAIT, nodes=[sweep(0, 14, 5, 7, 1.2, back=1.6), model(m, "Koltuk", matrix(turn=28))],
          materials=[matte((0.40, 0.36, 0.30), 0.7)], cam=camera((0.0, 1.05, 5.4), (0, 0.56, 0), 72),
          hdr=a / "hdri/cayley_interior_4k.hdr", env=0.6, background=(0, 0, 0),
          lights=[softbox((-2.6, 2.6, 1.4), (0, 0.5, 0), 1.2, 1.2, 20, WARM)])


SCENES = {f.__name__: f for f in (satranc, mikroskop, saraplar, cay, pasta, lamba, kehribar, araba, saat, koltuk, kanepe, buzdolabi, banyo)}


def main():
    root = Path(sys.argv[1])
    out = root / "scenes"
    out.mkdir(exist_ok=True)
    for name in sys.argv[2:] or SCENES:
        SCENES[name](root, out / f"{name}.photon")
        print(out / f"{name}.photon")


if __name__ == "__main__":
    main()

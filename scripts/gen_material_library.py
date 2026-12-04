#!/usr/bin/env python3
"""Generate the procedural (texture-free) part of the material library in assets/materials/.

Hand-made presets keep their two-digit names (10_white_gloss_plastic.json ...). This script writes the
rest as "<bucket>g_<id>.json" (1g = plastics, 2g = metals, ...), so they sort right after the hand-made
ones of the same category. Re-running deletes the old generated files first; the output is deterministic.

Values:
  * Colours are given as sRGB hex and stored linear (the renderer's working space).
  * Metal F0 colours are measured reflectance (linear sRGB) from the physicallybased.info database;
    the edge tint (F82) is the F0 moved 60% toward white, like the hand-made metals.
  * Glass and liquid absorption use the renderer's "colour reached after <distance> metres" convention.
  * "tags" are English (and some trade) words, so the library search finds "steel" or "abs".

Run from the repo root:  python scripts/gen_material_library.py
"""

import glob
import json
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "assets", "materials")


def lin(hex_color):
    """sRGB hex ('#RRGGBB') -> linear [r, g, b], rounded."""
    h = hex_color.lstrip("#")
    out = []
    for i in range(3):
        c = int(h[2 * i:2 * i + 2], 16) / 255.0
        c = c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
        out.append(round(c, 4))
    return out


def edge(f0):
    return [round(c + (1.0 - c) * 0.6, 3) for c in f0]


PRESETS = []


def add(bucket, pid, name, category, tags, **fields):
    p = {"id": pid, "name": name, "category": category, "type": fields.pop("type", "generic")}
    p.update({"baseColor": [1.0, 1.0, 1.0], "roughness": 0.5, "metallic": 0, "specular": 0.5})
    p.update(fields)
    p["tags"] = tags.split()
    PRESETS.append((bucket, p))


# ── Plastik ────────────────────────────────────────────────────────────────
COLORS = [  # (id, Türkçe, English, sRGB)
    ("grey", "Gri", "grey gray", "#8A8D91"),
    ("dark_grey", "Koyu Gri", "dark grey gray anthracite", "#3A3C40"),
    ("navy", "Lacivert", "navy dark blue", "#1C2A4A"),
    ("green", "Yeşil", "green", "#2E8B47"),
    ("purple", "Mor", "purple violet", "#5E3A8C"),
    ("pink", "Pembe", "pink", "#E58FB0"),
    ("beige", "Bej", "beige cream", "#D8CBB0"),
    ("turquoise", "Turkuaz", "turquoise teal cyan", "#1FA3A0"),
    ("brown", "Kahverengi", "brown", "#5C3B24"),
    ("lime", "Fıstık Yeşili", "lime green", "#8DC63F"),
    ("light_blue", "Açık Mavi", "light blue sky", "#7DB7E8"),
]
for cid, tr, en, hx in COLORS:
    add("1g", f"{cid}_gloss_plastic", f"Parlak {tr} Plastik", "Plastik", f"{en} gloss glossy plastic abs pc injection",
        baseColor=lin(hx), roughness=0.16)
MATTE = [("black", "Siyah", "black", "#141414"), ("grey", "Gri", "grey gray", "#7E8085"),
         ("red", "Kırmızı", "red", "#B3201C"), ("blue", "Mavi", "blue", "#1F4FA0"),
         ("green", "Yeşil", "green", "#2F7A3E"), ("yellow", "Sarı", "yellow", "#E2B91E"),
         ("orange", "Turuncu", "orange", "#E06A1B"), ("beige", "Bej", "beige", "#CFC2A6")]
for cid, tr, en, hx in MATTE:
    add("1g", f"{cid}_matte_plastic", f"Mat {tr} Plastik", "Plastik", f"{en} matte textured plastic abs pp",
        baseColor=lin(hx), roughness=0.62, specular=0.4, diffuseRoughness=0.4)
for cid, tr, en, hx in [("black", "Siyah", "black", "#1A1A1C"), ("white", "Beyaz", "white", "#E6E6E2"),
                        ("navy", "Lacivert", "navy", "#1E2A44"), ("sand", "Kum", "sand beige", "#C9B896")]:
    add("1g", f"soft_touch_{cid}", f"Yumuşak Dokunuş {tr}", "Plastik", f"{en} soft touch rubberized plastic tpe",
        baseColor=lin(hx), roughness=0.66, specular=0.35, diffuseRoughness=0.6, sheen=0.25, sheenRoughness=0.6)
add("1g", "clear_acrylic", "Şeffaf Akrilik", "Plastik", "clear acrylic pmma plexiglass transparent plastic",
    type="glass", roughness=0, ior=1.49)
add("1g", "clear_polycarbonate", "Şeffaf Polikarbonat", "Plastik", "clear polycarbonate pc transparent plastic lens",
    type="glass", roughness=0, ior=1.585, abbe=30)
add("1g", "frosted_polycarbonate", "Buzlu Polikarbonat", "Plastik", "frosted polycarbonate diffuser translucent plastic",
    type="glass", roughness=0.4, ior=1.585)
add("1g", "smoked_acrylic", "Füme Akrilik", "Plastik", "smoked tinted acrylic pmma transparent grey plastic",
    type="glass", roughness=0, ior=1.49, absorption={"color": [0.35, 0.35, 0.37], "distance": 0.003})
for cid, tr, en, col in [("red", "Kırmızı", "red", [0.85, 0.06, 0.05]), ("blue", "Mavi", "blue", [0.08, 0.3, 0.9]),
                         ("green", "Yeşil", "green", [0.1, 0.75, 0.2]), ("amber", "Amber", "amber orange", [0.95, 0.45, 0.05])]:
    add("1g", f"transparent_{cid}_plastic", f"Şeffaf {tr} Plastik", "Plastik",
        f"{en} transparent tinted plastic acrylic lens indicator", type="glass", roughness=0.02, ior=1.49,
        absorption={"color": col, "distance": 0.004})
add("1g", "translucent_white_pp", "Yarı Saydam Beyaz PP", "Plastik", "translucent white polypropylene pp milky plastic",
    baseColor=lin("#E8E8E4"), roughness=0.35, diffuseTransmission=0.45, specular=0.45)
add("1g", "nylon_white", "Beyaz Naylon (SLS baskı)", "Plastik", "nylon pa12 sls 3d print white rough plastic",
    baseColor=lin("#E2E0DA"), roughness=0.85, specular=0.3, diffuseRoughness=0.8, diffuseTransmission=0.12)

# ── Metal ──────────────────────────────────────────────────────────────────
METALS = [  # (id, Türkçe, English, F0 linear)
    ("aluminum", "Alüminyum", "aluminium aluminum", [0.916, 0.923, 0.924]),
    ("nickel", "Nikel", "nickel", [0.660, 0.609, 0.526]),
    ("iron", "Demir", "iron", [0.562, 0.565, 0.578]),
    ("cobalt", "Kobalt", "cobalt", [0.662, 0.655, 0.634]),
    ("zinc", "Çinko", "zinc", [0.664, 0.824, 0.850]),
    ("lead", "Kurşun", "lead", [0.632, 0.626, 0.641]),
    ("palladium", "Paladyum", "palladium", [0.733, 0.697, 0.652]),
    ("tungsten", "Tungsten", "tungsten wolfram", [0.504, 0.498, 0.478]),
    ("bronze", "Bronz", "bronze", [0.760, 0.540, 0.330]),
    ("rose_gold", "Pembe Altın", "rose gold jewelry", [0.975, 0.720, 0.600]),
    ("white_gold", "Beyaz Altın", "white gold jewelry", [0.860, 0.830, 0.770]),
]
for mid, tr, en, f0 in METALS:
    add("2g", f"polished_{mid}", f"Parlak {tr}", "Metal", f"{en} polished metal mirror",
        baseColor=f0, roughness=0.06, metallic=1, edgeTint=edge(f0))
SATIN = [("aluminum", "Alüminyum", "aluminium aluminum", [0.916, 0.923, 0.924]),
         ("stainless", "Paslanmaz Çelik", "stainless steel inox", [0.580, 0.560, 0.530]),
         ("gold", "Altın", "gold", [0.941, 0.786, 0.396]),
         ("copper", "Bakır", "copper", [0.943, 0.625, 0.540]),
         ("brass", "Pirinç", "brass", [0.887, 0.789, 0.434]),
         ("nickel", "Nikel", "nickel", [0.660, 0.609, 0.526])]
for mid, tr, en, f0 in SATIN:
    add("2g", f"satin_{mid}", f"Saten {tr}", "Metal", f"{en} satin metal",
        baseColor=f0, roughness=0.26, metallic=1, edgeTint=edge(f0))
for mid, tr, en, f0 in SATIN[1:] + [("titanium", "Titanyum", "titanium", [0.605, 0.582, 0.542])]:
    add("2g", f"brushed_{mid}", f"Fırçalanmış {tr}", "Metal", f"{en} brushed metal anisotropic",
        baseColor=f0, roughness=0.3, metallic=1, anisotropy=0.75, edgeTint=edge(f0))
add("2g", "bead_blasted_aluminum", "Kumlanmış Alüminyum", "Metal", "bead blasted sandblasted aluminium aluminum matte metal",
    baseColor=[0.86, 0.87, 0.87], roughness=0.48, metallic=1, edgeTint=edge([0.86, 0.87, 0.87]))
add("2g", "cast_iron", "Döküm Demir", "Metal", "cast iron rough dark metal",
    baseColor=[0.32, 0.32, 0.33], roughness=0.62, metallic=1)
add("2g", "galvanized_steel", "Galvaniz Sac", "Metal", "galvanized steel zinc coated sheet metal",
    baseColor=[0.62, 0.66, 0.68], roughness=0.38, metallic=1, edgeTint=edge([0.62, 0.66, 0.68]))
add("2g", "mirror_polished_steel", "Ayna Parlatma Çelik", "Metal", "mirror polished stainless steel inox",
    baseColor=[0.6, 0.58, 0.55], roughness=0.02, metallic=1, edgeTint=edge([0.6, 0.58, 0.55]))
add("2g", "tool_steel", "Takım Çeliği", "Metal", "tool steel dark machined metal",
    baseColor=[0.42, 0.42, 0.43], roughness=0.22, metallic=1, edgeTint=edge([0.42, 0.42, 0.43]))
for cid, tr, en, hx in [("red", "Kırmızı", "red", "#C21A28"), ("blue", "Mavi", "blue", "#1E5BC6"),
                        ("gold", "Altın", "gold champagne", "#D9A93C"), ("green", "Yeşil", "green", "#2D8C4E"),
                        ("purple", "Mor", "purple violet", "#7A3DB8"), ("grey", "Gri", "grey gray titanium", "#6E7378"),
                        ("rose", "Pembe", "rose pink", "#D98A9A")]:
    add("2g", f"{cid}_anodized", f"{tr} Eloksal", "Metal", f"{en} anodized anodised aluminium aluminum",
        baseColor=lin(hx), roughness=0.32, metallic=1)

# ── Cam, taş ve sıvı ─────────────────────────────────────────────────────────
for cid, tr, en, col, dist in [("blue", "Mavi", "blue", [0.35, 0.6, 0.95], 0.01),
                               ("amber", "Amber", "amber brown bottle", [0.85, 0.45, 0.08], 0.01),
                               ("bronze", "Bronz", "bronze tinted", [0.62, 0.5, 0.38], 0.01),
                               ("cobalt", "Kobalt", "cobalt deep blue", [0.15, 0.25, 0.85], 0.008),
                               ("pink", "Pembe", "pink rose", [0.95, 0.62, 0.7], 0.01)]:
    add("3g", f"{cid}_glass", f"{tr} Cam", "Cam", f"{en} glass tinted", type="glass", roughness=0, ior=1.52,
        absorption={"color": col, "distance": dist})
add("3g", "borosilicate_glass", "Borosilikat Cam", "Cam", "borosilicate pyrex lab glass", type="glass", roughness=0, ior=1.47)
add("3g", "sapphire_crystal", "Safir Kristal (saat camı)", "Cam", "sapphire crystal watch glass", type="glass",
    roughness=0, ior=1.77, abbe=72)
add("3g", "ice", "Buz", "Cam", "ice frozen water cube", type="glass", roughness=0.04, ior=1.31,
    scattering={"density": 3.0, "color": [0.95, 0.97, 1.0], "anisotropy": 0.6})
add("3g", "frosted_satin_glass", "Saten Cam (asitli)", "Cam", "acid etched satin frosted glass", type="glass",
    roughness=0.22, ior=1.5)
GEMS = [("ruby", "Yakut", "ruby red gem", 1.77, 72, [0.9, 0.05, 0.12], 0.004),
        ("blue_sapphire", "Mavi Safir", "sapphire blue gem", 1.77, 72, [0.1, 0.2, 0.9], 0.004),
        ("emerald", "Zümrüt", "emerald green gem", 1.58, 56, [0.1, 0.8, 0.35], 0.004),
        ("amethyst", "Ametist", "amethyst purple gem", 1.54, 70, [0.6, 0.25, 0.85], 0.004),
        ("topaz", "Topaz", "topaz yellow gem", 1.62, 70, [0.98, 0.75, 0.2], 0.005),
        ("aquamarine", "Akuamarin", "aquamarine light blue gem", 1.58, 66, [0.55, 0.85, 0.95], 0.006)]
for gid, tr, en, ior, abbe, col, dist in GEMS:
    add("3g", gid, tr, "Cam", f"{en} gemstone jewelry", type="glass", roughness=0, ior=ior, abbe=abbe,
        absorption={"color": col, "distance": dist})
add("3g", "cubic_zirconia", "Zirkon Taşı", "Cam", "cubic zirconia cz gem jewelry diamond simulant", type="glass",
    roughness=0, ior=2.15, abbe=33)
LIQUIDS = [("olive_oil", "Zeytinyağı", "olive oil", 1.47, [0.75, 0.7, 0.15], 0.05, None),
           ("beer", "Bira", "beer lager", 1.34, [0.95, 0.6, 0.12], 0.05, (2.0, [1.0, 0.9, 0.7])),
           ("cola", "Kola", "cola soda soft drink", 1.35, [0.35, 0.12, 0.04], 0.02, None),
           ("whisky", "Viski", "whisky whiskey bourbon", 1.36, [0.85, 0.45, 0.1], 0.04, None),
           ("orange_juice", "Portakal Suyu", "orange juice", 1.35, [0.98, 0.55, 0.1], 0.03, (80.0, [1.0, 0.8, 0.4])),
           ("coffee", "Kahve", "coffee espresso", 1.34, [0.25, 0.12, 0.05], 0.008, None),
           ("sea_water", "Deniz Suyu", "sea water ocean pool", 1.34, [0.6, 0.88, 0.85], 0.5, None),
           ("perfume", "Parfüm", "perfume fragrance pink liquid", 1.36, [0.98, 0.75, 0.8], 0.05, None)]
for lid, tr, en, ior, col, dist, scat in LIQUIDS:
    fields = {"type": "glass", "roughness": 0, "ior": ior, "absorption": {"color": col, "distance": dist}}
    if scat:
        fields["scattering"] = {"density": scat[0], "color": scat[1], "anisotropy": 0.3}
    add("3g", lid, tr, "Cam", f"{en} liquid drink", **fields)

# ── Boya ─────────────────────────────────────────────────────────────────────
for cid, tr, en, base, flake in [("red", "Kırmızı", "red", "#8C0E12", [1.0, 0.45, 0.4]),
                                 ("black", "Siyah", "black", "#0B0C0E", [0.6, 0.62, 0.66]),
                                 ("grey", "Antrasit", "grey gray anthracite gunmetal", "#2E3034", [0.78, 0.8, 0.84]),
                                 ("green", "Yeşil", "green british racing", "#0F3A22", [0.55, 0.85, 0.6]),
                                 ("burgundy", "Bordo", "burgundy wine maroon", "#4A0A14", [0.9, 0.4, 0.45]),
                                 ("orange", "Turuncu", "orange", "#B34A0C", [1.0, 0.7, 0.35]),
                                 ("gold", "Altın", "gold", "#7A5A1E", [1.0, 0.85, 0.5]),
                                 ("purple", "Mor", "purple violet", "#35184E", [0.75, 0.55, 0.95]),
                                 ("bronze", "Bronz", "bronze brown", "#5A3A22", [0.95, 0.7, 0.5])]:
    add("4g", f"metallic_{cid}_paint", f"Metalik {tr}", "Boya", f"{en} metallic car paint automotive flake",
        baseColor=lin(base), roughness=0.4, clearCoat=1.0, clearCoatRoughness=0.02,
        flakes={"density": 0.6, "size": 0.0014, "roughness": 0.32, "color": flake})
for cid, tr, en, hx in [("white", "Beyaz", "white", "#EDEDEA"), ("yellow", "Sarı", "yellow", "#F2C10F"),
                        ("orange", "Turuncu", "orange", "#F0641E"), ("green", "Yeşil", "green", "#1E7A3A"),
                        ("blue", "Mavi", "blue", "#1546A8"), ("grey", "Gri", "grey gray nardo", "#8D9093"),
                        ("light_blue", "Bebek Mavisi", "light baby blue", "#8EC3E6")]:
    add("4g", f"gloss_{cid}_paint", f"Parlak {tr} Boya", "Boya", f"{en} gloss solid car paint lacquer",
        baseColor=lin(hx), roughness=0.3, clearCoat=1.0, clearCoatRoughness=0.02)
for cid, tr, en, hx in [("black", "Siyah", "black", "#121214"), ("grey", "Gri", "grey gray", "#55585C"),
                        ("olive", "Haki", "olive military army green khaki", "#4B5233"),
                        ("white", "Beyaz", "white", "#DADAD6"), ("navy", "Lacivert", "navy blue", "#1B2638"),
                        ("sand", "Kum", "sand desert beige", "#B9A57F")]:
    add("4g", f"matte_{cid}_paint", f"Mat {tr} Boya", "Boya", f"{en} matte flat paint satin wrap",
        baseColor=lin(hx), roughness=0.58, specular=0.45, diffuseRoughness=0.3)
for cid, tr, en, hx in [("black", "Siyah", "black", "#161617"), ("white", "Beyaz", "white", "#E4E4E0"),
                        ("grey", "Gri", "grey gray ral 7016", "#3E4247"), ("red", "Kırmızı", "red", "#9E1B1B")]:
    add("4g", f"powder_coat_{cid}", f"Toz Boya {tr}", "Boya", f"{en} powder coat coating textured",
        baseColor=lin(hx), roughness=0.45, specular=0.45, diffuseRoughness=0.35)
for cid, tr, en, base, flake in [("blue", "Mavi", "blue", [0.0, 0.05, 0.35], [0.3, 0.5, 1.0]),
                                 ("green", "Yeşil", "green", [0.0, 0.22, 0.05], [0.3, 1.0, 0.4]),
                                 ("purple", "Mor", "purple", [0.18, 0.0, 0.3], [0.8, 0.3, 1.0])]:
    add("4g", f"candy_{cid}", f"Şeker {tr} (pullu)", "Boya", f"{en} candy paint custom flake",
        baseColor=base, roughness=0.35, clearCoat=1.0, clearCoatRoughness=0.02,
        flakes={"density": 0.6, "size": 0.001, "roughness": 0.25, "color": flake})
add("4g", "chameleon_paint", "Bukalemun Boya", "Boya", "chameleon color shift flip flop paint iridescent",
    baseColor=lin("#2A1E4A"), roughness=0.3, clearCoat=1.0, clearCoatRoughness=0.02,
    thinFilm={"thickness": 520, "ior": 2.2})

# ── Kumaş ────────────────────────────────────────────────────────────────────
for cid, tr, en, hx in [("black", "Siyah", "black", "#1A1A1C"), ("grey", "Gri", "grey gray", "#6F7176"),
                        ("red", "Kırmızı", "red", "#9A1C22"), ("beige", "Bej", "beige", "#C8B79A"),
                        ("green", "Yeşil", "green", "#3E6B44"), ("mustard", "Hardal", "mustard yellow", "#C49A2A")]:
    add("5g", f"{cid}_fabric", f"{tr} Kumaş", "Kumaş", f"{en} fabric cloth cotton textile upholstery",
        baseColor=lin(hx), roughness=0.85, specular=0.3, sheen=0.8, diffuseRoughness=0.7, sheenRoughness=0.4)
for cid, tr, en, hx in [("navy", "Lacivert", "navy blue", "#1A2348"), ("emerald", "Zümrüt", "emerald green", "#0F5A3C"),
                        ("grey", "Gri", "grey gray", "#5A5C62"), ("mustard", "Hardal", "mustard", "#B8861C")]:
    add("5g", f"velvet_{cid}", f"{tr} Kadife", "Kumaş", f"{en} velvet plush",
        baseColor=lin(hx), roughness=0.8, specular=0.3, sheen=1.0, diffuseRoughness=0.9, sheenRoughness=0.3)
for cid, tr, en, hx in [("ivory", "Fildişi", "ivory white", "#EDE6D6"), ("red", "Kırmızı", "red", "#A3121E"),
                        ("champagne", "Şampanya", "champagne gold", "#D6BE8E"), ("black", "Siyah", "black", "#121214")]:
    add("5g", f"silk_{cid}", f"{tr} İpek", "Kumaş", f"{en} silk satin fabric",
        baseColor=lin(hx), roughness=0.3, specular=0.5, anisotropy=0.6, sheen=0.4, sheenRoughness=0.25)
add("5g", "denim", "Kot (Denim)", "Kumaş", "denim jeans indigo cotton",
    baseColor=lin("#2E4466"), roughness=0.88, specular=0.3, sheen=0.6, diffuseRoughness=0.8, sheenRoughness=0.5)
add("5g", "felt_grey", "Gri Keçe", "Kumaş", "felt wool grey gray",
    baseColor=lin("#7C7C7A"), roughness=0.95, specular=0.2, sheen=0.9, diffuseRoughness=1.0, sheenRoughness=0.7)
for cid, tr, en, hx in [("black", "Siyah", "black", "#141416"), ("brown", "Kahverengi", "brown tan cognac", "#6B3A1E"),
                        ("tan", "Taba", "tan camel", "#A8743F"), ("white", "Beyaz", "white", "#E9E5DC")]:
    add("5g", f"{cid}_leather", f"{tr} Deri", "Kumaş", f"{en} leather",
        baseColor=lin(hx), roughness=0.45, specular=0.45, clearCoat=0.25, clearCoatRoughness=0.3,
        sheen=0.15, sheenRoughness=0.5)

# ── Kauçuk ve silikon ─────────────────────────────────────────────────────────
for cid, tr, en, hx in [("red", "Kırmızı", "red", "#9E1E1E"), ("blue", "Mavi", "blue", "#1E3E8C"),
                        ("grey", "Gri", "grey gray", "#5E6064"), ("yellow", "Sarı", "yellow", "#D9A21B"),
                        ("green", "Yeşil", "green", "#2F6E36"), ("orange", "Turuncu", "orange", "#D2561C")]:
    add("6g", f"{cid}_rubber", f"{tr} Kauçuk", "Kauçuk", f"{en} rubber elastomer tpu grip",
        baseColor=lin(hx), roughness=0.75, specular=0.3)
add("6g", "glossy_black_rubber", "Parlak Siyah Kauçuk", "Kauçuk", "glossy black rubber tire wet",
    baseColor=[0.02, 0.02, 0.02], roughness=0.35, specular=0.35)
add("6g", "tire_rubber", "Lastik", "Kauçuk", "tire tyre rubber black",
    baseColor=[0.015, 0.015, 0.016], roughness=0.85, specular=0.25, diffuseRoughness=0.5)
for cid, tr, en, hx in [("black", "Siyah", "black", "#1C1C1E"), ("red", "Kırmızı", "red", "#C4302B"),
                        ("blue", "Mavi", "blue", "#3F7FD9"), ("pink", "Pembe", "pink", "#EAA0B8")]:
    add("6g", f"{cid}_silicone", f"{tr} Silikon", "Kauçuk", f"{en} silicone soft",
        baseColor=lin(hx), roughness=0.5, specular=0.4, diffuseTransmission=0.15)
add("6g", "clear_silicone", "Şeffaf Silikon", "Kauçuk", "clear transparent silicone gel",
    type="glass", roughness=0.15, ior=1.41, scattering={"density": 8.0, "color": [0.97, 0.98, 1.0], "anisotropy": 0.3})

# ── Yarı saydam ──────────────────────────────────────────────────────────────
for cid, tr, en, hx, radius in [("red", "Kırmızı", "red", "#B32028", [1.0, 0.25, 0.2]),
                                ("ivory", "Fildişi", "ivory", "#EADFC6", [1.0, 0.8, 0.55]),
                                ("blue", "Mavi", "blue", "#3D6FB8", [0.4, 0.6, 1.0])]:
    add("6h", f"{cid}_wax", f"{tr} Mum", "Yarı Saydam", f"{en} wax candle",
        baseColor=lin(hx), roughness=0.38, subsurface={"weight": 1.0, "radius": radius, "scale": 0.03, "anisotropy": 0})
for cid, tr, en, hx in [("light", "Açık Ten", "light fair skin", "#E8BFA8"), ("medium", "Buğday Ten", "medium olive skin", "#C68E6C"),
                        ("dark", "Koyu Ten", "dark deep skin", "#7A4A32")]:
    add("6h", f"skin_{cid}", tr, "Yarı Saydam", f"{en} human",
        baseColor=lin(hx), roughness=0.42, subsurface={"weight": 1.0, "radius": [1.0, 0.2, 0.1], "scale": 0.012, "anisotropy": 0})
add("6h", "cream", "Krema", "Yarı Saydam", "cream cosmetic lotion",
    baseColor=lin("#F3EEE3"), roughness=0.25, subsurface={"weight": 1.0, "radius": [1.0, 0.85, 0.7], "scale": 0.015, "anisotropy": 0})
add("6h", "chocolate", "Çikolata", "Yarı Saydam", "chocolate food",
    baseColor=lin("#4A2A18"), roughness=0.3, subsurface={"weight": 0.6, "radius": [1.0, 0.5, 0.3], "scale": 0.005, "anisotropy": 0})
add("6h", "white_jade", "Beyaz Yeşim", "Yarı Saydam", "white jade nephrite stone",
    baseColor=lin("#E4E6D6"), roughness=0.12, clearCoat=0.4, clearCoatRoughness=0.05,
    subsurface={"weight": 1.0, "radius": [0.9, 1.0, 0.85], "scale": 0.05, "anisotropy": 0.2})
add("6h", "translucent_leaf", "Yaprak", "Yarı Saydam", "leaf foliage plant",
    baseColor=lin("#3E7A2A"), roughness=0.45, specular=0.4, diffuseTransmission=0.4)

# ── Seramik ve taş ───────────────────────────────────────────────────────────
for cid, tr, en, hx in [("black", "Siyah", "black", "#141416"), ("blue", "Mavi", "blue cobalt", "#1F4C8F"),
                        ("green", "Yeşil", "green celadon", "#6F9C7E"), ("red", "Kırmızı", "red", "#9C2A22"),
                        ("cream", "Krem", "cream ivory", "#EAE0C8"), ("grey", "Gri", "grey gray", "#8C8F92")]:
    add("7g", f"glazed_{cid}_ceramic", f"Sırlı {tr} Seramik", "Seramik", f"{en} glazed ceramic tile mug",
        baseColor=lin(hx), roughness=0.4, clearCoat=0.9, clearCoatRoughness=0.03)
add("7g", "terracotta", "Terakota", "Seramik", "terracotta clay pot unglazed",
    baseColor=lin("#B4623F"), roughness=0.85, specular=0.3, diffuseRoughness=0.8)
add("7g", "matte_black_ceramic", "Mat Siyah Seramik", "Seramik", "matte black ceramic stoneware",
    baseColor=lin("#1E1E20"), roughness=0.7, specular=0.4)
add("7g", "bone_china", "Kemik Porselen", "Seramik", "bone china porcelain fine translucent",
    baseColor=lin("#F2F0EA"), roughness=0.35, clearCoat=0.9, clearCoatRoughness=0.02,
    subsurface={"weight": 0.5, "radius": [1.0, 0.9, 0.8], "scale": 0.01, "anisotropy": 0})
add("7g", "concrete_smooth", "Brüt Beton", "Seramik", "concrete cement smooth architectural",
    baseColor=lin("#9A9893"), roughness=0.82, specular=0.35, diffuseRoughness=0.7)
add("7g", "plaster_white", "Beyaz Alçı", "Seramik", "plaster white wall gypsum",
    baseColor=lin("#E8E6E0"), roughness=0.9, specular=0.3, diffuseRoughness=1.0)

# ── Işık ─────────────────────────────────────────────────────────────────────
for cid, tr, en, col, power in [("white_led", "Beyaz LED (6500 K)", "white led daylight 6500k", [0.95, 0.97, 1.0], 8.0),
                                ("warm_led", "Sıcak LED (2700 K)", "warm white led 2700k", [1.0, 0.71, 0.42], 8.0),
                                ("blue_led", "Mavi LED", "blue led indicator", [0.05, 0.25, 1.0], 10.0),
                                ("green_led", "Yeşil LED", "green led indicator", [0.1, 1.0, 0.2], 8.0),
                                ("red_led", "Kırmızı LED", "red led indicator", [1.0, 0.05, 0.03], 10.0),
                                ("amber_led", "Amber LED", "amber orange led indicator", [1.0, 0.45, 0.02], 9.0),
                                ("uv_led", "Mor (UV) LED", "uv purple violet blacklight led", [0.45, 0.08, 1.0], 10.0),
                                ("neon_blue", "Mavi Neon", "blue neon sign tube", [0.1, 0.4, 1.0], 10.0),
                                ("neon_pink", "Pembe Neon", "pink magenta neon sign tube", [1.0, 0.1, 0.55], 10.0),
                                ("neon_green", "Yeşil Neon", "green neon sign tube", [0.2, 1.0, 0.3], 10.0),
                                ("screen_glow", "Ekran (açık)", "screen display monitor on glow", [0.85, 0.9, 1.0], 2.5)]:
    add("8g", cid, tr, "Işık", f"{en} emissive light", baseColor=col, roughness=0.4, emissive=power)


def main():
    existing = {}
    for path in glob.glob(os.path.join(OUT, "*.json")):
        name = os.path.basename(path)
        if len(name) > 3 and name[1] in "gh" and name[2] == "_":
            os.remove(path)  # önceki üretim
            continue
        with open(path, encoding="utf-8") as f:
            existing[json.load(f)["id"]] = name
    seen = set()
    for bucket, p in PRESETS:
        if p["id"] in existing:
            raise SystemExit(f"id clashes with hand-made preset {existing[p['id']]}: {p['id']}")
        if p["id"] in seen:
            raise SystemExit(f"duplicate id: {p['id']}")
        seen.add(p["id"])
        with open(os.path.join(OUT, f"{bucket}_{p['id']}.json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump(p, f, ensure_ascii=False, indent=2)
            f.write("\n")
    print(f"{len(PRESETS)} generated presets, {len(existing)} hand-made")


if __name__ == "__main__":
    main()

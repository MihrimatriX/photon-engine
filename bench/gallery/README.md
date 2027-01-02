# Galeri sahneleri

Tanıtım sayfasındaki görüntüler bu klasördeki betiklerle, PhotonEngine'in kendisiyle üretilir. Hiçbir görüntüye render'dan sonra dokunulmaz: pozlama, ton eşleme ve parıltı motorun kamera ayarlarıdır.

## Yeniden üretmek

```bash
python bench/gallery/fetch.py varliklar                       # ~700 MB, yalnız standart kütüphane
python bench/gallery/scenes.py varliklar sahneler             # satranç, araba, lamba, mikroskop, çay, banyo…
pip install pillow                                            # yalnız sofra sahnesinin parmak izi haritası için
python bench/gallery/sofra.py varliklar sahneler              # kaustik, yüzey altı saçılma, iç içe kırılma, kir
photon_render sahneler/satranc.photon --out satranc.png --spp 512
```

Sofranın altı saniyelik filmi (başı sonuna bağlanır; kamera ve güneş kayar, alev titrer):

```bash
python bench/gallery/film.py photon_render varliklar kareler    # 144 kare, RTX 3070'te yaklaşık 40 dakika
photon_render kareler --video sofra.mp4 --fps 24
```

Tanıtım sayfasındaki döngü bu filmin ilk 64 karesidir; ileri ve geri oynar, uçlarda yavaşlar (aradaki kareler komşularının
karışımı).

Her sahne kendi çözünürlüğünü ve örnek sayısını taşır. Modeller bir klasörde, sahne dosyaları başka klasörde durabilir; başka bilgisayara taşımak için `photon_render sahne.photon --pack sahne.photonpack` her şeyi tek dosyaya toplar.

Uygulamayla gelen örnek sahneler (`assets/scenes/`) de bu sahnelerdir. Paketlenir, dokuları ve HDRI'ı küçültülür, başlangıç
ekranındaki resimleri render edilir; geometri ve malzemeler aynı kalır. Yalnız CC0 modeller konur:

```bash
pip install pillow numpy
python bench/gallery/ornekler.py photon_render varliklar        # sofra, araba, mikroskop, pasta, cay
```

## Sofra sahnesi neyi sınar

| Konu | Sahnede |
| --- | --- |
| İç içe kırılma | Kadehte şarap (1,345), bardakta su (1,333), cam 1,52. Camın sıvıya değdiği yüzey tek ve ortaktır, bağıl indisi taşır (1,345 / 1,52); arada hava boşluğu ya da iç içe geçen yüzey yoktur |
| Kaustik | 8,5 cm'lik parlak bir kaynak 2 metreden camın, suyun ve şarabın içinden masaya odaklanır. Hazır desen ya da sahte ışık yoktur |
| Yüzey altı saçılma | Yanan mum, üzüm, liçi |
| Kir maskesi | Kadehte parmak ve dudak izi (pürüzlülük haritası), üzümde buğu (doku maskeli kir), masada temas yerlerine oturan kir (komşuluk ölçen kir) |

Kadeh, sıvılar, mum, alev ve üzümler betikte gerçek ölçülerle üretilir; öteki nesneler aşağıdaki modellerdir.

## Modeller ve lisanslar

CC BY lisanslı modellerde adı anmak zorunludur; görüntüyü kullanan da bu satırları taşımalıdır. Değişiklik sütunu, modele ne yaptığımızı söyler.

| Model | Yapan | Lisans | Değişiklik |
| --- | --- | --- | --- |
| [A Beautiful Game](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ABeautifulGame) | © 2020 ASWF, MaterialX Project; Moeen Sayed ve Mujtaba Sayed (SideFX). glTF: © 2022 Ed Mackey | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Işık ve fon |
| [Anisotropy Barn Lamp](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/AnisotropyBarnLamp) | © 2023 Wayfair, LLC; Eric Chadwick | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Işık ve fon |
| [Sheen Wood Leather Sofa](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/SheenWoodLeatherSofa) | © Darmstadt Graphics Group GmbH; Eric Chadwick. Aslı Fran Calvente (CC0) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Işık ve fon |
| [Mosquito In Amber](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/MosquitoInAmber) | © 2018 Sketchfab, Loic Norgeot; © 2019 Sketchfab (gerçek zamanlı kırılma) | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Işık ve fon |
| [Commercial Refrigerator](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/CommercialRefrigerator) | © 2025 Darmstadt Graphics Group GmbH; Eric Chadwick. Aslı Sean Thomas | [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | Işık ve fon |
| [Toy Car](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ToyCar) | Guido Odendahl, Eric Chadwick | CC0 | Işık ve fon |
| [Salle de Bain](https://casual-effects.com/data/) | © Nacimus Ait Cherif; OBJ: Nicholas Hull ve Morgan McGuire, McGuire Computer Graphics Archive | [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/) | Malzemeler yeniden kuruldu, marka taşıyan şişe etiketi kullanılmadı, ışık |
| [Vintage Microscope](https://polyhaven.com/a/vintage_microscope) | Luis José Fernández Rodríguez | CC0 | Işık ve fon |
| [Tea Set 01](https://polyhaven.com/a/tea_set_01) | James Ray Cock, Rico Cilliers, Jurita Burger | CC0 | Takımın parçaları yeniden dizildi |
| [Strawberry Chocolate Cake](https://polyhaven.com/a/strawberry_chocolate_cake), [Mid Century Lounge Chair](https://polyhaven.com/a/mid_century_lounge_chair), [Lemon](https://polyhaven.com/a/lemon) | Kuutti Siitonen | CC0 | Işık ve fon |
| [Mantel Clock 01](https://polyhaven.com/a/mantel_clock_01) | Rico Cilliers, Yann Kervran | CC0 | Işık ve fon |
| [Wine Bottles 01](https://polyhaven.com/a/wine_bottles_01) | Rico Cilliers, Jurita Burger | CC0 | Işık ve fon |
| [Marble Bust 01](https://polyhaven.com/a/marble_bust_01) | Rico Cilliers | CC0 | 0,46 ölçekte |
| [Pocket Watch](https://polyhaven.com/a/pocket_watch) | PierreB3D | CC0 | – |
| [Lychee 01](https://polyhaven.com/a/food_lychee_01) | Oliver Harries | CC0 | – |

Dokular: [Wood Table Worn](https://polyhaven.com/a/wood_table_worn) (Dimitrios Savva, Rico Cilliers) ve [Plastered Wall 05](https://polyhaven.com/a/plastered_wall_05) (Charlotte Baglioni), CC0; [Fingerprints009](https://ambientcg.com/a/Fingerprints009), [Smear002](https://ambientcg.com/a/Smear002) ve [SurfaceImperfections014](https://ambientcg.com/a/SurfaceImperfections014), ambientCG, CC0.

Ortam görüntüleri (HDRI) Poly Haven'dan, CC0: Sergej Majboroda (Photo Studio Loft Hall, Studio Small 08 ve 09, Brown Photostudio 02), Grzegorz Wronkowski (Monochrome Studio 02), Oliksiy Yakovlyev (Artist Workshop), Greg Zaal (Cayley Interior, Wooden Lounge, Poly Haven Studio).

Model dosyaları depoya konmaz; `fetch.py` resmî adreslerinden indirir ve Poly Haven dosyalarının özetini doğrular.

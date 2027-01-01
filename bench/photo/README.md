# Gerçek fotoğraf ↔ PhotonEngine

Gerçek bir cismin fotoğrafı ile aynı cismin, aynı kamera konumundan ve aynı yerde ölçülmüş ışık altında alınan
PhotonEngine render'ı yan yana. Fotoğraflar, taramalar ve ışık ölçümleri
[Objects With Lighting](https://github.com/isl-org/objects-with-lighting) (3DV 2024) veri setinden gelir.

## Yöntem

1. **Malzeme yalnız girdi fotoğraflarından kestirilir.** Girdi fotoğraflarının tamamı tek bir ışıkta çekilmiştir.
   Cisim o ışığın ölçülmüş haritasında, PhotonEngine ile render edilir; her tepe noktasının rengi (albedo) ve bütün
   cisim için tek bir pürüzlülük, render girdi fotoğraflarına en yakın olacak biçimde çözülür.
   Girdi fotoğrafları elde çekilmiştir, iki etki ayıklanır: çeken kişi ışığı kapatınca cisim kararır (fotoğraf
   başına, yalnız azaltan bir çarpan), ışık kaynağı kadrajdaysa mercek parlaması eklenir (sabit bir pay). Böyle
   fotoğraflar düşük ağırlıkla, ancak başka fotoğrafın görmediği yerde belirleyici olur.
2. **Sınama fotoğrafları kestirimde kullanılmaz.** Cisim başına dokuz fotoğraf vardır: 0000–0002 girdiyle aynı
   mekânda, **0003–0008 kestirimin hiç görmediği iki başka mekânda**. Her biri için cisim, fotoğrafın kamerasından ve
   o anda ölçülmüş ışık haritasında render edilir.
3. Render, veri setinin ton eğrisiyle (`y = (x · 2^pozlama)^(1/2,2)`) 8 bite çevrilir ve fotoğrafla cismin maskesi
   içinde karşılaştırılır.

| Veri setinden gelen (ölçülmüş) | Kestirilen | Varsayılan |
| --- | --- | --- |
| tarama (mesh), kamera, pozlama, ışık haritası, maske | tepe noktası başına renk, tek pürüzlülük | kırılma indisi 1,5; yüzey saydam değil, metal değil |

## Sonuç

PSNR, desibel (yüksek olan iyi). İlk sayı render olduğu gibi, ikincisi dengeli PSNR.

| Cisim | Kestirilen pürüzlülük | Girdiyle aynı mekân (3 kare) | Görülmemiş iki mekân (6 kare) | En iyi kare | En kötü kare |
| --- | --- | --- | --- | --- | --- |
| Porselen kupa | 0,05 | 29,2 / 29,2 | **22,9** / 23,6 | 28,46 (0008) | 20,91 (0004) |
| Elma | 0,2 | 25,9 / 27,9 | **24,4** / 25,0 | 26,24 (0004) | 21,7 (0008) |
| Oyun kolu | 0,2 | 24,9 / 25,3 | **20,9** / 22,1 | 22,53 (0003) | 16,59 (0005) |

Fotoğraf solda, render sağda; üst sıra kupa (0008), alt sıra elma (0003), ikisi de kestirimin görmediği mekânda:

![Kupa ve elma: solda fotoğraf, sağda PhotonEngine](../../docs/img/foto/kupa-elma.jpg)

Kupada fark gözle zor seçilir. Elma ve oyun kolunda render fotoğraftan parlaktır: gerçek yüzeyin mumsu ya da dokulu kaplaması
tek bir pürüzlülük sayısıyla anlatılamaz; oyun kolunun tutamağındaki kabartma da taramada yoktur.

- **PSNR**: render olduğu gibi; ne parlaklığı ne rengi fotoğrafa uyduruldu.
- **Dengeli PSNR**: veri setinin değerlendirme kuralına göre (`scripts/evaluate.py`) her renk kanalı tek bir sayıyla
  ölçeklendikten sonra. İki sayı arasındaki fark, ışık haritası ile fotoğraf arasındaki pozlama ve renk kaymasını gösterir.
- PSNR maskenin tamamında ölçülür; taramada bulunmayan parçalar da hataya dahildir.

## Sınırlar

- Cisim yalnız ışık haritasıyla (sonsuz uzaktaki ışık) aydınlanır. Masanın cisme çok yakın olması, temas gölgesi ve
  cisimden masaya yansıyan ışık modelde yoktur.
- Görsellerde **yalnız cisim render'dır**; masa, masadaki gölge ve arka plan fotoğrafın kendisidir.
- Mesh veri setinin kendi yeniden yapılandırmasıdır; kenarlarda birkaç piksel kayma ve yüzeyde hafif dalga vardır.
  Ölçülen fark motorun değil, tarama + malzeme + ışık ölçümü + motor zincirinin toplam farkıdır. Motorun kendi
  doğruluğu [bench/reference/REPORT.md](../reference/REPORT.md)'de ölçülür.
- Sayılar veri setinin yayımlanmış sıralamasıyla **karşılaştırılamaz**: orada ışık bilinmeden çözülür, burada girdi
  ışığının ölçümü (`env_512_rotated.hdr`) kullanıldı.

## Yeniden üretmek

Veri seti depoda yoktur (iki arşiv, 2,3 GB):
`objects-with-lighting-dataset-v1_1.tgz` ve `…-v1_2.tgz`,
[v1 sürümü](https://github.com/isl-org/objects-with-lighting/releases/tag/v1).

```
pip install numpy pillow OpenEXR
python bench/photo/owl.py fit  <photon_c.dll> dataset/apple/test is/apple
python bench/photo/owl.py test <photon_c.dll> dataset/apple/test is/apple gorsel --spp 256
```

`fit` bir cisim için 10–20 dakika, `test` yaklaşık 10 dakika sürer (Ryzen 9 5900X; render CPU'da yapılır).

## Lisans ve kaynak

Veri seti [CDLA-Permissive-2.0](https://cdla.dev/permissive-2-0/) ile lisanslıdır; lisans, veriden üretilen sonuçlara
kısıt koymaz. Fotoğraflar veri setinden değiştirilmeden alınmış, yalnız kırpılmıştır.

> B. Ummenhofer, S. Agrawal, R. Sepúlveda, Y. Lao, K. Zhang, T. Cheng, S. R. Richter, S. Wang, G. Ros.
> *Objects With Lighting: A Real-World Dataset for Evaluating Reconstruction and Rendering for Object Relighting.* 3DV 2024.
> [arXiv:2401.09126](https://arxiv.org/abs/2401.09126)

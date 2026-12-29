# PhotonEngine yol haritası

Tarih: 2026-12-28.

Rakiplerle (V-Ray, Octane, Corona, Arnold, RenderMan) aradaki en büyük fark özellik sayısı değil, hız ve kanıttır: bu yüzden sıra 1 → 2 → 3, diğer aşamalar araya serpiştirilir.

Görev listesindeki açık maddeler hedefe göre yedi aşamaya dizilir. Madde kimlikleri (F9.11 gibi) [`memory-bank/01-gorevler.md`](../memory-bank/01-gorevler.md) dosyasına gider; her maddenin ayrıntısı ve kanıtı oradadır. Efor sütunu tahmindir, ölçülmedi: K birkaç gün, O 1–2 hafta, B 3 hafta ve üstü.

```mermaid
flowchart TB
    subgraph ANA["Ana sıra: her aşama kendi bitiş ölçütüyle kapanır"]
        direction LR
        H["<b>1. Hız</b><br/>GPU'da tüm malzemeler,<br/>CPU'nun vektörleştirilmesi<br/><i>Tamamlandı (OptiX isteğe bağlı)</i>"]
        G["<b>2. Gerçekçilik</b><br/>Kostikler, normal haritası,<br/>yer değiştirme, saç, spektral<br/><i>Tamamlandı</i>"]
        K["<b>3. Kanıt</b><br/>Testler, profil, baseline<br/><i>Tamamlandı (ticari hariç)</i>"]
        H --> G --> K
    end
    subgraph ARA["Ana aşamaların arasına alınır: küçük ve birbirinden bağımsız işler"]
        direction LR
        P["<b>4. Diğer programlar</b><br/>USD/MTLX dışa aktarma, KTX2,<br/>Rhino, Python C ABI<br/><i>Tamamlandı</i>"]
        U["<b>5. Kullanım kolaylığı</b><br/>Etiket gizmo, LookMatrix,<br/>kademeli patlatma, MTL<br/><i>Tamamlandı</i>"]
        S["<b>6. Sağlamlık</b><br/>GPU ton eşleme, async doku,<br/>modül ayrımı, GL temizlik<br/><i>Tamamlandı</i>"]
        P ~~~ U ~~~ S
    end
    R["<b>7. Ürünleşme</b><br/>Kurulum paketi, lisans, Linux paketi, ağda render:<br/>ticari karar verilince"]
    ANA --- ARA
    ARA --> R
    style R stroke-dasharray: 6 4
```

1–6. aşamalardaki donanım/lisans/ağ bağımlı olmayan tüm maddeler `feat/roadmap-complete` dalında tamamlandı ve test edildi; 7. aşama ticari kararı bekler.

## Bugünkü durum

| Alan | Durum |
| --- | --- |
| Doğruluk | Mitsuba 3 ile görüntü ortalaması %0.01 içinde; pürüzlü cam çoklu saçılma, MikkTSpace, su geçirmez üçgen, MNEE kostik, dokulu emisyon, bulanık ortam NEE, yer değiştirme, saç/kürk ve 4 kanallı hero spektral taşıma doğrulandı |
| Hız (CPU) | Blender Cycles'a göre eşit sürede 1.2–2.2 kat temiz; Embree 8 ışınlı paket (SIMD) kesişimi, kalıcı iş parçacığı havuzu, kilit-dışı karo-yerel uyarlamalı örnekleme ve artımlı ortam güncellemesi eklendi |
| Hız (GPU) | Vulkan 1.1 yolunda tüm malzeme lobları (anizotropi, normal haritası, ince film, pullar, SSS), hacimler, etiketler ve mavi gürültü; RTX 3070'te ölçüldü: 140 M örnek/sn (CPU 6.3), CPU ile aynı gürültü, 4K 64 spp + OIDN 4.6 sn (CPU 90 sn). IES, gölge yakalayıcı, cam içi ortam ve dispersiyon da GPU'da, 13–22 kat hızlı (`F9.12`–`F9.14`). Yalnız CPU'da: saç |
| Ticari rakipler | V-Ray, Octane, Corona, Arnold, RenderMan ile yan yana ölçüm deneme lisansı bekler |
| Testler | 555 C++ birim testi (547 geçti, 0 hata, 8 isteğe bağlı kitaplık testi atlandı; Windows, RTX 3070), 30 arayüz duman testi (135 denetim) yeşil |
| Arayüz | Yeni pencere, başlangıç ekranı, malzeme atölyesi, UV penceresi, LightMix, çekimler ve stiller; rakiplerle madde madde durum [`RAKIP_ARAYUZ_ARASTIRMASI.md`](RAKIP_ARAYUZ_ARASTIRMASI.md) |

## 1. Hız

1. aşama maddeleri tamamlandı; RTX 3070 ölçümleri [`bench/BASELINE.md`](../bench/BASELINE.md) dosyasında. İlk fiziksel GPU ölçümünde bulunan eksikler aşağıda `F9.12`–`F9.15` olarak açıldı.

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| F9.8 | Gerçek ekran kartında ölçüm ve CPU–GPU karşılaştırma tablosu | Tamamlandı (RTX 3070) |
| F9.11 | GPU'da eksik malzeme özellikleri: anizotropi, normal haritası, ince film, metalik pullar, yüzey altı saçılma | Tamamlandı |
| F7.22 | Hacimler (duman, bulut, ateş) GPU'da | Tamamlandı (GPU çekirdeği) |
| F4.25 | Etiketler GPU'da ve gerçek zamanlı modda | Tamamlandı |
| F5.16 | Mavi gürültülü örnekleme GPU'da; animasyonda kare başına tohum | Tamamlandı |
| F9.9 | GPU'da gürültü giderme (OIDN GPU cihazı), isteğe bağlı OptiX arka ucu | OIDN CUDA tamamlandı; OptiX isteğe bağlı, açık |
| F9.12 | GPU'da cam içi ortam (soğurma, saçılma) ve dispersiyon | Tamamlandı |
| F9.13 | GPU'da gölge yakalayıcı | Tamamlandı |
| F9.14 | GPU'da IES ışık profili | Tamamlandı |
| F9.15 | GPU'da uyarlamalı örnekleme (`--noise`) | Açık |
| F2.18 | CPU yolunun vektörleştirilmesi (Embree 8-ışın paket / SIMD) | Tamamlandı |
| F3.8 | Malzeme, ortam ya da ışık değişince sahnenin baştan kurulmaması | Tamamlandı |
| F3.12, F3.3 | Uyarlamalı örnekleme maskesi ve iş parçacığı havuzu iyileştirmeleri | Tamamlandı |

## 2. Gerçekçilik

2. aşamadaki tüm temel düzeltmeler ve onaylanan üç büyük özellik tamamlandı (`432832d`, `a32d166`, `84ec0b4`).

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| Faz 10 | Kostikler: cam arkası için MNEE + SD-Tree yol kılavuzluğu | Tamamlandı |
| Yeni bulgu | Pürüzlü camda sıyırma açısında çoklu saçılma telafisi (CPU + GPU) | Tamamlandı |
| F5.3 | Normal haritasında siyah lekeler (gölgelendirme normali tutarlılığı) | Tamamlandı |
| F7.7 | Normal haritası dikişleri (MikkTSpace teğetleri) | Tamamlandı |
| F7.20 | Dokulu emisyon (ekran, LED panel, piksel ağırlıklı örnekleme) | Tamamlandı |
| Faz 10 | Cam içindeki bulanık sıvıda doğrudan ışık örneklemesi (NEE) | Tamamlandı |
| Faz 10 | Deformasyon hareket bulanıklığı (anahtar kareli köşe interpolasyonu) | Tamamlandı |
| F5.2, F5.12 | BSDF arayüzünün sadeleşmesi, albedoya göre lob seçimi | Tamamlandı |
| F6.3 | Su geçirmez üçgen kesişimi (Woop 2013) | Tamamlandı |
| Büyük özellik 1 | Yer değiştirme haritası (displacement: alt-bölüm, skaler/vektör harita) | Tamamlandı |
| Büyük özellik 2 | Saç ve kürk (`HairCurves` + Chiang 2016 saç BSDF) | Tamamlandı |
| Büyük özellik 3 | Tam spektral render (4 kanallı hero wavelength taşıma) | Tamamlandı |

## 3. Kanıt

Doğrulama testleri, profil altyapısı ve güncellenmiş taban ölçümleri tamamlandı (`8370b3d`); ticari rakip sütunları lisans bekler.

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| F2.16 | Kostikli sahne Rus ruleti η² + MNEE doğrulaması (Cycles yeniden ölçümü ortamda Cycles yok) | Kısmen tamamlandı |
| F5.16 | Mavi gürültü ölçümünü çok sahne ve tohumla tekrarlama testi | Tamamlandı |
| F2.13 | Ölçüm tablosunu (`bench/BASELINE.md`) yenileme | Tamamlandı (CPU + RTX 3070) |
| Ek | V-Ray, Arnold, Octane ile yan yana ölçüm; deneme lisansı gerekir | Bekliyor (lisans) |
| F2.10–F2.12 | Kesişim (BVH diferansiyel) ve renk testleri, yerleşik profil bölgeleri (`--profile`) | Tamamlandı |

## 4. Diğer programlarla çalışma

4. aşamadaki tüm dışa aktarıcılar, geniş gamut renk yönetimi, KTX2/glTF, Rhino ve Python C ABI eklendi (`8370b3d`).

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| F7.15 | USDA sahne dışa aktarma (`usd_exporter.{h,cpp}`) | Tamamlandı (iskelet animasyonu hariç) |
| F7.24 | Hydra 2.0, Houdini ve Maya'nın kendi USD'sine karşı derleme | Bekliyor (OpenUSD/DCC ortamı) |
| F7.17 | MaterialX 3B prosedürel düğümler, Porter-Duff, UDIM, `.mtlx` dışa aktarma | Tamamlandı |
| F7.20 | glTF: yerel KTX2 çözücü, animasyon (TRS), malzeme varyantları, aynalı sarma | Tamamlandı |
| F7.19 | HDR çıktı (PQ), PNG cICP, geniş gamut (ACEScg EXR/Bradford), OCIO `.photonpack` paketleme | Tamamlandı |
| F4.20 | CAD: Rhino ışıkları, gömülü dokular, kesit düzlemleri, ek PBR haritaları | Tamamlandı |
| Ek | Python C ABI (`libphoton_c.so`, `python/photon_engine.py`, `tests/test_python_api.py`) | Tamamlandı |

## 5. Kullanım kolaylığı

5. aşamadaki ağ gerektirmeyen tüm kullanıcı iş akışı geliştirmeleri tamamlandı (`06c4d43`).

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| F4.34 | Yüzeye otururken nesnenin eğime göre dönmesi; dosya değişince otomatik yenileme | Tamamlandı |
| F4.25 | Etiketi şişeye saran izdüşüm (silindirik, küresel); viewport'ta etkileşimli gizmo | Tamamlandı |
| F4.23 | Varyasyon tablosu (`LookMatrix`), küçük resim anahtarı, varyasyon başına render ayarı | Tamamlandı |
| F4.29 | Patlatılmış görünümde açılım çizgileri, adım sırası, güvenli `ffmpeg` MP4 çıktısı | Tamamlandı |
| F4.31 | Dokulu hazır malzemeler ve daha çok HDRI; indirme için ağ izni gerekiyor | Bekliyor (ağ izni) |
| F4.27 | Malzeme şablonlarında regex + renk toleransı; sahnedeki atamalardan şablon üretme | Tamamlandı |
| F4.17 | OBJ malzemelerinin (MTL) tam `DisneyMaterial`/`Dielectric` + doku eşlemesi | Tamamlandı |
| F4.35 | Arayüzün baştan ele alınması: kendi penceresi ve logosu, açılış ve başlangıç ekranı, yan şeritler, yön küpü | Tamamlandı |
| F4.36 | Yerleştirme (hızlı çubuk, dizi, hizalama, akıllı kılavuz, ölçü) ve UV penceresi, modelde doku sürükleme | Tamamlandı |
| F4.37 | LightMix, çekim şeridi, görüntü geçmişi ve A/B karşılaştırma, görüntü stilleri, kalite basamakları | Tamamlandı |
| F4.38 | Kendi malzemeleri: atölye, iki PBR iş akışı, doku setinden malzeme, `.photonmat`, MaterialX dışa aktarma | Tamamlandı |
| F4.39 | Bölge render, histogram, geçmişi diske yazma, dörtlü karşılaştırma | Tamamlandı |
| F4.40 | Kullanıcı malzemelerinde UDIM | Tamamlandı |
| F4.41 | MaterialX içe aktarma, OpenUSD gerekmeden | Tamamlandı |
| F4.42 | Malzeme düğüm grafiği: 23 düğüm, 11 hazır grafik, canlı önizleme; sonuç dokuya pişer | Tamamlandı |
| F4.43 | Kendi haritalarını bırakıp malzeme yapma, yuvaya bırakma, TIFF/PSD; test objesi ve kendi modeliyle önizleme | Tamamlandı |

## 6. Sağlamlık ve teknik borç

6. aşamadaki tüm maddeler tamamlandı ve birim/GUI testleriyle doğrulandı (`06c4d43`).

| Madde | Yapılacak | Durum |
| --- | --- | --- |
| F1.40 | Sahte başarı mesajları ve sessiz hataların kapatılması | Tamamlandı |
| F1.3 | Kopyala-yaz eşzamansız doku yükleme; bırakma anı UID bağlaması | Tamamlandı |
| F1.41 | Sıfır ölçekli nesnelerde `Mat4f::inverse(ok)` ve proje/denetçi kelepçelemesi | Tamamlandı |
| F1.42 | Ton eşleme EV varsayılanları ve sıkıştırmalı EXR yazımı doğrulaması | Tamamlandı |
| F8.5, F8.6 | Küçük resim/logo GL kaynak temizliği; raster → path-trace yumuşak geçişi | Tamamlandı |
| F3.5 | Ton eşlemenin OpenGL 3.3 GPU gölgelendiricisine alınması | Tamamlandı |
| F2.3 | `photon_render_scene` ayrımı ile `integrators ↔ engine` döngüsünün kırılması | Tamamlandı |
| Yeni bulgu | Aynı düzlemde üst üste binen alan/disk ışıkları için sahne uyarısı | Tamamlandı |

Kendi yazılan BVH'ye ait maddeler (F6.1–F6.5) öğrenme amaçlıdır: üretimde Embree kullanıldığı için ürünü etkilemez (su geçirmez üçgen kesişimi `F6.3` tamamlandı).

## 7. Ürünleşme

Bu aşamadaki işlerin hangisinin gerektiği ticari modele bağlıdır; karar verilmeden başlanmaz.

- Kurulum paketi ve kod imzalama
- Lisans anahtarı, sözleşme ve gizlilik metni
- Linux paketi ve Linux CI
- Ağ üzerinde render (birden çok makine)
- Çökme raporu ve telemetri
- Patent incelemesi

Bugün geçerli tek kural: GPL bağımlılık yok, LGPL yalnız dinamik bağlanır; her bağımlılık [`THIRD_PARTY.md`](THIRD_PARTY.md)'ye yazılır.

## Alınan kararlar (2026-12-14)

| Karar | Seçim | Etki |
| --- | --- | --- |
| GPU donanımı | Fiziksel ekran kartı isteyen ölçümler/OptiX hariç 1–6. aşamaların tamamı | 1–6. aşamaların fiziksel GPU gerektirmeyen tüm maddeleri tamamlandı; Vulkan shader'ları Mesa `llvmpipe` ile doğrulandı |
| Üç büyük özellik | Üçü de alındı (displacement, saç/kürk, tam spektral) | 2. aşamada tamamlandı ve test edildi |
| Ticari hedef | Şimdilik kararsız | 7. aşama bekletilir; GPL yok / LGPL dinamik kuralı sürer |

## Kaynaklar

- Görev listesi (kutucuklar, her maddenin kanıtı): [`memory-bank/01-gorevler.md`](../memory-bank/01-gorevler.md)
- Bulgular: [`memory-bank/02-bulgular.md`](../memory-bank/02-bulgular.md)
- Bağlam ve kaldığımız yer: [`memory-bank/00-baglam.md`](../memory-bank/00-baglam.md)
- Plan ve gerekçeler: [`plan.md`](../plan.md)
- Referans karşılaştırması (Mitsuba 3, Cycles): [`bench/reference/REPORT.md`](../bench/reference/REPORT.md)
- Rakiplere göre eksik analizi (2026-10-29): [`EKSIK_ANALIZI.md`](EKSIK_ANALIZI.md)
- Mimari: [`architecture.md`](architecture.md)

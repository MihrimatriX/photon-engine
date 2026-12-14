# PhotonEngine yol haritası

Tarih: 2026-12-13.

Rakiplerle (V-Ray, Octane, Corona, Arnold, RenderMan) aradaki en büyük fark özellik sayısı değil, hız ve kanıttır: bu yüzden sıra 1 → 2 → 3, diğer aşamalar araya serpiştirilir.

Görev listesinde 57 açık ve 7 yarım madde var; bu belge onları hedefe göre yedi aşamaya dizer. Madde kimlikleri (F9.11 gibi) [`memory-bank/01-gorevler.md`](../memory-bank/01-gorevler.md) dosyasına gider; her maddenin ayrıntısı ve kanıtı oradadır. Efor sütunu tahmindir, ölçülmedi: K birkaç gün, O 1–2 hafta, B 3 hafta ve üstü.

```mermaid
flowchart TB
    subgraph ANA["Ana sıra: her aşama kendi bitiş ölçütüyle kapanır"]
        direction LR
        H["<b>1. Hız</b><br/>GPU'da tüm malzemeler,<br/>CPU'nun vektörleştirilmesi<br/><i>Bitiş: GPU, CPU'nun 10 katı</i>"]
        G["<b>2. Gerçekçilik</b><br/>Kostikler, normal haritası,<br/>dokulu emisyon<br/><i>Bitiş: her maddeye referans</i>"]
        K["<b>3. Kanıt</b><br/>Cycles ve ticari rakiplerle<br/>yan yana ölçüm<br/><i>Bitiş: her iddianın bir sayısı</i>"]
        H --> G --> K
    end
    subgraph ARA["Ana aşamaların arasına alınır: küçük ve birbirinden bağımsız işler"]
        direction LR
        P["<b>4. Diğer programlar</b><br/>USD dışa aktarma, Hydra 2.0"]
        U["<b>5. Kullanım kolaylığı</b><br/>Etiketler, varyasyon tablosu"]
        S["<b>6. Sağlamlık</b><br/>Sessiz hatalar, teknik borç"]
        P ~~~ U ~~~ S
    end
    R["<b>7. Ürünleşme</b><br/>Kurulum paketi, lisans, Linux paketi, ağda render:<br/>ticari karar verilince"]
    ANA --- ARA
    ARA --> R
    style R stroke-dasharray: 6 4
```

Üç ana aşama sırayla yürür ve her biri kendi bitiş ölçütüyle kapanır; 4–6. aşamaların maddeleri aralara alınır, 7. aşama ticari kararı bekler.

## Bugünkü durum

| Alan | Durum |
| --- | --- |
| Doğruluk | Mitsuba 3 ile görüntü ortalaması %0.01 içinde; USD sahnelerinde beklenen 1.0112'ye karşı 1.0105 |
| Hız (CPU) | Blender Cycles'a göre eşit sürede 1.2–2.2 kat temiz; Mitsuba örnek başına ~2.5 kat hızlı |
| Hız (GPU) | Vulkan yolu çalışıyor, CPU ile eşleşiyor; gerçek ekran kartında hiç ölçülmedi |
| Ticari rakipler | V-Ray, Octane, Corona, Arnold, RenderMan ile yan yana ölçüm yok |
| Testler | 401 test (USD ve GPU dahil); Windows CI yeşil |

## 1. Hız

En büyük açık buradadır: bitiş ölçütü, aynı sahnede GPU'nun CPU'dan en az 10 kat hızlı olması ve her malzemenin GPU'da CPU ile %1 içinde eşleşmesidir.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| F9.8 | Gerçek ekran kartında ölçüm ve CPU–GPU karşılaştırma tablosu | K |
| F9.11 | GPU'da eksik malzeme özellikleri: anizotropi, normal haritası, ince film, metalik pullar, yüzey altı saçılma | B |
| F7.22 | Hacimler (duman, bulut, ateş) GPU'da | O |
| F4.25 | Etiketler GPU'da ve gerçek zamanlı modda | O |
| F5.16 | Mavi gürültülü örnekleme GPU'da; animasyonda kare başına tohum | K |
| F9.9 | GPU'da gürültü giderme (OIDN GPU cihazı), isteğe bağlı OptiX arka ucu | O |
| F2.18 | CPU yolunun vektörleştirilmesi (SIMD wavefront) | B |
| F3.8 | Malzeme, ortam ya da ışık değişince sahnenin baştan kurulmaması | O |
| F3.12, F3.3 | Uyarlamalı örnekleme maskesi ve iş parçacığı havuzu iyileştirmeleri | K |

F9.8, F9.11'in bir kısmı ve F9.9 gerçek bir ekran kartı ister; bulut geliştirme ortamında GPU testleri yalnız yazılım Vulkan sürücüsünde (SwiftShader) koşuyor.

## 2. Gerçekçilik

Bitiş ölçütü, her madde için bir referans karşılaştırması ya da fırın testidir.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| Faz 10 | Kostikler: yol kılavuzluğunu varsayılan yapmak ya da cam arkası için MNEE | O |
| Yeni bulgu | Pürüzlü camda sıyırma açısında %12 enerji kaybı (çoklu saçılma telafisi yok) | O |
| F5.3 | Normal haritasında siyah lekeler (gölgelendirme normali tutarlılığı) | K |
| F7.7 | Normal haritası dikişleri (MikkTSpace teğetleri) | K |
| F7.20 | Dokulu emisyon (ekran, LED panel); şimdi dokunun ortalaması alınıyor | O |
| Faz 10 | Cam içindeki bulanık sıvıda doğrudan ışık örneklemesi | O |
| Faz 10 | Deformasyon hareket bulanıklığı | O |
| F5.2, F5.12 | BSDF arayüzünün sadeleşmesi, albedoya göre lob seçimi | O |
| F6.3 | Su geçirmez üçgen kesişimi (ince kenarlarda ışık sızıntısı) | K |

### 2. Aşamaya eklenen üç büyük özellik (onaylandı)

V-Ray, Arnold ve RenderMan'de standart olan üç büyük özellik de 2. aşamaya dahil edilmiştir:

- Yer değiştirme haritası (displacement): ürün görselleştirmede kumaş, deri ve döküm yüzeyler için.
- Saç ve kürk (eğri geometrisi ve saç BSDF'i).
- Tam spektral render (hero wavelength örneklemesi ile 4 kanallı tam spektral taşıma).

## 3. Kanıt

Bitiş ölçütü, "hızlı" ve "gerçekçi" iddialarının her birinin README'de bir ölçümle durmasıdır.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| F2.16 | Kostikli sahneyi Cycles ile yeniden ölçmek (Rus ruleti düzeltmesinden sonra) | K |
| F5.16 | Mavi gürültü ölçümünü birkaç sahne ve tohumla tekrarlamak; şimdi tek sahne, tek tohum | K |
| F2.13 | Ölçüm tablosunu (`bench/BASELINE.md`) yeni donanım ve GPU ile yenilemek | K |
| Ek | V-Ray, Arnold, Octane ile yan yana ölçüm; deneme lisansı gerekir | O |
| F2.10–F2.12 | Kesişim ve renk testleri, profil bölgeleri | K |

## 4. Diğer programlarla çalışma

İçe aktarma geniş, dışa aktarma ve animasyon eksik: bu aşama motoru Houdini, Maya ve Blender iş akışlarına iki yönlü bağlar.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| F7.15 | USD dışa aktarma; iskelet animasyonu ve zaman örnekli geometri | B |
| F7.24 | Hydra 2.0, ek geçişler (derinlik, normal, Cryptomatte), Houdini ve Maya'nın kendi USD'sine karşı derleme | B |
| F7.17 | MaterialX'te konuma bağlı düğümler (CAD modellerinde UV yok), UDIM, `.mtlx` dışa aktarma | B |
| F7.20 | glTF: KTX2 dokular, animasyon, ikinci UV kümesi, malzeme varyantları | O |
| F7.19 | HDR çıktı (PQ), geniş gamut render uzayı (ACEScg), OCIO yapılandırmasının projeye paketlenmesi | O |
| F4.20 | CAD: Rhino ışıkları, gömülü dokular, kesit düzlemleri, parçayı başka kalitede yeniden üçgenleme | O |
| Ek | Python API: sahne yükle, malzeme ata, render al | O |

## 5. Kullanım kolaylığı

Maddeler küçük ve birbirinden bağımsızdır; büyük aşamaların arasına tek tek alınabilir.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| F4.34 | Yüzeye otururken nesnenin eğime göre dönmesi; dosya değişince otomatik yenileme | K |
| F4.25 | Etiketi şişeye saran izdüşüm (silindirik, küresel); viewport'ta sürükleyerek yerleştirme | O |
| F4.23 | Varyasyon tablosu (renk × model seti), küçük resimler, varyasyon başına render ayarı | O |
| F4.29 | Patlatılmış görünümde açılım çizgileri, adım sırası, video (MP4) çıktısı | O |
| F4.31 | Dokulu hazır malzemeler ve daha çok HDRI; indirme için ağ izni gerekiyor | K |
| F4.27 | Malzeme şablonlarında renk toleransı; sahnedeki atamalardan şablon üretme | K |
| F4.17 | OBJ malzemelerinin (MTL) eşlenmesi | K |

## 6. Sağlamlık ve teknik borç

Kullanıcının güvenini doğrudan etkileyen küçük hatalar buradadır; çoğu K eforundadır.

| Madde | Yapılacak | Efor |
| --- | --- | --- |
| F1.40 | Sahte başarı mesajları ve sessiz hatalar | K |
| F1.3 | Doku değiştirirken arayüzün donması; dokunun yanlış parçaya uygulanması | K |
| F1.41 | Sıfır ölçekli nesnelerde sessiz bozulma | K |
| F8.5, F8.6 | Küçük resimlerde GPU bellek sızıntısı; görünüm modu geçişindeki sıçrama | K |
| F3.5 | Ton eşlemenin GPU'ya alınması (pozlama kaydırıcısı anında tepki verir) | K |
| F2.3 | Modüller arası bağımlılıkların temizlenmesi | O |
| Yeni bulgu | Aynı düzlemde üst üste binen ışıklar enerji kaybettirir; içe aktarmada uyarı | K |

Kendi yazılan BVH'ye ait maddeler (F6.1–F6.5) öğrenme amaçlıdır: üretimde Embree kullanıldığı için ürünü etkilemez.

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
| GPU donanımı | Fiziksel ekran kartı isteyen ölçümler/OptiX hariç 1–6. aşamaların tamamı | 2. aşamadan başlayıp fiziksel GPU gerektirmeyen tüm 1–6. aşama işleri tamamlanır (Vulkan shader'ları yazılım Vulkan ile doğrulanır) |
| Üç büyük özellik | Üçü de alındı (displacement, saç/kürk, tam spektral) | 2. aşamaya eklendi |
| Ticari hedef | Şimdilik kararsız | 7. aşama bekletilir; GPL yok / LGPL dinamik kuralı sürer |

## Kaynaklar

- Görev listesi (kutucuklar, her maddenin kanıtı): [`memory-bank/01-gorevler.md`](../memory-bank/01-gorevler.md)
- Bulgular: [`memory-bank/02-bulgular.md`](../memory-bank/02-bulgular.md)
- Bağlam ve kaldığımız yer: [`memory-bank/00-baglam.md`](../memory-bank/00-baglam.md)
- Plan ve gerekçeler: [`plan.md`](../plan.md)
- Referans karşılaştırması (Mitsuba 3, Cycles): [`bench/reference/REPORT.md`](../bench/reference/REPORT.md)
- Rakiplere göre eksik analizi (2026-10-29): [`EKSIK_ANALIZI.md`](EKSIK_ANALIZI.md)
- Mimari: [`architecture.md`](architecture.md)

# PhotonEngine

[![Windows](https://github.com/MihrimatriX/photon-engine/actions/workflows/windows.yml/badge.svg)](https://github.com/MihrimatriX/photon-engine/actions/workflows/windows.yml)
[![Son sürüm](https://img.shields.io/github/v/release/MihrimatriX/photon-engine?label=s%C3%BCr%C3%BCm)](https://github.com/MihrimatriX/photon-engine/releases/latest)

**Ultra gerçekçi ve hızlı: ürün görselleştirme için fiziksel tabanlı, yansız render motoru ve masaüstü stüdyo.**

![Mum, şarap kadehi, su bardağı, üzüm, limon, cep saati ve büst; tamamı render](docs/img/sofra/paylasim.jpg)

Kadehin altındaki kızıl ışık, camdaki parmak izi, mumun içten aydınlanması hesapla çıkar. Aynı masanın filmi, gerçek
bir fotoğrafla yan yana kare ve öteki sahneler [tanıtım sayfasında](https://mihrimatrix.github.io/photon-engine/);
sahnelerin betikleri [`bench/gallery`](bench/gallery/README.md), fotoğraf ölçümü [`bench/photo`](bench/photo/README.md) içinde.

Gerçekçilik iddiası ölçümle desteklenir: aynı sahnede araştırma dünyasının referans renderer'ı
Mitsuba 3 ile görüntü ortalaması %0.01 içinde; Blender Cycles'a (CPU) göre eşit sürede 1.2–2.2× daha
temiz görüntü ([`bench/reference/REPORT.md`](bench/reference/REPORT.md)). V-Ray, Octane, Corona, Arnold
ve RenderMan ile henüz yan yana ölçüm yok (kapalı kaynaklar, lisans gerekir); onlarla kıyas
[`docs/EKSIK_ANALIZI.md`](docs/EKSIK_ANALIZI.md)'deki özellik listesi üzerinden yürür.

**İndir (Windows 10/11 x64):** [son sürüm](https://github.com/MihrimatriX/photon-engine/releases/latest) →
`PhotonEngine-<sürüm>-win64.zip`. Bir klasöre açıp `photon_app.exe`'yi çalıştırın; kurulum gerekmez.
Her sürüm GitHub Actions'ta MSVC ile derlenir, testlerden geçer ve otomatik paketlenir
(`.github/workflows/windows.yml`). Ara derlemeler Actions sekmesinde "artifact" olarak durur.

PhotonEngine, KeyShot / Octane tarzı bir iş akışı sunan C++20 bir yol izleyicidir (path tracer):
modeli sürükle-bırak ile içe aktar, kütüphaneden malzemeleri parçaların üzerine bırak,
bir stüdyo/HDRI seç, viewport'ta birkaç saniyede gürültüsüz önizlemeyi gör ve tek tıkla
yüksek çözünürlüklü render al. Aynı zamanda bir öğrenme projesidir: kod, bilgisayar
grafiğinin tüm hattını öğretecek biçimde Türkçe açıklamalarla yazılmıştır.

![Arayüz](docs/screenshots/arayuz-v4.png)

---

## Öne çıkanlar

![Malzemeler: SSS, renkli cam, dispersiyon](docs/img/v2-volume.jpg)
![Metaller, ince film ve pullu boyalar](docs/img/v2-metal.jpg)

**Işık taşıma**
- Çok sekmeli yol izleme: ışık örneklemesi (NEE) + BSDF örneklemesi, MIS (güç sezgiseli), Rus ruleti.
- **Işık BVH'si (çok ışıklı sahneler):** her yayıcı üçgen ayrı ışıktır; güç + yön konisi sınırlarıyla
  kurulan ağaçta noktaya göre önemle inilir (PBRT-v4 / Conty–Kulla). 2000 üçgenli LED şeritte
  eşit örnekte gürültü düzgün seçime göre **2.8× düşük**. Az ışıkta (≤ 33) tam tarama.
  Softbox'lar **küresel dikdörtgen** olarak katı açıda düzgün örneklenir (Ureña 2013).
- **HDRI'da MIS telafisi** (Karlík 2019): ışık örnekleri haritanın ortalamanın üstündeki kısmına
  gider; HDRI içinde güneş olan gökte gürültü **6.8×**, stüdyo HDRI'larında %12–33 düşer.
- **Ölçekten bağımsız, kendi kendini gölgelemeyen ışın başlangıcı:** kesişim hata sınırlarıyla
  (PBRT-v4 pError) ofset, tMin = 0; düşük poligonlu yumuşak modellerde **gölge terminatörü**
  düzeltmesi (Hanika 2021). Aynı sahne 0.01× ve 10000× ölçekte aynı görüntüyü verir.
- **Katılımcı ortamlar:** renkli cam ve sıvılarda Beer–Lambert soğurması, bulanık sıvılarda saçılma
  (spektral MIS serbest uçuş, Henyey–Greenstein), iç içe hacimler için ortam yığını.
- **Heterojen hacimler (OpenVDB 14 + NanoVDB):** duman, bulut, ateş. `.vdb` dosyası sürükle-bırak ya da
  USD'den (`UsdVolVolume`); ızgaralar NanoVDB'ye çevrilip paylaşılır. Seyrek majorant ızgarasında 3B DDA ile
  boş bölgeler atlanır; çarpışma delta izlemeyle, gölge geçirgenliği oran izlemeyle (yansız) bulunur; hacim
  içinde ışık örneklemesi + Henyey–Greenstein faz MIS'i. Cycles *Principled Volume* anlamında yoğunluk,
  renkli albedo, yön (g), emisyon ve **kara cisim** ışıması (sıcaklık ızgarası, Stefan–Boltzmann şiddeti).
  Renkli dumanda Mitsuba 3 ile ortalama farkı %0.02, 8×8 blok farkı medyanı %0.15. Şimdilik yalnız CPU'da: hacimli sahne GPU
  seçiliyken de CPU ile render edilir.
- **Kostikler (foton haritası):** camın, sıvının ve aynanın düşürdüğü ışık, ışıktan atılan fotonlarla bulunur
  (Jensen 1996; yarıçapı örnekle küçülen ilerlemeli harita, Hachisuka 2008). Render ayarlarında **Kostikler** ya da
  `--caustics`; render yaklaşık %15 uzar. Cam kürede 4096 örneklik yol izlemeyle ortalama farkı %0,01 (geniş ışık) ve
  %0,08 (küçük ışık). Yalnız GPU'da: CPU kostiği yol izlemeyle bulur, doğru ama gürültülüdür.
- **İç içe sıvı ve cam:** kadehteki şarap, bardaktaki su camla ortak tek yüzeyde, doğru bağıl kırılma indisiyle.
- **Rastgele yürüyüş yüzey altı saçılımı (SSS)** (Chiang 2016 / Cycles): mum, yeşim, ten, sabun, süt, mermer.
- **Spektral dispersiyon:** Abbe sayısından Cauchy n(λ); yol ilk dispersiyonlu camda bir dalga boyu
  seçer (önem örneklemeli, beyaza normalize CIE ağırlıkları). Elmas "ateşi", prizma gökkuşağı.
- **İnce duvarlı cam:** pencere, ampul, sabun köpüğü; gölgeler renkli ve kostik gürültüsüz geçer, MIS tutarlı.
- **Uyarlamalı örnekleme** (piksel başına göreli standart hata eşiği) ve isteğe bağlı **dolaylı parlama sınırı**.
- **Mavi gürültülü örnekleme** (Ahmed & Wonka 2020; pbrt-v4 ve Cycles'taki yöntem): Owen karıştırmalı
  Sobol dizisi (Burley 2020) pikseller arasında Morton sırasıyla paylaştırılır, gürültü ince taneli
  olur. Piksel başına hata ve hız aynı kalır; düşük frekanslı hata vitrin sahnesinde 1 örnekte %17,
  16 örnekte %8 düşer, 1 örnek + gürültü giderme (viewport'ta hareket) %13 daha doğru.
- **Cam içinde Rus ruleti düzeltmesi** (PBRT-v4 / Mitsuba'daki η² ölçeği): kırılan yolun radyans
  ölçeklemesi (1/η²) rulette yok sayılır; önceden camın içindeki her yol enerjisi azalmadığı hâlde
  %56 olasılıkla öldürülüyordu. Kostikli Cornell kutusunda eşit örnekte relMSE 0.0213 → 0.0131
  (%39 az), verim 1.56×; camsız sahnede görüntü değişmez.
- **Tekrarlanabilir:** aynı sahne, iş parçacığı sayısından ve karo boyutundan bağımsız olarak bit bit
  aynı görüntüyü verir.
- Intel Embree 4, Intel Open Image Denoise 2.5.

**Malzemeler**
- Disney Principled + üretim eklemeleri: **enerji korunan katmanlama** (Kulla–Conty albedo ölçekleme:
  vernik → sheen → speküler → difüz; beyaz plastik fırın testinde her açıda ≈ 1.00, önceden 1.58),
  **EON difüz** (enerji korunan Oren–Nayar, Portsmouth 2025; "difüz pürüzlülüğü": kil, kumaş,
  beton), **Charlie sheen** (kadife, albedo tablosuyla normalize), **çoklu saçılma enerji telafisi** (Turquin 2019; beyaz pürüzlü
  metal her pürüzlülükte ≈ %100 yansıtır), **F82 kenar tonu** (ölçülmüş n, k'den metaller), **ince film
  girişimi** (Airy; ısıl renkli titanyum, sedef, yağ tabakası), **metalik boya pulları** (Voronoi),
  vernik, anizotropi, sheen, ince yüzey geçirgenliği, ışık yayma.
- **Kir ve kenar aşınması:** kir köşelerde, oluklarda ve temas yerlerinde birikir ya da toz gibi üste çöker; aşınma
  çıkıntılı kenarlarda alttaki metali açar. Komşuluk render sırasında ölçülür: UV ve pişirme gerekmez. Maske dokusuyla
  leke ve buğu. Genel yüzey malzemelerinde, CPU ve GPU'da; camdaki parmak izi pürüzlülük haritasıyla verilir.
- **Yuvarlatılmış kenarlar** (KeyShot "round edges"): keskin CAD kenarları gölgelendirmede yuvarlanır.
- Cam: kusursuz / buzlu (GGX, VNDF), hacim rengi, bulanıklık, dispersiyon, ince duvar + film.
- 60+ hazır malzeme: plastik, ölçülmüş metaller (krom, alüminyum, altın, bakır, gümüş, platin...),
  cam ve sıvılar (şarap, bal, opal, kurşun kristal, elmas, sabun köpüğü), pullu araç boyaları,
  yarı saydamlar (SSS), kumaş, kauçuk, seramik, ışık.

**Kendi malzemeleriniz ve PBR**

![Malzeme atölyesi](docs/screenshots/malzeme-atolyesi.png)
![Düğüm grafiği](docs/screenshots/malzeme-dugumleri.png)

- **Kendi haritalarınızdan:** albedo, normal, pürüzlülük, metalik, AO... dosyalarını ya da klasörünü pencereye
  bırakın (ya da **Haritaları seç…** ile hepsini birden seçin). Her harita adından tanınıp yuvasına yerleşir
  (Substance, Poly Haven, ambientCG, Megascans, Unreal, Unity; paketli **ORM / ARM / MaskMap** dahil). Bir yuvanın
  üstüne bırakılan harita o yuvaya girer; sürüklerken hedef yuva yanar. Adı bir şey söylemeyen harita sorulur.
  PNG, JPG, TGA, TIFF, PSD, BMP, WebP, EXR ve HDR okunur (TIFF yalnız Windows'ta). Birden çok malzemenin
  haritaları birlikte bırakılırsa hangilerinin kurulacağı sorulur ve ada göre eşleşen parçalara atanır.
- **Malzeme atölyesi:** haritalarınızla, 14 hazır türden biriyle (plastik, metal, araç boyası, cam, ahşap, kumaş...)
  ya da boş başlayıp kütüphaneye kaydedin. Seçili parçanın ya da hazır bir malzemenin kopyası da düzenlenebilir.
- **Önizleme nesnesi:** katlı bir test objesi, küre, küp, levha, halka, **kendi modeliniz** ya da sahnedeki seçili parça.
  Sürükleyince döner, tekerlekle yakınlaşır, sağ tuşla (ya da Shift ile) sürükleyince ışık döner.
- **İki PBR iş akışı:** Metal/Pürüzlülük ve Specular/Parlaklık. Taban rengi, metalik, pürüzlülük, yansıma,
  geçirgenlik, opaklık, normal, kabartma, AO, yer değiştirme, vernik, anizotropi, kumaş, SSS ve ışıma yuvalarına
  doku konur. Tek değerli haritalarda **kanal** (R, G, B, A), **ters** ve **aralık**; normalde şiddet ve
  **OpenGL / DirectX** yönü seçilir.
- **Düğüm grafiği:** atölyede **Düğümler**'e geçin; doku, desen (gürültü, hücre, tuğla, örgü, çizik...), renk ve
  değer düğümlerini bağlayarak malzeme kurun. Her düğümde canlı küçük resim, sağ tıkla aranabilir ekleme menüsü
  ve hazır grafikler (tuğla, parke, mermer, terrazzo, aşınmış boya, pas, karbon...) var. Dokulu bir malzeme de
  düğümlere açılır. Grafik malzemeyle birlikte saklanır; render'a dikişsiz dokular olarak girer (512–4096 piksel).
- **UDIM:** setin herhangi bir karosunu (`deri_1001.png`) seçin; öteki karolar adından bulunur, küçük resmin
  yanında "UDIM, 4 karo" yazar. Bütün yuvalarda, UV penceresinde, proje ve malzeme dosyalarında çalışır; eksik
  karo ortalama renkle dolar. Dosya adına sağ tık: tek dosya ile set arasında geçiş.
- **Paylaşım:** `.photonmat` malzemeyi dokularıyla tek dosyada taşır; **MaterialX** (`.mtlx`, OpenPBR) diğer
  programlara verir ve onlardan geri alır. Aktarılamayan ayarlar (ör. metalik pullar) durum satırında adıyla söylenir.
- CPU, Vulkan ve gerçek zamanlı görünüm aynı ayarları okur.

**Aydınlatma**
- HDRI ortamlar (Poly Haven, CC0) + prosedürel stüdyo gradyanları.
- **Fiziksel gök + güneş** (Nishita: Rayleigh, Mie, ozon): yükseklik/yön ya da **konum + tarih + saat**
  (NOAA), pus, güneş boyutu; güneş ortam ışığının içinde ayrı bir koni olarak örneklenir (keskin, temiz gölge).
- Alan ışıkları: dikdörtgen (softbox), **disk** ve **tüp** (açık silindir); **tek ya da çift yüzlü** ve
  **kameraya görünmez** seçenekleri. Güneş, nokta (**yarıçaplı küre ışığı** olarak da: yumuşak gölge) ve
  **spot ışıklar (IES profilleriyle)**.
- **Gölge yakalayıcı zemin:** ürünü beyaz fona ya da şeffaf PNG'ye yalnız gölgesiyle yerleştirir.
- Arka plan: ortam, düz renk ya da şeffaf (alfa kanallı PNG). 6 stüdyo preset'i.

![Fiziksel gök + gölge yakalayıcı](docs/img/v2-sky.jpg)

**Kamera ve görüntü**
- Fiziksel kamera: odak uzaklığı, f-durağı, alan derinliği, **çokgen diyafram (bokeh kanatları)**.
- **Piksel filtresi:** kutu, üçgen, Gauss, Blackman-Harris (filtre önem örneklemesi; ağırlık 1,
  halkalanma yok). Kenarlarda merdivenlenme ve moiré azalır.
- **Görüntüleyici (imager):** bloom, yıldız parlaması (glare), beyaz dengesi (K + ton), kontrast,
  doygunluk, vinyet, renk sapması; viewport ve son render'da (EXR ham kalır).
- **Fotoğrafik pozlama:** diyafram (f-sayısı), enstantane süresi ve ISO; her durak bir EV. f/8, 1/125 sn,
  ISO 100 görüntüyü değiştirmez (ışık birimleri göreli olduğu için referans ayar). Diyafram alan
  derinliğiyle, enstantane kamera animasyonundaki hareket bulanıklığıyla aynı sayıdır. EV telafisi üstüne eklenir.
- Ton eşleme: **Khronos PBR Nötr** (ürün renkleri için), AgX, **ACES 2.0**, ACES 1, Hable; EV pozlama; sRGB + titreşimli 8-bit.
- **Renk yönetimi (OpenColorIO 2.6):** ACES 2.0 görünüm dönüşümü OCIO'nun yerleşik ACES 2.1
  yapılandırmasıyla birebir (dosyaya kayıt OCIO'nun kendisiyle, viewport 97³ LUT ile); **OCIO görünümü**
  seçeneğiyle stüdyonun kendi `.ocio` yapılandırması, ekranı (sRGB, Display P3, Rec.2100-PQ, ...),
  görünümü ve look'u. USD ve MaterialX dokularının ve renk girişlerinin renk uzayları (`acescg`,
  `lin_displayp3`, `adobergb`, `srgb_texture`, belge düzeyi `colorspace` dahil) çalışma uzayına çevrilir.
- **Işık ve kamera araçları (Maverick / KeyShot / Marmoset tarzı):** *Parlamayı yerleştir* — modelde
  tıklanan noktaya ışığın yansıması düşer (ayna kuralı, ışığın uzaklığı korunur); ışık rengi **Kelvin**
  (1500–12000 K, hazır değerler); **lens kaydırma** ve tek tıkla **iki noktalı perspektif** (mimaride
  dikeyler paralel); **kompozisyon kılavuzları** (üçler, altın oran, merkez) ve render en-boy oranında
  **çıktı kadrajı**.

![Parlamayı yerleştir, Kelvin, üçler kuralı ve 4:5 çıktı kadrajı](docs/img/v4-protools.jpg)

![Bokeh, bloom ve yıldız parlaması](docs/img/v2-bokeh.jpg)

**Render geçişleri (compositing)**
- Tek **çok katmanlı EXR** (Nuke / Blender / Fusion kanal adları): difüz / parlak / geçirgen ×
  doğrudan / dolaylı, emisyon, ortam; derinlik (Z), konum, normal, albedo, nesne ve malzeme kimliği,
  alfa. Işık geçişlerinin toplamı her pikselde beauty'ye eşittir (test 1e-4).

![Render geçişleri](docs/img/v3-passes.jpg)

**Diğer 3B uygulamalarla çalışma**
- **FBX** (Maya, 3ds Max, Blender, Cinema 4D vb.; ufbx): birim ve yukarı eksen dosyadan, nesne
  hiyerarşisi ve adlar korunur, örneklenmiş (instanced) mesh'ler paylaşılır; malzemeler (taban rengi,
  metal/pürüzlülük, normal, emisyon, cam geçirgenliği, vernik, sheen, SSS, ince film; Autodesk
  Standard Surface / 3ds Max Physical / Phong) ve gömülü dokular gelir. Alfa kesikleri (opaklık
  haritası) henüz yok; içe aktarma uyarısı verir.
- **OpenUSD (.usd, .usda, .usdc, .usdz)** (Houdini Solaris, Omniverse, Maya, Blender, Apple Reality
  Composer; Pixar OpenUSD 26.11): katmanlar, referanslar, varyantlar USD'nin kendisiyle birleştirilir;
  Xform hiyerarşisi, birim (`metersPerUnit`) ve yukarı eksen, çokgen/delikli mesh, GeomSubset malzeme
  dilimleri, basit şekiller, yerel örnekleme ve PointInstancer (geometri paylaşılır). Malzemeler:
  UsdPreviewSurface ve MaterialX **OpenPBR** / Standard Surface / glTF PBR (sabitler, dokular, UV
  dönüşümü). UsdLux ışıkları (fiziksel birimlerle), **DomeLight HDRI ortamı** ve kameralar (alan
  derinliği dahil). Dikdörtgen, disk, küre ve silindir (tüp) ışıkları motorda birebir aynı şekil ve
  tek yüzlülükle gelir (yalnız ShapingAPI'li küre ışığı yarıçapsız spot olur). **UsdVol hacimleri**
  (`Volume` + `OpenVDBAsset` alanları: density, temperature, flame) `.vdb` dosyasından gelir.
- **Hydra render delegesi (hdPhoton)**: Photon, OpenUSD'nin Hydra arayüzüyle bir renderer eklentisi
  olarak da çalışır (UsdImaging → hdPhoton; usdview ve Houdini Solaris'in izlediği yol). Mesh'ler
  (GeomSubset, örnekleme), örtük şekiller, UsdShade ağları (MaterialX önce, sonra UsdPreviewSurface),
  UsdLux ışıkları, hacimler, kameralar (perspektif, ortografik, kaydırma, alan derinliği) ve ilerlemeli
  render tamponu. Aynı referans sahneler Hydra'dan da Mitsuba eşiklerini tutar. `photon_render --hydra`
  ile arayüzsüz çalışır; eklenti aynı USD derlemesini kullanan uygulamalara `PXR_PLUGINPATH_NAME` ile
  yüklenir (aşağıda).
- **OpenVDB (.vdb)** (Houdini, EmberGen, Blender duman/ateş önbellekleri): skaler ızgaralar (float, double,
  half); ayarlar ızgara adlarından seçilir (yoğunluk; `temperature`/`heat` → kara cisim; `flame`/`fire` →
  emisyon). Özellikler panelinde **Duman / Bulut / Ateş** hazır ayarları, ızgara seçimi, yoğunluk, renk,
  yön, emisyon ve sıcaklık eşlemesi. Vektör ızgaraları (hız, renk) ve frustum dönüşümleri atlanır.
- **MaterialX (.mtlx)** (1.39; OpenUSD gerekmez): dosyayı pencereye bırakın ya da Malzeme → Malzeme dosyası aç.
  Malzemeler dokularıyla birlikte kütüphanenize kaydedilir (**MaterialX** kategorisi), atölyede düzenlenebilir;
  seçili parça varsa ilki ona uygulanır. OpenPBR, Standard Surface, glTF PBR, UsdPreviewSurface ve Disney
  Principled okunur. Alışılmış ağlar (doku, döşeme, döndürme, kanal, aralık, renk çarpanı, AO, normal, kabartma,
  yer değiştirme) özgün dokuya ve ilgili ayara bağlanır; UDIM setleri set olarak kalır. Diğer düğümler (renk
  düzeltme, karışım, rampa, dama, Perlin / hücre / Worley / fraktal gürültü, belgenin kendi düğümleri, ...)
  standart kütüphanenin tanımıyla açılıp dokuya pişirilir: tek UV dönüşümlü ağlar kaynak çözünürlüğünde, diğerleri
  4K'ya kadar. Bulunamayan doku, karşılığı olmayan ayar ve okunamayan düğüm durum satırında adıyla söylenir.
  Konum isteyen 3B düğümler dokuya işlenemez, saç modeli (`simple_hair`) okunmaz. USD sahnesindeki `@x.mtlx@`
  başvuruları USD yolundan okunur.
- **CAD: STEP (.stp, .step) ve IGES (.igs, .iges)** (SolidWorks, CATIA, NX, Creo, Inventor, Fusion,
  Rhino, FreeCAD; Open CASCADE 8.0.2 ile): montaj ağacı, parça ve örnek adları; aynı parçanın örnekleri
  geometriyi paylaşır. Renkler parça, örnek ve yüz düzeyinde okunur: aynı renk aynı malzemedir, farklı
  renkli yüzler ayrı parçaya bölünür; STEP görüntü malzemesinin (parlaklık, saydamlık) karşılığı kurulur.
  Çok gövdeli parçada her gövde ayrı düğüm, gizli parçalar gizli gelir, binlerce serbest yüzeyli dosyalar
  (çoğu IGES) katmana ve renge göre birleştirilir. Birim dosyadan. Yüzeyler içe aktarma penceresinde
  seçilen kalitede (**Taslak / Normal / İnce / Çok ince**) üçgenlenir, normaller gerçek yüzeyden alınır;
  kalite proje dosyasında saklanır. Bozuk dosya çökme değil hata mesajı verir.
- **Rhino (.3dm)** (Rhino 3–8, Grasshopper'dan pişirilenler; openNURBS ile, Open CASCADE gerekmeden
  açılır): katman ağacı (gizli katmanlar gizli gelir), bloklar (örnekler geometriyi paylaşır, iç içe
  bloklar), nesne adları. Malzemeler katmandan, nesneden ya da bloğun ebeveyninden: Rhino PBR (taban,
  metalik, pürüzlülük, kaplama, saydamlık, ışıma) ve klasik malzeme (renk, parlaklık, yansıtıcılık,
  saydamlık, kırılma indisi), dokular (renk, opaklık, PBR pürüzlülük/metalik; Windows yolu başka
  makinede ise `.3dm`'nin yanında aranır). Malzemesiz nesnede nesne rengi. NURBS yüzeyleri, B-rep'ler
  ve ekstrüzyonlar seçilen kalitede gerçek yüzeyden yeniden üçgenlenir (Open CASCADE ile; yüzey alanı
  tutmayan yüzde dosyadaki render meshi kullanılır), SubD'ler kaliteye göre 2–5 kez bölünüp limit
  yüzeyinden üçgenlenir (Rhino'nun paketli SubD doku koordinatlarıyla). Birim ve Z-yukarı ekseni
  dosyadan.
- **Alembic (.abc)** (Houdini, Maya, Marvelous Designer, Blender, C4D önbellekleri): Xform hiyerarşisi,
  PolyMesh ve SubD, yüz kümeleri malzeme parçası olur, seçilen kare okunur; birim yazan uygulamadan tahmin edilir.
- **glTF 2.0 (.gltf, .glb)** (Blender, Sketchfab, three.js, glTF-Transform/gltfpack çıktıları): düğüm
  hiyerarşisi ve adlar, paylaşılan mesh'ler ve `EXT_mesh_gpu_instancing` örnekleri, KHR_lights_punctual
  ışıkları ve kameralar, iskeletli ve morf hedefli mesh'lerin varsayılan duruşu. Malzemeler
  metal/pürüzlülük ve speküler/parlaklıktan, `KHR_materials_*` uzantılarının tamamıyla (geçirgenlik,
  hacim soğurması, IOR, dispersiyon, vernik, sheen, speküler, ince film, anizotropi, difüz geçirgenlik,
  emisyon gücü, ışıksız); tam geçirgen yalıtkanlar motorun cam malzemesine geçer. `KHR_texture_transform`,
  sparse ve nicemlenmiş öznitelikler, **Draco** ve **meshopt** sıkıştırması, **WebP** dokular
  (`EXT_texture_webp`). Emisyon dokusu yüzeyde okunur ve ışık olarak örneklenir (ekran, LED panel; GPU'da şimdilik ortalaması). Henüz yok: KTX2/BasisU dokular, animasyon,
  malzeme varyantı seçimi (varsayılanlar alınır); her biri içe aktarma uyarısıyla bildirilir.
- OBJ: MTL malzemeleri düzenlenebilir malzemelere eşlenir (PBR uzantısı `Pr`/`Pm`/`Ke`, Blinn-Phong `Ns` → pürüzlülük, `illum` 4/6/7/9 ve düşük `d` → cam, renk / normal / pürüzlülük / metal haritaları). **İçe aktarma penceresi** (birim mm/cm/m/inç, Y/Z yukarı, Alembic karesi, CAD üçgenleme kalitesi; VDB için de birim ve eksen;
  **yerleşim**: zemine oturt / sahnedeki nesnelerin yanına koy (çakışmaz) / dosyadaki özgün konum (aynı
  montajın ayrı dosyalardaki parçaları için); "bir daha sorma"), **imlecin altına bırakma** (model bırakılan yüzeye oturur), çoklu dosya
  bırakma, **son dosyalar** menüsü.

**3ds Max, Maya ve Blender**
- **Canlı bağlantı:** DCC içindeki *Gönder* düğmesi sahneyi (dokular gömülü, kameralar, ışıklar,
  pişirilmiş animasyon) PhotonEngine'e yollar; aynı sahne yeniden gelince model yerinde güncellenir,
  PhotonEngine'de atanan malzemeler korunur. Yalnız bu bilgisayardan, jetonlu yerel TCP.
- **`.max`, `.ma`/`.mb`, `.blend` dosyalarını doğrudan açma:** makinede kurulu DCC'nin komut satırı
  aracı (3dsmaxbatch, mayapy, blender -b) arka planda FBX'e çevirir; sonuç önbelleklenir.
- **Kamera animasyonu:** FBX/DCC kameraları her kare örneklenerek zaman çizelgesine gelir; anahtar
  kare ekleme, Catmull-Rom yolu, kare dizisi ve **MP4 video** (Windows'ta ek program gerekmez).
- **Kendi paket biçimimiz `.photonpack`:** sahne, tüm dokular/HDRI/IES ve ikili geometri tek dosyada
  (ZIP); başka makinede kaynak model olmadan açılır. Daha güçlü bir bilgisayarda arayüzsüz render edilir, kare
  aralığı bilgisayarlar arasında bölüşülür. Ayrıntı: `integrations/README.md`.

**Cihazlar ve modlar**
- Render iki eksende ayrılır: hangi cihazda (`RenderDevice`: CPU ya da Vulkan GPU, aynı arayüz)
  ve hangi modda (`RenderSession`: Etkileşimli viewport ya da Son render).
- **Vulkan GPU yolu:** hesaplama çekirdeği (megakernel ya da wavefront), donanım ışın izleme
  (`VK_KHR_ray_query`) ve GPU + CPU birlikte (hibrit). Malzemeler CPU ile aynı modelle hesaplanır
  (katmanlı Disney/OpenPBR: 15 malzemede fark %0,5'in altında), ışıklar ve HDRI aynı önem örneklemesiyle.
  RTX 3070'te vitrin sahnesi 4K, 64 örnek ve gürültü giderme dahil 4,6 sn (Ryzen 9 5900X: 90 sn; `bench/BASELINE.md`).
  Gürültü giderme de NVIDIA kartta çalışır (OIDN CUDA; `PHOTON_OIDN_DEVICE=cpu` kapatır). IES profili, gölge
  yakalayıcı, cam içi soğurma ve saçılma, dispersiyon da GPU'da çalışır (960×540, 64 örnekte CPU'dan 13–22 kat hızlı,
  ortalama fark %0,5'in altında). Saç hâlâ CPU'dadır; saçlı sahne uyarıyla orada render edilir. Sürücü çekirdekleri
  ilk kullanımda derler (RTX 3070'te ~27 sn); bu sırada CPU çizer. Derlenen çekirdekler kullanıcı klasöründeki
  `gpu_cache`'te saklanır, sonraki açılışlarda beklenmez.
  Viewport, son render, turntable ve CLI tek yoldan geçer. Makinedeki GPU'lar donanım bilgisiyle
  listelenir (ör. GTX 1080: sm_61, RT çekirdeği yok). Ayrıntı: `docs/architecture.md` §2b.
- **Gerçek zamanlı mod (oyun motoru gibi):** viewport'ta OpenGL ile anında PBR — GGX metal/pürüzlülük,
  aynı ışıklar, 4 ışığa kadar **PCSS yumuşak gölge** (temasta keskin, uzakta yumuşak), HDRI'den SH9
  difüz + mip zincirinden yansıma, **HDRI'deki güneş ayıklanıp gölge düşürür**, dokular (kutu eşleme
  dahil), cam (kısmi gölge, Fresnel), zemin + temas gölgesi, gölge yakalayıcı, ışın izleyicinin ton
  eşlemesi 3B LUT ile birebir. Yazılım GL'inde (llvmpipe) bile ~50 fps. Ayrıntı: §2c.

![Işın izleme (sol) ve gerçek zamanlı mod (sağ): HDRI'deki güneşin gölgeleri, dokular, cam](docs/img/v4-realtime.jpg)

**Arayüz**
- Kendi başlık çubuğu olan pencere, açılış ekranı ve son çalışmaları gösteren başlangıç ekranı; koyu ve açık tema.
- **Yerleştirme:** seçince altta çıkan etiketli çubuk (zemine, yüzeye, 90° çevir, hizala, çoğalt, dizi, UV), taşırken
  komşulara yapışan **akıllı kılavuzlar**, sıra / ızgara / çember **dizi**, ölçü çizgileri (M), ok tuşlarıyla adım.
- **UV ve doku:** UV penceresi (**U**) açılımı ve üstündeki dokuyu gösterir; doku tutamaçlarla taşınır, boyutlanır,
  döner ya da **D** ile doğrudan modelin üstünde sürüklenir. UV kontrol deseni gerilmeyi gösterir; UV'si olmayan
  parçaya kutu, düzlem, silindir ya da küre izdüşümü verilir.
- **Işık karışımı (LightMix):** ışıkların şiddeti ve rengi render sürerken, birikim silinmeden ayarlanır.
- **Çekimler, geçmiş ve karşılaştırma:** küçük resimli kamera şeridi (**C**; Ctrl+1…9 saklar, Shift+1…9 döner),
  görüntüyü geçmişe saklama (**K**), sürüklenen çizgiyle A/B karşılaştırma (**X**).
- **Görüntü stilleri:** 9 hazır stil sizin görüntünüz üstünde önizlenir; kendi stilinizi kaydedebilirsiniz.
- Kütüphane (malzeme / ortam / stüdyo / model / doku), sahne ağacı, özellikler (nesne, malzeme, ortam, ışıklar, kamera, görüntü).
- **Malzeme kütüphanesi**: 248 hazır malzeme, 10 kategoride (plastik 41, metal 47, cam / mücevher / sıvı 36, boya 38, kumaş ve deri 23, kauçuk ve silikon 15, yarı saydam 16, seramik ve taş 13, ışık 14, dokulu 5). Metaller ölçülmüş yansıtma değerleriyle (F0 + kenar tonu), camlar gerçek kırılma indisi ve soğurmayla. Arama Türkçe ve İngilizce bulur, aksan ve büyük/küçük harfe bakmaz, sözcük sırası serbesttir ("celik", "ÇELİK", "steel", "fırçalanmış paslanmaz", "abs", "gem"). Sağ tıkla favorilere eklenen malzemeler **★ Favoriler** çipinde toplanır ve tercihlerde saklanır.
- Viewport: orbit/pan/zoom, tıkla-seç, çift tıkla pivot, tutamaçla taşı/döndür/ölçekle, seçim çerçevesi; 26 yönlü **yön küpü** (yüze, kenara ya da köşeye tıklayınca o yönden baktırır, sürükleyince döndürür).
- UI'ı asla bekletmeyen render thread'i; sürüklerken düşük çözünürlük + anlık OIDN (çözünürlük merdiveni).
- Geri al / yinele (tam belge anlık görüntüsü). Ctrl+S her şeyi tek dosyaya kaydeder (`.photonpack`: modeller, dokular,
  HDRI, IES, VDB içinde); dosyaları yolla gösteren `.photon` (JSON) da yazılabilir. Türkçe yolları destekler.
- Son render penceresi: çözünürlük hazırları (HD → 4K, kare, dikey, A4), örnek sayısı / süre sınırı, PNG / JPEG / EXR, canlı önizleme, kalan süre, turntable (kare dizisi + MP4).
- **Boyut** (Özellikler → Nesne): modelin gerçek ölçüleri mm / cm / m olarak görünür; bir ölçüyü yazınca
  model oranları korunarak o boyuta gelir, tabanı zeminde kalır. **Birim düzeltme** (mm ↔ m, cm, inç) ve
  yatık gelen model için **90° döndürme** tek tıkla. İçe aktarılan model sahneye göre aşırı büyük ya da
  küçükse (ör. milimetre çizilmiş, metre sanılmış) uygulama bunu sezer ve düzeltmeyi önerir.
- **Yüzeye oturarak taşıma:** araç çubuğundaki düğme açıkken seçili nesneyi sürükleyin; imlecin altındaki
  yüzeye (başka bir nesnenin üstü, zemin, duvar) oturur, yüzeye gömülmez. Nesne tutulduğu yerden kayar.
- **Pivot:** tutamaç modelin ortasından, taban ortasından (zemindeki nesne zeminde kalır) ya da dosyadaki
  orijinden döndürür ve ölçekler; **Modelde seç** ile tıklanan nokta (menteşe, tekerlek ekseni) özel pivot
  olur, nesneyle birlikte taşınır ve projeyle kaydedilir.
- **Kaynak dosya:** *Yenile* modeli diskteki güncel hâliyle yeniden okur (modelleme programında
  değiştirdiyseniz), *Değiştir…* başka bir dosyayı eskisinin yerine oturtur. Yer, boyut ve parçalara
  atanmış malzemeler (parça adına göre) korunur; geri alınabilir.
- **Varyasyonlar** (renk seçenekleri, model setleri): sahnenin parça malzemeleri, görünürlüğü, kamerası ve ortamı adlı bir varyasyon olarak kaydedilir, tek tıkla uygulanır (geri alınabilir), projeyle saklanır. **Toplu render** seçili varyasyonları sırayla ayrı dosyalara yazar (`urun_Kırmızı.png`, `urun_Mavi.png`); kullanıcının sahnesi render boyunca değişmez.
- **Etiketler** (logo, ürün etiketi, çıkartma): saydam PNG parçanın yüzeyine düzlemsel izdüşümle yapışır ve parçayla birlikte hareket eder. Her malzemenin üstüne konabilir (cam şişe, krom, boya); etiketin kendi pürüzlülüğü ve metaliği vardır (kâğıt, parlak baskı, metal folyo). Yumuşak alfa kenarları ve yarı saydam etiketler yansız karışır, üst üste etiketlerde son eklenen üsttedir. Malzemeyle kaydedilir, varyasyonlara girer, malzeme değiştirilince parçada kalır. Şimdilik CPU'da render edilir.
- **Malzeme şablonları** (CAD montajları için): yüzlerce parçayı adlarına, üst grup adlarına ve kaynak dosyadaki malzeme adına göre tek adımda gerçek malzemelere çevirir ("Vida M3" → paslanmaz çelik, "Ön Cam" → cam, "Conta" → kauçuk). Türkçe ve İngilizce adları tanır ("CIVATA" = "cıvata" = "civata", "Camlar", "vidaları"), bütün kelime eşleştirir ("cam" "Camera"yı yakalamaz). Rengi koru seçeneği CAD renklerini saklar; aynı kurala düşen parçalar tek malzemeyi paylaşır. Kurallar renge göre de yazılabilir (CAD rengi, ΔE toleransıyla yakın tonlar); **Sahneden öğren** elle atanmış bir montajdan şablon çıkarır. Hazır şablon 23 kural içerir; kendi şablonunuzu canlı eşleşme önizlemesiyle düzenleyebilir, içe aktarırken otomatik uygulatabilirsiniz.
- **Patlatılmış görünüm** (montaj açılımı): montajın parçaları bir kaydırıcıyla merkezden ya da X / Y / Z ekseni boyunca ayrılır, render anında güncellenir. Alt montajlar birlikte, tüm parçalar ayrı ya da kademeli (alt montajlar kendi içinde de açılır); gövde yerinde kalır, montajın tabanı zeminde kalır. Ayarlar ve açıklık projeyle kaydedilir, geri alınabilir, birleştirmek parçaları birebir eski yerine koyar; patlatılmış parçayı elle taşımak da korunur. Açılış / kapanış animasyonu kare dizisi ve MP4 olarak render edilir (isteğe bağlı kamera animasyonuyla birlikte).

---

## Hızlı kurulum: tek klasör, tek komut

Depoyu klonlayın ve kökteki kurulum betiğini çalıştırın. Bağımlılıklar `third_party/` altına, derleme
`build/` altına, uygulamanın ayarları ve önbellekleri `photon-data/` altına gider; betik sistem geneline
hiçbir şey kurmaz ve vcpkg gerektirmez. Kaldırmak için klasörü silmek yeterlidir.

```powershell
# Windows (Visual Studio 2022+ "C++ ile masaüstü geliştirme" ve Git kurulu olmalı)
.\setup.cmd            # Embree + OIDN, derle, test et
.\setup.cmd -Full      # + OpenUSD/MaterialX/Hydra, OpenColorIO, OpenVDB, Open CASCADE (uzun, bir kez)
.\run.cmd              # masaüstü uygulaması
.\run.cmd --cli bench\scenes\showcase.photon --res 1280x720 --spp 64 --out render.png
```

```bash
# Linux (derleyici, CMake ≥ 3.21, Ninja, Git ve X11/OpenGL başlıkları; eksikse betik apt satırını yazar)
./setup.sh              # ~15 dk (4 çekirdek);  --full: tüm isteğe bağlı kitaplıklar
./run.sh                # masaüstü uygulaması;   ./run.sh --cli ... : photon_render
```

Seçenekler: `--no-tests` / `-NoTests`, `--clean` / `-Clean` (yalnız `build/`), `--clean-all` / `-CleanAll`
(`third_party/` da), `--jobs N` / `-Jobs N`, `--system-data` / `-SystemData` (kullanıcı verisi işletim
sisteminin kullanıcı klasöründe kalsın). CMake ve Ninja Windows'ta Visual Studio ile gelir; bulunamazsa
taşınabilir sürümleri `third_party\tools` altına iner.

**Taşınabilir kullanıcı verisi.** Uygulama, exe'nin klasöründen yukarı doğru ilk `photon-data` klasörünü
bulursa ayarları, küçük resimleri, doku önbelleğini ve otomatik kaydı oraya yazar (kaynak ağacında kökte,
dağıtılan pakette exe'nin yanında: klasörü oluşturmanız yeterli). Yoksa `%APPDATA%\PhotonEngine` ya da
`~/.photon-engine` kullanılır. `PHOTON_USER_DIR` ortam değişkeni her ikisinin önündedir.

Aşağıdaki bölümler aynı adımları elle yapmak isteyenler içindir.

## Derleme (Windows, MSVC)

Gerekenler: Visual Studio 2022/2026 (C++ masaüstü), CMake ≥ 3.21, Ninja (VS ile gelir).

```powershell
# 1) Bir kez: OIDN ve Embree'nin hazır paketlerini indir — third_party/
powershell -ExecutionPolicy Bypass -File scripts\fetch_deps.ps1

# 2) VS geliştirici kabuğu (VCPKG_ROOT, VS'in kendi vcpkg'sini gösterebilir)
$env:VCPKG_ROOT = "C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg"
. .\scripts\devshell.ps1

# 3) İsteğe bağlı, bir kez: OpenUSD + MaterialX + OpenSubdiv'i (Hydra) kaynaktan derle (~40 dk) —
#    third_party/usd, tbb, materialx, opensubdiv
powershell -ExecutionPolicy Bypass -File scripts\build_usd.ps1
#    ve OpenColorIO (renk yönetimi, ACES 2.0; ~5 dk) — third_party/ocio
powershell -ExecutionPolicy Bypass -File scripts\build_ocio.ps1
#    ve OpenVDB (duman, bulut, ateş hacimleri; build_usd'den sonra, ~10 dk) — third_party/openvdb
powershell -ExecutionPolicy Bypass -File scripts\build_openvdb.ps1
#    ve Open CASCADE (STEP/IGES CAD içe aktarma; LGPL, yalnız DLL; ~30 dk) — third_party/occt
powershell -ExecutionPolicy Bypass -File scripts\build_occt.ps1

# 4) Yapılandır, derle, test et
cmake --preset release
cmake --build --preset release
ctest --preset release
```

glfw, Dear ImGui (docking), ImGuizmo ve nlohmann-json vcpkg ile gelir (`vcpkg.json`).

## Derleme (Linux, GCC/Clang)

vcpkg gerekmez; tüm bağımlılıklar sabitlenmiş FetchContent yedekleriyle gelir. Embree ve OIDN
isteğe bağlıdır (yoksa motorun kendi BVH'si ve basit bulanıklık kullanılır).

```bash
sudo apt install build-essential cmake ninja-build libgl-dev libx11-dev libxrandr-dev \
                 libxinerama-dev libxcursor-dev libxi-dev
bash scripts/fetch_deps.sh   # isteğe bağlı: Embree 4 + OIDN 2 (Linux paketleri)
bash scripts/build_usd.sh    # isteğe bağlı: OpenUSD (+ Hydra) + oneTBB + MaterialX + OpenSubdiv (~20 dk, bir kez)
bash scripts/build_ocio.sh   # isteğe bağlı: OpenColorIO 2.6 (ACES 2.0, renk uzayları; ~5 dk, bir kez)
bash scripts/build_openvdb.sh  # isteğe bağlı: OpenVDB 14 (.vdb hacimleri; build_usd'den sonra, ~10 dk, bir kez)
bash scripts/build_occt.sh     # isteğe bağlı: Open CASCADE 8.0.2 (STEP/IGES; ~20–25 dk, bir kez)
cmake --preset fetch-release -DGLFW_BUILD_WAYLAND=OFF
cmake --build --preset fetch-release
ctest --preset fetch-release
```

Arayüzsüz sunucuda uygulama `xvfb-run` ile çalışır (`--screenshot` modu görsel kontrol için).

### Paketleme ve sürüm

```powershell
pwsh -File scripts\package.ps1                             # vcpkg'li derleme → dist\PhotonEngine-<sürüm>-win64.zip
pwsh -File scripts\package.ps1 -Build build\fetch-release  # vcpkg'siz derleme (CI bunu kullanır)
```

Sürüm kendiliğinden çıkar: `main`'e birleşen iş pakete giren bir dosyayı değiştirdiyse iş akışı paketi derler,
test eder, sürüm numarasını commit'lerden hesaplar (`feat:` orta, gerisi yama basamağı), etiketler ve GitHub
Release'e zip + SHA-256 özetiyle koyar. Ne yayımlanacağını önceden görmek için: `python scripts/release.py plan`.
Notlar `docs/releases/v<sürüm>.md`'den gelir, dosya yoksa commit başlıklarından yazılır. Numarayı elle seçmek için
kök `CMakeLists.txt`'te `project(VERSION)`'ı artırmak yeter.

Kurulum gerektirmeyen paket: iki exe, DLL'ler, VC++ çalışma zamanı (uygulama yanına),
`assets\`, `ornekler\vitrin.photon`, `KULLANIM.txt` (kullanıcı kılavuzu, `packaging\`) ve
`lisanslar\`. Sürüm kök `CMakeLists.txt`'teki `project(VERSION)`'dan okunur.

### Çalıştırma

```powershell
build\release\src\app\photon_app.exe                 # masaüstü uygulaması (başlangıç ekranıyla açılır)
build\release\src\app\photon_app.exe model.obj       # bir modelle aç
build\release\photon_render.exe sahne.photon --res 1920x1080 --spp 256 --out render.png
build\release\photon_render.exe --hydra sahne.usda --camera /Kamera --spp 256 --out render.exr
```

`photon_render` arayüzsüz render ve ölçüm aracıdır: `--threads N`, `--bounces N`,
`--no-denoise`, `--stats stats.json` (süre, Mörnek/sn), `--noise 0.02` (uyarlamalı örnekleme),
`--min-spp N`, `--clamp 10` (dolaylı parlama sınırı), `--time 60` (süre sınırı),
`--tonemap aces2|agx|pbr-neutral|aces1|filmic|reinhard|linear|ocio` (projedekinin yerine),
`--ocio-config yol.ocio --ocio-display "sRGB - Display" --ocio-view ... --ocio-look ...` (OCIO görünümü),
`--filter blackman-harris --filter-width 1.5` (piksel filtresi), `--sampler blue-noise|sobol` (örnekleme
deseni; varsayılan mavi gürültü), `--seed N` (örnekleme tohumu; aynı tohum aynı görüntü, kare dizisinde kare numarası), `--fnumber 8 --shutter-speed 1/125 --iso 100` (fotoğrafik pozlama; herhangi biri kipi açar), `--passes` (çıktı `.exr` ise tüm
render geçişleri tek dosyada), `--device auto|cpu|cuda:0` ve `--list-devices` (render cihazları). Model olarak `.obj`, `.gltf`, `.glb`, `.fbx`, `.abc`, `.usd`/`.usda`/`.usdc`/`.usdz` verilebilir.
Projedeki görüntüleyici ayarları PNG/JPEG çıktısına uygulanır.

`--hydra`, USD sahnesini içe aktarıcı yerine Hydra render delegesiyle (hdPhoton) render eder:
eklenti exe'nin yanındaki `hydra\` klasöründen (`hdPhoton.dll` + `plugInfo.json`) yüklenir. `--camera`
verilmezse sahnedeki ilk kamera, kamera yoksa sahneyi kadraja alan bir kamera kullanılır; UsdLux'ın
kuralıyla kubbe ışığı yoksa ortam ışığı yoktur. Gürültü giderme bu yolda kapalıdır. Hydra uygulamalarındaki
render ayarları: `convergedSamplesPerPixel`, `photon:maxBounces`,
`photon:lightsVisibleToCamera`, `domeLightCameraVisibility`, `photon:timeLimit`, `photon:device`,
`photon:pixelFilter`, `photon:pixelFilterWidth`. Başka bir Hydra uygulamasında kullanmak için
`PXR_PLUGINPATH_NAME` ortam değişkenine `hydra` klasörünü ekleyin; renderer listesinde "Photon" görünür.
Eklenti derlendiği USD sürümüne bağlıdır (C++ ABI): usdview gibi aynı `usd_ms` derlemesini kullanan
uygulamalarda çalışır, Houdini'nin kendi USD'si için hdPhoton'un o USD'ye karşı derlenmesi gerekir.

Görsel regresyon ve tanıtım sahneleri `bench/scenes/` altındadır (`scripts/gen_material_scenes.py`
üretir); `scripts/compare_exr.py` iki EXR'nin bir referansa göre relMSE'sini verir.

`photon_app --screenshot cikti.png [--ui material|render|env|light|camera] [--spp 16]`
arayüzü çizip ekran görüntüsü alır ve çıkar (görsel regresyon için).

### CMake seçenekleri

| Seçenek | Varsayılan | Açıklama |
|---|---|---|
| `PHOTON_BUILD_APP` | `ON` | `photon_app` masaüstü uygulaması |
| `PHOTON_BUILD_CLI` | `ON` | `photon_render` komut satırı renderer'ı |
| `PHOTON_BUILD_TESTS` | `ON` | GoogleTest birim testleri |
| `PHOTON_ENABLE_OIDN` | `ON` | `third_party/oidn` bulunursa gürültü giderme |
| `PHOTON_ENABLE_SIMD` | `ON` | AVX2/FMA |
| `PHOTON_ENABLE_ALEMBIC` | `ON` | `.abc` içe aktarma (kurulu Alembic ya da 1.8.12 kaynaktan; CMake ≥ 3.29) |
| `PHOTON_ENABLE_USD` | `ON` | `third_party/usd` bulunursa OpenUSD içe aktarma; USD MaterialX desteğiyle derlendiyse USD içindeki MaterialX ağları da (bir kez: `scripts/build_usd.ps1`, MSVC kabuğunda ~30 dk) |
| `PHOTON_ENABLE_MATERIALX` | `ON` | `.mtlx` malzeme içe aktarma (MaterialX 1.39.5; USD'li derlemede `third_party/materialx`, yoksa ilk yapılandırmada indirilip yalnız Core + Format derlenir) |
| `PHOTON_ENABLE_OCIO` | `ON` | `third_party/ocio` bulunursa OpenColorIO renk yönetimi: ACES 2.0, OCIO görünümleri, doku renk uzayları (bir kez: `scripts/build_ocio.ps1` / `build_ocio.sh`) |
| `PHOTON_ENABLE_HYDRA` | `ON` | OpenUSD görüntüleme modülleriyle (Hydra, UsdImaging) derlenmişse hdPhoton render delegesi ve `photon_render --hydra` (`build_usd` bunları ve OpenSubdiv'i açar) |
| `PHOTON_ENABLE_OPENVDB` | `ON` | `third_party/openvdb` bulunursa `.vdb` hacimleri (duman, bulut, ateş) ve USD hacimleri (bir kez: `scripts/build_openvdb.ps1` / `build_openvdb.sh`, oneTBB için önce `build_usd`) |
| `PHOTON_ENABLE_CAD` | `ON` | `third_party/occt` bulunursa STEP/IGES CAD içe aktarma; Open CASCADE LGPL olduğundan yalnız paylaşılan kitaplık olarak bağlanır (bir kez: `scripts/build_occt.ps1` / `build_occt.sh`) |
| `PHOTON_ENABLE_RHINO` | `ON` | Rhino `.3dm` içe aktarma (openNURBS v9.1, ilk yapılandırmada indirilip statik derlenir); NURBS yeniden üçgenleme için `PHOTON_ENABLE_CAD` da gerekir, yoksa dosyadaki render meshleri kullanılır |
| `PHOTON_ENABLE_ASAN` | `OFF` | AddressSanitizer |

---

## Kullanım

1. Modeli (FBX / USD / STEP / IGES / Rhino 3DM / Alembic / OBJ / glTF / GLB) ya da hacmi (VDB) pencereye sürükleyin; içe aktarma penceresinde birimi ve
   yukarı ekseni onaylayın. Dolu sahneye yeni model eklerken **Yerleşim**'i seçin (zemine / yanına / özgün konum); boyutu
   tutmadıysa **Özellikler → Nesne → Boyut**'ta ölçüyü yazın ya da birimi düzeltin. Viewport'taki bir yüzeye bırakılan model oraya oturur; boş sahnede
   zemine oturtulur, kamera kadrajlanır, varsayılan stüdyo ışıkları kurulur. Dosya → Son dosyalar.
2. **Kütüphane → Malzeme**'den bir küreyi viewport'taki parçanın üzerine bırakın (ya da parçayı seçip çift tıklayın).
   MaterialX (`.mtlx`) ya da `.photonmat` dosyası bırakılırsa malzemeleri kütüphaneye eklenir.
   Kendi malzemeniz için PBR haritalarınızı pencereye bırakın ya da kütüphanedeki **Yeni malzeme**'ye basın.
3. **Kütüphane → Ortam / Stüdyo** ile aydınlatmayı değiştirin. Ortamı **Özellikler → Ortam**'dan döndürün.
4. Parçayı tıklayıp **W / E / R** ile taşıyın, döndürün, ölçekleyin (Ctrl+tık ile birden çok nesne;
   Ctrl basılıyken adımlı). Nesneyi başka bir nesnenin üstüne koymak için araç çubuğundaki **yüzeye oturarak
   taşı** düğmesini açıp nesneyi sürükleyin. Döndürme merkezi **Özellikler → Nesne → Dönüşüm → Pivot**'tadır. Sahne panelinde sürükleyerek gruplara taşıyın, **Ctrl+G** ile gruplayın,
   **H / I / Alt+H** ile gizleyin, yalnız seçimi gösterin, hepsini gösterin.
   Temel şekilleri Kütüphane → Model'den sürükleyin. **Z** görüntü modunu değiştirir: Render, Kil,
   Katı / Tel kafes / Normaller (GPU, anında) ve Render üstüne tel kafes bindirme.
5. **Render** (Ctrl+P) → çözünürlük ve kaliteyi seçip başlatın. Çıktı varsayılan olarak `Resimler/PhotonEngine`.
   Yalnız bir yeri denemek için **B**'ye basıp viewport'ta bir **bölge** çizin; aynı bölge son renderda da
   alınabilir ("Yalnız bölge"). **J** histogramı açar ve patlayan yerleri kırmızı gösterir. **K** görüntüyü geçmişe
   saklar (uygulama kapansa da durur), **X** iki ya da dört görüntüyü yan yana karşılaştırır.
6. Renk seçenekleri için: parçalara malzeme verin, **Özellikler → Varyasyonlar → Şu anki sahneyi kaydet**;
   renkleri ya da görünürlüğü değiştirip yenisini kaydedin. Satıra tıklamak varyasyonu uygular; sağ tık ad ve
   içerik (malzemeler, görünürlük, kamera, ortam) içindir. **Hepsini render et** her birini ayrı dosyaya yazar.
7. Logo için: PNG'yi viewport'ta parçanın üzerine bırakıp **Etiket olarak buraya yapıştır**'ı seçin (ya da
   **Özellikler → Malzeme → Etiketler → Etiket ekle**). Yerini değiştirmek için hedef simgesine basıp modelde
   tıklayın (Shift ile denemeye devam, Esc ile çıkış); boyut, döndürme ve opaklık aynı panelde.
8. CAD montajı için: **Düzen → Malzeme şablonları…** (ya da sahne ağacında sağ tık → **Malzeme şablonu uygula…**)
   hazır şablonu seçip **Uygula**'ya basın; tablo hangi kuralın kaç parçayı yakaladığını, eşleşmeyenleri gösterir.
   **Çoğalt** ile kendi kurallarınızı yazın (örn. `#FF0000` → kırmızı boya, `Conta` → silikon). İçe aktarma
   penceresinde **Malzeme şablonu** seçilirse model her açıldığında otomatik uygulanır.
9. Montajı açmak için: montajı (ya da bir parçasını) seçip **Özellikler → Nesne → Patlatılmış görünüm**'de
   **Açıklık**'ı sürükleyin (ya da sahne ağacında sağ tık → **Patlatılmış görünüm…**). Yön, hangi parçaların
   hareket edeceği ve uzaklık aynı yerde; **Animasyonu render et** açılışı kare dizisi olarak yazar.

Tüm kısayollar: **F1**.

---

## Kaynak düzeni

```
src/
├── core/          matematik, renk (+ spektral, OCIO renk yönetimi), görüntü + G/Ç, ton eşleme, görüntüleyici, RNG, örnekleme
│                  (+ faz fonksiyonu), iş parçacıkları
├── geometry/      küre, üçgen, mesh, kendi BVH'miz
├── materials/     Lambert, ayna, cam (hacim, dispersiyon, ince duvar), Disney Principled (SSS, ince film,
│                  pullar, kenar tonu), mikro-yüzey + Fresnel yardımcıları, GGX albedo tablosu,
│                  PBR haritaları (kanal, aralık, Specular/Parlaklık)
├── lights/        nokta, yönlü, spot + IES, alan (küresel dikdörtgen), disk/küre/tüp, üçgen ışığı, HDRI + güneş (MIS telafili),
│                  fiziksel gök, ışık sınırları + ışık BVH'si
├── camera/        perspektif, ince mercek (alan derinliği), ortografik
├── samplers/      bağımsız, tabakalı, Owen-Sobol, mavi gürültülü (Morton sıralı) Sobol
├── integrators/   yol izleyici (ortamlar, heterojen hacimler, SSS yürüyüşü, dispersiyon, ışık seçimi, gölge yakalayıcı)
├── volumes/       OpenVDB okuma/yazma (NanoVDB'ye), majorant ızgarası + DDA, delta/oran izleme, kara cisim
├── hydra/         hdPhoton: OpenUSD Hydra render delegesi (eklenti) ve başsız sürücü (photon_render --hydra)
├── io/            OBJ, glTF, FBX (ufbx), Alembic, OpenUSD, CAD (STEP/IGES, Open CASCADE; Rhino 3DM, openNURBS; ortak B-rep üçgenleyici brep_mesher) yükleyiciler; MaterialX düğüm grafikleri, içe ve dışa aktarma (mtlx_graph, mtlx_library, mtlx_loader, mtlx_exporter); ortak içe aktarma katmanı
├── engine/        render Scene, Renderer, Embree hızlandırıcısı, OIDN
├── scene/         sahne ağacı, malzeme kütüphanesi ve düğüm grafiği, ışık/ortam belgesi, stüdyolar, varyasyonlar, proje dosyası, geri al
├── ui/            tema + fontlar, ortak widget'lar, orbit kamera, dosya diyaloğu
├── app/           photon_app: render denetleyicisi, küçük resimler, paneller
└── main.cpp       photon_render
```

Ayrıntılı mimari: [`docs/architecture.md`](docs/architecture.md). Çalışma planı ve tarama bulguları:
[`memory-bank/`](memory-bank/). Üçüncü taraf lisansları: [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md).

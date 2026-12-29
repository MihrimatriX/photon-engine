# Rakip arayüz araştırması: KeyShot, V-Ray, Corona, Lumion, Marmoset

Tarih: 2026-12-28. Soru: kullanıcı bu programlarda işi neden kolay buluyor ve bizde ne eksik? Render
motoru tarafının kıyası [`EKSIK_ANALIZI.md`](EKSIK_ANALIZI.md) dosyasındadır; burada yalnız arayüz ve
iş akışı var.

Kaynaklar üreticilerin kılavuzları ve sürüm notlarıdır; adresler maddelerin yanındadır. Sayfalar metin
olarak okundu, ekran yerleşimleri görsel olarak doğrulanmadı. G2 ve Capterra gibi yorum siteleri
erişime kapalıydı: kullanıcı memnuniyeti hakkında yeterli veri yok.

## Her programın güçlü yanı

| Program | Kolaylığı sağlayan şey | Bizim için dersi |
|---|---|---|
| **KeyShot 2026** | İçe aktarmadan rendera soldan sağa tek araç çubuğu. Malzeme parçanın üstüne sürüklenir, bırakmadan önce görünür. Hazır ayara dokununca kendisi "Özel" olur. | Sürükle-bırak ve anında önizleme |
| **V-Ray 7** | Görüntü penceresi bir laboratuvar: geçmiş, A/B/C/D karşılaştırma, ışık karışımı, histogram, bölge render. | Render bittikten sonra da çalışmak |
| **Corona 16** | Az karar: üç durma ölçütü (geçiş, süre, gürültü), hazır ton eğrisi, LightMix. | Varsayılanlar iyi olsun, ışık render sırasında ayarlansın |
| **Lumion 2026** | Piksel değil adlandırılmış boyut, tek tıkla stil, küçük resimli çekim şeridi, "Kamera kaydet → stil → render" üç adımı. | Çekim şeridi ve stiller |
| **Marmoset Toolbag 5** | Birkaç doku malzemenin üstüne birlikte bırakılınca yuvalarına dağılır; Metalness ve Specular aynı düzenleyicide. | Doku setini uygulama tanısın, iş akışı seçilebilsin |

## Eksikler ve durum

"Vardı": çalışma başlamadan önce de uygulamada olan. "Yapıldı": bu çalışmada eklenen. "Açık": yapılmadı.

| Konu | Kimde güçlü | Durum | Bizdeki karşılığı |
|---|---|---|---|
| Malzemeyi parçaya sürükleme, bırakmadan önizleme | KeyShot | Yapıldı | Sürükleme vardı; imleç parçanın üstündeyken malzeme artık render'da görünür. |
| Kendi malzemesini yapma | KeyShot, Marmoset | Yapıldı | Malzeme atölyesi: kendi haritalarından, 14 hazır türden ya da boş; canlı önizleme, geri al, kütüphaneye kaydetme. |
| PBR iş akışları | Marmoset | Yapıldı | Metal/Pürüzlülük ve Specular/Parlaklık; kanal, aralık, ters, OpenGL/DirectX normali; her yuvaya doku. |
| Kendi haritalarını bırakıp malzeme yapma | Marmoset, KeyShot | Yapıldı | Dosyalar ya da klasör pencereye bırakılır; görev adından bulunur (Substance, Poly Haven, ambientCG, Megascans, ORM/ARM/MaskMap), bulunamazsa sorulur. Yuvanın üstüne bırakılan harita o yuvaya girer, hedef önceden yanar. |
| Malzeme önizleme nesnesi | Marmoset, KeyShot | Yapıldı | Test objesi, küre, küp, levha, halka, kullanıcının modeli ya da sahnedeki parça; döndürme, yakınlaşma, ışığı çevirme. |
| Malzemeyi başkasına verme | KeyShot (`.kmp`) | Yapıldı | `.photonmat` (dokular içinde) ve MaterialX: OpenPBR yazar; OpenPBR, Standard Surface, glTF, UsdPreviewSurface ve Disney okur. |
| UV'yi ve dokuyu görme, elle yerleştirme | V-Ray, KeyShot | Yapıldı | UV penceresi (U), UV kontrol deseni, dokuyu modelde sürükleme (D), UV'siz parçaya izdüşüm. |
| Sahneye yerleştirme | Lumion | Yapıldı | Etiketli hızlı çubuk, hizalama, dizi, akıllı kılavuz, ölçü. Yüzeye oturtma vardı. |
| Işık karışımı (LightMix) | Corona, V-Ray | Yapıldı | Işıklar sekmesinde; örnek birikimi silinmez, sahneye aktarılır. |
| Görüntü geçmişi ve karşılaştırma | V-Ray, Corona | Yapıldı | K saklar (son 60 görüntü diskte kalır), X iki ya da dört görüntüyü çizgiyle böler. |
| Çekim şeridi | Lumion, Twinmotion | Yapıldı | Küçük resimli şerit, Ctrl+1…9 saklar, Shift+1…9 döner; çekim × varyasyon toplu render. |
| Tek tıkla görüntü stili | KeyShot, Lumion | Yapıldı | 9 stil, kullanıcının kendi görüntüsü üstünde önizlenir; kendi stilini kaydedip değiştirebilir. |
| Adlandırılmış çıktı boyutu ve kalite | Lumion, V-Ray | Yapıldı | "4K", "Dikey 4:5", "A4"; Taslak, Standart, Yüksek, En yüksek. Elle değişince "Özel". |
| Ürün gibi ilk izlenim | hepsi | Yapıldı | Kendi pencere başlığı, logo, açılış ekranı, başlangıç ekranı, vitrin sahnesi, yön küpü. |
| Varyasyon, etiket, malzeme şablonu, patlatma | KeyShot | Vardı | Özellikler → Varyant ve Nesne; Düzen → Malzeme şablonları. |
| Her şeyi arama | – | Vardı | Ctrl+K. |
| Bölge render | V-Ray | Yapıldı | B: viewport'ta çizilen alan; son renderda "Yalnız bölge" (kırpılmış ya da tam kare). |
| Histogram | V-Ray | Yapıldı | J: RGB ve parlaklık; beyaza ve siyaha dayanan pikseller görüntüde boyanır. |
| Düğüm tabanlı malzeme grafiği | KeyShot | Yapıldı | Atölyede "Düğümler": desen, doku, renk ve değer düğümleri, hazır grafikler. Konuma ve modele bağlı düğümler (kenar aşınması, eğrilik) ve bulanıklaştırma yok. |
| UDIM dokular | Marmoset | Yapıldı | Bir karo seçilince set adından bulunur; bütün yuvalar, UV penceresi, proje ve malzeme dosyaları, CPU ve GPU. |
| Bulut malzeme kütüphanesi | KeyShot, Lumion | Açık | Barındırma ve içerik lisansı kararı gerekir. |
| Doku boyama ve harita pişirme | Marmoset | Açık | Kapsam dışı bırakıldı; doku setleri başka programdan gelir. |

## Kaynakların söylediği somut davranışlar

### UV ve doku yerleştirme

- V-Ray'in görüntü penceresinde "Debug Shading" altında UV görünümü bir düğmedir
  ([V-Ray Frame Buffer](https://documentation.chaos.com/space/VMAX/113578174/V-Ray+Frame+Buffer)).
- Lumion'da "Map Scale" metre cinsindendir; 0, dosyadaki UV'yi kullanır
  ([malzeme özellikleri](https://support.lumion.com/hc/en-us/articles/7764034284188-What-do-the-properties-of-the-Standard-Material-mean-in-Lumion-2023-and-newer)).
- KeyShot'ta kopyalama ve yapıştırma fareyledir: Shift+sol tık malzemeyi alır, Shift+sağ tık yapıştırır
  ([copying materials](https://manuals.keyshot.com/kss2026/en-us/manual/copying-materials.html)).

### Malzeme ve PBR

- Marmoset: malzeme modele sürüklenir; birkaç doku malzemenin küçük resmine birlikte bırakılınca yuvalara
  dağılır; UDIM setinde tek karo yüklenince kalanı adından bulunur
  ([malzemeler](https://docs.marmoset.co/docs/materials/)).
- KeyShot: kütüphaneye kaydedilen malzeme dokularıyla birlikte `.kmp` olarak dışa aktarılır
  ([malzeme sekmesi](https://manuals.keyshot.com/kss2026/en-us/manual/materials-tab.html)).

### Işık karışımı (LightMix)

- Satır: onay kutusu, çarpan (1 = nötr), renk (beyaz = nötr). Alt+tık yalnız o ışığı bırakır; render
  sürerken ve bittikten sonra çalışır ([V-Ray](https://documentation.chaos.com/space/VMAX/113578216/LightMix),
  [Corona](https://documentation.chaos.com/space/CRMAX/124625913/LightMix)).
- "Sahneye aktar" değerleri gerçek ışıklara yazar. Kılavuz, kısık ışığı çok açmanın gürültüyü de
  büyüttüğünü söyler; çaresi sahneye aktarıp yeniden render almaktır.
- Bellek: Corona rehberine göre 4K'da yaklaşık 30 ışık belleği doldurabilir
  ([rehber](https://blog.chaos.com/corona-lightmix-guide)). Bu yüzden bizde de isteğe bağlı olmalı.

### Geçmiş ve karşılaştırma

- V-Ray: dikey (W), yatay (Q) ve dörtlü (E) bölme; not, arama, disk sınırı
  ([VFB ayarları](https://documentation.chaos.com/space/VMAX/113587146/VFB+Settings)).
- Bir kullanıcının V-Ray şikâyeti: geçmişin kurulumu ayarlarda gömülü, katman sırası "tahmin oyunu"
  ([forum](https://forums.chaos.com/t/new-vfb-ui-feedback/106233)).

### Çekimler ve stiller

- Lumion: Ctrl+1…0 çekimi kaydeder, Shift+1…0 geri çağırır
  ([kısayollar](https://support.lumion.com/hc/en-us/articles/12614115846428-What-are-the-keyboard-shortcuts-in-Lumion-2024-and-newer)).
- Twinmotion: küçük resmin üstünde "Yenile" ve "…" belirir
  ([docks](https://dev.epicgames.com/documentation/twinmotion/the-docks-in-twinmotion)).
- KeyShot: değişen kamera "(unsaved)" olarak işaretlenir
  ([kamera listesi](https://manuals.keyshot.com/kss2026/en-us/manual/camera-list.html)).
- KeyShot görüntü stilleri renderdan sonra uygulanır, render süresi istemez
  ([image styles](https://manuals.keyshot.com/kss2026/en-us/manual/image-styles.html)).
- Lumion'da özel stilin üstüne yazılamıyor
  ([custom styles](https://support.lumion.com/knowledge-base/custom-styles-in-lumion-2026)): geçilebilecek bir zayıflık.

### Kalite ayarı

- V-Ray SketchUp: altı kademe, gürültü sınırı 0.1 → 0.005; elle değişiklik "Custom" yapar
  ([kalite](https://documentation.chaos.com/space/VSKETCHUP/109790339)).
- Lumion ışın izleme: Fast 16, Balanced 64, High 256, Extreme 512 örnek
  ([RT effect](https://support.lumion.com/hc/en-us/articles/7442305609628-How-do-you-use-the-Ray-Tracing-Effect)).

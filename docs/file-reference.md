# Dosya başvurusu

Her kaynak dosyanın başındaki açıklama yorumundan üretildi (`scripts/gen_file_reference.sh`).
Ayrıntı için dosyanın kendisine bakın.

### `src/app/animation.cpp`

animation.cpp — Kamera animasyonu: zaman çizelgesi, oynatma ve kare dizisi render'ı.

Zaman çizelgesi viewport'un altında yüzen bir şerittir (Marmoset/D5 gibi): iz seçimi,
oynat/duraklat, döngü, anahtar ekle/sil, kayıtlı kameralardan tur oluşturma ve animasyonu
render etme. Şeritte sürüklemek zamanı değiştirir ve kamerayı o ana getirir; oynatırken
viewport etkileşimli modda (düşük çözünürlük + anlık gürültü giderme) izler, durunca temizlenir.
Render, her kare için Final modlu bir RenderSession ile PNG dizisi yazar (turntable ile aynı yol).

### `src/app/app_state.h`

app_state.h — Uygulamanın tüm durumu: belge (sahne, ışıklar, ortam), görünüm
(kamera, render ayarları), seçim, kütüphaneler ve arayüz bayrakları.

"Belge" kaydedilen ve geri alınabilen kısımdır (DocSnapshot). Görünüm ve arayüz
durumu geri al geçmişine girmez (kamera hariç tutulur: KeyShot'ta da kamera
hareketi geri alınmaz, kamera kayıtları ayrıdır).

### `src/app/application.cpp`

application.cpp — Pencere/ImGui kurulumu, ana döngü, kısayollar, sürükle-bırak,
kütüphane taraması ve otomatik ekran görüntüsü modu.

### `src/app/application.h`

application.h — Masaüstü uygulamasının ana sınıfı.

Uygulama tek bir sınıf, ama kodu sorumluluklarına göre birkaç dosyaya bölünmüş:
  application.cpp   pencere, ImGui, ana döngü, kısayollar, ekran görüntüsü
  scene_ops.cpp     belge işlemleri: içe aktarma, malzeme/ortam/stüdyo uygulama,
                    ışıklar, seçim, geri al, sahne derleme, proje kaydet/aç
  final_render.cpp  son render ve turntable (arka plan iş parçacığı)
  ui_*.cpp          paneller: menü, kütüphane, viewport, sahne, özellikler, render
Hepsi aynı AppState'i paylaşır; paneller yalnız UI thread'inde çalışır.

### `src/app/explode.cpp`

explode.cpp — Patlatılmış görünüm: Özellikler → Nesne bölümü ve patlatma animasyonu render'ı.

Hesap scene/explode.*'dadır; burada hedef montaj seçimi, geri al, kaydırıcılar ve kare dizisi var.
Animasyon render'ı sahnenin (malzemeler dahil) özel bir kopyasıyla kendi iş parçacığında çalışır:
her karede kopyadaki patlatma miktarı değişir ve render sahnesi yeniden kurulur. Kullanıcı render
sürerken sahneyi düzenlese bile kareler etkilenmez.

### `src/app/file_drag.cpp`

file_drag.cpp — OLE IDropTarget: yolları okur, konumu pencere pikseline çevirir, sürüklenen simgeyi sistemin
kendi yardımcısına (IDropTargetHelper) çizdirir.

### `src/app/file_drag.h`

file_drag.h — Gezgin'den pencereye sürüklenen dosyalar. GLFW yalnız bırakma anını bildirir; burada sürükleme
boyunca imlecin yeri ve dosyalar da gelir, böylece dosya nereye düşecekse orası önceden yanar.
Windows'ta OLE sürükle-bırak hedefidir. Kurulamazsa (öteki sistemler, yönetici olarak açılmış uygulama: Windows
normal programdan gelen OLE sürüklemesini ona iletmez) attach() false döner ve GLFW'nin bırakma olayı kalır.

### `src/app/file_watcher.cpp`

file_watcher.cpp — Sahnedeki içe aktarılmış model dosyaları için mtime yoklayıcısı (F4.34).
Bkz. file_watcher.h.

### `src/app/file_watcher.h`

file_watcher.h — Sahnedeki içe aktarılmış model dosyalarının değişiklik izlemesi (F4.34).
Harici OS izleyici bağımlılığı olmadan std::filesystem::last_write_time yoklamasıyla
çalışır; değişiklik algılanınca (bir kez bildirilip yeni zaman damgası kaydedilerek)
uygulamanın reimportSource() çağrısını tetikler.

### `src/app/final_render.cpp`

final_render.cpp — Dosyaya son render ve turntable (360° kare dizisi).

Son render, viewport'tan bağımsız bir iş parçacığında, malzemeleri kopyalanmış
(izole) bir sahneyle çalışır: kullanıcı render sürerken düzenleme yapsa bile
çıktı etkilenmez. Viewport bu sırada duraklatılır ki tüm çekirdekler render'a
gitsin. Örnek sayısı ya da süre sınırına ulaşınca OIDN (yüksek kalite) ile
gürültü giderilir ve seçilen biçimde kaydedilir. Render, CLI ile aynı yoldan geçer:
seçilen RenderDevice üzerinde Final modlu bir RenderSession.

### `src/app/gl_texture.h`

gl_texture.h — Sahipli OpenGL dokusu: son sahibi bırakınca silinir. Yalnız UI thread'inde kullanılır.

### `src/app/graph_worker.cpp`

graph_worker.cpp — Düğüm grafiğinin iki aşamalı hesabı.

### `src/app/graph_worker.h`

graph_worker.h — Atölyedeki düğüm grafiğinin arka plan hesabı: her değişiklikte önce hızlı taslak ve düğüm
küçük resimleri, kullanıcı durunca da tam kaliteli önizleme dokuları. UI iş parçacığı sonucu her karede yoklar.

### `src/app/labels.cpp`

labels.cpp — Etiketler (logo, ürün etiketi): ekleme, modelde tıklayarak yerleştirme, Malzeme
sekmesindeki düzenleyici ve görüntü bırakınca sorulan menü. Bkz. materials/label.h.

Etiket malzemeye aittir ve parçanın nesne uzayında saklanır. Yerleştirme, tıklanan noktayı ve
yüzey normalini parçanın dünya dönüşümünün tersiyle yerel uzaya çevirir; görüntünün üstü kameranın
yukarısına bakar (kullanıcı gördüğü gibi yapıştırır).

### `src/app/live_link.cpp`

live_link.cpp — Yerel TCP sunucusu (Winsock / POSIX soketleri) ve istek doğrulama.

### `src/app/live_link.h`

live_link.h — Canlı bağlantı: 3ds Max, Maya ve Blender'dan tek tıkla gönderme.

DCC betikleri (integrations/) sahneyi FBX olarak dışa aktarır ve dosya yolunu bu sunucuya
gönderir; uygulama içe aktarır. Aynı kaynaktan aynı ad yeniden gelirse model yerinde güncellenir
(kullanıcının atadığı malzemeler ve taşıma korunur), KeyShot LiveLinking gibi.

Protokol (satır tabanlı JSON, bağlantı başına bir istek):
  istemci → {"token": "...", "cmd": "import", "path": "C:/.../sahne.fbx",
             "source": "3dsmax", "name": "Araba", "replace": true}\n
  sunucu  → {"ok": true}\n   ya da   {"ok": false, "error": "..."}\n
  "cmd": "ping" → {"ok": true, "app": "PhotonEngine", "version": "..."}

Güvenlik:
  - yalnız 127.0.0.1 dinlenir (ağdan erişilemez; Windows güvenlik duvarı uyarısı da çıkmaz);
  - her açılışta rastgele 128 bit jeton üretilir ve kullanıcı veri klasöründeki livelink.json'a
    (yalnız sahibi okuyabilir) port ile birlikte yazılır; DCC betikleri aynı kullanıcı olarak
    çalıştığı için okur, başka kullanıcılar okuyamaz. Jeton sabit sürede karşılaştırılır;
  - ilk satır JSON değilse bağlantı kapatılır: tarayıcıdan localhost'a gönderilen HTTP istekleri
    ("POST / HTTP/1.1") hiçbir şey yaptıramaz;
  - yalnız var olan, desteklenen uzantılı dosyalar kabul edilir; istek boyutu 64 KB ile sınırlı.

### `src/app/looks.cpp`

looks.cpp — Varyasyonlar (renk seçenekleri, model setleri) ve toplu render. Bkz. scene/look.h.

Varyasyon, sahnenin kaydedilmiş bir hâlidir (renk seçeneği, model seti); Özellikler → Varyasyonlar
sekmesinden kaydedilir, tıklanınca uygulanır (geri alınabilir). Toplu render her varyasyonu sırayla
(istenirse her çekimle, bkz. ui_shots.cpp) ayrı dosyaya yazar: varyasyon yalnız render sahnesi kurulurken (startFinalRender'ın ilk adımı, UI
thread'inde) geçici olarak uygulanır ve hemen birebir geri alınır; kullanıcının sahnesi render
boyunca değişmez.

### `src/app/main_app.cpp`

main_app.cpp — photon_app giriş noktası: komut satırı seçenekleri ve hata kutusu.

  photon_app [dosya.photon | model.obj]
  photon_app --scene showcase|sample|cornell|empty
  photon_app --screenshot cikti.png [--spp 16] [--size 1600x940] [--ui render] [--theme dark|light]
--screenshot: arayüzü çizer, viewport en az --spp örneğe ulaşınca pencerenin
ekran görüntüsünü alır ve çıkar (otomatik görsel kontrol için).
  photon_app --bake-thumbs assets/thumbs
Uygulamayla gelen malzeme kürelerini yeniden üretir (malzeme ya da motor değiştiğinde).

### `src/app/material_preview.cpp`

material_preview.cpp — Önizleme stüdyosu, önizleme nesneleri ve adım adım render.

### `src/app/material_preview.h`

material_preview.h — Malzeme önizlemesi: kütüphane kartlarının ve malzeme atölyesinin ortak stüdyosu ve
atölyedeki büyük, adım adım netleşen önizleme.

### `src/app/material_templates.cpp`

material_templates.cpp — Malzeme şablonları penceresi (KeyShot "Material Templates"): kural düzenleyici,
canlı eşleşme önizlemesi, sahneye / seçime uygulama ve içe aktarırken otomatik uygulama.
Eşleştirme ve uygulama scene/material_template.* içinde (testler oradan).

Hazır şablonlar assets/material_templates'ten gelir ve değiştirilmez ("Çoğalt" ile kullanıcıya kopyalanır);
kullanıcı şablonları <kullanıcı klasörü>/material_templates/<id>.json, düzenledikçe kaydedilir.

### `src/app/raster_view.cpp`

raster_view.cpp — GPU görüntü modlarının OpenGL 3.3 çizimi.

Windows'un opengl32.dll'i yalnız OpenGL 1.1 işlevlerini dışa verir; VAO, shader,
FBO gibi 3.x işlevleri sürücüden adresleriyle istenir (glfwGetProcAddress). Gereken
~40 işlev aşağıdaki listeden işaretçi olarak yüklenir; biri eksikse modlar kapanır
ve viewport ışın izlenmiş görüntüyle çalışmaya devam eder.

Çizim sırası (tam modlar):
  1. Arka plan rengiyle temizle.
  2. Yüzeyler: Katı → aydınlatılmış renk, Normaller → normal rengi, Tel kafes →
     zemine yakın koyu renk (yalnız arkadaki çizgileri gizlemek için). Yüzeyler
     derinlikte biraz geri itilir (polygon offset) ki aynı üçgenin kenar çizgisi
     kendi yüzeyiyle "z-fighting" yapmadan önde kalsın.
  3. Tel kafes modunda kenarlar (glPolygonMode GL_LINE).
  4. Zemin ızgarası: derinlik testli (nesneler önünü kapatır), yazmasız, uzakta söner.
Bindirme (overlay): şeffaf zemin, yüzeyler yalnız derinliğe yazılır (renk maskesi
kapalı), sonra görünür kenarlar. Çıktı ışın izlenmiş görüntünün üstüne konur.

Gerçek zamanlı mod (renderRealtime):
  1. Gölge haritası: ana ışığın gözünden derinlik (2048², eğim ofsetli).
  2. Arka plan: ortam haritası (ya da düz renk), tam ekran üçgen.
  3. Opak yüzeyler: forward PBR; her piksel ton eşlenip sRGB yazılır (MSAA çözümü sonrası
     kenarlar ekran uzayında yumuşar).
  4. Zemin: aynı gölgelendirici + temas gölgesi; gölge yakalayıcıda yalnız karartma.
  5. Cam: arkadan öne sıralı, iki geçiş — çarpımsal geçirgenlik (renkli cam), sonra Fresnel
     ağırlıklı yansıma (harmanlama; ekran değerlerini toplamak sRGB'de sütümsü sonuç verirdi).
     Kırılma yok. Camlar ayrı bir derinlik atlasına da yazılır: gölgeleri kısmidir (ışın
     izleyicide ışığın bir kısmı geçer, kostik olur; opak gölge fazla, hiç gölge az olurdu).

### `src/app/raster_view.h`

raster_view.h — Viewport'un GPU (OpenGL 3.3) görüntü modları: Gerçek zamanlı (PBR), Katı,
Tel kafes, Normaller ve ışın izlenmiş görüntünün üstüne bindirilen tel kafes.

Işın izleyici ürünün "son" görüntüsünü verir ama büyük modelde yavaştır; bu modlar
geometriyi her karede rasterleştirerek modelleme/yerleştirme sırasında anında
geri bildirim verir (KeyShot'ın "geometri görünümü", Blender'ın "solid" modu).
Çıktı ekran dışı bir dokuya (FBO, 4× MSAA) çizilir; viewport onu resim olarak koyar.

Gerçek zamanlı mod oyun motoru gibi çalışır (forward PBR, saniyede onlarca kare): GGX
metal/pürüzlülük, aynı ışıklar (Kelvin, IES hariç koni), tek gölge haritalı ana ışık (PCF),
ortamdan SH9 difüz + mip zincirinden parlak yansıma, zemin ve temas gölgesi, dokular, cam.
Girdiler ışın izleyiciyle aynı kaynaktan hazırlanır (scene/realtime_scene.h).

### `src/app/render_controller.cpp`

render_controller.cpp — Viewport render thread'inin döngüsü ve yayınlama mantığı.

### `src/app/render_controller.h`

render_controller.h — Viewport'un arka planda sürekli çalışan ilerlemeli renderer'ı.

UI thread'i hiçbir zaman bir render pass'ini beklemez. Akış:
  1. UI sahneyi derler ve setScene() ile değişmez bir Scene (shared_ptr) verir.
     Render thread'i eski sahneyi pass bitene kadar tutar; bellek güvenli kalır.
  2. Kamera ya da ayar değişince restart(): birikim sıfırlanır.
  3. Kullanıcı sürüklerken "etkileşimli" mod: görüntü 1/2–1/8 çözünürlükte
     render edilir (çözünürlük merdiveni) ve her kare OIDN ile temizlenir.
     200 ms hareketsizlikten sonra tam çözünürlüğe geçilir.
  4. Her pass sonunda HDR görüntü çözülür, gerekirse gürültüsü giderilir, ton
     eşlenir ve RGBA8 olarak yayınlanır; UI yalnız kısa bir kilitle alır.
Malzeme gibi yerinde değiştirilen nesneler için lockScene()/edit(): mevcut
pass iptal edilir ve thread boşa çıkana kadar (en fazla bir satır) beklenir.

Render, seçilen RenderDevice üzerinde Etkileşimli modlu bir RenderSession ile yapılır
(son render ve CLI ile aynı çekirdek ve aynı cihaz katmanı). Sahne cihaza yalnız
değiştiğinde yüklenir (sürüm sayacı): kamera hareketi bir GPU cihazında yeniden yükleme
gerektirmez.

### `src/app/render_history.cpp`

render_history.cpp — Geçmiş dosyalarının yazılması, listelenmesi ve silinmesi.

### `src/app/render_history.h`

render_history.h — Görüntü geçmişinin diskteki hâli (kullanıcı klasörü / history).

Her görüntü üç dosyadır: <kimlik>.png (tam), <kimlik>_t.png (kart için küçük) ve <kimlik>.json (ad,
bilgi, kamera, proje). JSON en son yazılır: yarım kalan bir kayıt listede görünmez. Sınıf GL ya da
ImGui bilmez; çağrıları arka planda yapılabilir.

### `src/app/scene_ops.cpp`

scene_ops.cpp — Belge üzerindeki tüm işlemler: sahne derleme, geri al/yinele,
seçim, model içe aktarma, malzeme/ortam/stüdyo uygulama, ışıklar, kamera,
proje kaydetme/açma ve viewport görüntüsünü dışa aktarma.

### `src/app/showcase.cpp`

showcase.cpp — İlk açılışta gelen ürün sahnesi: parfüm, serum ve krem, kemerli bir stüdyo fonunda.
Ölçüler gerçektir (şişe 118 mm), parçalar ayrı ayrı seçilip malzeme alabilir. Modeller
scripts/gen_product_models.py, baskılar scripts/gen_product_labels.ps1 ile üretilir.

### `src/app/smoke.cpp`

smoke.cpp — Etkileşim duman testleri (--screenshot … --ui <ad>): arayüzü kullanıcının yaptığı yoldan,
ImGui'ye verilen gerçek fare ve tuş olaylarıyla dener; sonucu stdout'a "SMOKE <ad> OK/FAIL" yazar.
Ekran görüntüsü adımlar bitince alınır. Olaylar GLFW arka ucundan SONRA verilir (aynı karede
sonuncu geçerlidir).

### `src/app/splash.cpp`

splash.cpp — Açılış ekranı: ana pencere önce küçük ve başlıksız açılır, yükleme adımları gerçek işleri
gösterir, ilk görüntü gelince aynı pencere çalışma alanına büyür ve arayüz üstüne belirir.

### `src/app/thumbnails.cpp`

thumbnails.cpp — Küçük resimlerin arka planda render edilmesi ve GL'ye yüklenmesi.

### `src/app/thumbnails.h`

thumbnails.h — Kütüphane küçük resimleri: malzeme küreleri ve HDRI önizlemeleri.

Malzeme küçük resimleri motorun kendisiyle (path tracer + OIDN) bir stüdyo
ortamında render edilir; kütüphanede görünen küre son render'la birebir aynı
fiziği kullanır. İş arka plan thread'inde yapılır, sonuçlar diske (kullanıcı
önbellek klasörü) yazılır: ikinci açılışta anında yüklenir. OpenGL dokuları
yalnız UI thread'inde (uploadReady) oluşturulur.

### `src/app/ui_arrange.cpp`

ui_arrange.cpp — Sahneye yerleştirme araçları: seçilince viewport'un altında çıkan etiketli hızlı
çubuk (zemine oturt, hizala, dizi, ölçü, doku ...), Dizi penceresi, ölçü çizgileri, ok tuşlarıyla
kaydırma, malzeme damlalığı ve kütüphaneden sürüklerken yerin önizlemesi. Hesaplar scene/arrange.h.

### `src/app/ui_command_palette.cpp`

ui_command_palette.cpp — Ctrl+K: tek kutudan komut, malzeme, ortam, stüdyo ve sahnedeki nesne araması
(Türkçe harfler ve yazım farkları önemsenmez). Boşken son kullanılanlar ve sık işler üstte durur.

### `src/app/ui_common.cpp`

ui_common.cpp — Panel başlığı, küçük resim kartı ve TRS ayrıştırma/birleştirme.

### `src/app/ui_common.h`

ui_common.h — Panellerin paylaştığı küçük yardımcılar: küçük
resim kartı, dönüşümü konum/dönüş/ölçeğe ayırma ve geri birleştirme.

### `src/app/ui_histogram.cpp`

ui_histogram.cpp — Viewport'un sağ üstünde histogram kartı ve kırpılma göstergesi.

Değerler ekranda görülen (ton eşlenmiş) görüntünündür: pozlama ya da ton eğrisi değişince kart da
değişir. Hesap render iş parçacığında, kareyle birlikte yapılır (render_controller.cpp).

### `src/app/ui_home.cpp`

ui_home.cpp — Başlangıç ekranı (yeni iş, örnek sahneler, son kullanılanlar) ve Hakkında penceresi.

### `src/app/ui_import.cpp`

ui_import.cpp — İçe aktarma penceresi: bırakılan ya da seçilen model dosyaları için birim,
yukarı eksen, Alembic karesi ve CAD üçgenleme kalitesi. KeyShot'un "Import" penceresine karşılık gelir; ayarlar
hatırlanır ve "bir daha sorma" ile pencere atlanabilir (Dosya menüsünden geri açılır).

### `src/app/ui_layout.cpp`

ui_layout.cpp — Ana pencere düzeni: menü çubuğu, panel yerleşimi (docking),
alt durum çubuğu ve kısayollar/hakkında pencereleri.

### `src/app/ui_library.cpp`

ui_library.cpp — Sol panel: malzeme, ortam (HDRI), stüdyo, model ve doku kütüphaneleri.

Her öğe sürüklenebilir (ImGui drag & drop yükü olarak kimliğini taşır) ve
viewport'a ya da sahne ağacına bırakılabilir. Malzemeler çift tıkla seçili
parçaya uygulanır.

### `src/app/ui_light_mix.cpp`

ui_light_mix.cpp — Işıklar sekmesindeki "Işık karışımı": her ışığın şiddeti ve rengi render sürerken,
birikim sıfırlanmadan ayarlanır (Corona ve V-Ray'in LightMix'i). Hesap scene/light_mix.h ve
RenderController::setLightMix'te; burada yalnız satırlar ve düğmeler var.

### `src/app/ui_material.cpp`

ui_material.cpp — Malzeme düzenleyici: Özellikler → Malzeme sekmesi ve malzeme atölyesi aynı düzenleyiciyi
kullanır. Her ayarın yanında doku düğmesi durur; doku bağlanınca altında kanal, tersi ve aralık açılır.
İki PBR iş akışı da vardır: Metal/Pürüzlülük ve Specular/Parlaklık.

### `src/app/ui_material_graph.cpp`

ui_material_graph.cpp — Malzeme atölyesinin düğüm görünümü: tuval (kaydırma, yakınlaştırma, bağ çekme, seçim),
düğüm ekleme menüsü ve seçili düğümün ayarları. Grafik her değişiklikte arka planda hesaplanır (graph_worker);
tuval hesabı hiç beklemez.

### `src/app/ui_material_maps.cpp`

ui_material_maps.cpp — Kullanıcının kendi haritaları: büyük küçük resimli yuva satırları, Gezgin'den bırakılan
dosyaların doğru yuvaya gitmesi, haritalardan yeni malzeme ve adından tanınmayan haritayı sorma.

### `src/app/ui_material_studio.cpp`

ui_material_studio.cpp — Kullanıcının kendi malzemeleri: "Malzeme atölyesi" (başlangıç ekranı, önizleme nesnesi),
birden çok doku setinden malzeme kuran pencere ve kütüphanedeki "Benim malzemelerim"in kaydetme, silme, taşıma işlemleri.

### `src/app/ui_properties.cpp`

ui_properties.cpp — Sağ alt panel: seçime ve sahneye ait tüm ayarlar.

Sekmeler: Nesne (dönüşüm), Malzeme, Ortam (HDRI, arka plan, zemin), Işıklar,
Kamera (lens, alan derinliği) ve Görüntü (ton eşleme, pozlama, önizleme).

Düzenleme kuralları:
  * Malzeme parametreleri render thread'inin okuduğu nesnede YERİNDE değişir:
    editLive() mevcut pass'i iptal edip sahne kilidini alır (bkz. RenderController).
  * Işık/ortam/dönüşüm değişiklikleri belgeyi değiştirir; sahne yeniden derlenir.
  * Geri al: sürekli düzenlemeler (kaydırıcı sürükleme) tek adımda birleşir.

### `src/app/ui_region.cpp`

ui_region.cpp — Bölge render: viewport'ta dikdörtgen çizme, taşıma, boyutlandırma.

Bölge açıkken örnekler yalnız dikdörtgenin içinde birikir; dışarıda hızlı bir taslak (ya da bölge
çizilmeden önceki görüntü) kalır. Aynı dikdörtgen son render'da da kullanılabilir (ui_render.cpp).

### `src/app/ui_render.cpp`

ui_render.cpp — "Render" penceresi: çıktı çözünürlüğü, kalite, biçim, dosya yolu,
canlı ilerleme önizlemesi, turntable kare dizisi; paketi başka bilgisayarda render etme yardımı.

### `src/app/ui_scene.cpp`

ui_scene.cpp — Sağ üst panel: sahne ağacı (modeller, gruplar, parçalar), ışıklar
ve ortam/zemin girdileri.

Etkileşimler:
  tık / Ctrl+tık / Shift+tık   tek seçim / seçime ekle-çıkar / aralık seç
  ↑ ↓ (Shift ile)              satırlar arasında gezin (aralığı genişlet)
  sürükle-bırak                gruba taşı (gruba bırak), yanına taşı (parçaya bırak),
                               en üst seviyeye taşı (listenin altındaki alana bırak)
  çift tık / F2                yeniden adlandır (Enter ya da başka yere tıklamak kaydeder, Esc iptal)
  göz ikonu                    görünürlük; gizli bir grubun çocukları soluk yazılır
  arama kutusu                 ada göre süz (Türkçe harflerde büyük/küçük ayrımı yok)
Ağacı değiştiren işlemler (sil, taşı, grupla…) çizim sırasında değil, ağaç
çizildikten SONRA uygulanır: dolaşılan çocuk listesi çizim ortasında değişirse
yineleyiciler geçersiz kalırdı.

### `src/app/ui_shots.cpp`

ui_shots.cpp — Çekim şeridi, görüntü geçmişi ve A/B karşılaştırma.

Çekim = kayıtlı kamera + küçük resim (Lumion ve Twinmotion'ın çekim şeridi, KeyShot'ın kamera listesi).
Küçük resimler gerçek zamanlı GPU görünümüyle, çıktının en-boy oranında çizilir: sahne değişince
kendiliğinden tazelenir, render'ı bekletmez. Geçmiş, saklanan viewport görüntülerini ve biten son
render'ları tutar ve kullanıcı klasörüne yazar (render_history.h): program kapanıp açılınca durur. Seçilen
görüntü canlı görüntüyle ya da bir başkasıyla sürüklenen bir çizgiyle, istenirse dördü birden kesişen iki
çizgiyle karşılaştırılır (Corona ve V-Ray'in kare penceresi gibi).

### `src/app/ui_styles.cpp`

ui_styles.cpp — Görüntü sekmesinin başındaki stil ızgarası: her stil, kullanıcının KENDİ görüntüsünün
küçültülmüşüne uygulanmış olarak gösterilir; tıklayınca ton eğrisi ve görüntüleyici ayarları değişir,
render sürer. Stil tanımları scene/image_styles.h'de.

### `src/app/ui_viewcube.cpp`

ui_viewcube.cpp — Yön küpü (viewport'un sağ alt köşesi).

Küpün görünen yüzleri 3×3 hücreye bölünür: orta hücre yüzün kendisi, kenar hücreleri iki yüzün arası,
köşe hücreleri üç yüzün arasıdır (toplam 26 yön). Tıklanan yöne kamera hedefin çevresinde yumuşakça
döner, uzaklık ve kadraj değişmez. Küpü sürüklemek sahneyi döndürür (CAD programlarındaki gibi).

### `src/app/ui_viewport.cpp`

ui_viewport.cpp — Ortadaki render görünümü.

İçerik: path-traced görüntü (şeffaf modda dama deseni üstünde), fare ile
kamera kontrolü (orbit/pan/zoom), tıklayarak seçme, çift tıkla pivot,
seçili parçanın 3B sınır kutusu, ImGuizmo ile taşı/döndür/ölçekle, sağ altta
yön küpü, üstte araç çubuğu ve bilgi rozeti (HUD), boş sahnede karşılama
kartı, kütüphaneden sürükle-bırak hedefi.

### `src/app/uv_editor.cpp`

uv_editor.cpp — Dokuyu parçaya yerleştirme: UV penceresi (açılım + üstünde kayan doku), Özellikler'deki
"Yerleşim" kontrolleri, viewport'ta dokuyu elle sürükleme (D) ve UV'siz parçaya UV üretme.
Açılım (tel) sabittir, hareket eden dokudur: kullanıcı görüntüyü parçanın üstüne oturtur.
Bütün yollar aynı iki şeyi değiştirir: malzemenin TexturePlacement'ı ve düğümün UvProjection'ı.

### `src/app/viewport_math.h`

viewport_math.h — Viewport'un kamera matrisleri ve dünya → ekran izdüşümü (çizilen bindirmeler,
tutamaçlar ve yerleştirme araçları aynı işlevleri kullanır).

### `src/app/window_frame.cpp`

window_frame.cpp — Win32 pencere yordamı: yalnız üst kenardaki başlık istemci alanına katılır; yan ve alt
kenarlıklar sistemde kaldığı için boyutlandırma, gölge ve Snap davranışı değişmez.

### `src/app/window_frame.h`

window_frame.h — Uygulamanın kendi pencere çerçevesi: Windows başlığı kaldırılır, yerine üst çubuğumuz
(logo, menüler, belge adı, küçült / büyüt / kapat) çizilir. Pencere yine gerçek bir Windows penceresidir:
kenara yapıştırma, Snap düzenleri, çift tıkla büyütme, gölge ve boyutlandırma sistemden gelir.
Windows dışındaki sistemlerde attach() false döner ve yerel başlık kalır.

### `src/camera/camera.h`

camera.h — Soyut kamera arayüzü: ekran koordinatı (u, v) → dünya uzayında birincil ışın.
Hareket bulanıklığı (Motion Blur) için enstantane sonu pozu (setShutterEnd) ve GPU/ışın konisi
(Ray Cone) parametre tanımları (describeGpu, pixelConeSpread, pixelConeWidth) de buradadır.

### `src/camera/crop_camera.h`

crop_camera.h — Kadraj penceresi: tam karenin bir dikdörtgenini tek başına çizen kamera.

Bölge render'ı motorun hiçbir yerini değiştirmeden sağlar: cihazlar (CPU, GPU, hibrit), AOV'ler,
geçişler ve gürültü giderme küçük bir kare görür. Bölgenin (x, y) pikseli, tam karenin
(rect.x + x, rect.y + y) pikseliyle aynı ışınları gönderir (ışın konisi ve filtre boyu dahil).

### `src/camera/orthographic_camera.cpp`

orthographic_camera.cpp — Ortografik kamera: tüm ışınlar paralel, kökenleri değişir.
Perspektif bozulma yoktur (uzak nesne küçülmez); teknik/ürün çizimleri için uygundur.

### `src/camera/orthographic_camera.h`

orthographic_camera.h — Ortografik (paralel ışınlı) kamera ve odak uzunluğu ↔ görüş açısı
dönüşümleri (35 mm tam kare sensör varsayımıyla).

### `src/camera/perspective_camera.cpp`

perspective_camera.cpp — İğne deliği (pinhole) kamera: tüm ışınlar tek bir noktadan çıkar.
Her şey keskin odaktadır (alan derinliği yok). Ekran → ışın eşlemesi "sanal görüntü
düzlemi" ile yapılır (Shirley, "Ray Tracing in One Weekend" kamera kurgusu).

### `src/camera/perspective_camera.h`

perspective_camera.h — İdeal iğne deliği perspektif kamera (alan derinliği yok).
Açıklık > 0 ise renderer bunun yerine ThinLensCamera kullanır.

### `src/camera/render_region.h`

render_region.h — Bölge render'ın dikdörtgeni.

Kamera dikey görüş açısını korur: ekran ile son render'ın en-boy oranı farklı olsa da yükseklikleri
ortaktır. Bu yüzden bölge, yüksekliği 1 olan bir düzlemde saklanır: x merkezden sağa (birim: kare
yüksekliği), y üstten aşağı. Ekranda çizilen bölge çıktıda aynı nesneleri gösterir.

### `src/camera/thin_lens_camera.cpp`

thin_lens_camera.cpp — İnce mercek kamera: sonlu açıklık → alan derinliği (DoF, bokeh).
İnce mercek modelinde odak düzlemindeki bir nokta, merceğin neresinden geçerse geçsin
aynı sensör noktasına düşer. Bu yüzden: (1) odak düzleminde hedef noktayı bul,
(2) mercek diskinde rastgele bir nokta seç, (3) ışını mercek noktasından hedefe yolla.
Odak düzlemindeki nesneler keskin, ondan uzaklaştıkça bulanık çıkar (PBRT 4. baskı, 5.2.3).

### `src/camera/thin_lens_camera.h`

thin_lens_camera.h — İnce mercek yaklaşımıyla alan derinliği (DoF) olan perspektif kamera.
apertureRadius = mercek açıklığının yarıçapı (büyüdükçe bulanıklık artar),
focusDistance = keskin görünen düzlemin kameraya uzaklığı.

### `src/core/color/color_management.cpp`

color_management.cpp — OCIO görünümleri, 3B LUT ve doku renk uzayı dönüşümü.

### `src/core/color/color_management.h`

color_management.h — OpenColorIO (OCIO) ile renk yönetimi: ACES 2 görünüm dönüşümü, stüdyo
yapılandırmalarından ekran/görünüm/look seçimi ve dokuların renk uzaylarının çalışma uzayına
çevrilmesi.

Motor doğrusal Rec.709 (sRGB ana renkleri, D65) ile render eder. Ekrana giden yol iki türlüdür:
  - Yerleşik eğriler (AgX, PBR Nötr, Filmic, ...): tone_mapping.cpp, OCIO gerekmez.
  - OCIO görünümleri: ToneMapOperator::ACES2 (OCIO'nun yerleşik ACES 2.1 yapılandırması, sRGB
    ekran, "ACES 2.0 - SDR 100 nits (Rec.709)") ve ToneMapOperator::Ocio (kullanıcının seçtiği
    yapılandırma + ekran + görünüm + look; setOcioView).
Viewport ve küçük resimler piksel başına hızlı yolu (OCIO'dan pişirilmiş 97³ 3B LUT, log2 biçimli
eksen, dört yüzlü aradeğerleme) kullanır; dosyaya kayıt OCIO'nun kendisini (displayViewExact):
ACES 2'nin gamut sıkıştırması çok doygun renklerde LUT'la birebir yakalanamaz.

OCIO bu derlemede yoksa (PHOTON_HAS_OCIO tanımsız) OCIO görünümleri yaklaşık ACES eğrisine döner
ve doku renk uzayı dönüşümü yapılmaz (çağıranın sRGB/doğrusal sezgisi kalır).

### `src/core/color/spectral.cpp`

spectral.cpp — CIE renk eşleme fonksiyonları, 4 kanallı hero dalga boyu örneklemesi,
Jakob & Hanika 2019 sigmoid-polinom RGB → Spektrum yükseltmesi, Planck kara cisim ve
ölçülmüş metal (n, k) eğrileri.

### `src/core/color/spectral.h`

spectral.h — Tam spektral render (4 kanallı hero dalga boyu örneklemesi) ve dalga boyu ↔ RGB köprüsü.

İki kip desteklenir:
 1) Tek dalga boylu dispersiyon (RGB yol izleyicide elmas/prizma): wavelengthToRGB, sampleWavelength, cauchyIor.
 2) 4 kanallı hero dalga boyu spektral taşıma (Wilkie et al. 2014 / PBRT-v4):
    - SampledWavelengths & SampledSpectrum (4 eşzamanlı dalga boyu, tabakalı döndürmeli örnekleme)
    - Jakob & Hanika 2019 sigmoid-polinom RGB → Spektrum yükseltmesi (enerji korunumlu albedo ve
      sınırsız ışık kaynağı yükseltmesi; gri eksende tam sabit spektrum → kusursuz beyaz fırın)
    - Planck kara cisim spektrumu ve ölçülmüş iletken (Au, Ag, Cu, Al, Cr) spektral (n, k) eğrileri

Renk eşleme fonksiyonları: CIE 1931 2°, Wyman–Sloan–Shirley 2013 çok-loblu analitik
yaklaşımı. XYZ → doğrusal sRGB (D65); negatif kısımlar 0'a kırpılır (ağırlık asla negatif olmaz).

### `src/core/color/spectrum.h`

spectrum.h — Color3f: renderer'ın "spektrumu" olarak kullanılan doğrusal RGB üçlüsü.
Gerçek spektral (dalga boyu) render yerine 3 kanallı RGB ile çalışılır; radyans,
albedo ve yol "throughput"u bu türdedir. Çarpım kanal bazlıdır (renk filtresi gibi).

### `src/core/color/transfer.cpp`

transfer.cpp — sRGB aktarım eğrileri (doğrusal ↔ kodlanmış) ve 8-bit nicemleme + titreşim
(dither). PNG'ye yazarken ve ekrana gönderirken doğrusal ışık bu dosyadan geçer.

### `src/core/color/transfer.h`

transfer.h — sRGB aktarım fonksiyonları (encode/decode) ve 8-bit nicemleme + TPDF dither.
Renderer doğrusal ışıkla çalışır; 8-bit dosyalar ve ekran ise algısal olarak düzgün
(gamma benzeri) kodlama bekler. Bu iki dünya arasındaki köprü burasıdır.

### `src/core/image/cryptomatte.cpp`

cryptomatte.cpp — Psyop Cryptomatte 1.2.0: MurmurHash3-32, güvenli float32 dönüşümü,
kapsama sıralı rank çözümleyici ve JSON manifest üreticisi.

### `src/core/image/cryptomatte.h`

cryptomatte.h — Psyop Cryptomatte 1.2.0: MurmurHash3-32 → IEEE-754 float32 kimlik karması,
piksel başına kapsama sıralı (ID, coverage) birikimi ve OpenEXR manifest üstverisi.
Nuke, Blender, Fusion ve After Effects ile birebir uyumlu nesne/malzeme maskeleri üretir.

### `src/core/image/exposure.h`

exposure.h — Fotoğrafik (fiziksel) pozlama: diyafram (f-sayısı), enstantane süresi ve ISO'dan
pozlama değeri (EV). Gerçek kameradaki pozlama üçgeninin karşılığıdır.

Sensöre düşen ışık miktarı H ∝ L · t / N² (L sahne parlaklığı, t enstantane, N f-sayısı), ISO
ise sensörün kazancıdır. Fotoğrafçılar bunu tek sayıda toplar:
    EV100 = log2(N² / t) − log2(ISO / 100)
EV100 bir büyürse görüntü bir durak (yarı yarıya) kararır. Motorun ışık birimleri görelidir
(ışık "gücü" cd/m² değil), bu yüzden mutlak bir kalibrasyon yerine bir referans ayar seçilir:
f/8, 1/125 sn, ISO 100 (EV100 ≈ 13) görüntüyü DEĞİŞTİRMEZ. Diğer ayarlar bu referansa göre
durak olarak parlatır ya da karartır: ISO 200 → +1 EV, 1/250 sn → −1 EV, f/5.6 → +1 EV.

Bu yalnız bir parlaklık çarpanı değildir; aynı üç sayı görüntünün başka özelliklerini de
belirler ve uygulama bunları birlikte sürer: f-sayısı alan derinliğini (mercek açıklığı =
odak uzaklığı / 2N), enstantane süresi hareket bulanıklığının uzunluğunu (shutterFraction).
Pozlama ton eşlemeden önce uygulanan bir çarpandır: render birikimini sıfırlamaz.

### `src/core/image/film.cpp`

film.cpp — Film uygulaması: örnek ekleme (geçersizleri reddederek) ve ortalama çözümleme.

### `src/core/image/film.h`

film.h — Film: örnek biriktirici (fiziksel kameradaki film/sensörün karşılığı).
Her piksel için radyans toplamı ve örnek sayısı tutulur; piksel değeri = toplam / sayı,
yani Monte Carlo tahmincisinin ortalaması. resolve() bu ortalamayı Image'a çevirir.

### `src/core/image/histogram.cpp`

histogram.cpp — Ekran görüntüsünün histogramı.

### `src/core/image/histogram.h`

histogram.h — Ekrandaki (ton eşlenmiş, sRGB) görüntünün parlaklık dağılımı ve kırpılma ölçüsü.

### `src/core/image/image.cpp`

image.cpp — Image uygulaması: Float32 ve 8-bit kompakt LUT depolama, bilineer/trilineer
sarmalı (wrap) örnekleme ve doğrusal ışıkta 2×2 mipmap piramidi.

### `src/core/image/image.h`

image.h — RGB görüntü: dokular, ortam (HDR) haritaları, çözülmüş render ve AOV'ler.
İki depolama biçimi desteklenir:
  - Float32: tam 96-bit float RGB (HDRI, EXR, çözülmüş film, AOV).
  - U8Srgb / U8Linear: 24-bit 8-bit RGB + 256 girişli LUT (~4× RAM tasarrufu; LDR dokular).
İsteğe bağlı mipmap piramidi (buildMipmaps / sampleMip) ışın konisi LOD için doğrusal
ışıkta 2×2 kutu süzgeciyle kurulur.
UDIM setinde (fromUdim) örnekleme karolardan yapılır; görüntünün kendi pikselleri bütün karoların küçük bir
özetidir: küçük resim, UV penceresi ve gerçek zamanlı görünüm onu tek doku gibi kullanır.

### `src/core/image/image_io.cpp`

image_io.cpp — Görüntü dosyası G/Ç uygulaması: stb_image (PNG/JPG/HDR okuma),
stb_image_write (PNG/JPG yazma), tinyexr (EXR okuma/yazma) ve (derlemede varsa) libwebp (WebP
okuma). Bu dosya üç tek-başlık kütüphanenin uygulamasını (IMPLEMENTATION makroları) derleyen tek
yerdir.
Akış (yazma): doğrusal radyans → pozlama (EV) → ton eşleme → sRGB → dither → 8-bit.
Narrow paths are UTF-8 on every platform; on Windows stb converts them to UTF-16.

### `src/core/image/image_io.h`

image_io.h — Görüntü okuma/yazma: PNG/JPG (8-bit, ton eşlenmiş), EXR (half float, doğrusal),
HDR/EXR/LDR yükleme. 8-bit dokular sRGB ya da doğrusal (veri) olarak çözülür.
Kural: renk dokuları sRGB kodludur ve doğrusala çevrilir; normal/pürüzlülük haritaları
"veri"dir, eğri uygulanmaz.

### `src/core/image/imager.cpp`

imager.cpp — Bloom (çok ölçekli Gauss), yıldız parlaması, Bradford beyaz dengesi,
log-kontrast, doygunluk, vinyet ve yanal renk sapması.

### `src/core/image/imager.h`

imager.h — Görüntüleyici (imager): render'ın HDR sonucuna, ton eşlemeden ÖNCE uygulanan
fotoğrafik son işlemler. Octane'nin "Imager"ı ve KeyShot'ın "Image Styles" karşılığı:
  renk sapması → bloom → yıldız parlaması (glare) → beyaz dengesi → kontrast/doygunluk → vinyet
Hepsi doğrusal (scene-linear) değerlerde çalışır; parlak noktalar gerçek HDR değerleriyle
taştığı için bloom ve glare fiziksel bir merceğe benzer davranır. Varsayılanlar etkisizdir.

### `src/core/image/pixel_filter.cpp`

pixel_filter.cpp — Piksel filtreleri ve ters CDF tablosuyla filtre önem örneklemesi.

### `src/core/image/pixel_filter.h`

pixel_filter.h — Piksel yeniden yapılandırma filtresi, filtre önem örneklemesiyle (FIS).

Bir piksel, sensörde sonlu bir alanı temsil eder; görüntü değeri = sahnenin bir filtre
çekirdeğiyle ağırlıklı ortalamasıdır. Kutu filtre (her örnek yalnız kendi pikseline)
keskin ama merdivenli kenar ve titreşen ince ayrıntı verir. Daha geniş, yumuşak çekirdekler
(Blackman–Harris, Gauss) bu örtüşmeyi (aliasing) bastırır.

Uygulama: örnekler pikselin içine düzgün değil, FİLTRENİN KENDİ DAĞILIMIYLA (filtre ∝ pdf)
yerleştirilir ve ağırlık sabit 1 olur (PBRT-v4 FilterSampler, Cycles). Komşu piksellere
"sıçratma" (splat) gerekmez; her piksel kendi örneklerini toplar, filtre pozitif olduğu için
ağırlık işareti değişmez ve OIDN'in AOV kuralına (aynı alt-piksel konumu) uyulur.
Filtre ayrılabilir: x ve y ofsetleri aynı 1B tablodan bağımsız çekilir; Sobol'ün ilk iki
boyutunun tabakalanması ters CDF dönüşümüyle korunur.

### `src/core/image/pixel_rect.h`

pixel_rect.h — Görüntü içinde piksel dikdörtgeni ve onunla çalışan küçük yardımcılar (bölge render).

### `src/core/image/tiff_reader.cpp`

tiff_reader.cpp — Windows Imaging Component ile TIFF çözme.

### `src/core/image/tiff_reader.h`

tiff_reader.h — TIFF dokuları (Substance, Photoshop, Megascans). Windows'ta sistemin kendi çözücüsü (WIC)
kullanılır; ek kütüphane gerekmez. Öteki sistemlerde tiffSupported() false döner.

### `src/core/image/tone_mapping.cpp`

tone_mapping.cpp — Ton eşleme eğrilerinin uygulaması.

### `src/core/image/tone_mapping.h`

tone_mapping.h — HDR (sınırsız parlaklık) görüntüyü ekranın [0,1] aralığına sıkıştırma.

Path tracer fiziksel radyans üretir: güneşli bir pencere 1000, gölge 0.01 olabilir.
Ekran yalnız 0..1 gösterebildiği için bir "ton eşleme" eğrisi gerekir.
Sıra: pozlama (EV, 2^EV ile çarpım) → eğri → sRGB kodlama (OETF) → 8 bit.

### `src/core/image/udim.cpp`

udim.cpp — Karo dosyalarını klasör listesinden bulma.

### `src/core/image/udim.h`

udim.h — UDIM doku setleri: "deri_<UDIM>.png" deseni diskteki deri_1001.png, deri_1002.png... karolarını
anlatır. Malzeme, proje ve paket deseni tek bir dosya yolu gibi taşır; dosyaya inen her yer buradan geçer.
Karo numarası 1001 + sütun + 10 · satır; satırlar UV'de yukarı doğru artar.

### `src/core/image/uv_checker.cpp`

uv_checker.cpp — UV kontrol deseninin çizimi (bkz. uv_checker.h).

### `src/core/image/uv_checker.h`

uv_checker.h — UV kontrol deseni: 8×8 renkli kare, her karede sütun harfi ve satır numarası (A1…H8).
Karelerin boyu dokunun ne kadar gerildiğini, harfler aynalanma ve dönmeyi, kalın çerçeve karonun
(0–1) sınırını gösterir. Viewport'un UV görünümü ve UV penceresi kullanır.

### `src/core/io/video_mp4.cpp`

video_mp4.cpp — bkz. video_mp4.h.

Media Foundation DLL'leri çalışırken yüklenir: doğrudan bağlansa program, bu DLL'lerin bulunmadığı
Windows N sürümlerinde hiç açılmazdı.

### `src/core/io/video_mp4.h`

video_mp4.h — Kare dizisinden MP4 (H.264) video.

Windows'ta sistemin kendi kodlayıcısı (Media Foundation) kullanılır, ek program gerekmez. Diğer
sistemlerde, bir de Media Foundation'ı olmayan Windows N sürümlerinde PATH'teki ffmpeg çalıştırılır.
Video BT.709, sınırlı aralık, 4:2:0'dır ve dizin başta yazılır: tarayıcı dosya inerken oynatır.

### `src/core/io/zip.cpp`

zip.cpp — ZIP yerel/merkezi başlıkları, Zip64 kayıtları, CRC-32, stb zlib ile DEFLATE.

### `src/core/io/zip.h`

zip.h — Küçük ZIP okuyucu/yazıcı (.photonpack paketleri için).

Biçim: PKWARE APPNOTE'un temel alt kümesi. Yöntem 0 (saklama) ve 8 (DEFLATE), UTF-8 adlar
(bayrak bit 11). 4 GB'ı ya da 65534 girdiyi aşan arşiv Zip64 kayıtlarıyla yazılır; kayıtlar yalnız
gerektiğinde eklenir, küçük arşiv bayt bayt eskisiyle aynıdır. Sıkıştırma ve açma stb'nin zlib
kodlarıyla yapılır (stb_image_write / stb_image; projede zaten derleniyor).

Saklanan (sıkıştırılmamış) dosyalar parça parça kopyalanır: 10 GB'lık bir .vdb paketlenirken ve
çıkarılırken belleğe alınmaz.

Okuyucu güvenilmeyen dosyaya karşı yazılmıştır (paketler başkasından gelebilir):
  - girdi adları denetlenir: mutlak yol, sürücü harfi, ters bölü, ".." bileşeni, denetim
    karakteri reddedilir ("zip slip": paket dışındaki bir dosyanın üzerine yazılması);
  - CRC-32 ve açılmış boyut doğrulanır; şifreli girdi ve bilinmeyen yöntem reddedilir;
  - Zip64 kayıtları dosyanın içinde, birbirleriyle ve 32 bitlik alanlarla tutarlı olmalıdır;
  - girdilerin verisi dosyaya sığmalı ve üst üste binmemelidir, açılmış boyut DEFLATE'in en büyük
    oranını aşamaz; boyut ve sayı sınırları (girdi başına ve toplam) bellek ve disk tüketmeyi sınırlar.

### `src/core/math/aabb.h`

aabb.h — Eksen hizalı sınırlayıcı kutu (AABB).
BVH düğümlerinin sınırları, sahne sınırları ve SAH maliyet hesabı bu yapıyı kullanır.
Işın–kutu kesişimi "slab" (dilim) yöntemiyle yapılır (PBRT 4. baskı, bölüm 6.1.2).

### `src/core/math/constants.h`

constants.h — Derleme zamanı matematik sabitleri (π, 1/π, epsilon, derece↔radyan).
1/π ve 1/(2π) özellikle pdf'lerde sık geçer: örn. Lambert BRDF = albedo/π,
küre üzerinde düzgün pdf = 1/(4π).

### `src/core/math/float_bits.h`

float_bits.h — Hızlı-matematik (fast-math) derleme bayraklarında bile çalışan NaN/Inf testleri.
Örnek birikiminde tek bir NaN/Inf tüm pikseli bozar; bu yüzden Film bu testi kullanır.

### `src/core/math/frame.h`

frame.h — Ortonormal koordinat çerçevesi (s, t, n) = yerel "gölgeleme uzayı".
BSDF'ler hep yerel uzayda yazılır: normal = +Z, bu yüzden cosθ = w.z gibi formüller
basitleşir. Kesişim noktasında Frame kurulur; yön world→local→BSDF→world dolaşır.

### `src/core/math/mat.h`

mat.h — 4×4 matris (Mat4f): afin dönüşümler (öteleme/döndürme/ölçek), lookAt ve izdüşüm.
Transform sınıfı bu matrisi ve tersini birlikte saklar; noktalar/vektörler/normaller
sahne ↔ nesne uzayı arasında bu matrislerle taşınır.

### `src/core/math/quat.cpp`

quat.cpp — Kuaterniyon SLERP ve TRS ayrıştırma/birleştirme uygulaması.

### `src/core/math/quat.h`

quat.h — Birim kuaterniyon (Quatf), SLERP, TRS ayrıştırma/birleştirme ve hareket bulanıklığı
(Motion Blur) için dönüşüm enterpolasyonu. Hem photon_geometry (MeshInstance) hem
photon_scene (TransformTrack) tarafından kullanılır.

### `src/core/math/ray.h`

ray.h — Işın: P(t) = origin + t·direction, geçerli aralık [tMin, tMax].
Kesişim testleri tMax'ı en yakın isabete kısaltarak ilerler; tMin > 0 ise yüzeyden
çıkan ışının aynı yüzeye tekrar çarpmasını ("shadow acne") önler.

### `src/core/math/texture_placement.h`

texture_placement.h — Dokunun yüzeydeki yeri: kaydırma, döndürme, tekrar. Tek kaynak: CPU malzemesi,
yer değiştirme haritası, Vulkan gölgelendiricisi, gerçek zamanlı görünüm ve UV penceresi aynı matrisi kullanır.

### `src/core/math/transform.cpp`

transform.cpp — Transform uygulaması: nokta, yön, normal, ışın ve AABB dönüşümleri.
Üç farklı nesne üç farklı kuralla dönüşür: nokta (w=1, ötelenir), yön (w=0, ötelenmez),
normal (ters-transpoz ile). Hepsi PBRT 4. baskı, bölüm 3.10'daki kurallardır.
/ @file transform.cpp
/ @brief Implementation of the Transform class for the PhotonEngine.

### `src/core/math/transform.h`

transform.h — Afin dönüşüm: matris + önceden hesaplanmış tersi birlikte saklanır.
Sahne grafiği ve model yükleyiciler mesh köşelerini/normallerini bununla dünya uzayına
taşır; normaller ters-transpoz gerektirdiğinden tersi önbelleğe almak maliyet kazandırır.

### `src/core/math/utils.h`

utils.h — Küçük matematik yardımcıları: clamp/lerp, ikinci derece denklem, MIS güç sezgiseli,
yansıma/kırılma vektörleri ve Fresnel denklemleri. Renderer'ın her yerinden kullanılır.

### `src/core/math/vec.cpp`

vec.cpp — vec.h için boş derleme birimi. Tüm vektör işlemleri başlıkta inline/constexpr;
bu dosya yalnızca derleme sistemine bir çapa sağlar.
/ @file vec.cpp
/ @brief Compilation unit for vec.h.
/
/ All Vec2f/Vec3f/Vec4f methods are inline or constexpr and live entirely
/ in the header. This .cpp exists as a build-system anchor so the
/ translation unit is compiled and any ODR-use of static constexpr
/ members is satisfied.

### `src/core/math/vec.h`

vec.h — 2B/3B/4B float vektörler (Vec2f, Vec3f, Vec4f). Renderer'ın temel taşı:
Vec3f hem konum/yön/normal hem de RGB renk (bileşen bazlı çarpım = renk filtresi)
olarak kullanılır. Vec4f homojen koordinatlar (w=1 nokta, w=0 yön) içindir.

### `src/core/memory/aligned.h`

aligned.h — Platformdan bağımsız hizalı bellek ayırma/serbest bırakma.
SIMD yüklemeleri ve önbellek satırı (64 bayt) hizası için kullanılır; Windows'ta
_aligned_malloc/_aligned_free, diğer sistemlerde std::aligned_alloc/free çiftidir.

### `src/core/memory/arena_allocator.cpp`

arena_allocator.cpp — Bölge (arena) ayırıcısının uygulaması.
Ayırma = işaretçiyi ileri kaydırmak (bump allocation); tek tek free yoktur,
reset() ile tüm bölge bir kerede yeniden kullanılır.

### `src/core/memory/arena_allocator.h`

arena_allocator.h — Bölge (arena) bellek ayırıcısı: büyük bloklardan ardışık ayırma.
Kısa ömürlü, birlikte ölen nesneler (örn. bir örnek/iş parçası boyunca geçici veriler)
için idealdir: ayırma O(1), toplu serbest bırakma reset() ile tek adımda (PBRT ScratchBuffer).

### `src/core/memory/pool_allocator.h`

pool_allocator.h — Sabit boyutlu nesne havuzu (T türünde yuvalar).
Boş yuvalar "gömülü serbest liste" (intrusive free list) ile bağlanır: boş bir yuvanın
kendi belleği bir sonraki boş yuvanın işaretçisini tutar, ek bellek gerekmez.
allocate/deallocate O(1); yapıcı/yıkıcı çağrılmaz (yalnızca ham bellek verir).

### `src/core/platform/path.cpp`

path.cpp — Çalışan exe'nin klasörü, assets/ kökü ve kullanıcı verisi klasörünün (taşınabilir kip dahil)
bulunması (uygulama ve CLI ortak).

### `src/core/platform/path.h`

path.h — UTF-8 string ↔ std::filesystem::path dönüşümü.
Windows'ta std::string'den path kurmak ANSI kod sayfasıyla çözer ve Türkçe karakterli
yolları ("Masaüstü/şişe.obj") bozar; u8string üzerinden geçmek bunu engeller.

### `src/core/platform/process.cpp`

process.cpp — utf8Args; runProcess: POSIX (fork/execvp, poll) ve Windows (CreateProcessW, okuma thread'i).

### `src/core/platform/process.h`

process.h — Harici programı çalıştırma (DCC dönüştürücüleri: blender, mayapy, 3dsmaxbatch) ve
programın kendi argümanları.

Kabuk kullanılmaz: argümanlar ayrı ayrı verilir (POSIX: fork + execvp; Windows: CreateProcessW
ve CommandLineToArgvW kurallarıyla tırnaklanmış komut satırı). Dosya adlarındaki boşluk, tırnak,
noktalı virgül komut enjeksiyonuna yol açamaz. stdout ve stderr birlikte toplanır; süre aşılırsa
süreç sonlandırılır.

### `src/core/profiling/profiler.cpp`

profiler.cpp — Dahili kapsam profilleyici uygulaması: iş parçacığı güvenli bölge
biriktirme, tablo ve JSON rapor üretimi (F2.12).

### `src/core/profiling/profiler.h`

profiler.h — Hafif dahili kapsam profilleyici (F2.12). İsteğe bağlı olarak
PHOTON_ENABLE_TRACY tanımlıysa Tracy bölgelerine de köprülenir; varsayılan olarak
kapalıyken sıfıra yakın (tek atomik okuma) ek yük taşır. --profile ile etkinleşir.

### `src/core/random/rng.h`

rng.h — PCG32 sözde-rastgele sayı üreteci (O'Neill 2014, XSH-RR çıkışı). Hızlı, küçük
durumlu ve tohumlanabilir; örnekleyiciler ve testler bunu kullanır.

### `src/core/sampling/phase.h`

phase.h — Henyey–Greenstein faz fonksiyonu: katılımcı ortamda (sis, süt, mum, deri)
bir saçılma olayında ışığın yeni yönünün dağılımı. Yüzeylerdeki BSDF'nin hacimdeki
karşılığıdır; tek parametresi g ∈ (−1, 1): 0 her yöne eşit (izotrop), > 0 ileri,
< 0 geri saçılma. Kaynak: Henyey & Greenstein 1941, PBRT 4. baskı §11.3.

### `src/core/sampling/sampling.h`

sampling.h — Monte Carlo örnekleme dönüşümleri ("warp"): [0,1)² düzgün sayıları küre,
yarıküre, disk ve üçgen üzerine eşler; her birinin pdf'i de yanında verilir.
Yöntem: ters CDF (inversion) — hedef dağılımın kümülatifini tersine çevirmek
(PBRT 4. baskı, bölüm A.5 ve 2.3). Tahminci f(x)/pdf(x) olduğundan pdf doğru olmalı.

### `src/core/threading/parallel.h`

parallel.h — Görüntüyü karolara bölüp thread havuzunda paralel işleyen yardımcılar.

parallelFor2D, W×H görüntüyü tileSize×tileSize karolara böler, merkezden dışa spiral
sırayla dizer ve işçi sayısı kadar görev göndererek atomik iş çalma (work stealing)
ile işler. Böylece binlerce future/kapanış (closure) tahsisi yapılmaz, merkezdeki
ürün etkileşimli görünümde ilk milisaniyelerde netleşir ve `cancel` bayrağına anında
yanıt verilir.

### `src/core/threading/thread_pool.cpp`

thread_pool.cpp — ThreadPool'un işçi döngüsü, kapatma ve waitAll uygulaması.

### `src/core/threading/thread_pool.h`

thread_pool.h — Sabit sayıda işçi thread'i olan basit görev havuzu.

Render karoları (tile) bu havuza iş olarak atılır. Her işçi kuyruktan bir
görev alır ve çalıştırır. submit() bir std::future döndürür; çağıran taraf
future.get() ile işin bitmesini bekler ve işteki istisnayı (exception) alır.

### `src/engine/denoiser.cpp`

denoiser.cpp — OIDN sarmalayıcısı ve OIDN yoksa kullanılan yumuşatma yedeği.

### `src/engine/denoiser.h`

denoiser.h — Intel Open Image Denoise (OIDN) ile gürültü giderme.

Path tracing az örnekle gürültülü görüntü üretir. OIDN, yapay sinir ağıyla bu
gürültüyü temizler; albedo ve normal kanalları (AOV) verilirse dokuları ve
kenarları çok daha iyi korur. OIDN derlemede yoksa yalnız 3×3 yumuşatma
uygulanır (gerçek bir gürültü giderici değildir; arayüz bunu açıkça söyler).

Cihaz: desteklenen bir NVIDIA kart (Turing ve sonrası) ve CUDA modülü varsa OIDN ekran kartında
çalışır, yoksa CPU'da. Kartta çalışma anında hata (ör. VRAM yetmedi) aynı görüntüyü CPU'da yineler.
PHOTON_OIDN_DEVICE=cpu ortam değişkeni CPU'yu zorlar.

### `src/engine/embree_accel.cpp`

embree_accel.cpp — Sahne şekillerini Embree 4 geometrilerine çevirme (BLAS/TLAS instancing,
ışın görünürlük maskesi, çok adımlı nesne hareket bulanıklığı) ve ışın sorguları.

### `src/engine/embree_accel.h`

embree_accel.h — Intel Embree 4 ile ışın-sahne kesişimi (üretim hızlandırıcısı).

Embree, SIMD (AVX2) ile aynı anda birçok kutu/üçgen test eden, çok iyi optimize
edilmiş bir BVH kütüphanesidir. Motorun kendi BVH'si (geometry/bvh.*) öğrenme ve
test referansı olarak kalır; Embree derlemede bulunursa Scene onu kullanır.

Embree yalnız "ışın neye, hangi t'de, hangi barisentrik (u,v) ile çarptı" sorusunu
cevaplar. Normal, UV ve teğet gibi gölgelendirme verisi motorun kendi kodunda
(Triangle::fillHit) hesaplanır; böylece iki hızlandırıcı aynı görüntüyü üretir.

### `src/engine/gpu_probe.cpp`

gpu_probe.cpp — CUDA sürücü API'sinin dinamik yüklenmesi ve cihaz bilgisinin okunması.

### `src/engine/gpu_probe.h`

gpu_probe.h — Makinedeki NVIDIA GPU'ları CUDA sürücü API'siyle sorgular.

Sürücü kitaplığı (Windows: nvcuda.dll, Linux: libcuda.so.1) çalışma zamanında yüklenir;
derleme CUDA Toolkit'e bağlı değildir ve sürücüsü olmayan makinede boş liste döner.
Yalnız bilgi toplanır (ad, bellek, hesaplama yeteneği); hiçbir çekirdek çalıştırılmaz.

### `src/engine/gpu_types.h`

gpu_types.h — CPU ↔ Vulkan Compute / RT / Wavefront shader std430/std140 ortak veri düzeni.

Tüm yapılar 16 bayt (vec4) hizalıdır; pathtracer.comp ve wf_pathtracer.comp ile birebir
aynı bayt düzenini paylaşır. static_assert'ler her yapının beklenen boyutunu derlemede doğrular.

### `src/engine/hybrid_device.cpp`

hybrid_device.cpp — Eşzamanlı Vulkan GPU + CPU Hibrit render sürücüsü.

### `src/engine/hybrid_device.h`

hybrid_device.h — Eşzamanlı Hibrit GPU + CPU render cihazı.

Bir örnek partisini [firstSample, firstSample + gpuCount) ve [firstSample + gpuCount, firstSample + count)
ayrık dilimlerine bölerek Vulkan GPU ile CPU'yu aynı anda çalıştırır; dinamik EMA hız
oranıyla iş yükünü otomatik dengeler ve Film / AovFilms / RenderPassFilms sonuçlarını birleştirir.

### `src/engine/quality_preset.h`

quality_preset.h — Son render'ın dört kalite basamağı. Sayılar elle değiştirilince "Özel" olur.

### `src/engine/render_device.cpp`

render_device.cpp — CPU, Vulkan GPU (Compute/RT/Wavefront) ve Hibrit cihaz kaydı ve seçimi.

### `src/engine/render_device.h`

render_device.h — Render cihazı soyutlaması (F9.7): "nerede" çalışıldığı.

Motor bir sahneyi bir cihazda render eder. Bugün tek gerçek cihaz CPU'dur (Embree +
iş parçacığı havuzu). GPU arka uçları (CUDA: GTX 1080 sm_61; OptiX / Vulkan RT /
D3D12 DXR: RT çekirdekli kartlar) aynı arayüzü uygulayacak; render döngüleri
(RenderSession), arayüz ve CLI cihazın türünü bilmez.

Arayüzün şekli Cycles'ın Device'ı ve PBRT-v4'ün CPU/GPU ayrımına benzer:
  setScene(): sahne cihaza yüklenir. CPU paylaşılan işaretçiyi tutar; bir GPU cihazı
              düz tamponlara paketleyip kopyalar. Yalnız sahne değişince çağrılır,
              kamera hareketi yeni yükleme gerektirmez.
  render():   her piksele bir örnek aralığı eklenir, sonuç çağıranın filmlerine biriktirilir.

Cihazlar enumerateDevices() ile listelenir: CPU her zaman, NVIDIA GPU'lar CUDA sürücüsü
varsa (sürücü dinamik yüklenir, derlemede bağımlılık yok). Arka ucu bu derlemede olmayan
cihazlar "kullanılamaz" olarak, nedeniyle birlikte listelenir: kullanıcı makinesinde
neyin mümkün olduğunu görür (ör. GTX 1080: RT çekirdeği yok → OptiX/DXR yolu kapalı).

### `src/engine/render_session.cpp`

render_session.cpp — Mod politikası: parti boyu, durma koşulları, çıktıların çözülmesi.

### `src/engine/render_session.h`

render_session.h — Render modu ve birikim oturumu: "nasıl" çalışıldığı.

Aynı yol izleyici (PathTracer) her modda çalışır; modlar yalnız politikadır: kaç örnek,
ne kadar süre, hangi çıktılar, ne zaman durulur. RTXPT'nin "Reference" ve "Realtime"
modlarının aynı çekirdeği paylaşması gibi. Bugünkü modlar:

  Interactive  viewport: piksel başına 1 örneklik pass'ler (her pass ekrana gelir, kamera
               hareketinde ucuz yeniden başlatma), hedef örnek sayısına ya da sınırsız.
  Final        son render, turntable, CLI: hedef örnek / süre sınırı / uyarlamalı yakınsama.
               Örnekler partiler hâlinde verilir (karo önce: ~%7 hızlı); parti boyu ölçülen
               hıza göre ~batchSeconds sürecek şekilde büyür, süre sınırı aşılmaz.

Gerçek zamanlı bir mod (RTXPT benzeri: kare başına 1 örnek + zamansal yeniden kullanım +
gerçek zamanlı gürültü giderici) GPU cihazıyla birlikte buraya eklenecek; oturumu
kullanan kod (viewport, son render, CLI) değişmeyecek.

Oturum bir RenderDevice üzerinde çalışır; cihazın sahnesi önceden setScene() ile verilmiş
olmalıdır. Bir oturum tek iş parçacığından kullanılır.

### `src/engine/render_settings.h`

render_settings.h — Render kalite ve çıktı ayarları: çözünürlük, örnek sayısı, sekme
sayısı, ton eşleme, pozlama, gürültü giderme. Viewport ve son render aynı yapıyı kullanır.

### `src/engine/renderer.cpp`

renderer.cpp — Piksel örnekleme, karo dağıtımı, iptal ve gürültü giderme akışı.

### `src/engine/renderer.h`

renderer.h — Karo tabanlı, çok iş parçacıklı render sürücüsü.

Renderer kameradan her piksel için ışın üretir, integrator'e (path tracer)
verir ve sonucu Film'e biriktirir. Temel işlem renderSamples(): her piksele
[first, first + count) aralığındaki örnekler, karo karo (karo önce, sonra örnek:
sahnenin o bölgesi önbellekte kalır; 1 örneklik pass'lere göre ~%7 hızlı). Örnekleyici
(piksel, örnek indeksi)'ne göre deterministik olduğundan 8 örneklik bir parti, sekiz
tek örneklik pass ile aynı görüntüyü verir. Üstündeki yardımcılar:
  * render():            tüm örnekler tek partide (testler, basit kullanım)
  * renderSamplePass():  piksel başına 1 örnek (viewport'un ilerlemeli pass'i)
Uygulama ve CLI bunları doğrudan değil, RenderDevice + RenderSession üzerinden kullanır.
Partiler `cancel` bayrağıyla satır düzeyinde durdurulabilir.

### `src/engine/scene.cpp`

scene.cpp — Render sahnesine şekil/ışık ekleme, ışık bağlama/gruplama tabloları ve kesişim sorguları.

### `src/engine/scene.h`

scene.h — Render'a hazır, "düzleştirilmiş" sahne: dünya uzayına bake edilmiş
geometri, ışıklar, ortam ışığı ve tek bir BVH hızlandırma yapısı.

Düzenlenebilir sahne ağacı (SceneGraph) her değişiklikte bu yapıya derlenir.
Render thread'i yalnız bu nesneyi okur. Scene, referans verdiği malzemeleri
shared_ptr ile tutar; böylece UI bir malzemeyi silse bile render sürerken
bellek serbest kalmaz.

### `src/engine/shaders/caustics_spv.h`

Otomatik üretildi (scripts/compile_shaders.sh) — elle düzenlemeyin.

### `src/engine/shaders/pathtracer_rt_spv.h`

Otomatik üretildi (scripts/compile_shaders.sh) — elle düzenlemeyin.

### `src/engine/shaders/pathtracer_spv.h`

Otomatik üretildi (scripts/compile_shaders.sh) — elle düzenlemeyin.

### `src/engine/shaders/pathtracer_wf_spv.h`

Otomatik üretildi (scripts/compile_shaders.sh) — elle düzenlemeyin.

### `src/engine/vulkan_abi.h`

vulkan_abi.h — Sıfır Vulkan SDK bağımlılığıyla Khronos Vulkan 1.0/1.1/1.2 + Donanım RT
(VK_KHR_buffer_device_address, VK_KHR_acceleration_structure, VK_KHR_ray_query) ABI
tanımları ve dinamik çalışma zamanı yükleyicisi (dlopen / LoadLibraryExA).

Derleme zamanında Vulkan SDK veya vulkan.h gerekmez; Windows (vulkan-1.dll) ve Linux
(libvulkan.so.1) üzerinde sürücü varsa yüklenir, yoksa zarifçe boş cihaz listesi döner.

### `src/engine/vulkan_device.cpp`

vulkan_device.cpp — Sıfır SDK dinamik Vulkan yükleyici + Vulkan 1.1 Compute / VK_KHR_ray_query
Donanım RT / 4 aşamalı Wavefront GPU yol izleyici arka ucu.

### `src/engine/vulkan_device.h`

vulkan_device.h — Evrensel Vulkan 1.1 Compute + VK_KHR_ray_query Donanım RT + Wavefront GPU arka ucu.

Sıfır Vulkan SDK bağımlılığıyla çalışır (vulkan_abi.h üzerinden dinamik libvulkan.so.1 / vulkan-1.dll).
  * Donanım RT (VK_KHR_ray_query + VK_KHR_acceleration_structure + VK_KHR_buffer_device_address):
    TriangleMesh başına önbellekli BLAS + tek TLAS (görünürlük maskeli) + ikincil BVH2 (küre/hareket).
  * Vulkan 1.1 Compute yedek yolu: tüm GPU'larda (GTX 1080 Pascal dahil) SAH BVH2 Megakernel.
  * 4 aşamalı Wavefront yürütme: wf_gen → wf_intersect → wf_shade → wf_shadow (RT ya da BVH2). Ekran
    kartında Auto bunu seçer: RTX 3070'te megakernel'in ~2 katı hızlı ve ilk derlemesi daha kısa.
  * Artımlı güncelleme (F3.8): Materials → yalnız m_matBuf; Lights → yalnız m_lightBuf/m_linkBuf;
    Transforms → önbellekli BLAS'lar korunarak yalnız TLAS yeniden kurulur.
  * Bellek: sahne, hızlandırma yapısı, kuyruklar ve çıktı VRAM'dedir. Ayrık kartta sistem belleğindeki
    bir BVH her düğüm okumasında PCIe'den geçer. Yükleme ara tamponla, geri okuma CPU önbellekli
    (HOST_CACHED) tamponla yapılır; VRAM yetmezse sistem belleğine düşülür.
  * Gönderim: bir parti ~0.1 sn'lik parçalara bölünür. Windows ~2 sn süren tek bir gönderimde ekran
    kartını sıfırlar (TDR); kısa parçalar masaüstünü akıcı tutar ve iptali hızlandırır.

### `src/engine/vulkan_kernel_cache.cpp`

vulkan_kernel_cache.cpp — Çekirdek dosyalarının doğrulanarak okunması ve yazılması.

### `src/engine/vulkan_kernel_cache.h`

vulkan_kernel_cache.h — Sürücünün derlediği GPU çekirdeklerinin diskte saklanması.

Büyük yüzey çekirdeğinin derlenmesi sürücüde 20-50 saniye sürer. Sürücülerin kendi önbelleği programa
bağlıdır (uygulama güncellenince boşalır) ve silinebilir; bu yüzden sonuç kullanıcı klasöründe de
durur (gpu_cache). Her çekirdek ayrı dosyadır; adı çekirdeğin kodunu, kartı ve sürücüyü içerir:
biri değişirse eski dosya kullanılmaz. Uygulama, komut satırı ve eklentiler aynı dosyaları paylaşır.

### `src/geometry/bvh.cpp`

bvh.cpp — BVH yapımı (12 kovalı ön/son taramalı SAH, düzleştirilmiş 32 baytlık düğümler)
ve gezinme: sabit boyutlu yığın (iç içe BVH güvenli), Woop 2013 su geçirmez üçgen kesişimi,
yakın-çocuk-önce sıralı gezinme ve gölge ışınları için erken çıkış.

### `src/geometry/bvh.h`

bvh.h — Sınırlayıcı hacim hiyerarşisi (BVH): ışın-sahne kesişimini O(n) yerine
~O(log n) yapan ağaç. Kutular iç içedir; ışın bir kutuya çarpmıyorsa içindeki
hiçbir üçgen test edilmez. Yapım: 12 kovalı SAH (yüzey alanı sezgiseli).
Embree yoksa ve testlerde kullanılan, motorun kendi (öğrenme amaçlı) hızlandırıcısı.

### `src/geometry/cylinder.cpp`

cylinder.cpp — Işın-silindir kesişimi: eksene dik düzlemde ikinci derece denklem, sonra
eksen boyunca boy sınırı.

### `src/geometry/cylinder.h`

cylinder.h — Analitik açık silindir (kapaksız tüp) şekli. Silindir (tüp) ışığının yan
yüzeyidir; USD CylinderLight gibi uçlardan ışımaz ve uç kapakları yoktur.

### `src/geometry/disk.cpp`

disk.cpp — Işın-disk kesişimi: düzlemle kesişim, sonra elips içinde mi testi.

### `src/geometry/disk.h`

disk.h — Analitik düz disk (elips) şekli: merkez + iki yarı eksen vektörü. Disk ışığının
yüzeyidir; üçgenleştirilmez, böylece ışın isabeti ile ışık örneklemesi aynı alanı görür.

### `src/geometry/displacement.cpp`

displacement.cpp — Dikişsiz üçgen alt-bölümlemesi ve skaler/vektör yer değiştirme haritası.

### `src/geometry/displacement.h`

displacement.h — Üçgen ağı yer değiştirme haritası (displacement mapping):
Dikişsiz kenar ortası alt-bölümlemesi (düzgün veya kenar uzunluğu uyarlamalı, T-kavşaksız),
dikiş-kaynaklı yumuşak normal boyunca skaler yükseklik veya teğet uzayı vektör yer değiştirmesi,
ardından yumuşak normal ve MikkTSpace teğetlerinin yeniden hesabı.

### `src/geometry/hair_curves.cpp`

hair_curves.cpp — Çok telli yuvarlatılmış doğrusal eğri (HairCurves) kesişim ve BVH uygulaması.

### `src/geometry/hair_curves.h`

hair_curves.h — Saç ve kürk eğri geometrisi (HairCurves): çok telli yuvarlatılmış doğrusal
eğriler (round linear curves). Embree 4'te doğrudan RTC_GEOMETRY_TYPE_ROUND_LINEAR_CURVE
olarak hızlandırılır; yerleşik BVH yedek yolunda dahili segment BVH'si + analitik yuvarlatılmış
koni (round cone / kapsül) kesişimi kullanır.

### `src/geometry/mesh.cpp`

mesh.cpp — TriangleMesh: sınırlar, eksik normallerin hesaplanması, tek üçgen kesişimi
ve dışarıda (Embree) bulunan isabet için yüzey verisinin doldurulması.

### `src/geometry/mesh.h`

mesh.h — Üçgen ağı (TriangleMesh): köşe konumları, normaller, UV'ler ve indeks tamponu.
BVH ve Embree tek tek üçgenlere (index) erişir; yığında ayrı Triangle nesnesi tutulmaz.

### `src/geometry/mesh_instance.cpp`

mesh_instance.cpp — MeshInstance kesişim, dünya uzayı normal/teğet/pError dönüşümü ve hareket sınırları.

### `src/geometry/mesh_instance.h`

mesh_instance.h — Paylaşılan TriangleMesh üzerinde yerel→dünya dönüşümü taşıyan örnek
(BLAS/TLAS instancing) ve opsiyonel enstantane sonu pozuyla nesne hareket bulanıklığı.

### `src/geometry/mikktspace.cpp`

mikktspace.cpp — MikkTSpace açı ağırlıklı, el yönü (handedness) korumalı teğet hesabı (F7.7).
Her üçgenin UV türevinden birim teğet ve el yönü (w = ±1) çıkarılır; ortak köşelerde
aynı el yönüne sahip yüzlerin teğetleri iç köşe açısıyla ağırlıklandırılarak toplanır
(üçgenleme yönüne duyarsız pürüzsüz teğetler), ardından Gram–Schmidt ile dikleştirilir.

### `src/geometry/mikktspace.h`

mikktspace.h — MikkTSpace (Morten Mikkelsen 2008/2010) köşe teğet uzayı üretimi (F7.7).
Normal haritalarında üçgen kenar dikişlerini giderir ve aynalanmış UV adalarının
el yönünü (handedness, w = ±1) korur.

### `src/geometry/ray_spawn.h`

ray_spawn.h — Yüzeyden çıkan ışınların sağlam (ölçekten bağımsız) başlatılması.

Kesişim noktası kayan noktayla hesaplandığı için yüzeyin ya biraz önünde ya biraz
arkasındadır. Arkasındaysa aynı yüzeyden çıkan ışın kendine çarpar ("gölge sivilcesi",
acne). Klasik çare sabit bir ofsettir (1e-4), ama sabit değer ölçeğe bağlıdır: milimetreyle
gelen bir araba modelinde (koordinatlar ~4500) 1e-4 bir float adımından (ULP ≈ 5e-4) küçüktür
→ sivilce; metreyle gelen bir yüzükte (0.02) ise ince ayrıntıyı atlar → ışık sızması.

PBRT-v4 yöntemi (§6.8.6): şekil, noktayla birlikte bileşen başına mutlak hata sınırını
(pError) hesaplar. Işın, geometrik normal boyunca d = |n|·pError kadar itilir (hata kutusunun
normal yönündeki izdüşümü: nokta kesinlikle yüzeyin doğru tarafında kalır) ve sonuç bir ULP
daha dışa yuvarlanır. Ofset noktanın büyüklüğüyle orantılıdır; ışın tMin = 0 ile atılır.

### `src/geometry/shape.h`

shape.h — Işınla kesişebilen tüm geometrilerin soyut arayüzü (Shape).
Küre, üçgen ve TriangleMesh bunu uygular; BVH yalnız bounds() ve intersect()'i görür.

### `src/geometry/sphere.cpp`

Analitik küre: ışın-küre kesişimi (ikinci derece denklem), dışa dönük normal,
küresel UV ve u yönündeki teğet.

### `src/geometry/sphere.h`

sphere.h — Analitik küre şekli: merkez + yarıçap, üçgenleştirmeden tam kesişim.

### `src/geometry/surface_interaction.h`

surface_interaction.h — Işın–yüzey kesişiminin kaydı (nokta, normaller, UV, malzeme).
Şekiller bunu doldurur; malzemeler ve integrator ışığın orada nasıl saçılacağını hesaplar.

### `src/geometry/triangle.cpp`

Tek üçgen ışın kesişimi (Möller–Trumbore 1997) ve kesişim noktasında normal, UV,
teğet enterpolasyonu. Mesh dışındaki bağımsız üçgenler (ör. alan ışığı quad'ları) bunu kullanır.

### `src/geometry/triangle.h`

triangle.h — Tek üçgen şekli. Mesh dışındaki bağımsız üçgenler (alan ışığı dörtgenleri)
bunu kullanır; mesh üçgenleri de isabet sonrası yüzey verisi için geçici olarak kurulur.

### `src/geometry/uv_projection.cpp`

uv_projection.cpp — UV üretme ve çözümleme (bkz. uv_projection.h).

### `src/geometry/uv_projection.h`

uv_projection.h — Bir üçgen ağına UV üretme (kutu, düzlem, silindir, küre) ve UV çözümlemesi.
CAD/STL gibi UV'siz ya da UV'si bozuk parçalara doku konabilsin diye. Koordinatlar nesnenin yerel
uzayında hesaplanıp köşelere yazılır: nesne taşınınca doku onunla gider (malzemedeki "Kutu"
eşleme dünya uzayındadır, kayar). Dikişlerde köşeler çoğaltılır; normaller aynen kalır.

### `src/hydra/delegate_factory.h`

delegate_factory.h — RenderDelegate'i motor başlıkları olmadan oluşturur. renderer_plugin.cpp,
USD 26.11'in retainedDataSource.h'si C++20'de derlenmediği için (bool özelleştirmesinin şablon-kimlikli
yapıcısı, DR 2237) C++17 ile derlenir ve motorun C++20 başlıklarını içeremez.

### `src/hydra/hydra_driver.cpp`

hydra_driver.cpp — Başsız Hydra sürücüsü: render dizini + UsdImaging sahne dizini + tek bir görev.

### `src/hydra/hydra_driver.h`

hydra_driver.h — Bir USD sahnesini Hydra üzerinden (UsdImaging → hdPhoton) başsız render eder.

photon_render --hydra ve Hydra golden testleri kullanır. Eklenti (hdPhoton) ayrı bir paylaşımlı
kütüphanedir ve PlugRegistry ile yüklenir: usdview, Houdini Solaris gibi uygulamaların izlediği
yolun aynısı. Başlık pxr içermez.

### `src/hydra/prims.cpp`

prims.cpp — hdPhoton prim'lerinin Sync'leri.

### `src/hydra/prims.h`

prims.h — hdPhoton'un Hydra prim'leri: Sync() sahne temsilcisinden okur ve SceneState'e kaydeder.

Mesh ve örtük yüzeyler (küre, küp, silindir, koni, kapsül, düzlem) içe aktarıcının üçgenleyicisinden
geçer (örtük yüzeyler aynı 128 dilimle; Hydra'nın kaba toMesh'i kullanılmaz). Malzeme ve ışıklar
Hydra'nın düz parametrelerinden bellek içi bir UsdShade/UsdLux prim'ine geri yazılır ve içe
aktarıcının çeviricisine verilir: tek bir eşleme kuralı kalır.

### `src/hydra/render_delegate.cpp`

render_delegate.cpp — hdPhoton render delegesi.

### `src/hydra/render_delegate.h`

render_delegate.h — hdPhoton render delegesi: prim fabrikası, render ayarları ve AOV varsayılanları.

### `src/hydra/render_pass.cpp`

render_pass.cpp — hdPhoton render geçişi.

### `src/hydra/render_pass.h`

render_pass.h — hdPhoton render geçişi: sahne, ayar, kamera ya da AOV değişince arka plan
iş parçacığında render'ı yeniden başlatır ve renk tamponunu her partide günceller (aşamalı).

### `src/hydra/renderer_plugin.cpp`

renderer_plugin.cpp — hdPhoton eklenti kaydı.

### `src/hydra/renderer_plugin.h`

renderer_plugin.h — hdPhoton'un Hydra eklenti girişi (plugInfo.json'daki "HdPhotonRendererPlugin").
TfType adı plugInfo'daki adla birebir eşleşmeli: sınıf bu yüzden genel ad alanındadır.

### `src/hydra/scene_state.cpp`

scene_state.cpp — Hydra kayıtlarından motor sahnesi.

### `src/hydra/scene_state.h`

scene_state.h — hdPhoton'un Hydra'dan senkronlanan sahnesi (yalnız hdPhoton eklentisinin içinde).

Hydra prim'leri (mesh, ışık, malzeme, hacim) Sync() sırasında buraya kaydedilir; render geçişi
sahne sürümü değiştiğinde bu kayıtlardan motorun belge ağacını (SceneGraph + LightDesc +
EnvironmentDesc) kurar ve uygulamanın son render'ıyla aynı yoldan (buildRenderScene) derler.
Malzeme, ışık ve mesh çevirisi içe aktarıcınınkidir (io/usd_convert.h): bir sahne doğrudan içe
aktarıldığında da Hydra'dan geldiğinde de aynı malzemeyi, ışığı ve üçgenleri verir.

### `src/hydra/tokens.h`

tokens.h — hdPhoton'un kendi render ayarı anahtarları (Hydra'nın standart anahtarlarına ek).

### `src/integrators/caustics.cpp`

caustics.cpp — Kostik hedeflerinin seçimi (bkz. caustics.h).

### `src/integrators/caustics.h`

caustics.h — Kostik fotonlarının nereye atılacağı: camın, sıvının, aynanın ve parlak metalin kutuları ile foton
geçişinin yarıçapı. Foton haritasının kendisi engine/shaders/pt_caustics.glsl ve caustics.comp içindedir.

### `src/integrators/integrator.h`

integrator.h — Integrator arayüzü: bir kamera ışını boyunca gelen radyansı tahmin eder.
Render denklemi L_o = L_e + ∫ f · L_i · |cos θ| dω'yı Monte Carlo ile çözen sınıflar
(ör. PathTracer) bunu uygular. Renderer her piksel örneği için Li()'yi çağırıp ortalar.

### `src/integrators/mnee.cpp`

mnee.cpp — Manifold Next Event Estimation (Hanika, Droske, Dachsbacher 2015).
Kırıcı yüzey zinciri boyunca yarı-vektör kısıtlarını (C_i = [s_i·h_i, t_i·h_i] = 0)
kesin yüzey eğriliğiyle (küre için analitik 1/R, mesh için yumuşak normal gradyanı)
Newton–Raphson iterasyonu ile çözer ve genelleştirilmiş geometrik Jacobian'ı hesaplar.

### `src/integrators/mnee.h`

mnee.h — Manifold Next Event Estimation (Hanika, Droske, Dachsbacher 2015):
Düzgün kırıcı cam/sıvı yüzeylerinin arkasındaki nokta, yönlü ve alan ışıklarından gelen
kırılma kostiklerini yarı-vektör kısıtlı Newton–Raphson yürüyüşüyle doğrudan örnekler.
Düz cam levha, küresel mercek (ball lens) ve yumuşak normalli üçgen ağları destekler.

### `src/integrators/path_guiding.cpp`

path_guiding.cpp — SD-Tree Path Guiding (Müller vd. 2017) uygulaması.

### `src/integrators/path_guiding.h`

path_guiding.h — SD-Tree Path Guiding (Müller vd. 2017, "Practical Path Guiding for Efficient
Light-Transport Simulation").

Sahne hacmini uyarlamalı uzaysal ikili ağaçla (STree / kD-tree) böler; her uzaysal yaprak
[0,1]² silindirik eş-alan küre izdüşümü üzerinde bir yönlü dörtlü ağaç (DTree) taşır.
Eğitim geçişlerinde iş parçacığı güvenli atomik radyans biriktirilir; refine() ardından
yüksek enerjili bölgeler bölünür ve örnekleme ağacı (sampling) BSDF ile 1-örnekli MIS
karışımında (0.5·p_bsdf + 0.5·p_guide) kullanılır. Böylece kostikler ve dar deliklerden
gelen dolaylı ışıkta varyans belirgin biçimde düşer ve tahminci %100 yansız kalır.

### `src/integrators/path_tracer.cpp`

Çok sekmeli yol izleyici (path tracer): her yüzey noktasında ışık örneklemesi (NEE)
ve BSDF örneklemesi yapılır, ikisi Veach'in güç sezgiseli (MIS) ile birleştirilir.
Rus ruleti, NaN/Inf koruması ve isteğe bağlı kontak AO da burada.

### `src/integrators/path_tracer.h`

Yol izleyici integratörün arayüzü. maxDepth = en fazla saçılma (sekme) sayısı
(PBRT kuralı): 1 → yalnızca doğrudan ışık, 2 → bir sekme dolaylı ışık, ...

### `src/io/alembic_loader.cpp`

alembic_loader.cpp — Alembic arşivi → ImportedModel. Yalnız PHOTON_HAS_ALEMBIC ile derlenir;
yoksa model_import.cpp "desteklenmiyor" der.

### `src/io/alembic_loader.h`

alembic_loader.h — Alembic (.abc, Ogawa) yükleyicisi: Maya, Houdini, Blender, Cinema 4D ve
Marvelous Designer'ın "pişmiş geometri" (baked cache) biçimi. Animasyonlu bir arşivden seçilen
zamandaki şekil okunur (varsayılan: ilk kare).

Xform hiyerarşisi ve adlar korunur; PolyMesh ve SubD (kontrol kafesi) üçgenlenir; yüz kümeleri
(face set — genelde DCC'deki malzeme atamaları) ayrı parçalara bölünür ki her birine
kütüphaneden ayrı malzeme bırakılabilsin. Alembic'te malzeme ve birim bilgisi yoktur: birim,
arşivi yazan uygulamadan tahmin edilir (Maya/C4D/3ds Max → santimetre) ve uyarı olarak bildirilir.

### `src/io/brep_data.h`

brep_data.h — Kitaplıktan bağımsız NURBS B-rep tanımı: bir dosya biçimi okuyucusu (Rhino .3dm,
openNURBS) kesin yüzeyleri buraya yazar, BrepMesher (Open CASCADE) onları üçgenler. Böylece iki
büyük kitaplığın başlıkları aynı derleme birimine girmez.

Kurallar ders kitabındaki (ve Open CASCADE'deki) gibidir:
  • eğri/yüzey uçlarında kenetli (clamped) tam düğüm dizisi: kontrol noktası sayısı + derece + 1,
  • kontrol noktaları Öklid koordinatında; ağırlıklar ayrı (boşsa rasyonel değil),
  • bir yüzün ilk döngüsü dış sınırdır ve parametre uzayında saat yönünün tersinedir, iç
    döngüler (delikler) saat yönündedir; yüz "reversed" ise normali yüzeyinkinin tersidir.

### `src/io/brep_mesher.cpp`

brep_mesher.cpp — BrepData → Open CASCADE topolojisi (BRep_Builder) → BRepMesh. Bkz. brep_mesher.h.

Çeviri: her kenar bir Open CASCADE kenarı (3B eğrisi, uç noktaları paylaşılan köşeler), her
kırpma o kenarın yüzdeki parametre eğrisi (pcurve). Dikiş kenarı (silindirin u = 0 ve u = 2π
çizgisi) aynı yüzde iki pcurve alır. Tekil kırpma (küre kutbu) dejenere kenar olur. Kırpma
eğrilerinin parametresi kenarınkiyle aynı değildir (Rhino'da bağımsızdır): önce doğrusal olarak
kenarın aralığına eşlenir, sonra BRepLib::SameParameter onları 3B eğriyle tam uyumlu yeniden kurar.

### `src/io/brep_mesher.h`

brep_mesher.h — Kesin NURBS yüzeylerini (BrepData) Open CASCADE ile üçgenler.

Kenarlar yüzler arasında paylaşılan Open CASCADE kenarlarına çevrilir, böylece komşu yüzlerin
sınır üçgenleri aynı noktalarda buluşur (yüzeyler arasında çatlak kalmaz). Tüm B-rep'ler önce
eklenir, sonra tek seferde paralel üçgenlenir (STEP yükleyicisindeki gibi).

Yalnız Open CASCADE ile derlemede vardır (PHOTON_HAS_OCCT).

### `src/io/cad_loader.cpp`

cad_loader.cpp — STEP/IGES → ImportedModel (Open CASCADE XCAF + BRepMesh). Bkz. cad_loader.h.

### `src/io/cad_loader.h`

cad_loader.h — CAD yükleyicisi: STEP (.stp, .step; AP203/AP214/AP242) ve IGES (.igs, .iges),
Open CASCADE Technology (OCCT, LGPL-2.1 + OCCT istisnası, paylaşılan kitaplık) ile.

CAD dosyası üçgen değil kesin yüzey (B-rep: NURBS, silindir, ...) taşır; yükleyici yüzeyleri
seçilen kalitede üçgenler (BRepMesh) ve köşe normallerini gerçek yüzeyden alır, böylece düz
gölgelemede bile eğriler pürüzsüz görünür. XCAF belge yapısı korunur:
  • montaj ağacı, parça ve örnek (instance) adları; aynı parçanın örnekleri geometriyi paylaşır,
  • renkler (parça, örnek ve yüz düzeyinde) ve STEP görüntü malzemeleri → malzeme; aynı renk aynı
    malzeme nesnesidir, farklı renkli yüzler ayrı parçalara bölünür (her birine ayrı malzeme),
  • çok gövdeli parçada her gövde ayrı bir düğüm,
  • gizli parçalar gizli düğüm olarak gelir,
  • çok sayıda serbest yüzeyden oluşan dosyalar (çoğu IGES) katmana ve renge göre birleştirilir.
Birim dosyadan okunur (STEP/IGES her zaman birim taşır); geometri milimetrede okunur, kök düğüm
metreye çevirir.

### `src/io/fbx_loader.cpp`

fbx_loader.cpp — FBX → ImportedModel (ufbx). Düğüm gezinmesi, malzeme dilimli üçgenleme,
örnek paylaşımı, PBR malzeme eşlemesi ve doku yolu çözümü.

### `src/io/fbx_loader.h`

fbx_loader.h — Autodesk FBX (ikili ve ASCII, 2009–2020+) yükleyicisi; ufbx (MIT) üzerine.

Maya, 3ds Max, Blender, Cinema 4D, SolidWorks Visualize ve oyun motorlarının ortak değişim
biçimi. Dosyanın kendi eksen ve birim tanımı okunur; sahne metreye ve Y-yukarıya çevrilir.
Düğüm hiyerarşisi, adlar ve örnekleme (aynı mesh'i paylaşan düğümler) korunur; çok malzemeli
mesh'ler malzeme başına parçalara bölünür. Malzemeler (Phong/Lambert, Arnold Standard Surface,
3ds Max Physical, Stingray PBS) ufbx'in ortak PBR eşlemesinden Principled'a çevrilir; dokular
dosya yanında aranır, gömülüyse doku önbelleğine çıkarılır.

### `src/io/gltf_loader.cpp`

gltf_loader.cpp — cgltf ile glTF 2.0 okuma ve ortak içe aktarma katmanına (ImportedModel) çevirme.

glTF, ikili tamponlara işaret eden bir JSON'dur: buffer → bufferView → accessor zinciri. Bu
zincirdeki her uzunluk/ofset güvenilmez girdi sayılıp burada doğrulanır (sparse ve sıkıştırılmış
görünümler dahil); tek bozuk indeks ya da NaN dosyayı reddeder (ya hep ya hiç).

Dönüşümler:
  - Düğüm ağacı ImportedNode'a (yerel dönüşüm, ad); mesh'ler düğümün yerel uzayında, aynı
    primitive'i kullanan düğümler aynı TriangleMesh'i paylaşır (EXT_mesh_gpu_instancing dahil).
  - İskeletli mesh varsayılan duruşta (eklemlerin dünya matrisi × ters bağlama matrisi) dünya
    uzayına çözülür; morf hedefleri düğümün/mesh'in varsayılan ağırlıklarıyla uygulanır.
  - Malzeme: pbrMetallicRoughness + KHR_materials_* → DisneyMaterial; tam geçirgen, dokusuz
    yalıtkan → Dielectric (hacim soğurması, ince duvar, dispersiyon). Dokular dosya yoluyla bağlanır
    (gömülüler doku önbelleğine yazılır) ki proje kaydı ve malzeme paneli onları görsün. Faktör ×
    doku çarpımları, normal ölçeği ve alfa kipleri türetilmiş dokuya pişirilir; motorun dokuyla
    taşıyamadığı girişlerde (vernik, sheen, emisyon dokusu, ...) doku ortalaması kullanılır ve
    uyarı verilir. KHR_texture_transform mesh UV'lerine uygulanır.
  - KHR_lights_punctual → ImportedLight, kameralar → ImportedCamera (dünya uzayında).
  - Sıkıştırma: EXT_meshopt_compression (meshoptimizer), KHR_draco_mesh_compression (Draco, derlemede
    varsa). EXT_texture_webp görüntüsü yedek PNG/JPEG'den önce seçilir (libwebp, derlemede varsa).

### `src/io/gltf_loader.h`

gltf_loader.h — glTF 2.0 (.gltf / .glb) sahne yükleyicisinin arayüzü.

loadModel ortak içe aktarma katmanını (ImportedModel) doldurur: düğüm ağacı ve adlar korunur,
aynı mesh'i kullanan düğümler geometriyi paylaşır, KHR_lights_punctual ışıkları ve kameralar
alınır, iskeletli ve morf hedefli mesh'ler varsayılan duruşlarıyla gelir. Malzemeler
pbrMetallicRoughness + KHR_materials_* uzantılarından motorun Disney/OpenPBR malzemesine (tam
geçirgen yalıtkanlarda cam malzemesine) çevrilir; faktör × doku çarpımları dokuya pişirilir,
KHR_texture_transform mesh UV'lerine uygulanır. Sıkıştırma: EXT_meshopt_compression ve
(derlemede varsa) KHR_draco_mesh_compression; WebP dokular (EXT_texture_webp) libwebp ile.

load eski düz biçimdir: her primitive dünya uzayına gömülü ayrı bir mesh. Hiyerarşiden önce
kaydedilmiş projeler parçalarını bu sırayla eşler.

### `src/io/graph_functions.cpp`

graph_functions.cpp — Döşenebilir desenler ve renk işlemleri. Bütün ızgaralar tam sayı adımlıdır ve hücre
numaraları karo boyunca sarılır; rastgelelik hücre numarasından gelir, çözünürlükten ve sıradan bağımsızdır.

### `src/io/graph_functions.h`

graph_functions.h — Düğüm grafiğinin MaterialX'te olmayan işlevleri: döşenebilir desenler (gürültü, hücre,
tuğla, örgü, çizik...) ve renk işlemleri. Desenler [0, 1]² karosunda dikişsizdir: ölçekler tam sayıya
yuvarlanır ve ızgara karo sınırında başa döner, yani pişen doku yüzeyde tekrarlanınca ek yeri görünmez.

### `src/io/imported_model.cpp`

imported_model.cpp — Köşe birleştirme, sarma yönü düzeltme ve gömülü doku önbelleği.

### `src/io/imported_model.h`

imported_model.h — Dış biçimlerden (FBX, Alembic, ...) içe aktarılan sahnenin ortak, motordan
bağımsız gösterimi ve yükleyicilerin paylaştığı yardımcılar.

Hiyerarşi korunur: her düğümün adı ve ebeveynine göre yerel dönüşümü vardır, mesh'ler düğümün
YEREL uzayındadır (dünya uzayına gömülmez). Aynı mesh'i kullanan düğümler (örnekleme/instancing)
aynı TriangleMesh'i paylaşır. meshes[i]'nin sırası dosyadaki kararlı gezinme sırasıdır; proje
dosyası parçaları bu sırayla (sourceIndex) eşler.

### `src/io/ktx2_loader.cpp`

ktx2_loader.cpp — Yerel KTX2 (Khronos Texture 2.0) ayrıştırıcı ve piksel/BC1/BC3 çözücüsü (F7.20).

### `src/io/ktx2_loader.h`

ktx2_loader.h — Yerel KTX2 (Khronos Texture 2.0) çözücüsü (F7.20).
Harici libktx/BasisU bağımlılığı olmadan KTX2 v2.0 başlığını, düzey dizinini, ZLIB
süper sıkıştırmasını ve yaygın piksel biçimlerini (R8, RG8, RGB8, RGBA8 sRGB/UNORM,
RGBA16_SFLOAT, RGBA32_SFLOAT, BC1/DXT1, BC3/DXT5) çözer.

### `src/io/mtlx_exporter.cpp`

mtlx_exporter.cpp — Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcı uygulaması (F7.17).

Malzemenin PBR ayarları (kanal, aralık, ters, renk çarpanı, tekrar ve döndürme, AO, DirectX normal,
Specular/Glossiness) standart kütüphane düğümleriyle yazılır; dokuya dokunulmaz, hesap alıcı programda
yapılır. Karşılığı olmayan özellikler MtlxExport::notes'ta sayılır, sessizce düşmez.

### `src/io/mtlx_exporter.h`

mtlx_exporter.h — Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcısı (F7.17).
OpenUSD/MaterialX SDK bağımlılığı olmadan motorun DisneyMaterial, Dielectric, Lambertian
ve Mirror malzemelerini open_pbr_surface veya standard_surface düğüm ağıyla geçerli
MaterialX 1.39 XML belgesi olarak dışa aktarır.

### `src/io/mtlx_graph.cpp`

mtlx_graph.cpp — MaterialX düğüm grafiği IR'si: değerlendirme, pişirme ve MaterialX gürültüleri.

Gürültü fonksiyonları MaterialX'in mx_noise.glsl dosyasının (Apache-2.0) C++ karşılığıdır; o dosya
Open Shading Language'in oslnoise.h'sinden uyarlanmıştır (Copyright (c) 2009-2010 Sony Pictures
Imageworks Inc., et al., BSD-3). Aynı tamsayı karması ve gradyanlarla birebir aynı değerleri verir.
HSV dönüşümleri mx_hsv.glsl'den (yine OSL opcolor.cpp kökenli).

### `src/io/mtlx_graph.h`

mtlx_graph.h — MaterialX düğüm grafiklerini değerlendiren küçük ara gösterim (IR) ve "pişirme".

MaterialX bir malzemenin girişlerini (taban rengi, pürüzlülük, ...) düğüm grafiğiyle hesaplar: doku,
renk düzeltme, karışım, gürültü, rampa. Motorun malzemesi sabit ya da doku alır. Bu modül grafiği
doku uzayında değerlendirip sonucu ya sabite (grafik UV'ye bağlı değilse) ya da bir dokuya çevirir.
Doku CPU'da ve GPU'da aynı şekilde kullanılır.

Düğümler MaterialX standart kütüphanesinin "temel" düğümleridir (genglsl'de kaynak kodla yazılmış
olanlar: add, mix, image, noise2d, ...). Standart kütüphanede alt grafikle tanımlı düğümler
(place2d, tiledimage, colorcorrect, hsvadjust, checkerboard, range, ...) mtlx_library.* tarafından
bu temel düğümlere açılır; böylece anlamları MaterialX'in kendi tanımıyla birebir aynıdır.

Sınırlar: yalnız 2B (UV) grafikler. Konum, normal, zaman gibi geometri girdisi isteyen düğümler
(noise3d, position, ...) pişirilemez; çağıran malzemenin varsayılanına döner ve uyarır.

### `src/io/mtlx_library.cpp`

mtlx_library.cpp — MaterialX standart kütüphanesini okur ve alt grafikli düğümleri temel düğümlere açar.

### `src/io/mtlx_library.h`

mtlx_library.h — MaterialX standart kütüphanesi (nodedef'ler ve alt grafik tanımları).

Düğüm grafiğindeki her düğüm bir nodedef'tir (ör. ND_multiply_color3FA). Kütüphane iki şey söyler:
  * girişlerin türü ve varsayılan değeri (yazılmamış girişler için),
  * düğümün nasıl tanımlandığı: kaynak kodlu "temel" düğüm mü (mtlx_graph.h buildPrimitive), yoksa
    başka düğümlerden kurulmuş bir alt grafik mi (place2d, tiledimage, colorcorrect, hsvadjust, ...).
Alt grafikli düğümler burada temel düğümlere açılır; böylece anlamları MaterialX'in kendi
tanımıyla aynıdır ve elle yazılmış bir eşdeğere gerek kalmaz.

MaterialX kitaplığı (MaterialXCore + MaterialXFormat) yalnız bu dosyanın .cpp'sinde kullanılır;
başlık MaterialX türü içermez.

### `src/io/mtlx_loader.cpp`

mtlx_loader.cpp — .mtlx belgesi → motor malzemesi.

Her malzeme iki geçişte okunur. Yoklama geçişinde dokuların pikseli okunmaz: grafik kurulur ve her girişin
motorun ayarlarıyla anlatılıp anlatılamayacağına bakılır (LinearMap: değer = A · doku + b). Anlatılamayanlar
için grafik gerçek görüntülerle yeniden kurulup pişirilir.

Motorun malzemesinde tek UV dönüşümü vardır. Bütün haritalar aynı dönüşümü kullanıyorsa malzemeye geçer;
kullanmıyorsa dönüşüm dokuya işlenir.

### `src/io/mtlx_loader.h`

mtlx_loader.h — MaterialX (.mtlx) malzemelerini OpenUSD olmadan okur.

Yüzey modelleri (OpenPBR, Standard Surface, glTF PBR, UsdPreviewSurface, Disney Principled, surface_unlit)
motorun malzemesine çevrilir. Dokuya giden ağ motorun kendi ayarlarıyla anlatılabiliyorsa (kanal, aralık,
ters, renk çarpanı, AO, OpenGL/DirectX normal, tekrar/döndürme/kaydırma) özgün dosya o ayarlarla bağlanır ve
malzeme panelde düzenlenebilir kalır. Anlatılamayan ağlar (gürültü, karışım, renk düzeltme) dokuya pişirilir
(mtlx_graph.h).

### `src/io/obj_loader.cpp`

obj_loader.cpp — tinyobjloader üzerine güvenli OBJ okuyucu.
Dosya güvenilmez girdi sayılır: boyut sınırları, indeks doğrulaması ve sonlu sayı
(NaN/Inf olmayan) kontrolü burada yapılır; bozuk dosya yarım değil BOŞ sonuç döner.
Çokgenler üçgen yelpazesine bölünür, köşeler malzeme kimliğine göre kovalara ayrılır.

### `src/io/obj_loader.h`

obj_loader.h — Wavefront OBJ (+ MTL) model yükleyicisinin arayüzü.
Her OBJ şekli malzeme kimliğine göre ayrı TriangleMesh'lere bölünür; MTL malzemeleri
(renk, parlaklık, PBR uzantısı, dokular, saydamlık, ışıma) motorun düzenlenebilir malzemelerine
çevrilir: DisneyMaterial, cam için Dielectric. Sahne katmanındaki içe aktarma bunu çağırır.

### `src/io/rhino_loader.cpp`

rhino_loader.cpp — Rhino .3dm → ImportedModel (openNURBS). Bkz. rhino_loader.h.

### `src/io/rhino_loader.h`

rhino_loader.h — Rhino (.3dm) yükleyicisi, openNURBS (McNeel, MIT benzeri izin) ile. Rhino 4–8
dosyalarını okur.

Rhino modeli kesin yüzeyler (NURBS çoklu yüzeyleri, ekstrüzyonlar), meshler ve SubD'ler taşır:
  • NURBS (Brep, ekstrüzyon, yüzey): Open CASCADE varsa seçilen kalitede yeniden üçgenlenir
    (STEP ile aynı kalite ayarı, normaller gerçek yüzeyden). Dosyada Rhino'nun kendi render meshi
    varsa yüz yüze karşılaştırılır; alanı tutmayan (çevrilemeyen) yüzde o mesh kullanılır.
    Open CASCADE yoksa yalnız dosyadaki render meshleri kullanılır.
  • SubD: Catmull-Clark ile kaliteye göre 2–5 kez bölünür, köşeler limit yüzeyine oturtulur.
  • Mesh: olduğu gibi (normaller ve doku koordinatlarıyla).
Yapı korunur: katman ağacı (gizli katmanlar gizli düğüm), nesne adları, bloklar (aynı bloğun
örnekleri geometriyi paylaşır), malzemeler (PBR ve klasik Rhino malzemesi, doku dosyaları ve
gömülü dokular/bitmapler), yüz başına malzeme kanalları, ışıklar (nokta/yönlü/spot/dikdörtgen/
çizgisel) ve kesme düzlemleri (ON_ClippingPlaneSurface). Malzemesiz ama nesne rengi verilmiş
nesneler o rengi alır.
Birim ve eksen dosyadan: kök düğüm metreye ve Y yukarıya çevirir (Rhino Z yukarıdır).

### `src/io/usd_convert.h`

usd_convert.h — İçe aktarıcının (usd_loader.cpp) UsdShade, UsdLux ve mesh çeviricileri, sahne
dosyası dışından gelen veriler için: Hydra render delegesi (src/hydra) aynı kuralları kullanır,
böylece bir sahne içe aktarıldığında da Hydra'dan geldiğinde de aynı malzeme, ışık ve üçgenleri verir.

Yalnız PHOTON_HAS_USD derlemesinde vardır ve pxr başlıklarını içerir (usd_loader.h'nin aksine).
Uzay: ışıklar sahnenin dünya uzayında döner, birim metre ve Y yukarı sayılır (Hydra'nın kuralı;
içe aktarıcı kendi birim/eksen düzeltmesini ayrıca uygular).

### `src/io/usd_loader.cpp`

usd_loader.cpp — OpenUSD sahnesi → ImportedModel. Yalnız PHOTON_HAS_USD ile derlenir; yoksa
model_import.cpp "desteklenmiyor" der.

Uzay kuralları: USD satır vektörü kullanır (p' = p·M, öteleme son satırda); motor sütun vektörü.
Sahne birimi ve yukarı ekseni yalnız kök düğümün dönüşümüne konur, hiyerarşideki dönüşümler
dosyadaki birimde kalır. Kameralar, ışıklar ve ortam ise "kökün ebeveyni" uzayında (metre,
Y yukarı) verilir; model_import.cpp onları grubun yerel uzayına taşır.

### `src/io/usd_loader.h`

usd_loader.h — OpenUSD (.usd, .usda, .usdc, .usdz) yükleyicisi; Pixar OpenUSD (TOST-1.0,
Apache-2.0 tabanlı) üzerine.

Sahne, USD'nin kendi birleştirmesinden (katmanlar, referanslar, yükler, varyantlar) geçmiş
haliyle okunur. Xform hiyerarşisi ve adlar korunur; birim (metersPerUnit) ve yukarı eksen
(upAxis) kök dönüşümüne konur, sahne metreye ve Y-yukarıya döner. Mesh'ler (çokgen, delikli
yüz, GeomSubset malzeme dilimleri, yüz-köşe normal ve UV), basit şekiller (küre, küp, silindir,
koni, kapsül, düzlem), yerel örnekleme (instancing, prototipler mesh paylaşır) ve PointInstancer
okunur. Malzemeler: UsdPreviewSurface ve MaterialX düğüm kimlikli OpenPBR / Standard Surface /
glTF PBR (sabitler, doku düğümleri, UV dönüşümü) birleşik Principled'a çevrilir; doğrudan doku
olmayan ağlar (renk düzeltme, karışım, gürültü, ...) MaterialX standart kütüphanesiyle pişirilir
(io/mtlx_graph.h). .mtlx dosyaları ve başvuruları USD'nin usdMtlx eklentisiyle okunur. UsdLux ışıkları
(Rect, Disk, Sphere, Cylinder, Distant, Dome) ve UsdGeomCamera kameraları da gelir.

### `src/lights/area_light.cpp`

area_light.cpp — Dikdörtgen ve üçgen alan ışıklarının örneklenmesi, pdf'i ve sınırları.

### `src/lights/area_light.h`

area_light.h — Alan ışıkları: dikdörtgen (AreaLight) ve yayıcı üçgen (TriangleLight). Disk, küre ve
silindir ışıkları shape_lights.h içinde.
Delta ışıkların aksine yüzeyleri vardır: ışınlar onlara çarpabilir, yumuşak gölge verirler.
Yüzeyde düzgün (uniform) alan örneklemesi yapılır, pdf katı açıya çevrilir. pdfLi aynı pdf'i
verir ki BSDF örneklemesi ışığa çarptığında MIS ağırlığı hesaplanabilsin.

### `src/lights/directional_light.cpp`

directional_light.cpp — Yönlü ışığın örneklenmesi.

### `src/lights/directional_light.h`

directional_light.h — Yönlü (güneş benzeri) ışık: sonsuz uzakta, paralel ışınlar.
Delta ışıktır: tek bir yönden gelir, konumu yoktur; gölge ışınları sonsuza kadar uzanır.

### `src/lights/emitter_overlap.cpp`

emitter_overlap.cpp — Eş düzlemli örtüşen yayıcıların bulunması: düzleme göre kovalama, düzlem
içinde süpürme (sweep) ve iki boyutlu ayırıcı eksen testi (SAT).

### `src/lights/emitter_overlap.h`

emitter_overlap.h — Aynı düzlemde üst üste binen yayıcı yüzeyleri sayar.
Eş düzlemli örtüşen yayıcılarda (CAD'de üst üste kopyalanmış LED'ler, aynı yere iki kez konmuş
alan ışığı) BSDF ışını yalnız birine çarpar, ışık örneklemesi ise her birini ayrı sayar: MIS
tutarsızlaşır ve enerji kaybolur (bulgu [lighting-2026-12-12]). Render bunu düzeltemez; kullanıcı
uyarılır.

### `src/lights/environment_light.cpp`

environment_light.cpp — HDRI ortam ışığının örneklenmesi ve değerlendirilmesi.

### `src/lights/environment_light.h`

environment_light.h — Sonsuz uzaktaki ortam ışığı (HDRI / gökyüzü).

Equirectangular (enlem-boylam) bir HDR görüntü sahneyi her yönden aydınlatır.
Önem örnekleme (importance sampling) için görüntünün parlaklık × sin(θ)
dağılımından 2B bir CDF kurulur: parlak pencereler/güneş daha sık seçilir,
böylece aynı örnek sayısında çok daha az gürültü olur.

### `src/lights/ies.cpp`

ies.cpp — IES LM-63 ayrıştırıcı ve çift doğrusal profil okuması.

### `src/lights/ies.h`

ies.h — IES LM-63 fotometrik profilleri: gerçek bir armatürün yönlere göre ışık
şiddeti dağılımı (üreticilerin yayımladığı .ies dosyaları). Spot ışığına "gerçek lamba"
karakteri verir: duvarda yelpaze desenleri, sert/yumuşak huzme kenarı.

C tipi fotometri: dikey açı γ armatürün ekseninden (0° = nadir, aşağı; 180° = yukarı),
yatay açı φ eksen etrafında. Dosya simetriyi son yatay açıyla bildirir: 0 → eksenel
simetrik, 90 → dörtte bir, 180 → iki taraflı, 360 → tam.

### `src/lights/light.h`

light.h — Tüm ışık kaynaklarının ortak arayüzü (Light) ve örnek sonucu (LightSample).
Path tracer her yüzey noktasında bir ışık seçip sampleLi ile ona doğru bir yön örnekler
(next-event estimation, NEE). Tahminci: f · Li · |cos θ| / pdf. Bu yüzden pdf'in KATI AÇI
(solid angle, sr⁻¹) cinsinden olması şart; alan ışıkları kendi alan pdf'lerini çevirip verir.

### `src/lights/light_bounds.cpp`

light_bounds.cpp — Işık sınırlarının önem tahmini ve birleşimi (PBRT-v4 LightBounds,
DirectionCone::Union). Açılar "kısıtlı çıkarma" ile hesaplanır: θ' = max(0, θw − θo − θb),
yani noktaya giden yönün, koninin ve sınır kutusunun gördüğü açının en iyimser farkı.

### `src/lights/light_bounds.h`

light_bounds.h — Sınırlı bir ışığın (ya da ışık grubunun) uzaysal ve yönsel özeti:
kutu, toplam güç ve yayım yönlerinin konisi (Conty & Kulla 2018, PBRT-v4 §12.6.3).

Işık BVH'si her düğümde bunu tutar; bir yüzey noktası için importance() "bu gruptaki ışıklar
buraya en fazla ne kadar ışık gönderebilir"in ucuz bir tahminidir: güç / uzaklık², noktanın
yayım konisine ne kadar dışında kaldığına ve alıcının normaline göre kısılmış. Seçim olasılığı
buna orantılı olunca yakındaki, bize bakan, güçlü ışık grupları daha sık örneklenir.

### `src/lights/light_sampler.cpp`

light_sampler.cpp — Kapsamlı ışık seçimi ve ışık BVH'si (kurulum: kovalı maliyet, PBRT-v4
BVHLightSampler::EvaluateCost; seçim: önem oranlı iniş; pmf: bit izi).

### `src/lights/light_sampler.h`

light_sampler.h — Işık seçimi: bir yüzey noktasında hangi ışığa gölge ışını atılacağı.

İki mod:
 * Kapsamlı (≤ 33 aday): her ışığın o noktaya tahmini katkısı (Light::importance) hesaplanır,
   olasılık %85 orantılı + %15 düzgün tabandır. Az ışıkta en isabetli seçim (vitrin sahnesinde
   düzgün seçime göre relMSE yarıya inmişti).
 * Işık BVH'si (çok ışık): Conty & Kulla 2018 / PBRT-v4 BVHLightSampler. Sınırlı ışıklar
   (alan, üçgen, nokta, spot) güç + yön konisi özetli bir ağaçta toplanır; seçim kökten yaprağa
   iner, her düğümde iki çocuktan biri LightBounds::importance oranında seçilir. Maliyet
   O(log N): binlerce yayıcı üçgenli LED şerit, neon tabela ya da ekran da temiz örneklenir.
   Sonsuz ışıklar (ortam, güneş) ağacın dışında, ağacın kendisiyle birlikte en üstte seçilir.

MIS için aynı dağılımın pmf'i lazım: BSDF ışını bir ışığa çarpınca önceki köşenin bağlamıyla
pmf(i) hesaplanır. BVH'de ışığın kökten yaprağa giden yolu (bit izi) saklanır; pmf O(derinlik).

### `src/lights/point_light.cpp`

point_light.cpp — Nokta ışığın örneklenmesi ve toplam gücü.

### `src/lights/point_light.h`

point_light.h — Nokta ışık: tek bir noktadan her yöne eşit ışıyan delta ışık.
İdeal bir kavramdır (sonsuz küçük kaynak): keskin gölge verir, kameraya görünmez.

### `src/lights/shape_lights.cpp`

shape_lights.cpp — Disk, küre ve silindir ışıklarının örneklemesi, pdf'leri ve sınırları.

### `src/lights/shape_lights.h`

shape_lights.h — Tam şekilli alan ışıkları: disk (elips), küre ve silindir (tüp). Hepsi düzgün
Lambert yayıcıdır (radyans L her yönde aynı) ve sahnede kendi analitik şekilleriyle (Disk,
Sphere, Cylinder) kesişilir; NEE ile BSDF isabeti aynı yüzeyi görür, MIS tutarlıdır.

  Disk:     tek ya da iki yüzlü; alanda düzgün örnekleme.
  Küre:     dışa ışır; alıcıdan görülen koni içinde katı açıda düzgün örnekleme (PBRT-v4).
  Silindir: yan yüzey dışa ışır, uçlar ışımaz (USD CylinderLight); alıcının gördüğü yarım
            tüpte (görünür açı aralığı) alanda düzgün örnekleme.

### `src/lights/sky_model.cpp`

sky_model.cpp — Nishita tek saçılmalı gökyüzü ve NOAA güneş konumu.

### `src/lights/sky_model.h`

sky_model.h — Fiziksel gökyüzü (Nishita 1993, tek saçılma) ve güneş konumu.

Atmosfer küresel kabuktur: Rayleigh (hava molekülleri, mavi gök), Mie (aerosol/pus,
güneş çevresindeki parlak hale) ve ozon (alacakaranlığın mavisi; yalnız soğurur).
Her bakış yönü için ışın atmosfer boyunca yürünür; her adımda güneşten gelen ışığın
oraya kadar ve oradan göze kadar zayıflaması (Beer–Lambert) ile saçılma faz
fonksiyonları çarpılıp toplanır. Sonuç equirect bir HDR görüntüdür; güneş diski ayrı
döner (EnvironmentLight onu koni olarak örnekler: keskin, gürültüsüz gölgeler).
Kaynaklar: Nishita vd. 1993; Scratchapixel "Simulating the Colors of the Sky";
Bruneton & Neyret 2008 (ozon profili); Blender Cycles Nishita gök dokusu.

### `src/lights/spot_light.cpp`

spot_light.cpp — Spot ışığın koni düşüşü, IES profili ve örneklenmesi.

### `src/lights/spot_light.h`

spot_light.h — Spot ışık: tek noktadan bir koni içine ışıyan delta ışık (projektör,
ray spot, el feneri). Koni kenarı yumuşatılabilir; isteğe bağlı IES profili gerçek bir
armatürün açısal dağılımını verir. Koni 180° ise yalnız IES dağılımı kullanılır.

### `src/main.cpp`

main.cpp — photon_render: arayüzsüz (komut satırı) renderer ve ölçüm aracı.

  photon_render sahne.photon  [--out sahne.png] [--spp 256] [--res 1920x1080]
  photon_render sahne.photonpack [...]          (kendi kendine yeten paket)
  photon_render model.obj     [...]               (stüdyo ışığı + otomatik kadraj)
  photon_render --cornell     [...]
Çözünürlük, örnek sayısı, gürültü giderme, gürültü eşiği, süre sınırı ve biçim: komut satırı, yoksa
projede kayıtlı olan (uygulamanın Render penceresi), yoksa 1280x720 @ 64 PNG (scene/render_job.h).
Başka bilgisayarda render (paket her şeyi içinde taşır):
  photon_render sahne.photon --pack sahne.photonpack   (model dosyası da olur; çıkış 3: eksik dosya var)
  photon_render sahne.photonpack --info                (özet; render etmez)
  photon_render sahne.photonpack --frames 0-119 [--resume]   (kamera animasyonu: sahne.0000.png …;
    0-119x2 iki karede bir, 37 tek kare, all bütün iz; birkaç bilgisayar aralığı bölüşebilir)
  photon_render sahne.photonpack --frames all --video film.mp4   (kareler bitince MP4)
  photon_render kareler/ --video film.mp4 [--fps 24]             (hazır kare klasörü → MP4)
Ek seçenekler: --threads N, --denoise, --no-denoise, --bounces N, --stats stats.json,
  --noise 0.02 (uyarlamalı örnekleme: göreli hata hedefi), --min-spp N,
  --clamp 10 (dolaylı parlama sınırı), --time SN (süre sınırı; ilerlemeli render),
  --filter box|triangle|gaussian|blackman-harris, --filter-width PİKSEL,
  --sampler blue-noise|sobol (örnekleme deseni; varsayılan mavi gürültü),
  --seed N (örnekleme tohumu; aynı tohum aynı görüntü, kare dizisinde kare numarası),
  --fnumber 8 --shutter-speed 1/125 --iso 100 (fotoğrafik pozlama; bu üçlü 0 EV'dir),
  --passes (çok katmanlı EXR: ışık geçişleri, derinlik, konum, ID'ler, albedo, normal),
  --device auto|cpu|cuda:0 (render cihazı), --list-devices (makinedeki cihazlar)
  photon_render --hydra sahne.usda [--camera /Kamera] [...]
    (USD sahnesi Hydra üzerinden: UsdImaging → hdPhoton; usdview/Solaris ile aynı yol)
  photon_render --vol-to-vdb yogunluk.vol cikti.vdb [ızgara-adı]
    (Mitsuba .vol yoğun ızgarası → OpenVDB; referans sahneleri iki motorda aynı veriyle kurulur)
stats.json: süre, örnek sayısı, Mray/s (milyon birincil ışın / saniye).
Render, uygulamanın son render'ıyla aynı yoldan geçer: RenderDevice + RenderSession (Final).
Çıkış kodu: 0 tamam, 1 hata, 2 yanlış kullanım, 3 paket yazıldı ama eksik dosya var.

### `src/materials/dielectric.cpp`

Cam malzemesinin uygulaması. Pürüzsüz cam: Fresnel olasılığıyla delta yansıma ya da
Snell kırılması. Pürüzlü cam: PBRT-v4 DielectricBxDF'nin birebir karşılığı
(genelleştirilmiş yarı vektör, mikro-yüzey TIR, Walter 2007 Jacobian'ı, VNDF örnekleme).
Hepsi yerel gölgeleme çerçevesinde hesaplanır: +z = dışarı bakan gölgeleme normali.

### `src/materials/dielectric.h`

Cam / şeffaf dielektrik malzeme. Pürüzsüz (roughness ≈ 0) hali delta yansıma +
kırılma; pürüzlü hali GGX mikro-yüzey BSDF'si (PBRT-v4 DielectricBxDF, Walter 2007).

### `src/materials/disney.cpp`

Principled BSDF (Disney 2012/2015 parametreleri, OpenPBR tarzı enerji korunumlu katmanlar):
EON difüz (Portsmouth 2025), GGX speküler (anizotrop olabilir), Charlie sheen, ince-yüzey
difüz geçirgenlik ve clearcoat. Örnekleme Heitz 2018 görünür normalleri (VNDF) ile.
Katmanlar albedo ölçeklemeyle birleşir (Kulla–Conty 2017): üstteki lob ne kadar yansıtırsa
alttaki o kadar az ışık alır; beyaz plastik fırın testinde ≈ 1 yansıtır (Burley difüzü yatay
açıda %50'ye varan enerji yaratıyordu).
Üretim eklemeleri: metal kenar tonu (F82), çoklu saçılma enerji telafisi (Turquin
2019), ince film girişimi, metalik boya pulları ve rastgele yürüyüş SSS lobu.

### `src/materials/disney.h`

Disney Principled BRDF malzemesinin arayüzü: parametreler (metallic, roughness, specular,
clearcoat, sheen, anizotropi, difüz geçirgenlik) ve doku haritaları. Matematik disney.cpp'de.

### `src/materials/eon.h`

eon.h — Enerji korunumlu Oren–Nayar difüz BRDF'si (EON; Portsmouth, Kutz, Hill 2025,
JCGT 14(1), OpenPBR 1.1 ve MaterialX'in "base_diffuse_roughness" modeli).

Pürüzlü difüz yüzeyler (kil, beton, kadife, ay yüzeyi) Lambert'ten daha "düz" görünür:
ışığa bakan kenarlar kararmaz, ters tarafta geri saçılma olur. Klasik Oren–Nayar bunu tek
saçılma için verir ama mikro-yüzeyler arası çoklu saçılmayı atar: beyaz yüzey enerji kaybeder.
EON iki parçadır:
  f_ss: Fujii'nin iyileştirilmiş Oren–Nayar'ı (FON), analitik albedosu E_FON(μ) bilinir;
  f_ms: kaybolan (1 − E_FON) payını geri getiren, karşılıklı (reciprocal) bir telafi lobu.
Sonuç: ρ = 1'de her açıda ve pürüzlülükte albedo tam 1. r = 0'da Lambert'e eşittir.
Tüm vektörler yerel çerçevede (+z = normal), wi.z > 0 ve wo.z > 0 varsayılır.

### `src/materials/fresnel.h`

fresnel.h — Gelişmiş Fresnel modelleri: karmaşık indisli iletken (metal), F82-tint
(OpenPBR'ın metal kenar tonu), Gulbrandsen'in sanatçı dostu metal ters çevirmesi ve
ince film girişimi (Airy toplamı). Hepsi kutuplanmamış ışık için (s ve p ortalaması).
Kaynaklar: Born & Wolf §1.5 ve §13.4; Gulbrandsen 2014 (JCGT 3(4)); Kutz, Hasan,
Edmondson 2021 "Novel aspects of the Adobe Standard Material" (F82); Belcour & Barla
2017 "A Practical Extension to Microfacet Theory for the Modeling of Varying Iridescence".

### `src/materials/hair_bsdf.cpp`

hair_bsdf.cpp — Chiang et al. 2016 / PBRT-v4 fiziksel saç ve kürk BSDF uygulaması.

### `src/materials/hair_bsdf.h`

hair_bsdf.h — Chiang et al. 2016 / PBRT-v4 fiziksel saç ve kürk BSDF'i (HairMaterial).

R (yansıma), TT (geçirme), TRT (iç yansıma + geçirme) ve TRRT+ (sonsuz geometrik seri)
loblarını boyuna M_p (değiştirilmiş Bessel I_0) ve azimutal N_p (kırpılmış lojistik dağılım)
ile enerji korunumlu biçimde modeller. Melanin, doğrudan renk (Chiang ters çevirmesi) veya
ham soğurma katsayısı σ_a ile parametrelendirilebilir.

### `src/materials/label.cpp`

label.cpp — Etiket görüntüsü yükleme ve nesne uzayındaki etiket ekseni. Bkz. label.h.

### `src/materials/label.h`

label.h — Etiketler (logo, çıkartma, ürün etiketi): bir malzemenin üstüne düzlemsel izdüşümle
konan görüntü katmanları (KeyShot "Labels", V-Ray "Decal").

Etiket malzemeye aittir ve parçanın NESNE uzayında tanımlıdır: merkez, yüzey normali (izdüşüm
doğrultusu), yukarı yönü ve genişliği. Böylece parça taşınınca etiket onunla gider; aynı malzemeyi
paylaşan parçaların her biri etiketi kendi uzayında alır. Render derlemesi (scene_graph) etiketli
malzemeyi parçanın dünya dönüşümüyle LabeledMaterial'a (labeled_material.h) sarar.

Görüntünün alfası kapsamadır: saydam yerde alttaki malzeme görünür. Etiket yüzeyi kendi malzemesidir
(kâğıt, metal folyo: pürüzlülük / metaliklik / speküler); alttaki cam ya da boya etikete karışmaz.

### `src/materials/labeled_material.cpp`

labeled_material.cpp — Etiket izdüşümü ve kesişimde malzeme seçimi. Bkz. labeled_material.h.

### `src/materials/labeled_material.h`

labeled_material.h — Etiketli malzemenin render hali: alttaki malzeme + dünya uzayına taşınmış
etiket izdüşümleri. SceneGraph derlemesi, etiketi olan her parça için bir tane kurar.

Nasıl çalışır: kesişim anında (Scene::intersect → Material::resolveAt) noktanın her etiketteki
kapsaması hesaplanır ve nokta ya bir etiketin yüzeyine ya alttaki malzemeye atanır. Kısmi
kapsamada (yumuşak alfa kenarı, yarı saydam etiket) seçim noktanın karmasıyla rastgeledir:
beklenen değer "üstüne koyma" (over) karışımının kendisidir (PBRT-v4 MixMaterial ile aynı yol).
Bu yüzden etiket her malzemenin üstüne konabilir (cam şişe, krom, kumaş) ve integratör tek bir
BSDF görür; delta loblar, ortam takibi ve geçirgen gölgeler alttaki malzemede olduğu gibi kalır.

### `src/materials/lambertian.cpp`

lambertian.cpp — Lambert BRDF'in örneklenmesi, değerlendirilmesi ve pdf'i.

### `src/materials/lambertian.h`

lambertian.h — Lambert (ideal mat/dağınık) malzeme: ışığı her yöne eşit saçar.
BRDF sabittir: f = albedo / π. İsteğe bağlı 'emission' ile yüzey ışık da yayabilir
(sahne yayıcı mesh'leri MeshLight olarak ışık listesine ekler).

### `src/materials/material.h`

Malzeme (BSDF) arayüzü: sample / eval / pdf / emitted. Tüm malzemeler bunu uygular.
Yön kuralı PBRT ile aynı: wo ve wi yüzeyden DIŞARI bakar, birim uzunluktadır.

### `src/materials/microfacet.cpp`

microfacet.cpp — Ön hesaplı enerji tabloları: GGX yönlü albedosu E(μ, α) (çoklu saçılma
telafisi), Schlick Fresnel'li ayrıştırması E_a / E_b ve ortalamaları (katman enerji
korunumu), Charlie sheen albedosu E_sh(μ, r). Hepsi ilk kullanımda bir kez, deterministik
tabakalı integrasyonla kurulur (birkaç on ms).

### `src/materials/microfacet.h`

Trowbridge-Reitz (GGX) mikro-yüzey yardımcıları: dağılım D, Smith gölgeleme G
ve görünür normal (VNDF) örneklemesi. Disney ve Dielectric aynı kodu kullanır.
Tüm vektörler yerel gölgeleme çerçevesindedir: +z = yüzey normali.
Kaynaklar: Walter vd. 2007 (GGX), Heitz 2014 (Smith), Heitz 2018 (VNDF), PBRT-v4 §9.6.

### `src/materials/mirror.cpp`

mirror.cpp — Delta yansıma: wi = yansıma(wo), ağırlık = reflectance.

### `src/materials/mirror.h`

mirror.h — Mükemmel ayna: gelen ışık tek bir yöne (yansıma yönüne) gider.
BRDF bir Dirac deltasıdır: isDelta() true, eval/pdf 0 döner, ışık yalnız sample() ile izlenir.

### `src/materials/pbr_maps.cpp`

pbr_maps.cpp — Kanal ayırma ve yükseklikten normal üretme.

### `src/materials/pbr_maps.h`

pbr_maps.h — PBR iş akışları: dokuların nasıl okunacağı (kanal, aralık, normal biçimi), Specular/Glossiness
ve taban dışındaki haritalar (AO, kabartma, vernik, geçirgenlik...). DisneyMaterial ve MaterialPreset aynı
yapıyı taşır; CPU, Vulkan ve gerçek zamanlı görünüm aynı değerleri okur.

### `src/python/photon_c.cpp`

photon_c.cpp — PhotonEngine C99/C++ ABI uygulaması (bkz. photon_c.h).

### `src/python/photon_c.h`

photon_c.h — PhotonEngine için kararlı C99/C++ ABI arayüzü (Python ctypes / dış betikler).
Tüm fonksiyonlar extern "C" bağlantısı kullanır ve C++ istisnalarını sınırda yakalar.
Hata durumunda 0 (veya NULL) döner; ayrıntı photon_last_error() ile okunur.

### `src/samplers/blue_noise_sampler.cpp`

blue_noise_sampler.cpp — Morton sıralı, indeksi Owen karıştırmalı Sobol örnekleyicinin uygulaması
(Ahmed & Wonka 2020; pbrt-v4 ZSobolSampler'ın hash tabanlı Owen karıştırmalı karşılığı).
Sobol'ün ilk iki boyutu her "boyut çifti" için yeniden kullanılır (dolgu); boyut çiftleri
arasındaki bağ, boyuta özgü indeks karıştırması ve Owen tohumlarıyla koparılır.

### `src/samplers/blue_noise_sampler.h`

blue_noise_sampler.h — Mavi gürültü dağılımlı Sobol örnekleyici (Ahmed & Wonka 2020,
"Screen-Space Blue-Noise Diffusion of Monte Carlo Sampling Error via Hierarchical Ordering of
Pixels"; pbrt-v4 ZSobolSampler ve Cycles "Blue-Noise" örnekleme deseniyle aynı fikir).

SobolSampler her piksele bağımsız bir karıştırma verir: piksellerin hataları ilişkisizdir, yani
görüntüdeki gürültü "beyaz"dır (her uzamsal frekansta eşit enerji). Burada ise bütün görüntü TEK
bir Sobol dizisini paylaşır: pikseller Morton (Z) eğrisi sırasına dizilir ve her piksel dizinin
ardışık bir bloğunu alır. Komşu 2×2, 4×4, ... piksel blokları dizinin hizalı bloklarına denk
geldiği için örnekleri birlikte de iyi tabakalanmış bir ağ oluşturur; komşu piksellerin hataları
birbirini götürür ve hata yüksek frekanslara ("mavi gürültü") itilir. Göz ve gürültü giderici
(OIDN) yüksek frekanslı hatayı çok daha kolay eler: aynı örnek sayısında, aynı piksel başına
varyansla görüntü belirgin biçimde daha temiz görünür. Piksel başına yakınsama aynı kalır
(her piksel yine bir (0, k, 2)-ağı alır).

Z eğrisinin kendi düzeni görüntüde ızgara izi bırakmasın diye Morton indeksi boyut başına
Owen karıştırmasından geçer: her bit, üstündeki bitlere bağlı bir yazı-turayla çevrilir.
Hizalı bloklar hizalı kalır (ağ özelliği bozulmaz), blok içindeki sıra rastgele olur.

Kısıt: sıralama piksel başına örnek bütçesini (2^k) baştan bilmek ister; dizi sonradan
uzatılamaz. Bu yüzden iki kip vardır (Cycles'ın "Pure" ve "First" kipleri gibi):
  * bütçe = N (son render):   ilk 2^ceil(log2 N) örnek mavi gürültülü dizidendir.
  * bütçe = 1 (viewport):     yalnız ilk örnek mavi gürültülüdür (etkileşimde 1 örnek + gürültü
                              giderme tam da bunun en çok işe yaradığı yerdir).
Bütçeyi aşan örnekler piksel başına Owen-Sobol'a (SobolSampler) düşer; ilerlemeli render
sınırsız sürebilir ve yansız kalır.

### `src/samplers/independent_sampler.cpp`

independent_sampler.cpp — Bağımsız örnekleyici: her sayı PCG32'den doğrudan gelir.
En basit ve yansız seçenek; ama noktalar kümelenebilir/boşluk bırakabilir, bu yüzden
gürültü N örnekte ~1/√N hızında azalır (düşük tutarsızlıklı dizilerden daha yavaş).

### `src/samplers/independent_sampler.h`

independent_sampler.h — Bağımsız (beyaz gürültü) örnekleyici; referans/test için temel çizgi.

### `src/samplers/sampler.h`

sampler.h — Soyut örnekleyici arayüzü: Monte Carlo integrali için [0,1) sayıları üretir.
Bir piksel örneği bir "yol"dur ve her get1D/get2D çağrısı o yolun bir sonraki boyutunu
(piksel jitter, lens, BSDF yönü, ışık seçimi, Rus ruleti...) besler. İyi örnekleyici bu
boyutların her birinde noktaları düzgün yayarak aynı örnek sayısında daha az gürültü verir.
Kullanım: startPixel(x,y) → her örnek için startSample(i) → get1D/get2D çağrıları.

### `src/samplers/sobol_bits.h`

sobol_bits.h — Sobol örnekleyicilerinin ortak bit işlemleri: bit ters çevirme, Sobol'ün ilk iki
boyutu (bayt tablolu), Laine–Karras (Owen) karıştırması ve tamsayı karmaları.
SobolSampler (piksel başına bağımsız karıştırma) ve BlueNoiseSampler (Morton sıralı, hatayı
ekran uzayında mavi gürültü olarak dağıtan) aynı yapı taşlarını buradan alır; işlevler
satır içidir (örnekleyici render süresinin ölçülebilir bir payıdır).

### `src/samplers/sobol_sampler.cpp`

sobol_sampler.cpp — Burley 2020 hash tabanlı Owen karıştırmalı Sobol örnekleyicisinin uygulaması.
Yalnızca Sobol'ün ilk iki boyutu kullanılır (bit ters çevirme + Pascal üçgeni
üreteci); daha yüksek boyutlar her çağrıda bağımsız karıştırma ile "dolgu" yapılır.

### `src/samplers/sobol_sampler.h`

sobol_sampler.h — Owen-karıştırmalı Sobol örnekleyici (Burley 2020, "Practical Hash-based Owen
Scrambling", JCGT 9(4)). Her piksel ve her boyut için bağımsız karıştırılmış,
ilerlemeli (progressive) render'da her ön-ek (1, 2, 4, ... örnek) iyi tabakalanmış
düşük-tutarsızlıklı (low-discrepancy) noktalar üretir. Durum yalnızca
startPixel/startSample ile belirlenir: aynı (piksel, örnek, boyut) hep aynı sayıyı verir.

### `src/samplers/stratified_sampler.cpp`

stratified_sampler.cpp — Tabakalı (jittered) örnekleme: [0,1)² alanı nx × ny eşit hücreye
(tabaka/stratum) bölünür; i. örnek i. hücreye düşer ve hücre içinde rastgele kaydırılır.
Böylece N örnek alanı kümelenmeden kaplar; varyans bağımsız örneklemeden asla büyük
olmaz, düzgün integrandlarda belirgin biçimde küçülür (PBRT 4. baskı, bölüm 8.5).

### `src/samplers/stratified_sampler.h`

stratified_sampler.h — Tabakalı (jittered) örnekleyici: alanı nx × ny hücreye bölüp her
hücreye bir örnek düşürür. Örnek sayısı nx·ny ile sabittir; sayı önceden bilinmeyen
ilerlemeli render'da Owen-karıştırmalı Sobol daha uygundur.

### `src/scene/arrange.cpp`


### `src/scene/arrange.h`

arrange.h — Sahnedeki nesneleri dizme yardımcıları: hizalama, eşit aralıklı dağıtma, dizi (sıra,
ızgara, çember) ve taşırken komşulara yapışma (akıllı kılavuzlar). Hepsi sınır kutuları ve dünya
matrisleri üzerinde saf işlevlerdir (arayüz yok); uygulama ui_arrange.cpp'de kullanır.

### `src/scene/camera_animation.cpp`

camera_animation.cpp — Hermite ara değerleme ve JSON.

### `src/scene/camera_animation.h`

camera_animation.h — Kamera animasyonu: zamana bağlı anahtar kareler ve ara değerleme.

Bir iz (track), kameranın göz noktası, baktığı nokta, görüş açısı ve odak değerlerini
anahtar karelerde tutar. Aradaki kareler zamana göre parametrelenmiş kübik Hermite eğrisiyle
bulunur. Teğetler Catmull-Rom kuralıyla komşu anahtarlardan gelir:
  m_i = (p_{i+1} − p_{i−1}) / (t_{i+1} − t_{i−1})
Bu, düzensiz aralıklı anahtarlarda bile hızı sürekli (C¹) tutar; ilk ve son anahtarda teğet
sıfırdır, yani hareket yumuşak başlar ve yumuşak durur ("ease in/out"). Doğrusal mod da var
(mimari yürüyüşlerde sabit hız için).

Kaynaklar: uygulamada kullanıcının eklediği anahtarlar, kayıtlı kameralardan üretilen tur ve
FBX'ten gelen kamera animasyonu (her kare örneklenir). Proje ve paket dosyasında saklanır.

### `src/scene/cornell_box.h`

cornell_box.h — Klasik Cornell kutusu test sahnesini SceneGraph'a kuran yardımcılar.
555 birimlik kutu: kırmızı/yeşil yan duvarlar renk taşmasını (color bleeding), cam küre
kırılma ve kostikleri, altın küre metal BRDF'i, ayna kutu yansımaları sınar.

### `src/scene/dcc_convert.cpp`

dcc_convert.cpp — DCC araçlarını bulma, dışa aktarma betikleri ve önbellek.

### `src/scene/dcc_convert.h`

dcc_convert.h — 3ds Max (.max), Maya (.ma/.mb) ve Blender (.blend) dosyalarını doğrudan açma.

Bu biçimler ya kapalıdır (.max, .mb: yalnız Autodesk'in kendi yazılımı okuyabilir) ya da
uygulamanın iç veri yapısıdır (.blend). Güvenilir tek yol, dosyayı yazan uygulamanın kendisidir:
makinede kuruluysa onun komut satırı aracı arka planda (pencere açmadan) dosyayı açar ve FBX'e
aktarır; PhotonEngine o FBX'i okur. Kullanıcı açısından sonuç "doğrudan açmak"tır:
  Blender  : blender -b dosya.blend --factory-startup --python betik.py -- çıktı.fbx
  Maya     : mayapy betik.py dosya.ma çıktı.fbx
  3ds Max  : 3dsmaxbatch betik.ms -sceneFile dosya.max -mxsString out:çıktı.fbx
Dışa aktarma ayarları DCC eklentileriyle aynıdır (dokular gömülü, kameralar, ışıklar, pişirilmiş
animasyon, Y yukarı). Sonuç kullanıcı veri klasöründeki dcc_cache'te tutulur (yol + boyut +
değişme zamanı karması): aynı dosya ikinci kez açılınca DCC yeniden çalıştırılmaz.

Araç yeri: önce ortam değişkeni (PHOTON_BLENDER, PHOTON_MAYAPY, PHOTON_3DSMAXBATCH), sonra
standart kurulum klasörlerinin en yeni sürümü (Windows: Program Files; macOS: /Applications;
Linux: PATH ve /usr/autodesk).

### `src/scene/document.cpp`

document.cpp — Işık/ortam tanımlarından render nesneleri ve stüdyo preset'leri.

### `src/scene/document.h`

document.h — Kullanıcının düzenlediği ışık ve ortam tanımları ("belge" verisi).

Arayüz Light/EnvironmentLight nesnelerini doğrudan değiştirmez; bu sade,
kopyalanabilir tanımları (LightDesc, EnvironmentDesc) düzenler. Her sahne
derlemesinde tanımlardan yeni, değişmez render nesneleri üretilir. Böylece
geri al, proje kaydetme ve render thread'i güvenliği kendiliğinden çözülür.

### `src/scene/explode.cpp`

explode.cpp — Patlatılmış görünüm hesabı (bkz. explode.h).

Her uygulamada: (1) alt ağaçtaki eski ötelemeler çıkarılır (birleşik hal), (2) her düğümün kendi
geometrisinin ve alt ağacının dünya kutusu bir kez ölçülür, (3) her birimin TOPLAM dünya kayması
D hesaplanır, (4) birimin kendi ötelemesi D eksi en yakın birim atasının D'si olur ve ebeveynin
doğrusal kısmının tersiyle ebeveyn uzayına çevrilir. Böylece iç içe birimler (Kademeli seviye,
alt parçası olan parçalar) kaymayı iki kez almaz.

### `src/scene/explode.h`

explode.h — Patlatılmış görünüm: montajın parçalarını merkezden ya da bir eksen boyunca ayırır.

Patlatma bir montaj grubunun (kök) ayarıdır (SceneNode::explode). Uygulamak, hareket eden her
düğümün localTransform'una ebeveyn uzayında bir öteleme ekler ve bunu SceneNode::explodeOffset'te
hatırlar: render, seçim, gizmo ve GPU modları ayrı bir şey bilmeden patlatılmış hali görür; öteleme
her zaman geri çıkarılabildiği için kullanıcı patlatılmış bir parçayı taşısa bile birleşik konumu
bozulmaz. Merkezler her uygulamada birleşik halde ölçülür, sonuç yalnız ayarlara bağlıdır.

Kural: bir patlatma kökü tüm alt ağacının sahibidir. Kök uygulanınca alt ağaçtaki eski ötelemeler
kaldırılır ve iç içe kökler kapatılır (iç içe patlatma için "Kademeli" seviye vardır).

### `src/scene/image_styles.cpp`

image_styles.cpp — Hazır görüntü stilleri, kullanıcı stillerinin dosyası ve küçük resimleri.

### `src/scene/image_styles.h`

image_styles.h — Tek tıkla uygulanan görüntü stilleri (KeyShot'ın "Image Styles"ı, Lumion'un stilleri):
ton eğrisi + görüntüleyici ayarları. Pozlamaya dokunmaz: o sahnenin ışığına bağlıdır, stil değil.

### `src/scene/light_mix.cpp`

light_mix.cpp — Işık karışımının kanalları, nötr sahne kopyası ve kazançların ışıklara işlenmesi.

### `src/scene/light_mix.h`

light_mix.h — Canlı ışık karışımı: ışıkların şiddeti ve rengi render sırasında, birikimi
sıfırlamadan ayarlanır (Corona ve V-Ray'in "LightMix"i). Her ışık (ya da aynı EXR grubundaki
ışıklar) bir kanaldır; viewport her kanalı ayrı biriktirir ve ekrandaki görüntü
Σ kazanç · kanal olur. Kazançlar belgede durur (LightDesc::mixGain / mixTint,
EnvironmentDesc::mixGain): karışım kapalıyken, son render'da ve CLI'da ışığa çarpan olarak
girer, yani her yol aynı görüntüyü verir.

### `src/scene/look.cpp`

look.cpp — Varyasyonları kaydetme, uygulama ve toplu render dosya adları. Bkz. look.h.

### `src/scene/look.h`

look.h — Varyasyonlar: sahnenin kaydedilmiş varyasyonları (KeyShot'ta Studio, Material Variation
ve Model Set'in karşılığı).

Ürün görselinde aynı model birkaç renk seçeneğiyle, bazı parçaları açık/kapalı, farklı kamera ya da
ışıkla render edilir. Varyasyon bunların anlık kaydıdır: hangi kısımları (malzemeler, görünürlük,
kamera, ortam + ışıklar) içerdiği seçilir, uygulanınca yalnız o kısımlar değişir. Toplu render her
varyasyonu sırayla ayrı dosyaya yazar.

Düğümler kimlikle (uid) eşlenir: sonradan silinen parçalar atlanır, sonradan eklenenler olduğu gibi
kalır. Malzemeler varyasyona kopyalanır (aynı malzemeyi paylaşan parçalar kopyada da paylaşır):
varyasyon kaydedildikten sonra sahnede yapılan düzenleme onu değiştirmez.

### `src/scene/ltc_lut.cpp`

ltc_lut.cpp — Heitz 2016 GGX LTC1/LTC2 64×64 tablo üretici ve analitik dikdörtgen alan
ışığı integratörü (ufuk kırpma + Baum 1989 vektör form faktörü).

### `src/scene/ltc_lut.h`

ltc_lut.h — Heitz 2016 Linearly Transformed Cosines (LTC) 64×64 GGX tabloları ve
analitik dikdörtgen alan ışığı değerlendiricisi (Gerçek Zamanlı Viewport v2).

LTC1 (64×64 RGBA32F): M⁻¹ matrisinin normalize 4 katsayısı (a, b, c, d):
    M⁻¹ = [ a  0  b ]
          [ 0  c  0 ]
          [ d  0  1 ]
LTC2 (64×64 RGBA32F): yönlü albedo ve Fresnel ayrımı (norm, fresnel, 0, 1):
    specular ≈ (F0 * norm + (1 - F0) * fresnel) * ltcIntegrate(M⁻¹)
Tablo koordinatları (Heitz 2016):
    u = roughness ∈ [0, 1],  v = sqrt(1 - cosTheta) ∈ [0, 1].

### `src/scene/material_graph.cpp`

material_graph.cpp — Düğüm tanımları, grafik işlemleri (bağ, silme, yerleşim, JSON) ve malzemeye uygulama.
Hesap ve pişirme material_graph_bake.cpp'de, hazır grafikler material_graph_templates.cpp'dedir.

### `src/scene/material_graph.h`

material_graph.h — Malzeme düğüm grafiği: doku, desen, renk ve değer düğümleri birbirine bağlanır, sonuç
malzemenin doku yuvalarına gider. Grafik malzemeyle birlikte taşınır (proje, kütüphane, .photonmat) ve hep
düzenlenebilir kalır; render motoru ise grafiği hiç görmez: sonuçlar dokuya pişirilir, CPU, GPU ve gerçek
zamanlı görünüm onları sıradan doku gibi okur.

Hesap io/mtlx_graph.h'nin ara gösterimiyle yapılır. Alan her zaman bir doku karosudur ([0, 1]² UV) ve desenler
dikişsizdir; karonun yüzeyde kaç kez tekrarlanacağı malzemenin "Doku yerleşimi" ayarıdır.
Sınır: konuma ya da modele bağlı girdiler (kenar aşınması, eğrilik, 3B gürültü) yoktur.

### `src/scene/material_graph_bake.cpp`

material_graph_bake.cpp — Düğüm grafiğini ara gösterime çevirir ve sonuçları dokuya pişirir.

### `src/scene/material_graph_templates.cpp`

material_graph_templates.cpp — Hazır düğüm grafikleri. Hepsi desenlerden kuruludur (dosya istemez), karoları
dikişsizdir ve atölyede açılıp değiştirilebilir. Malzeme ayarları (metal, vernik) kaydırıcılardadır.

### `src/scene/material_library.cpp`

material_library.cpp — Preset JSON okuma/yazma ve preset → Material dönüşümü.

### `src/scene/material_library.h`

material_library.h — Hazır malzeme kütüphanesi (assets/materials/*.json).

Her JSON dosyası bir "preset"tir: ad, kategori, tür (genel/cam) ve fiziksel
parametreler. Kütüphane panelinde küçük resimleriyle listelenir; bir parçaya
sürüklenince createMaterial() ile gerçek bir Material nesnesine dönüşür.
Dokusuz preset'lerin çoğu scripts/gen_material_library.py ile üretilir (<n>g_*.json); "tags"
İngilizce arama sözcükleridir, presetMatchesSearch bunlarla birlikte Türkçe katlamalı arar.

### `src/scene/material_package.cpp`

material_package.cpp — .photonmat yazma ve okuma.

### `src/scene/material_package.h`

material_package.h — Tek dosyada malzeme (.photonmat): malzeme.json ve kullandığı dokular bir ZIP içinde.
Malzemeyi başka bir bilgisayara ya da ekip arkadaşına vermek için.

### `src/scene/material_starters.cpp`

material_starters.cpp — Başlangıç malzemeleri tablosu.

### `src/scene/material_starters.h`

material_starters.h — Malzeme atölyesinde "nereden başlayalım?" sorusunun yanıtları: her biri türünün doğru
fiziksel ayarlarıyla gelir, kullanıcı rengi ve dokuyu değiştirerek kendi malzemesine ulaşır.

### `src/scene/material_template.cpp`

material_template.cpp — Malzeme şablonlarının eşleştirmesi, uygulanması ve dosyaları.
Bkz. material_template.h.

### `src/scene/material_template.h`

material_template.h — Malzeme şablonları (KeyShot "Material Templates"): parça adı, üst grup adları
ve kaynak dosyadaki malzeme adından kütüphane malzemesine kurallar. CAD montajında yüzlerce parça
adlarıyla gelir ("Vida M3", "Lens_Cam", "Conta"); şablon onları tek adımda gerçek malzemelere çevirir.

Eşleştirme: kurallar sırayla denenir, ilk eşleşen kazanır. Adlar karşılaştırmadan önce katlanır
(küçük harf, Türkçe ve Latin aksanlar ASCII'ye: "CIVATA" = "cıvata" = "civata"). Varsayılan "kelime"
kipinde ad kelimelere bölünür (boşluk, _, -, ., rakam ↔ harf ve camelCase sınırları) ve desen bütün
kelime olarak aranır; "cam" "Camera"yı yakalamaz ama "Cam_Kapak"ı, "Camlar"ı (çoğul) yakalar.

### `src/scene/mesh_binary.cpp`

mesh_binary.cpp — .mesh kodlama/çözme.

### `src/scene/mesh_binary.h`

mesh_binary.h — Üçgen mesh'in ikili biçimi (.mesh, .photonpack içinde).

JSON'a sayı dizisi olarak gömmek büyük modelde dosyayı on kat şişirir ve okuması yavaştır; paket
geometriyi bu küçük ikili biçimde taşır (DEFLATE ile ayrıca sıkıştırılır):
  "PHMESH01" | u32 köşe | u32 indeks | u32 bayrak (1 normal, 2 UV) | u32 0
  | f32 konum[3·köşe] | f32 normal[3·köşe]? | f32 uv[2·köşe]? | u32 indeks[indeks]
Bayt sırası küçük-sonlu (x86, ARM). Okuyucu güvenilmeyen veriye karşı denetler: boyut tutarlı,
indeksler sınır içinde, konumlar sonlu.

### `src/scene/model_import.cpp`

model_import.cpp — OBJ (tinyobjloader), glTF (cgltf), FBX (ufbx), Alembic, OpenUSD ve CAD
(STEP/IGES, Open CASCADE) yükleyicilerini sahne ağacına bağlar.

### `src/scene/model_import.h`

model_import.h — Model dosyasını (OBJ, glTF, FBX, Alembic, OpenUSD, STEP/IGES, Rhino) sahne ağacına bir grup
düğümü olarak yükleme.

### `src/scene/orbit_camera.cpp`

orbit_camera.cpp — Orbit kameranın fare etkileşimi ve kadrajlama matematiği.

### `src/scene/orbit_camera.h`

orbit_camera.h — Bir hedef nokta etrafında dönen etkileşimli kamera.

Konum küresel koordinatlarla tutulur: hedef + yarıçap · (sinθ cosφ, cosθ, sinθ sinφ).
θ (theta) dikey açı (0 = tam tepe), φ (phi) yatay açıdır. Fare sürüklemesi bu
açıları değiştirir; tekerlek yarıçapı üstel olarak küçültür/büyütür.

### `src/scene/package.cpp`

package.cpp — .photonpack yazma ve açma.

### `src/scene/package.h`

package.h — PhotonEngine'in kendi kendine yeten proje paketi (.photonpack).

.photon proje dosyası JSON'dur ve dokuları, HDRI'ları, IES profillerini ve içe aktarılan model
dosyalarını yolla gösterir: başka bir makineye taşınınca kopyalanmayan her dosya kaybolur.
Paket tek bir ZIP dosyasında her şeyi taşır (KeyShot .ksp, Marmoset .tbscene gibi):

  project.photon        proje (JSON); yollar paket içi adlar
  geometry/N.mesh       her mesh ikili (mesh_binary.h); paylaşılan geometri bir kez
  assets/K_ad.uzantı    dokular, HDRI, IES (aynı dosya bir kez)

Paketteki geometri kaynak modelden (FBX, OBJ, Alembic) bağımsızdır: paket o dosyalar ve
içe aktarıcının sürümü olmadan da aynı sahneyi açar. Kamera animasyonları, ışıklar, ortam ve
render ayarları proje JSON'undadır.

Büyük sahneler: 4 GB'ı aşan paket Zip64'tür (zip.h); dokular ve hacimler belleğe alınmadan kopyalanır.

Başka bilgisayarda render: photon_render paketi doğrudan açar, çıktı ayarlarını içinden alır
(render_job.h). Paketi yazan sürüm projedeki "writer" alanındadır.

Açma: paket kullanıcı veri klasöründeki önbelleğe (packages/<karma>) çıkarılır ve oradan
yüklenir; aynı paket ikinci kez açılınca yeniden çıkarılmaz. Okuma güvenilmeyen dosyaya
karşı denetlidir (zip.h: güvensiz yol, CRC, boyut sınırları).

### `src/scene/placement.cpp`

placement.cpp — Yerleştirme ve boyutlandırma yardımcılarının uygulaması. Dönüşümler dünya
uzayında kurulur ve düğümün ebeveynine göre yerel dönüşüme çevrilir; böylece grup içindeki
(dönmüş / ölçeklenmiş ebeveynli) düğümlerde de sonuç dünya eksenlerine göredir.

### `src/scene/placement.h`

placement.h — İçe aktarılan modeli sahneye yerleştirme ve boyutlandırma yardımcıları:
zemine oturtma, var olan içeriğin yanına koyma, birim hatası tahmini (mm ↔ m, inç ...),
tabanı sabit tutarak ölçekleme ve gerçek boyuta (ör. yükseklik = 120 mm) getirme.
Hepsi SceneGraph düğümleri ve sınır kutuları üzerinde çalışan saf işlevlerdir (arayüz yok);
uygulama bunları içe aktarma sonrasında ve Özellikler → Nesne → Boyut bölümünde kullanır.

### `src/scene/primitives.cpp`

primitives.cpp — Temel şekillerin üçgen ağlarının üretimi.

Yuvarlak yüzeyler (küre, silindir yanı, koni yanı, simit) yumuşak normalli tek
bir köşe ızgarasıdır: u halkada, v boyda dolaşır; dikiş (u = 1) köşesi ayrı tutulur
ki UV 1'e kadar gitsin. Düz yüzler (küpün yüzleri, kapaklar) kendi köşelerini alır:
köşede iki yüz farklı normale ihtiyaç duyar, paylaşılırsa kenar yumuşak görünürdü.

### `src/scene/primitives.h`

primitives.h — Sahneye eklenebilen temel şekiller (küp, küre, silindir, koni,
düzlem, simit). Hepsi 1 birimlik kutuya sığar: x ve z'de [-0.5, 0.5], y'de
[0, yükseklik] — tabanı y = 0'da durur, böylece zemine "konulmuş" olarak gelir.
Üçgenler dışarıdan bakınca saat yönünün tersine (CCW) örülür: geometrik normal
dışa bakar; cam gibi kırılan malzemeler içeri/dışarıyı buna göre ayırt eder.

### `src/scene/project_camera.cpp`

project_camera.cpp — Proje kamerası: JSON, motor kamerası, animasyon karesi.

### `src/scene/project_camera.h`

project_camera.h — Projedeki kameradan motor kamerasına giden tek yol.

Masaüstü uygulaması ve photon_render aynı işlevleri kullanır: paketlenen sahne başka bir
bilgisayarda aynı kadrajla, animasyon kareleri aynı kamerayla render edilir.
  proje JSON'u ↔ OrbitCamera → CameraParams → Camera
  CameraKey (göz ve hedef noktası; DCC kameraları da böyle gelir) ↔ OrbitCamera
Anahtar dönüşümü kayıpsızdır; yuvarlanma (roll) yoktur, yukarı her zaman +Y.

### `src/scene/project_io.cpp`

project_io.cpp — Proje dosyasının JSON şeması ve okuma/yazma kodu.

Şema (sürüm 2), kısaca:
  { "format": "photon-project", "version": 2,
    "camera": {...}, "render": {...},            // uygulamanın kendi alanları
    "environment": { "hdr", "rotation", "intensity", "background", "ground", ... },
    "lights": [ { "type", "color", "intensity", "position", ... } ],
    "animation": { "cameraTracks": [ { "name", "fps", "smooth", "keys": [...] } ] },
    "looks": [ { "name", "parts", "materials": [[uid, i]], "visibility": [[uid, bool]], ... } ],
    "materials": [ { "type": "disney"|"glass"|"lambert"|"mirror", ... } ],
    "nodes": [ { "name", "type", "visible", "xf": [16], "material": i,
                 "source": "model.obj", "sourceIndex": k, "geometry": {...},
                 "children": [...] } ] }
Aynı malzemeyi paylaşan düğümler "materials" tablosunda tek kayda işaret eder.

### `src/scene/project_io.h`

project_io.h — .photon proje dosyası (JSON) okuma/yazma.

Proje, sahnenin tam halini saklar: düğüm ağacı (dönüşüm, görünürlük, malzeme),
içe aktarılan modellerin kaynak yolları, yerinde oluşturulmuş geometri, ışıklar,
ortam, varyasyonlar ve uygulamanın kendi kamera/render ayarları (opak JSON olarak).
Yollar mümkünse proje dosyasına göre göreli yazılır; böylece klasör taşınabilir.

### `src/scene/realtime_scene.cpp`

realtime_scene.cpp — Gerçek zamanlı modun ortam pişirmesi, SH9, ışık listesi, gölge izdüşümü
ve ton eşleme LUT'u.

### `src/scene/realtime_scene.h`

realtime_scene.h — Gerçek zamanlı (oyun motoru tarzı) viewport modunun CPU tarafı.

Gerçek zamanlı mod ışın izlemez: geometriyi GPU'da rasterleştirir, her pikseli bir kez
gölgelendirir (forward PBR). Işın izleyiciyle aynı sahneyi göstermesi için girdileri aynı
kaynaktan alır; bu dosyadaki hazırlık GL'den bağımsızdır ve testlerle doğrulanır:
  - Ortam: aynı EnvironmentLight'tan (HDRI, prosedürel stüdyo, fiziksel gök; döndürme ve
    yoğunluk dahil) dünya yönlerinde equirect olarak pişirilir. Güneş diski haritaya girmez,
    ayrı ve gölgeli bir yönlü ışık olur (0.5°'lik disk mip zincirinde bulanık bir lekeye dönerdi).
    Güneşi görüntünün içinde olan HDRI'lerde (açık gök) güneş lekesi ayıklanır ve aynı şekilde
    gölgeli yönlü ışık olur (ışın izleyici onu önem örneklemesiyle bulup keskin gölge düşürür).
    Zemin açıksa alt yarıküre zeminin kendisiyle değiştirilir (aydınlanmış zemin rengi): krom
    yansımalarında ve alttan gelen dolaylı ışıkta ışın izleyicideki gibi zemin görünür.
  - Difüz ortam ışığı: ışınım (irradiance) 9 katsayılı küresel harmoniklerle (Ramamoorthi &
    Hanrahan 2001). Parlak/pürüzlü yansımalar haritanın mip zincirinden, "split-sum" (Karis 2013).
  - Işıklar: LightDesc'lerin GPU listesi, aynı radyometrik anlam (nokta/spot: şiddet, alan:
    radyans × alan, yönlü: ışınım) ve Kelvin rengi. Sahneye en çok ışık veren en çok 4 ışık
    gölge haritası alır (stüdyonun ana, dolgu ve kontur softbox'larının hepsi gölge düşürür).
  - Ton eşleme: viewport'un operatörü (AgX, ACES, PBR Neutral…) 3B LUT'a pişirilir; GPU aynı
    eğriyi birebir uygular (shader'da yeniden yazılan eğri zamanla ayrışırdı).

### `src/scene/render_job.cpp`

render_job.cpp — Kayıtlı çıktı ayarları, kare aralığı, dosya adları, sahne özeti.

### `src/scene/render_job.h`

render_job.h — Projeyi arayüz olmadan render etmenin kuralları (photon_render, başka bilgisayar).

Masaüstü uygulaması render penceresindeki ayarları projeye yazar; buradaki işlevler onları okur ve
denetler (paket başkasından gelebilir: yanlış türde ya da ölçüsüz değer varsayılana ya da sınıra
çekilir). Kare numaraları uygulamanınkiyle aynıdır: 0 ilk kare, t = kare / fps, tohum = kare. Böylece
birkaç bilgisayar aynı paketin kare aralıklarını bölüşebilir ve sonuç tek makinede alınmış gibi olur.

### `src/scene/scene_graph.cpp`

scene_graph.cpp — Sahne ağacı işlemleri (arama, silme) ve Scene'e derleme (bake).

### `src/scene/scene_graph.h`

scene_graph.h — Düzenlenebilir sahne ağacı (hiyerarşi) ve render sahnesine derleme.

Kullanıcının gördüğü "Sahne" paneli bu ağaçtır: gruplar, mesh'ler, küreler.
Her düğümün yerel dönüşümü (konum/dönüş/ölçek), malzemesi ve görünürlüğü var.
Render için compile() ağacı dolaşır, her mesh'i dünya uzayına "bake" eder
(köşeleri dönüştürür) ve düz bir Scene + BVH üretir.

### `src/scene/scene_node.h`

scene_node.h — Sahne ağacının tek bir düğümü (grup, mesh, küre ya da hacim).

Her düğümün hiç tekrar kullanılmayan bir kimliği (uid) vardır: seçim, geri al
ve viewport'ta tıklayarak seçme bu kimlikle çalışır; ham işaretçiler silinen
düğümlerde sarkık (dangling) kalacağı için saklanmaz.

### `src/scene/texture_set.cpp`

texture_set.cpp — Doku adlarını sözcüklere ayırıp görev tablosunda arama.

### `src/scene/texture_set.h`

texture_set.h — Doku setini dosya adlarından tanıma: Substance, Poly Haven, ambientCG, Megascans, Unreal ve
Unity adlandırmaları, paketli dokular (ORM, ARM, MaskMap), Metal/Pürüzlülük ve Specular/Glossiness.

### `src/scene/texture_slots.cpp`

texture_slots.cpp — Yuva ↔ malzeme alanı eşlemesi ve harita atarken yapılan otomatik ayarlar.

### `src/scene/texture_slots.h`

texture_slots.h — Malzemenin doku yuvaları tek listede: arayüz, sürükle-bırak ve eşzamansız yükleme hepsi
buradan geçer. Harita atanınca kanal, normal yönü ve parlaklık terslemesi dosya adından (yön, ad söylemiyorsa
görüntünün kendisinden) kurulur; kapalı duran katman açılır, yani atanan doku hemen görünür.

### `src/scene/transform_animation.cpp`

transform_animation.cpp — TransformTrack anahtar kare değerlendirmesi (Catmull-Rom + SLERP).

### `src/scene/transform_animation.h`

transform_animation.h — Nesne dönüşüm anahtar kareleri (TransformTrack) ve hareket bulanıklığı.
Kuaterniyon SLERP ve TRS ayrıştırma core/math/quat.h içindedir.

### `src/scene/undo_stack.h`

undo_stack.h — Geri al / yinele yığını (anlık görüntü tabanlı).

Her düzenlemeden ÖNCE belgenin tam bir kopyası (sahne ağacı + ışıklar + ortam)
alınır. Geometri değişmez olduğu için kopya ucuzdur: mesh'ler paylaşılır,
yalnız malzemeler ve dönüşümler kopyalanır. Komut-tabanlı geri almaya göre
çok daha az hata yapar: silinen bir düğüme işaret eden komut kalmaz.

### `src/scene/usd_exporter.cpp`

usd_exporter.cpp — Yerel ASCII USD (.usda) sahne dışa aktarıcı uygulaması (F7.15).
Sütun-vektör Mat4f dönüşümleri USD satır-vektör matrix4d kuralına devrik (transpose) yazılır.

### `src/scene/usd_exporter.h`

usd_exporter.h — Yerel ASCII USD (.usda) sahne dışa aktarıcısı (F7.15).
OpenUSD SDK bağımlılığı olmadan doğrudan USDA 1.0 metni üretir: düğüm hiyerarşisi
(Xform/Mesh/Sphere), UsdPreviewSurface malzemeleri, UsdLux ışıkları (RectLight, DiskLight,
SphereLight, CylinderLight, DistantLight, DomeLight), kamera ve zaman örnekli (timeSamples)
dönüşüm / kamera animasyonu.

### `src/ui/brand.cpp`

brand.cpp — İşaretin çizimi. Ölçüler 100 birimlik karede: yörünge yarıçapı 33, iz kalınlığı 1,5 → 16,
baş yarıçapı 11, iz −15° → 310° (scripts/gen_brand.ps1 ile aynı).

### `src/ui/brand.h`

brand.h — PhotonEngine'in işareti: bir kürenin çevresinde dönen ışık ve incelen izi.
Vektör olarak çizilir (her boyutta keskin) ve döndürülünce yükleme göstergesi olur. Dosya hâli
(simge, PNG, SVG) scripts/gen_brand.ps1 ile aynı ölçülerden üretilir.

### `src/ui/drag_drop.h`

drag_drop.h — Sürükle-bırak yük (payload) türleri ve dosya uzantısı yardımcıları.
Kütüphaneden viewport'a sürüklenen öğe, türünü bu adlarla taşır (ImGui drag & drop).

### `src/ui/file_dialog.cpp`

file_dialog.cpp — İşletim sisteminin dosya aç/kaydet penceresi.

Windows'ta Unicode (W) API kullanılır ve yollar UTF-8 <-> UTF-16 çevrilir;
böylece "Masaüstü/şişe.obj" gibi Türkçe adlar bozulmaz. Diğer platformlarda
şimdilik diyalog yok (false döner).

### `src/ui/file_dialog.h`

file_dialog.h — İşletim sisteminin yerel dosya aç/kaydet penceresi (UTF-8 yollar).

### `src/ui/icons.h`

icons.h — Lucide ikon fontunun (ISC lisansı, assets/fonts/lucide.ttf) kod noktaları.

Her makro, ikonun UTF-8 kodlanmış karakteridir; metin içinde kullanılır:
  ImGui::Button(ICON_SAVE " Kaydet");
Font, Inter ile birleştirilerek (merge) yüklenir (ui/fonts.cpp).
Yeni ikon: assets/fonts ile gelen lucide-static paketindeki codepoints.json.

### `src/ui/theme.cpp`

theme.cpp — Renk paleti, font yükleme ve ImGui stilinin uygulanması.

### `src/ui/theme.h`

theme.h — Arayüzün renk paleti, yazı tipleri ve ImGui stil ayarları.

Tüm renkler tek yerde (Palette) tanımlıdır; paneller sabit renk yazmak yerine
buradaki adlandırılmış renkleri kullanır. Tek vurgu rengi (turuncu, "foton")
yalnız ana eylemde ve seçili olanda görünür; başlık ve süs için kullanılmaz.
Yüzeyler dört basamaktır: çerçeve (bg0) < panel (bg1) < girdi ve kart (bg2) < üzerine gelme (bg3).

### `src/ui/widgets.cpp`

widgets.cpp — Ortak arayüz bileşenlerinin çizimi.

### `src/ui/widgets.h`

widgets.h — Uygulamaya özel, tutarlı görünümlü ImGui bileşenleri.

Paneller ham ImGui çağrıları yerine bunları kullanır; böylece her yerde aynı
hizalama (solda etiket, sağda kontrol), aynı boşluk ve aynı vurgu dili olur.

### `src/volumes/grid_volume.cpp`

grid_volume.cpp — Majorant ızgarası, DDA yürüyüşü, delta/oran izleme, emisyon ve kara cisim.

### `src/volumes/grid_volume.h`

grid_volume.h — Sahnedeki heterojen hacim (duman, bulut, ateş): VDB ızgaraları + malzeme
parametreleri + dünya dönüşümü. Render bununla iki soru sorar:
  1. Bu ışın aralığında ilk gerçek çarpışma nerede? (delta izleme, analog: hayatta kalma
     olasılığı tam geçirgenliktir) — yol köşesi ve hacim emisyonu.
  2. Bu gölge ışınının geçirgenliği ne? (oran izleme, yansız tahmin)

İkisi de "majorant" ızgarasında yürür: hacmin indis uzayı C³ voksellik hücrelere bölünür, her
hücre içindeki en büyük yoğunluğu (trilineer karışımın komşu voksellerini de kapsayarak) tutar.
Işın hücreden hücreye 3B DDA ile ilerler; her hücrede sabit σ̄ ile üstel adımlar atılır, adım
noktasında gerçek σt(x)/σ̄ olasılıkla kabul edilir (boş çarpışma yöntemi, Woodcock 1965;
Novák et al. 2014/2018; PBRT-v4 §14.2). Boş hücreler (σ̄ = 0) tek adımda atlanır.

Parametreler Cycles "Principled Volume" anlamındadır:
  σt = density · max(0, yoğunluk ızgarası)            (1 / dünya birimi; σt griyi korur)
  σs = albedo · σt, σa = (1 − albedo) · σt              (renkli saçılma, gri sönüm)
  ε  = emissionStrength · emissionColor · e(x)          e = emisyon ızgarası, yoksa yoğunluk
     + blackbodyIntensity · tint · B̂(T) · σ_SB·10⁻⁶/π · T⁴,  T = offset + scale · sıcaklık
B̂(T) kara cisim rengidir (parlaklığı 1); T⁴ terimi Stefan–Boltzmann yasasıdır, Cycles ile aynı
ölçek (temperatureScale = 1000 → Blender'ın "Temperature" girişi).

### `src/volumes/vdb_file.cpp`

vdb_file.cpp — .vdb okuma (OpenVDB → NanoVDB) ve yazma.

NanoVDB ızgarası tek bir bitişik bellek bloğudur (kök + iki iç düzey + 8³ yapraklar, düğüm
başına min/max istatistikleri). Okuma salt-okunur ve iş parçacığı güvenlidir: her örnek
kendi ReadAccessor'ını kurar (birkaç işaretçi), trilineer örnekleyici 8 komşuyu tek ağaç
inişiyle bulur. GPU yolu aynı bloğu olduğu gibi yükleyebilecek.

### `src/volumes/vdb_file.h`

vdb_file.h — OpenVDB (.vdb) dosyası okuma/yazma. Skaler ızgaralar (float, double, half) okunup
NanoVDB'ye çevrilir; render yalnız NanoVDB ile örnekler. Motor OpenVDB'siz derlendiyse
(PHOTON_HAS_OPENVDB yok) okuma bir hata mesajıyla boş döner.

Desteklenmeyenler (uyarıyla atlanır): vektör ızgaraları (hız, renk "Cd"), tam sayı/bool
ızgaraları ve doğrusal olmayan (frustum) dönüşümler.

### `src/volumes/volume_grid.cpp`

volume_grid.cpp — Yoğun dizi ızgarası (testler ve yordamsal hacimler).

### `src/volumes/volume_grid.h`

volume_grid.h — Tek bir skaler hacim ızgarası (yoğunluk, sıcaklık, alev): indis uzayında
trilineer örneklenen seyrek ya da yoğun alan.

İndis uzayı OpenVDB kuralıdır: (i, j, k) vokselinin merkezi tam sayı koordinatta durur, değer
komşu sekiz merkez arasında trilineer karışır. Etkin bölgenin dışı arka plan değeridir (sis
hacimlerinde 0). Izgaranın kendi dönüşümü (voksel boyu, ofset) indexToObject'tedir; sahne
düğümünün dönüşümü bunun üstüne biner (GridVolume).

İki gerçekleme: NanoVDB (dosyadan, io: vdb_file.h) ve yoğun dizi (testler, yordamsal hacimler).
Unity karşılığı: Texture3D + VFX Graph SDF/Volume; Unreal: Sparse Volume Texture (SVT).

### `src/volumes/volume_set.cpp`

volume_set.cpp — Çok hacimli ışın sorguları (bkz. volume_set.h).

### `src/volumes/volume_set.h`

volume_set.h — Sahnedeki tüm heterojen hacimler ve ışın sorguları.

Üst üste binen hacimler birbirinden bağımsız çarpışma süreçleridir: birleşik ilk çarpışma,
her hacmin kendi ilk çarpışmasının en küçüğüdür (sönüm katsayıları toplanır). Emisyon tahmini
bu en küçük t'ye kadar sayılmalı; birden çok hacimde aynı tohumla ikinci kez yürünerek
(aynı deneme noktaları) yalnız t* öncesindekiler toplanır. Tek hacimde tek geçiş yeter.

Rastgele sayılar örnekleyiciden değil, ışın başına tohumlanan PCG32'den gelir: izleme adım
sayısı değişkendir, örnekleyicinin boyut düzenini (Sobol/PMJ) bozmamalı.

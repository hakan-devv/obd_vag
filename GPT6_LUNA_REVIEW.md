# GPT-6 Luna - OBD-VAG Guncel Teknik Yeniden Inceleme

**Tarih:** 4 Kasim 2026  
**Kapsam:** Mevcut kaynak kodu, DID katalogu, tarama akisi, CAN/ISO-TP/UDS, protokol testleri, test loglari ve onceki raporlar.  
**Degisiklik:** Bu incelemede firmware kaynak kodu degistirilmedi. Calisma agacinda kullaniciya ait staged degisiklikler vardi; korunmustur.

## Yonetici ozeti

Projenin CAN ve Mode 01 OBD temeli makul bir read-only saha prototipi: MCP2515 ayarlari, 11/29-bit cevap ailelerini dinleme, fiziksel OBD cevabiyla aktif dogrulama, standart PID decode kontrolleri ve ISO-TP'nin klasik CAN normal-adresleme alt kumesi yerinde. Ancak buradan **tum standartlara %100 uyum** veya tum hedef ECU'larda **production-ready OEM DID destegi** sonucu cikmaz. CAN/PID tarafinda gercek arac loglari var; BMW 0x2C/0x10 ve model-spesifik DID decode icin gercek ECU dogrulamasi gosterilemiyor.

Guncel kod, onceki raporlarda tarif edilenden belirgin bicimde farkli: `uds_did_catalog.c` icinde **381 descriptor** var; 55'i BMW N47 DDE7 profiline ait. `d` komutu profil filtresini bilerek kaldiriyor, ama olumlu cevaplari katalogdaki profil-spesifik decoder ile dogrudan decode ediyor. Ayrica tarayicinin 2 saniyelik kendi zaman asimi UDS `0x78 ResponsePending` sonrasindaki 5 saniyelik istemci zaman asimiyla uyusmuyor. Bu iki konu DID taramasinin oncelikli riskleri.

## Bulgular

### 1. Profil eslesmeden aday DID'ler gercek deger gibi decode ediliyor — Yuksek

`d` komutu `obd_client_did_scan_start(0U, NULL)` cagiriyor; NULL profil, genis kesif taramasinda profil filtrelemesinin kapali oldugu anlamina geliyor ([obd_client.c](./components/obd_client/obd_client.c#L2126), [obd_client.c](./components/obd_client/obd_client.c#L2134)). Tarayici manuel adaylari katalogdan siraya alip her pozitif cevabi `uds_did_catalog_decode()` ile kosulsuz decode ediyor ([obd_client.c](./components/obd_client/obd_client.c#L1909)). Decode kaydinda `profile_id` yazilmiyor.

Bu, DID katalogunda bilinen ayni-ID/farkli-anlam durumlarinda yanlis etiketli sayisal deger uretebilir. Ornegin `0x10E6`, VW Up profilinde knock retard iken Touareg profilinde yag sicakligi olarak kataloglanmis ([uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L140), [uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L1012)). Profil belli degilken payload'i bu adaylardan birinin olcegiyle decode etmek, deneysel arastirma kaydini dogrulanmis arac verisi gibi gosterir.

**Oneri:** Profil kesin eslesmedikce cevabi yalnizca raw kaydet; decode edilecekse her aday yorumunu profil etiketiyle ve acikca “aday” olarak goster. Live dashboard'a aktarimi exact ECU profili ve dogrulanmis decoder ile sinirla.

### 2. Genis tarama BMW ozel 0x2C/0x10 isteklerini her motor ECU'suna gonderiyor — Yuksek

BMW kayitlari ayni engine rolunde ve manuel sorguya acik: katalogda `bmw-n47-dde7` icin 10 `DID_BMW_LOCAL` ile 45 `DID_BMW_RAW` descriptor bulunuyor ([uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L27), [uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L40), [uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L1353), [uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L1393)). Profil filtresiz `d` kuyrugu bu kayitlari da aliyor. Simulator logunda bu isteklerin gercekten yollandigi ve simulatorun `7F 2C 11` ile reddettigi goruluyor ([ecusim_437_DID_firstTest.txt](./test_logs/ecusim_437_DID_firstTest.txt#L1066)).

ISO 14229'da servis `0x2C`, DynamicDefineDataIdentifier servisidir; `0x10` BMW DDE7 icin proje tarafindan kullanilan OEM ozel alt-islevdir, genel OBD/UDS “read-only” garantisi degildir. Kod BMW cevap basligini `6C 10 + payload` seklinde ele aliyor ([uds_client.c](./components/uds_client/uds_client.c#L195)); bu, 0x22 DID echo hatasi degil, ayri ve OEM-ozel bir protokol varsayimidir. BMW N47 gercek arac cevabi ile dogrulama bulunmadigindan, 0x2C/0x10 isteklerini her bilinmeyen motor ECU'suna yollamak guvenli kabul edilmemeli.

**Oneri:** BMW 0x2C adaylarini yalnizca dogrulanmis N47 DDE7 profilinde etkinlestir; profil bilinmiyorsa bu servisi tarama kuyruguna ekleme. Ilk gercek arac testini kontrollu yap ve her local ID icin pozitif/negatif/timeout kaydini ayri tut.

### 3. `0x78 ResponsePending` tarayici zaman asimini erken bitiriyor — Orta

UDS istemcisi `0x78` aldiginda kendi son tarihini 5 saniye uzatiyor ([uds_client.c](./components/uds_client/uds_client.c#L148)). DID tarayicisi ise her istek icin sabit 2 saniyelik son tarih kuruyor ([obd_client.c](./components/obd_client/obd_client.c#L2247)); `obd_client_did_scan_handle_event()` icinde `UDS_EVENT_RESPONSE_PENDING` icin bu saati guncelleyen bir dal yok ([obd_client.c](./components/obd_client/obd_client.c#L1854)).

Sonuc: ECU pending cevabini verdikten 2 saniye sonra tarayici istegi timeout sayip kuyruk indeksini ilerletebilir; UDS transaction ise 5 saniyelik kendi son tarihine kadar aktif kalir. Sonraki sorgular bu sirada `ESP_ERR_INVALID_STATE` ile basarisiz olabilir ve tarama kalan adaylari kaybedebilir.

**Oneri:** Tarayici deadline'ini UDS istemcisinin durumundan/event'inden turet; pending olayinda tarayici saatini de P2* ile uyumlu uzat. Zaman asiminda kuyrugu ilerletmeden once aktif transaction'i sonlandir veya istemci timeout'unun tamamlanmasini bekle.

### 4. Katalog bulma API'si profil ayrimini yapmiyor — Orta

`uds_did_catalog_find(did, role)` ilk eslesen kaydi donduruyor, `profile_id` parametresi almiyor ([uds_did_catalog.c](./components/oem_diagnostics/uds_did_catalog.c#L1787)). Ayni DID ve role birden fazla profilde bulundugundan, bu API ile profil-uygun descriptor secilemez. Mevcut tarayici tabloyu dogrudan dolasiyor; dolayisiyla bu, ozellikle scheduler/dashboard entegrasyonunda ortaya cikacak bir tasarim riski.

**Oneri:** Bulma arayuzune profil ekle veya (DID, role) icin tum adaylari dondur; ilk kaydi sessizce secme.

### 5. Dokumantasyon ve onceki raporlar mevcut koddan geri kalmis — Orta

Kaynak tablosu 381 descriptor iceriyor: 358 engine, 19 transmission, 4 Haldex. 337 descriptor manuel sorgulanabilir; 55 BMW N47 DDE7 adayi vardir. Simulator logu engine kuyrugunu 343 istek olarak kaydetmis ([ecusim_437_DID_firstTest.txt](./test_logs/ecusim_437_DID_firstTest.txt#L215)). Buna karsin [UDS_DID_CATALOG.md](./docs/UDS_DID_CATALOG.md#L34) 284 descriptor, 186 engine DID ve yalnizca 0x22 sorgusu bildiriyor; mevcut kod ise BMW 0x2C/0x10 da gonderiyor. [IMPLEMENTATION_STATUS.md](./docs/IMPLEMENTATION_STATUS.md#L21) katalogu yalniz placeholder/experimental olarak tarif ediyor; kaynakta source-backed VAG ve BMW descriptor'lari var. Onceki GPT raporlarindaki 284 sayisi ve “BMW 0x2C response echo bug” supheleri de guncel kodu yansitmiyor.

**Oneri:** Katalog/scan dokumanlarini kaynak kodla birlikte guncelle; “descriptor sayisi”, “unique istek sayisi”, “farkli profil adaylari”, “gercek ECU'da dogrulanmis” sayilarini ayri metrikler olarak raporla.

### 6. Ilan edilen hedef motor kapsami mevcut katalog profilleriyle eslesmiyor — Orta

Katalogda BMW icin yalniz `bmw-n47-dde7` profili var; BMW benzinli B38/N13/N20/N55/S55/B48/B58/S58 ve B47/M57/N57 profilleri yok. VAG tarafindaki profiller VW Up, Seat Mii, Jetta, Ateca, Taigo, Touareg ve Skoda Octavia gibi model odakli; kullanicinin hedefledigi EA211/Evo4 ve EA888 Gen2/3/4 profilleri katalogda adlandirilmamis. Dolayisiyla 381 descriptor sayisi istenen hedef araclarda parametre kapsami anlamina gelmiyor.

## CAN, OBD PID, ISO-TP ve UDS dogrulamasi

- **MCP2515 zamanlamasi:** 8 MHz/500 kbit/s icin `CNF1=00`, `CNF2=91`, `CNF3=01` ayarlari 250 ns TQ, 8 TQ/bit ve %75 sample point verir; kaynakta belirtilen degerler aritmetik olarak tutarli ([board_config.h](./components/board_config/include/board_config.h#L27)). Uretim build logundaki register readback de ayni degerleri gosteriyor. Bu, fiziksel tum MCP2515 modullerinin osilatorunu kanitlamaz.
- **CAN kesfi:** Kod 250/500 kbit/s adaylarini dinliyor; aktif modda OBD `41 00` cevabiyla dogruluyor. Pasif modda ise dinlenen frame'in ID genisligi aday ayarindan farkli olabilir; bu modda 11/29-bit sonucu kesin tespit edilmis gibi sunulmamalidir ([can_discovery.c](./components/obd_client/can_discovery.c#L48)).
- **Mode 01 PID'ler:** `0x04`, `0x05`, `0x0C`, `0x0D`, `0x10` dahil temel SAE donusumleri kaynak kodda dogru gorunuyor ([parameter_manager.c](./components/parameter_manager/parameter_manager.c#L201)). `0x04` icin `100*A/255`, `0x05` icin `A-40`, RPM icin `AB/4`, hiz icin `A`, MAF icin `AB/100` kullaniliyor.
- **ISO-TP:** Uygulama klasik CAN, normal addressing, SF/FF/CF/FC, sequence kontrolu, BS/STmin ve bounded timeout alt kumesini kapsiyor. STmin `00..7F` ms ve `F1..F9` 100..900 us cevirisi kodla uyumlu. Bu alt kumenin calismasi tam ISO 15765-2 uygunlugu anlamina gelmez; CAN FD ve diger adresleme bicimleri MCP2515/uygulama kapsami disinda.
- **UDS 0x22:** Pozitif cevaptaki servis ve DID echo dogrulaniyor; `0x22` veri offset'i dogru. **BMW 0x2C:** Kod response'ta local ID echo beklemiyor; yalnizca `0x10` alt-islevini dogrulayip payload'i sonraki byte'tan aliyor. Onceki rapordaki “echo offset bug” mevcut parser icin kanitlanmis degil. Bununla birlikte 0x2C/0x10 icin protokol testi veya BMW N47 saha logu bulunmuyor.

## Test ve build durumu

- `protocol_tests.c` icinde 25 `RUN_TEST` cagrisini gordum; 0x22 client testleri var, BMW 0x2C/0x10 parseri, DID katalog decoder/profile ayrimi ve tarayici-pending entegrasyonu icin test yok ([protocol_tests.c](./components/obd_client/protocol_tests.c#L697)).
- Mevcut BMW 420 logunda `2C 10` sorgusu gorulmuyor; simulator DID logunda `0x2C` istekleri `NRC 0x11` ile reddediliyor. Bu, BMW DDE7 icin arac dogrulamasi degil.
- `ninja -C build` basariyla tamamlandi; app firmware icin degisikliksiz/incremental build oldugundan bu tek basina temiz build kaniti degildir.
- `build-protocol` ilk etapta ESP-IDF Python 3.13/3.11 uyusmazligina takildi; yapilandirmadaki Python 3.11 ortami secilerek yeniden calistirildi ve **protocol-test firmware derlemesi basarili oldu**. Derleme imaji bu incelemede karta yuklenip calistirilmadi; dolayisiyla 25 testin yeni build ile fiziksel calistigi ileri surulmuyor.

## Web kaynaklari ve kanit siniri

- [SAE J1979_202202](https://www.sae.org/standards/content/j1979_202202/) — resmi SAE standard katalog kaydi; standart PID normatif metni lisanslidir.
- [ISO 15765-4:2021](https://www.iso.org/standard/78384.html) — resmi OBD/CAN standard katalog sayfasi.
- [Linux Kernel ISO-TP documentation](https://docs.kernel.org/networking/iso15765-2.html) — ISO-TP frame akisi, fiziksel/fonksiyonel adresleme ve 2024 surum referansi; standardin yerine gecmez.
- [Microchip MCP2515](https://www.microchip.com/en-us/product/MCP2515) ve [datasheet PDF](https://ww1.microchip.com/downloads/en/DeviceDoc/20001801J.pdf) — CNF zamanlamasi icin uretici kaynaklari; web arayuzune erisim sinirliydi, register hesabi projedeki alan degerleriyle kontrol edildi.
- [ISO 14229-1:2020](https://www.iso.org/standard/72439.html) — resmi UDS standard katalog sayfasi; `0x22` ve `0x2C` normatif ayrintilari tam standart metninden dogrulanmalidir.
- [BMW DDE7 response-format community issue](https://github.com/meatpiHQ/wican-fw/issues/752) — `0x2C/0x10` cevap bicimi icin ikincil/topluluk kaniti; OEM normatif kaynagi degildir.

## Onceliklendirilmis sonraki adimlar

1. `d` taramasinda bilinmeyen profilde typed decode'u kapat; profile ID'yi her raw/decode kaydina ekle.
2. BMW `0x2C/0x10` sorgularini exact BMW DDE7 profil onkosuluna al; genel motor taramasindan cikar.
3. UDS `0x78` olayini DID tarayicisi deadline/transaction durumuna yansit; 2s/5s uyumsuzlugunu integration test ile kapat.
4. DID API'sine profile-uyumlu secim ekle; `0x10E6` gibi cakismalar icin test yaz.
5. Guncel katalog sayilarini ve “read-only/0x22-only” dokumantasyon iddialarini gercek kodla esitle.
6. Kullanici tarafindan istenen VAG/BMW motor aileleri icin ECU kimligi + sw/calibration fingerprint ile gercek aracli coverage matrisi olustur.

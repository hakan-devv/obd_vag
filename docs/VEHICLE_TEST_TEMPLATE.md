# Vehicle and bench validation record

Use only a suitable diagnostic connector and a confirmed compatible interface.
Start in Listen-Only. Enable active OBD requests only after confirming the
selected bitrate, identifier format, wiring, and test setup. Do not connect
bench hardware directly to a vehicle unless the electrical interface and power
protection are appropriate.

## Setup

- Date/time:
- Operator:
- Vehicle make/model/year/market:
- VIN (store securely; redact before sharing if not needed):
- Engine and transmission:
- Trim/equipment, fuel type, drivetrain, gearbox code:
- ECU/module identity and software version:
- ECU/TCU label part number, hardware number, software/calibration ID:
- Board and display panel:
- Diagnostic connector/interface and transceiver:
- CAN controller (native ESP32-S3 TWAI):
- CAN bitrate and identifier format:
- Bus termination and measured CANH-CANL resistance:
- Ignition/engine state:
- Firmware build ID/configuration:
- Ambient temperature and relevant conditions (cold/warm engine, road/load state):
- Session log filename(s) / UART capture filename:

## Test record

| Test | Expected result | Observed result / log reference | Pass/Fail |
| --- | --- | --- | --- |
| TWAI Listen-Only startup | Controller starts in Listen-Only and sends no frames | | |
| TWAI diagnostics | State, counters, and alerts are reported consistently | | |
| Passive receive | Valid bus frames or documented idle bus | | |
| Supported PID discovery | Bitmap response cached per ECU | | |
| Mode 01 RPM (`01 0C`) | `41 0C A B`; RPM `(256*A+B)/4` | | |
| Mode 01 coolant (`01 05`) | `41 05 A`; temperature `A-40` deg C | | |
| Other supported standard PIDs | Formula, range, unit, and response length verified | | |
| ISO-TP multi-frame | Correct FC, sequence, and completion behavior | | |
| Timeout / negative response | Explicit error state; no success-shaped value | | |
| UDS `0x22` read | Only a documented DID; raw payload retained | | |

## Exploratory DID campaign (`d`)

Run the same sequence for each distinct vehicle, engine/gearbox configuration,
and ECU software identity. Keep one unedited serial-console capture per vehicle
session. Add wall-clock timestamps and phase labels to the accompanying vehicle
record so identity, poll, and repeated-scan logs can be aligned.

1. Connect the diagnostic hardware and switch ignition to ON without starting
   the engine. Let passive CAN discovery and the valid Mode 01 bitmap exchange
   finish. Wait for the automatic VEH identity sequence to complete; record the
   `[VEH]` and `[PROFILE]` output and the ECU/TCU label details.
2. Observe the normal PID and profile-based DID poll for 15–20 seconds with the
   engine off. Keep PID polling enabled (`0` disables the regular PID and
   profile-based DID polling together). Record the start/end times and visible
   values or repeated raw responses.
3. Start the engine. Observe another 20–30 seconds of normal polling and note
   the phase time. Keep vehicle stationary and safely ventilated; do not perform
   road/load tests unless a separate safe test plan is in place.
4. Send `d` once. Let the complete broad scan finish: wait for
   `[OEM_DID_SCAN] Broad powertrain sweep completed` before starting another
   scan. The sweep can take longer than 30 seconds because each unanswered DID
   can wait up to two seconds. While it runs, regular PID and profile-DID
   polling is paused. Capture every engine/TCU/BMW phase and the finish marker.
5. After completion, let normal polling run for about 30 seconds, then send
   `d` again for a repeat pass. Again wait for the full-sweep completion marker;
   do not compare only equal elapsed-time snapshots if the sweeps have not
   completed.
6. Observe another 30–40 seconds of normal polling. If a third pass is useful,
   run `d` only after polling observations and wait for its completion marker.
   Record why the additional pass is needed.
7. Preserve the full UART capture, including timestamps, `REQUEST_SENT`,
   `POSITIVE`, `NEGATIVE`, `TIMEOUT`, `RAW_ONLY`, `OEM_DID_DECODE`,
   `DID_POLL`, and phase-completion records. Each `d` run creates separate
   LittleFS session file(s) by ECU phase; the current console does not provide
   a command to export those files, so retain the serial log as the primary
   handoff unless the files are extracted separately.

The broad `d` scan is not VIN- or model-filtered. It tests catalog candidates
on their configured ECU routes. On an already selected 11-bit, 500-kbit/s bus
it also attempts the fixed BMW DME/EGS routes; that does not mean the car was
identified as BMW. A positive response is still only a candidate until its
payload and formula have been checked against ECU identity and live behavior.
Not every catalog descriptor is necessarily scanned: only manually enabled,
source-backed entries that match the active role/route are queued. Haldex
experimental entries and automatic-poll-only behavior are outside this `d`
campaign.

### Per-scan comparison notes

| Pass / phase | Wall-clock time | ECU role / CAN route | Queue count | Positive / negative / timeout | Candidate DIDs to compare | Notes |
| --- | --- | --- | ---: | ---: | --- | --- |
| Engine off, normal polling | | | | | | |
| Engine running, normal polling | | | | | | |
| `d` pass 1 | | | | | | |
| Normal polling between scans | | | | | | |
| `d` pass 2 | | | | | | |
| Final normal polling | | | | | | |
| `d` pass 3 (optional) | | | | | | |

Compare repeated requests by ECU role, CAN route, service, identifier, response
length, and raw payload. For a candidate formula, check whether decoded values
are physically plausible and change consistently across engine-off/running
phases and repeated scans. Do not select a decoder based only on a plausible
single sample: two profiles can assign different formats to the same DID.
Retain negative-response NRCs and timeouts; they are useful evidence about
route/profile applicability and must not be silently discarded.

## Results and limitations

- Frames captured:
- ECU response IDs:
- CAN controller error counters and overflow flags:
- Unsupported or timed-out requests:
- DIDs verified and source/documentation:
- Physical CAN tests completed:
- Tests not run:
- Follow-up actions:

Do not report physical vehicle compatibility from a firmware build, simulator
test, or bench-only CAN test alone.


# Araç ve Test Tezgâhı Doğrulama Kaydı

Yalnızca uygun bir diagnostik konnektör ve uyumluluğu doğrulanmış bir arayüz kullanın.

İşleme Listen-Only (Yalnızca Dinleme) modunda başlayın. Aktif OBD isteklerini ancak seçilen baud hızı, CAN ID formatı, kablolama ve test düzeneği doğrulandıktan sonra etkinleştirin.

Elektriksel arayüz ve güç koruması uygun değilse test tezgâhı donanımını doğrudan araca bağlamayın.

## Kurulum Bilgileri (Setup)

- Tarih/saat:
- Operatör:
- Araç marka/model/yıl/pazar:
- VIN (gerekmiyorsa paylaşmadan önce gizleyin):
- Motor ve şanzıman:
- Donanım paketi, yakıt tipi, çekiş sistemi, şanzıman kodu:
- ECU/modül kimliği ve yazılım sürümü:
- ECU/TCU etiket parça numarası, donanım numarası, yazılım/kalibrasyon kimliği:
- Kart ve ekran paneli:
- Diagnostik konnektör/arayüz ve transceiver:
- CAN kontrolcüsü (ESP32-S3 yerleşik TWAI):
- CAN baud hızı ve ID formatı:
- Hat sonlandırması (terminasyon) ve ölçülen CANH-CANL direnci:
- Kontak/motor durumu:
- Firmware derleme kimliği/yapılandırması:
- Ortam sıcaklığı ve ilgili koşullar (soğuk/sıcak motor, yol/yük durumu):
- Oturum log dosyası/dosyaları ve UART kayıt dosyası:

## Test Kayıtları (Test Record)

| Test                                     | Beklenen sonuç                                                                  | Gözlemlenen sonuç / log referansı | Başarılı/Başarısız |
| ---------------------------------------- | ------------------------------------------------------------------------------- | --------------------------------- | ------------------ |
| TWAI Listen-Only başlangıcı              | Kontrolcü Listen-Only başlar ve çerçeve göndermez                               |                                   |                    |
| TWAI tanı bilgileri                      | Durum, sayaçlar ve uyarılar tutarlı biçimde raporlanır                          |                                   |                    |
| Pasif veri alımı                         | Geçerli CAN çerçeveleri veya belgelenmiş boşta hat                              |                                   |                    |
| Desteklenen PID keşfi                    | Bitmap yanıtı ECU bazında önbelleğe alınmalı                                    |                                   |                    |
| Mode 01 RPM (`01 0C`)                    | `41 0C A B`; RPM = `(256*A+B)/4`                                                |                                   |                    |
| Mode 01 soğutma suyu sıcaklığı (`01 05`) | `41 05 A`; sıcaklık = `A-40` °C                                                 |                                   |                    |
| Diğer desteklenen standart PID'ler       | Formül, aralık, birim ve yanıt uzunluğu doğrulanmalı                            |                                   |                    |
| ISO-TP çoklu çerçeve                     | FC, sıra numarası ve tamamlanma davranışı doğru olmalı                          |                                   |                    |
| Zaman aşımı / negatif yanıt              | Açık bir hata durumu oluşmalı; başarılıymış gibi görünen bir değer üretilmemeli |                                   |                    |
| UDS `0x22` okuma                         | Yalnızca belgelenmiş bir DID kullanılmalı; ham veri korunmalı                   |                                   |                    |

## Keşif Amaçlı DID Tarama Kampanyası (`d`)

Aynı test dizisini her farklı araç, motor/şanzıman konfigürasyonu ve ECU yazılım kimliği için uygulayın.

Her araç oturumu için düzenlenmemiş, orijinal bir seri konsol kaydı saklayın. Araç kayıtlarına gerçek zamanlı zaman damgaları ve aşama etiketleri ekleyin. Böylece kimlik, sorgulama ve tekrarlanan tarama logları birbiriyle eşleştirilebilir.

1\. Bağlantı ve ilk keşif

Diagnostik donanımı bağlayın ve motoru çalıştırmadan kontağı ON konumuna getirin.

Pasif CAN keşfinin ve geçerli Mode 01 bitmap alışverişinin tamamlanmasını bekleyin.

Otomatik VEH kimlik dizisinin tamamlanmasını bekleyin. `[VEH]` ve `[PROFILE]` çıktılarını ve ECU/TCU etiket bilgilerini kaydedin.

2\. Motor kapalıyken normal sorgulama

Motor kapalıyken normal PID ve profil tabanlı DID sorgulamasını 15–20 saniye boyunca gözlemleyin.

PID sorgulamasını etkin tutun. (`0` değeri, normal PID ve profil tabanlı DID sorgulamalarını birlikte devre dışı bırakır.)

Başlangıç/bitiş zamanlarını, ekranda görünen değerleri veya tekrarlanan ham yanıtları kaydedin.

3\. Motor çalışırken normal sorgulama

Motoru çalıştırın.

Normal sorgulamayı 20–30 saniye daha gözlemleyin ve bu aşamanın zamanını not edin.

Aracı sabit konumda ve yeterli havalandırma sağlanmış şekilde tutun. Ayrı ve güvenli bir test planı olmadan yol veya yük testleri gerçekleştirmeyin.

4\. İlk geniş kapsamlı DID taraması

Bir kez `d` komutunu gönderin.

Geniş kapsamlı taramanın tamamen bitmesini bekleyin. Yeni bir tarama başlatmadan önce şu mesajın görünmesini bekleyin:

`[OEM_DID_SCAN] Broad powertrain sweep completed`

Her yanıtsız DID için iki saniyeye kadar bekleme süresi bulunduğundan tarama 30 saniyeden daha uzun sürebilir.

Tarama devam ederken normal PID ve profil tabanlı DID sorgulamaları duraklatılır.

Motor ECU'su, TCU ve BMW aşamalarının tamamını ve tarama bitiş işaretini kaydedin.

5\. İkinci tarama ve karşılaştırma

Tarama tamamlandıktan sonra normal sorgulamanın yaklaşık 30 saniye çalışmasına izin verin.

Ardından tekrar `d` komutunu gönderin.

Yine tüm taramanın tamamlanmasını bekleyin. Tarama tamamlanmadıysa yalnızca eşit sürelerde alınmış ara görüntüleri karşılaştırmayın.

6\. Son normal sorgulama ve isteğe bağlı üçüncü tarama

30–40 saniye daha normal sorgulamayı gözlemleyin.

Üçüncü bir tarama faydalı olacaksa, normal sorgulama gözlemlerinden sonra `d` komutunu tekrar çalıştırın ve tamamlanmasını bekleyin.

Ek bir taramanın neden gerekli olduğunu kaydedin.

7\. Logların korunması

Aşağıdaki kayıtların tamamını içeren eksiksiz UART çıktısını saklayın:

- `REQUEST_SENT`
- `POSITIVE`
- `NEGATIVE`
- `TIMEOUT`
- `RAW_ONLY`
- `OEM_DID_DECODE`
- `DID_POLL`
- Aşama tamamlanma kayıtları (phase-completion records)

Her `d` çalıştırması, ECU aşamasına göre ayrı LittleFS oturum dosyaları oluşturur.

Mevcut konsolda bu dosyaları dışarı aktarmak için bir komut bulunmamaktadır. Bu nedenle dosyalar ayrıca çıkarılmadığı sürece temel teslimat/kayıt olarak seri port logunu saklayın.

### Önemli: Geniş Kapsamlı `d` Taramasının Sınırları

Geniş kapsamlı `d` taraması VIN veya araç modeline göre filtrelenmez. Yapılandırılmış ECU rotaları üzerinden katalogda bulunan aday DID'leri test eder.

Önceden 11-bit ve 500 kbit/s olarak seçilmiş bir CAN hattında BMW DME/EGS için sabit rotaları da dener.

Bu durum aracın BMW olarak tanımlandığı anlamına gelmez.

Bir DID'den alınan pozitif yanıt, yalnızca bir adaydır. Kesin doğrulama için yanıtın ham verisi ve çözümleme formülü ECU kimliği ve gerçek zamanlı çalışma davranışıyla karşılaştırılmalıdır.

Katalogdaki her tanımlayıcının mutlaka taranacağı garanti edilmez. Yalnızca:

- Manuel olarak etkinleştirilmiş,
- Kaynak dokümantasyonuna dayanan,
- Aktif ECU rolü/rotasıyla eşleşen

kayıtlar tarama kuyruğuna alınır.

Haldex deneysel kayıtları ve yalnızca otomatik sorgulama sırasında çalışan davranışlar bu `d` kampanyasının kapsamı dışındadır.

## Tarama Başına Karşılaştırma Notları

| Tarama / Aşama                        | Gerçek zaman | ECU rolü / CAN rotası | Kuyruk sayısı | Pozitif / Negatif / Zaman aşımı | Karşılaştırılacak aday DID'ler | Notlar |
| ------------------------------------- | ------------ | --------------------- | ------------- | ------------------------------- | ------------------------------ | ------ |
| Motor kapalı, normal sorgulama        |              |                       |               |                                 |                                |        |
| Motor çalışıyor, normal sorgulama     |              |                       |               |                                 |                                |        |
| `d` taraması 1                        |              |                       |               |                                 |                                |        |
| Taramalar arasındaki normal sorgulama |              |                       |               |                                 |                                |        |
| `d` taraması 2                        |              |                       |               |                                 |                                |        |
| Son normal sorgulama                  |              |                       |               |                                 |                                |        |
| `d` taraması 3 (isteğe bağlı)         |              |                       |               |                                 |                                |        |

Tekrarlanan istekleri aşağıdaki kriterlere göre karşılaştırın:

- ECU rolü
- CAN rotası
- Servis
- Tanımlayıcı (DID)
- Yanıt uzunluğu
- Ham veri (raw payload)

Bir aday çözümleme formülünü doğrularken, elde edilen değerlerin fiziksel olarak makul olup olmadığını ve motor kapalı/çalışır durumları ile tekrarlanan taramalarda tutarlı biçimde değişip değişmediğini kontrol edin.

Yalnızca tek bir örnekte makul görünen bir değere dayanarak çözümleme algoritması seçmeyin. İki farklı profil aynı DID'ye farklı veri formatları atayabilir.

Negatif yanıt kodlarını (NRC) ve zaman aşımı kayıtlarını koruyun. Bunlar ECU rotası ve profil uyumluluğu hakkında önemli kanıtlardır; sessizce silinmemeli veya göz ardı edilmemelidir.

## Sonuçlar ve Sınırlamalar (Results and Limitations)

- Yakalanan CAN çerçevesi sayısı:
- ECU yanıt ID'leri:
- CAN kontrolcüsü hata sayaçları ve taşma bayrakları:
- Desteklenmeyen veya zaman aşımına uğrayan istekler:
- Doğrulanan DID'ler ve kaynak/dokümantasyon:
- Tamamlanan fiziksel CAN testleri:
- Gerçekleştirilmeyen testler:
- Sonraki işlemler:

Önemli uyarı

Yalnızca firmware derlemesine, simülatör testine veya tezgâh CAN testine dayanarak fiziksel araç uyumluluğu doğrulanmış olarak raporlanmamalıdır.
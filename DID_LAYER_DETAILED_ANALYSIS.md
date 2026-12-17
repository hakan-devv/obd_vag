# OBD-VAG Projesi - DID KATMANI DETAYLANDI ANALİZİ

**Tarih:** 5 Kasım 2026  
**Versiyon:** 2.1  
**Konu:** UDS DID Katmanı Satır-Satır Kod İncelemesi

> **Source-of-truth update (5 Nov 2026):** Counts and current VAG/BMW
> transmission-temperature coverage below were checked against
> `uds_did_catalog.c`, `obd_client.c`, `isotp.c`, and `diag_ecu_profile.c`.
> Older analysis notes in this document that describe placeholder BMW
> temperature entries, a missing BMW route, or a BMW `0x2C` response-offset
> bug are superseded by the current-state sections below.

---

## 1. DID KATMANININ GENEL YAPISI

### 1.1 Dosya Haritası

```
components/oem_diagnostics/
├── uds_did_catalog.c       (404 descriptor table; current count below)
├── oem_did_scan.c          (DID tarama motoru)
├── uds_did_scheduler.c     (ECU batch operations)
├── diag_ecu_profile.c      (ECU role mapping)
└── include/
    └── uds_did_catalog.h   (Struct definitions)
```

### 1.2 DID Descriptor Yapısı

```c
typedef struct {
    uint16_t did;                    // DID değeri (16-bit)
    uint8_t service;                 // UDS/OEM read service (0x21, 0x22, 0x2C)
    uint8_t subfunction;             // 0x10 (BMW local) veya 0
    const char *decoder;             // "typed" | "raw" | "ASCII"
    
    diag_ecu_role_t role;           // ENGINE | TRANSMISSION | HALDEX | OTHER
    const char *profile_id;         // "vw-up-engine" | "bmw-n55" vb.
    
    const char *name;               // "Engine RPM" gibi
    const char *unit;               // "rpm", "°C", "bar", "%", "raw"
    const char *description;        // Detaylı açıklama + kaynak
    
    uint8_t min_length;             // Response minimum byte
    uint8_t max_length;             // Response maximum byte
    uint8_t data_offset;            // Response'de veri offset
    
    uds_did_decode_kind_t decode_kind;  // U8, S16_BE, FLOAT, ASCII vb.
    double scale;                   // Çarpan (formül)
    double offset;                  // Ek offset (formül)
    
    bool has_engineering_range;     // Min/max var mı?
    double engineering_min;         // Fiziksel minimum
    double engineering_max;         // Fiziksel maximum
    
    bool manual_probe_allowed;      // Manuel sorgu izinli mi?
    bool auto_query_allowed;        // ❌ TÜMÜ FALSE
    bool session_required;          // Diag session gerekli mi?
    
    uint32_t poll_interval_ms;      // Polling interval (0 = never)
    uint8_t priority;               // Sorgu önceliği (1-255)
    
    uds_did_validation_t validation;    // VEHICLE_VERIFIED, SAMPLE_CONFIRMED vb.
    const char *source_url;             // Kaynak dokumentasyon linki
} uds_did_descriptor_t;
```

---

## 2. MACRO TANIMLAMALARI - KODUN KALBI

### 2.1 DID_BASE Makrosu

```c
#define DID_BASE(_did, _role, _profile, _name, _unit, _desc, _len, _offset, _kind, _scale, _add, _manual, _validation, _source) \
    { 
        .did = (_did),                              // DID hex değeri
        .service = 0x22U,                          // ← UDS ReadDataByIdentifier
        .subfunction = 0U,                         // ← Standart DIDs için
        .decoder = "typed",                        // ← Decode yapılacak
        
        .role = (_role),                           // ENGINE | TRANSMISSION
        .profile_id = (_profile),                  // Model-specific
        .name = (_name),                           // Friendly name
        .unit = (_unit),                           // Birim
        .description = (_desc),                    // Detay
        
        .min_length = (_len),                      // Exact length
        .max_length = (_len),                      // Exact length
        .data_offset = (_offset),                  // 4 (0x62 + 2-byte DID)
        
        .decode_kind = (_kind),                    // U32_BE | S16_BE vb.
        .scale = (_scale),                         // 0.001, 0.1 vb.
        .offset = (_add),                          // -40, 0 vb.
        
        .has_engineering_range = false,            // Aralık yok
        .manual_probe_allowed = (_manual),         // true/false
        .auto_query_allowed = false,               // ← ASLA OTOMATIK!
        .session_required = false,                 // Session gerekli değil
        
        .poll_interval_ms = 0U,                    // Hiç polling
        .priority = 10U,                           // Default priority
        
        .validation = (_validation),               // Source-backed vb.
        .source_url = (_source)                    // URL
    }
```

### 2.2 DID_RANGE Makrosu

Aynı ancak engineering range içerir:

```c
.has_engineering_range = true,
.engineering_min = (_min),                  // Fiziksel minimum
.engineering_max = (_max),                  // Fiziksel maximum
```

### 2.3 DID_BMW_LOCAL Makrosu

BMW 0x2C/0x10 Local Identifiers için:

```c
.service = 0x2CU,                          // ← BMW Local Data
.subfunction = 0x10U,                      // ← BMW subfunction
.decoder = "typed",                        // ← Yine decode
.data_offset = 0U,                         // ← 0x6C 0x10 [data...]
```

### 2.4 DID_BMW_RAW Makrosu

Formülü olmayan BMW DIDs:

```c
.decoder = "raw",                          // ← Ham bytes
.decode_kind = UDS_DID_DECODE_RAW,         // ← Parsing yok
.min_length = 1U,
.max_length = 16U,                         // ← Variable
.manual_probe_allowed = true,              // ← Test et, sonra formül ekle
```

---

## 3. KATALOG İÇERİĞİ DETAYLI SAYIMI

### 3.1 Kategori Dağılımı

```
TOPLAM: 404 descriptor (current source count)

ENGINE Role (DIAG_ECU_ROLE_ENGINE):
├─ Identity descriptors (40)
└─ Other engine descriptors (320), including VAG and BMW N47/N63 entries

TRANSMISSION Role (DIAG_ECU_ROLE_TRANSMISSION):
└─ 40 descriptors; 23 unique manual service/identifier requests

HALDEX Role (DIAG_ECU_ROLE_HALDEX):
└─ Research-only                 : 4 DIDs (manual disabled)
```

### 3.2 Validation Level Dağılımı

The catalog has 360 manually probe-enabled descriptors and 44 that are not
manually probe-enabled. `auto_query_allowed` is false for all 404 catalog
descriptors. The broad `d` sweep sends each unique service/subfunction/
identifier request once per ECU role, then evaluates matching candidate
descriptors; there are currently 268 unique engine requests and 23 unique
transmission requests. The scan queue holds up to 512 entries per phase.

No catalog record is marked `VEHICLE_VERIFIED`. This means the catalog's
decoders have not been verified against a captured live response from the
specific target ECU; it does not mean that no vehicle CAN/PID testing has
occurred.

---

## 4. VW UP ENGINE - DETAYLANDI FORMÜL ANALİZİ

### 4.1 Enjeksiyon Süresi (3 Varyant!)

```c
// Variant 1: 0x15E7
DID_RANGE(0x15E7U, DIAG_ECU_ROLE_ENGINE, "vw-up-engine", 
          "Effective injection duration", "ms",
          "uint32 BE / 1000",
          4U, 0U, UDS_DID_DECODE_U32_BE, 
          0.001,              // ← SCALE: 1/1000
          0.0,                // ← OFFSET: 0
          0.0, 4294967.0,     // ← RANGE: 0 - 4M ms (!!!problematic)
          true, UDS_DID_VALIDATION_SAMPLE_CONFIRMED,
          "https://pelican.clutch.engineering/...");

// Variant 2: 0x128C (VW Up + Jetta)
DID_RANGE(0x128CU, ..., "Average injection time", "ms",
          "uint32 BE * 4 / 10000",
          4U, 0U, UDS_DID_DECODE_U32_BE,
          1.0 / 2500.0,       // ← SCALE: 4/10000 = 1/2500
          0.0,
          0.0, 1717986.0,
          true, UDS_DID_VALIDATION_SOURCE_BACKED, ...);

// Variant 3: 0x2003
DID_RANGE(0x2003U, ..., "Average injection time (variant 2)", "ms",
          "uint8 BE / 10",
          1U, 0U, UDS_DID_DECODE_U8,
          0.1,                // ← SCALE: 1/10
          0.0,
          0.0, 25.0,          // ← RANGE: 0-25 ms (realistik)
          true, UDS_DID_VALIDATION_SOURCE_BACKED, ...);
```

**BULGU:** Aynı parametrenin 3 farklı şekilde code lendiği!

- 0x15E7: uint32 BE / 1000 (4 byte, 4M ms'ye çıkıyor)
- 0x128C: uint32 BE * 4 / 10000 (daha optimize)
- 0x2003: uint8 / 10 (en basit, most common)

⚠️ **Sorun:** Hangisini kullanacağını bilmek zor!

### 4.2 Motor Yağı Sıcaklığı - Model-Spesifik

```c
// VW Up: 0x10A7
DID_RANGE(0x10A7U, ..., "Engine oil temperature", "°C",
          "sint16 BE / 100 degrees",
          2U, 0U, UDS_DID_DECODE_S16_BE,
          0.01,               // ← 1/100
          0.0,
          -327.68, 327.67,    // ← -40 to +215°C aralığı?
          true, UDS_DID_VALIDATION_SOURCE_BACKED, ...);

// Touareg: 0x10E6 (AYNIDID!)
DID_RANGE(0x10E6U, DIAG_ECU_ROLE_ENGINE, "vw-touareg-engine",
          "Engine oil temperature", "°C",
          "sint16 BE / 100 degrees (NOT knock retard, model-spesifik!)",
          2U, 0U, UDS_DID_DECODE_S16_BE,
          0.01,
          0.0,
          -327.68, 327.67,
          true, UDS_DID_VALIDATION_SOURCE_BACKED, ...);

// ANCAK: VW Up için 0x10E6 KNOCK RETARD'dır!!!
DID_RANGE(0x10E6U, DIAG_ECU_ROLE_ENGINE, "vw-up-engine",
          "Knock retard 2", "deg",
          "sint8 * 3/4 degree",
          1U, 0U, UDS_DID_DECODE_S8,
          0.75,
          0.0,
          -96.0, 95.25,
          true, UDS_DID_VALIDATION_SOURCE_BACKED, ...);
```

🚨 **BULGU:** Aynı DID (0x10E6) iki araç modelinde tamamen farklı anlamlar!
- Touareg: Oil Temperature
- VW Up: Knock Retard

**⚠️ RİSK:** Profile matching olmadan yanlış değer gösterilir!

### 4.3 Vuruntu (Knock) Sensörü DIDs Karışıklığı

```c
// Knock Sensor RAW VOLTAGE (sensor signal)
DID_RANGE(0x1126U, ..., "Knock sensor voltage cylinder 1", "V",
          "uint16 BE * 21333/4369000",
          2U, 0U, UDS_DID_DECODE_U16_BE,
          21333.0 / 4369000.0,  // ← Garip scale!
          0.0,
          0.0, 319.0,
          true, ...);

// Knock Retard ANGLE (ECU's correction)
DID_RANGE(0x10E6U, ..., "Knock retard 2", "deg",
          "sint8 * 3/4",
          1U, 0U, UDS_DID_DECODE_S8,
          0.75,
          0.0,
          -96.0, 95.25,
          true, ...);
```

**⚠️ UYARI:** Sensör voltajı ≠ Ateşleme geciktirmesi!

Kullanıcı 0x1126 sorguladığında ham voltajı görür, motor karakteristiğini görmez.

---

## 5. BMW DID - KAYNAK KODDAKİ GÜNCEL KAPSAM

The current source does **not** contain the earlier draft's claimed N55/B38/N20
temperature records. It contains BMW N47 DDE7 engine descriptors (service
`2C 10`) and the following transmission-temperature candidates:

| ECU/profile | Request | Decode | Scope / limit |
|---|---|---|---|
| N63 DME (`bmw-n63-dme`) | `22 58 2E` | signed 16-bit BE × `0.01 °C` | Modeled 8HP converter-outlet temperature; N63-specific, not universal BMW coverage. |
| EGS (`bmw-egs-atf-candidates`) | `22 DA 12` | unsigned 16-bit BE − `48 °C` | OBDb model/year-specific candidate. |
| EGS (`bmw-egs-atf-candidates`) | `21 0A` | unsigned 8-bit − `55 °C` | Legacy local identifier; selected older 3-Series/X3 coverage only. |

BMW enhanced ISO-TP addressing uses request CAN ID `6F1`, target byte `12`
for the N63 DME response ID `612`, or target byte `18` for EGS response ID
`618`; the response address byte is `F1`. These are explicit allow-listed
routes, not an observed ECU/profile match. The channels are only initialized
when the already selected bus is 11-bit and 500 kbit/s. `d` attempts the BMW
phases after the engine and configured VAG TCU phases; a route mismatch skips
that phase. This does not establish that the connected vehicle is BMW.

### 5.2 BMW N47 DDE7 (diesel) - 0x2C 0x10

```c
#define DID_BMW_LOCAL(_did, _role, _profile, _name, _unit, _desc, _len, _kind, _scale, _add, _manual, _validation, _source) \
    { 
        .did = (_did),
        .service = 0x2CU,                  // ← BMW Local Data Service!
        .subfunction = 0x10U,              // ← BMW subfunction
        .decoder = "typed",                // ← Yine decode edilecek
        .data_offset = 0U,                 // ← Response: 6C 10 [data...]
        ...
    }
```

The catalog contains typed and raw `2C 10` entries for the N47 DDE7 profile.
Raw entries deliberately have no asserted engineering conversion. The
implemented client expects the positive response form `6C 10 [data...]`:

```
Request:  2C 10 [local-ID high] [local-ID low]
Response: 6C 10 [data...]
```

The `6C 10` response parsing is implemented in the UDS client; it is not an
unresolved offset defect. The N47 records do not represent all BMW diesel ECUs.

### 5.3 VAG transmission-temperature candidates in the current catalog

The broad `d` sweep sends each request once on the VAG transmission route
`7E1` -> `7E9`, then reports only decoder interpretations matching that
request. Current source records are:

| Request | Model profiles | Decoder candidates |
|---|---|---|
| `22 21 04` | VW Touareg, Taos, Tiguan, Polo; Audi Q7, Q8, SQ2, Q3, A3; SEAT Leon, Ibiza, Arona, Tarraco | 13 profile records: `u8 - 40 °C`, `s8` direct °C, or `s16 little-endian` direct °C, as individually defined per profile. |
| `22 38 BF` | SEAT Leon, VW Polo | `s16 big-endian`, direct °C; catalogued as a separate temperature-2 channel. |
| `22 70 4E` | VW Tiguan, Polo; SEAT Tarraco, Leon | `u8 - 50 °C`; calculated temperature, not asserted to be the direct sensor value. |

These are source-backed candidates, not universal VAG definitions. The
current temperature records do not add a Škoda profile, do not establish
coverage for all model years or gearboxes, and do not provide a common manual
gearbox temperature request.

---

## 8. AUTO_QUERY_ALLOWED = FALSE (VERİ GÜVENLIĞI)

### 8.1 Kod Tasarımı

```c
.auto_query_allowed = false   // ← TÜM DIDs'te!
```

**Current behavior:** All descriptors in this OEM catalog set
`auto_query_allowed = false`. The profile-based DID poller is a separate
mechanism; this flag does not disable that poller. The broad `d` sweep is
explicitly user-triggered and does not require `v` to have been run first.
It scans source-backed candidates by ECU role and configured route and labels
candidate interpretations as unverified. A positive response is not proof of
profile identity or decoder correctness.

### 8.2 Manuel Sorgu Akışı

```c
// main/app_main.c
case 'v':
    obd_client_vehicle_identify();  // 15 kimlik DIDs
    break;

case 'd':
    obd_client_did_scan_powertrain_start();  // Geniş tarama
    break;
```

✅ **Behavior:** `d` is user-triggered; it does not automatically transmit the
entire exploratory catalog on every connection or reset.

---

## 9. DECODE_KIND TÜRLERI

```c
enum {
    UDS_DID_DECODE_RAW = 0,        // Formulsuz, bytes olarak
    UDS_DID_DECODE_U8 = 1,         // uint8
    UDS_DID_DECODE_S8 = 2,         // sint8
    UDS_DID_DECODE_U16_BE = 3,     // uint16 Big-Endian
    UDS_DID_DECODE_S16_BE = 4,     // sint16 Big-Endian
    UDS_DID_DECODE_U16_LE = 5,     // uint16 Little-Endian
    UDS_DID_DECODE_S16_LE = 6,     // sint16 Little-Endian
    UDS_DID_DECODE_U32_BE = 7,     // uint32 Big-Endian
    UDS_DID_DECODE_S32_BE = 8,     // sint32 Big-Endian
    UDS_DID_DECODE_ASCII = 9,      // String (VIN, codes)
};
```

### 9.1 Byte Order Uyarısı

```c
// Big-Endian (most common in automotive):
U16_BE: [MSB] [LSB]  →  value = MSB*256 + LSB

// Little-Endian (also used by entries in this VAG catalog):
U16_LE: [LSB] [MSB]  →  value = LSB + MSB*256
```

The decoder enum and implementation support both U16 and S16 little-endian.
For example, the VAG TCU `2104` profiles for VW Tiguan, Audi Q3, and SEAT
Tarraco use signed 16-bit little-endian values.

---

## 10. TAM ECU PROFIL EŞLEŞTIRMESI (Eksik)

The source implements VIN-brand and engine-family hints and profile candidate
pools. An exact ECU/TCU fingerprint match that proves the DID definitions
apply to a specific part/software/calibration is not implemented.

### 10.1 Şimdi: Fingerprint-less Scanning

```
'v' komutu:
  ✅ F190 (VIN): "1VWFE21CX2E......"
  ✅ F187 (Part): "06H906......"
  ✅ F189 (Version): "0051"
  ✅ F1A3 (Hardware): "0123"
  ✅ F804 (Calibration ID): "5M0906018EB"
  
Sonuç: RAW output, formül belirsiz
```

### 10.2 Gerekli: ECU Fingerprint Database

```c
struct {
    const char *profile_name;        // "VW-Up-2019-MT1.4"
    const char *vin_pattern;         // "3VW*", etc.
    const char *part_number;         // "061906013**"
    const char *calibration_id;      // "5M0906013AB"
    const char **valid_did_ids;      // Pointer to array
    size_t valid_did_count;
} ecru_profile_db[];
```

---

## 11. MANUEL vs OTOMATIK SORGU FARKLARI

| Özellik | Manuel Sorgu ('d') | Otomatik (yapılmıyor) |
|---------|---|---|
| Tetikleyici | Kullanıcı komutu | Canlı polling |
| Hız | Slow (200ms/DID) | Fast (20ms/PID) |
| Güvenlik | ✅ Safe | ⚠️ Risk |
| Formül Validation | ⚠️ None | ❌ Would be risky |
| Profile Matching | ⚠️ After-the-fact | ❌ Would need prior |

**Güncel durum:** `d` is an explicit user-triggered broad scan, not automatic
polling. The catalog entries remain `auto_query_allowed = false`. When `d`
starts without a profile filter, engine/VAG and BMW candidates are kept on
their respective routes and roles; a positive response still does not prove a
specific vehicle/ECU profile or validate the candidate decoder.

---

## 12. KRİTİK BULGULAR ÖZETI

### 🔴 Ciddi

1. **0x10E6 Aynı DIDs Çakışması**
   - Up: Knock Retard
   - Touareg: Oil Temperature
   → Yanlış tercüme riski!

2. **BMW 0x2C response format is distinct**
   - `0x22` echoes the two-byte DID after positive service `0x62`.
   - BMW `0x2C 0x10` positive response echoes service/subfunction as `0x6C 0x10`.
   - The current UDS client handles this response format; it is not an
     outstanding known offset defect. Hardware validation is still required.

3. **Enjeksiyon Süresi 3 Varyant**
   - Hangisini kullanacağı bilinmiyor
   → Engine mapping hatası!

### 🟠 Orta

4. **BMW ve VAG kapsamı model/yıl bazlı ve eksik**
   - N63 `582E` and selected EGS `DA12` / `21 0A` candidates do not provide
     universal BMW coverage.
   - No Škoda transmission-temperature record or common manual-gearbox
     temperature query is present in the current catalog.

### 🟡 Hafif

6. **Exact ECU profile validation remains incomplete**
   - VIN/engine-family hints do not prove the transmission ECU software matches
     a catalog profile.
   - Vehicle captures and verified ECU/gearbox fingerprints are still needed.

---

## 13. ÖNERİLER

1. **Acil:** DID çakışma matrisi oluştur
2. **Acil:** Capture vehicle-specific responses and validate decoder/profile mappings.
3. **Haftalar:** Research and add only source-backed model/year DID definitions.
4. **Uzun:** Profile matching database

**Dosya oluşturma tarihi:** 4 Kasım 2026  
**Son güncelleme:** 5 Kasım 2026; current counts, BMW/VAG temperature scope,
ISO-TP routes, and scan behavior cross-checked against source.

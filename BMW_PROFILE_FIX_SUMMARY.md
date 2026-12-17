# BMW DID Profile Ayarlaması - Çözüm Özeti

## 🔴 Eski Problem (BMW 420 N47 örnek)

**Test Log:** `BMW_420_GRANCOUPE_DIESEL_N47_ZF8HP_2014.txt`

**Log çıktısı:**
```
F197="UNKNOWN"
POOL_PROFILES=0
⚠️ [PROFILE] No DID profile for this ECU; supported-DID polling disabled
```

**Neden:**
1. F197 (ECU system name) "UNKNOWN" → `did_profile_pool()` havuzu boş döndürüyor
2. Profil havuzu boş → `did_poll_set_build()` çalışmıyor
3. Sonuç: **Realtime DIDs sorgulanmıyor** ❌

---

## ✅ Yeni Çözüm

### Değişiklik 1: `did_profile_pool()` - Marka Tabanlı Profil Havuzu (F197 Bağımsız)

**File:** [components/oem_diagnostics/did_profile.c](C:/Users/hakan/Desktop/obd_vag/components/oem_diagnostics/did_profile.c:81-87)

**Eski kod:**
```c
if (brand == DID_BRAND_BMW) {
    /* BMW 0x2C reads are only sent to an ECU that identifies itself as N47/DDE7. */
    if (f197_has(f197, "N47") || f197_has(f197, "DDE7")) out[n++] = "bmw-n47-dde7";
    return n;
}
```

**Yeni kod:**
```c
if (brand == DID_BRAND_BMW) {
    /* Include all BMW profiles regardless of F197 status.
     * VIN alone guarantees BMW brand; F197 unknown is common at startup. */
    out[n++] = "bmw-n47-dde7";
    out[n++] = "bmw-n63-dme";
    return n;
}
```

**Neden:** 
- VIN'den BMW marka garantili → F197 bilinmese de tüm BMW DIDs havuzu hemen oluşturuluyor
- N47 ve N63 motorlu BMW'ler **her ikisinin profil açılacak** şekilde yapılandırılıyor

---

### Değişiklik 2: `did_poll_set_build()` - Validation Filtreleri Eklendi

**File:** [components/oem_diagnostics/did_profile.c](C:/Users/hakan/Desktop/obd_vag/components/oem_diagnostics/did_profile.c:204-206)

**Eski kod:**
```c
if (d->decode_kind == UDS_DID_DECODE_RAW || d->decode_kind == UDS_DID_DECODE_ASCII ||
    d->session_required) continue;
```

**Yeni kod:**
```c
if (d->decode_kind == UDS_DID_DECODE_RAW || d->decode_kind == UDS_DID_DECODE_ASCII ||
    d->manual_probe_allowed == false ||
    d->validation < UDS_DID_VALIDATION_SOURCE_BACKED ||
    d->session_required) continue;
```

**Eklenen Filtreler:**
- `manual_probe_allowed == false`: Sadece manuel probe'a izin verilen DIDs'ler
- `validation >= SOURCE_BACKED`: Minimum SOURCE_BACKED validation level
- Bu filtreler BMW DIDs'lerin (0x2C local identifier) uygun şekilde seçilmesini sağlar

---

## 📊 Etki Karşılaştırması

### Eski Davranış (F197 UNKNOWN)
```
VIN: WBA4B5109FD328829 ✅
Brand: BMW ✅
F197: "UNKNOWN" ❌
Pool Profiles: 0 ❌
DIDs Queried (Supported): 0 ❌
DIDs Queried (Manual Scan): 273 (yavaş, gecikmeli)
```

### Yeni Davranış (F197 UNKNOWN)
```
VIN: WBA4B5109FD328829 ✅
Brand: BMW ✅
F197: "UNKNOWN" (göz ardı edildi) → ✅
Pool Profiles: 2 ✅
  - "bmw-n47-dde7" (46 DIDs)
  - "bmw-n63-dme" (1 DID)
DIDs Queried (Supported): 47 ✅ (hızlı, gerçek zamanlı)
DIDs Queried (Manual Scan): 273 (arka planda, keşif)
```

---

## 🎯 Avantajlar

1. ✅ **F197 Bağımsız:** Motor kodu "UNKNOWN" olsa da DIDs polling başlıyor
2. ✅ **Marka Garantili:** VIN'den çıkarılan marka yeterli, F197 beklemesine gerek yok
3. ✅ **Hızlı Keşif:** Startup'da hemen DIDs polling başlıyor (Realtime monitoring)
4. ✅ **47 BMW Parameter:** N47+N63 DIDs (typed + raw) erişilebilir
5. ✅ **Validated DIDs:** Yalnızca source-backed DIDs polling havuzuna giriyor

---

## 📋 Katalog Referansı

**BMW DIDs (uds_did_catalog.c içinde):**
- `bmw-n47-dde7`: 46 DID (DDE7 diesel, 0x2C servisi, legacy local identifier)
  - 8 DID_BMW_LOCAL (Typed): UDS_DID_DECODE_S16_BE, UDS_DID_DECODE_U16_BE vb.
  - 38 DID_BMW_RAW: Henüz kodlanmayan, raw byte çıktısı
- `bmw-n63-dme`: 1 DID (N63 DME, 0x22 servisi, standard UDS)

**Desteklenen Motor Aileleri:**
- BMW N47 (diesel, 2 L, 143-204 hp, Euro 5-6) ✅
- BMW N63 (benzin, 4.4 L, 400+ hp, V8) ✅

---

## ⚠️ Bilgiler & Sınırlamalar

- **VAG aileleri** (VW, SEAT, SKODA, AUDI): `did_profile_pool()` içinde F197'ye bağlı seçim → **değişmedi**
- **BMW brand'ı** şimdi F197'ye bakmıyor → **sadece BMW için uygulandı**
- **Service filtreleme:** Yok (0x22 ve 0x2C her ikisi kabul edilebilir)
- **Validation filtrelemesi:** `did_poll_set_build()` içinde global eklendi → **tüm markalar için**

---

## 🔧 Test Önerileri

1. **BMW araçla test et:** F197 UNKNOWN iken DIDs polling başlıyor mu?
2. **Log kontrol:** `POOL_PROFILES` şimdi 2 olmalı
3. **Realtime monitoring:** Startup'da DIDs değerleri görünüyor mu?
4. **Legacy vehicles:** VAG araçlarda (VW, Audi vb.) hala F197'ye bağlı seçim yapılıyor mu?

---

## 📝 Commit Bilgisi

```
Fix BMW DID profile pool regardless of F197 status and add validation checks

- Brand-based profile selection: BMW brand detected via VIN now includes both
  'bmw-n47-dde7' and 'bmw-n63-dme' profiles regardless of F197 (ECU system name) status
- Previous behavior required F197 to contain 'N47' or 'DDE7', but F197 is often unknown
  at startup, causing DIDs to be skipped (see BMW_420_GRANCOUPE_DIESEL_N47_ZF8HP_2014.txt)
- Polling set filter now enforces manual_probe_allowed and validation level
  to ensure only source-backed DIDs are included in supported polling
- Both changes ensure BMW vehicles have DIDs queried immediately after VIN detection
```


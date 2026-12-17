#include "did_profile.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static const char *const s_vag_engine_profiles[] = {
    "vw-up-engine",     "vw-jetta-engine",    "vw-taigo-engine",
    "vw-touareg-engine", "seat-mii-engine",   "seat-ateca-engine",
    /* Last on purpose: model-specific entries win when the same DID is defined twice. */
    "vag-engine-community",
};

static bool wmi_is(const char *vin, const char *wmi)
{
    return strncmp(vin, wmi, 3U) == 0;
}

did_brand_t did_profile_brand_from_vin(const char *vin)
{
    if (vin == NULL || strnlen(vin, 4U) < 3U)
        return DID_BRAND_UNKNOWN;

    static const char *const bmw[] = {
        "WBA", "WBS", "WBY", "WBX",
        "5UX", "5UM", "5YM", "4US",
        "3MW", "3MF"
    };

    static const char *const audi[] = {
        "WAU", "WUA", "TRU", "WA1", "93U"
    };

    static const char *const vw[] = {
        "WVW", "WVG", "WV1", "WV2",
        "WV3", "WV5", "VWV", "3VW",
        "1VW", "1V1", "9BW", "AAV",
        "LFV", "LSV", "8AW", "XW8"
    };

    static const char *const skoda[] = {
        "TMB", "TMP"
    };

    static const char *const seat[] = {
        "VSS"
    };

    for (size_t i = 0; i < sizeof(bmw) / sizeof(bmw[0]); ++i)
        if (wmi_is(vin, bmw[i])) return DID_BRAND_BMW;

    for (size_t i = 0; i < sizeof(audi) / sizeof(audi[0]); ++i)
        if (wmi_is(vin, audi[i])) return DID_BRAND_AUDI;

    for (size_t i = 0; i < sizeof(skoda) / sizeof(skoda[0]); ++i)
        if (wmi_is(vin, skoda[i])) return DID_BRAND_SKODA;

    for (size_t i = 0; i < sizeof(seat) / sizeof(seat[0]); ++i)
        if (wmi_is(vin, seat[i])) return DID_BRAND_SEAT;

    for (size_t i = 0; i < sizeof(vw) / sizeof(vw[0]); ++i)
        if (wmi_is(vin, vw[i])) return DID_BRAND_VW;

    return DID_BRAND_UNKNOWN;
}

const char *did_profile_brand_name(did_brand_t brand)
{
    switch (brand) {
    case DID_BRAND_VW: return "VW";
    case DID_BRAND_SEAT: return "SEAT";
    case DID_BRAND_SKODA: return "SKODA";
    case DID_BRAND_AUDI: return "AUDI";
    case DID_BRAND_BMW: return "BMW";
    default: return "UNKNOWN";
    }
}

did_fuel_t did_profile_fuel_from_pid(uint8_t code)
{
    switch (code) {
    case 0x01U: case 0x09U: case 0x11U: return DID_FUEL_GASOLINE;
    case 0x04U: case 0x13U: case 0x17U: return DID_FUEL_DIESEL;
    default: return DID_FUEL_UNKNOWN;
    }
}

const char *did_profile_fuel_code_name(uint8_t code)
{
    static const char *const names[] = {
        "Not available", "Gasoline", "Methanol", "Ethanol", "Diesel", "LPG",
        "CNG", "Propane", "Electric", "Bifuel gasoline", "Bifuel methanol",
        "Bifuel ethanol", "Bifuel LPG", "Bifuel CNG", "Bifuel propane",
        "Bifuel electricity", "Bifuel electric and combustion", "Hybrid gasoline",
        "Hybrid ethanol", "Hybrid diesel", "Hybrid electric",
        "Hybrid electric and combustion", "Hybrid regenerative", "Bifuel diesel",
    };
    return code < sizeof(names) / sizeof(names[0]) ? names[code] : "Reserved/unknown";
}

static bool f197_has(const char *f197, const char *token)
{
    return f197 != NULL && strstr(f197, token) != NULL;
}

static bool engine_span_equal_ci(const char *a, size_t a_len,
                                 const char *b, size_t b_len)
{
    if (a_len != b_len) {
        return false;
    }

    for (size_t i = 0U; i < a_len; ++i) {
        if (toupper((unsigned char)a[i]) !=
            toupper((unsigned char)b[i])) {
            return false;
        }
    }

    return true;
}

static bool engine_token_in_list(const char *token, size_t token_len,
                                 const char *list)
{
    const char *p = list;

    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',') {
            ++p;
        }

        const char *start = p;

        while (*p != '\0' && *p != ' ' &&
               *p != '\t' && *p != ',') {
            ++p;
        }

        if (p != start &&
            engine_span_equal_ci(token, token_len,
                                 start, (size_t)(p - start))) {
            return true;
        }
    }

    return false;
}

static bool engine_token_has_prefix(const char *token, size_t token_len,
                                    const char *prefix)
{
    const size_t prefix_len = strlen(prefix);

    return token_len >= prefix_len &&
           engine_span_equal_ci(token, prefix_len,
                                prefix, prefix_len);
}

const char *did_profile_engine_family(const char *engine_code)
{
    static const struct {
        const char *family;
        const char *codes;
    } vag[] = {
        {
            "EA111-TSI",
            "BBM BTS BXW BZG CAVA CAVB CAVC CAVD CAVE CAVF "
            "CAXA CAXC CBZA CBZB CBZC CTHA CTHB CTHC CTHD "
            "CTHE CTHF CTJB CTJC"
        },
        {
            "EA111-MPI",
            "CFNA CFNB CNKA CNUB CNWB CGGA CGGB CGPA CGPB CGPC"
        },
        {
            "EA211",
            "CHYA CHYB CHZB CHZD CHZJ CHPA CHPB CJZA CJZB "
            "CJZC CJZD CZCA CZCC CZDA CZEA CYVA CYVB "
            "DKLA DKLB DKLD DKRA DKRF DKJA DLAA DLAC "
            "DUSA DUSB DJKA DADA DACA DPCA DFYA DACB "
            "DPBA DPBC DPBE DXDB DXDC DNKA CWVA CWVB"
        },
        {
            "EA113",
            "BWA BWE BWJ CCSA CDLA CDLD CDLF CDLG CDLJ "
            "CDLK CFMA CHGA CMXA"
        },
        {
            "EA888-GEN1-2",
            "CAEB CBFA CCTA CCTB CCZA CCZB CCZC CCZD "
            "CDAA CDAB CDHA CDHB CDNB CDNC"
        },
        {
            "EA888-GEN3-4",
            "CHHA CHHB CJSA CJSB CJXC CJXE CJXG CJXH "
            "CJXK CNCD CZPA CZPB DKTA DKTB DKZA DKZC "
            "DNUA DNUE DLBA DNPA DNPB DRNA DRYA DNNA "
            "DMSA DNFB DNFC DNFF DNFG DSFA DLVB DMSB"
        },
        {
            "EA837-V6-TFSI",
            "CGWB CGWC CGXC CTUA CTUB CREC"
        },
        {
            "EA839-V6-TFSI",
            "CWGD CZSE DECA"
        },
        {
            "EA855-2.5TFSI",
            "DAZA DNWA"
        },
        {
            "EA390-VR6",
            "CDVA"
        },
        {
            "EA188-PD-TDI",
            "BKD BLS BMM BMN BMP BMS BNM BNV BXE BXJ CEGA"
        },
        {
            "EA189-CR-TDI",
            "CAGA CAGB CAGC CAHA CAHB CAYB CAYC CAYD CAYE "
            "CBBB CBDB CFFA CFFB CFFE CFGB CFGC CFHC CFHD "
            "CFHA CFHF CFJA CFWA CGLB CGLC CGLD "
            "CJCA CJCB CJCC CLCA CUUA CUUB"
        },
        {
            "EA288-TDI",
            "CKFB CKFC CLHA CLHB CRKA CRKB CRBC CRBD CRFA CRFC "
            "CRLB CRMB CRVC CRVA CUNA CUPA CUSA CUSB CUTA "
            "CYKA DCXA DCYA DBGC DDYA DDYB DEJA DESA DETA "
            "DEUA DEUC DFEA DFFA DFGA DFHA DGCA DGTA DGTE "
            "DJGA DSRA DSRB DTRB DTRC DTRD DTRF DTRA "
            "DTSA DTSB DTTA DTTC DTUA DXPA DXRB CXXA CXXB"
        },
        {
            "EA897-V6-TDI",
            "CDUC CDUD CGQB CRTC CRTD CSWB CVMD CVUA "
            "CZVA CZVB CZVE CZVF DCPC DCPE DDVB DDVC "
            "DHXA DMKC DPYC DDXA DDXC DDXD DDXE"
        },
        {
            "EA898-V8-TDI",
            "CZAC DHVA DMVB"
        }
    };

    static const struct {
        const char *prefix;
        const char *family;
    } bmw[] = {
        {"M57", "BMW-M57"},
        {"N13", "BMW-N13"},
        {"N16", "BMW-N16"},
        {"N18", "BMW-N18"},
        {"N20", "BMW-N20"},
        {"N26", "BMW-N26"},
        {"N43", "BMW-N43"},
        {"N45", "BMW-N45"},
        {"N46", "BMW-N46"},
        {"N47", "BMW-N47"},
        {"N51", "BMW-N51"},
        {"N52", "BMW-N52"},
        {"N53", "BMW-N53"},
        {"N54", "BMW-N54"},
        {"N55", "BMW-N55"},
        {"N57", "BMW-N57"},
        {"N62", "BMW-N62"},
        {"N63", "BMW-N63"},
        {"N74", "BMW-N74"},
        {"S55", "BMW-S55"},
        {"S58", "BMW-S58"},
        {"S63", "BMW-S63"},
        {"S65", "BMW-S65"},
        {"S68", "BMW-S68"},
        {"S85", "BMW-S85"},
        {"B37", "BMW-B37"},
        {"B38", "BMW-B38"},
        {"B46", "BMW-B46"},
        {"B47", "BMW-B47"},
        {"B48", "BMW-B48"},
        {"B57", "BMW-B57"},
        {"B58", "BMW-B58"}
    };

    if (engine_code == NULL || engine_code[0] == '\0') {
        return NULL;
    }

    const char *p = engine_code;

    while (*p != '\0') {
        while (*p != '\0' &&
               !isalnum((unsigned char)*p)) {
            ++p;
        }

        const char *start = p;

        while (*p != '\0' &&
               isalnum((unsigned char)*p)) {
            ++p;
        }

        const size_t len = (size_t)(p - start);

        if (len == 0U) {
            continue;
        }

        for (size_t i = 0U; i < sizeof(vag) / sizeof(vag[0]); ++i) {
            if (engine_token_in_list(start, len, vag[i].codes)) {
                return vag[i].family;
            }
        }

        for (size_t i = 0U; i < sizeof(bmw) / sizeof(bmw[0]); ++i) {
            if (engine_token_has_prefix(start, len, bmw[i].prefix)) {
                return bmw[i].family;
            }
        }
    }

    return NULL;
}
size_t did_profile_pool(did_brand_t brand, const char *f197,
                        const char *out[DID_PROFILE_POOL_MAX])
{
    size_t n = 0U;
    const size_t vag_count = sizeof(s_vag_engine_profiles) / sizeof(s_vag_engine_profiles[0]);
    bool vag_family = brand == DID_BRAND_VW || brand == DID_BRAND_SEAT ||
                      brand == DID_BRAND_SKODA || brand == DID_BRAND_AUDI;

    if (brand == DID_BRAND_BMW) {
        /* Include all BMW profiles regardless of F197 status.
         * VIN alone guarantees BMW brand; F197 unknown is common at startup. */
        out[n++] = "bmw-n47-dde7";
        out[n++] = "bmw-n63-dme";
        return n;
    }
    if (!vag_family && brand == DID_BRAND_UNKNOWN &&
        (f197_has(f197, "MED17") || f197_has(f197, "MED 17") ||
         f197_has(f197, "ME17") || f197_has(f197, "MEB") || f197_has(f197, "VAG"))) {
        vag_family = true;
    }
    if (!vag_family) return 0U;

    /* The brand's own entries first: the same DID means different things per model. */
    if (brand == DID_BRAND_SEAT) {
        out[n++] = "seat-mii-engine";
        out[n++] = "seat-ateca-engine";
    } else if (brand == DID_BRAND_SKODA) {
        out[n++] = "skoda-octavia-engine";
    } else if (brand == DID_BRAND_AUDI) {
        out[n++] = "audi-uds-powertrain-candidates";
        out[n++] = "audi-a6-md1";
    }
    for (size_t i = 0; i < vag_count && n < DID_PROFILE_POOL_MAX; ++i) {
        bool dup = false;
        for (size_t j = 0; j < n; ++j) {
            if (strcmp(out[j], s_vag_engine_profiles[i]) == 0) dup = true;
        }
        if (!dup) out[n++] = s_vag_engine_profiles[i];
    }
    return n;
}

size_t did_profile_pool_for_fuel(did_brand_t brand, const char *f197,
                                 did_fuel_t fuel, const char *out[DID_PROFILE_POOL_MAX])
{
    const size_t count = did_profile_pool(brand, f197, out);
    if (brand != DID_BRAND_BMW || fuel == DID_FUEL_UNKNOWN) return count;
    size_t kept = 0U;
    for (size_t i = 0U; i < count; ++i) {
        if ((fuel == DID_FUEL_GASOLINE && strcmp(out[i], "bmw-n47-dde7") == 0) ||
            (fuel == DID_FUEL_DIESEL && strcmp(out[i], "bmw-n63-dme") == 0)) continue;
        out[kept++] = out[i];
    }
    return kept;
}

size_t did_profile_transmission_pool(did_brand_t brand,
                                     const char *out[DID_PROFILE_POOL_MAX])
{
    static const char *const vw[] = {
        "vw-tiguan-tcu", "vw-polo-tcu", "vw-touareg-tcu", "vw-taos-tcu",
        "vw-jetta-tcu", "vw-jetta-2021-tcu", "vw-taigo-dl382-tcu",
    };
    static const char *const audi[] = {
        "audi-q7-tcu", "audi-q8-tcu", "audi-sq2-tcu", "audi-q3-tcu",
        "audi-a3-tcu", "audi-uds-powertrain-candidates",
    };
    static const char *const seat[] = {
        "seat-leon-tcu", "seat-ibiza-tcu", "seat-arona-tcu", "seat-tarraco-tcu",
    };
    static const char *const skoda[] = {"skoda-tcu-candidates"};
    static const char *const bmw[] = {"bmw-egs-atf-candidates"};
    const char *const *profiles = NULL;
    size_t count = 0U;
    switch (brand) {
    case DID_BRAND_VW: profiles = vw; count = sizeof(vw) / sizeof(vw[0]); break;
    case DID_BRAND_AUDI: profiles = audi; count = sizeof(audi) / sizeof(audi[0]); break;
    case DID_BRAND_SEAT: profiles = seat; count = sizeof(seat) / sizeof(seat[0]); break;
    case DID_BRAND_SKODA: profiles = skoda; count = sizeof(skoda) / sizeof(skoda[0]); break;
    case DID_BRAND_BMW: profiles = bmw; count = sizeof(bmw) / sizeof(bmw[0]); break;
    default: break;
    }
    for (size_t i = 0U; i < count; ++i) out[i] = profiles[i];
    return count;
}

uint16_t did_profile_identity_did_at(size_t index, const uint16_t *core, size_t core_count)
{
    if (core != NULL && index < core_count) return core[index];
    size_t skip = index - (core != NULL ? core_count : 0U);
    size_t count = 0U;
    const uds_did_descriptor_t *catalog = uds_did_catalog_table(&count);
    for (size_t i = 0; catalog != NULL && i < count; ++i) {
        const uds_did_descriptor_t *d = &catalog[i];
        if (d->role != DIAG_ECU_ROLE_ENGINE || d->service != 0x22U ||
            d->profile_id == NULL || strcmp(d->profile_id, "vag-uds-identity") != 0) continue;
        bool in_core = false;
        for (size_t k = 0; core != NULL && k < core_count; ++k) {
            if (core[k] == d->did) in_core = true;
        }
        if (in_core) continue;
        if (skip == 0U) return d->did;
        --skip;
    }
    return 0U;
}

void did_profile_decode_identity(uint16_t did, const uint8_t *data, size_t length,
                                 char *out, size_t out_size)
{
    if (out == NULL || out_size == 0U) return;
    out[0] = '\0';
    if (data == NULL || length == 0U) return;

    /* ISO 14229 dates: 3 BCD bytes YY MM DD. */
    if ((did == 0xF18BU || did == 0xF199U || did == 0xF19BU || did == 0xF19DU) && length == 3U &&
        (data[0] & 0x0FU) < 10U && (data[0] >> 4) < 10U && (data[1] & 0x0FU) < 10U &&
        (data[1] >> 4) < 10U && (data[2] & 0x0FU) < 10U && (data[2] >> 4) < 10U) {
        (void)snprintf(out, out_size, "20%02X-%02X-%02X", data[0], data[1], data[2]);
        return;
    }
    if (did == 0xF186U && length == 1U) {
        (void)snprintf(out, out_size, "session 0x%02X%s", data[0],
                       data[0] == 0x01U ? " (default)" : "");
        return;
    }
    size_t trimmed = length;
    while (trimmed > 0U && (data[trimmed - 1U] == 0x00U || data[trimmed - 1U] == 0xFFU ||
                            data[trimmed - 1U] == 0x20U)) {
        --trimmed;
    }
    bool printable = trimmed > 0U;
    for (size_t i = 0; i < trimmed; ++i) {
        if (data[i] < 0x20U || data[i] > 0x7EU) printable = false;
    }
    if (printable && did != 0xF806U) {
        size_t n = trimmed < out_size - 1U ? trimmed : out_size - 1U;
        memcpy(out, data, n);
        out[n] = '\0';
        return;
    }
    /* Non-text identification data (CVN, BCD dates, flags): decoded as hex words. */
    size_t used = 0U;
    for (size_t i = 0; i < length && used + 3U < out_size; ++i) {
        used += (size_t)snprintf(out + used, out_size - used, i == 0U ? "%02X" : " %02X", data[i]);
    }
}

void did_poll_set_init(did_poll_set_t *set)
{
    if (set != NULL) memset(set, 0, sizeof(*set));
}

/* These are candidate-specific targets, not proof that the ECU implements the
 * catalog interpretation. Profiles can assign different meanings to one DID. */
typedef struct {
    const char *profile;
    uint8_t service;
    uint32_t interval_ms;
    uint16_t dids[32];
} did_timing_group_t;

static const did_timing_group_t s_did_timing[] = {
    {"vw-up-engine", 0x22U, 1000U,
     {0x10E6U, 0x177DU, 0x381DU, 0x1503U, 0x2025U, 0x1AB8U,
      0x1169U, 0x11F0U, 0x1010U, 0x2002U, 0x437CU, 0x11B9U}},
    {"vw-up-engine", 0x22U, 2000U,
     {0x10E5U, 0x10A7U, 0x11BDU, 0x1632U, 0x1102U, 0x15B7U, 0x201AU, 0x179EU,
      0x202FU, 0x40D5U, 0x51D4U, 0x1065U, 0xF442U, 0x1221U}},
    {"vw-up-engine", 0x22U, 30000U,
     {0x10D3U, 0x10DEU, 0x11C9U, 0x11FFU, 0x1200U, 0x1201U, 0x1202U,
      0xF41FU, 0xF433U, 0xF446U, 0x1504U, 0x58D1U, 0x1230U}},
    {"vw-jetta-engine", 0x22U, 1000U, {0x1057U, 0x11F0U, 0x11E0U}},
    {"vw-jetta-engine", 0x22U, 2000U, {0x16EEU, 0x20A1U, 0x51D4U, 0x1065U}},
    {"vw-taigo-engine", 0x22U, 1000U, {0x1057U, 0x111EU}},
    {"vw-taigo-engine", 0x22U, 2000U, {0x201AU, 0x179EU, 0x202FU, 0x40D5U}},
    {"vw-touareg-engine", 0x22U, 1000U, {0x181AU}},
    {"vw-touareg-engine", 0x22U, 2000U, {0x13F4U, 0x13F6U, 0x10E6U, 0x1314U, 0x11BEU}},
    {"vw-touareg-engine", 0x22U, 30000U,
     {0x10D0U, 0x10D1U, 0x10D2U, 0x10D3U, 0x10D4U, 0x10D6U, 0x10D7U,
      0x10D8U, 0x10D9U, 0x10DAU, 0x10DCU, 0x10DDU, 0x10DEU, 0x10DFU}},
    {"seat-ateca-engine", 0x22U, 1000U, {0x1057U}},
    {"seat-ateca-engine", 0x22U, 2000U, {0xF442U, 0x1108U, 0x3EA9U}},
    {"seat-ateca-engine", 0x22U, 30000U, {0x16ECU, 0x16EDU}},
    {"skoda-octavia-engine", 0x22U, 1000U, {0x1057U}},
    {"skoda-octavia-engine", 0x22U, 2000U, {0x1798U, 0xF442U, 0x1356U}},
    {"skoda-octavia-engine", 0x22U, 30000U, {0x16ECU, 0x16EDU, 0x1164U}},
    {"vag-engine-community", 0x22U, 1000U,
     {0x200AU, 0x200BU, 0x200CU, 0x200DU, 0x294AU, 0x11C8U, 0x1047U}},
    {"vag-engine-community", 0x22U, 2000U,
     {0x179CU, 0x1063U, 0x1001U, 0x149EU, 0x1628U, 0x10FBU, 0x14F7U,
      0x166FU, 0x1670U, 0x1282U, 0x1298U, 0x1299U}},
    {"vag-engine-community", 0x22U, 30000U, {0x100CU, 0x14B4U, 0x11BCU}},
    {"audi-uds-powertrain-candidates", 0x22U, 30000U, {0x11C4U, 0x11C5U, 0x11BAU}},
    {"audi-a6-md1", 0x22U, 1000U, {0x103CU, 0x1047U}},
    {"audi-a6-md1", 0x22U, 2000U, {0xF405U, 0xF43CU, 0xF43EU, 0x10FBU}},
    {"audi-a6-md1", 0x22U, 30000U, {0x1627U, 0x100CU, 0x1153U, 0x1156U, 0x115AU}},
    {"bmw-n63-dme", 0x22U, 2000U, {0x582EU}},
    {"bmw-n47-dde7", 0x2CU, 1000U, {0x0023U, 0x1881U}},
    {"bmw-n47-dde7", 0x2CU, 2000U, {0x0458U, 0x0AF1U, 0x0547U}},
    {"bmw-n47-dde7", 0x2CU, 30000U, {0x0406U, 0x03EBU}},
};

static uint32_t default_interval_ms(const uds_did_descriptor_t *d)
{
    if (d->poll_interval_ms != 0U) return d->poll_interval_ms;
    for (size_t i = 0; d->profile_id != NULL && i < sizeof(s_did_timing) / sizeof(s_did_timing[0]); ++i) {
        const did_timing_group_t *group = &s_did_timing[i];
        if (d->service != group->service || strcmp(d->profile_id, group->profile) != 0) continue;
        for (size_t j = 0; j < sizeof(group->dids) / sizeof(group->dids[0]); ++j) {
            if (group->dids[j] == 0U) break;
            if (group->dids[j] == d->did) return group->interval_ms;
        }
    }
    return DID_POLL_DEFAULT_MS;
}

uint32_t did_poll_key(const uds_did_descriptor_t *descriptor)
{
    return ((uint32_t)descriptor->role << 24U) |
           ((uint32_t)descriptor->service << 16U) | descriptor->did;
}

bool did_poll_decode_response(const did_poll_entry_t *entry, const uint8_t *data,
                              size_t length, double *value,
                              did_poll_2104_assumption_t *assumption)
{
    if (entry == NULL || entry->descriptor == NULL || data == NULL ||
        value == NULL || assumption == NULL) return false;
    *assumption = DID_POLL_2104_NO_ASSUMPTION;
    const uds_did_descriptor_t *d = entry->descriptor;
    if (d->role == DIAG_ECU_ROLE_TRANSMISSION && d->service == 0x22U &&
        d->did == 0x2104U) {
        if (length == 1U) {
            *value = (double)data[0] - 40.0;
            *assumption = DID_POLL_2104_ASSUMED_U8_MINUS_40;
            return true;
        }
        if (length == 2U) {
            const uint32_t raw = (uint32_t)data[0] + ((uint32_t)data[1] << 8U);
            *value = raw >= 0x8000U ? (double)((int32_t)raw - 65536) : (double)raw;
            *assumption = DID_POLL_2104_ASSUMED_S16_LE;
            return true;
        }
        return false;
    }
    return !entry->ambiguous && uds_did_catalog_decode(d, data, length, value);
}

size_t did_poll_set_append(did_poll_set_t *set, diag_ecu_role_t role,
                           const char *const *profiles, size_t profile_count)
{
    if (set == NULL) return 0U;
    const size_t initial_count = set->count;
    size_t catalog_count = 0U;
    const uds_did_descriptor_t *catalog = uds_did_catalog_table(&catalog_count);
    if (catalog == NULL || profiles == NULL) return 0U;

    for (size_t p = 0; p < profile_count; ++p) {
        for (size_t i = 0; i < catalog_count; ++i) {
            const uds_did_descriptor_t *d = &catalog[i];
            if (uds_did_catalog_is_excluded(d->did)) continue;
            if (d->role != role || d->profile_id == NULL ||
                strcmp(d->profile_id, profiles[p]) != 0) continue;
            if (d->manual_probe_allowed == false ||
                d->validation < UDS_DID_VALIDATION_SOURCE_BACKED ||
                d->session_required) continue;
            bool dup = false;
            for (size_t k = 0; k < set->count; ++k) {
                const uds_did_descriptor_t *existing = set->entries[k].descriptor;
                if (existing->role == d->role && existing->did == d->did &&
                    set->entries[k].descriptor->service == d->service) {
                    if (role == DIAG_ECU_ROLE_TRANSMISSION &&
                        (existing->min_length != d->min_length ||
                         existing->max_length != d->max_length ||
                         existing->data_offset != d->data_offset ||
                         existing->decode_kind != d->decode_kind ||
                         existing->scale != d->scale || existing->offset != d->offset ||
                         (existing->unit == NULL) != (d->unit == NULL) ||
                         (existing->unit != NULL && d->unit != NULL &&
                          strcmp(existing->unit, d->unit) != 0))) {
                        set->entries[k].ambiguous = true;
                    }
                    dup = true;
                    break;
                }
            }
            if (dup || set->count >= DID_POLL_MAX_ENTRIES) continue;
            did_poll_entry_t *e = &set->entries[set->count++];
            memset(e, 0, sizeof(*e));
            e->descriptor = d;
            e->state = DID_POLL_UNTESTED;
            e->interval_ms = default_interval_ms(d);
        }
    }
    return set->count - initial_count;
}

size_t did_poll_set_build(did_poll_set_t *set, diag_ecu_role_t role,
                          const char *const *profiles, size_t profile_count)
{
    if (set == NULL) return 0U;
    did_poll_set_init(set);
    return did_poll_set_append(set, role, profiles, profile_count);
}

bool did_poll_contains(const did_poll_set_t *set, uint16_t did, uint8_t service)
{
    for (size_t i = 0; set != NULL && i < set->count; ++i) {
        if (set->entries[i].descriptor->did == did &&
            set->entries[i].descriptor->service == service) return true;
    }
    return false;
}

bool did_poll_contains_key(const did_poll_set_t *set, uint32_t key)
{
    for (size_t i = 0U; set != NULL && i < set->count; ++i) {
        if (did_poll_key(set->entries[i].descriptor) == key) return true;
    }
    return false;
}

static unsigned oil_priority(const uds_did_descriptor_t *d)
{
    return d == NULL ? 0U : uds_did_engine_oil_priority(
        d->role, d->service, d->did, d->name, d->unit);
}

static unsigned oil_probe_priority(const did_poll_set_t *set,
                                   const uds_did_descriptor_t *d)
{
    const unsigned priority = oil_priority(d);
    if (set->brand == DID_BRAND_SKODA) {
        if (priority == 1U && d->service == 0x22U && d->did == 0x11BDU) return 2U;
        if (priority == 2U && d->service == 0x22U && d->did == 0x11BEU) return 1U;
    }
    return priority;
}

bool did_poll_oil_visible(const did_poll_set_t *set, size_t index)
{
    if (set == NULL || index >= set->count) return false;
    const uds_did_descriptor_t *d = set->entries[index].descriptor;
    if (oil_priority(d) == 0U) return true;
    return !set->oil_pid_supported && set->selected_oil_key != 0U &&
           did_poll_key(d) == set->selected_oil_key;
}

void did_poll_suppress_other_oil(did_poll_set_t *set, size_t index)
{
    if (set == NULL || index >= set->count) return;
    did_poll_entry_t *entry = &set->entries[index];
    if (oil_priority(entry->descriptor) != 0U &&
        (set->oil_pid_supported || set->selected_oil_key != 0U) &&
        !did_poll_oil_visible(set, index) &&
        (entry->state == DID_POLL_SUPPORTED || entry->state == DID_POLL_NOT_READY)) {
        entry->state = DID_POLL_OIL_SUPPRESSED;
    }
}

bool did_poll_oil_response(did_poll_set_t *set, size_t index,
                           bool decoded, double value)
{
    if (set == NULL || index >= set->count) return false;
    const uds_did_descriptor_t *d = set->entries[index].descriptor;
    if (oil_priority(d) == 0U) return true;
    if (!set->oil_pid_supported && set->selected_oil_key == 0U &&
        decoded && uds_did_value_plausible(d, value)) {
        set->selected_oil_key = did_poll_key(d);
        for (size_t i = 0U; i < set->count; ++i) {
            did_poll_suppress_other_oil(set, i);
        }
    }
    did_poll_suppress_other_oil(set, index);
    return did_poll_oil_visible(set, index);
}

int did_poll_next_untested(const did_poll_set_t *set)
{
    const size_t count = set != NULL && set->count < DID_POLL_MAX_ENTRIES
        ? set->count : set != NULL ? DID_POLL_MAX_ENTRIES : 0U;
    for (size_t i = 0U; i < count; ++i) {
        if (set->entries[i].descriptor != NULL &&
            set->entries[i].state == DID_POLL_UNTESTED) return (int)i;
    }
    return -1;
}

int did_poll_next_untested_focused(const did_poll_set_t *set,
                                  const uint32_t *visible_metric_keys,
                                  size_t visible_metric_count,
                                  bool visible_only)
{
    int first_background = -1;
    const size_t count = set != NULL && set->count < DID_POLL_MAX_ENTRIES
        ? set->count : set != NULL ? DID_POLL_MAX_ENTRIES : 0U;
    for (size_t i = 0U; i < count; ++i) {
        const did_poll_entry_t *entry = &set->entries[i];
        if (entry->descriptor == NULL || entry->state != DID_POLL_UNTESTED) {
            continue;
        }
        if (first_background < 0) first_background = (int)i;
        const uint32_t key = did_poll_key(entry->descriptor);
        for (size_t j = 0U; visible_metric_keys != NULL &&
                            j < visible_metric_count; ++j) {
            if (visible_metric_keys[j] == key) return (int)i;
        }
    }
    if (visible_only || first_background < 0) return visible_only ? -1 : first_background;
    unsigned best_priority = oil_probe_priority(set, set->entries[first_background].descriptor);
    if (best_priority != 0U) {
        for (size_t i = 0U; i < count; ++i) {
            const did_poll_entry_t *entry = &set->entries[i];
            const unsigned priority = oil_probe_priority(set, entry->descriptor);
            if (entry->state == DID_POLL_UNTESTED && priority != 0U &&
                priority < best_priority) {
                best_priority = priority;
                first_background = (int)i;
            }
        }
    }
    return first_background;
}

int did_poll_next_due(const did_poll_set_t *set, int64_t now_us)
{
    int best = -1;
    int64_t best_due = 0;
    const size_t count = set != NULL && set->count < DID_POLL_MAX_ENTRIES
        ? set->count : set != NULL ? DID_POLL_MAX_ENTRIES : 0U;
    for (size_t i = 0U; i < count; ++i) {
        const did_poll_entry_t *e = &set->entries[i];
        if (e->descriptor == NULL ||
            (e->state != DID_POLL_SUPPORTED && e->state != DID_POLL_NOT_READY)) continue;
        if (e->next_due_us > now_us) continue;
        if (best < 0 || e->next_due_us < best_due) {
            best = (int)i;
            best_due = e->next_due_us;
        }
    }
    return best;
}

int did_poll_next_due_focused(const did_poll_set_t *set, int64_t now_us,
                              const uint32_t *visible_metric_keys,
                              size_t visible_metric_count,
                              bool prefer_background)
{
    (void)prefer_background;
    int focused = -1, background = -1;
    int64_t focused_due = 0, background_due = 0;
    const size_t count = set != NULL && set->count < DID_POLL_MAX_ENTRIES
        ? set->count : set != NULL ? DID_POLL_MAX_ENTRIES : 0U;
    for (size_t i = 0U; i < count; ++i) {
        const did_poll_entry_t *e = &set->entries[i];
        if (e->descriptor == NULL ||
            (e->state != DID_POLL_SUPPORTED && e->state != DID_POLL_NOT_READY)) continue;
        bool visible = false;
        for (size_t j = 0U; visible_metric_keys != NULL &&
                            j < visible_metric_count; ++j) {
            if (did_poll_key(e->descriptor) == visible_metric_keys[j]) {
                visible = true;
                break;
            }
        }
        int64_t due = e->next_due_us;
        if (!visible && e->state == DID_POLL_SUPPORTED && e->timeouts == 0U) {
            uint32_t period = e->interval_ms;
            uint32_t minimum = period <= 1000U ? 3000U :
                               period <= 2000U ? 5000U : 15000U;
            if (period < minimum) period = minimum;
            due = e->last_positive_us + (int64_t)period * 1000LL;
        }
        if (due > now_us) continue;
        if (visible && (focused < 0 || due < focused_due)) {
            focused = (int)i;
            focused_due = due;
        } else if (!visible && (background < 0 || due < background_due)) {
            background = (int)i;
            background_due = due;
        }
    }
    return focused >= 0 ? focused : background;
}

size_t did_poll_count(const did_poll_set_t *set, did_poll_state_t state)
{
    size_t n = 0U;
    for (size_t i = 0; set != NULL && i < set->count; ++i) {
        if (set->entries[i].state == state) ++n;
    }
    return n;
}

bool did_poll_nrc_means_unsupported(uint8_t nrc)
{
    switch (nrc) {
    case 0x21U: /* busy */
    case 0x22U: /* conditionsNotCorrect */
    case 0x24U:
    case 0x25U:
    case 0x26U:
    case 0x78U: /* responsePending */
        return false;
    default:
        return true; /* includes 0x31 requestOutOfRange */
    }
}

void did_poll_record_positive(did_poll_set_t *set, size_t index, int64_t now_us)
{
    if (set == NULL || index >= set->count) return;
    did_poll_entry_t *e = &set->entries[index];
    e->state = DID_POLL_SUPPORTED;
    e->timeouts = 0U;
    e->last_positive_us = now_us;
    e->next_due_us = now_us + (int64_t)e->interval_ms * 1000LL;
}

void did_poll_record_pending(did_poll_set_t *set, size_t index, int64_t now_us)
{
    if (set == NULL || index >= set->count) return;
    did_poll_entry_t *e = &set->entries[index];
    if (e->state == DID_POLL_EXCLUDED) return;
    e->state = DID_POLL_NOT_READY;
    e->next_due_us = now_us + (int64_t)DID_POLL_NOT_READY_MS * 1000LL;
}

void did_poll_record_negative(did_poll_set_t *set, size_t index, uint8_t nrc,
                              int64_t now_us)
{
    if (set == NULL || index >= set->count) return;
    did_poll_entry_t *e = &set->entries[index];
    e->last_nrc = nrc;
    if (did_poll_nrc_means_unsupported(nrc)) {
        e->state = DID_POLL_EXCLUDED;
    } else {
        did_poll_record_pending(set, index, now_us);
    }
}

void did_poll_record_timeout(did_poll_set_t *set, size_t index, int64_t now_us)
{
    if (set == NULL || index >= set->count) return;
    did_poll_entry_t *e = &set->entries[index];
    if (e->state == DID_POLL_NOT_READY) {
        /* A DID that already answered "pending" stays supported; try again later. */
        e->next_due_us = now_us + (int64_t)DID_POLL_NOT_READY_MS * 1000LL;
        return;
    }
    if (e->state == DID_POLL_SUPPORTED) {
        /* Retry a transient timeout promptly, then limit repeated silent traffic. */
        if (e->timeouts < 5U) ++e->timeouts;
        uint32_t retry_ms = DID_POLL_SILENT_RETRY_MS << (e->timeouts - 1U);
        if (retry_ms > DID_POLL_SILENT_BACKOFF_MS) retry_ms = DID_POLL_SILENT_BACKOFF_MS;
        e->next_due_us = now_us + (int64_t)retry_ms * 1000LL;
        return;
    }
    if (++e->timeouts >= DID_POLL_MAX_TIMEOUTS) {
        e->state = DID_POLL_EXCLUDED;
    }
}

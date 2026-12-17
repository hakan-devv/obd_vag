#ifndef DID_PROFILE_H
#define DID_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "diag_ecu_profile.h"
#include "uds_did_catalog.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * VIN/ECU based profile grouping and supported-DID tracking. Pure logic: no CAN,
 * UDS or display access, so it can be unit tested on the host image. The
 * manual `d` scan never uses this module.
 */

typedef enum {
    DID_BRAND_UNKNOWN = 0,
    DID_BRAND_VW,
    DID_BRAND_SEAT,
    DID_BRAND_SKODA,
    DID_BRAND_AUDI,
    DID_BRAND_BMW,
} did_brand_t;

typedef enum {
    DID_FUEL_UNKNOWN = 0,
    DID_FUEL_GASOLINE,
    DID_FUEL_DIESEL,
} did_fuel_t;

#define DID_PROFILE_POOL_MAX 10U

did_brand_t did_profile_brand_from_vin(const char *vin);
const char *did_profile_brand_name(did_brand_t brand);
did_fuel_t did_profile_fuel_from_pid(uint8_t code);
const char *did_profile_fuel_code_name(uint8_t code);
/* Candidate catalog profile ids, most likely first. `f197` is the ECU system name. */
size_t did_profile_pool(did_brand_t brand, const char *f197,
                        const char *out[DID_PROFILE_POOL_MAX]);
size_t did_profile_pool_for_fuel(did_brand_t brand, const char *f197,
                                 did_fuel_t fuel, const char *out[DID_PROFILE_POOL_MAX]);
size_t did_profile_transmission_pool(did_brand_t brand,
                                     const char *out[DID_PROFILE_POOL_MAX]);
/* Engine family label from the F197 engine code, or NULL when the code is unknown. */
const char *did_profile_engine_family(const char *f197);
/* Human readable decode of an identification DID payload (VIN, part numbers...). */
void did_profile_decode_identity(uint16_t did, const uint8_t *data, size_t length,
                                 char *out, size_t out_size);

#define DID_POLL_MAX_ENTRIES 320U
#define DID_POLL_DEFAULT_MS 5000U
#define DID_POLL_NOT_READY_MS 2000U
#define DID_POLL_MAX_TIMEOUTS 1U
#define DID_POLL_SILENT_RETRY_MS 500U
#define DID_POLL_SILENT_BACKOFF_MS 5000U
/* Identification DIDs (VEH layer) beyond the fixed core list: every catalog entry of
 * the "vag-uds-identity" profile. `index` walks core list first; returns 0 at the end. */
uint16_t did_profile_identity_did_at(size_t index, const uint16_t *core, size_t core_count);

typedef enum {
    DID_POLL_UNTESTED = 0,
    DID_POLL_SUPPORTED,
    DID_POLL_NOT_READY, /* ECU knows the DID but has no data yet (0x78/0x22...) */
    DID_POLL_EXCLUDED,  /* NRC 0x31 and other hard rejections: never asked again */
    DID_POLL_SKIPPED,   /* route did not respond; support remains unknown */
    DID_POLL_OIL_SUPPRESSED, /* another oil source owns the header */
} did_poll_state_t;

typedef struct {
    const uds_did_descriptor_t *descriptor;
    did_poll_state_t state;
    bool ambiguous;
    uint8_t timeouts;
    uint8_t last_nrc;
    uint32_t interval_ms;
    int64_t next_due_us;
    int64_t last_positive_us;
} did_poll_entry_t;

typedef struct {
    did_poll_entry_t entries[DID_POLL_MAX_ENTRIES];
    size_t count;
    did_brand_t brand;
    uint32_t selected_oil_key;
    bool oil_pid_supported;
} did_poll_set_t;

typedef enum {
    DID_POLL_2104_NO_ASSUMPTION = 0,
    DID_POLL_2104_ASSUMED_U8_MINUS_40,
    DID_POLL_2104_ASSUMED_S16_LE,
} did_poll_2104_assumption_t;

void did_poll_set_init(did_poll_set_t *set);
/* Adds source-backed, read-only 0x22 candidates, deduplicated by request. */
size_t did_poll_set_build(did_poll_set_t *set, diag_ecu_role_t role,
                          const char *const *profiles, size_t profile_count);
size_t did_poll_set_append(did_poll_set_t *set, diag_ecu_role_t role,
                           const char *const *profiles, size_t profile_count);
uint32_t did_poll_key(const uds_did_descriptor_t *descriptor);
bool did_poll_decode_response(const did_poll_entry_t *entry, const uint8_t *data,
                              size_t length, double *value,
                              did_poll_2104_assumption_t *assumption);
bool did_poll_contains(const did_poll_set_t *set, uint16_t did, uint8_t service);
bool did_poll_contains_key(const did_poll_set_t *set, uint32_t key);
bool did_poll_oil_response(did_poll_set_t *set, size_t index,
                           bool decoded, double value);
bool did_poll_oil_visible(const did_poll_set_t *set, size_t index);
void did_poll_suppress_other_oil(did_poll_set_t *set, size_t index);
int did_poll_next_untested(const did_poll_set_t *set);
int did_poll_next_untested_focused(const did_poll_set_t *set,
                                  const uint32_t *visible_metric_keys,
                                  size_t visible_metric_count,
                                  bool visible_only);
int did_poll_next_due(const did_poll_set_t *set, int64_t now_us);
int did_poll_next_due_focused(const did_poll_set_t *set, int64_t now_us,
                              const uint32_t *visible_metric_keys,
                              size_t visible_metric_count,
                              bool prefer_background);
size_t did_poll_count(const did_poll_set_t *set, did_poll_state_t state);
void did_poll_record_positive(did_poll_set_t *set, size_t index, int64_t now_us);
void did_poll_record_negative(did_poll_set_t *set, size_t index, uint8_t nrc,
                              int64_t now_us);
void did_poll_record_pending(did_poll_set_t *set, size_t index, int64_t now_us);
void did_poll_record_timeout(did_poll_set_t *set, size_t index, int64_t now_us);
bool did_poll_nrc_means_unsupported(uint8_t nrc);

#ifdef __cplusplus
}
#endif

#endif

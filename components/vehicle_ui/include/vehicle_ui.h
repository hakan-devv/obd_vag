#ifndef VEHICLE_UI_H
#define VEHICLE_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "parameter_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VEHICLE_UI_COMMAND_STOP_PID_POLLING = 0,
    VEHICLE_UI_COMMAND_START_PID_POLLING,
    VEHICLE_UI_COMMAND_START_VEHICLE_IDENTIFICATION,
    VEHICLE_UI_COMMAND_START_DID_SCAN,
} vehicle_ui_command_t;

typedef void (*vehicle_ui_generated_init_fn)(void);

#define VEHICLE_UI_FOCUS_MAX_METRICS 5U
#define VEHICLE_UI_FOCUS_MAX_AUX_METRICS 5U
#define VEHICLE_UI_PID_FOCUS_PREFIX 0xF1000000UL
#define VEHICLE_UI_PID_FOCUS_PREFIX_MASK 0xFF000000UL

static inline uint32_t vehicle_ui_pid_focus_key(uint8_t pid)
{
    return VEHICLE_UI_PID_FOCUS_PREFIX | (uint32_t)pid;
}

static inline bool vehicle_ui_focus_key_is_pid(uint32_t key)
{
    return (key & VEHICLE_UI_PID_FOCUS_PREFIX_MASK) ==
           VEHICLE_UI_PID_FOCUS_PREFIX;
}

static inline uint8_t vehicle_ui_focus_key_to_pid(uint32_t key)
{
    return (uint8_t)(key & 0xFFU);
}

typedef struct {
    bool active;
    uint8_t metric_count;
    uint8_t auxiliary_count;
    uint32_t metric_keys[VEHICLE_UI_FOCUS_MAX_METRICS];
    uint32_t auxiliary_keys[VEHICLE_UI_FOCUS_MAX_AUX_METRICS];
} vehicle_ui_focus_t;

typedef struct {
    uint32_t count;
    int64_t total_us;
    int64_t max_us;
} vehicle_ui_update_timing_t;

void vehicle_ui_register_generated_init(vehicle_ui_generated_init_fn init_fn);
esp_err_t vehicle_ui_init(void);
void vehicle_ui_get_focus(vehicle_ui_focus_t *focus);
void vehicle_ui_take_update_timing(vehicle_ui_update_timing_t *timing);
void vehicle_ui_set_catalog(const parameter_descriptor_t *catalog, size_t count);
void vehicle_ui_update_parameter(uint8_t pid, float value,
                                 parameter_validity_t validity,
                                 int64_t timestamp_us);
void vehicle_ui_update_decoded_parameter(const parameter_value_t *value);
void vehicle_ui_update_did(uint32_t key, const char *name, const char *unit,
                           float value, const char *state_text,
                           uint32_t period_ms, int64_t timestamp_us);
void vehicle_ui_remove_did(uint32_t key);
void vehicle_ui_clear_dids(void);
void vehicle_ui_set_status(const char *status);
void vehicle_ui_show_waiting_state(const char *status);
bool vehicle_ui_post_command(vehicle_ui_command_t command);
bool vehicle_ui_take_command(vehicle_ui_command_t *command);

#ifdef __cplusplus
}
#endif

#endif

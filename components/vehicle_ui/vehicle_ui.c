#include "vehicle_ui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_config.h"
#include "crowpanel_display.h"
#include "dashboard_icons.h"
#include "dashboard_metrics.h"
#include "did_profile.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "ui.h"

#define UI_COMMAND_QUEUE_LENGTH 8U
#define UI_STATUS_TEXT_LENGTH 48U
#define UI_MAX_PID_METRICS 128U
#define UI_MAX_DID_METRICS DID_POLL_MAX_ENTRIES
#define UI_METRICS_PER_PAGE 5U
#define UI_MAX_PAGES \
    ((UI_MAX_PID_METRICS + UI_MAX_DID_METRICS + UI_METRICS_PER_PAGE - 1U) / \
     UI_METRICS_PER_PAGE)
#define UI_DID_NAME_LENGTH 80U
#define UI_DID_UNIT_LENGTH 12U
#define UI_VALUE_TEXT_LENGTH 48U

_Static_assert(DIAG_ECU_ROLE_OTHER < 0xF1,
               "PID focus prefix must not overlap DID ECU roles");

static const char *TAG = "vehicle_ui";

typedef enum {
    UI_GROUP_ENGINE = 0,
    UI_GROUP_AIR,
    UI_GROUP_FUEL,
    UI_GROUP_IGNITION,
    UI_GROUP_TEMPERATURES,
    UI_GROUP_OTHER,
    UI_GROUP_OEM,
    UI_GROUP_COUNT,
} ui_metric_group_t;

typedef enum {
    UI_METRIC_SOURCE_PID = 0,
    UI_METRIC_SOURCE_DID,
} ui_metric_source_t;

typedef struct {
    parameter_descriptor_t descriptor;
    float value;
    float secondary_value;
    bool secondary_valid;
    bool primary_commanded;
    bool primary_bank2;
    parameter_validity_t validity;
    int64_t timestamp_us;
    uint8_t visible_slot;
} ui_pid_metric_t;

typedef struct {
    uint32_t key;
    char name[UI_DID_NAME_LENGTH];
    char unit[UI_DID_UNIT_LENGTH];
    char state[48];
    float value;
    uint32_t period_ms;
    int64_t timestamp_us;
    bool value_valid;
    uint8_t visible_slot;
} ui_did_metric_t;

typedef struct {
    ui_metric_source_t source;
    uint16_t index;
} ui_metric_ref_t;

typedef struct {
    uint8_t metric_count;
    ui_metric_ref_t metrics[UI_METRICS_PER_PAGE];
} ui_page_t;

static bool s_initialized;
static bool s_dashboard_active;
static bool s_catalog_initialized;
static vehicle_ui_generated_init_fn s_generated_init;
static char s_status_text[UI_STATUS_TEXT_LENGTH] = "STARTING CAN SCAN";
static char s_voltage_text[UI_VALUE_TEXT_LENGTH];
static char s_oil_text[UI_VALUE_TEXT_LENGTH];
static char s_coolant_text[UI_VALUE_TEXT_LENGTH];
static char s_card_value_text[UI_METRICS_PER_PAGE][UI_VALUE_TEXT_LENGTH];
static lv_obj_t *s_metric_rows[UI_METRICS_PER_PAGE];
static lv_obj_t *s_metric_titles[UI_METRICS_PER_PAGE];
static lv_obj_t *s_metric_values[UI_METRICS_PER_PAGE];
static const lv_font_t *s_value_fonts[UI_METRICS_PER_PAGE];
static lv_color_t s_metric_value_base_colors[UI_METRICS_PER_PAGE];
static bool s_metric_value_base_color_saved[UI_METRICS_PER_PAGE];
static lv_obj_t *s_metric_secondary[UI_METRICS_PER_PAGE];
static lv_obj_t *s_metric_icons[UI_METRICS_PER_PAGE];
static lv_obj_t *s_metric_bars[UI_METRICS_PER_PAGE];
static uint8_t s_bar_pid[UI_METRICS_PER_PAGE];
static bool s_bar_valid[UI_METRICS_PER_PAGE];
static lv_obj_t *s_page_dots[UI_MAX_PAGES];
static size_t s_page_dots_created;
static ui_pid_metric_t s_pid_metrics[UI_MAX_PID_METRICS];
static ui_pid_metric_t s_pid_metrics_pending[UI_MAX_PID_METRICS];
static size_t s_pid_metric_count;
static ui_did_metric_t s_did_metrics[UI_MAX_DID_METRICS];
static size_t s_did_metric_count;
static ui_page_t s_pages[UI_MAX_PAGES];
static size_t s_page_count;
static size_t s_current_page;
static size_t s_last_logged_page = SIZE_MAX;
static lv_obj_t *s_screen;
static StaticQueue_t s_command_queue_storage;
static uint8_t s_command_queue_buffer[UI_COMMAND_QUEUE_LENGTH *
                                     sizeof(vehicle_ui_command_t)];
static QueueHandle_t s_command_queue;

typedef struct {
    uint8_t pid;
    float value;
    float secondary_value;
    bool secondary_valid;
    bool primary_commanded;
    bool primary_bank2;
    parameter_validity_t validity;
    int64_t timestamp_us;
} ui_pending_pid_t;

typedef struct {
    bool remove;
    uint32_t key;
    char name[UI_DID_NAME_LENGTH];
    char unit[UI_DID_UNIT_LENGTH];
    char state[48];
    float value;
    uint32_t period_ms;
    int64_t timestamp_us;
} ui_pending_did_t;

static portMUX_TYPE s_pending_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_focus_lock = portMUX_INITIALIZER_UNLOCKED;
static vehicle_ui_focus_t s_focus;
static vehicle_ui_update_timing_t s_update_timing;
static TaskHandle_t s_update_task;
static bool s_pending_catalog;
static parameter_descriptor_t s_pending_catalog_entries[UI_MAX_PID_METRICS];
static size_t s_pending_catalog_count;
static bool s_pending_clear_dids;
static bool s_pending_status;
static char s_pending_status_text[UI_STATUS_TEXT_LENGTH];
static bool s_pending_pid_dirty[256];
static ui_pending_pid_t s_pending_pids[256];
static ui_pending_did_t *s_pending_dids;
static bool s_pending_did_used[UI_MAX_DID_METRICS];

static void render_current_page(void);
static bool is_engine_oil_temperature(const ui_did_metric_t *metric);
static void ui_update_task(void *arg);

// Written only by ui_update_task; reported and reset by the same task.
typedef struct {
    uint32_t items;
    uint32_t rebuilds;
    uint32_t skipped_rebuilds;
    int64_t item_total_us;
    int64_t item_max_us;
    int64_t lock_wait_total_us;
    int64_t lock_wait_max_us;
    int64_t render_max_us;
} ui_task_stats_t;
static ui_task_stats_t s_task_stats;

static bool begin_ui_update(void)
{
    if (!s_initialized) {
        return false;
    }
    const int64_t wait_start_us = esp_timer_get_time();
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "Could not acquire LVGL port lock");
        return false;
    }
    const int64_t waited_us = esp_timer_get_time() - wait_start_us;
    s_task_stats.lock_wait_total_us += waited_us;
    if (waited_us > s_task_stats.lock_wait_max_us) {
        s_task_stats.lock_wait_max_us = waited_us;
    }
    return true;
}

static void end_ui_update(void)
{
    lvgl_port_unlock();
}

static void record_visible_update_timing(int64_t timestamp_us)
{
    const int64_t now_us = esp_timer_get_time();
    if (timestamp_us <= 0 || timestamp_us > now_us) return;
    const int64_t delay_us = now_us - timestamp_us;
    portENTER_CRITICAL(&s_focus_lock);
    ++s_update_timing.count;
    s_update_timing.total_us += delay_us;
    if (delay_us > s_update_timing.max_us) s_update_timing.max_us = delay_us;
    portEXIT_CRITICAL(&s_focus_lock);
}

void vehicle_ui_take_update_timing(vehicle_ui_update_timing_t *timing)
{
    if (timing == NULL) return;
    portENTER_CRITICAL(&s_focus_lock);
    *timing = s_update_timing;
    memset(&s_update_timing, 0, sizeof(s_update_timing));
    portEXIT_CRITICAL(&s_focus_lock);
}

static ui_metric_group_t metric_group_for_pid(uint8_t pid)
{
    switch (pid) {
    case 0x42U:
    case 0x33U:
        return UI_GROUP_COUNT;
    case 0x0BU:
    case 0x10U:
    case 0x70U:
    case 0x73U:
    case 0x74U:
        return UI_GROUP_AIR;
    case 0x06U:
    case 0x07U:
    case 0x08U:
    case 0x09U:
    case 0x0AU:
    case 0x22U:
    case 0x23U:
    case 0x24U:
    case 0x25U:
    case 0x26U:
    case 0x27U:
    case 0x28U:
    case 0x29U:
    case 0x2AU:
    case 0x2BU:
    case 0x2FU:
    case 0x34U:
    case 0x35U:
    case 0x36U:
    case 0x37U:
    case 0x38U:
    case 0x39U:
    case 0x3AU:
    case 0x3BU:
    case 0x44U:
    case 0x52U:
    case 0x5DU:
    case 0x5EU:
    case 0x6DU:
        return UI_GROUP_FUEL;
    case 0x0EU:
        return UI_GROUP_IGNITION;
    case 0x05U:
    case 0x0FU:
    case 0x3CU:
    case 0x3DU:
    case 0x3EU:
    case 0x3FU:
    case 0x46U:
    case 0x5CU:
    case 0x77U:
    case 0x78U:
    case 0x79U:
    case 0x84U:
        return UI_GROUP_TEMPERATURES;
    case 0x04U:
    case 0x0CU:
    case 0x0DU:
    case 0x11U:
    case 0x1FU:
    case 0x21U:
    case 0x31U:
    case 0x43U:
    case 0x45U:
    case 0x47U:
    case 0x48U:
    case 0x49U:
    case 0x4AU:
    case 0x4BU:
    case 0x4CU:
    case 0x5AU:
    case 0x62U:
    case 0x63U:
    case 0xA1U:
    case 0xA2U:
    case 0xA3U:
    case 0xA6U:
        return UI_GROUP_ENGINE;
    default:
        return UI_GROUP_OTHER;
    }
}

static size_t find_pid_metric_index(uint8_t pid)
{
    for (size_t i = 0U; i < s_pid_metric_count; ++i) {
        if (s_pid_metrics[i].descriptor.pid == pid) {
            return i;
        }
    }
    return s_pid_metric_count;
}

static size_t find_did_metric_index(uint32_t key)
{
    for (size_t i = 0U; i < s_did_metric_count; ++i) {
        if (s_did_metrics[i].key == key) {
            return i;
        }
    }
    return s_did_metric_count;
}

static void append_page_metric(ui_metric_source_t source, size_t metric_index)
{
    if (s_page_count == 0U ||
        s_pages[s_page_count - 1U].metric_count == UI_METRICS_PER_PAGE) {
        if (s_page_count >= UI_MAX_PAGES) {
            ESP_LOGE(TAG, "Dashboard page capacity exceeded");
            return;
        }
        ++s_page_count;
    }
    ui_page_t *page = &s_pages[s_page_count - 1U];
    page->metrics[page->metric_count].source = source;
    page->metrics[page->metric_count].index = (uint16_t)metric_index;
    ++page->metric_count;
}

static void build_page_list(void)
{
    memset(s_pages, 0, sizeof(s_pages));
    s_page_count = 0U;

    for (ui_metric_group_t group = UI_GROUP_ENGINE;
         group < UI_GROUP_COUNT; ++group) {
        for (size_t i = 0U; i < s_pid_metric_count; ++i) {
            if (metric_group_for_pid(s_pid_metrics[i].descriptor.pid) != group) {
                continue;
            }
            append_page_metric(UI_METRIC_SOURCE_PID, i);
        }
        if (group == UI_GROUP_OEM) {
            for (size_t i = 0U; i < s_did_metric_count; ++i) {
                if (is_engine_oil_temperature(&s_did_metrics[i])) continue;
                append_page_metric(UI_METRIC_SOURCE_DID, i);
            }
        }
    }

    if (s_page_count == 0U) {
        s_current_page = 0U;
    } else if (s_current_page >= s_page_count) {
        s_current_page = s_page_count - 1U;
    }
}

static void format_number(float value, unsigned decimals,
                          char *buffer, size_t buffer_size)
{
    if (!isfinite((double)value)) {
        (void)snprintf(buffer, buffer_size, "--");
        return;
    }

    int64_t scale = 1;
    for (unsigned i = 0U; i < decimals; ++i) {
        scale *= 10;
    }
    const double scaled = (double)value * (double)scale;
    if (scaled > (double)INT64_MAX || scaled < (double)INT64_MIN) {
        (void)snprintf(buffer, buffer_size, "--");
        return;
    }
    const int64_t rounded = (int64_t)(scaled >= 0.0 ? scaled + 0.5 : scaled - 0.5);
    const bool negative = rounded < 0;
    const uint64_t magnitude = negative
        ? (uint64_t)(-(rounded + 1)) + 1U
        : (uint64_t)rounded;
    const uint64_t whole = magnitude / (uint64_t)scale;
    if (decimals == 0U) {
        (void)snprintf(buffer, buffer_size, "%s%llu",
                       negative ? "-" : "", (unsigned long long)whole);
        return;
    }
    const uint64_t fraction = magnitude % (uint64_t)scale;
    (void)snprintf(buffer, buffer_size, "%s%llu.%0*llu",
                   negative ? "-" : "", (unsigned long long)whole,
                   (int)decimals, (unsigned long long)fraction);
}

static unsigned precision_for_pid(uint8_t pid)
{
    if (pid == 0x73U) {
        return 4U;
    }
    if (pid == 0x42U) {
        return 2U;
    }
    if (pid == 0x24U || pid == 0x25U || pid == 0x26U || pid == 0x27U ||
        pid == 0x28U || pid == 0x29U || pid == 0x2AU || pid == 0x2BU ||
        pid == 0x34U || pid == 0x35U || pid == 0x36U || pid == 0x37U ||
        pid == 0x38U || pid == 0x39U || pid == 0x3AU || pid == 0x3BU ||
        pid == 0x44U) {
        return 3U;
    }
    if (pid == 0x0CU || pid == 0x0DU || pid == 0x05U || pid == 0x0FU ||
        pid == 0x1FU || pid == 0x21U || pid == 0x31U || pid == 0x3CU ||
        pid == 0x3DU || pid == 0x3EU || pid == 0x3FU || pid == 0x46U ||
        pid == 0x4DU || pid == 0x4EU || pid == 0x5CU || pid == 0x74U ||
        pid == 0x78U || pid == 0x79U) {
        return 0U;
    }
    return 1U;
}

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void fit_metric_value_font(lv_obj_t *label, const char *text)
{
    for (size_t i = 0U; i < UI_METRICS_PER_PAGE; ++i) {
        if (label != s_metric_values[i]) {
            continue;
        }
        const lv_font_t *font = s_value_fonts[i];
        const lv_font_t *candidates[] = {font, &lv_font_montserrat_16, &lv_font_montserrat_12};
        const int32_t width = lv_obj_get_width(label);
        for (size_t j = 0U; j < sizeof(candidates) / sizeof(candidates[0]); ++j) {
            lv_point_t text_size;
            lv_text_get_size(&text_size, text, candidates[j], 0, 0,
                             LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            font = candidates[j];
            if (text_size.x <= width) {
                break;
            }
        }
        if (font != lv_obj_get_style_text_font(label, LV_PART_MAIN)) {
            lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
        }
        return;
    }
}

static void set_value_with_unit(lv_obj_t *label, bool valid, float value,
                                const char *unit, unsigned decimals,
                                char *text, size_t text_size)
{
    if (label == NULL || text == NULL || text_size == 0U) {
        return;
    }

    char number[24];
    const bool pressure = unit != NULL && strcmp(unit, "kPa") == 0;
    if (!valid) {
        (void)snprintf(number, sizeof(number), "--");
    } else {
        format_number(dashboard_display_value(value, unit),
                      pressure && decimals < 2U ? 2U : decimals,
                      number, sizeof(number));
    }
    const char *safe_unit = unit != NULL ? dashboard_display_unit(unit) : "";
    if (strcmp(safe_unit, "C") == 0 || strcmp(safe_unit, "degC") == 0) {
        safe_unit = "\xC2\xB0" "C";
    }
    const char *separator = safe_unit[0] == '\0' || strcmp(safe_unit, "%") == 0
        ? "" : " ";
    (void)snprintf(text, text_size, "%s%s%s", number, separator, safe_unit);
    fit_metric_value_font(label, text);
    set_label_if_changed(label, text);
}

static void update_metric_bar(size_t slot, uint8_t pid, float value, bool valid,
                              float minimum, float maximum, int64_t now_us)
{
    if (slot >= UI_METRICS_PER_PAGE) {
        return;
    }
    const dashboard_bar_t state =
        dashboard_bar_for_pid(pid, value, valid, minimum, maximum);
    const bool animate = valid && s_bar_valid[slot] &&
                         pid == 0x0CU && s_bar_pid[slot] == pid;
    lv_bar_set_value(s_metric_bars[slot], state.percent,
                     animate ? LV_ANIM_ON : LV_ANIM_OFF);
    s_bar_pid[slot] = pid;
    s_bar_valid[slot] = valid;
    const bool dimmed = state.blink && ((now_us / 150000LL) % 2LL != 0LL);
    lv_obj_set_style_bg_color(s_metric_bars[slot],
                              lv_color_hex(dimmed ? 0xFF881FU : state.color),
                              LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_metric_bars[slot], LV_OPA_COVER, LV_PART_INDICATOR);
}

static void set_metric_value_aging(size_t slot, bool aging)
{
    if (slot >= UI_METRICS_PER_PAGE) return;
    if (!s_metric_value_base_color_saved[slot]) {
        s_metric_value_base_colors[slot] =
            lv_obj_get_style_text_color(s_metric_values[slot], LV_PART_MAIN);
        s_metric_value_base_color_saved[slot] = true;
    }
    lv_obj_set_style_text_color(s_metric_values[slot],
        aging ? lv_color_hex(0x9299A5) : s_metric_value_base_colors[slot],
        LV_PART_MAIN);
}

static const char *title_for_pid(const parameter_descriptor_t *descriptor)
{
    if (descriptor->pid == 0x0BU) {
        return "Intake manifold gauge pressure";
    }
    return descriptor->name;
}

static bool pid_metric_display_value(ui_pid_metric_t *metric, float *value);

static void update_pid_metric_labels(ui_pid_metric_t *metric)
{
    if (!s_dashboard_active || metric == NULL ||
        metric->visible_slot >= UI_METRICS_PER_PAGE) {
        return;
    }
    float display_value = metric->value;
    const bool valid = pid_metric_display_value(metric, &display_value);
    set_metric_value_aging(metric->visible_slot,
                           metric->validity == PARAM_VALIDITY_AGING);
    const char *unit = metric->descriptor.unit;
    const char *title = metric->primary_bank2 ? "Exhaust pressure B2" :
        (metric->primary_commanded
            ? (metric->descriptor.pid == 0x70U ? "Commanded boost pressure" :
                                                 "Commanded fuel rail pressure")
            : title_for_pid(&metric->descriptor));
    set_label_if_changed(s_metric_titles[metric->visible_slot], title);
    set_value_with_unit(s_metric_values[metric->visible_slot], valid, display_value, unit,
                        precision_for_pid(metric->descriptor.pid),
                        s_card_value_text[metric->visible_slot],
                        sizeof(s_card_value_text[metric->visible_slot]));
    update_metric_bar(metric->visible_slot,
                      metric->primary_commanded ? 0U : metric->descriptor.pid, display_value,
                      valid, metric->descriptor.minimum, metric->descriptor.maximum,
                      esp_timer_get_time());
    set_label_if_changed(s_metric_secondary[metric->visible_slot], "");
}

static void update_did_metric_labels(ui_did_metric_t *metric)
{
    if (!s_dashboard_active || metric == NULL ||
        metric->visible_slot >= UI_METRICS_PER_PAGE) {
        return;
    }
    const int64_t now_us = esp_timer_get_time();
    const int64_t age_us = now_us - metric->timestamp_us;
    const bool valid = metric->value_valid && metric->state[0] == '\0' &&
                       metric->timestamp_us > 0 && now_us >= metric->timestamp_us;
    const bool aging = valid &&
        age_us >= parameter_aging_after_us(metric->period_ms) &&
        age_us < parameter_stale_after_us(metric->period_ms);
    set_metric_value_aging(metric->visible_slot, aging);
    set_value_with_unit(s_metric_values[metric->visible_slot], valid,
                        metric->value, metric->unit, 1U,
                        s_card_value_text[metric->visible_slot],
                        sizeof(s_card_value_text[metric->visible_slot]));
    set_label_if_changed(s_metric_secondary[metric->visible_slot], "");
    update_metric_bar(metric->visible_slot, is_engine_oil_temperature(metric) ? 0x5CU : 0U,
                      metric->value, valid, 0.0f, 0.0f, now_us);
}

static void expire_pid_metric_if_stale(ui_pid_metric_t *metric, int64_t now_us)
{
    if (metric == NULL ||
        (metric->validity != PARAM_VALIDITY_VALID &&
         metric->validity != PARAM_VALIDITY_AGING &&
         metric->validity != PARAM_VALIDITY_STALE)) {
        return;
    }
    if (metric->timestamp_us <= 0 || now_us < metric->timestamp_us) {
        metric->validity = PARAM_VALIDITY_STALE;
        return;
    }
    const uint32_t interval_ms =
        parameter_manager_effective_interval_ms(metric->descriptor.pid);
    const int64_t age_us = now_us - metric->timestamp_us;
    metric->validity = age_us >= parameter_stale_after_us(interval_ms)
        ? PARAM_VALIDITY_STALE
        : age_us >= parameter_aging_after_us(interval_ms)
            ? PARAM_VALIDITY_AGING : PARAM_VALIDITY_VALID;
}

static bool pid_metric_display_value(ui_pid_metric_t *metric, float *value)
{
    if (metric == NULL || value == NULL) return false;

    const int64_t now_us = esp_timer_get_time();
    expire_pid_metric_if_stale(metric, now_us);
    if (metric->validity != PARAM_VALIDITY_VALID &&
        metric->validity != PARAM_VALIDITY_AGING) {
        return false;
    }

    *value = metric->value;
    if (metric->descriptor.pid != 0x0BU) {
        return isfinite((double)*value);
    }

    const size_t barometric_index = find_pid_metric_index(0x33U);
    if (barometric_index >= s_pid_metric_count) return false;
    ui_pid_metric_t *barometric = &s_pid_metrics[barometric_index];
    expire_pid_metric_if_stale(barometric, now_us);
    if (barometric->validity != PARAM_VALIDITY_VALID &&
        barometric->validity != PARAM_VALIDITY_AGING) {
        return false;
    }

    *value = dashboard_gauge_pressure_kpa(*value, barometric->value);
    return isfinite((double)*value);
}

static void expire_did_metric_if_stale(ui_did_metric_t *metric, int64_t now_us)
{
    if (metric == NULL || !metric->value_valid) {
        return;
    }
    if (metric->timestamp_us <= 0 ||
        now_us < metric->timestamp_us ||
        now_us - metric->timestamp_us >= parameter_stale_after_us(metric->period_ms)) {
        metric->value_valid = false;
        (void)snprintf(metric->state, sizeof(metric->state), "STALE");
    }
}

static bool pid_value_is_fresh(const ui_pid_metric_t *metric, int64_t now_us)
{
    return (metric->validity == PARAM_VALIDITY_VALID ||
            metric->validity == PARAM_VALIDITY_AGING ||
            metric->validity == PARAM_VALIDITY_STALE) &&
           metric->timestamp_us > 0 && now_us >= metric->timestamp_us &&
           now_us - metric->timestamp_us < parameter_stale_after_us(
               parameter_manager_effective_interval_ms(metric->descriptor.pid));
}

static bool did_value_is_fresh(const ui_did_metric_t *metric, int64_t now_us)
{
    return metric->value_valid && metric->timestamp_us > 0 &&
           now_us >= metric->timestamp_us &&
           now_us - metric->timestamp_us < parameter_stale_after_us(metric->period_ms);
}

static void update_voltage_label(int64_t now_us)
{
    if (!s_dashboard_active) {
        return;
    }

    bool valid = false;
    float value = 0.0f;
    const size_t index = find_pid_metric_index(0x42U);
    if (index < s_pid_metric_count && pid_value_is_fresh(&s_pid_metrics[index], now_us)) {
        valid = true;
        value = s_pid_metrics[index].value;
    } else {
        for (size_t i = 0U; i < s_did_metric_count; ++i) {
            const ui_did_metric_t *metric = &s_did_metrics[i];
            if ((metric->key >> 24U) == DIAG_ECU_ROLE_ENGINE &&
                did_value_is_fresh(metric, now_us) &&
                dashboard_is_voltage_did((uint16_t)metric->key, metric->name, metric->unit)) {
                valid = true;
                value = metric->value;
                break;
            }
        }
    }
    set_value_with_unit(ui_Voltage, valid, value, "V", 2U,
                        s_voltage_text, sizeof(s_voltage_text));
}

static bool is_engine_oil_temperature(const ui_did_metric_t *metric)
{
    return uds_did_engine_oil_priority((diag_ecu_role_t)(metric->key >> 24U),
                                       (uint8_t)(metric->key >> 16U),
                                       (uint16_t)metric->key,
                                       metric->name, metric->unit) != 0U;
}

static size_t find_oil_did_candidate(void)
{
    for (size_t i = 0U; i < s_did_metric_count; ++i) {
        if (is_engine_oil_temperature(&s_did_metrics[i])) return i;
    }
    return s_did_metric_count;
}

static void update_temperature_headers(int64_t now_us)
{
    if (!s_dashboard_active) {
        return;
    }

    bool oil_valid = false;
    float oil_value = 0.0f;
    const size_t oil_index = find_pid_metric_index(0x5CU);
    const bool pid_supported = oil_index < s_pid_metric_count;
    const bool pid_fresh = pid_supported && pid_value_is_fresh(&s_pid_metrics[oil_index], now_us);
    const size_t candidate = pid_supported ? s_did_metric_count : find_oil_did_candidate();
    const bool candidate_fresh = candidate < s_did_metric_count &&
        did_value_is_fresh(&s_did_metrics[candidate], now_us);
    const dashboard_oil_source_t source = dashboard_oil_source(
        pid_supported, pid_fresh, candidate_fresh);
    if (source == DASHBOARD_OIL_PID) {
        oil_valid = true;
        oil_value = s_pid_metrics[oil_index].value;
    } else if (source == DASHBOARD_OIL_DID_CANDIDATE) {
        oil_valid = true;
        oil_value = s_did_metrics[candidate].value;
    }

    const size_t coolant_index = find_pid_metric_index(0x05U);
    const bool coolant_valid = coolant_index < s_pid_metric_count &&
        pid_value_is_fresh(&s_pid_metrics[coolant_index], now_us);
    const float coolant_value = coolant_valid ? s_pid_metrics[coolant_index].value : 0.0f;
    set_value_with_unit(ui_OilTemperature, oil_valid, oil_value, "C", 0U,
                        s_oil_text, sizeof(s_oil_text));
    set_value_with_unit(ui_CoolantTemperature, coolant_valid, coolant_value, "C", 0U,
                        s_coolant_text, sizeof(s_coolant_text));
}

static const char *status_color_name(const char *status)
{
    if (strcmp(status, "CONNECTION LOST") == 0 ||
        strcmp(status, "CAN OFFLINE") == 0) {
        return "error";
    }
    if (strcmp(status, "CAN ONLINE") == 0) {
        return "online";
    }
    return "scanning";
}

static void update_status_widget(void)
{
    if (!s_dashboard_active) {
        return;
    }
    const char *display_status = s_status_text;
    if (strcmp(s_status_text, "OBD CONNECTED") == 0 ||
        strcmp(s_status_text, "OBD DATA LIVE") == 0) {
        display_status = "CAN ONLINE";
    } else if (strcmp(s_status_text, "NO CAN TRAFFIC") == 0 ||
               strcmp(s_status_text, "NO OBD RESPONSE") == 0) {
        display_status = "CAN OFFLINE";
    } else if (strcmp(s_status_text, "OBD REQUEST FAILED") == 0) {
        display_status = "CONNECTION LOST";
    } else if (strcmp(s_status_text, "STARTING CAN SCAN") == 0 ||
               strcmp(s_status_text, "PASSIVE CAN SCAN") == 0 ||
               strcmp(s_status_text, "CAN TRAFFIC DETECTED") == 0 ||
               strcmp(s_status_text, "VERIFYING OBD") == 0) {
        display_status = "CONNECTING";
    } else if (strcmp(s_status_text, "CAN DETECTED - PASSIVE") == 0) {
        display_status = "CAN DETECTED";
    }
    lv_label_set_text(ui_CanStatus, display_status);
    const char *color_name = status_color_name(display_status);
    uint32_t color = 0xF5B942;
    if (strcmp(color_name, "error") == 0) {
        color = 0xF71919;
    } else if (strcmp(color_name, "online") == 0) {
        color = 0x55D6A5;
    }
    lv_obj_set_style_text_color(ui_CanStatus, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_color(ui_CanStatusDot, lv_color_hex(color), LV_PART_MAIN);
}

static ui_pid_metric_t *pid_metric_for_ref(const ui_metric_ref_t *reference)
{
    if (reference == NULL || reference->source != UI_METRIC_SOURCE_PID ||
        reference->index >= s_pid_metric_count) {
        return NULL;
    }
    return &s_pid_metrics[reference->index];
}

static ui_did_metric_t *did_metric_for_ref(const ui_metric_ref_t *reference)
{
    if (reference == NULL || reference->source != UI_METRIC_SOURCE_DID ||
        reference->index >= s_did_metric_count) {
        return NULL;
    }
    return &s_did_metrics[reference->index];
}

static void focus_add_metric(vehicle_ui_focus_t *focus, uint32_t key)
{
    if (focus == NULL) return;
    for (uint8_t i = 0U; i < focus->metric_count; ++i) {
        if (focus->metric_keys[i] == key) return;
    }
    if (focus->metric_count < VEHICLE_UI_FOCUS_MAX_METRICS) {
        focus->metric_keys[focus->metric_count++] = key;
    }
}

static void focus_add_aux_metric(vehicle_ui_focus_t *focus, uint32_t key)
{
    if (focus == NULL) return;
    for (uint8_t i = 0U; i < focus->metric_count; ++i) {
        if (focus->metric_keys[i] == key) return;
    }
    for (uint8_t i = 0U; i < focus->auxiliary_count; ++i) {
        if (focus->auxiliary_keys[i] == key) return;
    }
    if (focus->auxiliary_count < VEHICLE_UI_FOCUS_MAX_AUX_METRICS) {
        focus->auxiliary_keys[focus->auxiliary_count++] = key;
    }
}

static bool focus_contains_metric_key(const vehicle_ui_focus_t *focus,
                                      uint32_t key)
{
    if (focus == NULL) return false;
    for (uint8_t i = 0U; i < focus->metric_count; ++i) {
        if (focus->metric_keys[i] == key) return true;
    }
    return false;
}

static void publish_focus(int64_t now_us)
{
    vehicle_ui_focus_t focus = {.active = s_dashboard_active && s_catalog_initialized};
    if (focus.active && s_page_count > 0U) {
        const ui_page_t *page = &s_pages[s_current_page];
        for (size_t i = 0; i < page->metric_count; ++i) {
            const ui_metric_ref_t *ref = &page->metrics[i];
            const ui_pid_metric_t *pid = pid_metric_for_ref(ref);
            const ui_did_metric_t *did = did_metric_for_ref(ref);
            if (pid != NULL) {
                focus_add_metric(&focus,
                                 vehicle_ui_pid_focus_key(pid->descriptor.pid));
            } else if (did != NULL) {
                focus_add_metric(&focus, did->key);
            }
        }
    }
    const uint8_t header_pids[] = {0x05U, 0x5CU, 0x42U};
    for (size_t i = 0U; focus.active && i < sizeof(header_pids); ++i) {
        focus_add_aux_metric(&focus,
                             vehicle_ui_pid_focus_key(header_pids[i]));
    }
    if (focus.active &&
        focus_contains_metric_key(&focus, vehicle_ui_pid_focus_key(0x0BU))) {
        focus_add_aux_metric(&focus, vehicle_ui_pid_focus_key(0x33U));
    }
    /* A supported oil PID remains authoritative even while its value is stale. */
    const uint8_t did_fallback_pids[] = {0x5CU, 0x42U};
    for (size_t h = 0; focus.active && h < sizeof(did_fallback_pids); ++h) {
        const size_t index = find_pid_metric_index(did_fallback_pids[h]);
        if (index < s_pid_metric_count &&
            (h == 0U || pid_value_is_fresh(&s_pid_metrics[index], now_us))) continue;
        size_t chosen = s_did_metric_count;
        if (h == 0U) {
            chosen = find_oil_did_candidate();
        }
        for (size_t i = 0; i < s_did_metric_count; ++i) {
            if (h == 0U) break;
            if (chosen < s_did_metric_count) break;
            const ui_did_metric_t *metric = &s_did_metrics[i];
            const bool match = (metric->key >> 24U) == DIAG_ECU_ROLE_ENGINE &&
                dashboard_is_voltage_did((uint16_t)metric->key, metric->name, metric->unit);
            if (!match) continue;
            if (chosen == s_did_metric_count) chosen = i;
            if (did_value_is_fresh(metric, now_us)) {
                chosen = i;
                break;
            }
        }
        if (chosen < s_did_metric_count) {
            focus_add_aux_metric(&focus, s_did_metrics[chosen].key);
        }
    }
    portENTER_CRITICAL(&s_focus_lock);
    s_focus = focus;
    portEXIT_CRITICAL(&s_focus_lock);
}

void vehicle_ui_get_focus(vehicle_ui_focus_t *focus)
{
    if (focus == NULL) return;
    portENTER_CRITICAL(&s_focus_lock);
    *focus = s_focus;
    portEXIT_CRITICAL(&s_focus_lock);
}

static void page_gesture_event(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_GESTURE || s_page_count < 2U) {
        return;
    }
    lv_indev_t *input = lv_indev_active();
    if (input == NULL) {
        return;
    }
    const lv_dir_t direction = lv_indev_get_gesture_dir(input);
    if (direction == LV_DIR_LEFT && s_current_page + 1U < s_page_count) {
        ++s_current_page;
        render_current_page();
    } else if (direction == LV_DIR_RIGHT && s_current_page > 0U) {
        --s_current_page;
        render_current_page();
    }
}

static void clear_metric_widget_refs(void)
{
    for (size_t i = 0U; i < s_pid_metric_count; ++i) {
        s_pid_metrics[i].visible_slot = UI_METRICS_PER_PAGE;
    }
    for (size_t i = 0U; i < s_did_metric_count; ++i) {
        s_did_metrics[i].visible_slot = UI_METRICS_PER_PAGE;
    }
}

static void render_page_dots(void)
{
    while (s_page_dots_created < s_page_count) {
        lv_obj_t *dot = lv_obj_create(ui_PageDots);
        if (dot == NULL) {
            ESP_LOGE(TAG, "Could not create page indicator %u",
                     (unsigned)s_page_dots_created);
            break;
        }
        lv_obj_remove_style_all(dot);
        lv_obj_set_clickable(dot, false);
        lv_obj_set_scrollable(dot, false);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
        s_page_dots[s_page_dots_created++] = dot;
    }

    lv_obj_update_layout(ui_PageDots);
    const int32_t width = lv_obj_get_width(ui_PageDots);
    const int32_t height = lv_obj_get_height(ui_PageDots);
    const bool compact = (int32_t)s_page_count * 10 - 4 > width;
    const int32_t size = compact ? 2 : 6;
    const int32_t gap = compact ? 1 : 4;
    int32_t per_row = (width + gap) / (size + gap);
    if (per_row < 1) {
        per_row = 1;
    }
    const int32_t rows = ((int32_t)s_page_count + per_row - 1) / per_row;
    const int32_t total_height = rows > 0 ? rows * (size + gap) - gap : 0;
    if (total_height > height) {
        ESP_LOGW(TAG, "PageDots is too small for %u page indicators", (unsigned)s_page_count);
    }
    for (size_t i = 0U; i < s_page_dots_created; ++i) {
        lv_obj_t *dot = s_page_dots[i];
        lv_obj_set_hidden(dot, i >= s_page_count);
        if (i >= s_page_count) {
            continue;
        }
        const int32_t row = (int32_t)i / per_row;
        const int32_t in_row = (int32_t)i % per_row;
        int32_t row_count = (int32_t)s_page_count - row * per_row;
        if (row_count > per_row) {
            row_count = per_row;
        }
        const int32_t row_width = row_count * (size + gap) - gap;
        lv_obj_set_size(dot, size, size);
        lv_obj_set_pos(dot, (width - row_width) / 2 + in_row * (size + gap),
                       (height - total_height) / 2 + row * (size + gap));
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot,
                                  lv_color_hex(i == s_current_page ? 0xF4F7FA : 0x414B5E),
                                  LV_PART_MAIN);
    }
}

static void render_current_page(void)
{
    if (!s_dashboard_active) {
        return;
    }

    publish_focus(esp_timer_get_time());
    if (s_page_count == 0U) {
        s_last_logged_page = SIZE_MAX;
    } else if (s_current_page != s_last_logged_page) {
        const ui_page_t *page = &s_pages[s_current_page];
        ESP_LOGI(TAG, "[PAGE] current=%u total=%u metrics=%u",
                 (unsigned)(s_current_page + 1U), (unsigned)s_page_count,
                 (unsigned)page->metric_count);
        s_last_logged_page = s_current_page;
    }
    clear_metric_widget_refs();
    render_page_dots();
    if (s_page_count == 0U) {
        for (size_t i = 0U; i < UI_METRICS_PER_PAGE; ++i) {
            lv_obj_set_hidden(s_metric_rows[i], i != 0U);
            lv_label_set_text(s_metric_secondary[i], "");
            lv_obj_set_hidden(s_metric_secondary[i], true);
        }
        lv_label_set_text(s_metric_titles[0],
                          s_catalog_initialized ? "NO ECU DATA" : "WAITING FOR ECU");
        lv_label_set_text(s_metric_values[0], "");
        lv_label_set_text(s_metric_secondary[0], "");
        lv_label_set_text(s_metric_icons[0], "");
        update_metric_bar(0U, 0U, 0.0f, false, 0.0f, 0.0f, esp_timer_get_time());
        update_voltage_label(esp_timer_get_time());
        update_temperature_headers(esp_timer_get_time());
        return;
    }

    const ui_page_t *page = &s_pages[s_current_page];
    const int64_t now_us = esp_timer_get_time();
    for (size_t i = 0U; i < UI_METRICS_PER_PAGE; ++i) {
        lv_obj_set_hidden(s_metric_rows[i], i >= page->metric_count);
        lv_label_set_text(s_metric_secondary[i], "");
        lv_obj_set_hidden(s_metric_secondary[i], true);
    }
    for (uint8_t slot = 0U; slot < page->metric_count; ++slot) {
        const ui_metric_ref_t *reference = &page->metrics[slot];
        if (reference->source == UI_METRIC_SOURCE_PID) {
            ui_pid_metric_t *metric = pid_metric_for_ref(reference);
            if (metric == NULL) {
                continue;
            }
            expire_pid_metric_if_stale(metric, now_us);
            metric->visible_slot = slot;
            lv_label_set_text(s_metric_titles[slot], title_for_pid(&metric->descriptor));
            lv_label_set_text(s_metric_icons[slot], dashboard_icon_for_pid(metric->descriptor.pid));
            update_pid_metric_labels(metric);
        } else {
            ui_did_metric_t *metric = did_metric_for_ref(reference);
            if (metric == NULL) {
                continue;
            }
            expire_did_metric_if_stale(metric, now_us);
            metric->visible_slot = slot;
            if ((metric->key >> 24U) == DIAG_ECU_ROLE_TRANSMISSION) {
                lv_label_set_text_fmt(s_metric_titles[slot], "TCU?: %s", metric->name);
            } else {
                lv_label_set_text(s_metric_titles[slot], metric->name);
            }
            lv_label_set_text(s_metric_icons[slot], dashboard_icon_for_did(metric->name));
            update_did_metric_labels(metric);
        }
    }
    update_voltage_label(esp_timer_get_time());
    update_temperature_headers(esp_timer_get_time());
}

static void stale_timer_event(lv_timer_t *timer)
{
    (void)timer;
    if (!s_dashboard_active) {
        return;
    }

    const int64_t now_us = esp_timer_get_time();
    publish_focus(now_us);
    update_voltage_label(now_us);
    update_temperature_headers(now_us);
    if (s_page_count == 0U) {
        return;
    }

    const ui_page_t *page = &s_pages[s_current_page];
    for (uint8_t i = 0U; i < page->metric_count; ++i) {
        const ui_metric_ref_t *reference = &page->metrics[i];
        if (reference->source == UI_METRIC_SOURCE_PID) {
            ui_pid_metric_t *metric = pid_metric_for_ref(reference);
            if (metric == NULL) continue;
            const parameter_validity_t previous_validity = metric->validity;
            expire_pid_metric_if_stale(metric, now_us);
            bool dependency_validity_changed = false;
            if (metric->descriptor.pid == 0x0BU) {
                const size_t barometric_index = find_pid_metric_index(0x33U);
                if (barometric_index < s_pid_metric_count) {
                    ui_pid_metric_t *barometric = &s_pid_metrics[barometric_index];
                    const parameter_validity_t barometric_previous =
                        barometric->validity;
                    expire_pid_metric_if_stale(barometric, now_us);
                    dependency_validity_changed =
                        barometric->validity != barometric_previous;
                }
            }
            if (metric->validity != previous_validity ||
                dependency_validity_changed) {
                update_pid_metric_labels(metric);
            }
            if (metric->validity == PARAM_VALIDITY_VALID ||
                metric->validity == PARAM_VALIDITY_AGING) {
                float display_value = metric->value;
                const bool display_valid =
                    pid_metric_display_value(metric, &display_value);
                update_metric_bar(i, metric->primary_commanded ? 0U : metric->descriptor.pid,
                                  display_value, display_valid,
                                  metric->descriptor.minimum, metric->descriptor.maximum,
                                  now_us);
            }
        } else {
            ui_did_metric_t *metric = did_metric_for_ref(reference);
            if (metric == NULL) {
                continue;
            }
            const bool was_aging = metric->value_valid &&
                metric->timestamp_us > 0 &&
                now_us - metric->timestamp_us >=
                    parameter_aging_after_us(metric->period_ms) &&
                now_us - metric->timestamp_us <
                    parameter_stale_after_us(metric->period_ms);
            expire_did_metric_if_stale(metric, now_us);
            const bool is_aging = metric->value_valid &&
                metric->timestamp_us > 0 &&
                now_us - metric->timestamp_us >=
                    parameter_aging_after_us(metric->period_ms) &&
                now_us - metric->timestamp_us <
                    parameter_stale_after_us(metric->period_ms);
            if (!metric->value_valid || was_aging != is_aging) {
                update_did_metric_labels(metric);
            } else if (is_engine_oil_temperature(metric)) {
                update_metric_bar(i, 0x5CU, metric->value, true, 0.0f, 0.0f, now_us);
            }
        }
    }
}

static bool create_dashboard(void)
{
    ui_init();
    s_metric_rows[0] = ui_Row1;
    s_metric_rows[1] = ui_Row2;
    s_metric_rows[2] = ui_Row3;
    s_metric_rows[3] = ui_Row4;
    s_metric_rows[4] = ui_Row5;
    s_metric_titles[0] = ui_Title1;
    s_metric_titles[1] = ui_Title2;
    s_metric_titles[2] = ui_Title3;
    s_metric_titles[3] = ui_Title4;
    s_metric_titles[4] = ui_Title5;
    s_metric_values[0] = ui_Value1;
    s_metric_values[1] = ui_Value2;
    s_metric_values[2] = ui_Value3;
    s_metric_values[3] = ui_Value4;
    s_metric_values[4] = ui_Value5;
    s_metric_secondary[0] = ui_Secondary1;
    s_metric_secondary[1] = ui_Secondary2;
    s_metric_secondary[2] = ui_Secondary3;
    s_metric_secondary[3] = ui_Secondary4;
    s_metric_secondary[4] = ui_Secondary5;
    s_metric_icons[0] = ui_Icon1;
    s_metric_icons[1] = ui_Icon2;
    s_metric_icons[2] = ui_Icon3;
    s_metric_icons[3] = ui_Icon4;
    s_metric_icons[4] = ui_Icon5;
    s_metric_bars[0] = ui_Bar1;
    s_metric_bars[1] = ui_Bar2;
    s_metric_bars[2] = ui_Bar3;
    s_metric_bars[3] = ui_Bar4;
    s_metric_bars[4] = ui_Bar5;
    if (ui_Screen1 == NULL || ui_Voltage == NULL || ui_CanStatus == NULL ||
        ui_CanStatusDot == NULL || ui_OilTemperature == NULL ||
        ui_CoolantTemperature == NULL || ui_PageDots == NULL) {
        ESP_LOGE(TAG, "Could not create SquareLine dashboard");
        return false;
    }
    for (size_t i = 0U; i < UI_METRICS_PER_PAGE; ++i) {
        if (s_metric_rows[i] == NULL || s_metric_titles[i] == NULL || s_metric_values[i] == NULL ||
            s_metric_secondary[i] == NULL || s_metric_icons[i] == NULL ||
            s_metric_bars[i] == NULL) {
            ESP_LOGE(TAG, "Could not create SquareLine metric widgets for slot %u",
                     (unsigned)i);
            return false;
        }
        lv_label_set_long_mode(s_metric_titles[i], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        lv_label_set_long_mode(s_metric_values[i], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        lv_label_set_text(s_metric_secondary[i], "");
        lv_obj_set_hidden(s_metric_secondary[i], true);
        lv_obj_set_style_anim_duration(s_metric_bars[i], 100U, LV_PART_MAIN);
        s_value_fonts[i] = lv_obj_get_style_text_font(s_metric_values[i], LV_PART_MAIN);
    }
    lv_obj_clean(ui_PageDots);
    s_screen = ui_Screen1;
    lv_obj_add_event_cb(s_screen, page_gesture_event, LV_EVENT_GESTURE, NULL);
    build_page_list();
    s_last_logged_page = SIZE_MAX;
    s_dashboard_active = true;
    update_status_widget();
    render_current_page();
    return true;
}

static bool catalog_matches(const parameter_descriptor_t *catalog, size_t count)
{
    if (!s_catalog_initialized || count != s_pid_metric_count) {
        return false;
    }
    for (size_t i = 0U; i < count; ++i) {
        if (catalog[i].pid != s_pid_metrics[i].descriptor.pid) {
            return false;
        }
    }
    return true;
}

void vehicle_ui_register_generated_init(vehicle_ui_generated_init_fn init_fn)
{
    if (s_initialized) {
        ESP_LOGE(TAG, "Generated UI initializer must be registered before vehicle_ui_init");
        return;
    }
    s_generated_init = init_fn;
}

esp_err_t vehicle_ui_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t err = crowpanel_display_init();
    if (err != ESP_OK) {
        return err;
    }

    s_command_queue = xQueueCreateStatic(
        UI_COMMAND_QUEUE_LENGTH, sizeof(vehicle_ui_command_t),
        s_command_queue_buffer, &s_command_queue_storage);
    if (s_command_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }

    if (!lvgl_port_lock(portMAX_DELAY)) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_generated_init != NULL) {
        s_generated_init();
        ESP_LOGW(TAG, "Generated screen loaded; live dynamic dashboard is not active");
    } else {
        if (!create_dashboard()) {
            lvgl_port_unlock();
            return ESP_ERR_NO_MEM;
        }
        if (lv_timer_create(stale_timer_event, 50U, NULL) == NULL) {
            lvgl_port_unlock();
            ESP_LOGE(TAG, "Could not create dashboard stale-data timer");
            return ESP_ERR_NO_MEM;
        }
    }
    s_initialized = true;
    lvgl_port_unlock();

    s_pending_dids = calloc(UI_MAX_DID_METRICS, sizeof(*s_pending_dids));
    if (s_pending_dids == NULL) {
        s_initialized = false;
        ESP_LOGE(TAG, "Could not allocate pending DID updates");
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(ui_update_task, "vehicle_ui_updates", 6144, NULL, 3,
                    &s_update_task) != pdPASS) {
        free(s_pending_dids);
        s_pending_dids = NULL;
        s_initialized = false;
        ESP_LOGE(TAG, "Could not create vehicle UI update task");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Vehicle UI initialized%s",
             s_dashboard_active ? " with ECU-supported dynamic metrics"
                                : " with generated UI");
    return ESP_OK;
}

static void apply_catalog(const parameter_descriptor_t *catalog, size_t count)
{
    if (count > 0U && catalog == NULL) {
        ESP_LOGE(TAG, "Supported PID catalog is NULL");
        return;
    }
    if (count > UI_MAX_PID_METRICS) {
        ESP_LOGW(TAG, "Supported PID catalog truncated from %u to %u entries",
                 (unsigned)count, (unsigned)UI_MAX_PID_METRICS);
        count = UI_MAX_PID_METRICS;
    }

    const bool lock_required = s_initialized;
    if (lock_required && !begin_ui_update()) {
        return;
    }
    if (catalog_matches(catalog, count)) {
        if (lock_required) {
            end_ui_update();
        }
        return;
    }

    memset(s_pid_metrics_pending, 0, sizeof(s_pid_metrics_pending));
    for (size_t i = 0U; i < count; ++i) {
        const size_t old_index = find_pid_metric_index(catalog[i].pid);
        if (old_index < s_pid_metric_count) {
            s_pid_metrics_pending[i] = s_pid_metrics[old_index];
        } else {
            s_pid_metrics_pending[i].validity = PARAM_VALIDITY_UNAVAILABLE;
        }
        s_pid_metrics_pending[i].descriptor = catalog[i];
        s_pid_metrics_pending[i].visible_slot = UI_METRICS_PER_PAGE;
    }
    memcpy(s_pid_metrics, s_pid_metrics_pending,
           count * sizeof(s_pid_metrics[0]));
    s_pid_metric_count = count;
    s_catalog_initialized = true;
    build_page_list();

    if (s_dashboard_active) {
        update_voltage_label(esp_timer_get_time());
    }
    render_current_page();
    if (lock_required) {
        end_ui_update();
    }
}

static void update_parameter_display_values(uint8_t pid, float value,
                                            float secondary_value,
                                            bool secondary_valid,
                                            bool primary_commanded,
                                            bool primary_bank2,
                                            parameter_validity_t validity,
                                            int64_t timestamp_us)
{
    if (!begin_ui_update()) {
        return;
    }

    const size_t index = find_pid_metric_index(pid);
    if (index < s_pid_metric_count) {
        ui_pid_metric_t *metric = &s_pid_metrics[index];
        metric->value = value;
        metric->validity = validity;
        metric->timestamp_us = timestamp_us;
        expire_pid_metric_if_stale(metric, esp_timer_get_time());
        metric->secondary_value = secondary_value;
        metric->primary_commanded = primary_commanded;
        metric->primary_bank2 = primary_bank2;
        metric->secondary_valid =
                                  (metric->validity == PARAM_VALIDITY_VALID ||
                                   metric->validity == PARAM_VALIDITY_AGING) &&
                                  secondary_valid;
        update_pid_metric_labels(metric);
        if (pid == 0x33U) {
            const size_t map_index = find_pid_metric_index(0x0BU);
            if (map_index < s_pid_metric_count) {
                update_pid_metric_labels(&s_pid_metrics[map_index]);
            }
        }
        if (pid == 0x42U) {
            update_voltage_label(esp_timer_get_time());
        }
        if (pid == 0x05U || pid == 0x5CU) {
            update_temperature_headers(esp_timer_get_time());
        }
        if (s_dashboard_active && validity == PARAM_VALIDITY_VALID &&
            metric->visible_slot < UI_METRICS_PER_PAGE) {
            record_visible_update_timing(timestamp_us);
        }
    }
    end_ui_update();
}

static void render_current_page_timed(void)
{
    const int64_t start_us = esp_timer_get_time();
    render_current_page();
    const int64_t elapsed_us = esp_timer_get_time() - start_us;
    if (elapsed_us > s_task_stats.render_max_us) {
        s_task_stats.render_max_us = elapsed_us;
    }
}

// Rebuilds the page list and redraws only when the visible page or page count changed.
static void rebuild_pages_if_visible_changed(void)
{
    const size_t old_count = s_page_count;
    const size_t old_current = s_current_page;
    ui_page_t old_page;
    memset(&old_page, 0, sizeof(old_page));
    if (old_count > 0U) {
        old_page = s_pages[old_current];
    }

    build_page_list();

    bool changed = old_count != s_page_count || old_current != s_current_page;
    if (!changed && s_page_count > 0U) {
        const ui_page_t *page = &s_pages[s_current_page];
        changed = old_page.metric_count != page->metric_count;
        for (uint8_t i = 0U; !changed && i < page->metric_count; ++i) {
            changed = old_page.metrics[i].source != page->metrics[i].source ||
                      old_page.metrics[i].index != page->metrics[i].index;
        }
    }
    if (changed) {
        ++s_task_stats.rebuilds;
        render_current_page_timed();
    } else {
        ++s_task_stats.skipped_rebuilds;
    }
}

static void apply_did(uint32_t key, const char *name, const char *unit,
                      float value, const char *state_text,
                      uint32_t period_ms, int64_t timestamp_us)
{
    const uint16_t did = (uint16_t)key;
    const char *new_name = name != NULL ? name : "ECU parameter";
    const char *new_unit = unit != NULL ? unit : "";
    if (strlen(new_name) >= UI_DID_NAME_LENGTH ||
        strlen(new_unit) >= UI_DID_UNIT_LENGTH) {
        ESP_LOGE(TAG, "DID 0x%04X name or unit exceeds display capacity", did);
        return;
    }
    const bool has_state = state_text != NULL && state_text[0] != '\0';
    if (!has_state && !isfinite((double)value)) {
        ESP_LOGW(TAG, "Ignoring non-finite value for UDS DID 0x%04X", did);
        return;
    }
    if (!begin_ui_update()) {
        return;
    }

    size_t index = find_did_metric_index(key);
    const bool is_new = index == s_did_metric_count;
    if (is_new) {
        if (s_did_metric_count >= UI_MAX_DID_METRICS) {
            end_ui_update();
            ESP_LOGW(TAG, "Supported DID display capacity reached; ignoring DID 0x%04X",
                     did);
            return;
        }
        index = s_did_metric_count++;
        memset(&s_did_metrics[index], 0, sizeof(s_did_metrics[index]));
        s_did_metrics[index].visible_slot = UI_METRICS_PER_PAGE;
        s_did_metrics[index].key = key;
        s_did_metrics[index].period_ms = period_ms > 0U ? period_ms : 1000U;
    }

    ui_did_metric_t *metric = &s_did_metrics[index];
    const bool title_changed = strcmp(metric->name, new_name) != 0 ||
                               strcmp(metric->unit, new_unit) != 0;
    (void)snprintf(metric->name, sizeof(metric->name), "%s", new_name);
    (void)snprintf(metric->unit, sizeof(metric->unit), "%s", new_unit);
    metric->value_valid = !has_state;
    (void)snprintf(metric->state, sizeof(metric->state), "%s",
                   has_state ? state_text : "");
    metric->value = value;
    metric->timestamp_us = timestamp_us;
    if (period_ms > 0U) {
        metric->period_ms = period_ms;
    }
    expire_did_metric_if_stale(metric, esp_timer_get_time());

    if (is_new) {
        rebuild_pages_if_visible_changed();
    } else if (title_changed) {
        if (metric->visible_slot < UI_METRICS_PER_PAGE) {
            render_current_page_timed();
        }
    } else {
        update_did_metric_labels(metric);
        update_voltage_label(esp_timer_get_time());
        update_temperature_headers(esp_timer_get_time());
    }
    if (s_dashboard_active && !has_state &&
        metric->visible_slot < UI_METRICS_PER_PAGE) {
        record_visible_update_timing(timestamp_us);
    }
    end_ui_update();
}

static void apply_remove_did(uint32_t key)
{
    if (!s_initialized) {
        return;
    }
    if (!lvgl_port_lock(portMAX_DELAY)) {
        ESP_LOGE(TAG, "Could not acquire LVGL port lock to remove DID");
        return;
    }
    size_t index = find_did_metric_index(key);
    if (index < s_did_metric_count) {
        memmove(&s_did_metrics[index], &s_did_metrics[index + 1U],
                (s_did_metric_count - index - 1U) * sizeof(s_did_metrics[0]));
        --s_did_metric_count;
        rebuild_pages_if_visible_changed();
    }
    end_ui_update();
}

static void apply_clear_dids(void)
{
    if (!s_initialized) {
        return;
    }
    if (!lvgl_port_lock(portMAX_DELAY)) {
        ESP_LOGE(TAG, "Could not acquire LVGL port lock to clear DIDs");
        return;
    }
    s_did_metric_count = 0U;
    build_page_list();
    render_current_page();
    end_ui_update();
}

static void apply_status(const char *status)
{
    char updated_status[UI_STATUS_TEXT_LENGTH];
    (void)snprintf(updated_status, sizeof(updated_status), "%s",
                   status != NULL ? status : "");
    if (!s_initialized) {
        (void)snprintf(s_status_text, sizeof(s_status_text), "%s",
                       updated_status);
        return;
    }
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "Could not acquire LVGL port lock for status update");
        return;
    }
    (void)snprintf(s_status_text, sizeof(s_status_text), "%s", updated_status);
    update_status_widget();
    end_ui_update();
}

static void ui_update_task(void *arg)
{
    (void)arg;
    static parameter_descriptor_t catalog[UI_MAX_PID_METRICS];
    size_t next_metric = 0U;
    int64_t last_report_us = 0;
    bool batch_locked = false;
    int64_t batch_start_us = 0;
    for (;;) {
        enum { UI_PENDING_NONE, UI_PENDING_CATALOG, UI_PENDING_CLEAR,
               UI_PENDING_STATUS, UI_PENDING_PID, UI_PENDING_DID } kind = UI_PENDING_NONE;
        size_t catalog_count = 0U;
        char status[UI_STATUS_TEXT_LENGTH];
        ui_pending_pid_t pid = {0};
        ui_pending_did_t did = {0};

        portENTER_CRITICAL(&s_pending_lock);
        if (s_pending_catalog) {
            catalog_count = s_pending_catalog_count;
            memcpy(catalog, s_pending_catalog_entries,
                   catalog_count * sizeof(catalog[0]));
            s_pending_catalog = false;
            kind = UI_PENDING_CATALOG;
        } else if (s_pending_clear_dids) {
            s_pending_clear_dids = false;
            kind = UI_PENDING_CLEAR;
        } else if (s_pending_status) {
            memcpy(status, s_pending_status_text, sizeof(status));
            s_pending_status = false;
            kind = UI_PENDING_STATUS;
        } else {
            const size_t metric_count = 256U + UI_MAX_DID_METRICS;
            for (size_t offset = 0; offset < metric_count; ++offset) {
                const size_t i = (next_metric + offset) % metric_count;
                if (i < 256U && s_pending_pid_dirty[i]) {
                    pid = s_pending_pids[i];
                    s_pending_pid_dirty[i] = false;
                    kind = UI_PENDING_PID;
                } else if (i >= 256U) {
                    const size_t did_index = i - 256U;
                    if (s_pending_did_used[did_index]) {
                        did = s_pending_dids[did_index];
                        s_pending_did_used[did_index] = false;
                        kind = UI_PENDING_DID;
                    }
                }
                if (kind != UI_PENDING_NONE) {
                    next_metric = (i + 1U) % metric_count;
                    break;
                }
            }
        }
        portEXIT_CRITICAL(&s_pending_lock);

        // One LVGL lock acquisition serves several queued updates (recursive mutex);
        // it is released when the queue is empty or after ~10 ms to let LVGL draw.
        if (kind == UI_PENDING_NONE) {
            if (batch_locked) {
                lvgl_port_unlock();
                batch_locked = false;
            }
        } else if (!batch_locked && s_initialized) {
            const int64_t wait_start_us = esp_timer_get_time();
            if (lvgl_port_lock(0)) {
                batch_start_us = esp_timer_get_time();
                const int64_t waited_us = batch_start_us - wait_start_us;
                s_task_stats.lock_wait_total_us += waited_us;
                if (waited_us > s_task_stats.lock_wait_max_us) {
                    s_task_stats.lock_wait_max_us = waited_us;
                }
                batch_locked = true;
            }
        }
        const int64_t item_start_us = esp_timer_get_time();
        switch (kind) {
        case UI_PENDING_CATALOG:
            apply_catalog(catalog, catalog_count);
            break;
        case UI_PENDING_CLEAR:
            apply_clear_dids();
            break;
        case UI_PENDING_STATUS:
            apply_status(status);
            break;
        case UI_PENDING_PID:
            update_parameter_display_values(pid.pid, pid.value, pid.secondary_value,
                                            pid.secondary_valid, pid.primary_commanded,
                                            pid.primary_bank2, pid.validity, pid.timestamp_us);
            break;
        case UI_PENDING_DID:
            if (did.remove) {
                apply_remove_did(did.key);
            } else {
                apply_did(did.key, did.name, did.unit, did.value, did.state,
                          did.period_ms, did.timestamp_us);
            }
            break;
        case UI_PENDING_NONE:
            (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            break;
        }
        if (kind != UI_PENDING_NONE) {
            const int64_t now_us = esp_timer_get_time();
            const int64_t item_us = now_us - item_start_us;
            if (batch_locked && now_us - batch_start_us >= 10000) {
                lvgl_port_unlock();
                batch_locked = false;
            }
            ++s_task_stats.items;
            s_task_stats.item_total_us += item_us;
            if (item_us > s_task_stats.item_max_us) {
                s_task_stats.item_max_us = item_us;
            }
            if (last_report_us == 0) {
                last_report_us = now_us;
            } else if (now_us - last_report_us >= 5000000) {
                ESP_LOGI(TAG,
                         "[UI_TASK] items=%u avg_us=%lld max_us=%lld lock_wait_avg_us=%lld "
                         "lock_wait_max_us=%lld rebuilds=%u skipped=%u render_max_us=%lld",
                         (unsigned)s_task_stats.items,
                         (long long)(s_task_stats.item_total_us / s_task_stats.items),
                         (long long)s_task_stats.item_max_us,
                         (long long)(s_task_stats.lock_wait_total_us / s_task_stats.items),
                         (long long)s_task_stats.lock_wait_max_us,
                         (unsigned)s_task_stats.rebuilds,
                         (unsigned)s_task_stats.skipped_rebuilds,
                         (long long)s_task_stats.render_max_us);
                memset(&s_task_stats, 0, sizeof(s_task_stats));
                last_report_us = now_us;
            }
        }
    }
}

void vehicle_ui_set_catalog(const parameter_descriptor_t *catalog, size_t count)
{
    if (count > 0U && catalog == NULL) {
        ESP_LOGE(TAG, "Supported PID catalog is NULL");
        return;
    }
    if (count > UI_MAX_PID_METRICS) {
        ESP_LOGW(TAG, "Supported PID catalog truncated from %u to %u entries",
                 (unsigned)count, (unsigned)UI_MAX_PID_METRICS);
        count = UI_MAX_PID_METRICS;
    }
    if (s_update_task == NULL) {
        apply_catalog(catalog, count);
        return;
    }
    portENTER_CRITICAL(&s_pending_lock);
    if (count > 0U) {
        memcpy(s_pending_catalog_entries, catalog, count * sizeof(catalog[0]));
    }
    s_pending_catalog_count = count;
    s_pending_catalog = true;
    portEXIT_CRITICAL(&s_pending_lock);
    xTaskNotifyGive(s_update_task);
}

static void post_pid(const ui_pending_pid_t *pid)
{
    if (s_update_task == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_pending_lock);
    s_pending_pids[pid->pid] = *pid;
    s_pending_pid_dirty[pid->pid] = true;
    portEXIT_CRITICAL(&s_pending_lock);
    xTaskNotifyGive(s_update_task);
}

void vehicle_ui_update_parameter(uint8_t pid, float value,
                                 parameter_validity_t validity,
                                 int64_t timestamp_us)
{
    const ui_pending_pid_t update = {
        .pid = pid, .value = value, .validity = validity,
        .timestamp_us = timestamp_us,
    };
    post_pid(&update);
}

void vehicle_ui_update_decoded_parameter(const parameter_value_t *value)
{
    if (value == NULL) {
        ESP_LOGE(TAG, "Decoded parameter update is NULL");
        return;
    }
    const ui_pending_pid_t update = {
        .pid = value->pid,
        .value = value->value,
        .secondary_value = value->secondary_value,
        .secondary_valid = value->secondary_valid,
        .primary_commanded =
            (value->pid == 0x6DU || value->pid == 0x70U) &&
            value->raw_length > 0U && (value->raw[0] & 0x03U) == 0x01U,
        .primary_bank2 = value->pid == 0x73U && value->raw_length > 0U &&
                         (value->raw[0] & 0x03U) == 0x02U,
        .validity = value->validity,
        .timestamp_us = value->timestamp_us,
    };
    post_pid(&update);
}

static void post_did(const ui_pending_did_t *update)
{
    if (s_update_task == NULL) {
        return;
    }
    size_t index = UI_MAX_DID_METRICS;
    size_t free_index = UI_MAX_DID_METRICS;
    portENTER_CRITICAL(&s_pending_lock);
    for (size_t i = 0; i < UI_MAX_DID_METRICS; ++i) {
        if (s_pending_did_used[i] && s_pending_dids[i].key == update->key) {
            index = i;
            break;
        }
        if (!s_pending_did_used[i] && free_index == UI_MAX_DID_METRICS) {
            free_index = i;
        }
    }
    if (index == UI_MAX_DID_METRICS) {
        index = free_index;
    }
    if (index < UI_MAX_DID_METRICS) {
        s_pending_dids[index] = *update;
        s_pending_did_used[index] = true;
    }
    portEXIT_CRITICAL(&s_pending_lock);
    if (index == UI_MAX_DID_METRICS) {
        ESP_LOGE(TAG, "Pending DID updates full; key 0x%08lX not queued",
                 (unsigned long)update->key);
        return;
    }
    xTaskNotifyGive(s_update_task);
}

void vehicle_ui_update_did(uint32_t key, const char *name, const char *unit,
                           float value, const char *state_text,
                           uint32_t period_ms, int64_t timestamp_us)
{
    const uint16_t did = (uint16_t)key;
    const char *new_name = name != NULL ? name : "ECU parameter";
    const char *new_unit = unit != NULL ? unit : "";
    if (strlen(new_name) >= UI_DID_NAME_LENGTH ||
        strlen(new_unit) >= UI_DID_UNIT_LENGTH) {
        ESP_LOGE(TAG, "DID 0x%04X name or unit exceeds display capacity", did);
        return;
    }
    if ((state_text == NULL || state_text[0] == '\0') && !isfinite((double)value)) {
        ESP_LOGW(TAG, "Ignoring non-finite value for UDS DID 0x%04X", did);
        return;
    }
    ui_pending_did_t update = {
        .key = key, .value = value, .period_ms = period_ms,
        .timestamp_us = timestamp_us,
    };
    (void)snprintf(update.name, sizeof(update.name), "%s", new_name);
    (void)snprintf(update.unit, sizeof(update.unit), "%s", new_unit);
    (void)snprintf(update.state, sizeof(update.state), "%s",
                   state_text != NULL ? state_text : "");
    post_did(&update);
}

void vehicle_ui_remove_did(uint32_t key)
{
    const ui_pending_did_t update = {.key = key, .remove = true};
    post_did(&update);
}

void vehicle_ui_clear_dids(void)
{
    if (s_update_task == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_pending_lock);
    for (size_t i = 0; i < UI_MAX_DID_METRICS; ++i) {
        s_pending_did_used[i] = false;
    }
    s_pending_clear_dids = true;
    portEXIT_CRITICAL(&s_pending_lock);
    xTaskNotifyGive(s_update_task);
}

void vehicle_ui_set_status(const char *status)
{
    if (s_update_task == NULL) {
        apply_status(status);
        return;
    }
    char text[UI_STATUS_TEXT_LENGTH] = {0};
    (void)snprintf(text, sizeof(text), "%s", status != NULL ? status : "");
    portENTER_CRITICAL(&s_pending_lock);
    const bool changed = strcmp(s_pending_status_text, text) != 0;
    if (changed) {
        memcpy(s_pending_status_text, text, sizeof(text));
        s_pending_status = true;
    }
    portEXIT_CRITICAL(&s_pending_lock);
    if (changed) xTaskNotifyGive(s_update_task);
}

void vehicle_ui_show_waiting_state(const char *status)
{
    vehicle_ui_set_status(status != NULL ? status : "WAITING FOR OBD DATA");
}

bool vehicle_ui_post_command(vehicle_ui_command_t command)
{
    if (s_command_queue == NULL ||
        command < VEHICLE_UI_COMMAND_STOP_PID_POLLING ||
        command > VEHICLE_UI_COMMAND_START_DID_SCAN) {
        return false;
    }
    return xQueueSend(s_command_queue, &command, 0) == pdPASS;
}

bool vehicle_ui_take_command(vehicle_ui_command_t *command)
{
    return command != NULL && s_command_queue != NULL &&
           xQueueReceive(s_command_queue, command, 0) == pdPASS;
}

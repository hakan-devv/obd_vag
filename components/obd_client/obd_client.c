#include "obd_client.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "can_driver.h"
#include "can_discovery.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#if __has_include("esp_littlefs.h")
#include "esp_littlefs.h"
#endif
#include "isotp.h"
#include "parameter_manager.h"
#include "pid_scheduler.h"
#include "sdkconfig.h"
#include "uds_client.h"
#include "vehicle_ui.h"
#include "oem_did_scan.h"
#include "did_profile.h"
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
#include "esp_memory_utils.h"
#include "obd_client_test.h"
#endif

static const char *TAG = "obd_client";

#define OBD_LOG_QUEUE_LENGTH 1024U
#define OBD_LOG_MESSAGE_SIZE 768U
#define OBD_LOG_FULL_WARNING_INTERVAL_US 5000000LL

typedef struct {
    uint32_t timestamp;
    esp_log_level_t level;
    char message[OBD_LOG_MESSAGE_SIZE];
} obd_log_message_t;

static QueueHandle_t s_obd_log_queue;
static DRAM_ATTR StaticQueue_t s_obd_log_queue_control;
static uint8_t *s_obd_log_queue_storage;
static portMUX_TYPE s_obd_log_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_obd_log_pending;
static uint32_t s_obd_log_pending_peak;
static uint32_t s_obd_log_full_events;
static int64_t s_obd_log_last_full_warning_us;
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
static bool s_test_log_fail_allocation;
static bool s_test_log_fail_task;
#endif

static void obd_log_complete(void)
{
    portENTER_CRITICAL(&s_obd_log_lock);
    --s_obd_log_pending;
    portEXIT_CRITICAL(&s_obd_log_lock);
}

static void obd_log_write(const obd_log_message_t *message)
{
    if (message->level == ESP_LOG_WARN) {
        esp_log_write(ESP_LOG_WARN, TAG, LOG_FORMAT(W, "%s"),
                      message->timestamp, TAG, message->message);
    } else {
        esp_log_write(ESP_LOG_INFO, TAG, LOG_FORMAT(I, "%s"),
                      message->timestamp, TAG, message->message);
    }
}

static void obd_log_task(void *arg)
{
    (void)arg;
    static obd_log_message_t message;
    for (;;) {
        if (xQueueReceive(s_obd_log_queue, &message, portMAX_DELAY) == pdTRUE) {
            obd_log_write(&message);
            obd_log_complete();
        }
    }
}

static esp_err_t obd_log_create_queue(UBaseType_t capacity, StaticQueue_t *control,
                                      uint8_t **storage, QueueHandle_t *queue)
{
    const size_t storage_size = (size_t)capacity * sizeof(obd_log_message_t);
    *storage = NULL;
    *queue = NULL;
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
    if (!s_test_log_fail_allocation)
#endif
    {
        *storage = heap_caps_malloc(storage_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (*storage == NULL) {
        ESP_LOGE(TAG, "Could not allocate %u bytes of PSRAM for diagnostic log queue",
                 (unsigned)storage_size);
        return ESP_ERR_NO_MEM;
    }
    *queue = xQueueCreateStatic(capacity, sizeof(obd_log_message_t), *storage, control);
    if (*queue == NULL) {
        ESP_LOGE(TAG, "Could not create diagnostic log queue");
        heap_caps_free(*storage);
        *storage = NULL;
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t obd_log_start(void)
{
    if (s_obd_log_queue != NULL) return ESP_OK;
    const esp_err_t err = obd_log_create_queue(OBD_LOG_QUEUE_LENGTH,
                                              &s_obd_log_queue_control,
                                              &s_obd_log_queue_storage,
                                              &s_obd_log_queue);
    if (err != ESP_OK) return err;
    BaseType_t task_result;
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
    if (s_test_log_fail_task) {
        task_result = pdFAIL;
    } else
#endif
    {
        task_result = xTaskCreate(obd_log_task, "obd_log", 3072, NULL, 1, NULL);
    }
    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "Could not allocate diagnostic log task");
        vQueueDelete(s_obd_log_queue);
        s_obd_log_queue = NULL;
        heap_caps_free(s_obd_log_queue_storage);
        s_obd_log_queue_storage = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "Diagnostic log queue ready: %u bytes in PSRAM; task stack in internal RAM",
             (unsigned)(OBD_LOG_QUEUE_LENGTH * sizeof(obd_log_message_t)));
    return ESP_OK;
}

static uint32_t obd_log_pending_count(void)
{
    portENTER_CRITICAL(&s_obd_log_lock);
    const uint32_t pending = s_obd_log_pending;
    portEXIT_CRITICAL(&s_obd_log_lock);
    return pending;
}

static bool obd_log_is_pending(void)
{
    return obd_log_pending_count() != 0U;
}

static bool obd_log_record_full(int64_t now_us)
{
    if (s_obd_log_full_events < UINT32_MAX) ++s_obd_log_full_events;
    if (s_obd_log_last_full_warning_us == 0 ||
        now_us - s_obd_log_last_full_warning_us >= OBD_LOG_FULL_WARNING_INTERVAL_US) {
        s_obd_log_last_full_warning_us = now_us;
        return true;
    }
    return false;
}

static void obd_log_deferred(esp_log_level_t level, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void obd_log_deferred(esp_log_level_t level, const char *format, ...)
{
    if (esp_log_level_get(TAG) < level) return;
    /* Polling is the sole producer; keep the message off the main task's stack. */
    static obd_log_message_t message;
    message.timestamp = esp_log_timestamp();
    message.level = level;
    va_list args;
    va_start(args, format);
    va_list copy;
    va_copy(copy, args);
    const int length = vsnprintf(message.message, sizeof(message.message), format, args);
    va_end(args);
    if (length < 0) {
        va_end(copy);
        ESP_LOGE(TAG, "Could not format diagnostic log");
        return;
    }
    if ((size_t)length >= sizeof(message.message)) {
        char *full_message = malloc((size_t)length + 1U);
        if (full_message == NULL) {
            va_end(copy);
            ESP_LOGE(TAG, "Could not allocate %u bytes for diagnostic log",
                     (unsigned)length + 1U);
            return;
        }
        (void)vsnprintf(full_message, (size_t)length + 1U, format, copy);
        va_end(copy);
        ESP_LOGW(TAG, "Diagnostic log exceeds queue capacity; writing synchronously");
        while (obd_log_is_pending()) vTaskDelay(1);
        if (level == ESP_LOG_WARN) {
            esp_log_write(level, TAG, LOG_FORMAT(W, "%s"), message.timestamp, TAG, full_message);
        } else {
            esp_log_write(level, TAG, LOG_FORMAT(I, "%s"), message.timestamp, TAG, full_message);
        }
        free(full_message);
        return;
    }
    va_end(copy);
    if (s_obd_log_queue == NULL) {
        obd_log_write(&message);
        return;
    }
    portENTER_CRITICAL(&s_obd_log_lock);
    ++s_obd_log_pending;
    if (s_obd_log_pending > s_obd_log_pending_peak) {
        s_obd_log_pending_peak = s_obd_log_pending;
    }
    portEXIT_CRITICAL(&s_obd_log_lock);
    if (xQueueSend(s_obd_log_queue, &message, 0) != pdTRUE) {
        if (obd_log_record_full(esp_timer_get_time())) {
            ESP_LOGW(TAG, "Diagnostic log queue full; waiting to preserve logs (full events=%lu)",
                     (unsigned long)s_obd_log_full_events);
        }
        if (xQueueSend(s_obd_log_queue, &message, portMAX_DELAY) != pdTRUE) {
            obd_log_complete();
            ESP_LOGE(TAG, "Could not enqueue diagnostic log");
            obd_log_write(&message);
        }
    }
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
static char s_test_log_output[1024];
static size_t s_test_log_output_length;

static int obd_log_test_capture(const char *format, va_list args)
{
    const size_t remaining = sizeof(s_test_log_output) - s_test_log_output_length;
    const int written = vsnprintf(s_test_log_output + s_test_log_output_length,
                                  remaining, format, args);
    if (written > 0) {
        s_test_log_output_length += (size_t)written < remaining
                                        ? (size_t)written : remaining - 1U;
    }
    return written;
}

bool obd_client_test_deferred_logs(void)
{
    if (s_obd_log_queue != NULL || obd_log_is_pending()) return false;
    const esp_log_level_t previous_level = esp_log_level_get(TAG);
    esp_log_level_set(TAG, ESP_LOG_INFO);
    s_test_log_output[0] = '\0';
    s_test_log_output_length = 0U;
    const vprintf_like_t previous_output = esp_log_set_vprintf(obd_log_test_capture);
    s_test_log_fail_allocation = true;
    const esp_err_t allocation_err = obd_log_start();
    s_test_log_fail_allocation = false;
    bool ok = allocation_err == ESP_ERR_NO_MEM &&
              s_obd_log_queue == NULL && s_obd_log_queue_storage == NULL &&
              strstr(s_test_log_output, "Could not allocate") != NULL;

    s_test_log_output[0] = '\0';
    s_test_log_output_length = 0U;
    s_test_log_fail_task = true;
    const esp_err_t task_err = obd_log_start();
    s_test_log_fail_task = false;
    ok = ok && task_err == ESP_ERR_NO_MEM &&
         s_obd_log_queue == NULL && s_obd_log_queue_storage == NULL &&
         strstr(s_test_log_output, "Could not allocate diagnostic log task") != NULL;

    s_test_log_output[0] = '\0';
    s_test_log_output_length = 0U;
    obd_log_deferred(ESP_LOG_INFO, "PID 0x%02X fallback", 0x05);
    esp_log_set_vprintf(previous_output);
    ok = ok && strstr(s_test_log_output, "PID 0x05 fallback") != NULL &&
         !obd_log_is_pending();

    const esp_err_t err = obd_log_create_queue(OBD_LOG_QUEUE_LENGTH, &s_obd_log_queue_control,
                                              &s_obd_log_queue_storage,
                                              &s_obd_log_queue);
    if (err != ESP_OK) {
        esp_log_level_set(TAG, previous_level);
        return false;
    }
    ok = ok && esp_ptr_external_ram(s_obd_log_queue_storage) &&
         esp_ptr_internal(&s_obd_log_queue_control);
    const uint32_t started = esp_log_timestamp();
    char name[] = "coolant";
    obd_log_deferred(ESP_LOG_INFO, "PID 0x%02X %s", 0x05, name);
    name[0] = 'X';
    obd_log_deferred(ESP_LOG_WARN, "DID 0x%04X NRC=0x%02X", 0x11BD, 0x31);
    const uint32_t finished = esp_log_timestamp();

    obd_log_message_t message;
    ok = ok && obd_log_is_pending();
    if (xQueueReceive(s_obd_log_queue, &message, 0) == pdTRUE) {
        ok = ok && message.level == ESP_LOG_INFO &&
             strcmp(message.message, "PID 0x05 coolant") == 0 &&
             (uint32_t)(message.timestamp - started) <= (uint32_t)(finished - started);
        obd_log_complete();
    } else {
        ok = false;
    }
    ok = ok && obd_log_is_pending();
    if (xQueueReceive(s_obd_log_queue, &message, 0) == pdTRUE) {
        ok = ok && message.level == ESP_LOG_WARN &&
             strcmp(message.message, "DID 0x11BD NRC=0x31") == 0;
        obd_log_complete();
    } else {
        ok = false;
    }
    ok = ok && !obd_log_is_pending() && s_obd_log_pending_peak == 2U;

    for (unsigned i = 0U; i < OBD_LOG_QUEUE_LENGTH; ++i) {
        obd_log_deferred(ESP_LOG_INFO, "sequence %u", i);
    }
    ok = ok && uxQueueMessagesWaiting(s_obd_log_queue) == OBD_LOG_QUEUE_LENGTH &&
         obd_log_pending_count() == OBD_LOG_QUEUE_LENGTH &&
         s_obd_log_pending_peak == OBD_LOG_QUEUE_LENGTH;
    for (unsigned i = 0U; i < OBD_LOG_QUEUE_LENGTH; ++i) {
        char expected[32];
        (void)snprintf(expected, sizeof(expected), "sequence %u", i);
        if (xQueueReceive(s_obd_log_queue, &message, 0) == pdTRUE) {
            ok = ok && strcmp(message.message, expected) == 0;
            obd_log_complete();
        } else {
            ok = false;
        }
    }
    ok = ok && !obd_log_is_pending();
    const bool first_warning = obd_log_record_full(1000000LL);
    const bool repeated_warning = obd_log_record_full(1000001LL);
    const bool later_warning = obd_log_record_full(6000000LL);
    ok = ok && first_warning && !repeated_warning && later_warning &&
         s_obd_log_full_events == 3U;
    vQueueDelete(s_obd_log_queue);
    s_obd_log_queue = NULL;
    heap_caps_free(s_obd_log_queue_storage);
    s_obd_log_queue_storage = NULL;
    portENTER_CRITICAL(&s_obd_log_lock);
    s_obd_log_pending = 0U;
    s_obd_log_pending_peak = 0U;
    portEXIT_CRITICAL(&s_obd_log_lock);
    s_obd_log_full_events = 0U;
    s_obd_log_last_full_warning_us = 0;
    esp_log_level_set(TAG, previous_level);
    return ok;
}
#endif

static void format_hex_bytes(const uint8_t *data, size_t length, char *buffer,
                             size_t buffer_len);
static void obd_client_did_scan_handle_event(uint8_t ecu_index,
                                             const uds_event_t *event);
static void did_poll_handle_event(uint8_t ecu_index, const uds_event_t *event,
                                  int64_t response_us);
static void did_poll_arm_after_identity(void);
static void did_poll_reset(void);
static void safe_copy_string(char *dest, size_t dest_size, const char *src)
{
    if (dest == NULL || dest_size == 0U) {
        return;
    }
    dest[0] = '\0';
    if (src == NULL) {
        return;
    }
    const size_t max_len = dest_size - 1U;
    if (max_len == 0U) {
        return;
    }
    const size_t copy_len = (strnlen(src, max_len + 1U) > max_len) ? max_len : strnlen(src, max_len + 1U);
    memcpy(dest, src, copy_len);
    dest[copy_len] = '\0';
}

static obd_pid_status_t s_pid_status[256];

#define OBD_LATENCY_SAMPLE_COUNT 20U

typedef struct {
    uint32_t duration_us;
    bool timeout;
} obd_latency_sample_t;

typedef struct {
    obd_latency_sample_t samples[OBD_LATENCY_SAMPLE_COUNT];
    uint8_t count;
    uint8_t next;
    double ema_us;
    uint32_t completions;
    uint32_t timeouts;
} obd_latency_stats_t;

typedef struct {
    uint64_t total_us;
    uint32_t max_us;
    uint32_t count;
} obd_stage_timing_t;

typedef struct {
    obd_stage_timing_t pid_publish;
    obd_stage_timing_t pid_after_publish;
    obd_stage_timing_t did_before_handler;
    obd_stage_timing_t did_publish;
    obd_stage_timing_t did_after_publish;
    obd_stage_timing_t completion_to_tx;
} obd_stage_timings_t;

typedef struct {
    bool valid;
    bool ecu_known;
    bool extended_id;
    uint8_t pid;
    uint32_t ecu_id;
    int64_t sent_us;
    int64_t expires_us;
} obd_late_response_t;

static obd_latency_stats_t s_mode01_latency;
static obd_latency_stats_t s_uds22_latency;
static obd_latency_stats_t s_uds_pending_latency;
static obd_late_response_t s_late_response;
static int64_t s_timeout_floor_us;
static uint8_t s_timeout_floor_successes;
static int64_t s_scheduler_log_started_us;
static uint32_t s_scheduler_log_completions;
static obd_stage_timings_t s_stage_timings;
static int64_t s_timing_last_completion_us;

#define OBD_REQUEST_ID_STANDARD    0x7DFU
#define OBD_REQUEST_ID_EXTENDED    0x18DB33F1U
#define OBD_RESPONSE_ID_FIRST      0x7E8U
#define OBD_RESPONSE_ID_LAST       0x7EFU
#define OBD_MODE_CURRENT_DATA      0x01U
#define OBD_PID_COOLANT_TEMP       0x05U
#define OBD_PID_ENGINE_RPM         0x0CU
#define OBD_DISCOVERY_PID          0x00U
#ifndef CONFIG_OBD_INTER_REQUEST_GAP_MS
#define CONFIG_OBD_INTER_REQUEST_GAP_MS 0
#endif
#define OBD_INTER_REQUEST_GAP_US \
    ((int64_t)CONFIG_OBD_INTER_REQUEST_GAP_MS * 1000LL)
#define OBD_RESPONSE_TIMEOUT_MIN_US 200000LL
#define OBD_RESPONSE_TIMEOUT_MAX_US 600000LL
#define OBD_LATENCY_EMA_ALPHA 0.2
#define OBD_LATE_RESPONSE_WINDOW_US 1000000LL
#define OBD_TCU_DISCOVERY_SILENCE_LIMIT 1U
#define OBD_TIMEOUT_FLOOR_SUCCESS_RESET_COUNT 3U
#define OBD_SCHEDULER_LOG_PERIOD_US 5000000LL
#define CAN_DISCOVERY_LISTEN_US    1800000LL
#define CAN_DISCOVERY_RETRY_US     5000000LL
#define CAN_DISCOVERY_VERIFY_ATTEMPTS 2U
#define OBD_MAX_RX_FRAMES_PER_STEP  32
#define OBD_MAX_CONSECUTIVE_MISSES  3U
#define OBD_LINK_SILENCE_US       3000000LL
#define OBD_RX_STATS_MAX_UNIQUE_IDS 32U
#define OBD_RX_OVERFLOW_POLL_US     50000LL
#define OBD_ECU_COUNT              10U
#define OBD_STANDARD_ECU_COUNT      8U
#define OBD_BMW_DME_CHANNEL         8U
#define OBD_BMW_EGS_CHANNEL         9U
#define OBD_PID_PAGE_SIZE            0x20U
#define OBD_MAX_DISCOVERY_BASE       0xE0U
#define OBD_TX_ERROR_RETRY_US     250000LL
#define OBD_IDENTITY_SILENCE_LIMIT 3U
#define OBD_MANUAL_DRAIN_TIMEOUT_US 5000000LL
#define OBD_MANUAL_QUIET_US 200000LL
#define OBD_MANUAL_IDLE_US 120000000LL

static uint64_t s_uds_request_started_us[OBD_ECU_COUNT];
static uint8_t s_uds_request_service[OBD_ECU_COUNT];
static uint32_t s_scheduler_total_completions;

#if defined(CONFIG_OBD_ACTIVE_TX) && CONFIG_OBD_ACTIVE_TX
#define OBD_ACTIVE_TX_ENABLED 1
#else
#define OBD_ACTIVE_TX_ENABLED 0
#endif

#if OBD_ACTIVE_TX_ENABLED
#define OBD_SCHEDULER_ENABLED 1
#else
#define OBD_SCHEDULER_ENABLED 0
#endif

static bool s_started;
static portMUX_TYPE s_manual_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_manual_requested;
static bool s_manual_active;
static bool s_manual_draining;
static bool s_manual_releasing;
static bool s_manual_can_busy;
static int64_t s_manual_last_activity_us;
static int64_t s_manual_drain_start_us;
static int64_t s_manual_idle_since_us;
static esp_log_level_t s_manual_saved_log_level;
static bool s_polling_enabled;
static bool s_pid_polling_enabled = true;

void obd_client_manual_mode_request(bool enable)
{
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_manual_lock);
    s_manual_requested = enable;
    if (enable) s_manual_last_activity_us = now_us;
    portEXIT_CRITICAL(&s_manual_lock);
}

obd_manual_status_t obd_client_manual_mode_status(void)
{
    portENTER_CRITICAL(&s_manual_lock);
    const obd_manual_status_t status = s_manual_active
        ? ((s_manual_requested && !s_manual_releasing) ? OBD_MANUAL_ACTIVE : OBD_MANUAL_RELEASING)
        : ((s_manual_requested || s_manual_draining) ? OBD_MANUAL_PENDING : OBD_MANUAL_AUTO);
    portEXIT_CRITICAL(&s_manual_lock);
    return status;
}

bool obd_client_manual_can_begin(void)
{
    portENTER_CRITICAL(&s_manual_lock);
    const bool allowed = s_manual_active && s_manual_requested &&
                         !s_manual_releasing && !s_manual_can_busy;
    if (allowed) s_manual_can_busy = true;
    portEXIT_CRITICAL(&s_manual_lock);
    return allowed;
}

void obd_client_manual_can_end(void)
{
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_manual_lock);
    s_manual_last_activity_us = now_us;
    s_manual_can_busy = false;
    portEXIT_CRITICAL(&s_manual_lock);
}

void obd_client_manual_mode_touch(void)
{
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_manual_lock);
    if (s_manual_active) s_manual_last_activity_us = now_us;
    portEXIT_CRITICAL(&s_manual_lock);
}

static bool manual_mode_blocks_new_requests(void)
{
    return obd_client_manual_mode_status() != OBD_MANUAL_AUTO;
}

static bool s_waiting_for_response;
static bool s_vehicle_identification_started;
static bool s_vehicle_identification_pending;
static size_t s_vehicle_identity_queue_index;
static bool s_auto_identity_attempted;
static bool s_vehicle_vin_stage_done;
static bool s_vehicle_vin_fallback_pending;
static bool s_vehicle_identity_waiting;
static bool s_vehicle_uds_silent;
static uint8_t s_vehicle_identity_active_ecu_index;
static uint8_t s_vehicle_identity_vin_route_index;
static uint8_t s_vehicle_identity_service;
static uint16_t s_vehicle_identity_current_did;
static uint8_t s_vehicle_identity_timeouts;
static int64_t s_vehicle_identity_next_tx_retry_us;
static size_t s_vehicle_info_pid_index;
static bool s_vehicle_info_pid_waiting;
static did_fuel_t s_vehicle_fuel;
static uint8_t s_mode09_support_bytes[8];
static uint8_t s_requested_pid;
static int64_t s_next_request_us;
static int64_t s_request_sent_us;
static int64_t s_last_obd_response_us;
static uint32_t s_consecutive_misses;
static uint32_t s_raw_frames_logged;
static uint32_t s_successful_rpm_responses;
static uint32_t s_successful_coolant_responses;
static int64_t s_last_diag_attempt_us;
static int64_t s_last_diag_success_us;
static int64_t s_last_rx_error_log_us;
static uint32_t s_rx_error_count;
static int64_t s_last_overflow_poll_us;
static int64_t s_last_overflow_log_us;
static int64_t s_last_overflow_error_log_us;
static uint32_t s_last_rx_missed_count;
static uint32_t s_last_rx_overrun_count;
static uint32_t s_last_rx_handoff_dropped_count;
static uint32_t s_total_rx_frames;
static uint32_t s_rx_frames_since_diag;
static bool s_have_last_rx_frame;
static bool s_last_rx_extended;
static uint32_t s_last_rx_id;
static uint8_t s_last_rx_dlc;
static uint32_t s_unique_ids_count;
static bool s_unique_ids_table_full;
static obd_vehicle_identity_t s_vehicle_identity;
static can_bus_config_t s_can_config;
static can_discovery_t s_can_discovery;
static uint32_t s_candidate_bus_error_count;
static uint8_t s_verify_timeouts;
static struct {
    bool baseline_valid;
    can_diagnostics_t baseline;
    uint32_t response_frames;
    can_frame_t last_response_frame;
} s_verify_diagnostics;
static bool s_can_discovery_enabled;
static int64_t s_candidate_deadline_us;
static int64_t s_discovery_retry_us;
static uds_client_t s_uds[OBD_ECU_COUNT];
static uds_event_t s_uds_event;
static uint32_t s_uds_rx_ids[OBD_ECU_COUNT];
static bool s_uds_channel_used[OBD_ECU_COUNT];
static bool s_pid_source_valid[256];
static uint32_t s_pid_source_id[256];
static bool s_pid_source_extended[256];
static bool s_pid_was_focused[256];
static uint8_t s_discovery_base;
static bool s_discovery_complete;
static bool s_discovery_response_seen;
static bool s_discovery_has_continuation;
static int64_t s_discovery_collect_until_us;
static int64_t s_next_due_us[256];
static uint32_t s_last_scheduler_lag_us;
static struct {
    uint32_t id;
    bool extended;
    bool used;
} s_unique_ids[OBD_RX_STATS_MAX_UNIQUE_IDS];

typedef enum {
    OBD_DID_SCAN_STATE_IDLE = 0,
    OBD_DID_SCAN_STATE_RUNNING,
    OBD_DID_SCAN_STATE_COMPLETED,
    OBD_DID_SCAN_STATE_ERROR,
} obd_did_scan_status_t;

typedef struct {
    bool active;
    obd_did_scan_status_t state;
    uint8_t ecu_index;
    diag_ecu_role_t role;
    const uds_did_descriptor_t *queue[512];
    size_t queue_count;
    size_t queue_index;
    uint16_t current_did;
    bool waiting_for_response;
    int64_t request_sent_us;
    int64_t next_retry_us;
    uint32_t positive_count;
    uint32_t negative_count;
    uint32_t timeout_count;
    uint32_t error_count;
    uint32_t total_count;
    bool allow_experimental;
    char profile_id[64];
    bool fs_ready;
    FILE *session_file;
    char session_path[128];
    int64_t session_started_us;
} obd_did_scan_state_t;

static obd_did_scan_state_t s_did_scan;
/* Kept outside s_did_scan because each ECU phase resets the scan state. */
static uint32_t s_did_scan_session_counter;
static bool s_did_scan_powertrain_active;
static uint8_t s_did_scan_powertrain_phase;
static bool s_did_scan_requested;

typedef enum {
    DID_POLL_PHASE_IDLE = 0,
    DID_POLL_PHASE_DISCOVERY, /* round 1: ask every candidate DID once */
    DID_POLL_PHASE_ACTIVE,    /* only DIDs the ECU did not reject with NRC 0x31 */
} did_poll_phase_t;

#define DID_DISCOVERY_MAX_INTERLEAVED_REQUESTS 2U

static struct {
    did_poll_phase_t phase;
    did_poll_set_t set;
    did_brand_t brand;
    uint8_t engine_ecu_index;
    uint8_t transmission_ecu_index;
    uint8_t ecu_index;
    int current;
    bool waiting;
    bool last_was_did;
    uint8_t requests_since_discovery_probe;
    bool transmission_responded;
    uint8_t transmission_silent_count;
    uint8_t previous_focus_count;
    uint32_t previous_focus_keys[VEHICLE_UI_FOCUS_MAX_METRICS];
    bool last_selected_valid;
    bool last_selected_did;
    uint32_t last_selected_key;
    uint8_t last_selected_priority;
    int64_t sent_us;
    int64_t next_tx_retry_us;
    uint32_t positive_count;
} s_dp;

#if OBD_ACTIVE_TX_ENABLED || (defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS)
static bool scheduler_choose_did(bool pid_ready, bool pid_primary,
                                 bool did_ready, bool did_primary,
                                 bool discovery_probe_due, bool last_was_did);
static void did_poll_record_interleaved_request(bool discovery_probe);
#endif

static int64_t mode01_response_timeout_us(void)
{
    int64_t timeout_us = (int64_t)(s_mode01_latency.ema_us * 4.0);
    if (timeout_us < OBD_RESPONSE_TIMEOUT_MIN_US) {
        timeout_us = OBD_RESPONSE_TIMEOUT_MIN_US;
    } else if (timeout_us > OBD_RESPONSE_TIMEOUT_MAX_US) {
        timeout_us = OBD_RESPONSE_TIMEOUT_MAX_US;
    }
    if (s_timeout_floor_us > timeout_us) timeout_us = s_timeout_floor_us;
    return timeout_us;
}

static void latency_stats_add(obd_latency_stats_t *stats, int64_t duration_us,
                              bool timeout)
{
    if (stats == NULL) return;
    if (duration_us < 0) duration_us = 0;
    if (duration_us > UINT32_MAX) duration_us = UINT32_MAX;
    const uint32_t sample_us = (uint32_t)duration_us;
    stats->samples[stats->next] = (obd_latency_sample_t) {
        .duration_us = sample_us,
        .timeout = timeout,
    };
    stats->next = (uint8_t)((stats->next + 1U) % OBD_LATENCY_SAMPLE_COUNT);
    if (stats->count < OBD_LATENCY_SAMPLE_COUNT) ++stats->count;
    if (stats->ema_us == 0.0) {
        stats->ema_us = (double)sample_us;
    } else {
        stats->ema_us += OBD_LATENCY_EMA_ALPHA *
                         ((double)sample_us - stats->ema_us);
    }
    ++stats->completions;
    if (timeout) ++stats->timeouts;
}

static uint32_t latency_stats_p95_us(const obd_latency_stats_t *stats)
{
    if (stats == NULL || stats->count == 0U) return 0U;
    uint32_t sorted[OBD_LATENCY_SAMPLE_COUNT];
    for (uint8_t i = 0U; i < stats->count; ++i) {
        sorted[i] = stats->samples[i].duration_us;
    }
    for (uint8_t i = 1U; i < stats->count; ++i) {
        const uint32_t value = sorted[i];
        uint8_t j = i;
        while (j > 0U && sorted[j - 1U] > value) {
            sorted[j] = sorted[j - 1U];
            --j;
        }
        sorted[j] = value;
    }
    const uint8_t index = (uint8_t)(((uint16_t)stats->count * 95U + 99U) /
                                    100U - 1U);
    return sorted[index];
}

static uint8_t latency_stats_timeout_percent(const obd_latency_stats_t *stats)
{
    if (stats == NULL || stats->count == 0U) return 0U;
    uint8_t timeouts = 0U;
    for (uint8_t i = 0U; i < stats->count; ++i) {
        if (stats->samples[i].timeout) ++timeouts;
    }
    return (uint8_t)(((uint16_t)timeouts * 100U) / stats->count);
}

static void stage_timing_add(obd_stage_timing_t *timing, int64_t start_us,
                             int64_t end_us)
{
    if (start_us <= 0 || end_us < start_us) return;
    const uint64_t elapsed_us = (uint64_t)(end_us - start_us);
    const uint32_t sample_us = elapsed_us > UINT32_MAX
        ? UINT32_MAX : (uint32_t)elapsed_us;
    timing->total_us += sample_us;
    if (sample_us > timing->max_us) timing->max_us = sample_us;
    ++timing->count;
}

static double stage_timing_avg_ms(const obd_stage_timing_t *timing)
{
    return timing->count == 0U ? 0.0 :
        (double)timing->total_us / (double)timing->count / 1000.0;
}

static void stage_timing_request_sent(int64_t start_us)
{
    stage_timing_add(&s_stage_timings.completion_to_tx,
                     s_timing_last_completion_us, start_us);
    s_timing_last_completion_us = 0;
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_stage_timing(void)
{
    obd_stage_timing_t timing = {0};
    stage_timing_add(&timing, 1000, 4000);
    stage_timing_add(&timing, 5000, 6000);
    stage_timing_add(&timing, 0, 10000);
    stage_timing_add(&timing, 10000, 9000);
    bool ok = timing.count == 2U && timing.total_us == 4000U &&
              timing.max_us == 3000U && stage_timing_avg_ms(&timing) == 2.0;

    const obd_stage_timings_t saved = s_stage_timings;
    const int64_t saved_completion = s_timing_last_completion_us;
    memset(&s_stage_timings, 0, sizeof(s_stage_timings));
    s_timing_last_completion_us = 100000;
    stage_timing_request_sent(145000);
    stage_timing_request_sent(150000);
    ok = ok && s_stage_timings.completion_to_tx.count == 1U &&
         s_stage_timings.completion_to_tx.total_us == 45000U &&
         s_timing_last_completion_us == 0;
    s_stage_timings = saved;
    s_timing_last_completion_us = saved_completion;
    return ok;
}
#endif

static void scheduler_request_completed(int64_t completed_us)
{
#if OBD_SCHEDULER_ENABLED
    s_next_request_us = completed_us + OBD_INTER_REQUEST_GAP_US;
#else
    (void)completed_us;
#endif
    s_timing_last_completion_us = completed_us;
    ++s_scheduler_total_completions;
}

static void mode01_request_completed(int64_t completed_us, bool timeout,
                                     int64_t timeout_used_us,
                                     bool successful_response)
{
    latency_stats_add(&s_mode01_latency,
                      timeout ? timeout_used_us :
                                completed_us - s_request_sent_us,
                      timeout);
    scheduler_request_completed(completed_us);
    if (timeout) {
        int64_t timeout_floor = (int64_t)(timeout_used_us * 1.5);
        if (timeout_floor > OBD_RESPONSE_TIMEOUT_MAX_US) {
            timeout_floor = OBD_RESPONSE_TIMEOUT_MAX_US;
        }
        s_timeout_floor_us = timeout_floor;
        s_timeout_floor_successes = 0U;
    } else if (successful_response && s_timeout_floor_us > 0) {
        if (++s_timeout_floor_successes >= OBD_TIMEOUT_FLOOR_SUCCESS_RESET_COUNT) {
            s_timeout_floor_us = 0;
            s_timeout_floor_successes = 0U;
        }
    }
}

static void arm_late_response(uint8_t pid, int64_t now_us)
{
    obd_late_response_t *late = &s_late_response;
    late->valid = s_pid_source_valid[pid];
    late->pid = pid;
    late->sent_us = s_request_sent_us;
    late->expires_us = now_us + OBD_LATE_RESPONSE_WINDOW_US;
    late->ecu_known = s_pid_source_valid[pid];
    late->ecu_id = s_pid_source_id[pid];
    late->extended_id = s_pid_source_extended[pid];
}

static bool is_late_response(uint8_t pid, const can_frame_t *frame, int64_t now_us)
{
    if (frame == NULL || (s_waiting_for_response && s_requested_pid == pid)) {
        return false;
    }
    const obd_late_response_t *late = &s_late_response;
    return late->valid && late->ecu_known && late->pid == pid &&
           now_us <= late->expires_us && late->ecu_id == frame->id &&
           late->extended_id == frame->extended;
}

static void accept_late_response(uint8_t pid, int64_t now_us)
{
    obd_late_response_t *late = &s_late_response;
    latency_stats_add(&s_mode01_latency, now_us - late->sent_us, false);
    scheduler_request_completed(now_us);
    late->valid = false;
    s_pid_status[pid].last_success_us = now_us;
    s_pid_status[pid].last_error = OBD_PID_ERROR_NONE;
    s_consecutive_misses = 0U;
    if (s_timeout_floor_us > 0 &&
        ++s_timeout_floor_successes >= OBD_TIMEOUT_FLOOR_SUCCESS_RESET_COUNT) {
        s_timeout_floor_us = 0;
        s_timeout_floor_successes = 0U;
    }
}

static bool focus_contains_key(const uint32_t *keys, uint8_t count, uint32_t key)
{
    for (uint8_t i = 0U; i < count; ++i) {
        if (keys[i] == key) return true;
    }
    return false;
}

static bool focus_contains_primary_metric(const vehicle_ui_focus_t *focus,
                                          uint32_t key)
{
    return focus != NULL && focus->active &&
           focus_contains_key(focus->metric_keys, focus->metric_count, key);
}

static bool focus_contains_auxiliary_metric(const vehicle_ui_focus_t *focus,
                                            uint32_t key)
{
    return focus != NULL && focus->active &&
           focus_contains_key(focus->auxiliary_keys,
                              focus->auxiliary_count, key);
}

static void track_uds_request(uint8_t ecu_index, esp_err_t result,
                              uint8_t service, uint64_t sent_us)
{
    if (ecu_index >= OBD_ECU_COUNT || result != ESP_OK) return;
    stage_timing_request_sent(esp_timer_get_time());
    s_uds_request_started_us[ecu_index] = sent_us;
    s_uds_request_service[ecu_index] = service;
}

static void record_uds_event_timing(uint8_t ecu_index, const uds_event_t *event,
                                    int64_t now_us)
{
    if (ecu_index >= OBD_ECU_COUNT || event == NULL ||
        s_uds_request_started_us[ecu_index] == 0U) return;
    if (event->type == UDS_EVENT_RESPONSE_PENDING) {
        latency_stats_add(&s_uds_pending_latency,
                          now_us - (int64_t)s_uds_request_started_us[ecu_index],
                          false);
        s_uds_request_started_us[ecu_index] = (uint64_t)now_us;
        return;
    }
    if (event->type != UDS_EVENT_RESPONSE &&
        event->type != UDS_EVENT_NEGATIVE_RESPONSE &&
        event->type != UDS_EVENT_ERROR) return;

    if (s_uds_request_service[ecu_index] == 0x22U) {
        latency_stats_add(&s_uds22_latency,
                          now_us - (int64_t)s_uds_request_started_us[ecu_index],
                          event->type == UDS_EVENT_ERROR &&
                          event->error == UDS_ERROR_TIMEOUT);
    }
    s_uds_request_started_us[ecu_index] = 0U;
    s_uds_request_service[ecu_index] = 0U;
    scheduler_request_completed(now_us);
}

static void scheduler_log_stats(int64_t now_us)
{
    if (s_scheduler_log_started_us == 0) {
        s_scheduler_log_started_us = now_us;
        s_scheduler_log_completions = s_scheduler_total_completions;
        return;
    }
    const int64_t elapsed_us = now_us - s_scheduler_log_started_us;
    if (elapsed_us < OBD_SCHEDULER_LOG_PERIOD_US) return;

    const double tps = (double)(s_scheduler_total_completions -
                                s_scheduler_log_completions) * 1000000.0 /
                       (double)elapsed_us;
    vehicle_ui_focus_t focus = {0};
    vehicle_ui_get_focus(&focus);
    unsigned aging_visible = 0U;
    unsigned stale_visible = 0U;
    unsigned page_pid_count = 0U;
    unsigned page_did_count = 0U;
    unsigned page_metrics_due = 0U;
    for (uint8_t i = 0U; focus.active && i < focus.metric_count; ++i) {
        const uint32_t key = focus.metric_keys[i];
        if (vehicle_ui_focus_key_is_pid(key)) {
            const uint8_t pid = vehicle_ui_focus_key_to_pid(key);
            ++page_pid_count;
            if (parameter_manager_any_ecu_supports(pid) &&
                (s_next_due_us[pid] == 0 || s_next_due_us[pid] <= now_us)) {
                ++page_metrics_due;
            }
            parameter_value_t value;
            if (!s_pid_source_valid[pid] ||
                !parameter_manager_get_value(s_pid_source_id[pid],
                                             s_pid_source_extended[pid],
                                             pid, &value) ||
                value.timestamp_us <= 0 || now_us < value.timestamp_us) continue;
            const int64_t age_us = now_us - value.timestamp_us;
            const uint32_t interval_ms =
                parameter_manager_effective_interval_ms(pid);
            if (age_us >= parameter_stale_after_us(interval_ms)) ++stale_visible;
            else if (age_us >= parameter_aging_after_us(interval_ms)) ++aging_visible;
            continue;
        }

        ++page_did_count;
        for (size_t j = 0U; j < s_dp.set.count; ++j) {
            const did_poll_entry_t *entry = &s_dp.set.entries[j];
            if (entry->descriptor == NULL ||
                did_poll_key(entry->descriptor) != key) continue;
            if ((entry->state == DID_POLL_SUPPORTED ||
                 entry->state == DID_POLL_NOT_READY) &&
                entry->next_due_us <= now_us) {
                ++page_metrics_due;
            } else if (entry->state == DID_POLL_UNTESTED &&
                       s_dp.phase == DID_POLL_PHASE_DISCOVERY) {
                ++page_metrics_due;
            }
            if (entry->last_positive_us > 0 &&
                now_us >= entry->last_positive_us) {
                const int64_t age_us = now_us - entry->last_positive_us;
                if (age_us >= parameter_stale_after_us(entry->interval_ms)) {
                    ++stale_visible;
                } else if (age_us >= parameter_aging_after_us(entry->interval_ms)) {
                    ++aging_visible;
                }
            }
            break;
        }
    }

    const unsigned did_untested =
        (unsigned)did_poll_count(&s_dp.set, DID_POLL_UNTESTED);
    const unsigned did_supported =
        (unsigned)did_poll_count(&s_dp.set, DID_POLL_SUPPORTED);
    const unsigned did_not_ready =
        (unsigned)did_poll_count(&s_dp.set, DID_POLL_NOT_READY);
    const unsigned did_excluded =
        (unsigned)did_poll_count(&s_dp.set, DID_POLL_EXCLUDED);
    const unsigned did_skipped =
        (unsigned)did_poll_count(&s_dp.set, DID_POLL_SKIPPED);
    char last_selected[24] = "NONE";
    if (s_dp.last_selected_valid) {
        if (s_dp.last_selected_did) {
            (void)snprintf(last_selected, sizeof(last_selected), "DID:0x%04X",
                           (unsigned)(s_dp.last_selected_key & 0xFFFFU));
        } else {
            (void)snprintf(last_selected, sizeof(last_selected), "PID:0x%02X",
                           (unsigned)(s_dp.last_selected_key & 0xFFU));
        }
    }
    const char *selected_priority = !s_dp.last_selected_valid ? "NONE" :
        s_dp.last_selected_priority == 0U ? "PAGE" :
        s_dp.last_selected_priority == 1U ? "AUX" : "BACKGROUND";
    vehicle_ui_update_timing_t ui_timing = {0};
    vehicle_ui_take_update_timing(&ui_timing);
    const double ui_avg_ms = ui_timing.count > 0U
        ? (double)ui_timing.total_us / (double)ui_timing.count / 1000.0 : 0.0;
    const obd_stage_timings_t stage = s_stage_timings;
    memset(&s_stage_timings, 0, sizeof(s_stage_timings));
    obd_log_deferred(ESP_LOG_INFO,
             "[SCHED] tps=%.2f lat_ema=%.1fms lat_p95=%.1fms timeout_pct=%u uds22_ema=%.1fms uds22_p95=%.1fms uds78_p95=%.1fms ui_avg=%.1fms ui_max=%.1fms ui_samples=%u pid_pub=%.1f/%.1f/%u pid_tail=%.1f/%.1f/%u did_pre=%.1f/%.1f/%u did_pub=%.1f/%.1f/%u did_tail=%.1f/%.1f/%u done_tx=%.1f/%.1f/%u page_metrics=%u page_pid_count=%u page_did_count=%u page_metrics_due=%u did_untested=%u did_supported=%u did_not_ready=%u did_excluded=%u did_skipped=%u aging_visible=%u stale_visible=%u last_selected=%s last_selected_priority=%s log_q=%u/%u log_pending=%lu log_pending_peak=%lu log_full=%lu",
             tps, s_mode01_latency.ema_us / 1000.0,
             (double)latency_stats_p95_us(&s_mode01_latency) / 1000.0,
             (unsigned)latency_stats_timeout_percent(&s_mode01_latency),
             s_uds22_latency.ema_us / 1000.0,
             (double)latency_stats_p95_us(&s_uds22_latency) / 1000.0,
             (double)latency_stats_p95_us(&s_uds_pending_latency) / 1000.0,
             ui_avg_ms, (double)ui_timing.max_us / 1000.0,
             (unsigned)ui_timing.count,
             stage_timing_avg_ms(&stage.pid_publish),
             (double)stage.pid_publish.max_us / 1000.0, (unsigned)stage.pid_publish.count,
             stage_timing_avg_ms(&stage.pid_after_publish),
             (double)stage.pid_after_publish.max_us / 1000.0, (unsigned)stage.pid_after_publish.count,
             stage_timing_avg_ms(&stage.did_before_handler),
             (double)stage.did_before_handler.max_us / 1000.0, (unsigned)stage.did_before_handler.count,
             stage_timing_avg_ms(&stage.did_publish),
             (double)stage.did_publish.max_us / 1000.0, (unsigned)stage.did_publish.count,
             stage_timing_avg_ms(&stage.did_after_publish),
             (double)stage.did_after_publish.max_us / 1000.0, (unsigned)stage.did_after_publish.count,
             stage_timing_avg_ms(&stage.completion_to_tx),
             (double)stage.completion_to_tx.max_us / 1000.0, (unsigned)stage.completion_to_tx.count,
             (unsigned)(focus.active ? focus.metric_count : 0U),
             page_pid_count, page_did_count,
             page_metrics_due, did_untested, did_supported, did_not_ready,
             did_excluded, did_skipped, aging_visible, stale_visible,
             last_selected, selected_priority,
             s_obd_log_queue != NULL ? (unsigned)uxQueueMessagesWaiting(s_obd_log_queue) : 0U,
             s_obd_log_queue != NULL ? OBD_LOG_QUEUE_LENGTH : 0U,
             (unsigned long)obd_log_pending_count(),
             (unsigned long)s_obd_log_pending_peak,
             (unsigned long)s_obd_log_full_events);
    s_scheduler_log_started_us = now_us;
    s_scheduler_log_completions = s_scheduler_total_completions;
}

/* Identity DIDs queried by the dedicated V command; D skips these duplicates. */
static const uint16_t s_vehicle_identity_dids[] = {
    0xF190U, 0xF187U, 0xF189U, 0xF191U, 0xF1A3U,
    0xF197U, 0xF1ADU, 0xF19EU, 0xF1A2U,
    0xF1AAU, 0xF17CU, 0xF1F4U, 0xF1A5U, 0xF804U, 0xF806U,
};

static const char *obd_did_scan_state_name(obd_did_scan_status_t state)
{
    switch (state) {
    case OBD_DID_SCAN_STATE_IDLE:
        return "IDLE";
    case OBD_DID_SCAN_STATE_RUNNING:
        return "RUNNING";
    case OBD_DID_SCAN_STATE_COMPLETED:
        return "COMPLETED";
    case OBD_DID_SCAN_STATE_ERROR:
        return "ERROR";
    default:
        return "UNKNOWN";
    }
}

static void obd_client_did_scan_close_session(void)
{
    if (s_did_scan.session_file != NULL) {
        fflush(s_did_scan.session_file);
        fclose(s_did_scan.session_file);
        s_did_scan.session_file = NULL;
    }
    if (s_did_scan.session_path[0] != '\0') {
        ESP_LOGI(TAG, "[OEM_DID_SCAN] session written to %s", s_did_scan.session_path);
    }
    s_did_scan.session_path[0] = '\0';
}

static bool obd_client_did_scan_prepare_session_file(const char *profile_id)
{
#if __has_include("esp_littlefs.h")
    static bool littlefs_registered = false;
    if (s_did_scan.fs_ready && s_did_scan.session_file != NULL) {
        return true;
    }
    if (!littlefs_registered) {
        const esp_vfs_littlefs_conf_t conf = {
            .base_path = "/littlefs",
            .partition_label = "littlefs",
            .format_if_mount_failed = false,
            .dont_mount = false,
        };
        esp_err_t err = esp_vfs_littlefs_register(&conf);
        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "[OEM_DID_SCAN] LittleFS registration failed: %s; logging to UART only",
                    esp_err_to_name(err));
            return false;
        }
        littlefs_registered = true;
    }
    if (mkdir("/littlefs", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "[OEM_DID_SCAN] Could not create /littlefs: %s", strerror(errno));
        return false;
    }
    if (mkdir("/littlefs/oem_did_scan", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "[OEM_DID_SCAN] Could not create /littlefs/oem_did_scan: %s", strerror(errno));
        return false;
    }

    const int64_t now_us = esp_timer_get_time();
    const uint32_t now_s = (uint32_t)(now_us / 1000000ULL);
    s_did_scan_session_counter += 1U;
    snprintf(s_did_scan.session_path, sizeof(s_did_scan.session_path),
             "/littlefs/oem_did_scan/session_%lu_%lu.txt",
             (unsigned long)now_s,
             (unsigned long)s_did_scan_session_counter);
    s_did_scan.session_file = fopen(s_did_scan.session_path, "w");
    if (s_did_scan.session_file == NULL) {
        s_did_scan.session_path[0] = '\0';
        return false;
    }
    s_did_scan.fs_ready = true;
    fprintf(s_did_scan.session_file,
            "[OEM_DID_SCAN_SESSION]\n"
            "PROFILE=%s\n"
            "STATE=%s\n"
            "STARTED_US=%lld\n",
            profile_id != NULL ? profile_id : "unknown",
            obd_did_scan_state_name(s_did_scan.state),
            (long long)now_us);
    fflush(s_did_scan.session_file);
    return true;
#else
    (void)profile_id;
    ESP_LOGW(TAG,
             "[OEM_DID_SCAN] LittleFS support is unavailable in this build; file logging disabled and UART logging remains active");
    return false;
#endif
}

static void obd_client_did_scan_append_record(const char *scope,
                                             uint16_t did,
                                             const uint8_t *tx_data,
                                             size_t tx_length,
                                             const uint8_t *rx_data,
                                             size_t rx_length,
                                             const char *status,
                                             uint8_t nrc,
                                             bool multiframe,
                                             int64_t duration_ms)
{
    if (s_did_scan.session_file == NULL) {
        return;
    }
    char tx_hex[64] = {0};
    char rx_hex[256] = {0};
    format_hex_bytes(tx_data, tx_length, tx_hex, sizeof(tx_hex));
    format_hex_bytes(rx_data, rx_length, rx_hex, sizeof(rx_hex));

    fprintf(s_did_scan.session_file,
            "[OEM_DID_SCAN]\n"
            "TIME=%lld\n"
            "ECU=%s\n"
            "CAN_FORMAT=%s\n"
            "BITRATE=%lu\n"
            "TX_CAN_ID=0x%0*X\n"
            "RX_CAN_ID=0x%0*X\n"
            "DID=0x%04X\n"
            "TX_UDS=[%s]\n"
            "RX_UDS=[%s]\n"
            "STATUS=%s\n"
            "NRC=0x%02X\n"
            "MULTI_FRAME=%s\n"
            "DATA_LENGTH=%zu\n"
            "DURATION_MS=%lld\n",
            (long long)(esp_timer_get_time() / 1000LL),
            oem_did_scan_role_name(s_did_scan.role),
            s_can_config.extended_ids ? "29BIT" : "11BIT",
            (unsigned long)(s_can_config.bitrate / 1000U),
            s_can_config.extended_ids ? 8 : 3,
            (unsigned) (s_uds[s_did_scan.ecu_index].transport.config.tx_id),
            s_can_config.extended_ids ? 8 : 3,
            (unsigned)(s_uds[s_did_scan.ecu_index].transport.config.rx_id),
            did,
            tx_hex,
            rx_hex,
            status,
            nrc,
            multiframe ? "YES" : "NO",
            rx_length,
            (long long)duration_ms);
    fflush(s_did_scan.session_file);
    (void)scope;
}

static bool obd_link_unresponsive(uint32_t misses, int64_t last_response_us,
                                  int64_t now_us)
{
    return misses >= OBD_MAX_CONSECUTIVE_MISSES &&
           (last_response_us == 0 || now_us - last_response_us >= OBD_LINK_SILENCE_US);
}

static void record_miss(const char *reason)
{
    s_waiting_for_response = false;
    s_requested_pid = 0U;
    ++s_consecutive_misses;
    obd_log_deferred(ESP_LOG_WARN, "%s (%lu/%u)", reason,
             (unsigned long)s_consecutive_misses,
             (unsigned)OBD_MAX_CONSECUTIVE_MISSES);

    if (s_can_discovery.phase == CAN_DISCOVERY_LOCKED &&
        obd_link_unresponsive(s_consecutive_misses, s_last_obd_response_us,
                              esp_timer_get_time())) {
        vehicle_ui_set_status("OBD REQUEST FAILED");
        ESP_LOGW(TAG, "OBD polling continues despite consecutive misses");
    }
}

static void record_pid_error(uint8_t pid, obd_pid_error_t error)
{
    ++s_pid_status[pid].error_count;
    s_pid_status[pid].last_error = error;
}

static bool pid_has_fresh_value(uint8_t pid, int64_t now_us)
{
    parameter_value_t value;
    if (s_pid_source_valid[pid] &&
        parameter_manager_get_value(s_pid_source_id[pid], s_pid_source_extended[pid],
                                    pid, &value) &&
        value.timestamp_us > 0 && now_us >= value.timestamp_us &&
        now_us - value.timestamp_us <
            parameter_stale_after_us(parameter_manager_effective_interval_ms(pid))) {
        return true;
    }
    return false;
}

static void publish_pid_failure(uint8_t pid, parameter_validity_t validity,
                                int64_t now_us)
{
    if (pid_has_fresh_value(pid, now_us)) return;
    vehicle_ui_update_parameter(pid, 0.0f, validity, now_us);
}

bool obd_client_get_pid_status(uint8_t pid, obd_pid_status_t *status)
{
    if (status == NULL) return false;
    *status = s_pid_status[pid];
    return status->last_request_us != 0 || status->last_success_us != 0 ||
           status->error_count != 0;
}

static void record_rx_statistics(const can_frame_t *frame)
{
    if (s_total_rx_frames == 0U) {
        vehicle_ui_set_status("CAN TRAFFIC DETECTED");
    }
    ++s_total_rx_frames;
    ++s_rx_frames_since_diag;
    s_have_last_rx_frame = true;
    s_last_rx_extended = frame->extended;
    s_last_rx_id = frame->id;
    s_last_rx_dlc = frame->dlc;

    for (uint32_t i = 0; i < s_unique_ids_count; ++i) {
        if (s_unique_ids[i].used && s_unique_ids[i].id == frame->id &&
            s_unique_ids[i].extended == frame->extended) {
            return;
        }
    }

    if (s_unique_ids_count < OBD_RX_STATS_MAX_UNIQUE_IDS) {
        s_unique_ids[s_unique_ids_count].id = frame->id;
        s_unique_ids[s_unique_ids_count].extended = frame->extended;
        s_unique_ids[s_unique_ids_count].used = true;
        ++s_unique_ids_count;
    } else {
        s_unique_ids_table_full = true;
    }
}

static void refresh_dashboard_catalog(void)
{
    static parameter_descriptor_t supported[128];
    size_t catalog_count = 0U;
    size_t supported_count = 0U;
    const parameter_descriptor_t *catalog = parameter_manager_catalog(&catalog_count);
    for (size_t i = 0; i < catalog_count; ++i) {
        if (supported_count >= sizeof(supported) / sizeof(supported[0])) {
            ESP_LOGW(TAG, "Dashboard catalog truncated at %u PIDs",
                     (unsigned)supported_count);
            break;
        }
        if (parameter_manager_any_ecu_supports(catalog[i].pid)) {
            supported[supported_count++] = catalog[i];
        }
    }
    vehicle_ui_set_catalog(supported, supported_count);
}

static bool can_discovery_is_idle(void)
{
    return s_can_discovery_enabled &&
           s_can_discovery.phase == CAN_DISCOVERY_EXHAUSTED;
}

static void poll_rx_queue_diagnostics(int64_t now_us)
{
    if (can_discovery_is_idle()) {
        return;
    }
    if (s_last_overflow_poll_us != 0 &&
        (now_us - s_last_overflow_poll_us) < OBD_RX_OVERFLOW_POLL_US) {
        return;
    }
    s_last_overflow_poll_us = now_us;

    can_diagnostics_t diagnostics = {0};
    esp_err_t err = can_read_diagnostics(&diagnostics);
    if (err != ESP_OK) {
        if (s_last_overflow_error_log_us == 0 ||
            (now_us - s_last_overflow_error_log_us) >= 1000000LL) {
            s_last_overflow_error_log_us = now_us;
            ESP_LOGW(TAG, "CAN queue diagnostics failed: %s", esp_err_to_name(err));
        }
        return;
    }

    const uint32_t missed_delta = diagnostics.rx_missed_count >= s_last_rx_missed_count
        ? diagnostics.rx_missed_count - s_last_rx_missed_count : diagnostics.rx_missed_count;
    const uint32_t overrun_delta = diagnostics.rx_overrun_count >= s_last_rx_overrun_count
        ? diagnostics.rx_overrun_count - s_last_rx_overrun_count : diagnostics.rx_overrun_count;
    const uint32_t handoff_delta =
        diagnostics.rx_handoff_dropped_count >= s_last_rx_handoff_dropped_count
        ? diagnostics.rx_handoff_dropped_count - s_last_rx_handoff_dropped_count
        : diagnostics.rx_handoff_dropped_count;
    s_last_rx_missed_count = diagnostics.rx_missed_count;
    s_last_rx_overrun_count = diagnostics.rx_overrun_count;
    s_last_rx_handoff_dropped_count = diagnostics.rx_handoff_dropped_count;

    if ((missed_delta != 0U || overrun_delta != 0U || handoff_delta != 0U) &&
        (s_last_overflow_log_us == 0 ||
        (now_us - s_last_overflow_log_us) >= 1000000LL)) {
        s_last_overflow_log_us = now_us;
        ESP_LOGW(TAG,
                 "CAN RX loss: TWAI missed +%lu (total %lu), FIFO overrun +%lu (total %lu), handoff dropped +%lu (total %lu)",
                 (unsigned long)missed_delta,
                 (unsigned long)diagnostics.rx_missed_count,
                 (unsigned long)overrun_delta,
                 (unsigned long)diagnostics.rx_overrun_count,
                 (unsigned long)handoff_delta,
                 (unsigned long)diagnostics.rx_handoff_dropped_count);
    }
}

static void log_raw_frame(const can_frame_t *frame)
{
    char payload[3U * 8U + 1U] = {0};
    size_t used = 0;

    for (uint8_t i = 0; i < frame->dlc; ++i) {
        int written = snprintf(payload + used, sizeof(payload) - used,
                               i == 0 ? "%02X" : " %02X", frame->data[i]);
        if (written < 0 || (size_t)written >= sizeof(payload) - used) {
            break;
        }
        used += (size_t)written;
    }

    /* Avoid blocking RX processing on a burst of serial output. */
    if (s_raw_frames_logged == 0U) {
        ESP_LOGI(TAG, "CAN RX id=0x%0*lX %s%s dlc=%u data=[%s]",
                 frame->extended ? 8 : 3,
                 (unsigned long)frame->id,
                 frame->extended ? "EXT" : "STD",
                 frame->rtr ? " RTR" : "",
                 (unsigned)frame->dlc, payload);
    } else {
        ESP_LOGD(TAG, "CAN RX id=0x%0*lX %s%s dlc=%u data=[%s]",
                 frame->extended ? 8 : 3,
                 (unsigned long)frame->id,
                 frame->extended ? "EXT" : "STD",
                 frame->rtr ? " RTR" : "",
                 (unsigned)frame->dlc, payload);
    }
    ++s_raw_frames_logged;
}

#if OBD_SCHEDULER_ENABLED
static void begin_verify_diagnostics(void)
{
    memset(&s_verify_diagnostics, 0, sizeof(s_verify_diagnostics));
    const esp_err_t err = can_read_diagnostics(&s_verify_diagnostics.baseline);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[VERIFY_DIAG] Cannot read baseline: %s", esp_err_to_name(err));
        return;
    }
    s_verify_diagnostics.baseline_valid = true;
}
#endif

static void log_verify_diagnostics(const char *result)
{
    if (s_can_discovery.phase != CAN_DISCOVERY_VERIFYING) return;

    can_diagnostics_t current = {0};
    const esp_err_t err = can_read_diagnostics(&current);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[VERIFY_DIAG] %s: cannot read counters: %s",
                 result, esp_err_to_name(err));
    } else if (!s_verify_diagnostics.baseline_valid) {
        ESP_LOGW(TAG, "[VERIFY_DIAG] %s: baseline unavailable", result);
    } else {
        const can_diagnostics_t *before = &s_verify_diagnostics.baseline;
        ESP_LOGI(TAG,
                 "[VERIFY_DIAG] result=%s tx-success-alert-batches=+%lu tx-failed=+%lu arb-lost=+%lu rx-missed=+%lu rx-overrun=+%lu handoff-dropped=+%lu bus-errors=+%lu TX-queue-before/after=%lu/%lu RX/handoff-queue-after=%lu/%lu response-frames=%lu",
                 result,
                 (unsigned long)(current.tx_success_alert_batches - before->tx_success_alert_batches),
                 (unsigned long)(current.tx_failed_count - before->tx_failed_count),
                 (unsigned long)(current.arbitration_lost_count - before->arbitration_lost_count),
                 (unsigned long)(current.rx_missed_count - before->rx_missed_count),
                 (unsigned long)(current.rx_overrun_count - before->rx_overrun_count),
                 (unsigned long)(current.rx_handoff_dropped_count - before->rx_handoff_dropped_count),
                 (unsigned long)(current.bus_error_count - before->bus_error_count),
                 (unsigned long)before->tx_queue_depth,
                 (unsigned long)current.tx_queue_depth,
                 (unsigned long)current.rx_queue_depth,
                 (unsigned long)current.rx_handoff_queue_depth,
                 (unsigned long)s_verify_diagnostics.response_frames);
    }
    if (s_verify_diagnostics.response_frames != 0U) {
        const can_frame_t *frame = &s_verify_diagnostics.last_response_frame;
        char data[3U * 8U + 1U] = {0};
        format_hex_bytes(frame->data, frame->dlc, data, sizeof(data));
        ESP_LOGI(TAG, "[VERIFY_DIAG] last delivered response frame ID=%s0x%0*lX DLC=%u DATA=[%s]",
                 frame->extended ? "EXT:" : "STD:", frame->extended ? 8 : 3,
                 (unsigned long)frame->id, (unsigned)frame->dlc, data);
    }
    s_verify_diagnostics.baseline_valid = false;
}

static void obd_vehicle_reset_identity_state(void)
{
    memset(&s_vehicle_identity, 0, sizeof(s_vehicle_identity));
    s_vehicle_info_pid_index = 0U;
    s_vehicle_info_pid_waiting = false;
    s_vehicle_fuel = DID_FUEL_UNKNOWN;
    memset(s_mode09_support_bytes, 0, sizeof(s_mode09_support_bytes));
    s_vehicle_identity.match_level = OBD_VEHICLE_MATCH_UNKNOWN;
    snprintf(s_vehicle_identity.model_year, sizeof(s_vehicle_identity.model_year), "UNKNOWN");
    snprintf(s_vehicle_identity.ecu_profile, sizeof(s_vehicle_identity.ecu_profile), "UNKNOWN");
    snprintf(s_vehicle_identity.vin, sizeof(s_vehicle_identity.vin), "UNKNOWN");
    snprintf(s_vehicle_identity.calibration_id, sizeof(s_vehicle_identity.calibration_id), "UNKNOWN");
    snprintf(s_vehicle_identity.cvn, sizeof(s_vehicle_identity.cvn), "UNKNOWN");
    snprintf(s_vehicle_identity.f187, sizeof(s_vehicle_identity.f187), "UNKNOWN");
    snprintf(s_vehicle_identity.f189, sizeof(s_vehicle_identity.f189), "UNKNOWN");
    snprintf(s_vehicle_identity.f191, sizeof(s_vehicle_identity.f191), "UNKNOWN");
    snprintf(s_vehicle_identity.f1a3, sizeof(s_vehicle_identity.f1a3), "UNKNOWN");
    snprintf(s_vehicle_identity.f197, sizeof(s_vehicle_identity.f197), "UNKNOWN");
    snprintf(s_vehicle_identity.f1ad, sizeof(s_vehicle_identity.f1ad), "UNKNOWN");
    snprintf(s_vehicle_identity.f19e, sizeof(s_vehicle_identity.f19e), "UNKNOWN");
    snprintf(s_vehicle_identity.f1a2, sizeof(s_vehicle_identity.f1a2), "UNKNOWN");
    snprintf(s_vehicle_identity.f1aa, sizeof(s_vehicle_identity.f1aa), "UNKNOWN");
    snprintf(s_vehicle_identity.f17c, sizeof(s_vehicle_identity.f17c), "UNKNOWN");
    snprintf(s_vehicle_identity.f1f4, sizeof(s_vehicle_identity.f1f4), "UNKNOWN");
    snprintf(s_vehicle_identity.f1a5, sizeof(s_vehicle_identity.f1a5), "UNKNOWN");
}

static bool obd_vehicle_vin_is_valid(const char *vin)
{
    if (vin == NULL || vin[0] == '\0') {
        return false;
    }
    size_t len = strlen(vin);
    if (len != 17U) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        const unsigned char c = (unsigned char)vin[i];
        if (!isalnum(c)) {
            return false;
        }
        if (c == 'I' || c == 'O' || c == 'Q' || c == 'i' || c == 'o' || c == 'q') {
            return false;
        }
    }
    return true;
}

static void obd_vehicle_apply_mode09_bitmap(const uint8_t *payload, size_t length)
{
    if (payload == NULL || length == 0U) {
        return;
    }

    memset(s_mode09_support_bytes, 0, sizeof(s_mode09_support_bytes));
    memset(s_vehicle_identity.mode09_support_bitmap, 0, sizeof(s_vehicle_identity.mode09_support_bitmap));
    const size_t bytes = (length < sizeof(s_mode09_support_bytes)) ? length : sizeof(s_mode09_support_bytes);
    static const char hex_digits[] = "0123456789ABCDEF";
    for (size_t i = 0; i < bytes; ++i) {
        s_mode09_support_bytes[i] = payload[i];
        s_vehicle_identity.mode09_support_bitmap[i * 2U] = hex_digits[(payload[i] >> 4U) & 0x0FU];
        s_vehicle_identity.mode09_support_bitmap[(i * 2U) + 1U] = hex_digits[payload[i] & 0x0FU];
    }
    s_vehicle_identity.mode09_support_bitmap[bytes * 2U] = '\0';
    s_vehicle_identity.mode09_support_known = true;
    ESP_LOGI(TAG, "Mode 09 support bitmap=%s", s_vehicle_identity.mode09_support_bitmap);
}

static void obd_vehicle_apply_vag_year_from_vin(const char *vin)
{
    static const char year_codes[] = "ABCDEFGHJKLMNPRSTVWXY123456789";
    const int build_year =
        (__DATE__[7] - '0') * 1000 +
        (__DATE__[8] - '0') * 100 +
        (__DATE__[9] - '0') * 10 +
        (__DATE__[10] - '0');

    snprintf(s_vehicle_identity.model_year,
             sizeof(s_vehicle_identity.model_year), "UNKNOWN");
    s_vehicle_identity.year_known = false;

    if (!obd_vehicle_vin_is_valid(vin)) return;

    const char *code = strchr(year_codes, vin[9]);
    if (code == NULL) return;

    int year = 1980 + (int)(code - year_codes);
    while (year + 30 <= build_year) year += 30;
    if (year > build_year) return;

    snprintf(s_vehicle_identity.model_year,
             sizeof(s_vehicle_identity.model_year), "%d", year);
    s_vehicle_identity.year_known = true;
}

static bool obd_vehicle_string_known(const char *value)
{
    return value != NULL && value[0] != '\0' && strcmp(value, "UNKNOWN") != 0;
}

static bool obd_vehicle_vin_is_bmw(const char *vin)
{
    if (vin == NULL || strlen(vin) < 3U) return false;
    return strncmp(vin, "WBA", 3U) == 0 || strncmp(vin, "WBS", 3U) == 0;
}

static bool obd_vehicle_vin_is_audi(const char *vin)
{
    if (vin == NULL || strlen(vin) < 3U) return false;
    return strncmp(vin, "WAU", 3U) == 0 ||
           strncmp(vin, "WUA", 3U) == 0 ||
           strncmp(vin, "TRU", 3U) == 0;
}

static bool obd_vehicle_vin_is_skoda(const char *vin)
{
    if (vin == NULL || strlen(vin) < 3U) return false;
    return strncmp(vin, "TMB", 3U) == 0;
}

static bool obd_vehicle_contains_token(const char *value, const char *token)
{
    if (value == NULL || token == NULL) return false;
    return strstr(value, token) != NULL;
}

static void obd_vehicle_copy_ascii(char *dest, size_t dest_size,
                                   const uint8_t *data, size_t length)
{
    if (dest == NULL || dest_size == 0U) return;
    dest[0] = '\0';
    if (data == NULL || length == 0U) return;
    size_t out = 0U;
    for (size_t i = 0U; i < length && out + 1U < dest_size; ++i) {
        const uint8_t ch = data[i];
        if (ch == 0U || ch == 0xFFU) break;
        if (ch < 0x20U || ch > 0x7EU) {
            dest[0] = '\0';
            return;
        }
        dest[out++] = (char)ch;
    }
    dest[out] = '\0';
}

static void obd_vehicle_apply_known_profile_from_fingerprint(void)
{
    bool profile_recognized = false;
    if (obd_vehicle_vin_is_bmw(s_vehicle_identity.vin) &&
        obd_vehicle_string_known(s_vehicle_identity.f197) &&
        (obd_vehicle_contains_token(s_vehicle_identity.f197, "N47") ||
         obd_vehicle_contains_token(s_vehicle_identity.f197, "DDE7"))) {
        safe_copy_string(s_vehicle_identity.ecu_profile,
                         sizeof(s_vehicle_identity.ecu_profile), "bmw-n47-dde7");
        profile_recognized = true;
    }
    /* Audi/Škoda entries below are manual-only candidates. VIN WMI narrows the
     * candidate family; it is deliberately not treated as an exact ECU match.
     */
    if (!profile_recognized && s_vehicle_identity.vin_known &&
        obd_vehicle_string_known(s_vehicle_identity.f197) &&
        obd_vehicle_vin_is_audi(s_vehicle_identity.vin)) {
        safe_copy_string(s_vehicle_identity.ecu_profile,
                         sizeof(s_vehicle_identity.ecu_profile), "audi-uds-powertrain-candidates");
        profile_recognized = true;
    }
    if (!profile_recognized && s_vehicle_identity.vin_known &&
        obd_vehicle_string_known(s_vehicle_identity.f197) &&
        obd_vehicle_vin_is_skoda(s_vehicle_identity.vin)) {
        safe_copy_string(s_vehicle_identity.ecu_profile,
                         sizeof(s_vehicle_identity.ecu_profile), "skoda-octavia-engine");
        profile_recognized = true;
    }
    if (!profile_recognized && obd_vehicle_string_known(s_vehicle_identity.f197)) {
        const char *f197 = s_vehicle_identity.f197;
        if (strstr(f197, "MED17") != NULL || strstr(f197, "MED 17") != NULL ||
            strstr(f197, "ME17") != NULL || strstr(f197, "MEB") != NULL ||
            strstr(f197, "VAG") != NULL) {
            safe_copy_string(s_vehicle_identity.ecu_profile, sizeof(s_vehicle_identity.ecu_profile), "vag-med17-generic");
            profile_recognized = true;
        }
    }
    if (!profile_recognized) {
        safe_copy_string(s_vehicle_identity.ecu_profile, sizeof(s_vehicle_identity.ecu_profile), "UNKNOWN");
    }
}

static void obd_vehicle_set_profile_match(void)
{
    obd_vehicle_apply_known_profile_from_fingerprint();

    const bool has_route = s_vehicle_identity.ecu_tx_id != 0U &&
                           s_vehicle_identity.ecu_rx_id != 0U;
    const bool has_f187 = obd_vehicle_string_known(s_vehicle_identity.f187);
    const bool has_f189 = obd_vehicle_string_known(s_vehicle_identity.f189);
    const bool has_f191 = obd_vehicle_string_known(s_vehicle_identity.f191);
    const bool has_f1a3 = obd_vehicle_string_known(s_vehicle_identity.f1a3);
    const bool has_f197 = obd_vehicle_string_known(s_vehicle_identity.f197);
    const bool has_f1ad = obd_vehicle_string_known(s_vehicle_identity.f1ad);
    const bool has_f19e = obd_vehicle_string_known(s_vehicle_identity.f19e);
    const bool has_f1a2 = obd_vehicle_string_known(s_vehicle_identity.f1a2);
    const bool has_calibration = obd_vehicle_string_known(s_vehicle_identity.calibration_id);
    const bool has_cvn = obd_vehicle_string_known(s_vehicle_identity.cvn);

    const bool vag_exact = has_route && s_vehicle_identity.vin_known &&
        has_f187 && has_f189 && has_f191 && has_f1a3 && has_f197 && has_f1ad &&
        has_f19e && has_f1a2 && has_calibration && has_cvn &&
        strcmp(s_vehicle_identity.ecu_profile, "vag-med17-generic") == 0 &&
        diag_ecu_profile_is_known(s_vehicle_identity.ecu_profile);

    /* BMW enablement is deliberately much narrower: only the documented N47 DDE7
     * profile on the observed physical 7E0/7E8 route. Other BMW engines remain partial. */
    const bool bmw_n47_exact = has_route && s_vehicle_identity.vin_known &&
        obd_vehicle_vin_is_bmw(s_vehicle_identity.vin) &&
        has_f187 && has_f189 && has_f191 && has_f197 &&
        s_vehicle_identity.ecu_tx_id == 0x7E0U &&
        s_vehicle_identity.ecu_rx_id == 0x7E8U &&
        strcmp(s_vehicle_identity.ecu_profile, "bmw-n47-dde7") == 0 &&
        diag_ecu_profile_is_known(s_vehicle_identity.ecu_profile);

    if (vag_exact || bmw_n47_exact) {
        s_vehicle_identity.match_level = OBD_VEHICLE_MATCH_EXACT;
        s_vehicle_identity.exact_ecu_match = true;
        s_vehicle_identity.auto_did_allowed = true;
        return;
    }

    const bool has_fingerprint = s_vehicle_identity.vin_known || has_route || has_f187 ||
        has_f189 || has_f191 || has_f1a3 || has_f197 || has_f1ad || has_f19e ||
        has_f1a2 || has_calibration || has_cvn;
    if (has_fingerprint) {
        s_vehicle_identity.match_level = OBD_VEHICLE_MATCH_PARTIAL;
        s_vehicle_identity.exact_ecu_match = false;
        s_vehicle_identity.auto_did_allowed = false;
        return;
    }
    s_vehicle_identity.match_level = OBD_VEHICLE_MATCH_UNKNOWN;
    s_vehicle_identity.exact_ecu_match = false;
    s_vehicle_identity.auto_did_allowed = false;
}

static void process_mode09_response(const uds_event_t *event)
{
    if (event == NULL || event->type != UDS_EVENT_RESPONSE ||
        event->service != 0x09U) return;
    if (event->did == 0x00U && event->data_length == 4U) {
        obd_vehicle_apply_mode09_bitmap(event->data, event->data_length);
    } else if (event->did == 0x04U && event->data_length >= 17U &&
               event->data[0] > 0U) {
        obd_vehicle_copy_ascii(s_vehicle_identity.calibration_id,
                               sizeof(s_vehicle_identity.calibration_id),
                               &event->data[1], 16U);
        obd_vehicle_set_profile_match();
    } else if (event->did == 0x06U && event->data_length >= 5U &&
               event->data[0] > 0U) {
        format_hex_bytes(&event->data[1], 4U, s_vehicle_identity.cvn,
                         sizeof(s_vehicle_identity.cvn));
        obd_vehicle_set_profile_match();
    } else if (event->did == 0x0AU && event->data_length > 1U &&
               event->data[0] > 0U) {
        char name[32] = {0};
        obd_vehicle_copy_ascii(name, sizeof(name), &event->data[1],
                               event->data_length - 1U);
        ESP_LOGI(TAG, "Mode 09 ECU name=%s", name);
    }
}

static void record_identity_response(const uds_event_t *event)
{
    if (event == NULL || event->type != UDS_EVENT_RESPONSE || event->service != 0x22U) {
        return;
    }
    if (event->data_length == 0U) {
        return;
    }

    char value[64] = {0};
    format_hex_bytes(event->data, event->data_length, value, sizeof(value));
    if (s_vehicle_identification_pending) {
        char raw_hex[256] = {0};
        char decoded[96] = {0};
        format_hex_bytes(event->data, event->data_length, raw_hex, sizeof(raw_hex));
        did_profile_decode_identity(event->did, event->data, event->data_length,
                                    decoded, sizeof(decoded));
        const uds_did_descriptor_t *info = uds_did_catalog_find(event->did, DIAG_ECU_ROLE_ENGINE);
        ESP_LOGI(TAG,
                 "[VEH_DECODE] DID=0x%04X NAME=\"%s\" DECODED=\"%s\" RAW_LEN=%u RAW=[%s]",
                 event->did, info != NULL && info->name != NULL ? info->name : "identification",
                 decoded, (unsigned)event->data_length, raw_hex);
        if (event->did == 0xF190U) {
            char vin[18] = {0};
            const size_t n = event->data_length < 17U ? event->data_length : 17U;
            memcpy(vin, event->data, n);
            const bool valid = obd_vehicle_vin_is_valid(vin);
            ESP_LOGI(TAG,
                     "[VEH_DECODE] VIN=%s VALID=%s WMI=%.3s BRAND=%s VDS=%.6s MODEL_YEAR_CHAR=%c PLANT=%c SERIAL=%.6s",
                     vin, valid ? "YES" : "NO", vin,
                     did_profile_brand_name(did_profile_brand_from_vin(vin)),
                     n >= 9U ? vin + 3 : "", n >= 10U ? vin[9] : '?',
                     n >= 11U ? vin[10] : '?', n >= 17U ? vin + 11 : "");
        }
    }
    switch (event->did) {
    case 0xF190U:
        if (event->data_length > 0U && event->data_length <= 17U) {
            char vin[18] = {0};
            size_t vin_len = (event->data_length < sizeof(vin) - 1U) ? event->data_length : (sizeof(vin) - 1U);
            for (size_t i = 0; i < vin_len; ++i) {
                vin[i] = (char)event->data[i];
            }
            if (obd_vehicle_vin_is_valid(vin)) {
                safe_copy_string(s_vehicle_identity.vin, sizeof(s_vehicle_identity.vin), vin);
                s_vehicle_identity.vin_known = true;
                obd_vehicle_apply_vag_year_from_vin(vin);
            }
        }
        break;
    case 0xF187U:
        safe_copy_string(s_vehicle_identity.f187, sizeof(s_vehicle_identity.f187), value);
        break;
    case 0xF189U:
        safe_copy_string(s_vehicle_identity.f189, sizeof(s_vehicle_identity.f189), value);
        break;
    case 0xF191U:
        safe_copy_string(s_vehicle_identity.f191, sizeof(s_vehicle_identity.f191), value);
        break;
    case 0xF1A3U:
        safe_copy_string(s_vehicle_identity.f1a3, sizeof(s_vehicle_identity.f1a3), value);
        break;
    case 0xF197U:
        obd_vehicle_copy_ascii(s_vehicle_identity.f197,
                               sizeof(s_vehicle_identity.f197),
                               event->data, event->data_length);
        break;
    case 0xF1ADU:
         safe_copy_string(s_vehicle_identity.f1ad,
                     sizeof(s_vehicle_identity.f1ad), value);
         obd_vehicle_copy_ascii(s_vehicle_identity.f1ad_engine_code,
                           sizeof(s_vehicle_identity.f1ad_engine_code),
                           event->data, event->data_length);
    break;
    case 0xF19EU:
        safe_copy_string(s_vehicle_identity.f19e, sizeof(s_vehicle_identity.f19e), value);
        break;
    case 0xF1A2U:
        safe_copy_string(s_vehicle_identity.f1a2, sizeof(s_vehicle_identity.f1a2), value);
        break;
    case 0xF1AAU:
        safe_copy_string(s_vehicle_identity.f1aa, sizeof(s_vehicle_identity.f1aa), value);
        break;
    case 0xF17CU:
        safe_copy_string(s_vehicle_identity.f17c, sizeof(s_vehicle_identity.f17c), value);
        break;
    case 0xF1F4U:
        safe_copy_string(s_vehicle_identity.f1f4, sizeof(s_vehicle_identity.f1f4), value);
        break;
    case 0xF1A5U:
        safe_copy_string(s_vehicle_identity.f1a5, sizeof(s_vehicle_identity.f1a5), value);
        break;
    case 0xF804U:
        safe_copy_string(s_vehicle_identity.calibration_id,
                         sizeof(s_vehicle_identity.calibration_id), value);
        break;
    case 0xF806U:
        safe_copy_string(s_vehicle_identity.cvn, sizeof(s_vehicle_identity.cvn), value);
        break;
    default:
        break;
    }
    if (s_uds_channel_used[0]) {
        s_vehicle_identity.ecu_tx_id = s_uds[0].transport.config.tx_id;
        s_vehicle_identity.ecu_rx_id = s_uds[0].transport.config.rx_id;
    }
    obd_vehicle_set_profile_match();
}

static bool obd_client_any_uds_transaction_active(void)
{
    for (uint8_t i = 0U; i < OBD_ECU_COUNT; ++i) {
        if (s_uds_channel_used[i] && uds_client_transaction_active(&s_uds[i])) {
            return true;
        }
    }
    return false;
}

static bool vehicle_identity_try_next_vin_route(uint8_t failed_ecu_index)
{
    for (uint8_t index = (uint8_t)(failed_ecu_index + 1U);
         index < OBD_STANDARD_ECU_COUNT; ++index) {
        if (!s_uds_channel_used[index]) continue;

        const isotp_config_t *route = &s_uds[index].transport.config;
        const diag_ecu_role_t role = diag_ecu_role_for_rx_id(
            route->rx_id, route->extended_id);
        if ((role != DIAG_ECU_ROLE_ENGINE && role != DIAG_ECU_ROLE_TRANSMISSION) ||
            !diag_ecu_route_is_allowed(route->tx_id, route->rx_id,
                                       route->extended_id, route->extended_id, role) ||
            !parameter_manager_pid_support_known(route->rx_id,
                                                 route->extended_id, 0x00U)) {
            continue;
        }

        s_vehicle_identity_vin_route_index = index;
        s_vehicle_identity_queue_index = 0U;
        s_vehicle_identity_timeouts = 0U;
        s_vehicle_uds_silent = false;
        ESP_LOGI(TAG,
                 "[VEH] F190 did not yield a VIN on ECU index=%u; retrying on verified OBD responder TX=0x%lX RX=0x%lX",
                 (unsigned)failed_ecu_index, (unsigned long)route->tx_id,
                 (unsigned long)route->rx_id);
        return true;
    }
    return false;
}

static void vehicle_identity_handle_event(uint8_t ecu_index, const uds_event_t *event)
{
    if (ecu_index != s_vehicle_identity_active_ecu_index ||
        !s_vehicle_identification_pending ||
        !s_vehicle_identity_waiting || event == NULL ||
        event->type == UDS_EVENT_NONE) return;

    if (event->type == UDS_EVENT_RESPONSE_PENDING) {
        if (s_vehicle_identity_service == 0x22U) s_vehicle_identity_timeouts = 0U;
        return;
    }
    if (event->type != UDS_EVENT_ERROR &&
        (event->service != s_vehicle_identity_service ||
         event->did != s_vehicle_identity_current_did)) return;

    if (s_vehicle_identity_service == 0x09U) {
        if (event->type == UDS_EVENT_RESPONSE) {
            size_t offset = 0U;
            do {
                const size_t remaining = event->data_length - offset;
                const size_t shown = remaining < 48U ? remaining : 48U;
                char raw_hex[145] = {0};
                format_hex_bytes(&event->data[offset], shown, raw_hex, sizeof(raw_hex));
                ESP_LOGI(TAG,
                         "[VEH] Mode 09 PID 02 RESPONSE=49 02 DATA_LEN=%u OFFSET=%u RAW=[%s]",
                         (unsigned)event->data_length, (unsigned)offset, raw_hex);
                offset += shown;
            } while (offset < event->data_length);
        }
        if (event->type == UDS_EVENT_RESPONSE &&
            event->data_length == 18U && event->data[0] == 0x01U) {
            char vin[18] = {0};
            memcpy(vin, &event->data[1], 17U);
            if (obd_vehicle_vin_is_valid(vin)) {
                safe_copy_string(s_vehicle_identity.vin, sizeof(s_vehicle_identity.vin), vin);
                s_vehicle_identity.vin_known = true;
                obd_vehicle_apply_vag_year_from_vin(vin);
                obd_vehicle_set_profile_match();
                ESP_LOGI(TAG, "[VEH] VIN obtained from Mode 09 PID 02: %s", vin);
            } else {
                for (size_t i = 0U; i < 17U; ++i) {
                    const unsigned char c = event->data[i + 1U];
                    if (!isalnum(c) || c == 'I' || c == 'O' || c == 'Q' ||
                        c == 'i' || c == 'o' || c == 'q') {
                        ESP_LOGW(TAG, "[VEH] Invalid Mode 09 VIN byte at position %u: 0x%02X",
                                 (unsigned)(i + 1U), (unsigned)c);
                    }
                }
                ESP_LOGW(TAG, "[VEH] Invalid Mode 09 PID 02 VIN");
            }
        } else {
            ESP_LOGW(TAG, "[VEH] Mode 09 PID 02 VIN unavailable or malformed: type=%u data_len=%u",
                     (unsigned)event->type, (unsigned)event->data_length);
        }
        s_vehicle_vin_fallback_pending = false;
        s_vehicle_vin_stage_done = true;
    } else {
        if (event->type == UDS_EVENT_ERROR && event->error == UDS_ERROR_TIMEOUT) {
            if (++s_vehicle_identity_timeouts >= OBD_IDENTITY_SILENCE_LIMIT) {
                s_vehicle_uds_silent = true;
                s_vehicle_identity_queue_index = SIZE_MAX;
                ESP_LOGW(TAG, "[VEH] Three 0x22 identity timeouts on ECU 0; stopping the remaining identity reads");
            }
        } else {
            s_vehicle_identity_timeouts = 0U;
        }
        if (s_vehicle_identity_current_did == 0xF190U) {
            if (s_vehicle_identity.vin_known) {
                s_vehicle_vin_stage_done = true;
            } else if (vehicle_identity_try_next_vin_route(ecu_index)) {
                s_vehicle_vin_fallback_pending = false;
            } else {
                s_vehicle_vin_fallback_pending = true;
                ESP_LOGI(TAG, "[VEH] F190 VIN unavailable; trying Mode 09 PID 02");
            }
        }
    }
    s_vehicle_identity_waiting = false;
    if (s_vehicle_vin_stage_done) s_dp.last_was_did = true;
}

static bool queue_vehicle_identity_dids(void)
{
    const size_t did_count = sizeof(s_vehicle_identity_dids) /
                             sizeof(s_vehicle_identity_dids[0]);

    if (manual_mode_blocks_new_requests() || !s_vehicle_identification_pending || !s_polling_enabled ||
        s_waiting_for_response || !s_uds_channel_used[0] ||
        s_vehicle_identity_waiting || obd_client_any_uds_transaction_active() ||
        esp_timer_get_time() < s_vehicle_identity_next_tx_retry_us) {
        return false;
    }

    if (s_vehicle_vin_fallback_pending) {
        s_vehicle_identity_active_ecu_index = 0U;
        const uint32_t physical_tx_id = s_uds[0].transport.config.tx_id;
        s_uds[0].transport.config.tx_id = s_can_config.extended_ids
            ? OBD_REQUEST_ID_EXTENDED : OBD_REQUEST_ID_STANDARD;
        const esp_err_t err = uds_client_read_obd_vehicle_info(
            &s_uds[0], 0x02U, (uint64_t)esp_timer_get_time());
        s_uds[0].transport.config.tx_id = physical_tx_id;
        if (err != ESP_OK) {
            s_vehicle_identity_next_tx_retry_us = esp_timer_get_time() + OBD_TX_ERROR_RETRY_US;
            ESP_LOGW(TAG, "[VEH] Mode 09 PID 02 could not be sent: %s", esp_err_to_name(err));
            return false;
        }
        track_uds_request(0U, ESP_OK, 0x09U,
                          (uint64_t)esp_timer_get_time());
        s_vehicle_identity_service = 0x09U;
        s_vehicle_identity_current_did = 0x02U;
        s_vehicle_identity_waiting = true;
        s_vehicle_identity_next_tx_retry_us = 0;
        ESP_LOGI(TAG, "[VEH] Queued Mode 09 PID 02 VIN request");
        return true;
    }

    if (s_vehicle_identity_queue_index == SIZE_MAX ||
        did_profile_identity_did_at(s_vehicle_identity_queue_index,
                                    s_vehicle_identity_dids, did_count) == 0U) {
        static const uint8_t info_pids[] = {0x51U, 0x1CU};
        if (!s_discovery_complete) return false;
        const isotp_config_t *route = &s_uds[0].transport.config;
        const diag_ecu_role_t role = diag_ecu_role_for_rx_id(route->rx_id, route->extended_id);
        while (s_vehicle_info_pid_index < sizeof(info_pids)) {
            const uint8_t pid = info_pids[s_vehicle_info_pid_index++];
            if (role != DIAG_ECU_ROLE_ENGINE ||
                !parameter_manager_pid_support_known(route->rx_id, route->extended_id, pid) ||
                !parameter_manager_pid_supported(route->rx_id, route->extended_id, pid)) {
                ESP_LOGW(TAG, "[VEH] PID 0x%02X skipped: engine route or support bitmap unavailable",
                         pid);
                continue;
            }
            const can_frame_t request = {
                .id = route->tx_id, .dlc = 8U, .extended = route->extended_id,
                .data = {0x02U, OBD_MODE_CURRENT_DATA, pid, 0U, 0U, 0U, 0U, 0U},
            };
            const esp_err_t err = can_send(&request);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "[VEH] PID 0x%02X could not be sent: %s", pid,
                         esp_err_to_name(err));
                continue;
            }
            s_waiting_for_response = true;
            s_vehicle_info_pid_waiting = true;
            s_requested_pid = pid;
            s_request_sent_us = esp_timer_get_time();
            stage_timing_request_sent(s_request_sent_us);
            ESP_LOGI(TAG, "[VEH] Mode 01 PID 0x%02X requested once on ECU 0x%lX",
                     pid, (unsigned long)route->rx_id);
            return true;
        }
        s_vehicle_identification_pending = false;
        s_vehicle_identification_started = false;
        obd_vehicle_set_profile_match();
        ESP_LOGI(TAG,
                 "[VEH] ECU identity sequence complete: VIN=%s profile=%s match=%s",
                 s_vehicle_identity.vin,
                 s_vehicle_identity.ecu_profile,
                 s_vehicle_identity.match_level == OBD_VEHICLE_MATCH_EXACT ? "EXACT" :
                 (s_vehicle_identity.match_level == OBD_VEHICLE_MATCH_PARTIAL ? "PARTIAL" : "UNKNOWN"));
        did_poll_arm_after_identity();
        return false;
    }

    const uint16_t did = did_profile_identity_did_at(
        s_vehicle_identity_queue_index, s_vehicle_identity_dids, did_count);
    if (did == 0U) {
        s_vehicle_identity_queue_index = SIZE_MAX; /* sequence finished */
        return false;
    }
    const uint8_t ecu_index = did == 0xF190U
        ? s_vehicle_identity_vin_route_index : 0U;
    const esp_err_t err = obd_client_uds_read_did(ecu_index, did);
    if (err == ESP_OK) {
        ++s_vehicle_identity_queue_index;
        s_vehicle_identity_active_ecu_index = ecu_index;
        s_vehicle_identity_service = 0x22U;
        s_vehicle_identity_current_did = did;
        s_vehicle_identity_waiting = true;
        s_vehicle_identity_next_tx_retry_us = 0;
        ESP_LOGI(TAG, "[VEH] Queued ECU identity DID 0x%04X on ECU index=%u RX=0x%lX",
                 did, (unsigned)ecu_index,
                 (unsigned long)s_uds[ecu_index].transport.config.rx_id);
        return true;
    } else {
        s_vehicle_identity_next_tx_retry_us = esp_timer_get_time() + OBD_TX_ERROR_RETRY_US;
        ESP_LOGW(TAG, "[VEH] ECU identity DID 0x%04X could not be queued: %s",
                 did, esp_err_to_name(err));
    }
    return false;
}

static esp_err_t vehicle_identify_begin(bool restart_bitmap, bool quiet)
{
    if (manual_mode_blocks_new_requests()) return ESP_ERR_INVALID_STATE;
    if (!s_started || !OBD_ACTIVE_TX_ENABLED) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_polling_enabled || s_can_discovery.phase != CAN_DISCOVERY_LOCKED ||
        !s_uds_channel_used[0]) {
        if (!quiet) ESP_LOGW(TAG,
                 "[VEH] Identity query refused: waiting for a verified CAN link and physical ECU channel");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_vehicle_identification_pending || s_did_scan.active ||
        obd_client_any_uds_transaction_active()) {
        if (!quiet) ESP_LOGW(TAG, "[VEH] Identity query refused: another diagnostic transaction is active");
        return ESP_ERR_INVALID_STATE;
    }

    const isotp_config_t *route = &s_uds[0].transport.config;
    const diag_ecu_role_t role = diag_ecu_role_for_rx_id(route->rx_id, route->extended_id);
    if ((role != DIAG_ECU_ROLE_ENGINE && role != DIAG_ECU_ROLE_TRANSMISSION) ||
        !diag_ecu_route_is_allowed(route->tx_id, route->rx_id,
                                   route->extended_id, route->extended_id, role)) {
        ESP_LOGW(TAG,
                 "[VEH] Identity query refused: ECU route TX=0x%lX RX=0x%lX is not an enabled read-only route",
                 (unsigned long)route->tx_id, (unsigned long)route->rx_id);
        return ESP_ERR_NOT_SUPPORTED;
    }

    obd_vehicle_reset_identity_state();
    s_vehicle_identity.initialized = true;
    s_vehicle_identity.match_level = OBD_VEHICLE_MATCH_PARTIAL;
    s_vehicle_identity.request_tx_id = route->tx_id;
    s_vehicle_identity.response_rx_id = route->rx_id;
    s_vehicle_identity.ecu_tx_id = route->tx_id;
    s_vehicle_identity.ecu_rx_id = route->rx_id;
    s_vehicle_identity.auto_did_allowed = false;
    s_vehicle_identity.exact_ecu_match = false;
    safe_copy_string(s_vehicle_identity.ecu_profile,
                     sizeof(s_vehicle_identity.ecu_profile), "UNKNOWN");

    s_vehicle_identity_queue_index = 0U;
    s_vehicle_identity_active_ecu_index = 0U;
    s_vehicle_identity_vin_route_index = 0U;
    s_vehicle_vin_stage_done = false;
    s_vehicle_vin_fallback_pending = false;
    s_vehicle_identity_waiting = false;
    s_vehicle_uds_silent = false;
    s_vehicle_identity_timeouts = 0U;
    s_vehicle_identity_next_tx_retry_us = 0;
    s_vehicle_identification_started = true;
    s_vehicle_identification_pending = true;
    did_poll_reset();
#if OBD_SCHEDULER_ENABLED
    if (restart_bitmap) {
        /* Manual `v`: re-ask the PID bitmap together with the identity sequence. */
        s_discovery_base = OBD_DISCOVERY_PID;
        s_discovery_complete = false;
        s_discovery_response_seen = false;
        s_discovery_has_continuation = false;
        s_discovery_collect_until_us = 0;
        s_next_request_us = esp_timer_get_time();
    }
#endif
    (void)restart_bitmap;

    ESP_LOGI(TAG,
             "[VEH] Starting read-only UDS identity sequence (0x22 only, %s) on verified ECU RX=0x%0*lX bitrate=%lu kbit/s",
             restart_bitmap ? "manual" : "automatic",
             route->extended_id ? 8 : 3, (unsigned long)route->rx_id,
             (unsigned long)(s_can_config.bitrate / 1000U));
    return ESP_OK;
}

esp_err_t obd_client_vehicle_identify(void)
{
    return vehicle_identify_begin(true, false);
}

/* Runs the identity (VEH) layer once per locked CAN link, alongside the PID bitmap. */
static void vehicle_identify_auto(void)
{
    if (s_can_discovery.phase != CAN_DISCOVERY_LOCKED) {
        s_auto_identity_attempted = false;
        return;
    }
    if (s_auto_identity_attempted || !s_uds_channel_used[0]) return;
    const esp_err_t err = vehicle_identify_begin(false, true);
    if (err == ESP_ERR_INVALID_STATE) return; /* busy: retry on a later pass */
    s_auto_identity_attempted = true;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[VEH] Automatic identity skipped: %s", esp_err_to_name(err));
    }
}

const obd_vehicle_identity_t *obd_client_vehicle_identity(void)
{
    return &s_vehicle_identity;
}

static bool is_obd_response_id(const can_frame_t *frame)
{
    if (frame->extended) {
        return frame->id >= 0x18DAF100U && frame->id <= 0x18DAF1FFU;
    }
    return (frame->id >= OBD_RESPONSE_ID_FIRST && frame->id <= OBD_RESPONSE_ID_LAST) ||
           (frame->id >= 0x610U && frame->id <= 0x61FU);
}

static esp_err_t send_isotp_frame(const can_frame_t *frame, void *context)
{
    (void)context;
    return can_send(frame);
}

static esp_err_t initialize_uds_channel(uint8_t index, uint32_t rx_id, bool extended)
{
    if (index >= OBD_ECU_COUNT) return ESP_ERR_INVALID_ARG;

    const uint32_t tx_id = extended
        ? 0x18DA0000U | ((rx_id & 0xFFU) << 8) | 0xF1U
        : 0x7E0U + (rx_id - OBD_RESPONSE_ID_FIRST);
    const isotp_config_t config = {
        .tx_id = tx_id,
        .rx_id = rx_id,
        .extended_id = extended,
        .padding = 0x00U,
        .rx_block_size = 0U,
        .rx_st_min = 0U,
    };
    esp_err_t err = uds_client_init(&s_uds[index], &config,
                                    send_isotp_frame, NULL);
    if (err != ESP_OK) return err;
    s_uds_rx_ids[index] = rx_id;
    s_uds_channel_used[index] = true;
    return ESP_OK;
}

static esp_err_t initialize_bmw_extended_channel(uint8_t index, uint32_t rx_id,
                                                 uint8_t tx_address)
{
    if (index >= OBD_ECU_COUNT ||
        s_can_config.bitrate != CAN_BITRATE_500_KBPS) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const isotp_config_t config = {
        .tx_id = 0x6F1U,
        .rx_id = rx_id,
        .extended_id = false,
        .extended_addressing = true,
        .tx_address = tx_address,
        .rx_address = 0xF1U,
        .padding = 0x00U,
        .rx_block_size = 0U,
        .rx_st_min = 0U,
    };
    const esp_err_t err = uds_client_init(&s_uds[index], &config,
                                          send_isotp_frame, NULL);
    if (err != ESP_OK) return err;
    s_uds_rx_ids[index] = config.rx_id;
    s_uds_channel_used[index] = true;
    return ESP_OK;
}

static esp_err_t initialize_isotp_channels(void)
{
    esp_err_t err = can_get_config(&s_can_config);
    if (err != ESP_OK) return err;

    memset(s_uds, 0, sizeof(s_uds));
    memset(s_uds_rx_ids, 0, sizeof(s_uds_rx_ids));
    memset(s_uds_channel_used, 0, sizeof(s_uds_channel_used));

#if OBD_ACTIVE_TX_ENABLED
    if (!s_can_config.extended_ids) {
        for (uint8_t index = 0U; index < OBD_STANDARD_ECU_COUNT; ++index) {
            err = initialize_uds_channel(index, OBD_RESPONSE_ID_FIRST + index, false);
            if (err != ESP_OK) return err;
        }
        if (s_can_config.bitrate == CAN_BITRATE_500_KBPS) {
            err = initialize_bmw_extended_channel(OBD_BMW_DME_CHANNEL,
                                                   0x612U, 0x12U);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "BMW DME channel unavailable: %s",
                         esp_err_to_name(err));
            }
            err = initialize_bmw_extended_channel(OBD_BMW_EGS_CHANNEL,
                                                   0x618U, 0x18U);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "BMW EGS channel unavailable: %s",
                         esp_err_to_name(err));
            }
        }
    }
#endif
    return ESP_OK;
}

static int find_or_create_uds_channel(const can_frame_t *frame)
{
    if (frame == NULL || !is_obd_response_id(frame)) return -1;

#if !OBD_ACTIVE_TX_ENABLED
    int unused = -1;
    for (uint8_t index = 0U; index < OBD_ECU_COUNT; ++index) {
        if (s_uds_channel_used[index] && s_uds_rx_ids[index] == frame->id &&
            s_uds[index].transport.config.extended_id == frame->extended) {
            return (int)index;
        }
        if (!s_uds_channel_used[index] && unused < 0) unused = (int)index;
    }
    if (unused < 0) {
        ESP_LOGW(TAG, "Ignoring OBD ECU: ISO-TP channel capacity (%u) reached",
                 (unsigned)OBD_ECU_COUNT);
        return -1;
    }
    esp_err_t err;
    if (!frame->extended && (frame->id == 0x612U || frame->id == 0x618U)) {
        err = initialize_bmw_extended_channel((uint8_t)unused, frame->id,
                                               frame->id == 0x612U ? 0x12U : 0x18U);
    } else if (!frame->extended && frame->id < OBD_RESPONSE_ID_FIRST) {
        return -1;
    } else {
        err = initialize_uds_channel((uint8_t)unused, frame->id, frame->extended);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not allocate passive ISO-TP channel: %s", esp_err_to_name(err));
        return -1;
    }
    return unused;
#else
    if (s_vehicle_identification_started && s_vehicle_identity.ecu_rx_id == 0U &&
        !(frame->id >= 0x610U && frame->id <= 0x61FU)) {
        s_vehicle_identity.ecu_rx_id = frame->id;
        s_vehicle_identity.ecu_tx_id = s_can_config.extended_ids ? OBD_REQUEST_ID_EXTENDED : OBD_REQUEST_ID_STANDARD;
    }

    if (!frame->extended) {
        for (uint8_t index = 0U; index < OBD_ECU_COUNT; ++index) {
            if (s_uds_channel_used[index] && s_uds_rx_ids[index] == frame->id) {
                return (int)index;
            }
        }
        if (frame->id < OBD_RESPONSE_ID_FIRST || frame->id > OBD_RESPONSE_ID_LAST) {
            return -1;
        }
        const uint8_t index = (uint8_t)(frame->id - OBD_RESPONSE_ID_FIRST);
        return index < OBD_ECU_COUNT && s_uds_channel_used[index] ? (int)index : -1;
    }

    int unused = -1;
    for (uint8_t index = 0U; index < OBD_ECU_COUNT; ++index) {
        if (s_uds_channel_used[index] && s_uds_rx_ids[index] == frame->id) {
            return (int)index;
        }
        if (!s_uds_channel_used[index] && unused < 0) unused = (int)index;
    }
    if (unused < 0) {
        ESP_LOGW(TAG, "Ignoring extended OBD ECU 0x%08lX: channel capacity (%u) reached",
                 (unsigned long)frame->id, (unsigned)OBD_ECU_COUNT);
        return -1;
    }
    esp_err_t err = initialize_uds_channel((uint8_t)unused, frame->id, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not allocate ISO-TP channel for ECU 0x%08lX: %s",
                 (unsigned long)frame->id, esp_err_to_name(err));
        return -1;
    }
    return unused;
#endif
}

static esp_err_t begin_can_candidate_listen(int64_t now_us)
{
    const can_bus_config_t *candidate = can_discovery_candidate(&s_can_discovery);
    if (candidate == NULL) return ESP_ERR_NOT_FOUND;

    esp_err_t err = can_set_mode(CAN_MODE_CONFIG);
    if (err != ESP_OK) return err;
    err = can_reconfigure(candidate);
    if (err != ESP_OK) return err;
    err = can_configure_diagnostic_accept_all_rx();
    if (err != ESP_OK) return err;
    err = can_set_mode(CAN_MODE_LISTEN_ONLY);
    if (err != ESP_OK) return err;
    can_diagnostics_t diagnostics = {0};
    err = can_read_diagnostics(&diagnostics);
    if (err != ESP_OK) return err;
    s_candidate_bus_error_count = diagnostics.bus_error_count;
    err = can_get_config(&s_can_config);
    if (err != ESP_OK) return err;

    s_polling_enabled = false;
    s_waiting_for_response = false;
    s_requested_pid = 0U;
    s_candidate_deadline_us = now_us + CAN_DISCOVERY_LISTEN_US;
    ESP_LOGI(TAG, "Passive CAN candidate: %lu kbit/s %s; listening for valid frames",
             (unsigned long)(s_can_config.bitrate / 1000U),
             s_can_config.extended_ids ? "29-bit" : "11-bit");
    return ESP_OK;
}

#if OBD_ACTIVE_TX_ENABLED
static esp_err_t begin_can_candidate_verification(int64_t now_us)
{
    can_diagnostics_t listen_diagnostics = {0};
    const esp_err_t diagnostics_err = can_read_diagnostics(&listen_diagnostics);
    if (diagnostics_err == ESP_OK) {
        ESP_LOGI(TAG,
                 "[LISTEN_DIAG] before verification RX-missed=%lu RX-overrun=%lu handoff-dropped=%lu RX/handoff-queue=%lu/%lu bus-errors=%lu",
                 (unsigned long)listen_diagnostics.rx_missed_count,
                 (unsigned long)listen_diagnostics.rx_overrun_count,
                 (unsigned long)listen_diagnostics.rx_handoff_dropped_count,
                 (unsigned long)listen_diagnostics.rx_queue_depth,
                 (unsigned long)listen_diagnostics.rx_handoff_queue_depth,
                 (unsigned long)listen_diagnostics.bus_error_count);
    } else {
        ESP_LOGW(TAG, "[LISTEN_DIAG] Cannot read final counters: %s",
                 esp_err_to_name(diagnostics_err));
    }
    esp_err_t err = can_discovery_begin_verification(&s_can_discovery);
    if (err != ESP_OK) return err;
    err = can_set_mode(CAN_MODE_CONFIG);
    if (err != ESP_OK) return err;
    err = can_reconfigure(can_discovery_candidate(&s_can_discovery));
    if (err != ESP_OK) return err;
    err = can_configure_obd_response_filters();
    if (err != ESP_OK) return err;
    err = initialize_isotp_channels();
    if (err != ESP_OK) return err;
    err = can_set_mode(CAN_MODE_NORMAL);
    if (err != ESP_OK) return err;

    s_polling_enabled = true;
    s_next_request_us = now_us;
    s_verify_timeouts = 0U;
    ESP_LOGI(TAG, "Bus alive at %lu kbit/s; probing OBD with 01 00 using %s IDs",
             (unsigned long)(s_can_config.bitrate / 1000U),
             s_can_config.extended_ids ? "29-bit" : "11-bit");
    vehicle_ui_show_waiting_state("VERIFYING OBD");
    return ESP_OK;
}
#endif

/* All candidates exhausted: stop polling and leave the controller in
 * Configuration mode while waiting for the rescan, so a wrong-bitrate bus does
 * not flood the RX buffers and the controller does not ACK in Normal mode. */
static void enter_discovery_idle(int64_t now_us)
{
    s_polling_enabled = false;
    s_waiting_for_response = false;
    s_requested_pid = 0U;
    s_discovery_retry_us = now_us + CAN_DISCOVERY_RETRY_US;
    esp_err_t err = can_set_mode(CAN_MODE_CONFIG);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not enter Configuration mode while idle: %s",
                 esp_err_to_name(err));
    }
}

static void reject_current_can_candidate(const char *reason, int64_t now_us)
{
    const can_bus_config_t *rejected = can_discovery_candidate(&s_can_discovery);
    const can_bus_config_t rejected_config = rejected != NULL ? *rejected : s_can_config;
    ESP_LOGW(TAG, "CAN candidate rejected: %s", reason);
    can_discovery_reject_candidate(&s_can_discovery);
    s_can_discovery_enabled = true;
    const can_bus_config_t *next = can_discovery_candidate(&s_can_discovery);
    if (next == NULL) {
        enter_discovery_idle(now_us);
        ESP_LOGW(TAG, "No candidate returned a valid 41 00 bitmap; will passively rescan");
        vehicle_ui_show_waiting_state("NO OBD RESPONSE");
        return;
    }
    if (next->bitrate == rejected_config.bitrate &&
        next->extended_ids != rejected_config.extended_ids) {
        ESP_LOGI(TAG, "Retrying with %s IDs at unchanged %lu kbit/s",
                 next->extended_ids ? "29-bit" : "11-bit",
                 (unsigned long)(next->bitrate / 1000U));
    }
    esp_err_t err = begin_can_candidate_listen(now_us);
    if (err != ESP_OK) {
        s_polling_enabled = false;
        s_can_discovery_enabled = false;
        ESP_LOGE(TAG, "Could not start next CAN candidate: %s", esp_err_to_name(err));
    }
}

static void poll_can_discovery(int64_t now_us)
{
    if (!s_can_discovery_enabled) return;
    if (s_can_discovery.phase == CAN_DISCOVERY_LISTENING) {
        can_diagnostics_t diagnostics = {0};
        esp_err_t err = can_read_diagnostics(&diagnostics);
        if (err != ESP_OK) {
            s_polling_enabled = false;
            s_can_discovery_enabled = false;
            ESP_LOGE(TAG, "Cannot read TWAI diagnostics; refusing active probing: %s",
                     esp_err_to_name(err));
            return;
        }
        if (diagnostics.bus_error_count > s_candidate_bus_error_count) {
            reject_current_can_candidate(
                "TWAI reported a CAN bus error in Listen-Only mode", now_us);
            return;
        }
    }
    if (s_can_discovery.phase == CAN_DISCOVERY_EXHAUSTED) {
        if (s_discovery_retry_us != 0 && now_us >= s_discovery_retry_us) {
            can_discovery_restart(&s_can_discovery);
            s_discovery_retry_us = 0;
            esp_err_t err = begin_can_candidate_listen(now_us);
            if (err != ESP_OK) {
                s_can_discovery_enabled = false;
                ESP_LOGE(TAG, "Could not restart CAN discovery: %s", esp_err_to_name(err));
            }
        }
        return;
    }
    if (s_can_discovery.phase != CAN_DISCOVERY_LISTENING ||
        now_us < s_candidate_deadline_us) {
        return;
    }

    if (can_discovery_has_evidence(&s_can_discovery)) {
        const can_bus_config_t *candidate = can_discovery_candidate(&s_can_discovery);
        ESP_LOGI(TAG, "Passive evidence at %lu kbit/s; configured candidate uses %s IDs",
                 (unsigned long)(candidate->bitrate / 1000U),
                 candidate->extended_ids ? "29-bit" : "11-bit");
#if OBD_ACTIVE_TX_ENABLED
        esp_err_t err = begin_can_candidate_verification(now_us);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not verify CAN candidate: %s", esp_err_to_name(err));
            reject_current_can_candidate("candidate configuration failed", now_us);
        }
#else
        if (can_discovery_lock_passive(&s_can_discovery) == ESP_OK) {
            esp_err_t err = initialize_isotp_channels();
            if (err != ESP_OK) {
                s_can_discovery_enabled = false;
                ESP_LOGE(TAG, "Could not initialize passive ISO-TP channels: %s", esp_err_to_name(err));
                return;
            }
            s_can_discovery_enabled = false;
            ESP_LOGI(TAG, "Passive CAN: %lu kbit/s %s; OBD ID format unverified; TX disabled",
                     (unsigned long)(s_can_config.bitrate / 1000U),
                     s_can_config.extended_ids ? "29-bit candidate" : "11-bit candidate");
            vehicle_ui_show_waiting_state("CAN DETECTED - PASSIVE");
        }
#endif
        return;
    }

    can_discovery_reject_candidate(&s_can_discovery);
    if (can_discovery_candidate(&s_can_discovery) == NULL) {
        enter_discovery_idle(now_us);
        ESP_LOGW(TAG, "No valid CAN frames on 250/500 kbit/s, 11/29-bit candidates; scan is inconclusive");
        vehicle_ui_show_waiting_state("NO CAN TRAFFIC");
        return;
    }
    esp_err_t err = begin_can_candidate_listen(now_us);
    if (err != ESP_OK) {
        s_can_discovery_enabled = false;
        ESP_LOGE(TAG, "Could not start next CAN candidate: %s", esp_err_to_name(err));
    }
}

static void log_uds_event(uint8_t ecu_index, const uds_event_t *event)
{
    if (event->type == UDS_EVENT_RESPONSE) {
        if (event->service == 0x22U) {
            obd_log_deferred(ESP_LOG_INFO,
                     "UDS ReadDataByIdentifier ECU index=%u DID=0x%04X positive response; "
                     "raw data length=%u (no OEM decoder applied)",
                     (unsigned)ecu_index, event->did, (unsigned)event->data_length);
        } else {
            obd_log_deferred(ESP_LOG_INFO, "UDS service 0x%02X ECU index=%u positive response",
                     event->service, (unsigned)ecu_index);
        }
    } else if (event->type == UDS_EVENT_NEGATIVE_RESPONSE) {
        obd_log_deferred(ESP_LOG_WARN, "UDS ECU index=%u negative response service=0x%02X DID=0x%04X NRC=0x%02X",
                 (unsigned)ecu_index, event->service, event->did, event->nrc);
    } else if (event->type == UDS_EVENT_RESPONSE_PENDING) {
        obd_log_deferred(ESP_LOG_INFO, "UDS ECU index=%u service=0x%02X response pending",
                 (unsigned)ecu_index, event->service);
    } else if (event->type == UDS_EVENT_ERROR) {
        obd_log_deferred(ESP_LOG_WARN, "UDS ECU index=%u transaction error=%u",
                 (unsigned)ecu_index, (unsigned)event->error);
    }
}

static esp_err_t validate_uds_request(uint8_t ecu_index)
{
    if (manual_mode_blocks_new_requests()) return ESP_ERR_INVALID_STATE;
    if (ecu_index >= OBD_ECU_COUNT) return ESP_ERR_INVALID_ARG;
#if !OBD_ACTIVE_TX_ENABLED
    return ESP_ERR_INVALID_STATE;
#else
    if (!s_uds_channel_used[ecu_index]) return ESP_ERR_NOT_FOUND;
    if (!s_started || !s_polling_enabled || s_waiting_for_response) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
#endif
}

esp_err_t obd_client_uds_start_session(uint8_t ecu_index)
{
    esp_err_t err = validate_uds_request(ecu_index);
    if (err != ESP_OK) return err;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    err = uds_client_start_extended_session(&s_uds[ecu_index], now_us);
    track_uds_request(ecu_index, err, 0x10U, now_us);
    return err;
}

esp_err_t obd_client_uds_tester_present(uint8_t ecu_index)
{
    esp_err_t err = validate_uds_request(ecu_index);
    if (err != ESP_OK) return err;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    err = uds_client_tester_present(&s_uds[ecu_index], now_us);
    track_uds_request(ecu_index, err, 0x3EU, now_us);
    return err;
}

esp_err_t obd_client_uds_read_did(uint8_t ecu_index, uint16_t did)
{
    esp_err_t err = validate_uds_request(ecu_index);
    if (err != ESP_OK) return err;
    const uint64_t now_us = (uint64_t)esp_timer_get_time();
    err = uds_client_read_did(&s_uds[ecu_index], did, now_us);
    track_uds_request(ecu_index, err, 0x22U, now_us);
    return err;
}

static void record_obd_response_at(const can_frame_t *frame,
                                   const uint8_t *payload, size_t length,
                                   int64_t now_us)
{
    if (payload == NULL || length < 2U) {
        ESP_LOGW(TAG, "Short OBD application payload from ECU 0x%0*lX",
                 frame->extended ? 8 : 3, (unsigned long)frame->id);
        return;
    }

    if (payload[0] == 0x41U) {
        const uint8_t pid = payload[1];
        const bool matching_request = s_waiting_for_response && s_requested_pid == pid;
        const bool late_response = !matching_request &&
                                   is_late_response(pid, frame, now_us);
        bool response_valid = false;
        if (s_vehicle_info_pid_waiting && matching_request) {
            const isotp_config_t *route = &s_uds[0].transport.config;
            if (frame->id != route->rx_id || frame->extended != route->extended_id) {
                ESP_LOGW(TAG, "[VEH] Ignoring PID 0x%02X response from unexpected ECU 0x%lX",
                         pid, (unsigned long)frame->id);
                return;
            }
            if (length != 3U) {
                ESP_LOGW(TAG, "[VEH] PID 0x%02X malformed response length=%u",
                         pid, (unsigned)length);
            } else if (pid == 0x51U) {
                s_vehicle_fuel = did_profile_fuel_from_pid(payload[2]);
                ESP_LOGI(TAG, "[VEH] Fuel type PID 0x51: 0x%02X %s",
                         payload[2], did_profile_fuel_code_name(payload[2]));
            } else {
                ESP_LOGI(TAG, "[VEH] OBD standards PID 0x1C: 0x%02X", payload[2]);
            }
            s_vehicle_info_pid_waiting = false;
            s_waiting_for_response = false;
            s_requested_pid = 0U;
            mode01_request_completed(now_us, false, 0, length == 3U);
            s_last_obd_response_us = now_us;
            s_consecutive_misses = 0U;
            return;
        }
        if (matching_request || late_response) s_last_obd_response_us = now_us;

        if (pid == s_discovery_base) {
            if (length != 6U) {
                ESP_LOGW(TAG, "Malformed PID bitmap from ECU 0x%0*lX: length=%u",
                         frame->extended ? 8 : 3, (unsigned long)frame->id,
                         (unsigned)length);
                if (matching_request) {
                    record_pid_error(pid, OBD_PID_ERROR_INVALID_RESPONSE);
                    if (s_can_discovery.phase == CAN_DISCOVERY_VERIFYING) {
                        log_verify_diagnostics("malformed-response");
                        reject_current_can_candidate("malformed 41 00 bitmap", now_us);
                    }
                    record_miss("Malformed supported-PID bitmap");
                }
                return;
            }
            const bool verifying_bitmap =
                s_can_discovery.phase == CAN_DISCOVERY_VERIFYING;
            if (verifying_bitmap && !matching_request) return;
            esp_err_t err = parameter_manager_record_supported_page(
                frame->id, frame->extended, pid, &payload[2]);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Could not cache ECU PID bitmap: %s", esp_err_to_name(err));
                if (verifying_bitmap) {
                    reject_current_can_candidate("invalid PID bitmap", now_us);
                }
                return;
            }
            response_valid = true;
            if (verifying_bitmap) {
                log_verify_diagnostics("response");
                if (!can_discovery_confirm(&s_can_discovery, frame, payload, length)) {
                    reject_current_can_candidate("invalid 41 00 response address", now_us);
                    return;
                }
                s_can_discovery_enabled = false;
                ESP_LOGI(TAG,
                         "CAN/OBD verified by ECU 0x%0*lX: %lu kbit/s %s and valid 41 00 bitmap",
                         frame->extended ? 8 : 3, (unsigned long)frame->id,
                         (unsigned long)(s_can_config.bitrate / 1000U),
                         s_can_config.extended_ids ? "29-bit" : "11-bit");
                vehicle_ui_set_status("OBD CONNECTED");
            }
            s_discovery_response_seen = true;
            s_discovery_has_continuation |=
                parameter_manager_page_has_continuation(&payload[2]);
            refresh_dashboard_catalog();
            if (s_discovery_collect_until_us == 0) {
                s_discovery_collect_until_us = now_us + 100000LL;
            }
        } else {
            parameter_value_t value = {0};
            esp_err_t err = parameter_manager_decode_obd(
                frame->id, frame->extended, pid, &payload[2], length - 2U,
                now_us, &value);
            if (err == ESP_ERR_NOT_SUPPORTED) {
                ESP_LOGD(TAG, "No standard decoder registered for Mode 01 PID 0x%02X", pid);
                return;
            }
            if (err != ESP_OK) {
                if (pid == 0x78U || pid == 0x79U) {
                    char raw_hex[sizeof(value.raw) * 3U] = {0};
                    const size_t raw_length = length - 2U;
                    const size_t shown = raw_length < sizeof(value.raw) ? raw_length : sizeof(value.raw);
                    format_hex_bytes(&payload[2], shown, raw_hex, sizeof(raw_hex));
                    ESP_LOGW(TAG, "OBD decoder rejected ECU 0x%0*lX PID 0x%02X: %s RAW_LEN=%u RAW=[%s%s]",
                             frame->extended ? 8 : 3, (unsigned long)frame->id,
                             pid, esp_err_to_name(err), (unsigned)raw_length, raw_hex,
                             shown < raw_length ? " ..." : "");
                } else {
                    ESP_LOGW(TAG, "OBD decoder rejected ECU 0x%0*lX PID 0x%02X: %s",
                             frame->extended ? 8 : 3, (unsigned long)frame->id,
                             pid, esp_err_to_name(err));
                }
                if (matching_request || late_response) {
                    record_pid_error(pid, OBD_PID_ERROR_INVALID_RESPONSE);
                    publish_pid_failure(pid, PARAM_VALIDITY_INVALID, now_us);
                    record_miss("Malformed or out-of-range OBD response");
                }
                return;
            }
            response_valid = true;
            if (!s_pid_source_valid[pid]) {
                s_pid_source_valid[pid] = true;
                s_pid_source_id[pid] = frame->id;
                s_pid_source_extended[pid] = frame->extended;
            }
            const bool selected_source =
                s_pid_source_id[pid] == frame->id &&
                s_pid_source_extended[pid] == frame->extended;
            if (selected_source) {
                s_pid_status[pid].last_success_us = now_us;
                s_pid_status[pid].last_error = OBD_PID_ERROR_NONE;
                vehicle_ui_update_decoded_parameter(&value);
                const int64_t published_us = esp_timer_get_time();
                stage_timing_add(&s_stage_timings.pid_publish, now_us, published_us);

                if (pid == OBD_PID_ENGINE_RPM) {
                    const uint32_t rpm = (uint32_t)(value.value + 0.5f);
                    ++s_successful_rpm_responses;
                    obd_log_deferred(ESP_LOG_INFO, "Engine RPM: %lu rpm (ECU CAN ID 0x%0*lX; response #%lu)",
                             (unsigned long)rpm, frame->extended ? 8 : 3,
                             (unsigned long)frame->id,
                             (unsigned long)s_successful_rpm_responses);
                } else if (pid == OBD_PID_COOLANT_TEMP) {
                    const int32_t temp_c = (int32_t)(value.value + 0.5f);
                    ++s_successful_coolant_responses;
                    obd_log_deferred(ESP_LOG_INFO, "Coolant temperature: %ld C (ECU CAN ID 0x%0*lX; response #%lu)",
                             (long)temp_c, frame->extended ? 8 : 3,
                             (unsigned long)frame->id,
                             (unsigned long)s_successful_coolant_responses);
                } else {
                    size_t count = 0U;
                    const parameter_descriptor_t *catalog =
                        parameter_manager_catalog(&count);
                    for (size_t i = 0; i < count; ++i) {
                        if (catalog[i].pid == pid) {
                            char raw_hex[sizeof(value.raw) * 3U];
                            format_hex_bytes(value.raw, value.raw_length, raw_hex, sizeof(raw_hex));
                            obd_log_deferred(ESP_LOG_INFO, "%s: %.2f %s (ECU CAN ID 0x%0*lX; raw length=%u; RAW=[%s])",
                                     catalog[i].name, (double)value.value, catalog[i].unit,
                                     frame->extended ? 8 : 3, (unsigned long)frame->id,
                                     value.raw_length, raw_hex);
                            if (value.secondary_valid) {
                                obd_log_deferred(ESP_LOG_INFO, "%s secondary channel: %.3f",
                                         catalog[i].name, (double)value.secondary_value);
                            }
                            break;
                        }
                    }
                }
                vehicle_ui_set_status("OBD DATA LIVE");
                stage_timing_add(&s_stage_timings.pid_after_publish, published_us,
                                 esp_timer_get_time());
            } else {
                if (pid == 0x78U || pid == 0x79U) {
                    char raw_hex[sizeof(value.raw) * 3U] = {0};
                    format_hex_bytes(value.raw, value.raw_length, raw_hex, sizeof(raw_hex));
                    ESP_LOGI(TAG, "Ignoring duplicate PID 0x%02X from ECU 0x%0*lX; display source=0x%0*lX RAW_LEN=%u RAW=[%s]",
                             pid, frame->extended ? 8 : 3, (unsigned long)frame->id,
                             s_pid_source_extended[pid] ? 8 : 3,
                             (unsigned long)s_pid_source_id[pid], value.raw_length, raw_hex);
                } else {
                    ESP_LOGD(TAG, "Ignoring duplicate PID 0x%02X value from ECU 0x%0*lX; "
                             "display source remains 0x%0*lX",
                             pid, frame->extended ? 8 : 3, (unsigned long)frame->id,
                             s_pid_source_extended[pid] ? 8 : 3,
                             (unsigned long)s_pid_source_id[pid]);
                }
            }
        }

        if (late_response && response_valid) {
            accept_late_response(pid, now_us);
        }
        if (matching_request) {
            if (pid != s_discovery_base) vehicle_ui_set_status("OBD DATA LIVE");
            mode01_request_completed(now_us, false, 0, true);
            s_waiting_for_response = false;
            s_requested_pid = 0U;
            s_consecutive_misses = 0U;
        }
        return;
    }

    if (payload[0] == 0x7FU) {
        if (length < 3U) {
            ESP_LOGW(TAG, "Malformed negative diagnostic response from ECU 0x%0*lX",
                     frame->extended ? 8 : 3, (unsigned long)frame->id);
            return;
        }
        if (s_vehicle_info_pid_waiting && s_waiting_for_response &&
            payload[1] == OBD_MODE_CURRENT_DATA) {
            const isotp_config_t *route = &s_uds[0].transport.config;
            if (frame->id != route->rx_id || frame->extended != route->extended_id) {
                ESP_LOGW(TAG, "[VEH] Ignoring negative response from unexpected ECU 0x%lX",
                         (unsigned long)frame->id);
                return;
            }
            if (payload[2] == 0x78U) {
                ESP_LOGI(TAG, "[VEH] PID 0x%02X response pending", s_requested_pid);
                return;
            }
            ESP_LOGW(TAG, "[VEH] PID 0x%02X negative response NRC=0x%02X",
                     s_requested_pid, payload[2]);
            mode01_request_completed(esp_timer_get_time(), false, 0, false);
            s_vehicle_info_pid_waiting = false;
            s_waiting_for_response = false;
            s_requested_pid = 0U;
            s_last_obd_response_us = esp_timer_get_time();
            s_consecutive_misses = 0U;
            return;
        }
        obd_log_deferred(ESP_LOG_WARN, "ECU 0x%0*lX negative response service=0x%02X NRC=0x%02X",
                 frame->extended ? 8 : 3, (unsigned long)frame->id,
                 payload[1], payload[2]);
        if (s_waiting_for_response && payload[1] == OBD_MODE_CURRENT_DATA) {
            const uint8_t requested_pid = s_requested_pid;
            s_last_obd_response_us = esp_timer_get_time();
            mode01_request_completed(s_last_obd_response_us, false, 0, false);
            s_consecutive_misses = 0U;
            vehicle_ui_set_status("OBD CONNECTED");
            log_verify_diagnostics("negative-response");
            record_pid_error(s_requested_pid, OBD_PID_ERROR_NEGATIVE_RESPONSE);
            publish_pid_failure(requested_pid, PARAM_VALIDITY_INVALID,
                                s_last_obd_response_us);
            record_miss("ECU returned a negative diagnostic response");
            if (s_can_discovery.phase == CAN_DISCOVERY_VERIFYING) {
                reject_current_can_candidate("negative response to 01 00", esp_timer_get_time());
            }
            s_waiting_for_response = false;
            s_requested_pid = 0U;
        }
        return;
    }

    ESP_LOGD(TAG, "Unsupported diagnostic application payload from ECU 0x%0*lX",
             frame->extended ? 8 : 3, (unsigned long)frame->id);
}

static void record_obd_response(const can_frame_t *frame,
                                const uint8_t *payload, size_t length)
{
    record_obd_response_at(frame, payload, length, esp_timer_get_time());
}

static void process_frame(const can_frame_t *frame)
{
    record_rx_statistics(frame);
    log_raw_frame(frame);

    if (s_can_discovery_enabled &&
        s_can_discovery.phase == CAN_DISCOVERY_LISTENING) {
        (void)can_discovery_observe(&s_can_discovery, frame);
        return;
    }

    if (frame->rtr || !is_obd_response_id(frame)) return;

    if (s_can_discovery.phase == CAN_DISCOVERY_VERIFYING && s_waiting_for_response) {
        ++s_verify_diagnostics.response_frames;
        s_verify_diagnostics.last_response_frame = *frame;
    }

    const int channel = find_or_create_uds_channel(frame);
    if (channel < 0) return;

    const uds_event_type_t uds_result = uds_client_on_frame(
        &s_uds[channel], frame, (uint64_t)esp_timer_get_time(), &s_uds_event);
    const int64_t uds_response_us = uds_result == UDS_EVENT_RESPONSE
        ? esp_timer_get_time() : 0;
    const isotp_event_t *transport_event = &s_uds[channel].transport_event;
    if (transport_event->type == ISOTP_EVENT_PDU_RECEIVED &&
        transport_event->length >= 2U &&
        (transport_event->data[0] == 0x41U ||
         (transport_event->data[0] == 0x7FU &&
          transport_event->length >= 2U &&
          transport_event->data[1] == OBD_MODE_CURRENT_DATA))) {
        record_obd_response(frame, transport_event->data,
                            transport_event->length);
    }
    if (uds_result != UDS_EVENT_NONE) {
        record_uds_event_timing((uint8_t)channel, &s_uds_event,
                                esp_timer_get_time());
        log_uds_event((uint8_t)channel, &s_uds_event);
        process_mode09_response(&s_uds_event);
        record_identity_response(&s_uds_event);
        vehicle_identity_handle_event((uint8_t)channel, &s_uds_event);
        /* Feed frame-arrival responses to the active OEM scan immediately.
         * obd_client_poll() handles timeout events separately through tick(). */
        if (s_did_scan.active && (uint8_t)channel == s_did_scan.ecu_index) {
            obd_client_did_scan_handle_event((uint8_t)channel, &s_uds_event);
        }
        did_poll_handle_event((uint8_t)channel, &s_uds_event, uds_response_us);
    }
}

static bool expire_obd_request(int64_t now_us)
{
    const int64_t response_timeout_us = mode01_response_timeout_us();
    if (!s_waiting_for_response ||
        (now_us - s_request_sent_us) < response_timeout_us) {
        return false;
    }

    const uint8_t timed_out_pid = s_requested_pid;
    arm_late_response(timed_out_pid, now_us);
    mode01_request_completed(now_us, true, response_timeout_us, false);
    if (s_vehicle_info_pid_waiting) {
        ESP_LOGW(TAG, "[VEH] PID 0x%02X response timeout; continuing with available identity",
                 timed_out_pid);
        s_vehicle_info_pid_waiting = false;
        s_waiting_for_response = false;
        s_requested_pid = 0U;
        return true;
    }
    log_verify_diagnostics("timeout");
    parameter_manager_record_timeout(timed_out_pid, now_us);
    record_pid_error(timed_out_pid, OBD_PID_ERROR_TIMEOUT);
    publish_pid_failure(timed_out_pid, PARAM_VALIDITY_TIMEOUT, now_us);
#if OBD_SCHEDULER_ENABLED
    if (s_discovery_complete) {
        s_next_due_us[timed_out_pid] = now_us + OBD_TX_ERROR_RETRY_US;
    }
#endif
    obd_log_deferred(ESP_LOG_WARN, "OBD Mode 01 PID 0x%02X response timeout after %lld ms",
             timed_out_pid, (long long)(response_timeout_us / 1000LL));
    record_miss("No response for outstanding OBD request");
    if (s_can_discovery.phase == CAN_DISCOVERY_VERIFYING) {
        if (++s_verify_timeouts < CAN_DISCOVERY_VERIFY_ATTEMPTS) {
            ESP_LOGW(TAG, "No 41 00 yet (attempt %u/%u); retrying once before rejecting",
                     (unsigned)s_verify_timeouts, (unsigned)CAN_DISCOVERY_VERIFY_ATTEMPTS);
        } else {
            reject_current_can_candidate("timeout waiting for valid 41 00 bitmap", now_us);
        }
    }
    s_waiting_for_response = false;
    s_requested_pid = 0U;
    return true;
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_transient_failure_policy(void)
{
    parameter_value_t value;
    const uint8_t rpm_data[] = {0x1FU, 0x40U};
    parameter_manager_init();
    s_pid_source_valid[0x0CU] = false;
    bool ok = !pid_has_fresh_value(0x0CU, 1000000LL);
    ok = ok && parameter_manager_decode_obd(0x7E8U, false, 0x0CU, rpm_data,
                                            sizeof(rpm_data), 1000000LL, &value) == ESP_OK;
    s_pid_source_valid[0x0CU] = true;
    s_pid_source_id[0x0CU] = 0x7E8U;
    s_pid_source_extended[0x0CU] = false;
    ok = ok && pid_has_fresh_value(0x0CU, 3099999LL) &&
         !pid_has_fresh_value(0x0CU, 3100000LL);
    ok = ok && !obd_link_unresponsive(1U, 1000000LL, 5000000LL) &&
         !obd_link_unresponsive(3U, 1000000LL, 3999999LL) &&
         obd_link_unresponsive(3U, 1000000LL, 4000000LL);
    s_pid_source_valid[0x0CU] = false;
    return ok;
}

bool obd_client_test_process_response(uint8_t requested_pid,
                                      const uint8_t *payload, size_t length)
{
    if (payload == NULL) return false;
    memset(&s_pid_status[requested_pid], 0, sizeof(s_pid_status[requested_pid]));
    s_waiting_for_response = true;
    s_requested_pid = requested_pid;
    s_request_sent_us = esp_timer_get_time();
    const can_frame_t frame = {
        .id = OBD_RESPONSE_ID_FIRST,
        .dlc = 8U,
        .extended = false,
        .rtr = false,
    };
    record_obd_response(&frame, payload, length);
    return !s_waiting_for_response;
}

bool obd_client_test_expire_request(uint8_t requested_pid, int64_t elapsed_us)
{
    memset(&s_mode01_latency, 0, sizeof(s_mode01_latency));
    s_timeout_floor_us = 0;
    s_timeout_floor_successes = 0U;
    memset(&s_pid_status[requested_pid], 0, sizeof(s_pid_status[requested_pid]));
    s_waiting_for_response = true;
    s_requested_pid = requested_pid;
    s_request_sent_us = esp_timer_get_time();
    return expire_obd_request(s_request_sent_us + elapsed_us);
}

bool obd_client_test_adaptive_timeout_late_response_and_gap(void)
{
    parameter_manager_init();
    memset(&s_mode01_latency, 0, sizeof(s_mode01_latency));
    memset(&s_late_response, 0, sizeof(s_late_response));
    memset(s_pid_status, 0, sizeof(s_pid_status));
    s_timeout_floor_us = 0;
    s_timeout_floor_successes = 0U;
    s_pid_source_valid[0x05U] = false;
    s_pid_source_valid[0x0CU] = false;
    s_waiting_for_response = true;
    s_vehicle_info_pid_waiting = false;
    s_requested_pid = 0x05U;
    s_request_sent_us = 1000LL;
    s_pid_source_valid[0x05U] = true;
    s_pid_source_id[0x05U] = OBD_RESPONSE_ID_FIRST;
    s_pid_source_extended[0x05U] = false;

    bool ok = !expire_obd_request(200999LL) &&
              expire_obd_request(201000LL) &&
              !s_waiting_for_response && s_requested_pid == 0U &&
              s_timeout_floor_us == 300000LL &&
              s_mode01_latency.samples[0].duration_us == 200000U &&
              mode01_response_timeout_us() == OBD_RESPONSE_TIMEOUT_MAX_US &&
              s_next_request_us == 201000LL + OBD_INTER_REQUEST_GAP_US;

    s_waiting_for_response = true;
    s_requested_pid = 0x0CU;
    s_request_sent_us = 205000LL;
    const uint8_t late_coolant[] = {0x41U, 0x05U, 0x64U};
    const can_frame_t frame = {
        .id = OBD_RESPONSE_ID_FIRST,
        .dlc = 8U,
        .extended = false,
        .rtr = false,
    };
    record_obd_response_at(&frame, late_coolant, sizeof(late_coolant), 211000LL);
    ok = ok && s_waiting_for_response && s_requested_pid == 0x0CU &&
         s_pid_status[0x05U].last_success_us == 211000LL;

    for (uint8_t i = 0U; i < OBD_TIMEOUT_FLOOR_SUCCESS_RESET_COUNT; ++i) {
        const int64_t sent_us = 300000LL + (int64_t)i * 100000LL;
        s_waiting_for_response = true;
        s_requested_pid = 0x05U;
        s_request_sent_us = sent_us;
        record_obd_response_at(&frame, late_coolant, sizeof(late_coolant),
                               sent_us + 50000LL);
        ok = ok && !s_waiting_for_response &&
             s_next_request_us == sent_us + 50000LL + OBD_INTER_REQUEST_GAP_US;
    }
    const int64_t adaptive_timeout_us =
        (int64_t)(s_mode01_latency.ema_us * 4.0);
    return ok && s_timeout_floor_us == 0 &&
           mode01_response_timeout_us() == adaptive_timeout_us;
}

bool obd_client_test_uds_pending_timing(void)
{
    memset(&s_uds22_latency, 0, sizeof(s_uds22_latency));
    memset(&s_uds_pending_latency, 0, sizeof(s_uds_pending_latency));
    s_uds_request_started_us[0] = 1000U;
    s_uds_request_service[0] = 0x22U;
    s_next_request_us = 70000LL;

    uds_event_t event = {.type = UDS_EVENT_RESPONSE_PENDING};
    record_uds_event_timing(0U, &event, 51000LL);
    const bool pending_separate =
        s_uds_pending_latency.completions == 1U &&
        s_uds_pending_latency.samples[0].duration_us == 50000U &&
        s_uds22_latency.completions == 0U &&
        s_next_request_us == 70000LL &&
        s_uds_request_started_us[0] == 51000U;

    event.type = UDS_EVENT_RESPONSE;
    record_uds_event_timing(0U, &event, 81000LL);
    return pending_separate && s_uds22_latency.completions == 1U &&
           s_uds22_latency.samples[0].duration_us == 30000U &&
           s_uds_request_started_us[0] == 0U &&
           s_next_request_us == 81000LL + OBD_INTER_REQUEST_GAP_US;
}

bool obd_client_test_scheduler_arbiter(void)
{
    return scheduler_choose_did(true, true, true, true, false, false) &&
           !scheduler_choose_did(true, true, true, true, false, true) &&
           !scheduler_choose_did(true, true, true, false, false, false) &&
           scheduler_choose_did(true, true, true, false, true, true) &&
           scheduler_choose_did(true, false, true, true, false, false) &&
           scheduler_choose_did(true, false, true, false, false, false) &&
           !scheduler_choose_did(true, false, true, false, false, true) &&
           scheduler_choose_did(false, false, true, false, false, false) &&
           !scheduler_choose_did(true, false, false, false, false, false);
}
#endif

static void log_controller_diagnostics(int64_t now_us)
{
    if (can_discovery_is_idle()) {
        return;
    }
    if (s_last_diag_attempt_us != 0 &&
        (now_us - s_last_diag_attempt_us) < 5000000LL) {
        return;
    }
    s_last_diag_attempt_us = now_us;

    can_diagnostics_t diag;
    esp_err_t err = can_read_diagnostics(&diag);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not read TWAI diagnostics: %s", esp_err_to_name(err));
        return;
    }

    const bool first_diag = (s_last_diag_success_us == 0);
    uint32_t interval_frames = first_diag ? 0U : s_rx_frames_since_diag;
    int64_t interval_us = first_diag ? 0 : now_us - s_last_diag_success_us;
    /* Start every successful diagnostic interval from a clean RX-frame baseline. */
    s_rx_frames_since_diag = 0;
    s_last_diag_success_us = now_us;

    const uint64_t avg_fps_x100 = interval_us > 0
        ? ((uint64_t)interval_frames * 100000000ULL) / (uint64_t)interval_us
        : 0;
    const char *state_name = "unknown";
    switch (diag.state) {
    case CAN_CONTROLLER_STOPPED:
        state_name = "stopped";
        break;
    case CAN_CONTROLLER_RUNNING:
        state_name = "running";
        break;
    case CAN_CONTROLLER_BUS_OFF:
        state_name = "bus-off";
        break;
    case CAN_CONTROLLER_RECOVERING:
        state_name = "recovering";
        break;
    }

    if (s_have_last_rx_frame) {
        obd_log_deferred(ESP_LOG_INFO,
                 "TWAI diag: state=%s TX/RX-queue=%lu/%lu handoff-queue=%lu handoff-dropped=%lu TEC/REC=%lu/%lu TX-failed=%lu RX-missed=%lu RX-overrun=%lu arbitration-lost=%lu bus-errors=%lu alerts=0x%08lX; RXavg=%lu.%02lu fps total=%lu unique-IDs=%lu%s last=%s0x%0*lX/DLC=%u",
                 state_name,
                 (unsigned long)diag.tx_queue_depth,
                 (unsigned long)diag.rx_queue_depth,
                 (unsigned long)diag.rx_handoff_queue_depth,
                 (unsigned long)diag.rx_handoff_dropped_count,
                 (unsigned long)diag.tx_error_counter,
                 (unsigned long)diag.rx_error_counter,
                 (unsigned long)diag.tx_failed_count,
                 (unsigned long)diag.rx_missed_count,
                 (unsigned long)diag.rx_overrun_count,
                 (unsigned long)diag.arbitration_lost_count,
                 (unsigned long)diag.bus_error_count,
                 (unsigned long)diag.alerts,
                 (unsigned long)(avg_fps_x100 / 100ULL),
                 (unsigned long)(avg_fps_x100 % 100ULL),
                 (unsigned long)s_total_rx_frames,
                 (unsigned long)s_unique_ids_count,
                 s_unique_ids_table_full ? "+ (table full)" : "",
                 s_last_rx_extended ? "EXT:" : "STD:",
                 s_last_rx_extended ? 8 : 3,
                 (unsigned long)s_last_rx_id, (unsigned)s_last_rx_dlc);
    } else {
        obd_log_deferred(ESP_LOG_INFO,
                 "TWAI diag: state=%s TX/RX-queue=%lu/%lu handoff-queue=%lu handoff-dropped=%lu TEC/REC=%lu/%lu TX-failed=%lu RX-missed=%lu RX-overrun=%lu arbitration-lost=%lu bus-errors=%lu alerts=0x%08lX; RXavg=0.00 fps total=0 unique-IDs=0 last=none",
                 state_name,
                 (unsigned long)diag.tx_queue_depth,
                 (unsigned long)diag.rx_queue_depth,
                 (unsigned long)diag.rx_handoff_queue_depth,
                 (unsigned long)diag.rx_handoff_dropped_count,
                 (unsigned long)diag.tx_error_counter,
                 (unsigned long)diag.rx_error_counter,
                 (unsigned long)diag.tx_failed_count,
                 (unsigned long)diag.rx_missed_count,
                 (unsigned long)diag.rx_overrun_count,
                 (unsigned long)diag.arbitration_lost_count,
                 (unsigned long)diag.bus_error_count,
                 (unsigned long)diag.alerts);
    }
}

static void process_vehicle_ui_commands(void)
{
    vehicle_ui_command_t command;
    while (vehicle_ui_take_command(&command)) {
        esp_err_t err = ESP_OK;
        switch (command) {
        case VEHICLE_UI_COMMAND_STOP_PID_POLLING:
            obd_client_set_pid_polling_enabled(false);
            break;
        case VEHICLE_UI_COMMAND_START_PID_POLLING:
            obd_client_set_pid_polling_enabled(true);
            break;
        case VEHICLE_UI_COMMAND_START_VEHICLE_IDENTIFICATION:
            err = obd_client_vehicle_identify();
            break;
        case VEHICLE_UI_COMMAND_START_DID_SCAN:
            if (manual_mode_blocks_new_requests() || !s_started || !s_polling_enabled ||
                s_can_discovery.phase != CAN_DISCOVERY_LOCKED ||
                s_did_scan.active || s_did_scan_requested) {
                err = ESP_ERR_INVALID_STATE;
            } else {
                s_did_scan_requested = true;
                ESP_LOGI(TAG, "[OEM_DID_SCAN] Waiting for the current diagnostic request to finish");
            }
            break;
        default:
            ESP_LOGW(TAG, "Ignoring unknown vehicle UI command %d", (int)command);
            continue;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Vehicle UI command %d failed: %s",
                     (int)command, esp_err_to_name(err));
        }
    }
}

#if OBD_SCHEDULER_ENABLED || (defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS)
static bool pid_is_global_header(uint8_t pid)
{
    return pid == 0x05U || pid == 0x5CU || pid == 0x42U;
}

static bool pid_is_scheduled_for_focus(const vehicle_ui_focus_t *focus,
                                       uint8_t pid)
{
    if (pid_is_global_header(pid)) return true;
    const uint32_t key = vehicle_ui_pid_focus_key(pid);
    return focus_contains_primary_metric(focus, key) ||
           focus_contains_auxiliary_metric(focus, key);
}

static bool pid_is_page_focused(const vehicle_ui_focus_t *focus, uint8_t pid)
{
    return focus_contains_primary_metric(focus,
                                         vehicle_ui_pid_focus_key(pid));
}

static bool pid_is_page_dependency_focused(const vehicle_ui_focus_t *focus,
                                           uint8_t pid)
{
    return pid == 0x33U && pid_is_page_focused(focus, 0x0BU);
}

static void pid_scheduler_force_focus_due(int64_t now_us,
                                         const vehicle_ui_focus_t *focus)
{
    size_t count = 0U;
    const parameter_descriptor_t *catalog = parameter_manager_catalog(&count);
    for (size_t i = 0U; i < count; ++i) {
        if (pid_is_page_focused(focus, catalog[i].pid) ||
            pid_is_page_dependency_focused(focus, catalog[i].pid)) {
            s_next_due_us[catalog[i].pid] = now_us;
        }
    }
}
#endif

#if OBD_SCHEDULER_ENABLED
static uint8_t select_next_pid(int64_t now_us, const vehicle_ui_focus_t *focus)
{
    if (!s_discovery_complete) return s_discovery_base;

    size_t count = 0;
    const parameter_descriptor_t *catalog = parameter_manager_catalog(&count);
    static bool supported[256];
    static bool prioritized[256];
    static uint32_t interval_ms[256];
    memset(supported, 0, sizeof(supported));
    memset(prioritized, 0, sizeof(prioritized));
    for (size_t i = 0; i < count; ++i) {
        const uint8_t pid = catalog[i].pid;
        const bool eligible = pid_is_scheduled_for_focus(focus, pid);
        const bool page_focused = pid_is_page_focused(focus, pid);
        const bool dependency_focused =
            pid_is_page_dependency_focused(focus, pid);
        supported[pid] = eligible &&
                         parameter_manager_any_ecu_supports(pid);
        prioritized[pid] = page_focused || dependency_focused;
        const uint32_t period = catalog[i].update_period_ms;
        interval_ms[pid] = period;
        parameter_manager_set_effective_interval(pid, period);
        const bool focused = page_focused || dependency_focused;
        if (focused && !s_pid_was_focused[pid]) {
            s_next_due_us[pid] = now_us;
        }
        s_pid_was_focused[pid] = focused;
    }
    return pid_scheduler_select(catalog, count, supported, s_next_due_us,
                                interval_ms, prioritized, now_us);
}
#endif

static void format_hex_bytes(const uint8_t *data, size_t length, char *buffer,
                             size_t buffer_len)
{
    if (buffer == NULL || buffer_len == 0U) return;
    size_t used = 0U;
    buffer[0] = '\0';
    if (data == NULL || length == 0U) return;
    for (size_t i = 0; i < length; ++i) {
        int written = snprintf(buffer + used, buffer_len - used,
                               (i == 0U) ? "%02X" : " %02X", data[i]);
        if (written < 0 || (size_t)written >= buffer_len - used) {
            break;
        }
        used += (size_t)written;
    }
}

static const char *nrc_name(uint8_t nrc)
{
    switch (nrc) {
    case 0x10U: return "GENERAL_REJECT";
    case 0x11U: return "SERVICE_NOT_SUPPORTED";
    case 0x12U: return "SUBFUNCTION_NOT_SUPPORTED";
    case 0x13U: return "INCORRECT_MESSAGE_LENGTH_OR_INVALID_FORMAT";
    case 0x14U: return "RESPONSE_TOO_LONG";
    case 0x21U: return "BUSY_REPEAT_REQUEST";
    case 0x22U: return "CONDITIONS_NOT_CORRECT";
    case 0x24U: return "REQUEST_SEQUENCE_ERROR";
    case 0x25U: return "NO_RESPONSE_FROM_SUBNET_COMPONENT";
    case 0x26U: return "FAILURE_PREVENTS_EXECUTION_OF_REQUEST";
    case 0x31U: return "REQUEST_OUT_OF_RANGE";
    case 0x33U: return "SECURITY_ACCESS_DENIED";
    case 0x35U: return "INVALID_KEY";
    case 0x36U: return "EXCEED_NUMBER_OF_ATTEMPTS";
    case 0x37U: return "REQUIRED_TIME_DELAY_NOT_EXPIRED";
    case 0x78U: return "RESPONSE_PENDING";
    default: return "UNKNOWN";
    }
}

static void log_oem_did_scan_summary(void)
{
    const uint32_t total = s_did_scan.total_count;
    const uint32_t positive = s_did_scan.positive_count;
    const uint32_t negative = s_did_scan.negative_count;
    const uint32_t timeout = s_did_scan.timeout_count;
    ESP_LOGI(TAG, "[OEM_DID_SCAN] SUMMARY total=%lu positive=%lu negative=%lu timeout=%lu error=%lu",
             (unsigned long)total,
             (unsigned long)positive,
             (unsigned long)negative,
             (unsigned long)timeout, (unsigned long)s_did_scan.error_count);
}

static size_t obd_client_did_build_request(const uds_did_descriptor_t *descriptor,
                                             uint8_t request[4])
{
    if (descriptor == NULL || request == NULL) return 0U;
    switch (descriptor->service) {
    case 0x22U:
        request[0] = 0x22U;
        request[1] = (uint8_t)(descriptor->did >> 8);
        request[2] = (uint8_t)descriptor->did;
        return 3U;
    case 0x21U:
        if (descriptor->did > 0xFFU) return 0U;
        request[0] = 0x21U;
        request[1] = (uint8_t)descriptor->did;
        return 2U;
    case 0x2CU:
        if (descriptor->subfunction == 0U) return 0U;
        request[0] = 0x2CU;
        request[1] = descriptor->subfunction;
        request[2] = (uint8_t)(descriptor->did >> 8);
        request[3] = (uint8_t)descriptor->did;
        return 4U;
    default:
        return 0U;
    }
}

static bool obd_client_did_scan_same_request(const uds_did_descriptor_t *a,
                                            const uds_did_descriptor_t *b)
{
    return a != NULL && b != NULL &&
           a->service == b->service &&
           a->subfunction == b->subfunction &&
           a->did == b->did;
}

static esp_err_t obd_client_did_send_descriptor(uint8_t ecu_index,
                                                const uds_did_descriptor_t *descriptor,
                                                uint64_t now_us)
{
    if (ecu_index >= OBD_ECU_COUNT || descriptor == NULL) return ESP_ERR_INVALID_ARG;
    switch (descriptor->service) {
    case 0x22U:
    {
        const esp_err_t err =
            uds_client_read_did(&s_uds[ecu_index], descriptor->did, now_us);
        track_uds_request(ecu_index, err, descriptor->service, now_us);
        return err;
    }
    case 0x21U:
        if (descriptor->did > 0xFFU) return ESP_ERR_INVALID_ARG;
    {
        const esp_err_t err = uds_client_read_local_identifier(
            &s_uds[ecu_index], (uint8_t)descriptor->did, now_us);
        track_uds_request(ecu_index, err, descriptor->service, now_us);
        return err;
    }
    case 0x2CU:
    {
        const esp_err_t err = uds_client_read_bmw_local_identifier(
            &s_uds[ecu_index], descriptor->did, now_us);
        track_uds_request(ecu_index, err, descriptor->service, now_us);
        return err;
    }
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static void obd_client_did_scan_handle_event(uint8_t ecu_index,
                                            const uds_event_t *event)
{
    if (!s_did_scan.active || s_did_scan.state != OBD_DID_SCAN_STATE_RUNNING ||
        ecu_index != s_did_scan.ecu_index || event == NULL) {
        return;
    }
    if (s_did_scan.queue_index >= s_did_scan.queue_count) {
        return;
    }

    const uds_did_descriptor_t *descriptor = s_did_scan.queue[s_did_scan.queue_index];
    if (descriptor == NULL) {
        return;
    }
    const bool extended = s_can_config.extended_ids;
    const uint32_t tx_can_id = s_uds[ecu_index].transport.config.tx_id;
    const uint32_t rx_can_id = s_uds[ecu_index].transport.config.rx_id;
    const int64_t duration_ms = (esp_timer_get_time() - s_did_scan.request_sent_us) / 1000LL;
    uint8_t tx_request[4] = {0};
    const size_t tx_request_length = obd_client_did_build_request(descriptor, tx_request);

    if (event->type == UDS_EVENT_RESPONSE) {
        if (event->service == descriptor->service && event->did == descriptor->did) {
            s_did_scan.positive_count += 1U;
            s_did_scan.total_count += 1U;
            if (s_dp.set.count > 0U &&
                !did_poll_contains_key(&s_dp.set, did_poll_key(descriptor))) {
                ESP_LOGW(TAG,
                         "[DID_OUT_OF_PROFILE] DID=0x%04X SERVICE=0x%02X NAME=\"%s\" positive but not in the active profile poll set",
                         descriptor->did, descriptor->service,
                         descriptor->name != NULL ? descriptor->name : "unknown");
            }
            char response_hex[256] = {0};
            format_hex_bytes(event->data, event->data_length, response_hex, sizeof(response_hex));
            char request_hex[64] = {0};
            format_hex_bytes(tx_request, tx_request_length, request_hex, sizeof(request_hex));
            ESP_LOGI(TAG,
                     "[OEM_DID_SCAN] TIME=%lld ECU=%s CAN_FORMAT=%s BITRATE=%lu TX_CAN_ID=0x%0*lX RX_CAN_ID=0x%0*lX SERVICE=0x%02X IDENTIFIER=0x%04X TX_UDS=[%s] RX_UDS=[%s] STATUS=POSITIVE DATA_LENGTH=%u DATA=[%s] DECODER=%s DURATION_MS=%lld",
                     (long long)(esp_timer_get_time() / 1000LL),
                     oem_did_scan_role_name(s_did_scan.role),
                     extended ? "29BIT" : "11BIT",
                     (unsigned long)(s_can_config.bitrate / 1000U),
                     extended ? 8 : 3,
                     (unsigned long)tx_can_id,
                     extended ? 8 : 3,
                     (unsigned long)rx_can_id,
                     descriptor->service,
                     descriptor->did,
                     request_hex,
                     response_hex,
                     (unsigned)event->data_length,
                     response_hex,
                     descriptor->decoder != NULL ? descriptor->decoder : "raw only",
                     (long long)duration_ms);
            obd_client_did_scan_append_record("positive", descriptor->did, tx_request,
                                              tx_request_length, event->data,
                                              event->data_length, "POSITIVE", 0U,
                                              event->data_length > 7U, duration_ms);
            size_t catalog_count = 0U;
            const uds_did_descriptor_t *catalog =
                uds_did_catalog_table(&catalog_count);
            size_t decoded_count = 0U;
            for (size_t i = 0U; i < catalog_count; ++i) {
                const uds_did_descriptor_t *candidate = &catalog[i];
                if (candidate->role != s_did_scan.role ||
                    !obd_client_did_scan_same_request(candidate, descriptor)) {
                    continue;
                }
                if (candidate != descriptor && !candidate->manual_probe_allowed) {
                    continue;
                }
                if (s_did_scan.profile_id[0] != '\0' &&
                    candidate->profile_id != NULL &&
                    candidate->profile_id[0] != '\0' &&
                    strcmp(candidate->profile_id, s_did_scan.profile_id) != 0) {
                    continue;
                }
                if (!s_did_scan.allow_experimental &&
                    candidate->validation < UDS_DID_VALIDATION_SOURCE_BACKED) {
                    continue;
                }
                double decoded_value = 0.0;
                if (!uds_did_catalog_decode(candidate, event->data,
                                            event->data_length, &decoded_value)) {
                    continue;
                }
                ++decoded_count;
                ESP_LOGI(TAG,
                         "[OEM_DID_DECODE] DID=0x%04X PROFILE=%s NAME=\"%s\" VALUE=%.6f UNIT=%s DECODE_KIND=%u FORMULA=raw*%.12g%+.12g STATUS=CANDIDATE_NOT_VEHICLE_VERIFIED",
                         candidate->did,
                         candidate->profile_id != NULL ? candidate->profile_id : "unknown",
                         candidate->name != NULL ? candidate->name : "unknown",
                         decoded_value,
                         candidate->unit != NULL ? candidate->unit : "raw",
                         (unsigned)candidate->decode_kind,
                         candidate->scale,
                         candidate->offset);
                if (s_did_scan.session_file != NULL) {
                    fprintf(s_did_scan.session_file,
                            "[OEM_DID_DECODE]\nDID=0x%04X\nPROFILE=%s\nNAME=%s\nVALUE=%.9f\nUNIT=%s\nDECODE_KIND=%u\nSCALE=%.12g\nOFFSET=%.12g\nSTATUS=CANDIDATE_NOT_VEHICLE_VERIFIED\n",
                            candidate->did,
                            candidate->profile_id != NULL ? candidate->profile_id : "unknown",
                            candidate->name != NULL ? candidate->name : "unknown",
                            decoded_value,
                            candidate->unit != NULL ? candidate->unit : "raw",
                            (unsigned)candidate->decode_kind,
                            candidate->scale,
                            candidate->offset);
                    fflush(s_did_scan.session_file);
                }
            }
            if (decoded_count == 0U) {
                ESP_LOGI(TAG,
                         "[OEM_DID_DECODE] DID=0x%04X NAME=\"%s\" STATUS=RAW_ONLY DATA_LENGTH=%u DATA=[%s] UNIT=%s",
                         descriptor->did,
                         descriptor->name != NULL ? descriptor->name : "unknown",
                         (unsigned)event->data_length,
                         response_hex,
                         descriptor->unit != NULL ? descriptor->unit : "raw");
                if (s_did_scan.session_file != NULL) {
                    fprintf(s_did_scan.session_file,
                            "[OEM_DID_DECODE]\nDID=0x%04X\nNAME=%s\nSTATUS=RAW_ONLY\nDATA_LENGTH=%u\nDATA=[%s]\nUNIT=%s\n",
                            descriptor->did,
                            descriptor->name != NULL ? descriptor->name : "unknown",
                            (unsigned)event->data_length,
                            response_hex,
                            descriptor->unit != NULL ? descriptor->unit : "raw");
                    fflush(s_did_scan.session_file);
                }
            }
            s_did_scan.queue_index += 1U;
            s_did_scan.waiting_for_response = false;
            s_did_scan.current_did = 0U;
            return;
        }
    }

    if (event->type == UDS_EVENT_NEGATIVE_RESPONSE) {
        if (event->did == descriptor->did && event->service == descriptor->service) {
            s_did_scan.negative_count += 1U;
            s_did_scan.total_count += 1U;
            char request_hex[64] = {0};
            char negative_hex[32] = {0};
            const uint8_t negative_response[3] = {0x7FU, descriptor->service, event->nrc};
            format_hex_bytes(tx_request, tx_request_length, request_hex, sizeof(request_hex));
            format_hex_bytes(negative_response, sizeof(negative_response), negative_hex, sizeof(negative_hex));
            ESP_LOGI(TAG,
                     "[OEM_DID_SCAN] ECU=%s SERVICE=0x%02X IDENTIFIER=0x%04X TX_UDS=[%s] RX_UDS=[%s] STATUS=NEGATIVE NRC=0x%02X NRC_NAME=%s DURATION_MS=%lld",
                     oem_did_scan_role_name(s_did_scan.role),
                     descriptor->service,
                     descriptor->did,
                     request_hex,
                     negative_hex,
                     event->nrc,
                     nrc_name(event->nrc),
                     (long long)duration_ms);
            obd_client_did_scan_append_record("negative", descriptor->did, tx_request,
                                              tx_request_length, negative_response,
                                              sizeof(negative_response), "NEGATIVE",
                                              event->nrc, false, duration_ms);
            s_did_scan.queue_index += 1U;
            s_did_scan.waiting_for_response = false;
            s_did_scan.current_did = 0U;
            return;
        }
    }

    if (event->type == UDS_EVENT_ERROR && s_did_scan.waiting_for_response) {
        if (event->error == UDS_ERROR_TRANSPORT &&
            s_uds[ecu_index].transport_event.error == ISOTP_ERROR_FLOW_CONTROL) {
            s_did_scan.waiting_for_response = false;
            s_did_scan.current_did = 0U;
            s_did_scan.next_retry_us = esp_timer_get_time() + OBD_TX_ERROR_RETRY_US;
            ESP_LOGW(TAG, "[OEM_DID_SCAN] Flow control failed; retrying the same DID");
            return;
        }
        const bool timeout = event->error == UDS_ERROR_TIMEOUT ||
            (event->error == UDS_ERROR_TRANSPORT &&
             (s_uds[ecu_index].transport_event.error == ISOTP_ERROR_RX_TIMEOUT ||
              s_uds[ecu_index].transport_event.error == ISOTP_ERROR_TX_TIMEOUT));
        if (timeout) ++s_did_scan.timeout_count;
        else ++s_did_scan.error_count;
        s_did_scan.total_count += 1U;
        const char *status = timeout ? "TIMEOUT" : "ERROR";
        char request_hex[64] = {0};
        format_hex_bytes(tx_request, tx_request_length, request_hex, sizeof(request_hex));
        ESP_LOGI(TAG,
                 "[OEM_DID_SCAN] ECU=%s SERVICE=0x%02X IDENTIFIER=0x%04X TX_UDS=[%s] RX_UDS=[] STATUS=%s UDS_ERROR=%u ISOTP_ERROR=%u DURATION_MS=%lld",
                 oem_did_scan_role_name(s_did_scan.role), descriptor->service,
                 descriptor->did, request_hex, status, (unsigned)event->error,
                 (unsigned)s_uds[ecu_index].transport_event.error, (long long)duration_ms);
        obd_client_did_scan_append_record(timeout ? "timeout" : "error", descriptor->did, tx_request,
                                          tx_request_length, NULL, 0U,
                                          status, 0U, false, duration_ms);
        s_did_scan.queue_index += 1U;
        s_did_scan.waiting_for_response = false;
        s_did_scan.current_did = 0U;
    }
}

static void obd_client_did_scan_reset_state(void)
{
    obd_client_did_scan_close_session();
    memset(&s_did_scan, 0, sizeof(s_did_scan));
    s_did_scan.state = OBD_DID_SCAN_STATE_IDLE;
    s_did_scan.active = false;
    s_did_scan.current_did = 0U;
    s_did_scan.queue_count = 0U;
    s_did_scan.queue_index = 0U;
    s_did_scan.total_count = 0U;
}

static bool obd_client_did_scan_candidate_allowed(const uds_did_descriptor_t *candidate,
                                                   diag_ecu_role_t role,
                                                   const char *profile_id,
                                                   bool bmw_known)
{
    const bool broad_scan = profile_id == NULL || profile_id[0] == '\0';
    if (candidate == NULL || candidate->role != role ||
        uds_did_catalog_is_excluded(candidate->did)) return false;
    if (candidate->profile_id != NULL &&
        strcmp(candidate->profile_id, "vag-uds-identity") == 0) return false;
    if (candidate->service == 0x2CU && !bmw_known) return false;
    if (broad_scan) return true;
    if (!candidate->manual_probe_allowed ||
        candidate->validation < UDS_DID_VALIDATION_SOURCE_BACKED) return false;
    return candidate->profile_id == NULL || candidate->profile_id[0] == '\0' ||
           strcmp(candidate->profile_id, profile_id) == 0;
}

esp_err_t obd_client_did_scan_start(uint8_t ecu_index, const char *profile_id)
{
    if (manual_mode_blocks_new_requests()) return ESP_ERR_INVALID_STATE;
    if (ecu_index >= OBD_ECU_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_started || !s_polling_enabled ||
        s_can_discovery.phase != CAN_DISCOVERY_LOCKED) {
        ESP_LOGW(TAG, "[OEM_DID_SCAN] Refused: CAN link is not verified and locked");
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_uds_channel_used[ecu_index]) {
        return ESP_ERR_NOT_FOUND;
    }
    if (s_did_scan.state == OBD_DID_SCAN_STATE_RUNNING || s_did_scan.active ||
        (s_vehicle_identification_pending && !s_vehicle_vin_stage_done) ||
        s_waiting_for_response ||
        obd_client_any_uds_transaction_active()) {
        return ESP_ERR_INVALID_STATE;
    }

    const isotp_config_t *route = &s_uds[ecu_index].transport.config;
    const diag_ecu_role_t observed_role = diag_ecu_role_for_rx_id(route->rx_id,
                                                                   route->extended_id);
    const bool bmw_egs_route = !route->extended_id && route->extended_addressing &&
        route->tx_id == 0x6F1U && route->rx_id == 0x618U &&
        route->tx_address == 0x18U && route->rx_address == 0xF1U;
    const bool bmw_dme_route = !route->extended_id && route->extended_addressing &&
        route->tx_id == 0x6F1U && route->rx_id == 0x612U &&
        route->tx_address == 0x12U && route->rx_address == 0xF1U;
    if ((observed_role != DIAG_ECU_ROLE_ENGINE &&
         observed_role != DIAG_ECU_ROLE_TRANSMISSION) ||
        !diag_ecu_route_is_allowed(route->tx_id, route->rx_id,
                                   route->extended_id, route->extended_id,
                                   observed_role) ||
        (route->extended_addressing && !bmw_egs_route && !bmw_dme_route) ||
        (!route->extended_addressing &&
         (route->tx_id == 0x6F1U || route->rx_id == 0x612U ||
          route->rx_id == 0x618U))) {
        ESP_LOGW(TAG,
                 "[OEM_DID_SCAN] Refused: ECU route TX=0x%lX RX=0x%lX is not enabled for read-only diagnostics",
                 (unsigned long)route->tx_id, (unsigned long)route->rx_id);
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (profile_id != NULL && profile_id[0] != '\0' &&
        !diag_ecu_profile_is_known(profile_id)) {
        ESP_LOGW(TAG,
                 "[OEM_DID_SCAN] Profile '%s' is not catalogued; continuing with source-backed manual candidates",
                 profile_id);
        profile_id = NULL;
    }

    memset(&s_did_scan, 0, sizeof(s_did_scan));
    s_did_scan.active = true;
    s_did_scan.state = OBD_DID_SCAN_STATE_RUNNING;
    s_did_scan.ecu_index = ecu_index;
    s_did_scan.role = observed_role;
    s_did_scan.allow_experimental = false;
    s_did_scan.current_did = 0U;
    s_did_scan.session_started_us = esp_timer_get_time();
    safe_copy_string(s_did_scan.profile_id, sizeof(s_did_scan.profile_id),
                     profile_id);

    size_t catalog_count = 0U;
    const uds_did_descriptor_t *catalog = uds_did_catalog_table(&catalog_count);
    const bool bmw_known = s_vehicle_identity.vin_known &&
        did_profile_brand_from_vin(s_vehicle_identity.vin) == DID_BRAND_BMW;
    for (size_t i = 0; i < catalog_count; ++i) {
        if (!obd_client_did_scan_candidate_allowed(&catalog[i], s_did_scan.role,
                                                    profile_id, bmw_known)) continue;
        bool request_already_queued = false;
        for (size_t queued = 0U; queued < s_did_scan.queue_count; ++queued) {
            if (obd_client_did_scan_same_request(s_did_scan.queue[queued],
                                                 &catalog[i])) {
                request_already_queued = true;
                break;
            }
        }
        if (request_already_queued) continue;
        if (s_did_scan.queue_count >= (sizeof(s_did_scan.queue) / sizeof(s_did_scan.queue[0]))) {
            ESP_LOGE(TAG, "[OEM_DID_SCAN] Candidate queue capacity exceeded");
            s_did_scan.state = OBD_DID_SCAN_STATE_ERROR;
            s_did_scan.active = false;
            return ESP_ERR_NO_MEM;
        }
        s_did_scan.queue[s_did_scan.queue_count++] = &catalog[i];
    }

    if (s_did_scan.queue_count == 0U) {
        s_did_scan.state = OBD_DID_SCAN_STATE_ERROR;
        s_did_scan.active = false;
        return ESP_ERR_NOT_FOUND;
    }

    s_polling_enabled = false;
    obd_client_did_scan_prepare_session_file(profile_id);
    ESP_LOGI(TAG, "[OEM_DID_SCAN] Started for ECU=%s queue_count=%lu state=%s",
             oem_did_scan_role_name(s_did_scan.role),
             (unsigned long)s_did_scan.queue_count,
             obd_did_scan_state_name(s_did_scan.state));
    return ESP_OK;
}

/*
 * D-command exploratory mode deliberately ignores profile_id. During vehicle
 * characterization we want to test candidates collected from every catalog
 * profile against the attached vehicle, rather than prematurely filtering by
 * the currently inferred ECU profile.
 */
esp_err_t obd_client_did_scan_powertrain_start(void)
{
    if (manual_mode_blocks_new_requests()) return ESP_ERR_INVALID_STATE;
    if (s_did_scan_powertrain_active) {
        return ESP_ERR_INVALID_STATE;
    }

    s_did_scan_powertrain_active = true;
    s_did_scan_powertrain_phase = 0U;
    const esp_err_t err = obd_client_did_scan_start(0U, NULL);
    if (err != ESP_OK) {
        s_did_scan_powertrain_active = false;
        s_did_scan_powertrain_phase = 0U;
        return err;
    }

    ESP_LOGI(TAG,
             "[OEM_DID_SCAN] Broad powertrain sweep queued: engine candidates, configured VAG TCU candidates, then BMW DME/EGS candidates on supported 11-bit 500-kbit/s addressing");
    return ESP_OK;
}

static void obd_client_did_scan_powertrain_continue(void)
{
    if (!s_did_scan_powertrain_active) {
        return;
    }

    while (++s_did_scan_powertrain_phase <= 3U) {
        if (s_did_scan_powertrain_phase >= 2U &&
            (!s_vehicle_identity.vin_known ||
             did_profile_brand_from_vin(s_vehicle_identity.vin) != DID_BRAND_BMW)) {
            ESP_LOGI(TAG, "[OEM_DID_SCAN] BMW-specific route skipped: BMW VIN not established");
            continue;
        }
        uint8_t ecu_index = 0U;
        uint32_t expected_rx_id = 0U;
        uint32_t expected_tx_id = 0U;
        uint8_t expected_tx_address = 0U;
        const char *phase_name = NULL;

        if (s_did_scan_powertrain_phase == 1U) {
            ecu_index = 1U;
            expected_tx_id = 0x7E1U;
            expected_rx_id = 0x7E9U;
            phase_name = "VAG TCU";
        } else if (s_did_scan_powertrain_phase == 2U) {
            ecu_index = OBD_BMW_DME_CHANNEL;
            expected_tx_id = 0x6F1U;
            expected_rx_id = 0x612U;
            expected_tx_address = 0x12U;
            phase_name = "BMW N63 DME";
        } else {
            ecu_index = OBD_BMW_EGS_CHANNEL;
            expected_tx_id = 0x6F1U;
            expected_rx_id = 0x618U;
            expected_tx_address = 0x18U;
            phase_name = "BMW EGS";
        }

        bool route_matches = ecu_index < OBD_ECU_COUNT &&
            s_uds_channel_used[ecu_index];
        if (route_matches) {
            const isotp_config_t *route = &s_uds[ecu_index].transport.config;
            route_matches = route->tx_id == expected_tx_id &&
                route->rx_id == expected_rx_id && !route->extended_id;
            if (s_did_scan_powertrain_phase == 1U) {
                route_matches = route_matches && !route->extended_addressing;
            } else {
                route_matches = route_matches && route->extended_addressing &&
                    route->tx_address == expected_tx_address &&
                    route->rx_address == 0xF1U &&
                    s_can_config.bitrate == CAN_BITRATE_500_KBPS;
            }
        }
        if (!route_matches) {
            ESP_LOGW(TAG, "[OEM_DID_SCAN] %s scan skipped: no verified supported route",
                     phase_name);
            continue;
        }

        const esp_err_t err = obd_client_did_scan_start(ecu_index, NULL);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "[OEM_DID_SCAN] %s scan could not start: %s",
                     phase_name, esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "[OEM_DID_SCAN] Starting %s candidate scan on TX=0x%lX RX=0x%lX",
                 phase_name, (unsigned long)expected_tx_id,
                 (unsigned long)expected_rx_id);
        return;
    }

    s_did_scan_powertrain_active = false;
    s_did_scan_powertrain_phase = 0U;
    ESP_LOGI(TAG, "[OEM_DID_SCAN] Broad powertrain sweep completed");
}

void obd_client_did_scan_stop(void)
{
    s_did_scan_requested = false;
    s_did_scan_powertrain_active = false;
    s_did_scan_powertrain_phase = 0U;
    if (!s_did_scan.active && s_did_scan.state == OBD_DID_SCAN_STATE_IDLE) {
        return;
    }
    if (s_did_scan.waiting_for_response && s_did_scan.ecu_index < OBD_ECU_COUNT) {
        uds_client_abort(&s_uds[s_did_scan.ecu_index]);
    }
    log_oem_did_scan_summary();
    s_did_scan.state = OBD_DID_SCAN_STATE_COMPLETED;
    s_polling_enabled = true;
    obd_client_did_scan_reset_state();
}

void obd_client_did_scan_poll(void)
{
    if (!s_did_scan.active || s_did_scan.state != OBD_DID_SCAN_STATE_RUNNING ||
        s_did_scan.ecu_index >= OBD_ECU_COUNT) {
        return;
    }
    if (s_did_scan.waiting_for_response) {
        return;
    }
    if (manual_mode_blocks_new_requests()) return;
    if (esp_timer_get_time() < s_did_scan.next_retry_us ||
        uds_client_transaction_active(&s_uds[s_did_scan.ecu_index])) return;

    if (s_did_scan.queue_index >= s_did_scan.queue_count) {
        log_oem_did_scan_summary();
        s_did_scan.state = OBD_DID_SCAN_STATE_COMPLETED;
        s_polling_enabled = true;
        obd_client_did_scan_close_session();
        obd_client_did_scan_reset_state();
        obd_client_did_scan_powertrain_continue();
        return;
    }
    const uds_did_descriptor_t *descriptor = s_did_scan.queue[s_did_scan.queue_index];
    if (descriptor == NULL) {
        s_did_scan.queue_index += 1U;
        return;
    }

    s_did_scan.current_did = descriptor->did;
    s_did_scan.request_sent_us = esp_timer_get_time();
    s_did_scan.waiting_for_response = true;
    uint8_t request[4] = {0};
    const size_t request_length = obd_client_did_build_request(descriptor, request);
    char request_hex[64] = {0};
    format_hex_bytes(request, request_length, request_hex, sizeof(request_hex));
    esp_err_t err = request_length == 0U ? ESP_ERR_INVALID_ARG :
        obd_client_did_send_descriptor(s_did_scan.ecu_index, descriptor,
                                       (uint64_t)s_did_scan.request_sent_us);
    if (err != ESP_OK) {
        s_did_scan.waiting_for_response = false;
        s_did_scan.current_did = 0U;
        ESP_LOGW(TAG, "[OEM_DID_SCAN] SERVICE=0x%02X IDENTIFIER=0x%04X request failed: %s",
                 descriptor->service, descriptor->did, esp_err_to_name(err));
        obd_client_did_scan_append_record("request_failed", descriptor->did, request,
                                          request_length, NULL, 0U,
                                          "ERROR", 0U, false, 0LL);
        if (err == ESP_ERR_INVALID_ARG || err == ESP_ERR_NOT_SUPPORTED) {
            s_did_scan.queue_index += 1U;
        } else {
            s_did_scan.next_retry_us = esp_timer_get_time() + OBD_TX_ERROR_RETRY_US;
        }
        return;
    }
    s_did_scan.next_retry_us = 0;
    ESP_LOGI(TAG,
             "[OEM_DID_SCAN] ECU=%s SERVICE=0x%02X IDENTIFIER=0x%04X TX_UDS=[%s] STATUS=REQUEST_SENT DECODER=%s",
             oem_did_scan_role_name(s_did_scan.role), descriptor->service,
             descriptor->did, request_hex,
             descriptor->decoder != NULL ? descriptor->decoder : "raw only");
    if (s_did_scan.session_file != NULL) {
        fprintf(s_did_scan.session_file,
                "[OEM_DID_SCAN]\n"
                "ECU=%s\n"
                "SERVICE=0x%02X\n"
                "IDENTIFIER=0x%04X\n"
                "TX_UDS=[%s]\n"
                "DECODER=%s\n"
                "STATUS=REQUEST_SENT\n\n",
                oem_did_scan_role_name(s_did_scan.role), descriptor->service,
                descriptor->did, request_hex,
                descriptor->decoder != NULL ? descriptor->decoder : "raw only");
        fflush(s_did_scan.session_file);
    }
}

void obd_client_set_pid_polling_enabled(bool enabled)
{
    s_pid_polling_enabled = enabled;
    if (enabled) {
        ESP_LOGI(TAG, "[PID] Polling STARTED");
    } else {
        ESP_LOGI(TAG, "[PID] Polling STOPPED");
    }
}

bool obd_client_is_pid_polling_enabled(void)
{
    return s_pid_polling_enabled;
}

esp_err_t obd_client_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    esp_err_t err = can_get_config(&s_can_config);
    if (err != ESP_OK) return err;
    can_discovery_init(&s_can_discovery, &s_can_config);
    s_can_discovery_enabled = true;
    s_discovery_retry_us = 0;
    err = begin_can_candidate_listen(esp_timer_get_time());
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start passive CAN candidate scan: %s", esp_err_to_name(err));
        return err;
    }
#if OBD_ACTIVE_TX_ENABLED
    ESP_LOGW(TAG,
             "Active OBD discovery is explicitly enabled: Listen-Only candidates first; TX only after valid bus traffic");
    vehicle_ui_show_waiting_state("PASSIVE CAN SCAN");
#else
    ESP_LOGI(TAG, "Passive CAN auto-detection enabled; CAN transmission remains disabled");
    vehicle_ui_show_waiting_state("PASSIVE CAN SCAN");
#endif

    parameter_manager_init();
    err = initialize_isotp_channels();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize ISO-TP endpoints: %s", esp_err_to_name(err));
        return err;
    }
    err = obd_log_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Diagnostic log queue unavailable (%s); using synchronous logs",
                 esp_err_to_name(err));
    }

    s_started = true;
    s_pid_polling_enabled = true;
    s_vehicle_identification_started = false;
    s_vehicle_identification_pending = false;
    s_vehicle_identity_queue_index = 0U;
    obd_vehicle_reset_identity_state();
    s_waiting_for_response = false;
    s_requested_pid = 0U;
    s_discovery_base = OBD_DISCOVERY_PID;
    s_discovery_complete = false;
    s_discovery_response_seen = false;
    s_discovery_has_continuation = false;
    s_discovery_collect_until_us = 0;
    s_consecutive_misses = 0;
    s_last_obd_response_us = 0;
    memset(s_pid_status, 0, sizeof(s_pid_status));
    memset(s_pid_source_valid, 0, sizeof(s_pid_source_valid));
    memset(s_pid_source_id, 0, sizeof(s_pid_source_id));
    memset(s_pid_source_extended, 0, sizeof(s_pid_source_extended));
    memset(&s_mode01_latency, 0, sizeof(s_mode01_latency));
    memset(&s_uds22_latency, 0, sizeof(s_uds22_latency));
    memset(&s_uds_pending_latency, 0, sizeof(s_uds_pending_latency));
    memset(&s_late_response, 0, sizeof(s_late_response));
    memset(s_uds_request_started_us, 0, sizeof(s_uds_request_started_us));
    memset(s_uds_request_service, 0, sizeof(s_uds_request_service));
    s_timeout_floor_us = 0;
    s_timeout_floor_successes = 0U;
    s_scheduler_total_completions = 0U;
    s_scheduler_log_completions = 0U;
    s_scheduler_log_started_us = 0;
    memset(&s_stage_timings, 0, sizeof(s_stage_timings));
    s_timing_last_completion_us = 0;
    s_request_sent_us = 0;
    s_next_request_us = esp_timer_get_time();
    s_raw_frames_logged = 0;
    s_successful_rpm_responses = 0;
    s_successful_coolant_responses = 0;
    s_last_diag_attempt_us = 0;
    s_last_diag_success_us = 0;
    s_last_rx_error_log_us = 0;
    s_rx_error_count = 0;
    s_last_overflow_poll_us = 0;
    s_last_overflow_log_us = 0;
    s_last_overflow_error_log_us = 0;
    s_last_rx_missed_count = 0U;
    s_last_rx_overrun_count = 0U;
    s_last_rx_handoff_dropped_count = 0U;
    s_total_rx_frames = 0;
    s_rx_frames_since_diag = 0;
    s_have_last_rx_frame = false;
    s_last_rx_extended = false;
    s_last_rx_id = 0;
    s_last_rx_dlc = 0;
    s_unique_ids_count = 0;
    s_unique_ids_table_full = false;
    memset(s_unique_ids, 0, sizeof(s_unique_ids));
    memset(s_next_due_us, 0, sizeof(s_next_due_us));
    memset(s_pid_was_focused, 0, sizeof(s_pid_was_focused));
    s_last_scheduler_lag_us = 0;
    ESP_LOGI(TAG, "Monitor ready: configured bitrate=%lu kbps CAN IDs=%s; live bus monitoring active",
             (unsigned long)(s_can_config.bitrate / 1000U),
             s_can_config.extended_ids ? "29-bit" : "11-bit");
#if OBD_ACTIVE_TX_ENABLED
    ESP_LOGI(TAG, "OBD response filters configured for %s addressing",
             s_can_config.extended_ids ? "29-bit" : "11-bit");
#endif
    ESP_LOGI(TAG, "First raw CAN frame logs at INFO, later frames at DEBUG; OBD PIDs use the Parameter Manager and ISO-TP");
    return ESP_OK;
}

static void did_poll_reset(void)
{
    vehicle_ui_clear_dids();
    memset(&s_dp, 0, sizeof(s_dp));
    s_dp.current = -1;
}

static void did_poll_update_focus_due(did_poll_set_t *set,
                                      uint32_t previous_focus_keys[],
                                      uint8_t *previous_count,
                                      int64_t now_us,
                                      const vehicle_ui_focus_t *focus)
{
    if (set == NULL || previous_focus_keys == NULL || previous_count == NULL ||
        focus == NULL) return;
    if (focus->active) {
        const uint8_t focus_count =
            focus->metric_count < VEHICLE_UI_FOCUS_MAX_METRICS
                ? focus->metric_count : VEHICLE_UI_FOCUS_MAX_METRICS;
        for (size_t i = 0U; i < focus_count; ++i) {
            bool previously_focused = false;
            for (size_t j = 0U; j < *previous_count; ++j) {
                if (focus->metric_keys[i] == previous_focus_keys[j]) {
                    previously_focused = true;
                    break;
                }
            }
            if (previously_focused) continue;
            for (size_t j = 0U; j < set->count; ++j) {
                did_poll_entry_t *entry = &set->entries[j];
                if (entry->descriptor != NULL &&
                    (entry->state == DID_POLL_SUPPORTED ||
                     entry->state == DID_POLL_NOT_READY) &&
                    did_poll_key(entry->descriptor) == focus->metric_keys[i]) {
                    entry->next_due_us = now_us;
                    break;
                }
            }
        }
        *previous_count = focus_count;
        memcpy(previous_focus_keys, focus->metric_keys,
               (size_t)*previous_count * sizeof(previous_focus_keys[0]));
    } else {
        *previous_count = 0U;
    }
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_did_focus_change_due(void)
{
    const uds_did_descriptor_t descriptor = {
        .role = DIAG_ECU_ROLE_ENGINE,
        .service = 0x22U,
        .did = 0x1010U,
    };
    did_poll_set_t set = {0};
    set.count = 1U;
    set.entries[0] = (did_poll_entry_t) {
        .descriptor = &descriptor,
        .state = DID_POLL_SUPPORTED,
        .next_due_us = 5000000LL,
        .last_positive_us = 1000000LL,
    };
    uint32_t previous_focus_keys[VEHICLE_UI_FOCUS_MAX_METRICS] = {0};
    uint8_t previous_count = 0U;
    const vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 1U,
        .metric_keys = {did_poll_key(&descriptor)},
    };
    did_poll_update_focus_due(&set, previous_focus_keys, &previous_count,
                              2000000LL, &focus);
    if (set.entries[0].next_due_us != 2000000LL ||
        set.entries[0].last_positive_us != 1000000LL) {
        return false;
    }
    did_poll_update_focus_due(&set, previous_focus_keys, &previous_count,
                              3000000LL, &focus);
    return set.entries[0].next_due_us == 2000000LL &&
           set.entries[0].last_positive_us == 1000000LL;
}
#endif

static const char *did_poll_phase_name(void)
{
    return s_dp.phase == DID_POLL_PHASE_ACTIVE ? "ACTIVE" : "DISCOVERY";
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
static bool s_test_did_capture;
static bool s_test_did_published;
static double s_test_did_value;
#endif

static void did_poll_publish(const did_poll_entry_t *entry, double value,
                             const char *state, int64_t now_us, const char *name_override)
{
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
    if (s_test_did_capture) {
        s_test_did_published = state == NULL;
        s_test_did_value = value;
        return;
    }
#endif
    vehicle_ui_update_did(did_poll_key(entry->descriptor),
                          name_override != NULL ? name_override : entry->descriptor->name,
                          entry->descriptor->unit, (float)value, state,
                          entry->interval_ms, now_us);
}

static void did_poll_transmission_response(void)
{
    if (s_dp.transmission_responded) return;
    s_dp.transmission_responded = true;
    for (size_t i = 0U; i < s_dp.set.count; ++i) {
        did_poll_entry_t *entry = &s_dp.set.entries[i];
        if (entry->descriptor->role == DIAG_ECU_ROLE_TRANSMISSION &&
            entry->state == DID_POLL_SKIPPED) {
            entry->state = DID_POLL_UNTESTED;
        }
    }
    ESP_LOGI(TAG, "[DID_POLL] Transmission route responded; DID interpretations remain model candidates");
}

static void did_poll_timeout(size_t index, int64_t now_us)
{
    did_poll_entry_t *entry = &s_dp.set.entries[index];
    if (entry->descriptor->role != DIAG_ECU_ROLE_TRANSMISSION ||
        s_dp.transmission_responded) {
        did_poll_record_timeout(&s_dp.set, index, now_us);
        return;
    }
    entry->state = DID_POLL_SKIPPED;
    if (s_dp.transmission_silent_count < OBD_TCU_DISCOVERY_SILENCE_LIMIT) {
        ++s_dp.transmission_silent_count;
    }
    ESP_LOGW(TAG, "[DID_POLL] TCU route silent (%u/%u); DID support unknown",
             (unsigned)s_dp.transmission_silent_count,
             (unsigned)OBD_TCU_DISCOVERY_SILENCE_LIMIT);
    if (s_dp.transmission_silent_count >= OBD_TCU_DISCOVERY_SILENCE_LIMIT) {
        for (size_t i = 0U; i < s_dp.set.count; ++i) {
            did_poll_entry_t *candidate = &s_dp.set.entries[i];
            if (candidate->descriptor->role == DIAG_ECU_ROLE_TRANSMISSION &&
                candidate->state == DID_POLL_UNTESTED) {
                candidate->state = DID_POLL_SKIPPED;
            }
        }
        ESP_LOGW(TAG, "[DID_POLL] TCU discovery paused until connection/identity reset; no response");
    }
}

/* Builds the profile pool from the VIN/ECU identity and arms the supported-DID rounds. */
static void did_poll_arm_after_identity(void)
{
    did_poll_reset();
    if (!s_uds_channel_used[0]) return;

    s_dp.brand = did_profile_brand_from_vin(s_vehicle_identity.vin_known ? s_vehicle_identity.vin : NULL);
    if (s_dp.brand == DID_BRAND_UNKNOWN) {
        ESP_LOGW(TAG, "[PROFILE] VIN brand unknown; automatic DID discovery disabled");
        return;
    }
    s_dp.ecu_index = s_dp.brand == DID_BRAND_BMW ? OBD_BMW_DME_CHANNEL : 0U;
    s_dp.engine_ecu_index = s_dp.ecu_index;
    s_dp.transmission_ecu_index = s_dp.brand == DID_BRAND_BMW ? OBD_BMW_EGS_CHANNEL : 1U;
    if (!s_uds_channel_used[s_dp.ecu_index]) {
        ESP_LOGW(TAG, "[PROFILE] No matching DID route for brand %s",
                 did_profile_brand_name(s_dp.brand));
        return;
    }
    const isotp_config_t *route = &s_uds[s_dp.ecu_index].transport.config;
    if (route->extended_id) {
        ESP_LOGW(TAG, "[PROFILE] Automatic DID discovery is not configured for 29-bit routes");
        return;
    }
    const diag_ecu_role_t role = diag_ecu_role_for_rx_id(route->rx_id, route->extended_id);
    if (role != DIAG_ECU_ROLE_ENGINE ||
        !diag_ecu_route_is_allowed(route->tx_id, route->rx_id,
                                   route->extended_id, route->extended_id, role)) {
        ESP_LOGW(TAG, "[PROFILE] DID route is not allowed: TX=0x%lX RX=0x%lX",
                 (unsigned long)route->tx_id, (unsigned long)route->rx_id);
        return;
    }
    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    const size_t pool_count = did_profile_pool(
        s_dp.brand, obd_vehicle_string_known(s_vehicle_identity.f197) ? s_vehicle_identity.f197 : NULL,
        pool);
    ESP_LOGI(TAG, "[PROFILE] Fuel class=%s; candidate pool includes all brand profiles",
             s_vehicle_fuel == DID_FUEL_GASOLINE ? "GASOLINE" :
             (s_vehicle_fuel == DID_FUEL_DIESEL ? "DIESEL" : "UNKNOWN"));

    char pool_text[160] = {0};
    size_t used = 0U;
    for (size_t i = 0; i < pool_count && used + 1U < sizeof(pool_text); ++i) {
        used += (size_t)snprintf(pool_text + used, sizeof(pool_text) - used,
                                 i == 0U ? "%s" : ",%s", pool[i]);
    }
            const char *family = did_profile_engine_family(
             s_vehicle_identity.f1ad_engine_code);
    ESP_LOGI(TAG,
             "[PROFILE] BRAND=%s VIN=%s MODEL_YEAR=%s F197=\"%s\" ENGINE_FAMILY=%s ECU_PROFILE=%s MATCH=%s ROLE=%s POOL_PROFILES=%u",
             did_profile_brand_name(s_dp.brand), s_vehicle_identity.vin,
             s_vehicle_identity.model_year, s_vehicle_identity.f197,
             family != NULL ? family : "UNKNOWN",
             s_vehicle_identity.ecu_profile,
             s_vehicle_identity.match_level == OBD_VEHICLE_MATCH_EXACT ? "EXACT" :
             (s_vehicle_identity.match_level == OBD_VEHICLE_MATCH_PARTIAL ? "PARTIAL" : "UNKNOWN"),
             oem_did_scan_role_name(role), (unsigned)pool_count);
    ESP_LOGD(TAG, "[PROFILE] pool=[%s]", pool_text);

    did_poll_set_build(&s_dp.set, role, pool, pool_count);
    s_dp.set.brand = s_dp.brand;
    s_dp.set.oil_pid_supported = parameter_manager_any_ecu_supports(0x5CU);
    const uint8_t tcu_index = s_dp.transmission_ecu_index;
    const size_t tcu_pool_count = did_profile_transmission_pool(s_dp.brand, pool);
    if (tcu_pool_count == 0U) {
        ESP_LOGW(TAG, "[DID_POLL] No source-backed transmission profile for brand %s",
                 did_profile_brand_name(s_dp.brand));
    } else if (tcu_index < OBD_ECU_COUNT && s_uds_channel_used[tcu_index]) {
        const isotp_config_t *tcu_route = &s_uds[tcu_index].transport.config;
        const bool bmw = s_dp.brand == DID_BRAND_BMW;
        const bool route_matches = !tcu_route->extended_id &&
            tcu_route->tx_id == (bmw ? 0x6F1U : 0x7E1U) &&
            tcu_route->rx_id == (bmw ? 0x618U : 0x7E9U) &&
            (bmw ? (tcu_route->extended_addressing &&
                    tcu_route->tx_address == 0x18U && tcu_route->rx_address == 0xF1U &&
                    s_can_config.bitrate == CAN_BITRATE_500_KBPS)
                 : !tcu_route->extended_addressing) &&
            diag_ecu_route_is_allowed(tcu_route->tx_id, tcu_route->rx_id,
                                      false, false, DIAG_ECU_ROLE_TRANSMISSION);
        if (route_matches) {
            const size_t tcu_count = did_poll_set_append(
                &s_dp.set, DIAG_ECU_ROLE_TRANSMISSION, pool, tcu_pool_count);
            ESP_LOGI(TAG, "[DID_POLL] TCU candidate route TX=0x%lX RX=0x%lX profiles=%u DIDs=%u (ECU not yet confirmed)",
                     (unsigned long)tcu_route->tx_id, (unsigned long)tcu_route->rx_id,
                     (unsigned)tcu_pool_count, (unsigned)tcu_count);
        } else {
            ESP_LOGW(TAG, "[DID_POLL] TCU candidate route is not permitted or does not match");
        }
    } else {
        ESP_LOGW(TAG, "[DID_POLL] TCU candidate route unavailable");
    }
    const size_t count = s_dp.set.count;
    if (count == 0U) return;
    if (count == DID_POLL_MAX_ENTRIES) {
        ESP_LOGW(TAG, "[DID_POLL] Candidate capacity reached; further entries may be omitted");
    }
    s_dp.phase = DID_POLL_PHASE_DISCOVERY;
    ESP_LOGI(TAG, "[DID_POLL] Round 1 armed: %u candidate DIDs; NRC 0x31 DIDs will be excluded",
             (unsigned)count);
}

#if OBD_ACTIVE_TX_ENABLED || (defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS)
static void did_poll_handle_send_failure(size_t index, esp_err_t err, int64_t now_us)
{
    ESP_LOGW(TAG, "[DID_POLL] Request failed: %s", esp_err_to_name(err));
    if (err == ESP_ERR_INVALID_ARG || err == ESP_ERR_NOT_SUPPORTED) {
        did_poll_record_timeout(&s_dp.set, index, now_us);
    } else {
        s_dp.next_tx_retry_us = now_us + OBD_TX_ERROR_RETRY_US;
        ESP_LOGW(TAG, "[DID_POLL] Transmission failed; retrying without excluding DID");
    }
}
#endif

#if OBD_ACTIVE_TX_ENABLED || (defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS)
static bool did_poll_can_select_candidate(int64_t now_us)
{
    return s_dp.phase != DID_POLL_PHASE_IDLE && !s_dp.waiting &&
           !s_did_scan.active && !s_vehicle_identification_pending &&
           s_discovery_complete && s_uds_channel_used[s_dp.ecu_index] &&
           s_can_discovery.phase == CAN_DISCOVERY_LOCKED &&
           now_us >= s_dp.next_tx_retry_us;
}

static int did_poll_select_candidate(int64_t now_us,
                                     const vehicle_ui_focus_t *focus,
                                     bool *is_primary_metric)
{
    if (is_primary_metric != NULL) *is_primary_metric = false;
    if (!did_poll_can_select_candidate(now_us)) return -1;

    did_poll_update_focus_due(&s_dp.set, s_dp.previous_focus_keys,
                              &s_dp.previous_focus_count, now_us, focus);
    if (s_dp.phase == DID_POLL_PHASE_DISCOVERY) {
        const uint32_t *keys = focus != NULL && focus->active
            ? focus->metric_keys : NULL;
        const size_t key_count = focus != NULL && focus->active
            ? (focus->metric_count < VEHICLE_UI_FOCUS_MAX_METRICS
                   ? focus->metric_count : VEHICLE_UI_FOCUS_MAX_METRICS)
            : 0U;
        int index = did_poll_next_untested_focused(
            &s_dp.set, keys, key_count, true);
        if (index >= 0) {
            if (is_primary_metric != NULL) *is_primary_metric = true;
            return index;
        }

        const int next_probe = did_poll_next_untested_focused(
            &s_dp.set, keys, key_count, false);
        if (next_probe >= 0) {
            if (s_dp.requests_since_discovery_probe <
                DID_DISCOVERY_MAX_INTERLEAVED_REQUESTS) {
                const int due_visible = did_poll_next_due_focused(
                    &s_dp.set, now_us, keys, key_count, false);
                if (due_visible >= 0 &&
                    focus_contains_primary_metric(
                        focus, did_poll_key(
                            s_dp.set.entries[due_visible].descriptor))) {
                    if (is_primary_metric != NULL) *is_primary_metric = true;
                    return due_visible;
                }
            }
            return next_probe;
        }

        s_dp.phase = DID_POLL_PHASE_ACTIVE;
        pid_scheduler_force_focus_due(now_us, focus);
        for (size_t i = 0U; i < s_dp.set.count; ++i) {
            did_poll_entry_t *entry = &s_dp.set.entries[i];
            if (entry->descriptor == NULL ||
                (entry->state != DID_POLL_SUPPORTED &&
                 entry->state != DID_POLL_NOT_READY)) continue;
            if (focus_contains_primary_metric(
                    focus, did_poll_key(entry->descriptor))) {
                entry->next_due_us = now_us;
            }
        }
        const size_t supported = did_poll_count(&s_dp.set, DID_POLL_SUPPORTED);
        const size_t not_ready = did_poll_count(&s_dp.set, DID_POLL_NOT_READY);
        obd_log_deferred(ESP_LOG_INFO,
                 "[DID_POLL] Round 1 complete: candidates=%u supported=%u not_ready=%u excluded=%u skipped=%u oil_suppressed=%u; active poll set=%u",
                 (unsigned)s_dp.set.count, (unsigned)supported, (unsigned)not_ready,
                 (unsigned)did_poll_count(&s_dp.set, DID_POLL_EXCLUDED),
                 (unsigned)did_poll_count(&s_dp.set, DID_POLL_SKIPPED),
                 (unsigned)did_poll_count(&s_dp.set, DID_POLL_OIL_SUPPRESSED),
                 (unsigned)(supported + not_ready));
    }

    const uint32_t *keys = focus != NULL && focus->active
        ? focus->metric_keys : NULL;
    const size_t key_count = focus != NULL && focus->active
        ? (focus->metric_count < VEHICLE_UI_FOCUS_MAX_METRICS
               ? focus->metric_count : VEHICLE_UI_FOCUS_MAX_METRICS)
        : 0U;
    const int index = did_poll_next_due_focused(
        &s_dp.set, now_us, keys, key_count, false);
    if (index >= 0 && is_primary_metric != NULL) {
        *is_primary_metric = focus_contains_primary_metric(
            focus, did_poll_key(s_dp.set.entries[index].descriptor));
    }
    return index;
}

typedef struct {
    uint8_t pid;
    int did_index;
    int64_t deadline_us;
} header_refresh_t;

static bool header_refresh_due(int64_t now_us, int64_t last_success_us,
                               int64_t last_request_us, int64_t next_due_us,
                               uint32_t interval_ms, int64_t *deadline_us)
{
    if (next_due_us > now_us) return false;
    const int64_t interval_us = (int64_t)interval_ms * 1000LL;
    if (last_request_us > 0 && now_us - last_request_us < interval_us) return false;
    const int64_t deadline = last_success_us > 0
        ? last_success_us + parameter_aging_after_us(interval_ms) / 2LL : 0;
    if (now_us < deadline) return false;
    *deadline_us = deadline;
    return true;
}

static header_refresh_t select_header_refresh(const vehicle_ui_focus_t *focus,
                                              int64_t now_us, bool allow_did)
{
    header_refresh_t selected = {.pid = 0xFFU, .did_index = -1};
    if (focus == NULL || !focus->active) return selected;
    size_t catalog_count = 0U;
    const parameter_descriptor_t *catalog = parameter_manager_catalog(&catalog_count);
    for (uint8_t i = 0U; i < focus->auxiliary_count &&
                         i < VEHICLE_UI_FOCUS_MAX_AUX_METRICS; ++i) {
        const uint32_t key = focus->auxiliary_keys[i];
        int64_t deadline = 0;
        if (vehicle_ui_focus_key_is_pid(key)) {
            const uint8_t pid = vehicle_ui_focus_key_to_pid(key);
            if (!pid_is_global_header(pid) || !parameter_manager_any_ecu_supports(pid)) continue;
            for (size_t j = 0U; j < catalog_count; ++j) {
                if (catalog[j].pid != pid) continue;
                if (header_refresh_due(now_us, s_pid_status[pid].last_success_us,
                                       s_pid_status[pid].last_request_us, s_next_due_us[pid],
                                       catalog[j].update_period_ms, &deadline) &&
                    ((selected.pid == 0xFFU && selected.did_index < 0) ||
                     deadline < selected.deadline_us)) {
                    selected.pid = pid;
                    selected.did_index = -1;
                    selected.deadline_us = deadline;
                }
                break;
            }
        } else if (allow_did) {
            for (size_t j = 0U; j < s_dp.set.count; ++j) {
                const did_poll_entry_t *entry = &s_dp.set.entries[j];
                if (entry->descriptor == NULL || did_poll_key(entry->descriptor) != key) continue;
                if (entry->state == DID_POLL_SUPPORTED &&
                    header_refresh_due(now_us, entry->last_positive_us, 0,
                                       entry->next_due_us, entry->interval_ms, &deadline) &&
                    ((selected.pid == 0xFFU && selected.did_index < 0) ||
                     deadline < selected.deadline_us)) {
                    selected.pid = 0xFFU;
                    selected.did_index = (int)j;
                    selected.deadline_us = deadline;
                }
                break;
            }
        }
    }
    return selected;
}

static bool header_refresh_allowed(bool previous_auxiliary, bool pid_primary,
                                   bool did_primary, bool discovery_probe_due)
{
    return !discovery_probe_due &&
           !(previous_auxiliary && (pid_primary || did_primary));
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_header_refresh(void)
{
    static const uds_did_descriptor_t did = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x11BDU,
    };
    const uint8_t bitmap[4] = {0x08U, 0U, 0U, 0U};
    const obd_pid_status_t saved_status = s_pid_status[0x05U];
    const int64_t saved_due = s_next_due_us[0x05U];
    vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 1U,
        .metric_keys = {vehicle_ui_pid_focus_key(0x0CU)},
        .auxiliary_count = 2U,
        .auxiliary_keys = {vehicle_ui_pid_focus_key(0x05U), 0x002211BDUL},
    };
    parameter_manager_init();
    bool ok = parameter_manager_record_supported_page(0x7E8U, false, 0U, bitmap) == ESP_OK;
    memset(&s_dp, 0, sizeof(s_dp));
    s_dp.set.count = 1U;
    s_dp.set.entries[0].descriptor = &did;
    s_dp.set.entries[0].state = DID_POLL_SUPPORTED;
    s_dp.set.entries[0].interval_ms = 2000U;
    s_dp.set.entries[0].last_positive_us = 1000000LL;
    s_dp.set.entries[0].next_due_us = 3000000LL;
    s_pid_status[0x05U].last_success_us = 1000000LL;
    s_pid_status[0x05U].last_request_us = 1000000LL;
    s_next_due_us[0x05U] = 3000000LL;

    header_refresh_t selected = select_header_refresh(&focus, 4000000LL, true);
    ok = ok && selected.pid == 0xFFU && selected.did_index < 0;
    selected = select_header_refresh(&focus, 5000000LL, true);
    ok = ok && selected.pid == 0x05U && selected.did_index < 0;
    s_pid_status[0x05U].last_request_us = 4500000LL;
    selected = select_header_refresh(&focus, 5000000LL, true);
    ok = ok && selected.pid == 0xFFU && selected.did_index == 0;
    selected = select_header_refresh(&focus, 5000000LL, false);
    ok = ok && selected.pid == 0xFFU && selected.did_index < 0;
    s_dp.set.entries[0].state = DID_POLL_NOT_READY;
    selected = select_header_refresh(&focus, 5000000LL, true);
    ok = ok && selected.pid == 0xFFU && selected.did_index < 0;
    s_dp.set.entries[0].state = DID_POLL_SUPPORTED;
    s_dp.set.entries[0].next_due_us = 6000000LL;
    selected = select_header_refresh(&focus, 5000000LL, true);
    ok = ok && selected.pid == 0xFFU && selected.did_index < 0;
    focus.active = false;
    s_pid_status[0x05U].last_request_us = 1000000LL;
    selected = select_header_refresh(&focus, 5000000LL, true);
    ok = ok && selected.pid == 0xFFU && selected.did_index < 0;
    ok = ok && header_refresh_allowed(false, true, true, false) &&
         !header_refresh_allowed(true, true, false, false) &&
         !header_refresh_allowed(false, false, false, true) &&
         header_refresh_allowed(true, false, false, false);

    focus.active = true;
    s_pid_status[0x05U].last_success_us = 1000000LL;
    s_pid_status[0x05U].last_request_us = 1000000LL;
    s_next_due_us[0x05U] = 3000000LL;
    bool previous_auxiliary = false;
    unsigned refreshes = 0U;
    for (unsigned step = 0U; step < 260U; ++step) {
        const int64_t now_us = 4000000LL + (int64_t)step * 100000LL;
        const bool probe_due = step % 3U == 2U;
        bool refreshed = false;
        if (header_refresh_allowed(previous_auxiliary, true, false, probe_due)) {
            selected = select_header_refresh(&focus, now_us, false);
            if (selected.pid == 0x05U) {
                ok = ok && now_us - s_pid_status[0x05U].last_success_us <
                           parameter_aging_after_us(2000U);
                s_pid_status[0x05U].last_success_us = now_us;
                s_pid_status[0x05U].last_request_us = now_us;
                s_next_due_us[0x05U] = now_us + 2000000LL;
                ++refreshes;
                refreshed = true;
            }
        }
        previous_auxiliary = refreshed;
    }
    ok = ok && refreshes >= 5U;

    s_pid_status[0x05U] = saved_status;
    s_next_due_us[0x05U] = saved_due;
    memset(&s_dp, 0, sizeof(s_dp));
    parameter_manager_init();
    return ok;
}
#endif

static bool scheduler_choose_did(bool pid_ready, bool pid_primary,
                                 bool did_ready, bool did_primary,
                                 bool discovery_probe_due, bool last_was_did)
{
    if (did_ready && discovery_probe_due) return true;
    if (pid_primary) {
        if (did_ready && did_primary) return !last_was_did;
        return false;
    }
    if (did_primary) return true;
    if (pid_ready && did_ready) return !last_was_did;
    return did_ready;
}

static void did_poll_record_interleaved_request(bool discovery_probe)
{
    if (s_dp.phase != DID_POLL_PHASE_DISCOVERY) return;
    if (discovery_probe) {
        s_dp.requests_since_discovery_probe = 0U;
    } else if (s_dp.requests_since_discovery_probe <
               DID_DISCOVERY_MAX_INTERLEAVED_REQUESTS) {
        ++s_dp.requests_since_discovery_probe;
    }
}
#endif

#if OBD_ACTIVE_TX_ENABLED
static bool did_poll_send_candidate(int index, int64_t now_us,
                                    const vehicle_ui_focus_t *focus)
{
    if (index < 0 || (size_t)index >= s_dp.set.count ||
        s_dp.set.entries[index].descriptor == NULL) return false;
    const uds_did_descriptor_t *descriptor = s_dp.set.entries[index].descriptor;
    const uint8_t target = descriptor->role == DIAG_ECU_ROLE_TRANSMISSION
        ? s_dp.transmission_ecu_index : s_dp.engine_ecu_index;
    const esp_err_t err = obd_client_did_send_descriptor(target, descriptor, (uint64_t)now_us);
    if (err != ESP_OK) {
        did_poll_handle_send_failure((size_t)index, err, esp_timer_get_time());
        return false;
    }
    s_dp.next_tx_retry_us = 0;
    const bool primary =
        focus_contains_primary_metric(focus, did_poll_key(descriptor));
    s_dp.ecu_index = target;
    s_dp.current = index;
    s_dp.waiting = true;
    s_dp.last_was_did = true;
    did_poll_record_interleaved_request(
        s_dp.set.entries[index].state == DID_POLL_UNTESTED);
    s_dp.sent_us = now_us;
    s_dp.last_selected_valid = true;
    s_dp.last_selected_did = true;
    s_dp.last_selected_key = did_poll_key(descriptor);
    s_dp.last_selected_priority = primary ? 0U :
        focus_contains_auxiliary_metric(focus, s_dp.last_selected_key)
            ? 1U : 2U;
    return true;
}
#endif

static void did_poll_handle_event(uint8_t ecu_index, const uds_event_t *event,
                                  int64_t response_us)
{
    if (!s_dp.waiting || ecu_index != s_dp.ecu_index || event == NULL || s_dp.current < 0) return;
    did_poll_entry_t *entry = &s_dp.set.entries[s_dp.current];
    const uds_did_descriptor_t *d = entry->descriptor;
    const int64_t now_us = esp_timer_get_time();
    const long long duration_ms = (long long)((now_us - s_dp.sent_us) / 1000LL);
    const char *profile = d->profile_id != NULL ? d->profile_id : "?";

    switch (event->type) {
    case UDS_EVENT_RESPONSE: {
        if (event->service != d->service || event->did != d->did) return;
        stage_timing_add(&s_stage_timings.did_before_handler, response_us, now_us);
        double value = 0.0;
        did_poll_2104_assumption_t assumption = DID_POLL_2104_NO_ASSUMPTION;
        const bool decoded = did_poll_decode_response(entry, event->data, event->data_length,
                                                      &value, &assumption);
        const bool implausible = decoded && !uds_did_value_plausible(d, value);
        if (d->role == DIAG_ECU_ROLE_TRANSMISSION) did_poll_transmission_response();
        did_poll_record_positive(&s_dp.set, (size_t)s_dp.current, now_us);
        const uint32_t previous_oil_key = s_dp.set.selected_oil_key;
        const bool publish = did_poll_oil_response(&s_dp.set, (size_t)s_dp.current,
                                                   decoded, value);
        if (previous_oil_key == 0U && s_dp.set.selected_oil_key != 0U) {
            obd_log_deferred(ESP_LOG_INFO,
                             "[OIL_SOURCE] SELECTED SERVICE=0x%02X DID=0x%04X VALUE=%.1f; plausible candidate, not vehicle-verified",
                             d->service, d->did, value);
        }
        ++s_dp.positive_count;
        if (publish && implausible) {
            did_poll_publish(entry, 0.0, "OUT OF RANGE", now_us, NULL);
        } else if (publish && decoded) {
            did_poll_publish(entry, value, NULL, now_us,
                             assumption == DID_POLL_2104_ASSUMED_U8_MINUS_40
                                 ? "ATF temp (A-40?)"
                                 : (assumption == DID_POLL_2104_ASSUMED_S16_LE
                                     ? "ATF temp (S16LE?)" : NULL));
        } else if (publish && uds_did_engine_oil_priority(
                       d->role, d->service, d->did, d->name, d->unit) != 0U) {
            did_poll_publish(entry, 0.0, "UNDECODED", now_us, NULL);
        } else if (publish) {
            char title[32];
            char state[48];
            char short_raw[37];
            const size_t shown = event->data_length < 12U ? event->data_length : 12U;
            format_hex_bytes(event->data, shown, short_raw, sizeof(short_raw));
            (void)snprintf(title, sizeof(title), "DID 0x%04X (candidate)", d->did);
            (void)snprintf(state, sizeof(state), "RAW %s%s", short_raw,
                           event->data_length > shown ? " ..." : "");
            vehicle_ui_update_did(did_poll_key(d), title, "", 0.0f, state,
                                  entry->interval_ms, now_us);
        }
        const int64_t published_us = esp_timer_get_time();
        stage_timing_add(&s_stage_timings.did_publish, now_us, published_us);
        s_dp.waiting = false;
        {
            char raw_hex[256] = {0};
            format_hex_bytes(event->data, event->data_length, raw_hex, sizeof(raw_hex));
            if (implausible) {
                obd_log_deferred(ESP_LOG_WARN,
                     "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=IMPLAUSIBLE NAME=\"%s\" VALUE=%.3f UNIT=%s RAW_LEN=%u RAW=[%s]",
                     did_poll_phase_name(), profile, d->service, d->did,
                     d->name != NULL ? d->name : "unknown", value,
                     d->unit != NULL ? d->unit : "raw",
                     (unsigned)event->data_length, raw_hex);
            } else if (decoded && assumption != DID_POLL_2104_NO_ASSUMPTION) {
                obd_log_deferred(ESP_LOG_INFO,
                         "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=POSITIVE_CANDIDATE FORMULA=%s VALUE=%.3f UNIT=degC RAW_LEN=%u RAW=[%s] DURATION_MS=%lld",
                         did_poll_phase_name(), profile, d->service, d->did,
                         assumption == DID_POLL_2104_ASSUMED_U8_MINUS_40
                             ? "ASSUMED_U8_MINUS_40" : "ASSUMED_S16_LE", value,
                         (unsigned)event->data_length, raw_hex, duration_ms);
            } else if (decoded) {
                obd_log_deferred(ESP_LOG_INFO,
                     "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=%s NAME=\"%s\" VALUE=%.3f UNIT=%s RAW_LEN=%u RAW=[%s] DURATION_MS=%lld",
                     did_poll_phase_name(), profile, d->service, d->did,
                     d->role == DIAG_ECU_ROLE_TRANSMISSION ? "POSITIVE_CANDIDATE" : "POSITIVE",
                     d->name != NULL ? d->name : "unknown", value,
                     d->unit != NULL ? d->unit : "raw",
                     (unsigned)event->data_length, raw_hex, duration_ms);
            } else {
                obd_log_deferred(ESP_LOG_INFO,
                     "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=POSITIVE_UNDECODED AMBIGUOUS=%s NAME=\"%s\" RAW_LEN=%u RAW=[%s] DURATION_MS=%lld",
                     did_poll_phase_name(), profile, d->service, d->did,
                     entry->ambiguous ? "YES" : "NO",
                     d->name != NULL ? d->name : "unknown",
                     (unsigned)event->data_length, raw_hex, duration_ms);
            }
        }
        stage_timing_add(&s_stage_timings.did_after_publish, published_us,
                         esp_timer_get_time());
        break;
    }
    case UDS_EVENT_RESPONSE_PENDING:
        if (event->did != d->did || event->service != d->service) return;
        if (d->role == DIAG_ECU_ROLE_TRANSMISSION) did_poll_transmission_response();
        if (entry->state != DID_POLL_NOT_READY) {
            obd_log_deferred(ESP_LOG_INFO,
                     "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=PENDING (supported, data not ready) NAME=\"%s\"",
                     did_poll_phase_name(), profile, d->service, d->did,
                     d->name != NULL ? d->name : "unknown");
        }
        did_poll_record_pending(&s_dp.set, (size_t)s_dp.current, now_us);
        did_poll_suppress_other_oil(&s_dp.set, (size_t)s_dp.current);
        if (did_poll_oil_visible(&s_dp.set, (size_t)s_dp.current))
            did_poll_publish(entry, 0.0, "NOT READY", now_us, NULL);
        break; /* the final response/timeout is still to come */
    case UDS_EVENT_NEGATIVE_RESPONSE:
        if (event->did != d->did || event->service != d->service) return;
        if (d->role == DIAG_ECU_ROLE_TRANSMISSION) did_poll_transmission_response();
        did_poll_record_negative(&s_dp.set, (size_t)s_dp.current, event->nrc, now_us);
        did_poll_suppress_other_oil(&s_dp.set, (size_t)s_dp.current);
        if (entry->state == DID_POLL_EXCLUDED) vehicle_ui_remove_did(did_poll_key(d));
        obd_log_deferred(ESP_LOG_INFO,
                 "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=NEGATIVE NRC=0x%02X NRC_NAME=%s ACTION=%s",
                 did_poll_phase_name(), profile, d->service, d->did, event->nrc,
                 nrc_name(event->nrc),
                 entry->state == DID_POLL_EXCLUDED ? "EXCLUDED" :
                 entry->state == DID_POLL_OIL_SUPPRESSED ? "OIL_SUPPRESSED" : "SUPPORTED_NOT_READY");
        if (entry->state == DID_POLL_NOT_READY &&
            did_poll_oil_visible(&s_dp.set, (size_t)s_dp.current)) {
            did_poll_publish(entry, 0.0, "NOT READY", now_us, NULL);
        }
        s_dp.waiting = false;
        break;
    case UDS_EVENT_ERROR: {
        if (event->error == UDS_ERROR_TRANSPORT &&
            s_uds[ecu_index].transport_event.error == ISOTP_ERROR_FLOW_CONTROL) {
            s_dp.next_tx_retry_us = now_us + OBD_TX_ERROR_RETRY_US;
            ESP_LOGW(TAG, "[DID_POLL] ISO-TP flow control failed; retrying without excluding DID");
            s_dp.waiting = false;
            break;
        }
        const bool untested_discovery_candidate =
            s_dp.phase == DID_POLL_PHASE_DISCOVERY &&
            entry->state == DID_POLL_UNTESTED;
        if (event->error == UDS_ERROR_TIMEOUT &&
            untested_discovery_candidate &&
            d->role != DIAG_ECU_ROLE_TRANSMISSION) {
            entry->state = DID_POLL_SKIPPED;
        } else if (event->error == UDS_ERROR_TIMEOUT) {
            did_poll_timeout((size_t)s_dp.current, now_us);
        } else if (untested_discovery_candidate) {
            entry->state = DID_POLL_SKIPPED;
        } else {
            did_poll_record_timeout(&s_dp.set, (size_t)s_dp.current, now_us);
        }
        obd_log_deferred(ESP_LOG_INFO,
                 "[DID_POLL] PHASE=%s PROFILE=%s SERVICE=0x%02X DID=0x%04X STATUS=TIMEOUT ACTION=%s",
                 did_poll_phase_name(), profile, d->service, d->did,
                 entry->state == DID_POLL_EXCLUDED ? "EXCLUDED" :
                 (entry->state == DID_POLL_SKIPPED
                      ? (d->role == DIAG_ECU_ROLE_TRANSMISSION
                             ? "SKIPPED_ROUTE_SILENT" : "SKIPPED_TIMEOUT")
                      : "RETRY"));
        if (entry->state == DID_POLL_NOT_READY &&
            did_poll_oil_visible(&s_dp.set, (size_t)s_dp.current)) {
            did_poll_publish(entry, 0.0, "NOT READY", now_us, NULL);
        }
        s_dp.waiting = false;
        break;
    }
    default:
        break;
    }
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_discovery_interleaving(void)
{
    static const uds_did_descriptor_t descriptors[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1010U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1011U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1012U},
    };
    const bool saved_discovery = s_discovery_complete;
    const bool saved_channel = s_uds_channel_used[0];
    const bool saved_identity = s_vehicle_identification_pending;
    const bool saved_scan = s_did_scan.active;
    const can_discovery_phase_t saved_phase = s_can_discovery.phase;
    memset(&s_dp, 0, sizeof(s_dp));
    s_dp.phase = DID_POLL_PHASE_DISCOVERY;
    s_dp.set.count = 3U;
    for (size_t i = 0U; i < s_dp.set.count; ++i) {
        s_dp.set.entries[i].descriptor = &descriptors[i];
        s_dp.set.entries[i].interval_ms = 1000U;
    }
    s_dp.set.entries[0].state = DID_POLL_SUPPORTED;
    s_dp.set.entries[0].next_due_us = 1000000LL;
    s_discovery_complete = true;
    s_uds_channel_used[0] = true;
    s_vehicle_identification_pending = false;
    s_did_scan.active = false;
    s_can_discovery.phase = CAN_DISCOVERY_LOCKED;
    const vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 1U,
        .metric_keys = {did_poll_key(&descriptors[0])},
    };
    bool primary = false;
    bool ok = did_poll_select_candidate(2000000LL, &focus, &primary) == 0 &&
              primary;
    did_poll_record_interleaved_request(false);
    did_poll_record_interleaved_request(false);
    int index = did_poll_select_candidate(2000000LL, &focus, &primary);
    ok = ok && index == 1 && !primary &&
         scheduler_choose_did(true, true, true, false, true, true);
    did_poll_record_interleaved_request(true);
    ok = ok && s_dp.requests_since_discovery_probe == 0U;
    s_dp.set.entries[1].state = DID_POLL_EXCLUDED;
    s_dp.set.entries[2].state = DID_POLL_SKIPPED;
    index = did_poll_select_candidate(2000000LL, &focus, &primary);
    ok = ok && s_dp.phase == DID_POLL_PHASE_ACTIVE && index == 0 && primary;

    memset(&s_dp, 0, sizeof(s_dp));
    s_dp.current = -1;
    s_discovery_complete = saved_discovery;
    s_uds_channel_used[0] = saved_channel;
    s_vehicle_identification_pending = saved_identity;
    s_did_scan.active = saved_scan;
    s_can_discovery.phase = saved_phase;
    return ok;
}

bool obd_client_test_pid_focus_due_persists(void)
{
#if OBD_SCHEDULER_ENABLED
    const uint8_t bitmap[4] = {0x08U, 0x10U, 0U, 0U};
    parameter_manager_init();
    if (parameter_manager_record_supported_page(
            0x7E8U, false, 0U, bitmap) != ESP_OK) return false;
    const bool saved_discovery = s_discovery_complete;
    s_discovery_complete = true;
    memset(s_pid_was_focused, 0, sizeof(s_pid_was_focused));
    memset(s_next_due_us, 0, sizeof(s_next_due_us));
    s_next_due_us[0x0CU] = 9000000LL;
    vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 1U,
        .metric_keys = {vehicle_ui_pid_focus_key(0x0CU)},
    };
    bool ok = select_next_pid(1000000LL, &focus) == 0x0CU &&
              s_next_due_us[0x0CU] == 1000000LL &&
              select_next_pid(1001000LL, &focus) == 0x0CU;
    s_next_due_us[0x0CU] = 9000000LL;
    focus.metric_keys[0] = vehicle_ui_pid_focus_key(0x05U);
    s_next_due_us[0x05U] = 9000000LL;
    ok = ok && select_next_pid(2000000LL, &focus) == 0x05U &&
         s_next_due_us[0x05U] == 2000000LL &&
         select_next_pid(2001000LL, &focus) == 0x05U;

    const uint8_t map_support[4] = {0U, 0x20U, 0U, 0U};
    const uint8_t barometric_support[4] = {0U, 0U, 0x20U, 0U};
    parameter_manager_init();
    ok = ok && parameter_manager_record_supported_page(
                   0x7E8U, false, 0x00U, map_support) == ESP_OK &&
         parameter_manager_record_supported_page(
                   0x7E8U, false, 0x20U, barometric_support) == ESP_OK;
    memset(s_pid_was_focused, 0, sizeof(s_pid_was_focused));
    memset(s_next_due_us, 0, sizeof(s_next_due_us));
    focus.metric_keys[0] = vehicle_ui_pid_focus_key(0x0BU);
    focus.auxiliary_count = 1U;
    focus.auxiliary_keys[0] = vehicle_ui_pid_focus_key(0x33U);
    ok = ok && select_next_pid(3000000LL, &focus) == 0x0BU;
    s_next_due_us[0x0BU] = 3250000LL;
    ok = ok && select_next_pid(3010000LL, &focus) == 0x33U;

    s_discovery_complete = saved_discovery;
    memset(s_pid_was_focused, 0, sizeof(s_pid_was_focused));
    memset(s_next_due_us, 0, sizeof(s_next_due_us));
    return ok;
#else
    return true;
#endif
}

bool obd_client_test_pid_focus_eligibility(void)
{
    vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 1U,
        .auxiliary_count = 1U,
        .metric_keys = {vehicle_ui_pid_focus_key(0x0CU)},
        .auxiliary_keys = {vehicle_ui_pid_focus_key(0x5CU)},
    };
    bool ok = pid_is_scheduled_for_focus(&focus, 0x0CU) &&
              pid_is_scheduled_for_focus(&focus, 0x05U) &&
              pid_is_scheduled_for_focus(&focus, 0x5CU) &&
              !pid_is_scheduled_for_focus(&focus, 0x04U) &&
              pid_is_page_focused(&focus, 0x0CU) &&
              !pid_is_page_focused(&focus, 0x05U) &&
              !pid_is_page_focused(&focus, 0x5CU);
    focus.active = false;
    ok = ok && pid_is_scheduled_for_focus(&focus, 0x5CU) &&
         !pid_is_scheduled_for_focus(&focus, 0x0CU) &&
         !pid_is_page_focused(&focus, 0x0CU);
    focus.active = true;
    focus.metric_keys[0] = vehicle_ui_pid_focus_key(0x0BU);
    focus.auxiliary_keys[0] = vehicle_ui_pid_focus_key(0x33U);
    ok = ok && pid_is_scheduled_for_focus(&focus, 0x33U) &&
         pid_is_page_dependency_focused(&focus, 0x33U) &&
         !pid_is_page_focused(&focus, 0x33U);
    return ok;
}

bool obd_client_test_vehicle_identity_fallback(void)
{
    static const uint8_t empty_bitmap[4] = {0U, 0U, 0U, 0U};
    parameter_manager_init();
    memset(s_uds, 0, sizeof(s_uds));
    memset(s_uds_channel_used, 0, sizeof(s_uds_channel_used));
    s_uds_channel_used[0] = true;
    s_uds_channel_used[1] = true;
    s_uds[0].transport.config.tx_id = 0x7E0U;
    s_uds[0].transport.config.rx_id = 0x7E8U;
    s_uds[1].transport.config.tx_id = 0x7E1U;
    s_uds[1].transport.config.rx_id = 0x7E9U;
    bool ok = parameter_manager_record_supported_page(
        0x7E9U, false, 0x00U, empty_bitmap) == ESP_OK;

    obd_vehicle_reset_identity_state();
    s_vehicle_identification_pending = true;
    s_vehicle_identity_waiting = true;
    s_vehicle_identity_active_ecu_index = 0U;
    s_vehicle_identity_vin_route_index = 0U;
    s_vehicle_identity_service = 0x22U;
    s_vehicle_identity_current_did = 0xF190U;
    s_vehicle_identity_queue_index = 1U;
    s_vehicle_identity_timeouts = 0U;
    s_vehicle_vin_stage_done = false;
    s_vehicle_vin_fallback_pending = false;
    s_vehicle_uds_silent = false;
    uds_event_t event = {.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT};
    vehicle_identity_handle_event(0U, &event);
    ok = ok && !s_vehicle_vin_fallback_pending && !s_vehicle_vin_stage_done &&
         s_vehicle_identity_vin_route_index == 1U &&
         s_vehicle_identity_queue_index == 0U && s_vehicle_identity_timeouts == 0U;

    s_vehicle_identity_active_ecu_index = 1U;
    s_vehicle_identity_queue_index = 1U;
    s_vehicle_identity_waiting = true;
    event = (uds_event_t){.type = UDS_EVENT_RESPONSE, .service = 0x22U,
                          .did = 0xF190U, .data_length = 17U};
    memcpy(event.data, "WVWZZZ1JZXW000001", 17U);
    record_identity_response(&event);
    vehicle_identity_handle_event(1U, &event);
    ok = ok && s_vehicle_vin_stage_done && s_vehicle_identity.vin_known &&
         strcmp(s_vehicle_identity.vin, "WVWZZZ1JZXW000001") == 0;

    parameter_manager_init();
    memset(s_uds_channel_used, 0, sizeof(s_uds_channel_used));
    obd_vehicle_reset_identity_state();
    s_vehicle_identification_pending = true;
    s_vehicle_identity_waiting = true;
    s_vehicle_identity_active_ecu_index = 0U;
    s_vehicle_identity_vin_route_index = 0U;
    s_vehicle_identity_service = 0x22U;
    s_vehicle_identity_current_did = 0xF190U;
    s_vehicle_identity_queue_index = 1U;
    s_vehicle_identity_timeouts = 0U;
    s_vehicle_vin_stage_done = false;
    s_vehicle_vin_fallback_pending = false;
    s_vehicle_uds_silent = false;
    event = (uds_event_t){.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT};
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_vin_fallback_pending && !s_vehicle_vin_stage_done &&
         s_vehicle_identity_timeouts == 1U;

    s_vehicle_identity_service = 0x09U;
    s_vehicle_identity_current_did = 0x02U;
    event = (uds_event_t){.type = UDS_EVENT_RESPONSE, .service = 0x09U,
                          .did = 0x02U, .data_length = 18U};
    event.data[0] = 0x01U;
    memcpy(&event.data[1], "WVWZZZ1JZXW000001", 17U);
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_vin_stage_done && s_vehicle_identity.vin_known &&
         strcmp(s_vehicle_identity.vin, "WVWZZZ1JZXW000001") == 0 &&
         !s_vehicle_identity.year_known &&
         strcmp(s_vehicle_identity.model_year, "UNKNOWN") == 0;

    obd_vehicle_reset_identity_state();
    s_vehicle_vin_stage_done = false;
    s_vehicle_vin_fallback_pending = true;
    s_vehicle_identity_waiting = true;
    event.data[4] = 'I';
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_vin_stage_done && !s_vehicle_identity.vin_known;

    obd_vehicle_reset_identity_state();
    s_vehicle_vin_stage_done = false;
    s_vehicle_vin_fallback_pending = true;
    s_vehicle_identity_waiting = true;
    event.data_length = 17U;
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_vin_stage_done && !s_vehicle_identity.vin_known;

    s_vehicle_identity_service = 0x22U;
    s_vehicle_identity_current_did = 0xF187U;
    s_vehicle_identity_waiting = true;
    event = (uds_event_t){.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TRANSPORT};
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_identity_timeouts == 0U && !s_vehicle_uds_silent;
    event.error = UDS_ERROR_TIMEOUT;
    s_vehicle_identity_waiting = true;
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_identity_timeouts == 1U && !s_vehicle_uds_silent;
    s_vehicle_identity_waiting = true;
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_identity_timeouts == 2U && !s_vehicle_uds_silent;
    s_vehicle_identity_waiting = true;
    event = (uds_event_t){.type = UDS_EVENT_NEGATIVE_RESPONSE, .service = 0x22U,
                          .did = 0xF187U, .nrc = 0x31U};
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_identity_timeouts == 0U && !s_vehicle_uds_silent;
    event = (uds_event_t){.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT};
    for (unsigned i = 0U; i < 2U; ++i) {
        s_vehicle_identity_waiting = true;
        vehicle_identity_handle_event(0U, &event);
    }
    s_vehicle_identity_waiting = true;
    s_vehicle_identity_current_did = 0xF189U;
    vehicle_identity_handle_event(0U, &event);
    ok = ok && s_vehicle_uds_silent && s_vehicle_identity_queue_index == SIZE_MAX;

    s_vehicle_identification_pending = false;
    s_vehicle_identity_waiting = false;
    s_vehicle_uds_silent = false;
    s_vehicle_identity_active_ecu_index = 0U;
    s_vehicle_identity_vin_route_index = 0U;
    obd_vehicle_reset_identity_state();
    return ok;
}

bool obd_client_test_vehicle_info_responses(void)
{
    obd_vehicle_reset_identity_state();
    s_uds[0].transport.config.rx_id = 0x7E8U;
    s_uds[0].transport.config.extended_id = false;
    s_vehicle_info_pid_waiting = true;
    s_waiting_for_response = true;
    s_requested_pid = 0x51U;
    const uint8_t diesel[] = {0x41U, 0x51U, 0x04U};
    can_frame_t frame = {.id = 0x7E9U};
    record_obd_response(&frame, diesel, sizeof(diesel));
    bool ok = s_waiting_for_response && s_vehicle_fuel == DID_FUEL_UNKNOWN;
    frame.id = 0x7E8U;
    record_obd_response(&frame, diesel, sizeof(diesel));
    ok = ok && !s_waiting_for_response && s_vehicle_fuel == DID_FUEL_DIESEL;

    s_vehicle_info_pid_waiting = true;
    s_waiting_for_response = true;
    s_requested_pid = 0x1CU;
    const uint8_t pending[] = {0x7FU, 0x01U, 0x78U};
    record_obd_response(&frame, pending, sizeof(pending));
    ok = ok && s_waiting_for_response;
    const uint8_t negative[] = {0x7FU, 0x01U, 0x12U};
    record_obd_response(&frame, negative, sizeof(negative));
    ok = ok && !s_waiting_for_response;

    s_vehicle_info_pid_waiting = true;
    s_waiting_for_response = true;
    s_requested_pid = 0x51U;
    s_request_sent_us = 1000LL;
    memset(&s_mode01_latency, 0, sizeof(s_mode01_latency));
    s_timeout_floor_us = 0;
    ok = ok && expire_obd_request(
                   1000LL + mode01_response_timeout_us()) &&
         !s_waiting_for_response && !s_vehicle_info_pid_waiting;
    obd_vehicle_reset_identity_state();
    return ok;
}

bool obd_client_test_did_discovery_order(void)
{
    static const uds_did_descriptor_t descriptors[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 1U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 2U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 3U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 4U},
    };
    static did_poll_set_t set;
    did_poll_set_init(&set);
    set.count = sizeof(descriptors) / sizeof(descriptors[0]);
    for (size_t i = 0U; i < set.count; ++i) {
        set.entries[i].descriptor = &descriptors[i];
    }
    set.entries[1].state = DID_POLL_SUPPORTED;
    bool ok = did_poll_next_untested(&set) == 0;
    set.entries[0].state = DID_POLL_SKIPPED;
    ok = ok && did_poll_next_untested(&set) == 2;
    set.entries[2].state = DID_POLL_EXCLUDED;
    ok = ok && did_poll_next_untested(&set) == 3;
    set.entries[3].state = DID_POLL_SUPPORTED;
    return ok && did_poll_next_untested(&set) == -1;
}

bool obd_client_test_did_discovery_timeout_skips_candidate(void)
{
    static const uds_did_descriptor_t descriptors[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 1U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 2U},
    };
    did_poll_reset();
    s_dp.phase = DID_POLL_PHASE_DISCOVERY;
    s_dp.ecu_index = 0U;
    s_dp.current = 0;
    s_dp.waiting = true;
    s_dp.sent_us = 1000LL;
    s_dp.set.count = sizeof(descriptors) / sizeof(descriptors[0]);
    for (size_t i = 0U; i < s_dp.set.count; ++i) {
        s_dp.set.entries[i].descriptor = &descriptors[i];
    }

    const uds_event_t timeout = {
        .type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT,
    };
    did_poll_handle_event(0U, &timeout, 0);
    const bool ok = !s_dp.waiting &&
                    s_dp.set.entries[0].state == DID_POLL_SKIPPED &&
                    did_poll_next_untested(&s_dp.set) == 1;
    did_poll_reset();
    return ok;
}

bool obd_client_test_transmission_discovery(void)
{
    static const uds_did_descriptor_t descriptors[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 1U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 2U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 3U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 4U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 5U},
    };
    did_poll_reset();
    s_dp.phase = DID_POLL_PHASE_DISCOVERY;
    s_dp.set.count = sizeof(descriptors) / sizeof(descriptors[0]);
    for (size_t i = 0U; i < s_dp.set.count; ++i) {
        s_dp.set.entries[i].descriptor = &descriptors[i];
    }
    bool ok = did_poll_next_untested(&s_dp.set) == 0;
    s_dp.set.entries[0].state = DID_POLL_SKIPPED;
    ok = ok && did_poll_next_untested(&s_dp.set) == 1;
    s_dp.ecu_index = 1U;
    s_dp.current = 1;
    s_dp.waiting = true;
    uds_event_t event = {.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT};
    did_poll_handle_event(0U, &event, 0);
    ok = ok && s_dp.waiting && s_dp.transmission_silent_count == 0U;
    did_poll_handle_event(1U, &event, 0);
    ok = ok && !s_dp.waiting && s_dp.transmission_silent_count == 1U &&
         s_dp.set.entries[1].state == DID_POLL_SKIPPED &&
         s_dp.set.entries[2].state == DID_POLL_SKIPPED &&
         s_dp.set.entries[3].state == DID_POLL_SKIPPED &&
         s_dp.set.entries[4].state == DID_POLL_SKIPPED;
    s_dp.current = 2;
    s_dp.waiting = true;
    event = (uds_event_t){.type = UDS_EVENT_NEGATIVE_RESPONSE, .service = 0x22U,
                          .did = 3U, .nrc = 0x31U};
    did_poll_handle_event(1U, &event, 0);
    ok = ok && s_dp.transmission_responded &&
         s_dp.set.entries[1].state == DID_POLL_UNTESTED &&
         s_dp.set.entries[2].state == DID_POLL_EXCLUDED;
    s_dp.transmission_responded = false;
    s_dp.transmission_silent_count = 0U;
    s_dp.set.entries[2].state = DID_POLL_UNTESTED;
    did_poll_timeout(1U, 0);
    did_poll_timeout(2U, 0);
    did_poll_timeout(3U, 0);
    ok = ok && s_dp.set.entries[0].state == DID_POLL_UNTESTED &&
         s_dp.set.entries[4].state == DID_POLL_SKIPPED;
    did_poll_reset();
    return ok;
}

bool obd_client_test_did_scan_candidates(void)
{
    const uds_did_descriptor_t identity = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U,
        .profile_id = "vag-uds-identity",
    };
    const uds_did_descriptor_t bmw = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x2CU,
        .profile_id = "bmw-n47-dde7",
    };
    const uds_did_descriptor_t vag = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U,
        .profile_id = "vw-up-engine",
    };
    const uds_did_descriptor_t excluded = {
        .did = 0x1221U, .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U,
        .profile_id = "vw-up-engine",
    };
    return !obd_client_did_scan_candidate_allowed(&identity, DIAG_ECU_ROLE_ENGINE, NULL, true) &&
           !obd_client_did_scan_candidate_allowed(&excluded, DIAG_ECU_ROLE_ENGINE, NULL, false) &&
           !obd_client_did_scan_candidate_allowed(&bmw, DIAG_ECU_ROLE_ENGINE, NULL, false) &&
           obd_client_did_scan_candidate_allowed(&bmw, DIAG_ECU_ROLE_ENGINE, NULL, true) &&
           obd_client_did_scan_candidate_allowed(&vag, DIAG_ECU_ROLE_ENGINE, NULL, false) &&
           !obd_client_did_scan_candidate_allowed(&vag, DIAG_ECU_ROLE_TRANSMISSION, NULL, false);
}

bool obd_client_test_did_scan_pending(void)
{
    static const uds_did_descriptor_t descriptor = {
        .did = 0x1234U, .service = 0x22U, .role = DIAG_ECU_ROLE_ENGINE,
    };
    static uds_event_t event;
    memset(&s_did_scan, 0, sizeof(s_did_scan));
    s_did_scan.active = true;
    s_did_scan.state = OBD_DID_SCAN_STATE_RUNNING;
    s_did_scan.ecu_index = 0U;
    s_did_scan.queue[0] = &descriptor;
    s_did_scan.queue_count = 1U;
    s_did_scan.waiting_for_response = true;
    s_did_scan.request_sent_us = esp_timer_get_time() - 3000000LL;
    event = (uds_event_t){.type = UDS_EVENT_RESPONSE_PENDING, .service = 0x22U,
                          .did = 0x1234U, .nrc = 0x78U};
    obd_client_did_scan_handle_event(0U, &event);
    obd_client_did_scan_poll();
    bool ok = s_did_scan.waiting_for_response && s_did_scan.queue_index == 0U;
    event = (uds_event_t){.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TIMEOUT};
    obd_client_did_scan_handle_event(0U, &event);
    ok = ok && !s_did_scan.waiting_for_response && s_did_scan.queue_index == 1U;
    obd_client_did_scan_reset_state();
    return ok;
}

bool obd_client_test_mode09_pdu(void)
{
    static uds_event_t event;
    obd_vehicle_reset_identity_state();
    event = (uds_event_t){.type = UDS_EVENT_RESPONSE, .service = 0x09U,
                          .did = 0x00U, .data_length = 4U};
    event.data[0] = 0x40U;
    process_mode09_response(&event);
    bool ok = s_vehicle_identity.mode09_support_known &&
              strcmp(s_vehicle_identity.mode09_support_bitmap, "40000000") == 0;
    event.did = 0x04U;
    event.data_length = 17U;
    event.data[0] = 1U;
    memcpy(&event.data[1], "CALIBRATION12345", 16U);
    process_mode09_response(&event);
    ok = ok && strcmp(s_vehicle_identity.calibration_id, "CALIBRATION12345") == 0;
    event.did = 0x06U;
    event.data_length = 5U;
    event.data[0] = 1U;
    event.data[1] = 0x12U;
    event.data[2] = 0x34U;
    event.data[3] = 0x56U;
    event.data[4] = 0x78U;
    process_mode09_response(&event);
    ok = ok && strcmp(s_vehicle_identity.cvn, "12 34 56 78") == 0;
    obd_vehicle_reset_identity_state();
    return ok;
}

bool obd_client_test_did_tx_failure(void)
{
    static const uds_did_descriptor_t descriptor = {
        .did = 0xF442U, .service = 0x22U, .profile_id = "test",
    };
    did_poll_reset();
    s_dp.set.count = 1U;
    s_dp.set.entries[0].descriptor = &descriptor;
    did_poll_handle_send_failure(0U, ESP_FAIL, 1000000LL);
    bool ok = s_dp.set.entries[0].state == DID_POLL_UNTESTED &&
              s_dp.set.entries[0].timeouts == 0U &&
              s_dp.next_tx_retry_us == 1000000LL + OBD_TX_ERROR_RETRY_US;

    s_dp.set.entries[0].state = DID_POLL_SUPPORTED;
    did_poll_handle_send_failure(0U, ESP_ERR_TIMEOUT, 2000000LL);
    ok = ok && s_dp.set.entries[0].state == DID_POLL_SUPPORTED &&
         s_dp.set.entries[0].timeouts == 0U &&
         s_dp.next_tx_retry_us == 2000000LL + OBD_TX_ERROR_RETRY_US;

    s_dp.set.entries[0].state = DID_POLL_UNTESTED;
    s_dp.ecu_index = 0U;
    s_dp.current = 0;
    s_dp.waiting = true;
    s_uds[0].transport_event.error = ISOTP_ERROR_FLOW_CONTROL;
    const uds_event_t event = {.type = UDS_EVENT_ERROR, .error = UDS_ERROR_TRANSPORT};
    did_poll_handle_event(0U, &event, 0);
    ok = ok && !s_dp.waiting && s_dp.set.entries[0].state == DID_POLL_UNTESTED &&
         s_dp.set.entries[0].timeouts == 0U;
    s_uds[0].transport_event.error = ISOTP_ERROR_NONE;
    did_poll_reset();
    return ok;
}

bool obd_client_test_did_response(uint16_t did, const uint8_t *data,
                                  size_t length, double *value)
{
    if (data == NULL || value == NULL || length > UDS_CLIENT_MAX_DATA) return false;
    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    const size_t count = did_profile_pool(DID_BRAND_VW, "CAXA", pool);
    did_poll_reset();
    s_vehicle_identity.exact_ecu_match = false;
    did_poll_set_build(&s_dp.set, DIAG_ECU_ROLE_ENGINE, pool, count);
    for (size_t i = 0; i < s_dp.set.count; ++i) {
        const uds_did_descriptor_t *d = s_dp.set.entries[i].descriptor;
        if (d->did != did || d->service != 0x22U) continue;
        uds_event_t event = {.type = UDS_EVENT_RESPONSE, .service = d->service,
                             .did = did, .data_length = (uint16_t)length};
        memcpy(event.data, data, length);
        s_dp.ecu_index = 0U;
        s_dp.current = (int)i;
        s_dp.waiting = true;
        s_test_did_capture = true;
        s_test_did_published = false;
        did_poll_handle_event(0U, &event, 0);
        s_test_did_capture = false;
        if (s_test_did_published) *value = s_test_did_value;
        did_poll_reset();
        return s_test_did_published;
    }
    did_poll_reset();
    return false;
}
#endif

static void did_poll_watchdog(int64_t now_us)
{
    if (s_dp.waiting && s_dp.ecu_index < OBD_ECU_COUNT &&
        !uds_client_transaction_active(&s_uds[s_dp.ecu_index]) &&
        now_us - s_dp.sent_us > 8000000LL && s_dp.current >= 0) {
        did_poll_timeout((size_t)s_dp.current, now_us);
        s_dp.waiting = false;
    }
}

static bool manual_mode_service(int64_t now_us)
{
    bool active;
    bool requested;
    bool busy;
    portENTER_CRITICAL(&s_manual_lock);
    if (s_manual_active && s_manual_requested && !s_manual_can_busy &&
        now_us - s_manual_last_activity_us >= OBD_MANUAL_IDLE_US) {
        s_manual_requested = false;
    }
    active = s_manual_active;
    requested = s_manual_requested;
    busy = s_manual_can_busy;
    if (active && !requested && !busy) s_manual_releasing = true;
    portEXIT_CRITICAL(&s_manual_lock);

    if (active) {
        if (requested || busy) return true;
        esp_log_level_set("*", s_manual_saved_log_level);
        can_frame_t frame;
        for (unsigned i = 0U; i < 1024U; ++i) {
            const esp_err_t err = can_receive(&frame);
            if (err == ESP_ERR_NOT_FOUND) break;
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "[MANUAL] RX cleanup failed: %s", esp_err_to_name(err));
                break;
            }
        }
        for (uint8_t i = 0U; i < OBD_ECU_COUNT; ++i) {
            if (s_uds_channel_used[i]) uds_client_abort(&s_uds[i]);
        }
        s_consecutive_misses = 0U;
#if OBD_SCHEDULER_ENABLED
        s_next_request_us = now_us;
#endif
        vehicle_ui_set_status("OBD CONNECTED");
        ESP_LOGI(TAG, "[MANUAL] Manual CAN mode OFF; automatic polling resumed");
        portENTER_CRITICAL(&s_manual_lock);
        s_manual_active = false;
        s_manual_releasing = false;
        portEXIT_CRITICAL(&s_manual_lock);
        return false;
    }

    if (!requested) {
        portENTER_CRITICAL(&s_manual_lock);
        s_manual_draining = false;
        portEXIT_CRITICAL(&s_manual_lock);
        return false;
    }
    if (!s_manual_draining) {
        if (!OBD_ACTIVE_TX_ENABLED || s_can_discovery.phase != CAN_DISCOVERY_LOCKED) {
            ESP_LOGW(TAG, "[MANUAL] Refused: active TX and verified CAN link required");
            portENTER_CRITICAL(&s_manual_lock);
            s_manual_requested = false;
            portEXIT_CRITICAL(&s_manual_lock);
            return false;
        }
        portENTER_CRITICAL(&s_manual_lock);
        s_manual_draining = true;
        portEXIT_CRITICAL(&s_manual_lock);
        s_manual_drain_start_us = now_us;
        s_manual_idle_since_us = 0;
        ESP_LOGI(TAG, "[MANUAL] Waiting for active diagnostic requests");
    }
    if (s_waiting_for_response || s_vehicle_info_pid_waiting ||
        s_vehicle_identity_waiting || s_dp.waiting || s_did_scan.waiting_for_response ||
        obd_client_any_uds_transaction_active() || obd_log_is_pending()) {
        s_manual_idle_since_us = 0;
        if (now_us - s_manual_drain_start_us >= OBD_MANUAL_DRAIN_TIMEOUT_US) {
            ESP_LOGW(TAG, "[MANUAL] Refused: diagnostic request or log output did not finish in time");
            portENTER_CRITICAL(&s_manual_lock);
            s_manual_requested = false;
            s_manual_draining = false;
            portEXIT_CRITICAL(&s_manual_lock);
        }
        return false;
    }
    if (s_manual_idle_since_us == 0) s_manual_idle_since_us = now_us;
    if (now_us - s_manual_idle_since_us < OBD_MANUAL_QUIET_US) return false;

    s_manual_saved_log_level = esp_log_level_get("*");
    portENTER_CRITICAL(&s_manual_lock);
    if (s_manual_requested) {
        s_manual_active = true;
        s_manual_last_activity_us = now_us;
    }
    s_manual_draining = false;
    active = s_manual_active;
    portEXIT_CRITICAL(&s_manual_lock);
    if (active) {
        vehicle_ui_set_status("MANUAL CAN");
        ESP_LOGI(TAG, "[MANUAL] Manual CAN mode ON");
        esp_log_level_set("*", ESP_LOG_ERROR);
    }
    return active;
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool obd_client_test_manual_ownership(void)
{
    obd_client_manual_mode_request(false);
    portENTER_CRITICAL(&s_manual_lock);
    s_manual_active = true;
    s_manual_requested = true;
    s_manual_can_busy = false;
    s_manual_last_activity_us = 1;
    portEXIT_CRITICAL(&s_manual_lock);
    bool ok = obd_client_manual_can_begin();
    ok = ok && !obd_client_manual_can_begin();
    ok = ok && manual_mode_service(OBD_MANUAL_IDLE_US + 2);
    ok = ok && obd_client_manual_mode_status() == OBD_MANUAL_ACTIVE;
    obd_client_manual_mode_request(false);
    ok = ok && manual_mode_service(OBD_MANUAL_IDLE_US + 3);
    ok = ok && obd_client_manual_mode_status() == OBD_MANUAL_RELEASING;
    obd_client_manual_can_end();
    portENTER_CRITICAL(&s_manual_lock);
    s_manual_active = false;
    s_manual_requested = false;
    s_manual_draining = false;
    s_manual_releasing = false;
    portEXIT_CRITICAL(&s_manual_lock);
    return ok && obd_client_manual_mode_status() == OBD_MANUAL_AUTO;
}
#endif

void obd_client_poll(void)
{
    if (!s_started) {
        return;
    }

    process_vehicle_ui_commands();

    int64_t now_us = esp_timer_get_time();
    if (manual_mode_service(now_us)) {
        parameter_manager_mark_stale(now_us);
        return;
    }
    if (!can_discovery_is_idle()) {
        /* Bound RX work per poll so protocol timers and schedulers can run. */
        for (int i = 0; i < OBD_MAX_RX_FRAMES_PER_STEP; ++i) {
            can_frame_t frame = {0};
            esp_err_t err = can_receive(&frame);
            if (err == ESP_ERR_NOT_FOUND) {
                break;
            }
            if (err != ESP_OK) {
                ++s_rx_error_count;
                const int64_t error_now_us = esp_timer_get_time();
                if (s_last_rx_error_log_us == 0 ||
                    (error_now_us - s_last_rx_error_log_us) >= 1000000LL) {
                    s_last_rx_error_log_us = error_now_us;
                    ESP_LOGW(TAG, "CAN receive error %s (occurrences=%lu)",
                             esp_err_to_name(err), (unsigned long)s_rx_error_count);
                }
                break;
            }
            process_frame(&frame);
        }
    }

    for (uint8_t i = 0; i < OBD_ECU_COUNT; ++i) {
        if (!s_uds_channel_used[i]) continue;
        now_us = esp_timer_get_time();
        const uds_event_type_t uds_result = uds_client_tick(
            &s_uds[i], (uint64_t)now_us, &s_uds_event);
        if (uds_result != UDS_EVENT_NONE) {
            record_uds_event_timing(i, &s_uds_event, now_us);
            log_uds_event(i, &s_uds_event);
            vehicle_identity_handle_event(i, &s_uds_event);
            if (s_did_scan.active && i == s_did_scan.ecu_index) {
                obd_client_did_scan_handle_event(i, &s_uds_event);
            }
            did_poll_handle_event(i, &s_uds_event, 0);
        }
    }
    if (s_did_scan.active) {
        obd_client_did_scan_poll();
    }
    now_us = esp_timer_get_time();
    did_poll_watchdog(now_us);
    parameter_manager_mark_stale(now_us);
    poll_rx_queue_diagnostics(now_us);
    log_controller_diagnostics(now_us);
    (void)expire_obd_request(now_us);
    scheduler_log_stats(esp_timer_get_time());
    poll_can_discovery(now_us);
    vehicle_identify_auto();
    now_us = esp_timer_get_time();
    if (s_did_scan_requested && s_can_discovery.phase != CAN_DISCOVERY_LOCKED) {
        s_did_scan_requested = false;
        ESP_LOGW(TAG, "[OEM_DID_SCAN] Queued scan cancelled: CAN link is no longer locked");
    }
    if (!manual_mode_blocks_new_requests() && s_did_scan_requested && s_polling_enabled && !s_waiting_for_response &&
        !obd_client_any_uds_transaction_active() &&
        (!s_vehicle_identification_pending || s_vehicle_vin_stage_done)) {
        s_did_scan_requested = false;
        const esp_err_t err = obd_client_did_scan_powertrain_start();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "[OEM_DID_SCAN] Queued scan could not start: %s", esp_err_to_name(err));
        }
    }
    if (s_vehicle_identification_started && s_vehicle_identification_pending &&
        !s_vehicle_vin_stage_done && !s_waiting_for_response &&
        !s_did_scan.active && now_us >= s_next_request_us &&
        queue_vehicle_identity_dids()) {
        s_dp.last_was_did = true;
    }
#if !OBD_SCHEDULER_ENABLED
    return;
#else
    bool uds_transaction_active = false;
    for (uint8_t i = 0; i < OBD_ECU_COUNT; ++i) {
        uds_transaction_active |= uds_client_transaction_active(&s_uds[i]);
    }
    if (manual_mode_blocks_new_requests() || s_did_scan.active || !s_polling_enabled || !obd_client_is_pid_polling_enabled() ||
        s_waiting_for_response || uds_transaction_active || now_us < s_next_request_us) return;

    if (!s_discovery_complete && s_discovery_collect_until_us != 0 &&
        now_us >= s_discovery_collect_until_us) {
        if (s_discovery_response_seen && s_discovery_has_continuation &&
            s_discovery_base < OBD_MAX_DISCOVERY_BASE) {
            s_discovery_base = (uint8_t)(s_discovery_base + OBD_PID_PAGE_SIZE);
            ESP_LOGI(TAG, "Supported-PID discovery advancing to bitmap 0x%02X",
                     s_discovery_base);
        } else {
            s_discovery_complete = true;
            ESP_LOGI(TAG, "Supported-PID discovery complete at bitmap 0x%02X",
                     s_discovery_base);
        }
        s_discovery_response_seen = false;
        s_discovery_has_continuation = false;
        s_discovery_collect_until_us = 0;
        s_next_request_us = now_us;
        if (s_discovery_complete) {
            s_dp.last_was_did = true;
            return;
        }
    }

    if ((!s_discovery_complete && s_discovery_collect_until_us != 0) ||
        !s_polling_enabled || !obd_client_is_pid_polling_enabled()) {
        return;
    }

    vehicle_ui_focus_t focus = {0};
    vehicle_ui_get_focus(&focus);
    uint8_t request_pid = select_next_pid(now_us, &focus);
    bool pid_primary = request_pid != 0xFFU &&
                       pid_is_page_focused(&focus, request_pid);
#if OBD_ACTIVE_TX_ENABLED
    bool did_primary = false;
    int did_index = did_poll_select_candidate(now_us, &focus, &did_primary);
    const bool discovery_probe_due =
        s_dp.phase == DID_POLL_PHASE_DISCOVERY && did_index >= 0 &&
        s_dp.set.entries[did_index].state == DID_POLL_UNTESTED &&
        s_dp.requests_since_discovery_probe >=
            DID_DISCOVERY_MAX_INTERLEAVED_REQUESTS;
    bool choose_did = scheduler_choose_did(
        request_pid != 0xFFU, pid_primary, did_index >= 0, did_primary,
        discovery_probe_due, s_dp.last_was_did);

    if (s_discovery_complete && s_vehicle_vin_stage_done &&
        (!s_dp.last_was_did || request_pid == 0xFFU) &&
        queue_vehicle_identity_dids()) {
        s_dp.last_was_did = true;
        return;
    }
    if (s_discovery_complete &&
        header_refresh_allowed(s_dp.last_selected_valid &&
                                   s_dp.last_selected_priority == 1U,
                               pid_primary, did_primary, discovery_probe_due)) {
        const header_refresh_t header = select_header_refresh(
            &focus, now_us, did_poll_can_select_candidate(now_us));
        if (header.pid != 0xFFU) {
            request_pid = header.pid;
            pid_primary = false;
            choose_did = false;
        } else if (header.did_index >= 0) {
            did_index = header.did_index;
            choose_did = true;
        }
    }
    if (choose_did && did_poll_send_candidate(did_index, now_us, &focus)) return;
#endif
    if (request_pid == 0xFFU) return;
    const uint32_t request_id = s_can_config.extended_ids
        ? OBD_REQUEST_ID_EXTENDED : OBD_REQUEST_ID_STANDARD;
    const can_frame_t request = {
        .id = request_id,
        .dlc = 8,
        .extended = s_can_config.extended_ids,
        .data = {0x02U, OBD_MODE_CURRENT_DATA, request_pid, 0x00U,
                 0x00U, 0x00U, 0x00U, 0x00U},
    };

    if (s_can_discovery.phase == CAN_DISCOVERY_VERIFYING) {
        begin_verify_diagnostics();
    }
    esp_err_t err = can_send(&request);
    if (err == ESP_OK) {
        stage_timing_request_sent(esp_timer_get_time());
        if (s_discovery_complete) s_dp.last_was_did = false;
        did_poll_record_interleaved_request(false);
        s_dp.last_selected_valid = true;
        s_dp.last_selected_did = false;
        s_dp.last_selected_key = vehicle_ui_pid_focus_key(request_pid);
        s_dp.last_selected_priority = pid_primary ? 0U :
            (focus_contains_auxiliary_metric(
                 &focus, s_dp.last_selected_key) ||
             pid_is_global_header(request_pid)) ? 1U : 2U;
        s_waiting_for_response = true;
        s_requested_pid = request_pid;
        s_request_sent_us = esp_timer_get_time();
        s_pid_status[request_pid].last_request_us = s_request_sent_us;
        if (s_discovery_complete) {
            size_t count = 0;
            const parameter_descriptor_t *catalog = parameter_manager_catalog(&count);
            for (size_t i = 0; i < count; ++i) {
                if (catalog[i].pid == request_pid) {
                    s_next_due_us[request_pid] = now_us +
                        (int64_t)catalog[i].update_period_ms * 1000LL;
                    break;
                }
            }
        }
        obd_log_deferred(ESP_LOG_INFO, "OBD Mode 01 request transmitted: ID=0x%0*lX PID=0x%02X%s",
                 s_can_config.extended_ids ? 8 : 3, (unsigned long)request_id,
                 request_pid, request_pid <= OBD_MAX_DISCOVERY_BASE &&
                 (request_pid % OBD_PID_PAGE_SIZE) == 0U ? " (SUPPORTED PID BITMAP)" : "");
    } else {
        log_verify_diagnostics("tx-failed");
        record_pid_error(request_pid, OBD_PID_ERROR_TX);
        publish_pid_failure(request_pid, PARAM_VALIDITY_INVALID, now_us);
        if (s_discovery_complete) {
            s_next_due_us[request_pid] = now_us + OBD_TX_ERROR_RETRY_US;
        }
        ESP_LOGW(TAG, "OBD Mode 01 PID 0x%02X transmission failed: %s",
                 request_pid, esp_err_to_name(err));
        scheduler_request_completed(now_us);
        record_miss("OBD request transmission failed");
        can_diagnostics_t diag;
        esp_err_t diag_err = can_read_diagnostics(&diag);
        if (diag_err == ESP_OK) {
            ESP_LOGW(TAG,
                     "TX diagnostic: result=%s state=%u TX-failed=%lu TEC/REC=%lu/%lu bus-errors=%lu arbitration-lost=%lu",
                     esp_err_to_name(err), (unsigned)diag.state,
                     (unsigned long)diag.tx_failed_count,
                     (unsigned long)diag.tx_error_counter,
                     (unsigned long)diag.rx_error_counter,
                     (unsigned long)diag.bus_error_count,
                     (unsigned long)diag.arbitration_lost_count);
        } else {
            ESP_LOGW(TAG, "TX attempt result=%s; diagnostic read also failed: %s",
                     esp_err_to_name(err), esp_err_to_name(diag_err));
        }
    }
#endif
}

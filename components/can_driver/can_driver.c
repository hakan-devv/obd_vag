#include "can_driver.h"

#include <string.h>

#include "board_config.h"
#include "driver/twai.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
#include "can_driver_test.h"
#endif

static const char *TAG = "can_driver";

typedef enum {
    CAN_RX_FILTER_ACCEPT_ALL = 0,
    CAN_RX_FILTER_OBD_RESPONSES,
} can_rx_filter_t;

static bool s_initialized;
static bool s_driver_installed;
static can_mode_t s_current_mode = CAN_MODE_CONFIG;
static can_bus_config_t s_bus_config = {
    .bitrate = CAN_BITRATE_500_KBPS,
    .extended_ids = false,
};
static can_rx_filter_t s_rx_filter = CAN_RX_FILTER_ACCEPT_ALL;
static uint32_t s_alert_history;
static uint32_t s_tx_success_alert_batches;
static bool s_recovery_requested;
static SemaphoreHandle_t s_rx_driver_lock;
static QueueHandle_t s_rx_frames;
static uint32_t s_rx_handoff_dropped;

#define CAN_RX_HANDOFF_LENGTH 1024U
#define CAN_RX_BATCH_SIZE 64U
#define CAN_TX_MAX_ATTEMPTS 3U
#define CAN_TX_WAIT_MS 50U

#define CAN_TWAI_ALERT_MASK (TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED | \
                             TWAI_ALERT_RX_QUEUE_FULL | TWAI_ALERT_RX_FIFO_OVERRUN | \
                             TWAI_ALERT_ARB_LOST | TWAI_ALERT_BUS_ERROR | \
                             TWAI_ALERT_BUS_OFF | TWAI_ALERT_RECOVERY_IN_PROGRESS | \
                             TWAI_ALERT_BUS_RECOVERED | TWAI_ALERT_ABOVE_ERR_WARN | \
                             TWAI_ALERT_BELOW_ERR_WARN | TWAI_ALERT_ERR_ACTIVE | \
                             TWAI_ALERT_ERR_PASS)

static bool bus_config_is_valid(const can_bus_config_t *config)
{
    return config != NULL &&
           (config->bitrate == CAN_BITRATE_250_KBPS ||
            config->bitrate == CAN_BITRATE_500_KBPS);
}

static bool is_obd_response(const can_frame_t *frame)
{
    if (frame->extended) {
        return (frame->id & 0x1FFFFF00U) == 0x18DAF100U;
    }

    return (frame->id >= 0x7E8U && frame->id <= 0x7EFU) ||
           (frame->id >= 0x610U && frame->id <= 0x61FU);
}

static void pump_rx_frames(unsigned limit)
{
    for (unsigned i = 0; i < limit; ++i) {
        twai_message_t message = {0};
        const esp_err_t err = twai_receive(&message, 0);
        if (err == ESP_ERR_TIMEOUT) {
            break;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "TWAI RX task failed: %s", esp_err_to_name(err));
            break;
        }
        can_frame_t frame = {
            .id = message.identifier,
            .dlc = message.data_length_code,
            .extended = (message.flags & TWAI_MSG_FLAG_EXTD) != 0U,
            .rtr = (message.flags & TWAI_MSG_FLAG_RTR) != 0U,
        };
        if (frame.dlc > sizeof(frame.data)) {
            ESP_LOGE(TAG, "TWAI RX task received invalid DLC %u", (unsigned)frame.dlc);
            continue;
        }
        if (!frame.rtr) {
            memcpy(frame.data, message.data, frame.dlc);
        }
        if (s_rx_filter == CAN_RX_FILTER_OBD_RESPONSES && !is_obd_response(&frame)) {
            continue;
        }
        if (xQueueSend(s_rx_frames, &frame, 0) != pdPASS) {
            ++s_rx_handoff_dropped;
        }
    }
}

static void can_rx_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
        if (s_driver_installed) {
            pump_rx_frames(CAN_RX_BATCH_SIZE);
        }
        xSemaphoreGive(s_rx_driver_lock);
        vTaskDelay(pdMS_TO_TICKS(1) > 0 ? pdMS_TO_TICKS(1) : 1);
    }
}

static esp_err_t handle_alerts(uint32_t alerts)
{
    s_alert_history |= alerts;
    if ((alerts & TWAI_ALERT_TX_SUCCESS) != 0U) {
        ++s_tx_success_alert_batches;
    }
    if ((alerts & TWAI_ALERT_BUS_OFF) != 0U && !s_recovery_requested) {
        ESP_LOGE(TAG, "TWAI bus-off detected; starting controller recovery");
        const esp_err_t err = twai_initiate_recovery();
        if (err != ESP_OK) return err;
        s_recovery_requested = true;
    }
    if ((alerts & TWAI_ALERT_RECOVERY_IN_PROGRESS) != 0U) {
        ESP_LOGW(TAG, "TWAI bus recovery in progress");
    }
    if ((alerts & TWAI_ALERT_BUS_RECOVERED) != 0U) {
        s_recovery_requested = false;
        if (s_current_mode != CAN_MODE_CONFIG) {
            const esp_err_t err = twai_start();
            if (err != ESP_OK) return err;
            ESP_LOGI(TAG, "TWAI bus recovered; controller restarted");
        }
    }
    return ESP_OK;
}

static esp_err_t collect_alerts(void)
{
    if (!s_driver_installed) return ESP_ERR_INVALID_STATE;
    for (;;) {
        uint32_t alerts = 0U;
        const esp_err_t err = twai_read_alerts(&alerts, 0);
        if (err == ESP_ERR_TIMEOUT) {
            return ESP_OK;
        }
        if (err != ESP_OK) {
            return err;
        }
        if (alerts == 0U) {
            return ESP_OK;
        }

        const esp_err_t handle_err = handle_alerts(alerts);
        if (handle_err != ESP_OK) return handle_err;
    }
}

static esp_err_t get_driver_status(twai_status_info_t *status)
{
    xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
    esp_err_t err = collect_alerts();
    if (err == ESP_OK) {
        err = twai_get_status_info(status);
    }
    xSemaphoreGive(s_rx_driver_lock);
    return err;
}

static esp_err_t uninstall_driver(void)
{
    if (!s_driver_installed) {
        return ESP_OK;
    }

    twai_status_info_t status = {0};
    esp_err_t err = twai_get_status_info(&status);
    if (err != ESP_OK) {
        return err;
    }

    if (status.state == TWAI_STATE_RUNNING) {
        err = twai_stop();
        if (err != ESP_OK) {
            return err;
        }
    } else if (status.state == TWAI_STATE_RECOVERING) {
        return ESP_ERR_INVALID_STATE;
    }

    err = twai_driver_uninstall();
    if (err != ESP_OK) {
        return err;
    }

    s_driver_installed = false;
    s_current_mode = CAN_MODE_CONFIG;
    s_recovery_requested = false;
    return ESP_OK;
}

static esp_err_t install_driver(can_mode_t mode)
{
    twai_general_config_t general_config = TWAI_GENERAL_CONFIG_DEFAULT(
        BOARD_CAN_TX_GPIO, BOARD_CAN_RX_GPIO,
        mode == CAN_MODE_LISTEN_ONLY ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
    general_config.tx_queue_len = 0U;
    general_config.rx_queue_len = 256U;
    general_config.alerts_enabled = CAN_TWAI_ALERT_MASK;

    const twai_timing_config_t timing_250 = TWAI_TIMING_CONFIG_250KBITS();
    const twai_timing_config_t timing_500 = TWAI_TIMING_CONFIG_500KBITS();
    const twai_timing_config_t *timing_config =
        s_bus_config.bitrate == CAN_BITRATE_250_KBPS ? &timing_250 : &timing_500;
    const twai_filter_config_t filter_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    esp_err_t err = twai_driver_install(&general_config, timing_config, &filter_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI driver install failed: %s", esp_err_to_name(err));
        return err;
    }
    s_driver_installed = true;

    err = twai_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TWAI driver start failed: %s", esp_err_to_name(err));
        const esp_err_t uninstall_err = twai_driver_uninstall();
        if (uninstall_err != ESP_OK) {
            ESP_LOGE(TAG, "TWAI cleanup after start failure failed: %s",
                     esp_err_to_name(uninstall_err));
        } else {
            s_driver_installed = false;
        }
        return err;
    }

    s_current_mode = mode;
    s_alert_history = 0U;
    s_tx_success_alert_batches = 0U;
    s_rx_handoff_dropped = 0U;
    s_recovery_requested = false;
    ESP_LOGI(TAG, "TWAI running at %lu kbit/s TX=GPIO%d RX=GPIO%d mode=%s",
             (unsigned long)(s_bus_config.bitrate / 1000U),
             BOARD_CAN_TX_GPIO, BOARD_CAN_RX_GPIO,
             mode == CAN_MODE_LISTEN_ONLY ? "listen-only" : "normal");
    return ESP_OK;
}

esp_err_t can_init_with_config(const can_bus_config_t *config)
{
    if (!bus_config_is_valid(config)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_initialized) {
        return ESP_OK;
    }

    s_bus_config = *config;
    s_rx_filter = CAN_RX_FILTER_ACCEPT_ALL;
    s_current_mode = CAN_MODE_CONFIG;
    s_rx_driver_lock = xSemaphoreCreateMutex();
    if (s_rx_driver_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    s_rx_frames = xQueueCreate(CAN_RX_HANDOFF_LENGTH, sizeof(can_frame_t));
    if (s_rx_frames == NULL) {
        vSemaphoreDelete(s_rx_driver_lock);
        s_rx_driver_lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(can_rx_task, "can_rx", 3072, NULL, 7, NULL) != pdPASS) {
        vQueueDelete(s_rx_frames);
        vSemaphoreDelete(s_rx_driver_lock);
        s_rx_frames = NULL;
        s_rx_driver_lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_initialized = true;
    ESP_LOGI(TAG, "CAN configured; TWAI remains stopped until a mode is selected");
    return ESP_OK;
}

esp_err_t can_init(void)
{
    const can_bus_config_t config = {
        .bitrate =
#if defined(CONFIG_OBD_CAN_BITRATE_250K) && CONFIG_OBD_CAN_BITRATE_250K
            CAN_BITRATE_250_KBPS,
#else
            CAN_BITRATE_500_KBPS,
#endif
        .extended_ids =
#if defined(CONFIG_OBD_CAN_ID_EXTENDED) && CONFIG_OBD_CAN_ID_EXTENDED
            true,
#else
            false,
#endif
    };
    return can_init_with_config(&config);
}

esp_err_t can_reconfigure(const can_bus_config_t *config)
{
    if (!s_initialized || s_current_mode != CAN_MODE_CONFIG || s_driver_installed) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!bus_config_is_valid(config)) {
        return ESP_ERR_INVALID_ARG;
    }

    s_bus_config = *config;
    s_rx_filter = CAN_RX_FILTER_ACCEPT_ALL;
    ESP_LOGI(TAG, "CAN configuration updated: bitrate=%lu id-format=%s",
             (unsigned long)config->bitrate,
             config->extended_ids ? "29-bit" : "11-bit");
    return ESP_OK;
}

esp_err_t can_get_config(can_bus_config_t *config)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *config = s_bus_config;
    return ESP_OK;
}

esp_err_t can_set_mode(can_mode_t mode)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mode != CAN_MODE_NORMAL && mode != CAN_MODE_LISTEN_ONLY &&
        mode != CAN_MODE_CONFIG) {
        return ESP_ERR_INVALID_ARG;
    }
    if (mode == s_current_mode) {
        return ESP_OK;
    }
    xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
    esp_err_t err = uninstall_driver();
    if (err != ESP_OK) {
        xSemaphoreGive(s_rx_driver_lock);
        return err;
    }
    xQueueReset(s_rx_frames);
    s_current_mode = CAN_MODE_CONFIG;
    if (mode == CAN_MODE_CONFIG) {
        xSemaphoreGive(s_rx_driver_lock);
        return ESP_OK;
    }
    err = install_driver(mode);
    xSemaphoreGive(s_rx_driver_lock);
    return err;
}

static bool can_retry_after_failure(const twai_status_info_t *before,
                                    const twai_status_info_t *after,
                                    unsigned attempt)
{
    return after->state == TWAI_STATE_RUNNING &&
           after->arb_lost_count != before->arb_lost_count &&
           after->bus_error_count == before->bus_error_count &&
           attempt < CAN_TX_MAX_ATTEMPTS - 1U;
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool can_driver_test_retry_allowed(uint32_t before_arbitration,
                                   uint32_t after_arbitration,
                                   uint32_t before_bus_errors,
                                   uint32_t after_bus_errors,
                                   bool running, unsigned attempt)
{
    const twai_status_info_t before = {
        .arb_lost_count = before_arbitration,
        .bus_error_count = before_bus_errors,
    };
    const twai_status_info_t after = {
        .state = running ? TWAI_STATE_RUNNING : TWAI_STATE_BUS_OFF,
        .arb_lost_count = after_arbitration,
        .bus_error_count = after_bus_errors,
    };
    return can_retry_after_failure(&before, &after, attempt);
}
#endif

esp_err_t can_send(const can_frame_t *frame)
{
    if (!s_initialized || !s_driver_installed || s_current_mode != CAN_MODE_NORMAL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (frame == NULL || frame->dlc > TWAI_FRAME_MAX_DLC ||
        (!frame->extended && frame->id > TWAI_STD_ID_MASK) ||
        (frame->extended && frame->id > TWAI_EXT_ID_MASK)) {
        return ESP_ERR_INVALID_ARG;
    }

    twai_message_t message = {
        .flags = TWAI_MSG_FLAG_SS |
                 (frame->extended ? TWAI_MSG_FLAG_EXTD : TWAI_MSG_FLAG_NONE) |
                 (frame->rtr ? TWAI_MSG_FLAG_RTR : TWAI_MSG_FLAG_NONE),
        .identifier = frame->id,
        .data_length_code = frame->dlc,
    };
    if (!frame->rtr) {
        memcpy(message.data, frame->data, frame->dlc);
    }

    for (unsigned attempt = 0; attempt < CAN_TX_MAX_ATTEMPTS; ++attempt) {
        twai_status_info_t before = {0};
        esp_err_t err = get_driver_status(&before);
        if (err != ESP_OK) return err;
        if (before.state != TWAI_STATE_RUNNING || before.msgs_to_tx != 0U) {
            return ESP_ERR_INVALID_STATE;
        }
        err = twai_transmit(&message, 0);
        if (err != ESP_OK) return err;

        const TickType_t start = xTaskGetTickCount();
        const TickType_t timeout = pdMS_TO_TICKS(CAN_TX_WAIT_MS);
        uint32_t tx_alerts = 0U;
        for (;;) {
            const TickType_t elapsed = xTaskGetTickCount() - start;
            const TickType_t wait = elapsed < timeout ? timeout - elapsed : 0;
            uint32_t alerts = 0U;
            err = twai_read_alerts(&alerts, wait);
            if (err == ESP_ERR_TIMEOUT) break;
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Reading TX completion alert failed: %s", esp_err_to_name(err));
                break;
            }
            xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
            err = handle_alerts(alerts);
            xSemaphoreGive(s_rx_driver_lock);
            if (err != ESP_OK) break;
            tx_alerts |= alerts & (TWAI_ALERT_TX_SUCCESS | TWAI_ALERT_TX_FAILED);
            if (tx_alerts != 0U || (alerts & TWAI_ALERT_BUS_OFF) != 0U) break;
        }

        if (err == ESP_OK && tx_alerts == TWAI_ALERT_TX_SUCCESS) {
            return ESP_OK;
        }
        if (err == ESP_OK && tx_alerts == TWAI_ALERT_TX_FAILED) {
            twai_status_info_t after = {0};
            err = get_driver_status(&after);
            if (err != ESP_OK) return err;
            if (can_retry_after_failure(&before, &after, attempt)) {
                ESP_LOGW(TAG, "TX arbitration lost; retry %u/%u",
                         attempt + 2U, CAN_TX_MAX_ATTEMPTS);
                continue;
            }
            return ESP_FAIL;
        }

        /* A pending single-shot frame must not outlive its transaction. */
        xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
        twai_status_info_t status = {0};
        esp_err_t reset_err = twai_get_status_info(&status);
        if (reset_err == ESP_OK && status.state == TWAI_STATE_RUNNING) {
            reset_err = twai_stop();
            if (reset_err == ESP_OK) {
                pump_rx_frames(256U);
                reset_err = twai_start();
            }
        }
        xSemaphoreGive(s_rx_driver_lock);
        if (reset_err != ESP_OK) {
            ESP_LOGE(TAG, "Could not abort uncertain TX: %s", esp_err_to_name(reset_err));
            return reset_err;
        }
        ESP_LOGE(TAG, "TX completion uncertain; controller stopped if running, not retried");
        return err != ESP_OK && err != ESP_ERR_TIMEOUT ? err : ESP_ERR_TIMEOUT;
    }
    return ESP_FAIL;
}

esp_err_t can_available(bool *available)
{
    if (!s_initialized || !s_driver_installed) {
        return ESP_ERR_INVALID_STATE;
    }
    if (available == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    twai_status_info_t status = {0};
    const esp_err_t err = get_driver_status(&status);
    if (err != ESP_OK) {
        return err;
    }
    *available = uxQueueMessagesWaiting(s_rx_frames) > 0U;
    return ESP_OK;
}

esp_err_t can_receive(can_frame_t *frame)
{
    if (!s_initialized || !s_driver_installed ||
        s_current_mode == CAN_MODE_CONFIG) {
        return ESP_ERR_INVALID_STATE;
    }
    if (frame == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
    esp_err_t err = collect_alerts();
    xSemaphoreGive(s_rx_driver_lock);
    if (err != ESP_OK) {
        return err;
    }

    return xQueueReceive(s_rx_frames, frame, 0) == pdPASS
        ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t can_read_diagnostics(can_diagnostics_t *diagnostics)
{
    if (!s_initialized || !s_driver_installed) {
        return ESP_ERR_INVALID_STATE;
    }
    if (diagnostics == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    twai_status_info_t status = {0};
    const esp_err_t err = get_driver_status(&status);
    if (err != ESP_OK) {
        return err;
    }

    memset(diagnostics, 0, sizeof(*diagnostics));
    switch (status.state) {
    case TWAI_STATE_STOPPED:
        diagnostics->state = CAN_CONTROLLER_STOPPED;
        break;
    case TWAI_STATE_RUNNING:
        diagnostics->state = CAN_CONTROLLER_RUNNING;
        break;
    case TWAI_STATE_BUS_OFF:
        diagnostics->state = CAN_CONTROLLER_BUS_OFF;
        break;
    case TWAI_STATE_RECOVERING:
        diagnostics->state = CAN_CONTROLLER_RECOVERING;
        break;
    default:
        return ESP_FAIL;
    }
    diagnostics->tx_queue_depth = status.msgs_to_tx;
    diagnostics->rx_queue_depth = status.msgs_to_rx;
    diagnostics->rx_handoff_queue_depth = uxQueueMessagesWaiting(s_rx_frames);
    xSemaphoreTake(s_rx_driver_lock, portMAX_DELAY);
    diagnostics->rx_handoff_dropped_count = s_rx_handoff_dropped;
    xSemaphoreGive(s_rx_driver_lock);
    diagnostics->tx_error_counter = status.tx_error_counter;
    diagnostics->rx_error_counter = status.rx_error_counter;
    diagnostics->tx_failed_count = status.tx_failed_count;
    diagnostics->tx_success_alert_batches = s_tx_success_alert_batches;
    diagnostics->rx_missed_count = status.rx_missed_count;
    diagnostics->rx_overrun_count = status.rx_overrun_count;
    diagnostics->arbitration_lost_count = status.arb_lost_count;
    diagnostics->bus_error_count = status.bus_error_count;
    diagnostics->alerts = s_alert_history;
    return ESP_OK;
}

esp_err_t can_configure_obd_response_filters(void)
{
    if (!s_initialized || s_current_mode != CAN_MODE_CONFIG || s_driver_installed) {
        return ESP_ERR_INVALID_STATE;
    }
    s_rx_filter = CAN_RX_FILTER_OBD_RESPONSES;
    ESP_LOGI(TAG, "Software OBD response filtering enabled for %s identifiers",
             s_bus_config.extended_ids ? "29-bit 0x18DAF1xx" :
             "11-bit 0x7E8-0x7EF and 0x610-0x61F");
    return ESP_OK;
}

esp_err_t can_configure_diagnostic_accept_all_rx(void)
{
    if (!s_initialized || s_current_mode != CAN_MODE_CONFIG || s_driver_installed) {
        return ESP_ERR_INVALID_STATE;
    }
    s_rx_filter = CAN_RX_FILTER_ACCEPT_ALL;
    ESP_LOGI(TAG, "Software CAN receive filtering disabled for passive discovery");
    return ESP_OK;
}

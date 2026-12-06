#include <ctype.h>
#include <stdio.h>

#include "can_driver.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "obd_client.h"
#include "sdkconfig.h"
#include "vehicle_ui.h"
#include "uart_can_bridge.h"

static const char *TAG = "app_main";
#define APP_COMMAND_QUEUE_LENGTH 16U
#define APP_OBD_TASK_PRIORITY 6U
static StaticQueue_t s_command_queue_storage;
static uint8_t s_command_queue_buffer[APP_COMMAND_QUEUE_LENGTH * sizeof(char)];
static QueueHandle_t s_command_queue;
/* Runtime command responses use the same USB Serial/JTAG console as ESP_LOGx. */
static void app_console_print(const char *message)
{
    if (message != NULL) {
        ESP_LOGI(TAG, "%s", message);
    }
}

static void app_handle_runtime_command(char command)
{
    char cmd = (char)tolower((unsigned char)command);
    switch (cmd) {
    case '0':
        obd_client_set_pid_polling_enabled(false);
        app_console_print("[PID] Polling STOPPED");
        break;
    case '1':
        obd_client_set_pid_polling_enabled(true);
        app_console_print("[PID] Polling STARTED");
        break;
    case '?':
        app_console_print(obd_client_is_pid_polling_enabled() ?
                       "[PID] Polling STATUS: ENABLED" :
                       "[PID] Polling STATUS: DISABLED");
        break;
    case 'p': {
        const obd_manual_status_t status = obd_client_manual_mode_status();
        const bool enable = status == OBD_MANUAL_AUTO || status == OBD_MANUAL_RELEASING;
        obd_client_manual_mode_request(enable);
        app_console_print(enable ? "[MANUAL] Requested; wait for Manual CAN mode ON"
                                 : "[MANUAL] Release requested");
        break;
    }
    case 'v':
        if (obd_client_vehicle_identify() == ESP_OK) {
            app_console_print("[VEH] Vehicle identification started");
        } else {
            ESP_LOGE(TAG, "[VEH] Vehicle identification rejected");
        }
        break;
    case 'd': {
        if (obd_client_did_scan_powertrain_start() == ESP_OK) {
            app_console_print("[DID] Broad engine + TCU candidate scan started (Haldex route is not enabled)");
        } else {
            ESP_LOGE(TAG, "[DID] Broad powertrain DID scan not started");
        }
        break;
    }
    default:
        break;
    }
}

static void app_runtime_command_sink(char command)
{
    if (xQueueSend(s_command_queue, &command, 0) != pdPASS) {
        ESP_LOGE(TAG, "UART command queue full; command '%c' rejected", command);
    }
}

void app_main(void)
{
#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
    if (uart_can_bridge_test_protocol()) {
        ESP_LOGI(TAG, "PASS UART bridge protocol");
    } else {
        ESP_LOGE(TAG, "FAIL UART bridge protocol");
    }
    obd_client_run_protocol_tests();
    return;
#else
    esp_err_t err = can_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "can_init failed: %s", esp_err_to_name(err));
        return;
    }

    /* Display is optional; CAN monitoring continues if the display cannot start. */
    err = vehicle_ui_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "CrowPanel UI unavailable; continuing CAN monitoring without display updates");
    }

    /* Select passive Listen-Only or active OBD requests via Kconfig; passive is default. */
    err = obd_client_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "obd_client_start failed: %s", esp_err_to_name(err));
        return;
    }

#if defined(CONFIG_OBD_ACTIVE_TX) && CONFIG_OBD_ACTIVE_TX
    ESP_LOGI(TAG, "Active OBD RPM requests ENABLED by build configuration");
#else
    ESP_LOGI(TAG, "Passive Listen-Only CAN monitor active; firmware will NOT transmit or ACK CAN frames");
#endif

    ESP_LOGI(TAG, "Automatic vehicle identification and brand-based OEM DID discovery enabled");

    s_command_queue = xQueueCreateStatic(APP_COMMAND_QUEUE_LENGTH, sizeof(char),
                                         s_command_queue_buffer, &s_command_queue_storage);
    if (s_command_queue == NULL) {
        ESP_LOGE(TAG, "Could not create UART command queue");
        return;
    }
    err = uart_can_bridge_start(app_runtime_command_sink);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start UART CAN bridge: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "UART0 commands: p, 0, 1, ?, v, d; bridge: M, B, S, Q");

    /* Keep diagnostic processing above UI tasks and below CAN RX (priority 7). */
    vTaskPrioritySet(NULL, APP_OBD_TASK_PRIORITY);
    while (true) {
        char command;
        while (xQueueReceive(s_command_queue, &command, 0) == pdPASS) {
            app_handle_runtime_command(command);
        }
        obd_client_poll();
        vTaskDelay(pdMS_TO_TICKS(1) > 0 ? pdMS_TO_TICKS(1) : 1);
    }
#endif
}

#include "uart_can_bridge.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "can_driver.h"
#include "obd_client.h"
#include "sdkconfig.h"

static const char *TAG = "uart_can_bridge";

#define UART_PORT UART_NUM_0
#define UART_TX_GPIO 43
#define UART_RX_GPIO 44
#define UART_BAUD 115200
#define UART_RX_BUF_SIZE 1024
#define UART_TX_BUF_SIZE 1024
#define LINE_BUF_SIZE 256
#define CAN_RX_IDLE_MS 1000U
#define CAN_RX_MAX_MS 5000U

static uart_can_bridge_command_cb_t s_runtime_cb;

static void uart_write_str(const char *s)
{
    uart_write_bytes(UART_PORT, s, strlen(s));
}

static void uart_write_frame(const can_frame_t *frame)
{
    char buf[128];
    int n = snprintf(buf, sizeof(buf), "R %lX %02X ",
                     (unsigned long)frame->id, frame->dlc);
    if (n < 0 || n >= (int)sizeof(buf)) return;
    size_t used = (size_t)n;
    for (uint8_t i = 0; i < frame->dlc; i++) {
        n = snprintf(buf + used, sizeof(buf) - used, "%02X ", frame->data[i]);
        if (n < 0 || (size_t)n >= sizeof(buf) - used) return;
        used += (size_t)n;
    }
    buf[used++] = '\n';
    uart_write_bytes(UART_PORT, buf, used);
}

static bool parse_hex(const char *text, uint32_t max, uint32_t *value)
{
    if (text == NULL || *text == '\0' || *text == '-' || *text == '+') return false;
    char *end = NULL;
    errno = 0;
    const unsigned long parsed = strtoul(text, &end, 16);
    if (errno != 0 || *end != '\0' || parsed > max) return false;
    *value = (uint32_t)parsed;
    return true;
}

static bool make_flow_control(const can_frame_t *req, const can_frame_t *rx, can_frame_t *fc)
{
    if (req->rtr || rx->rtr || req->extended != rx->extended ||
        req->dlc < 2U || (req->data[0] & 0xF0U) != 0U ||
        req->data[0] == 0U || req->data[0] > req->dlc - 1U ||
        rx->dlc < 3U || (rx->data[0] & 0xF0U) != 0x10U ||
        (((uint16_t)(rx->data[0] & 0x0FU) << 8) | rx->data[1]) <= 7U) return false;
    if (rx->data[2] != (uint8_t)(req->data[1] + 0x40U) &&
        !(rx->data[2] == 0x7FU && rx->dlc >= 4U && rx->data[3] == req->data[1])) {
        return false;
    }
    if (rx->data[2] != 0x7FU) {
        if ((req->data[1] == 0x01U || req->data[1] == 0x09U) &&
            (req->data[0] < 2U || rx->dlc < 4U || rx->data[3] != req->data[2])) return false;
        if (req->data[1] == 0x22U &&
            (req->data[0] < 3U || rx->dlc < 5U || rx->data[3] != req->data[2] ||
             rx->data[4] != req->data[3])) return false;
    }
    uint32_t fc_id;
    if (!rx->extended) {
        if (rx->id < 0x7E8U || rx->id > 0x7EFU) return false;
        if (req->id != 0x7DFU &&
            !(req->id >= 0x7E0U && req->id <= 0x7E7U && rx->id == req->id + 8U)) return false;
        fc_id = rx->id - 8U;
    } else {
        if ((rx->id & 0xFFFFFF00U) != 0x18DAF100U) return false;
        fc_id = 0x18DA0000U | ((rx->id & 0xFFU) << 8) | 0xF1U;
        if (req->id != fc_id && req->id != 0x18DB33F1U) return false;
    }
    *fc = (can_frame_t){ .id = fc_id, .dlc = 8U, .extended = rx->extended,
                         .data = {0x30U, 0U, 0U, 0U, 0U, 0U, 0U, 0U} };
    return true;
}

#if defined(CONFIG_OBD_RUN_PROTOCOL_TESTS) && CONFIG_OBD_RUN_PROTOCOL_TESTS
bool uart_can_bridge_test_protocol(void)
{
    uint32_t value = 0U;
    if (!parse_hex("FF", 255U, &value) || value != 255U ||
        parse_hex("100", 255U, &value) || parse_hex("12x", 255U, &value)) return false;
    can_frame_t req = {.id = 0x7E0U, .dlc = 8U, .data = {0x02U, 0x09U, 0x02U}};
    can_frame_t rx = {.id = 0x7E8U, .dlc = 8U, .data = {0x10U, 0x14U, 0x49U, 0x02U}};
    can_frame_t fc;
    if (!make_flow_control(&req, &rx, &fc) || fc.id != 0x7E0U || fc.data[0] != 0x30U) return false;
    rx.id = 0x7E9U;
    if (make_flow_control(&req, &rx, &fc)) return false;
    req.id = 0x7DFU;
    if (!make_flow_control(&req, &rx, &fc) || fc.id != 0x7E1U) return false;
    rx.data[2] = 0x62U;
    if (make_flow_control(&req, &rx, &fc)) return false;
    req.id = 0x18DA10F1U;
    req.extended = true;
    rx.id = 0x18DAF110U;
    rx.extended = true;
    rx.data[2] = 0x49U;
    return make_flow_control(&req, &rx, &fc) && fc.id == req.id && fc.extended;
}
#endif

static void process_line(char *line)
{
    char *tokens[16];
    int tok_count = 0;
    char *saveptr = NULL;
    char *tok = strtok_r(line, " \t\r\n", &saveptr);
    while (tok != NULL && tok_count < 16) {
        tokens[tok_count++] = tok;
        tok = strtok_r(NULL, " \t\r\n", &saveptr);
    }

    if (tok_count == 0) {
        return;
    }

    obd_client_manual_mode_touch();
    if (strcmp(tokens[0], "M") == 0) {
        if (tok_count == 1 || (tok_count == 2 && strcmp(tokens[1], "?") == 0)) {
            const obd_manual_status_t status = obd_client_manual_mode_status();
            uart_write_str(status == OBD_MANUAL_ACTIVE ? "OK MANUAL\n" :
                           status == OBD_MANUAL_PENDING ? "OK PENDING\n" :
                           status == OBD_MANUAL_RELEASING ? "OK RELEASING\n" : "OK AUTO\n");
        } else if (tok_count == 2 && strcmp(tokens[1], "1") == 0) {
            obd_client_manual_mode_request(true);
            uart_write_str("OK PENDING\n");
        } else if (tok_count == 2 && strcmp(tokens[1], "0") == 0) {
            obd_client_manual_mode_request(false);
            const TickType_t start = xTaskGetTickCount();
            while (obd_client_manual_mode_status() != OBD_MANUAL_AUTO &&
                   xTaskGetTickCount() - start < pdMS_TO_TICKS(2000)) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            uart_write_str(obd_client_manual_mode_status() == OBD_MANUAL_AUTO
                           ? "OK AUTO\n" : "ERR RELEASE_TIMEOUT\n");
        } else {
            uart_write_str("ERR ARGS\n");
        }
        return;
    }

    if (strcmp(tokens[0], "B") == 0) {
        if (tok_count != 2 || (strcmp(tokens[1], "250") != 0 &&
                               strcmp(tokens[1], "500") != 0)) {
            uart_write_str("ERR ARGS\n");
            return;
        }
        if (obd_client_manual_mode_status() != OBD_MANUAL_ACTIVE) {
            uart_write_str("ERR NOT_MANUAL\n");
            return;
        }
        can_bus_config_t cfg;
        if (can_get_config(&cfg) != ESP_OK) {
            uart_write_str("ERR GET_CFG\n");
            return;
        }
        const uint32_t target = strcmp(tokens[1], "250") == 0
            ? CAN_BITRATE_250_KBPS : CAN_BITRATE_500_KBPS;
        uart_write_str(cfg.bitrate == target ? "OK BITRATE\n" : "ERR BITRATE_LOCKED\n");
        return;
    }

    if (strcmp(tokens[0], "S") == 0) {
        uint32_t id, dlc;
        if (tok_count < 3 || !parse_hex(tokens[1], 0x1FFFFFFFU, &id) ||
            !parse_hex(tokens[2], 8U, &dlc) || tok_count > (int)(3U + dlc)) {
            uart_write_str("ERR ARGS\n");
            return;
        }
        can_frame_t frame = {
            .id = id,
            .dlc = (uint8_t)dlc,
            .extended = id > 0x7FFU,
            .rtr = false,
        };
        for (uint8_t i = 0; i < dlc; i++) {
            uint32_t byte = 0U;
            if (3 + i < tok_count && !parse_hex(tokens[3 + i], 0xFFU, &byte)) {
                uart_write_str("ERR DATA\n");
                return;
            }
            frame.data[i] = (uint8_t)byte;
        }
        if (!obd_client_manual_can_begin()) {
            uart_write_str("ERR NOT_MANUAL\n");
            return;
        }
        esp_err_t err = can_send(&frame);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Manual CAN transmission failed: %s", esp_err_to_name(err));
            obd_client_manual_can_end();
            uart_write_str("ERR TX\n");
            return;
        }

        const TickType_t start = xTaskGetTickCount();
        TickType_t last_rx = start;
        bool got_any = false;
        const char *failure = NULL;
        while (xTaskGetTickCount() - start < pdMS_TO_TICKS(CAN_RX_MAX_MS) &&
               xTaskGetTickCount() - last_rx < pdMS_TO_TICKS(CAN_RX_IDLE_MS)) {
            can_frame_t rx;
            err = can_receive(&rx);
            if (err == ESP_OK) {
                can_frame_t fc;
                if (make_flow_control(&frame, &rx, &fc)) {
                    err = can_send(&fc);
                    if (err != ESP_OK) {
                        ESP_LOGE(TAG, "ISO-TP flow control failed: %s", esp_err_to_name(err));
                        failure = "ERR FC\n";
                    }
                }
                uart_write_frame(&rx);
                got_any = true;
                last_rx = xTaskGetTickCount();
                if (failure != NULL) break;
            } else if (err != ESP_ERR_NOT_FOUND) {
                ESP_LOGE(TAG, "Manual CAN receive failed: %s", esp_err_to_name(err));
                failure = "ERR RX\n";
                break;
            } else {
                vTaskDelay(pdMS_TO_TICKS(5));
            }
        }
        obd_client_manual_can_end();
        uart_write_str(failure != NULL ? failure : (got_any ? "OK\n" : "ERR TIMEOUT\n"));
        return;
    }

    if (strcmp(tokens[0], "Q") == 0 || strcmp(tokens[0], "QUIT") == 0) {
        uart_write_str("OK BYE\n");
        return;
    }

    uart_write_str("ERR CMD\n");
}

static void uart_can_bridge_task(void *arg)
{
    (void)arg;
    uint8_t line[LINE_BUF_SIZE];
    size_t len = 0;

    for (;;) {
        uint8_t ch = 0;
        const int r = uart_read_bytes(UART_PORT, &ch, 1, portMAX_DELAY);
        if (r <= 0) {
            continue;
        }

        if (len == 0U && ch != 0U && strchr("01?pvd", ch) != NULL) {
            if (s_runtime_cb != NULL) s_runtime_cb((char)ch);
            continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (len > 0) {
                line[len] = '\0';
                process_line((char *)line);
                len = 0;
            }
            continue;
        }

        if (len < LINE_BUF_SIZE - 1) {
            line[len++] = ch;
        } else {
            len = 0;
            uart_write_str("ERR LINE_LONG\n");
        }
    }
}

esp_err_t uart_can_bridge_start(uart_can_bridge_command_cb_t callback)
{
    const uart_config_t uart_config = {
        .baud_rate = UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t err = uart_driver_install(UART_PORT, UART_RX_BUF_SIZE, UART_TX_BUF_SIZE, 0, NULL, 0);
    if (err != ESP_OK) return err;
    err = uart_param_config(UART_PORT, &uart_config);
    if (err == ESP_OK) {
        err = uart_set_pin(UART_PORT, UART_TX_GPIO, UART_RX_GPIO,
                           UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        (void)uart_driver_delete(UART_PORT);
        return err;
    }
    s_runtime_cb = callback;

    BaseType_t rc = xTaskCreate(uart_can_bridge_task,
                                "uart_can_bridge",
                                4096,
                                NULL,
                                5,
                                NULL);
    if (rc != pdPASS) {
        ESP_LOGE(TAG, "Failed to create uart_can_bridge task");
        (void)uart_driver_delete(UART_PORT);
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "UART CAN bridge started on UART0 TX=%d RX=%d baud=%d",
             UART_TX_GPIO, UART_RX_GPIO, UART_BAUD);
    return ESP_OK;
}
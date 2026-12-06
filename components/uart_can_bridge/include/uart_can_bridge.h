#ifndef UART_CAN_BRIDGE_H
#define UART_CAN_BRIDGE_H

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*uart_can_bridge_command_cb_t)(char command);
esp_err_t uart_can_bridge_start(uart_can_bridge_command_cb_t callback);
bool uart_can_bridge_test_protocol(void);

#ifdef __cplusplus
}
#endif

#endif
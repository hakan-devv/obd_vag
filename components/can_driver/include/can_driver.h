#ifndef CAN_DRIVER_H
#define CAN_DRIVER_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t id;
    uint8_t dlc;
    uint8_t data[8];
    bool extended;
    bool rtr;
} can_frame_t;

typedef enum {
    CAN_CONTROLLER_STOPPED = 0,
    CAN_CONTROLLER_RUNNING,
    CAN_CONTROLLER_BUS_OFF,
    CAN_CONTROLLER_RECOVERING,
} can_controller_state_t;

typedef struct {
    can_controller_state_t state;
    uint32_t tx_queue_depth;
    uint32_t rx_queue_depth;
    uint32_t rx_handoff_queue_depth;
    uint32_t rx_handoff_dropped_count;
    uint32_t tx_error_counter;
    uint32_t rx_error_counter;
    uint32_t tx_failed_count;
    /* Alert batches observed, not necessarily the number of transmitted frames. */
    uint32_t tx_success_alert_batches;
    uint32_t rx_missed_count;
    uint32_t rx_overrun_count;
    uint32_t arbitration_lost_count;
    uint32_t bus_error_count;
    uint32_t alerts;
} can_diagnostics_t;

typedef enum {
    CAN_MODE_NORMAL = 0,
    CAN_MODE_LISTEN_ONLY,
    CAN_MODE_CONFIG,
} can_mode_t;

typedef enum {
    CAN_BITRATE_250_KBPS = 250000U,
    CAN_BITRATE_500_KBPS = 500000U,
} can_bitrate_t;

typedef struct {
    can_bitrate_t bitrate;
    bool extended_ids;
} can_bus_config_t;

esp_err_t can_init(void);
esp_err_t can_init_with_config(const can_bus_config_t *config);
/* Reconfiguration is allowed only in Configuration mode. */
esp_err_t can_reconfigure(const can_bus_config_t *config);
esp_err_t can_get_config(can_bus_config_t *config);
/* CAN operations, including alert reads, must be called by one protocol task.
 * ESP_OK means TWAI reported TX success; it does not prove ECU processing. */
esp_err_t can_send(const can_frame_t *frame);
esp_err_t can_receive(can_frame_t *frame);
/* Returns ESP_OK and writes *available, or returns a driver/state error. */
esp_err_t can_available(bool *available);
esp_err_t can_set_mode(can_mode_t mode);
esp_err_t can_read_diagnostics(can_diagnostics_t *diagnostics);
/* Enable software filtering for supported OBD response families. */
esp_err_t can_configure_obd_response_filters(void);
/* Accept all standard/extended IDs for passive discovery. */
esp_err_t can_configure_diagnostic_accept_all_rx(void);

#ifdef __cplusplus
}
#endif

#endif

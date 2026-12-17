#include <stdbool.h>
#include <string.h>

#include "esp_log.h"
#include "can_discovery.h"
#include "can_driver_test.h"
#include "diag_ecu_profile.h"
#include "did_profile.h"
#include "isotp.h"
#include "obd_client_test.h"
#include "obd_client.h"
#include "parameter_manager.h"
#include "pid_scheduler.h"
#include "uds_client.h"
#include "vehicle_ui.h"

static const char *TAG = "protocol_tests";
static did_poll_set_t set;

typedef struct {
    can_frame_t last_frame;
    unsigned call_count;
    esp_err_t result;
} fake_can_t;

static esp_err_t capture_frame(const can_frame_t *frame, void *context)
{
    fake_can_t *fake = context;
    fake->last_frame = *frame;
    ++fake->call_count;
    return fake->result;
}

static isotp_config_t standard_isotp_config(void)
{
    return (isotp_config_t) {
        .tx_id = 0x7E0U,
        .rx_id = 0x7E8U,
        .extended_id = false,
        .padding = 0x00U,
        .rx_block_size = 0U,
        .rx_st_min = 0U,
    };
}

static isotp_config_t bmw_isotp_config(uint32_t rx_id, uint8_t tx_address)
{
    return (isotp_config_t) {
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
}

#define CHECK(condition) do { \
    if (!(condition)) { \
        ESP_LOGE(TAG, "%s:%d failed: %s", __func__, __LINE__, #condition); \
        return false; \
    } \
} while (0)

#define RUN_TEST(test_fn) do { \
    ++total; \
    if ((test_fn)()) { \
        ESP_LOGI(TAG, "PASS %s", #test_fn); \
    } else { \
        ++failed; \
    } \
} while (0)

static bool test_isotp_single_frame_send(void)
{
    fake_can_t fake = {0};
    isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const uint8_t payload[] = {0x01U, 0x0CU, 0x00U};

    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, payload, sizeof(payload), 0U) == ESP_OK);
    CHECK(fake.call_count == 1U);
    CHECK(fake.last_frame.data[0] == 0x03U);
    CHECK(memcmp(&fake.last_frame.data[1], payload, sizeof(payload)) == 0);
    CHECK(fake.last_frame.data[7] == 0x00U);
    return true;
}

static bool test_isotp_single_frame_receive(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t frame = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x03U, 0x41U, 0x0CU, 0x1FU, 0U, 0U, 0U, 0U},
    };
    static isotp_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_on_frame(&context, &frame, 10U, &event) == ISOTP_EVENT_PDU_RECEIVED);
    CHECK(event.length == 3U);
    CHECK(memcmp(event.data, &frame.data[1], event.length) == 0);
    return true;
}

static bool test_isotp_extended_addressing_single_frames(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = bmw_isotp_config(0x618U, 0x18U);
    const uint8_t request[] = {0x22U, 0xDAU, 0x12U};
    const can_frame_t response = {
        .id = 0x618U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0xF1U, 0x04U, 0x62U, 0xDAU, 0x12U, 0x00U, 0U, 0U},
    };
    const can_frame_t unrelated_address = {
        .id = 0x618U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x12U, 0x04U, 0x62U, 0xDAU, 0x12U, 0x00U, 0U, 0U},
    };
    static isotp_event_t event;

    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, request, sizeof(request), 0U) == ESP_OK);
    CHECK(fake.last_frame.id == 0x6F1U);
    CHECK(fake.last_frame.data[0] == 0x18U);
    CHECK(fake.last_frame.data[1] == 0x03U);
    CHECK(memcmp(&fake.last_frame.data[2], request, sizeof(request)) == 0);

    CHECK(isotp_on_frame(&context, &unrelated_address, 1U, &event) ==
          ISOTP_EVENT_NONE);
    CHECK(isotp_on_frame(&context, &response, 2U, &event) ==
          ISOTP_EVENT_PDU_RECEIVED);
    CHECK(event.length == 4U);
    CHECK(memcmp(event.data, &response.data[2], event.length) == 0);
    return true;
}

static bool test_isotp_extended_addressing_multiframes(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = bmw_isotp_config(0x612U, 0x12U);
    const uint8_t request[] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    const can_frame_t flow_control = {
        .id = 0x612U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0xF1U, 0x30U, 0U, 0U, 0U, 0U, 0U, 0U},
    };
    const can_frame_t first_response = {
        .id = 0x612U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0xF1U, 0x10U, 0x08U, 0x62U, 0x58U, 0x2EU, 1U, 2U},
    };
    const can_frame_t consecutive_response = {
        .id = 0x612U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0xF1U, 0x21U, 3U, 4U, 5U, 6U, 7U, 8U},
    };
    static isotp_event_t event;

    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, request, sizeof(request), 100U) == ESP_OK);
    CHECK(fake.last_frame.data[0] == 0x12U);
    CHECK(fake.last_frame.data[1] == 0x10U);
    CHECK(fake.last_frame.data[2] == 0x08U);
    CHECK(memcmp(&fake.last_frame.data[3], request, 5U) == 0);
    CHECK(isotp_on_frame(&context, &flow_control, 200U, &event) ==
          ISOTP_EVENT_NONE);
    CHECK(isotp_tick(&context, 200U, &event) == ISOTP_EVENT_TX_COMPLETE);
    CHECK(fake.last_frame.data[0] == 0x12U);
    CHECK(fake.last_frame.data[1] == 0x21U);
    CHECK(fake.last_frame.data[2] == 6U);
    CHECK(fake.last_frame.data[3] == 7U);
    CHECK(fake.last_frame.data[4] == 8U);

    CHECK(isotp_on_frame(&context, &first_response, 300U, &event) ==
          ISOTP_EVENT_NONE);
    CHECK(fake.last_frame.data[0] == 0x12U);
    CHECK(fake.last_frame.data[1] == 0x30U);
    CHECK(isotp_on_frame(&context, &consecutive_response, 400U, &event) ==
          ISOTP_EVENT_PDU_RECEIVED);
    CHECK(event.length == 8U);
    CHECK(event.data[0] == 0x62U && event.data[1] == 0x58U &&
          event.data[2] == 0x2EU);
    CHECK(event.data[3] == 1U && event.data[7] == 5U);
    return true;
}

static bool test_isotp_multiframe_receive_and_flow_control(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t first = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x10U, 0x08U, 1U, 2U, 3U, 4U, 5U, 6U},
    };
    const can_frame_t consecutive = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x21U, 7U, 8U, 0U, 0U, 0U, 0U, 0U},
    };
    static isotp_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_on_frame(&context, &first, 100U, &event) == ISOTP_EVENT_NONE);
    CHECK(fake.last_frame.data[0] == 0x30U);
    CHECK(fake.last_frame.data[1] == 0U);
    CHECK(isotp_on_frame(&context, &consecutive, 200U, &event) ==
          ISOTP_EVENT_PDU_RECEIVED);
    CHECK(event.length == 8U);
    for (uint8_t i = 0; i < 8U; ++i) CHECK(event.data[i] == i + 1U);
    return true;
}

static bool test_isotp_sequence_mismatch(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t first = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x10U, 0x08U, 1U, 2U, 3U, 4U, 5U, 6U},
    };
    const can_frame_t wrong_sequence = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x22U, 7U, 8U, 0U, 0U, 0U, 0U, 0U},
    };
    static isotp_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_on_frame(&context, &first, 100U, &event) == ISOTP_EVENT_NONE);
    CHECK(isotp_on_frame(&context, &wrong_sequence, 200U, &event) ==
          ISOTP_EVENT_ERROR);
    CHECK(event.error == ISOTP_ERROR_SEQUENCE);
    return true;
}

static bool test_isotp_flow_control_direction(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const uint8_t payload[] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    const can_frame_t flow_control = {
        .id = 0x7E8U, .dlc = 3U, .extended = false, .rtr = false,
        .data = {0x30U, 0U, 0U},
    };
    static isotp_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, payload, sizeof(payload), 100U) == ESP_OK);
    CHECK(fake.last_frame.data[0] == 0x10U);
    CHECK(isotp_on_frame(&context, &flow_control, 200U, &event) == ISOTP_EVENT_NONE);
    CHECK(isotp_tick(&context, 200U, &event) == ISOTP_EVENT_TX_COMPLETE);
    CHECK(fake.last_frame.data[0] == 0x21U);
    CHECK(fake.last_frame.data[1] == 7U);
    CHECK(fake.last_frame.data[2] == 8U);
    return true;
}

static bool test_isotp_stmin_reserved_values(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const uint8_t payload[] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    can_frame_t flow_control = {
        .id = 0x7E8U, .dlc = 3U, .extended = false, .rtr = false,
        .data = {0x30U, 0U, 0x7FU},
    };
    static isotp_event_t event;

    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, payload, sizeof(payload), 100U) == ESP_OK);
    CHECK(isotp_on_frame(&context, &flow_control, 200U, &event) == ISOTP_EVENT_NONE);
    CHECK(isotp_tick(&context, 127199U, &event) == ISOTP_EVENT_NONE);
    CHECK(isotp_tick(&context, 127200U, &event) == ISOTP_EVENT_TX_COMPLETE);

    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_send(&context, payload, sizeof(payload), 100U) == ESP_OK);
    flow_control.data[2] = 0x80U;
    CHECK(isotp_on_frame(&context, &flow_control, 200U, &event) == ISOTP_EVENT_ERROR);
    CHECK(event.error == ISOTP_ERROR_FLOW_CONTROL);
    return true;
}

static bool test_isotp_receive_timeout(void)
{
    fake_can_t fake = {0};
    static isotp_context_t context;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t first = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x10U, 0x08U, 1U, 2U, 3U, 4U, 5U, 6U},
    };
    static isotp_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(isotp_init(&context, &config, capture_frame, &fake) == ESP_OK);
    CHECK(isotp_on_frame(&context, &first, 100U, &event) == ISOTP_EVENT_NONE);
    CHECK(isotp_tick(&context, 1000100U, &event) == ISOTP_EVENT_ERROR);
    CHECK(event.error == ISOTP_ERROR_RX_TIMEOUT);
    return true;
}

static bool test_pid_bitmap_discovery(void)
{
    const uint8_t bitmap[4] = {0x08U, 0x10U, 0x00U, 0x01U};

    parameter_manager_init();
    CHECK(parameter_manager_record_supported_page(0x7E8U, false, 0x00U,
                                                   bitmap) == ESP_OK);
    CHECK(parameter_manager_pid_support_known(0x7E8U, false, 0x05U));
    CHECK(parameter_manager_pid_supported(0x7E8U, false, 0x05U));
    CHECK(parameter_manager_pid_supported(0x7E8U, false, 0x0CU));
    CHECK(parameter_manager_page_has_continuation(bitmap));
    CHECK(!parameter_manager_pid_supported(0x7E8U, false, 0x0DU));
    const uint8_t next_page[4] = {0x80U, 0U, 0U, 0U};
    CHECK(parameter_manager_record_supported_page(0x7E8U, false, 0x20U,
                                                   next_page) == ESP_OK);
    CHECK(parameter_manager_pid_supported(0x7E8U, false, 0x21U));
    const uint8_t page_60[4] = {0U, 0U, 0x22U, 0U};
    CHECK(parameter_manager_record_supported_page(0x7E8U, false, 0x60U,
                                                   page_60) == ESP_OK);
    CHECK(parameter_manager_pid_supported(0x7E8U, false, 0x73U));
    CHECK(parameter_manager_pid_supported(0x7E8U, false, 0x77U));
    return true;
}

static bool test_standard_pid_decoders(void)
{
    parameter_value_t value = {0};
    const uint8_t rpm_data[2] = {0x1FU, 0x40U};
    const uint8_t coolant_data[1] = {0x5AU};

    parameter_manager_init();
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x0CU, rpm_data,
        sizeof(rpm_data), 100U, &value) == ESP_OK);
    CHECK(value.value > 1999.99f && value.value < 2000.01f);
    CHECK(value.validity == PARAM_VALIDITY_VALID);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x05U, coolant_data,
        sizeof(coolant_data), 200U, &value) == ESP_OK);
    CHECK(value.value > 49.99f && value.value < 50.01f);
    const uint8_t barometric_data[1] = {0x64U};
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x33U, barometric_data,
        sizeof(barometric_data), 300U, &value) == ESP_OK);
    CHECK(value.value == 100.0f && value.pid == 0x33U);
    return true;
}

static bool test_pid_decoder_rejects_bad_data_and_unknown_pid(void)
{
    parameter_value_t value = {0};
    const uint8_t short_rpm[1] = {0x1FU};

    parameter_manager_init();
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x0CU, short_rpm,
        sizeof(short_rpm), 100U, &value) == ESP_ERR_INVALID_SIZE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xFEU, short_rpm,
        sizeof(short_rpm), 100U, &value) == ESP_ERR_NOT_SUPPORTED);
    return true;
}

static bool test_pid_stale_transition(void)
{
    parameter_value_t value = {0};
    const uint8_t coolant_data[1] = {0x5AU};
    const uint8_t rpm_data[2] = {0x1FU, 0x40U};
    const uint8_t fuel_data[1] = {0x80U};

    CHECK(parameter_aging_after_us(100U) == 1800000LL);
    CHECK(parameter_stale_after_us(100U) == 8000000LL);
    CHECK(parameter_aging_after_us(250U) == 2250000LL);
    CHECK(parameter_stale_after_us(1000U) == 8000000LL);
    CHECK(parameter_aging_after_us(10000U) == 15000000LL);
    CHECK(parameter_stale_after_us(10000U) == 25000000LL);
    CHECK(parameter_aging_after_us(30000U) == 35000000LL);
    CHECK(parameter_stale_after_us(30000U) == 45000000LL);

    parameter_manager_init();
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x0CU, rpm_data,
        sizeof(rpm_data), 10U, &value) == ESP_OK);
    parameter_manager_mark_stale(1800009LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x0CU, &value));
    CHECK(value.validity == PARAM_VALIDITY_VALID);
    parameter_manager_mark_stale(1800010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x0CU, &value));
    CHECK(value.validity == PARAM_VALIDITY_AGING);
    parameter_manager_mark_stale(8000010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x0CU, &value));
    CHECK(value.validity == PARAM_VALIDITY_STALE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x05U, coolant_data,
        sizeof(coolant_data), 10U, &value) == ESP_OK);
    parameter_manager_set_effective_interval(0x05U, 1000U);
    parameter_manager_mark_stale(4500010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_AGING);
    CHECK(value.timestamp_us == 10U);
    parameter_manager_set_effective_interval(0x05U, 30000U);
    parameter_manager_mark_stale(4500010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_VALID);
    CHECK(value.timestamp_us == 10U);
    parameter_manager_set_effective_interval(0x05U, 2000U);
    parameter_manager_mark_stale(13000009LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_AGING);
    parameter_manager_mark_stale(13000010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_STALE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x2FU, fuel_data,
        sizeof(fuel_data), 10U, &value) == ESP_OK);
    parameter_manager_mark_stale(45000009LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x2FU, &value));
    CHECK(value.validity == PARAM_VALIDITY_VALID);
    parameter_manager_mark_stale(45000010LL);
    CHECK(parameter_manager_get_value(0x7E8U, false, 0x2FU, &value));
    CHECK(value.validity == PARAM_VALIDITY_STALE);
    return true;
}

static bool test_pid_timeout_status_and_recovery(void)
{
    parameter_value_t value = {0};
    const uint8_t coolant_data[1] = {0x5AU};

    parameter_manager_init();
    parameter_manager_record_timeout(0x05U, 100U);
    CHECK(parameter_manager_get_latest_value(0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_TIMEOUT);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x05U, coolant_data,
        sizeof(coolant_data), 200U, &value) == ESP_OK);
    CHECK(parameter_manager_get_latest_value(0x05U, &value));
    CHECK(value.validity == PARAM_VALIDITY_VALID);
    CHECK(value.value == 50.0f);
    return true;
}

static bool test_obd_negative_response_and_missing_response_timeout(void)
{
    static const uint8_t mode01_negative[] = {0x7FU, 0x01U, 0x11U};
    static const uint8_t unrelated_negative[] = {0x7FU, 0x22U, 0x31U};
    obd_pid_status_t status = {0};

    CHECK(obd_client_test_process_response(0x0CU, mode01_negative,
        sizeof(mode01_negative)));
    CHECK(obd_client_get_pid_status(0x0CU, &status));
    CHECK(status.last_error == OBD_PID_ERROR_NEGATIVE_RESPONSE);
    CHECK(status.error_count == 1U);

    CHECK(!obd_client_test_process_response(0x0CU, unrelated_negative,
        sizeof(unrelated_negative)));
    CHECK(!obd_client_get_pid_status(0x0CU, &status));

    CHECK(!obd_client_test_expire_request(0x0CU, 199999LL));
    CHECK(obd_client_test_expire_request(0x0CU, 200000LL));
    CHECK(obd_client_get_pid_status(0x0CU, &status));
    CHECK(status.last_error == OBD_PID_ERROR_TIMEOUT);
    CHECK(status.error_count == 1U);
    return true;
}

static bool test_extended_standard_pid_decoders(void)
{
    parameter_value_t value = {0};
    const uint8_t fuel_pressure[] = {16U};
    const uint8_t absolute_load[] = {0x01U, 0x00U};
    const uint8_t fuel_rate[] = {0x01U, 0x90U};
    const uint8_t turbo_rpm[] = {0x01U, 0x90U};
    const uint8_t evap_pressure[] = {0x01U, 0x90U};
    const uint8_t driver_torque[] = {0x80U};
    const uint8_t odometer[] = {0U, 0U, 0x27U, 0x10U};

    parameter_manager_init();
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x0AU, fuel_pressure,
        sizeof(fuel_pressure), 100U, &value) == ESP_OK);
    CHECK(value.value == 48.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x43U, absolute_load,
        sizeof(absolute_load), 200U, &value) == ESP_OK);
    CHECK(value.value > 100.3f && value.value < 100.5f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x5EU, fuel_rate,
        sizeof(fuel_rate), 300U, &value) == ESP_OK);
    CHECK(value.value == 20.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x74U, turbo_rpm,
        sizeof(turbo_rpm), 350U, &value) == ESP_OK);
    CHECK(value.value == 100.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x53U, evap_pressure,
        sizeof(evap_pressure), 375U, &value) == ESP_OK);
    CHECK(value.value == 2.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x53U, evap_pressure,
        1U, 380U, &value) == ESP_ERR_INVALID_SIZE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xA1U, driver_torque,
        sizeof(driver_torque), 390U, &value) == ESP_OK);
    CHECK(value.value == 3.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xA6U, odometer,
        sizeof(odometer), 400U, &value) == ESP_OK);
    CHECK(value.value == 1000.0f);
    CHECK(parameter_manager_get_latest_value(0xA6U, &value));
    CHECK(value.validity == PARAM_VALIDITY_VALID && value.value == 1000.0f);
    return true;
}

static bool test_added_competitor_pid_decoders(void)
{
    parameter_value_t value = {0};
    const uint8_t lambda_voltage_type[4] = {0x80U, 0x00U, 0x40U, 0x00U};
    const uint8_t lambda_current_type[4] = {0x40U, 0x00U, 0x80U, 0x00U};
    const uint8_t rail[11] = {0x03U, 0x13U, 0x88U, 0x0FU, 0xA0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const uint8_t boost[10] = {0x03U, 0x10U, 0x00U, 0x0FU, 0xA0U, 0U, 0U, 0U, 0U, 0U};
    const uint8_t boost_cmd_only[10] = {0x01U, 0x10U, 0x00U, 0U, 0U, 0U, 0U, 0U, 0U, 0U};
    const uint8_t egt[9] = {0x05U, 0x04U, 0xD2U, 0x00U, 0x00U, 0x07U, 0xD0U, 0U, 0U};
    const uint8_t egt_none[9] = {0U};
    const uint8_t gear_ratio[4] = {0x02U, 0U, 0x0DU, 0xACU};
    const uint8_t gear_unsupported[4] = {0U, 0U, 0x0DU, 0xACU};
    const uint8_t cact[5] = {0x05U, 80U, 250U, 100U, 255U};
    const uint8_t cact_none[5] = {0U, 80U, 90U, 100U, 110U};
    const uint8_t manifold[] = {120U};

    parameter_manager_init();
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x24U, lambda_voltage_type,
        sizeof(lambda_voltage_type), 100U, &value) == ESP_OK);
    CHECK(value.value == 1.0f && value.secondary_valid && value.secondary_value == 2.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x3BU, lambda_current_type,
        sizeof(lambda_current_type), 200U, &value) == ESP_OK);
    CHECK(value.value == 0.5f && value.secondary_valid && value.secondary_value == 0.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x6DU, rail, sizeof(rail),
        300U, &value) == ESP_OK);
    CHECK(value.value == 40000.0f && value.secondary_valid && value.secondary_value == 50000.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x6DU, rail, 10U, 301U, &value) ==
          ESP_ERR_INVALID_SIZE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x70U, boost, sizeof(boost),
        400U, &value) == ESP_OK);
    CHECK(value.value == 125.0f && value.secondary_valid && value.secondary_value == 128.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x70U, boost_cmd_only,
        sizeof(boost_cmd_only), 410U, &value) == ESP_OK);
    CHECK(value.value == 128.0f && !value.secondary_valid);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x78U, egt, sizeof(egt),
        500U, &value) == ESP_OK);
    CHECK(value.value > 159.9f && value.value < 160.1f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x79U, egt_none, sizeof(egt_none),
        600U, &value) == ESP_ERR_INVALID_RESPONSE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x77U, cact, sizeof(cact),
        610U, &value) == ESP_OK && value.value == 60.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x77U, cact_none, sizeof(cact_none),
        620U, &value) == ESP_ERR_INVALID_RESPONSE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x77U, cact, 4U,
        630U, &value) == ESP_ERR_INVALID_SIZE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x84U, manifold, sizeof(manifold),
        640U, &value) == ESP_OK && value.value == 80.0f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xA4U, gear_ratio, sizeof(gear_ratio),
        700U, &value) == ESP_OK);
    CHECK(value.value > 3.499f && value.value < 3.501f);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xA4U, gear_unsupported,
        sizeof(gear_unsupported), 710U, &value) == ESP_ERR_INVALID_RESPONSE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0xA4U, gear_ratio, 3U,
        720U, &value) == ESP_ERR_INVALID_SIZE);
    const uint8_t removed_pids[] = {0x1FU, 0x31U, 0x4AU, 0x4DU, 0x4EU};
    for (size_t i = 0U; i < sizeof(removed_pids); ++i) {
        CHECK(parameter_manager_decode_obd(0x7E8U, false, removed_pids[i], gear_ratio,
            sizeof(gear_ratio), 730U, &value) == ESP_ERR_NOT_SUPPORTED);
    }
    return true;
}

static bool test_exhaust_pressure_pid_73(void)
{
    parameter_manager_init();
    parameter_value_t value = {0};
    uint8_t data[] = {0x03U, 0x27U, 0x10U, 0x4EU, 0x20U};
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, sizeof(data),
                                       1U, &value) == ESP_OK);
    CHECK(value.value == 100.0f && value.secondary_valid && value.secondary_value == 200.0f);
    data[0] = 0x01U;
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, sizeof(data),
                                       2U, &value) == ESP_OK);
    CHECK(value.value == 100.0f && !value.secondary_valid);
    data[0] = 0x02U;
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, sizeof(data),
                                       3U, &value) == ESP_OK);
    CHECK(value.value == 200.0f && !value.secondary_valid);
    data[0] = 0x04U;
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, sizeof(data),
                                       4U, &value) == ESP_ERR_INVALID_RESPONSE);
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, 4U,
                                       5U, &value) == ESP_ERR_INVALID_SIZE);
    data[0] = 0x01U;
    data[1] = 0xFFU;
    data[2] = 0xFFU;
    CHECK(parameter_manager_decode_obd(0x7E8U, false, 0x73U, data, sizeof(data),
                                       6U, &value) == ESP_OK);
    CHECK(value.value > 655.34f && value.value < 655.36f);
    return true;
}

static bool test_ecu_simulator_supported_pid_set(void)
{
    static const uint8_t simulator_pids[] = {
        0x04U, 0x05U, 0x0BU, 0x0CU, 0x0DU, 0x0FU, 0x11U,
    };
    static const uint8_t samples[][2] = {
        {0x80U, 0U}, {0x82U, 0U}, {0x22U, 0U}, {0x1CU, 0xC0U},
        {0x29U, 0U}, {0x4BU, 0U}, {0x11U, 0U},
    };
    static const uint8_t lengths[] = {1U, 1U, 1U, 2U, 1U, 1U, 1U};
    uint8_t bitmap[4] = {0U};

    for (size_t i = 0; i < sizeof(simulator_pids); ++i) {
        const uint8_t bit = (uint8_t)(simulator_pids[i] - 1U);
        bitmap[bit / 8U] |= (uint8_t)(0x80U >> (bit % 8U));
    }

    parameter_manager_init();
    CHECK(parameter_manager_record_supported_page(0x7E8U, false, 0x00U,
                                                   bitmap) == ESP_OK);
    for (size_t i = 0; i < sizeof(simulator_pids); ++i) {
        parameter_value_t value = {0};
        CHECK(parameter_manager_pid_supported(0x7E8U, false, simulator_pids[i]));
        CHECK(parameter_manager_decode_obd(0x7E8U, false, simulator_pids[i],
            samples[i], lengths[i], (int64_t)i + 1, &value) == ESP_OK);
        CHECK(value.validity == PARAM_VALIDITY_VALID);
    }
    return true;
}

static bool test_pid_scheduler_fairness(void)
{
    const parameter_descriptor_t catalog[] = {
        {0x0CU, "RPM", "rpm", 2U, PARAM_DECODER_RPM_AB_DIV_4,
         0.0f, 16000.0f, 100U, 0U},
        {0x0DU, "Speed", "km/h", 1U, PARAM_DECODER_SPEED_KMH,
         0.0f, 255.0f, 100U, 1U},
        {0x05U, "Coolant", "C", 1U, PARAM_DECODER_COOLANT_A_MINUS_40,
         -40.0f, 215.0f, 1000U, 3U},
        {0x04U, "Load", "%", 1U, PARAM_DECODER_PERCENT_A,
         0.0f, 100.0f, 500U, 2U},
    };
    static bool supported[256];
    static bool prioritized[256];
    static int64_t due[256];
    static uint32_t interval_ms[256];
    memset(supported, 0, sizeof(supported));
    memset(prioritized, 0, sizeof(prioritized));
    memset(due, 0, sizeof(due));
    memset(interval_ms, 0, sizeof(interval_ms));
    supported[0x0CU] = supported[0x0DU] = supported[0x05U] = supported[0x04U] = true;
    prioritized[0x0CU] = prioritized[0x0DU] =
        prioritized[0x05U] = prioritized[0x04U] = true;
    interval_ms[0x0CU] = interval_ms[0x0DU] = 100U;
    interval_ms[0x05U] = 1000U;
    interval_ms[0x04U] = 500U;
    int64_t now_us = 0;
    bool saw_coolant = false;
    bool saw_load = false;

    for (unsigned request = 0; request < 24U; ++request) {
        const uint8_t pid = pid_scheduler_select(catalog,
            sizeof(catalog) / sizeof(catalog[0]), supported, due,
            interval_ms, prioritized, now_us);
        CHECK(pid != 0xFFU);
        if (pid == 0x05U) saw_coolant = true;
        if (pid == 0x04U) saw_load = true;
        for (size_t i = 0; i < sizeof(catalog) / sizeof(catalog[0]); ++i) {
            if (catalog[i].pid == pid) {
                due[pid] = now_us + (int64_t)interval_ms[pid] * 1000LL;
                break;
            }
        }
        now_us += 50000LL;
    }
    CHECK(saw_coolant);
    CHECK(saw_load);
    return true;
}

static bool test_pid_scheduler_priority_and_lateness(void)
{
    const parameter_descriptor_t catalog[] = {
        {0x0CU, "RPM", "rpm", 2U, PARAM_DECODER_RPM_AB_DIV_4,
         0.0f, 16000.0f, 100U, 0U},
        {0x05U, "Coolant", "C", 1U, PARAM_DECODER_COOLANT_A_MINUS_40,
         -40.0f, 215.0f, 1000U, 3U},
        {0x04U, "Load", "%", 1U, PARAM_DECODER_PERCENT_A,
         0.0f, 100.0f, 500U, 2U},
    };
    bool supported[256] = {false};
    bool prioritized[256] = {false};
    int64_t due[256] = {0};
    uint32_t interval_ms[256] = {0};
    supported[0x0CU] = supported[0x05U] = supported[0x04U] = true;
    interval_ms[0x0CU] = 100U;
    interval_ms[0x05U] = 1000U;
    interval_ms[0x04U] = 500U;

    due[0x0CU] = 1000000LL;
    due[0x05U] = 900000LL;
    due[0x04U] = 800000LL;
    prioritized[0x0CU] = true;
    CHECK(pid_scheduler_select(catalog, 3U, supported, due,
                               interval_ms, prioritized, 1100000LL) == 0x0CU);

    prioritized[0x0CU] = false;
    prioritized[0x05U] = true;
    due[0x05U] = 100000LL;
    CHECK(pid_scheduler_select(catalog, 3U, supported, due,
                               interval_ms, prioritized, 1100000LL) == 0x05U);
    due[0x05U] = 200000LL;
    CHECK(pid_scheduler_select(catalog, 3U, supported, due,
                               interval_ms, prioritized, 1100000LL) == 0x05U);

    prioritized[0x05U] = false;
    due[0x0CU] = 1100000LL;
    due[0x05U] = 900000LL;
    due[0x04U] = 600000LL;
    CHECK(pid_scheduler_select(catalog, 3U, supported, due,
                               interval_ms, prioritized, 1100000LL) == 0x04U);
    due[0x0CU] = 1000000LL;
    due[0x05U] = 100000LL;
    due[0x04U] = 600000LL;
    CHECK(pid_scheduler_select(catalog, 3U, supported, due,
                               interval_ms, prioritized, 1100000LL) == 0x0CU);
    return true;
}

static bool test_vehicle_ui_focus_keys(void)
{
    const uds_did_descriptor_t did = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x000CU,
    };
    const uint32_t pid_key = vehicle_ui_pid_focus_key(0x0CU);
    CHECK(pid_key == 0xF100000CU);
    CHECK(vehicle_ui_focus_key_is_pid(pid_key));
    CHECK(vehicle_ui_focus_key_to_pid(pid_key) == 0x0CU);
    CHECK(pid_key != did_poll_key(&did));

    vehicle_ui_focus_t focus = {
        .active = true,
        .metric_count = 5U,
        .metric_keys = {
            vehicle_ui_pid_focus_key(0x0CU),
            did_poll_key(&(uds_did_descriptor_t) {
                .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x11BDU,
            }),
            vehicle_ui_pid_focus_key(0x05U),
            did_poll_key(&(uds_did_descriptor_t) {
                .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1065U,
            }),
            vehicle_ui_pid_focus_key(0x42U),
        },
        .auxiliary_count = 1U,
        .auxiliary_keys = {
            vehicle_ui_pid_focus_key(0x5CU),
        },
    };
    CHECK(focus.metric_count == VEHICLE_UI_FOCUS_MAX_METRICS);
    CHECK(focus.auxiliary_count == 1U);
    for (size_t i = 0U; i < focus.auxiliary_count; ++i) {
        for (size_t j = 0U; j < focus.metric_count; ++j) {
            CHECK(focus.auxiliary_keys[i] != focus.metric_keys[j]);
        }
    }
    return true;
}

static bool test_pid_schedule_with_observed_vehicle_set(void)
{
    const uint8_t pids[] = {0x04U, 0x05U, 0x06U, 0x07U, 0x0BU, 0x0CU,
                            0x0DU, 0x0EU, 0x0FU, 0x11U, 0x21U, 0x2FU,
                            0x42U, 0x49U, 0x5CU};
    static bool supported[256];
    static bool prioritized[256];
    static int64_t due[256];
    static int64_t last[256];
    static uint32_t intervals[256];
    static unsigned seen[256];
    memset(supported, 0, sizeof(supported));
    memset(prioritized, 0, sizeof(prioritized));
    memset(due, 0, sizeof(due));
    memset(last, 0, sizeof(last));
    memset(intervals, 0, sizeof(intervals));
    memset(seen, 0, sizeof(seen));
    size_t count = 0U;
    const parameter_descriptor_t *catalog = parameter_manager_catalog(&count);
    for (size_t i = 0U; i < sizeof(pids); ++i) supported[pids[i]] = true;
    const uint8_t page_and_header[] = {0x04U, 0x05U, 0x0CU, 0x0DU, 0x42U, 0x5CU};
    for (size_t i = 0U; i < sizeof(page_and_header); ++i) {
        prioritized[page_and_header[i]] = true;
    }
    for (size_t i = 0U; i < count; ++i) {
        intervals[catalog[i].pid] = catalog[i].update_period_ms;
    }
    for (size_t i = 0U; i < sizeof(pids); ++i) {
        if (!prioritized[pids[i]]) supported[pids[i]] = false;
    }
    for (int64_t now = 100000LL; now < 70000000LL; now += 100000LL) {
        const uint8_t pid = pid_scheduler_select(catalog, count, supported, due,
                                                  intervals, prioritized, now);
        if (pid == 0xFFU) continue;
        size_t index = 0U;
        while (index < count && catalog[index].pid != pid) ++index;
        CHECK(index < count);
        if (seen[pid] != 0U) {
            CHECK(now - last[pid] < parameter_stale_after_us(intervals[pid]));
        }
        last[pid] = now;
        ++seen[pid];
        due[pid] = now + (int64_t)intervals[pid] * 1000LL;
    }
    for (size_t i = 0U; i < sizeof(page_and_header); ++i) {
        CHECK(seen[page_and_header[i]] >= 2U);
    }
    for (size_t i = 0U; i < sizeof(pids); ++i) {
        if (!prioritized[pids[i]]) CHECK(seen[pids[i]] == 0U);
    }
    return true;
}

static bool test_can_discovery_candidate_order_and_frame_evidence(void)
{
    can_discovery_t discovery;
    const can_bus_config_t initial = {CAN_BITRATE_500_KBPS, false};
    can_discovery_init(&discovery, &initial);

    const can_bus_config_t expected[] = {
        {CAN_BITRATE_500_KBPS, false},
        {CAN_BITRATE_500_KBPS, true},
        {CAN_BITRATE_250_KBPS, false},
        {CAN_BITRATE_250_KBPS, true},
    };
    for (size_t i = 0; i < CAN_DISCOVERY_CANDIDATE_COUNT; ++i) {
        const can_bus_config_t *candidate = can_discovery_candidate(&discovery);
        CHECK(candidate != NULL);
        CHECK(candidate->bitrate == expected[i].bitrate);
        CHECK(candidate->extended_ids == expected[i].extended_ids);

        const can_frame_t wrong_format = {
            .id = candidate->extended_ids ? 0x7E8U : 0x18DAF110U,
            .dlc = 8U, .extended = !candidate->extended_ids, .rtr = false,
        };
        (void)can_discovery_observe(&discovery, &wrong_format);
        CHECK(!can_discovery_has_evidence(&discovery));
        const can_frame_t valid = {
            .id = candidate->extended_ids ? 0x18DAF110U : 0x7E8U,
            .dlc = 8U, .extended = candidate->extended_ids, .rtr = false,
        };
        CHECK(can_discovery_observe(&discovery, &valid));
        CHECK(can_discovery_observe(&discovery, &valid));
        CHECK(!can_discovery_has_evidence(&discovery));
        CHECK(can_discovery_observe(&discovery, &valid));
        CHECK(can_discovery_has_evidence(&discovery));
        can_discovery_reject_candidate(&discovery);
    }
    CHECK(can_discovery_candidate(&discovery) == NULL);
    return true;
}

static bool test_can_discovery_bitrate_evidence_ignores_id_width(void)
{
    can_discovery_t discovery;
    const can_bus_config_t initial = {CAN_BITRATE_500_KBPS, false};
    const can_frame_t gateway = {
        .id = 0x17F00010U, .dlc = 8U, .extended = true, .rtr = false,
    };
    const can_frame_t standard_response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
    };
    const can_frame_t extended_response = {
        .id = 0x18DAF110U, .dlc = 8U, .extended = true, .rtr = false,
    };
    const uint8_t valid_bitmap[] = {0x41U, 0x00U, 0xBEU, 0x1FU, 0xA8U, 0x13U};

    can_discovery_init(&discovery, &initial);
    const can_bus_config_t *candidate = can_discovery_candidate(&discovery);
    CHECK(candidate != NULL && !candidate->extended_ids);
    /* Only 29-bit gateway traffic is visible, as on VAG OBD pins. */
    CHECK(can_discovery_observe(&discovery, &gateway));
    CHECK(can_discovery_observe(&discovery, &gateway));
    CHECK(!can_discovery_has_evidence(&discovery));
    CHECK(can_discovery_observe(&discovery, &gateway));
    CHECK(can_discovery_has_evidence(&discovery));
    CHECK(!can_discovery_candidate(&discovery)->extended_ids);
    CHECK(can_discovery_begin_verification(&discovery) == ESP_OK);
    /* Gateway frame width does not select the OBD response format. */
    CHECK(!can_discovery_confirm(&discovery, &extended_response, valid_bitmap,
                                 sizeof(valid_bitmap)));
    CHECK(can_discovery_confirm(&discovery, &standard_response, valid_bitmap,
                                sizeof(valid_bitmap)));
    return true;
}

static bool test_can_discovery_keeps_configured_width_and_same_bitrate_fallback(void)
{
    const can_frame_t frames[] = {
        {.id = 0x123U, .dlc = 8U, .extended = false},
        {.id = 0x17F00010U, .dlc = 8U, .extended = true},
    };
    for (unsigned configured = 0U; configured < 2U; ++configured) {
        can_discovery_t discovery;
        const can_bus_config_t initial = {CAN_BITRATE_500_KBPS, configured != 0U};
        const can_frame_t *observed = &frames[configured == 0U ? 1U : 0U];
        can_discovery_init(&discovery, &initial);
        for (unsigned i = 0U; i < CAN_DISCOVERY_MIN_VALID_FRAMES; ++i) {
            CHECK(can_discovery_observe(&discovery, observed));
        }
        const can_bus_config_t *candidate = can_discovery_candidate(&discovery);
        CHECK(candidate != NULL);
        CHECK(candidate->bitrate == initial.bitrate);
        CHECK(candidate->extended_ids == initial.extended_ids);
        CHECK(can_discovery_begin_verification(&discovery) == ESP_OK);
        can_discovery_reject_candidate(&discovery);
        const can_bus_config_t *fallback_candidate = can_discovery_candidate(&discovery);
        CHECK(fallback_candidate != NULL);
        CHECK(fallback_candidate->bitrate == initial.bitrate);
        CHECK(fallback_candidate->extended_ids != initial.extended_ids);
    }
    return true;
}

static bool test_can_discovery_requires_valid_bitmap_response(void)
{
    can_discovery_t discovery;
    const can_bus_config_t initial = {CAN_BITRATE_500_KBPS, false};
    const can_frame_t observed = {
        .id = 0x123U, .dlc = 8U, .extended = false, .rtr = false,
    };
    const uint8_t valid_bitmap[] = {0x41U, 0x00U, 0x08U, 0x10U, 0x00U, 0x00U};
    const uint8_t negative_response[] = {0x7FU, 0x01U, 0x11U, 0x00U, 0x00U, 0x00U};
    can_frame_t response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
    };

    can_discovery_init(&discovery, &initial);
    for (unsigned i = 0; i < CAN_DISCOVERY_MIN_VALID_FRAMES; ++i) {
        CHECK(can_discovery_observe(&discovery, &observed));
    }
    CHECK(can_discovery_begin_verification(&discovery) == ESP_OK);
    CHECK(!can_discovery_confirm(&discovery, &response, negative_response,
                                 sizeof(negative_response)));
    CHECK(!can_discovery_confirm(&discovery, &response, valid_bitmap, 5U));
    response.id = 0x123U;
    CHECK(!can_discovery_confirm(&discovery, &response, valid_bitmap,
                                 sizeof(valid_bitmap)));
    response.id = 0x7E9U;
    CHECK(can_discovery_confirm(&discovery, &response, valid_bitmap,
                                sizeof(valid_bitmap)));
    CHECK(discovery.phase == CAN_DISCOVERY_LOCKED);
    return true;
}

static bool test_can_discovery_requires_repeated_same_frame_shape(void)
{
    can_discovery_t discovery;
    const can_bus_config_t initial = {CAN_BITRATE_500_KBPS, false};
    const can_frame_t frames[] = {
        {.id = 0x100U, .dlc = 8U, .extended = false, .rtr = false},
        {.id = 0x101U, .dlc = 8U, .extended = false, .rtr = false},
        {.id = 0x100U, .dlc = 7U, .extended = false, .rtr = false},
        {.id = 0x100U, .dlc = 8U, .extended = false, .rtr = false},
        {.id = 0x100U, .dlc = 8U, .extended = false, .rtr = false},
    };
    can_discovery_init(&discovery, &initial);
    for (size_t i = 0U; i < 3U; ++i) {
        CHECK(can_discovery_observe(&discovery, &frames[i]));
        CHECK(!can_discovery_has_evidence(&discovery));
    }
    CHECK(can_discovery_observe(&discovery, &frames[3]));
    CHECK(!can_discovery_has_evidence(&discovery));
    CHECK(can_discovery_observe(&discovery, &frames[4]));
    CHECK(can_discovery_has_evidence(&discovery));
    return true;
}

static bool test_can_discovery_extended_response_and_retry(void)
{
    can_discovery_t discovery;
    const can_bus_config_t initial = {CAN_BITRATE_250_KBPS, true};
    const can_frame_t observed = {
        .id = 0x18DAF110U, .dlc = 8U, .extended = true, .rtr = false,
    };
    const uint8_t valid_bitmap[] = {0x41U, 0x00U, 0x08U, 0x10U, 0x00U, 0x00U};
    const uint8_t no_payload[] = {0U};
    can_frame_t response = {
        .id = 0x18DAF1A3U, .dlc = 8U, .extended = true, .rtr = false,
    };

    can_discovery_init(&discovery, &initial);
    for (unsigned i = 0; i < CAN_DISCOVERY_MIN_VALID_FRAMES; ++i) {
        CHECK(can_discovery_observe(&discovery, &observed));
    }
    CHECK(can_discovery_begin_verification(&discovery) == ESP_OK);
    CHECK(!can_discovery_confirm(&discovery, &response, no_payload,
                                 sizeof(no_payload)));
    CHECK(can_discovery_confirm(&discovery, &response, valid_bitmap,
                                sizeof(valid_bitmap)));

    can_discovery_init(&discovery, &initial);
    for (size_t i = 0; i < CAN_DISCOVERY_CANDIDATE_COUNT; ++i) {
        CHECK(can_discovery_candidate(&discovery) != NULL);
        can_discovery_reject_candidate(&discovery);
    }
    CHECK(discovery.phase == CAN_DISCOVERY_EXHAUSTED);
    can_discovery_restart(&discovery);
    CHECK(discovery.phase == CAN_DISCOVERY_LISTENING);
    CHECK(can_discovery_candidate(&discovery) != NULL);
    return true;
}

static bool test_uds_read_did_round_trip(void)
{
    fake_can_t fake = {0};
    static uds_client_t client;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x06U, 0x62U, 0xF1U, 0x90U, 0x01U, 0x02U, 0x03U, 0U},
    };
    static uds_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(uds_client_init(&client, &config, capture_frame, &fake) == ESP_OK);
    CHECK(uds_client_read_did(&client, 0xF190U, 100U) == ESP_OK);
    CHECK(fake.last_frame.data[0] == 0x03U);
    CHECK(fake.last_frame.data[1] == 0x22U);
    CHECK(fake.last_frame.data[2] == 0xF1U);
    CHECK(fake.last_frame.data[3] == 0x90U);
    CHECK(uds_client_on_frame(&client, &response, 200U, &event) ==
          UDS_EVENT_RESPONSE);
    CHECK(event.service == 0x22U);
    CHECK(event.did == 0xF190U);
    CHECK(event.data_length == 3U);
    CHECK(event.data[0] == 1U && event.data[1] == 2U && event.data[2] == 3U);
    CHECK(!uds_client_transaction_active(&client));
    return true;
}

static bool test_mode09_vin_multiframe(void)
{
    fake_can_t fake = {0};
    static uds_client_t client;
    static uds_event_t event;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t first = {
        .id = 0x7E8U, .dlc = 8U,
        .data = {0x10U, 0x14U, 0x49U, 0x02U, 0x01U, 'W', 'V', 'W'},
    };
    const can_frame_t next = {
        .id = 0x7E8U, .dlc = 8U,
        .data = {0x21U, 'Z', 'Z', 'Z', '1', 'J', 'Z', 'X'},
    };
    const can_frame_t last = {
        .id = 0x7E8U, .dlc = 8U,
        .data = {0x22U, 'W', '0', '0', '0', '0', '0', '1'},
    };
    CHECK(uds_client_init(&client, &config, capture_frame, &fake) == ESP_OK);
    CHECK(uds_client_read_obd_vehicle_info(&client, 0x02U, 100U) == ESP_OK);
    CHECK(fake.last_frame.data[0] == 0x02U && fake.last_frame.data[1] == 0x09U &&
          fake.last_frame.data[2] == 0x02U);
    CHECK(uds_client_on_frame(&client, &first, 200U, &event) == UDS_EVENT_NONE);
    CHECK(fake.last_frame.data[0] == 0x30U);
    CHECK(uds_client_on_frame(&client, &next, 300U, &event) == UDS_EVENT_NONE);
    CHECK(uds_client_on_frame(&client, &last, 400U, &event) == UDS_EVENT_RESPONSE);
    CHECK(event.service == 0x09U && event.did == 0x02U && event.data_length == 18U);
    CHECK(event.data[0] == 0x01U && memcmp(&event.data[1], "WVWZZZ1JZXW000001", 17U) == 0);
    CHECK(!uds_client_transaction_active(&client));
    return true;
}

static bool test_uds_ignores_unrelated_positive_response(void)
{
    fake_can_t fake = {0};
    static uds_client_t client;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t obd_response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x04U, 0x41U, 0x0CU, 0x1FU, 0U, 0U, 0U, 0U},
    };
    const can_frame_t uds_response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x04U, 0x62U, 0xF1U, 0x90U, 0U, 0U, 0U, 0U},
    };
    static uds_event_t event;

    CHECK(uds_client_init(&client, &config, capture_frame, &fake) == ESP_OK);
    CHECK(uds_client_read_did(&client, 0xF190U, 100U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &obd_response, 200U, &event) ==
          UDS_EVENT_NONE);
    CHECK(uds_client_transaction_active(&client));
    CHECK(uds_client_on_frame(&client, &uds_response, 300U, &event) ==
          UDS_EVENT_RESPONSE);
    CHECK(event.did == 0xF190U);
    CHECK(!uds_client_transaction_active(&client));
    return true;
}

static bool test_uds_extended_session_and_pending_timeout(void)
{
    fake_can_t fake = {0};
    static uds_client_t client;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t session_response = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x02U, 0x50U, 0x03U, 0U, 0U, 0U, 0U, 0U},
    };
    const can_frame_t response_pending = {
        .id = 0x7E8U, .dlc = 8U, .extended = false, .rtr = false,
        .data = {0x03U, 0x7FU, 0x22U, 0x78U, 0U, 0U, 0U, 0U},
    };
    static uds_event_t event;

    memset(&event, 0, sizeof(event));
    CHECK(uds_client_init(&client, &config, capture_frame, &fake) == ESP_OK);
    CHECK(uds_client_start_extended_session(&client, 100U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &session_response, 200U, &event) ==
          UDS_EVENT_RESPONSE);
    CHECK(client.session == UDS_SESSION_EXTENDED);
    CHECK(uds_client_read_did(&client, 0x1234U, 300U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &response_pending, 400U, &event) ==
          UDS_EVENT_RESPONSE_PENDING);
    CHECK(uds_client_transaction_active(&client));
    CHECK(uds_client_tick(&client, 5000399U, &event) == UDS_EVENT_NONE);
    CHECK(uds_client_tick(&client, 5000400U, &event) == UDS_EVENT_ERROR);
    CHECK(event.error == UDS_ERROR_TIMEOUT);
    return true;
}

static bool test_uds_clears_transport_after_error_and_timeout(void)
{
    fake_can_t fake = {0};
    static uds_client_t client;
    static uds_event_t event;
    const isotp_config_t config = standard_isotp_config();
    const can_frame_t first = {
        .id = 0x7E8U, .dlc = 8U,
        .data = {0x10U, 0x0AU, 0x62U, 0x12U, 0x34U, 1U, 2U, 3U},
    };
    const can_frame_t short_cf = {
        .id = 0x7E8U, .dlc = 1U, .data = {0x21U},
    };
    const can_frame_t response = {
        .id = 0x7E8U, .dlc = 8U,
        .data = {0x04U, 0x62U, 0x12U, 0x34U, 42U},
    };

    CHECK(uds_client_init(&client, &config, capture_frame, &fake) == ESP_OK);
    CHECK(uds_client_read_did(&client, 0x1234U, 0U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &first, 1U, &event) == UDS_EVENT_NONE);
    CHECK(client.transport.rx_active);
    CHECK(uds_client_on_frame(&client, &short_cf, 2U, &event) == UDS_EVENT_ERROR);
    CHECK(!client.transport.rx_active && !uds_client_transaction_active(&client));
    CHECK(uds_client_read_did(&client, 0x1234U, 3U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &response, 4U, &event) == UDS_EVENT_RESPONSE);
    CHECK(event.data_length == 1U && event.data[0] == 42U);

    CHECK(uds_client_read_did(&client, 0x1234U, 10U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &first, 11U, &event) == UDS_EVENT_NONE);
    CHECK(uds_client_tick(&client, 1000010U, &event) == UDS_EVENT_ERROR);
    CHECK(!client.transport.rx_active && !uds_client_transaction_active(&client));
    CHECK(uds_client_read_did(&client, 0x1234U, 1000011U) == ESP_OK);
    CHECK(uds_client_on_frame(&client, &first, 1000012U, &event) == UDS_EVENT_NONE);
    uds_client_abort(&client);
    CHECK(!client.transport.rx_active && !uds_client_transaction_active(&client));
    return true;
}

static bool test_did_profile_pool_and_nrc_pruning(void)
{
    const uint16_t excluded[] = {
        0x1221U, 0x16EEU, 0x104BU,
        0x1131U, 0x11D0U, 0x13FCU, 0x1164U, 0x13FDU, 0xF41FU, 0x147DU,
        0x16ECU, 0x16EDU, 0x14CCU, 0x14D1U, 0x163BU, 0x167DU,
        0x10E6U, 0x10E5U, 0x15B7U, 0x11C9U, 0x1169U, 0x11FFU,
        0x1200U, 0x1201U, 0x1202U, 0x39FFU, 0x1B04U, 0x11B9U,
        0x1175U, 0x11B8U, 0xF446U, 0x13F6U, 0x181AU, 0x11E0U,
        0xF442U, 0x1356U, 0x1063U, 0x0010U, 0x582EU, 0xF405U,
    };
    for (size_t i = 0U; i < sizeof(excluded) / sizeof(excluded[0]); ++i) {
        CHECK(uds_did_catalog_is_excluded(excluded[i]));
        CHECK(!uds_did_catalog_is_query_allowed(excluded[i], DIAG_ECU_ROLE_ENGINE,
                                                NULL, false, true, true));
    }
    for (uint16_t did = 0x10D0U; did <= 0x10DFU; ++did) {
        CHECK(uds_did_catalog_is_excluded(did));
    }
    CHECK(!uds_did_catalog_is_excluded(0x10CFU));
    CHECK(uds_did_catalog_is_excluded(0x10E0U));
    CHECK(!uds_did_catalog_is_excluded(0x10E2U));
    CHECK(uds_did_catalog_find(0x0010U, DIAG_ECU_ROLE_ENGINE) == NULL);
    CHECK(uds_did_catalog_find(0x582EU, DIAG_ECU_ROLE_ENGINE) == NULL);
    CHECK(!uds_did_catalog_is_valid(0xF405U, DIAG_ECU_ROLE_ENGINE));
    CHECK(did_profile_brand_from_vin("WVWZZZAAZ") == DID_BRAND_VW);
    CHECK(did_profile_brand_from_vin("VSSZZZ") == DID_BRAND_SEAT);
    CHECK(did_profile_brand_from_vin("WBA12345") == DID_BRAND_BMW);
    CHECK(did_profile_brand_from_vin("XXX") == DID_BRAND_UNKNOWN);
    CHECK(did_profile_fuel_from_pid(0x01U) == DID_FUEL_GASOLINE);
    CHECK(did_profile_fuel_from_pid(0x09U) == DID_FUEL_GASOLINE);
    CHECK(did_profile_fuel_from_pid(0x11U) == DID_FUEL_GASOLINE);
    CHECK(did_profile_fuel_from_pid(0x04U) == DID_FUEL_DIESEL);
    CHECK(did_profile_fuel_from_pid(0x13U) == DID_FUEL_DIESEL);
    CHECK(did_profile_fuel_from_pid(0x17U) == DID_FUEL_DIESEL);
    CHECK(did_profile_fuel_from_pid(0x10U) == DID_FUEL_UNKNOWN);
    CHECK(strcmp(did_profile_fuel_code_name(0x17U), "Bifuel diesel") == 0);
    CHECK(strcmp(did_profile_fuel_code_name(0xFFU), "Reserved/unknown") == 0);

    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    CHECK(did_profile_pool_for_fuel(DID_BRAND_BMW, NULL, DID_FUEL_GASOLINE, pool) == 1U);
    CHECK(strcmp(pool[0], "bmw-n63-dme") == 0);
    CHECK(did_profile_pool_for_fuel(DID_BRAND_BMW, NULL, DID_FUEL_DIESEL, pool) == 1U);
    CHECK(strcmp(pool[0], "bmw-n47-dde7") == 0);
    CHECK(did_profile_pool_for_fuel(DID_BRAND_BMW, NULL, DID_FUEL_UNKNOWN, pool) == 2U);
    CHECK(did_profile_pool(DID_BRAND_BMW, NULL, pool) == 2U);
    CHECK(strcmp(pool[0], "bmw-n47-dde7") == 0);
    CHECK(did_profile_pool(DID_BRAND_BMW, "DDE7.1 N47", pool) == 2U);
    CHECK(strcmp(pool[0], "bmw-n47-dde7") == 0);
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, pool, 2U) > 0U);
    CHECK(did_poll_contains(&set, 0x582EU, 0x22U));
    CHECK(did_poll_contains(&set, 0x0406U, 0x2CU));
    CHECK(did_poll_contains(&set, 0x0500U, 0x2CU));
    const size_t audi_n = did_profile_pool(DID_BRAND_AUDI, NULL, pool);
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, pool, audi_n) > 0U);
    CHECK(did_poll_contains(&set, 0xF405U, 0x22U));
    const size_t seat_n = did_profile_pool(DID_BRAND_SEAT, NULL, pool);
    CHECK(seat_n >= 6U);
    CHECK(strcmp(pool[0], "seat-mii-engine") == 0);
    CHECK(did_profile_pool(DID_BRAND_UNKNOWN, NULL, pool) == 0U);

    const size_t count = did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, pool, seat_n);
    CHECK(count > 0U);
    for (size_t i = 0; i < set.count; ++i) {
        CHECK(set.entries[i].descriptor->service == 0x22U);
        for (size_t j = i + 1U; j < set.count; ++j) {
            CHECK(set.entries[i].descriptor->did != set.entries[j].descriptor->did ||
                  set.entries[i].descriptor->service != set.entries[j].descriptor->service);
        }
    }
    CHECK(did_poll_count(&set, DID_POLL_UNTESTED) == count);

    CHECK(count >= 3U);
    did_poll_record_negative(&set, 0U, 0x31U, 1000);
    CHECK(set.entries[0].state == DID_POLL_EXCLUDED);
    did_poll_record_negative(&set, 1U, 0x22U, 1000);
    CHECK(set.entries[1].state == DID_POLL_NOT_READY);
    did_poll_record_positive(&set, 2U, 1000);
    CHECK(set.entries[2].state == DID_POLL_SUPPORTED);
    CHECK(did_poll_next_untested(&set) == 3);
    /* excluded DIDs are never due again; not-ready/supported ones are */
    CHECK(did_poll_next_due(&set, 0) == -1);
    CHECK(did_poll_next_due(&set, 10000000) >= 1);
    CHECK(did_poll_next_due(&set, 10000000) != 0);
    did_poll_record_timeout(&set, 3U, 0);
    CHECK(set.entries[3].state == DID_POLL_EXCLUDED);
    return true;
}

static int test_did_index(const did_poll_set_t *set, uint8_t service, uint16_t did)
{
    for (size_t i = 0; i < set->count; ++i) {
        if (set->entries[i].descriptor->service == service &&
            set->entries[i].descriptor->did == did) return (int)i;
    }
    return -1;
}

static bool test_restored_injector_deviation_dids(void)
{
    const uint16_t dids[] = {0x10FFU, 0x1105U, 0x1100U, 0x1104U};
    const did_brand_t brands[] = {
        DID_BRAND_VW, DID_BRAND_AUDI, DID_BRAND_SEAT, DID_BRAND_SKODA,
    };
    const uint8_t positive[] = {0x01U, 0x2CU};
    const uint8_t negative[] = {0xFFU, 0x9CU};
    const char *profiles[DID_PROFILE_POOL_MAX] = {0};
    for (size_t i = 0U; i < sizeof(dids) / sizeof(dids[0]); ++i) {
        double value = 0.0;
        const uds_did_descriptor_t *d = uds_did_catalog_find(dids[i], DIAG_ECU_ROLE_ENGINE);
        CHECK(!uds_did_catalog_is_excluded(dids[i]) && d != NULL);
        CHECK(d->unit != NULL && strcmp(d->unit, "mg/str") == 0);
        CHECK(uds_did_catalog_is_query_allowed(dids[i], DIAG_ECU_ROLE_ENGINE,
                                               NULL, false, false, true));
        CHECK(uds_did_catalog_decode(d, positive, sizeof(positive), &value));
        CHECK(value > 2.999 && value < 3.001);
        CHECK(uds_did_catalog_decode(d, negative, sizeof(negative), &value));
        CHECK(value > -1.001 && value < -0.999);
        CHECK(!uds_did_catalog_decode(d, positive, 1U, &value));
    }
    for (size_t b = 0U; b < sizeof(brands) / sizeof(brands[0]); ++b) {
        const size_t count = did_profile_pool(brands[b], NULL, profiles);
        CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, profiles, count) > 0U);
        for (size_t i = 0U; i < sizeof(dids) / sizeof(dids[0]); ++i) {
            const int index = test_did_index(&set, 0x22U, dids[i]);
            CHECK(index >= 0);
            CHECK(set.entries[index].state == DID_POLL_UNTESTED);
            CHECK(strcmp(set.entries[index].descriptor->profile_id, "vw-touareg-engine") == 0);
            CHECK(strcmp(set.entries[index].descriptor->unit, "mg/str") == 0);
        }
    }
    return true;
}

static bool test_transmission_auto_profiles(void)
{
    const did_brand_t brands[] = {
        DID_BRAND_VW, DID_BRAND_AUDI, DID_BRAND_SEAT, DID_BRAND_SKODA, DID_BRAND_BMW,
    };
    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    for (size_t b = 0U; b < sizeof(brands) / sizeof(brands[0]); ++b) {
        const size_t transmission_profiles = did_profile_transmission_pool(brands[b], pool);
        CHECK(transmission_profiles > 0U);
        const size_t transmission_count = did_poll_set_build(
            &set, DIAG_ECU_ROLE_TRANSMISSION, pool, transmission_profiles);
        CHECK(transmission_count > 0U);
        const uint16_t id = brands[b] == DID_BRAND_BMW ? 0xDA12U : 0x2104U;
        const int index = test_did_index(&set, 0x22U, id);
        CHECK(index >= 0);
        CHECK(set.entries[index].ambiguous == (brands[b] != DID_BRAND_BMW));
        if (brands[b] == DID_BRAND_VW || brands[b] == DID_BRAND_SKODA) {
            const int clutch = test_did_index(&set, 0x22U, 0x1118U);
            CHECK(clutch >= 0 && set.entries[clutch].ambiguous);
        }
        if (brands[b] == DID_BRAND_BMW) {
            CHECK(test_did_index(&set, 0x21U, 0x000AU) >= 0);
        }
        const size_t engine_profiles = did_profile_pool(brands[b], NULL, pool);
        const size_t engine_count = did_poll_set_build(
            &set, DIAG_ECU_ROLE_ENGINE, pool, engine_profiles);
        const size_t tcu_profiles = did_profile_transmission_pool(brands[b], pool);
        CHECK(did_poll_set_append(&set, DIAG_ECU_ROLE_TRANSMISSION, pool, tcu_profiles) ==
              transmission_count);
        CHECK(set.count == engine_count + transmission_count);
    }
    CHECK(did_profile_transmission_pool(DID_BRAND_UNKNOWN, pool) == 0U);

    const uds_did_descriptor_t engine = {
        .role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1010U,
    };
    const uds_did_descriptor_t tcu = {
        .role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 0x1010U,
    };
    const uds_did_descriptor_t local = {
        .role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x21U, .did = 0x1010U,
    };
    CHECK(did_poll_key(&engine) != did_poll_key(&tcu));
    CHECK(did_poll_key(&tcu) != did_poll_key(&local));
    did_poll_set_init(&set);
    set.count = 2U;
    set.entries[0].descriptor = &engine;
    set.entries[1].descriptor = &tcu;
    set.entries[0].interval_ms = 1000U;
    set.entries[1].interval_ms = 1000U;
    CHECK(did_poll_contains_key(&set, did_poll_key(&engine)));
    CHECK(did_poll_contains_key(&set, did_poll_key(&tcu)));
    CHECK(!did_poll_contains_key(&set, did_poll_key(&local)));
    did_poll_record_positive(&set, 0U, 1);
    did_poll_record_positive(&set, 1U, 1);
    const uint32_t focus[] = {did_poll_key(&tcu)};
    CHECK(did_poll_next_due_focused(&set, 3000001LL, focus, 1U, false) == 1);
    CHECK(did_poll_next_due_focused(&set, 3000001LL, focus, 1U, true) == 1);

    CHECK(obd_client_test_did_focus_change_due());
    return true;
}

static bool test_transmission_2104_candidate_decoding(void)
{
    const did_brand_t brands[] = {
        DID_BRAND_VW, DID_BRAND_AUDI, DID_BRAND_SEAT, DID_BRAND_SKODA,
    };
    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    const uint8_t samples[] = {0x00U, 0x7DU, 0xFFU};
    const double expected[] = {-40.0, 85.0, 215.0};
    const uint8_t words[][2] = {
        {0x53U, 0x00U}, {0xFFU, 0x7FU}, {0x00U, 0x80U}, {0xFFU, 0xFFU},
    };
    const double word_expected[] = {83.0, 32767.0, -32768.0, -1.0};
    for (size_t b = 0U; b < sizeof(brands) / sizeof(brands[0]); ++b) {
        const size_t count = did_profile_transmission_pool(brands[b], pool);
        did_poll_set_build(&set, DIAG_ECU_ROLE_TRANSMISSION, pool, count);
        const int index = test_did_index(&set, 0x22U, 0x2104U);
        CHECK(index >= 0 && set.entries[index].ambiguous);
        for (size_t i = 0U; i < sizeof(samples) / sizeof(samples[0]); ++i) {
            double value = 0.0;
            did_poll_2104_assumption_t assumed = DID_POLL_2104_NO_ASSUMPTION;
            CHECK(did_poll_decode_response(&set.entries[index], &samples[i], 1U,
                                           &value, &assumed));
            CHECK(assumed == DID_POLL_2104_ASSUMED_U8_MINUS_40 && value == expected[i]);
        }
        for (size_t i = 0U; i < sizeof(words) / sizeof(words[0]); ++i) {
            double value = 0.0;
            did_poll_2104_assumption_t assumed = DID_POLL_2104_NO_ASSUMPTION;
            CHECK(did_poll_decode_response(&set.entries[index], words[i], sizeof(words[i]),
                                           &value, &assumed));
            CHECK(assumed == DID_POLL_2104_ASSUMED_S16_LE && value == word_expected[i]);
        }
        const uint8_t longer[] = {0x53U, 0x00U, 0x00U};
        double value = 0.0;
        did_poll_2104_assumption_t assumed = DID_POLL_2104_ASSUMED_S16_LE;
        CHECK(!did_poll_decode_response(&set.entries[index], longer, sizeof(longer),
                                        &value, &assumed));
        CHECK(assumed == DID_POLL_2104_NO_ASSUMPTION);
        CHECK(!did_poll_decode_response(&set.entries[index], longer, 0U, &value, &assumed));
    }

    const uds_did_descriptor_t others[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x2104U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x21U, .did = 0x2104U},
        {.role = DIAG_ECU_ROLE_TRANSMISSION, .service = 0x22U, .did = 0x1118U},
    };
    for (size_t i = 0U; i < sizeof(others) / sizeof(others[0]); ++i) {
        const did_poll_entry_t entry = {.descriptor = &others[i], .ambiguous = true};
        double value = 0.0;
        did_poll_2104_assumption_t assumed = DID_POLL_2104_ASSUMED_S16_LE;
        CHECK(!did_poll_decode_response(&entry, samples, 1U, &value, &assumed));
        CHECK(assumed == DID_POLL_2104_NO_ASSUMPTION);
        CHECK(!did_poll_decode_response(&entry, words[0], sizeof(words[0]), &value, &assumed));
        CHECK(assumed == DID_POLL_2104_NO_ASSUMPTION);
    }
    return true;
}

static bool test_did_timing_and_transient_timeout(void)
{
    const char *up[] = {"vw-up-engine"};
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, up, 1U) > 0U);
    int index = test_did_index(&set, 0x22U, 0x177DU);
    CHECK(index >= 0);
    CHECK(set.entries[index].interval_ms == 1000U);
    did_poll_record_positive(&set, (size_t)index, 1000000);
    CHECK(set.entries[index].next_due_us == 2000000);
    did_poll_record_timeout(&set, (size_t)index, 2000000);
    CHECK(set.entries[index].state == DID_POLL_SUPPORTED);
    CHECK(set.entries[index].next_due_us == 2500000);
    did_poll_record_timeout(&set, (size_t)index, 2500000);
    CHECK(set.entries[index].next_due_us == 3500000);
    did_poll_record_positive(&set, (size_t)index, 3500000);
    did_poll_record_timeout(&set, (size_t)index, 4500000);
    CHECK(set.entries[index].next_due_us == 5000000);
    for (unsigned i = 0; i < 10U; ++i) {
        did_poll_record_timeout(&set, (size_t)index, 5000000);
    }
    CHECK(set.entries[index].next_due_us == 10000000);
    index = test_did_index(&set, 0x22U, 0x10E6U);
    CHECK(index < 0);
    index = test_did_index(&set, 0x22U, 0xF433U);
    CHECK(index >= 0 && set.entries[index].interval_ms == 30000U);
    CHECK(parameter_stale_after_us(set.entries[index].interval_ms) == 45000000);
    index = test_did_index(&set, 0x22U, 0x1139U);
    CHECK(index >= 0 && set.entries[index].interval_ms == DID_POLL_DEFAULT_MS);

    const char *touareg[] = {"vw-touareg-engine"};
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, touareg, 1U) > 0U);
    index = test_did_index(&set, 0x22U, 0x11BEU);
    CHECK(index >= 0 && set.entries[index].interval_ms == 2000U);
    index = test_did_index(&set, 0x22U, 0x10E6U);
    CHECK(index < 0);
    index = test_did_index(&set, 0x22U, 0x10D0U);
    CHECK(index < 0);

    const char *skoda[] = {"skoda-octavia-engine"};
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, skoda, 1U) > 0U);
    index = test_did_index(&set, 0x22U, 0x1057U);
    CHECK(index >= 0 && set.entries[index].interval_ms == 1000U);
    index = test_did_index(&set, 0x22U, 0x16ECU);
    CHECK(index < 0);

    const char *community[] = {"vag-engine-community"};
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, community, 1U) > 0U);
    index = test_did_index(&set, 0x22U, 0x1047U);
    CHECK(index >= 0 && set.entries[index].interval_ms == 1000U);
    index = test_did_index(&set, 0x22U, 0x179CU);
    CHECK(index >= 0 && set.entries[index].interval_ms == 2000U);
    index = test_did_index(&set, 0x22U, 0x100CU);
    CHECK(index >= 0 && set.entries[index].interval_ms == 30000U);
    return true;
}

static bool test_visible_poll_priorities(void)
{
    const uds_did_descriptor_t descriptors[] = {
        {.did = 0x1001U}, {.did = 0x1002U},
    };
    did_poll_set_init(&set);
    set.count = 2U;
    for (size_t i = 0; i < set.count; ++i) {
        set.entries[i].descriptor = &descriptors[i];
        set.entries[i].interval_ms = 1000U;
        did_poll_record_positive(&set, i, 1000000LL);
    }
    const uint32_t visible[] = {0x1001U};
    CHECK(did_poll_next_due_focused(&set, 1999999LL, visible, 1U, false) == -1);
    CHECK(did_poll_next_due_focused(&set, 2000000LL, visible, 1U, false) == 0);
    CHECK(did_poll_next_due_focused(&set, 4000000LL, visible, 1U, false) == 0);
    CHECK(did_poll_next_due_focused(&set, 4000000LL, visible, 1U, true) == 0);
    const uint32_t switched[] = {0x1002U};
    CHECK(did_poll_next_due_focused(&set, 2000000LL, switched, 1U, false) == 1);
    did_poll_record_timeout(&set, 1U, 2000000LL);
    CHECK(did_poll_next_due_focused(&set, 2499999LL, switched, 1U, false) == -1);
    CHECK(did_poll_next_due_focused(&set, 2500000LL, switched, 1U, false) == 1);
    return true;
}

static bool test_untested_did_focus_priority(void)
{
    const uds_did_descriptor_t descriptors[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1001U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1002U},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x1003U},
    };
    did_poll_set_init(&set);
    set.count = sizeof(descriptors) / sizeof(descriptors[0]);
    for (size_t i = 0U; i < set.count; ++i) {
        set.entries[i].descriptor = &descriptors[i];
        set.entries[i].state = DID_POLL_UNTESTED;
    }
    const uint32_t visible[] = {did_poll_key(&descriptors[1])};
    CHECK(did_poll_next_untested_focused(&set, visible, 1U, true) == 1);
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, true) == -1);
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, false) == 0);
    return true;
}

static bool test_partial_vw_simulator_did_values(void)
{
    static const struct {
        uint16_t did;
        uint8_t bytes[2];
        size_t length;
        double expected;
    } cases[] = {
        {0xF442U, {0x37U, 0xAAU}, 2U, 14.25},
        {0xF406U, {0x7EU, 0U}, 1U, -1.5625},
        {0xF433U, {0x65U, 0U}, 1U, 101.0},
        {0xF446U, {0x3EU, 0U}, 1U, 22.0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        double value = 0.0;
        CHECK(obd_client_test_did_response(cases[i].did, cases[i].bytes,
                                           cases[i].length, &value));
        CHECK(value > cases[i].expected - 0.0001 &&
              value < cases[i].expected + 0.0001);
    }
    double value = 0.0;
    CHECK(!obd_client_test_did_response(0xF442U, cases[0].bytes, 1U, &value));
    CHECK(!obd_client_test_did_response(0xF41FU, cases[0].bytes, 2U, &value));
    return true;
}

static bool test_audi_md1_candidates(void)
{
    const char *pool[DID_PROFILE_POOL_MAX] = {0};
    const size_t count = did_profile_pool(DID_BRAND_AUDI, NULL, pool);
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, pool, count) > 0U);
    CHECK(did_poll_contains(&set, 0x114FU, 0x22U));
    CHECK(did_poll_contains(&set, 0x1156U, 0x22U));
    const uds_did_descriptor_t *soot = uds_did_catalog_find(0x114FU, DIAG_ECU_ROLE_ENGINE);
    const uint8_t sample[] = {0x04U, 0xD2U};
    double value = 0.0;
    CHECK(soot != NULL && strcmp(soot->profile_id, "audi-a6-md1") == 0);
    CHECK(uds_did_catalog_decode(soot, sample, sizeof(sample), &value));
    CHECK(value > 12.33 && value < 12.35);
    CHECK(!uds_did_catalog_decode(soot, sample, 1U, &value));

    const did_brand_t brands[] = {
        DID_BRAND_VW, DID_BRAND_SEAT, DID_BRAND_SKODA, DID_BRAND_AUDI, DID_BRAND_BMW,
    };
    const uint8_t pressure_sample[] = {0x12U, 0x34U};
    for (size_t i = 0U; i < sizeof(brands) / sizeof(brands[0]); ++i) {
        const size_t profile_count = did_profile_pool(brands[i], NULL, pool);
        CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, pool, profile_count) > 0U);
        const int pressure_index = test_did_index(&set, 0x22U, 0x1149U);
        CHECK((pressure_index >= 0) == (brands[i] != DID_BRAND_BMW));
        if (pressure_index >= 0) {
            CHECK(uds_did_catalog_decode(set.entries[pressure_index].descriptor,
                                         pressure_sample, sizeof(pressure_sample), &value));
            CHECK(value == 4660.0);
            CHECK(!uds_did_catalog_decode(set.entries[pressure_index].descriptor,
                                          pressure_sample, 1U, &value));
        }
    }
    return true;
}

static bool test_community_vag_did_decoders(void)
{
    const uds_did_descriptor_t *d = uds_did_catalog_find(0x200AU, DIAG_ECU_ROLE_ENGINE);
    double v = 0.0;
    CHECK(d != NULL);
    CHECK(strcmp(d->profile_id, "vag-engine-community") == 0);
    const uint8_t kw[] = {0x80U};
    CHECK(uds_did_catalog_decode(d, kw, sizeof(kw), &v));
    CHECK(v == 0.0);
    d = uds_did_catalog_find(0x179CU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL);
    const uint8_t oil[] = {0x0CU, 0x95U};
    CHECK(uds_did_catalog_decode(d, oil, sizeof(oil), &v));
    CHECK(v > 38.9 && v < 39.1);
    d = uds_did_catalog_find(0x136EU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL);
    const uint8_t cam[] = {0x03U, 0xE8U};
    CHECK(uds_did_catalog_decode(d, cam, sizeof(cam), &v));
    CHECK(v > 7.99 && v < 8.01);
    return true;
}

static bool test_engine_oil_temperature_did_decoders(void)
{
    double value = 0.0;
    const uint8_t oil_11bd[] = {0x1BU, 0xD8U};
    did_poll_2104_assumption_t assumption = DID_POLL_2104_ASSUMED_S16_LE;
    const uds_did_descriptor_t *d =
        uds_did_catalog_find(0x11BDU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL && strcmp(d->name, "Motor yag sicakligi") == 0);
    CHECK(strcmp(d->unit, "degC") == 0);
    CHECK(uds_did_catalog_decode(d, oil_11bd, sizeof(oil_11bd), &value));
    CHECK(value > 71.27 && value < 71.29);

    const char *up_profile[] = {"vw-up-engine"};
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, up_profile, 1U) > 0U);
    int index = test_did_index(&set, 0x22U, 0x11BDU);
    CHECK(index >= 0);
    CHECK(did_poll_decode_response(&set.entries[index], oil_11bd,
                                   sizeof(oil_11bd), &value, &assumption));
    CHECK(assumption == DID_POLL_2104_NO_ASSUMPTION);
    CHECK(value > 71.27 && value < 71.29);

    const uint8_t oil_11be[] = {0x0EU, 0x6AU};
    const char *touareg_profile[] = {"vw-touareg-engine"};
    d = uds_did_catalog_find(0x11BEU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL && strcmp(d->name, "2. varyant motor yag sicakligi") == 0);
    CHECK(strcmp(d->unit, "degC") == 0);
    CHECK(uds_did_catalog_decode(d, oil_11be, sizeof(oil_11be), &value));
    CHECK(value > 95.89 && value < 95.91);
    CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, touareg_profile, 1U) > 0U);
    index = test_did_index(&set, 0x22U, 0x11BEU);
    CHECK(index >= 0);
    CHECK(did_poll_decode_response(&set.entries[index], oil_11be,
                                   sizeof(oil_11be), &value, &assumption));
    CHECK(assumption == DID_POLL_2104_NO_ASSUMPTION);
    CHECK(value > 95.89 && value < 95.91);

    const uint8_t golf_2013_11be[] = {0x0DU, 0x58U};
    CHECK(obd_client_test_did_response(0x11BEU, golf_2013_11be,
                                       sizeof(golf_2013_11be), &value));
    CHECK(value > 68.49 && value < 68.51);
    const uint8_t implausible_10a7[] = {0x00U, 0x1DU};
    CHECK(!obd_client_test_did_response(0x10A7U, implausible_10a7,
                                        sizeof(implausible_10a7), &value));
    const uint8_t valid_202f[] = {0x0DU, 0x1BU};
    CHECK(obd_client_test_did_response(0x202FU, valid_202f, sizeof(valid_202f), &value));
    CHECK(value > 62.39 && value < 62.41);
    const uint8_t implausible_duty[] = {0x61U, 0xA7U};
    CHECK(!obd_client_test_did_response(0x16EEU, implausible_duty,
                                        sizeof(implausible_duty), &value));
    const uint8_t implausible_fuel_pressure[] = {0xFFU, 0xFFU};
    CHECK(!obd_client_test_did_response(0x11C8U, implausible_fuel_pressure,
                                        sizeof(implausible_fuel_pressure), &value));
    const uint8_t implausible_golf_torque[] = {0xEEU, 0x00U};
    CHECK(!obd_client_test_did_response(0x1047U, implausible_golf_torque,
                                        sizeof(implausible_golf_torque), &value));
    const uint8_t valid_torque[] = {0x01U, 0xCDU};
    CHECK(obd_client_test_did_response(0x1047U, valid_torque, sizeof(valid_torque), &value));
    CHECK(value > 46.09 && value < 46.11);
    const uds_did_descriptor_t *torque = NULL;
    size_t catalog_count = 0U;
    const uds_did_descriptor_t *catalog = uds_did_catalog_table(&catalog_count);
    for (size_t i = 0U; i < catalog_count; ++i) {
        if (catalog[i].did == 0x1047U &&
            strcmp(catalog[i].profile_id, "audi-a6-md1") == 0) {
            torque = &catalog[i];
            break;
        }
    }
    const uint8_t implausible_torque[] = {0xEEU, 0x0DU};
    CHECK(torque != NULL &&
          uds_did_catalog_decode(torque, implausible_torque, sizeof(implausible_torque), &value) &&
          !uds_did_value_plausible(torque, value));

    const unsigned bd_priority = uds_did_engine_oil_priority(
        DIAG_ECU_ROLE_ENGINE, 0x22U, 0x11BDU, "Motor yag sicakligi", "degC");
    const unsigned be_priority = uds_did_engine_oil_priority(
        DIAG_ECU_ROLE_ENGINE, 0x22U, 0x11BEU, "2. varyant motor yag sicakligi", "degC");
    CHECK(bd_priority != 0U && bd_priority < be_priority);
    CHECK(uds_did_engine_oil_priority(DIAG_ECU_ROLE_TRANSMISSION, 0x22U,
                                      0x11BEU, "Engine oil temperature", "degC") == 0U);
    CHECK(uds_did_engine_oil_priority(DIAG_ECU_ROLE_ENGINE, 0x22U,
                                      0x10E6U, "Knock retard", "degC") == 0U);
    CHECK(uds_did_engine_oil_priority(DIAG_ECU_ROLE_ENGINE, 0x2CU,
                                      0x0458U, "Engine oil temperature", "degC") != 0U);

    d = uds_did_catalog_find(0x202FU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL && uds_did_value_plausible(d, -20.0) &&
          uds_did_value_plausible(d, 215.0) &&
          !uds_did_value_plausible(d, -20.1) &&
          !uds_did_value_plausible(d, 215.1));
    return true;
}

static bool test_engine_torque_candidates(void)
{
    const did_brand_t brands[] = {DID_BRAND_SKODA, DID_BRAND_VW, DID_BRAND_AUDI};
    const char *profiles[DID_PROFILE_POOL_MAX] = {0};
    const uint8_t skoda_raw[] = {0x01U, 0xCDU};
    const uint8_t golf_raw[] = {0x00U, 0xFDU};
    const uint8_t outlier[] = {0xEEU, 0x00U};
    const uint8_t stopped_outlier[] = {0xFAU, 0x00U};
    const uint8_t negative_torque[] = {0xFEU, 0x0CU};
    double value = 0.0;

    for (size_t i = 0U; i < sizeof(brands) / sizeof(brands[0]); ++i) {
        const size_t count = did_profile_pool(brands[i], NULL, profiles);
        CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, profiles, count) > 0U);
        const int index = test_did_index(&set, 0x22U, 0x1047U);
        CHECK(index >= 0);
        const did_poll_entry_t *entry = &set.entries[index];
        did_poll_2104_assumption_t assumption = DID_POLL_2104_NO_ASSUMPTION;
        CHECK(did_poll_decode_response(entry, skoda_raw, sizeof(skoda_raw), &value, &assumption));
        CHECK(value > 46.09 && value < 46.11 && uds_did_value_plausible(entry->descriptor, value));
        CHECK(did_poll_decode_response(entry, golf_raw, sizeof(golf_raw), &value, &assumption));
        CHECK(value > 25.29 && value < 25.31 && uds_did_value_plausible(entry->descriptor, value));
        CHECK(did_poll_decode_response(entry, outlier, sizeof(outlier), &value, &assumption));
        CHECK(!uds_did_value_plausible(entry->descriptor, value));
        CHECK(did_poll_decode_response(entry, stopped_outlier, sizeof(stopped_outlier), &value, &assumption));
        CHECK(!uds_did_value_plausible(entry->descriptor, value));
        CHECK(uds_did_value_plausible(entry->descriptor, -100.0) &&
              !uds_did_value_plausible(entry->descriptor, -100.1) &&
              uds_did_value_plausible(entry->descriptor, 5000.0) &&
              !uds_did_value_plausible(entry->descriptor, 5000.1));
        CHECK(entry->descriptor->decode_kind ==
              (brands[i] == DID_BRAND_AUDI ? UDS_DID_DECODE_U16_BE : UDS_DID_DECODE_S16_BE));
        CHECK(did_poll_decode_response(entry, negative_torque, sizeof(negative_torque),
                                       &value, &assumption));
        if (brands[i] == DID_BRAND_AUDI) {
            CHECK(!uds_did_value_plausible(entry->descriptor, value));
        } else {
            CHECK(value > -50.01 && value < -49.99 &&
                  uds_did_value_plausible(entry->descriptor, value));
        }
    }
    return true;
}

static bool test_engine_oil_brand_order(void)
{
    const did_brand_t brands[] = {
        DID_BRAND_SKODA, DID_BRAND_VW, DID_BRAND_AUDI, DID_BRAND_SEAT,
    };
    const char *profiles[DID_PROFILE_POOL_MAX] = {0};
    for (size_t b = 0U; b < sizeof(brands) / sizeof(brands[0]); ++b) {
        const size_t count = did_profile_pool(brands[b], NULL, profiles);
        CHECK(did_poll_set_build(&set, DIAG_ECU_ROLE_ENGINE, profiles, count) > 0U);
        set.brand = brands[b];
        for (size_t i = 0U; i < set.count; ++i) {
            const uds_did_descriptor_t *d = set.entries[i].descriptor;
            if (uds_did_engine_oil_priority(d->role, d->service, d->did,
                                            d->name, d->unit) == 0U) {
                set.entries[i].state = DID_POLL_EXCLUDED;
            }
        }
        const uint16_t first = brands[b] == DID_BRAND_SKODA ? 0x11BEU : 0x11BDU;
        const uint16_t second = brands[b] == DID_BRAND_SKODA ? 0x11BDU : 0x11BEU;
        const int first_index = did_poll_next_untested_focused(&set, NULL, 0U, false);
        CHECK(first_index >= 0 && set.entries[first_index].descriptor->did == first);
        const uint8_t be_raw[] = {0x0EU, 0x66U};
        const uint8_t bd_raw[] = {0x1BU, 0x5DU};
        const uint8_t *raw = first == 0x11BEU ? be_raw : bd_raw;
        double value = 0.0;
        did_poll_2104_assumption_t assumption = DID_POLL_2104_NO_ASSUMPTION;
        CHECK(did_poll_decode_response(&set.entries[first_index], raw, 2U, &value, &assumption));
        CHECK(first == 0x11BEU ? (value > 95.49 && value < 95.51)
                               : (value > 70.04 && value < 70.06));
        did_poll_record_positive(&set, (size_t)first_index, 1);
        CHECK(did_poll_oil_response(&set, (size_t)first_index, true, value));
        CHECK(set.selected_oil_key == did_poll_key(set.entries[first_index].descriptor));

        set.selected_oil_key = 0U;
        CHECK(!did_poll_oil_response(&set, (size_t)first_index, true, -300.0));
        CHECK(set.selected_oil_key == 0U);
        did_poll_record_negative(&set, (size_t)first_index, 0x31U, 2);
        const int second_index = did_poll_next_untested_focused(&set, NULL, 0U, false);
        CHECK(second_index >= 0 && set.entries[second_index].descriptor->did == second);
        raw = second == 0x11BEU ? be_raw : bd_raw;
        CHECK(did_poll_decode_response(&set.entries[second_index], raw, 2U, &value, &assumption));
        did_poll_record_positive(&set, (size_t)second_index, 3);
        CHECK(did_poll_oil_response(&set, (size_t)second_index, true, value));
        CHECK(set.selected_oil_key == did_poll_key(set.entries[second_index].descriptor));

        did_poll_record_negative(&set, (size_t)second_index, 0x31U, 3);
        const int third_index = did_poll_next_untested_focused(&set, NULL, 0U, false);
        CHECK(third_index >= 0 && set.entries[third_index].descriptor->did == 0x202FU);
        CHECK(set.selected_oil_key == did_poll_key(set.entries[second_index].descriptor));

        set.selected_oil_key = 0U;
        did_poll_record_positive(&set, (size_t)third_index, 4);
        CHECK(did_poll_oil_response(&set, (size_t)third_index, true, 60.9));
        CHECK(set.selected_oil_key == did_poll_key(set.entries[third_index].descriptor));
    }
    return true;
}

static bool test_engine_oil_source_selection(void)
{
    const uds_did_descriptor_t *golf = uds_did_catalog_find(0x202FU, DIAG_ECU_ROLE_ENGINE);
    const uint8_t golf_raw[] = {0x0DU, 0x1BU};
    double golf_value = 0.0;
    CHECK(golf != NULL && uds_did_catalog_decode(golf, golf_raw, sizeof(golf_raw), &golf_value));
    CHECK(golf_value > 62.39 && golf_value < 62.41 &&
          uds_did_value_plausible(golf, golf_value));
    CHECK(uds_did_value_plausible(golf, -20.0) &&
          !uds_did_value_plausible(golf, -20.1));
    static const uds_did_descriptor_t oil[] = {
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x20A1U,
         .name = "Calculated engine oil temperature", .unit = "degC"},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x202FU,
         .name = "Engine oil temperature", .unit = "degC"},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x11BEU,
         .name = "Engine oil temperature", .unit = "degC"},
        {.role = DIAG_ECU_ROLE_ENGINE, .service = 0x22U, .did = 0x11BDU,
         .name = "Engine oil temperature", .unit = "degC"},
    };
    did_poll_set_init(&set);
    set.count = sizeof(oil) / sizeof(oil[0]);
    for (size_t i = 0U; i < set.count; ++i) {
        set.entries[i].descriptor = &oil[i];
        set.entries[i].interval_ms = 2000U;
    }
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, false) == 3);
    did_poll_record_positive(&set, 3U, 1);
    CHECK(!did_poll_oil_response(&set, 3U, true, -270.0));
    CHECK(set.selected_oil_key == 0U);
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, false) == 2);
    did_poll_record_positive(&set, 2U, 1);
    CHECK(!did_poll_oil_response(&set, 2U, false, 0.0));
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, false) == 1);
    did_poll_record_positive(&set, 1U, 1);
    CHECK(did_poll_oil_response(&set, 1U, true, golf_value));
    CHECK(set.selected_oil_key == did_poll_key(&oil[1]));
    CHECK(set.entries[2].state == DID_POLL_OIL_SUPPRESSED &&
          set.entries[3].state == DID_POLL_OIL_SUPPRESSED);
    CHECK(did_poll_next_untested_focused(&set, NULL, 0U, false) == 0);
    did_poll_record_positive(&set, 0U, 2);
    CHECK(!did_poll_oil_response(&set, 0U, true, 68.5));
    CHECK(set.entries[0].state == DID_POLL_OIL_SUPPRESSED);
    CHECK(did_poll_next_due_focused(&set, 2000001LL, NULL, 0U, false) == -1);
    CHECK(did_poll_next_due_focused(&set, 15000001LL, NULL, 0U, false) == 1);
    CHECK(did_poll_oil_response(&set, 1U, true, 300.0));
    CHECK(set.selected_oil_key == did_poll_key(&oil[1]));
    CHECK(!did_poll_oil_visible(&set, 0U) && did_poll_oil_visible(&set, 1U));
    did_poll_record_timeout(&set, 1U, 15000001LL);
    const uint32_t focus[] = {did_poll_key(&oil[1])};
    CHECK(did_poll_next_due_focused(&set, 15500001LL, focus, 1U, false) == 1);
    did_poll_record_positive(&set, 1U, 15500001LL);
    CHECK(did_poll_oil_response(&set, 1U, true, 63.0));
    CHECK(set.selected_oil_key == did_poll_key(&oil[1]));

    did_poll_set_init(&set);
    set.count = 1U;
    set.entries[0].descriptor = &oil[1];
    set.oil_pid_supported = true;
    did_poll_record_positive(&set, 0U, 1);
    CHECK(!did_poll_oil_response(&set, 0U, true, 62.4));
    CHECK(set.selected_oil_key == 0U &&
          set.entries[0].state == DID_POLL_OIL_SUPPRESSED);
    return true;
}

static bool test_transmission_temperature_candidates(void)
{
    size_t catalog_count = 0U;
    const uds_did_descriptor_t *catalog = uds_did_catalog_table(&catalog_count);
    double value = 0.0;
    const uint8_t byte_minus_40[] = {0x7DU};
    const uint8_t signed_byte[] = {0x41U};
    const uint8_t signed_word_le[] = {0x41U, 0x00U};
    const uint8_t signed_word_be[] = {0x00U, 0x41U};
    const uint8_t calculated_atf[] = {0x7DU};
    unsigned did_2104_count = 0U;
    unsigned did_704e_count = 0U;
    unsigned did_38bf_count = 0U;
    unsigned did_2104_u8_count = 0U;
    unsigned did_2104_s8_count = 0U;
    unsigned did_2104_s16_count = 0U;
    bool saw_tiguan_704e = false;
    bool saw_tarraco_704e = false;
    bool saw_leon_704e = false;
    bool saw_leon_38bf = false;

    for (size_t i = 0U; i < catalog_count; ++i) {
        const uds_did_descriptor_t *d = &catalog[i];
        if (d->role != DIAG_ECU_ROLE_TRANSMISSION) continue;
        if (d->did == 0x2104U) {
            ++did_2104_count;
            CHECK(d->manual_probe_allowed && !d->auto_query_allowed);
            if (d->decode_kind == UDS_DID_DECODE_U8) {
                CHECK(uds_did_catalog_decode(d, byte_minus_40,
                                             sizeof(byte_minus_40), &value));
                CHECK(value == 85.0);
                ++did_2104_u8_count;
            } else if (d->decode_kind == UDS_DID_DECODE_S8) {
                CHECK(uds_did_catalog_decode(d, signed_byte,
                                             sizeof(signed_byte), &value));
                CHECK(value == 65.0);
                ++did_2104_s8_count;
            } else if (d->decode_kind == UDS_DID_DECODE_S16_LE) {
                CHECK(uds_did_catalog_decode(d, signed_word_le,
                                             sizeof(signed_word_le), &value));
                CHECK(value == 65.0);
                ++did_2104_s16_count;
            } else {
                CHECK(false);
            }
        } else if (d->did == 0x704EU) {
            ++did_704e_count;
            CHECK(d->manual_probe_allowed && !d->auto_query_allowed);
            CHECK(uds_did_catalog_decode(d, calculated_atf,
                                         sizeof(calculated_atf), &value));
            CHECK(value == 75.0);
            if (strcmp(d->profile_id, "vw-tiguan-tcu") == 0) {
                saw_tiguan_704e = true;
            } else if (strcmp(d->profile_id, "seat-tarraco-tcu") == 0) {
                saw_tarraco_704e = true;
            } else if (strcmp(d->profile_id, "seat-leon-tcu") == 0) {
                saw_leon_704e = true;
            } else if (strcmp(d->profile_id, "vw-polo-tcu") != 0 &&
                       strcmp(d->profile_id, "skoda-tcu-candidates") != 0) {
                CHECK(false);
            }
        } else if (d->did == 0x38BFU) {
            ++did_38bf_count;
            CHECK(strcmp(d->profile_id, "seat-leon-tcu") == 0 ||
                  strcmp(d->profile_id, "vw-polo-tcu") == 0 ||
                  strcmp(d->profile_id, "skoda-tcu-candidates") == 0);
            CHECK(d->manual_probe_allowed && !d->auto_query_allowed);
            CHECK(uds_did_catalog_decode(d, signed_word_be,
                                         sizeof(signed_word_be), &value));
            CHECK(value == 65.0);
            saw_leon_38bf = true;
        }
    }

    CHECK(did_2104_count == 15U);
    CHECK(did_2104_u8_count == 7U);
    CHECK(did_2104_s8_count == 5U);
    CHECK(did_2104_s16_count == 3U);
    CHECK(did_704e_count == 5U);
    CHECK(did_38bf_count == 3U);
    CHECK(saw_tiguan_704e && saw_tarraco_704e && saw_leon_704e);
    CHECK(saw_leon_38bf);
    CHECK(uds_did_catalog_is_query_allowed(0x704EU, DIAG_ECU_ROLE_TRANSMISSION,
                                           "vw-tiguan-tcu", false, false, true));
    CHECK(uds_did_catalog_is_query_allowed(0x704EU, DIAG_ECU_ROLE_TRANSMISSION,
                                           "seat-tarraco-tcu", false, false, true));
    CHECK(uds_did_catalog_is_query_allowed(0x704EU, DIAG_ECU_ROLE_TRANSMISSION,
                                           "seat-leon-tcu", false, false, true));
    CHECK(!uds_did_catalog_is_query_allowed(0x704EU, DIAG_ECU_ROLE_TRANSMISSION,
                                            "vw-tiguan-tcu", false, false, false));
    return true;
}

static bool test_identity_decode(void)
{
    char out[48];
    const uint8_t vin[] = {'W','V','W','Z','Z','Z','A','A','Z','J','D','0','0','0','0','0','1'};
    did_profile_decode_identity(0xF190U, vin, sizeof(vin), out, sizeof(out));
    CHECK(strcmp(out, "WVWZZZAAZJD000001") == 0);
    const uint8_t cvn[] = {0x12U, 0x34U, 0xABU, 0xCDU};
    did_profile_decode_identity(0xF806U, cvn, sizeof(cvn), out, sizeof(out));
    CHECK(strcmp(out, "12 34 AB CD") == 0);
    return true;
}

static bool test_bmw_transmission_temperature_candidates(void)
{
    const uds_did_descriptor_t *d;
    double value = 0.0;
    const uint8_t n63_bytes[] = {0x05U, 0xDCU};
    const uint8_t da12_bytes[] = {0x00U, 0x60U};
    const uint8_t local_id_bytes[] = {0x41U};

    d = uds_did_catalog_find(0x582EU, DIAG_ECU_ROLE_ENGINE);
    CHECK(d != NULL && strcmp(d->profile_id, "bmw-n63-dme") == 0);
    CHECK(d->manual_probe_allowed && !d->auto_query_allowed);
    CHECK(uds_did_catalog_decode(d, n63_bytes, sizeof(n63_bytes), &value));
    CHECK(value > 14.99 && value < 15.01);

    d = uds_did_catalog_find(0xDA12U, DIAG_ECU_ROLE_TRANSMISSION);
    CHECK(d != NULL && strcmp(d->profile_id, "bmw-egs-atf-candidates") == 0);
    CHECK(d->manual_probe_allowed && !d->auto_query_allowed);
    CHECK(uds_did_catalog_decode(d, da12_bytes, sizeof(da12_bytes), &value));
    CHECK(value == 48.0);

    d = uds_did_catalog_find(0x000AU, DIAG_ECU_ROLE_TRANSMISSION);
    CHECK(d != NULL && d->service == 0x21U);
    CHECK(uds_did_catalog_decode(d, local_id_bytes, sizeof(local_id_bytes), &value));
    CHECK(value == 10.0);

    CHECK(diag_ecu_role_for_rx_id(0x612U, false) == DIAG_ECU_ROLE_ENGINE);
    CHECK(diag_ecu_role_for_rx_id(0x618U, false) == DIAG_ECU_ROLE_TRANSMISSION);
    CHECK(diag_ecu_route_is_allowed(0x6F1U, 0x612U, false, false,
                                    DIAG_ECU_ROLE_ENGINE));
    CHECK(diag_ecu_route_is_allowed(0x6F1U, 0x618U, false, false,
                                    DIAG_ECU_ROLE_TRANSMISSION));
    CHECK(!diag_ecu_route_is_allowed(0x6F1U, 0x613U, false, false,
                                     DIAG_ECU_ROLE_ENGINE));
    return true;
}

static bool test_can_arbitration_retry_policy(void)
{
    CHECK(can_driver_test_retry_allowed(0U, 1U, 0U, 0U, true, 0U));
    CHECK(can_driver_test_retry_allowed(1U, 2U, 0U, 0U, true, 1U));
    CHECK(!can_driver_test_retry_allowed(2U, 3U, 0U, 0U, true, 2U));
    CHECK(!can_driver_test_retry_allowed(0U, 0U, 0U, 0U, true, 0U));
    CHECK(!can_driver_test_retry_allowed(0U, 1U, 0U, 1U, true, 0U));
    CHECK(!can_driver_test_retry_allowed(0U, 1U, 0U, 0U, false, 0U));
    return true;
}

static bool test_did_tx_failure_does_not_exclude(void)
{
    CHECK(obd_client_test_did_tx_failure());
    return true;
}

void obd_client_run_protocol_tests(void)
{
    unsigned total = 0U;
    unsigned failed = 0U;

    RUN_TEST(test_isotp_single_frame_send);
    RUN_TEST(test_isotp_single_frame_receive);
    RUN_TEST(test_isotp_extended_addressing_single_frames);
    RUN_TEST(test_isotp_extended_addressing_multiframes);
    RUN_TEST(test_isotp_multiframe_receive_and_flow_control);
    RUN_TEST(test_isotp_sequence_mismatch);
    RUN_TEST(test_isotp_flow_control_direction);
    RUN_TEST(test_isotp_stmin_reserved_values);
    RUN_TEST(test_isotp_receive_timeout);
    RUN_TEST(test_pid_bitmap_discovery);
    RUN_TEST(test_standard_pid_decoders);
    RUN_TEST(test_pid_decoder_rejects_bad_data_and_unknown_pid);
    RUN_TEST(test_pid_stale_transition);
    RUN_TEST(obd_client_test_transient_failure_policy);
    RUN_TEST(test_pid_timeout_status_and_recovery);
    RUN_TEST(test_obd_negative_response_and_missing_response_timeout);
    RUN_TEST(obd_client_test_adaptive_timeout_late_response_and_gap);
    RUN_TEST(obd_client_test_uds_pending_timing);
    RUN_TEST(obd_client_test_deferred_logs);
    RUN_TEST(obd_client_test_stage_timing);
    RUN_TEST(obd_client_test_scheduler_arbiter);
    RUN_TEST(obd_client_test_header_refresh);
    RUN_TEST(obd_client_test_discovery_interleaving);
    RUN_TEST(obd_client_test_pid_focus_due_persists);
    RUN_TEST(obd_client_test_pid_focus_eligibility);
    RUN_TEST(test_vehicle_ui_focus_keys);
    RUN_TEST(test_extended_standard_pid_decoders);
    RUN_TEST(test_added_competitor_pid_decoders);
    RUN_TEST(test_exhaust_pressure_pid_73);
    RUN_TEST(test_ecu_simulator_supported_pid_set);
    RUN_TEST(test_pid_scheduler_fairness);
    RUN_TEST(test_pid_scheduler_priority_and_lateness);
    RUN_TEST(test_pid_schedule_with_observed_vehicle_set);
    RUN_TEST(test_can_discovery_candidate_order_and_frame_evidence);
    RUN_TEST(test_can_discovery_requires_repeated_same_frame_shape);
    RUN_TEST(test_can_discovery_bitrate_evidence_ignores_id_width);
    RUN_TEST(test_can_discovery_keeps_configured_width_and_same_bitrate_fallback);
    RUN_TEST(test_can_discovery_requires_valid_bitmap_response);
    RUN_TEST(test_can_discovery_extended_response_and_retry);
    RUN_TEST(test_uds_read_did_round_trip);
    RUN_TEST(test_mode09_vin_multiframe);
    RUN_TEST(test_uds_ignores_unrelated_positive_response);
    RUN_TEST(test_uds_extended_session_and_pending_timeout);
    RUN_TEST(test_uds_clears_transport_after_error_and_timeout);
    RUN_TEST(test_did_profile_pool_and_nrc_pruning);
    RUN_TEST(test_restored_injector_deviation_dids);
    RUN_TEST(test_transmission_auto_profiles);
    RUN_TEST(test_transmission_2104_candidate_decoding);
    RUN_TEST(test_did_timing_and_transient_timeout);
    RUN_TEST(test_visible_poll_priorities);
    RUN_TEST(test_untested_did_focus_priority);
    RUN_TEST(test_partial_vw_simulator_did_values);
    RUN_TEST(test_audi_md1_candidates);
    RUN_TEST(test_identity_decode);
    RUN_TEST(test_community_vag_did_decoders);
    RUN_TEST(test_engine_oil_temperature_did_decoders);
    RUN_TEST(test_engine_torque_candidates);
    RUN_TEST(test_engine_oil_brand_order);
    RUN_TEST(test_engine_oil_source_selection);
    RUN_TEST(test_transmission_temperature_candidates);
    RUN_TEST(test_bmw_transmission_temperature_candidates);
    RUN_TEST(test_can_arbitration_retry_policy);
    RUN_TEST(test_did_tx_failure_does_not_exclude);
    RUN_TEST(obd_client_test_vehicle_info_responses);
    RUN_TEST(obd_client_test_manual_ownership);
    RUN_TEST(obd_client_test_did_discovery_order);
    RUN_TEST(obd_client_test_did_discovery_timeout_skips_candidate);
    RUN_TEST(obd_client_test_transmission_discovery);
    RUN_TEST(obd_client_test_did_scan_candidates);
    RUN_TEST(obd_client_test_did_scan_pending);
    RUN_TEST(obd_client_test_mode09_pdu);
    RUN_TEST(obd_client_test_vehicle_identity_fallback);

    if (failed == 0U) {
        ESP_LOGI(TAG, "Protocol tests passed: %u/%u", total, total);
    } else {
        ESP_LOGE(TAG, "Protocol tests failed: %u/%u", failed, total);
    }
}

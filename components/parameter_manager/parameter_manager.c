#include "parameter_manager.h"

#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"

static const char *TAG = "parameter_manager";

static const parameter_descriptor_t CATALOG[] = {
    {0x04U, "Calculated engine load", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 250U, 2U},
    {0x05U, "Engine coolant temperature", "C", 1U, PARAM_DECODER_COOLANT_A_MINUS_40, -40.0f, 215.0f, 2000U, 3U},
    {0x06U, "Short-term fuel trim Bank 1", "%", 1U, PARAM_DECODER_FUEL_TRIM_A, -100.0f, 99.3f, 1000U, 4U},
    {0x07U, "Long-term fuel trim Bank 1", "%", 1U, PARAM_DECODER_FUEL_TRIM_A, -100.0f, 99.3f, 5000U, 4U},
    {0x08U, "Short-term fuel trim Bank 2", "%", 1U, PARAM_DECODER_FUEL_TRIM_A, -100.0f, 99.3f, 1000U, 6U},
    {0x09U, "Long-term fuel trim Bank 2", "%", 1U, PARAM_DECODER_FUEL_TRIM_A, -100.0f, 99.3f, 5000U, 6U},
    {0x0AU, "Fuel pressure", "kPa", 1U, PARAM_DECODER_PRESSURE_A_TIMES_3, 0.0f, 765.0f, 1000U, 6U},
    {0x0BU, "Intake manifold absolute pressure", "kPa", 1U, PARAM_DECODER_MAP_KPA, 0.0f, 255.0f, 250U, 4U},
    {0x0CU, "Engine speed", "rpm", 2U, PARAM_DECODER_RPM_AB_DIV_4, 0.0f, 16383.75f, 100U, 0U},
    {0x0DU, "Vehicle speed", "km/h", 1U, PARAM_DECODER_SPEED_KMH, 0.0f, 255.0f, 250U, 1U},
    {0x0EU, "Ignition timing advance", "deg", 1U, PARAM_DECODER_IGNITION_A_DIV_2_MINUS_64, -64.0f, 63.5f, 500U, 5U},
    {0x0FU, "Intake air temperature", "C", 1U, PARAM_DECODER_TEMPERATURE_A_MINUS_40, -40.0f, 215.0f, 1000U, 5U},
    {0x10U, "Mass air flow", "g/s", 2U, PARAM_DECODER_MAF_AB_DIV_100, 0.0f, 655.35f, 500U, 4U},
    {0x11U, "Throttle position", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 250U, 2U},
    {0x22U, "Fuel rail pressure", "kPa", 2U, PARAM_DECODER_FUEL_RAIL_PRESSURE_AB, 0.0f, 5176.8f, 1000U, 6U},
    {0x23U, "Fuel rail gauge pressure", "kPa", 2U, PARAM_DECODER_PRESSURE_AB_TIMES_10, 0.0f, 655350.0f, 1000U, 6U},
    {0x24U, "Wideband lambda S1", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 4U},
    {0x25U, "Wideband lambda S2", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 5U},
    {0x26U, "Wideband lambda S3", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 6U},
    {0x27U, "Wideband lambda S4", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 7U},
    {0x28U, "Wideband lambda S5", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 5U},
    {0x29U, "Wideband lambda S6", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 6U},
    {0x2AU, "Wideband lambda S7", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 7U},
    {0x2BU, "Wideband lambda S8", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB, 0.0f, 2.0f, 500U, 7U},
    {0x2CU, "Commanded EGR", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 1000U, 6U},
    {0x2DU, "EGR error", "%", 1U, PARAM_DECODER_EGR_ERROR_A, -100.0f, 99.3f, 1000U, 6U},
    {0x2EU, "Evaporative purge", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 1000U, 7U},
    {0x2FU, "Fuel tank level input", "%", 1U, PARAM_DECODER_FUEL_LEVEL_PERCENT, 0.0f, 100.0f, 30000U, 7U},
    {0x34U, "Wideband lambda S1 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 4U},
    {0x35U, "Wideband lambda S2 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 5U},
    {0x36U, "Wideband lambda S3 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 6U},
    {0x37U, "Wideband lambda S4 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 7U},
    {0x38U, "Wideband lambda S5 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 5U},
    {0x39U, "Wideband lambda S6 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 6U},
    {0x3AU, "Wideband lambda S7 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 7U},
    {0x3BU, "Wideband lambda S8 (I)", "lambda", 4U, PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB, 0.0f, 2.0f, 500U, 7U},
    {0x3CU, "Catalyst temperature B1S1", "C", 2U, PARAM_DECODER_CATALYST_TEMP_AB_DIV_10_MINUS_40, -40.0f, 6513.5f, 5000U, 7U},
    {0x3DU, "Catalyst temperature B2S1", "C", 2U, PARAM_DECODER_CATALYST_TEMP_AB_DIV_10_MINUS_40, -40.0f, 6513.5f, 5000U, 7U},
    {0x3EU, "Catalyst temperature B1S2", "C", 2U, PARAM_DECODER_CATALYST_TEMP_AB_DIV_10_MINUS_40, -40.0f, 6513.5f, 5000U, 7U},
    {0x3FU, "Catalyst temperature B2S2", "C", 2U, PARAM_DECODER_CATALYST_TEMP_AB_DIV_10_MINUS_40, -40.0f, 6513.5f, 5000U, 7U},
    {0x42U, "Control module voltage", "V", 2U, PARAM_DECODER_VOLTAGE_AB_DIV_1000, 0.0f, 65.535f, 2000U, 6U},
    {0x43U, "Absolute engine load", "%", 2U, PARAM_DECODER_ABSOLUTE_LOAD_AB, 0.0f, 25700.0f, 500U, 4U},
    {0x44U, "Commanded equivalence ratio", "ratio", 2U, PARAM_DECODER_EQUIVALENCE_RATIO_AB, 0.0f, 2.0f, 1000U, 6U},
    {0x45U, "Relative throttle position", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 500U, 5U},
    {0x46U, "Ambient air temperature", "C", 1U, PARAM_DECODER_TEMPERATURE_A_MINUS_40, -40.0f, 215.0f, 30000U, 7U},
    {0x47U, "Absolute throttle position B", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 500U, 5U},
    {0x48U, "Absolute throttle position C", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 500U, 5U},
    {0x49U, "Accelerator pedal position D", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 250U, 5U},
    {0x4BU, "Accelerator pedal position F", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 250U, 5U},
    {0x4CU, "Commanded throttle actuator", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 500U, 5U},
    {0x52U, "Ethanol fuel percentage", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 30000U, 7U},
    {0x53U, "Absolute evaporative pressure", "kPa", 2U, PARAM_DECODER_EVAP_PRESSURE_AB, 0.0f, 327.675f, 5000U, 7U},
    {0x5AU, "Relative accelerator pedal position", "%", 1U, PARAM_DECODER_PERCENT_A, 0.0f, 100.0f, 500U, 5U},
    {0x5CU, "Engine oil temperature", "C", 1U, PARAM_DECODER_TEMPERATURE_A_MINUS_40, -40.0f, 215.0f, 2000U, 7U},
    {0x5DU, "Fuel injection timing", "deg", 2U, PARAM_DECODER_INJECTION_TIMING_AB, -210.0f, 301.992f, 1000U, 6U},
    {0x5EU, "Engine fuel rate", "L/h", 2U, PARAM_DECODER_FUEL_RATE_AB, 0.0f, 3276.75f, 1000U, 6U},
    {0x62U, "Actual engine percent torque", "%", 1U, PARAM_DECODER_TORQUE_PERCENT_A_MINUS_125, -125.0f, 130.0f, 250U, 6U},
    {0x63U, "Engine reference torque", "Nm", 2U, PARAM_DECODER_TORQUE_REFERENCE_AB, 0.0f, 65535.0f, 30000U, 7U},
    {0x6DU, "Fuel rail pressure A (ctrl)", "kPa", 11U, PARAM_DECODER_FUEL_RAIL_PRESSURE_CONTROL_A, 0.0f, 655350.0f, 500U, 4U},
    {0x70U, "Boost pressure A (ctrl)", "kPa", 10U, PARAM_DECODER_BOOST_PRESSURE_CONTROL_A, 0.0f, 2047.96875f, 250U, 3U},
    {0x73U, "Exhaust pressure B1", "kPa", 5U, PARAM_DECODER_EXHAUST_PRESSURE_BANKS, 0.0f, 655.35f, 1000U, 5U},
    {0x74U, "Turbocharger RPM", "rpm", 2U, PARAM_DECODER_TURBO_RPM_AB_DIV_4, 0.0f, 16383.75f, 1000U, 6U},
    {0x77U, "Charge air cooler temp (hottest)", "C", 5U, PARAM_DECODER_CACT_MAX_SUPPORTED_SENSOR, -40.0f, 215.0f, 1000U, 5U},
    {0x78U, "EGT bank 1 (hottest)", "C", 9U, PARAM_DECODER_EGT_MAX_SUPPORTED_SENSOR, -40.0f, 6513.5f, 500U, 4U},
    {0x79U, "EGT bank 2 (hottest)", "C", 9U, PARAM_DECODER_EGT_MAX_SUPPORTED_SENSOR, -40.0f, 6513.5f, 500U, 4U},
    {0x84U, "Intake manifold surface temperature", "C", 1U, PARAM_DECODER_TEMPERATURE_A_MINUS_40, -40.0f, 215.0f, 2000U, 5U},
    {0xA1U, "Driver demand engine torque", "%", 1U, PARAM_DECODER_TORQUE_PERCENT_A_MINUS_125, -125.0f, 130.0f, 250U, 6U},
    {0xA2U, "Actual engine torque", "%", 1U, PARAM_DECODER_TORQUE_PERCENT_A_MINUS_125, -125.0f, 130.0f, 250U, 6U},
    {0xA3U, "Engine reference torque", "Nm", 2U, PARAM_DECODER_TORQUE_REFERENCE_AB, 0.0f, 65535.0f, 30000U, 7U},
    {0xA4U, "Transmission actual gear ratio", "ratio", 4U, PARAM_DECODER_TRANSMISSION_GEAR_RATIO, 0.0f, 65.535f, 500U, 5U},
};

typedef struct {
    uint32_t id;
    bool extended;
    bool used;
    uint8_t known_pages[8];
    uint8_t supported[32];
    parameter_value_t values[sizeof(CATALOG) / sizeof(CATALOG[0])];
} ecu_parameters_t;

static ecu_parameters_t s_ecus[PARAMETER_MANAGER_MAX_ECUS];
static parameter_value_t s_global_timeouts[sizeof(CATALOG) / sizeof(CATALOG[0])];
static uint32_t s_effective_interval_ms[256];
static portMUX_TYPE s_interval_lock = portMUX_INITIALIZER_UNLOCKED;

static int catalog_index(uint8_t pid);

static int find_ecu(uint32_t ecu_id, bool extended_id, bool create)
{
    int unused = -1;
    for (size_t i = 0; i < PARAMETER_MANAGER_MAX_ECUS; ++i) {
        if (s_ecus[i].used && s_ecus[i].id == ecu_id &&
            s_ecus[i].extended == extended_id) return (int)i;
        if (!s_ecus[i].used && unused < 0) unused = (int)i;
    }
    if (!create || unused < 0) return -1;
    s_ecus[unused].used = true;
    s_ecus[unused].id = ecu_id;
    s_ecus[unused].extended = extended_id;
    return unused;
}

static int catalog_index(uint8_t pid)
{
    for (size_t i = 0; i < sizeof(CATALOG) / sizeof(CATALOG[0]); ++i) {
        if (CATALOG[i].pid == pid) return (int)i;
    }
    return -1;
}

void parameter_manager_init(void)
{
    memset(s_ecus, 0, sizeof(s_ecus));
    memset(s_global_timeouts, 0, sizeof(s_global_timeouts));
    portENTER_CRITICAL(&s_interval_lock);
    memset(s_effective_interval_ms, 0, sizeof(s_effective_interval_ms));
    portEXIT_CRITICAL(&s_interval_lock);
}

const parameter_descriptor_t *parameter_manager_catalog(size_t *count)
{
    if (count != NULL) *count = sizeof(CATALOG) / sizeof(CATALOG[0]);
    return CATALOG;
}

esp_err_t parameter_manager_record_supported_page(uint32_t ecu_id, bool extended_id,
                                                  uint8_t base_pid,
                                                  const uint8_t bitmap[4])
{
    if (bitmap == NULL || (base_pid & 0x1FU) != 0U || base_pid > 0xE0U) {
        return ESP_ERR_INVALID_ARG;
    }
    int index = find_ecu(ecu_id, extended_id, true);
    if (index < 0) return ESP_ERR_NO_MEM;

    const uint8_t page = (uint8_t)(base_pid / 0x20U);
    s_ecus[index].known_pages[page] = 1U;
    for (uint8_t bit = 0; bit < 32U; ++bit) {
        const uint16_t pid_value = (uint16_t)base_pid + bit + 1U;
        if (pid_value > 0xFFU) continue;
        const uint8_t pid = (uint8_t)pid_value;
        const bool supported = (bitmap[bit / 8U] & (uint8_t)(0x80U >> (bit % 8U))) != 0U;
        if (supported) s_ecus[index].supported[pid / 8U] |= (uint8_t)(1U << (pid % 8U));
        else s_ecus[index].supported[pid / 8U] &= (uint8_t)~(1U << (pid % 8U));
        const int descriptor_index = catalog_index(pid);
        if (supported && descriptor_index < 0 && bit != 31U &&
            pid != 0x1CU && pid != 0x51U) {
            ESP_LOGW(TAG, "ECU 0x%0*lX supports standard PID 0x%02X; decoder not implemented",
                     extended_id ? 8 : 3, (unsigned long)ecu_id, pid);
        }
        if (descriptor_index >= 0) {
            parameter_value_t *value = &s_ecus[index].values[descriptor_index];
            if (!supported && value->validity != PARAM_VALIDITY_VALID &&
                value->validity != PARAM_VALIDITY_AGING &&
                value->validity != PARAM_VALIDITY_STALE) {
                value->validity = PARAM_VALIDITY_UNSUPPORTED;
                value->pid = pid;
                value->ecu_id = ecu_id;
                value->extended_id = extended_id;
            } else if (supported && value->validity == PARAM_VALIDITY_UNSUPPORTED) {
                value->validity = PARAM_VALIDITY_UNAVAILABLE;
            }
        }
    }
    ESP_LOGI(TAG, "PID bitmap cached ECU=%s:0x%0*lX page=0x%02X continuation=%s RAW=[%02X %02X %02X %02X]",
         extended_id ? "EXT" : "STD", extended_id ? 8 : 3,
         (unsigned long)ecu_id, base_pid,
         parameter_manager_page_has_continuation(bitmap) ? "yes" : "no",
         bitmap[0], bitmap[1], bitmap[2], bitmap[3]);
    return ESP_OK;
}

bool parameter_manager_page_has_continuation(const uint8_t bitmap[4])
{
    return bitmap != NULL && (bitmap[3] & 0x01U) != 0U;
}

bool parameter_manager_pid_support_known(uint32_t ecu_id, bool extended_id,
                                         uint8_t pid)
{
    int index = find_ecu(ecu_id, extended_id, false);
    if (index < 0) return false;
    const uint8_t page = (uint8_t)(pid / 0x20U);
    return (s_ecus[index].known_pages[page] != 0U);
}

bool parameter_manager_pid_supported(uint32_t ecu_id, bool extended_id,
                                     uint8_t pid)
{
    int index = find_ecu(ecu_id, extended_id, false);
    if (index < 0 || pid == 0U) return false;
    return (s_ecus[index].supported[pid / 8U] & (uint8_t)(1U << (pid % 8U))) != 0U;
}

bool parameter_manager_any_ecu_supports(uint8_t pid)
{
    for (size_t i = 0; i < PARAMETER_MANAGER_MAX_ECUS; ++i) {
        if (s_ecus[i].used && parameter_manager_pid_supported(s_ecus[i].id,
                                                               s_ecus[i].extended,
                                                               pid)) return true;
    }
    return false;
}

static uint16_t read_u16(const uint8_t *data)
{
    return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static uint32_t read_u32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | data[3];
}

esp_err_t parameter_manager_decode_obd(uint32_t ecu_id, bool extended_id,
                                       uint8_t pid, const uint8_t *data,
                                       size_t length, int64_t timestamp_us,
                                       parameter_value_t *value)
{
    if (data == NULL || value == NULL) return ESP_ERR_INVALID_ARG;
    const int index = catalog_index(pid);
    if (index < 0) return ESP_ERR_NOT_SUPPORTED;
    const parameter_descriptor_t *descriptor = &CATALOG[index];
    if (length != descriptor->response_length || length > sizeof(value->raw)) {
        return ESP_ERR_INVALID_SIZE;
    }

    float decoded;
    float secondary_decoded = 0.0f;
    bool secondary_valid = false;
    switch (descriptor->decoder) {
    case PARAM_DECODER_PERCENT_A:
    case PARAM_DECODER_ETHANOL_PERCENT_A:
        decoded = (float)data[0] * 100.0f / 255.0f;
        break;
    case PARAM_DECODER_PRESSURE_A_TIMES_3:
        decoded = (float)data[0] * 3.0f;
        break;
    case PARAM_DECODER_FUEL_TRIM_A:
    case PARAM_DECODER_EGR_ERROR_A:
        decoded = ((float)data[0] - 128.0f) * 100.0f / 128.0f;
        break;
    case PARAM_DECODER_COOLANT_A_MINUS_40:
    case PARAM_DECODER_TEMPERATURE_A_MINUS_40:
        decoded = (float)data[0] - 40.0f;
        break;
    case PARAM_DECODER_MAP_KPA:
    case PARAM_DECODER_SPEED_KMH:
    case PARAM_DECODER_FUEL_LEVEL_PERCENT:
        decoded = (descriptor->decoder == PARAM_DECODER_FUEL_LEVEL_PERCENT)
            ? (float)data[0] * 100.0f / 255.0f : (float)data[0];
        break;
    case PARAM_DECODER_RPM_AB_DIV_4:
        decoded = (float)read_u16(data) / 4.0f;
        break;
    case PARAM_DECODER_MAF_AB_DIV_100:
        decoded = (float)read_u16(data) / 100.0f;
        break;
    case PARAM_DECODER_IGNITION_A_DIV_2_MINUS_64:
        decoded = (float)data[0] / 2.0f - 64.0f;
        break;
    case PARAM_DECODER_U16_AB:
    case PARAM_DECODER_DISTANCE_AB:
        decoded = (float)read_u16(data);
        break;
    case PARAM_DECODER_VOLTAGE_AB_DIV_1000:
        decoded = (float)read_u16(data) / 1000.0f;
        break;
    case PARAM_DECODER_CATALYST_TEMP_AB_DIV_10_MINUS_40:
        decoded = (float)read_u16(data) / 10.0f - 40.0f;
        break;
    case PARAM_DECODER_TORQUE_PERCENT_A_MINUS_125:
        decoded = (float)data[0] - 125.0f;
        break;
    case PARAM_DECODER_TORQUE_REFERENCE_AB:
        decoded = (float)read_u16(data);
        break;
    case PARAM_DECODER_FUEL_RAIL_PRESSURE_AB:
        decoded = (float)read_u16(data) * 0.079f;
        break;
    case PARAM_DECODER_ABSOLUTE_LOAD_AB:
        decoded = (float)read_u16(data) * 100.0f / 255.0f;
        break;
    case PARAM_DECODER_EQUIVALENCE_RATIO_AB:
        decoded = (float)read_u16(data) * 2.0f / 65536.0f;
        break;
    case PARAM_DECODER_INJECTION_TIMING_AB:
        decoded = (float)read_u16(data) / 128.0f - 210.0f;
        break;
    case PARAM_DECODER_FUEL_RATE_AB:
        decoded = (float)read_u16(data) * 0.05f;
        break;
    case PARAM_DECODER_TURBO_RPM_AB_DIV_4:
        decoded = (float)read_u16(data) / 4.0f;
        break;
    case PARAM_DECODER_ODOMETER_ABCD_DIV_10:
        decoded = (float)read_u32(data) / 10.0f;
        break;
    case PARAM_DECODER_EVAP_PRESSURE_AB:
        decoded = (float)read_u16(data) / 200.0f;
        break;
    case PARAM_DECODER_PRESSURE_AB_TIMES_10:
        decoded = (float)read_u16(data) * 10.0f;
        break;
    case PARAM_DECODER_WIDEBAND_LAMBDA_VOLTAGE_AB:
        decoded = (float)read_u16(data) * (2.0f / 65536.0f);
        secondary_decoded = (float)read_u16(&data[2]) * (8.0f / 65536.0f);
        secondary_valid = true;
        break;
    case PARAM_DECODER_WIDEBAND_LAMBDA_CURRENT_AB:
        decoded = (float)read_u16(data) * (2.0f / 65536.0f);
        secondary_decoded = (float)read_u16(&data[2]) / 256.0f - 128.0f;
        secondary_valid = true;
        break;
    case PARAM_DECODER_FUEL_RAIL_PRESSURE_CONTROL_A:
    case PARAM_DECODER_BOOST_PRESSURE_CONTROL_A: {
        const bool rail = descriptor->decoder == PARAM_DECODER_FUEL_RAIL_PRESSURE_CONTROL_A;
        const float scale = rail ? 10.0f : (1.0f / 32.0f);
        const bool commanded = (data[0] & 0x01U) != 0U;
        const bool actual = (data[0] & 0x02U) != 0U;
        if (!commanded && !actual) return ESP_ERR_INVALID_RESPONSE;
        const float commanded_value = (float)read_u16(&data[1]) * scale;
        const float actual_value = (float)read_u16(&data[3]) * scale;
        decoded = actual ? actual_value : commanded_value;
        if (actual && commanded) {
            secondary_decoded = commanded_value;
            secondary_valid = true;
        }
        break;
    }
    case PARAM_DECODER_EGT_MAX_SUPPORTED_SENSOR: {
        bool found_sensor = false;
        decoded = 0.0f;
        for (uint8_t sensor = 0U; sensor < 4U; ++sensor) {
            if ((data[0] & (uint8_t)(1U << sensor)) == 0U) continue;
            const float temperature = (float)read_u16(&data[1U + sensor * 2U]) / 10.0f - 40.0f;
            if (!found_sensor || temperature > decoded) decoded = temperature;
            found_sensor = true;
        }
        if (!found_sensor) return ESP_ERR_INVALID_RESPONSE;
        break;
    }
    case PARAM_DECODER_CACT_MAX_SUPPORTED_SENSOR: {
        bool found_sensor = false;
        decoded = 0.0f;
        for (uint8_t sensor = 0U; sensor < 4U; ++sensor) {
            if ((data[0] & (uint8_t)(1U << sensor)) == 0U) continue;
            const float temperature = (float)data[1U + sensor] - 40.0f;
            if (!found_sensor || temperature > decoded) decoded = temperature;
            found_sensor = true;
        }
        if (!found_sensor) return ESP_ERR_INVALID_RESPONSE;
        break;
    }
    case PARAM_DECODER_TRANSMISSION_GEAR_RATIO:
        if ((data[0] & 0x02U) == 0U) return ESP_ERR_INVALID_RESPONSE;
        decoded = (float)read_u16(&data[2]) / 1000.0f;
        break;
    case PARAM_DECODER_EXHAUST_PRESSURE_BANKS: {
        const bool bank1 = (data[0] & 0x01U) != 0U;
        const bool bank2 = (data[0] & 0x02U) != 0U;
        if (!bank1 && !bank2) return ESP_ERR_INVALID_RESPONSE;
        decoded = (float)read_u16(&data[bank1 ? 1U : 3U]) / 100.0f;
        if (bank1 && bank2) {
            secondary_decoded = (float)read_u16(&data[3]) / 100.0f;
            secondary_valid = true;
        }
        break;
    }
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (decoded < descriptor->minimum || decoded > descriptor->maximum) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    int ecu_index = find_ecu(ecu_id, extended_id, true);
    if (ecu_index < 0) return ESP_ERR_NO_MEM;
    *value = (parameter_value_t) {
        .ecu_id = ecu_id,
        .extended_id = extended_id,
        .pid = pid,
        .raw_length = (uint8_t)length,
        .value = decoded,
        .secondary_value = secondary_decoded,
        .secondary_valid = secondary_valid,
        .timestamp_us = timestamp_us,
        .validity = PARAM_VALIDITY_VALID,
    };
    memcpy(value->raw, data, length);
    s_ecus[ecu_index].values[index] = *value;
    return ESP_OK;
}

void parameter_manager_record_timeout(uint8_t pid, int64_t timestamp_us)
{
    const int index = catalog_index(pid);
    if (index < 0) return;
    s_global_timeouts[index] = (parameter_value_t) {
        .pid = pid,
        .timestamp_us = timestamp_us,
        .validity = PARAM_VALIDITY_TIMEOUT,
    };
}

void parameter_manager_set_effective_interval(uint8_t pid, uint32_t interval_ms)
{
    const int index = catalog_index(pid);
    if (index < 0) return;
    if (interval_ms == 0U) interval_ms = CATALOG[index].update_period_ms;
    portENTER_CRITICAL(&s_interval_lock);
    s_effective_interval_ms[pid] = interval_ms;
    portEXIT_CRITICAL(&s_interval_lock);
}

uint32_t parameter_manager_effective_interval_ms(uint8_t pid)
{
    const int index = catalog_index(pid);
    if (index < 0) return 1000U;
    portENTER_CRITICAL(&s_interval_lock);
    const uint32_t interval_ms = s_effective_interval_ms[pid];
    portEXIT_CRITICAL(&s_interval_lock);
    return interval_ms > 0U ? interval_ms : CATALOG[index].update_period_ms;
}

void parameter_manager_mark_stale(int64_t now_us)
{
    for (size_t ecu = 0; ecu < PARAMETER_MANAGER_MAX_ECUS; ++ecu) {
        if (!s_ecus[ecu].used) continue;
        for (size_t i = 0; i < sizeof(CATALOG) / sizeof(CATALOG[0]); ++i) {
            parameter_value_t *value = &s_ecus[ecu].values[i];
            if (value->validity != PARAM_VALIDITY_VALID &&
                value->validity != PARAM_VALIDITY_AGING &&
                value->validity != PARAM_VALIDITY_STALE) continue;
            const int64_t age_us = now_us - value->timestamp_us;
            const uint32_t interval_ms =
                parameter_manager_effective_interval_ms(CATALOG[i].pid);
            value->validity = age_us >= parameter_stale_after_us(interval_ms)
                ? PARAM_VALIDITY_STALE
                : age_us >= parameter_aging_after_us(interval_ms)
                    ? PARAM_VALIDITY_AGING : PARAM_VALIDITY_VALID;
        }
    }
}

bool parameter_manager_get_value(uint32_t ecu_id, bool extended_id, uint8_t pid,
                                 parameter_value_t *value)
{
    if (value == NULL) return false;
    const int ecu_index = find_ecu(ecu_id, extended_id, false);
    const int index = catalog_index(pid);
    if (ecu_index < 0 || index < 0) return false;
    *value = s_ecus[ecu_index].values[index];
    return value->validity != PARAM_VALIDITY_UNAVAILABLE;
}

bool parameter_manager_get_latest_value(uint8_t pid, parameter_value_t *value)
{
    if (value == NULL) return false;
    const int catalog_entry = catalog_index(pid);
    if (catalog_entry < 0) return false;

    const parameter_value_t *timeout = &s_global_timeouts[catalog_entry];
    bool found = timeout->validity == PARAM_VALIDITY_TIMEOUT;
    if (found) *value = *timeout;
    for (size_t ecu = 0; ecu < PARAMETER_MANAGER_MAX_ECUS; ++ecu) {
        if (!s_ecus[ecu].used) continue;
        const parameter_value_t *candidate = &s_ecus[ecu].values[catalog_entry];
        if (candidate->validity == PARAM_VALIDITY_UNAVAILABLE ||
            candidate->validity == PARAM_VALIDITY_UNSUPPORTED) continue;
        if (!found || candidate->timestamp_us > value->timestamp_us) {
            *value = *candidate;
            found = true;
        }
    }
    return found;
}

const char *parameter_manager_validity_name(parameter_validity_t validity)
{
    switch (validity) {
    case PARAM_VALIDITY_VALID: return "VALID";
    case PARAM_VALIDITY_AGING: return "AGING";
    case PARAM_VALIDITY_UNSUPPORTED: return "UNSUPPORTED";
    case PARAM_VALIDITY_TIMEOUT: return "TIMEOUT";
    case PARAM_VALIDITY_STALE: return "STALE";
    case PARAM_VALIDITY_INVALID: return "INVALID";
    case PARAM_VALIDITY_UNAVAILABLE:
    default: return "UNAVAILABLE";
    }
}

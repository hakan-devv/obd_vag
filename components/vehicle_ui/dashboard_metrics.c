#include "dashboard_metrics.h"

#include <math.h>
#include <string.h>

float dashboard_display_value(float value, const char *unit)
{
    return unit != NULL && strcmp(unit, "kPa") == 0 ? value / 100.0f : value;
}

const char *dashboard_display_unit(const char *unit)
{
    return unit != NULL && strcmp(unit, "kPa") == 0 ? "bar" : unit;
}

float dashboard_gauge_pressure_kpa(float manifold_absolute_kpa,
                                   float barometric_kpa)
{
    return manifold_absolute_kpa - barometric_kpa;
}

bool dashboard_is_voltage_did(uint16_t did, const char *name, const char *unit)
{
    return did == 0xF442U && name != NULL && unit != NULL &&
           strcmp(unit, "V") == 0 &&
           (strcmp(name, "Control module voltage") == 0 ||
            strcmp(name, "Control module / terminal 30 voltage") == 0);
}

dashboard_oil_source_t dashboard_oil_source(bool pid_supported, bool pid_fresh,
                                             bool did_fresh)
{
    if (pid_supported) return pid_fresh ? DASHBOARD_OIL_PID : DASHBOARD_OIL_UNAVAILABLE;
    return did_fresh ? DASHBOARD_OIL_DID_CANDIDATE : DASHBOARD_OIL_UNAVAILABLE;
}

dashboard_bar_t dashboard_bar_for_pid(uint8_t pid, float value, bool valid,
                                      float minimum, float maximum)
{
    dashboard_bar_t result = {0U, 0x8894A6U, false};
    if (!valid || !isfinite(value)) {
        return result;
    }

    float warning = 0.0f;
    float critical = 0.0f;
    float flash = 0.0f;
    bool has_visual_thresholds = true;
    switch (pid) {
    case 0x0CU:
        minimum = 0.0f; maximum = 8000.0f;
        warning = 3100.0f; critical = 3600.0f; flash = 4800.0f;
        break;
    case 0x05U:
        minimum = 40.0f; maximum = 125.0f;
        warning = 105.0f; critical = 115.0f; flash = 120.0f;
        break;
    case 0x5CU:
        minimum = 40.0f; maximum = 150.0f;
        warning = 120.0f; critical = 135.0f; flash = 145.0f;
        break;
    case 0x0FU:
        minimum = -20.0f; maximum = 100.0f;
        warning = 60.0f; critical = 80.0f; flash = 90.0f;
        break;
    case 0x78U:
    case 0x79U:
        minimum = 0.0f; maximum = 1000.0f;
        warning = 700.0f; critical = 850.0f; flash = 950.0f;
        break;
    case 0x0BU:
        minimum = 0.0f; maximum = 255.0f;
        warning = 180.0f; critical = 230.0f; flash = 250.0f;
        break;
    case 0x70U:
        minimum = 0.0f; maximum = 300.0f;
        warning = 200.0f; critical = 260.0f; flash = 300.0f;
        break;
    default:
        has_visual_thresholds = false;
        break;
    }

    if (!isfinite(minimum) || !isfinite(maximum) || maximum <= minimum) {
        return result;
    }
    float fraction = (value - minimum) / (maximum - minimum);
    if (fraction < 0.0f) {
        fraction = 0.0f;
    } else if (fraction > 1.0f) {
        fraction = 1.0f;
    }
    result.percent = (uint8_t)(fraction * 100.0f + 0.5f);
    if (has_visual_thresholds) {
        result.color = value >= critical ? 0xF03524U :
                       value >= warning ? 0xFF881FU : 0xFFFFFFU;
        result.blink = value >= flash;
    }
    return result;
}

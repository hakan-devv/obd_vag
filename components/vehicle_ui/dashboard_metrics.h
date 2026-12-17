#ifndef DASHBOARD_METRICS_H
#define DASHBOARD_METRICS_H

#include <stdbool.h>
#include <stdint.h>

bool dashboard_is_voltage_did(uint16_t did, const char *name, const char *unit);
float dashboard_display_value(float value, const char *unit);
const char *dashboard_display_unit(const char *unit);
float dashboard_gauge_pressure_kpa(float manifold_absolute_kpa,
                                   float barometric_kpa);

typedef enum {
    DASHBOARD_OIL_UNAVAILABLE = 0,
    DASHBOARD_OIL_PID,
    DASHBOARD_OIL_DID_CANDIDATE,
} dashboard_oil_source_t;

dashboard_oil_source_t dashboard_oil_source(bool pid_supported, bool pid_fresh,
                                             bool did_fresh);

typedef struct {
    uint8_t percent;
    uint32_t color;
    bool blink;
} dashboard_bar_t;

dashboard_bar_t dashboard_bar_for_pid(uint8_t pid, float value, bool valid,
                                      float minimum, float maximum);

#endif

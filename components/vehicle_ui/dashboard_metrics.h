#ifndef DASHBOARD_METRICS_H
#define DASHBOARD_METRICS_H

#include <stdbool.h>
#include <stdint.h>

bool dashboard_is_voltage_did(uint16_t did, const char *name, const char *unit);
float dashboard_display_value(float value, const char *unit);
const char *dashboard_display_unit(const char *unit);

typedef struct {
    uint8_t percent;
    uint32_t color;
    bool blink;
} dashboard_bar_t;

dashboard_bar_t dashboard_bar_for_pid(uint8_t pid, float value, bool valid,
                                      float minimum, float maximum);

#endif

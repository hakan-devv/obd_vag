#include <assert.h>
#include <math.h>
#include <string.h>

#include "../dashboard_metrics.h"

int main(void)
{
    assert(dashboard_oil_source(true, true, true) == DASHBOARD_OIL_PID);
    assert(dashboard_oil_source(true, false, true) == DASHBOARD_OIL_UNAVAILABLE);
    assert(dashboard_oil_source(false, false, true) == DASHBOARD_OIL_DID_CANDIDATE);
    assert(dashboard_oil_source(false, false, false) == DASHBOARD_OIL_UNAVAILABLE);
    assert(dashboard_display_value(250.0f, "kPa") == 2.5f);
    assert(strcmp(dashboard_display_unit("kPa"), "bar") == 0);
    assert(dashboard_display_value(250.0f, "bar") == 250.0f);
    assert(dashboard_gauge_pressure_kpa(250.0f, 100.0f) == 150.0f);
    assert(dashboard_display_value(
               dashboard_gauge_pressure_kpa(250.0f, 100.0f), "kPa") == 1.5f);
    dashboard_bar_t rpm = dashboard_bar_for_pid(0x0CU, 3249.0f, true, 0.0f, 16383.75f);
    assert(rpm.color == 0xFFFFFFU && !rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 3250.0f, true, 0.0f, 16383.75f);
    assert(rpm.color == 0xFF881FU && !rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 4100.0f, true, 0.0f, 16383.75f);
    assert(rpm.color == 0xF03524U && !rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 4999.0f, true, 0.0f, 16383.75f);
    assert(rpm.color == 0xF03524U && !rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 5000.0f, true, 0.0f, 16383.75f);
    assert(rpm.percent == 63U && rpm.color == 0xF03524U && rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 5300.0f, true, 0.0f, 16383.75f);
    assert(rpm.percent == 66U && rpm.color == 0xF03524U && rpm.blink);
    rpm = dashboard_bar_for_pid(0x0CU, 8000.0f, true, 0.0f, 16383.75f);
    assert(rpm.percent == 100U);
    assert(dashboard_is_voltage_did(0xF442U, "Control module voltage", "V"));
    assert(dashboard_is_voltage_did(0xF442U, "Control module / terminal 30 voltage", "V"));
    assert(!dashboard_is_voltage_did(0xF442U, "Knock sensor voltage", "V"));
    assert(!dashboard_is_voltage_did(0xF442U, "Control module voltage", "mV"));
    assert(!dashboard_is_voltage_did(0x1234U, "Control module voltage", "V"));

    dashboard_bar_t bar = dashboard_bar_for_pid(0x05U, 95.0f, true, -40.0f, 215.0f);
    assert(bar.percent == 65U && bar.color == 0xFFFFFFU && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, 104.9f, true, -40.0f, 215.0f);
    assert(bar.color == 0xFFFFFFU && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, 105.0f, true, -40.0f, 215.0f);
    assert(bar.color == 0xFF881FU && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, 115.0f, true, -40.0f, 215.0f);
    assert(bar.color == 0xF03524U && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, 120.0f, true, -40.0f, 215.0f);
    assert(bar.color == 0xF03524U && bar.blink);
    bar = dashboard_bar_for_pid(0x5CU, 145.0f, true, -40.0f, 215.0f);
    assert(bar.blink && bar.color == 0xF03524U);
    bar = dashboard_bar_for_pid(0x78U, 642.0f, true, -40.0f, 6513.5f);
    assert(bar.percent == 64U && bar.color == 0xFFFFFFU && !bar.blink);
    bar = dashboard_bar_for_pid(0x0FU, 90.0f, true, -40.0f, 215.0f);
    assert(bar.blink && bar.color == 0xF03524U);
    bar = dashboard_bar_for_pid(0x70U, 300.0f, true, 0.0f, 2047.0f);
    assert(bar.percent == 100U && bar.blink);
    bar = dashboard_bar_for_pid(0x04U, 50.0f, true, 0.0f, 100.0f);
    assert(bar.percent == 50U && bar.color == 0x8894A6U && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, NAN, true, -40.0f, 215.0f);
    assert(bar.percent == 0U && !bar.blink);
    bar = dashboard_bar_for_pid(0x05U, 140.0f, false, -40.0f, 215.0f);
    assert(bar.percent == 0U && !bar.blink);
    bar = dashboard_bar_for_pid(0x04U, 3.0f, true, 1.0f, 1.0f);
    assert(bar.percent == 0U && !bar.blink);
    return 0;
}

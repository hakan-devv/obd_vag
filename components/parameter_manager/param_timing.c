#include "param_timing.h"

#define PARAM_TIMING_DEFAULT_INTERVAL_MS 1000LL
#define PARAM_AGING_INTERVAL_MULTIPLIER 3LL
#define PARAM_AGING_INTERVAL_OFFSET_MS 1500LL
#define PARAM_AGING_MAX_EXTRA_MS 5000LL
#define PARAM_STALE_MIN_MS 8000LL
#define PARAM_STALE_INTERVAL_MULTIPLIER 5LL
#define PARAM_STALE_INTERVAL_OFFSET_MS 3000LL
#define PARAM_STALE_MAX_EXTRA_MS 15000LL

static int64_t effective_interval_ms(uint32_t interval_ms)
{
    return interval_ms > 0U ? (int64_t)interval_ms
                            : PARAM_TIMING_DEFAULT_INTERVAL_MS;
}

int64_t parameter_aging_after_us(uint32_t effective_interval_ms_value)
{
    const int64_t interval_ms = effective_interval_ms(effective_interval_ms_value);
    int64_t after_ms = PARAM_AGING_INTERVAL_MULTIPLIER * interval_ms +
                       PARAM_AGING_INTERVAL_OFFSET_MS;
    const int64_t cap_ms = interval_ms + PARAM_AGING_MAX_EXTRA_MS;
    if (after_ms > cap_ms) after_ms = cap_ms;
    return after_ms * 1000LL;
}

int64_t parameter_stale_after_us(uint32_t effective_interval_ms_value)
{
    const int64_t interval_ms = effective_interval_ms(effective_interval_ms_value);
    int64_t after_ms = PARAM_STALE_INTERVAL_MULTIPLIER * interval_ms +
                       PARAM_STALE_INTERVAL_OFFSET_MS;
    const int64_t cap_ms = interval_ms + PARAM_STALE_MAX_EXTRA_MS;
    if (after_ms > cap_ms) after_ms = cap_ms;
    if (after_ms < PARAM_STALE_MIN_MS) after_ms = PARAM_STALE_MIN_MS;
    return after_ms * 1000LL;
}

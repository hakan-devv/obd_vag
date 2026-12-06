#ifndef PARAM_TIMING_H
#define PARAM_TIMING_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int64_t parameter_aging_after_us(uint32_t effective_interval_ms);
int64_t parameter_stale_after_us(uint32_t effective_interval_ms);

#ifdef __cplusplus
}
#endif

#endif

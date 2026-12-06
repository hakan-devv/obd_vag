#ifndef CAN_DRIVER_TEST_H
#define CAN_DRIVER_TEST_H

#include <stdbool.h>
#include <stdint.h>

bool can_driver_test_retry_allowed(uint32_t before_arbitration,
                                   uint32_t after_arbitration,
                                   uint32_t before_bus_errors,
                                   uint32_t after_bus_errors,
                                   bool running, unsigned attempt);

#endif

if(CONFIG_OBD_RUN_PROTOCOL_TESTS)
    idf_component_register(SRCS "obd_client.c" "pid_scheduler.c"
                           "can_discovery.c" "protocol_tests.c"
                           INCLUDE_DIRS "include"
                           PRIV_REQUIRES can_driver isotp parameter_manager uds_client
                                        oem_diagnostics vehicle_ui esp_timer log vfs heap
                                        esp_hw_support)
else()
    idf_component_register(SRCS "obd_client.c" "pid_scheduler.c"
                           "can_discovery.c"
                           INCLUDE_DIRS "include"
                           PRIV_REQUIRES can_driver isotp parameter_manager uds_client
                                        oem_diagnostics vehicle_ui esp_timer log vfs heap)
endif()

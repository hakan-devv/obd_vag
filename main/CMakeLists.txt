idf_component_register(SRCS "app_main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES can_driver obd_client vehicle_ui log uart_can_bridge)

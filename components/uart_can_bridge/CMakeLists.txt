idf_component_register(SRCS "uart_can_bridge.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES driver log can_driver obd_client)
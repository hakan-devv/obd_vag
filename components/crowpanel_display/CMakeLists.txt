idf_component_register(SRCS "crowpanel_display.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES board_config esp_driver_gpio esp_driver_i2c
                                     esp_driver_spi esp_lcd esp_lcd_touch_ft5x06
                                     esp_lvgl_port esp_timer lvgl log)

target_link_libraries(${COMPONENT_LIB} INTERFACE
                      "-Wl,--wrap=esp_lcd_panel_draw_bitmap"
                      "-Wl,--wrap=lv_display_flush_ready"
                      "-Wl,--wrap=lv_timer_handler")

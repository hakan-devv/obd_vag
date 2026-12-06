set(UI_DESIGN_DIR "${CMAKE_CURRENT_LIST_DIR}/../../ui_design/squareline_obd_vag/export_files")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${UI_DESIGN_DIR}/filelist.txt")
file(STRINGS "${UI_DESIGN_DIR}/filelist.txt" UI_EXPORT_FILES)
set(UI_EXPORT_SOURCES)
foreach(source IN LISTS UI_EXPORT_FILES)
    if(source MATCHES "\\.c$")
        list(APPEND UI_EXPORT_SOURCES "${UI_DESIGN_DIR}/${source}")
    endif()
endforeach()

idf_component_register(SRCS "vehicle_ui.c" "dashboard_metrics.c" "dashboard_icons.c" ${UI_EXPORT_SOURCES}
                       INCLUDE_DIRS "include" "${UI_DESIGN_DIR}"
                       REQUIRES parameter_manager
                       PRIV_REQUIRES board_config crowpanel_display esp_lvgl_port
                                     lvgl oem_diagnostics esp_timer log)

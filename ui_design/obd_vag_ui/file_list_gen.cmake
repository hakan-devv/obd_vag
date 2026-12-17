list(
  APPEND
  LV_EDITOR_PROJECT_SOURCES
  ${CMAKE_CURRENT_LIST_DIR}/components/metric_card_gen.c
  ${CMAKE_CURRENT_LIST_DIR}/components/telemetry_header_gen.c
  ${CMAKE_CURRENT_LIST_DIR}/obd_vag_ui_gen.c
  ${CMAKE_CURRENT_LIST_DIR}/obd_vag_ui.c
  ${CMAKE_CURRENT_LIST_DIR}/screens/home/home_gen.c)
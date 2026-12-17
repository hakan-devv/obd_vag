/**
 * @file telemetry_header_gen.h
 */

#ifndef LVGL_PRO_TELEMETRY_HEADER_GEN_H
#define LVGL_PRO_TELEMETRY_HEADER_GEN_H

#ifdef __cplusplus
extern "C" {
#endif

/*********************
 *      INCLUDES
 *********************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
    #include "lvgl.h"
#else
    #include "lvgl/lvgl.h"
#endif

#if defined(LV_USE_XML) && LV_USE_XML
    #include "lv_xml/lv_xml.h"
#endif

/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 * GLOBAL PROTOTYPES
 **********************/

lv_obj_t * telemetry_header_create(lv_obj_t * parent, const char * brand, const char * voltage, bool voltage_visible, const char * status, int32_t status_kind);
/**
 * Set the `brand` property of a telemetry_header, and notify everything bound to it.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @param brand  the new value. It is copied, so it need not stay alive
 */
void telemetry_header_set_brand(lv_obj_t * obj, const char * brand);

/**
 * Get the current `brand` property of a telemetry_header.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a telemetry_header
 */
const char * telemetry_header_get_brand(lv_obj_t * obj);

/**
 * Set the `voltage` property of a telemetry_header, and notify everything bound to it.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @param voltage  the new value. It is copied, so it need not stay alive
 */
void telemetry_header_set_voltage(lv_obj_t * obj, const char * voltage);

/**
 * Get the current `voltage` property of a telemetry_header.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a telemetry_header
 */
const char * telemetry_header_get_voltage(lv_obj_t * obj);

/**
 * Set the `voltage_visible` property of a telemetry_header, and notify everything bound to it.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @param voltage_visible  the new value
 */
void telemetry_header_set_voltage_visible(lv_obj_t * obj, int32_t voltage_visible);

/**
 * Get the current `voltage_visible` property of a telemetry_header.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @return          the current value, or 0 if `obj` is not in a telemetry_header
 */
int32_t telemetry_header_get_voltage_visible(lv_obj_t * obj);

/**
 * Set the `status` property of a telemetry_header, and notify everything bound to it.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @param status  the new value. It is copied, so it need not stay alive
 */
void telemetry_header_set_status(lv_obj_t * obj, const char * status);

/**
 * Get the current `status` property of a telemetry_header.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a telemetry_header
 */
const char * telemetry_header_get_status(lv_obj_t * obj);

/**
 * Set the `status_kind` property of a telemetry_header, and notify everything bound to it.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @param status_kind  the new value
 */
void telemetry_header_set_status_kind(lv_obj_t * obj, int32_t status_kind);

/**
 * Get the current `status_kind` property of a telemetry_header.
 * @param obj       pointer to a telemetry_header, or to any widget inside one
 * @return          the current value, or 0 if `obj` is not in a telemetry_header
 */
int32_t telemetry_header_get_status_kind(lv_obj_t * obj);

/**********************
 *      MACROS
 **********************/

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*LVGL_PRO_TELEMETRY_HEADER_GEN_H*/
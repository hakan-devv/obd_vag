/**
 * @file metric_card_gen.h
 */

#ifndef LVGL_PRO_METRIC_CARD_GEN_H
#define LVGL_PRO_METRIC_CARD_GEN_H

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

lv_obj_t * metric_card_create(lv_obj_t * parent, const char * title, const char * value, const char * secondary);
/**
 * Set the `title` property of a metric_card, and notify everything bound to it.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @param title  the new value. It is copied, so it need not stay alive
 */
void metric_card_set_title(lv_obj_t * obj, const char * title);

/**
 * Get the current `title` property of a metric_card.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a metric_card
 */
const char * metric_card_get_title(lv_obj_t * obj);

/**
 * Set the `value` property of a metric_card, and notify everything bound to it.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @param value  the new value. It is copied, so it need not stay alive
 */
void metric_card_set_value(lv_obj_t * obj, const char * value);

/**
 * Get the current `value` property of a metric_card.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a metric_card
 */
const char * metric_card_get_value(lv_obj_t * obj);

/**
 * Set the `secondary` property of a metric_card, and notify everything bound to it.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @param secondary  the new value. It is copied, so it need not stay alive
 */
void metric_card_set_secondary(lv_obj_t * obj, const char * secondary);

/**
 * Get the current `secondary` property of a metric_card.
 * @param obj       pointer to a metric_card, or to any widget inside one
 * @return          the current value, or NULL if `obj` is not in a metric_card
 */
const char * metric_card_get_secondary(lv_obj_t * obj);

/**********************
 *      MACROS
 **********************/

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*LVGL_PRO_METRIC_CARD_GEN_H*/
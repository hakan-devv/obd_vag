/**
 * @file obd_vag_ui_gen.h
 */

#ifndef LVGL_PRO_OBD_VAG_UI_GEN_H
#define LVGL_PRO_OBD_VAG_UI_GEN_H

#ifndef UI_SUBJECT_STRING_LENGTH
#define UI_SUBJECT_STRING_LENGTH 256
#endif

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



/* Prototypes for target functions, needed by responsive const definitions */

void obd_vag_ui_set_target(uint32_t target);
uint32_t obd_vag_ui_get_target(void);
bool obd_vag_ui_check_target(uint32_t target);

/*********************
 *      DEFINES
 *********************/

#define OBD_VAG_UI_TARGET_UNDEFINED  (0 << 1)
#define OBD_VAG_UI_TARGET_TARGET1    (1 << 1)
#define OBD_VAG_UI_TARGET_ALL        0x0FFFFFFF

/* By default compile for all targets, allowing to switch to any targets at runtime */
#ifndef OBD_VAG_UI_COMPILE_TARGET
#define OBD_VAG_UI_COMPILE_TARGET OBD_VAG_UI_TARGET_ALL
#endif

#define OBD_VAG_UI_CHECK_COMPILE_TARGET(target) (OBD_VAG_UI_COMPILE_TARGET & (target) ? 1 : 0)

#ifndef LV_XML_EVAL_STRING_BUF_SIZE
    #define LV_XML_EVAL_STRING_BUF_SIZE 256
#endif

/**
 * Animation path of a style transition with a `bezier(…)` easing. The control
 * points come from the transition descriptor's `user_data`, as a transition
 * descriptor cannot store animation parameters itself.
 */
static inline int32_t obd_vag_ui_style_transition_bezier_path_helper(const lv_anim_t * a)
{
    const lv_anim_bezier3_para_t * para = (const lv_anim_bezier3_para_t *)lv_anim_get_user_data(a);
    if(para == NULL) return lv_anim_path_linear(a);

    lv_anim_t a_tmp = *a;
    lv_anim_set_bezier3_param(&a_tmp, para->x1, para->y1, para->x2, para->y2);
    return lv_anim_path_custom_bezier3(&a_tmp);
}

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 * GLOBAL VARIABLES
 **********************/

/*-------------------
 * Permanent screens
 *------------------*/

/*----------------
 * Global styles
 *----------------*/

/*----------------
 * Fonts
 *----------------*/



/*----------------
 * Images
 *----------------*/



/*----------------
 * Subjects
 *----------------*/

extern lv_subject_t * dashboard_count;
extern lv_subject_t * dashboard_voltage_visible;
extern lv_subject_t * dashboard_status_kind;
extern lv_subject_t * dashboard_brand;
extern lv_subject_t * dashboard_status;
extern lv_subject_t * dashboard_voltage;
extern lv_subject_t * dashboard_empty;
extern lv_subject_t * metric_1_title;
extern lv_subject_t * metric_1_value;
extern lv_subject_t * metric_1_secondary;
extern lv_subject_t * metric_2_title;
extern lv_subject_t * metric_2_value;
extern lv_subject_t * metric_2_secondary;
extern lv_subject_t * metric_3_title;
extern lv_subject_t * metric_3_value;
extern lv_subject_t * metric_3_secondary;
extern lv_subject_t * metric_4_title;
extern lv_subject_t * metric_4_value;
extern lv_subject_t * metric_4_secondary;

/**********************
 * GLOBAL PROTOTYPES
 **********************/

/*----------------
 * Event Callbacks
 *----------------*/

/*----------------
 * Easing Callbacks
 *----------------*/

/**
 * Initialize the component library
 */

void obd_vag_ui_init_gen(const char * asset_path);

/**********************
 *      MACROS
 **********************/

/**********************
 *   POST INCLUDES
 **********************/

/*Include all the widgets, components and screens of this library*/
#include "components/metric_card_gen.h"
#include "components/telemetry_header_gen.h"
#include "screens/home/home_gen.h"

#ifdef __cplusplus
} /*extern "C"*/
#endif

#endif /*LVGL_PRO_OBD_VAG_UI_GEN_H*/
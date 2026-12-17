/**
 * @file metric_card_gen.c
 * @brief Template source file for LVGL objects
 */

/*********************
 *      INCLUDES
 *********************/

#include "metric_card_gen.h"
#include "../obd_vag_ui.h"

/*********************
 *      DEFINES
 *********************/

/* A string subject needs a value buffer and a previous-value
 * buffer per instance. Mirrors LV_XML_INSTANCE_STRING_LEN in the runtime. */
#ifndef METRIC_CARD_STRING_LEN
    #define METRIC_CARD_STRING_LEN 256
#endif

/**********************
 *      TYPEDEFS
 **********************/

typedef struct {
    /* <prop bindable="true">: a create() parameter AND an owned subject */
    lv_subject_t * title;
    char title_buf[METRIC_CARD_STRING_LEN];
    char title_prev_buf[METRIC_CARD_STRING_LEN];
    lv_subject_t * value;
    char value_buf[METRIC_CARD_STRING_LEN];
    char value_prev_buf[METRIC_CARD_STRING_LEN];
    lv_subject_t * secondary;
    char secondary_buf[METRIC_CARD_STRING_LEN];
    char secondary_prev_buf[METRIC_CARD_STRING_LEN];
} metric_card_t;

/***********************
 *  STATIC VARIABLES
 **********************/

/***********************
 *  STATIC PROTOTYPES
 **********************/

static uint32_t metric_card_get_instance_event;
static void metric_card_get_instance_cb(lv_event_t * e);
static metric_card_t * metric_card_get_instance(lv_obj_t * obj);
static void metric_card_destroy_instance(metric_card_t * inst);
static void metric_card_delete_cb(lv_event_t * e);
static void metric_card_metric_title_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void metric_card_metric_value_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void metric_card_metric_secondary_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

lv_obj_t * metric_card_create(lv_obj_t * parent, const char * title, const char * value, const char * secondary)
{
    LV_TRACE_OBJ_CREATE("begin");

    static lv_style_t section;
    static lv_style_t title_text;
    static lv_style_t value_text;
    static lv_style_t secondary_text;

    static bool style_inited = false;

    if (!style_inited) {
        /*Init all styles*/
        lv_style_init(&section);
        lv_style_init(&title_text);
        lv_style_init(&value_text);
        lv_style_init(&secondary_text);

        lv_style_set_bg_color(&section, lv_color_hex(0x101923));
        lv_style_set_bg_opa(&section, 255);
        lv_style_set_border_color(&section, lv_color_hex(0x26384A));
        lv_style_set_border_width(&section, 1);
        lv_style_set_border_side(&section, LV_BORDER_SIDE_FULL);
        lv_style_set_radius(&section, 0);
        lv_style_set_pad_all(&section, 0);
        lv_style_set_text_color(&title_text, lv_color_hex(0x94A3B8));
        lv_style_set_text_align(&title_text, LV_TEXT_ALIGN_CENTER);
        lv_style_set_text_color(&value_text, lv_color_hex(0xF4F7FA));
        lv_style_set_text_align(&value_text, LV_TEXT_ALIGN_CENTER);
        lv_style_set_text_color(&secondary_text, lv_color_hex(0x39C6E8));
        lv_style_set_text_align(&secondary_text, LV_TEXT_ALIGN_CENTER);

        style_inited = true;
    }


    lv_obj_t * the_root = NULL;

    if(metric_card_get_instance_event == 0) metric_card_get_instance_event = lv_event_register_id();
    metric_card_t * inst = lv_malloc(sizeof(metric_card_t));
    lv_memzero(inst, sizeof(metric_card_t));
    inst->title = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->title, inst->title_buf, inst->title_prev_buf, METRIC_CARD_STRING_LEN);
    lv_subject_set_string(inst->title, title);
    inst->value = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->value, inst->value_buf, inst->value_prev_buf, METRIC_CARD_STRING_LEN);
    lv_subject_set_string(inst->value, value);
    inst->secondary = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->secondary, inst->secondary_buf, inst->secondary_prev_buf, METRIC_CARD_STRING_LEN);
    lv_subject_set_string(inst->secondary, secondary);

    #if OBD_VAG_UI_CHECK_COMPILE_TARGET(OBD_VAG_UI_TARGET_ALL)
    if (obd_vag_ui_check_target(OBD_VAG_UI_TARGET_ALL)) {
        lv_obj_t * lv_obj_0 = lv_obj_create(parent);
        lv_obj_set_name_static(lv_obj_0, "metric_card_#");
        lv_obj_add_event_cb(lv_obj_0, metric_card_get_instance_cb, metric_card_get_instance_event, inst);
        lv_obj_set_width(lv_obj_0, 160);
        lv_obj_set_height(lv_obj_0, 102);
        lv_obj_set_scrollable(lv_obj_0, false);
        lv_obj_set_gesture_bubble(lv_obj_0, true);

        lv_obj_add_style(lv_obj_0, &section, 0);
        lv_obj_t * metric_title = lv_label_create(lv_obj_0);
        lv_obj_set_name(metric_title, "metric_title");
        lv_subject_add_observer_obj(inst->title, metric_card_metric_title_text_binding_cb, metric_title, inst);
        lv_obj_set_width(metric_title, lv_pct(100));
        lv_obj_set_align(metric_title, LV_ALIGN_TOP_MID);
        lv_obj_set_y(metric_title, 12);
        lv_label_set_long_mode(metric_title, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_gesture_bubble(metric_title, true);
        lv_obj_add_style(metric_title, &title_text, 0);

        lv_obj_t * metric_value = lv_label_create(lv_obj_0);
        lv_obj_set_name(metric_value, "metric_value");
        lv_subject_add_observer_obj(inst->value, metric_card_metric_value_text_binding_cb, metric_value, inst);
        lv_obj_set_width(metric_value, lv_pct(100));
        lv_obj_set_align(metric_value, LV_ALIGN_CENTER);
        lv_obj_set_y(metric_value, 0);
        lv_label_set_long_mode(metric_value, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_gesture_bubble(metric_value, true);
        lv_obj_add_style(metric_value, &value_text, 0);

        lv_obj_t * metric_secondary = lv_label_create(lv_obj_0);
        lv_obj_set_name(metric_secondary, "metric_secondary");
        lv_subject_add_observer_obj(inst->secondary, metric_card_metric_secondary_text_binding_cb, metric_secondary, inst);
        lv_obj_set_width(metric_secondary, lv_pct(100));
        lv_obj_set_align(metric_secondary, LV_ALIGN_BOTTOM_MID);
        lv_obj_set_y(metric_secondary, -10);
        lv_label_set_long_mode(metric_secondary, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_gesture_bubble(metric_secondary, true);
        lv_obj_add_style(metric_secondary, &secondary_text, 0);

        the_root = lv_obj_0;
    }
    #endif

    if(the_root) lv_obj_add_event_cb(the_root, metric_card_delete_cb, LV_EVENT_DELETE, inst);
    else metric_card_destroy_instance(inst); /* no target matched, so nothing owns it */

    LV_TRACE_OBJ_CREATE("finished");

    return the_root;
}

void metric_card_set_title(lv_obj_t * obj, const char * title)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    if(inst) lv_subject_set_string(inst->title, title);
}

const char * metric_card_get_title(lv_obj_t * obj)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    return inst ? lv_subject_get_string(inst->title) : NULL;
}

void metric_card_set_value(lv_obj_t * obj, const char * value)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    if(inst) lv_subject_set_string(inst->value, value);
}

const char * metric_card_get_value(lv_obj_t * obj)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    return inst ? lv_subject_get_string(inst->value) : NULL;
}

void metric_card_set_secondary(lv_obj_t * obj, const char * secondary)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    if(inst) lv_subject_set_string(inst->secondary, secondary);
}

const char * metric_card_get_secondary(lv_obj_t * obj)
{
    metric_card_t * inst = metric_card_get_instance(obj);
    return inst ? lv_subject_get_string(inst->secondary) : NULL;
}

/**********************
 *   STATIC FUNCTIONS
 **********************/

static void metric_card_get_instance_cb(lv_event_t * e)
{
    void ** out = lv_event_get_param(e);
    *out = lv_event_get_user_data(e);
}

static metric_card_t * metric_card_get_instance(lv_obj_t * obj)
{
    metric_card_t * inst = NULL;
    for(lv_obj_t * o = obj; o && !inst; o = lv_obj_get_parent(o)) {
        lv_obj_send_event(o, metric_card_get_instance_event, &inst);
    }
    return inst;
}

static void metric_card_destroy_instance(metric_card_t * inst)
{
    lv_subject_delete(inst->title);
    lv_subject_delete(inst->value);
    lv_subject_delete(inst->secondary);
    lv_free(inst);
}

static void metric_card_delete_cb(lv_event_t * e)
{
    metric_card_destroy_instance(lv_event_get_user_data(e));
}

static void metric_card_metric_title_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    metric_card_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->title));
}

static void metric_card_metric_value_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    metric_card_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->value));
}

static void metric_card_metric_secondary_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    metric_card_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->secondary));
}


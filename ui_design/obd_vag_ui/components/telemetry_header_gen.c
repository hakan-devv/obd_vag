/**
 * @file telemetry_header_gen.c
 * @brief Template source file for LVGL objects
 */

/*********************
 *      INCLUDES
 *********************/

#include "telemetry_header_gen.h"
#include "../obd_vag_ui.h"

/*********************
 *      DEFINES
 *********************/

/* A string subject needs a value buffer and a previous-value
 * buffer per instance. Mirrors LV_XML_INSTANCE_STRING_LEN in the runtime. */
#ifndef TELEMETRY_HEADER_STRING_LEN
    #define TELEMETRY_HEADER_STRING_LEN 256
#endif

/**********************
 *      TYPEDEFS
 **********************/

typedef struct {
    /* <prop bindable="true">: a create() parameter AND an owned subject */
    lv_subject_t * brand;
    char brand_buf[TELEMETRY_HEADER_STRING_LEN];
    char brand_prev_buf[TELEMETRY_HEADER_STRING_LEN];
    lv_subject_t * voltage;
    char voltage_buf[TELEMETRY_HEADER_STRING_LEN];
    char voltage_prev_buf[TELEMETRY_HEADER_STRING_LEN];
    lv_subject_t * voltage_visible;
    lv_subject_t * status;
    char status_buf[TELEMETRY_HEADER_STRING_LEN];
    char status_prev_buf[TELEMETRY_HEADER_STRING_LEN];
    lv_subject_t * status_kind;
} telemetry_header_t;

/***********************
 *  STATIC VARIABLES
 **********************/

/***********************
 *  STATIC PROTOTYPES
 **********************/

static uint32_t telemetry_header_get_instance_event;
static void telemetry_header_get_instance_cb(lv_event_t * e);
static telemetry_header_t * telemetry_header_get_instance(lv_obj_t * obj);
static void telemetry_header_destroy_instance(telemetry_header_t * inst);
static void telemetry_header_delete_cb(lv_event_t * e);
static lv_style_t * telemetry_header_status_online_ref; /* set in create(), read by a binding callback */
static lv_style_t * telemetry_header_status_error_ref; /* set in create(), read by a binding callback */
static void telemetry_header_lbl_brand_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void telemetry_header_lbl_voltage_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void telemetry_header_lbl_voltage_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void telemetry_header_lbl_status_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void telemetry_header_lbl_status_style_enabled_cb(lv_observer_t * observer, lv_subject_t * subject);
static void telemetry_header_lbl_status_style_enabled_cb_2(lv_observer_t * observer, lv_subject_t * subject);

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

lv_obj_t * telemetry_header_create(lv_obj_t * parent, const char * brand, const char * voltage, bool voltage_visible, const char * status, int32_t status_kind)
{
    LV_TRACE_OBJ_CREATE("begin");

    static lv_style_t header;
    static lv_style_t brand_text;
    static lv_style_t voltage_text;
    static lv_style_t status_text;
    static lv_style_t status_online;
    static lv_style_t status_error;

    static bool style_inited = false;

    if (!style_inited) {
        /*Init all styles*/
        lv_style_init(&header);
        lv_style_init(&brand_text);
        lv_style_init(&voltage_text);
        lv_style_init(&status_text);
        lv_style_init(&status_online);
        lv_style_init(&status_error);

        lv_style_set_bg_color(&header, lv_color_hex(0x0F1722));
        lv_style_set_bg_opa(&header, 255);
        lv_style_set_border_color(&header, lv_color_hex(0x1E293B));
        lv_style_set_border_width(&header, 1);
        lv_style_set_border_side(&header, LV_BORDER_SIDE_BOTTOM);
        lv_style_set_radius(&header, 0);
        lv_style_set_pad_all(&header, 0);
        lv_style_set_text_color(&brand_text, lv_color_hex(0xF8FAFC));
        lv_style_set_text_color(&voltage_text, lv_color_hex(0x55D6A5));
        lv_style_set_text_color(&status_text, lv_color_hex(0xF5B942));
        lv_style_set_text_color(&status_online, lv_color_hex(0x55D6A5));
        lv_style_set_text_color(&status_error, lv_color_hex(0xF87171));

        style_inited = true;
    }


    lv_obj_t * the_root = NULL;

    if(telemetry_header_get_instance_event == 0) telemetry_header_get_instance_event = lv_event_register_id();
    telemetry_header_t * inst = lv_malloc(sizeof(telemetry_header_t));
    lv_memzero(inst, sizeof(telemetry_header_t));
    inst->brand = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->brand, inst->brand_buf, inst->brand_prev_buf, TELEMETRY_HEADER_STRING_LEN);
    lv_subject_set_string(inst->brand, brand);
    inst->voltage = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->voltage, inst->voltage_buf, inst->voltage_prev_buf, TELEMETRY_HEADER_STRING_LEN);
    lv_subject_set_string(inst->voltage, voltage);
    inst->voltage_visible = lv_subject_create(LV_SUBJECT_TYPE_INT);
    lv_subject_set_int(inst->voltage_visible, voltage_visible);
    inst->status = lv_subject_create(LV_SUBJECT_TYPE_STRING);
    lv_subject_set_string_buffer_static(inst->status, inst->status_buf, inst->status_prev_buf, TELEMETRY_HEADER_STRING_LEN);
    lv_subject_set_string(inst->status, status);
    inst->status_kind = lv_subject_create(LV_SUBJECT_TYPE_INT);
    lv_subject_set_int(inst->status_kind, status_kind);

    #if OBD_VAG_UI_CHECK_COMPILE_TARGET(OBD_VAG_UI_TARGET_ALL)
    if (obd_vag_ui_check_target(OBD_VAG_UI_TARGET_ALL)) {
        lv_obj_t * lv_obj_0 = lv_obj_create(parent);
        lv_obj_set_name_static(lv_obj_0, "telemetry_header_#");
        lv_obj_add_event_cb(lv_obj_0, telemetry_header_get_instance_cb, telemetry_header_get_instance_event, inst);
        lv_obj_set_width(lv_obj_0, 320);
        lv_obj_set_height(lv_obj_0, 36);
        lv_obj_set_scrollable(lv_obj_0, false);
        lv_obj_set_gesture_bubble(lv_obj_0, true);

        lv_obj_add_style(lv_obj_0, &header, 0);
        lv_obj_t * lbl_brand = lv_label_create(lv_obj_0);
        lv_obj_set_name(lbl_brand, "lbl_brand");
        lv_subject_add_observer_obj(inst->brand, telemetry_header_lbl_brand_text_binding_cb, lbl_brand, inst);
        lv_obj_set_align(lbl_brand, LV_ALIGN_LEFT_MID);
        lv_obj_set_x(lbl_brand, 8);
        lv_obj_set_width(lbl_brand, 76);
        lv_obj_set_gesture_bubble(lbl_brand, true);
        lv_obj_add_style(lbl_brand, &brand_text, 0);

        lv_obj_t * lbl_voltage = lv_label_create(lv_obj_0);
        lv_obj_set_name(lbl_voltage, "lbl_voltage");
        lv_subject_add_observer_obj(inst->voltage, telemetry_header_lbl_voltage_text_binding_cb, lbl_voltage, inst);
        lv_obj_set_align(lbl_voltage, LV_ALIGN_LEFT_MID);
        lv_obj_set_x(lbl_voltage, 91);
        lv_obj_set_width(lbl_voltage, 62);
        lv_subject_add_observer_obj(inst->voltage_visible, telemetry_header_lbl_voltage_hidden_binding_cb, lbl_voltage, inst);
        lv_obj_set_gesture_bubble(lbl_voltage, true);
        lv_obj_add_style(lbl_voltage, &voltage_text, 0);

        lv_obj_t * lbl_status = lv_label_create(lv_obj_0);
        lv_obj_set_name(lbl_status, "lbl_status");
        lv_subject_add_observer_obj(inst->status, telemetry_header_lbl_status_text_binding_cb, lbl_status, inst);
        lv_obj_set_align(lbl_status, LV_ALIGN_RIGHT_MID);
        lv_obj_set_x(lbl_status, -8);
        lv_obj_set_width(lbl_status, 154);
        lv_obj_set_gesture_bubble(lbl_status, true);
        lv_obj_add_style(lbl_status, &status_text, 0);
        lv_obj_add_style(lbl_status, &status_online, 0);
        telemetry_header_status_online_ref = &status_online;
        lv_subject_add_observer_obj(inst->status_kind, telemetry_header_lbl_status_style_enabled_cb, lbl_status, inst);
        lv_obj_add_style(lbl_status, &status_error, 0);
        telemetry_header_status_error_ref = &status_error;
        lv_subject_add_observer_obj(inst->status_kind, telemetry_header_lbl_status_style_enabled_cb_2, lbl_status, inst);

        the_root = lv_obj_0;
    }
    #endif

    if(the_root) lv_obj_add_event_cb(the_root, telemetry_header_delete_cb, LV_EVENT_DELETE, inst);
    else telemetry_header_destroy_instance(inst); /* no target matched, so nothing owns it */

    LV_TRACE_OBJ_CREATE("finished");

    return the_root;
}

void telemetry_header_set_brand(lv_obj_t * obj, const char * brand)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    if(inst) lv_subject_set_string(inst->brand, brand);
}

const char * telemetry_header_get_brand(lv_obj_t * obj)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    return inst ? lv_subject_get_string(inst->brand) : NULL;
}

void telemetry_header_set_voltage(lv_obj_t * obj, const char * voltage)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    if(inst) lv_subject_set_string(inst->voltage, voltage);
}

const char * telemetry_header_get_voltage(lv_obj_t * obj)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    return inst ? lv_subject_get_string(inst->voltage) : NULL;
}

void telemetry_header_set_voltage_visible(lv_obj_t * obj, int32_t voltage_visible)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    if(inst) lv_subject_set_int(inst->voltage_visible, voltage_visible);
}

int32_t telemetry_header_get_voltage_visible(lv_obj_t * obj)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    return inst ? (int32_t)lv_subject_get_int(inst->voltage_visible) : (int32_t)0;
}

void telemetry_header_set_status(lv_obj_t * obj, const char * status)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    if(inst) lv_subject_set_string(inst->status, status);
}

const char * telemetry_header_get_status(lv_obj_t * obj)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    return inst ? lv_subject_get_string(inst->status) : NULL;
}

void telemetry_header_set_status_kind(lv_obj_t * obj, int32_t status_kind)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    if(inst) lv_subject_set_int(inst->status_kind, status_kind);
}

int32_t telemetry_header_get_status_kind(lv_obj_t * obj)
{
    telemetry_header_t * inst = telemetry_header_get_instance(obj);
    return inst ? (int32_t)lv_subject_get_int(inst->status_kind) : (int32_t)0;
}

/**********************
 *   STATIC FUNCTIONS
 **********************/

static void telemetry_header_get_instance_cb(lv_event_t * e)
{
    void ** out = lv_event_get_param(e);
    *out = lv_event_get_user_data(e);
}

static telemetry_header_t * telemetry_header_get_instance(lv_obj_t * obj)
{
    telemetry_header_t * inst = NULL;
    for(lv_obj_t * o = obj; o && !inst; o = lv_obj_get_parent(o)) {
        lv_obj_send_event(o, telemetry_header_get_instance_event, &inst);
    }
    return inst;
}

static void telemetry_header_destroy_instance(telemetry_header_t * inst)
{
    lv_subject_delete(inst->brand);
    lv_subject_delete(inst->voltage);
    lv_subject_delete(inst->voltage_visible);
    lv_subject_delete(inst->status);
    lv_subject_delete(inst->status_kind);
    lv_free(inst);
}

static void telemetry_header_delete_cb(lv_event_t * e)
{
    telemetry_header_destroy_instance(lv_event_get_user_data(e));
}

static void telemetry_header_lbl_brand_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->brand));
}

static void telemetry_header_lbl_voltage_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->voltage));
}

static void telemetry_header_lbl_voltage_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, !lv_subject_get_int(inst->voltage_visible));
}

static void telemetry_header_lbl_status_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(inst->status));
}

static void telemetry_header_lbl_status_style_enabled_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_style_enabled(obj, telemetry_header_status_online_ref, 0, lv_subject_get_int(inst->status_kind) == 1);
}

static void telemetry_header_lbl_status_style_enabled_cb_2(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    telemetry_header_t * inst = lv_observer_get_user_data(observer);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_style_enabled(obj, telemetry_header_status_error_ref, 0, lv_subject_get_int(inst->status_kind) == 2);
}


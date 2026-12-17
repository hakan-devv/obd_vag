/**
 * @file home_gen.c
 * @brief Template source file for LVGL objects
 */

/*********************
 *      INCLUDES
 *********************/

#include "home_gen.h"
#include "../../obd_vag_ui.h"

/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/***********************
 *  STATIC VARIABLES
 **********************/

/***********************
 *  STATIC PROTOTYPES
 **********************/

static void home_telemetry_header_0_brand_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_telemetry_header_0_voltage_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_telemetry_header_0_voltage_visible_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_telemetry_header_0_status_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_telemetry_header_0_status_kind_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_width_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_height_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_0_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_1_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_1_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_1_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_1_height_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_1_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_2_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_2_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_2_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_2_width_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_2_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_3_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_3_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_3_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_metric_card_3_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_lv_label_0_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject);
static void home_lv_label_0_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject);

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

lv_obj_t * home_create(void)
{
    LV_TRACE_OBJ_CREATE("begin");

    static lv_style_t background;
    static lv_style_t waiting;

    static bool style_inited = false;

    if (!style_inited) {
        /*Init all styles*/
        lv_style_init(&background);
        lv_style_init(&waiting);

        lv_style_set_bg_color(&background, lv_color_hex(0x080C12));
        lv_style_set_bg_opa(&background, 255);
        lv_style_set_border_width(&background, 0);
        lv_style_set_radius(&background, 0);
        lv_style_set_pad_all(&background, 0);
        lv_style_set_text_color(&waiting, lv_color_hex(0x94A3B8));
        lv_style_set_text_align(&waiting, LV_TEXT_ALIGN_CENTER);

        style_inited = true;
    }


    lv_obj_t * the_root = NULL;

    #if OBD_VAG_UI_CHECK_COMPILE_TARGET(OBD_VAG_UI_TARGET_ALL)
    if (obd_vag_ui_check_target(OBD_VAG_UI_TARGET_ALL)) {
        lv_obj_t * lv_obj_0 = lv_obj_create(NULL);
        lv_obj_set_name_static(lv_obj_0, "home_#");
        lv_obj_set_width(lv_obj_0, 320);
        lv_obj_set_height(lv_obj_0, 240);
        lv_obj_set_scrollable(lv_obj_0, false);

        lv_obj_add_style(lv_obj_0, &background, 0);
        lv_obj_t * telemetry_header_0 = telemetry_header_create(lv_obj_0, lv_subject_get_string(dashboard_brand), lv_subject_get_string(dashboard_voltage), lv_subject_get_int(dashboard_voltage_visible) != 0, lv_subject_get_string(dashboard_status), lv_subject_get_int(dashboard_status_kind));
        lv_subject_add_observer_obj(dashboard_brand, home_telemetry_header_0_brand_binding_cb, telemetry_header_0, NULL);
        lv_subject_add_observer_obj(dashboard_voltage, home_telemetry_header_0_voltage_binding_cb, telemetry_header_0, NULL);
        lv_subject_add_observer_obj(dashboard_voltage_visible, home_telemetry_header_0_voltage_visible_binding_cb, telemetry_header_0, NULL);
        lv_subject_add_observer_obj(dashboard_status, home_telemetry_header_0_status_binding_cb, telemetry_header_0, NULL);
        lv_subject_add_observer_obj(dashboard_status_kind, home_telemetry_header_0_status_kind_binding_cb, telemetry_header_0, NULL);

        lv_obj_t * metric_grid = lv_obj_create(lv_obj_0);
        lv_obj_set_name(metric_grid, "metric_grid");
        lv_obj_set_x(metric_grid, 0);
        lv_obj_set_y(metric_grid, 36);
        lv_obj_set_width(metric_grid, 320);
        lv_obj_set_height(metric_grid, 204);
        lv_obj_set_scrollable(metric_grid, false);
        lv_obj_set_gesture_bubble(metric_grid, true);
        lv_obj_set_style_bg_opa(metric_grid, 0, 0);
        lv_obj_set_style_border_width(metric_grid, 0, 0);
        lv_obj_set_style_pad_all(metric_grid, 0, 0);
        lv_obj_t * metric_card_0 = metric_card_create(metric_grid, lv_subject_get_string(metric_1_title), lv_subject_get_string(metric_1_value), lv_subject_get_string(metric_1_secondary));
        lv_obj_set_x(metric_card_0, 0);
        lv_obj_set_y(metric_card_0, 0);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_0_width_binding_cb, metric_card_0, NULL);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_0_height_binding_cb, metric_card_0, NULL);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_0_hidden_binding_cb, metric_card_0, NULL);
        lv_subject_add_observer_obj(metric_1_title, home_metric_card_0_title_binding_cb, metric_card_0, NULL);
        lv_subject_add_observer_obj(metric_1_value, home_metric_card_0_value_binding_cb, metric_card_0, NULL);
        lv_subject_add_observer_obj(metric_1_secondary, home_metric_card_0_secondary_binding_cb, metric_card_0, NULL);

        lv_obj_t * metric_card_1 = metric_card_create(metric_grid, lv_subject_get_string(metric_2_title), lv_subject_get_string(metric_2_value), lv_subject_get_string(metric_2_secondary));
        lv_obj_set_x(metric_card_1, 160);
        lv_obj_set_y(metric_card_1, 0);
        lv_obj_set_width(metric_card_1, 160);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_1_height_binding_cb, metric_card_1, NULL);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_1_hidden_binding_cb, metric_card_1, NULL);
        lv_subject_add_observer_obj(metric_2_title, home_metric_card_1_title_binding_cb, metric_card_1, NULL);
        lv_subject_add_observer_obj(metric_2_value, home_metric_card_1_value_binding_cb, metric_card_1, NULL);
        lv_subject_add_observer_obj(metric_2_secondary, home_metric_card_1_secondary_binding_cb, metric_card_1, NULL);

        lv_obj_t * metric_card_2 = metric_card_create(metric_grid, lv_subject_get_string(metric_3_title), lv_subject_get_string(metric_3_value), lv_subject_get_string(metric_3_secondary));
        lv_obj_set_x(metric_card_2, 0);
        lv_obj_set_y(metric_card_2, 102);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_2_width_binding_cb, metric_card_2, NULL);
        lv_obj_set_height(metric_card_2, 102);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_2_hidden_binding_cb, metric_card_2, NULL);
        lv_subject_add_observer_obj(metric_3_title, home_metric_card_2_title_binding_cb, metric_card_2, NULL);
        lv_subject_add_observer_obj(metric_3_value, home_metric_card_2_value_binding_cb, metric_card_2, NULL);
        lv_subject_add_observer_obj(metric_3_secondary, home_metric_card_2_secondary_binding_cb, metric_card_2, NULL);

        lv_obj_t * metric_card_3 = metric_card_create(metric_grid, lv_subject_get_string(metric_4_title), lv_subject_get_string(metric_4_value), lv_subject_get_string(metric_4_secondary));
        lv_obj_set_x(metric_card_3, 160);
        lv_obj_set_y(metric_card_3, 102);
        lv_obj_set_width(metric_card_3, 160);
        lv_obj_set_height(metric_card_3, 102);
        lv_subject_add_observer_obj(dashboard_count, home_metric_card_3_hidden_binding_cb, metric_card_3, NULL);
        lv_subject_add_observer_obj(metric_4_title, home_metric_card_3_title_binding_cb, metric_card_3, NULL);
        lv_subject_add_observer_obj(metric_4_value, home_metric_card_3_value_binding_cb, metric_card_3, NULL);
        lv_subject_add_observer_obj(metric_4_secondary, home_metric_card_3_secondary_binding_cb, metric_card_3, NULL);

        lv_obj_t * lv_label_0 = lv_label_create(metric_grid);
        lv_subject_add_observer_obj(dashboard_empty, home_lv_label_0_text_binding_cb, lv_label_0, NULL);
        lv_obj_set_align(lv_label_0, LV_ALIGN_CENTER);
        lv_obj_set_width(lv_label_0, lv_pct(100));
        lv_subject_add_observer_obj(dashboard_count, home_lv_label_0_hidden_binding_cb, lv_label_0, NULL);
        lv_obj_set_gesture_bubble(lv_label_0, true);
        lv_obj_add_style(lv_label_0, &waiting, 0);

        the_root = lv_obj_0;
    }
    #endif

    LV_TRACE_OBJ_CREATE("finished");

    return the_root;
}

/**********************
 *   STATIC FUNCTIONS
 **********************/

static void home_telemetry_header_0_brand_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    telemetry_header_set_brand(obj, lv_subject_get_string(dashboard_brand));
}

static void home_telemetry_header_0_voltage_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    telemetry_header_set_voltage(obj, lv_subject_get_string(dashboard_voltage));
}

static void home_telemetry_header_0_voltage_visible_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    telemetry_header_set_voltage_visible(obj, lv_subject_get_int(dashboard_voltage_visible) != 0);
}

static void home_telemetry_header_0_status_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    telemetry_header_set_status(obj, lv_subject_get_string(dashboard_status));
}

static void home_telemetry_header_0_status_kind_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    telemetry_header_set_status_kind(obj, lv_subject_get_int(dashboard_status_kind));
}

static void home_metric_card_0_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_title(obj, lv_subject_get_string(metric_1_title));
}

static void home_metric_card_0_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_value(obj, lv_subject_get_string(metric_1_value));
}

static void home_metric_card_0_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_secondary(obj, lv_subject_get_string(metric_1_secondary));
}

static void home_metric_card_0_width_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_width(obj, lv_subject_get_int(dashboard_count) == 1 ? 320 : 160);
}

static void home_metric_card_0_height_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_height(obj, lv_subject_get_int(dashboard_count) <= 2 ? 204 : 102);
}

static void home_metric_card_0_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, lv_subject_get_int(dashboard_count) < 1);
}

static void home_metric_card_1_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_title(obj, lv_subject_get_string(metric_2_title));
}

static void home_metric_card_1_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_value(obj, lv_subject_get_string(metric_2_value));
}

static void home_metric_card_1_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_secondary(obj, lv_subject_get_string(metric_2_secondary));
}

static void home_metric_card_1_height_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_height(obj, lv_subject_get_int(dashboard_count) <= 2 ? 204 : 102);
}

static void home_metric_card_1_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, lv_subject_get_int(dashboard_count) < 2);
}

static void home_metric_card_2_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_title(obj, lv_subject_get_string(metric_3_title));
}

static void home_metric_card_2_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_value(obj, lv_subject_get_string(metric_3_value));
}

static void home_metric_card_2_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_secondary(obj, lv_subject_get_string(metric_3_secondary));
}

static void home_metric_card_2_width_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_width(obj, lv_subject_get_int(dashboard_count) == 3 ? 320 : 160);
}

static void home_metric_card_2_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, lv_subject_get_int(dashboard_count) < 3);
}

static void home_metric_card_3_title_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_title(obj, lv_subject_get_string(metric_4_title));
}

static void home_metric_card_3_value_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_value(obj, lv_subject_get_string(metric_4_value));
}

static void home_metric_card_3_secondary_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    metric_card_set_secondary(obj, lv_subject_get_string(metric_4_secondary));
}

static void home_metric_card_3_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, lv_subject_get_int(dashboard_count) < 4);
}

static void home_lv_label_0_text_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_label_set_text(obj, lv_subject_get_string(dashboard_empty));
}

static void home_lv_label_0_hidden_binding_cb(lv_observer_t * observer, lv_subject_t * subject)
{
    LV_UNUSED(subject);
    lv_obj_t * obj = lv_observer_get_target_obj(observer);
    lv_obj_set_hidden(obj, lv_subject_get_int(dashboard_count) != 0);
}

